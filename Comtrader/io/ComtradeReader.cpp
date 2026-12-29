#include "io/ComtradeReader.hpp"

#include <algorithm>
#include <cstring>
#include <vector>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "core/CivilTime.hpp"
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

// A cfg date moved `seconds` on, written as the cfg wrote it: month first
// in a 1991 cfg, day first after; the fraction with as many digits as it
// had (6 at least). Unreadable, it is left as it is.
std::string shiftDate(const std::string& raw, const std::string& revision, double seconds) {
    int a = 0, b = 0, y = 0, hh = 0, mm = 0, ss = 0;
    char frac[32] = {0};
    if (std::sscanf(raw.c_str(), "%d/%d/%d,%d:%d:%d.%31[0-9]", &a, &b, &y, &hh, &mm, &ss, frac) < 6) return raw;
    bool month_first = revision == "1991" || revision.empty();
    if (a > 12) month_first = false;
    else if (b > 12) month_first = true;
    const int day = month_first ? b : a, month = month_first ? a : b;
    if (y < 100) y += y >= 70 ? 1900 : 2000;
    int digits = static_cast<int>(std::strlen(frac));
    long long ns = 0;
    for (int k = 0; k < 9; ++k) ns = ns * 10 + (k < digits ? frac[k] - '0' : 0);
    long long t = (civil::daysFromCivil(y, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400
                   + hh * 3600LL + mm * 60LL + ss);
    ns += std::llround(seconds * 1e9);
    t += ns >= 0 ? ns / 1000000000 : -((-ns + 999999999) / 1000000000);
    ns -= (ns >= 0 ? ns / 1000000000 : -((-ns + 999999999) / 1000000000)) * 1000000000;
    long long days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
    long long sod = t - days * 86400;
    long long yy; unsigned mo, dd;
    civil::civilFromDays(days, yy, mo, dd);
    digits = std::max(6, std::min(9, digits));
    long long f = ns;
    for (int k = 9; k > digits; --k) f /= 10;
    char out[96];
    std::snprintf(out, sizeof out, "%02u/%02u/%04lld,%02lld:%02lld:%02lld.%0*lld",
                  month_first ? mo : dd, month_first ? dd : mo, yy,
                  sod / 3600, sod / 60 % 60, sod % 60, digits, f);
    return out;
}

// The lines of a text file, each with its own end (LF or CR LF) kept.
std::vector<std::string> linesOf(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot read " + path);
    const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::string> lines;
    for (std::size_t p = 0; p < all.size();) {
        const std::size_t nl = all.find('\n', p);
        const std::size_t end = nl == std::string::npos ? all.size() : nl + 1;
        lines.push_back(all.substr(p, end - p));
        p = end;
    }
    return lines;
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

// A .dat split in parts .D00 to .D99 (C37.111-1999, 6.2): the parts there
// are, from .D00 on, in order, either case.
std::vector<std::string> datParts(const std::string& stem) {
    std::vector<std::string> parts;
    for (int k = 0; k < 100; ++k) {
        char ext[8];
        std::snprintf(ext, sizeof ext, ".d%02d", k);
        const std::string part = findSibling(stem, ext);
        if (part.empty()) break;
        parts.push_back(part);
    }
    return parts;
}

// The parts joined, once: a copy in the temporary folder named by the
// parts' paths, sizes and times, made again when one of them changes.
std::string joinParts(const std::vector<std::string>& parts) {
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a
    auto mix = [&](const std::string& text) {
        for (unsigned char c : text) { h ^= c; h *= 1099511628211ull; }
    };
    for (const std::string& part : parts) {
        std::error_code ec;
        mix(fs::absolute(part, ec).string());
        mix(std::to_string(fs::file_size(part, ec)));
        mix(std::to_string(static_cast<long long>(fs::last_write_time(part, ec).time_since_epoch().count())));
    }
    char name[64];
    std::snprintf(name, sizeof name, "comtrader-%016llx.dat", static_cast<unsigned long long>(h));
    std::error_code ec;
    const fs::path out = fs::temp_directory_path(ec) / name;
    if (ec) throw std::runtime_error("no temporary folder to join " + parts.front() + " and the parts after it");
    if (fs::exists(out)) return out.string();
    const fs::path tmp = out.string() + ".part";
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        if (!o.is_open()) throw std::runtime_error("cannot write " + tmp.string());
        for (const std::string& part : parts) {
            std::ifstream in(part, std::ios::binary);
            if (!in.is_open()) throw std::runtime_error("cannot read " + part);
            o << in.rdbuf();
        }
        if (!o.good()) throw std::runtime_error("cannot write " + tmp.string());
    }
    fs::rename(tmp, out, ec);
    if (ec) throw std::runtime_error("cannot write " + out.string());
    return out.string();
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
    if (paths.dat.empty()) {
        paths.parts = datParts(stem);
        if (!paths.parts.empty()) paths.dat = joinParts(paths.parts);
    }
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

namespace {

// A .dat in memory, sample by sample: a binary sample is a fixed number of
// bytes, an ASCII one a line.
struct DatImage {
    int ft = 0;
    long bytes = 0;
    double unit = 1e-6;              // one step of a stamp, in seconds
    std::vector<std::string> ascii;
    std::string binary;

    DatImage(const Comtrade& c, const std::string& dat)
        : ft(c.getFileType()),
          bytes(8 + c.getAnalogChannelCount() * (c.getFileType() == 0 ? 2 : 4)
                + 2 * ((c.getDigitalChannelCount() + 15) / 16)),
          unit(1e-6 * c.getTimeMultiplier()) {
        if (ft == 1) {
            // a sample a line: a blank line is none
            // 0x1A, after the last line, ends the file (1999, 6.3)
            for (std::string& l : linesOf(dat)) {
                if (!l.empty() && l[0] == '\x1a') break;
                if (l.find_first_not_of(" \t\r\n") != std::string::npos) ascii.push_back(std::move(l));
            }
        } else {
            std::ifstream in(dat, std::ios::binary);
            if (!in.is_open()) throw std::runtime_error("cannot read " + dat);
            binary.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }
    }
    long count() const {
        return ft == 1 ? static_cast<long>(ascii.size()) : static_cast<long>(binary.size() / bytes);
    }
    // A sample's stamp in seconds; NaN where it is missing (an empty field,
    // or 0xFFFFFFFF).
    double stamp(long i) const {
        if (ft == 1) {
            const std::string& l = ascii[i];
            const std::size_t c1 = l.find(',');
            const std::size_t c2 = c1 == std::string::npos ? c1 : l.find(',', c1 + 1);
            if (c2 == std::string::npos) return std::nan("");
            const std::string f = l.substr(c1 + 1, c2 - c1 - 1);
            if (f.find_first_not_of(" \t") == std::string::npos) return std::nan("");
            return std::atof(f.c_str()) * unit;
        }
        uint32_t v = 0;
        std::memcpy(&v, binary.data() + i * bytes + 4, 4);
        return v == 0xFFFFFFFFu ? std::nan("") : v * unit;
    }
};

// The record's rates, as the .cfg's lines give them: {rate, number of the
// last sample at it}. A .cfg with no rate (nrates 0) leaves the times to
// the stamps: then the runs of samples a constant step apart, each at the
// rate its stamps show (a whole number of Hz where the stamps cannot tell
// it from one).
std::vector<std::pair<double, long>> rateTable(const Comtrade& c, const DatImage* dat, const std::string& where) {
    if (c.getNumRates() > 0) return c.getRates();
    if (dat == nullptr) return c.getRates();
    const long n = std::min<long>(c.getEndSample(), dat->count());
    if (n < 2) throw std::runtime_error(where + ": no sampling rate, and too few samples to read one from the stamps");
    std::vector<double> t(static_cast<std::size_t>(n));
    for (long i = 0; i < n; ++i) {
        t[i] = dat->stamp(i);
        if (!std::isfinite(t[i]))
            throw std::runtime_error(where + ": sample " + std::to_string(i + 1)
                                     + " has no time stamp, and the .cfg gives no sampling rate");
        if (i > 0 && !(t[i] > t[i - 1]))
            throw std::runtime_error(where + ": the time stamps do not increase at sample " + std::to_string(i + 1));
    }
    const double tol = 2.0 * dat->unit;   // a stamp is rounded to its unit
    auto rateOf = [&](long a, long z) {   // samples [a, z)
        if (z - a < 2) {                  // one sample: the step to its neighbour
            const long j = z < n ? z : a;
            return 1.0 / (t[j] - t[j - 1]);
        }
        const double span = t[z - 1] - t[a], raw = static_cast<double>(z - a - 1) / span;
        const double whole = std::round(raw);
        return whole > 0 && std::abs(static_cast<double>(z - a - 1) / whole - span) <= dat->unit ? whole : raw;
    };
    std::vector<std::pair<double, long>> table;
    long a = 0;
    for (long i = 2; i < n; ++i) {
        const double step = (t[i - 1] - t[a]) / static_cast<double>(i - 1 - a);
        const double d = t[i] - t[i - 1];
        if (std::abs(d - step) > std::max(tol, 0.05 * step)) {
            table.push_back({rateOf(a, i), i});
            a = i;
            ++i;   // a run has two samples at least before its step is known
        }
    }
    table.push_back({rateOf(a, n), n});
    return table;
}

}  // namespace

int ComtradeReader::rateCount(const RecordPaths& paths) {
    Comtrade comtrade(paths.cfg, paths.dat);
    comtrade.read_cfg();
    if (comtrade.getNumRates() > 0 || paths.dat.empty()) return std::max(1, comtrade.getNumRates());
    const DatImage dat(comtrade, paths.dat);
    return static_cast<int>(rateTable(comtrade, &dat, paths.cfg).size());
}

std::vector<std::string> ComtradeReader::cfgWarnings(const std::string& cfg) {
    Comtrade comtrade(cfg);
    comtrade.read_cfg();
    return comtrade.getWarnings();
}

bool ComtradeReader::hasOneRate(const std::string& cfg) {
    Comtrade comtrade(cfg);
    comtrade.read_cfg();
    return comtrade.getNumRates() == 1;
}

RecordPaths ComtradeReader::splitRate(const RecordPaths& paths, int part, const std::string& out_stem) {
    Comtrade comtrade(paths.cfg, paths.dat);
    comtrade.read_cfg();
    const DatImage dat(comtrade, paths.dat);
    const auto rates = rateTable(comtrade, &dat, paths.cfg);
    if (part < 1 || part > static_cast<int>(rates.size()))
        throw std::runtime_error(paths.cfg + ": no sampling rate " + std::to_string(part));
    const int A = comtrade.getAnalogChannelCount(), D = comtrade.getDigitalChannelCount();
    // the part's samples, counted from 0: [first, end)
    const long first = part == 1 ? 0 : rates[part - 2].second;
    const long end = rates[part - 1].second;
    if (end <= first) throw std::runtime_error(paths.cfg + ": sampling rate " + std::to_string(part) + " has no samples");
    if (dat.count() < end)
        throw std::runtime_error(paths.dat + ": " + std::to_string(dat.count()) + " samples, the .cfg counts "
                                 + std::to_string(end));
    // When the part starts: by its stamp, the recorder's word for the time
    // the rate changed; without stamps, one period of the rate before it
    // after that rate's last sample.
    double start = 0.0;
    for (int k = 1; k < part; ++k) {
        const long a = k == 1 ? 0 : rates[k - 2].second, z = rates[k - 1].second;
        start += static_cast<double>(z - a) / rates[k - 1].first;
    }
    const double s0 = dat.stamp(0), sf = dat.stamp(first);
    if (part > 1 && std::isfinite(s0) && std::isfinite(sf) && sf >= s0) start = sf - s0;

    RecordPaths out;
    out.stem = out_stem;
    out.dat = out_stem + ".dat";
    {
        std::ofstream o(out.dat, std::ios::binary);
        if (!o.is_open()) throw std::runtime_error("cannot write " + out.dat);
        if (dat.ft == 1)
            for (long i = first; i < end; ++i) o << dat.ascii[i];
        else
            o.write(dat.binary.data() + first * dat.bytes, (end - first) * dat.bytes);
    }

    // The .cfg: its lines as they are, but for the rates and the first
    // sample's time.
    const std::vector<std::string> lines = linesOf(paths.cfg);
    const std::size_t nrates_line = 2 + static_cast<std::size_t>(A + D) + 1;
    const std::size_t date_line = nrates_line + 1 + static_cast<std::size_t>(std::max(comtrade.getNumRates(), 1));
    if (lines.size() <= date_line) throw std::runtime_error(paths.cfg + ": cut short");
    const std::string eol = lines[nrates_line].size() >= 2 && lines[nrates_line][lines[nrates_line].size() - 2] == '\r'
                                ? "\r\n" : "\n";
    std::string date = lines[date_line];
    while (!date.empty() && (date.back() == '\n' || date.back() == '\r')) date.pop_back();
    char rate[64];
    std::snprintf(rate, sizeof rate, "%.10g,%ld", rates[part - 1].first, end - first);
    out.cfg = out_stem + ".cfg";
    std::ofstream o(out.cfg, std::ios::binary);
    if (!o.is_open()) throw std::runtime_error("cannot write " + out.cfg);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i == nrates_line) o << "1" << eol << rate << eol;
        else if (i > nrates_line && i < date_line) continue;
        else if (i == date_line) o << shiftDate(date, comtrade.getRevisionYear(), start) << eol;
        else o << lines[i];
    }
    return out;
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

    // What was found off the standard and read anyway; and the .dat
    // against the samples the .cfg counts
    std::vector<std::string> warnings = comtrade.getWarnings();
    long samples = comtrade.getEndSample();
    if (!paths.dat.empty() && fs::exists(paths.dat)) {
        long have = 0;
        if (comtrade.getFileType() == 1) {
            std::ifstream in(paths.dat, std::ios::binary);
            std::string l;
            // 0x1A, after the last line, ends the file (1999, 6.3)
            while (std::getline(in, l) && (l.empty() || l[0] != '\x1a'))
                if (l.find_first_not_of(" \t\r") != std::string::npos) ++have;
        } else {
            const long bytes = 8 + comtrade.getAnalogChannelCount() * (comtrade.getFileType() == 0 ? 2 : 4)
                               + 2 * ((comtrade.getDigitalChannelCount() + 15) / 16);
            std::error_code ec;
            const auto size = fs::file_size(paths.dat, ec);
            have = ec ? samples : static_cast<long>(size / static_cast<std::uintmax_t>(bytes));
            if (!ec && size % static_cast<std::uintmax_t>(bytes) != 0)
                warnings.push_back("the .dat's size is not a whole number of samples of " + std::to_string(bytes)
                                   + " bytes: the .cfg's channels or type may not be the .dat's");
        }
        if (have < samples) {
            warnings.push_back("the .dat holds " + std::to_string(have) + " samples, the .cfg counts "
                               + std::to_string(samples) + ": read " + std::to_string(have));
            samples = have;
        }
    } else if (!paths.dat.empty()) {
        warnings.push_back("no " + paths.dat);
    } else {
        warnings.push_back("no .dat beside " + paths.cfg + ": the record has no samples");
        samples = 0;
    }
    if (!paths.parts.empty())
        warnings.push_back("the samples are in " + std::to_string(paths.parts.size()) + " parts, "
                           + fs::path(paths.parts.front()).filename().string() + " to "
                           + fs::path(paths.parts.back()).filename().string() + ": read joined");

    const double rate = comtrade.getSampleRate();
    Json time = Json::object();
    if (comtrade.getNumRates() == 0) {
        // no rate: the .dat's stamps give the times (`open` reads the rate
        // they show)
        time.put("type", "stamps");
        time.put("samples", comtrade.getEndSample());
        time.put("unit", "s");
    } else if (comtrade.getNumRates() == 1) {
        time.put("type", "uniform");
        time.put("start", 0.0);
        time.put("step", rate > 0 ? 1.0 / rate : 0.0);
        time.put("samples", static_cast<double>(samples));
        time.put("unit", "s");
    } else {
        // `open` makes a record of each rate; read as one, it says them
        time.put("type", "multirate");
        time.put("nrates", comtrade.getNumRates());
        Json segments = Json::array();
        long from = 0;
        for (const auto& [r, last] : comtrade.getRates()) {
            Json seg = Json::object();
            seg.put("start_sample", static_cast<double>(from));
            seg.put("rate", r);
            seg.put("samples", static_cast<double>(last - from));
            segments.push(seg);
            from = last;
        }
        time.put("segments", segments);
        time.put("samples", comtrade.getEndSample());
        time.put("unit", "s");
    }

    Json source = Json::object();
    source.put("format", "comtrade");
    source.put("revision", comtrade.getRevisionYear());
    source.put("cfg", paths.cfg);
    source.put("dat", paths.dat);
    // the optional files beside it: the header (free text) and the
    // information file (sections of key=value, public and the maker's)
    if (const std::string h = findSibling(paths.stem, ".hdr"); !h.empty()) source.put("hdr", fs::absolute(h).string());
    if (const std::string i = findSibling(paths.stem, ".inf"); !i.empty()) source.put("inf", fs::absolute(i).string());
    if (!warnings.empty()) {
        Json w = Json::array();
        for (const std::string& x : warnings) w.push(x);
        source.put("warnings", w);
    }

    Json timestamps = Json::object();
    const std::string rev = comtrade.getRevisionYear();
    timestamps.put("first_sample", normalizeDate(comtrade.get_Time1(), rev));
    timestamps.put("trigger", normalizeDate(comtrade.get_TimeTrigger(), rev));
    // as the cfg wrote them
    timestamps.put("first_sample_cfg", comtrade.get_Time1());
    timestamps.put("trigger_cfg", comtrade.get_TimeTrigger());
    // 2013: the stamps' offset from UTC (time_code), the place's
    // (local_code), the clock's quality (tmq_code) and a leap second
    if (rev == "2013") {
        timestamps.put("time_code", comtrade.getTimeCode());
        timestamps.put("local_code", comtrade.getLocalCode());
        timestamps.put("tmq_code", comtrade.getTmqCode());
        timestamps.put("leapsec", comtrade.getLeapSec());
        bool ok = false;
        const double off = civil::utcOffset(comtrade.getTimeCode(), ok);
        if (ok) timestamps.put("utc_offset", off);
    }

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
    meta.put("samples", static_cast<double>(samples));
    meta.put("duration", samples > 1 && rate > 0 ? static_cast<double>(samples - 1) / rate : 0.0);
    meta.put("time", time);
    meta.put("timestamps", timestamps);
    meta.put("alignment", alignment);
    meta.put("roles", Json::object());
    meta.put("analog", analog);
    meta.put("digital", digital);
    return meta;
}

}  // namespace io
