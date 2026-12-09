#ifndef COMTRADER_IO_COMTRADEWRITER_HPP
#define COMTRADER_IO_COMTRADEWRITER_HPP

#include <string>
#include <vector>

#include "core/Json.hpp"

namespace io {

using ctjson::Json;

struct WriteChannel {
    std::string name;
    std::string unit;
    std::vector<double> values;  // physical units
    Json comtrade;               // passthrough (a,b,ph,ccbm,...); empty for derived
};

struct WriteDigital {
    std::string name;
    std::vector<int> states;     // 0/1 per sample
    Json comtrade;               // dn,ph,ccbm,y; empty for synthesized
};

struct WriteRecord {
    std::string station;
    std::string device;
    std::string revision;        // "1999" | "2013"
    double line_frequency = 50.0;
    long samples = 0;
    double sample_rate = 0.0;
    std::string first_sample;    // COMTRADE timestamp string
    std::string trigger;         // COMTRADE timestamp string
    std::vector<WriteChannel> analog;
    std::vector<WriteDigital> digital;
};

// Write <prefix>.cfg and <prefix>.dat. dat_format: "float32" | "int16" | "ascii".
// Returns the .cfg / .dat paths via out-params.
void writeComtrade(const std::string& prefix, const WriteRecord& record,
                   const std::string& dat_format, std::string& cfg_out, std::string& dat_out);

}  // namespace io

#endif  // COMTRADER_IO_COMTRADEWRITER_HPP
