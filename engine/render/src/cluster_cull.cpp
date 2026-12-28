#include "cluster_cull.hpp"

#include "checks.hpp"
#include "cluster_shadow.hpp"
#include "mesh_shading.hpp"

#include "slash/core/bits.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

namespace slash::render {

namespace {

constexpr float kMaxQuantCoord = 134217728.0F;
constexpr float kMaxQFloat = 536870912.0F;
constexpr std::uint32_t kMaxQ = 536870912U;
constexpr float kRootError = 3.4e38F;
constexpr double kMaxPlaneOffsetQ64 = 2305843009213693952.0;

std::uint32_t word_of(float value) noexcept {
    return slash::bit_cast<std::uint32_t>(value);
}

float float_of(std::uint32_t word) noexcept {
    return slash::bit_cast<float>(word);
}

bool is_non_pos_or_subnormal(float value) noexcept {
    const auto bits = slash::bit_cast<std::uint32_t>(value);
    return (bits & 0x7F800000U) == 0U || (bits & 0x80000000U) != 0U;
}

float ftz_f32(float value) noexcept {
    const auto bits = slash::bit_cast<std::uint32_t>(value);
    return (bits & 0x7F800000U) == 0U ? 0.0F : value;
}

std::int32_t int_of(std::uint32_t word) noexcept {
    return slash::bit_cast<std::int32_t>(word);
}

ClusterU64 i64_to_u64(std::int64_t value) noexcept {
    const auto bits = static_cast<std::uint64_t>(value);
    return {.lo = static_cast<std::uint32_t>(bits & 0xFFFFFFFFULL),
            .hi = static_cast<std::uint32_t>(bits >> 32U)};
}

std::uint32_t choose_plane_qp(std::span<const std::array<float, 4>> planes, float scale) noexcept {
    double max_n = 0.0;
    const double inv_scale = scale > 0.0F ? 1.0 / static_cast<double>(scale) : 1.0;
    for (std::size_t p = 0; p < planes.size() && p < 6; ++p) {
        double plane_max = 0.0;
        bool valid = true;
        for (std::size_t i = 0; i < 3; ++i) {
            const double n = std::abs(static_cast<double>(planes[p][i]) * inv_scale);
            if (!std::isfinite(n)) {
                valid = false;
                break;
            }
            plane_max = std::max(plane_max, n);
        }
        if (valid && plane_max <= 16384.0) {
            max_n = std::max(max_n, plane_max);
        }
    }
    if (max_n <= 1.0) {
        return 16384U;
    }
    int exp = 0;
    (void)std::frexp(max_n, &exp);
    const int shift = std::clamp(14 - exp, 0, 14);
    return 1U << static_cast<std::uint32_t>(shift);
}

bool finite3(const std::array<float, 3>& v) noexcept {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

bool finite4(const std::array<float, 4>& v) noexcept {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) && std::isfinite(v[3]);
}

std::uint32_t u32_msb(std::uint32_t v) noexcept {
    std::uint32_t r = 0U;
    if (v >= 0x10000U) {
        v >>= 16U;
        r += 16U;
    }
    if (v >= 0x100U) {
        v >>= 8U;
        r += 8U;
    }
    if (v >= 0x10U) {
        v >>= 4U;
        r += 4U;
    }
    if (v >= 0x4U) {
        v >>= 2U;
        r += 2U;
    }
    if (v >= 0x2U) {
        r += 1U;
    }
    return r;
}

std::uint32_t isqrt_u64(ClusterU64 n) noexcept {
    std::uint32_t res = 0U;
    std::uint32_t bit = 1U << 28U;
    for (std::uint32_t i = 0U; i < 29U; ++i) {
        const std::uint32_t cand = res | bit;
        if (cluster_u64_ge(n, cluster_u64_mul(cand, cand))) {
            res = cand;
        }
        bit >>= 1U;
    }
    return res;
}

std::uint32_t feedback_ratio_priority(std::uint32_t num, std::uint32_t den) noexcept {
    if (den == 0U) {
        return kClusterFeedbackMaxPriority - 1U;
    }
    if (num == 0U) {
        return 1U;
    }
    const std::uint32_t msb_num = u32_msb(num);
    const std::uint32_t msb_den = u32_msb(den);
    int exp = static_cast<int>(msb_num) - static_cast<int>(msb_den);
    const std::uint32_t shift_num = msb_num < 29U ? (29U - msb_num) : 0U;
    const std::uint32_t rshift_num = msb_num > 29U ? (msb_num - 29U) : 0U;
    const std::uint32_t shift_den = msb_den < 29U ? (29U - msb_den) : 0U;
    const std::uint32_t rshift_den = msb_den > 29U ? (msb_den - 29U) : 0U;
    std::uint32_t num_n = (num << shift_num) >> rshift_num;
    const std::uint32_t den_n = (den << shift_den) >> rshift_den;
    if (num_n < den_n) {
        num_n <<= 1U;
        --exp;
    }
    std::uint32_t rem = num_n - den_n;
    std::uint32_t frac = 0U;
    for (std::uint32_t i = 0U; i < 20U; ++i) {
        rem <<= 1U;
        frac <<= 1U;
        if (rem >= den_n) {
            rem -= den_n;
            frac |= 1U;
        }
    }
    const auto biased = static_cast<std::uint32_t>(std::clamp(exp + 64, 0, 1022));
    const std::uint32_t packed = (biased << 20U) | frac;
    return std::clamp(packed, 1U, kClusterFeedbackMaxPriority - 2U);
}

std::uint32_t group_feedback_words(std::span<const std::uint32_t> groups, std::uint32_t g,
                                   const detail::ClusterCullUniforms& u) noexcept {
    const std::size_t at = static_cast<std::size_t>(g) * detail::kClusterGroupWords;
    const std::array<float, 3> center{float_of(groups[at + 0]), float_of(groups[at + 1]),
                                      float_of(groups[at + 2])};
    float radius = float_of(groups[at + 3]);
    const float error = float_of(groups[at + 4]);
    const bool resident = (groups[at + 5] & 1U) != 0U;
    if ((u.bases[2] & detail::kClusterFlagAllResident) != 0U) {
        return resident ? kClusterFeedbackUsed
                        : (kClusterFeedbackWanted |
                           (kClusterFeedbackMaxPriority << kClusterFeedbackPriorityShift));
    }
    if ((u.bases[2] & detail::kClusterFlagOrtho) != 0U) {
        return detail::cluster_shadow_ortho_feedback(error, resident, u.error_info[0],
                                                     u.error_info[3], u.error_info[1]);
    }
    if (u.view_extra[2] > 1.0F) {
        radius = std::max(radius, 0.0F) * u.view_extra[2];
        if (!std::isfinite(radius)) {
            if (!(error < detail::kClusterRootError)) {
                return resident ? kClusterFeedbackUsed
                                : (kClusterFeedbackWanted |
                                   (kClusterFeedbackMaxPriority << kClusterFeedbackPriorityShift));
            }
            if (is_non_pos_or_subnormal(error)) {
                return 0U;
            }
            return resident ? kClusterFeedbackUsed
                            : (kClusterFeedbackWanted | ((kClusterFeedbackMaxPriority - 1U)
                                                         << kClusterFeedbackPriorityShift));
        }
    }
    const ClusterFixedParams params{
        .quant_scale = u.camera[3],
        .k = u.view_extra[0],
        .error_to_dist = u.error_info[0],
        .error_to_dist_q = u.error_info[1],
        .near_in_local = u.error_info[2],
        .threshold = u.error_info[3],
        .scale = u.view_extra[1],
        .plane_count = u.plane_info[0],
        .plane_qp = u.plane_info[1],
    };
    return cluster_group_feedback(center, radius, error, resident,
                                  {u.camera[0], u.camera[1], u.camera[2]}, params);
}

bool cluster_culled_words(std::span<const std::uint32_t> clusters, std::uint32_t c,
                          const detail::ClusterCullUniforms& u, bool cull_back_faces) noexcept {
    const std::size_t at = static_cast<std::size_t>(c) * detail::kClusterDescWords;
    const std::array<float, 3> center{float_of(clusters[at + 2]), float_of(clusters[at + 3]),
                                      float_of(clusters[at + 4])};
    const float radius = float_of(clusters[at + 5]);
    const std::array<float, 3> apex{float_of(clusters[at + 6]), float_of(clusters[at + 7]),
                                    float_of(clusters[at + 8])};
    const std::array<float, 3> axis{float_of(clusters[at + 9]), float_of(clusters[at + 10]),
                                    float_of(clusters[at + 11])};
    const float cutoff = float_of(clusters[at + 12]);
    ClusterFixedParams params{
        .quant_scale = u.camera[3],
        .k = u.view_extra[0],
        .error_to_dist = u.error_info[0],
        .error_to_dist_q = u.error_info[1],
        .near_in_local = u.error_info[2],
        .threshold = u.error_info[3],
        .scale = u.view_extra[1],
        .plane_count = std::min(u.plane_info[0], 6U),
        .plane_qp = u.plane_info[1],
    };
    for (std::uint32_t p = 0; p < params.plane_count; ++p) {
        params.planes.at(p) = {
            .normal_q = {u.planes.at(p).normal_q[0], u.planes.at(p).normal_q[1],
                         u.planes.at(p).normal_q[2]},
            .offset_q = {.lo = u.planes.at(p).offset_q[0], .hi = u.planes.at(p).offset_q[1]},
            .err_q = {.lo = u.planes.at(p).offset_q[2], .hi = u.planes.at(p).offset_q[3]},
        };
    }
    return cluster_sphere_cone_culled(center, radius, apex, axis, cutoff,
                                      {u.camera[0], u.camera[1], u.camera[2]}, params,
                                      cull_back_faces);
}

}

ClusterFixedParams
make_cluster_fixed_params(const std::array<float, 3>& /*camera*/, float projection, float height,
                          float near_plane, float threshold, float scale, double max_extent,
                          std::span<const std::array<float, 4>> planes) noexcept {
    ClusterFixedParams params;
    params.k = ftz_f32((projection * 0.5F) * height);
    params.error_to_dist =
        !is_non_pos_or_subnormal(threshold) ? ftz_f32(params.k / threshold) : 0.0F;
    params.near_in_local = !is_non_pos_or_subnormal(scale) ? ftz_f32(near_plane / scale) : 0.0F;
    params.threshold = ftz_f32(threshold);
    params.scale = ftz_f32(scale);
    params.quant_scale = choose_cluster_quant_scale(max_extent);
    params.error_to_dist_q = ftz_f32(params.error_to_dist * params.quant_scale);
    const std::size_t count = std::min<std::size_t>(planes.size(), 6);
    if (count > 0 && scale > 0.0F && std::isfinite(scale)) {
        params.plane_qp = choose_plane_qp(planes.first(count), scale);
        const auto qp_d = static_cast<double>(params.plane_qp);
        const auto qs_d = static_cast<double>(params.quant_scale);
        const double inv_scale = 1.0 / static_cast<double>(scale);
        const double c_max_q =
            (max_extent > 0.0 && std::isfinite(max_extent))
                ? std::min(max_extent * qs_d, static_cast<double>(kMaxQuantCoord))
                : static_cast<double>(kMaxQuantCoord);
        std::uint32_t out_count = 0;
        for (std::size_t p = 0; p < count; ++p) {
            const std::array<float, 4>& plane = planes[p];
            if (!finite4(plane)) {
                continue;
            }
            std::array<std::int32_t, 3> n_q{};
            double delta_n_sum = 0.0;
            double abs_n_sum = 0.0;
            bool skip = false;
            for (std::size_t i = 0; i < 3; ++i) {
                const double scaled = static_cast<double>(plane.at(i)) * inv_scale;
                const double qv_d = scaled * qp_d;
                const double qv_r = std::round(qv_d);
                if (!std::isfinite(qv_r) || std::abs(qv_r) > 32767.0) {
                    skip = true;
                    break;
                }
                n_q.at(i) = static_cast<std::int32_t>(qv_r);
                delta_n_sum += std::abs(qv_d - qv_r);
                abs_n_sum += std::abs(qv_r);
            }
            if (skip) {
                continue;
            }
            const double w_scaled = static_cast<double>(plane[3]) * inv_scale;
            if (!std::isfinite(w_scaled)) {
                continue;
            }
            const double w_raw = w_scaled * qp_d * qs_d;
            if (!std::isfinite(w_raw)) {
                continue;
            }
            const double w_q = std::clamp(w_raw, -kMaxPlaneOffsetQ64, kMaxPlaneOffsetQ64);
            const auto w_i64 = static_cast<std::int64_t>(w_q);
            const double err_d = (delta_n_sum * c_max_q) + abs_n_sum + 1.0 + qp_d;
            if (!std::isfinite(err_d) || err_d > kMaxPlaneOffsetQ64) {
                continue;
            }
            const auto err_u64 = static_cast<std::uint64_t>(std::max(std::ceil(err_d), 0.0));
            params.planes.at(out_count++) = {
                .normal_q = n_q,
                .offset_q = i64_to_u64(w_i64),
                .err_q = {.lo = static_cast<std::uint32_t>(err_u64 & 0xFFFFFFFFULL),
                          .hi = static_cast<std::uint32_t>(err_u64 >> 32U)},
            };
        }
        params.plane_count = out_count;
    }
    return params;
}

std::uint32_t cluster_group_feedback(const std::array<float, 3>& center, float radius, float error,
                                     bool resident, const std::array<float, 3>& camera,
                                     const ClusterFixedParams& params) noexcept {
    if (!(error < kRootError)) {
        return resident ? kClusterFeedbackUsed
                        : (kClusterFeedbackWanted |
                           (kClusterFeedbackMaxPriority << kClusterFeedbackPriorityShift));
    }
    if (is_non_pos_or_subnormal(error) || is_non_pos_or_subnormal(params.k) ||
        is_non_pos_or_subnormal(params.scale)) {
        return 0U;
    }
    if (is_non_pos_or_subnormal(params.threshold)) {
        return resident ? kClusterFeedbackUsed
                        : (kClusterFeedbackWanted |
                           ((kClusterFeedbackMaxPriority - 1U) << kClusterFeedbackPriorityShift));
    }
    const float err_dist = ftz_f32(error * params.error_to_dist);
    if (err_dist <= ftz_f32(params.near_in_local)) {
        return 0U;
    }
    const float q = params.quant_scale;
    const std::int32_t ix = cluster_quant_i32(center[0] - camera[0], q);
    const std::int32_t iy = cluster_quant_i32(center[1] - camera[1], q);
    const std::int32_t iz = cluster_quant_i32(center[2] - camera[2], q);
    const float rq_f = ftz_f32(std::max(radius, 0.0F) * q);
    const float eq_f = ftz_f32(error * params.error_to_dist_q);
    if (!(rq_f <= kMaxQFloat) || !(eq_f <= kMaxQFloat)) {
        return resident ? kClusterFeedbackUsed
                        : (kClusterFeedbackWanted |
                           ((kClusterFeedbackMaxPriority - 1U) << kClusterFeedbackPriorityShift));
    }
    const auto r_q = static_cast<std::uint32_t>(rq_f);
    const auto e_q = static_cast<std::uint32_t>(eq_f);
    if (r_q > kMaxQ || e_q > kMaxQ || (r_q + e_q) > kMaxQ) {
        return resident ? kClusterFeedbackUsed
                        : (kClusterFeedbackWanted |
                           ((kClusterFeedbackMaxPriority - 1U) << kClusterFeedbackPriorityShift));
    }
    const std::uint32_t req_q = r_q + e_q;
    const std::uint32_t ax = cluster_abs_u32(ix);
    const std::uint32_t ay = cluster_abs_u32(iy);
    const std::uint32_t az = cluster_abs_u32(iz);
    const ClusterU64 d2 = cluster_u64_add(
        cluster_u64_add(cluster_u64_mul(ax, ax), cluster_u64_mul(ay, ay)), cluster_u64_mul(az, az));
    const ClusterU64 req2 = cluster_u64_mul(req_q, req_q);
    if (cluster_u64_ge(d2, req2)) {
        return 0U;
    }
    if (resident) {
        return kClusterFeedbackUsed;
    }
    const std::uint32_t dist_q = isqrt_u64(d2);
    const std::uint32_t raw_denom = dist_q > r_q ? (dist_q - r_q) : 0U;
    const float near_qf = ftz_f32(std::max(params.near_in_local, 0.0F) * q);
    const std::uint32_t near_q =
        near_qf <= kMaxQFloat ? static_cast<std::uint32_t>(near_qf) : kMaxQ;
    const std::uint32_t denom = std::max(raw_denom, near_q);
    const std::uint32_t prio = feedback_ratio_priority(e_q, denom);
    return kClusterFeedbackWanted | (prio << kClusterFeedbackPriorityShift);
}

bool cluster_group_fine(const std::array<float, 3>& center, float radius, float error,
                        const std::array<float, 3>& camera,
                        const ClusterFixedParams& params) noexcept {
    return cluster_group_feedback(center, radius, error, true, camera, params) == 0U;
}

bool cluster_sphere_cone_culled(const std::array<float, 3>& center, float radius,
                                const std::array<float, 3>& cone_apex,
                                const std::array<float, 3>& cone_axis, float cone_cutoff,
                                const std::array<float, 3>& camera,
                                const ClusterFixedParams& params, bool cull_back_faces) noexcept {
    if (params.plane_count > 0 && params.scale > 0.0F) {
        const float q = params.quant_scale;
        const float sx = center[0] * q;
        const float sy = center[1] * q;
        const float sz = center[2] * q;
        const float rq_f = std::max(radius, 0.0F) * q;
        const bool coords_ok = (std::abs(sx) <= kMaxQuantCoord) &&
                               (std::abs(sy) <= kMaxQuantCoord) &&
                               (std::abs(sz) <= kMaxQuantCoord) && (rq_f <= kMaxQFloat);
        if (coords_ok) {
            const auto qcx = static_cast<std::int32_t>(sx);
            const auto qcy = static_cast<std::int32_t>(sy);
            const auto qcz = static_cast<std::int32_t>(sz);
            const auto rad_q = static_cast<std::uint32_t>(rq_f);
            const ClusterU64 base_rad_q64 = cluster_u64_mul(rad_q, params.plane_qp);
            const std::uint32_t count = std::min(params.plane_count, 6U);
            for (std::uint32_t p = 0; p < count; ++p) {
                const PackedClusterPlane& plane = params.planes.at(p);
                const ClusterU64 dot_q64 = cluster_u64_add(
                    cluster_u64_add(cluster_i64_mul(plane.normal_q[0], qcx),
                                    cluster_i64_mul(plane.normal_q[1], qcy)),
                    cluster_u64_add(cluster_i64_mul(plane.normal_q[2], qcz), plane.offset_q));
                const ClusterU64 neg_thresh_q64 =
                    cluster_u64_neg(cluster_u64_add(base_rad_q64, plane.err_q));
                if (cluster_i64_lt(dot_q64, neg_thresh_q64)) {
                    return true;
                }
            }
        }
    }
    if (!cull_back_faces || cone_cutoff >= 1.0F || !std::isfinite(cone_cutoff) ||
        !finite3(cone_axis) || std::abs(cone_axis[0]) > 1.0F || std::abs(cone_axis[1]) > 1.0F ||
        std::abs(cone_axis[2]) > 1.0F) {
        return false;
    }
    const float q = params.quant_scale;
    const float raw_fx = (cone_apex[0] - camera[0]) * q;
    const float raw_fy = (cone_apex[1] - camera[1]) * q;
    const float raw_fz = (cone_apex[2] - camera[2]) * q;
    const bool from_ok = std::isfinite(raw_fx) && std::isfinite(raw_fy) && std::isfinite(raw_fz) &&
                         (std::abs(raw_fx) <= kMaxQuantCoord) &&
                         (std::abs(raw_fy) <= kMaxQuantCoord) &&
                         (std::abs(raw_fz) <= kMaxQuantCoord);
    if (!from_ok) {
        return false;
    }
    const auto fx = static_cast<std::int32_t>(raw_fx);
    const auto fy = static_cast<std::int32_t>(raw_fy);
    const auto fz = static_cast<std::int32_t>(raw_fz);
    if (fx == 0 && fy == 0 && fz == 0) {
        return false;
    }
    const std::uint32_t ufx = cluster_abs_u32(fx);
    const std::uint32_t ufy = cluster_abs_u32(fy);
    const std::uint32_t ufz = cluster_abs_u32(fz);
    std::uint32_t m = std::max(ufx, std::max(ufy, ufz));
    std::uint32_t sh = 0;
    std::uint32_t s = (m >= 0x00400000U) ? 8U : 0U;
    m >>= s;
    sh += s;
    s = (m >= 0x00040000U) ? 4U : 0U;
    m >>= s;
    sh += s;
    s = (m >= 0x00010000U) ? 2U : 0U;
    m >>= s;
    sh += s;
    s = (m >= 0x00008000U) ? 1U : 0U;
    sh += s;
    const std::uint32_t qfx = ufx >> sh;
    const std::uint32_t qfy = ufy >> sh;
    const std::uint32_t qfz = ufz >> sh;
    const std::int32_t sfx =
        fx < 0 ? -static_cast<std::int32_t>(qfx) : static_cast<std::int32_t>(qfx);
    const std::int32_t sfy =
        fy < 0 ? -static_cast<std::int32_t>(qfy) : static_cast<std::int32_t>(qfy);
    const std::int32_t sfz =
        fz < 0 ? -static_cast<std::int32_t>(qfz) : static_cast<std::int32_t>(qfz);
    const auto ax =
        static_cast<std::int32_t>(std::clamp(cone_axis[0] * 16384.0F, -16384.0F, 16384.0F));
    const auto ay =
        static_cast<std::int32_t>(std::clamp(cone_axis[1] * 16384.0F, -16384.0F, 16384.0F));
    const auto az =
        static_cast<std::int32_t>(std::clamp(cone_axis[2] * 16384.0F, -16384.0F, 16384.0F));
    const auto cut_q =
        static_cast<std::int32_t>(std::clamp(cone_cutoff * 16384.0F, -16384.0F, 16384.0F));
    const std::int32_t cut_hi = cut_q + 1;
    if (cut_hi >= 16384) {
        return false;
    }
    const std::uint32_t uax = cluster_abs_u32(ax);
    const std::uint32_t uay = cluster_abs_u32(ay);
    const std::uint32_t uaz = cluster_abs_u32(az);
    const std::uint32_t f_err = (sh > 0U) ? 2U : 1U;
    const std::uint32_t d_err = (qfx + qfy + qfz) + (f_err * (uax + uay + uaz + 3U));
    const std::int32_t d = (sfx * ax) + (sfy * ay) + (sfz * az);
    const std::int32_t d_min = d - static_cast<std::int32_t>(d_err);
    if (cut_hi >= 0) {
        if (d_min <= 0) {
            return false;
        }
        const std::uint32_t mx = qfx + f_err;
        const std::uint32_t my = qfy + f_err;
        const std::uint32_t mz = qfz + f_err;
        const std::uint32_t len_max_sq = (mx * mx) + (my * my) + (mz * mz);
        const auto pos_d = static_cast<std::uint32_t>(d_min);
        const auto pos_cut = static_cast<std::uint32_t>(cut_hi);
        return cluster_u64_ge(cluster_u64_mul(pos_d, pos_d),
                              cluster_u64_mul(pos_cut * pos_cut, len_max_sq));
    }
    if (d_min >= 0) {
        return true;
    }
    const std::uint32_t nx = qfx > f_err ? (qfx - f_err) : 0U;
    const std::uint32_t ny = qfy > f_err ? (qfy - f_err) : 0U;
    const std::uint32_t nz = qfz > f_err ? (qfz - f_err) : 0U;
    const std::uint32_t len_min_sq = (nx * nx) + (ny * ny) + (nz * nz);
    const auto neg_d = static_cast<std::uint32_t>(-d_min);
    const auto neg_cut = static_cast<std::uint32_t>(-cut_hi);
    return cluster_u64_ge(cluster_u64_mul(neg_cut * neg_cut, len_min_sq),
                          cluster_u64_mul(neg_d, neg_d));
}

namespace detail {

Error unknown_cluster_mesh(ClusterMeshId mesh) {
    return make_error(ErrorCode::NotFound,
                      "no cluster mesh " + std::to_string(static_cast<std::uint32_t>(mesh)));
}

Result<void> validate_cluster_mesh_desc(const ClusterMeshDesc& desc) {
    if (desc.groups.empty()) {
        return make_error(ErrorCode::InvalidArgument, "a cluster mesh has at least one group");
    }
    if (desc.clusters.empty()) {
        return make_error(ErrorCode::InvalidArgument, "a cluster mesh has at least one cluster");
    }
    const bool any_nonzero_cluster =
        std::ranges::any_of(desc.clusters, [](const ClusterDesc& c) { return c.index_count > 0U; });
    const bool all_groups_resident =
        std::ranges::all_of(desc.groups, [](const ClusterGroupDesc& g) { return g.resident; });
    if (desc.vertices.empty() && (any_nonzero_cluster || all_groups_resident)) {
        return make_error(ErrorCode::InvalidArgument, "a cluster mesh has at least one vertex");
    }
    if ((desc.indices.empty() && (any_nonzero_cluster || all_groups_resident)) ||
        desc.indices.size() % 3 != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "a cluster mesh has a non-empty multiple of 3 indices");
    }
    if (!desc.indices.empty()) {
        if (auto checked = check_mesh(desc.vertices, desc.indices, {}); !checked) {
            return checked;
        }
    } else if (!desc.vertices.empty()) {
        if (auto checked = check_mesh_vertices(desc.vertices); !checked) {
            return checked;
        }
    }
    constexpr auto max_u32 = static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max());
    static_assert(kMaxClusterCullGroups <= max_u32 / kClusterGroupWords);
    static_assert(kMaxClusterCullClusters <= max_u32 / kClusterDescWords);
    const std::uint64_t group_count = desc.groups.size();
    const std::uint64_t cluster_count = desc.clusters.size();
    if (group_count > kMaxClusterCullGroups) {
        return make_error(ErrorCode::InvalidArgument, "a cluster mesh has too many groups");
    }
    if (cluster_count > kMaxClusterCullClusters) {
        return make_error(ErrorCode::InvalidArgument, "a cluster mesh has too many clusters");
    }
    if (desc.vertices.size_bytes() > kMaxClusterImmutableBytes ||
        desc.indices.size_bytes() > kMaxClusterImmutableBytes ||
        group_count * kClusterGroupWords * sizeof(std::uint32_t) > kMaxClusterImmutableBytes ||
        cluster_count * kClusterDescWords * sizeof(std::uint32_t) > kMaxClusterImmutableBytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "a cluster mesh's buffer exceeds 32-bit byte size");
    }
    const std::uint64_t scratch_words =
        (3ULL * kClusterArgsWords) + (2ULL * group_count) + (5ULL * cluster_count);
    if (scratch_words > max_u32) {
        return make_error(ErrorCode::InvalidArgument,
                          "a cluster mesh's scratch buffer exceeds 32-bit indexing");
    }
    if (!finite3(desc.low) || !finite3(desc.high)) {
        return make_error(ErrorCode::InvalidArgument, "a cluster mesh's bounds are finite");
    }
    for (std::size_t i = 0; i < 3; ++i) {
        if (desc.low.at(i) > desc.high.at(i)) {
            return make_error(ErrorCode::InvalidArgument,
                              "a cluster mesh's bounds low must not exceed high");
        }
    }
    for (std::size_t g = 0; g < desc.groups.size(); ++g) {
        const ClusterGroupDesc& group = desc.groups[g];
        if (!finite3(group.center) || !std::isfinite(group.radius) || group.radius < 0.0F ||
            !std::isfinite(group.error)) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster group " + std::to_string(g) + " has invalid bounds");
        }
    }
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    ranges.reserve(desc.clusters.size());
    std::uint64_t total_indices = 0;
    for (std::size_t c = 0; c < desc.clusters.size(); ++c) {
        const ClusterDesc& cluster = desc.clusters[c];
        if (cluster.first_index > desc.indices.size() ||
            cluster.index_count > desc.indices.size() - cluster.first_index ||
            cluster.index_count % 3 != 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster " + std::to_string(c) + " has an invalid index range");
        }
        if (cluster.group < 0 || static_cast<std::size_t>(cluster.group) >= desc.groups.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster " + std::to_string(c) + " has an invalid group index");
        }
        if (!desc.groups[static_cast<std::size_t>(cluster.group)].resident &&
            cluster.index_count != 0U) {
            return make_error(ErrorCode::InvalidArgument, "non-resident cluster " +
                                                              std::to_string(c) +
                                                              " must have zero index count");
        }
        if (cluster.refined < -1 ||
            (cluster.refined >= 0 &&
             static_cast<std::size_t>(cluster.refined) >= desc.groups.size())) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster " + std::to_string(c) + " has an invalid refined index");
        }
        if (!finite3(cluster.center) || !std::isfinite(cluster.radius) || cluster.radius < 0.0F ||
            !finite3(cluster.cone_apex) || !finite3(cluster.cone_axis) ||
            !std::isfinite(cluster.cone_cutoff)) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster " + std::to_string(c) + " has invalid bounds or cone");
        }
        total_indices += cluster.index_count;
        if (total_indices > desc.indices.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster index counts exceed the mesh index buffer");
        }
        if (cluster.index_count > 0) {
            const std::uint64_t start = cluster.first_index;
            ranges.emplace_back(start, start + cluster.index_count);
        }
    }
    std::ranges::sort(ranges);
    for (std::size_t i = 1; i < ranges.size(); ++i) {
        if (ranges[i].first < ranges[i - 1].second) {
            return make_error(ErrorCode::InvalidArgument, "cluster index ranges must not overlap");
        }
    }
    return {};
}

