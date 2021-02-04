//
// Created by renzo on 1/6/21.
//

#ifndef COMTRADER_PLOT_AXEDIGITAL_HPP
#define COMTRADER_PLOT_AXEDIGITAL_HPP


#include <vector>
#include <string>
#include "plot_digital.hpp"
#include "plot_axe.hpp"
#include "plot_limits.hpp"
#include "plot_data.hpp"


using namespace std;

class plot_axeDigital : public plot_axe {
    //vector<plot_digital> digitals;

public:
    plot_axeDigital();

    plot_axeDigital(plot_position p, plot_limits xlim, plot_color color, string title="", float title_sep=2);
    //void add_signal(plot_digital digital);
    //virtual void add_signal(plot_analog analog);
    void trace_all(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas);
    void print_legend(Cairo::RefPtr<Cairo::Context> cr);
    //void print_title(Cairo::RefPtr<Cairo::Context> cr);
    void print_axis(Cairo::RefPtr<Cairo::Context> cr);
    //vector<plot_index> get_index_all();
};


#endif //COMTRADER_PLOT_AXEDIGITAL_HPP
