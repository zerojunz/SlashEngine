
#pragma once

#include "slash/core/result.hpp"
#include "slash/render/mesh.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kSkinThreads = 64;
inline constexpr std::uint32_t kSkinWeightWords = 12;
inline constexpr std::uint32_t kSkinShapeWords = 9;

struct SkinUniforms {
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> at{};
};
static_assert(sizeof(SkinUniforms) == 32);

struct SkinWords {
    std::vector<std::uint32_t> rest;
    std::vector<std::uint32_t> weights;
    std::vector<std::uint32_t> shapes;
    std::vector<bool> turns;
    std::uint32_t vertex_count = 0;
    std::uint32_t shape_count = 0;
};

[[nodiscard]] Result<SkinWords> skin_words(const SkinDesc& desc);

[[nodiscard]] SkinUniforms skin_pose(const SkinWords& skin, std::span<const SkinJoint> joints,
                                     std::span<const float> shape_weights,
                                     std::vector<std::uint32_t>& poses);

[[nodiscard]] std::array<std::uint32_t, 2> skin_groups(std::uint32_t count);

}
