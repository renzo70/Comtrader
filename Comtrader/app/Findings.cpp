#include "app/Findings.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace findings {

namespace fs = std::filesystem;
using ctjson::Json;

std::string append(const app::Project& project, Json entry) {
    const fs::path path = project.root() / "findings.jsonl";

    // Next id = line count + 1.
    long count = 0;
    if (fs::exists(path)) {
        std::ifstream in(path);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty()) ++count;
        }
    }
    const std::string id = "f" + std::to_string(count + 1);
    entry.put("id", id);

    std::ofstream out(path, std::ios::app);
    if (!out.is_open()) {
        throw std::runtime_error("cannot append to findings.jsonl");
    }
    out << entry.dump() << '\n';
    return id;
}

}  // namespace findings
