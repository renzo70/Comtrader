#ifndef COMTRADER_APP_FREQUENCY_HPP
#define COMTRADER_APP_FREQUENCY_HPP

// The frequency a command measures with. It belongs to a place, not to a
// record: the two sides of a dc link may be at 50 and at 60 Hz in one run.
// So: --freq; else what the record declares; else 50 or 60 Hz as the signals
// themselves show it (measure::systemFrequency). Never a guess: a 60 Hz
// signal measured at 50 Hz gives plausible wrong phasors.

#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "app/Channels.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "measure/Measure.hpp"
#include "store/Store.hpp"

namespace cmdutil {

struct Frequency {
    double hz = 0.0;
    std::string on;   // the channel it was measured on; empty: given, or declared

    std::string said() const {
        char b[40];
        std::snprintf(b, sizeof b, "%g Hz", hz);
        return on.empty() ? std::string(b) : std::string(b) + " (measured on " + on + ")";
    }
    // beside a result's "frequency"
    void put(Json& j) const {
        if (!on.empty()) j.put("frequency_measured_on", on);
    }
};

// `channels`: those of the place measured, the surest first (its voltages).
// They must not be of two frequencies. Where none of them is clear (a current
// that only flows in the fault), the record's voltages say it, if all that
// are clear agree; without voltages, its currents.
inline Frequency frequencyFor(const std::string& given, const app::Project& project, const std::string& record,
                              const Json& meta, const std::vector<std::string>& channels) {
    Frequency f;
    if (!given.empty()) {
        f.hz = std::stod(given);
        if (!(f.hz > 0.0)) throw std::runtime_error("--freq takes the system's frequency, 50 or 60");
        return f;
    }
    auto measured = [&](const std::string& ch) {
        const store::Column col = store::readColumn(project.signalsDir() / record, meta, ch);
        return measure::systemFrequency(col.values, col.sample_rate);
    };
    if ((f.hz = meta.getDouble("line_frequency", 0.0)) > 0.0) {
        // what the record declares, unless its own waves say the other
        // (a .cfg left at 60 Hz in a 50 Hz system): measured there, every
        // phasor is off and no fault is found, with nothing to say why
        for (const std::string& ch : channels) {
            double hz = 0.0;
            try { hz = measured(ch); } catch (const std::exception&) { continue; }
            if (!(hz > 0.0)) continue;
            if (std::abs(hz - f.hz) > 0.05 * f.hz) {
                char b[160];
                std::snprintf(b, sizeof b, "the record says %g Hz, but %s is at %g Hz: give --freq %g "
                              "(or --freq %g, to measure at what it says)", f.hz, ch.c_str(), hz, hz, f.hz);
                throw std::runtime_error(b);
            }
            break;
        }
        return f;
    }

    auto among = [&](const std::vector<std::string>& names, const char* more) {
        for (const std::string& ch : names) {
            const double hz = measured(ch);
            if (!(hz > 0.0)) continue;
            if (!(f.hz > 0.0)) {
                f.hz = hz;
                f.on = ch;
            } else if (hz != f.hz) {
                char b[60];
                std::snprintf(b, sizeof b, " is at %g Hz and ", f.hz);
                std::string say = f.on + b + ch;
                std::snprintf(b, sizeof b, " at %g Hz", hz);
                throw std::runtime_error(say + b + more);
            }
        }
        return f.hz > 0.0;
    };
    if (among(channels, ": they are not of one place")) return f;
    const std::string why = channels.empty() ? "" : channels.front() + " does not show its frequency, and ";
    if (const Json* an = meta.getValue("analog"))
        for (const char* want : {"v", "i"}) {
            std::vector<std::string> names;
            for (const auto& [name, a] : an->objectItems())
                if (chan::quantityOf(name, a.getString("unit", "")) == want) names.push_back(name);
            try {
                if (among(names, ": give --freq 50 or 60")) return f;
            } catch (const std::runtime_error& e) {
                throw std::runtime_error(why + e.what());
            }
        }
    throw std::runtime_error("the record does not say its frequency, and no voltage or current of it shows 50 or 60 Hz "
                             "clearly: give --freq 50 or 60");
}

}  // namespace cmdutil

#endif
