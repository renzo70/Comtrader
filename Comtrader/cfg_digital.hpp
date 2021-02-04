//
// Created by renzo.espinoza on 22/12/2020.
//

#ifndef COMTRADER_CFG_DIGITAL_HPP
#define COMTRADER_CFG_DIGITAL_HPP

#include<iostream>
#include<string>
#include<vector>

using namespace std;

class cfg_digital {

private:
    int Dn;
    string ch_id;
    string ph;
    string ccbm;
    int y;
//	bool initial_state;
//	vector<int> index;

public:
    cfg_digital(string line, string rev_year);
    virtual ~cfg_digital();
};


#endif //COMTRADER_CFG_DIGITAL_HPP
