#include "draw/Deflate.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace draw {

namespace {

struct Bits {
    std::string out;
    std::uint32_t acc = 0;
    int n = 0;
    void put(std::uint32_t v, int len) {        // LSB first
        acc |= v << n;
        n += len;
        while (n >= 8) { out += char(acc & 0xff); acc >>= 8; n -= 8; }
    }
    void huff(std::uint32_t code, int len) {    // a Huffman code goes MSB first
        std::uint32_t r = 0;
        for (int i = 0; i < len; ++i) r |= ((code >> i) & 1u) << (len - 1 - i);
        put(r, len);
    }
    void flush() { if (n > 0) { out += char(acc & 0xff); acc = 0; n = 0; } }
};

void literal(Bits& b, unsigned v) {
    if (v < 144) b.huff(0x30 + v, 8);
    else if (v < 256) b.huff(0x190 + (v - 144), 9);
    else if (v < 280) b.huff(v - 256, 7);
    else b.huff(0xc0 + (v - 280), 8);
}

constexpr unsigned short LBASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                      35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr unsigned char LEXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                      3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr unsigned short DBASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                      257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                      8193, 12289, 16385, 24577};
constexpr unsigned char DEXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                      7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void match(Bits& b, unsigned len, unsigned dist) {
    int i = 28;
    while (LBASE[i] > len) --i;
    literal(b, 257 + static_cast<unsigned>(i));
    b.put(len - LBASE[i], LEXTRA[i]);
    int j = 29;
    while (DBASE[j] > dist) --j;
    b.huff(static_cast<std::uint32_t>(j), 5);
    b.put(dist - DBASE[j], DEXTRA[j]);
}

}  // namespace

std::string zlibCompress(const std::string& s) {
    Bits b;
    b.out += char(0x78);
    b.out += char(0x9c);
    b.put(1, 1);                                 // the last block
    b.put(1, 2);                                 // fixed Huffman codes
    const std::size_t n = s.size();
    const auto* d = reinterpret_cast<const unsigned char*>(s.data());
    constexpr std::size_t WIN = 32768, HASH = 1 << 15;
    std::vector<int> head(HASH, -1), prev(n ? n : 1, -1);
    auto hash = [&](std::size_t i) {
        return ((static_cast<unsigned>(d[i]) << 10) ^ (static_cast<unsigned>(d[i + 1]) << 5) ^ d[i + 2]) & (HASH - 1);
    };
    auto insert = [&](std::size_t i) {
        if (i + 2 >= n) return;
        const unsigned h = hash(i);
        prev[i] = head[h];
        head[h] = static_cast<int>(i);
    };
    std::size_t i = 0;
    while (i < n) {
        unsigned best = 0, bdist = 0;
        if (i + 2 < n) {
            int c = head[hash(i)];
            int chain = 48;
            const std::size_t maxl = std::min<std::size_t>(258, n - i);
            while (c >= 0 && i - static_cast<std::size_t>(c) <= WIN && chain-- > 0) {
                const std::size_t cc = static_cast<std::size_t>(c);
                if (d[cc + best] == d[i + best]) {
                    std::size_t l = 0;
                    while (l < maxl && d[cc + l] == d[i + l]) ++l;
                    if (l > best) { best = static_cast<unsigned>(l); bdist = static_cast<unsigned>(i - cc); if (l == maxl) break; }
                }
                c = prev[cc];
            }
        }
        if (best >= 3) {
            match(b, best, bdist);
            for (unsigned k = 0; k < best; ++k) insert(i + k);
            i += best;
        } else {
            literal(b, d[i]);
            insert(i);
            ++i;
        }
    }
    literal(b, 256);
    b.flush();
    std::uint32_t a = 1, c2 = 0;
    for (std::size_t k = 0; k < n; ++k) { a = (a + d[k]) % 65521; c2 = (c2 + a) % 65521; }
    const std::uint32_t ad = (c2 << 16) | a;
    for (int k = 3; k >= 0; --k) b.out += char((ad >> (8 * k)) & 0xff);
    return b.out;
}

std::uint32_t crc32(const unsigned char* p, std::size_t n, std::uint32_t crc) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t k = 0; k < 256; ++k) {
            std::uint32_t c = k;
            for (int j = 0; j < 8; ++j) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[k] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (std::size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

std::string pngEncode(int w, int h, const std::vector<unsigned char>& rgb) {
    // each row filtered the way that leaves the smallest numbers (None,
    // Sub, Up): a figure is mostly flat white, which then packs to little
    const std::size_t stride = static_cast<std::size_t>(w) * 3;
    std::string raw;
    raw.reserve((stride + 1) * static_cast<std::size_t>(h));
    std::string cand[3];
    for (int y = 0; y < h; ++y) {
        const unsigned char* r = rgb.data() + static_cast<std::size_t>(y) * stride;
        const unsigned char* up = y ? r - stride : nullptr;
        long best = -1;
        int bk = 0;
        for (int k = 0; k < 3; ++k) {
            std::string& c = cand[k];
            c.assign(stride, '\0');
            long sum = 0;
            for (std::size_t x = 0; x < stride; ++x) {
                int v = r[x];
                if (k == 1) v -= x >= 3 ? r[x - 3] : 0;
                if (k == 2) v -= up ? up[x] : 0;
                c[x] = char(v & 0xff);
                const int sv = static_cast<signed char>(c[x]);
                sum += std::abs(sv);
            }
            if (best < 0 || sum < best) { best = sum; bk = k; }
        }
        raw += char(bk);
        raw += cand[bk];
    }
    std::string png("\x89PNG\r\n\x1a\n", 8);
    auto chunk = [&](const char* type, const std::string& data) {
        const std::uint32_t n = static_cast<std::uint32_t>(data.size());
        for (int k = 3; k >= 0; --k) png += char((n >> (8 * k)) & 0xff);
        std::string td = std::string(type, 4) + data;
        png += td;
        const std::uint32_t c = crc32(reinterpret_cast<const unsigned char*>(td.data()), td.size());
        for (int k = 3; k >= 0; --k) png += char((c >> (8 * k)) & 0xff);
    };
    std::string ihdr;
    for (std::uint32_t v : {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)})
        for (int k = 3; k >= 0; --k) ihdr += char((v >> (8 * k)) & 0xff);
    ihdr += char(8); ihdr += char(2); ihdr += char(0); ihdr += char(0); ihdr += char(0);
    chunk("IHDR", ihdr);
    chunk("IDAT", zlibCompress(raw));
    chunk("IEND", "");
    return png;
}

}  // namespace draw