Result<void> validate_cluster_mesh_page_update(std::uint32_t group_count,
                                               std::uint32_t cluster_count,
                                               std::span<const std::uint32_t> clusters,
                                               const ClusterMeshPageUpdate& update) {
    if (update.group_resident.size() != group_count) {
        return make_error(ErrorCode::InvalidArgument,
                          "cluster page update group_resident size mismatch");
    }
    if (update.cluster_ranges.size() != cluster_count) {
        return make_error(ErrorCode::InvalidArgument,
                          "cluster page update cluster_ranges size mismatch");
    }
    const bool any_nonzero = std::ranges::any_of(
        update.cluster_ranges, [](const ClusterIndexRange& r) { return r.index_count > 0U; });
    if (update.vertices.empty() && any_nonzero) {
        return make_error(ErrorCode::InvalidArgument,
                          "cluster page update needs vertices for non-empty clusters");
    }
    if (update.indices.size() % 3 != 0 || (update.indices.empty() && any_nonzero)) {
        return make_error(ErrorCode::InvalidArgument,
                          "cluster page update has invalid index buffer size");
    }
    if (update.vertices.size_bytes() > kMaxClusterImmutableBytes ||
        update.indices.size_bytes() > kMaxClusterImmutableBytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "cluster page update buffer exceeds 32-bit byte size");
    }
    if (!update.indices.empty()) {
        if (auto checked = check_mesh(update.vertices, update.indices, {}); !checked) {
            return checked;
        }
    } else if (!update.vertices.empty()) {
        if (auto checked = check_mesh_vertices(update.vertices); !checked) {
            return checked;
        }
    }
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    ranges.reserve(cluster_count);
    std::uint64_t total_indices = 0;
    for (std::size_t c = 0; c < cluster_count; ++c) {
        const ClusterIndexRange& r = update.cluster_ranges[c];
        const std::int32_t grp = int_of(clusters[(c * kClusterDescWords) + 14U]);
        if (grp >= 0 && static_cast<std::size_t>(grp) < group_count &&
            update.group_resident[static_cast<std::size_t>(grp)] == 0U && r.index_count != 0U) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster page update non-resident cluster " + std::to_string(c) +
                                  " must have zero index count");
        }
        if (r.first_index > update.indices.size() ||
            r.index_count > update.indices.size() - r.first_index || r.index_count % 3 != 0) {
            return make_error(ErrorCode::InvalidArgument, "cluster page update cluster " +
                                                              std::to_string(c) +
                                                              " has an invalid index range");
        }
        total_indices += r.index_count;
        if (total_indices > update.indices.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster page update index counts exceed buffer size");
        }
        if (r.index_count > 0) {
            ranges.emplace_back(r.first_index,
                                static_cast<std::uint64_t>(r.first_index) + r.index_count);
        }
    }
    std::ranges::sort(ranges);
    for (std::size_t i = 1; i < ranges.size(); ++i) {
        if (ranges[i].first < ranges[i - 1].second) {
            return make_error(ErrorCode::InvalidArgument,
                              "cluster page update index ranges must not overlap");
        }
    }
    return {};
}

