#include "io/ComtradeCheck.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>

#include "io/ComtradeReader.hpp"

namespace fs = std::filesystem;

namespace io {

int CheckResult::count(const std::string& severity) const {
    return static_cast<int>(std::count_if(findings.begin(), findings.end(),
                                          [&](const CheckFinding& f) { return f.severity == severity; }));
}

namespace {

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return s.substr(a, b - a);
}
std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}
std::vector<std::string> fields(const std::string& line) {
    std::vector<std::string> f;
    std::size_t from = 0;
    for (;;) {
        const std::size_t comma = line.find(',', from);
        f.push_back(trim(line.substr(from, comma == std::string::npos ? std::string::npos : comma - from)));
        if (comma == std::string::npos) break;
        from = comma + 1;
    }
    return f;
}
bool isInt(const std::string& s, long long* v = nullptr) {
    if (s.empty()) return false;
    std::size_t k = s[0] == '-' || s[0] == '+' ? 1 : 0;
    if (k == s.size() || s.size() - k > 18) return false;
    for (std::size_t i = k; i < s.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    if (v) *v = std::atoll(s.c_str());
    return true;
}
bool isReal(const std::string& s, double* v = nullptr) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double x = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !std::isfinite(x)) return false;
    if (v) *v = x;
    return true;
}
std::string shown(const std::string& s) {
    std::string q = "'";
    for (char c : s.substr(0, 40)) q += static_cast<unsigned char>(c) < 0x20 ? '?' : c;
    return q + (s.size() > 40 ? "...'" : "'");
}
std::string num(double x) {
    char b[40];
    std::snprintf(b, sizeof b, "%.10g", x);
    return b;
}

struct Channel {
    std::string name;
    double lo = 0, hi = 0;   // the range the .cfg gives its values
    bool range = false;
};

struct Cfg {
    std::string revision = "1999";
    int analog = 0, status = 0;
    std::vector<Channel> channels;                 // the analog ones
    int nrates = -1;
    std::vector<std::pair<double, long long>> rates;   // samp, endsamp
    std::string format;
    double timemult = 1.0;
    bool have_first = false, have_trigger = false;
    double first = 0, trigger = 0;                 // s, on one day count
    bool complete = false;                         // read to its last line
};

class Check {
public:
    Check(CheckResult& r, std::string cfg_name, std::string dat_name)
        : r_(r), cfg_name_(std::move(cfg_name)), dat_name_(std::move(dat_name)) {}

    void cfg(const std::string& path);
    void dat(const std::string& path);

private:
    void add(const char* severity, const std::string& file, long line, const char* clause, const std::string& text,
             long sample = 0) {
        r_.findings.push_back({severity, file, line, sample, clause, text});
    }
    void error(long line, const char* clause, const std::string& text) { add("error", cfg_name_, line, clause, text); }
    void warning(long line, const char* clause, const std::string& text) { add("warning", cfg_name_, line, clause, text); }
    void note(long line, const char* clause, const std::string& text) { add("note", cfg_name_, line, clause, text); }

    bool date(const std::vector<std::string>& f, long line, const char* which, double* seconds);
    void ascii(const std::string& path);
    void binary(const std::string& path);
    // one sample's number and stamp, in the .dat's order
    void sample(long k, long long n, bool has_stamp, long long stamp, long line);
    void sampleEnd();

    CheckResult& r_;
    std::string cfg_name_, dat_name_;
    Cfg c_;

    // the samples' numbers and stamps
    long bad_numbers_ = 0, first_bad_number_ = 0, first_bad_number_line_ = 0;
    long long first_bad_number_value_ = 0;
    long stamps_ = 0, no_stamps_ = 0, back_ = 0, first_back_ = 0;
    long long last_stamp_ = 0;
    bool have_last_ = false;
    std::size_t seg_ = 0;
    long seg_first_k_ = 0;
    long long seg_first_stamp_ = 0;
    bool seg_open_ = false;
    double worst_ = 0;          // ticks off the rate
    long worst_k_ = 0;
    long long worst_stamp_ = 0;
    double worst_expected_ = 0, worst_rate_ = 0, worst_seen_rate_ = 0;
    const char* dat_clause_ = "6.3";   // 6.3 an ASCII .dat, 6.5 a binary one
};

