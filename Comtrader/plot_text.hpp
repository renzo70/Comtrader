//
// Created by renzo on 1/21/21.
//

#ifndef COMTRADER_PLOT_TEXT_HPP
#define COMTRADER_PLOT_TEXT_HPP

#include <iostream>
#include <string>
#include <sstream>
#include <iomanip>
#include <vector>
#include <cairommconfig.h>
#include <cairomm/cairomm.h>
#include <cmath>

using namespace std;

class plot_text {
private:
    string text;
public:
    plot_text();
    plot_text(string text);
    plot_text(float val, int pr);
    Cairo::TextExtents print(Cairo::RefPtr<Cairo::Context> cr, float x, float y, char align='l', char valign = 'b');
    Cairo::TextExtents print_vertical(Cairo::RefPtr<Cairo::Context> cr, float x, float y, char align='l', char valign = 'b');
};


#endif //COMTRADER_PLOT_TEXT_HPP
