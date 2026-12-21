// measure::analyzeFault on faults made here, whose answers are known. Each
// type, from its sequence components, on a loaded line (load 300 A, fault
// currents of kiloamperes with their decaying offset), cleared by a breaker
// that opens each pole at its current zero; the phases turning a-c-b; a load
// that answers the fault; an end that feeds no zero sequence; an end that
// feeds only zero sequence; a fault cleared elsewhere, whose current goes
// back to the load; a record that ends in the fault; voltages alone; offsets
// in the channels.
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <string>
#include <vector>

#include "measure/Fault.hpp"

using Complex = std::complex<double>;

static int fails = 0;
static void check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    fails += !ok;
}

static const double kPi = 3.14159265358979323846;
static double fs = 4800.0;   // changed by the last cases: a cycle of 16.67 samples
static const double f0 = 60.0;
static const double t_on = 0.1003, t_open = t_on + 4.0 / f0, t_len = 0.30;
static const Complex kA = std::polar(1.0, 2.0 * kPi / 3.0);

// A fault as the place sees it: the currents it adds to the load (A, RMS
// phasors) and the voltages while it lasts (per unit of the voltage before).
struct Pattern {
    std::array<Complex, 3> i, v;
};

static std::array<Complex, 3> phases(const Complex& zero, const Complex& pos, const Complex& neg) {
    return {zero + pos + neg, zero + kA * kA * pos + kA * neg, zero + kA * pos + kA * kA * neg};
}

// From the sequence components of phase a: of the currents, of the voltages.
static Pattern fromSeq(const Complex& i0, const Complex& i1, const Complex& i2, const Complex& v0, const Complex& v1,
                       const Complex& v2) {
    return {phases(i0, i1, i2), phases(v0, v1, v2)};
}

// The same fault on the next phases: by 1, what was on a-b-c is on b-c-a
// (a to ground becomes b to ground, b-c becomes c-a); by 2, on c-a-b.
static Pattern turned(const Pattern& b, int by) {
    Pattern t;
    const Complex rot = by == 1 ? kA * kA : kA;
    for (std::size_t p = 0; p < 3; ++p) {
        const std::size_t from = (p + 3 - static_cast<std::size_t>(by)) % 3;
        t.i[p] = rot * b.i[from];
        t.v[p] = rot * b.v[from];
    }
    return t;
}

struct Case {
    std::array<std::vector<double>, 3> v, i;
};

// The load, then from t_on the fault's currents over it and its voltages.
// `breaker`: every pole opens at its first zero after open_at; else the fault
// ends at open_at (cleared elsewhere) and the load goes on. `len`: the
// record's length. `offset`: a level added to every channel (an input's own).
static Case make(const Pattern& f, bool breaker, double len = t_len, double offset = 0.0, double open_at = t_open) {
    Case c;
    const std::size_t n = static_cast<std::size_t>(std::lround(len * fs));
    const double w = 2.0 * kPi * f0, tau = 0.030;
    std::array<bool, 3> open{};
    for (std::size_t p = 0; p < 3; ++p) {
        c.v[p].resize(n);
        c.i[p].resize(n);
        const double ph = -2.0 * kPi * static_cast<double>(p) / 3.0;
        const Complex load = std::polar(300.0, ph - 20.0 * kPi / 180.0);
        double last = 0.0;
        for (std::size_t k = 0; k < n; ++k) {
            const double t = static_cast<double>(k) / fs;
            const bool in_fault = t >= t_on && (breaker || t < open_at);
            const Complex vp = in_fault && !open[p] ? f.v[p] : std::polar(1.0, ph);
            c.v[p][k] = std::sqrt(2.0) * 66.4 * std::abs(vp) * std::cos(w * t + std::arg(vp)) + 0.02 * offset;
            double x = std::sqrt(2.0) * std::abs(load) * std::cos(w * t + std::arg(load));
            if (in_fault) {
                const double a = std::sqrt(2.0) * std::abs(f.i[p]), th = std::arg(f.i[p]);
                // the fault's current starts from nothing: an offset that decays
                x += a * (std::cos(w * t + th) - std::cos(w * t_on + th) * std::exp(-(t - t_on) / tau));
            }
            if (breaker && t >= open_at && !open[p] && k > 0 && (last <= 0.0) != (x <= 0.0)) open[p] = true;
            last = x;
            c.i[p][k] = (open[p] ? 0.0 : x) + offset;
        }
    }
    return c;
}

