#include "draw/Font.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace draw {

namespace {

void put16(std::string& s, unsigned v) { s += char((v >> 8) & 0xff); s += char(v & 0xff); }
void put32(std::string& s, std::uint32_t v) { put16(s, v >> 16); put16(s, v & 0xffff); }
void set16(std::string& s, std::size_t o, unsigned v) { s[o] = char((v >> 8) & 0xff); s[o + 1] = char(v & 0xff); }
void set32(std::string& s, std::size_t o, std::uint32_t v) { set16(s, o, v >> 16); set16(s, o + 2, v & 0xffff); }

std::uint32_t checksum(const std::string& t) {
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < t.size(); i += 4) {
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 4; ++k)
            v = (v << 8) | (i + k < t.size() ? static_cast<unsigned char>(t[i + k]) : 0u);
        sum += v;
    }
    return sum;
}

// composite glyph flags
constexpr unsigned ARG_WORDS = 0x1, XY_VALUES = 0x2, HAVE_SCALE = 0x8, MORE = 0x20,
                   XY_SCALE = 0x40, TWO_BY_TWO = 0x80, HAVE_INSTR = 0x100;

}  // namespace

std::vector<std::uint32_t> utf8(const std::string& s) {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (n < 0 || i + static_cast<std::size_t>(n) >= s.size() + (n == 0 ? 1 : 0)) {
            if (n != 0) { out.push_back(c); ++i; continue; }
        }
        std::uint32_t cp = n == 0 ? c : n == 1 ? (c & 0x1f) : n == 2 ? (c & 0x0f) : (c & 0x07);
        bool ok = true;
        for (int k = 1; k <= n; ++k) {
            if (i + k >= s.size() || (static_cast<unsigned char>(s[i + k]) & 0xc0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3f);
        }
        if (!ok) { out.push_back(c); ++i; continue; }
        out.push_back(cp);
        i += static_cast<std::size_t>(n) + 1;
    }
    return out;
}

std::uint16_t Font::u16(std::size_t o) const {
    if (o + 2 > n_) throw std::runtime_error("font " + name_ + ": read past its end");
    return static_cast<std::uint16_t>((d_[o] << 8) | d_[o + 1]);
}

std::uint32_t Font::u32(std::size_t o) const {
    return (static_cast<std::uint32_t>(u16(o)) << 16) | u16(o + 2);
}

std::uint32_t Font::at(const char* tag) const {
    auto it = tab_.find(tag);
    if (it == tab_.end()) throw std::runtime_error("font " + name_ + ": no " + tag + " table");
    return it->second.first;
}

std::uint32_t Font::len(const char* tag) const {
    auto it = tab_.find(tag);
    return it == tab_.end() ? 0 : it->second.second;
}

Font::Font(const unsigned char* data, std::size_t size, std::string name)
    : d_(data), n_(size), name_(std::move(name)) {
    const unsigned ntab = u16(4);
    for (unsigned i = 0; i < ntab; ++i) {
        const std::size_t r = 12 + 16 * i;
        std::string tag(reinterpret_cast<const char*>(d_ + r), 4);
        const std::uint32_t off = u32(r + 8), ln = u32(r + 12);
        if (static_cast<std::size_t>(off) + ln > n_) throw std::runtime_error("font " + name_ + ": table past its end");
        tab_[tag] = {off, ln};
    }
    for (const char* t : {"head", "hhea", "hmtx", "maxp", "loca", "glyf", "cmap"}) at(t);
    const std::uint32_t head = at("head");
    upem_ = u16(head + 18);
    bx0_ = s16(head + 36); by0_ = s16(head + 38); bx1_ = s16(head + 40); by1_ = s16(head + 42);
    locFmt_ = s16(head + 50);
    const std::uint32_t hhea = at("hhea");
    ascent_ = s16(hhea + 4);
    descent_ = s16(hhea + 6);
    numHM_ = u16(hhea + 34);
    numGlyphs_ = u16(at("maxp") + 4);
    // the Unicode cmap: full (3,10 format 12), else BMP (3,1 or 0,x format 4)
    const std::uint32_t cm = at("cmap");
    const unsigned nsub = u16(cm + 2);
    int best = 0;
    for (unsigned i = 0; i < nsub; ++i) {
        const unsigned pid = u16(cm + 4 + 8 * i), eid = u16(cm + 6 + 8 * i);
        const std::uint32_t off = cm + u32(cm + 8 + 8 * i);
        const unsigned fmt = u16(off);
        int score = 0;
        if (fmt == 12 && ((pid == 3 && eid == 10) || pid == 0)) score = 3;
        else if (fmt == 4 && ((pid == 3 && eid == 1) || pid == 0)) score = 2;
        if (score > best) { best = score; cmap_ = off; cmapFmt_ = static_cast<int>(fmt); }
    }
    if (best == 0) throw std::runtime_error("font " + name_ + ": no Unicode cmap");
}

