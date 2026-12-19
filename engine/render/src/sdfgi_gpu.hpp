
#pragma once

#include "sdfgi.hpp"

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] inline bool uses_sdfgi(const Scene3D& scene) {
    return scene.method == RenderMethod::ForwardPlus && scene.sdfgi.enabled && !scene.capture;
}

inline constexpr std::uint32_t kSdfgiThreads = 64;
inline constexpr std::uint32_t kSdfgiGroupsAcross = 65536 / kSdfgiThreads;

inline constexpr std::uint32_t kSdfgiItemCascade = 16;
inline constexpr std::uint32_t kSdfgiItemLights = kSdfgiItemCascade * kMaxSdfgiCascades;
inline constexpr std::uint32_t kSdfgiItemLight = 16;
inline constexpr std::uint32_t kSdfgiProbeCount =
    kSdfgiProbeAxis * kSdfgiProbeAxis * kSdfgiProbeAxis;
inline constexpr std::uint32_t kSdfgiProbeImageTexels =
    (kSdfgiOctSize + 2) * kSdfgiProbeAxis * kSdfgiProbeAxis * (kSdfgiOctSize + 2) * kSdfgiProbeAxis;

enum class SdfgiPass : std::uint8_t {
    Clear = 0,
    Resolve = 1,
    EdtInit = 2,
    Edt = 3,
    Store = 4,
    Occlusion = 5,
    OcclusionStore = 6,
    Light = 7,
    LightMerge = 8,
    LightGather = 9,
    Integrate = 10,
    ProbeStore = 11,
    ScrollCopy = 12,
    ScrollMove = 13,
};
enum class SdfgiBuffer : std::uint8_t {
    Cells = 0,
    Fields = 1,
    Probes = 2,
    History = 3,
    Scratch = 4
};
inline constexpr std::uint32_t kSdfgiFlagOcclusion = 1;
inline constexpr std::uint32_t kSdfgiFlagSkyLight = 2;

struct SdfgiUniforms {
    std::array<std::uint32_t, 4> step{};
    std::array<std::uint32_t, 4> grid{};
    std::array<std::uint32_t, 4> probes{};
    std::array<std::int32_t, 4> shift{};
    std::array<std::uint32_t, 4> range{};
    Float4 params{};
    Float4 ambient{};
    std::array<Float4, 3> sky_rows{};
};
static_assert(sizeof(SdfgiUniforms) == 160);

struct SdfgiVoxelizeUniforms {
    std::array<Float4, 3> model_rows{};
    std::array<Float4, 3> normal_rows{};
    Float4 albedo{};
    Float4 emission{};
    std::array<std::uint32_t, 4> options{};
    Float4 uv1{};
    Float4 place{};
    std::array<std::uint32_t, 4> work{};
    std::array<std::int32_t, 4> shift{};
};
static_assert(sizeof(SdfgiVoxelizeUniforms) == 208);

struct SdfgiGatherUniforms {
    std::array<Float4, 4> to_world{};
    std::array<Float4, 3> view_rows{};
    Float4 camera{};
    std::array<std::uint32_t, 4> grid{};
    Float4 params{};
};
static_assert(sizeof(SdfgiGatherUniforms) == 160);

struct SdfgiLayout {
    std::uint32_t cascades = 0;
    std::uint32_t size = 0;
    std::uint32_t history_size = 0;
    std::uint32_t cells = 0;
    std::uint32_t fields = 0;
    std::uint32_t probes = 0;
    std::uint32_t history = 0;
    std::uint32_t scratch = 0;
    [[nodiscard]] std::uint32_t cell_count() const { return size * size * size; }
    bool operator==(const SdfgiLayout&) const = default;
};
[[nodiscard]] SdfgiLayout sdfgi_layout(std::uint32_t cascades, std::uint32_t size,
                                       std::uint32_t history_size);

struct SdfgiEnvironment {
    Float3 ambient{};
    bool sky = false;
    std::array<Float3, 3> to_sky{};
    float sky_energy = 1.0F;
    float sky_share = 1.0F;
};

[[nodiscard]] std::vector<std::uint32_t>
sdfgi_items(const SdfgiState& state, const SdfgiLayout& layout, std::span<const SdfgiLight> lights);

struct SdfgiStep {
    enum class Kind : std::uint8_t { Dispatch, Voxelize, CopyCells };
    Kind kind = Kind::Dispatch;
    std::uint32_t cascade = 0;
    SdfgiUniforms uniforms{};
    SdfgiVoxelizeUniforms voxelize{};
};

[[nodiscard]] std::vector<SdfgiStep>
sdfgi_steps(const SdfgiState& state, const SdfgiFramePlan& plan, const SdfgiLayout& layout,
            std::uint32_t light_count, const SdfgiEnvironment& environment);

[[nodiscard]] std::array<std::uint32_t, 2> sdfgi_groups(std::uint32_t threads);

[[nodiscard]] SdfgiVoxelizeUniforms
sdfgi_voxelize_uniforms(const SdfgiStep& step, const Mat4& model, const Mat4& normal_model,
                        const MeshSurfaceUniforms& surface, const Float4& uv1,
                        std::uint32_t first_index, std::uint32_t index_count);

[[nodiscard]] SdfgiGatherUniforms
sdfgi_gather_uniforms(const SdfgiState& state, const Float3& camera, const RayShadowFrame& frame);

}
