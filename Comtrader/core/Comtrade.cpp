//
// Created by renzo.espinoza on 22/12/2020.
//

#include "Comtrade.hpp"
#include "Quoted.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <map>
#include <limits>
#include <set>
#include "logger.hpp"

namespace {
void trim_in_place(string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == string::npos) {
        value.clear();
        return;
    }
    const auto last = value.find_last_not_of(" \t\r\n");
    value = value.substr(first, last - first + 1);
}

bool blank(const string& field) {
    return field.find_first_not_of(" \t\r\n") == string::npos;
}

// The number a field of the .dat holds, or NaN where it holds none (an
// empty field, or text a recorder or a hand left there).
double number(const string& field) {
    const char* s = field.c_str();
    char* end = nullptr;
    const double v = std::strtod(s, &end);
    if (end == s) return std::numeric_limits<double>::quiet_NaN();
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    return *end == '\0' ? v : std::numeric_limits<double>::quiet_NaN();
}

double parse_comtrade_timestamp(const string& value) {
    int day = 0;
    int month = 0;
    int year = 0;
    int hour = 0;
    int minute = 0;
    double seconds = 0.0;
    if (std::sscanf(value.c_str(), "%d/%d/%d,%d:%d:%lf", &day, &month, &year, &hour, &minute, &seconds) != 6) {
        return 0.0;
    }

    std::tm tm_value{};
    tm_value.tm_mday = day;
    tm_value.tm_mon = month - 1;
    tm_value.tm_year = year - 1900;
    tm_value.tm_hour = hour;
    tm_value.tm_min = minute;
    tm_value.tm_sec = static_cast<int>(seconds);
    tm_value.tm_isdst = -1;

    const double whole = static_cast<double>(std::mktime(&tm_value));
    return whole + (seconds - static_cast<int>(seconds));
}

string format_comtrade_timestamp(double absolute_seconds) {
    auto whole_seconds = static_cast<std::time_t>(absolute_seconds);
    const double fraction = absolute_seconds - static_cast<double>(whole_seconds);
    std::tm* tm_value = std::localtime(&whole_seconds);
    if (tm_value == nullptr) {
        return "";
    }

    std::ostringstream out;
    out << std::setfill('0')
        << std::setw(2) << tm_value->tm_mday << "/"
        << std::setw(2) << (tm_value->tm_mon + 1) << "/"
        << std::setw(4) << (tm_value->tm_year + 1900) << ","
        << std::setw(2) << tm_value->tm_hour << ":"
        << std::setw(2) << tm_value->tm_min << ":"
        << std::setw(2) << tm_value->tm_sec << "."
        << std::setw(6) << static_cast<int>(fraction * 1000000.0 + 0.5);
    return out.str();
}

}

Comtrade::Comtrade(string filenameCFG)
        : filenameCFG(filenameCFG) {
    if(filenameCFG.substr(filenameCFG.size()-3,3)=="cfg")
        this->filenameDAT = filenameCFG.substr(0,filenameCFG.size()-3)+"dat";
    if(filenameCFG.substr(filenameCFG.size()-3,3)=="CFG")
        this->filenameDAT = filenameCFG.substr(0,filenameCFG.size()-3)+"DAT";
}

Comtrade::Comtrade(string filenameCFG, string filenameDAT)
        : filenameCFG(filenameCFG), filenameDAT(filenameDAT) {
}

