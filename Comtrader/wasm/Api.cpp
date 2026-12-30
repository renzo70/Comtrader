// The engine of the web page: the commands and the library as one
// WebAssembly module (CMakeLists.txt, target comtrader_engine).
//
// A page talks to it as an agent talks to the command: it runs commands and
// reads their --json (ct_run), on a project held in the module's own file
// system, where the page writes the records' files. What a screen needs at
// every frame has a way of its own, with no text in between: a channel's
// samples where they lie (ct_column, ct_data) and their envelope over the
// columns of the screen (ct_envelope); a live run's samples, written by the
// page where the engine reads them (ct_live_*); and the plot itself, drawn
// here (view/Scope: ct_view_*), so that the page only puts its pixels on a
// canvas.
//
// web/engine.js wraps these for JavaScript.

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <deque>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <emscripten/emscripten.h>

#include "app/Channels.hpp"
#include "app/Cli.hpp"
#include "app/Commands.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "draw/Embedded.hpp"
#include "measure/Envelope.hpp"
#include "calc/Calc.hpp"
#include "measure/Measure.hpp"
#include "measure/Pwm.hpp"
#include "store/Store.hpp"
#include "view/Scope.hpp"

int comtraderMain(int argc, char** argv);   // main.cpp

namespace commands {


// The page is the viewer: it has none to open.
int view(const cli::Args& args) {
    return cli::emit(cli::fail("view is the command that serves this page", "view"), args.json());
}

// A capture reads a run's ring in shared memory: the page follows a run itself.
int capture(const cli::Args& args) {
    return cli::emit(cli::fail("capture is not in the web build: it reads a run's ring on the computer that runs it", "capture"), args.json());
}

}  // namespace commands

namespace {

using ctjson::Json;

struct Kept {
    store::Column col;
    measure::Envelope env;
    // a live run's column: col.values is its room, n the samples in it, and
    // lo, hi all it has shown since its scale was last taken
    bool live = false;
    std::size_t n = 0;
    double lo = 0, hi = 0;
    std::size_t size() const { return live ? n : col.values.size(); }
};

// live columns are numbered from here, apart from the records' (which
// ct_forget lets go while a run goes on)
constexpr int LIVE = 1 << 20;
std::deque<Kept>& lives() {
    static std::deque<Kept> k;
    return k;
}

std::deque<Kept>& kept() {
    static std::deque<Kept> k;
    return k;
}
std::map<std::pair<std::string, std::string>, int>& index() {
    static std::map<std::pair<std::string, std::string>, int> m;
    return m;
}
// the RMS columns made of the records' (ct_rms): (column, samples to a cycle) -> column
std::map<std::pair<int, int>, int>& rmsIndex() {
    static std::map<std::pair<int, int>, int> m;
    return m;
}
// the columns measured from the records' (ct_measured): what is asked -> column
std::map<std::tuple<int, int, int, int, int, double>, int>& measuredIndex() {
    static std::map<std::tuple<int, int, int, int, int, double>, int> m;
    return m;
}
// The phasors of a column, cycle by cycle (measure::phasorSeries): z[k] is
// the one of the cycle that ends at sample first + k * stride. A record's
// are kept (until ct_forget); a run's, for the samples that have just come
// (until ct_live_fresh).
struct Turning {
    std::size_t first = 0, stride = 1, from = 0, to = 0;
    std::vector<std::complex<double>> z;
};
std::map<std::pair<int, double>, Turning>& turnings() {
    static std::map<std::pair<int, double>, Turning> m;
    return m;
}
std::string& lastError() {
    static std::string e;
    return e;
}

Kept* at(int col) {
    if (col >= LIVE) {
        const std::size_t i = static_cast<std::size_t>(col - LIVE);
        return i < lives().size() && lives()[i].live ? &lives()[i] : nullptr;
    }
    if (col < 0 || static_cast<std::size_t>(col) >= kept().size()) return nullptr;
    return &kept()[static_cast<std::size_t>(col)];
}

// The least and the greatest of a column over n columns of t0..t1. A live
// column changes as it goes, so it is gone over (with the sample before
// each column, so that a column meets the one before); a record's has its
// envelope made once (measure/Envelope.hpp).
void envelopeOf(const Kept& k, double t0, double t1, int n, float* out) {
    const double a = (t0 - k.col.start) * k.col.sample_rate, b = (t1 - k.col.start) * k.col.sample_rate;
    if (!k.live) { k.env.columns(a, b, static_cast<std::size_t>(n), out); return; }
    const float nan = std::nanf("");
    for (int i = 0; i < 2 * n; ++i) out[i] = nan;
    const double w = (t1 - t0) / n;
    if (!(w > 0) || k.n == 0) return;
    const double* d = k.col.values.data();
    const double rate = k.col.sample_rate, start = k.col.start;
    long i = std::max(0L, static_cast<long>(std::ceil((t0 - start) * rate - 1e-6)));
    const long end = std::min(static_cast<long>(k.n), static_cast<long>(std::floor((t1 - start) * rate + 1e-6)) + 1);
    for (int c = 0; c < n && i < end; ++c) {
        const long stop = c == n - 1 ? end : std::min(end, static_cast<long>(std::ceil((t0 + (c + 1) * w - start) * rate - 1e-6)));
        if (stop <= i) continue;
        // (a sample that is not there, NaN, is passed over)
        double lo = i > 0 ? d[i - 1] : d[i], hi = lo;
        for (; i < stop; ++i) {
            if (!(lo == lo)) lo = hi = d[i];
            else if (d[i] < lo) lo = d[i];
            else if (d[i] > hi) hi = d[i];
        }
        if (!(lo == lo)) continue;
        out[2 * c] = static_cast<float>(lo);
        out[2 * c + 1] = static_cast<float>(hi);
    }
}

// changes when any column's samples may have
unsigned long& revision() {
    static unsigned long r = 0;
    return r;
}

// what the plot reads of the columns
struct EngineColumns : view::Columns {
    unsigned long revision() const override { return ::revision(); }
    bool has(int id) const override { return at(id) != nullptr; }
    int size(int id) const override { return static_cast<int>(at(id)->size()); }
    double rate(int id) const override { return at(id)->col.sample_rate; }
    double start(int id) const override { return at(id)->col.start; }
    const double* data(int id) const override { return at(id)->col.values.data(); }
    void envelope(int id, double t0, double t1, int n, float* out) const override { envelopeOf(*at(id), t0, t1, n, out); }
    bool live(int id, double& lo, double& hi) const override {
        const Kept* k = at(id);
        if (!k->live) return false;
        lo = k->lo;
        hi = k->hi;
        return true;
    }
};

view::Scope& scope() {
    static view::Scope s;
    return s;
}

}  // namespace

