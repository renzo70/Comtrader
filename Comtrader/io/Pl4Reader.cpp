#include "io/Pl4Reader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace io {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kBinHeader = 80;
constexpr std::size_t kBinVarRow = 16;
constexpr double kAsciiEndSentinel = -9999.0;

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        throw std::runtime_error("cannot open pl4: " + path);
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string trim(const std::string& s) {
    std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    std::size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Store-safe channel id piece: no ':' (REC:CH addressing), no ','.
std::string safe(std::string s) {
    for (char& c : s) {
        if (c == ':' || c == ',' || c == ' ') c = '_';
    }
    return s;
}

// Make `name` unique within `used` by suffixing _2, _3, ...
std::string uniqued(std::set<std::string>& used, const std::string& name) {
    std::string candidate = name;
    int suffix = 2;
    while (used.count(candidate) != 0) {
        candidate = name + "_" + std::to_string(suffix++);
    }
    used.insert(candidate);
    return candidate;
}

std::string pairName(std::set<std::string>& used, const std::string& prefix,
                     const std::string& from, const std::string& to) {
    const std::string t = (to.empty() || to == "TERRA") ? "GND" : safe(to);
    return uniqued(used, prefix + "_" + safe(from) + "_" + t);
}

// -- PISA binary --------------------------------------------------------

uint32_t u32le(const std::string& b, std::size_t off) {
    uint32_t v = 0;
    std::memcpy(&v, b.data() + off, 4);
    return v;  // LE hosts only, like the rest of the tool
}

float f32le(const std::string& b, std::size_t off) {
    float v = 0;
    std::memcpy(&v, b.data() + off, 4);
    return v;
}

bool looksBinary(const std::string& blob) {
    if (blob.size() < kBinHeader) return false;
    const uint32_t nvar2 = u32le(blob, 48);
    const uint32_t size1 = u32le(blob, 56);
    return nvar2 > 0 && nvar2 % 2 == 0 && size1 == blob.size() + 1;
}

Pl4Data readBinary(const std::string& blob, const std::string& path) {
    const uint32_t nvar = u32le(blob, 48) / 2;
    const double dt = f32le(blob, 40);
    if (blob.size() < kBinHeader + nvar * kBinVarRow) {
        throw std::runtime_error("truncated pl4 variable table: " + path);
    }

    Pl4Data d;
    d.dialect = "binary";
    d.dt = dt;
    std::set<std::string> used;
    for (uint32_t ch = 0; ch < nvar; ++ch) {
        const std::size_t off = kBinHeader + ch * kBinVarRow;
        const char type = blob[off + 3];
        const std::string from = trim(blob.substr(off + 4, 6));
        const std::string to = trim(blob.substr(off + 10, 6));
        switch (type) {
            case '4':
                d.names.push_back(uniqued(used, "V_" + safe(from)));
                d.units.push_back("V");
                break;
            case '8':
                d.names.push_back(pairName(used, "V", from, to));
                d.units.push_back("V");
                break;
            case '9':
            case '1':
                d.names.push_back(pairName(used, "I", from, to));
                d.units.push_back("A");
                break;
            case '7':
                d.names.push_back(pairName(used, "E", from, to));
                d.units.push_back("");
                break;
            case '2':
                // TACS: ATP writes the row as FROM="TACS", TO=<signal>,
                // so the pair already names it. Falling through to the
                // default gave "X2_TACS_FILT" where the ASCII dialect
                // reads the same channel as "TACS_FILT".
                d.names.push_back(uniqued(used,
                    (from.empty() ? std::string("TACS") : safe(from))
                    + "_" + safe(to)));
                d.units.push_back("");
                break;
            case '3':
                // MODELS: spelled out, so the two dialects agree (the
                // ASCII one names it from the keyword table, which
                // carries "MODELS" verbatim).
                d.names.push_back(uniqued(used, "MODELS_" + safe(to)));
                d.units.push_back("");
                break;
            default:
                d.names.push_back(pairName(used, std::string("X") + type, from, to));
                d.units.push_back("");
                break;
        }
    }

    const std::size_t data_off = kBinHeader + nvar * kBinVarRow;
    const std::size_t row = (nvar + 1) * 4;
    const std::size_t steps = (blob.size() - data_off) / row;
    if (steps == 0) {
        throw std::runtime_error("pl4 has no data rows: " + path);
    }
    d.values.assign(nvar, {});
    for (auto& col : d.values) col.reserve(steps);
    d.time.reserve(steps);
    for (std::size_t s = 0; s < steps; ++s) {
        const std::size_t base = data_off + s * row;
        d.time.push_back(f32le(blob, base));
        for (uint32_t ch = 0; ch < nvar; ++ch) {
            d.values[ch].push_back(f32le(blob, base + 4 * (ch + 1)));
        }
    }
    // The header's deltat is the SOLVE step; with ATP's IPLOT > 1 the
    // rows land every k*deltat and carry their own times (pinned on
    // a CTP case, 2026-07-22: header 5 us, rows 25 us —
    // trusting the header compressed every time axis 5x and blanked
    // windowed plots past 1/5 of the record). The row spacing is the
    // record's real sample interval; the header only breaks ties.
    if (steps > 1) {
        // Take the spacing over the WHOLE span, not the first pair: the
        // row times are float32, so a single difference carries their
        // rounding (2.5e-5 read back as 2.5000001e-05 -> 39999.998 Hz),
        // and the record then refuses to compare against the same run
        // read from the ASCII dialect, whose times are decimal text.
        // Averaging over n-1 steps puts the rate back on its exact
        // value (measured on a 40 kHz record: 40000.00101 ->
        // 40000). The header's deltat is the SOLVE step; with ATP's
        // IPLOT > 1 the rows land every k*deltat and carry their own
        // times (pinned 2026-07-22: header 5 us, rows 25 us — trusting
        // the header compressed every time axis 5x and blanked
        // windowed plots past 1/5 of the record). The row spacing is
        // the record's real sample interval; the header only breaks
        // ties.
        const double row_dt = (d.time[steps - 1] - d.time[0])
                              / static_cast<double>(steps - 1);
        if (row_dt > 0.0 && (d.dt <= 0.0 || row_dt > d.dt * 1.5))
            d.dt = row_dt;
    }
    return d;
}

// -- `10f10.` ASCII ------------------------------------------------------

// Whitespace tokens starting at line `pos`; advances `pos` past the last
// line consumed (block boundaries in this dialect are line-aligned).
std::vector<std::string> takeTokens(const std::vector<std::string>& lines,
                                    std::size_t& pos, std::size_t count) {
    std::vector<std::string> out;
    while (out.size() < count && pos < lines.size()) {
        std::istringstream ss(lines[pos++]);
        std::string tok;
        while (ss >> tok) out.push_back(tok);
    }
    if (out.size() < count) {
        throw std::runtime_error("truncated pl4 ASCII header");
    }
    return out;
}

// `count` NAME cells starting at line `pos`: fixed 7-column stride (a
// 6-column name plus its separator) from the first non-blank column of
// each line. A whitespace split MISCOUNTS here, because ATP names may
// carry INTERIOR blanks -- a bus "ELO  A", machine buses "MACH 1",
// "MACH 2" -- and one extra
// token shifts the whole table, so the numeric index block that follows
// is read as names and the first stol() throws. ATP left-justifies each
// name inside its cell, so trailing blanks are padding and interior ones
// are part of the name.
std::vector<std::string> takeNames(const std::vector<std::string>& lines,
                                   std::size_t& pos, std::size_t count) {
    std::vector<std::string> out;
    while (out.size() < count && pos < lines.size()) {
        const std::string& line = lines[pos++];
        std::size_t k = line.find_first_not_of(' ');
        if (k == std::string::npos) continue;
        for (; k < line.size() && out.size() < count; k += 7) {
            std::string cell = line.substr(k, 6);
            const std::size_t end = cell.find_last_not_of(' ');
            cell = end == std::string::npos ? "" : cell.substr(0, end + 1);
            out.push_back(cell);
        }
    }
    if (out.size() < count) {
        throw std::runtime_error("truncated pl4 ASCII header");
    }
    return out;
}

Pl4Data readAscii(const std::string& blob, const std::string& path) {
    std::vector<std::string> lines;
    {
        std::istringstream ss(blob);
        std::string line;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
        }
    }
    if (lines.empty()) {
        throw std::runtime_error("empty pl4: " + path);
    }

    // line 1: date time NTOT N2 NIDX NKW1 N5 fmt   (fmt contains "f10.")
    std::istringstream head(lines[0]);
    std::string date, clock, fmt;
    long ntot = 0, n2 = 0, nidx = 0, nkw1 = 0, n5 = 0;
    if (!(head >> date >> clock >> ntot >> n2 >> nidx >> nkw1 >> n5 >> fmt)
        || fmt.find("f10.") == std::string::npos) {
        throw std::runtime_error("not a pl4 ASCII (10f10.) header: " + path);
    }
    if (nidx <= 0 || nidx % 2 != 0 || ntot < 1 || nkw1 < 1) {
        throw std::runtime_error("bad pl4 ASCII counts: " + path);
    }

    std::size_t pos = 1;
    const std::vector<std::string> keywords =
        takeNames(lines, pos, static_cast<std::size_t>(nkw1 - 1));
    const std::vector<std::string> buses =
        takeNames(lines, pos, static_cast<std::size_t>(ntot - 1));
    const std::vector<std::string> idx_tokens =
        takeTokens(lines, pos, static_cast<std::size_t>(nidx));

    // channel pairs: bus index i -> buses[i-2]; 0 = node voltage of the
    // first index; 1 = the ground side of a branch pair.
    //
    // V vs I for a PAIR is in the header after all: N2 is twice the
    // number of VOLTAGE channels -- the ASCII twin of the binary
    // dialect's NV -- and ATP emits every voltage channel before the
    // first current. Measured over the CTP corpus: Pl4Bin 8 = 2x4
    // voltages of 6 channels, Sat98 4 = 2x2 of 3, Chopper 4 = 2x2 of 7,
    // a 39-channel case 70 = 2x35, MyFirst 2 = 2x1 of 1. Without it a branch
    // VOLTAGE was read as a current (Sat98's first channel came out
    // "I_N1_GND" where the binary reads "V_N1_GND").
    const long nvolt = n2 / 2;
    auto bus = [&](long i) -> std::string {
        if (i == 1) return "";  // ground
        if (i >= 2 && i <= ntot) {
            return buses[static_cast<std::size_t>(i - 2)];
        }
        // beyond the bus table the index reaches into the keyword
        // list: keyword k (1-based) sits at index ntot + 1 + k — how
        // TACS/MODELS variables are encoded, as the pair
        // ("TACS", varname) (pinned on tpbigs, CTP case SwT13)
        const long k = i - ntot - 2;
        if (k >= 0 && k < static_cast<long>(keywords.size())) {
            return keywords[static_cast<std::size_t>(k)];
        }
        throw std::runtime_error("pl4 bus index out of range: " + path);
    };
    Pl4Data d;
    d.dialect = "ascii";
    std::set<std::string> used;
    for (long k = 0; k < nidx; k += 2) {
        const long ia = std::stol(idx_tokens[static_cast<std::size_t>(k)]);
        const long ib = std::stol(idx_tokens[static_cast<std::size_t>(k + 1)]);
        if (ib == 0) {
            d.names.push_back(uniqued(used, "V_" + safe(bus(ia))));
            d.units.push_back("V");
        } else if (bus(ia) == "TACS" || bus(ia) == "MODELS") {
            d.names.push_back(uniqued(used,
                                      bus(ia) + "_" + safe(bus(ib))));
            d.units.push_back("-");
        } else if (k / 2 < nvolt) {
            d.names.push_back(pairName(used, "V", bus(ia), bus(ib)));
            d.units.push_back("V");
        } else {
            d.names.push_back(pairName(used, "I", bus(ia), bus(ib)));
            d.units.push_back("A");
        }
    }
    const std::size_t nchan = d.names.size();
    d.values.assign(nchan, {});

    // data: rows of 1 + nchan values in fixed 10-column fields, 10 per
    // line, wrapping across lines; fields may touch (never split on
    // whitespace). The -9999 time sentinel ends the data.
    std::vector<double> row;
    row.reserve(nchan + 1);
    bool done = false;
    for (; pos < lines.size() && !done; ++pos) {
        const std::string& line = lines[pos];
        for (std::size_t col = 0; col + 10 <= line.size() + 9; col += 10) {
            const std::string field = trim(line.substr(col, 10));
            if (field.empty()) break;
            row.push_back(std::stod(field));
            if (row.size() == 1 && row[0] == kAsciiEndSentinel) {
                done = true;
                break;
            }
            if (row.size() == nchan + 1) {
                d.time.push_back(row[0]);
                for (std::size_t ch = 0; ch < nchan; ++ch) {
                    d.values[ch].push_back(row[ch + 1]);
                }
                row.clear();
            }
        }
    }
    if (d.time.empty()) {
        throw std::runtime_error("pl4 has no data rows: " + path);
    }
    if (d.time.size() > 1) d.dt = d.time[1] - d.time[0];
    return d;
}

}  // namespace