void Comtrade::read_cfg() {
    string line;
    ifstream fileCFG;

    LOG_INFO("Opening "+filenameCFG);
    fileCFG.open(filenameCFG);
    if(!fileCFG.is_open()){
        LOG_ERROR("Error opening "+filenameCFG);
        throw std::runtime_error("cannot open " + filenameCFG);
    }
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
    trim_in_place(station_name);
    trim_in_place(rec_dev_id);
    trim_in_place(rev_year);
    cfg_warnings.clear();
    // no revision year is 1991's first line
    if (rev_year.empty()) rev_year = "1991";
    else if (rev_year != "1991" && rev_year != "1999" && rev_year != "2013")
        cfg_warnings.push_back("revision " + quotedText(rev_year) + " is none of C37.111's (1991, 1999, 2013): read as 1999");

    ss.clear();

    //cout<<station_name<<endl;
    //cout<<rec_dev_id<<endl;
    //cout<<rev_year<<endl;

    // TT,##A,##D
    auto need = [&](bool got, const string& what) {
        if (!got) throw std::runtime_error(filenameCFG + ": cut short before " + what);
    };
    auto count_of = [&](const string& field, const string& what) {
        try {
            return stoi(field);
        } catch (const std::exception&) {
            throw std::runtime_error(filenameCFG + ": " + quotedText(field) + " is not " + what);
        }
    };
    need(static_cast<bool>(getline(fileCFG, line)), "the channel counts");
    {
        istringstream counts(line);
        string tt, aa, dd;
        getline(counts, tt, ',');
        getline(counts, aa, ',');
        getline(counts, dd);
        TT = count_of(tt, "the number of channels");
        A = count_of(aa, "the number of analog channels");
        D = count_of(dd, "the number of status channels");
        if (A < 0 || D < 0) throw std::runtime_error(filenameCFG + ": a negative number of channels");
        if (TT != A + D)
            cfg_warnings.push_back("it counts " + to_string(TT) + " channels, " + to_string(A) + " analog and "
                                   + to_string(D) + " status: read as " + to_string(A + D));
    }
    LOG_INFO("Total signals: "+to_string(TT)+". ("+to_string(A)+" analog, "+to_string(D)+" digital)");
    for(int i=0; i<A; ++i){
        need(static_cast<bool>(getline(fileCFG,line)), "analog channel " + to_string(i + 1));
        //cout<<line<<endl;
        analog_var.emplace_back(line, rev_year);
        //analog_var.push_back(analog_buff);
    }

    for(int i=0; i<D; ++i){
        need(static_cast<bool>(getline(fileCFG, line)), "status channel " + to_string(i + 1));
        //cout<<line<<endl;
        digital_var.emplace_back(line,rev_year);
        //digital_var.push_back(digital_buff);
    }

    // A channel is named by its ch_id: one with none takes its kind and
    // number (A3, D12), one that repeats another's gets _2, _3 (a recorder
    // may give the same name to two lines' VA). Otherwise one of them would
    // be lost: the record keeps its channels by name.
    {
        auto unique = [&](auto& channels, const char kind) {
            std::set<string> used;
            for (std::size_t i = 0; i < channels.size(); ++i) {
                string id = channels[i].get_ch_id();
                trim_in_place(id);
                const string was = id;
                bool renamed = false;
                if (id.empty()) {
                    id = string(1, kind) + to_string(i + 1);
                    renamed = true;
                }
                if (used.count(id) != 0) {
                    int k = 2;
                    while (used.count(id + "_" + to_string(k)) != 0) ++k;
                    id += "_" + to_string(k);
                    renamed = true;
                }
                used.insert(id);
                if (renamed) {
                    channels[i].set_ch_id(id);
                    cfg_warnings.push_back(string(kind == 'A' ? "analog" : "status") + " channel " + to_string(i + 1) +
                                           (was.empty() ? " has no name" : " repeats the name " + was) + ": read as " + id);
                }
            }
        };
        unique(analog_var, 'A');
        unique(digital_var, 'D');
    }

    // the line frequency: non-critical, an empty one is unknown (0)
    need(static_cast<bool>(getline(fileCFG,token)), "the line frequency");
    trim_in_place(token);
    If = 0.0;
    if (!token.empty()) {
        try { If = stod(token); } catch (const std::exception&) {
            cfg_warnings.push_back("line frequency " + quotedText(token) + " is not a number: taken as unknown");
        }
    }

    need(static_cast<bool>(getline(fileCFG,token)), "the number of sampling rates");
    nrates = count_of(token, "the number of sampling rates");

    // one "samp,endsamp" line per rate; with nrates 0 (no fixed rate, the
    // .dat stamps give the times) still one line, "0,endsamp". endsamp is
    // the number of the last sample at that rate, counted from the first.
    rate_table.clear();
    for (int k = 0; k < std::max(nrates, 1); ++k) {
        need(static_cast<bool>(getline(fileCFG,line)), "sampling rate " + to_string(k + 1));
        const auto comma = line.find(',');
        try {
            rate_table.push_back({stod(line.substr(0, comma)),
                                  comma == string::npos ? throw std::runtime_error("") : stol(line.substr(comma + 1))});
        } catch (const std::exception&) {
            throw std::runtime_error(filenameCFG + ": " + quotedText(line) + " is not a sampling rate and its last sample");
        }
    }
    // a rate of one sampling rate that is none (0, negative, not a number):
    // C37.111's way to say that the stamps give the times, as nrates 0 does
    const auto g = [](double v) { char b[32]; std::snprintf(b, sizeof b, "%g", v); return string(b); };
    if (nrates == 1 && !(std::isfinite(rate_table.front().first) && rate_table.front().first > 0)) {
        cfg_warnings.push_back("the sampling rate '" + g(rate_table.front().first) +
                               "' is not one: the times are taken from the .dat's stamps");
        nrates = 0;
        rate_table.front().first = 0.0;
    }
    for (const auto& [rate, last] : rate_table)
        if (nrates > 1 && !(std::isfinite(rate) && rate > 0))
            throw std::runtime_error(filenameCFG + ": a sampling rate of " + g(rate) + " Hz, among " +
                                     to_string(nrates) + " (each must be above 0)");
    if (rate_table.back().second < 0)
        throw std::runtime_error(filenameCFG + ": the last sample is numbered " + to_string(rate_table.back().second));
    samp = rate_table.front().first;
    endsamp = static_cast<int>(std::min<long>(rate_table.back().second, std::numeric_limits<int>::max()));

    getline(fileCFG, Time1);
    trim_in_place(Time1);
    //cout<<Time1<<endl;
    getline(fileCFG, TimeTrigger);
    trim_in_place(TimeTrigger);
    //cout<<TimeTrigger<<endl;
    getline(fileCFG, token);

    // the line may end in CR (a Windows file) or not
    trim_in_place(token);
    for (char& c : token) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    if (token == "BINARY") ft = 0;
    else if (token == "ASCII") ft = 1;
    else if (token == "BINARY32") ft = 2;
    else if (token == "FLOAT32") ft = 3;
    else throw std::runtime_error("unknown .dat file type in the .cfg: " + quotedText(token));
    LOG_INFO("DAT FORMAT: " + token);

    //cout<<ft<<endl;

    // the time multiplier: 1999 and 2013 (1991 has none)
    if(rev_year!="1991") {
        LOG_INFO("Recognized as " + rev_year + " version");
        if (getline(fileCFG, token)) {
            trim_in_place(token);
            if (!token.empty()) {
                const double m = number(token);
                if (std::isfinite(m) && m > 0) timemult = m;
                else cfg_warnings.push_back("time multiplier " + quotedText(token) + " is not one: taken as 1");
            }
        }
    }
    // 2013: time_code,local_code then tmq_code,leapsec
    if (rev_year == "2013") {
        auto pair_of = [&](string& first, string& second) {
            if (!getline(fileCFG, token)) return;
            const auto comma = token.find(',');
            first = token.substr(0, comma);
            second = comma == string::npos ? string() : token.substr(comma + 1);
            trim_in_place(first);
            trim_in_place(second);
        };
        pair_of(time_code, local_code);
        pair_of(tmq_code, leapsec);
    }
    fileCFG.close();
}

Comtrade::~Comtrade() {
    // TODO Auto-generated destructor stub
}

void Comtrade::read_ascii(vector<int> idxs_analog, vector<int>idxs_digital)
{
    LOG_DEBUG("Starting Comtrade::read_ascii method");
    vector<float> min_values;
    vector<float> max_values;
    bool b_bool;
    vector<bool> now_status;
    float now_time;

    for(int it=0;it<idxs_digital.size();++it){
        now_status.push_back(0);
    }
    vector<float> line_float;

    ifstream fileDAT;
    string line;

    LOG_INFO("Opening " + filenameDAT);
    fileDAT.open(filenameDAT);
    if(!fileDAT.is_open()){
        LOG_ERROR("Error opening " + filenameDAT);
        throw std::runtime_error("cannot open " + filenameDAT);
    }
    string token;

    int id, idd;
    for (int i = 0; i < endsamp; ++i) {
        getline(fileDAT, line);
        //cout << line << endl;

        istringstream ss(line);

        getline(ss, token, ',');
        getline(ss, token, ',');
        now_time = stof(token)*1e-6*timemult;
        Time.push_back(now_time);
        //cout<<line_float[0]<<endl;
        id = 0;
        for (int j = 0; j < A ; ++j) {
            getline(ss, token, ',');
            if (id < idxs_analog.size() && j == idxs_analog[id] - 1) {
                observers.at(id)->load_val(analog_var.at(j).calculate(stoi(token)));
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

                    //digital_change_times.at(idd).push_back((now_time));
                    observers.at(idd+id)->load_val(now_time);
                    now_status.at(idd)=!now_status.at(idd);
                    //cout<<i+1<<"  "<<digital_change_times.at(idd).at(0)<<endl;
                }
                idd++;
            }
        }
    }
    fileDAT.close();
    LOG_DEBUG("Leaving Comtrade::read_ascii method");
}

