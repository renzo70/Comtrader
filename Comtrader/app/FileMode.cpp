#include "app/FileMode.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

#include "app/Commands.hpp"
#include "app/Helpers.hpp"
#include "app/Project.hpp"
#include "io/PowerFactoryReader.hpp"
#include "io/PscadReader.hpp"

#ifdef _WIN32
#include <process.h>
#define COMTRADER_PID _getpid
#else
#include <unistd.h>
#define COMTRADER_PID getpid
#endif

namespace app {

namespace {

namespace fs = std::filesystem;

// the files of the command that runs now, by the alias each was given
std::map<std::string, std::string>& sources() {
    static std::map<std::string, std::string> m;
    return m;
}

bool isRecordFile(const std::string& token) {
    std::string ext = fs::path(token).extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if ((ext == ".inf" || ext == ".out") && io::PscadReader::matches(token)) return true;
    if (ext == ".txt" && io::PowerFactoryReader::matches(token)) return true;
    if (ext != ".cfg" && ext != ".cff" && ext != ".pl4" && ext != ".cev" && ext != ".csv" && ext != ".tsv" && ext != ".mat" &&
        ext != ".pcap" && ext != ".pcapng") return false;
    std::error_code ec;
    return fs::is_regular_file(token, ec);
}

void setEnv(const char* name, const std::string* value) {
#ifdef _WIN32
    _putenv_s(name, value != nullptr ? value->c_str() : "");
#else
    if (value != nullptr) setenv(name, value->c_str(), 1);
    else unsetenv(name);
#endif
}

// The temporary project, and the environment as it was: both put back
// however the command ends.
class TempProject {
public:
    TempProject() {
        if (const char* old = std::getenv("COMTRADER_DIR")) old_ = std::string(old);
        static std::atomic<unsigned> serial{0};
        for (;;) {
            root_ = fs::temp_directory_path() /
                    ("comtrader-" + std::to_string(COMTRADER_PID()) + "-" + std::to_string(serial++));
            std::error_code ec;
            if (fs::create_directory(root_, ec)) break;
            if (ec) throw std::runtime_error("cannot create " + root_.string() + ": " + ec.message());
        }
        const Project p = Project::create(root_);
        const std::string dir = p.dir().string();
        setEnv("COMTRADER_DIR", &dir);
    }
    ~TempProject() {
        setEnv("COMTRADER_DIR", old_ ? &*old_ : nullptr);
        std::error_code ec;
        fs::remove_all(root_, ec);
    }
    TempProject(const TempProject&) = delete;
    TempProject& operator=(const TempProject&) = delete;

private:
    fs::path root_;
    std::optional<std::string> old_;
};

int call(int (*cmd)(const cli::Args&), std::vector<std::string> tokens) {
    tokens.insert(tokens.begin(), "comtrader");
    std::vector<char*> argv;
    for (std::string& s : tokens) argv.push_back(s.data());
    return cmd(cli::Args(static_cast<int>(argv.size()), argv.data()));
}

}  // namespace

int runOnFiles(const std::vector<std::string>& tokens, int (*cmd)(const cli::Args&)) {
    std::vector<std::size_t> at;
    for (std::size_t i = 1; i < tokens.size(); ++i)
        if (isRecordFile(tokens[i])) at.push_back(i);
    if (at.empty()) return -1;

    const TempProject temp;
    struct Forget {
        ~Forget() { sources().clear(); }
    } forget;
    std::vector<std::string> args = tokens;
    std::set<std::string> used;
    for (std::size_t i : at) {
        std::string alias = cmdutil::plainAlias(fs::path(tokens[i]).stem().string());
        for (int k = 2; used.count(alias) != 0; ++k)
            alias = cmdutil::plainAlias(fs::path(tokens[i]).stem().string()) + "_" + std::to_string(k);
        used.insert(alias);
        // the file's own messages only when it cannot be read
        std::ostringstream sink;
        std::streambuf* old = std::cout.rdbuf(sink.rdbuf());
        int rc = 1;
        try {
            rc = call(&commands::open, {"open", fs::absolute(tokens[i]).string(), "--as", alias});
        } catch (...) {
            std::cout.rdbuf(old);
            throw;
        }
        std::cout.rdbuf(old);
        if (rc != 0) {
            std::cout << sink.str();
            return rc;
        }
        // a record of several sampling rates opens as one of each: the
        // command reads the first, and says so
        std::size_t parts = 0;
        for (std::size_t p = 0; (p = sink.str().find("opened ", p)) != std::string::npos; ++p) ++parts;
        if (parts > 1)
            std::cerr << "note: " << tokens[i] << " is sampled at " << parts
                      << " rates; this is the first. In a project, `comtrader open` makes a record of each.\n";
        args[i] = alias;
        sources()[alias] = tokens[i];
    }
    return call(cmd, args);
}

std::string recordArg(const std::string& alias) {
    const auto it = sources().find(alias);
    return it == sources().end() ? alias : it->second;
}

bool onFiles() { return !sources().empty(); }

}  // namespace app
