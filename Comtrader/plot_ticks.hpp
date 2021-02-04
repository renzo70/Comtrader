//
// Created by renzo on 1/20/21.
//

#ifndef COMTRADER_PLOT_TICKS_HPP
#define COMTRADER_PLOT_TICKS_HPP

#include <iostream>
#include <string>
#include <vector>
#include <cairommconfig.h>
#include <cairomm/cairomm.h>
#include <cmath>

#include "plot_point.hpp"
#include "plot_position.hpp"
#include "plot_limits.hpp"

using namespace std;

class plot_ticks {
protected:
    vector<float> values;
public:
    plot_ticks();
    plot_ticks(vector<float> values);
    virtual void print(Cairo::RefPtr<Cairo::Context> cr, float x0, float y0, float s,float min, float max)=0;
    virtual void print(Cairo::RefPtr<Cairo::Context> cr, plot_position p, plot_limits lim)=0;
};


#endif //COMTRADER_PLOT_TICKS_HPP
