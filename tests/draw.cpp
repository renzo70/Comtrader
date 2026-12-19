// draw/: the font read from its bytes, its subset read back, deflate
// undone by an inflater written here, the PNG's chunks and the PDF's cross-reference checked, and a
// figure drawn the same in the three formats' sizes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "draw/Canvas.hpp"
#include "draw/Deflate.hpp"
#include "draw/Font.hpp"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

namespace {

std::string slurp(const char* p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

// a zlib stream of fixed-code blocks, undone
struct In {
    const std::string& s;
    std::size_t pos = 2;
    int bit = 0;
    unsigned get(int n) {
        unsigned v = 0;
        for (int i = 0; i < n; ++i) {
            const unsigned b = (static_cast<unsigned char>(s[pos]) >> bit) & 1u;
            v |= b << i;
            if (++bit == 8) { bit = 0; ++pos; }
        }
        return v;
    }
};

// a canonical Huffman code from its lengths, read a bit at a time
struct Huff {
    std::vector<int> len;
    int get(In& in) const {
        unsigned c = 0, first = 0;
        for (int l = 1; l <= 15; ++l) {
            c = (c << 1) | in.get(1);
            unsigned n = 0;
            for (std::size_t i = 0; i < len.size(); ++i)
                if (len[i] == l) { if (c == first + n) return static_cast<int>(i); ++n; }
            first = (first + n) << 1;
        }
        return -1;
    }
};

bool inflate(const std::string& z, std::string& out) {
    static const unsigned LB[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int LE[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const unsigned DB[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int DE[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    if (z.size() < 6 || ((static_cast<unsigned char>(z[0]) << 8) | static_cast<unsigned char>(z[1])) % 31) return false;
    In in{z};
    for (;;) {
        const unsigned last = in.get(1), type = in.get(2);
        if (type != 2) return false;
        const std::size_t nl = in.get(5) + 257, nd = in.get(5) + 1, nc = in.get(4) + 4;
        static const int ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        Huff cl{std::vector<int>(19)}, lit, dst;
        for (std::size_t i = 0; i < nc; ++i) cl.len[static_cast<std::size_t>(ORDER[i])] = static_cast<int>(in.get(3));
        while (lit.len.size() < nl + nd) {
            const int s = cl.get(in);
            if (s < 0 || (s == 16 && lit.len.empty())) return false;
            const int v = s < 16 ? s : s == 16 ? lit.len.back() : 0;
            const unsigned n = s < 16 ? 1 : s == 16 ? 3 + in.get(2) : s == 17 ? 3 + in.get(3) : 11 + in.get(7);
            lit.len.insert(lit.len.end(), n, v);
        }
        dst.len.assign(lit.len.begin() + static_cast<long>(nl), lit.len.end());
        lit.len.resize(nl);
        for (;;) {
            const int v = lit.get(in);
            if (v < 0) return false;
            if (v < 256) { out += char(v); continue; }
            if (v == 256) break;
            const int li = v - 257;
            const unsigned len = LB[li] + in.get(LE[li]);
            const int di = dst.get(in);
            if (di < 0 || di > 29) return false;
            const unsigned dist = DB[di] + in.get(DE[di]);
            if (dist > out.size()) return false;
            const std::size_t from = out.size() - dist;
            for (unsigned k = 0; k < len; ++k) out += out[from + k];
        }
        if (last) break;
    }
    if (in.bit) { in.bit = 0; ++in.pos; }
    std::uint32_t a = 1, b = 0;
    for (unsigned char c : out) { a = (a + c) % 65521; b = (b + a) % 65521; }
    std::uint32_t want = 0;
    for (int k = 0; k < 4; ++k) want = (want << 8) | static_cast<unsigned char>(z[in.pos + k]);
    return want == ((b << 16) | a);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: test_draw SANS.ttf MONO.ttf\n"); return 2; }
    const std::string sansB = slurp(argv[1]), monoB = slurp(argv[2]);
    const draw::Font sans(reinterpret_cast<const unsigned char*>(sansB.data()), sansB.size(), "DejaVuSans");
    const draw::Font mono(reinterpret_cast<const unsigned char*>(monoB.data()), monoB.size(), "JetBrainsMono-Regular");

    // the font: glyphs, advances, boxes, outlines (a composite too)
    CHECK(sans.unitsPerEm() == 2048 && mono.unitsPerEm() == 1000);
    const int gA = sans.glyph('A');
    CHECK(gA > 0 && sans.glyph(0x2191) > 0 && sans.glyph(0x10ffff) == 0);
    CHECK(sans.advance(gA) > 1000 && sans.advance(gA) < 1600);
    int x0, y0, x1, y1;
    CHECK(sans.glyphBox(gA, x0, y0, x1, y1) && y0 == 0 && y1 > 1400);
    CHECK(!sans.glyphBox(sans.glyph(' '), x0, y0, x1, y1));
    CHECK(sans.outline(sans.glyph('o')).size() == 2);           // a ring
    CHECK(sans.outline(sans.glyph(0xe9)).size() >= 2);          // e + acute: a composite
    // every digit as wide in the monospaced font
    for (char c = '0'; c <= '9'; ++c) CHECK(mono.advance(mono.glyph(static_cast<unsigned char>(c))) == mono.advance(mono.glyph('0')));
    CHECK(draw::utf8("a\xe2\x86\x91\xc3\xa9") == (std::vector<std::uint32_t>{'a', 0x2191, 0xe9}));

    // the subset: read back, the same characters, the same widths
    std::map<std::uint32_t, int> chars{{'A', gA}, {0xe9, sans.glyph(0xe9)}, {0x2191, sans.glyph(0x2191)}};
    std::map<int, int> nid;
    const std::string sub = sans.subset(chars, nid);
    const draw::Font back(reinterpret_cast<const unsigned char*>(sub.data()), sub.size(), "sub");
    CHECK(sub.size() < 20000);
    for (const auto& [c, g] : chars) {
        CHECK(back.glyph(c) == nid[g]);
        CHECK(back.advance(back.glyph(c)) == sans.advance(g));
        CHECK(back.outline(back.glyph(c)).size() == sans.outline(g).size());
    }
    CHECK(back.glyph('B') == 0);

    // deflate, undone
    std::string text;
    for (int i = 0; i < 20000; ++i) text += "0 0 m 100.5 " + std::to_string(i % 97) + " l\n";
    for (int i = 0; i < 3000; ++i) text += char((i * 7919) & 0xff);
    std::string back2;
    const std::string z = draw::zlibCompress(text);
    CHECK(inflate(z, back2) && back2 == text);
    CHECK(z.size() < text.size() / 5);
    std::string empty;
    CHECK(inflate(draw::zlibCompress(""), empty) && empty.empty());

    // codes over 15 bits cut down, and several blocks
    {
        std::string deep;
        unsigned f0 = 1, f1 = 1;
        for (int k = 0; k < 24; ++k) { deep.append(f0, char('A' + k)); const unsigned f = f0 + f1; f0 = f1; f1 = f; }
        std::string mixed(deep.size(), ' ');
        for (std::size_t i = 0; i < deep.size(); ++i) mixed[i] = deep[(i * 7919) % deep.size()];
        std::string u;
        CHECK(inflate(draw::zlibCompress(mixed), u) && u == mixed);
    }
    // bare: nothing a PDF has elsewhere
    {
        std::map<int, int> n2;
        const std::string b = sans.subset(chars, n2, true);
        CHECK(b.size() < sub.size() && n2 == nid && b.find("OS/2") == std::string::npos && b.find("glyf") != std::string::npos);
    }

    // a trace of many more samples than the page can show: far fewer points
    // in the file, its peaks kept, and every point when asked
    {
        auto pdf = [&](bool every) {
            draw::Context c(draw::Format::Svg, 200, 100, draw::Fonts{&sans, &mono});
            c.set_every_point(every);
            for (int i = 0; i < 200000; ++i) {
                double y = 50 + 20 * std::sin(i * 1e-4) + 3 * std::sin(i * 0.7);
                if (i == 123456) y = 5;
                c.line_to(i * 1e-3, y);
            }
            c.stroke();
            c.move_to(0, 90); c.line_to(200, 90);
            for (int i = 0; i < 100; ++i) c.line_to(200 - i, 90);    // back over itself
            c.stroke();
            return c.bytes();
        };
        const std::string few = pdf(false), all = pdf(true);
        CHECK(std::count(all.begin(), all.end(), 'L') >= 200000 && std::count(few.begin(), few.end(), 'L') < 9000);
        CHECK(few.find("L123.46 5 ") != std::string::npos);
        CHECK(few.find("M0 90 L200 90 L101 90") != std::string::npos);
    }

    // one figure in the three formats
    for (draw::Format f : {draw::Format::Png, draw::Format::Pdf, draw::Format::Svg}) {
        const bool png = f == draw::Format::Png;
        draw::Context cr(f, png ? 300 : 100, png ? 150 : 50, draw::Fonts{&sans, &mono});
        if (png) cr.scale(3, 3);
        cr.set_source_rgb(1, 1, 1);
        cr.paint();
        cr.set_source_rgb(0.8, 0.1, 0.1);
        cr.set_line_width(1.2);
        cr.set_line_join(draw::Join::Round);
        cr.move_to(5, 40);
        for (int i = 0; i <= 90; ++i) cr.line_to(5 + i, 25 - 15 * std::sin(i / 7.0));
        cr.stroke();
        cr.save();
        cr.rectangle(0, 0, 50, 50);
        cr.clip();
        cr.set_source_rgba(0, 0, 1, 0.5);
        cr.arc(50, 25, 10, 0, 2 * M_PI);
        cr.fill();
        cr.restore();
        cr.set_dash({2, 1}, 0);
        cr.rectangle(2, 2, 96, 46);
        cr.stroke();
        cr.unset_dash();
        cr.set_font(draw::FontId::Sans);
        cr.set_font_size(8);
        draw::TextExtents e;
        cr.get_text_extents("A\xe2\x86\x91", e);
        CHECK(e.x_advance > 8 && e.height > 4 && e.y_bearing < 0);
        cr.move_to(10, 45);
        cr.show_text("A\xe2\x86\x91 & <b>");
        cr.save();
        cr.move_to(95, 40);
        cr.rotate(-M_PI / 2);
        cr.set_font(draw::FontId::Mono);
        cr.show_text("-200");
        cr.restore();
        cr.set_creation_time(946684800);
        const std::string b = cr.bytes();
        if (png) {
            CHECK(b.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0);
            // the chunks and their checksums; the pixels undone
            std::size_t p = 8;
            std::string idat;
            int w = 0, h = 0, chunks = 0;
            while (p + 12 <= b.size()) {
                auto u32 = [&](std::size_t o) { std::uint32_t v = 0; for (int k = 0; k < 4; ++k) v = (v << 8) | static_cast<unsigned char>(b[o + k]); return v; };
                const std::uint32_t n = u32(p);
                const std::string type = b.substr(p + 4, 4);
                CHECK(draw::crc32(reinterpret_cast<const unsigned char*>(b.data() + p + 4), n + 4) == u32(p + 8 + n));
                if (type == "IHDR") { w = static_cast<int>(u32(p + 8)); h = static_cast<int>(u32(p + 12)); }
                if (type == "IDAT") idat += b.substr(p + 8, n);
                p += 12 + n;
                ++chunks;
            }
            CHECK(chunks == 3 && w == 300 && h == 150 && p == b.size());
            std::string raw;
            CHECK(inflate(idat, raw) && raw.size() == static_cast<std::size_t>(h) * (3 * w + 1));
        } else if (f == draw::Format::Pdf) {
            CHECK(b.compare(0, 8, "%PDF-1.5") == 0);
            CHECK(b.find("/CreationDate (D:20000101000000Z)") != std::string::npos);
            CHECK(b.find("+DejaVuSans") != std::string::npos && b.find("+JetBrainsMono-Regular") != std::string::npos);
            CHECK(b.find("/ca 0.5 /CA 0.5") != std::string::npos);
            // every object where the cross-reference says
            const std::size_t x = b.rfind("startxref\n");
            const std::size_t xr = std::stoul(b.substr(x + 10));
            CHECK(b.compare(xr, 4, "xref") == 0);
            const std::size_t n = std::stoul(b.substr(xr + 7));
            for (std::size_t i = 1; i < n; ++i) {
                const std::size_t off = std::stoul(b.substr(xr + 7 + b.substr(xr + 7).find('\n') + 1 + 20 * i, 10));
                CHECK(b.compare(off, std::to_string(i).size() + 6, std::to_string(i) + " 0 obj") == 0);
            }
        } else {
            CHECK(b.find("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100pt\"") != std::string::npos);
            CHECK(b.find("@font-face{font-family:ct-sans;src:url(data:font/ttf;base64,") != std::string::npos);
            CHECK(b.find(">A\xe2\x86\x91 &amp; &lt;b&gt;</text>") != std::string::npos);
            CHECK(b.find("stroke-dasharray=\"2 1\"") != std::string::npos);
            CHECK(b.find("clip-path=\"url(#c0)\"") != std::string::npos);
            CHECK(b.find("matrix(0 -1 1 0 95 40)") != std::string::npos);
        }
    }
    // pixels for a canvas: bars (an envelope) give what the same rectangles
    // give through the general fill, and drawing over pixels keeps them
    {
        const draw::Fonts fonts{&sans, &mono};
        std::vector<double> top, bot;
        for (int k = 0; k < 60; ++k) {
            const double m = 30 + 20 * std::sin(k * 0.21);
            top.push_back(m - 3.3 - (k % 7) * 0.9);
            bot.push_back(m + 2.7 + (k % 5) * 1.1);
        }
        top[17] = bot[17] = std::nan("");
        std::vector<unsigned char> a, b;
        for (int pass = 0; pass < 2; ++pass) {
            draw::Context c(draw::Format::Png, 80, 60, fonts);
            c.scale(1.5, 1.5);              // bars of 1.5 px: some share a pixel column
            c.set_source_rgba(0.1, 0.4, 0.9, 0.8);
            c.rectangle(4, 4, 40, 30);
            c.clip();
            if (pass == 0) {
                c.fill_bars(5.25, 1.0 / 1.5, top, bot);
            } else {
                for (std::size_t k = 0; k < top.size(); ++k)
                    if (bot[k] >= top[k]) c.rectangle(5.25 + k / 1.5, top[k], 1.0 / 1.5, bot[k] - top[k]);
                c.fill();
            }
            c.rgba(pass == 0 ? a : b);
        }
        int worst = 0;
        for (std::size_t i = 0; i < a.size(); ++i) worst = std::max(worst, std::abs(a[i] - b[i]));
        CHECK(a.size() == 80u * 60u * 4u && worst <= 3);
        std::vector<unsigned char> keep = a;
        draw::Context over(draw::Format::Png, 80, 60, fonts);
        over.set_source_rgb(0, 0, 0);
        over.rectangle(0, 0, 2, 2);
        over.fill();
        over.rgba(a, true);
        CHECK(a[0] == 0 && a[3] == 255 && std::equal(a.begin() + 80 * 4 * 10, a.end(), keep.begin() + 80 * 4 * 10));
    }

    {
        // strokes and shapes anywhere, at any scale, in and out of a clip:
        // nothing is written outside (a canvas of one colour keeps it there)
        unsigned seed = 7;
        auto rnd = [&](double a, double b) { seed = seed * 1103515245u + 12345u; return a + (b - a) * ((seed >> 8) & 0xffff) / 65535.0; };
        std::vector<unsigned char> px;
        for (int k = 0; k < 400; ++k) {
            draw::Context c(draw::Format::Png, 90, 70, {&sans, &sans});
            c.rectangle(20, 15, 50, 40);
            c.clip();
            c.set_source_rgba(0, 0, 0, 1);
            c.set_line_width(rnd(0.3, 6));
            c.set_line_join(k % 2 ? draw::Join::Round : draw::Join::Miter);
            c.move_to(rnd(-200, 300), rnd(-200, 300));
            for (int i = 0; i < 12; ++i) c.line_to(rnd(-1, 1) * std::pow(10.0, rnd(-9, 3)) + 20, rnd(-1, 1) * std::pow(10.0, rnd(-9, 3)) + 15);
            if (k % 3) c.stroke(); else c.fill();
            c.rgba(px);
            bool out = false;
            for (int y = 0; y < 70; ++y)
                for (int x = 0; x < 90; ++x)
                    if ((x < 20 || x >= 70 || y < 15 || y >= 55) && px[4 * static_cast<std::size_t>(y * 90 + x)] != 255) out = true;
            CHECK(!out);
        }
        // a grid is the same drawn line by line or as one figure, and a bar
        // to a pixel covers the part of each pixel it reaches
        draw::Context g(draw::Format::Png, 40, 30, {&sans, &sans});
        g.set_source_rgba(0, 0, 0, 1);
        g.set_line_width(1);
        g.move_to(10.5, 0); g.line_to(10.5, 30); g.move_to(0, 20.25); g.line_to(40, 20.25);
        g.stroke();
        g.fill_bars(25, 1, {5.25, 8.0, 12.2}, {9.5, 8.5, 12.7});
        g.rgba(px);
        auto at = [&](int x, int y) { return static_cast<int>(px[4 * static_cast<std::size_t>(y * 40 + x)]); };
        CHECK(at(10, 3) == 0 && at(9, 3) == 255 && at(11, 3) == 255);
        CHECK(std::abs(at(3, 19) - 191) <= 1 && std::abs(at(3, 20) - 64) <= 1);
        CHECK(std::abs(at(25, 5) - 64) <= 1 && at(25, 6) == 0 && at(25, 8) == 0 && std::abs(at(25, 9) - 128) <= 1 && at(25, 10) == 255);
        CHECK(std::abs(at(26, 8) - 128) <= 1 && at(26, 7) == 255 && at(26, 9) == 255 && std::abs(at(27, 12) - 128) <= 1);
    }

    if (fails) { std::printf("%d failure(s)\n", fails); return 1; }
    std::printf("draw: font, subset, deflate, PNG, PDF, SVG, RGBA, bars  ok\n");
    return 0;
}
