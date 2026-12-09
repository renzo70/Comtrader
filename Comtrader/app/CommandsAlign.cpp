#include "app/Commands.hpp"

#include <cmath>
#include <cstdio>
#include <exception>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "app/Helpers.hpp"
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
                    const double t = ts ? parseTimestamp(ts->getString("first_sample", "")) : 0.0;
                    if (!(t > 0)) throw std::runtime_error(rec + ": no date to read its clock from");
                    return t;
                };
                const double ref_off = offsets.contains(ref) ? offsets.getValue(ref)->asDouble(0.0) : 0.0;
                offsets.put(set, ref_off + (first(set) - first(ref)));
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
                const double f0 = fundamentalHz(args.value("--freq", ""), meta);
                const std::size_t N = static_cast<std::size_t>(std::lround(col.sample_rate / f0));
                const std::vector<double>& x = col.values;
                if (N == 0 || x.size() < 3 * N) throw std::runtime_error(ref + ": too short for a cycle delta");
                std::vector<double> d(x.size(), 0.0);
                double dmax = 0.0;
                for (std::size_t n = N; n < x.size(); ++n) {
                    d[n] = std::abs(x[n] - x[n - N]);
                    dmax = std::max(dmax, d[n]);
                }
                // pre-fault noise: the first cycle of the delta
                double noise = 0.0;
                for (std::size_t n = N; n < 2 * N; ++n) noise = std::max(noise, d[n]);
                std::size_t on = 0;
                std::string how = "delta";
                if (noise < 0.05 * dmax) {
                    // the first sample that leaves the noise and stays out for
                    // three: a fault that starts small (an arc through
                    // vegetation before the flashover) starts there, at both ends
                    const double floor = std::max(4.0 * noise, 1e-3 * dmax);
                    for (std::size_t n = 2 * N; n + 2 < x.size(); ++n)
                        if (d[n] > floor && d[n + 1] > floor && d[n + 2] > floor) { on = n; break; }
                } else {
                    // no clean cycle before the fault (a relay that keeps a few ms
                    // of pre-fault): the level of the signal itself, which serves
                    // for a residual current, nearly zero before the fault
                    double xmax = 0.0, xnoise = 0.0;
                    for (double v : x) xmax = std::max(xmax, std::abs(v));
                    for (std::size_t n = 0; n < std::max<std::size_t>(N / 4, 1); ++n) xnoise = std::max(xnoise, std::abs(x[n]));
                    if (xnoise > 0.05 * xmax)
                        throw std::runtime_error(ref + ": no clean cycle before the fault, and the signal is not quiet at the "
                                                 "start (use a residual current)");
                    const double floor = std::max(2.0 * xnoise, 1e-3 * xmax);
                    for (std::size_t n = 0; n < x.size(); ++n)
                        if (std::abs(x[n]) > 0.1 * xmax) { on = n; break; }
                    while (on > 0 && std::abs(x[on - 1]) > floor) --on;
                    how = "level";
                }
                if (on == 0) throw std::runtime_error(ref + ": no onset over the pre-fault noise");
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
            const double f0 = fundamentalHz(args.value("--freq", ""), rmeta);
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
            // Collect absolute first-sample / trigger times.
            std::vector<double> first(records.size()), trigger(records.size());
            double project_t0 = std::numeric_limits<double>::max();
            for (std::size_t i = 0; i < records.size(); ++i) {
                const Json meta = metaFromStore(*project, records[i]);
                const Json* ts = meta.getValue("timestamps");
                first[i] = ts ? parseTimestamp(ts->getString("first_sample", "")) : 0.0;
                trigger[i] = ts ? parseTimestamp(ts->getString("trigger", "")) : 0.0;
                project_t0 = std::min(project_t0, first[i]);
            }
            for (std::size_t i = 0; i < records.size(); ++i) {
                double off = 0.0;
                if (by == "abs-time") {
                    off = first[i] - project_t0;           // local 0 -> project time
                } else {
                    off = -(trigger[i] - first[i]);          // put each trigger at project t=0
                }
                offsets.put(records[i], off);
            }
            mode = by;
            if (by == "abs-time") {
                alignment.put("project_t0", project_t0);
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
