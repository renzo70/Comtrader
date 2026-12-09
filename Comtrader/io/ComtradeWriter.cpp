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
    long rmin = 0;
    long rmax = 0;
};

void minmax(const std::vector<double>& v, double& mn, double& mx) {
    mn = std::numeric_limits<double>::max();
    mx = std::numeric_limits<double>::lowest();
    for (double x : v) {
        mn = std::min(mn, x);
        mx = std::max(mx, x);
    }
    if (v.empty()) { mn = 0; mx = 0; }
}

constexpr const char* EOL = "\r\n";

template <typename T>
void put(std::ofstream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

}  // namespace

void writeComtrade(const std::string& prefix, const WriteRecord& record,
                   const std::string& dat_format, std::string& cfg_out, std::string& dat_out) {
    const bool is_float = dat_format == "float32";
    const bool is_ascii = dat_format == "ascii";
    const bool is_int16 = dat_format == "int16";
    if (!is_float && !is_ascii && !is_int16) {
        throw std::runtime_error("dat format must be float32, int16 or ascii");
    }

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
            s.rmin = static_cast<long>(std::floor(mn));
            s.rmax = static_cast<long>(std::ceil(mx));
        } else {
            const Json& c = record.analog[k].comtrade;
            if (c.getValue("a") != nullptr) {  // raw channel: reuse original a,b (exact round-trip)
                s.a = c.getDouble("a", 1.0);
                s.b = c.getDouble("b", 0.0);
            } else {                            // derived: quantize over the range
                const double range = mx - mn;
                s.a = range > 0 ? range / 65534.0 : 1.0;
                s.b = (mx + mn) / 2.0;
            }
            s.rmin = std::lround((mn - s.b) / s.a);
            s.rmax = std::lround((mx - s.b) / s.a);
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
    cfg << record.station << "," << record.device << "," << record.revision << EOL;
    cfg << (A + D) << "," << A << "A," << D << "D" << EOL;
    for (std::size_t k = 0; k < A; ++k) {
        const WriteChannel& ch = record.analog[k];
        const Json& c = ch.comtrade;
        const Scale& s = scales[k];
        cfg << (k + 1) << "," << ch.name << ","
            << c.getString("ph", "") << "," << c.getString("ccbm", "") << ","
            << (ch.unit.empty() ? c.getString("uu", "") : ch.unit) << ","
            << s.a << "," << s.b << "," << c.getDouble("skew", 0.0) << ","
            << s.rmin << "," << s.rmax << ","
            // a 1991 cfg has no ratio: 1:1, never 0
            << (c.getDouble("primary", 1.0) > 0 ? c.getDouble("primary", 1.0) : 1.0) << ","
            << (c.getDouble("secondary", 1.0) > 0 ? c.getDouble("secondary", 1.0) : 1.0) << ","
            << (c.getString("ps", "P").empty() ? "P" : c.getString("ps", "P")) << EOL;
    }
    for (std::size_t k = 0; k < D; ++k) {
        const WriteDigital& d = record.digital[k];
        const Json& c = d.comtrade;
        cfg << (k + 1) << "," << d.name << ","  // Dn counts the status channels from 1
            << c.getString("ph", "") << "," << c.getString("ccbm", "") << ","
            << static_cast<int>(c.getDouble("y", 0.0)) << EOL;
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
    cfg << (record.first_sample.empty() ? no_date : record.first_sample) << EOL;
    cfg << (record.trigger.empty() ? (record.first_sample.empty() ? no_date : record.first_sample)
                                   : record.trigger) << EOL;
    cfg << (is_ascii ? "ASCII" : is_float ? "FLOAT32" : "BINARY") << EOL;
    cfg << 1 << EOL;  // timemult
    if (record.revision == "2013") {
        // time_code,local_code: the stamps' offset from UTC, unknown here;
        // tmq_code,leapsec: no time quality reported, no leap second
        cfg << "0,0" << EOL;
        cfg << "0,0" << EOL;
    }
    cfg.close();

    // --- .dat ---
    dat_out = prefix + ".dat";
    const std::size_t words = (D + 15) / 16;
    if (is_ascii) {
        std::ofstream dat(dat_out, std::ios::binary);
        if (!dat.is_open()) throw std::runtime_error("cannot write " + dat_out);
        for (long i = 0; i < N; ++i) {
            const long t_us = std::lround(i * step * 1e6);
            dat << (i + 1) << "," << t_us;
            for (std::size_t k = 0; k < A; ++k) {
                const double v = static_cast<std::size_t>(i) < record.analog[k].values.size()
                                     ? record.analog[k].values[i] : 0.0;
                dat << "," << std::lround((v - scales[k].b) / scales[k].a);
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
        put<uint32_t>(dat, static_cast<uint32_t>(std::lround(i * step * 1e6)));
        for (std::size_t k = 0; k < A; ++k) {
            const double v = static_cast<std::size_t>(i) < record.analog[k].values.size()
                                 ? record.analog[k].values[i] : 0.0;
            if (is_float) {
                put<float>(dat, static_cast<float>(v));
            } else {
                long raw = std::lround((v - scales[k].b) / scales[k].a);
                raw = std::max<long>(-32767, std::min<long>(32767, raw));
                put<int16_t>(dat, static_cast<int16_t>(raw));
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
              const std::string& hdr) {
    if (dat_format == "ascii") throw std::runtime_error("a .cff here carries binary samples: --dat float32 or int16");
    WriteRecord rec = record;
    rec.revision = "2013";  // CFF exists from C37.111-2013 on
    const std::string tmp = path + ".part";
    std::string cfg_path, dat_path;
    writeComtrade(tmp, rec, dat_format, cfg_path, dat_path);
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
    out << "--- file type: DAT " << (dat_format == "float32" ? "FLOAT32" : "BINARY") << ": "
        << dat.size() << " ---" << EOL;
    out.write(dat.data(), static_cast<std::streamsize>(dat.size()));
}

}  // namespace io
