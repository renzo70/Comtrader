// A live source: a process bus, as it goes.
//
// The Sampled Values (IEC 61850-9-2) of one stream, followed while a
// program that captures writes them (tcpdump, dumpcap: a .pcap or a .pcapng
// that grows, or their output on this program's standard input), or, on
// Linux, heard on a network interface itself. Comtrader only listens: it
// sends nothing.
//
// To the page it is a run (LiveSource.hpp): its step is one over the
// stream's rate, frame k is the sample k after the first one seen, as smpCnt
// counts them, and its channels are the stream's values in their units
// (IEC 61869-9's PhsMeas1: IA IB IC IN in A, VA VB VC VN in V). A sample
// lost is a frame of NaN; one whose quality is invalid is NaN. The hour of
// frame 0 is smpCnt's when the stream is synchronized, the capture's when
// it is not.
//
// A file: followed like `tail -f`, for as long as the page listens; the
// file begun again is another run. The standard input: its end is the
// run's.
//
// An interface (Linux): a packet socket, bound to it and opened to receive
// only. The kernel hands this program the frames of Sampled Values and of
// GOOSE alone (a filter on their EtherTypes, behind a VLAN tag too), each
// with the time it came. The interface is made promiscuous for as long as
// the socket lives: the frames are multicast, addressed to no one here.
// Opening it takes the capability CAP_NET_RAW, which is let go once the
// socket is open.
#ifndef COMTRADER_APP_LIVEBUS_HPP
#define COMTRADER_APP_LIVEBUS_HPP

#include <memory>
#include <string>

#include "app/LiveSource.hpp"

namespace live {

class Bus {
public:
    // what: a capture's path, "-" for the standard input, or an interface's
    // name (isInterface). sv: the svID of the stream to follow; empty, the
    // first that comes. Throws when the interface cannot be listened to.
    Bus(const std::string& what, const std::string& sv);
    // The name is a network interface of this computer, and no file (Linux;
    // nowhere else yet).
    static bool isInterface(const std::string& name);
    // The interfaces there are here, for an error to name.
    static std::string interfaces();
    // The stream as it is now; throws while there is none, saying why.
    std::unique_ptr<Run> open() const;

    struct Shared;

private:
    std::shared_ptr<Shared> shared_;
};

}  // namespace live

#endif
