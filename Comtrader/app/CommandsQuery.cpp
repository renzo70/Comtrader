#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <cstdio>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "measure/Pwm.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;

namespace {

Json readDigital(const Project& project, const std::string& record) {
    // every digital channel of the record, selected or not
    const Json all = store::allDigitals(project.signalsDir() / record);
    if (all.objectItems().empty()) throw std::runtime_error(record + " has no digital channels");
    return all;
}

// Resolve the target record: positional override, else the active record.
std::string targetRecord(const Args& args, const Project& project,
                         const std::set<std::string>& value_flags) {
    const std::vector<std::string> pos = args.positionals(value_flags);
    return pos.empty() ? activeRecord(project) : pos.front();
}

struct Summary {
    int initial = 0;
    int final_state = 0;
    int changes = 0;
    bool has_first_rising = false;
    double first_rising = 0.0;
    bool has_first_falling = false;
    double first_falling = 0.0;
    double total_active = 0.0;
};

Summary summarize(const Json& sig, double duration) {
    Summary s;
    s.initial = static_cast<int>(sig.getDouble("initial", 0.0));
    s.final_state = s.initial;
    int state = s.initial;
    double t_prev = 0.0;
    double active = 0.0;
    if (const Json* transitions = sig.getValue("transitions"); transitions && transitions->isArray()) {
        for (const Json& tr : transitions->arrayItems()) {
            const std::vector<double> pair = [&] {
                std::vector<double> v;
                if (tr.isArray()) for (const Json& x : tr.arrayItems()) v.push_back(x.asDouble(0.0));
                return v;
            }();
            if (pair.size() < 2) continue;
            const double t = pair[0];
            const int ns = static_cast<int>(pair[1]);
            if (state != 0) active += t - t_prev;
            if (!s.has_first_rising && state == 0 && ns != 0) { s.has_first_rising = true; s.first_rising = t; }
            if (!s.has_first_falling && state != 0 && ns == 0) { s.has_first_falling = true; s.first_falling = t; }
            t_prev = t;
            state = ns;
            s.final_state = ns;
            ++s.changes;
        }
    }
    if (state != 0) active += duration - t_prev;
    s.total_active = active;
    return s;
}

}  // namespace

int events(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "events"), json);
    }
    try {
        const std::string record = targetRecord(args, *project, {"--ch"});
        if (record.empty()) return cli::emit(cli::fail("no active record", "events"), json);
        const Json digital = readDigital(*project, record);
        const std::vector<std::string> filter = splitCsv(args.value("--ch", ""));
        const std::set<std::string> wanted(filter.begin(), filter.end());

        Json channels = Json::object();
        for (const auto& [name, sig] : digital.objectItems()) {
            if (!wanted.empty() && wanted.count(name) == 0) continue;
            channels.put(name, sig);
        }
        Json response = cli::ok();
        response.put("record", record);
        response.put("channels", channels);
        // a converter's legs among them
        std::vector<measure::PwmChannel> all;
        for (const auto& [name, sig] : channels.objectItems()) {
            measure::Transitions tr;
            if (const Json* a = sig.getValue("transitions"))
                for (const Json& t : a->arrayItems())
                    if (t.arrayItems().size() >= 2) tr.push_back({t.arrayItems()[0].asDouble(0), static_cast<int>(t.arrayItems()[1].asDouble(0))});
            all.push_back({name, measure::pwmPeriod(tr)});
        }
        Json pwm = Json::array();
        for (const measure::PwmLeg& leg : measure::pwmLegs(all)) {
            Json l = Json::object();
            l.put("name", leg.name);
            l.put("group", leg.group);
            l.put("up", leg.up);
            if (!leg.dn.empty()) l.put("dn", leg.dn);
            l.put("period", leg.period);
            pwm.push(l);
        }
        if (!pwm.arrayItems().empty()) response.put("pwm", pwm);
        if (json) return cli::emit(response, true);
        for (const auto& [name, sig] : channels.objectItems()) {
            std::cout << name << " (initial " << sig.getDouble("initial") << "):";
            if (const Json* tr = sig.getValue("transitions")) {
                for (const Json& t : tr->arrayItems()) std::cout << ' ' << t.dump();
            }
            std::cout << '\n';
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "events"), json);
    }
}

