// A run's store written as CTP writes one (DESIGN §5.3), from the
// specification and not from CTP's code: what the commands are tried
// against when a record's channels are named as a case names them and come
// in groups, with no CTP at hand.
//
//     store_writer DIR
//
// DIR/run.store: a 50 Hz system sampled at 10 kHz for 0.2 s. The bus P
// (P.a.v, P.b.v, P.c.v: the group P.v) and the line L1 (L1.a.i, L1.b.i,
// L1.c.i: the group L1.i); at 0.1 s phase b goes to ground, its current
// six times what it was and its voltage down to a fifth; at 0.15 s the
// breaker opens (BRK.b.closed). A control's channel (ctl.p) has no group.
// Two pages say what is looked at together: Fault and Control.
// Each channel says its names in an ATP .pl4 (the node PA; the branch from
// PA to QA). DIR/twin.store: the same voltages and currents, named as the
// .pl4's reader names them (V_PA, I_PA_QA): what compare pairs the run with.
// DIR/multi.store: a run whose parts were solved at two steps (DESIGN 21),
// in one record with two clocks: the bus P and the line L1 as above, on the
// clock "net" (10 kHz), and a converter's currents INV.a.i, INV.b.i, INV.c.i
// (the group INV.i: 200 A peak with 20 A of ripple at 5 kHz) on the clock
// "fast" (100 kHz), from the same start.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s DIR\n", argv[0]);
        return 2;
    }
    const std::filesystem::path dir = std::filesystem::path(argv[1]) / "run.store";
    const std::filesystem::path twin = std::filesystem::path(argv[1]) / "twin.store";
    std::filesystem::create_directories(dir);
    std::filesystem::create_directories(twin);
    const double pi = 3.14159265358979323846, w = 2 * pi * 50, dt = 1e-4;
    const int n = 2001;
    const double tf = 0.1, topen = 0.15;
    const char* ph = "abc";
    std::string analog, twins;
    // a column, and its entry: its file, unit, kind and stats, as CTP writes them
    auto column = [&](const std::string& name, const std::vector<double>& v, const char* unit, const char* kind,
                      const std::string& comtrade, const std::string& from = "", const std::string& to = "",
                      const std::string& in_pl4 = "") {
        if (!in_pl4.empty()) {
            std::ofstream t(twin / (in_pl4 + ".f64"), std::ios::binary);
            t.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(double)));
            twins += (twins.empty() ? "" : ",\n") + std::string("    \"") + in_pl4 + "\": {\"file\": \"" + in_pl4 +
                     ".f64\", \"dtype\": \"<f8\", \"samples\": " + std::to_string(n) + ", \"unit\": \"" + unit + "\"}";
        }
        std::ofstream f(dir / (name + ".f64"), std::ios::binary);
        f.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(double)));
        double mx = v[0], mn = v[0], sum = 0, sq = 0;
        for (const double x : v) {
            mx = std::max(mx, x);
            mn = std::min(mn, x);
            sum += x;
            sq += x * x;
        }
        char stats[200];
        std::snprintf(stats, sizeof stats, "{\"abs_max\": %.9g, \"rms\": %.9g, \"max\": %.9g, \"min\": %.9g, \"mean\": %.9g}",
                      std::max(mx, -mn), std::sqrt(sq / v.size()), mx, mn, sum / v.size());
        analog += (analog.empty() ? "" : ",\n") + std::string("    \"") + name + "\": {\"file\": \"" + name +
                  ".f64\", \"dtype\": \"<f8\", \"samples\": " + std::to_string(n) + ", \"unit\": \"" + unit +
                  "\", \"kind\": \"" + kind + "\", \"stats\": " + stats + comtrade +
                  (from.empty() ? "" : ", \"pl4\": [\"" + from + "\", \"" + to + "\"]") + "}";
    };
    for (int p = 0; p < 3; ++p) {
        std::vector<double> v(n), i(n);
        for (int k = 0; k < n; ++k) {
            const double t = k * dt, a = w * t - p * 2 * pi / 3;
            const bool faulted = p == 1 && t >= tf, open = p == 1 && t >= topen;
            v[k] = 187794.0 * std::cos(a) * (faulted && !open ? 0.2 : 1.0);
            i[k] = open ? 0.0 : 500.0 * std::cos(a - 0.3) * (faulted ? 6.0 : 1.0);
        }
        const std::string m(1, ph[p]), up(1, static_cast<char>(ph[p] - 'a' + 'A'));
        column("P." + m + ".v", v, "V", "node_voltage", ", \"comtrade\": {\"ph\": \"" + up + "\", \"ccbm\": \"P\"}",
               "P" + up, "", "V_P" + up);
        column("L1." + m + ".i", i, "A", "branch_current", ", \"comtrade\": {\"ph\": \"" + up + "\", \"ccbm\": \"L1\"}",
               "P" + up, "Q" + up, "I_P" + up + "_Q" + up);
    }
    std::vector<double> c(n);
    for (int k = 0; k < n; ++k) c[k] = k * dt < tf ? 1.0 : 0.25;
    column("ctl.p", c, "", "tacs", "");

    std::ofstream(dir / "digital.json") << "{\n  \"BRK.b.closed\": {\"initial\": 1, \"transitions\": [[" << topen << ", 0]]}\n}\n";
    std::ofstream(dir / "meta.json")
        << "{\n  \"format\": \"comtrader-meta\",\n  \"version\": 1,\n  \"record\": \"run\",\n"
        << "  \"source\": {\"format\": \"ctp\"},\n  \"line_frequency\": 50,\n"
        << "  \"time\": {\"type\": \"uniform\", \"unit\": \"s\", \"start\": 0, \"step\": " << dt << ", \"samples\": " << n << "},\n"
        << "  \"analog\": {\n" << analog << "\n  },\n"
        << "  \"digital\": {\"channels\": {\"BRK.b.closed\": {\"initial\": 1, \"transitions\": 1}}},\n"
        << "  \"groups\": {\n"
        << "    \"P.v\": {\"of\": \"bus\", \"set\": \"ac3\", \"channels\": {\"a\": \"P.a.v\", \"b\": \"P.b.v\", \"c\": \"P.c.v\"}},\n"
        << "    \"L1.i\": {\"of\": \"element\", \"set\": \"ac3\", \"channels\": {\"a\": \"L1.a.i\", \"b\": \"L1.b.i\", \"c\": \"L1.c.i\"}}\n"
        << "  },\n"
        << "  \"pages\": [\n    {\"name\": \"Fault\", \"show\": [\"L1.i\", \"P.b.v\", \"BRK.b.closed\"]},\n"
        << "    {\"name\": \"Control\", \"show\": [\"ctl.p\", \"not.there\"]}\n  ]\n}\n";
    // the run of two steps: what the net's clock holds is the run above, copied
    const std::filesystem::path multi = std::filesystem::path(argv[1]) / "multi.store";
    std::filesystem::create_directories(multi);
    for (const auto& e : std::filesystem::directory_iterator(dir))
        if (e.path().extension() == ".f64" || e.path().filename() == "digital.json")
            std::filesystem::copy_file(e.path(), multi / e.path().filename(), std::filesystem::copy_options::overwrite_existing);
    std::string net = analog, fast;
    for (std::size_t at = 0; (at = net.find("\"unit\":", at)) != std::string::npos; at += 20) net.insert(at, "\"clock\": \"net\", ");
    const double dtf = 1e-5;
    const int nf = 20001;
    for (int p = 0; p < 3; ++p) {
        std::vector<double> i(nf);
        for (int k = 0; k < nf; ++k) {
            const double t = k * dtf, a = w * t - p * 2 * pi / 3;
            i[k] = 200.0 * std::cos(a - 0.5) + 20.0 * std::cos(2 * pi * 5000.0 * t + p);
        }
        const std::string name = std::string("INV.") + ph[p] + ".i";
        std::ofstream f(multi / (name + ".f64"), std::ios::binary);
        f.write(reinterpret_cast<const char*>(i.data()), static_cast<std::streamsize>(i.size() * sizeof(double)));
        double mx = i[0], mn = i[0], sum = 0, sq = 0;
        for (const double x : i) {
            mx = std::max(mx, x);
            mn = std::min(mn, x);
            sum += x;
            sq += x * x;
        }
        char stats[200];
        std::snprintf(stats, sizeof stats, "{\"abs_max\": %.9g, \"rms\": %.9g, \"max\": %.9g, \"min\": %.9g, \"mean\": %.9g}",
                      std::max(mx, -mn), std::sqrt(sq / i.size()), mx, mn, sum / i.size());
        fast += ",\n    \"" + name + "\": {\"file\": \"" + name + ".f64\", \"dtype\": \"<f8\", \"samples\": " + std::to_string(nf) +
                ", \"clock\": \"fast\", \"unit\": \"A\", \"kind\": \"branch_current\", \"stats\": " + stats + "}";
    }
    std::ofstream(multi / "meta.json")
        << "{\n  \"format\": \"comtrader-meta\",\n  \"version\": 2,\n  \"record\": \"multi\",\n"
        << "  \"source\": {\"format\": \"ctp\"},\n  \"line_frequency\": 50,\n"
        << "  \"clocks\": {\n"
        << "    \"net\": {\"type\": \"uniform\", \"unit\": \"s\", \"start\": 0, \"step\": " << dt << ", \"samples\": " << n << "},\n"
        << "    \"fast\": {\"type\": \"uniform\", \"unit\": \"s\", \"start\": 0, \"step\": " << dtf << ", \"samples\": " << nf << "}\n  },\n"
        << "  \"duration\": " << (n - 1) * dt << ",\n"
        << "  \"analog\": {\n" << net << fast << "\n  },\n"
        << "  \"digital\": {\"channels\": {\"BRK.b.closed\": {\"initial\": 1, \"transitions\": 1}}},\n"
        << "  \"groups\": {\n"
        << "    \"P.v\": {\"of\": \"bus\", \"set\": \"ac3\", \"channels\": {\"a\": \"P.a.v\", \"b\": \"P.b.v\", \"c\": \"P.c.v\"}},\n"
        << "    \"L1.i\": {\"of\": \"element\", \"set\": \"ac3\", \"channels\": {\"a\": \"L1.a.i\", \"b\": \"L1.b.i\", \"c\": \"L1.c.i\"}},\n"
        << "    \"INV.i\": {\"of\": \"element\", \"set\": \"ac3\", \"channels\": {\"a\": \"INV.a.i\", \"b\": \"INV.b.i\", \"c\": \"INV.c.i\"}}\n"
        << "  }\n}\n";
    std::ofstream(twin / "meta.json")
        << "{\n  \"format\": \"comtrader-meta\",\n  \"version\": 1,\n  \"record\": \"twin\",\n"
        << "  \"source\": {\"format\": \"pl4\"},\n"
        << "  \"time\": {\"type\": \"uniform\", \"unit\": \"s\", \"start\": 0, \"step\": " << dt << ", \"samples\": " << n << "},\n"
        << "  \"analog\": {\n" << twins << "\n  }\n}\n";
    return 0;
}
