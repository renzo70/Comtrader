//
// Created by renzo on 11/04/23.
//

#ifndef COMTRADER_SIGNALFILE_HPP
#define COMTRADER_SIGNALFILE_HPP
#include "Signal.hpp"

class SignalFile {

protected:
    vector<Signal*> observers;

public:
    //virtual ~SignalFile() = default;
    void printObservers();
    void registerObserver(Signal* observer);
    virtual float getTime(int index) = 0;
    //void removeObserver(Signal* observer);
    virtual void loadSignals() = 0;
    virtual void loadSignals(limits xLim) = 0;


};


#endif //COMTRADER_SIGNALFILE_HPP
