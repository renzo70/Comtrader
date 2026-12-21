// A recorder, as its maker writes it on libcomtrade: three voltages and
// three currents sampled without end, the last cycles kept in a ring; when
// a current passes its threshold, the ring and what follows are written, a
// sample at a time, as a COMTRADE record.
//     recorder PREFIX
#include <cmath>
#include <cstdio>
#include <deque>
#include <exception>
#include <vector>

#include "io/ComtradeStream.hpp"

constexpr double kF = 60.0, kRate = 1920.0, kPi = 3.141592653589793;
constexpr int kCycle = 32;

// The line: at rest until 0.5 s, then phase A to ground, cleared six cycles
// on. (A converter's samples, here made up.)
static std::vector<double> sampleAt(long n, int& trip) {
    const double t = n / kRate, w = 2 * kPi * kF * t, fault = 0.5, clear = fault + 6 / kF;
    const bool in = t >= fault && t < clear, after = t >= clear;
    trip = t >= fault + 1.5 / kF && t < clear + 2 / kF;
    std::vector<double> v(6);
    for (int p = 0; p < 3; ++p) {
        const double ph = -2 * kPi / 3 * p;
        v[p] = 66.4 * (p == 0 && in ? 0.4 : 1.0) * std::sin(w + ph);                        // kV
        v[3 + p] = after ? 0.0 : (p == 0 && in ? 4200.0 : 300.0) * std::sin(w + ph - (in ? 1.3 : 0.4));  // A
    }
    return v;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: recorder PREFIX\n");
        return 2;
    }
    try {
        io::StreamHeader h;
        h.station = "TEST BAY";
        h.device = "RECORDER";
        h.dat_format = "int16";
        h.line_frequency = kF;
        h.sample_rate = kRate;
        h.first_sample = "15/07/2024,10:00:00.000000";   // a clock would give it
        const char* names[6] = {"VA", "VB", "VC", "IA", "IB", "IC"};
        for (int k = 0; k < 6; ++k) {
            io::StreamAnalog c;
            c.name = names[k];
            c.ph = std::string(1, "ABC"[k % 3]);
            c.unit = k < 3 ? "kV" : "A";
            c.min = k < 3 ? -150.0 : -20000.0;            // the converter's full scale
            c.max = -c.min;
            h.analog.push_back(c);
        }
        h.digital = {{"TRIP"}};

        // four cycles kept before the trigger, ten written after it
        std::deque<std::vector<double>> ring;
        std::deque<int> ring_trip;
        long n = 0;
        for (;; ++n) {
            int trip;
            std::vector<double> s = sampleAt(n, trip);
            if (std::fabs(s[3]) > 1500.0 || std::fabs(s[4]) > 1500.0 || std::fabs(s[5]) > 1500.0) {
                ring.push_back(s);
                ring_trip.push_back(trip);
                break;
            }
            ring.push_back(s);
            ring_trip.push_back(trip);
            if (ring.size() > 4 * kCycle) { ring.pop_front(); ring_trip.pop_front(); }
        }
        const long first = n - static_cast<long>(ring.size()) + 1;
        char when[40];
        std::snprintf(when, sizeof when, "15/07/2024,10:00:%09.6f", first / kRate);
        h.first_sample = when;

        io::ComtradeStream rec(argv[1], h);
        for (std::size_t i = 0; i < ring.size(); ++i) rec.sample(ring[i], {ring_trip[i]});
        rec.trigger(static_cast<long>(ring.size()) - 1);
        for (long k = 1; k <= 10 * kCycle; ++k) {
            int trip;
            const std::vector<double> s = sampleAt(n + k, trip);
            rec.sample(s, {trip});
        }
        rec.close();
        std::printf("%s: %ld samples, the trigger at sample %zu\n", rec.cfg().c_str(), rec.samples(), ring.size());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "recorder: %s\n", e.what());
        return 1;
    }
    return 0;
}
