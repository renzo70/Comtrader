//
// Created by renzo on 1/24/21.
//

#ifndef COMTRADER_PLOT_DIGITAL_HPP
#define COMTRADER_PLOT_DIGITAL_HPP

#include <iostream>
#include <string>
#include <vector>

#include <cairommconfig.h>
#include <cairomm/cairomm.h>
#include <cmath>

#include "plot_position.hpp"
#include "plot_limits.hpp"
#include "plot_signal.hpp"

class plot_digital : public plot_signal{

public:
    plot_digital(plot_index index, string legend, plot_color color, double lw = 2.0, float tshift=0);

    void trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, float x0, float y0, float l, plot_limits xlim);
    virtual void trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, plot_position p, plot_limits xlim, plot_limits ylim);
    plot_index get_index();
    virtual vector<double> get_dashes();
};


#endif //COMTRADER_PLOT_DIGITAL_HPP
