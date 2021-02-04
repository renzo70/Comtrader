//
// Created by renzo on 1/5/21.
//

#include "plot_data.hpp"

plot_data::plot_data() {

}

plot_data::plot_data(plot_dataAnalog dataA, int nfile) {
    this->dataA = dataA;
    this->nfile = nfile;
}


plot_data::plot_data(plot_dataDigital dataD, int nfile) {
    this->dataD = dataD;
    this->nfile = nfile;
}

plot_data::plot_data(plot_dataAnalog dataA,  plot_dataDigital dataD, int nfile) {
    this->dataA = dataA;
    this->dataD = dataD;
    this->nfile = nfile;
}

void plot_data::load_dataAnalog(plot_dataAnalog dataA) {
    this->dataA = dataA;
}

plot_dataAnalog plot_data::get_dataAnalog() {
    return this->dataA;
}

void plot_data::load_dataDigital(plot_dataDigital dataD) {
    this->dataD = dataD;
}

plot_dataDigital plot_data::get_dataDigital() {
    return this->dataD;
}

/*
plot_data::plot_data(plot_dataAnalog dataA) {
    this->dataA = dataA;
}
*/