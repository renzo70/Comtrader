//
// Created by renzo on 11/04/23.
//

#include "SignalFile.hpp"
#include "logger.hpp"

void SignalFile::registerObserver(Signal *observer) {
    observers.push_back(observer);
}

void SignalFile::printObservers() {
    LOG_DEBUG("Entering void SignalFile::printObservers()");
    LOG_INFO("Printing observers: "+to_string(observers.size()));
    //cout<<"Printing observers: "<<observers.size()<<endl;
    for(int i=0; i<observers.size();++i){
        LOG_INFO("Observer "+to_string(i)+": "+observers[i]->get_ch_id());
        //cout<<"idxs[i] "<<observers[i]->get_index()<<" "<<observers[i]->get_ch_id()<<endl;
    }
    LOG_DEBUG("Exiting void SignalFile::printObservers()");
}
