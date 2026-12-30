// A phasor at every sample (a run as it comes, a calculation) is found by
// sliding the filters from one sample to the next. Here: that it gives what
// the sums over the cycle give, on signals that try it (a fault, a decaying
// offset, harmonics, a current that stops, samples missing, a cycle that is
// not a whole number of samples), and what it costs against them.
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "measure/Measure.hpp"

namespace {

using measure::PhasorFilter;
using measure::PhasorSeries;
using measure::phasorSeries;
using measure::SlidingPhasor;

int failed = 0;
const double kPi = 3.14159265358979323846;
const double none = std::numeric_limits<double>::quiet_NaN();

void check(bool ok, const std::string& what) {
    if (!ok) ++failed;
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
}

// 3 s of a feeder's current: load, a fault with its offset, the breaker
// open (nothing at all), and load again; harmonics and noise on it
std::vector<double> signal(double rate, double f0, bool missing) {
    std::mt19937 gen(7);
    std::normal_distribution<double> noise(0.0, 0.5);
    const std::size_t n = static_cast<std::size_t>(3.0 * rate);
    std::vector<double> x(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / rate, w = 2.0 * kPi * f0 * t;
        double v = 0.0;
        if (t < 1.0) v = 300.0 * std::cos(w - 0.4) + 12.0 * std::cos(5.0 * w) + noise(gen);
        else if (t < 1.2) v = 4200.0 * std::cos(w - 1.25) + 3000.0 * std::exp(-(t - 1.0) / 0.045) + 40.0 * std::cos(3.0 * w) + noise(gen);
        else if (t < 2.0) v = 0.0;
        else v = 320.0 * std::cos(w * 1.002 - 0.4) + noise(gen);      // (and a little off its frequency)
        x[i] = v;
    }
    if (missing) {
        for (std::size_t i = n / 6; i < n / 6 + 3; ++i) x[i] = none;   // three samples lost
        x[n / 2] = none;                                               // and one in the stretch of nothing
    }
    return x;
}

// the largest difference of two series where both have a value, over the
// largest value; and whether they have none at the same places
double apart(const std::vector<double>& a, const std::vector<double>& b, double scale, bool& alike) {
    double worst = 0.0;
    alike = a.size() == b.size();
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (std::isnan(a[i]) != std::isnan(b[i])) alike = false;
        if (!std::isnan(a[i]) && !std::isnan(b[i])) worst = std::max(worst, std::abs(a[i] - b[i]));
    }
    return worst / scale;
}

double seconds(const std::chrono::steady_clock::time_point& since) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
}

void one(double rate, double f0, PhasorFilter filter, const char* name, bool missing) {
    const std::vector<double> x = signal(rate, f0, missing);
    const double scale = 4200.0;
    // every sample (it slides), against every other one, twice (the sums): the
    // even samples and the odd ones
    const PhasorSeries all = phasorSeries(x, rate, f0, 0.0, 0, x.size(), filter, 1);
    std::vector<double> re(all.re.size(), none), im(all.im.size(), none);
    for (std::size_t from = 0; from < 2; ++from) {
        const PhasorSeries half = phasorSeries(x, rate, f0, 0.0, from, x.size(), filter, 2);
        for (std::size_t k = 0; k < half.re.size() && from + 2 * k < re.size(); ++k) {
            re[from + 2 * k] = half.re[k];
            im[from + 2 * k] = half.im[k];
        }
    }
    bool same_re = false, same_im = false;
    const double d = std::max(apart(all.re, re, scale, same_re), apart(all.im, im, scale, same_im));
    char said[200];
    std::snprintf(said, sizeof said, "%s, %g Hz at %g Hz%s: sliding and the sums agree to %.1e of the fault's current over %zu phasors",
                  name, f0, rate, missing ? ", samples missing" : "", d, all.re.size());
    check(same_re && same_im && d < 1e-11 && all.re.size() > x.size() / 2, said);
}

}  // namespace

int main() {
    for (const bool missing : {false, true}) {
        one(4000.0, 50.0, PhasorFilter::Cosine, "cosine", missing);
        one(4000.0, 50.0, PhasorFilter::Fourier, "fourier", missing);
        one(4000.0, 60.0, PhasorFilter::Cosine, "cosine", missing);        // 66.7 samples to a cycle
        one(100000.0, 50.0, PhasorFilter::Cosine, "cosine", missing);
    }

    // a sample at a time (SlidingPhasor, what a calculation uses): the series' own
    for (const double rate : {4000.0, 100000.0}) {
        const std::vector<double> x = signal(rate, 50.0, true);
        const PhasorSeries all = phasorSeries(x, rate, 50.0, 0.0, 0, x.size(), PhasorFilter::Cosine, 1);
        const std::size_t first = x.size() - all.re.size();
        SlidingPhasor p(rate, 50.0);
        std::vector<double> re, im;
        bool early = false;
        for (std::size_t i = 0; i < x.size(); ++i) {
            const std::complex<double> z = p.push(x[i]);
            if (i < first) early = early || !std::isnan(z.real());
            else { re.push_back(z.real()); im.push_back(z.imag()); }
        }
        bool same_re = false, same_im = false;
        const double d = std::max(apart(all.re, re, 4200.0, same_re), apart(all.im, im, 4200.0, same_im));
        char said[200];
        std::snprintf(said, sizeof said, "a sample at a time at %g Hz: the series' phasors to %.1e, none before sample %zu", rate, d, first);
        check(same_re && same_im && !early && d < 1e-11, said);
    }

    // what it costs: a second of a run at 100 kHz, a phasor at every sample
    {
        const double rate = 100000.0;
        const std::vector<double> x = signal(rate, 50.0, false);
        const auto a = std::chrono::steady_clock::now();
        const PhasorSeries slid = phasorSeries(x, rate, 50.0, 0.0, 0, x.size(), PhasorFilter::Cosine, 1);
        const double fast = seconds(a) / static_cast<double>(slid.re.size());
        const auto b = std::chrono::steady_clock::now();
        const PhasorSeries sums = phasorSeries(x, rate, 50.0, 0.0, 0, x.size(), PhasorFilter::Cosine, 50);
        const double slow = seconds(b) / static_cast<double>(sums.re.size());
        char said[200];
        std::snprintf(said, sizeof said, "2000 samples to a cycle: %.0f ns a phasor sliding, %.0f ns by the sums (%.0f times)", 1e9 * fast, 1e9 * slow, slow / fast);
        check(fast < slow / 10.0, said);
    }
    return failed == 0 ? 0 : 1;
}
