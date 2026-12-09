#include "measure/Measure.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace measure {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

Json stats(const std::vector<double>& values, double sample_rate, double start,
           const std::vector<std::string>& metrics, std::size_t i0, std::size_t i1) {
    i1 = std::min(i1, values.size());
    i0 = std::min(i0, i1);

    std::vector<std::string> wanted = metrics;
    if (wanted.empty()) {
        wanted = {"min", "max", "mean", "rms", "abs_max"};
    }

    const std::size_t n = i1 - i0;
    double mn = std::numeric_limits<double>::max();
    double mx = std::numeric_limits<double>::lowest();
    double sum = 0.0, sumsq = 0.0, amax = 0.0;
    std::size_t argmax = i0, argmin = i0;
    for (std::size_t i = i0; i < i1; ++i) {
        const double v = values[i];
        if (v < mn) { mn = v; argmin = i; }
        if (v > mx) { mx = v; argmax = i; }
        sum += v;
        sumsq += v * v;
        amax = std::max(amax, std::abs(v));
    }
    const double mean = n ? sum / n : 0.0;
    const double rms = n ? std::sqrt(sumsq / n) : 0.0;
    const double step = sample_rate > 0 ? 1.0 / sample_rate : 0.0;

    Json out = Json::object();
    for (const std::string& m : wanted) {
        if (m == "min") out.put("min", n ? mn : 0.0);
        else if (m == "max") out.put("max", n ? mx : 0.0);
        else if (m == "mean") out.put("mean", mean);
        else if (m == "rms") out.put("rms", rms);
        else if (m == "abs_max") out.put("abs_max", amax);
        else if (m == "p2p") out.put("p2p", n ? mx - mn : 0.0);
        else if (m == "argmax_t") out.put("argmax_t", start + argmax * step);
        else if (m == "argmin_t") out.put("argmin_t", start + argmin * step);
    }
    return out;
}

PhasorResult phasor(const std::vector<double>& values, double sample_rate, double f0,
                    std::size_t i0, std::size_t i1) {
    i1 = std::min(i1, values.size());
    i0 = std::min(i0, i1);
    const std::size_t n = i1 - i0;

    PhasorResult result;
    result.frequency = f0;
    if (n == 0 || sample_rate <= 0 || f0 <= 0) {
        return result;
    }

    // DFT bin at f0: X = sum x_k * exp(-j 2*pi*f0*k/fs).
    double re = 0.0, im = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
        const double theta = 2.0 * kPi * f0 * static_cast<double>(k) / sample_rate;
        re += values[i0 + k] * std::cos(theta);
        im += values[i0 + k] * std::sin(theta);  // X imag = -im below
    }
    const double amplitude = (2.0 / static_cast<double>(n)) * std::sqrt(re * re + im * im);
    result.rms = amplitude / std::sqrt(2.0);
    result.angle_deg = std::atan2(-im, re) * 180.0 / kPi;
    return result;
}

PhasorResult harmonic(const std::vector<double>& values, double sample_rate, double f0, int h,
                      std::size_t i0, std::size_t i1, int cycles) {
    i1 = std::min(i1, values.size());
    i0 = std::min(i0, i1);
    const double cycle = f0 > 0 ? sample_rate / f0 : 0.0;  // in samples
    const double room = i1 > i0 ? static_cast<double>(i1 - 1 - i0) : 0.0;
    const int fit = cycle > 0 ? static_cast<int>(std::floor(room / cycle + 1e-9)) : 0;
    if (cycles == 0) cycles = fit;
    if (fit < 1 || cycles > fit) {
        throw std::runtime_error("the window is shorter than a cycle of the fundamental");
    }
    const double length = cycles * cycle;
    const double s = std::max(0.0, static_cast<double>(i1 - 1) - length);  // the start
    const std::size_t k0 = static_cast<std::size_t>(std::ceil(s - 1e-9));
    const double part = std::max(0.0, static_cast<double>(k0) - s);
    const double w = 2.0 * kPi * f0 * h / sample_rate;

    // trapezoidal rule: the part of an interval, then whole ones
    double re = 0.0, im = 0.0;
    auto add = [&](double x, double at, double weight) {
        re += weight * x * std::cos(w * (at - s));
        im += weight * x * std::sin(w * (at - s));
    };
    if (part > 0) {
        add(values[k0] + part * (values[k0 - 1] - values[k0]), s, part / 2);
        add(values[k0], static_cast<double>(k0), part / 2);
    }
    for (std::size_t k = k0; k < i1; ++k) {
        add(values[k], static_cast<double>(k), k == k0 || k + 1 == i1 ? 0.5 : 1.0);
    }
    PhasorResult result;
    result.frequency = f0 * h;
    result.rms = std::sqrt(2.0) * std::sqrt(re * re + im * im) / length;
    result.angle_deg = std::atan2(-im, re) * 180.0 / kPi;
    return result;
}

