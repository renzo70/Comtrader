// How close Comtrader's answers are to the truth: faults on a line worked
// out here by symmetrical components (the answer known exactly), written as
// COMTRADE records and handed to the command as a user would (analyze,
// locate). Each figure's error is measured; the table printed is the one in
// README.md, and each line's worst case is held to its bound.
//
//     test_accuracy COMTRADER [--cases]
//
// The line: 132 kV, a source of Zs1 = 2 + j20, Zs0 = 4 + j40 ohm behind the
// relay, the line ZL1 = 5 + j40, ZL0 = 20 + j120 ohm, 300 A of load at 20
// degrees. A fault at m (0..1 of the line) through Rf; the breaker opens
// each pole at its current's first zero after the trip; the fault current
// starts from the load's, with the decaying offset of the loop's X/R.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/Json.hpp"
#include "io/ComtradeStream.hpp"

namespace fs = std::filesystem;
using Complex = std::complex<double>;
using ctjson::Json;

static const double kPi = 3.14159265358979323846;
static const Complex kA = std::polar(1.0, 2.0 * kPi / 3.0);

// ---------------------------------------------------------------- the line

struct Spec {
    std::string kind = "AG";    // AG .. CAG, AB .. CA, ABC
    double m = 0.5;             // where, 0..1 of the line
    double rf = 0.0;            // fault resistance, ohm
    double fs = 4800.0;
    double f = 60.0;
    bool dc = true;             // the fault current's decaying offset
    double noise = 0.0;         // white noise, a fraction of the load's current and of the voltage
    std::vector<std::pair<int, double>> harm;   // (order, fraction of the current)
    double load = 300.0;
    double t_on = 0.1003;       // between two samples
    double cycles = 5.0;        // from the fault to the trip
    std::string label;
};

struct Truth {
    std::array<Complex, 3> ipre, vpre, idur, vdur;   // RMS phasors, A and V
    std::array<double, 3> open{};                     // each pole's opening, s (0: never)
    std::array<bool, 3> faulted{};
    double clearing = 0.0;                            // the last faulted pole open
};

static std::array<Complex, 3> seq2ph(Complex i0, Complex i1, Complex i2) {
    return {i0 + i1 + i2, i0 + kA * kA * i1 + kA * i2, i0 + kA * i1 + kA * kA * i2};
}

static const Complex kZs1(2, 20), kZs0(4, 40), kZL1(5, 40), kZL0(20, 120);
static const double kE = 132e3 / std::sqrt(3.0);

// The sequence currents at the fault, in the frame of the reference phase
// (the one alone: a in AG and in BC), and that phase.
static int faultSeq(const std::string& kind, Complex vf, Complex z1, Complex z0, double rf,
                    Complex& i0, Complex& i1, Complex& i2) {
    std::string ph;
    for (char c : kind)
        if (c == 'A' || c == 'B' || c == 'C') ph += static_cast<char>(c - 'A' + 'a');
    const bool ground = kind.back() == 'G' && ph.size() < 3;
    i0 = i1 = i2 = 0.0;
    if (ph.size() == 3) {
        i1 = vf / (z1 + rf);
        return 0;
    }
    if (ph.size() == 1) {
        i0 = i1 = i2 = vf / (2.0 * z1 + z0 + 3.0 * rf);
        return ph[0] - 'a';
    }
    int ref = 0;
    for (int k = 0; k < 3; ++k)
        if (ph.find(static_cast<char>('a' + k)) == std::string::npos) ref = k;
    if (!ground) {
        i1 = vf / (2.0 * z1 + rf);
        i2 = -i1;
        return ref;
    }
    const Complex zg = z0 + 3.0 * rf;
    i1 = vf / (z1 + z1 * zg / (z1 + zg));
    i0 = -i1 * z1 / (z1 + zg);
    i2 = -i1 * zg / (z1 + zg);
    return ref;
}

