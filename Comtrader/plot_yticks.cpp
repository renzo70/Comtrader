//
// Created by renzo on 1/21/21.
//

#include <sstream>
#include "plot_yticks.hpp"

using namespace std;

plot_yticks::plot_yticks(vector<float> values)
        :plot_ticks(values){

}

void plot_yticks::print(Cairo::RefPtr<Cairo::Context> cr, float x0, float y0, float s, float min, float max) {
    const float fy=s/(max-min);
    ostringstream buff;
    float y;
    for (int i = 0; i < values.size(); ++i) {
        y = y0 - (values.at(i) - min) * fy;
        plot_text tt(values.at(i),1);
        tt.print(cr,x0-3,y-1,'r','c');

        cr->move_to(x0,y);
        cr->rel_line_to(4,0);
        cr->stroke();
    }
}

plot_yticks::plot_yticks() {

}

void plot_yticks::print(Cairo::RefPtr<Cairo::Context> cr, plot_position p, plot_limits lim) {
    ostringstream buff;
    float x0 = p.get_x0();
    float y0 = p.get_y0();
    float min = lim.get_min();
    float max = lim.get_max();
    float h = p.get_height();
    float l = p.get_length();
    const float fy=h/(max-min);
    float y;
    for (int i = 0; i < values.size(); ++i) {
        y = y0 - (values.at(i) - min) * fy;
        plot_text tt(values.at(i),1);

        tt.print_vertical(cr,x0-2,y,'c','c');
        //cr->rotate(0.1);
        //cr->rotate(-1.5708);
        //tt.print(cr,x0-3+l,y-1,'r','c');

        cr->move_to(x0,y);
        cr->rel_line_to(4,0);
        cr->stroke();
    }

}