void Comtrade::read_binary(vector<int> idxs_analog, vector<int> idxs_digital) {
    LOG_DEBUG("Starting Comtrade::read_binary method");

    vector<float> min_values;
    vector<float> max_values;
    //vector<vector<float>> full_values;
    vector<vector<float>> digital_change_times(idxs_digital.size());
    vector<bool> now_status;
    vector<bool> digital_values;
    //vector<float> line_float;
    bool b_bool;
    float now_time;
    int it, jt, id, idd;
    char sbuff[20];
    //char ibuff;
    float fbuff;
    bool bbuff;
    int ibuff;
    unsigned int mask;

    for(int it=0;it<idxs_digital.size();++it){
        now_status.push_back(0);
    }

    ifstream fileDAT;

    LOG_INFO("Opening " + filenameDAT);
    fileDAT.open(filenameDAT, ios::binary | ios::in);
    if(!fileDAT.is_open()){
        LOG_ERROR("Error opening " + filenameDAT);
        throw std::runtime_error("cannot open " + filenameDAT);
    }
    //cout<<endsamp<<endl;
    for (int i = 0; i < endsamp ; ++i) {
        //cout<<i<<endl;

        fileDAT.read((char *)&ibuff, 4);
        fileDAT.read( (char *)&ibuff, 4);

        now_time = ibuff * 1E-6;
        Time.push_back(now_time);

        //cout<<now_time<<"   ";

        id = 0;
        if (A > 0) {
            for (int j = 0; j < A; ++j) {
                const double raw = readAnalogRaw(fileDAT);
                if (id < idxs_analog.size() && j == idxs_analog[id] - 1) {
                    observers.at(id)->load_val(analog_var.at(j).physical(raw));
                    //cout<<j<<"   "<< line_float.back()<<endl;
                    id++;
                }
            }
        }
        if (D > 0) {
            idd = 0;
            for (int jd = 0; jd < ceil(D * 0.062500); ++jd) {
                fileDAT.read( (char *)&ibuff, 2);
                mask = 1;
                while (idd < D && idd < 16 * (jd + 1)) {
                    b_bool = (ibuff & mask) ?1:0;
                    //cout<<now_time<<"   "<<b_bool<<endl;
                    digital_values.push_back(b_bool);
                    idd++;
                    mask = mask << 1;
                }
            }
            idd=0;
            for(int jd=0; jd < D ; ++jd) {
                if (idd < idxs_digital.size() && jd == (idxs_digital[idd] - 1)) {
                    //cout<<"Entrando al IF"<< jd<< endl;
                    if (now_status.at(idd) != digital_values.at(jd)) {
                        observers.at(idd+id)->load_val(now_time);
                        //now_status.at(idd)=!now_status.at(idd);
                        //digital_change_times.at(idd).push_back((now_time));
                        //cout<<now_time<<"   "<<endl;
                        now_status.at(idd) = !now_status.at(idd);
                        //cout <<"CHANGE"<< i + 1 << "  " << digital_change_times.at(idd).at(0) << endl;
                    }
                    idd++;
                }
            }
            digital_values.clear();
        }

    }
    fileDAT.close();

    LOG_DEBUG("Leaving Comtrade::read_binary method");
}
void Comtrade::read_ascii(vector<int> idxs_analog, vector<int>idxs_digital, limits xLim)
{
    LOG_DEBUG("Starting Comtrade::read_ascii method");
    vector<float> min_values;
    vector<float> max_values;
    bool b_bool;
    vector<bool> now_status;
    float now_time;

    for(int it=0;it<idxs_digital.size();++it){
        now_status.push_back(0);
    }
    vector<float> line_float;

    ifstream fileDAT;
    string line;

    LOG_INFO("Opening " + filenameDAT);
    fileDAT.open(filenameDAT);
    if(!fileDAT.is_open()){
        LOG_ERROR("Error opening " + filenameDAT);
        throw std::runtime_error("cannot open " + filenameDAT);
    }

    string token;

    int id, idd;
    for (int i = 0; i < endsamp; ++i) {
        getline(fileDAT, line);
        //cout << line << endl;

        istringstream ss(line);

        getline(ss, token, ',');
        getline(ss, token, ',');
        now_time = stof(token)*1e-6*timemult;
        Time.push_back(now_time);
        if(now_time > xLim.getMax()) break;
        //cout<<line_float[0]<<endl;
        id = 0;
        for (int j = 0; j < A ; ++j) {
            getline(ss, token, ',');
            if (id < idxs_analog.size() && j == idxs_analog[id] - 1) {
                observers.at(id)->load_val(analog_var.at(j).calculate(stoi(token)));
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

                    //digital_change_times.at(idd).push_back((now_time));
                    observers.at(idd+id)->load_val(now_time);
                    now_status.at(idd)=!now_status.at(idd);
                    //cout<<i+1<<"  "<<digital_change_times.at(idd).at(0)<<endl;
                }
                idd++;
            }
        }
    }
    fileDAT.close();
    LOG_DEBUG("Leaving Comtrade::read_ascii method");
}

