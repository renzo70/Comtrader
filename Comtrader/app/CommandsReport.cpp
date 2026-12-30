#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/Channels.hpp"
#include "app/FileMode.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;
using namespace chan;

namespace {

std::string num(double v, const char* fmt) {
    char b[64];
    std::snprintf(b, sizeof b, fmt, v);
    return b;
}

// the colours of the phases a, b, c, and of the digitals by what they are
const char* const kPhase[] = {"#C0392B", "#2E86C1", "#239B56"};

std::string digitalColor(const std::string& name, int i) {
    std::string u = name;
    for (char& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (u.find("TRIP") != std::string::npos || u.find("TRP") != std::string::npos) return "#333333";
    if (u.rfind("52", 0) == 0 || u.find("BRK") != std::string::npos || u.find("BKR") != std::string::npos) return "#C0392B";
    static const char* more[] = {"#7D3C98", "#B9770E", "#1F618D", "#17A589", "#5D6D7E"};
    return more[i % 5];
}

}  // namespace

// A fault report on one page (DESIGN 15, path C): what `analyze` concludes,
// at the top -- the fault, its onset, the trip, the clearing, the largest
// current, the lowest voltage, the loop's impedance --, then the voltages,
// the currents and the digitals that matter. Times on the page are from the
// trigger, as the x axis reads them. Written as a plot spec next to the
// output (REPORT.json), so the page can be edited and drawn again with
// `plot --spec`. Reads only: nothing is saved in the project.
int report(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project: open a record first (comtrader open FILE)", "report"), json);
    }
    try {
        const std::vector<std::string> records =
            args.positionals({"-o", "--out", "--window", "--digitals", "--v", "--i", "--trip", "--k0", "--z1", "--z0", "--freq",
                              "--frame", "--legend"});
        const std::string rec = records.empty() ? activeRecord(*project) : records.front();
        if (rec.empty()) throw std::runtime_error("usage: report [REC] [-o FILE.pdf|.png|.svg] [--window a,b] [--digitals A,B,...|key|all|N]");
        if (records.size() > 1) throw std::runtime_error("report draws one record: give one");
        if (!hasRecord(*project, rec)) throw std::runtime_error("no record named " + rec);
        // the look: the axes in their boxes or without them, and where the legends go
        const std::string frame = args.value("--frame", "box"), legend = args.value("--legend", "top");
        if (frame != "box" && frame != "axes")
            throw std::runtime_error("--frame " + frame + ": box or axes");
        if (legend != "top" && legend != "right" && legend != "none")
            throw std::runtime_error("--legend " + legend + ": top, right or none");

        // the analysis, with the flags that name its channels and its line
        std::vector<std::string> flags;
        for (const char* f : {"--v", "--i", "--trip", "--k0", "--z1", "--z0", "--freq"})
            if (const std::string v = args.value(f, ""); !v.empty()) { flags.push_back(f); flags.push_back(v); }
        if (args.has("--secondary")) flags.push_back("--secondary");
        const Json a = analysisOf(project, rec, flags);
        const Json meta = metaFromStore(*project, rec);

        // times from the trigger, in ms; from the record's start without one
        bool trig_ok = false;
        const double off = recordOffset(*project, rec);
        const double trig = triggerOffset(meta, trig_ok) + off;
        const store::Span span = store::spanOf(meta);
        const double t0 = off + span.start, dur = span.duration;
        const double tref = trig_ok ? trig : t0;
        auto ms = [&](double t) { return num((t - tref) * 1e3, "%.1f") + " ms"; };
        const double f0 = a.getDouble("frequency", 0.0);
        const bool found = a.getBool("found", false);

        // the facts: the conclusion, a line each
        Json items = Json::array();
        auto fact = [&](const std::string& k, const std::string& v) {
            Json f = Json::object();
            f.put("k", k);
            f.put("value", v);
            items.push(f);
        };
        std::string title = rec;
        const Json* fault = a.getValue("fault");
        if (found && fault != nullptr) {
            const std::vector<std::string> ph = fault->getStringArray("phases");
            std::string phases;
            for (std::size_t k = 0; k < ph.size(); ++k)
                phases += (k == 0 ? "" : k + 1 == ph.size() ? " and " : ", ") + ph[k];
            const bool ground = fault->getBool("ground", false);
            const std::string kind = ph.size() == 3 ? "three phase" + std::string(ground ? " to ground" : "")
                                   : "phase" + std::string(ph.size() > 1 ? "s " : " ") + phases + (ground ? " to ground" : "");
            title += ": " + kind + " fault";
            fact("fault", fault->getString("type", "") + ", " + kind + ", told from the " + fault->getString("from", ""));
        } else {
            fact("fault", "none found");
        }
        if (const Json* o = a.getValue("onset"))
            fact("onset", ms(o->getDouble("t", 0.0)) + ", first in " + o->getString("channel", ""));
        if (const Json* tr = a.getValue("trip"))
            fact("trip", tr->getString("channel", "") + " at " + ms(tr->getDouble("t", 0.0)) + ": " +
                             num(tr->getDouble("after_onset_ms", 0.0), "%.1f") + " ms after the onset");
        if (const Json* c = a.getValue("clearing"); c && c->getBool("cleared", false))
            fact("cleared", ms(c->getDouble("t", 0.0)) + ": " + num(c->getDouble("duration_ms", 0.0), "%.1f") +
                                " ms after the onset, " + num(c->getDouble("duration_cycles", 0.0), "%.1f") + " cycles");
        if (const Json* l = a.getValue("largest")) {
            std::string best;
            double peak = -1.0, rms = 0.0;
            for (const auto& [ch, v] : l->objectItems())
                if (v.isObject() && ch != "residual" && v.getDouble("peak", 0.0) > peak) {
                    peak = v.getDouble("peak", 0.0);
                    rms = v.getDouble("rms", 0.0);
                    best = ch;
                }
            const std::string u = l->getString("unit", "");
            if (!best.empty())
                fact("largest", best + " " + num(rms, "%.4g") + " " + u + " RMS, " + num(peak, "%.4g") + " " + u + " peak");
        }
        // the voltages in kV when the record gives V and their peak before the
        // fault reaches 2000 V (the currents go to kA at the same peak)
        bool vkilo = false;
        if (const Json* lo = a.getValue("lowest"); lo && lo->getString("unit", "") == "V") {
            const Json* ph = a.getValue("phasors");
            const Json* be = ph ? ph->getValue("before") : nullptr;
            const Json* bv = be ? be->getValue("v") : nullptr;
            if (bv)
                for (const auto& [ch, v] : bv->objectItems())
                    if (v.isObject() && std::sqrt(2.0) * v.getDouble("mag", 0.0) >= 2000.0) vkilo = true;
        }
        if (const Json* lo = a.getValue("lowest")) {
            std::string best;
            double of = 1e300, rms = 0.0;
            for (const auto& [ch, v] : lo->objectItems())
                if (v.isObject() && v.getDouble("of_before", 1e300) < of) {
                    of = v.getDouble("of_before", 0.0);
                    rms = v.getDouble("rms_min", 0.0);
                    best = ch;
                }
            if (!best.empty())
                fact("lowest", best + " " + num(vkilo ? rms / 1000.0 : rms, "%.4g") + " " +
                                   (vkilo ? std::string("kV") : lo->getString("unit", "")) + " RMS, " +
                                   num(of, "%.2f") + " of before");
        }
        if (const Json* l = a.getValue("loop"); l && l->getValue("z")) {
            const Json& z = *l->getValue("z");
            fact("loop " + l->getString("name", ""),
                 num(z.getDouble("mag", 0.0), "%.4g") + " \xce\xa9 at " + num(z.getDouble("deg", 0.0), "%.1f") + "\xc2\xb0 (R " +
                     num(z.getDouble("r", 0.0), "%.4g") + ", X " + num(z.getDouble("x", 0.0), "%.4g") + "), " +
                     l->getString("side", "as recorded"));  // no ratios in the record: no side to name
        }
        if (f0 > 0.0) {
            std::string rate;
            // (a record of several clocks: the rate of each, the slowest first)
            if (meta.contains("time") || meta.contains("clocks"))
                for (const store::Clock& c : store::clocksOf(meta))
                    if (c.step > 0.0)
                        rate += (rate.empty() ? ", sampled at " : " and ") + fmtMeasure(c.rate()) + " Hz" +
                                (meta.contains("clocks") && store::clocksOf(meta).size() > 1 ? " (" + c.name + ")" : "");
            fact("frequency", fmtMeasure(f0) + " Hz" + rate);
        }

        // the window: three cycles before the onset to three after the last
        // of the clearing and the changes analyze names; within the record
        std::string win = args.value("--window", "");
        if (win.empty() && found && f0 > 0.0) {
            const Json* o = a.getValue("onset");
            double b = o ? o->getDouble("t", t0) : t0;
            const double start = b - 3.0 / f0;
            if (const Json* c = a.getValue("clearing")) b = std::max(b, c->getDouble("t", b));
            if (const Json* tr = a.getValue("trip")) b = std::max(b, tr->getDouble("t", b));
            if (const Json* d = a.getValue("digitals"); d && d->isArray())
                for (const Json& e : d->arrayItems()) b = std::max(b, e.getDouble("t", b));
            double lo = start, hi = b + 3.0 / f0;
            if (dur > 0.0) { lo = std::max(lo, t0); hi = std::min(hi, t0 + dur); }
            win = num(lo, "%.6f") + "," + num(hi, "%.6f");
        }

        // the axes: the voltages, the currents (in kA when they reach it), the digitals
        Json axes = Json::array();
        const Json* chs = a.getValue("channels");
        for (const char* q : {"v", "i"}) {
            const std::vector<std::string> three = chs ? chs->getStringArray(q) : std::vector<std::string>{};
            if (three.empty()) continue;
            Json ax = Json::object();
            ax.put("type", "analog");
            ax.put("height", 2.0);
            if (std::string(q) == "v" && vkilo) {
                ax.put("ylabel", "U/kV");
                ax.put("scale", 0.001);
            }
            if (std::string(q) == "i") {
                const Json* l = a.getValue("largest");
                double peak = 0.0;
                if (l) for (const auto& [ch, v] : l->objectItems()) if (v.isObject()) peak = std::max(peak, v.getDouble("peak", 0.0));
                if (l && l->getString("unit", "") == "A" && peak >= 2000.0) {
                    ax.put("ylabel", "i/kA");
                    ax.put("scale", 0.001);
                }
            }
            Json sigs = Json::array();
            for (std::size_t k = 0; k < three.size(); ++k) {
                Json s = Json::object();
                s.put("ref", qualify(rec, three[k]));
                s.put("label", three[k]);
                s.put("color", kPhase[k % 3]);
                sigs.push(s);
            }
            ax.put("signals", sigs);
            axes.push(ax);
        }
        // the digitals: those named, or those that matter most (a trip, a
        // breaker, a pickup) among the ones that change, by their first change
        std::vector<std::string> shown;
        const std::string dmode = args.value("--digitals", "key");
        if (dmode != "key" && dmode != "all" && dmode != "none" &&
            !std::all_of(dmode.begin(), dmode.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
            for (const std::string& q : qualifiedList(*project, dmode)) shown.push_back(parseRef(*project, q).channel);
        } else if (dmode != "none") {
            std::vector<std::pair<double, std::string>> moving;
            const Json dig = store::allDigitals(project->signalsDir() / rec);
            for (const auto& [name, d] : dig.objectItems()) {
                const Json* tr = d.getValue("transitions");
                if (tr && tr->isArray() && !tr->arrayItems().empty() && tr->arrayItems().front().isArray())
                    moving.push_back({tr->arrayItems().front().arrayItems()[0].asDouble(0.0), name});
            }
            std::sort(moving.begin(), moving.end());
            std::vector<std::string> key, all;
            for (const auto& m : moving) {
                all.push_back(m.second);
                if (keyDigital(m.second)) key.push_back(m.second);
            }
            if (dmode == "all") shown = all;
            else if (dmode == "key") {
                shown = key.size() >= 2 ? key : all;
                if (shown.size() > 10) shown.resize(10);
            } else {
                shown = all;
                const std::size_t n = static_cast<std::size_t>(std::stoul(dmode));
                if (n < shown.size()) shown.resize(n);
            }
        }
        if (!shown.empty()) {
            Json ax = Json::object();
            ax.put("type", "digital");
            ax.put("height", 0.22 * static_cast<double>(shown.size()) + 0.2);
            ax.put("bar", 0.45);
            Json sigs = Json::array();
            for (std::size_t k = 0; k < shown.size(); ++k) {
                Json s = Json::object();
                s.put("ref", qualify(rec, shown[k]));
                s.put("label", shown[k]);
                s.put("color", digitalColor(shown[k], static_cast<int>(k)));
                sigs.push(s);
            }
            ax.put("signals", sigs);
            axes.push(ax);
        }
        if (axes.arrayItems().empty()) throw std::runtime_error("nothing to draw: no voltages, currents or digitals found");

        Json spec = Json::object();
        spec.put("title", title);
        Json fj = Json::object();
        fj.put("columns", 1.0);
        fj.put("items", items);
        spec.put("facts", fj);
        Json x = Json::object();
        x.put("ref", trig_ok ? "trigger" : "start");
        x.put("unit", "ms");
        // the window, in the spec: plot draws it again as the report drew it
        if (const std::vector<std::string> w = splitCsv(win); w.size() >= 2) {
            Json lim = Json::array();
            lim.push((std::stod(w[0]) - tref) * 1e3);
            lim.push((std::stod(w[1]) - tref) * 1e3);
            x.put("limits", lim);
        }
        spec.put("x", x);
        // a US Letter page, half an inch around
        Json page = Json::object();
        page.put("width", 612.0);
        page.put("height", 792.0);
        page.put("margin", 36.0);
        spec.put("page", page);
        spec.put("axes", axes);
        // (only when asked: without them the spec is as it was)
        if (frame != "box") spec.put("frame", frame);
        if (legend != "top") spec.put("legend_at", legend);

        const std::string out = args.value("-o", args.value("--out", rec + ".report.pdf"));
        const bool keep_spec = !app::onFiles();
        const fs::path spec_path = keep_spec ? fs::path(out).replace_extension(".json") : project->dir() / "report.json";
        writeFile(spec_path, spec.dump() + "\n");
        const std::vector<std::string> pl{"plot", "--spec", spec_path.string(), "-o", out, "--record", rec};
        if (quietly(&plot, pl) != 0) throw std::runtime_error("could not draw " + out);

        if (json) {
            Json r = cli::ok();
            r.put("file", out);
            if (keep_spec) r.put("spec", spec_path.string());
            r.put("record", rec);
            r.put("analysis", a);
            return cli::emit(r, true);
        }
        std::cout << "wrote " << out << ": " << title << "\n";
        if (keep_spec) std::cout << "  its spec: " << spec_path.string() << "\n";
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "report"), json);
    }
}

}  // namespace commands
