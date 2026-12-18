#pragma once

// The words of a character brief: what character.generate leans a candidate toward (height,
// build, garments and their colors), with every other word left for face.generate's reader.

#include "slash/core/math.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command {

struct CharacterWish {
    // 0 to 1 within the height range the rules allow and the build range candidates are drawn
    // from; the later of two words for one trait wins.
    std::optional<float> height_lean;
    std::optional<float> build_lean;
    // The garment kinds the brief names, each once, in the order named, and the color a color word
    // right before one gave it.
    std::vector<std::string> garments;
    std::vector<std::optional<Vec4>> garment_colors;
    // The color words no garment took, in the order named: they color the other garments.
    std::vector<Vec4> colors;
    // The words no table here knows, for face.generate's reader.
    std::string face_words;
    // Every word either reader understood, once each, and every word both ignore, in the brief's
    // order. Filler words are in neither.
    std::vector<std::string> understood;
    std::vector<std::string> ignored;
    // What face.generate's reader made of face_words.
    bool face_understood = false;
};

// Reads a brief: "a tall, stern old soldier with a scar, in a red coat and boots".
[[nodiscard]] CharacterWish read_character_brief(std::string_view brief);

// A recipe's main colors, largest share of its model's area first (what character.check
// compares): those covering a twentieth of it or more, at most six.
[[nodiscard]] Result<std::vector<std::pair<Vec4, float>>>
main_colors(const world::CharacterRecipe& recipe, const scene3d::ModelReader& read);

} // namespace slash::command
