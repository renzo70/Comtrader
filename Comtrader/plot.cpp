//
// Created by renzo.espinoza on 22/12/2020.
//

#include "plot.hpp"

plot::plot(){

}

plot::~plot(){

}

plot::plot(string filename, float l, float h){
   this->l = l;
   this->h = h;
   this->filename = filename;
   auto surface = Cairo::PdfSurface::create(filename, l, h);
   //auto surface = Cairo::PsSurface::create(filename, l, h);
   cr = Cairo::Context::create(surface);
}

void plot::add_axe(plot_axeAnalog &axeA) {
    axes.push_back(&axeA);
}

void plot::add_axe(plot_axeDigital &axeD) {
    axes.push_back(&axeD);
}
/*
void plot::print_axes(vector<float> times, vector<vector<float>> values) {

    for(int i=0; i< axes.size(); ++i) {
    //    axes.at(i)->print(cr);
        axes.at(i)->trace_all(cr, times, values);
    }
}
*/
void plot::print_axes() {

    //plot_color black('k');
    for(int i=0; i< axes.size(); ++i) {
    //    axes.at(i)->print(cr);
    //    cout<<"Print axes i =" <<i<<endl;
        axes.at(i)->set_xticks(xticks);
        axes.at(i)->print_axis(cr);
        axes.at(i)->trace_all(cr, datas);
        axes.at(i)->print_legend(cr);
      //  black.apply(cr);
        axes.at(i)->print_title(cr);
    }
    plot_text t_time("Time/s");
    t_time.print(cr,axes.at(0)->get_position().get_x0()+axes.at(0)->get_position().get_length()*0.5,h-1,'c','b');
}

void plot::add_data(plot_data data) {
    datas.push_back(data);
}

void plot::add_data(comtrade Com, int nfile) {
    vector<int> a;

    int count=0;

    while(count < total_signals.size() && total_signals.at(count)[0]!= nfile ){
        count++;
    }
//    cout<<total_signals.at(count)[0]<<"  "<<nfile<<endl;
    while(count < total_signals.size() && total_signals.at(count)[0]== nfile){
        a.push_back(total_signals.at(count)[1]);
        count++;
    }
    for(int i =0; i < a.size() ;++i){
        cout<<"a = "<<a.at(i)<<endl;
    }

    datas.push_back(Com.get_data(a));
    cout<<"size datas =" <<datas.size()<<endl;
}

void plot::set_index() {
    vector<plot_index> b;

    for(int i=0; i< axes.size(); ++i) {
        //cout<<"Entrando al for: i: "<<i<<endl;
            b=axes.at(i)->get_index_all();
            total_signals.insert(total_signals.end(), b.begin(), b.end());
    }

    sort( total_signals.begin(), total_signals.end() );
    total_signals.erase( unique( total_signals.begin(), total_signals.end() ), total_signals.end());

    for(int i=0; i< total_signals.size(); ++i){
        cout<<total_signals.at(i)[0] << "   " << total_signals.at(i)[1] << endl;
    }
}

void plot::set_xticks(plot_xticks xticks) {
    this->xticks = xticks;
}
