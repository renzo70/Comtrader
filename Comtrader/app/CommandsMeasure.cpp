#include "app/Commands.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <complex>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "app/CommandArgs.hpp"
#include "app/Findings.hpp"
#include "app/Frequency.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "calc/Calc.hpp"
#include "measure/Measure.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using Complex = std::complex<double>;
using namespace cmdutil;

namespace {

constexpr double kPi = 3.14159265358979323846;

// Resolve window indices for a column from --window override or the selection.
void resolveRange(const Args& args, const Project& project, const store::Column& col,
                  std::size_t& i0, std::size_t& i1) {
    bool has = false;
    double ws = 0, we = 0;
    const std::string override = args.value("--window", "");
    if (!override.empty()) {
        const std::vector<std::string> parts = splitCsv(override);
        if (parts.size() >= 2) {
            has = true;
            ws = std::stod(parts[0]);
            we = std::stod(parts[1]);
        }
    } else {
        selectionWindow(project, has, ws, we);
    }
    rangeIndices(col, has, ws, we, i0, i1);
}

// Write a slow derived series as an .f64 column and return its meta entry,
// carrying its own time base (sample_rate/start) so readColumn reads it back
// on the right grid.
Json writeDerivedColumn(const fs::path& record_dir, const std::string& name,
                        const std::vector<double>& values, double start, double sample_rate,
                        const std::string& unit, const std::vector<std::string>& from,
                        const std::string& producer = "comtrader phasor --series") {
    fs::create_directories(record_dir);
    const std::string file = store::sanitizeFilename(name) + ".f64";
    std::ofstream out(record_dir / file, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) throw std::runtime_error("cannot write series: " + (record_dir / file).string());

    double mn = std::numeric_limits<double>::max(), mx = std::numeric_limits<double>::lowest();
    double sum = 0, amax = 0;
    std::size_t finite = 0;
    for (double v : values) {
        out.write(reinterpret_cast<const char*>(&v), sizeof(double));
        if (!std::isfinite(v)) continue;  // a gap: not part of the stats
        mn = std::min(mn, v);
        mx = std::max(mx, v);
        sum += v;
        amax = std::max(amax, std::abs(v));
        ++finite;
    }
    const std::size_t n = values.size();

    Json entry = Json::object();
    entry.put("file", file);
    entry.put("dtype", "<f8");
    entry.put("samples", static_cast<double>(n));
    entry.put("unit", unit);
    entry.put("sample_rate", sample_rate);
    entry.put("start", start);
    entry.put("producer", producer);
    if (!from.empty()) entry.put("derived_from", toArray(from));
    Json stats = Json::object();
    stats.put("min", finite ? mn : 0.0);
    stats.put("max", finite ? mx : 0.0);
    stats.put("mean", finite ? sum / static_cast<double>(finite) : 0.0);
    stats.put("abs_max", amax);
    entry.put("stats", stats);
    return entry;
}

// Frequency from the angle derivative: f(t) = f0 + (1/2π) dφ/dt, with φ the
// unwrapped phasor angle. Because the phasor is demodulated to the f0 frame, a
// pure-f0 signal gives a flat φ and f == f0 — no need to nail the window first.
// `mag` (peak) gates quality: where amplitude collapses, the angle is noise.
std::vector<double> frequencyFromAngle(const std::vector<Complex>& phasors, double f0,
                                       double dt, std::size_t& low_quality) {
    const std::size_t n = phasors.size();
    std::vector<double> freq(n, f0);
    low_quality = 0;
    if (n < 2 || dt <= 0) return freq;

    std::vector<double> phi(n);
    double offset = 0.0;
    phi[0] = std::arg(phasors[0]);
    for (std::size_t k = 1; k < n; ++k) {
        double d = std::arg(phasors[k]) - std::arg(phasors[k - 1]);
        while (d > kPi) d -= 2.0 * kPi;     // unwrap
        while (d < -kPi) d += 2.0 * kPi;
        offset += d;
        phi[k] = std::arg(phasors[0]) + offset;
    }
    for (std::size_t k = 0; k < n; ++k) {
        double dphi;
        if (k == 0) dphi = (phi[1] - phi[0]) / dt;
        else if (k == n - 1) dphi = (phi[n - 1] - phi[n - 2]) / dt;
        else dphi = (phi[k + 1] - phi[k - 1]) / (2.0 * dt);
        freq[k] = f0 + dphi / (2.0 * kPi);
    }

    // Median peak magnitude as a robust amplitude reference for the quality gate.
    std::vector<double> mags(n);
    for (std::size_t k = 0; k < n; ++k) mags[k] = std::abs(phasors[k]);
    std::vector<double> sorted = mags;
    std::sort(sorted.begin(), sorted.end());
    const double median = sorted[n / 2];
    for (std::size_t k = 0; k < n; ++k) {
        if (mags[k] < 0.2 * median) ++low_quality;
    }
    return freq;
}

int runPhasorSeries(const Args& args, Project& project) {
    const bool json = args.json();

    const std::string filter_arg = args.value("--filter", "cosine");
    if (filter_arg != "cosine" && filter_arg != "fourier" && filter_arg != "none") {
        return cli::emit(cli::fail("--filter must be cosine|fourier|none", "phasor"), json);
    }
    const measure::PhasorFilter filter =
        measure::phasorFilterFrom(filter_arg);

    if (!args.value("--harmonic", "").empty()) {
        return cli::emit(cli::fail("--harmonic is for one phasor, not for --series", "phasor"), json);
    }
    const std::string fm = args.value("--freq-method", "angle");
    if (fm == "zerocross") {
        return cli::emit(
            cli::fail("--freq-method zerocross not implemented; use angle (default)", "phasor"), json);
    }
    if (fm != "angle") {
        return cli::emit(cli::fail("--freq-method must be angle|zerocross", "phasor"), json);
    }

    const double stride_cyc = std::stod(args.value("--stride", "0.25"));
    const std::string prefix = args.value("--as", "P");
    const std::string abc = args.value("--abc", "");

    // Compute a sliding-phasor series for one channel ref, honoring the window.
    struct Series {
        measure::PhasorSeries ps;
        std::string unit;
        std::string record;
        std::string channel;
        store::Column base;
    };
    auto computeFor = [&](const std::string& ref, double& f0_out) -> Series {
        const ChannelRef cr = parseRef(project, ref);
        if (cr.record.empty()) throw std::runtime_error("no active record for: " + ref);
        const Json meta = metaFromStore(project, cr.record);
        const store::Column col = readColumnProj(project, cr.record, meta, cr.channel);
        const double f0 = frequencyFor(args.value("--freq", ""), project, cr.record, meta, {cr.channel}).hz;
        f0_out = f0;
        std::size_t i0 = 0, i1 = col.values.size();
        resolveRange(args, project, col, i0, i1);
        const std::size_t N = static_cast<std::size_t>(std::lround(col.sample_rate / f0));
        std::size_t stride = static_cast<std::size_t>(std::lround(stride_cyc * static_cast<double>(N)));
        if (stride == 0) stride = 1;
        Series s;
        s.ps = measure::phasorSeries(col.values, col.sample_rate, f0, col.start, i0, i1, filter, stride);
        s.unit = col.unit;
        s.record = cr.record;
        s.channel = cr.channel;
        s.base.sample_rate = col.sample_rate;     // (its time base, without its samples)
        s.base.start = col.start;
        return s;
    };

    // Accumulate written series into per-record meta + the selection, then persist once.
    std::map<std::string, Json> meta_by_record;
    std::map<std::string, std::vector<std::string>> written_by_record;  // record -> derived names
    auto store = [&](const std::string& record, const std::string& name,
                     const std::vector<double>& values, double start, double fs_out,
                     const std::string& unit, const std::vector<std::string>& from) {
        const fs::path record_dir = project.signalsDir() / record;
        if (meta_by_record.find(record) == meta_by_record.end()) {
            meta_by_record[record] = metaFromStore(project, record);
        }
        Json& meta = meta_by_record[record];
        Json derived = meta.contains("derived") ? *meta.getValue("derived") : Json::object();
        // stored in the record's own time: readers add the offset back
        derived.put(name, writeDerivedColumn(record_dir, name, values,
                                             start - recordOffset(project, record), fs_out, unit, from));
        meta.put("derived", derived);
        written_by_record[record].push_back(name);
    };

    Json summary = Json::object();
    try {
        if (!abc.empty()) {
            const std::vector<std::string> refs = qualifiedList(project, abc);
            if (refs.size() != 3) {
                return cli::emit(cli::fail("--abc needs exactly A,B,C", "phasor"), json);
            }
            double f0 = 50.0, f0b = 0, f0c = 0;
            const Series A = computeFor(refs[0], f0);
            const Series B = computeFor(refs[1], f0b);
            const Series C = computeFor(refs[2], f0c);
            // the three are added phasor for phasor: theirs must be at the same instants
            for (const Series* other : {&B, &C})
                requireAlike(metaFromStore(project, A.record), A.channel, A.base, metaFromStore(project, other->record),
                             other->channel, other->base, "the sequences' series");
            const std::size_t n =
                std::min({A.ps.re.size(), B.ps.re.size(), C.ps.re.size()});
            if (n == 0) {
                return cli::emit(cli::fail("window too short for a 1-cycle phasor", "phasor"), json);
            }
            const Complex a = std::polar(1.0, 2.0 * kPi / 3.0);
            std::vector<double> v1m(n), v2m(n), v0m(n), ang(n);
            std::vector<Complex> v1seq(n);
            for (std::size_t k = 0; k < n; ++k) {
                const Complex Va(A.ps.re[k], A.ps.im[k]);
                const Complex Vb(B.ps.re[k], B.ps.im[k]);
                const Complex Vc(C.ps.re[k], C.ps.im[k]);
                const Complex v0 = (Va + Vb + Vc) / 3.0;
                const Complex v1 = (Va + a * Vb + a * a * Vc) / 3.0;
                const Complex v2 = (Va + a * a * Vb + a * Vc) / 3.0;
                v1seq[k] = v1;
                v1m[k] = std::abs(v1) / std::sqrt(2.0);  // RMS
                v2m[k] = std::abs(v2) / std::sqrt(2.0);
                v0m[k] = std::abs(v0) / std::sqrt(2.0);
                ang[k] = std::arg(v1) * 180.0 / kPi;
            }
            const double dt = static_cast<double>(A.ps.stride) /
                              (static_cast<double>(A.ps.n_cycle) * f0);  // stride seconds
            std::size_t low = 0;
            const std::vector<double> freq = frequencyFromAngle(v1seq, f0, dt, low);
            const double t0 = A.ps.t.front();
            const double fs_out = 1.0 / dt;
            const std::vector<std::string> from = refs;

            store(A.record, prefix + "1m", v1m, t0, fs_out, A.unit, from);
            store(A.record, prefix + "2m", v2m, t0, fs_out, A.unit, from);
            store(A.record, prefix + "0m", v0m, t0, fs_out, A.unit, from);
            store(A.record, prefix + "ang", ang, t0, fs_out, "deg", from);
            store(A.record, prefix + "freq", freq, t0, fs_out, "Hz", from);

            summary.put("record", A.record);
            summary.put("points", static_cast<double>(n));
            summary.put("series", toArray({prefix + "1m", prefix + "2m", prefix + "0m",
                                           prefix + "ang", prefix + "freq"}));
            summary.put("freq_low_quality", static_cast<double>(low));
        } else {
            const std::vector<std::string> refs =
                args.positionals({"--filter", "--stride", "--as", "--freq", "--freq-method", "--window"});
            if (refs.empty()) {
                return cli::emit(
                    cli::fail("usage: phasor --series REC.CH... | --abc A,B,C [--filter] [--stride]",
                              "phasor"), json);
            }
            Json per = Json::array();
            std::vector<std::string> qrefs;
            for (const std::string& token : refs)
                for (const std::string& q : qualifiedList(project, token)) qrefs.push_back(q);
            for (const std::string& ref : qrefs) {
                double f0 = 50.0;
                const Series s = computeFor(ref, f0);
                const std::size_t n = s.ps.re.size();
                if (n == 0) {
                    return cli::emit(cli::fail("window too short for a 1-cycle phasor: " + ref, "phasor"), json);
                }
                const ChannelRef cr = parseRef(project, ref);
                std::vector<double> mag(n), ang(n);
                std::vector<Complex> ph(n);
                for (std::size_t k = 0; k < n; ++k) {
                    const Complex x(s.ps.re[k], s.ps.im[k]);
                    ph[k] = x;
                    mag[k] = std::abs(x) / std::sqrt(2.0);  // RMS
                    ang[k] = std::arg(x) * 180.0 / kPi;
                }
                const double dt = static_cast<double>(s.ps.stride) /
                                  (static_cast<double>(s.ps.n_cycle) * f0);
                std::size_t low = 0;
                const std::vector<double> freq = frequencyFromAngle(ph, f0, dt, low);
                const double t0 = s.ps.t.front();
                const double fs_out = 1.0 / dt;
                const std::vector<std::string> from = {qualify(cr.record, cr.channel)};

                store(cr.record, cr.channel + "_mag", mag, t0, fs_out, s.unit, from);
                store(cr.record, cr.channel + "_ang", ang, t0, fs_out, "deg", from);
                store(cr.record, cr.channel + "_freq", freq, t0, fs_out, "Hz", from);

                Json item = Json::object();
                item.put("subject", qualify(cr.record, cr.channel));
                item.put("points", static_cast<double>(n));
                item.put("freq_low_quality", static_cast<double>(low));
                per.push(item);
            }
            summary.put("channels", per);
        }

        // Persist meta + selection (track derived names) once.
        Json& session = project.session();
        Json selection = session.contains("selection") ? *session.getValue("selection") : Json::object();
        std::vector<std::string> derived_sel = selection.getStringArray("derived");
        for (const auto& [record, names] : written_by_record) {
            writeFile(project.signalsDir() / record / "meta.json", meta_by_record[record].dump());
            for (const std::string& name : names) {
                const std::string qualified = qualify(record, name);
                if (std::find(derived_sel.begin(), derived_sel.end(), qualified) == derived_sel.end()) {
                    derived_sel.push_back(qualified);
                }
            }
        }
        selection.put("derived", toArray(derived_sel));
        session.put("selection", selection);

        std::string history = "phasor --series";
        if (!abc.empty()) history += " --abc " + abc;
        project.appendHistory(history);
        project.save();

        Json response = summary;
        response.put("ok", true);
        if (json) return cli::emit(response, true);
        if (!abc.empty()) {
            std::cout << "phasor series " << summary.getString("record") << ": "
                      << summary.getDouble("points") << " points -> " << prefix
                      << "1m," << prefix << "2m," << prefix << "0m," << prefix << "ang,"
                      << prefix << "freq";
            const long low = static_cast<long>(summary.getDouble("freq_low_quality"));
            if (low > 0) std::cout << "  (" << prefix << "freq unreliable at " << low << " points: magnitude under 1/5 of its median)";
            std::cout << '\n';
        } else {
            for (const auto& item : summary.getValue("channels")->arrayItems()) {
                std::cout << item.getString("subject") << ": " << item.getDouble("points")
                          << " points -> _mag,_ang,_freq";
                const long low = static_cast<long>(item.getDouble("freq_low_quality"));
                if (low > 0) std::cout << "  (_freq unreliable at " << low << " points: magnitude under 1/5 of its median)";
                std::cout << '\n';
            }
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "phasor"), json);
    }
}

}  // namespace

