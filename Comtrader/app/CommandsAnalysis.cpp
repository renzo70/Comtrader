#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <complex>
#include <exception>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "app/Findings.hpp"
#include "app/Frequency.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "measure/Measure.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using Complex = std::complex<double>;
using namespace cmdutil;

namespace {

constexpr double kPi = 3.14159265358979323846;

std::pair<std::size_t, std::size_t> rangeFor(const Args& args, const Project& project,
                                             const store::Column& col, double f0) {
    bool has = false;
    double ws = 0, we = 0;
    const std::string override = args.value("--window", "");
    if (!override.empty()) {
        const std::vector<std::string> p = splitCsv(override);
        if (p.size() >= 2) { has = true; ws = std::stod(p[0]); we = std::stod(p[1]); }
    } else {
        selectionWindow(project, has, ws, we);
    }
    std::size_t i0 = 0, i1 = col.values.size();
    rangeIndices(col, has, ws, we, i0, i1);

    const std::string at = args.value("--at", "");
    if (!at.empty() && col.sample_rate > 0 && f0 > 0) {
        const long cycle = std::lround(col.sample_rate / f0);
        const long center = std::lround((std::stod(at) - col.start) * col.sample_rate);
        i1 = static_cast<std::size_t>(std::max<long>(center, cycle));
        i0 = i1 - static_cast<std::size_t>(cycle);
        if (i1 > col.values.size()) i1 = col.values.size();
    }
    return {i0, i1};
}

// RMS phasor (complex) for a channel reference.
Complex phasorOf(const Args& args, const Project& project, const std::string& ref,
                 double f0, std::string& unit_out) {
    const ChannelRef cr = parseRef(project, ref);
    const Json meta = metaFromStore(project, cr.record);
    const store::Column col = readColumnProj(project, cr.record, meta, cr.channel);
    const int h = harmonicOrder(args.value("--harmonic", ""));
    const auto [i0, i1] = rangeFor(args, project, col, f0);
    const bool at = !args.value("--at", "").empty();
    const measure::PhasorResult ph =
        h == 1 ? measure::phasor(col.values, col.sample_rate, f0, i0, i1)
               : measure::harmonic(col.values, col.sample_rate, f0, h, at ? 0 : i0, i1, at ? 1 : 0);
    unit_out = col.unit;
    return std::polar(ph.rms, ph.angle_deg * kPi / 180.0);
}

// One frequency for channels measured together; of one record or of several,
// they are of one place.
Frequency frequencyOf(const Args& args, const Project& project, const std::vector<std::string>& refs) {
    std::vector<std::string> records;
    std::map<std::string, std::vector<std::string>> channels;
    for (const std::string& ref : refs) {
        const ChannelRef cr = parseRef(project, ref);
        if (channels.find(cr.record) == channels.end()) records.push_back(cr.record);
        channels[cr.record].push_back(cr.channel);
    }
    Frequency first;
    for (const std::string& r : records) {
        const Frequency f = frequencyFor(args.value("--freq", ""), project, r, metaFromStore(project, r), channels[r]);
        if (first.hz > 0.0 && std::abs(f.hz - first.hz) > 0.05 * first.hz)
            throw std::runtime_error(records.front() + " is at " + first.said() + " and " + r + " at " + f.said());
        if (!(first.hz > 0.0)) first = f;
    }
    return first;
}

Json phasorJson(const Complex& c) {
    Json j = Json::object();
    j.put("mag", std::abs(c));
    j.put("angle_deg", std::arg(c) * 180.0 / kPi);
    return j;
}

}  // namespace

