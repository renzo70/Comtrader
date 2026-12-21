// The readers of other formats than COMTRADE (CSV, MATLAB), through the
// library's front door (comtrader::Record::open), on files the test writes
// as their makers do: a CSV as a European spreadsheet saves it, one with
// dates and times, one bare; MATLAB files of level 4, 5 (both byte orders)
// and 7 (compressed), a Simulink "structure with time", the header of a 7.3.
// The inflate is tried on the three kinds of block. With the program's path,
// the command too: a CSV analyzed without a project, and one exported to
// COMTRADE with its digital where it was.
//
//     test_formats DIR [COMTRADER]
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "draw/Deflate.hpp"
#include "io/Import.hpp"
#include "io/Inflate.hpp"
#include "io/PowerFactoryReader.hpp"
#include "io/PscadReader.hpp"
#include "lib/Record.hpp"

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#endif

namespace fs = std::filesystem;

static int fails = 0;
static void check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    fails += !ok;
}

// the message an action throws, or "" if it throws none
static std::string thrown(const std::function<void()>& f) {
    try {
        f();
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}

static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

// ---- the waveforms: a 50 Hz line, a to ground at 0, the trip 30 ms on
constexpr double kFs = 4000.0, kF = 50.0, kT0 = -0.05;
constexpr int kN = 1000;
static double tAt(int i) { return kT0 + i / kFs; }
static double wave(int ph, bool current, double t) {
    const double w = 2 * 3.14159265358979323846 * kF, sh = -2.0943951 * ph;
    if (current) return 200 * std::sin(w * t + sh - 0.5) + (ph == 0 && t >= 0 ? 3000 * std::sin(w * t - 1.4) : 0.0);
    return 63.5 * std::sin(w * t + sh) * (ph == 0 && t >= 0 ? 0.4 : 1.0);
}
static int trip(double t) { return t >= 0.03 ? 1 : 0; }

static void write(const fs::path& p, const std::string& s) {
    std::ofstream o(p, std::ios::binary);
    o << s;
}

// ---- a MAT-file of level 5, written as MATLAB does
struct Mat5 {
    bool be = false;
    std::string u32(std::uint32_t v) const {
        std::string s(4, '\0');
        for (int i = 0; i < 4; ++i) s[be ? 3 - i : i] = static_cast<char>((v >> (8 * i)) & 0xFF);
        return s;
    }
    std::string f64(double d) const {
        std::uint64_t b;
        std::memcpy(&b, &d, 8);
        std::string s(8, '\0');
        for (int i = 0; i < 8; ++i) s[be ? 7 - i : i] = static_cast<char>((b >> (8 * i)) & 0xFF);
        return s;
    }
    std::string elem(std::uint32_t type, const std::string& data) const {
        std::string s = u32(type) + u32(static_cast<std::uint32_t>(data.size())) + data;
        s.resize((s.size() + 7) / 8 * 8, '\0');
        return s;
    }
    std::string head(int cls, bool logical, std::vector<std::uint32_t> dims, const std::string& name) const {
        std::string d;
        for (std::uint32_t x : dims) d += u32(x);
        return elem(6, u32(static_cast<std::uint32_t>(cls) | (logical ? 0x200u : 0u)) + u32(0)) + elem(5, d) +
               elem(1, name);
    }
    // a double vector (1 x n), or a logical one, or int16
    std::string vec(const std::string& name, const std::vector<double>& v, bool logical = false, bool i16 = false) const {
        std::string data;
        for (double x : v) {
            if (logical) data.push_back(static_cast<char>(x != 0));
            else if (i16) { const auto k = static_cast<std::uint16_t>(static_cast<std::int16_t>(x)); data += be ? std::string{char(k >> 8), char(k & 0xFF)} : std::string{char(k & 0xFF), char(k >> 8)}; }
            else data += f64(x);
        }
        const int cls = logical ? 9 : i16 ? 10 : 6;
        return elem(14, head(cls, logical, {1, static_cast<std::uint32_t>(v.size())}, name) +
                            elem(logical ? 2 : i16 ? 3 : 9, data));
    }
    // a matrix of columns (n x k)
    std::string columns(const std::string& name, const std::vector<std::vector<double>>& cols) const {
        std::string data;
        for (const auto& c : cols) for (double x : c) data += f64(x);
        return elem(14, head(6, false, {static_cast<std::uint32_t>(cols[0].size()), static_cast<std::uint32_t>(cols.size())}, name) +
                            elem(9, data));
    }
    std::string text(const std::string& name, const std::string& t) const {
        std::string data;
        for (char c : t) data += be ? std::string{'\0', c} : std::string{c, '\0'};
        return elem(14, head(4, false, {1, static_cast<std::uint32_t>(t.size())}, name) + elem(4, data));
    }
    // a structure (1 x k): its fields' variables, element by element
    std::string structure(const std::string& name, const std::vector<std::string>& fields, std::uint32_t k,
                          const std::vector<std::string>& items) const {
        std::string names;
        for (const std::string& f : fields) { std::string n = f; n.resize(32, '\0'); names += n; }
        std::string body = head(2, false, {1, k}, name) + elem(5, u32(32)) + elem(1, names);
        for (const std::string& it : items) body += it;
        return elem(14, body);
    }
    std::string file(const std::vector<std::string>& vars, bool compress) const {
        std::string h = "MATLAB 5.0 MAT-file, written by test_formats";
        h.resize(116, ' ');
        h += std::string(8, '\0');
        h += be ? std::string{'\x01', '\x00', 'M', 'I'} : std::string{'\x00', '\x01', 'I', 'M'};
        for (const std::string& v : vars) {
            if (!compress) { h += v; continue; }
            const std::string z = draw::zlibCompress(v);
            h += u32(15) + u32(static_cast<std::uint32_t>(z.size())) + z;
        }
        return h;
    }
};

static std::vector<double> series(const std::function<double(double)>& f) {
    std::vector<double> v(kN);
    for (int i = 0; i < kN; ++i) v[i] = f(tAt(i));
    return v;
}

static double maxDiff(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != b.size()) return INFINITY;
    double m = 0;
    for (std::size_t i = 0; i < a.size(); ++i) m = std::max(m, std::fabs(a[i] - b[i]));
    return m;
}