// Numeric comparison between two records with a verdict -- the contract
// agreed with CTP docs/agent-workflow.md par.4 (2026-07-22): comparing IS
// a measurement. Per channel: scale (max |A|), max |A-B|, rms diff and
// where; verdict against --rtol/--atol; --save emits one finding per
// channel (kind "comparison") plus the overall verdict. Exit 0 pass,
// 1 fail -- CI and agents branch on it directly.
int compare(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "compare"), json);
    }
    try {
        const std::vector<std::string> recs =
            args.positionals({"--ch", "--window", "--rtol", "--atol"});
        if (recs.size() != 2) {
            return cli::emit(
                cli::fail("usage: compare RECA RECB [--ch A,B|all] [--window a,b] "
                          "[--rtol R] [--atol A] [--save]",
                          "compare"),
                json);
        }
        const std::string& ra = recs[0];
        const std::string& rb = recs[1];
        const double rtol = std::stod(args.value("--rtol", "1e-6"));
        const double atol = std::stod(args.value("--atol", "1e-12"));
        const bool save = args.has("--save");

        const Json meta_a = metaFromStore(*project, ra);
        const Json meta_b = metaFromStore(*project, rb);

        // channel set: --ch csv, or every channel MATERIALIZED in both. A
        // channel of a CTP run and one of an ATP .pl4 are the same when the
        // run's name of it in a .pl4 (its "pl4" nodes) is what the .pl4's
        // reader calls it (BAR_BA.v ~ V_BAR_BA, W1.i ~ I_B_DL).
        const Json* aa = meta_a.getValue("analog");
        const Json* ab = meta_b.getValue("analog");
        auto have = [](const Json* cat, const std::string& name) {
            const Json* e = cat != nullptr ? cat->getValue(name) : nullptr;
            return e != nullptr && !e->getString("file", "").empty();
        };
        auto inPl4 = [](const Json* cat, const std::string& name) -> std::string {
            const Json* e = cat != nullptr ? cat->getValue(name) : nullptr;
            if (e == nullptr) return "";
            const std::vector<std::string> n = e->getStringArray("pl4");
            if (n.empty() || n[0].empty()) return "";
            auto safe = [](std::string x) { for (char& c : x) if (c == ':' || c == ',' || c == ' ') c = '_'; return x; };
            const std::string to = n.size() > 1 ? n[1] : "", kind = e->getString("kind", "");
            const std::string other = to.empty() || to == "TERRA" ? "GND" : safe(to);
            if (kind == "node_voltage" && to.empty()) return "V_" + safe(n[0]);
            if (kind == "node_voltage" || kind == "branch_voltage") return "V_" + safe(n[0]) + "_" + other;
            if (kind == "branch_current") return "I_" + safe(n[0]) + "_" + other;
            return "";
        };
        // the other record's name of a channel of the first ("" when none)
        auto partner = [&](const std::string& ch) -> std::string {
            if (have(ab, ch)) return ch;
            if (const std::string p = inPl4(aa, ch); !p.empty() && have(ab, p)) return p;
            if (ab != nullptr)
                for (const auto& item : ab->objectItems())
                    if (inPl4(ab, item.first) == ch && have(ab, item.first)) return item.first;
            return "";
        };
        std::vector<std::string> chans = splitCsv(args.value("--ch", ""));
        std::map<std::string, std::string> as;   // a channel of the first -> the second's name of it
        if (chans.empty() || (chans.size() == 1 && chans[0] == "all")) {
            chans.clear();
            if (aa != nullptr && ab != nullptr) {
                for (const auto& [name, entry] : aa->objectItems()) {
                    if (entry.getString("file", "").empty()) continue;
                    if (const std::string p = partner(name); !p.empty()) {
                        chans.push_back(name);
                        as[name] = p;
                    }
                }
            }
        } else {
            for (const std::string& ch : chans)
                if (const std::string p = partner(ch); !p.empty()) as[ch] = p;
        }
        if (chans.empty()) {
            return cli::emit(cli::fail("no materialized channels common to " + ra + " and " + rb +
                                           " (select them first)",
                                       "compare"),
                             json);
        }

        Json channels = Json::object();
        bool all_pass = true;
        for (const std::string& ch : chans) {
            const std::string chb = as.count(ch) ? as[ch] : ch;
            const store::Column ca = readColumnProj(*project, ra, meta_a, ch);
            const store::Column cb = readColumnProj(*project, rb, meta_b, chb);
            // 1e-6, not 1e-9: a rate DERIVED from recorded times inherits
            // their storage precision, and a binary pl4 stores times as
            // float32 (~1.2e-7 relative), so the same run read from the
            // binary and the ASCII dialect legitimately reports 10000.0002
            // against 10000. At 1e-9 every such pair was refused, which is
            // exactly the comparison an ATP-vs-CTP study needs. Rates that
            // genuinely differ do so by orders of magnitude, and 1e-6 over
            // even 100k samples drifts by a tenth of a sample.
            if (ca.sample_rate > 0 && cb.sample_rate > 0 &&
                std::abs(ca.sample_rate - cb.sample_rate) > 1e-6 * ca.sample_rate) {
                return cli::emit(cli::fail("sample rates differ on " + ch +
                                               " (resample/derive first)",
                                           "compare"),
                                 json);
            }
            std::size_t a0 = 0, a1 = ca.values.size();
            std::size_t b0 = 0, b1 = cb.values.size();
            bool has_w = false;
            double ws = 0, we = 0;
            if (const std::string w = args.value("--window", ""); !w.empty()) {
                const std::vector<std::string> parts = splitCsv(w);
                if (parts.size() >= 2) { has_w = true; ws = std::stod(parts[0]); we = std::stod(parts[1]); }
            } else {
                selectionWindow(*project, has_w, ws, we);
            }
            if (ca.sample_rate > 0 && cb.sample_rate > 0) {
                // only the span the two records share in project time: a
                // window reaching past either one's ends would pair the
                // samples out of step
                const double s0 = std::max(ca.start, cb.start);
                const double s1 = std::min(ca.start + static_cast<double>(ca.values.size()) / ca.sample_rate,
                                           cb.start + static_cast<double>(cb.values.size()) / cb.sample_rate);
                if (!has_w) { ws = s0; we = s1; has_w = true; }
                ws = std::max(ws, s0);
                we = std::min(we, s1);
            }
            rangeIndices(ca, has_w, ws, we, a0, a1);
            rangeIndices(cb, has_w, ws, we, b0, b1);
            const std::size_t n = std::min(a1 - a0, b1 - b0);

            double scale = 0, maxd = 0, sum2 = 0;
            std::size_t at = 0;
            for (std::size_t k = 0; k < n; ++k) {
                const double va = ca.values[a0 + k];
                const double d = std::abs(va - cb.values[b0 + k]);
                scale = std::max(scale, std::abs(va));
                if (d > maxd) {
                    maxd = d;
                    at = k;
                }
                sum2 += d * d;
            }
            const bool pass = maxd <= atol + rtol * scale;
            all_pass = all_pass && pass;

            Json m = Json::object();
            m.put("samples", static_cast<double>(n));
            m.put("scale", scale);
            m.put("max_diff", maxd);
            m.put("rms_diff", n ? std::sqrt(sum2 / static_cast<double>(n)) : 0.0);
            m.put("argmax_t", ca.sample_rate > 0
                                  ? ca.start + static_cast<double>(a0 + at) / ca.sample_rate
                                  : 0.0);
            m.put("unit", ca.unit);
            m.put("verdict", pass ? "pass" : "fail");
            if (chb != ch) m.put("as", chb);
            channels.put(ch, m);

            if (save) {
                Json entry = Json::object();
                entry.put("kind", "comparison");
                entry.put("subject", ra + "~" + rb + "." + ch);
                entry.put("metrics", m);
                entry.put("rtol", rtol);
                entry.put("atol", atol);
                entry.put("source", "comtrader compare");
                findings::append(*project, entry);
            }
        }

        Json response = cli::ok();
        response.put("records", toArray(std::vector<std::string>{ra, rb}));
        response.put("rtol", rtol);
        response.put("atol", atol);
        response.put("verdict", all_pass ? "pass" : "fail");
        response.put("channels", channels);
        if (save) {
            Json entry = Json::object();
            entry.put("kind", "comparison");
            entry.put("subject", ra + "~" + rb);
            entry.put("verdict", all_pass ? "pass" : "fail");
            entry.put("rtol", rtol);
            entry.put("atol", atol);
            entry.put("source", "comtrader compare");
            findings::append(*project, entry);
        }
        if (json) {
            cli::emit(response, true);
            return all_pass ? 0 : 1;
        }
        for (const auto& [name, m] : channels.objectItems()) {
            const std::string other = m.getString("as", "");
            std::cout << name << (other.empty() ? "" : " ~ " + other) << ": scale=" << m.getDouble("scale")
                      << " max_diff=" << m.getDouble("max_diff")
                      << " rms=" << m.getDouble("rms_diff")
                      << " @t=" << m.getDouble("argmax_t") << ' '
                      << m.getString("verdict", "") << '\n';
        }
        std::cout << "compare: " << ra << " ~ " << rb << " -> "
                  << (all_pass ? "PASS" : "FAIL") << " (rtol " << rtol
                  << ", atol " << atol << ")\n";
        return all_pass ? 0 : 1;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "compare"), json);
    }
}

