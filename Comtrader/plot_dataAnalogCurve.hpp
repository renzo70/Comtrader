//
// Created by renzo on 1/14/21.
//

#ifndef COMTRADER_PLOT_DATAANALOGCURVE_HPP
#define COMTRADER_PLOT_DATAANALOGCURVE_HPP

#include <vector>

using namespace std;

class plot_dataAnalogCurve {
private:
    vector<float>* values;
    int ncurve;
public:
    plot_dataAnalogCurve(vector<float>* values, int ncurve);
    vector<float>* get_values();
    int get_ncurve();
};


#endif //COMTRADER_PLOT_DATAANALOGCURVE_HPP
