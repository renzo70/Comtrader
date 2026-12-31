// comtrader view: the project (or a record's file) in the browser.
//
// A small HTTP server on this computer only (127.0.0.1) hands the browser
// the page (web/, built into the binary) and the files of the project, as
// they are on the disk; the page holds the same commands in itself
// (WebAssembly) and does the reading, the measuring and the drawing. The
// server computes nothing and writes nothing: the viewer cannot change the
// project. It tells the page when the project's files change, so a record
// opened or a channel selected in the terminal shows in the page.
//
//     GET /                      the page
//     GET /api/manifest?k=K      the files to hold, each with a stamp (size and time)
//     GET /api/file?k=K&path=P   one of those files
//     GET /api/wait?k=K&v=STAMP  answers when the manifest's stamp is no longer STAMP
//     GET /api/live/info?k=K     a run that is going on (--live, --bus): what it is
//     GET /api/live/stream?k=K   its frames, as they come
//
// --spec FILE.json: the page laid out as that figure (comtrader plot --spec,
// DESIGN 14): the manifest carries it, read again when the file changes, so
// a layout edited beside the run shows at once.
//
// K is a key made for each run and given in the address the command prints:
// another page open in the browser, or another user of this computer,
// cannot read the records without it.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "app/Cli.hpp"
#include "app/Commands.hpp"
#include "app/Helpers.hpp"
#include "app/LiveBus.hpp"
#include "app/LiveRing.hpp"
#include "app/LiveSource.hpp"
#include "app/Project.hpp"
#include "core/Json.hpp"
#include "io/ComtradeReader.hpp"

#include <chrono>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#ifdef COMTRADER_HAS_PAGE
extern const unsigned char kViewerPage[];
extern const std::size_t kViewerPage_len;
#endif

namespace commands {

using namespace cmdutil;
using app::Project;
using cli::Args;
using ctjson::Json;
using io::ComtradeReader;
using io::RecordPaths;

namespace {

namespace fs = std::filesystem;

// ---- the sockets of this computer: the same calls on Windows (Winsock) and
// elsewhere, but for a few names
#ifdef _WIN32
using Socket = SOCKET;
const Socket kNoSocket = INVALID_SOCKET;
void closeSocket(Socket s) {
    ::shutdown(s, SD_BOTH);
    ::closesocket(s);
}
#else
using Socket = int;
const Socket kNoSocket = -1;
void closeSocket(Socket s) {
    ::shutdown(s, SHUT_RDWR);
    ::close(s);
}
#endif

void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// The page has gone away: the other end closed (a read would end at once).
bool hungUp(Socket s) {
    fd_set in;
    FD_ZERO(&in);
    FD_SET(s, &in);
    timeval now{};
    if (::select(static_cast<int>(s) + 1, &in, nullptr, nullptr, &now) <= 0) return false;
    char probe;
    return ::recv(s, &probe, 1, MSG_PEEK) == 0;
}

struct Listed {
    std::string path;
    std::uintmax_t size = 0;
    std::string stamp;
};

struct Opened {
    std::string path, as;
};

// What the page is to show, fixed when the command starts.
struct Subject {
    bool files = false;                // records given as files, not a project
    fs::path root;                     // the project's working directory
    std::vector<std::string> show;     // the records asked for
    std::vector<Opened> open;          // the files, each with its name as a record
    std::vector<std::string> sources;  // every file those records are made of
    std::string live;                  // a live run: the path of its ring (LiveRing.hpp), or the capture of a bus (LiveBus.hpp)
    std::string live_name;             // as it was asked for
    bool bus = false;                  // it is a process bus
    fs::path layout;                   // --spec: the figure the page is laid out as
};

bool listOne(const fs::path& p, std::vector<Listed>& out, std::set<std::string>& seen) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || ec) return false;
    // with / between the names, on Windows too: the page's own files take
    // them so (C:/data/fault.cfg)
    const std::string path = p.generic_string();
    if (!seen.insert(path).second) return true;
    Listed l;
    l.path = path;
    l.size = fs::file_size(p, ec);
    const long long mtime = static_cast<long long>(fs::last_write_time(p, ec).time_since_epoch().count());
    l.stamp = std::to_string(l.size) + ":" + std::to_string(mtime);
    out.push_back(std::move(l));
    return true;
}

