#pragma once

#include "gpu_rays.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kRayGroupSize = 8;
inline constexpr std::size_t kRayShadowOutputs = 3;
inline constexpr std::size_t kRayLightPasses = 5;
inline constexpr std::size_t kRayReflectPass = 0;
inline constexpr std::size_t kRayGiPass = 1;
inline constexpr std::size_t kRaySmoothPass = 2;
inline constexpr std::size_t kRayTracePathsPass = 3;
inline constexpr std::size_t kRayAveragePathsPass = 4;
inline constexpr std::size_t kRayLightOutputs = 3;
inline constexpr std::uint32_t kRayTextures = 64;
inline constexpr std::uint32_t kRayNoTexture = 0xFFFFFFFFU;
inline constexpr std::uint8_t kRaySeeMask = 1;
inline constexpr std::uint8_t kRayCastMask = 2;

inline constexpr std::size_t kBakePasses = 5;
inline constexpr std::uint32_t kBakeGroupSize = 64;

struct RayLightUniforms {
    std::array<float, 4> place{};
    std::array<float, 4> params{};
    std::array<std::uint32_t, 4> mask{};
};
struct RayShadowsUniforms {
    std::array<float, 16> to_world{};
    std::array<std::array<float, 4>, 3> view_rows{};
    std::array<std::uint32_t, 4> size{};
    std::array<std::uint32_t, 4> options{};
    std::array<float, 4> occlusion{};
    std::array<RayLightUniforms, kMaxRayShadowLights> lights{};
};
static_assert(sizeof(RayShadowsUniforms) == 64 + 48 + 16 + 16 + 16 + (48 * kMaxRayShadowLights));

struct RayLightFrame {
    std::array<float, 16> to_world{};
    std::array<std::array<float, 4>, 3> view_rows{};
    std::array<std::uint32_t, 4> size{};
    Float4 ambient{};
    std::array<Float4, 3> sky_rows{};
    std::array<std::uint32_t, 4> gi{};
    std::array<std::uint32_t, 4> paths{};
};
static_assert(sizeof(RayLightFrame) == 64 + 48 + 16 + 16 + 48 + 16 + 16);

struct RayDrawRecord {
    Float4 albedo{};
    Float4 emission{};
    Float4 surface{};
    Float4 metallic_channel{};
    Float4 roughness_channel{};
    std::array<std::uint32_t, 4> options{};
    std::array<Float4, 3> normal_rows{};
    Float4 uv1{};
    std::array<std::uint32_t, 4> buffers{};
    std::array<std::uint32_t, 4> textures{};
    std::array<std::uint32_t, 4> more{};
    Float4 look{};
    Float4 look_detail{};
    std::array<std::uint32_t, 4> skin_textures{};
};
static_assert(sizeof(RayDrawRecord) == std::size_t{16} * 16);
struct RayLightRecord {
    Float4 position{};
    Float4 direction{};
    Float4 color{};
    Float4 params{};
    std::array<std::uint32_t, 4> masks{};
    Float4 shadow{};
};
static_assert(sizeof(RayLightRecord) == std::size_t{6} * 16);

struct LightmapParams {
    std::array<std::uint32_t, 4> size{};
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> step{};
    std::array<std::uint32_t, 4> flags{};
    std::array<float, 4> values{};
    std::array<float, 4> more{};
    std::array<std::array<float, 4>, 3> space{};
};
static_assert(sizeof(LightmapParams) == std::size_t{9} * 16);
struct LightmapLightRecord {
    std::array<float, 4> position{};
    std::array<float, 4> direction{};
    std::array<float, 4> color{};
    std::array<float, 4> shape{};
    std::array<float, 4> more{};
};
static_assert(sizeof(LightmapLightRecord) == std::size_t{5} * 16);

[[nodiscard]] std::uint8_t ray_mask(const RayDraw& draw, bool lit);

[[nodiscard]] RayShadowsUniforms
ray_shadows_uniforms(const RayWork& work, const RayShadowFrame& frame, bool every_layer);

class RayTextureTable {
public:
    std::uint32_t index(const RayTexture& texture);
    [[nodiscard]] const std::vector<std::pair<SDL_GPUTexture*, std::size_t>>& used() const {
        return used_;
    }

private:
    std::vector<std::pair<SDL_GPUTexture*, std::size_t>> used_;
};

[[nodiscard]] RayDrawRecord ray_draw_record(const RayDraw& draw, std::uint64_t vertices,
                                            std::uint64_t indices, RayTextureTable& textures);
[[nodiscard]] std::vector<RayLightRecord> ray_light_records(const RayLighting& lighting);
[[nodiscard]] RayLightFrame ray_light_frame(const RayWork& work, const RayShadowFrame& frame,
                                            std::size_t light_count);

struct LightmapInputs {
    std::vector<std::array<float, 4>> probes;
    std::vector<std::array<std::uint32_t, 2>> triangles;
    std::vector<LightmapLightRecord> lights;
    struct Input {
        const void* data = nullptr;
        std::size_t bytes = 0;
    };
    std::array<Input, 10> inputs{};
};
[[nodiscard]] bool lightmap_trace_fits(const LightmapTrace& trace);
void lightmap_inputs(const LightmapTrace& trace, LightmapInputs& out);
[[nodiscard]] std::size_t lightmap_texel_bytes(const LightmapTrace& trace);
[[nodiscard]] std::size_t lightmap_probe_bytes(const LightmapTrace& trace);
Result<void>
run_lightmap_passes(const LightmapTrace& trace, std::size_t light_count,
                    const std::function<Result<void>(std::size_t pass, std::uint32_t count,
                                                     const LightmapParams& params)>& dispatch);
[[nodiscard]] LightmapTraced lightmap_traced(const LightmapTrace& trace, const void* light_source,
                                             const void* accum, const void* probe_sums);

}
