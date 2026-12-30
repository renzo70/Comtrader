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

    // a sample missing (NaN) is not counted: one would make the mean and
    // the RMS of all the rest NaN
    std::size_t n = 0, missing = 0;
    double mn = std::numeric_limits<double>::max();
    double mx = std::numeric_limits<double>::lowest();
    double sum = 0.0, sumsq = 0.0, amax = 0.0;
    std::size_t argmax = i0, argmin = i0;
    for (std::size_t i = i0; i < i1; ++i) {
        const double v = values[i];
        if (std::isnan(v)) { ++missing; continue; }
        ++n;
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
    if (missing > 0) out.put("missing", static_cast<double>(missing));
    return out;
}

std::complex<double> fitPhasor(const std::vector<double>& x, double sample_rate, double f0,
                               std::size_t i0, std::size_t i1, double ref) {
    i1 = std::min(i1, x.size());
    i0 = std::min(i0, i1);
    if (i1 == i0 || !(sample_rate > 0) || !(f0 > 0)) return {};
    // x[k] = A cos(w (k - ref)) + B sin(w (k - ref)); the phasor is A - jB
    const double w = 2.0 * kPi * f0 / sample_rate;
    double cc = 0.0, ss = 0.0, cs = 0.0, xc = 0.0, xs = 0.0;
    for (std::size_t k = i0; k < i1; ++k) {
        const double th = w * (static_cast<double>(k) - ref);
        const double c = std::cos(th), s = std::sin(th);
        cc += c * c;
        ss += s * s;
        cs += c * s;
        xc += x[k] * c;
        xs += x[k] * s;
    }
    const double det = cc * ss - cs * cs;
    if (!(det > 1e-9 * (cc + ss) * (cc + ss))) {
        // too few samples to tell the two apart: the DFT's reading
        const double n = static_cast<double>(i1 - i0);
        return {2.0 * xc / n, -2.0 * xs / n};
    }
    const double A = (xc * ss - xs * cs) / det, B = (xs * cc - xc * cs) / det;
    return {A, -B};
}

double sineResidual(const std::vector<double>& x, double sample_rate, double f0, std::size_t i0, std::size_t i1) {
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    i1 = std::min(i1, x.size());
    i0 = std::min(i0, i1);
    const std::size_t n = i1 - i0;
    if (n < 5 || !(sample_rate > 0) || !(f0 > 0)) return kNaN;
    // x[k] = c0 + c1 u + c2 cos + c3 sin, u from -1 to 1 over the stretch
    const double w = 2.0 * kPi * f0 / sample_rate, mid = 0.5 * static_cast<double>(i0 + i1 - 1);
    const double half = std::max(1.0, 0.5 * static_cast<double>(n - 1));
    auto basis = [&](std::size_t k, double b[4]) {
        const double t = static_cast<double>(k);
        b[0] = 1.0;
        b[1] = (t - mid) / half;
        b[2] = std::cos(w * (t - mid));
        b[3] = std::sin(w * (t - mid));
    };
    double m[4][5] = {};
    for (std::size_t k = i0; k < i1; ++k) {
        if (std::isnan(x[k])) return kNaN;
        double b[4];
        basis(k, b);
        for (int p = 0; p < 4; ++p) {
            for (int q = 0; q < 4; ++q) m[p][q] += b[p] * b[q];
            m[p][4] += b[p] * x[k];
        }
    }
    // Gauss-Jordan, the largest pivot first
    for (int p = 0; p < 4; ++p) {
        int best = p;
        for (int r = p + 1; r < 4; ++r)
            if (std::abs(m[r][p]) > std::abs(m[best][p])) best = r;
        if (!(std::abs(m[best][p]) > 1e-12 * static_cast<double>(n))) return kNaN;
        for (int c = 0; c < 5; ++c) std::swap(m[p][c], m[best][c]);
        for (int r = 0; r < 4; ++r) {
            if (r == p) continue;
            const double f = m[r][p] / m[p][p];
            for (int c = p; c < 5; ++c) m[r][c] -= f * m[p][c];
        }
    }
    double coef[4];
    for (int p = 0; p < 4; ++p) coef[p] = m[p][4] / m[p][p];
    double sumsq = 0.0;
    for (std::size_t k = i0; k < i1; ++k) {
        double b[4];
        basis(k, b);
        const double e = x[k] - (coef[0] * b[0] + coef[1] * b[1] + coef[2] * b[2] + coef[3] * b[3]);
        sumsq += e * e;
    }
    const double sine = std::hypot(coef[2], coef[3]) / std::sqrt(2.0);
    if (!(sine > 0.0)) return kNaN;
    return std::sqrt(sumsq / static_cast<double>(n)) / sine;
}

