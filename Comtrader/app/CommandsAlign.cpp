#include "app/Commands.hpp"

#include <cmath>
#include <cstdio>
#include <exception>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "app/Frequency.hpp"
#include "app/Helpers.hpp"
#include "measure/Measure.hpp"
#include "app/Project.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;

int align(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "align"), json);
    }
    try {
        Json& session = project->session();
        Json alignment = session.contains("alignment") ? *session.getValue("alignment") : Json::object();
        Json offsets = alignment.contains("offsets") ? *alignment.getValue("offsets") : Json::object();

        const std::string set = args.value("--set", "");
        const std::string by = args.value("--by", "");

        std::string mode;
        std::string history;
        if (!set.empty()) {
            // Manual: set one record's offset.
            if (!hasRecord(*project, set)) {
                return cli::emit(cli::fail("record not found: " + set, "align"), json);
            }
            if (const std::string ref = args.value("--clock", ""); !ref.empty()) {
                // the same clock as REF (two records of one relay): REF's offset
                // plus the time between their first samples
                if (!hasRecord(*project, ref)) return cli::emit(cli::fail("record not found: " + ref, "align"), json);
                auto first = [&](const std::string& rec) {
                    const Json meta = metaFromStore(*project, rec);
                    const Json* ts = meta.getValue("timestamps");
                    const civil::Time t = civil::parse(ts ? ts->getString("first_sample", "") : "");
                    if (!t.ok || t.sec <= 0) throw std::runtime_error(rec + ": no date to read its clock from");
                    return t;
                };
                const double ref_off = offsets.contains(ref) ? offsets.getValue(ref)->asDouble(0.0) : 0.0;
                offsets.put(set, ref_off + civil::between(first(set), first(ref)));
                history = "align --set " + set + " --clock " + ref;
            } else {
                offsets.put(set, std::stod(args.value("--offset", "0")));
                history = "align --set " + set + " --offset " + args.value("--offset", "0");
            }
            mode = alignment.getString("mode", "none") == "none" ? "manual" : alignment.getString("mode", "manual");
        } else if (by == "onset") {
            // the fault inception as each record saw it: the first sample where
            // x(n) - x(n - one cycle) leaves its pre-fault noise for good. The
            // two ends of a line see it at once, whatever their clocks say.
            const std::vector<std::string> refs = splitCsv(args.value("--ch", ""));
            if (refs.empty())
                return cli::emit(cli::fail("usage: align --by onset --ch REC.CH[,REC.CH...]", "align"), json);
            Json onsets = Json::object();
            for (const std::string& ref : refs) {
                const ChannelRef cr = parseRef(*project, ref);
                const Json meta = metaFromStore(*project, cr.record);
                const store::Column col = store::readColumn(project->signalsDir() / cr.record, meta, cr.channel);
                const double f0 = frequencyFor(args.value("--freq", ""), *project, cr.record, meta, {cr.channel}).hz;
                const measure::Onset os = measure::onset(col.values, col.sample_rate, f0);
                if (!os.found) throw std::runtime_error(ref + ": " + os.error);
                const std::size_t on = os.index;
                const std::string how = os.how;
                const double t_local = col.start + static_cast<double>(on) / col.sample_rate;
                offsets.put(cr.record, -t_local);
                Json o = Json::object();
                o.put("channel", qualify(cr.record, cr.channel));
                o.put("local", t_local);
                o.put("by", how);
                onsets.put(cr.record, o);
            }
            alignment.put("onsets", onsets);
            alignment.put("clock_reference", parseRef(*project, refs.front()).record);
            mode = "onset";
            history = "align --by onset --ch " + args.value("--ch", "");
        } else if (by == "wave") {
            // the same quantity in two records (one bus, two devices): move each
            // record to the lag that best matches the first, within half a cycle
            // of where it is now (so a cycle is never taken for another), to a
            // fraction of a sample
            const std::vector<std::string> refs = splitCsv(args.value("--ch", ""));
            if (refs.size() < 2)
                return cli::emit(cli::fail("usage: align --by wave --ch REF.CH,REC.CH[,...] [--window a,b]", "align"), json);
            const ChannelRef rr = parseRef(*project, refs[0]);
            const Json rmeta = metaFromStore(*project, rr.record);
            const store::Column rc = store::readColumn(project->signalsDir() / rr.record, rmeta, rr.channel);
            const double f0 = frequencyFor(args.value("--freq", ""), *project, rr.record, rmeta, {rr.channel}).hz;
            auto offsetOf = [&](const std::string& rec) {
                return offsets.contains(rec) ? offsets.getValue(rec)->asDouble(0.0) : 0.0;
            };
            const double r_start = rc.start + offsetOf(rr.record);
            const double r_dt = 1.0 / rc.sample_rate;
            double w0 = -1e300, w1 = 1e300;
            if (const std::string w = args.value("--window", ""); !w.empty()) {
                const std::vector<std::string> p = splitCsv(w);
                w0 = std::stod(p.at(0)); w1 = std::stod(p.at(1));
            }
            Json fits = Json::object();
            for (std::size_t k = 1; k < refs.size(); ++k) {
                const ChannelRef cr = parseRef(*project, refs[k]);
                const Json meta = metaFromStore(*project, cr.record);
                const store::Column c = store::readColumn(project->signalsDir() / cr.record, meta, cr.channel);
                const double off0 = offsetOf(cr.record);
                const double c_dt = 1.0 / c.sample_rate;
                // the record's value at project time t, with an extra lag tau
                auto at = [&](double t, double tau, bool& ok) {
                    const double u = (t - (c.start + off0 + tau)) / c_dt;
                    const long i = static_cast<long>(std::floor(u));
                    ok = i >= 0 && i + 1 < static_cast<long>(c.values.size());
                    if (!ok) return 0.0;
                    const double f = u - static_cast<double>(i);
                    return c.values[i] * (1.0 - f) + c.values[i + 1] * f;
                };
                auto score = [&](double tau) {
                    double sxy = 0, sxx = 0, syy = 0, sx = 0, sy = 0; long n = 0;
                    for (std::size_t j = 0; j < rc.values.size(); ++j) {
                        const double t = r_start + static_cast<double>(j) * r_dt;
                        if (t < w0 || t > w1) continue;
                        bool ok;
                        const double y = at(t, tau, ok);
                        if (!ok) continue;
                        const double x = rc.values[j];
                        sxy += x * y; sxx += x * x; syy += y * y; sx += x; sy += y; ++n;
                    }
                    if (n < 2) return -2.0;
                    const double cxy = sxy - sx * sy / n, cxx = sxx - sx * sx / n, cyy = syy - sy * sy / n;
                    return cxx > 0 && cyy > 0 ? cxy / std::sqrt(cxx * cyy) : -2.0;
                };
                const double half = 0.5 / f0;
                const double step = std::min(r_dt, c_dt) / 8.0;
                double best = -3.0, best_tau = 0.0;
                for (double tau = -half; tau <= half; tau += step) {
                    const double s = score(tau);
                    if (s > best) { best = s; best_tau = tau; }
                }
                if (best < -1.0) throw std::runtime_error(refs[k] + ": no overlap with " + refs[0]);
                offsets.put(cr.record, off0 + best_tau);
                Json fit = Json::object();
                fit.put("channel", qualify(cr.record, cr.channel));
                fit.put("moved", best_tau);
                fit.put("correlation", best);
                fits.put(cr.record, fit);
                std::cout << "  " << qualify(cr.record, cr.channel) << " ~ " << refs[0] << ": moved "
                          << best_tau * 1e3 << " ms, correlation " << best << '\n';
            }
            alignment.put("wave", fits);
            mode = alignment.getString("mode", "none").rfind("onset", 0) == 0 ? "onset+wave" : "wave";
            history = "align --by wave --ch " + args.value("--ch", "");
        } else if (by == "abs-time" || by == "trigger") {
            const std::vector<std::string> records = recordNames(*project);
            if (records.empty()) {
                return cli::emit(cli::fail("no records to align", "align"), json);
            }
            // The first sample's and the trigger's times, on each recorder's
            // clock, compared to the nanosecond; with abs-time, in UTC where
            // every record tells its clock's offset from it (2013's time_code)
            std::vector<civil::Time> first(records.size()), trigger(records.size());
            std::vector<std::string> first_text(records.size());
            std::vector<double> utc(records.size(), 0.0);
            std::vector<std::string> told, untold;
            for (std::size_t i = 0; i < records.size(); ++i) {
                const Json meta = metaFromStore(*project, records[i]);
                const Json* ts = meta.getValue("timestamps");
                first_text[i] = ts ? ts->getString("first_sample", "") : "";
                first[i] = civil::parse(first_text[i]);
                trigger[i] = civil::parse(ts ? ts->getString("trigger", "") : "");
                if (ts && ts->contains("utc_offset")) {
                    utc[i] = ts->getDouble("utc_offset", 0.0);
                    told.push_back(records[i]);
                } else {
                    untold.push_back(records[i]);
                }
            }
            const bool in_utc = by == "abs-time" && untold.empty();
            auto list = [](const std::vector<std::string>& v) {
                std::string out;
                for (const std::string& x : v) out += (out.empty() ? "" : ", ") + x;
                return out;
            };
            if (by == "abs-time" && !told.empty() && !untold.empty())
                std::cerr << "warning: " << list(told) << " tell their clocks' offset from UTC, "
                          << list(untold) << " do not: the clocks are taken as they read\n";
            std::size_t earliest = 0;
            auto at = [&](std::size_t i) {   // seconds from the earliest record's first sample
                return civil::between(first[i], first[earliest]) - (in_utc ? utc[i] - utc[earliest] : 0.0);
            };
            for (std::size_t i = 1; i < records.size(); ++i)
                if (at(i) < 0) earliest = i;
            for (std::size_t i = 0; i < records.size(); ++i) {
                double off = 0.0;
                if (by == "abs-time") {
                    off = first[i].ok && first[earliest].ok ? at(i) : 0.0;   // local 0 -> project time
                } else if (first[i].ok && trigger[i].ok) {
                    off = -civil::between(trigger[i], first[i]);   // put each trigger at project t=0
                }
                offsets.put(records[i], off);
            }
            mode = by;
            if (by == "abs-time") {
                alignment.put("project_t0", parseTimestamp(first_text[earliest]));
                alignment.put("clock", in_utc ? "utc" : "recorders");
            }
            history = "align --by " + by;
        } else {
            return cli::emit(
                cli::fail("usage: align --by abs-time|trigger | --by onset --ch REC.CH,... | --by wave --ch REF.CH,REC.CH,... | --set REC --offset O", "align"), json);
        }

        alignment.put("mode", mode);
        alignment.put("offsets", offsets);
        session.put("alignment", alignment);
        project->appendHistory(history);
        project->save();

        Json response = cli::ok();
        response.put("mode", mode);
        response.put("offsets", offsets);
        if (json) {
            return cli::emit(response, true);
        }
        std::cout << "alignment: " << mode << '\n';
        // what each record's clock read at t = 0, and how far from the first
        // record named in --ch (the reference): the clocks' errors, measured
        // the clocks are compared with the first record of the last --by onset
        std::string ref_rec = alignment.getString("clock_reference", "");
        if (const std::vector<std::string> c = splitCsv(args.value("--ch", "")); ref_rec.empty() && !c.empty())
            ref_rec = parseRef(*project, c.front()).record;
        auto clockAt0 = [&](const std::string& rec, double off) {
            const Json meta = metaFromStore(*project, rec);
            const Json* ts = meta.getValue("timestamps");
            const double first = ts ? parseTimestamp(ts->getString("first_sample", "")) : 0.0;
            return first > 0 ? first - off : 0.0;
        };
        const double ref_clock = ref_rec.empty() || !offsets.contains(ref_rec)
                                     ? 0.0 : clockAt0(ref_rec, offsets.getValue(ref_rec)->asDouble(0.0));
        for (const auto& [rec, off] : offsets.objectItems()) {
            std::cout << "  " << rec << ": " << off.asDouble() << " s";
            if (mode != "manual" && mode != "trigger" && mode != "abs-time") {
                const double c = clockAt0(rec, off.asDouble());
                if (c > 0) {
                    std::cout << "; its clock at t = 0: " << isoFromEpoch(c);
                    if (ref_clock > 0 && rec != ref_rec) {
                        char b[64];
                        const double d = c - ref_clock;
                        if (std::abs(d) >= 86400.0)
                            std::snprintf(b, sizeof b, " (%+.1f days from %s)", d / 86400.0, ref_rec.c_str());
                        else
                            std::snprintf(b, sizeof b, " (%+.4f s from %s)", d, ref_rec.c_str());
                        std::cout << b;
                    }
                }
            }
            std::cout << '\n';
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "align"), json);
    }
}

}  // namespace commands
