#include "draw/Deflate.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <functional>
#include <queue>
#include <utility>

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

constexpr unsigned short LBASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                      35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr unsigned char LEXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                      3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr unsigned short DBASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                      257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                      8193, 12289, 16385, 24577};
constexpr unsigned char DEXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                      7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

constexpr int NLIT = 286, NDIST = 30, NCL = 19;

int lengthSym(unsigned len) { int i = 28; while (LBASE[i] > len) --i; return i; }
int distSym(unsigned dist) { int j = 29; while (DBASE[j] > dist) --j; return j; }

// A Huffman code for symbols seen f[i] times, none longer than `most` bits.
// At least two symbols get one, so the code is whole.
struct Code {
    std::vector<unsigned char> len;
    std::vector<unsigned> code;

    Code(std::vector<unsigned> f, int most) : len(f.size()), code(f.size()) {
        const int n = static_cast<int>(f.size());
        long used = std::count_if(f.begin(), f.end(), [](unsigned v) { return v != 0; });
        for (std::size_t i = 0; used < 2; ++i)
            if (f[i] == 0) { f[i] = 1; ++used; }
        for (;;) {
            // the two least, joined, until one is left
            using Node = std::pair<unsigned long long, int>;
            std::priority_queue<Node, std::vector<Node>, std::greater<Node>> q;
            for (int i = 0; i < n; ++i) if (f[static_cast<std::size_t>(i)]) q.push({f[static_cast<std::size_t>(i)], i});
            std::vector<int> up(static_cast<std::size_t>(2 * n), -1);
            int m = n;
            while (q.size() > 1) {
                const Node a = q.top(); q.pop();
                const Node b = q.top(); q.pop();
                up[static_cast<std::size_t>(a.second)] = up[static_cast<std::size_t>(b.second)] = m;
                q.push({a.first + b.first, m++});
            }
            std::vector<int> deep(static_cast<std::size_t>(m), 0);
            int worst = 0;
            for (int i = m - 2; i >= 0; --i) {
                const std::size_t k = static_cast<std::size_t>(i);
                if (up[k] < 0) continue;
                deep[k] = deep[static_cast<std::size_t>(up[k])] + 1;
                if (i < n) worst = std::max(worst, deep[k]);
            }
            if (worst <= most) {
                for (int i = 0; i < n; ++i) len[static_cast<std::size_t>(i)] = static_cast<unsigned char>(deep[static_cast<std::size_t>(i)]);
                break;
            }
            for (unsigned& v : f) if (v) v = v / 2 + 1;     // flatter, and again
        }
        unsigned next = 0;
        for (int l = 1; l <= 15; ++l, next <<= 1)
            for (std::size_t i = 0; i < len.size(); ++i)
                if (len[i] == l) code[i] = next++;
    }
    void put(Bits& b, int sym) const { b.huff(code[static_cast<std::size_t>(sym)], len[static_cast<std::size_t>(sym)]); }
};

struct Token { unsigned short len, dist; };     // dist 0: len is a byte

