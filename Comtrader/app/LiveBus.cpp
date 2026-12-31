#include "app/LiveBus.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#ifdef __linux__
#include <arpa/inet.h>
#include <cerrno>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/if_packet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#endif

#include "app/Cli.hpp"
#include "io/ProcessBus.hpp"

namespace live {

using ctjson::Json;
namespace bus = io::bus;

namespace {

void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// ---- the capture's bytes, as they come
#ifdef _WIN32
int openRead(const std::string& path) { return ::_open(path.c_str(), _O_RDONLY | _O_BINARY); }
int readSome(int fd, unsigned char* p, std::size_t n) { return ::_read(fd, p, static_cast<unsigned>(n)); }
void closeRead(int fd) { ::_close(fd); }
void binaryInput() { ::_setmode(0, _O_BINARY); }
#else
int openRead(const std::string& path) { return ::open(path.c_str(), O_RDONLY | O_CLOEXEC); }
int readSome(int fd, unsigned char* p, std::size_t n) { return static_cast<int>(::read(fd, p, n)); }
void closeRead(int fd) { ::close(fd); }
void binaryInput() {}
#endif

// The file read so far is still the one of that name: it has not been begun
// again (made anew, or cut shorter than what was read).
bool sameFile(int fd, const std::string& path, std::uint64_t read) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size < read) return false;
#ifndef _WIN32
    struct stat a {}, b {};
    if (::fstat(fd, &a) != 0 || ::stat(path.c_str(), &b) != 0 || a.st_ino != b.st_ino || a.st_dev != b.st_dev) return false;
#else
    (void)fd;
#endif
    return true;
}

// One run: a stream, from the first sample of it seen. Its samples in a ring
// of the last `capacity` (slot k % capacity holds frame k).
struct Data {
    std::uint64_t id = 0;
    double rate = 0;
    std::size_t K = 0;   // a sample's values
    std::uint64_t capacity = 0, head = 0;
    std::uint32_t state = kRunning;
    double first = 0;   // the hour of frame 0, s since 1970
    bool first_synced = false;
    std::vector<double> rows;
    std::vector<std::uint64_t> number;
    std::vector<unsigned char> got;   // the sample came (0: a NaN where one was lost)
    // what 61850 says of it (as meta.sv of the capture opened, DESIGN 20.3)
    std::string svid, mac, datset, rate_from;
    unsigned appid = 0;
    std::uint32_t confrev = 0;
    bool confrev_changed = false, synced = false;
    int synch = 0, per_frame = 1;
    long frames = 0, mismatched = 0, duplicate = 0, late = 0;
    std::uint64_t received = 0;
    std::uint32_t qlow = 0, qhigh = 0;   // the quality's bits seen, at one end and at the other
    std::vector<long> invalid;
    double lat_lo = 1e9, lat_hi = -1e9, lat_sum = 0;
    long lat_n = 0;
    // its binaries by change (the booleans of the GOOSE heard beside the
    // stream): each change with its time, in s since frame 0. The last of
    // them are kept; `initial` is a binary's value before the oldest kept.
    struct Digital { std::string name; int initial = 0; };
    struct Event { double t = 0; std::uint32_t ch = 0; int v = 0; };
    std::vector<Digital> digitals;
    std::deque<Event> events;
    std::uint64_t events_first = 0;   // the number of the oldest kept
    std::uint32_t stamp = 0;          // moves with one more binary, change, or thing to say of a control block

    bool msb() const { return qhigh != 0 && qlow == 0; }   // bit 0 first (61850-9-2 Amd 1), not last (9-2LE)
    std::string channel(std::size_t k) const { return K == 8 ? bus::PHS_NAMES[k] : "S" + std::to_string(k + 1); }
};

// A control block of GOOSE as its messages come: its booleans' values now,
// and what a subscriber of it would have seen.
struct Goose {
    bool seen = false;
    std::string name, gocb, goid, datset, mac;
    unsigned appid = 0;
    std::uint32_t confrev = 0, st = 0, tal = 0;
    std::size_t members = 0;
    std::vector<std::size_t> which;   // its booleans' places in the data set
    std::vector<std::string> paths;
    std::vector<int> vals;
    long base = -1;                   // its first boolean among the run's binaries
    long messages = 0, changes = 0, lapses = 0, odd = 0;
    bool simulation = false, silent = false;
    double last = 0;                  // its last message's arrival
    double lat_lo = 1e9, lat_hi = -1e9, lat_sum = 0;
    long lat_n = 0;