int Font::glyph(std::uint32_t c) const {
    if (cmapFmt_ == 12) {
        const std::uint32_t ng = u32(cmap_ + 12);
        std::uint32_t lo = 0, hi = ng;
        while (lo < hi) {
            const std::uint32_t mid = (lo + hi) / 2, g = cmap_ + 16 + 12 * mid;
            const std::uint32_t s = u32(g), e = u32(g + 4);
            if (c < s) hi = mid;
            else if (c > e) lo = mid + 1;
            else return static_cast<int>(u32(g + 8) + (c - s));
        }
        return 0;
    }
    if (c > 0xffff) return 0;
    const unsigned segX2 = u16(cmap_ + 6);
    const std::uint32_t ends = cmap_ + 14, starts = ends + segX2 + 2, deltas = starts + segX2,
                        ranges = deltas + segX2;
    for (unsigned i = 0; i < segX2; i += 2) {
        if (c > u16(ends + i)) continue;
        const unsigned s = u16(starts + i);
        if (c < s) return 0;
        const unsigned delta = u16(deltas + i), ro = u16(ranges + i);
        if (ro == 0) return static_cast<int>((c + delta) & 0xffff);
        const unsigned g = u16(ranges + i + ro + 2 * (c - s));
        return g == 0 ? 0 : static_cast<int>((g + delta) & 0xffff);
    }
    return 0;
}

int Font::advance(int gid) const {
    if (gid < 0 || gid >= numGlyphs_) gid = 0;
    const std::uint32_t hm = at("hmtx");
    return u16(hm + 4 * static_cast<std::uint32_t>(std::min(gid, numHM_ - 1)));
}

bool Font::glyphData(int gid, std::uint32_t& off, std::uint32_t& size) const {
    if (gid < 0 || gid >= numGlyphs_) return false;
    const std::uint32_t loca = at("loca"), g = static_cast<std::uint32_t>(gid);
    std::uint32_t a, b;
    if (locFmt_) { a = u32(loca + 4 * g); b = u32(loca + 4 * g + 4); }
    else { a = 2u * u16(loca + 2 * g); b = 2u * u16(loca + 2 * g + 2); }
    if (b <= a) return false;
    off = at("glyf") + a;
    size = b - a;
    return true;
}

bool Font::glyphBox(int gid, int& x0, int& y0, int& x1, int& y1) const {
    std::uint32_t o, sz;
    if (!glyphData(gid, o, sz) || sz < 10) return false;
    x0 = s16(o + 2); y0 = s16(o + 4); x1 = s16(o + 6); y1 = s16(o + 8);
    return true;
}

std::vector<Contour> Font::outline(int gid) const {
    std::vector<Contour> out;
    const double id[6] = {1, 0, 0, 1, 0, 0};
    outlineInto(gid, id, out, 0);
    return out;
}

