#include "draw/Canvas.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <stdexcept>

#include "draw/Deflate.hpp"

namespace draw {

namespace {

struct Pt { double x, y; };
struct Seg { enum T { M, L, C, Z } t; Pt p[3]; };
struct Rect { double x0 = 0, y0 = 0, x1 = 0, y1 = 0; bool on = false; };
struct RGBA { double r = 0, g = 0, b = 0, a = 1; };

struct State {
    double m[6] = {1, 0, 0, 1, 0, 0};            // xx yx xy yy x0 y0 (Cairo's order)
    RGBA c;
    double lw = 2.0;
    Join join = Join::Miter;
    Cap cap = Cap::Butt;
    std::vector<double> dash;
    double dashOff = 0;
    Rect clip;
    FontId font = FontId::Sans;
    double size = 10.0;
};

struct Op {
    enum K { Fill, Stroke, Text } k = Fill;
    RGBA c;
    Rect clip;
    std::vector<Seg> path;
    double width = 1;
    std::vector<double> dash;
    double dashOff = 0;
    Join join = Join::Miter;
    Cap cap = Cap::Butt;
    // text: local (u right, v down, user units) -> device by tm; glyphs at pen
    FontId font = FontId::Sans;
    double size = 10;
    double tm[6] = {1, 0, 0, 1, 0, 0};
    std::string text;
    std::vector<std::uint32_t> cps;
    std::vector<int> gids;
    std::vector<double> pen;
    // fill_bars, in device space when the transform keeps rows and
    // columns (path holds the same bars as rectangles, but for a PNG)
    double barX0 = 0, barStep = 0;
    std::vector<double> barTop, barBot;
};

std::string num(double v) {
    if (std::abs(v) < 5e-4) return "0";
    char b[40];
    std::snprintf(b, sizeof b, "%.3f", v);
    std::string s(b);
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s;
}

// a path's: to 0.01 of a point (3.5 um)
std::string num2(double v) {
    if (std::abs(v) < 5e-3) return "0";
    char b[40];
    std::snprintf(b, sizeof b, "%.2f", v);
    std::string s(b);
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s;
}

// A trace with the points the output cannot show left out. A record has a
// thousand samples where the page has one dot, and a straight stretch needs
// only its ends. First, of the samples in each column of width `col`, the
// first, the least, the greatest and the last (where x does not go back: a
// time axis); then of those, the ones that stay closer than `tol` to the
// line between the ones kept. Every point kept is one that was given.
void thin(std::vector<Pt>& p, double col, double tol) {
    if (p.size() < 16) return;
    std::vector<Pt> a;
    for (std::size_t i = 0; i < p.size();) {
        const double c = std::floor(p[i].x / col);
        std::size_t lo = i, hi = i, e = i + 1;
        for (; e < p.size() && p[e].x >= p[e - 1].x && std::floor(p[e].x / col) == c; ++e) {
            if (p[e].y < p[lo].y) lo = e;
            if (p[e].y > p[hi].y) hi = e;
        }
        std::size_t k[4] = {i, std::min(lo, hi), std::max(lo, hi), e - 1};
        for (int j = 0; j < 4; ++j)
            if (j == 0 || k[j] != k[j - 1]) a.push_back(p[k[j]]);
        i = e;
    }
    // from the last kept, the directions that pass within tol of every point
    // since: one out of them, or one that turns back, and the point before
    // it is kept
    std::vector<Pt> q{a[0]};
    Pt from = a[0];
    double ux = 0, uy = 0, lo = 0, hi = 0, far = 0;
    bool open = false;                          // no direction asked for yet
    for (std::size_t i = 1; i < a.size(); ++i) {
        for (int again = 0; again < 2; ++again) {
            const double dx = a[i].x - from.x, dy = a[i].y - from.y, d = std::hypot(dx, dy);
            if (!open) {
                if (d <= tol) break;
                ux = dx / d; uy = dy / d;
                hi = std::asin(std::min(1.0, tol / d));
                lo = -hi;
                far = d;
                open = true;
                break;
            }
            if (d >= far) {
                const double t = std::atan2(ux * dy - uy * dx, ux * dx + uy * dy), w = std::asin(std::min(1.0, tol / d));
                if (t >= lo && t <= hi) {
                    lo = std::max(lo, t - w);
                    hi = std::min(hi, t + w);
                    far = d;
                    break;
                }
            }
            from = a[i - 1];
            q.push_back(from);
            open = false;
        }
    }
    if (q.size() < 2 || q.back().x != a.back().x || q.back().y != a.back().y) q.push_back(a.back());
    p.swap(q);
}

void thin(std::vector<Seg>& path, double col, double tol) {
    if (path.size() < 16) return;
    std::vector<Seg> out;
    std::vector<Pt> run;
    auto flush = [&] {
        thin(run, col, tol);
        for (std::size_t i = 1; i < run.size(); ++i) out.push_back({Seg::L, {run[i], {}, {}}});
        run.clear();
    };
    for (const Seg& s : path) {
        if (s.t == Seg::L && !run.empty()) { run.push_back(s.p[0]); continue; }
        flush();
        out.push_back(s);
        if (s.t == Seg::M) run.push_back(s.p[0]);
    }
    flush();
    path.swap(out);
}

std::string hex2(double c) {
    char b[8];
    std::snprintf(b, sizeof b, "%02x", static_cast<int>(std::lround(std::clamp(c, 0.0, 1.0) * 255)));
    return b;
}

std::string base64(const std::string& s) {
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    std::size_t i = 0;
    for (; i + 2 < s.size(); i += 3) {
        const unsigned v = (static_cast<unsigned char>(s[i]) << 16) | (static_cast<unsigned char>(s[i + 1]) << 8) | static_cast<unsigned char>(s[i + 2]);
        o += T[v >> 18]; o += T[(v >> 12) & 63]; o += T[(v >> 6) & 63]; o += T[v & 63];
    }
    if (i + 1 == s.size()) {
        const unsigned v = static_cast<unsigned char>(s[i]) << 16;
        o += T[v >> 18]; o += T[(v >> 12) & 63]; o += "==";
    } else if (i + 2 == s.size()) {
        const unsigned v = (static_cast<unsigned char>(s[i]) << 16) | (static_cast<unsigned char>(s[i + 1]) << 8);
        o += T[v >> 18]; o += T[(v >> 12) & 63]; o += T[(v >> 6) & 63]; o += '=';
    }
    return o;
}

std::string xmlEsc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

// ---- the rasterizer: signed area accumulated per pixel, then integrated
// along the row (the coverage of a non-zero fill, anti-aliased) ----------
// polygons one after another, in one run of points (a trace's stroke is
// thousands of small ones: a vector each would cost more than filling them)
struct Polys {
    std::vector<Pt> pts;
    std::vector<std::size_t> ends;
    void clear() { pts.clear(); ends.clear(); }
    void end() { ends.push_back(pts.size()); }
};

class Raster {
public:
    // white, or the pixels given (RGBA, w x h) to draw over
    // (the pixels given are taken, not copied)
    Raster(int w, int h, std::vector<unsigned char>* base = nullptr) : w_(w), h_(h) {
        if (base != nullptr && base->size() == static_cast<std::size_t>(w) * h * 4) img_.swap(*base);
        else img_.assign(static_cast<std::size_t>(w) * h * 4, 255);
    }

