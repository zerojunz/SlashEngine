#pragma once

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

struct PropKind {
    std::string name;
    std::string group;
    json::Value recipe;
};

[[nodiscard]] std::span<const PropKind> builtin_prop_kinds();

[[nodiscard]] Result<PropKind> parse_prop_kind(std::string name, const json::Value& recipe);

struct PropWish {
    std::map<std::string, float> leans{};  // NOLINT(readability-redundant-member-init)
    std::map<std::string, float> counts{}; // NOLINT(readability-redundant-member-init)
    std::vector<std::string> add{};        // NOLINT(readability-redundant-member-init)
    std::vector<std::string> remove{};     // NOLINT(readability-redundant-member-init)
    std::map<std::string, std::string>
        slot_materials{}; // NOLINT(readability-redundant-member-init)
    std::optional<std::string> condition;
    std::optional<float> age;
    std::vector<std::string> weather{};    // NOLINT(readability-redundant-member-init)
    std::vector<std::string> understood{}; // NOLINT(readability-redundant-member-init)
    std::vector<std::string> ignored{};    // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] PropWish read_prop_brief(std::string_view brief, const PropKind& kind);

[[nodiscard]] Result<json::Value> make_prop_recipe(const PropKind& kind, const PropWish& wish,
                                                   std::uint64_t seed);

[[nodiscard]] json::Value prop_material(std::string_view material_word,
                                        std::span<const Vec4> palette, std::uint64_t seed);

[[nodiscard]] std::optional<json::Value>
prop_paint(const PropWish& wish, std::string_view model_path,
           const std::map<std::string, json::Value>& slot_materials);

}
