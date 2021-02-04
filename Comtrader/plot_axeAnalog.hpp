//
// Created by renzo.espinoza on 23/12/2020.
//

#ifndef COMTRADER_PLOT_AXEANALOG_HPP
#define COMTRADER_PLOT_AXEANALOG_HPP

#include <vector>
#include <string>
#include "plot_analog.hpp"
#include "plot_axe.hpp"
#include "plot_limits.hpp"
//#include "plot_limitsAnalog.hpp"
#include "plot_data.hpp"
#include "plot_yticks.hpp"

using namespace std;

class plot_axeAnalog : public plot_axe {

private:
    //vector<plot_analog> analogs;
    //plot_limitsAnalog lim;
    plot_limits ylim;
    string ylabel;
    plot_yticks yticks;
    bool on_legend;
    float y0_legend;

 public:
    //plot_axeAnalog(Cairo::RefPtr<Cairo::Context> cr, plot_position p, plot_limits lim, string title="");
    plot_axeAnalog(plot_position p, plot_limits xlim, plot_limits ylim, plot_color color, string title="", float title_sep=2);
    void set_ylabel(string ylabel);
    void set_yticks(plot_yticks yticks);
    void nolegend();
    void set_y0_legend(float y0_legend);
    //void add_signal(plot_analog analog);
    //virtual void add_signal(plot_digital digital);
    void trace_all(Cairo::RefPtr<Cairo::Context> cr, vector<float> times, vector<vector<float>> values);
    void trace_all(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas);
    void print_legend(Cairo::RefPtr<Cairo::Context> cr);
    void print_axis(Cairo::RefPtr<Cairo::Context> cr);
    //void trace_all(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas);
    //vector<plot_index> get_index_all();
    //void load_data(plot_data data);
    //void clear_data();
    //void trace_all(Cairo::RefPtr<Cairo::Context> cr, vector<float> times, vector<vector<float>> values);

};


#endif //COMTRADER_PLOT_AXEANALOG_HPP