void apply_cluster_mesh_page_update(std::span<std::uint32_t> groups,
                                    std::span<std::uint32_t> clusters,
                                    const ClusterMeshPageUpdate& update) noexcept {
    for (std::size_t g = 0; g < update.group_resident.size(); ++g) {
        const std::size_t at = g * kClusterGroupWords;
        groups[at + 5U] = update.group_resident[g] != 0U ? 1U : 0U;
    }
    for (std::size_t c = 0; c < update.cluster_ranges.size(); ++c) {
        const std::size_t at = c * kClusterDescWords;
        clusters[at + 0U] = update.cluster_ranges[c].first_index;
        clusters[at + 1U] = update.cluster_ranges[c].index_count;
    }
}

Result<void> check_cluster_draw_view(const ClusterDrawView& view) {
    if (!finite3(view.camera) || !std::isfinite(view.projection) || !std::isfinite(view.height) ||
        !std::isfinite(view.near) || !std::isfinite(view.threshold) || !std::isfinite(view.scale)) {
        return make_error(ErrorCode::InvalidArgument, "a cluster draw view is finite");
    }
    if (view.plane_count > 6) {
        return make_error(ErrorCode::InvalidArgument,
                          "a cluster draw view has at most 6 frustum planes");
    }
    for (std::uint32_t p = 0; p < view.plane_count; ++p) {
        if (!finite4(view.planes.at(p))) {
            return make_error(ErrorCode::InvalidArgument,
                              "a cluster draw view's frustum planes are finite");
        }
    }
    return {};
}

