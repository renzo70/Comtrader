//
// Created by renzo.espinoza on 23/12/2020.
//

#include "plot_analog.hpp"
//#include <cairommconfig.h>
//#include <cairomm/cairomm.h>



plot_analog::plot_analog(plot_index index, string legend, plot_color color, double lw, float tshift, vector<double> dashes)
:plot_signal(index, legend, color, lw, tshift){
    this->dashes = dashes;
}

/*
void plot_analog::trace(Cairo::RefPtr<Cairo::Context> cr, vector<float> time, vector<float> values,
                        plot_position p, plot_limitsAnalog lim){

    float x, y;
    const float x0=p.get_x0();
    const float y0=p.get_y0();
    const float tmin=lim.get_min();
    const float tmax=lim.get_max();
    const float vmin=lim.get_vmin();
    const float vmax=lim.get_vmax();
    const float tF=p.get_length()/(tmax-tmin);
    const float vF=p.get_height()/(vmax-vmin);

    cr->set_dash(dashes,0);
    cr->set_line_width(lw);
    color.apply(cr);

    cr->move_to(x0+(time.at(0)-tmin)*tF,y0-(values.at(0)-vmin)*vF);

    for(int i=1; i< time.size(); ++i){
        if(values.at(i-1)<vmax && values.at(i)>vmax){
            x = (time.at(i)-time.at(i-1))*(vmax-values.at(i-1)) + time.at(i-1)+tshift;
            y = vmax;
            cr->line_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        else if(values.at(i-1) > vmax && values.at(i) < vmax){
            x = (time.at(i)-time.at(i-1))*(vmax-values.at(i-1)) + time.at(i-1)+tshift;
            y = vmax;
            cr->move_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        else if(values.at(i-1)> vmin && values.at(i)< vmin){
            x = (time.at(i)-time.at(i-1))*(vmin-values.at(i-1)) + time.at(i-1)+tshift;
            y = vmin;
            cr->line_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        else if(values.at(i-1)<vmin && values.at(i)>vmin){
            x = (time.at(i)-time.at(i-1))*(vmin-values.at(i-1)) + time.at(i-1)+tshift;
            y = vmin;
            cr->move_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        else if(values.at(i) > vmin && values.at(i) < vmax){
            x = time.at(i);
            y = values.at(i);
            cr->line_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
       // cout<<values.at(i)<<endl;
    }
    cr->stroke();
}
*/
void plot_analog::trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas,
                        plot_position p, plot_limits xlim, plot_limits ylim) {

    auto dataA = datas[index[0]].get_dataAnalog();
    auto tV = dataA.full_values;
//    auto tV = dataA.get_full_values();
//    auto time = dataA.get_time();
//    auto values = dataA.get_CurveValues(index[1]);

    //cout<<"values =" <<index[0]<<endl;

    float x, y, vmin, vmax;
    const float x0=p.get_x0();
    const float y0=p.get_y0();

    const float tmin=xlim.get_min();
    const float tmax=xlim.get_max();

    int idxv=0;

    while(idxv < dataA.idxs.size() && dataA.idxs[idxv] != index[1]){
        idxv++;
    }
    idxv++;
    //cout<<"idxv = "<<idxv<<endl;

    if(ylim.isAuto()){
        vmin=dataA.min_values[idxv];
        vmax=dataA.max_values[idxv];
    }
    else {
        vmin = ylim.get_min();
        vmax = ylim.get_max();
    }
    cout<<"vmin: "<<vmin<<"  vmax: "<<vmax<<endl;

    const float tF=p.get_length()/(tmax-tmin);
    const float vF=p.get_height()/(vmax-vmin);

    cr->set_dash(dashes,0);
    cr->set_line_width(lw);
    //cr->set_line_cap(Cairo::LINE_CAP_ROUND);
    color.apply(cr);

    int i=0;

    while(i< tV.size() && tV[i][0]+tshift < tmin) {
        i++;
    }

    cr->move_to(x0 + (tV[i][0] - tmin + tshift) * tF, y0 - (tV[i][idxv] - vmin) * vF);

//    for(int i=1; i< tV.size(); ++i){
    i++;

    while (i< tV.size() && tV[i][0] + tshift < tmax){

        if (tV[i - 1][idxv] < vmax && tV[i][idxv] > vmax) {
                x = (tV[i][0] - tV[i - 1][0]) * (vmax - tV[i - 1][idxv]) + tV[i - 1][0] + tshift;
                y = vmax;
                cr->line_to(x0 + (x - tmin) * tF, y0 - (y - vmin) * vF);
        } else if (tV[i - 1][idxv] > vmax && tV[i][idxv] < vmax) {
                x = (tV[i][0] - tV[i - 1][0]) * (vmax - tV[i - 1][idxv]) + tV[i - 1][0] + tshift;
                y = vmax;
                cr->move_to(x0 + (x - tmin) * tF, y0 - (y - vmin) * vF);
        } else if (tV[i - 1][idxv] > vmin && tV[i][idxv] < vmin) {
                x = (tV[i][0] - tV[i - 1][0]) * (vmin - tV[i - 1][idxv]) + tV[i - 1][0] + tshift;
                y = vmin;
                cr->line_to(x0 + (x - tmin) * tF, y0 - (y - vmin) * vF);
        } else if (tV[i - 1][idxv] < vmin && tV[i][idxv] > vmin) {
                x = (tV[i][0] - tV[i - 1][0]) * (vmin - tV[i - 1][idxv]) + tV[i - 1][0] + tshift;
                y = vmin;
                cr->move_to(x0 + (x - tmin) * tF, y0 - (y - vmin) * vF);
        } else if (tV[i][idxv] > vmin && tV[i][idxv] < vmax && tV[i][0] + tshift > tmin) {
                x = tV[i][0] + tshift;
                y = tV[i][idxv];
                cr->line_to(x0 + (x - tmin) * tF, y0 - (y - vmin) * vF);
        }
        i++;
         //cout<<tV[i][index[1]]<<endl;
    }
    cr->stroke();

}

