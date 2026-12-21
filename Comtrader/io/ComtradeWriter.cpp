#include "io/ComtradeWriter.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace io {

namespace {

struct Scale {
    double a = 1.0;
    double b = 0.0;
    long long rmin = 0;
    long long rmax = 0;
};

// the least and the greatest value, missing ones (NaN) left out
void minmax(const std::vector<double>& v, double& mn, double& mx) {
    mn = std::numeric_limits<double>::max();
    mx = std::numeric_limits<double>::lowest();
    for (double x : v) {
        if (std::isnan(x)) continue;
        mn = std::min(mn, x);
        mx = std::max(mx, x);
    }
    if (mn > mx) { mn = 0; mx = 0; }
}

// A date as the rest of the tool keeps it (dd/mm/yyyy,hh:mm:ss.ffffff) the
// way 1991 writes it: mm/dd/yy.
std::string date1991(const std::string& date) {
    int d = 0, m = 0, y = 0;
    char rest[64] = {0};
    if (std::sscanf(date.c_str(), "%d/%d/%d,%63s", &d, &m, &y, rest) != 4) return date;
    char out[96];
    std::snprintf(out, sizeof out, "%02d/%02d/%02d,%s", m, d, y % 100, rest);
    return out;
}

constexpr const char* EOL = "\r\n";

template <typename T>
void put(std::ofstream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

}  // namespace

void writeComtrade(const std::string& prefix, const WriteRecord& record,
                   const std::string& dat_format, std::string& cfg_out, std::string& dat_out,
                   std::vector<std::string>* notes) {
    const bool is_float = dat_format == "float32";
    const bool is_ascii = dat_format == "ascii";
    const bool is_int16 = dat_format == "int16";
    const bool is_int32 = dat_format == "int32";
    if (!is_float && !is_ascii && !is_int16 && !is_int32) {
        throw std::runtime_error("dat format must be float32, int32, int16 or ascii");
    }
    const std::string& rev = record.revision;
    if (rev != "1991" && rev != "1999" && rev != "2013") {
        throw std::runtime_error("COMTRADE revision must be 1991, 1999 or 2013, not '" + rev + "'");
    }
    if ((is_float || is_int32) && rev != "2013") {
        throw std::runtime_error(std::string(is_float ? "FLOAT32" : "BINARY32") + " samples are C37.111-2013's: with --rev "
                                 + rev + ", --dat int16 or ascii");
    }
    const bool r1991 = rev == "1991";
    // the largest integer a sample may be: -limit - 1 marks a missing one
    const double limit = is_int32 ? 2147483647.0 : 32767.0;
    auto note = [&](const std::string& n) { if (notes) notes->push_back(n); };

    // A text field as C37.111 lets it be: no comma (the separator) and no
    // line end, and in 2013 no longer than its field
    auto field = [&](const std::string& text, std::size_t max, const std::string& what) {
        std::string out;
        for (char c : text) out += c == ',' ? '_' : (c == '\r' || c == '\n') ? ' ' : c;
        if (rev == "2013" && out.size() > max) out.resize(max);
        if (out != text) note(what + " '" + text + "' written as '" + out + "'");
        return out;
    };
    const std::size_t A = record.analog.size();
    const std::size_t D = record.digital.size();
    const long N = record.samples;
    const double step = record.sample_rate > 0 ? 1.0 / record.sample_rate : 0.0;

    // Per-channel scaling.
    std::vector<Scale> scales(A);
    for (std::size_t k = 0; k < A; ++k) {
        double mn, mx;
        minmax(record.analog[k].values, mn, mx);
        Scale s;
        if (is_float) {
            s.a = 1.0; s.b = 0.0;
            s.rmin = static_cast<long long>(std::floor(std::max(mn, -1e15)));
            s.rmax = static_cast<long long>(std::ceil(std::min(mx, 1e15)));
        } else {
            const Json& c = record.analog[k].comtrade;
            // a raw channel keeps its a,b (an exact round trip) where its
            // values are whole numbers of a that fit 16 bits: not those
            // read from a FLOAT32 .dat (a = 1). A hundredth of a step is
            // the store's float32 rounding.
            const double a = c.getDouble("a", 0.0), b = c.getDouble("b", 0.0);
            bool fits = c.getValue("a") != nullptr && a != 0.0
                        && std::abs((mn - b) / a) <= limit && std::abs((mx - b) / a) <= limit;
            for (std::size_t i = 0; fits && i < record.analog[k].values.size(); ++i) {
                const double v = record.analog[k].values[i];
                if (std::isnan(v)) continue;
                const double r = (v - b) / a;
                fits = std::abs(r - std::round(r)) < 0.01;
            }
            if (fits) {
                s.a = a;
                s.b = b;
            } else {                            // derived: quantize over the range
                const double range = mx - mn;
                s.a = range > 0 ? range / (2.0 * (limit - 1.0)) : 1.0;
                s.b = (mx + mn) / 2.0;
            }
            s.rmin = std::llround((mn - s.b) / s.a);
            s.rmax = std::llround((mx - s.b) / s.a);
        }
        scales[k] = s;
    }

    // --- .cfg ---
    cfg_out = prefix + ".cfg";
    // C37.111 ends every line with CR LF: binary mode and an explicit
    // "\r\n", so the bytes are the same whatever system writes them
    std::ofstream cfg(cfg_out, std::ios::binary);
    if (!cfg.is_open()) throw std::runtime_error("cannot write " + cfg_out);
    // a and b scale every int16 sample: 6 digits would move the values
    cfg.precision(12);
    // 1991 has no revision year on its first line
    cfg << field(record.station, 64, "station") << "," << field(record.device, 64, "device");
    if (!r1991) cfg << "," << record.revision;
    cfg << EOL;
    cfg << (A + D) << "," << A << "A," << D << "D" << EOL;
    for (std::size_t k = 0; k < A; ++k) {
        const WriteChannel& ch = record.analog[k];
        const Json& c = ch.comtrade;
        const Scale& s = scales[k];
        cfg << (k + 1) << "," << field(ch.name, 64, "channel") << ","
            << field(c.getString("ph", ""), 2, "phase") << "," << field(c.getString("ccbm", ""), 64, "ccbm") << ","
            << field(ch.unit.empty() ? c.getString("uu", "") : ch.unit, 32, "unit") << ","
            << s.a << "," << s.b << "," << c.getDouble("skew", 0.0) << ","
            << s.rmin << "," << s.rmax;
        // the ratio and P/S are from 1999 on; a source without them, 1:1, P
        if (!r1991)
            cfg << "," << (c.getDouble("primary", 1.0) > 0 ? c.getDouble("primary", 1.0) : 1.0) << ","
                << (c.getDouble("secondary", 1.0) > 0 ? c.getDouble("secondary", 1.0) : 1.0) << ","
                << (c.getString("ps", "P").empty() ? "P" : c.getString("ps", "P"));
        cfg << EOL;
    }
    for (std::size_t k = 0; k < D; ++k) {
        const WriteDigital& d = record.digital[k];
        const Json& c = d.comtrade;
        cfg << (k + 1) << "," << field(d.name, 64, "channel") << ",";  // Dn counts the status channels from 1
        if (!r1991)  // from 1999
            cfg << field(c.getString("ph", ""), 2, "phase") << "," << field(c.getString("ccbm", ""), 64, "ccbm") << ",";
        cfg << static_cast<int>(c.getDouble("y", 0.0)) << EOL;
    }
    // the rates to a float's 7 digits: a .pl4 step of 1e-5 in float32 is not
    // a rate of 100000.0025 Hz
    cfg.precision(7);
    cfg << record.line_frequency << EOL;
    cfg << 1 << EOL;  // nrates
    cfg << record.sample_rate << "," << N << EOL;
    // a simulation has no wall clock: the .cfg still needs both dates, so
    // write the epoch (dd/mm/yyyy,hh:mm:ss.ssssss), which reads as "no date"
    const std::string no_date = "01/01/1970,00:00:00.000000";
    const std::string first = record.first_sample.empty() ? no_date : record.first_sample;
    const std::string trigger = record.trigger.empty() ? first : record.trigger;
    cfg << (r1991 ? date1991(first) : first) << EOL;
    cfg << (r1991 ? date1991(trigger) : trigger) << EOL;
    cfg << (is_ascii ? "ASCII" : is_float ? "FLOAT32" : is_int32 ? "BINARY32" : "BINARY") << EOL;
    // A stamp counts microseconds times timemult in 32 bits: a record past
    // 71 minutes needs a multiplier, the least power of ten that fits it
    double timemult = 1.0;
    const double last_us = N > 1 ? (N - 1) * step * 1e6 : 0.0;
    while (last_us / timemult > 4294967294.0) timemult *= 10.0;
    if (timemult > 1.0 && r1991)
        throw std::runtime_error("the record lasts " + std::to_string(last_us * 1e-6)
                                 + " s: 1991's time stamps, with no multiplier, end at 4294 s; --rev 1999 or 2013");
    if (!r1991) cfg << timemult << EOL;  // timemult, from 1999 on
    if (record.revision == "2013") {
        // time_code,local_code: the stamps' offset from UTC, the source's
        // where it gave them (a 2013 record), else 0; tmq_code,leapsec:
        // the source's, else no quality reported and no leap second
        auto or0 = [](const std::string& v) { return v.empty() ? std::string("0") : v; };
        cfg << or0(record.time_code) << "," << or0(record.local_code) << EOL;
        cfg << or0(record.tmq_code) << "," << or0(record.leapsec) << EOL;
    }
    cfg.close();

    // --- .dat ---
    dat_out = prefix + ".dat";
    const std::size_t words = (D + 15) / 16;
    if (is_ascii) {
        std::ofstream dat(dat_out, std::ios::binary);
        if (!dat.is_open()) throw std::runtime_error("cannot write " + dat_out);
        for (long i = 0; i < N; ++i) {
            const long long stamp = std::llround(i * step * 1e6 / timemult);
            dat << (i + 1) << "," << stamp;
            for (std::size_t k = 0; k < A; ++k) {
                const double v = static_cast<std::size_t>(i) < record.analog[k].values.size()
                                     ? record.analog[k].values[i] : 0.0;
                // a missing value: an empty field, 99999 in 1991
                if (std::isnan(v)) dat << (r1991 ? ",99999" : ",");
                else dat << "," << std::llround((v - scales[k].b) / scales[k].a);
            }
            for (std::size_t k = 0; k < D; ++k) {
                const int st = static_cast<std::size_t>(i) < record.digital[k].states.size()
                                   ? record.digital[k].states[i] : 0;
                dat << "," << st;
            }
            dat << EOL;
        }
        return;
    }

    std::ofstream dat(dat_out, std::ios::binary);
    if (!dat.is_open()) throw std::runtime_error("cannot write " + dat_out);
    for (long i = 0; i < N; ++i) {
        put<uint32_t>(dat, static_cast<uint32_t>(i + 1));
        put<uint32_t>(dat, static_cast<uint32_t>(std::llround(i * step * 1e6 / timemult)));
        for (std::size_t k = 0; k < A; ++k) {
            const double v = static_cast<std::size_t>(i) < record.analog[k].values.size()
                                 ? record.analog[k].values[i] : 0.0;
            if (is_float) {
                put<float>(dat, static_cast<float>(v));
            } else if (std::isnan(v)) {  // missing: 0x8000, 0x80000000
                if (is_int32) put<int32_t>(dat, std::numeric_limits<int32_t>::min());
                else put<int16_t>(dat, static_cast<int16_t>(-32768));
            } else {
                const double r = std::max(-limit, std::min(limit, std::round((v - scales[k].b) / scales[k].a)));
                if (is_int32) put<int32_t>(dat, static_cast<int32_t>(r));
                else put<int16_t>(dat, static_cast<int16_t>(r));
            }
        }
        for (std::size_t w = 0; w < words; ++w) {
            uint16_t value = 0;
            for (int bit = 0; bit < 16; ++bit) {
                const std::size_t idx = w * 16 + bit;
                if (idx < D && static_cast<std::size_t>(i) < record.digital[idx].states.size()
                    && record.digital[idx].states[i]) {
                    value |= static_cast<uint16_t>(1u << bit);
                }
            }
            put<uint16_t>(dat, value);
        }
    }
}

void writeCff(const std::string& path, const WriteRecord& record, const std::string& dat_format,
              const std::string& hdr, std::vector<std::string>* notes) {
    WriteRecord rec = record;
    rec.revision = "2013";  // CFF exists from C37.111-2013 on
    const std::string tmp = path + ".part";
    std::string cfg_path, dat_path;
    writeComtrade(tmp, rec, dat_format, cfg_path, dat_path, notes);
    auto slurp = [](const std::string& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string cfg = slurp(cfg_path), dat = slurp(dat_path);
    std::remove(cfg_path.c_str());
    std::remove(dat_path.c_str());

    std::ofstream out(path, std::ios::binary);
    if (!out.is_open()) throw std::runtime_error("cannot write " + path);
    out << "--- file type: CFG ---" << EOL << cfg;
    out << "--- file type: INF ---" << EOL;
    out << "--- file type: HDR ---" << EOL;
    if (!hdr.empty()) {
        // the header text with CR LF line ends, whatever the source used
        std::string line;
        for (char c : hdr) {
            if (c == '\r') continue;
            if (c == '\n') { out << line << EOL; line.clear(); } else line += c;
        }
        if (!line.empty()) out << line << EOL;
    }
    // an ASCII DAT is text to the end; a binary one says its bytes
    if (dat_format == "ascii")
        out << "--- file type: DAT ASCII ---" << EOL;
    else
        out << "--- file type: DAT "
            << (dat_format == "float32" ? "FLOAT32" : dat_format == "int32" ? "BINARY32" : "BINARY") << ": "
            << dat.size() << " ---" << EOL;
    out.write(dat.data(), static_cast<std::streamsize>(dat.size()));
}

}  // namespace io
