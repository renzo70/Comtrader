//
// Created by renzo.espinoza on 13/01/2021.
//

#ifndef COMTRADER_PLOT_DATADIGITAL_HPP
#define COMTRADER_PLOT_DATADIGITAL_HPP

#include <iostream>
#include <vector>
#include <string>

using namespace std;

class plot_dataDigital {
private:
    vector<int> idxs;
    //vector<bool> status_ini;
    vector<vector<float>> time_change;
    friend class plot_digital;
public:
    plot_dataDigital();
    plot_dataDigital(vector<vector<float>> time_change, vector<int> idxs);

};


#endif //COMTRADER_PLOT_DATADIGITAL_HPP
