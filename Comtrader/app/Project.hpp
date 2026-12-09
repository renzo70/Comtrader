#ifndef COMTRADER_APP_PROJECT_HPP
#define COMTRADER_APP_PROJECT_HPP

#include <filesystem>
#include <optional>
#include <string>

#include "core/Json.hpp"

namespace app {

namespace fs = std::filesystem;
using ctjson::Json;

// A Comtrader project: the .comtrader/ directory plus the in-memory session
// model. Loaded on each command, mutated, then persisted atomically. This is
// the git-like spine; there is no long-lived process.
class Project {
public:
    static constexpr const char* kDirName = ".comtrader";
    static constexpr int kSessionVersion = 1;

    // Find an existing project: COMTRADER_DIR env override, else walk up from
    // the current directory. Returns nullopt if none is found.
    static std::optional<Project> discover();

    // Create a new project under `cwd`. Throws if one already exists there.
    static Project create(const fs::path& cwd);

    const fs::path& dir() const { return dir_; }          // the .comtrader/ path
    fs::path signalsDir() const { return dir_ / "signals"; }
    fs::path root() const { return dir_.parent_path(); }  // the project working dir

    Json& session() { return session_; }
    const Json& session() const { return session_; }

    void save() const;                                    // atomic write of session.json
    void appendHistory(const std::string& line) const;    // append a mutating command

    static Json newSession();                             // empty session model

private:
    Project(fs::path dir, Json session)
        : dir_(std::move(dir)), session_(std::move(session)) {}

    static Json loadSession(const fs::path& project_dir);

    fs::path dir_;
    Json session_;
};

}  // namespace app

#endif  // COMTRADER_APP_PROJECT_HPP
