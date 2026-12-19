#pragma once


#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/creature.hpp"
#include "slash/world/world.hpp"

#include <string_view>
#include <vector>

namespace slash::scene3d {

struct ClipSample;

[[nodiscard]] Model build_creature(const world::CreatureRecipe& recipe);

[[nodiscard]] Result<Model> load_creature_model(std::string_view bytes, const ModelReader& read);
[[nodiscard]] std::vector<json::ValidationError> check_creature_model(std::string_view bytes,
                                                                      const ModelReader& read);

void tune_creature_clips(const world::World& world, entt::entity entity,
                         std::vector<ClipSample>& clips);

}
