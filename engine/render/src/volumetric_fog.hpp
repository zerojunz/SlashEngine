// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "mesh_shading.hpp"

#include "slash/render/mesh.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

inline constexpr std::size_t kMaxFogFroxels = std::size_t{1} << 23U;
inline constexpr std::uint32_t kFogThreads = 8;
inline constexpr std::uint32_t kFogTemporalFrames = 16;

enum class FogPass : std::uint8_t { Density, FilterX, FilterY, Integrate };

[[nodiscard]] std::array<std::uint32_t, 3>
fog_volume_size(const VolumetricFogSettings& settings, std::uint32_t width, std::uint32_t height);

[[nodiscard]] bool uses_volumetric_fog(const Scene3D& scene);
void set_volumetric_fog(MeshSceneUniforms& lights, const Scene3D& scene,
                        const std::array<std::uint32_t, 3>& size);

struct FogClock {
    std::uint32_t frames = 0;
    Mat4 camera{};
    std::array<std::uint32_t, 3> size{};
};

struct FogVolumeUniforms {
    Mat4 to_local{};
    Float4 position{};
    Float4 size{};
    std::array<std::int32_t, 4> corner{};
    std::array<std::int32_t, 4> corner_end{};
    Float4 albedo{};
    Float4 glow{};
    Float4 fade{};
};
static_assert(sizeof(FogVolumeUniforms) == 176);
inline constexpr std::size_t kFogVolumeItems = sizeof(FogVolumeUniforms) / sizeof(Float4);
inline constexpr std::size_t kFogVoxelGIItems = sizeof(MeshVoxelGIUniforms) / sizeof(Float4);

struct FogUniforms {
    std::array<std::uint32_t, 4> size{};
    Float4 frustum{};
    Float4 params{};
    Float4 scattering{};
    Float4 emission{};
    Float4 ambient{};
    Float4 jitter{};
    Float4 sky{};
    Float4 screen{};
    Float4 cluster{};
    Mat4 view_to_world{};
    Mat4 to_previous{};
    std::array<Float4, 3> sky_rows{};
    std::array<MeshLightUniforms, kMaxDirectionalLights3D> lights{};
    std::array<std::uint32_t, 4> items{};
    Float4 voxel_gi{};
};
static_assert(sizeof(FogUniforms) == 368 + (80 * kMaxDirectionalLights3D));
static_assert(sizeof(FogUniforms) <= 4096);

[[nodiscard]] std::array<std::array<std::int32_t, 3>, 2>
fog_volume_froxels(const Scene3D& scene, const FogVolume3D& volume,
                   const std::array<std::uint32_t, 3>& size);

[[nodiscard]] FogUniforms volumetric_fog_uniforms(const Scene3D& scene,
                                                  const MeshSceneUniforms& lights,
                                                  std::uint32_t width, std::uint32_t height,
                                                  FogClock& clock);

[[nodiscard]] std::vector<Float4> fog_items(const Scene3D& scene, std::uint32_t width,
                                            std::uint32_t height);

struct FogMaps {
    const MeshShadowUniforms* shadows = nullptr;
    ShadowAtlas directional;
    ShadowAtlas positional;
    const CubeImage* radiance = nullptr;
    const LightClusters* clusters = nullptr;
    const Image* voxel_gi = nullptr;
    std::span<const Float4> items;
};

[[nodiscard]] Float4 fog_density(const FogUniforms& uniforms, const FogMaps& maps,
                                 std::span<const Float4> previous, std::uint32_t x, std::uint32_t y,
                                 std::uint32_t z);
[[nodiscard]] Float4 fog_filter(const FogUniforms& uniforms, std::span<const Float4> source,
                                std::uint32_t x, std::uint32_t y, std::uint32_t z);
void fog_integrate(const FogUniforms& uniforms, std::span<const Float4> source,
                   std::span<Float4> target, std::uint32_t x, std::uint32_t y);

struct FogVolume {
    std::vector<Float4> density;
    std::vector<Float4> fog;
};
[[nodiscard]] FogVolume run_volumetric_fog(FogUniforms uniforms, const FogMaps& maps,
                                           std::span<const Float4> previous, bool filter);

[[nodiscard]] Float4 sample_fog_volume(std::span<const Float4> fog,
                                       const std::array<std::uint32_t, 3>& size,
                                       const Float4& volumetric_fog, std::array<float, 2> uv,
                                       float view_depth);

[[nodiscard]] Float3 fog_sky(std::span<const Float4> fog, const std::array<std::uint32_t, 3>& size,
                             const Float4& volumetric_fog, std::array<float, 2> uv,
                             const Float3& sky);

struct FogSkyUniforms {
    Float4 volumetric_fog{};
    Float4 volume{};
    Float4 screen{};
};
[[nodiscard]] FogSkyUniforms fog_sky_uniforms(const MeshSceneUniforms& lights);

}
