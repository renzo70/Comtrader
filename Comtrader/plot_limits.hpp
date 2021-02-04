//
// Created by renzo.espinoza on 30/12/2020.
//

#ifndef COMTRADER_PLOT_LIMITS_HPP
#define COMTRADER_PLOT_LIMITS_HPP


class plot_limits {
private:
    float min;
    float max;
    bool autoSet;
//    float vmin;
//    float vmax;
public:
    plot_limits();
    plot_limits(float min, float max);
    float get_min();
    float get_max();
    //virtual float get_vmin()=0;
    //virtual float get_vmax()=0;
    void set_min(float min);
    void set_max(float max);
    bool isAuto();
    //void set_vmin(float vmin);
    //void set_vmax(float vmax);
};


#endif //COMTRADER_PLOT_LIMITS_HPP
