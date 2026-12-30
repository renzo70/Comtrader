#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include <set>

#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
namespace fs = std::filesystem;

namespace {

std::string readFile(const fs::path& path) {
    std::ifstream input(path);
    if (!input.is_open()) throw std::runtime_error("cannot open " + path.string());
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

void writeFile(const fs::path& path, const std::string& contents) {
    std::ofstream output(path, std::ios::trunc);
    if (!output.is_open()) throw std::runtime_error("cannot write " + path.string());
    output << contents;
}

std::vector<std::string> splitCsv(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream stream(text);
    std::string token;
    while (std::getline(stream, token, ',')) {
        if (!token.empty()) out.push_back(token);
    }
    return out;
}

Json toArray(const std::vector<std::string>& items) {
    Json arr = Json::array();
    for (const auto& item : items) arr.push(item);
    return arr;
}

// Read a raw binary column (.f32/.f64) and compute basic stats.
struct ColumnStats {
    long samples = 0;
    double min = 0, max = 0, mean = 0, abs_max = 0;
};

ColumnStats statColumn(const fs::path& path, bool f64) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot open column: " + path.string());
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t unit = f64 ? sizeof(double) : sizeof(float);
    const std::size_t n = bytes.size() / unit;

    ColumnStats s;
    s.samples = static_cast<long>(n);
    if (n == 0) return s;
    double mn = std::numeric_limits<double>::max();
    double mx = std::numeric_limits<double>::lowest();
    double sum = 0, amax = 0;
    for (std::size_t i = 0; i < n; ++i) {
        double v;
        if (f64) {
            double d;
            std::memcpy(&d, bytes.data() + i * unit, sizeof(double));
            v = d;
        } else {
            float fl;
            std::memcpy(&fl, bytes.data() + i * unit, sizeof(float));
            v = fl;
        }
        mn = std::min(mn, v);
        mx = std::max(mx, v);
        sum += v;
        amax = std::max(amax, std::abs(v));
    }
    s.min = mn;
    s.max = mx;
    s.mean = sum / n;
    s.abs_max = amax;
    return s;
}

}  // namespace

