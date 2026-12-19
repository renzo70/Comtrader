// A converter's switches. A digital that changes thousands of times a second
// is not read as a relay's contact is (when did it close?) but as a
// modulation: the part of each switching period it is closed, and, close up,
// the wave itself. This finds such channels, pairs the two switches of each
// leg by their names, and gives the leg's duty at any instant.
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace measure {

using Transitions = std::vector<std::pair<double, int>>;    // (time, the state from then on)

// The time from a closing to the next, the median of them; 0 if the channel
// is not a modulated switch: fewer than 40 changes, or under 200 Hz.
double pwmPeriod(const Transitions& tr);

// The changes of a 0/1 signal among samples dt apart, the first at `start`:
// false if it ever leaves 0..1. A value between the two is the part of the
// time since the sample before that it was 1 (OpenHIL's --parts), which says
// when it changed.
bool edgesOf(const double* x, std::size_t n, double start, double dt, int& initial, Transitions& tr);

// Is it a 0/1 signal at all: never out of 0..1, and 0 or 1 exactly in most of
// its samples (a reference that moves between 0 and 1 is not).
bool isLogic(const double* x, std::size_t n);

struct PwmChannel { std::string name; double period = 0; };
struct PwmLeg {
    std::string name;       // "inv.a"
    std::string group;      // "inv": the legs of one converter
    std::string up, dn;     // its channels; dn empty for a switch alone
    double period = 0;
};
// The legs among a record's digitals, in the order their names are given.
// `all` has every digital (period 0 when it is not modulated): a switch is
// paired with the one whose name has dn for its up (bot for top, lower for
// upper, lo for hi, n for p), modulated or not; or, both modulated, with
// the one that has an L where it has an H (GHA, GLA).
std::vector<PwmLeg> pwmLegs(const std::vector<PwmChannel>& all);

class Leg {
public:
    Leg() = default;
    // dn null for a switch alone; the record lasts from t0 to t1
    Leg(int up0, const Transitions& up, int dn0, const Transitions* dn, double t0, double t1, double period = 0);     // (0: its own)

    enum State { None = 0, Dn = 1, Up = 2, Both = 3 };
    State at(double t) const;
    // Of the time one of the two is closed in the period about t, the part it
    // is the upper one; NaN where for most of it neither is (blocked).
    double duty(double t) const;
    double period() const { return period_; }
    // the switching frequency about t: the upper's closings there; 0 if none
    double frequency(double t) const;

    struct Change { double t; State s; };
    const std::vector<Change>& changes() const { return ch_; }
    State initial() const { return s0_; }

private:
    State s0_ = None;
    std::vector<Change> ch_;
    std::vector<double> up_, on_;       // closed time up to each change, the upper's and either's
    std::vector<double> rises_;
    double t0_ = 0, t1_ = 0, period_ = 0;
    bool alone_ = false;
    void closed(double t, double& up, double& on) const;
};

}  // namespace measure