    Json said() const {
        Json g = Json::object();
        g.put("name", name);
        g.put("gocbRef", gocb);
        if (!goid.empty()) g.put("goID", goid);
        if (!datset.empty()) g.put("datSet", datset);
        g.put("APPID", bus::hex4(appid));
        g.put("source_mac", mac);
        g.put("confRev", static_cast<double>(confrev));
        g.put("members", static_cast<double>(members));
        g.put("booleans", static_cast<double>(which.size()));
        g.put("messages", static_cast<double>(messages));
        g.put("state_changes", static_cast<double>(changes));
        g.put("timeAllowedtoLive_ms", static_cast<double>(tal));
        g.put("lapses", static_cast<double>(lapses));
        g.put("simulation", simulation);
        g.put("silent", silent);
        if (odd > 0) g.put("messages_of_another_data_set", static_cast<double>(odd));
        if (lat_n > 0) {
            Json lat = Json::object();
            lat.put("min_ms", lat_lo * 1e3);
            lat.put("mean_ms", lat_sum / static_cast<double>(lat_n) * 1e3);
            lat.put("max_ms", lat_hi * 1e3);
            g.put("latency", lat);
        }
        return g;
    }
};

}  // namespace

struct Bus::Shared {
    std::mutex m;
    std::string what, want;
    bool iface = false;                // what is an interface's name
    // what it is, in a sentence
    std::string where() const { return iface ? "interface " + what : what == "-" ? std::string("the standard input") : what; }
    std::shared_ptr<Data> run;
    std::string waiting;               // why there is no run yet
    std::vector<std::string> others;   // the streams not followed
    std::vector<Goose> goose;          // the control blocks heard, in the decoder's order
    Json gooseSaid() const {
        Json all = Json::array();
        for (const Goose& g : goose)
            if (g.seen) all.push(g.said());
        return all;
    }
    long goose_frames = 0, other_frames = 0;   // heard and not shown; and what was neither Sampled Values nor GOOSE
};

namespace {

// ---- the run, as the server asks for it
class BusRun : public Run {
public:
    BusRun(std::shared_ptr<Bus::Shared> s, std::shared_ptr<Data> d) : s_(std::move(s)), d_(std::move(d)) {}

