#ifndef COMTRADER_APP_HELPERS_HPP
#define COMTRADER_APP_HELPERS_HPP

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "app/Project.hpp"
#include "core/CivilTime.hpp"
#include "core/Json.hpp"
#include "store/Store.hpp"

// Small shared helpers for command implementations.
namespace cmdutil {

namespace fs = std::filesystem;
using ctjson::Json;

inline std::string readFile(const fs::path& path) {
    std::ifstream input(path);
    if (!input.is_open()) throw std::runtime_error("cannot open " + path.string());
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

inline void writeFile(const fs::path& path, const std::string& contents) {
    std::ofstream output(path, std::ios::trunc);
    if (!output.is_open()) throw std::runtime_error("cannot write " + path.string());
    output << contents;
}

inline std::vector<std::string> splitCsv(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream stream(text);
    std::string token;
    while (std::getline(stream, token, ',')) {
        if (!token.empty()) out.push_back(token);
    }
    return out;
}

inline Json toArray(const std::vector<std::string>& items) {
    Json arr = Json::array();
    for (const auto& item : items) arr.push(item);
    return arr;
}

inline std::string activeRecord(const app::Project& project) {
    return project.session().getString("active", "");
}

inline bool hasRecord(const app::Project& project, const std::string& record) {
    const Json* records = project.session().getValue("records");
    return records != nullptr && records->contains(record);
}

inline Json metaFromStore(const app::Project& project, const std::string& record) {
    return store::readMeta(project.signalsDir() / record);
}

// The channels a group of a record stands for, in its order (a CTP run's
// "P.v" -> P.a.v, P.b.v, P.c.v; DESIGN 5.3); empty when the record has no
// group of that name, or has a channel of that name itself.
inline std::vector<std::string> groupMembers(const Json& meta, const std::string& name) {
    std::vector<std::string> out;
    for (const char* kind : {"analog", "digital"})
        if (const Json* m = meta.getValue(kind); m != nullptr && m->contains(name)) return out;
    if (const Json* d = meta.getValue("digital"); d != nullptr)
        if (const Json* c = d->getValue("channels"); c != nullptr && c->contains(name)) return out;
    const Json* gs = meta.getValue("groups");
    const Json* g = gs != nullptr ? gs->getValue(name) : nullptr;
    const Json* m = g != nullptr ? g->getValue("channels") : nullptr;
    if (m != nullptr && m->isObject())
        for (const auto& item : m->objectItems())
            if (const std::string c = m->getString(item.first); !c.empty()) out.push_back(c);
    return out;
}

// A channel reference "REC.CH": the record, a dot, the channel (r.VA), as in
// object.member paths. The old "REC:CH" is still read. The channel's own
// name may hold dots and colons (P.a.v), so what is before the first
// separator is a record only if a record of that name exists; a name that is a
// prefix of another (relay, relay2) is resolved by the longest match.
struct ChannelRef {
    std::string record;
    std::string channel;
};

// The canonical way to write a reference.
inline std::string qualify(const std::string& record, const std::string& channel) {
    return record + "." + channel;
}

inline bool isRefSeparator(char c) { return c == '.' || c == ':'; }

// A record alias: no '.' or ':' (they separate the record from the channel), not
// empty. Throws with the reason.
inline void checkAlias(const std::string& alias) {
    if (alias.empty()) throw std::runtime_error("empty record alias");
    if (alias.find_first_of(".:,") != std::string::npos)
        throw std::runtime_error("record alias '" + alias
                                 + "' has '.', ':' or ',': a reference REC.CH needs a plain alias (use _)");
}

// A default alias from a file name: the same, with '.', ':' and ',' turned to '_'.
inline std::string plainAlias(std::string name) {
    for (char& c : name) if (c == '.' || c == ':' || c == ',') c = '_';
    return name;
}

// Split "REC.CH" (or "REC:CH") when REC names a record of the project; ok=false
// when no record matches.
inline bool splitRef(const app::Project& project, const std::string& token, ChannelRef& out) {
    std::size_t best = std::string::npos;
    auto consider = [&](const std::string& name) {
        if (name.size() < token.size() && isRefSeparator(token[name.size()])
            && token.compare(0, name.size(), name) == 0
            && (best == std::string::npos || name.size() > best))
            best = name.size();
    };
    if (const Json* records = project.session().getValue("records")) {
        for (const auto& [name, value] : records->objectItems()) { (void)value; consider(name); }
    }
    // a record in the store that the session does not list (yet)
    for (std::size_t i = 0; i < token.size(); ++i) {
        if (isRefSeparator(token[i]) && (best == std::string::npos || i > best)
            && fs::exists(project.signalsDir() / token.substr(0, i) / "meta.json"))
            best = i;
    }
    if (best == std::string::npos) return false;
    out = {token.substr(0, best), token.substr(best + 1)};
    return true;
}

// A sum of channels, "IAW+IAX" (store::readColumn), is of one record: named
// once, "REC.IAW+IAX"; a term that names it again ("REC.IAW+REC.IAX") loses
// the name, one of another record is refused.
inline void oneRecordSum(const app::Project& project, ChannelRef& r) {
    if (r.channel.find('+') == std::string::npos) return;
    std::string joined;
    std::size_t from = 0;
    while (true) {
        const std::size_t at = r.channel.find('+', from);
        std::string term = r.channel.substr(from, at == std::string::npos ? std::string::npos : at - from);
        ChannelRef t;
        if (splitRef(project, term, t)) {
            if (t.record != r.record)
                throw std::runtime_error("a sum is of channels of one record: " + r.record + "." + r.channel);
            term = t.channel;
        }
        joined += (joined.empty() ? "" : "+") + term;
        if (at == std::string::npos) break;
        from = at + 1;
    }
    r.channel = joined;
}

// "REC.CH", or "CH" against the active record. With no active record, what is
// before the first separator is taken as the record (and fails later by name).
inline ChannelRef parseRef(const app::Project& project, const std::string& token) {
    ChannelRef r;
    if (!splitRef(project, token, r)) {
        const std::string active = activeRecord(project);
        const auto pos = token.find_first_of(".:");
        if (active.empty() && pos != std::string::npos) r = {token.substr(0, pos), token.substr(pos + 1)};
        else r = {active, token};
    }
    oneRecordSum(project, r);
    return r;
}

// The record's entry of an analog channel (its unit, its ratio); of a sum,
// that of its first term. Null for a name that is not one.
inline const Json* analogEntry(const Json& meta, const std::string& channel) {
    const Json* analog = meta.getValue("analog");
    if (analog == nullptr) return nullptr;
    if (const Json* e = analog->getValue(channel)) return e;
    try {
        return analog->getValue(store::sumTerms(meta, channel).front());
    } catch (const std::exception&) {
        return nullptr;
    }
}

// Is `token` (REC.CH, REC:CH or a bare CH) this channel of this record?
inline bool refIs(const app::Project& project, const std::string& token,
                  const std::string& record, const std::string& channel) {
    const ChannelRef r = parseRef(project, token);
    return r.record == record && r.channel == channel;
}

// Over this, a cycle is not one sine (measure::sineResidual): its phasor is
// approximate. A clean cycle leaves under 1 %; 5 % each of the 3rd, 5th and
// 7th harmonics, 8.7 %; a cycle that holds a fault's start, 20 % and more.
constexpr double kNotSine = 0.10;

inline std::string notSine(double residual) {
    char b[160];
    std::snprintf(b, sizeof b, "%.0f %% of its cycle is not a sine (a change, a fast dc, harmonics, noise, "
                               "a CT saturating): its phasor is approximate", 100.0 * residual);
    return b;
}

// The fundamental, Hz: --freq, or the record's own. Never a guess: a 60 Hz
// record measured at 50 Hz gives plausible wrong phasors.
inline double fundamentalHz(const std::string& freq_arg, const Json& meta) {
    const double f0 = freq_arg.empty() ? meta.getDouble("line_frequency", 0.0) : std::stod(freq_arg);
    if (!(f0 > 0)) throw std::runtime_error("the record does not say its frequency: give --freq 50 or 60");
    return f0;
}

// --harmonic h: 1 (the fundamental) when absent.
inline int harmonicOrder(const std::string& arg) {
    const int h = arg.empty() ? 1 : std::stoi(arg);
    if (h < 1) throw std::runtime_error("--harmonic must be 1 or more");
    return h;
}

// Selection window in project time; `has` is false when no window is set.
inline void selectionWindow(const app::Project& project, bool& has, double& ws, double& we) {
    has = false;
    ws = we = 0.0;
    if (const Json* sel = project.session().getValue("selection")) {
        const std::vector<double> w = sel->getDoubleArray("window");
        if (w.size() >= 2 && !(w[0] == 0.0 && w[1] == 0.0)) {
            has = true;
            ws = w[0];
            we = w[1];
        }
    }
}

// Parse a COMTRADE timestamp "DD/MM/YYYY,HH:MM:SS.ffffff" to epoch seconds.
// Timezone cancels out because alignment uses only differences.
inline double parseTimestamp(const std::string& value) {
    int day = 0, month = 0, year = 0, hour = 0, minute = 0;
    double seconds = 0.0;
    if (std::sscanf(value.c_str(), "%d/%d/%d,%d:%d:%lf",
                    &day, &month, &year, &hour, &minute, &seconds) != 6) {
        return 0.0;
    }
    std::tm tm{};
    tm.tm_mday = day;
    tm.tm_mon = month - 1;
    tm.tm_year = year - 1900;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = static_cast<int>(seconds);
    tm.tm_isdst = -1;
    return static_cast<double>(std::mktime(&tm)) + (seconds - static_cast<int>(seconds));
}

// Per-record alignment offset (local -> project time), 0 if not aligned.
inline double recordOffset(const app::Project& project, const std::string& record) {
    if (const Json* alignment = project.session().getValue("alignment")) {
        if (const Json* offsets = alignment->getValue("offsets")) {
            if (const Json* v = offsets->getValue(record)) {
                return v->asDouble(0.0);
            }
        }
    }
    return 0.0;
}

// A column read in project time: its start moved by the record's alignment
// offset, so --at, --window and the times reported mean the same instant in
// every record. (Derived series are stored in the record's own time.)
inline store::Column readColumnProj(const app::Project& project, const std::string& record,
                                    const Json& meta, const std::string& channel) {
    store::Column col = store::readColumn(project.signalsDir() / record, meta, channel);
    col.start += recordOffset(project, record);
    return col;
}

// Whether two columns have their samples at the same instants: of a record
// of several time bases (DESIGN 21), whether they are on one clock.
inline bool sampledAlike(const store::Column& a, const store::Column& b) {
    return a.sample_rate > 0 && std::abs(a.sample_rate - b.sample_rate) <= 1e-9 * a.sample_rate &&
           std::abs(a.start - b.start) <= 0.5 / a.sample_rate;
}
// A channel with its time base, for the message that refuses two that are
// not sampled alike: "INV.a.i (clock fast, 100000 Hz)".
inline std::string withBase(const Json& meta, const std::string& channel, const store::Column& col) {
    std::ostringstream out;
    out << channel << " (";
    if (const std::string clock = store::clockOf(meta, channel); !clock.empty()) out << "clock " << clock << ", ";
    out << col.sample_rate << " Hz)";
    return out.str();
}
// Refuses (throws) two channels that are not sampled alike, for `what`,
// which takes its channels sample for sample.
inline void requireAlike(const Json& meta_a, const std::string& a, const store::Column& ca, const Json& meta_b,
                         const std::string& b, const store::Column& cb, const std::string& what) {
    if (sampledAlike(ca, cb)) return;
    throw std::runtime_error(withBase(meta_a, a, ca) + " and " + withBase(meta_b, b, cb) + " are not sampled alike: " + what +
                             " takes its channels from one time base");
}

// Refuses (throws) a record of several time bases, for a command that still
// writes or reads a record as one of a single rate.
inline void requireOneClock(const Json& meta, const std::string& record, const std::string& what) {
    if (!meta.contains("clocks")) return;
    const std::vector<store::Clock> clocks = store::clocksOf(meta);
    if (clocks.size() < 2) return;
    std::string names;
    for (const store::Clock& c : clocks) names += (names.empty() ? "" : ", ") + c.name;
    throw std::runtime_error(record + " has " + std::to_string(clocks.size()) + " clocks (" + names + "), and " + what +
                             " takes a record of one: it does not write the others yet");
}

// Names of all registered records.
inline std::vector<std::string> recordNames(const app::Project& project) {
    std::vector<std::string> names;
    if (const Json* records = project.session().getValue("records")) {
        for (const auto& [name, value] : records->objectItems()) {
            (void)value;
            names.push_back(name);
        }
    }
    return names;
}

// Expand tokens into (record, channel) pairs. Comma-separated pieces each carry
// an optional "REC." prefix; a bare channel inherits the most recent record in the
// token (so "REC.A,B" and "relayA.V1m,relayB.V1m" both work), else the active one.
inline std::vector<std::pair<std::string, std::string>> expandRefs(
    const app::Project& project, const std::vector<std::string>& tokens) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const std::string& token : tokens) {
        std::string current = activeRecord(project);
        for (const std::string& piece : splitCsv(token)) {
            ChannelRef r;
            if (splitRef(project, piece, r)) {
                current = r.record;
                out.emplace_back(r.record, r.channel);
            } else if (current.empty()) {
                const ChannelRef p = parseRef(project, piece);
                current = p.record;
                out.emplace_back(p.record, p.channel);
            } else {
                out.emplace_back(current, piece);
            }
        }
    }
    for (auto& [rec, ch] : out) {
        ChannelRef r{rec, ch};
        oneRecordSum(project, r);
        ch = r.channel;
    }
    // a group stands for its members (P.v: P.a.v, P.b.v, P.c.v)
    std::vector<std::pair<std::string, std::string>> each;
    for (const auto& [rec, ch] : out) {
        std::vector<std::string> members;
        if (!rec.empty()) {
            try { members = groupMembers(metaFromStore(project, rec), ch); } catch (const std::exception&) {}
        }
        if (members.empty()) each.emplace_back(rec, ch);
        for (const std::string& m : members) each.emplace_back(rec, m);
    }
    return each;
}

