#include "cluster_shadow.hpp"

#include "slash/core/bits.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace slash::render::detail {

namespace {

constexpr double kAffineTolerance = 1e-5;
constexpr double kPivotTolerance = 1e-12;
constexpr double kMaxConditionNumber = 1e6;
constexpr double kLightOriginRelTolerance = 1e-3;
constexpr double kLightOriginAbsTolerance = 1e-2;
constexpr std::uint64_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();

bool is_non_pos_or_subnormal(float value) noexcept {
    const auto bits = slash::bit_cast<std::uint32_t>(value);
    return (bits & 0x7F800000U) == 0U || (bits & 0x80000000U) != 0U;
}

bool is_pos_normal_f32(float value) noexcept {
    return std::isfinite(value) && !is_non_pos_or_subnormal(value);
}

std::uint32_t f32_mant_u32(float value) noexcept {
    return (slash::bit_cast<std::uint32_t>(value) & 0x007FFFFFU) | 0x00800000U;
}

int f32_exp_i32(float value) noexcept {
    return static_cast<int>((slash::bit_cast<std::uint32_t>(value) >> 23U) & 0xFFU) - 127;
}

std::uint32_t canonical_f32_bits(float value) noexcept {
    return value == 0.0F ? 0U : slash::bit_cast<std::uint32_t>(value);
}

float float_of(std::uint32_t word) noexcept {
    return slash::bit_cast<float>(word);
}

std::int32_t int_of(std::uint32_t word) noexcept {
    return slash::bit_cast<std::int32_t>(word);
}

bool finite3(const std::array<float, 3>& v) noexcept {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

bool finite_mat4(const Mat4& m) noexcept {
    return std::ranges::all_of(m, [](float v) { return std::isfinite(v); });
}

bool is_affine_mat4(const Mat4& m) noexcept {
    return std::abs(static_cast<double>(m[3])) <= kAffineTolerance &&
           std::abs(static_cast<double>(m[7])) <= kAffineTolerance &&
           std::abs(static_cast<double>(m[11])) <= kAffineTolerance &&
           std::abs(static_cast<double>(m[15]) - 1.0) <= kAffineTolerance;
}

bool checked_add_u64(std::uint64_t a, std::uint64_t b, std::uint64_t& out) noexcept {
    if (b > std::numeric_limits<std::uint64_t>::max() - a) {
        return false;
    }
    out = a + b;
    return true;
}

bool checked_mul_u64(std::uint64_t a, std::uint64_t b, std::uint64_t& out) noexcept {
    if (a != 0U && b > std::numeric_limits<std::uint64_t>::max() / a) {
        return false;
    }
    out = a * b;
    return true;
}

bool try_invert_affine(const Mat4& m, std::array<double, 12>& out) noexcept {
    if (!finite_mat4(m) || !is_affine_mat4(m)) {
        return false;
    }
    std::array<std::array<double, 3>, 3> a{};
    double max_abs = 0.0;
    for (std::size_t col = 0; col < 3; ++col) {
        for (std::size_t row = 0; row < 3; ++row) {
            const auto v = static_cast<double>(m.at((col * 4) + row));
            a.at(row).at(col) = v;
            max_abs = std::max(max_abs, std::abs(v));
        }
    }
    if (!(max_abs > 0.0) || !std::isfinite(max_abs)) {
        return false;
    }
    std::array<std::array<double, 6>, 3> rows{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            rows.at(row).at(col) = a.at(row).at(col) / max_abs;
        }
        rows.at(row).at(3 + row) = 1.0;
    }
    for (std::size_t col = 0; col < 3; ++col) {
        std::size_t pivot = col;
        for (std::size_t row = col + 1; row < 3; ++row) {
            if (std::abs(rows.at(row).at(col)) > std::abs(rows.at(pivot).at(col))) {
                pivot = row;
            }
        }
        const double pv = rows.at(pivot).at(col);
        if (!(std::abs(pv) > kPivotTolerance) || !std::isfinite(pv)) {
            return false;
        }
        std::swap(rows.at(pivot), rows.at(col));
        const double inv = 1.0 / rows.at(col).at(col);
        for (double& val : rows.at(col)) {
            val *= inv;
        }
        for (std::size_t row = 0; row < 3; ++row) {
            if (row == col) {
                continue;
            }
            const double factor = rows.at(row).at(col);
            for (std::size_t k = 0; k < 6; ++k) {
                rows.at(row).at(k) -= factor * rows.at(col).at(k);
            }
        }
    }
    const std::array<double, 3> t{static_cast<double>(m[12]), static_cast<double>(m[13]),
                                  static_cast<double>(m[14])};
    for (std::size_t row = 0; row < 3; ++row) {
        double inv_t = 0.0;
        for (std::size_t col = 0; col < 3; ++col) {
            const double val = rows.at(row).at(3 + col) / max_abs;
            if (!std::isfinite(val)) {
                return false;
            }
            out.at((col * 3) + row) = val;
            inv_t -= val * t.at(col);
        }
        if (!std::isfinite(inv_t)) {
            return false;
        }
        out.at(9 + row) = inv_t;
    }
    return true;
}

std::array<double, 3> apply_affine(const std::array<double, 12>& m,
                                   const std::array<double, 3>& p) noexcept {
    return {(m[0] * p[0]) + (m[3] * p[1]) + (m[6] * p[2]) + m[9],
            (m[1] * p[0]) + (m[4] * p[1]) + (m[7] * p[2]) + m[10],
            (m[2] * p[0]) + (m[5] * p[1]) + (m[8] * p[2]) + m[11]};
}

float round_up_f32(double value) noexcept {
    auto f = static_cast<float>(value);
    if (std::isfinite(f) && static_cast<double>(f) < value) {
        f = std::nextafter(f, std::numeric_limits<float>::infinity());
    }
    return f;
}

float round_down_f32(double value) noexcept {
    auto f = static_cast<float>(value);
    if (std::isfinite(f) && static_cast<double>(f) > value) {
        f = std::nextafter(f, 0.0F);
    }
    return f;
}

bool try_invert_3x3(const std::array<std::array<double, 3>, 3>& m,
                    std::array<std::array<double, 3>, 3>& out) noexcept {
    std::array<std::array<double, 6>, 3> rows{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            rows.at(row).at(col) = m.at(row).at(col);
        }
        rows.at(row).at(3 + row) = 1.0;
    }
    for (std::size_t col = 0; col < 3; ++col) {
        std::size_t pivot = col;
        for (std::size_t row = col + 1; row < 3; ++row) {
            if (std::abs(rows.at(row).at(col)) > std::abs(rows.at(pivot).at(col))) {
                pivot = row;
            }
        }
        const double pv = rows.at(pivot).at(col);
        if (!(std::abs(pv) > kPivotTolerance) || !std::isfinite(pv)) {
            return false;
        }
        std::swap(rows.at(pivot), rows.at(col));
        const double inv = 1.0 / rows.at(col).at(col);
        for (double& val : rows.at(col)) {
            val *= inv;
        }
        for (std::size_t row = 0; row < 3; ++row) {
            if (row == col) {
                continue;
            }
            const double factor = rows.at(row).at(col);
            for (std::size_t k = 0; k < 6; ++k) {
                rows.at(row).at(k) -= factor * rows.at(col).at(k);
            }
        }
    }
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            const double val = rows.at(row).at(3 + col);
            if (!std::isfinite(val)) {
                return false;
            }
            out.at(row).at(col) = val;
        }
    }
    return true;
}