    // polygons (closed implicitly), filled non-zero, within the clip
    void fill(const Polys& polys, const RGBA& c, const Rect& clip) {
        if (polys.ends.size() == 1 && rect(polys.pts, c, clip)) return;
        double X0 = 0, Y0 = 0, X1 = w_, Y1 = h_;
        if (clip.on) {
            X0 = std::max(X0, std::round(clip.x0)); Y0 = std::max(Y0, std::round(clip.y0));
            X1 = std::min(X1, std::round(clip.x1)); Y1 = std::min(Y1, std::round(clip.y1));
        }
        double bx0 = 1e300, by0 = 1e300, bx1 = -1e300, by1 = -1e300;
        for (const Pt& q : polys.pts) { bx0 = std::min(bx0, q.x); bx1 = std::max(bx1, q.x); by0 = std::min(by0, q.y); by1 = std::max(by1, q.y); }
        X0 = std::max(X0, std::floor(bx0)); X1 = std::min(X1, std::ceil(bx1));
        Y0 = std::max(Y0, std::floor(by0)); Y1 = std::min(Y1, std::ceil(by1));
        if (X1 <= X0 || Y1 <= Y0) return;
        rx0_ = X0; ry0_ = Y0;
        rw_ = static_cast<int>(X1 - X0);
        rh_ = static_cast<int>(Y1 - Y0);
        // the accumulation, kept between fills (and frames): as large as the
        // largest region yet, all zero between uses
        // (and which blocks of BLOCK cells of each row an edge touched: the
        // rest of the row is gone over a block at a time)
        {
            std::vector<float>& acc = accBuf();
            const std::size_t need = (static_cast<std::size_t>(rw_) + 2) * (static_cast<std::size_t>(rh_) + 1);
            if (acc.size() < need) acc.assign(need, 0.0f);
            acc_ = acc.data();
            nb_ = (rw_ + 2 + BLOCK - 1) / BLOCK;
            std::vector<unsigned char>& mk = markBuf();
            const std::size_t needM = static_cast<std::size_t>(nb_) * (static_cast<std::size_t>(rh_) + 1);
            if (mk.size() < needM) mk.assign(needM, 0);
            mark_ = mk.data();
        }
        std::size_t from = 0;
        for (const std::size_t to : polys.ends) {
            const Pt* p = polys.pts.data() + from;
            const std::size_t n = to - from;
            from = to;
            if (n < 2) continue;
            for (std::size_t i = 0; i + 1 < n; ++i) edge(p[i], p[i + 1], X0, Y0, X1, Y1);
            edge(p[n - 1], p[0], X0, Y0, X1, Y1);
        }
        const std::size_t RW = static_cast<std::size_t>(rw_) + 2;
        const float cr = static_cast<float>(std::clamp(c.r, 0.0, 1.0)) * 255.0f, cg = static_cast<float>(std::clamp(c.g, 0.0, 1.0)) * 255.0f,
                    cb = static_cast<float>(std::clamp(c.b, 0.0, 1.0)) * 255.0f, ca = static_cast<float>(std::clamp(c.a, 0.0, 1.0));
        const unsigned char solid[3] = {static_cast<unsigned char>(cr + 0.5f), static_cast<unsigned char>(cg + 0.5f), static_cast<unsigned char>(cb + 0.5f)};
        auto blend = [&](unsigned char* px, float cov) {
            if (cov >= 1.0f && ca >= 1.0f) { px[0] = solid[0]; px[1] = solid[1]; px[2] = solid[2]; return; }
            const float k = cov * ca;
            px[0] = static_cast<unsigned char>(px[0] + (cr - px[0]) * k + 0.5f);
            px[1] = static_cast<unsigned char>(px[1] + (cg - px[1]) * k + 0.5f);
            px[2] = static_cast<unsigned char>(px[2] + (cb - px[2]) * k + 0.5f);
        };
        for (int y = 0; y < rh_; ++y) {
            float* row = acc_ + static_cast<std::size_t>(y) * RW;
            unsigned char* mk = mark_ + static_cast<std::size_t>(y) * static_cast<std::size_t>(nb_);
            float s = 0;
            unsigned char* line0 = img_.data() + ((static_cast<std::size_t>(y) + static_cast<std::size_t>(Y0)) * w_ + static_cast<std::size_t>(X0)) * 4;
            for (int b = 0; b * BLOCK < rw_; ++b) {
                const int xa = b * BLOCK, xb = std::min(rw_, xa + BLOCK);
                if (!mk[b]) {
                    // no edge here: the coverage stays what it was
                    const float cov = std::min(1.0f, std::abs(s));
                    if (cov >= 1e-4f)
                        for (int x = xa; x < xb; ++x) blend(line0 + static_cast<std::size_t>(x) * 4, cov);
                    continue;
                }
                mk[b] = 0;
                for (int x = xa; x < xb; ++x) {
                    s += row[x];
                    row[x] = 0;
                    const float cov = std::min(1.0f, std::abs(s));
                    if (cov >= 1e-4f) blend(line0 + static_cast<std::size_t>(x) * 4, cov);
                }
            }
            for (int b = (rw_ / BLOCK); b < nb_; ++b) mk[b] = 0;
            row[rw_] = row[rw_ + 1] = 0;
        }
    }

    // upright bars (fill_bars, device space): each pixel covered by the
    // part of it the bar covers across times the part down
    void bars(double x0, double step, const std::vector<double>& top, const std::vector<double>& bot, const RGBA& c, const Rect& clip) {
        double X0 = 0, Y0 = 0, X1 = w_, Y1 = h_;
        if (clip.on) {
            X0 = std::max(X0, std::round(clip.x0)); Y0 = std::max(Y0, std::round(clip.y0));
            X1 = std::min(X1, std::round(clip.x1)); Y1 = std::min(Y1, std::round(clip.y1));
        }
        const float cr = static_cast<float>(std::clamp(c.r, 0.0, 1.0)) * 255.0f, cg = static_cast<float>(std::clamp(c.g, 0.0, 1.0)) * 255.0f,
                    cb = static_cast<float>(std::clamp(c.b, 0.0, 1.0)) * 255.0f, ca = static_cast<float>(std::clamp(c.a, 0.0, 1.0));
        const unsigned char solid[3] = {static_cast<unsigned char>(cr + 0.5f), static_cast<unsigned char>(cg + 0.5f), static_cast<unsigned char>(cb + 0.5f)};
        if (ca >= 1.0f && std::abs(step - 1) < 1e-6 && std::abs(x0 - std::round(x0)) < 1e-6) {
            // a bar to a pixel column, as the viewer's are: sixteen columns
            // at a time, a row at a time, and then each bar's two ends
            constexpr int N = 16;
            const Pixel px = pixel(cr, cg, cb);
            const long n = static_cast<long>(std::min(top.size(), bot.size())), from = std::lround(x0);
            const long ca0 = std::max(static_cast<long>(X0), from), ca1 = std::min(static_cast<long>(X1), from + n);
            auto end = [&](long x, int y, double k) {
                if (y < Y0 || y >= Y1 || k <= 0) return;
                unsigned char* q = img_.data() + (static_cast<std::size_t>(y) * w_ + static_cast<std::size_t>(x)) * 4;
                const float f = static_cast<float>(std::min(1.0, k));
                q[0] = static_cast<unsigned char>(q[0] + (cr - q[0]) * f + 0.5f);
                q[1] = static_cast<unsigned char>(q[1] + (cg - q[1]) * f + 0.5f);
                q[2] = static_cast<unsigned char>(q[2] + (cb - q[2]) * f + 0.5f);
            };
            for (long g = ca0; g < ca1; g += N) {
                const int gn = static_cast<int>(std::min<long>(N, ca1 - g));
                int a[N], b[N], ya = static_cast<int>(Y1), yb = static_cast<int>(Y0);
                for (int c = 0; c < N; ++c) {
                    a[c] = b[c] = 0;
                    if (c >= gn) continue;
                    const double t = std::max(top[static_cast<std::size_t>(g + c - from)], Y0), u = std::min(bot[static_cast<std::size_t>(g + c - from)], Y1);
                    if (!(u > t)) continue;
                    a[c] = static_cast<int>(std::ceil(t));
                    b[c] = static_cast<int>(std::floor(u));
                    if (b[c] < a[c]) { end(g + c, b[c], u - t); a[c] = b[c] = 0; continue; }     // within a pixel
                    end(g + c, a[c] - 1, a[c] - t);
                    end(g + c, b[c], u - b[c]);
                    if (b[c] > a[c]) { ya = std::min(ya, a[c]); yb = std::max(yb, b[c]); }
                }
                for (int y = ya; y < yb; ++y) {
                    Pixel* p = reinterpret_cast<Pixel*>(img_.data()) + static_cast<std::size_t>(y) * w_ + static_cast<std::size_t>(g);
                    if (gn == N) for (int c = 0; c < N; ++c) p[c] = ((y >= a[c]) & (y < b[c])) ? px : p[c];
                    else for (int c = 0; c < gn; ++c) p[c] = ((y >= a[c]) & (y < b[c])) ? px : p[c];
                }
            }
            return;
        }
        // the coverage of G pixel columns at a time, summed over the bars in
        // each, then laid on the pixels a row at a time
        constexpr int G = 16;
        std::vector<float>& acc = accBuf();
        const int H = static_cast<int>(Y1 - Y0);
        if (H <= 0 || X1 <= X0) return;
        if (acc.size() < static_cast<std::size_t>(H + 2) * G) acc.assign(static_cast<std::size_t>(H + 2) * G, 0.0f);
        float* cov = acc.data();
        const std::size_t n = std::min(top.size(), bot.size());
        std::size_t k = 0;
        const int px0 = std::max(static_cast<int>(X0), static_cast<int>(std::floor(x0)));
        const int px1 = std::min(static_cast<int>(X1), static_cast<int>(std::ceil(x0 + step * static_cast<double>(n))));
        for (int g0 = px0; g0 < px1; g0 += G) {
            const int gn = std::min(G, px1 - g0);
            int ya = H, yb = 0;
            for (int c = 0; c < gn; ++c) {
                const int px = g0 + c;
                while (k < n && x0 + step * static_cast<double>(k + 1) <= px) ++k;
                for (std::size_t j = k; j < n && x0 + step * static_cast<double>(j) < px + 1; ++j) {
                    const double bx0 = x0 + step * static_cast<double>(j), bx1 = bx0 + step;
                    const double h = std::min(bx1, px + 1.0) - std::max(bx0, static_cast<double>(px));
                    if (h <= 0 || !(bot[j] >= top[j])) continue;
                    const double t = std::max(top[j], Y0) - Y0, b = std::min(bot[j], Y1) - Y0;
                    if (b <= t) continue;
                    const int ti = static_cast<int>(t), bi = std::min(H - 1, static_cast<int>(std::ceil(b)) - 1);
                    float* cc = cov + static_cast<std::size_t>(c);
                    if (bi == ti) {
                        cc[static_cast<std::size_t>(ti) * G] += static_cast<float>(h * (b - t));
                    } else {
                        // the first row and the last in part, those between whole
                        cc[static_cast<std::size_t>(ti) * G] += static_cast<float>(h * (ti + 1.0 - t));
                        const float hf = static_cast<float>(h);
                        for (int y = ti + 1; y < bi; ++y) cc[static_cast<std::size_t>(y) * G] += hf;
                        cc[static_cast<std::size_t>(bi) * G] += static_cast<float>(h * (b - bi));
                    }
                    ya = std::min(ya, ti);
                    yb = std::max(yb, bi + 1);
                }
            }
            for (int y = ya; y < yb; ++y) {
                float* row = cov + static_cast<std::size_t>(y) * G;
                unsigned char* p = img_.data() + ((static_cast<std::size_t>(y) + static_cast<std::size_t>(Y0)) * w_ + static_cast<std::size_t>(g0)) * 4;
                for (int c = 0; c < gn; ++c, p += 4) {
                    const float a = std::min(1.0f, row[c]);
                    row[c] = 0;
                    if (a < 1e-4f) continue;
                    if (a >= 1.0f && ca >= 1.0f) { p[0] = solid[0]; p[1] = solid[1]; p[2] = solid[2]; continue; }
                    const float kk = a * ca;
                    p[0] = static_cast<unsigned char>(p[0] + (cr - p[0]) * kk + 0.5f);
                    p[1] = static_cast<unsigned char>(p[1] + (cg - p[1]) * kk + 0.5f);
                    p[2] = static_cast<unsigned char>(p[2] + (cb - p[2]) * kk + 0.5f);
                }
            }
        }
    }