// A list "REC.A,B,C" as fully qualified references (REC.A, REC.B, REC.C).
inline std::vector<std::string> qualifiedList(const app::Project& project, const std::string& token) {
    std::vector<std::string> out;
    for (const auto& [rec, ch] : expandRefs(project, {token})) out.push_back(qualify(rec, ch));
    return out;
}

// A measured value for a person: five significant digits, and no exponent
// between a millionth and a billion (436.64, 132.37, 124751, 0.64673). The
// full value is in --json.
inline std::string fmtMeasure(double v) {
    if (!std::isfinite(v)) return v != v ? "nan" : (v > 0 ? "inf" : "-inf");
    const double a = std::fabs(v);
    char b[64];
    if (a == 0) return "0";
    if (a < 1e-6 || a >= 1e9) {
        std::snprintf(b, sizeof b, "%.4e", v);
        return b;
    }
    const int digits = static_cast<int>(std::floor(std::log10(a))) + 1;
    std::snprintf(b, sizeof b, "%.*f", std::max(0, 5 - digits), v);
    std::string out = b;
    if (out.find('.') != std::string::npos) {  // 63.320 -> 63.32
        while (out.back() == '0') out.pop_back();
        if (out.back() == '.') out.pop_back();
    }
    if (out == "-0") out = "0";
    return out;
}