void Font::outlineInto(int gid, const double m[6], std::vector<Contour>& out, int depth) const {
    std::uint32_t o, sz;
    if (depth > 8 || !glyphData(gid, o, sz)) return;
    const int nc = s16(o);
    if (nc >= 0) {
        std::vector<int> ends(static_cast<std::size_t>(nc));
        for (int i = 0; i < nc; ++i) ends[static_cast<std::size_t>(i)] = u16(o + 10 + 2 * static_cast<std::uint32_t>(i));
        const int np = nc ? ends.back() + 1 : 0;
        std::uint32_t p = o + 10 + 2 * static_cast<std::uint32_t>(nc);
        p += 2 + u16(p);                          // the instructions
        std::vector<unsigned char> fl;
        fl.reserve(static_cast<std::size_t>(np));
        while (static_cast<int>(fl.size()) < np) {
            const unsigned char f = d_[p++];
            fl.push_back(f);
            if (f & 8) { unsigned r = d_[p++]; while (r-- && static_cast<int>(fl.size()) < np) fl.push_back(f); }
        }
        std::vector<int> xs(static_cast<std::size_t>(np)), ys(static_cast<std::size_t>(np));
        int v = 0;
        for (int i = 0; i < np; ++i) {
            const unsigned char f = fl[static_cast<std::size_t>(i)];
            if (f & 2) { const int dx = d_[p++]; v += (f & 16) ? dx : -dx; }
            else if (!(f & 16)) { v += s16(p); p += 2; }
            xs[static_cast<std::size_t>(i)] = v;
        }
        v = 0;
        for (int i = 0; i < np; ++i) {
            const unsigned char f = fl[static_cast<std::size_t>(i)];
            if (f & 4) { const int dy = d_[p++]; v += (f & 32) ? dy : -dy; }
            else if (!(f & 32)) { v += s16(p); p += 2; }
            ys[static_cast<std::size_t>(i)] = v;
        }
        int s = 0;
        for (int c = 0; c < nc; ++c) {
            Contour ct;
            for (int i = s; i <= ends[static_cast<std::size_t>(c)]; ++i) {
                const double x = xs[static_cast<std::size_t>(i)], y = ys[static_cast<std::size_t>(i)];
                ct.push_back({m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5],
                              (fl[static_cast<std::size_t>(i)] & 1) != 0});
            }
            s = ends[static_cast<std::size_t>(c)] + 1;
            if (!ct.empty()) out.push_back(std::move(ct));
        }
        return;
    }
    std::uint32_t p = o + 10;
    for (;;) {
        const unsigned f = u16(p), g = u16(p + 2);
        p += 4;
        double dx, dy;
        if (f & ARG_WORDS) { dx = s16(p); dy = s16(p + 2); p += 4; }
        else { dx = static_cast<signed char>(d_[p]); dy = static_cast<signed char>(d_[p + 1]); p += 2; }
        if (!(f & XY_VALUES)) dx = dy = 0;        // point matching: not used by these fonts
        double a = 1, b = 0, c = 0, d = 1;
        if (f & HAVE_SCALE) { a = d = s16(p) / 16384.0; p += 2; }
        else if (f & XY_SCALE) { a = s16(p) / 16384.0; d = s16(p + 2) / 16384.0; p += 4; }
        else if (f & TWO_BY_TWO) { a = s16(p) / 16384.0; b = s16(p + 2) / 16384.0; c = s16(p + 4) / 16384.0; d = s16(p + 6) / 16384.0; p += 8; }
        const double mm[6] = {m[0] * a + m[2] * b, m[1] * a + m[3] * b,
                              m[0] * c + m[2] * d, m[1] * c + m[3] * d,
                              m[0] * dx + m[2] * dy + m[4], m[1] * dx + m[3] * dy + m[5]};
        outlineInto(static_cast<int>(g), mm, out, depth + 1);
        if (!(f & MORE)) break;
    }
}

