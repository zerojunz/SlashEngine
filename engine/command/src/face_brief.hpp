#pragma once


#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

struct Wish {
    std::map<std::string, float, std::less<>> controls;
    std::optional<float> wrinkles;
    std::optional<float> blotches;
    std::optional<std::string> beard;
    std::optional<std::string> brows;
    std::optional<std::string> style;
    std::vector<std::string> marks;
    std::optional<float> asymmetry;
    std::vector<std::string> understood;
    std::vector<std::string> ignored;

    void lean(std::string_view control, float value) {
        auto [it, added] = controls.emplace(std::string(control), value);
        if (!added) {
            it->second = std::clamp(it->second + value, -1.0F, 1.0F);
        }
    }
};

[[nodiscard]] std::vector<std::string> brief_words(std::string_view brief);

[[nodiscard]] Wish read_brief(std::string_view brief);

[[nodiscard]] bool is_face_feature_word(std::string_view word);
[[nodiscard]] bool is_face_filler_word(std::string_view word);
[[nodiscard]] bool is_face_mark_noun(std::string_view word);

[[nodiscard]] Result<json::Value> wish_face_json(Session& session, const Wish& wish,
                                                 std::string_view path, std::uint64_t random_seed);

[[nodiscard]] json::Array text_list(const std::vector<std::string>& items);

}
