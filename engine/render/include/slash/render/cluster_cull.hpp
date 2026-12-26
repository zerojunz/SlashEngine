#pragma once

#include "slash/render/mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace slash::render {

struct ClusterU64 {
    std::uint32_t lo = 0;
    std::uint32_t hi = 0;
};

struct PackedClusterPlane {
    std::array<std::int32_t, 3> normal_q{};
    ClusterU64 offset_q{};
    ClusterU64 err_q{};
};

struct ClusterFixedParams {
    float quant_scale = 1.0F;
    float k = 0.0F;
    float error_to_dist = 0.0F;
    float error_to_dist_q = 0.0F;
    float near_in_local = 0.0F;
    float threshold = 0.0F;
    float scale = 1.0F;
    std::uint32_t plane_count = 0;
    std::uint32_t plane_qp = 16384U;
    std::array<PackedClusterPlane, 6> planes{};
};

[[nodiscard]] constexpr ClusterU64 cluster_u64_add(ClusterU64 a, ClusterU64 b) noexcept {
    const std::uint32_t lo = a.lo + b.lo;
    const std::uint32_t carry = lo < a.lo ? 1U : 0U;
    return {.lo = lo, .hi = a.hi + b.hi + carry};
}

[[nodiscard]] constexpr ClusterU64 cluster_u64_neg(ClusterU64 a) noexcept {
    return cluster_u64_add({.lo = ~a.lo, .hi = ~a.hi}, {.lo = 1U, .hi = 0U});
}

[[nodiscard]] constexpr ClusterU64 cluster_u64_mul(std::uint32_t a, std::uint32_t b) noexcept {
    const std::uint32_t a0 = a & 0xFFFFU;
    const std::uint32_t a1 = a >> 16U;
    const std::uint32_t b0 = b & 0xFFFFU;
    const std::uint32_t b1 = b >> 16U;
    const std::uint32_t p00 = a0 * b0;
    const std::uint32_t p01 = a0 * b1;
    const std::uint32_t p10 = a1 * b0;
    const std::uint32_t p11 = a1 * b1;
    const std::uint32_t mid = (p00 >> 16U) + (p01 & 0xFFFFU) + (p10 & 0xFFFFU);
    const std::uint32_t lo = (p00 & 0xFFFFU) | (mid << 16U);
    const std::uint32_t hi = p11 + (p01 >> 16U) + (p10 >> 16U) + (mid >> 16U);
    return {.lo = lo, .hi = hi};
}

[[nodiscard]] constexpr std::uint32_t cluster_abs_u32(std::int32_t v) noexcept {
    const auto u = static_cast<std::uint32_t>(v);
    return v < 0 ? (0U - u) : u;
}

[[nodiscard]] constexpr ClusterU64 cluster_i64_mul(std::int32_t a, std::int32_t b) noexcept {
    const ClusterU64 p = cluster_u64_mul(cluster_abs_u32(a), cluster_abs_u32(b));
    return ((a < 0) != (b < 0)) ? cluster_u64_neg(p) : p;
}

[[nodiscard]] constexpr bool cluster_u64_ge(ClusterU64 a, ClusterU64 b) noexcept {
    return a.hi > b.hi || (a.hi == b.hi && a.lo >= b.lo);
}

[[nodiscard]] constexpr bool cluster_u64_le(ClusterU64 a, ClusterU64 b) noexcept {
    return a.hi < b.hi || (a.hi == b.hi && a.lo <= b.lo);
}

[[nodiscard]] constexpr bool cluster_i64_lt(ClusterU64 a, ClusterU64 b) noexcept {
    const std::uint32_t ah = a.hi ^ 0x80000000U;
    const std::uint32_t bh = b.hi ^ 0x80000000U;
    return ah < bh || (ah == bh && a.lo < b.lo);
}

[[nodiscard]] inline std::int32_t cluster_quant_i32(float value, float quant_scale) noexcept {
    const float clamped = std::clamp(value * quant_scale, -134217728.0F, 134217728.0F);
    return std::isfinite(clamped) ? static_cast<std::int32_t>(clamped) : 0;
}

[[nodiscard]] inline float choose_cluster_quant_scale(double max_extent) noexcept {
    if (!(max_extent > 0.0) || !std::isfinite(max_extent)) {
        return 1.0F;
    }
    int exp = 0;
    (void)std::frexp(max_extent, &exp);
    const int shift = std::clamp(27 - exp, -126, 30);
    return std::ldexp(1.0F, shift);
}

[[nodiscard]] inline double cluster_draw_max_extent(double mesh_max_extent,
                                                    const std::array<float, 3>& camera) noexcept {
    const double base =
        (mesh_max_extent > 0.0 && std::isfinite(mesh_max_extent)) ? mesh_max_extent : 0.0;
    double max_cam = 0.0;
    for (const float c : camera) {
        const double a = std::abs(static_cast<double>(c));
        if (std::isfinite(a)) {
            max_cam = std::max(max_cam, a);
        }
    }
    return base + max_cam;
}

[[nodiscard]] ClusterFixedParams
make_cluster_fixed_params(const std::array<float, 3>& camera, float projection, float height,
                          float near_plane, float threshold, float scale, double max_extent,
                          std::span<const std::array<float, 4>> planes = {}) noexcept;

inline constexpr std::uint32_t kClusterFeedbackUsed = 1U << 0U;
inline constexpr std::uint32_t kClusterFeedbackWanted = 1U << 1U;
inline constexpr std::uint32_t kClusterFeedbackPriorityShift = 2U;
inline constexpr std::uint32_t kClusterFeedbackMaxPriority = 0x3FFFFFFFU;

[[nodiscard]] constexpr std::uint32_t merge_cluster_feedback(std::uint32_t a,
                                                             std::uint32_t b) noexcept {
    const std::uint32_t flags = (a | b) & (kClusterFeedbackUsed | kClusterFeedbackWanted);
    const std::uint32_t pa = a >> kClusterFeedbackPriorityShift;
    const std::uint32_t pb = b >> kClusterFeedbackPriorityShift;
    return flags | ((pa > pb ? pa : pb) << kClusterFeedbackPriorityShift);
}

[[nodiscard]] std::uint32_t cluster_group_feedback(const std::array<float, 3>& center, float radius,
                                                   float error, bool resident,
                                                   const std::array<float, 3>& camera,
                                                   const ClusterFixedParams& params) noexcept;

[[nodiscard]] bool cluster_group_fine(const std::array<float, 3>& center, float radius, float error,
                                      const std::array<float, 3>& camera,
                                      const ClusterFixedParams& params) noexcept;

[[nodiscard]] bool cluster_sphere_cone_culled(const std::array<float, 3>& center, float radius,
                                              const std::array<float, 3>& cone_apex,
                                              const std::array<float, 3>& cone_axis,
                                              float cone_cutoff, const std::array<float, 3>& camera,
                                              const ClusterFixedParams& params,
                                              bool cull_back_faces) noexcept;

}
