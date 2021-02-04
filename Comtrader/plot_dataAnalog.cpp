//
// Created by renzo.espinoza on 08/01/2021.
//

#include "plot_dataAnalog.hpp"

plot_dataAnalog::plot_dataAnalog(){

}

plot_dataAnalog::plot_dataAnalog(vector<vector<float>> full_values, vector<float> min_values, vector<float> max_values, vector<int> idxs) {
    this->full_values = full_values;
    this->min_values = min_values;
    this->max_values = max_values;
    this->idxs = idxs;
}

vector<vector<float>> plot_dataAnalog::get_full_values() {
    return this->full_values;
}

vector<float> plot_dataAnalog::get_min_values() {
    return vector<float>();
}

vector<float> plot_dataAnalog::get_max_values() {
    return vector<float>();
}

/*
plot_dataAnalog::plot_dataAnalog(vector<float>* time, vector<plot_dataAnalogCurve> curves) {
    this->time = time;
    this->curves = curves;
}

void plot_dataAnalog::load_time(vector<float>* time) {
    this->time = time;
}

void plot_dataAnalog::add_curve(plot_dataAnalogCurve curve) {
    curves.push_back(curve);
}

vector<float>* plot_dataAnalog::get_time() {
    return time;
}

vector<plot_dataAnalogCurve> plot_dataAnalog::get_curves() {
    return curves;
}

vector<float> *plot_dataAnalog::get_CurveValues(int ncurve) {

    int i=0;
    while (ncurve!= curves.at(i).get_ncurve()){
        i++;
    }

    return curves.at(i).get_values();
}
*/

