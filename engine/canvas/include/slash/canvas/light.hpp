// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/canvas/tilemap.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/light.hpp"
#include "slash/world/canvas_layer.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace slash::canvas {

inline constexpr float kDefaultLightSize = 256.0F;
[[nodiscard]] const render::Image& default_light_image();

struct SceneLight {
    entt::entity entity = entt::null;
    std::string texture;
    render::Light light;
    std::array<std::uint32_t, 2> roll{};
};

[[nodiscard]] std::string light_atlas_key(const SceneLight& light);

struct CanvasLighting {
    bool lit = false;
    std::int32_t layer = 0;
    std::array<float, 4> ambient{1.0F, 1.0F, 1.0F, 1.0F};
    std::optional<std::array<float, 6>> to_lights;
};

struct SceneLighting {
    bool lit = false;
    std::vector<CanvasLighting> canvases;
    std::vector<SceneLight> lights;
    std::uint32_t shadow_rows = 0;
    std::vector<std::uint8_t> shadow_pixels;
};

struct LightProblem {
    entt::entity entity = entt::null;
    std::string message;
};

using LightImage = std::function<Result<const render::Image*>(const std::string& path)>;
using TileSetOf = std::function<Result<const TileSet*>(const std::string& path)>;
using TransformOf =
    std::function<world::Transform2D(entt::entity entity, const world::Transform2D& current)>;

struct OccluderEdge {
    std::array<float, 2> a{};
    std::array<float, 2> b{};
};

struct ShadowCache {
    struct Row {
        std::vector<float> inputs;
        render::Light light;
        std::vector<std::array<std::uint8_t, 4>> texels;
        bool used = false;
    };
    std::unordered_map<entt::entity, Row> rows;
};

[[nodiscard]] SceneLighting collect_lighting(const world::World& world, const LightImage& images,
                                             const TransformOf& transform_of,
                                             std::vector<LightProblem>& problems,
                                             ShadowCache* cache = nullptr,
                                             const world::Canvases* canvases = nullptr,
                                             const TileSetOf& tile_sets = {}, double time = 0.0);

[[nodiscard]] std::vector<std::array<std::uint8_t, 4>>
cast_shadows(render::Light& light, std::span<const OccluderEdge> edges, float max_distance);

[[nodiscard]] Result<render::Image> pack_light_atlas(std::vector<SceneLight>& lights,
                                                     const LightImage& images);

}
