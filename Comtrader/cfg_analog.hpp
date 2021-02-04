//
// Created by renzo.espinoza on 22/12/2020.
//

#ifndef COMTRADER_CFG_ANALOG_HPP
#define COMTRADER_CFG_ANALOG_HPP

#include<iostream>
#include<string>
#include<vector>

using namespace std;

class cfg_analog {

private:
    int An;
    string ch_id;
    string ph;
    string ccbm;
    string uu;
    double a;
    double b;
    double skew;
    double min;
    double max;
    double primary;
    double secondary;
    char PS;
//	vector<int> values;

public:
    cfg_analog(string line, string rev_year);
    float calculate(int val);
    virtual ~cfg_analog();
};


#endif //COMTRADER_CFG_ANALOG_HPP
