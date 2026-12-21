// What the recorder wrote, opened and analyzed with libcomtrader.
//     analysis RECORD.cfg
#include <cstdio>
#include <exception>

#include "lib/Record.hpp"
#include "measure/Fault.hpp"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: analysis RECORD.cfg\n");
        return 2;
    }
    try {
        comtrader::Record r = comtrader::Record::open(argv[1]);
        const auto va = r.column("VA"), vb = r.column("VB"), vc = r.column("VC");
        const auto ia = r.column("IA"), ib = r.column("IB"), ic = r.column("IC");
        const measure::FaultAnalysis f = measure::analyzeFault(va.values, vb.values, vc.values, ia.values,
                                                               ib.values, ic.values, r.sampleRate(), r.frequency());
        std::printf("%s fault, %.1f ms long\n", f.type.c_str(), (f.clearing - f.onset) * 1e3);
        return f.type == "AG" ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "analysis: %s\n", e.what());
        return 1;
    }
}