int timing(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "timing"), json);
    }
    try {
        const std::string record = targetRecord(args, *project, {"--ch", "--ref"});
        if (record.empty()) return cli::emit(cli::fail("no active record", "timing"), json);
        const Json digital = readDigital(*project, record);
        const Json meta = metaFromStore(*project, record);
        const double duration = meta.getDouble("duration", 0.0);
        const std::vector<std::string> filter = splitCsv(args.value("--ch", ""));
        const std::set<std::string> wanted(filter.begin(), filter.end());

        Json channels = Json::object();
        for (const auto& [name, sig] : digital.objectItems()) {
            if (!wanted.empty() && wanted.count(name) == 0) continue;
            const Summary s = summarize(sig, duration);
            Json entry = Json::object();
            entry.put("initial", static_cast<double>(s.initial));
            entry.put("final", static_cast<double>(s.final_state));
            entry.put("changes", static_cast<double>(s.changes));
            if (s.has_first_rising) entry.put("first_rising", s.first_rising);
            if (s.has_first_falling) entry.put("first_falling", s.first_falling);
            entry.put("total_active_time", s.total_active);
            channels.put(name, entry);
        }
        Json response = cli::ok();
        response.put("record", record);
        response.put("channels", channels);
        if (json) return cli::emit(response, true);
        for (const auto& [name, e] : channels.objectItems()) {
            std::cout << name << ": changes=" << e.getDouble("changes") << " first_rising=";
            if (const Json* fr = e.getValue("first_rising")) std::cout << fr->asDouble();
            else std::cout << "-";
            std::cout << " active=" << e.getDouble("total_active_time") << "s\n";
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "timing"), json);
    }
}

