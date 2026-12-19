#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kWaterSuffix = ".water.json";
[[nodiscard]] bool is_water_path(std::string_view path);

inline constexpr std::size_t kMaxWaterWaves = 16;
inline constexpr std::size_t kMaxWaterRipples = 64;

struct WaterWave {
    Vec2f direction{1.0F, 0.0F};
    float wavelength = 8.0F;
    float amplitude = 0.2F;
    float steepness = 0.5F;
    float speed = 0.0F;
    float phase = 0.0F;
};

struct WaterRecipe {
    enum class Kind : std::uint8_t { Lake, Ocean, River };
    std::string name;
    Kind kind = Kind::Lake;
    bool flat = false;
    std::vector<WaterWave> waves;
    float density = 1000.0F;
    float buoyancy = 1.0F;
    float drag = 1.0F;
    float angular_drag = 1.0F;
    float heave_damping = 8.0F;
    Vec2f current;
    float flow = 0.0F;
    float ripple_wavelength = 0.5F;
    float ripple_speed = 0.0F;
    float ripple_decay = 1.0F;
    float splash = 1.0F;
    Vec4 shallow{0.18F, 0.55F, 0.6F, 0.55F};
    Vec4 deep{0.02F, 0.12F, 0.25F, 0.92F};
    Vec4 foam{0.95F, 0.97F, 1.0F, 1.0F};
    float clarity = 4.0F;
    float crest_foam = 0.85F;
    float shore_foam = 0.6F;
    float roughness = 0.04F;
    float spacing = 0.5F;
    float view = 120.0F;
};

[[nodiscard]] json::Value water_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_water(const json::Value& doc);
[[nodiscard]] Result<WaterRecipe> parse_water(const json::Value& doc);
[[nodiscard]] Result<std::shared_ptr<const WaterRecipe>>
load_water(const World& world, std::string_view path, const json::Value& overrides = {});

[[nodiscard]] float water_gravity(const WaterRecipe& recipe);
[[nodiscard]] float water_wave_frequency(const WaterRecipe& recipe, const WaterWave& wave);

struct WaterRipple {
    Vec2f at;
    double born = 0.0;
    float strength = 0.0F;
};

struct WaterBody {
    entt::entity entity{entt::null};
    std::string id;
    std::shared_ptr<const WaterRecipe> recipe;
    bool flat = false;
    Affine3D place;
    Affine3D inverse;
    Vec2f half;
    bool bounded = true;
    std::vector<Vec3f> river;
    std::vector<float> river_along;
    float width = 0.0F;
    std::vector<float> ground;
    int ground_columns = 0;
    int ground_rows = 0;
    float ground_cell = 0.0F;
    std::vector<WaterRipple> ripples;
    bool visible = true;
    std::uint32_t layers = 1;
    int z_index = 0;
    bool z_as_relative = true;
    Vec4 modulate{1.0F, 1.0F, 1.0F, 1.0F};
    int light_mask = 1;
};

struct WaterSample {
    bool inside = false;
    float height = 0.0F;
    Vec3f position;
    Vec3f normal{0.0F, 1.0F, 0.0F};
    Vec3f velocity;
    float foam = 0.0F;
    float depth = std::numeric_limits<float>::infinity();
};

[[nodiscard]] WaterSample sample_water(const WaterBody& body, Vec3f point, double time,
                                       bool ripples = true);
[[nodiscard]] WaterSample displace_water(const WaterBody& body, Vec3f rest, double time);
[[nodiscard]] Vec4 water_color(const WaterRecipe& recipe, float depth, float foam);

[[nodiscard]] std::vector<WaterBody> water_bodies(World& world, bool flat, bool measure = false);
[[nodiscard]] std::vector<WaterBody> water_bodies(const World& world, bool flat);
[[nodiscard]] std::optional<WaterBody> water_body(World& world, entt::entity entity,
                                                  bool measure = false);

struct WaterHost {
    std::function<std::optional<float>(Vec3f from, float reach)> ground;
};
void set_water_host_3d(World& world, WaterHost host);
void set_water_host_2d(World& world, WaterHost host);

[[nodiscard]] double water_time(const World& world, float interpolation = 0.0F);

void add_water_ripple(World& world, entt::entity water, Vec3f at, float strength);

void install_water(World& world);

}
