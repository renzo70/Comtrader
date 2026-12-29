//
// Created by renzo.espinoza on 22/12/2020.
//

#include "cfg_digital.hpp"
#include "Quoted.hpp"
#include <sstream>
#include <stdexcept>
#include <cstdlib>

// A status channel's line: Dn,ch_id,ph,ccbm,y from 1999 on, Dn,ch_id,y in
// 1991. By its fields: a line of three is 1991's whatever the revision.
cfg_digital::cfg_digital(string line, string rev_year) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    vector<string> f;
    {
        string x;
        istringstream ss(line);
        while (getline(ss, x, ',')) f.push_back(x);
        if (!line.empty() && line.back() == ',') f.emplace_back();
    }
    auto blank = [](const string& x) { return x.find_first_not_of(" \t") == string::npos; };
    if (f.empty() || blank(f[0])) throw std::runtime_error("a .cfg status line lacks its number: " + quotedText(line));
    try {
        Dn = stoi(f[0]);
    } catch (const std::exception&) {
        throw std::runtime_error("a .cfg status line has " + quotedText(f[0]) + " where its number goes: " + quotedText(line));
    }
    // a field may start with a space, which a reader tolerates (5.3): the
    // text is what is between the spaces
    auto trimmed = [](const string& x) {
        const auto a = x.find_first_not_of(" \t");
        return a == string::npos ? string() : x.substr(a, x.find_last_not_of(" \t") - a + 1);
    };
    ch_id = f.size() > 1 ? trimmed(f[1]) : string();
    const bool r1991 = rev_year == "1991" || f.size() <= 3;
    if (!r1991) {
        ph = f.size() > 2 ? trimmed(f[2]) : string();
        ccbm = f.size() > 3 ? trimmed(f[3]) : string();
    }
    // the normal state, 0 or 1; empty, 0
    const string ys = r1991 ? (f.size() > 2 ? f[2] : string()) : (f.size() > 4 ? f[4] : string());
    y = blank(ys) ? 0 : (std::atoi(ys.c_str()) != 0 ? 1 : 0);
}

cfg_digital::~cfg_digital() {

}

int cfg_digital::get_Dn() const {
    return Dn;
}

string cfg_digital::get_ch_id() const {
    return ch_id;
}

string cfg_digital::get_ph() const {
    return ph;
}

string cfg_digital::get_ccbm() const {
    return ccbm;
}