void jacobi_eigen_3x3(std::array<std::array<double, 3>, 3>& g,
                      std::array<double, 3>& out_eigenvalues,
                      std::array<std::array<double, 3>, 3>& out_eigenvectors) noexcept {
    out_eigenvectors = {{{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}}};
    for (int sweep = 0; sweep < 32; ++sweep) {
        const std::array<std::array<std::size_t, 2>, 3> pairs{{{0, 1}, {0, 2}, {1, 2}}};
        double max_off = 0.0;
        const double max_diag = std::max({std::abs(g[0][0]), std::abs(g[1][1]), std::abs(g[2][2])});
        for (const auto& pair : pairs) {
            max_off = std::max(max_off, std::abs(g.at(pair[0]).at(pair[1])));
        }
        if (max_off <= 1e-15 * std::max(max_diag, 1.0)) {
            break;
        }
        for (const auto& pair : pairs) {
            const std::size_t p = pair[0];
            const std::size_t q = pair[1];
            const double g_pq = g.at(p).at(q);
            if (std::abs(g_pq) <= 1e-15 * std::max(max_diag, 1.0)) {
                continue;
            }
            const double g_pp = g.at(p).at(p);
            const double g_qq = g.at(q).at(q);
            const double tau = (g_qq - g_pp) / (2.0 * g_pq);
            const double t = tau >= 0.0 ? (1.0 / (tau + std::sqrt(1.0 + (tau * tau))))
                                        : (-1.0 / (-tau + std::sqrt(1.0 + (tau * tau))));
            const double c = 1.0 / std::sqrt(1.0 + (t * t));
            const double s = t * c;
            g.at(p).at(p) = g_pp - (t * g_pq);
            g.at(q).at(q) = g_qq + (t * g_pq);
            g.at(p).at(q) = 0.0;
            g.at(q).at(p) = 0.0;
            for (std::size_t r = 0; r < 3; ++r) {
                if (r != p && r != q) {
                    const double g_rp = g.at(r).at(p);
                    const double g_rq = g.at(r).at(q);
                    g.at(r).at(p) = (c * g_rp) - (s * g_rq);
                    g.at(p).at(r) = g.at(r).at(p);
                    g.at(r).at(q) = (s * g_rp) + (c * g_rq);
                    g.at(q).at(r) = g.at(r).at(q);
                }
                const double v_rp = out_eigenvectors.at(r).at(p);
                const double v_rq = out_eigenvectors.at(r).at(q);
                out_eigenvectors.at(r).at(p) = (c * v_rp) - (s * v_rq);
                out_eigenvectors.at(r).at(q) = (s * v_rp) + (c * v_rq);
            }
        }
    }
    out_eigenvalues = {g[0][0], g[1][1], g[2][2]};
}

bool certified_spectral_norm_upper_bound(const std::array<std::array<double, 3>, 3>& m,
                                         double& out_upper) noexcept {
    constexpr double kF64Eps = std::numeric_limits<double>::epsilon();
    constexpr double kF64Denorm = std::numeric_limits<double>::denorm_min();
    double m_scale = 0.0;
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            const double v = std::abs(m.at(row).at(col));
            if (!std::isfinite(v)) {
                return false;
            }
            m_scale = std::max(m_scale, v);
        }
    }
    if (m_scale == 0.0) {
        out_upper = 0.0;
        return true;
    }
    int exp = 0;
    (void)std::frexp(m_scale, &exp);
    if (exp <= -900 || exp >= 900) {
        return false;
    }
    const double inv_pow2 = std::ldexp(1.0, -exp);
    const double pow2 = std::ldexp(1.0, exp);
    std::array<std::array<double, 3>, 3> c{};
    double frob2 = 0.0;
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            const double v = m.at(row).at(col) * inv_pow2;
            if (!std::isfinite(v)) {
                return false;
            }
            c.at(row).at(col) = v;
            frob2 += v * v;
        }
    }
    const double frob_hi = std::sqrt(frob2 * (1.0 + (8.0 * kF64Eps))) * (1.0 + (2.0 * kF64Eps));
    if (!std::isfinite(frob_hi) || !(frob_hi > 0.0)) {
        return false;
    }
    std::array<std::array<double, 3>, 3> h{};
    double e_h_sq = 0.0;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = i; j < 3; ++j) {
            const double p0 = c[0].at(i) * c[0].at(j);
            const double p1 = c[1].at(i) * c[1].at(j);
            const double p2 = c[2].at(i) * c[2].at(j);
            const double s = (p0 + p1) + p2;
            const double mag = std::abs(p0) + std::abs(p1) + std::abs(p2);
            h.at(i).at(j) = s;
            h.at(j).at(i) = s;
            const double e_ij = ((4.0 * kF64Eps) * mag) + (3.0 * kF64Denorm);
            e_h_sq += (i == j ? 1.0 : 2.0) * e_ij * e_ij;
        }
    }
    const double e_h = std::sqrt(e_h_sq) * (1.0 + (16.0 * kF64Eps));
    std::array<std::array<double, 3>, 3> h_work = h;
    std::array<double, 3> evals{};
    std::array<std::array<double, 3>, 3> evecs{};
    jacobi_eigen_3x3(h_work, evals, evecs);

    double e_orth_sq = 0.0;
    double e_res_sq = 0.0;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            const double vp0 = evecs[0].at(i) * evecs[0].at(j);
            const double vp1 = evecs[1].at(i) * evecs[1].at(j);
            const double vp2 = evecs[2].at(i) * evecs[2].at(j);
            const double delta = (i == j) ? 1.0 : 0.0;
            const double o_diff = delta - ((vp0 + vp1) + vp2);
            const double o_mag = delta + std::abs(vp0) + std::abs(vp1) + std::abs(vp2);
            const double o_err = std::abs(o_diff) + ((4.0 * kF64Eps) * o_mag) + (3.0 * kF64Denorm);
            e_orth_sq += o_err * o_err;

            const double rq0 = (evecs.at(i)[0] * evals[0]) * evecs.at(j)[0];
            const double rq1 = (evecs.at(i)[1] * evals[1]) * evecs.at(j)[1];
            const double rq2 = (evecs.at(i)[2] * evals[2]) * evecs.at(j)[2];
            const double r_diff = h.at(i).at(j) - ((rq0 + rq1) + rq2);
            const double r_mag =
                std::abs(h.at(i).at(j)) + std::abs(rq0) + std::abs(rq1) + std::abs(rq2);
            const double r_err = std::abs(r_diff) + ((6.0 * kF64Eps) * r_mag) + (4.0 * kF64Denorm);
            e_res_sq += r_err * r_err;
        }
    }
    const double e_orth = std::sqrt(e_orth_sq) * (1.0 + (16.0 * kF64Eps));
    const double e_res = std::sqrt(e_res_sq) * (1.0 + (16.0 * kF64Eps));
    double s_hi_c = frob_hi;
    if (std::isfinite(e_h) && std::isfinite(e_orth) && std::isfinite(e_res) && e_orth < 0.25) {
        const double max_abs_eval =
            std::max({std::abs(evals[0]), std::abs(evals[1]), std::abs(evals[2])});
        const double max_eval = std::max({evals[0], evals[1], evals[2], 0.0});
        const double lam_hi = (max_eval + e_res + (e_orth * (2.0 + e_orth) * max_abs_eval) + e_h) *
                              (1.0 + (16.0 * kF64Eps));
        if (std::isfinite(lam_hi) && lam_hi >= 0.0) {
            s_hi_c = std::min(std::sqrt(lam_hi) * (1.0 + (4.0 * kF64Eps)), frob_hi);
        }
    }
    const double upper = (s_hi_c * pow2) * (1.0 + (2.0 * kF64Eps));
    if (!std::isfinite(upper) || !(upper > 0.0)) {
        return false;
    }
    out_upper = upper;
    return true;
}