    // an upright rectangle wherever its sides fall: each pixel covered by
    // the part of it across times the part down
    void upright(double x0, double y0, double x1, double y1, const RGBA& c, const Rect& clip) {
        double X0 = 0, Y0 = 0, X1 = w_, Y1 = h_;
        if (clip.on) {
            X0 = std::max(X0, std::round(clip.x0)); Y0 = std::max(Y0, std::round(clip.y0));
            X1 = std::min(X1, std::round(clip.x1)); Y1 = std::min(Y1, std::round(clip.y1));
        }
        x0 = std::max(x0, X0); y0 = std::max(y0, Y0); x1 = std::min(x1, X1); y1 = std::min(y1, Y1);
        if (!(x1 > x0) || !(y1 > y0)) return;
        const float cr = static_cast<float>(std::clamp(c.r, 0.0, 1.0)) * 255.0f, cg = static_cast<float>(std::clamp(c.g, 0.0, 1.0)) * 255.0f,
                    cb = static_cast<float>(std::clamp(c.b, 0.0, 1.0)) * 255.0f, ca = static_cast<float>(std::clamp(c.a, 0.0, 1.0));
        const Pixel solid = pixel(cr, cg, cb);
        const int xa = static_cast<int>(x0), xb = static_cast<int>(std::ceil(x1)), ya = static_cast<int>(y0), yb = static_cast<int>(std::ceil(y1));
        auto part = [](int k, double a, double b) { return static_cast<float>(std::min(b, k + 1.0) - std::max(a, static_cast<double>(k))); };
        for (int y = ya; y < yb; ++y) {
            const float down = part(y, y0, y1) * ca;
            unsigned char* q = img_.data() + (static_cast<std::size_t>(y) * w_ + static_cast<std::size_t>(xa)) * 4;
            auto one = [&](unsigned char* at, float k) {
                if (k >= 0.9999f) { *reinterpret_cast<Pixel*>(at) = solid; return; }
                at[0] = static_cast<unsigned char>(at[0] + (cr - at[0]) * k + 0.5f);
                at[1] = static_cast<unsigned char>(at[1] + (cg - at[1]) * k + 0.5f);
                at[2] = static_cast<unsigned char>(at[2] + (cb - at[2]) * k + 0.5f);
            };
            const int n = xb - xa;
            one(q, part(xa, x0, x1) * down);
            if (n > 1) one(q + 4 * static_cast<std::size_t>(n - 1), part(xb - 1, x0, x1) * down);
            if (n < 3) continue;
            if (down >= 0.9999f) std::fill_n(reinterpret_cast<Pixel*>(q) + 1, n - 2, solid);
            else for (int i = 1; i < n - 1; ++i) one(q + 4 * static_cast<std::size_t>(i), down);
        }
    }

    // one upright rectangle: laid on directly
    bool rect(const std::vector<Pt>& p, const RGBA& c, const Rect& clip) {
        if (p.size() != 4 && !(p.size() == 5 && p[4].x == p[0].x && p[4].y == p[0].y)) return false;
        double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
        for (int i = 0; i < 4; ++i) { x0 = std::min(x0, p[i].x); x1 = std::max(x1, p[i].x); y0 = std::min(y0, p[i].y); y1 = std::max(y1, p[i].y); }
        for (int i = 0; i < 4; ++i) {
            const Pt& a = p[i];
            const Pt& b = p[(i + 1) % 4];
            if (a.x != b.x && a.y != b.y) return false;
            if ((a.x != x0 && a.x != x1) || (a.y != y0 && a.y != y1)) return false;
        }
        upright(x0, y0, x1, y1, c, clip);
        return true;
    }

    const std::vector<unsigned char>& bytes() const { return img_; }
    void take(std::vector<unsigned char>& out) { out.swap(img_); }

private:
    // four bytes, R G B A, written as one
    typedef std::uint32_t __attribute__((may_alias)) Pixel;
    static Pixel pixel(float r, float g, float b) {
        const unsigned char v[4] = {static_cast<unsigned char>(r + 0.5f), static_cast<unsigned char>(g + 0.5f), static_cast<unsigned char>(b + 0.5f), 255};
        std::uint32_t p;
        std::memcpy(&p, v, 4);
        return p;
    }
    int w_, h_, rw_ = 0, rh_ = 0;
    double rx0_ = 0, ry0_ = 0;
    std::vector<unsigned char> img_;      // RGBA
    float* acc_ = nullptr;
    static constexpr int BLOCK = 32;
    int nb_ = 0;
    unsigned char* mark_ = nullptr;
    static std::vector<float>& accBuf() { static std::vector<float> a; return a; }
    static std::vector<unsigned char>& markBuf() { static std::vector<unsigned char> m; return m; }
    void touch(int y, int xa, int xb) {
        unsigned char* mk = mark_ + static_cast<std::size_t>(y) * static_cast<std::size_t>(nb_);
        const int a = std::max(0, xa) / BLOCK, b = std::min(rw_ + 1, xb) / BLOCK;
        for (int k = a; k <= b && k < nb_; ++k) mk[k] = 1;
    }

    void edge(Pt a, Pt b, double X0, double Y0, double X1, double Y1) {
        if ((a.y <= Y0 && b.y <= Y0) || (a.y >= Y1 && b.y >= Y1) || a.y == b.y) return;
        // into the rows
        auto cutY = [](Pt p, Pt q, double y) { const double t = (y - p.y) / (q.y - p.y); return Pt{p.x + t * (q.x - p.x), y}; };
        if (a.y < Y0) a = cutY(a, b, Y0); else if (b.y < Y0) b = cutY(a, b, Y0);
        if (a.y > Y1) a = cutY(a, b, Y1); else if (b.y > Y1) b = cutY(a, b, Y1);
        // left of the region: a vertical edge on its border (it still counts
        // for what is right of it); right of it: nothing to count
        Pt pts[4] = {a, b, {}, {}};
        int n = 2;
        auto cutX = [](Pt p, Pt q, double x) { const double t = (x - p.x) / (q.x - p.x); return Pt{x, p.y + t * (q.y - p.y)}; };
        for (double X : {X0, X1}) {
            for (int i = 0; i + 1 < n; ++i)
                if ((pts[i].x - X) * (pts[i + 1].x - X) < 0) {
                    const Pt m = cutX(pts[i], pts[i + 1], X);
                    for (int k = n; k > i + 1; --k) pts[k] = pts[k - 1];
                    pts[i + 1] = m;
                    ++n;
                    break;
                }
        }
        for (int i = 0; i + 1 < n; ++i) {
            Pt p = pts[i], q = pts[i + 1];
            p.x = std::clamp(p.x, X0, X1) - X0; q.x = std::clamp(q.x, X0, X1) - X0;
            p.y -= Y0; q.y -= Y0;
            line(p, q);
        }
    }