// Every file the page holds: the project's own (.comtrader/), the files its
// records were opened from, and the findings.
std::vector<Listed> listFiles(const Subject& subject) {
    std::vector<Listed> out;
    std::set<std::string> seen;
    if (subject.files) {
        for (const std::string& s : subject.sources) listOne(s, out, seen);
        return out;
    }
    const fs::path dir = subject.root / Project::kDirName;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name == "lock" || name.rfind(".tmp") != std::string::npos) continue;
        listOne(it->path(), out, seen);
    }
    // the records' own files, as session.json names them
    try {
        const Json session = Json::parseObject(readFile(dir / "session.json"));
        if (const Json* records = session.getValue("records")) {
            for (const auto& [name, entry] : records->objectItems()) {
                (void)name;
                for (const char* key : {"cfg", "dat", "pl4", "cev", "cff", "csv", "mat", "pscad", "powerfactory"}) {
                    // a file opened by a relative name is the project's
                    // directory's: the page works there
                    const fs::path file(entry.getString(key, ""));
                    if (!file.empty()) listOne((file.is_absolute() ? file : subject.root / file).lexically_normal(), out, seen);
                }
            }
        }
    } catch (const std::exception&) {
        // session.json between two writes: the next look has it
    }
    listOne(subject.root / "findings.jsonl", out, seen);
    std::sort(out.begin(), out.end(), [](const Listed& a, const Listed& b) { return a.path < b.path; });
    return out;
}

// One stamp for them all (FNV-1a over the paths and their stamps).
std::string stampOf(const std::vector<Listed>& files) {
    std::uint64_t hash = 1469598103934665603ULL;
    auto mix = [&](const std::string& s) {
        for (unsigned char c : s) {
            hash ^= c;
            hash *= 1099511628211ULL;
        }
        hash ^= 0xff;
        hash *= 1099511628211ULL;
    };
    for (const Listed& f : files) {
        mix(f.path);
        mix(f.stamp);
    }
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(hash));
    return b;
}

// What the page waits on: the files' stamp, the layout's in it (a live run
// has no files: "live", or the layout's alone).
std::string stampNow(const Subject& subject) {
    std::vector<Listed> files;
    if (subject.live.empty()) files = listFiles(subject);
    if (!subject.layout.empty()) {
        std::set<std::string> seen;
        if (!listOne(subject.layout, files, seen)) files.push_back({subject.layout.generic_string(), 0, "gone"});
    } else if (!subject.live.empty()) {
        return "live";
    }
    return stampOf(files);
}

// The layout as the page takes it, or why it cannot be read: a figure's
// spec, an object with its axes.
void putLayout(const Subject& subject, Json& j) {
    if (subject.layout.empty()) return;
    try {
        Json spec = Json::parseObject(readFile(subject.layout));
        const Json* axes = spec.getValue("axes");
        if (axes == nullptr || !axes->isArray()) throw std::runtime_error("it has no \"axes\"");
        j.put("layout", spec);
    } catch (const std::exception& ex) {
        j.put("layout_error", subject.layout.filename().string() + ": " + ex.what());
    }
}

Json manifest(const Subject& subject) {
    const std::vector<Listed> files = listFiles(subject);
    Json j = cli::ok();
    putLayout(subject, j);
#ifdef _WIN32
    j.put("paths", "windows");   // the records' own names (C:\\data\\fault.cfg): the page takes them as this computer does
#endif
    if (!subject.live.empty()) {
        // a live run: no file to hand out, the frames come by /api/live/stream
        j.put("mode", "live");
        j.put("root", std::string());
        j.put("title", subject.live_name);
        Json l = Json::object();
        l.put("name", subject.live_name);
        l.put("path", subject.live);
        if (subject.bus) l.put("bus", true);
        j.put("live", l);
        j.put("show", Json::array());
        j.put("open", Json::array());
        j.put("files", Json::array());
        j.put("stamp", stampNow(subject));
        return j;
    }
    j.put("mode", subject.files ? "files" : "project");
    j.put("root", subject.files ? std::string() : subject.root.generic_string());
    j.put("title", subject.files ? (subject.open.empty() ? std::string() : fs::path(subject.open.front().path).filename().string())
                                 : subject.root.filename().string());
    j.put("show", toArray(subject.show));
    Json open = Json::array();
    for (const Opened& o : subject.open) {
        Json e = Json::object();
        e.put("path", fs::path(o.path).generic_string());
        e.put("as", o.as);
        open.push(e);
    }
    j.put("open", open);
    Json arr = Json::array();
    for (const Listed& f : files) {
        Json e = Json::object();
        e.put("path", f.path);
        e.put("size", static_cast<double>(f.size));
        e.put("stamp", f.stamp);
        arr.push(e);
    }
    j.put("files", arr);
    j.put("stamp", stampNow(subject));
    return j;
}