// The record (prefix.cfg/.dat, FLOAT32) and what is true of it.
static Truth makeRecord(const Spec& s, const std::string& prefix, unsigned seed) {
    Truth t;
    const Complex il = std::polar(s.load, -20.0 * kPi / 180.0);
    std::array<Complex, 3> e;
    for (int k = 0; k < 3; ++k) {
        const Complex r = std::polar(1.0, -2.0 * kPi / 3.0 * k);
        e[k] = kE * r;
        t.ipre[k] = il * r;
        t.vpre[k] = e[k] - kZs1 * t.ipre[k];
    }
    const Complex z1 = kZs1 + s.m * kZL1, z0 = kZs0 + s.m * kZL0;
    const Complex vf = e[0] - z1 * t.ipre[0];   // phase a, before, at the fault
    Complex i0, i1, i2;
    const int ref = faultSeq(s.kind, vf, z1, z0, s.rf, i0, i1, i2);
    // the reference phase's components, turned onto phases a, b, c
    const std::array<Complex, 3> d = seq2ph(i0, i1, i2);
    std::array<Complex, 3> di;
    for (int k = 0; k < 3; ++k) di[k] = d[(k - ref + 3) % 3] * std::polar(1.0, -2.0 * kPi / 3.0 * ref);
    const Complex s0 = (di[0] + di[1] + di[2]) / 3.0;
    const Complex s1 = (di[0] + kA * di[1] + kA * kA * di[2]) / 3.0;
    const Complex s2 = (di[0] + kA * kA * di[1] + kA * di[2]) / 3.0;
    const std::array<Complex, 3> dv = seq2ph(-kZs0 * s0, -kZs1 * s1, -kZs1 * s2);
    for (int k = 0; k < 3; ++k) {
        t.idur[k] = t.ipre[k] + di[k];
        t.vdur[k] = t.vpre[k] + dv[k];
        t.faulted[k] = std::abs(di[k]) > 0.05 * std::abs(t.idur[k]);
    }

    const double w = 2.0 * kPi * s.f, t_off = s.t_on + s.cycles / s.f;
    const double tau = z1.imag() / (w * z1.real());
    const double len = t_off + 0.12;
    const long n = std::lround(len * s.fs);
    auto inst = [&](Complex p, double tt) { return std::sqrt(2.0) * (p * std::polar(1.0, w * tt)).real(); };
    std::mt19937 rng(seed);
    std::normal_distribution<double> gauss(0.0, 1.0);
    const double nv = s.noise * kE * std::sqrt(2.0), ni = s.noise * s.load * std::sqrt(2.0);

    io::StreamHeader h;
    h.station = "ACCURACY";
    h.device = s.label;
    h.line_frequency = s.f;
    h.sample_rate = s.fs;
    h.first_sample = "15/07/2024,10:00:00.000000";
    const char* names[6] = {"VA", "VB", "VC", "IA", "IB", "IC"};
    for (int k = 0; k < 6; ++k) {
        io::StreamAnalog c;
        c.name = names[k];
        c.ph = std::string(1, "ABC"[k % 3]);
        c.unit = k < 3 ? "kV" : "A";
        h.analog.push_back(c);
    }
    io::ComtradeStream rec(prefix, h);
    std::array<double, 3> prev{};
    std::array<bool, 3> has_prev{};
    std::vector<double> row(6);
    for (long i = 0; i < n; ++i) {
        const double tt = i / s.fs;
        for (int k = 0; k < 3; ++k) {
            double x, v;
            const bool open = t.open[k] > 0.0 && tt >= t.open[k];
            if (tt < s.t_on) {
                x = inst(t.ipre[k], tt);
                v = inst(t.vpre[k], tt);
            } else if (!open) {
                x = inst(t.idur[k], tt);
                if (s.dc) x += (inst(t.ipre[k], s.t_on) - inst(t.idur[k], s.t_on)) * std::exp(-(tt - s.t_on) / tau);
                v = inst(t.vdur[k], tt);
                // the pole opens at its current's first zero after the trip
                if (tt >= t_off && has_prev[k] && (prev[k] == 0.0 || (prev[k] > 0.0) != (x > 0.0))) {
                    t.open[k] = tt;
                    x = 0.0;
                    v = inst(e[k], tt);
                }
                prev[k] = x;
                has_prev[k] = true;
            } else {
                x = 0.0;
                v = inst(e[k], tt);
            }
            if (t.open[k] == 0.0 || tt < t.open[k])
                for (const auto& [order, rel] : s.harm)
                    x += std::sqrt(2.0) * std::abs(tt >= s.t_on ? t.idur[k] : t.ipre[k]) * rel * std::cos(order * w * tt);
            if (s.noise > 0) {
                x += ni * gauss(rng);
                v += nv * gauss(rng);
            }
            row[k] = v * 1e-3;
            row[3 + k] = x;
        }
        rec.sample(row);
    }
    rec.close();
    for (int k = 0; k < 3; ++k)
        if (t.faulted[k]) t.clearing = std::max(t.clearing, t.open[k]);
    return t;
}

