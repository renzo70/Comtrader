#ifndef COMTRADER_IO_CEVREADER_HPP
#define COMTRADER_IO_CEVREADER_HPP

#include <filesystem>
#include <string>

#include "core/Json.hpp"

namespace io {

namespace fs = std::filesystem;
using ctjson::Json;

// SEL compressed event report (.CEV): one ASCII file per event, every line a
// list of comma-separated fields closed by a checksum (the byte sum of the line
// before it, in four hex digits). After a header of the relay, the trigger time
// and the event summary (event type, fault location, the phasors before the
// fault and in it, as the relay computed them), one row per sample: the
// filtered analog channels, the relay's own analog quantities (ANA01..20, the
// ERAQ settings name them), a trigger mark (">"), and every Relay Word bit
// packed in hex. Last, the relay's settings as text.
//
// It is read once into a canonical store (the columns, digital.json and
// meta.json in record_dir), so every command treats it like any other record,
// and `export --comtrade` turns it into COMTRADE.
class CevReader {
public:
    static bool matches(const std::string& path);
    // Write the store into record_dir; returns its meta.
    static Json import(const std::string& path, const std::string& record, const fs::path& record_dir);
};

}  // namespace io

#endif  // COMTRADER_IO_CEVREADER_HPP
