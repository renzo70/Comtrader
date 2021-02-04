//
// Created by renzo on 1/14/21.
//

#ifndef COMTRADER_GLOBALS_HPP
#define COMTRADER_GLOBALS_HPP

#include <array>

using namespace std;

typedef array<int,2> plot_index;

inline  bool operator==(plot_index a, plot_index b){
    if (a[0]==b[0] && a[1]==b[1]) return true;
    else return false;
}

inline bool operator!=(plot_index a, plot_index b){
    return !(a==b);
}


#endif //COMTRADER_GLOBALS_HPP
