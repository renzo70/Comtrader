#include "io/ComtradeWriter.hpp"
#include "io/CfgText.hpp"
#include "core/CivilTime.hpp"

#include <cmath>
#include <filesystem>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace io {

using namespace detail;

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

template <typename T>
void put(std::ofstream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

}  // namespace

namespace detail {

namespace {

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

}  // namespace

void checkRevision(const std::string& rev, const std::string& dat_format) {
    const bool is_float = dat_format == "float32", is_int32 = dat_format == "int32";
    if (!is_float && !is_int32 && dat_format != "ascii" && dat_format != "int16") {
        throw std::runtime_error("dat format must be float32, int32, int16 or ascii");
    }
    if (rev != "1991" && rev != "1999" && rev != "2013") {
        throw std::runtime_error("COMTRADE revision must be 1991, 1999 or 2013, not '" + rev + "'");
    }
    if ((is_float || is_int32) && rev != "2013") {
        throw std::runtime_error(std::string(is_float ? "FLOAT32" : "BINARY32") + " samples are C37.111-2013's: with --rev "
                                 + rev + ", --dat int16 or ascii");
    }
}

// A stamp counts microseconds times timemult in 32 bits: a record past 71
// minutes needs a multiplier, the least power of ten that fits it
double timeMultiplier(double samples, double step, const std::string& rev) {
    double timemult = 1.0;
    const double last_us = samples > 1 ? (samples - 1) * step * 1e6 : 0.0;
    while (last_us / timemult > 4294967294.0) timemult *= 10.0;
    if (timemult > 1.0 && rev == "1991")
        throw std::runtime_error("the record lasts " + std::to_string(last_us * 1e-6)
                                 + " s: 1991's time stamps, with no multiplier, end at 4294 s; --rev 1999 or 2013");
    return timemult;
}

void noteFileName(const std::string& prefix, const std::string& rev, std::vector<std::string>* notes) {
    if (rev != "1999" || !notes) return;
    const std::string name = std::filesystem::path(prefix).filename().string();
    if (name.size() > 8 || name.find_first_of(" .") != std::string::npos)
        notes->push_back("'" + name + "' is not a DOS name of 8 characters, which C37.111-1999 asks for (3)");
}

void writeCfg(const std::string& path, const CfgText& t, std::vector<std::string>* notes) {
    const std::string& rev = t.revision;
    const bool r1991 = rev == "1991", r1999 = rev == "1999";
    if (t.analog.empty() && t.digital.empty())
        throw std::runtime_error("a record of no channel: a .cfg counts one at least (TT, 5.3.2)");
    if (t.samples < 1)
        throw std::runtime_error("a record of no sample: a .cfg counts one at least (endsamp, 5.3.6)");
    auto note = [&](const std::string& n) { if (notes) notes->push_back(n); };
    // A text field as C37.111 lets it be: no comma (the separator) and no
    // line end, and in 2013 no longer than its field
    // and in 1999 also no longer than its field, and in ASCII: a character
    // past it is a '?' (5.3, 3.2)
    auto field = [&](const std::string& text, std::size_t max, const std::string& what) {
        std::string out;
        for (char c : text) {
            const unsigned char u = static_cast<unsigned char>(c);
            if (r1999 && u >= 0x80) {
                if (u >= 0xC0) out += '?';  // a UTF-8 character's first byte; the rest go
            } else {
                out += c == ',' ? '_' : (c == '\r' || c == '\n') ? ' ' : c;
            }
        }
        if (!r1991 && out.size() > max) out.resize(max);
        if (out != text) note(what + " '" + text + "' written as '" + out + "'");
        return out;
    };
    // from 1999 on the unit is critical, one character at least (5.3.3): a
    // signal without one (a control's output, a ratio) says '-'
    auto unit = [&](const std::string& text, const std::string& channel) {
        std::string out = field(text, 32, "unit");
        if (!r1991 && out.find_first_not_of(' ') == std::string::npos) {
            note(channel + ": no unit, written as '-'");
            out = "-";
        }
        return out;
    };
    // P or S, one character (5.3.3)
    auto primarySecondary = [&](const std::string& ps, const std::string& channel) {
        if (ps.empty()) return std::string("P");
        if (ps == "P" || ps == "p" || ps == "S" || ps == "s") return ps;
        note(channel + ": P/S '" + ps + "' written as 'P'");
        return std::string("P");
    };
    // 1999's dates have the fraction to the microsecond, six digits (5.3.7)
    auto date = [&](const std::string& d, const std::string& what) {
        if (!r1999) return d;
        const civil::Time t = civil::parse(d);
        if (!t.ok) return d;
        const std::string out = civil::format(t);
        if (out != d) note(what + " '" + d + "' written as '" + out + "'");
        return out;
    };
    // C37.111 ends every line with CR LF: binary mode and an explicit
    // "\r\n", so the bytes are the same whatever system writes them
    std::ofstream cfg(path, std::ios::binary);
    if (!cfg.is_open()) throw std::runtime_error("cannot write " + path);
    // a and b scale every int16 sample: 6 digits would move the values
    cfg.precision(12);
    // 1991 has no revision year on its first line
    cfg << field(t.station, 64, "station") << "," << field(t.device, 64, "device");
    if (!r1991) cfg << "," << rev;
    cfg << EOL;
    cfg << (t.analog.size() + t.digital.size()) << "," << t.analog.size() << "A," << t.digital.size() << "D" << EOL;
    for (std::size_t k = 0; k < t.analog.size(); ++k) {
        const CfgAnalog& c = t.analog[k];
        cfg << (k + 1) << "," << field(c.name, 64, "channel") << "," << field(c.ph, 2, "phase") << ","
            << field(c.ccbm, 64, "ccbm") << "," << unit(c.unit, c.name) << "," << c.a << "," << c.b << ","
            << c.skew << "," << c.rmin << "," << c.rmax;
        // the ratio and P/S are from 1999 on; a source without them, 1:1, P
        if (!r1991)
            cfg << "," << (c.primary > 0 ? c.primary : 1.0) << "," << (c.secondary > 0 ? c.secondary : 1.0) << ","
                << primarySecondary(c.ps, c.name);
        cfg << EOL;
    }
    for (std::size_t k = 0; k < t.digital.size(); ++k) {
        const CfgDigital& d = t.digital[k];
        cfg << (k + 1) << "," << field(d.name, 64, "channel") << ",";  // Dn counts the status channels from 1
        if (!r1991)  // from 1999
            cfg << field(d.ph, 2, "phase") << "," << field(d.ccbm, 64, "ccbm") << ",";
        // the normal state, 0 or 1 (5.3.4)
        if (d.y != 0 && d.y != 1) note(d.name + ": normal state " + std::to_string(d.y) + " written as 1");
        cfg << (d.y != 0 ? 1 : 0) << EOL;
    }
    // the rates to a float's 7 digits: a .pl4 step of 1e-5 in float32 is not
    // a rate of 100000.0025 Hz
    cfg.precision(7);
    cfg << t.line_frequency << EOL;
    cfg << 1 << EOL;  // nrates
    cfg << t.sample_rate << "," << t.samples << EOL;
    // a simulation has no wall clock: the .cfg still needs both dates, so
    // write the epoch (dd/mm/yyyy,hh:mm:ss.ssssss), which reads as "no date"
    const std::string no_date = "01/01/1970,00:00:00.000000";
    const std::string first = t.first_sample.empty() ? no_date : t.first_sample;
    const std::string trigger = t.trigger.empty() ? first : t.trigger;
    cfg << (r1991 ? date1991(first) : date(first, "first sample's time")) << EOL;
    cfg << (r1991 ? date1991(trigger) : date(trigger, "trigger's time")) << EOL;
    cfg << t.dat_type << EOL;
    if (!r1991) cfg << t.timemult << EOL;  // timemult, from 1999 on
    if (rev == "2013") {
        // time_code,local_code: the stamps' offset from UTC, the source's
        // where it gave them (a 2013 record), else 0; tmq_code,leapsec:
        // the source's, else no quality reported and no leap second
        auto or0 = [](const std::string& v) { return v.empty() ? std::string("0") : v; };
        cfg << or0(t.time_code) << "," << or0(t.local_code) << EOL;
        cfg << or0(t.tmq_code) << "," << or0(t.leapsec) << EOL;
    }
    if (!cfg.good()) throw std::runtime_error("cannot write " + path);
}

}  // namespace detail

