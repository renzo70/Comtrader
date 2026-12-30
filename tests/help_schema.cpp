// What `comtrader help --json` tells of each command's arguments
// (Comtrader/app/CommandArgs.cpp), held against the program:
//   - its form: every command has its positionals and its options, each with
//     a type the answer itself defines;
//   - the usage line: no option written there is missing;
//   - the code: every option a command's source reads is told, and none is
//     told that no source reads.
// A program that writes comtrader's commands from this answer (an agent's
// grammar) then names no option there is not.
//
//     test_help_schema COMTRADER SOURCE_DIR
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "core/Json.hpp"

using ctjson::Json;
namespace fs = std::filesystem;

static int failed = 0;
static void check(bool ok, const std::string& what) {
    if (!ok) ++failed;
    std::printf("%s%s\n", ok ? "ok    " : "FAIL  ", what.c_str());
}
static void bad(const std::string& what) {
    ++failed;
    std::printf("FAIL  %s\n", what.c_str());
}

static std::string run(const std::string& cmd) {
    std::string out;
    if (FILE* p = popen(cmd.c_str(), "r")) {
        char buf[4096];
        std::size_t n = 0;
        while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
        pclose(p);
    }
    return out;
}

static std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static std::set<std::string> matches(const std::string& text, const std::regex& re, int group = 1) {
    std::set<std::string> found;
    for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it) found.insert((*it)[group].str());
    return found;
}

// every "--flag" or "-f" written as a string in a source
static std::set<std::string> literals(const std::string& src) {
    static const std::regex re("\"(--?[a-z][a-z0-9-]*)\"");
    return matches(src, re);
}