// The loop a distance relay forms ("ag", "bc", ...): V / I, I with the
// residual times k0 in a ground loop; "1", of a three-phase fault, V1 / I1.
static Complex loopZ(const std::string& loop, const std::array<Complex, 3>& v, const std::array<Complex, 3>& i) {
    const Complex k0 = (kZL0 - kZL1) / (3.0 * kZL1);
    if (loop == "1") return (v[0] + kA * v[1] + kA * kA * v[2]) / (i[0] + kA * i[1] + kA * kA * i[2]);
    const int p = loop[0] - 'a';
    if (loop[1] == 'g') return v[p] / (i[p] + k0 * (i[0] + i[1] + i[2]));
    const int q = loop[1] - 'a';
    return (v[p] - v[q]) / (i[p] - i[q]);
}

// ---------------------------------------------------------------- the command

static std::string ct;
static fs::path work;

static Json run(const std::string& args) {
    const std::string cmd = "cd '" + work.string() + "' && '" + ct + "' " + args + " 2>&1";
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) throw std::runtime_error("cannot run " + cmd);
    std::string out;
    char buf[4096];
    for (std::size_t got; (got = std::fread(buf, 1, sizeof buf, p)) > 0;) out.append(buf, got);
    pclose(p);
    try {
        return Json::parseObject(out);
    } catch (...) {
        throw std::runtime_error(args + ": not JSON:\n" + out.substr(0, 400));
    }
}

static const Json& at(const Json& j, std::initializer_list<const char*> path) {
    static const Json none;
    const Json* cur = &j;
    for (const char* key : path) {
        cur = cur->getValue(key);
        if (!cur) return none;
    }
    return *cur;
}

static std::string polar(Complex z) {
    char b[64];
    std::snprintf(b, sizeof b, "%.6f,%.6f", std::abs(z), std::arg(z) * 180.0 / kPi);
    return b;
}

// What came out, against the truth: each an error, NaN where there is none
// to measure (a figure the command did not give).
struct Result {
    std::string label;
    double fs = 0.0;
    bool type_ok = false;
    std::string type;
    double onset_ms = NAN, clearing_ms = NAN;      // (command - truth)
    double loop_pct = NAN, loop_deg = NAN;         // |Z| error %, angle error
    double i_pct = NAN, v_pct = NAN;               // the faulted phase's current and voltage, during
    double reactance_pct = NAN, takagi_pct = NAN;  // of the line's length
    double residual_pct = NAN;                     // the most of what is not a sine, in the fault's cycles
};

