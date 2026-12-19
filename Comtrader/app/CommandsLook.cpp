#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "app/Channels.hpp"
#include "app/Frequency.hpp"
#include "app/Helpers.hpp"
#include "measure/Measure.hpp"
#include "app/FileMode.hpp"
#include "app/Project.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;
using namespace chan;

namespace {

// A phase colour: a/1/L1 red, b/2 blue, c/3 green, the neutral or residual
// grey; anything else from the palette, by its place in the axis.
std::string phaseColor(const std::string& ch, int i) {
    std::string bay, lab;
    std::string w;
    if (atpName(ch, bay, lab)) w = lab;
    else if (relayName(ch, bay, lab)) w = lab;
    else w = ch.substr(ch.find_last_of(' ') == std::string::npos ? 0 : ch.find_last_of(' ') + 1);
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

std::string num(double v, const char* fmt = "%.4g") {
    char b[64];
    std::snprintf(b, sizeof b, fmt, v);
    return b;
}

}  // namespace

// A first look, with no spec (DESIGN 9, `look`). Every analog channel that is
// not flat, one axis per bay and quantity (the voltages of bay B, its
// currents; direct ones apart), coloured by phase, its peak in the title; the
// RMS of a cycle of the largest currents and voltages under them; the
// digitals that matter most (a trip, a breaker, a pickup), the rest named in
// `soe`. Time is project time, in seconds, as every command reads it. A
// second page follows the fault: from 3 cycles before its onset to 10 after.
// Several records go on one page, each channel over its namesakes in the
// other records (dashed, dotted), on the project's time.
namespace {

struct Sig { std::string rec, ch, label, color, dash; };
struct Group { std::string key, bay, q; bool dc = false; double peak = 0.0; std::string unit; std::vector<Sig> sigs; };

struct RecFacts {
    bool has_onset = false; double onset = 0.0; std::string onset_ch, onset_by;
    bool has_trig = false; double trig = 0.0;
    int flat = 0, still = 0;
    std::vector<std::string> steady;   // a level with no wave (an unused input's offset)
    double f0 = 0.0;
    std::vector<std::pair<double, std::string>> moving;   // first change, name
    std::vector<std::string> shown;
    Json analog = Json::object();
};

// a channel the record left unnamed (A4, A13: its number only)
bool unnamed(const std::string& n) {
    return n.size() >= 2 && (n[0] == 'A' || n[0] == 'a') &&
           std::all_of(n.begin() + 1, n.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
}

}  // namespace

int look(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project: open a record first (comtrader open FILE), "
                                   "or give the file itself (comtrader look FILE.cfg)", "look"), json);
    }
    try {
        std::vector<std::string> records = args.positionals({"-o", "--out", "--window", "--width", "--digitals", "--freq", "--rate"});
        if (records.empty()) records.push_back(activeRecord(*project));
        if (records.front().empty()) throw std::runtime_error("usage: look REC... | FILE.cfg... [-o FILE.png] [--window a,b]");
        for (const std::string& rec : records)
            if (!hasRecord(*project, rec)) {
                std::string have;
                for (const std::string& n : recordNames(*project)) have += (have.empty() ? "" : ", ") + n;
                throw std::runtime_error("no record named " + rec + (have.empty() ? "" : "; there are: " + have));
            }
        const std::string out_arg = args.value("-o", args.value("--out", ""));
        const bool each = args.has("--each");
        if (each && !out_arg.empty() && records.size() > 1)
            throw std::runtime_error("--each writes REC.look.png for every record: leave out -o");
        const std::string dmode = args.value("--digitals", "key");
        const std::string win = args.value("--window", "");

        // every channel to the store; the selection stays as it was
        for (const std::string& rec : records) storeEveryChannel(project, rec);

        std::vector<std::vector<std::string>> pages;
        if (each) for (const std::string& r : records) pages.push_back({r});
        else pages.push_back(records);

        Json report = cli::ok();
        Json jpages = Json::array();
        Json jrecs = Json::object();
        for (const std::vector<std::string>& recs : pages) {
            const bool multi = recs.size() > 1;
            std::vector<Group> groups;
            std::map<std::string, RecFacts> facts;
            int nchan = 0;
            for (std::size_t ri = 0; ri < recs.size(); ++ri) {
                const std::string& rec = recs[ri];
                const Json meta = metaFromStore(*project, rec);
                RecFacts& F = facts[rec];
                const double off = recordOffset(*project, rec);
                F.trig = triggerOffset(meta, F.has_trig) + off;
                // the system's frequency: --freq, the record's, or what all its
                // voltages show; without one (two systems in the record) no
                // onset, no RMS and no page of the fault
                double f0 = 0.0;
                try { f0 = frequencyFor(args.value("--freq", ""), *project, rec, meta, {}).hz; } catch (const std::exception&) {}
                F.f0 = f0;
                static const char* dashes[] = {"", "dashed", "dotted"};
                struct Ch { std::string name, unit; double idx, peak, mean; };
                std::vector<Ch> chans;
                if (const Json* an = meta.getValue("analog"))
                    for (const auto& [name, a] : an->objectItems()) {
                        const Json* st = a.getValue("stats");
                        const double peak = st ? st->getDouble("abs_max", 0.0) : 0.0;
                        // (a store that gives the peak alone: a wave about zero, that high)
                        const bool whole = st != nullptr && st->contains("max") && st->contains("min");
                        const double mx = whole ? st->getDouble("max", 0.0) : peak, mn = whole ? st->getDouble("min", 0.0) : -peak;
                        if (!(mx - mn > 1e-9 * std::max(1.0, peak))) { ++F.flat; continue; }
                        // a level that barely moves (an unused input's offset, 190 A
                        // give or take 2): nothing to see in a wave, its value said
                        const double mean = st ? st->getDouble("mean", 0.0) : 0.0;
                        if (mx - mn < 0.05 * std::abs(mean)) {
                            F.steady.push_back(name);
                            Json j = Json::object();
                            j.put("unit", a.getString("unit", ""));
                            j.put("steady", mean);
                            F.analog.put(name, j);
                            continue;
                        }
                        const double idx = a.getValue("comtrade") ? a.getValue("comtrade")->getDouble("an", 0.0)
                                                                  : a.getDouble("index", 0.0);
                        chans.push_back({name, a.getString("unit", ""), idx, peak, st ? st->getDouble("mean", 0.0) : 0.0});
                    }
                std::stable_sort(chans.begin(), chans.end(), [](const Ch& a, const Ch& b) { return a.idx < b.idx; });
                nchan += static_cast<int>(chans.size());
                // the fault's onset, as the currents show it (the voltages, if no
                // current does): the earliest of the channels' own onsets that the
                // change confirms -- within a cycle of it, x(n) - x(n - one cycle)
                // reaches a fifth of its largest in the record. A slow drift or a
                // glitch, which stays small, does not set it.
                for (const char* want : {"i", "v"}) {
                    if (f0 <= 0.0) break;
                    std::vector<std::tuple<double, std::string, std::string>> found;
                    for (const Ch& c : chans) {
                        if (quantityOf(c.name, c.unit) != want || std::abs(c.mean) > 0.5 * c.peak) continue;
                        const store::Column col = readColumnProj(*project, rec, meta, c.name);
                        const measure::Onset os = measure::faultOnset(col.values, col.sample_rate, f0);
                        if (!os.found) continue;
                        found.emplace_back(col.start + static_cast<double>(os.index) / col.sample_rate, c.name, os.how);
                    }
                    if (found.empty()) continue;
                    std::sort(found.begin(), found.end());
                    const auto& [t, ch, how] = found.front();
                    F.has_onset = true; F.onset = t; F.onset_ch = ch; F.onset_by = how;
                    break;
                }
                for (const Ch& c : chans) {
                    const std::string q = quantityOf(c.name, c.unit);
                    const bool dc = (q == "v" || q == "i") && std::abs(c.mean) > 0.5 * c.peak;
                    std::string bay, label;
                    describe(meta, c.name, bay, label);
                    if (unnamed(c.name)) { bay = "\x7funnamed"; label = c.name; }
                    const std::string key = bay + "|" + q + (dc ? "|dc" : "");
                    auto it = std::find_if(groups.begin(), groups.end(), [&](const Group& g) { return g.key == key; });
                    if (it == groups.end()) {
                        Group g;
                        g.key = key; g.bay = bay; g.q = q; g.dc = dc; g.unit = c.unit;
                        groups.push_back(g);
                        it = groups.end() - 1;
                    }
                    it->peak = std::max(it->peak, c.peak);
                    Sig s;
                    s.rec = rec; s.ch = c.name;
                    s.label = multi ? label + " " + rec : label;
                    {
                        std::string g, mem, set;   // a group's member: its colour by the phase it is
                        s.color = groupOf(meta, c.name, g, mem, set) && set == "ac3" && mem.size() == 1
                                      ? phaseColor(std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(mem[0])))),
                                                   static_cast<int>(it->sigs.size()))
                                      : phaseColor(c.name, static_cast<int>(it->sigs.size()));
                    }
                    s.dash = dashes[std::min<std::size_t>(ri, 2)];
                    it->sigs.push_back(s);
                    Json a = Json::object();
                    a.put("unit", c.unit);
                    a.put("peak", c.peak);
                    if (dc) a.put("direct", true);
                    F.analog.put(c.name, a);
                }
                // the digitals that change, by their first change
                const Json dig = store::allDigitals(project->signalsDir() / rec);
                for (const auto& [name, d] : dig.objectItems()) {
                    const Json* tr = d.getValue("transitions");
                    if (tr && tr->isArray() && !tr->arrayItems().empty() && tr->arrayItems().front().isArray())
                        F.moving.push_back({tr->arrayItems().front().arrayItems()[0].asDouble(0.0) + off, name});
                    else ++F.still;
                }
                std::sort(F.moving.begin(), F.moving.end());
                std::vector<std::string> key, all;
                for (const auto& m : F.moving) {
                    all.push_back(m.second);
                    if (keyDigital(m.second)) key.push_back(m.second);
                }
                if (dmode == "all") F.shown = all;
                else if (dmode == "none") F.shown.clear();
                else if (dmode == "key") {
                    // the key ones, up to 8; when the record names none, the first to change
                    F.shown = key.size() >= 2 ? key : all;
                    if (F.shown.size() > 8) F.shown.resize(8);
                } else {
                    const long n = std::stol(dmode);
                    F.shown = all;
                    if (n >= 0 && static_cast<std::size_t>(n) < F.shown.size()) F.shown.resize(static_cast<std::size_t>(n));
                }
            }
            // the voltages and currents of a bay next to each other, bays in order;
            // direct quantities (a station battery) after the alternating ones
            std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
                return a.dc != b.dc ? b.dc : a.bay < b.bay;
            });
            if (groups.empty() && std::all_of(facts.begin(), facts.end(), [](const auto& f) { return f.second.shown.empty(); }))
                throw std::runtime_error("every channel is flat");

            auto axisFor = [&](const Group& g, bool rms) {
                const bool other = !g.bay.empty() && g.bay[0] == '\x7f';
                const std::string bay = other ? "unnamed" : g.bay;
                const std::string unit = g.unit.empty() ? std::string(g.q == "v" ? "V" : g.q == "i" ? "A" : "") : g.unit;
                const bool kilo = (g.q == "v" || g.q == "i") && unit.size() == 1 && g.peak >= 2000.0;
                const std::string what = std::string(g.dc ? "direct " : "") +
                                         (g.q == "v" ? "voltages" : g.q == "i" ? "currents"
                                                     : g.q == "x" ? "other channels" : g.q);
                Json ax = Json::object();
                ax.put("type", "analog");
                if (g.q == "v" || g.q == "i") ax.put("ylabel", g.q + "/" + (kilo ? "k" : "") + unit);
                else if (!unit.empty() && g.q != "x") ax.put("ylabel", unit);
                if (kilo) ax.put("scale", 1e-3);
                std::string title = (bay.empty() ? what : bay + ": " + what);
                if (rms) title += ", RMS of a cycle";
                else title += ", peak " + num(kilo ? g.peak * 1e-3 : g.peak, "%.3g") +
                              (unit.empty() && !kilo ? "" : " " + std::string(kilo ? "k" : "") + unit);
                ax.put("title", title);
                ax.put("height", rms ? 0.6 : 1.0);
                Json sigs = Json::array();
                for (const Sig& s : g.sigs) {
                    Json j = Json::object();
                    j.put("ref", qualify(s.rec, s.ch));
                    j.put("label", s.label);
                    j.put("color", s.color);
                    if (!s.dash.empty()) j.put("dash", s.dash);
                    if (rms) {
                        j.put("transform", "rms");
                        j.put("freq", facts[s.rec].f0);
                    }
                    sigs.push(j);
                }
                ax.put("signals", sigs);
                return ax;
            };
            Json axes = Json::array();
            double weight = 0.0;
            for (const Group& g : groups) { axes.push(axisFor(g, false)); weight += 1.0; }
            // the RMS of the largest alternating currents and voltages
            int nrms = 0;
            const bool all_f0 = std::all_of(recs.begin(), recs.end(), [&](const std::string& r) { return facts[r].f0 > 0.0; });
            for (const char* q : {"i", "v"}) {
                if (!all_f0) break;
                const Group* best = nullptr;
                for (const Group& g : groups)
                    if (g.q == q && !g.dc && (best == nullptr || g.peak > best->peak)) best = &g;
                if (best != nullptr) { axes.push(axisFor(*best, true)); weight += 0.6; ++nrms; }
            }
            // by first change; a channel's namesakes in the other records next
            // to it (f1.TRIP, f2.TRIP), ordered by the earliest of them
            std::map<std::string, double> earliest;
            for (const std::string& rec : recs)
                for (const std::string& n : facts[rec].shown)
                    for (const auto& m : facts[rec].moving)
                        if (m.second == n) {
                            auto e = earliest.find(n);
                            if (e == earliest.end() || m.first < e->second) earliest[n] = m.first;
                            break;
                        }
            std::vector<std::pair<double, std::string>> dshow;   // time, REC.CH
            {
                std::vector<std::tuple<double, std::string, std::size_t>> order;
                for (std::size_t ri = 0; ri < recs.size(); ++ri)
                    for (const std::string& n : facts[recs[ri]].shown) order.emplace_back(earliest[n], n, ri);
                std::sort(order.begin(), order.end());
                for (const auto& [t, n, ri] : order) dshow.push_back({t, qualify(recs[ri], n)});
            }
            if (!dshow.empty()) {
                Json ax = Json::object();
                ax.put("type", "digital");
                const double h = 0.14 * static_cast<double>(dshow.size()) + 0.1;
                ax.put("height", h);
                Json sigs = Json::array();
                int i = 0;
                for (const auto& d : dshow) {
                    Json s = Json::object();
                    s.put("ref", d.second);
                    s.put("label", multi ? d.second : d.second.substr(d.second.find('.') + 1));
                    static const char* cols[] = {"#222222", "#C0392B", "#2E86C1", "#239B56", "#8E44AD", "#D68910"};
                    s.put("color", cols[i++ % 6]);
                    sigs.push(s);
                }
                ax.put("signals", sigs);
                axes.push(ax);
                weight += h;
            }

            // the header: who, and the facts a first look starts from
            Json spec = Json::object();
            std::string title;
            for (const std::string& rec : recs) title += (title.empty() ? "" : " + ") + rec;
            {
                const Json meta = metaFromStore(*project, recs.front());
                if (const std::string st = meta.getString("station", ""); !st.empty()) title += ": " + st;
            }
            std::string amode = "none";
            if (const Json* al = project->session().getValue("alignment")) amode = al->getString("mode", "none");
            if (multi && amode == "none") title += "  (not aligned: each on its own clock; comtrader align)";
            spec.put("title", title);
            Json fitems = Json::array();
            Json xmarks = Json::array();
            auto fact = [&](const std::string& k, const std::string& v) {
                Json f = Json::object();
                f.put("k", k);
                f.put("value", v);
                fitems.push(f);
            };
            for (const std::string& rec : recs) {
                const RecFacts& F = facts[rec];
                const std::string sfx = multi ? " " + rec : "";
                if (const std::string dv = metaFromStore(*project, rec).getString("device", ""); !dv.empty())
                    fact("device" + sfx, dv);
                if (F.f0 <= 0.0) fact("frequency" + sfx, "not one, or not clear: --freq 50|60 for the RMS and the fault");
                else fact("onset" + sfx, F.has_onset ? num(F.onset, "%.4f") + " s (" + F.onset_ch + ")" : "none found");
                if (F.has_trig) fact("trigger" + sfx, num(F.trig, "%.4f") + " s");
                if (!F.moving.empty()) fact("digitals" + sfx, std::to_string(F.shown.size()) + " of " + std::to_string(F.moving.size()) +
                                           " that change; all: comtrader soe " + app::recordArg(rec) + " --summary");
                if (!F.steady.empty()) {
                    std::string v;
                    for (const std::string& n : F.steady) v += (v.empty() ? "" : ", ") + n;
                    fact("no wave" + sfx, v + " (a level that barely moves)");
                }
                if (F.flat > 0 || F.still > 0)
                    fact("left out" + sfx, std::to_string(F.flat) + " flat analog, " + std::to_string(F.still) +
                                               " digitals that never change");
            }
            // the onsets: one mark for those within a millisecond of each other
            {
                std::vector<std::pair<double, std::string>> ons;
                for (const std::string& rec : recs)
                    if (facts[rec].has_onset) ons.push_back({facts[rec].onset, rec});
                std::sort(ons.begin(), ons.end());
                for (std::size_t i = 0; i < ons.size();) {
                    std::size_t j = i;
                    std::string who;
                    while (j < ons.size() && ons[j].first - ons[i].first < 1e-3) who += (who.empty() ? "" : ", ") + ons[j++].second;
                    Json m = Json::object();
                    m.put("at", ons[i].first);
                    m.put("label", multi ? "onset " + who : std::string("onset"));
                    xmarks.push(m);
                    i = j;
                }
            }
            if (const RecFacts& F0 = facts[recs.front()]; F0.has_trig && !(F0.has_onset && std::abs(F0.trig - F0.onset) < 5e-4)) {
                Json m = Json::object();
                m.put("at", F0.trig);
                m.put("label", "trigger");
                xmarks.push(m);
            }
            Json fj = Json::object();
            fj.put("columns", 2.0);
            fj.put("items", fitems);
            spec.put("facts", fj);
            Json x = Json::object();
            x.put("ref", "zero");
            x.put("unit", "s");
            spec.put("x", x);
            if (!xmarks.arrayItems().empty()) spec.put("xmarks", xmarks);
            Json page = Json::object();
            page.put("width", std::stod(args.value("--width", "1000")));
            page.put("height", std::round(150.0 + 150.0 * weight));
            spec.put("page", page);
            if (const std::string r = args.value("--rate", ""); !r.empty()) spec.put("rate", r);
            spec.put("axes", axes);

            const std::string out = !out_arg.empty() ? out_arg : multi ? "look.png" : recs.front() + ".look.png";
            const bool keep_spec = !app::onFiles();
            const fs::path spec_path = keep_spec ? fs::path(out).replace_extension(".json")
                                                 : project->dir() / "look.json";
            writeFile(spec_path, spec.dump() + "\n");
            std::vector<std::string> pl{"plot", "--spec", spec_path.string(), "-o", out};
            if (!win.empty()) { pl.push_back("--window"); pl.push_back(win); }
            if (quietly(&plot, pl) != 0) throw std::runtime_error("could not draw " + out);
            Json jp = Json::object();
            jp.put("file", out);
            jp.put("records", toArray(recs));
            jpages.push(jp);
            if (!json) {
                std::cout << "wrote " << out << ": " << nchan << " analog on " << groups.size() << " axes";
                if (nrms > 0) std::cout << " and " << nrms << " RMS";
                std::size_t shown = 0, moving = 0;
                for (const std::string& rec : recs) { shown += facts[rec].shown.size(); moving += facts[rec].moving.size(); }
                std::cout << ", " << shown << " of " << moving << " digitals that change\n";
            }
            // the fault, closer: 3 cycles before its onset, 10 after
            const RecFacts& F0 = facts[recs.front()];
            if (win.empty() && F0.has_onset) {
                const double f0 = F0.f0;
                double a = F0.onset - 3.0 / f0, b = F0.onset + 10.0 / f0;
                // within the record
                {
                    const Json meta = metaFromStore(*project, recs.front());
                    const double off = recordOffset(*project, recs.front());
                    double t0 = off, dur = meta.getDouble("duration", 0.0);
                    if (const Json* tm = meta.getValue("time")) {
                        t0 += tm->getDouble("start", 0.0);
                        if (dur == 0.0) dur = (tm->getDouble("samples", 1.0) - 1.0) * tm->getDouble("step", 0.0);
                    }
                    if (dur > 0.0) { a = std::max(a, t0); b = std::min(b, t0 + dur); }
                }
                fs::path zp(out);
                const std::string zout = (zp.parent_path() / (zp.stem().string() + ".fault" + zp.extension().string())).string();
                std::vector<std::string> zl{"plot", "--spec", spec_path.string(), "-o", zout, "--window",
                                            num(a, "%.6f") + "," + num(b, "%.6f")};
                if (quietly(&plot, zl) != 0) throw std::runtime_error("could not draw " + zout);
                Json jz = Json::object();
                jz.put("file", zout);
                jz.put("records", toArray(recs));
                Json w = Json::array();
                w.push(Json(a));
                w.push(Json(b));
                jz.put("window", w);
                jpages.push(jz);
                if (!json) std::cout << "wrote " << zout << ": the fault, " << num(a, "%.4f") << " to " << num(b, "%.4f") << " s\n";
            }
            for (const std::string& rec : recs) {
                const RecFacts& F = facts[rec];
                Json r = Json::object();
                if (F.has_onset) {
                    Json o = Json::object();
                    o.put("t", F.onset);
                    o.put("channel", F.onset_ch);
                    o.put("by", F.onset_by);
                    r.put("onset", o);
                }
                if (F.has_trig) r.put("trigger", F.trig);
                r.put("analog", F.analog);
                Json d = Json::object();
                d.put("changing", static_cast<double>(F.moving.size()));
                d.put("never_change", static_cast<double>(F.still));
                Json firsts = Json::object();
                for (const auto& m : F.moving) firsts.put(m.second, m.first);
                d.put("first_change", firsts);
                d.put("shown", toArray(F.shown));
                r.put("digitals", d);
                r.put("flat_analog", static_cast<double>(F.flat));
                jrecs.put(rec, r);
                if (!json) {
                    const std::string sfx = multi ? rec + ": " : "";
                    std::cout << "  " << sfx;
                    if (F.f0 <= 0.0) std::cout << "no one frequency in the record: --freq 50|60 for the RMS and the fault";
                    else if (F.has_onset) std::cout << "onset " << num(F.onset, "%.4f") << " s (" << F.onset_ch << ")";
                    else std::cout << "onset none found";
                    if (F.has_trig) std::cout << ", trigger " << num(F.trig, "%.4f") << " s";
                    if (!F.moving.empty())
                        std::cout << "; all the digitals: comtrader soe " << app::recordArg(rec) << " --summary";
                    std::cout << '\n';
                }
            }
            if (!json && keep_spec) std::cout << "  its spec: " << spec_path.string() << '\n';
        }
        report.put("pages", jpages);
        report.put("records", jrecs);
        if (json) return cli::emit(report, true);
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "look"), json);
    }
}

}  // namespace commands
