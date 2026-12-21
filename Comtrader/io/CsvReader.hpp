#ifndef COMTRADER_IO_CSVREADER_HPP
#define COMTRADER_IO_CSVREADER_HPP

#include <filesystem>
#include <string>

#include "core/Json.hpp"

namespace io {

namespace fs = std::filesystem;
using ctjson::Json;

// A table of samples in text (.csv, .tsv): one row a sample, one column a
// channel, as an oscilloscope, a logger, a spreadsheet or a script saves it.
//
// What it finds on its own:
//  - the separator (comma, semicolon, tab, or spaces) and the decimal mark
//    (a decimal comma with a semicolon or a tab between the fields);
//  - the header: the row of names above the numbers, a unit in brackets
//    after each name ("IA (A)", "VA [kV]") or a row of units under the
//    names; lines above them (a title, the settings of the instrument) are
//    passed over; with no names the columns are CH1, CH2...;
//  - the time: a column named time (t, Time [ms], timestamp...) in s, ms,
//    us or ns as its unit says, or one of dates and times of day
//    (2024-03-01 12:00:00.000125, or 12:00:00.000125), which also gives the
//    record its date. It must be one rate: a time printed with few digits is
//    fine, a gap or two rates are refused, saying where;
//  - the digital channels: a column of 0 and 1 only (or true and false),
//    holding both.
// A file with no time column needs its rate (`sample_rate`). An empty field,
// NaN or N/A is a sample with no value. The system frequency is not in a
// CSV: it is measured from the voltages, or given (--freq).
//
// Read once into a canonical store, like a .cev, so every command treats it
// like any other record and `export --comtrade` turns it into COMTRADE.
class CsvReader {
public:
    static bool matches(const std::string& path);   // .csv, .tsv
    // Write the store into record_dir; returns its meta. sample_rate (Hz):
    // the rate of a file with no time column; with one, it must agree.
    static Json import(const std::string& path, const std::string& record, const fs::path& record_dir,
                       double sample_rate = 0.0);
};

}  // namespace io

#endif  // COMTRADER_IO_CSVREADER_HPP
