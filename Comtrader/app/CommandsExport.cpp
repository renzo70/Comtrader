#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "app/Frequency.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "io/ComtradeWriter.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;

namespace {

// Channel names selected for `record` from a qualified selection list.
std::vector<std::string> selectedFor(const Project& project, const char* key,
                                     const std::string& record) {
    std::vector<std::string> out;
    if (const Json* sel = project.session().getValue("selection")) {
        for (const auto& q : sel->getStringArray(key)) {
            const ChannelRef r = parseRef(project, q);
            if (r.record == record) out.push_back(r.channel);
        }
    }
    return out;
}

// Reconstruct a per-sample digital state vector from initial + transitions
// (times in the record's own, sample 0 at `start`).
std::vector<int> reconstruct(const Json& sig, long n, double step, double start) {
    std::vector<int> states(n, 0);
    int cur = static_cast<int>(sig.getDouble("initial", 0.0));
    struct Tr { double t; int s; };
    std::vector<Tr> trs;
    if (const Json* tr = sig.getValue("transitions"); tr && tr->isArray()) {
        for (const Json& p : tr->arrayItems()) {
            if (p.isArray() && p.arrayItems().size() >= 2) {
                trs.push_back({p.arrayItems()[0].asDouble(0.0),
                               static_cast<int>(p.arrayItems()[1].asDouble(0.0))});
            }
        }
    }
    std::stable_sort(trs.begin(), trs.end(), [](const Tr& a, const Tr& b) { return a.t < b.t; });
    std::size_t tp = 0;
    for (long i = 0; i < n; ++i) {
        const double t = start + static_cast<double>(i) * step;
        // a transition belongs to its nearest sample: a time a hair late must
        // not move it one sample on, nor swallow a one-sample pulse
        while (tp < trs.size() && trs[tp].t <= t + 0.5 * step) { cur = trs[tp].s; ++tp; }
        states[i] = cur;
    }
    return states;
}

// One of the files a record is written as: all of a record of one time base;
// of a record of several clocks, the signals of one of them (a COMTRADE file,
// a CSV, hold one rate), with the digitals where `digitals` says.
struct Part {
    store::Clock clock;       // (its name: "" for a record of one base)
    bool one_of_several = false;
    bool digitals = true;
};

// The parts a record is written in: one, or one for each of its clocks that
// has a selected signal, the slowest first. The digitals go with the fastest
// clock, where the instant of a change is rounded least (DESIGN 21.9, 3).
std::vector<Part> partsOf(const Project& project, const std::string& record, const Json& meta, std::vector<std::string>& left_out) {
    const std::vector<store::Clock> clocks = store::clocksOf(meta);
    if (!meta.contains("clocks") || clocks.size() < 2) return {Part{}};
    std::map<std::string, int> count;
    for (const char* kind : {"channels", "derived"})
        for (const std::string& name : selectedFor(project, kind, record)) {
            const std::string c = store::clockOf(meta, name);
            if (c.empty()) left_out.push_back(name);  // a series on a time base of its own
            else ++count[c];
        }
    const bool any_digital = !selectedFor(project, "digital", record).empty();
    std::vector<Part> parts;
    for (std::size_t k = 0; k < clocks.size(); ++k) {
        const bool fastest = k + 1 == clocks.size();
        if (count[clocks[k].name] == 0 && !(fastest && any_digital)) continue;
        parts.push_back({clocks[k], true, fastest});
    }
    return parts;
}

// PREFIX or FILE.ext with the part's clock in it: out/run -> out/run.fast, run.cff -> run.fast.cff
std::string pathFor(const std::string& path, const Part& part, bool has_extension) {
    if (!part.one_of_several) return path;
    if (!has_extension) return path + "." + part.clock.name;
    const fs::path p(path);
    return (p.parent_path() / (p.stem().string() + "." + part.clock.name + p.extension().string())).string();
}

// Gather the active record's selection into a WriteRecord (physical units):
// all of it, or the signals of one clock.
io::WriteRecord gather(const Project& project, const std::string& record, const Json& meta,
                       const std::string& revision, const std::string& freq = "", bool need_freq = true,
                       const Part& part = {}, std::vector<std::string>* left_out = nullptr) {
    const fs::path dir = project.signalsDir() / record;
    const auto ofPart = [&](const std::string& name) { return !part.one_of_several || store::clockOf(meta, name) == part.clock.name; };
    // COMTRADE-born records carry samples/sample_rate at the top; a canonical
    // store carries its time base under "time" (start/step/samples)
    long n = static_cast<long>(meta.getDouble("samples", 0.0));
    double rate = meta.getDouble("sample_rate", 0.0);
    if (const Json* time = meta.getValue("time")) {
        if (n == 0) n = static_cast<long>(time->getDouble("samples", 0.0));
        if (rate == 0.0) {
            const double st = time->getDouble("step", 0.0);
            if (st > 0.0) rate = 1.0 / st;
        }
    }
    double start = meta.getValue("time") != nullptr ? meta.getValue("time")->getDouble("start", 0.0) : 0.0;
    if (meta.contains("clocks")) {  // the part's clock, or the record's only one
        const store::Clock c = part.one_of_several ? part.clock : store::clocksOf(meta).front();
        n = static_cast<long>(c.samples);
        rate = c.rate();
        start = c.start;
    }
    const double step = rate > 0 ? 1.0 / rate : 0.0;

    io::WriteRecord rec;
    rec.station = meta.getString("station", "");
    rec.device = meta.getString("device", "");
    rec.revision = revision;
    // the system frequency: --freq, the record's, or the one all its voltages
    // show. Never a guess: COMTRADE has room for one, and every reader takes
    // it as the fundamental.
    rec.line_frequency = freq.empty() ? meta.getDouble("line_frequency", 0.0) : std::stod(freq);
    if (need_freq && !(rec.line_frequency > 0)) rec.line_frequency = frequencyFor("", project, record, meta, {}).hz;
    rec.samples = n;
    rec.sample_rate = rate;
    if (const Json* ts = meta.getValue("timestamps")) {
        rec.first_sample = ts->getString("first_sample", "");
        rec.trigger = ts->getString("trigger", "");
        rec.time_code = ts->getString("time_code", "");
        rec.local_code = ts->getString("local_code", "");
        rec.tmq_code = ts->getString("tmq_code", "");
        rec.leapsec = ts->getString("leapsec", "");
    }

    const Json* meta_analog = meta.getValue("analog");
    for (const std::string& name : selectedFor(project, "channels", record)) {
        if (!ofPart(name)) continue;
        const store::Column col = store::readColumn(dir, meta, name);
        io::WriteChannel ch;
        ch.name = name;
        ch.unit = col.unit;
        ch.values = col.values;
        if (meta_analog) {
            if (const Json* e = meta_analog->getValue(name)) {
                if (const Json* c = e->getValue("comtrade")) ch.comtrade = *c;
            }
        }
        rec.analog.push_back(std::move(ch));
    }
    for (const std::string& name : selectedFor(project, "derived", record)) {
        if (!ofPart(name)) continue;
        const store::Column col = store::readColumn(dir, meta, name);
        // a series kept on a time of its own (a phasor a cycle, a stretch): the
        // file holds one rate, and its samples are not the file's
        if (static_cast<long>(col.values.size()) != n || (rate > 0.0 && std::abs(col.sample_rate / rate - 1.0) > 1e-9) ||
            std::abs(col.start - start) > 0.5 * step) {
            if (left_out != nullptr) left_out->push_back(name);
            continue;
        }
        io::WriteChannel ch;
        ch.name = name;
        ch.unit = col.unit;
        ch.values = col.values;
        rec.analog.push_back(std::move(ch));  // derived: no comtrade passthrough
    }

    const std::vector<std::string> digitals = part.digitals ? selectedFor(project, "digital", record) : std::vector<std::string>{};
    if (!digitals.empty() && fs::exists(dir / "digital.json")) {
        const Json digital = Json::parseObject(readFile(dir / "digital.json"));
        const Json* meta_dig =
            meta.getValue("digital") ? meta.getValue("digital")->getValue("channels") : nullptr;
        for (const std::string& name : digitals) {
            const Json* sig = digital.getValue(name);
            io::WriteDigital d;
            d.name = name;
            d.states = sig ? reconstruct(*sig, n, step, start) : std::vector<int>(n, 0);
            if (meta_dig) {
                if (const Json* e = meta_dig->getValue(name)) {
                    if (const Json* c = e->getValue("comtrade")) d.comtrade = *c;
                }
            }
            rec.digital.push_back(std::move(d));
        }
    }
    return rec;
}

void writeCsvBundle(const fs::path& outdir, const io::WriteRecord& rec, const fs::path& store_dir,
                    const Json& meta, const std::string& analog_file = "analog.csv", double start = 0.0) {
    fs::create_directories(outdir);
    std::ofstream csv(outdir / analog_file);
    csv << std::setprecision(17) << "time";
    for (const auto& ch : rec.analog) csv << "," << ch.name;
    csv << "\n";
    const double step = rec.sample_rate > 0 ? 1.0 / rec.sample_rate : 0.0;
    for (long i = 0; i < rec.samples; ++i) {
        csv << start + i * step;
        for (const auto& ch : rec.analog) {
            csv << "," << (static_cast<std::size_t>(i) < ch.values.size() ? ch.values[i] : 0.0);
        }
        csv << "\n";
    }
    if (fs::exists(store_dir / "digital.json")) {
        fs::copy_file(store_dir / "digital.json", outdir / "digital.json",
                      fs::copy_options::overwrite_existing);
    }
    writeFile(outdir / "meta.json", meta.dump());
}

}  // namespace

