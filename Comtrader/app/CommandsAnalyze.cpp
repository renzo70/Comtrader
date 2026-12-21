#include "app/Commands.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <exception>
#include <iostream>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "app/Channels.hpp"
#include "app/FileMode.hpp"
#include "app/Findings.hpp"
#include "app/Frequency.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "measure/Fault.hpp"
#include "store/Store.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;
using namespace chan;
using Complex = std::complex<double>;

namespace {

constexpr double kPi = 3.14159265358979323846;

// A number as printf writes it, but never "-0" or "-0.0": a value that
// rounds to zero is zero (an angle of -1e-15 deg is the reference's own).
std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    std::string s = b;
    const std::size_t at = s.find('-');
    if (at != std::string::npos && s.find_first_of("123456789", at) == std::string::npos &&
        s.find_first_of("eE", at) == std::string::npos)
        s.erase(at, 1);
    return s;
}

// Four significant figures as an engineer writes them: 1735, 135.7, 63.33, 0.08693.
std::string sig4(double v) {
    const double a = std::abs(v);
    return fmt(a >= 1000.0 ? "%.0f" : a >= 100.0 ? "%.1f" : a >= 10.0 ? "%.2f" : a >= 1.0 ? "%.3f" : "%.4g", v);
}

std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// The three voltages or the three currents of one place: the channels of a
// bay that name the phases a, b, c (A B C, 1 2 3 or R S T at the end of
// their names).
struct Set {
    std::string bay;
    std::array<std::string, 3> ch;
    double peak = 0.0, index = 0.0;
};

std::vector<Set> setsOf(const Json& meta, const std::string& want) {
    struct Ch { std::string name, bay, label; double peak, index; bool flat = false; };
    std::vector<Ch> chans;
    if (const Json* an = meta.getValue("analog"))
        for (const auto& [name, a] : an->objectItems()) {
            const Json* st = a.getValue("stats");
            double peak = 0.0;
            bool flat = false;
            if (st != nullptr && st->contains("max") && st->contains("min")) {
                const double mx = st->getDouble("max", 0.0), mn = st->getDouble("min", 0.0);
                peak = st->getDouble("abs_max", 0.0);
                const double mean = st->getDouble("mean", 0.0);
                // flat: an unused input, or a phase that carries nothing (a
                // line with no load, faulted in another phase): in a set
                // only beside one that changes
                flat = !(mx - mn > 1e-9 * std::max(1.0, peak));
                if (!flat && std::abs(mean) > 0.5 * peak) continue;       // a direct quantity
            } else {
                // a store another program wrote (a CTP run): its peak (in its
                // stats, or beside the channel) and no more; only a channel
                // that says it is zero throughout is left out
                peak = st != nullptr ? st->getDouble("abs_max", -1.0) : a.getDouble("abs_max", -1.0);
                if (peak == 0.0) continue;
                if (peak < 0.0) peak = 0.0;
            }
            if (quantityOf(name, a.getString("unit", "")) != want) continue;
            Ch c;
            c.name = name;
            describe(meta, name, c.bay, c.label);
            c.peak = peak;
            c.flat = flat;
            c.index = a.getValue("comtrade") ? a.getValue("comtrade")->getDouble("an", 0.0) : a.getDouble("index", 0.0);
            chans.push_back(c);
        }
    std::stable_sort(chans.begin(), chans.end(), [](const Ch& a, const Ch& b) { return a.index < b.index; });
    std::vector<Set> sets;
    std::vector<std::string> bays;
    for (const Ch& c : chans)
        if (std::find(bays.begin(), bays.end(), c.bay) == bays.end()) bays.push_back(c.bay);
    for (const std::string& bay : bays)
        for (int scheme = 0; scheme < 3; ++scheme) {
            Set s;
            s.bay = bay;
            int got = 0;
            bool live = false;
            for (const Ch& c : chans) {
                if (c.bay != bay) continue;
                const int p = phaseOf(c.label, scheme);
                if (p < 0 || !s.ch[static_cast<std::size_t>(p)].empty()) continue;
                s.ch[static_cast<std::size_t>(p)] = c.name;
                s.peak = std::max(s.peak, c.peak);
                live = live || !c.flat;
                if (got++ == 0) s.index = c.index;
            }
            if (got == 3) {
                if (live) sets.push_back(s);
                break;
            }
        }
    // the one where most happens first; as recorded between equals
    std::stable_sort(sets.begin(), sets.end(), [](const Set& a, const Set& b) { return a.peak > b.peak; });
    return sets;
}

Json phasorJson(const Complex& z, const Complex& ref) {
    Json j = Json::object();
    j.put("mag", std::abs(z));
    j.put("deg", std::abs(z) > 0.0 ? std::arg(z * std::conj(ref)) * 180.0 / kPi : 0.0);
    return j;
}

// How much a digital's name says "trip": 0 TRIP itself, 1 a name with TRIP in
// it, 2 a relay's short ones (3PT, TPA, TRPRM); 9 not one.
int tripRank(const std::string& name) {
    const std::string u = upper(name);
    if (u == "TRIP") return 0;
    if (u.find("TRIP") != std::string::npos) return 1;
    if (u == "3PT" || u == "TPA" || u == "TPB" || u == "TPC" || u == "TRP" || u.rfind("TRP", 0) == 0) return 2;
    return 9;
}

struct Result {
    Json j = Json::object();
    std::vector<std::string> lines;
};

