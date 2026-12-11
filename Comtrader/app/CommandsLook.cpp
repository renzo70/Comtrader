#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;

namespace {

// Run another command in-process with its output swallowed.
int quietly(int (*cmd)(const Args&), const std::vector<std::string>& tokens) {
    std::vector<std::string> owned{"comtrader"};
    owned.insert(owned.end(), tokens.begin(), tokens.end());
    std::vector<char*> argv;
    for (std::string& s : owned) argv.push_back(s.data());
    std::ostringstream sink;
    std::streambuf* old = std::cout.rdbuf(sink.rdbuf());
    int rc = 1;
    try { rc = cmd(Args(static_cast<int>(argv.size()), argv.data())); } catch (...) { std::cout.rdbuf(old); throw; }
    std::cout.rdbuf(old);
    if (rc != 0) std::cerr << sink.str();
    return rc;
}

// The bay a channel belongs to: what comes before its last word ("B" in
// "B VA"); none for a bare name ("U1", "IA").
// An ATP node name without its phase letter (BUS3A -> BUS3), or "" when it
// has none.
std::string nodeOf(const std::string& n) {
    if (n.size() < 2) return "";
    const char e = n.back();
    return (e == 'A' || e == 'B' || e == 'C') ? n.substr(0, n.size() - 1) : "";
}

// A .pl4 channel (V_BUS3A, I_BUS1A_L1F1A): its bay is the node or the branch
// without the phase, its label the phase. False if the name is not one.
bool atpName(const std::string& ch, std::string& bay, std::string& label) {
    if (ch.size() < 4 || (ch[0] != 'V' && ch[0] != 'I') || ch[1] != '_') return false;
    const std::string rest = ch.substr(2);
    const auto us = rest.find('_');
    const std::string from = us == std::string::npos ? rest : rest.substr(0, us);
    const std::string to = us == std::string::npos ? "" : rest.substr(us + 1);
    const std::string nf = nodeOf(from);
    if (nf.empty()) return false;
    if (!to.empty() && to != "GND" && to != "FLT") {
        const std::string nt = nodeOf(to);
        if (nt.empty() || to.back() != from.back()) return false;
        bay = nf + "-" + nt;
    } else {
        bay = to.empty() ? nf : nf + "-" + to;
    }
    label = std::string(1, static_cast<char>(std::tolower(static_cast<unsigned char>(from.back()))));
    return true;
}

std::string bayOf(const std::string& ch) {
    std::string bay, label;
    if (atpName(ch, bay, label)) return bay;
    const auto sp = ch.find_last_of(' ');
    return sp == std::string::npos ? std::string() : ch.substr(0, sp);
}

std::string labelOf(const std::string& ch, const std::string& bay) {
    std::string b, label;
    if (atpName(ch, b, label)) return label;
    return bay.empty() ? ch : ch.substr(bay.size() + 1);
}

// A phase colour from the end of the name: a/1/L1 red, b/2 blue, c/3 green,
// the neutral or residual grey, anything else from the palette.
std::string phaseColor(const std::string& ch, int i) {
    std::string bay, lab;
    std::string w = atpName(ch, bay, lab) ? lab
                  : ch.substr(ch.find_last_of(' ') == std::string::npos ? 0 : ch.find_last_of(' ') + 1);
    for (char& c : w) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const char e = w.empty() ? '\0' : w.back();
    if (w.size() >= 2 && (w.substr(w.size() - 2) == "IN" || w.substr(w.size() - 2) == "IR" || w.substr(w.size() - 2) == "VN"))
        return "#7F8C8D";
    if (e == 'A' || e == '1') return "#C0392B";
    if (e == 'B' || e == '2') return "#2E86C1";
    if (e == 'C' || e == '3') return "#239B56";
    if (e == 'N' || e == 'R' || e == '4' || e == '0') return "#7F8C8D";
    static const char* more[] = {"#8E44AD", "#D68910", "#17A589", "#5D6D7E"};
    return more[i % 4];
}

}  // namespace

