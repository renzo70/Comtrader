#ifndef COMTRADER_CALC_CALC_HPP
#define COMTRADER_CALC_CALC_HPP

// A calculation of your own: signals in, signals out, a sample at a time.
//
// Write a struct that derives from comtrader::Calc, register it with
// COMTRADER_CALC, put the file in calcs/ (or in a folder of yours given to
// CMake as COMTRADER_CALCS) and build. The command line then has it,
//
//     comtrader calc --list
//     comtrader NAME REC.CH,... [--at T | --series [--as P]] [--freq F0]
//
// and so does the page of `comtrader view`, once it is built too: a box with
// its name draws its outputs under the voltages and the currents, of a
// record and of a run as it goes. calcs/unbalance.cpp is a whole one.
//
// A calculation gets one sample of each input and gives one of each output.
// What it needs to remember from one sample to the next (a filter's state,
// the last cycle) it keeps in itself: start() is called before the first
// sample, and whenever the signal begins again. It reads no file and starts
// no thread: the page runs it in the browser.

#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "measure/Measure.hpp"

namespace comtrader {

inline constexpr double pi = 3.14159265358979323846;
// "Nothing to say at this sample": a gap in the trace, an empty cell.
inline constexpr double none = std::numeric_limits<double>::quiet_NaN();

struct Output {
    std::string name;   // lower-case letters, digits and _
    std::string unit;   // "V", "A", "%", "deg", "ohm", ... or ""
};

struct Info {
    std::string name;                  // the command's name: lower-case letters, digits and _
    std::string about;                 // a line for `comtrader calc --list`
    std::vector<std::string> inputs;   // a name for each channel it takes, in order
    std::vector<Output> outputs;
};

struct Setup {
    double rate = 0.0;        // samples per second
    double f0 = 0.0;          // the frequency of the place, in Hz; 0 when it is not known
    std::size_t cycle = 0;    // samples to a cycle (rate / f0, rounded); 0 when f0 is not known
};

class Calc {
public:
    virtual ~Calc() = default;
    virtual Info describe() const = 0;
    virtual void start(const Setup&) {}
    // in: one sample of each input (NaN: a sample the record does not have).
    // out: one of each output, each `none` already.
    virtual void step(const double* in, double* out) = 0;
};

// ---- what Comtrader measures, for a calculation to use

// The phasor of the cycle that ends at each sample pushed, as `comtrader
// phasor --series` measures it: peak (divide its magnitude by sqrt(2) for
// the RMS), in a frame that turns at f0, so that the phasors of channels
// pushed sample for sample can be added, divided and compared. NaN until a
// cycle and a quarter has come.
class Phasor {
public:
    void start(const Setup& s) { p_.start(s.rate, s.f0); }
    std::complex<double> push(double x) { return p_.push(x); }

private:
    measure::SlidingPhasor p_;
};

// The RMS of the cycle that ends at each sample pushed; NaN until a whole
// cycle has come.
class Rms {
public:
    void start(const Setup& s) {
        x_.assign(s.cycle, 0.0);
        at_ = seen_ = 0;
    }
    double push(double x) {
        if (x_.empty()) return none;
        x_[at_] = x;
        at_ = (at_ + 1) % x_.size();
        if (seen_ < x_.size()) ++seen_;
        if (seen_ < x_.size()) return none;
        double sum = 0.0;
        for (double v : x_) sum += v * v;
        return std::sqrt(sum / static_cast<double>(x_.size()));
    }

private:
    std::vector<double> x_;
    std::size_t at_ = 0, seen_ = 0;
};

// ---- the calculations this program was built with

struct Entry {
    Info info;
    std::unique_ptr<Calc> (*make)();
};
inline std::vector<Entry>& registry() {
    static std::vector<Entry> all;
    return all;
}
struct Registered {
    explicit Registered(std::unique_ptr<Calc> (*make)()) {
        // (in the order of their names, whatever the order the files are linked in)
        Entry e{make()->describe(), make};
        auto at = registry().begin();
        while (at != registry().end() && at->info.name < e.info.name) ++at;
        registry().insert(at, std::move(e));
    }
};
inline const Entry* find(const std::string& name) {
    for (const Entry& e : registry())
        if (e.info.name == name) return &e;
    return nullptr;
}

}  // namespace comtrader

#define COMTRADER_CALC(Type)                                            \
    static const ::comtrader::Registered comtrader_calc_##Type(         \
        []() -> std::unique_ptr<::comtrader::Calc> { return std::make_unique<Type>(); });

#endif  // COMTRADER_CALC_CALC_HPP
