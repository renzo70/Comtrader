//
// Created by renzo on 1/20/21.
//

#ifndef COMTRADER_PLOT_POINT_HPP
#define COMTRADER_PLOT_POINT_HPP

#include "plot_position.hpp"
#include "plot_limits.hpp"

class plot_point {
private:
    float x;
    float y;
    float xp;
    float yp;
public:
    plot_point();
    plot_point(float x, float y);
    plot_point(float x, float y, plot_position p, plot_limits xlim, plot_limits ylim);
    float get_x();
    float get_y();
    float get_xp();
    float get_yp();
};


#endif //COMTRADER_PLOT_POINT_HPP
