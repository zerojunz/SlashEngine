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

inline constexpr std::string_view kPcgSuffix = ".pcg.json";

struct PcgPoint {
    Vec3 position;
    Vec3 rotation;
    float scale = 1.0F;
    float density = 1.0F;
    Vec3 normal{0.0F, 1.0F, 0.0F};
    std::uint32_t seed = 0;
};

struct PcgNode {
    std::string name;
    std::string op;
    std::vector<std::string> from;
    json::Value fields;
};

struct PcgBudget {
    std::optional<int> points;
    std::optional<int> entities;
};

struct PcgGraph {
    std::string space = "3d";
    std::uint32_t seed = 0;
    PcgBudget budget;
    std::vector<PcgNode> nodes;
};

[[nodiscard]] bool pcg_is_sampler(std::string_view op);
[[nodiscard]] bool pcg_is_spawner(std::string_view op);

[[nodiscard]] json::Value pcg_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_pcg(const json::Value& doc,
                                                              const std::string& at = "");

[[nodiscard]] Result<PcgGraph> parse_pcg(const json::Value& doc);

[[nodiscard]] std::uint32_t pcg_hash(std::uint32_t a, std::uint32_t b, std::uint32_t c = 0);
[[nodiscard]] float pcg_unit(std::uint32_t seed, std::uint32_t salt);

[[nodiscard]] std::vector<PcgPoint> pcg_grid(const std::array<float, 4>& area, float spacing,
                                             float jitter, std::uint32_t seed, bool flat);

struct PcgFilter {
    std::optional<Vec2> slope;
    std::optional<Vec2> height;
    std::optional<NoiseSettings> noise;
    Vec2 noise_range{0.0F, 1.0F};
    std::optional<Vec2> density;
    std::optional<float> keep;
    std::optional<int> limit;
    std::optional<std::array<float, 4>> area;
};
[[nodiscard]] std::vector<PcgPoint> pcg_filter(std::span<const PcgPoint> points,
                                               const PcgFilter& filter, std::uint32_t salt,
                                               bool flat);

void pcg_density(std::vector<PcgPoint>& points, const NoiseSettings& noise, Vec2 range,
                 bool multiply, bool flat);

[[nodiscard]] std::vector<PcgPoint> pcg_prune(std::span<const PcgPoint> points, float spacing,
                                              bool flat);

[[nodiscard]] std::vector<PcgPoint> pcg_difference(std::span<const PcgPoint> points,
                                                   std::span<const Vec3> others, float distance,
                                                   bool flat);

[[nodiscard]] std::vector<PcgPoint> pcg_near(std::span<const PcgPoint> points,
                                             std::span<const Vec3> targets, Vec2 range, bool flat);

struct PcgTransform {
    Vec3 offset;
    float offset_up = 0.0F;
    Vec3 rotation;
    float rotate_random = 0.0F;
    float tilt_random = 0.0F;
    float scale = 1.0F;
    float scale_random = 0.0F;
    bool align_to_normal = false;
};
void pcg_transform(std::vector<PcgPoint>& points, const PcgTransform& transform, std::uint32_t salt,
                   bool flat);

[[nodiscard]] std::vector<PcgPoint> pcg_route_order(std::span<const PcgPoint> points, bool flat);

[[nodiscard]] std::array<float, 4> pcg_bounds(std::span<const PcgPoint> points, bool flat);

}
