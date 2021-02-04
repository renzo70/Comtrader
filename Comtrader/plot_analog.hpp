//
// Created by renzo.espinoza on 23/12/2020.
//

#ifndef COMTRADER_PLOT_ANALOG_HPP
#define COMTRADER_PLOT_ANALOG_HPP

#include <iostream>
#include <string>
#include <vector>

#include <cairommconfig.h>
#include <cairomm/cairomm.h>
#include <cmath>

#include "plot_position.hpp"
#include "plot_limits.hpp"
#include "plot_signal.hpp"

using namespace std;

class plot_analog : public plot_signal{
private:
    vector<double> dashes;

public:
    plot_analog(plot_index index, string legend, plot_color color, double lw = 0.2, float tshift=0, vector<double> dashes = {});

    void trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, plot_position p, plot_limits xlim, plot_limits ylim);
    virtual void trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, float x0, float y0, float l, plot_limits xlim);
    vector<double> get_dashes();
    plot_index get_index();
};




#endif //COMTRADER_PLOT_ANALOG_HPP