extern "C" {

// Run a command as the command line does. `lines` holds its arguments, one a
// line ("analyze\nsel\n--json"). Returns its exit code; what it prints goes
// out through the module's print and printErr.
EMSCRIPTEN_KEEPALIVE int ct_run(const char* lines) {
    std::vector<std::string> tokens{"comtrader"};
    {
        std::string cur;
        for (const char* p = lines; p != nullptr && *p != '\0'; ++p) {
            if (*p == '\n') {
                tokens.push_back(cur);
                cur.clear();
            } else {
                cur += *p;
            }
        }
        if (lines != nullptr && *lines != '\0') tokens.push_back(cur);
    }
    std::vector<char*> argv;
    for (std::string& s : tokens) argv.push_back(s.data());
    std::streambuf* const out = std::cout.rdbuf();
    int rc = 2;
    try {
        rc = comtraderMain(static_cast<int>(argv.size()), argv.data());
    } catch (const std::exception& ex) {
        std::cout.rdbuf(out);   // a command stopped while it kept the output to itself
        std::cerr << "error: " << ex.what() << '\n';
    } catch (...) {
        std::cout.rdbuf(out);
        std::cerr << "error: the command stopped\n";
    }
    std::cout.flush();
    std::cerr.flush();
    std::fflush(stdout);
    std::fflush(stderr);
    return rc;
}

// A channel of a record of the project in the working directory ("IAW", or
// a sum "IAW+IAX"), in project time: read once and kept. Its handle, or -1
// (ct_error says why). A record whose channels are not in the store yet has
// them all written to it first.
EMSCRIPTEN_KEEPALIVE int ct_column(const char* record, const char* channel) {
    try {
        const std::pair<std::string, std::string> key{record, channel};
        if (const auto it = index().find(key); it != index().end()) return it->second;
        std::optional<app::Project> project = app::Project::discover();
        if (!project) throw std::runtime_error("no project in the working directory");
        Json meta = cmdutil::metaFromStore(*project, key.first);
        store::Column col;
        try {
            col = cmdutil::readColumnProj(*project, key.first, meta, key.second);
        } catch (const std::exception&) {
            if (!store::hasColumn(meta, key.second)) throw;
            commands::storeEveryChannel(project, key.first);
            meta = cmdutil::metaFromStore(*project, key.first);
            col = cmdutil::readColumnProj(*project, key.first, meta, key.second);
        }
        kept().emplace_back();
        Kept& k = kept().back();
        k.col = std::move(col);
        k.env = measure::Envelope(k.col.values);
        const int id = static_cast<int>(kept().size()) - 1;
        index()[key] = id;
        return id;
    } catch (const std::exception& ex) {
        lastError() = ex.what();
        return -1;
    }
}

EMSCRIPTEN_KEEPALIVE const char* ct_error(void) { return lastError().c_str(); }

EMSCRIPTEN_KEEPALIVE int ct_size(int col) {
    const Kept* k = at(col);
    return k != nullptr ? static_cast<int>(k->size()) : 0;
}
EMSCRIPTEN_KEEPALIVE double ct_rate(int col) {
    const Kept* k = at(col);
    return k != nullptr ? k->col.sample_rate : 0.0;
}
EMSCRIPTEN_KEEPALIVE double ct_start(int col) {   // project time of sample 0
    const Kept* k = at(col);
    return k != nullptr ? k->col.start : 0.0;
}
EMSCRIPTEN_KEEPALIVE const char* ct_unit(int col) {
    const Kept* k = at(col);
    return k != nullptr ? k->col.unit.c_str() : "";
}
// The samples, as doubles, where they lie in the module's memory.
EMSCRIPTEN_KEEPALIVE const double* ct_data(int col) {
    const Kept* k = at(col);
    return k != nullptr ? k->col.values.data() : nullptr;
}

// The envelope of a channel over n columns of a screen that shows the
// project time from t0 to t1: out[2k], out[2k+1] the least and the greatest
// of column k (measure/Envelope.hpp), NaN where the channel has no sample.
// Returns the number of samples of the channel in that stretch.
EMSCRIPTEN_KEEPALIVE int ct_envelope(int col, double t0, double t1, int n, float* out) {
    const Kept* k = at(col);
    if (k == nullptr || n <= 0 || out == nullptr) return 0;
    const double a = (t0 - k->col.start) * k->col.sample_rate, b = (t1 - k->col.start) * k->col.sample_rate;
    envelopeOf(*k, t0, t1, n, out);
    const double size = static_cast<double>(k->size());
    const double i0 = std::fmin(std::fmax(std::ceil(a), 0.0), size), i1 = std::fmin(std::fmax(std::ceil(b), 0.0), size);
    return i1 > i0 ? static_cast<int>(i1 - i0) : 0;
}

// Forget every channel kept: the project's records changed. (A live run's
// columns stay: they are the page's.)
EMSCRIPTEN_KEEPALIVE void ct_forget(void) {
    index().clear();
    rmsIndex().clear();
    measuredIndex().clear();
    for (auto it = turnings().begin(); it != turnings().end();) it = it->first.first < LIVE ? turnings().erase(it) : std::next(it);
    kept().clear();
    ++revision();
}

// ---- a live run's columns: room for `cap` samples at `rate`, written by
// the page at ct_data (sample 0 at `start`, n of them: ct_live_set)
EMSCRIPTEN_KEEPALIVE int ct_live_new(int cap, double rate) {
    if (cap <= 0 || !(rate > 0)) return -1;
    lives().emplace_back();
    Kept& k = lives().back();
    k.live = true;
    k.col.values.assign(static_cast<std::size_t>(cap), 0.0);
    k.col.sample_rate = rate;
    return LIVE + static_cast<int>(lives().size()) - 1;
}
EMSCRIPTEN_KEEPALIVE void ct_live_set(int col, int n, double start, double lo, double hi) {
    Kept* k = at(col);
    if (k == nullptr || !k->live) return;
    k->n = std::min(static_cast<std::size_t>(std::max(0, n)), k->col.values.size());
    k->col.start = start;
    k->lo = lo;
    k->hi = hi;
    ++revision();
}
EMSCRIPTEN_KEEPALIVE void ct_live_free(int col) {
    Kept* k = at(col);
    if (k == nullptr || !k->live) return;
    k->live = false;
    std::vector<double>().swap(k->col.values);
    ++revision();
}

// ---- the RMS of a cycle, sample by sample (measure::cycleRms: what a
// figure's "transform": "rms" draws), `cycle` samples to a cycle.
// Of a record's column: a column of its own, made once and kept; its handle,
// or -1.
EMSCRIPTEN_KEEPALIVE int ct_rms(int col, int cycle) {
    const Kept* src = at(col);
    if (src == nullptr || src->live || cycle < 2 || src->size() < static_cast<std::size_t>(cycle)) {
        lastError() = "too short for the RMS of a cycle";
        return -1;
    }
    const std::pair<int, int> key{col, cycle};
    if (const auto it = rmsIndex().find(key); it != rmsIndex().end()) return it->second;
    kept().emplace_back();
    Kept& k = kept().back();
    src = at(col);
    k.col = src->col;
    measure::cycleRms(src->col.values.data(), src->col.values.size(), static_cast<std::size_t>(cycle), 0, src->col.values.size(), k.col.values.data());
    k.env = measure::Envelope(k.col.values);
    const int id = static_cast<int>(kept().size()) - 1;
    rmsIndex()[key] = id;
    return id;
}
// Of a live column, as it comes: the samples from..to-1 of `dst` (a live
// column of the same room) from those of `src`. The page says what `dst`
// holds, as of any live column (ct_live_set).
EMSCRIPTEN_KEEPALIVE void ct_live_rms(int dst, int src, int cycle, int from, int to) {
    Kept* d = at(dst);
    const Kept* s = at(src);
    if (d == nullptr || s == nullptr || !d->live || !s->live || cycle < 1 || from < 0) return;
    const std::size_t n = std::min({s->col.values.size(), d->col.values.size(), static_cast<std::size_t>(std::max(0, to))});
    measure::cycleRms(s->col.values.data(), n, static_cast<std::size_t>(cycle), static_cast<std::size_t>(from), n, d->col.values.data());
}

// ---- measured columns: the phasor of the cycle that ends at each sample
// (measure::phasorSeries with its cosine filter: what `phasor --series`
// writes), and what is made of the phasors of a three-phase set.
//   kind 0: the RMS of the phasor of column a      1: its angle from ref's
//        2, 3, 4: the RMS of the positive, negative and zero sequence of a, b, c
//        5, 6, 7: their angles from ref's
// Angles in degrees; there is none (NaN) where the quantity or the reference
// is under a thousandth of its column's scale. An angle follows the one of
// the sample before, so that one that stands at half a turn is a line and
// not a comb between 180 and -180: it is within -180..180 until it has gone
// 20 degrees past an end, and then it comes in at the other.
namespace {

const Turning* turningOf(int col, double f0, std::size_t from, std::size_t to) {
    const Kept* k = at(col);
    if (k == nullptr || !(f0 > 0) || !(k->col.sample_rate > 0)) return nullptr;
    const std::pair<int, double> key{col, f0};
    auto it = turnings().find(key);
    if (it != turnings().end() && (!k->live || (it->second.from == from && it->second.to == to))) return &it->second;
    const double rate = k->col.sample_rate;
    const std::size_t history = measure::phasorHistory(rate, f0, measure::PhasorFilter::Cosine);
    const std::size_t N = static_cast<std::size_t>(std::lround(rate / f0));
    Turning t;
    t.from = from;
    t.to = to;
    // (a record sampled very fast: some sixty phasors to a cycle are enough)
    t.stride = k->live ? 1 : std::max<std::size_t>(1, N / 64);
    const std::size_t i0 = k->live && from > history ? from - history : 0;
    const std::size_t i1 = k->live ? std::min(to, k->col.values.size()) : k->col.values.size();
    t.first = i0 + history;
    const measure::PhasorSeries ps = measure::phasorSeries(k->col.values, rate, f0, k->col.start, i0, i1, measure::PhasorFilter::Cosine, t.stride);
    t.z.resize(ps.re.size());
    for (std::size_t i = 0; i < t.z.size(); ++i) t.z[i] = {ps.re[i], ps.im[i]};
    return &(turnings()[key] = std::move(t));
}
// the greatest a column has been, either way
double scaleOf(int col) {
    const Kept* k = at(col);
    if (k == nullptr) return 0.0;
    double lo = 0, hi = 0;
    if (k->live) { lo = k->lo; hi = k->hi; }
    else if (!k->env.range(0, k->col.values.size(), lo, hi)) return 0.0;
    const double s = std::max(std::fabs(lo), std::fabs(hi));
    return std::isfinite(s) ? s : 0.0;
}
struct Measured {
    int kind = 0;
    const Turning* a = nullptr;
    const Turning* b = nullptr;
    const Turning* c = nullptr;
    const Turning* ref = nullptr;
    double floor = 0, ref_floor = 0;
    std::size_t n = 0;       // phasors there are of all of them

    bool set(int k, int ca, int cb, int cc, int cref, double f0, std::size_t from, std::size_t to) {
        kind = k;
        if (kind < 0 || kind > 7) return false;
        const bool three = kind >= 2, angle = kind == 1 || kind >= 5;
        a = turningOf(ca, f0, from, to);
        if (a == nullptr) return false;
        n = a->z.size();
        floor = 1e-3 * scaleOf(ca);
        auto also = [&](const Turning*& t, int col) {
            t = turningOf(col, f0, from, to);
            if (t == nullptr || t->first != a->first || t->stride != a->stride) return false;
            n = std::min(n, t->z.size());
            return true;
        };
        if (three && (!also(b, cb) || !also(c, cc))) return false;
        if (angle) {
            if (!also(ref, cref)) return false;
            ref_floor = 1e-3 * scaleOf(cref);
        }
        return true;
    }
    double at(std::size_t i, double before) const {
        static const std::complex<double> turn = std::polar(1.0, 2.0 * 3.14159265358979323846 / 3.0);
        std::complex<double> z = a->z[i];
        if (kind >= 2) {
            const std::complex<double> vb = b->z[i], vc = c->z[i];
            const int which = (kind - 2) % 3;     // positive, negative, zero
            z = which == 0 ? (z + turn * vb + turn * turn * vc) / 3.0
              : which == 1 ? (z + turn * turn * vb + turn * vc) / 3.0
                           : (z + vb + vc) / 3.0;
        }
        const double m = std::abs(z);
        if (kind == 0 || (kind >= 2 && kind <= 4)) return m / std::sqrt(2.0);
        const std::complex<double> r = ref->z[i];
        if (!(m > floor) || !(std::abs(r) > ref_floor) || std::abs(r) == 0) return std::nan("");
        double deg = std::arg(z * std::conj(r)) * 180.0 / 3.14159265358979323846;
        if (std::isnan(before)) return deg;
        deg = before + std::remainder(deg - before, 360.0);
        return deg > 200.0 ? deg - 360.0 : deg < -200.0 ? deg + 360.0 : deg;
    }
};

}  // namespace

// Of a record's columns: a column of its own, made once and kept (it may
// hold fewer samples than they do: ct_size, ct_rate, ct_start say); its
// handle, or -1. b, c and ref count only for the kinds that use them.
EMSCRIPTEN_KEEPALIVE int ct_measured(int kind, int a, int b, int c, int ref, double f0) {
    const bool three = kind >= 2, angle = kind == 1 || kind >= 5;
    if (!three) b = c = -1;
    if (!angle) ref = -1;
    const std::tuple<int, int, int, int, int, double> key{kind, a, b, c, ref, f0};
    if (const auto it = measuredIndex().find(key); it != measuredIndex().end()) return it->second;
    const Kept* src = at(a);
    Measured m;
    if (src == nullptr || src->live || !m.set(kind, a, b, c, ref, f0, 0, 0) || m.n == 0) {
        lastError() = "too short for the phasor of a cycle";
        return -1;
    }
    kept().emplace_back();
    Kept& k = kept().back();
    src = at(a);
    k.col.sample_rate = src->col.sample_rate / static_cast<double>(m.a->stride);
    k.col.start = src->col.start + static_cast<double>(m.a->first) / src->col.sample_rate;
    k.col.unit = angle ? "deg" : src->col.unit;
    k.col.values.resize(m.n);
    for (std::size_t i = 0; i < m.n; ++i) k.col.values[i] = m.at(i, i > 0 ? k.col.values[i - 1] : std::nan(""));
    k.env = measure::Envelope(k.col.values);
    const int id = static_cast<int>(kept().size()) - 1;
    measuredIndex()[key] = id;
    return id;
}
// Of a run's columns, as they come: the samples from..to-1 of `dst` (a live
// column of the same room). The phasors of the samples that have just come
// are made once for all the columns that are made of them: ct_live_fresh
// says that new samples have come (or that the columns have moved).
EMSCRIPTEN_KEEPALIVE void ct_live_fresh(void) {
    for (auto it = turnings().begin(); it != turnings().end();) it = it->first.first >= LIVE ? turnings().erase(it) : std::next(it);
}
EMSCRIPTEN_KEEPALIVE void ct_live_measured(int dst, int kind, int a, int b, int c, int ref, double f0, int from, int to) {
    Kept* d = at(dst);
    const Kept* s = at(a);
    if (d == nullptr || s == nullptr || !d->live || !s->live || from < 0 || to <= from) return;
    const std::size_t end = std::min({s->col.values.size(), d->col.values.size(), static_cast<std::size_t>(to)});
    const std::size_t begin = static_cast<std::size_t>(from);
    double* out = d->col.values.data();
    for (std::size_t i = begin; i < end; ++i) out[i] = std::nan("");
    Measured m;
    if (!m.set(kind, a, b, c, ref, f0, begin, end)) return;
    for (std::size_t i = 0; i < m.n; ++i) {
        const std::size_t at_sample = m.a->first + i;
        if (at_sample >= begin && at_sample < end) out[at_sample] = m.at(i, at_sample > 0 ? out[at_sample - 1] : std::nan(""));
    }
}

// ---- the calculations the page was built with (calc/Calc.hpp, calcs/):
// their names, inputs and outputs, as JSON; `which` below is the place of
// one in that list.
EMSCRIPTEN_KEEPALIVE const char* ct_calcs(void) {
    static std::string text;
    Json list = Json::array();
    for (const comtrader::Entry& e : comtrader::registry()) {
        Json c = Json::object();
        c.put("name", e.info.name);
        c.put("about", e.info.about);
        Json ins = Json::array();
        for (const std::string& i : e.info.inputs) ins.push(Json(i));
        c.put("inputs", ins);
        Json outs = Json::array();
        for (const comtrader::Output& o : e.info.outputs) {
            Json j = Json::object();
            j.put("name", o.name);
            j.put("unit", o.unit);
            outs.push(j);
        }
        c.put("outputs", outs);
        list.push(c);
    }
    text = list.dump();
    return text.c_str();
}
namespace {
comtrader::Setup setupOf(double rate, double f0) {
    comtrader::Setup s;
    s.rate = rate;
    s.f0 = f0 > 0 ? f0 : 0.0;
    s.cycle = f0 > 0 ? static_cast<std::size_t>(std::lround(rate / f0)) : 0;
    return s;
}
const comtrader::Entry* calcAt(int which) {
    return which >= 0 && static_cast<std::size_t>(which) < comtrader::registry().size() ? &comtrader::registry()[static_cast<std::size_t>(which)] : nullptr;
}
// a calculation going on a run's columns: what it remembers is in it
std::deque<std::unique_ptr<comtrader::Calc>>& going() {
    static std::deque<std::unique_ptr<comtrader::Calc>> g;
    return g;
}
}  // namespace
// Over a record's columns (`inputs`, as many as it takes, sampled alike):
// each output a column of its own, kept; their handles in `ids`. 0 when it
// could not (ct_error).
EMSCRIPTEN_KEEPALIVE int ct_calc(int which, const int* inputs, double f0, int* ids) {
    try {
        const comtrader::Entry* e = calcAt(which);
        if (e == nullptr || inputs == nullptr || ids == nullptr) throw std::runtime_error("no such calculation");
        const std::size_t n_in = e->info.inputs.size(), n_out = e->info.outputs.size();
        std::vector<const Kept*> in(n_in);
        for (std::size_t k = 0; k < n_in; ++k) {
            in[k] = at(inputs[k]);
            if (in[k] == nullptr || in[k]->live) throw std::runtime_error("no such channel");
            if (in[k]->size() != in[0]->size() || in[k]->col.sample_rate != in[0]->col.sample_rate || in[k]->col.start != in[0]->col.start)
                throw std::runtime_error(e->info.name + ": its channels are not sampled alike");
        }
        const std::size_t n = in[0]->size();
        std::vector<std::vector<double>> out(n_out, std::vector<double>(n));
        std::vector<double> x(n_in), y(n_out);
        const std::unique_ptr<comtrader::Calc> run = e->make();
        run->start(setupOf(in[0]->col.sample_rate, f0));
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t k = 0; k < n_in; ++k) x[k] = in[k]->col.values[i];
            std::fill(y.begin(), y.end(), comtrader::none);
            run->step(x.data(), y.data());
            for (std::size_t k = 0; k < n_out; ++k) out[k][i] = y[k];
        }
        const double rate = in[0]->col.sample_rate, start = in[0]->col.start;
        for (std::size_t k = 0; k < n_out; ++k) {
            kept().emplace_back();
            Kept& made = kept().back();
            made.col.values = std::move(out[k]);
            made.col.sample_rate = rate;
            made.col.start = start;
            made.col.unit = e->info.outputs[k].unit;
            made.env = measure::Envelope(made.col.values);
            ids[k] = static_cast<int>(kept().size()) - 1;
        }
        return 1;
    } catch (const std::exception& ex) {
        lastError() = ex.what();
        return 0;
    }
}
// On a run's columns, as they come. ct_live_calc_new: a calculation begun
// (its handle, or -1); ct_live_calc_step: the samples from..to-1 of its
// inputs given to it, one after another, and what it gives written in its
// outputs' columns (live columns of the same room); ct_live_calc_free.
// The samples are to be given in order, each once: what the calculation
// remembers is the run so far.
EMSCRIPTEN_KEEPALIVE int ct_live_calc_new(int which, double rate, double f0) {
    const comtrader::Entry* e = calcAt(which);
    if (e == nullptr || !(rate > 0)) return -1;
    try {
        std::unique_ptr<comtrader::Calc> run = e->make();
        run->start(setupOf(rate, f0));
        for (std::size_t i = 0; i < going().size(); ++i)
            if (!going()[i]) { going()[i] = std::move(run); return static_cast<int>(i); }
        going().push_back(std::move(run));
        return static_cast<int>(going().size()) - 1;
    } catch (const std::exception& ex) {
        lastError() = ex.what();
        return -1;
    }
}
EMSCRIPTEN_KEEPALIVE void ct_live_calc_step(int handle, const int* inputs, int n_in, const int* outputs, int n_out, int from, int to) {
    if (handle < 0 || static_cast<std::size_t>(handle) >= going().size() || !going()[static_cast<std::size_t>(handle)]) return;
    if (inputs == nullptr || outputs == nullptr || n_in < 1 || n_out < 1 || from < 0 || to <= from) return;
    comtrader::Calc& run = *going()[static_cast<std::size_t>(handle)];
    std::vector<const double*> in(static_cast<std::size_t>(n_in));
    std::vector<double*> out(static_cast<std::size_t>(n_out));
    std::size_t end = static_cast<std::size_t>(to);
    for (int k = 0; k < n_in; ++k) {
        const Kept* c = at(inputs[k]);
        if (c == nullptr || !c->live) return;
        in[static_cast<std::size_t>(k)] = c->col.values.data();
        end = std::min(end, c->col.values.size());
    }
    for (int k = 0; k < n_out; ++k) {
        Kept* c = at(outputs[k]);
        if (c == nullptr || !c->live) return;
        out[static_cast<std::size_t>(k)] = c->col.values.data();
        end = std::min(end, c->col.values.size());
    }
    std::vector<double> x(in.size()), y(out.size());
    for (std::size_t i = static_cast<std::size_t>(from); i < end; ++i) {
        for (std::size_t k = 0; k < in.size(); ++k) x[k] = in[k][i];
        std::fill(y.begin(), y.end(), comtrader::none);
        run.step(x.data(), y.data());
        for (std::size_t k = 0; k < out.size(); ++k) out[k][i] = y[k];
    }
}
EMSCRIPTEN_KEEPALIVE void ct_live_calc_free(int handle) {
    if (handle >= 0 && static_cast<std::size_t>(handle) < going().size()) going()[static_cast<std::size_t>(handle)].reset();
}

