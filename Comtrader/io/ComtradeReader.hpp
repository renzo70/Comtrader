#ifndef COMTRADER_IO_COMTRADEREADER_HPP
#define COMTRADER_IO_COMTRADEREADER_HPP

#include <string>

#include "core/Json.hpp"

namespace io {

using ctjson::Json;

// Resolved file set for a COMTRADE record (a record is a multi-file unit).
struct RecordPaths {
    std::string stem;  // path without extension
    std::string cfg;
    std::string dat;   // empty if no sibling .dat found
};

// Reads a COMTRADE .cfg and maps it to the canonical meta.json model.
// Does not touch the .dat (channel materialization is a later phase).
class ComtradeReader {
public:
    // Resolve a .cfg (or stem) into its file set, discovering siblings.
    static RecordPaths resolve(const std::string& input);

    // Build the meta.json model for `record_name` from the given .cfg/stem.
    static Json readMeta(const std::string& input, const std::string& record_name);

    // A C37.111-2013 combined file (.cff)?
    static bool isCff(const std::string& path);

    // Split a .cff into <out_stem>.cfg/.dat (and .hdr/.inf when not empty);
    // returns the file set of the parts.
    static RecordPaths splitCff(const std::string& path, const std::string& out_stem);

    // How many sampling rates the .cfg declares (its nrates; at least 1).
    static int rateCount(const std::string& cfg);

    // A record sampled at several rates (nrates > 1), one part of it: the
    // samples of rate `part` (from 1) written as a record of one rate, at
    // <out_stem>.cfg/.dat. The .dat bytes are copied as they are; the .cfg
    // keeps every line but the rate and the first sample's time, which is
    // that of the part's first sample.
    static RecordPaths splitRate(const RecordPaths& paths, int part, const std::string& out_stem);
};

}  // namespace io

#endif  // COMTRADER_IO_COMTRADEREADER_HPP
