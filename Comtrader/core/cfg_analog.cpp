//
// Created by renzo.espinoza on 22/12/2020.
//

#include "cfg_analog.hpp"
#include "Quoted.hpp"
#include <sstream>
#include <stdexcept>
#include <cctype>

namespace {

// A .cfg line's fields, split at the commas; the line's end (CR) dropped.
vector<string> fieldsOf(string line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    vector<string> out;
    string f;
    istringstream ss(line);
    while (getline(ss, f, ',')) out.push_back(f);
    if (!line.empty() && line.back() == ',') out.emplace_back();
    return out;
}

bool blankField(const string& f) { return f.find_first_not_of(" \t") == string::npos; }

// A number of the line. A critical field (C37.111's word) must be there; a
// non-critical one may be empty, and then has its default.
double number(const vector<string>& f, size_t i, double fallback, bool critical, const string& line) {
    if (i >= f.size() || blankField(f[i])) {
        if (critical) throw std::runtime_error("a .cfg channel line lacks a field it needs: " + quotedText(line));
        return fallback;
    }
    try {
        return stod(f[i]);
    } catch (const std::exception&) {
        throw std::runtime_error("a .cfg channel line has " + quotedText(f[i]) + " where a number goes: " + quotedText(line));
    }
}

}  // namespace

// An analog channel's line: An,ch_id,ph,ccbm,uu,a,b,skew,min,max, and from
// 1999 on primary,secondary,PS. A line with ten fields is read as 1991's
// whatever the revision (some recorders write them so); the ratio is then
// 1:1 and P/S unknown.
cfg_analog::cfg_analog(string line, string rev_year) {
    const vector<string> f = fieldsOf(line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    An = static_cast<int>(number(f, 0, 0, true, line));
    // a field may start with a space, which a reader tolerates (5.3): the
    // text is what is between the spaces
    auto trimmed = [](const string& x) {
        const auto a = x.find_first_not_of(" \t");
        return a == string::npos ? string() : x.substr(a, x.find_last_not_of(" \t") - a + 1);
    };
    ch_id = f.size() > 1 ? trimmed(f[1]) : string();
    ph = f.size() > 2 ? trimmed(f[2]) : string();
    ccbm = f.size() > 3 ? trimmed(f[3]) : string();
    uu = f.size() > 4 ? trimmed(f[4]) : string();
    a = number(f, 5, 1.0, true, line);
    b = number(f, 6, 0.0, true, line);
    skew = number(f, 7, 0.0, false, line);
    min = number(f, 8, 0.0, false, line);
    max = number(f, 9, 0.0, false, line);
    if (rev_year != "1991" && f.size() > 10) {
        primary = number(f, 10, 1.0, false, line);
        secondary = number(f, 11, 1.0, false, line);
        if (!(primary > 0)) primary = 1.0;
        if (!(secondary > 0)) secondary = 1.0;
        const string ps = f.size() > 12 ? f[12] : string();
        const auto at = ps.find_first_not_of(" \t");
        PS = at == string::npos ? '\0' : static_cast<char>(toupper(static_cast<unsigned char>(ps[at])));
    }
}

cfg_analog::~cfg_analog() {
    // TODO Auto-generated destructor stub
}

float cfg_analog::calculate(int val) const {

    return val*a+b;
}

string cfg_analog::get_ch_id() const {
    return ch_id;
}
