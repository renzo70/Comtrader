// The unbalance of a three-phase set: its negative sequence over its
// positive, in percent (what a voltage unbalance factor is).
//
// A calculation of this folder is in `comtrader` and in the page once they
// are built: see Comtrader/calc/Calc.hpp. This one is also the example to
// begin another from.
#include "calc/Calc.hpp"

namespace {

struct Unbalance : comtrader::Calc {
    comtrader::Phasor a, b, c;

    comtrader::Info describe() const override {
        return {"unbalance", "Negative over positive sequence of a three-phase set",
                {"a", "b", "c"}, {{"ratio", "%"}}};
    }
    void start(const comtrader::Setup& s) override {
        a.start(s);
        b.start(s);
        c.start(s);
    }
    void step(const double* in, double* out) override {
        const std::complex<double> A = a.push(in[0]), B = b.push(in[1]), C = c.push(in[2]);
        const std::complex<double> turn = std::polar(1.0, 2.0 * comtrader::pi / 3.0);
        const double positive = std::abs(A + turn * B + turn * turn * C);
        const double negative = std::abs(A + turn * turn * B + turn * C);
        if (positive > 0.0) out[0] = 100.0 * negative / positive;
    }
};

}  // namespace

COMTRADER_CALC(Unbalance)
