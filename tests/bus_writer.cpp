// A capture of a process bus that grows, as tcpdump or dumpcap write one
// while they listen: what the viewer's `--bus` is tried against, with no bus
// at hand. The frames are tests/pcap_frames.hpp's.
//
//     bus_writer PATH|-|@IFACE RATE SECONDS [FAULT_AT [WHAT]]
//
// @IFACE (Linux): no capture, the frames themselves, sent on that interface
// (the loopback, lo, in the tests) as a merging unit sends them, for
// `--bus IFACE`. It ends with 3 where sending is not permitted.
//
// A .pcap at PATH (-: the standard output) of the Sampled Values of MU01,
// PhsMeas1 of a 50 Hz line, RATE samples a second for SECONDS, one ASDU a
// frame, in real time and stamped with this computer's clock (synchronized:
// smpCnt 0 at the top of the second). From FAULT_AT seconds on, phase a
// carries a fault. WHAT, letters:
//     r   smpRate is sent (without it the rate shows where smpCnt wraps)
//     l   a frame is lost each second (at its 0.25 s)
//     o   two frames change places each second (at its 0.5 s)
//     2   a second stream, MU02 (the currents and voltages of MU01, from another source)
//     g   a GOOSE message every half second
//     t   the GOOSE of a protection: its pickup 20.3 ms after the fault and its
//         trip 45.1 ms after it, each said again twice, and the message every
//         half second between
//     s   the GOOSE are simulated (their simulation flag is set)
//     h   the GOOSE stop after the trip, and their time allowed to live is 400 ms
//     q   VN's quality is invalid in every sample
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef __linux__
#include <arpa/inet.h>
#include <cerrno>
#include <linux/if_packet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "pcap_frames.hpp"
using namespace frames;

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s PATH|- RATE SECONDS [FAULT_AT [WHAT]]\n", argv[0]);
        return 2;
    }
    const std::string path = argv[1];
    const int rate = std::atoi(argv[2]);
    const double seconds = std::atof(argv[3]);
    const double fault_at = argc > 4 ? std::atof(argv[4]) : -1.0;
    const std::string what = argc > 5 ? argv[5] : "";
    const auto has = [&](char c) { return what.find(c) != std::string::npos; };
    if (rate < 1000 || rate > 65535) {
        std::fprintf(stderr, "%s: a rate from 1000 to 65535\n", argv[0]);
        return 2;
    }
    int sock = -1;   // @IFACE: the frames go out on it
#ifdef __linux__
    sockaddr_ll to{};
    if (path[0] == '@') {
        const unsigned index = ::if_nametoindex(path.c_str() + 1);
        if (index == 0) {
            std::fprintf(stderr, "%s: no interface %s\n", argv[0], path.c_str() + 1);
            return 1;
        }
        sock = ::socket(AF_PACKET, SOCK_RAW, 0);
        if (sock < 0) {
            std::fprintf(stderr, "%s: no packet socket here: %s\n", argv[0], std::strerror(errno));
            return 3;
        }
        to.sll_family = AF_PACKET;
        to.sll_ifindex = static_cast<int>(index);
        to.sll_halen = 6;
        if (seconds <= 0) return 0;   // (asked only whether it may)
    }
