#include "store/Store.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/Comtrade.hpp"
#include "io/Pl4Reader.hpp"

namespace store {

std::string sanitizeFilename(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        out.push_back((std::isalnum(u) || c == '_' || c == '-' || c == '.') ? c : '_');
    }
    if (out.empty()) {
        out = "_";
    }
    // a name past what a file system takes (255 bytes): its start, and a
    // hash of all of it to tell two such names apart
    if (out.size() > 96) {
        std::uint32_t hash = 2166136261u;
        for (char c : name) hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
        char tail[10];
        std::snprintf(tail, sizeof tail, "-%08x", static_cast<unsigned>(hash));
        out = out.substr(0, 87) + tail;
    }
    return out;
}

namespace {

// Build the keyed digital.json model from exportSignals' digital output.
Json reshapeDigital(const std::string& digital_json) {
    Json out = Json::object();
    if (digital_json.empty()) {
        return out;
    }
    const Json parsed = Json::parseObject(digital_json);
    const Json* signals = parsed.getValue("signals");
    if (signals == nullptr || !signals->isArray()) {
        return out;
    }
    for (const Json& sig : signals->arrayItems()) {
        Json entry = Json::object();
        entry.put("initial", sig.getDouble("initial", 0.0));
        Json transitions = Json::array();
        if (const Json* changes = sig.getValue("changes"); changes && changes->isArray()) {
            for (const Json& change : changes->arrayItems()) {
                transitions.push(change);  // already [time, state]
            }
        }
        entry.put("transitions", transitions);
        out.put(sig.getString("name", ""), entry);
    }
    return out;
}

}  // namespace

namespace {
Json recordedDigitals(const fs::path& record_dir);
}

// The record's own digitals, and those derived from its analogs
// (derived_digital.json, written by `intervals --as`).
Json allDigitals(const fs::path& record_dir) {
    Json all = recordedDigitals(record_dir);
    const fs::path dp = record_dir / "derived_digital.json";
    if (fs::exists(dp)) {
        std::ifstream di(dp);
        const Json d = Json::parseObject(std::string(std::istreambuf_iterator<char>(di), {}));
        for (const auto& [name, e] : d.objectItems()) all.put(name, e);
    }
    return all;
}

namespace {
Json recordedDigitals(const fs::path& record_dir) {
    const fs::path meta_path = record_dir / "meta.json";
    if (!fs::exists(meta_path)) return Json::object();
    std::ifstream mi(meta_path);
    const Json meta = Json::parseObject(std::string(std::istreambuf_iterator<char>(mi), {}));
    const Json* source = meta.getValue("source");
    // (no source named: a store's own meta, a CTP run's)
    const std::string format = source ? source->getString("format", "comtrade") : "store";
    if (format == "pl4") return Json::object();
    if (format != "comtrade") {  // a store: its digital.json holds them all
        const fs::path dp = record_dir / "digital.json";
        if (!fs::exists(dp)) return Json::object();
        std::ifstream di(dp);
        return Json::parseObject(std::string(std::istreambuf_iterator<char>(di), {}));
    }
    const std::string cfg = source->getString("cfg", ""), dat = source->getString("dat", "");
    std::error_code ec;
    const auto size = fs::file_size(dat, ec);
    // (a file clock counts in a type wider than long long in some libraries)
    const long long mtime = static_cast<long long>(fs::last_write_time(dat, ec).time_since_epoch().count());
    const std::string stamp = dat + "|" + std::to_string(size) + "|" + std::to_string(mtime);
    const fs::path cache = record_dir / "digital_all.json";
    if (fs::exists(cache)) {
        std::ifstream ci(cache);
        const Json c = Json::parseObject(std::string(std::istreambuf_iterator<char>(ci), {}));
        if (c.getString("stamp", "") == stamp)
            if (const Json* ch = c.getValue("channels")) return *ch;
    }
    Comtrade comtrade(cfg, dat);
    comtrade.read_cfg();
    if (comtrade.getDigitalChannelCount() == 0) return Json::object();
    // digitals only: name one analog (an empty list would mean all of them)
    std::vector<std::string> one;
    if (comtrade.getAnalogChannelCount() > 0) one.push_back(comtrade.getAnalogChannelIds().front());
    std::ostringstream analog_csv, digital_json;
    comtrade.exportSignals(analog_csv, digital_json, one, {}, "start", 0.0, 0.0);
    const Json channels = reshapeDigital(digital_json.str());
    Json c = Json::object();
    c.put("stamp", stamp);
    c.put("channels", channels);
    std::ofstream co(cache, std::ios::trunc);
    co << c.dump();
    return channels;
}

}  // namespace

