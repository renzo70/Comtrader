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

PhasorFilter phasorFilterFrom(const std::string& name) {
    if (name == "cosine") return PhasorFilter::Cosine;
    if (name == "fourier") return PhasorFilter::Fourier;
    if (name == "none") return PhasorFilter::None;
    throw std::runtime_error("--filter must be cosine, fourier or none (" + name + ")");
}

std::size_t phasorHistory(double sample_rate, double f0, PhasorFilter filter) {
    const std::size_t N = static_cast<std::size_t>(std::lround(sample_rate / f0));
    const std::size_t Nq = (N + 2) / 4;
    if (N < 2) return 0;
    return filter == PhasorFilter::None ? Nq : (N - 1) + (filter == PhasorFilter::Cosine ? Nq : 0);
}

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
    const std::size_t history = phasorHistory(sample_rate, f0, filter);
    if (i1 == 0 || (i1 - 1) < i0 + history) return series;

    const std::size_t m_first = i0 + history;
    const double step = 1.0 / sample_rate;
    for (std::size_t m = m_first; m < i1; m += stride) {
        double Xre, Xq;
        if (filter == PhasorFilter::None) {
            Xre = values[m];
            Xq = values[m - Nq];
        } else if (filter == PhasorFilter::Cosine) {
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

Onset onset(const std::vector<double>& x, double sample_rate, double f0) {
    Onset r;
    const std::size_t N = f0 > 0 ? static_cast<std::size_t>(std::lround(sample_rate / f0)) : 0;
    if (N == 0 || x.size() < 3 * N) {
        r.error = "too short for a cycle delta";
        return r;
    }
    std::vector<double> d(x.size(), 0.0);
    double dmax = 0.0;
    for (std::size_t n = N; n < x.size(); ++n) {
        d[n] = std::abs(x[n] - x[n - N]);
        dmax = std::max(dmax, d[n]);
    }
    // pre-fault noise: the first cycle of the delta
    double noise = 0.0;
    for (std::size_t n = N; n < 2 * N; ++n) noise = std::max(noise, d[n]);
    std::size_t on = 0;
    r.how = "delta";
    if (noise < 0.05 * dmax) {
        // the first sample that leaves the noise and stays out for three: a
        // fault that starts small (an arc through vegetation before the
        // flashover) starts there, at both ends
        const double floor = std::max(4.0 * noise, 1e-3 * dmax);
        for (std::size_t n = 2 * N; n + 2 < x.size(); ++n)
            if (d[n] > floor && d[n + 1] > floor && d[n + 2] > floor) { on = n; break; }
    } else {
        // no clean cycle before the fault (a relay that keeps a few ms of
        // pre-fault): the level of the signal itself, which serves for a
        // residual current, nearly zero before the fault
        double xmax = 0.0, xnoise = 0.0;
        for (double v : x) xmax = std::max(xmax, std::abs(v));
        for (std::size_t n = 0; n < std::max<std::size_t>(N / 4, 1); ++n) xnoise = std::max(xnoise, std::abs(x[n]));
        if (xnoise > 0.05 * xmax) {
            // a load before a fault that comes in the record's second cycle (a
            // simulation that starts just ahead of it): the quarter of a cycle
            // the delta has before it, if that is clean
            const std::size_t Nq = std::max<std::size_t>(N / 4, 1);
            double qnoise = 0.0;
            for (std::size_t n = N; n < N + Nq; ++n) qnoise = std::max(qnoise, d[n]);
            // (and a change worth the name: a steady wave's delta is rounding)
            if (!(qnoise < 0.05 * dmax) || dmax < 0.02 * xmax) {
                r.error = "no clean cycle before the fault, and the signal is not quiet at the start (use a residual current)";
                return r;
            }
            const double floor = std::max(4.0 * qnoise, 1e-3 * dmax);
            for (std::size_t n = N + Nq; n + 2 < x.size(); ++n)
                if (d[n] > floor && d[n + 1] > floor && d[n + 2] > floor) { on = n; break; }
        } else {
            const double floor = std::max(2.0 * xnoise, 1e-3 * xmax);
            for (std::size_t n = 0; n < x.size(); ++n)
                if (std::abs(x[n]) > 0.1 * xmax) { on = n; break; }
            while (on > 0 && std::abs(x[on - 1]) > floor) --on;
            r.how = "level";
        }
    }
    if (on == 0) {
        r.error = "no onset over the pre-fault noise";
        return r;
    }
    r.found = true;
    r.index = on;
    return r;
}

Onset faultOnset(const std::vector<double>& x, double sample_rate, double f0) {
    Onset os = onset(x, sample_rate, f0);
    if (!os.found) return os;
    const std::size_t N = static_cast<std::size_t>(std::lround(sample_rate / f0));
    double dmax = 0.0, dnear = 0.0;
    for (std::size_t n = N; n < x.size(); ++n) {
        const double d = std::abs(x[n] - x[n - N]);
        dmax = std::max(dmax, d);
        if (n >= os.index && n <= os.index + N) dnear = std::max(dnear, d);
    }
    if (dnear < 0.2 * dmax) {
        os.found = false;
        os.error = "the change at the onset is small beside the largest in the record";
    }
    return os;
}

double systemFrequency(const std::vector<double>& x, double sample_rate) {
    const double fs = sample_rate;
    const std::size_t whole = static_cast<std::size_t>(std::max(0.0, std::floor(0.06 * fs)));
    // the stretch: 60 ms, three cycles of 50 Hz; two of them at the least
    const std::size_t W = std::min(whole, x.size());
    if (!(fs >= 200.0) || static_cast<double>(W) < 0.04 * fs) return 0.0;
    // what switches fast is averaged away: 4 kHz are more than enough here
    const std::size_t D = std::max<std::size_t>(1, static_cast<std::size_t>(fs / 4000.0));
    const std::size_t m = W / D;
    const double dt = static_cast<double>(D) / fs;

    // for each frequency, two columns that make the fit two products: cosine
    // and sine, with no mean, at right angles and of length one
    constexpr int kSteps = 121;   // 40 to 70 Hz, every quarter
    std::vector<double> c(kSteps * m), s(kSteps * m);
    for (int k = 0; k < kSteps; ++k) {
        double* a = &c[static_cast<std::size_t>(k) * m];
        double* b = &s[static_cast<std::size_t>(k) * m];
        const double w = 2.0 * kPi * (40.0 + 0.25 * k) * dt;
        double ma = 0.0, mb = 0.0;
        for (std::size_t i = 0; i < m; ++i) {
            ma += a[i] = std::cos(w * static_cast<double>(i));
            mb += b[i] = std::sin(w * static_cast<double>(i));
        }
        ma /= static_cast<double>(m);
        mb /= static_cast<double>(m);
        double aa = 0.0, ab = 0.0, bb = 0.0;
        for (std::size_t i = 0; i < m; ++i) {
            a[i] -= ma;
            b[i] -= mb;
            aa += a[i] * a[i];
            ab += a[i] * b[i];
        }
        for (std::size_t i = 0; i < m; ++i) {
            b[i] -= ab / aa * a[i];
            bb += b[i] * b[i];
        }
        for (std::size_t i = 0; i < m; ++i) {
            a[i] /= std::sqrt(aa);
            b[i] /= std::sqrt(bb);
        }
    }

    std::vector<double> y(m);
    auto at = [&](std::size_t from) {
        double mean = 0.0, all = 0.0, best = 0.0;
        for (std::size_t i = 0; i < m; ++i) {
            double v = 0.0;
            for (std::size_t d = 0; d < D; ++d) v += x[from + i * D + d];
            mean += y[i] = v / static_cast<double>(D);
        }
        mean /= static_cast<double>(m);
        for (double& v : y) {
            v -= mean;
            all += v * v;
        }
        // (a level's rounding is not a signal)
        if (!(all > 1e-12 * mean * mean * static_cast<double>(m))) return 0.0;
        int kb = 0;
        for (int k = 0; k < kSteps; ++k) {
            const double* a = &c[static_cast<std::size_t>(k) * m];
            const double* b = &s[static_cast<std::size_t>(k) * m];
            double pa = 0.0, pb = 0.0;
            for (std::size_t i = 0; i < m; ++i) {
                pa += y[i] * a[i];
                pb += y[i] * b[i];
            }
            const double e = pa * pa + pb * pb;
            if (e > best) {
                best = e;
                kb = k;
            }
        }
        if (!(best >= 0.97 * all)) return 0.0;
        const double f = 40.0 + 0.25 * kb;
        return std::abs(f - 50.0) <= 2.5 ? 50.0 : std::abs(f - 60.0) <= 3.0 ? 60.0 : 0.0;
    };

    const std::size_t last = x.size() - W;
    if (last < W / 2) return at(0);   // no room for a second look
    // a long record that shows none is not read whole: forty places of it
    const std::size_t hop = std::max(W / 2, last / 40);
    for (std::size_t from = 0; from + W / 2 <= last; from += hop) {
        const double f = at(from);
        if (f > 0.0 && at(from + W / 2) == f) return f;
    }
    return 0.0;
}

std::vector<std::pair<double, double>> flows(const std::vector<double>& x, double sample_rate,
                                             double f0, double level) {
    const double fs = sample_rate;
    const long cycle = std::max(1L, std::lround(fs / f0));
    // the zero crossing between samples i and i+1
    auto crossing = [&](long i) {
        const double a = x[i], b = x[i + 1];
        const double f = (a - b) != 0.0 ? a / (a - b) : 0.5;
        return (static_cast<double>(i) + std::clamp(f, 0.0, 1.0)) / fs;
    };
    const long n = static_cast<long>(x.size());
    std::vector<std::pair<double, double>> spans;
    long i = 0;
    while (i < n) {
        while (i < n && !(std::abs(x[i]) > level)) ++i;
        if (i >= n) break;
        long first = i, last = i;
        for (long j = i; j < n && j - last < cycle; ++j)
            if (std::abs(x[j]) > level) last = j;
        // starts at whichever comes first going back: the zero crossing
        // (a pole closing) or the last sample under half the level (a
        // current already flowing that jumps: an arc that flashes over)
        double t0 = static_cast<double>(first) / fs;
        for (long j = first - 1; j >= 0 && first - j <= cycle / 2; --j) {
            if ((x[j] <= 0) != (x[j + 1] <= 0)) { t0 = crossing(j); break; }
            if (std::abs(x[j]) < 0.5 * level) { t0 = static_cast<double>(j) / fs; break; }
        }
        if (first == 0) t0 = 0.0;  // flowing when the record starts
        double t1 = static_cast<double>(last) / fs;
        bool to_end = true;
        for (long j = last; j + 1 < n && j - last <= cycle / 2; ++j) {
            to_end = false;
            if ((x[j] <= 0) != (x[j + 1] <= 0)) { t1 = crossing(j); break; }
            if (std::abs(x[j + 1]) < 0.5 * level) { t1 = static_cast<double>(j + 1) / fs; break; }
        }
        if (last + 1 >= n || to_end) t1 = static_cast<double>(n - 1) / fs;  // still flowing
        spans.emplace_back(t0, t1);
        i = last + 1;
    }
    return spans;
}

}  // namespace measure
