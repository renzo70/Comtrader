#include "view/Scope.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

#include "core/Json.hpp"
#include "measure/Pwm.hpp"

namespace view {

namespace {

using ctjson::Json;
constexpr double NaN = std::numeric_limits<double>::quiet_NaN();

// TOP: the cursors' flags. BAND: above each record's panels, its marks (and
// its name, among several). LEFT: an axis's name and numbers, and a
// digital's name beside its row. The traces' names go right of the panels,
// in a column as wide as the longest (up to LEGW).
constexpr double LEFT = 84, RIGHT = 16, TOP = 22, BAND = 26, BOTTOM = 30, GAP = 6, ROW = 18;
constexpr double LEGW = 170, LROW = 16, LPAD = 12;
constexpr double FONT = 11;
constexpr double LONG = 1000;   // s: from here the axis is a clock

struct RGB { double r = 0, g = 0, b = 0; };

RGB color(const std::string& c) {
    auto hex = [](char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : 0; };
    if (c.size() == 7 && c[0] == '#')
        return {(hex(c[1]) * 16 + hex(c[2])) / 255.0, (hex(c[3]) * 16 + hex(c[4])) / 255.0, (hex(c[5]) * 16 + hex(c[6])) / 255.0};
    if (c.size() == 4 && c[0] == '#')
        return {hex(c[1]) * 17 / 255.0, hex(c[2]) * 17 / 255.0, hex(c[3]) * 17 / 255.0};
    return {};
}

struct Trace { int col = -1; RGB color; double k = 1; std::string name; };
struct Row { std::string name; int initial = 0; std::vector<std::pair<double, int>> tr; bool has = false; };
// a leg's switches: their changes, or the columns that hold them (then the
// leg is made again of what the window shows)
struct PwmLeg { std::string name; RGB color; measure::Leg leg; int up = -1, dn = -1; double period = 0; };
struct Mark { double t; std::string label; };
struct Record { std::string name; std::vector<Mark> marks; double bandY = NaN, bottom = 0; };
struct Panel {
    bool digital = false;
    int rec = 0;
    std::string title, name;
    double weight = 1;
    bool hasYlim = false, live = false, held = false;   // held: its scale set by hand
    double ylim[2] = {0, 0}, full[2] = {-1, 1};
    std::vector<Trace> traces;
    std::vector<Row> rows;
    bool pwm = false;
    std::vector<PwmLeg> legs;
    double dt = 0;          // of the record: closer than this is at once
    double y = 0, h = 0, lo = 0, hi = 0;
};

// as JavaScript writes v.toFixed(d): no "-0"
std::string fixed(double v, int d) {
    char b[64];
    const double r = std::pow(10.0, std::max(0, std::min(d, 20)));
    if (std::round(std::abs(v) * r) == 0) v = 0;
    std::snprintf(b, sizeof b, "%.*f", std::max(0, std::min(d, 20)), v);
    return b;
}

// as JavaScript writes v.toExponential(1): 1.5e-4
std::string expo1(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.1e", v);
    std::string s(b);
    const auto e = s.find('e');
    if (e == std::string::npos) return s;
    std::string m = s.substr(0, e), x = s.substr(e + 1);
    const char sign = x[0];
    std::string digits = x.substr(1);
    while (digits.size() > 1 && digits[0] == '0') digits.erase(0, 1);
    return m + "e" + (sign == '-' ? "-" : "+") + digits;
}

std::string two(long long v) { char b[8]; std::snprintf(b, sizeof b, "%02lld", v); return b; }

// a long time as a clock: h:mm:ss and the decimals the step needs
std::string fmtClock(double t, int digits) {
    const double scale = std::pow(10.0, digits);
    const long long units = std::llround(std::abs(t) * scale);
    const long long sc = static_cast<long long>(scale);
    const long long frac = units % sc, sec = (units - frac) / sc;
    std::string s = (t < 0 ? "-" : "") + std::to_string(sec / 3600) + ":" + two(sec % 3600 / 60) + ":" + two(sec % 60);
    if (digits) {
        std::string f = std::to_string(frac);
        while (static_cast<int>(f.size()) < digits) f = "0" + f;
        s += "." + f;
    }
    return s;
}

// ticks at round numbers: steps of 1, 2, 2.5 or 5 times a power of ten
struct Ticks { double step = 1; std::vector<double> values; int digits = 0; };
Ticks ticks(double lo, double hi, double about) {
    Ticks t;
    const double span = hi - lo;
    if (!(span > 0)) { t.values = {lo}; return t; }
    const double raw = span / std::max(1.0, about);
    const double p = std::pow(10.0, std::floor(std::log10(raw)));
    const double m = raw / p;
    t.step = (m <= 1 ? 1 : m <= 2 ? 2 : m <= 2.5 ? 2.5 : m <= 5 ? 5 : 10) * p;
    for (double k = std::ceil(lo / t.step - 1e-9); k * t.step <= hi + t.step * 1e-9; k += 1) t.values.push_back(k * t.step);
    const int kk = static_cast<int>(std::floor(std::log10(p) + 1e-9));
    t.digits = std::max(0, -kk + (m > 2 && m <= 2.5 ? 1 : 0));
    return t;
}

void aired(double lo, double hi, double& a, double& b) {
    if (!(hi >= lo)) { a = -1; b = 1; return; }
    if (lo < 0 && hi > 0) {
        const double m = std::max(-lo, hi) * 1.08;
        a = -m; b = m;
        return;
    }
    double pad = (hi - lo) * 0.08;
    if (pad == 0) pad = std::abs(hi) * 0.08;
    if (pad == 0) pad = 1;
    a = lo - pad; b = hi + pad;
}

enum class Al { Left, Center, Right };

}  // namespace

struct Scope::Impl {
    RGB surface, text, text2, grid, line, digital, digital2, accent;   // digital2: every other row's
    RGB cursorA, cursorB;   // each cursor's own colour (the text's, if the page names none)
    std::vector<Record> records;
    std::vector<Panel> panels;
    bool names = false;     // several records: each named above its panels

    // the frame
    double W = 0, Hc = 0, H = 0, dpr = 1, t0 = 0, t1 = 1;
    double A = NaN, B = NaN, hover = NaN, bandA = NaN, bandB = NaN;
    double boxA = NaN, boxB = NaN;      // the band's, when it is a box: from here down to here
    bool autoY = false, sweep = false, trig = false;
    bool read = false;      // the values written beside the cursors: when no table says them
    int said = 0;           // how many of them the last frame wrote
    double tref = 0;
    std::string trigBy;
    double x0 = LEFT, x1 = 0, yAxis = 0;
    // the traces' names go in a column right of the panels, as wide as the
    // longest: beside the waves, not over them; lx is where it begins
    double legW = 0, lx = 0;
    unsigned long legGen = ~0ul;   // the scene legW was measured for
    const draw::Fonts* fonts = nullptr;
    double mid = 0.35;      // where the middle of a line of text is, over its size