Bounds resolve_cluster_mesh_bounds(const ClusterMeshDesc& desc) noexcept {
    const std::array<float, 3> zero{};
    const bool has_explicit = desc.low != zero || desc.high != zero;
    if (desc.vertices.empty()) {
        return {.low = desc.low, .high = desc.high};
    }
    Bounds bounds = mesh_bounds(desc.vertices);
    if (has_explicit) {
        for (std::size_t i = 0; i < 3; ++i) {
            bounds.low.at(i) = std::min(bounds.low.at(i), desc.low.at(i));
            bounds.high.at(i) = std::max(bounds.high.at(i), desc.high.at(i));
        }
    }
    return bounds;
}

double cluster_mesh_max_extent(const ClusterMeshDesc& desc) noexcept {
    double extent = 0.0;
    const auto grow = [&](const std::array<float, 3>& p, float pad = 0.0F) {
        const double pad_d = std::max(static_cast<double>(pad), 0.0);
        for (std::size_t i = 0; i < 3; ++i) {
            const double v = std::abs(static_cast<double>(p.at(i))) + pad_d;
            if (std::isfinite(v)) {
                extent = std::max(extent, v);
            }
        }
    };
    for (const ClusterGroupDesc& group : desc.groups) {
        grow(group.center, group.radius);
    }
    for (const ClusterDesc& cluster : desc.clusters) {
        grow(cluster.center, cluster.radius);
        grow(cluster.cone_apex);
    }
    return extent;
}

