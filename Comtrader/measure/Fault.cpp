#include "measure/Fault.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "measure/Measure.hpp"

namespace measure {

namespace {

constexpr double kPi = 3.14159265358979323846;
const Complex kA = std::polar(1.0, 2.0 * kPi / 3.0);

using Waves = std::array<const std::vector<double>*, 3>;

// RMS phasor of the N samples before n1, on the frame of sample 0
Complex cyclePhasor(const std::vector<double>& x, double fs, double f0, std::size_t n1, std::size_t N) {
    // the cycle need not be N samples whole (19.2 at 960 Hz in a 50 Hz system)
    return measure::fitPhasor(x, fs, f0, n1 - N, n1, 0.0) / std::sqrt(2.0);
}

// The level under a sinusoid at f0 over [i0, i1): x = c + A cos + B sin,
// least squares. Over whole cycles, the mean; over 17 samples of a cycle of
// 16.67 the mean holds a part of the wave, and taken off it bends it.
double levelOf(const std::vector<double>& x, double fs, double f0, std::size_t i0, std::size_t i1) {
    const double w = 2.0 * kPi * f0 / fs;
    double m[3][3] = {}, b[3] = {};
    for (std::size_t k = i0; k < i1; ++k) {
        const double e[3] = {1.0, std::cos(w * static_cast<double>(k)), std::sin(w * static_cast<double>(k))};
        for (int r = 0; r < 3; ++r) {
            b[r] += e[r] * x[k];
            for (int c = 0; c < 3; ++c) m[r][c] += e[r] * e[c];
        }
    }
    auto det3 = [](const double a[3][3]) {
        return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
               a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    };
    const double d = det3(m);
    if (!(std::abs(d) > 1e-12 * std::pow(m[0][0], 3))) return i1 > i0 ? b[0] / m[0][0] : 0.0;
    double mc[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) mc[r][c] = c == 0 ? b[r] : m[r][c];
    return det3(mc) / d;
}

// zero, positive, negative of phase a; `acb`: the phases turn a-c-b
std::array<Complex, 3> sequences(const std::array<Complex, 3>& p, bool acb) {
    const Complex& a = p[0];
    const Complex& b = acb ? p[2] : p[1];
    const Complex& c = acb ? p[1] : p[2];
    return {(a + b + c) / 3.0, (a + kA * b + kA * kA * c) / 3.0, (a + kA * kA * b + kA * c) / 3.0};
}

// r[n1]: the RMS of the samples [n1 - N, n1), for n1 >= N
std::vector<double> cycleRms(const std::vector<double>& x, std::size_t N) {
    std::vector<double> r(x.size() + 1, 0.0);
    double s = 0.0;
    for (std::size_t n = 0; n < x.size(); ++n) {
        s += x[n] * x[n];
        if (n >= N) s -= x[n - N] * x[n - N];
        if (n + 1 >= N) r[n + 1] = std::sqrt(std::max(s, 0.0) / static_cast<double>(N));
    }
    return r;
}

// The sequence components a fault's type is told from, of the currents or of
// the voltages: d1 the change of the positive sequence from before, x2 and x0
// the negative and the zero in the fault; base, the positive sequence before.
struct Seq {
    bool has = false;
    Complex d1, x2, x0;
    double base = 0.0;
};

// `pos`: the places (in the order the phases turn) the fault takes.
struct Kind {
    bool ok = false;
    std::array<bool, 3> pos{};
    bool ground = false;
    double r2 = 0.0, r0 = 0.0, angle = 0.0;
    bool has_other = false;
    double other = 0.0;
};

// With phase a as the reference, a fault of phase a to ground has x2 = x0 =
// dx1; of b-c, x2 = -dx1 and no x0; of b-c to ground, x2 and x0 both against
// dx1; the other phases, the same turned by a third. So:
//  - no x2 and no x0: the three phases;
//  - the ground takes part when there is x0 beside x2, in this set or in the
//    other (an end with no grounded source behind it feeds no I0, and its
//    voltages still show V0);
//  - with the ground, x0 against x2 says which phase stands apart (in phase
//    for a, a third of a turn for b, two for c: it does not depend on the
//    load), and x2 against dx1, half a turn apart in the two cases, whether
//    that phase is the faulted one or the two others are;
//  - without it, x2 against dx1 is nearest 60, 180 or 300 degrees: a-b, b-c,
//    c-a. A load that answers the fault (motors) moves this angle by tens of
//    degrees: hence the nearest of three, a third of a turn apart.
// The angle of x2 against dx1 is taken from the two sets together.
Kind kindOf(const Seq& s, const Seq& o) {
    Kind k;
    const double m1 = std::abs(s.d1), m2 = std::abs(s.x2), m0 = std::abs(s.x0);
    if (!s.has || !(m1 > 0.0) || m1 < 0.2 * std::max(m2, m0)) return k;   // no positive sequence to tell it from
    k.r2 = m2 / m1;
    k.r0 = m0 / m1;
    double arg2 = m2 > 0.0 ? std::arg(s.x2 / s.d1) : 0.0;
    k.angle = arg2 * 180.0 / kPi;
    // the same angle in the other set, where it has one: the two together
    // (a load that answers the fault turns the currents' and leaves the
    // voltages', which the source behind the place sets)
    if (o.has && std::abs(o.d1) >= 0.03 * o.base && std::abs(o.x2) >= 0.2 * std::abs(o.d1) && m2 > 0.0) {
        k.has_other = true;
        k.other = std::arg(o.x2 / o.d1) * 180.0 / kPi;
        const Complex both = std::polar(1.0, arg2) + std::polar(1.0, k.other * kPi / 180.0);
        if (std::abs(both) > 0.5) arg2 = std::arg(both);
    }
    auto wrap = [](long v, long n) { return static_cast<std::size_t>(((v % n) + n) % n); };
    const double third = 2.0 * kPi / 3.0;
    if (k.r2 < 0.2 && k.r0 < 0.2) {
        k.pos = {true, true, true};
        k.ok = true;
        return k;
    }
    const Seq* z = nullptr;   // the set whose zero sequence shows the ground
    if (m0 >= 0.15 * m2 && k.r0 >= 0.05) z = &s;
    else if (o.has && std::abs(o.x0) >= 0.15 * std::abs(o.x2) && std::abs(o.x0) >= 0.03 * o.base) z = &o;
    if (z == nullptr) {
        static const std::array<std::array<bool, 3>, 3> two = {{{true, true, false}, {false, true, true}, {true, false, true}}};
        k.pos = two[wrap(std::lround((arg2 - kPi / 3.0) / third), 3)];
    } else if (std::abs(z->x2) > 0.05 * std::abs(z->x0) && (z != &s || k.r2 >= 0.2)) {
        const std::size_t g = wrap(std::lround(std::arg(z->x0 / z->x2) / third), 3);
        const bool alone = m2 > 0.0 ? std::cos(arg2 - third * static_cast<double>(g)) >= 0.0 : true;
        for (std::size_t p = 0; p < 3; ++p) k.pos[p] = alone ? p == g : p != g;
        k.ground = true;
    } else {
        // two phases to a ground that takes nearly all: no negative sequence
        // to speak of, and x0 against dx1 (of the set that shows the ground)
        if (!(std::abs(z->d1) > 0.0)) return k;
        switch (wrap(std::lround(std::arg(z->x0 / z->d1) / (kPi / 3.0)), 6)) {
            case 3: k.pos = {false, true, true}; break;
            case 5: k.pos = {true, true, false}; break;
            case 1: k.pos = {true, false, true}; break;
            default: return k;
        }
        k.ground = true;
    }
    k.ok = true;
    return k;
}

}  // namespace

FaultAnalysis analyzeFault(const std::vector<double>& va, const std::vector<double>& vb,
                           const std::vector<double>& vc, const std::vector<double>& ia,
                           const std::vector<double>& ib, const std::vector<double>& ic,
                           double sample_rate, double f0, const FaultOptions& options) {
    FaultAnalysis r;
    Waves v{&va, &vb, &vc}, c{&ia, &ib, &ic};
    r.has_v = !va.empty() && !vb.empty() && !vc.empty();
    r.has_i = !ia.empty() && !ib.empty() && !ic.empty();
    if (!r.has_v && !r.has_i) {
        r.error = "neither three voltages nor three currents";
        return r;
    }
    const double fs = sample_rate;
    if (!(fs > 0.0) || !(f0 > 0.0)) {
        r.error = "no sampling rate or no frequency";
        return r;
    }
    std::size_t n = static_cast<std::size_t>(-1);
    for (const Waves* w : {&v, &c})
        if ((w == &v && r.has_v) || (w == &c && r.has_i))
            for (const std::vector<double>* x : *w) n = std::min(n, x->size());
    const std::vector<double>* par = r.has_i && options.parallel != nullptr && !options.parallel->empty() ? options.parallel : nullptr;
    if (par != nullptr) n = std::min(n, par->size());
    const std::size_t N = static_cast<std::size_t>(std::lround(fs / f0));
    r.cycle = N;
    if (N < 4 || n < 3 * N) {
        r.error = "the record is shorter than three cycles";
        return r;
    }
    // ---- samples missing (NaN: a recorder's gap, an empty field): one would
    // spoil every phasor and RMS whose cycle holds it. Filled with the cycle
    // before them (after them, at the record's start), which keeps the wave
    std::array<std::vector<double>, 7> filled_own;
    {
        std::size_t slot = 0;
        auto fill = [&](const std::vector<double>*& x) {
            const std::vector<double>& in = *x;
            std::size_t missing = 0;
            for (std::size_t k = 0; k < n; ++k) missing += std::isnan(in[k]) ? 1 : 0;
            if (missing == 0) return;
            std::vector<double>& y = filled_own[slot++];
            y.assign(in.begin(), in.begin() + static_cast<long>(n));
            for (std::size_t k = N; k < n; ++k)
                if (std::isnan(y[k])) y[k] = y[k - N];
            for (std::size_t k = n - N; k-- > 0;)
                if (std::isnan(y[k])) y[k] = y[k + N];
            for (double& e : y)
                if (std::isnan(e)) e = 0.0;   // a channel missing all but less than a cycle
            r.filled = std::max(r.filled, missing);
            x = &y;
        };
        for (Waves* w : {&v, &c})
            if ((w == &v && r.has_v) || (w == &c && r.has_i))
                for (const std::vector<double>*& x : *w) fill(x);
        if (par != nullptr) fill(par);
    }

    const double end_t = static_cast<double>(n - 1) / fs;
    auto indexOf = [&](double t) {
        return std::min(n, static_cast<std::size_t>(std::max(0.0, std::floor(t * fs + 1e-9))) + 1);
    };

    // ---- the onset: the phase that shows it first, in the currents; in the
    // voltages when no current does
    std::size_t on = 0;
    {
        std::string why;
        for (const Waves* w : {&c, &v}) {
            if ((w == &c && !r.has_i) || (w == &v && !r.has_v)) continue;
            for (int p = 0; p < 3; ++p) {
                const Onset os = faultOnset(*(*w)[static_cast<std::size_t>(p)], fs, f0);
                if (!os.found) {
                    if (why.empty()) why = os.error;
                    continue;
                }
                if (os.index >= n) continue;
                if (r.onset_phase < 0 || os.index < on) {
                    on = os.index;
                    r.onset_phase = p;
                    r.onset_by = os.how;
                }
            }
            if (r.onset_phase >= 0) {
                r.onset_from = w == &c ? "currents" : "voltages";
                break;
            }
        }
        if (r.onset_phase < 0) {
            r.error = "nothing starts in these channels" + (why.empty() ? std::string() : " (" + why + ")");
            return r;
        }
    }
    r.found = true;
    r.onset = static_cast<double>(on) / fs;

    // ---- a channel's offset: the mean of the whole cycle before the fault,
    // which an alternating quantity does not have. Taken off: left in, an
    // open pole would seem to carry it, and the peaks would hold it.
    std::array<std::vector<double>, 3> v_own, c_own;
    if (on >= N + N / 4) {
        for (int set = 0; set < 2; ++set) {
            if ((set == 0 && !r.has_v) || (set == 1 && !r.has_i)) continue;
            Waves& w = set == 0 ? v : c;
            for (std::size_t p = 0; p < 3; ++p) {
                const double mean = levelOf(*w[p], fs, f0, on - N / 4 - N, on - N / 4);
                (set == 0 ? r.v_offset : r.i_offset)[p] = mean;
                if (mean == 0.0) continue;
                std::vector<double>& own = (set == 0 ? v_own : c_own)[p];
                own.assign(w[p]->begin(), w[p]->begin() + static_cast<long>(n));
                for (double& x : own) x -= mean;
                w[p] = &own;
            }
        }
    }

    // ---- each pole: the stretch of current that holds the fault. Where it
    // ends the pole has opened, or the fault was cleared elsewhere and the
    // current is back to a load: told by the cycle after it, against the one
    // before the fault
    std::array<std::vector<double>, 3> irms;
    std::size_t e0 = n;   // where the first current of the fault ends
    if (r.has_i) {
        const double tq = r.onset + 1.0 / f0;
        for (std::size_t p = 0; p < 3; ++p) {
            const std::vector<double>& x = *c[p];
            irms[p] = cycleRms(x, N);
            double peak = 0.0;
            for (std::size_t k = 0; k < n; ++k) peak = std::max(peak, std::abs(x[k]));
            if (!(peak > 0.0)) continue;
            const std::vector<std::pair<double, double>> spans = flows(x, fs, f0, 0.05 * peak);
            for (std::size_t k = 0; k < spans.size(); ++k) {
                // the stretch that is there at the onset, or starts within a cycle of it
                if (!(spans[k].second > r.onset + 2.0 / fs && spans[k].first <= tq)) continue;
                FaultPole& pole = r.poles[p];
                pole.flows = true;
                // within a cycle of the record's end it cannot be said to have stopped
                if (!(spans[k].second < end_t - 1.0 / f0)) break;
                const std::size_t ie = indexOf(spans[k].second);
                e0 = std::min(e0, ie);
                double in_fault = 0.0;
                for (std::size_t n1 = std::max(on, N); n1 <= ie; ++n1) in_fault = std::max(in_fault, irms[p][n1]);
                const double pre = on >= N ? irms[p][on] : 0.0;
                const std::size_t a0 = std::min(n, ie + N / 8), a1 = std::min(n, a0 + N);
                if (a1 < a0 + N / 4) break;
                double post = 0.0;
                for (std::size_t m = a0; m < a1; ++m) post += x[m] * x[m];
                post = std::sqrt(post / static_cast<double>(a1 - a0));
                if (!(post < 0.3 * pre || post < 0.002 * in_fault)) break;   // a load goes on
                pole.interrupted = true;
                pole.end = spans[k].second;
                if (k + 1 < spans.size()) {
                    pole.returns = true;
                    pole.back = spans[k + 1].first;
                }
                break;
            }
        }
    }

    // ---- the three instants. Before: the cycle that ends a quarter of a
    // cycle ahead of the onset. In the fault: a whole cycle inside it, the
    // latest up to the third from the onset in which the fault is still all
    // there (its change from before, over 0.6 of the largest: a fault of two
    // cycles is not measured in its third), and before the first of its
    // currents ends.
    auto phasorsAt = [&](std::size_t n1) {
        FaultPhasors ph;
        ph.has = true;
        ph.t = static_cast<double>(n1) / fs;
        for (std::size_t p = 0; p < 3; ++p) {
            if (r.has_v) {
                ph.v[p] = cyclePhasor(*v[p], fs, f0, n1, N);
                ph.vres[p] = measure::sineResidual(*v[p], fs, f0, n1 - N, n1);
            }
            if (r.has_i) {
                ph.i[p] = cyclePhasor(*c[p], fs, f0, n1, N);
                ph.ires[p] = measure::sineResidual(*c[p], fs, f0, n1 - N, n1);
            }
        }
        if (par != nullptr) {
            ph.has_par = true;
            ph.par = cyclePhasor(*par, fs, f0, n1, N);
        }
        return ph;
    };
    if (on >= N + N / 4) r.before = phasorsAt(on - N / 4);
    {
        const std::size_t top = std::min(n, e0 > N / 8 ? e0 - N / 8 : e0);
        const std::size_t step = std::max<std::size_t>(1, N / 4);
        std::size_t best = 0;
        std::vector<std::pair<std::size_t, double>> tries;
        double largest = 0.0;
        for (std::size_t n1 = on + N; n1 <= std::min(top, on + 3 * N); n1 += step) {
            const FaultPhasors ph = phasorsAt(n1);
            double change = 0.0;
            for (std::size_t p = 0; p < 3; ++p)
                change += r.has_i ? std::abs(ph.i[p] - r.before.i[p]) : std::abs(ph.v[p] - r.before.v[p]);
            tries.emplace_back(n1, change);
            largest = std::max(largest, change);
        }
        for (const auto& [n1, change] : tries)
            if (change >= 0.6 * largest) best = n1;
        if (best != 0 && best >= on + N + 3 * N / 4) {
            // the dc of a fault current, decaying, sets the phasor of a cycle
            // turning around its value (3 or 4 % off, three cycles in, with a
            // time constant of 30 ms): four cycles a quarter apart, averaged,
            // cancel it, and the harmonics stay out as in each
            r.during = phasorsAt(best);
            r.during.averaged = true;
            for (std::size_t q = 1; q < 4; ++q) {
                const FaultPhasors e = phasorsAt(best - q * N / 4);
                for (std::size_t p = 0; p < 3; ++p) {
                    r.during.v[p] += e.v[p];
                    r.during.i[p] += e.i[p];
                    // (std::max drops a NaN on its right)
                    if (!std::isnan(r.during.vres[p])) r.during.vres[p] = std::max(r.during.vres[p], e.vres[p]);
                    if (!std::isnan(r.during.ires[p])) r.during.ires[p] = std::max(r.during.ires[p], e.ires[p]);
                }
                r.during.par += e.par;
            }
            for (std::size_t p = 0; p < 3; ++p) {
                r.during.v[p] /= 4.0;
                r.during.i[p] /= 4.0;
            }
            r.during.par /= 4.0;
        } else if (best != 0) {
            r.during = phasorsAt(best);
        } else {
            // shorter than a cycle: the cycle that holds what there is of it
            r.during = phasorsAt(std::min(n, std::max({top, on + N / 2, N})));
            r.during.partial = true;
        }
    }
    const std::size_t nd = static_cast<std::size_t>(std::lround(r.during.t * fs));

    // the order the phases turn: where the positive sequence is the larger one
    {
        std::vector<const std::array<Complex, 3>*> tries;
        if (r.before.has && r.has_v) tries.push_back(&r.before.v);
        if (r.before.has && r.has_i) tries.push_back(&r.before.i);
        if (r.has_v) tries.push_back(&r.during.v);
        if (r.has_i) tries.push_back(&r.during.i);
        double largest = 0.0;
        for (const auto* t : tries)
            for (const Complex& z : *t) largest = std::max(largest, std::abs(z));
        for (const auto* t : tries) {
            const std::array<Complex, 3> s = sequences(*t, false);
            const double pos = std::abs(s[1]), neg = std::abs(s[2]);
            // a set too small to say (a line with no load before the fault) is passed over
            const bool is_v = t == &r.before.v || t == &r.during.v;
            double own = 0.0;
            for (const Complex& z : *t) own = std::max(own, std::abs(z));
            if (!is_v && own < 0.02 * largest && r.has_v) continue;
            if (std::max(pos, neg) > 0.0 && std::abs(pos - neg) > 0.2 * std::max(pos, neg)) {
                r.acb = neg > pos;
                break;
            }
        }
    }
    auto withSequences = [&](FaultPhasors& ph) {
        if (!ph.has) return;
        if (r.has_v) ph.vseq = sequences(ph.v, r.acb);
        if (r.has_i) ph.iseq = sequences(ph.i, r.acb);
    };
    withSequences(r.before);
    withSequences(r.during);

    // ---- a change that ends a disturbance is not a fault's start: no
    // current rises and no voltage falls (a record that starts in the fault,
    // with less than a cycle before it: its first change is the clearing)
    if (r.before.has) {
        bool rises = false, falls = false;
        for (std::size_t p = 0; p < 3; ++p) {
            if (r.has_i && std::abs(r.during.i[p]) > 1.05 * std::abs(r.before.i[p])) rises = true;
            if (r.has_v && std::abs(r.during.v[p]) < 0.95 * std::abs(r.before.v[p])) falls = true;
        }
        if (!rises && !falls) {
            char b[40];
            std::snprintf(b, sizeof b, "%.4f", r.onset);
            r.found = false;
            r.starts_in = true;
            r.error = std::string("the record starts in it: the first change, at ") + b + " s, ends it (" +
                      (r.has_i ? "the currents fall" : "the voltages rise") +
                      "), and there is no cycle before the fault to measure it against";
            return r;
        }
    }

    // ---- the type, of the phasors of one cycle in the fault
    struct Told {
        bool ok = false;
        Kind k;
        std::string from;
        std::array<bool, 3> phases{};
        std::string type;
    };
    auto typeOf = [&](const FaultPhasors& in) {
        auto seqOf = [&](bool from_i) {
            Seq q;
            q.has = from_i ? r.has_i : r.has_v;
            if (!q.has) return q;
            const std::array<Complex, 3>& d = from_i ? in.iseq : in.vseq;
            std::array<Complex, 3> b{};
            if (r.before.has) b = from_i ? r.before.iseq : r.before.vseq;
            q.d1 = d[1] - b[1];
            q.x2 = d[2] - b[2];
            q.x0 = d[0] - b[0];
            q.base = r.before.has ? std::abs(b[1]) : std::abs(d[1]);
            return q;
        };
        // from the set that showed the onset (currents that do not show the
        // fault say nothing of its type), then from the other
        Told t;
        const Seq si = seqOf(true), sv = seqOf(false);
        const bool i_first = r.onset_from == "currents";
        t.k = i_first ? kindOf(si, sv) : kindOf(sv, Seq());
        if (t.k.ok) {
            t.from = i_first ? "currents" : "voltages";
        } else {
            t.k = i_first ? kindOf(sv, si) : kindOf(si, sv);
            if (t.k.ok) t.from = i_first ? "voltages" : "currents";
        }
        if (!t.k.ok) return t;
        t.ok = true;
        // places in the order the phases turn, to the phases themselves
        t.phases[0] = t.k.pos[0];
        t.phases[r.acb ? 2 : 1] = t.k.pos[1];
        t.phases[r.acb ? 1 : 2] = t.k.pos[2];
        const int taken = (t.phases[0] ? 1 : 0) + (t.phases[1] ? 1 : 0) + (t.phases[2] ? 1 : 0);
        if (taken == 3) t.type = "ABC";
        else if (taken == 2) t.type = std::string(!t.phases[2] ? "AB" : !t.phases[0] ? "BC" : "CA") + (t.k.ground ? "G" : "");
        else t.type = std::string(t.phases[0] ? "A" : t.phases[1] ? "B" : "C") + "G";
        return t;
    };
    {
        const Told t = typeOf(r.during);
        if (t.ok) {
            r.type_from = t.from;
            r.phases = t.phases;
            r.ground = t.k.ground;
            r.neg_over_pos = t.k.r2;
            r.zero_over_pos = t.k.r0;
            r.angle_deg = t.k.angle;
            r.has_other_angle = t.k.has_other;
            r.other_angle_deg = t.k.other;
            r.type = t.type;
        }
    }

    // ---- a fault that takes more phases (a-g, then a-b-g): told cycle by
    // cycle after the one measured, until the first current ends; the new
    // type must hold for half a cycle to count
    if (!r.type.empty() && !r.during.partial) {
        const std::size_t top = std::min(n, e0 > N / 8 ? e0 - N / 8 : e0);
        const std::size_t step = std::max<std::size_t>(1, N / 4);
        std::string seen;
        std::size_t seen_at = 0, held = 0;
        for (std::size_t n1 = nd + step; n1 <= top; n1 += step) {
            FaultPhasors ph = phasorsAt(n1);
            withSequences(ph);
            const Told t = typeOf(ph);
            bool more = t.ok && t.type != r.type;
            for (std::size_t p = 0; p < 3 && more; ++p) more = !r.phases[p] || t.phases[p];
            if (more && t.k.ground == false && r.ground) more = false;
            if (!more) { seen.clear(); held = 0; continue; }
            if (t.type != seen) { seen = t.type; seen_at = n1; held = 0; }
            if (++held >= 2) {
                r.evolves_to = seen;
                r.evolves_t = static_cast<double>(seen_at) / fs;
                break;
            }
        }
    }

    // ---- the clearing: when the last faulted pole stops; or, if its current
    // goes on, when it falls to another level
    std::array<bool, 3> faulted = r.phases;
    if (r.type.empty() && r.has_i) {
        double top = 0.0;
        std::array<double, 3> pk{};
        for (std::size_t p = 0; p < 3; ++p) {
            for (std::size_t k = on; k < n; ++k) pk[p] = std::max(pk[p], std::abs((*c[p])[k]));
            top = std::max(top, pk[p]);
        }
        for (std::size_t p = 0; p < 3; ++p) faulted[p] = pk[p] >= 0.5 * top;
    }
    if (r.has_i) {
        bool all = true, any = false;
        double tc = 0.0;
        std::string by = "zero";
        for (std::size_t p = 0; p < 3; ++p) {
            if (!faulted[p] || !r.poles[p].flows) continue;
            any = true;
            if (r.poles[p].interrupted) {
                if (r.poles[p].end > tc) { tc = r.poles[p].end; by = "zero"; }
                continue;
            }
            const double in_fault = irms[p][nd], at_end = irms[p][n];
            if (!(at_end < 0.5 * in_fault)) { all = false; continue; }
            for (std::size_t n1 = nd; n1 <= n; ++n1)
                if (irms[p][n1] < 0.5 * (in_fault + at_end)) {
                    const double t = (static_cast<double>(n1) - 0.5 * static_cast<double>(N)) / fs;
                    if (t > tc) { tc = t; by = "level"; }
                    break;
                }
        }
        if (any && all && tc > r.onset) {
            r.cleared = true;
            r.clearing = tc;
            r.clearing_by = by;
        }
    }
    const std::size_t fe = r.cleared ? indexOf(r.clearing) : n;   // the fault: samples [on, fe)

    // ---- the largest currents, the lowest voltages
    if (r.has_i) {
        std::vector<double> res(n);
        for (std::size_t k = 0; k < n; ++k) res[k] = (*c[0])[k] + (*c[1])[k] + (*c[2])[k];
        const std::vector<double> rrms = cycleRms(res, N);
        for (std::size_t k = on; k < fe; ++k) r.residual_peak = std::max(r.residual_peak, std::abs(res[k]));
        for (std::size_t n1 = std::max(on, N); n1 <= fe; ++n1) r.residual_rms_max = std::max(r.residual_rms_max, rrms[n1]);
        for (std::size_t p = 0; p < 3; ++p) {
            FaultPole& pole = r.poles[p];
            for (std::size_t k = on; k < fe; ++k)
                if (std::abs((*c[p])[k]) > pole.peak) {
                    pole.peak = std::abs((*c[p])[k]);
                    pole.peak_t = static_cast<double>(k) / fs;
                }
            for (std::size_t n1 = std::max(on, N); n1 <= fe; ++n1) pole.rms_max = std::max(pole.rms_max, irms[p][n1]);
        }
    }
    if (r.has_v && fe >= on + N) {
        r.has_dip = true;
        for (std::size_t p = 0; p < 3; ++p) {
            const std::vector<double> vr = cycleRms(*v[p], N);
            double least = vr[on + N];
            for (std::size_t n1 = on + N; n1 <= fe; ++n1) least = std::min(least, vr[n1]);
            r.v_rms_min[p] = least;
        }
    }

    // ---- after: the second cycle from the clearing, or the record's last
    if (r.cleared) {
        const std::size_t ic0 = indexOf(r.clearing);
        std::size_t na = ic0 + 2 * N;
        if (na > n) na = n >= ic0 + N + N / 4 ? n : 0;
        if (na != 0) {
            r.after = phasorsAt(na);
            withSequences(r.after);
        }
    }

    // ---- a channel's residual where it has a sine to measure it against:
    // over 5 % of the largest of its kind in the three instants
    {
        double vmax = 0.0, imax = 0.0;
        for (const FaultPhasors* ph : {&r.before, &r.during, &r.after})
            if (ph->has)
                for (std::size_t p = 0; p < 3; ++p) {
                    vmax = std::max(vmax, std::abs(ph->v[p]));
                    imax = std::max(imax, std::abs(ph->i[p]));
                }
        for (FaultPhasors* ph : {&r.before, &r.during, &r.after})
            for (std::size_t p = 0; p < 3; ++p) {
                if (!(std::abs(ph->v[p]) >= 0.05 * vmax)) ph->vres[p] = NAN;
                if (!(std::abs(ph->i[p]) >= 0.05 * imax)) ph->ires[p] = NAN;
            }
    }

    // ---- the direction the angles are told from: V1's (I1's without
    // voltages), at each instant; where it is too small, the one from before
    {
        auto base = [&](const FaultPhasors& ph) { return r.has_v ? ph.vseq[1] : ph.iseq[1]; };
        double largest = 0.0;
        for (const FaultPhasors* ph : {&r.before, &r.during, &r.after})
            if (ph->has) largest = std::max(largest, std::abs(base(*ph)));
        Complex kept(1.0, 0.0);
        bool has_kept = false;
        for (FaultPhasors* ph : {&r.before, &r.during, &r.after}) {
            if (!ph->has) continue;
            const Complex b = base(*ph);
            if (std::abs(b) > 0.05 * largest && std::abs(b) > 0.0) {
                ph->ref = b / std::abs(b);
                if (!has_kept) { kept = ph->ref; has_kept = true; }
            } else {
                ph->ref = kept;
            }
        }
    }

    // ---- the impedance of the fault's loop
    if (r.has_v && r.has_i && !r.type.empty()) {
        const int taken = (r.phases[0] ? 1 : 0) + (r.phases[1] ? 1 : 0) + (r.phases[2] ? 1 : 0);
        std::size_t p = 0, q = 0;
        if (taken == 3) {
            r.loop = "1";
        } else if (taken == 2) {
            p = !r.phases[2] ? 0 : !r.phases[0] ? 1 : 2;
            q = (p + 1) % 3;
            r.loop = p == 0 ? "ab" : p == 1 ? "bc" : "ca";
        } else {
            p = r.phases[0] ? 0 : r.phases[1] ? 1 : 2;
            r.loop = p == 0 ? "ag" : p == 1 ? "bg" : "cg";
            r.with_k0 = options.has_k0;
            r.with_k0m = options.has_k0m && par != nullptr;
        }
        // V over I of the loop; false where its current is too small to divide by
        auto loopZ = [&](const FaultPhasors& d, Complex& z) {
            Complex vl, il;
            if (taken == 3) {
                vl = sequences(d.v, r.acb)[1];
                il = sequences(d.i, r.acb)[1];
            } else if (taken == 2) {
                vl = d.v[p] - d.v[q];
                il = d.i[p] - d.i[q];
            } else {
                vl = d.v[p];
                il = d.i[p];
                if (options.has_k0) il += options.k0 * (d.i[0] + d.i[1] + d.i[2]);
                if (r.with_k0m) il += options.k0m * d.par;
            }
            double imax = 0.0;
            for (const Complex& x : d.i) imax = std::max(imax, std::abs(x));
            if (!(std::abs(il) > 0.02 * imax) || !(std::abs(il) > 0.0)) return false;
            z = vl / il;
            return true;
        };
        r.has_z = loopZ(r.during, r.z);
        const std::size_t step = std::max<std::size_t>(1, N / 4);
        const std::size_t last = std::min(n, e0);
        for (std::size_t n1 = on + N; n1 <= last; n1 += step) {
            Complex z;
            if (!loopZ(phasorsAt(n1), z)) continue;
            r.z_t.push_back(static_cast<double>(n1) / fs);
            r.z_path.push_back(z);
        }
    }
    return r;
}

}  // namespace measure