int exportCmd(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "export"), json);
    }
    try {
        // the record named, else the active one
        const std::vector<std::string> pos = args.positionals(
            {"--comtrade", "--cff", "--csv", "--pkg", "--rev", "--dat", "--freq", "--hdr"});
        const std::string record = pos.empty() ? activeRecord(*project) : pos.front();
        if (record.empty()) return cli::emit(cli::fail("no active record", "export"), json);
        if (!hasRecord(*project, record)) return cli::emit(cli::fail("record not found: " + record, "export"), json);
        const Json meta = metaFromStore(*project, record);
        const fs::path store_dir = project->signalsDir() / record;
        // a record of several clocks: a file for each, which hold one rate
        std::vector<std::string> left_out;
        const std::vector<Part> parts = partsOf(*project, record, meta, left_out);
        const bool several = parts.empty() || parts.front().one_of_several;
        if (parts.empty()) throw std::runtime_error("nothing of " + record + " is selected to write: comtrader select " + record + " -a all");
        // (a record of one base: gather finds them, and they are said once)
        const auto warnLeftOut = [&] {
            std::sort(left_out.begin(), left_out.end());
            left_out.erase(std::unique(left_out.begin(), left_out.end()), left_out.end());
            for (const std::string& name : left_out)
                std::cerr << "warning: " << name << " is a series on a time of its own, not sampled as " << record
                          << (several ? "'s clocks" : "") << ": left out\n";
        };

        if (const std::string prefix = args.value("--comtrade", ""); !prefix.empty()) {
            const std::string rev = args.value("--rev", "2013");
            // FLOAT32 is 2013's; before it, 16-bit integers
            const std::string dat = args.value("--dat", rev == "2013" ? "float32" : "int16");
            Json response = cli::ok();
            Json files = Json::array();
            std::ostringstream said;
            for (const Part& part : parts) {
                const io::WriteRecord rec = gather(*project, record, meta, rev, args.value("--freq", ""), true, part, &left_out);
                std::string cfg_out, dat_out;
                std::vector<std::string> notes;
                io::writeComtrade(pathFor(prefix, part, false), rec, dat, cfg_out, dat_out, &notes);
                for (const std::string& n : notes) std::cerr << "warning: " << n << '\n';
                Json one = several ? Json::object() : cli::ok();
                one.put("cfg", cfg_out);
                one.put("dat", dat_out);
                one.put("analog", static_cast<double>(rec.analog.size()));
                one.put("digital", static_cast<double>(rec.digital.size()));
                one.put("format", dat);
                said << "wrote " << cfg_out << " + " << dat_out << " (" << rec.analog.size() << " analog, " << rec.digital.size()
                     << " digital, " << dat;
                if (several) {
                    one.put("clock", part.clock.name);
                    one.put("sample_rate", part.clock.rate());
                    files.push(one);
                    said << "; clock " << part.clock.name << ", " << fmtMeasure(part.clock.rate()) << " Hz";
                } else {
                    response = one;
                }
                said << ")\n";
            }
            warnLeftOut();
            if (several) response.put("files", files);
            if (json) return cli::emit(response, true);
            std::cout << said.str();
            return 0;
        }

        if (const std::string file = args.value("--cff", ""); !file.empty()) {
            const std::string dat = args.value("--dat", "float32");
            std::string hdr;
            if (const std::string h = args.value("--hdr", ""); !h.empty()) {
                std::ifstream in(h, std::ios::binary);
                if (!in.is_open()) return cli::emit(cli::fail("cannot read " + h, "export"), json);
                hdr.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }
            Json response = cli::ok();
            Json files = Json::array();
            std::ostringstream said;
            for (const Part& part : parts) {
                const io::WriteRecord rec = gather(*project, record, meta, "2013", args.value("--freq", ""), true, part, &left_out);
                const std::string out = pathFor(file, part, true);
                std::vector<std::string> notes;
                io::writeCff(out, rec, dat, hdr, &notes);
                for (const std::string& n : notes) std::cerr << "warning: " << n << '\n';
                Json one = several ? Json::object() : cli::ok();
                one.put("cff", out);
                one.put("analog", static_cast<double>(rec.analog.size()));
                one.put("digital", static_cast<double>(rec.digital.size()));
                one.put("format", dat);
                said << "wrote " << out << " (" << rec.analog.size() << " analog, " << rec.digital.size() << " digital, " << dat;
                if (several) {
                    one.put("clock", part.clock.name);
                    one.put("sample_rate", part.clock.rate());
                    files.push(one);
                    said << "; clock " << part.clock.name << ", " << fmtMeasure(part.clock.rate()) << " Hz";
                } else {
                    response = one;
                }
                said << ")\n";
            }
            warnLeftOut();
            if (several) response.put("files", files);
            if (json) return cli::emit(response, true);
            std::cout << said.str();
            return 0;
        }

        if (const std::string dir = args.value("--csv", ""); !dir.empty()) {
            Json response = cli::ok();
            response.put("dir", dir);
            Json files = Json::array();
            std::size_t analog = 0;
            std::ostringstream said;
            for (const Part& part : parts) {
                const io::WriteRecord rec = gather(*project, record, meta, args.value("--rev", "2013"), args.value("--freq", ""), false, part, &left_out);
                // (a record of one base: analog.csv, its time from 0 as it always was)
                const std::string name = several ? "analog." + part.clock.name + ".csv" : "analog.csv";
                writeCsvBundle(dir, rec, store_dir, meta, name, several ? part.clock.start : 0.0);
                analog += rec.analog.size();
                if (!several) continue;
                Json one = Json::object();
                one.put("file", name);
                one.put("clock", part.clock.name);
                one.put("sample_rate", part.clock.rate());
                one.put("analog", static_cast<double>(rec.analog.size()));
                one.put("rows", static_cast<double>(rec.samples));
                files.push(one);
                said << "  " << name << ": " << rec.analog.size() << " analog, " << rec.samples << " rows (clock " << part.clock.name
                     << ", " << fmtMeasure(part.clock.rate()) << " Hz)\n";
            }
            response.put("analog", static_cast<double>(analog));
            warnLeftOut();
            if (several) response.put("files", files);
            if (json) return cli::emit(response, true);
            std::cout << "wrote CSV bundle to " << dir << "\n" << said.str();
            return 0;
        }

        if (const std::string dir = args.value("--pkg", ""); !dir.empty()) {
            // Copy materialized columns + a manifest from meta.
            fs::create_directories(fs::path(dir) / "analog");
            Json analog = Json::object();
            auto addColumns = [&](const Json* container) {
                if (container == nullptr) return;
                for (const auto& [name, e] : container->objectItems()) {
                    const std::string file = e.getString("file", "");
                    if (file.empty()) continue;  // not materialized
                    const std::string dst = "analog/" + file;
                    fs::copy_file(store_dir / file, fs::path(dir) / dst,
                                  fs::copy_options::overwrite_existing);
                    Json me = Json::object();
                    me.put("file", dst);
                    me.put("dtype", e.getString("dtype", "<f4"));
                    if (const Json* s = e.getValue("samples")) me.put("samples", *s);
                    if (const Json* s = e.getValue("stats")) me.put("stats", *s);
                    if (const std::string c = store::clockOf(meta, name); !c.empty()) me.put("clock", c);
                    analog.put(name, me);
                }
            };
            addColumns(meta.getValue("analog"));
            addColumns(meta.getValue("derived"));
            if (fs::exists(store_dir / "digital.json")) {
                fs::copy_file(store_dir / "digital.json", fs::path(dir) / "digital.json",
                              fs::copy_options::overwrite_existing);
            }
            Json manifest = Json::object();
            manifest.put("format", "comtrader-package-v1");
            manifest.put("record", record);
            // the time of its signals: the record's rate, or its clocks as the record says them
            if (const Json* clocks = meta.getValue("clocks")) {
                manifest.put("clocks", *clocks);
            } else {
                const store::Clock c = store::clocksOf(meta).front();
                manifest.put("samples", c.samples);
                manifest.put("sample_rate", c.rate());
            }
            manifest.put("digital", "digital.json");
            manifest.put("analog", analog);
            writeFile(fs::path(dir) / "manifest.json", manifest.dump());
            Json response = cli::ok();
            response.put("package", dir);
            if (json) return cli::emit(response, true);
            std::cout << "wrote package to " << dir << "\n";
            return 0;
        }

        if (args.has("--mat")) {
            return cli::emit(cli::fail("--mat not yet implemented; use --csv or .f32 + scipy.io", "export"), json);
        }
        return cli::emit(cli::fail("usage: export --comtrade PREFIX | --csv DIR | --pkg DIR", "export"), json);
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "export"), json);
    }
}

}  // namespace commands
