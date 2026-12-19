// comtrader capture: a stretch of a live run, taken when one of its channels
// changes, written in the project as a record like any other (DESIGN §14.4).
//
//     comtrader capture --live NAME --on CH [--above LEVEL] [--pre S] [--post S] [--hold S]
//                       [--freq F] [--v VA,VB,VC --i IA,IB,IC]... [--k0 MAG,DEG | --z1 MAG,DEG --z0 MAG,DEG]
//                       [--trip NAME] [--as BASE] [--follow [--count N]] [--timeout S] [--json]
//
// It watches CH in the ring a real-time program writes (app/LiveRing.hpp):
// the frame where CH takes another value (a breaker, a setpoint) is the
// trigger; with --above, the frame where |CH| goes above LEVEL (a current
// that rises: a recorder's trigger). The stretch is --pre seconds before it,
// taken from the ring, and --post seconds after, waited for. It becomes a
// store in the project, `BASE@T` (T the trigger's time in the run, '_' for
// the point), with its line in history; then `analyze --save` reads it: its
// voltages and currents by their names, or the ones --v and --i say (given
// again for another place: the two ends of a line). Every
// command reads it as it reads any other record.
//
// One capture and done, or, with --follow, one after another until
// interrupted (or N of them): with --json, a line each, which is how an agent
// follows a run. --hold: the time after a trigger in which CH does not
// trigger again (by default --post): the gates of a converter change
// thousands of times a second, and nothing is armed unless named by --on.
// --freq: the system's frequency, declared in the capture; without it analyze
// measures it on the signals.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "app/Cli.hpp"
#include "app/Commands.hpp"
#include "app/Helpers.hpp"
#include "app/LiveRing.hpp"
#include "app/Project.hpp"
#include "core/Json.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
namespace fs = std::filesystem;

#ifdef _WIN32

int capture(const Args& args) {
    return cli::emit(cli::fail("capture reads a live run in shared memory: not on Windows yet", "capture"), args.json());
}

#else

