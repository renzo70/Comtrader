//
// Created by renzo on 1/9/21.
//

#include "plot_color.hpp"

plot_color::plot_color() {

}

plot_color::plot_color(double R, double G, double B, double A) {
    this->R = R;
    this->G = G;
    this->B = B;
    this->A = A;
}

void plot_color::setAlpha(double A) {
    this->A = A;
}

void plot_color::setRGB(double R, double G, double B) {
    this->R = R;
    this->G = G;
    this->B = B;
}

plot_color::plot_color(char flag, double A) {
    this->A = A;

    switch(flag){
            /* Matlab colors */
        case 'y': this->R=1; this->G=1; this->B=0; break;
        case 'm': this->R=1; this->G=0; this->B=1; break;
        case 'c': this->R=0; this->G=1; this->B=1; break;
        case 'r': this->R=1; this->G=0; this->B=0; break;
        case 'g': this->R=0; this->G=1; this->B=0; break;
        case 'b': this->R=0; this->G=0; this->B=1; break;
        case 'w': this->R=1; this->G=1; this->B=1; break;
        case 'k': this->R=0; this->G=0; this->B=0; break;
        case 'G': this->R=0.5; this->G=0.5; this->B=0.5; break;

            /* New Matlab colors */
        case '1': this->R=0; this->G=0.447; this->B=0.741; break;
        case '2': this->R=0.85; this->G=0.325; this->B=0.098; break;
        case '3': this->R=0.929; this->G=0.694; this->B=0.125; break;
        case '4': this->R=0.494; this->G=0.184; this->B=0.556; break;
        case '5': this->R=0.466; this->G=0.674; this->B=0.188; break;
        case '6': this->R=0.301; this->G=0.745; this->B=0.933; break;
        case '7': this->R=0.635; this->G=0.078; this->B=0.184; break;
    }
}

void plot_color::apply(Cairo::RefPtr<Cairo::Context> cr) {
    cr->set_source_rgba(R,G,B,A);
}

