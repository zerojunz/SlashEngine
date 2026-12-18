#pragma once

// The words of a face brief, read as face.generate reads them, so character.generate can read the
// ones its own tables don't know. Built from face.cpp, which holds the word tables.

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

// A brief split into words as face.generate reads it: lowercase letters, digits and hyphens inside
// a word, with "low poly" and "clean shaven" joined. Every reader of a brief splits it this way.
[[nodiscard]] std::vector<std::string> brief_words(std::string_view brief);

// A brief, read as words: traits, modifiers before features, shapes, marks, beards and styles.
// Filler words are in neither list.
[[nodiscard]] Wish read_brief(std::string_view brief);

// Whether a lowercase word names a part of the face ("nose", "lips"), which the words before it
// ("short", "broad", "thin") may be about.
[[nodiscard]] bool is_face_feature_word(std::string_view word);
// Whether a lowercase word says nothing of a face ("a", "with", "in").
[[nodiscard]] bool is_face_filler_word(std::string_view word);
// Whether a lowercase word names a mark ("scar", "mole", "tattoo").
[[nodiscard]] bool is_face_mark_word(std::string_view word);
// Whether a lowercase word is a mark's noun ("scar", "freckles"), not its adjective ("scarred").
[[nodiscard]] bool is_face_mark_noun(std::string_view word);

// The face a wish makes for the file at path, as the fields of a .face.json file without its
// "format" and "name": the first candidate for the wish, drawn from random_seed, in a style, with
// marks and control values that the storyboard's face_rules covering path allow. What the wish
// names (a beard, wrinkles, a style) is written even where it equals a .face.json default, so the
// fields can go over a face that set them otherwise.
[[nodiscard]] Result<json::Value> wish_face_json(Session& session, const Wish& wish,
                                                 std::string_view path, std::uint64_t random_seed);

// A list of words as a JSON array of strings.
[[nodiscard]] json::Array text_list(const std::vector<std::string>& items);

} // namespace slash::command
