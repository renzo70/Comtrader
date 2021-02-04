//
// Created by renzo.espinoza on 30/12/2020.
//

#include "plot_axe.hpp"

plot_axe::plot_axe() {

}

plot_axe::plot_axe(plot_position p, plot_limits xlim, plot_color color, string title, float title_sep) {
    this->p = p;
    this->title = title;
    this->xlim = xlim;
    this->color = color;
    this->title_sep = title_sep;
}

void plot_axe::print_title(Cairo::RefPtr<Cairo::Context> cr) {
    plot_color black{'k'};
    black.apply(cr);
    cr->select_font_face("Helvetica", Cairo::FontSlant::FONT_SLANT_NORMAL,
                         Cairo::FontWeight::FONT_WEIGHT_NORMAL);
    cr->set_font_size(10);
    plot_text t_title(title);
    t_title.print(cr,p.get_x0()+p.get_length()*0.5,p.get_y0()-p.get_height()-title_sep,'c','b');
}

/*
void plot_axe::print(Cairo::RefPtr<Cairo::Context> cr){
    auto x0=p.get_x0();
    auto y0=p.get_y0();
    auto l=p.get_length();
    auto h=p.get_height();

    color.apply(cr);

    cr->move_to(x0,y0);
    cr->line_to(x0+l,y0);
    cr->line_to(x0+l,y0-h);
    cr->line_to(x0,y0-h);
    cr->line_to(x0,y0);

    cr->stroke();

}
*/
plot_position plot_axe::get_position() {
    return p;
}

vector<plot_index> plot_axe::get_index_all() {
    vector<plot_index> ret;
    cout<<"get index all: "<<signals.size() <<endl;
    for (int i=0; i< signals.size() ; ++i){
        //cout<<"for i: "<<i<<endl;
        ret.push_back(signals.at(i)->get_index());
    }
    return ret;
}

void plot_axe::add_signal(plot_signal &signal) {
    signals.push_back(&signal);

}

void plot_axe::set_xticks(plot_xticks xticks) {
    this->xticks = xticks;
}