    void line(Pt p0, Pt p1) {
        if (std::abs(p0.y - p1.y) <= 1e-9) return;
        float dir = 1.0f;
        if (p0.y > p1.y) { std::swap(p0, p1); dir = -1.0f; }
        const std::size_t RW = static_cast<std::size_t>(rw_) + 2;
        const double dxdy = (p1.x - p0.x) / (p1.y - p0.y);
        double x = p0.x;
        const int ys = std::max(0, static_cast<int>(p0.y));
        if (p0.y < 0) x -= p0.y * dxdy;
        // (the step along the edge rounds: never a hair out of the region)
        const double wide = rw_;
        x = std::clamp(x, 0.0, wide);
        const int ye = std::min(rh_, static_cast<int>(std::ceil(p1.y)));
        for (int y = ys; y < ye; ++y) {
            float* row = acc_ + static_cast<std::size_t>(y) * RW;
            const double dy = std::min(static_cast<double>(y + 1), p1.y) - std::max(static_cast<double>(y), p0.y);
            const double xn = std::clamp(x + dxdy * dy, 0.0, wide);
            const float d = static_cast<float>(dy) * dir;
            const double xa = std::min(x, xn), xb = std::max(x, xn);
            const double xa0 = std::floor(xa);
            const int x0i = static_cast<int>(xa0);
            const double xb1 = std::ceil(xb);
            const int x1i = static_cast<int>(xb1);
            touch(y, x0i, x1i);
            if (x1i <= x0i + 1) {
                const float xmf = static_cast<float>(0.5 * (x + xn) - xa0);
                row[x0i] += d - d * xmf;
                row[x0i + 1] += d * xmf;
            } else {
                const double s = 1.0 / (xb - xa);
                const double x0f = xa - xa0;
                const double a0 = 0.5 * s * (1.0 - x0f) * (1.0 - x0f);
                const double x1f = xb - xb1 + 1.0;
                const double am = 0.5 * s * x1f * x1f;
                row[x0i] += static_cast<float>(d * a0);
                if (x1i == x0i + 2) {
                    row[x0i + 1] += static_cast<float>(d * (1.0 - a0 - am));
                } else {
                    const double a1 = s * (1.5 - x0f);
                    row[x0i + 1] += static_cast<float>(d * (a1 - a0));
                    for (int xi = x0i + 2; xi < x1i - 1; ++xi) row[xi] += static_cast<float>(d * s);
                    const double a2 = a1 + (x1i - x0i - 3) * s;
                    row[x1i - 1] += static_cast<float>(d * (1.0 - a2 - am));
                }
                row[x1i] += static_cast<float>(d * am);
            }
            x = xn;
        }
    }
};

// a path as polylines, curves cut into straight pieces of about a pixel
struct Poly { std::vector<Pt> pts; bool closed = false; };

std::vector<Poly> flatten(const std::vector<Seg>& path) {
    std::vector<Poly> out;
    Pt cur{0, 0};
    for (const Seg& s : path) {
        if (s.t == Seg::M) { out.push_back({{s.p[0]}, false}); cur = s.p[0]; continue; }
        if (out.empty()) out.push_back({{cur}, false});
        if (s.t == Seg::L) { out.back().pts.push_back(s.p[0]); cur = s.p[0]; }
        else if (s.t == Seg::C) {
            const Pt a = cur, b = s.p[0], c = s.p[1], d = s.p[2];
            const double L = std::hypot(b.x - a.x, b.y - a.y) + std::hypot(c.x - b.x, c.y - b.y) + std::hypot(d.x - c.x, d.y - c.y);
            const int n = std::clamp(static_cast<int>(std::ceil(L / 1.5)), 1, 200);
            for (int i = 1; i <= n; ++i) {
                const double t = static_cast<double>(i) / n, u = 1 - t;
                out.back().pts.push_back({u * u * u * a.x + 3 * u * u * t * b.x + 3 * u * t * t * c.x + t * t * t * d.x,
                                          u * u * u * a.y + 3 * u * u * t * b.y + 3 * u * t * t * c.y + t * t * t * d.y});
            }
            cur = d;
        } else if (s.t == Seg::Z) {
            out.back().closed = true;
            cur = out.back().pts.front();
            out.push_back({{cur}, false});
        }
    }
    for (Poly& p : out) {                       // drop repeated points
        std::vector<Pt> q;
        for (const Pt& x : p.pts)
            if (q.empty() || std::hypot(x.x - q.back().x, x.y - q.back().y) > 1e-9) q.push_back(x);
        if (p.closed && q.size() > 1 && std::hypot(q.front().x - q.back().x, q.front().y - q.back().y) <= 1e-9) q.pop_back();
        p.pts = std::move(q);
    }
    return out;
}

double area(const Pt* p, std::size_t n) {
    double a = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const Pt& u = p[i];
        const Pt& v = p[i + 1 < n ? i + 1 : 0];
        a += u.x * v.y - v.x * u.y;
    }
    return a;
}

// a stroke as polygons all turning the same way, so where they overlap
// they add up instead of cancelling
void strokePolys(const std::vector<Poly>& polys, double w, const std::vector<double>& dash, double dashOff,
                 Join join, Cap cap, Polys& out) {
    const double hw = w / 2;
    auto add = [&](std::initializer_list<Pt> p) {
        if (area(p.begin(), p.size()) >= 0) out.pts.insert(out.pts.end(), p.begin(), p.end());
        else for (const Pt* q = p.end(); q != p.begin();) out.pts.push_back(*--q);
        out.end();
    };
    // the circle of a round join or cap, once
    std::vector<Pt> round;
    {
        const int n = std::clamp(static_cast<int>(std::ceil(hw * 3)), 8, 48);
        for (int i = 0; i < n; ++i) { const double a = 2 * M_PI * i / n; round.push_back({hw * std::cos(a), hw * std::sin(a)}); }
        if (area(round.data(), round.size()) < 0) std::reverse(round.begin(), round.end());
    }
    auto circle = [&](Pt c) {
        for (const Pt& q : round) out.pts.push_back({c.x + q.x, c.y + q.y});
        out.end();
    };
    auto piece = [&](const std::vector<Pt>& pts, bool closed) {
        const std::size_t n = pts.size();
        if (n < 2) return;
        if (cap == Cap::Round && !closed) { circle(pts.front()); circle(pts.back()); }
        const std::size_t ns = closed ? n : n - 1;
        for (std::size_t i = 0; i < ns; ++i) {
            const Pt a = pts[i], b = pts[(i + 1) % n];
            const double L = std::hypot(b.x - a.x, b.y - a.y);
            if (L <= 0) continue;
            const double nx = -(b.y - a.y) / L * hw, ny = (b.x - a.x) / L * hw;
            add({{a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}, {a.x - nx, a.y - ny}});
        }
        // the joins
        for (std::size_t i = closed ? 0 : 1; i < (closed ? n : n - 1); ++i) {
            const Pt p = pts[i], a = pts[(i + n - 1) % n], b = pts[(i + 1) % n];
            double d1x = p.x - a.x, d1y = p.y - a.y, d2x = b.x - p.x, d2y = b.y - p.y;
            const double l1 = std::hypot(d1x, d1y), l2 = std::hypot(d2x, d2y);
            if (l1 <= 0 || l2 <= 0) continue;
            d1x /= l1; d1y /= l1; d2x /= l2; d2y /= l2;
            const double cr = d1x * d2y - d1y * d2x;
            if (std::abs(cr) * hw < 0.02) continue;   // straight on: nothing shows
            // (a round join that bulges less than a twentieth of a pixel
            // past the flat one is drawn flat)
            const double half = std::sqrt(std::max(0.0, (1 + d1x * d2x + d1y * d2y) / 2));
            if (join == Join::Round && hw * (1 - half) > 0.05) { circle(p); continue; }
            const double s = cr > 0 ? -1.0 : 1.0;     // the outer side
            const Pt e1{p.x - s * d1y * hw, p.y + s * d1x * hw};
            const Pt e2{p.x - s * d2y * hw, p.y + s * d2x * hw};
            const double cosh = half;
            if (join == Join::Miter && cosh > 0 && 1.0 / cosh <= 10.0) {
                double mx = e1.x + e2.x - 2 * p.x, my = e1.y + e2.y - 2 * p.y;
                const double ml = std::hypot(mx, my);
                if (ml > 0) {
                    mx = mx / ml * hw / cosh; my = my / ml * hw / cosh;
                    add({p, e1, {p.x + mx, p.y + my}, e2});
                    continue;
                }
            }
            add({p, e1, e2});
        }
    };
    for (const Poly& pl : polys) {
        if (pl.pts.size() < 2) continue;
        if (dash.empty()) { piece(pl.pts, pl.closed); continue; }
        double total = 0;
        for (double d : dash) total += d;
        if (total <= 0) { piece(pl.pts, pl.closed); continue; }
        std::vector<Pt> pts = pl.pts;
        if (pl.closed) pts.push_back(pts.front());
        std::size_t di = 0;
        double left = dash[0];
        bool on = true;
        double off = std::fmod(dashOff, total);
        while (off > 0) {
            if (off >= left) { off -= left; di = (di + 1) % dash.size(); left = dash[di]; on = !on; }
            else { left -= off; off = 0; }
        }
        std::vector<Pt> cur;
        if (on) cur.push_back(pts[0]);
        for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
            Pt a = pts[i];
            const Pt b = pts[i + 1];
            double L = std::hypot(b.x - a.x, b.y - a.y);
            while (L > 0) {
                if (L < left) { left -= L; if (on) cur.push_back(b); break; }
                const double t = left / L;
                const Pt m{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
                if (on) { cur.push_back(m); piece(cur, false); cur.clear(); }
                else cur.push_back(m);
                on = !on;
                L -= left;
                a = m;
                di = (di + 1) % dash.size();
                left = dash[di];
                if (!on) cur.clear();
            }
        }
        if (on && cur.size() > 1) piece(cur, false);
    }
}

}  // namespace

