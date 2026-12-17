#include "io/CevReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "store/Store.hpp"

namespace io {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// The byte sum of text, mod 2^16: the checksum of a CEV line or block.
unsigned sum16(const std::string& text, std::size_t n) {
    unsigned s = 0;
    for (std::size_t i = 0; i < n; ++i) s += static_cast<unsigned char>(text[i]);
    return s & 0xFFFFu;
}

// Split a CEV line into its fields (quotes removed) and check its checksum,
// the last field: the byte sum of everything before its opening quote.
struct Line {
    std::vector<std::string> fields;
    bool checksum_ok = true;
};

Line splitLine(const std::string& raw) {
    Line out;
    std::string cur;
    bool quoted = false;
    for (char c : raw) {
        if (c == '"') { quoted = !quoted; continue; }
        if (c == ',' && !quoted) { out.fields.push_back(cur); cur.clear(); continue; }
        cur.push_back(c);
    }
    out.fields.push_back(cur);
    const std::size_t q = raw.rfind(",\"");
    if (q != std::string::npos && !out.fields.empty()) {
        const unsigned want = static_cast<unsigned>(std::strtoul(out.fields.back().c_str(), nullptr, 16));
        out.checksum_ok = sum16(raw, q + 1) == want;
        out.fields.pop_back();  // the checksum is not a field
    }
    return out;
}

bool parseNumber(const std::string& s, double& v) {
    const std::string t = trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    v = std::strtod(t.c_str(), &end);
    return end != t.c_str() && *end == '\0';
}

// Days since 1970-01-01 of a civil date (proleptic Gregorian), so that
// timestamps never pass through the local time zone.
long daysFromCivil(long y, unsigned m, unsigned d) {
    y -= m <= 2;
    const long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long>(doe) - 719468;
}

// "dd/mm/yyyy,hh:mm:ss.ffffff", the COMTRADE form the rest of the tool reads.
std::string comtradeStamp(double epoch) {
    const double day = std::floor(epoch / 86400.0);
    double sod = epoch - day * 86400.0;
    long z = static_cast<long>(day) + 719468;
    const long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    const long y = static_cast<long>(yoe) + era * 400 + (m <= 2);
    // (the microseconds of a day do not fit a 32-bit long)
    long long micro = std::llround(sod * 1e6);
    if (micro >= 86400000000LL) micro = 86400000000LL - 1;
    const long hh = static_cast<long>(micro / 3600000000LL), mm = static_cast<long>((micro / 60000000LL) % 60);
    const double ss = static_cast<double>(micro % 60000000LL) / 1e6;
    char b[48];
    std::snprintf(b, sizeof b, "%02u/%02u/%04ld,%02ld:%02ld:%09.6f", d, m, y, hh, mm, ss);
    return b;
}

// "IA(A)" -> IA, A
void nameAndUnit(const std::string& head, std::string& name, std::string& unit) {
    const std::size_t p = head.find('(');
    if (p != std::string::npos && head.back() == ')') {
        name = trim(head.substr(0, p));
        unit = head.substr(p + 1, head.size() - p - 2);
    } else {
        name = trim(head);
        unit.clear();
    }
}

}  // namespace

bool CevReader::matches(const std::string& path) {
    return lower(fs::path(path).extension().string()) == ".cev";
}