int sequence(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "sequence"), json);
    }
    try {
        const std::vector<std::string> abc = qualifiedList(*project, args.value("--abc", ""));
        if (abc.size() != 3) {
            return cli::emit(cli::fail("usage: sequence --abc A,B,C [--at t] [--freq f0] [--harmonic h]", "sequence"), json);
        }
        std::string unit;
        const Frequency f = frequencyOf(args, *project, abc);
        const Complex a = std::polar(1.0, 2.0 * kPi / 3.0);  // 1 angle 120 deg
        const Complex Va = phasorOf(args, *project, abc[0], f.hz, unit);
        const Complex Vb = phasorOf(args, *project, abc[1], f.hz, unit);
        const Complex Vc = phasorOf(args, *project, abc[2], f.hz, unit);

        const Complex v0 = (Va + Vb + Vc) / 3.0;
        const Complex v1 = (Va + a * Vb + a * a * Vc) / 3.0;
        const Complex v2 = (Va + a * a * Vb + a * Vc) / 3.0;
        const double unbalance = std::abs(v1) > 0 ? std::abs(v2) / std::abs(v1) : 0.0;

        Json result = Json::object();
        result.put("zero", phasorJson(v0));
        result.put("positive", phasorJson(v1));
        result.put("negative", phasorJson(v2));
        result.put("unbalance", unbalance);
        result.put("unit", unit);
        f.put(result);

        if (args.has("--save")) {
            Json entry = Json::object();
            entry.put("kind", "measurement");
            entry.put("subject", args.value("--abc", ""));
            entry.put("metric", "sequence");
            entry.put("value", result);
            entry.put("source", "comtrader sequence");
            findings::append(*project, entry);
        }

        Json response = result;
        response.put("ok", true);
        if (json) return cli::emit(response, true);
        // which three phases, and when: in a run of them, each says itself
        // (the record named once, as it is given: r.VA,VB,VC)
        const std::string rec = abc[0].substr(0, abc[0].find('.') + 1);
        for (std::size_t k = 0; k < abc.size(); ++k)
            std::cout << (k ? "," : "") << (k && abc[k].rfind(rec, 0) == 0 ? abc[k].substr(rec.size()) : abc[k]);
        if (const std::string at = args.value("--at", ""); !at.empty()) std::cout << " at " << at << " s";
        std::cout << ":\n";
        auto line = [&](const char* name, Complex v) {
            std::cout << "  " << name << fmtMeasure(std::abs(v)) << " " << unit << " @ "
                      << fmtDeg(std::arg(v) * 180 / kPi) << " deg\n";
        };
        line("positive: ", v1);
        line("negative: ", v2);
        line("zero:     ", v0);
        std::cout << "  unbalance (negative/positive): " << fmtMeasure(unbalance * 100.0) << " %\n";
        if (!f.on.empty()) std::cout << "  at " << f.said() << "\n";
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "sequence"), json);
    }
}

int power(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "power"), json);
    }
    try {
        const std::vector<std::string> vrefs = qualifiedList(*project, args.value("--v", ""));
        const std::vector<std::string> irefs = qualifiedList(*project, args.value("--i", ""));
        if (vrefs.empty() || vrefs.size() != irefs.size()) {
            return cli::emit(cli::fail("usage: power --v VA,VB,VC --i IA,IB,IC", "power"), json);
        }
        std::vector<std::string> all = vrefs;
        all.insert(all.end(), irefs.begin(), irefs.end());
        const Frequency f = frequencyOf(args, *project, all);
        std::string vunit, iunit;
        Json phases = Json::array();
        double P = 0, Q = 0;
        for (std::size_t k = 0; k < vrefs.size(); ++k) {
            // in volts and amperes, whatever prefix the record's units carry
            // (kV, A): the power in W, var and VA
            Complex v = phasorOf(args, *project, vrefs[k], f.hz, vunit);
            Complex i = phasorOf(args, *project, irefs[k], f.hz, iunit);
            v *= unitPrefix(vunit);
            i *= unitPrefix(iunit);
            const Complex s = v * std::conj(i);  // complex power per phase
            P += s.real();
            Q += s.imag();
            Json ph = Json::object();
            ph.put("P", s.real());
            ph.put("Q", s.imag());
            phases.push(ph);
        }
        const double S = std::sqrt(P * P + Q * Q);
        const double pf = S > 0 ? P / S : 0.0;

        Json result = Json::object();
        result.put("P", P);
        result.put("Q", Q);
        result.put("S", S);
        result.put("pf", pf);
        result.put("per_phase", phases);
        Json units = Json::object();
        units.put("P", "W");
        units.put("Q", "var");
        units.put("S", "VA");
        result.put("units", units);
        f.put(result);

        if (args.has("--save")) {
            Json entry = Json::object();
            entry.put("kind", "measurement");
            entry.put("subject", args.value("--v", "") + " x " + args.value("--i", ""));
            entry.put("metric", "power");
            entry.put("value", result);
            entry.put("source", "comtrader power");
            findings::append(*project, entry);
        }

        Json response = result;
        response.put("ok", true);
        if (json) return cli::emit(response, true);
        // one prefix for the three, by the size of S: 177.9 MVA, not 1.779e+08 VA
        const double top = std::max(S, std::max(std::abs(P), std::abs(Q)));
        const char* prefix = top >= 1e9 ? "G" : top >= 1e6 ? "M" : top >= 1e3 ? "k" : "";
        const double div = top >= 1e9 ? 1e9 : top >= 1e6 ? 1e6 : top >= 1e3 ? 1e3 : 1.0;
        char b[200];
        std::snprintf(b, sizeof b, "P = %.4g %sW\nQ = %.4g %svar\nS = %.4g %sVA\npf = %.4f\n", P / div, prefix, Q / div, prefix,
                      S / div, prefix, pf);
        std::cout << b;
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "power"), json);
    }
}

}  // namespace commands