// dd/mm/yyyy,hh:mm:ss.ssssss (1991: mm/dd/yy)
bool Check::date(const std::vector<std::string>& f, long line, const char* which, double* seconds) {
    if (f.size() == 2 && f[0].empty() && f[1].empty()) {
        note(line, "5.3.7", std::string("no time of ") + which);
        return false;
    }
    if (f.size() != 2) {
        error(line, "5.3.7", std::string("the time of ") + which + " is a date and a time, two fields: it has " + std::to_string(f.size()));
        return false;
    }
    int a = 0, b = 0, y = 0, hh = 0, mm = 0, used = 0;
    if (std::sscanf(f[0].c_str(), "%d/%d/%d%n", &a, &b, &y, &used) != 3 || used != static_cast<int>(f[0].size())) {
        error(line, "5.3.7", std::string("the date of ") + which + " " + shown(f[0]) + " is not " +
                                 (c_.revision == "1991" ? "mm/dd/yy" : "dd/mm/yyyy"));
        return false;
    }
    const int day = c_.revision == "1991" ? b : a, month = c_.revision == "1991" ? a : b;
    if (month < 1 || month > 12 || day < 1 || day > 31) {
        error(line, "5.3.7", std::string("the date of ") + which + " " + shown(f[0]) + ": day " + std::to_string(day) +
                                 ", month " + std::to_string(month) + (c_.revision == "1991" ? " (mm/dd/yy)" : " (dd/mm/yyyy)"));
        return false;
    }
    const std::size_t ylen = f[0].size() - f[0].rfind('/') - 1;
    if (c_.revision != "1991" && ylen != 4)
        warning(line, "5.3.7", std::string("the year of ") + which + " has " + std::to_string(ylen) + " digits, four in " + c_.revision);
    if (c_.revision == "1991") y += y < 70 ? 2000 : 1900;
    const std::size_t c1 = f[1].find(':'), c2 = c1 == std::string::npos ? c1 : f[1].find(':', c1 + 1);
    double ss = 0;
    if (c2 == std::string::npos || std::sscanf(f[1].c_str(), "%d:%d", &hh, &mm) != 2 || !isReal(f[1].substr(c2 + 1), &ss)) {
        error(line, "5.3.7", std::string("the time of ") + which + " " + shown(f[1]) + " is not hh:mm:ss.ssssss");
        return false;
    }
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss >= 61) {
        error(line, "5.3.7", std::string("the time of ") + which + " " + shown(f[1]) + " is no time of day: " +
                                 (hh < 0 || hh > 23 ? "hour " + std::to_string(hh) : mm < 0 || mm > 59 ? "minute " + std::to_string(mm) : "second " + num(ss)));
        return false;
    }
    const std::size_t dot = f[1].find('.', c2);
    const std::size_t frac = dot == std::string::npos ? 0 : f[1].size() - dot - 1;
    if (frac != 6 && !(c_.revision == "2013" && frac == 9))
        warning(line, "5.3.7", std::string("the seconds of ") + which + " have " + std::to_string(frac) + " decimals, " +
                                   (c_.revision == "2013" ? "six or nine" : "six") + " in " + c_.revision);
    // days from a civil date (Howard Hinnant's), enough to tell two times apart
    const int yy = month <= 2 ? y - 1 : y;
    const long era = (yy >= 0 ? yy : yy - 399) / 400;
    const long yoe = yy - era * 400, doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const long days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy;
    *seconds = days * 86400.0 + hh * 3600.0 + mm * 60.0 + ss;
    return true;
}

