#include "app/Commands.hpp"

#include <algorithm>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "core/Comtrade.hpp"
#include "io/Pl4Reader.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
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

std::vector<std::string> splitCsv(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream stream(text);
    std::string token;
    while (std::getline(stream, token, ',')) {
        if (!token.empty()) {
            out.push_back(token);
        }
    }
    return out;
}

std::string join(const std::vector<std::string>& items, char sep) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i != 0) out.push_back(sep);
        out += items[i];
    }
    return out;
}

Json toArray(const std::vector<std::string>& items) {
    Json arr = Json::array();
    for (const auto& item : items) arr.push(item);
    return arr;
}

// Merge `additions` into an existing string list, preserving order, no dups.
std::vector<std::string> mergeUnique(std::vector<std::string> base,
                                     const std::vector<std::string>& additions) {
    std::set<std::string> seen(base.begin(), base.end());
    for (const auto& a : additions) {
        if (seen.insert(a).second) base.push_back(a);
    }
    return base;
}

const Json* recordEntry(const Project& project, const std::string& record) {
    const Json* records = project.session().getValue("records");
    if (records == nullptr || !records->contains(record)) {
        return nullptr;
    }
    return records->getValue(record);
}

std::string activeRecord(const Project& project) {
    return project.session().getString("active", "");
}

}  // namespace