static measure::FaultAnalysis run(const Case& c, bool swap_bc = false, bool no_i = false) {
    static const std::vector<double> none;
    const std::size_t b = swap_bc ? 2 : 1, cc = swap_bc ? 1 : 2;
    return measure::analyzeFault(c.v[0], c.v[b], c.v[cc], no_i ? none : c.i[0], no_i ? none : c.i[b],
                                 no_i ? none : c.i[cc], fs, f0);
}

int main() {
    // the fault's positive-sequence current: 80 degrees behind the voltage
    const Complex g = std::polar(1700.0, -80.0 * kPi / 180.0);
    // a to ground: the three sequences alike; the voltage of a falls to 0.4
    const Pattern ag = fromSeq(g, g, g, -0.2, 0.8, -0.2);
    // b-c: the negative against the positive, no zero; b and c come together
    const Pattern bc = fromSeq(0.0, g, -g, 0.0, 0.7, 0.3);
    // b-c to ground: the negative and the zero share what comes back
    const Pattern bcg = fromSeq(-0.4 * g, g, -0.6 * g, 0.12, 0.7, 0.18);
    // the three phases
    const Pattern abc = fromSeq(0.0, 2.0 * g, 0.0, 0.0, 0.3, 0.0);
    struct T {
        const char* type;
        Pattern f;
    };
    const std::vector<T> types = {
        {"AG", ag}, {"BG", turned(ag, 1)}, {"CG", turned(ag, 2)},
        {"AB", turned(bc, 2)}, {"BC", bc}, {"CA", turned(bc, 1)},
        {"ABG", turned(bcg, 2)}, {"BCG", bcg}, {"CAG", turned(bcg, 1)},
        {"ABC", abc},
    };
    for (const T& t : types) {
        const measure::FaultAnalysis r = run(make(t.f, true));
        check(r.found && r.type == t.type && r.type_from == "currents" && !r.acb,
              std::string(t.type) + ": told from the currents (" + r.type + ")");
        check(std::fabs(r.onset - t_on) < 0.0005, std::string(t.type) + ": onset within half a millisecond");
        // every pole opens at its first zero after t_open: within half a cycle
        check(r.cleared && r.clearing_by == "zero" && r.clearing > t_open && r.clearing < t_open + 0.5 / f0 + 1e-4,
              std::string(t.type) + ": cleared at the last pole's zero");
        check(r.before.has && std::fabs(std::abs(r.before.i[0]) - 300.0) < 1.0 &&
                  std::fabs(std::abs(r.before.v[1]) - 66.4) < 0.1,
              std::string(t.type) + ": 300 A and 66.4 kV before");
        check(r.after.has && std::abs(r.after.i[0]) < 1.0 && std::fabs(std::abs(r.after.v[2]) - 66.4) < 0.1,
              std::string(t.type) + ": no current after, the voltage back");
    }
    {
        // a to ground, closer: the current in the fault, the voltage's dip, the loop
        const measure::FaultAnalysis r = run(make(ag, true));
        const Complex expect = std::polar(300.0, -20.0 * kPi / 180.0) + 3.0 * g;
        check(std::fabs(std::abs(r.during.i[0]) - std::abs(expect)) < 0.03 * std::abs(expect),
              "AG: the current in the fault within 3 % (its offset not yet gone)");
        check(r.has_dip && std::fabs(r.v_rms_min[0] - 0.4 * 66.4) < 0.3 && std::fabs(r.v_rms_min[1] - 66.4) < 0.3,
              "AG: phase a falls to 0.4, b stays");
        check(r.poles[0].peak > 1.2 * std::sqrt(2.0) * 5100.0 && r.poles[0].rms_max > 5100.0,
              "AG: the peak holds the offset");
        check(r.has_z && r.loop == "ag" && !r.with_k0 &&
                  std::fabs(std::abs(r.z) - 0.4 * 66.4 / std::abs(r.during.i[0])) < 1e-4,
              "AG: the loop a-g, V/I with no k0");
        check(!r.z_path.empty() && r.z_t.size() == r.z_path.size() && r.z_t.front() >= r.onset + 1.0 / f0 - 1e-9 &&
                  r.z_t.back() <= r.clearing,
              "AG: the loop's path, from the first whole cycle to the clearing");
        check(std::fabs(r.neg_over_pos - 1.0) < 0.05 && std::fabs(r.zero_over_pos - 1.0) < 0.05 &&
                  std::fabs(r.angle_deg) < 3.0,
              "AG: I2 = I0 = dI1");
        // angles from V1 of the instant: the load 20 degrees behind
        const double ang = std::arg(r.before.i[0] * std::conj(r.before.ref)) * 180.0 / kPi;
        check(std::fabs(ang + 20.0) < 0.5, "AG: the load 20 degrees behind V1");
        // with the line's k0 the loop's current is Ia + k0 (Ia + Ib + Ic)
        measure::FaultOptions opt;
        opt.has_k0 = true;
        opt.k0 = std::polar(0.7, -5.0 * kPi / 180.0);
        const Case c = make(ag, true);
        const measure::FaultAnalysis k = measure::analyzeFault(c.v[0], c.v[1], c.v[2], c.i[0], c.i[1], c.i[2], fs, f0, opt);
        const Complex il = k.during.i[0] + opt.k0 * (k.during.i[0] + k.during.i[1] + k.during.i[2]);
        check(k.with_k0 && std::abs(k.z - k.during.v[0] / il) < 1e-9 && std::abs(k.z) < std::abs(r.z),
              "AG: with k0, V over Ia + k0 (Ia + Ib + Ic)");
    }
    {
        // b-c: the loop is Vbc over Ibc
        const measure::FaultAnalysis r = run(make(bc, true));
        check(r.has_z && r.loop == "bc" &&
                  std::abs(r.z - (r.during.v[1] - r.during.v[2]) / (r.during.i[1] - r.during.i[2])) < 1e-9,
              "BC: the loop b-c, Vbc over Ibc");
        check(!r.ground && r.zero_over_pos < 0.02, "BC: no zero sequence, no ground");
    }
    {
        // a double circuit: the other line's zero sequence couples into this
        // one. The voltage of the faulted phase at the relay is the drop
        // along the line to a bolted fault at m of it,
        //   Va = m (Z1 (Ia - I0) + Z0 I0 + Z0m I0p),
        // I0p the zero sequence of the other line: with k0 and k0m the loop
        // reads m Z1; with k0 alone, farther.
        const double m = 0.3, deg = kPi / 180.0;
        const Complex z1 = std::polar(0.020, 80.0 * deg), z0 = std::polar(0.060, 75.0 * deg),
                      z0m = std::polar(0.030, 72.0 * deg);   // kV per A
        const Complex i0 = 0.8 * g, i0p = 0.5 * std::polar(1.0, 5.0 * deg) * g;
        const Complex ia = std::polar(300.0, -20.0 * deg) + g + g + i0;   // the load and the fault
        Pattern dbl = fromSeq(i0, g, g, 0.0, 1.0, 0.0);
        dbl.v[0] = m * (z1 * (ia - i0) + z0 * i0 + z0m * i0p) / 66.4;
        const Case c = make(dbl, true);
        std::vector<double> par(c.i[0].size(), 0.0);   // the other line's residual, 3 I0p, from the onset
        for (std::size_t k = 0; k < par.size(); ++k) {
            const double t = static_cast<double>(k) / fs;
            if (t >= t_on) par[k] = std::sqrt(2.0) * std::abs(3.0 * i0p) * std::cos(2.0 * kPi * f0 * t + std::arg(i0p));
        }
        measure::FaultOptions opt;
        opt.has_k0 = true;
        opt.k0 = (z0 - z1) / (3.0 * z1);
        opt.parallel = &par;
        opt.has_k0m = true;
        opt.k0m = z0m / (3.0 * z1);
        const measure::FaultAnalysis r = measure::analyzeFault(c.v[0], c.v[1], c.v[2], c.i[0], c.i[1], c.i[2], fs, f0, opt);
        const Complex il = r.during.i[0] + opt.k0 * (r.during.i[0] + r.during.i[1] + r.during.i[2]) + opt.k0m * r.during.par;
        check(r.type == "AG" && r.with_k0 && r.with_k0m && r.during.has_par && std::abs(r.z - r.during.v[0] / il) < 1e-9,
              "double circuit: V over Ia + k0 (Ia + Ib + Ic) + k0m Ipar (" + r.type + ")");
        check(std::abs(r.during.par - 3.0 * i0p) < 0.01 * std::abs(3.0 * i0p), "double circuit: the other line's residual, 3 I0p");
        check(std::abs(r.z - m * z1) < 0.05 * std::abs(m * z1),
              "double circuit: the loop reads m Z1 within 5 % (" + std::to_string(std::abs(r.z) / std::abs(m * z1)) + ")");
        measure::FaultOptions alone = opt;
        alone.parallel = nullptr;
        alone.has_k0m = false;
        const measure::FaultAnalysis w = measure::analyzeFault(c.v[0], c.v[1], c.v[2], c.i[0], c.i[1], c.i[2], fs, f0, alone);
        check(!w.with_k0m && std::abs(w.z) > 1.10 * std::abs(m * z1),
              "double circuit: with k0 alone it reads more than 10 % farther (" + std::to_string(std::abs(w.z) / std::abs(m * z1)) + ")");
        // a loop between phases carries no zero sequence: the other line is not in it
        const Case cb = make(bc, true);
        const measure::FaultAnalysis b = measure::analyzeFault(cb.v[0], cb.v[1], cb.v[2], cb.i[0], cb.i[1], cb.i[2], fs, f0, opt);
        check(b.loop == "bc" && !b.with_k0m && std::abs(b.z - run(cb).z) < 1e-12, "double circuit: not in the loop b-c");
    }
    {
        // the phases turning a-c-b: the same waves with b and c given swapped
        const measure::FaultAnalysis bg = run(make(turned(ag, 1), true), true);
        check(bg.found && bg.acb && bg.type == "CG", "a-c-b: the fault of the second wave is c's (" + bg.type + ")");
        const measure::FaultAnalysis ab = run(make(turned(bc, 2), true), true);
        check(ab.acb && ab.type == "CA", "a-c-b: a-b becomes c-a (" + ab.type + ")");
    }
    {
        // a load that answers the fault (motors): the negative sequence 0.7 of
        // the change of the positive and half a sector off, as a record of a
        // fault between a and b under load showed. No zero sequence: two phases.
        const Pattern loaded = turned(fromSeq(0.0, g, -0.7 * std::polar(1.0, -31.0 * kPi / 180.0) * g, 0.0, 0.5, 0.5), 2);
        const measure::FaultAnalysis r = run(make(loaded, true));
        check(r.type == "AB" && std::fabs(r.angle_deg - 29.0) < 3.0, "AB, the load answering: x2/dx1 at 29 degrees, still a-b (" + r.type + ")");
    }
    {
        // an end with no grounded source behind it: no I0 here, V0 in the voltages
        const Pattern far = fromSeq(0.0, g, g, -0.3, 0.85, -0.15);
        const measure::FaultAnalysis r = run(make(far, true));
        check(r.type == "AG" && r.type_from == "currents" && r.zero_over_pos < 0.02,
              "AG seen with no I0: the ground told by V0 (" + r.type + ")");
        // and the two other phases to ground, the same way
        const Pattern far2 = fromSeq(0.0, g, -0.6 * g, 0.2, 0.7, 0.18);
        check(run(make(far2, true)).type == "BCG", "BCG seen with no I0 (" + run(make(far2, true)).type + ")");
    }
    {
        // an end that feeds only zero sequence (a grounded transformer, no source)
        const Pattern weak = fromSeq(g, 0.0, 0.0, -0.2, 0.8, -0.2);
        const measure::FaultAnalysis r = run(make(weak, true));
        check(r.type == "AG" && r.type_from == "voltages", "AG with zero sequence only: told from the voltages (" + r.type + ")");
    }
    {
        // cleared elsewhere: the current goes back to the load
        const measure::FaultAnalysis r = run(make(bc, false));
        check(r.found && r.type == "BC" && r.cleared && r.clearing_by == "level" &&
                  std::fabs(r.clearing - t_open) < 0.5 / f0,
              "BC cleared elsewhere: by the level, within half a cycle");
        check(r.after.has && std::fabs(std::abs(r.after.i[1]) - 300.0) < 3.0, "BC cleared elsewhere: the load after");
    }
    {
        // two cycles long and cleared elsewhere: measured inside it, not in the third cycle
        const double two = t_on + 2.0 / f0;
        const measure::FaultAnalysis r = run(make(turned(ag, 2), false, t_len, 0.0, two));
        check(r.type == "CG" && r.during.t <= two + 0.5 / fs && !r.during.partial && r.cleared &&
                  std::fabs(r.clearing - two) < 0.5 / f0,
              "CG of two cycles, cleared elsewhere: measured inside the fault (" + r.type + ")");
        // half a cycle long, a pole opening: said to be shorter than the cycle measured
        const measure::FaultAnalysis h = run(make(ag, true, t_len, 0.0, t_on + 0.3 / f0));
        check(h.found && h.during.partial && h.cleared && h.clearing < t_on + 1.0 / f0,
              "AG shorter than a cycle: found, cleared, its phasors marked partial (" + std::to_string(h.found) +
                  std::to_string(h.during.partial) + std::to_string(h.cleared) + " " + std::to_string(h.clearing) + " " + h.type + ")");
    }
    {
        // the record ends in the fault
        const measure::FaultAnalysis r = run(make(ag, true, t_on + 3.5 / f0));
        check(r.found && r.type == "AG" && !r.cleared && !r.after.has, "AG, the record ends in the fault: not cleared");
    }
    {
        // an offset in every channel (70 A, 1.4 kV): the poles still open
        const measure::FaultAnalysis r = run(make(ag, true, t_len, 70.0));
        check(std::fabs(r.i_offset[1] - 70.0) < 0.5 && std::fabs(r.v_offset[0] - 1.4) < 0.05, "offsets: found, 70 A and 1.4 kV");
        check(r.type == "AG" && r.cleared && r.poles[0].interrupted && r.poles[1].interrupted && r.poles[2].interrupted &&
                  r.clearing < t_open + 0.5 / f0 + 1e-4,
              "offsets: the three poles open, the clearing where it is");
        check(r.poles[0].peak < run(make(ag, true)).poles[0].peak + 1.0, "offsets: not in the peak");
    }
    {
        // voltages alone
        const measure::FaultAnalysis r = run(make(bc, true), false, true);
        check(r.found && !r.has_i && r.onset_from == "voltages" && std::fabs(r.onset - t_on) < 0.0005,
              "voltages alone: the onset");
        check(r.type == "BC" && r.type_from == "voltages" && !r.cleared, "voltages alone: the type (" + r.type + ")");
    }
    {
        // nothing happens
        const Pattern none = fromSeq(0.0, 0.0, 0.0, 0.0, 1.0, 0.0);
        const measure::FaultAnalysis r = run(make(none, false));
        check(!r.found && !r.error.empty(), "no fault: " + r.error);
    }
    {
        // the loop in the fault, against the circuit's: the decaying dc of
        // the current (30 ms) sets the phasor of one cycle turning around its
        // value, 3 or 4 % off three cycles in; four cycles averaged, within 1 %
        const measure::FaultAnalysis r = run(make(ag, true));
        const Complex z = 0.4 * 66.4 / (std::polar(300.0, -20.0 * kPi / 180.0) + 3.0 * g);
        check(r.during.averaged && std::abs(r.z - z) < 0.01 * std::abs(z),
              "AG: the loop within 1 % of V/I of the circuit, its dc averaged out");
    }
    {
        // the record starts less than a cycle before the fault: its first
        // change may be the clearing, which is not a fault's start. Told
        // so, or the onset where it is; never a fault at the clearing
        const Case full = make(ag, true);
        int said = 0, found = 0;
        bool wrong = false;
        std::string what;
        for (double before = 0.05; before < 1.0; before += 0.05) {
            Case c;
            const std::size_t from = static_cast<std::size_t>(std::lround((t_on - before / f0) * fs));
            for (std::size_t p = 0; p < 3; ++p) {
                c.v[p].assign(full.v[p].begin() + static_cast<long>(from), full.v[p].end());
                c.i[p].assign(full.i[p].begin() + static_cast<long>(from), full.i[p].end());
            }
            const measure::FaultAnalysis r = run(c);
            const double t0 = t_on - static_cast<double>(from) / fs;
            if (!r.found && r.starts_in) ++said;
            else if (r.found && r.type == "AG" && std::fabs(r.onset - t0) < 0.001) ++found;
            else if (!wrong) { wrong = true; what = std::to_string(before) + " of a cycle: " + r.type + " at " + std::to_string(r.onset); }
        }
        check(!wrong && said > 0, "the record starts in the fault: told so (" + std::to_string(said) + " times) or the onset found (" +
                                      std::to_string(found) + "), never a fault at the clearing" + (wrong ? " (" + what + ")" : ""));
    }
    {
        // samples missing in the fault (NaN): filled from the cycle before
        Case c = make(ag, true);
        const std::size_t at = static_cast<std::size_t>(std::lround((t_on + 2.0 / f0) * fs));
        for (std::size_t p = 0; p < 3; ++p)
            for (std::size_t k = at; k < at + 20; ++k) c.v[p][k] = c.i[p][k] = std::nan("");
        const measure::FaultAnalysis r = run(c);
        check(r.found && r.type == "AG" && r.cleared && r.filled == 20 && std::isfinite(std::abs(r.z)),
              "20 samples missing in the fault: AG, cleared, a loop");
    }
    {
        // a to ground, and from three cycles in a-b to ground
        const Case first = make(ag, true), then = make(turned(bcg, 2), true);
        Case c = first;
        const std::size_t at = static_cast<std::size_t>(std::lround((t_on + 3.0 / f0) * fs));
        for (std::size_t p = 0; p < 3; ++p)
            for (std::size_t k = at; k < c.v[p].size(); ++k) {
                c.v[p][k] = then.v[p][k];
                c.i[p][k] = then.i[p][k];
            }
        const measure::FaultAnalysis r = run(c);
        check(r.type == "AG" && r.evolves_to == "ABG" && r.evolves_t > t_on + 3.0 / f0 && r.evolves_t < t_on + 4.5 / f0,
              "AG, then ABG: told (" + r.evolves_to + ")");
        check(run(make(ag, true)).evolves_to.empty(), "AG alone: no evolution");
    }
    {
        // a cycle of 16.67 samples (1000 Hz in a 60 Hz system): the phasor
        // fits the cycle as it is (a DFT of 17 samples was 1 % and 6 degrees off)
        fs = 1000.0;
        const measure::FaultAnalysis r = run(make(ag, true));
        check(r.type == "AG" && std::fabs(std::abs(r.before.v[1]) - 66.4) < 0.01 &&
                  std::fabs(std::abs(r.during.v[0]) - 0.4 * 66.4) < 0.01,
              "1000 Hz at 60 Hz: 66.4 kV before, 0.4 of it in the fault (" + std::to_string(std::abs(r.before.v[1])) +
                  ", " + std::to_string(std::abs(r.during.v[0])) + ")");
        const Complex z = 0.4 * 66.4 / (std::polar(300.0, -20.0 * kPi / 180.0) + 3.0 * g);
        check(std::abs(r.z - z) < 0.01 * std::abs(z), "1000 Hz at 60 Hz: the loop within 1 %");
        fs = 4800.0;
    }
    std::printf(fails == 0 ? "all passed\n" : "%d FAILED\n", fails);
    return fails == 0 ? 0 : 1;
}
