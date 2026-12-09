#include "app/Project.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace app {

namespace {

std::string readFile(const fs::path& path) {
    std::ifstream input(path);
    if (!input.is_open()) {
        throw std::runtime_error("cannot open " + path.string());
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

void writeFileAtomic(const fs::path& path, const std::string& contents) {
    const fs::path tmp = path.string() + ".tmp";
    {
        std::ofstream output(tmp, std::ios::trunc);
        if (!output.is_open()) {
            throw std::runtime_error("cannot write " + tmp.string());
        }
        output << contents;
        output.flush();
        if (!output) {
            throw std::runtime_error("write failed: " + tmp.string());
        }
    }
    fs::rename(tmp, path);  // atomic replace on the same filesystem
}

}  // namespace

Json Project::newSession() {
    Json selection = Json::object();
    selection.put("channels", Json::array());
    selection.put("digital", Json::array());
    selection.put("derived", Json::array());
    selection.put("window", Json::array());  // empty => full record

    Json alignment = Json::object();
    alignment.put("mode", "none");
    alignment.put("offsets", Json::object());

    Json session = Json::object();
    session.put("format", "comtrader-session");
    session.put("version", kSessionVersion);
    session.put("records", Json::object());
    session.put("active", "");
    session.put("alignment", alignment);
    session.put("selection", selection);
    return session;
}

Json Project::loadSession(const fs::path& project_dir) {
    const fs::path path = project_dir / "session.json";
    if (!fs::exists(path)) {
        throw std::runtime_error("corrupt project: missing " + path.string());
    }
    return Json::parseObject(readFile(path));
}

std::optional<Project> Project::discover() {
    if (const char* env = std::getenv("COMTRADER_DIR")) {
        const fs::path dir(env);
        if (fs::is_directory(dir)) {
            return Project(dir, loadSession(dir));
        }
        throw std::runtime_error("COMTRADER_DIR is not a directory: " + dir.string());
    }

    fs::path cwd = fs::current_path();
    while (true) {
        const fs::path candidate = cwd / kDirName;
        if (fs::is_directory(candidate)) {
            return Project(candidate, loadSession(candidate));
        }
        if (cwd == cwd.root_path() || !cwd.has_parent_path()) {
            break;
        }
        cwd = cwd.parent_path();
    }
    return std::nullopt;
}

Project Project::create(const fs::path& cwd) {
    const fs::path dir = cwd / kDirName;
    if (fs::exists(dir)) {
        throw std::runtime_error("already a comtrader project: " + dir.string());
    }
    fs::create_directories(dir / "signals");

    Project project(dir, newSession());
    project.save();
    // Start an empty history so later commands can append.
    std::ofstream(dir / "history", std::ios::app).close();
    return project;
}

void Project::save() const {
    writeFileAtomic(dir_ / "session.json", session_.dump());
}

void Project::appendHistory(const std::string& line) const {
    std::ofstream history(dir_ / "history", std::ios::app);
    if (!history.is_open()) {
        throw std::runtime_error("cannot append to history");
    }
    history << line << '\n';
}

}  // namespace app
