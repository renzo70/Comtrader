// measure::Envelope against going over every sample.
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "measure/Envelope.hpp"

namespace {

int failed = 0;

void check(bool ok, const std::string& what) {
    if (!ok) ++failed;
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
}

bool brute(const std::vector<double>& x, std::size_t i0, std::size_t i1, double& lo, double& hi) {
    lo = std::numeric_limits<double>::infinity();
    hi = -lo;
    for (std::size_t i = i0; i < i1 && i < x.size(); ++i) {
        if (x[i] < lo) lo = x[i];
        if (x[i] > hi) hi = x[i];
    }
    return lo <= hi;
}

}  // namespace

int main() {
    std::mt19937 gen(7);
    std::uniform_real_distribution<double> value(-1000.0, 1000.0);
    for (const std::size_t n : {0u, 1u, 15u, 16u, 17u, 255u, 256u, 257u, 4096u, 100003u}) {
        std::vector<double> x(n);
        for (double& v : x) v = value(gen);
        if (n > 40) x[33] = std::numeric_limits<double>::quiet_NaN();   // a sample that is no number
        const measure::Envelope env(x);

        // stretches: every one of a short signal, drawn ones of a long one
        int bad = 0, tried = 0;
        auto stretch = [&](std::size_t i0, std::size_t i1) {
            double lo = 0, hi = 0, blo = 0, bhi = 0;
            const bool got = env.range(i0, i1, lo, hi), bgot = brute(x, i0, i1, blo, bhi);
            ++tried;
            if (got != bgot || (got && (lo != blo || hi != bhi))) ++bad;
        };
        if (n <= 300) {
            for (std::size_t i0 = 0; i0 <= n; ++i0)
                for (std::size_t i1 = i0; i1 <= n + 2; ++i1) stretch(i0, i1);
        } else {
            std::uniform_int_distribution<std::size_t> at(0, n);
            for (int k = 0; k < 20000; ++k) {
                const std::size_t p = at(gen), q = at(gen);
                stretch(std::min(p, q), std::max(p, q));
            }
        }
        check(bad == 0, "range, " + std::to_string(n) + " samples: " + std::to_string(tried) + " stretches");

        // columns: over the whole, a part, past both ends, finer than the samples
        bad = 0;
        tried = 0;
        const double dn = static_cast<double>(n);
        const double cases[][3] = {{0.0, dn, 100}, {0.0, dn, 7}, {-50.5, dn + 50.5, 333}, {dn * 0.3 + 0.3, dn * 0.6 + 0.7, 40},
                                   {2.0, 12.0, 50}, {-10.0, -1.0, 5}, {dn + 1.0, dn + 9.0, 5}, {0.0, dn, 1}};
        for (const auto& c : cases) {
            const std::size_t cols = static_cast<std::size_t>(c[2]);
            std::vector<float> out(2 * cols, 0.0f);
            env.columns(c[0], c[1], cols, out.data());
            const double w = (c[1] - c[0]) / static_cast<double>(cols);
            auto first = [&](double pos) -> std::size_t {
                if (!(pos > 0.0)) return 0;
                const double f = std::ceil(pos);
                return f >= dn ? n : static_cast<std::size_t>(f);
            };
            for (std::size_t k = 0; k < cols; ++k) {
                const std::size_t i0 = first(c[0] + static_cast<double>(k) * w), i1 = first(c[0] + static_cast<double>(k + 1) * w);
                double lo = 0, hi = 0;
                ++tried;
                // a column's own samples, and the one before them
                double own_lo = 0, own_hi = 0;
                if (i1 <= i0 || !brute(x, i0, i1, own_lo, own_hi)) {
                    if (!std::isnan(out[2 * k]) || !std::isnan(out[2 * k + 1])) ++bad;
                    continue;
                }
                brute(x, i0 > 0 ? i0 - 1 : 0, i1, lo, hi);
                if (out[2 * k] != static_cast<float>(lo) || out[2 * k + 1] != static_cast<float>(hi)) ++bad;
            }
        }
        check(bad == 0, "columns, " + std::to_string(n) + " samples: " + std::to_string(tried) + " columns");
    }
    std::printf("%s\n", failed == 0 ? "all passed" : "FAILED");
    return failed == 0 ? 0 : 1;
}