    Json info() const override {
        std::lock_guard<std::mutex> lock(s_->m);
        const Data& d = *d_;
        Json j = cli::ok();
        j.put("name", d.svid);
        j.put("path", s_->what);
        j.put("dt", 1.0 / d.rate);
        j.put("frequency", 0.0);   // (a stream does not say its system's)
        j.put("epoch_ms", d.first * 1e3);
        j.put("run", hex64(d.id));
        j.put("state", d.state == kEnded ? "ended" : "running");
        j.put("head", static_cast<double>(d.head));
        j.put("capacity", static_cast<double>(d.capacity));
        j.put("status_words", 0.0);
        const bool phs = d.K == 8;
        Json channels = Json::array();
        for (std::size_t k = 0; k < d.K; ++k) {
            Json e = Json::object();
            e.put("label", d.channel(k));
            e.put("unit", phs ? std::string(bus::PHS_UNITS[k]) : std::string());
            if (phs && k % 4 != 3) {   // the three phases, a set; the neutral beside them
                static const char* const member[3] = {"a", "b", "c"};
                e.put("group", k < 4 ? "I" : "V");
                e.put("member", member[k % 4]);
                e.put("set", "ac3");
            }
            channels.push(e);
        }
        j.put("channels", channels);

        Json sv = Json::object();
        sv.put("svID", d.svid);
        sv.put("APPID", bus::hex4(d.appid));
        sv.put("source_mac", d.mac);
        if (!d.datset.empty()) sv.put("datSet", d.datset);
        sv.put("confRev", static_cast<double>(d.confrev));
        sv.put("smpRate", d.rate);
        sv.put("rate_from", d.rate_from);
        if (phs) {
            char variant[64];
            std::snprintf(variant, sizeof variant, "F%.0fS%dI4U4", d.rate, d.per_frame);
            sv.put("variant", std::string(variant));
        }
        sv.put("asdus_per_frame", static_cast<double>(d.per_frame));
        sv.put("frames", static_cast<double>(d.frames));
        sv.put("samples", static_cast<double>(d.head));
        sv.put("lost", static_cast<double>(d.head - d.received));
        sv.put("duplicate", static_cast<double>(d.duplicate));
        sv.put("out_of_order", static_cast<double>(d.late));
        sv.put("quality_bits", d.qhigh == 0 && d.qlow == 0 ? "none set yet"
                               : d.msb() ? "bit 0 first (IEC 61850-9-2 Amd 1)" : "bit 0 last (9-2LE)");
        Json inv = Json::object();
        for (std::size_t k = 0; k < d.K; ++k)
            if (d.invalid[k] > 0) inv.put(d.channel(k), static_cast<double>(d.invalid[k]));
        sv.put("invalid", inv);
        sv.put("smpSynch", static_cast<double>(d.synch));
        sv.put("synchronized", d.synced);
        if (d.lat_n > 0) {
            Json latency = Json::object();
            latency.put("min_ms", d.lat_lo * 1e3);
            latency.put("mean_ms", d.lat_sum / static_cast<double>(d.lat_n) * 1e3);
            latency.put("max_ms", d.lat_hi * 1e3);
            sv.put("latency", latency);
        }
        if (d.confrev_changed) sv.put("confRev_changed", true);
        if (d.mismatched > 0) sv.put("asdus_of_another_size", static_cast<double>(d.mismatched));
        j.put("sv", sv);
        Json others = Json::array();
        for (const std::string& o : s_->others) others.push(Json(o));
        j.put("others", others);
        j.put("goose_frames", static_cast<double>(s_->goose_frames));
        j.put("other_frames", static_cast<double>(s_->other_frames));
        j.put("goose", s_->gooseSaid());
        j.put("stamp", static_cast<double>(d.stamp));
        return j;
    }
    std::uint32_t stamp() const override {
        std::lock_guard<std::mutex> lock(s_->m);
        return d_->stamp;
    }
    Json events(std::uint64_t from) const override {
        std::lock_guard<std::mutex> lock(s_->m);
        const Data& d = *d_;
        const std::uint64_t end = d.events_first + d.events.size();
        from = std::min(std::max(from, d.events_first), end);
        Json j = cli::ok();
        j.put("run", hex64(d.id));
        j.put("stamp", static_cast<double>(d.stamp));
        j.put("from", static_cast<double>(from));
        j.put("next", static_cast<double>(end));
        Json digitals = Json::array();
        for (const Data::Digital& g : d.digitals) {
            Json e = Json::object();
            e.put("name", g.name);
            e.put("initial", static_cast<double>(g.initial));
            digitals.push(e);
        }
        j.put("digitals", digitals);
        Json events = Json::array();
        for (std::uint64_t k = from; k < end; ++k) {
            const Data::Event& e = d.events[static_cast<std::size_t>(k - d.events_first)];
            Json one = Json::array();
            one.push(Json(static_cast<double>(e.ch)));
            one.push(Json(e.t));
            one.push(Json(static_cast<double>(e.v)));
            events.push(one);
        }
        j.put("events", events);
        j.put("goose", s_->gooseSaid());
        return j;
    }
    double dt() const override { return 1.0 / d_->rate; }
    std::uint64_t id() const override { return d_->id; }
    std::uint32_t state() const override {
        std::lock_guard<std::mutex> lock(s_->m);
        return d_->state;
    }
    std::uint64_t head() const override {
        std::lock_guard<std::mutex> lock(s_->m);
        return d_->head;
    }
    std::uint64_t capacity() const override { return d_->capacity; }
    std::uint32_t channels() const override { return static_cast<std::uint32_t>(d_->K); }
    std::uint32_t statusWords() const override { return 0; }
    std::uint64_t copy(std::uint64_t first, std::uint64_t count, unsigned char* out) const override {
        std::lock_guard<std::mutex> lock(s_->m);
        const Data& d = *d_;
        const std::size_t row = 8 * d.K;
        std::uint64_t good = 0;
        for (std::uint64_t k = first; k < first + count; ++k, ++good) {
            const std::uint64_t slot = k % d.capacity;
            if (d.number[slot] != k) break;
            std::memcpy(out + good * row, &d.rows[slot * d.K], row);
        }
        return good;
    }
    bool current() const override {
        std::lock_guard<std::mutex> lock(s_->m);
        return s_->run == d_;
    }

private:
    std::shared_ptr<Bus::Shared> s_;
    std::shared_ptr<Data> d_;
};

// ---- one capture, from its start: its frames as they come, and the stream
// followed in them
class Pass {
public:
    explicit Pass(std::shared_ptr<Bus::Shared> s) : s_(std::move(s)), frames_(s_->where()) {
        std::lock_guard<std::mutex> lock(s_->m);
        s_->goose.clear();
    }

    // The bytes read so far and not yet taken; returns how many it took.
    std::size_t take(const unsigned char* p, std::size_t n, bool last) {
        const std::size_t took = frames_.take(p, n, last, [&](const bus::Frame& fr) { frame(fr); });
        drain(last);
        return took;
    }
    // A frame heard on an interface; and, after some of them, what they said
    void frame(const bus::Frame& fr) {
        now_ = std::max(now_, fr.time);
        said_.frame(fr);
    }
    void heard() { drain(false); }
    // The capture is over (why: it was no capture; empty: it came to its end)
    void end(const std::string& why) {
        std::lock_guard<std::mutex> lock(s_->m);
        if (d_) d_->state = kEnded;
        if (s_->run == nullptr || s_->run->state == kEnded)
            s_->waiting = !why.empty() ? why : "the capture ended with no stream of Sampled Values to follow";
    }

private:
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