Json CevReader::import(const std::string& path, const std::string& record, const fs::path& record_dir) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot open " + path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    // the lines before the settings block; the block is one quoted string
    std::vector<std::string> lines;
    std::string settings;
    bool settings_ok = true;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string l = text.substr(pos, e - pos);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        pos = e + 1;
        if (l.rfind("\"SETTINGS\"", 0) == 0) {
            // the checksum of the block counts its bytes as they are, line ends included
            const std::string blk = text.substr(std::min(pos, text.size()));
            const std::size_t q = blk.rfind(",\"");
            if (q != std::string::npos) {
                const unsigned want = static_cast<unsigned>(std::strtoul(blk.c_str() + q + 2, nullptr, 16));
                settings_ok = sum16(blk, q + 1) == want;
                std::string s = blk.substr(0, q);
                if (!s.empty() && s.front() == '"') s.erase(0, 1);
                if (!s.empty() && s.back() == '"') s.pop_back();
                for (std::size_t k = 0; (k = s.find("\"\"", k)) != std::string::npos; ++k) s.erase(k, 1);
                std::string clean;  // the relay's line ends as \n
                for (char c : s) if (c != '\r') clean.push_back(c);
                settings = clean;
            }
            break;
        }
        if (!trim(l).empty()) lines.push_back(l);
    }
    if (lines.size() < 8) throw std::runtime_error("not a SEL CEV file (too short): " + path);

    int bad = 0;
    std::vector<Line> parsed;
    for (const std::string& l : lines) {
        parsed.push_back(splitLine(l));
        if (!parsed.back().checksum_ok) ++bad;
    }
    if (!settings_ok) ++bad;
    auto field = [](const Line& keys, const Line& vals, const std::string& key) -> std::string {
        for (std::size_t i = 0; i < keys.fields.size() && i < vals.fields.size(); ++i)
            if (keys.fields[i] == key) return trim(vals.fields[i]);
        return "";
    };

    // relay, trigger time, event summary
    const Line &k0 = parsed[0], &v0 = parsed[1], &k1 = parsed[2], &v1 = parsed[3];
    const Line &k2 = parsed[4], &v2 = parsed[5], &heads = parsed[6];
    std::string fid = field(k0, v0, "FID");
    if (fid.rfind("FID=", 0) == 0) fid = fid.substr(4);
    const std::string rid = field(k0, v0, "RID"), sid = field(k0, v0, "SID");
    auto num = [&](const Line& k, const Line& v, const std::string& key, double dflt) {
        double x;
        return parseNumber(field(k, v, key), x) ? x : dflt;
    };
    const double trig_epoch =
        static_cast<double>(daysFromCivil(static_cast<long>(num(k1, v1, "YEAR", 1970)),
                                          static_cast<unsigned>(num(k1, v1, "MONTH", 1)),
                                          static_cast<unsigned>(num(k1, v1, "DAY", 1)))) * 86400.0
        + num(k1, v1, "HOUR", 0) * 3600.0 + num(k1, v1, "MIN", 0) * 60.0 + num(k1, v1, "SEC", 0)
        + num(k1, v1, "MSEC", 0) / 1000.0;
    const double nfreq = num(k2, v2, "NFREQ", 60.0);
    const double spc = num(k2, v2, "SAM/CYC_A", 4.0);
    const double fs = nfreq * spc;

    Json cev = Json::object();
    for (std::size_t i = 0; i < k2.fields.size() && i < v2.fields.size(); ++i) {
        const std::string key = trim(k2.fields[i]), val = trim(v2.fields[i]);
        if (key.empty()) continue;
        double x;
        if (parseNumber(val, x)) cev.put(key, x); else cev.put(key, val);
    }

    // columns: the analog heads up to TRIG, then the digital names
    int trig_col = -1;
    for (std::size_t i = 0; i < heads.fields.size(); ++i)
        if (trim(heads.fields[i]) == "TRIG") { trig_col = static_cast<int>(i); break; }
    if (trig_col < 0 || static_cast<std::size_t>(trig_col) + 1 >= heads.fields.size())
        throw std::runtime_error("CEV: no TRIG column: " + path);
    std::vector<std::string> bits;
    {
        std::string w;
        for (char c : heads.fields[trig_col + 1] + " ") {
            if (std::isspace(static_cast<unsigned char>(c))) { if (!w.empty()) bits.push_back(w); w.clear(); }
            else w.push_back(c);
        }
    }

    const std::size_t n_an = static_cast<std::size_t>(trig_col);
    std::vector<std::vector<double>> an(n_an);
    std::vector<std::vector<bool>> anHas(n_an);
    std::vector<std::string> words;
    long trig_row = -1;
    for (std::size_t r = 7; r < parsed.size(); ++r) {
        const Line& row = parsed[r];
        if (row.fields.size() < n_an + 2) continue;
        for (std::size_t c = 0; c < n_an; ++c) {
            double x;
            const bool ok = parseNumber(row.fields[c], x);
            an[c].push_back(ok ? x : std::numeric_limits<double>::quiet_NaN());
            anHas[c].push_back(ok);
        }
        if (trim(row.fields[n_an]) == ">" && trig_row < 0) trig_row = static_cast<long>(words.size());
        words.push_back(trim(row.fields[n_an + 1]));
    }
    const std::size_t n = words.size();
    if (n == 0) throw std::runtime_error("CEV: no samples: " + path);
    if (trig_row < 0) trig_row = 0;
    const double first_epoch = trig_epoch - static_cast<double>(trig_row) / fs;

    // analog channels: those with values; ANAnn named by the quantity its ERAQnn names
    const double ctr = num(k2, v2, "CTRW", 1.0), ptr = num(k2, v2, "PTRY", 1.0);
    Json analog = Json::object();
    int index = 0;
    for (std::size_t c = 0; c < n_an; ++c) {
        if (std::none_of(anHas[c].begin(), anHas[c].end(), [](bool b) { return b; })) continue;
        std::string name, unit;
        nameAndUnit(trim(heads.fields[c]), name, unit);
        if (name.size() == 5 && name.rfind("ANA", 0) == 0) {
            const std::string q = field(k2, v2, "ERAQ" + name.substr(3));
            if (!q.empty()) name = q;
        }
        const std::string file = store::sanitizeFilename(name) + ".f32";
        std::ofstream out(record_dir / file, std::ios::binary);
        double mn = std::numeric_limits<double>::max(), mx = std::numeric_limits<double>::lowest(), sum = 0, amax = 0;
        std::size_t cnt = 0;
        for (double v : an[c]) {
            const float f = static_cast<float>(v);
            out.write(reinterpret_cast<const char*>(&f), sizeof f);
            if (!std::isfinite(v)) continue;
            mn = std::min(mn, v); mx = std::max(mx, v); sum += v; amax = std::max(amax, std::abs(v)); ++cnt;
        }
        Json stats = Json::object();
        stats.put("min", cnt ? mn : 0.0); stats.put("max", cnt ? mx : 0.0);
        stats.put("mean", cnt ? sum / static_cast<double>(cnt) : 0.0); stats.put("abs_max", amax);
        Json ch = Json::object();
        ch.put("file", file); ch.put("dtype", "<f4");
        ch.put("samples", static_cast<double>(n)); ch.put("unit", unit);
        ch.put("index", static_cast<double>(++index));
        ch.put("stats", stats);
        // the ratios, so that secondary values can be had (impedance --secondary)
        Json ct = Json::object();
        ct.put("an", static_cast<double>(index));
        const char ph = name.size() >= 2 && (name[0] == 'I' || name[0] == 'V') ? name[1] : ' ';
        ct.put("ph", (ph == 'A' || ph == 'B' || ph == 'C') && name.size() == 2 ? std::string(1, ph) : std::string());
        ct.put("uu", unit);
        const bool isI = name.size() == 2 && name[0] == 'I', isV = name.size() == 2 && name[0] == 'V';
        ct.put("primary", isI ? ctr : isV ? ptr : 1.0);
        ct.put("secondary", 1.0);
        ct.put("ps", "P");
        ch.put("comtrade", ct);
        analog.put(name, ch);
    }

    // digital channels: bit k of the hex word is named bits[k], most significant first
    Json dig = Json::object(), dchannels = Json::object();
    int dn = 0;
    for (std::size_t k = 0; k < bits.size(); ++k) {
        if (bits[k] == "*") continue;
        auto state = [&](std::size_t r) {
            const std::string& w = words[r];
            const std::size_t h = k / 4;
            if (h >= w.size()) return 0;
            const int v = std::isdigit(static_cast<unsigned char>(w[h])) ? w[h] - '0'
                                                                         : std::tolower(static_cast<unsigned char>(w[h])) - 'a' + 10;
            return (v >> (3 - static_cast<int>(k % 4))) & 1;
        };
        Json e = Json::object();
        int prev = state(0);
        e.put("initial", static_cast<double>(prev));
        Json tr = Json::array();
        for (std::size_t r = 1; r < n; ++r) {
            const int s = state(r);
            if (s != prev) {
                Json p = Json::array();
                p.push(static_cast<double>(r) / fs);
                p.push(static_cast<double>(s));
                tr.push(p);
                prev = s;
            }
        }
        e.put("transitions", tr);
        dig.put(bits[k], e);
        Json c = Json::object();
        Json ct = Json::object();
        ct.put("dn", static_cast<double>(++dn));
        ct.put("y", 0.0);
        c.put("comtrade", ct);
        dchannels.put(bits[k], c);
    }
    {
        std::ofstream out(record_dir / "digital.json", std::ios::binary);
        out << dig.dump();
    }
    if (!settings.empty()) {
        std::ofstream out(record_dir / "settings.txt", std::ios::binary);
        out << settings;
    }

    Json meta = Json::object();
    meta.put("format", "comtrader-meta");
    meta.put("version", 1.0);
    meta.put("record", record);
    Json source = Json::object();
    source.put("format", "sel-cev");
    source.put("file", path);
    source.put("revision", "SEL CEV");
    source.put("checksum_errors", static_cast<double>(bad));
    meta.put("source", source);
    meta.put("station", sid);
    meta.put("device", rid + (fid.empty() ? "" : " " + fid));
    meta.put("line_frequency", nfreq);
    meta.put("sample_rate", fs);
    meta.put("samples", static_cast<double>(n));
    meta.put("duration", static_cast<double>(n - 1) / fs);
    Json time = Json::object();
    time.put("type", "uniform"); time.put("start", 0.0); time.put("step", 1.0 / fs);
    time.put("samples", static_cast<double>(n)); time.put("unit", "s");
    meta.put("time", time);
    Json ts = Json::object();
    ts.put("first_sample", comtradeStamp(first_epoch));
    ts.put("trigger", comtradeStamp(trig_epoch));
    meta.put("timestamps", ts);
    meta.put("analog", analog);
    Json digital = Json::object();
    digital.put("file", "digital.json");
    digital.put("channels", dchannels);
    meta.put("digital", digital);
    if (!settings.empty()) cev.put("settings_file", "settings.txt");
    meta.put("cev", cev);
    return meta;
}

}  // namespace io
