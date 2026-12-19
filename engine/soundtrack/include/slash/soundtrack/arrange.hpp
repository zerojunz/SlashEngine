#pragma once

#include "slash/core/json.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::soundtrack {

inline constexpr std::string_view kSoundtrackPath = "music/soundtrack.audio.json";

struct ArrangeOptions {
    std::string out{kSoundtrackPath};
    std::vector<std::string> cues{}; // NOLINT(readability-redundant-member-init)
    std::string initial{};           // NOLINT(readability-redundant-member-init)
};

struct ArrangeProblem {
    std::string cue;
    std::string message;
    bool missing = false;
};

struct Arranged {
    json::Value music;
    std::vector<std::pair<std::string, json::Value>> files;
    json::Array clips;
    std::vector<ArrangeProblem> problems;
};

[[nodiscard]] Arranged arrange(const json::Object& entries, const ArrangeOptions& options,
                               const std::function<bool(std::string_view path)>& exists);

}
