//
// Created by renzo.espinoza on 22/12/2020.
//

#include "cfg_analog.hpp"
#include <sstream>

cfg_analog::cfg_analog(string line, string rev_year) {

    string token;
    istringstream ss(line);

    getline(ss,token,',');
    An = stoi(token);
    //cout<<An<<endl;

    getline(ss,ch_id,',');
    //cout<<ch_id<<endl;

    getline(ss,ph,',');
    //cout<<ph<<endl;

    getline(ss,ccbm,',');
    //cout<<ccbm<<endl;

    getline(ss,uu,',');
    //cout<<uu<<endl;

    getline(ss,token,',');
    a=stod(token);
    //cout<<a<<endl;

    getline(ss,token,',');
    b=stod(token);
    //cout<<b<<endl;

    getline(ss,token,',');
    skew=stod(token);
    //cout<<skew<<endl;

    getline(ss,token,',');
    min=stod(token);
    //cout<<min<<endl;

    getline(ss,token,',');
    max=stod(token);
    //cout<<max<<endl;

    // 1999 and 2013 carry primary, secondary and P/S; the 1991 line does not
    if(rev_year!="1991"){
        getline(ss,token,',');
        primary=stod(token);
        //cout<<primary<<endl;

        getline(ss,token,',');
        secondary=stod(token);
        //cout<<secondary<<endl;

        getline(ss,token,',');
        PS=token[0];
        //cout<<PS<<endl;
    }

    ss.clear();
}

cfg_analog::~cfg_analog() {
    // TODO Auto-generated destructor stub
}

float cfg_analog::calculate(int val) const {

    return val*a+b;
}

string cfg_analog::get_ch_id() const {
    return ch_id;
}