static double firstEdge(const ctjson::Json& d, const std::string& name) {
    const ctjson::Json* s = d.getValue(name);
    const ctjson::Json* tr = s ? s->getValue("transitions") : nullptr;
    if (tr == nullptr || tr->arrayItems().empty()) return NAN;
    return tr->arrayItems()[0].arrayItems()[0].asDouble(NAN);
}

static std::string run(const std::string& cmd) {
    std::string out;
    if (FILE* p = popen(("( " + cmd + " ) 2>&1").c_str(), "r")) {
        char b[4096];
        std::size_t n;
        while ((n = fread(b, 1, sizeof b, p)) > 0) out.append(b, n);
        pclose(p);
    }
    return out;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_formats DIR [COMTRADER]\n");
        return 2;
    }
    const fs::path dir = argv[1];
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::vector<double> ia = series([](double t) { return wave(0, true, t); });
    const std::vector<double> va = series([](double t) { return wave(0, false, t); });
    const std::vector<double> tr = series([](double t) { return double(trip(t)); });
    const std::vector<double> tt = series([](double t) { return t; });

    try {
        // ---- inflate: a stored block, fixed codes, the codes of its own
        {
            const unsigned char fixed[] = {0x78, 0xda, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8, 0x40,
                                           0x27, 0x01, 0x68, 0x03, 0x08, 0xb1};
            const unsigned char stored[] = {0x78, 0x01, 0x01, 0x09, 0x00, 0xf6, 0xff, 0x61, 0x62, 0x63,
                                            0x61, 0x62, 0x63, 0x61, 0x62, 0x63, 0x11, 0x3d, 0x03, 0x73};
            check(io::inflateZlib(fixed, sizeof fixed) == "hello hello hello hello", "inflate: fixed codes");
            check(io::inflateZlib(stored, sizeof stored) == "abcabcabc", "inflate: a stored block");
            std::string big;
            for (int i = 0; i < 200000; ++i) big += static_cast<char>("comtrade"[i % 8] + (i / 977) % 3);
            const std::string z = draw::zlibCompress(big);
            check(io::inflateZlib(reinterpret_cast<const unsigned char*>(z.data()), z.size()) == big,
                  "inflate: codes of its own, 200 kB");
            std::string bad = z;
            bad[bad.size() - 1] ^= 0x5A;
            check(has(thrown([&] { io::inflateZlib(reinterpret_cast<const unsigned char*>(bad.data()), bad.size()); }), "checksum"),
                  "inflate: a damaged stream is refused");
            check(has(thrown([&] { io::inflateZlib(reinterpret_cast<const unsigned char*>(z.data()), z.size() / 2); }), "damaged"),
                  "inflate: a stream cut short is refused");
        }

        // ---- the time base
        {
            std::vector<double> coarse(3000);
            for (int i = 0; i < 3000; ++i) coarse[i] = std::round(i / 3000.0 * 1e4) / 1e4;  // 4 digits
            const io::TimeBase tb = io::uniformTime(coarse, "t");
            check(tb.rate == 3000.0, "time: printed to 4 digits, still 3000 Hz");
            std::vector<double> gap = coarse;
            gap.erase(gap.begin() + 1500);
            check(has(thrown([&] { io::uniformTime(gap, "t"); }), "from sample 1500 to 1501"), "time: a gap of one sample is found");
        }

        // ---- CSV, as a spreadsheet in Europe saves it
        {
            std::string s = "Recorder export\r\nRate;4 kS/s\r\n\r\nTime;IA;VA;Trip\r\nms;A;kV;\r\n";
            char b[128];
            for (int i = 0; i < kN; ++i) {
                std::snprintf(b, sizeof b, "%.3f;%.4f;%.5f;%d\r\n", tAt(i) * 1e3, ia[i], va[i], trip(tAt(i)));
                for (char* c = b; *c; ++c) if (*c == '.') *c = ',';
                s += b;
            }
            write(dir / "eu.csv", s);
            comtrader::Record r = comtrader::Record::open((dir / "eu.csv").string());
            check(r.sampleRate() == kFs && std::fabs(r.column("IA").start - kT0) < 1e-12,
                  "csv ; and decimal comma: 4000 Hz from a time in ms, from -0.05 s");
            check(r.column("VA").unit == "kV" && r.column("IA").unit == "A", "csv: the units from their own row");
            check(maxDiff(r.column("IA").values, ia) < 1e-3, "csv: IA as written");
            check(std::fabs(firstEdge(r.digitals(), "Trip") - 0.03) < 1e-9, "csv: Trip a digital, rising at 0.03 s");
            check(r.frequency() == 0.0, "csv: the system frequency not said (measured by the commands)");
            const ctjson::Json* src = r.meta().getValue("source");
            check(src && src->getString("separator") == "semicolon" && src->getString("decimal") == "comma",
                  "csv: what it found is in meta.source");
        }
        // dates and times, a tab between, past midnight
        {
            std::string s = "timestamp\tI a [A]\tbrk\n";
            char b[160];
            for (int i = 0; i < kN; ++i) {
                const double sod = 86399.9 + i / kFs;
                const int day = sod >= 86400 ? 2 : 1;
                const double x = std::fmod(sod, 86400.0);
                std::snprintf(b, sizeof b, "2024-03-0%d %02d:%02d:%09.6f\t%.3f\t%s\n", day, int(x / 3600),
                              int(std::fmod(x, 3600) / 60), std::fmod(x, 60.0), ia[i], trip(tAt(i)) ? "TRUE" : "FALSE");
                s += b;
            }
            write(dir / "iso.tsv", s);
            comtrader::Record r = comtrader::Record::open((dir / "iso.tsv").string());
            const ctjson::Json* ts = r.meta().getValue("timestamps");
            check(r.sampleRate() == kFs && ts && ts->getString("first_sample") == "01/03/2024,23:59:59.900000",
                  "tsv: dates and times past midnight, 4000 Hz, the first sample's stamp");
            check(r.analog().size() == 1 && r.analog()[0] == "I a" && r.column("I a").unit == "A",
                  "tsv: a name with a space, its unit in brackets");
            check(std::fabs(firstEdge(r.digitals(), "brk") - (0.03 - kT0)) < 1e-9, "tsv: TRUE and FALSE a digital");
        }
        // bare: no names, no time
        {
            std::string s;
            char b[96];
            for (int i = 0; i < kN; ++i) { std::snprintf(b, sizeof b, "%.4f,%.5f\n", ia[i], va[i]); s += b; }
            write(dir / "bare.csv", s);
            check(has(thrown([&] { comtrader::Record::open((dir / "bare.csv").string()); }), "--rate HZ"),
                  "csv with no time: its rate asked for");
            comtrader::Record r = comtrader::Record::open((dir / "bare.csv").string(), {}, 1, kFs);
            check(r.analog().size() == 2 && r.analog()[0] == "CH1" && r.sampleRate() == kFs &&
                  maxDiff(r.column("CH2").values, va) < 1e-4, "csv with no time: at the rate given, CH1 and CH2");
            write(dir / "text.csv", "t,x\n0,1\n0.001,2\n0.002,abc\n0.003,4\n");
            check(has(thrown([&] { comtrader::Record::open((dir / "text.csv").string()); }), "line 4, column x"),
                  "csv: text among the numbers, said where");
            write(dir / "two.csv", "t,x\n0,1\n0.001,2\n0.002,3\n0.003,4\n");
            check(has(thrown([&] { comtrader::Record::open((dir / "two.csv").string(), {}, 1, 500.0); }), "1000 Hz"),
                  "csv: a rate given that its time denies");
        }

        // ---- MATLAB
        Mat5 m;
        const std::vector<std::string> vars = {m.vec("t", tt), m.vec("IA", ia), m.vec("VA", va),
                                               m.vec("TRIP", tr, true), m.vec("f0", {50.0}),
                                               m.text("note", "a test"), m.vec("short", {1, 2, 3})};
        write(dir / "v5.mat", m.file(vars, false));
        write(dir / "v7.mat", m.file(vars, true));
        for (const char* name : {"v5.mat", "v7.mat"}) {
            comtrader::Record r = comtrader::Record::open((dir / name).string());
            const ctjson::Json* src = r.meta().getValue("source");
            check(r.sampleRate() == kFs && r.frequency() == 50.0 && std::fabs(r.column("IA").start - kT0) < 1e-12 &&
                  maxDiff(r.column("IA").values, ia) < 1e-3 && maxDiff(r.column("VA").values, va) < 1e-5,
                  std::string(name) + ": t, IA, VA, f0 = 50");
            check(std::fabs(firstEdge(r.digitals(), "TRIP") - 0.03) < 1e-9, std::string(name) + ": a logical TRIP a digital");
            check(src && src->getString("revision") == (name[1] == '5' ? "MAT v5" : "MAT v7") &&
                  has(src->getValue("skipped")->dump(), "short (3 samples"),
                  std::string(name) + ": the vector of another length passed over, and said");
        }
        {
            Mat5 big;
            big.be = true;
            write(dir / "be.mat", big.file({big.vec("Fs", {kFs}), big.vec("IA", ia), big.vec("Ik", ia, false, true)}, false));
            comtrader::Record r = comtrader::Record::open((dir / "be.mat").string());
            std::vector<double> ik(ia.size());
            for (std::size_t i = 0; i < ia.size(); ++i) ik[i] = static_cast<double>(static_cast<std::int16_t>(ia[i]));
            check(r.sampleRate() == kFs && r.column("IA").start == 0.0 && maxDiff(r.column("IA").values, ia) < 1e-3 &&
                  maxDiff(r.column("Ik").values, ik) == 0.0, "big-endian MAT: the rate in Fs, a double and an int16");
        }
        {
            // [t ia va] in one matrix
            write(dir / "matrix.mat", m.file({m.columns("data", {tt, ia, va})}, true));
            comtrader::Record r = comtrader::Record::open((dir / "matrix.mat").string());
            check(r.sampleRate() == kFs && r.analog().size() == 2 && maxDiff(r.column("data_2").values, ia) < 1e-3,
                  "a matrix [t ia va]: its first column the time");
        }
        {
            // Simulink's structure with time
            const std::string sig = m.structure(
                "", {"values", "dimensions", "label", "blockName"}, 2,
                {m.columns("", {ia, va}), m.vec("", {2}), m.text("", "IV"), m.text("", "model/Scope"),
                 m.columns("", {tr}), m.vec("", {1}), m.text("", ""), m.text("", "model/Breaker")});
            const std::string scope = m.structure("ScopeData", {"time", "signals", "blockName"}, 1,
                                                  {m.columns("", {tt}), sig, m.text("", "model/Scope")});
            write(dir / "simulink.mat", m.file({scope}, true));
            comtrader::Record r = comtrader::Record::open((dir / "simulink.mat").string());
            check(r.analog().size() == 2 && r.analog()[0] == "IV_1" && maxDiff(r.column("IV_2").values, va) < 1e-5 &&
                  std::fabs(firstEdge(r.digitals(), "Breaker") - 0.03) < 1e-9,
                  "Simulink structure with time: signals by label, or by block");
        }
        {
            // level 4
            std::string s;
            auto mat4 = [&](const std::string& name, const std::vector<double>& v) {
                const std::int32_t h[5] = {0, 1, static_cast<std::int32_t>(v.size()), 0, static_cast<std::int32_t>(name.size() + 1)};
                s.append(reinterpret_cast<const char*>(h), 20);
                s += name;
                s.push_back('\0');
                for (double x : v) s.append(reinterpret_cast<const char*>(&x), 8);
            };
            mat4("t", tt);
            mat4("IA", ia);
            write(dir / "v4.mat", s);
            comtrader::Record r = comtrader::Record::open((dir / "v4.mat").string());
            check(r.sampleRate() == kFs && maxDiff(r.column("IA").values, ia) < 1e-3 &&
                      r.meta().getValue("source")->getString("revision") == "MAT v4",
                  "MATLAB 4: t and IA");
        }
        {
            std::string h = "MATLAB 7.3 MAT-file, Platform: GLNXA64, HDF5 schema 1.00 .";
            h.resize(116, ' ');
            h += std::string(8, '\0') + std::string{'\x00', '\x02', 'I', 'M'};
            h.resize(1024, '\0');
            write(dir / "v73.mat", h);
            check(has(thrown([&] { comtrader::Record::open((dir / "v73.mat").string()); }), "'-v7'"),
                  "MATLAB 7.3 (HDF5): asked for -v7");
            const std::string whole = m.file(vars, true);
            bool all = true;
            for (std::size_t cut = 130; cut < whole.size(); cut += 97) {
                write(dir / "cut.mat", whole.substr(0, cut));
                const std::string e = thrown([&] { comtrader::Record::open((dir / "cut.mat").string()); });
                // cut short: refused, or read up to the variables it holds whole
                all = all && (e.empty() || has(e, "cut.mat") || has(e, "damaged"));
            }
            check(all, "a MAT-file cut anywhere: refused with a message, or read as far as it is whole");
        }

        // ---- PSCAD: the index and two .out files, numbers as Fortran writes them
        {
            const char* desc[] = {"Va", "Ia", "Ia", "Vabc:1", "TRIP"};
            const char* group[] = {"Main", "BRK1", "BRK2", "Meter", "Prot"};
            std::string inf;
            for (int k = 0; k < 5; ++k)
                inf += "PGB(" + std::to_string(k + 1) + ") Output Desc=\"" + desc[k] + "\" Group=\"" + group[k] +
                       "\" Max=2.0 Min=-2.0 Units=\"" + (k == 4 ? "" : k == 1 || k == 2 ? "kA" : "kV") + "\"\n";
            write(dir / "Run.inf", inf);
            std::string o1 = "   Time      Va      Ia\n", o2;
            char b[64];
            for (int i = 0; i < kN; ++i) {
                const double t = i / kFs;
                // 13 characters a number: a negative one touches the one before
                std::snprintf(b, sizeof b, " %13.6E%13.6E%13.6E%13.6E\n", t, va[i], ia[i] / 1000, -ia[i] / 1000);
                o1 += b;
                std::snprintf(b, sizeof b, " %13.6E%13.6E%13.6E\n", t, va[i], double(trip(tAt(i))));
                o2 += b;
            }
            write(dir / "Run_01.out", o1);
            write(dir / "Run_02.out", o2);
            comtrader::Record r = comtrader::Record::open((dir / "Run_02.out").string());
            const std::vector<std::string> names = r.analog();
            std::vector<double> ka(ia.size());
            for (std::size_t i = 0; i < ia.size(); ++i) ka[i] = ia[i] / 1000;
            check(r.sampleRate() == kFs && names == std::vector<std::string>{"Ia_BRK1", "Ia_BRK2", "Va", "Vabc_1"} && r.column("Ia_BRK1").unit == "kA" &&
                      maxDiff(r.column("Ia_BRK1").values, ka) < 1e-5 && maxDiff(r.column("Va").values, va) < 1e-4,
                  "PSCAD: channels by Desc (Ia of two groups by group, ':' as '_'), units, numbers that touch");
            check(std::fabs(firstEdge(r.digitals(), "TRIP") - (0.03 - kT0)) < 1e-9, "PSCAD: TRIP a digital");
            write(dir / "Run_02.out", o2.substr(0, o2.size() / 2));
            check(has(thrown([&] { comtrader::Record::open((dir / "Run.inf").string()); }), "samples"),
                  "PSCAD: an .out shorter than the first, refused");
            write(dir / "Run_02.out", "");
            fs::remove(dir / "Run_02.out");
            check(has(thrown([&] { comtrader::Record::open((dir / "Run.inf").string()); }), "names 5 channels, the .out files hold 3"),
                  "PSCAD: an .out missing, said");
            write(dir / "Run_02.out", o2);
            write(dir / "comtrade.inf", "[Public Record_Information]\nSource=test\n");
            check(!io::PscadReader::matches((dir / "comtrade.inf").string()), "a COMTRADE .inf is not taken for PSCAD's");
        }

        // ---- PowerFactory's results export
        {
            // an EMT run as it writes it: objects, variables, the samples
            std::string s = "Study Cases\\Study Case\\All calculations.ElmRes,Grid\\Bus 1.ElmTerm,Grid\\Line 1.ElmLne,"
                            "Grid\\Brk.ElmCoup\n\"b:tnow in s\",\"m:u:A in kV\",\"m:i:bus1:A in kA\",\"s:on_off\"\n";
            char b[160];
            for (int i = 0; i < kN; ++i) {
                std::snprintf(b, sizeof b, "%.6f,%.6f,%.6f,%d\n", tAt(i), va[i], ia[i] / 1000, 1 - trip(tAt(i)));
                s += b;
            }
            write(dir / "emt.csv", s);
            check(io::PowerFactoryReader::matches((dir / "emt.csv").string()) && !io::PowerFactoryReader::matches((dir / "eu.csv").string()),
                  "PowerFactory: its export told from another CSV");
            comtrader::Record r = comtrader::Record::open((dir / "emt.csv").string());
            const std::vector<std::string> names = r.analog();
            std::vector<double> ka(ia.size());
            for (std::size_t i = 0; i < ia.size(); ++i) ka[i] = ia[i] / 1000;
            check(names == std::vector<std::string>{"Bus 1.u_A", "Line 1.i_bus1_A"} && r.sampleRate() == kFs &&
                      r.column("Bus 1.u_A").unit == "kV" && maxDiff(r.column("Line 1.i_bus1_A").values, ka) < 1e-6 &&
                      std::fabs(r.column("Bus 1.u_A").start - kT0) < 1e-12 &&
                      std::fabs(firstEdge(r.digitals(), "Brk.on_off") - 0.03) < 1e-9 &&
                      r.meta().getValue("source")->getValue("resampled") == nullptr,
                  "PowerFactory EMT: OBJECT.variable, the unit after 'in', a breaker's state a digital, no resampling");

            // an RMS run, in a computer that writes ';' and a decimal comma: the
            // event at 1 s written twice, the steps after it off the grid
            std::vector<double> tt2, x2;
            for (int i = 0; i <= 100; ++i) tt2.push_back(i * 0.01);
            tt2.push_back(1.0);                                     // the event, again
            for (double t = 1.005; t < 2.0; t += 0.01) tt2.push_back(t);   // a grid of its own
            std::string q = "All calculations;Load\n\"b:tnow in s\";\"m:P:bus1 in MW\"\n";
            for (std::size_t i = 0; i < tt2.size(); ++i) {
                const double x = i <= 100 ? 10.0 : 20.0 + tt2[i];   // a step at the event
                std::snprintf(b, sizeof b, "%.6f;%.6f\n", tt2[i], x);
                for (char* c = b; *c; ++c) if (*c == '.') *c = ',';
                q += b;
            }
            write(dir / "rms.csv", q);
            comtrader::Record m = comtrader::Record::open((dir / "rms.csv").string());
            const store::Column p = m.column("Load.P_bus1");
            const ctjson::Json* rs = m.meta().getValue("source")->getValue("resampled");
            // on the grid of 10 ms: 1.01 s lies between 1.005 (21.005) and 1.015 (21.015)
            check(m.sampleRate() == 100.0 && rs != nullptr && rs->getDouble("samples_off_grid") == 100 &&
                      m.meta().getValue("source")->getDouble("instants_twice") == 1 && std::fabs(p.values[100] - 21.0) < 1e-4 &&
                      std::fabs(p.values[101] - 21.01) < 1e-4 && std::fabs(p.values[99] - 10.0) < 1e-6,
                  "PowerFactory RMS: the event's second value kept, the steps off the grid put on it (100 Hz)");

            // tabs, a .txt, no row of objects
            std::string tx = "b:tnow in ms\tc:fe in Hz\n";
            for (int i = 0; i < 50; ++i) { std::snprintf(b, sizeof b, "%.3f\t%.4f\n", i * 2.0, 50 + 0.01 * i); tx += b; }
            write(dir / "freq.txt", tx);
            comtrader::Record f = comtrader::Record::open((dir / "freq.txt").string());
            check(f.sampleRate() == 500.0 && f.analog() == std::vector<std::string>{"fe"} && f.column("fe").unit == "Hz",
                  "PowerFactory .txt with tabs, the time in ms, no objects");

            std::string v = "b:tnow in s,m:P in MW\n";
            for (int i = 0; i < 60; ++i) { std::snprintf(b, sizeof b, "%.6f,1\n", 0.001 * i * i); v += b; }
            write(dir / "vary.csv", v);
            check(has(thrown([&] { comtrader::Record::open((dir / "vary.csv").string()); }), "export its results at a constant step"),
                  "PowerFactory: steps that keep changing, refused with the remedy");
        }

        // ---- the command
        if (argc >= 3) {
            const std::string c = std::string("\"") + argv[2] + "\"";
            std::string s = "t,VA,VB,VC,IA,IB,IC,TRIP\n";
            char b[256];
            for (int i = 0; i < kN; ++i) {
                const double t = tAt(i);
                std::snprintf(b, sizeof b, "%.6f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f,%d\n", t, wave(0, false, t), wave(1, false, t),
                              wave(2, false, t), wave(0, true, t), wave(1, true, t), wave(2, true, t), trip(t));
                s += b;
            }
            write(dir / "fault.csv", s);
            const std::string a = run("cd \"" + dir.string() + "\" && " + c + " analyze fault.csv");
            check(has(a, "50 Hz (measured on VA)") && has(a, "AG (phase a to ground)") && has(a, "TRIP at 0.0300 s"),
                  "analyze fault.csv, no project: 50 Hz measured, AG, the trip at 0.03 s");
            const std::string e = run("cd \"" + dir.string() + "\" && " + c + " open fault.csv --as f && " + c +
                                      " select f -a all -d all && " + c + " export f --comtrade back --freq 50 && " + c +
                                      " open back.cfg --as g && " + c + " select g -d all && " + c + " soe g");
            check(has(e, "0.08  rise  g.TRIP"),
                  "export --comtrade: the digital at its sample (0.03 s from -0.05 s: 0.08 s into the COMTRADE)");
            const std::string m7 = run("cd \"" + dir.string() + "\" && " + c + " open v5.mat --as mm");
            check(has(m7, "opened mm: 2 analog, 1 digital, 1000 samples @ 4000 Hz") &&
                      has(m7, "note: v5.mat: passed over short (3 samples, the time has 1000)"),
                  "open a .mat: what it passed over, said");
            const std::string p = run("cd \"" + dir.string() + "\" && " + c + " info Run.inf && " + c + " channels Run_01.out");
            check(has(p, "revision:          PSCAD") && has(p, "D TRIP"), "info and channels on a PSCAD run, no project");
            const std::string pf = run("cd \"" + dir.string() + "\" && " + c + " open rms.csv && " + c + " channels freq.txt");
            check(has(pf, "note: rms.csv: the simulation's steps put on a constant step of 0.01 s (100 of 202 samples were off it)") &&
                      has(pf, "A fe"),
                  "open a PowerFactory export: the steps put on a grid, said; channels on its .txt");
            write(dir / "notes.txt", "some notes\n");
            check(has(run("cd \"" + dir.string() + "\" && " + c + " open notes.txt"), "not a record it reads"),
                  "open a .txt that is not PowerFactory's: said so");
            const std::string r = run("cd \"" + dir.string() + "\" && " + c + " open bare.csv --rate 0");
            check(has(r, "--rate takes the sampling rate in Hz"), "open --rate 0 refused");
        }
    } catch (const std::exception& e) {
        std::printf("FAIL  %s\n", e.what());
        return 1;
    }
    return fails != 0;
}
