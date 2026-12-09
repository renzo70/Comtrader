//
// Created by renzo.espinoza on 22/12/2020.
//

#include "cfg_digital.hpp"
#include <sstream>

cfg_digital::cfg_digital(string line, string rev_year) {

    string token;
    istringstream ss(line);

    getline(ss,token,',');
    Dn=stoi(token);
    //cout<<Dn<<endl;

    getline(ss,token,',');
    ch_id=token;
    //cout<<ch_id<<endl;

    // 1999 and 2013 carry ph and ccbm; only the 1991 line (no year) lacks them
    if(rev_year!="1991"){
        getline(ss,token,',');
        ph=token;
        //cout<<ph<<endl;
        getline(ss,token,',');
        ccbm=token;
        //cout<<ccbm<<endl;
    }

    getline(ss,token,',');
    y=stoi(token);
    //cout<<y<<endl;

    ss.clear();
}

cfg_digital::~cfg_digital() {

}

int cfg_digital::get_Dn() const {
    return Dn;
}

string cfg_digital::get_ch_id() const {
    return ch_id;
}

string cfg_digital::get_ph() const {
    return ph;
}

string cfg_digital::get_ccbm() const {
    return ccbm;
}
