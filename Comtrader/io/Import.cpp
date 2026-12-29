#include "io/Import.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>

#include "store/Store.hpp"

namespace io {

namespace {

std::string fmt(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}

// a name not taken yet: NAME, NAME_2, NAME_3...
std::string unique(const std::string& name, std::set<std::string>& taken) {
    std::string base = name.empty() ? std::string("CH") : name;
    std::string n = base;
    for (int k = 2; taken.count(n) != 0; ++k) n = base + "_" + std::to_string(k);
    taken.insert(n);
    return n;
}

}  // namespace

Json writeStore(ImportRecord r, const fs::path& record_dir) {
    if (!(r.sample_rate > 0)) throw std::runtime_error(r.file + ": no sampling rate");
    if (r.analog.empty() && r.digital.empty()) throw std::runtime_error(r.file + ": no channels");
    std::size_t n = r.samples;
    if (!r.analog.empty()) n = r.analog.front().values.size();
    else
        for (const ImportDigital& d : r.digital)
            if (!d.by_change) { n = d.states.size(); break; }
    if (n == 0) throw std::runtime_error(r.file + ": no samples");
    fs::create_directories(record_dir);

    std::set<std::string> names, files;
    Json analog = Json::object();
    int index = 0;
    for (ImportAnalog& a : r.analog) {
        if (a.values.size() != n) throw std::runtime_error(r.file + ": " + a.name + " is not as long as the others");
        a.name = unique(a.name, names);
        const std::string file = unique(store::sanitizeFilename(a.name), files) + ".f32";
        std::ofstream out(record_dir / file, std::ios::binary);
        double mn = std::numeric_limits<double>::max(), mx = std::numeric_limits<double>::lowest(), sum = 0, amax = 0;
        std::size_t cnt = 0;
        for (double v : a.values) {
            const float f = static_cast<float>(v);
            out.write(reinterpret_cast<const char*>(&f), sizeof f);
            if (!std::isfinite(v)) continue;
            mn = std::min(mn, v); mx = std::max(mx, v); sum += v; amax = std::max(amax, std::abs(v)); ++cnt;
        }
        if (!out) throw std::runtime_error("cannot write " + (record_dir / file).string());
        Json stats = Json::object();
        stats.put("min", cnt ? mn : 0.0); stats.put("max", cnt ? mx : 0.0);
        stats.put("mean", cnt ? sum / static_cast<double>(cnt) : 0.0); stats.put("abs_max", amax);
        Json ch = Json::object();
        ch.put("file", file); ch.put("dtype", "<f4");
        ch.put("samples", static_cast<double>(n)); ch.put("unit", a.unit);
        ch.put("index", static_cast<double>(++index));
        ch.put("stats", stats);
        analog.put(a.name, ch);
    }

    // digital channels: the state each sample holds, as its changes in the file's time
    Json dig = Json::object(), dchannels = Json::object();
    int dn = 0;
    for (ImportDigital& d : r.digital) {
        if (!d.by_change && d.states.size() != n)
            throw std::runtime_error(r.file + ": " + d.name + " is not as long as the others");
        d.name = unique(d.name, names);
        Json e = Json::object();
        int prev = d.by_change ? (d.initial != 0) : (d.states[0] != 0);
        e.put("initial", static_cast<double>(prev));
        Json tr = Json::array();
        for (const auto& [t, v] : d.changes) {
            const int st = v != 0;
            if (st == prev) continue;
            Json p = Json::array();
            p.push(t);
            p.push(static_cast<double>(st));
            tr.push(p);
            prev = st;
        }
        for (std::size_t i = 1; !d.by_change && i < n; ++i) {
            const int s = d.states[i] != 0;
            if (s == prev) continue;
            Json p = Json::array();
            p.push(r.start + static_cast<double>(i) / r.sample_rate);
            p.push(static_cast<double>(s));
            tr.push(p);
            prev = s;
        }
        e.put("transitions", tr);
        dig.put(d.name, e);
        Json ct = Json::object();
        ct.put("dn", static_cast<double>(++dn));
        ct.put("y", 0.0);
        Json c = Json::object();
        c.put("comtrade", ct);
        dchannels.put(d.name, c);
    }
    {
        std::ofstream out(record_dir / "digital.json", std::ios::binary);
        out << dig.dump();
    }

    Json source = r.source.isObject() ? r.source : Json::object();
    source.put("format", r.format);
    source.put("file", r.file);
    Json meta = Json::object();
    meta.put("format", "comtrader-meta");
    meta.put("version", 1.0);
    meta.put("record", r.record);
    meta.put("source", source);
    meta.put("station", r.station);
    meta.put("device", r.device);
    meta.put("line_frequency", r.line_frequency);
    meta.put("sample_rate", r.sample_rate);
    meta.put("samples", static_cast<double>(n));
    meta.put("duration", static_cast<double>(n - 1) / r.sample_rate);
    Json time = Json::object();
    time.put("type", "uniform"); time.put("start", r.start); time.put("step", 1.0 / r.sample_rate);
    time.put("samples", static_cast<double>(n)); time.put("unit", "s");
    meta.put("time", time);
    Json ts = Json::object();
    ts.put("first_sample", r.first_sample);
    ts.put("trigger", r.trigger);
    meta.put("timestamps", ts);
    meta.put("analog", analog);
    Json digital = Json::object();
    digital.put("file", "digital.json");
    digital.put("channels", dchannels);
    meta.put("digital", digital);
    for (const auto& [k, v] : r.more.objectItems()) meta.put(k, v);
    return meta;
}

TimeBase uniformTime(const std::vector<double>& t, const std::string& what, double tolerance) {
    const std::size_t n = t.size();
    if (n < 2) throw std::runtime_error(what + ": one sample: no rate in it");
    for (std::size_t i = 0; i < n; ++i)
        if (!std::isfinite(t[i])) throw std::runtime_error(what + ": no time at sample " + std::to_string(i + 1));
    // the line through them all (least squares over the sample index)
    const double im = static_cast<double>(n - 1) / 2.0;
    double tm = 0;
    for (double v : t) tm += v;
    tm /= static_cast<double>(n);
    double sxy = 0, sxx = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double di = static_cast<double>(i) - im;
        sxy += di * (t[i] - tm);
        sxx += di * di;
    }
    const double step = sxy / sxx;
    // the first step that is not like the others, for the message
    auto odd = [&]() {
        std::vector<double> steps(n - 1);
        for (std::size_t i = 1; i < n; ++i) steps[i - 1] = t[i] - t[i - 1];
        std::vector<double> s = steps;
        std::nth_element(s.begin(), s.begin() + static_cast<long>(s.size() / 2), s.end());
        const double med = s[s.size() / 2];
        for (std::size_t i = 0; i < steps.size(); ++i)
            if (!(std::abs(steps[i] - med) <= 0.5 * std::abs(med)))
                return what + ": not one rate: from sample " + std::to_string(i + 1) + " to " +
                       std::to_string(i + 2) + " the time steps " + fmt(steps[i]) + " s, elsewhere " + fmt(med) +
                       " s (a gap, a jump, or two rates)";
        return what + ": not one rate: its steps drift (from " + fmt(steps.front()) + " s to " + fmt(steps.back()) +
               " s)";
    };
    if (!(step > 0)) {
        for (std::size_t i = 1; i < n; ++i)
            if (!(t[i] > t[i - 1]))
                throw std::runtime_error(what + ": the time does not grow: sample " + std::to_string(i + 1) + " is at " +
                                         fmt(t[i]) + " s, the one before at " + fmt(t[i - 1]) + " s");
        throw std::runtime_error(odd());
    }
    // each time one step after the one before (a time printed with fewer
    // digits than a step needs is still one step on, rounded)...
    for (std::size_t i = 1; i < n; ++i)
        if (std::llround((t[i] - t[i - 1]) / step) != 1) throw std::runtime_error(odd());
    // ...and none drifting away from the line through them all
    const double a = tm - step * im;
    for (std::size_t i = 0; i < n; ++i)
        if (std::abs(t[i] - (a + step * static_cast<double>(i))) > tolerance * step) throw std::runtime_error(odd());
    double rate = 1.0 / step;
    // printed times give the rate to a few parts in a million: 3000, not 2999.9998
    if (const double r = std::round(rate); std::abs(rate - r) <= 1e-5 * rate) rate = r;
    return {t[0], rate};
}

long daysFromCivil(long y, unsigned m, unsigned d) {
    y -= m <= 2;
    const long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long>(doe) - 719468;
}

std::string comtradeStamp(double epoch) {
    const double day = std::floor(epoch / 86400.0);
    const double sod = epoch - day * 86400.0;
    const long z = static_cast<long>(day) + 719468;
    const long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    const long y = static_cast<long>(yoe) + era * 400 + (m <= 2);
    long long micro = std::llround(sod * 1e6);
    if (micro >= 86400000000LL) micro = 86400000000LL - 1;
    const long hh = static_cast<long>(micro / 3600000000LL), mm = static_cast<long>((micro / 60000000LL) % 60);
    const long us = static_cast<long>(micro % 60000000LL);
    char b[64];
    std::snprintf(b, sizeof b, "%02u/%02u/%04ld,%02ld:%02ld:%02ld.%06ld", d, m, y, hh, mm, us / 1000000L, us % 1000000L);
    return b;
}

}  // namespace io
