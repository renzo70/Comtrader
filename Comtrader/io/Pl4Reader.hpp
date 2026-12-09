#ifndef COMTRADER_IO_PL4READER_HPP
#define COMTRADER_IO_PL4READER_HPP

#include <string>
#include <vector>

#include "core/Json.hpp"

namespace io {

using ctjson::Json;

// Parsed pl4: every channel, uniform time grid. pl4 is a single-file
// record (no siblings) with analog channels only.
struct Pl4Data {
    std::vector<std::string> names;   // store-safe ids (no ':', unique)
    std::vector<std::string> units;   // "V", "A" or ""
    std::vector<std::vector<double>> values;  // [channel][step]
    std::vector<double> time;
    double dt = 0.0;
    std::string dialect;              // "ascii" | "binary"
};

// Reads ATP/EMTP pl4 files — both the PISA binary layout and the
// `10f10.` ASCII dialect — and maps them to the canonical meta.json
// model. Format knowledge comes from the CTP project's reverse
// engineering (CTP/docs/pl4-binary-format.md and the reference readers
// validate/tools/pl4bin.py / pl4ascii.py, verified bit-exact against
// tpbigs output).
//
// Channel naming is store-safe (REC:CH addressing forbids ':'):
//   node voltage        V_<bus>
//   branch pair         V_/I_/E_<from>_<to>   (binary carries the type;
//                       the ASCII dialect does not record V vs I, so
//                       pairs are named I_* — the common case)
//   ground side         <..>_GND   (blank/TERRA in binary, index 1 in
//                       ASCII)
//   MODELS variable     M_<name>
//   duplicated names    suffix _2, _3, ...
class Pl4Reader {
public:
    // True when `input` looks like a pl4 record (.pl4 extension).
    static bool matches(const std::string& input);

    // Build the meta.json model (header + channel catalog + time grid).
    static Json readMeta(const std::string& path, const std::string& record_name);

    // Parse the whole file (all channels).
    static Pl4Data read(const std::string& path);
};

}  // namespace io

#endif  // COMTRADER_IO_PL4READER_HPP