int stats(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "stats"), json);
    }
    try {
        const std::vector<std::string> refs = args.positionals({"--metric", "--window"});
        if (refs.empty()) {
            return cli::emit(cli::fail("usage: stats REC.CH... [--metric ...]", "stats"), json);
        }
        const std::vector<std::string> metrics = splitCsv(args.value("--metric", ""));
        const bool save = args.has("--save");

        std::map<std::string, Json> cache_meta_by_record;
        Json results = Json::object();
        for (const auto& [ref_rec, ref_ch] : expandRefs(*project, refs)) {
            const ChannelRef cr{ref_rec, ref_ch};
            const std::string ref = qualify(ref_rec, ref_ch);
            if (cr.record.empty()) {
                return cli::emit(cli::fail("no active record for: " + ref, "stats"), json);
            }
            if (cache_meta_by_record.find(cr.record) == cache_meta_by_record.end()) {
                cache_meta_by_record[cr.record] = metaFromStore(*project, cr.record);
            }
            const Json& meta = cache_meta_by_record[cr.record];
            const store::Column col = readColumnProj(*project, cr.record, meta, cr.channel);
            std::size_t i0 = 0, i1 = col.values.size();
            resolveRange(args, *project, col, i0, i1);

            Json m = measure::stats(col.values, col.sample_rate, col.start, metrics, i0, i1);
            m.put("unit", col.unit);
            results.put(qualify(cr.record, cr.channel), m);

            if (save) {
                Json entry = Json::object();
                entry.put("kind", "measurement");
                entry.put("subject", qualify(cr.record, cr.channel));
                entry.put("metrics", m);
                entry.put("source", "comtrader stats");
                findings::append(*project, entry);
            }
        }

        Json response = results;
        response.put("ok", true);
        if (json) {
            return cli::emit(response, true);
        }
        for (const auto& [name, m] : results.objectItems()) {
            std::cout << name << ':';
            for (const auto& [metric, value] : m.objectItems()) {
                if (metric == "unit") continue;
                std::cout << ' ' << metric << '=' << (value.isNumber() ? fmtMeasure(value.asDouble()) : value.dump());
            }
            std::cout << ' ' << m.getString("unit", "") << '\n';
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "stats"), json);
    }
}

