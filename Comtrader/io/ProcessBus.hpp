#ifndef COMTRADER_IO_PROCESSBUS_HPP
#define COMTRADER_IO_PROCESSBUS_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

// A process bus as it is read: the frames of a capture, one at a time as its
// bytes come (a file read whole, or what a program that captures writes as it
// goes), and what the Sampled Values (IEC 61850-9-2) and the GOOSE (IEC
// 61850-8-1) in them say, kept by stream and by control block. PcapReader
// makes records of it; whoever follows a bus as it runs reads the same.
namespace io::bus {

struct Frame {
    double time = 0.0;  // s since 1970
    int link = 1;       // the link type: 1 Ethernet, 113 Linux cooked, 276 its second form
    const unsigned char* p = nullptr;
    std::size_t n = 0;
};

struct Count {
    long frames = 0, untimed = 0, other_links = 0;
    bool cut = false;
};

// The frames of a .pcap or a .pcapng, in the capture's order.
class Frames {
public:
    // name: what an error calls the capture (its path)
    explicit Frames(std::string name);
    // The whole frames in the n bytes at p, each given to f (its bytes are
    // good only while f runs); returns how many bytes they took. What is
    // left begins a frame that has not all come: give it again, with what
    // follows it. last: nothing follows, and what is left is a capture cut
    // short. Throws on what is no capture.
    std::size_t take(const unsigned char* p, std::size_t n, bool last, const std::function<void(const Frame&)>& f);
    Count count;

private:
    struct Iface { int link = 1; double unit = 1e-6; double offset = 0.0; };
    std::string name_;
    int kind_ = 0;          // 0 not known yet, 1 pcap, 2 pcapng
    bool big_ = false;      // the capture's byte order
    bool stopped_ = false;  // a block that cannot be: nothing after it is read
    double unit_ = 1e-6;    // of a pcap's stamps
    int link_ = 1;          // a pcap's
    std::vector<Iface> ifaces_;  // a pcapng section's
};

// ---- Sampled Values: a stream is an svID, an APPID and a source

struct Stream {
    std::string svid, mac, datset;
    unsigned appid = 0;
    uint32_t confrev = 0;
    bool confrev_changed = false;
    std::size_t values = 0;  // a sample's values
    long frames = 0, mismatched = 0;
    std::map<int, long> asdus_per_frame, smprates;
    // one entry an ASDU, in the capture's order
    std::vector<int> cnt;
    std::vector<double> cap;
    std::vector<int> synch;
    std::vector<unsigned char> first_in_frame;
    std::vector<int32_t> val;
    std::vector<uint32_t> q;
};

// ---- GOOSE: a control block is a gocbRef, an APPID and a source

struct Leaf {
    std::string path;  // 1, 2, 3.1...
    unsigned tag = 0;
    int value = -1;    // a boolean's
};

struct Message {
    double arrival = 0, t = 0;
    bool t_synced = true;
    uint32_t st = 0, sq = 0, tal = 0;
    bool simulation = false;
    std::vector<Leaf> data;
};

struct Block {
    std::string gocb, goid, datset, mac;
    unsigned appid = 0;
    uint32_t confrev = 0;
    std::vector<Message> msgs;
};

// What the frames say, as they are given: the Sampled Values in `streams`,
// the GOOSE in `blocks`, each in the order it first came.
class Decoder {
public:
    void frame(const Frame& fr);
    std::vector<Stream> streams;
    std::vector<Block> blocks;
    long sv_frames = 0, goose_frames = 0, other = 0;

private:
    std::map<std::string, std::size_t> sv_index_, goose_index_;
};

std::string hex4(unsigned v);  // 0x4000
// What a control block's channels are called before their member's place
// (IED1_TRIP.1): its goID, or with none its gocbRef, as a channel's name can be.
std::string nameOf(const Block& b);

// The eight values of IEC 61869-9's PhsMeas1: their names, their units, and
// what a count is worth (mA and cV on the wire: tables 904 and 906).
extern const char* const PHS_NAMES[8];
extern const char* const PHS_UNITS[8];
extern const double PHS_SCALE[8];

// The rate a stream's smpCnt shows where it wraps: `top` is the highest
// count seen (a counter of 16 bits wraps before a second of 96 kHz does).
double rateOfWrap(int top);
// The standard rates (61869-9, table 902; the 9-2LE guideline's), for a rate
// measured by the capture's clock.
double snapRate(double r);
// How many samples from the one counted a to the one counted c, `seconds`
// of the capture's clock after it: smpCnt's step, and the whole seconds a
// step may hide. Negative: c came late, it is from before a.
long long samplesBetween(int a, int c, double rate, double seconds);
// The hour (s since 1970) of a synchronized stream's sample counted cnt and
// captured at cap: smpCnt 0 is the top of the second, the capture's clock
// says which second.
double hourOf(int cnt, double cap, double rate);

}  // namespace io::bus

#endif  // COMTRADER_IO_PROCESSBUS_HPP