void Check::cfg(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot read " + path);
    const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::string> lines;
    long lf_only = 0;
    for (std::size_t from = 0; from < all.size();) {
        const std::size_t nl = all.find('\n', from);
        std::string line = all.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        else if (nl != std::string::npos) ++lf_only;
        if (!line.empty() && line[0] == '\x1a') break;   // the end of the file, as DOS marked it
        lines.push_back(line);
        if (nl == std::string::npos) break;
        from = nl + 1;
    }
    while (!lines.empty() && trim(lines.back()).empty()) lines.pop_back();
    if (lines.empty()) {
        error(0, "5.3", "the .cfg is empty");
        return;
    }
    if (lf_only > 0)
        warning(0, "5.3", std::to_string(lf_only) + " of its " + std::to_string(lines.size()) +
                              " lines end with a line feed alone: the standard ends each with a carriage return and a line feed");
    std::size_t at = 0;   // the next line, from 0
    auto have = [&](const char* what, const char* clause) {
        if (at < lines.size()) return true;
        error(static_cast<long>(lines.size()), clause, std::string("the .cfg ends before ") + what);
        return false;
    };
    auto ln = [&] { return static_cast<long>(at + 1); };

    // station_name,rec_dev_id,rev_year
    {
        const std::vector<std::string> f = fields(lines[at]);
        if (f.size() < 2) error(ln(), "5.3.1", "the first line is station_name,rec_dev_id,rev_year: it has " + std::to_string(f.size()) + " field");
        if (f.size() > 3) error(ln(), "5.3.1", "the first line is station_name,rec_dev_id,rev_year: it has " + std::to_string(f.size()) + " fields");
        if (f.size() >= 3) {
            if (f[2] == "1991" || f[2] == "1999" || f[2] == "2013") c_.revision = f[2];
            else error(ln(), "5.3.1", "the revision year " + shown(f[2]) + " is none of C37.111's (1991, 1999, 2013): checked as 1999");
        } else {
            c_.revision = "1991";
            note(ln(), "5.3.1", "no revision year: a record of 1991, and checked as one");
        }
        for (std::size_t k = 0; k < std::min<std::size_t>(f.size(), 2); ++k)
            if (f[k].size() > 64)
                warning(ln(), "5.3.1", std::string(k == 0 ? "the station's name" : "the device's identifier") + " has " +
                                           std::to_string(f[k].size()) + " characters, 64 at most");
        r_.revision = c_.revision;
        ++at;
    }
    const bool r91 = c_.revision == "1991";

    // TT,##A,##D
    if (!have("the line that counts the channels (TT,##A,##D)", "5.3.2")) return;
    {
        const std::vector<std::string> f = fields(lines[at]);
        long long tt = 0, a = 0, d = 0;
        const bool shape = f.size() == 3 && isInt(f[0], &tt) && f[1].size() > 1 && upper(f[1]).back() == 'A' &&
                           isInt(f[1].substr(0, f[1].size() - 1), &a) && f[2].size() > 1 && upper(f[2]).back() == 'D' &&
                           isInt(f[2].substr(0, f[2].size() - 1), &d) && a >= 0 && d >= 0 && a < 1000000 && d < 1000000;
        if (!shape) {
            error(ln(), "5.3.2", "the second line counts the channels as TT,##A,##D: " + shown(lines[at]));
            return;
        }
        if (tt != a + d)
            error(ln(), "5.3.2", "it counts " + std::to_string(tt) + " channels, and " + std::to_string(a) + " analog with " +
                                     std::to_string(d) + " status are " + std::to_string(a + d));
        if (a + d < 1) error(ln(), "5.3.2", "a record of no channel");
        if (f[1].back() != 'A' || f[2].back() != 'D') warning(ln(), "5.3.2", "the letters after the counts are A and D, capitals");
        c_.analog = static_cast<int>(a);
        c_.status = static_cast<int>(d);
        r_.analog = c_.analog;
        r_.status = c_.status;
        ++at;
    }

    // An,ch_id,ph,ccbm,uu,a,b,skew,min,max,primary,secondary,PS
    std::map<std::string, int> names;
    for (int i = 1; i <= c_.analog; ++i, ++at) {
        if (!have(("analog channel " + std::to_string(i) + " of " + std::to_string(c_.analog)).c_str(), "5.3.3")) return;
        const std::vector<std::string> f = fields(lines[at]);
        const std::size_t want = r91 ? 10 : 13;
        const std::string who = "analog channel " + std::to_string(i);
        Channel ch;
        if (f.size() != want)
            error(ln(), "5.3.3", who + " has " + std::to_string(f.size()) + " fields, " + std::to_string(want) + " in " + c_.revision +
                                     (r91 ? " (An,ch_id,ph,ccbm,uu,a,b,skew,min,max)" : " (An,ch_id,ph,ccbm,uu,a,b,skew,min,max,primary,secondary,PS)"));
        auto get = [&](std::size_t k) { return k < f.size() ? f[k] : std::string(); };
        long long n = 0;
        if (!isInt(get(0), &n) || n != i) error(ln(), "5.3.3", who + " is numbered " + shown(get(0)) + ": the channels count from 1, in order");
        ch.name = get(1);
        if (ch.name.size() > 64) warning(ln(), "5.3.3", who + ": its name has " + std::to_string(ch.name.size()) + " characters, 64 at most");
        if (!ch.name.empty()) ++names["analog " + ch.name];
        if (get(2).size() > 2) warning(ln(), "5.3.3", who + ": its phase " + shown(get(2)) + " has more than two characters");
        if (f.size() > 4 && get(4).empty() && !r91) error(ln(), "5.3.3", who + " (" + ch.name + ") has no unit: it is one character at least");
        double a = 0, b = 0, x = 0;
        if (f.size() > 5 && !isReal(get(5), &a)) error(ln(), "5.3.3", who + ": its multiplier a " + shown(get(5)) + " is not a number");
        else if (f.size() > 5 && a == 0) warning(ln(), "5.3.3", who + " (" + ch.name + "): its multiplier a is 0, every value is b");
        if (f.size() > 6 && !isReal(get(6), &b)) error(ln(), "5.3.3", who + ": its offset b " + shown(get(6)) + " is not a number");
        if (f.size() > 7 && !get(7).empty() && !isReal(get(7), &x)) error(ln(), "5.3.3", who + ": its skew " + shown(get(7)) + " is not a number");
        if (f.size() > 9) {
            double lo = 0, hi = 0;
            const bool whole = isInt(get(8)) && isInt(get(9));
            if (!isReal(get(8), &lo) || !isReal(get(9), &hi)) {
                error(ln(), "5.3.3", who + ": its range " + shown(get(8)) + " to " + shown(get(9)) + " is not two numbers");
            } else {
                if (!whole && c_.revision != "2013") error(ln(), "5.3.3", who + ": its range " + get(8) + " to " + get(9) + " is two integers in " + c_.revision);
                if (lo > hi) error(ln(), "5.3.3", who + " (" + ch.name + "): the least of its range, " + get(8) + ", is above the greatest, " + get(9));
                else { ch.lo = lo; ch.hi = hi; ch.range = true; }
            }
        }
        if (!r91 && f.size() > 12) {
            double pr = 0, se = 0;
            if (!isReal(get(10), &pr) || !isReal(get(11), &se)) error(ln(), "5.3.3", who + ": its ratio " + shown(get(10)) + " to " + shown(get(11)) + " is not two numbers");
            else if (pr <= 0 || se <= 0) warning(ln(), "5.3.3", who + " (" + ch.name + "): its ratio " + get(10) + " to " + get(11) + " has a term that is not above 0");
            if (upper(get(12)) != "P" && upper(get(12)) != "S") error(ln(), "5.3.3", who + ": " + shown(get(12)) + " where P (primary values) or S (secondary) goes");
        }
        c_.channels.push_back(ch);
    }

    // Dn,ch_id,ph,ccbm,y
    for (int i = 1; i <= c_.status; ++i, ++at) {
        if (!have(("status channel " + std::to_string(i) + " of " + std::to_string(c_.status)).c_str(), "5.3.4")) return;
        const std::vector<std::string> f = fields(lines[at]);
        const std::size_t want = r91 ? 3 : 5;
        const std::string who = "status channel " + std::to_string(i);
        if (f.size() != want)
            error(ln(), "5.3.4", who + " has " + std::to_string(f.size()) + " fields, " + std::to_string(want) + " in " + c_.revision +
                                     (r91 ? " (Dn,ch_id,y)" : " (Dn,ch_id,ph,ccbm,y)"));
        long long n = 0;
        if (!isInt(f[0], &n) || n != i) error(ln(), "5.3.4", who + " is numbered " + shown(f[0]) + ": the channels count from 1, in order");
        if (f.size() > 1 && f[1].size() > 64) warning(ln(), "5.3.4", who + ": its name has " + std::to_string(f[1].size()) + " characters, 64 at most");
        if (f.size() > 1 && !f[1].empty()) ++names["status " + f[1]];
        if (f.size() == want && f.back() != "0" && f.back() != "1")
            error(ln(), "5.3.4", who + ": its normal state " + shown(f.back()) + " is 0 or 1");
    }
    for (const auto& [name, times] : names)
        if (times > 1) note(0, "", "the " + name.substr(0, name.find(' ')) + " name " + shown(name.substr(name.find(' ') + 1)) + " is given to " + std::to_string(times) + " channels");

    // lf
    if (!have("the line frequency", "5.3.5")) return;
    {
        const std::string v = trim(lines[at]);
        double lf = 0;
        if (v.empty()) note(ln(), "5.3.5", "no line frequency");
        else if (!isReal(v, &lf) || lf < 0) error(ln(), "5.3.5", "the line frequency " + shown(v) + " is not a number");
        ++at;
    }

    // nrates, then samp,endsamp
    if (!have("the number of sampling rates", "5.3.6")) return;
    {
        long long n = 0;
        if (!isInt(trim(lines[at]), &n) || n < 0 || n > 999) {
            error(ln(), "5.3.6", "the number of sampling rates " + shown(trim(lines[at])) + " is an integer from 0 to 999");
            return;
        }
        c_.nrates = static_cast<int>(n);
        ++at;
        long long last = 0;
        for (int k = 0; k < std::max(1, c_.nrates); ++k, ++at) {
            if (!have("its sampling rates", "5.3.6")) return;
            const std::vector<std::string> f = fields(lines[at]);
            double samp = 0;
            long long end = 0;
            if (f.size() != 2 || !isReal(f[0], &samp) || !isInt(f[1], &end)) {
                error(ln(), "5.3.6", "a sampling rate is samp,endsamp, a number and an integer: " + shown(lines[at]));
                return;
            }
            if (c_.nrates == 0 && samp != 0) warning(ln(), "5.3.6", "with no sampling rate (nrates 0) the rate is written 0, not " + f[0]);
            if (c_.nrates > 0 && samp <= 0) error(ln(), "5.3.6", "the sampling rate " + f[0] + " is not above 0");
            if (end <= last) error(ln(), "5.3.6", "the last sample at this rate, " + f[1] + ", is not after " + (k ? "the rate before it's, " + std::to_string(last) : std::string("the first")));
            last = std::max(last, end);
            c_.rates.push_back({samp, end});
        }
        r_.declared = static_cast<long>(last);
    }

    // the first sample's time, the trigger's
    if (!have("the time of the first sample", "5.3.7")) return;
    c_.have_first = date(fields(lines[at]), ln(), "the first sample", &c_.first);
    ++at;
    if (!have("the time of the trigger", "5.3.7")) return;
    c_.have_trigger = date(fields(lines[at]), ln(), "the trigger", &c_.trigger);
    if (c_.have_first && c_.have_trigger) {
        double length = 0;
        long long from = 0;
        bool known = c_.nrates > 0;
        for (const auto& [samp, end] : c_.rates) {
            if (samp > 0) length += (end - from) / samp;
            else known = false;
            from = end;
        }
        if (c_.trigger < c_.first - 1e-7)
            warning(ln(), "5.3.7", "the trigger is " + num(c_.first - c_.trigger) + " s before the first sample");
        else if (known && c_.trigger > c_.first + length + 1e-7)
            warning(ln(), "5.3.7", "the trigger is " + num(c_.trigger - c_.first) + " s after the first sample, and the record lasts " + num(length) + " s");
    }
    ++at;

    // ft
    if (!have("the .dat's type (ASCII, BINARY)", "5.3.8")) return;
    {
        const std::string v = trim(lines[at]), u = upper(v);
        const bool old = u == "ASCII" || u == "BINARY", late = u == "BINARY32" || u == "FLOAT32";
        if (!old && !late) {
            error(ln(), "5.3.8", "the .dat's type " + shown(v) + " is none of ASCII, BINARY" + (c_.revision == "2013" ? ", BINARY32, FLOAT32" : ""));
            return;
        }
        if (late && c_.revision != "2013") error(ln(), "5.3.8", u + " is a type of 2013, and the record says " + c_.revision);
        if (v != u && v != lower(v)) warning(ln(), "5.3.8", "the .dat's type is written " + shown(v) + ": " + u + " or " + lower(u));
        c_.format = u;
        r_.format = u;
        ++at;
    }
    for (std::size_t k = 0; k < c_.channels.size(); ++k) {
        const Channel& ch = c_.channels[k];
        const double most = c_.format == "BINARY" ? 32767 : c_.format == "ASCII" && c_.revision != "2013" ? 99999 : 0;
        if (ch.range && most > 0 && (ch.lo < -most || ch.hi > most))
            warning(static_cast<long>(3 + k), "5.3.3", "analog channel " + std::to_string(k + 1) + " (" + ch.name + "): its range " + num(ch.lo) + " to " + num(ch.hi) +
                                                   " is beyond what " + (c_.format == "BINARY" ? "a 16-bit .dat" : "an ASCII .dat of " + c_.revision) + " holds, " + num(-most) + " to " + num(most));
    }

    // timemult
    if (r91) {
        if (at < lines.size()) warning(ln(), "", std::to_string(lines.size() - at) + " more line" + (lines.size() - at > 1 ? "s" : "") + " than a .cfg of 1991 has: " + shown(lines[at]));
        c_.complete = true;
        return;
    }
    if (!have("the stamps' multiplier (timemult)", "5.3.9")) return;
    {
        const std::string v = trim(lines[at]);
        double m = 0;
        if (!isReal(v, &m) || m <= 0) error(ln(), "5.3.9", "the stamps' multiplier " + shown(v) + " is not a number above 0");
        else c_.timemult = m;
        ++at;
    }
    if (c_.revision == "2013") {
        // time_code,local_code and tmq_code,leapsec
        if (!have("the time codes of 2013 (time_code,local_code)", "")) return;
        if (fields(lines[at]).size() != 2) error(ln(), "", "2013 writes here time_code,local_code, two fields: " + shown(lines[at]));
        ++at;
        if (!have("the clock's quality of 2013 (tmq_code,leapsec)", "")) return;
        const std::vector<std::string> f = fields(lines[at]);
        if (f.size() != 2) {
            error(ln(), "", "2013 writes here tmq_code,leapsec, two fields: " + shown(lines[at]));
        } else {
            if (f[0].size() != 1 || !std::isxdigit(static_cast<unsigned char>(f[0][0]))) error(ln(), "", "the clock's quality " + shown(f[0]) + " is one hexadecimal digit");
            if (f[1] != "0" && f[1] != "1" && f[1] != "2" && f[1] != "3") error(ln(), "", "the leap second " + shown(f[1]) + " is 0, 1, 2 or 3");
        }
        ++at;
    }
    if (at < lines.size())
        warning(ln(), "", std::to_string(lines.size() - at) + " more line" + (lines.size() - at > 1 ? "s" : "") + " than a .cfg of " + c_.revision + " has: " + shown(lines[at]));
    c_.complete = true;
}