void Comtrade::read_binary(vector<int> idxs_analog, vector<int> idxs_digital, limits xLim){
    LOG_DEBUG("Starting Comtrade::read_binary method");
    vector<float> min_values;
    vector<float> max_values;
    //vector<vector<float>> full_values;
    vector<vector<float>> digital_change_times(idxs_digital.size());
    vector<bool> now_status;
    vector<bool> digital_values;
    //vector<float> line_float;
    bool b_bool;
    float now_time;
    int it, jt, id, idd;
    char sbuff[20];
    //char ibuff;
    float fbuff;
    bool bbuff;
    int ibuff;
    unsigned int mask;

    for(int it=0;it<idxs_digital.size();++it){
        now_status.push_back(0);
    }
    ifstream fileDAT;
    LOG_INFO("Opening " + filenameDAT);
    fileDAT.open(filenameDAT, ios::binary | ios::in);
    if(!fileDAT.is_open()){
        LOG_ERROR("Error opening " + filenameDAT);
        throw std::runtime_error("cannot open " + filenameDAT);
    }
    //cout<<endsamp<<endl;
    for (int i = 0; i < endsamp ; ++i) {
        //cout<<i<<endl;

        fileDAT.read((char *)&ibuff, 4);
        fileDAT.read( (char *)&ibuff, 4);

        now_time = ibuff * 1E-6;
        Time.push_back(now_time);

        if(now_time > xLim.getMax()) break;
        //cout<<now_time<<"   ";

        id = 0;
        if (A > 0) {
            for (int j = 0; j < A; ++j) {
                const double raw = readAnalogRaw(fileDAT);
                if (id < idxs_analog.size() && j == idxs_analog[id] - 1) {
                    observers.at(id)->load_val(analog_var.at(j).physical(raw));
                    //cout<<j<<"   "<< line_float.back()<<endl;
                    id++;
                }
            }
        }
        if (D > 0) {
            idd = 0;
            for (int jd = 0; jd < ceil(D * 0.062500); ++jd) {
                fileDAT.read( (char *)&ibuff, 2);
                mask = 1;
                while (idd < D && idd < 16 * (jd + 1)) {
                    b_bool = (ibuff & mask) ?1:0;
                    //cout<<now_time<<"   "<<b_bool<<endl;
                    digital_values.push_back(b_bool);
                    idd++;
                    mask = mask << 1;
                }
            }
            idd=0;
            for(int jd=0; jd < D ; ++jd) {
                if (idd < idxs_digital.size() && jd == (idxs_digital[idd] - 1)) {
                    //cout<<"Entrando al IF"<< jd<< endl;
                    if (now_status.at(idd) != digital_values.at(jd)) {
                        observers.at(idd+id)->load_val(now_time);
                        //now_status.at(idd)=!now_status.at(idd);
                        //digital_change_times.at(idd).push_back((now_time));
                        //cout<<now_time<<"   "<<endl;
                        now_status.at(idd) = !now_status.at(idd);
                        //cout <<"CHANGE"<< i + 1 << "  " << digital_change_times.at(idd).at(0) << endl;
                    }
                    idd++;
                }
            }
            digital_values.clear();
        }

    }
    fileDAT.close();

    LOG_DEBUG("Leaving Comtrade::read_binary method");
}
double Comtrade::readAnalogRaw(std::istream& in) const {
    if (ft == 3) { float v = 0; in.read(reinterpret_cast<char*>(&v), 4); return v; }
    if (ft == 2) { int32_t v = 0; in.read(reinterpret_cast<char*>(&v), 4); return v; }
    int16_t v = 0;
    in.read(reinterpret_cast<char*>(&v), 2);
    return v;
}

float Comtrade::TwoComp2Dec(int number) const {
    float ret;
    if(number%65536 > 32767) ret=number%65536-65536;
    else ret=number%65536;
    return ret;
}

int Comtrade::get_index(char type, string ch_id) {
    int ret = -1;
    if (type == 'A') {
        for (int i = 0; i < A; ++i) {
            if (analog_var.at(i).get_ch_id() == ch_id) {
                ret = i+1;
                break;
            }
        }
    } else if (type == 'D') {
        for (int i = 0; i < D; ++i) {
            if (digital_var.at(i).get_ch_id() == ch_id) {
                ret = i+1;
                break;
            }
        }
    }

    return ret;
}

Comtrade::Comtrade() {

}

void Comtrade::loadSignals() {
    LOG_DEBUG("Starting Comtrade::loadSignals method");

    vector<int> idxs_analog;
    vector<int> idxs_digital;

    for(int ii=0; ii<observers.size();++ii){
        cout<<"idxs[ii] "<<observers[ii]->get_index()<<endl;
        if (observers.at(ii)->get_type() == 'D') {
            if(observers.at(ii)->get_index() <= D)
                idxs_digital.push_back(observers.at(ii)->get_index());
            else
                cout<<"Ignoring: Digital channel "<<observers.at(ii)->get_index()<<" does not exist"<<endl;
        }
        else if (observers.at(ii)->get_type() == 'A') {
            if(observers.at(ii)->get_index() <= A)
                idxs_analog.push_back(observers.at(ii)->get_index());
            else
                cout<<"Ignoring: Analog channel "<<observers.at(ii)->get_index()<<" does not exist"<<endl;
        }
    }
    sort(idxs_digital.begin(),idxs_digital.end());
    sort(idxs_analog.begin(),idxs_analog.end());
    this->sort_observers();

    for(int ii=0; ii<idxs_digital.size();++ii){
        cout<<"idxs_digital:i:"<<idxs_digital[ii]<<endl;
    }
    for(int ii=0; ii<idxs_analog.size();++ii) {
        cout << "idxs_analog:i:" << idxs_analog[ii] << endl;
    }
    //plot_data data;
    if(!observers.empty()) {

        cout<<"Antes de leer"<<endl;
        cout<<ft<<endl;
        if(ft == 1){
            cout<<"Leyendo ASCII"<<endl;
            read_ascii(idxs_analog, idxs_digital);
        }
        else {
            cout<<"Leyendo Binary"<<endl;
            read_binary(idxs_analog, idxs_digital);
        }

    }
    LOG_DEBUG("Leaving Comtrade::loadSignals method");
}

void Comtrade::loadSignals(limits xLim) {
    LOG_DEBUG("Starting Comtrade::loadSignals method");

    vector<int> idxs_analog;
    vector<int> idxs_digital;

    for(int ii=0; ii<observers.size();++ii){
        LOG_DEBUG("idxs[ii] " + to_string(observers[ii]->get_index()));
        if (observers.at(ii)->get_type() == 'D') {
            if(observers.at(ii)->get_index() <= D)
                idxs_digital.push_back(observers.at(ii)->get_index());
            else
                LOG_WARN("Ignoring: Digital channel " + to_string(observers.at(ii)->get_index()) + " does not exist");
        }
        else if (observers.at(ii)->get_type() == 'A') {
            if(observers.at(ii)->get_index() <= A)
                idxs_analog.push_back(observers.at(ii)->get_index());
            else
                LOG_WARN("Ignoring: Analog channel " + to_string(observers.at(ii)->get_index()) + " does not exist");
        }
    }
    sort(idxs_digital.begin(),idxs_digital.end());
    sort(idxs_analog.begin(),idxs_analog.end());
    this->sort_observers();

    for(int ii=0; ii<idxs_digital.size();++ii){
        LOG_INFO("idxs_digital:i:" + to_string(idxs_digital[ii]));
        //cout<<"idxs_digital:i:"<<idxs_digital[ii]<<endl;
    }
    for(int ii=0; ii<idxs_analog.size();++ii) {
        LOG_INFO("idxs_analog:i:" + to_string(idxs_analog[ii]));
        //cout << "idxs_analog:i:" << idxs_analog[ii] << endl;
    }
    //plot_data data;
    if(!observers.empty()) {

        //cout<<"Antes de leer"<<endl;
        //cout<<ft<<endl;
        if(ft == 1){
            //cout<<"Leyendo ASCII"<<endl;
            read_ascii(idxs_analog, idxs_digital, xLim);
        }
        else {
            //cout<<"Leyendo Binary"<<endl;
            read_binary(idxs_analog, idxs_digital, xLim);
        }

    }
    LOG_DEBUG("Leaving Comtrade::loadSignals method");
}

