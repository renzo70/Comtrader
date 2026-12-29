#ifndef COMTRADER_IO_CFGTEXT_HPP
#define COMTRADER_IO_CFGTEXT_HPP

// What a .cfg says, as both writers put it down (io::writeComtrade, a record
// at once; io::ComtradeStream, a sample at a time): the writers' own, not
// the library's interface.

#include <string>
#include <vector>

namespace io::detail {

inline constexpr const char* EOL = "\r\n";

struct CfgAnalog {
    std::string name, ph, ccbm, unit;
    double a = 1.0, b = 0.0, skew = 0.0;
    long long rmin = 0, rmax = 0;
    double primary = 1.0, secondary = 1.0;
    std::string ps = "P";
};

struct CfgDigital {
    std::string name, ph, ccbm;
    int y = 0;
};

struct CfgText {
    std::string station, device, revision;
    double line_frequency = 50.0;
    double sample_rate = 0.0;
    long samples = 0;
    std::string first_sample, trigger;  // dd/mm/yyyy,hh:mm:ss.ffffff
    std::string dat_type;               // ASCII, BINARY, BINARY32, FLOAT32
    double timemult = 1.0;
    std::string time_code, local_code, tmq_code, leapsec;
    std::vector<CfgAnalog> analog;
    std::vector<CfgDigital> digital;
};

// Throws on a revision or a .dat type the standard does not have, or a type
// its revision does not.
void checkRevision(const std::string& rev, const std::string& dat_format);
// The least power of ten that keeps the last stamp in 32 bits.
double timeMultiplier(double samples, double step, const std::string& rev);
// 1999 names its files as DOS did (3): 8 characters at most before the
// extension, no space or dot. A note when `prefix`'s name is not one.
void noteFileName(const std::string& prefix, const std::string& rev, std::vector<std::string>* notes);
// The .cfg, its text fields made as the revision allows (each change to
// `notes`). Throws when it cannot be written.
void writeCfg(const std::string& path, const CfgText& text, std::vector<std::string>* notes);

}  // namespace io::detail

#endif  // COMTRADER_IO_CFGTEXT_HPP
