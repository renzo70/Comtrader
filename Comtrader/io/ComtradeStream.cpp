#include "io/ComtradeStream.hpp"
#include "io/CfgText.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

#include "core/CivilTime.hpp"

namespace io {

using namespace detail;

namespace {

template <typename T>
void put(std::vector<char>& row, std::size_t& at, T value) {
    std::memcpy(row.data() + at, &value, sizeof(T));
    at += sizeof(T);
}

// The time of a sample `seconds` after `first`, as the .cfg writes it
// (dd/mm/yyyy,hh:mm:ss.ffffff).
std::string later(const civil::Time& first, double seconds) {
    const double total = first.frac + seconds;
    const double whole = std::floor(total);
    civil::Time t;
    t.sec = first.sec + static_cast<long long>(whole);
    t.frac = total - whole;
    t.ok = true;
    return civil::format(t);
}

}  // namespace

ComtradeStream::ComtradeStream(const std::string& prefix, StreamHeader header) : h_(std::move(header)) {
    checkRevision(h_.revision, h_.dat_format);
    float_ = h_.dat_format == "float32";
    ascii_ = h_.dat_format == "ascii";
    int32_ = h_.dat_format == "int32";
    // the largest integer a sample may be: -limit - 1 marks a missing one
    limit_ = int32_ ? 2147483647.0 : 32767.0;
    if (!(h_.sample_rate > 0) || !std::isfinite(h_.sample_rate))
        throw std::runtime_error("a record written a sample at a time needs its sampling rate");
    step_ = 1.0 / h_.sample_rate;
    if (h_.analog.empty() && h_.digital.empty())
        throw std::runtime_error("a record of no channel: a .cfg counts one at least");
    if (!h_.first_sample.empty() && !civil::parse(h_.first_sample).ok)
        throw std::runtime_error("the first sample's time '" + h_.first_sample
                                 + "' is not dd/mm/yyyy,hh:mm:ss.ffffff");
    const double longest = std::max(0.0, std::min(h_.longest, 1e12));
    timemult_ = timeMultiplier(longest * h_.sample_rate + 1, step_, h_.revision);

    scales_.resize(h_.analog.size());
    for (std::size_t k = 0; k < h_.analog.size(); ++k) {
        const StreamAnalog& c = h_.analog[k];
        Scale& s = scales_[k];
        if (float_) continue;  // a = 1, b = 0
        if (c.a != 0.0 && std::isfinite(c.a) && std::isfinite(c.b)) {
            s.a = c.a;
            s.b = c.b;
        } else if (c.max > c.min && std::isfinite(c.max - c.min)) {
            // as io::writeComtrade quantizes a channel over its range
            s.a = (c.max - c.min) / (2.0 * (limit_ - 1.0));
            s.b = (c.max + c.min) / 2.0;
        } else {
            throw std::runtime_error(c.name + ": an " + h_.dat_format
                                     + " .dat needs the channel's scale before its first sample: a and b, or min and max");
        }
    }

    cfg_path_ = prefix + ".cfg";
    dat_path_ = prefix + ".dat";
    const std::size_t words = (h_.digital.size() + 15) / 16;
    row_.resize(8 + h_.analog.size() * (float_ || int32_ ? 4 : 2) + words * 2);
    dat_.open(dat_path_, std::ios::binary | std::ios::trunc);
    if (!dat_.is_open()) throw std::runtime_error("cannot write " + dat_path_);
    open_ = true;
}

ComtradeStream::~ComtradeStream() {
    if (!open_) return;
    try {
        close();
    } catch (...) {
    }
}

void ComtradeStream::sample(const std::vector<double>& analog, const std::vector<int>& digital) {
    if (analog.size() != h_.analog.size() || digital.size() != h_.digital.size())
        throw std::runtime_error("a sample of " + std::to_string(analog.size()) + " analog and "
                                 + std::to_string(digital.size()) + " digital values, for a record of "
                                 + std::to_string(h_.analog.size()) + " and " + std::to_string(h_.digital.size()));
    sample(analog.data(), digital.data());
}

void ComtradeStream::sample(const double* analog, const int* digital) {
    if (!open_) throw std::runtime_error(dat_path_ + " is closed: no more samples");
    const double stamp = std::round(count_ * step_ * 1e6 / timemult_);
    // 0xFFFFFFFF is no stamp: the last is one less
    if (stamp > 4294967294.0)
        throw std::runtime_error("sample " + std::to_string(count_ + 1) + " is "
                                 + std::to_string(count_ * step_) + " s in: past what its stamp counts. Say the "
                                 "record's longest before the first sample"
                                 + std::string(h_.revision == "1991" ? " (1991 ends at 4294 s: 1999 or 2013)" : ""));
    const std::size_t A = h_.analog.size(), D = h_.digital.size();

    // a value as the .dat holds it, and its range kept for the .cfg
    auto raw = [&](std::size_t k, double v) {
        Scale& s = scales_[k];
        double r = std::round((v - s.b) / s.a);
        if (r > limit_ || r < -limit_) {
            r = std::max(-limit_, std::min(limit_, r));
            ++s.clamped;
        }
        const long long n = static_cast<long long>(r);
        s.lo = s.any ? std::min(s.lo, n) : n;
        s.hi = s.any ? std::max(s.hi, n) : n;
        s.any = true;
        return n;
    };

    if (ascii_) {
        std::string line = std::to_string(count_ + 1) + "," + std::to_string(static_cast<long long>(stamp));
        for (std::size_t k = 0; k < A; ++k) {
            const double v = analog[k];
            // a missing value: 99999 in 1991 and 1999 (6.3), an empty field in 2013
            if (std::isnan(v)) line += h_.revision == "2013" ? "," : ",99999";
            else line += "," + std::to_string(raw(k, v));
        }
        for (std::size_t k = 0; k < D; ++k) line += digital[k] ? ",1" : ",0";
        line += EOL;
        dat_.write(line.data(), static_cast<std::streamsize>(line.size()));
    } else {
        std::size_t at = 0;
        put<uint32_t>(row_, at, static_cast<uint32_t>(count_ + 1));
        put<uint32_t>(row_, at, static_cast<uint32_t>(stamp));
        for (std::size_t k = 0; k < A; ++k) {
            const double v = analog[k];
            if (float_) {
                put<float>(row_, at, static_cast<float>(v));
                if (!std::isnan(v)) {
                    Scale& s = scales_[k];
                    s.vlo = s.any ? std::min(s.vlo, v) : v;
                    s.vhi = s.any ? std::max(s.vhi, v) : v;
                    s.any = true;
                }
            } else if (std::isnan(v)) {  // missing: 0x8000, 0x80000000
                if (int32_) put<int32_t>(row_, at, std::numeric_limits<int32_t>::min());
                else put<int16_t>(row_, at, static_cast<int16_t>(-32768));
            } else if (int32_) {
                put<int32_t>(row_, at, static_cast<int32_t>(raw(k, v)));
            } else {
                put<int16_t>(row_, at, static_cast<int16_t>(raw(k, v)));
            }
        }
        for (std::size_t w = 0; w * 16 < D; ++w) {
            uint16_t value = 0;
            for (std::size_t bit = 0; bit < 16 && w * 16 + bit < D; ++bit)
                if (digital[w * 16 + bit]) value |= static_cast<uint16_t>(1u << bit);
            put<uint16_t>(row_, at, value);
        }
        dat_.write(row_.data(), static_cast<std::streamsize>(row_.size()));
    }
    if (!dat_) throw std::runtime_error("cannot write " + dat_path_);
    ++count_;
}

void ComtradeStream::trigger(long n) {
    if (n < 0) throw std::runtime_error("the trigger is a sample from 0 on, not " + std::to_string(n));
    trigger_ = n;
}

void ComtradeStream::close(std::vector<std::string>* notes) {
    if (!open_) return;
    open_ = false;
    // 1999 ends an ASCII .dat with 0x1A, after the last line (6.3)
    if (ascii_ && h_.revision == "1999") dat_.put('\x1a');
    dat_.close();
    if (count_ == 0) throw std::runtime_error(dat_path_ + " has no sample: a .cfg counts one at least");
    if (dat_.fail()) throw std::runtime_error("cannot write " + dat_path_);

    noteFileName(cfg_path_.substr(0, cfg_path_.size() - 4), h_.revision, notes);
    CfgText t;
    t.station = h_.station;
    t.device = h_.device;
    t.revision = h_.revision;
    t.line_frequency = h_.line_frequency;
    t.sample_rate = h_.sample_rate;
    t.samples = count_;
    t.first_sample = h_.first_sample;
    // a recorder with no clock: the epoch, as io::writeComtrade writes it
    const civil::Time first = civil::parse(h_.first_sample.empty() ? "01/01/1970,00:00:00.000000" : h_.first_sample);
    t.trigger = later(first, trigger_ * step_);
    t.dat_type = ascii_ ? "ASCII" : float_ ? "FLOAT32" : int32_ ? "BINARY32" : "BINARY";
    t.timemult = timemult_;
    t.time_code = h_.time_code;
    t.local_code = h_.local_code;
    t.tmq_code = h_.tmq_code;
    t.leapsec = h_.leapsec;
    for (std::size_t k = 0; k < h_.analog.size(); ++k) {
        const StreamAnalog& c = h_.analog[k];
        const Scale& s = scales_[k];
        long long lo = s.lo, hi = s.hi;
        if (float_) {
            lo = s.any ? static_cast<long long>(std::floor(std::max(s.vlo, -1e15))) : 0;
            hi = s.any ? static_cast<long long>(std::ceil(std::min(s.vhi, 1e15))) : 0;
        }
        t.analog.push_back({c.name, c.ph, c.ccbm, c.unit, s.a, s.b, c.skew, lo, hi, c.primary, c.secondary, c.ps});
        if (s.clamped > 0 && notes)
            notes->push_back(c.name + ": " + std::to_string(s.clamped) + " sample" + (s.clamped == 1 ? "" : "s")
                             + " past its range, written at its end");
    }
    for (const StreamDigital& d : h_.digital) t.digital.push_back({d.name, d.ph, d.ccbm, d.normal});
    writeCfg(cfg_path_, t, notes);
}

}  // namespace io
