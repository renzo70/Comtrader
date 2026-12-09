//
// Created by renzo.espinoza on 30/12/2020.
//

#ifndef COMTRADER_LIMITS_HPP
#define COMTRADER_LIMITS_HPP


class limits {
private:
    float min;
    float max;
    bool autoSet;
public:
    limits();
    limits(float min, float max);
    float getMin();
    float getMax();
    void setMin(float min);
    void setMax(float max);
    bool isAuto();
};


#endif //COMTRADER_LIMITS_HPP