bool is_exact_pow2_f32(float value) noexcept {
    const float a = std::abs(value);
    if (!is_pos_normal_f32(a)) {
        return false;
    }
    return (slash::bit_cast<std::uint32_t>(a) & 0x007FFFFFU) == 0U;
}

double half_ulp_f32(double value) noexcept {
    const double a = std::abs(value);
    if (!(a > 0.0)) {
        return 0.0;
    }
    const auto min_normal = static_cast<double>(std::numeric_limits<float>::min());
    if (a < min_normal) {
        return 0.5 * static_cast<double>(std::numeric_limits<float>::denorm_min());
    }
    int exp = 0;
    (void)std::frexp(a, &exp);
    return std::ldexp(1.0, exp - 25);
}

double exact_add_error(float a, float b, float s_f32) noexcept {
    const auto da = static_cast<double>(a);
    const auto db = static_cast<double>(b);
    const double sum = da + db;
    const double v = sum - da;
    const double tail = (da - (sum - v)) + (db - v);
    return std::abs((sum - static_cast<double>(s_f32)) + tail);
}

struct ShadowCoordinate {
    float origin = 0.0F;
    double variation = 0.0;
    double error = 0.0;
    std::array<double, 3> linear{};
};

using ShadowCoordinates = std::array<ShadowCoordinate, 4>;

constexpr double kRangePad = 1.0 + 32.0 * std::numeric_limits<double>::epsilon();
constexpr double kUnderflowPad = std::numeric_limits<float>::min();

double magnitude(const ShadowCoordinate& x) noexcept {
    return (std::abs(static_cast<double>(x.origin)) + x.variation + x.error) * kRangePad;
}

bool transform_shadow_bounds(const Mat4& matrix, const ShadowCoordinates& input,
                             ShadowCoordinates& output) noexcept {
    constexpr double kLimit = std::numeric_limits<float>::max();
    for (std::size_t row = 0; row < 4; ++row) {
        ShadowCoordinate sum;
        for (std::size_t k = 0; k < 4; ++k) {
            const float m = matrix.at(4 * k + row);
            if (m == 0.0F) {
                continue;
            }
            const ShadowCoordinate& x = input.at(k);
            const double weight = std::abs(static_cast<double>(m));
            const double product_bound = weight * magnitude(x) * kRangePad;
            if (!(product_bound <= kLimit)) {
                return false;
            }
            const float product = m * x.origin;
            const double variation = weight * x.variation;
            double error = weight * x.error;
            if (variation != 0.0 || error != 0.0) {
                const double exact = static_cast<double>(m) * x.origin;
                error += std::abs(exact - product) + kUnderflowPad;
                if (!is_exact_pow2_f32(m)) {
                    error += half_ulp_f32(product_bound);
                }
            }
            const float next = sum.origin + product;
            if (!std::isfinite(next)) {
                return false;
            }
            const double previous_bound = magnitude(sum);
            sum.variation = (sum.variation + variation) * kRangePad;
            sum.error = (sum.error + error) * kRangePad;
            if ((sum.variation != 0.0 || sum.error != 0.0) && previous_bound != 0.0 &&
                product_bound != 0.0) {
                sum.error += exact_add_error(sum.origin, product, next);
                const double bound =
                    (std::abs(static_cast<double>(next)) + sum.variation + sum.error) * kRangePad;
                if (!(bound <= kLimit)) {
                    return false;
                }
                sum.error +=
                    std::min({half_ulp_f32(bound), previous_bound, product_bound}) + kUnderflowPad;
                sum.error *= kRangePad;
            }
            sum.origin = next;
            for (std::size_t col = 0; col < 3; ++col) {
                sum.linear.at(col) += static_cast<double>(m) * x.linear.at(col);
            }
        }
        output.at(row) = sum;
    }
    return true;
}

std::uint32_t extract_shadow_planes(const ShadowPass& pass, const Mat4& transform,
                                    float plane_scale, double mesh_max_extent,
                                    std::array<std::array<float, 4>, 5>& out_planes) noexcept {
    if (!(mesh_max_extent >= 0.0) || !std::isfinite(mesh_max_extent) ||
        !is_pos_normal_f32(plane_scale) || !finite_mat4(pass.uniforms.projection) ||
        !finite_mat4(pass.uniforms.view) || !finite_mat4(transform)) {
        return 0U;
    }
    const Mat4 view_model = multiply(pass.uniforms.view, transform);
    if (!finite_mat4(view_model)) {
        return 0U;
    }
    const Mat4 clip = multiply(pass.uniforms.projection, view_model);
    if (!finite_mat4(clip)) {
        return 0U;
    }
    constexpr double kF64Eps = std::numeric_limits<double>::epsilon();
    ShadowCoordinates local_bounds{};
    for (std::size_t i = 0; i < 3; ++i) {
        local_bounds.at(i).variation = mesh_max_extent;
        local_bounds.at(i).linear.at(i) = 1.0;
    }
    local_bounds[3].origin = 1.0F;
    ShadowCoordinates world{};
    ShadowCoordinates seen{};
    ShadowCoordinates projected{};
    if (!transform_shadow_bounds(transform, local_bounds, world) ||
        !transform_shadow_bounds(pass.uniforms.view, world, seen)) {
        return 0U;
    }
    seen[3] = local_bounds[3];
    if (!transform_shadow_bounds(pass.uniforms.projection, seen, projected)) {
        return 0U;
    }
    std::array<double, 4> clip_error{};
    for (std::size_t row = 0; row < 4; ++row) {
        const auto& coord = projected.at(row);
        double linear_error = 0.0;
        for (std::size_t col = 0; col < 3; ++col) {
            linear_error += std::abs(coord.linear.at(col) - clip.at(4 * col + row));
        }
        clip_error.at(row) =
            (coord.error + std::abs(static_cast<double>(coord.origin) - clip.at(12 + row)) +
             mesh_max_extent * linear_error + 64.0 * kF64Eps * coord.variation) *
            kRangePad;
    }
    const auto row_of = [&](std::size_t row) {
        return std::array<double, 4>{
            static_cast<double>(clip.at(row)), static_cast<double>(clip.at(4 + row)),
            static_cast<double>(clip.at(8 + row)), static_cast<double>(clip.at(12 + row))};
    };
    constexpr std::array<double, 4> kZero{};
    struct PlaneSpec {
        std::size_t row_a;
        std::size_t row_b;
        double sign;
    };
    const std::array<PlaneSpec, 5> specs{{
        {.row_a = 3U, .row_b = 0U, .sign = -1.0},
        {.row_a = 3U, .row_b = 0U, .sign = 1.0},
        {.row_a = 3U, .row_b = 1U, .sign = -1.0},
        {.row_a = 3U, .row_b = 1U, .sign = 1.0},
        {.row_a = 2U, .row_b = 0U, .sign = 0.0},
    }};
    const auto scale_d = static_cast<double>(plane_scale);
    std::uint32_t out_count = 0U;
    for (const PlaneSpec& spec : specs) {
        const std::array<double, 4> a = row_of(spec.row_a);
        const std::array<double, 4> b = spec.sign != 0.0 ? row_of(spec.row_b) : kZero;
        const std::array<double, 4> plane{
            a[0] + (spec.sign * b[0]),
            a[1] + (spec.sign * b[1]),
            a[2] + (spec.sign * b[2]),
            a[3] + (spec.sign * b[3]),
        };
        const double len =
            std::sqrt((plane[0] * plane[0]) + (plane[1] * plane[1]) + (plane[2] * plane[2]));
        const double dir_abs = (std::abs(a[0]) + std::abs(b[0])) +
                               (std::abs(a[1]) + std::abs(b[1])) +
                               (std::abs(a[2]) + std::abs(b[2]));
        if (!(len > 0.0) || !std::isfinite(len) || !std::isfinite(dir_abs) || dir_abs > 1e6 * len) {
            continue;
        }
        std::array<float, 4> local{};
        bool valid = true;
        for (std::size_t col = 0; col < 3; ++col) {
            const auto f = static_cast<float>((plane.at(col) / len) * scale_d);
            if (!std::isfinite(f)) {
                valid = false;
                break;
            }
            local.at(col) = f;
        }
        if (!valid) {
            continue;
        }
        const double stage_err =
            clip_error.at(spec.row_a) + (spec.sign != 0.0 ? clip_error.at(spec.row_b) : 0.0);
        double normal_error = 0.0;
        for (std::size_t col = 0; col < 3; ++col) {
            normal_error +=
                std::abs(static_cast<double>(local.at(col)) / scale_d - plane.at(col) / len);
        }
        const double offset_error =
            (stage_err + 16.0 * kF64Eps * (std::abs(a[3]) + std::abs(b[3]))) / len +
            mesh_max_extent * (normal_error + 32.0 * kF64Eps * dir_abs / len);
        const double raw_offset = plane[3] / len;
        const double safe_offset =
            raw_offset + offset_error * kRangePad + 16.0 * kF64Eps * std::abs(raw_offset);
        const double scaled_offset = safe_offset * scale_d;
        if (!std::isfinite(raw_offset) || !std::isfinite(safe_offset) ||
            !std::isfinite(scaled_offset)) {
            continue;
        }
        float local_w = round_up_f32(scaled_offset);
        if (safe_offset > 0.0 && local_w == 0.0F) {
            local_w = std::numeric_limits<float>::denorm_min();
        }
        if (!std::isfinite(local_w)) {
            continue;
        }
        local[3] = local_w;
        out_planes.at(out_count++) = local;
    }
    return out_count;
}