Result analyzeRecord(std::optional<Project>& project, const Args& args, const std::string& rec) {
    Result out;
    storeEveryChannel(project, rec);
    const Json meta = metaFromStore(*project, rec);
    const double off = recordOffset(*project, rec);

    // ---- the channels: given, or the set of each kind where most happens
    std::array<std::string, 3> vch, ich;
    std::vector<Set> vsets, isets;
    // a channel given with no record is one of this record, the active one or not
    auto own = [&](const std::string& arg) {
        ChannelRef r;
        return arg.empty() || splitRef(*project, arg.substr(0, arg.find_first_of(",+")), r) ? arg : rec + "." + arg;
    };
    auto given = [&](const char* flag, std::array<std::string, 3>& into) {
        const std::string arg = args.value(flag, "");
        if (arg.empty()) return false;
        const std::vector<std::string> refs = qualifiedList(*project, own(arg));
        if (refs.size() != 3) throw std::runtime_error(std::string(flag) + " takes the three phases: " + flag + " A,B,C");
        for (std::size_t k = 0; k < 3; ++k) {
            const ChannelRef cr = parseRef(*project, refs[k]);
            if (cr.record != rec) throw std::runtime_error(std::string(flag) + ": " + refs[k] + " is not a channel of " + rec);
            into[k] = cr.channel;
        }
        return true;
    };
    const bool v_given = given("--v", vch), i_given = given("--i", ich);
    isets = setsOf(meta, "i");
    vsets = setsOf(meta, "v");
    if (!i_given && !isets.empty()) ich = isets.front().ch;
    if (!v_given) {
        // the voltages of the place of the currents, when the names say it
        // (bay B and bay B; the node BUS1 and the branch BUS1-L1F1 from it,
        // or, failing that, the branch L1F7-BUS2 into it)
        if (!ich[0].empty()) {
            std::string ibay, label;
            describe(meta, store::sumTerms(meta, ich[0]).front(), ibay, label);
            auto same = std::find_if(vsets.begin(), vsets.end(), [&](const Set& s) {
                return !s.bay.empty() && (s.bay == ibay || ibay.rfind(s.bay + "-", 0) == 0);
            });
            if (same == vsets.end())
                same = std::find_if(vsets.begin(), vsets.end(), [&](const Set& s) {
                    const std::string tail = "-" + s.bay;
                    return !s.bay.empty() && ibay.size() > tail.size() &&
                           ibay.compare(ibay.size() - tail.size(), tail.size(), tail) == 0;
                });
            if (same != vsets.end()) std::rotate(vsets.begin(), same, same + 1);
        }
        if (!vsets.empty()) vch = vsets.front().ch;
    }
    // the other sets: those that share no channel with the ones taken (a
    // sum's terms are its channels)
    auto without = [&](std::vector<Set>& sets, const std::array<std::string, 3>& taken) {
        std::vector<std::string> terms;
        for (const std::string& name : taken)
            if (!name.empty())
                for (const std::string& t : store::sumTerms(meta, name)) terms.push_back(t);
        sets.erase(std::remove_if(sets.begin(), sets.end(), [&](const Set& set) {
            return std::any_of(set.ch.begin(), set.ch.end(), [&](const std::string& c) {
                return std::find(terms.begin(), terms.end(), c) != terms.end();
            });
        }), sets.end());
    };
    without(isets, ich);
    without(vsets, vch);
    const bool has_v = !vch[0].empty(), has_i = !ich[0].empty();
    if (!has_v && !has_i) {
        // why: no samples, channels that never change, or names that say nothing
        if (meta.getDouble("samples", -1.0) == 0.0)
            throw std::runtime_error(app::recordArg(rec) + " holds no samples: its .dat gave none");
        std::size_t named = 0;
        if (const Json* an = meta.getValue("analog"))
            for (const auto& [name, a] : an->objectItems()) {
                const std::string q = quantityOf(name, a.getString("unit", ""));
                if (q == "v" || q == "i") ++named;
            }
        if (named >= 3)
            throw std::runtime_error("the voltages and currents of " + app::recordArg(rec) +
                                     " do not change in the record (flat, or missing samples): nothing to analyze");
        throw std::runtime_error("no three voltages or currents found by their names: say which with --v VA,VB,VC "
                                 "--i IA,IB,IC (comtrader channels " + app::recordArg(rec) + " lists them)");
    }

    // ---- the frequency of this place
    std::vector<std::string> place;
    for (const auto* set : {&vch, &ich})
        for (const std::string& c : *set)
            for (const std::string& t : store::sumTerms(meta, c)) if (!t.empty()) place.push_back(t);
    const Frequency freq = frequencyFor(args.value("--freq", ""), *project, rec, meta, place);
    const double f0 = freq.hz;

    // ---- their samples, on one time base, in the window
    std::array<store::Column, 6> col;
    double fs = 0.0, start = 0.0;
    std::size_t n = static_cast<std::size_t>(-1);
    for (std::size_t k = 0; k < 6; ++k) {
        const std::string& name = k < 3 ? vch[k] : ich[k - 3];
        if (name.empty()) continue;
        col[k] = readColumnProj(*project, rec, meta, name);
        if (fs == 0.0) {
            fs = col[k].sample_rate;
            start = col[k].start;
        } else if (std::abs(col[k].sample_rate - fs) > 1e-9 * fs || std::abs(col[k].start - start) > 0.5 / fs) {
            throw std::runtime_error("the channels are not on one time base (" + name + ")");
        }
        n = std::min(n, col[k].values.size());
    }
    bool has_win = false;
    double ws = 0.0, we = 0.0;
    if (const std::string w = args.value("--window", ""); !w.empty()) {
        const std::vector<std::string> parts = splitCsv(w);
        if (parts.size() != 2) throw std::runtime_error("--window takes a,b (seconds)");
        has_win = true;
        ws = std::stod(parts[0]);
        we = std::stod(parts[1]);
    } else {
        selectionWindow(*project, has_win, ws, we);
    }
    std::size_t i0 = 0, i1 = n;
    if (has_win) {
        store::Column probe;
        probe.sample_rate = fs;
        probe.start = start;
        probe.values.resize(n);
        rangeIndices(probe, true, ws, we, i0, i1);
    }
    std::array<std::vector<double>, 6> x;
    for (std::size_t k = 0; k < 6; ++k)
        if (!col[k].values.empty()) x[k].assign(col[k].values.begin() + static_cast<long>(i0), col[k].values.begin() + static_cast<long>(i1));
    const double t0 = start + static_cast<double>(i0) / fs;   // project time of the first sample given

    // ---- the line's k0, for a ground loop
    measure::FaultOptions opt;
    if (const std::string k = args.value("--k0", ""); !k.empty()) {
        opt.has_k0 = true;
        opt.k0 = polarOf(k, "--k0");
    } else if (const std::string z1s = args.value("--z1", ""), z0s = args.value("--z0", ""); !z1s.empty() || !z0s.empty()) {
        if (z1s.empty() || z0s.empty()) throw std::runtime_error("--z1 and --z0 go together (MAG,DEG each)");
        const Complex z1 = polarOf(z1s, "--z1"), z0 = polarOf(z0s, "--z0");
        opt.has_k0 = true;
        opt.k0 = (z0 - z1) / (3.0 * z1);
    }

    // ---- a line on the same towers: its residual current and the mutual
    // factor, for the ground loop
    std::vector<double> xpar;
    std::string par_name;
    {
        Complex k0m;
        const std::string par_arg = own(args.value("--parallel", ""));
        const bool has_k0m = mutualFactor(args.value("--k0m", ""), args.value("--z0m", ""), args.value("--z1", ""), k0m);
        if (par_arg.empty() == has_k0m)
            throw std::runtime_error("--parallel CHANNEL (the other line's residual current) and --k0m MAG,DEG "
                                     "(or --z0m with --z1) go together");
        if (has_k0m) {
            if (!has_i) throw std::runtime_error("--parallel needs the three currents of this line");
            const ChannelRef pr = parallelRef(*project, par_arg);
            if (pr.record != rec) throw std::runtime_error("--parallel: " + par_arg + " is not of " + rec);
            const store::Column pc = readColumnProj(*project, rec, meta, pr.channel);
            if (std::abs(pc.sample_rate - fs) > 1e-9 * fs || std::abs(pc.start - start) > 0.5 / fs || pc.values.size() < i1)
                throw std::runtime_error("--parallel: " + pr.channel + " is not on the time base of the currents");
            // in the unit and on the side of this line's currents
            const double scale = toPrimary(meta, pr.channel, pc.unit) / toPrimary(meta, ich[0], col[3].unit);
            xpar.assign(pc.values.begin() + static_cast<long>(i0), pc.values.begin() + static_cast<long>(i1));
            for (double& value : xpar) value *= scale;
            par_name = pr.channel;
            opt.parallel = &xpar;
            opt.has_k0m = true;
            opt.k0m = k0m;
        }
    }

    const measure::FaultAnalysis r = measure::analyzeFault(x[0], x[1], x[2], x[3], x[4], x[5], fs, f0, opt);

    // ---- the text: a label in the first 12 columns, lines of at most 80
    // (cmdutil::packed): a line goes on under the label, a long item of a
    // list two columns further in
    const std::string IN(12, ' '), IN2(14, ' ');
    const auto label = [](const std::string& l) { return "  " + l + std::string(l.size() < 10 ? 10 - l.size() : 1, ' '); };
    const auto put = [&](const std::vector<std::string>& ls) { for (const std::string& l : ls) out.lines.push_back(l); };
    const auto say = [&](const std::string& l, const std::string& text) { put(wrapped(label(l), IN, text)); };

    // ---- the record, the channels
    const std::string vunit = has_v ? col[0].unit : "", iunit = has_i ? col[3].unit : "";
    Json& j = out.j;
    j.put("frequency", f0);
    freq.put(j);
    j.put("sample_rate", fs);
    Json jch = Json::object();
    if (has_v) jch.put("v", toArray({vch[0], vch[1], vch[2]}));
    if (has_i) jch.put("i", toArray({ich[0], ich[1], ich[2]}));
    if (!par_name.empty()) jch.put("parallel", par_name);
    Json jother = Json::object();
    std::vector<std::string> othersList;
    std::size_t nothers = 0;
    for (const auto* sets : {&vsets, &isets}) {
        Json arr = Json::array();
        for (std::size_t k = 0; k < sets->size(); ++k) {
            const Set& s = (*sets)[k];
            arr.push(toArray({s.ch[0], s.ch[1], s.ch[2]}));
            if (++nothers <= 4) {
                othersList.push_back(s.ch[0] + "," + s.ch[1] + "," + s.ch[2]);
            }
        }
        if (!arr.arrayItems().empty()) jother.put(sets == &vsets ? "v" : "i", arr);
    }
    if (nothers > 4) othersList.push_back("and " + std::to_string(nothers - 4) + " more");
    if (!jother.objectItems().empty()) jch.put("other", jother);
    j.put("channels", jch);
    if (has_win) {
        Json w = Json::array();
        w.push(t0);
        w.push(start + static_cast<double>(i1 - 1) / fs);
        j.put("window", w);
    }
    {
        std::vector<Piece> head{{"", rec + "   " + freq.said() + ", sampled at " + fmt("%g", fs) + " Hz"}};
        if (has_v) head.push_back({"   ", "voltages " + vch[0] + " " + vch[1] + " " + vch[2]});
        if (has_i) head.push_back({"   ", "currents " + ich[0] + " " + ich[1] + " " + ich[2]});
        if (!par_name.empty()) head.push_back({"   ", "parallel line's residual " + par_name});
        put(packed("", IN, head));
        if (has_win) out.lines.push_back(label("window") + fmt("%.4f", t0) + " to " + fmt("%.4f", start + static_cast<double>(i1 - 1) / fs) + " s");
        if (!othersList.empty()) {
            std::vector<Piece> ps;
            for (const std::string& o : othersList) ps.push_back({"; ", o});
            ps.push_back({"   ", "(--v, --i take another set)"});
            put(packed(label("others"), IN, ps));
        }
    }

    j.put("found", r.found);
    if (r.filled > 0) {
        j.put("filled", static_cast<double>(r.filled));
        say("missing", (r.filled == 1 ? std::string("a sample") : std::to_string(r.filled) + " samples") +
                           " of a channel, the most: filled with the cycle before them");
    }
    if (!r.found) {
        j.put("reason", r.error);
        if (r.starts_in) j.put("starts_in_fault", true);
        say(r.starts_in ? "fault" : "no fault", r.error);
        return out;
    }
    const double cyc_ms = 1000.0 / f0;
    auto T = [&](double t) { return t0 + t; };   // the analysis' seconds, as project time
    auto name3 = [&](const std::array<std::string, 3>& ch, int p) { return ch[static_cast<std::size_t>(p)]; };
    j.put("rotation", r.acb ? "acb" : "abc");

    // ---- the type
    {
        Json f = Json::object();
        if (r.type.empty()) {
            f.put("type", Json());
            out.lines.push_back(label("fault") + "its phases cannot be told:");
            out.lines.push_back(IN + "no change of the positive sequence to compare with");
        } else {
            f.put("type", r.type);
            Json ph = Json::array();
            std::string words;
            for (std::size_t p = 0; p < 3; ++p)
                if (r.phases[p]) {
                    ph.push(std::string(1, static_cast<char>('a' + p)));
                    words += (words.empty() ? "" : "-") + std::string(1, static_cast<char>('a' + p));
                }
            f.put("phases", ph);
            f.put("ground", r.ground);
            f.put("from", r.type_from);
            f.put("neg_over_pos", r.neg_over_pos);
            f.put("zero_over_pos", r.zero_over_pos);
            f.put("angle_deg", r.angle_deg);
            if (r.has_other_angle) f.put("angle_deg_other", r.other_angle_deg);
            const char q = r.type_from == "currents" ? 'I' : 'V';
            const char o = q == 'I' ? 'V' : 'I';
            const std::string what = r.type == "ABC" ? "the three phases"
                                     : r.type.size() == 2 && r.ground ? "phase " + words + " to ground"
                                     : "phases " + words + (r.ground ? " to ground" : "");
            out.lines.push_back(label("fault") + r.type + " (" + what + "), told from the " + r.type_from);
            std::vector<Piece> ps{{"", std::string(1, q) + "2/d" + q + "1 = " + fmt("%.2f", r.neg_over_pos) + " at " + fmt("%.0f", r.angle_deg) + " deg" +
                                       (r.has_other_angle ? std::string(" (") + o + "2/d" + o + "1 at " + fmt("%.0f", r.other_angle_deg) + " deg)" : "")},
                                  {", ", std::string(1, q) + "0/d" + q + "1 = " + fmt("%.2f", r.zero_over_pos)}};
            if (r.acb) ps.push_back({"; ", "the phases turn a-c-b"});
            put(packed(IN, IN, ps));
            if (!r.evolves_to.empty()) {
                Json e = Json::object();
                e.put("type", r.evolves_to);
                e.put("t", T(r.evolves_t));
                f.put("evolves", e);
                put(wrapped(IN, IN, "then " + r.evolves_to + ": the cycle to " + fmt("%.4f", T(r.evolves_t)) +
                                        " s shows it (the loop and the phasors below are of the first)"));
            }
        }
        j.put("fault", f);
    }

    // ---- onset, clearing
    const std::string onset_ch = name3(r.onset_from == "currents" ? ich : vch, r.onset_phase);
    {
        Json o = Json::object();
        o.put("t", T(r.onset));
        o.put("channel", onset_ch);
        o.put("by", r.onset_by);
        j.put("onset", o);
        out.lines.push_back(label("onset") + fmt("%.4f", T(r.onset)) + " s, first in " + onset_ch);
    }
    {
        Json c = Json::object();
        c.put("cleared", r.cleared);
        std::vector<Piece> poles;
        Json jp = Json::object();
        if (has_i)
            for (std::size_t p = 0; p < 3; ++p) {
                const measure::FaultPole& pole = r.poles[p];
                if (!pole.interrupted) continue;
                Json e = Json::object();
                e.put("t", T(pole.end));
                if (pole.returns) e.put("back", T(pole.back));
                jp.put(ich[p], e);
                poles.push_back({", ", ich[p] + " " + fmt("%.4f", T(pole.end))});
            }
        if (r.cleared) {
            const double ms = (r.clearing - r.onset) * 1000.0;
            c.put("t", T(r.clearing));
            c.put("by", r.clearing_by);
            c.put("duration_ms", ms);
            c.put("duration_cycles", ms / cyc_ms);
            out.lines.push_back(label("cleared") + fmt("%.4f", T(r.clearing)) + " s: " + fmt("%.1f", ms) + " ms, " + fmt("%.1f", ms / cyc_ms) + " cycles");
            if (r.clearing_by == "zero") {
                std::vector<Piece> ps{{"", "the currents stop at"}};
                for (std::size_t k = 0; k < poles.size(); ++k) ps.push_back({k == 0 ? " " : ", ", poles[k].text});
                put(packed(IN, IN, ps));
                // and come back: a reclose, its dead time from the clearing
                std::vector<Piece> back{{"", "and flow again at"}};
                double first = 0.0;
                for (std::size_t p = 0; p < 3; ++p) {
                    const measure::FaultPole& pole = r.poles[p];
                    if (!pole.interrupted || !pole.returns) continue;
                    back.push_back({back.size() == 1 ? " " : ", ", ich[p] + " " + fmt("%.4f", T(pole.back))});
                    first = back.size() == 2 ? pole.back : std::min(first, pole.back);
                }
                if (back.size() > 1) {
                    c.put("dead_time_ms", (first - r.clearing) * 1000.0);
                    back.push_back({" ", "(a reclose? " + fmt("%.1f", (first - r.clearing) * 1000.0) + " ms after the clearing)"});
                    put(packed(IN, IN, back));
                }
            } else {
                out.lines.push_back(IN + "the current falls to another level (cleared elsewhere)");
            }
        } else if (!has_i) {
            out.lines.push_back(label("cleared") + "not told without currents");
        } else {
            std::vector<Piece> ps{{"", "not in this record"}};
            for (std::size_t k = 0; k < poles.size(); ++k)
                ps.push_back({k == 0 ? " " : ", ", (k == 0 ? "(stopped: " : "") + poles[k].text + (k + 1 == poles.size() ? ")" : "")});
            put(packed(label("cleared"), IN, ps));
        }
        if (!jp.objectItems().empty()) c.put("poles", jp);
        j.put("clearing", c);
    }

    // ---- the digitals: the trip, and the ones an engineer looks for
    {
        const Json dig = store::allDigitals(project->signalsDir() / rec);
        const double from = T(r.onset) - 1.0 / f0;
        const double to = (r.cleared ? T(r.clearing) : T(r.onset) + 10.0 / f0) + 2.0 / f0;
        std::vector<std::string> wanted;
        if (const std::string t = args.value("--trip", ""); !t.empty()) {
            for (const std::string& w : splitCsv(t)) {
                const ChannelRef cr = parseRef(*project, w);
                if (dig.getValue(cr.channel) == nullptr) {
                    std::string have;
                    for (const auto& [name, d] : dig.objectItems()) { (void)d; if (tripRank(name) < 9 || keyDigital(name)) have += (have.empty() ? "" : ", ") + name; }
                    throw std::runtime_error("--trip: no digital named " + cr.channel + " in " + rec +
                                             (have.empty() ? "" : " (there are: " + have + ")"));
                }
                wanted.push_back(cr.channel);
            }
        }
        std::vector<std::tuple<int, double, std::string>> trips;       // rank, time, name
        std::vector<std::tuple<double, std::string, int>> events;      // time, name, to
        for (const auto& [name, d] : dig.objectItems()) {
            const Json* tr = d.getValue("transitions");
            if (tr == nullptr || !tr->isArray()) continue;
            const bool is_wanted = std::find(wanted.begin(), wanted.end(), name) != wanted.end();
            const int rank = wanted.empty() ? tripRank(name) : (is_wanted ? 0 : 9);
            bool first = true;
            for (const Json& e : tr->arrayItems()) {
                if (!e.isArray() || e.arrayItems().size() < 2) continue;
                const double t = e.arrayItems()[0].asDouble(0.0) + off;
                const int v = static_cast<int>(e.arrayItems()[1].asDouble(0.0));
                if (t < from || t > to) continue;
                if (rank < 9 && v == 1 && first) trips.emplace_back(rank, t, name);
                if (first && (rank < 9 || keyDigital(name))) events.emplace_back(t, name, v);
                first = false;
            }
        }
        if (!trips.empty()) {
            std::sort(trips.begin(), trips.end());
            const auto& [rank, t, name] = trips.front();
            (void)rank;
            Json tj = Json::object();
            tj.put("channel", name);
            tj.put("t", t);
            tj.put("after_onset_ms", (t - T(r.onset)) * 1000.0);
            std::vector<Piece> ps{{"", name + " at " + fmt("%.4f", t) + " s"},
                                  {": ", fmt("%.1f", (t - T(r.onset)) * 1000.0) + " ms after the onset"}};
            if (r.cleared) {
                tj.put("to_clearing_ms", (T(r.clearing) - t) * 1000.0);
                const double ms = (T(r.clearing) - t) * 1000.0;
                ps.push_back({", ", fmt("%.1f", std::abs(ms)) + (ms >= 0 ? " ms before the clearing" : " ms after the clearing")});
            }
            j.put("trip", tj);
            put(packed(label("trip"), IN, ps));
        } else if (!wanted.empty()) {
            say("trip", "none of " + args.value("--trip", "") + " rises around the fault");
        } else if (!dig.objectItems().empty()) {
            put(packed(label("trip"), IN, {{"", "no digital named as a trip rises around the fault"}, {" ", "(--trip NAME says which)"}}));
        }
        if (!events.empty()) {
            std::sort(events.begin(), events.end());
            Json arr = Json::array();
            // told by instant: the names that rise, the names that fall
            std::vector<std::vector<Piece>> groups;
            std::size_t named = 0;
            double gt = 0.0;
            int gv = -1;
            for (const auto& [t, name, v] : events) {
                Json e = Json::object();
                e.put("t", t);
                e.put("name", name);
                e.put("to", v);
                e.put("after_onset_ms", (t - T(r.onset)) * 1000.0);
                arr.push(e);
                if (named >= 12) continue;
                if (groups.empty() || t != gt || v != gv) {
                    groups.push_back({{"", fmt("%.4f", t) + " s (" + fmt("%+.1f", (t - T(r.onset)) * 1000.0) + " ms) " + (v ? "rise" : "fall") + ":"}});
                    gt = t;
                    gv = v;
                }
                groups.back().push_back({" ", name});
                ++named;
            }
            j.put("digitals", arr);
            for (std::size_t g = 0; g < groups.size(); ++g) put(packed(g == 0 ? label("digitals") : IN, IN2, groups[g]));
            if (events.size() > named)
                put(packed(IN, IN, {{"", "and " + std::to_string(events.size() - named) + " more:"}, {" ", "comtrader soe " + app::recordArg(rec)}}));
        }
    }

    // ---- the offsets taken off, where they count
    {
        Json o = Json::object();
        std::vector<std::vector<Piece>> sets;
        for (int set = 0; set < 2; ++set) {
            if ((set == 0 && !has_v) || (set == 1 && !has_i)) continue;
            sets.emplace_back();
            for (std::size_t p = 0; p < 3; ++p) {
                const double off0 = (set == 0 ? r.v_offset : r.i_offset)[p];
                const std::vector<double>& w = x[static_cast<std::size_t>(set) * 3 + p];
                double top = 0.0;
                for (const double s0 : w) top = std::max(top, std::abs(s0));
                if (!(std::abs(off0) > 0.005 * top)) continue;
                const std::string& name = (set == 0 ? vch : ich)[p];
                o.put(name, off0);
                sets.back().push_back({", ", name + " " + sig4(off0) + " " + (set == 0 ? vunit : iunit)});
            }
        }
        if (!o.objectItems().empty()) {
            j.put("offset", o);
            out.lines.push_back(label("offset") + "the mean of the cycle before the fault, taken off:");
            for (const std::vector<Piece>& ps : sets)
                if (!ps.empty()) put(packed(IN, IN, ps));
        }
    }

    // ---- the phasors of the three instants
    {
        Json ph = Json::object();
        ph.put("angles_from", has_v ? "V1 of the same cycle" : "I1 of the same cycle");
        struct Inst { const char* key; const char* title; const measure::FaultPhasors* p; };
        const std::vector<Inst> insts = {{"before", "before", &r.before}, {"during", "fault", &r.during}, {"after", "after", &r.after}};
        std::size_t wname = 6;
        for (const auto* names : {&vch, &ich})
            for (const std::string& nm : *names) wname = std::max(wname, nm.size());
        wname = std::max(wname, par_name.size());
        // the name, the unit, and of each instant the RMS (10) and the angle (7),
        // two columns apart
        std::string head(wname + 8, ' ');
        for (const Inst& in : insts) {
            if (!in.p->has) continue;
            Json e = Json::object();
            e.put("t", T(in.p->t));
            e.put("from", T(in.p->t) - 1.0 / f0);
            if (in.p->partial) e.put("partial", true);
            if (in.p->averaged) e.put("averaged", true);
            for (int set = 0; set < 2; ++set) {
                if ((set == 0 && !has_v) || (set == 1 && !has_i)) continue;
                const auto& x3 = set == 0 ? in.p->v : in.p->i;
                const auto& s3 = set == 0 ? in.p->vseq : in.p->iseq;
                const auto& names = set == 0 ? vch : ich;
                Json o = Json::object();
                const auto& r3 = set == 0 ? in.p->vres : in.p->ires;
                for (std::size_t p = 0; p < 3; ++p) {
                    Json pj = phasorJson(x3[p], in.p->ref);
                    if (!std::isnan(r3[p])) pj.put("residual_pct", 100.0 * r3[p]);
                    o.put(names[p], pj);
                }
                e.put(set == 0 ? "v" : "i", o);
                const char q = set == 0 ? 'v' : 'i';
                e.put(std::string(1, q) + "1", phasorJson(s3[1], in.p->ref));
                e.put(std::string(1, q) + "2", phasorJson(s3[2], in.p->ref));
                e.put(std::string(1, q) + "0", phasorJson(s3[0], in.p->ref));
            }
            if (in.p->has_par) e.put("parallel", phasorJson(in.p->par, in.p->ref));
            ph.put(in.key, e);
            char b[64];
            std::snprintf(b, sizeof b, "%s to %.4f s", in.title, T(in.p->t));
            char cell[96];
            std::snprintf(cell, sizeof cell, "%18s  ", b);
            head += cell;
        }
        j.put("phasors", ph);
        say("phasors", std::string("RMS of a cycle, angles from ") + (has_v ? "V1" : "I1") + " of the same cycle" +
                           (r.during.partial ? "; the fault is shorter than the cycle measured" : "") +
                           (r.during.averaged ? "; in the fault, four cycles a quarter apart, averaged (a decaying dc "
                                                "cancels)" : ""));
        while (!head.empty() && head.back() == ' ') head.pop_back();
        out.lines.push_back(head);
        // set 0 the voltages, 1 the currents, 2 the parallel line's residual
        auto row = [&](const std::string& label, const std::string& unit, int set, int which, bool seq) {
            char b[64];
            std::string line = "    " + label + std::string(wname - label.size() + 1, ' ');
            std::snprintf(b, sizeof b, "%-2s ", unit.c_str());
            line += b;
            for (const Inst& in : insts) {
                if (!in.p->has) continue;
                const Complex z = set == 2 ? in.p->par
                                  : seq ? (set == 0 ? in.p->vseq : in.p->iseq)[static_cast<std::size_t>(which)]
                                        : (set == 0 ? in.p->v : in.p->i)[static_cast<std::size_t>(which)];
                const double deg = std::abs(z) > 0.0 ? std::arg(z * std::conj(in.p->ref)) * 180.0 / kPi : 0.0;
                // (as "%11s %7.1f", with no "-0.0")
                const auto right = [](const std::string& t, std::size_t w) { return std::string(t.size() < w ? w - t.size() : 0, ' ') + t; };
                line += right(sig4(std::abs(z)), 10) + " " + right(fmt("%.1f", deg), 7) + "  ";
            }
            while (!line.empty() && line.back() == ' ') line.pop_back();
            out.lines.push_back(line);
        };
        for (int set = 0; set < 2; ++set) {
            if ((set == 0 && !has_v) || (set == 1 && !has_i)) continue;
            const auto& names = set == 0 ? vch : ich;
            const std::string& unit = set == 0 ? vunit : iunit;
            for (int p = 0; p < 3; ++p) row(names[static_cast<std::size_t>(p)], unit, set, p, false);
            const std::string q = set == 0 ? "V" : "I";
            row(q + "1", unit, set, 1, true);
            row(q + "2", unit, set, 2, true);
            row(q + "0", unit, set, 0, true);
        }
        if (!par_name.empty()) row(par_name, iunit, 2, 0, false);
        // a cycle that is not one sine: its phasor, approximate
        for (const Inst& in : insts) {
            if (!in.p->has) continue;
            for (int set = 0; set < 2; ++set) {
                if ((set == 0 && !has_v) || (set == 1 && !has_i)) continue;
                const auto& r3 = set == 0 ? in.p->vres : in.p->ires;
                const auto& names = set == 0 ? vch : ich;
                for (std::size_t p = 0; p < 3; ++p)
                    if (r3[p] > kNotSine)
                        put(wrapped(IN, IN + "  ", names[p] + " " + (in.p == &r.during ? "in the fault" : in.title) +
                                                       ": " + notSine(r3[p])));
            }
        }
    }

    // ---- the largest currents, the lowest voltages
    if (has_i) {
        Json m = Json::object();
        for (std::size_t p = 0; p < 3; ++p) {
            Json e = Json::object();
            e.put("peak", r.poles[p].peak);
            e.put("peak_t", T(r.poles[p].peak_t));
            e.put("rms", r.poles[p].rms_max);
            m.put(ich[p], e);
            put(packed(p == 0 ? label("largest") : IN, IN2, {{"", ich[p] + " " + sig4(r.poles[p].peak) + " " + iunit + " peak at " +
                                                                   fmt("%.4f", T(r.poles[p].peak_t)) + " s"},
                                                              {", ", sig4(r.poles[p].rms_max) + " RMS"}}));
        }
        Json e = Json::object();
        e.put("peak", r.residual_peak);
        e.put("rms", r.residual_rms_max);
        m.put("residual", e);
        m.put("unit", iunit);
        j.put("largest", m);
        out.lines.push_back(IN + "residual (the three added) " + sig4(r.residual_peak) + " " + iunit + " peak, " +
                            sig4(r.residual_rms_max) + " RMS");
    }
    if (r.has_dip) {
        Json m = Json::object();
        out.lines.push_back(label("lowest") + "RMS of a cycle in the fault");
        for (std::size_t p = 0; p < 3; ++p) {
            Json e = Json::object();
            e.put("rms_min", r.v_rms_min[p]);
            std::string of;
            if (r.before.has && std::abs(r.before.v[p]) > 0.0) {
                e.put("of_before", r.v_rms_min[p] / std::abs(r.before.v[p]));
                of = " (" + fmt("%.2f", r.v_rms_min[p] / std::abs(r.before.v[p])) + " of before)";
            }
            m.put(vch[p], e);
            out.lines.push_back(IN + vch[p] + " " + sig4(r.v_rms_min[p]) + " " + vunit + of);
        }
        m.put("unit", vunit);
        j.put("lowest", m);
    }

    // ---- the fault's loop: V/I in ohms, as recorded or in secondary ohms
    if (r.has_z || !r.z_path.empty()) {
        auto side = [&](const std::string& ch, double& ratio, std::string& ps) {
            ratio = 1.0;
            ps.clear();
            const Json* a = analogEntry(meta, ch);
            const Json* ct = a ? a->getValue("comtrade") : nullptr;
            if (ct == nullptr) return;
            const double pr = ct->getDouble("primary", 1.0), se = ct->getDouble("secondary", 1.0);
            if (pr > 0 && se > 0) ratio = pr / se;
            ps = upper(ct->getString("ps", ""));
        };
        double vratio = 1.0, iratio = 1.0;
        std::string vps, ips;
        side(vch[0], vratio, vps);
        side(ich[0], iratio, ips);
        // to primary ohms, then to the side asked for
        double zscale = unitPrefix(vunit) / unitPrefix(iunit);
        if (vps == "S") zscale *= vratio;
        if (ips == "S") zscale /= iratio;
        const bool known = !vps.empty() && !ips.empty();
        const bool secondary = args.has("--secondary");
        if (secondary) zscale *= iratio / vratio;
        const std::string where = secondary ? "secondary" : known ? "primary" : "";
        Json l = Json::object();
        l.put("name", r.loop);
        if (!where.empty()) l.put("side", where);
        if (r.with_k0) {
            Json k = Json::object();
            k.put("mag", std::abs(opt.k0));
            k.put("deg", std::arg(opt.k0) * 180.0 / kPi);
            l.put("k0", k);
        }
        if (r.with_k0m) {
            Json k = Json::object();
            k.put("mag", std::abs(opt.k0m));
            k.put("deg", std::arg(opt.k0m) * 180.0 / kPi);
            l.put("k0m", k);
            l.put("parallel", par_name);
        }
        if (r.has_z) {
            const Complex z = r.z * zscale;
            Json zj = Json::object();
            zj.put("r", z.real());
            zj.put("x", z.imag());
            zj.put("mag", std::abs(z));
            zj.put("deg", std::arg(z) * 180.0 / kPi);
            l.put("z", zj);
            l.put("t", T(r.during.t));
            if (r.during.partial) l.put("partial", true);
            else if (z.real() < 0.0 && std::abs(std::arg(z) * 180.0 / kPi) > 100.0) l.put("backwards", true);
            std::vector<Piece> ps{{"", "Z = " + sig4(std::abs(z)) + " ohm at " + fmt("%.1f", std::arg(z) * 180.0 / kPi) + " deg"},
                                  {" ", "(R = " + sig4(z.real()) + ", X = " + sig4(z.imag()) + ")"}};
            if (!where.empty()) ps.push_back({", ", where});
            ps.push_back({", ", "the cycle to " + fmt("%.4f", T(r.during.t)) + " s"});
            const bool no_k0 = r.loop != "1" && r.loop.back() == 'g' && !r.with_k0;
            if (r.loop == "1") ps.push_back({"; ", "V1/I1"});
            else if (r.loop.back() == 'g')
                ps.push_back({"; ", r.with_k0 ? "k0 = " + fmt("%.3f", std::abs(opt.k0)) + " at " + fmt("%.1f", std::arg(opt.k0) * 180.0 / kPi) + " deg"
                                              : "with no k0: the phase's V/I"});
            if (r.with_k0m)
                ps.push_back({"; ", "k0m = " + fmt("%.3f", std::abs(opt.k0m)) + " at " + fmt("%.1f", std::arg(opt.k0m) * 180.0 / kPi) +
                                        " deg with " + par_name});
            put(packed(label("loop " + r.loop), IN, ps));
            // a cycle that holds the fault only in part: no impedance of it
            if (r.during.partial)
                put(wrapped(IN, IN, "the fault is shorter than the cycle measured: this is not its impedance"));
            // behind the relay, as its currents are taken
            else if (z.real() < 0.0 && std::abs(std::arg(z) * 180.0 / kPi) > 100.0)
                put(wrapped(IN, IN, "the loop looks backwards: a fault behind the relay, or the currents taken with "
                                    "the other polarity"));
            if (no_k0) put(wrapped(IN, IN, "for a relay's loop: --k0 MAG,DEG, or the line's --z1 and --z0"));
            if (!par_name.empty() && !r.with_k0m)
                put(packed(IN, IN, {{"", "the parallel line is not in this loop:"}, {" ", "only a phase to ground carries its zero sequence"}}));
        }
        Json path = Json::array();
        for (std::size_t k = 0; k < r.z_path.size(); ++k) {
            Json pt = Json::array();
            pt.push(T(r.z_t[k]));
            pt.push((r.z_path[k] * zscale).real());
            pt.push((r.z_path[k] * zscale).imag());
            path.push(pt);
        }
        l.put("path", path);
        j.put("loop", l);
    }

    // ---- the other sets of currents that show the same fault (the other
    // circuit of a double line, the other ends in a simulation): what each
    // makes of it, and whether it is there that the currents are interrupted
    if (has_i) {
        double own = 0.0;
        for (const measure::FaultPole& pole : r.poles) own = std::max(own, pole.rms_max);
        const bool opened_here = r.cleared && r.clearing_by == "zero";
        Json also = Json::array();
        std::vector<std::vector<Piece>> lines;
        std::vector<std::string> opened_there;
        for (const Set& set : isets) {
            std::array<std::vector<double>, 3> y;
            bool ok = true;
            std::string unit;
            for (std::size_t p = 0; p < 3 && ok; ++p) {
                const store::Column c = readColumnProj(*project, rec, meta, set.ch[p]);
                unit = c.unit;
                ok = std::abs(c.sample_rate - fs) <= 1e-9 * fs && std::abs(c.start - start) <= 0.5 / fs && c.values.size() >= i1;
                if (ok) y[p].assign(c.values.begin() + static_cast<long>(i0), c.values.begin() + static_cast<long>(i1));
            }
            if (!ok) continue;
            const measure::FaultAnalysis o = measure::analyzeFault(x[0], x[1], x[2], y[0], y[1], y[2], fs, f0);
            double rms = 0.0;
            for (const measure::FaultPole& pole : o.poles) rms = std::max(rms, pole.rms_max);
            if (!o.found || o.onset_from != "currents" || std::abs(o.onset - r.onset) > 1.0 / f0 || !(rms >= 0.1 * own)) continue;
            const std::string names = set.ch[0] + "," + set.ch[1] + "," + set.ch[2];
            Json e = Json::object();
            e.put("i", toArray({set.ch[0], set.ch[1], set.ch[2]}));
            if (!o.type.empty()) e.put("type", o.type);
            e.put("onset", T(o.onset));
            e.put("rms", rms);
            e.put("unit", unit);
            e.put("cleared", o.cleared);
            std::string how = "goes on to the end of the record";
            if (o.cleared) {
                e.put("by", o.clearing_by);
                e.put("t", T(o.clearing));
                how = o.clearing_by == "zero" ? "its currents stop at " + fmt("%.4f", T(o.clearing)) + " s"
                                              : "falls to another level at " + fmt("%.4f", T(o.clearing)) + " s, not opened here";
                if (o.clearing_by == "zero") opened_there.push_back(names);
            }
            also.push(e);
            if (lines.size() < 4)
                lines.push_back({{"", names + ":"}, {" ", o.type.empty() ? "a fault" : o.type}, {", ", sig4(rms) + " " + unit + " RMS"}, {", ", how}});
        }
        if (!also.arrayItems().empty()) {
            j.put("also", also);
            for (std::size_t k = 0; k < lines.size(); ++k) put(packed(k == 0 ? label("also in") : IN, IN2, lines[k]));
            if (also.arrayItems().size() > lines.size())
                out.lines.push_back(IN + "and " + std::to_string(also.arrayItems().size() - lines.size()) + " more sets");
        }
        if (!opened_here && !opened_there.empty()) {
            const std::string note = "the currents analyzed are not interrupted here and those of " + opened_there.front() +
                                     " are: the fault may be on that circuit (comtrader analyze " + app::recordArg(rec) +
                                     " --i " + opened_there.front() + ")";
            Json notes = Json::array();
            notes.push(note);
            j.put("notes", notes);
            say("note", note);
        }
    }
    return out;
}