// Apparent impedance of a loop, as a distance relay measures it, from the
// three voltages and the three currents: phase loops (ab, bc, ca) divide the
// voltage difference by the current difference, ground loops (ag, bg, cg)
// divide the phase voltage by Iphase + k0*IR (IR = Ia+Ib+Ic, k0 =
// (Z0-Z1)/(3 Z1), zero unless --k0 is given). Primary ohms; no value where the
// loop current is under 2 % of its largest. --at t gives one
// value; otherwise a series every --stride cycles, written as derived signals
// <P>_R, <P>_X (ohms), <P>_mag and <P>_ang, to plot over time or on the R-X
// plane (spec "x": {"column": "<P>_R"}).
//
// --mho ANG: instead of the ratio, the distance m that a mho element measures
// along the line angle ANG (degrees), polarized by the positive-sequence
// voltage with memory, the quantity an SEL relay compares with its reaches:
//   m = Re(V conj(Vp)) / Re(1/ANG * I conj(Vp)),
// V and I those of the loop, Vp the memory of V1 turned to the loop (V1mem for
// ag, a^2 V1mem for bg, (1-a^2) V1mem for ab, ...). The memory follows V1 with
// the time constant --memory (seconds, default 16 cycles). m > 0 is a fault in
// front, m < 0 one behind; the element of a zone picks up for 0 < m < reach.
// One series, <P> (default m<LOOP>: mAB, mAG). --secondary gives secondary
// ohms (the ratios of the channels in the cfg), the unit of relay settings.
int impedance(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "impedance"), json);
    }
    try {
        const std::string loop = args.value("--loop", "");
        static const std::map<std::string, std::pair<int, int>> kLoops = {
            {"ab", {0, 1}}, {"bc", {1, 2}}, {"ca", {2, 0}},
            {"ag", {0, -1}}, {"bg", {1, -1}}, {"cg", {2, -1}},
            {"0", {0, -2}}, {"1", {1, -2}}, {"2", {2, -2}}};
        const auto lit = kLoops.find(loop);
        if (lit == kLoops.end()) {
            return cli::emit(cli::fail("--loop must be ab, bc, ca, ag, bg, cg, or 1, 2, 0 (a sequence)", "impedance"), json);
        }
        const std::vector<std::string> vrefs = qualifiedList(*project, args.value("--v", ""));
        const std::vector<std::string> irefs = qualifiedList(*project, args.value("--i", ""));
        if (vrefs.size() != 3 || irefs.size() != 3) {
            return cli::emit(cli::fail("usage: impedance --loop ab --v REC.VA,VB,VC --i REC.IA,IB,IC "
                                       "[--k0 MAG,DEG | --z1 MAG,DEG --z0 MAG,DEG] [--parallel IN2 --k0m MAG,DEG | --z0m MAG,DEG] "
                                       "[--at t] [--filter cosine|fourier|none] "
                                       "[--mho ANG [--memory TAU]] [--secondary] [--stride cyc] [--as P]", "impedance"), json);
        }
        Complex k0(0.0, 0.0);
        if (const std::string k = args.value("--k0", ""); !k.empty()) {
            const std::vector<std::string> parts = splitCsv(k);
            k0 = std::polar(std::stod(parts.at(0)),
                            (parts.size() > 1 ? std::stod(parts[1]) : 0.0) * kPi / 180.0);
        } else if (const std::string z1s = args.value("--z1", ""), z0s = args.value("--z0", "");
                   !z1s.empty() && !z0s.empty()) {
            // k0 = (Z0 - Z1) / (3 Z1) from the line, as locate takes it (the
            // ratio is the same in primary and in secondary ohms)
            auto polarZ = [&](const std::string& v) {
                const std::vector<std::string> p = splitCsv(v);
                if (p.size() != 2) throw std::runtime_error("--z1/--z0 take MAG,DEG");
                return std::polar(std::stod(p[0]), std::stod(p[1]) * kPi / 180.0);
            };
            const Complex z1 = polarZ(z1s), z0 = polarZ(z0s);
            k0 = (z0 - z1) / (3.0 * z1);
            std::fprintf(stderr, "k0 = %.4f @ %.2f deg (from Z1, Z0)\n", std::abs(k0), std::arg(k0) * 180.0 / kPi);
        }
        // a line on the same towers: its residual current in a ground loop,
        // k0m = Z0m / (3 Z1) times it (measure/Fault.hpp, FaultOptions)
        Complex k0m(0.0, 0.0);
        const std::string par_arg = args.value("--parallel", "");
        const bool has_k0m = mutualFactor(args.value("--k0m", ""), args.value("--z0m", ""), args.value("--z1", ""), k0m);
        if (par_arg.empty() == has_k0m)
            return cli::emit(cli::fail("--parallel CHANNEL (the other line's residual current) and --k0m MAG,DEG "
                                       "(or --z0m with --z1) go together", "impedance"), json);
        const std::string filter_arg = args.value("--filter", "cosine");
        if (filter_arg != "cosine" && filter_arg != "fourier" && filter_arg != "none") {
            return cli::emit(cli::fail("--filter must be cosine|fourier|none", "impedance"), json);
        }
        const measure::PhasorFilter filter =
            measure::phasorFilterFrom(filter_arg);
        const std::string at = args.value("--at", "");
        const std::string mho_arg = args.value("--mho", "");
        const bool mho = !mho_arg.empty();
        const double mho_ang = mho ? std::stod(mho_arg) * kPi / 180.0 : 0.0;
        const bool secondary = args.has("--secondary");
        const double stride_cyc = std::stod(args.value("--stride", "0.25"));

        // the six phasor series, on one grid, in volts and amperes (peak)
        std::string record;
        double f0 = 0.0;
        Frequency freq;
        std::vector<std::vector<Complex>> ph(6);
        std::vector<double> times;
        double dt = 0.0;
        std::vector<std::string> from;
        std::string first_name;
        store::Column first_base;           // the time base of the first of the six
        double vratio = 1.0, iratio = 1.0;  // primary/secondary of the channels
        for (int k = 0; k < 6; ++k) {
            const ChannelRef cr = parseRef(*project, k < 3 ? vrefs[k] : irefs[k - 3]);
            if (record.empty()) record = cr.record;
            if (cr.record != record) throw std::runtime_error("the six channels must be of one record");
            const Json meta = metaFromStore(*project, cr.record);
            const store::Column col = readColumnProj(*project, cr.record, meta, cr.channel);
            if (k == 0) {
                std::vector<std::string> six;
                for (int q = 0; q < 6; ++q) {
                    const ChannelRef r = parseRef(*project, q < 3 ? vrefs[q] : irefs[q - 3]);
                    if (r.record == record) six.push_back(r.channel);
                }
                freq = frequencyFor(args.value("--freq", ""), *project, record, meta, six);
                f0 = freq.hz;
            }
            std::size_t i0 = 0, i1 = col.values.size();
            resolveRange(args, *project, col, i0, i1);
            const std::size_t N = static_cast<std::size_t>(std::lround(col.sample_rate / f0));
            std::size_t stride = at.empty()
                ? static_cast<std::size_t>(std::lround(stride_cyc * static_cast<double>(N))) : 1;
            if (stride == 0) stride = 1;
            const measure::PhasorSeries ps =
                measure::phasorSeries(col.values, col.sample_rate, f0, col.start, i0, i1, filter, stride);
            const double scale = unitPrefix(col.unit);
            if (const Json* ch = analogEntry(meta, cr.channel)) {
                if (const Json* ct = ch->getValue("comtrade")) {
                    const double pr = ct->getDouble("primary", 1.0), se = ct->getDouble("secondary", 1.0);
                    if (pr > 0 && se > 0) (k < 3 ? vratio : iratio) = pr / se;
                }
            }
            for (std::size_t j = 0; j < ps.re.size(); ++j) ph[k].emplace_back(ps.re[j] * scale, ps.im[j] * scale);
            // the six are combined phasor for phasor: theirs must be at the same instants
            if (k == 0) {
                first_name = cr.channel;
                first_base.sample_rate = col.sample_rate;
                first_base.start = col.start;
            } else {
                requireAlike(meta, first_name, first_base, meta, cr.channel, col, "an impedance");
            }
            if (k == 0) {
                times = ps.t;
                dt = static_cast<double>(ps.stride) / (static_cast<double>(ps.n_cycle) * f0);
            }
            from.push_back(qualify(cr.record, cr.channel));
        }
        // the parallel line's residual, on the grid of the six, in amperes
        std::vector<Complex> par;
        std::string par_name;
        if (has_k0m) {
            const ChannelRef pr = parallelRef(*project, par_arg);
            if (pr.record != record) throw std::runtime_error("--parallel: " + par_arg + " is not of " + record);
            const Json meta = metaFromStore(*project, record);
            const store::Column col = readColumnProj(*project, record, meta, pr.channel);
            std::size_t i0 = 0, i1 = col.values.size();
            resolveRange(args, *project, col, i0, i1);
            const std::size_t N = static_cast<std::size_t>(std::lround(col.sample_rate / f0));
            std::size_t stride = at.empty()
                ? static_cast<std::size_t>(std::lround(stride_cyc * static_cast<double>(N))) : 1;
            if (stride == 0) stride = 1;
            const measure::PhasorSeries ps =
                measure::phasorSeries(col.values, col.sample_rate, f0, col.start, i0, i1, filter, stride);
            if (ps.t.size() != times.size() || (!times.empty() && std::abs(ps.t.front() - times.front()) > 0.5 * dt))
                throw std::runtime_error("--parallel: " + pr.channel + " is not on the time base of the currents");
            const double scale = unitPrefix(col.unit);
            for (std::size_t j = 0; j < ps.re.size(); ++j) par.emplace_back(ps.re[j] * scale, ps.im[j] * scale);
            par_name = pr.channel;
            std::fprintf(stderr, "k0m = %.4f @ %.2f deg, with the residual %s of the parallel line\n", std::abs(k0m),
                         std::arg(k0m) * 180.0 / kPi, par_name.c_str());
        }
        std::size_t n = times.size();
        for (const auto& p : ph) n = std::min(n, p.size());
        if (has_k0m) n = std::min(n, par.size());
        if (n == 0) return cli::emit(cli::fail("window too short for a 1-cycle phasor", "impedance"), json);

        const auto [p, q] = lit->second;
        if (has_k0m && q != -1)
            return cli::emit(cli::fail("--parallel is for a phase to ground (ag, bg, cg): the other line's zero sequence "
                                       "is in no other loop", "impedance"), json);
        if (q == -2 && !args.value("--mho", "").empty())
            return cli::emit(cli::fail("--mho is for the loops of a phase (ab, ag, ...), not a sequence", "impedance"), json);
        const double zscale = secondary ? iratio / vratio : 1.0;  // primary -> secondary ohms
        const Complex a = std::polar(1.0, 2.0 * kPi / 3.0);
        // the memory of V1, and its turn to this loop
        std::vector<Complex> vpol(n);
        if (mho) {
            const double tau = args.has("--memory") ? std::stod(args.value("--memory", "0"))
                                                    : 16.0 / f0;
            const double alpha = tau > 0 ? 1.0 - std::exp(-dt / tau) : 1.0;
            const Complex turn[3] = {Complex(1.0, 0.0), a * a, a};  // a, b, c
            Complex mem;
            for (std::size_t j = 0; j < n; ++j) {
                const Complex v1 = (ph[0][j] + a * ph[1][j] + a * a * ph[2][j]) / 3.0;
                mem = j == 0 ? v1 : mem + alpha * (v1 - mem);
                vpol[j] = q >= 0 ? mem * (turn[p] - turn[q]) : mem * turn[p];
            }
        }
        std::vector<Complex> z(n);
        std::vector<Complex> iloop(n);
        double imax = 0.0;
        for (std::size_t j = 0; j < n; ++j) {
            Complex v, i;
            if (q == -2) {
                // a sequence: V0, V1 or V2 over I0, I1 or I2 (the k of 1, a^k, a^2k)
                const Complex rot[3] = {Complex(1.0, 0.0), a, a * a};
                const int k = p;  // 0, 1, 2
                const Complex w1 = rot[(k * 1) % 3], w2 = rot[(k * 2) % 3];
                v = (ph[0][j] + w1 * ph[1][j] + w2 * ph[2][j]) / 3.0;
                i = (ph[3][j] + w1 * ph[4][j] + w2 * ph[5][j]) / 3.0;
            } else if (q >= 0) {
                v = ph[p][j] - ph[q][j];
                i = ph[3 + p][j] - ph[3 + q][j];
            } else {
                v = ph[p][j];
                i = ph[3 + p][j] + k0 * (ph[3][j] + ph[4][j] + ph[5][j]);
                if (has_k0m) i += k0m * par[j];
            }
            if (mho) {
                // m along the line angle; kept as a real number in z
                const Complex c = std::conj(vpol[j]);
                z[j] = Complex((v * c).real() / (std::polar(1.0, mho_ang) * i * c).real() * zscale, 0.0);
            } else {
                z[j] = v / i * zscale;
            }
            iloop[j] = i;
            imax = std::max(imax, std::abs(i));
        }
        // where the loop current is under 2 % of its largest (a breaker open),
        // the ratio measures nothing: no value there, a gap in a plot
        for (std::size_t j = 0; j < n; ++j)
            if (!(std::abs(iloop[j]) >= 0.02 * imax)) z[j] = Complex(std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN());

        if (!at.empty()) {
            const double t = std::stod(at);
            std::size_t best = 0;
            for (std::size_t j = 1; j < n; ++j)
                if (std::abs(times[j] - t) < std::abs(times[best] - t)) best = j;
            if (n == 0 || std::abs(times[best] - t) > 1.0 / f0) {
                char b[160];
                std::snprintf(b, sizeof b, "--at %g s: the loop has no phasor there (it has from %g to %g s)", t,
                              n ? times.front() : 0.0, n ? times.back() : 0.0);
                throw std::runtime_error(b);
            }
            const Complex zz = z[best];
            if (std::isnan(zz.real()))
                throw std::runtime_error("--at " + at + " s: no impedance there: the loop's current is under 2 % of "
                                         "its largest (a pole open), or samples are missing in the cycle");
            if (mho) {
                Json r = cli::ok();
                r.put("record", record); r.put("loop", loop); r.put("t", times[best]);
                r.put("m", zz.real());
                freq.put(r);
                if (json) return cli::emit(r, true);
                char b[160];
                std::snprintf(b, sizeof b, "%s m%s: %.4g ohm%s (t=%g)\n", record.c_str(), loop.c_str(),
                              zz.real(), secondary ? " secondary" : "", times[best]);
                std::cout << b;
                return 0;
            }
            Json r = cli::ok();
            r.put("record", record);
            r.put("loop", loop);
            r.put("t", times[best]);
            r.put("r", zz.real());
            r.put("x", zz.imag());
            r.put("mag", std::abs(zz));
            r.put("ang", std::arg(zz) * 180.0 / kPi);
            freq.put(r);
            if (json) return cli::emit(r, true);
            char b[160];
            std::snprintf(b, sizeof b, "%s Z%s: %.4g %+.4gj ohm = %.4g ohm @ %.4g deg (t=%g)\n",
                          record.c_str(), loop.c_str(), zz.real(), zz.imag(), std::abs(zz),
                          std::arg(zz) * 180.0 / kPi, times[best]);
            std::cout << b;
            return 0;
        }

        std::string upper = loop;
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        const std::string prefix = args.value("--as", mho ? "m" + upper : "Z" + loop);
        std::vector<std::string> names;
        if (mho) names = {prefix};
        else names = {prefix + "_R", prefix + "_X", prefix + "_mag", prefix + "_ang"};
        std::vector<double> R(n), X(n), M(n), A(n);
        for (std::size_t j = 0; j < n; ++j) {
            R[j] = z[j].real(); X[j] = z[j].imag();
            M[j] = std::abs(z[j]); A[j] = std::arg(z[j]) * 180.0 / kPi;
        }
        const fs::path record_dir = project->signalsDir() / record;
        Json meta = metaFromStore(*project, record);
        Json derived = meta.contains("derived") ? *meta.getValue("derived") : Json::object();
        const std::string producer = "comtrader impedance --loop " + loop + (mho ? " --mho " + mho_arg : "");
        const double t0 = times.front() - recordOffset(*project, record), fs_out = 1.0 / dt;  // own time
        if (mho) {
            derived.put(prefix, writeDerivedColumn(record_dir, prefix, R, t0, fs_out, "ohm", from, producer));
        } else {
            derived.put(prefix + "_R", writeDerivedColumn(record_dir, prefix + "_R", R, t0, fs_out, "ohm", from, producer));
            derived.put(prefix + "_X", writeDerivedColumn(record_dir, prefix + "_X", X, t0, fs_out, "ohm", from, producer));
            derived.put(prefix + "_mag", writeDerivedColumn(record_dir, prefix + "_mag", M, t0, fs_out, "ohm", from, producer));
            derived.put(prefix + "_ang", writeDerivedColumn(record_dir, prefix + "_ang", A, t0, fs_out, "deg", from, producer));
        }
        meta.put("derived", derived);
        writeFile(record_dir / "meta.json", meta.dump());

        Json& session = project->session();
        Json selection = session.contains("selection") ? *session.getValue("selection") : Json::object();
        std::vector<std::string> derived_sel = selection.getStringArray("derived");
        for (const std::string& nm : names) {
            const std::string qn = qualify(record, nm);
            if (std::find(derived_sel.begin(), derived_sel.end(), qn) == derived_sel.end()) derived_sel.push_back(qn);
        }
        selection.put("derived", toArray(derived_sel));
        session.put("selection", selection);
        project->appendHistory("impedance --loop " + loop + (mho ? " --mho " + mho_arg : "") +
                               (secondary ? " --secondary" : "") + " --v " + args.value("--v", "") +
                               " --i " + args.value("--i", ""));
        project->save();

        Json r = cli::ok();
        r.put("record", record);
        r.put("loop", loop);
        r.put("points", static_cast<double>(n));
        r.put("series", toArray(names));
        freq.put(r);
        if (json) return cli::emit(r, true);
        std::cout << "impedance " << record << (mho ? " m" : " Z") << loop << ": " << n << " points -> ";
        for (std::size_t k = 0; k < names.size(); ++k) std::cout << (k ? "," : "") << names[k];
        std::cout << (mho ? " (ohm" : " (ohm, deg") << (secondary ? ", secondary)\n" : ")\n");
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "impedance"), json);
    }
}

