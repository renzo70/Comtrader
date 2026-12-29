#ifndef COMTRADER_CORE_CIVILTIME_HPP
#define COMTRADER_CORE_CIVILTIME_HPP

// A recorder's clock as a .cfg writes it, counted without the computer's
// time zone or summer time: the date is the recorder's, moved and compared
// as it is.

#include <cstdio>
#include <string>

namespace civil {

// Days from 1970-01-01 to a date (proleptic Gregorian), and back.
inline long long daysFromCivil(long long y, unsigned m, unsigned d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long long>(doe) - 719468;
}

inline void civilFromDays(long long z, long long& y, unsigned& m, unsigned& d) {
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = static_cast<long long>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp + (mp < 10 ? 3 : -9);
    y += m <= 2;
}

// A time of day on a date: whole seconds from 1970 and the fraction, kept
// apart so that two of them differ to the nanosecond.
struct Time {
    long long sec = 0;
    double frac = 0.0;
    bool ok = false;
};

// "dd/mm/yyyy,hh:mm:ss.fffffffff", as the tool keeps a .cfg's dates.
inline Time parse(const std::string& value) {
    Time t;
    int day = 0, month = 0, year = 0, hour = 0, minute = 0, sec = 0;
    char frac[32] = {0};
    const int n = std::sscanf(value.c_str(), "%d/%d/%d,%d:%d:%d.%31[0-9]", &day, &month, &year, &hour, &minute,
                              &sec, frac);
    if (n < 6 || month < 1 || month > 12 || day < 1 || day > 31) return t;
    double f = 0.0, scale = 0.1;
    for (const char* c = frac; *c; ++c, scale *= 0.1) f += (*c - '0') * scale;
    t.sec = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400
            + hour * 3600LL + minute * 60LL + sec;
    t.frac = f;
    t.ok = true;
    return t;
}

// A time as C37.111-1999 writes it, dd/mm/yyyy,hh:mm:ss.ffffff: the
// fraction to the microsecond.
inline std::string format(const Time& t) {
    long long sec = t.sec;
    long long us = static_cast<long long>(t.frac * 1e6 + 0.5);
    if (us >= 1000000) { ++sec; us -= 1000000; }
    long long days = sec / 86400, rest = sec % 86400;
    if (rest < 0) { rest += 86400; --days; }
    long long y;
    unsigned m, d;
    civilFromDays(days, y, m, d);
    char out[64];
    std::snprintf(out, sizeof out, "%02u/%02u/%04lld,%02lld:%02lld:%02lld.%06lld", d, m, y, rest / 3600,
                  rest / 60 % 60, rest % 60, us);
    return out;
}

// a - b, in seconds
inline double between(const Time& a, const Time& b) {
    return static_cast<double>(a.sec - b.sec) + (a.frac - b.frac);
}

// A C37.111-2013 time code (time_code, local_code): the offset from UTC,
// "-5", "+5h30", "0"; ok = false for "x" (not given) or anything else.
inline double utcOffset(const std::string& code, bool& ok) {
    ok = false;
    std::string c;
    for (char ch : code)
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') c += ch;
    if (c.empty()) return 0.0;
    std::size_t i = 0;
    int sign = 1;
    if (c[i] == '+' || c[i] == '-') sign = c[i++] == '-' ? -1 : 1;
    int h = 0, m = 0, digits = 0;
    while (i < c.size() && c[i] >= '0' && c[i] <= '9') { h = h * 10 + (c[i++] - '0'); ++digits; }
    if (digits == 0 || h > 14) return 0.0;
    if (i < c.size() && (c[i] == 'h' || c[i] == 'H')) {
        ++i;
        digits = 0;
        while (i < c.size() && c[i] >= '0' && c[i] <= '9') { m = m * 10 + (c[i++] - '0'); ++digits; }
        if (digits == 0 || m > 59) return 0.0;
    }
    if (i != c.size()) return 0.0;
    ok = true;
    return sign * (h * 3600.0 + m * 60.0);
}

}  // namespace civil

#endif  // COMTRADER_CORE_CIVILTIME_HPP
