//
// Created by renzo on 1/9/21.
//

#ifndef COMTRADER_PLOT_SIGNAL_HPP
#define COMTRADER_PLOT_SIGNAL_HPP

#include <iostream>
#include <string>
#include <vector>

#include <cairommconfig.h>
#include <cairomm/cairomm.h>
#include <cmath>
#include "plot_color.hpp"
#include "plot_data.hpp"
#include "plot_limits.hpp"
//#include "plot_limitsAnalog.hpp"
#include "plot_position.hpp"

using namespace std;

class plot_signal {
protected:
    plot_index index;
    plot_color color;
    double lw;
    float tshift;
    //string ch_id;
    string legend;

public:
    plot_signal();
    plot_signal(plot_index index, string legend, plot_color color, double lw, float tshif);
    virtual void trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, plot_position p,plot_limits xlim, plot_limits ylim)=0;
    virtual void trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, float x0, float y0, float l,plot_limits xlim)=0;
    virtual plot_index get_index()=0;
    string get_legend();
    plot_color get_color();
    double get_lw();
    virtual vector<double> get_dashes()=0;
};


#endif //COMTRADER_PLOT_SIGNAL_HPP
