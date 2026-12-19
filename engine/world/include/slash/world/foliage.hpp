#pragma once


#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kFoliageSuffix = ".foliage.json";

[[nodiscard]] bool is_foliage_path(std::string_view path);

struct FoliageCollision {
    std::string shape = "none";
    float radius = 0.25F;
    float height = 2.0F;
    Vec3 size{1.0F, 1.0F, 1.0F};
    Vec3 offset;

    friend bool operator==(const FoliageCollision&, const FoliageCollision&) = default;
};

struct FoliageType {
    std::string space = "3d";
    std::string kind = "grass";
    std::string mesh;
    std::string texture;
    Vec2 size{16.0F, 16.0F};
    Vec2 origin{0.5F, 1.0F};
    float density = 1.0F;
    float spacing = 0.0F;
    Vec2 scale{1.0F, 1.0F};
    bool random_yaw = true;
    bool random_flip = true;
    bool align_to_normal = false;
    float tilt = 0.0F;
    Vec2 slope{0.0F, 90.0F};
    std::optional<Vec2> height;
    float sink = 0.0F;
    Vec2 cull_distance{0.0F, 0.0F};
    float impostor_distance = 0.0F;
    std::string impostor;
    std::string cast_shadow = "on";
    float wind_bend = 0.0F;
    float sway = 0.0F;
    float sway_frequency = 0.5F;
    float max_bend = 0.8F;
    float phase_spread = 1.0F;
    float frequency_spread = 0.0F;
    float wave_length = 0.0F;
    float flutter = 0.0F;
    float idle_sway = 0.0F;
    float interaction_radius = 0.0F;
    float interaction_bend = 0.8F;
    float stiffness = 40.0F;
    float damping = 8.0F;
    FoliageCollision collision;
    bool climbable = false;
    std::string harvest_item;
    int harvest_amount = 1;
    std::map<std::string, std::string, std::less<>> vfx;

    friend bool operator==(const FoliageType&, const FoliageType&) = default;
};

[[nodiscard]] json::Value foliage_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_foliage(const json::Value& doc);

[[nodiscard]] Result<FoliageType> parse_foliage(const json::Value& doc);

}