namespace {

// Cosine-filter "in-phase" output at absolute index m: (2/N) Σ cos(2πk/N) x[m-k].
// For x = cos(2πm/N + φ) this returns cos(2πm/N + φ) (peak-referenced).
double cosFilter(const std::vector<double>& x, std::size_t m, std::size_t N) {
    double acc = 0.0;
    for (std::size_t k = 0; k < N; ++k) {
        acc += std::cos(2.0 * kPi * static_cast<double>(k) / static_cast<double>(N)) * x[m - k];
    }
    return (2.0 / static_cast<double>(N)) * acc;
}

// Sine-filter "quadrature" output (Fourier path): (2/N) Σ sin(2πk/N) x[m-k].
double sinFilter(const std::vector<double>& x, std::size_t m, std::size_t N) {
    double acc = 0.0;
    for (std::size_t k = 0; k < N; ++k) {
        acc += std::sin(2.0 * kPi * static_cast<double>(k) / static_cast<double>(N)) * x[m - k];
    }
    return (2.0 / static_cast<double>(N)) * acc;
}

}  // namespace

PhasorSeries phasorSeries(const std::vector<double>& values, double sample_rate, double f0,
                          double start, std::size_t i0, std::size_t i1,
                          PhasorFilter filter, std::size_t stride) {
    PhasorSeries series;
    i1 = std::min(i1, values.size());
    i0 = std::min(i0, i1);
    if (sample_rate <= 0 || f0 <= 0) return series;

    const std::size_t N = static_cast<std::size_t>(std::lround(sample_rate / f0));
    if (N < 2 || stride == 0) return series;
    const std::size_t Nq = (N + 2) / 4;  // quarter-cycle delay (rounded)
    series.n_cycle = N;
    series.stride = stride;

    // History the 1-cycle window needs before index m. The cosine filter also
    // needs Nq extra samples for its delayed-quadrature term.
    const std::size_t history = (N - 1) + (filter == PhasorFilter::Cosine ? Nq : 0);
    if (i1 == 0 || (i1 - 1) < i0 + history) return series;

    const std::size_t m_first = i0 + history;
    const double step = 1.0 / sample_rate;
    for (std::size_t m = m_first; m < i1; m += stride) {
        double Xre, Xq;
        if (filter == PhasorFilter::Cosine) {
            Xre = cosFilter(values, m, N);
            Xq = cosFilter(values, m - Nq, N);  // cosine output delayed a quarter cycle
        } else {
            Xre = cosFilter(values, m, N);
            Xq = sinFilter(values, m, N);
        }
        const double mag = std::sqrt(Xre * Xre + Xq * Xq);
        const double psi = std::atan2(Xq, Xre);                 // instantaneous phase at m
        // the f0 frame turns with project time, not with this record's samples:
        // two aligned records then give phasors that can be compared or added
        const double theta = 2.0 * kPi * f0 * (start + static_cast<double>(m) / sample_rate);
        const double angle = psi - theta;                        // demodulate to f0 frame
        series.t.push_back(start + static_cast<double>(m) * step);
        series.re.push_back(mag * std::cos(angle));
        series.im.push_back(mag * std::sin(angle));
    }
    return series;
}

}  // namespace measure