MaterializeResult materialize(const fs::path& record_dir, const Json& meta,
                              const std::string& cfg, const std::string& dat,
                              const std::vector<std::string>& analog_ids,
                              const std::vector<std::string>& digital_ids,
                              const std::string& dtype) {
    const bool f64 = (dtype == "f64");
    const std::string ext = f64 ? ".f64" : ".f32";

    Comtrade comtrade(cfg, dat);
    comtrade.read_cfg();

    // The channels asked for, in that order, as exportSignals takes them:
    // all, or each name found (its first channel of that name).
    const std::vector<std::string> ids = comtrade.getAnalogChannelIds();
    std::vector<std::string> names;
    if (analog_ids.empty()) {
        names = ids;
    } else {
        for (const std::string& id : analog_ids)
            if (std::find(ids.begin(), ids.end(), id) != ids.end()) names.push_back(id);
    }

    // Collision-safe file names within this materialization.
    std::set<std::string> used;
    std::vector<std::string> files;
    files.reserve(names.size());
    for (const std::string& name : names) {
        std::string base = sanitizeFilename(name);
        std::string candidate = base;
        int suffix = 2;
        while (used.count(candidate + ext) != 0) {
            candidate = base + "~" + std::to_string(suffix++);
        }
        used.insert(candidate + ext);
        files.push_back(candidate + ext);
    }

    std::vector<std::ofstream> outputs;
    outputs.reserve(names.size());
    for (const std::string& file : files) {
        outputs.emplace_back(record_dir / file, std::ios::binary | std::ios::trunc);
        if (!outputs.back().is_open()) {
            throw std::runtime_error("cannot write column: " + file);
        }
    }

    // Each sample's values straight into the channels' columns (physical,
    // with NaN where the .dat has none), the digitals as JSON, the stats, in
    // one pass. (Through text, a record of 100 MB took gigabytes and its
    // minutes in the page.)
    std::ostringstream unused;
    std::ostringstream digital_json;
    digital_json << std::setprecision(17);
    const std::function<void(const std::vector<double>&)> sink = [&](const std::vector<double>& values) {
        for (std::size_t k = 0; k < values.size() && k < outputs.size(); ++k) {
            if (f64) {
                outputs[k].write(reinterpret_cast<const char*>(&values[k]), sizeof(double));
            } else {
                // past float's range, the infinity strtof gave (a cast there is undefined)
                const double v = values[k];
                const float f = std::abs(v) > std::numeric_limits<float>::max() && std::isfinite(v)
                                    ? (v > 0 ? std::numeric_limits<float>::infinity()
                                             : -std::numeric_limits<float>::infinity())
                                    : static_cast<float>(v);
                outputs[k].write(reinterpret_cast<const char*>(&f), sizeof(float));
            }
        }
    };
    const ExportResult result = comtrade.exportSignals(
        unused, digital_json, analog_ids, digital_ids, "start", 0.0, 0.0, &sink);

    // Write digital.json in the keyed {NAME:{initial,transitions}} format.
    if (!digital_ids.empty()) {
        const Json digital = reshapeDigital(digital_json.str());
        std::ofstream out(record_dir / "digital.json", std::ios::trunc);
        out << digital.dump();
    }

    // Stats by channel name from the export pass.
    std::unordered_map<std::string, const ExportResult::AnalogStats*> stats_by_name;
    for (const ExportResult::AnalogStats& s : result.analog_stats) {
        stats_by_name[s.name] = &s;
    }

    const Json* meta_analog = meta.getValue("analog");
    Json signals = Json::object();
    for (std::size_t k = 0; k < names.size(); ++k) {
        const std::string& name = names[k];
        Json entry = Json::object();
        entry.put("file", files[k]);
        entry.put("dtype", f64 ? "<f8" : "<f4");
        std::string unit;
        if (meta_analog != nullptr) {
            if (const Json* ch = meta_analog->getValue(name)) {
                unit = ch->getString("unit", "");
            }
        }
        entry.put("unit", unit);
        if (auto it = stats_by_name.find(name); it != stats_by_name.end()) {
            const ExportResult::AnalogStats& s = *it->second;
            entry.put("samples", static_cast<double>(s.samples));
            if (s.missing > 0) entry.put("missing", static_cast<double>(s.missing));
            Json stats = Json::object();
            stats.put("min", s.min);
            stats.put("max", s.max);
            stats.put("mean", s.mean);
            stats.put("abs_max", s.abs_max);
            entry.put("stats", stats);
        }
        signals.put(name, entry);
    }

    MaterializeResult out;
    out.signals = signals;
    out.digital_count = static_cast<int>(result.digital_summary.size());
    return out;
}

