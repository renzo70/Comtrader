// The reader of network captures (io::PcapReader): Sampled Values (IEC
// 61850-9-2, the PhsMeas1 of IEC 61869-9) and GOOSE (IEC 61850-8-1), in
// captures the test writes byte by byte as the standards lay the frames
// out, in .pcap and in .pcapng:
//  - MU01 in sv.pcap: 4800 Hz, two ASDUs a frame, smpRate sent, quality with
//    bit 0 first (9-2 Amd 1), VN invalid throughout, IA marked test for ten
//    samples, one frame lost, smpCnt wrapping at the second; an a-to-ground
//    fault; and a GOOSE with PICKUP and TRIP, retransmitted, with two
//    bit-strings it passes over.
//  - MU02 in sv.pcapng: 4000 Hz, one ASDU a frame, no smpRate (the rate from
//    the wrap), quality with bit 0 last (9-2LE), a VLAN tag, stamps in ns.
//  - Both again as a capture that comes in pieces (io::bus::Frames): the
//    same frames and the same samples, whatever the pieces; and one cut short.
// With the program's path, `open` and `analyze` on the capture.
//
//     test_pcap DIR [COMTRADER]
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <tuple>
#include <vector>

#include "io/PcapReader.hpp"
#include "io/ProcessBus.hpp"
#include "lib/Record.hpp"

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#endif

namespace fs = std::filesystem;
using ctjson::Json;

static int fails = 0;
static void check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    fails += !ok;
}
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

// ---- bytes
static std::string be(uint64_t v, int n) {
    std::string s;
    for (int k = n - 1; k >= 0; --k) s += static_cast<char>((v >> (8 * k)) & 0xFF);
    return s;
}
static std::string le(uint64_t v, int n) {
    std::string s;
    for (int k = 0; k < n; ++k) s += static_cast<char>((v >> (8 * k)) & 0xFF);
    return s;
}
static std::string ber(unsigned tag, const std::string& c) {
    std::string s(1, static_cast<char>(tag));
    if (c.size() < 128) s += static_cast<char>(c.size());
    else if (c.size() < 256) s += std::string("\x81") + static_cast<char>(c.size());
    else s += std::string("\x82") + be(c.size(), 2);
    return s + c;
}
static std::string berUint(uint64_t v) {  // a BER INTEGER of a value that is not negative
    std::string s = be(v, 8);
    while (s.size() > 1 && s[0] == 0 && !(s[1] & 0x80)) s.erase(0, 1);
    if (s[0] & 0x80) s.insert(0, 1, '\0');
    return s;
}
static std::string ethernet(const std::string& dst, const std::string& src, bool vlan, unsigned type, unsigned appid,
                            const std::string& apdu) {
    std::string f = dst + src;
    if (vlan) f += be(0x8100, 2) + be(0x8005, 2);  // priority 4, VLAN 5
    return f + be(type, 2) + be(appid, 2) + be(apdu.size() + 8, 2) + be(0, 2) + be(0, 2) + apdu;
}

// ---- the waveforms: a 50 Hz line, a to ground at 0 (kV, A)
static double wave(int ph, bool current, double t) {
    const double w = 2 * 3.14159265358979323846 * 50.0, sh = -2.0943951 * ph;
    if (current) return 200 * std::sin(w * t + sh - 0.5) + (ph == 0 && t >= 0 ? 3000 * std::sin(w * t - 1.4) : 0.0);
    return 63.5 * std::sin(w * t + sh) * (ph == 0 && t >= 0 ? 0.4 : 1.0);
}

constexpr double S = 1721037600.0;  // 15/07/2024 10:00:00 UTC
const std::string MAC1 = std::string("\x00\x11\x22\x33\x44\x55", 6), MAC2 = std::string("\x00\x11\x22\x33\x44\x66", 6);
const std::string SV_DST = std::string("\x01\x0C\xCD\x04\x00\x01", 6), GO_DST = std::string("\x01\x0C\xCD\x01\x00\x01", 6);

struct Captured {
    double time;
    std::string frame;
};

