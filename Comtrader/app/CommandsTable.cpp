#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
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

constexpr const char* kNoData = "·";  // cell outside a series' valid range

std::string fmtNum(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4g", v);
    return buf;
}

// Display width in terminal columns: count UTF-8 code points, not bytes, so
// padding stays aligned with arrows/dots/dashes in the output.
std::size_t dispW(const std::string& s) {
    std::size_t n = 0;
    for (unsigned char c : s) if ((c & 0xC0) != 0x80) ++n;
    return n;
}
std::string padLeft(const std::string& s, std::size_t w) {
    const std::size_t d = dispW(s);
    return d >= w ? s : std::string(w - d, ' ') + s;
}
std::string padRight(const std::string& s, std::size_t w) {
    const std::size_t d = dispW(s);
    return d >= w ? s : s + std::string(w - d, ' ');
}

// One row of the table: an analog/derived column sampled on its own grid, or a
// digital step function sampled at the requested instants (state = 0/1).
struct Series {
    std::string record;
    std::string label;  // "record:channel" (+ " [unit]" is added at render)
    std::string channel;
    std::string unit;
    bool digital = false;
    // analog / derived
    store::Column col;
    std::size_t i0 = 0, i1 = 0;
    // digital
    int initial = 0;
    std::vector<std::pair<double, int>> trans;  // sorted by time (record-local)
    double dstart = 0.0, dend = 0.0;            // valid time span within the window
};

// Value of a series at time t; `ok` is false when t is outside its valid range.
double valueAt(const Series& s, double t, bool& ok) {
    if (s.digital) {
        ok = t >= s.dstart && t <= s.dend;
        if (!ok) return 0.0;
        int st = s.initial;
        for (const auto& [tt, v] : s.trans) {
            if (tt <= t) st = v; else break;
        }
        return static_cast<double>(st);
    }
    const long idx = std::lround((t - s.col.start) * s.col.sample_rate);
    ok = idx >= static_cast<long>(s.i0) && idx < static_cast<long>(s.i1);
    return ok ? s.col.values[static_cast<std::size_t>(idx)] : 0.0;
}

bool isAnalog(const Json& meta, const std::string& channel) {
    if (const Json* a = meta.getValue("analog"); a && a->getValue(channel)) return true;
    if (const Json* d = meta.getValue("derived"); d && d->getValue(channel)) return true;
    return false;
}

}  // namespace

