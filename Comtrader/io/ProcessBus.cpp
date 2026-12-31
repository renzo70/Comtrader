#include "io/ProcessBus.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace io::bus {

std::string nameOf(const Block& b) {
    std::string s = b.goid.empty() ? b.gocb : b.goid;
    for (char& c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')) c = '_';
    return s;
}

std::string hex4(unsigned v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%04X", v & 0xFFFFu);
    return b;
}

const char* const PHS_NAMES[8] = {"IA", "IB", "IC", "IN", "VA", "VB", "VC", "VN"};
const char* const PHS_UNITS[8] = {"A", "A", "A", "A", "V", "V", "V", "V"};
const double PHS_SCALE[8] = {1e-3, 1e-3, 1e-3, 1e-3, 1e-2, 1e-2, 1e-2, 1e-2};  // 61869-9, tables 904 and 906

double rateOfWrap(int top) { return top == 65535 ? 96000 : top + 1; }

double snapRate(double r) {
    static const double known[] = {4000, 4800, 5760, 12800, 14400, 15360, 96000};
    for (double k : known)
        if (std::abs(r - k) <= 0.01 * k) return k;
    return std::round(r);
}

long long samplesBetween(int a, int c, double rate, double seconds) {
    long long d;
    if (c >= a) d = c - a;
    else d = (rate <= 65536 ? static_cast<long long>(rate) : (a >= 30464 ? 65536 : 30464)) - a + c;
    d += std::llround((seconds * rate - static_cast<double>(d)) / rate) * static_cast<long long>(rate);
    return d;
}

double hourOf(int cnt, double cap, double rate) {
    double pos = cnt;
    if (rate > 65536 && cnt < 30464) {  // 96 kHz: the counter's first or second pass in the second
        const double frac = cap - std::floor(cap);
        if (std::abs(frac - (cnt + 65536) / rate) < std::abs(frac - cnt / rate)) pos += 65536;
    }
    const double second = std::round(cap - pos / rate);
    return second + pos / rate;
}

namespace {

using u8 = unsigned char;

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

// ---- GOOSE ---------------------------------------------------------------------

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

}  // namespace

// ---- the capture's frames -------------------------------------------------

Frames::Frames(std::string name) : name_(std::move(name)) {}

std::size_t Frames::take(const u8* b, std::size_t size, bool last, const std::function<void(const Frame&)>& f) {
    if (stopped_) return size;
    std::size_t at = 0;
    if (kind_ == 0) {
        if (size < 12) {
            if (last) throw std::runtime_error(name_ + ": too short for a capture");
            return 0;
        }
        const uint32_t magic_le = Order{false}.u32(b);
        if (magic_le == 0x0A0D0D0Au) {
            kind_ = 2;
        } else {
            // pcap: a header of 24 bytes, then a record a frame
            if (magic_le == 0xA1B2C3D4u) big_ = false;
            else if (magic_le == 0xD4C3B2A1u) big_ = true;
            else if (magic_le == 0xA1B23C4Du) { big_ = false; unit_ = 1e-9; }
            else if (magic_le == 0x4D3CB2A1u) { big_ = true; unit_ = 1e-9; }
            else throw std::runtime_error(name_ + ": not a capture (.pcap or .pcapng)");
            if (size < 24) {
                if (last) throw std::runtime_error(name_ + ": too short for a capture");
                unit_ = 1e-6;
                return 0;
            }
            link_ = static_cast<int>(Order{big_}.u32(b + 20) & 0xFFFF);
            kind_ = 1;
            at = 24;
        }
    }
    Order o{big_};
    if (kind_ == 2) {
        // pcapng: blocks; a section header says the byte order, and each
        // interface its link type and the unit of its stamps
        while (at + 12 <= size) {
            const u8* blk = b + at;
            uint32_t type = Order{false}.u32(blk);
            if (type == 0x0A0D0D0Au) {
                const uint32_t bom = Order{false}.u32(blk + 8);
                if (bom == 0x1A2B3C4Du) o.big = false;
                else if (bom == 0x4D3C2B1Au) o.big = true;
                else throw std::runtime_error(name_ + ": a pcapng section of no byte order it knows");
            }
            type = o.u32(blk);
            const uint32_t len = o.u32(blk + 4);
            if (len < 12 || len % 4 != 0) {
                count.cut = stopped_ = true;
                return size;
            }
            if (at + len > size) {  // (the block has not all come)
                if (last) count.cut = true;
                break;
            }
            if (type == 0x0A0D0D0Au) {
                big_ = o.big;
                ifaces_.clear();
            } else if (type == 1 && len >= 20) {  // interface description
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
                ifaces_.push_back(ifc);
            } else if ((type == 6 || type == 2) && len >= 32) {  // enhanced (and the old) packet block
                const uint32_t ifn = type == 6 ? o.u32(blk + 8) : o.u16(blk + 8);
                const uint64_t ts = static_cast<uint64_t>(o.u32(blk + 12)) << 32 | o.u32(blk + 16);
                const uint32_t cap = o.u32(blk + 20);
                if (ifn >= ifaces_.size() || 28 + cap > len - 4) {
                    count.cut = stopped_ = true;
                    return size;
                }
                Frame fr;
                fr.link = ifaces_[ifn].link;
                fr.time = static_cast<double>(ts) * ifaces_[ifn].unit + ifaces_[ifn].offset;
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
        return at;
    }
    while (at + 16 <= size) {
        const uint32_t sec = o.u32(b + at), sub = o.u32(b + at + 4), cap = o.u32(b + at + 8);
        if (at + 16 + cap > size) {  // (the frame has not all come)
            if (last) count.cut = true;
            break;
        }
        Frame fr;
        fr.link = link_;
        fr.time = static_cast<double>(sec) + static_cast<double>(sub) * unit_;
        fr.p = b + at + 16;
        fr.n = cap;
        ++count.frames;
        f(fr);
        at += 16 + cap;
    }
    if (last && at != size) count.cut = true;
    return at;
}

// ---- what they say ------------------------------------------------------------

void Decoder::frame(const Frame& fr) {
    Payload pl;
    if (!payloadOf(fr, pl)) {
        ++other;
        return;
    }
    if (pl.ethertype == 0x88BA) {
        ++sv_frames;
        readSv(pl, fr.time, streams, sv_index_);
    } else if (pl.ethertype == 0x88B8) {
        ++goose_frames;
        readGoose(pl, fr.time, blocks, goose_index_);
    } else {
        ++other;
    }
}

}  // namespace io::bus
