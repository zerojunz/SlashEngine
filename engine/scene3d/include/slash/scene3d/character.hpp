#pragma once


#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/character.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace slash::scene3d {

[[nodiscard]] Result<Model> build_character(const world::CharacterRecipe& recipe,
                                            const ModelReader& read, std::string_view form = {});

[[nodiscard]] Result<Model> load_character_model(std::string_view bytes, const ModelReader& read,
                                                 std::string_view form = {});
[[nodiscard]] std::vector<json::ValidationError> check_character_model(std::string_view bytes,
                                                                       const ModelReader& read);

inline constexpr float kSilhouetteMeters = 2.5F;
struct Silhouette {
    int size = 0;
    std::vector<std::uint8_t> cells;
};
[[nodiscard]] Silhouette silhouette(const Model& model, bool side, int size = 64);
[[nodiscard]] float silhouette_difference(const Silhouette& a, const Silhouette& b);

}