// the options a source reads: args.has/value/values("--x"), number(args, "--x"),
// and the lists of nothing but options ({"--ch", "--window"}) it hands on
static std::set<std::string> reads(const std::string& src) {
    static const std::regex call("(?:\\.(?:has|value|values)\\(|number\\(args,)\\s*\"(--?[a-z][a-z0-9-]*)\"");
    static const std::regex list("\\{\\s*(\"--?[a-z][a-z0-9-]*\"(?:\\s*,\\s*\"--?[a-z][a-z0-9-]*\")*)\\s*\\}");
    std::set<std::string> found = matches(src, call);
    for (const std::string& inner : matches(src, list))
        for (const std::string& f : literals(inner)) found.insert(f);
    return found;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: test_help_schema COMTRADER SOURCE_DIR\n");
        return 2;
    }
    const std::string ct = std::string("\"") + argv[1] + "\"";
    const fs::path app = fs::path(argv[2]) / "Comtrader" / "app";

    const Json help = Json::parseObject(run(ct + " help --json"));
    const Json* commands = help.getValue("commands");
    const Json* types = help.getValue("types");
    const Json* common = help.getValue("common");
    check(commands && commands->isArray() && !commands->arrayItems().empty(), "help --json lists the commands");
    check(types && types->isObject() && types->contains("channel") && types->contains("switch"), "it tells the types a value has");
    check(common && common->isArray() && common->arrayItems().size() == 2, "and the options every command takes");
    if (failed) return 1;

    std::set<std::string> everywhere;   // --json, --help, -h
    for (const Json& o : common->arrayItems()) {
        everywhere.insert(o.getString("flag", ""));
        for (const std::string& a : o.getStringArray("alias")) everywhere.insert(a);
    }

    // ---- its form, and the usage line
    std::map<std::string, std::set<std::string>> told;   // command -> its options, aliases too
    static const std::regex in_usage("(?:^|[\\s\\[|(])(--?[a-z][a-z0-9-]*)");
    int n_options = 0, n_positionals = 0;
    for (const Json& c : commands->arrayItems()) {
        const std::string name = c.getString("name", "");
        const Json* pos = c.getValue("positionals");
        const Json* opt = c.getValue("options");
        if (!pos || !pos->isArray() || !opt || !opt->isArray()) {
            bad(name + ": positionals and options");
            continue;
        }
        std::set<std::string>& mine = told[name];
        auto formed = [&](const Json& a, bool positional) {
            const std::string id = a.getString(positional ? "arg" : "flag", "");
            const std::string type = a.getString("type", "");
            const std::string where = name + " " + id;
            if (id.empty()) bad(name + ": an argument with no " + (positional ? "arg" : "flag"));
            if (!types->contains(type)) bad(where + ": type '" + type + "' is not one of the types");
            if (const Json* alt = a.getValue("or"))
                for (const std::string& t : a.getStringArray("or"))
                    if (!alt->isArray() || !types->contains(t)) bad(where + ": or '" + t + "' is not one of the types");
            if (type == "word" && a.getStringArray("words").empty()) bad(where + ": a word with no words");
            if (a.contains("size") && !a.getBool("list", false)) bad(where + ": a size without a list");
            if (a.getString("help", "").empty()) bad(where + ": no help");
            if (positional) {
                if (type == "switch" || a.contains("value") || a.contains("alias")) bad(where + ": a positional is not an option");
            } else {
                if (id.rfind("-", 0) != 0) bad(where + ": an option begins with -");
                if ((type == "switch") != a.getString("value", "").empty()) bad(where + ": a switch has no value, another option has one");
                if (!mine.insert(id).second) bad(where + ": told twice");
                for (const std::string& al : a.getStringArray("alias"))
                    if (!mine.insert(al).second) bad(where + ": " + al + " told twice");
            }
        };
        for (const Json& a : pos->arrayItems()) { formed(a, true); ++n_positionals; }
        for (const Json& a : opt->arrayItems()) { formed(a, false); ++n_options; }

        for (const std::string& f : matches(c.getString("usage", ""), in_usage))
            if (!mine.count(f) && !everywhere.count(f)) bad(name + ": its usage writes " + f + ", its options do not tell it");
    }
    check(failed == 0, "every command: " + std::to_string(n_positionals) + " positionals and " + std::to_string(n_options) +
                           " options, each with a type; every option of a usage line is told");

    // ---- the code. A source holds one command or several; what it reads
    // belongs to one of them. These are read and do nothing yet, so they
    // are not told:
    const std::set<std::pair<std::string, std::string>> unused = {
        {"CommandsRecord.cpp", "--dtype"},        // open: skipped over, the store's type is select's
        {"CommandsQuery.cpp", "--ref"},           // timing: skipped over
        {"CommandsExport.cpp", "--mat"},          // export: says it is not implemented
        {"CommandsMeasure.cpp", "--freq-method"}, // phasor --series: angle, the one there is
    };
    static const std::regex defined("(?:^|\\n)int ([a-zA-Z]+)\\(const Args& args\\)");
    std::set<std::string> in_headers;
    for (const auto& e : fs::directory_iterator(app))
        if (e.path().extension() == ".hpp")
            for (const std::string& f : literals(slurp(e.path()))) in_headers.insert(f);

    const int before = failed;
    std::set<std::string> seen;
    for (const auto& e : fs::directory_iterator(app)) {
        const std::string file = e.path().filename().string();
        if (file.rfind("Commands", 0) != 0 || e.path().extension() != ".cpp") continue;
        const std::string src = slurp(e.path());
        std::set<std::string> here;   // the commands this source holds
        for (std::string fn : matches(src, defined)) {
            if (fn == "exportCmd") fn = "export";
            if (told.count(fn)) here.insert(fn);
        }
        if (here.empty()) { bad(file + ": no command found in it"); continue; }
        std::set<std::string> theirs;
        for (const std::string& c : here) { theirs.insert(told[c].begin(), told[c].end()); seen.insert(c); }

        for (const std::string& f : reads(src))
            if (!theirs.count(f) && !everywhere.count(f) && !unused.count({file, f}))
                bad(file + " reads " + f + ", which help --json tells of none of its commands");
        const std::set<std::string> written = literals(src);
        for (const std::string& c : here)
            for (const std::string& f : told[c])
                if (!written.count(f) && !in_headers.count(f)) bad(c + ": help --json tells " + f + ", which " + file + " does not read");
    }
    // the commands of main.cpp itself take no option of their own
    for (const auto& [name, opts] : told)
        if (!seen.count(name) && !opts.empty()) bad(name + ": options told, and no source of its own");
    check(failed == before, "every option the sources read is told, and no other");

    // ---- one command alone gives the same
    const Json one = Json::parseObject(run(ct + " help locate --json"));
    const Json* lo = one.getValue("options");
    check(lo && lo->isArray() && lo->arrayItems().size() == told["locate"].size() && one.contains("types") && one.contains("common"),
          "help locate --json: its options, the types, the common options");

    std::printf("%s\n", failed ? "FAILED" : "ok    help --json and the program agree");
    return failed ? 1 : 0;
}