/*
    cr->move_to(x0+((*(*time))[it][0]-tmin)*tF,y0-((*(*values))[vt][0]-vmin)*vF);

    for(int i=1; i< (*(*time))[it].size(); ++i){
        if((*(*values))[vt][i-1] < vmax && (*(*values))[vt][i]>vmax){
            x = ((*(*time))[it][i]-(*(*time))[it][i-1])*(vmax-(*(*values))[vt][i-1]) + (*(*time))[it][i-1];
            y = vmax;
            cr->line_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        else if((*(*values))[vt][i-1] > vmax && (*(*values))[vt][i] < vmax){
            x = ((*(*time))[it][i]-(*(*time))[it][i-1])*(vmax-(*(*values))[vt][i-1]) + (*(*time))[it][i-1];
            y = vmax;
            cr->move_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        else if((*(*values))[vt][i-1]> vmin && (*(*values))[vt][i]< vmin){
            x = ((*(*time))[it][i]-(*(*time))[it][i-1])*(vmin-(*(*values))[vt][i-1]) + (*(*time))[it][i-1];
            y = vmin;
            cr->line_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        else if((*(*values))[vt][i-1]<vmin && (*(*values))[vt][i]>vmin){
            x = ((*(*time))[it][i]-(*(*time))[it][i-1])*(vmin-(*(*values))[vt][i-1]) + (*(*time))[it][i-1];
            y = vmin;
            cr->move_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        else if((*(*values))[vt][i] > vmin && (*(*values))[vt][i] < vmax){
            x = (*(*time))[it][i];
            y = (*(*values))[vt][i];
            cr->line_to(x0+(x-tmin)*tF,y0-(y-vmin)*vF);
        }
        //cout<<(*values)[vt][i]<<"       "<< (*time)[it][i] <<endl;
    }

    cr->stroke();

    */
vector<double> plot_analog::get_dashes() {
    return this->dashes;
}

void plot_analog::trace(Cairo::RefPtr<Cairo::Context> cr, vector<plot_data> datas, float x0, float y0, float l, plot_limits xlim) {

}

plot_index plot_analog::get_index() {
    //cout<<"analog get_index()"<<endl;
    return index;
}
