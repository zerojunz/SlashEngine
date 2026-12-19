// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "checks.hpp"

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace slash::render::detail {

using Float4 = std::array<float, 4>;
using Float3 = std::array<float, 3>;

inline constexpr std::uint32_t kSkyDeband = 1;
inline constexpr std::uint32_t kSkyTexture = 2;
inline constexpr std::uint32_t kSkyLinear = 4;

struct SkyLightUniforms {
    Float4 direction_energy{};
    Float4 color_size{};
    Float4 disk{};
};

struct SkyUniforms {
    std::array<float, 16> orientation{};
    Float4 projection{};
    Float4 pixel{};
    Float4 tonemap{};
    Float4 fog_color{};
    Float4 fog{};
    std::array<Float4, 6> params{};
    std::array<SkyLightUniforms, kMaxSkyLights> lights{};
    Float4 camera{};
    std::array<Float4, 4> clouds{};
    std::array<std::uint32_t, 4> options{};
};
static_assert(sizeof(SkyUniforms) == 528);

[[nodiscard]] bool sky_draws(const Scene3D& scene);

[[nodiscard]] TextureId sky_texture(const Sky3D& sky);

[[nodiscard]] SkyUniforms sky_uniforms(const Scene3D& scene, std::uint32_t width,
                                       std::uint32_t height,
                                       const std::array<float, 2>& jitter = {});

struct SkyRay {
    Float3 eye{};
    std::array<float, 2> coords{};
};
[[nodiscard]] SkyRay sky_ray(const SkyUniforms& uniforms, float x, float y);
[[nodiscard]] SkyRay sky_ray_toward(const Float3& eye);

[[nodiscard]] Float4 shade_sky(const SkyUniforms& uniforms, const SkyRay& ray, const Float4& texel,
                               float x, float y);

inline constexpr std::uint32_t kCubeFaces = 6;

inline constexpr float kRadianceSteps = 1023.0F;

inline constexpr float kRadianceMaxLevel = 5.0F;

inline constexpr std::uint32_t kRadianceSamples = 128;
inline constexpr std::uint32_t kMaxGgxSamples = kRadianceSamples / 4;

[[nodiscard]] std::uint32_t radiance_levels(std::uint32_t size);

[[nodiscard]] Float3 cube_direction(std::uint32_t face, float s, float t);

[[nodiscard]] bool radiance_used(const Scene3D& scene);

[[nodiscard]] SkyUniforms radiance_face_uniforms(const Scene3D& scene, std::uint32_t face);

[[nodiscard]] TextureId radiance_texture(const Scene3D& scene);

struct RadianceUniforms {
    Float4 params{};
    Float4 options{};
    std::array<Float4, kRadianceSamples> samples{};
};
static_assert(sizeof(RadianceUniforms) == 32 + (16 * kRadianceSamples));

[[nodiscard]] RadianceUniforms radiance_uniforms(std::uint32_t size, std::uint32_t levels,
                                                 std::uint32_t level,
                                                 std::uint32_t ggx_samples = 32);

struct RadianceKey {
    SkyUniforms face{};
    TextureId texture = TextureId::None;
    std::uint32_t size = 0;
    std::uint32_t ggx_samples = 0;

    [[nodiscard]] bool operator==(const RadianceKey& other) const;
};
[[nodiscard]] RadianceKey radiance_key(const Scene3D& scene);

struct CubeImage {
    std::uint32_t size = 0;
    std::vector<std::vector<Float4>> levels;

    [[nodiscard]] const Float4& texel(std::uint32_t level, std::uint32_t face, std::uint32_t x,
                                      std::uint32_t y) const;
    [[nodiscard]] Float4 sample(const Float3& direction, float level) const;
};

void cube_mipmaps(CubeImage& cube, bool linear);
[[nodiscard]] CubeImage filter_cube(const CubeImage& raw, bool linear,
                                    std::uint32_t ggx_samples = 32);

[[nodiscard]] CubeImage
make_radiance(const Scene3D& scene,
              const std::function<Float4(const std::array<float, 2>&)>& texel);

template <typename Known>
[[nodiscard]] Result<void> check_sky(const Scene3D& scene, const Known& known) {
    const Sky3D& sky = scene.sky;
    if (static_cast<std::size_t>(sky.kind) > static_cast<std::size_t>(SkyKind::Atmosphere)) {
        return make_error(ErrorCode::InvalidArgument, "a scene's sky kind is one of six");
    }
    if (sky.lights.size() > kMaxSkyLights) {
        return make_error(ErrorCode::InvalidArgument,
                          "a sky shows at most " + std::to_string(kMaxSkyLights) + " lights, not " +
                              std::to_string(sky.lights.size()));
    }
    const ProceduralSky& p = sky.procedural;
    const PhysicalSky& ph = sky.physical;
    const Fog3D& fog = scene.fog;
    for (const float value : {sky.energy,
                              sky.custom_fov,
                              p.sky_curve,
                              p.sky_energy_multiplier,
                              p.ground_curve,
                              p.ground_energy_multiplier,
                              p.sun_angle_max,
                              p.sun_curve,
                              p.energy_multiplier,
                              ph.rayleigh_coefficient,
                              ph.mie_coefficient,
                              ph.mie_eccentricity,
                              ph.turbidity,
                              ph.sun_disk_scale,
                              ph.energy_multiplier,
                              sky.panorama.energy_multiplier,
                              fog.light_energy,
                              fog.sun_scatter,
                              fog.density,
                              fog.aerial_perspective,
                              fog.sky_affect,
                              fog.height,
                              fog.height_density,
                              fog.depth_curve,
                              fog.depth_begin,
                              fog.depth_end,
                              scene.radiance.ambient_mix}) {
        if (!std::isfinite(value)) {
            return make_error(ErrorCode::InvalidArgument,
                              "a scene's sky and fog numbers are finite");
        }
    }
    const AtmosphereSky& a = sky.atmosphere;
    const Clouds3D& c = sky.clouds;
    for (const float value : {a.planet_radius,
                              a.atmosphere_height,
                              a.altitude,
                              a.rayleigh_scattering[0],
                              a.rayleigh_scattering[1],
                              a.rayleigh_scattering[2],
                              a.rayleigh_scale,
                              a.rayleigh_height,
                              a.mie_scattering,
                              a.mie_absorption,
                              a.mie_anisotropy,
                              a.mie_height,
                              a.ozone_absorption[0],
                              a.ozone_absorption[1],
                              a.ozone_absorption[2],
                              a.ozone_scale,
                              a.ground_albedo[0],
                              a.ground_albedo[1],
                              a.ground_albedo[2],
                              a.multi_scattering,
                              a.sun_disk_scale,
                              a.energy_multiplier,
                              c.bottom,
                              c.thickness,
                              c.coverage,
                              c.density,
                              c.albedo[0],
                              c.albedo[1],
                              c.albedo[2],
                              c.ambient,
                              c.anisotropy,
                              c.scale,
                              c.detail,
                              c.wind[0],
                              c.wind[1],
                              c.distance,
                              sky.time,
                              sky.origin[0],
                              sky.origin[1],
                              sky.origin[2]}) {
        if (!std::isfinite(value)) {
            return make_error(ErrorCode::InvalidArgument,
                              "a scene's atmosphere and cloud numbers are finite");
        }
    }
    if (const TextureId texture = sky_texture(sky); texture != TextureId::None && !known(texture)) {
        return unknown_texture(texture);
    }
    const Radiance3D& radiance = scene.radiance;
    if (static_cast<std::size_t>(radiance.kind) > static_cast<std::size_t>(SkyKind::Atmosphere)) {
        return make_error(ErrorCode::InvalidArgument, "a scene's radiance kind is one of six");
    }
    if (radiance.size < 32 || radiance.size > 2048 || (radiance.size & (radiance.size - 1)) != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "a radiance's size is a power of two from 32 to 2048, not " +
                              std::to_string(radiance.size));
    }
    if (radiance.ggx_samples < 1 || radiance.ggx_samples > kMaxGgxSamples) {
        return make_error(ErrorCode::InvalidArgument, "a radiance's ggx_samples are from 1 to " +
                                                          std::to_string(kMaxGgxSamples) +
                                                          ", not " +
                                                          std::to_string(radiance.ggx_samples));
    }
    if (const TextureId texture = radiance_texture(scene);
        texture != TextureId::None && !known(texture)) {
        return unknown_texture(texture);
    }
    return {};
}

}
