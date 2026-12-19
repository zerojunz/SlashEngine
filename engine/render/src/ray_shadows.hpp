#pragma once

#include "mesh_shading.hpp"
#include "path_trace.hpp"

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

struct RayShadowLight {
    std::uint32_t slot = 0;
    bool directional = false;
    Float3 position{};
    Float3 toward{};
    float size = 0.0F;
    float opacity = 1.0F;
    std::uint32_t caster_mask = 0xFFFFFFFFU;
};
[[nodiscard]] std::vector<RayShadowLight> ray_shadow_lights(const Scene3D& scene);

struct RayShadowFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t samples = 1;
    std::array<double, 16> to_world{};
    std::array<Float4, 3> view_rows{};
};
[[nodiscard]] RayShadowFrame ray_shadow_frame(const Scene3D& scene, const Mat4& view_projection,
                                              std::uint32_t width, std::uint32_t height);

[[nodiscard]] std::optional<Float3> ray_shadow_origin(const RayShadowFrame& frame, std::uint32_t x,
                                                      std::uint32_t y, float depth,
                                                      const Float3& normal_texel);

struct RaySurface {
    Float3 origin{};
    Float3 normal{};
};
[[nodiscard]] std::optional<RaySurface> ray_surface(const RayShadowFrame& frame, std::uint32_t x,
                                                    std::uint32_t y, float depth,
                                                    const Float3& normal_texel);

struct ShadowRay {
    Float3 direction{};
    float distance = 0.0F;
};
[[nodiscard]] std::optional<ShadowRay> ray_shadow_ray(const RayShadowFrame& frame,
                                                      const RayShadowLight& light,
                                                      const Float3& origin, std::uint32_t x,
                                                      std::uint32_t y, std::uint32_t sample);

[[nodiscard]] std::vector<float>
run_ray_shadows(const PathScene& scene, const PathTextures* textures,
                std::span<const RayShadowLight> lights, const RayShadowFrame& frame,
                std::span<const float> depth, std::span<const float> normals, jobs::Pool* pool);

struct RayOcclusion {
    std::uint32_t samples = 4;
    float radius = 1.0F;
    float intensity = 2.0F;
    float power = 1.5F;
};
[[nodiscard]] std::optional<RayOcclusion> ray_occlusion(const Scene3D& scene);

[[nodiscard]] Float3 occlusion_ray(const Float3& normal, std::uint32_t x, std::uint32_t y,
                                   std::uint32_t width, std::uint32_t sample);

[[nodiscard]] std::vector<float>
run_ray_occlusion(const PathScene& scene, const PathTextures* textures,
                  const RayOcclusion& occlusion, const RayShadowFrame& frame,
                  std::span<const float> depth, std::span<const float> normals, jobs::Pool* pool);

struct RayReflection {
    std::uint32_t samples = 1;
};
[[nodiscard]] std::optional<RayReflection> ray_reflection(const Scene3D& scene);

inline constexpr float kRayReflectionCutoff = 0.7F;

[[nodiscard]] Float3 ray_view(const RayShadowFrame& frame, std::uint32_t x, std::uint32_t y,
                              const Float3& origin);

[[nodiscard]] Float3 reflection_ray(const Float3& normal, const Float3& view, float roughness,
                                    std::uint32_t x, std::uint32_t y, std::uint32_t width,
                                    std::uint32_t sample);

[[nodiscard]] std::vector<float>
run_ray_reflections(const PathScene& scene, const PathTextures& textures,
                    const RayReflection& reflection, const RayShadowFrame& frame,
                    std::span<const float> depth, std::span<const float> normals, jobs::Pool* pool);

struct RayGI {
    std::uint32_t samples = 4;
};
[[nodiscard]] std::optional<RayGI> ray_gi(const Scene3D& scene);

[[nodiscard]] Float3 light_ray(const Float3& normal, std::uint32_t x, std::uint32_t y,
                               std::uint32_t width, std::uint32_t sample);

[[nodiscard]] std::vector<float> run_ray_gi(const PathScene& scene, const PathTextures& textures,
                                            const RayGI& gi, const RayShadowFrame& frame,
                                            std::span<const float> depth,
                                            std::span<const float> normals, jobs::Pool* pool,
                                            bool smooth = true);

}
