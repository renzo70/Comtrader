//
// Created by renzo on 1/24/21.
//

#include "plot_digital.hpp"
#include "plot_text.hpp"

plot_digital::plot_digital(plot_index index, string legend, plot_color color, double lw, float tshift)
        :plot_signal(index, legend, color, lw, tshift){
//
}

void plot_digital::trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, float x0, float y0, float l, plot_limits xlim) {
    cout<<"trace digital"<<endl;
    auto dataD = datas[index[0]].get_dataDigital();
    const float tmin = xlim.get_min();
    const float tmax = xlim.get_max();
    const float tF = l/(tmax-tmin);

    int idxv=0;
    while(idxv < dataD.idxs.size() && dataD.idxs[idxv] != index[1]){
        idxv++;
    }
    //idxv++;
    cout<<"idxv = "<<idxv<<endl;

    //cout<<"trace digital2 "<<dataD.time_change.at(0).at(0)<<endl;
    double x1, x2, width;
    auto tV = dataD.time_change[idxv];
    cout<<"trace digital3"<<endl;

    plot_text leg(legend);
    plot_color black('k');
    //black.apply(cr);
    color.apply(cr);
    leg.print(cr,x0+2,y0-lw*0.5-3,'l','b');

    cr->move_to(x0,y0);
    cr->rel_line_to(l,0);
    cr->set_line_width(0.8);
    cr->stroke();

    cr->set_line_width(0.1);
    int it =1;
    while (it < tV.size() && (tV[it-1]+tshift)<tmax) {
        if(tV[it-1]+tshift > tmin) {
            x1 = (tV[it-1] - tmin + tshift) * tF + x0;
        }
        else{
            x1 = tmin*tF + x0;
        }
        if(tV[it]+tshift<tmax) {
            //width = (tV[it] - tV[it - 1]) * tF;
            x2 = (tV[it]+tshift) * tF + x0;
        }
        else{
            //width = (tmax - (tV[it-1]+tshift))*tF;
            x2 = tmax*tF + x0;
        }

        cr->rectangle(x1,y0-lw*0.5, x2-x1, lw);
        //cr->move_to(x1,y0-lw*0.5);
        //cr->line_to(x1,y0+lw*0.5);
        //cr->line_to(x2,y0+lw*0.5);
        //cr->line_to(x2,y0-lw*0.5);
        //cr->line_to(x1,y0-lw*0.5);
        //cr->stroke();
        cr->stroke_preserve();
        cr->fill();
        cout<<tV[it-1] <<"   "<<tV[it]<<endl;
        it=it+2;
    }

}

void plot_digital::trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, plot_position p, plot_limits xlim,
                         plot_limits ylim) {

}

plot_index plot_digital::get_index() {
    plot_index ret;
    ret=index;
    cout<<"digital get_index()"<<endl;
    ret[1]=-index[1];
    return ret;
}

vector<double> plot_digital::get_dashes() {
    return vector<double>();
}