// A first look at a record, with no spec: every analog channel that is not
// flat, one axis per bay and quantity (the voltages of bay B, its currents),
// coloured by phase; and the digitals that change, in the order they first
// change. It writes the spec it drew next to the page (FILE.json), to start
// a page of one's own from.
int look(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "look"), json);
    }
    try {
        std::vector<std::string> records = args.positionals({"-o", "--out", "--window", "--width"});
        if (records.empty()) records.push_back(activeRecord(*project));
        if (records.front().empty()) throw std::runtime_error("usage: look REC [-o FILE.png] [--window a,b]");
        const std::string out_arg = args.value("-o", args.value("--out", ""));
        if (!out_arg.empty() && records.size() > 1)
            throw std::runtime_error("-o names one page: give one record, or none and get REC.look.png each");

        for (const std::string& rec : records) {
            if (!hasRecord(*project, rec)) throw std::runtime_error("no record named " + rec);
            // every channel to the store; the selection stays as it was
            const Json before = project->session().contains("selection")
                                    ? *project->session().getValue("selection") : Json::object();
            Json meta = metaFromStore(*project, rec);
            const std::string fmt = meta.getValue("source") ? meta.getValue("source")->getString("format", "comtrade") : "comtrade";
            std::vector<std::string> sel{"select", rec, "-a", "all"};
            const Json* dch = meta.getValue("digital") ? meta.getValue("digital")->getValue("channels") : nullptr;
            if (fmt != "pl4" && dch && !dch->objectItems().empty()) { sel.push_back("-d"); sel.push_back("all"); }
            if (quietly(&select, sel) != 0) throw std::runtime_error("could not read the channels of " + rec);
            project = Project::discover();
            project->session().put("selection", before);
            project->save();
            meta = metaFromStore(*project, rec);

            // analog channels in the record's order, grouped by bay and quantity
            struct Ch { std::string name, unit; double idx, peak; };
            std::vector<Ch> chans;
            int flat = 0;
            if (const Json* an = meta.getValue("analog"))
                for (const auto& [name, a] : an->objectItems()) {
                    const Json* st = a.getValue("stats");
                    const double mx = st ? st->getDouble("max", 0.0) : 0.0, mn = st ? st->getDouble("min", 0.0) : 0.0;
                    const double peak = st ? st->getDouble("abs_max", 0.0) : 0.0;
                    if (!(mx - mn > 1e-9 * std::max(1.0, peak))) { ++flat; continue; }
                    // the record's own order: COMTRADE's channel number, a .pl4's column
                    const double idx = a.getValue("comtrade") ? a.getValue("comtrade")->getDouble("an", 0.0)
                                                              : a.getDouble("index", 0.0);
                    chans.push_back({name, a.getString("unit", ""), idx, peak});
                }
            std::stable_sort(chans.begin(), chans.end(), [](const Ch& a, const Ch& b) { return a.idx < b.idx; });
            // voltage or current: from the unit, or from the name when the
            // record gives no unit (VA, U1: a voltage; IA, I4: a current)
            auto quantity = [](const Ch& c) {
                std::string u = c.unit;
                for (char& ch : u) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (!u.empty() && u.back() == 'v') return std::string("v");
                if (!u.empty() && u.back() == 'a') return std::string("i");
                if (u.empty()) {
                    const std::string w = c.name.substr(c.name.find_last_of(' ') == std::string::npos ? 0 : c.name.find_last_of(' ') + 1);
                    const char f = w.empty() ? '\0' : static_cast<char>(std::toupper(static_cast<unsigned char>(w[0])));
                    if (f == 'V' || f == 'U') return std::string("v");
                    if (f == 'I') return std::string("i");
                    return std::string("x");
                }
                return c.unit;
            };
            // a channel the record left unnamed (A4, A13: its number only) goes
            // last, under "other": usually a spare input
            auto unnamed = [](const std::string& n) {
                return n.size() >= 2 && (n[0] == 'A' || n[0] == 'a') &&
                       std::all_of(n.begin() + 1, n.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
            };
            std::vector<std::pair<std::string, std::vector<Ch>>> groups;  // key: bay|quantity
            for (const Ch& c : chans) {
                const std::string key = (unnamed(c.name) ? std::string("\x7fother") : bayOf(c.name)) + "|" + quantity(c);
                auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == key; });
                if (it == groups.end()) groups.push_back({key, {c}});
                else it->second.push_back(c);
            }
            // the voltages and currents of a bay next to each other, bays in order
            std::stable_sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
                return a.first.substr(0, a.first.find('|')) < b.first.substr(0, b.first.find('|'));
            });

            Json axes = Json::array();
            double weight = 0.0;
            for (const auto& [key, cs] : groups) {
                std::string bay = key.substr(0, key.find('|'));
                const std::string q = key.substr(key.find('|') + 1);
                const bool other = !bay.empty() && bay[0] == '\x7f';
                if (other) bay = "unnamed";
                double peak = 0.0;
                for (const Ch& c : cs) peak = std::max(peak, c.peak);
                const std::string unit = cs.front().unit.empty() ? std::string(q == "v" ? "V" : q == "i" ? "A" : "")
                                                                 : cs.front().unit;
                const bool kilo = (q == "v" || q == "i") && unit.size() == 1 && peak >= 2000.0;
                Json ax = Json::object();
                ax.put("type", "analog");
                ax.put("ylabel", q + "/" + (kilo ? "k" : "") + unit);
                if (kilo) ax.put("scale", 1e-3);
                ax.put("title", bay.empty() ? std::string(q == "v" ? "voltages" : q == "i" ? "currents" : "")
                                            : bay + (q == "v" ? ": voltages" : q == "i" ? ": currents" : ""));
                ax.put("height", 1.0);
                Json sigs = Json::array();
                int i = 0;
                for (const Ch& c : cs) {
                    Json s = Json::object();
                    s.put("ref", qualify(rec, c.name));
                    s.put("label", other ? c.name : labelOf(c.name, bay));
                    s.put("color", phaseColor(c.name, i++));
                    sigs.push(s);
                }
                ax.put("signals", sigs);
                axes.push(ax);
                weight += 1.0;
            }

            // the digitals that change, by their first change
            std::vector<std::pair<double, std::string>> moving;
            int still = 0;
            const Json dig = store::allDigitals(project->signalsDir() / rec);
            for (const auto& [name, d] : dig.objectItems()) {
                const Json* tr = d.getValue("transitions");
                if (tr && tr->isArray() && !tr->arrayItems().empty() && tr->arrayItems().front().isArray())
                    moving.push_back({tr->arrayItems().front().arrayItems()[0].asDouble(0.0), name});
                else ++still;
            }
            std::sort(moving.begin(), moving.end());
            if (!moving.empty()) {
                Json ax = Json::object();
                ax.put("type", "digital");
                const double h = 0.14 * static_cast<double>(moving.size()) + 0.1;
                ax.put("height", h);
                Json sigs = Json::array();
                int i = 0;
                for (const auto& m : moving) {
                    Json s = Json::object();
                    s.put("ref", qualify(rec, m.second));
                    s.put("label", m.second);
                    static const char* cols[] = {"#222222", "#C0392B", "#2E86C1", "#239B56", "#8E44AD", "#D68910"};
                    s.put("color", cols[i++ % 6]);
                    sigs.push(s);
                }
                ax.put("signals", sigs);
                axes.push(ax);
                weight += h;
            }
            if (axes.arrayItems().empty()) throw std::runtime_error(rec + ": every channel is flat");

            Json spec = Json::object();
            std::string title = rec;
            if (const std::string st = meta.getString("station", ""); !st.empty()) title += ": " + st;
            if (const std::string dv = meta.getString("device", ""); !dv.empty()) title += ", " + dv;
            spec.put("title", title);
            Json page = Json::object();
            page.put("width", std::stod(args.value("--width", "1000")));
            page.put("height", std::round(110.0 + 150.0 * weight));
            spec.put("page", page);
            spec.put("axes", axes);

            const std::string out = out_arg.empty() ? rec + ".look.png" : out_arg;
            const fs::path spec_path = fs::path(out).replace_extension(".json");
            writeFile(spec_path, spec.dump() + "\n");
            std::vector<std::string> pl{"plot", "--spec", spec_path.string(), "-o", out};
            if (const std::string w = args.value("--window", ""); !w.empty()) { pl.push_back("--window"); pl.push_back(w); }
            if (quietly(&plot, pl) != 0) throw std::runtime_error("could not draw " + out);
            std::cout << "wrote " << out << " (" << chans.size() << " analog on " << groups.size() << " axes, "
                      << moving.size() << " digitals that change";
            if (flat > 0 || still > 0) std::cout << "; left out " << flat << " flat analog, " << still << " digitals that never change";
            std::cout << ")\n  its spec: " << spec_path.string() << '\n';
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "look"), json);
    }
}

}  // namespace commands
