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

    if(rev_year=="1999"){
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