// The analysis as an entry of findings.jsonl, if it found a fault: its
// measurements, and the flags that give it again (`args`: the channels it
// took and what the line is), which is how the page shows it.
void keep(const Project& project, const Args& args, const std::string& rec, Result& res) {
    if (!res.j.getBool("found", false)) return;
    Json entry = Json::object();
    entry.put("kind", "measurement");
    entry.put("subject", rec);
    Json m = Json::object();
    for (const char* key : {"fault", "onset", "clearing", "trip", "largest", "lowest", "loop"})
        if (const Json* v = res.j.getValue(key)) {
            if (std::string(key) != "loop") { m.put(key, *v); continue; }
            Json l = Json::object();   // the loop without its path
            for (const auto& [k, e] : v->objectItems())
                if (k != "path") l.put(k, e);
            m.put(key, l);
        }
    entry.put("metrics", m);
    entry.put("source", "comtrader analyze");
    Json flags = Json::array();
    if (const Json* ch = res.j.getValue("channels"))
        for (const char* q : {"v", "i"})
            if (const std::vector<std::string> three = ch->getStringArray(q); !three.empty()) {
                std::string list;
                for (const std::string& c : three) list += (list.empty() ? "" : ",") + c;
                flags.push(std::string("--") + q);
                flags.push(list);
            }
    for (const char* f : {"--trip", "--k0", "--z1", "--z0", "--freq", "--window", "--parallel", "--k0m", "--z0m"})
        if (const std::string v = args.value(f, ""); !v.empty()) {
            flags.push(f);
            flags.push(v);
        }
    if (args.has("--secondary")) flags.push("--secondary");
    entry.put("args", flags);
    const std::string id = findings::append(project, entry);
    res.j.put("finding", id);
    res.lines.push_back("  saved     finding " + id);
}

}  // namespace