void Check::sample(long k, long long n, bool has_stamp, long long stamp, long line) {
    if (n != k) {
        if (bad_numbers_++ == 0) {
            first_bad_number_ = k;
            first_bad_number_value_ = n;
            first_bad_number_line_ = line;
        }
    }
    if (!has_stamp) {
        ++no_stamps_;
        return;
    }
    ++stamps_;
    if (have_last_ && stamp < last_stamp_ && back_++ == 0) first_back_ = k;
    last_stamp_ = stamp;
    have_last_ = true;
    // against the rate of its part of the record
    while (seg_ < c_.rates.size() && k > c_.rates[seg_].second) {
        ++seg_;
        seg_open_ = false;
    }
    if (c_.nrates <= 0 || seg_ >= c_.rates.size() || c_.rates[seg_].first <= 0) return;
    if (!seg_open_) {
        seg_open_ = true;
        seg_first_k_ = k;
        seg_first_stamp_ = stamp;
        return;
    }
    const double step = 1e6 / (c_.rates[seg_].first * c_.timemult);   // ticks a sample
    const double expected = seg_first_stamp_ + (k - seg_first_k_) * step;
    const double off = std::fabs(stamp - expected);
    if (off > worst_) {
        worst_ = off;
        worst_k_ = k;
        worst_stamp_ = stamp;
        worst_expected_ = expected;
        worst_rate_ = c_.rates[seg_].first;
        worst_seen_rate_ = stamp > seg_first_stamp_ ? (k - seg_first_k_) * 1e6 / ((stamp - seg_first_stamp_) * c_.timemult) : 0;
    }
}

