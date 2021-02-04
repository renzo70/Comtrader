//
// Created by renzo on 1/9/21.
//

#ifndef COMTRADER_PLOT_COLOR_HPP
#define COMTRADER_PLOT_COLOR_HPP

#include <iostream>
#include <string>
#include <vector>

#include <cairommconfig.h>
#include <cairomm/cairomm.h>
#include <cmath>

using namespace std;

class plot_color {
private:
    double R;
    double G;
    double B;
    double A;

public:
    plot_color();
    plot_color(double R, double G, double B, double A = 1.0);
    plot_color(char flag, double A = 1.0);
    void setRGB(double R, double G, double B);
    void setAlpha(double A);
    void apply(Cairo::RefPtr<Cairo::Context> cr);
};


#endif //COMTRADER_PLOT_COLOR_HPP
