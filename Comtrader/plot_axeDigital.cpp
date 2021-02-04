//
// Created by renzo on 1/6/21.
//

#include "plot_axeDigital.hpp"
#include "plot_xticks.hpp"

plot_axeDigital::plot_axeDigital(plot_position p, plot_limits xlim, plot_color color, string title, float tittle_sep)
: plot_axe(p, xlim, color, title, title_sep) {

}
/*
void plot_axeDigital::add_signal(plot_digital digital) {
    digitals.push_back(digital);
}
*/
void plot_axeDigital::trace_all(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas) {
    auto x0=p.get_x0();
    auto y0=p.get_y0();
    auto l=p.get_length();
    auto h=p.get_height();
    for (int i=0; i< signals.size() ; ++i){
        cout<<"Axe digital i = "<<i<<endl;
        signals.at(i)->trace(cr, datas, x0,y0-h+ h/(2*signals.size())*(2*i+1),l, xlim);
    }
}

void plot_axeDigital::print_legend(Cairo::RefPtr<Cairo::Context> cr) {

}
/*
void plot_axeDigital::print_title(Cairo::RefPtr<Cairo::Context> cr) {
    plot_color black{'k'};
    black.apply(cr);
    cr->select_font_face("Helvetica", Cairo::FontSlant::FONT_SLANT_NORMAL,
                         Cairo::FontWeight::FONT_WEIGHT_NORMAL);
    cr->set_font_size(10);
    plot_text t_title(title);
    t_title.print(cr, p.get_x0() + p.get_length() * 0.5, p.get_y0() - p.get_height() - 5, 'c', 'b');
}
*/
void plot_axeDigital::print_axis(Cairo::RefPtr<Cairo::Context> cr) {
    color.apply(cr);
    vector<double> nodashes{1,0};
    cr->set_line_width(0.2);
    cr->set_dash(nodashes,0);
    cr->select_font_face("Script", Cairo::FontSlant::FONT_SLANT_NORMAL,
                         Cairo::FontWeight::FONT_WEIGHT_NORMAL);

    auto x0=p.get_x0();
    auto y0=p.get_y0();
    auto l=p.get_length();
    auto h=p.get_height();
    const double s_arrow=6;
    cr->move_to(x0,y0);
    cr->line_to(x0+l-s_arrow,y0);
    //cr->stroke_preserve();
    cr->rel_move_to(0,-s_arrow*0.3);
    cr->rel_line_to(0,s_arrow*0.6);
    cr->rel_line_to(s_arrow,-s_arrow*0.3);
    cr->rel_line_to(-s_arrow,-s_arrow*0.3);
    //cr->close_path();
    cr->stroke_preserve();
    cr->fill();
    cr->move_to(x0,y0);
    cr->line_to(x0,y0-h);
    cr->stroke();
    cr->set_font_size(9);

    //plot_text ttime("Time/s");
    //ttime.print(cr,x0+l*0.5,y0+22,'c');

    cr->set_font_size(8);
    xticks.print(cr, p, xlim);


}
//vector<plot_index> plot_axeDigital::get_index_all() {
//    return vector<plot_index>();
//}

//void plot_axeDigital::add_signal(plot_analog analog) {
//
//}