int select(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "select"), json);
    }

    try {
        std::vector<std::string> analog =
            splitCsv(args.value("-a", args.value("--analog", "")));
        std::vector<std::string> digital =
            splitCsv(args.value("-d", args.value("--digital", "")));
        if (analog.empty() && digital.empty()) {
            return cli::emit(cli::fail("nothing to select: use -a and/or -d", "select"), json);
        }
        std::string dtype = args.value("--dtype", "f32");
        if (dtype != "f32" && dtype != "f64") {
            return cli::emit(cli::fail("--dtype must be f32 or f64", "select"), json);
        }

        const std::vector<std::string> pos =
            args.positionals({"-a", "--analog", "-d", "--digital", "--dtype"});
        const std::string record = pos.empty() ? activeRecord(*project) : pos.front();
        if (record.empty()) {
            return cli::emit(cli::fail("no active record; specify a record", "select"), json);
        }
        const Json* entry = recordEntry(*project, record);
        if (entry == nullptr) {
            return cli::emit(cli::fail("record not found: " + record, "select"), json);
        }

        const fs::path record_dir = project->signalsDir() / record;
        Json meta = store::readMeta(record_dir);

        // Validate requested channels against the catalog.
        const Json* meta_analog = meta.getValue("analog");
        const Json* meta_digital_channels =
            meta.getValue("digital") ? meta.getValue("digital")->getValue("channels") : nullptr;
        // "all": every channel of the catalog, in the record's own order
        auto everyChannel = [](const Json* catalog, const char* index_key) {
            std::vector<std::pair<double, std::string>> order;
            if (catalog != nullptr) {
                for (const auto& [name, e] : catalog->objectItems()) {
                    const Json* c = e.getValue("comtrade");
                    const double idx = c ? c->getDouble(index_key, 0.0) : 0.0;
                    order.emplace_back(idx, name);
                }
            }
            std::stable_sort(order.begin(), order.end(),
                             [](const auto& x, const auto& y) { return x.first < y.first; });
            std::vector<std::string> names;
            for (auto& o : order) names.push_back(o.second);
            return names;
        };
        if (analog.size() == 1 && analog.front() == "all") analog = everyChannel(meta_analog, "an");
        if (digital.size() == 1 && digital.front() == "all") digital = everyChannel(meta_digital_channels, "dn");
        // a group stands for its members (P.v: P.a.v, P.b.v, P.c.v)
        for (auto* list : {&analog, &digital}) {
            std::vector<std::string> each;
            for (const auto& ch : *list) {
                const std::vector<std::string> m = cmdutil::groupMembers(meta, ch);
                if (m.empty()) each.push_back(ch);
                else each.insert(each.end(), m.begin(), m.end());
            }
            *list = each;
        }
        for (const auto& ch : analog) {
            if (meta_analog == nullptr || !meta_analog->contains(ch)) {
                return cli::emit(cli::fail("unknown analog channel: " + ch, "select"), json);
            }
        }
        for (const auto& ch : digital) {
            if (meta_digital_channels == nullptr || !meta_digital_channels->contains(ch)) {
                return cli::emit(cli::fail("unknown digital channel: " + ch, "select"), json);
            }
        }

        // (a meta that names no source is a store's own: a CTP run, a frozen
        // live stretch; one read from a file always says which)
        const std::string source_format =
            meta.getValue("source") ? meta.getValue("source")->getString("format", "comtrade")
                                    : "store";
        store::MaterializeResult result;
        if (source_format != "comtrade" && source_format != "pl4") {
            // Native CTP store: the per-channel .f64 columns already exist
            // (this IS the on-disk format), so there is nothing to convert.
            // select just records the choice; validate each channel carries a
            // materialized column in the catalog.
            result.signals = Json::object();
            for (const auto& ch : analog) {
                const Json* a = meta_analog ? meta_analog->getValue(ch) : nullptr;
                if (a == nullptr || a->getString("file", "").empty()) {
                    return cli::emit(
                        cli::fail("channel not present in store: " + ch, "select"), json);
                }
                result.signals.put(ch, *a);
            }
            result.digital_count = static_cast<int>(digital.size());
        } else {
            if (source_format == "pl4" && !digital.empty()) {
                return cli::emit(cli::fail("pl4 records carry no digital channels", "select"),
                                 json);
            }
            result =
                source_format == "pl4"
                    ? store::materializePl4(record_dir, meta, entry->getString("pl4", ""),
                                            analog, dtype)
                    : store::materialize(record_dir, meta, entry->getString("cfg", ""),
                                         entry->getString("dat", ""), analog, digital, dtype);

            // Merge materialized signal info back into meta.analog[ch].
            if (meta_analog != nullptr) {
                Json analog_obj = *meta_analog;
                for (const auto& [name, sig] : result.signals.objectItems()) {
                    Json ch =
                        analog_obj.contains(name) ? *analog_obj.getValue(name) : Json::object();
                    ch.put("file", sig.getString("file", ""));
                    ch.put("dtype", sig.getString("dtype", ""));
                    if (const Json* samples = sig.getValue("samples")) ch.put("samples", *samples);
                    if (const Json* stats = sig.getValue("stats")) ch.put("stats", *stats);
                    // the samples the .dat marks missing, kept as NaN
                    if (const Json* missing = sig.getValue("missing")) {
                        ch.put("missing", *missing);
                        std::cerr << "warning: " << cmdutil::qualify(record, name) << ": "
                                  << missing->asDouble(0.0) << " of " << sig.getDouble("samples", 0.0)
                                  << " samples missing in the .dat (NaN)\n";
                    } else {
                        ch.erase("missing");
                    }
                    analog_obj.put(name, ch);
                }
                meta.put("analog", analog_obj);
            }
            writeFile(record_dir / "meta.json", meta.dump());
        }

        // Update the selection in the session.
        Json& session = project->session();
        Json selection = session.contains("selection") ? *session.getValue("selection") : Json::object();
        std::vector<std::string> qualified_analog, qualified_digital;
        for (const auto& ch : analog) qualified_analog.push_back(cmdutil::qualify(record, ch));
        for (const auto& ch : digital) qualified_digital.push_back(cmdutil::qualify(record, ch));
        selection.put("channels",
                      toArray(mergeUnique(selection.getStringArray("channels"), qualified_analog)));
        selection.put("digital",
                      toArray(mergeUnique(selection.getStringArray("digital"), qualified_digital)));
        session.put("selection", selection);

        std::string history = "select " + record;
        if (!analog.empty()) history += " -a " + join(analog, ',');
        if (!digital.empty()) history += " -d " + join(digital, ',');
        if (dtype != "f32") history += " --dtype " + dtype;
        project->appendHistory(history);
        project->save();

        // Build response with absolute store paths.
        Json signals = Json::object();
        for (const auto& [name, sig] : result.signals.objectItems()) {
            Json out = sig;
            out.put("file", (record_dir / sig.getString("file", "")).string());
            signals.put(name, out);
        }
        Json response = cli::ok();
        response.put("record", record);
        response.put("signals", signals);
        if (!digital.empty()) {
            response.put("digital", (record_dir / "digital.json").string());
        }
        if (json) {
            return cli::emit(response, true);
        }
        // (where the store keeps them is the store's business: --json says it)
        std::cout << "selected " << record << ": " << signals.objectItems().size() << " analog";
        if (!digital.empty()) std::cout << ", " << result.digital_count << " digital";
        std::cout << '\n';
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "select"), json);
    }
}

