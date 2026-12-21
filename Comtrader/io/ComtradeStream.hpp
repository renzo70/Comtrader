#ifndef COMTRADER_IO_COMTRADESTREAM_HPP
#define COMTRADER_IO_COMTRADESTREAM_HPP

#include <cstddef>
#include <fstream>
#include <string>
#include <vector>

// A COMTRADE record written as it is sampled, the way a recorder writes it:
// the channels said once, then one sample at a time into the .dat, and at
// the end the .cfg with how many there were. Memory: one sample, whatever
// the record's length.
//
//     io::StreamHeader h;
//     h.station = "BAY 1"; h.device = "REC-01";
//     h.sample_rate = 4800; h.line_frequency = 60;
//     h.first_sample = "15/07/2024,10:00:00.000000";
//     h.analog = {{"VA", "kV"}, {"IA", "A"}};
//     h.digital = {{"TRIP"}};
//     io::ComtradeStream rec("fault", h);       // fault.dat, open
//     for (...) rec.sample({va, ia}, {trip});
//     rec.trigger(n);                           // the n-th sample (from 0)
//     rec.close();                              // fault.cfg
//
// Throws std::runtime_error on what it cannot write, and on a header the
// standard does not allow.
namespace io {

// An analog channel. An integer .dat (int16, int32, ascii) holds a*x + b: its
// a and b go in the .cfg before the first sample, so they are said here --
// a and b themselves (a converter's step and offset), or the range the
// channel spans (min, max), which gives them. A value past the range is
// written at its end, and close() says how many were. A float32 .dat needs
// neither.
struct StreamAnalog {
    std::string name;
    std::string unit;
    std::string ph;              // phase: A, B, C, N, ...
    std::string ccbm;            // circuit component being monitored
    double a = 0.0, b = 0.0;     // the scale; a = 0: from min and max
    double min = 0.0, max = 0.0;
    double skew = 0.0;           // s, the channel's delay in the sample period
    double primary = 1.0, secondary = 1.0;
    std::string ps = "P";        // the values are primary (P) or secondary (S)
};

struct StreamDigital {
    std::string name;
    std::string ph;
    std::string ccbm;
    int normal = 0;              // y, the state in normal service
};

struct StreamHeader {
    std::string station;
    std::string device;
    std::string revision = "2013";       // "1991" | "1999" | "2013"
    std::string dat_format = "float32";  // "float32", "int32" (2013 only) | "int16" | "ascii"
    double line_frequency = 50.0;
    double sample_rate = 0.0;            // Hz, one rate for the whole record
    std::string first_sample;            // dd/mm/yyyy,hh:mm:ss.ffffff; empty: no clock
    // The longest the record may run, in seconds. A stamp counts 32 bits of
    // microseconds, 71 minutes; a longer record's stamps count tens or
    // hundreds of them, a multiplier fixed in the first stamp written.
    double longest = 0.0;
    // 2013's codes: the stamps' offset from UTC ("-5", "+5h30"), the time
    // quality, the leap second; empty: 0
    std::string time_code, local_code, tmq_code, leapsec;
    std::vector<StreamAnalog> analog;
    std::vector<StreamDigital> digital;
};

class ComtradeStream {
public:
    // Opens <prefix>.dat. The .cfg is written by close().
    ComtradeStream(const std::string& prefix, StreamHeader header);
    // An open record is closed (its .cfg written); an error there is lost:
    // call close() to see it.
    ~ComtradeStream();
    ComtradeStream(const ComtradeStream&) = delete;
    ComtradeStream& operator=(const ComtradeStream&) = delete;

    // One sample: a value per analog channel, in physical units (NaN: the
    // converter had none, written as the revision marks a missing one), and
    // a state per digital channel (nonzero: 1), in the header's order.
    void sample(const double* analog, const int* digital);
    void sample(const std::vector<double>& analog, const std::vector<int>& digital = {});

    // The trigger is sample n (from 0, a sample already written or one to
    // come). Unsaid, the first.
    void trigger(long n);

    long samples() const { return count_; }

    // Writes <prefix>.cfg and closes the .dat; their paths are cfg() and
    // dat(). A field the revision does not allow as given (a comma, a name
    // past 64 characters in 2013) is written as it allows, and said in
    // `notes`, with the values written at their range's end.
    void close(std::vector<std::string>* notes = nullptr);

    const std::string& cfg() const { return cfg_path_; }
    const std::string& dat() const { return dat_path_; }

private:
    struct Scale {
        double a = 1.0, b = 0.0;
        long long lo = 0, hi = 0;      // the raw values written, least and greatest
        double vlo = 0.0, vhi = 0.0;   // and the values (float32)
        bool any = false;
        long clamped = 0;
    };
    StreamHeader h_;
    std::string cfg_path_, dat_path_;
    std::ofstream dat_;
    std::vector<Scale> scales_;
    std::vector<char> row_;
    long count_ = 0;
    long trigger_ = 0;
    double step_ = 0.0;
    double timemult_ = 1.0;
    double limit_ = 32767.0;
    bool float_ = false, ascii_ = false, int32_ = false;
    bool open_ = false;
};

}  // namespace io

#endif  // COMTRADER_IO_COMTRADESTREAM_HPP
