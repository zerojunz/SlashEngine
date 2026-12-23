#pragma once

#include "slash/render/device.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kHzbThreads = 8U;
inline constexpr std::uint32_t kHzbMaxLevels = 16U;
inline constexpr std::uint32_t kHzbOddWidth = 1U << 0U;
inline constexpr std::uint32_t kHzbOddHeight = 1U << 1U;

struct HzbUniforms {
    std::array<std::uint32_t, 4> dims{};
    std::array<std::uint32_t, 4> offsets{};
};
static_assert(sizeof(HzbUniforms) == 32);

struct HzbPyramidView {
    std::span<const float> data;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t levels = 0;
    std::array<std::uint32_t, kHzbMaxLevels> offsets{};
};

[[nodiscard]] constexpr std::uint32_t hzb_dispatch_groups(std::uint32_t extent) noexcept {
    return (extent + kHzbThreads - 1U) / kHzbThreads;
}

[[nodiscard]] constexpr std::uint32_t hzb_mip_levels(std::uint32_t width,
                                                     std::uint32_t height) noexcept {
    std::uint32_t largest = std::max(width, height);
    if (largest == 0U) {
        return 0U;
    }
    std::uint32_t levels = 1U;
    while (largest > 1U && levels < kHzbMaxLevels) {
        largest >>= 1U;
        ++levels;
    }
    return levels;
}

[[nodiscard]] constexpr std::array<std::uint32_t, 2>
hzb_level_size(std::uint32_t width, std::uint32_t height, std::uint32_t level) noexcept {
    if (width == 0U || height == 0U) {
        return {0U, 0U};
    }
    return {std::max(1U, width >> level), std::max(1U, height >> level)};
}

[[nodiscard]] constexpr std::array<std::uint32_t, kHzbMaxLevels>
hzb_level_offsets(std::uint32_t width, std::uint32_t height) noexcept {
    std::array<std::uint32_t, kHzbMaxLevels> offsets{};
    const std::uint32_t levels = hzb_mip_levels(width, height);
    std::uint32_t cursor = 0U;
    for (std::uint32_t level = 0U; level < levels; ++level) {
        offsets.at(level) = cursor;
        const auto size = hzb_level_size(width, height, level);
        cursor += size[0] * size[1];
    }
    return offsets;
}

[[nodiscard]] constexpr std::uint64_t hzb_pyramid_words(std::uint32_t width,
                                                        std::uint32_t height) noexcept {
    const std::uint32_t levels = hzb_mip_levels(width, height);
    std::uint64_t total = 0U;
    for (std::uint32_t level = 0U; level < levels; ++level) {
        const auto size = hzb_level_size(width, height, level);
        total += std::uint64_t{size[0]} * size[1];
    }
    return total;
}

[[nodiscard]] constexpr std::uint32_t hzb_reduce_flags(std::uint32_t src_width,
                                                       std::uint32_t src_height) noexcept {
    std::uint32_t flags = 0U;
    if (src_width > 1U && (src_width & 1U) != 0U) {
        flags |= kHzbOddWidth;
    }
    if (src_height > 1U && (src_height & 1U) != 0U) {
        flags |= kHzbOddHeight;
    }
    return flags;
}

[[nodiscard]] constexpr HzbUniforms make_hzb_copy_uniforms(std::uint32_t width,
                                                           std::uint32_t height) noexcept {
    return {.dims = {width, height, width, height}, .offsets = {0U, 0U, 0U, 0U}};
}

[[nodiscard]] constexpr HzbUniforms
make_hzb_reduce_uniforms(std::uint32_t width, std::uint32_t height,
                         const std::array<std::uint32_t, kHzbMaxLevels>& offsets,
                         std::uint32_t dst_level) noexcept {
    const auto src = hzb_level_size(width, height, dst_level - 1U);
    const auto dst = hzb_level_size(width, height, dst_level);
    return {.dims = {src[0], src[1], dst[0], dst[1]},
            .offsets = {offsets.at(dst_level - 1U), offsets.at(dst_level), 1U,
                        hzb_reduce_flags(src[0], src[1])}};
}

void build_hzb_cpu(std::span<const float> depth, std::uint32_t width, std::uint32_t height,
                   std::vector<float>& out);

[[nodiscard]] bool hzb_aabb_occluded(const Mat4& model, const Mat4& vp,
                                     const std::array<float, 3>& low,
                                     const std::array<float, 3>& high,
                                     const HzbPyramidView& hzb) noexcept;

[[nodiscard]] std::size_t software_hzb_history_count(const RenderDevice& device) noexcept;

}