int window(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "window"), json);
    }
    const std::vector<std::string> pos = args.positionals({"--ref"});
    if (pos.empty()) {
        return cli::emit(cli::fail("usage: window START,END [--ref start|trigger]", "window"), json);
    }
    try {
        const std::vector<std::string> parts = splitCsv(pos.front());
        if (parts.size() < 2) {
            return cli::emit(cli::fail("window must be START,END", "window"), json);
        }
        const double start = std::stod(parts[0]);
        const double end = std::stod(parts[1]);
        const std::string ref = args.value("--ref", "start");

        Json& session = project->session();
        Json selection = session.contains("selection") ? *session.getValue("selection") : Json::object();
        Json win = Json::array();
        win.push(start);
        win.push(end);
        selection.put("window", win);
        selection.put("window_ref", ref);
        session.put("selection", selection);
        project->appendHistory("window " + pos.front() + " --ref " + ref);
        project->save();

        Json response = cli::ok();
        response.put("window", win);
        response.put("ref", ref);
        if (json) {
            return cli::emit(response, true);
        }
        std::cout << "window: [" << start << ", " << end << "] ref=" << ref << '\n';
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "window"), json);
    }
}

int samples(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "samples"), json);
    }
    try {
        // --ch: REC.CH, or a bare CH of the active record (REC.A,B: B of REC
        // too); one record, the one they name. Else the selection's
        // channels of the active record.
        std::string record = activeRecord(*project);
        std::vector<std::string> channels;
        // (as every list of channels: a name after REC.CH is of that record, a
        // name with dots is a channel when the record has it, a group its members)
        for (const auto& [rec, ch] : cmdutil::expandRefs(*project, {args.value("--ch", "")})) {
            if (channels.empty()) record = rec;
            else if (rec != record)
                throw std::runtime_error("samples writes one record: " + ch + " is of " + rec + ", " + channels.front() +
                                         " of " + record);
            channels.push_back(ch);
        }
        if (record.empty()) {
            return cli::emit(cli::fail("no active record", "samples"), json);
        }
        const Json* entry = recordEntry(*project, record);
        if (entry == nullptr) {
            return cli::emit(cli::fail("record not found: " + record, "samples"), json);
        }
        // a name the record does not have: said, with the ones it has
        auto check = [&](const std::vector<std::string>& has) {
            for (const std::string& ch : channels) {
                if (std::find(has.begin(), has.end(), ch) != has.end()) continue;
                // (a few named; more, where to see them: a line within 80 columns)
                std::string list;
                for (std::size_t k = 0; k < has.size(); ++k) list += (k ? ", " : "") + has[k];
                throw std::runtime_error("no channel " + ch + " in " + record + "; " +
                                         (has.size() <= 4 ? "it has " + list
                                                          : "comtrader channels " + record + " lists its " +
                                                                std::to_string(has.size())));
            }
        };

        if (channels.empty()) {
            const Json* selection = project->session().getValue("selection");
            if (selection != nullptr) {
                for (const auto& q : selection->getStringArray("channels")) {
                    const cmdutil::ChannelRef r = cmdutil::parseRef(*project, q);
                    if (r.record == record) channels.push_back(r.channel);
                }
            }
        }
        if (channels.empty()) {
            return cli::emit(cli::fail("no channels selected (use select or --ch)", "samples"), json);
        }

        // Window from the selection.
        double ws = 0.0, we = 0.0;
        std::string ref = "start";
        if (const Json* selection = project->session().getValue("selection")) {
            const std::vector<double> w = selection->getDoubleArray("window");
            if (w.size() >= 2) { ws = w[0]; we = w[1]; }
            ref = selection->getString("window_ref", "start");
        }

        const std::string output_path = args.value("-o", args.value("--output", ""));

        // pl4 records: same CSV shape straight from the reader (windowed
        // on time relative to the first sample; pl4 has no trigger).
        if (!entry->getString("pl4", "").empty()) {
            const io::Pl4Data data = io::Pl4Reader::read(entry->getString("pl4", ""));
            check(data.names);
            std::vector<std::size_t> cols;
            for (const auto& ch : channels) {
                const auto it = std::find(data.names.begin(), data.names.end(), ch);
                cols.push_back(static_cast<std::size_t>(it - data.names.begin()));
            }
            std::ostringstream rows;
            rows << std::setprecision(17) << "sample,time,relative_time";
            for (const auto& ch : channels) rows << ',' << ch;
            rows << '\n';
            long n_rows = 0;
            const double t0 = data.time.front();
            for (std::size_t s = 0; s < data.time.size(); ++s) {
                const double rel = data.time[s] - t0;
                if (we > ws && (rel < ws || rel > we)) continue;
                rows << (s + 1) << ',' << data.time[s] << ',' << rel;
                for (const std::size_t c : cols) rows << ',' << data.values[c][s];
                rows << '\n';
                ++n_rows;
            }
            if (output_path.empty() || output_path == "-") {
                std::cout << rows.str();
                return 0;
            }
            std::ofstream out(output_path, std::ios::trunc);
            if (!out.is_open()) {
                return cli::emit(cli::fail("cannot open output: " + output_path, "samples"), json);
            }
            out << rows.str();
            Json response = cli::ok();
            response.put("output", output_path);
            response.put("channels", static_cast<double>(channels.size()));
            response.put("rows", static_cast<double>(n_rows));
            if (json) {
                return cli::emit(response, true);
            }
            std::cout << "wrote " << n_rows << " rows x " << channels.size()
                      << " channels to " << output_path << '\n';
            return 0;
        }

        // A record that lives in the store (a CTP run, a SEL event report, a
        // CSV, a capture...): the same CSV from its columns, which are to be on
        // one time base (of a record of several clocks, on one of them).
        if (entry->getString("cfg", "").empty()) {
            const Json meta = cmdutil::metaFromStore(*project, record);
            std::vector<store::Column> cols;
            for (const std::string& ch : channels) {
                if (!store::hasColumn(meta, ch)) {
                    std::vector<std::string> has;
                    if (const Json* an = meta.getValue("analog"))
                        for (const auto& [name, e] : an->objectItems()) has.push_back(name);
                    check(has);
                }
                cols.push_back(store::readColumn(project->signalsDir() / record, meta, ch));
                if (cols.size() > 1)
                    cmdutil::requireAlike(meta, channels.front(), cols.front(), meta, ch, cols.back(), "samples (a row is a sample)");
            }
            const store::Column& first = cols.front();
            if (!(first.sample_rate > 0)) throw std::runtime_error(record + " does not say its sampling rate");
            std::size_t n = first.values.size();
            for (const store::Column& c : cols) n = std::min(n, c.values.size());
            bool has_trigger = false;
            const double trigger = cmdutil::triggerOffset(meta, has_trigger);
            // the window counts from the first sample, or from the trigger where the record has one
            const double from = first.start + (ref == "trigger" && has_trigger ? trigger : 0.0);
            std::ostringstream rows;
            rows << std::setprecision(17) << "sample,time,relative_time";
            for (const auto& ch : channels) rows << ',' << ch;
            rows << '\n';
            long n_rows = 0;
            for (std::size_t k = 0; k < n; ++k) {
                const double t = first.start + static_cast<double>(k) / first.sample_rate, rel = t - from;
                if (we > ws && (rel < ws || rel > we)) continue;
                rows << (k + 1) << ',' << t << ',' << rel;
                for (const store::Column& c : cols) rows << ',' << c.values[k];
                rows << '\n';
                ++n_rows;
            }
            if (output_path.empty() || output_path == "-") {
                std::cout << rows.str();
                return 0;
            }
            std::ofstream out(output_path, std::ios::trunc);
            if (!out.is_open()) return cli::emit(cli::fail("cannot open output: " + output_path, "samples"), json);
            out << rows.str();
            Json response = cli::ok();
            response.put("output", output_path);
            response.put("channels", static_cast<double>(channels.size()));
            response.put("rows", static_cast<double>(n_rows));
            if (json) return cli::emit(response, true);
            std::cout << "wrote " << n_rows << " rows x " << channels.size() << " channels to " << output_path << '\n';
            return 0;
        }

        Comtrade comtrade(entry->getString("cfg", ""), entry->getString("dat", ""));
        comtrade.read_cfg();
        check(comtrade.getAnalogChannelIds());

        std::ostringstream sink_digital;
        if (output_path.empty() || output_path == "-") {
            std::ostringstream rows;
            rows << std::setprecision(17);
            comtrade.exportSignals(rows, sink_digital, channels, {}, ref, ws, we);
            std::cout << rows.str();
            return 0;
        }
        std::ofstream out(output_path, std::ios::trunc);
        if (!out.is_open()) {
            return cli::emit(cli::fail("cannot open output: " + output_path, "samples"), json);
        }
        out << std::setprecision(17);
        const ExportResult result = comtrade.exportSignals(out, sink_digital, channels, {}, ref, ws, we);
        Json response = cli::ok();
        response.put("output", output_path);
        response.put("channels", static_cast<double>(channels.size()));
        response.put("rows", static_cast<double>(result.analog_rows));
        if (json) {
            return cli::emit(response, true);
        }
        std::cout << "wrote " << result.analog_rows << " rows x " << channels.size()
                  << " channels to " << output_path << '\n';
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "samples"), json);
    }
}

