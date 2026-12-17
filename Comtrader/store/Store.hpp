#ifndef COMTRADER_STORE_STORE_HPP
#define COMTRADER_STORE_STORE_HPP

#include <filesystem>
#include <string>
#include <vector>

#include "core/Json.hpp"

namespace store {

namespace fs = std::filesystem;
using ctjson::Json;

// Map a channel name to a filesystem-safe file name (extension excluded).
std::string sanitizeFilename(const std::string& name);

struct MaterializeResult {
    Json signals;          // { CH: { file, dtype, samples, unit, stats } }
    int digital_count = 0; // number of digital signals written
};

// A materialized analog/derived column read back from the store, in project
// units, with its time base.
struct Column {
    std::vector<double> values;
    double sample_rate = 0.0;
    double start = 0.0;    // project time of sample 0
    std::string unit;
};

// Read a materialized analog or derived channel from the store. Throws if the
// channel has not been materialized (no .f32/.f64 column on disk). A name
// that is not a channel and holds '+' is a sum of channels, "IAW+IAX" (the
// line current of a bay with two breakers): its terms read and added, sample
// by sample. They must be on one time base and in one unit, and, if they are
// secondary values, of one ratio.
Column readColumn(const fs::path& record_dir, const Json& meta, const std::string& channel);

// The channels a name stands for: itself, or the terms of a sum "A+B". A
// name that is a channel is that channel, whatever it holds.
std::vector<std::string> sumTerms(const Json& meta, const std::string& channel);

// Whether readColumn knows the name: an analog or derived channel, or a sum of them.
bool hasColumn(const Json& meta, const std::string& channel);

// Read the record's .dat, scale to physical units, and write the selected
// channels to the store: per-channel .f32/.f64 columns + digital.json. The
// full channel is materialized (the window is applied downstream).
MaterializeResult materialize(const fs::path& record_dir, const Json& meta,
                              const std::string& cfg, const std::string& dat,
                              const std::vector<std::string>& analog_ids,
                              const std::vector<std::string>& digital_ids,
                              const std::string& dtype);

// Every digital channel of a record, {NAME:{initial,transitions}} as in
// digital.json, whatever was selected: read from a COMTRADE source (and kept
// in record_dir/digital_all.json, renewed when the .dat changes), or the
// store's own digital.json. Empty for a record without digitals.
Json allDigitals(const fs::path& record_dir);

// Same contract for a pl4 record (io::Pl4Reader source; analog only).
MaterializeResult materializePl4(const fs::path& record_dir, const Json& meta,
                                 const std::string& pl4,
                                 const std::vector<std::string>& analog_ids,
                                 const std::string& dtype);

}  // namespace store

#endif  // COMTRADER_STORE_STORE_HPP
