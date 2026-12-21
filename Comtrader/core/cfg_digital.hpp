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
    int get_Dn() const;
    string get_ch_id() const;
    void set_ch_id(const string& id) { ch_id = id; }
    string get_ph() const;
    string get_ccbm() const;
    int get_y() const { return y; }  // normal (de-energized) state
    virtual ~cfg_digital();
};


#endif //COMTRADER_CFG_DIGITAL_HPP