std::vector<std::uint32_t> pack_cluster_groups(std::span<const ClusterGroupDesc> groups) {
    std::vector<std::uint32_t> words;
    words.reserve(groups.size() * kClusterGroupWords);
    for (const ClusterGroupDesc& group : groups) {
        words.push_back(word_of(group.center[0]));
        words.push_back(word_of(group.center[1]));
        words.push_back(word_of(group.center[2]));
        words.push_back(word_of(group.radius));
        words.push_back(word_of(group.error));
        words.push_back(group.resident ? 1U : 0U);
        words.push_back(0U);
        words.push_back(0U);
    }
    return words;
}

std::vector<std::uint32_t> pack_cluster_descs(std::span<const ClusterDesc> clusters) {
    std::vector<std::uint32_t> words;
    words.reserve(clusters.size() * kClusterDescWords);
    for (const ClusterDesc& cluster : clusters) {
        words.push_back(cluster.first_index);
        words.push_back(cluster.index_count);
        words.push_back(word_of(cluster.center[0]));
        words.push_back(word_of(cluster.center[1]));
        words.push_back(word_of(cluster.center[2]));
        words.push_back(word_of(cluster.radius));
        words.push_back(word_of(cluster.cone_apex[0]));
        words.push_back(word_of(cluster.cone_apex[1]));
        words.push_back(word_of(cluster.cone_apex[2]));
        words.push_back(word_of(cluster.cone_axis[0]));
        words.push_back(word_of(cluster.cone_axis[1]));
        words.push_back(word_of(cluster.cone_axis[2]));
        words.push_back(word_of(cluster.cone_cutoff));
        words.push_back(slash::bit_cast<std::uint32_t>(cluster.refined));
        words.push_back(slash::bit_cast<std::uint32_t>(cluster.group));
        words.push_back(0U);
    }
    return words;
}

