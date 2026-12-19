#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/procedural/noise.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::procedural {

inline constexpr std::string_view kScatterSuffix = ".scatter.json";

struct ScatterLayer {
    std::string name;
    std::string mesh;
    std::string prefab;
    std::string as = "entities";
    std::vector<std::string> on;
    std::optional<std::array<float, 4>> area;
    std::vector<std::string> tiles;
    std::optional<int> count;
    std::optional<float> density;
    float spacing = 0.0F;
    std::vector<std::string> avoid;
    Vec2 slope{0.0F, 90.0F};
    std::optional<Vec2> height;
    std::optional<NoiseSettings> noise;
    Vec2 noise_range{0.0F, 1.0F};
    bool align_to_normal = false;
    float rotate_random = 0.0F;
    float tilt_random = 0.0F;
    float scale = 1.0F;
    float scale_random = 0.0F;
    float offset = 0.0F;
};

struct ScatterRules {
    std::string space = "3d";
    std::uint32_t seed = 0;
    std::vector<ScatterLayer> layers;
};

[[nodiscard]] json::Value scatter_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_scatter(const json::Value& doc,
                                                                  const std::string& at = "");

[[nodiscard]] Result<ScatterRules> parse_scatter(const json::Value& doc);

struct ScatterTriangle {
    Vec3 a;
    Vec3 b;
    Vec3 c;
};

struct ScatterPlace {
    Vec3 position;
    Vec3 rotation;
    float scale = 1.0F;
    Vec3 normal{0.0F, 1.0F, 0.0F};
};

struct ScatterResult {
    std::vector<ScatterPlace> places;
    int wanted = 0;
    int tries = 0;
    int outside = 0;
    int slope = 0;
    int height = 0;
    int noise = 0;
    int spacing = 0;
    float ground_area = 0.0F;
};

[[nodiscard]] ScatterResult scatter(const ScatterLayer& layer, std::size_t index,
                                    std::uint32_t seed, bool flat,
                                    std::span<const ScatterTriangle> ground,
                                    std::span<const Vec3> avoid);

}
