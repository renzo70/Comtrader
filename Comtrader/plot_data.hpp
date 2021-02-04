//
// Created by renzo on 1/5/21.
//

#ifndef COMTRADER_PLOT_DATA_HPP
#define COMTRADER_PLOT_DATA_HPP

#include <vector>
#include "plot_dataAnalog.hpp"
#include "plot_dataDigital.hpp"

using namespace std;

class plot_data {

private:
    plot_dataAnalog dataA;
    plot_dataDigital dataD;
    int nfile;

public:
    plot_data();
    plot_data(plot_dataAnalog dataA, int nfile);
    plot_data(plot_dataDigital dataD, int nfile);
    plot_data(plot_dataAnalog dataA, plot_dataDigital dataD, int nfile);
    void load_dataAnalog(plot_dataAnalog dataA);
    void load_dataDigital(plot_dataDigital dataD);
    plot_dataAnalog get_dataAnalog();
    plot_dataDigital get_dataDigital();
    //get_time()

};


#endif //COMTRADER_PLOT_DATA_HPP