// an ASDU of PhsMeas1 at sample time ts (wave time tw)
static std::string asdu(const std::string& id, int cnt, int synch, int rate, double tw,
                        const std::function<uint32_t(int, int)>& quality, int k) {
    std::string sample;
    for (int c = 0; c < 8; ++c) {
        const bool cur = c < 4;
        double x = c == 3 || c == 7 ? 0.0 : wave(c % 4, cur, tw);
        const int32_t raw = static_cast<int32_t>(std::lround(cur ? x * 1000.0 : x * 1e5));  // mA, cV
        sample += be(static_cast<uint32_t>(raw), 4) + be(quality(c, k), 4);
    }
    std::string a = ber(0x80, id) + ber(0x82, be(cnt, 2)) + ber(0x83, be(1, 4)) + ber(0x85, be(synch, 1));
    if (rate > 0) a += ber(0x86, be(rate, 2));
    return ber(0x30, a + ber(0x87, sample));
}

static std::string goose(int st, int sq, double t, bool pickup, bool trip) {
    const uint32_t sec = static_cast<uint32_t>(std::floor(t));
    const uint32_t frac = static_cast<uint32_t>(std::lround((t - sec) * 16777216.0)) & 0xFFFFFF;
    const std::string data = ber(0x83, std::string(1, trip ? 1 : 0)) + ber(0x84, std::string("\x03\x00\x00", 3)) +
                             ber(0x84, std::string("\x06\x80", 2)) + ber(0x83, std::string(1, pickup ? 1 : 0));
    const std::string pdu = ber(0x80, "IED1LD0/LLN0$GO$gcb01") + ber(0x81, berUint(2000)) + ber(0x82, "IED1LD0/LLN0$DS1") +
                            ber(0x83, "IED1_TRIP") + ber(0x84, be(sec, 4) + be(frac, 3) + std::string(1, '\x0A')) +
                            ber(0x85, berUint(st)) + ber(0x86, berUint(sq)) + ber(0x87, std::string(1, '\0')) +
                            ber(0x88, berUint(1)) + ber(0x89, std::string(1, '\0')) + ber(0x8A, berUint(4)) + ber(0xAB, data);
    return ethernet(GO_DST, MAC1, false, 0x88B8, 0x0001, ber(0x61, pdu));
}

