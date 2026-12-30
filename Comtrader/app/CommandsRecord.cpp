#include "app/Commands.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "io/ComtradeReader.hpp"
#include "io/Pl4Reader.hpp"
#include "io/CevReader.hpp"
#include "io/CsvReader.hpp"
#include "io/MatReader.hpp"
#include "io/PcapReader.hpp"
#include "io/PowerFactoryReader.hpp"
#include "io/PscadReader.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using io::ComtradeReader;
using io::RecordPaths;
namespace fs = std::filesystem;

namespace {

void writeFile(const fs::path& path, const std::string& contents) {
    std::ofstream output(path, std::ios::trunc);
    if (!output.is_open()) {
        throw std::runtime_error("cannot write " + path.string());
    }
    output << contents;
}

std::string readFile(const fs::path& path) {
    std::ifstream input(path);
    if (!input.is_open()) {
        throw std::runtime_error("cannot open " + path.string());
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

// A CTP / canonical store: a directory holding meta.json, or a .ctpz (a
// store-only zip of one). It already IS this tool's on-disk format
// (results-format.md §3), so `open` adopts it verbatim -- no materialize.
bool isCanonicalStore(const std::string& file) {
    std::error_code ec;
    if (fs::is_directory(file, ec) && fs::exists(fs::path(file) / "meta.json", ec)) {
        return true;
    }
    std::string ext = fs::path(file).extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".ctpz";
}

// Extract a store-only zip (every member STORE/uncompressed, no data
// descriptors -- exactly what `ctp pack` writes) by walking local file
// headers. Zero-dependency, no inflate.
void extractStoreZip(const fs::path& zip, const fs::path& dest) {
    std::ifstream in(zip, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot open " + zip.string());
    const std::vector<unsigned char> b(
        (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto r16 = [&](std::size_t p) {
        return static_cast<unsigned>(b[p]) | (static_cast<unsigned>(b[p + 1]) << 8);
    };
    auto r32 = [&](std::size_t p) {
        return static_cast<unsigned>(b[p]) | (static_cast<unsigned>(b[p + 1]) << 8)
             | (static_cast<unsigned>(b[p + 2]) << 16)
             | (static_cast<unsigned>(b[p + 3]) << 24);
    };
    std::size_t pos = 0;
    while (pos + 30 <= b.size() && r32(pos) == 0x04034b50u) {
        const unsigned comp = r32(pos + 18);   // stored: comp == uncompressed
        const unsigned nl = r16(pos + 26);
        const unsigned el = r16(pos + 28);
        const std::string name(reinterpret_cast<const char*>(&b[pos + 30]), nl);
        const std::size_t data = pos + 30 + nl + el;
        if (data + comp > b.size()) break;
        std::ofstream out(dest / name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(&b[data]), static_cast<std::streamsize>(comp));
        pos = data + comp;
    }
}

// Copy a store directory (or extract a .ctpz) into record_dir: meta.json,
// the per-channel .f64/.f32 columns and digital.json, verbatim.
void adoptStore(const std::string& file, const fs::path& record_dir) {
    if (fs::is_directory(file)) {
        for (const auto& e : fs::directory_iterator(file)) {
            if (!e.is_regular_file()) continue;
            const std::string name = e.path().filename().string();
            const std::string ext = e.path().extension().string();
            if (name == "meta.json" || name == "digital.json" || name == "summary.json"
                || ext == ".f64" || ext == ".f32") {
                fs::copy_file(e.path(), record_dir / name,
                              fs::copy_options::overwrite_existing);
            }
        }
    } else {
        extractStoreZip(file, record_dir);
    }
    if (!fs::exists(record_dir / "meta.json")) {
        throw std::runtime_error("not a canonical store (no meta.json): " + file);
    }
}

// Channel ids in record order (the original COMTRADE an/dn index, or
// the plain "index" key that non-COMTRADE sources like pl4 provide).
std::vector<std::string> orderedIds(const Json* container, const char* index_key) {
    std::vector<std::pair<int, std::string>> items;
    if (container != nullptr && container->isObject()) {
        for (const auto& [name, entry] : container->objectItems()) {
            int index = static_cast<int>(entry.getDouble("index", 0));
            if (const Json* comt = entry.getValue("comtrade")) {
                index = static_cast<int>(comt->getDouble(index_key, 0));
            }
            items.emplace_back(index, name);
        }
    }
    std::sort(items.begin(), items.end());
    std::vector<std::string> ids;
    ids.reserve(items.size());
    for (auto& item : items) {
        ids.push_back(std::move(item.second));
    }
    return ids;
}

std::vector<std::string> analogIds(const Json& meta) {
    return orderedIds(meta.getValue("analog"), "an");
}

std::vector<std::string> digitalIds(const Json& meta) {
    const Json* digital = meta.getValue("digital");
    return orderedIds(digital ? digital->getValue("channels") : nullptr, "dn");
}

Json metaFromStore(const Project& project, const std::string& record) {
    return store::readMeta(project.signalsDir() / record);
}

// Resolve a target (record alias or .cfg file) to its meta model.
Json resolveMeta(std::optional<Project>& project, const std::string& target) {
    if (project) {
        const Json* records = project->session().getValue("records");
        if (!target.empty() && records && records->contains(target)) {
            return metaFromStore(*project, target);
        }
        if (target.empty()) {
            const std::string active = project->session().getString("active", "");
            if (active.empty()) {
                throw std::runtime_error("no active record; specify REC or FILE.cfg");
            }
            return metaFromStore(*project, active);
        }
    }
    if (target.empty()) {
        throw std::runtime_error("specify a record or FILE.cfg");
    }
    if (io::Pl4Reader::matches(target)) {
        return io::Pl4Reader::readMeta(target, fs::path(target).stem().string());
    }
    const RecordPaths paths = ComtradeReader::resolve(target);
    return ComtradeReader::readMeta(target, fs::path(paths.stem).filename().string());
}

Json summary(const Json& meta) {
    Json out = Json::object();
    out.put("record", meta.getString("record", ""));
    out.put("station", meta.getString("station", ""));
    out.put("device", meta.getString("device", ""));
    if (const Json* source = meta.getValue("source")) {
        out.put("revision", source->getString("revision", ""));
    }
    // A canonical store carries the time base under "time" (start/step/
    // samples) rather than top-level COMTRADE fields; fall back to it.
    double sample_rate = meta.getDouble("sample_rate", 0.0);
    double samples = meta.getDouble("samples", 0.0);
    double duration = meta.getDouble("duration", 0.0);
    if (const Json* time = meta.getValue("time")) {
        if (samples == 0.0) samples = time->getDouble("samples", 0.0);
        if (sample_rate == 0.0) {
            const double step = time->getDouble("step", 0.0);
            if (step > 0.0) sample_rate = 1.0 / step;
        }
    }
    if (duration == 0.0 && samples > 0.0 && sample_rate > 0.0) {
        duration = (samples - 1.0) / sample_rate;
    }
    // A record of several time bases (DESIGN 21) has no rate of its own: its
    // clocks say theirs, and its duration is what they cover together.
    if (meta.contains("clocks")) {
        const std::vector<store::Clock> clocks = store::clocksOf(meta);
        Json list = Json::array();
        double from = clocks.front().start, to = clocks.front().end(), finest = clocks.front().step;
        for (const store::Clock& c : clocks) {
            from = std::min(from, c.start);
            to = std::max(to, c.end());
            finest = std::min(finest, c.step);
        }
        // whether each step is a whole number of the finest, and all start together
        bool aligned = true;
        for (const store::Clock& c : clocks) {
            const double ratio = c.step / finest;
            if (std::abs(ratio - std::round(ratio)) > 1e-9 * ratio || std::abs(c.start - from) > 1e-9 * finest) aligned = false;
            double channels = 0;
            for (const char* kind : {"analog", "derived"})
                if (const Json* signals = meta.getValue(kind); signals != nullptr && signals->isObject())
                    for (const auto& [name, entry] : signals->objectItems()) {
                        (void)entry;
                        if (store::clockOf(meta, name) == c.name) ++channels;
                    }
            Json j = Json::object();
            j.put("name", c.name);
            j.put("start", c.start);
            j.put("step", c.step);
            j.put("sample_rate", c.rate());
            j.put("samples", c.samples);
            j.put("channels", channels);
            list.push(j);
        }
        out.put("clocks", list);
        out.put("clocks_aligned", aligned);
        duration = to - from;
        if (clocks.size() == 1) {
            sample_rate = clocks.front().rate();
            samples = clocks.front().samples;
        }
    }
    if (!meta.contains("clocks") || sample_rate > 0.0) {
        out.put("sample_rate", sample_rate);
        out.put("samples", samples);
    }
    out.put("duration", duration);
    out.put("nominal_frequency", meta.getDouble("line_frequency", 0.0));
    if (const Json* ts = meta.getValue("timestamps")) {
        out.put("trigger_time", ts->getString("trigger", ""));
        out.put("start_time", ts->getString("first_sample", ""));
        // 2013: the clock's offset from UTC, and how good it was
        if (!ts->getString("time_code", "").empty()) {
            out.put("time_code", ts->getString("time_code", ""));
            out.put("local_code", ts->getString("local_code", ""));
            out.put("tmq_code", ts->getString("tmq_code", ""));
            out.put("leapsec", ts->getString("leapsec", ""));
        }
    }
    if (const Json* src = meta.getValue("source")) {
        for (const char* k : {"hdr", "inf"})
            if (!src->getString(k, "").empty()) out.put(k, src->getString(k, ""));
        if (const Json* w = src->getValue("warnings")) out.put("warnings", *w);
    }
    // what the relay says of the event (a SEL CEV carries it)
    if (const Json* cev = meta.getValue("cev")) {
        out.put("event", cev->getString("EVENT", ""));
        if (const Json* loc = cev->getValue("LOCATION"))
            out.put("location", loc->isString() ? cev->getString("LOCATION", "") : Json(loc->asDouble(0.0)).dump());
    }
    out.put("analog_channels", static_cast<double>(analogIds(meta).size()));
    out.put("digital_channels", static_cast<double>(digitalIds(meta).size()));
    return out;
}

void printInfo(const Json& s, std::ostream& out) {
    out << "record:            " << s.getString("record") << '\n'
        << "station:           " << s.getString("station") << '\n'
        << "device:            " << s.getString("device") << '\n'
        << "revision:          " << s.getString("revision") << '\n'
        << "analog_channels:   " << s.getDouble("analog_channels") << '\n'
        << "digital_channels:  " << s.getDouble("digital_channels") << '\n'
        ;
    if (s.contains("sample_rate")) {
        out << "samples:           " << s.getDouble("samples") << '\n'
            << "sample_rate:       " << s.getDouble("sample_rate") << '\n';
    } else if (const Json* clocks = s.getValue("clocks")) {
        // several time bases: each with its rate, and whether they fall on one another
        const char* lead = "clocks:            ";
        for (const Json& c : clocks->arrayItems()) {
            out << lead << c.getString("name") << ": " << c.getDouble("sample_rate") << " Hz, " << c.getDouble("samples")
                << " samples, " << c.getDouble("channels") << " channels\n";
            lead = "                   ";
        }
        out << lead << (s.getBool("clocks_aligned", false) ? "their steps in a whole ratio, from one start"
                                                           : "their steps not in a whole ratio, or not from one start") << '\n';
    }
    out << "duration:          " << s.getDouble("duration") << '\n'
        << "nominal_frequency: " << s.getDouble("nominal_frequency") << '\n'
        << "start_time:        " << s.getString("start_time") << '\n'
        << "trigger_time:      " << s.getString("trigger_time") << '\n';
    if (s.contains("time_code")) {
        // the time quality code: a hex digit, IEEE C37.118's, the clock's
        // error bound in powers of ten (0 locked, F failed)
        const std::string q = s.getString("tmq_code");
        std::string quality = "not said";
        if (q.size() == 1 && std::isxdigit(static_cast<unsigned char>(q[0]))) {
            const int v = std::stoi(q, nullptr, 16);
            static const char* bound[] = {"locked to UTC", "within 1 ns", "within 10 ns", "within 100 ns",
                                          "within 1 us", "within 10 us", "within 100 us", "within 1 ms",
                                          "within 10 ms", "within 100 ms", "within 1 s", "within 10 s"};
            quality = v <= 11 ? bound[v] : v == 15 ? "clock failed, not reliable" : "code " + q;
        }
        const std::string leap = s.getString("leapsec");
        out << "time_code:         " << s.getString("time_code") << " (UTC offset of the stamps), local "
            << s.getString("local_code") << '\n'
            << "time_quality:      " << quality << (q.empty() ? "" : " (tmq " + q + ")")
            << (leap.empty() || leap == "0" ? "" : ", leap second " + leap) << '\n';
    }
    if (s.contains("inf")) out << "inf:               " << s.getString("inf") << '\n';
    for (const std::string& w : s.getStringArray("warnings"))
        for (const std::string& l : cmdutil::wrapped("warning:           ", std::string(19, ' '), w)) out << l << '\n';
    if (s.contains("event"))
        out << "event:             " << s.getString("event") << "  (location " << s.getString("location") << ")\n";
}

}  // namespace

int open(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        // the first record makes the project: no init needed before it
        try {
            project = Project::create(fs::current_path());
        } catch (const std::exception& ex) {
            return cli::emit(cli::fail(ex.what(), "open"), json);
        }
        if (!json) std::cout << "Initialized empty comtrader project in " << project->dir().string() << '\n';
    }

    const std::vector<std::string> files = args.positionals({"--as", "--dtype", "--rate"});
    if (files.empty()) {
        return cli::emit(cli::fail("usage: open FILE [--as ALIAS] [--rate HZ]", "open"), json);
    }
    const std::string as_alias = args.value("--as", "");
    double rate = 0.0;
    if (args.has("--rate")) {
        const std::string r = args.value("--rate", "");
        char* end = nullptr;
        rate = std::strtod(r.c_str(), &end);
        if (r.empty() || *end != '\0' || !(rate > 0) || !std::isfinite(rate))
            return cli::emit(cli::fail("--rate takes the sampling rate in Hz, a number above 0 (not '" + r + "')", "open"), json);
    }
    if (files.size() > 1 && !as_alias.empty()) {
        return cli::emit(cli::fail("--as cannot be used when opening multiple files", "open"), json);
    }

    try {
        if (!as_alias.empty()) cmdutil::checkAlias(as_alias);
        Json opened = Json::array();
        for (const std::string& file : files) {
            std::string alias;
            Json meta;
            Json entry = Json::object();
            std::string opened_path;
            std::vector<std::pair<std::string, Json>> pcap_more;  // a capture's records past its first
            if (isCanonicalStore(file)) {
                // native store: adopt it verbatim, no conversion
                alias = as_alias.empty()
                            ? cmdutil::plainAlias(fs::is_directory(file) ? fs::path(file).filename().string()
                                                                : fs::path(file).stem().string())
                            : as_alias;
                const fs::path record_dir = project->signalsDir() / alias;
                fs::create_directories(record_dir);
                const bool there = fs::exists(record_dir / "meta.json");
                adoptStore(file, record_dir);
                try {
                    meta = store::readMeta(record_dir);
                } catch (const std::exception&) {
                    if (!there) fs::remove_all(record_dir);     // (what was copied is not a record this program reads)
                    throw;
                }
                meta.put("record", alias);
                entry.put("store", file);
                opened_path = file;
            } else if (io::CevReader::matches(file)) {
                // a SEL compressed event report: read once into a store
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(file).stem().string()) : as_alias;
                const fs::path record_dir = project->signalsDir() / alias;
                fs::create_directories(record_dir);
                meta = io::CevReader::import(file, alias, record_dir);
                entry.put("cev", file);
                opened_path = file;
                if (const double bad = meta.getValue("source")->getDouble("checksum_errors", 0.0); bad > 0)
                    std::cerr << "warning: " << file << ": " << bad << " lines fail their checksum\n";
            } else if (io::PowerFactoryReader::matches(file)) {
                // PowerFactory's results export: read once into a store
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(file).stem().string()) : as_alias;
                const fs::path record_dir = project->signalsDir() / alias;
                fs::create_directories(record_dir);
                meta = io::PowerFactoryReader::import(file, alias, record_dir);
                entry.put("powerfactory", file);
                opened_path = file;
                if (const Json* r = meta.getValue("source")->getValue("resampled")) {
                    char b[160];
                    std::snprintf(b, sizeof b, "the simulation's steps put on a constant step of %g s (%g of %g samples were off it)",
                                  r->getDouble("step", 0.0), r->getDouble("samples_off_grid", 0.0), r->getDouble("samples_in", 0.0));
                    std::cerr << "note: " << file << ": " << b << '\n';
                }
            } else if (io::CsvReader::matches(file)) {
                // a table of samples in text: read once into a store
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(file).stem().string()) : as_alias;
                const fs::path record_dir = project->signalsDir() / alias;
                fs::create_directories(record_dir);
                meta = io::CsvReader::import(file, alias, record_dir, rate);
                entry.put("csv", file);
                opened_path = file;
            } else if (io::PscadReader::matches(file)) {
                // a PSCAD run: its .inf and its .out files, read once into a store
                const std::string inf = io::PscadReader::index(file);
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(inf).stem().string()) : as_alias;
                const fs::path record_dir = project->signalsDir() / alias;
                fs::create_directories(record_dir);
                meta = io::PscadReader::import(file, alias, record_dir);
                entry.put("pscad", inf);
                opened_path = inf;
            } else if (io::PcapReader::matches(file)) {
                // a capture of a process bus: a record of each Sampled Values
                // stream, and one of the GOOSE
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(file).stem().string()) : as_alias;
                auto got = io::PcapReader::import(file, alias, [&](const std::string& name) {
                    return project->signalsDir() / name;
                });
                entry.put("pcap", file);
                opened_path = file;
                for (std::size_t k = 0; k < got.size(); ++k) {
                    const Json& m = got[k].meta;
                    std::string what;
                    if (const Json* sv = m.getValue("sv")) {
                        char b[200];
                        std::snprintf(b, sizeof b, "Sampled Values '%s' (APPID %s, %g Hz, %g samples lost)",
                                      sv->getString("svID", "").c_str(), sv->getString("APPID", "").c_str(),
                                      sv->getDouble("smpRate", 0.0), sv->getDouble("lost", 0.0));
                        what = b;
                    } else {
                        what = "GOOSE: " + std::to_string(m.getValue("goose")->arrayItems().size()) + " control blocks";
                    }
                    std::cerr << "note: " << file << ": " << got[k].record << " is " << what << '\n';
                    if (const std::vector<std::string> sk = m.getValue("source")->getStringArray("skipped"); !sk.empty()) {
                        std::string list;
                        for (const std::string& x : sk) list += (list.empty() ? "" : ", ") + x;
                        std::cerr << "note: " << file << ": " << got[k].record << ": passed over " << list << '\n';
                    }
                }
                alias = got.front().record;
                meta = got.front().meta;
                for (std::size_t k = 1; k < got.size(); ++k) pcap_more.emplace_back(got[k].record, got[k].meta);
            } else if (io::MatReader::matches(file)) {
                // a MATLAB file: read once into a store
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(file).stem().string()) : as_alias;
                const fs::path record_dir = project->signalsDir() / alias;
                fs::create_directories(record_dir);
                meta = io::MatReader::import(file, alias, record_dir, rate);
                entry.put("mat", file);
                opened_path = file;
                if (const std::vector<std::string> sk = meta.getValue("source")->getStringArray("skipped"); !sk.empty()) {
                    std::string list;
                    for (const std::string& x : sk) list += (list.empty() ? "" : ", ") + x;
                    std::cerr << "note: " << file << ": passed over " << list << '\n';
                }
            } else if (ComtradeReader::isCff(file)) {
                // a 2013 combined file: its sections go into the store as cfg/dat/hdr
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(file).stem().string()) : as_alias;
                const fs::path record_dir = project->signalsDir() / alias;
                fs::create_directories(record_dir);
                const RecordPaths paths = ComtradeReader::splitCff(file, (record_dir / "source").string());
                meta = ComtradeReader::readMeta(paths.cfg, alias);
                if (const Json* s = meta.getValue("source")) {
                    Json src = *s;
                    src.put("cff", file);
                    if (fs::exists(record_dir / "source.hdr")) src.put("hdr", "source.hdr");
                    meta.put("source", src);
                }
                entry.put("stem", paths.stem);
                entry.put("cfg", paths.cfg);
                entry.put("dat", paths.dat);
                entry.put("cff", file);
                opened_path = file;
            } else if (io::Pl4Reader::matches(file)) {
                // pl4 is a single-file record (no siblings)
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(file).stem().string()) : as_alias;
                meta = io::Pl4Reader::readMeta(file, alias);
                const fs::path p(file);
                entry.put("stem", (p.parent_path() / p.stem()).string());
                entry.put("pl4", file);
                opened_path = file;
            } else {
                if (std::string ext = fs::path(file).extension().string(); ext == ".txt" || ext == ".TXT")
                    throw std::runtime_error(file + ": not a record it reads (a .txt is read when it is PowerFactory's "
                                                    "results export, its header a row of variables, b:tnow in s...)");
                const RecordPaths paths = ComtradeReader::resolve(file);
                alias = as_alias.empty() ? cmdutil::plainAlias(fs::path(paths.stem).filename().string()) : as_alias;
                meta = ComtradeReader::readMeta(file, alias);
                entry.put("stem", paths.stem);
                entry.put("cfg", paths.cfg);
                entry.put("dat", paths.dat);
                opened_path = paths.cfg;
            }

            // A COMTRADE sampled at several rates: a record of each rate,
            // the first under the alias, the others ALIAS~2, ALIAS~3...; one
            // with no rate (nrates 0), at the rate its stamps show, or a
            // record of each run of them a constant step apart.
            std::vector<std::tuple<std::string, Json, Json>> parts;
            const std::string cfg_path = entry.getString("cfg", "");
            const RecordPaths whole{entry.getString("stem", ""), cfg_path, entry.getString("dat", "")};
            const bool split = !cfg_path.empty() && !ComtradeReader::hasOneRate(cfg_path);
            if (split && whole.dat.empty()) throw std::runtime_error("no .dat for " + cfg_path);
            const int nrates = split ? ComtradeReader::rateCount(whole) : 1;
            if (split) {
                for (int k = 1; k <= nrates; ++k) {
                    const std::string a = k == 1 ? alias : alias + "~" + std::to_string(k);
                    const fs::path dir = project->signalsDir() / a;
                    fs::create_directories(dir);
                    const RecordPaths part = ComtradeReader::splitRate(whole, k, (dir / "rate").string());
                    Json m = ComtradeReader::readMeta(part.cfg, a);
                    Json src = *m.getValue("source");
                    if (k == 1) {   // what the whole .cfg has off the standard (its rate that is none), said once
                        std::vector<std::string> w = src.getStringArray("warnings");
                        for (const std::string& x : ComtradeReader::cfgWarnings(cfg_path))
                            if (std::find(w.begin(), w.end(), x) == w.end()) w.push_back(x);
                        Json arr = Json::array();
                        for (const std::string& x : w) arr.push(x);
                        if (!w.empty()) src.put("warnings", arr);
                    }
                    if (entry.contains("cff")) src.put("cff", entry.getString("cff", ""));
                    if (const Json* h = meta.getValue("source"); h && h->contains("hdr")) src.put("hdr", h->getString("hdr", ""));
                    Json rate = Json::object();
                    rate.put("part", static_cast<double>(k));
                    rate.put("of", static_cast<double>(nrates));
                    rate.put("cfg", cfg_path);
                    rate.put("dat", whole.dat);
                    src.put("rate", rate);
                    m.put("source", src);
                    Json e = entry;
                    e.put("stem", part.stem);
                    e.put("cfg", part.cfg);
                    e.put("dat", part.dat);
                    parts.emplace_back(a, m, e);
                }
            } else {
                parts.emplace_back(alias, meta, entry);
                for (auto& [a, m] : pcap_more) parts.emplace_back(a, m, entry);
            }

            // what the file has off the standard, read anyway: said once
            std::set<std::string> said;
            for (auto& [a, m, e] : parts) {
                if (const Json* src = m.getValue("source"))
                    for (const std::string& w : src->getStringArray("warnings"))
                        if (said.insert(w).second) std::cerr << "warning: " << opened_path << ": " << w << '\n';
            }
            for (auto& [a, m, e] : parts) {
                const fs::path record_dir = project->signalsDir() / a;
                fs::create_directories(record_dir);
                writeFile(record_dir / "meta.json", m.dump());

                Json& session = project->session();
                Json records = session.contains("records") ? *session.getValue("records") : Json::object();
                e.put("meta", ("signals/" + a + "/meta.json"));
                records.put(a, e);
                session.put("records", records);
                if (session.getString("active", "").empty()) {
                    session.put("active", a);
                }
                opened.push(summary(m));
            }
            project->appendHistory("open " + opened_path + " --as " + alias);
        }
        project->save();

        Json response = cli::ok();
        response.put("records", opened);
        if (json) {
            return cli::emit(response, true);
        }
        for (const Json& rec : opened.arrayItems()) {
            std::cout << "opened " << rec.getString("record") << ": "
                      << rec.getDouble("analog_channels") << " analog, "
                      << rec.getDouble("digital_channels") << " digital, ";
            if (const Json* clocks = rec.getValue("clocks"); clocks != nullptr && !rec.contains("sample_rate")) {
                std::cout << clocks->arrayItems().size() << " clocks";
                const char* sep = ": ";
                for (const Json& c : clocks->arrayItems()) {
                    std::cout << sep << c.getString("name") << " " << c.getDouble("samples") << " samples @ "
                              << c.getDouble("sample_rate") << " Hz";
                    sep = ", ";
                }
                std::cout << '\n';
                continue;
            }
            std::cout << rec.getDouble("samples") << " samples @ "
                      << rec.getDouble("sample_rate") << " Hz\n";
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "open"), json);
    }
}

