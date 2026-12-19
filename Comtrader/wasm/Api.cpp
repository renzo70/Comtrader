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
#include <cstdio>
#include <deque>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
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
#include "measure/Pwm.hpp"
#include "store/Store.hpp"
#include "view/Scope.hpp"

int comtraderMain(int argc, char** argv);   // main.cpp

namespace commands {

// The fault locators stay out of the web build.
int locate(const cli::Args& args) {
    return cli::emit(cli::fail("locate is not in the web build", "locate"), args.json());
}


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
        double lo = i > 0 ? d[i - 1] : d[i], hi = lo;
        for (; i < stop; ++i) { lo = std::min(lo, d[i]); hi = std::max(hi, d[i]); }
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