// A fault, read from a record with no spec (DESIGN 9, `analyze`): the three
// voltages and the three currents found by their names, and from them what
// measure::analyzeFault tells -- the type, the onset and the clearing, the
// phasors and the sequence components before, in and after the fault, the
// largest currents, the impedance of the fault's loop -- and, from the
// digitals, the trip. Times are project time. One record after another when
// several are given.
int analyze(const Args& args) {
    const bool json = args.json();
    // --web: what --save leaves in the project, and the page that shows it
    const bool web = args.has("--web"), save = web || args.has("--save");
    if (web && app::onFiles())
        return cli::emit(cli::fail("--web shows a record of a project: open the file first (comtrader open FILE), "
                                   "or see it with comtrader view FILE", "analyze"), json);
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project: open a record first (comtrader open FILE), "
                                   "or give the file itself (comtrader analyze FILE.cfg)", "analyze"), json);
    }
    try {
        std::vector<std::string> records =
            args.positionals({"--v", "--i", "--trip", "--k0", "--z1", "--z0", "--freq", "--window", "--parallel", "--k0m", "--z0m",
                              "--port", "--spec"});
        if (records.empty()) {
            // the record of --v or --i, or the active one
            for (const char* flag : {"--i", "--v"})
                if (const std::string a = args.value(flag, ""); records.empty() && !a.empty()) {
                    const std::vector<std::string> refs = qualifiedList(*project, a);
                    if (!refs.empty()) records.push_back(parseRef(*project, refs.front()).record);
                }
            if (records.empty()) records.push_back(activeRecord(*project));
        }
        if (records.front().empty())
            throw std::runtime_error("usage: analyze [REC ... | FILE.cfg ...] [--v VA,VB,VC] [--i IA,IB,IC] [--trip NAME] "
                                     "[--k0 MAG,DEG | --z1 MAG,DEG --z0 MAG,DEG] [--parallel IN2 --k0m MAG,DEG | --z0m MAG,DEG] [--secondary] "
                                     "[--window a,b] [--freq f0] [--save] [--web]");
        for (const std::string& rec : records)
            if (!hasRecord(*project, rec)) {
                std::string have;
                for (const std::string& n : recordNames(*project)) have += (have.empty() ? "" : ", ") + n;
                throw std::runtime_error("no record named " + rec + (have.empty() ? "" : "; there are: " + have));
            }
        if (records.size() > 1 && (!args.value("--v", "").empty() || !args.value("--i", "").empty() ||
                                   !args.value("--trip", "").empty() || !args.value("--parallel", "").empty()))
            throw std::runtime_error("--v, --i, --trip and --parallel name the channels of one record: analyze one record at a time with them");

        Json response = cli::ok();
        Json jrecs = Json::object();
        std::vector<std::string> text;
        for (const std::string& rec : records) {
            Result res = analyzeRecord(project, args, rec);
            if (save) keep(*project, args, rec, res);
            jrecs.put(rec, res.j);
            if (!text.empty()) text.emplace_back();
            text.insert(text.end(), res.lines.begin(), res.lines.end());
        }
        response.put("records", jrecs);
        if (json) cli::emit(response, true);
        for (const std::string& line : text)
            if (!json) std::cout << line << '\n';
        if (!web) return 0;
        std::cout << std::flush;
        std::vector<std::string> tokens = {"comtrader", "view"};
        tokens.insert(tokens.end(), records.begin(), records.end());
        for (const char* f : {"--port", "--spec"})
            if (const std::string v = args.value(f, ""); !v.empty()) tokens.insert(tokens.end(), {f, v});
        for (const char* f : {"--no-browser", "--json"})
            if (args.has(f)) tokens.emplace_back(f);
        std::vector<char*> argv;
        for (std::string& t : tokens) argv.push_back(t.data());
        return view(Args(static_cast<int>(argv.size()), argv.data()));
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "analyze"), json);
    }
}

}  // namespace commands

