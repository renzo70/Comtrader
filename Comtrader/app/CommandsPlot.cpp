#include "app/Commands.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/Frequency.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "measure/Measure.hpp"
#include "store/Store.hpp"

#include "draw/Canvas.hpp"
// the fonts compiled into the binary: no system font is consulted, so a
// figure is the same on every machine
#include "draw/Embedded.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;

namespace {

// ISO 80000 style y-axis label "Quantity/unit". Map the common electrical
// units to their quantity symbol; an unknown unit is shown on its own.
std::string axisLabelForUnit(const std::string& unit) {
    if (unit.empty()) return "";
    static const std::map<std::string, std::string> kQuantity = {
        {"V", "U"}, {"kV", "U"}, {"mV", "U"}, {"MV", "U"},
        {"A", "I"}, {"kA", "I"}, {"mA", "I"},
        {"W", "P"}, {"kW", "P"}, {"MW", "P"},
        {"var", "Q"}, {"kvar", "Q"}, {"Mvar", "Q"},
        {"VA", "S"}, {"kVA", "S"}, {"MVA", "S"},
        {"Hz", "f"},
    };
    const auto it = kQuantity.find(unit);
    return it == kQuantity.end() ? unit : it->second + "/" + unit;
}

struct RGB { double r, g, b; };
const std::vector<RGB> kPalette = {
    {0.85, 0.10, 0.10}, {0.10, 0.45, 0.85}, {0.10, 0.65, 0.25}, {0.90, 0.55, 0.00},
    {0.55, 0.20, 0.70}, {0.10, 0.65, 0.70}, {0.60, 0.40, 0.10}, {0.80, 0.30, 0.55}};

// Resolve a color string: hex (#rgb / #rrggbb), single-letter or named, else fallback.
RGB parseColor(const std::string& s, RGB fallback) {
    if (s.empty()) return fallback;
    if (s[0] == '#') {
        std::string h = s.substr(1);
        if (h.size() == 3) h = {h[0], h[0], h[1], h[1], h[2], h[2]};
        if (h.size() == 6) {
            auto hx = [&](int i) { return std::stoi(h.substr(i, 2), nullptr, 16) / 255.0; };
            return {hx(0), hx(2), hx(4)};
        }
        return fallback;
    }
    static const std::map<std::string, RGB> named = {
        {"r", {0.85, 0.1, 0.1}}, {"red", {0.85, 0.1, 0.1}},
        {"g", {0.1, 0.65, 0.25}}, {"green", {0.1, 0.65, 0.25}},
        {"b", {0.1, 0.45, 0.85}}, {"blue", {0.1, 0.45, 0.85}},
        {"c", {0.1, 0.65, 0.7}}, {"cyan", {0.1, 0.65, 0.7}},
        {"m", {0.8, 0.3, 0.55}}, {"magenta", {0.8, 0.3, 0.55}},
        {"y", {0.9, 0.75, 0.0}}, {"yellow", {0.9, 0.75, 0.0}},
        {"k", {0.1, 0.1, 0.1}}, {"black", {0.1, 0.1, 0.1}},
        {"orange", {0.9, 0.55, 0.0}}, {"purple", {0.55, 0.2, 0.7}}, {"gray", {0.5, 0.5, 0.5}}};
    std::string low = s;
    std::transform(low.begin(), low.end(), low.begin(), ::tolower);
    if (auto it = named.find(low); it != named.end()) return it->second;
    return fallback;
}

std::vector<double> niceTicks(double lo, double hi, int target) {
    std::vector<double> ticks;
    if (!(hi > lo) || target < 1) { ticks.push_back(lo); return ticks; }
    const double raw = (hi - lo) / target;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double norm = raw / mag;
    const double step = (norm < 1.5 ? 1 : norm < 3 ? 2 : norm < 7 ? 5 : 10) * mag;
    for (double v = std::ceil(lo / step) * step; v <= hi + step * 1e-6; v += step) ticks.push_back(v);
    return ticks;
}

std::string fmtNumber(double v) {
    char b[40];
    std::snprintf(b, sizeof(b), "%.17g", v);
    return b;
}

// "" or auto: 0; full: infinity; 20000, 20k, 1.5M (Hz may follow)
double parseRate(const std::string& s) {
    if (s.empty() || s == "auto") return 0.0;
    if (s == "full") return std::numeric_limits<double>::infinity();
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (*end == 'k') { v *= 1e3; ++end; }
    else if (*end == 'M') { v *= 1e6; ++end; }
    if (end == s.c_str() || (*end != '\0' && std::string(end) != "Hz") || !(v > 0.0) || !std::isfinite(v))
        throw std::runtime_error("--rate " + s + ": points per second (20000, 20k), auto or full");
    return v;
}

std::string fmtTick(double v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.4g", std::abs(v) < 1e-12 ? 0.0 : v);
    return b;
}

// A resolved analog/derived trace (col.start already in project time).
struct LTrace { std::string label; RGB color; double width; std::string dash; store::Column col; std::size_t i0 = 0, i1 = 0;
                // marker: "" (a line) | circle | cross | plus -- the trace as spaced symbols instead of a line,
                // one every marker_step seconds, the first at marker_phase of a step from the left edge
                std::string marker; double marker_step = 0.0, marker_phase = 0.0;
                bool right = false;  // read on the axis's right-hand scale
                // "x": {"column": CH}: the abscissa of each sample is the value of the
                // column CH of the same record (a frequency, a distance), not time
                std::vector<double> xv;
              };
// A resolved digital trace (transition times in project time).
struct LDig { std::string label; RGB color; int initial = 0; std::vector<std::pair<double, int>> trans; double d0 = 0, d1 = 0; bool mark = false;
    // which changes it marks: "all" (true), "first" (the first change in the
    // window), "rise" or "fall" (only those edges)
    std::string markMode = "all";
    // "spans": the intervals it is active within the window, in the units of
    // the x axis (":102-220:315-320"), written right of its row
    std::string spans; };

struct LAxis {
    std::string type, ylabel, title;
    bool has_ylim = false; double ymin = 0, ymax = 0;
    double yscale = 1.0;  // tick labels show value*yscale (user-chosen unit, e.g. A->kA)
    double ystep = 0.0;   // "ystep": tick spacing in the unit shown (0: chosen)
    // "yscale": "asinh" -- the value axis drawn as asinh(v / asinh_k): linear within
    // about +-asinh_k, logarithmic beyond, and signed (unlike a log axis). For
    // quantities that range over decades and whose sign means something (the
    // apparent impedances of a distance relay). Ticks are written in real units.
    bool asinh = false; double asinh_k = 1.0;
    // "bands": [{from, to, color, alpha}] -- horizontal shaded stripes behind the
    // traces (the reach of a protection zone, say), in data units.
    struct Band { double lo, hi; RGB color; double alpha; std::string label; };
    std::vector<Band> bands;
    // "shapes": on a plane of one column against another (R-X), a line and
    // points along it, from a polar value: {"line": "MAG,DEG"} from the origin
    // to it, {"on": "MAG,DEG", "m": 0.17} a point at m times it ("m" may be
    // {"json": FILE, "path": P}, a command's result). "ratios": "CTR,PTR"
    // turns secondary ohms into primary.
    struct Shape { bool line; double x, y; RGB color; std::string label, dash; };
    std::vector<Shape> shapes;
    // "bar": the height of the bars of a digital strip, as a part of a row
    // (default: half, with a floor)
    double bar = 0.0;
    bool spans = false;  // "spans": true -- each row's active intervals, right of the box
    double height = 1.0;
    bool has_rect = false; double rect[4] = {0, 0, 0, 0};  // [left, top, width, height] in points
    std::vector<LTrace> analog;
    std::vector<LDig> digital;
    // An explicit legend ("legend": [{label, color, width, dash, marker}]): entries that
    // name what the traces have in common (a line style, a colour) instead of one per trace.
    bool has_legend = false; std::vector<LTrace> legend;
    // Where the legend goes ("legend_at", the figure's or the axis's own):
    // "top", one line at the top right of the box (the default); "right", a
    // column beside the box, the box as tall as the axis; "none", not drawn.
    std::string legend_at = "top";
    // A second scale, on the right: NOT a second range but a constant multiple of the
    // left one ("right": {ylabel, scale, ratio}). A trace marked "right": true is drawn at
    // value / ratio on the left scale, and the right ruler prints the left tick values
    // times ratio. Zero and every tick are shared, so the box keeps ONE set of lines.
    // ratio 0 = chosen so that the right traces fill the box like the left ones (1-2-5).
    bool has_right = false; double ratio2 = 0.0, yscale2 = 1.0; std::string ylabel2;
};

// A number inside a JSON file a command wrote, by a dotted path
// ("estimates.4.m": key, index, key).
double jsonNumberAt(const std::string& file, const std::string& path_in) {
    const Json doc = Json::parseObject(readFile(file));
    const Json* v = &doc;
    std::string path = path_in;
    while (v != nullptr && !path.empty()) {
        const std::size_t d = path.find('.');
        const std::string key = path.substr(0, d);
        if (v->isArray()) {
            const std::size_t k = static_cast<std::size_t>(std::stoul(key));
            v = k < v->arrayItems().size() ? &v->arrayItems()[k] : nullptr;
        } else {
            v = v->getValue(key);
        }
        path = d == std::string::npos ? "" : path.substr(d + 1);
    }
    if (v == nullptr) throw std::runtime_error("no " + path_in + " in " + file);
    return v->asDouble(0.0);
}

// an analog or derived channel, or a sum of them (IAW+IAX)
bool channelIsAnalog(const Json& meta, const std::string& ch) { return store::hasColumn(meta, ch); }

// A signal of a spec that names a group ("P.v") is its members, one trace
// each: labelled by the phase (A, B, C; "label" before it when given),
// coloured by the phase unless the spec gives a colour.
Json groupsInSpec(const Project& project, const Json& spec) {
    const Json* axes = spec.getValue("axes");
    if (axes == nullptr || !axes->isArray()) return spec;
    static const char* const kPhase[3] = {"#C0392B", "#2E86C1", "#239B56"};
    Json out = spec, all = Json::array();
    for (const Json& aj : axes->arrayItems()) {
        const Json* sigs = aj.getValue("signals");
        if (!aj.isObject() || sigs == nullptr || !sigs->isArray()) { all.push(aj); continue; }
        Json ax = aj, list = Json::array();
        for (const Json& sj : sigs->arrayItems()) {
            const std::string ref = sj.getString("ref", "");
            std::vector<std::string> members;
            ChannelRef r;
            if (!ref.empty()) {
                r = parseRef(project, ref);
                if (!r.record.empty()) {
                    try { members = groupMembers(metaFromStore(project, r.record), r.channel); } catch (const std::exception&) {}
                }
            }
            if (members.empty()) { list.push(sj); continue; }
            const Json meta = metaFromStore(project, r.record);
            const Json* g = meta.getValue("groups")->getValue(r.channel);
            const bool ac3 = g->getString("set", "") == "ac3";
            const Json* m = g->getValue("channels");
            for (const auto& item : m->objectItems()) {
                const std::string ch = m->getString(item.first);
                if (ch.empty()) continue;
                std::string phase = item.first;
                if (ac3) for (char& c : phase) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                Json one = sj;
                one.put("ref", qualify(r.record, ch));
                const std::string given = sj.getString("label", "");
                one.put("label", given.empty() ? phase : given + " " + phase);
                if (sj.getString("color", "").empty() && ac3 && phase.size() == 1 && phase[0] >= 'A' && phase[0] <= 'C')
                    one.put("color", kPhase[phase[0] - 'A']);
                list.push(one);
            }
        }
        ax.put("signals", list);
        all.push(ax);
    }
    out.put("axes", all);
    return out;
}

}  // namespace