int info(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    const std::vector<std::string> targets = args.positionals();

    try {
        // Zero or one target: single record (project active or explicit).
        if (targets.size() <= 1) {
            const std::string target = targets.empty() ? std::string() : targets.front();
            const Json meta = resolveMeta(project, target);
            const Json s = summary(meta);
            if (json) {
                Json response = s;
                response.put("ok", true);
                return cli::emit(response, true);
            }
            printInfo(s, std::cout);
            // the header a .cff carries (HDR): free text from whoever wrote the record
            // (a .cff's is in the store, beside meta.json; a .cfg's, beside it)
            if (const Json* src = meta.getValue("source"); src && (project || fs::path(src->getString("hdr", "")).is_absolute())) {
                const fs::path hdr = (project ? project->signalsDir() / meta.getString("record", "") : fs::path())
                                     / src->getString("hdr", "");
                if (!src->getString("hdr", "").empty() && fs::exists(hdr)) {
                    std::cout << "header:\n";
                    std::istringstream in(readFile(hdr));
                    for (std::string line; std::getline(in, line);) {
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        std::cout << "  " << line << '\n';
                    }
                }
            }
            return 0;
        }

        // Multiple targets (stateless bulk): JSON-lines, one object per file.
        int failures = 0;
        for (const std::string& target : targets) {
            try {
                const Json meta = resolveMeta(project, target);
                Json s = summary(meta);
                s.put("ok", true);
                std::cout << s.dump() << '\n';
            } catch (const std::exception& ex) {
                ++failures;
                std::cout << cli::fail(ex.what(), "info").dump() << '\n';
            }
        }
        return failures == 0 ? 0 : 2;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "info"), json);
    }
}

