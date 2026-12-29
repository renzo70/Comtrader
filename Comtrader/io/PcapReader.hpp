#ifndef COMTRADER_IO_PCAPREADER_HPP
#define COMTRADER_IO_PCAPREADER_HPP

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "core/Json.hpp"

namespace io {

namespace fs = std::filesystem;
using ctjson::Json;

// A network capture (.pcap, .pcapng: what Wireshark and tcpdump write) of a
// process bus: the Sampled Values of IEC 61850-9-2 and the GOOSE of IEC
// 61850-8-1 in it, read into canonical stores. Everything else in the
// capture is passed over.
//
// Sampled Values: a record of each stream (svID, APPID and source MAC).
//  - Its channels: the eight of IEC 61869-9's PhsMeas1, IA IB IC IN VA VB
//    VC VN, currents in mA and voltages in cV on the wire, in A and V in the
//    store; another count of values, S1, S2... as the counts.
//  - Its time: smpCnt counts the samples in the second; a frame lost is a
//    sample of NaN, and the time stays uniform. The rate: smpRate, else
//    where smpCnt wraps, else the capture's times.
//  - A value whose quality is invalid is NaN; questionable, test and
//    substituted, where any sample has them, are binaries (VA.q.test...).
//    The quality's 32 bits are read in either order (bit 0 first, as
//    61850-9-2 Amd 1 numbers them, or last, as the 9-2LE guideline): the
//    13 bits sit at one end or the other.
//  - The hour: with smpSynch set, smpCnt 0 is the top of the second, and
//    the capture's clock gives which second; without it, the capture's time.
// GOOSE: one record of every control block's booleans, each a binary by
// change at the time `t` the publisher stamped (not on a grid). Members of
// other types are passed over and named in meta.source.skipped.
//
// The records: ALIAS, ALIAS~2... for the streams, and ALIAS~goose (ALIAS,
// with no Sampled Values). meta.sv and meta.goose hold what 61850 says of
// each (svID, confRev, smpSynch, frames lost, latency, time allowed to live).
class PcapReader {
public:
    static bool matches(const std::string& path);  // .pcap, .pcapng

    struct Part {
        std::string record;
        Json meta;
    };
    // Every record in the capture, each written in dir(record). only > 0:
    // that one alone (from 1, in the order above).
    static std::vector<Part> import(const std::string& path, const std::string& alias,
                                    const std::function<fs::path(const std::string&)>& dir, int only = 0);
};

}  // namespace io

#endif  // COMTRADER_IO_PCAPREADER_HPP
