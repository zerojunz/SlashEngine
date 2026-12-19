#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Props are made from kinds: a kind is a model recipe (recipe.hpp) with a "prop" block that says
// what a crate, a chair or a lamp post may vary by and which words of a brief move it. Reading a
// brief ("a tall weathered oak crate with iron bands") gives a PropWish, and make_prop_recipe
// turns a kind, a wish and a seed into a recipe that builds as any other, so the same three always
// make the same file.
//
// The prop block of a kind:
//   group    containers, furniture, fixtures, nature, or "project" for a kind an agent saved.
//   primary  the slot a material or color word with no slot after it applies to.
//   ranges   parameters a brief and the seed may move, each [low, high].
//   slots    the recipe's materials a brief may change, each with the material word it starts as.
//   extras   parts a word's "add" puts in.
//   words    phrases a brief may use: "lean" puts parameters at a fraction of their range, "add"
//            copies parts from extras, "remove" drops top-level parts, "count" sets a parameter
//            from the number written before the word ("three shelves", "3 shelves").
// A kind has at least one top-level part named "...-convcolonly", which is its collision
// (apply_import_hints in model.hpp), and checks.max_triangles. A word that adds or removes parts
// also swaps the collision for one that fits what is drawn. The points belong to the kind's whole
// shape: a word that removes parts doesn't move them, so "top" of a chest with no lid is where the
// lid's top would be.
namespace slash::scene3d {

// A prop kind: its name ("crate", "lamp_post"), its group and the recipe as written, prop block
// included.
struct PropKind {
    std::string name;
    std::string group;
    json::Value recipe;
};

// The 16 kinds the engine ships: containers (crate, barrel, chest, sack, pot), furniture (table,
// chair, stool, shelf, bed), fixtures (lamp_post, lantern, sign, fence_segment) and nature (rock,
// stump).
[[nodiscard]] std::span<const PropKind> builtin_prop_kinds();

// A kind from a recipe, after checking its prop block: a group, slots that name the recipe's
// materials, ranges that hold their parameter's value, words whose parts, parameters and leans
// exist, a collision part and checks.max_triangles. Errors say what is wrong at its JSON Pointer
// ("/prop/words/no lid/remove/0: the recipe has no top-level part "lid"").
[[nodiscard]] Result<PropKind> parse_prop_kind(std::string name, const json::Value& recipe);

// What a brief asks for.
struct PropWish {
    // Parameters to put at this fraction of their range.
    std::map<std::string, float> leans{}; // NOLINT(readability-redundant-member-init)
    // Parameters to set to a whole number.
    std::map<std::string, float> counts{}; // NOLINT(readability-redundant-member-init)
    // Extras to add and top-level parts to remove, in brief order, each once.
    std::vector<std::string> add{};    // NOLINT(readability-redundant-member-init)
    std::vector<std::string> remove{}; // NOLINT(readability-redundant-member-init)
    // A slot's material word: "oak", "iron", or a color word such as "red" (painted in it).
    std::map<std::string, std::string>
        slot_materials{}; // NOLINT(readability-redundant-member-init)
    // The last condition word read, an age word or a weather word.
    std::optional<std::string> condition;
    // Age words: new 0, worn 0.4, weathered 0.6, old 0.7, ancient 0.9. Unset when none was read.
    std::optional<float> age;
    // Weather words (rusty, mossy, dusty), in the order read, each once.
    std::vector<std::string> weather{}; // NOLINT(readability-redundant-member-init)
    // The phrases it matched, as the tables write them ("weathered", "iron bands", "three
    // shelves"), each once in the order the brief first uses them; and the words it did not know,
    // each once in the order read. Stop words, the kind's own name and punctuation are neither.
    std::vector<std::string> understood{}; // NOLINT(readability-redundant-member-init)
    std::vector<std::string> ignored{};    // NOLINT(readability-redundant-member-init)
};

// Reads a brief for a kind. Words and punctuation are read in lowercase. The kind's own phrases
// come first, longest first, then the shared tables of sizes (tall, short, squat, wide, narrow,
// long, small, large, round), materials (wood, oak, pine, iron, brass, stone, marble, cloth,
// wicker, painted), colors (red, orange, yellow, green, blue, purple, white, black, grey, gray,
// brown) and conditions (new, worn, weathered, old, ancient, rusty, mossy, dusty). A material or
// color word applies to the slot named right after it ("iron trim"), else to the kind's primary
// slot. When two words set the same thing the later one wins and both count as understood.
// Never fails: a brief with nothing in it, or nothing known, gives an empty wish.
[[nodiscard]] PropWish read_prop_brief(std::string_view brief, const PropKind& kind);

// The recipe a kind makes for a wish and a seed: parameters with a lean at that fraction of their
// range, counts as written, the others drawn in their range (all of them, in name order, so a
// lean never moves another parameter's draw) from splitmix64 seeded with the hash of the kind's
// name xor seed * 0x9e3779b97f4a7c15, rounded to 0.001; then the wish's extras added and parts
// removed (and points that name a removed part). A parameter is drawn as a whole number only when
// its value and both ends of its range are whole numbers (counts are rounded, then held in the
// range). The "prop" block becomes {kind, seed}; JSON holds numbers as doubles, so a seed above
// INT64_MAX is not recorded exactly (seeds that come through JSON params can't reach it). Fails at
// the pointer of a part the wish adds or removes that the kind lacks, or when the kind has no
// parts.
[[nodiscard]] Result<json::Value> make_prop_recipe(const PropKind& kind, const PropWish& wish,
                                                   std::uint64_t seed);

} // namespace slash::scene3d
