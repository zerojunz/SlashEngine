#pragma once

#include "mesh_shading.hpp"
#include "path_trace.hpp"
#include "ray_shadows.hpp"

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::render::detail {

inline constexpr std::uint32_t kMaxManyLightCandidates = 32;
inline constexpr std::uint32_t kMaxManyLightSamples = 4;
inline constexpr float kRestirHistory = 20.0F;
inline constexpr std::uint32_t kRestirNeighbors = 3;
inline constexpr float kRestirRadius = 12.0F;

struct Reservoir {
    std::int32_t light = -1;
    float weight_sum = 0.0F;
    float count = 0.0F;
    float weight = 0.0F;
};

struct RestirState {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t samples = 0;
    std::uint32_t frame = 0;
    std::uint64_t lights_key = 0;
    Mat4 view_projection{};
    std::vector<Reservoir> reservoirs;
    std::vector<Float3> positions;
    std::vector<Float3> normals;
};

struct ManyLights {
    std::uint32_t candidates = 8;
    std::uint32_t samples = 1;
};
[[nodiscard]] std::optional<ManyLights> many_lights(const Scene3D& scene);

[[nodiscard]] std::uint64_t restir_lights_key(const Scene3D& scene);

[[nodiscard]] std::vector<float>
run_restir(RestirState& state, const ManyLights& settings, const Scene3D& lights_scene,
           const LightClusters& clusters, const Mat4& view_projection, const PathScene& scene,
           const PathTextures* textures, const RayShadowFrame& frame, std::span<const float> depth,
           std::span<const float> normals, jobs::Pool* pool);

}