// one block, with the codes its own tokens ask for
void block(Bits& b, const std::vector<Token>& t, bool last) {
    std::vector<unsigned> fl(NLIT), fd(NDIST);
    fl[256] = 1;
    for (const Token& k : t) {
        if (k.dist == 0) { ++fl[k.len]; continue; }
        ++fl[static_cast<std::size_t>(257 + lengthSym(k.len))];
        ++fd[static_cast<std::size_t>(distSym(k.dist))];
    }
    const Code lit(fl, 15), dist(fd, 15);
    std::size_t nl = NLIT, nd = NDIST;
    while (nl > 257 && lit.len[nl - 1] == 0) --nl;
    while (nd > 1 && dist.len[nd - 1] == 0) --nd;
    // the lengths of both, runs shortened, in a code of their own
    std::vector<unsigned char> all(lit.len.begin(), lit.len.begin() + static_cast<long>(nl));
    all.insert(all.end(), dist.len.begin(), dist.len.begin() + static_cast<long>(nd));
    std::vector<std::pair<int, unsigned>> sy;
    for (std::size_t i = 0; i < all.size();) {
        const int v = all[i];
        std::size_t r = 1;
        while (i + r < all.size() && all[i + r] == v) ++r;
        if (v == 0 && r >= 3) {
            r = std::min<std::size_t>(r, 138);
            if (r > 10) sy.push_back({18, static_cast<unsigned>(r - 11)});
            else sy.push_back({17, static_cast<unsigned>(r - 3)});
        } else if (v != 0 && r >= 4) {
            r = std::min<std::size_t>(r, 7);
            sy.push_back({v, 0});
            sy.push_back({16, static_cast<unsigned>(r - 4)});
        } else {
            r = 1;
            sy.push_back({v, 0});
        }
        i += r;
    }
    std::vector<unsigned> fc(NCL);
    for (const auto& [s, x] : sy) ++fc[static_cast<std::size_t>(s)];
    const Code cl(fc, 7);
    static constexpr int ORDER[NCL] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::size_t nc = NCL;
    while (nc > 4 && cl.len[static_cast<std::size_t>(ORDER[nc - 1])] == 0) --nc;

    b.put(last ? 1 : 0, 1);
    b.put(2, 2);
    b.put(static_cast<std::uint32_t>(nl - 257), 5);
    b.put(static_cast<std::uint32_t>(nd - 1), 5);
    b.put(static_cast<std::uint32_t>(nc - 4), 4);
    for (std::size_t i = 0; i < nc; ++i) b.put(cl.len[static_cast<std::size_t>(ORDER[i])], 3);
    for (const auto& [s, x] : sy) {
        cl.put(b, s);
        if (s >= 16) b.put(x, s == 16 ? 2 : s == 17 ? 3 : 7);
    }
    for (const Token& k : t) {
        if (k.dist == 0) { lit.put(b, k.len); continue; }
        const int i = lengthSym(k.len), j = distSym(k.dist);
        lit.put(b, 257 + i);
        b.put(static_cast<std::uint32_t>(k.len - LBASE[i]), LEXTRA[i]);
        dist.put(b, j);
        b.put(static_cast<std::uint32_t>(k.dist - DBASE[j]), DEXTRA[j]);
    }
    lit.put(b, 256);
}

}  // namespace

std::string zlibCompress(const std::string& s) {
    Bits b;
    b.out += char(0x78);
    b.out += char(0xda);
    const std::size_t n = s.size();
    const auto* d = reinterpret_cast<const unsigned char*>(s.data());
    constexpr std::size_t WIN = 32768, HASH = 1 << 15, BLOCK = 32768;
    std::vector<int> head(HASH, -1), prev(n ? n : 1, -1);
    auto hash = [&](std::size_t i) {
        return ((static_cast<unsigned>(d[i]) << 10) ^ (static_cast<unsigned>(d[i + 1]) << 5) ^ d[i + 2]) & (HASH - 1);
    };
    std::size_t seen = 0;
    auto insertTo = [&](std::size_t end) {
        for (; seen < end; ++seen) {
            if (seen + 2 >= n) continue;
            const unsigned h = hash(seen);
            prev[seen] = head[h];
            head[h] = static_cast<int>(seen);
        }
    };
    // the longest match for what is at i, of those before it (0: none)
    auto find = [&](std::size_t i, unsigned& dist) -> unsigned {
        if (i + 2 >= n) return 0;
        unsigned best = 2;
        int c = head[hash(i)];
        const std::size_t maxl = std::min<std::size_t>(258, n - i);
        for (int chain = 128; c >= 0 && i - static_cast<std::size_t>(c) <= WIN && chain > 0 && best < maxl; --chain) {
            const std::size_t cc = static_cast<std::size_t>(c);
            if (d[cc + best] == d[i + best]) {
                std::size_t l = 0;
                while (l < maxl && d[cc + l] == d[i + l]) ++l;
                if (l > best) { best = static_cast<unsigned>(l); dist = static_cast<unsigned>(i - cc); }
            }
            c = prev[cc];
        }
        return best > 2 ? best : 0;
    };
    std::vector<Token> t;
    unsigned nextLen = 0, nextDist = 0;
    bool have = false;                           // what find(i) gave, already asked
    for (std::size_t i = 0; i < n;) {
        unsigned dist = nextDist, len = have ? nextLen : find(i, dist);
        have = false;
        insertTo(i + 1);
        if (len > 0 && len < 32 && i + 1 < n) {  // one a byte later, if longer
            nextLen = find(i + 1, nextDist);
            if (nextLen > len) { len = 0; have = true; }
        }
        if (len > 0) t.push_back({static_cast<unsigned short>(len), static_cast<unsigned short>(dist)});
        else t.push_back({d[i], 0});
        i += len > 0 ? len : 1;
        insertTo(i);
        if (t.size() == BLOCK && i < n) { block(b, t, false); t.clear(); }
    }
    block(b, t, true);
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
