#ifndef COMTRADER_MEASURE_FAULT_HPP
#define COMTRADER_MEASURE_FAULT_HPP

#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <string>
#include <vector>

// A fault, read from the three voltages and the three currents of one place:
// when it starts and when it is cleared, which phases it takes, the phasors
// before it, in it and after it, the largest currents and the impedance of
// its loop. What `comtrader analyze` prints; a program calls analyzeFault
// with the columns of a Record.
namespace measure {

using Complex = std::complex<double>;

// The phasors of one instant: RMS, of the cycle that ends at `t`, all on the
// frame of the record's first sample, so that those of two instants compare.
struct FaultPhasors {
    bool has = false;
    double t = 0.0;             // seconds from the first sample: where the cycle ends
    bool partial = false;       // the cycle does not fit in its stretch (a fault shorter than a cycle)
    bool averaged = false;      // the mean of the cycles that end at t and a quarter, a half and three
                                // quarters of a cycle before it: a decaying dc, which turns the
                                // phasor of one cycle around its value, cancels
    std::array<Complex, 3> v{}, i{};        // a, b, c
    std::array<Complex, 3> vseq{}, iseq{};  // zero, positive, negative, of phase a
    Complex ref{1.0, 0.0};      // the direction the angles are told from: that of V1 (of I1 without voltages)
    bool has_par = false;
    Complex par;                // the residual current of the parallel line (FaultOptions::parallel)
    // How much of each channel's cycle is not a sine (measure::sineResidual;
    // of the four averaged, the most): over 0.1, its phasor is approximate.
    // NaN where not told: a channel under 5 % of the largest of its kind in
    // the three instants (a current after the clearing) is noise, no sine.
    std::array<double, 3> vres{NAN, NAN, NAN}, ires{NAN, NAN, NAN};
};

// One phase's current through the fault.
struct FaultPole {
    bool flows = false;         // it flows after the onset
    double peak = 0.0;          // its largest |i| from the onset on
    double peak_t = 0.0;
    double rms_max = 0.0;       // its largest RMS of a cycle
    bool interrupted = false;   // the pole opens: no current after it (a load that goes on is not this)
    double end = 0.0;           // at this zero
    bool returns = false;       // and flows again (a reclose)
    double back = 0.0;
};

struct FaultAnalysis {
    bool found = false;
    std::string error;          // found = false: why
    bool starts_in = false;     // found = false: the record starts in the fault (no cycle before it)
    bool has_v = false, has_i = false;
    std::size_t cycle = 0;      // samples in a cycle
    std::size_t filled = 0;     // the most samples a channel was missing (NaN), filled from the cycle next to them
    bool acb = false;           // the phases turn a-c-b

    // every time: seconds from the first sample
    double onset = 0.0;
    int onset_phase = -1;       // 0, 1, 2: the phase that shows it first
    std::string onset_from;     // "currents" | "voltages"
    std::string onset_by;       // "delta" | "level" (measure::onset)

    std::string type;           // "AG", "BC", "BCG", "ABC"; "" when it cannot be told
    std::array<bool, 3> phases{};
    bool ground = false;
    std::string type_from;      // "currents" | "voltages"
    std::string evolves_to;     // a fault that takes more phases later ("ABG" after "AG"); "" if not
    double evolves_t = 0.0;     // the end of the first cycle that shows it
    // what the type is told from: |x2/dx1|, |x0/dx1| and the angle of x2/dx1
    // (x2, x0: the negative and the zero sequence of phase a in the fault; dx1:
    // the change of the positive from before)
    double neg_over_pos = 0.0, zero_over_pos = 0.0, angle_deg = 0.0;
    // the same angle in the other set (the voltages' when told from the
    // currents), when it has one: the two are weighed together
    bool has_other_angle = false;
    double other_angle_deg = 0.0;

    bool cleared = false;
    double clearing = 0.0;
    std::string clearing_by;    // "zero": the last pole's current zero; "level": the current falls to another level
    std::array<FaultPole, 3> poles{};
    double residual_peak = 0.0, residual_rms_max = 0.0;   // of ia + ib + ic
    bool has_dip = false;
    std::array<double, 3> v_rms_min{};   // each voltage's least RMS of a cycle inside the fault

    // each channel's offset: its mean over the whole cycle before the fault (an
    // input's own, not the circuit's). Taken off before anything is measured.
    std::array<double, 3> v_offset{}, i_offset{};

    FaultPhasors before, during, after;

    bool has_z = false;
    std::string loop;           // "ag", "bc", ...; "1" for a three-phase fault (V1/I1)
    Complex z;                  // the loop's V/I at `during`, in the units given (ohms from volts and amperes)
    bool with_k0 = false;
    bool with_k0m = false;      // and the parallel line's residual in the loop's current
    // the loop's V/I along the fault, every quarter of a cycle from the first
    // whole cycle in it to the first current that ends: its way on the R-X plane
    std::vector<double> z_t;
    std::vector<Complex> z_path;
};

struct FaultOptions {
    bool has_k0 = false;
    Complex k0;                 // (Z0 - Z1) / (3 Z1): a ground loop's current is Iphase + k0 (Ia + Ib + Ic)
    // A line on the same towers (a double circuit): its zero sequence couples
    // into this one, and the voltage along a faulted phase to ground is
    //   m Z1 (Iphase + k0 (Ia + Ib + Ic) + k0m Ipar),   k0m = Z0m / (3 Z1),
    // Ipar the residual current of the other line (its three phases added),
    // measured at the same end and in the same sense as this line's (into the
    // line), on the same time base and in the currents' unit.
    const std::vector<double>* parallel = nullptr;
    bool has_k0m = false;
    Complex k0m;
};

// The three voltages and the three currents on one time base; either set may
// be empty (a record of currents only). The fault is the first one of the
// record. Its type is told from the sequence components of phase a, as a
// relay's phase selection does: x2 and x0 the negative and the zero in the
// fault, dx1 the change of the positive. Neither x2 nor x0: the three phases.
// x0 beside x2 (in the currents, or in the voltages where the place feeds no
// I0): the ground takes part, x0 against x2 says which phase stands apart and
// x2 against dx1 whether it is the faulted one (AG: all three in phase) or the
// other two are (BCG: x2 against dx1). No x0: two phases, x2/dx1 nearest 60,
// 180 or 300 degrees for a-b, b-c, c-a. From the currents; from the voltages
// when the currents do not show the fault (the place feeds none to it).
FaultAnalysis analyzeFault(const std::vector<double>& va, const std::vector<double>& vb,
                           const std::vector<double>& vc, const std::vector<double>& ia,
                           const std::vector<double>& ib, const std::vector<double>& ic,
                           double sample_rate, double f0, const FaultOptions& options = {});

}  // namespace measure

#endif  // COMTRADER_MEASURE_FAULT_HPP
