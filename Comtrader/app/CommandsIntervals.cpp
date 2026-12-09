#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iostream>
#include <optional>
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

// Where a signal flows and where it does not: the stretches where |x| goes
// over --above (a current through a breaker, a fault current), joined while
// the gaps are shorter than a cycle (a sinusoid dips under the level twice a
// cycle). Each stretch starts and ends at the zero crossing next to it (the
// instant a pole closes or clears), or where |x| passes half the level if
// that comes first (a current already flowing that jumps: an arc's flashover). Between stretches, the time it did not
// flow (a reclose's dead time). Default level: 5 % of the largest |x|.
// --as NAME keeps the result as a digital of the record (1 while it flows),
// which soe, table and plot then read with the recorded ones.
int intervals(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "intervals"), json);
    }
    try {
        const std::vector<std::string> refs =
            qualifiedList(*project, [&] {
                const std::vector<std::string> pos = args.positionals({"--above", "--as", "--freq"});
                std::string all;
                for (const std::string& p : pos) all += (all.empty() ? "" : ",") + p;
                return all;
            }());
        if (refs.empty())
            return cli::emit(cli::fail("usage: intervals REC.CH[,CH...] [--above LEVEL] [--as NAME]", "intervals"), json);
        const std::string as = args.value("--as", "");
        if (!as.empty() && refs.size() != 1)
            return cli::emit(cli::fail("--as names one channel's result: give one channel", "intervals"), json);

        Json out = Json::array();
        for (const std::string& ref : refs) {
            const ChannelRef cr = parseRef(*project, ref);
            const Json meta = metaFromStore(*project, cr.record);
            const store::Column col = store::readColumn(project->signalsDir() / cr.record, meta, cr.channel);
            const std::vector<double>& x = col.values;
            const double off = recordOffset(*project, cr.record);
            const double fs = col.sample_rate;
            const double f0 = fundamentalHz(args.value("--freq", ""), meta);
            const long cycle = std::max(1L, std::lround(fs / f0));
            double peak = 0.0;
            for (double v : x) peak = std::max(peak, std::abs(v));
            const double level = args.value("--above", "").empty() ? 0.05 * peak : std::stod(args.value("--above", ""));

            // the zero crossing between samples i and i+1, as a local time
            auto crossing = [&](long i) {
                const double a = x[i], b = x[i + 1];
                const double f = (a - b) != 0.0 ? a / (a - b) : 0.5;
                return col.start + (static_cast<double>(i) + std::clamp(f, 0.0, 1.0)) / fs;
            };
            const long n = static_cast<long>(x.size());
            std::vector<std::pair<double, double>> spans;
            long i = 0;
            while (i < n) {
                while (i < n && !(std::abs(x[i]) > level)) ++i;
                if (i >= n) break;
                long first = i, last = i;
                for (long j = i; j < n && j - last < cycle; ++j)
                    if (std::abs(x[j]) > level) last = j;
                // starts at whichever comes first going back: the zero crossing
                // (a pole closing) or the last sample under half the level (a
                // current already flowing that jumps: an arc that flashes over)
                double t0 = col.start + static_cast<double>(first) / fs;
                for (long j = first - 1; j >= 0 && first - j <= cycle / 2; --j) {
                    if ((x[j] <= 0) != (x[j + 1] <= 0)) { t0 = crossing(j); break; }
                    if (std::abs(x[j]) < 0.5 * level) { t0 = col.start + static_cast<double>(j) / fs; break; }
                }
                if (first == 0) t0 = col.start;  // flowing when the record starts
                double t1 = col.start + static_cast<double>(last) / fs;
                bool to_end = true;
                for (long j = last; j + 1 < n && j - last <= cycle / 2; ++j) {
                    to_end = false;
                    if ((x[j] <= 0) != (x[j + 1] <= 0)) { t1 = crossing(j); break; }
                    if (std::abs(x[j + 1]) < 0.5 * level) { t1 = col.start + static_cast<double>(j + 1) / fs; break; }
                }
                if (last + 1 >= n || to_end) t1 = col.start + static_cast<double>(n - 1) / fs;  // still flowing
                spans.emplace_back(t0, t1);
                i = last + 1;
            }

            Json o = Json::object();
            o.put("channel", qualify(cr.record, cr.channel));
            o.put("level", level);
            Json arr = Json::array();
            for (const auto& [a, b] : spans) {
                Json s = Json::array();
                s.push(Json(a + off));
                s.push(Json(b + off));
                arr.push(s);
            }
            o.put("intervals", arr);
            out.push(o);

            if (!json) {
                char b[200];
                std::snprintf(b, sizeof b, "%s above %.4g %s:\n", qualify(cr.record, cr.channel).c_str(), level,
                              col.unit.c_str());
                std::cout << b;
                const double rec_end = col.start + static_cast<double>(n - 1) / fs;
                for (std::size_t k = 0; k < spans.size(); ++k) {
                    const double a = spans[k].first, e = spans[k].second;
                    const bool from_start = a <= col.start, to_end = e >= rec_end;
                    if (k > 0) {
                        std::snprintf(b, sizeof b, "  %-8s %9.1f ms  for %7.1f ms\n", "off",
                                      (spans[k - 1].second + off) * 1e3, (a - spans[k - 1].second) * 1e3);
                        std::cout << b;
                    }
                    std::snprintf(b, sizeof b, "  %-8s %9.1f ms  to %9.1f ms  for %7.1f ms%s%s\n", "flows",
                                  (a + off) * 1e3, (e + off) * 1e3, (e - a) * 1e3,
                                  from_start ? "  (from the record's start)" : "",
                                  to_end ? "  (to the record's end)" : "");
                    std::cout << b;
                }
                if (spans.empty()) std::cout << "  never\n";
            }

            if (!as.empty()) {
                // a digital of the record, in its own time: 1 while it flows
                const fs::path dp = project->signalsDir() / cr.record / "derived_digital.json";
                Json d = fs::exists(dp) ? Json::parseObject(readFile(dp)) : Json::object();
                Json e = Json::object();
                const bool at_start = !spans.empty() && spans.front().first <= col.start;
                e.put("initial", at_start ? 1.0 : 0.0);
                Json tr = Json::array();
                const double rec_end = col.start + static_cast<double>(n - 1) / fs;
                for (const auto& [a, bnd] : spans) {
                    if (a > col.start) { Json t = Json::array(); t.push(Json(a)); t.push(Json(1.0)); tr.push(t); }
                    if (bnd < rec_end) { Json t = Json::array(); t.push(Json(bnd)); t.push(Json(0.0)); tr.push(t); }
                }
                e.put("transitions", tr);
                e.put("from", qualify(cr.record, cr.channel));
                e.put("level", level);
                d.put(as, e);
                writeFile(dp, d.dump());
                if (!json) std::cout << "  kept as the digital " << qualify(cr.record, as) << '\n';
            }
        }
        if (json) {
            Json r = cli::ok();
            r.put("channels", out);
            return cli::emit(r, true);
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "intervals"), json);
    }
}

}  // namespace commands
