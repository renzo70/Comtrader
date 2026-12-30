#include <cctype>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "app/Cli.hpp"
#include "app/CommandArgs.hpp"
#include "app/Commands.hpp"
#include "app/FileMode.hpp"
#include "calc/Calc.hpp"
#include "io/PowerFactoryReader.hpp"
#include "io/PscadReader.hpp"
#include "core/Json.hpp"

using cli::Args;
using ctjson::Json;

// The number and the commit built from (cmake/Version.cmake writes them)
extern const char kComtraderVersion[];
extern const char kComtraderCommit[];

namespace {

const char* const kVersion = kComtraderVersion;
constexpr const char* kAuthor = "Renzo Fabian";
constexpr const char* kEmail = "renzo.fe@ieee.org";
constexpr const char* kUrl = "https://github.com/renzo70/Comtrader";
constexpr const char* kLicense = "GPL-3.0";

// 0.2.0-dev (a7cb8c8), or the number alone when the commit is not known
std::string versionText() {
    const std::string commit = kComtraderCommit;
    return std::string(kVersion) + (commit.empty() ? "" : " (" + commit + ")");
}

struct CommandSpec {
    const char* name;
    const char* summary;
    const char* usage;
    bool implemented;
};

// The command catalog is the discoverability contract (`help --json`). Commands
// are filled in as the implementation phases land; `implemented=false` ones are
// listed but dispatch to a clean "not implemented" response. What each one
// takes, argument by argument, is in app/CommandArgs.cpp.
const std::vector<CommandSpec>& catalog() {
    static const std::vector<CommandSpec> commands = {
        {"init", "Create a .comtrader/ project in the current directory",
         "comtrader init", true},
        {"status", "Show project state: records, alignment, selection, window",
         "comtrader status [--json]", true},
        {"open", "Register a record: COMTRADE (.cfg + siblings, or one .cff), SEL .CEV, ATP .pl4, PSCAD .inf, PowerFactory export, CSV, MATLAB .mat, a .pcap/.pcapng of Sampled Values and GOOSE, or a store",
         "comtrader open FILE [--as ALIAS] [--rate HZ]", true},
        {"channels", "List a record's analog/digital channel catalog",
         "comtrader channels [REC] [analog|digital] [--json]", true},
        {"info", "Show a record's header metadata",
         "comtrader info [REC|FILE] [--json]", true},
        {"check", "Hold a COMTRADE record against its revision of C37.111: the .cfg by the letter, the .dat against what the .cfg declares; no project needed",
         "comtrader check FILE.cfg|FILE.cff... [--json]", true},
        {"select", "Materialize selected channels to the .f32/.f64 store",
         "comtrader select [REC] -a A,B|all -d X,Y|all [--dtype f32|f64]", true},
        {"window", "Set the project time window",
         "comtrader window START,END [--ref start|trigger]", true},
        {"samples", "Write selected samples to CSV",
         "comtrader samples [--ch ...] [-o FILE.csv]", true},
        {"rm", "Remove a record or a selected signal",
         "comtrader rm ALIAS | REC.CH", true},
        {"import", "Register an externally produced derived signal",
         "comtrader import REC FILE --as NAME --expr E --from A,B --unit U", true},
        {"resample", "Write a signal of one of the record's clocks on another of them",
         "comtrader resample REC.CH,... --to CLOCK [--hold | --linear] [--as NAME]", true},
        {"align", "Align records onto a common project time base",
         "comtrader align --by abs-time|trigger | --by onset --ch REC.CH,...\n"
         "                | --by wave --ch REF.CH,REC.CH,... [--window a,b] | --set REC --offset O|--clock REF", true},
        {"sequence", "Symmetrical components from a 3-phase group",
         "comtrader sequence --abc A,B,C [--at t] [--freq f0] [--harmonic h] [--save]", true},
        {"power", "Active/reactive/apparent power from V and I phasors",
         "comtrader power --v VA,VB,VC --i IA,IB,IC [--save]", true},
        {"events", "List digital transitions",
         "comtrader events [REC] [--ch ...] [--json]", true},
        {"timing", "Digital timing summary (first change, active time)",
         "comtrader timing [REC] [--ch ...] [--json]", true},
        {"soe", "Time-ordered sequence of events",
         "comtrader soe [REC] [--summary] [--first] [--limit N] [--window a,b] [--ch ...]", true},
        {"compare", "Numeric comparison of two records with a verdict",
         "comtrader compare RECA RECB [--ch A,B|all] [--window a,b] [--rtol R] [--atol A] [--save]", true},
        {"stats", "Scalar measurements of analog signals",
         "comtrader stats REC.CH... [--metric ...] [--save]", true},
        {"phasor", "Fundamental phasor (point) or sliding-phasor time series",
         "comtrader phasor REC.CH... [--at t] [--freq f0] [--harmonic h] [--save] | --series [REC.CH...|--abc A,B,C] [--filter cosine|fourier|none] [--stride cyc] [--as P]", true},
        {"calc", "A calculation this comtrader was built with (calcs/): its outputs at an instant, or kept as signals; its name alone is the command too",
         "comtrader calc NAME REC.CH,... [--at T | --series [--as P]] [--freq F0] | --list | --check", true},
        {"impedance", "Apparent impedance of a loop (ab, bc, ca, ag, bg, cg), at t or as a series",
         "comtrader impedance --loop ab --v REC.VA,VB,VC --i REC.IA,IB,IC [--k0 MAG,DEG | --z1 MAG,DEG --z0 MAG,DEG] [--parallel IN2 --k0m MAG,DEG | --z0m MAG,DEG] [--mho ANG [--memory TAU]] [--secondary] [--at t] [--filter cosine|fourier|none] [--stride cyc] [--as P]", true},
        {"intervals", "Where a current flows and where not: pole closes and clears, dead times",
         "comtrader intervals REC.CH[,CH...] [--above LEVEL] [--as NAME]", true},
        {"locate", "Fault location from one end (reactance, Takagi, I2/I0) or both (negative sequence)",
         "comtrader locate --loop ag|..|ab --v REC.VA,VB,VC --i REC.IA,IB,IC --z1 MAG,DEG [--z0 MAG,DEG] --at t\n"
         "                 [--length KM] [--ratios CTR,PTR] [--prefault t] [--remote-v REC.VA,VB,VC --remote-i REC.IA,IB,IC [--remote-at t]]\n"
         "                 [--filter cosine|fourier|none] [--remote-filter ...]", true},
        {"note", "Append a free-text conclusion to findings.jsonl",
         "comtrader note \"text\" [--refs f2,f3]", true},
        {"export", "Export to CSV / PKG / COMTRADE",
         "comtrader export [REC] --comtrade PREFIX [--rev 2013|1999|1991] [--dat float32|int32|int16|ascii] [--freq 50|60]\n"
         "                 | --cff FILE.cff [--dat float32|int32|int16|ascii] [--hdr TEXT_FILE] | --csv DIR | --pkg DIR", true},
        {"table", "Tabulate signals at binary-change instants (+ optional grid)",
         "comtrader table [REC.A,B ...] [--window a,b] [--dt SEC | --points N] [--transpose] [--bare]", true},
        {"plot", "Render a waveform plot from the store (PDF/PNG/SVG)",
         "comtrader plot [REC.A,B ...] [-o FILE.pdf] [--window a,b] [--title T] [--rate HZ|auto|full] | --spec FILE.json [--record REC]", true},
        {"report", "A fault on one page: what analyze concludes on top, then the voltages, the currents and the digitals that matter",
         "comtrader report [REC | FILE.cfg] [-o FILE.pdf|.png|.svg] [--window a,b] [--digitals A,B,...|key|all|none|N] [--v VA,VB,VC] [--i IA,IB,IC] [--trip NAME] [--k0 MAG,DEG | --z1 MAG,DEG --z0 MAG,DEG] [--secondary] [--freq f0] [--frame box|axes] [--legend top|right|none] [--json]", true},
        {"look", "A first look: the record's channels on a page and the fault on a second, no spec; several records on one page",
         "comtrader look [REC ... | FILE.cfg ...] [-o FILE.png|.pdf|.svg] [--window a,b] [--digitals key|all|none|N] [--freq f0] [--rate HZ|auto|full] [--each] [--json]", true},
        {"analyze", "A fault read from a record, no spec: its type, onset and clearing, the trip, the phasors before, in and after it, the largest currents, the loop's impedance",
         "comtrader analyze [REC ... | FILE.cfg ...] [--v VA,VB,VC] [--i IA,IB,IC] [--trip NAME] [--k0 MAG,DEG | --z1 MAG,DEG --z0 MAG,DEG] [--parallel IN2 --k0m MAG,DEG | --z0m MAG,DEG] [--secondary] [--window a,b] [--freq f0] [--save] [--web [--port N] [--spec FIG.json] [--no-browser]] [--json]", true},
        {"view", "Show the project's records, or a record's file, in the browser: read only, following the project's changes",
         "comtrader view [REC ... | FILE.cfg ... | --live NAME] [--spec FIG.json] [--port N] [--no-browser] [--json]", true},
        {"capture", "A stretch of a live run, taken when a channel changes (or rises above a level), kept as a record of the project and analyzed",
         "comtrader capture --live NAME --on CH [--above LEVEL] [--pre S] [--post S] [--hold S] [--freq F] [--v VA,VB,VC --i IA,IB,IC]... [--k0 MAG,DEG | --z1 MAG,DEG --z0 MAG,DEG] [--trip NAME] [--secondary] [--as BASE] [--follow [--count N]] [--timeout S] [--json]", true},
        {"version", "Print the comtrader version", "comtrader version", true},
        {"help", "List commands, or tell one", "comtrader help [COMMAND] [--json]", true},
    };
    return commands;
}

const CommandSpec* findCommand(const std::string& name);

// One command: what it does and how it is written (comtrader help CMD,
// comtrader CMD --help).
int runCommandHelp(const CommandSpec& spec, bool json_mode) {
    if (json_mode) {
        Json response = cli::ok();
        response.put("name", spec.name);
        response.put("summary", spec.summary);
        response.put("usage", spec.usage);
        response.put("implemented", spec.implemented);
        cmdargs::put(response, spec.name);
        response.put("common", cmdargs::common());
        response.put("types", cmdargs::types());
        return cli::emit(response, true);
    }
    std::cout << "comtrader " << spec.name << ": " << spec.summary << (spec.implemented ? "" : "   [not implemented]") << "\n\n"
              << "Usage:\n  " << spec.usage << "\n\n"
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
              << "comtrader help lists every command.\n";
#else
              << "comtrader help lists every command; man comtrader is the manual.\n";
#endif
    return 0;
}

int runHelp(const Args& args, bool json_mode) {
    // help COMMAND: that one
    const std::vector<std::string> asked = args.positionals();
    if (args.command() == "help" && !asked.empty()) {
        if (const CommandSpec* spec = findCommand(asked.front())) return runCommandHelp(*spec, json_mode);
        return cli::emit(cli::fail("no command '" + asked.front() + "' (comtrader help lists them)", "help"), json_mode);
    }
    if (json_mode) {
        Json commands = Json::array();
        for (const auto& spec : catalog()) {
            Json item = Json::object();
            item.put("name", spec.name);
            item.put("summary", spec.summary);
            item.put("usage", spec.usage);
            item.put("implemented", spec.implemented);
            cmdargs::put(item, spec.name);
            commands.push(item);
        }
        Json response = cli::ok();
        response.put("version", kVersion);
        response.put("commit", kComtraderCommit);
        response.put("commands", commands);
        response.put("common", cmdargs::common());
        response.put("types", cmdargs::types());
        std::cout << response.dump() << '\n';
        return 0;
    }

    std::cout << "comtrader " << versionText() << " - COMTRADE waveform workbench\n\n"
              << "Usage: comtrader <command> [options]\n"
              << "       comtrader help <command>, or comtrader <command> --help: that command alone\n\n"
              << "Commands:\n";
    for (const auto& spec : catalog()) {
        std::cout << "  " << spec.usage << '\n'
                  << "      " << spec.summary << (spec.implemented ? "\n" : "   [not implemented]\n");
    }
    std::cout << "\nComtrader " << kVersion << ", by " << kAuthor << ": " << kUrl << " (comtrader version: its license)\n";
    return 0;
}

int runVersion(bool json_mode) {
    if (json_mode) {
        Json response = cli::ok();
        response.put("version", kVersion);
        response.put("commit", kComtraderCommit);
        response.put("author", kAuthor);
        response.put("email", kEmail);
        response.put("license", kLicense);
        response.put("url", kUrl);
        return cli::emit(response, true);
    }
    std::cout << "comtrader " << versionText() << "\n"
              << "Copyright (C) 2026 " << kAuthor << " <" << kEmail << ">\n"
              << "License GPLv3: GNU GPL version 3 <https://gnu.org/licenses/gpl.html>\n"
              << "This is free software: you are free to change and redistribute it.\n"
              << "There is NO WARRANTY, to the extent permitted by law.\n"
              << kUrl << "\n";
    return 0;
}

const CommandSpec* findCommand(const std::string& name) {
    for (const auto& spec : catalog()) {
        if (name == spec.name) {
            return &spec;
        }
    }
    return nullptr;
}

}  // namespace