void Check::sampleEnd() {
    if (bad_numbers_ > 0)
        add("error", dat_name_, first_bad_number_line_, dat_clause_, "sample " + std::to_string(first_bad_number_) + " is numbered " +
                std::to_string(first_bad_number_value_) + (bad_numbers_ > 1 ? ", and " + std::to_string(bad_numbers_ - 1) + " more are not numbered in order from 1" : ": the samples count from 1, in order"),
            first_bad_number_);
    if (back_ > 0)
        add("error", dat_name_, 0, dat_clause_, "the stamp of sample " + std::to_string(first_back_) + " is before the one of the sample before it" +
                (back_ > 1 ? ", and so are " + std::to_string(back_ - 1) + " more" : ""), first_back_);
    if (c_.nrates == 0 && no_stamps_ > 0)
        add("error", dat_name_, 0, "5.3.6", std::to_string(no_stamps_) + " samples have no stamp, and the .cfg gives no sampling rate (nrates 0): their times are not known");
    // a stamp is rounded to a tick; half a sample off is another sample's
    // time. A rate that is another one is an error; a clock that drifts, a
    // warning (the rate is what counts, 5.3.6).
    if (worst_rate_ > 0) {
        const double step = 1e6 / (worst_rate_ * c_.timemult);
        if (worst_ > std::max(1.5, 0.5 * step)) {
            const bool other = worst_seen_rate_ > 0 && std::fabs(worst_seen_rate_ - worst_rate_) > 0.005 * worst_rate_;
            add(other ? "error" : "warning", dat_name_, 0, "5.3.6", "the stamps do not follow the sampling rate: sample " + std::to_string(worst_k_) + " is stamped " +
                    num(worst_stamp_ * c_.timemult) + " us, and " + num(worst_expected_ * c_.timemult) + " us by the " + num(worst_rate_) + " Hz the .cfg declares" +
                    (other ? " (the stamps advance as at " + num(std::round(worst_seen_rate_ * 100) / 100) + " Hz)" : ""), worst_k_);
        }
    }
}