bool Pl4Reader::matches(const std::string& input) {
    return lower(fs::path(input).extension().string()) == ".pl4";
}

Pl4Data Pl4Reader::read(const std::string& path) {
    const std::string blob = readAll(path);
    if (looksBinary(blob)) return readBinary(blob, path);
    // a binary pl4 says its own size: one that has fewer bytes was cut short
    // (a copy that stopped, a run that did not end)
    if (blob.size() >= kBinHeader) {
        const uint32_t nvar2 = u32le(blob, 48), size1 = u32le(blob, 56);
        if (nvar2 > 0 && nvar2 % 2 == 0 && size1 > blob.size() + 1 && size1 < (1u << 31))
            throw std::runtime_error("a binary pl4 cut short: it says " + std::to_string(size1 - 1) + " bytes, the file has " +
                                     std::to_string(blob.size()) + ": " + path);
    }
    return readAscii(blob, path);
}

Json Pl4Reader::readMeta(const std::string& path, const std::string& record_name) {
    const Pl4Data d = read(path);

    Json analog = Json::object();
    for (std::size_t k = 0; k < d.names.size(); ++k) {
        Json entry = Json::object();
        entry.put("unit", d.units[k]);
        entry.put("index", static_cast<double>(k + 1));  // file order
        analog.put(d.names[k], entry);
    }

    Json digital = Json::object();
    digital.put("file", "digital.json");
    digital.put("channels", Json::object());

    const double n = static_cast<double>(d.time.size());
    Json time = Json::object();
    time.put("type", "uniform");
    time.put("start", d.time.front());
    time.put("step", d.dt);
    time.put("samples", n);
    time.put("unit", "s");

    Json source = Json::object();
    source.put("format", "pl4");
    source.put("dialect", d.dialect);
    source.put("pl4", path);

    Json timestamps = Json::object();
    timestamps.put("first_sample", "");
    timestamps.put("trigger", "");

    Json alignment = Json::object();
    alignment.put("mode", "none");
    alignment.put("offset", 0.0);

    Json meta = Json::object();
    meta.put("format", "comtrader-meta");
    meta.put("version", 1);
    meta.put("record", record_name);
    meta.put("source", source);
    meta.put("station", fs::path(path).stem().string());
    meta.put("device", "ATP");
    meta.put("line_frequency", 0.0);
    meta.put("sample_rate", d.dt > 0 ? 1.0 / d.dt : 0.0);
    meta.put("samples", n);
    meta.put("duration", d.time.back() - d.time.front());
    meta.put("time", time);
    meta.put("timestamps", timestamps);
    meta.put("alignment", alignment);
    meta.put("roles", Json::object());
    meta.put("analog", analog);
    meta.put("digital", digital);
    return meta;
}

}  // namespace io