void Comtrade::sort_observers() {
    std::sort(observers.begin(), observers.end(), [](const Signal* a, const Signal* b) {
        return *a < *b;
    });
}
float Comtrade::getTime(int index) {
    return Time.at(index);
}

string Comtrade::get_Time1() const {
    return this->Time1;
}

string Comtrade::get_TimeTrigger() const {
    return this->TimeTrigger;
}

string Comtrade::getFilenameDAT() const {
    return this->filenameDAT;
}

string Comtrade::getFilenameCFG() const {
    return this->filenameCFG;
}

string Comtrade::getStationName() const {
    return station_name;
}

string Comtrade::getRecordingDeviceId() const {
    return rec_dev_id;
}

string Comtrade::getRevisionYear() const {
    return rev_year;
}

int Comtrade::getTotalChannels() const {
    return TT;
}

int Comtrade::getAnalogChannelCount() const {
    return A;
}

int Comtrade::getDigitalChannelCount() const {
    return D;
}

int Comtrade::getEndSample() const {
    return endsamp;
}

double Comtrade::getSampleRate() const {
    return samp;
}

double Comtrade::getDurationSeconds() const {
    if (samp == 0.0) {
        return 0.0;
    }
    // first sample to last, as the .pl4 reader and the store count it
    return endsamp > 1 ? static_cast<double>(endsamp - 1) / samp : 0.0;
}

double Comtrade::getNominalFrequency() const {
    return If;
}

double Comtrade::getTriggerOffsetSeconds() const {
    const double start = parse_comtrade_timestamp(Time1);
    const double trigger = parse_comtrade_timestamp(TimeTrigger);
    if (start == 0.0 || trigger == 0.0) {
        return 0.0;
    }
    return trigger - start;
}

string Comtrade::absoluteTime(double seconds_from_start) const {
    const double start = parse_comtrade_timestamp(Time1);
    if (start == 0.0) {
        return "";
    }
    return format_comtrade_timestamp(start + seconds_from_start);
}

string Comtrade::getFileTypeName() const {
    if (ft == 0) {
        return "BINARY";
    }
    if (ft == 1) {
        return "ASCII";
    }
    if (ft == 2) {
        return "BINARY32";
    }
    if (ft == 3) {
        return "FLOAT32";
    }
    return "UNKNOWN";
}

vector<string> Comtrade::getAnalogChannelIds() const {
    vector<string> ids;
    ids.reserve(analog_var.size());
    for (const auto& channel : analog_var) {
        ids.push_back(channel.get_ch_id());
    }
    return ids;
}

vector<string> Comtrade::getDigitalChannelIds() const {
    vector<string> ids;
    ids.reserve(digital_var.size());
    for (const auto& channel : digital_var) {
        ids.push_back(channel.get_ch_id());
    }
    return ids;
}

vector<DigitalEvent> Comtrade::getDigitalEvents(const vector<string>& channel_ids) const {
    vector<DigitalEvent> events;
    vector<int> selected_indexes;
    vector<string> selected_names;

    if (channel_ids.empty()) {
        for (int i = 0; i < D; ++i) {
            selected_indexes.push_back(i);
            selected_names.push_back(digital_var.at(i).get_ch_id());
        }
    } else {
        for (const auto& channel_id : channel_ids) {
            for (int i = 0; i < D; ++i) {
                if (digital_var.at(i).get_ch_id() == channel_id) {
                    selected_indexes.push_back(i);
                    selected_names.push_back(channel_id);
                    break;
                }
            }
        }
    }

    vector<int> previous(selected_indexes.size(), 0);
    bool initialized = false;

    if (ft == 1) {
        ifstream fileDAT(filenameDAT);
        if (!fileDAT.is_open()) {
            return events;
        }

        string line;
        string token;
        for (int sample = 0; sample < endsamp && getline(fileDAT, line); ++sample) {
            istringstream ss(line);
            getline(ss, token, ',');
            getline(ss, token, ',');
            const double now_time = stod(token) * 1e-6 * timemult;

            for (int j = 0; j < A; ++j) {
                getline(ss, token, ',');
            }

            vector<int> digital_values;
            digital_values.reserve(D);
            for (int j = 0; j < D; ++j) {
                if (!getline(ss, token, ',')) {
                    token = "0";
                }
                digital_values.push_back(stoi(token));
            }

            for (size_t k = 0; k < selected_indexes.size(); ++k) {
                const int value = digital_values.at(selected_indexes.at(k));
                if (!initialized) {
                    previous.at(k) = value;
                    continue;
                }
                if (previous.at(k) != value) {
                    events.push_back(DigitalEvent{now_time, selected_names.at(k), value});
                    previous.at(k) = value;
                }
            }
            initialized = true;
        }
        return events;
    }

    ifstream fileDAT(filenameDAT, ios::binary | ios::in);
    if (!fileDAT.is_open()) {
        return events;
    }

    int ibuff = 0;
    const int digital_words = static_cast<int>(ceil(D / 16.0));
    for (int sample = 0; sample < endsamp; ++sample) {
        fileDAT.read(reinterpret_cast<char*>(&ibuff), 4);
        fileDAT.read(reinterpret_cast<char*>(&ibuff), 4);
        if (!fileDAT) {
            break;
        }
        const double now_time = ibuff * 1e-6;

        for (int j = 0; j < A; ++j) {
            (void)readAnalogRaw(fileDAT);
        }

        vector<int> digital_values(D, 0);
        for (int word = 0; word < digital_words; ++word) {
            fileDAT.read(reinterpret_cast<char*>(&ibuff), 2);
            unsigned int mask = 1;
            for (int bit = 0; bit < 16; ++bit) {
                const int digital_index = word * 16 + bit;
                if (digital_index >= D) {
                    break;
                }
                digital_values.at(digital_index) = (ibuff & mask) ? 1 : 0;
                mask = mask << 1;
            }
        }

        for (size_t k = 0; k < selected_indexes.size(); ++k) {
            const int value = digital_values.at(selected_indexes.at(k));
            if (!initialized) {
                previous.at(k) = value;
                continue;
            }
            if (previous.at(k) != value) {
                events.push_back(DigitalEvent{now_time, selected_names.at(k), value});
                previous.at(k) = value;
            }
        }
        initialized = true;
    }

    return events;
}

