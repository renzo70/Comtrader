// A live ring written as OpenHIL's loop writes it (DESIGN §14.3), from the
// specification and not from OpenHIL's code: what the viewer's live mode is
// tried against, with no real-time program at hand.
//
//     ring_writer PATH RATE SECONDS [FAULT_AT [FREQ [OLD]]]
//
// Three voltages and three currents of a 50 Hz system (FREQ: what the ring
// says of its frequency; 0, not said), RATE frames a second for SECONDS, in
// real time. From FAULT_AT seconds on, phase a carries a fault for five
// cycles, then the three currents stop. The ring is left there, marked
// ended.
//
// OLD: the run is a continuous one that has been going for OLD seconds when
// this program starts: its frames are numbered from there on, the ring is
// full of the ones just before, and FAULT_AT counts from this start.
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s PATH RATE SECONDS [FAULT_AT [FREQ [OLD]]]\n", argv[0]);
        return 2;
    }
    const char* path = argv[1];
    const double rate = std::atof(argv[2]), seconds = std::atof(argv[3]);
    const double fault_at = argc > 4 ? std::atof(argv[4]) : -1.0;
    const double said = argc > 5 ? std::atof(argv[5]) : 0.0;
    const double old = argc > 6 ? std::atof(argv[6]) : 0.0;
    const std::uint64_t k0 = static_cast<std::uint64_t>(old * rate);   // the frame this program starts at
    const std::uint32_t N = 6, capacity = 1u << 14, slot = 8 + 8 * N, header = 4096;
    const std::size_t bytes = header + static_cast<std::size_t>(capacity) * slot;

    ::unlink(path);   // a new object at each start
    const int fd = ::open(path, O_CREAT | O_EXCL | O_RDWR, 0644);
    if (fd < 0 || ::ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        std::perror("ring_writer");
        return 1;
    }
    unsigned char* at = static_cast<unsigned char*>(::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    ::close(fd);
    if (at == MAP_FAILED) return 1;
    std::memset(at, 0, bytes);

    auto put32 = [&](std::size_t off, std::uint32_t v) { std::memcpy(at + off, &v, 4); };
    auto put64 = [&](std::size_t off, std::uint64_t v) { std::memcpy(at + off, &v, 8); };
    auto putd = [&](std::size_t off, double v) { std::memcpy(at + off, &v, 8); };
    put32(8, 2);
    put32(12, header);
    put32(16, N);
    put32(20, 0);
    put32(24, capacity);
    put32(28, slot);
    putd(32, 1.0 / rate);
    putd(40, said);
    put64(48, static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::system_clock::now().time_since_epoch()).count()) -
                  static_cast<std::uint64_t>(old * 1e9));
    put64(56, static_cast<std::uint64_t>(::getpid()) * 2654435761u + static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::snprintf(reinterpret_cast<char*>(at + 64), 64, "%s", "bench");
    // named as CTP names them, the groups said (nothing read out of a name)
    const char* labels[N] = {"BUS1.a.v", "BUS1.b.v", "BUS1.c.v", "L1.a.i", "L1.b.i", "L1.c.i"};
    const char* members[3] = {"a", "b", "c"};
    for (std::uint32_t c = 0; c < N; ++c) {
        unsigned char* d = at + 256 + 128 * c;
        std::snprintf(reinterpret_cast<char*>(d), 48, "%s", labels[c]);
        std::snprintf(reinterpret_cast<char*>(d + 48), 8, "%s", c < 3 ? "V" : "A");
        put32(256 + 128 * c + 56, c < 3 ? 0 : 2);
        std::snprintf(reinterpret_cast<char*>(d + 64), 48, "%s", c < 3 ? "BUS1.v" : "L1.i");
        std::snprintf(reinterpret_cast<char*>(d + 112), 8, "%s", members[c % 3]);
        std::snprintf(reinterpret_cast<char*>(d + 120), 8, "%s", "ac3");
    }
    const double w = 2.0 * M_PI * 50.0, third = 2.0 * M_PI / 3.0;
    auto write = [&](std::uint64_t k) {
        const double t = static_cast<double>(k) / rate;
        const double since = k >= k0 ? static_cast<double>(k - k0) / rate : -1.0;   // of this program's start
        const bool fault = fault_at >= 0 && since >= fault_at && since < fault_at + 0.1;
        const bool open = fault_at >= 0 && since >= fault_at + 0.1;
        double v[N];
        for (int p = 0; p < 3; ++p) {
            v[p] = 187794.0 * std::cos(w * t - p * third) * (fault && p == 0 ? 0.55 : 1.0);
            const double amp = open ? 0.0 : (fault && p == 0 ? 4200.0 : 600.0);
            v[3 + p] = amp * std::cos(w * t - p * third - (fault && p == 0 ? 1.25 : 0.35));
        }
        unsigned char* s = at + header + (k & (capacity - 1)) * static_cast<std::uint64_t>(slot);
        std::memcpy(s, &k, 8);
        std::memcpy(s + 8, v, 8 * N);
    };
    // a run already going: the ring holds what came just before
    for (std::uint64_t k = k0 > capacity ? k0 - capacity : 0; k < k0; ++k) write(k);
    put64(128, k0);
    put32(136, 1);                         // running
    std::memcpy(at, "OHILRING", 8);        // last: now it is a ring

    const auto t_start = std::chrono::steady_clock::now();
    const std::uint64_t total = k0 + static_cast<std::uint64_t>(seconds * rate);
    std::uint64_t head = k0;
    while (head < total) {
        // the frames due by now
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
        const std::uint64_t due = std::min<std::uint64_t>(total, k0 + static_cast<std::uint64_t>(now * rate) + 1);
        for (; head < due; ++head) {
            write(head);
            __atomic_store_n(reinterpret_cast<std::uint64_t*>(at + 128), head + 1, __ATOMIC_RELEASE);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const std::uint32_t ended = 2;
    __atomic_store_n(reinterpret_cast<std::uint32_t*>(at + 136), ended, __ATOMIC_RELEASE);
    ::munmap(at, bytes);
    return 0;
}