// ---- HTTP, as little of it as a page on this computer needs

std::string urlDecode(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out += ' ';
        } else if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
                   std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::map<std::string, std::string> queryOf(const std::string& query) {
    std::map<std::string, std::string> out;
    std::size_t at = 0;
    while (at < query.size()) {
        std::size_t amp = query.find('&', at);
        if (amp == std::string::npos) amp = query.size();
        const std::string pair = query.substr(at, amp - at);
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos) out[urlDecode(pair.substr(0, eq))] = urlDecode(pair.substr(eq + 1));
        else if (!pair.empty()) out[urlDecode(pair)] = "";
        at = amp + 1;
    }
    return out;
}

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   // (Windows has no SIGPIPE; macOS: SO_NOSIGPIPE, on each socket)
#endif

bool sendAll(Socket fd, const char* data, std::size_t n) {
    while (n > 0) {
        const int part = static_cast<int>(std::min<std::size_t>(n, 1 << 20));
        const auto w = ::send(fd, data, part, MSG_NOSIGNAL);
        if (w <= 0) return false;
        data += w;
        n -= static_cast<std::size_t>(w);
    }
    return true;
}

bool sendHead(Socket fd, int code, const char* what, const char* type, std::uintmax_t length) {
    std::ostringstream head;
    head << "HTTP/1.1 " << code << ' ' << what << "\r\n"
         << "Content-Type: " << type << "\r\n"
         << "Content-Length: " << length << "\r\n"
         << "Cache-Control: no-store\r\n"
         << "X-Content-Type-Options: nosniff\r\n"
         << "Referrer-Policy: no-referrer\r\n"
         << "Connection: close\r\n\r\n";
    const std::string s = head.str();
    return sendAll(fd, s.data(), s.size());
}

void answer(Socket fd, int code, const char* what, const char* type, const std::string& body) {
    if (sendHead(fd, code, what, type, body.size())) sendAll(fd, body.data(), body.size());
}

// ---- a live run (LiveSource.hpp): what it is, and its frames as they come
// (a ring is POSIX shared memory: not on Windows)
#ifndef _WIN32
using live::hex64;

Json liveInfo(const live::Ring& ring) {
    const live::RingHeader& h = ring.header();
    Json j = cli::ok();
    j.put("name", std::string(h.name, strnlen(h.name, sizeof h.name)));
    j.put("path", ring.path());
    j.put("dt", h.dt);
    j.put("frequency", h.frequency);
    j.put("epoch_ms", static_cast<double>(h.epoch_ns / 1000000));
    j.put("run", hex64(h.run));
    j.put("state", ring.state() == live::kRingEnded ? "ended" : "running");
    j.put("head", static_cast<double>(ring.head()));
    j.put("capacity", static_cast<double>(ring.capacity()));
    j.put("status_words", static_cast<double>(ring.statusWords()));
    Json channels = Json::array();
    for (std::uint32_t c = 0; c < ring.channels(); ++c) {
        const live::RingChannel& ch = ring.channel(c);
        Json e = Json::object();
        e.put("label", std::string(ch.label, strnlen(ch.label, sizeof ch.label)));
        e.put("unit", std::string(ch.unit, strnlen(ch.unit, sizeof ch.unit)));
        e.put("kind", static_cast<double>(ch.kind));
        if (ch.group[0] != '\0') {
            e.put("group", std::string(ch.group, strnlen(ch.group, sizeof ch.group)));
            e.put("member", std::string(ch.member, strnlen(ch.member, sizeof ch.member)));
            e.put("set", std::string(ch.set, strnlen(ch.set, sizeof ch.set)));
        }
        channels.push(e);
    }
    j.put("channels", channels);
    // the pages of the case (`record NAME { }`), as a CTP store gives them
    std::vector<std::pair<std::string, Json>> pages;
    std::istringstream about(ring.about());
    for (std::string line; std::getline(about, line);) {
        const std::size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
        if (b == std::string::npos || line.compare(0, a, "page") != 0) continue;
        const std::string name = line.substr(a + 1, b - a - 1);
        if (pages.empty() || pages.back().first != name) pages.emplace_back(name, Json::array());
        pages.back().second.push(Json(line.substr(b + 1)));
    }
    if (!pages.empty()) {
        Json list = Json::array();
        for (const auto& [name, show] : pages) {
            Json p = Json::object();
            p.put("name", name);
            p.put("show", show);
            list.push(p);
        }
        j.put("pages", list);
    }
    return j;
}

