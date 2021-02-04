//
// Created by renzo.espinoza on 30/12/2020.
//

#include "plot_position.hpp"

plot_position::plot_position() {

}

plot_position::plot_position(float x0, float y0, float l, float h) {
    this->x0 = x0;
    this->y0 = y0;
    this->l = l;
    this->h = h;
}

float plot_position::get_x0() {
    return x0;
}
float plot_position::get_y0() {
    return y0;
}
float plot_position::get_length() {
    return l;
}
float plot_position::get_height() {
    return h;
}
