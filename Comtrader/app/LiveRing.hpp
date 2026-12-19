// A live source: the ring a real-time program writes in shared memory.
//
// OpenHIL's loop puts every solved step in a ring (its hil/ring.h, DRAFT
// v1; DESIGN §14.3 here): one writer that never waits, any number of
// readers it does not see. This is Comtrader's reader of that layout,
// written from the specification, not from OpenHIL's code:
//
//     0    header, 256 bytes (RingHeader)
//     256  channels x 128 bytes (RingChannel): what each channel is
//     header_bytes: capacity x slot { u64 frame; f64 value[channels];
//                                     u64 status[status_words] }
//
// Frame k is in slot k % capacity, its time k * dt. A frame copied is
// good when its slot says k and k + capacity > head after the copy.
// The writer makes a new object at each start: a reader that sees the
// state ended, or no frame for a while, opens the name again.
#ifndef COMTRADER_APP_LIVERING_HPP
#define COMTRADER_APP_LIVERING_HPP

#ifndef _WIN32

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace live {

struct RingHeader {
    char magic[8];             // "OHILRING"
    std::uint32_t version;     // 2
    std::uint32_t header_bytes;
    std::uint32_t channels;
    std::uint32_t status_words;
    std::uint32_t capacity;    // a power of two
    std::uint32_t slot_bytes;  // 8 + 8 channels + 8 status_words
    double dt;
    double frequency;          // 0: not said
    std::int64_t epoch_ns;     // CLOCK_REALTIME at frame 0; 0: not said
    std::uint64_t run;         // another at each start
    char name[64];
    std::uint64_t head;        // frames written (atomic)
    std::uint32_t state;       // 1 running, 2 ended
    std::uint32_t reserved0;
    std::uint64_t steps, late;             // how it goes: not used here
    double worst, deadline;
    std::uint32_t about_at, about_bytes;   // what the case says of itself, text; 0: nothing
    unsigned char reserved[72];
};
// A channel says what it is; nothing is read out of its name. Its name
// is the expression that records it in the case's language ("P.a.v",
// "Lf.a.i", "ctl.id"), its group named the same way ("P.v").
struct RingChannel {
    char label[48];            // its name
    char unit[8];              // "V", "A", or empty
    std::uint32_t kind;        // the case's kind of output (CTP's probe kind)
    std::uint32_t reserved;
    char group[48];            // the group it is a member of; empty: none
    char member[8];            // which: "a", "b", "0" ...
    char set[8];               // the group's phase set: "ac3" ...
};
static_assert(sizeof(RingHeader) == 256, "ring header: 256 bytes");
static_assert(sizeof(RingChannel) == 128, "ring channel: 128 bytes");

constexpr std::uint32_t kRingVersion = 2;   // 2: 128-byte channels, with their group
constexpr std::uint32_t kRingEnded = 2;

// "energ500" is /dev/shm/openhil.energ500; a path is itself.
inline std::string ringPath(const std::string& name) {
    if (name.find('/') != std::string::npos) return name;
    return "/dev/shm/openhil." + name;
}

class Ring {
public:
    explicit Ring(const std::string& path) : path_(path) {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) throw std::runtime_error("no live run at " + path);
        struct stat st {};
        if (::fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(RingHeader))) {
            // (no size yet: its writer has just made it. There is no run there yet.)
            const bool making = st.st_size == 0;
            ::close(fd);
            throw std::runtime_error(making ? "no live run at " + path + " yet" : path + " is not a live ring");
        }
        bytes_ = static_cast<std::size_t>(st.st_size);
        inode_ = st.st_ino;
        void* at = ::mmap(nullptr, bytes_, PROT_READ, MAP_SHARED, fd, 0);
        ::close(fd);
        if (at == MAP_FAILED) throw std::runtime_error("cannot map " + path);
        base_ = static_cast<const unsigned char*>(at);
        const RingHeader& h = header();
        const bool ok = std::memcmp(h.magic, "OHILRING", 8) == 0 && h.version == kRingVersion && h.channels > 0 &&
                        h.capacity > 0 && (h.capacity & (h.capacity - 1)) == 0 &&
                        h.slot_bytes == 8u + 8u * h.channels + 8u * h.status_words &&
                        h.header_bytes >= sizeof(RingHeader) + sizeof(RingChannel) * static_cast<std::uint64_t>(h.channels) &&
                        static_cast<std::uint64_t>(h.header_bytes) + static_cast<std::uint64_t>(h.capacity) * h.slot_bytes <= bytes_ &&
                        h.dt > 0.0;
        if (!ok) {
            // A ring its writer is still making has its size and no name yet (the
            // magic is the last thing written): there is no run there yet, which
            // is not an error. Whoever asked waits, as before the program starts.
            static const char none[8] = {0, 0, 0, 0, 0, 0, 0, 0};
            const bool ours = std::memcmp(h.magic, "OHILRING", 8) == 0;
            const bool making = std::memcmp(h.magic, none, 8) == 0;
            const std::uint32_t version = h.version;   // h is in the mapping let go next
            ::munmap(at, bytes_);
            base_ = nullptr;
            if (making) throw std::runtime_error("no live run at " + path + " yet");
            // a ring of another version: one a program built before (or after)
            // this one left there; its next start makes a new one, so it is a
            // run not started yet, said with its version
            if (ours)
                throw std::runtime_error("no live run of version " + std::to_string(kRingVersion) + " at " + path +
                                         ": the ring there is of version " + std::to_string(version));
            throw std::runtime_error(path + " is not a live ring");
        }
        // the header's own sizes, taken once: the object is another program's
        channels_ = h.channels;
        status_ = h.status_words;
        capacity_ = h.capacity;
        slot_ = h.slot_bytes;
        slots_ = base_ + h.header_bytes;
    }
    ~Ring() {
        if (base_ != nullptr) ::munmap(const_cast<unsigned char*>(base_), bytes_);
    }
    Ring(const Ring&) = delete;
    Ring& operator=(const Ring&) = delete;

    const RingHeader& header() const { return *reinterpret_cast<const RingHeader*>(base_); }
    const RingChannel& channel(std::uint32_t c) const {
        return *reinterpret_cast<const RingChannel*>(base_ + sizeof(RingHeader) + sizeof(RingChannel) * static_cast<std::uint64_t>(c));
    }
    // The case's own words: lines, their parts apart by tabs ("page Grid B2.v").
    std::string about() const {
        const RingHeader& h = header();
        const std::uint64_t at = h.about_at, n = h.about_bytes;
        if (n == 0 || at < sizeof(RingHeader) + sizeof(RingChannel) * static_cast<std::uint64_t>(channels_) || at + n > h.header_bytes ||
            at + n > bytes_)
            return {};
        return std::string(reinterpret_cast<const char*>(base_) + at, static_cast<std::size_t>(n));
    }
    std::uint64_t head() const { return __atomic_load_n(&header().head, __ATOMIC_ACQUIRE); }
    std::uint32_t state() const { return __atomic_load_n(&header().state, __ATOMIC_ACQUIRE); }
    std::uint32_t channels() const { return channels_; }
    std::uint32_t statusWords() const { return status_; }
    std::uint32_t capacity() const { return capacity_; }
    std::size_t rowBytes() const { return 8u * (channels_ + status_); }
    ino_t inode() const { return inode_; }
    const std::string& path() const { return path_; }

    // The name still leads to this object (the writer has not started again).
    bool current() const {
        struct stat st {};
        return ::stat(path_.c_str(), &st) == 0 && st.st_ino == inode_;
    }

    // Frames first .. first + count - 1, a row each (values, then status
    // words), into out. Returns how many of them, from the first, are good.
    std::uint64_t copy(std::uint64_t first, std::uint64_t count, unsigned char* out) const {
        const std::size_t row = rowBytes();
        std::uint64_t good = 0;
        for (std::uint64_t k = first; k < first + count; ++k, ++good) {
            const unsigned char* slot = slots_ + (k & (capacity_ - 1)) * static_cast<std::uint64_t>(slot_);
            std::uint64_t number;
            std::memcpy(&number, slot, 8);
            if (number != k) break;
            std::memcpy(out + good * row, slot + 8, row);
        }
        // what the writer came round to while this copied is not to be trusted
        // (none of them is kept then: the caller starts again nearer the head)
        if (good > 0 && first + capacity_ <= head()) return 0;
        return good;
    }

private:
    std::string path_;
    const unsigned char* base_ = nullptr;
    const unsigned char* slots_ = nullptr;
    std::size_t bytes_ = 0;
    ino_t inode_ = 0;
    std::uint32_t channels_ = 0, status_ = 0, capacity_ = 0, slot_ = 0;
};

}  // namespace live

#endif  // _WIN32
#endif