void Check::ascii(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot read " + path);
    const std::size_t want = 2 + static_cast<std::size_t>(c_.analog) + static_cast<std::size_t>(c_.status);
    const bool empty_missing = c_.revision == "2013";
    long k = 0, line_no = 0, bad_fields = 0, first_bad_fields = 0, bad_status = 0, first_bad_status = 0;
    long not_numbers = 0, first_not_number = 0, not_whole = 0, first_not_whole = 0, missing = 0;
    std::size_t first_bad_count = 0;
    std::vector<long> out(c_.channels.size(), 0), first_out(c_.channels.size(), 0);
    for (std::string line; std::getline(in, line);) {
        ++line_no;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] == '\x1a') break;   // the end of the file (1999, 6.3)
        if (trim(line).empty()) continue;
        ++k;
        const std::vector<std::string> f = fields(line);
        if (f.size() != want && bad_fields++ == 0) {
            first_bad_fields = line_no;
            first_bad_count = f.size();
        }
        long long n = 0, stamp = 0;
        const bool numbered = !f.empty() && isInt(f[0], &n);
        const bool stamped = f.size() > 1 && isInt(f[1], &stamp);
        sample(k, numbered ? n : -1, stamped, stamp, line_no);
        for (std::size_t c = 0; c < c_.channels.size() && 2 + c < f.size(); ++c) {
            const std::string& v = f[2 + c];
            double x = 0;
            if (v.empty() && empty_missing) { ++missing; continue; }
            if (!isReal(v, &x)) {
                if (not_numbers++ == 0) first_not_number = line_no;
                continue;
            }
            if (!empty_missing && x == 99999) { ++missing; continue; }   // 6.3
            if (!isInt(v) && !empty_missing && not_whole++ == 0) first_not_whole = line_no;
            if (c_.channels[c].range && (x < c_.channels[c].lo || x > c_.channels[c].hi) && out[c]++ == 0) first_out[c] = k;
        }
        for (std::size_t d = 0; d < static_cast<std::size_t>(c_.status) && 2 + c_.channels.size() + d < f.size(); ++d) {
            const std::string& v = f[2 + c_.channels.size() + d];
            if (v != "0" && v != "1" && bad_status++ == 0) first_bad_status = line_no;
        }
    }
    r_.found = k;
    if (bad_fields > 0)
        add("error", dat_name_, first_bad_fields, "6.3", "line " + std::to_string(first_bad_fields) + " has " + std::to_string(first_bad_count) + " fields, and a sample of " +
                std::to_string(c_.analog) + " analog and " + std::to_string(c_.status) + " status channels has " + std::to_string(want) +
                (bad_fields > 1 ? " (" + std::to_string(bad_fields) + " such lines)" : ""));
    if (not_numbers > 0)
        add("error", dat_name_, first_not_number, "6.3", std::to_string(not_numbers) + " analog values are not numbers, the first on line " + std::to_string(first_not_number));
    if (not_whole > 0)
        add("warning", dat_name_, first_not_whole, "6.3", std::to_string(not_whole) + " analog values are not integers, the first on line " + std::to_string(first_not_whole) + ": " + c_.revision + " writes integers");
    if (bad_status > 0)
        add("error", dat_name_, first_bad_status, "6.3", std::to_string(bad_status) + " status values are neither 0 nor 1, the first on line " + std::to_string(first_bad_status));
    for (std::size_t c = 0; c < out.size(); ++c)
        if (out[c] > 0)
            add("warning", dat_name_, 0, "5.3.3", std::to_string(out[c]) + " values of " + c_.channels[c].name + " are outside the range the .cfg gives it (" +
                    num(c_.channels[c].lo) + " to " + num(c_.channels[c].hi) + "), the first at sample " + std::to_string(first_out[c]), first_out[c]);
    if (missing > 0) add("note", dat_name_, 0, "6.3", std::to_string(missing) + " analog values are marked missing");
    sampleEnd();
}

