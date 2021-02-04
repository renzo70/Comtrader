//
// Created by renzo.espinoza on 30/12/2020.
//

#include "plot_limits.hpp"

plot_limits::plot_limits() {
    this->autoSet =1;
}

plot_limits::plot_limits(float min, float max) {
    this->min = min;
    this->max = max;
    this->autoSet = 0;
//    this->vmin = vmin;
//    this->vmax = vmax;
}

float plot_limits::get_min() {
    return this->min;
}
float plot_limits::get_max() {
    return this->max;
}
/*
float plot_limits::get_vmin() {
    return this->vmin;
}
float plot_limits::get_vmax() {
    return this->vmax;
}
*/
void plot_limits::set_min(float min){
    this->min=min;
}
void plot_limits::set_max(float max){
    this->max=max;
}

bool plot_limits::isAuto() {
    return autoSet;
}
//void plot_limits::set_vmin(float vmin){
//    this->vmin=vmin;
//}
//void plot_limits::set_vmax(float vmax){
//    this->vmax=vmax;
//}
