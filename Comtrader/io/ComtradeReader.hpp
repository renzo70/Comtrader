#ifndef COMTRADER_IO_COMTRADEREADER_HPP
#define COMTRADER_IO_COMTRADEREADER_HPP

#include <string>
#include <vector>

#include "core/Json.hpp"

namespace io {

using ctjson::Json;

// Resolved file set for a COMTRADE record (a record is a multi-file unit).
struct RecordPaths {
    std::string stem;  // path without extension
    std::string cfg;
    std::string dat;   // empty if no sibling .dat found
    // A .dat split in .D00, .D01, ... (C37.111-1999, 6.2): the parts, in
    // order; `dat` is then their join, a copy in the system's temporary
    // folder (the record's own folder is not written)
    std::vector<std::string> parts;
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

    // How many sampling rates the record has: the .cfg's nrates; with
    // nrates 0 (the times are the stamps'), the runs of samples a constant
    // step apart in the .dat.
    static int rateCount(const RecordPaths& paths);

    // Whether the .cfg gives exactly one rate (nrates 1): a record read as
    // it is. Any other is read a part at a time, with splitRate.
    static bool hasOneRate(const std::string& cfg);
    // What the .cfg has off the standard, read anyway (a rate that is none,
    // a name repeated): what `open` says of it.
    static std::vector<std::string> cfgWarnings(const std::string& cfg);

    // A record of several rates, or of none (nrates 0), one part of it: the
    // samples of rate `part` (from 1) written as a record of one rate, at
    // <out_stem>.cfg/.dat. The .dat bytes are copied as they are; the .cfg
    // keeps every line but the rate and the first sample's time, which is
    // that of the part's first sample.
    static RecordPaths splitRate(const RecordPaths& paths, int part, const std::string& out_stem);
};

}  // namespace io

#endif  // COMTRADER_IO_COMTRADEREADER_HPP
