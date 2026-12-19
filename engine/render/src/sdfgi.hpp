// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// SDFGI (Scene3D::sdfgi) on the CPU: a research spike, with its preprocess, direct light, integrate
// and process passes, which the software device runs.

#pragma once

#include "mesh_shading.hpp"
#include "path_trace.hpp"
#include "ray_shadows.hpp"

#include "slash/core/jobs.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kSdfgiProbeDivisor = 16;
inline constexpr std::uint32_t kSdfgiProbeAxis = kSdfgiProbeDivisor + 1;
inline constexpr std::uint32_t kSdfgiShSize = 16;
inline constexpr std::uint32_t kSdfgiOctSize = 6;
inline constexpr int kSdfgiHistoryBits = 10;

inline constexpr std::uint32_t kSdfgiSolid = 1U << 31U;
inline constexpr std::uint32_t kSdfgiFacingShift = 15;

struct SdfgiCascade {
    std::array<std::int32_t, 3> position{};
    float cell_size = 0.0F;
    std::vector<std::uint32_t> cells;
    std::vector<std::uint32_t> field;
    std::vector<std::uint32_t> light;
    std::vector<std::uint32_t> occlusion;
    std::vector<std::uint32_t> history;
    std::vector<std::int32_t> average;
    std::vector<std::uint32_t> irradiance;
    std::vector<std::uint32_t> radiance;
    bool all_lights_dirty = true;
};

[[nodiscard]] std::uint32_t sdfgi_sdf(const SdfgiCascade& cascade, std::size_t cell);
[[nodiscard]] inline bool sdfgi_solid(const SdfgiCascade& cascade, std::size_t cell) {
    return (cascade.cells[cell * 2] & kSdfgiSolid) != 0;
}
[[nodiscard]] Float3 sdfgi_albedo(std::uint32_t cell_word);
[[nodiscard]] inline std::uint32_t sdfgi_facing(std::uint32_t cell_word) {
    return (cell_word & kSdfgiSolid) != 0 ? (cell_word >> kSdfgiFacingShift) & 0x3FU : 0U;
}

struct SdfgiState {
    Sdfgi3D settings;
    std::vector<SdfgiCascade> cascades;
    std::uint64_t geometry = 0;
    std::uint32_t render_pass = 0;
    std::uint32_t frame = 0;
};

[[nodiscard]] float sdfgi_y_mult(const Sdfgi3D& settings);
[[nodiscard]] Float3 sdfgi_offset(const SdfgiCascade& cascade, std::uint32_t size);

struct SdfgiCascadePlan {
    bool voxelize = false;
    std::optional<std::array<std::int32_t, 3>> scrolled;
    enum class Probes : std::uint8_t { Keep, Clear, Scroll };
    Probes probes = Probes::Keep;
    std::array<std::int32_t, 3> probe_shift{};
    std::uint32_t light_increment = 1;
    std::uint32_t light_offset = 0;
};
struct SdfgiFramePlan {
    std::vector<SdfgiCascadePlan> cascades;
    std::uint32_t size = 0;
    float y_mult = 1.0F;
    std::uint32_t history_size = 1;
    std::uint32_t history_index = 0;
};

[[nodiscard]] SdfgiFramePlan plan_sdfgi_frame(SdfgiState& state, const Scene3D& scene,
                                              const Float3& camera, std::uint64_t geometry);

struct SdfgiLight {
    LightType type = LightType::Directional;
    Float3 color{};
    Float3 direction{};
    Float3 position{};
    float attenuation = 1.0F;
    float radius = 1.0F;
    float cos_spot_angle = 0.0F;
    float inv_spot_attenuation = 1.0F;
};
[[nodiscard]] std::vector<SdfgiLight> sdfgi_lights(const Scene3D& scene, float y_mult);

[[nodiscard]] std::vector<float> sdfgi_probe_offsets(const SdfgiCascade& cascade,
                                                     std::uint32_t size);

void update_sdfgi(SdfgiState& state, const Scene3D& scene, const Float3& camera,
                  const PathScene& paths, const PathTextures& textures, jobs::Pool* pool);

[[nodiscard]] std::vector<float> run_sdfgi(const SdfgiState& state, const Float3& camera,
                                           const RayShadowFrame& frame,
                                           std::span<const float> depth,
                                           std::span<const float> normals, jobs::Pool* pool);

void make_sdfgi_occlusion(SdfgiCascade& cascade, std::uint32_t size, jobs::Pool* pool);
[[nodiscard]] float sdfgi_occlusion(const SdfgiCascade& cascade, std::size_t cell,
                                    std::uint32_t parity);

[[nodiscard]] std::uint32_t sdfgi_rgbe_encode(const Float3& color);
[[nodiscard]] Float3 sdfgi_rgbe_decode(std::uint32_t rgbe);

}