// An angle in degrees for a person: two decimals, no -0.00.
inline std::string fmtDeg(double deg) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", deg);
    return std::string(b) == "-0.00" ? "0.00" : b;
}

// Trigger offset (record-local seconds) = trigger timestamp - first-sample
// timestamp; ok=false when the record has no usable timestamps.
inline double triggerOffset(const Json& meta, bool& ok) {
    ok = false;
    const Json* ts = meta.getValue("timestamps");
    if (ts == nullptr) return 0.0;
    // on the recorder's own clock: no time zone, no summer time, to the ns
    const civil::Time tr = civil::parse(ts->getString("trigger", ""));
    const civil::Time fs = civil::parse(ts->getString("first_sample", ""));
    if (tr.ok && fs.ok && tr.sec > 0 && fs.sec > 0) { ok = true; return civil::between(tr, fs); }
    return 0.0;
}

// Format epoch seconds as "YYYY-MM-DD HH:MM:SS.ffffff" in local time. parse and
// format are symmetric, so the recorded wall clock round-trips without a TZ shift.
inline std::string isoFromEpoch(double e) {
    if (e <= 0) return "";
    auto s = static_cast<std::time_t>(std::floor(e));
    int us = static_cast<int>(std::lround((e - static_cast<double>(s)) * 1e6));
    if (us >= 1000000) { ++s; us -= 1000000; }
    std::tm tm = *std::localtime(&s);
    char b[40];
    std::snprintf(b, sizeof(b), "%04d-%02d-%02d %02d:%02d:%02d.%06d", tm.tm_year + 1900,
                  tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, us);
    return b;
}

