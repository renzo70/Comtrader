#include "io/Inflate.hpp"

#include <algorithm>
#include <cstdint>
#include <stdexcept>

// Inflate as RFC 1951 describes it, decoding each Huffman code a bit at a
// time by its length (the canonical codes need only the count of codes of
// each length and the symbols in order): slower than a table, small, and
// fast enough for a recording.
namespace io {

namespace {

constexpr int kMaxBits = 15;

struct Huffman {
    short count[kMaxBits + 1] = {};
    short symbol[288] = {};
};

class Inflater {
public:
    Inflater(const unsigned char* in, std::size_t n, std::size_t limit) : in_(in), n_(n), limit_(limit) {}

    std::string run() {
        int last;
        do {
            last = bits(1);
            const int type = bits(2);
            if (type == 0) stored();
            else if (type == 1) fixed();
            else if (type == 2) dynamic();
            else fail("a block of type 3");
        } while (!last);
        return std::move(out_);
    }
    std::size_t consumed() const { return pos_; }

private:
    [[noreturn]] static void fail(const std::string& why) {
        throw std::runtime_error("compressed data damaged: " + why);
    }

    int bits(int need) {
        long val = bitbuf_;
        while (bitcnt_ < need) {
            if (pos_ >= n_) fail("it ends too soon");
            val |= static_cast<long>(in_[pos_++]) << bitcnt_;
            bitcnt_ += 8;
        }
        bitbuf_ = static_cast<int>(val >> need);
        bitcnt_ -= need;
        return static_cast<int>(val & ((1L << need) - 1));
    }

    void put(unsigned char c) {
        if (out_.size() >= limit_) fail("it holds more than it may");
        out_.push_back(static_cast<char>(c));
    }

    void stored() {
        bitbuf_ = 0;
        bitcnt_ = 0;
        if (pos_ + 4 > n_) fail("it ends too soon");
        const unsigned len = in_[pos_] | (in_[pos_ + 1] << 8);
        const unsigned nlen = in_[pos_ + 2] | (in_[pos_ + 3] << 8);
        pos_ += 4;
        if (len != (~nlen & 0xFFFFu)) fail("a stored block's length");
        if (pos_ + len > n_) fail("it ends too soon");
        for (unsigned i = 0; i < len; ++i) put(in_[pos_++]);
    }

    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            code |= bits(1);
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        fail("a code that is not");
    }

    // the codes from their lengths; false when the lengths make no code
    static bool build(Huffman& h, const short* length, int n) {
        for (int len = 0; len <= kMaxBits; ++len) h.count[len] = 0;
        for (int s = 0; s < n; ++s) h.count[length[s]]++;
        if (h.count[0] == n) return true;  // no codes: fine, if none is used
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0) return false;  // more codes than there is room for
        }
        short offs[kMaxBits + 1];
        offs[1] = 0;
        for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = static_cast<short>(offs[len] + h.count[len]);
        for (int s = 0; s < n; ++s)
            if (length[s] != 0) h.symbol[offs[length[s]]++] = static_cast<short>(s);
        return true;
    }

    void codes(const Huffman& lencode, const Huffman& distcode) {
        static const short lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                       3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                        6145, 8193, 12289, 16385, 24577};
        static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int symbol = decode(lencode);
            if (symbol < 256) {
                put(static_cast<unsigned char>(symbol));
            } else if (symbol == 256) {
                return;
            } else {
                symbol -= 257;
                if (symbol >= 29) fail("a length code");
                const std::size_t len = static_cast<std::size_t>(lbase[symbol] + bits(lext[symbol]));
                const int d = decode(distcode);
                if (d >= 30) fail("a distance code");
                const std::size_t dist = static_cast<std::size_t>(dbase[d] + bits(dext[d]));
                if (dist > out_.size()) fail("a distance back past the start");
                for (std::size_t i = 0; i < len; ++i) put(static_cast<unsigned char>(out_[out_.size() - dist]));
            }
        }
    }

    void fixed() {
        struct Fixed {
            Huffman lencode, distcode;
            Fixed() {
                short lengths[288];
                int s = 0;
                for (; s < 144; ++s) lengths[s] = 8;
                for (; s < 256; ++s) lengths[s] = 9;
                for (; s < 280; ++s) lengths[s] = 7;
                for (; s < 288; ++s) lengths[s] = 8;
                build(lencode, lengths, 288);
                for (s = 0; s < 30; ++s) lengths[s] = 5;
                build(distcode, lengths, 30);
            }
        };
        static const Fixed f;
        codes(f.lencode, f.distcode);
    }

    void dynamic() {
        static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (nlen > 286 || ndist > 30) fail("too many codes");
        short lengths[320] = {};
        for (int i = 0; i < ncode; ++i) lengths[order[i]] = static_cast<short>(bits(3));
        Huffman lencode, distcode;
        if (!build(lencode, lengths, 19)) fail("the code of the code lengths");
        int index = 0;
        while (index < nlen + ndist) {
            int symbol = decode(lencode);
            if (symbol < 16) {
                lengths[index++] = static_cast<short>(symbol);
            } else {
                short len = 0;
                if (symbol == 16) {
                    if (index == 0) fail("a repeat with nothing before it");
                    len = lengths[index - 1];
                    symbol = 3 + bits(2);
                } else if (symbol == 17) {
                    symbol = 3 + bits(3);
                } else {
                    symbol = 11 + bits(7);
                }
                if (index + symbol > nlen + ndist) fail("too many lengths");
                while (symbol--) lengths[index++] = len;
            }
        }
        if (lengths[256] == 0) fail("no end of block");
        if (!build(lencode, lengths, nlen)) fail("the literal and length code");
        if (!build(distcode, lengths + nlen, ndist)) fail("the distance code");
        codes(lencode, distcode);
    }

    const unsigned char* in_;
    std::size_t n_, pos_ = 0, limit_;
    int bitbuf_ = 0, bitcnt_ = 0;
    std::string out_;
};

}  // namespace

std::string inflateZlib(const unsigned char* data, std::size_t size, std::size_t limit) {
    if (size < 6) throw std::runtime_error("compressed data damaged: too short");
    const unsigned cmf = data[0], flg = data[1];
    if ((cmf & 0x0F) != 8 || ((cmf << 8) | flg) % 31 != 0)
        throw std::runtime_error("compressed data damaged: not a zlib stream");
    if (flg & 0x20) throw std::runtime_error("compressed data: a preset dictionary, which it does not take");
    Inflater inf(data + 2, size - 2, limit);
    std::string out = inf.run();
    // the Adler-32 of what it holds, after the deflate data (whole bytes)
    const std::size_t at = 2 + inf.consumed();
    if (at + 4 <= size) {
        std::uint32_t a = 1, b = 0;
        for (std::size_t i = 0; i < out.size();) {
            // 5552 bytes at most before the sums can pass 32 bits
            const std::size_t end = std::min(out.size(), i + 5552);
            for (; i < end; ++i) {
                a += static_cast<unsigned char>(out[i]);
                b += a;
            }
            a %= 65521u;
            b %= 65521u;
        }
        const std::uint32_t want = (static_cast<std::uint32_t>(data[at]) << 24) | (data[at + 1] << 16) |
                                   (data[at + 2] << 8) | data[at + 3];
        if (((b << 16) | a) != want) throw std::runtime_error("compressed data damaged: its checksum does not match");
    }
    return out;
}

}  // namespace io