    // What the frames taken said: the stream's samples into the run, the
    // GOOSE's changes beside them, and the rest let go (the decoder keeps
    // every sample and message; a bus has no end).
    void drain(bool ended) {
        std::lock_guard<std::mutex> lock(s_->m);
        samples(ended);
        messages();
    }

    void samples(bool ended) {
        std::vector<bus::Stream>& streams = said_.streams;
        if (chosen_ == kNone)
            for (std::size_t i = 0; i < streams.size() && chosen_ == kNone; ++i)
                if (s_->want.empty() || streams[i].svid == s_->want) chosen_ = i;
        s_->others.clear();
        for (std::size_t i = 0; i < streams.size(); ++i) {
            if (i == chosen_) continue;
            s_->others.push_back(streams[i].svid + " (APPID " + bus::hex4(streams[i].appid) + ")");
            letGo(streams[i]);
        }
        s_->goose_frames = said_.goose_frames;
        s_->other_frames = said_.other;
        if (chosen_ == kNone) {
            std::string have;
            for (const std::string& o : s_->others) have += (have.empty() ? "" : ", ") + o;
            if (s_->run == nullptr)
                s_->waiting = s_->want.empty() ? "no Sampled Values in " + frames_name() + " yet"
                                               : "no stream '" + s_->want + "' in " + frames_name() + " yet" +
                                                     (have.empty() ? "" : " (there are: " + have + ")");
            return;
        }
        bus::Stream& st = streams[chosen_];
        const std::size_t m = st.cnt.size();
        if (m == 0) return;
        if (!d_) {
            // the rate: smpRate, else where smpCnt wraps, else (none in two
            // seconds, or the capture ended) the capture's times
            double rate = 0;
            std::string from;
            if (!st.smprates.empty()) {
                rate = std::max_element(st.smprates.begin(), st.smprates.end(), [](auto& a, auto& b) { return a.second < b.second; })->first;
                from = "smpRate";
            } else {
                for (; scanned_ < m; ++scanned_) {
                    top_ = std::max(top_, st.cnt[scanned_]);
                    if (scanned_ > 0 && st.cnt[scanned_] < st.cnt[scanned_ - 1] - 1000) wraps_ = true;
                }
                const double span = st.cap.back() - st.cap.front();
                if (wraps_) {
                    rate = bus::rateOfWrap(top_);
                    from = "smpCnt's wrap";
                } else if (m >= 2 && span > 0 && (span > 2.0 || ended)) {
                    rate = bus::snapRate((st.cnt.back() - st.cnt.front()) / span);
                    from = "the capture's times";
                }
            }
            if (!(rate > 0)) {
                if (s_->run == nullptr) s_->waiting = "stream " + st.svid + ": no rate yet (it sends no smpRate: when its smpCnt wraps)";
                return;
            }
            begin(st, rate, from);
        }
        for (std::size_t i = 0; i < m; ++i) place(st, i);
        Data& d = *d_;
        d.frames = st.frames;
        d.mismatched = st.mismatched;
        d.confrev_changed = st.confrev_changed;
        long most = 0;
        for (auto& [k, c] : st.asdus_per_frame)
            if (c > most) { most = c; d.per_frame = k; }
        letGo(st);
    }
    std::string frames_name() const { return s_->where(); }