static Result measure(const Spec& s, int n) {
    const std::string name = "r" + std::to_string(n);
    const Truth t = makeRecord(s, (work / name).string(), 1000u + n);
    Result r;
    r.label = s.label;
    r.fs = s.fs;
    const std::string z = " --z1 " + polar(kZL1) + " --z0 " + polar(kZL0);
    const Json a = run("analyze " + name + ".cfg" + z + " --json");
    const Json& rec = at(a, {"records", name.c_str()});
    r.type = at(rec, {"fault", "type"}).isString() ? rec.getValue("fault")->getString("type") : "?";
    r.type_ok = r.type == s.kind;
    if (const Json& o = at(rec, {"onset", "t"}); o.isNumber()) r.onset_ms = (o.asDouble() - s.t_on) * 1e3;
    if (const Json& c = at(rec, {"clearing", "t"}); c.isNumber()) r.clearing_ms = (c.asDouble() - t.clearing) * 1e3;
    const std::string loop = at(rec, {"loop", "name"}).isString() ? rec.getValue("loop")->getString("name") : "";
    if (!loop.empty()) {
        const Complex want = loopZ(loop, t.vdur, t.idur);
        const Json& lz = at(rec, {"loop", "z"});
        const Complex got(lz.getDouble("r", NAN), lz.getDouble("x", NAN));
        r.loop_pct = (std::abs(got) / std::abs(want) - 1.0) * 100.0;
        r.loop_deg = std::remainder((std::arg(got) - std::arg(want)) * 180.0 / kPi, 360.0);
    }
    int p = 0;
    while (p < 2 && !t.faulted[p]) ++p;
    const std::string ph(1, "ABC"[p]);
    const Json& di = at(rec, {"phasors", "during", "i", ("I" + ph).c_str(), "mag"});
    const Json& dv = at(rec, {"phasors", "during", "v", ("V" + ph).c_str(), "mag"});
    if (const Json* d = at(rec, {"phasors", "during"}).getValue("i")) {
        r.residual_pct = 0.0;
        for (const Json* set : {d, at(rec, {"phasors", "during"}).getValue("v")})
            if (set)
                for (const auto& [name, ph] : set->objectItems()) {
                    (void)name;
                    r.residual_pct = std::max(r.residual_pct, ph.getDouble("residual_pct", 0.0));
                }
    }
    if (di.isNumber()) r.i_pct = (di.asDouble() / std::abs(t.idur[p]) - 1.0) * 100.0;
    if (dv.isNumber()) r.v_pct = (dv.asDouble() / (std::abs(t.vdur[p]) * 1e-3) - 1.0) * 100.0;

    // where: one end, reactance and Takagi, three cycles into the fault
    if (!loop.empty()) {
        run("open " + name + ".cfg --as " + name + " --json");
        run("select " + name + " -a all --json");
        char when[128];
        std::snprintf(when, sizeof when, " --at %.6f --prefault %.6f", s.t_on + 3.0 / s.f, s.t_on - 0.5 / s.f);
        // (of a three-phase fault, the a-b loop: the same impedance)
        const Json l = run("locate --loop " + (loop == "1" ? std::string("ab") : loop) + " --v " + name + ".VA,VB,VC --i " + name + ".IA,IB,IC" + z + when +
                           " --json");
        if (const Json* est = l.getValue("estimates"); est && est->isArray())
            for (const Json& e : est->arrayItems()) {
                const double m = e.getDouble("m", NAN);
                if (e.getString("method") == "reactance") r.reactance_pct = (m - s.m) * 100.0;
                if (e.getString("method") == "takagi") r.takagi_pct = (m - s.m) * 100.0;
            }
        run("rm " + name + " --json");
    }
    return r;
}

// ---------------------------------------------------------------- the table

static int fails = 0;