// The multiplier of a unit's SI prefix: kV -> 1e3, mA -> 1e-3, V -> 1.
inline double unitPrefix(const std::string& unit) {
    if (unit.size() < 2) return 1.0;
    switch (unit[0]) {
        case 'k': return 1e3;
        case 'M': return 1e6;
        case 'm': return 1e-3;
        case 'u': return 1e-6;
        default: return 1.0;
    }
}

// "MAG,DEG" (or "MAG": at 0 degrees) as a complex number.
inline std::complex<double> polarOf(const std::string& text, const char* flag) {
    const std::vector<std::string> p = splitCsv(text);
    if (p.empty() || p.size() > 2) throw std::runtime_error(std::string(flag) + " takes MAG,DEG");
    return std::polar(std::stod(p[0]), (p.size() > 1 ? std::stod(p[1]) : 0.0) * 3.14159265358979323846 / 180.0);
}

// The mutual factor of a line on the same towers, k0m = Z0m / (3 Z1): given
// (--k0m MAG,DEG), or from the lines' --z0m and --z1. False when neither.
inline bool mutualFactor(const std::string& k0m_arg, const std::string& z0m_arg, const std::string& z1_arg,
                         std::complex<double>& k0m) {
    if (!k0m_arg.empty()) {
        k0m = polarOf(k0m_arg, "--k0m");
        return true;
    }
    if (z0m_arg.empty()) return false;
    if (z1_arg.empty()) throw std::runtime_error("--z0m goes with --z1 (k0m = Z0m / (3 Z1)); or give --k0m MAG,DEG");
    k0m = polarOf(z0m_arg, "--z0m") / (3.0 * polarOf(z1_arg, "--z1"));
    return true;
}

