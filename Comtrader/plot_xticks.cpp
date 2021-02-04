//
// Created by renzo on 1/21/21.
//

#include <sstream>
#include <iomanip>
#include "plot_xticks.hpp"
#include "plot_color.hpp"

using namespace std;

plot_xticks::plot_xticks(vector<float> values)
:plot_ticks(values){

}
void plot_xticks::print(Cairo::RefPtr<Cairo::Context> cr, float x0, float y0, float s, float min, float max) {
    const float fx=s/(max-min);
    ostringstream buff;
    float x;
    for (int i = 0; i < values.size(); ++i) {
        x = x0 + (values.at(i) - min) * fx;
        plot_text tt(values.at(i),2);
        tt.print(cr,x-1,y0+3,'c','t');

        cr->move_to(x,y0);
        cr->rel_line_to(0,-4);
        cr->stroke();
    }
}

plot_xticks::plot_xticks() {

}

void plot_xticks::print(Cairo::RefPtr<Cairo::Context> cr, plot_position p, plot_limits lim) {
    float x0 = p.get_x0();
    float y0 = p.get_y0();
    float h = p.get_height();
    float l = p.get_length();
    float max = lim.get_max();
    float min = lim.get_min();

    vector<double> dashes{2, 1.0};
    vector<double> nodashes{1, 0};

    plot_color gray('G',0.6);
    plot_color black('k');
    const float fx=l/(max-min);
    ostringstream buff;
    float x;
    for (int i = 0; i < values.size(); ++i) {
        x = x0 + (values.at(i) - min) * fx;
        plot_text tt(values.at(i),2);
        tt.print(cr,x-1,y0+3,'c','t');

        gray.apply(cr);
        cr->move_to(x,y0);
        cr->rel_line_to(0,-h);
        cr->set_line_width(0.2);
        cr->set_dash(dashes,0);
        cr->stroke();

        black.apply(cr);
        cr->move_to(x,y0);
        cr->rel_line_to(0,-4);
        cr->set_line_width(0.5);
        cr->set_dash(nodashes,0);
        cr->stroke();
    }

}

