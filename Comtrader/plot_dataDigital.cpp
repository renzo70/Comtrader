//
// Created by renzo.espinoza on 13/01/2021.
//

#include "plot_dataDigital.hpp"

plot_dataDigital::plot_dataDigital() {

}

plot_dataDigital::plot_dataDigital(vector<vector<float>> time_change, vector<int> idxs) {
    //this->status_ini = status_ini;
    this->time_change = time_change;
    this->idxs = idxs;
}
