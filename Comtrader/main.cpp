#include<iostream>
#include<vector>
#include<cmath>
#include<cairomm/surface.h>
#include"comtrade.hpp"
#include "plot.hpp"
#include "plot_axe.hpp"
#include "plot_axeAnalog.hpp"
#include "plot_analog.hpp"
#include "plot_point.hpp"
//#include "plot_position.hpp"

using namespace std;

int main(int argc, char **argv){

    vector<comtrade> Comtrades;

    vector<vector<float>> values;
    vector<float> val;
    vector<float> val2;
    vector<float> time;
    vector<vector<float>> times;
    for(int i=0; i<200; ++i){
        time.push_back(i*14.0/200.0);
        val.push_back(sin(time.at(i))*1.4);
        val2.push_back(cos(time.at(i))*1.4);
    }
    //values.push_back(val);
    //values.push_back(val2);
//    plot_dataAnalogCurve cur1(&val, 0);
//    plot_dataAnalogCurve cur2(&val2, 1);

//    plot_dataAnalog dA;
//    dA.load_time(&time);
//    dA.add_curve(cur1);
//    dA.add_curve(cur2);

    cout<<"Hola COMTRADE"<<endl;

//    for(int i=1; i<argc; ++i) {
//        Comtrades.emplace_back(argv[i]);
//    }

    plot Plots("DuasFontes.pdf", 422,623);

    //vector<double> dashes{7.0,1.0,1.0,1.0};
    vector<double> dashes{8.0,1.0,1.0,1.0};

    const float tshift = -0.0156;
    const float lw1 = 0.8;
    const float lw2 = 0.7;

    plot_analog va1_full({0,1},"RTDS:A",plot_color('1',0.9), lw1);
    plot_analog vb1_full({0,2},"RTDS:B",plot_color('2',0.9), lw1);
    plot_analog vc1_full({0,3},"RTDS:C",plot_color('4',0.9), lw1);
    plot_analog va2_full({0,4},"RTDS: A",plot_color('1',0.9), lw1);
    plot_analog vb2_full({0,5},"B",plot_color('2',0.9), lw1);
    plot_analog vc2_full({0,6},"C",plot_color('4',0.9), lw1);
    plot_analog va2_cosim({0,7},"RTDS+OPAL-RT: A",plot_color('r',0.9), lw2,0,dashes);
    plot_analog vb2_cosim({0,8},"B",plot_color('b',0.9), lw2,0,dashes);
    plot_analog vc2_cosim({0,9},"C",plot_color('k',0.9), lw2,0,dashes);
    plot_analog va3_full({0,10},"RTDS:A",plot_color('1',0.9), lw1);
    plot_analog vb3_full({0,11},"RTDS:B",plot_color('2',0.9), lw1);
    plot_analog vc3_full({0,12},"RTDS:C",plot_color('4',0.9), lw1);
    plot_analog va3_cosim({0,13},"Hybrid:A",plot_color('r',0.9), lw2,0,dashes);
    plot_analog vb3_cosim({0,14},"Hybrid:B",plot_color('b',0.9), lw2,0,dashes);
    plot_analog vc3_cosim({0,15},"Hybrid:C",plot_color('k',0.9), lw2,0,dashes);
    plot_analog va4_full({0,16},"RTDS:A",plot_color('1',0.9), lw1);
    plot_analog vb4_full({0,17},"RTDS:B",plot_color('2',0.9), lw1);
    plot_analog vc4_full({0,18},"RTDS:C",plot_color('4',0.9), lw1);
    plot_analog va4_cosim({0,19},"Hybrid:A",plot_color('r',0.9), lw2,0,dashes);
    plot_analog vb4_cosim({0,20},"Hybrid:B",plot_color('b',0.9), lw2,0,dashes);
    plot_analog vc4_cosim({0,21},"Hybrid:C",plot_color('k',0.9), lw2,0,dashes);

    //plot_digital dd1_cosim({1,1},"Hybrid:TRIP",plot_color('k',1.0), 7.0);
    //plot_digital dd1_full({0,1},"RTDS:TRIP",plot_color('b',1.0), 7.0,tshift);
    //plot_digital dd2_cosim({1,11},"Hybrid:CB",plot_color('k',1.0), 7.0);
    //plot_digital dd2_full({0,11},"RTDS:CB",plot_color('b',1.0), 7.0,tshift);

    plot_position p1(10,150,410,120);
    plot_position p2(10,300,410,120);
    plot_position p3(10,450,410,120);
    plot_position p4(10,600,410,120);
    plot_position p5(10,750,410,120);

    plot_limits xlim(0.00,0.192);
    plot_limits ylim1(-260,240);
    plot_limits ylim2(-280,270);
    plot_limits ylim3(-260,260);

    plot_axeAnalog uno(p1, xlim,ylim1, plot_color('k'),"BUS 1");
    plot_axeAnalog dos(p2, xlim,ylim2, plot_color('k'),"BUS 2");
    plot_axeAnalog tres(p3, xlim,ylim3, plot_color('k'),"BUS 3");
    plot_axeAnalog cuatro(p4, xlim,ylim3, plot_color('k'),"BUS 4");
    //plot_axeAnalog cinco(p5, xlim,ylim3, plot_color('k'),"BUS 5");

    uno.add_signal(va1_full);
    uno.add_signal(vb1_full);
    uno.add_signal(vc1_full);

    dos.add_signal(va2_full);
    dos.add_signal(vb2_full);
    dos.add_signal(vc2_full);
    dos.add_signal(va2_cosim);
    dos.add_signal(vb2_cosim);
    dos.add_signal(vc2_cosim);

    tres.add_signal(va3_full);
    tres.add_signal(vb3_full);
    tres.add_signal(vc3_full);
    tres.add_signal(va3_cosim);
    tres.add_signal(vb3_cosim);
    tres.add_signal(vc3_cosim);

    cuatro.add_signal(va4_full);
    cuatro.add_signal(vb4_full);
    cuatro.add_signal(vc4_full);
    cuatro.add_signal(va4_cosim);
    cuatro.add_signal(vb4_cosim);
    cuatro.add_signal(vc4_cosim);
/*
    cinco.add_signal(va4_full);
    cinco.add_signal(vb4_full);
    cinco.add_signal(vc4_full);
    cinco.add_signal(va4_cosim);
    cinco.add_signal(vb4_cosim);
    cinco.add_signal(vc4_cosim);
*/
    uno.set_ylabel("V/kV");
    dos.set_ylabel("V/kV");
    tres.set_ylabel("V/kV");
    cuatro.set_ylabel("V/kV");
    //cinco.set_ylabel("V/kV");

    vector<float> yt1{-200, 0, 200};
    plot_yticks yts1(yt1);
    uno.set_yticks(yts1);

    vector<float> yt2{-200, 0, 200};
    plot_yticks yts2(yt2);
    dos.set_yticks(yts2);
    tres.set_yticks(yts1);
    cuatro.set_yticks(yts1);
    //cinco.set_yticks(yts1);

    uno.nolegend();
    dos.set_y0_legend(4);
    tres.nolegend();
    cuatro.nolegend();
    //cinco.nolegend();

    Plots.add_axe(uno);
    Plots.add_axe(dos);
    Plots.add_axe(tres);
    Plots.add_axe(cuatro);
    //Plots.add_axe(cinco);

    Plots.set_index();

    vector<float> xt{0,0.02,0.04,0.06,0.08,0.10,0.12,0.14,0.16, 0.18};
    plot_xticks xts(xt);
    Plots.set_xticks(xts);

    string PATH1="/home/renzo/Projects/Opal-RTDS/Resultados/Comparacao/";
    comtrade Com1(PATH1+"DuasFontes.cfg",PATH1+"DuasFontes.dat");
    Com1.read_cfg();
    Plots.add_data(Com1, 0);

    Plots.print_axes();

    return 0;
}