int channels(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();

    std::string type = "all";
    std::string target;
    for (const std::string& token : args.positionals()) {
        if (token == "analog" || token == "digital" || token == "all") {
            type = token;
        } else {
            target = token;
        }
    }

    try {
        const Json meta = resolveMeta(project, target);
        const std::vector<std::string> analog = analogIds(meta);
        const std::vector<std::string> digital = digitalIds(meta);

        if (json) {
            Json response = cli::ok();
            response.put("record", meta.getString("record", ""));
            response.put("type", type);
            if (type != "digital") {
                Json arr = Json::array();
                for (const auto& id : analog) arr.push(id);
                response.put("analog", arr);
                // of a record of several time bases: the one each channel is on
                if (meta.contains("clocks")) {
                    Json on = Json::object();
                    for (const auto& id : analog) on.put(id, store::clockOf(meta, id));
                    response.put("clock", on);
                }
            }
            if (type != "analog") {
                Json arr = Json::array();
                for (const auto& id : digital) arr.push(id);
                response.put("digital", arr);
            }
            return cli::emit(response, true);
        }

        if (type != "digital") {
            const bool clocks = meta.contains("clocks") && store::clocksOf(meta).size() > 1;
            for (const auto& id : analog) {
                std::cout << "A " << id;
                if (clocks) std::cout << "  [" << store::clockOf(meta, id) << "]";
                std::cout << '\n';
            }
        }
        if (type != "analog") {
            for (const auto& id : digital) std::cout << "D " << id << '\n';
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "channels"), json);
    }
}

}  // namespace commands
