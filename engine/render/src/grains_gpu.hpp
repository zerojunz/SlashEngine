
#pragma once

#include "slash/core/result.hpp"
#include "slash/render/grains.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kGrainThreads = 64;
inline constexpr std::uint32_t kMaxGpuGrains = 65536;

struct GrainsUniforms {
    std::array<std::uint32_t, 4> counts{};
    std::array<float, 4> solve{};
    std::array<float, 4> more{};
    std::array<std::array<float, 4>, 3> place{};
    std::array<std::array<float, 4>, 3> unplace{};
    std::array<float, 4> half{};
};
static_assert(sizeof(GrainsUniforms) == 160);

struct GrainsWords {
    std::vector<std::array<float, 4>> fixed;
    std::vector<std::uint32_t> neighbors;
    std::vector<std::uint32_t> links;
    GrainsUniforms uniforms;
};

[[nodiscard]] Result<GrainsWords> grains_words(const GrainsSolveDesc& desc);

[[nodiscard]] std::array<std::uint32_t, 2> grain_groups(std::uint32_t count);

}