ClusterCullUniforms
make_cluster_cull_uniforms(std::uint32_t group_count, std::uint32_t cluster_count,
                           std::uint32_t output_index_capacity, std::uint32_t cut_index_base,
                           std::uint32_t vis_index_base, std::uint32_t scratch_base, bool write_cut,
                           double max_extent, const ClusterDrawView& view) noexcept {
    const std::uint32_t active_planes = view.enable_culling ? std::min(view.plane_count, 6U) : 0U;
    const ClusterFixedParams params = make_cluster_fixed_params(
        view.camera, view.projection, view.height, view.near, view.threshold, view.scale,
        max_extent, std::span(view.planes).first(active_planes));
    std::uint32_t flags = 0U;
    if (view.enable_culling) {
        flags |= kClusterFlagEnableCulling;
    }
    if (view.enable_culling && view.cull_back_faces) {
        flags |= kClusterFlagCullBackFaces;
    }
    if (write_cut) {
        flags |= kClusterFlagWriteCut;
    }
    ClusterCullUniforms out;
    out.counts = {group_count, cluster_count, 0U, output_index_capacity};
    out.bases = {cut_index_base, vis_index_base, flags, scratch_base};
    out.camera = {view.camera[0], view.camera[1], view.camera[2], params.quant_scale};
    out.error_info = {params.error_to_dist, params.error_to_dist_q, params.near_in_local,
                      params.threshold};
    out.plane_info = {params.plane_count, params.plane_qp, 0U, 0U};
    out.view_extra = {params.k, params.scale, 0.0F, 0.0F};
    for (std::uint32_t p = 0; p < params.plane_count; ++p) {
        out.planes.at(p) = {
            .normal_q = {params.planes.at(p).normal_q[0], params.planes.at(p).normal_q[1],
                         params.planes.at(p).normal_q[2], 0},
            .offset_q = {params.planes.at(p).offset_q.lo, params.planes.at(p).offset_q.hi,
                         params.planes.at(p).err_q.lo, params.planes.at(p).err_q.hi},
        };
    }
    return out;
}

