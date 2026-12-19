#pragma once


#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/vehicle.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace slash::scene3d {

[[nodiscard]] Model build_vehicle(const world::VehicleRecipe& recipe, const Model* body = nullptr,
                                  std::span<const Model* const> part_models = {});

[[nodiscard]] Result<Model> load_vehicle_model(std::string_view bytes, const ModelReader& read);
[[nodiscard]] std::vector<json::ValidationError> check_vehicle_model(std::string_view bytes,
                                                                     const ModelReader& read);

}
