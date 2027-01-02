#pragma once

#include "mesh_shading.hpp"
#include "sky_shading.hpp"

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::render::detail {

struct PathDraw {
    MeshSurfaceUniforms surface;
    CullMode cull = CullMode::Back;
    ShadowCasting shadows = ShadowCasting::On;
    std::uint32_t layers = 1;
    std::uint32_t surface_id = 0;
    bool alpha_tested = false;
};

struct PathTriangle {
    std::array<std::uint32_t, 3> corners{};
    std::uint32_t draw = 0;
};

struct PathNode {
    Float3 low{};
    Float3 high{};
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

struct PathLight {
    MeshLightUniforms uniforms;
    bool shadow = false;
    float shadow_opacity = 1.0F;
    std::uint32_t caster_mask = 0xFFFFFFFFU;
};

struct PathMesh {
    const MeshDraw* draw = nullptr;
    std::span<const Vertex3D> vertices;
    std::span<const std::uint32_t> triangles;
};

struct PathScene {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t bounces = 0;
    std::vector<MeshCorner> corners;
    std::vector<PathTriangle> triangles;
    std::vector<PathDraw> draws;
    std::vector<PathNode> nodes;
    std::vector<PathLight> lights;
    std::array<double, 16> to_world{};
    bool sky = false;
    SkyUniforms sky_uniforms;
    Float4 clear{};
    bool environment_sky = false;
    SkyUniforms environment_uniforms;
    std::array<Float3, 3> to_sky{};
    float environment_scale = 1.0F;
    float sky_share = 1.0F;
    Float3 ambient{};
};

[[nodiscard]] PathScene build_path_scene(const Scene3D& scene, std::span<const PathMesh> meshes,
                                         std::uint32_t width, std::uint32_t height,
                                         const Float4& clear);

[[nodiscard]] std::uint64_t path_scene_key(const PathScene& scene);

class PathTextures {
public:
    PathTextures() = default;
    PathTextures(const PathTextures&) = delete;
    PathTextures& operator=(const PathTextures&) = delete;
    PathTextures(PathTextures&&) = delete;
    PathTextures& operator=(PathTextures&&) = delete;
    virtual ~PathTextures() = default;

    [[nodiscard]] virtual Float4 sample(std::size_t draw, std::size_t slot,
                                        std::array<float, 2> uv) const = 0;
    [[nodiscard]] virtual Float4 sky(bool radiance, std::array<float, 2> coords) const = 0;
};

void trace_paths(const PathScene& scene, const PathTextures& textures, std::uint32_t first,
                 std::uint32_t samples, std::span<float> sums, jobs::Pool* pool);

[[nodiscard]] Float3 path_reflection_ray(const Float3& n, const Float3& v, float roughness,
                                         float u1, float u2);

[[nodiscard]] std::optional<Float3> path_reflection(const PathScene& scene,
                                                    const PathTextures& textures,
                                                    const Float3& origin, const Float3& direction,
                                                    std::uint32_t seed);

[[nodiscard]] Float3 path_environment(const PathScene& scene, const PathTextures& textures,
                                      const Float3& direction);

struct PathHit {
    std::uint32_t triangle = 0;
    float distance = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
};
[[nodiscard]] std::optional<PathHit> path_hit(const PathScene& scene, const Float3& origin,
                                              const Float3& direction, float distance);

[[nodiscard]] bool path_blocked(const PathScene& scene, const PathTextures* textures,
                                const Float3& origin, const Float3& direction, float distance,
                                std::uint32_t caster_mask, std::uint32_t seed);

[[nodiscard]] std::optional<PathSurface> path_surface_at(const PathScene& scene,
                                                         const PathTextures& textures,
                                                         std::size_t triangle, float u, float v,
                                                         bool front);

}
