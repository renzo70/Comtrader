#ifndef COMTRADER_IO_IMPORT_HPP
#define COMTRADER_IO_IMPORT_HPP

#include <filesystem>
#include <string>
#include <vector>

#include "core/Json.hpp"

// What the readers of whole files (CSV, MATLAB) hand to the store: a record
// read once, its channels in physical units on one uniform time base, written
// as a canonical store (one .f32 column per analog channel, digital.json,
// meta.json), so every command treats it like any other record.
namespace io {

namespace fs = std::filesystem;
using ctjson::Json;

struct ImportAnalog {
    std::string name, unit;
    std::vector<double> values;   // NaN where the file has no value
};

struct ImportDigital {
    std::string name;
    std::vector<unsigned char> states;  // 0 or 1, one a sample
    // Or its changes, each at its own time (s, in the file's time, as
    // `start`), off any grid: a message's time, not a sample's
    bool by_change = false;
    int initial = 0;
    std::vector<std::pair<double, int>> changes;
};

struct ImportRecord {
    std::string record;           // the record's name in the project
    std::string format;           // the source's: "csv", "matlab"
    std::string file;             // the file it was read from
    std::string station, device;
    double line_frequency = 0.0;  // Hz; 0: not known, measured from the voltages
    double sample_rate = 0.0;     // Hz
    double start = 0.0;           // the file's time of sample 0, s
    std::string first_sample, trigger;  // dd/mm/yyyy,hh:mm:ss.ffffff, or empty
    std::vector<ImportAnalog> analog;
    std::vector<ImportDigital> digital;
    Json source = Json::object(); // more about the file, kept in meta.source
    // The samples of a record whose channels are all by change (it has
    // none to count them): its span on the grid of sample_rate
    std::size_t samples = 0;
    Json more = Json::object();   // blocks of the meta of its own (sv, goose)
};

// Write the store into record_dir; returns its meta. Channel names are made
// unique (a second IA is IA_2).
Json writeStore(ImportRecord r, const fs::path& record_dir);

// A time column read as a uniform time base: its rate and its first time.
// Times printed with few digits are fine (each within half a step of the
// line through them all); a gap, a jump back or two rates are not, and the
// error says at which sample (from 1) and what the steps are. `what` names
// the column in the message.
struct TimeBase {
    double start = 0.0;
    double rate = 0.0;
};
// `tolerance`: how far from the line a time may be, in steps (half a step,
// for times printed with fewer digits than a step needs).
TimeBase uniformTime(const std::vector<double>& t, const std::string& what, double tolerance = 0.5);

// Days since 1970-01-01 of a civil date, and the COMTRADE stamp of a time in
// seconds since then: "dd/mm/yyyy,hh:mm:ss.ffffff". No time zone enters.
long daysFromCivil(long y, unsigned m, unsigned d);
std::string comtradeStamp(double epoch);

}  // namespace io

#endif  // COMTRADER_IO_IMPORT_HPP
