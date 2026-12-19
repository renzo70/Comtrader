// The viewer's plot, drawn in C++ (the page only hands it the pointer and
// puts the pixels on its canvas): the panels of the records shown, their
// grids and scales, the traces -- the least and the greatest of each pixel
// column when there are more samples than columns, the samples themselves
// when there is room --, the digitals as bars, a converter's legs as their
// duty or, close up, their switching (measure/Pwm.hpp), the marks of each record's
// analysis, the cursors, the sweep of a live run.
//
// What it draws comes in two parts, both JSON: the scene (the panels, their
// traces and colours, the records' marks: set when they change) and the
// frame (the window of time, the cursors, the pointer: every frame). The
// samples it reads where they lie, through Columns. It answers with the
// pixels (RGBA) and the geometry the page needs to point at things.
#pragma once

#include <string>
#include <vector>

#include "draw/Canvas.hpp"

namespace view {

// The channels the scene names by number.
struct Columns {
    virtual ~Columns() = default;
    virtual bool has(int id) const = 0;
    virtual int size(int id) const = 0;
    virtual double rate(int id) const = 0;
    virtual double start(int id) const = 0;
    virtual const double* data(int id) const = 0;
    // the least and the greatest over n columns of the time t0..t1 (NaN: none)
    virtual void envelope(int id, double t0, double t1, int n, float* out) const = 0;
    // a live column: all it has shown since its scale was last taken
    virtual bool live(int id, double& lo, double& hi) const = 0;
    // changes when any column's samples do (a live run's, as it goes)
    virtual unsigned long revision() const = 0;
};

class Scope {
public:
    void scene(const std::string& json);
    // draws the frame; false (and error()) if it could not
    bool frame(const std::string& json, const Columns& cols, const draw::Fonts& fonts);
    const std::vector<unsigned char>& pixels() const { return px_; }
    int width() const { return w_; }
    int height() const { return h_; }
    // a leg of a panel of the scene at an instant: its duty (NaN: blocked),
    // its switching frequency about it, its state (measure::Leg::State)
    bool leg(int panel, int leg, double t, double out[3]) const;
    const std::string& geometry() const { return geo_; }
    const std::string& error() const { return err_; }

    struct Impl;
    Scope();
    ~Scope();

private:
    std::vector<unsigned char> px_, base_;
    std::string baseKey_;
    int w_ = 0, h_ = 0;
    std::string geo_, err_;
    Impl* p_;
};

}  // namespace view
