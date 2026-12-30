#ifndef COMTRADER_IO_COMTRADECHECK_HPP
#define COMTRADER_IO_COMTRADECHECK_HPP

// A COMTRADE record held against its revision of C37.111 (1991, 1999, 2013).
//
// The reader (io/ComtradeReader.hpp) takes what it can and says little; this
// reads the .cfg again by the letter, on its own, and then the .dat against
// what the .cfg declares: the size, the count and the numbers of the
// samples, the stamps against the rates, each value against its channel's
// range. Nothing is written.
//
//     const io::CheckResult r = io::checkComtrade("fault.cfg");
//     for (const io::CheckFinding& f : r.findings) ...
//     if (r.errors() == 0) ...   // it conforms

#include <string>
#include <vector>

namespace io {

struct CheckFinding {
    // "error": the standard is not met; "warning": read as meant, but not as
    // the standard writes it; "note": allowed, and worth knowing
    std::string severity;
    std::string file;    // the .cfg or the .dat, as given
    long line = 0;       // the line of the .cfg or of an ASCII .dat, from 1; 0: none
    long sample = 0;     // the sample of the .dat, from 1; 0: none
    std::string clause;  // the clause of C37.111-1999 (IEC 60255-24:2001), "" if none is cited
    std::string text;
};

struct CheckResult {
    std::string cfg, dat;        // the files read ("" when there is no .dat)
    std::string revision;        // 1991, 1999, 2013 ("" if the .cfg does not get that far)
    std::string format;          // ASCII, BINARY, BINARY32, FLOAT32
    int analog = 0, status = 0;  // the channels the .cfg describes
    long declared = -1;          // the samples the .cfg counts
    long found = -1;             // the samples the .dat holds
    std::vector<CheckFinding> findings;
    int count(const std::string& severity) const;
    int errors() const { return count("error"); }
};

// `path`: a .cfg (its .dat, or its parts .D00 on, beside it), a name with no
// extension, or a .cff. Throws std::runtime_error when there is no such file.
CheckResult checkComtrade(const std::string& path);

}  // namespace io

#endif  // COMTRADER_IO_COMTRADECHECK_HPP
