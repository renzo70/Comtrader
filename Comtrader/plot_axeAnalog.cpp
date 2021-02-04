//
// Created by renzo.espinoza on 23/12/2020.
//

#include "plot_axeAnalog.hpp"
#include "plot_ticks.hpp"
#include "plot_xticks.hpp"
#include "plot_yticks.hpp"
#include "plot_text.hpp"
//#include "plot_axe.hpp"
//#include "plot_position.hpp"

plot_axeAnalog::plot_axeAnalog(plot_position p, plot_limits xlim, plot_limits ylim, plot_color color, string title, float title_sep)
:plot_axe(p , xlim, color, title, title_sep){
    this->ylim = ylim;
    this->on_legend =1;
}
void plot_axeAnalog::trace_all(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas){
    for (int i=0; i< signals.size() ; ++i){
        signals.at(i)->trace(cr, datas, p, xlim, ylim);
        //cout<<"i = "<<i<<endl;
    }
}
void plot_axeAnalog::set_ylabel(string ylabel) {
    this->ylabel = ylabel;
}

void plot_axeAnalog::set_yticks(plot_yticks yticks) {
    this->yticks = yticks;
}

void plot_axeAnalog::print_legend(Cairo::RefPtr<Cairo::Context> cr) {
    if(on_legend) {
        cr->set_font_size(9);
        Cairo::TextExtents extents;
        //  cr->select_font_face("Script", Cairo::FontSlant::FONT_SLANT_NORMAL,
        //                       Cairo::FontWeight::FONT_WEIGHT_NORMAL);
        string buff = "";
        for (int i = 0; i < signals.size(); ++i) {
            //plot_text leg(analogs.at(i).get_legend());
            //color.apply(cr);
            //leg.print(cr,p.get_x0()+i*10,p.get_y0()-p.get_height());
            buff = signals.at(i)->get_legend() + buff;
        }

        cr->get_text_extents(buff, extents);

        float length;

        length = extents.width + 17 * signals.size() + 7 * (signals.size() - 1);
        //float y = p.get_y0() - p.get_height() - 8;
        float y = y0_legend;
        float xl0 = p.get_x0() + (p.get_length() - length) * 0.5;
        float ll = xl0;
        for (int i = 0; i < signals.size(); ++i) {
            plot_text leg(signals.at(i)->get_legend());
            //analogs.at(i).get_color().apply(cr);
            color.apply(cr);
            extents = leg.print(cr, ll, y, 'l', 'c');
            ll = extents.width + ll + 2;
            //cout<<"ll: "<<ll<<endl;
            cr->move_to(ll, y);
            cr->line_to(ll + 15, y);
            signals.at(i)->get_color().apply(cr);
            cr->set_line_width(signals.at(i)->get_lw() * 1.2);
            cr->set_dash(signals.at(i)->get_dashes(), 0);
            cr->stroke();
            ll = 20 + ll;
        }
    }
}

void plot_axeAnalog::print_axis(Cairo::RefPtr<Cairo::Context> cr) {
    auto x0=p.get_x0();
    auto y0=p.get_y0();
    auto l=p.get_length();
    auto h=p.get_height();

    color.apply(cr);
    vector<double> dashes{1,0};
    cr->set_dash(dashes,0.0);
    cr->set_line_width(0.4);

    cr->select_font_face("Script", Cairo::FontSlant::FONT_SLANT_NORMAL,
                         Cairo::FontWeight::FONT_WEIGHT_NORMAL);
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
    //cr->stroke_preserve();
    cr->rel_move_to(-s_arrow*0.3,0);
    cr->rel_line_to(s_arrow*0.6,0);
    cr->rel_line_to(-s_arrow*0.3,-s_arrow);
    cr->rel_line_to(-s_arrow*0.3,s_arrow);
    cr->stroke_preserve();
    cr->fill();

    cr->set_font_size(9);

    plot_text yylabel(ylabel);
    yylabel.print(cr,x0+4,y0-h-5,'l','t');

    cr->set_font_size(8);

    xticks.print(cr,p,xlim);
    yticks.print(cr,p,ylim);
}

void plot_axeAnalog::nolegend() {
    this->on_legend = 0;
}

void plot_axeAnalog::set_y0_legend(float y0_legend) {
    this->y0_legend=y0_legend;
}