    // ---- the GOOSE: each control block's booleans, and their changes into
    // the run, each at the time it was made
    void messages() {
        std::vector<Goose>& all = s_->goose;
        bool news = false;
        for (std::size_t b = 0; b < said_.blocks.size(); ++b) {
            bus::Block& blk = said_.blocks[b];
            if (b >= all.size()) all.emplace_back();
            Goose& g = all[b];
            for (const bus::Message& m : blk.msgs) {
                if (!g.seen) {
                    // its first message: what its data set is, and its booleans as they are
                    g.seen = true;
                    g.name = bus::nameOf(blk);
                    g.gocb = blk.gocb;
                    g.goid = blk.goid;
                    g.datset = blk.datset;
                    g.mac = blk.mac;
                    g.appid = blk.appid;
                    g.members = m.data.size();
                    for (std::size_t k = 0; k < m.data.size(); ++k) {
                        if (m.data[k].tag != 0x83) continue;
                        g.which.push_back(k);
                        g.paths.push_back(m.data[k].path);
                        g.vals.push_back(m.data[k].value);
                    }
                    if (d_) add(*d_, g);
                    news = true;
                } else if (!sameShape(g, m)) {
                    ++g.odd;
                    continue;
                } else {
                    // the subscriber's tolerance: twice the time allowed to live (8-1)
                    if (g.tal > 0 && m.arrival - g.last > 2.0 * g.tal / 1000.0) ++g.lapses;
                    // (a message with the state number it had is said again: no change)
                    if (m.st != g.st) news = change(g, m) || news;
                }
                ++g.messages;
                g.last = m.arrival;
                g.tal = m.tal;
                g.st = m.st;
                g.confrev = blk.confrev;
                if (m.simulation && !g.simulation) news = true;
                g.simulation = g.simulation || m.simulation;
            }
            blk.msgs.clear();
        }
        // none for more than twice its time allowed to live, by the capture's clock: its subscriber has let it go
        for (Goose& g : all) {
            const bool silent = g.seen && g.tal > 0 && now_ - g.last > 2.0 * g.tal / 1000.0;
            news = news || silent != g.silent;
            g.silent = silent;
        }
        if (news && d_) ++d_->stamp;
    }
    static bool sameShape(const Goose& g, const bus::Message& m) {
        if (m.data.size() != g.members) return false;
        for (std::size_t k : g.which)
            if (m.data[k].tag != 0x83) return false;
        return true;
    }
    // The block's booleans, among the run's binaries
    static void add(Data& d, Goose& g) {
        g.base = static_cast<long>(d.digitals.size());
        for (std::size_t c = 0; c < g.which.size(); ++c) {
            const std::string base = g.name + "." + g.paths[c];
            std::string name = base;
            for (int k = 2; std::any_of(d.digitals.begin(), d.digitals.end(), [&](const Data::Digital& o) { return o.name == name; }); ++k)
                name = base + "#" + std::to_string(k);
            d.digitals.push_back({name, g.vals[c]});
        }
    }
    // When the change a message brings was made, in s since the run's frame 0.
    // Its publisher says the time (t), and that is the one: but which second
    // it was is taken from the arrival, set against the samples that arrived
    // about then, as a sample's own hour is (the computer that listens may
    // be seconds off the bus's clock). With no synchronized t, or a stream
    // that is not synchronized, the arrival is all there is.
    double when(const bus::Message& m) const {
        const Data& d = *d_;
        const double by_arrival = (static_cast<double>(ref_idx_) + (m.arrival - ref_cap_) * d.rate) / d.rate;
        if (!(d.first_synced && m.t > 0 && m.t_synced)) return by_arrival;
        const double by_t = m.t - d.first;
        return by_t - std::round(by_t - by_arrival);
    }
    // A message of another state number: the booleans that are not what they were
    bool change(Goose& g, const bus::Message& m) {
        ++g.changes;
        if (m.t > 0 && m.t_synced) {
            const double l = m.arrival - m.t;
            g.lat_lo = std::min(g.lat_lo, l);
            g.lat_hi = std::max(g.lat_hi, l);
            g.lat_sum += l;
            ++g.lat_n;
        }
        const bool run = d_ != nullptr && g.base >= 0;
        const double t = run ? when(m) : 0;
        for (std::size_t c = 0; c < g.which.size(); ++c) {
            const int v = m.data[g.which[c]].value;
            if (v == g.vals[c]) continue;
            g.vals[c] = v;
            if (!run) continue;
            Data& d = *d_;
            const std::uint32_t ch = static_cast<std::uint32_t>(g.base) + static_cast<std::uint32_t>(c);
            if (t <= 0) {   // before the run's first sample: it is how the run finds it
                d.digitals[ch].initial = v;
                continue;
            }
            d.events.push_back({t, ch, v});
        }
        if (run && d_->events.size() > 60000) {
            Data& d = *d_;
            for (int k = 0; k < 10000; ++k) {
                d.digitals[d.events.front().ch].initial = d.events.front().v;
                d.events.pop_front();
                ++d.events_first;
            }
        }
        return true;
    }

    static void letGo(bus::Stream& st) {
        st.cnt.clear();
        st.cap.clear();
        st.synch.clear();
        st.first_in_frame.clear();
        st.val.clear();
        st.q.clear();
    }

    // A run of the stream, its frame 0 the sample `at`
    void begin(const bus::Stream& st, double rate, const std::string& from, std::size_t at = 0) {
        if (d_) d_->state = kEnded;
        auto d = std::make_shared<Data>();
        std::random_device rd;
        d->id = static_cast<std::uint64_t>(rd()) << 32 | rd();
        d->rate = rate;
        d->rate_from = from;
        d->K = st.values;
        // what a page asks back: a minute and some; and no more than 64 MB
        const double limit = 64e6 / (8.0 * static_cast<double>(std::max<std::size_t>(d->K, 1)));
        d->capacity = static_cast<std::uint64_t>(std::max(4096.0, std::min(std::ceil(rate * 70.0), limit)));
        d->rows.assign(d->capacity * d->K, std::numeric_limits<double>::quiet_NaN());
        d->number.assign(d->capacity, ~static_cast<std::uint64_t>(0));
        d->got.assign(d->capacity, 0);
        d->invalid.assign(d->K, 0);
        d->svid = st.svid;
        d->mac = st.mac;
        d->datset = st.datset;
        d->appid = st.appid;
        d->confrev = st.confrev;
        d->first_synced = st.synch[at] != 0;
        d->first = d->first_synced ? bus::hourOf(st.cnt[at], st.cap[at], rate) : st.cap[at];
        ref_cnt_ = st.cnt[at];
        ref_cap_ = st.cap[at];
        ref_idx_ = 0;
        fresh_ = true;
        // the GOOSE heard so far: their booleans as they are now
        for (Goose& g : s_->goose) {
            g.base = -1;
            if (g.seen) add(*d, g);
        }
        d->stamp = d->digitals.empty() ? 0 : 1;
        d_ = d;
        s_->run = d;
        s_->waiting.clear();
    }

