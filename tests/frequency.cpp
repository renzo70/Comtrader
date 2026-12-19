// measure::systemFrequency: which of 50 and 60 Hz a signal is of, and when it
// does not say. With a directory, writes there the store of a run with two
// systems (tests/frequency.sh): N at 50 Hz, S at 60, the dc between them, a
// fault on S, and no frequency declared.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "measure/Measure.hpp"

static int fails = 0;
static const double pi = 3.14159265358979323846;

static void check(double fs, double len, const std::function<double(double)>& f, double want, const std::string& what) {
    std::vector<double> x(static_cast<std::size_t>(fs * len));
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = f(static_cast<double>(i) / fs);
    const double got = measure::systemFrequency(x, fs);
    std::printf("%s  %s: %g\n", got == want ? "ok  " : "FAIL", what.c_str(), got);
    fails += got != want;
}

static int write(const std::filesystem::path& dir) {
    const double fs = 10000.0;
    const int n = 4000;
    std::filesystem::create_directories(dir);
    std::string analog, groups;
    auto column = [&](const std::string& name, const char* unit, const std::function<double(double)>& f) {
        std::ofstream out(dir / (name + ".f64"), std::ios::binary);
        double peak = 0.0;
        for (int i = 0; i < n; ++i) {
            const double v = f(i / fs);
            peak = std::max(peak, std::abs(v));
            out.write(reinterpret_cast<const char*>(&v), sizeof v);
        }
        analog += (analog.empty() ? "" : ",\n") + std::string("    \"") + name + "\": {\"file\": \"" + name +
                  ".f64\", \"dtype\": \"<f8\", \"samples\": " + std::to_string(n) + ", \"unit\": \"" + unit +
                  "\", \"abs_max\": " + std::to_string(peak) + "}";
    };
    for (const auto& [side, hz] : {std::pair<std::string, double>{"N", 50.0}, {"S", 60.0}}) {
        for (int p = 0; p < 3; ++p) {
            const std::string ph(1, static_cast<char>('a' + p));
            const double w = 2 * pi * hz, at = -2 * pi * p / 3;
            const bool hit = side == "S" && p == 0;
            column(side + "." + ph + ".v", "V", [=](double t) { return 1e5 * std::cos(w * t + at) * (hit && t >= 0.2 ? 0.3 : 1.0); });
            column("L" + side + "." + ph + ".i", "A", [=](double t) { return 100 * std::cos(w * t + at - 0.2) * (hit && t >= 0.2 ? 20.0 : 1.0); });
        }
        groups += (groups.empty() ? "" : ",\n") + std::string("    \"") + side + ".v\": {\"of\": \"bus\", \"set\": \"ac3\", \"channels\": {\"a\": \"" +
                  side + ".a.v\", \"b\": \"" + side + ".b.v\", \"c\": \"" + side + ".c.v\"}},\n    \"L" + side +
                  ".i\": {\"of\": \"element\", \"set\": \"ac3\", \"channels\": {\"a\": \"L" + side + ".a.i\", \"b\": \"L" + side +
                  ".b.i\", \"c\": \"L" + side + ".c.i\"}}";
    }
    column("dc.v", "V", [](double t) { return 5e5 + 4e3 * std::cos(2 * pi * 600 * t); });
    column("If.i", "A", [](double t) { return t < 0.2 ? 0.0 : 2000 * std::cos(2 * pi * 60 * t); });
    column("trip", "", [](double t) { return t >= 0.2249 && t < 0.3 ? 1.0 : 0.0; });
    std::ofstream(dir / "meta.json")
        << "{\n  \"format\": \"comtrader-meta\",\n  \"version\": 1,\n  \"record\": \"two\",\n  \"source\": {\"format\": \"ctp\"},\n"
        << "  \"time\": {\"type\": \"uniform\", \"unit\": \"s\", \"start\": 0, \"step\": " << 1 / fs << ", \"samples\": " << n << "},\n"
        << "  \"analog\": {\n" << analog << "\n  },\n  \"groups\": {\n" << groups << "\n  }\n}\n";
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1) return write(argv[1]);
    auto sine = [](double hz) { return [hz](double t) { return 1e5 * std::cos(2 * pi * hz * t + 0.7); }; };
    for (double fs : {240.0, 960.0, 4800.0, 20000.0, 1e6}) {
        const std::string at = " at " + std::to_string(static_cast<int>(fs)) + " Hz";
        check(fs, 0.2, sine(50), 50, "50 Hz sampled" + at);
        check(fs, 0.2, sine(60), 60, "60 Hz sampled" + at);
    }
    check(4800, 0.045, sine(60), 60, "two cycles and a half");
    check(4800, 0.03, sine(60), 0, "too short to tell");
    check(4800, 0.3, sine(49.2), 50, "a system a little slow");
    check(4800, 0.3, sine(61.5), 60, "a system a little fast");
    check(4800, 0.3, sine(55), 0, "55 Hz is neither");
    check(4800, 0.3, sine(25), 0, "25 Hz");
    check(4800, 0.3, sine(120), 0, "120 Hz");
    check(20000, 0.3, [&](double t) { return sine(60)(t) + 8e3 * std::cos(2 * pi * 300 * t) + 6e3 * std::cos(2 * pi * 420 * t); }, 60, "with harmonics, 10 %");
    check(1e6, 0.1, [](double t) {   // a leg's voltage: the carrier is averaged away, or it is not told
        return 0.8 * std::cos(2 * pi * 50 * t) > std::abs(4 * std::fmod(t * 1e4, 1.0) - 2) - 1 ? 350.0 : -350.0; }, 50, "PWM at 10 kHz");
    check(10000, 0.5, [](double t) { return t < 0.15 ? 0.0 : 900 * std::cos(2 * pi * 50 * t) + 800 * std::exp(-(t - 0.15) / 0.04); }, 50, "a current that only flows in the fault, with its offset");
    check(10000, 0.5, [&](double t) { return (1 - std::exp(-t / 0.05)) * sine(60)(t); }, 60, "a run that starts from zero");
    check(4800, 1, [](double) { return 480.0; }, 0, "a level");
    check(4800, 1, [](double) { return 0.0; }, 0, "nothing");
    check(4800, 1, [](double t) { return 5e5 + 4e3 * std::cos(2 * pi * 600 * t); }, 0, "a direct voltage with its ripple");
    check(4800, 1, [](double t) { return t < 0.5 ? 0.0 : 1.0; }, 0, "a state that changes");
    std::mt19937 g(7);
    std::normal_distribution<double> d;
    check(4800, 2, [&](double) { return d(g); }, 0, "noise");
    check(4800, 0.5, [](double t) { return std::cos(2 * pi * 50 * t) + std::cos(2 * pi * 60 * t); }, 0, "both at once");
    if (fails == 0) std::printf("all passed\n");
    return fails != 0;
}
