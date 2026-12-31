// What /api/live serves: a run that is going on, whoever gives its frames
// (the ring a real-time program writes, LiveRing.hpp; a process bus,
// LiveBus.hpp). Frame k is at time k * dt; a row of it is its channels'
// values, then its status words.
//
// A run may also have binaries that change by themselves, off its frames
// (the GOOSE of a bus): each change with its time, asked for apart
// (events), and a stamp that moves when there is something new to ask.
#ifndef COMTRADER_APP_LIVESOURCE_HPP
#define COMTRADER_APP_LIVESOURCE_HPP

#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>

#include "core/Json.hpp"

namespace live {

constexpr std::uint32_t kRunning = 1, kEnded = 2;

class Run {
public:
    virtual ~Run() = default;
    virtual ctjson::Json info() const = 0;   // what it is: its name, its step, its channels
    virtual double dt() const = 0;
    virtual std::uint64_t id() const = 0;    // another at each start
    virtual std::uint32_t state() const = 0;
    virtual std::uint64_t head() const = 0;  // frames there are
    virtual std::uint64_t capacity() const = 0;   // how many of the last it keeps
    virtual std::uint32_t channels() const = 0;
    virtual std::uint32_t statusWords() const = 0;
    // Frames first .. first + count - 1, a row each, into out. Returns how
    // many of them, from the first, are good.
    virtual std::uint64_t copy(std::uint64_t first, std::uint64_t count, unsigned char* out) const = 0;
    // It is still the run its source gives (the source has not started again).
    virtual bool current() const = 0;
    // Its binaries by change: another stamp when there is one more of them,
    // or one more change (0: it has none); and the changes from the one
    // numbered `from` on, with the binaries there are.
    virtual std::uint32_t stamp() const { return 0; }
    virtual ctjson::Json events(std::uint64_t from) const {
        (void)from;
        ctjson::Json j = ctjson::Json::object();
        j.put("ok", true);
        j.put("stamp", 0.0);
        j.put("from", 0.0);
        j.put("digitals", ctjson::Json::array());
        j.put("events", ctjson::Json::array());
        return j;
    }
};

// The run there is now. Throws when there is none yet, saying why.
using Open = std::function<std::unique_ptr<Run>()>;

inline std::string hex64(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}

}  // namespace live

#endif