int phasor(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "phasor"), json);
    }
    if (args.has("--series")) {
        return runPhasorSeries(args, *project);
    }
    try {
        const std::vector<std::string> refs = args.positionals({"--at", "--freq", "--harmonic", "--window"});
        const int h = harmonicOrder(args.value("--harmonic", ""));
        if (refs.empty()) {
            return cli::emit(cli::fail("usage: phasor REC.CH... [--freq f0] [--harmonic h] [--at t]", "phasor"), json);
        }
        const bool save = args.has("--save");
        const std::string at = args.value("--at", "");
        const std::string freq_arg = args.value("--freq", "");

        std::map<std::string, Json> cache;
        Json results = Json::object();
        for (const auto& [ref_rec, ref_ch] : expandRefs(*project, refs)) {
            const ChannelRef cr{ref_rec, ref_ch};
            const std::string ref = qualify(ref_rec, ref_ch);
            if (cache.find(cr.record) == cache.end()) {
                cache[cr.record] = metaFromStore(*project, cr.record);
            }
            const Json& meta = cache[cr.record];
            const store::Column col = readColumnProj(*project, cr.record, meta, cr.channel);

            const Frequency freq = frequencyFor(freq_arg, *project, cr.record, meta, {cr.channel});
            const double f0 = freq.hz;
            std::size_t i0 = 0, i1 = col.values.size();
            resolveRange(args, *project, col, i0, i1);
            if (!at.empty()) cycleAt(col, at, f0, i0, i1);

            const measure::PhasorResult ph =
                h == 1 ? measure::phasor(col.values, col.sample_rate, f0, i0, i1)
                       : measure::harmonic(col.values, col.sample_rate, f0, h,
                                           at.empty() ? i0 : 0, i1, at.empty() ? 0 : 1);
            Json m = Json::object();
            m.put("rms", ph.rms);
            m.put("angle_deg", ph.angle_deg);
            m.put("frequency", ph.frequency);
            freq.put(m);
            m.put("unit", col.unit);
            // of one cycle (--at), how much of it is not a sine
            if (h == 1 && !at.empty()) {
                const double res = measure::sineResidual(col.values, col.sample_rate, f0, i0, i1);
                if (!std::isnan(res)) m.put("residual_pct", 100.0 * res);
            }
            results.put(qualify(cr.record, cr.channel), m);

            if (save) {
                Json entry = Json::object();
                entry.put("kind", "measurement");
                entry.put("subject", qualify(cr.record, cr.channel));
                entry.put("metric", "phasor");
                entry.put("value", m);
                entry.put("source", "comtrader phasor");
                findings::append(*project, entry);
            }
        }

        Json response = results;
        response.put("ok", true);
        if (json) {
            return cli::emit(response, true);
        }
        for (const auto& [name, m] : results.objectItems()) {
            std::cout << name << ": " << fmtMeasure(m.getDouble("rms")) << " " << m.getString("unit")
                      << " @ " << fmtDeg(m.getDouble("angle_deg")) << " deg (f=" << fmtMeasure(m.getDouble("frequency"));
            if (const std::string on = m.getString("frequency_measured_on", ""); !on.empty())
                std::cout << ", measured on " << (name.size() > on.size() && name.compare(name.size() - on.size(), on.size(), on) == 0 ? "it" : on);
            std::cout << ")\n";
            if (const double res = m.getDouble("residual_pct", 0.0) / 100.0; res > kNotSine)
                for (const std::string& l : wrapped("  ", "  ", notSine(res))) std::cout << l << '\n';
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "phasor"), json);
    }
}