// ---- the phasor of the cycle of a column that ends before sample `end`
// (measure::phasor, as `comtrader phasor --at` measures it): out[0] its RMS,
// out[1] its angle in degrees as of the cycle's first sample. Of a record's
// column or of a live one, as it comes. 0 when there is no whole cycle
// there, or a sample of it is missing.
EMSCRIPTEN_KEEPALIVE int ct_phasor(int col, double f0, int end, double* out) {
    const Kept* k = at(col);
    if (k == nullptr || out == nullptr || !(f0 > 0) || !(k->col.sample_rate > 0)) return 0;
    const long cycle = std::lround(k->col.sample_rate / f0);
    const long i1 = std::min(static_cast<long>(k->size()), static_cast<long>(end));
    if (cycle < 2 || i1 < cycle) return 0;
    for (long i = i1 - cycle; i < i1; ++i) if (std::isnan(k->col.values[static_cast<std::size_t>(i)])) return 0;
    const measure::PhasorResult ph = measure::phasor(k->col.values, k->col.sample_rate, f0, static_cast<std::size_t>(i1 - cycle), static_cast<std::size_t>(i1));
    out[0] = ph.rms;
    out[1] = ph.angle_deg;
    return 1;
}

// ---- the plot (view/Scope.hpp): the scene when it changes, then a frame;
// the frame's pixels (RGBA, ct_view_width x ct_view_height) and where
// things are (ct_view_geometry, JSON). 0 when it could not (ct_error).
EMSCRIPTEN_KEEPALIVE int ct_view_scene(const char* json) {
    try {
        scope().scene(json);
        return 1;
    } catch (const std::exception& ex) {
        lastError() = ex.what();
        return 0;
    }
}
EMSCRIPTEN_KEEPALIVE const unsigned char* ct_view_frame(const char* json) {
    static const EngineColumns cols;
    if (!scope().frame(json, cols, draw::embeddedFonts())) {
        lastError() = scope().error();
        return nullptr;
    }
    return scope().pixels().data();
}
EMSCRIPTEN_KEEPALIVE int ct_view_width(void) { return scope().width(); }
EMSCRIPTEN_KEEPALIVE int ct_view_height(void) { return scope().height(); }
EMSCRIPTEN_KEEPALIVE const char* ct_view_geometry(void) { return scope().geometry().c_str(); }
// the converters' legs among columns of samples (a live run's gates come so):
// `json` {"columns":[{"col":3,"name":"conv.GHA"},...]}, the answer
// {"legs":[{"name","group","up","dn","period"},...]}
EMSCRIPTEN_KEEPALIVE const char* ct_pwm(const char* json) {
    static std::string answer;
    Json legs = Json::array();
    try {
        const Json j = Json::parseObject(json);
        std::vector<measure::PwmChannel> all;
        measure::Transitions tr;
        if (const Json* cs = j.getValue("columns"))
            for (const Json& c : cs->arrayItems()) {
                const Kept* k = at(static_cast<int>(c.getDouble("col", -1)));
                int s0 = 0;
                if (k == nullptr || k->size() < 2 || !measure::isLogic(k->col.values.data(), k->size()) || !measure::edgesOf(k->col.values.data(), k->size(), k->col.start, 1 / k->col.sample_rate, s0, tr)) continue;
                all.push_back({c.getString("name"), measure::pwmPeriod(tr)});
            }
        for (const measure::PwmLeg& l : measure::pwmLegs(all)) {
            Json o = Json::object();
            o.put("name", l.name);
            o.put("group", l.group);
            o.put("up", l.up);
            if (!l.dn.empty()) o.put("dn", l.dn);
            o.put("period", l.period);
            legs.push(o);
        }
    } catch (const std::exception& ex) {
        lastError() = ex.what();
    }
    Json r = Json::object();
    r.put("legs", legs);
    answer = r.dump();
    return answer.c_str();
}
// a converter's leg shown, at an instant: out[0] its duty, out[1] its
// switching frequency, out[2] its state (measure/Pwm.hpp)
EMSCRIPTEN_KEEPALIVE int ct_view_leg(int panel, int leg, double t, double* out) { return scope().leg(panel, leg, t, out) ? 1 : 0; }

}  // extern "C"
