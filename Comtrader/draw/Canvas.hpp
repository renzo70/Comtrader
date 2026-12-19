// A drawing context with the shape of the part of Cairo a figure uses
// (paths, strokes, fills, dashes, joins, a rectangular clip, save and
// restore, translate, rotate, scale, text in two fonts), and three writers
// of its own: PDF and SVG with the fonts embedded as subsets (the text stays
// text), and PNG through an anti-aliased rasterizer. No library.
//
// Coordinates are those of the page (y down). What is drawn is recorded in
// device space as it is made (the transform applies when a point is given,
// as in Cairo), and written once, by write().
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "draw/Font.hpp"

namespace draw {

enum class Format { Pdf, Svg, Png };
enum class Join { Miter, Round, Bevel };
enum class Cap { Butt, Round };
enum class FontId { Sans, Mono };

struct TextExtents {
    double x_bearing = 0, y_bearing = 0, width = 0, height = 0, x_advance = 0, y_advance = 0;
};

struct Fonts {
    const Font* sans = nullptr;
    const Font* mono = nullptr;
};

class Context {
public:
    // w, h: the page in points (PDF, SVG) or the image in pixels (PNG)
    Context(Format f, double w, double h, Fonts fonts);
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    void save();
    void restore();
    void translate(double x, double y);
    void scale(double sx, double sy);
    void rotate(double a);

    void set_source_rgb(double r, double g, double b) { set_source_rgba(r, g, b, 1.0); }
    void set_source_rgba(double r, double g, double b, double a);
    void set_line_width(double w);
    void set_line_join(Join j);
    void set_line_cap(Cap c);
    // a stroke with every point it was given; otherwise those the output
    // cannot show are left out
    void set_every_point(bool on);
    void set_dash(const std::vector<double>& dash, double offset);
    void unset_dash();

    void new_path();
    void begin_new_sub_path();
    void move_to(double x, double y);
    void line_to(double x, double y);
    void curve_to(double x1, double y1, double x2, double y2, double x3, double y3);
    void close_path();
    void rectangle(double x, double y, double w, double h);
    void arc(double xc, double yc, double r, double a1, double a2);

    void stroke();
    void fill();
    // upright bars, filled: bar k spans x .. x + w (w = step) at x = x0 + k
    // step, from top[k] down to bot[k] (NaN: none). The same as rectangles
    // filled, but a raster draws them a pixel column at a time: a trace's
    // envelope, as many bars as the screen has columns.
    void fill_bars(double x0, double step, const std::vector<double>& top, const std::vector<double>& bot);
    void clip();
    void paint();

    void set_font(FontId f);
    void set_font_size(double s);
    void get_text_extents(const std::string& s, TextExtents& e) const;
    void show_text(const std::string& s);

    // PDF: its creation date (seconds since 1970); default: SOURCE_DATE_EPOCH, else now
    void set_creation_time(long long t);
    // the file, as its format says
    void write(const std::string& path) const;
    std::string bytes() const;
    // a raster context's pixels, RGBA, rows top to bottom (for a canvas);
    // over: drawn over the pixels out has (of the same size), not on white
    void rgba(std::vector<unsigned char>& out, bool over = false) const;

    struct Impl;
private:
    std::unique_ptr<Impl> p_;
};

}  // namespace draw
