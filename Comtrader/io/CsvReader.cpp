#include "io/CsvReader.hpp"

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

#include "io/CsvTable.hpp"
#include "io/Import.hpp"

namespace io {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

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

void utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// The file as UTF-8 text: a spreadsheet's "Unicode text" is UTF-16.
std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::string b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto u8 = [&](std::size_t i) { return static_cast<unsigned char>(b[i]); };
    if (b.size() >= 2 && ((u8(0) == 0xFF && u8(1) == 0xFE) || (u8(0) == 0xFE && u8(1) == 0xFF))) {
        const bool le = u8(0) == 0xFF;
        std::string out;
        for (std::size_t i = 2; i + 1 < b.size(); i += 2) {
            const unsigned cp = le ? (u8(i) | (u8(i + 1) << 8)) : ((u8(i) << 8) | u8(i + 1));
            utf8(out, cp >= 0xD800 && cp < 0xE000 ? '?' : cp);
        }
        return out;
    }
    if (b.size() >= 3 && u8(0) == 0xEF && u8(1) == 0xBB && u8(2) == 0xBF) b.erase(0, 3);
    return b;
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\n' || c == '\r') {
            out.push_back(cur);
            cur.clear();
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// The fields of a line; sep ' ' is any run of spaces and tabs. Quotes keep
// a separator in a field ("a, b"); a doubled quote is one.
std::vector<std::string> splitFields(const std::string& line, char sep) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false, any = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            if (quoted && i + 1 < line.size() && line[i + 1] == '"') { cur.push_back('"'); ++i; }
            else quoted = !quoted;
            any = true;
            continue;
        }
        const bool is_sep = !quoted && (sep == ' ' ? (c == ' ' || c == '\t') : c == sep);
        if (is_sep) {
            if (sep == ' ' && !any) continue;  // runs of spaces are one
            out.push_back(cur);
            cur.clear();
            any = false;
            continue;
        }
        cur.push_back(c);
        if (!std::isspace(static_cast<unsigned char>(c))) any = true;
    }
    if (sep != ' ' || any) out.push_back(cur);
    return out;
}

bool missing(const std::string& s) {
    const std::string t = lower(trim(s));
    return t.empty() || t == "nan" || t == "-nan" || t == "n/a" || t == "na" || t == "-" || t == "null";
}

bool number(const std::string& s, char dec, double& v) {
    std::string t = trim(s);
    if (t.empty()) return false;
    if (dec == ',') {
        if (t.find('.') != std::string::npos) return false;
        std::replace(t.begin(), t.end(), ',', '.');
    }
    const std::string l = lower(t);
    if (l == "inf" || l == "+inf" || l == "infinity") { v = std::numeric_limits<double>::infinity(); return true; }
    if (l == "-inf" || l == "-infinity") { v = -std::numeric_limits<double>::infinity(); return true; }
    if (!(std::isdigit(static_cast<unsigned char>(t[0])) || t[0] == '-' || t[0] == '+' || t[0] == '.')) return false;
    char* end = nullptr;
    v = std::strtod(t.c_str(), &end);
    return end != t.c_str() && *end == '\0';
}

bool boolean(const std::string& s, double& v) {
    const std::string t = lower(trim(s));
    if (t == "true" || t == "on") { v = 1; return true; }
    if (t == "false" || t == "off") { v = 0; return true; }
    return false;
}

// A date and time, 2024-03-01 12:00:00.000125 (or T between, Z after), or a
// time of day, 12:00:00.000125.
using Stamp = detail::CsvStamp;

