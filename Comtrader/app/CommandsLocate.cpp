#include "app/Commands.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <exception>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "measure/Measure.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;
using Complex = std::complex<double>;

namespace {

constexpr double kPi = 3.14159265358979323846;

double prefixOf(const std::string& unit) {
    if (unit.size() < 2) return 1.0;
    switch (unit[0]) {
        case 'k': return 1e3;
        case 'M': return 1e6;
        case 'm': return 1e-3;
        default: return 1.0;
    }
}

Complex polarArg(const std::string& arg, const char* name) {
    const std::vector<std::string> p = splitCsv(arg);
    if (p.empty()) throw std::runtime_error(std::string(name) + " needs MAG,DEG");
    return std::polar(std::stod(p[0]), (p.size() > 1 ? std::stod(p[1]) : 0.0) * kPi / 180.0);
}

// The six phasors (VA, VB, VC, IA, IB, IC) of one end at each requested time,
// in volts and amperes, one-cycle window, project time.
struct End {
    std::string record;
    std::vector<std::vector<Complex>> at;  // [time][6]
    std::vector<double> t;                 // the time each phasor stands at
};

End readEnd(const Project& project, const std::string& vlist, const std::string& ilist,
            const std::vector<double>& times, const std::string& freq, measure::PhasorFilter filter) {
    const std::vector<std::string> v = qualifiedList(project, vlist), i = qualifiedList(project, ilist);
    if (v.size() != 3 || i.size() != 3) throw std::runtime_error("each end needs three voltages and three currents");
    End end;
    end.at.assign(times.size(), std::vector<Complex>(6));
    end.t.assign(times.size(), 0.0);
    for (int k = 0; k < 6; ++k) {
        const ChannelRef cr = parseRef(project, k < 3 ? v[k] : i[k - 3]);
        if (end.record.empty()) end.record = cr.record;
        if (cr.record != end.record) throw std::runtime_error("the six channels of an end must be of one record");
        const Json meta = metaFromStore(project, cr.record);
        const store::Column col = readColumnProj(project, cr.record, meta, cr.channel);
        const double f0 = fundamentalHz(freq, meta);
        const double scale = prefixOf(col.unit);
        const std::size_t history = measure::phasorHistory(col.sample_rate, f0, filter), n = col.values.size();
        if (n <= history) throw std::runtime_error(cr.channel + ": shorter than a cycle");
        for (std::size_t m = 0; m < times.size(); ++m) {
            // the sample nearest the time that has a phasor; only that one
            const double at = std::round((times[m] - col.start) * col.sample_rate);
            const std::size_t best = static_cast<std::size_t>(
                std::clamp(at, static_cast<double>(history), static_cast<double>(n - 1)));
            const measure::PhasorSeries ps = measure::phasorSeries(col.values, col.sample_rate, f0, col.start,
                                                                   best - history, best + 1, filter, 1);
            if (ps.t.empty()) throw std::runtime_error(cr.channel + ": shorter than a cycle");
            if (std::abs(ps.t[0] - times[m]) > 1.0 / f0)
                throw std::runtime_error(cr.channel + ": no phasor at t=" + std::to_string(times[m]));
            end.at[m][k] = Complex(ps.re[0], ps.im[0]) * scale;
            end.t[m] = ps.t[0];
        }
    }
    return end;
}

const Complex kA = std::polar(1.0, 2.0 * kPi / 3.0);

// sequence k (0, 1, 2) of three phasors
Complex seq(const Complex& a, const Complex& b, const Complex& c, int k) {
    const Complex rot[3] = {Complex(1.0, 0.0), kA, kA * kA};
    return (a + rot[(k * 1) % 3] * b + rot[(k * 2) % 3] * c) / 3.0;
}

}  // namespace

