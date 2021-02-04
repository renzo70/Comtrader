//
// Created by renzo on 1/14/21.
//

#include "plot_dataAnalogCurve.hpp"

plot_dataAnalogCurve::plot_dataAnalogCurve(vector<float> *values, int ncurve) {
    this->values = values;
    this->ncurve = ncurve;
}

vector<float> *plot_dataAnalogCurve::get_values() {
    return values;
}

int plot_dataAnalogCurve::get_ncurve() {
    return ncurve;
}
