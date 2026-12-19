// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <climits>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {
class Assets;
}
namespace slash::jobs {
class Pool;
}
namespace slash::world {
class World;
}

namespace slash::scene3d {

inline constexpr std::string_view kLightmapSuffix = ".lightmap.json";

inline constexpr float kLightmapTexelSize = 0.2F;

struct LightmapUnwrap {
    std::vector<std::uint32_t> xref;
    std::vector<std::array<float, 2>> uv2;
    std::vector<std::uint32_t> indices;
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    friend bool operator==(const LightmapUnwrap&, const LightmapUnwrap&) = default;
};

[[nodiscard]] Result<LightmapUnwrap> unwrap_lightmap(std::span<const render::Vertex3D> vertices,
                                                     std::span<const std::uint32_t> indices,
                                                     float texel_size = kLightmapTexelSize);

[[nodiscard]] std::string lightmap_mesh_hash(std::span<const render::Vertex3D> vertices,
                                             std::span<const std::uint32_t> indices);

struct LightmapUser {
    std::string entity;
    std::uint32_t part = 0;
    std::string mesh;
    std::uint32_t slice = 0;
    std::array<float, 4> uv_rect{0.0F, 0.0F, 1.0F, 1.0F};

    friend bool operator==(const LightmapUser&, const LightmapUser&) = default;
};

using LightmapSh = std::array<std::array<float, 3>, 9>;

inline constexpr std::int32_t kLightmapBspEmpty = INT32_MIN;

struct LightmapBspNode {
    std::array<float, 4> plane{0.0F, 0.0F, 0.0F, 0.0F};
    std::int32_t over = kLightmapBspEmpty;
    std::int32_t under = kLightmapBspEmpty;

    friend bool operator==(const LightmapBspNode&, const LightmapBspNode&) = default;
};

struct LightmapProbes {
    std::array<float, 3> bounds_position{0.0F, 0.0F, 0.0F};
    std::array<float, 3> bounds_size{0.0F, 0.0F, 0.0F};
    bool interior = false;
    std::vector<std::array<float, 3>> points;
    std::vector<LightmapSh> sh;
    std::vector<std::array<std::uint32_t, 4>> tetrahedra;
    std::vector<LightmapBspNode> bsp;

    friend bool operator==(const LightmapProbes&, const LightmapProbes&) = default;
};

struct LightmapData {
    std::string texture;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t slices = 0;
    float baked_exposure = 1.0F;
    std::map<std::string, LightmapUnwrap, std::less<>> meshes;
    std::vector<LightmapUser> users;
    LightmapProbes probes;

