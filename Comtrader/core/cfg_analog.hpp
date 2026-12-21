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
    int An = 0;
    string ch_id;
    string ph;
    string ccbm;
    string uu;
    double a = 1.0;
    double b = 0.0;
    double skew = 0.0;
    double min = 0.0;
    double max = 0.0;
    // a 1991 line has no ratio and no P/S: 1:1, unknown
    double primary = 1.0;
    double secondary = 1.0;
    char PS = '\0';
//	vector<int> values;

public:
    cfg_analog(string line, string rev_year);
    float calculate(int val) const;
    // a raw sample (int16, int32 or float32 from the .dat) in physical units, in double
    double physical(double raw) const { return raw * a + b; }
    string get_ch_id() const;
    void set_ch_id(const string& id) { ch_id = id; }
    // Accessors for the COMTRADE per-channel passthrough (meta.json).
    int get_An() const { return An; }
    string get_ph() const { return ph; }
    string get_ccbm() const { return ccbm; }
    string get_uu() const { return uu; }
    double get_a() const { return a; }
    double get_b() const { return b; }
    double get_skew() const { return skew; }
    double get_min() const { return min; }
    double get_max() const { return max; }
    double get_primary() const { return primary; }
    double get_secondary() const { return secondary; }
    char get_PS() const { return PS; }
    virtual ~cfg_analog();
};


#endif //COMTRADER_CFG_ANALOG_HPP