void set_cluster_cull_hzb(ClusterCullUniforms& uniforms, std::uint32_t mode, const Mat4& model,
                          const Mat4& vp, std::uint32_t width, std::uint32_t height,
                          std::uint32_t levels,
                          const std::array<std::uint32_t, kHzbMaxLevels>& offsets,
                          std::uint32_t vis2_index_base) noexcept {
    uniforms.hzb_model = model;
    uniforms.hzb_vp = vp;
    uniforms.hzb_dims = {width, height, levels, mode};
    uniforms.hzb_offsets = offsets;
    uniforms.plane_info[2] = vis2_index_base;
}

namespace {

bool cluster_hzb_occluded_words(std::span<const std::uint32_t> clusters, std::uint32_t c,
                                const ClusterCullUniforms& u, const HzbPyramidView& hzb) noexcept {
    const std::size_t at = static_cast<std::size_t>(c) * kClusterDescWords;
    const float cx = float_of(clusters[at + 2]);
    const float cy = float_of(clusters[at + 3]);
    const float cz = float_of(clusters[at + 4]);
    const float r = std::max(float_of(clusters[at + 5]), 0.0F);
    return hzb_aabb_occluded(u.hzb_model, u.hzb_vp, {cx - r, cy - r, cz - r},
                             {cx + r, cy + r, cz + r}, hzb);
}

}

ClusterCullOutput cull_clusters(std::span<const std::uint32_t> groups,
                                std::span<const std::uint32_t> clusters,
                                std::span<const std::uint32_t> src_indices,
                                const ClusterCullUniforms& uniforms, const HzbPyramidView* hzb) {
    const std::uint32_t group_count = uniforms.counts[0];
    const std::uint32_t cluster_count = uniforms.counts[1];
    const std::uint32_t capacity = uniforms.counts[3];
    const std::uint32_t cut_index_base = uniforms.bases[0];
    const std::uint32_t vis_index_base = uniforms.bases[1];
    const bool enable_culling = (uniforms.bases[2] & kClusterFlagEnableCulling) != 0U;
    const bool cull_back_faces = (uniforms.bases[2] & kClusterFlagCullBackFaces) != 0U;
    const bool write_cut = (uniforms.bases[2] & kClusterFlagWriteCut) != 0U;
    const bool cut_only = (uniforms.bases[2] & kClusterFlagCutOnly) != 0U;
    const std::uint32_t scratch_base = uniforms.bases[3];
    const std::uint32_t vis2_index_base = uniforms.plane_info[2];
    const std::uint32_t hzb_mode = uniforms.hzb_dims[3];

    const std::uint32_t cut_args_at = cluster_cut_args_at(scratch_base);
    const std::uint32_t vis_args_at = cluster_vis_args_at(scratch_base);
    const std::uint32_t vis2_args_at = cluster_vis2_args_at(scratch_base);
    const std::uint32_t group_fine_at = cluster_group_fine_at(scratch_base);
    const std::uint32_t group_feedback_at = cluster_group_feedback_at(scratch_base, group_count);
    const std::uint32_t cut_counts_at = cluster_cut_counts_at(scratch_base, group_count);
    const std::uint32_t vis_counts_at =
        cluster_vis_counts_at(scratch_base, group_count, cluster_count);
    const std::uint32_t cut_offsets_at =
        cluster_cut_offsets_at(scratch_base, group_count, cluster_count);
    const std::uint32_t vis_offsets_at =
        cluster_vis_offsets_at(scratch_base, group_count, cluster_count);
    const std::uint32_t pass2_flags_at =
        cluster_pass2_flags_at(scratch_base, group_count, cluster_count);

    ClusterCullOutput result;
    result.scratch.assign(static_cast<std::size_t>(scratch_base) +
                              cluster_scratch_words(group_count, cluster_count),
                          0U);
    result.group_feedback.assign(group_count, 0U);

    for (std::uint32_t g = 0; g < group_count; ++g) {
        const std::uint32_t fb = group_feedback_words(groups, g, uniforms);
        const bool is_resident =
            (groups[(static_cast<std::size_t>(g) * kClusterGroupWords) + 5U] & 1U) != 0U;
        const bool effective_fine = !is_resident || (fb == 0U);
        result.scratch.at(group_fine_at + g) = effective_fine ? 1U : 0U;
        result.scratch.at(group_feedback_at + g) = fb;
        result.group_feedback.at(g) = fb;
    }

    for (std::uint32_t c = 0; c < cluster_count; ++c) {
        const std::size_t at = static_cast<std::size_t>(c) * kClusterDescWords;
        const std::uint32_t index_count = clusters[at + 1];
        const std::int32_t refined = int_of(clusters[at + 13]);
        const std::int32_t grp = int_of(clusters[at + 14]);
        const bool coarse_enough =
            refined < 0 ||
            result.scratch.at(group_fine_at + static_cast<std::uint32_t>(refined)) != 0U;
        const bool not_fine =
            grp >= 0 && result.scratch.at(group_fine_at + static_cast<std::uint32_t>(grp)) == 0U;
        const bool in_cut = coarse_enough && not_fine && index_count > 0U;
        bool visible = in_cut;
        if (in_cut && enable_culling) {
            visible = !cluster_culled_words(clusters, c, uniforms, cull_back_faces);
        }
        std::uint32_t pass2_flag = 0U;
        if (visible && hzb_mode == 1U && hzb != nullptr &&
            cluster_hzb_occluded_words(clusters, c, uniforms, *hzb)) {
            visible = false;
            pass2_flag = 1U;
        }
        result.scratch.at(cut_counts_at + c) = in_cut ? index_count : 0U;
        result.scratch.at(vis_counts_at + c) = visible ? index_count : 0U;
        result.scratch.at(pass2_flags_at + c) = pass2_flag;
        if (in_cut) {
            if (visible) {
                ++result.clusters_drawn;
            } else if (pass2_flag != 0U) {
                ++result.clusters_pending;
            } else {
                ++result.clusters_culled;
            }
        }
    }

    std::uint64_t cut_total = 0U;
    std::uint64_t vis_total = 0U;
    for (std::uint32_t c = 0; c < cluster_count; ++c) {
        const std::uint32_t cc = result.scratch.at(cut_counts_at + c);
        const std::uint32_t vc = result.scratch.at(vis_counts_at + c);
        result.scratch.at(cut_offsets_at + c) = (cc > 0U && cut_total < kClusterInvalidOffset)
                                                    ? static_cast<std::uint32_t>(cut_total)
                                                    : kClusterInvalidOffset;
        result.scratch.at(vis_offsets_at + c) = (vc > 0U && vis_total < kClusterInvalidOffset)
                                                    ? static_cast<std::uint32_t>(vis_total)
                                                    : kClusterInvalidOffset;
        cut_total += cc;
        vis_total += vc;
    }

    const auto drawn_cut = static_cast<std::uint32_t>(std::min<std::uint64_t>(cut_total, capacity));
    const auto drawn_vis = static_cast<std::uint32_t>(std::min<std::uint64_t>(vis_total, capacity));
    result.cut_args = {drawn_cut, drawn_cut > 0U ? 1U : 0U, cut_index_base, 0U, 0U};
    result.vis_args = {drawn_vis, drawn_vis > 0U ? 1U : 0U, vis_index_base, 0U, 0U};
    result.vis2_args = {0U, 0U, vis2_index_base, 0U, 0U};
    for (std::uint32_t k = 0; k < kClusterArgsWords; ++k) {
        result.scratch.at(cut_args_at + k) = result.cut_args.at(k);
        result.scratch.at(vis_args_at + k) = result.vis_args.at(k);
        result.scratch.at(vis2_args_at + k) = result.vis2_args.at(k);
    }

    const std::size_t out_size =
        std::max(write_cut ? static_cast<std::size_t>(cut_index_base) + drawn_cut : std::size_t{0},
                 cut_only ? std::size_t{0} : static_cast<std::size_t>(vis_index_base) + drawn_vis);
    result.out_indices.assign(out_size, 0U);

    for (std::uint32_t c = 0; c < cluster_count; ++c) {
        const std::size_t at = static_cast<std::size_t>(c) * kClusterDescWords;
        const std::uint32_t first = clusters[at + 0];
        const std::uint32_t count = clusters[at + 1];
        if (write_cut) {
            const std::uint32_t off = result.scratch.at(cut_offsets_at + c);
            if (off != kClusterInvalidOffset && off < capacity) {
                const std::uint32_t limit = std::min(count, capacity - off);
                for (std::uint32_t k = 0; k < limit; ++k) {
                    result.out_indices.at(static_cast<std::size_t>(cut_index_base) + off + k) =
                        src_indices[static_cast<std::size_t>(first) + k];
                }
            }
        }
        if (!cut_only) {
            const std::uint32_t voff = result.scratch.at(vis_offsets_at + c);
            if (voff != kClusterInvalidOffset && voff < capacity) {
                const std::uint32_t limit = std::min(count, capacity - voff);
                for (std::uint32_t k = 0; k < limit; ++k) {
                    result.out_indices.at(static_cast<std::size_t>(vis_index_base) + voff + k) =
                        src_indices[static_cast<std::size_t>(first) + k];
                }
            }
        }
    }
    return result;
}

