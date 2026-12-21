// The library alone, as another program uses it: no command line, no
// project. A record is opened from its file, a channel read in physical
// units and measured. The numbers are the ones `comtrader phasor sel.IAW,VAY
// --at 0.06` and `comtrader analyze` give on examples/1-comtrade.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

#include "lib/Record.hpp"
#include "measure/Fault.hpp"
#include "measure/Measure.hpp"

static int fails = 0;
static void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

static measure::PhasorResult cycleBefore(comtrader::Record& r, const char* ch, double at) {
    const store::Column c = r.column(ch);
    const long cycle = std::lround(c.sample_rate / r.frequency());
    const long i1 = std::lround((at - c.start) * c.sample_rate);
    return measure::phasor(c.values, c.sample_rate, r.frequency(),
                           static_cast<std::size_t>(i1 - cycle), static_cast<std::size_t>(i1));
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_library_use record.cfg\n");
        return 2;
    }
    try {
        comtrader::Record r = comtrader::Record::open(argv[1]);
        check(r.frequency() == 50.0 && r.sampleRate() == 2000.0, "50 Hz, 2 kHz from the header");
        check(r.analog().size() >= 6 && !r.digital().empty(), "analog and digital channels listed");

        const measure::PhasorResult ia = cycleBefore(r, "IAW", 0.06);
        const measure::PhasorResult va = cycleBefore(r, "VAY", 0.06);
        check(std::fabs(ia.rms - 436.6420607) < 1e-4 && std::fabs(ia.angle_deg + 99.9700917) < 1e-5,
              "IAW before the fault: 436.642 A at -99.970 deg");
        check(std::fabs(va.rms - 135.7142682) < 1e-4 && std::fabs(va.angle_deg - 57.5001418) < 1e-5,
              "VAY before the fault: 135.714 kV at 57.500 deg");

        const ctjson::Json d = r.digitals();
        check(d.contains("TRIP"), "the digitals, TRIP among them");

        // the fault, from the record's columns (what `comtrader analyze` prints)
        const store::Column cva = r.column("VAY"), cvb = r.column("VBY"), cvc = r.column("VCY");
        const store::Column cia = r.column("IAW"), cib = r.column("IBW"), cic = r.column("ICW");
        const measure::FaultAnalysis f = measure::analyzeFault(cva.values, cvb.values, cvc.values, cia.values,
                                                               cib.values, cic.values, r.sampleRate(), r.frequency());
        check(f.found && f.type == "AG" && std::fabs(cia.start + f.onset - 0.0925) < 1e-9,
              "analyzeFault: a to ground, from 0.0925 s");
        check(f.cleared && std::fabs(cia.start + f.clearing - 0.1865) < 5e-4 && f.poles[1].interrupted,
              "analyzeFault: cleared at 0.1865 s, the three poles open");
        check(f.has_z && f.loop == "ag" && std::fabs(std::abs(f.z) * 1e3 - 36.41) < 0.01,
              "analyzeFault: the loop a-g, 36.41 ohm (kV over A)");

        // a sum of channels: the two CTs of a bay with two breakers
        const store::Column cx = r.column("IAX"), cwx = r.column("IAW+IAX");
        bool adds = cwx.values.size() == cia.values.size() && cwx.unit == cia.unit && cwx.start == cia.start;
        for (std::size_t k = 0; adds && k < cwx.values.size(); ++k)
            adds = std::fabs(cwx.values[k] - (cia.values[k] + cx.values[k])) < 1e-9;
        check(adds, "IAW+IAX: the two added, sample by sample");
        bool units = false;
        try {
            r.column("IAW+VAY");
        } catch (const std::runtime_error& e) {
            units = std::string(e.what()).find("do not add") != std::string::npos;
        }
        check(units, "IAW+VAY: amperes and kilovolts do not add");

        bool refused = false;
        try {
            r.column("IA");
        } catch (const std::runtime_error& e) {
            refused = std::string(e.what()).find("available: ") != std::string::npos;
        }
        check(refused, "an unknown channel is refused, the ones there listed");

        // the other formats through the same door: the examples' .pl4 and .cev
        const std::filesystem::path examples = std::filesystem::path(argv[1]).parent_path().parent_path();
        comtrader::Record p = comtrader::Record::open((examples / "3-pl4" / "psrc074.pl4").string());
        const store::Column vp = p.column("V_BUS1A");
        check(std::fabs(p.sampleRate() - 100000.0) < 0.01 && p.frequency() == 0.0 && vp.values.size() > 1000 &&
                  std::fabs(measure::systemFrequency(vp.values, vp.sample_rate) - 60.0) < 0.01,
              "a .pl4: 100 kHz, no frequency in it, 60 Hz as its voltage shows");
        comtrader::Record c = comtrader::Record::open((examples / "5-sel-cev" / "sel421_er.cev").string());
        check(c.frequency() == 60.0 && c.sampleRate() == 480.0 && c.column("IA").values.size() == 961 &&
                  c.digitals().contains("ER"),
              "a .cev: 60 Hz, 480 Hz, IA and the digital ER");
    } catch (const std::exception& e) {
        std::printf("FAIL  %s\n", e.what());
        return 1;
    }
    return fails != 0;
}