ClusterShadowView make_fallback_view(ClusterShadowView view,
                                     ClusterShadowFallback reason) noexcept {
    view.fallback = reason;
    view.clip.enabled = false;
    view.clip.plane_count = 0U;
    view.clip.use_camera_cone = false;
    view.clip.use_hzb = false;
    view.draw_view = {
        .camera = {0.0F, 0.0F, 0.0F},
        .projection = 1.0F,
        .height = 2.0F,
        .near = 0.05F,
        .threshold = 0.0F,
        .scale = 1.0F,
        .plane_count = 0U,
        .cull_back_faces = false,
        .enable_culling = false,
    };
    return view;
}

void hash_combine(std::size_t& seed, std::uint64_t value) noexcept {
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    auto mixed = static_cast<std::uint64_t>(seed);
    mixed ^= value;
    mixed *= kPrime;
    seed = static_cast<std::size_t>(mixed);
}

struct CutKeyHash {
    std::size_t operator()(const ClusterShadowCutKey& key) const noexcept {
        auto seed = static_cast<std::size_t>(14695981039346656037ULL);
        hash_combine(seed, key.draw_key);
        hash_combine(seed, static_cast<std::uint64_t>(key.draw_index));
        hash_combine(seed, static_cast<std::uint64_t>(key.light));
        hash_combine(seed, key.residency_revision);
        hash_combine(seed, static_cast<std::uint64_t>(key.projection_kind));
        hash_combine(seed, key.fallback ? 1ULL : 0ULL);
        hash_combine(seed, key.density_or_proj_bits);
        hash_combine(seed, key.height_bits);
        hash_combine(seed, key.near_bits);
        hash_combine(seed, key.threshold_bits);
        hash_combine(seed, key.max_scale_bits);
        hash_combine(seed, key.min_scale_bits);
        hash_combine(seed, key.origin_local_bits[0]);
        hash_combine(seed, key.origin_local_bits[1]);
        hash_combine(seed, key.origin_local_bits[2]);
        return seed;
    }
};

}

ClusterShadowScale analyze_cluster_shadow_scale(const Mat4& transform) noexcept {
    ClusterShadowScale result;
    if (!finite_mat4(transform) || !is_affine_mat4(transform)) {
        return result;
    }
    double max_abs = 0.0;
    std::array<std::array<double, 3>, 3> a{};
    for (std::size_t col = 0; col < 3; ++col) {
        for (std::size_t row = 0; row < 3; ++row) {
            const auto v = static_cast<double>(transform.at((col * 4) + row));
            a.at(row).at(col) = v;
            max_abs = std::max(max_abs, std::abs(v));
        }
    }
    if (!(max_abs > 0.0) || !std::isfinite(max_abs)) {
        return result;
    }
    std::array<std::array<double, 3>, 3> b{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            b.at(row).at(col) = a.at(row).at(col) / max_abs;
        }
    }
    const double det_b = (b[0][0] * ((b[1][1] * b[2][2]) - (b[1][2] * b[2][1]))) -
                         (b[0][1] * ((b[1][0] * b[2][2]) - (b[1][2] * b[2][0]))) +
                         (b[0][2] * ((b[1][0] * b[2][1]) - (b[1][1] * b[2][0])));
    if (!std::isfinite(det_b)) {
        return result;
    }
    result.reflected = det_b < 0.0;
    constexpr auto kF32Max = static_cast<double>(std::numeric_limits<float>::max());
    const double det_d = det_b * max_abs * max_abs * max_abs;
    result.determinant = static_cast<float>(std::clamp(det_d, -kF32Max, kF32Max));
    constexpr double kF64Eps = std::numeric_limits<double>::epsilon();
    constexpr double kF64Denorm = std::numeric_limits<double>::denorm_min();
    const double det_mag =
        std::abs(b[0][0] * b[1][1] * b[2][2]) + std::abs(b[0][0] * b[1][2] * b[2][1]) +
        std::abs(b[0][1] * b[1][0] * b[2][2]) + std::abs(b[0][1] * b[1][2] * b[2][0]) +
        std::abs(b[0][2] * b[1][0] * b[2][1]) + std::abs(b[0][2] * b[1][1] * b[2][0]);
    std::uint32_t used_rows = 0U;
    std::array<double, 3> col_abs{};
    bool exact_perm_diag = true;
    for (std::size_t col = 0; col < 3; ++col) {
        std::size_t nz = 0U;
        for (std::size_t row = 0; row < 3; ++row) {
            const double v = a.at(row).at(col);
            if (v != 0.0) {
                ++nz;
                used_rows |= 1U << static_cast<std::uint32_t>(row);
                col_abs.at(col) = std::abs(v);
            }
        }
        if (nz != 1U) {
            exact_perm_diag = false;
        }
    }
    exact_perm_diag = exact_perm_diag && (used_rows == 0b111U);
    if (!exact_perm_diag &&
        (!std::isfinite(det_mag) || std::abs(det_b) <= (16.0 * kF64Eps) * det_mag)) {
        return result;
    }
    double sigma_max_d = 0.0;
    double sigma_min_d = 0.0;
    if (exact_perm_diag) {
        sigma_max_d = std::max({col_abs[0], col_abs[1], col_abs[2]});
        sigma_min_d = std::min({col_abs[0], col_abs[1], col_abs[2]});
    } else {
        std::array<std::array<double, 3>, 3> inv_b{};
        if (!try_invert_3x3(b, inv_b)) {
            return result;
        }
        double rho_sq = 0.0;
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                const double p0 = b.at(i)[0] * inv_b[0].at(j);
                const double p1 = b.at(i)[1] * inv_b[1].at(j);
                const double p2 = b.at(i)[2] * inv_b[2].at(j);
                const double delta = (i == j) ? 1.0 : 0.0;
                const double diff = delta - ((p0 + p1) + p2);
                const double mag = delta + std::abs(p0) + std::abs(p1) + std::abs(p2);
                const double err_ij = std::abs(diff) + ((4.0 * kF64Eps) * mag) + (4.0 * kF64Denorm);
                rho_sq += err_ij * err_ij;
            }
        }
        const double rho = std::sqrt(rho_sq) * (1.0 + (16.0 * kF64Eps));
        double b_norm_hi = 0.0;
        double inv_b_norm_hi = 0.0;
        if (!std::isfinite(rho) || !(rho < 0.5) ||
            !certified_spectral_norm_upper_bound(b, b_norm_hi) ||
            !certified_spectral_norm_upper_bound(inv_b, inv_b_norm_hi) || !(inv_b_norm_hi > 0.0)) {
            return result;
        }
        const double sigma_min_bhat_lo = ((1.0 - rho) / inv_b_norm_hi) * (1.0 - (4.0 * kF64Eps));
        const double sigma_min_b_lo = sigma_min_bhat_lo - (2.0 * kF64Eps);
        const double sigma_max_b_hi = b_norm_hi + (2.0 * kF64Eps);
        sigma_max_d = (sigma_max_b_hi * max_abs) * (1.0 + (4.0 * kF64Eps));
        sigma_min_d = (sigma_min_b_lo * max_abs) * (1.0 - (4.0 * kF64Eps));
    }
    if (!(sigma_max_d > 0.0) || !(sigma_min_d > 0.0) || !std::isfinite(sigma_max_d) ||
        !std::isfinite(sigma_min_d)) {
        return result;
    }
    if (std::abs(det_b) <= 1e-15 || sigma_max_d / sigma_min_d > kMaxConditionNumber) {
        return result;
    }
    const float max_f =
        exact_perm_diag ? static_cast<float>(sigma_max_d) : round_up_f32(sigma_max_d);
    const float min_f =
        exact_perm_diag ? static_cast<float>(sigma_min_d) : round_down_f32(sigma_min_d);
    if (!is_pos_normal_f32(max_f) || !is_pos_normal_f32(min_f)) {
        return result;
    }
    result.max_scale = max_f;
    result.min_scale = min_f;
    result.singular = false;
    return result;
}

