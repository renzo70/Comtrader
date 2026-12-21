//
// Created by renzo.espinoza on 22/12/2020.
//

#ifndef COMTRADER_COMTRADE_HPP
#define COMTRADER_COMTRADE_HPP


#include<iostream>
#include<string>
#include<vector>
#include<utility>
#include<functional>
#include<fstream>
#include<ostream>
#include"cfg_analog.hpp"
#include"cfg_digital.hpp"
//#include "plot_data.hpp"
//#include "plot_signal.hpp"
#include "SignalFile.hpp"

using namespace std;

struct DigitalEvent {
    double time;
    string channel;
    int value;
};

struct DigitalInterval {
    double start_time;
    double end_time;
    double duration;
    bool closed;
};

struct DigitalActivity {
    string channel;
    double total_active_time;
    vector<DigitalInterval> intervals;
};

struct ExportResult {
    int analog_rows;
    int digital_signals;
    int digital_changes;
    struct AnalogStats {
        string name;
        int samples;
        int missing;   // of the samples, those the .dat marks missing (NaN)
        double min;
        double max;
        double mean;
        double abs_max;
    };
    struct DigitalSummary {
        string name;
        int initial;
        int final;
        int changes;
        bool has_first_rising;
        double first_rising;
        bool has_first_falling;
        double first_falling;
        bool active_at_start;
        bool active_at_end;
        double total_active_time;
    };
    vector<AnalogStats> analog_stats;
    vector<DigitalSummary> digital_summary;
};

class Comtrade : public SignalFile {

private:
    vector<float> Time;
    string filenameCFG;
    string filenameDAT;
    string station_name;
    string rec_dev_id;
    string rev_year;
    int TT;
    int A;
    int D;
    double If;
    int nrates;
    double samp;
    int endsamp;
    vector<pair<double, long>> rate_table;
    string time_code, local_code, tmq_code, leapsec;
    vector<string> cfg_warnings;
    string Time1;
    string TimeTrigger;
    int ft = -1; // 0 BINARY (int16), 1 ASCII, 2 BINARY32 (int32), 3 FLOAT32
    // one analog sample of the .dat as written (before a*x+b), by ft
    double readAnalogRaw(std::istream& in) const;
    double timemult = 1.0;
    vector <cfg_analog> analog_var;
    vector <cfg_digital> digital_var;
    float TwoComp2Dec(int number) const;
    void read_ascii(vector<int> idxs_analog, vector<int>idxs_digital);
    void read_binary(vector<int> idxs_analog, vector<int>idxs_digital);
    void read_ascii(vector<int> idxs_analog, vector<int>idxs_digital, limits xLim);
    void read_binary(vector<int> idxs_analog, vector<int>idxs_digital, limits xLim);
    void sort_observers();

public:
    void loadSignals() override;
    void loadSignals(limits xLim) override;
    float getTime(int index) override;
    //void print_observers();
    Comtrade();
    Comtrade(string filenameCFG);
    Comtrade(string filenameCFG, string filenameDAT);
    string getFilenameCFG() const;
    string getFilenameDAT() const;
    string getStationName() const;
    string getRecordingDeviceId() const;
    string getRevisionYear() const;
    int getTotalChannels() const;
    int getAnalogChannelCount() const;
    int getDigitalChannelCount() const;
    int getEndSample() const;
    double getSampleRate() const;
    double getDurationSeconds() const;
    double getNominalFrequency() const;
    double getTriggerOffsetSeconds() const;
    string absoluteTime(double seconds_from_start) const;
    string getFileTypeName() const;
    vector<string> getAnalogChannelIds() const;
    vector<string> getDigitalChannelIds() const;
    // Per-channel configuration (COMTRADE passthrough for meta.json / writer).
    const vector<cfg_analog>& analogChannels() const { return analog_var; }
    const vector<cfg_digital>& digitalChannels() const { return digital_var; }
    int getNumRates() const { return nrates; }
    // the cfg's rate lines: {samples per second, number of the last sample at it}
    const vector<pair<double, long>>& getRates() const { return rate_table; }
    // the .dat's data type: 0 BINARY, 1 ASCII, 2 BINARY32, 3 FLOAT32
    int getFileType() const { return ft; }
    double getTimeMultiplier() const { return timemult; }
    // what read_cfg found off the standard and read anyway
    const vector<string>& getWarnings() const { return cfg_warnings; }
    // C37.111-2013's last two lines, as written ("" before 2013)
    string getTimeCode() const { return time_code; }
    string getLocalCode() const { return local_code; }
    string getTmqCode() const { return tmq_code; }
    string getLeapSec() const { return leapsec; }
    vector<DigitalEvent> getDigitalEvents(const vector<string>& channel_ids) const;
    vector<DigitalActivity> getDigitalActivity(const vector<string>& channel_ids) const;
    int writeAnalogSamplesCsv(ostream& output, const vector<string>& channel_ids,
                              const string& reference, double window_start,
                              double window_end) const;
    // With analog_sink, the analog samples go to it (a sample's values, in
    // the order of the channels asked for) and not to analog_output as text:
    // the store's way, with no text between the .dat and its columns.
    ExportResult exportSignals(ostream& analog_output, ostream& digital_output,
                               const vector<string>& analog_channels,
                               const vector<string>& digital_channels,
                               const string& reference, double window_start,
                               double window_end,
                               const std::function<void(const vector<double>&)>* analog_sink = nullptr) const;
    //void register_observer(Signal* observer);
    //void remove_observer(Signal* observer);
    int get_index(char AD, string ch_id);
    void read_cfg();
    string get_Time1() const;
    string get_TimeTrigger() const;
    //plot_data get_data(vector<int> idxs);
    ~Comtrade();
};

#endif // COMTRADER_COMTRADE_HPP