// The ring of a real-time program, as a run to serve
class RingRun : public live::Run {
public:
    explicit RingRun(const std::string& path) : ring_(path) {}
    Json info() const override { return liveInfo(ring_); }
    double dt() const override { return ring_.header().dt; }
    std::uint64_t id() const override { return ring_.header().run; }
    std::uint32_t state() const override { return ring_.state(); }
    std::uint64_t head() const override { return ring_.head(); }
    std::uint64_t capacity() const override { return ring_.capacity(); }
    std::uint32_t channels() const override { return ring_.channels(); }
    std::uint32_t statusWords() const override { return ring_.statusWords(); }
    std::uint64_t copy(std::uint64_t first, std::uint64_t count, unsigned char* out) const override { return ring_.copy(first, count, out); }
    bool current() const override { return ring_.current(); }

private:
    live::Ring ring_;
};
#endif  // _WIN32

// The frames, for as long as the page listens: blocks of
//     u32 "OHB1"  u32 count  u64 first  u64 run  u32 state  u32 channels
//     u32 status_words  u32 stamp      (40 bytes, little-endian)
// (stamp: of the run's binaries by change; when it moves, /api/live/events has news)
//     count rows: f64 value[channels], u64 status[status_words]
// about fifty a second while frames come, one with no rows each second
// while none does. `first` not following the block before, or another
// `run`: frames were skipped (the page asked too late, or the program
// started again).
void liveStream(const live::Open& open, Socket fd, double back) {
    std::unique_ptr<live::Run> ring;
    try {
        ring = open();
    } catch (const std::exception& ex) {
        return answer(fd, 404, "Not Found", "text/plain", std::string(ex.what()) + "\n");
    }
    static const char head[] = "HTTP/1.1 200 OK\r\n"
                               "Content-Type: application/octet-stream\r\n"
                               "Cache-Control: no-store\r\n"
                               "X-Content-Type-Options: nosniff\r\n"
                               "Connection: close\r\n\r\n";
    if (!sendAll(fd, head, sizeof head - 1)) return;

    const std::uint64_t most = 1u << 15;   // frames in a block
    std::vector<unsigned char> block;
    auto start = [&](const live::Run& r) {
        // from that long before now, as far back as the ring safely holds
        const std::uint64_t h = r.head();
        const std::uint64_t keep = r.capacity() - r.capacity() / 8;
        std::uint64_t want = back > 0 ? static_cast<std::uint64_t>(back / r.dt()) : 0;
        if (want > keep) want = keep;
        return h > want ? h - want : 0;
    };
    std::uint64_t next = start(*ring);
    int quiet = 0;   // looks with nothing new, 20 ms each
    std::uint32_t said = 0;   // the stamp last sent
    for (;;) {
        const std::uint64_t h = ring->head();
        if (h < next) next = h;
        // too far behind: the writer is about to come round
        if (h - next > ring->capacity() - ring->capacity() / 16) next = h - (ring->capacity() - ring->capacity() / 8);
        std::uint64_t count = std::min<std::uint64_t>(h - next, most);
        const std::size_t row = 8u * (static_cast<std::size_t>(ring->channels()) + ring->statusWords());
        block.resize(40 + count * row);
        if (count > 0) {
            count = ring->copy(next, count, block.data() + 40);
            if (count == 0) {
                next = start(*ring);
                continue;
            }
        }
        const std::uint32_t stamp = ring->stamp();
        if (count > 0 || quiet % 50 == 0 || stamp != said) {
            said = stamp;
            const std::uint32_t magic = 0x3142484f, n = static_cast<std::uint32_t>(count), state = ring->state(),
                                nch = ring->channels(), nst = ring->statusWords();
            const std::uint64_t run = ring->id();
            unsigned char* p = block.data();
            std::memcpy(p, &magic, 4);
            std::memcpy(p + 4, &n, 4);
            std::memcpy(p + 8, &next, 8);
            std::memcpy(p + 16, &run, 8);
            std::memcpy(p + 24, &state, 4);
            std::memcpy(p + 28, &nch, 4);
            std::memcpy(p + 32, &nst, 4);
            std::memcpy(p + 36, &stamp, 4);
            if (!sendAll(fd, reinterpret_cast<const char*>(p), 40 + count * row)) return;   // the page went away
        }
        next += count;
        if (count > 0) {
            quiet = 0;
            if (ring->head() - next >= most) continue;   // far behind: no rest
        } else {
            ++quiet;
            // nothing for a while, or the run ended: has the program started again?
            if ((ring->state() == live::kEnded || quiet % 25 == 0) && !ring->current()) {
                try {
                    auto again = open();
                    ring = std::move(again);
                    next = 0;
                    quiet = 0;
                    continue;
                } catch (const std::exception&) {
                    // not there yet, or half made: the next look
                }
            }
        }
        nap(20);
    }
}

