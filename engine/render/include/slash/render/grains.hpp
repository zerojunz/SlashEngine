#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace slash::render {

inline constexpr float kGrainFree = 0.0F;
inline constexpr float kGrainAttached = 1.0F;
inline constexpr float kGrainDormant = 2.0F;
inline constexpr std::uint32_t kGrainNeighbors = 32;

struct GrainsSolveDesc {
    std::vector<std::array<float, 4>> places;
    std::vector<std::array<float, 4>> fixed;
    std::vector<std::uint8_t> neighbor_counts;
    std::vector<std::uint32_t> neighbors;
    std::vector<std::uint32_t> link_start;
    std::vector<std::uint32_t> link_other;
    std::vector<float> link_rest;
    int iterations = 4;
    bool flat = false;
    float spacing = 0.1F;
    float radius = 0.05F;
    float friction = 0.5F;
    float clumping = 0.0F;
    float glue_stiffness = 1.0F;
    float attach_stiffness = 0.2F;
    bool bounded = false;
    std::array<std::array<float, 4>, 3> place{};
    std::array<std::array<float, 4>, 3> unplace{};
    std::array<float, 3> half{};
};

[[nodiscard]] std::vector<std::array<float, 4>> solve_grains(const GrainsSolveDesc& desc);

}
