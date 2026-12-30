#include "app/Commands.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "io/ComtradeCheck.hpp"

namespace commands {

using cli::Args;
using ctjson::Json;

namespace {

Json asJson(const std::string& given, const io::CheckResult& r) {
    Json o = Json::object();
    o.put("file", given);
    o.put("conforms", r.errors() == 0);
    o.put("cfg", r.cfg);
    o.put("dat", r.dat);
    o.put("revision", r.revision);
    o.put("format", r.format);
    o.put("analog", static_cast<double>(r.analog));
    o.put("status", static_cast<double>(r.status));
    Json samples = Json::object();
    samples.put("declared", r.declared < 0 ? Json() : Json(static_cast<double>(r.declared)));
    samples.put("found", r.found < 0 ? Json() : Json(static_cast<double>(r.found)));
    o.put("samples", samples);
    o.put("errors", static_cast<double>(r.errors()));
    o.put("warnings", static_cast<double>(r.count("warning")));
    o.put("notes", static_cast<double>(r.count("note")));
    Json findings = Json::array();
    for (const io::CheckFinding& f : r.findings) {
        Json j = Json::object();
        j.put("severity", f.severity);
        j.put("file", f.file);
        j.put("line", f.line > 0 ? Json(static_cast<double>(f.line)) : Json());
        j.put("sample", f.sample > 0 ? Json(static_cast<double>(f.sample)) : Json());
        j.put("clause", f.clause.empty() ? Json() : Json(f.clause));
        j.put("text", f.text);
        findings.push(j);
    }
    o.put("findings", findings);
    return o;
}

std::string counted(int n, const char* what) {
    return std::to_string(n) + " " + what + (n == 1 ? "" : "s");
}

void print(const std::string& given, const io::CheckResult& r) {
    std::cout << given << ": ";
    if (r.revision.empty()) std::cout << "not read as a COMTRADE record";
    else {
        std::cout << "C37.111-" << r.revision;
        if (!r.format.empty()) std::cout << ", " << r.format;
        std::cout << ", " << r.analog << " analog and " << r.status << " status channels";
        if (r.found >= 0) std::cout << ", " << counted(static_cast<int>(r.found), "sample");
    }
    std::cout << '\n';
    for (const io::CheckFinding& f : r.findings) {
        std::string where = std::filesystem::path(f.file.substr(0, f.file.find(" ("))).filename().string();
        if (f.file.find(" (") != std::string::npos) where += f.file.substr(f.file.find(" ("));
        if (f.line > 0) where += ":" + std::to_string(f.line);
        char head[32];
        std::snprintf(head, sizeof head, "  %-8s", f.severity.c_str());
        std::cout << head << where << (f.clause.empty() ? "" : "  [" + f.clause + "]") << "  " << f.text << '\n';
    }
    std::cout << (r.errors() == 0 ? "conforms" : "does not conform") << ": " << counted(r.errors(), "error") << ", "
              << counted(r.count("warning"), "warning") << ", " << counted(r.count("note"), "note") << '\n';
}

}  // namespace

// comtrader check FILE... [--json]: 0 every record conforms, 1 one does not,
// 2 one could not be read
int check(const Args& args) {
    const bool json = args.json();
    const std::vector<std::string> files = args.positionals();
    if (files.empty()) return cli::emit(cli::fail("check needs a COMTRADE record: comtrader check FILE.cfg", "check"), json);
    try {
        bool all = true, clauses = false;
        Json records = Json::array(), one = Json::object();
        for (std::size_t k = 0; k < files.size(); ++k) {
            const io::CheckResult r = io::checkComtrade(files[k]);
            all = all && r.errors() == 0;
            for (const io::CheckFinding& f : r.findings) clauses = clauses || !f.clause.empty();
            if (json) {
                one = asJson(files[k], r);
                records.push(one);
            } else {
                if (k > 0) std::cout << '\n';
                print(files[k], r);
            }
        }
        if (json) {
            Json response = files.size() == 1 ? one : Json::object();
            if (files.size() > 1) {
                response.put("conforms", all);
                response.put("records", records);
            }
            response.put("standard", "IEEE C37.111 (1991, 1999, 2013); the clauses cited are those of C37.111-1999, which is IEC 60255-24:2001");
            response.put("ok", true);
            std::cout << response.dump() << '\n';
        } else if (clauses) {
            std::cout << "(in brackets, the clause of C37.111-1999, which is IEC 60255-24:2001)\n";
        }
        return all ? 0 : 1;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "check"), json);
    }
}

}  // namespace commands
