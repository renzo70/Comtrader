#include "io/ComtradeReader.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "core/Comtrade.hpp"

namespace io {

namespace fs = std::filesystem;

namespace {

// A cfg date as the rest of the tool reads it, dd/mm/yyyy,hh:mm:ss.ffffff.
// COMTRADE 1991 writes mm/dd/yy, 1999 and 2013 dd/mm/yyyy: the revision
// decides, unless a field over 12 says which is the month. A two-digit year
// is 19yy from 70 on, 20yy before.
std::string normalizeDate(const std::string& raw, const std::string& revision) {
    int a = 0, b = 0, y = 0;
    char rest[64] = {0};
    if (std::sscanf(raw.c_str(), "%d/%d/%d,%63s", &a, &b, &y, rest) != 4) return raw;
    bool month_first = revision == "1991" || revision.empty();
    if (a > 12) month_first = false;
    else if (b > 12) month_first = true;
    const int day = month_first ? b : a, month = month_first ? a : b;
    if (y < 100) y += y >= 70 ? 1900 : 2000;
    char out[96];
    std::snprintf(out, sizeof out, "%02d/%02d/%04d,%s", day, month, y, rest);
    return out;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}

// Find a sibling file `stem + ext` trying lowercase then uppercase extension.
std::string findSibling(const std::string& stem, const std::string& ext_lower) {
    std::string ext_upper = ext_lower;
    std::transform(ext_upper.begin(), ext_upper.end(), ext_upper.begin(),
                   [](unsigned char c) { return std::toupper(c); });
    if (fs::exists(stem + ext_lower)) return stem + ext_lower;
    if (fs::exists(stem + ext_upper)) return stem + ext_upper;
    return {};
}

}  // namespace

RecordPaths ComtradeReader::resolve(const std::string& input) {
    fs::path p(input);
    std::string stem;
    std::string cfg;

    const std::string ext = lower(p.extension().string());
    if (ext == ".cfg" && fs::exists(p)) {
        cfg = input;
        stem = (p.parent_path() / p.stem()).string();
    } else {
        // Treat the input as a stem and look for the .cfg sibling.
        stem = input;
        cfg = findSibling(stem, ".cfg");
        if (cfg.empty() && fs::exists(p) && ext == ".cfg") {
            cfg = input;
        }
    }
    if (cfg.empty()) {
        throw std::runtime_error("cannot find .cfg for '" + input + "'");
    }

    RecordPaths paths;
    paths.stem = stem;
    paths.cfg = cfg;
    paths.dat = findSibling(stem, ".dat");
    return paths;
}

bool ComtradeReader::isCff(const std::string& path) {
    return lower(fs::path(path).extension().string()) == ".cff";
}

RecordPaths ComtradeReader::splitCff(const std::string& path, const std::string& out_stem) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot read " + path);
    const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string mark = "--- file type:";
    auto startsHere = [&](std::size_t pos) {
        if (all.compare(pos, mark.size(), mark) == 0) return true;
        std::string head = all.substr(pos, mark.size());  // the case is not fixed
        return lower(head) == mark;
    };
    // next section line at or after `from`, at the start of a line
    auto nextMark = [&](std::size_t from) {
        for (std::size_t p = from; p < all.size(); ) {
            if (startsHere(p)) return p;
            const std::size_t nl = all.find('\n', p);
            if (nl == std::string::npos) break;
            p = nl + 1;
        }
        return std::string::npos;
    };
    RecordPaths paths;
    paths.stem = out_stem;
    std::size_t pos = nextMark(0);
    if (pos == std::string::npos) throw std::runtime_error(path + ": no '--- file type:' section");
    bool have_cfg = false, have_dat = false;
    while (pos != std::string::npos && pos < all.size()) {
        const std::size_t nl = all.find('\n', pos);
        std::string head = all.substr(pos, (nl == std::string::npos ? all.size() : nl) - pos);
        while (!head.empty() && (head.back() == '\r' || head.back() == ' ')) head.pop_back();
        const std::string h = lower(head);
        const std::size_t body = nl == std::string::npos ? all.size() : nl + 1;
        std::size_t end;
        std::string kind;
        if (h.find("dat") != std::string::npos && h.find("ascii") == std::string::npos) {
            // binary samples: the header gives the byte count, the bytes may hold anything
            const std::size_t colon = h.rfind(':');
            long count = -1;
            if (colon != std::string::npos && colon > mark.size()) count = std::atol(h.c_str() + colon + 1);
            if (count < 0) throw std::runtime_error(path + ": a binary DAT section without its byte count");
            end = std::min(all.size(), body + static_cast<std::size_t>(count));
            kind = "dat";
        } else {
            end = nextMark(body);
            if (end == std::string::npos) end = all.size();
            kind = h.find("cfg") != std::string::npos ? "cfg"
                 : h.find("inf") != std::string::npos ? "inf"
                 : h.find("hdr") != std::string::npos ? "hdr"
                 : h.find("dat") != std::string::npos ? "dat" : "";
        }
        if (!kind.empty() && (end > body || kind == "cfg" || kind == "dat")) {
            const std::string file = out_stem + "." + kind;
            std::ofstream out(file, std::ios::binary);
            out.write(all.data() + body, static_cast<std::streamsize>(end - body));
            if (kind == "cfg") { paths.cfg = file; have_cfg = true; }
            if (kind == "dat") { paths.dat = file; have_dat = true; }
        }
        pos = end < all.size() ? nextMark(end) : std::string::npos;
    }
    if (!have_cfg) throw std::runtime_error(path + ": no CFG section");
    if (!have_dat) throw std::runtime_error(path + ": no DAT section");
    return paths;
}