PhasorResult phasor(const std::vector<double>& values, double sample_rate, double f0,
                    std::size_t i0, std::size_t i1) {
    i1 = std::min(i1, values.size());
    i0 = std::min(i0, i1);
    PhasorResult result;
    result.frequency = f0;
    if (i1 == i0 || sample_rate <= 0 || f0 <= 0) {
        return result;
    }
    const std::complex<double> p = fitPhasor(values, sample_rate, f0, i0, i1, static_cast<double>(i0));
    result.rms = std::abs(p) / std::sqrt(2.0);
    result.angle_deg = std::arg(p) * 180.0 / kPi;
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

// The cosine and sine filters of one window of N samples at w = 2 pi f0 / fs
// rad a sample: y(m) = (2/N) sum cos(w k) x[m-k], and with sin. For a
// sinusoid x[n] = Re(Z e^{j w (n - m)}) (Z its phasor as of sample m) a
// filter gives Re(Z H), H its gain at f0: 1 for the cosine and -j for the
// sine when the cycle is N samples whole; otherwise not, and the phasor is
// had from two such readings by solving for Z.
struct Filters {
    std::vector<double> c, s;
    std::complex<double> hc, hs;
};

Filters filtersFor(double w, std::size_t N) {
    Filters f;
    f.c.resize(N);
    f.s.resize(N);
    for (std::size_t k = 0; k < N; ++k) {
        const double th = w * static_cast<double>(k);
        f.c[k] = 2.0 / static_cast<double>(N) * std::cos(th);
        f.s[k] = 2.0 / static_cast<double>(N) * std::sin(th);
        f.hc += f.c[k] * std::polar(1.0, -th);
        f.hs += f.s[k] * std::polar(1.0, -th);
    }
    return f;
}

double apply(const std::vector<double>& h, const std::vector<double>& x, std::size_t m) {
    double acc = 0.0;
    for (std::size_t k = 0; k < h.size(); ++k) acc += h[k] * x[m - k];
    return acc;
}

// Z = a + jb from y0 = Re(Z g0) and y1 = Re(Z g1)
std::complex<double> solve(double y0, std::complex<double> g0, double y1, std::complex<double> g1) {
    // Re(Z g) = a g.re - b g.im
    const double det = -g0.real() * g1.imag() + g0.imag() * g1.real();
    if (!(std::abs(det) > 1e-12)) return {y0, y1};
    const double a = (-y0 * g1.imag() + g0.imag() * y1) / det;
    const double b = (g0.real() * y1 - g1.real() * y0) / det;
    return {a, b};
}

// Both filters' outputs at each sample in turn, yc + j ys, without a sum
// over the cycle for each: that of sample m is the one of m - 1 turned by one
// sample's angle, with the sample that comes put in and the one that leaves
// taken out. It is made afresh by the sums once a cycle, so that it does not
// drift (to rounding it is what the sums give), and at every sample while
// one of the cycle is missing.
struct Sliding {
    const Filters& f;
    std::size_t N;
    double gain;
    std::complex<double> turn, leave, v;
    std::size_t since = 0;

    Sliding(const Filters& filters, double w, std::size_t n)
        : f(filters), N(n), gain(2.0 / static_cast<double>(n)), turn(std::polar(1.0, w)),
          leave(std::polar(2.0 / static_cast<double>(n), w * static_cast<double>(n))) {}

    // m: N - 1 or more, and each call the sample after the last one's
    std::complex<double> next(const std::vector<double>& x, std::size_t m) {
        if (since == 0 || since >= N || std::isnan(v.real()) || std::isnan(v.imag())) {
            v = {apply(f.c, x, m), apply(f.s, x, m)};
            since = 1;
        } else {
            v = gain * x[m] + turn * v - leave * x[m - N];
            ++since;
        }
        return v;
    }
};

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
    const double w = 2.0 * kPi * f0 / sample_rate;
    const Filters F = filtersFor(w, N);
    // the quarter-cycle delay, Nq samples: a quarter of a cycle only when the
    // cycle is a whole number of samples divisible by four
    const std::complex<double> late = std::polar(1.0, -w * static_cast<double>(Nq));
    // a phasor at every sample (a run as it comes, a calculation): the
    // filters slide from one sample to the next instead of summing a cycle
    // for each, which at a hundred samples to a cycle is a hundred times less
    const bool sliding = stride == 1 && filter != PhasorFilter::None;
    Sliding slide(F, w, N);
    const std::size_t m0 = m_first - (filter == PhasorFilter::Cosine ? Nq : 0);   // the first whole cycle
    std::vector<double> yc;     // the cosine filter's output, from m0 on
    if (sliding && filter == PhasorFilter::Cosine) {
        yc.reserve(i1 - m0);
        for (std::size_t m = m0; m < m_first; ++m) yc.push_back(slide.next(values, m).real());
    }
    for (std::size_t m = m_first; m < i1; m += stride) {
        std::complex<double> Z;
        if (filter == PhasorFilter::None) {
            Z = solve(values[m], 1.0, values[m - Nq], late);
        } else if (sliding) {
            const std::complex<double> v = slide.next(values, m);
            if (filter == PhasorFilter::Cosine) {
                yc.push_back(v.real());
                Z = solve(v.real(), F.hc, yc[m - Nq - m0], F.hc * late);
            } else {
                Z = solve(v.real(), F.hc, v.imag(), F.hs);
            }
        } else if (filter == PhasorFilter::Cosine) {
            // the cosine output now and a quarter cycle earlier
            Z = solve(apply(F.c, values, m), F.hc, apply(F.c, values, m - Nq), F.hc * late);
        } else {
            Z = solve(apply(F.c, values, m), F.hc, apply(F.s, values, m), F.hs);
        }
        const double mag = std::abs(Z);
        const double psi = std::arg(Z);                          // instantaneous phase at m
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

void SlidingPhasor::start(double sample_rate, double f0) {
    *this = SlidingPhasor();
    if (!(sample_rate > 0) || !(f0 > 0)) return;
    const std::size_t N = static_cast<std::size_t>(std::lround(sample_rate / f0));
    if (N < 2) return;
    rate_ = sample_rate;
    f0_ = f0;
    nq_ = (N + 2) / 4;
    history_ = phasorHistory(sample_rate, f0, PhasorFilter::Cosine);
    const double w = 2.0 * kPi * f0 / sample_rate;
    const Filters F = filtersFor(w, N);
    c_ = F.c;
    s_ = F.s;
    hc_ = F.hc;
    late_ = std::polar(1.0, -w * static_cast<double>(nq_));
    gain_ = 2.0 / static_cast<double>(N);
    turn_ = std::polar(1.0, w);
    leave_ = std::polar(gain_, w * static_cast<double>(N));
    yc_.assign(nq_, kNaN_);     // the cosine output of the last quarter cycle
}

std::complex<double> SlidingPhasor::push(double x) {
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    if (c_.empty()) return {kNaN, kNaN};
    // (the samples kept: those the next phasor needs, and room before they are moved down)
    if (x_.size() >= 8 * (history_ + 1)) x_.erase(x_.begin(), x_.end() - static_cast<std::ptrdiff_t>(history_));
    x_.push_back(x);
    ++count_;
    const std::size_t N = c_.size(), m = x_.size() - 1;
    if (x_.size() < N) return {kNaN, kNaN};
    // the filters' outputs slide from one sample to the next (see Sliding),
    // made afresh once a cycle and while a sample of the cycle is missing
    if (since_ == 0 || since_ >= N || std::isnan(v_.real()) || std::isnan(v_.imag())) {
        v_ = {apply(c_, x_, m), apply(s_, x_, m)};
        since_ = 1;
    } else {
        v_ = gain_ * x_[m] + turn_ * v_ - leave_ * x_[m - N];
        ++since_;
    }
    // the cosine output now and a quarter cycle earlier
    const double earlier = yc_[at_];
    yc_[at_] = v_.real();
    at_ = (at_ + 1) % yc_.size();
    ++outputs_;
    if (outputs_ <= nq_) return {kNaN, kNaN};
    const std::complex<double> Z = solve(v_.real(), hc_, earlier, hc_ * late_);
    if (std::isnan(Z.real()) || std::isnan(Z.imag())) return {kNaN, kNaN};
    const double theta = 2.0 * kPi * f0_ * (static_cast<double>(count_ - 1) / rate_);
    return std::polar(std::abs(Z), std::arg(Z) - theta);
}

Onset onset(const std::vector<double>& x, double sample_rate, double f0) {
    Onset r;
    const std::size_t N = f0 > 0 ? static_cast<std::size_t>(std::lround(sample_rate / f0)) : 0;
    if (N == 0 || x.size() < 3 * N) {
        r.error = "too short for a cycle delta";
        return r;
    }
    // x(n) - x(n - one cycle), the cycle as long as it is: 19.2 samples at
    // 960 Hz in a 50 Hz system, between two samples (a whole N there leaves
    // a steady wave a delta of a fifth of itself)
    const double P = sample_rate / f0;
    const std::size_t q = static_cast<std::size_t>(std::floor(P));
    const double frac = P - static_cast<double>(q);
    std::vector<double> d(x.size(), 0.0);
    double dmax = 0.0;
    for (std::size_t n = std::max(N, q + 1); n < x.size(); ++n) {
        const double back = x[n - q] - frac * (x[n - q] - x[n - q - 1]);
        d[n] = std::abs(x[n] - back);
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

void cycleRms(const double* x, std::size_t n, std::size_t N, std::size_t from, std::size_t to, double* out) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    to = std::min(to, n);
    double acc = 0.0;
    bool have = false;
    for (std::size_t i = from; i < to; ++i) {
        if (N < 1 || i + 1 < N) { out[i] = nan; continue; }
        if (!have || i % N == 0) {          // summed afresh once a cycle: no drift
            acc = 0.0;
            for (std::size_t k = i + 1 - N; k < i; ++k) acc += x[k] * x[k];
            have = true;
        } else {
            acc -= x[i - N] * x[i - N];
        }
        acc += x[i] * x[i];
        out[i] = std::sqrt(std::max(acc, 0.0) / static_cast<double>(N));
    }
}

}  // namespace measure