vector<DigitalActivity> Comtrade::getDigitalActivity(const vector<string>& channel_ids) const {
    vector<int> selected_indexes;
    vector<string> selected_names;

    if (channel_ids.empty()) {
        for (int i = 0; i < D; ++i) {
            selected_indexes.push_back(i);
            selected_names.push_back(digital_var.at(i).get_ch_id());
        }
    } else {
        for (const auto& channel_id : channel_ids) {
            for (int i = 0; i < D; ++i) {
                if (digital_var.at(i).get_ch_id() == channel_id) {
                    selected_indexes.push_back(i);
                    selected_names.push_back(channel_id);
                    break;
                }
            }
        }
    }

    vector<DigitalActivity> activity;
    activity.reserve(selected_indexes.size());
    for (const auto& name : selected_names) {
        activity.push_back(DigitalActivity{name, 0.0, {}});
    }

    vector<int> previous(selected_indexes.size(), 0);
    vector<bool> active(selected_indexes.size(), false);
    vector<double> interval_start(selected_indexes.size(), 0.0);
    bool initialized = false;
    double last_time = 0.0;

    auto process_sample = [&](double now_time, const vector<int>& digital_values) {
        last_time = now_time;
        for (size_t k = 0; k < selected_indexes.size(); ++k) {
            const int value = digital_values.at(selected_indexes.at(k));
            if (!initialized) {
                previous.at(k) = value;
                active.at(k) = (value != 0);
                if (active.at(k)) {
                    interval_start.at(k) = now_time;
                }
                continue;
            }

            if (previous.at(k) == 0 && value != 0) {
                active.at(k) = true;
                interval_start.at(k) = now_time;
            } else if (previous.at(k) != 0 && value == 0) {
                const double duration = now_time - interval_start.at(k);
                activity.at(k).intervals.push_back(DigitalInterval{interval_start.at(k), now_time, duration, true});
                activity.at(k).total_active_time += duration;
                active.at(k) = false;
            }
            previous.at(k) = value;
        }
        initialized = true;
    };

    if (ft == 1) {
        ifstream fileDAT(filenameDAT);
        if (!fileDAT.is_open()) {
            return activity;
        }

        string line;
        string token;
        for (int sample = 0; sample < endsamp && getline(fileDAT, line); ++sample) {
            istringstream ss(line);
            getline(ss, token, ',');
            getline(ss, token, ',');
            const double now_time = stod(token) * 1e-6 * timemult;

            for (int j = 0; j < A; ++j) {
                getline(ss, token, ',');
            }

            vector<int> digital_values;
            digital_values.reserve(D);
            for (int j = 0; j < D; ++j) {
                if (!getline(ss, token, ',')) {
                    token = "0";
                }
                digital_values.push_back(stoi(token));
            }

            process_sample(now_time, digital_values);
        }
    } else {
        ifstream fileDAT(filenameDAT, ios::binary | ios::in);
        if (!fileDAT.is_open()) {
            return activity;
        }

        int ibuff = 0;
        const int digital_words = static_cast<int>(ceil(D / 16.0));
        for (int sample = 0; sample < endsamp; ++sample) {
            fileDAT.read(reinterpret_cast<char*>(&ibuff), 4);
            fileDAT.read(reinterpret_cast<char*>(&ibuff), 4);
            if (!fileDAT) {
                break;
            }
            const double now_time = ibuff * 1e-6;

            for (int j = 0; j < A; ++j) {
                (void)readAnalogRaw(fileDAT);
            }

            vector<int> digital_values(D, 0);
            for (int word = 0; word < digital_words; ++word) {
                fileDAT.read(reinterpret_cast<char*>(&ibuff), 2);
                unsigned int mask = 1;
                for (int bit = 0; bit < 16; ++bit) {
                    const int digital_index = word * 16 + bit;
                    if (digital_index >= D) {
                        break;
                    }
                    digital_values.at(digital_index) = (ibuff & mask) ? 1 : 0;
                    mask = mask << 1;
                }
            }

            process_sample(now_time, digital_values);
        }
    }

    for (size_t k = 0; k < active.size(); ++k) {
        if (active.at(k)) {
            const double duration = last_time - interval_start.at(k);
            activity.at(k).intervals.push_back(DigitalInterval{interval_start.at(k), last_time, duration, false});
            activity.at(k).total_active_time += duration;
        }
    }

    return activity;
}

int Comtrade::writeAnalogSamplesCsv(ostream& output, const vector<string>& channel_ids,
                                    const string& reference, double window_start,
                                    double window_end) const {
    vector<int> selected_indexes;
    vector<string> selected_names;

    if (channel_ids.empty()) {
        for (int i = 0; i < A; ++i) {
            selected_indexes.push_back(i);
            selected_names.push_back(analog_var.at(i).get_ch_id());
        }
    } else {
        for (const auto& channel_id : channel_ids) {
            for (int i = 0; i < A; ++i) {
                if (analog_var.at(i).get_ch_id() == channel_id) {
                    selected_indexes.push_back(i);
                    selected_names.push_back(channel_id);
                    break;
                }
            }
        }
    }

    const double reference_offset = reference == "trigger" ? getTriggerOffsetSeconds() : 0.0;
    const double absolute_start = reference_offset + window_start;
    const double absolute_end = reference_offset + window_end;
    const bool use_window = window_start != 0.0 || window_end != 0.0;

    output << "sample,time,relative_time";
    for (const auto& name : selected_names) {
        output << ',' << name;
    }
    output << '\n';

    int written = 0;
    auto in_window = [&](double now_time) {
        if (!use_window) {
            return true;
        }
        return now_time >= absolute_start && now_time <= absolute_end;
    };

    if (ft == 1) {
        ifstream fileDAT(filenameDAT);
        if (!fileDAT.is_open()) {
            return written;
        }

        string line;
        string token;
        for (int sample = 0; sample < endsamp && getline(fileDAT, line); ++sample) {
            istringstream ss(line);
            getline(ss, token, ',');
            const int sample_number = stoi(token);
            getline(ss, token, ',');
            const double now_time = stod(token) * 1e-6 * timemult;

            vector<double> analog_values(A, 0.0);
            for (int j = 0; j < A; ++j) {
                getline(ss, token, ',');
                analog_values.at(j) = analog_var.at(j).calculate(stoi(token));
            }

            if (!in_window(now_time)) {
                continue;
            }

            output << sample_number << ',' << now_time << ',' << (now_time - reference_offset);
            for (const auto index : selected_indexes) {
                output << ',' << analog_values.at(index);
            }
            output << '\n';
            written++;
        }
        return written;
    }

    ifstream fileDAT(filenameDAT, ios::binary | ios::in);
    if (!fileDAT.is_open()) {
        return written;
    }

    int ibuff = 0;
    const int digital_words = static_cast<int>(ceil(D / 16.0));
    for (int sample = 0; sample < endsamp; ++sample) {
        int sample_number = 0;
        fileDAT.read(reinterpret_cast<char*>(&sample_number), 4);
        fileDAT.read(reinterpret_cast<char*>(&ibuff), 4);
        if (!fileDAT) {
            break;
        }
        const double now_time = ibuff * 1e-6 * timemult;

        vector<double> analog_values(A, 0.0);
        for (int j = 0; j < A; ++j) {
            analog_values.at(j) = analog_var.at(j).physical(readAnalogRaw(fileDAT));
        }

        for (int word = 0; word < digital_words; ++word) {
            fileDAT.read(reinterpret_cast<char*>(&ibuff), 2);
        }

        if (!in_window(now_time)) {
            continue;
        }

        output << sample_number << ',' << now_time << ',' << (now_time - reference_offset);
        for (const auto index : selected_indexes) {
            output << ',' << analog_values.at(index);
        }
        output << '\n';
        written++;
    }

    return written;
}