// Where on the line the fault is, from the phasors at one instant of the fault.
// One end: the loop voltage V and current I as a distance relay forms them
// (ground loop: I = Iphase + k0 (Ia+Ib+Ic), k0 = (Z0-Z1)/(3 Z1)), and
//   reactance      m = Im(V/I) / Im(Z1)
//   takagi         m = Im(V conj(dI)) / Im(Z1 I conj(dI)), dI = I - I(prefault)
//   I2-polarized   the same with I2 in place of dI (no prefault needed)
//   I0-polarized   with I0 (ground loops)
// They differ by how they meet the fault resistance and the remote infeed.
// Two ends (--remote-v/--remote-i, currents into the line at both ends):
//   negative sequence by magnitudes, |V2A - m Z1 I2A| = |V2B - (1-m) Z1 I2B|:
//   no synchronization, no fault resistance, no zero-sequence data
//   synchronized: m = Re[(V2A - V2B + Z1 I2B) / (Z1 (I2A + I2B))], which
//   holds only when the records are aligned (align --by onset)
// Z1, Z0: the whole line, primary ohms, MAG,DEG (secondary with --ratios
// CTR,PTR); --length gives km.
int locate(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "locate"), json);
    }
    try {
        static const std::map<std::string, std::pair<int, int>> kLoops = {
            {"ab", {0, 1}}, {"bc", {1, 2}}, {"ca", {2, 0}}, {"ag", {0, -1}}, {"bg", {1, -1}}, {"cg", {2, -1}}};
        const std::string loop = args.value("--loop", "");
        const auto lit = kLoops.find(loop);
        const std::string usage =
            "usage: locate --loop ag|bg|cg|ab|bc|ca --v REC.VA,VB,VC --i REC.IA,IB,IC --z1 MAG,DEG --z0 MAG,DEG "
            "--at t [--length KM] [--ratios CTR,PTR] [--prefault t] [--remote-v REC.VA,VB,VC --remote-i REC.IA,IB,IC]";
        if (lit == kLoops.end() || args.value("--v", "").empty() || args.value("--i", "").empty() ||
            args.value("--z1", "").empty() || args.value("--at", "").empty()) {
            return cli::emit(cli::fail(usage, "locate"), json);
        }
        // --ratios CTR,PTR: Z1 and Z0 as a relay's settings give them, in
        // secondary ohms; primary = secondary * PTR / CTR
        double zk = 1.0;
        if (const std::string r = args.value("--ratios", ""); !r.empty()) {
            const std::vector<std::string> p = splitCsv(r);
            if (p.size() != 2) throw std::runtime_error("--ratios needs CTR,PTR");
            zk = std::stod(p[1]) / std::stod(p[0]);
        }
        const Complex z1 = zk * polarArg(args.value("--z1", ""), "--z1");
        const Complex z0 = args.value("--z0", "").empty() ? z1 : zk * polarArg(args.value("--z0", ""), "--z0");
        const double length = std::stod(args.value("--length", "0"));
        const double t = std::stod(args.value("--at", ""));
        const std::string pre = args.value("--prefault", "");
        const std::string filter_arg = args.value("--filter", "cosine");
        const measure::PhasorFilter filter = measure::phasorFilterFrom(filter_arg);
        // each end its own: a relay's event report at one end (none), a fault
        // recorder's raw samples at the other (cosine)
        const measure::PhasorFilter remote_filter = measure::phasorFilterFrom(args.value("--remote-filter", filter_arg));
        const std::string freq = args.value("--freq", "");

        std::vector<double> times{t};
        if (!pre.empty()) times.push_back(std::stod(pre));
        const End a = readEnd(*project, args.value("--v", ""), args.value("--i", ""), times, freq, filter);

        const auto [p, q] = lit->second;
        const Complex k0 = (z0 - z1) / (3.0 * z1);
        auto loopVI = [&](const std::vector<Complex>& ph, Complex& v, Complex& i) {
            if (q >= 0) { v = ph[p] - ph[q]; i = ph[3 + p] - ph[3 + q]; }
            else { v = ph[p]; i = ph[3 + p] + k0 * (ph[3] + ph[4] + ph[5]); }
        };
        Complex v, i;
        loopVI(a.at[0], v, i);
        const Complex i0 = seq(a.at[0][3], a.at[0][4], a.at[0][5], 0);
        const Complex i2 = seq(a.at[0][3], a.at[0][4], a.at[0][5], 2);
        // I2 as the loop's phases carry it (I2b = a I2a, I2c = a^2 I2a), the
        // polarizing current of the I2 method; I0 is the same in every phase
        const Complex turn2[3] = {Complex(1.0, 0.0), kA, kA * kA};
        const Complex i2loop = q >= 0 ? i2 * (turn2[p] - turn2[q]) : i2 * turn2[p];
        auto polarized = [&](const Complex& ip) {
            return (v * std::conj(ip)).imag() / (z1 * i * std::conj(ip)).imag();
        };

        struct Est { std::string method; double m; std::string note; };
        std::vector<Est> est;
        est.push_back({"reactance", (v / i).imag() / z1.imag(), ""});
        if (!pre.empty()) {
            Complex vp, ip;
            loopVI(a.at[1], vp, ip);
            est.push_back({"takagi", polarized(i - ip), "prefault t=" + pre});
        }
        est.push_back({"I2-polarized", polarized(i2loop), ""});
        if (q < 0) est.push_back({"I0-polarized", polarized(i0), ""});

        std::string remote;
        if (!args.value("--remote-v", "").empty() || !args.value("--remote-i", "").empty()) {
            const std::string rat = args.value("--remote-at", args.value("--at", ""));
            const End b = readEnd(*project, args.value("--remote-v", ""), args.value("--remote-i", ""),
                                  {std::stod(rat)}, freq, remote_filter);
            remote = b.record;
            const Complex v2a = seq(a.at[0][0], a.at[0][1], a.at[0][2], 2);
            const Complex v2b = seq(b.at[0][0], b.at[0][1], b.at[0][2], 2);
            const Complex i2b = seq(b.at[0][3], b.at[0][4], b.at[0][5], 2);
            // |A - m B| = |C + m D|
            const Complex A = v2a, B = z1 * i2, C = v2b - z1 * i2b, D = z1 * i2b;
            const double qa = std::norm(B) - std::norm(D);
            const double qb = -2.0 * ((A * std::conj(B)).real() + (C * std::conj(D)).real());
            const double qc = std::norm(A) - std::norm(C);
            double m = std::numeric_limits<double>::quiet_NaN();
            if (std::abs(qa) < 1e-12 * (std::norm(B) + std::norm(D))) {
                m = -qc / qb;
            } else {
                const double disc = qb * qb - 4.0 * qa * qc;
                if (disc >= 0) {
                    const double r1 = (-qb + std::sqrt(disc)) / (2.0 * qa), r2 = (-qb - std::sqrt(disc)) / (2.0 * qa);
                    // the root on the line, else the nearer one
                    auto off = [](double r) { return r < 0 ? -r : r > 1 ? r - 1 : 0.0; };
                    m = off(r1) <= off(r2) ? r1 : r2;
                }
            }
            est.push_back({"two-ended |V2|", m, "remote " + b.record + " t=" + rat});
            const Complex ms = (v2a - v2b + z1 * i2b) / (z1 * (i2 + i2b));
            est.push_back({"two-ended sync", ms.real(), "needs aligned records"});
        }

        Json r = cli::ok();
        r.put("record", a.record);
        r.put("loop", loop);
        r.put("t", a.t[0]);
        r.put("length", length);
        if (!remote.empty()) r.put("remote", remote);
        Json list = Json::array();
        for (const Est& e : est) {
            Json o = Json::object();
            o.put("method", e.method);
            o.put("m", e.m);
            if (length > 0) o.put("km", e.m * length);
            if (!e.note.empty()) o.put("note", e.note);
            list.push(o);
        }
        r.put("estimates", list);
        if (json) return cli::emit(r, true);

        char b[260];
        std::snprintf(b, sizeof b, "locate %s loop %s at t=%g (Z1 %.4g ohm @ %.4g deg, Z0 %.4g ohm @ %.4g deg%s)\n",
                      a.record.c_str(), loop.c_str(), a.t[0], std::abs(z1), std::arg(z1) * 180 / kPi,
                      std::abs(z0), std::arg(z0) * 180 / kPi,
                      length > 0 ? (", " + std::to_string(length).substr(0, std::to_string(length).find('.') + 3) + " km").c_str() : "");
        std::cout << b;
        for (const Est& e : est) {
            if (length > 0)
                std::snprintf(b, sizeof b, "  %-16s %7.2f km  (m = %.4f)%s%s\n", e.method.c_str(), e.m * length, e.m,
                              e.note.empty() ? "" : "  ", e.note.c_str());
            else
                std::snprintf(b, sizeof b, "  %-16s m = %.4f%s%s\n", e.method.c_str(), e.m,
                              e.note.empty() ? "" : "  ", e.note.c_str());
            std::cout << b;
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "locate"), json);
    }
}

}  // namespace commands