struct Server {
    Subject subject;
    live::Open live;   // the run to serve, when one was asked for
    std::string key;
    std::string page;
    int port = 0;
};

void handle(const Server& server, Socket fd) {
    // the request's head
    std::string req;
    char buf[4096];
    while (req.find("\r\n\r\n") == std::string::npos && req.size() < 32768) {
        const auto r = ::recv(fd, buf, sizeof buf, 0);
        if (r <= 0) break;
        req.append(buf, static_cast<std::size_t>(r));
    }
    const std::size_t eol = req.find("\r\n");
    if (eol == std::string::npos || req.find("\r\n\r\n") == std::string::npos) return;
    std::istringstream first(req.substr(0, eol));
    std::string method, target;
    first >> method >> target;
    if (method != "GET") return answer(fd, 405, "Method Not Allowed", "text/plain", "this server only reads\n");

    // only a page asked for by this computer's own address: a name that
    // resolves here (another site's) is not let in
    std::string host;
    {
        std::string lower = req;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::size_t at = lower.find("\r\nhost:");
        if (at != std::string::npos) {
            const std::size_t end = req.find("\r\n", at + 2);
            host = req.substr(at + 7, end - at - 7);
            host.erase(0, host.find_first_not_of(" \t"));
            host.erase(host.find_last_not_of(" \t") + 1);
        }
    }
    const std::string port = ":" + std::to_string(server.port);
    if (host != "127.0.0.1" + port && host != "localhost" + port) return answer(fd, 403, "Forbidden", "text/plain", "not this address\n");

    const std::size_t qm = target.find('?');
    const std::string path = target.substr(0, qm);
    const std::map<std::string, std::string> q = queryOf(qm == std::string::npos ? "" : target.substr(qm + 1));
    auto param = [&](const char* name) {
        const auto it = q.find(name);
        return it == q.end() ? std::string() : it->second;
    };

    if (path == "/" || path == "/index.html") return answer(fd, 200, "OK", "text/html; charset=utf-8", server.page);
    if (path == "/favicon.ico") return answer(fd, 204, "No Content", "text/plain", "");
    if (path.rfind("/api/", 0) != 0) return answer(fd, 404, "Not Found", "text/plain", "nothing here\n");
    if (param("k") != server.key) return answer(fd, 403, "Forbidden", "text/plain", "this address needs the key the command printed\n");

    if (path == "/api/manifest") return answer(fd, 200, "OK", "application/json", manifest(server.subject).dump());

    if (path == "/api/live/info" || path == "/api/live/stream" || path == "/api/live/events") {
        if (!server.live) return answer(fd, 404, "Not Found", "text/plain", "no live run was asked for\n");
        if (path == "/api/live/events") {
            // the run's binaries by change, from the change numbered `from` on
            std::uint64_t from = 0;
            try {
                from = std::stoull(param("from"));
            } catch (const std::exception&) {
                from = 0;
            }
            try {
                return answer(fd, 200, "OK", "application/json", server.live()->events(from).dump());
            } catch (const std::exception& ex) {
                return answer(fd, 200, "OK", "application/json", cli::fail(ex.what(), "view").dump());
            }
        }
        if (path == "/api/live/stream") {
            double back = 0.0;
            try {
                back = std::stod(param("back"));
            } catch (const std::exception&) {
                back = 0.0;
            }
            return liveStream(server.live, fd, back > 0.0 && back < 3600.0 ? back : 0.0);
        }
        try {
            return answer(fd, 200, "OK", "application/json", server.live()->info().dump());
        } catch (const std::exception& ex) {
            // not started yet: the page asks again
            return answer(fd, 200, "OK", "application/json", cli::fail(ex.what(), "view").dump());
        }
    }

    if (path == "/api/wait") {
        const std::string have = param("v");
        std::string now = stampNow(server.subject);
        for (int k = 0; k < 100 && now == have; ++k) {   // up to 25 s, then the page asks again
            nap(250);
            if (hungUp(fd)) return;   // the page went away
            now = stampNow(server.subject);
        }
        Json j = cli::ok();
        j.put("stamp", now);
        return answer(fd, 200, "OK", "application/json", j.dump());
    }

    if (path == "/api/file") {
        // only what the manifest lists
        const std::string want = param("path");
        const std::vector<Listed> files = listFiles(server.subject);
        const auto it = std::find_if(files.begin(), files.end(), [&](const Listed& f) { return f.path == want; });
        if (it == files.end()) return answer(fd, 404, "Not Found", "text/plain", "not a file of the project\n");
        std::ifstream in(want, std::ios::binary);
        if (!in) return answer(fd, 404, "Not Found", "text/plain", "cannot be read\n");
        in.seekg(0, std::ios::end);
        const std::uintmax_t size = static_cast<std::uintmax_t>(in.tellg());
        in.seekg(0);
        if (!sendHead(fd, 200, "OK", "application/octet-stream", size)) return;
        std::vector<char> chunk(1 << 16);
        std::uintmax_t left = size;
        while (left > 0) {
            in.read(chunk.data(), static_cast<std::streamsize>(std::min<std::uintmax_t>(chunk.size(), left)));
            const std::streamsize got = in.gcount();
            if (got <= 0 || !sendAll(fd, chunk.data(), static_cast<std::size_t>(got))) return;
            left -= static_cast<std::uintmax_t>(got);
        }
        return;
    }
    answer(fd, 404, "Not Found", "text/plain", "nothing here\n");
}