namespace commands {

// What `analyze REC FLAGS --save` gives, for a command that has just made REC
// (capture): its JSON, and its lines of text in `lines` when asked.
Json analyzeOf(std::optional<Project>& project, const std::string& rec, const std::vector<std::string>& flags,
               std::vector<std::string>* lines) {
    std::vector<std::string> tokens = {"comtrader", "analyze"};
    tokens.insert(tokens.end(), flags.begin(), flags.end());
    std::vector<char*> argv;
    for (std::string& t : tokens) argv.push_back(t.data());
    const Args args(static_cast<int>(argv.size()), argv.data());
    Result r = analyzeRecord(project, args, rec);
    keep(*project, args, rec, r);
    if (lines != nullptr) *lines = r.lines;
    return r.j;
}

// What `analyze REC FLAGS` gives, saving nothing (report reads it): its JSON.
Json analysisOf(std::optional<Project>& project, const std::string& rec, const std::vector<std::string>& flags) {
    std::vector<std::string> tokens = {"comtrader", "analyze"};
    tokens.insert(tokens.end(), flags.begin(), flags.end());
    std::vector<char*> argv;
    for (std::string& t : tokens) argv.push_back(t.data());
    const Args args(static_cast<int>(argv.size()), argv.data());
    return analyzeRecord(project, args, rec).j;
}

}  // namespace commands
