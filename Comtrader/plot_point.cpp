//
// Created by renzo on 1/20/21.
//

#include "plot_point.hpp"

plot_point::plot_point() {

}

plot_point::plot_point(float x, float y) {
    this->x = x;
    this->y = y;
}

plot_point::plot_point(float x, float y, plot_position p, plot_limits xlim, plot_limits ylim) {
    this->x = x;
    this->y = y;
    float fx=p.get_length()/(xlim.get_max()-xlim.get_min());
    this->xp=p.get_x0()+(x-xlim.get_min())*fx;

    float fy=p.get_height()/(ylim.get_max()-ylim.get_min());
    this->yp=p.get_y0()+p.get_height()-(y-ylim.get_min())*fy;
}

float plot_point::get_x() {
    return this->x;
}

float plot_point::get_y() {
    return this->y;
}

float plot_point::get_xp() {
    return this->xp;
}

float plot_point::get_yp() {
    return this->yp;
}