    // The ASDU i of the stream, in its frame: counted from the last one that
    // moved the run on, by smpCnt's step and the capture's clock
    void place(const bus::Stream& st, std::size_t i) {
        long long idx = 0;
        if (fresh_) {
            fresh_ = false;
        } else {
            const long long step = bus::samplesBetween(ref_cnt_, st.cnt[i], d_->rate, st.cap[i] - ref_cap_);
            if (step < -2 * static_cast<long long>(d_->rate)) {
                // more than two seconds back: not a frame that came late. The
                // stream (or the clock that stamps it) began again: another run
                begin(st, d_->rate, d_->rate_from, i);
                fresh_ = false;
            } else {
                idx = ref_idx_ + step;
                if (step > 0) {
                    ref_cnt_ = st.cnt[i];
                    ref_cap_ = st.cap[i];
                    ref_idx_ = idx;
                } else if (step == 0) {
                    ++d_->duplicate;
                    return;
                } else {
                    ++d_->late;
                    if (idx < 0) return;
                }
            }
        }
        Data& d = *d_;
        const std::uint64_t k = static_cast<std::uint64_t>(idx);
        if (k >= d.head) {
            // the samples between, lost: frames of NaN (the last `capacity` of them)
            for (std::uint64_t g = k >= d.capacity && k - d.capacity + 1 > d.head ? k - d.capacity + 1 : d.head; g < k; ++g) blank(d, g);
            d.head = k + 1;
        } else if (k + d.capacity <= d.head) {
            return;   // too old: its slot is another frame's
        }
        const std::uint64_t slot = k % d.capacity;
        if (d.number[slot] == k && d.got[slot]) return;   // (the first to come stays)
        d.number[slot] = k;
        d.got[slot] = 1;
        ++d.received;
        const std::size_t K = d.K;
        for (std::size_t c = 0; c < K; ++c) {
            const std::uint32_t q = st.q[i * K + c];
            d.qlow |= q & 0x00001FFFu;
            d.qhigh |= q & 0xFFF80000u;
        }
        const bool msb = d.msb();
        auto bit = [&](std::uint32_t q, int b) { return msb ? (q >> (31 - b)) & 1u : (q >> b) & 1u; };
        for (std::size_t c = 0; c < K; ++c) {
            const std::uint32_t q = st.q[i * K + c];
            if (!bit(q, 0) && bit(q, 1)) {   // invalid
                ++d.invalid[c];
                d.rows[slot * K + c] = std::numeric_limits<double>::quiet_NaN();
            } else {
                d.rows[slot * K + c] = st.val[i * K + c] * (K == 8 ? bus::PHS_SCALE[c] : 1.0);
            }
        }
        d.synch = st.synch[i];
        d.synced = d.synced || st.synch[i] != 0;
        // the latency: a frame's arrival less its oldest sample's time
        if (d.first_synced && st.first_in_frame[i]) {
            const double l = st.cap[i] - (d.first + static_cast<double>(idx) / d.rate);
            d.lat_lo = std::min(d.lat_lo, l);
            d.lat_hi = std::max(d.lat_hi, l);
            d.lat_sum += l;
            ++d.lat_n;
        }
    }
    static void blank(Data& d, std::uint64_t k) {
        const std::uint64_t slot = k % d.capacity;
        d.number[slot] = k;
        d.got[slot] = 0;
        std::fill_n(&d.rows[slot * d.K], d.K, std::numeric_limits<double>::quiet_NaN());
    }