int soe(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "soe"), json);
    }
    try {
        // A positional selects one record; otherwise merge all records using
        // the alignment offsets (project time).
        const std::vector<std::string> pos = args.positionals({"--ch", "--window", "--limit"});
        std::vector<std::string> records = pos.empty() ? recordNames(*project)
                                                       : std::vector<std::string>{pos.front()};
        if (records.empty()) return cli::emit(cli::fail("no records", "soe"), json);

        const std::vector<std::string> filter = splitCsv(args.value("--ch", ""));
        const std::set<std::string> wanted(filter.begin(), filter.end());
        bool has_window = false;
        double ws = 0, we = 0;
        if (const std::string w = args.value("--window", ""); !w.empty()) {
            const std::vector<std::string> parts = splitCsv(w);
            if (parts.size() >= 2) { has_window = true; ws = std::stod(parts[0]); we = std::stod(parts[1]); }
        }

        struct Event { double t; std::string record; std::string channel; int state; };
        std::vector<Event> all;
        for (const std::string& record : records) {
            // every digital channel of the record, selected or not: the
            // ones that never change give no event
            const Json digital = store::allDigitals(project->signalsDir() / record);
            const double offset = recordOffset(*project, record);
            for (const auto& [name, sig] : digital.objectItems()) {
                if (!wanted.empty() && wanted.count(name) == 0) continue;
                if (const Json* tr = sig.getValue("transitions"); tr && tr->isArray()) {
                    for (const Json& pair : tr->arrayItems()) {
                        if (!pair.isArray() || pair.arrayItems().size() < 2) continue;
                        const double t = offset + pair.arrayItems()[0].asDouble(0.0);
                        const int s = static_cast<int>(pair.arrayItems()[1].asDouble(0.0));
                        if (has_window && (t < ws || t > we)) continue;
                        all.push_back({t, record, name, s});
                    }
                }
            }
        }
        // events of one instant stay in the order of their channels, whatever the library that sorts
        std::stable_sort(all.begin(), all.end(), [](const Event& a, const Event& b) { return a.t < b.t; });

        // The text gives each instant twice: in the project's seconds, which
        // --at and --window take, and in ms from the trigger of the first
        // record, as table and the figures count it.
        // The ms carry the decimals that tell one sample from the next (one at
        // 2 kHz, never fewer than one), so the clock's microseconds do not show as -4.799.
        const Json ref_meta = metaFromStore(*project, records.front());
        bool trig_ok = false;
        const double trig = triggerOffset(ref_meta, trig_ok) + recordOffset(*project, records.front());
        const double rate = ref_meta.getDouble("sample_rate", 0.0);
        const int ms_dec = rate > 0 ? std::clamp(static_cast<int>(std::ceil(std::log10(rate / 1e3) - 1e-9)), 1, 6) : 3;
        auto when = [&](double t) {
            char b[48];
            if (trig_ok) {
                std::snprintf(b, sizeof b, "%9g %8.*f", t, ms_dec, (t - trig) * 1e3);
                std::string ms = b;
                // (no -0 for the trigger's own instant)
                if (const auto at = ms.rfind("-0"); at != std::string::npos && at + 2 == ms.size()) ms[at] = ' ';
                return ms;
            }
            std::snprintf(b, sizeof b, "%9g", t);
            return std::string(b);
        };
        const std::string when_head = trig_ok ? "      t/s  ms→trig" : "      t/s";
        auto edge = [](int state) { return state ? "rise" : "fall"; };

        std::size_t limit = all.size();
        if (args.has("--first")) limit = std::min<std::size_t>(limit, 1);
        if (const std::string l = args.value("--limit", ""); !l.empty()) {
            limit = std::min<std::size_t>(limit, static_cast<std::size_t>(std::stoul(l)));
        }

        // --summary: one line per channel that changes -- its first change,
        // how many, and its state before and after -- in the order of the
        // first change. The list to choose from without missing anything.
        if (args.has("--summary")) {
            struct Row { double first; std::string record, channel; int from, to, n; };
            std::vector<Row> rows;
            std::map<std::pair<std::string, std::string>, std::size_t> at;
            for (const Event& e : all) {
                const auto key = std::make_pair(e.record, e.channel);
                if (auto it = at.find(key); it == at.end()) {
                    at[key] = rows.size();
                    rows.push_back({e.t, e.record, e.channel, e.state ? 0 : 1, e.state, 1});
                } else {
                    rows[it->second].to = e.state;
                    ++rows[it->second].n;
                }
            }
            Json arr = Json::array();
            for (const Row& r : rows) {
                Json o = Json::object();
                o.put("record", r.record);
                o.put("channel", r.channel);
                o.put("first", r.first);
                o.put("changes", static_cast<double>(r.n));
                o.put("initial", static_cast<double>(r.from));
                o.put("final", static_cast<double>(r.to));
                arr.push(o);
            }
            Json response = cli::ok();
            response.put("channels", arr);
            if (json) return cli::emit(response, true);
            // when it first changes and which way, how many times, and how it ends
            std::cout << when_head << "  first  changes  ends  channel\n";
            for (const Row& r : rows) {
                char b[64];
                std::snprintf(b, sizeof b, "  %-5s  %7d  %4d  ", edge(!r.from), r.n, r.to);
                std::cout << when(r.first) << b << r.record << '.' << r.channel << '\n';
            }
            std::cout << rows.size() << " channels change, " << all.size() << " changes\n";
            return 0;
        }

        Json events_arr = Json::array();
        for (std::size_t i = 0; i < limit; ++i) {
            Json e = Json::object();
            e.put("t", all[i].t);
            e.put("record", all[i].record);
            e.put("channel", all[i].channel);
            e.put("state", static_cast<double>(all[i].state));
            events_arr.push(e);
        }
        Json response = cli::ok();
        response.put("events", events_arr);
        if (json) return cli::emit(response, true);
        if (limit > 0) std::cout << when_head << "  edge  channel\n";
        for (std::size_t i = 0; i < limit; ++i) {
            std::cout << when(all[i].t) << "  " << edge(all[i].state) << "  " << all[i].record << '.'
                      << all[i].channel << '\n';
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "soe"), json);
    }
}

}  // namespace commands