// --parallel: the residual current of the line on the same towers, as one
// channel ("IN2") or its three phases ("IA2,IB2,IC2"), which are added. One
// channel name (a sum, for three) of one record.
inline ChannelRef parallelRef(const app::Project& project, const std::string& arg) {
    const std::vector<std::string> refs = qualifiedList(project, arg);
    if (refs.size() != 1 && refs.size() != 3)
        throw std::runtime_error("--parallel takes the other line's residual current (IN2), or its three phases (IA2,IB2,IC2)");
    ChannelRef out = parseRef(project, refs[0]);
    for (std::size_t k = 1; k < refs.size(); ++k) {
        const ChannelRef r = parseRef(project, refs[k]);
        if (r.record != out.record) throw std::runtime_error("--parallel: the three phases are of one record");
        out.channel += "+" + r.channel;
    }
    return out;
}

// What takes a channel's values to primary units with no prefix (V, A): its
// unit's prefix, and its ratio if the record holds secondary values.
inline double toPrimary(const Json& meta, const std::string& channel, const std::string& unit) {
    double f = unitPrefix(unit);
    if (const Json* e = analogEntry(meta, channel))
        if (const Json* ct = e->getValue("comtrade")) {
            const std::string ps = ct->getString("ps", "");
            const double pr = ct->getDouble("primary", 1.0), se = ct->getDouble("secondary", 1.0);
            if ((ps == "S" || ps == "s") && pr > 0 && se > 0) f *= pr / se;
        }
    return f;
}

