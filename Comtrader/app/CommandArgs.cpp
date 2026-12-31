// What each command takes, as data: its positional arguments and its
// options, each with the form of its value. `comtrader help --json` gives it
// to a program that writes comtrader's commands (an agent's grammar, a
// shell's completion), so that it names no option there is not and gives
// each one a value of the right form. The usage line stays what a person
// reads; this table is what a program reads. tests/help_schema.sh holds the
// two and the code together.
#include "app/CommandArgs.hpp"

#include <map>
#include <sstream>

namespace cmdargs {

namespace {

// ---- how a row is written
Arg pos(const char* name, const char* type, const char* help) {
    Arg a;
    a.positional = true;
    a.name = name;
    a.type = type;
    a.help = help;
    return a;
}
Arg opt(const char* flag, const char* value, const char* type, const char* help) {
    Arg a;
    a.name = flag;
    a.value = value;
    a.type = type;
    a.help = help;
    return a;
}
Arg sw(const char* flag, const char* help) { return opt(flag, "", "switch", help); }

// ---- the rows many commands share
Arg window() { return opt("--window", "A,B", "number", "the stretch of time measured or drawn, in s (else the project's window)").of(2); }
Arg freq() { return opt("--freq", "F0", "number", "the system's frequency in Hz, 50 or 60, where the record does not tell it"); }
Arg at() { return opt("--at", "T", "number", "the instant, in s: the cycle that ends there is measured"); }
Arg harmonic() { return opt("--harmonic", "H", "integer", "the harmonic measured, 1 (the fundamental) or more"); }
Arg save() { return sw("--save", "keep the result in findings.jsonl"); }
Arg filter(const char* flag = "--filter") {
    return opt(flag, "NAME", "word", "the phasor filter: cosine (rejects the DC offset), fourier, or none").oneOf("cosine|fourier|none");
}
Arg volts(const char* flag = "--v") { return opt(flag, "VA,VB,VC", "channel", "the three phase voltages, in the order a, b, c").of(3); }
Arg amps(const char* flag = "--i") { return opt(flag, "IA,IB,IC", "channel", "the three phase currents, in the order a, b, c").of(3); }
Arg polar(const char* flag, const char* help) { return opt(flag, "MAG,DEG", "number", help).of(2); }
Arg k0() { return polar("--k0", "the line's zero-sequence compensation factor, magnitude and angle in degrees"); }
Arg z1() { return polar("--z1", "the line's positive-sequence impedance, in ohm and degrees"); }
Arg z0() { return polar("--z0", "the line's zero-sequence impedance, in ohm and degrees"); }
Arg parallel() { return opt("--parallel", "IN2", "channel", "the residual current of the parallel line, for its mutual coupling"); }
Arg k0m() { return polar("--k0m", "the mutual compensation factor with the parallel line, magnitude and angle in degrees"); }
Arg z0m() { return polar("--z0m", "the zero-sequence mutual impedance with the parallel line, in ohm and degrees (with --z1)"); }
Arg secondary() { return sw("--secondary", "impedances in secondary ohm (the record's ratios), not primary"); }
Arg trip() { return opt("--trip", "NAME", "channel", "the digital channel that is the trip, where analyze does not find it").csv(); }
Arg out(const char* help) { return opt("-o", "FILE", "path", help).aka("--out"); }
Arg record(const char* help) { return pos("REC", "record", help); }
Arg recordOrFile(const char* help) { return pos("REC", "record", help).orType("path"); }
Arg port() { return opt("--port", "N", "integer", "the port the page is served on (8765; 0 for any free one)"); }
Arg noBrowser() { return sw("--no-browser", "serve the page without opening the browser"); }
Arg figure() { return opt("--spec", "FIG.json", "path", "a figure's spec: the page laid out as that figure"); }

const char* const kActive = "a record of the project (the active one when left out)";
const char* const kActiveOrFile = "a record of the project, or a record's file (the active record when left out)";
const char* const kLoops = "ag|bg|cg|ab|bc|ca";

std::map<std::string, std::vector<Arg>> build() {
    std::map<std::string, std::vector<Arg>> t;
    t["init"] = {};
    t["status"] = {};
    t["version"] = {};
    t["help"] = {pos("COMMAND", "id", "the command told; all of them when left out")};

    t["open"] = {
        pos("FILE", "path", "a record's file (.cfg, .cff, .cev, .pl4, .inf, .csv, .tsv, .txt, .mat, .pcap, .pcapng) or a store; several files, several records").req().many(),
        opt("--as", "ALIAS", "id", "the record's name in the project (with one file)"),
        opt("--rate", "HZ", "number", "the sampling rate in Hz, for a file with no time in it"),
    };
    t["channels"] = {
        recordOrFile(kActiveOrFile),
        pos("KIND", "word", "the channels listed").oneOf("analog|digital|all"),
    };
    t["info"] = {recordOrFile(kActiveOrFile)};
    t["check"] = {
        pos("FILE", "path", "a COMTRADE record: its .cfg (the .dat beside it), its name with no extension, or a .cff; several files, each checked").req().many(),
    };
    t["select"] = {
        record(kActive),
        opt("-a", "A,B", "channel", "the analog channels read into the store").aka("--analog").csv().orWords("all"),
        opt("-d", "X,Y", "channel", "the digital channels read into the store").aka("--digital").csv().orWords("all"),
        opt("--dtype", "TYPE", "word", "the store's number: f32 (default) or f64").oneOf("f32|f64"),
    };
    t["window"] = {
        pos("START,END", "number", "the project's time window, in s").of(2).req(),
        opt("--ref", "ORIGIN", "word", "what the times count from: the record's start (default) or its trigger").oneOf("start|trigger"),
    };
    t["samples"] = {
        opt("--ch", "CH,...", "channel", "the channels written (else the selection of the active record)").csv(),
        opt("-o", "FILE.csv", "path", "the file written (else the standard output)").aka("--output"),
    };
    t["rm"] = {pos("TARGET", "record", "the record removed, or one selected signal of a record (REC.CH)").orType("channel").req()};
    t["resample"] = {
        pos("REC.CH,...", "channel", "the signals carried to another clock of their record (a group stands for its members)").csv().req(),
        opt("--to", "CLOCK", "id", "the clock they are written on, one of the record's (info lists them)").req(),
        sw("--hold", "to a faster clock: each sample held through its step (what is done when nothing is said)"),
        sw("--linear", "a line between two samples: for steps that are not in a whole ratio, or a slow signal without its stairs"),
        opt("--as", "NAME", "id", "the name of the signal written, for one signal (else CH_CLOCK)"),
    };
    t["import"] = {
        pos("REC", "record", "the record the signal belongs to").req(),
        pos("FILE", "path", "the signal's samples, a .f32 or .f64 file as long as the record's").req(),
        opt("--as", "NAME", "id", "the signal's name in the record").req(),
        opt("--expr", "E", "text", "how it was computed, as text"),
        opt("--from", "A,B", "channel", "the channels it was computed from").csv(),
        opt("--unit", "U", "text", "its unit"),
        opt("--dtype", "TYPE", "word", "the file's number, where its extension does not tell").oneOf("f32|f64"),
        opt("--producer", "WHO", "text", "the program that made it (external when left out)"),
    };

    t["align"] = {
        opt("--by", "HOW", "word", "abs-time: the records' time stamps; trigger: their triggers; onset: the fault's onset on --ch; wave: the waves of --ch laid on the first")
            .oneOf("abs-time|trigger|onset|wave"),
        opt("--ch", "REC.CH,...", "channel", "with onset or wave: one channel of each record, the reference first").csv(),
        window(),
        freq(),
        opt("--set", "REC", "record", "the record whose offset is set by hand (with --offset or --clock)"),
        opt("--offset", "S", "number", "with --set: that record's offset, in s"),
        opt("--clock", "REF", "record", "with --set: that record takes the clock of REF"),
    };
    t["sequence"] = {
        opt("--abc", "A,B,C", "channel", "the three phases, in the order a, b, c").of(3).req(),
        at(), freq(), harmonic(), window(), save(),
    };
    t["power"] = {volts().req(), amps().req(), at(), freq(), harmonic(), window(), save()};
    t["events"] = {
        recordOrFile(kActiveOrFile),
        opt("--ch", "CH,...", "channel", "the digital channels listed (else all of them)").csv(),
    };
    t["timing"] = t["events"];
    t["soe"] = {
        recordOrFile(kActiveOrFile),
        sw("--summary", "one line a channel that changes: its first change, how many, its state before and after"),
        sw("--first", "the first event alone"),
        opt("--limit", "N", "integer", "at most N events"),
        window(),
        opt("--ch", "CH,...", "channel", "the digital channels listed (else all of them)").csv(),
    };
    t["compare"] = {
        pos("RECA", "record", "the first record").req(),
        pos("RECB", "record", "the second record").req(),
        opt("--ch", "A,B", "channel", "the channels compared (else all the two records share)").csv().orWords("all"),
        window(),
        opt("--rtol", "R", "number", "the relative tolerance (1e-6)"),
        opt("--atol", "A", "number", "the absolute tolerance (1e-12)"),
        save(),
    };
    t["stats"] = {
        pos("REC.CH", "channel", "the analog channels measured").csv().req().many(),
        opt("--metric", "M,...", "word", "the measurements given (else min, max, mean, rms, abs_max)").csv()
            .oneOf("min|max|mean|rms|abs_max|p2p|argmax_t|argmin_t|missing"),
        window(), save(),
    };
    t["phasor"] = {
        pos("REC.CH", "channel", "the analog channels measured").csv().many(),
        at(), freq(), harmonic(), window(), save(),
        sw("--series", "the phasor along the record, kept as signals of the record (magnitude and angle)"),
        opt("--abc", "A,B,C", "channel", "with --series: a three-phase group, whose sequence components are kept too").of(3),
        filter(),
        opt("--stride", "CYC", "number", "with --series: the step between phasors, in cycles (0.25)"),
        opt("--as", "P", "id", "with --series: the prefix of the signals kept"),
    };
    t["calc"] = {
        pos("NAME", "id", "the calculation, one of calc --list"),
        pos("REC.CH", "channel", "the channels it takes, in the order of its inputs, all of one record").csv().many(),
        opt("--at", "T", "number", "the instant, in s: the outputs there (else at the record's last sample)"),
        sw("--series", "the outputs along the record, kept as signals of the record"),
        opt("--as", "P", "id", "with --series: the name of the signal kept (the prefix of their names when there are several outputs); else the calculation's"),
        freq(),
        sw("--list", "the calculations this comtrader was built with: their inputs and outputs"),
        sw("--check", "whether they are well formed: names, inputs, outputs, no command of the same name"),
    };
    t["impedance"] = {
        opt("--loop", "LOOP", "word", "the loop measured: two phases, a phase and ground, or a sequence (1, 2, 0)").oneOf("ab|bc|ca|ag|bg|cg|1|2|0").req(),
        volts().req(), amps().req(), k0(), z1(), z0(), parallel(), k0m(), z0m(),
        opt("--mho", "ANG", "number", "the distance a mho element of that angle measures, in degrees, kept beside the impedance"),
        opt("--memory", "TAU", "number", "with --mho: the time constant of the voltage memory, in s (16 cycles)"),
        secondary(), at(), freq(), filter(),
        opt("--stride", "CYC", "number", "the step of the series, in cycles (0.25)"),
        opt("--as", "P", "id", "the prefix of the signals kept"),
    };
    t["intervals"] = {
        pos("REC.CH", "channel", "the currents read: a pole's, or several").csv().req().many(),
        opt("--above", "LEVEL", "number", "the level above which the current flows, in the channel's unit (5 % of its peak)"),
        opt("--as", "NAME", "id", "keep one channel's result as a digital signal of that name: 1 while the current flows"),
        freq(),
    };
    t["locate"] = {
        opt("--loop", "LOOP", "word", "the faulted loop").oneOf(kLoops).req(),
        volts().req(), amps().req(), z1().req(), z0(),
        opt("--at", "T", "number", "an instant in the fault, in s: the cycle that ends there is measured").req(),
        opt("--length", "KM", "number", "the line's length: --z1 and --z0 are then the whole line's, and the distance is in km"),
        opt("--ratios", "CTR,PTR", "number", "the current and voltage ratios, where --z1 and --z0 are in secondary ohm").of(2),
        opt("--prefault", "T", "number", "an instant before the fault, in s, for the methods that take the load out"),
        volts("--remote-v"), amps("--remote-i"),
        opt("--remote-at", "T", "number", "the instant at the remote end, in s (else --at)"),
        filter(), filter("--remote-filter"), freq(),
    };
    t["note"] = {
        pos("TEXT", "text", "the conclusion, one argument").req(),
        opt("--refs", "f2,f3", "id", "the findings it rests on, by their ids").csv(),
        opt("--source", "WHO", "text", "who concludes it (user when left out)"),
    };

    t["export"] = {
        record(kActive),
        opt("--comtrade", "PREFIX", "path", "write PREFIX.cfg and PREFIX.dat"),
        opt("--rev", "YEAR", "word", "with --comtrade: the standard's revision (2013)").oneOf("2013|1999|1991"),
        opt("--dat", "FORMAT", "word", "the samples' format; float32 and int32 are of the 2013 revision").oneOf("float32|int32|int16|ascii"),
        freq(),
        opt("--cff", "FILE.cff", "path", "write one .cff file (2013)"),
        opt("--hdr", "TEXT_FILE", "path", "with --cff: the text that goes in its HDR section"),
        opt("--csv", "DIR", "path", "write the channels as CSV in that directory"),
        opt("--pkg", "DIR", "path", "write the record's store as a package in that directory"),
    };
    t["table"] = {
        pos("REC.CH", "channel", "the signals tabulated (else the selection)").csv().many(),
        window(),
        opt("--dt", "SEC", "number", "also a row every SEC seconds"),
        opt("--points", "N", "integer", "also N rows evenly spaced"),
        sw("--transpose", "signals in rows, instants in columns"),
        sw("--bare", "no header of where the table comes from"),
    };
    t["plot"] = {
        pos("REC.CH", "channel", "the signals drawn (else the selection)").csv().many(),
        out("the figure written: .pdf, .png or .svg (plot.pdf)"),
        window(),
        opt("--title", "T", "text", "the figure's title"),
        opt("--rate", "HZ", "number", "points a second drawn: a number (20000, 20k), auto or full").orWords("auto|full"),
        opt("--spec", "FILE.json", "path", "the figure laid out by a JSON spec, in place of a list of channels"),
        opt("--record", "REC", "record", "with --spec: the record a channel with no record in the spec belongs to"),
        opt("--width", "PX", "number", "the page's width (1000)"),
        opt("--height", "PX", "number", "the page's height (560)"),
        opt("--preset", "SIZE", "word", "a page sized for a paper's column").oneOf("ieee1col|ieee2col|a4"),
        opt("--scale", "K", "number", "for a .png: pixels a point (3)"),
        opt("--ydigits", "N", "integer", "the width left for the numbers of the y axes, in digits (6), or auto").orWords("auto"),
        sw("--yrotate", "the numbers of the y axes turned, without the ruler of ticks"),
        opt("--soe", "CH,...", "channel", "digital channels whose changes are marked with their times").csv(),
        opt("--ref-mark", "CH", "channel", "the digital channel the marked times count from (else the trigger)"),
        sw("--no-header", "no header over the figure"),
        sw("--no-grid", "no grid"),
    };
    t["report"] = {
        recordOrFile(kActiveOrFile),
        out("the page written: .pdf, .png or .svg (REC.report.pdf)"),
        window(),
        opt("--digitals", "WHICH", "channel", "the digital channels drawn: their names, key (the ones that matter), all, none, or the first N that change")
            .csv().orWords("key|all|none").orType("integer"),
        volts(), amps(), trip(), k0(), z1(), z0(), secondary(), freq(),
        opt("--frame", "STYLE", "word", "the axes in their boxes (default), or the axes alone").oneOf("box|axes"),
        opt("--legend", "WHERE", "word", "where the legends go (top)").oneOf("top|right|none"),
    };
    t["look"] = {
        recordOrFile(kActiveOrFile).many(),
        out("the figure written: .png, .pdf or .svg (REC.look.png)"),
        window(),
        opt("--digitals", "WHICH", "word", "the digital channels drawn: key (the ones that matter), all, none, or the first N that change")
            .oneOf("key|all|none").orType("integer"),
        freq(),
        opt("--rate", "HZ", "number", "points a second drawn: a number (20000, 20k), auto or full").orWords("auto|full"),
        sw("--each", "a figure for every record (REC.look.png), not all on one page"),
        opt("--width", "PX", "number", "the page's width (1000)"),
    };
    t["analyze"] = {
        recordOrFile(kActiveOrFile).many(),
        volts(), amps(), trip(), k0(), z1(), z0(), parallel(), k0m(), z0m(), secondary(), window(), freq(), save(),
        sw("--web", "then show the record in the browser, as view does"),
        port(), figure(), noBrowser(),
    };
    t["view"] = {
        recordOrFile("records of the project, or records' files (all the project's when left out)").many(),
        opt("--live", "NAME", "text", "a run that is going on, by its name or its ring's path (not on Windows)"),
        opt("--bus", "FILE|-|IFACE", "text", "a process bus as it goes: the Sampled Values in a capture that grows (.pcap, .pcapng), - for the standard input, or on Linux an interface heard (eth0)"),
        opt("--sv", "ID", "text", "with --bus: the svID of the stream to follow (the first that comes)"),
        figure(), port(), noBrowser(),
        opt("--page", "FILE.html", "path", "serve that page in place of the program's own (while it is being written)"),
    };
    t["capture"] = {
        opt("--live", "NAME", "text", "the run, by its name or its ring's path").req(),
        opt("--on", "CH", "channel", "the channel whose change takes the capture").req(),
        opt("--above", "LEVEL", "number", "take it when the channel rises above that level, not when it changes"),
        opt("--pre", "S", "number", "seconds kept before the change (0.1)"),
        opt("--post", "S", "number", "seconds kept after it (0.3)"),
        opt("--hold", "S", "number", "seconds after a capture in which the channel takes no other (--post)"),
        opt("--freq", "F0", "number", "the system's frequency in Hz, 50 or 60, where the run does not tell it"),
        volts().many(), amps().many(), k0(), z1(), z0(), trip(), secondary(),
        opt("--as", "BASE", "id", "the base of the records' names in the project (the run's name)"),
        sw("--follow", "go on capturing, one record a change"),
        opt("--count", "N", "integer", "with --follow: stop after N captures"),
        opt("--timeout", "S", "number", "give up after that many seconds with no change"),
    };
    return t;
}

Json words(const char* list) {
    Json a = Json::array();
    std::stringstream ss(list);
    std::string w;
    while (std::getline(ss, w, '|'))
        if (!w.empty()) a.push(w);
    return a;
}

Json tell(const Arg& a) {
    Json j = Json::object();
    j.put(a.positional ? "arg" : "flag", a.name);
    if (*a.alias) j.put("alias", words(a.alias));
    if (!a.positional && *a.value) j.put("value", a.value);
    j.put("type", a.type);
    if (*a.alt) j.put("or", words(a.alt));
    if (*a.words) j.put("words", words(a.words));
    if (a.list) j.put("list", true);
    if (a.size > 0) j.put("size", a.size);
    if (a.required) j.put("required", true);
    if (a.repeat) j.put("repeat", true);
    j.put("help", a.help);
    return j;
}

}  // namespace

const std::vector<Arg>* of(const std::string& command) {
    static const std::map<std::string, std::vector<Arg>> table = build();
    const auto it = table.find(command);
    return it == table.end() ? nullptr : &it->second;
}

void put(Json& item, const std::string& command) {
    Json positionals = Json::array(), options = Json::array();
    if (const std::vector<Arg>* rows = of(command))
        for (const Arg& a : *rows) (a.positional ? positionals : options).push(tell(a));
    item.put("positionals", positionals);
    item.put("options", options);
}

Json common() {
    Json a = Json::array();
    a.push(tell(sw("--json", "the result as one JSON object on the standard output, for a program")));
    a.push(tell(sw("--help", "that command's help, and nothing done").aka("-h")));
    return a;
}

Json types() {
    Json t = Json::object();
    t.put("switch", "no value: the option is given or not");
    t.put("word", "one of the words listed in \"words\"");
    t.put("number", "a decimal number (0.25, 1e-6, -3)");
    t.put("integer", "a whole number");
    t.put("text", "free text, one argument");
    t.put("path", "a file or a directory");
    t.put("id", "a name without spaces: a record's alias, a signal's name, a finding's id, a command");
    t.put("record", "a record of the project, by its name");
    t.put("channel", "a channel: REC.CH, or CH of the active record; in a list the record carries over (REC.VA,VB,VC); REC.A+B is the sum of two");
    return t;
}

}  // namespace cmdargs