bool clock(const std::string& s, double& sod) {
    int h = 0, m = 0;
    char c1 = 0, c2 = 0;
    int used = 0;
    if (std::sscanf(s.c_str(), "%2d%c%2d%c%n", &h, &c1, &m, &c2, &used) != 4 || c1 != ':' || c2 != ':') return false;
    const std::string rest = s.substr(static_cast<std::size_t>(used));
    if (rest.empty() || !std::isdigit(static_cast<unsigned char>(rest[0]))) return false;
    char* end = nullptr;
    const double sec = std::strtod(rest.c_str(), &end);
    std::string tail = trim(end);
    if (!tail.empty() && tail != "Z" && tail != "z") return false;
    if (h < 0 || h > 23 || m < 0 || m > 59 || !(sec >= 0 && sec < 61)) return false;
    sod = h * 3600.0 + m * 60.0 + sec;
    return true;
}

bool stamp(const std::string& raw, Stamp& st) {
    const std::string s = trim(raw);
    int y = 0, mo = 0, d = 0, used = 0;
    if (std::sscanf(s.c_str(), "%4d-%2d-%2d%n", &y, &mo, &d, &used) == 3 && used == 10) {
        if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;
        if (s.size() < 12 || (s[10] != ' ' && s[10] != 'T' && s[10] != 't')) return false;
        if (!clock(s.substr(11), st.sod)) return false;
        st.day = daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d));
        st.dated = true;
        return true;
    }
    st.dated = false;
    st.day = 0;
    return clock(s, st.sod);
}

// whether a field can be a sample of a column (the first may be a time stamp)
bool dataField(const std::string& f, char dec, bool first) {
    double v;
    Stamp st;
    return missing(f) || number(f, dec, v) || boolean(f, v) || (first && stamp(f, st));
}

bool dataLine(const std::vector<std::string>& fields, char dec) {
    bool some = false;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (!dataField(fields[i], dec, i == 0)) return false;
        if (!missing(fields[i])) some = true;
    }
    return some;
}

// "IA (A)" or "IA [A]" -> IA, A
void nameAndUnit(const std::string& head, std::string& name, std::string& unit) {
    const std::string h = trim(head);
    unit.clear();
    name = h;
    if (h.size() >= 3 && (h.back() == ')' || h.back() == ']')) {
        const char open = h.back() == ')' ? '(' : '[';
        const std::size_t p = h.rfind(open);
        if (p != std::string::npos && p > 0) {
            name = trim(h.substr(0, p));
            unit = trim(h.substr(p + 1, h.size() - p - 2));
        }
    }
}

bool unitLike(const std::string& raw) {
    std::string t = trim(raw);
    if (t.size() >= 2 && ((t.front() == '[' && t.back() == ']') || (t.front() == '(' && t.back() == ')')))
        t = trim(t.substr(1, t.size() - 2));
    static const char* const known[] = {"s", "ms", "us", "µs", "μs", "ns", "sec", "A", "kA", "mA", "V", "kV", "mV",
                                        "MV", "Hz", "W", "kW", "MW", "var", "kvar", "Mvar", "VAr", "kVAr", "MVAr",
                                        "VA", "kVA", "MVA", "%", "pu", "p.u.", "deg", "°", "rad", "Ohm", "ohm", "Ω",
                                        "kOhm", "kΩ", "Wb", "T", "N", "Nm", "rpm", "°C", "K"};
    for (const char* k : known)
        if (t == k) return true;
    return false;
}

bool unitRow(const std::vector<std::string>& fields) {
    bool some = false;
    for (const std::string& f : fields) {
        if (trim(f).empty()) continue;
        if (!unitLike(f)) return false;
        some = true;
    }
    return some;
}

bool timeName(const std::string& name) {
    const std::string n = lower(trim(name));
    return n == "t" || n.rfind("time", 0) == 0 || n == "tiempo" || n == "timestamp" || n == "datetime" ||
           n == "date/time" || n == "date time" || n == "zeit" || n == "temps" || n == "seconds" || n == "sec";
}