ClusterShadowView derive_cluster_shadow_view(const ShadowPass& pass, const MeshDraw& draw,
                                             float threshold,
                                             const std::array<float, 3>* light_origin_override,
                                             std::size_t pass_index, double mesh_max_extent,
                                             const ClusterShadowScale* analyzed_scale) noexcept {
    ClusterShadowView view;
    view.projection_kind = pass.positional ? ClusterShadowProjection::Perspective
                                           : ClusterShadowProjection::Orthographic;
    view.clip.reverse_cull = pass.reverse_cull;
    view.clip.caster_mask = pass.caster_mask;
    view.clip.cull_mode = shadow_cull(pass, draw);
    view.clip.use_camera_cone = false;
    view.clip.use_hzb = false;
    view.clip.pass_index = pass_index;
    view.clip.light = pass.light;
    view.clip.rect = pass.rect;

    if (pass.rect.width == 0U || pass.rect.height == 0U) {
        return make_fallback_view(view, ClusterShadowFallback::InvalidRect);
    }
    if (!std::isfinite(threshold) || threshold < 0.0F) {
        return make_fallback_view(view, ClusterShadowFallback::InvalidThreshold);
    }
    view.threshold = threshold;
    view.scale =
        analyzed_scale != nullptr ? *analyzed_scale : analyze_cluster_shadow_scale(draw.transform);
    if (view.scale.singular) {
        return make_fallback_view(view, ClusterShadowFallback::SingularTransform);
    }
    std::array<double, 12> inv_pass_view{};
    if (!try_invert_affine(pass.uniforms.view, inv_pass_view)) {
        return make_fallback_view(view, ClusterShadowFallback::SingularPassView);
    }
    const Mat4& p = pass.uniforms.projection;
    if (!finite_mat4(p)) {
        return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
    }
    const bool is_ortho_matrix = p[3] == 0.0F && p[7] == 0.0F && p[11] == 0.0F && p[15] != 0.0F;
    const bool is_persp_matrix = p[3] == 0.0F && p[7] == 0.0F &&
                                 std::abs(static_cast<double>(p[11]) + 1.0) <= kAffineTolerance &&
                                 p[15] == 0.0F;

    view.clip.plane_count = extract_shadow_planes(pass, draw.transform, view.scale.max_scale,
                                                  mesh_max_extent, view.clip.planes);
    view.clip.enabled = view.clip.plane_count > 0U;

    if (!pass.positional) {
        if (!is_ortho_matrix) {
            return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
        }
        const auto p15 = static_cast<double>(p[15]);
        const double ax = std::abs(static_cast<double>(p[0]) / p15);
        const double ay = std::abs(static_cast<double>(p[5]) / p15);
        const double az = std::abs(static_cast<double>(p[10]) / p15);
        if (!(ax > 0.0) || !(ay > 0.0) || !(az > 0.0) || !std::isfinite(ax) || !std::isfinite(ay) ||
            !std::isfinite(az)) {
            return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
        }
        const double tx = ax * 0.5 * static_cast<double>(pass.rect.width);
        const double ty = ay * 0.5 * static_cast<double>(pass.rect.height);
        const auto density = static_cast<float>(std::max(tx, ty));
        if (!is_pos_normal_f32(density)) {
            return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
        }
        view.texels_per_world = density;
        view.height = static_cast<float>(pass.rect.height);
        view.draw_view = {
            .camera = {0.0F, 0.0F, 0.0F},
            .projection = 0.0F,
            .height = view.height,
            .near = 0.0F,
            .threshold = view.threshold,
            .scale = view.scale.max_scale,
            .plane_count = view.clip.plane_count,
            .cull_back_faces = false,
            .enable_culling = view.clip.enabled,
        };
        for (std::uint32_t i = 0U; i < view.clip.plane_count; ++i) {
            view.draw_view.planes.at(i) = view.clip.planes.at(i);
        }
        return view;
    }

    if (!is_persp_matrix) {
        return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
    }
    const double p0 = std::abs(static_cast<double>(p[0]));
    const double p5 = std::abs(static_cast<double>(p[5]));
    const auto p10 = static_cast<double>(p[10]);
    const auto p14 = static_cast<double>(p[14]);
    if (!(p0 > 0.0) || !(p5 > 0.0) || !(p10 > 0.0) || !(p14 > 0.0) || !std::isfinite(p0) ||
        !std::isfinite(p5) || !std::isfinite(p10) || !std::isfinite(p14)) {
        return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
    }
    const double near_d = p14 / (1.0 + p10);
    const auto near_f = static_cast<float>(near_d);
    if (!is_pos_normal_f32(near_f)) {
        return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
    }

    const std::array<double, 3> derived_origin_d{inv_pass_view[9], inv_pass_view[10],
                                                 inv_pass_view[11]};
    std::array<double, 3> origin_world_d = derived_origin_d;
    if (light_origin_override != nullptr) {
        if (!finite3(*light_origin_override)) {
            return make_fallback_view(view, ClusterShadowFallback::InvalidLightOrigin);
        }
        for (std::size_t i = 0; i < 3; ++i) {
            const auto override_d = static_cast<double>(light_origin_override->at(i));
            const double ref = std::max(std::abs(override_d), std::abs(derived_origin_d.at(i)));
            const double tol = std::max(kLightOriginAbsTolerance, kLightOriginRelTolerance * ref);
            if (std::abs(override_d - derived_origin_d.at(i)) > tol) {
                return make_fallback_view(view, ClusterShadowFallback::InvalidLightOrigin);
            }
            origin_world_d.at(i) = override_d;
        }
    }
    view.light_origin_world = {static_cast<float>(origin_world_d[0]),
                               static_cast<float>(origin_world_d[1]),
                               static_cast<float>(origin_world_d[2])};
    if (!finite3(view.light_origin_world)) {
        return make_fallback_view(view, ClusterShadowFallback::InvalidLightOrigin);
    }

    std::array<double, 12> inv_model{};
    if (!try_invert_affine(draw.transform, inv_model)) {
        return make_fallback_view(view, ClusterShadowFallback::SingularTransform);
    }
    const std::array<double, 3> origin_local_d = apply_affine(inv_model, origin_world_d);
    view.light_origin_local = {static_cast<float>(origin_local_d[0]),
                               static_cast<float>(origin_local_d[1]),
                               static_cast<float>(origin_local_d[2])};
    if (!finite3(view.light_origin_local)) {
        return make_fallback_view(view, ClusterShadowFallback::SingularTransform);
    }

    const auto height_d = static_cast<double>(pass.rect.height);
    const double kx = p0 * 0.5 * static_cast<double>(pass.rect.width);
    const double ky = p5 * 0.5 * height_d;
    const float raw_proj = (pass.rect.width == pass.rect.height && p[0] == p[5] && p[5] > 0.0F)
                               ? p[5]
                               : static_cast<float>(std::max(kx, ky) / (0.5 * height_d));
    if (!is_pos_normal_f32(raw_proj)) {
        return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
    }

    float ratio = 1.0F;
    if (view.scale.max_scale > view.scale.min_scale) {
        const double ratio_d =
            static_cast<double>(view.scale.max_scale) / static_cast<double>(view.scale.min_scale);
        ratio = round_up_f32(ratio_d);
        if (!is_pos_normal_f32(ratio) || ratio < 1.0F) {
            return make_fallback_view(view, ClusterShadowFallback::SingularTransform);
        }
    }

    const float eff_proj =
        ratio > 1.0F ? round_up_f32(static_cast<double>(raw_proj) * ratio) : raw_proj;
    const float eff_near = ratio > 1.0F ? round_up_f32(near_d * ratio) : near_f;
    if (!is_pos_normal_f32(eff_proj) || !is_pos_normal_f32(eff_near)) {
        return make_fallback_view(view, ClusterShadowFallback::SingularProjection);
    }

    view.raw_projection = raw_proj;
    view.projection = eff_proj;
    view.height = static_cast<float>(pass.rect.height);
    view.near = eff_near;
    view.scale_ratio = ratio;
    view.draw_view = {
        .camera = view.light_origin_local,
        .projection = view.projection,
        .height = view.height,
        .near = view.near,
        .threshold = view.threshold,
        .scale = view.scale.max_scale,
        .plane_count = view.clip.plane_count,
        .cull_back_faces = false,
        .enable_culling = view.clip.enabled,
    };
    for (std::uint32_t i = 0U; i < view.clip.plane_count; ++i) {
        view.draw_view.planes.at(i) = view.clip.planes.at(i);
    }
    return view;
}

