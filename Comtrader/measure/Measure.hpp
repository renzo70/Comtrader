#ifndef COMTRADER_MEASURE_MEASURE_HPP
#define COMTRADER_MEASURE_MEASURE_HPP

#include <cstddef>
#include <string>
#include <vector>

#include "core/Json.hpp"

namespace measure {

using ctjson::Json;

// Scalar metrics over samples [i0, i1). Recognized metric names:
// min, max, mean, rms, abs_max, p2p, argmax_t, argmin_t. Empty `metrics`
// yields a sensible default set. argmax_t/argmin_t are in project time.
Json stats(const std::vector<double>& values, double sample_rate, double start,
           const std::vector<std::string>& metrics, std::size_t i0, std::size_t i1);

// Fundamental phasor (DFT at f0) over samples [i0, i1). Magnitude is RMS.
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
enum class PhasorFilter { Cosine, Fourier };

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

}  // namespace measure

#endif  // COMTRADER_MEASURE_MEASURE_HPP
