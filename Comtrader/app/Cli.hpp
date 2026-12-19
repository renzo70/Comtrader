#ifndef COMTRADER_APP_CLI_HPP
#define COMTRADER_APP_CLI_HPP

#include <iostream>
#include <ostream>
#include <set>
#include <string>
#include <vector>

#include "core/Json.hpp"

namespace cli {

using ctjson::Json;

// Thin wrapper over argv (program name excluded). Flags may appear anywhere.
class Args {
public:
    Args(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            tokens_.emplace_back(argv[i]);
        }
    }

    const std::string& command() const {
        static const std::string empty;
        return tokens_.empty() ? empty : tokens_.front();
    }

    bool has(const std::string& flag) const {
        for (const auto& token : tokens_) {
            if (token == flag) {
                return true;
            }
        }
        return false;
    }

    // Value following `flag`, or `fallback` if absent.
    std::string value(const std::string& flag, const std::string& fallback = "") const {
        for (std::size_t i = 0; i + 1 < tokens_.size(); ++i) {
            if (tokens_[i] == flag) {
                return tokens_[i + 1];
            }
        }
        return fallback;
    }

    // Every value given to `flag`, in order (a flag that may be repeated).
    std::vector<std::string> values(const std::string& flag) const {
        std::vector<std::string> result;
        for (std::size_t i = 0; i + 1 < tokens_.size(); ++i)
            if (tokens_[i] == flag) result.push_back(tokens_[++i]);
        return result;
    }

    // Positional arguments, excluding the leading command. Flags are skipped;
    // for flags listed in `value_flags`, the following token (its value) is
    // skipped too, so it is not mistaken for a positional.
    std::vector<std::string> positionals(const std::set<std::string>& value_flags = {}) const {
        std::vector<std::string> result;
        for (std::size_t i = 1; i < tokens_.size(); ++i) {
            const std::string& token = tokens_[i];
            if (!token.empty() && token.front() == '-') {
                if (value_flags.count(token) != 0) {
                    ++i;  // consume this flag's value
                }
                continue;
            }
            result.push_back(token);
        }
        return result;
    }

    bool json() const { return has("--json"); }

private:
    std::vector<std::string> tokens_;
};

inline Json ok() {
    Json response = Json::object();
    response.put("ok", true);
    return response;
}

inline Json fail(const std::string& error, const std::string& cmd = "") {
    Json response = Json::object();
    response.put("ok", false);
    response.put("error", error);
    if (!cmd.empty()) {
        response.put("cmd", cmd);
    }
    return response;
}

// Emit a response honoring the --json convention and return the process exit code.
// In JSON mode the object goes to stdout; in text mode only errors are surfaced
// (to stderr). Rich text rendering is the command's responsibility.
inline int emit(const Json& response, bool json_mode,
                std::ostream& out = std::cout, std::ostream& err = std::cerr) {
    const bool good = response.getBool("ok", false);
    if (json_mode) {
        out << response.dump() << '\n';
    } else if (!good) {
        err << "error: " << response.getString("error", "command failed") << '\n';
    }
    return good ? 0 : 2;
}

}  // namespace cli

#endif  // COMTRADER_APP_CLI_HPP
