#ifndef COMTRADER_STORE_STORE_HPP
#define COMTRADER_STORE_STORE_HPP

#include <cmath>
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

// The version of the record's format (meta.json's "version") this program
// reads: 1, a record on one time base; 2, one that may say several
// ("clocks", DESIGN 21).
inline constexpr int kMetaVersion = 2;

// A time base of a record: the signals on it have their sample k at
// start + k step, in the record's own time.
struct Clock {
    std::string name;      // "" for the one of a record that names none
    double start = 0.0;
    double step = 0.0;     // s; 0 when the record does not say it
    double samples = 0.0;
    // (a whole number of Hz when the step, as written, is not told from one: 1e-5 s is 100 kHz)
    double rate() const {
        if (!(step > 0.0)) return 0.0;
        const double r = 1.0 / step, whole = std::round(r);
        return whole > 0.0 && std::abs(r - whole) < 1e-9 * r ? whole : r;
    }
    double end() const { return start + (samples > 1.0 ? samples - 1.0 : 0.0) * step; }
};

// A record's time bases: those of its "clocks", the longest step first; or
// the one its "time" (and "sample_rate") tell, without a name.
std::vector<Clock> clocksOf(const Json& meta);

// What a record covers on its own time: from the first sample of its clocks
// to the last of them (a record of one base: its "duration" where it says
// one, else its samples by its step).
struct Span {
    double start = 0.0;
    double duration = 0.0;
};
Span spanOf(const Json& meta);

// The rate of the record's fastest clock (0 when it says none): what tells
// one sample from the next in a list of times.
double fastestRate(const Json& meta);

// The name of the clock a channel (analog or derived) is on: what its entry
// says, or the record's only one. "" for a record that names no clocks, and
// for a derived signal that carries a time base of its own.
std::string clockOf(const Json& meta, const std::string& channel);

// Refuses (throws) a meta.json this program is not to read: of a version
// newer than kMetaVersion, or with clocks that do not hold together (one
// with no step, a signal on a clock the record does not have, a signal of a
// record of several that says none). `what` names the record in the message.
void checkMeta(const Json& meta, const std::string& what);

// meta.json of a record's directory, read and checked.
Json readMeta(const fs::path& record_dir);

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
