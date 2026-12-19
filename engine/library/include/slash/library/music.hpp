#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/library/library.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::library {

struct Key {
    int tonic = 0;
    bool minor = false;
};

[[nodiscard]] std::optional<Key> parse_key(std::string_view text);
[[nodiscard]] std::string key_name(Key key);

[[nodiscard]] json::Value bpm_json(double bpm);

struct MusicFacts {
    double bpm = 0.0;
    int beat_count = 0;
    int bar_beats = 0;
    std::string key{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] Result<std::vector<std::string>> describe_music(std::string_view data,
                                                              std::string_view path,
                                                              const MusicFacts& given, bool trusted,
                                                              Record& record);

}
