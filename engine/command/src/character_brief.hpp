#pragma once


#include "face_brief.hpp"

#include "slash/core/math.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

struct CharacterWish {
    std::optional<float> height_lean;
    std::optional<float> build_lean;
    std::vector<std::string> garments;
    std::vector<std::optional<Vec4>> garment_colors;
    std::vector<Vec4> colors;
    std::string face_words;
    std::vector<std::string> understood;
    std::vector<std::string> ignored;
    Wish face;
    bool face_understood = false;
};

[[nodiscard]] CharacterWish read_character_brief(std::string_view brief);

}
