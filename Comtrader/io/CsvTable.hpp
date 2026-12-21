#ifndef COMTRADER_IO_CSVTABLE_HPP
#define COMTRADER_IO_CSVTABLE_HPP

#include <cstddef>
#include <string>
#include <vector>

// A table of samples in text as io::CsvReader finds it, for the readers of
// the files that are such a table with their own header (PowerFactory's).
namespace io::detail {

struct CsvStamp {
    long day = 0;      // days since 1970-01-01; 0 with no date
    double sod = 0;    // seconds of the day
    bool dated = false;
};

struct CsvTable {
    char sep = ',', dec = '.';
    std::size_t ncol = 0;
    std::size_t first_line = 0;     // lines before the first row of numbers
    // the lines over the numbers that have as many fields, nearest last
    // (two at most), split by the separator
    std::vector<std::vector<std::string>> above;
    // as CsvReader names them: from the header, units in brackets or a row of
    // units; CH1, CH2... where none (unnamed)
    std::vector<std::string> names, units;
    std::vector<bool> unnamed;
    bool named = false;
    std::vector<std::vector<double>> col;   // NaN where none; the first unused if stamped
    std::vector<CsvStamp> stamps;
    bool stamped = false;
    std::size_t rows() const { return stamped ? stamps.size() : (col.empty() ? 0 : col[0].size()); }
};

CsvTable readCsvTable(const std::string& path);

}  // namespace io::detail

#endif  // COMTRADER_IO_CSVTABLE_HPP