    std::shared_ptr<Bus::Shared> s_;
    bus::Frames frames_;
    bus::Decoder said_;
    std::size_t chosen_ = kNone;
    std::shared_ptr<Data> d_;
    // before the rate is known
    std::size_t scanned_ = 0;
    int top_ = 0;
    bool wraps_ = false;
    // the last sample that moved the run on
    int ref_cnt_ = 0;
    double ref_cap_ = 0;
    long long ref_idx_ = 0;
    bool fresh_ = false;
    double now_ = 0;   // the last frame's time: the capture's clock
};

void say(const std::shared_ptr<Bus::Shared>& s, const std::string& why) {
    std::lock_guard<std::mutex> lock(s->m);
    if (s->run == nullptr) s->waiting = why;
}

// The capture followed, for as long as the program runs
void follow(std::shared_ptr<Bus::Shared> s) {
    const bool input = s->what == "-";
    if (input) binaryInput();
    std::vector<unsigned char> buf(1 << 16);
    for (;;) {
        const int fd = input ? 0 : openRead(s->what);
        if (fd < 0) {
            say(s, "no capture at " + s->what + " yet");
            nap(200);
            continue;
        }
        Pass pass(s);
        std::size_t have = 0;
        std::uint64_t read = 0;
        std::string why;
        try {
            for (int idle = 0;;) {
                if (have == buf.size()) buf.resize(2 * buf.size());   // (a frame longer than what is held)
                const int n = readSome(fd, buf.data() + have, buf.size() - have);
                if (n > 0) {
                    idle = 0;
                    have += static_cast<std::size_t>(n);
                    read += static_cast<std::uint64_t>(n);
                    const std::size_t took = pass.take(buf.data(), have, false);
                    std::memmove(buf.data(), buf.data() + took, have - took);
                    have -= took;
                    continue;
                }
                if (input || n < 0) {   // the standard input's end is the run's
                    pass.take(buf.data(), have, true);
                    break;
                }
                // a file: what follows has not been written yet; or the file was begun again
                if (++idle % 10 == 0 && !sameFile(fd, s->what, read)) break;
                nap(20);
            }
        } catch (const std::exception& ex) {
            // not a capture: said, and (a file) looked at again, in case it is made anew
            why = ex.what();
            if (input) std::cerr << "comtrader view: " << why << std::endl;
        }
        pass.end(why);
        if (input) return;
        closeRead(fd);
        nap(300);
    }
}

#ifdef __linux__
// ---- an interface: a packet socket that only receives

// The socket, bound to the interface. loop: it is the loopback, where every
// frame is seen twice, going and coming.
int listenTo(const std::string& name, bool& loop) {
    const unsigned index = ::if_nametoindex(name.c_str());
    if (index == 0) throw std::runtime_error("no interface " + name + " here (there are: " + Bus::interfaces() + ")");
    // (of no protocol yet: nothing comes before the filter is there)
    const int fd = ::socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        if (errno == EPERM || errno == EACCES)
            throw std::runtime_error("listening to " + name + " takes the capability CAP_NET_RAW: run this with sudo, or give it to the "
                                     "program once (sudo setcap cap_net_raw+ep on its file); or let tcpdump listen: "
                                     "sudo tcpdump -i " + name + " -U -w - 'ether proto 0x88ba' | comtrader view --bus -");
        throw std::runtime_error("cannot open a packet socket to listen to " + name + ": " + std::strerror(errno));
    }
    // Sampled Values (88-BA) and GOOSE (88-B8) only, behind one VLAN tag too:
    // the kernel hands this program nothing else of what the interface carries
    static sock_filter only[] = {
        {BPF_LD | BPF_H | BPF_ABS, 0, 0, 12},              // 0: the EtherType
        {BPF_JMP | BPF_JEQ | BPF_K, 6, 0, 0x88BA},         // 1
        {BPF_JMP | BPF_JEQ | BPF_K, 5, 0, 0x88B8},         // 2
        {BPF_JMP | BPF_JEQ | BPF_K, 1, 0, 0x8100},         // 3: a VLAN tag
        {BPF_JMP | BPF_JEQ | BPF_K, 0, 4, 0x88A8},         // 4
        {BPF_LD | BPF_H | BPF_ABS, 0, 0, 16},              // 5: the EtherType behind it
        {BPF_JMP | BPF_JEQ | BPF_K, 1, 0, 0x88BA},         // 6
        {BPF_JMP | BPF_JEQ | BPF_K, 0, 1, 0x88B8},         // 7
        {BPF_RET | BPF_K, 0, 0, 0x40000},                  // 8: the frame, whole
        {BPF_RET | BPF_K, 0, 0, 0},                        // 9: not this one
    };
    const sock_fprog prog{sizeof only / sizeof only[0], only};
    auto fail = [&](const std::string& what) {
        const std::string why = std::strerror(errno);
        ::close(fd);
        return std::runtime_error("cannot " + what + " " + name + ": " + why);
    };
    if (::setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &prog, sizeof prog) != 0) throw fail("set the filter to listen to");
    const int on = 1, room = 8 << 20;
    ::setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPNS, &on, sizeof on);   // each frame with the time the kernel took it
    ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &room, sizeof room);
    sockaddr_ll at{};
    at.sll_family = AF_PACKET;
    at.sll_protocol = htons(ETH_P_ALL);
    at.sll_ifindex = static_cast<int>(index);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&at), sizeof at) != 0) throw fail("listen to");
    // the frames are multicast, addressed to no one here: every frame the
    // interface sees, for as long as this socket lives
    packet_mreq all{};
    all.mr_ifindex = static_cast<int>(index);
    all.mr_type = PACKET_MR_PROMISC;
    if (::setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &all, sizeof all) != 0) throw fail("hear every frame of");
    ifreq ifr{};
    std::strncpy(ifr.ifr_name, name.c_str(), IFNAMSIZ - 1);
    loop = ::ioctl(fd, SIOCGIFFLAGS, &ifr) == 0 && (ifr.ifr_flags & IFF_LOOPBACK) != 0;
    return fd;
}