// seconds per unit of a time column, from its unit or its name ("time_ms")
double timeScale(const std::string& name, const std::string& unit, const std::string& path) {
    std::string u = trim(unit);
    if (u.empty()) {
        const std::string n = lower(trim(name));
        for (const char* suffix : {"ms", "us", "ns", "s"}) {
            const std::string sfx = std::string("_") + suffix;
            if (n.size() > sfx.size() && n.compare(n.size() - sfx.size(), sfx.size(), sfx) == 0) { u = suffix; break; }
        }
    }
    if (u.empty() || u == "s" || u == "sec" || u == "S") return 1.0;
    if (u == "ms") return 1e-3;
    if (u == "us" || u == "µs" || u == "μs") return 1e-6;
    if (u == "ns") return 1e-9;
    if (u == "min") return 60.0;
    throw std::runtime_error(path + ": the time column " + name + " is in '" + u +
                             "', which is not a unit of time it knows (s, ms, us, ns)");
}

std::string sepName(char sep) {
    return sep == ',' ? "comma" : sep == ';' ? "semicolon" : sep == '\t' ? "tab" : "spaces";
}

std::string fmt(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}

}  // namespace

bool CsvReader::matches(const std::string& path) {
    const std::string ext = lower(fs::path(path).extension().string());
    return ext == ".csv" || ext == ".tsv";
}

detail::CsvTable detail::readCsvTable(const std::string& path) {
    const std::vector<std::string> all = splitLines(readText(path));
    std::vector<std::size_t> rows;  // the lines with something in them
    for (std::size_t i = 0; i < all.size(); ++i)
        if (!trim(all[i]).empty()) rows.push_back(i);
    if (rows.empty()) throw std::runtime_error(path + ": empty");

    // the separator and the decimal mark: those that make the last lines
    // numbers in the most columns
    char sep = 0, dec = '.';
    std::size_t ncol = 0;
    {
        const std::size_t from = rows.size() > 30 ? rows.size() - 30 : 0;
        std::size_t best_rows = 0;
        for (const char s : {'\t', ';', ',', ' '}) {
            for (const char d : {'.', ','}) {
                if (d == ',' && s == ',') continue;
                std::size_t good = 0, width = 0;
                for (std::size_t r = from; r < rows.size(); ++r) {
                    const std::vector<std::string> f = splitFields(all[rows[r]], s);
                    if (dataLine(f, d)) { ++good; width = std::max(width, f.size()); }
                }
                // more lines of numbers, then more columns
                if (good > best_rows || (good == best_rows && good > 0 && width > ncol)) {
                    best_rows = good; ncol = width; sep = s; dec = d;
                }
            }
        }
        if (best_rows == 0)
            throw std::runtime_error(path + ": no rows of numbers in it (a CSV of samples has one a row)");
    }

    // the data: from the first line of numbers of that width to the end (a
    // last line or two of text, a footer, is passed over)
    std::size_t first = rows.size();
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const std::vector<std::string> f = splitFields(all[rows[r]], sep);
        if (f.size() == ncol && dataLine(f, dec)) { first = r; break; }
    }
    std::size_t last = rows.size();
    while (last > first && !dataLine(splitFields(all[rows[last - 1]], sep), dec)) --last;

    detail::CsvTable tb;
    for (std::size_t k = first >= 2 ? first - 2 : 0; k < first; ++k) {
        std::vector<std::string> f = splitFields(all[rows[k]], sep);
        if (f.size() == ncol) tb.above.push_back(std::move(f));
        else tb.above.clear();
    }

    // the header: the names, and a row of units under them
    std::vector<std::string> names(ncol), units(ncol);
    bool named = false;
    std::size_t hdr = first;
    if (hdr > 0) {
        std::vector<std::string> above = splitFields(all[rows[hdr - 1]], sep);
        if (above.size() == ncol && unitRow(above) && hdr >= 2 &&
            splitFields(all[rows[hdr - 2]], sep).size() == ncol) {
            units = above;
            for (std::string& u : units) {
                u = trim(u);
                if (u.size() >= 2 && (u.front() == '[' || u.front() == '(')) u = trim(u.substr(1, u.size() - 2));
            }
            --hdr;
            above = splitFields(all[rows[hdr - 1]], sep);
        }
        if (above.size() == ncol) {
            for (std::size_t c = 0; c < ncol; ++c) {
                std::string n, u;
                nameAndUnit(above[c], n, u);
                names[c] = n;
                if (units[c].empty()) units[c] = u;
            }
            named = true;
        }
    }
    std::vector<bool> unnamed(ncol, false);
    for (std::size_t c = 0; c < ncol; ++c)
        if (names[c].empty()) { names[c] = "CH" + std::to_string(c + 1); unnamed[c] = true; }

    // the columns
    std::vector<std::vector<double>> col(ncol);
    std::vector<Stamp> stamps;
    bool stamped = false;
    for (std::size_t c = 0; c < ncol; ++c) col[c].reserve(last - first);
    for (std::size_t r = first; r < last; ++r) {
        const std::size_t line = rows[r] + 1;
        const std::vector<std::string> f = splitFields(all[rows[r]], sep);
        if (f.size() > ncol)
            throw std::runtime_error(path + ": line " + std::to_string(line) + " has " + std::to_string(f.size()) +
                                     " fields, the others " + std::to_string(ncol));
        for (std::size_t c = 0; c < ncol; ++c) {
            const std::string field = c < f.size() ? f[c] : std::string();
            double v = kNaN;
            Stamp st;
            if (missing(field)) {
                v = kNaN;
            } else if (number(field, dec, v) || boolean(field, v)) {
                if (c == 0 && stamped)
                    throw std::runtime_error(path + ": line " + std::to_string(line) + ": " + trim(field) +
                                             " where a date and time should be");
            } else if (c == 0 && stamp(field, st)) {
                if (r != first && !stamped)
                    throw std::runtime_error(path + ": line " + std::to_string(line) + ": a date and time in a column of numbers");
                stamped = true;
                stamps.push_back(st);
                continue;
            } else {
                throw std::runtime_error(path + ": line " + std::to_string(line) + ", column " + names[c] + ": '" +
                                         trim(field) + "' is not a number");
            }
            col[c].push_back(v);
        }
    }
    tb.sep = sep;
    tb.dec = dec;
    tb.ncol = ncol;
    tb.first_line = rows[first];
    tb.names = std::move(names);
    tb.units = std::move(units);
    tb.unnamed = std::move(unnamed);
    tb.named = named;
    tb.col = std::move(col);
    tb.stamps = std::move(stamps);
    tb.stamped = stamped;
    return tb;
}

