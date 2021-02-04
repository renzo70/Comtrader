//
// Created by renzo.espinoza on 22/12/2020.
//

#ifndef COMTRADER_COMTRADE_HPP
#define COMTRADER_COMTRADE_HPP


#include<iostream>
#include<string>
#include<vector>
#include<fstream>
#include"cfg_analog.hpp"
#include"cfg_digital.hpp"
#include "plot_data.hpp"

using namespace std;

class comtrade {

private:
    string filenameCFG;
    string filenameDAT;
    string station_name;
    string rec_dev_id;
    string rev_year;
    int TT;
    int A;
    int D;
    double If;
    int nrates;
    double samp;
    int endsamp;
    string Time1;
    string TimeTrigger;
    string ft;
    double timemult;
    vector <cfg_analog> analog_var;
    vector <cfg_digital> digital_var;

public:
    comtrade(string filenameCFG);
    comtrade(string filenameCFG, string filenameDAT);
    //comtrade(string filenameCFG, vector<string> analog_headers, vector<string> digital_headers);
    void read_cfg();
    //comtrade(string filenameCFG, vector<int> analog_indexs, vector<int> digital_indexs);
    plot_data get_data(vector<int> idxs);
    virtual ~comtrade();
};

#endif // COMTRADER_COMTRADE_HPP