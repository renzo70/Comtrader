//
// Created by renzo.espinoza on 22/12/2020.
//

#ifndef COMTRADER_PLOT_HPP
#define COMTRADER_PLOT_HPP

#include <iostream>
#include <vector>
#include <string>
#include <cairomm/surface.h>
#include <cairommconfig.h>
#include <cairomm/cairomm.h>
#include <cmath>
#include "comtrade.hpp"
#include "plot_axe.hpp"
#include "plot_axeAnalog.hpp"
#include "plot_axeDigital.hpp"
#include "plot_data.hpp"
#include "plot_xticks.hpp"
#include "globals.hpp"

using namespace  std;

class plot {
private:
    float l;
    float h;
    float tmin;
    float tmax;
    vector<plot_data> datas;
    string filename;
    Cairo::RefPtr<Cairo::Context> cr;
    vector<plot_axe*> axes;

    vector<plot_index> total_signals;

    plot_xticks xticks;
    int legend_position;
//    vector<float> times;
//    vector<axe> axes;
//    vector<plot_analog> analog_p;
//    vector<plot_digital> digital_p;

public:
    plot();
    ~plot();
    plot(string filename, float l, float h);
    void set_xticks(plot_xticks xticks);
    void add_axe(plot_axeAnalog &axeA);
    void add_axe(plot_axeDigital &axeD);
    void add_data(plot_data data);
    void add_data(comtrade ctd, int nfile);
    //void print_axes(vector<float> times, vector<vector<float>> values);
    void print_axes();
    void set_index();

//    Cairo::RefPtr<Cairo::Context> make_context();
};


#endif //COMTRADER_PLOT_HPP