int import(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "import"), json);
    }

    try {
        const std::vector<std::string> pos =
            args.positionals({"--as", "--expr", "--from", "--unit", "--dtype", "--producer"});
        if (pos.size() < 2) {
            return cli::emit(
                cli::fail("usage: import REC FILE --as NAME [--expr E] [--from A,B] [--unit U]", "import"),
                json);
        }
        const std::string record = pos[0];
        const std::string source = pos[1];
        const std::string name = args.value("--as", "");
        if (name.empty()) {
            return cli::emit(cli::fail("import requires --as NAME", "import"), json);
        }

        const Json* records = project->session().getValue("records");
        if (records == nullptr || !records->contains(record)) {
            return cli::emit(cli::fail("record not found: " + record, "import"), json);
        }
        if (!fs::exists(source)) {
            return cli::emit(cli::fail("source file not found: " + source, "import"), json);
        }

        // Determine dtype: explicit flag, else infer from the file extension.
        std::string dtype = args.value("--dtype", "");
        if (dtype.empty()) {
            const std::string ext = fs::path(source).extension().string();
            if (ext == ".f64") dtype = "f64";
            else if (ext == ".f32") dtype = "f32";
        }
        if (dtype != "f32" && dtype != "f64") {
            return cli::emit(cli::fail("cannot infer dtype; pass --dtype f32|f64", "import"), json);
        }
        const bool f64 = (dtype == "f64");
        const std::string ext = f64 ? ".f64" : ".f32";

        // Copy the column into the canonical store location (if not already there).
        const fs::path record_dir = project->signalsDir() / record;
        fs::create_directories(record_dir);
        const std::string file_name = store::sanitizeFilename(name) + ext;
        const fs::path dest = record_dir / file_name;
        if (fs::weakly_canonical(source) != fs::weakly_canonical(dest)) {
            fs::copy_file(source, dest, fs::copy_options::overwrite_existing);
        }

        const ColumnStats st = statColumn(dest, f64);

        // Build the derived entry in meta.json.
        Json meta = store::readMeta(record_dir);
        Json derived = meta.contains("derived") ? *meta.getValue("derived") : Json::object();
        // of a record of several time bases: the clock of the signals it was
        // made from, or the only one that has as many samples as the file
        std::string clock;
        if (meta.contains("clocks")) {
            std::set<std::string> of;
            for (const std::string& ch : splitCsv(args.value("--from", "")))
                if (const std::string c = store::clockOf(meta, ch); !c.empty()) of.insert(c);
            if (of.empty())
                for (const store::Clock& c : store::clocksOf(meta))
                    if (c.samples == static_cast<double>(st.samples)) of.insert(c.name);
            if (of.size() != 1)
                throw std::runtime_error(name + ": the record has several clocks, and --from does not tell one for it (its "
                                         "channels are of " + std::to_string(of.size()) + ")");
            clock = *of.begin();
        }
        Json entry = Json::object();
        entry.put("file", file_name);
        entry.put("dtype", f64 ? "<f8" : "<f4");
        entry.put("samples", static_cast<double>(st.samples));
        entry.put("unit", args.value("--unit", ""));
        if (!clock.empty()) entry.put("clock", clock);
        const std::string expr = args.value("--expr", "");
        if (!expr.empty()) entry.put("expr", expr);
        const std::vector<std::string> from = splitCsv(args.value("--from", ""));
        if (!from.empty()) entry.put("derived_from", toArray(from));
        entry.put("producer", args.value("--producer", "external"));
        Json stats = Json::object();
        stats.put("min", st.min);
        stats.put("max", st.max);
        stats.put("mean", st.mean);
        stats.put("abs_max", st.abs_max);
        entry.put("stats", stats);
        derived.put(name, entry);
        meta.put("derived", derived);
        writeFile(record_dir / "meta.json", meta.dump());

        // Track in the selection.
        Json& session = project->session();
        Json selection = session.contains("selection") ? *session.getValue("selection") : Json::object();
        std::vector<std::string> derived_sel = selection.getStringArray("derived");
        const std::string qualified = cmdutil::qualify(record, name);
        if (std::find(derived_sel.begin(), derived_sel.end(), qualified) == derived_sel.end()) {
            derived_sel.push_back(qualified);
        }
        selection.put("derived", toArray(derived_sel));
        session.put("selection", selection);

        std::string history = "import " + record + " " + source + " --as " + name;
        if (!expr.empty()) history += " --expr \"" + expr + "\"";
        if (!from.empty()) {
            history += " --from ";
            for (std::size_t i = 0; i < from.size(); ++i) history += (i ? "," : "") + from[i];
        }
        project->appendHistory(history);
        project->save();

        Json response = cli::ok();
        response.put("derived", name);
        response.put("record", record);
        response.put("file", dest.string());
        response.put("samples", static_cast<double>(st.samples));
        if (json) {
            return cli::emit(response, true);
        }
        std::cout << "imported " << qualified << " -> " << dest.string() << " (" << st.samples
                  << " samples)\n";
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "import"), json);
    }
}