bool isRecordFile(const std::string& token) {
    std::string ext = fs::path(token).extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext != ".cfg" && ext != ".cff" && ext != ".pl4" && ext != ".cev") return false;
    std::error_code ec;
    return fs::is_regular_file(token, ec);
}

}  // namespace

int view(const Args& args) {
    const bool json = args.json();
    try {
        const std::vector<std::string> names = args.positionals({"--port", "--page", "--live", "--bus", "--sv", "--spec"});
        Server server;
        Subject& subject = server.subject;

        // ---- --spec FILE.json: the page laid out as that figure
        if (args.has("--spec")) {
            const std::string spec = args.value("--spec", "");
            if (spec.empty() || spec.rfind("--", 0) == 0) throw std::runtime_error("--spec takes a figure's spec (FILE.json)");
            subject.layout = fs::absolute(spec).lexically_normal();
            Json checked = cli::ok();
            putLayout(subject, checked);
            if (const std::string why = checked.getString("layout_error", ""); !why.empty()) throw std::runtime_error("--spec " + why);
        }

        // ---- a live run: the ring of a real-time program (OpenHIL), by its name or its path
        if (args.has("--live")) {
#ifdef _WIN32
            throw std::runtime_error("--live: a live run is not available on Windows");
#else
            subject.live_name = args.value("--live", "");
            if (subject.live_name.empty() || subject.live_name.rfind("--", 0) == 0)
                throw std::runtime_error("--live takes the run's name (openhil.NAME in /dev/shm) or its ring's path");
            if (!names.empty()) throw std::runtime_error("view shows records or a live run, not the two together");
            subject.live = live::ringPath(subject.live_name);
            server.live = [path = subject.live]() -> std::unique_ptr<live::Run> { return std::make_unique<RingRun>(path); };
#endif
        }

        // ---- a process bus: the Sampled Values in a capture that grows, or in the standard input (LiveBus.hpp)
        if (args.has("--bus")) {
            subject.live_name = args.value("--bus", "");
            if (subject.live_name.empty() || (subject.live_name != "-" && subject.live_name.rfind("-", 0) == 0))
                throw std::runtime_error("--bus takes a capture that grows (FILE.pcap, FILE.pcapng), - for the standard input "
                                         "(tcpdump -i IFACE -U -w - 'ether proto 0x88ba' | comtrader view --bus -), or on Linux an interface (eth0)");
            if (args.has("--live")) throw std::runtime_error("view follows a run (--live) or a bus (--bus), not the two together");
            if (!names.empty()) throw std::runtime_error("view shows records or a bus, not the two together");
            subject.bus = true;
            const std::string& what = subject.live_name;
            if (what == "-" || live::Bus::isInterface(what)) {
                subject.live = what;
            } else {
                // a capture, there or to come; but a bare name that is no file and no interface is a mistake, not a file awaited
                std::string ext = fs::path(what).extension().string();
                for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                std::error_code ec;
                const std::string here = live::Bus::interfaces();
                if (!here.empty() && !fs::exists(what, ec) && what.find('/') == std::string::npos && ext != ".pcap" && ext != ".pcapng" && ext != ".cap")
                    throw std::runtime_error("--bus " + what + ": no interface of that name here (there are: " + here +
                                             "), and no capture (one that is to come: FILE.pcap or FILE.pcapng)");
                subject.live = fs::absolute(what).lexically_normal().string();
            }
            if (args.has("--sv") && args.value("--sv", "").empty()) throw std::runtime_error("--sv takes the svID of the stream to follow");
        } else if (args.has("--sv")) {
            throw std::runtime_error("--sv says which stream of a bus to follow: it goes with --bus");
        }

        // ---- what to show: files, or the project's records
        std::set<std::string> used;
        for (const std::string& token : names) {
            if (!isRecordFile(token)) continue;
            subject.files = true;
            const std::string file = fs::absolute(token).lexically_normal().string();
            std::string ext = fs::path(file).extension().string();
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".cfg") {
                const RecordPaths paths = ComtradeReader::resolve(file);
                subject.sources.push_back(paths.cfg);
                subject.sources.push_back(paths.dat);
            } else {
                subject.sources.push_back(file);
            }
            std::string alias = plainAlias(fs::path(file).stem().string());
            for (int k = 2; used.count(alias) != 0; ++k) alias = plainAlias(fs::path(file).stem().string()) + "_" + std::to_string(k);
            used.insert(alias);
            subject.open.push_back({file, alias});
        }
        std::size_t nrecords = 0;
        std::string live_said;
        if (subject.bus) {
            // (said once it is listened to, below)
        } else if (!subject.live.empty()) {
#ifndef _WIN32
            try {
                const live::Ring ring(subject.live);
                const live::RingHeader& h = ring.header();
                std::ostringstream o;
                o << std::string(h.name, strnlen(h.name, sizeof h.name)) << ", " << ring.channels() << " channels, "
                  << 1.0 / h.dt << " frames a second" << (ring.state() == live::kEnded ? ", ended" : "");
                live_said = o.str();
            } catch (const std::exception& ex) {
                const std::string why = ex.what();
                if (why.rfind("no live run", 0) != 0) throw;
                live_said = "not started yet: the page waits for it";
                if (const std::size_t v = why.find(": the ring there is of version"); v != std::string::npos)
                    live_said += " (" + why.substr(v + 2) + ")";
            }
#endif
        } else if (subject.files) {
            if (subject.open.size() != names.size())
                throw std::runtime_error("view takes records of the project, or records' files, not the two together");
        } else {
            const std::optional<Project> project = Project::discover();
            if (!project)
                throw std::runtime_error("not a comtrader project (run 'comtrader init'), and no record's file given: "
                                         "comtrader view [REC ... | FILE.cfg ...]");
            subject.root = fs::absolute(project->root()).lexically_normal();
            const std::vector<std::string> have = recordNames(*project);
            nrecords = have.size();
            for (const std::string& n : names) {
                if (std::find(have.begin(), have.end(), n) == have.end()) {
                    std::string list;
                    for (const std::string& hname : have) list += (list.empty() ? "" : ", ") + hname;
                    throw std::runtime_error("no record '" + n + "' in the project" + (list.empty() ? "" : " (it has: " + list + ")"));
                }
                subject.show.push_back(n);
            }
        }

        // ---- the page: the one in the binary, or one given (while it is being written)
        std::string page_file = args.value("--page", "");
        if (page_file.empty())
            if (const char* env = std::getenv("COMTRADER_PAGE")) page_file = env;
        if (!page_file.empty()) {
            server.page = readFile(page_file);
        } else {
#ifdef COMTRADER_HAS_PAGE
            server.page.assign(reinterpret_cast<const char*>(kViewerPage), kViewerPage_len);
#else
            throw std::runtime_error("this build holds no page: build it (web/, with Emscripten) and build again, "
                                     "or give it with --page web/dist/comtrader.html");
#endif
        }

        // ---- the key of this run
        {
            std::random_device rd;
            char b[40];
            std::snprintf(b, sizeof b, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
            server.key = b;
        }

        // ---- listen on this computer only
        // --port 0: any free one
        const int want = args.value("--port", "").empty() ? 8765 : std::stoi(args.value("--port", ""));
        if (want < 0 || want > 65535) throw std::runtime_error("--port takes a number from 0 (any free one) to 65535");
#ifdef _WIN32
        {
            WSADATA wsa;
            if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) throw std::runtime_error("cannot start the sockets (Winsock)");
        }
#endif
        const Socket fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd == kNoSocket) throw std::runtime_error("cannot make a socket");