int table(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "table"), json);
    }

    try {
        std::vector<std::string> tokens = args.positionals({"--points", "--window", "--dt"});
        if (tokens.empty()) {
            // No channels given: fall back to the whole project selection.
            if (const Json* sel = project->session().getValue("selection")) {
                for (const auto& q : sel->getStringArray("channels")) tokens.push_back(q);
                for (const auto& q : sel->getStringArray("derived")) tokens.push_back(q);
                for (const auto& q : sel->getStringArray("digital")) tokens.push_back(q);
            }
            if (tokens.empty()) {
                return cli::emit(
                    cli::fail("no channels given and nothing selected; pass REC.CH... or run select / phasor --series",
                              "table"), json);
            }
        }

        // Window override (project time), else the project selection window.
        bool has = false;
        double ws = 0, we = 0;
        const std::string wov = args.value("--window", "");
        if (!wov.empty()) {
            const std::vector<std::string> p = splitCsv(wov);
            if (p.size() >= 2) { has = true; ws = std::stod(p[0]); we = std::stod(p[1]); }
        } else {
            selectionWindow(*project, has, ws, we);
        }

        std::map<std::string, Json> meta_cache;
        std::map<std::string, Json> digital_cache;
        auto digitalOf = [&](const std::string& record) -> const Json& {
            if (digital_cache.find(record) == digital_cache.end()) {
                const fs::path path = project->signalsDir() / record / "digital.json";
                digital_cache[record] = fs::exists(path) ? Json::parseObject(readFile(path)) : Json::object();
            }
            return digital_cache[record];
        };

        std::vector<Series> series;
        double tmin = std::numeric_limits<double>::max(), tmax = std::numeric_limits<double>::lowest();
        for (const auto& [record, channel] : expandRefs(*project, tokens)) {
            if (record.empty()) {
                return cli::emit(cli::fail("no active record for: " + channel, "table"), json);
            }
            if (meta_cache.find(record) == meta_cache.end()) {
                meta_cache[record] = metaFromStore(*project, record);
            }
            const Json& meta = meta_cache[record];
            // Map this record's local time onto the common project time axis.
            const double offset = recordOffset(*project, record);

            Series s;
            s.record = record;
            s.channel = channel;
            s.label = qualify(record, channel);
            if (isAnalog(meta, channel)) {
                s.col = store::readColumn(project->signalsDir() / record, meta, channel);
                s.col.start += offset;  // local -> project time
                s.unit = s.col.unit;
                s.i0 = 0;
                s.i1 = s.col.values.size();
                rangeIndices(s.col, has, ws, we, s.i0, s.i1);
                if (s.i1 <= s.i0 || s.col.sample_rate <= 0) continue;
                const double step = 1.0 / s.col.sample_rate;
                tmin = std::min(tmin, s.col.start + static_cast<double>(s.i0) * step);
                tmax = std::max(tmax, s.col.start + static_cast<double>(s.i1 - 1) * step);
            } else {
                const Json* sig = digitalOf(record).getValue(channel);
                if (sig == nullptr) {
                    return cli::emit(cli::fail("unknown channel: " + s.label + " (select it first)", "table"), json);
                }
                s.digital = true;
                s.initial = static_cast<int>(sig->getDouble("initial", 0.0));
                if (const Json* tr = sig->getValue("transitions"); tr && tr->isArray()) {
                    for (const Json& pair : tr->arrayItems()) {
                        if (pair.isArray() && pair.arrayItems().size() >= 2) {
                            s.trans.emplace_back(pair.arrayItems()[0].asDouble(0.0) + offset,
                                                 static_cast<int>(pair.arrayItems()[1].asDouble(0.0)));
                        }
                    }
                }
                std::sort(s.trans.begin(), s.trans.end());
                double start = offset;
                if (const Json* tm = meta.getValue("time")) start += tm->getDouble("start", 0.0);
                s.dstart = start;  // validity spans the whole record, not just the window
                s.dend = start + meta.getDouble("duration", 0.0);
                double lo = s.dstart, hi = s.dend;  // window only bounds the time axis
                if (has) { lo = std::max(lo, ws); hi = std::min(hi, we); }
                if (hi <= lo) continue;
                tmin = std::min(tmin, lo);
                tmax = std::max(tmax, hi);
            }
            series.push_back(std::move(s));
        }
        if (series.empty() || tmax <= tmin) {
            return cli::emit(cli::fail("nothing to tabulate in the selected window", "table"), json);
        }

        // Binary state-change instants within the window: what changed, and when.
        struct Marker { std::string ch; int newstate; };
        std::map<double, std::vector<Marker>> evmap;
        for (const Series& s : series) {
            if (!s.digital) continue;
            for (const auto& [tt, st] : s.trans) {
                if (tt >= tmin && tt <= tmax) evmap[tt].push_back({s.channel, st});
            }
        }

        // Columns: always include the binary change instants (+ window anchors),
        // and merge an optional regular grid on top — `--dt` (fixed seconds) or
        // `--points N`. With neither flag and no edges, default to a uniform grid.
        // Edge instants are kept exactly (so the event row matches) and grid points
        // within an epsilon of an existing column are dropped as duplicates.
        std::vector<std::pair<double, bool>> marks;  // (time, is_edge)
        marks.emplace_back(tmin, false);
        marks.emplace_back(tmax, false);
        for (const auto& [t, _] : evmap) marks.emplace_back(t, true);
        const std::string dt_arg = args.value("--dt", "");
        if (!dt_arg.empty()) {
            const double dt = std::stod(dt_arg);
            if (dt <= 0) return cli::emit(cli::fail("--dt must be > 0 (seconds)", "table"), json);
            for (double t = tmin; t < tmax; t += dt) marks.emplace_back(t, false);
        } else if (args.has("--points") || evmap.empty()) {
            const int points = std::max(2, std::stoi(args.value("--points", "10")));
            for (int j = 0; j < points; ++j) marks.emplace_back(tmin + (tmax - tmin) * j / (points - 1), false);
        }
        std::sort(marks.begin(), marks.end());
        const double eps = std::max(1e-9, (tmax - tmin) * 1e-6);
        std::vector<double> times;
        for (const auto& [t, is_edge] : marks) {
            if (!times.empty() && t - times.back() <= eps) {
                if (is_edge) times.back() = t;  // prefer the exact edge instant
                continue;
            }
            times.push_back(t);
        }
        if (times.size() > 240) {
            return cli::emit(cli::fail("too many columns (" + std::to_string(times.size()) +
                                       "); increase --dt or narrow --window", "table"), json);
        }

        // Time reference: milliseconds relative to the trigger (else to window start).
        // The trigger is mapped to project time via the reference record's offset.
        bool trig_ok = false;
        const std::string ref_record = series.front().record;
        const double off_ref = recordOffset(*project, ref_record);
        const double ref = triggerOffset(meta_cache[ref_record], trig_ok) + off_ref;
        const double t0 = trig_ok ? ref : tmin;
        const std::string time_label = trig_ok ? "ms→trig" : "ms→start";

        // Provenance for a self-contained (report-ready) table: which records, how
        // they were aligned, and the absolute instant that t0 (ms=0) corresponds to.
        std::vector<std::string> records_in;
        for (const Series& s : series) {
            if (std::find(records_in.begin(), records_in.end(), s.record) == records_in.end())
                records_in.push_back(s.record);
        }
        std::string aligned_mode = "none";
        if (const Json* al = project->session().getValue("alignment")) aligned_mode = al->getString("mode", "none");
        double first_abs = 0.0;
        if (const Json* ts = meta_cache[ref_record].getValue("timestamps"))
            first_abs = parseTimestamp(ts->getString("first_sample", ""));
        const double t0_abs = first_abs > 0 ? first_abs + (t0 - off_ref) : 0.0;
        const std::string t0_iso = isoFromEpoch(t0_abs);
        const std::string t0_kind = trig_ok ? "trigger" : "window start";

        auto fmtT = [&](double t) {
            char b[32];
            std::snprintf(b, sizeof(b), "%.1f", (t - t0) * 1000.0);
            return std::string(b);
        };

        if (json) {
            // Row-oriented, self-describing shape: each row is one instant with its
            // events and a {subject: value} map (out-of-range channels are omitted).
            // `channels` lists the full column set with units / digital flags.
            Json channels = Json::array();
            for (const Series& s : series) {
                Json c = Json::object();
                c.put("subject", s.label);
                c.put("unit", s.unit);
                c.put("digital", s.digital);
                channels.push(c);
            }
            Json rows = Json::array();
            for (double t : times) {
                Json row = Json::object();
                row.put("t_ms", (t - t0) * 1000.0);
                Json evs = Json::array();
                if (auto it = evmap.find(t); it != evmap.end()) {
                    for (const Marker& m : it->second) {
                        Json mk = Json::object();
                        mk.put("ch", m.ch);
                        mk.put("state", static_cast<double>(m.newstate));
                        evs.push(mk);
                    }
                }
                row.put("events", evs);
                Json vals = Json::object();
                for (Series& s : series) {
                    bool ok = false;
                    const double v = valueAt(s, t, ok);
                    if (ok) vals.put(s.label, v);
                }
                row.put("values", vals);
                rows.push(row);
            }
            Json response = cli::ok();
            response.put("records", toArray(records_in));
            response.put("aligned", aligned_mode);
            response.put("t0", t0_iso);
            response.put("t0_kind", t0_kind);
            response.put("time_unit", trig_ok ? "ms_rel_trigger" : "ms_rel_start");
            response.put("channels", channels);
            response.put("rows", rows);
            return cli::emit(response, true);
        }

        const std::size_t n = times.size();
        const bool show_events = !evmap.empty();

        // Pre-format the grid (header, optional event row, data rows) so columns fit.
        std::vector<std::string> hcells(n), ecells(n);
        for (std::size_t j = 0; j < n; ++j) {
            hcells[j] = fmtT(times[j]);
            if (auto it = evmap.find(times[j]); it != evmap.end()) {
                std::string m;
                for (const Marker& mk : it->second) {
                    if (!m.empty()) m += ",";
                    m += mk.ch + (mk.newstate ? "↑" : "↓");
                }
                ecells[j] = m;
            }
        }
        std::vector<std::string> labels(series.size());
        std::vector<std::vector<std::string>> cells(series.size(), std::vector<std::string>(n));
        for (std::size_t r = 0; r < series.size(); ++r) {
            labels[r] = series[r].unit.empty() ? series[r].label : series[r].label + " [" + series[r].unit + "]";
            for (std::size_t j = 0; j < n; ++j) {
                bool ok = false;
                const double v = valueAt(series[r], times[j], ok);
                if (!ok) cells[r][j] = kNoData;
                else if (series[r].digital) cells[r][j] = (v != 0.0) ? "1" : "0";
                else cells[r][j] = fmtNum(v);
            }
        }

        // Provenance header (report-ready); --bare drops it for piping/composition.
        if (!args.has("--bare")) {
            std::string recs;
            for (const std::string& r : records_in) recs += (recs.empty() ? "" : ", ") + r;
            std::cout << "records:  " << recs << '\n';
            if (records_in.size() > 1) std::cout << "aligned:  " << aligned_mode << '\n';
            if (!t0_iso.empty()) {
                std::cout << "t0:       " << t0_iso << "  (" << t0_kind << ", " << ref_record << ")\n";
                std::cout << "          " << time_label << " measured from here\n";
            }
            std::cout << '\n';
        }

        // Transposed layout: time down the rows, one column per series. Best when
        // there are few series and many instants (e.g. a dense --dt grid).
        if (args.has("--transpose")) {
            std::size_t wMs = dispW(time_label), wEv = show_events ? dispW("event") : 0;
            for (std::size_t j = 0; j < n; ++j) {
                wMs = std::max(wMs, dispW(hcells[j]));
                if (show_events) wEv = std::max(wEv, dispW(ecells[j]));
            }
            std::vector<std::size_t> wS(series.size());
            for (std::size_t r = 0; r < series.size(); ++r) {
                wS[r] = dispW(labels[r]);
                for (std::size_t j = 0; j < n; ++j) wS[r] = std::max(wS[r], dispW(cells[r][j]));
            }
            auto emitRow = [&](const std::string& ms, const std::string& ev,
                               const std::vector<std::string>& vals) {
                std::cout << padLeft(ms, wMs);
                if (show_events) std::cout << "  " << padLeft(ev, wEv);
                for (std::size_t r = 0; r < series.size(); ++r) std::cout << "  " << padLeft(vals[r], wS[r]);
                std::cout << '\n';
            };
            std::vector<std::string> head(series.size());
            for (std::size_t r = 0; r < series.size(); ++r) head[r] = labels[r];
            emitRow(time_label, "event", head);
            std::size_t total = wMs + (show_events ? 2 + wEv : 0);
            for (std::size_t r = 0; r < series.size(); ++r) total += 2 + wS[r];
            std::string rule;
            for (std::size_t i = 0; i < total; ++i) rule += "─";
            std::cout << rule << '\n';
            for (std::size_t j = 0; j < n; ++j) {
                std::vector<std::string> col(series.size());
                for (std::size_t r = 0; r < series.size(); ++r) col[r] = cells[r][j];
                emitRow(hcells[j], ecells[j], col);
            }
            return 0;
        }

        std::size_t labelW = std::max(dispW(time_label), show_events ? dispW("event") : 0);
        for (const std::string& l : labels) labelW = std::max(labelW, dispW(l));
        std::vector<std::size_t> colW(n);
        for (std::size_t j = 0; j < n; ++j) {
            colW[j] = std::max(dispW(hcells[j]), show_events ? dispW(ecells[j]) : 0);
            for (std::size_t r = 0; r < series.size(); ++r) colW[j] = std::max(colW[j], dispW(cells[r][j]));
        }

        auto printRow = [&](const std::string& label, const std::vector<std::string>& row) {
            std::cout << padRight(label, labelW);
            for (std::size_t j = 0; j < n; ++j) std::cout << "  " << padLeft(row[j], colW[j]);
            std::cout << '\n';
        };
        // Rule spanning label + columns.
        std::size_t total = labelW;
        for (std::size_t j = 0; j < n; ++j) total += 2 + colW[j];
        std::string rule;
        for (std::size_t i = 0; i < total; ++i) rule += "─";

        printRow(time_label, hcells);
        if (show_events) printRow("event", ecells);
        std::cout << rule << '\n';
        for (std::size_t r = 0; r < series.size(); ++r) printRow(labels[r], cells[r]);
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "table"), json);
    }
}

}  // namespace commands