int rm(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "rm"), json);
    }
    const std::vector<std::string> pos = args.positionals();
    if (pos.empty()) {
        return cli::emit(cli::fail("usage: rm ALIAS | REC.CH", "rm"), json);
    }
    try {
        const std::string target = pos.front();
        Json& session = project->session();

        auto removeFromSelection = [&](auto predicate) {
            Json selection = session.contains("selection") ? *session.getValue("selection") : Json::object();
            for (const char* key : {"channels", "digital", "derived"}) {
                std::vector<std::string> kept;
                for (const auto& q : selection.getStringArray(key)) {
                    if (!predicate(q)) kept.push_back(q);
                }
                selection.put(key, toArray(kept));
            }
            session.put("selection", selection);
        };

        if (cmdutil::ChannelRef one; !cmdutil::hasRecord(*project, target) && cmdutil::splitRef(*project, target, one)) {
            // Remove a single signal REC.CH from the selection.
            removeFromSelection([&](const std::string& q) { return cmdutil::refIs(*project, q, one.record, one.channel); });
            project->appendHistory("rm " + target);
            project->save();
            return cli::emit([&] { Json r = cli::ok(); r.put("removed", target); return r; }(), json);
        }

        // Remove a whole record.
        const Json* records = session.getValue("records");
        if (records == nullptr || !records->contains(target)) {
            return cli::emit(cli::fail("record not found: " + target, "rm"), json);
        }
        Json records_obj = Json::object();
        for (const auto& [name, value] : records->objectItems()) {
            if (name != target) records_obj.put(name, value);
        }
        session.put("records", records_obj);
        // the record is already out of the session: match its name as a prefix
        removeFromSelection([&](const std::string& q) {
            return q.size() > target.size() && q.compare(0, target.size(), target) == 0
                   && cmdutil::isRefSeparator(q[target.size()]);
        });
        if (session.getString("active", "") == target) {
            std::string next;
            for (const auto& [name, value] : records_obj.objectItems()) { (void)value; next = name; break; }
            session.put("active", next);
        }
        std::error_code ec;
        fs::remove_all(project->signalsDir() / target, ec);
        project->appendHistory("rm " + target);
        project->save();
        return cli::emit([&] { Json r = cli::ok(); r.put("removed", target); return r; }(), json);
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "rm"), json);
    }
}

}  // namespace commands
