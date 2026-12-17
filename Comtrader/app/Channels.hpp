#ifndef COMTRADER_APP_CHANNELS_HPP
#define COMTRADER_APP_CHANNELS_HPP

// What the commands that work with no spec (look, analyze) read from a
// record's channel names: the bay a channel belongs to, its quantity, its
// phase; and the digitals an engineer looks for first.

#include <algorithm>
#include <array>
#include <cctype>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "app/Cli.hpp"
#include "app/Commands.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"

namespace chan {

// An ATP node name without its phase letter (BUS3A -> BUS3), or "" when it
// has none.
inline std::string nodeOf(const std::string& n) {
    if (n.size() < 2) return "";
    const char e = n.back();
    return (e == 'A' || e == 'B' || e == 'C') ? n.substr(0, n.size() - 1) : "";
}

// A .pl4 channel (V_BUS3A, I_BUS1A_L1F1A): its bay is the node or the branch
// without the phase, its label the phase. False if the name is not one.
inline bool atpName(const std::string& ch, std::string& bay, std::string& label) {
    if (ch.size() < 4 || (ch[0] != 'V' && ch[0] != 'I') || ch[1] != '_') return false;
    const std::string rest = ch.substr(2);
    const auto us = rest.find('_');
    const std::string from = us == std::string::npos ? rest : rest.substr(0, us);
    const std::string to = us == std::string::npos ? "" : rest.substr(us + 1);
    const std::string nf = nodeOf(from);
    if (nf.empty()) return false;
    if (!to.empty() && to != "GND" && to != "FLT") {
        const std::string nt = nodeOf(to);
        if (nt.empty() || to.back() != from.back()) return false;
        bay = nf + "-" + nt;
    } else {
        bay = to.empty() ? nf : nf + "-" + to;
    }
    label = std::string(1, static_cast<char>(std::tolower(static_cast<unsigned char>(from.back()))));
    return true;
}

// A relay's own short names: a quantity, a phase and what it measures, IAW,
// VBY, INX (SEL: terminal W, X; voltages Y, Z). Not VAB, a line voltage.
inline bool relayName(const std::string& ch, std::string& bay, std::string& label) {
    if (ch.size() < 3 || ch.size() > 6) return false;
    const char q = static_cast<char>(std::toupper(static_cast<unsigned char>(ch[0])));
    const char p = static_cast<char>(std::toupper(static_cast<unsigned char>(ch[1])));
    if ((q != 'I' && q != 'V') || (p != 'A' && p != 'B' && p != 'C' && p != 'N')) return false;
    const std::string rest = ch.substr(2);
    if (!std::all_of(rest.begin(), rest.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)); }))
        return false;
    if (rest.size() == 1 && (rest[0] == 'A' || rest[0] == 'B' || rest[0] == 'C')) return false;
    bay = rest;
    label = ch.substr(0, 2);
    return true;
}

// The bay of a channel and its label in it: an ATP name, a relay's short
// name, or what comes before the last word ("B VA" -> bay B, label VA).
inline void split(const std::string& ch, std::string& bay, std::string& label) {
    if (atpName(ch, bay, label) || relayName(ch, bay, label)) return;
    const auto sp = ch.find_last_of(' ');
    bay = sp == std::string::npos ? std::string() : ch.substr(0, sp);
    label = sp == std::string::npos ? ch : ch.substr(sp + 1);
}

// A record that says what its channels are (a CTP run, a live run: DESIGN
// 5.3) groups them: "P.v": {"set": "ac3", "channels": {"a": "P.a.v", ...}}.
// The group a channel is a member of and which member; false if none.
inline bool groupOf(const ctjson::Json& meta, const std::string& ch, std::string& group, std::string& member,
                    std::string& set) {
    const ctjson::Json* gs = meta.getValue("groups");
    if (gs == nullptr) return false;
    for (const auto& [name, g] : gs->objectItems()) {
        const ctjson::Json* m = g.getValue("channels");
        if (m == nullptr) continue;
        for (const auto& item : m->objectItems())
            if (m->getString(item.first) == ch) {
                const std::string& mem = item.first;
                group = name;
                member = mem;
                set = g.getString("set", "");
                return true;
            }
    }
    return false;
}

// The bay and the label of a channel, by what the record says of it first
// (a three-phase group's member: bay the group, label its phase, "A"), by
// its name otherwise.
inline void describe(const ctjson::Json& meta, const std::string& ch, std::string& bay, std::string& label) {
    std::string group, member, set;
    if (groupOf(meta, ch, group, member, set) && set == "ac3" && member.size() == 1) {
        bay = group;
        label = std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(member[0]))));
        return;
    }
    split(ch, bay, label);
}