ExportResult Comtrade::exportSignals(ostream& analog_output, ostream& digital_output,
                                     const vector<string>& analog_channels,
                                     const vector<string>& digital_channels,
                                     const string& reference, double window_start,
                                     double window_end,
                                     const std::function<void(const vector<double>&)>* analog_sink) const {
    vector<int> analog_indexes;
    vector<string> analog_names;
    if (analog_channels.empty()) {
        for (int i = 0; i < A; ++i) {
            analog_indexes.push_back(i);
            analog_names.push_back(analog_var.at(i).get_ch_id());
        }
    } else {
        for (const auto& channel_id : analog_channels) {
            for (int i = 0; i < A; ++i) {
                if (analog_var.at(i).get_ch_id() == channel_id) {
                    analog_indexes.push_back(i);
                    analog_names.push_back(channel_id);
                    break;
                }
            }
        }
    }

    vector<int> digital_indexes;
    vector<string> digital_names;
    if (digital_channels.empty()) {
        for (int i = 0; i < D; ++i) {
            digital_indexes.push_back(i);
            digital_names.push_back(digital_var.at(i).get_ch_id());
        }
    } else {
        for (const auto& channel_id : digital_channels) {
            for (int i = 0; i < D; ++i) {
                if (digital_var.at(i).get_ch_id() == channel_id) {
                    digital_indexes.push_back(i);
                    digital_names.push_back(channel_id);
                    break;
                }
            }
        }
    }

    const double reference_offset = reference == "trigger" ? getTriggerOffsetSeconds() : 0.0;
    const double absolute_start = reference_offset + window_start;
    const double absolute_end = reference_offset + window_end;
    const bool use_window = window_start != 0.0 || window_end != 0.0;

    // C37.111: with one nonzero sample rate the time of sample n is n/samp,
    // the .dat stamp only backs it up. A recorder may truncate its stamps
    // (347 us for 347.2): read from them, the digitals drift off the analogs.
    const bool by_rate = nrates == 1 && samp > 0;
    auto sampleTime = [&](int index, double stamp) {
        return by_rate ? index / samp : stamp * 1e-6 * timemult;
    };
    auto in_window = [&](double now_time) {
        if (!use_window) {
            return true;
        }
        return now_time >= absolute_start && now_time <= absolute_end;
    };

    // the text between the .dat and the store keeps every digit: at the
    // stream's 6 a value lost float32 precision and a transition its sample
    analog_output.precision(17);
    digital_output.precision(17);
    if (analog_sink == nullptr) {
        analog_output << "sample,time,relative_time";
        for (const auto& name : analog_names) {
            analog_output << ',' << name;
        }
        analog_output << '\n';
    }
    vector<double> chosen(analog_indexes.size());

    vector<int> previous(digital_indexes.size(), 0);
    vector<int> initial(digital_indexes.size(), 0);
    vector<int> final_values(digital_indexes.size(), 0);
    vector<vector<pair<double, int>>> changes(digital_indexes.size());
    bool initialized = false;
    int analog_rows = 0;
    int digital_change_count = 0;
    vector<int> analog_counts(analog_indexes.size(), 0);
    vector<int> analog_missing(analog_indexes.size(), 0);
    vector<double> analog_mins(analog_indexes.size(), std::numeric_limits<double>::max());
    vector<double> analog_maxs(analog_indexes.size(), std::numeric_limits<double>::lowest());
    vector<double> analog_sums(analog_indexes.size(), 0.0);
    vector<double> analog_abs_maxs(analog_indexes.size(), 0.0);
    double first_relative_time = 0.0;
    double last_relative_time = 0.0;
    bool has_window_sample = false;

    auto process_sample = [&](long long sample_number, double now_time, const vector<double>& analog_values,
                              const vector<int>& digital_values) {
        if (!in_window(now_time)) {
            return;
        }

        const double relative_time = now_time - reference_offset;
        if (!has_window_sample) {
            first_relative_time = relative_time;
            has_window_sample = true;
        }
        last_relative_time = relative_time;

        if (analog_sink == nullptr) analog_output << sample_number << ',' << now_time << ',' << relative_time;
        for (size_t k = 0; k < analog_indexes.size(); ++k) {
            const double value = analog_values.at(analog_indexes.at(k));
            if (analog_sink == nullptr) analog_output << ',' << value;
            else chosen[k] = value;
            if (std::isnan(value)) {
                analog_missing.at(k)++;
                continue;
            }
            analog_counts.at(k)++;
            analog_mins.at(k) = std::min(analog_mins.at(k), value);
            analog_maxs.at(k) = std::max(analog_maxs.at(k), value);
            analog_sums.at(k) += value;
            analog_abs_maxs.at(k) = std::max(analog_abs_maxs.at(k), std::abs(value));
        }
        if (analog_sink == nullptr) analog_output << '\n';
        else (*analog_sink)(chosen);
        analog_rows++;

        for (size_t k = 0; k < digital_indexes.size(); ++k) {
            const int value = digital_values.at(digital_indexes.at(k));
            if (!initialized) {
                initial.at(k) = value;
                previous.at(k) = value;
                final_values.at(k) = value;
                continue;
            }
            if (previous.at(k) != value) {
                changes.at(k).push_back({relative_time, value});
                previous.at(k) = value;
                digital_change_count++;
            }
            final_values.at(k) = value;
        }
        initialized = true;
    };

    if (ft == 1) {
        ifstream fileDAT(filenameDAT);
        if (fileDAT.is_open()) {
            string line;
            string token;
            vector<int> digital_values(D, 0);
            // a sample a line; a blank line is none (it would put every
            // sample after it one step late)
            for (int sample = 0; sample < endsamp && getline(fileDAT, line);) {
                if (!line.empty() && line[0] == '\x1a') break;  // the end of the file (1999, 6.3)
                if (blank(line)) continue;
                istringstream ss(line);
                getline(ss, token, ',');
                const double n = number(token);
                const long long sample_number = std::isfinite(n) ? static_cast<long long>(n) : sample + 1;
                getline(ss, token, ',');
                // with a rate the stamp is not needed, and 2013 lets it be empty
                double now_time = 0.0;
                const double stamp = number(token);
                if (by_rate) {
                    now_time = sampleTime(sample, 0.0);
                } else if (!std::isfinite(stamp)) {
                    throw std::runtime_error(filenameDAT + ": sample " + to_string(sample_number)
                                             + " has no time stamp, and the .cfg gives no sampling rate");
                } else {
                    now_time = sampleTime(sample, stamp);
                }

                vector<double> analog_values(A, 0.0);
                for (int j = 0; j < A; ++j) {
                    if (!getline(ss, token, ',')) token.clear();
                    // a missing value: 99999 (1991, 1999: 6.3), an empty field
                    // (2013), or no number at all
                    const double raw = number(token);
                    const bool missing = !std::isfinite(raw) || (rev_year != "2013" && raw == 99999.0);
                    analog_values.at(j) = missing ? std::numeric_limits<double>::quiet_NaN()
                                                  : analog_var.at(j).physical(raw);
                }

                // a status has no missing value: an empty field keeps the last state
                for (int j = 0; j < D; ++j) {
                    if (getline(ss, token, ',')) {
                        const double v = number(token);
                        if (std::isfinite(v)) digital_values.at(j) = v != 0 ? 1 : 0;
                    }
                }

                process_sample(sample_number, now_time, analog_values, digital_values);
                ++sample;
            }
        }
    } else {
        ifstream fileDAT(filenameDAT, ios::binary | ios::in);
        if (fileDAT.is_open()) {
            int ibuff = 0;
            const int digital_words = static_cast<int>(ceil(D / 16.0));
            for (int sample = 0; sample < endsamp; ++sample) {
                // the sample's number and stamp: unsigned 32-bit integers
                uint32_t sample_number = 0, stamp = 0;
                fileDAT.read(reinterpret_cast<char*>(&sample_number), 4);
                fileDAT.read(reinterpret_cast<char*>(&stamp), 4);
                if (!fileDAT) {
                    break;
                }
                // 0xFFFFFFFF: no stamp (2013), which a rate makes needless
                if (!by_rate && stamp == 0xFFFFFFFFu)
                    throw std::runtime_error(filenameDAT + ": sample " + to_string(sample_number)
                                             + " has no time stamp, and the .cfg gives no sampling rate");
                const double now_time = sampleTime(sample, static_cast<double>(stamp));

                vector<double> analog_values(A, 0.0);
                for (int j = 0; j < A; ++j) {
                    const double raw = readAnalogRaw(fileDAT);
                    // a missing value: the most negative integer, 0x8000 in
                    // BINARY, 0x80000000 in BINARY32
                    const bool missing = (ft == 0 && raw == -32768.0) || (ft == 2 && raw == -2147483648.0);
                    analog_values.at(j) = missing ? std::numeric_limits<double>::quiet_NaN()
                                                  : analog_var.at(j).physical(raw);
                }

                vector<int> digital_values(D, 0);
                for (int word = 0; word < digital_words; ++word) {
                    fileDAT.read(reinterpret_cast<char*>(&ibuff), 2);
                    unsigned int mask = 1;
                    for (int bit = 0; bit < 16; ++bit) {
                        const int digital_index = word * 16 + bit;
                        if (digital_index >= D) {
                            break;
                        }
                        digital_values.at(digital_index) = (ibuff & mask) ? 1 : 0;
                        mask = mask << 1;
                    }
                }

                process_sample(sample_number, now_time, analog_values, digital_values);
            }
        }
    }

    digital_output << "{\"format\":\"comtrader-digital-v1\",\"reference\":\"" << reference
                   << "\",\"window\":[" << window_start << ',' << window_end << "],\"signals\":[";
    for (size_t i = 0; i < digital_names.size(); ++i) {
        if (i != 0) {
            digital_output << ',';
        }
        digital_output << "{\"name\":\"" << digital_names.at(i) << "\",\"initial\":" << initial.at(i) << ",\"changes\":[";
        for (size_t j = 0; j < changes.at(i).size(); ++j) {
            if (j != 0) {
                digital_output << ',';
            }
            digital_output << '[' << changes.at(i).at(j).first << ',' << changes.at(i).at(j).second << ']';
        }
        digital_output << "]}";
    }
    digital_output << "]}\n";

    vector<ExportResult::AnalogStats> analog_stats;
    for (size_t i = 0; i < analog_names.size(); ++i) {
        const int count = analog_counts.at(i);
        analog_stats.push_back(ExportResult::AnalogStats{
                analog_names.at(i),
                count + analog_missing.at(i),
                analog_missing.at(i),
                count == 0 ? 0.0 : analog_mins.at(i),
                count == 0 ? 0.0 : analog_maxs.at(i),
                count == 0 ? 0.0 : analog_sums.at(i) / count,
                count == 0 ? 0.0 : analog_abs_maxs.at(i)
        });
    }

    vector<ExportResult::DigitalSummary> digital_summary;
    const double duration_start = has_window_sample ? first_relative_time : window_start;
    const double duration_end = has_window_sample ? last_relative_time : window_end;
    for (size_t i = 0; i < digital_names.size(); ++i) {
        bool has_first_rising = false;
        bool has_first_falling = false;
        double first_rising = 0.0;
        double first_falling = 0.0;
        double total_active_time = 0.0;
        int state = initial.at(i);
        double active_start = duration_start;
        if (state == 0) {
            active_start = 0.0;
        }

        for (const auto& change : changes.at(i)) {
            if (!has_first_rising && state == 0 && change.second != 0) {
                has_first_rising = true;
                first_rising = change.first;
            }
            if (!has_first_falling && state != 0 && change.second == 0) {
                has_first_falling = true;
                first_falling = change.first;
            }
            if (state != 0 && change.second == 0) {
                total_active_time += change.first - active_start;
            } else if (state == 0 && change.second != 0) {
                active_start = change.first;
            }
            state = change.second;
        }
        if (state != 0 && has_window_sample) {
            total_active_time += duration_end - active_start;
        }

        digital_summary.push_back(ExportResult::DigitalSummary{
                digital_names.at(i),
                initial.at(i),
                final_values.at(i),
                static_cast<int>(changes.at(i).size()),
                has_first_rising,
                first_rising,
                has_first_falling,
                first_falling,
                initial.at(i) != 0,
                final_values.at(i) != 0,
                total_active_time
        });
    }

    return ExportResult{analog_rows, static_cast<int>(digital_names.size()), digital_change_count,
                        analog_stats, digital_summary};
}