struct Context::Impl {
    Format fmt;
    double W, H;
    Fonts fonts;
    std::vector<State> stack{State{}};
    std::vector<Seg> path;
    Pt cp{0, 0}, start{0, 0};
    bool hasCp = false;
    std::vector<Op> ops;
    long long created = -1;
    bool everyPoint = false;

    State& st() { return stack.back(); }
    const State& st() const { return stack.back(); }
    Pt dev(double x, double y) const {
        const double* m = st().m;
        return {m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5]};
    }
    double scaleOf() const { const double* m = st().m; return std::sqrt(std::abs(m[0] * m[3] - m[1] * m[2])); }
    const Font& font(FontId f) const {
        const Font* p = f == FontId::Mono ? fonts.mono : fonts.sans;
        if (!p) throw std::runtime_error("draw: no font");
        return *p;
    }

    std::string svg() const;
    std::string pdf() const;
    std::string png() const;
    void raster(Raster& r) const;
};

Context::Context(Format f, double w, double h, Fonts fonts) : p_(std::make_unique<Impl>()) {
    p_->fmt = f;
    p_->W = w;
    p_->H = h;
    p_->fonts = fonts;
}
Context::~Context() = default;

void Context::save() { p_->stack.push_back(p_->st()); }
void Context::restore() { if (p_->stack.size() > 1) p_->stack.pop_back(); }
void Context::translate(double x, double y) {
    double* m = p_->st().m;
    m[4] += m[0] * x + m[2] * y;
    m[5] += m[1] * x + m[3] * y;
}
void Context::scale(double sx, double sy) {
    double* m = p_->st().m;
    m[0] *= sx; m[1] *= sx; m[2] *= sy; m[3] *= sy;
}
void Context::rotate(double a) {
    double* m = p_->st().m;
    const double c = std::cos(a), s = std::sin(a);
    const double xx = m[0], yx = m[1], xy = m[2], yy = m[3];
    m[0] = xx * c + xy * s; m[1] = yx * c + yy * s;
    m[2] = -xx * s + xy * c; m[3] = -yx * s + yy * c;
}
void Context::set_source_rgba(double r, double g, double b, double a) { p_->st().c = {r, g, b, a}; }
void Context::set_line_width(double w) { p_->st().lw = w; }
void Context::set_line_join(Join j) { p_->st().join = j; }
void Context::set_every_point(bool on) { p_->everyPoint = on; }
void Context::set_line_cap(Cap c) { p_->st().cap = c; }
void Context::set_dash(const std::vector<double>& d, double off) { p_->st().dash = d; p_->st().dashOff = off; }
void Context::unset_dash() { p_->st().dash.clear(); p_->st().dashOff = 0; }

void Context::new_path() { p_->path.clear(); p_->hasCp = false; }
void Context::begin_new_sub_path() { p_->hasCp = false; }
void Context::move_to(double x, double y) {
    const Pt d = p_->dev(x, y);
    p_->path.push_back({Seg::M, {d, {}, {}}});
    p_->cp = p_->start = d;
    p_->hasCp = true;
}
void Context::line_to(double x, double y) {
    if (!p_->hasCp) { move_to(x, y); return; }
    const Pt d = p_->dev(x, y);
    p_->path.push_back({Seg::L, {d, {}, {}}});
    p_->cp = d;
}
void Context::curve_to(double x1, double y1, double x2, double y2, double x3, double y3) {
    if (!p_->hasCp) move_to(x1, y1);
    const Pt d = p_->dev(x3, y3);
    p_->path.push_back({Seg::C, {p_->dev(x1, y1), p_->dev(x2, y2), d}});
    p_->cp = d;
}
void Context::close_path() {
    if (!p_->hasCp) return;
    p_->path.push_back({Seg::Z, {}});
    p_->cp = p_->start;
}
void Context::rectangle(double x, double y, double w, double h) {
    move_to(x, y); line_to(x + w, y); line_to(x + w, y + h); line_to(x, y + h); close_path();
}
void Context::arc(double xc, double yc, double r, double a1, double a2) {
    while (a2 < a1) a2 += 2 * M_PI;
    const double sx = xc + r * std::cos(a1), sy = yc + r * std::sin(a1);
    if (p_->hasCp) line_to(sx, sy); else move_to(sx, sy);
    const int n = std::max(1, static_cast<int>(std::ceil((a2 - a1) / (M_PI / 2) - 1e-9)));
    const double da = (a2 - a1) / n, k = 4.0 / 3.0 * std::tan(da / 4);
    for (int i = 0; i < n; ++i) {
        const double t0 = a1 + i * da, t1 = t0 + da;
        const double c0 = std::cos(t0), s0 = std::sin(t0), c1 = std::cos(t1), s1 = std::sin(t1);
        curve_to(xc + r * (c0 - k * s0), yc + r * (s0 + k * c0),
                 xc + r * (c1 + k * s1), yc + r * (s1 - k * c1),
                 xc + r * c1, yc + r * s1);
    }
}

void Context::stroke() {
    Op o;
    o.k = Op::Stroke;
    const State& s = p_->st();
    o.c = s.c;
    o.clip = s.clip;
    o.path = std::move(p_->path);
    // on a page, columns of 0.1 point (720 to the inch) and 0.02 off the
    // curve, a trace being a point wide; in an image, an eighth of a pixel
    if (!p_->everyPoint) {
        if (p_->fmt == Format::Png) thin(o.path, 0.125, 0.02);
        else thin(o.path, 0.1, 0.02);
    }
    const double sc = p_->scaleOf();
    o.width = s.lw * sc;
    for (double d : s.dash) o.dash.push_back(d * sc);
    o.dashOff = s.dashOff * sc;
    o.join = s.join;
    o.cap = s.cap;
    bool draws = false;
    for (const Seg& g : o.path) if (g.t != Seg::M) { draws = true; break; }
    if (draws) p_->ops.push_back(std::move(o));
    new_path();
}

void Context::fill() {
    Op o;
    o.k = Op::Fill;
    o.c = p_->st().c;
    o.clip = p_->st().clip;
    o.path = std::move(p_->path);
    bool draws = false;
    for (const Seg& g : o.path) if (g.t != Seg::M) { draws = true; break; }
    if (draws) p_->ops.push_back(std::move(o));
    new_path();
}

