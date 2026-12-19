#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/components.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

inline constexpr std::string_view kStandardMaterialSuffix = ".standard_material.json";

inline constexpr std::array<std::string_view, 5> kMaterialTextureFields{
    "albedo_texture", "metallic_texture", "roughness_texture", "normal_texture",
    "emission_texture"};

[[nodiscard]] json::Value current_material_names(const json::Value& doc);
[[nodiscard]] json::Value standard_material_schema();

[[nodiscard]] std::vector<json::ValidationError>
validate_standard_material(const json::Value& given);

[[nodiscard]] Result<world::Surface3D> parse_standard_material(const json::Value& doc);

[[nodiscard]] json::Value standard_material_fields(const json::Value& doc);

[[nodiscard]] std::vector<json::ValidationError>
check_material_textures(const json::Value& fields, const ModelReader& read, std::string_view at);

[[nodiscard]] std::vector<json::ValidationError> check_standard_material(std::string_view text,
                                                                         const ModelReader& read);

}
