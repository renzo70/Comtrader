// The frames of a process bus, written byte by byte as the standards lay
// them out (IEC 61850-9-2 and IEC 61869-9's PhsMeas1; IEC 61850-8-1), for
// the tests: tests/pcap.cpp puts them in captures, tests/bus_writer.cpp
// writes a capture of them that grows.
#ifndef COMTRADER_TESTS_PCAP_FRAMES_HPP
#define COMTRADER_TESTS_PCAP_FRAMES_HPP

#include <cmath>
#include <cstdint>
#include <functional>
#include <string>

namespace frames {

// ---- bytes
inline std::string be(uint64_t v, int n) {
    std::string s;
    for (int k = n - 1; k >= 0; --k) s += static_cast<char>((v >> (8 * k)) & 0xFF);
    return s;
}
inline std::string le(uint64_t v, int n) {
    std::string s;
    for (int k = 0; k < n; ++k) s += static_cast<char>((v >> (8 * k)) & 0xFF);
    return s;
}
inline std::string ber(unsigned tag, const std::string& c) {
    std::string s(1, static_cast<char>(tag));
    if (c.size() < 128) s += static_cast<char>(c.size());
    else if (c.size() < 256) s += std::string("\x81") + static_cast<char>(c.size());
    else s += std::string("\x82") + be(c.size(), 2);
    return s + c;
}
inline std::string berUint(uint64_t v) {  // a BER INTEGER of a value that is not negative
    std::string s = be(v, 8);
    while (s.size() > 1 && s[0] == 0 && !(s[1] & 0x80)) s.erase(0, 1);
    if (s[0] & 0x80) s.insert(0, 1, '\0');
    return s;
}
inline std::string ethernet(const std::string& dst, const std::string& src, bool vlan, unsigned type, unsigned appid,
                            const std::string& apdu) {
    std::string f = dst + src;
    if (vlan) f += be(0x8100, 2) + be(0x8005, 2);  // priority 4, VLAN 5
    return f + be(type, 2) + be(appid, 2) + be(apdu.size() + 8, 2) + be(0, 2) + be(0, 2) + apdu;
}

// ---- the waveforms: a 50 Hz line, a to ground at 0 (kV, A)
inline double wave(int ph, bool current, double t) {
    const double w = 2 * 3.14159265358979323846 * 50.0, sh = -2.0943951 * ph;
    if (current) return 200 * std::sin(w * t + sh - 0.5) + (ph == 0 && t >= 0 ? 3000 * std::sin(w * t - 1.4) : 0.0);
    return 63.5 * std::sin(w * t + sh) * (ph == 0 && t >= 0 ? 0.4 : 1.0);
}

inline const std::string MAC1 = std::string("\x00\x11\x22\x33\x44\x55", 6), MAC2 = std::string("\x00\x11\x22\x33\x44\x66", 6);
inline const std::string SV_DST = std::string("\x01\x0C\xCD\x04\x00\x01", 6), GO_DST = std::string("\x01\x0C\xCD\x01\x00\x01", 6);

// an ASDU of PhsMeas1 at sample time ts (wave time tw)
inline std::string asdu(const std::string& id, int cnt, int synch, int rate, double tw,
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

inline std::string goose(int st, int sq, double t, bool pickup, bool trip, bool simulation = false, int tal_ms = 2000) {
    const uint32_t sec = static_cast<uint32_t>(std::floor(t));
    const uint32_t frac = static_cast<uint32_t>(std::lround((t - sec) * 16777216.0)) & 0xFFFFFF;
    const std::string data = ber(0x83, std::string(1, trip ? 1 : 0)) + ber(0x84, std::string("\x03\x00\x00", 3)) +
                             ber(0x84, std::string("\x06\x80", 2)) + ber(0x83, std::string(1, pickup ? 1 : 0));
    const std::string pdu = ber(0x80, "IED1LD0/LLN0$GO$gcb01") + ber(0x81, berUint(tal_ms)) + ber(0x82, "IED1LD0/LLN0$DS1") +
                            ber(0x83, "IED1_TRIP") + ber(0x84, be(sec, 4) + be(frac, 3) + std::string(1, '\x0A')) +
                            ber(0x85, berUint(st)) + ber(0x86, berUint(sq)) + ber(0x87, std::string(1, simulation ? '\1' : '\0')) +
                            ber(0x88, berUint(1)) + ber(0x89, std::string(1, '\0')) + ber(0x8A, berUint(4)) + ber(0xAB, data);
    return ethernet(GO_DST, MAC1, false, 0x88B8, 0x0001, ber(0x61, pdu));
}

}  // namespace frames

#endif