void Context::fill_bars(double x0, double step, const std::vector<double>& top, const std::vector<double>& bot) {
    new_path();
    const std::size_t n = std::min(top.size(), bot.size());
    const double* m = p_->st().m;
    const bool upright = m[1] == 0 && m[2] == 0 && m[0] > 0 && m[3] > 0;
    const bool asPath = !(upright && p_->fmt == Format::Png);      // (the pixels are made of the bars themselves)
    for (std::size_t k = 0; asPath && k < n; ++k) {
        if (!(bot[k] >= top[k])) continue;
        rectangle(x0 + static_cast<double>(k) * step, top[k], step, bot[k] - top[k]);
    }
    Op o;
    o.k = Op::Fill;
    o.c = p_->st().c;
    o.clip = p_->st().clip;
    o.path = std::move(p_->path);
    new_path();
    if (n == 0 || (asPath && o.path.empty())) return;
    if (upright) {
        o.barX0 = m[0] * x0 + m[4];
        o.barStep = m[0] * step;
        o.barTop.resize(n);
        o.barBot.resize(n);
        for (std::size_t k = 0; k < n; ++k) {
            o.barTop[k] = m[3] * top[k] + m[5];
            o.barBot[k] = m[3] * bot[k] + m[5];
        }
    }
    p_->ops.push_back(std::move(o));
}

void Context::clip() {
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (const Seg& s : p_->path)
        for (int k = 0; k < (s.t == Seg::C ? 3 : s.t == Seg::Z ? 0 : 1); ++k) {
            x0 = std::min(x0, s.p[k].x); x1 = std::max(x1, s.p[k].x);
            y0 = std::min(y0, s.p[k].y); y1 = std::max(y1, s.p[k].y);
        }
    Rect& c = p_->st().clip;
    if (x1 < x0) { c = {0, 0, 0, 0, true}; new_path(); return; }
    if (c.on) { x0 = std::max(x0, c.x0); y0 = std::max(y0, c.y0); x1 = std::min(x1, c.x1); y1 = std::min(y1, c.y1); }
    c = {x0, y0, std::max(x0, x1), std::max(y0, y1), true};
    new_path();
}

void Context::paint() {
    Op o;
    o.k = Op::Fill;
    o.c = p_->st().c;
    o.clip = p_->st().clip;
    o.path = {{Seg::M, {{0, 0}}}, {Seg::L, {{p_->W, 0}}}, {Seg::L, {{p_->W, p_->H}}}, {Seg::L, {{0, p_->H}}}, {Seg::Z, {}}};
    p_->ops.push_back(std::move(o));
}

void Context::set_font(FontId f) { p_->st().font = f; }
void Context::set_font_size(double s) { p_->st().size = s; }

void Context::get_text_extents(const std::string& s, TextExtents& e) const {
    const Font& f = p_->font(p_->st().font);
    const double k = p_->st().size / f.unitsPerEm();
    double pen = 0, x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (std::uint32_t c : utf8(s)) {
        const int g = f.glyph(c);
        int a, b, cc, d;
        if (f.glyphBox(g, a, b, cc, d)) {
            x0 = std::min(x0, pen + a * k); x1 = std::max(x1, pen + cc * k);
            y0 = std::min(y0, -d * k); y1 = std::max(y1, -b * k);
        }
        pen += f.advance(g) * k;
    }
    e = TextExtents{};
    e.x_advance = pen;
    if (x1 >= x0) { e.x_bearing = x0; e.y_bearing = y0; e.width = x1 - x0; e.height = y1 - y0; }
}

void Context::show_text(const std::string& s) {
    const State& st = p_->st();
    const Font& f = p_->font(st.font);
    const double k = st.size / f.unitsPerEm();
    Op o;
    o.k = Op::Text;
    o.c = st.c;
    o.clip = st.clip;
    o.font = st.font;
    o.size = st.size;
    o.text = s;
    const Pt org = p_->hasCp ? p_->cp : p_->dev(0, 0);
    o.tm[0] = st.m[0]; o.tm[1] = st.m[1]; o.tm[2] = st.m[2]; o.tm[3] = st.m[3];
    o.tm[4] = org.x; o.tm[5] = org.y;
    double pen = 0;
    for (std::uint32_t c : utf8(s)) {
        const int g = f.glyph(c);
        o.cps.push_back(c);
        o.gids.push_back(g);
        o.pen.push_back(pen);
        pen += f.advance(g) * k;
    }
    p_->ops.push_back(std::move(o));
    p_->path.clear();
    p_->cp = {org.x + st.m[0] * pen, org.y + st.m[1] * pen};
    p_->hasCp = true;
}

void Context::set_creation_time(long long t) { p_->created = t; }

std::string Context::bytes() const {
    switch (p_->fmt) {
    case Format::Svg: return p_->svg();
    case Format::Png: return p_->png();
    default: return p_->pdf();
    }
}

void Context::write(const std::string& path) const {
    const std::string b = bytes();
    std::ofstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot write " + path);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    if (!f) throw std::runtime_error("cannot write " + path);
}

// ---- PNG ---------------------------------------------------------------

std::string Context::Impl::png() const {
    const int w = std::max(1, static_cast<int>(std::lround(W))), h = std::max(1, static_cast<int>(std::lround(H)));
    Raster r(w, h);
    raster(r);
    const std::vector<unsigned char>& b = r.bytes();
    std::vector<unsigned char> rgb(static_cast<std::size_t>(w) * h * 3);
    for (std::size_t i = 0, j = 0; j < rgb.size(); i += 4, j += 3) { rgb[j] = b[i]; rgb[j + 1] = b[i + 1]; rgb[j + 2] = b[i + 2]; }
    return pngEncode(w, h, rgb);
}

void Context::rgba(std::vector<unsigned char>& out, bool over) const {
    const int w = std::max(1, static_cast<int>(std::lround(p_->W))), h = std::max(1, static_cast<int>(std::lround(p_->H)));
    Raster r(w, h, over ? &out : nullptr);
    p_->raster(r);
    r.take(out);
}

// A stroke of lines along and down only (a grid, a frame, a square wave):
// each a rectangle, and the region between them not gone over. False when it
// is not that.
bool uprightLines(const Op& o, const std::vector<Poly>& lines, Raster& r) {
    if (o.c.a < 1 || !o.dash.empty()) return false;
    const double hw = o.width / 2;
    for (const Poly& p : lines) {
        if (p.pts.size() > 2 && o.join != Join::Miter) return false;
        if (o.cap != Cap::Butt && !p.closed && p.pts.size() > 1) return false;
        for (std::size_t i = 0, n = p.pts.size(); i + 1 < n + (p.closed ? 1 : 0); ++i) {
            const Pt &a = p.pts[i], &b = p.pts[(i + 1) % n];
            if (std::abs(a.x - b.x) > 1e-9 && std::abs(a.y - b.y) > 1e-9) return false;
        }
    }
    for (const Poly& p : lines) {
        const std::size_t n = p.pts.size();
        if (n < 2) continue;
        for (std::size_t i = 0; i + 1 < n + (p.closed ? 1 : 0); ++i) {
            const Pt &a = p.pts[i], &b = p.pts[(i + 1) % n];
            // a corner belongs to the line that runs along it
            const bool along = std::abs(a.y - b.y) <= 1e-9;
            auto corner = [&](const Pt& u, const Pt& v) { return (std::abs(u.y - v.y) <= 1e-9) != along ? (along ? hw : -hw) : 0.0; };
            const double ea = i > 0 || p.closed ? corner(p.pts[(i + n - 1) % n], a) : 0, eb = i + 2 < n || p.closed ? corner(b, p.pts[(i + 2) % n]) : 0;
            if (along) {
                const bool fwd = b.x > a.x;
                r.upright(fwd ? a.x - ea : b.x - eb, a.y - hw, fwd ? b.x + eb : a.x + ea, a.y + hw, o.c, o.clip);
            } else {
                const bool fwd = b.y > a.y;
                r.upright(a.x - hw, fwd ? a.y - ea : b.y - eb, a.x + hw, fwd ? b.y + eb : a.y + ea, o.c, o.clip);
            }
        }
    }
    return true;
}

