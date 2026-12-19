#pragma once

#include "ray_shadows.hpp"

#include "slash/core/result.hpp"
#include "slash/render/bake.hpp"
#include "slash/render/mesh.hpp"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace slash::render::detail {

struct VulkanRayOptions {
    VulkanRayOptions();
    VulkanRayOptions(const VulkanRayOptions&) = delete;
    VulkanRayOptions& operator=(const VulkanRayOptions&) = delete;
    VulkanRayOptions(VulkanRayOptions&&) = delete;
    VulkanRayOptions& operator=(VulkanRayOptions&&) = delete;
    ~VulkanRayOptions();

    [[nodiscard]] void* options() const;

private:
    struct Storage;
    std::unique_ptr<Storage> storage_;
};

struct RayTexture {
    SDL_GPUTexture* texture = nullptr;
    bool nearest = false;
    bool repeat = false;
};

struct RayDraw {
    std::uint64_t mesh = 0;
    std::uint64_t version = 0;
    SDL_GPUBuffer* vertices = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    std::uint32_t vertex_count = 0;
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    Mat4 transform{};
    std::uint32_t layers = 0;
    ShadowCasting shadows = ShadowCasting::On;
    CullMode cull = CullMode::Back;
    MeshSurfaceUniforms surface{};
    Mat4 normal_model{};
    Float4 uv1{};
    std::array<RayTexture, 5> textures{};
};

struct RayLighting {
    std::vector<PathLight> lights;
    Float3 ambient{};
    bool sky = false;
    std::array<Float3, 3> to_sky{};
    float sky_energy = 1.0F;
    float sky_share = 1.0F;
};

struct RayPaths {
    std::uint64_t target = 0;
    bool restart = false;
    std::uint32_t first = 0;
    std::uint32_t samples = 0;
    std::uint32_t bounces = 0;
};

struct RayWork {
    std::span<const RayShadowLight> lights;
    std::optional<RayOcclusion> occlusion;
    std::optional<RayReflection> reflection;
    std::optional<RayGI> gi;
    std::optional<RayPaths> paths;
    const RayLighting* lighting = nullptr;
};

struct RayTargets {
    SDL_GPUTexture* depth = nullptr;
    SDL_GPUTexture* normals = nullptr;
    std::array<SDL_GPUTexture*, 6> outputs{};
    SDL_GPUTexture* white = nullptr;
    SDL_GPUTexture* environment = nullptr;
    SDL_GPUTexture* background = nullptr;
};

class GpuRays {
public:
    GpuRays() = default;
    GpuRays(const GpuRays&) = delete;
    GpuRays& operator=(const GpuRays&) = delete;
    GpuRays(GpuRays&&) = delete;
    GpuRays& operator=(GpuRays&&) = delete;
    virtual ~GpuRays() = default;

    virtual Result<void> trace(SDL_GPUCommandBuffer* commands, std::span<const RayDraw> draws,
                               const RayWork& work, const RayShadowFrame& frame,
                               const RayTargets& targets) = 0;

    virtual Result<LightmapTraced> trace_lightmap(const LightmapTrace& trace) = 0;
};

[[nodiscard]] std::unique_ptr<GpuRays> make_vulkan_rays(SDL_GPUDevice* device);
[[nodiscard]] std::unique_ptr<GpuRays> make_metal_rays(SDL_GPUDevice* device);
[[nodiscard]] std::unique_ptr<GpuRays> make_d3d12_rays(SDL_GPUDevice* device);

}
