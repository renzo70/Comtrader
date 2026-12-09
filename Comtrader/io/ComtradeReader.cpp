#include "io/ComtradeReader.hpp"

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <string>

#include "core/Comtrade.hpp"

namespace io {

namespace fs = std::filesystem;

namespace {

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
        comt.put("ps", std::string(1, ch.get_PS()));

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
    timestamps.put("first_sample", comtrade.get_Time1());
    timestamps.put("trigger", comtrade.get_TimeTrigger());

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