void Context::Impl::raster(Raster& r) const {
    Polys polys;
    for (const Op& o : ops) {
        if (o.k == Op::Fill && o.barStep > 0) {
            r.bars(o.barX0, o.barStep, o.barTop, o.barBot, o.c, o.clip);
        } else if (o.k == Op::Fill) {
            polys.clear();
            for (const Poly& p : flatten(o.path)) if (p.pts.size() > 2) { polys.pts.insert(polys.pts.end(), p.pts.begin(), p.pts.end()); polys.end(); }
            r.fill(polys, o.c, o.clip);
        } else if (o.k == Op::Stroke) {
            const std::vector<Poly> lines = flatten(o.path);
            if (uprightLines(o, lines, r)) continue;
            polys.clear();
            strokePolys(lines, o.width, o.dash, o.dashOff, o.join, o.cap, polys);
            r.fill(polys, o.c, o.clip);
        } else {
            const Font& f = font(o.font);
            const double k = o.size / f.unitsPerEm();
            polys.clear();
            for (std::size_t i = 0; i < o.gids.size(); ++i) {
                for (const Contour& ct : f.outline(o.gids[i])) {
                    // glyph units -> local (u, v down) -> device
                    auto D = [&](double gx, double gy) {
                        const double u = o.pen[i] + gx * k, v = -gy * k;
                        return Pt{o.tm[0] * u + o.tm[2] * v + o.tm[4], o.tm[1] * u + o.tm[3] * v + o.tm[5]};
                    };
                    const std::size_t n = ct.size();
                    if (n < 2) continue;
                    // start on a point on the curve (or between two off it)
                    std::size_t s0 = 0;
                    while (s0 < n && !ct[s0].on) ++s0;
                    GlyphPoint first = s0 < n ? ct[s0]
                        : GlyphPoint{(ct[0].x + ct[1].x) / 2, (ct[0].y + ct[1].y) / 2, true};
                    if (s0 == n) s0 = 0;
                    std::vector<Pt>& poly = polys.pts;
                    poly.push_back(D(first.x, first.y));
                    GlyphPoint prev = first;
                    const double size = o.size * std::sqrt(std::abs(o.tm[0] * o.tm[3] - o.tm[1] * o.tm[2]));
                    const int steps = std::clamp(static_cast<int>(size / 6), 2, 10);
                    auto quad = [&](GlyphPoint a, GlyphPoint c, GlyphPoint b) {
                        for (int t = 1; t <= steps; ++t) {
                            const double u = static_cast<double>(t) / steps, w1 = 1 - u;
                            poly.push_back(D(w1 * w1 * a.x + 2 * w1 * u * c.x + u * u * b.x,
                                             w1 * w1 * a.y + 2 * w1 * u * c.y + u * u * b.y));
                        }
                    };
                    bool haveCtl = false;
                    GlyphPoint ctl{};
                    for (std::size_t j = 1; j <= n; ++j) {
                        const GlyphPoint& q = ct[(s0 + j) % n];
                        const GlyphPoint qq = (j == n && s0 == 0 && !ct[0].on) ? first : q;
                        if (qq.on) {
                            if (haveCtl) quad(prev, ctl, qq); else poly.push_back(D(qq.x, qq.y));
                            prev = qq;
                            haveCtl = false;
                        } else if (haveCtl) {
                            const GlyphPoint mid{(ctl.x + qq.x) / 2, (ctl.y + qq.y) / 2, true};
                            quad(prev, ctl, mid);
                            prev = mid;
                            ctl = qq;
                        } else {
                            ctl = qq;
                            haveCtl = true;
                        }
                    }
                    if (haveCtl) quad(prev, ctl, first);
                    polys.end();
                }
            }
            r.fill(polys, o.c, o.clip);
        }
    }
}

// ---- SVG ---------------------------------------------------------------

namespace {

std::string pathD(const std::vector<Seg>& p) {
    std::string d;
    for (const Seg& s : p) {
        if (!d.empty()) d += ' ';
        switch (s.t) {
        case Seg::M: d += "M" + num2(s.p[0].x) + " " + num2(s.p[0].y); break;
        case Seg::L: d += "L" + num2(s.p[0].x) + " " + num2(s.p[0].y); break;
        case Seg::C:
            d += "C" + num2(s.p[0].x) + " " + num2(s.p[0].y) + " " + num2(s.p[1].x) + " " + num2(s.p[1].y) +
                 " " + num2(s.p[2].x) + " " + num2(s.p[2].y);
            break;
        case Seg::Z: d += "Z"; break;
        }
    }
    return d;
}

// the characters each font draws: code point -> glyph
void used(const std::vector<Op>& ops, std::map<std::uint32_t, int> chars[2]) {
    for (const Op& o : ops)
        if (o.k == Op::Text)
            for (std::size_t i = 0; i < o.cps.size(); ++i)
                chars[o.font == FontId::Mono ? 1 : 0][o.cps[i]] = o.gids[i];
}

}  // namespace

std::string Context::Impl::svg() const {
    std::map<std::uint32_t, int> chars[2];
    used(ops, chars);
    std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" +
                    num(W) + "pt\" height=\"" + num(H) + "pt\" viewBox=\"0 0 " + num(W) + " " + num(H) + "\">\n<defs>\n<style>\n";
    static const char* FAM[2] = {"ct-sans", "ct-mono"};
    for (int k = 0; k < 2; ++k) {
        if (chars[k].empty()) continue;
        std::map<int, int> nid;
        const std::string sub = font(k ? FontId::Mono : FontId::Sans).subset(chars[k], nid);
        s += std::string("@font-face{font-family:") + FAM[k] + ";src:url(data:font/ttf;base64," + base64(sub) + ")}\n";
    }
    s += "text{white-space:pre;font-kerning:none;font-variant-ligatures:none}\n</style>\n";
    std::map<std::string, std::string> clipIds;
    auto clipKey = [](const Rect& c) { return num(c.x0) + " " + num(c.y0) + " " + num(c.x1 - c.x0) + " " + num(c.y1 - c.y0); };
    for (const Op& o : ops)
        if (o.clip.on) {
            const std::string key = clipKey(o.clip);
            if (clipIds.count(key)) continue;
            const std::string id = "c" + std::to_string(clipIds.size());
            clipIds[key] = id;
            s += "<clipPath id=\"" + id + "\"><rect x=\"" + num(o.clip.x0) + "\" y=\"" + num(o.clip.y0) +
                 "\" width=\"" + num(o.clip.x1 - o.clip.x0) + "\" height=\"" + num(o.clip.y1 - o.clip.y0) + "\"/></clipPath>\n";
        }
    s += "</defs>\n";
    for (const Op& o : ops) {
        const std::string col = "#" + hex2(o.c.r) + hex2(o.c.g) + hex2(o.c.b);
        std::string attr;
        if (o.clip.on) attr += " clip-path=\"url(#" + clipIds[clipKey(o.clip)] + ")\"";
        if (o.k == Op::Fill) {
            s += "<path d=\"" + pathD(o.path) + "\" fill=\"" + col + "\"";
            if (o.c.a < 1) s += " fill-opacity=\"" + num(o.c.a) + "\"";
            s += attr + "/>\n";
        } else if (o.k == Op::Stroke) {
            s += "<path d=\"" + pathD(o.path) + "\" fill=\"none\" stroke=\"" + col + "\" stroke-width=\"" + num(o.width) + "\"";
            if (o.c.a < 1) s += " stroke-opacity=\"" + num(o.c.a) + "\"";
            if (o.cap == Cap::Round) s += " stroke-linecap=\"round\"";
            if (o.join == Join::Round) s += " stroke-linejoin=\"round\"";
            else if (o.join == Join::Bevel) s += " stroke-linejoin=\"bevel\"";
            else s += " stroke-miterlimit=\"10\"";
            if (!o.dash.empty()) {
                s += " stroke-dasharray=\"";
                for (std::size_t i = 0; i < o.dash.size(); ++i) s += (i ? " " : "") + num(o.dash[i]);
                s += "\"";
                if (o.dashOff != 0) s += " stroke-dashoffset=\"" + num(o.dashOff) + "\"";
            }
            s += attr + "/>\n";
        } else {
            s += std::string("<text font-family=\"") + FAM[o.font == FontId::Mono ? 1 : 0] + "\" font-size=\"" +
                 num(o.size) + "\" transform=\"matrix(" + num(o.tm[0]) + " " + num(o.tm[1]) + " " + num(o.tm[2]) +
                 " " + num(o.tm[3]) + " " + num(o.tm[4]) + " " + num(o.tm[5]) + ")\" fill=\"" + col + "\"";
            if (o.c.a < 1) s += " fill-opacity=\"" + num(o.c.a) + "\"";
            s += attr + ">" + xmlEsc(o.text) + "</text>\n";
        }
    }
    s += "</svg>\n";
    return s;
}

// ---- PDF ---------------------------------------------------------------

