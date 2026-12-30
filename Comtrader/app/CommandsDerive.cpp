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

}  // namespace commands