// The command line, as a function: what main is, and what a program that
// holds the commands in itself calls (the web page's engine, wasm/Api.cpp).
int comtraderMain(int argc, char** argv) {
    const Args args(argc, argv);
    const std::string& command = args.command();
    const bool json_mode = args.json();

    if (command.empty() || command == "help" || command == "--help" || command == "-h") {
        return runHelp(args, json_mode);
    }
    if (command == "version" || command == "--version" || command == "-v") {
        return runVersion(json_mode);
    }
    // COMMAND --help, COMMAND -h: that command's help, in a project or not
    if (args.has("--help") || args.has("-h")) {
        if (const CommandSpec* spec = findCommand(command)) return runCommandHelp(*spec, json_mode);
    }

    // a record given as its file, to a command that reads one: a project of
    // its own for the length of the command (app/FileMode.hpp)
    {
        int (*on_file)(const Args&) = command == "look"     ? &commands::look
                                    : command == "analyze"  ? &commands::analyze
                                    : command == "report"   ? &commands::report
                                    : command == "soe"      ? &commands::soe
                                    : command == "events"   ? &commands::events
                                    : command == "timing"   ? &commands::timing
                                    : command == "channels" ? &commands::channels
                                                            : nullptr;
        // info reads a COMTRADE or a .pl4 where it is; the files read whole
        // into a store (.cev, .csv, .tsv, .mat), through a project of their own
        if (command == "info") {
            for (int i = 2; i < argc && on_file == nullptr; ++i) {
                std::string ext = std::filesystem::path(argv[i]).extension().string();
                for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ext == ".cev" || ext == ".csv" || ext == ".tsv" || ext == ".mat" || ext == ".pcap" || ext == ".pcapng" ||
                    ((ext == ".inf" || ext == ".out") && io::PscadReader::matches(argv[i])) ||
                    (ext == ".txt" && io::PowerFactoryReader::matches(argv[i])))
                    on_file = &commands::info;
            }
        }
        if (on_file != nullptr) {
            std::vector<std::string> tokens;
            for (int i = 1; i < argc; ++i) tokens.emplace_back(argv[i]);
            try {
                const int rc = app::runOnFiles(tokens, on_file);
                if (rc >= 0) return rc;
            } catch (const std::exception& ex) {
                return cli::emit(cli::fail(ex.what(), command), json_mode);
            }
        }
    }

    if (command == "init") {
        return commands::init(args);
    }
    if (command == "check") {
        return commands::check(args);
    }
    if (command == "status") {
        return commands::status(args);
    }
    if (command == "open") {
        return commands::open(args);
    }
    if (command == "info") {
        return commands::info(args);
    }
    if (command == "channels") {
        return commands::channels(args);
    }
    if (command == "select") {
        return commands::select(args);
    }
    if (command == "window") {
        return commands::window(args);
    }
    if (command == "samples") {
        return commands::samples(args);
    }
    if (command == "rm") {
        return commands::rm(args);
    }
    if (command == "import") {
        return commands::import(args);
    }
    if (command == "resample") {
        return commands::resample(args);
    }
    if (command == "stats") {
        return commands::stats(args);
    }
    if (command == "compare") {
        return commands::compare(args);
    }
    if (command == "impedance") {
        return commands::impedance(args);
    }
    if (command == "intervals") {
        return commands::intervals(args);
    }
    if (command == "locate") {
        return commands::locate(args);
    }
    if (command == "phasor") {
        return commands::phasor(args);
    }
    if (command == "calc") {
        return commands::calc(args);
    }
    if (command == "note") {
        return commands::note(args);
    }
    if (command == "events") {
        return commands::events(args);
    }
    if (command == "timing") {
        return commands::timing(args);
    }
    if (command == "soe") {
        return commands::soe(args);
    }
    if (command == "align") {
        return commands::align(args);
    }
    if (command == "sequence") {
        return commands::sequence(args);
    }
    if (command == "power") {
        return commands::power(args);
    }
    if (command == "export") {
        return commands::exportCmd(args);
    }
    if (command == "table") {
        return commands::table(args);
    }
    if (command == "look") {
        return commands::look(args);
    }
    if (command == "analyze") {
        return commands::analyze(args);
    }
    if (command == "report") {
        return commands::report(args);
    }
    if (command == "plot") {
        return commands::plot(args);
    }
    if (command == "view") {
        return commands::view(args);
    }
    if (command == "capture") {
        return commands::capture(args);
    }

    const CommandSpec* spec = findCommand(command);
    // a calculation's name is its command: comtrader NAME ... is calc NAME ...
    if (spec == nullptr && comtrader::find(command) != nullptr) {
        std::vector<char*> as(argv, argv + argc);
        static char calc_word[] = "calc";
        as.insert(as.begin() + 1, calc_word);
        return commands::calc(Args(static_cast<int>(as.size()), as.data()));
    }
    if (spec == nullptr) {
        return cli::emit(cli::fail("unknown command", command), json_mode);
    }
    if (!spec->implemented) {
        return cli::emit(cli::fail("not implemented", command), json_mode);
    }

    // Implemented commands beyond help/version arrive in later phases.
    return cli::emit(cli::fail("not implemented", command), json_mode);
}

#ifndef COMTRADER_NO_MAIN
int main(int argc, char** argv) { return comtraderMain(argc, argv); }
#endif