#endif
    std::FILE* out = sock >= 0 ? nullptr : path == "-" ? stdout : std::fopen(path.c_str(), "wb");
    if (out == nullptr && sock < 0) {
        std::perror(path.c_str());
        return 1;
    }
    if (out != nullptr) {
        const std::string head = le(0xA1B2C3D4u, 4) + le(2, 2) + le(4, 2) + le(0, 4) + le(0, 4) + le(65535, 4) + le(1, 4);
        std::fwrite(head.data(), 1, head.size(), out);
        std::fflush(out);
    }

    using clock = std::chrono::system_clock;
    const auto now = [] { return std::chrono::duration<double>(clock::now().time_since_epoch()).count(); };
    // the first sample: the next one of the second's grid
    const double t_start = now();
    const double second0 = std::floor(t_start);
    const long long n0 = static_cast<long long>(std::ceil((t_start - second0) * rate));
    const bool vn_invalid = has('q');
    const auto good = [vn_invalid](int c, int) -> uint32_t { return vn_invalid && c == 7 ? 2u : 0u; };   // (bit 1, bit 0 last: 9-2LE)
    const long long total = static_cast<long long>(seconds * rate);
    const auto record = [&](double time, const std::string& frame) {
#ifdef __linux__
        if (sock >= 0) {
            std::memcpy(to.sll_addr, frame.data(), 6);
            if (::sendto(sock, frame.data(), frame.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof to) < 0) {
                std::fprintf(stderr, "%s: cannot send: %s\n", argv[0], std::strerror(errno));
                std::exit(1);
            }
            return;
        }
#endif
        const uint64_t us = static_cast<uint64_t>(std::llround(time * 1e6));
        const std::string r = le(us / 1000000, 4) + le(us % 1000000, 4) + le(frame.size(), 4) + le(frame.size(), 4) + frame;
        std::fwrite(r.data(), 1, r.size(), out);
    };
    const auto sv = [&](const char* id, const std::string& mac, unsigned appid, long long n) {
        const long long at = n0 + n;   // counted from the top of second0
        const double tw = static_cast<double>(n) / rate - (fault_at >= 0 ? fault_at : 1e9);
        return ethernet(SV_DST, mac, false, 0x88BA, appid,
                        ber(0x60, ber(0x80, berUint(1)) + ber(0xA2, asdu(id, static_cast<int>(at % rate), 2, has('r') ? rate : 0, tw, good, 0))));
    };
    long long done = 0, goose_sent = 0;
    // the protection's GOOSE: its state, and what is left to say of it
    const double base = second0 + static_cast<double>(n0) / rate;   // the hour of sample 0
    const bool prot = has('t') && fault_at >= 0;
    const int tal = has('h') ? 400 : 2000;
    int g_st = 1, g_sq = 0, again = -1;
    bool pickup = false, trip = false;
    double g_t = base;
    const auto say = [&](double arrival) { record(arrival, goose(g_st, g_sq++, g_t, pickup, trip, has('s'), tal)); };
    std::pair<double, std::string> held;   // a frame kept back, to go after the next one
    bool holding = false;
    while (done < total) {
        const long long due = std::min(total, static_cast<long long>((now() - second0) * rate) - n0 + 1);
        for (; done < due; ++done) {
            const long long in_second = (n0 + done) % rate;
            const double time = second0 + static_cast<double>(n0 + done) / rate + 0.0002;   // it arrives 0.2 ms after it is taken
            if (has('l') && in_second == rate / 4) continue;
            const std::string frame = sv("MU01", MAC1, 0x4000, done);
            if (has('o') && in_second == rate / 2) {
                held = {time, frame};
                holding = true;
                continue;
            }
            record(time, frame);
            if (holding) {
                record(time + 0.00001, held.second);
                holding = false;
            }
            if (has('2')) record(time + 0.00002, sv("MU02", MAC2, 0x4001, done));
            if (prot) {
                const double ts = static_cast<double>(done) / rate;   // this sample's time, from sample 0
                const double change = !pickup ? fault_at + 0.0203 : !trip ? fault_at + 0.0451 : 1e18;
                if (ts >= change) {
                    (pickup ? trip : pickup) = true;
                    ++g_st;
                    g_sq = 0;
                    g_t = base + change;
                    say(g_t + 0.0004);   // it arrives 0.4 ms after it is made
                    again = 0;
                } else if (again >= 0 && (++again == 1 || again == 5)) {
                    say(time + 0.00003);   // said again, twice
                    if (again == 5) again = -1;
                }
            }
            if ((has('g') || prot) && done >= goose_sent * (rate / 2) && !(has('h') && trip)) {
                ++goose_sent;
                if (prot) say(time + 0.00003);
                else record(time + 0.00003, goose(1, static_cast<int>(goose_sent), time, false, false));
            }
        }
        if (out != nullptr) std::fflush(out);
        std::this_thread::sleep_for(std::chrono::milliseconds(sock >= 0 ? 1 : 5));
    }
    if (out != nullptr) std::fflush(out);
    if (out != nullptr && out != stdout) std::fclose(out);
    return 0;
}
