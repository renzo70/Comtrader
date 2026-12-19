// A TrueType font read from its bytes: what a figure needs of it -- the
// glyph of a character, its advance and ink box, its outline, and a subset
// with only the glyphs used, to embed in a PDF or an SVG. No FreeType: the
// tables are read directly (cmap 4/12, head, hhea, hmtx, maxp, loca, glyf).
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace draw {

struct GlyphPoint { double x, y; bool on; };
using Contour = std::vector<GlyphPoint>;

class Font {
public:
    Font(const unsigned char* data, std::size_t size, std::string name);

    const std::string& name() const { return name_; }
    int unitsPerEm() const { return upem_; }
    int ascent() const { return ascent_; }
    int descent() const { return descent_; }
    void bbox(int& x0, int& y0, int& x1, int& y1) const { x0 = bx0_; y0 = by0_; x1 = bx1_; y1 = by1_; }

    // 0 (.notdef) when the font does not have it
    int glyph(std::uint32_t codepoint) const;
    int advance(int gid) const;
    // its ink box in font units; false for an empty glyph (a space)
    bool glyphBox(int gid, int& x0, int& y0, int& x1, int& y1) const;
    // its contours in font units, y up, composites resolved
    std::vector<Contour> outline(int gid) const;

    // A font with the glyphs given (and .notdef, and the parts of the
    // composites), renumbered from 1 in the order of `gids` sorted; its cmap
    // maps the characters given. `newId` maps an old glyph to its new number.
    // bare: without the tables a PDF has no use for (it has the widths and
    // the meaning of each number in objects of its own): cmap, name, OS/2, post.
    std::string subset(const std::map<std::uint32_t, int>& chars,
                       std::map<int, int>& newId, bool bare = false) const;

private:
    const unsigned char* d_;
    std::size_t n_;
    std::string name_;
    std::map<std::string, std::pair<std::uint32_t, std::uint32_t>> tab_;
    int upem_ = 1000, ascent_ = 0, descent_ = 0, numGlyphs_ = 0, numHM_ = 0, locFmt_ = 0;
    int bx0_ = 0, by0_ = 0, bx1_ = 0, by1_ = 0;
    std::uint32_t cmap_ = 0;
    int cmapFmt_ = 0;

    std::uint32_t at(const char* tag) const;
    std::uint32_t len(const char* tag) const;
    std::uint16_t u16(std::size_t o) const;
    std::int16_t s16(std::size_t o) const { return static_cast<std::int16_t>(u16(o)); }
    std::uint32_t u32(std::size_t o) const;
    bool glyphData(int gid, std::uint32_t& off, std::uint32_t& size) const;
    void outlineInto(int gid, const double m[6], std::vector<Contour>& out, int depth) const;
};

// UTF-8 to code points (an invalid byte is itself)
std::vector<std::uint32_t> utf8(const std::string& s);

}  // namespace draw