std::string Context::Impl::pdf() const {
    std::map<std::uint32_t, int> chars[2];
    used(ops, chars);
    std::vector<std::string> obj;                // object n is obj[n - 1]
    auto add = [&](std::string body) { obj.push_back(std::move(body)); return static_cast<int>(obj.size()); };
    auto stream = [&](const std::string& dict, const std::string& data) {
        const std::string z = zlibCompress(data);
        return add("<< " + dict + " /Filter /FlateDecode /Length " + std::to_string(z.size()) + " >>\nstream\n" + z + "\nendstream");
    };
    // reserve the catalog, the pages and the page: 1, 2, 3
    add(""); add(""); add("");
    std::map<int, int> nid[2];
    std::string fontRes;
    for (int k = 0; k < 2; ++k) {
        if (chars[k].empty()) continue;
        const Font& f = font(k ? FontId::Mono : FontId::Sans);
        const std::string sub = f.subset(chars[k], nid[k], true);
        const double u = 1000.0 / f.unitsPerEm();
        // a tag from what it holds, so the same figure gives the same name
        std::uint32_t h = 2166136261u;
        for (const auto& [c, g] : chars[k]) { h = (h ^ c) * 16777619u; h = (h ^ static_cast<std::uint32_t>(g)) * 16777619u; }
        std::string tag;
        for (int i = 0; i < 6; ++i) { tag += char('A' + h % 26); h /= 26; }
        const std::string name = tag + "+" + f.name();
        const int file = add("");
        {
            const std::string z = zlibCompress(sub);
            obj[static_cast<std::size_t>(file - 1)] = "<< /Length1 " + std::to_string(sub.size()) +
                " /Filter /FlateDecode /Length " + std::to_string(z.size()) + " >>\nstream\n" + z + "\nendstream";
        }
        int bx0, by0, bx1, by1;
        f.bbox(bx0, by0, bx1, by1);
        const int desc = add("<< /Type /FontDescriptor /FontName /" + name + " /Flags 32 /FontBBox [" +
                             num(bx0 * u) + " " + num(by0 * u) + " " + num(bx1 * u) + " " + num(by1 * u) +
                             "] /ItalicAngle 0 /Ascent " + num(f.ascent() * u) + " /Descent " + num(f.descent() * u) +
                             " /CapHeight " + num(f.ascent() * u) + " /StemV 80 /FontFile2 " + std::to_string(file) + " 0 R >>");
        std::vector<int> byNew(nid[k].size());
        for (const auto& [o2, n2] : nid[k]) byNew[static_cast<std::size_t>(n2)] = o2;
        std::string w = "[0 [";
        for (std::size_t i = 0; i < byNew.size(); ++i) w += (i ? " " : "") + num(f.advance(byNew[i]) * u);
        w += "]]";
        const int cid = add("<< /Type /Font /Subtype /CIDFontType2 /BaseFont /" + name +
                            " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> /FontDescriptor " +
                            std::to_string(desc) + " 0 R /W " + w + " /CIDToGIDMap /Identity >>");
        std::string cm = "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
                         "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
                         "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n";
        std::vector<std::pair<int, std::uint32_t>> map;
        for (const auto& [c, g] : chars[k]) map.push_back({nid[k][g], c});
        for (std::size_t i = 0; i < map.size(); i += 100) {
            const std::size_t e = std::min(map.size(), i + 100);
            cm += std::to_string(e - i) + " beginbfchar\n";
            for (std::size_t j = i; j < e; ++j) {
                char b[64];
                std::uint32_t c = map[j].second;
                if (c > 0xffff) {
                    c -= 0x10000;
                    std::snprintf(b, sizeof b, "<%04X> <%04X%04X>\n", map[j].first, 0xd800 + (c >> 10), 0xdc00 + (c & 0x3ff));
                } else {
                    std::snprintf(b, sizeof b, "<%04X> <%04X>\n", map[j].first, c);
                }
                cm += b;
            }
            cm += "endbfchar\n";
        }
        cm += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
        const int uni = stream("", cm);
        const int t0 = add("<< /Type /Font /Subtype /Type0 /BaseFont /" + name + " /Encoding /Identity-H /DescendantFonts [" +
                           std::to_string(cid) + " 0 R] /ToUnicode " + std::to_string(uni) + " 0 R >>");
        fontRes += std::string(" /F") + char('0' + k) + " " + std::to_string(t0) + " 0 R";
    }
    // the page's drawing
    std::map<std::string, std::string> alphas;
    auto gs = [&](double a) {
        const std::string key = num(a);
        auto it = alphas.find(key);
        if (it != alphas.end()) return it->second;
        const std::string n = "a" + std::to_string(alphas.size());
        alphas[key] = n;
        return n;
    };
    std::string c = "1 0 0 -1 0 " + num(H) + " cm\n";
    auto rgb = [](const RGBA& x) { return num(x.r) + " " + num(x.g) + " " + num(x.b); };
    for (const Op& o : ops) {
        c += "q\n";
        if (o.clip.on)
            c += num(o.clip.x0) + " " + num(o.clip.y0) + " " + num(o.clip.x1 - o.clip.x0) + " " + num(o.clip.y1 - o.clip.y0) + " re W n\n";
        if (o.c.a < 1) c += "/" + gs(o.c.a) + " gs\n";
        if (o.k == Op::Text) {
            const int k = o.font == FontId::Mono ? 1 : 0;
            c += rgb(o.c) + " rg BT /F" + std::string(1, char('0' + k)) + " 1 Tf " + num(o.tm[0] * o.size) + " " +
                 num(o.tm[1] * o.size) + " " + num(-o.tm[2] * o.size) + " " + num(-o.tm[3] * o.size) + " " +
                 num(o.tm[4]) + " " + num(o.tm[5]) + " Tm <";
            for (int g : o.gids) {
                char b[8];
                std::snprintf(b, sizeof b, "%04X", nid[k].count(g) ? nid[k].at(g) : 0);
                c += b;
            }
            c += "> Tj ET\nQ\n";
            continue;
        }
        for (const Seg& s : o.path) {
            switch (s.t) {
            case Seg::M: c += num2(s.p[0].x) + " " + num2(s.p[0].y) + " m\n"; break;
            case Seg::L: c += num2(s.p[0].x) + " " + num2(s.p[0].y) + " l\n"; break;
            case Seg::C:
                c += num2(s.p[0].x) + " " + num2(s.p[0].y) + " " + num2(s.p[1].x) + " " + num2(s.p[1].y) + " " +
                     num2(s.p[2].x) + " " + num2(s.p[2].y) + " c\n";
                break;
            case Seg::Z: c += "h\n"; break;
            }
        }
        if (o.k == Op::Fill) {
            c += rgb(o.c) + " rg f\nQ\n";
        } else {
            c += rgb(o.c) + " RG " + num(o.width) + " w " + (o.join == Join::Round ? "1" : o.join == Join::Bevel ? "2" : "0") + " j " +
                 (o.cap == Cap::Round ? "1" : "0") + " J [";
            for (std::size_t i = 0; i < o.dash.size(); ++i) c += (i ? " " : "") + num(o.dash[i]);
            c += "] " + num(o.dashOff) + " d S\nQ\n";
        }
    }
    const int content = stream("", c);
    std::string ext;
    for (const auto& [a, n] : alphas) ext += " /" + n + " << /Type /ExtGState /ca " + a + " /CA " + a + " >>";
    obj[0] = "<< /Type /Catalog /Pages 2 0 R >>";
    obj[1] = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
    obj[2] = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + num(W) + " " + num(H) + "] /Contents " +
             std::to_string(content) + " 0 R /Resources << /Font <<" + fontRes + " >> /ExtGState <<" + ext + " >> >> >>";
    long long t = created;
    if (t < 0) {
        if (const char* sde = std::getenv("SOURCE_DATE_EPOCH")) t = std::strtoll(sde, nullptr, 10);
        else t = static_cast<long long>(std::time(nullptr));
    }
    const std::time_t tt = static_cast<std::time_t>(t);
    char date[32] = "D:19700101000000Z";
    if (const std::tm* u = std::gmtime(&tt)) std::strftime(date, sizeof date, "D:%Y%m%d%H%M%SZ", u);
    const int info = add(std::string("<< /Producer (Comtrader) /CreationDate (") + date + ") >>");
    std::string out = "%PDF-1.5\n%\xe2\xe3\xcf\xd3\n";
    std::vector<std::size_t> at;
    for (std::size_t i = 0; i < obj.size(); ++i) {
        at.push_back(out.size());
        out += std::to_string(i + 1) + " 0 obj\n" + obj[i] + "\nendobj\n";
    }
    const std::size_t xref = out.size();
    out += "xref\n0 " + std::to_string(obj.size() + 1) + "\n0000000000 65535 f \n";
    for (std::size_t a : at) {
        char b[24];
        std::snprintf(b, sizeof b, "%010zu 00000 n \n", a);
        out += b;
    }
    out += "trailer\n<< /Size " + std::to_string(obj.size() + 1) + " /Root 1 0 R /Info " + std::to_string(info) +
           " 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
    return out;
}

}  // namespace draw
