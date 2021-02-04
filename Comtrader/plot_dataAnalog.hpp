//
// Created by renzo.espinoza on 08/01/2021.
//

#ifndef COMTRADER_PLOT_DATAANALOG_HPP
#define COMTRADER_PLOT_DATAANALOG_HPP

#include <iostream>
#include <vector>

#include "globals.hpp"
//#include "plot_dataAnalogCurve.hpp"

using namespace std;


class plot_dataAnalog {
private:
    vector<vector<float>> full_values;
    vector<float> min_values;
    vector<float> max_values;
    //vector<plot_dataAnalogCurve> curves;
    //vector<float>* time;
    vector<int> idxs;
    friend class plot_analog;

public:
    plot_dataAnalog();
    plot_dataAnalog(vector<vector<float>> full_values, vector<float> min_values, vector<float> max_values, vector<int> idxs);
    vector<vector<float>> get_full_values();
    vector<float> get_min_values();
    vector<float> get_max_values();

    //plot_dataAnalog(vector<float>* time, vector<plot_dataAnalogCurve> curves);
    //void load_time(vector<float>* time);
    //void add_curve(plot_dataAnalogCurve curve);
    //vector<float>* get_time();
    //vector<plot_dataAnalogCurve> get_curves();
    //vector<float>* get_CurveValues(int ncurve);
};


#endif //COMTRADER_PLOT_DATAANALOG_HPP