int note(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "note"), json);
    }
    const std::vector<std::string> pos = args.positionals({"--refs", "--source"});
    if (pos.empty()) {
        return cli::emit(cli::fail("usage: note \"text\" [--refs f2,f3]", "note"), json);
    }
    try {
        Json entry = Json::object();
        entry.put("kind", "conclusion");
        entry.put("value", pos.front());
        const std::vector<std::string> refs = splitCsv(args.value("--refs", ""));
        if (!refs.empty()) entry.put("refs", toArray(refs));
        entry.put("source", args.value("--source", "user"));
        const std::string id = findings::append(*project, entry);

        Json response = cli::ok();
        response.put("id", id);
        if (json) {
            return cli::emit(response, true);
        }
        std::cout << "recorded " << id << '\n';
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "note"), json);
    }
}

// ---- calc: a calculation the program was built with (calc/Calc.hpp), over
// channels of a record: its outputs at an instant, or kept as signals.
int calc(const Args& args) {
    const bool json = args.json();
    auto valid = [](const std::string& s) {
        if (s.empty() || !(s[0] >= 'a' && s[0] <= 'z')) return false;
        for (char ch : s)
            if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
        return true;
    };
    // what is wrong with the calculations built in, one line each
    auto problems = [&]() {
        std::vector<std::string> bad;
        std::string before;
        for (const comtrader::Entry& e : comtrader::registry()) {
            const comtrader::Info& i = e.info;
            if (!valid(i.name)) bad.push_back("'" + i.name + "': a name is lower-case letters, digits and _, a letter first");
            if (i.name == before) bad.push_back(i.name + ": two calculations of that name");
            if (cmdargs::of(i.name) != nullptr) bad.push_back(i.name + ": comtrader has a command of that name");
            if (i.inputs.empty()) bad.push_back(i.name + ": it takes no input");
            if (i.outputs.empty()) bad.push_back(i.name + ": it gives no output");
            for (std::size_t k = 0; k < i.outputs.size(); ++k) {
                if (!valid(i.outputs[k].name)) bad.push_back(i.name + ": output '" + i.outputs[k].name + "': lower-case letters, digits and _");
                for (std::size_t q = 0; q < k; ++q)
                    if (i.outputs[q].name == i.outputs[k].name) bad.push_back(i.name + ": two outputs named " + i.outputs[k].name);
            }
            before = i.name;
        }
        return bad;
    };
    if (args.has("--check")) {
        const std::vector<std::string> bad = problems();
        if (json) {
            Json r = Json::object();
            r.put("ok", bad.empty());
            r.put("calculations", static_cast<double>(comtrader::registry().size()));
            r.put("problems", toArray(bad));
            cli::emit(r, true);
        } else {
            for (const std::string& b : bad) std::cerr << "calc: " << b << "\n";
            if (bad.empty()) {
                std::cout << "calculations built in:";
                for (const comtrader::Entry& e : comtrader::registry()) std::cout << " " << e.info.name;
                std::cout << (comtrader::registry().empty() ? " none\n" : "\n");
            }
        }
        return bad.empty() ? 0 : 1;
    }
    if (args.has("--list")) {
        Json list = Json::array();
        for (const comtrader::Entry& e : comtrader::registry()) {
            Json c = Json::object();
            c.put("name", e.info.name);
            c.put("about", e.info.about);
            c.put("inputs", toArray(e.info.inputs));
            Json outs = Json::array();
            for (const comtrader::Output& o : e.info.outputs) {
                Json j = Json::object();
                j.put("name", o.name);
                j.put("unit", o.unit);
                outs.push(j);
            }
            c.put("outputs", outs);
            list.push(c);
        }
        if (json) {
            Json r = Json::object();
            r.put("ok", true);
            r.put("calculations", list);
            return cli::emit(r, true);
        }
        if (comtrader::registry().empty()) std::cout << "no calculation was built into this comtrader (calcs/, Comtrader/calc/Calc.hpp)\n";
        for (const comtrader::Entry& e : comtrader::registry()) {
            std::cout << e.info.name << " ";
            for (std::size_t k = 0; k < e.info.inputs.size(); ++k) std::cout << (k ? "," : "") << e.info.inputs[k];
            std::cout << " -> ";
            for (std::size_t k = 0; k < e.info.outputs.size(); ++k)
                std::cout << (k ? ", " : "") << e.info.outputs[k].name << (e.info.outputs[k].unit.empty() ? "" : " (" + e.info.outputs[k].unit + ")");
            std::cout << "\n    " << e.info.about << "\n";
        }
        return 0;
    }

    std::optional<Project> project = Project::discover();
    if (!project) return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "calc"), json);
    try {
        std::vector<std::string> pos = args.positionals({"--at", "--as", "--freq"});
        if (pos.empty()) return cli::emit(cli::fail("usage: calc NAME REC.CH,... [--at T | --series [--as P]] [--freq F0] | --list", "calc"), json);
        const std::string name = pos.front();
        pos.erase(pos.begin());
        const comtrader::Entry* entry = comtrader::find(name);
        if (entry == nullptr) {
            std::string have;
            for (const comtrader::Entry& e : comtrader::registry()) have += (have.empty() ? "" : ", ") + e.info.name;
            return cli::emit(cli::fail("no calculation '" + name + "' was built into this comtrader" + (have.empty() ? "" : " (it has: " + have + ")"), "calc"), json);
        }
        const comtrader::Info& info = entry->info;
        const std::vector<std::pair<std::string, std::string>> refs = expandRefs(*project, pos);
        if (refs.size() != info.inputs.size()) {
            std::string want;
            for (const std::string& i : info.inputs) want += (want.empty() ? "" : ",") + i;
            return cli::emit(cli::fail(name + " takes " + std::to_string(info.inputs.size()) + " channels (" + want + "), and " +
                                       std::to_string(refs.size()) + " were given", "calc"), json);
        }
        const std::string record = refs.front().first;
        const Json meta = metaFromStore(*project, record);
        std::vector<store::Column> cols;
        std::vector<std::string> channels, from;
        for (const auto& [rec, ch] : refs) {
            if (rec != record) throw std::runtime_error("the channels of a calculation are of one record: " + qualify(rec, ch) + " is not of " + record);
            cols.push_back(readColumnProj(*project, record, meta, ch));
            const store::Column& c = cols.back(), &first = cols.front();
            if (c.values.size() != first.values.size() || c.sample_rate != first.sample_rate || c.start != first.start)
                throw std::runtime_error(ch + " and " + refs.front().second + " are not sampled alike: a calculation takes its channels sample for sample");
            channels.push_back(ch);
            from.push_back(qualify(rec, ch));
        }
        const std::size_t n = cols.front().values.size();
        const double rate = cols.front().sample_rate, start = cols.front().start;
        if (n == 0 || !(rate > 0)) throw std::runtime_error("the channels hold no samples");

        // the frequency of the place, when there is one to know
        comtrader::Setup setup;
        setup.rate = rate;
        std::string no_frequency;
        try {
            setup.f0 = frequencyFor(args.value("--freq", ""), *project, record, meta, channels).hz;
            setup.cycle = static_cast<std::size_t>(std::lround(rate / setup.f0));
        } catch (const std::exception& ex) {
            if (!args.value("--freq", "").empty()) throw;
            no_frequency = ex.what();
        }

        const bool series = args.has("--series");
        const std::string at = args.value("--at", "");
        if (series && !at.empty()) throw std::runtime_error("--at gives the outputs at an instant, --series keeps them along the record: one or the other");
        std::size_t last = n - 1;
        if (!at.empty()) {
            char* end = nullptr;
            const double t = std::strtod(at.c_str(), &end);
            if (end == at.c_str() || *end != '\0' || !std::isfinite(t)) throw std::runtime_error("--at takes seconds: " + at);
            const double i = std::round((t - start) * rate);
            if (i < 0 || i > static_cast<double>(n - 1)) {
                char b[120];
                std::snprintf(b, sizeof b, "--at %g s is outside the record: it runs from %g to %g s", t, start, start + static_cast<double>(n - 1) / rate);
                throw std::runtime_error(b);
            }
            last = static_cast<std::size_t>(i);
        }

        const std::size_t n_out = info.outputs.size();
        std::vector<std::vector<double>> kept(series ? n_out : 0, std::vector<double>(series ? n : 0));
        std::vector<double> in(cols.size()), out(n_out);
        const std::unique_ptr<comtrader::Calc> run = entry->make();
        run->start(setup);
        for (std::size_t i = 0; i <= last; ++i) {
            for (std::size_t k = 0; k < cols.size(); ++k) in[k] = cols[k].values[i];
            std::fill(out.begin(), out.end(), comtrader::none);
            run->step(in.data(), out.data());
            if (series) for (std::size_t k = 0; k < n_out; ++k) kept[k][i] = out[k];
        }

        Json response = Json::object();
        response.put("ok", true);
        response.put("calc", name);
        response.put("record", record);
        response.put("inputs", toArray(from));
        if (setup.f0 > 0) response.put("frequency", setup.f0);
        std::string given;
        for (const std::string& ch : channels) given += (given.empty() ? "" : ",") + ch;

        if (!series) {
            const double t = start + static_cast<double>(last) / rate;
            response.put("t", t);
            Json outs = Json::object();
            for (std::size_t k = 0; k < n_out; ++k) {
                Json o = Json::object();
                if (std::isfinite(out[k])) o.put("value", out[k]); else o.put("value", Json());
                o.put("unit", info.outputs[k].unit);
                outs.put(info.outputs[k].name, o);
            }
            response.put("outputs", outs);
            if (json) return cli::emit(response, true);
            std::cout << name << " " << record << "." << given << " at " << fmtMeasure(t) << " s";
            if (setup.f0 > 0) std::cout << " (f=" << fmtMeasure(setup.f0) << ")";
            std::cout << "\n";
            bool any = false;
            for (std::size_t k = 0; k < n_out; ++k) {
                any = any || std::isfinite(out[k]);
                std::cout << "  " << info.outputs[k].name << ": " << (std::isfinite(out[k]) ? fmtMeasure(out[k]) : std::string("none"))
                          << (std::isfinite(out[k]) && !info.outputs[k].unit.empty() ? " " + info.outputs[k].unit : "") << "\n";
            }
            if (!any && !no_frequency.empty()) std::cout << "  (" << no_frequency << ")\n";
            return 0;
        }

        // --series: each output a signal of the record, on its channels' samples
        const std::string prefix = args.value("--as", name);
        const fs::path record_dir = project->signalsDir() / record;
        Json meta_out = meta;
        Json derived = meta_out.contains("derived") ? *meta_out.getValue("derived") : Json::object();
        std::vector<std::string> names;
        for (std::size_t k = 0; k < n_out; ++k) {
            const std::string signal = n_out == 1 ? prefix : prefix + "_" + info.outputs[k].name;
            derived.put(signal, writeDerivedColumn(record_dir, signal, kept[k], start - recordOffset(*project, record), rate,
                                                   info.outputs[k].unit, from, "comtrader calc " + name));
            names.push_back(signal);
        }
        meta_out.put("derived", derived);
        writeFile(record_dir / "meta.json", meta_out.dump());
        Json& session = project->session();
        Json selection = session.contains("selection") ? *session.getValue("selection") : Json::object();
        std::vector<std::string> derived_sel = selection.getStringArray("derived");
        for (const std::string& signal : names)
            if (std::find(derived_sel.begin(), derived_sel.end(), qualify(record, signal)) == derived_sel.end()) derived_sel.push_back(qualify(record, signal));
        selection.put("derived", toArray(derived_sel));
        session.put("selection", selection);
        project->appendHistory("calc " + name + " " + record + "." + given + " --series");
        project->save();

        response.put("points", static_cast<double>(n));
        response.put("series", toArray(names));
        if (json) return cli::emit(response, true);
        std::cout << "calc " << name << " " << record << ": " << n << " points -> ";
        for (std::size_t k = 0; k < names.size(); ++k) std::cout << (k ? "," : "") << names[k];
        std::cout << "\n";
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "calc"), json);
    }
}

}  // namespace commands
