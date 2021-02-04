//
// Created by renzo.espinoza on 30/12/2020.
//

#ifndef COMTRADER_PLOT_AXE_HPP
#define COMTRADER_PLOT_AXE_HPP

#include <iostream>
#include <string>
#include <vector>
#include <cairommconfig.h>
#include <cairomm/cairomm.h>
#include <cmath>

#include "plot_position.hpp"
#include "plot_data.hpp"
#include "plot_limits.hpp"
#include "plot_signal.hpp"
#include "plot_analog.hpp"
#include "plot_digital.hpp"
#include "plot_color.hpp"
#include "plot_text.hpp"
#include "plot_xticks.hpp"

using namespace  std;

class plot_axe {
private:
//    plot_position p;
//    string title;
protected:
    plot_position p;
    plot_limits xlim;
    vector<plot_signal*> signals;
    plot_color color;
    string title;
    float title_sep;
    plot_xticks xticks;
public:
    plot_axe();
    plot_axe(plot_position p, plot_limits xlim, plot_color color,string title="", float title_sep = 2);
    void set_xticks(plot_xticks xticks);
    //virtual void print(Cairo::RefPtr<Cairo::Context> cr)=0;
    plot_position get_position();
    virtual void print_axis(Cairo::RefPtr<Cairo::Context> cr)=0;
    virtual void trace_all(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas)=0;
    void add_signal(plot_signal &signal);
    //virtual void add_signal(plot_analog analog)=0;
    //virtual void add_signal(plot_digital digital)=0;
    vector<plot_index> get_index_all();
    virtual void print_legend(Cairo::RefPtr<Cairo::Context> cr)=0;
    virtual void print_title(Cairo::RefPtr<Cairo::Context> cr);
   // virtual void load_data(plot_data data)=0;
   // virtual void clear_data()=0;
};


#endif //COMTRADER_PLOT_AXE_HPP
