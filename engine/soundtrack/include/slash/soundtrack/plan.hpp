#pragma once

#include "slash/core/json.hpp"

#include <string>
#include <vector>

namespace slash::soundtrack {

struct PlanScene {
    std::string path;
    std::vector<std::string> story_ids;
};

struct Plan {
    json::Array edits;
    std::vector<std::string> unthemed;
};

[[nodiscard]] Plan plan_cues(const json::Object& entries, const std::vector<PlanScene>& scenes,
                             const std::vector<std::string>& states);

}
