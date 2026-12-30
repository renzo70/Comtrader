// libcomtrade alone, as a recorder's program uses it: a record written a
// sample at a time (io::ComtradeStream), against the same record written at
// once (io::writeComtrade), byte for byte, in every revision and .dat type;
// read back by the library's own reader; and what it refuses. Links nothing
// of Comtrader but libcomtrade.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/Comtrade.hpp"
#include "io/ComtradeStream.hpp"
#include "io/ComtradeWriter.hpp"

namespace fs = std::filesystem;

static int fails = 0;
static void check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    fails += !ok;
}

static std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// whether `f` throws, its message holding `part`
static bool throws(const std::function<void()>& f, const std::string& part) {
    try {
        f();
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(part) != std::string::npos) return true;
        std::printf("      (threw: %s)\n", e.what());
        return false;
    }
    return false;
}

// A line of the .cfg, from 0
static std::string cfgLine(const std::string& cfg, int n) {
    std::istringstream in(slurp(cfg));
    std::string line;
    for (int i = 0; i <= n && std::getline(in, line); ++i) {}
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

// The record of every test: 60 Hz at 4800 Hz, three cycles; a voltage, a
// current with three samples missing, and a channel with values only in
// part; 18 digitals (two words of a binary .dat), each changing once.
constexpr double kRate = 4800.0;
constexpr int kN = 240;
static const char* kFirst = "15/07/2024,10:00:00.000000";

struct Data {
    std::vector<std::vector<double>> analog;
    std::vector<std::vector<int>> digital;
};

static Data makeData() {
    Data d;
    d.analog.assign(3, std::vector<double>(kN));
    for (int i = 0; i < kN; ++i) {
        const double w = 2 * 3.141592653589793 * 60.0 * i / kRate;
        d.analog[0][i] = 93.9 * std::sin(w);
        d.analog[1][i] = i < 120 ? 400.0 * std::sin(w - 0.5) : 3200.0 * std::sin(w - 1.4) + 900.0 * std::exp(-(i - 120) / 120.0);
        d.analog[2][i] = i % 7 == 0 ? NAN : 0.25 * i;
    }
    d.analog[1][130] = d.analog[1][131] = d.analog[1][132] = NAN;
    d.digital.assign(18, std::vector<int>(kN, 0));
    for (int k = 0; k < 18; ++k)
        for (int i = 125 + 4 * k; i < kN; ++i) d.digital[k][i] = 1;
    return d;
}

static void range(const std::vector<double>& v, double& lo, double& hi) {
    lo = 1e300;
    hi = -1e300;
    for (double x : v)
        if (!std::isnan(x)) { lo = std::min(lo, x); hi = std::max(hi, x); }
}

static const char* kName[3] = {"VA", "IA", "RAMP"};
static const char* kUnit[3] = {"kV", "A", "pu"};
static const char* kPh[3] = {"A", "A", ""};

static void writeAtOnce(const std::string& prefix, const Data& d, const std::string& rev, const std::string& type) {
    io::WriteRecord r;
    r.station = "BAY 1";
    r.device = "REC-01";
    r.revision = rev;
    r.line_frequency = 60.0;
    r.samples = kN;
    r.sample_rate = kRate;
    r.first_sample = kFirst;
    r.trigger = "15/07/2024,10:00:00.025000";   // sample 120
    for (int k = 0; k < 3; ++k) {
        io::WriteChannel c;
        c.name = kName[k];
        c.unit = kUnit[k];
        c.values = d.analog[k];
        c.comtrade = ctjson::Json::object();
        c.comtrade.put("ph", kPh[k]);
        c.comtrade.put("ccbm", "LINE 1");
        c.comtrade.put("primary", 1000.0);
        c.comtrade.put("secondary", 1.0);
        c.comtrade.put("ps", "P");
        r.analog.push_back(c);
    }
    for (int k = 0; k < 18; ++k) {
        io::WriteDigital c;
        c.name = "DI" + std::to_string(k + 1);
        c.states = d.digital[k];
        c.comtrade = ctjson::Json::object();
        c.comtrade.put("y", k == 0 ? 1 : 0);
        r.digital.push_back(c);
    }
    std::string cfg, dat;
    io::writeComtrade(prefix, r, type, cfg, dat);
}

static io::StreamHeader header(const Data& d, const std::string& rev, const std::string& type) {
    io::StreamHeader h;
    h.station = "BAY 1";
    h.device = "REC-01";
    h.revision = rev;
    h.dat_format = type;
    h.line_frequency = 60.0;
    h.sample_rate = kRate;
    h.first_sample = kFirst;
    for (int k = 0; k < 3; ++k) {
        io::StreamAnalog c;
        c.name = kName[k];
        c.unit = kUnit[k];
        c.ph = kPh[k];
        c.ccbm = "LINE 1";
        c.primary = 1000.0;
        range(d.analog[k], c.min, c.max);   // a converter's full scale; here the record's own
        h.analog.push_back(c);
    }
    for (int k = 0; k < 18; ++k) h.digital.push_back({"DI" + std::to_string(k + 1), "", "", k == 0 ? 1 : 0});
    return h;
}

static void writeBySample(const std::string& prefix, const Data& d, const io::StreamHeader& h) {
    io::ComtradeStream s(prefix, h);
    std::vector<double> a(3);
    std::vector<int> b(18);
    for (int i = 0; i < kN; ++i) {
        for (int k = 0; k < 3; ++k) a[k] = d.analog[k][i];
        for (int k = 0; k < 18; ++k) b[k] = d.digital[k][i];
        s.sample(a, b);
        if (i == 150) s.trigger(120);   // said after it, as a recorder knows it
    }
    s.close();
}

// The record's analog channels as the library reads them, in physical units
static std::vector<std::vector<double>> readBack(const std::string& prefix, ExportResult& result) {
    Comtrade c(prefix + ".cfg", prefix + ".dat");
    c.read_cfg();
    std::vector<std::vector<double>> out(c.getAnalogChannelCount());
    const std::function<void(const std::vector<double>&)> sink = [&](const std::vector<double>& v) {
        for (std::size_t k = 0; k < v.size(); ++k) out[k].push_back(v[k]);
    };
    std::ostringstream unused, digital;
    result = c.exportSignals(unused, digital, {}, {}, "start", 0.0, 0.0, &sink);
    return out;
}

int main() {
    const fs::path dir = fs::temp_directory_path() / ("comtrade_stream_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    const Data d = makeData();
    try {
        const char* combos[][2] = {{"1991", "int16"}, {"1991", "ascii"}, {"1999", "int16"}, {"1999", "ascii"},
                                   {"2013", "int16"}, {"2013", "ascii"}, {"2013", "int32"}, {"2013", "float32"}};
        for (auto& c : combos) {
            const std::string rev = c[0], type = c[1], tag = rev + " " + type;
            const std::string once = (dir / ("once_" + rev + type)).string();
            const std::string each = (dir / ("each_" + rev + type)).string();
            writeAtOnce(once, d, rev, type);
            writeBySample(each, d, header(d, rev, type));
            check(slurp(once + ".cfg") == slurp(each + ".cfg"), tag + ": the .cfg, as the record written at once");
            check(slurp(once + ".dat") == slurp(each + ".dat"), tag + ": the .dat, byte for byte");

            ExportResult r;
            const auto back = readBack(each, r);
            bool close = back.size() == 3, missing = true;
            for (int k = 0; k < 3 && close; ++k) {
                double lo, hi;
                range(d.analog[k], lo, hi);
                // half a step of the scale: the range over 2 * 32766 (or
                // 2 * 2147483646), and a little more: the .cfg gives a and b
                // to 12 digits; a float's 24 bits
                const double half = (hi - lo) / (2.0 * (type == "int32" ? 2147483646.0 : 32766.0)) / 2.0;
                close = back[k].size() == static_cast<std::size_t>(kN);
                for (int i = 0; i < kN && close; ++i) {
                    const double want = d.analog[k][i];
                    if (std::isnan(want)) missing = missing && std::isnan(back[k][i]);
                    else if (!(close = std::fabs(back[k][i] - want)
                                 <= (type == "float32" ? std::fabs(want) * 1.2e-7 : half * 1.05) + 1e-12)) std::printf("      %s[%d] %.12g, read %.12g (half a step %.3g)\n", kName[k], i, want, back[k][i], half);
                }
            }
            check(close, tag + ": read back, every value within half a step");
            check(missing, tag + ": the missing values read as missing");
            bool digital = r.digital_summary.size() == 18;
            for (int k = 0; k < 18 && digital; ++k)
                digital = r.digital_summary[k].initial == 0 && r.digital_summary[k].changes == 1
                          && std::fabs(r.digital_summary[k].first_rising - (125 + 4 * k) / kRate) < 1e-9;
            check(digital, tag + ": the 18 digitals, each changing at its sample");
        }

        // a scale said as a and b: a converter's counts, written as they are
        {
            io::StreamHeader h;
            h.revision = "1999";
            h.dat_format = "int16";
            h.sample_rate = 1000;
            io::StreamAnalog c;
            c.name = "IA";
            c.a = 0.5;
            c.b = -2.0;
            h.analog.push_back(c);
            io::ComtradeStream s((dir / "counts").string(), h);
            for (int i = -3; i <= 3; ++i) s.sample({0.5 * i * 100 - 2.0});
            s.close();
            check(cfgLine(s.cfg(), 2) == "1,IA,,,-,0.5,-2,0,-300,300,1,1,P", "a and b said: the counts, -300 to 300 (no unit: '-' in 1999)");
        }

        // a value past the range: written at its end, and said
        {
            io::StreamHeader h;
            h.dat_format = "int16";
            h.sample_rate = 1000;
            io::StreamAnalog c;
            c.name = "IA";
            c.min = -10;
            c.max = 10;
            h.analog.push_back(c);
            io::ComtradeStream s((dir / "past").string(), h);
            s.sample({5.0});
            s.sample({25.0});
            s.sample({-40.0});
            std::vector<std::string> notes;
            s.close(&notes);
            // (and its unit, which it does not say: '-' from 1999 on)
            check(notes.size() == 2 && notes[0] == "IA: 2 samples past its range, written at its end" &&
                      notes[1] == "IA: no unit, written as '-'",
                  "past the range: written at its end, and said");
            check(cfgLine(s.cfg(), 2).find(",-32767,32767,") != std::string::npos, "its .cfg range, the ends");
        }

        // the trigger past midnight and past the year
        {
            io::StreamHeader h;
            h.sample_rate = 1000;
            h.first_sample = "31/12/2024,23:59:59.999000";
            h.digital.push_back({"TRIP"});
            io::ComtradeStream s((dir / "midnight").string(), h);
            for (int i = 0; i < 20; ++i) s.sample(std::vector<double>{}, {0});
            s.trigger(10);
            s.close();
            check(cfgLine(s.cfg(), 6) == "31/12/2024,23:59:59.999000" && cfgLine(s.cfg(), 7) == "01/01/2025,00:00:00.009000",
                  "the trigger 10 ms on, in the next year");
            check(cfgLine(s.cfg(), 5) == "1000,20", "20 samples counted");
        }

        // a record of hours: its stamps in tens of microseconds
        {
            io::StreamHeader h;
            h.sample_rate = 1000;
            h.longest = 5 * 3600;
            io::StreamAnalog c;
            c.name = "V";
            h.analog.push_back(c);
            io::ComtradeStream s((dir / "hours").string(), h);
            for (int i = 0; i < 3; ++i) s.sample({1.0 * i});
            s.close();
            check(cfgLine(s.cfg(), 9) == "10", "5 hours: a time multiplier of 10");
            const std::string dat = slurp(s.dat());
            unsigned stamp = 0;
            std::memcpy(&stamp, dat.data() + 2 * 12 + 4, 4);
            check(stamp == 200, "the third sample stamped 200 (2000 us)");
        }

        // left open: closed when it goes
        {
            {
                io::StreamHeader h;
                h.sample_rate = 1000;
                h.digital.push_back({"TRIP"});
                io::ComtradeStream s((dir / "open").string(), h);
                s.sample(std::vector<double>{}, {0});
            }
            check(cfgLine((dir / "open.cfg").string(), 5) == "1000,1", "left open: its .cfg written as it goes");
        }

        // what it refuses
        io::StreamHeader h;
        h.sample_rate = 1000;
        h.digital.push_back({"TRIP"});
        check(throws([&] { auto g = h; g.revision = "1999"; io::ComtradeStream((dir / "x").string(), g); },
                     "FLOAT32 samples are C37.111-2013's"),
              "float32 in 1999: refused");
        check(throws([&] { auto g = h; g.sample_rate = 0; io::ComtradeStream((dir / "x").string(), g); },
                     "needs its sampling rate"),
              "no sampling rate: refused");
        check(throws([&] { auto g = h; g.first_sample = "2024-07-15 10:00"; io::ComtradeStream((dir / "x").string(), g); },
                     "is not dd/mm/yyyy"),
              "a first sample's time in another form: refused");
        check(throws([&] {
                  auto g = h;
                  g.dat_format = "int16";
                  g.analog.push_back({"IA"});
                  io::ComtradeStream((dir / "x").string(), g);
              }, "IA: an int16 .dat needs the channel's scale"),
              "an int16 channel with no scale: refused");
        check(throws([&] { auto g = h; g.revision = "1991"; g.dat_format = "int16"; g.longest = 5000;
                           io::ComtradeStream((dir / "x").string(), g); }, "1991's time stamps"),
              "1991 past 4294 s: refused");
        check(throws([&] {
                  auto g = h;
                  g.analog.push_back({"IA"});
                  io::ComtradeStream s((dir / "x").string(), g);
                  s.sample({1.0, 2.0});
              }, "a sample of 2 analog and 0 digital values, for a record of 1 and 1"),
              "a sample of the wrong size: refused");
        check(throws([&] {
                  io::ComtradeStream s((dir / "x").string(), h);
                  s.sample(std::vector<double>{}, {0});
                  s.close();
                  s.sample(std::vector<double>{}, {0});
              }, "is closed"),
              "a sample after close: refused");
        check(throws([&] { auto g = h; g.digital.clear(); io::ComtradeStream((dir / "x").string(), g); },
                     "a record of no channel"),
              "no channel (TT 0): refused");
        check(throws([&] {
                  io::ComtradeStream s((dir / "x").string(), h);
                  s.close();
              }, "has no sample"),
              "closed with no sample (endsamp 0): refused");
        // 1999: an ASCII .dat ends with 0x1A, a missing value is 99999, the
        // dates have six decimals, the texts are ASCII
        {
            io::StreamHeader g;
            g.revision = "1999";
            g.dat_format = "ascii";
            g.sample_rate = 1000;
            g.first_sample = "15/07/2024,10:00:00.123456789";
            io::StreamAnalog c;
            c.name = "I\xc3\xb1" "A";
            c.unit = "A";
            c.ps = "X";
            c.min = -10;
            c.max = 10;
            g.analog.push_back(c);
            io::ComtradeStream s((dir / "r1999").string(), g);
            s.sample({1.0});
            s.sample({std::nan("")});
            std::vector<std::string> notes;
            s.close(&notes);
            const std::string dat = slurp(s.dat());
            check(!dat.empty() && dat.back() == '\x1a', "1999 ASCII: the .dat ends with 0x1A");
            check(dat.find("\r\n2,1000,99999\r\n") != std::string::npos, "1999 ASCII: a missing value is 99999");
            check(cfgLine(s.cfg(), 2).rfind("1,I?A,,,A,", 0) == 0 && cfgLine(s.cfg(), 2).back() == 'P',
                  "1999: a name in ASCII, P/S P or S: " + cfgLine(s.cfg(), 2));
            check(cfgLine(s.cfg(), 6) == "15/07/2024,10:00:00.123457", "1999: the first sample's time to the microsecond");
            check(notes.size() >= 3, "1999: the changes noted");
        }
        check(throws([&] { io::ComtradeStream((dir / "no/such/dir/x").string(), h); }, "cannot write"),
              "a place it cannot write: refused");
    } catch (const std::exception& e) {
        std::printf("FAIL  threw: %s\n", e.what());
        ++fails;
    }
    fs::remove_all(dir);
    std::printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
