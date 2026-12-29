#include "lib/Record.hpp"

#include <atomic>
#include <fstream>
#include <stdexcept>
#include <utility>

#include "io/CevReader.hpp"
#include "io/ComtradeReader.hpp"
#include "io/CsvReader.hpp"
#include "io/MatReader.hpp"
#include "io/PcapReader.hpp"
#include "io/Pl4Reader.hpp"
#include "io/PowerFactoryReader.hpp"
#include "io/PscadReader.hpp"

#ifdef _WIN32
#include <process.h>
#define COMTRADER_PID _getpid
#else
#include <unistd.h>
#define COMTRADER_PID getpid
#endif

namespace comtrader {

namespace {

std::vector<std::string> keysOf(const Json* obj) {
    std::vector<std::string> names;
    if (obj != nullptr)
        for (const auto& [name, value] : obj->objectItems()) {
            (void)value;
            names.push_back(name);
        }
    return names;
}

void writeMeta(const fs::path& dir, const Json& meta) {
    std::ofstream out(dir / "meta.json");
    out << meta.dump() << "\n";
}

// a directory of our own in the system's temporary one
fs::path ownDir() {
    static std::atomic<unsigned> serial{0};
    const fs::path base = fs::temp_directory_path();
    for (;;) {
        const fs::path dir = base / ("comtrader-" + std::to_string(COMTRADER_PID()) + "-" +
                                     std::to_string(serial++));
        std::error_code ec;
        if (fs::create_directory(dir, ec)) return dir;
        if (ec) throw std::runtime_error("cannot create " + dir.string() + ": " + ec.message());
    }
}

}  // namespace

Record Record::open(const std::string& file, const fs::path& store_dir, int rate, double sample_rate) {
    Record r;
    r.own_dir_ = store_dir.empty();
    r.dir_ = r.own_dir_ ? ownDir() : store_dir;
    try {
        fs::create_directories(r.dir_);
        const std::string stem = fs::path(file).stem().string();
        // the files read whole into the store at once
        if (io::PowerFactoryReader::matches(file)) {
            if (rate != 1) throw std::runtime_error(file + ": one sampling rate only (rate " + std::to_string(rate) + " asked)");
            r.meta_ = io::PowerFactoryReader::import(file, stem, r.dir_);
            writeMeta(r.dir_, r.meta_);
            return r;
        }
        if (io::PscadReader::matches(file)) {
            if (rate != 1) throw std::runtime_error(file + ": one sampling rate only (rate " + std::to_string(rate) + " asked)");
            r.meta_ = io::PscadReader::import(file, fs::path(io::PscadReader::index(file)).stem().string(), r.dir_);
            writeMeta(r.dir_, r.meta_);
            return r;
        }
        if (io::CevReader::matches(file) || io::CsvReader::matches(file) || io::MatReader::matches(file)) {
            if (!fs::is_regular_file(file)) throw std::runtime_error("no file '" + file + "'");
            if (rate != 1) throw std::runtime_error(file + ": one sampling rate only (rate " + std::to_string(rate) + " asked)");
            r.meta_ = io::CevReader::matches(file)   ? io::CevReader::import(file, stem, r.dir_)
                      : io::CsvReader::matches(file) ? io::CsvReader::import(file, stem, r.dir_, sample_rate)
                                                     : io::MatReader::import(file, stem, r.dir_, sample_rate);
            writeMeta(r.dir_, r.meta_);
            return r;
        }
        if (io::PcapReader::matches(file)) {
            // a capture: `rate` picks its record (each stream, then the GOOSE)
            if (!fs::is_regular_file(file)) throw std::runtime_error("no file '" + file + "'");
            auto got = io::PcapReader::import(file, stem, [&](const std::string&) { return r.dir_; }, rate);
            r.meta_ = got.front().meta;
            writeMeta(r.dir_, r.meta_);
            return r;
        }
        if (io::Pl4Reader::matches(file)) {
            if (rate != 1) throw std::runtime_error(file + ": one sampling rate only (rate " + std::to_string(rate) + " asked)");
            r.pl4_ = fs::absolute(file).string();
            r.meta_ = io::Pl4Reader::readMeta(r.pl4_, stem);
            writeMeta(r.dir_, r.meta_);
            return r;
        }
        io::RecordPaths paths;
        if (io::ComtradeReader::isCff(file))
            paths = io::ComtradeReader::splitCff(file, (r.dir_ / "source").string());
        else
            paths = io::ComtradeReader::resolve(file);
        if (paths.cfg.empty() || !fs::exists(paths.cfg))
            throw std::runtime_error("no COMTRADE .cfg at '" + file + "'");
        const std::string name = fs::path(paths.stem).filename().string();
        const bool one = io::ComtradeReader::hasOneRate(paths.cfg);
        if (!one && paths.dat.empty()) throw std::runtime_error("no .dat for " + paths.cfg);
        const int rates = one ? 1 : io::ComtradeReader::rateCount(paths);
        if (rate < 1 || rate > rates)
            throw std::runtime_error(file + ": no sampling rate " + std::to_string(rate) + " (it has "
                                     + std::to_string(rates) + ")");
        if (!one) {
            paths = io::ComtradeReader::splitRate(paths, rate, (r.dir_ / "rate").string());
        }
        r.cfg_ = fs::absolute(paths.cfg).string();
        r.dat_ = paths.dat.empty() ? std::string() : fs::absolute(paths.dat).string();
        r.meta_ = io::ComtradeReader::readMeta(r.cfg_, name);
        // the store's own readers look for the source here
        Json source = r.meta_.contains("source") ? *r.meta_.getValue("source") : Json::object();
        source.put("format", Json(std::string("comtrade")));
        source.put("cfg", Json(r.cfg_));
        source.put("dat", Json(r.dat_));
        r.meta_.put("source", source);
        writeMeta(r.dir_, r.meta_);
    } catch (...) {
        if (r.own_dir_) {
            std::error_code ec;
            fs::remove_all(r.dir_, ec);
            r.own_dir_ = false;
        }
        throw;
    }
    return r;
}

Record::Record(Record&& o) noexcept
    : meta_(std::move(o.meta_)), dir_(std::move(o.dir_)), cfg_(std::move(o.cfg_)),
      dat_(std::move(o.dat_)), pl4_(std::move(o.pl4_)), own_dir_(o.own_dir_) {
    o.own_dir_ = false;
}

Record& Record::operator=(Record&& o) noexcept {
    if (this != &o) {
        if (own_dir_) {
            std::error_code ec;
            fs::remove_all(dir_, ec);
        }
        meta_ = std::move(o.meta_);
        dir_ = std::move(o.dir_);
        cfg_ = std::move(o.cfg_);
        dat_ = std::move(o.dat_);
        pl4_ = std::move(o.pl4_);
        own_dir_ = o.own_dir_;
        o.own_dir_ = false;
    }
    return *this;
}

Record::~Record() {
    if (own_dir_) {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }
}

double Record::frequency() const { return meta_.getDouble("line_frequency", 0.0); }
double Record::sampleRate() const { return meta_.getDouble("sample_rate", 0.0); }

std::vector<std::string> Record::analog() const { return keysOf(meta_.getValue("analog")); }

std::vector<std::string> Record::digital() const {
    const Json* d = meta_.getValue("digital");
    return keysOf(d != nullptr ? d->getValue("channels") : nullptr);
}

store::Column Record::column(const std::string& channel) {
    // a sum, "IAW+IAX": each of its terms into the store, then added
    if (const std::vector<std::string> terms = store::sumTerms(meta_, channel); terms.size() > 1) {
        for (const std::string& term : terms) column(term);
        return store::readColumn(dir_, meta_, channel);
    }
    const Json* analog = meta_.getValue("analog");
    const Json* ch = analog != nullptr ? analog->getValue(channel) : nullptr;
    if (ch == nullptr) {
        std::string have;
        for (const std::string& n : this->analog()) have += (have.empty() ? "" : ", ") + n;
        throw std::runtime_error("channel '" + channel + "' does not exist; available: " + have);
    }
    if (ch->getString("file", "").empty()) {
        // not in the store yet: read it from the .dat (or the .pl4), in physical units
        const store::MaterializeResult res =
            !pl4_.empty() ? store::materializePl4(dir_, meta_, pl4_, {channel}, "f64")
                          : store::materialize(dir_, meta_, cfg_, dat_, {channel}, {}, "f64");
        Json analog_obj = *analog;
        for (const auto& [name, sig] : res.signals.objectItems()) {
            Json c = analog_obj.contains(name) ? *analog_obj.getValue(name) : Json::object();
            c.put("file", Json(sig.getString("file", "")));
            c.put("dtype", Json(sig.getString("dtype", "")));
            if (const Json* samples = sig.getValue("samples")) c.put("samples", *samples);
            if (const Json* stats = sig.getValue("stats")) c.put("stats", *stats);
            analog_obj.put(name, c);
        }
        meta_.put("analog", analog_obj);
        writeMeta(dir_, meta_);
    }
    return store::readColumn(dir_, meta_, channel);
}

Json Record::digitals() { return store::allDigitals(dir_); }

}  // namespace comtrader