ClusterShadowCutKey make_cluster_shadow_cut_key(std::uint64_t draw_key, std::size_t light,
                                                std::uint64_t residency_revision,
                                                const ClusterShadowView& view,
                                                std::size_t draw_index) noexcept {
    ClusterShadowCutKey key;
    key.draw_key = draw_key;
    key.draw_index = draw_index;
    key.light = light;
    key.residency_revision = residency_revision;
    key.projection_kind = view.projection_kind;
    key.fallback = view.uses_fallback();
    if (key.fallback) {
        return key;
    }
    key.threshold_bits = canonical_f32_bits(view.threshold);
    key.max_scale_bits = canonical_f32_bits(view.scale.max_scale);
    if (view.projection_kind == ClusterShadowProjection::Orthographic) {
        key.density_or_proj_bits = canonical_f32_bits(view.texels_per_world);
        return key;
    }
    key.density_or_proj_bits = canonical_f32_bits(view.projection);
    key.height_bits = canonical_f32_bits(view.height);
    key.near_bits = canonical_f32_bits(view.near);
    key.min_scale_bits = canonical_f32_bits(view.scale.min_scale);
    key.origin_local_bits = {canonical_f32_bits(view.light_origin_local[0]),
                             canonical_f32_bits(view.light_origin_local[1]),
                             canonical_f32_bits(view.light_origin_local[2])};
    return key;
}

std::uint32_t cluster_shadow_ortho_feedback(float error, bool resident, float texels_per_world,
                                            float threshold, float conservative_scale) noexcept {
    if (!(error < kClusterRootError)) {
        return resident ? kClusterFeedbackUsed
                        : (kClusterFeedbackWanted |
                           (kClusterFeedbackMaxPriority << kClusterFeedbackPriorityShift));
    }
    if (is_non_pos_or_subnormal(error)) {
        return 0U;
    }
    if (is_non_pos_or_subnormal(threshold)) {
        return resident ? kClusterFeedbackUsed
                        : (kClusterFeedbackWanted |
                           ((kClusterFeedbackMaxPriority - 1U) << kClusterFeedbackPriorityShift));
    }
    if (!std::isfinite(threshold)) {
        return 0U;
    }
    if (!is_pos_normal_f32(texels_per_world) || !is_pos_normal_f32(conservative_scale)) {
        return resident ? kClusterFeedbackUsed
                        : (kClusterFeedbackWanted |
                           ((kClusterFeedbackMaxPriority - 1U) << kClusterFeedbackPriorityShift));
    }
    const std::uint32_t m_e = f32_mant_u32(error);
    const std::uint32_t m_s = f32_mant_u32(conservative_scale);
    const std::uint32_t m_k = f32_mant_u32(texels_per_world);
    const std::uint32_t m_t = f32_mant_u32(threshold);
    const int e_sum =
        f32_exp_i32(error) + f32_exp_i32(conservative_scale) + f32_exp_i32(texels_per_world);
    const int e_t = f32_exp_i32(threshold);
    if (e_sum + 2 < e_t) {
        return 0U;
    }
    const ClusterU64 p1 = cluster_u64_mul(m_e, m_s);
    const ClusterU64 lo = cluster_u64_mul(p1.lo, m_k);
    const ClusterU64 hi = cluster_u64_mul(p1.hi, m_k);
    const std::uint32_t w0 = lo.lo;
    const ClusterU64 mid = cluster_u64_add({.lo = lo.hi, .hi = 0U}, hi);
    const std::uint32_t w1 = mid.lo;
    const std::uint32_t w2 = mid.hi;
    if (e_sum <= e_t) {
        const auto diff = static_cast<std::uint32_t>(e_t - e_sum);
        const std::uint32_t t2 = m_t >> (18U - diff);
        const std::uint32_t t1 = m_t << (14U + diff);
        if (w2 < t2 || (w2 == t2 && (w1 < t1 || (w1 == t1 && w0 == 0U)))) {
            return 0U;
        }
    }
    if (resident) {
        return kClusterFeedbackUsed;
    }
    std::uint32_t extra = 0U;
    std::uint32_t num_n = 0U;
    if (w2 >= 128U) {
        extra = 2U;
        num_n = (w2 << 22U) | (w1 >> 10U);
    } else if (w2 >= 64U) {
        extra = 1U;
        num_n = (w2 << 23U) | (w1 >> 9U);
    } else {
        num_n = (w2 << 24U) | (w1 >> 8U);
    }
    const std::uint32_t den_n = m_t << 6U;
    int exp = (e_sum + static_cast<int>(extra)) - e_t;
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
    const std::uint32_t prio = std::clamp(packed, 1U, kClusterFeedbackMaxPriority - 2U);
    return kClusterFeedbackWanted | (prio << kClusterFeedbackPriorityShift);
}

