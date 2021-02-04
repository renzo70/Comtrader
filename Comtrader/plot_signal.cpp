//
// Created by renzo on 1/9/21.
//

#include "plot_signal.hpp"

plot_signal::plot_signal() {

}

plot_color plot_signal::get_color() {
    return this->color;
}

plot_signal::plot_signal(plot_index index, string legend, plot_color color, double lw, float tshift) {
    this->index = index;
    this->legend = legend;
    this->color = color;
    this->lw = lw;
    this->tshift = tshift;
}

//plot_index plot_signal::get_index() {
//    return index;
//}

string plot_signal::get_legend() {
    return this->legend;
}

double plot_signal::get_lw() {
    return this->lw;
}

