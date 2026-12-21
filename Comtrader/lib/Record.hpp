#ifndef COMTRADER_LIB_RECORD_HPP
#define COMTRADER_LIB_RECORD_HPP

#include <filesystem>
#include <string>
#include <vector>

#include "core/Json.hpp"
#include "store/Store.hpp"

// The library's front door: a record, opened from its file and read channel
// by channel in physical units -- what the commands do through a project
// (.comtrader/), for a program that has none. The measurements (measure/)
// take the columns it returns.
//
//     comtrader::Record r = comtrader::Record::open("fault.cfg");
//     store::Column ia = r.column("IAW");
//     auto ph = measure::phasor(ia.values, ia.sample_rate, r.frequency(), i0, i1);
namespace comtrader {

namespace fs = std::filesystem;
using ctjson::Json;

class Record {
public:
    // A record from its file: COMTRADE (its .cfg, the .dat beside it, or one
    // .cff), a SEL .cev, an ATP .pl4, a PSCAD run (its .inf, or a .out),
    // PowerFactory's results export (.csv, .txt), a CSV (.csv, .tsv) or a
    // MATLAB .mat, each as the command reads it (io::CsvReader,
    // io::MatReader, io::PscadReader, io::PowerFactoryReader say how).
    // The channels are kept as a canonical store in `store_dir`; with none
    // given, in a directory of the system's temporary one, removed with the
    // Record. A COMTRADE sampled at several rates is read one rate at a
    // time: `rate` (from 1) says which, io::ComtradeReader::rateCount how
    // many there are. `sample_rate` (Hz) is for a CSV or a .mat with no time
    // in it. Throws std::runtime_error on a file it cannot read.
    static Record open(const std::string& file, const fs::path& store_dir = {}, int rate = 1,
                       double sample_rate = 0.0);

    Record(Record&&) noexcept;
    Record& operator=(Record&&) noexcept;
    Record(const Record&) = delete;
    Record& operator=(const Record&) = delete;
    ~Record();

    // The record's header, as the store's meta.json holds it.
    const Json& meta() const { return meta_; }
    double frequency() const;      // the system's, Hz
    double sampleRate() const;     // Hz
    std::vector<std::string> analog() const;
    std::vector<std::string> digital() const;

    // An analog channel, in physical units, with its time base. Throws on a
    // name the record does not have (the message lists the ones it has).
    // "IAW+IAX" is the sum of two (store::readColumn).
    store::Column column(const std::string& channel);

    // Every digital channel: {NAME: {initial, transitions}}.
    Json digitals();

private:
    Record() = default;
    Json meta_;
    fs::path dir_;
    std::string cfg_, dat_, pl4_;
    bool own_dir_ = false;
};

}  // namespace comtrader

#endif  // COMTRADER_LIB_RECORD_HPP