MaterializeResult materializePl4(const fs::path& record_dir, const Json& meta,
                                 const std::string& pl4,
                                 const std::vector<std::string>& analog_ids,
                                 const std::string& dtype) {
    const bool f64 = (dtype == "f64");
    const std::string ext = f64 ? ".f64" : ".f32";

    const io::Pl4Data data = io::Pl4Reader::read(pl4);
    std::unordered_map<std::string, std::size_t> by_name;
    for (std::size_t k = 0; k < data.names.size(); ++k) {
        by_name[data.names[k]] = k;
    }

    const Json* meta_analog = meta.getValue("analog");
    std::set<std::string> used;
    Json signals = Json::object();
    for (const std::string& name : analog_ids) {
        const auto it = by_name.find(name);
        if (it == by_name.end()) {
            throw std::runtime_error("channel not in pl4: " + name);
        }
        const std::vector<double>& col = data.values[it->second];

        // Collision-safe file names, same policy as the COMTRADE path.
        const std::string base = sanitizeFilename(name);
        std::string candidate = base;
        int suffix = 2;
        while (used.count(candidate + ext) != 0) {
            candidate = base + "~" + std::to_string(suffix++);
        }
        used.insert(candidate + ext);
        const std::string file = candidate + ext;

        std::ofstream out(record_dir / file, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            throw std::runtime_error("cannot write column: " + file);
        }
        double mn = col.empty() ? 0.0 : col.front();
        double mx = mn, sum = 0.0, abs_max = 0.0;
        for (const double v : col) {
            if (f64) {
                out.write(reinterpret_cast<const char*>(&v), sizeof(double));
            } else {
                const float f = static_cast<float>(v);
                out.write(reinterpret_cast<const char*>(&f), sizeof(float));
            }
            mn = std::min(mn, v);
            mx = std::max(mx, v);
            abs_max = std::max(abs_max, std::abs(v));
            sum += v;
        }

        Json entry = Json::object();
        entry.put("file", file);
        entry.put("dtype", f64 ? "<f8" : "<f4");
        std::string unit;
        if (meta_analog != nullptr) {
            if (const Json* ch = meta_analog->getValue(name)) {
                unit = ch->getString("unit", "");
            }
        }
        entry.put("unit", unit);
        entry.put("samples", static_cast<double>(col.size()));
        Json stats = Json::object();
        stats.put("min", mn);
        stats.put("max", mx);
        stats.put("mean", col.empty() ? 0.0 : sum / static_cast<double>(col.size()));
        stats.put("abs_max", abs_max);
        entry.put("stats", stats);
        signals.put(name, entry);
    }

    MaterializeResult out;
    out.signals = signals;
    out.digital_count = 0;
    return out;
}

namespace {
// The channel's entry in analog{} or derived{}; null if it is neither.
const Json* columnEntry(const Json& meta, const std::string& channel) {
    if (const Json* analog = meta.getValue("analog"))
        if (const Json* e = analog->getValue(channel)) return e;
    if (const Json* derived = meta.getValue("derived"))
        if (const Json* e = derived->getValue(channel)) return e;
    return nullptr;
}
}  // namespace

namespace {
Clock clockFrom(const std::string& name, const Json& c) {
    Clock k;
    k.name = name;
    k.start = c.getDouble("start", 0.0);
    k.step = c.getDouble("step", 0.0);
    k.samples = c.getDouble("samples", 0.0);
    return k;
}
}  // namespace

std::vector<Clock> clocksOf(const Json& meta) {
    std::vector<Clock> out;
    if (const Json* clocks = meta.getValue("clocks"); clocks != nullptr && clocks->isObject()) {
        for (const auto& [name, c] : clocks->objectItems()) out.push_back(clockFrom(name, c));
        std::stable_sort(out.begin(), out.end(), [](const Clock& a, const Clock& b) { return a.step > b.step; });
        return out;
    }
    Clock k;
    if (const Json* time = meta.getValue("time")) k = clockFrom("", *time);
    if (const double rate = meta.getDouble("sample_rate", 0.0); rate > 0.0) k.step = 1.0 / rate;
    if (k.samples == 0.0) k.samples = meta.getDouble("samples", 0.0);
    out.push_back(k);
    return out;
}

