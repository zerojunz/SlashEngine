#pragma once

// The words of a face brief, read as face.generate reads them, so character.generate can read the
// ones its own tables don't know. Built from face.cpp, which holds the word tables.

#include "slash/core/json.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

// What a brief asks of a face: control values it leans toward (those it names fixed more
// tightly), and the rest of the face.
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

// A brief, read as words: traits, modifiers before features, shapes, marks, beards and styles.
// Filler words are in neither list.
[[nodiscard]] Wish read_brief(std::string_view brief);

// Whether a lowercase word names a part of the face ("nose", "lips"), which the words before it
// ("short", "broad", "thin") may be about.
[[nodiscard]] bool is_face_feature_word(std::string_view word);
// Whether a lowercase word says nothing of a face ("a", "with", "in").
[[nodiscard]] bool is_face_filler_word(std::string_view word);

// The face a wish makes, as the fields of a .face.json file without its "format" and "name": the
// first candidate for the wish, with no rules or other faces to keep apart from, drawn from seed.
[[nodiscard]] json::Value face_json(const Wish& wish, std::uint64_t seed);

} // namespace slash::command
