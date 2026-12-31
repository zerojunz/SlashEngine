#pragma once

#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <algorithm>
#include <array>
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

struct StandardSliderLean {
    std::string_view phrase;
    std::string_view slider;
    float sigmas;
};

inline constexpr std::array<StandardSliderLean, 34> kStandardBriefTable{{
    {"hooked", "dorsum_hump", 2.0F},
    {"aquiline", "dorsum_hump", 1.8F},
    {"aquiline", "nose_bridge_height", 1.2F},
    {"roman", "dorsum_hump", 1.5F},
    {"roman", "nose_bridge_height", 1.5F},
    {"full lips", "upper_lip_fullness", 1.5F},
    {"full lips", "lower_lip_fullness", 1.5F},
    {"plump lips", "upper_lip_fullness", 1.5F},
    {"plump lips", "lower_lip_fullness", 1.5F},
    {"thin lips", "upper_lip_fullness", -1.5F},
    {"thin lips", "lower_lip_fullness", -1.5F},
    {"button", "tip_rotation", 1.5F},
    {"button", "nose_length", -1.0F},
    {"upturned", "tip_rotation", 1.5F},
    {"snub", "tip_rotation", 1.5F},
    {"snub", "nose_length", -1.0F},
    {"bulbous", "tip_bulb", 1.5F},
    {"bulbous", "tip_width", 1.2F},
    {"hooded", "lid_hood_l", 1.5F},
    {"hooded", "lid_hood_r", 1.5F},
    {"deep-set", "eye_depth_l", -1.5F},
    {"deep-set", "eye_depth_r", -1.5F},
    {"wide-set", "eye_spacing", 1.5F},
    {"close-set", "eye_spacing", -1.5F},
    {"cleft", "chin_cleft", 1.8F},
    {"high-cheekboned", "cheekbone_height_l", 1.5F},
    {"high-cheekboned", "cheekbone_height_r", 1.5F},
    {"square-jawed", "jaw_width", 1.5F},
    {"square-jawed", "jaw_angle_l", 1.5F},
    {"square-jawed", "jaw_angle_r", 1.5F},
    {"hollow cheeks", "cheek_hollow_l", 1.5F},
    {"hollow cheeks", "cheek_hollow_r", 1.5F},
    {"high forehead", "forehead_height", 1.5F},
    {"heavy brow", "brow_ridge_projection", 1.5F},
}};

[[nodiscard]] std::map<std::string, float, std::less<>>
standard_brief_sigmas(std::string_view brief, const Wish& wish);

[[nodiscard]] std::vector<std::string> brief_words(std::string_view brief);

[[nodiscard]] Wish read_brief(std::string_view brief);

[[nodiscard]] bool is_face_feature_word(std::string_view word);
[[nodiscard]] bool is_face_filler_word(std::string_view word);
[[nodiscard]] bool is_face_mark_noun(std::string_view word);

[[nodiscard]] Result<json::Value> wish_face_json(Session& session, const Wish& wish,
                                                 std::string_view path, std::uint64_t random_seed);

[[nodiscard]] json::Array text_list(const std::vector<std::string>& items);

}
