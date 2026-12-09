//
// Created by renzo on 1/9/21.
//

//#include <iostream>
#include "Signal.hpp"
#include "Comtrade.hpp"
#include "logger.hpp"

Signal::Signal() {

}
Signal::Signal(SignalFile *signalFile, string ch_id, char type) : type(type) {
    this->signalFile = signalFile;
    set_ch_id(ch_id);
    Comtrade *comtradeFile = dynamic_cast<Comtrade*>(signalFile);

    if (comtradeFile) {
        this->index = comtradeFile->get_index(get_type(), ch_id);
    }
    signalFile->registerObserver(this);
}

string Signal::get_ch_id() {
    return ch_id;
}
/*
Signal::~Signal() {
    // Eliminar esta instancia de Signal del registro de la clase Comtrade
    comtrade_obj->remove_observer(this);
}
*/
void Signal::update_signal_values() {
}

int Signal::get_index() {
    return index;
}

void Signal::load_val(float val) {
    values.push_back(val);
}

bool Signal::operator<(const Signal& other) const {
    // Primero, comparamos el tipo de señal
    if (get_type() != other.get_type()) {
        // Si la señal actual es 'A' y la otra es 'D', entonces la señal actual es "menor"
        return get_type() == 'A';
    }
    // Si ambos tipos de señal son iguales, comparamos el índice
    return index < other.index;
}

void Signal::print_values() {
    LOG_DEBUG("Entering void Signal::print_values()");
    LOG_INFO("Printing values of signal " + ch_id);
    for (int i = 0; i < values.size(); i++) {
        cout << values[i] << endl;
    }
    LOG_DEBUG("Exiting void Signal::print_values()");
}

void Signal::set_values(vector<float> values) {
    this->values = values;
}

vector<float> Signal::get_values() {
    return this->values;
}

void Signal::set_ch_id(string ch_id) {
    this->ch_id = ch_id;
    this->label = ch_id;
}

void Signal::set_label(string label) {
    this->label = label;
}

float Signal::get_Time(int index) {
    return signalFile->getTime(index);
}

void Signal::print_Time() {
    for (int i = 0; i < values.size(); i++) {
        cout << get_Time(i) << endl;
    }
}

string Signal::get_label() {
    return label;
}
/*
void Signal::set_type(char type) {
    this->type = type;
}
*/
/*

*/
SignalFile *Signal::getSignalFile() {
    return signalFile;
}

Signal::Signal(SignalFile *signalFile) {
    this->signalFile = signalFile;
}

char Signal::get_type() const {
    return this->type;
}
