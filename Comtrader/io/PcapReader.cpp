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

std::string hex4(unsigned v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%04X", v & 0xFFFFu);
    return b;
}

uint16_t be16(const u8* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
uint32_t be32(const u8* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

// A number of the capture's own byte order
struct Order {
    bool big = false;
    uint16_t u16(const u8* p) const { return big ? be16(p) : static_cast<uint16_t>(p[1] << 8 | p[0]); }
    uint32_t u32(const u8* p) const {
        return big ? be32(p)
                   : static_cast<uint32_t>(p[3]) << 24 | static_cast<uint32_t>(p[2]) << 16 |
                         static_cast<uint32_t>(p[1]) << 8 | p[0];
    }
};

// ---- the capture's frames -------------------------------------------------

struct Frame {
    double time = 0.0;  // s since 1970
    int link = 1;       // the link type: 1 Ethernet, 113 Linux cooked, 276 its second form
    const u8* p = nullptr;
    std::size_t n = 0;
};

struct Count {
    long frames = 0, untimed = 0, other_links = 0;
    bool cut = false;
};

// Each frame of a .pcap or a .pcapng, in the file's order
template <typename F>
void eachFrame(const std::string& data, const std::string& path, Count& count, F f) {
    const u8* b = reinterpret_cast<const u8*>(data.data());
    const std::size_t size = data.size();
    if (size < 12) throw std::runtime_error(path + ": too short for a capture");
    const uint32_t magic_le = Order{false}.u32(b);
    if (magic_le == 0x0A0D0D0Au) {
        // pcapng: blocks; a section header says the byte order, and each
        // interface its link type and the unit of its stamps
        struct Iface { int link = 1; double unit = 1e-6; double offset = 0.0; };
        std::vector<Iface> ifaces;
        Order o;
        std::size_t at = 0;
        while (at + 12 <= size) {
            const u8* blk = b + at;
            uint32_t type = Order{false}.u32(blk);
            if (type == 0x0A0D0D0Au) {
                const uint32_t bom = Order{false}.u32(blk + 8);
                if (bom == 0x1A2B3C4Du) o.big = false;
                else if (bom == 0x4D3C2B1Au) o.big = true;
                else throw std::runtime_error(path + ": a pcapng section of no byte order it knows");
                ifaces.clear();
            }
            type = o.u32(blk);
            const uint32_t len = o.u32(blk + 4);
            if (len < 12 || len % 4 != 0 || at + len > size) {
                count.cut = true;
                break;
            }
            if (type == 1 && len >= 20) {  // interface description
                Iface ifc;
                ifc.link = o.u16(blk + 8);
                for (std::size_t q = 16; q + 4 <= len - 4;) {
                    const uint16_t code = o.u16(blk + q), olen = o.u16(blk + q + 2);
                    if (code == 0 || q + 4 + olen > len - 4) break;
                    const u8* v = blk + q + 4;
                    if (code == 9 && olen >= 1)  // if_tsresol
                        ifc.unit = (v[0] & 0x80) ? std::ldexp(1.0, -(v[0] & 0x7F)) : std::pow(10.0, -static_cast<int>(v[0]));
                    if (code == 14 && olen >= 8) {  // if_tsoffset, whole seconds
                        uint64_t x = o.big ? (static_cast<uint64_t>(o.u32(v)) << 32 | o.u32(v + 4))
                                           : (static_cast<uint64_t>(o.u32(v + 4)) << 32 | o.u32(v));
                        ifc.offset = static_cast<double>(static_cast<int64_t>(x));
                    }
                    q += 4 + ((olen + 3u) & ~3u);
                }
                ifaces.push_back(ifc);
            } else if ((type == 6 || type == 2) && len >= 32) {  // enhanced (and the old) packet block
                const uint32_t ifn = type == 6 ? o.u32(blk + 8) : o.u16(blk + 8);
                const uint64_t ts = static_cast<uint64_t>(o.u32(blk + 12)) << 32 | o.u32(blk + 16);
                const uint32_t cap = o.u32(blk + 20);
                if (ifn >= ifaces.size() || 28 + cap > len - 4) {
                    count.cut = true;
                    break;
                }
                Frame fr;
                fr.link = ifaces[ifn].link;
                fr.time = static_cast<double>(ts) * ifaces[ifn].unit + ifaces[ifn].offset;
                fr.p = blk + 28;
                fr.n = cap;
                ++count.frames;
                f(fr);
            } else if (type == 3) {  // simple packet block: no time
                ++count.frames;
                ++count.untimed;
            }
            at += len;
        }
        return;
    }
    // pcap: a header of 24 bytes, then a record a frame
    Order o;
    double unit = 1e-6;
    if (magic_le == 0xA1B2C3D4u) o.big = false;
    else if (magic_le == 0xD4C3B2A1u) o.big = true;
    else if (magic_le == 0xA1B23C4Du) { o.big = false; unit = 1e-9; }
    else if (magic_le == 0x4D3CB2A1u) { o.big = true; unit = 1e-9; }
    else throw std::runtime_error(path + ": not a capture (.pcap or .pcapng)");
    if (size < 24) throw std::runtime_error(path + ": too short for a capture");
    const int link = static_cast<int>(o.u32(b + 20) & 0xFFFF);
    std::size_t at = 24;
    while (at + 16 <= size) {
        const uint32_t sec = o.u32(b + at), sub = o.u32(b + at + 4), cap = o.u32(b + at + 8);
        if (at + 16 + cap > size) {
            count.cut = true;
            break;
        }
        Frame fr;
        fr.link = link;
        fr.time = static_cast<double>(sec) + static_cast<double>(sub) * unit;
        fr.p = b + at + 16;
        fr.n = cap;
        ++count.frames;
        f(fr);
        at += 16 + cap;
    }
    if (at != size) count.cut = true;
}

// ---- Ethernet, and the 61850 header -------------------------------------------

struct Payload {
    unsigned ethertype = 0;
    std::string mac;  // the source's
    unsigned appid = 0;
    const u8* apdu = nullptr;
    std::size_t n = 0;
};

std::string macOf(const u8* p) {
    char b[24];
    std::snprintf(b, sizeof b, "%02X:%02X:%02X:%02X:%02X:%02X", p[0], p[1], p[2], p[3], p[4], p[5]);
    return b;
}

// The EtherType past any VLAN tags, and for SV and GOOSE their APPID and APDU
bool payloadOf(const Frame& fr, Payload& out) {
    const u8* p = fr.p;
    std::size_t n = fr.n, at = 0;
    if (fr.link == 1) {
        if (n < 14) return false;
        out.mac = macOf(p + 6);
        at = 12;
    } else if (fr.link == 113) {  // Linux cooked: 16 bytes, the protocol last
        if (n < 16) return false;
        if (be16(p + 4) == 6) out.mac = macOf(p + 6);
        at = 14;
    } else if (fr.link == 276) {  // its second form: the protocol first, 20 bytes
        if (n < 20) return false;
        if (p[11] == 6) out.mac = macOf(p + 12);
        out.ethertype = be16(p);
        at = 20;
        goto tags;
    } else {
        return false;
    }
    out.ethertype = be16(p + at);
    at += 2;
tags:
    while ((out.ethertype == 0x8100 || out.ethertype == 0x88A8) && at + 4 <= n) {
        out.ethertype = be16(p + at + 2);
        at += 4;
    }
    if (out.ethertype != 0x88BA && out.ethertype != 0x88B8) return true;
    if (at + 8 > n) return false;
    out.appid = be16(p + at);
    const std::size_t length = be16(p + at + 2);  // from APPID to the APDU's end
    if (length < 8) return false;
    out.apdu = p + at + 8;
    out.n = std::min(length - 8, n - at - 8);
    return true;
}

// ---- BER --------------------------------------------------------------------

struct Ber {
    const u8* p = nullptr;
    std::size_t n = 0;
};

bool next(Ber& in, unsigned& tag, Ber& value) {
    if (in.n < 2) return false;
    std::size_t i = 0;
    tag = in.p[i++];
    if ((tag & 0x1F) == 0x1F) {
        do {
            if (i >= in.n) return false;
            tag = tag << 8 | in.p[i];
        } while (in.p[i++] & 0x80);
    }
    if (i >= in.n) return false;
    std::size_t len = in.p[i++];
    if (len & 0x80) {
        int k = static_cast<int>(len & 0x7F);
        if (k == 0 || k > 4 || i + static_cast<std::size_t>(k) > in.n) return false;
        len = 0;
        while (k-- > 0) len = len << 8 | in.p[i++];
    }
    if (len > in.n - i) return false;
    value = {in.p + i, len};
    in.p += i + len;
    in.n -= i + len;
    return true;
}

uint64_t unsignedOf(const Ber& v) {
    uint64_t x = 0;
    for (std::size_t i = 0; i < v.n && i < 8; ++i) x = x << 8 | v.p[i];
    return x;
}

int64_t signedOf(const Ber& v) {
    if (v.n == 0) return 0;
    int64_t x = (v.p[0] & 0x80) ? -1 : 0;
    for (std::size_t i = 0; i < v.n && i < 8; ++i) x = static_cast<int64_t>(static_cast<uint64_t>(x) << 8 | v.p[i]);
    return x;
}

std::string textOf(const Ber& v) { return std::string(reinterpret_cast<const char*>(v.p), v.n); }

// ---- Sampled Values ----------------------------------------------------------------

struct Stream {
    std::string svid, mac, datset;
    unsigned appid = 0;
    uint32_t confrev = 0;
    bool confrev_changed = false;
    std::size_t values = 0;  // a sample's values
    long frames = 0, mismatched = 0;
    std::map<int, long> asdus_per_frame, smprates;
    // one entry an ASDU, in the capture's order
    std::vector<int> cnt;
    std::vector<double> cap;
    std::vector<int> synch;
    std::vector<unsigned char> first_in_frame;
    std::vector<int32_t> val;
    std::vector<uint32_t> q;
};

const char* const PHS_NAMES[8] = {"IA", "IB", "IC", "IN", "VA", "VB", "VC", "VN"};
const char* const PHS_UNITS[8] = {"A", "A", "A", "A", "V", "V", "V", "V"};
const double PHS_SCALE[8] = {1e-3, 1e-3, 1e-3, 1e-3, 1e-2, 1e-2, 1e-2, 1e-2};  // 61869-9, tables 904 and 906

void readSv(const Payload& pl, double time, std::vector<Stream>& streams, std::map<std::string, std::size_t>& index) {
    Ber all{pl.apdu, pl.n};
    unsigned tag;
    Ber pdu;
    if (!next(all, tag, pdu) || tag != 0x60) return;
    int asdus_here = 0;
    std::size_t framed = 0;  // the frame's stream
    for (Ber f; next(pdu, tag, f);) {
        if (tag != 0xA2) continue;
        for (Ber a; next(f, tag, a);) {
            if (tag != 0x30) continue;
            std::string svid, datset;
            int cnt = -1, synch = 0, rate = 0;
            uint32_t confrev = 0;
            Ber sample;
            bool has_sample = false;
            for (Ber e; next(a, tag, e);) {
                switch (tag) {
                    case 0x80: svid = textOf(e); break;
                    case 0x81: datset = textOf(e); break;
                    case 0x82: cnt = static_cast<int>(unsignedOf(e)); break;
                    case 0x83: confrev = static_cast<uint32_t>(unsignedOf(e)); break;
                    case 0x85: synch = static_cast<int>(unsignedOf(e)); break;
                    case 0x86: rate = static_cast<int>(unsignedOf(e)); break;
                    case 0x87: sample = e; has_sample = true; break;
                    default: break;
                }
            }
            if (cnt < 0 || !has_sample) continue;
            const std::string key = svid + '\x1f' + hex4(pl.appid) + '\x1f' + pl.mac;
            auto it = index.find(key);
            if (it == index.end()) {
                it = index.emplace(key, streams.size()).first;
                Stream s;
                s.svid = svid;
                s.mac = pl.mac;
                s.appid = pl.appid;
                s.confrev = confrev;
                s.datset = datset;
                s.values = sample.n / 8;
                streams.push_back(std::move(s));
            }
            Stream& s = streams[it->second];
            if (asdus_here == 0) {
                ++s.frames;
                framed = it->second;
            }
            if (confrev != s.confrev) s.confrev_changed = true;
            if (sample.n != s.values * 8 || sample.n % 8 != 0) {
                ++s.mismatched;
                continue;
            }
            if (rate > 0) ++s.smprates[rate];
            s.cnt.push_back(cnt);
            s.cap.push_back(time);
            s.synch.push_back(synch);
            s.first_in_frame.push_back(asdus_here == 0);
            for (std::size_t k = 0; k < s.values; ++k) {
                s.val.push_back(static_cast<int32_t>(be32(sample.p + 8 * k)));
                s.q.push_back(be32(sample.p + 8 * k + 4));
            }
            ++asdus_here;
        }
    }
    if (asdus_here > 0) ++streams[framed].asdus_per_frame[asdus_here];
}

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

struct Leaf {
    std::string path;  // 1, 2, 3.1...
    unsigned tag = 0;
    int value = -1;    // a boolean's
};

void leaves(Ber data, const std::string& prefix, std::vector<Leaf>& out) {
    int k = 0;
    unsigned tag;
    for (Ber e; next(data, tag, e);) {
        const std::string p = prefix + std::to_string(++k);
        if (tag == 0xA1 || tag == 0xA2) {  // array, structure
            leaves(e, p + ".", out);
            continue;
        }
        Leaf l;
        l.path = p;
        l.tag = tag;
        if (tag == 0x83) l.value = e.n > 0 && e.p[0] != 0;
        out.push_back(l);
    }
}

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

struct Message {
    double arrival = 0, t = 0;
    bool t_synced = true;
    uint32_t st = 0, sq = 0, tal = 0;
    bool simulation = false;
    std::vector<Leaf> data;
};

struct Block {
    std::string gocb, goid, datset, mac;
    unsigned appid = 0;
    uint32_t confrev = 0;
    std::vector<Message> msgs;
};

void readGoose(const Payload& pl, double time, std::vector<Block>& blocks, std::map<std::string, std::size_t>& index) {
    Ber all{pl.apdu, pl.n};
    unsigned tag;
    Ber pdu;
    if (!next(all, tag, pdu) || tag != 0x61) return;
    Message msg;
    msg.arrival = time;
    std::string gocb, goid, datset;
    uint32_t confrev = 0;
    for (Ber e; next(pdu, tag, e);) {
        switch (tag) {
            case 0x80: gocb = textOf(e); break;
            case 0x81: msg.tal = static_cast<uint32_t>(unsignedOf(e)); break;
            case 0x82: datset = textOf(e); break;
            case 0x83: goid = textOf(e); break;
            case 0x84:
                if (e.n == 8) {  // UtcTime: seconds, a fraction in 24 bits, its quality
                    const double sec = be32(e.p);
                    const double frac = (static_cast<uint32_t>(e.p[4]) << 16 | e.p[5] << 8 | e.p[6]) / 16777216.0;
                    msg.t = sec + frac;
                    msg.t_synced = (e.p[7] & 0x20) == 0;  // clock not synchronized
                }
                break;
            case 0x85: msg.st = static_cast<uint32_t>(unsignedOf(e)); break;
            case 0x86: msg.sq = static_cast<uint32_t>(unsignedOf(e)); break;
            case 0x87: msg.simulation = e.n > 0 && e.p[0] != 0; break;
            case 0x88: confrev = static_cast<uint32_t>(unsignedOf(e)); break;
            case 0xAB: leaves(e, "", msg.data); break;
            default: break;
        }
    }
    if (gocb.empty()) return;
    const std::string key = gocb + '\x1f' + hex4(pl.appid) + '\x1f' + pl.mac;
    auto it = index.find(key);
    if (it == index.end()) {
        it = index.emplace(key, blocks.size()).first;
        Block b;
        b.gocb = gocb;
        b.goid = goid;
        b.datset = datset;
        b.mac = pl.mac;
        b.appid = pl.appid;
        b.confrev = confrev;
        blocks.push_back(std::move(b));
    }
    blocks[it->second].msgs.push_back(std::move(msg));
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

    Count count;
    long sv_frames = 0, goose_frames = 0, other = 0;
    std::vector<Stream> streams;
    std::vector<Block> blocks;
    std::map<std::string, std::size_t> sv_index, goose_index;
    eachFrame(data, path, count, [&](const Frame& fr) {
        Payload pl;
        if (!payloadOf(fr, pl)) {
            ++other;
            return;
        }
        if (pl.ethertype == 0x88BA) {
            ++sv_frames;
            readSv(pl, fr.time, streams, sv_index);
        } else if (pl.ethertype == 0x88B8) {
            ++goose_frames;
            readGoose(pl, fr.time, blocks, goose_index);
        } else {
            ++other;
        }
    });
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