    friend bool operator==(const LightmapData&, const LightmapData&) = default;
};

[[nodiscard]] json::Value lightmap_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_lightmap(const json::Value& doc);
[[nodiscard]] Result<LightmapData> parse_lightmap(const json::Value& doc);
[[nodiscard]] json::Value lightmap_json(const LightmapData& data);

inline constexpr std::string_view kIesSuffix = ".ies";

void add_lightmap_types(asset::Assets& assets);

struct LightmapSettings {
    std::uint32_t rays = 128;
    std::uint32_t bounces = 3;
    float bounce_indirect_energy = 1.0F;
    bool use_texture_for_bounces = true;
    bool use_denoiser = true;
    float denoiser_strength = 0.1F;
    std::uint32_t denoiser_range = 10;
    float bias = 0.0005F;
    float texel_scale = 1.0F;
    std::uint32_t max_texture_size = 16384;
    float supersampling = 1.0F;
    float exposure = 1.0F;
    std::uint32_t rays_per_pass = 32;
    std::uint32_t rays_per_probe_pass = 64;
    std::uint32_t region_size = 512;
    render::RenderDevice* device = nullptr;
};

struct LightmapPoint {
    std::array<float, 2> uv{};
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
};

struct LightmapMesh {
    std::string entity;
    std::uint32_t part = 0;
    world::Affine3D transform;
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    float texel_scale = 1.0F;
    struct Surface {
        std::uint32_t first_index = 0;
        std::function<std::array<float, 4>(const LightmapPoint& at)> albedo;
        std::function<std::array<float, 3>(const LightmapPoint& at)> emission;
        render::CullMode cull = render::CullMode::Back;
    };
    std::vector<Surface> surfaces;
};

struct LightmapLight {
    render::LightType type = render::LightType::Directional;
    std::array<float, 3> color{1.0F, 1.0F, 1.0F};
    float energy = 1.0F;
    float indirect_energy = 1.0F;
    std::array<float, 3> position{};
    std::array<float, 3> direction{0.0F, 0.0F, -1.0F};
    float range = 5.0F;
    float attenuation = 1.0F;
    float spot_angle = 45.0F;
    float spot_attenuation = 1.0F;
    float size = 0.0F;
    float shadow_blur = 1.0F;
    bool static_bake = false;
};

struct LightmapBake {
    LightmapData data;
    render::HdrImage texels;
    std::size_t meshes = 0;
    std::size_t lights = 0;
    std::vector<LightmapSh> probe_sh;
    std::vector<Problem> problems;
    bool traced_on_gpu = false;
};

struct LightmapProbeRequest {
    std::vector<std::array<float, 3>> points;
    world::Affine3D space;
    std::uint32_t rays = 256;
};

[[nodiscard]] Result<LightmapBake>
bake_lightmap(const std::vector<LightmapMesh>& meshes, const std::vector<LightmapLight>& lights,
              const render::HdrImage& environment, const LightmapSettings& settings,
              jobs::Pool* pool = nullptr, const LightmapProbeRequest& probes = {});

[[nodiscard]] LightmapProbes place_lightmap_probes(std::span<const std::array<float, 3>> triangles,
                                                   std::span<const std::array<float, 3>> user,
                                                   int subdiv);

[[nodiscard]] std::vector<std::array<std::uint32_t, 4>>
tetrahedralize(std::span<const std::array<float, 3>> points);

[[nodiscard]] std::vector<LightmapBspNode>
lightmap_bsp_tree(std::span<const std::array<float, 3>> points,
                  std::span<const std::array<std::uint32_t, 4>> tetrahedra,
                  jobs::Pool* pool = nullptr);

[[nodiscard]] LightmapSh tap_lightmap_probes(const LightmapProbes& probes,
                                             std::array<float, 3> point);

void rotate_sh(LightmapSh& sh, const world::Affine3D& basis);

struct LightmapCaptureSource {
    const LightmapProbes* probes = nullptr;
    world::Affine3D transform;
    float exposure = 1.0F;
};

[[nodiscard]] std::optional<LightmapSh>
lightmap_capture(std::span<const LightmapCaptureSource> lightmaps, std::array<float, 3> center);

struct LightmappingSettings {
    std::array<std::uint32_t, 4> ray_count{32, 128, 512, 2048};
    std::array<std::uint32_t, 4> probe_ray_count{64, 256, 512, 2048};
    std::uint32_t max_rays_per_pass = 32;
    std::uint32_t max_rays_per_probe_pass = 64;
    std::uint32_t region_size = 512;
    double probe_update_speed = 15.0;

    bool operator==(const LightmappingSettings&) const = default;
};
[[nodiscard]] LightmappingSettings lightmapping_settings(const json::Value& rendering);
[[nodiscard]] json::Value lightmapping_schema();

struct LightmapSources {
    std::function<Result<std::shared_ptr<const render::Image>>(const std::string& path)> images;
    ModelLoader models;
    render::RenderDevice* device = nullptr;
    LightmappingSettings lightmapping{};
};

[[nodiscard]] Result<LightmapBake> bake_lightmap(const world::World& world, entt::entity entity,
                                                 const LightmapSources& sources);

[[nodiscard]] std::vector<Problem> check_lightmaps(const world::World& world);

[[nodiscard]] std::string lightmap_texture_path(std::string_view data_path);

}
