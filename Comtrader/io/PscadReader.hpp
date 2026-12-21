#ifndef COMTRADER_IO_PSCADREADER_HPP
#define COMTRADER_IO_PSCADREADER_HPP

#include <filesystem>
#include <string>

#include "core/Json.hpp"

namespace io {

namespace fs = std::filesystem;
using ctjson::Json;

// A PSCAD/EMTDC run's output: an index, NAME.inf, a line a channel,
//     PGB(1) Output Desc="Ia" Group="Main" Max=2.0 Min=-2.0 Units="kA"
// and the samples in text, NAME_01.out, NAME_02.out..., each a column of
// time and then the next channels in order (ten to a file by default). The
// channel is named by its Desc (a ':' in it, Vabc:1, becomes '_': ':'
// separates a record from its channel), its unit by Units; Group is kept.
//
// Opened by its .inf or by any of its .out files. The time is the plot step
// and must be one rate; every .out must have the same samples. A channel of
// 0 and 1 only is digital. The system frequency is not in the files: it is
// measured from the voltages, or given (--freq).
//
// Read once into a canonical store, like a CSV.
class PscadReader {
public:
    // A .inf that holds PGB lines (not a COMTRADE .inf), or a .out with one beside it.
    static bool matches(const std::string& path);
    static Json import(const std::string& path, const std::string& record, const fs::path& record_dir);
    // the .inf of a path matches() takes
    static std::string index(const std::string& path);
};

}  // namespace io

#endif  // COMTRADER_IO_PSCADREADER_HPP
