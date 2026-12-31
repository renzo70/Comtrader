#include "io/PcapReader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>

#include "io/Import.hpp"
#include "io/ProcessBus.hpp"

namespace io {

namespace {

using u8 = unsigned char;

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

using bus::Block;
using bus::Leaf;
using bus::Message;
using bus::Stream;
using bus::hex4;

// ---- Sampled Values ----------------------------------------------------------------

const char* const PHS_NAMES[8] = {"IA", "IB", "IC", "IN", "VA", "VB", "VC", "VN"};
const char* const PHS_UNITS[8] = {"A", "A", "A", "A", "V", "V", "V", "V"};
const double PHS_SCALE[8] = {1e-3, 1e-3, 1e-3, 1e-3, 1e-2, 1e-2, 1e-2, 1e-2};  // 61869-9, tables 904 and 906

// The standard rates (61869-9, table 902; the 9-2LE guideline's)
double snapRate(double r) {
    static const double known[] = {4000, 4800, 5760, 12800, 14400, 15360, 96000};
    for (double k : known)
        if (std::abs(r - k) <= 0.01 * k) return k;
    return std::round(r);
}

ImportRecord svRecord(Stream& s, const std::string& path, const std::string& name) {
    const std::size_t m = s.cnt.size();
    if (m < 2) throw std::runtime_error(path + ": stream " + s.svid + " has " + std::to_string(m) + " sample: no rate");
    std::vector<std::string> warnings, notes;

    // the rate: smpRate, else where smpCnt wraps, else the capture's times
    double rate = 0;
    std::string rate_from;
    if (!s.smprates.empty()) {
        rate = std::max_element(s.smprates.begin(), s.smprates.end(),
                                [](auto& a, auto& b) { return a.second < b.second; })->first;
        rate_from = "smpRate";
    } else {
        int top = 0;
        bool wraps = false;
        for (std::size_t i = 0; i < m; ++i) {
            top = std::max(top, s.cnt[i]);
            if (i > 0 && s.cnt[i] < s.cnt[i - 1] - 1000) wraps = true;
        }
        if (wraps) {
            rate = top == 65535 ? 96000 : top + 1;
            rate_from = "smpCnt's wrap";
        } else {
            const double span = s.cap.back() - s.cap.front();
            if (!(span > 0)) throw std::runtime_error(path + ": stream " + s.svid + ": no rate (no smpRate, no wrap, no time)");
            rate = snapRate((s.cnt.back() - s.cnt.front()) / span);
            rate_from = "the capture's times";
        }
    }

    // each ASDU's sample, counted from the first: smpCnt's steps, and the
    // capture's time for the whole seconds a step may hide
    std::vector<long long> idx(m, 0);
    std::size_t ref = 0;
    long long top = 0;
    long duplicate = 0, late = 0;
    for (std::size_t i = 1; i < m; ++i) {
        const int a = s.cnt[ref], c = s.cnt[i];
        long long d;
        if (c >= a) d = c - a;
        else d = (rate <= 65536 ? static_cast<long long>(rate) : (a >= 30464 ? 65536 : 30464)) - a + c;
        const double dt = s.cap[i] - s.cap[ref];
        d += std::llround((dt * rate - static_cast<double>(d)) / rate) * static_cast<long long>(rate);
        idx[i] = idx[ref] + d;
        if (d > 0) {
            ref = i;
            top = std::max(top, idx[i]);
        } else if (d == 0) {
            ++duplicate;
        } else {
            ++late;
        }
    }
    const long long n = top + 1;
    if (n > 20 * static_cast<long long>(m) + static_cast<long long>(rate))
        throw std::runtime_error(path + ": stream " + s.svid + ": its smpCnt gives " + std::to_string(n) + " samples for the "
                                 + std::to_string(m) + " in the capture");

    const std::size_t K = s.values;
    const bool phs = K == 8;
    // the quality's 32 bits: bit 0 first (61850-9-2 Amd 1) or last (9-2LE)
    uint32_t low = 0, high = 0;
    for (uint32_t q : s.q) {
        low |= q & 0x00001FFFu;
        high |= q & 0xFFF80000u;
    }
    const bool msb = high != 0 && low == 0;
    auto bit = [&](uint32_t q, int k) { return msb ? (q >> (31 - k)) & 1u : (q >> k) & 1u; };

    std::vector<std::vector<double>> v(K, std::vector<double>(static_cast<std::size_t>(n),
                                                              std::numeric_limits<double>::quiet_NaN()));
    enum { QUEST, TEST, SUBST, FLAGS };
    std::vector<std::vector<unsigned char>> flag(K * FLAGS);
    std::vector<long> invalid(K, 0);
    std::vector<unsigned char> seen(static_cast<std::size_t>(n), 0);
    long received = 0;
    for (std::size_t i = 0; i < m; ++i) {
        if (idx[i] < 0 || seen[static_cast<std::size_t>(idx[i])]) continue;
        const std::size_t at = static_cast<std::size_t>(idx[i]);
        seen[at] = 1;
        ++received;
        for (std::size_t k = 0; k < K; ++k) {
            const uint32_t q = s.q[i * K + k];
            const bool b0 = bit(q, 0), b1 = bit(q, 1);
            if (!b0 && b1) {
                ++invalid[k];
                continue;
            }
            v[k][at] = s.val[i * K + k] * (phs ? PHS_SCALE[k] : 1.0);
            const bool f[FLAGS] = {b0 && b1, bit(q, 11) != 0, bit(q, 10) != 0};
            for (int j = 0; j < FLAGS; ++j)
                if (f[j]) {
                    auto& fl = flag[k * FLAGS + j];
                    if (fl.empty()) fl.assign(static_cast<std::size_t>(n), 0);
                    fl[at] = 1;
                }
        }
    }
    const long lost = static_cast<long>(n) - received;

    // the hour of the first sample
    const int cnt0 = s.cnt[0];
    bool synced = false;
    for (int x : s.synch) synced = synced || x != 0;
    double first = s.cap[0];
    if (s.synch[0] != 0) {
        double pos = cnt0;
        if (rate > 65536 && cnt0 < 30464) {  // 96 kHz: the counter's first or second pass in the second
            const double frac = s.cap[0] - std::floor(s.cap[0]);
            if (std::abs(frac - (cnt0 + 65536) / rate) < std::abs(frac - cnt0 / rate)) pos += 65536;
        }
        const double second = std::round(s.cap[0] - pos / rate);
        first = second + pos / rate;
    } else {
        warnings.push_back("stream " + s.svid + " is not synchronized (smpSynch 0): its hour is the capture's, "
                           "its samples' times are smpCnt's");
    }

    // the latency: a frame's arrival less its oldest sample's time
    Json latency = Json::object();
    if (s.synch[0] != 0) {
        double lo = 1e9, hi = -1e9, sum = 0;
        long cnt = 0;
        for (std::size_t i = 0; i < m; ++i) {
            if (!s.first_in_frame[i] || idx[i] < 0) continue;
            const double l = s.cap[i] - (first + static_cast<double>(idx[i]) / rate);
            lo = std::min(lo, l);
            hi = std::max(hi, l);
            sum += l;
            ++cnt;
        }
        if (cnt > 0) {
            latency.put("min_ms", lo * 1e3);
            latency.put("mean_ms", sum / static_cast<double>(cnt) * 1e3);
            latency.put("max_ms", hi * 1e3);
        }
    }

    ImportRecord r;
    r.record = name;
    r.format = "pcap";
    r.file = path;
    r.device = s.svid;
    r.sample_rate = rate;
    r.start = 0.0;
    r.first_sample = comtradeStamp(first);
    Json skipped = Json::array();
    for (std::size_t k = 0; k < K; ++k) {
        const std::string ch = phs ? PHS_NAMES[k] : "S" + std::to_string(k + 1);
        if (invalid[k] == received) {
            skipped.push(ch + " (invalid in every sample)");
            continue;
        }
        r.analog.push_back({ch, phs ? PHS_UNITS[k] : "", std::move(v[k])});
        static const char* const fname[FLAGS] = {"questionable", "test", "substituted"};
        for (int j = 0; j < FLAGS; ++j)
            if (!flag[k * FLAGS + j].empty()) {
                ImportDigital d;
                d.name = ch + ".q." + fname[j];
                d.states = std::move(flag[k * FLAGS + j]);
                r.digital.push_back(std::move(d));
            }
    }
    if (r.analog.empty()) throw std::runtime_error(path + ": stream " + s.svid + ": no valid value in it");
    if (!phs)
        warnings.push_back("stream " + s.svid + " has " + std::to_string(K) + " values a sample, not the 8 of "
                           "PhsMeas1 (IEC 61869-9): read as counts, S1 to S" + std::to_string(K));
    if (lost > 0)
        warnings.push_back("stream " + s.svid + ": " + std::to_string(lost) + " of " + std::to_string(n)
                           + " samples lost (NaN)");
    if (s.confrev_changed) warnings.push_back("stream " + s.svid + ": its confRev changes in the capture");
    if (s.mismatched > 0)
        warnings.push_back("stream " + s.svid + ": " + std::to_string(s.mismatched)
                           + " ASDUs of another size passed over");

    int per_frame = 1;
    long most = 0;
    for (auto& [k, c] : s.asdus_per_frame)
        if (c > most) { most = c; per_frame = k; }
    Json sv = Json::object();
    sv.put("svID", s.svid);
    sv.put("APPID", hex4(s.appid));
    sv.put("source_mac", s.mac);
    if (!s.datset.empty()) sv.put("datSet", s.datset);
    sv.put("confRev", static_cast<double>(s.confrev));
    sv.put("smpRate", rate);
    sv.put("rate_from", rate_from);
    if (phs) {
        char variant[64];
        std::snprintf(variant, sizeof variant, "F%.0fS%dI4U4", rate, per_frame);
        sv.put("variant", std::string(variant));
    }
    sv.put("asdus_per_frame", static_cast<double>(per_frame));
    sv.put("frames", static_cast<double>(s.frames));
    sv.put("samples", static_cast<double>(n));
    sv.put("lost", static_cast<double>(lost));
    sv.put("duplicate", static_cast<double>(duplicate));
    sv.put("out_of_order", static_cast<double>(late));
    sv.put("quality_bits", msb ? "bit 0 first (IEC 61850-9-2 Amd 1)" : "bit 0 last (9-2LE)");
    Json inv = Json::object();
    for (std::size_t k = 0; k < K; ++k)
        if (invalid[k] > 0) inv.put(phs ? PHS_NAMES[k] : "S" + std::to_string(k + 1), static_cast<double>(invalid[k]));
    sv.put("invalid", inv);
    // smpSynch as it goes: its value at the first sample, and each change
    Json synch = Json::array();
    int last = -1;
    for (std::size_t i = 0; i < m; ++i) {
        if (idx[i] < 0 || s.synch[i] == last) continue;
        last = s.synch[i];
        Json p = Json::array();
        p.push(static_cast<double>(idx[i]) / rate);
        p.push(static_cast<double>(last));
        synch.push(p);
    }
    sv.put("smpSynch", synch);
    sv.put("synchronized", synced);
    if (!latency.objectItems().empty()) sv.put("latency", latency);
    r.more.put("sv", sv);

    Json warn = Json::array();
    for (const std::string& w : warnings) warn.push(w);
    r.source.put("warnings", warn);
    r.source.put("skipped", skipped);
    return r;
}

// ---- GOOSE ---------------------------------------------------------------------

const char* typeName(unsigned tag) {
    switch (tag) {
        case 0x84: return "bit-string";
        case 0x85: return "integer";
        case 0x86: return "unsigned";
        case 0x87: return "float";
        case 0x89: return "octet-string";
        case 0x8A: return "visible-string";
        case 0x8C: return "binary-time";
        case 0x91: return "utc-time";
        default: return "other";
    }
}

std::string channelSafe(std::string s) {
    for (char& c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')) c = '_';
    return s;
}

ImportRecord gooseRecord(std::vector<Block>& blocks, const std::string& path, const std::string& name) {
    std::vector<std::string> warnings;
    Json skipped = Json::array();
    double start = std::numeric_limits<double>::max(), end = std::numeric_limits<double>::lowest();
    for (const Block& b : blocks)
        for (const Message& m : b.msgs) {
            start = std::min(start, m.arrival);
            end = std::max(end, m.arrival);
        }
    // the record starts at the first message's arrival, to the microsecond
    const double t0 = std::floor(start * 1e6 + 0.5) / 1e6;

    ImportRecord r;
    r.record = name;
    r.format = "pcap";
    r.file = path;
    r.device = "GOOSE";
    r.sample_rate = 1000.0;  // the record's span on a grid; the changes are off it
    r.start = 0.0;
    r.first_sample = comtradeStamp(t0);
    r.samples = static_cast<std::size_t>(std::floor((end - t0) * 1000.0)) + 1;
    Json goose = Json::array();
    for (Block& b : blocks) {
        const std::string id = channelSafe(b.goid.empty() ? b.gocb : b.goid);
        const std::vector<Leaf>& shape = b.msgs.front().data;
        std::vector<ImportDigital> chans;
        std::vector<std::size_t> which;
        for (std::size_t k = 0; k < shape.size(); ++k) {
            if (shape[k].tag != 0x83) {
                skipped.push(id + "." + shape[k].path + " (" + typeName(shape[k].tag) + ")");
                continue;
            }
            ImportDigital d;
            d.name = id + "." + shape[k].path;
            d.by_change = true;
            d.initial = shape[k].value;
            chans.push_back(std::move(d));
            which.push_back(k);
        }
        long changes = 0, lapses = 0, odd = 0, unsynced = 0;
        bool simulation = false;
        double lat_lo = 1e9, lat_hi = -1e9, lat_sum = 0;
        long lat_n = 0;
        for (std::size_t i = 0; i < b.msgs.size(); ++i) {
            const Message& m = b.msgs[i];
            simulation = simulation || m.simulation;
            if (i > 0) {
                const Message& p = b.msgs[i - 1];
                // the subscriber's tolerance: twice the time allowed to live (8-1)
                if (p.tal > 0 && m.arrival - p.arrival > 2.0 * p.tal / 1000.0) ++lapses;
            }
            if (m.data.size() != shape.size()) {
                ++odd;
                continue;
            }
            if (i == 0 || m.st == b.msgs[i - 1].st) continue;  // a retransmission: no change
            ++changes;
            const bool use_t = m.t > 0 && m.t_synced;
            if (!use_t) ++unsynced;
            const double when = (use_t ? m.t : m.arrival) - t0;
            if (use_t) {
                const double l = m.arrival - m.t;
                lat_lo = std::min(lat_lo, l);
                lat_hi = std::max(lat_hi, l);
                lat_sum += l;
                ++lat_n;
            }
            for (std::size_t c = 0; c < chans.size(); ++c) chans[c].changes.emplace_back(when, m.data[which[c]].value);
        }
        for (ImportDigital& d : chans) r.digital.push_back(std::move(d));

        Json g = Json::object();
        g.put("gocbRef", b.gocb);
        if (!b.goid.empty()) g.put("goID", b.goid);
        if (!b.datset.empty()) g.put("datSet", b.datset);
        g.put("APPID", hex4(b.appid));
        g.put("source_mac", b.mac);
        g.put("confRev", static_cast<double>(b.confrev));
        g.put("members", static_cast<double>(shape.size()));
        g.put("booleans", static_cast<double>(which.size()));
        g.put("messages", static_cast<double>(b.msgs.size()));
        g.put("state_changes", static_cast<double>(changes));
        g.put("timeAllowedtoLive_ms", static_cast<double>(b.msgs.back().tal));
        g.put("lapses", static_cast<double>(lapses));
        g.put("simulation", simulation);
        if (lat_n > 0) {
            Json lat = Json::object();
            lat.put("min_ms", lat_lo * 1e3);
            lat.put("mean_ms", lat_sum / static_cast<double>(lat_n) * 1e3);
            lat.put("max_ms", lat_hi * 1e3);
            g.put("latency", lat);
        }
        goose.push(g);
        if (lapses > 0)
            warnings.push_back("GOOSE " + id + ": " + std::to_string(lapses)
                               + " times more than twice its time allowed to live without a message");
        if (simulation) warnings.push_back("GOOSE " + id + " is simulated (its simulation flag is set)");
        if (unsynced > 0)
            warnings.push_back("GOOSE " + id + ": " + std::to_string(unsynced)
                               + " changes with no synchronized time: placed at their arrival");
        if (odd > 0)
            warnings.push_back("GOOSE " + id + ": " + std::to_string(odd)
                               + " messages of another data set passed over");
    }
    if (r.digital.empty()) throw std::runtime_error(path + ": its GOOSE carry no boolean");
    r.more.put("goose", goose);
    Json warn = Json::array();
    for (const std::string& w : warnings) warn.push(w);
    r.source.put("warnings", warn);
    r.source.put("skipped", skipped);
    return r;
}

}  // namespace

bool PcapReader::matches(const std::string& path) {
    const std::string ext = lower(fs::path(path).extension().string());
    return ext == ".pcap" || ext == ".pcapng";
}

std::vector<PcapReader::Part> PcapReader::import(const std::string& path, const std::string& alias,
                                                 const std::function<fs::path(const std::string&)>& dir, int only) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw std::runtime_error("cannot read " + path);
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    // the frames, and what they say (io/ProcessBus): here the capture is whole
    bus::Frames frames(path);
    bus::Decoder said;
    frames.take(reinterpret_cast<const unsigned char*>(data.data()), data.size(), true, [&](const bus::Frame& fr) { said.frame(fr); });
    const bus::Count& count = frames.count;
    const long sv_frames = said.sv_frames, goose_frames = said.goose_frames, other = said.other;
    std::vector<Stream>& streams = said.streams;
    std::vector<Block>& blocks = said.blocks;
    if (streams.empty() && blocks.empty())
        throw std::runtime_error(path + ": no Sampled Values or GOOSE in its " + std::to_string(count.frames) + " frames");