void Check::binary(const std::string& path) {
    dat_clause_ = "6.5";
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(path, ec);
    if (ec) throw std::runtime_error("cannot read " + path);
    const std::size_t width = c_.format == "BINARY" ? 2 : 4, words = (static_cast<std::size_t>(c_.status) + 15) / 16;
    const std::size_t rec = 8 + width * static_cast<std::size_t>(c_.analog) + 2 * words;
    if (size % rec != 0)
        add("error", dat_name_, 0, "6.5", "the .dat has " + std::to_string(size) + " bytes, not a whole number of samples of " + std::to_string(rec) + " bytes (" +
                std::to_string(c_.analog) + " analog and " + std::to_string(c_.status) + " status channels, " + c_.format + ")");
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot read " + path);
    std::vector<unsigned char> b(rec);
    auto u32 = [&](std::size_t at) { return static_cast<std::uint32_t>(b[at]) | static_cast<std::uint32_t>(b[at + 1]) << 8 |
                                            static_cast<std::uint32_t>(b[at + 2]) << 16 | static_cast<std::uint32_t>(b[at + 3]) << 24; };
    long k = 0, missing = 0, spare = 0, first_spare = 0, not_finite = 0, first_not_finite = 0;
    std::vector<long> out(c_.channels.size(), 0), first_out(c_.channels.size(), 0);
    const int used = c_.status % 16;   // of the last status word
    while (in.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(rec))) {
        ++k;
        const std::uint32_t stamp = u32(4);
        sample(k, u32(0), stamp != 0xFFFFFFFFu, stamp, 0);
        for (std::size_t c = 0; c < c_.channels.size(); ++c) {
            const std::size_t at = 8 + width * c;
            double x = 0;
            if (c_.format == "BINARY") {
                const auto v = static_cast<std::int16_t>(static_cast<std::uint16_t>(b[at] | b[at + 1] << 8));
                if (v == INT16_MIN) { ++missing; continue; }
                x = v;
            } else if (c_.format == "BINARY32") {
                const auto v = static_cast<std::int32_t>(u32(at));
                if (v == INT32_MIN) { ++missing; continue; }
                x = v;
            } else {
                const std::uint32_t bits = u32(at);
                float v;
                std::memcpy(&v, &bits, 4);
                if (std::isnan(v)) { ++missing; continue; }
                if (!std::isfinite(v)) {
                    if (not_finite++ == 0) first_not_finite = k;
                    continue;
                }
                x = v;
            }
            if (c_.channels[c].range && (x < c_.channels[c].lo || x > c_.channels[c].hi) && out[c]++ == 0) first_out[c] = k;
        }
        if (used != 0 && words > 0) {
            const std::size_t at = 8 + width * static_cast<std::size_t>(c_.analog) + 2 * (words - 1);
            const unsigned word = b[at] | b[at + 1] << 8;
            if ((word >> used) != 0 && spare++ == 0) first_spare = k;
        }
    }
    r_.found = k;
    for (std::size_t c = 0; c < out.size(); ++c)
        if (out[c] > 0)
            add("warning", dat_name_, 0, "5.3.3", std::to_string(out[c]) + " values of " + c_.channels[c].name + " are outside the range the .cfg gives it (" +
                    num(c_.channels[c].lo) + " to " + num(c_.channels[c].hi) + "), the first at sample " + std::to_string(first_out[c]), first_out[c]);
    if (not_finite > 0) add("error", dat_name_, 0, "", std::to_string(not_finite) + " values are infinite, the first at sample " + std::to_string(first_not_finite), first_not_finite);
    if (spare > 0)
        add("warning", dat_name_, 0, "6.5", "the bits of the last status word past the " + std::to_string(c_.status) + " channels are not 0 in " +
                std::to_string(spare) + " samples, the first at sample " + std::to_string(first_spare), first_spare);
    if (missing > 0) add("note", dat_name_, 0, "6.5", std::to_string(missing) + " analog values are marked missing");
    sampleEnd();
}