ClusterCullOutput cull_clusters_pass2(std::span<const std::uint32_t> clusters,
                                      std::span<const std::uint32_t> src_indices,
                                      const ClusterCullUniforms& uniforms,
                                      const HzbPyramidView& hzb, std::span<std::uint32_t> scratch,
                                      std::vector<std::uint32_t>& out_indices) {
    const std::uint32_t group_count = uniforms.counts[0];
    const std::uint32_t cluster_count = uniforms.counts[1];
    const std::uint32_t capacity = uniforms.counts[3];
    const std::uint32_t vis_index_base = uniforms.bases[1];
    const std::uint32_t scratch_base = uniforms.bases[3];
    const std::uint32_t vis2_index_base = uniforms.plane_info[2];

    const std::uint32_t vis_args_at = cluster_vis_args_at(scratch_base);
    const std::uint32_t vis2_args_at = cluster_vis2_args_at(scratch_base);
    const std::uint32_t vis_counts_at =
        cluster_vis_counts_at(scratch_base, group_count, cluster_count);
    const std::uint32_t vis_offsets_at =
        cluster_vis_offsets_at(scratch_base, group_count, cluster_count);
    const std::uint32_t pass2_flags_at =
        cluster_pass2_flags_at(scratch_base, group_count, cluster_count);

    ClusterCullOutput result;
    for (std::uint32_t c = 0; c < cluster_count; ++c) {
        std::uint32_t rescued = 0U;
        if (scratch[pass2_flags_at + c] != 0U) {
            if (!cluster_hzb_occluded_words(clusters, c, uniforms, hzb)) {
                const std::uint32_t count =
                    clusters[(static_cast<std::size_t>(c) * kClusterDescWords) + 1];
                scratch[vis_counts_at + c] = count;
                if (count > 0U) {
                    rescued = 1U;
                    ++result.clusters_drawn;
                }
            } else {
                ++result.clusters_culled;
            }
        }
        scratch[pass2_flags_at + c] = rescued;
    }

    std::uint64_t vis_total = 0U;
    std::uint64_t rescued_total = 0U;
    for (std::uint32_t c = 0; c < cluster_count; ++c) {
        const std::uint32_t vc = scratch[vis_counts_at + c];
        const std::uint32_t rc = scratch[pass2_flags_at + c] != 0U ? vc : 0U;
        scratch[vis_offsets_at + c] = (vc > 0U && vis_total < kClusterInvalidOffset)
                                          ? static_cast<std::uint32_t>(vis_total)
                                          : kClusterInvalidOffset;
        vis_total += vc;
        rescued_total += rc;
    }

    const auto drawn_vis = static_cast<std::uint32_t>(std::min<std::uint64_t>(vis_total, capacity));
    const auto drawn_vis2 =
        static_cast<std::uint32_t>(std::min<std::uint64_t>(rescued_total, capacity));
    result.vis_args = {drawn_vis, drawn_vis > 0U ? 1U : 0U, vis_index_base, 0U, 0U};
    result.vis2_args = {drawn_vis2, drawn_vis2 > 0U ? 1U : 0U, vis2_index_base, 0U, 0U};
    for (std::uint32_t k = 0; k < kClusterArgsWords; ++k) {
        scratch[vis_args_at + k] = result.vis_args.at(k);
        scratch[vis2_args_at + k] = result.vis2_args.at(k);
    }

    const std::size_t needed = static_cast<std::size_t>(vis_index_base) + drawn_vis;
    if (out_indices.size() < needed) {
        out_indices.resize(needed, 0U);
    }
    for (std::uint32_t c = 0; c < cluster_count; ++c) {
        const std::size_t at = static_cast<std::size_t>(c) * kClusterDescWords;
        const std::uint32_t first = clusters[at + 0];
        const std::uint32_t count = clusters[at + 1];
        const std::uint32_t voff = scratch[vis_offsets_at + c];
        if (voff != kClusterInvalidOffset && voff < capacity) {
            const std::uint32_t limit = std::min(count, capacity - voff);
            for (std::uint32_t k = 0; k < limit; ++k) {
                out_indices.at(static_cast<std::size_t>(vis_index_base) + voff + k) =
                    src_indices[static_cast<std::size_t>(first) + k];
            }
        }
    }
    return result;
}

}

}