namespace {

volatile std::sig_atomic_t g_stop = 0;
void onStop(int) { g_stop = 1; }

struct Trigger {
    std::uint64_t frame;
    double from, to;
};

double number(const Args& args, const char* flag, double fallback) {
    const std::string v = args.value(flag, "");
    if (v.empty()) return fallback;
    std::size_t used = 0;
    double x = 0.0;
    try {
        x = std::stod(v, &used);
    } catch (const std::exception&) {
        used = 0;
    }
    if (used != v.size() || !std::isfinite(x)) throw std::runtime_error(std::string(flag) + " takes a number, not '" + v + "'");
    return x;
}

// "dd/mm/yyyy,hh:mm:ss.uuuuuu" (UTC), as COMTRADE writes a time
std::string stamp(std::int64_t epoch_ns, double t) {
    const long double ns = static_cast<long double>(epoch_ns) + static_cast<long double>(t) * 1e9L;
    std::time_t s = static_cast<std::time_t>(std::floor(ns / 1e9L));
    long micro = std::lround(static_cast<double>((ns - static_cast<long double>(s) * 1e9L) / 1e3L));
    if (micro >= 1000000) { ++s; micro -= 1000000; }
    std::tm tm {};
    gmtime_r(&s, &tm);
    char out[40];
    std::snprintf(out, sizeof out, "%02d/%02d/%04d,%02d:%02d:%02d.%06ld", tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, micro);
    return out;
}

std::string text(const char* s, std::size_t n) { return std::string(s, strnlen(s, n)); }

// BASE@12_500000: the trigger's time in the run, '_' for the point (a record's
// name has no '.'); another one at the same time gets -2, -3 ...
std::string recordName(const Project& project, const std::string& base, double t) {
    char at[48];
    std::snprintf(at, sizeof at, "%.6f", t);
    std::string name = cmdutil::plainAlias(base) + "@" + cmdutil::plainAlias(at);
    const Json* records = project.session().getValue("records");
    std::string out = name;
    for (int k = 2; records != nullptr && records->contains(out); ++k) out = name + "-" + std::to_string(k);
    return out;
}

// The column's file, by the store's rule: P.a.v -> P.a.v.f64; ':' and ' ' as
// '_'; nothing that is a path.
std::string fileOf(const std::string& channel, std::set<std::string>& taken) {
    std::string stem = channel;
    for (char& c : stem)
        if (c == ':' || c == ' ' || c == '/' || c == '\\') c = '_';
    if (stem.empty()) stem = "CH";
    if (stem.front() == '.') stem.front() = '_';
    std::string out = stem;
    for (int k = 2; taken.count(out) != 0; ++k) out = stem + "#" + std::to_string(k);
    taken.insert(out);
    return out + ".f64";
}

// The stretch first .. first + count - 1 of the ring, as a record of the
// project: its columns, its meta.json (what the page writes when it freezes a
// run, and what the capture was), its entry and its line in history.
void writeRecord(Project& project, const live::Ring& ring, const std::string& name, const std::string& live,
                 std::uint64_t first, std::uint64_t count, const std::vector<unsigned char>& rows, std::uint32_t on,
                 const Trigger& trig, double pre, double post, double hold, const Args& args) {
    const live::RingHeader& h = ring.header();
    const double dt = h.dt;
    const std::size_t row = ring.rowBytes();
    const fs::path dir = project.signalsDir() / name;
    fs::create_directories(dir);

    Json time = Json::object();
    time.put("type", "uniform");
    time.put("start", static_cast<double>(first) * dt);
    time.put("step", dt);
    time.put("samples", static_cast<double>(count));
    time.put("unit", "s");
    Json meta = Json::object();
    meta.put("format", "comtrader-meta");
    meta.put("version", 1);
    meta.put("record", name);
    meta.put("time", time);
    const double f0 = args.has("--freq") ? number(args, "--freq", 0.0) : h.frequency;
    if (f0 > 0.0) meta.put("line_frequency", f0);
    char run[24];
    std::snprintf(run, sizeof run, "%016llx", static_cast<unsigned long long>(h.run));
    Json src = Json::object();
    src.put("name", text(h.name, sizeof h.name));
    src.put("ring", live);
    src.put("run", run);
    src.put("first_frame", static_cast<double>(first));
    src.put("epoch_ms", static_cast<double>(h.epoch_ns) / 1e6);
    meta.put("live", src);
    if (h.epoch_ns > 0) {
        Json ts = Json::object();
        ts.put("first_sample", stamp(h.epoch_ns, static_cast<double>(first) * dt));
        ts.put("trigger", stamp(h.epoch_ns, static_cast<double>(trig.frame) * dt));
        meta.put("timestamps", ts);
    }
    Json cap = Json::object();
    cap.put("channel", text(ring.channel(on).label, sizeof ring.channel(on).label));
    if (args.has("--above")) cap.put("above", number(args, "--above", 0.0));
    cap.put("from", trig.from);
    cap.put("to", trig.to);
    cap.put("frame", static_cast<double>(trig.frame));
    cap.put("t", static_cast<double>(trig.frame) * dt);
    cap.put("pre", pre);
    cap.put("post", post);
    cap.put("hold", hold);
    meta.put("capture", cap);

    // the kinds of channel CTP tells apart (the ring gives CTP's number), said
    // when it agrees with the unit (0 is also what a writer that says nothing leaves)
    static const char* const kinds[] = {"node_voltage", "branch_voltage", "branch_current", "tacs", "models", "machine"};
    Json analog = Json::object();
    Json groups = Json::object();
    std::set<std::string> taken;
    std::vector<double> col(count);
    for (std::uint32_t c = 0; c < ring.channels(); ++c) {
        const live::RingChannel& rc = ring.channel(c);
        const std::string label = text(rc.label, sizeof rc.label), unit = text(rc.unit, sizeof rc.unit);
        double lo = INFINITY, hi = -INFINITY, sum = 0.0;
        for (std::uint64_t i = 0; i < count; ++i) {
            double v;
            std::memcpy(&v, rows.data() + i * row + 8u * c, 8);
            col[i] = v;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
            sum += v;
        }
        const std::string file = fileOf(label, taken);
        std::ofstream out(dir / file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(col.data()), static_cast<std::streamsize>(8 * count));
        if (!out) throw std::runtime_error("cannot write " + (dir / file).string());
        Json stats = Json::object();
        stats.put("abs_max", std::max(std::fabs(lo), std::fabs(hi)));
        stats.put("max", hi);
        stats.put("min", lo);
        stats.put("mean", sum / static_cast<double>(count));
        Json a = Json::object();
        a.put("file", file);
        a.put("dtype", "<f8");
        a.put("samples", static_cast<double>(count));
        a.put("unit", unit);
        a.put("index", static_cast<double>(c));
        a.put("stats", stats);
        const std::uint32_t k = rc.kind;
        if (k < 6 && (k >= 3 || (unit == "V" && k <= 1) || (unit == "A" && k == 2))) a.put("kind", kinds[k]);
        analog.put(label, a);
        const std::string g = text(rc.group, sizeof rc.group);
        if (!g.empty()) {
            Json grp = groups.contains(g) ? *groups.getValue(g) : Json::object();
            if (!grp.contains("set")) grp.put("set", text(rc.set, sizeof rc.set));
            Json members = grp.contains("channels") ? *grp.getValue("channels") : Json::object();
            const std::string m = text(rc.member, sizeof rc.member);
            members.put(m.empty() ? std::to_string(c) : m, label);
            grp.put("channels", members);
            groups.put(g, grp);
        }
    }
    meta.put("analog", analog);
    meta.put("digital", Json::object());
    if (!groups.objectItems().empty()) meta.put("groups", groups);
    cmdutil::writeFile(dir / "meta.json", meta.dump());

    Json& session = project.session();
    Json records = session.contains("records") ? *session.getValue("records") : Json::object();
    Json entry = Json::object();
    entry.put("live", live);
    entry.put("meta", "signals/" + name + "/meta.json");
    records.put(name, entry);
    session.put("records", records);
    if (session.getString("active", "").empty()) session.put("active", name);
    std::string line = "capture --live " + args.value("--live", "") + " --on " + args.value("--on", "");
    if (args.has("--above")) line += " --above " + args.value("--above", "");
    char nums[96];
    std::snprintf(nums, sizeof nums, " --pre %g --post %g --hold %g", pre, post, hold);
    line += nums;
    if (args.has("--freq")) line += " --freq " + args.value("--freq", "");
    project.appendHistory(line + " --as " + name);
    project.save();
}

}  // namespace

