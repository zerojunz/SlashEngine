#pragma once


#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <string>

namespace slash::world {

struct PhysicsMaterial {
    float friction = 1.0F;
    bool rough = false;
    float bounce = 0.0F;
    bool absorbent = false;
    float density = 0.0F;
    float strength = 0.0F;
    std::string surface;

    friend bool operator==(const PhysicsMaterial&, const PhysicsMaterial&) = default;
};

[[nodiscard]] float computed_friction(const PhysicsMaterial& material);
[[nodiscard]] float computed_bounce(const PhysicsMaterial& material);

[[nodiscard]] json::Value physics_material_schema();
[[nodiscard]] Result<PhysicsMaterial> parse_physics_material(const json::Value& value);
[[nodiscard]] bool is_physics_material_path(std::string_view path);

}
