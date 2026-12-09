#ifndef COMTRADER_APP_FINDINGS_HPP
#define COMTRADER_APP_FINDINGS_HPP

#include <string>

#include "app/Project.hpp"
#include "core/Json.hpp"

namespace findings {

// Append an entry to findings.jsonl at the project root, assigning the next
// "f<N>" id. Returns the assigned id. findings.jsonl is authored content
// (versioned with git), separate from the ephemeral .comtrader/ machinery.
std::string append(const app::Project& project, ctjson::Json entry);

}  // namespace findings

#endif  // COMTRADER_APP_FINDINGS_HPP
