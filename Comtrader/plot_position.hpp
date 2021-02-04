//
// Created by renzo.espinoza on 30/12/2020.
//

#ifndef COMTRADER_PLOT_POSITION_HPP
#define COMTRADER_PLOT_POSITION_HPP
/*
#include <iostream>

using namespace std;
*/

class plot_position {
private:
    float x0;
    float y0;
    float l;
    float h;
public:
    plot_position();
    plot_position(float x0, float y0, float l, float h);
    float get_x0();
    float get_y0();
    float get_length();
    float get_height();
};


#endif //COMTRADER_PLOT_POSITION_HPP