Span spanOf(const Json& meta) {
    const std::vector<Clock> clocks = clocksOf(meta);
    Span s;
    if (meta.contains("clocks")) {
        double first = 0.0, last = 0.0;
        bool any = false;
        for (const Clock& c : clocks) {
            if (!(c.samples > 0.0)) continue;
            first = any ? std::min(first, c.start) : c.start;
            last = any ? std::max(last, c.end()) : c.end();
            any = true;
        }
        s.start = first;
        s.duration = last - first;
        return s;
    }
    s.start = clocks.front().start;
    s.duration = meta.getDouble("duration", 0.0);
    if (s.duration == 0.0 && clocks.front().samples > 0.0) s.duration = clocks.front().end() - clocks.front().start;
    return s;
}

double fastestRate(const Json& meta) {
    double rate = 0.0;
    for (const Clock& c : clocksOf(meta)) rate = std::max(rate, c.rate());
    return rate;
}

std::string clockOf(const Json& meta, const std::string& channel) {
    const Json* clocks = meta.getValue("clocks");
    if (clocks == nullptr || !clocks->isObject()) return "";
    const Json* entry = columnEntry(meta, channel);
    if (entry == nullptr) return "";
    if (const std::string said = entry->getString("clock", ""); !said.empty()) return said;
    if (entry->contains("sample_rate")) {
        // a series kept with its own rate and start: on a clock when it has that
        // clock's samples, one for one (a calculation along a clock's signals)
        const double rate = entry->getDouble("sample_rate", 0.0), start = entry->getDouble("start", 0.0);
        if (rate > 0.0)
            for (const Clock& c : clocksOf(meta))
                if (c.step > 0.0 && std::abs(rate * c.step - 1.0) < 1e-9 && std::abs(start - c.start) < 0.5 * c.step &&
                    entry->getDouble("samples", -1.0) == c.samples)
                    return c.name;
        return "";
    }
    return clocks->objectItems().size() == 1 ? clocks->objectItems().begin()->first : std::string();
}

void checkMeta(const Json& meta, const std::string& what) {
    const double version = meta.getDouble("version", 1.0);
    if (version > kMetaVersion) {
        std::ostringstream said;
        said << what << " is written in version " << version << " of the record format, and this comtrader reads up to version "
             << kMetaVersion << ": a newer comtrader reads it";
        throw std::runtime_error(said.str());
    }
    const Json* clocks = meta.getValue("clocks");
    if (clocks == nullptr) return;
    if (!clocks->isObject() || clocks->objectItems().empty())
        throw std::runtime_error(what + ": its clocks say no time base");
    for (const auto& [name, c] : clocks->objectItems()) {
        if (name.empty()) throw std::runtime_error(what + ": a clock without a name");
        if (const std::string type = c.getString("type", "uniform"); type != "uniform")
            throw std::runtime_error(what + ": clock " + name + " is " + type + ", and a clock is read when it is uniform (start, step, samples)");
        if (!(c.getDouble("step", 0.0) > 0.0)) throw std::runtime_error(what + ": clock " + name + " does not say its step");
    }
    const bool several = clocks->objectItems().size() > 1;
    for (const char* kind : {"analog", "derived"}) {
        const Json* signals = meta.getValue(kind);
        if (signals == nullptr || !signals->isObject()) continue;
        for (const auto& [name, entry] : signals->objectItems()) {
            const std::string said = entry.getString("clock", "");
            if (!said.empty() && !clocks->contains(said))
                throw std::runtime_error(what + ": " + name + " is on clock " + said + ", which the record does not have");
            if (said.empty() && several && !entry.contains("sample_rate") && !entry.getString("file", "").empty())
                throw std::runtime_error(what + ": " + name + " does not say which of the record's clocks it is on");
        }
    }
}

Json readMeta(const fs::path& record_dir) {
    const fs::path path = record_dir / "meta.json";
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("record has no meta.json: " + record_dir.filename().string());
    std::ostringstream text;
    text << in.rdbuf();
    Json meta = Json::parseObject(text.str());
    checkMeta(meta, record_dir.filename().string());
    return meta;
}

std::vector<std::string> sumTerms(const Json& meta, const std::string& channel) {
    if (columnEntry(meta, channel) != nullptr || channel.find('+') == std::string::npos) return {channel};
    std::vector<std::string> terms;
    std::size_t from = 0;
    while (true) {
        const std::size_t at = channel.find('+', from);
        std::string term = channel.substr(from, at == std::string::npos ? std::string::npos : at - from);
        while (!term.empty() && term.front() == ' ') term.erase(term.begin());
        while (!term.empty() && term.back() == ' ') term.pop_back();
        if (term.empty()) throw std::runtime_error("a sum with an empty term: " + channel);
        terms.push_back(term);
        if (at == std::string::npos) break;
        from = at + 1;
    }
    return terms;
}

