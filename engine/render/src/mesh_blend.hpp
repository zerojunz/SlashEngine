#pragma once

#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

using Float4 = std::array<float, 4>;
using Uint4 = std::array<std::uint32_t, 4>;

inline constexpr std::uint32_t kMeshBlendSlots = 512;
using render::kMaxMeshBlendDirections;
using render::kMaxMeshBlendRefine;
using render::kMaxMeshBlendSteps;

[[nodiscard]] bool uses_mesh_blend(const Scene3D& scene);

[[nodiscard]] bool draws_mesh_blend(const Material3D& material);

struct MeshBlendSearch {
    std::uint32_t directions = 8;
    std::uint32_t steps = 6;
};
[[nodiscard]] MeshBlendSearch mesh_blend_search(const MeshBlendSettings& settings);

struct MeshBlendRecords {
    std::array<Float4, kMeshBlendSlots> params{};
    std::array<Uint4, kMeshBlendSlots> info{};
};
static_assert(sizeof(MeshBlendRecords) == 16384);

struct MeshBlendDraw {
    MeshBlendShading blend;
    std::array<float, 3> low{};
    std::array<float, 3> high{};
};

struct MeshBlendTable {
    MeshBlendRecords records{};
    std::vector<std::uint32_t> slots;
    std::uint32_t used = 0;
    std::uint32_t dropped = 0;
    float largest = 0.0F;
};
[[nodiscard]] MeshBlendTable mesh_blend_table(std::span<const MeshBlendDraw> draws);

[[nodiscard]] MeshBlendDraw mesh_blend_draw(const Material3D& material,
                                            const std::array<float, 3>& low,
                                            const std::array<float, 3>& high,
                                            const Mat4& transform);

struct MeshBlendIdUniforms {
    Uint4 slot{};
};
[[nodiscard]] Float4 mesh_blend_slot_color(std::uint32_t slot);

struct MeshBlendUniforms {
    Uint4 size{};
    Uint4 options{};
    Uint4 frame{};
    Float4 params{};
    Float4 noise{};
    Float4 fade{};
    std::array<Float4, 4> inv_projection{};
    std::array<Float4, 3> inv_view{};
    Float4 projection_w{};
    std::array<Float4, kMaxMeshBlendDirections> directions{};
};
static_assert(sizeof(MeshBlendUniforms) == 480);

[[nodiscard]] MeshBlendUniforms mesh_blend_uniforms(const Scene3D& scene, std::uint32_t width,
                                                    std::uint32_t height, float largest);

[[nodiscard]] std::vector<float> run_mesh_blend(const MeshBlendUniforms& uniforms,
                                                const MeshBlendRecords& records,
                                                std::span<const float> world,
                                                std::span<const float> depth,
                                                std::span<const float> slots);

}
