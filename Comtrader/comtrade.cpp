//
// Created by renzo.espinoza on 22/12/2020.
//

#include "comtrade.hpp"
#include <algorithm>
#include <sstream>
#include <boost/algorithm/string/trim.hpp>

comtrade::comtrade(string filenameCFG){
    this->filenameCFG = filenameCFG;
}

comtrade::comtrade(string filenameCFG, string filenameDAT){
    this->filenameCFG = filenameCFG;
    this->filenameDAT = filenameDAT;
}
/*
comtrade::comtrade(string filenameCFG, vector<string> analog_headers, vector<string> digital_headers) {
    string line;
    ifstream fileCFG;
    fileCFG.open(filenameCFG);
    getline(fileCFG,line);
    cout<<line<<endl;
    fileCFG.close();
}
*/
void comtrade::read_cfg() {
    string line;
    ifstream fileCFG;

    fileCFG.open(filenameCFG);
    getline(fileCFG,line);

    //cout<<line<<endl;

    istringstream ss(line);
    string token;
    size_t count_t = count(line.begin(),line.end(),',');
    //cout<<count_t<<endl;

//	size_t pos;
    if(count_t==1){
        getline(ss,token,',');
        station_name=token;
        getline(ss,token,',');
        rec_dev_id=token;
        rev_year="1991";
    }
    else{
        getline(ss,token,',');
        station_name=token;
        getline(ss,token,',');
        rec_dev_id=token;
        getline(ss,token,',');
        rev_year=token;
    }
    boost::algorithm::trim(station_name);
    boost::algorithm::trim(rec_dev_id);
    boost::algorithm::trim(rev_year);

    ss.clear();

    //cout<<station_name<<endl;
    //cout<<rec_dev_id<<endl;
    //cout<<rev_year<<endl;

    getline(fileCFG,token,',');
    TT=stoi(token);
    //cout<<TT<<endl;

    getline(fileCFG,token,',');
    A=stoi(token);
    //cout<<A<<endl;

    getline(fileCFG,token);
    D=stoi(token);
    //cout<<D<<endl;

    for(int i=0; i<A; ++i){
        getline(fileCFG,line);
        //cout<<line<<endl;
        analog_var.emplace_back(line, rev_year);
        //analog_var.push_back(analog_buff);
    }

    for(int i=0; i<D; ++i){
        getline(fileCFG, line);
        //cout<<line<<endl;
        digital_var.emplace_back(line,rev_year);
        //digital_var.push_back(digital_buff);
    }

    getline(fileCFG,token);
    If=stod(token);
    //cout<<"If="<<If<<endl;

    getline(fileCFG,token);
    nrates=stoi(token);
    //cout<<"nrates="<<nrates<<endl;

    getline(fileCFG,token,',');
    samp=stod(token);
    //cout<<"samp="<<samp<<endl;

    getline(fileCFG,token);
    endsamp=stoi(token);
    //cout<<"endsamp="<<endsamp<<endl;

    getline(fileCFG, Time1);
    //cout<<Time1<<endl;
    getline(fileCFG, TimeTrigger);
    //cout<<TimeTrigger<<endl;
    getline(fileCFG, ft);
    //cout<<ft<<endl;

    if(rev_year=="1999") {
        getline(fileCFG, token);
        timemult = stod(token);
        //cout << timemult << endl;
    }

    fileCFG.close();
}

comtrade::~comtrade() {
    // TODO Auto-generated destructor stub
}

plot_data comtrade::get_data(vector<int> idxs) {
    vector<int> idxs_analog;
    vector<int> idxs_digital;
    //cout<<"leyendo 1"<<endl;
    for(int ii=0; ii<idxs.size();++ii){
        cout<<"idxs[ii]"<<idxs[ii]<<endl;
        if (idxs.at(ii) < 0) idxs_digital.push_back(-idxs.at(ii));
        else idxs_analog.push_back(idxs.at(ii));
    }
    for(int ii=0; ii<idxs_digital.size();++ii) cout<<"idxs_digital:i:"<<idxs_digital[ii]<<endl;
    for(int ii=0; ii<idxs_analog.size();++ii) cout<<"idxs_analog:i:"<<idxs_analog[ii]<<endl;

    sort(idxs_digital.begin(),idxs_digital.end());
    //cout<<"leyendo 2"<<endl;
    plot_data data;
    //vector<bool> now_status;
    if(!idxs.empty()) {
        //cout<<"leyendo 333"<<endl;
        vector<float> min_values;
        vector<float> max_values;
        //vector<vector<float>> *full_valuesPrt;
        vector<vector<float>> full_values;
        vector<vector<float>> digital_change_times(idxs_digital.size());
        //vector<bool> ini_status(idxs_digital.size());
        bool b_bool;
        vector<bool> now_status;
        float now_time;

        for(int it=0;it<idxs_digital.size();++it){
            now_status.push_back(0);
        }

        //plot_dataDigital dataD;

        vector<float> line_float;

        ifstream fileDAT;
        string line;
        cout << "Reading file: " << filenameDAT << endl;
        fileDAT.open(filenameDAT);

        string token;

        int id, idd;
        for (int i = 0; i < endsamp; ++i) {
            getline(fileDAT, line);
            //cout << line << endl;

            istringstream ss(line);

            getline(ss, token, ',');
            getline(ss, token, ',');
            now_time = stof(token)*1e-6;
            line_float.push_back(now_time);
            //cout<<line_float[0]<<endl;
            id = 0;
            for (int j = 0; j < A ; ++j) {
                getline(ss, token, ',');
                if (id < idxs_analog.size() && j == idxs_analog[id] - 1) {
                    line_float.push_back(analog_var.at(j).calculate(stoi(token)));
                    //cout<<"idx = "<<idxs[id]<< " . j = "<<j<<endl;
                    id++;
                }
            }
           idd=0;
            for(int jd = 0; jd < D -1; ++jd){
                getline(ss, token, ',');
                //cout<<token<<endl;
                if (idd < idxs_digital.size() && jd == idxs_digital[idd] - 1) {
                    b_bool=stoi(token);
                    if(now_status.at(idd)!=b_bool){
                        digital_change_times.at(idd).push_back((now_time));
                        now_status.at(idd)=!now_status.at(idd);
                        cout<<i+1<<"  "<<digital_change_times.at(idd).at(0)<<endl;
                    }
                    idd++;
                }
            }

            full_values.push_back(line_float);
            if (i == 0) {
                min_values = line_float;
                max_values = line_float;
            } else {
                for (int xl = 0; xl < line_float.size(); ++xl) {
                    if (min_values[xl] > line_float[xl]) min_values[xl] = line_float[xl];
                    if (max_values[xl] < line_float[xl]) max_values[xl] = line_float[xl];
                }

            }

            line_float.clear();

        }
        fileDAT.close();
        //  *full_valuesPrt=full_values;

        plot_dataAnalog dataA(full_values, min_values, max_values, idxs_analog);
        plot_dataDigital dataD(digital_change_times, idxs_digital);
        data.load_dataAnalog(dataA);
        data.load_dataDigital(dataD);
    }
    return data;
}