int plot(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "plot"), json);
    }
    try {
        // --record REC: the record a channel without one ("IAW", not "f1.IAW")
        // belongs to, for this plot only -- one spec draws any record
        if (const std::string rec = args.value("--record", ""); !rec.empty()) {
            if (!hasRecord(*project, rec)) throw std::runtime_error("no record named " + rec);
            project->session().put("active", rec);  // in memory: the session is not saved
        }
        std::map<std::string, Json> meta_cache;
        auto metaOf = [&](const std::string& rec) -> const Json& {
            if (meta_cache.find(rec) == meta_cache.end()) meta_cache[rec] = metaFromStore(*project, rec);
            return meta_cache[rec];
        };

        // Build a spec Json — from --spec, or auto-generated from the CLI refs.
        Json spec;
        const std::string spec_path = args.value("--spec", "");
        if (!spec_path.empty()) {
            spec = Json::parseObject(readFile(spec_path));
            spec = groupsInSpec(*project, spec);
        } else {
            std::vector<std::string> tokens =
                args.positionals({"-o", "--out", "--window", "--width", "--height", "--title", "--spec", "--preset", "--scale", "--ydigits", "--soe", "--ref-mark", "--rate"});
            if (tokens.empty()) {
                if (const Json* sel = project->session().getValue("selection")) {
                    for (const auto& q : sel->getStringArray("channels")) tokens.push_back(q);
                    for (const auto& q : sel->getStringArray("derived")) tokens.push_back(q);
                    for (const auto& q : sel->getStringArray("digital")) tokens.push_back(q);
                }
            }
            if (tokens.empty()) {
                return cli::emit(cli::fail("no channels given and nothing selected; pass REC.CH... or --spec F", "plot"), json);
            }
            // Auto spec: one analog axis with the analog/derived refs, plus a digital
            // strip axis for any digital refs.
            Json analog_sigs = Json::array(), digital_sigs = Json::array();
            for (const auto& [rec, ch] : expandRefs(*project, tokens)) {
                Json sig = Json::object();
                sig.put("ref", qualify(rec, ch));
                if (channelIsAnalog(metaOf(rec), ch)) analog_sigs.push(sig);
                else digital_sigs.push(sig);
            }
            Json axes = Json::array();
            if (!analog_sigs.arrayItems().empty()) {
                Json ax = Json::object();
                ax.put("type", "analog");
                ax.put("height", 3.0);
                ax.put("signals", analog_sigs);
                axes.push(ax);
            }
            if (!digital_sigs.arrayItems().empty()) {
                Json ax = Json::object();
                ax.put("type", "digital");
                ax.put("height", 0.4 * static_cast<double>(digital_sigs.arrayItems().size()) + 0.4);
                ax.put("signals", digital_sigs);
                axes.push(ax);
            }
            spec.put("axes", axes);
            if (const std::string t = args.value("--title", ""); !t.empty()) spec.put("title", t);
            Json page = Json::object();
            page.put("width", std::stod(args.value("--width", "1000")));
            page.put("height", std::stod(args.value("--height", "560")));
            spec.put("page", page);
        }

        const Json* axes_json = spec.getValue("axes");
        if (axes_json == nullptr || !axes_json->isArray() || axes_json->arrayItems().empty()) {
            return cli::emit(cli::fail("spec needs a non-empty 'axes' array", "plot"), json);
        }

        // How many points of a trace are drawn for each second of it: "auto",
        // those the output can show; "full", every sample; or a number (20k),
        // the least and the greatest of every two, so that no peak is lost.
        // --rate, or the spec's "rate".
        double rate = 0.0;                       // 0: auto
        {
            std::string r = args.value("--rate", "");
            if (r.empty())
                if (const Json* j = spec.getValue("rate")) r = j->isString() ? spec.getString("rate", "") : fmtNumber(j->asDouble(0.0));
            rate = parseRate(r);
        }

        // Page + x settings.
        Json page = spec.getValue("page") ? *spec.getValue("page") : Json::object();
        // Size preset: retarget the whole figure (canvas + type/line scale) so it
        // can be dropped into a paper column and stay legible at 1:1. Everything
        // below is expressed in units of the base type size `t`, so the figure is
        // self-similar across sizes. Explicit --width/--height/spec still win.
        double Wd = page.getDouble("width", 1000), Hd = page.getDouble("height", 560), t = 9.0;
        const std::string preset = args.value("--preset", "");
        if (preset == "ieee1col") { Wd = 252; Hd = 300; t = 6.0; }       // IEEE A4 single column (~3.46")
        else if (preset == "ieee2col") { Wd = 516; Hd = 330; t = 7.0; }  // full page width
        else if (preset == "a4") { Wd = 454; Hd = 330; t = 7.0; }
        // The base type size can be set on its own ("page": {"type": 5}): every
        // text and stroke of the figure scales with it, the canvas does not.
        t = page.getDouble("type", t);
        if (!args.value("--width", "").empty()) Wd = std::stod(args.value("--width"));
        if (!args.value("--height", "").empty()) Hd = std::stod(args.value("--height"));
        const double W = Wd, H = Hd;
        const double lw = t / 9.0;  // stroke widths track the type scale
        // Derived type sizes (ratios reproduce the original look at t=9).
        const double fTitle = t * 1.6, fHead = t * 1.15, fAxT = t * 1.2,
                     fLab = t * 1.1, fTick = t * 0.85, fDig = t * 1.05;
        // Default y-axis style: tick value horizontal & LEFT-aligned in a gutter
        // sized for a fixed digit budget, with a ruler of tick marks (3 dash
        // lengths). Deterministic because the gutter width depends on the digit
        // budget, not the values. --yrotate restores the older rotated labels
        // (where the gutter equals the constant text height instead).
        const bool ruler = !args.has("--yrotate");
        // --ydigits auto: the gutter as wide as the widest value written on any
        // axis of this figure (no blank column left of the numbers)
        const std::string ydArg = args.value("--ydigits", "6");
        const bool ydAuto = ydArg == "auto";
        const int ydigits = ruler && !ydAuto ? std::max(2, static_cast<int>(std::lround(std::stod(ydArg)))) : 0;
        Json xj = spec.getValue("x") ? *spec.getValue("x") : Json::object();
        const std::string x_unit = xj.getString("unit", "ms");
        const double scale = (x_unit == "s") ? 1.0 : 1000.0;
        const std::string x_ref = xj.getString("ref", "trigger");
        const std::vector<double> xlim = xj.getDoubleArray("limits");
        const bool has_xlim = xlim.size() >= 2;
        // "x": {"column": "CH" | "REC.CH", "label": "f/Hz"} -- a column against another:
        // every trace takes its abscissae from the column CH of its own record (a
        // table written by a solver: a frequency scan, a study's runs). Then x is
        // in that column's units and there is no time reference.
        std::string x_ref_ch = xj.getString("column", "");
        if (ChannelRef xr; splitRef(*project, x_ref_ch, xr)) x_ref_ch = xr.channel;
        // "x": {"cdf": true} -- the distribution of each column instead: its values
        // sorted along x, and on y the share of rows at or below each one (the
        // runs of a study: how often a peak reaches a value)
        const bool xcdf = xj.getBool("cdf", false);
        const bool xcol = !x_ref_ch.empty() || xcdf;
        std::string x_label = xj.getString("label", "");

        // Digitals named here (--soe CH or REC.CH, comma-separated) are tracked in
        // the sequence of events; a spec signal can set "mark": true instead.
        const std::vector<std::string> soeList = splitCsv(args.value("--soe", ""));

        // Resolve axes/signals to in-memory data in project time.
        std::vector<LAxis> axes;
        std::string ref_record;
        double dmin = std::numeric_limits<double>::max(), dmax = std::numeric_limits<double>::lowest();
        const std::string legendAt = spec.getString("legend_at", "top");
        auto legendPlace = [](const std::string& v) {
            if (v != "top" && v != "right" && v != "none")
                throw std::runtime_error("legend_at: \"" + v + "\": top, right or none");
            return v;
        };
        legendPlace(legendAt);
        for (const Json& aj : axes_json->arrayItems()) {
            LAxis ax;
            ax.legend_at = legendPlace(aj.getString("legend_at", legendAt));
            ax.type = aj.getString("type", "analog");
            ax.ylabel = aj.getString("ylabel", "");
            ax.title = aj.getString("title", "");
            ax.yscale = aj.getDouble("scale", 1.0);
            ax.ystep = aj.getDouble("ystep", 0.0);
            ax.height = aj.getDouble("height", 1.0);
            if (const std::vector<double> yl = aj.getDoubleArray("ylim"); yl.size() >= 2) {
                ax.has_ylim = true; ax.ymin = yl[0]; ax.ymax = yl[1];
            }
            ax.bar = aj.getDouble("bar", 0.0);
            ax.spans = aj.getBool("spans", false);
            if (aj.getString("yscale", "") == "asinh") {
                ax.asinh = true;
                ax.asinh_k = aj.getDouble("asinh_k", 1.0);
                if (!(ax.asinh_k > 0)) ax.asinh_k = 1.0;
            }
            if (const Json* bj = aj.getValue("bands"); bj && bj->isArray()) {
                for (const Json& b : bj->arrayItems()) {
                    LAxis::Band band;
                    band.lo = b.getDouble("from", 0.0); band.hi = b.getDouble("to", 0.0);
                    band.color = parseColor(b.getString("color", ""), RGB{0.8, 0.8, 0.8});
                    band.alpha = b.getDouble("alpha", 0.3);
                    band.label = b.getString("label", "");
                    ax.bands.push_back(band);
                }
            }
            if (const Json* sj = aj.getValue("shapes"); sj && sj->isArray()) {
                for (const Json& sh : sj->arrayItems()) {
                    const bool line = sh.contains("line");
                    const std::string zs = sh.getString(line ? "line" : "on", "");
                    const std::vector<std::string> zp = splitCsv(zs);
                    if (zp.size() != 2) throw std::runtime_error("shapes: \"line\"/\"on\" take \"MAG,DEG\"");
                    double k = 1.0;
                    if (const std::string r = sh.getString("ratios", ""); !r.empty()) {
                        const std::vector<std::string> rp = splitCsv(r);
                        if (rp.size() != 2) throw std::runtime_error("shapes: \"ratios\" is \"CTR,PTR\"");
                        k = std::stod(rp[1]) / std::stod(rp[0]);
                    }
                    double m = 1.0;
                    if (!line) {
                        const Json* mj = sh.getValue("m");
                        if (mj == nullptr) throw std::runtime_error("shapes: \"on\" needs \"m\"");
                        m = mj->isObject() ? jsonNumberAt(mj->getString("json", ""), mj->getString("path", ""))
                                           : mj->asDouble(0.0);
                    }
                    const double mag = std::stod(zp[0]) * k * m, ang = std::stod(zp[1]) * M_PI / 180.0;
                    LAxis::Shape shp{line, mag * std::cos(ang), mag * std::sin(ang),
                                     parseColor(sh.getString("color", ""), RGB{0.2, 0.2, 0.2}),
                                     sh.getString("label", ""), sh.getString("dash", "")};
                    ax.shapes.push_back(shp);
                }
            }
            if (const std::vector<double> rc = aj.getDoubleArray("rect"); rc.size() >= 4) {
                ax.has_rect = true;
                for (int i = 0; i < 4; ++i) ax.rect[i] = rc[i];
            }
            if (const Json* rj = aj.getValue("right"); rj && rj->isObject()) {
                ax.has_right = true;
                ax.ylabel2 = rj->getString("ylabel", "");
                ax.yscale2 = rj->getDouble("scale", 1.0);
                ax.ratio2 = rj->getDouble("ratio", 0.0);
            }
            if (const Json* lg = aj.getValue("legend"); lg && lg->isArray()) {
                ax.has_legend = true;
                for (const Json& ej : lg->arrayItems()) {
                    LTrace e;
                    e.label = ej.getString("label", "");
                    e.color = parseColor(ej.getString("color", ""), RGB{0.2, 0.2, 0.2});
                    e.width = ej.getDouble("width", 1.2);
                    e.dash = ej.getString("dash", "");
                    e.marker = ej.getString("marker", "");
                    ax.legend.push_back(std::move(e));
                }
            }
            const Json* sigs = aj.getValue("signals");
            if (sigs == nullptr || !sigs->isArray()) { axes.push_back(std::move(ax)); continue; }
            int ci = 0;
            for (const Json& sj : sigs->arrayItems()) {
                const std::string ref = sj.getString("ref", "");
                if (ref.empty()) continue;
                const ChannelRef cref = parseRef(*project, ref);
                const std::string rec = cref.record, ch = cref.channel;
                if (ref_record.empty()) ref_record = rec;
                const double offset = recordOffset(*project, rec);
                const RGB col = parseColor(sj.getString("color", ""), kPalette[ci % kPalette.size()]);
                const std::string label = sj.getString("label", ref);
                ++ci;
                if (ax.type == "digital" || !channelIsAnalog(metaOf(rec), ch)) {
                    const Json dig = store::allDigitals(project->signalsDir() / rec);
                    const Json* s = dig.getValue(ch);
                    if (s == nullptr) throw std::runtime_error("unknown digital channel: " + ref);
                    LDig d;
                    d.label = label; d.color = col;
                    d.mark = sj.getBool("mark", false);
                    if (const std::string m = sj.getString("mark", ""); !m.empty()) {
                        if (m != "all" && m != "first" && m != "rise" && m != "fall")
                            throw std::runtime_error("\"mark\" is true, false, \"first\", \"rise\" or \"fall\" (" + label + ")");
                        d.mark = true;
                        d.markMode = m;
                    }
                    for (const std::string& m : soeList) if (m == ch || m == ref || refIs(*project, m, rec, ch)) { d.mark = true; break; }
                    d.initial = static_cast<int>(s->getDouble("initial", 0.0));
                    if (const Json* tr = s->getValue("transitions"); tr && tr->isArray()) {
                        for (const Json& p : tr->arrayItems())
                            if (p.isArray() && p.arrayItems().size() >= 2)
                                d.trans.emplace_back(p.arrayItems()[0].asDouble(0.0) + offset,
                                                     static_cast<int>(p.arrayItems()[1].asDouble(0.0)));
                    }
                    std::sort(d.trans.begin(), d.trans.end());
                    double start = offset, duration = metaOf(rec).getDouble("duration", 0.0);
                    if (const Json* tm = metaOf(rec).getValue("time")) {
                        start += tm->getDouble("start", 0.0);
                        // a canonical store gives its span as samples x step
                        if (duration == 0.0)
                            duration = (tm->getDouble("samples", 1.0) - 1.0) * tm->getDouble("step", 0.0);
                    }
                    d.d0 = start; d.d1 = start + duration;
                    dmin = std::min(dmin, d.d0); dmax = std::max(dmax, d.d1);
                    ax.digital.push_back(std::move(d));
                } else {
                    LTrace t;
                    t.label = label; t.color = col;
                    t.width = sj.getDouble("width", 1.2);
                    t.dash = sj.getString("dash", "");   // ""|dashed|dotted
                    t.marker = sj.getString("marker", "");
                    t.marker_step = sj.getDouble("marker_step", 0.0);
                    t.marker_phase = sj.getDouble("marker_phase", 0.0);
                    t.right = ax.has_right && sj.getBool("right", false);
                    t.col = store::readColumn(project->signalsDir() / rec, metaOf(rec), ch);
                    t.col.start += offset;
                    // "gain": a factor on this signal alone, as a ratio refers an
                    // instrument transformer's secondary to its primary
                    if (const double g = sj.getDouble("gain", 1.0); g != 1.0)
                        for (double& v : t.col.values) v *= g;
                    // "transform": "rms" -- the RMS of the last cycle (of the record's
                    // frequency) at each sample: how a magnitude rises and falls,
                    // without the wave; nothing before the first whole cycle
                    if (const std::string tf = sj.getString("transform", ""); !tf.empty()) {
                        if (tf != "rms") throw std::runtime_error("transform \"" + tf + "\": \"rms\" is the one there is");
                        // the signal's "freq" when the record does not say it (a .pl4)
                        const double f0 = sj.getDouble("freq", 0.0) > 0.0 ? sj.getDouble("freq", 0.0)
                                                                           : frequencyFor("", *project, rec, metaOf(rec), {ch}).hz;
                        const std::size_t N = f0 > 0 && t.col.sample_rate > 0
                                                  ? static_cast<std::size_t>(std::lround(t.col.sample_rate / f0)) : 0;
                        if (N < 2 || t.col.values.size() < N)
                            throw std::runtime_error(ref + ": too short for the RMS of a cycle");
                        const std::vector<double>& x = t.col.values;
                        std::vector<double> r(x.size(), std::numeric_limits<double>::quiet_NaN());
                        double acc = 0.0;
                        for (std::size_t i = 0; i < x.size(); ++i) {
                            if (i % N == 0 && i >= N) {          // summed afresh once a cycle: no drift
                                acc = 0.0;
                                for (std::size_t k = i + 1 - N; k < i; ++k) acc += x[k] * x[k];
                            } else if (i >= N) {
                                acc -= x[i - N] * x[i - N];
                            }
                            acc += x[i] * x[i];
                            if (i + 1 >= N) r[i] = std::sqrt(std::max(acc, 0.0) / static_cast<double>(N));
                        }
                        t.col.values = std::move(r);
                    }
                    t.i0 = 0; t.i1 = t.col.values.size();
                    if (xcdf) {
                        std::vector<double> v;
                        for (double a : t.col.values) if (std::isfinite(a)) v.push_back(a);
                        std::sort(v.begin(), v.end());
                        t.xv = v;
                        t.col.values.resize(v.size());
                        for (std::size_t i = 0; i < v.size(); ++i)
                            t.col.values[i] = static_cast<double>(i + 1) / static_cast<double>(v.size());
                        t.i1 = v.size();
                        if (!v.empty()) { dmin = std::min(dmin, v.front()); dmax = std::max(dmax, v.back()); }
                        if (x_label.empty()) x_label = t.col.unit;
                    } else if (xcol) {
                        const store::Column xc = store::readColumn(project->signalsDir() / rec, metaOf(rec), x_ref_ch);
                        t.xv = xc.values;
                        if (x_label.empty()) x_label = x_ref_ch + (xc.unit.empty() ? "" : "/" + xc.unit);
                        t.i1 = std::min(t.i1, t.xv.size());
                        // a time window still applies: it picks the rows (an
                        // impedance's path on the R-X plane over [a,b] only)
                        if (const std::string w = args.value("--window", ""); !w.empty()) {
                            const std::vector<std::string> wp = splitCsv(w);
                            if (wp.size() >= 2 && t.col.sample_rate > 0) {
                                std::size_t a = 0, b = t.i1;
                                rangeIndices(t.col, true, std::stod(wp[0]), std::stod(wp[1]), a, b);
                                t.i0 = a; t.i1 = std::min(b, t.i1);
                            }
                        }
                        for (std::size_t i = t.i0; i < t.i1; ++i)
                            if (std::isfinite(t.xv[i])) { dmin = std::min(dmin, t.xv[i]); dmax = std::max(dmax, t.xv[i]); }
                    } else if (t.col.sample_rate > 0 && t.i1 > 0) {
                        const double step = 1.0 / t.col.sample_rate;
                        dmin = std::min(dmin, t.col.start);
                        dmax = std::max(dmax, t.col.start + static_cast<double>(t.i1 - 1) * step);
                    }
                    ax.analog.push_back(std::move(t));
                }
            }
            axes.push_back(std::move(ax));
        }
        if (ref_record.empty() || dmax <= dmin) {
            return cli::emit(cli::fail("nothing to plot (no resolvable signals)", "plot"), json);
        }

        // Time reference (ms=0) and the visible x-window in project time.
        bool trig_ok = false;
        const double off_ref = recordOffset(*project, ref_record);
        const double trig = triggerOffset(metaOf(ref_record), trig_ok) + off_ref;
        const bool use_trig = (x_ref == "trigger") && trig_ok;
        // "ref": "zero" -- project time 0 itself (after align --by onset, the
        // fault inception of every record)
        const double tref = xcol ? 0.0 : x_ref == "zero" ? 0.0 : use_trig ? trig : dmin;
        double px0, px1;
        if (has_xlim && xcol) { px0 = xlim[0]; px1 = xlim[1]; }
        else if (xcol) { px0 = dmin; px1 = dmax; }
        else if (has_xlim) { px0 = tref + xlim[0] / scale; px1 = tref + xlim[1] / scale; }
        else {
            bool whas = false; double ws = 0, we = 0;
            if (const std::string w = args.value("--window", ""); !w.empty()) {
                const std::vector<std::string> p = splitCsv(w);
                if (p.size() >= 2) { whas = true; ws = std::stod(p[0]); we = std::stod(p[1]); }
            } else if (spec_path.empty()) {
                selectionWindow(*project, whas, ws, we);
            }
            px0 = whas ? ws : dmin; px1 = whas ? we : dmax;
        }
        if (px1 <= px0) { px0 = dmin; px1 = dmax; }

        // "facts": {"columns": 4, "items": [...]} -- a block of "KEY : value"
        // under the header, the summary an event report opens with. An item
        // gives its value as text ("value"), or measures it from the records:
        //   "phasor": REC.CH   the RMS of one cycle ending at "at" ("angle": true adds it, ∠38.9°)
        //   "sample": REC.CH   the value of a column (a derived series) at "at"
        //   "first":  REC.CH   when a digital channel first goes to 1, on the x axis
        // "at" is a time in project seconds, or REC.CH: when that digital channel
        // first goes to 1. "fmt" (printf, default %.4g), "gain" and "unit" shape it.
        struct Fact { std::string k, v; };
        std::vector<Fact> facts;
        int factCols = 4;
        if (const Json* fj = spec.getValue("facts"); fj && fj->isObject()) {
            factCols = std::max(1, static_cast<int>(fj->getDouble("columns", 4.0)));
            // the first edge of a digital (a rise, or a fall with fall=true)
            // after the project time `after`
            auto firstEdge = [&](const std::string& ref, double after, bool fall) {
                const ChannelRef r = parseRef(*project, ref);
                const Json dig = store::allDigitals(project->signalsDir() / r.record);
                const Json* d = dig.getValue(r.channel);
                if (d == nullptr) throw std::runtime_error("facts: unknown digital channel " + ref);
                const double off = recordOffset(*project, r.record);
                if (const Json* tr = d->getValue("transitions"); tr && tr->isArray())
                    for (const Json& q : tr->arrayItems())
                        if (q.isArray() && q.arrayItems().size() >= 2 &&
                            (q.arrayItems()[1].asDouble(0.0) != 0.0) != fall &&
                            q.arrayItems()[0].asDouble(0.0) + off > after)
                            return q.arrayItems()[0].asDouble(0.0) + off;
                throw std::runtime_error("facts: " + ref + (fall ? " never goes to 0" : " never goes to 1"));
            };
            auto firstRise = [&](const std::string& ref) { return firstEdge(ref, -1e300, false); };
            if (const Json* items = fj->getValue("items"); items && items->isArray()) {
                for (const Json& it : items->arrayItems()) {
                    Fact f;
                    f.k = it.getString("k", "");
                    const std::string fmt = it.getString("fmt", "%.4g");
                    const double gain = it.getDouble("gain", 1.0);
                    auto num = [&](double v) {
                        char b[64]; std::snprintf(b, sizeof b, fmt.c_str(), v * gain);
                        return std::string(b);
                    };
                    double at = 0.0;
                    if (const Json* aj = it.getValue("at")) at = aj->isString() ? firstRise(it.getString("at", "")) : aj->asDouble(0.0);
                    if (it.contains("value")) {
                        f.v = it.getString("value", "");
                    } else if (const std::string ref = it.getString("meta", ""); !ref.empty()) {
                        // "meta": "REC.key.key": a value the record itself carries
                        // (the summary of a SEL event: cev.EVENT, cev.IA_PF)
                        const ChannelRef r = parseRef(*project, ref);
                        const Json* v = &metaOf(r.record);
                        std::string path = r.channel;
                        while (v != nullptr && !path.empty()) {
                            const std::size_t d = path.find('.');
                            v = v->getValue(path.substr(0, d));
                            path = d == std::string::npos ? "" : path.substr(d + 1);
                        }
                        if (v == nullptr) throw std::runtime_error("facts: no " + ref + " in the record's meta");
                        if (v->isString()) {
                            Json holder = Json::object();  // Json has no plain string getter
                            holder.put("s", *v);
                            f.v = holder.getString("s", "");
                        } else {
                            f.v = num(v->asDouble(0.0));
                        }
                    } else if (const std::string file = it.getString("json", ""); !file.empty()) {
                        // "json": FILE, "path": "a.b.2.c": a value a command wrote
                        // (locate --json > F), so a result shows without copying it
                        const Json doc = Json::parseObject(readFile(file));
                        const Json* v = &doc;
                        std::string path = it.getString("path", "");  // a string, or a number
                        while (v != nullptr && !path.empty()) {
                            const std::size_t d = path.find('.');
                            const std::string key = path.substr(0, d);
                            if (v->isArray()) {
                                const std::size_t k = static_cast<std::size_t>(std::stoul(key));
                                v = k < v->arrayItems().size() ? &v->arrayItems()[k] : nullptr;
                            } else {
                                v = v->getValue(key);
                            }
                            path = d == std::string::npos ? "" : path.substr(d + 1);
                        }
                        if (v == nullptr) throw std::runtime_error("facts: no " + it.getString("path", "") + " in " + file);
                        if (v->isString()) {
                            Json holder = Json::object();
                            holder.put("s", *v);
                            f.v = holder.getString("s", "");
                        } else {
                            f.v = num(v->asDouble(0.0));
                        }
                    } else if (const std::string ref = it.getString("first", ""); !ref.empty()) {
                        // "after": t (project seconds), "edge": "fall": the first
                        // edge of that kind after t (a reclose, a second clearing)
                        const double after = it.contains("after") ? it.getDouble("after", 0.0) : -1e300;
                        f.v = num((firstEdge(ref, after, it.getString("edge", "rise") == "fall") - tref) * scale);
                    } else if (const std::string ref = it.getString("phasor", ""); !ref.empty()) {
                        const ChannelRef r = parseRef(*project, ref);
                        const store::Column col = readColumnProj(*project, r.record, metaOf(r.record), r.channel);
                        const double f0 = frequencyFor("", *project, r.record, metaOf(r.record), {r.channel}).hz;
                        const std::size_t N = static_cast<std::size_t>(std::lround(col.sample_rate / f0));
                        const double pos = (at - col.start) * col.sample_rate;
                        const std::size_t i1 = static_cast<std::size_t>(std::clamp(std::lround(pos) + 1, 0L,
                                                   static_cast<long>(col.values.size())));
                        if (i1 < N) throw std::runtime_error("facts: no whole cycle before " + std::to_string(at) + " in " + ref);
                        const measure::PhasorResult ph = measure::phasor(col.values, col.sample_rate, f0, i1 - N, i1);
                        f.v = num(ph.rms);
                        if (const std::string u = it.getString("unit", ""); !u.empty()) f.v += " " + u;
                        if (it.getBool("angle", false)) {
                            char b[32]; std::snprintf(b, sizeof b, " @ %.1f\xc2\xb0", ph.angle_deg);  // 115.3 kV @ 39.1°
                            f.v += b;
                        }
                        facts.push_back(std::move(f));
                        continue;
                    } else if (const std::string ref = it.getString("sample", ""); !ref.empty()) {
                        const ChannelRef r = parseRef(*project, ref);
                        const store::Column col = readColumnProj(*project, r.record, metaOf(r.record), r.channel);
                        if (col.values.empty()) throw std::runtime_error("facts: " + ref + " is empty");
                        const long j = std::clamp(std::lround((at - col.start) * col.sample_rate), 0L,
                                                  static_cast<long>(col.values.size()) - 1);
                        f.v = num(col.values[static_cast<std::size_t>(j)]);
                    }
                    if (const std::string u = it.getString("unit", ""); !u.empty()) f.v += " " + u;
                    facts.push_back(std::move(f));
                }
            }
        }
        const double xmin = xcol ? px0 : (px0 - tref) * scale, xmax = xcol ? px1 : (px1 - tref) * scale;
        const std::string xlab = xcol ? x_label : "t/" + x_unit;
        // the abscissa of sample i of a trace, in the units of the x axis
        auto XOf = [&](const LTrace& tr, std::size_t i) {
            return xcol ? tr.xv[i] : (tr.col.start + static_cast<double>(i) / tr.col.sample_rate - tref) * scale;
        };

        // Clip analog ranges to the window and compute per-axis y-limits.
        for (LAxis& ax : axes) {
            if (ax.type == "digital") continue;
            double ymn = std::numeric_limits<double>::max(), ymx = std::numeric_limits<double>::lowest();
            double absL = 0.0, absR = 0.0;
            for (LTrace& t : ax.analog) {
                if (!xcol) rangeIndices(t.col, true, px0, px1, t.i0, t.i1);
                for (std::size_t i = t.i0; i < t.i1; ++i) (t.right ? absR : absL) = std::max(t.right ? absR : absL, std::fabs(t.col.values[i]));
            }
            if (ax.has_right && !(ax.ratio2 > 0.0)) {
                // right units per left unit, rounded UP to 1-2-5: the right
                // traces then reach at most as far as the left ones
                double r = (absL > 0.0 && absR > 0.0) ? absR / absL : 1.0;
                const double e = std::pow(10.0, std::floor(std::log10(r)));
                const double m = r / e;
                ax.ratio2 = (m <= 1.0 ? 1.0 : m <= 2.0 ? 2.0 : m <= 5.0 ? 5.0 : 10.0) * e;
            }
            for (LTrace& t : ax.analog) {
                const double k = t.right ? 1.0 / ax.ratio2 : 1.0;
                for (std::size_t i = t.i0; i < t.i1; ++i) {
                    const double v = t.col.values[i];
                    if (!std::isfinite(v)) continue;   // a gap: nothing at that sample
                    if (xcol && !(t.xv[i] >= px0 && t.xv[i] <= px1)) continue;
                    ymn = std::min(ymn, k * v); ymx = std::max(ymx, k * v);
                }
            }
            if (!ax.has_ylim) {
                if (!(ymx > ymn)) { ymx = ymn + 1.0; }
                if (ax.asinh) {
                    // the padding in the drawn (asinh) units
                    const double k = ax.asinh_k;
                    const double a = std::asinh(ymn / k), b = std::asinh(ymx / k), pad = (b - a) * 0.06;
                    ax.ymin = k * std::sinh(a - pad); ax.ymax = k * std::sinh(b + pad);
                } else {
                    const double pad = (ymx - ymn) * 0.06;
                    ax.ymin = ymn - pad; ax.ymax = ymx + pad;
                }
            }
        }

        // Sequence of events (SOE): the binaries listed in --soe (or spec
        // "mark": true) contribute ALL their in-window transitions (rising and
        // falling); "mark": "first" only the first, "rise"/"fall" only those edges. Events at the same instant group together; each instant gets
        // one index, one dashed reference line, and one entry in a single
        // horizontal SOE line above the digital strip. Times are shown relative to
        // the reference (--ref-mark CH, else the trigger) so they stay meaningful
        // across multiple aligned records. Clean (nothing drawn) when no --soe.
        const double meps = std::max(1e-9, (px1 - px0) * 1e-5);
        auto tagOf = [&](const std::string& s) {
            ChannelRef r;
            return splitRef(*project, s, r) ? r.channel : s;
        };
        auto firstAssert = [&](const LDig& d) -> double {
            int state = d.initial;
            for (const auto& [tt, st] : d.trans) {
                if (tt <= px0) { state = st; continue; }
                if (tt >= px1) break;
                if (state == 0 && st != 0) return tt;
                state = st;
            }
            return std::numeric_limits<double>::quiet_NaN();
        };
        struct SoeEvt { double t; std::string sig; RGB color; int edge; };
        std::vector<SoeEvt> evts;
        for (LAxis& ax : axes)
            for (LDig& d : ax.digital)
                if (d.mark) {
                    int state = d.initial;
                    for (const auto& [tt, st] : d.trans) {
                        if (tt <= px0) { state = st; continue; }
                        if (tt >= px1) break;
                        const int edge = (state == 0 && st != 0) ? +1 : (state != 0 && st == 0) ? -1 : 0;
                        state = st;
                        if (edge == 0) continue;
                        if (d.markMode == "rise" && edge < 0) continue;
                        if (d.markMode == "fall" && edge > 0) continue;
                        evts.push_back({tt, d.label, d.color, edge});
                        if (d.markMode == "first") break;
                    }
                }
        std::sort(evts.begin(), evts.end(), [](const SoeEvt& a, const SoeEvt& b) { return a.t < b.t; });
        struct Instant { double t; std::vector<SoeEvt> sigs; };
        std::vector<Instant> instants;
        for (const SoeEvt& e : evts) {
            if (instants.empty() || e.t - instants.back().t > meps) instants.push_back({e.t, {}});
            instants.back().sigs.push_back(e);
        }

        // Reference time for the relative SOE deltas (default trigger).
        const std::string refMark = args.value("--ref-mark", "");
        double T0 = tref;
        if (!refMark.empty())
            for (LAxis& ax : axes)
                for (LDig& d : ax.digital)
                    if (tagOf(d.label) == refMark || d.label == refMark) {
                        const double tr = firstAssert(d);
                        if (!std::isnan(tr)) T0 = tr;
                    }
        const bool anySoe = !instants.empty();

        // Provenance subtitle.
        double first_abs = 0.0;
        if (const Json* ts = metaOf(ref_record).getValue("timestamps"))
            first_abs = parseTimestamp(ts->getString("first_sample", ""));
        const std::string t0_iso = isoFromEpoch(first_abs > 0 ? first_abs + (tref - off_ref) : 0.0);

        // Output target + surface. The destination is an invocation concern (-o),
        // never part of the layout, so a spec stays a reusable template.
        std::string out = args.value("-o", args.value("--out", "plot.pdf"));
        std::string ext = fs::path(out).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        const bool png = (ext == ".png");
        // PNG is raster, so render it supersampled (default 3x) to keep text and
        // thin lines crisp; PDF/SVG are vector and need no scaling. --scale tunes it.
        double pngScale = 1.0;
        if (png) {
            const std::string sv = args.value("--scale", "");
            pngScale = sv.empty() ? 3.0 : std::strtod(sv.c_str(), nullptr);
            if (pngScale < 1.0) pngScale = 1.0;
        }
        // Drawn by draw::Context (no library); the PDF carries its creation
        // date, SOURCE_DATE_EPOCH if set (the reproducible-builds convention):
        // the same data then give the same bytes.
        const draw::Format fmt = png ? draw::Format::Png : ext == ".svg" ? draw::Format::Svg : draw::Format::Pdf;
        auto cr = std::make_unique<draw::Context>(fmt, png ? std::round(W * pngScale) : W,
                                                  png ? std::round(H * pngScale) : H, draw::embeddedFonts());
        if (png) cr->scale(pngScale, pngScale);  // draw in points; pixels follow
        cr->set_source_rgb(1, 1, 1);
        cr->paint();
        // Proportional sans for text, monospaced for numbers (tabular digits
        // keep stacked tick values column-aligned). Switch with these helpers.
        auto useSans = [&] { cr->set_font(draw::FontId::Sans); };
        auto useMono = [&] { cr->set_font(draw::FontId::Mono); };
        useSans();

        // Resolve each analog axis's unit label up front (spec ylabel, else derived
        // from the traces' shared unit -- the user's chosen unit, never auto-rescaled).
        // The unit + axis title now live INSIDE the box, so the left margin is just the
        // rotated y-tick column: a fixed width, independent of the tick values -> two
        // figures with the same setup are laid out identically (deterministic).
        for (LAxis& ax : axes) {
            if (ax.type == "digital" || ax.analog.empty() || !ax.ylabel.empty()) continue;
            const std::string u = ax.analog.front().col.unit;
            bool same = true;
            for (const LTrace& tr : ax.analog) if (tr.col.unit != u) { same = false; break; }
            if (same) ax.ylabel = axisLabelForUnit(u);
        }
        // Header band: source files left, title centre, capture time right. An empty
        // title (paper figures) drops the centre and just keeps the two side items.
        const std::string title = spec.getString("title", ref_record);
        std::string cfgName, datName;
        if (const Json* src = metaOf(ref_record).getValue("source")) {
            cfgName = fs::path(src->getString("cfg", "")).filename().string();
            if (const std::string cff = src->getString("cff", ""); !cff.empty()) {
                cfgName = fs::path(cff).filename().string();
                src = nullptr;  // one file: no separate .dat to name
            }
            if (src && cfgName.empty()) cfgName = fs::path(src->getString("file", "")).filename().string();  // a .CEV
            if (src) datName = fs::path(src->getString("dat", "")).filename().string();
            if (src && cfgName.empty()) cfgName = fs::path(src->getString("pl4", "")).filename().string();
        }
        std::string srcLine = cfgName;
        if (!datName.empty()) srcLine += (srcLine.empty() ? "" : "  \xc2\xb7  ") + datName;
        std::string ts = t0_iso.empty() ? std::string("n/a") : t0_iso;  // trim to ms
        if (const auto dot = ts.find('.'); dot != std::string::npos && ts.size() > dot + 4) ts = ts.substr(0, dot + 4);
        // a run with no date (a .pl4) says nothing rather than "n/a"
        const std::string tsLine = t0_iso.empty() ? std::string()
                                 : ts + (x_ref == "zero" ? "  (t = 0)" : use_trig ? "  (trigger)" : "  (start)");

        // Header band is optional: a paper figure usually carries the provenance in
        // the LaTeX caption instead, so the user can suppress it entirely.
        const bool showHeader = spec.getBool("header", true) && !args.has("--no-header");
        // The faint gridlines are optional too: a paper figure with few curves
        // reads better without them. The x ticks then show as short marks on
        // the bottom edge of each box (the y ruler already has its own).
        const bool showGrid = spec.getBool("grid", true) && !args.has("--no-grid");
        // ...and by direction: "grid_x" are the vertical lines at the time
        // ticks, "grid_y" the horizontal ones at the value ticks.
        // Where a y-tick value sits in its gutter: "right" (default) puts it
        // against the ruler, a constant small gap from its tick whatever its
        // length; "left" is the older column flush with the page edge, which
        // leaves short values far from their ticks.
        const bool tickRight = spec.getString("ytick_align", "right") != "left";
        const bool showGridX = showGrid && spec.getBool("grid_x", true);
        const bool showGridY = showGrid && spec.getBool("grid_y", true);

        // Two separate things:
        //  - label gutters (gL/gR/gB/gT): intrinsic space the engine needs for the
        //    rotated y-ticks, frame, x-tick numbers and (optional) header band;
        //  - outer margin (layout): user-controlled whitespace AROUND the content,
        //    per side, default 0 (figure flush to the canvas). `page.margins` =
        //    [L,R,T,B] or a single uniform number; values are in points (1 cm = 28.35).
        double mL = 0, mR = 0, mT = 0, mB = 0;
        const std::vector<double> mg = page.getDoubleArray("margins");
        if (mg.size() >= 4) { mL = mg[0]; mR = mg[1]; mT = mg[2]; mB = mg[3]; }
        else if (mg.size() == 1) { mL = mR = mT = mB = mg[0]; }
        else { mL = mR = mT = mB = page.getDouble("margin", 0.0); }

        // The values written on an axis, and how each is written: used for the
        // gutter (--ydigits auto) and for drawing.
        auto axisTicks = [](const LAxis& ax) {
            std::vector<double> yt;
            if (ax.asinh) {
                // zero, and the powers of ten from the first above 2 asinh_k
                // (closer to zero, where the axis is linear, they would crowd)
                yt.push_back(0.0);
                const double d0 = std::pow(10.0, std::ceil(std::log10(2.0 * ax.asinh_k)));
                for (double d = d0; d <= std::max(std::abs(ax.ymin), std::abs(ax.ymax)) * 1.0001; d *= 10.0) {
                    if (d <= ax.ymax) yt.push_back(d);
                    if (-d >= ax.ymin) yt.push_back(-d);
                }
                std::vector<double> in;
                for (double v : yt) if (v >= ax.ymin && v <= ax.ymax) in.push_back(v);
                std::sort(in.begin(), in.end());
                return in;
            }
            // a spacing asked for, in the unit shown
            if (ax.ystep > 0.0) {
                const double k = ax.yscale > 0.0 ? ax.yscale : 1.0;
                const double lo = ax.ymin * k, hi = ax.ymax * k;
                std::vector<double> t;
                for (double v = std::ceil(lo / ax.ystep - 1e-9) * ax.ystep; v <= hi + 1e-9 * ax.ystep;
                     v += ax.ystep)
                    t.push_back(std::abs(v) < 1e-12 ? 0.0 : v / k);
                return t;
            }
            // round numbers in the unit shown (value * yscale), not in the
            // stored one: V shown in pu gets 0.5, 1, 1.5, not 0.5325
            if (ax.yscale > 0.0 && ax.yscale != 1.0) {
                std::vector<double> t = niceTicks(ax.ymin * ax.yscale, ax.ymax * ax.yscale, 5);
                for (double& v : t) v /= ax.yscale;
                return t;
            }
            return niceTicks(ax.ymin, ax.ymax, 5);
        };
        auto tickLabel = [](const LAxis& ax, double v) {
            std::string s = fmtTick(v * ax.yscale);
            if (ax.asinh && std::abs(v * ax.yscale) >= 1e6)
                s = fmtTick(v * ax.yscale / 1e6) + "M";      // 1M, 10M
            else if (ax.asinh && std::abs(v * ax.yscale) >= 1000.0)
                s = fmtTick(v * ax.yscale / 1000.0) + "k";   // decades: 1k, 10k
            return s;
        };
        auto unitLeftOfZero = [&](const LAxis& ax) {
            return ruler && ax.type == "analog" && !ax.analog.empty() && ax.legend_at == "right" && !ax.ylabel.empty()
                && spec.getString("frame", "box") == "axes";
        };
        // "U/kV" -> "kV": what follows the last slash, or all of it
        auto unitAlone = [](const std::string& l) {
            const auto k = l.rfind('/');
            return k == std::string::npos ? l : l.substr(k + 1);
        };
        double gL = 1.0 * t;
        if (ruler) {
            // Gutter = left pad + N digits + gap + the longest tick mark. Fixed
            // for a given digit budget, so two figures lay out identically.
            useMono(); cr->set_font_size(fTick);
            draw::TextExtents ce; cr->get_text_extents("0", ce);
            const double charW = ce.x_advance > 0 ? ce.x_advance : ce.width;
            useSans();
            double numW = ydigits * charW;
            if (ydAuto) {
                numW = 0.0;
                useMono(); cr->set_font_size(fTick);
                for (const LAxis& ax : axes) {
                    if (ax.type == "digital" || ax.analog.empty()) continue;
                    for (double v : axisTicks(ax)) {
                        draw::TextExtents te; cr->get_text_extents(tickLabel(ax, v), te);
                        numW = std::max(numW, te.x_advance);
                        if (ax.has_right) {
                            cr->get_text_extents(fmtTick(v * ax.ratio2 * ax.yscale2), te);
                            numW = std::max(numW, te.x_advance);
                        }
                    }
                }
                useSans();
            }
            gL = 0.3 * t + numW + 0.3 * t + 0.80 * t;  // last term = major tick length
            if (ydAuto) {
                // what else sits in the gutter, flush right: the axis labels
                // (above the numbers) and "t/unit" (below them)
                cr->set_font_size(fLab);
                for (const LAxis& ax : axes) {
                    if (ax.ylabel.empty()) continue;
                    draw::TextExtents te; cr->get_text_extents(ax.ylabel, te);
                    gL = std::max(gL, 0.3 * t + te.x_bearing + te.width + std::max(1.0, 0.4 * t));
                }
                useMono(); cr->set_font_size(fTick);
                draw::TextExtents te; cr->get_text_extents(xlab, te);
                gL = std::max(gL, 0.3 * t + te.x_advance + 0.80 * t + 0.35 * t);
                useSans();
            }
            // Without boxes and with the legend beside them, an axis's unit alone
            // (kV of U/kV) heads its numbers' column, at the top of the scale.
            if (tickRight && spec.getString("frame", "box") == "axes")
                for (const LAxis& ax : axes) {
                    if (!unitLeftOfZero(ax)) continue;
                    useSans(); cr->set_font_size(fLab);
                    draw::TextExtents tu; cr->get_text_extents(unitAlone(ax.ylabel), tu);
                    gL = std::max(gL, 0.3 * t + tu.x_advance + 0.35 * t + 0.80 * t);
                }
        }
        // A digital row's name goes left of its box, flush right against it, on
        // the row's line: inside the box a bar that starts early covered it.
        // The gutter is as wide as the longest name, for all the boxes.
        {
            cr->set_font_size(fDig);
            double nameW = 0.0;
            for (const LAxis& ax : axes) {
                if (ax.type != "digital") continue;
                for (const LDig& d : ax.digital) {
                    draw::TextExtents te; cr->get_text_extents(d.label, te);
                    nameW = std::max(nameW, te.x_advance);
                }
            }
            if (nameW > 0) gL = std::max(gL, 0.3 * t + nameW + 0.45 * t);
        }
        // A right-hand scale on any axis takes a gutter like the left one, for all
        // the boxes (they share their edges).
        bool anyRight = false;
        for (const LAxis& ax : axes) anyRight = anyRight || ax.has_right;
        // Each digital row's active intervals, as the old event reports print
        // them: ":102-220:315-320", in the units of the x axis, rounded to what
        // a sample can tell. They take a gutter on the right.
        double spanW = 0.0;
        for (LAxis& ax : axes) {
            if (ax.type != "digital" || !ax.spans) continue;
            for (LDig& d : ax.digital) {
                const double s0 = std::max(d.d0, px0), s1 = std::min(d.d1, px1);
                auto fmt = [&](double v) {
                    char b[32]; std::snprintf(b, sizeof b, "%.4g", std::round((v - tref) * scale * 10.0) / 10.0);
                    return std::string(b);
                };
                int state = d.initial; double seg = s0;
                std::string out;
                for (const auto& [tt, st] : d.trans) {
                    if (tt <= s0) { state = st; continue; }
                    if (tt >= s1) break;
                    if (state == 0 && st != 0) seg = tt;
                    else if (state != 0 && st == 0) out += ":" + fmt(seg) + "-" + fmt(tt);
                    state = st;
                }
                if (state != 0) out += ":" + fmt(seg) + "-" + fmt(s1);
                d.spans = out;
                useMono(); cr->set_font_size(fDig);
                draw::TextExtents te; cr->get_text_extents(out, te);
                spanW = std::max(spanW, te.x_advance);
                useSans();
            }
        }
        // A band's label (a zone and its reach, "forward") goes right of its box,
        // after a short tick: it takes a gutter too, as wide as the longest.
        double bandW = 0.0;
        useMono(); cr->set_font_size(fDig);
        for (const LAxis& ax : axes)
            for (const LAxis::Band& b : ax.bands)
                if (!b.label.empty()) {
                    draw::TextExtents te; cr->get_text_extents(b.label, te);
                    bandW = std::max(bandW, te.x_advance + 0.9 * t);
                }
        useSans();
        // A legend beside its box ("legend_at": "right") takes a gutter as wide as
        // the widest of those columns, for all the boxes.
        const double lgMarkW = 1.8 * t, lgMtGap = 0.55 * t;
        double legW = 0.0;
        cr->set_font_size(fLab);
        // Without boxes, the column beside them starts with the axis's unit, and
        // the time's unit goes at the foot of it, after the time axis.
        const bool unboxedFig = spec.getString("frame", "box") == "axes";
        for (const LAxis& ax : axes) {
            if (ax.legend_at != "right" || ax.type != "analog" || ax.analog.empty()) continue;

            for (const LTrace& tr : (ax.has_legend ? ax.legend : ax.analog)) {
                if (tr.label.empty()) continue;
                draw::TextExtents te; cr->get_text_extents(tr.label, te);
                legW = std::max(legW, lgMarkW + lgMtGap + te.x_advance);
            }
        }
        const double gR = std::max({anyRight ? gL : 0.6 * lw, spanW > 0 ? spanW + 0.8 * t : 0.0,
                                    bandW > 0 ? bandW + 0.3 * t : 0.0,
                                    legW > 0 ? legW + (anyRight ? gL : 0.0) + 1.0 * t : 0.0}), gB = 1.5 * t;
        const double L = mL + gL, R = mR + gR, B = mB + gB;
        // the header and the facts take the page's width, not the boxes'
        // (a gutter on the right, for the spans of the digital rows, is not theirs)
        const double hdrR = W - mR - 0.3 * t;
        const double avail = hdrR - L;
        const bool titleEmpty = title.empty();
        // Does the whole band fit on one line? The title is centred, so the
        // source (left) and the time (right) must each fit in their half beside it
        useMono(); cr->set_font_size(fTitle); draw::TextExtents tt; cr->get_text_extents(title, tt);
        cr->set_font_size(fHead); draw::TextExtents ls, rs;
        cr->get_text_extents(srcLine, ls); cr->get_text_extents(tsLine, rs);
        const bool oneLine = titleEmpty || tt.width + 2.0 * (std::max(ls.width, rs.width) + 2.0 * t) <= avail;
        const int factRows = facts.empty() ? 0 : (static_cast<int>(facts.size()) + factCols - 1) / factCols;
        const double factLine = 1.25 * fHead, factH = factRows ? factRows * factLine + 0.9 * t : 0.0;
        const double gT = (showHeader ? (oneLine ? 3.4 * t : 5.0 * t) : 1.3 * t) + factH;
        const double soeBandH = anySoe ? 1.9 * t : 0.0;  // SOE line above the digital strip
        const double Tm = mT + gT;

        // Stacked layout: axes with an explicit rect use it; the rest share the
        // remaining vertical space split by their height weights.
        // "xmarks": [{"at": x, "label": "BUS3"}] -- a thin vertical line through
        // every axis at x (in the units shown on the x axis), its label rotated
        // above the first axis, in a band reserved for the longest one
        struct XMark { double at; std::string label; };
        std::vector<XMark> xmarks;
        if (const Json* mj = spec.getValue("xmarks"); mj && mj->isArray())
            for (const Json& m : mj->arrayItems())
                xmarks.push_back({m.getDouble("at", 0.0), m.getString("label", "")});
        double xmBand = 0.0;
        if (!xmarks.empty()) {
            cr->set_font_size(fTick);
            for (const XMark& m : xmarks) {
                draw::TextExtents te; cr->get_text_extents(m.label, te);
                xmBand = std::max(xmBand, te.x_advance);
            }
            xmBand += 0.6 * t;
        }
        const double areaTop = Tm + xmBand, areaBot = H - B, areaL = L, areaR = W - R;
        double weightSum = 0; int autoCount = 0;
        for (const LAxis& ax : axes) if (!ax.has_rect) { weightSum += std::max(0.01, ax.height); ++autoCount; }
        // "frame": "box" (the default), each axis in its rectangle; "axes", no
        // rectangle: the scale's line on the left, the time axis through zero
        // (at the foot where zero is not shown), and the axes closer together.
        const std::string frame = spec.getString("frame", "box");
        if (frame != "box" && frame != "axes")
            throw std::runtime_error("frame: \"" + frame + "\": box or axes");
        const bool boxed = frame == "box";
        auto unitBeside0 = [&](const LAxis& ax) { return tickRight && unitLeftOfZero(ax); };
        const double gap = boxed ? 1.5 * t : 0.6 * t;
        int firstDigAi = -1;
        for (std::size_t i = 0; i < axes.size(); ++i)
            if (!axes[i].has_rect && axes[i].type == "digital") { firstDigAi = static_cast<int>(i); break; }
        const bool soeBand = anySoe && firstDigAi >= 0;
        const double autoH = (areaBot - areaTop) - gap * std::max(0, autoCount - 1) - (soeBand ? soeBandH : 0.0);
        double cursor = areaTop;
        double soeBandY = areaTop;  // baseline anchor for the SOE line (set when the band is reserved)

        // Draw the header. Title in mono (technical), provenance in mono gray.
        // In a narrow column the strings can exceed the width, so shrink the type
        // to fit (down to a floor) rather than overflow/overlap.
        useMono();
        auto fitSize = [&](const std::string& s, double base, double maxw) {
            cr->set_font_size(base); draw::TextExtents e; cr->get_text_extents(s, e);
            return (e.width <= maxw || e.width <= 0) ? base : std::max(0.8 * t, base * maxw / e.width);
        };
        if (!showHeader) {
            // no header band
        } else if (oneLine) {
            const double by = mT + 1.4 * t;  // raised toward the top, clear of the cursor labels
            // Shrink the side items so source (left) + time (right) never collide.
            const double pf = fitSize(srcLine + "      " + tsLine, fHead, avail);
            cr->set_font_size(pf); cr->set_source_rgb(0.4, 0.4, 0.4);
            draw::TextExtents re; cr->get_text_extents(tsLine, re);
            cr->move_to(areaL, by); cr->show_text(srcLine);
            cr->move_to(hdrR - re.width, by); cr->show_text(tsLine);
            if (!titleEmpty) {
                cr->set_font_size(fTitle); cr->set_source_rgb(0.1, 0.1, 0.1);
                cr->move_to((areaL + hdrR) / 2 - tt.width / 2, by); cr->show_text(title);
            }
        } else {
            cr->set_source_rgb(0.1, 0.1, 0.1);
            cr->set_font_size(fitSize(title, fTitle, avail));
            cr->move_to(areaL, mT + 2.3 * t); cr->show_text(title);
            // Provenance line: shrink so source (left) and time (right) never collide.
            const double pf = fitSize(srcLine + "    " + tsLine, fHead, avail);
            cr->set_font_size(pf); cr->set_source_rgb(0.4, 0.4, 0.4);
            draw::TextExtents re; cr->get_text_extents(tsLine, re);
            cr->move_to(areaL, mT + 4.2 * t); cr->show_text(srcLine);
            cr->move_to(hdrR - re.width, mT + 4.2 * t); cr->show_text(tsLine);
        }
        // the facts block: columns of "KEY : value", the keys of a column
        // padded to its longest, like the summary at the top of an event report
        if (factRows) {
            const double y0 = mT + gT - factH + 0.2 * t + fHead;
            // the lines of each column, keys padded to the column's longest
            std::vector<std::vector<std::string>> lines(factCols);
            for (int c = 0; c < factCols; ++c) {
                std::size_t kw = 0;
                for (int r = 0; r < factRows; ++r) {
                    const std::size_t i = static_cast<std::size_t>(c * factRows + r);
                    if (i < facts.size() && !facts[i].v.empty()) kw = std::max(kw, facts[i].k.size());
                }
                for (int r = 0; r < factRows; ++r) {
                    const std::size_t i = static_cast<std::size_t>(c * factRows + r);
                    if (i >= facts.size()) break;
                    std::string line = facts[i].k;
                    line.resize(kw, ' ');
                    // an item with no value is a heading: its key alone
                    lines[c].push_back(facts[i].v.empty() ? facts[i].k : line + " : " + facts[i].v);
                }
            }
            // each column as wide as its longest line; the type shrunk until
            // they all fit across, with a gap between them
            auto widths = [&](double fs) {
                cr->set_font_size(fs);
                std::vector<double> w(factCols, 0.0);
                for (int c = 0; c < factCols; ++c)
                    for (const std::string& l : lines[c]) {
                        draw::TextExtents te; cr->get_text_extents(l, te);
                        w[c] = std::max(w[c], te.x_advance);
                    }
                return w;
            };
            double fs = fHead;
            std::vector<double> w = widths(fs);
            const double gapMin = 1.5 * t;
            double total = 0; for (double v : w) total += v;
            if (total + gapMin * (factCols - 1) > avail && total > 0) {
                fs *= (avail - gapMin * (factCols - 1)) / total;
                w = widths(fs); total = 0; for (double v : w) total += v;
            }
            const double gap = factCols > 1 ? std::max(gapMin, (avail - total) / (factCols - 1)) : 0.0;
            double x = areaL;
            cr->set_font_size(fs); cr->set_source_rgb(0.1, 0.1, 0.1);
            for (int c = 0; c < factCols; ++c) {
                for (std::size_t r = 0; r < lines[c].size(); ++r) {
                    cr->move_to(x, y0 + static_cast<double>(r) * factLine);
                    cr->show_text(lines[c][r]);
                }
                x += w[c] + gap;
            }
        }
        useSans();

        for (std::size_t ai = 0; ai < axes.size(); ++ai) {
            LAxis& ax = axes[ai];
            double ax0, ay0, ax1, ay1;
            if (ax.has_rect) { ax0 = ax.rect[0]; ay0 = ax.rect[1]; ax1 = ax.rect[0] + ax.rect[2]; ay1 = ax.rect[1] + ax.rect[3]; }
            else {
                if (soeBand && static_cast<int>(ai) == firstDigAi) { soeBandY = cursor + soeBandH - 0.7 * t; cursor += soeBandH; }
                const double h = autoH * std::max(0.01, ax.height) / weightSum;
                ax0 = areaL; ax1 = areaR; ay0 = cursor; ay1 = cursor + h;
                cursor = ay1 + gap;
            }
            const bool bottom = (ai + 1 == axes.size());
            auto PX = [&](double ms) { return ax0 + (ms - xmin) / (xmax - xmin) * (ax1 - ax0); };

            // Reserve just one text line at the top for the title + legend; data
            // (and the grid) start right below it.
            // (the strip is kept for the unit, at its left, when the legend is not
            // in it: the unit would sit on the scale's first marks)
            const bool hasTopLabel = !ax.title.empty() ||
                (ax.type == "analog" && !ax.analog.empty() && (ax.legend_at == "top" || (!ax.ylabel.empty() && !unitBeside0(ax))));
            // Without a box, and with only the unit up there, the strip is the
            // unit's height: nothing frames it, and the scale's marks start under it.
            // (with the legend beside the box, the unit heads that column instead)
            const bool unitBeside = unitBeside0(ax);
            const bool unitOnly = !boxed && !unitBeside && ax.title.empty() && ax.legend_at != "top" && !ax.ylabel.empty();
            const double drawTop = ay0 + (unitOnly ? 1.1 * t : hasTopLabel ? 2.0 * t : 0.45 * t);
            // (the unit alone, at the top of the scale: its middle, and the
            // half height within which a tick's number gives way to it)
            const double unitY = drawTop + 0.45 * fLab, unitHalf = 0.95 * fLab;

            // the marks: a line through this axis, the labels above the first one
            for (const XMark& m : xmarks) {
                if (m.at < xmin || m.at > xmax) continue;
                const double x = PX(m.at);
                cr->set_source_rgb(0.72, 0.72, 0.72); cr->set_line_width(0.8 * lw);
                cr->move_to(x, ai == 0 ? ay0 : drawTop); cr->line_to(x, ay1); cr->stroke();
                if (ai != 0 || m.label.empty()) continue;
                cr->set_font_size(fTick); useSans();
                draw::TextExtents te; cr->get_text_extents(m.label, te);
                cr->save();
                cr->move_to(x + 0.35 * te.height, ay0 - 0.3 * t);
                cr->rotate(-std::numbers::pi / 2.0);
                cr->set_source_rgb(0.2, 0.2, 0.2); cr->show_text(m.label);
                cr->restore();
            }
            // X grid + (bottom axis) tick labels. Numbers match the cursor labels
            // exactly (JetBrains Mono, dark gray) so all numerals look alike.
            cr->set_font_size(fTick); useMono();
            const std::vector<double> xt = niceTicks(xmin, xmax, 8);
            for (std::size_t k = 0; k < xt.size(); ++k) {
                const double x = PX(xt[k]);
                if (showGridX) {
                    cr->set_source_rgb(0.91, 0.91, 0.91); cr->set_line_width(lw);
                    cr->move_to(x, drawTop); cr->line_to(x, ay1); cr->stroke();
                } else {
                    cr->set_source_rgb(0.2, 0.2, 0.2); cr->set_line_width(lw);
                    cr->move_to(x, ay1 - 0.5 * t); cr->line_to(x, ay1); cr->stroke();
                }
                if (!bottom) continue;
                cr->set_source_rgb(0.2, 0.2, 0.2);
                if (k == 0 && !ruler) {
                    // Rotated style: the leftmost tick value (window start) is
                    // uninformative, so the "t/unit" label takes its place, pinned
                    // to the bottom-left corner in the tick font (mono, fTick).
                    cr->move_to(ax0, ay1 + 1.25 * t); cr->show_text(xlab);
                } else {
                    // Ruler style shows every tick value (including the leftmost):
                    // "t/unit" no longer sits here, it moves to the left gutter below.
                    const std::string s = fmtTick(xt[k]);
                    draw::TextExtents te; cr->get_text_extents(s, te);
                    // A value centred on its tick, except where that would run
                    // past the box: the last one is then flush with the right
                    // edge, so the figure needs no margin for it (and the box
                    // keeps the full width).
                    double tx = x - te.width / 2;
                    if (tx + te.x_advance > ax1) tx = ax1 - te.x_advance;
                    cr->move_to(tx, ay1 + 1.1 * t); cr->show_text(s);
                }
            }
            // Ruler style: "t/unit" lives in the left gutter, left-aligned with the
            // horizontal y-tick values above it (same column, same baseline as the
            // x-tick row).
            if (bottom && ruler && unboxedFig && legW > 0) {
                // after the time axis, in the legends' column
                cr->set_source_rgb(0.2, 0.2, 0.2);
                cr->move_to(ax1 + (anyRight ? gL : 0.0) + 0.8 * t, ay1 + 1.1 * t);
                cr->show_text(unitAlone(xlab));
            } else if (bottom && ruler) {
                cr->set_source_rgb(0.2, 0.2, 0.2);
                // on the baseline of the x-tick values, and in the column of the
                // y-tick values (against the ruler when those are)
                const std::string tl = xlab;
                draw::TextExtents tle; cr->get_text_extents(tl, tle);
                cr->move_to(tickRight ? ax0 - 0.80 * t - 0.35 * t - tle.x_advance : mL + 0.3 * t, ay1 + 1.1 * t);
                cr->show_text(tl);
            }
            useSans();

            if (ax.type == "digital") {
                // Classic COMTRADE style: a thin trace line across the full width at
                // each row's center, with a thicker filled bar centered on it over
                // every active (state != 0) interval.
                const int n = static_cast<int>(ax.digital.size());
                for (int k = 0; k < n; ++k) {
                    const LDig& d = ax.digital[k];
                    const double rh = (ay1 - drawTop) / std::max(1, n);
                    const double yc = drawTop + k * rh + rh / 2;
                    const double barH = ax.bar > 0.0 ? std::max(0.6 * lw, rh * ax.bar)
                                                     : std::min(rh - 0.7 * t, std::max(0.7 * t, rh * 0.5));
                    cr->set_source_rgb(d.color.r, d.color.g, d.color.b);
                    cr->set_line_width(0.9 * lw);
                    cr->move_to(ax0, yc); cr->line_to(ax1, yc); cr->stroke();

                    const double s0 = std::max(d.d0, px0), s1 = std::min(d.d1, px1);
                    auto bar = [&](double a, double b) {
                        const double xa = PX((a - tref) * scale), xb = PX((b - tref) * scale);
                        cr->rectangle(xa, yc - barH / 2, std::max(0.6, xb - xa), barH);
                        cr->fill();
                    };
                    cr->set_source_rgba(d.color.r, d.color.g, d.color.b, 0.85);
                    int state = d.initial; double seg = s0;
                    for (const auto& [tt, st] : d.trans) {
                        if (tt <= s0) { state = st; continue; }
                        if (tt >= s1) break;
                        if (state == 0 && st != 0) seg = tt;
                        else if (state != 0 && st == 0) bar(seg, tt);
                        state = st;
                    }
                    if (state != 0) bar(seg, s1);

                    // the name, left of the box, on the row's line (the gutter is
                    // as wide as the longest)
                    cr->set_source_rgb(d.color.r, d.color.g, d.color.b); cr->set_font_size(fDig);
                    draw::TextExtents ne; cr->get_text_extents(d.label, ne);
                    cr->move_to(ax0 - 0.45 * t - ne.x_advance, yc - (ne.y_bearing + ne.height / 2.0));
                    cr->show_text(d.label);
                    if (!d.spans.empty()) {
                        useMono(); cr->set_font_size(fDig); cr->set_source_rgb(0.25, 0.25, 0.25);
                        draw::TextExtents se; cr->get_text_extents(d.spans, se);
                        cr->move_to(ax1 + 0.4 * t, yc - (se.y_bearing + se.height / 2.0));
                        cr->show_text(d.spans);
                        useSans();
                    }
                    // No per-row times: event values live in the landmark band at the
                    // top (durations of interest), drawn once after all axes.
                }
            } else {
                // Data fills the box below the reserved title/legend line.
                auto FY = [&](double v) { return ax.asinh ? std::asinh(v / ax.asinh_k) : v; };
                const double fy0 = FY(ax.ymin), fy1 = FY(ax.ymax);
                // clipped a few axis heights past the box: a value far outside
                // ylim (a ratio whose divisor falls to zero) would otherwise
                // reach coordinates no viewer draws (Cairo's fixed point erased the trace)
                auto AY = [&](double v) {
                    const double y = ay1 - (FY(v) - fy0) / (fy1 - fy0) * (ay1 - drawTop);
                    const double span = 4.0 * (ay1 - drawTop);
                    return std::clamp(y, drawTop - span, ay1 + span);
                };
                // With two scales, each one's numbers and unit take the colour of
                // the first trace that reads on it: the scale says whose it is.
                RGB colL{0.2, 0.2, 0.2}, colR{0.2, 0.2, 0.2};
                if (ax.has_right) {
                    bool gotL = false, gotR = false;
                    for (const LTrace& tr : ax.analog) {
                        if (tr.right && !gotR) { colR = tr.color; gotR = true; }
                        if (!tr.right && !gotL) { colL = tr.color; gotL = true; }
                    }
                }
                cr->set_font_size(fTick); useMono();  // y-tick numbers: match cursor labels
                const std::vector<double> yticks = axisTicks(ax);
                if (ruler) {
                    // Ruler style: faint full-width gridline at each labeled value,
                    // a left-edge "rule" of tick marks at 1/10 of the major step
                    // (three dash lengths: major / mid / minor, like cm / ½cm / mm),
                    // and the value horizontal & LEFT-aligned in the fixed gutter.
                    const double tMaj = 0.80 * t, tMid = 0.48 * t, tMin = 0.26 * t;
                    const double labelX = mL + 0.3 * t;
                    const double majStep = yticks.size() >= 2 ? yticks[1] - yticks[0] : 0.0;
                    for (double v : yticks) {
                        const double y = AY(v);
                        if (showGridY) {
                            cr->set_source_rgb(0.91, 0.91, 0.91); cr->set_line_width(lw);
                            cr->move_to(ax0, y); cr->line_to(ax1, y); cr->stroke();
                        }
                        const std::string s = tickLabel(ax, v);
                        draw::TextExtents te; cr->get_text_extents(s, te);
                        if (unitBeside && std::abs(y - unitY) < unitHalf) continue;  // the unit's place
                        cr->set_source_rgb(colL.r, colL.g, colL.b);
                        cr->move_to(tickRight ? ax0 - tMaj - 0.35 * t - te.x_advance : labelX,
                                    y - (te.y_bearing + te.height / 2.0));
                        cr->show_text(s);
                        if (ax.has_right) {
                            cr->set_source_rgb(colR.r, colR.g, colR.b);
                            // the same tick, read on the right: a mark outside the
                            // box and the value RIGHT-aligned in the right gutter
                            const std::string s2 = fmtTick(v * ax.ratio2 * ax.yscale2);
                            draw::TextExtents t2; cr->get_text_extents(s2, t2);
                            cr->set_line_width(lw);
                            cr->move_to(ax1, y); cr->line_to(ax1 + tMaj, y); cr->stroke();
                            cr->move_to(tickRight ? ax1 + tMaj + 0.35 * t : W - mR - 0.3 * t - t2.x_advance,
                                        y - (t2.y_bearing + t2.height / 2.0));
                            cr->show_text(s2);
                        }
                    }
                    if (ax.asinh) {
                        cr->set_line_width(1.3 * lw); cr->set_source_rgb(0.25, 0.25, 0.25);
                        std::vector<double> decades = yticks;
                        const double dlow = std::pow(10.0, std::ceil(std::log10(2.0 * ax.asinh_k))) / 10.0;
                        decades.push_back(dlow); decades.push_back(-dlow);   // the marks below the first label
                        for (double v : decades) {
                            if (v == 0.0) continue;
                            for (int m = 2; m <= 9; ++m) {
                                const double w = v * m;
                                if (w < ax.ymin || w > ax.ymax) continue;
                                const double y = AY(w);
                                cr->move_to(ax0, y); cr->line_to(ax0 - (m == 5 ? tMid : tMin), y); cr->stroke();
                            }
                        }
                        for (double v : yticks) {
                            const double y = AY(v);
                            cr->move_to(ax0, y); cr->line_to(ax0 - tMaj, y); cr->stroke();
                        }
                    } else if (majStep > 0) {
                        const double minorStep = majStep / 10.0;
                        const long i0 = static_cast<long>(std::ceil(ax.ymin / minorStep - 1e-6));
                        cr->set_line_width(1.3 * lw); cr->set_source_rgb(0.25, 0.25, 0.25);
                        for (long i = i0;; ++i) {
                            const double v = i * minorStep;
                            if (v > ax.ymax + minorStep * 1e-6) break;
                            const long m = ((i % 10) + 10) % 10;
                            const double len = (m == 0) ? tMaj : (m == 5) ? tMid : tMin;
                            const double y = AY(v);
                            cr->move_to(ax0, y); cr->line_to(ax0 - len, y); cr->stroke();
                        }
                    }
                } else {
                    for (double v : yticks) {
                        const double y = AY(v);
                        if (showGridY) {
                            cr->set_source_rgb(0.91, 0.91, 0.91); cr->set_line_width(lw);
                            cr->move_to(ax0, y); cr->line_to(ax1, y); cr->stroke();
                        }
                        cr->set_source_rgb(0.2, 0.2, 0.2);
                        const std::string s = fmtTick(v * ax.yscale);
                        draw::TextExtents te; cr->get_text_extents(s, te);
                        // Rotated 90deg (reads bottom-to-top): the left margin then equals
                        // the text *height* (constant), not its width -- so the figure's
                        // geometry no longer depends on how many digits a value has.
                        cr->save();
                        cr->translate(ax0 - 0.35 * t, y + te.width / 2);
                        cr->rotate(-std::numbers::pi / 2);
                        cr->move_to(0, 0); cr->show_text(s);
                        cr->restore();
                    }
                }
                useSans();
                // Emphasized zero baseline (the horizontal axis through zero) for
                // bipolar signals — zero crossings, polarity, DC offset.
                // (without a box it is the time axis, drawn as the scale's line)
                if (ax.ymin < 0 && ax.ymax > 0) {
                    const double yz = AY(0.0);
                    if (boxed) cr->set_source_rgb(0.55, 0.55, 0.55);
                    else cr->set_source_rgb(0.2, 0.2, 0.2);
                    cr->set_line_width(1.1 * lw);
                    cr->move_to(ax0, yz); cr->line_to(ax1, yz); cr->stroke();
                }
                // a band's label, right of the box at its outer edge (the reach
                // of a zone: its far end), with a short tick
                {
                    // labels too close to read apart are pushed apart, from the top
                    struct BL { double y, ty; const LAxis::Band* b; };
                    std::vector<BL> bl;
                    for (const LAxis::Band& b : ax.bands) {
                        if (b.label.empty()) continue;
                        const double edge = std::abs(b.hi) >= std::abs(b.lo) ? b.hi : b.lo;
                        if (edge < ax.ymin || edge > ax.ymax) continue;
                        bl.push_back({AY(edge), AY(edge), &b});
                    }
                    std::sort(bl.begin(), bl.end(), [](const BL& p, const BL& q) { return p.y < q.y; });
                    const double sep = 1.15 * fDig;
                    for (std::size_t k = 1; k < bl.size(); ++k) bl[k].ty = std::max(bl[k].ty, bl[k - 1].ty + sep);
                    useMono(); cr->set_font_size(fDig); cr->set_line_width(lw);
                    for (const BL& l : bl) {
                        const RGB& c = l.b->color;
                        cr->set_source_rgb(0.3 * c.r, 0.3 * c.g, 0.3 * c.b);
                        cr->move_to(ax1, l.y); cr->line_to(ax1 + 0.4 * t, l.y);
                        cr->line_to(ax1 + 0.7 * t, l.ty); cr->stroke();
                        draw::TextExtents te; cr->get_text_extents(l.b->label, te);
                        cr->move_to(ax1 + 0.9 * t, l.ty - (te.y_bearing + te.height / 2.0));
                        cr->show_text(l.b->label);
                    }
                    useSans();
                }
                cr->save(); cr->rectangle(ax0, ay0, ax1 - ax0, ay1 - ay0); cr->clip();
                for (const LAxis::Shape& sh : ax.shapes) {
                    cr->set_source_rgb(sh.color.r, sh.color.g, sh.color.b);
                    const double x = PX(sh.x), y = AY(sh.y);
                    if (sh.line) {
                        cr->set_line_width(1.6 * lw);
                        if (sh.dash == "dashed") cr->set_dash(std::vector<double>{5.0 * lw, 3.2 * lw}, 0.0);
                        cr->move_to(PX(0.0), AY(0.0)); cr->line_to(x, y); cr->stroke();
                        cr->unset_dash();
                    } else {
                        cr->arc(x, y, 0.45 * fTick, 0, 2 * M_PI); cr->fill();
                    }
                    if (!sh.label.empty()) {
                        useSans(); cr->set_font_size(fTick);
                        cr->move_to(x + 0.7 * fTick, y + 0.35 * fTick); cr->show_text(sh.label);
                    }
                }
                for (const LAxis::Band& b : ax.bands) {
                    const double ya = AY(std::max(b.lo, ax.ymin)), yb = AY(std::min(b.hi, ax.ymax));
                    cr->set_source_rgba(b.color.r, b.color.g, b.color.b, b.alpha);
                    cr->rectangle(ax0, std::min(ya, yb), ax1 - ax0, std::abs(ya - yb));
                    cr->fill();
                }
                for (const LTrace& t : ax.analog) {
                    cr->set_source_rgb(t.color.r, t.color.g, t.color.b); cr->set_line_width(t.width * lw);
                    // a mitred corner of a thick trace reaches past the sample, up to ten
                    // half widths: a sharp peak would be drawn higher than it is
                    cr->set_line_join(draw::Join::Round);
                    // Per-trace dash: a dashed/dotted reference under a solid
                    // result reads at any zoom (overlay comparisons).
                    if (t.dash == "dashed")
                        cr->set_dash(std::vector<double>{5.0 * lw, 3.2 * lw}, 0.0);
                    else if (t.dash == "dotted")
                        cr->set_dash(std::vector<double>{1.1 * t.width * lw, 2.4 * lw}, 0.0);
                    const double step = 1.0 / t.col.sample_rate;
                    if (!t.marker.empty() && t.marker_step <= 0.0) {
                        // A symbol at every sample that holds a value: a column that
                        // is NaN except where something was computed (a relay's
                        // decision, say) shows each computation where it happened.
                        const double r = (t.marker == "dot" ? 0.26 : 0.30) * fTick;
                        for (std::size_t i = t.i0; i < t.i1; ++i) {
                            const double v = t.right ? t.col.values[i] / ax.ratio2 : t.col.values[i];
                            if (!std::isfinite(v)) continue;
                            const double x = PX(XOf(t, i));
                            const double y = AY(v);
                            if (t.marker == "plus") {
                                cr->move_to(x - r, y); cr->line_to(x + r, y);
                                cr->move_to(x, y - r); cr->line_to(x, y + r);
                                cr->stroke();
                            } else if (t.marker == "cross") {
                                cr->move_to(x - r, y - r); cr->line_to(x + r, y + r);
                                cr->move_to(x - r, y + r); cr->line_to(x + r, y - r);
                                cr->stroke();
                            } else {
                                cr->begin_new_sub_path(); cr->arc(x, y, r, 0.0, 6.283185307179586);
                                if (t.marker == "dot") cr->fill(); else cr->stroke();
                            }
                        }
                        cr->unset_dash();
                        continue;
                    }
                    if (!xcol && !t.marker.empty() && t.marker_step > 0.0 && t.i1 > t.i0) {
                        // Spaced symbols: the classic way to show a reference under
                        // a computed curve without hiding either. Hollow circle,
                        // cross or plus, stroked at the trace width.
                        const double r = 0.30 * fTick;
                        const double tfirst = t.col.start + static_cast<double>(t.i0) * step;
                        const double tlast = t.col.start + static_cast<double>(t.i1 - 1) * step;
                        const double w0 = tref + xmin / scale;
                        for (double tm = w0 + t.marker_phase * t.marker_step; tm <= tlast; tm += t.marker_step) {
                            if (tm < tfirst) continue;
                            const std::size_t i = t.i0 + static_cast<std::size_t>(std::llround((tm - tfirst) / step));
                            if (i >= t.i1) break;
                            const double x = PX(XOf(t, i));
                            const double y = AY(t.col.values[i]);
                            if (t.marker == "circle") {
                                cr->begin_new_sub_path(); cr->arc(x, y, r, 0.0, 6.283185307179586);
                            } else if (t.marker == "plus") {
                                cr->move_to(x - r, y); cr->line_to(x + r, y);
                                cr->move_to(x, y - r); cr->line_to(x, y + r);
                            } else {  // cross
                                cr->move_to(x - r, y - r); cr->line_to(x + r, y + r);
                                cr->move_to(x - r, y + r); cr->line_to(x + r, y - r);
                            }
                        }
                        cr->stroke();
                        continue;
                    }
                    bool started = false;
                    auto point = [&](std::size_t i) {
                        const double v = t.right ? t.col.values[i] / ax.ratio2 : t.col.values[i];
                        if (!std::isfinite(v)) { started = false; return; }     // a gap
                        const double x = PX(XOf(t, i));
                        const double y = AY(v);
                        if (!started) { cr->move_to(x, y); started = true; } else cr->line_to(x, y);
                    };
                    const bool timed = t.xv.empty() && t.col.sample_rate > 0.0;
                    const std::size_t i0 = t.i0, i1 = t.i1;
                    cr->set_every_point(timed && rate > 0.0);
                    if (timed && rate > 0.0 && rate < t.col.sample_rate) {
                        // two points of each stretch of 2/rate seconds, counted from
                        // the record's start: the same ones whatever the window
                        const double n = 2.0 * t.col.sample_rate / rate;
                        for (std::size_t i = i0; i < i1;) {
                            const double k = std::floor(static_cast<double>(i) / n);
                            std::size_t lo = i, hi = i, e = i;
                            bool any = false;
                            for (; e < i1 && std::floor(static_cast<double>(e) / n) == k; ++e) {
                                const double v = t.col.values[e];
                                if (!std::isfinite(v)) { if (any) break; lo = hi = e + 1; continue; }
                                if (!any || v < t.col.values[lo]) lo = e;
                                if (!any || v > t.col.values[hi]) hi = e;
                                any = true;
                            }
                            if (any) {
                                if (i == i0 && std::min(lo, hi) != i && std::isfinite(t.col.values[i])) point(i);
                                point(std::min(lo, hi));
                                if (lo != hi) point(std::max(lo, hi));
                                if (e == i1 && std::max(lo, hi) != e - 1) point(e - 1);
                            }
                            if (e < i1 && !std::isfinite(t.col.values[e])) started = false;
                            i = std::max(e, i + 1);
                        }
                    } else {
                        for (std::size_t i = i0; i < i1; ++i) point(i);
                    }
                    cr->stroke();
                    cr->set_every_point(false);
                    cr->unset_dash();
                    cr->set_line_join(draw::Join::Miter);
                }
                cr->restore();
                // The legend: a trace's swatch (its width and dash, or its
                // marker) and its name. A trace with an empty label is drawn
                // but not listed (several curves that one entry already names).
                const double markerW = lgMarkW, lgap = 1.5 * t, mtGap = lgMtGap;
                auto entry = [&](const LTrace& tr, double lx, double ly) {
                    cr->set_source_rgb(tr.color.r, tr.color.g, tr.color.b);
                    const double my = ly - 0.33 * t, mx = lx + 0.5 * markerW, mr = 0.30 * fTick;
                    if (tr.marker == "dot") {
                        cr->begin_new_sub_path(); cr->arc(mx, my, 0.26 * fTick, 0.0, 6.283185307179586); cr->fill();
                    } else if (tr.marker == "circle") {
                        cr->set_line_width(tr.width * lw);
                        cr->begin_new_sub_path(); cr->arc(mx, my, mr, 0.0, 6.283185307179586); cr->stroke();
                    } else if (tr.marker == "plus") {
                        cr->set_line_width(tr.width * lw);
                        cr->move_to(mx - mr, my); cr->line_to(mx + mr, my);
                        cr->move_to(mx, my - mr); cr->line_to(mx, my + mr); cr->stroke();
                    } else if (!tr.marker.empty()) {
                        cr->set_line_width(tr.width * lw);
                        cr->move_to(mx - mr, my - mr); cr->line_to(mx + mr, my + mr);
                        cr->move_to(mx - mr, my + mr); cr->line_to(mx + mr, my - mr); cr->stroke();
                    } else {
                        cr->set_line_width(tr.width * lw);
                        if (tr.dash == "dashed")
                            cr->set_dash(std::vector<double>{5.0 * lw, 3.2 * lw}, 0.0);
                        else if (tr.dash == "dotted")
                            cr->set_dash(std::vector<double>{1.1 * tr.width * lw, 2.4 * lw}, 0.0);
                        cr->move_to(lx, my); cr->line_to(lx + markerW, my); cr->stroke();
                        cr->unset_dash();
                    }
                    cr->set_source_rgb(0.2, 0.2, 0.2);
                    cr->move_to(lx + markerW + mtGap, ly); cr->show_text(tr.label);
                };
                if (!ax.analog.empty() && ax.legend_at == "top") {
                    // one line at the top right of the box, opposite the title,
                    // in the strip kept for them above the data
                    cr->set_font_size(fLab);
                    double total = 0;
                    for (const LTrace& tr : (ax.has_legend ? ax.legend : ax.analog)) {
                        if (tr.label.empty()) continue;
                        draw::TextExtents te; cr->get_text_extents(tr.label, te);
                        total += markerW + mtGap + te.width + lgap;
                    }
                    total -= lgap;  // no trailing gap
                    const double ly = ay0 + 1.4 * t;
                    double lx = ax1 - 0.9 * t - total;
                    for (const LTrace& tr : (ax.has_legend ? ax.legend : ax.analog)) {
                        if (tr.label.empty()) continue;
                        draw::TextExtents te; cr->get_text_extents(tr.label, te);
                        entry(tr, lx, ly);
                        lx += markerW + mtGap + te.width + lgap;
                    }
                } else if (!ax.analog.empty() && ax.legend_at == "right") {
                    // a column beside the box, from its top, one name under the
                    // other (past the right-hand scale, if the axis has one)
                    cr->set_font_size(fLab);
                    const double lx = ax1 + (anyRight ? gL : 0.0) + 0.8 * t;
                    double ly = ay0 + 1.4 * t;

                    for (const LTrace& tr : (ax.has_legend ? ax.legend : ax.analog)) {
                        if (tr.label.empty()) continue;
                        entry(tr, lx, ly);
                        ly += 1.45 * fLab;
                    }
                }
            }

            // Axis frame.
            cr->set_source_rgb(0.2, 0.2, 0.2); cr->set_line_width(1.1 * lw);
            if (boxed) {
                cr->rectangle(ax0, ay0, ax1 - ax0, ay1 - ay0); cr->stroke();
            } else {
                // the scale's line, where there is a scale; the time axis at the
                // foot of the last axis (its numbers are under it), and of an
                // analog axis whose range does not reach zero
                if (ax.type == "analog") { cr->move_to(ax0, drawTop); cr->line_to(ax0, ay1); cr->stroke(); }
                if (bottom || (ax.type == "analog" && !(ax.ymin < 0 && ax.ymax > 0))) {
                    cr->move_to(ax0, ay1); cr->line_to(ax1, ay1); cr->stroke();
                }
            }
            // Top-left labels. Ruler mode: the unit label sits in the LEFT gutter,
            // over the y-tick column (left-aligned with the tick values); the axis
            // title stays inside the box. Rotated mode: both stay inside the box
            // (its gutter is too narrow for a horizontal unit label).
            double labx = ax0 + 0.7 * t;
            const double laby = ay0 + (unitOnly ? 0.75 * t : 1.4 * t);
            if (unitBeside) {
                // the unit alone, at the top of the numbers' column
                const std::string u = unitAlone(ax.ylabel);
                useSans(); cr->set_font_size(fLab);
                draw::TextExtents tu; cr->get_text_extents(u, tu);
                cr->set_source_rgb(0.3, 0.3, 0.3);
                cr->move_to(ax0 - 0.80 * t - 0.35 * t - tu.x_advance, unitY - (tu.y_bearing + tu.height / 2.0));
                cr->show_text(u);
            } else if (!ax.ylabel.empty() && ruler) {
                // Right-aligned against the vertical axis (sits in the gutter, its
                // right edge flush to ax0, above the y-tick column).
                cr->set_source_rgb(0.3, 0.3, 0.3); cr->set_font_size(fLab);
                if (ax.has_right)
                    for (const LTrace& tr : ax.analog)
                        if (!tr.right) { cr->set_source_rgb(tr.color.r, tr.color.g, tr.color.b); break; }
                draw::TextExtents te; cr->get_text_extents(ax.ylabel, te);
                // Keep a clear gap (>= ~1px) between the label and the axis line.
                cr->move_to(ax0 - te.x_bearing - te.width - std::max(1.0, 0.4 * t), laby);
                cr->show_text(ax.ylabel);
            } else if (!ax.ylabel.empty()) {
                cr->set_source_rgb(0.3, 0.3, 0.3); cr->set_font_size(fLab);
                draw::TextExtents te; cr->get_text_extents(ax.ylabel, te);
                cr->move_to(labx, laby); cr->show_text(ax.ylabel);
                labx += te.width + 0.9 * t;
            }
            if (ax.has_right && !ax.ylabel2.empty() && ruler) {
                // the right scale's unit: over its tick column, like the left one
                cr->set_source_rgb(0.3, 0.3, 0.3); cr->set_font_size(fLab);
                for (const LTrace& tr : ax.analog)
                    if (tr.right) { cr->set_source_rgb(tr.color.r, tr.color.g, tr.color.b); break; }
                cr->move_to(ax1 + std::max(1.0, 0.4 * t), laby); cr->show_text(ax.ylabel2);
            }
            if (!ax.title.empty()) {
                cr->set_source_rgb(0.25, 0.25, 0.25); cr->set_font_size(fAxT);
                cr->move_to(labx, laby); cr->show_text(ax.title);
            }
        }

        // Sequence of events: a dashed reference line per distinct instant, plus
        // one horizontal SOE line above the digital strip listing every event in
        // order as "<label><^/_>:<t-rel>" (e.g. hr:TRIP^:10.0), space-separated.
        // Times are relative to the reference (T0); labels stay full so events from
        // different records are unambiguous. No numbering -- the times carry it.
        if (anySoe) {
            auto Xg = [&](double tproj) {
                const double ms = (tproj - tref) * scale;
                return areaL + (ms - xmin) / (xmax - xmin) * (areaR - areaL);
            };
            // Reference line (only when --ref-mark moved it off the trigger).
            if (!refMark.empty() && std::abs(T0 - tref) > meps) {
                const double x = Xg(T0);
                cr->set_source_rgba(0.30, 0.30, 0.30, 0.85); cr->set_line_width(1.1 * lw);
                cr->move_to(x, areaTop); cr->line_to(x, areaBot); cr->stroke();
            }
            auto arrow = [](int e) { return e > 0 ? "\xe2\x86\x91" : "\xe2\x86\x93"; };  // up / down
            auto relStr = [&](double tproj) {
                double v = (tproj - T0) * scale;
                if (std::abs(v) < 1e-9) v = 0.0;
                char b[32]; std::snprintf(b, sizeof(b), "%.1f", v); return std::string(b);
            };
            // Build the flat string once to size the type to the available width.
            std::string flat;
            for (std::size_t i = 0; i < evts.size(); ++i) {
                if (i) flat += "  ";
                flat += evts[i].sig + arrow(evts[i].edge) + ":" + relStr(evts[i].t);
            }
            useSans();
            const double fSoe = fitSize(flat, fLab, areaR - areaL);
            cr->set_font_size(fSoe);
            // One dashed line per distinct instant, broken where it would
            // cross the band's text.
            const double gapTop = soeBandY - 1.05 * fSoe, gapBot = soeBandY + 0.40 * fSoe;
            for (const Instant& in : instants) {
                const double x = Xg(in.t);
                cr->set_source_rgba(0.30, 0.30, 0.30, 0.6); cr->set_line_width(0.8 * lw);
                cr->set_dash(std::vector<double>{3.0 * lw, 3.0 * lw}, 0.0);
                cr->move_to(x, areaTop); cr->line_to(x, gapTop);
                cr->move_to(x, gapBot); cr->line_to(x, areaBot);
                cr->stroke();
                cr->unset_dash();
            }
            double sx = areaL;
            auto tok = [&](const std::string& s, RGB c) {
                draw::TextExtents te; cr->get_text_extents(s, te);
                cr->set_source_rgb(c.r, c.g, c.b); cr->move_to(sx, soeBandY); cr->show_text(s);
                sx += te.x_advance;
            };
            for (std::size_t i = 0; i < evts.size(); ++i) {
                if (i) tok("  ", {0.2, 0.2, 0.2});
                tok(evts[i].sig + arrow(evts[i].edge), evts[i].color);  // label+edge in signal color
                tok(":" + relStr(evts[i].t), {0.2, 0.2, 0.2});          // time in dark
            }
        }

        cr->write(out);

        Json response = cli::ok();
        response.put("output", out);
        response.put("axes", static_cast<double>(axes.size()));
        // what each axis draws: its traces by their labels (a group, one a phase)
        Json drawn = Json::array();
        for (const LAxis& ax : axes) {
            Json names = Json::array();
            for (const LTrace& t : ax.analog) names.push(t.label);
            for (const LDig& d : ax.digital) names.push(d.label);
            drawn.push(names);
        }
        response.put("traces", drawn);
        if (json) return cli::emit(response, true);
        std::cout << "wrote " << out << " (" << axes.size() << " axes)\n";
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "plot"), json);
    }
}

}  // namespace commands