void writeComtrade(const std::string& prefix, const WriteRecord& record,
                   const std::string& dat_format, std::string& cfg_out, std::string& dat_out,
                   std::vector<std::string>* notes) {
    const bool is_float = dat_format == "float32";
    const bool is_ascii = dat_format == "ascii";
    const bool is_int32 = dat_format == "int32";
    const std::string& rev = record.revision;
    checkRevision(rev, dat_format);
    // the largest integer a sample may be: -limit - 1 marks a missing one
    const double limit = is_int32 ? 2147483647.0 : 32767.0;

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

    const double timemult = timeMultiplier(N, step, rev);

    // --- .cfg ---
    CfgText t;
    t.station = record.station;
    t.device = record.device;
    t.revision = rev;
    t.line_frequency = record.line_frequency;
    t.sample_rate = record.sample_rate;
    t.samples = N;
    t.first_sample = record.first_sample;
    t.trigger = record.trigger;
    t.dat_type = is_ascii ? "ASCII" : is_float ? "FLOAT32" : is_int32 ? "BINARY32" : "BINARY";
    t.timemult = timemult;
    t.time_code = record.time_code;
    t.local_code = record.local_code;
    t.tmq_code = record.tmq_code;
    t.leapsec = record.leapsec;
    for (std::size_t k = 0; k < A; ++k) {
        const WriteChannel& ch = record.analog[k];
        const Json& c = ch.comtrade;
        const Scale& s = scales[k];
        t.analog.push_back({ch.name, c.getString("ph", ""), c.getString("ccbm", ""),
                            ch.unit.empty() ? c.getString("uu", "") : ch.unit, s.a, s.b, c.getDouble("skew", 0.0),
                            s.rmin, s.rmax, c.getDouble("primary", 1.0), c.getDouble("secondary", 1.0),
                            c.getString("ps", "P")});
    }
    for (std::size_t k = 0; k < D; ++k) {
        const Json& c = record.digital[k].comtrade;
        t.digital.push_back({record.digital[k].name, c.getString("ph", ""), c.getString("ccbm", ""),
                             static_cast<int>(c.getDouble("y", 0.0))});
    }
    noteFileName(prefix, rev, notes);
    cfg_out = prefix + ".cfg";
    writeCfg(cfg_out, t, notes);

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
                // a missing value: 99999 in 1991 and 1999 (6.3), an empty field in 2013
                if (std::isnan(v)) dat << (rev == "2013" ? "," : ",99999");
                else dat << "," << std::llround((v - scales[k].b) / scales[k].a);
            }
            for (std::size_t k = 0; k < D; ++k) {
                const int st = static_cast<std::size_t>(i) < record.digital[k].states.size()
                                   ? record.digital[k].states[i] : 0;
                dat << "," << st;
            }
            dat << EOL;
        }
        if (rev == "1999") dat << '\x1a';  // the end of the file (6.3)
        if (!dat.good()) throw std::runtime_error("cannot write " + dat_out);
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
