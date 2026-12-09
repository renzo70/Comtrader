//
// Created by renzo on 1/9/21.
//


#ifndef COMTRADER_SIGNAL_HPP
#define COMTRADER_SIGNAL_HPP

#include <iostream>
#include <string>
#include <vector>

//#include "plot_data.hpp"
#include "Limits.hpp"
//#include "plot_time.hpp"

using namespace std;
class SignalFile;
class Axe;
class AxeAnalog;
class AxeDigital;

class Signal {

protected:
    SignalFile *signalFile;
    string ch_id;
    string label;
    int index;
    vector<float> values;
    float get_Time(int index);
    char type;
public:
    Signal();
    Signal(SignalFile *signalFile);
    Signal(SignalFile *signalFile, string ch_id, char type);
    //~Signal();
    void set_ch_id(string ch_id);

    string get_ch_id();
    SignalFile *getSignalFile();
    void set_label(string label);
    //void set_type(char type);
    string get_label();
    int get_index();
    //char get_type();
    void update_signal_values();
    virtual void load_val(float val);
    void set_values(vector<float> values);
    vector<float> get_values();
    void print_values();
    void print_Time();
    bool operator<(const Signal& other) const;
    char get_type() const;
    virtual void draw(Axe *axe_obj, int index_signal) = 0;
};


#endif //COMTRADER_SIGNAL_HPP
