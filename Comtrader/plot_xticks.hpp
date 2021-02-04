//
// Created by renzo on 1/21/21.
//

#ifndef COMTRADER_PLOT_XTICKS_HPP
#define COMTRADER_PLOT_XTICKS_HPP

#include "plot_ticks.hpp"
#include "plot_text.hpp"

class plot_xticks : public plot_ticks{

private:

public:
    plot_xticks();
    plot_xticks(vector<float> values);
    void print(Cairo::RefPtr<Cairo::Context> cr, float x0, float y0, float s, float min, float max);
    void print(Cairo::RefPtr<Cairo::Context> cr, plot_position p, plot_limits lim);
};


#endif //COMTRADER_PLOT_XTICKS_HPP