// The capability that opened the socket is not needed again: let go, for
// this thread and those it starts (the server's).
void letGoOfRaw() {
    __user_cap_header_struct head{};
    head.version = _LINUX_CAPABILITY_VERSION_3;
    __user_cap_data_struct data[2]{};
    if (::syscall(SYS_capget, &head, data) != 0) return;
    const std::uint32_t bit = 1u << CAP_NET_RAW;
    data[0].effective &= ~bit;
    data[0].permitted &= ~bit;
    data[0].inheritable &= ~bit;
    ::syscall(SYS_capset, &head, data);
}

// The interface heard, for as long as the program runs
void listen(std::shared_ptr<Bus::Shared> s, int fd, bool loop) {
    Pass pass(s);
    std::vector<unsigned char> buf(1 << 16);
    std::string why;
    for (;;) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, 200) < 0 && errno != EINTR) {
            why = std::string("listening to it: ") + std::strerror(errno);
            break;
        }
        int n = 0;
        for (; n < 1024; ++n) {
            iovec io{buf.data(), buf.size()};
            sockaddr_ll from{};
            alignas(cmsghdr) char more[128];
            msghdr m{};
            m.msg_name = &from;
            m.msg_namelen = sizeof from;
            m.msg_iov = &io;
            m.msg_iovlen = 1;
            m.msg_control = more;
            m.msg_controllen = sizeof more;
            const ssize_t got = ::recvmsg(fd, &m, MSG_DONTWAIT);
            if (got < 0) {
                // (down for now: it is heard again when it is up)
                if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR && errno != ENETDOWN) why = std::string("it is gone: ") + std::strerror(errno);
                break;
            }
            if (loop && from.sll_pkttype == PACKET_OUTGOING) continue;
            bus::Frame fr;
            fr.link = 1;
            fr.p = buf.data();
            fr.n = static_cast<std::size_t>(got);
            fr.time = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
            for (cmsghdr* c = CMSG_FIRSTHDR(&m); c != nullptr; c = CMSG_NXTHDR(&m, c))
                if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_TIMESTAMPNS) {
                    timespec ts{};
                    std::memcpy(&ts, CMSG_DATA(c), sizeof ts);
                    fr.time = static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
                }
            pass.frame(fr);
        }
        if (n > 0) pass.heard();
        if (!why.empty()) break;
    }
    pass.end(s->where() + ": " + why);
    ::close(fd);
}
#endif  // __linux__

}  // namespace

bool Bus::isInterface(const std::string& name) {
#ifdef __linux__
    std::error_code ec;
    if (name.empty() || name == "-" || name.find('/') != std::string::npos || std::filesystem::exists(name, ec)) return false;
    return ::if_nametoindex(name.c_str()) != 0;
#else
    (void)name;
    return false;
#endif
}

std::string Bus::interfaces() {
    std::string list;
#ifdef __linux__
    if (struct if_nameindex* all = ::if_nameindex()) {
        for (struct if_nameindex* i = all; i->if_index != 0 && i->if_name != nullptr; ++i) list += (list.empty() ? "" : ", ") + std::string(i->if_name);
        ::if_freenameindex(all);
    }
#endif
    return list;
}

Bus::Bus(const std::string& what, const std::string& sv) : shared_(std::make_shared<Shared>()) {
    shared_->what = what;
    shared_->want = sv;
    shared_->iface = isInterface(what);
    shared_->waiting = "no Sampled Values in " + shared_->where() + " yet";
#ifdef __linux__
    if (shared_->iface) {
        bool loop = false;
        const int fd = listenTo(what, loop);
        letGoOfRaw();
        std::thread(listen, shared_, fd, loop).detach();
        return;
    }
#endif
    std::thread(follow, shared_).detach();
}

std::unique_ptr<Run> Bus::open() const {
    std::shared_ptr<Data> d;
    {
        std::lock_guard<std::mutex> lock(shared_->m);
        if (shared_->run == nullptr) throw std::runtime_error(shared_->waiting);
        d = shared_->run;
    }
    return std::make_unique<BusRun>(shared_, d);
}

}  // namespace live