// Convert a project-time window to sample indices of `col`.
// --at t: the samples of the cycle that ends at t (of the first cycle, for a
// t inside it). A t the record does not reach is an error, not a cycle of
// nothing.
inline void cycleAt(const store::Column& col, const std::string& at, double f0, std::size_t& i0, std::size_t& i1) {
    char* end = nullptr;
    const double t = std::strtod(at.c_str(), &end);
    if (end == at.c_str() || *end != '\0' || !std::isfinite(t)) throw std::runtime_error("--at takes seconds: " + at);
    const std::size_t n = col.values.size();
    const double fs = col.sample_rate;
    const long cycle = std::lround(fs / f0);
    if (n == 0 || !(fs > 0) || cycle < 1) throw std::runtime_error("--at: the channel holds no samples to measure");
    if (static_cast<std::size_t>(cycle) > n) throw std::runtime_error("--at: the record is shorter than a cycle");
    const double last = col.start + static_cast<double>(n - 1) / fs;
    if (t < col.start - 1.0 / fs || t > last + 1.0 / fs) {
        char b[120];
        std::snprintf(b, sizeof b, "--at %g s is outside the record: it runs from %g to %g s", t, col.start, last);
        throw std::runtime_error(b);
    }
    const long center = std::lround((t - col.start) * fs);
    i1 = std::min(n, static_cast<std::size_t>(std::max<long>(center, cycle)));
    i0 = i1 - static_cast<std::size_t>(cycle);
    std::size_t missing = 0;
    for (std::size_t k = i0; k < i1; ++k) missing += std::isnan(col.values[k]) ? 1 : 0;
    if (missing > 0)
        throw std::runtime_error("the cycle to " + at + " s holds " + std::to_string(missing) +
                                 " samples the .dat does not have: measure at another --at");
}

inline void rangeIndices(const store::Column& col, bool has, double ws, double we,
                         std::size_t& i0, std::size_t& i1) {
    const std::size_t n = col.values.size();
    if (!has || col.sample_rate <= 0) {
        i0 = 0;
        i1 = n;
        return;
    }
    long a = std::lround((ws - col.start) * col.sample_rate);
    long b = std::lround((we - col.start) * col.sample_rate);
    i0 = a < 0 ? 0 : static_cast<std::size_t>(a);
    i1 = b < 0 ? 0 : static_cast<std::size_t>(b);
    if (i1 > n) i1 = n;
    if (i0 > i1) i0 = i1;
}

// ---- text for a person: lines of at most 80 columns
// What a command writes for a person to read keeps to the width of a
// terminal; --json has the same on one line, for a program.
inline constexpr std::size_t kColumns = 80;

// The columns a line takes: its characters, not the bytes of their UTF-8.
inline std::size_t columns(const std::string& s) {
    std::size_t n = 0;
    for (const char c : s)
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
    return n;
}

// A piece of a line, and what goes before it when it follows another on
// the same line (", ", "; ", " "). A piece is never broken.
struct Piece {
    std::string sep, text;
};

// Pieces on lines of at most kColumns: the first line begins with `first`,
// the others with `cont`. A piece that would pass the width begins a new
// line, and what its separator holds besides blanks (a comma) stays at the
// end of the line before. A piece wider than a line goes on one of its own.
inline std::vector<std::string> packed(const std::string& first, const std::string& cont, const std::vector<Piece>& pieces) {
    std::vector<std::string> lines{first};
    bool fresh = true;   // nothing on the line yet but its beginning
    for (const Piece& p : pieces) {
        std::string& line = lines.back();
        if (fresh) {
            line += p.text;
            fresh = false;
        } else if (columns(line) + columns(p.sep) + columns(p.text) <= kColumns) {
            line += p.sep + p.text;
        } else {
            std::string mark = p.sep;
            while (!mark.empty() && mark.back() == ' ') mark.pop_back();
            line += mark;
            lines.push_back(cont + p.text);
        }
    }
    for (std::string& l : lines)
        while (!l.empty() && l.back() == ' ') l.pop_back();
    return lines;
}

// A sentence on lines of at most kColumns, broken between its words.
inline std::vector<std::string> wrapped(const std::string& first, const std::string& cont, const std::string& text) {
    std::vector<Piece> words;
    std::istringstream in(text);
    for (std::string w; in >> w;) words.push_back({" ", w});
    return packed(first, cont, words);
}

}  // namespace cmdutil

#endif  // COMTRADER_APP_HELPERS_HPP
