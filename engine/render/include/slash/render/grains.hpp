#pragma once

#include <array>
#include <cstdint>
#include <vector>

// Glued grains' solver passes on a device (RenderDevice::solve_grains): one substep's iterations
// of shaders/grains.hlsl, a thread a grain, which world::step_grains hands a device for big bodies.
// solve_grains is the CPU twin every device without them runs.
namespace slash::render {

// A grain's phase in GrainsSolveDesc::places' w.
inline constexpr float kGrainFree = 0.0F;
inline constexpr float kGrainAttached = 1.0F;
inline constexpr float kGrainDormant = 2.0F;
// The most neighbors a grain keeps.
inline constexpr std::uint32_t kGrainNeighbors = 32;

struct GrainsSolveDesc {
    // Where the grains would go, each with its phase in w; the passes move them.
    std::vector<std::array<float, 4>> places;
    // Where each was before the substep, and its attachment's place (w unread): two a grain.
    std::vector<std::array<float, 4>> fixed;
    // Each grain's neighbors: how many, and kGrainNeighbors slots a grain of their indices.
    std::vector<std::uint8_t> neighbor_counts;
    std::vector<std::uint32_t> neighbors;
    // Each grain's links, link_start[i] up to link_start[i + 1] (n + 1 starts): the grain at the
    // other end and the rest length, negative when torn.
    std::vector<std::uint32_t> link_start;
    std::vector<std::uint32_t> link_other;
    std::vector<float> link_rest;
    int iterations = 4;
    bool flat = false;
    float spacing = 0.1F; // twice the radius
    float radius = 0.05F;
    float friction = 0.5F;
    float clumping = 0.0F;
    float glue_stiffness = 1.0F;
    float attach_stiffness = 0.2F;
    // A box the grains stay in: its placement and inverse as rows (x of a point is
    // dot(row.xyz, p) + row.w), and half its size.
    bool bounded = false;
    std::array<std::array<float, 4>, 3> place{};
    std::array<std::array<float, 4>, 3> unplace{};
    std::array<float, 3> half{};
};

// Runs the passes on the CPU, as shaders/grains.hlsl does, and returns where the grains end with
// their phases.
[[nodiscard]] std::vector<std::array<float, 4>> solve_grains(const GrainsSolveDesc& desc);

} // namespace slash::render