bool hasColumn(const Json& meta, const std::string& channel) {
    try {
        for (const std::string& term : sumTerms(meta, channel))
            if (columnEntry(meta, term) == nullptr) return false;
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

Column readColumn(const fs::path& record_dir, const Json& meta, const std::string& channel) {
    // a sum of channels: each read, and added
    if (const std::vector<std::string> terms = sumTerms(meta, channel); terms.size() > 1) {
        Column sum;
        double ratio = 0.0;   // primary/secondary of the first term, if its values are secondary
        for (std::size_t k = 0; k < terms.size(); ++k) {
            Column c = readColumn(record_dir, meta, terms[k]);
            double r = 0.0;
            if (const Json* ct = columnEntry(meta, terms[k])->getValue("comtrade")) {
                const std::string ps = ct->getString("ps", "");
                const double pr = ct->getDouble("primary", 1.0), se = ct->getDouble("secondary", 1.0);
                if ((ps == "S" || ps == "s") && pr > 0 && se > 0) r = pr / se;
            }
            if (k == 0) {
                sum = std::move(c);
                ratio = r;
                continue;
            }
            if (c.unit != sum.unit)
                throw std::runtime_error(channel + ": " + sum.unit + " and " + c.unit + " do not add");
            if (!(sum.sample_rate > 0) || std::abs(c.sample_rate - sum.sample_rate) > 1e-9 * sum.sample_rate ||
                std::abs(c.start - sum.start) > 0.5 / sum.sample_rate)
                throw std::runtime_error(channel + ": its terms are not on one time base");
            if (std::abs(r - ratio) > 1e-6 * std::max(r, ratio))
                throw std::runtime_error(channel + ": secondary values of different ratios do not add");
            if (c.values.size() < sum.values.size()) sum.values.resize(c.values.size());
            for (std::size_t i = 0; i < sum.values.size(); ++i) sum.values[i] += c.values[i];
        }
        return sum;
    }
    // Locate the channel entry in analog{} or derived{}.
    const Json* entry = columnEntry(meta, channel);
    if (entry == nullptr) {
        throw std::runtime_error("unknown channel: " + channel);
    }
    const std::string file = entry->getString("file", "");
    if (file.empty()) {
        throw std::runtime_error("channel not materialized (select it first): " + channel);
    }
    const bool f64 = entry->getString("dtype", "<f4") == "<f8";

    std::ifstream in(record_dir / file, std::ios::binary);
    if (!in.is_open()) {
        throw std::runtime_error("cannot read column: " + (record_dir / file).string());
    }
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t unit = f64 ? sizeof(double) : sizeof(float);
    const std::size_t n = bytes.size() / unit;

    Column col;
    col.values.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (f64) {
            double d;
            std::memcpy(&d, bytes.data() + i * unit, sizeof(double));
            col.values.push_back(d);
        } else {
            float fl;
            std::memcpy(&fl, bytes.data() + i * unit, sizeof(float));
            col.values.push_back(fl);
        }
    }
    // Default time base from the record; a derived entry may carry its own (a
    // sliding-phasor series, say, runs at fs/stride with a later start).
    col.sample_rate = meta.getDouble("sample_rate", 0.0);
    if (const Json* time = meta.getValue("time")) {
        col.start = time->getDouble("start", 0.0);
        if (col.sample_rate == 0.0) {
            const double step = time->getDouble("step", 0.0);
            col.sample_rate = step > 0 ? 1.0 / step : 0.0;
        }
    }
    // A record of several time bases (DESIGN 21): the signal's own.
    if (const Json* clocks = meta.getValue("clocks"); clocks != nullptr && clocks->isObject()) {
        const std::string name = clockOf(meta, channel);
        if (const Json* c = name.empty() ? nullptr : clocks->getValue(name)) {
            const Clock k = clockFrom(name, *c);
            col.start = k.start;
            col.sample_rate = k.rate();
        } else if (!entry->contains("sample_rate")) {
            throw std::runtime_error(channel + (name.empty() ? " does not say which of the record's clocks it is on"
                                                             : " is on clock " + name + ", which the record does not have"));
        }
    }
    if (entry->contains("sample_rate")) col.sample_rate = entry->getDouble("sample_rate", col.sample_rate);
    if (entry->contains("start")) col.start = entry->getDouble("start", col.start);
    col.unit = entry->getString("unit", "");
    return col;
}

}  // namespace store
