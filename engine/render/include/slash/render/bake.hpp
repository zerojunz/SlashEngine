// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/result.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render {

struct BakeVertex {
    std::array<float, 3> position{};
    float u = 0.0F;
    std::array<float, 3> normal{};
    float v = 0.0F;
};

struct BakeTriangle {
    std::uint32_t slice = 0;
    CullMode cull = CullMode::Back;
};

struct BakeLight {
    LightType type = LightType::Directional;
    std::array<float, 3> position{};
    std::array<float, 3> direction{};
    std::array<float, 3> color{};
    float energy = 1.0F;
    float indirect_energy = 1.0F;
    float size = 0.0F;
    float range = 0.0F;
    float attenuation = 1.0F;
    float cos_spot_angle = 0.0F;
    float inv_spot_attenuation = 1.0F;
    float shadow_blur = 1.0F;
    bool static_bake = false;
};

enum class BakeKind : std::uint8_t { Lightmap, MeshOcclusion, MeshHits };

struct LightmapTrace {
    std::vector<BakeVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<BakeTriangle> triangles;
    std::vector<BakeLight> lights;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t slices = 0;
    std::span<const std::array<float, 4>> albedo;
    std::span<const std::array<float, 4>> emission;
    std::span<const std::array<float, 4>> position;
    std::span<const std::array<float, 4>> normal;
    std::uint32_t environment_width = 0;
    std::uint32_t environment_height = 0;
    std::span<const std::array<float, 4>> environment;
    std::uint32_t rays = 128;
    std::uint32_t bounces = 3;
    float bounce_indirect_energy = 1.0F;
    bool use_texture_for_bounces = true;
    float bias = 0.0005F;
    float supersampling = 1.0F;
    float exposure = 1.0F;
    float world_size = 1.0F;
    std::uint32_t rays_per_pass = 32;
    std::uint32_t region_texels = 512U * 512U;
    std::uint32_t rays_per_probe_pass = 64;
    std::span<const std::array<float, 3>> probe_points;
    std::uint32_t probe_rays = 512;
    std::array<std::array<float, 3>, 3> probe_space{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    BakeKind kind = BakeKind::Lightmap;
    float occlusion_distance = 1.0F;
    float thickness_distance = 1.0F;
    float cage_distance = 0.0F;
};

struct LightmapTraced {
    std::vector<std::array<float, 4>> light_source;
    std::vector<std::array<float, 4>> accum;
    std::vector<std::array<std::array<float, 3>, 9>> probe_sh;
};

struct MeshMapTrace {
    std::vector<BakeVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::span<const std::array<float, 4>> position;
    std::span<const std::array<float, 4>> normal;
    BakeKind kind = BakeKind::MeshOcclusion;
    std::uint32_t rays = 32;
    float bias = 0.0001F;
    float occlusion_distance = 1.0F;
    float thickness_distance = 1.0F;
    float sky_distance = 1.0F;
    float cage_distance = 0.0F;
    std::uint32_t region_texels = 512U * 512U;
};

struct MeshMapTraced {
    std::vector<std::array<float, 4>> texels;
};

class RenderDevice;

[[nodiscard]] Result<MeshMapTraced> trace_mesh_maps(RenderDevice& device,
                                                    const MeshMapTrace& trace);

}