#ifndef _WIN32
        // (on Windows SO_REUSEADDR would let two take the same port)
        const int yes = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(static_cast<std::uint16_t>(want));
        if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
            if (!args.value("--port", "").empty()) {
                closeSocket(fd);
                throw std::runtime_error("port " + std::to_string(want) + " is taken: give another with --port");
            }
            addr.sin_port = 0;   // the usual one is taken: any free one
            if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
                closeSocket(fd);
                throw std::runtime_error("cannot listen on 127.0.0.1");
            }
        }
        socklen_t len = sizeof addr;
        ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
        server.port = ntohs(addr.sin_port);
        if (::listen(fd, 16) != 0) {
            closeSocket(fd);
            throw std::runtime_error("cannot listen on 127.0.0.1");
        }
        const std::string url = "http://127.0.0.1:" + std::to_string(server.port) + "/?k=" + server.key;

        // the bus is listened to from here on (nothing before this could fail and leave it running)
        std::string bus_said;
        if (subject.bus) {
            const std::string sv = args.value("--sv", "");
            bus_said = (subject.live == "-" ? "the capture that comes in" : live::Bus::isInterface(subject.live) ? "the interface, heard" : "the capture, as it grows") +
                       std::string(sv.empty() ? "; the first stream of Sampled Values in it" : "; the stream " + sv);
            auto bus = std::make_shared<live::Bus>(subject.live, sv);
            server.live = [bus] { return bus->open(); };
        }

        if (json) {
            Json j = cli::ok();
            j.put("url", url);
            j.put("port", static_cast<double>(server.port));
            j.put("mode", !subject.live.empty() ? "live" : subject.files ? "files" : "project");
            std::cout << j.dump() << std::endl;
        } else {
            std::cout << "comtrader view: " << url << "\n";
            if (subject.bus)
                std::cout << "  bus: " << (subject.live == "-" ? "the standard input" : subject.live) << " (" << bus_said
                          << "), listened to only\n";
            else if (!subject.live.empty())
                std::cout << "  live: " << subject.live << " (" << live_said << "), read only\n";
            else if (subject.files)
                std::cout << "  " << subject.open.size() << (subject.open.size() == 1 ? " record" : " records") << ", from "
                          << (subject.open.size() == 1 ? "its file" : "their files") << "\n";
            else
                std::cout << "  the project " << subject.root.string() << " (" << nrecords << (nrecords == 1 ? " record" : " records")
                          << "), read only; the page follows its changes\n";
            std::cout << "  from another computer: ssh -L " << server.port << ":127.0.0.1:" << server.port
                      << " THIS_ONE, then that address in its browser\n"
                      << "  Ctrl-C ends it" << std::endl;
        }
        if (!args.has("--no-browser")) {
            // (the address holds digits and letters only)
#if defined(_WIN32)
            const std::string line = "start \"\" \"" + url + "\"";
#elif defined(__APPLE__)
            const std::string line = "open '" + url + "' >/dev/null 2>&1 &";
#else
            const std::string line = "xdg-open '" + url + "' >/dev/null 2>&1 &";
#endif
            const int rc = std::system(line.c_str());
            (void)rc;
        }

        for (;;) {
            const Socket c = ::accept(fd, nullptr, nullptr);
            if (c == kNoSocket) continue;
#ifdef _WIN32
            const DWORD tv = 10000;   // ms
            ::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof tv);
#else
            timeval tv{};
            tv.tv_sec = 10;
            ::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#endif
#ifdef SO_NOSIGPIPE
            const int on = 1;   // (macOS: a page gone away is no SIGPIPE)
            ::setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
            std::thread([&server, c] {
                try {
                    handle(server, c);
                } catch (const std::exception&) {
                    // a request that cannot be answered is dropped
                }
                closeSocket(c);
            }).detach();
        }
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "view"), json);
    }
}

}  // namespace commands