Json CsvReader::import(const std::string& path, const std::string& record, const fs::path& record_dir,
                       double sample_rate) {
    detail::CsvTable tb = detail::readCsvTable(path);
    const char sep = tb.sep, dec = tb.dec;
    const std::size_t ncol = tb.ncol;
    std::vector<std::string>& names = tb.names;
    const std::vector<std::string>& units = tb.units;
    const std::vector<bool>& unnamed = tb.unnamed;
    const bool named = tb.named, stamped = tb.stamped;
    std::vector<std::vector<double>>& col = tb.col;
    const std::vector<Stamp>& stamps = tb.stamps;
    const std::size_t n = tb.rows();

    // the time column
    int tcol = -1;
    double tscale = 1.0;
    if (stamped) {
        tcol = 0;
    } else if (named) {
        for (std::size_t c = 0; c < ncol; ++c)
            if (timeName(names[c])) { tcol = static_cast<int>(c); break; }
        if (tcol >= 0) tscale = timeScale(names[tcol], units[tcol], path);
    } else if (!(sample_rate > 0) && ncol >= 2) {
        tcol = 0;  // no names: the first column, if it is a time
    }

    ImportRecord rec;
    rec.record = record;
    rec.format = "csv";
    rec.file = path;
    rec.station = fs::path(path).stem().string();
    Json source = Json::object();
    source.put("revision", "CSV");
    source.put("separator", sepName(sep));
    source.put("decimal", dec == ',' ? "comma" : "point");
    source.put("header_lines", static_cast<double>(tb.first_line));

    if (tcol >= 0) {
        std::vector<double> t(n);
        if (stamped) {
            if (stamps.size() != n) throw std::runtime_error(path + ": a row with no date and time");
            long extra = 0;
            for (std::size_t i = 0; i < n; ++i) {
                // a time of day only: past midnight, the next day
                if (!stamps[i].dated && i > 0 && stamps[i].sod + 43200.0 < stamps[i - 1].sod) extra += 1;
                t[i] = static_cast<double>(stamps[i].day + extra - stamps[0].day) * 86400.0 + stamps[i].sod - stamps[0].sod;
            }
        } else {
            for (std::size_t i = 0; i < n; ++i) t[i] = col[tcol][i] * tscale;
        }
        const std::string what = path + ": the time (" + names[tcol] + ")";
        TimeBase tb;
        if (!named && !stamped) {
            // no names: the first column is the time only if it is one
            try {
                tb = uniformTime(t, what);
            } catch (const std::exception&) {
                throw std::runtime_error(path + ": no time column (no names over the columns, and the first is "
                                         "not a time): give its sampling rate: comtrader open FILE --rate HZ");
            }
        } else {
            tb = uniformTime(t, what);
        }
        if (sample_rate > 0 && std::abs(sample_rate - tb.rate) > 1e-3 * tb.rate)
            throw std::runtime_error(path + ": its time says " + fmt(tb.rate) + " Hz, not the " + fmt(sample_rate) +
                                     " Hz given");
        rec.sample_rate = tb.rate;
        if (stamped) {
            rec.start = 0.0;
            if (stamps[0].dated) {
                rec.first_sample = comtradeStamp(static_cast<double>(stamps[0].day) * 86400.0 + stamps[0].sod);
                rec.trigger = rec.first_sample;
            } else {
                char b[32];
                const double s = stamps[0].sod;
                std::snprintf(b, sizeof b, "%02d:%02d:%09.6f", static_cast<int>(s / 3600), static_cast<int>(std::fmod(s, 3600) / 60),
                              std::fmod(s, 60.0));
                source.put("clock", b);
            }
        } else {
            rec.start = tb.start;
        }
        source.put("time_column", names[tcol]);
        source.put("time_unit", stamped ? std::string("date and time") : tscale == 1.0 ? "s" : tscale == 1e-3 ? "ms"
                                : tscale == 1e-6 ? "us" : tscale == 1e-9 ? "ns" : "min");
    } else {
        if (!(sample_rate > 0))
            throw std::runtime_error(path + ": no time column (none named time, t, timestamp...): give its sampling "
                                     "rate: comtrader open FILE --rate HZ");
        rec.sample_rate = sample_rate;
        source.put("time_column", "");
    }

    // the channels: a column of 0 and 1 holding both is a digital one
    for (std::size_t c = 0; c < ncol; ++c) {
        if (static_cast<int>(c) == tcol) continue;
        // (a separator closing every line leaves a column of nothing)
        if (unnamed[c] && std::none_of(col[c].begin(), col[c].end(), [](double v) { return std::isfinite(v); })) continue;
        bool zero = false, one = false, binary = true;
        for (double v : col[c]) {
            if (v == 0.0) zero = true;
            else if (v == 1.0) one = true;
            else { binary = false; break; }
        }
        if (binary && zero && one) {
            ImportDigital d;
            d.name = names[c];
            d.states.reserve(n);
            for (double v : col[c]) d.states.push_back(v == 1.0 ? 1 : 0);
            rec.digital.push_back(std::move(d));
        } else {
            ImportAnalog a;
            a.name = names[c];
            a.unit = units[c];
            a.values = std::move(col[c]);
            rec.analog.push_back(std::move(a));
        }
    }
    if (rec.analog.empty() && rec.digital.empty()) throw std::runtime_error(path + ": a time column and nothing else");
    rec.source = source;
    return writeStore(std::move(rec), record_dir);
}

}  // namespace io
