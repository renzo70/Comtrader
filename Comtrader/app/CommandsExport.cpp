#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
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

// Gather the active record's selection into a WriteRecord (physical units).
io::WriteRecord gather(const Project& project, const std::string& record, const Json& meta,
                       const std::string& revision, const std::string& freq = "", bool need_freq = true) {
    const fs::path dir = project.signalsDir() / record;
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
    const double step = rate > 0 ? 1.0 / rate : 0.0;
    const double start = meta.getValue("time") != nullptr ? meta.getValue("time")->getDouble("start", 0.0) : 0.0;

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
        const store::Column col = store::readColumn(dir, meta, name);
        io::WriteChannel ch;
        ch.name = name;
        ch.unit = col.unit;
        ch.values = col.values;
        rec.analog.push_back(std::move(ch));  // derived: no comtrade passthrough
    }

    const std::vector<std::string> digitals = selectedFor(project, "digital", record);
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
                    const Json& meta) {
    fs::create_directories(outdir);
    std::ofstream csv(outdir / "analog.csv");
    csv << std::setprecision(17) << "time";
    for (const auto& ch : rec.analog) csv << "," << ch.name;
    csv << "\n";
    const double step = rec.sample_rate > 0 ? 1.0 / rec.sample_rate : 0.0;
    for (long i = 0; i < rec.samples; ++i) {
        csv << i * step;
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
        requireOneClock(meta, record, "export");
        const fs::path store_dir = project->signalsDir() / record;

        if (const std::string prefix = args.value("--comtrade", ""); !prefix.empty()) {
            const std::string rev = args.value("--rev", "2013");
            // FLOAT32 is 2013's; before it, 16-bit integers
            const std::string dat = args.value("--dat", rev == "2013" ? "float32" : "int16");
            const io::WriteRecord rec = gather(*project, record, meta, rev, args.value("--freq", ""));
            std::string cfg_out, dat_out;
            std::vector<std::string> notes;
            io::writeComtrade(prefix, rec, dat, cfg_out, dat_out, &notes);
            for (const std::string& n : notes) std::cerr << "warning: " << n << '\n';
            Json response = cli::ok();
            response.put("cfg", cfg_out);
            response.put("dat", dat_out);
            response.put("analog", static_cast<double>(rec.analog.size()));
            response.put("digital", static_cast<double>(rec.digital.size()));
            response.put("format", dat);
            if (json) return cli::emit(response, true);
            std::cout << "wrote " << cfg_out << " + " << dat_out << " (" << rec.analog.size()
                      << " analog, " << rec.digital.size() << " digital, " << dat << ")\n";
            return 0;
        }

        if (const std::string file = args.value("--cff", ""); !file.empty()) {
            const std::string dat = args.value("--dat", "float32");
            const io::WriteRecord rec = gather(*project, record, meta, "2013", args.value("--freq", ""));
            std::string hdr;
            if (const std::string h = args.value("--hdr", ""); !h.empty()) {
                std::ifstream in(h, std::ios::binary);
                if (!in.is_open()) return cli::emit(cli::fail("cannot read " + h, "export"), json);
                hdr.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }
            std::vector<std::string> notes;
            io::writeCff(file, rec, dat, hdr, &notes);
            for (const std::string& n : notes) std::cerr << "warning: " << n << '\n';
            Json response = cli::ok();
            response.put("cff", file);
            response.put("analog", static_cast<double>(rec.analog.size()));
            response.put("digital", static_cast<double>(rec.digital.size()));
            response.put("format", dat);
            if (json) return cli::emit(response, true);
            std::cout << "wrote " << file << " (" << rec.analog.size() << " analog, " << rec.digital.size()
                      << " digital, " << dat << ")\n";
            return 0;
        }

        if (const std::string dir = args.value("--csv", ""); !dir.empty()) {
            const io::WriteRecord rec = gather(*project, record, meta, args.value("--rev", "2013"), args.value("--freq", ""), false);
            writeCsvBundle(dir, rec, store_dir, meta);
            Json response = cli::ok();
            response.put("dir", dir);
            response.put("analog", static_cast<double>(rec.analog.size()));
            if (json) return cli::emit(response, true);
            std::cout << "wrote CSV bundle to " << dir << "\n";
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
            manifest.put("samples", meta.getDouble("samples", 0.0));
            manifest.put("sample_rate", meta.getDouble("sample_rate", 0.0));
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