    double xOf(double t) const { return x0 + (t - t0) / (t1 - t0) * (x1 - x0); }

    unsigned long sceneGen = 0;

    void layout();
    void draw(draw::Context& c, const Columns& cols);
    void drawOver(draw::Context& c, const Columns& cols);
    void drawAnalog(draw::Context& c, Panel& p, const Columns& cols);
    void drawDigital(draw::Context& c, Panel& p);
    void drawPwm(draw::Context& c, Panel& p, const Columns& cols);
    void drawBars(draw::Context& c, const std::vector<double>& top, const std::vector<double>& bot);

    void rgb(draw::Context& c, const RGB& k, double a = 1) { c.set_source_rgba(k.r, k.g, k.b, a); }
    double width(draw::Context& c, const std::string& s, double size = FONT) {
        c.set_font_size(size);
        draw::TextExtents e;
        c.get_text_extents(s, e);
        return e.x_advance;
    }
    // text on a line through y (the middle of the line, as a canvas's 'middle')
    void say(draw::Context& c, const std::string& s, double x, double y, Al al, double size = FONT, bool bold = false) {
        const double w = width(c, s, size);
        const double xx = al == Al::Center ? x - w / 2 : al == Al::Right ? x - w : x;
        c.move_to(xx, y + mid * size);
        c.show_text(s);
        if (bold) { c.move_to(xx + 0.45, y + mid * size); c.show_text(s); }
    }
    // a name cut to a width, with an ellipsis
    std::string fit(draw::Context& c, const std::string& name, double w, double size = FONT) {
        if (width(c, name, size) <= w) return name;
        std::string stem = name, s;
        do {
            // one character less (the bytes after its first with it)
            while (stem.size() > 1 && (static_cast<unsigned char>(stem.back()) & 0xc0) == 0x80) stem.pop_back();
            stem.pop_back();
            s = stem + "\xe2\x80\xa6";
        } while (stem.size() > 1 && width(c, s, size) > w);
        return s;
    }
};

Scope::Scope() : p_(new Impl) {}
Scope::~Scope() { delete p_; }

void Scope::scene(const std::string& text) {
    const Json j = Json::parseObject(text);
    Impl& s = *p_;
    ++s.sceneGen;
    if (const Json* c = j.getValue("colors")) {
        s.surface = color(c->getString("surface"));
        s.text = color(c->getString("text"));
        s.text2 = color(c->getString("text2"));
        s.grid = color(c->getString("grid"));
        s.line = color(c->getString("line"));
        s.digital = color(c->getString("digital"));
        s.digital2 = c->getValue("digital2") ? color(c->getString("digital2")) : s.digital;
        s.accent = color(c->getString("accent"));
        s.cursorA = c->getValue("cursorA") ? color(c->getString("cursorA")) : s.text;
        s.cursorB = c->getValue("cursorB") ? color(c->getString("cursorB")) : s.text;
    }
    s.names = j.getBool("names");
    s.records.clear();
    if (const Json* rs = j.getValue("records"))
        for (const Json& r : rs->arrayItems()) {
            Record rec;
            rec.name = r.getString("name");
            if (const Json* ms = r.getValue("marks"))
                for (const Json& m : ms->arrayItems()) rec.marks.push_back({m.getDouble("t"), m.getString("label")});
            s.records.push_back(std::move(rec));
        }
    s.panels.clear();
    if (const Json* ps = j.getValue("panels"))
        for (const Json& pj : ps->arrayItems()) {
            Panel p;
            p.digital = pj.getString("kind") == "digital";
            p.rec = static_cast<int>(pj.getDouble("rec"));
            if (p.rec < 0 || p.rec >= static_cast<int>(s.records.size())) continue;
            p.title = pj.getString("title");
            p.name = pj.getString("name");
            p.weight = pj.getDouble("weight", 1);
            p.live = pj.getBool("live");
            const std::vector<double> yl = pj.getDoubleArray("ylim"), fu = pj.getDoubleArray("full");
            if (yl.size() == 2) { p.hasYlim = true; p.ylim[0] = yl[0]; p.ylim[1] = yl[1]; }
            if (fu.size() == 2) { p.full[0] = fu[0]; p.full[1] = fu[1]; }
            if (const Json* ts = pj.getValue("traces"))
                for (const Json& t : ts->arrayItems())
                    p.traces.push_back({static_cast<int>(t.getDouble("col", -1)), color(t.getString("color")), t.getDouble("k", 1), t.getString("name")});
            if (const Json* rs = pj.getValue("rows"))
                for (const Json& r : rs->arrayItems()) {
                    Row row;
                    row.name = r.getString("name");
                    row.has = r.getBool("has", true);
                    row.initial = static_cast<int>(r.getDouble("initial"));
                    if (const Json* tr = r.getValue("tr"))
                        for (const Json& e : tr->arrayItems()) {
                            const auto& a = e.arrayItems();
                            if (a.size() >= 2) row.tr.push_back({a[0].asDouble(), static_cast<int>(a[1].asDouble())});
                        }
                    p.rows.push_back(std::move(row));
                }
            p.pwm = pj.getString("kind") == "pwm";
            p.dt = pj.getDouble("dt");
            if (const Json* ls = pj.getValue("legs"))
                for (const Json& l : ls->arrayItems()) {
                    auto side = [&](const char* k, int& s0, measure::Transitions& tr) {
                        const Json* v = l.getValue(k);
                        if (!v || !v->isObject()) return false;
                        s0 = static_cast<int>(v->getDouble("initial"));
                        if (const Json* a = v->getValue("tr"))
                            for (const Json& e : a->arrayItems())
                                if (e.arrayItems().size() >= 2) tr.push_back({e.arrayItems()[0].asDouble(), static_cast<int>(e.arrayItems()[1].asDouble())});
                        return true;
                    };
                    if (const double T = l.getDouble("period"); T > 0) {
                        PwmLeg leg{l.getString("name"), color(l.getString("color")), {}};
                        leg.up = static_cast<int>(l.getDouble("upCol", -1));
                        leg.dn = static_cast<int>(l.getDouble("dnCol", -1));
                        leg.period = T;
                        p.legs.push_back(std::move(leg));
                        continue;
                    }
                    int u0 = 0, d0 = 0;
                    measure::Transitions up, dn;
                    side("up", u0, up);
                    const bool two = side("dn", d0, dn);
                    p.legs.push_back({l.getString("name"), color(l.getString("color")), measure::Leg(u0, up, d0, two ? &dn : nullptr, pj.getDouble("t0"), pj.getDouble("t1")), -1, -1, 0});
                }
            s.panels.push_back(std::move(p));
        }
}

void Scope::Impl::layout() {
    double fixedH = TOP + BOTTOM - (panels.empty() ? 0 : GAP), weights = 0;
    int last = -1;
    for (const Panel& p : panels) {
        fixedH += GAP + (p.digital ? static_cast<double>(p.rows.size()) * ROW + 10 : 0) + (p.rec != last ? BAND : 0);
        last = p.rec;
        if (!p.digital) weights += p.weight > 0 ? p.weight : 1;
    }
    // the panels share the height there is, whatever it is, each by its
    // weight; only when one would be lower than MIN does the page scroll
    constexpr double MIN = 60;
    const double each = weights > 0 ? (Hc - fixedH) / weights : 0;
    double y = TOP;
    last = -1;
    for (Record& r : records) r.bandY = NaN;
    for (Panel& p : panels) {
        Record& r = records[static_cast<std::size_t>(p.rec)];
        if (p.rec != last) { r.bandY = y; y += BAND; last = p.rec; }
        p.y = y;
        p.h = !p.digital ? std::max(MIN, std::floor(each * (p.weight > 0 ? p.weight : 1))) : static_cast<double>(p.rows.size()) * ROW + 10;
        r.bottom = p.y + p.h;
        y += p.h + GAP;
    }
    H = std::max(Hc, y - GAP + BOTTOM);
    x0 = LEFT;
    x1 = W - RIGHT - (legW > 0 ? legW + LPAD : 0);
    lx = x1 + LPAD;
    yAxis = y - GAP;
}

void Scope::Impl::draw(draw::Context& c, const Columns& cols) {
    rgb(c, surface);
    c.rectangle(0, 0, W, H);
    c.fill();
    c.set_font(draw::FontId::Sans);
    const double span = t1 - t0, wpx = x1 - x0;
    // while a run goes the axis counts from the sweep's own instant
    const double base = sweep ? tref : 0;
    const bool clock = !sweep && std::max(std::abs(t0), std::abs(t1)) >= LONG;
    const bool inMs = !clock && span < 2;
    const double per = inMs ? 1e3 : 1;
    const Ticks tk = ticks((t0 - base) * per, (t1 - base) * per, std::max(2.0, std::floor(wpx / (clock ? 140 : 110))));
    std::vector<double> tx;
    for (double v : tk.values) tx.push_back(xOf(base + v / per));

    for (Panel& p : panels) {
        rgb(c, grid);
        c.set_line_width(1);
        for (double x : tx) { c.move_to(std::round(x) + 0.5, p.y); c.line_to(std::round(x) + 0.5, p.y + p.h); }
        c.stroke();
        if (p.digital) drawDigital(c, p); else if (p.pwm) drawPwm(c, p, cols); else drawAnalog(c, p, cols);
        rgb(c, line);
        c.set_line_width(1);
        if (p.pwm) {
            c.rectangle(x0 + 0.5, p.y + 0.5, wpx - 1, p.h - 1);
        } else if (!p.digital) {
            // no box: the scale's line, where there is a scale
            c.move_to(x0 + 0.5, p.y); c.line_to(x0 + 0.5, p.y + p.h);
        }
        c.stroke();
    }
    // the time axis, under the last panel
    if (!panels.empty()) {
        rgb(c, line);
        c.set_line_width(1);
        c.move_to(x0, std::round(yAxis) - 0.5); c.line_to(x1, std::round(yAxis) - 0.5);
        c.stroke();
    }

    // the time axis
    rgb(c, text2);
    for (std::size_t k = 0; k < tk.values.size(); ++k) {
        if (tx[k] < x0 - 1 || tx[k] > x1 + 1) continue;
        const std::string s = clock ? fmtClock(tk.values[k], tk.digits) : fixed(tk.values[k], tk.digits);
        const double half = width(c, s) / 2;
        say(c, s, std::max(tx[k], x0 + half - 2), yAxis + 12, Al::Center);
    }
    say(c, clock ? "h:m:s" : inMs ? "ms" : "s", x0 - 8, yAxis + 12, Al::Right);

    // the trigger: where the sweep is held, and on what
    if (sweep && trig) {
        const double x = std::round(xOf(tref)) + 0.5, y = panels.empty() ? TOP + BAND : panels[0].y;
        rgb(c, accent);
        c.move_to(x - 5, y - 8); c.line_to(x + 5, y - 8); c.line_to(x, y - 1); c.close_path();
        c.fill();
        rgb(c, text2);
        say(c, "T  " + trigBy + " rising", x + 9, y - 6, Al::Left);
    }

    // each record's marks, dashed over its own panels and named above them
    for (std::size_t ri = 0; ri < records.size(); ++ri) {
        Record& rec = records[ri];
        if (std::isnan(rec.bandY)) continue;
        const double top = rec.bandY + BAND;
        if (names) {
            rgb(c, text);
            say(c, fit(c, rec.name, LEFT - 14), 6, rec.bandY + BAND / 2, Al::Left, FONT, true);
        }
        c.save();
        c.set_dash({6, 4}, 0);
        c.set_line_width(1.5);
        rgb(c, text2);
        double rowEnd[2] = {-1e300, -1e300};
        std::vector<Mark> ms = rec.marks;
        std::sort(ms.begin(), ms.end(), [](const Mark& a, const Mark& b) { return a.t < b.t; });
        for (const Mark& m : ms) {
            const double x = xOf(m.t);
            if (x < x0 || x > x1) continue;
            c.move_to(x, top - 3);
            c.line_to(x, rec.bottom);
            c.stroke();
            const double w = width(c, m.label);
            const int row = x >= rowEnd[0] + 8 ? 0 : x >= rowEnd[1] + 8 ? 1 : -1;
            if (row < 0) continue;      // no room for its name: the side has it
            rowEnd[row] = x + 4 + w;
            say(c, m.label, x + 4, rec.bandY + (row == 0 ? 7 : 19), Al::Left);
        }
        c.restore();
    }
}

// what changes as the pointer moves: drawn over the rest, kept
void Scope::Impl::drawOver(draw::Context& c, const Columns& cols) {
    c.set_font(draw::FontId::Sans);
    said = 0;
    // The cursors, each in its colour: its line, its letter on a flag and,
    // beside the flag, its time; where it meets a trace, a dot on the sample
    // it reads (the nearest, as the table of values does). Between two, how
    // far apart they are.
    auto shown = [&](double t) { return !std::isnan(t) && xOf(t) >= x0 && xOf(t) <= x1; };
    auto timeOf = [&](double t) { return std::abs(t) >= LONG ? fmtClock(t, 4) : fixed(t, 4) + " s"; };
    const double flagY = TOP - 10.5;
    auto cursor = [&](double t, const char* name, const RGB& k, int side) {
        if (!shown(t)) return;
        const double x = std::round(xOf(t));
        rgb(c, k);
        c.set_line_width(1);
        c.move_to(x + 0.5, TOP - 4);
        c.line_to(x + 0.5, yAxis);
        c.stroke();
        for (const Panel& p : panels) {
            if (p.digital || p.pwm || !(p.hi > p.lo)) continue;
            // (the value of each, beside its dot, when the page asks for them: with its table of
            // values open they would say it twice. In the axis's own figures, thousands where it counts in thousands)
            const double topv = std::max(std::abs(p.lo), std::abs(p.hi));
            const double div = topv >= 1e7 ? 1e6 : topv >= 1e4 ? 1e3 : 1;
            struct Read { double y; std::string s; RGB k; };
            std::vector<Read> reads;
            for (const Trace& tr : p.traces) {
                if (!cols.has(tr.col)) continue;
                const double rate = cols.rate(tr.col), start = cols.start(tr.col);
                const long i = std::lround((t - start) * rate);
                if (i < 0 || i >= cols.size(tr.col)) continue;
                const double v = cols.data(tr.col)[i] * tr.k;
                if (!(v == v)) continue;
                const double px = xOf(start + static_cast<double>(i) / rate);
                const double py = p.y + p.h - (v - p.lo) / (p.hi - p.lo) * p.h;
                if (py < p.y - 0.5 || py > p.y + p.h + 0.5 || px < x0 - 0.5 || px > x1 + 0.5) continue;
                rgb(c, surface);
                c.begin_new_sub_path();
                c.arc(px, py, 4.5, 0, 2 * M_PI);
                c.fill();
                rgb(c, tr.color);
                c.begin_new_sub_path();
                c.arc(px, py, 3, 0, 2 * M_PI);
                c.fill();
                const double u = v / div, mag = std::abs(u);
                reads.push_back({ py, fixed(u, mag > 0 ? std::clamp(3 - static_cast<int>(std::floor(std::log10(mag))), 0, 3) : 0), tr.color });
            }
            // The values, each at the height of its dot, on the side away from the
            // other cursor; those that would write over one another move apart.
            if (reads.empty() || !read) continue;
            said += static_cast<int>(reads.size());
            std::sort(reads.begin(), reads.end(), [](const Read& a, const Read& b) { return a.y < b.y; });
            const double pitch = 13, top = p.y + 6, low = p.y + p.h - 6;
            for (std::size_t i = 0; i < reads.size(); ++i) reads[i].y = std::max(reads[i].y, i ? reads[i - 1].y + pitch : top);
            for (std::size_t i = reads.size(); i-- > 0;) reads[i].y = std::min(reads[i].y, i + 1 < reads.size() ? reads[i + 1].y - pitch : low);
            double wide = 0;
            for (const Read& r : reads) wide = std::max(wide, width(c, r.s, 10));
            bool right = side >= 0;
            if (right ? x + 9 + wide + 3 > x1 : x - 9 - wide - 3 < x0) right = !right;
            for (const Read& r : reads) {
                const double w = width(c, r.s, 10);
                rgb(c, surface, 0.86);
                c.rectangle(right ? x + 6 : x - 6 - w - 6, r.y - 6.5, w + 6, 13);
                c.fill();
                rgb(c, r.k);
                say(c, r.s, right ? x + 9 : x - 9, r.y, right ? Al::Left : Al::Right, 10, true);
            }
        }
        rgb(c, k);
        c.rectangle(x - 7, TOP - 18, 15, 14);
        c.fill();
        rgb(c, surface);
        say(c, name, x + 0.5, flagY, Al::Center, 10, true);
        // its time: on the side away from the other cursor, where it fits
        const std::string at = timeOf(t);
        const double w = width(c, at, 10);
        rgb(c, k);
        auto put = [&](bool right) {
            if (right ? x + 13 + w > W - 2 : x - 12 - w < 2) return false;
            say(c, at, right ? x + 13 : x - 12, flagY, right ? Al::Left : Al::Right, 10);
            return true;
        };
        if (side < 0) put(false);
        else if (side > 0) put(true);
        else if (!put(true)) put(false);
    };
    // the stretch from one cursor to the other, a shade lighter than a mark: what the table measures
    if (!std::isnan(A) && !std::isnan(B) && A != B) {
        const double xa = std::clamp(xOf(std::min(A, B)), x0, x1), xb = std::clamp(xOf(std::max(A, B)), x0, x1);
        if (xb > xa) {
            rgb(c, text, 0.045);
            for (const Panel& p : panels) c.rectangle(xa, p.y, xb - xa, p.h);
            c.fill();
        }
    }
    const bool both = shown(A) && shown(B);
    if (both) {     // how far apart, on a line from one flag to the other, when there is room for it
        const double xa = std::round(xOf(std::min(A, B))), xb = std::round(xOf(std::max(A, B)));
        const double ms = std::abs(B - A) * 1e3;
        const int dec = ms > 0 ? std::clamp(3 - static_cast<int>(std::floor(std::log10(ms))), 0, 4) : 0;
        const std::string far = fixed(ms, dec) + " ms";
        const double w = width(c, far, 10);
        if (xb - xa >= w + 44) {
            rgb(c, text2);
            c.set_line_width(1);
            const double y = std::round(flagY) + 0.5, m = (xa + xb) / 2;
            c.move_to(xa + 12, y); c.line_to(m - w / 2 - 6, y);
            c.move_to(m + w / 2 + 6, y); c.line_to(xb - 11, y);
            c.stroke();
            say(c, far, m, flagY, Al::Center, 10);
        }
    }
    // the earlier of two says its time at its left, the later at its right: the room between is the distance's
    cursor(A, "A", cursorA, both ? (A <= B ? -1 : 1) : 0);
    cursor(B, "B", cursorB, both ? (B < A ? -1 : 1) : 0);
    if (!std::isnan(hover)) {
        const double x = xOf(hover);
        if (x >= x0 && x <= x1) {
            rgb(c, text2, 0.7);
            c.set_line_width(1);
            c.move_to(std::round(x) + 0.5, TOP + BAND);
            c.line_to(std::round(x) + 0.5, yAxis);
            c.stroke();
        }
    }
    if (!std::isnan(bandA)) {
        const double xa = std::min(bandA, bandB), xb = std::max(bandA, bandB);
        rgb(c, accent, 0.15);
        if (std::isnan(boxA)) {
            c.rectangle(xa, TOP + BAND, xb - xa, yAxis - TOP - BAND);
            c.fill();
        } else {
            // the time is every panel's, the scale only its own
            const double ya = std::min(boxA, boxB), yb = std::max(boxA, boxB);
            c.rectangle(xa, ya, xb - xa, yb - ya);
            c.fill();
            rgb(c, accent);
            c.set_line_width(1);
            c.rectangle(std::round(xa) + 0.5, std::round(ya) + 0.5, xb - xa, yb - ya);
            c.stroke();
        }
    }
}

// A trace as upright bars, one a pixel column from x0: top and bot, the
// least and the greatest of each (device rows up and down; NaN, none), made
// as thick as a stroked line.
void Scope::Impl::drawBars(draw::Context& c, const std::vector<double>& top, const std::vector<double>& bot) {
    const double hw = 0.625, step = 1.0 / dpr;
    std::vector<double> T(top), B(bot);
    for (std::size_t k = 0; k < top.size(); ++k) {
        if (std::isnan(top[k])) continue;
        double slope = 0, upper = top[k], lower = bot[k];
        for (const std::size_t q : {k - 1, k + 1}) {
            if (q >= top.size() || std::isnan(top[q])) continue;
            if (bot[q] < top[k]) T[k] = std::min(T[k], (top[k] + bot[q]) / 2);
            if (top[q] > bot[k]) B[k] = std::max(B[k], (bot[k] + top[q]) / 2);
            upper = std::min(upper, top[q]);
            lower = std::max(lower, bot[q]);
            slope = std::max(slope, std::abs((top[q] + bot[q]) - (top[k] + bot[k])) / 2 / step);
        }
        const double t = hw * std::sqrt(1 + slope * slope);
        // (never past what the trace reaches there: a pulse's edge
        // does not make its top higher)
        T[k] = std::max(T[k] - t, upper - hw);
        B[k] = std::min(B[k] + t, lower + hw);
    }
    c.fill_bars(x0, step, T, B);
}

void Scope::Impl::drawAnalog(draw::Context& c, Panel& p, const Columns& cols) {
    const double wpx = x1 - x0;
    double lo, hi;
    if (p.held) {
        lo = p.lo; hi = p.hi;
    } else if (autoY) {
        double a = 1e300, b = -1e300;
        for (const Trace& tr : p.traces) {
            if (!cols.has(tr.col)) continue;
            float e[2];
            cols.envelope(tr.col, t0, t1, 1, e);
            const double k = tr.k;
            if (e[0] != e[0]) continue;
            a = std::min({a, e[0] * k, e[1] * k});
            b = std::max({b, e[0] * k, e[1] * k});
        }
        aired(a, b, lo, hi);
    } else if (p.hasYlim) {
        lo = p.ylim[0]; hi = p.ylim[1];
    } else if (p.live) {
        double a = 1e300, b = -1e300;
        for (const Trace& tr : p.traces) {
            double l, h;
            if (!cols.has(tr.col) || !cols.live(tr.col, l, h) || !(h >= l)) continue;
            a = std::min({a, l * tr.k, h * tr.k});
            b = std::max({b, l * tr.k, h * tr.k});
        }
        aired(a, b, lo, hi);
    } else {
        lo = p.full[0]; hi = p.full[1];
    }
    p.lo = lo;
    p.hi = hi;
    auto yOf = [&](double v) { return p.y + p.h - (v - lo) / (hi - lo) * p.h; };
    // closer ticks while fewer than three can be named (a low panel, or
    // limits just past a round number) and there is room for the names
    Ticks yt = ticks(lo, hi, std::max(2.0, std::floor(p.h / 34)));
    for (double about = std::max(2.0, std::floor(p.h / 34)) + 1; about <= p.h / 9; about += 1) {
        int named = 0;
        for (double v : yt.values) { const double y = yOf(v); if (y >= p.y + 5 && y <= p.y + p.h - 5) ++named; }
        if (named >= 3) break;
        const Ticks finer = ticks(lo, hi, about);
        if (finer.step / (hi - lo) * p.h < 14) break;
        yt = finer;
    }
    rgb(c, grid);
    c.set_line_width(1);
    for (double v : yt.values) {
        const double y = std::round(yOf(v)) + 0.5;
        if (y < p.y + 2 || y > p.y + p.h - 2) continue;
        c.move_to(x0, y);
        c.line_to(x1, y);
    }
    c.stroke();
    // zero, where the panel shows it: the line the signal swings about
    if (lo < 0 && hi > 0) {
        rgb(c, line);
        c.move_to(x0, std::round(yOf(0)) + 0.5);
        c.line_to(x1, std::round(yOf(0)) + 0.5);
        c.stroke();
    }
    // in full under ten thousand; on an axis that reaches it, in thousands or millions
    const double topv = std::max(std::abs(lo), std::abs(hi));
    const double div = topv >= 1e7 ? 1e6 : topv >= 1e4 ? 1e3 : 1;
    const std::string prefix = div == 1e6 ? "M" : div == 1e3 ? "k" : "";
    // a unit without a prefix takes it (V in thousands is kV, as a record in kV
    // reads); any other keeps it and the numbers carry it (150k)
    static const char* const BASE[] = {"V", "A", "W", "VA", "var", "VAr", "ohm", "\u03a9"};
    bool prefixed = false;
    for (const char* u : BASE) prefixed = prefixed || (!prefix.empty() && p.title == u);
    const std::string unitText = prefixed ? prefix + p.title : p.title;
    const std::string suffix = prefixed ? "" : prefix;
    // the unit heads the scale's numbers; a number where it goes gives way
    const double unitY = p.y + 7;
    const bool unit = !p.title.empty();
    if (unit) { rgb(c, text2); say(c, unitText, x0 - 8, unitY, Al::Right); }
    rgb(c, text2);
    const int dec = std::max(0, yt.digits + (div == 1 ? 0 : static_cast<int>(std::lround(std::log10(div)))) -
                                    (div == 1 ? 0 : std::max(0, static_cast<int>(std::floor(std::log10(yt.step) + 1e-9)))));
    for (double v : yt.values) {
        const double y = yOf(v);
        if (y < p.y + 5 || y > p.y + p.h - 5) continue;
        std::string s;
        if (topv != 0 && topv < 1e-3) s = v == 0 ? "0" : expo1(v);
        else if (v == 0) s = "0";
        else s = fixed(v / div, div == 1 ? yt.digits : std::min(dec, 3)) + suffix;
        if (unit && std::abs(y - unitY) < 13) continue;
        say(c, s, x0 - 8, y, Al::Right);
    }

    c.save();
    c.rectangle(x0, p.y, wpx, p.h);
    c.clip();
    c.set_line_join(draw::Join::Round);
    c.set_line_cap(draw::Cap::Round);
    const int ncol = std::max(1, static_cast<int>(std::lround(wpx * dpr)));
    std::vector<float> env;
    for (const Trace& tr : p.traces) {
        if (!cols.has(tr.col)) continue;
        const double rate = cols.rate(tr.col), start = cols.start(tr.col);
        const int size = cols.size(tr.col);
        const double kf = tr.k;
        rgb(c, tr.color);
        const double inView = (t1 - t0) * rate;
        if (inView > 2 * ncol) {
            // more samples than columns: the least and the greatest of each,
            // as an upright bar a pixel column wide; a bar reaches half way to
            // a neighbour it does not meet, and is a line's 1.25 px thicker
            // (more as the trace slants, as a stroked line is)
            env.resize(2 * static_cast<std::size_t>(ncol));
            cols.envelope(tr.col, t0, t1, ncol, env.data());
            std::vector<double> top(static_cast<std::size_t>(ncol)), bot(static_cast<std::size_t>(ncol));
            for (int k = 0; k < ncol; ++k) {
                const float a = env[2 * static_cast<std::size_t>(k)], b = env[2 * static_cast<std::size_t>(k) + 1];
                if (a != a) { top[static_cast<std::size_t>(k)] = bot[static_cast<std::size_t>(k)] = NaN; continue; }
                const double ya = yOf(a * kf), yb = yOf(b * kf);
                top[static_cast<std::size_t>(k)] = std::min(ya, yb);
                bot[static_cast<std::size_t>(k)] = std::max(ya, yb);
            }
            drawBars(c, top, bot);
        } else {
            const long i0 = std::max(0L, static_cast<long>(std::floor((t0 - start) * rate)) - 1);
            const long i1 = std::min(static_cast<long>(size), static_cast<long>(std::ceil((t1 - start) * rate)) + 2);
            if (i1 > i0) {
                const double* d = cols.data(tr.col);
                c.set_line_width(1.75);
                c.set_line_join(draw::Join::Round);
                c.set_line_cap(draw::Cap::Round);
                bool pen = false;      // (up where a sample is not there: NaN)
                for (long i = i0; i < i1; ++i) {
                    if (!(d[i] == d[i])) { pen = false; continue; }
                    const double px = xOf(start + static_cast<double>(i) / rate), py = yOf(d[i] * kf);
                    if (!pen) c.move_to(px, py); else c.line_to(px, py);
                    pen = true;
                }
                c.stroke();
                if (wpx / inView >= 9) {   // the samples themselves, when there is room for them
                    for (long i = i0; i < i1; ++i) {
                        if (!(d[i] == d[i])) continue;
                        c.begin_new_sub_path();
                        c.arc(xOf(start + static_cast<double>(i) / rate), yOf(d[i] * kf), 2.5, 0, 2 * M_PI);
                    }
                    c.fill();
                }
            }
        }
    }
    c.restore();

    if (p.held) {       // not the scale the signals ask for: said, so no height is misread
        const char* s = "scale set by hand";
        const double w = width(c, s, 10);
        rgb(c, accent, 0.14);
        c.rectangle(x1 - w - 18, p.y + p.h - 21, w + 12, 16);
        c.fill();
        rgb(c, text);
        say(c, s, x1 - w - 12, p.y + p.h - 13, Al::Left, 10);
    }

    // the legend, in the column on the right: the axis's name, then a line a
    // trace, a stroke of its colour and its name; as many as the panel holds
    double ly = p.y + 9;
    const double lend = p.y + p.h - 4;
    if (!p.name.empty() && legW > 0 && ly < lend) {
        rgb(c, text2);
        say(c, fit(c, p.name, legW), lx, ly, Al::Left);
        ly += LROW;
    }
    std::vector<const Trace*> named;     // (a trace with no name has none to give)
    for (const Trace& tr : p.traces) if (!tr.name.empty()) named.push_back(&tr);
    if (legW <= 0) named.clear();
    for (std::size_t k = 0; k < named.size(); ++k) {
        const Trace& tr = *named[k];
        if (ly > lend || (ly + LROW > lend && k + 1 < named.size())) {
            rgb(c, text2);
            say(c, "+" + std::to_string(named.size() - k) + " more", lx + 19, ly > lend ? ly - LROW : ly, Al::Left);
            break;
        }
        rgb(c, tr.color);
        c.set_line_width(2);
        c.move_to(lx, ly);
        c.line_to(lx + 14, ly);
        c.stroke();
        rgb(c, text);
        say(c, fit(c, tr.name, legW - 19), lx + 19, ly, Al::Left);
        ly += LROW;
    }
}

void Scope::Impl::drawDigital(draw::Context& c, Panel& p) {
    const double nameW = LEFT - (p.h > 60 && !p.title.empty() ? 30 : 14);   // the title's column kept free
    for (std::size_t k = 0; k < p.rows.size(); ++k) {
        const Row& row = p.rows[k];
        const double y = p.y + 5 + static_cast<double>(k) * ROW + ROW / 2;
        rgb(c, text2);
        say(c, fit(c, row.name, nameW), x0 - 8, y, Al::Right);
        rgb(c, grid);
        c.set_line_width(1);
        c.move_to(x0, std::round(y) + 4.5);
        c.line_to(x1, std::round(y) + 4.5);
        c.stroke();
        if (!row.has) continue;
        // a bar while the digital is 1; every other row in a second colour,
        // so a bar is followed to its name
        rgb(c, k % 2 ? digital2 : digital);
        auto bar = [&](double a, double b) {
            double xa = std::max(x0, xOf(std::max(a, t0)));
            const double xb = std::min(x1, xOf(std::min(b, t1)));
            if (xb < x0 || xa > x1 || b < t0 || a > t1) return;
            const double w = std::max(2.0, xb - xa), r = std::min(2.0, w / 2), yy = y - 5, hh = 9;
            xa = std::min(xa, x1 - w);
            c.begin_new_sub_path();
            c.arc(xa + w - r, yy + r, r, -M_PI / 2, 0);
            c.arc(xa + w - r, yy + hh - r, r, 0, M_PI / 2);
            c.arc(xa + r, yy + hh - r, r, M_PI / 2, M_PI);
            c.arc(xa + r, yy + r, r, M_PI, 3 * M_PI / 2);
            c.close_path();
            c.fill();
        };
        // (bars less than half a pixel apart are drawn as one)
        const double apart = 0.5 / dpr * (t1 - t0) / (x1 - x0);
        int s = row.initial;
        double from = -1e300, a = 0, b = NaN;       // a..b: the bar not drawn yet
        auto add = [&](double f, double t) {
            if (f - b < apart) { b = t; return; }
            if (!std::isnan(b)) bar(a, b);
            a = f;
            b = t;
        };
        for (const auto& [tt, v] : row.tr) {
            if (s && !v) add(from, tt);
            if (!s && v) from = tt;
            s = v;
        }
        if (s) add(from, 1e300);
        if (!std::isnan(b)) bar(a, b);
    }
    c.save();
    c.translate(12, p.y + p.h / 2);
    c.rotate(-M_PI / 2);
    rgb(c, text2);
    if (p.h > 60) say(c, p.title, 0, 0, Al::Center);
    c.restore();
}

// A converter's legs. Far: each one's duty, one curve over the switching
// period about each instant, which is what modulates it; a gap where it is
// blocked. Near, when a period has room: the legs one above the other, each
// its wave -- high while the upper switch is closed, low while the lower is,
// in the middle while neither is.
void Scope::Impl::drawPwm(draw::Context& c, Panel& p, const Columns& cols) {
    for (PwmLeg& l : p.legs) {
        if (l.up < 0) continue;
        l.leg = {};
        if (!cols.has(l.up) || cols.size(l.up) < 2) continue;
        // the window, and what the averages at its ends reach
        const double rate = cols.rate(l.up), start = cols.start(l.up), far = 3 * l.period;
        const long n = cols.size(l.up), i0 = std::clamp(static_cast<long>(std::floor((t0 - far - start) * rate)), 0L, n),
                   i1 = std::clamp(static_cast<long>(std::ceil((t1 + far - start) * rate)) + 1, i0, n);
        if (i1 - i0 < 2) continue;
        const double a = start + static_cast<double>(i0) / rate, b = start + static_cast<double>(i1 - 1) / rate;
        int u0 = 0, d0 = 0;
        measure::Transitions up, dn;
        if (!measure::edgesOf(cols.data(l.up) + i0, static_cast<std::size_t>(i1 - i0), a, 1 / rate, u0, up)) continue;
        const bool two = l.dn >= 0 && cols.has(l.dn) && cols.size(l.dn) >= i1 &&
                         measure::edgesOf(cols.data(l.dn) + i0, static_cast<std::size_t>(i1 - i0), a, 1 / rate, d0, dn);
        l.leg = measure::Leg(u0, up, d0, two ? &dn : nullptr, a, b, l.period);
    }
    const double wpx = x1 - x0, perPx = (t1 - t0) / wpx;
    double T = 0;
    for (const PwmLeg& l : p.legs) if (l.leg.period() > 0) T = T > 0 ? std::min(T, l.leg.period()) : l.leg.period();
    const bool near = T > 14 * perPx;
    auto title = [&](const std::string& s) {
        c.save();
        c.translate(12, p.y + p.h / 2);
        c.rotate(-M_PI / 2);
        rgb(c, text2);
        say(c, s, 0, 0, Al::Center);
        c.restore();
    };
    p.lo = -0.08;
    p.hi = near ? 1.08 : 1.2;       // (room above 1 for the names)
    const std::string of = p.title.empty() ? "" : p.title + " ";
    if (near) {
        title(of + "switching");
        const double lane = p.h / static_cast<double>(std::max<std::size_t>(1, p.legs.size()));
        for (std::size_t k = 0; k < p.legs.size(); ++k) {
            const PwmLeg& l = p.legs[k];
            const double top = p.y + lane * static_cast<double>(k), hi = top + lane * 0.2, lo = top + lane * 0.8, mid_ = (hi + lo) / 2;
            if (k) {
                rgb(c, grid);
                c.set_line_width(1);
                c.move_to(x0, std::round(top) + 0.5);
                c.line_to(x1, std::round(top) + 0.5);
                c.stroke();
            }
            rgb(c, text2);
            say(c, fit(c, l.name, LEFT - 30), x0 - 8, mid_, Al::Right);
            const auto& ch = l.leg.changes();
            auto it = std::upper_bound(ch.begin(), ch.end(), t0, [](double t, const measure::Leg::Change& q) { return t < q.t; });
            // the stretches in view; two closed for as long as it takes one
            // to hand over to the other (a step or two) is that, not a short
            struct Part { double a, b; measure::Leg::State s; };
            std::vector<Part> parts;
            measure::Leg::State s = it == ch.begin() ? l.leg.initial() : (it - 1)->s;
            double a = it == ch.begin() ? -1e300 : (it - 1)->t;
            const double brief = std::max(2.5 * p.dt, T / 100);
            for (;; ++it) {
                const double b = it == ch.end() ? 1e300 : it->t;
                if (s == measure::Leg::Both && b - a <= brief && it != ch.end()) s = it->s;
                if (!parts.empty() && parts.back().s == s) parts.back().b = b;
                else parts.push_back({a, b, s});
                if (it == ch.end() || b > t1) break;
                a = b;
                s = it->s;
            }
            auto X = [&](double t) { return std::clamp(xOf(std::clamp(t, t0 - (t1 - t0), t1 + (t1 - t0))), x0 - 4, x1 + 4); };
            auto Y = [&](measure::Leg::State q) { return q == measure::Leg::Up ? hi : q == measure::Leg::Dn ? lo : mid_; };
            c.save();
            c.rectangle(x0, top, wpx, lane);
            c.clip();
            rgb(c, l.color, 0.16);
            for (const Part& q : parts)
                if (q.s == measure::Leg::Up) { c.rectangle(X(q.a), hi, X(q.b) - X(q.a), lo - hi); c.fill(); }
            rgb(c, RGB{0.82, 0.12, 0.12}, 0.85);
            for (const Part& q : parts)
                if (q.s == measure::Leg::Both) { c.rectangle(X(q.a), hi, std::max(2.0, X(q.b) - X(q.a)), lo - hi); c.fill(); }
            rgb(c, l.color);
            c.set_line_width(1.5);
            c.set_line_join(draw::Join::Miter);
            bool pen = false;
            for (const Part& q : parts) {
                if (pen) c.line_to(X(q.a), Y(q.s)); else c.move_to(X(q.a), Y(q.s));
                c.line_to(X(q.b), Y(q.s));
                pen = true;
            }
            c.stroke();
            c.restore();
        }
        return;
    }
    title(of + "duty");
    auto yOf = [&](double v) { return p.y + p.h - (v - p.lo) / (p.hi - p.lo) * p.h; };
    for (double v : {0.0, 0.5, 1.0}) {
        const double y = std::round(yOf(v)) + 0.5;
        rgb(c, grid);
        c.set_line_width(1);
        c.move_to(x0, y);
        c.line_to(x1, y);
        c.stroke();
        rgb(c, text2);
        say(c, v == 0.5 ? "0.5" : fixed(v, 0), x0 - 8, y, Al::Right);
    }
    c.save();
    c.rectangle(x0, p.y, wpx, p.h);
    c.clip();
    c.set_line_width(1.75);
    c.set_line_join(draw::Join::Round);
    c.set_line_cap(draw::Cap::Round);
    for (const PwmLeg& l : p.legs) {
        // twice a period; when that is closer than the pixels, the least and
        // the greatest of each column, as the traces of samples are
        if (!(l.leg.period() > 0)) continue;
        rgb(c, l.color);
        const double col = perPx / dpr;
        if (l.leg.period() / 2 < col) {
            const std::size_t n = static_cast<std::size_t>(std::max(1.0, std::round(wpx * dpr)));
            std::vector<double> top(n, NaN), bot(n, NaN);
            for (std::size_t k = 0; k < n; ++k)
                for (const double at : {0.25, 0.75}) {
                    const double d = l.leg.duty(t0 + (static_cast<double>(k) + at) * col);
                    if (std::isnan(d)) continue;
                    const double y = yOf(d);
                    top[k] = std::isnan(top[k]) ? y : std::min(top[k], y);
                    bot[k] = std::isnan(bot[k]) ? y : std::max(bot[k], y);
                }
            drawBars(c, top, bot);
            continue;
        }
        const double step = l.leg.period() / 2;
        bool pen = false;
        for (double k = std::floor(t0 / step), end = std::ceil(t1 / step); k <= end; k += 1) {
            const double d = l.leg.duty(k * step);
            if (std::isnan(d)) { pen = false; continue; }
            const double x = xOf(k * step), y = yOf(d);
            if (pen) c.line_to(x, y); else c.move_to(x, y);
            pen = true;
        }
        c.stroke();
    }
    c.restore();
    double lx = x0 + 10;
    for (const PwmLeg& l : p.legs) {
        const double w = width(c, l.name);
        if (lx + 18 + w > x1 - 6) break;
        rgb(c, surface, 0.8);
        c.rectangle(lx - 3, p.y + 4, w + 24, 16);
        c.fill();
        rgb(c, l.color);
        c.set_line_width(2);
        c.move_to(lx, p.y + 12);
        c.line_to(lx + 13, p.y + 12);
        c.stroke();
        rgb(c, text);
        say(c, l.name, lx + 18, p.y + 12, Al::Left);
        lx += w + 36;
    }
}

bool Scope::leg(int panel, int leg, double t, double out[3]) const {
    if (panel < 0 || panel >= static_cast<int>(p_->panels.size())) return false;
    const auto& legs = p_->panels[static_cast<std::size_t>(panel)].legs;
    if (leg < 0 || leg >= static_cast<int>(legs.size())) return false;
    const measure::Leg& l = legs[static_cast<std::size_t>(leg)].leg;
    out[0] = l.duty(t);
    out[1] = l.frequency(t);
    out[2] = l.at(t);
    return true;
}

bool Scope::frame(const std::string& text, const Columns& cols, const draw::Fonts& fonts) {
    try {
        const Json j = Json::parseObject(text);
        Impl& s = *p_;
        s.fonts = &fonts;
        s.W = std::max(50.0, j.getDouble("W", 800));
        s.Hc = std::max(50.0, j.getDouble("H", 600));
        s.dpr = std::clamp(j.getDouble("dpr", 1), 0.5, 4.0);
        const std::vector<double> v = j.getDoubleArray("view");
        if (v.size() == 2 && v[1] > v[0]) { s.t0 = v[0]; s.t1 = v[1]; }
        auto opt = [&](const char* k) { const Json* x = j.getValue(k); return x && !x->isObject() && !x->isArray() ? x->asDouble(NaN) : NaN; };
        s.A = opt("A");
        s.B = opt("B");
        s.hover = opt("hover");
        const std::vector<double> band = j.getDoubleArray("band");
        s.bandA = band.size() >= 2 ? band[0] : NaN;
        s.bandB = band.size() >= 2 ? band[1] : NaN;
        s.boxA = band.size() == 4 ? band[2] : NaN;
        s.boxB = band.size() == 4 ? band[3] : NaN;
        std::string held;       // the panels whose scale was set by hand: [panel, lo, hi], ...
        for (Panel& p : s.panels) p.held = false;
        if (const Json* hs = j.getValue("held"); hs && hs->isArray())
            for (const Json& e : hs->arrayItems()) {
                if (!e.isArray() || e.arrayItems().size() != 3) continue;
                const double k = e.arrayItems()[0].asDouble(-1), lo = e.arrayItems()[1].asDouble(), hi = e.arrayItems()[2].asDouble();
                if (!(k >= 0 && k < static_cast<double>(s.panels.size()) && hi > lo)) continue;
                Panel& p = s.panels[static_cast<std::size_t>(k)];
                p.held = true;
                p.lo = lo;
                p.hi = hi;
                held += e.dump();
            }
        s.autoY = j.getBool("autoY");
        s.read = j.getBool("read");
        s.sweep = false;
        if (const Json* sw = j.getValue("sweep"); sw && sw->isObject()) {
            s.sweep = true;
            s.tref = sw->getDouble("tref");
            s.trig = sw->getBool("trig");
            s.trigBy = sw->getString("by");
        }
        const draw::Font& f = *fonts.sans;
        s.mid = (f.ascent() + f.descent()) / 2.0 / f.unitsPerEm();
        if (s.legGen != s.sceneGen) {   // the names' column: as wide as the longest name it holds
            s.legGen = s.sceneGen;
            draw::Context m(draw::Format::Png, 1, 1, fonts);
            m.set_font(draw::FontId::Sans);
            double w = 0;
            for (const Panel& p : s.panels) {
                if (p.pwm) continue;
                for (const Trace& t : p.traces) if (!t.name.empty()) w = std::max(w, 19 + s.width(m, t.name));
                if (!p.digital && !p.name.empty()) w = std::max(w, s.width(m, p.name));
            }
            s.legW = std::min(std::ceil(w), LEGW);
        }
        s.layout();
        w_ = static_cast<int>(std::lround(s.W * s.dpr));
        h_ = static_cast<int>(std::lround(s.H * s.dpr));
        // the panels, their traces and marks are drawn again only when what
        // they show changed; the cursors and the pointer, every frame
        char key[512];
        std::snprintf(key, sizeof key, "%lu %lu %d %d %.17g %.17g %.17g %d %d %d %.17g %s", s.sceneGen, cols.revision(), w_, h_, s.dpr,
                      s.t0, s.t1, s.autoY, s.sweep, s.trig, s.tref, s.trigBy.c_str());
        const std::string whole = key + held;
        if (baseKey_ != whole || base_.size() != static_cast<std::size_t>(w_) * h_ * 4) {
            draw::Context c(draw::Format::Png, w_, h_, fonts);
            c.scale(s.dpr, s.dpr);
            s.draw(c, cols);
            c.rgba(base_);
            baseKey_ = whole;
        }
        px_ = base_;
        draw::Context over(draw::Format::Png, w_, h_, fonts);
        over.scale(s.dpr, s.dpr);
        s.drawOver(over, cols);
        over.rgba(px_, true);
        // where things are, for the page to point at them
        char b[200];
        std::snprintf(b, sizeof b, "{\"W\":%.6g,\"H\":%.6g,\"x0\":%.6g,\"x1\":%.6g,\"yAxis\":%.6g,\"read\":%d,\"panels\":[", s.W, s.H, s.x0, s.x1, s.yAxis, s.said);
        geo_ = b;
        for (std::size_t i = 0; i < s.panels.size(); ++i) {
            const Panel& p = s.panels[i];
            std::snprintf(b, sizeof b, "%s{\"y\":%.6g,\"h\":%.6g,\"lo\":%.17g,\"hi\":%.17g}", i ? "," : "", p.y, p.h,
                          std::isfinite(p.lo) ? p.lo : 0.0, std::isfinite(p.hi) ? p.hi : 0.0);
            geo_ += b;
        }
        geo_ += "],\"records\":[";
        for (std::size_t i = 0; i < s.records.size(); ++i) {
            const Record& r = s.records[i];
            if (std::isnan(r.bandY)) std::snprintf(b, sizeof b, "%snull", i ? "," : "");
            else std::snprintf(b, sizeof b, "%s{\"bandY\":%.6g,\"bottom\":%.6g}", i ? "," : "", r.bandY, r.bottom);
            geo_ += b;
        }
        geo_ += "]}";
        err_.clear();
        return true;
    } catch (const std::exception& ex) {
        err_ = ex.what();
        return false;
    }
}

}  // namespace view