void Check::dat(const std::string& path) {
    if (!c_.complete && (c_.format.empty() || c_.rates.empty())) {
        add("note", dat_name_, 0, "", "the .dat is not checked: the .cfg does not say how to read it");
        return;
    }
    if (path.empty()) {
        add("error", cfg_name_, 0, "", "no .dat beside the .cfg: the record has no samples");
        return;
    }
    if (c_.format == "ASCII") ascii(path);
    else binary(path);
    if (r_.declared >= 0 && r_.found >= 0 && r_.found != r_.declared)
        add("error", dat_name_, 0, "5.3.6", "the .dat holds " + std::to_string(r_.found) + " samples, and the .cfg counts " + std::to_string(r_.declared));
}

}  // namespace

CheckResult checkComtrade(const std::string& path) {
    CheckResult r;
    if (ComtradeReader::isCff(path)) {
        if (!fs::exists(path)) throw std::runtime_error("no such file: " + path);
        // its sections, in a folder of the system's that is removed after
        std::error_code ec;
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path dir = fs::temp_directory_path(ec) / ("comtrader-check-" + std::to_string(static_cast<long long>(tick)));
        fs::create_directories(dir, ec);
        if (ec) throw std::runtime_error("no temporary folder to read " + path);
        try {
            const RecordPaths parts = ComtradeReader::splitCff(path, (dir / "record").string());
            r.cfg = path;
            r.dat = path;
            Check check(r, path + " (CFG)", path + " (DAT)");
            check.cfg(parts.cfg);
            check.dat(parts.dat);
        } catch (...) {
            fs::remove_all(dir, ec);
            throw;
        }
        fs::remove_all(dir, ec);
        return r;
    }
    const RecordPaths paths = ComtradeReader::resolve(path);
    r.cfg = paths.cfg;
    r.dat = paths.parts.empty() ? paths.dat : paths.parts.front();
    Check check(r, paths.cfg, paths.parts.empty() ? paths.dat : paths.parts.front() + " and the parts after it");
    check.cfg(paths.cfg);
    if (paths.parts.size() > 0)
        r.findings.push_back({"note", paths.cfg, 0, 0, "6.2", "the samples are in " + std::to_string(paths.parts.size()) + " parts, " +
                                                                  fs::path(paths.parts.front()).filename().string() + " on"});
    check.dat(paths.dat);
    return r;
}

}  // namespace io