std::string Font::subset(const std::map<std::uint32_t, int>& chars, std::map<int, int>& newId, bool bare) const {
    // the glyphs: .notdef, those used, and the parts of composites
    std::set<int> want{0};
    std::vector<int> todo;
    for (const auto& [c, g] : chars) todo.push_back(g);
    while (!todo.empty()) {
        const int g = todo.back();
        todo.pop_back();
        if (!want.insert(g).second && g != 0) continue;
        std::uint32_t o, sz;
        if (!glyphData(g, o, sz) || s16(o) >= 0) continue;
        std::uint32_t p = o + 10;
        for (;;) {
            const unsigned f = u16(p);
            const int part = u16(p + 2);
            if (!want.count(part)) todo.push_back(part);
            p += 4 + ((f & ARG_WORDS) ? 4 : 2);
            p += (f & HAVE_SCALE) ? 2 : (f & XY_SCALE) ? 4 : (f & TWO_BY_TWO) ? 8 : 0;
            if (!(f & MORE)) break;
        }
    }
    newId.clear();
    std::vector<int> order(want.begin(), want.end());   // sorted, 0 first
    for (std::size_t i = 0; i < order.size(); ++i) newId[order[i]] = static_cast<int>(i);
    const unsigned ng = static_cast<unsigned>(order.size());

    // glyf without hinting instructions (the subset has no fpgm to run them),
    // composites pointing to the new numbers; loca long
    std::string glyf, loca;
    for (int g : order) {
        put32(loca, static_cast<std::uint32_t>(glyf.size()));
        std::uint32_t o, sz;
        if (!glyphData(g, o, sz)) continue;
        std::string gl(reinterpret_cast<const char*>(d_ + o), sz);
        const int nc = s16(o);
        if (nc >= 0) {
            const std::size_t ip = 10 + 2 * static_cast<std::size_t>(nc);
            const unsigned il = u16(o + ip);
            gl.erase(ip + 2, il);
            set16(gl, ip, 0);
        } else {
            std::size_t p = 10, last = 0;
            for (;;) {
                const unsigned f = u16(o + p);
                set16(gl, p + 2, static_cast<unsigned>(newId[u16(o + p + 2)]));
                last = p;
                p += 4 + ((f & ARG_WORDS) ? 4 : 2);
                p += (f & HAVE_SCALE) ? 2 : (f & XY_SCALE) ? 4 : (f & TWO_BY_TWO) ? 8 : 0;
                if (!(f & MORE)) break;
            }
            const unsigned f = u16(o + last);
            if (f & HAVE_INSTR) { set16(gl, last, f & ~HAVE_INSTR); gl.resize(p); }
        }
        while (gl.size() % 4) gl += '\0';
        glyf += gl;
    }
    put32(loca, static_cast<std::uint32_t>(glyf.size()));

    std::string hmtx;
    const std::uint32_t hm = at("hmtx");
    for (int g : order) {
        const std::uint32_t gi = static_cast<std::uint32_t>(std::min(g, numHM_ - 1));
        put16(hmtx, u16(hm + 4 * gi));
        const std::uint32_t lsb = g < numHM_ ? hm + 4 * static_cast<std::uint32_t>(g) + 2
                                             : hm + 4 * static_cast<std::uint32_t>(numHM_) + 2 * static_cast<std::uint32_t>(g - numHM_);
        put16(hmtx, u16(lsb));
    }
    auto copy = [&](const char* t) { return std::string(reinterpret_cast<const char*>(d_ + at(t)), len(t)); };
    std::string head = copy("head"), hhea = copy("hhea"), maxp = copy("maxp");
    set32(head, 8, 0);                           // checkSumAdjustment, set below
    set16(head, 50, 1);                          // loca long
    set16(hhea, 34, ng);
    set16(maxp, 4, ng);
    // cmap: format 4 (3,1), a segment a character of the BMP
    std::vector<std::pair<unsigned, unsigned>> cm;
    for (const auto& [c, g] : chars)
        if (c < 0xffff) cm.push_back({c, static_cast<unsigned>(newId[g])});
    const unsigned seg = static_cast<unsigned>(cm.size()) + 1;
    std::string sub;
    put16(sub, 4); put16(sub, 16 + 8 * seg); put16(sub, 0);
    put16(sub, 2 * seg);
    unsigned pw = 1, lg = 0;
    while (pw * 2 <= seg) { pw *= 2; ++lg; }
    put16(sub, 2 * pw); put16(sub, lg); put16(sub, 2 * seg - 2 * pw);
    for (const auto& e : cm) put16(sub, e.first);
    put16(sub, 0xffff);
    put16(sub, 0);
    for (const auto& e : cm) put16(sub, e.first);
    put16(sub, 0xffff);
    for (const auto& e : cm) put16(sub, (e.second - e.first) & 0xffff);
    put16(sub, 1);
    for (unsigned i = 0; i < seg; ++i) put16(sub, 0);
    std::string cmap;
    put16(cmap, 0); put16(cmap, 1); put16(cmap, 3); put16(cmap, 1); put32(cmap, 12);
    cmap += sub;
    std::string post;
    put32(post, 0x00030000);
    {
        const std::uint32_t po = at("post");
        for (std::uint32_t i = 4; i < 32; i += 2) put16(post, len("post") >= 32 ? u16(po + i) : 0);
    }
    std::map<std::string, std::string> t{{"cmap", cmap}, {"glyf", glyf}, {"head", head},
                                         {"hhea", hhea}, {"hmtx", hmtx}, {"loca", loca},
                                         {"maxp", maxp}, {"post", post}};
    if (len("name")) t["name"] = copy("name");
    if (len("OS/2")) t["OS/2"] = copy("OS/2");
    if (bare) for (const char* tag : {"cmap", "name", "OS/2", "post"}) t.erase(tag);
    const unsigned nt = static_cast<unsigned>(t.size());
    std::string f;
    put32(f, 0x00010000); put16(f, nt);
    unsigned p2 = 1, l2 = 0;
    while (p2 * 2 <= nt) { p2 *= 2; ++l2; }
    put16(f, 16 * p2); put16(f, l2); put16(f, 16 * nt - 16 * p2);
    std::uint32_t off = 12 + 16 * nt;
    std::size_t headAt = 0;
    std::string body;
    for (const auto& [tag, data] : t) {
        f += tag;
        put32(f, checksum(data));
        put32(f, off);
        put32(f, static_cast<std::uint32_t>(data.size()));
        if (tag == "head") headAt = off;
        std::string d2 = data;
        while (d2.size() % 4) d2 += '\0';
        body += d2;
        off += static_cast<std::uint32_t>(d2.size());
    }
    f += body;
    set32(f, headAt + 8, 0xB1B0AFBAu - checksum(f));
    return f;
}

}  // namespace draw