// A digital an engineer looks for first: a trip, a breaker's contact, a
// pickup or start. The rest are in `soe`.
inline bool keyDigital(const std::string& name) {
    std::string u = name;
    for (char& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    auto has = [&](const char* w) { return u.find(w) != std::string::npos; };
    return has("TRIP") || u.rfind("52", 0) == 0 || has("BRK") || has("BKR") || has("BREAKER") ||
           has("PICKUP") || has("START") || u == "PU" || u == "TRP";
}

// What a channel measures, from its unit (kV, A) or, without one, from its
// name: "v", "i", or the unit itself.
inline std::string quantityOf(const std::string& name, const std::string& unit_in) {
    std::string u = unit_in;
    for (char& ch : u) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (!u.empty() && u.back() == 'v') return "v";
    if (!u.empty() && u.back() == 'a') return "i";
    if (u.empty()) {
        const std::string w = name.substr(name.find_last_of(' ') == std::string::npos ? 0 : name.find_last_of(' ') + 1);
        const char f = w.empty() ? '\0' : static_cast<char>(std::toupper(static_cast<unsigned char>(w[0])));
        if (f == 'V' || f == 'U') return "v";
        if (f == 'I') return "i";
        return "x";
    }
    return unit_in;
}

// The phase a label names: 0, 1, 2 for a, b, c; -1 for none (a residual, a
// line voltage VAB, a direct voltage). `scheme` says how: 0 by the letters
// A B C at its end, 1 by 1 2 3 (L1, U2), 2 by R S T.
inline int phaseOf(const std::string& label_in, int scheme) {
    std::string w = label_in;
    for (char& c : w) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (w.empty()) return -1;
    static const char* const kLetters[3] = {"ABC", "123", "RST"};
    const std::string set = kLetters[scheme];
    const auto at = set.find(w.back());
    if (at == std::string::npos) return -1;
    // VAB, UBC, I12: between two phases, not one
    if (w.size() >= 3 && set.find(w[w.size() - 2]) != std::string::npos) return -1;
    return static_cast<int>(at);
}

}  // namespace chan

namespace commands {

// Run another command in-process with its output swallowed.
inline int quietly(int (*cmd)(const cli::Args&), const std::vector<std::string>& tokens) {
    std::vector<std::string> owned{"comtrader"};
    owned.insert(owned.end(), tokens.begin(), tokens.end());
    std::vector<char*> argv;
    for (std::string& s : owned) argv.push_back(s.data());
    std::ostringstream sink;
    std::streambuf* old = std::cout.rdbuf(sink.rdbuf());
    int rc = 1;
    try { rc = cmd(cli::Args(static_cast<int>(argv.size()), argv.data())); } catch (...) { std::cout.rdbuf(old); throw; }
    std::cout.rdbuf(old);
    if (rc != 0) std::cerr << sink.str();
    return rc;
}

// Every channel of a record to the store (the commands with no spec read
// them all); the selection stays as it was.
inline void storeEveryChannel(std::optional<app::Project>& project, const std::string& rec) {
    using ctjson::Json;
    namespace fs = std::filesystem;
    const Json before = project->session().contains("selection")
                            ? *project->session().getValue("selection") : Json::object();
    const Json meta = cmdutil::metaFromStore(*project, rec);
    // (no source named: a store's own meta, with every channel there already)
    const std::string fmt = meta.getValue("source") ? meta.getValue("source")->getString("format", "comtrade") : "store";
    // Nothing to do when every channel is in the store already, written
    // after the record's file was: a long record is read once, not at each
    // command.
    {
        const fs::path dir = project->signalsDir() / rec;
        const Json* source = meta.getValue("source");
        std::string file;
        if (source != nullptr)
            for (const char* key : {"dat", "pl4", "cev"})
                if (file.empty()) file = source->getString(key, "");
        std::error_code ec;
        const auto written = file.empty() ? fs::file_time_type::min() : fs::last_write_time(file, ec);
        bool all = !ec;
        const Json* analog = meta.getValue("analog");
        if (all && analog != nullptr) {
            for (const auto& [name, entry] : analog->objectItems()) {
                (void)name;
                const std::string column = entry.getString("file", "");
                std::error_code e2;
                if (column.empty() || !fs::is_regular_file(dir / column, e2) || fs::last_write_time(dir / column, e2) < written) {
                    all = false;
                    break;
                }
            }
        }
        const Json* dchan = meta.getValue("digital") ? meta.getValue("digital")->getValue("channels") : nullptr;
        if (all && fmt != "pl4" && dchan != nullptr && !dchan->objectItems().empty()) {
            // the digitals: all of them, in a digital.json no older than the record
            std::error_code e2;
            const fs::path dj = dir / "digital.json";
            if (!fs::is_regular_file(dj, e2) || fs::last_write_time(dj, e2) < written) {
                all = false;
            } else {
                try {
                    const Json have = Json::parseObject(cmdutil::readFile(dj));
                    for (const auto& [name, entry] : dchan->objectItems()) {
                        (void)entry;
                        if (!have.contains(name)) {
                            all = false;
                            break;
                        }
                    }
                } catch (const std::exception&) {
                    all = false;
                }
            }
        }
        if (all) return;
    }
    std::vector<std::string> sel{"select", rec, "-a", "all"};
    const Json* dch = meta.getValue("digital") ? meta.getValue("digital")->getValue("channels") : nullptr;
    if (fmt != "pl4" && dch && !dch->objectItems().empty()) { sel.push_back("-d"); sel.push_back("all"); }
    if (quietly(&select, sel) != 0) throw std::runtime_error("could not read the channels of " + rec);
    project = app::Project::discover();
    project->session().put("selection", before);
    project->save();
}

}  // namespace commands

#endif  // COMTRADER_APP_CHANNELS_HPP