// A capture read as it comes, `piece` bytes at a time, as whoever follows a
// bus does: what is not yet a whole frame waits for what follows.
struct Read {
    io::bus::Count count;
    io::bus::Decoder said;
};
static Read readInPieces(const std::string& bytes, std::size_t piece, bool to_the_end = true) {
    Read r;
    io::bus::Frames frames("pieces");
    std::string held;
    for (std::size_t at = 0; at < bytes.size() || (at == 0 && bytes.empty()); at += piece) {
        held.append(bytes, at, piece);
        const bool last = to_the_end && at + piece >= bytes.size();
        const std::size_t took = frames.take(reinterpret_cast<const unsigned char*>(held.data()), held.size(), last,
                                             [&](const io::bus::Frame& fr) { r.said.frame(fr); });
        held.erase(0, took);
        if (bytes.empty()) break;
    }
    r.count = frames.count;
    return r;
}
static bool sameRead(const Read& a, const Read& b) {
    if (a.count.frames != b.count.frames || a.count.cut != b.count.cut || a.said.sv_frames != b.said.sv_frames ||
        a.said.goose_frames != b.said.goose_frames || a.said.other != b.said.other ||
        a.said.streams.size() != b.said.streams.size() || a.said.blocks.size() != b.said.blocks.size())
        return false;
    for (std::size_t i = 0; i < a.said.streams.size(); ++i) {
        const io::bus::Stream &x = a.said.streams[i], &y = b.said.streams[i];
        if (x.svid != y.svid || x.cnt != y.cnt || x.cap != y.cap || x.val != y.val || x.q != y.q || x.synch != y.synch) return false;
    }
    for (std::size_t i = 0; i < a.said.blocks.size(); ++i) {
        const io::bus::Block &x = a.said.blocks[i], &y = b.said.blocks[i];
        if (x.gocb != y.gocb || x.msgs.size() != y.msgs.size()) return false;
        for (std::size_t k = 0; k < x.msgs.size(); ++k)
            if (x.msgs[k].st != y.msgs[k].st || x.msgs[k].sq != y.msgs[k].sq || x.msgs[k].t != y.msgs[k].t || x.msgs[k].arrival != y.msgs[k].arrival) return false;
    }
    return true;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_pcap DIR [COMTRADER]\n");
        return 2;
    }
    const fs::path dir = argv[1];
    fs::remove_all(dir);
    fs::create_directories(dir);
    try {
        // ---- sv.pcap: MU01 and the GOOSE
        const double fault = S + 1.1;  // the fault, 0.12 s into the capture
        std::vector<Captured> cap;
        const int first = 4700, samples = 1440;
        auto q1 = [](int c, int k) -> uint32_t {
            if (c == 7) return 0x40000000u;  // VN: invalid (bit 1, bit 0 first)
            if (c == 0 && k >= 600 && k < 610) return 1u << 20;  // IA: test (bit 11)
            return 0;
        };
        for (int k = 0; k < samples; k += 2) {
            if (k == 200) continue;  // a frame lost: samples 200 and 201
            std::string asdus;
            for (int j = 0; j < 2; ++j) {
                const int n = first + k + j;
                const double ts = S + n / 4800.0;
                asdus += asdu("MU01", n % 4800, 2, 4800, ts - fault, q1, k + j);
            }
            const double arrival = S + (first + k + 1) / 4800.0 + 0.0003;
            cap.push_back({arrival, ethernet(SV_DST, MAC1, false, 0x88BA, 0x4000,
                                             ber(0x60, ber(0x80, berUint(2)) + ber(0xA2, asdus)))});
        }
        // GOOSE: a heartbeat, PICKUP at 5 ms, TRIP at 30 ms, each sent again
        // at 2, 4 and 8 ms
        const double g0 = S + 0.979;
        cap.push_back({g0, goose(1, 7, S - 50.0, false, false)});
        int sq = 0;
        for (auto [st, t, p, tr] : {std::tuple{2, fault + 0.005, true, false}, std::tuple{3, fault + 0.030, true, true}}) {
            sq = 0;
            for (double d : {0.0, 0.002, 0.004, 0.008}) cap.push_back({t + d + 0.0004, goose(st, sq++, t, p, tr)});
        }
        std::sort(cap.begin(), cap.end(), [](const Captured& a, const Captured& b) { return a.time < b.time; });
        {
            std::string f = le(0xA1B2C3D4u, 4) + le(2, 2) + le(4, 2) + le(0, 4) + le(0, 4) + le(65535, 4) + le(1, 4);
            for (const Captured& c : cap) {
                const uint64_t us = static_cast<uint64_t>(std::llround(c.time * 1e6));
                f += le(us / 1000000, 4) + le(us % 1000000, 4) + le(c.frame.size(), 4) + le(c.frame.size(), 4) + c.frame;
            }
            std::ofstream(dir / "sv.pcap", std::ios::binary) << f;
        }

        // ---- sv.pcapng: MU02, 4000 Hz, no smpRate, 9-2LE quality, a VLAN
        {
            auto q2 = [](int c, int) -> uint32_t { return c == 7 ? 2u : 0u; };
            std::string f;
            auto block = [&](uint32_t type, const std::string& body) {
                const std::size_t len = 12 + body.size();
                f += le(type, 4) + le(len, 4) + body + le(len, 4);
            };
            block(0x0A0D0D0A, le(0x1A2B3C4D, 4) + le(1, 2) + le(0, 2) + le(0xFFFFFFFFFFFFFFFFull, 8));
            block(1, le(1, 2) + le(0, 2) + le(65535, 4) + le(9, 2) + le(1, 2) + std::string("\x09\0\0\0", 4) + le(0, 4));
            for (int k = 0; k < 800; ++k) {
                const int n = 3990 + k;
                const double ts = S + n / 4000.0;
                const std::string fr = ethernet(SV_DST, MAC2, true, 0x88BA, 0x4001,
                                                ber(0x60, ber(0x80, berUint(1)) + ber(0xA2, asdu("MU02", n % 4000, 1, 0, ts - fault, q2, k))));
                const uint64_t ns = static_cast<uint64_t>(std::llround((ts + 0.0002) * 1e9));
                std::string body = le(0, 4) + le(ns >> 32, 4) + le(ns & 0xFFFFFFFFu, 4) + le(fr.size(), 4) + le(fr.size(), 4) + fr;
                while (body.size() % 4) body += '\0';
                block(6, body);
            }
            std::ofstream(dir / "sv.pcapng", std::ios::binary) << f;
        }

        // ---- MU01, through the library
        // the same captures, as they come in pieces: the frames and what they say do not depend on the pieces
        for (const char* name : {"sv.pcap", "sv.pcapng"}) {
            std::ifstream in(dir / name, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const Read whole = readInPieces(bytes, bytes.size());
            bool same = whole.count.frames > 0 && !whole.count.cut && whole.said.sv_frames > 0;
            for (std::size_t piece : {std::size_t(1), std::size_t(7), std::size_t(61), std::size_t(4096)}) same = same && sameRead(whole, readInPieces(bytes, piece));
            check(same, std::string(name) + " in pieces of 1, 7, 61 and 4096 bytes: the " + std::to_string(whole.count.frames) +
                            " frames and the samples of the capture read whole");
            // (while it comes, a frame half arrived is no fault: it waits. At the end, it is a capture cut short)
            const std::string shorter = bytes.substr(0, bytes.size() - 5);
            const Read coming = readInPieces(shorter, 61, false), ended = readInPieces(shorter, 61, true);
            check(!coming.count.cut && ended.count.cut && coming.count.frames == whole.count.frames - 1 && ended.count.frames == whole.count.frames - 1,
                  std::string(name) + " less its last 5 bytes: one frame fewer; cut short only once it is said to have ended");
        }
        {
            comtrader::Record r = comtrader::Record::open((dir / "sv.pcap").string(), {}, 1);
            const Json& m = r.meta();
            const Json* sv = m.getValue("sv");
            check(sv && sv->getString("svID") == "MU01" && sv->getString("APPID") == "0x4000", "MU01: its svID and APPID");
            check(r.sampleRate() == 4800 && sv->getString("rate_from") == "smpRate", "MU01: 4800 Hz, from smpRate");
            check(sv->getString("variant") == "F4800S2I4U4", "MU01: the variant F4800S2I4U4 (61869-9)");
            check(sv->getDouble("lost") == 2 && sv->getDouble("samples") == samples, "MU01: the frame lost, two samples of 1440");
            check(has(sv->getString("quality_bits"), "bit 0 first"), "MU01: the quality read bit 0 first");
            check(m.getValue("analog")->getValue("VN") == nullptr &&
                      has(m.getValue("source")->getStringArray("skipped").front(), "VN (invalid in every sample)"),
                  "MU01: VN, invalid throughout, passed over and said");
            check(m.getString("timestamps.first_sample", "") == "" &&
                      m.getValue("timestamps")->getString("first_sample") == "15/07/2024,10:00:00.979167",
                  "MU01: the first sample at smpCnt 4700 of 10:00:00: " + m.getValue("timestamps")->getString("first_sample"));
            const Json* lat = sv->getValue("latency");
            check(lat && std::fabs(lat->getDouble("mean_ms") - (1000.0 / 4800 + 0.3)) < 0.002,
                  "MU01: the latency, the second ASDU's period and 0.3 ms");
            store::Column ia = r.column("IA"), va = r.column("VA");
            double worst = 0;
            bool nan_lost = std::isnan(ia.values[200]) && std::isnan(ia.values[201]);
            for (int k = 0; k < samples; ++k) {
                if (k == 200 || k == 201) continue;
                const double tw = S + (first + k) / 4800.0 - fault;
                worst = std::max(worst, std::fabs(ia.values[k] - wave(0, true, tw)));
                worst = std::max(worst, std::fabs(va.values[k] - wave(0, false, tw) * 1000.0) / 10.0);
            }
            check(ia.unit == "A" && va.unit == "V" && worst < 2e-3, "MU01: IA in A and VA in V, as sent (to the mA, the cV)");
            check(nan_lost, "MU01: the lost samples are NaN");
            const Json d = r.digitals();
            const Json* tq = d.getValue("IA.q.test");
            check(tq && tq->getValue("transitions")->arrayItems().size() == 2 &&
                      std::fabs(tq->getValue("transitions")->arrayItems()[0].arrayItems()[0].asDouble() - 600 / 4800.0) < 1e-9,
                  "MU01: IA's test flag, a binary from sample 600 to 610");
        }
        // ---- the GOOSE
        {
            comtrader::Record r = comtrader::Record::open((dir / "sv.pcap").string(), {}, 2);
            const Json& m = r.meta();
            const Json* g = m.getValue("goose");
            check(g && g->arrayItems().size() == 1 && g->arrayItems()[0].getString("goID") == "IED1_TRIP" &&
                      g->arrayItems()[0].getDouble("state_changes") == 2 && g->arrayItems()[0].getDouble("messages") == 9,
                  "GOOSE: one control block, 9 messages, 2 changes of state");
            const Json d = r.digitals();
            auto edge = [&](const std::string& ch) {
                const Json* c = d.getValue(ch);
                if (!c || c->getValue("transitions")->arrayItems().empty()) return -1.0;
                return c->getValue("transitions")->arrayItems()[0].arrayItems()[0].asDouble();
            };
            check(std::fabs(edge("IED1_TRIP.1") - (fault + 0.030 - g0)) < 1e-6 &&
                      std::fabs(edge("IED1_TRIP.4") - (fault + 0.005 - g0)) < 1e-6,
                  "GOOSE: TRIP and PICKUP at the publisher's t, not at their arrival or a sample");
            const std::vector<std::string> sk = m.getValue("source")->getStringArray("skipped");
            check(sk.size() == 2 && has(sk[0], "IED1_TRIP.2 (bit-string)"), "GOOSE: the bit-strings passed over and named");
            const Json* lat = g->arrayItems()[0].getValue("latency");
            check(lat && std::fabs(lat->getDouble("mean_ms") - 0.4) < 0.01, "GOOSE: its latency, 0.4 ms");
        }
        // ---- MU02, from the .pcapng
        {
            comtrader::Record r = comtrader::Record::open((dir / "sv.pcapng").string(), {}, 1);
            const Json* sv = r.meta().getValue("sv");
            check(sv && sv->getString("svID") == "MU02" && r.sampleRate() == 4000 && sv->getString("rate_from") == "smpCnt's wrap",
                  "MU02 (.pcapng): 4000 Hz from where smpCnt wraps");
            check(has(sv->getString("quality_bits"), "bit 0 last") && r.meta().getValue("analog")->getValue("VN") == nullptr &&
                      sv->getDouble("lost") == 0,
                  "MU02: the quality bit 0 last (9-2LE), VN invalid, none lost, behind a VLAN tag");
            check(r.meta().getValue("timestamps")->getString("first_sample") == "15/07/2024,10:00:00.997500",
                  "MU02: the first sample, from the ns stamps: " + r.meta().getValue("timestamps")->getString("first_sample"));
        }
        // ---- what is not a capture of a process bus
        {
            std::ofstream(dir / "empty.pcap", std::ios::binary)
                << le(0xA1B2C3D4u, 4) + le(2, 2) + le(4, 2) + le(0, 4) + le(0, 4) + le(65535, 4) + le(1, 4);
            std::string msg;
            try {
                comtrader::Record::open((dir / "empty.pcap").string());
            } catch (const std::exception& e) {
                msg = e.what();
            }
            check(has(msg, "no Sampled Values or GOOSE"), "a capture with neither: said so");
        }

        // ---- the command
        if (argc >= 3) {
            const std::string c = std::string("\"") + argv[2] + "\"";
            auto run = [](const std::string& cmd) {
                std::string out;
                if (FILE* p = popen((cmd + " 2>&1").c_str(), "r")) {
                    char b[512];
                    while (std::fgets(b, sizeof b, p)) out += b;
                    pclose(p);
                }
                return out;
            };
            const std::string o = run("cd \"" + dir.string() + "\" && " + c + " init > /dev/null && " + c + " open sv.pcap --as p");
            check(has(o, "p is Sampled Values 'MU01' (APPID 0x4000, 4800 Hz, 2 samples lost)") &&
                      has(o, "p~goose is GOOSE: 1 control blocks") && has(o, "opened p~goose"),
                  "open sv.pcap: a record of the stream and one of the GOOSE, said");
            const std::string a = run("cd \"" + dir.string() + "\" && " + c + " analyze p");
            check(has(a, "AG"), "analyze the stream: the a-to-ground fault");
        }
    } catch (const std::exception& e) {
        std::printf("FAIL  %s\n", e.what());
        return 1;
    }
    return fails != 0;
}
