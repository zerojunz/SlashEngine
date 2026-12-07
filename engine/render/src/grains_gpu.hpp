// Glued grains' solver passes on the GPU devices: what shaders/grains.hlsl takes (its uniforms and
// the words of its buffers), shared by the GPU and WebGPU devices.

#pragma once

#include "slash/core/result.hpp"
#include "slash/render/grains.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace slash::render::detail {

// grains.hlsl's threads a group; a dispatch's index runs id.x + id.y * 65536.
inline constexpr std::uint32_t kGrainThreads = 64;
// The most grains a device solves at once.
inline constexpr std::uint32_t kMaxGpuGrains = 65536;

// grains.hlsl's Params.
struct GrainsUniforms {
    std::array<std::uint32_t, 4> counts{}; // grains, flat, bounded, neighbor slots a grain
    std::array<float, 4> solve{};          // spacing, friction, clumping, glue stiffness
    std::array<float, 4> more{};           // attachment stiffness, radius
    std::array<std::array<float, 4>, 3> place{};
    std::array<std::array<float, 4>, 3> unplace{};
    std::array<float, 4> half{};
};
static_assert(sizeof(GrainsUniforms) == 160);

// A solve's buffers as the shader reads them.
struct GrainsWords {
    std::vector<std::array<float, 4>> fixed;
    std::vector<std::uint32_t> neighbors; // counts, then the slots
    std::vector<std::uint32_t> links;     // n + 1 starts, then other and rest a link
    GrainsUniforms uniforms;
};

// Checks a solve (its arrays' sizes and indices in range) and lays it out.
[[nodiscard]] Result<GrainsWords> grains_words(const GrainsSolveDesc& desc);

// The groups a dispatch over count grains runs, x then y.
[[nodiscard]] std::array<std::uint32_t, 2> grain_groups(std::uint32_t count);

} // namespace slash::render::detail
