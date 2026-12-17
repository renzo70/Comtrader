#ifndef COMTRADER_MEASURE_ENVELOPE_HPP
#define COMTRADER_MEASURE_ENVELOPE_HPP

#include <cstddef>
#include <vector>

namespace measure {

// The least and the greatest of a signal over equal stretches of it: what a
// screen shows of a million samples in a thousand columns. Built once over
// the samples (the minima and maxima of blocks of 16, of 256, ... of them),
// then asked for any stretch at the cost of the columns, not of the samples.
// The answers are exact: the same as going over every sample.
class Envelope {
public:
    Envelope() = default;
    // The samples are not copied: they must stay where they are, unchanged,
    // while the envelope is used.
    Envelope(const double* x, std::size_t n);
    explicit Envelope(const std::vector<double>& x) : Envelope(x.data(), x.size()) {}

    std::size_t size() const { return n_; }

    // The least and the greatest of the samples i0 <= i < i1. False when
    // there is none (NaN samples are passed over).
    bool range(std::size_t i0, std::size_t i1, double& lo, double& hi) const;

    // n columns over the stretch from a to b, in samples (real numbers: a
    // screen's edge falls between two samples; they may lie outside the
    // signal). Column k takes the samples i with a + k w <= i < a + (k+1) w,
    // w = (b - a) / n, and the last sample before them, so that two columns
    // side by side always meet. out[2k] and out[2k+1] are its least and its
    // greatest; NaN both for a column with no sample of its own.
    void columns(double a, double b, std::size_t n, float* out) const;

private:
    static constexpr std::size_t kStep = 16;
    struct Level {
        std::size_t block = 0;          // samples in one block of this level
        std::vector<double> lo, hi;     // of each whole block
    };
    const double* x_ = nullptr;
    std::size_t n_ = 0;
    std::vector<Level> levels_;         // blocks of 16, 256, ...
};

}  // namespace measure

#endif  // COMTRADER_MEASURE_ENVELOPE_HPP