// resample REC.CH,... --to CLOCK [--hold | --linear] [--as NAME]
//
// A signal of one of the record's clocks, written on another of them (DESIGN
// 21.6), so that what takes its channels sample for sample can take it beside
// that clock's own. Nothing is done unasked: how a signal is carried to
// another grid changes what is measured from it.
//   to a faster clock   the last sample is held (what that part of the run saw
//                       of the slower one); --linear draws a line between two
//   to a slower clock   the sample that falls on each instant, which is there
//                       when the steps are in a whole ratio from one start
int resample(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "resample"), json);
    try {
        const std::vector<std::string> pos = args.positionals({"--to", "--as"});
        const std::string to = args.value("--to", "");
        if (pos.empty() || to.empty())
            return cli::emit(cli::fail("usage: resample REC.CH,... --to CLOCK [--hold | --linear] [--as NAME]", "resample"), json);
        if (args.has("--hold") && args.has("--linear")) throw std::runtime_error("--hold or --linear: one of them");
        const bool linear = args.has("--linear");
        const auto refs = cmdutil::expandRefs(*project, pos);
        if (refs.empty()) throw std::runtime_error("no channel named");
        const std::string as = args.value("--as", "");
        if (!as.empty() && refs.size() != 1)
            throw std::runtime_error("--as names one signal, and " + std::to_string(refs.size()) + " are asked for");
        const std::string record = refs.front().first;
        for (const auto& [rec, ch] : refs)
            if (rec != record) throw std::runtime_error("resample writes in one record: " + ch + " is of " + rec + ", not of " + record);
        if (!cmdutil::hasRecord(*project, record)) throw std::runtime_error("record not found: " + record);

        const fs::path record_dir = project->signalsDir() / record;
        Json meta = store::readMeta(record_dir);
        if (!meta.contains("clocks"))
            throw std::runtime_error(record + " has one time base: there is no other clock to write its signals on");
        const std::vector<store::Clock> clocks = store::clocksOf(meta);
        const auto target = std::find_if(clocks.begin(), clocks.end(), [&](const store::Clock& c) { return c.name == to; });
        if (target == clocks.end()) {
            std::string names;
            for (const store::Clock& c : clocks) names += (names.empty() ? "" : ", ") + c.name;
            throw std::runtime_error(record + " has no clock " + to + "; it has " + names);
        }
        const std::size_t n = static_cast<std::size_t>(target->samples);
        const double step = target->step;

        Json derived = meta.contains("derived") ? *meta.getValue("derived") : Json::object();
        Json written = Json::array();
        std::vector<std::string> names;
        std::string how;
        for (const auto& [rec, ch] : refs) {
            const store::Column col = store::readColumn(record_dir, meta, ch);
            if (!(col.sample_rate > 0.0) || col.values.empty()) throw std::runtime_error(ch + " has no samples to carry");
            const std::string from_clock = store::clockOf(meta, ch);
            if (from_clock == to) throw std::runtime_error(ch + " is on clock " + to + " already");
            const double src_step = 1.0 / col.sample_rate;
            const std::size_t m = col.values.size();
            // where the target's sample k falls among the source's: x = a + k * r
            const double a = (target->start - col.start) / src_step, r = step / src_step;
            // the steps in a whole ratio, from one start: every instant of the
            // coarser clock is an instant of the finer
            const double big = std::max(r, 1.0 / r);
            const bool whole = std::abs(big - std::round(big)) < 1e-9 * big && std::abs(a - std::round(a)) < 1e-6;
            const bool faster = step < src_step;
            if (!linear && !whole)
                throw std::runtime_error(cmdutil::withBase(meta, ch, col) + " and clock " + to + " (" +
                                         cmdutil::fmtMeasure(target->rate()) + " Hz) do not have their steps in a whole ratio "
                                         "from one start: --linear carries it between samples");
            std::vector<double> out(n, std::numeric_limits<double>::quiet_NaN());
            for (std::size_t k = 0; k < n; ++k) {
                const double x = a + static_cast<double>(k) * r;
                if (linear) {
                    if (x < -1e-9 || x > static_cast<double>(m - 1) + 1e-9) continue;
                    const double xc = std::clamp(x, 0.0, static_cast<double>(m - 1));
                    const std::size_t i = std::min(static_cast<std::size_t>(xc), m - 1);
                    const double f = xc - static_cast<double>(i);
                    out[k] = f < 1e-9 || i + 1 >= m ? col.values[i] : col.values[i] + f * (col.values[i + 1] - col.values[i]);
                } else {
                    // held: the source's last sample at or before this instant,
                    // through its own step and no further; taken: the one on it
                    const double i = std::floor(x + 1e-6);
                    if (i < 0.0 || i > static_cast<double>(m - 1)) continue;
                    out[k] = col.values[static_cast<std::size_t>(i)];
                }
            }
            how = linear ? "linear" : faster ? "hold" : "sample";
            const std::string name = !as.empty() ? as : ch + "_" + to;
            if (store::hasColumn(meta, name) && !(derived.contains(name) && derived.getValue(name)->getString("producer", "").rfind("comtrader resample", 0) == 0))
                throw std::runtime_error(record + " has a signal " + name + " already: --as gives it another name");
            const std::string file = store::sanitizeFilename(name) + ".f64";
            {
                std::ofstream f(record_dir / file, std::ios::binary | std::ios::trunc);
                if (!f.is_open()) throw std::runtime_error("cannot write " + (record_dir / file).string());
                f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size() * sizeof(double)));
            }
            double mn = 0, mx = 0, sum = 0, amax = 0;
            std::size_t finite = 0;
            for (const double v : out) {
                if (!std::isfinite(v)) continue;
                mn = finite ? std::min(mn, v) : v;
                mx = finite ? std::max(mx, v) : v;
                sum += v;
                amax = std::max(amax, std::abs(v));
                ++finite;
            }
            Json entry = Json::object();
            entry.put("file", file);
            entry.put("dtype", "<f8");
            entry.put("samples", static_cast<double>(n));
            entry.put("unit", col.unit);
            entry.put("clock", to);
            entry.put("derived_from", toArray({ch}));
            entry.put("producer", "comtrader resample --" + how);
            if (finite < n) entry.put("missing", static_cast<double>(n - finite));
            Json stats = Json::object();
            stats.put("min", mn);
            stats.put("max", mx);
            stats.put("mean", finite ? sum / static_cast<double>(finite) : 0.0);
            stats.put("abs_max", amax);
            entry.put("stats", stats);
            derived.put(name, entry);
            names.push_back(name);
            Json w = Json::object();
            w.put("signal", name);
            w.put("from", ch);
            w.put("from_clock", from_clock);
            w.put("how", how);
            w.put("samples", static_cast<double>(n));
            if (finite < n) w.put("missing", static_cast<double>(n - finite));
            written.push(w);
        }
        meta.put("derived", derived);
        writeFile(record_dir / "meta.json", meta.dump());

        Json& session = project->session();
        Json selection = session.contains("selection") ? *session.getValue("selection") : Json::object();
        std::vector<std::string> derived_sel = selection.getStringArray("derived");
        for (const std::string& name : names) {
            const std::string q = cmdutil::qualify(record, name);
            if (std::find(derived_sel.begin(), derived_sel.end(), q) == derived_sel.end()) derived_sel.push_back(q);
        }
        selection.put("derived", toArray(derived_sel));
        session.put("selection", selection);
        std::string history = "resample";
        for (const std::string& p : pos) history += " " + p;
        history += " --to " + to + (linear ? " --linear" : args.has("--hold") ? " --hold" : "") + (as.empty() ? "" : " --as " + as);
        project->appendHistory(history);
        project->save();

        Json response = cli::ok();
        response.put("record", record);
        response.put("clock", to);
        response.put("sample_rate", target->rate());
        response.put("signals", written);
        if (json) return cli::emit(response, true);
        for (const Json& w : written.arrayItems()) {
            const std::string h = w.getString("how");
            std::cout << record << "." << w.getString("from") << " (clock " << w.getString("from_clock") << ") -> " << w.getString("signal")
                      << ": " << n << " samples on clock " << to << " (" << cmdutil::fmtMeasure(target->rate()) << " Hz), "
                      << (h == "hold" ? "each sample held through its step" : h == "sample" ? "the sample on each instant" : "a line between samples");
            if (w.contains("missing")) std::cout << "; " << w.getDouble("missing") << " outside what it covers";
            std::cout << '\n';
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "resample"), json);
    }
}

}  // namespace commands