// A figure: its error in a case, and the bound held in a group (NaN: none,
// as the reactance method's with a fault resistance, which is the method's).
struct Row {
    std::string what;
    const char* unit;
    std::function<double(const Result&)> get;
    std::function<double(const std::string& group, const Result&)> bound;
};

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_accuracy COMTRADER [--cases]\n");
        return 2;
    }
    ct = fs::absolute(argv[1]).string();
    const bool show = argc > 2 && std::string(argv[2]) == "--cases";
    work = fs::temp_directory_path() / ("comtrader_accuracy_" + std::to_string(std::random_device{}()));
    fs::create_directories(work);

    std::map<std::string, std::vector<Result>> groups;
    const std::vector<std::string> order = {"types", "no offset", "rates", "noise", "harmonics", "resistance"};
    try {
        run("init --json");
        int n = 0;
        auto add = [&](const std::string& group, Spec s) {
            groups[group].push_back(measure(s, ++n));
            const Result& r = groups[group].back();
            if (show)
                std::printf("%-26s %-4s onset %+6.3f ms  clear %+7.3f ms  loop %+6.2f %% %+6.2f deg  "
                            "I %+6.2f %%  V %+6.2f %%  X %+6.2f %%  T %+6.2f %%  res %5.2f %%\n",
                            r.label.c_str(), r.type.c_str(), r.onset_ms, r.clearing_ms, r.loop_pct, r.loop_deg,
                            r.i_pct, r.v_pct, r.reactance_pct, r.takagi_pct, r.residual_pct);
        };
        // every type, near, middle, far
        for (const char* k : {"AG", "BG", "CG", "AB", "BC", "CA", "ABG", "BCG", "CAG", "ABC"})
            for (double m : {0.1, 0.5, 0.9}) {
                Spec s;
                s.kind = k;
                s.m = m;
                s.label = std::string(k) + " at " + std::to_string(static_cast<int>(m * 100)) + " %";
                add("types", s);
            }
        // the same with no decaying offset: what the offset costs
        for (const char* k : {"AG", "BC", "BCG", "ABC"}) {
            Spec s;
            s.kind = k;
            s.dc = false;
            s.label = std::string(k) + " no offset";
            add("no offset", s);
        }
        // sampling rates, 50 and 60 Hz (a cycle of a whole number of samples, and not)
        for (double f : {50.0, 60.0})
            for (double rate : {1000.0, 1200.0, 1920.0, 2000.0, 4000.0, 4800.0, 7680.0, 10000.0})
                for (const char* k : {"AG", "BC", "ABC"}) {
                    Spec s;
                    s.kind = k;
                    s.f = f;
                    s.fs = rate;
                    char b[64];
                    std::snprintf(b, sizeof b, "%s %g Hz at %g Hz", k, f, rate);
                    s.label = b;
                    add("rates", s);
                }
        // noise: 1 and 5 % of the load's current and of the voltage
        for (double noise : {0.01, 0.05})
            for (const char* k : {"AG", "BC", "ABC"}) {
                Spec s;
                s.kind = k;
                s.noise = noise;
                s.label = std::string(k) + " noise " + std::to_string(noise * 100).substr(0, 3) + " %";
                add("noise", s);
            }
        // harmonics in the current: 3rd, 5th and 7th, 5 % each
        for (const char* k : {"AG", "BC", "ABC"}) {
            Spec s;
            s.kind = k;
            s.harm = {{3, 0.05}, {5, 0.05}, {7, 0.05}};
            s.label = std::string(k) + " harmonics";
            add("harmonics", s);
        }
        // a fault through resistance, with load: what the reactance method
        // cannot meet and Takagi's can
        for (double rf : {5.0, 20.0})
            for (const char* k : {"AG", "BC"}) {
                Spec s;
                s.kind = k;
                s.rf = rf;
                s.load = 600;
                s.label = std::string(k) + " Rf " + std::to_string(static_cast<int>(rf)) + " ohm";
                add("resistance", s);
            }
    } catch (const std::exception& e) {
        std::printf("FAIL  %s\n", e.what());
        fs::remove_all(work);
        return 1;
    }
    fs::remove_all(work);

    // each figure's worst over a group, held to its bound
    auto noisy = [](const std::string& g) { return g == "noise"; };
    const std::vector<Row> rows = {
        {"type", "", [](const Result& r) { return r.type_ok ? 0.0 : 1.0; },
         [](const std::string&, const Result&) { return 0.0; }},
        {"onset (late by)", "ms", [](const Result& r) { return r.onset_ms; },
         [&](const std::string& g, const Result&) { return noisy(g) ? 2.0 : 1.0; }},
        {"clearing", "ms", [](const Result& r) { return r.clearing_ms; },
         [](const std::string&, const Result& r) { return 2000.0 / r.fs + 1e-6; }},   // two samples
        {"loop impedance", "%", [](const Result& r) { return r.loop_pct; },
         [&](const std::string& g, const Result&) { return noisy(g) ? 3.0 : 1.0; }},
        {"loop angle", "deg", [](const Result& r) { return r.loop_deg; },
         [&](const std::string& g, const Result&) { return noisy(g) ? 1.0 : 0.5; }},
        {"current in the fault", "%", [](const Result& r) { return r.i_pct; },
         [&](const std::string& g, const Result&) { return noisy(g) ? 3.0 : 1.0; }},
        {"voltage in the fault", "%", [](const Result& r) { return r.v_pct; },
         [&](const std::string& g, const Result&) { return noisy(g) ? 3.0 : 1.0; }},
        {"reactance", "% of line", [](const Result& r) { return r.reactance_pct; },
         [&](const std::string& g, const Result&) {
             return g == "resistance" ? NAN : noisy(g) ? 2.0 : 0.5;
         }},
        {"Takagi", "% of line", [](const Result& r) { return r.takagi_pct; },
         [&](const std::string& g, const Result&) { return g == "resistance" ? 1.0 : noisy(g) ? 2.0 : 0.5; }},
        // what is not a sine in the fault's cycles: under the 10 % that
        // analyze warns at, but where there is noise or harmonics to see
        {"not a sine, in the fault", "%", [](const Result& r) { return r.residual_pct; },
         [&](const std::string& g, const Result&) { return noisy(g) || g == "harmonics" ? NAN : 5.0; }},
    };
    for (const std::string& g : order)
        for (const Result& r : groups[g])
            for (const Row& row : rows) {
                const double x = row.get(r), bound = row.bound(g, r);
                if (std::isnan(bound)) continue;
                if (std::isnan(x) || std::fabs(x) > bound) {
                    std::printf("FAIL  %s: %s %+.3f %s, past %.3f\n", r.label.c_str(), row.what.c_str(), x, row.unit,
                                bound);
                    ++fails;
                }
            }

    // the table, as README.md gives it
    std::printf("\n| worst error | every type | no offset | 1 to 10 kHz | noise | harmonics | fault resistance |\n");
    std::printf("|---|---|---|---|---|---|---|\n");
    for (const Row& row : rows) {
        std::printf("| %s |", row.what.c_str());
        for (const std::string& g : order) {
            double worst = 0.0;
            for (const Result& r : groups[g]) {
                const double x = row.get(r);
                if (std::isnan(x) || std::fabs(x) > std::fabs(worst)) worst = x;
                if (std::isnan(x)) break;
            }
            if (row.what == "type") std::printf(" %s |", worst == 0.0 ? "all right" : "WRONG");
            else if (std::isnan(worst)) std::printf(" none |");
            else std::printf(" %.2f %s |", std::fabs(worst) < 0.005 ? 0.0 : worst, row.unit);
        }
        std::printf("\n");
    }
    std::size_t cases = 0;
    for (const auto& [g, rs] : groups) cases += rs.size();
    std::printf("\n%zu faults; %s\n", cases, fails ? "FAILED" : "all within their bounds");
    return fails ? 1 : 0;
}
