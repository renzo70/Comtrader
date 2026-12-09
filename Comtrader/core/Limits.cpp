//
// Created by renzo.espinoza on 30/12/2020.
//

#include "Limits.hpp"

limits::limits() {
    this->autoSet =1;
}

limits::limits(float min, float max) {
    this->min = min;
    this->max = max;
    this->autoSet = 0;
//    this->vmin = vmin;
//    this->vmax = vmax;
}

float limits::getMin() {
    return this->min;
}
float limits::getMax() {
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
void limits::setMin(float min){
    this->min=min;
}
void limits::setMax(float max){
    this->max=max;
}

bool limits::isAuto() {
    return autoSet;
}
//void plot_limits::set_vmin(float vmin){
//    this->vmin=vmin;
//}
//void plot_limits::set_vmax(float vmax){
//    this->vmax=vmax;
//}