int capture(const Args& args) {
    const bool json = args.json();
    const bool follow = args.has("--follow");
    try {
        const std::string live = args.value("--live", ""), on = args.value("--on", "");
        if (live.empty() || on.empty())
            throw std::runtime_error("usage: capture --live NAME --on CH [--above LEVEL] [--pre S] [--post S] [--hold S] "
                                     "[--freq F] [--v VA,VB,VC --i IA,IB,IC] [--z1 MAG,DEG --z0 MAG,DEG] [--as BASE] [--follow [--count N]] [--timeout S] [--json]");
        const double pre = number(args, "--pre", 0.1), post = number(args, "--post", 0.3);
        const double hold = number(args, "--hold", post), timeout = number(args, "--timeout", 0.0);
        const bool above = args.has("--above");
        const double level = number(args, "--above", 0.0);
        const long count = static_cast<long>(number(args, "--count", 0.0));
        if (args.has("--freq") && number(args, "--freq", 0.0) <= 0.0) throw std::runtime_error("--freq takes the system's frequency, 50 or 60");
        if (pre < 0.0 || post <= 0.0 || hold < 0.0 || timeout < 0.0 || count < 0)
            throw std::runtime_error("--pre, --hold and --timeout are not negative, --post is more than 0");
        const std::string path = live::ringPath(live);
        std::string base = args.value("--as", "");
        if (base.empty()) {
            base = fs::path(path).filename().string();
            if (base.rfind("openhil.", 0) == 0) base = base.substr(8);
        }
        cmdutil::checkAlias(base);

        // ---- what analyze is told: the channels of each place (--v and --i, in pairs), and the line
        std::vector<std::vector<std::string>> places;
        {
            const std::vector<std::string> vs = args.values("--v"), is = args.values("--i");
            if (!vs.empty() && !is.empty() && vs.size() != is.size())
                throw std::runtime_error("--v and --i go in pairs, one of each for each place analyzed");
            for (std::size_t k = 0; k < std::max<std::size_t>({vs.size(), is.size(), 1}); ++k) {
                std::vector<std::string> f;
                if (k < vs.size()) f.insert(f.end(), {"--v", vs[k]});
                if (k < is.size()) f.insert(f.end(), {"--i", is[k]});
                for (const char* flag : {"--k0", "--z1", "--z0", "--trip"})
                    if (const std::string v = args.value(flag, ""); !v.empty()) f.insert(f.end(), {flag, v});
                if (args.has("--secondary")) f.emplace_back("--secondary");
                places.push_back(f);
            }
        }

        std::optional<Project> project = Project::discover();
        if (!project) {
            project = Project::create(fs::current_path());
            std::cerr << "Initialized empty comtrader project in " << project->dir().string() << '\n';
        }

        g_stop = 0;
        std::signal(SIGINT, onStop);
        std::signal(SIGTERM, onStop);
        using clock = std::chrono::steady_clock;
        auto since = clock::now();   // of the start, or of the last capture (--timeout)
        const auto pause = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };

        std::unique_ptr<live::Ring> ring;
        std::uint32_t ch = 0;
        std::uint64_t next = 0, armed = 0;
        bool have = false, waiting = false;
        bool ran = false;   // this ring was seen running: its end is the end of the wait
        double last = 0.0;
        std::vector<unsigned char> buf;
        long made = 0;
        std::string why;   // why it stops with no capture

        while (g_stop == 0) {
            if (timeout > 0.0 && std::chrono::duration<double>(clock::now() - since).count() > timeout) {
                char s[96];
                std::snprintf(s, sizeof s, "no trigger on %s in %g s", on.c_str(), timeout);
                why = s;
                break;
            }
            if (!ring) {
                try {
                    ring = std::make_unique<live::Ring>(path);
                } catch (const std::exception& ex) {
                    if (!waiting && !json) std::cerr << "capture: waiting for a live run at " << path << " (" << ex.what() << ")\n";
                    waiting = true;
                    pause(50);
                    continue;
                }
                waiting = false;
                ch = ring->channels();
                std::string have_names;
                for (std::uint32_t c = 0; c < ring->channels(); ++c) {
                    const std::string label = text(ring->channel(c).label, sizeof ring->channel(c).label);
                    if (label == on) ch = c;
                    have_names += (c ? ", " : "") + label;
                }
                if (ch == ring->channels())
                    throw std::runtime_error("no channel " + on + " in the live run at " + path + "; there are: " + have_names);
                const double keeps = ring->capacity() * ring->header().dt;
                if (pre + post > 0.75 * keeps) {
                    char s[160];
                    std::snprintf(s, sizeof s, "--pre + --post is %g s; the ring at %s keeps %g s: at most %g s",
                                  pre + post, path.c_str(), keeps, 0.75 * keeps);
                    throw std::runtime_error(s);
                }
                next = ring->head();
                have = false;
                armed = 0;
                ran = ring->state() != live::kRingEnded;
                if (!ran && !json) std::cerr << "capture: the run at " << path << " has ended: waiting for the next one\n";
                buf.assign(4096 * ring->rowBytes(), 0);
                if (!json)
                    std::cerr << "capture: watching " << on << " in " << text(ring->header().name, 64) << " ("
                              << ring->channels() << " channels, a frame every " << ring->header().dt << " s)\n";
            }
            const std::uint64_t h = ring->head();
            if (h <= next) {
                // nothing new: the run goes on, has ended, or has started again
                if (!ring->current()) {
                    ring.reset();
                    continue;
                }
                if (ring->state() != live::kRingEnded) ran = true;
                else if (ran && !follow) {
                    why = "the run ended with no trigger on " + on;
                    break;
                }
                pause(1);
                continue;
            }
            if (h - next > ring->capacity() / 2) {   // behind: take up again near the head
                next = h - 1;
                have = false;
            }
            const std::uint64_t n = std::min<std::uint64_t>(h - next, 4096);
            const std::uint64_t good = ring->copy(next, n, buf.data());
            if (good == 0) {
                next = ring->head();
                have = false;
                continue;
            }
            const std::size_t row = ring->rowBytes();
            std::optional<Trigger> hit;
            for (std::uint64_t i = 0; i < good && !hit; ++i) {
                double v;
                std::memcpy(&v, buf.data() + i * row + 8u * ch, 8);
                const std::uint64_t k = next + i;
                const bool fire = above ? have && std::fabs(v) > level && !(std::fabs(last) > level)
                                        : have && v != last && !(std::isnan(v) && std::isnan(last));
                if (fire && k >= armed) hit = Trigger{k, last, v};
                last = v;
                have = true;
            }
            if (!hit) {
                next += good;
                continue;
            }
            next = hit->frame + 1;

            // the stretch: --pre from the ring, --post waited for (less, if the run ends)
            const double dt = ring->header().dt;
            const auto frames = [&](double s) { return static_cast<std::uint64_t>(std::llround(s / dt)); };
            const std::uint64_t first = hit->frame >= frames(pre) ? hit->frame - frames(pre) : 0;
            std::uint64_t end = hit->frame + frames(post);
            while (ring->head() <= end && ring->current() && ring->state() != live::kRingEnded && g_stop == 0) pause(2);
            end = std::min(end, ring->head() - 1);
            const std::uint64_t count_f = end - first + 1;
            std::vector<unsigned char> rows(count_f * row);
            if (ring->copy(first, count_f, rows.data()) != count_f)
                throw std::runtime_error("the ring went round while the stretch was copied: take a shorter --pre");

            const double t = static_cast<double>(hit->frame) * dt;
            const std::string name = recordName(*project, base, t);
            writeRecord(*project, *ring, name, live, first, count_f, rows, ch, *hit, pre, post, hold, args);
            ++made;
            since = clock::now();
            armed = hit->frame + frames(hold);

            // analyzed once, or once for each place given (--v and --i, again for another)
            std::vector<std::string> lines;
            Json analysis, more = Json::array();
            for (std::size_t k = 0; k < places.size(); ++k) {
                std::vector<std::string> text;
                Json one;
                try {
                    one = analyzeOf(project, name, places[k], &text);
                } catch (const std::exception& ex) {
                    one = Json::object();
                    one.put("error", ex.what());
                    text = {std::string("  analyze: ") + ex.what()};
                }
                lines.insert(lines.end(), text.begin(), text.end());
                if (k == 0) analysis = one;
                else more.push(one);
            }
            Json trig = Json::object();
            trig.put("channel", on);
            if (above) trig.put("above", level);
            trig.put("from", hit->from);
            trig.put("to", hit->to);
            trig.put("t", t);
            trig.put("frame", static_cast<double>(hit->frame));
            Json response = cli::ok();
            response.put("record", name);
            response.put("live", live);
            response.put("trigger", trig);
            response.put("start", static_cast<double>(first) * dt);
            response.put("end", static_cast<double>(end) * dt);
            response.put("samples", static_cast<double>(count_f));
            response.put("channels", static_cast<double>(ring->channels()));
            response.put("analyze", analysis);
            if (!more.arrayItems().empty()) response.put("analyze_more", more);
            if (json) {
                std::cout << response.dump() << '\n' << std::flush;
            } else {
                char head[256];
                std::snprintf(head, sizeof head, "captured %s: %s %.6g -> %.6g at t = %.6f s (frame %llu), %.6g s before, %.6g s after",
                              name.c_str(), on.c_str(), hit->from, hit->to, t, static_cast<unsigned long long>(hit->frame),
                              t - static_cast<double>(first) * dt, static_cast<double>(end) * dt - t);
                std::cout << head << '\n';
                for (const std::string& l : lines) std::cout << "  " << l << '\n';
                std::cout << std::flush;
            }
            if (!follow || (count > 0 && made >= count)) break;
        }
        std::signal(SIGINT, SIG_DFL);
        std::signal(SIGTERM, SIG_DFL);
        if (made > 0) return 0;
        if (why.empty()) why = "interrupted before a trigger on " + on;
        return cli::emit(cli::fail(why, "capture"), json);
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "capture"), json);
    }
}

#endif  // _WIN32

}  // namespace commands
