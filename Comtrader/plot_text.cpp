//
// Created by renzo on 1/21/21.
//

#include "plot_text.hpp"

plot_text::plot_text() {

}

plot_text::plot_text(string text) {
    this->text = text;
}

plot_text::plot_text(float val, int pr) {
    ostringstream buff;
    buff<<fixed<<setprecision(pr)<<val;
    text = buff.str();
}

Cairo::TextExtents plot_text::print(Cairo::RefPtr<Cairo::Context> cr, float x, float y, char align, char valign) {
    Cairo::TextExtents extents;
    float xc, yc;
    cr->get_text_extents(text, extents);
    switch (align) {
        case 'l':
            xc = x;
            break;
        case 'c':
            xc=x-extents.width*0.5;
            break;
        case 'r':
            xc=x-extents.width;
            break;
    }
    switch (valign) {
        case 't':
            yc = y + extents.height;
            break;
        case 'c':
            yc = y + extents.height*0.5;
            break;
        case 'b':
            yc = y;
            break;
    }

    cr->move_to(xc, yc);
    cr->show_text(text);

    return extents;
}

Cairo::TextExtents
plot_text::print_vertical(Cairo::RefPtr<Cairo::Context> cr, float x, float y, char align, char valign) {
    cr->save();
    const double ang = -M_PI*0.5;
    Cairo::TextExtents extents;
    float xc, yc;
    cr->get_text_extents(text, extents);
    switch (align) {
        case 'l':
            xc = x;
            break;
        case 'c':
            xc=x-extents.width*0.5;
            break;
        case 'r':
            xc=x-extents.width;
            break;
    }
    switch (valign) {
        case 't':
            yc = y + extents.height;
            break;
        case 'c':
            yc = y + extents.height*0.5;
            break;
        case 'b':
            yc = y;
            break;
    }

    xc = x -1;
    yc = y+extents.width*0.5;
    cr->move_to(xc, yc);
    cr->rotate(ang);
    cr->show_text(text);
    cr->restore();

    return extents;


}
