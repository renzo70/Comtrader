#include "measure/Envelope.hpp"

#include <cmath>
#include <limits>

namespace measure {

namespace {

const double kInf = std::numeric_limits<double>::infinity();

}  // namespace

Envelope::Envelope(const double* x, std::size_t n) : x_(x), n_(n) {
    // level 0 from the samples, each next one from the one before it; only
    // whole blocks are kept, the samples past the last one are read as they are
    const double* lo = x;
    const double* hi = x;
    std::size_t count = n, block = 1;
    while (count >= kStep) {
        Level level;
        level.block = block * kStep;
        const std::size_t blocks = count / kStep;
        level.lo.resize(blocks);
        level.hi.resize(blocks);
        for (std::size_t b = 0; b < blocks; ++b) {
            double l = kInf, h = -kInf;
            for (std::size_t k = b * kStep; k < (b + 1) * kStep; ++k) {
                if (lo[k] < l) l = lo[k];
                if (hi[k] > h) h = hi[k];
            }
            level.lo[b] = l;
            level.hi[b] = h;
        }
        levels_.push_back(std::move(level));
        lo = levels_.back().lo.data();
        hi = levels_.back().hi.data();
        count = blocks;
        block *= kStep;
    }
}

bool Envelope::range(std::size_t i0, std::size_t i1, double& lo, double& hi) const {
    if (i1 > n_) i1 = n_;
    double l = kInf, h = -kInf;
    std::size_t i = i0;
    while (i < i1) {
        // the largest block that starts at i and ends within the stretch
        std::size_t used = 0;
        for (std::size_t k = levels_.size(); k-- > 0;) {
            const Level& level = levels_[k];
            if (i % level.block != 0 || i + level.block > i1) continue;
            const std::size_t b = i / level.block;
            if (b >= level.lo.size()) continue;
            if (level.lo[b] < l) l = level.lo[b];
            if (level.hi[b] > h) h = level.hi[b];
            used = level.block;
            break;
        }
        if (used == 0) {
            const double v = x_[i];
            if (v < l) l = v;
            if (v > h) h = v;
            used = 1;
        }
        i += used;
    }
    if (!(l <= h)) return false;
    lo = l;
    hi = h;
    return true;
}

void Envelope::columns(double a, double b, std::size_t n, float* out) const {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const double w = n > 0 ? (b - a) / static_cast<double>(n) : 0.0;
    // the first sample at or after a real position, within the signal
    auto first = [&](double pos) -> std::size_t {
        if (!(pos > 0.0)) return 0;
        const double c = std::ceil(pos);
        return c >= static_cast<double>(n_) ? n_ : static_cast<std::size_t>(c);
    };
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t i0 = first(a + static_cast<double>(k) * w);
        const std::size_t i1 = first(a + static_cast<double>(k + 1) * w);
        double lo = 0.0, hi = 0.0;
        if (!(w > 0.0) || i1 <= i0 || !range(i0, i1, lo, hi)) {
            out[2 * k] = nan;
            out[2 * k + 1] = nan;
            continue;
        }
        if (i0 > 0) {   // the sample before, so that the columns meet
            const double v = x_[i0 - 1];
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        out[2 * k] = static_cast<float>(lo);
        out[2 * k + 1] = static_cast<float>(hi);
    }
}

}  // namespace measure