    std::vector<std::string> general;
    if (count.cut) general.push_back("the capture is cut short: read up to its last whole frame");
    if (count.untimed > 0) general.push_back(std::to_string(count.untimed) + " frames with no time passed over");

    std::vector<Part> parts;
    const std::size_t total = streams.size() + (blocks.empty() ? 0 : 1);
    if (only > static_cast<int>(total))
        throw std::runtime_error(path + ": no record " + std::to_string(only) + " (it has " + std::to_string(total) + ")");
    for (std::size_t k = 0; k < total; ++k) {
        if (only > 0 && static_cast<int>(k) + 1 != only) continue;
        const bool goose = k == streams.size();
        const std::string name = goose ? (streams.empty() ? alias : alias + "~goose")
                                       : (k == 0 ? alias : alias + "~" + std::to_string(k + 1));
        ImportRecord r = goose ? gooseRecord(blocks, path, name) : svRecord(streams[k], path, name);
        Json warn = *r.source.getValue("warnings");
        if (k == 0)
            for (const std::string& w : general) warn.push(w);
        r.source.put("warnings", warn);
        Json cap = Json::object();
        cap.put("frames", static_cast<double>(count.frames));
        cap.put("sv_frames", static_cast<double>(sv_frames));
        cap.put("goose_frames", static_cast<double>(goose_frames));
        cap.put("other_frames", static_cast<double>(other));
        r.source.put("capture", cap);
        const fs::path d = dir(name);
        fs::create_directories(d);
        Json meta = writeStore(std::move(r), d);
        parts.push_back({name, meta});
    }
    return parts;
}

}  // namespace io
