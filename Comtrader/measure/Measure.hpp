#ifndef COMTRADER_MEASURE_MEASURE_HPP
#define COMTRADER_MEASURE_MEASURE_HPP

#include <complex>
#include <limits>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "core/Json.hpp"

namespace measure {

using ctjson::Json;

// Scalar metrics over samples [i0, i1). Recognized metric names:
// min, max, mean, rms, abs_max, p2p, argmax_t, argmin_t. Empty `metrics`
// yields a sensible default set. argmax_t/argmin_t are in project time.
Json stats(const std::vector<double>& values, double sample_rate, double start,
           const std::vector<std::string>& metrics, std::size_t i0, std::size_t i1);

// The RMS of the cycle that ends at each sample: out[i], for from <= i < to,
// is that of x[i - N + 1 .. i] (N samples to a cycle, n in x); NaN before the
// first whole cycle. The sum of squares is kept running and made afresh once
// a cycle, so it does not drift; a signal done in parts (a run as it comes)
// gives what the whole gives, to rounding.
void cycleRms(const double* x, std::size_t n, std::size_t N, std::size_t from, std::size_t to, double* out);

// The sinusoid at f0 that fits the samples [i0, i1) best (least squares):
// its phasor, peak, the angle as of sample `ref`. A pure sinusoid at f0 gives
// itself whether or not the stretch holds a whole number of cycles (a record
// at 960 Hz of a 50 Hz system: 19.2 samples a cycle); over whole cycles it
// is the DFT.
std::complex<double> fitPhasor(const std::vector<double>& x, double sample_rate, double f0,
                               std::size_t i0, std::size_t i1, double ref);

// How much of samples [i0, i1) is not a sine at f0: the RMS of what a least
// squares fit of a level, a ramp and the sine leaves, over the sine's RMS. A
// level and a slow change (a decaying dc) are not counted against it: a
// phasor's filter meets them. A clean cycle leaves 0.001 to 0.005; one that
// holds a change (a fault's start, a pole opening), harmonics, noise or a
// saturated CT, more (0.1: a tenth of the sine). NaN with fewer than five
// samples, a missing one (NaN), or no sine at all.
double sineResidual(const std::vector<double>& x, double sample_rate, double f0, std::size_t i0, std::size_t i1);

// Fundamental phasor (fitPhasor) over samples [i0, i1), its angle as of i0.
// Magnitude is RMS.
struct PhasorResult {
    double rms = 0.0;
    double angle_deg = 0.0;
    double frequency = 0.0;
};
PhasorResult phasor(const std::vector<double>& values, double sample_rate, double f0,
                    std::size_t i0, std::size_t i1);

// Phasor at harmonic h of f0, over the last `cycles` whole cycles of the
// FUNDAMENTAL before i1 (0: as many as fit after i0), which then cancels. A
// cycle need not be a whole number of samples: the first interval is a part
// of one. Throws when not even one cycle fits.
PhasorResult harmonic(const std::vector<double>& values, double sample_rate, double f0, int h,
                      std::size_t i0, std::size_t i1, int cycles);

// Sliding-phasor estimator family. Cosine = SEL-style cosine filter (rejects the
// decaying DC of fault currents); Fourier = full DFT (cos+sin), better for steady
// state. Steady-state output is identical; they differ in transient response.
// None: the samples are already a relay's filtered output (an event report):
// the phasor is the sample plus j times the sample a quarter cycle earlier,
// as the relay forms it, with no filter of ours.
enum class PhasorFilter { Cosine, Fourier, None };

// "cosine" | "fourier" | "none"; throws on anything else
PhasorFilter phasorFilterFrom(const std::string& name);

// Samples a phasor needs before its own: the first one stands there.
std::size_t phasorHistory(double sample_rate, double f0, PhasorFilter filter);

// A slow time-series of phasors produced by sliding a 1-cycle window across
// [i0, i1) with `stride` samples between outputs. The phasor is demodulated to
// the f0 rotating frame, so a pure-f0 signal yields a stationary angle (this is
// what lets frequency fall out of the angle derivative). re/im are peak-referenced
// so that phases combine linearly into symmetrical components.
struct PhasorSeries {
    std::vector<double> t;        // project time of each window output
    std::vector<double> re;       // demodulated phasor real (peak)
    std::vector<double> im;       // demodulated phasor imag (peak)
    std::size_t n_cycle = 0;      // nominal samples per cycle (N = round(fs/f0))
    std::size_t stride = 0;       // samples between outputs
};

PhasorSeries phasorSeries(const std::vector<double>& values, double sample_rate, double f0,
                          double start, std::size_t i0, std::size_t i1,
                          PhasorFilter filter, std::size_t stride);

// The same estimator with its cosine filter, a sample at a time: push()
// gives the phasor of the cycle that ends at the sample given, as
// phasorSeries gives it at that sample of a record that begins at time 0
// (peak, in the f0 frame). Both parts are NaN until it has the samples it
// needs (phasorHistory), and while one of them is missing.
class SlidingPhasor {
public:
    SlidingPhasor() = default;
    SlidingPhasor(double sample_rate, double f0) { start(sample_rate, f0); }
    void start(double sample_rate, double f0);
    std::complex<double> push(double x);

private:
    static constexpr double kNaN_ = std::numeric_limits<double>::quiet_NaN();
    double rate_ = 0.0, f0_ = 0.0, gain_ = 0.0;
    std::size_t nq_ = 0, history_ = 0, count_ = 0, since_ = 0, at_ = 0, outputs_ = 0;
    std::vector<double> c_, s_, x_, yc_;
    std::complex<double> hc_, late_, turn_, leave_, v_;
};

// The fault inception in one channel: the first sample where x(n) - x(n - one
// cycle) leaves its pre-fault noise for good ("delta"); or, when the record
// keeps no clean cycle before the fault, where the signal itself rises from a
// quiet start, as a residual current does ("level"). `error` says why there
// is none (found = false).
struct Onset {
    bool found = false;
    std::size_t index = 0;
    std::string how;      // "delta" | "level"
    std::string error;
};
Onset onset(const std::vector<double>& x, double sample_rate, double f0);

// The same, as a fault's: kept only if the change confirms it -- within a cycle
// of the onset, |x(n) - x(n - one cycle)| reaches a fifth of its largest in the
// record. A slow drift or a glitch, which stays small, is not one.
Onset faultOnset(const std::vector<double>& x, double sample_rate, double f0);

// 50 or 60: the frequency of the system a signal belongs to, as its first
// clean cycles show it. Three cycles at a time, a sinusoid (and a level) is
// fitted at each frequency from 40 to 70 Hz; what it leaves out must be under
// 3 % of the signal's energy, its frequency within 5 % of 50 or of 60, and the
// next stretch must say the same. 0: not clear (a direct quantity, a signal
// too short or too distorted, one that never flows); never a guess.
double systemFrequency(const std::vector<double>& values, double sample_rate);

// Where a signal flows and where it does not: the stretches where |x| goes
// over `level` (a current through a breaker, a fault current), joined while
// the gaps are shorter than a cycle (a sinusoid dips under the level twice a
// cycle). Each stretch starts and ends at the zero crossing next to it (the
// instant a pole closes or clears), or where |x| passes half the level if
// that comes first (a current already flowing that jumps: an arc's
// flashover). Seconds from the first sample; a stretch that is there when the
// record starts begins at 0, one still there when it ends, at the last sample.
std::vector<std::pair<double, double>> flows(const std::vector<double>& x, double sample_rate,
                                             double f0, double level);

}  // namespace measure

#endif  // COMTRADER_MEASURE_MEASURE_HPP