Json ComtradeReader::readMeta(const std::string& input, const std::string& record_name) {
    const RecordPaths paths = resolve(input);

    Comtrade comtrade(paths.cfg);
    comtrade.read_cfg();

    // Per-channel analog passthrough (the writer/round-trip contract).
    Json analog = Json::object();
    for (const cfg_analog& ch : comtrade.analogChannels()) {
        Json comt = Json::object();
        comt.put("an", ch.get_An());
        comt.put("ph", ch.get_ph());
        comt.put("ccbm", ch.get_ccbm());
        comt.put("uu", ch.get_uu());
        comt.put("a", ch.get_a());
        comt.put("b", ch.get_b());
        comt.put("skew", ch.get_skew());
        comt.put("min_raw", ch.get_min());
        comt.put("max_raw", ch.get_max());
        comt.put("primary", ch.get_primary());
        comt.put("secondary", ch.get_secondary());
        // a 1991 cfg has no P/S field: empty, not a NUL
        comt.put("ps", ch.get_PS() == '\0' ? std::string() : std::string(1, ch.get_PS()));

        Json entry = Json::object();
        entry.put("unit", ch.get_uu());
        entry.put("comtrade", comt);
        analog.put(ch.get_ch_id(), entry);  // keyed by original name (verbatim)
    }

    Json digital_channels = Json::object();
    for (const cfg_digital& d : comtrade.digitalChannels()) {
        Json comt = Json::object();
        comt.put("dn", d.get_Dn());
        comt.put("ph", d.get_ph());
        comt.put("ccbm", d.get_ccbm());
        comt.put("y", d.get_y());

        Json entry = Json::object();
        entry.put("comtrade", comt);
        digital_channels.put(d.get_ch_id(), entry);
    }
    Json digital = Json::object();
    digital.put("file", "digital.json");
    digital.put("channels", digital_channels);

    const double rate = comtrade.getSampleRate();
    Json time = Json::object();
    if (comtrade.getNumRates() <= 1) {
        time.put("type", "uniform");
        time.put("start", 0.0);
        time.put("step", rate > 0 ? 1.0 / rate : 0.0);
        time.put("samples", comtrade.getEndSample());
        time.put("unit", "s");
    } else {
        time.put("type", "multirate");      // per-segment detail: see DESIGN [fase futura]
        time.put("nrates", comtrade.getNumRates());
        time.put("samples", comtrade.getEndSample());
        time.put("unit", "s");
    }

    Json source = Json::object();
    source.put("format", "comtrade");
    source.put("revision", comtrade.getRevisionYear());
    source.put("cfg", paths.cfg);
    source.put("dat", paths.dat);

    Json timestamps = Json::object();
    const std::string rev = comtrade.getRevisionYear();
    timestamps.put("first_sample", normalizeDate(comtrade.get_Time1(), rev));
    timestamps.put("trigger", normalizeDate(comtrade.get_TimeTrigger(), rev));
    // as the cfg wrote them
    timestamps.put("first_sample_cfg", comtrade.get_Time1());
    timestamps.put("trigger_cfg", comtrade.get_TimeTrigger());

    Json alignment = Json::object();
    alignment.put("mode", "none");
    alignment.put("offset", 0.0);

    Json meta = Json::object();
    meta.put("format", "comtrader-meta");
    meta.put("version", 1);
    meta.put("record", record_name);
    meta.put("source", source);
    meta.put("station", comtrade.getStationName());
    meta.put("device", comtrade.getRecordingDeviceId());
    meta.put("line_frequency", comtrade.getNominalFrequency());
    meta.put("sample_rate", rate);
    meta.put("samples", comtrade.getEndSample());
    meta.put("duration", comtrade.getDurationSeconds());
    meta.put("time", time);
    meta.put("timestamps", timestamps);
    meta.put("alignment", alignment);
    meta.put("roles", Json::object());
    meta.put("analog", analog);
    meta.put("digital", digital);
    return meta;
}

}  // namespace io