std::uint32_t cluster_shadow_group_feedback(const std::array<float, 3>& center, float radius,
                                            float error, bool resident,
                                            const ClusterShadowView& view,
                                            const ClusterFixedParams& perspective_params) noexcept {
    if (view.fallback == ClusterShadowFallback::VertexDisplacement) {
        return resident ? kClusterFeedbackUsed
                        : kClusterFeedbackWanted |
                              (kClusterFeedbackMaxPriority << kClusterFeedbackPriorityShift);
    }
    if (view.uses_fallback()) {
        return cluster_shadow_ortho_feedback(error, resident, 1.0F, 0.0F, 1.0F);
    }
    if (view.projection_kind == ClusterShadowProjection::Orthographic) {
        return cluster_shadow_ortho_feedback(error, resident, view.texels_per_world, view.threshold,
                                             view.scale.max_scale);
    }
    const float r = std::max(radius, 0.0F);
    float eff_radius = r;
    if (view.scale_ratio > 1.0F) {
        eff_radius = round_up_f32(static_cast<double>(r) * static_cast<double>(view.scale_ratio));
        if (!std::isfinite(eff_radius)) {
            if (!(error < kClusterRootError)) {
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
    return cluster_group_feedback(center, eff_radius, error, resident, view.light_origin_local,
                                  perspective_params);
}

ClusterShadowSelector::ClusterShadowSelector(std::span<const std::uint32_t> group_words,
                                             const ClusterShadowView& light_view,
                                             double mesh_max_extent) noexcept
    : groups(group_words), view(light_view) {
    if (!view.uses_fallback() && view.projection_kind == ClusterShadowProjection::Perspective) {
        const double max_extent = cluster_draw_max_extent(mesh_max_extent, view.light_origin_local);
        perspective =
            make_cluster_fixed_params(view.light_origin_local, view.projection, view.height,
                                      view.near, view.threshold, view.scale.max_scale, max_extent);
    }
}

std::uint32_t ClusterShadowSelector::feedback(std::size_t group) const noexcept {
    const std::size_t at = group * kClusterGroupWords;
    const std::array<float, 3> center{float_of(groups[at + 0U]), float_of(groups[at + 1U]),
                                      float_of(groups[at + 2U])};
    const float radius = float_of(groups[at + 3U]);
    const float error = float_of(groups[at + 4U]);
    const bool resident = (groups[at + 5U] & 1U) != 0U;
    return cluster_shadow_group_feedback(center, radius, error, resident, view, perspective);
}

bool ClusterShadowSelector::includes(
    std::span<const std::uint32_t> descriptor,
    std::span<const std::uint32_t> cached_feedback) const noexcept {
    if (descriptor.size() < kClusterDescWords || descriptor[1] == 0U) {
        return false;
    }
    const auto group_count = groups.size() / kClusterGroupWords;
    const std::int32_t refined = int_of(descriptor[13]);
    const std::int32_t group = int_of(descriptor[14]);
    if (group < 0 || static_cast<std::size_t>(group) >= group_count ||
        (refined >= 0 && static_cast<std::size_t>(refined) >= group_count)) {
        return false;
    }
    const auto used = [&](std::size_t index) {
        const auto word = index < cached_feedback.size() ? cached_feedback[index] : feedback(index);
        return (word & kClusterFeedbackUsed) != 0U;
    };
    return used(static_cast<std::size_t>(group)) &&
           (refined < 0 || !used(static_cast<std::size_t>(refined)));
}

ClusterShadowCutSelection select_cluster_shadow_cut(std::span<const std::uint32_t> groups,
                                                    std::span<const std::uint32_t> clusters,
                                                    const ClusterShadowView& view,
                                                    double mesh_max_extent) {
    ClusterShadowCutSelection out;
    if ((groups.size() % kClusterGroupWords) != 0U || (clusters.size() % kClusterDescWords) != 0U) {
        return out;
    }
    const auto group_count = static_cast<std::uint32_t>(groups.size() / kClusterGroupWords);
    const auto cluster_count = static_cast<std::uint32_t>(clusters.size() / kClusterDescWords);
    out.group_fine.assign(group_count, 0U);
    out.group_feedback.assign(group_count, 0U);

    const ClusterShadowSelector selector(groups, view, mesh_max_extent);
    for (std::uint32_t g = 0U; g < group_count; ++g) {
        const std::uint32_t fb = selector.feedback(g);
        const bool effective_fine = (fb & kClusterFeedbackUsed) == 0U;
        out.group_fine[g] = effective_fine ? 1U : 0U;
        out.group_feedback[g] = fb;
        if ((fb & kClusterFeedbackUsed) != 0U) {
            ++out.used_groups;
        }
        if ((fb & kClusterFeedbackWanted) != 0U) {
            ++out.wanted_groups;
        }
    }

    std::uint64_t total_indices = 0U;
    for (std::uint32_t c = 0U; c < cluster_count; ++c) {
        const std::size_t at = static_cast<std::size_t>(c) * kClusterDescWords;
        const std::uint32_t index_count = clusters[at + 1U];
        if (selector.includes(clusters.subspan(at, kClusterDescWords), out.group_feedback)) {
            out.cut_clusters.push_back(c);
            std::uint64_t next_total = 0U;
            total_indices = checked_add_u64(total_indices, index_count, next_total)
                                ? next_total
                                : std::numeric_limits<std::uint64_t>::max();
        }
    }
    out.cut_index_count =
        static_cast<std::uint32_t>(std::min<std::uint64_t>(total_indices, kMaxU32));
    return out;
}

ClusterCullUniforms
make_cluster_shadow_cull_uniforms(std::uint32_t group_count, std::uint32_t cluster_count,
                                  std::uint32_t output_index_capacity, std::uint32_t cut_index_base,
                                  std::uint32_t scratch_base, double mesh_max_extent,
                                  const ClusterShadowView& view) noexcept {
    if (view.fallback == ClusterShadowFallback::VertexDisplacement) {
        ClusterCullUniforms out;
        out.counts = {group_count, cluster_count, 0U, output_index_capacity};
        out.bases = {cut_index_base, 0U,
                     kClusterFlagWriteCut | kClusterFlagCutOnly | kClusterFlagAllResident,
                     scratch_base};
        return out;
    }
    if (view.uses_fallback()) {
        ClusterCullUniforms out;
        out.counts = {group_count, cluster_count, 0U, output_index_capacity};
        out.bases = {cut_index_base, 0U,
                     kClusterFlagWriteCut | kClusterFlagCutOnly | kClusterFlagOrtho, scratch_base};
        out.error_info = {1.0F, 1.0F, 0.0F, 0.0F};
        return out;
    }
    if (view.projection_kind == ClusterShadowProjection::Orthographic) {
        ClusterCullUniforms out;
        out.counts = {group_count, cluster_count, 0U, output_index_capacity};
        out.bases = {cut_index_base, 0U,
                     kClusterFlagWriteCut | kClusterFlagCutOnly | kClusterFlagOrtho, scratch_base};
        out.error_info = {view.texels_per_world, view.scale.max_scale, 0.0F, view.threshold};
        return out;
    }
    ClusterDrawView draw_view = view.draw_view;
    draw_view.enable_culling = false;
    draw_view.cull_back_faces = false;
    draw_view.plane_count = 0U;
    double extent = mesh_max_extent;
    if (std::isfinite(extent)) {
        for (const float c : draw_view.camera) {
            if (std::isfinite(c)) {
                extent = std::max(extent, std::abs(static_cast<double>(c)));
            }
        }
    }
    ClusterCullUniforms out =
        make_cluster_cull_uniforms(group_count, cluster_count, output_index_capacity,
                                   cut_index_base, 0U, scratch_base, true, extent, draw_view);
    out.bases[2] |= kClusterFlagCutOnly;
    out.view_extra[2] = view.scale_ratio;
    return out;
}

ClusterShadowCutPlan plan_cluster_shadow_cuts(std::span<const ShadowPass> passes,
                                              std::span<const ClusterShadowCasterInput> casters,
                                              float threshold, const ClusterShadowCutBudget& budget,
                                              const Scene3D* scene) {
    ClusterShadowCutPlan plan;
    std::unordered_map<ClusterShadowCutKey, std::size_t, CutKeyHash> by_key;
    std::size_t allocated_cuts = 0U;
    std::uint64_t next_index_words = 0U;
    std::uint64_t next_scratch_words = 0U;
    std::uint64_t next_indirect_words = 0U;

    const auto try_allocate = [&](const ClusterShadowCasterInput& caster,
                                  ClusterShadowCutAllocation& alloc) -> bool {
        if (caster.group_count > kMaxClusterCullGroups ||
            caster.cluster_count > kMaxClusterCullClusters) {
            return false;
        }
        std::uint64_t group_words = 0U;
        std::uint64_t cluster_words = 0U;
        std::uint64_t scratch_body = 0U;
        std::uint64_t scratch_words = 0U;
        std::uint64_t index_bytes = 0U;
        std::uint64_t scratch_bytes = 0U;
        const std::uint64_t indirect_words = kClusterArgsWords;
        const std::uint64_t indirect_bytes = indirect_words * sizeof(std::uint32_t);
        if (!checked_mul_u64(caster.group_count, 2ULL, group_words) ||
            !checked_mul_u64(caster.cluster_count, 5ULL, cluster_words) ||
            !checked_add_u64(3ULL * kClusterArgsWords, group_words, scratch_body) ||
            !checked_add_u64(scratch_body, cluster_words, scratch_words) ||
            !checked_mul_u64(caster.index_capacity, sizeof(std::uint32_t), index_bytes) ||
            !checked_mul_u64(scratch_words, sizeof(std::uint32_t), scratch_bytes)) {
            return false;
        }
        std::uint64_t new_index_words = 0U;
        std::uint64_t new_scratch_words = 0U;
        std::uint64_t new_indirect_words = 0U;
        std::uint64_t new_index_bytes = 0U;
        std::uint64_t new_scratch_bytes = 0U;
        std::uint64_t new_indirect_bytes = 0U;
        if (!checked_add_u64(next_index_words, caster.index_capacity, new_index_words) ||
            !checked_add_u64(next_scratch_words, scratch_words, new_scratch_words) ||
            !checked_add_u64(next_indirect_words, indirect_words, new_indirect_words) ||
            !checked_add_u64(plan.total_index_bytes, index_bytes, new_index_bytes) ||
            !checked_add_u64(plan.total_scratch_bytes, scratch_bytes, new_scratch_bytes) ||
            !checked_add_u64(plan.total_indirect_bytes, indirect_bytes, new_indirect_bytes)) {
            return false;
        }
        if (next_index_words > kMaxU32 || next_scratch_words > kMaxU32 ||
            next_indirect_words > kMaxU32 || new_index_words > kMaxU32 ||
            new_scratch_words > kMaxU32 || new_indirect_words > kMaxU32) {
            return false;
        }
        const std::uint64_t max_index_bytes =
            std::min(budget.max_output_index_bytes, kMaxClusterImmutableBytes);
        const std::uint64_t max_scratch_bytes =
            std::min(budget.max_scratch_bytes, kMaxClusterImmutableBytes);
        const std::uint64_t max_indirect_bytes =
            std::min(budget.max_indirect_bytes, kMaxClusterImmutableBytes);
        if (new_index_bytes > max_index_bytes || new_scratch_bytes > max_scratch_bytes ||
            new_indirect_bytes > max_indirect_bytes) {
            return false;
        }
        if (allocated_cuts >= budget.max_cuts) {
            return false;
        }
        alloc.allocated = true;
        alloc.used_fallback = false;
        alloc.index_offset_words = static_cast<std::uint32_t>(next_index_words);
        alloc.index_count = caster.index_capacity;
        alloc.index_bytes = index_bytes;
        alloc.scratch_offset_words = static_cast<std::uint32_t>(next_scratch_words);
        alloc.scratch_bytes = scratch_bytes;
        alloc.indirect_offset_words = static_cast<std::uint32_t>(next_indirect_words);
        alloc.indirect_bytes = indirect_bytes;
        next_index_words = new_index_words;
        next_scratch_words = new_scratch_words;
        next_indirect_words = new_indirect_words;
        plan.total_index_bytes = new_index_bytes;
        plan.total_scratch_bytes = new_scratch_bytes;
        plan.total_indirect_bytes = new_indirect_bytes;
        ++allocated_cuts;
        return true;
    };

    for (std::size_t pass_index = 0U; pass_index < passes.size(); ++pass_index) {
        const ShadowPass& pass = passes[pass_index];
        const std::array<float, 3>* light_origin = nullptr;
        if (pass.positional && scene != nullptr && pass.light < scene->lights.size()) {
            light_origin = &scene->lights[pass.light].position;
        }
        for (std::size_t draw_index = 0U; draw_index < casters.size(); ++draw_index) {
            const ClusterShadowCasterInput& caster = casters[draw_index];
            if (!shadow_pass_eligible(pass, caster.draw)) {
                ++plan.skipped_ineligible;
                continue;
            }
            const ClusterShadowView view = derive_cluster_shadow_view(
                pass, caster.draw, threshold, light_origin, pass_index, caster.mesh_max_extent);
            const ClusterShadowCutKey key = make_cluster_shadow_cut_key(
                caster.draw_key, pass.light, caster.residency_revision, view, draw_index);
            const auto found = by_key.find(key);
            std::size_t cut_index = 0U;
            if (found != by_key.end()) {
                cut_index = found->second;
                ++plan.cuts[cut_index].pass_ref_count;
            } else {
                cut_index = plan.cuts.size();
                ClusterShadowSharedCut cut;
                cut.key = key;
                cut.view = view;
                cut.group_count = caster.group_count;
                cut.cluster_count = caster.cluster_count;
                cut.index_capacity = caster.index_capacity;
                cut.pass_ref_count = 1U;
                if (view.uses_fallback()) {
                    ++plan.fallback_cuts;
                }
                if (!try_allocate(caster, cut.allocation)) {
                    cut.allocation.allocated = false;
                    cut.allocation.used_fallback = true;
                    ++plan.rejected_overflow;
                }
                by_key.emplace(key, cut_index);
                plan.cuts.push_back(cut);
            }
            plan.assignments.push_back({.pass_index = pass_index,
                                        .draw_index = draw_index,
                                        .draw_key = caster.draw_key,
                                        .cut_index = cut_index,
                                        .clip = view.clip});
        }
    }
    return plan;
}

}
