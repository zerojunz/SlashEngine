#include "small_triangles.hpp"

#include <bit>
#include <cmath>
#include <limits>

namespace slash::render::detail {

namespace {

[[nodiscard]] bool is_valid_reverse_z(float depth) noexcept {
    return depth > 0.0F && depth <= 1.0F;
}

[[nodiscard]] std::int32_t pixel_bound(std::int32_t coord) noexcept {
    return (coord + static_cast<std::int32_t>(kSmallTriangleHalfSubpixel - 1)) /
           static_cast<std::int32_t>(kSmallTriangleSubpixel);
}

struct ClipOrientation {
    int sign = 0;
    double min_abs_ndc_det = 0.0;
};

[[nodiscard]] ClipOrientation eval_clip_orientation_detail(const Float4& c0, const Float4& c1,
                                                           const Float4& c2) noexcept {
    const std::array<Float4, 3> verts{c0, c1, c2};
    std::array<double, 3> u{};
    std::array<double, 3> v{};
    std::array<double, 3> w{};
    for (std::size_t i = 0; i < 3; ++i) {
        const Float4& c = verts.at(i);
        if (!std::isfinite(c[0]) || !std::isfinite(c[1]) || !std::isfinite(c[3]) ||
            !(c[3] > 0.0F)) {
            return {};
        }
        int exp = 0;
        w.at(i) = std::frexp(static_cast<double>(c[3]), &exp);
        u.at(i) = std::ldexp(static_cast<double>(c[0]), -exp);
        v.at(i) = std::ldexp(static_cast<double>(c[1]), -exp);
    }
    const double dx1 = (u[1] * w[0]) - (u[0] * w[1]);
    const double dy1 = (v[1] * w[0]) - (v[0] * w[1]);
    const double dx2 = (u[2] * w[0]) - (u[0] * w[2]);
    const double dy2 = (v[2] * w[0]) - (v[0] * w[2]);
    const double t1 = dy1 * dx2;
    const double t2 = dx1 * dy2;
    const double det = t1 - t2;
    const double bound =
        8.0 * std::numeric_limits<double>::epsilon() * (std::fabs(t1) + std::fabs(t2));
    if (!std::isfinite(det) || !std::isfinite(bound) || std::fabs(det) <= bound) {
        return {};
    }
    const double w_scale = w[0] * w[0] * w[1] * w[2];
    if (!(w_scale > 0.0) || !std::isfinite(w_scale)) {
        return {};
    }
    const double min_abs_ndc_det = (std::fabs(det) - bound) / w_scale;
    if (!(min_abs_ndc_det > 0.0) || !std::isfinite(min_abs_ndc_det)) {
        return {};
    }
    return {.sign = det > 0.0 ? 1 : -1, .min_abs_ndc_det = min_abs_ndc_det};
}

}

int small_triangle_clip_orientation(const Float4& c0, const Float4& c1, const Float4& c2) noexcept {
    return eval_clip_orientation_detail(c0, c1, c2).sign;
}

SmallTriangleVisBarycentrics
eval_small_triangle_vis_barycentrics(const Float4& c0, const Float4& c1, const Float4& c2,
                                     float pixel_center_x, float pixel_center_y, float inv_width,
                                     float inv_height) noexcept {
    SmallTriangleVisBarycentrics out;
    if (!(inv_width > 0.0F) || !(inv_height > 0.0F) || !std::isfinite(inv_width) ||
        !std::isfinite(inv_height) || !std::isfinite(pixel_center_x) ||
        !std::isfinite(pixel_center_y)) {
        return out;
    }
    const float max_w = std::max({std::fabs(c0[3]), std::fabs(c1[3]), std::fabs(c2[3])});
    if (!(max_w > 0.0F) || !std::isfinite(max_w)) {
        return out;
    }
    const float scale = 1.0F / max_w;
    const float ndc_x = (pixel_center_x * inv_width) * 2.0F - 1.0F;
    const float ndc_y = 1.0F - (pixel_center_y * inv_height) * 2.0F;

    const auto shift = [&](const Float4& c) -> std::array<float, 3> {
        const float w = c[3] * scale;
        return {(c[0] * scale) - (ndc_x * w), (c[1] * scale) - (ndc_y * w), w};
    };
    const std::array<float, 3> r0 = shift(c0);
    const std::array<float, 3> r1 = shift(c1);
    const std::array<float, 3> r2 = shift(c2);

    const float q0 = (r1[0] * r2[1]) - (r1[1] * r2[0]);
    const float q1 = (r2[0] * r0[1]) - (r2[1] * r0[0]);
    const float q2 = (r0[0] * r1[1]) - (r0[1] * r1[0]);
    const float sum = (q0 + q1) + q2;
    if (!(std::fabs(sum) > 1.0e-20F) || !std::isfinite(sum)) {
        return out;
    }

    const float inv_sum = 1.0F / sum;
    const float b0 = q0 * inv_sum;
    const float b1 = q1 * inv_sum;
    const float b2 = q2 * inv_sum;
    if (!std::isfinite(b0) || !std::isfinite(b1) || !std::isfinite(b2)) {
        return out;
    }

    const float e0x = (r1[1] * r2[2]) - (r1[2] * r2[1]);
    const float e1x = (r2[1] * r0[2]) - (r2[2] * r0[1]);
    const float e2x = (r0[1] * r1[2]) - (r0[2] * r1[1]);

    const float e0y = (r1[2] * r2[0]) - (r1[0] * r2[2]);
    const float e1y = (r2[2] * r0[0]) - (r2[0] * r0[2]);
    const float e2y = (r0[2] * r1[0]) - (r0[0] * r1[2]);

    const float kx = 2.0F * inv_width;
    const float ky = -2.0F * inv_height;

    const float dq0_dx = e0x * kx;
    const float dq1_dx = e1x * kx;
    const float dq2_dx = e2x * kx;
    const float ds_dx = (dq0_dx + dq1_dx) + dq2_dx;

    const float dq0_dy = e0y * ky;
    const float dq1_dy = e1y * ky;
    const float dq2_dy = e2y * ky;
    const float ds_dy = (dq0_dy + dq1_dy) + dq2_dy;

    const float db0_dx = (dq0_dx - (b0 * ds_dx)) * inv_sum;
    const float db1_dx = (dq1_dx - (b1 * ds_dx)) * inv_sum;
    const float db2_dx = (dq2_dx - (b2 * ds_dx)) * inv_sum;

    const float db0_dy = (dq0_dy - (b0 * ds_dy)) * inv_sum;
    const float db1_dy = (dq1_dy - (b1 * ds_dy)) * inv_sum;
    const float db2_dy = (dq2_dy - (b2 * ds_dy)) * inv_sum;

    if (!std::isfinite(db0_dx) || !std::isfinite(db1_dx) || !std::isfinite(db2_dx) ||
        !std::isfinite(db0_dy) || !std::isfinite(db1_dy) || !std::isfinite(db2_dy)) {
        return out;
    }

    const float det_j = (db1_dx * db2_dy) - (db1_dy * db2_dx);
    if (!std::isfinite(det_j) || det_j == 0.0F) {
        return out;
    }

    out.b = {b0, b1, b2};
    out.db_dx = {db0_dx, db1_dx, db2_dx};
    out.db_dy = {db0_dy, db1_dy, db2_dy};
    out.front = det_j > 0.0F;
    out.valid = true;
    return out;
}

float eval_small_triangle_depth(const SmallTriangleSetup& setup, std::int64_t wa, std::int64_t wb,
                                std::int64_t wc) noexcept {
    const float az = setup.vertices[0].z;
    const float bz = setup.vertices[1].z;
    const float cz = setup.vertices[2].z;
    if (setup.constant_depth || (az == bz && az == cz)) {
        return az == 0.0F ? 0.0F : az;
    }
    const auto area_d = static_cast<double>(setup.area);
    const double ba = static_cast<double>(wa) / area_d;
    const double bb = static_cast<double>(wb) / area_d;
    const double bc = static_cast<double>(wc) / area_d;
    const auto z =
        static_cast<float>((ba * static_cast<double>(az)) + (bb * static_cast<double>(bz)) +
                           (bc * static_cast<double>(cz)));
    return z == 0.0F ? 0.0F : z;
}

SmallTriangleSetup classify_small_triangle(const std::array<Float4, 3>& clip, std::uint32_t width,
                                           std::uint32_t height, CullMode cull) noexcept {
    SmallTriangleSetup setup;
    if (width == 0U || height == 0U || width > kSmallTriangleMaxViewportExtent ||
        height > kSmallTriangleMaxViewportExtent) {
        setup.status = SmallTriangleStatus::InvalidViewport;
        return setup;
    }
    const std::int64_t max_subpixel_x = std::int64_t{width} * kSmallTriangleSubpixel;
    const std::int64_t max_subpixel_y = std::int64_t{height} * kSmallTriangleSubpixel;
    const auto width_d = static_cast<double>(width);
    const auto height_d = static_cast<double>(height);
    const auto subpixel_d = static_cast<double>(kSmallTriangleSubpixel);
    const float min_normal = std::numeric_limits<float>::min();

    std::array<SmallTriangleVertex, 3> projected{};
    std::array<Float4, 3> ndc_clip{};
    float min_w = std::numeric_limits<float>::infinity();
    float max_w = 0.0F;
    for (std::size_t i = 0; i < 3; ++i) {
        const Float4& v = clip.at(i);
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]) ||
            !std::isfinite(v[3])) {
            setup.status = SmallTriangleStatus::NonFiniteClip;
            return setup;
        }
        if (!(v[3] > 0.0F)) {
            setup.status = SmallTriangleStatus::NonPositiveW;
            return setup;
        }
        if (v[0] < -v[3] || v[0] > v[3] || v[1] < -v[3] || v[1] > v[3] || v[2] < 0.0F ||
            v[2] > v[3]) {
            setup.status = SmallTriangleStatus::Clipped;
            return setup;
        }
        min_w = std::min(min_w, v[3]);
        max_w = std::max(max_w, v[3]);
        const float inv_w = 1.0F / v[3];
        if (!std::isfinite(inv_w) || !(inv_w >= min_normal)) {
            setup.status = SmallTriangleStatus::NonFiniteProjection;
            return setup;
        }
        const float ndc_x = v[0] * inv_w;
        const float ndc_y = v[1] * inv_w;
        float ndc_z = v[2] * inv_w;
        if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y) || !std::isfinite(ndc_z)) {
            setup.status = SmallTriangleStatus::NonFiniteProjection;
            return setup;
        }
        if (ndc_x < -1.0F || ndc_x > 1.0F || ndc_y < -1.0F || ndc_y > 1.0F || ndc_z < 0.0F ||
            ndc_z > 1.0F) {
            setup.status = SmallTriangleStatus::Clipped;
            return setup;
        }
        if (ndc_z == 0.0F) {
            ndc_z = 0.0F;
        }
        ndc_clip.at(i) = {ndc_x, ndc_y, 0.0F, 1.0F};
        const double sx = (static_cast<double>(ndc_x) + 1.0) * 0.5 * width_d;
        const double sy = (1.0 - static_cast<double>(ndc_y)) * 0.5 * height_d;
        const double fx_real = sx * subpixel_d;
        const double fy_real = sy * subpixel_d;
        if (!std::isfinite(fx_real) || !std::isfinite(fy_real) || fx_real < -1.0 ||
            fy_real < -1.0 || fx_real > static_cast<double>(max_subpixel_x) + 1.0 ||
            fy_real > static_cast<double>(max_subpixel_y) + 1.0) {
            setup.status = SmallTriangleStatus::NonFiniteProjection;
            return setup;
        }
        const std::int64_t fx = std::llround(fx_real);
        const std::int64_t fy = std::llround(fy_real);
        if (fx < 0 || fy < 0 || fx > max_subpixel_x || fy > max_subpixel_y) {
            setup.status = SmallTriangleStatus::OutOfBounds;
            return setup;
        }
        projected.at(i) = {
            .x = static_cast<std::int32_t>(fx), .y = static_cast<std::int32_t>(fy), .z = ndc_z};
    }

    const std::int32_t min_x = std::min({projected[0].x, projected[1].x, projected[2].x});
    const std::int32_t max_x = std::max({projected[0].x, projected[1].x, projected[2].x});
    const std::int32_t min_y = std::min({projected[0].y, projected[1].y, projected[2].y});
    const std::int32_t max_y = std::max({projected[0].y, projected[1].y, projected[2].y});
    setup.min_x = min_x;
    setup.min_y = min_y;
    setup.max_x = max_x;
    setup.max_y = max_y;

    const std::int64_t extent_x = std::int64_t{max_x} - std::int64_t{min_x};
    const std::int64_t extent_y = std::int64_t{max_y} - std::int64_t{min_y};
    if (extent_x > kSmallTriangleMaxExtent || extent_y > kSmallTriangleMaxExtent) {
        setup.status = SmallTriangleStatus::TooLarge;
        return setup;
    }

    const auto signed_area = static_cast<std::int32_t>(
        eval_small_triangle_edge(projected[0], projected[1], projected[2].x, projected[2].y));
    if (signed_area == 0) {
        setup.status = SmallTriangleStatus::Degenerate;
        return setup;
    }

    const ClipOrientation clip_orient = eval_clip_orientation_detail(clip[0], clip[1], clip[2]);
    const ClipOrientation ndc_orient =
        eval_clip_orientation_detail(ndc_clip[0], ndc_clip[1], ndc_clip[2]);
    if (clip_orient.sign == 0 || ndc_orient.sign == 0) {
        setup.status = SmallTriangleStatus::Degenerate;
        return setup;
    }
    const int snapped_sign = signed_area > 0 ? 1 : -1;
    if (clip_orient.sign != ndc_orient.sign || clip_orient.sign != snapped_sign) {
        setup.status = SmallTriangleStatus::OrientationMismatch;
        return setup;
    }

    const float scale = 1.0F / max_w;
    const float w_ratio = min_w * scale;
    const double decoder_sum_lower =
        static_cast<double>(w_ratio) * static_cast<double>(w_ratio) * clip_orient.min_abs_ndc_det;
    if (!std::isfinite(scale) || !(scale >= min_normal) || !std::isfinite(w_ratio) ||
        !(w_ratio >= kSmallTriangleMinWRatio) || !std::isfinite(decoder_sum_lower) ||
        !(decoder_sum_lower > kSmallTriangleMinDecoderSum)) {
        setup.status = SmallTriangleStatus::UnsafeDecoder;
        return setup;
    }

    const bool front = snapped_sign > 0;
    setup.front = front;
    setup.constant_depth = projected[0].z == projected[1].z && projected[0].z == projected[2].z;
    if ((cull == CullMode::Back && !front) || (cull == CullMode::Front && front)) {
        setup.status = SmallTriangleStatus::Culled;
        setup.eligible = true;
        setup.vertices = projected;
        setup.area = signed_area;
        return setup;
    }

    if (!front) {
        std::swap(projected[1], projected[2]);
    }
    const auto max_w_px = static_cast<std::int32_t>(width);
    const auto max_h_px = static_cast<std::int32_t>(height);
    setup.status = SmallTriangleStatus::Eligible;
    setup.eligible = true;
    setup.vertices = projected;
    setup.area = front ? signed_area : -signed_area;
    setup.start_x = std::min(pixel_bound(min_x), max_w_px);
    setup.start_y = std::min(pixel_bound(min_y), max_h_px);
    setup.end_x = std::min(pixel_bound(max_x), max_w_px);
    setup.end_y = std::min(pixel_bound(max_y), max_h_px);
    setup.edge_bias = {small_triangle_top_left(projected[1], projected[2]) ? 0 : 1,
                       small_triangle_top_left(projected[2], projected[0]) ? 0 : 1,
                       small_triangle_top_left(projected[0], projected[1]) ? 0 : 1};

    const float inv_width = 1.0F / static_cast<float>(width);
    const float inv_height = 1.0F / static_cast<float>(height);
    bool all_decoded = true;
    visit_small_triangle_hits(setup, [&](const SmallTriangleHit& hit) noexcept {
        if (!all_decoded) {
            return;
        }
        const SmallTriangleVisBarycentrics bary = eval_small_triangle_vis_barycentrics(
            clip[0], clip[1], clip[2], static_cast<float>(hit.x) + 0.5F,
            static_cast<float>(hit.y) + 0.5F, inv_width, inv_height);
        if (!bary.valid || bary.front != front) {
            all_decoded = false;
        }
    });
    if (!all_decoded) {
        return {.status = SmallTriangleStatus::UnsafeDecoder,
                .min_x = min_x,
                .min_y = min_y,
                .max_x = max_x,
                .max_y = max_y};
    }
    return setup;
}

SmallTriangleHits rasterize_small_triangle(const SmallTriangleSetup& setup) noexcept {
    SmallTriangleHits hits{
        .status = setup.status, .eligible = setup.eligible, .front = setup.front};
    visit_small_triangle_hits(setup, [&](const SmallTriangleHit& hit) noexcept {
        if (hits.count < kSmallTriangleMaxHits) {
            hits.items.at(hits.count++) = hit;
        }
    });
    return hits;
}

SmallTriangleHits rasterize_small_triangle(const std::array<Float4, 3>& clip, std::uint32_t width,
                                           std::uint32_t height, CullMode cull) noexcept {
    return rasterize_small_triangle(classify_small_triangle(clip, width, height, cull));
}

SmallTriangleGpuRecord make_small_triangle_gpu_record(const SmallTriangleSetup& setup,
                                                      std::uint32_t rank,
                                                      std::uint32_t job_id_plus_1,
                                                      std::uint32_t triangle_index) noexcept {
    if (setup.status != SmallTriangleStatus::Eligible || !setup.eligible || setup.area <= 0) {
        return {};
    }
    return SmallTriangleGpuRecord{
        .a = {setup.vertices[0].x, setup.vertices[0].y,
              slash::bit_cast<std::int32_t>(setup.vertices[0].z), setup.front ? 1 : 0},
        .b = {setup.vertices[1].x, setup.vertices[1].y,
              slash::bit_cast<std::int32_t>(setup.vertices[1].z), setup.constant_depth ? 1 : 0},
        .c = {setup.vertices[2].x, setup.vertices[2].y,
              slash::bit_cast<std::int32_t>(setup.vertices[2].z), setup.area},
        .info = {rank, kSmallTriangleCullDisabled, job_id_plus_1, triangle_index},
    };
}

SmallTriangleUniforms make_small_triangle_uniforms(std::uint32_t width, std::uint32_t height,
                                                   std::uint32_t triangle_count,
                                                   std::uint32_t flags,
                                                   const SmallTriangleRankLayout& layout) noexcept {
    if (!is_valid_small_triangle_rank_layout(layout)) {
        return {.dims = {width, height, triangle_count, flags}, .rank = {}};
    }
    return {.dims = {width, height, triangle_count, flags},
            .rank = {layout.triangle_bits, layout.triangle_mask, layout.job_count,
                     layout.max_triangles_per_job}};
}

SmallTriangleRankLayout
make_small_triangle_rank_layout(std::uint32_t job_count,
                                std::uint32_t max_triangles_per_job) noexcept {
    if (job_count == 0U || max_triangles_per_job == 0U) {
        return {};
    }
    const std::uint32_t max_triangle = max_triangles_per_job - 1U;
    const auto triangle_bits = static_cast<std::uint32_t>(std::bit_width(max_triangle));
    if (triangle_bits > kSmallTriangleRankBits) {
        return {};
    }
    if (triangle_bits == 0U) {
        return {.triangle_bits = 0U,
                .triangle_mask = 0U,
                .job_count = job_count,
                .max_triangles_per_job = 1U,
                .valid = true};
    }
    if (triangle_bits == kSmallTriangleRankBits) {
        if (job_count != 1U) {
            return {};
        }
        return {.triangle_bits = kSmallTriangleRankBits,
                .triangle_mask = 0xFFFFFFFFU,
                .job_count = 1U,
                .max_triangles_per_job = max_triangles_per_job,
                .valid = true};
    }
    const std::uint32_t job_bits = kSmallTriangleRankBits - triangle_bits;
    const std::uint32_t max_jobs = 1U << job_bits;
    if (job_count > max_jobs) {
        return {};
    }
    return {.triangle_bits = triangle_bits,
            .triangle_mask = (1U << triangle_bits) - 1U,
            .job_count = job_count,
            .max_triangles_per_job = max_triangles_per_job,
            .valid = true};
}

bool is_valid_small_triangle_rank_layout(const SmallTriangleRankLayout& layout) noexcept {
    if (!layout.valid || layout.job_count == 0U || layout.max_triangles_per_job == 0U) {
        return false;
    }
    const std::uint32_t max_triangle = layout.max_triangles_per_job - 1U;
    const auto required_bits = static_cast<std::uint32_t>(std::bit_width(max_triangle));
    if (layout.triangle_bits > kSmallTriangleRankBits || layout.triangle_bits < required_bits) {
        return false;
    }
    if (layout.triangle_bits == 0U) {
        return layout.triangle_mask == 0U && layout.max_triangles_per_job == 1U;
    }
    if (layout.triangle_bits == kSmallTriangleRankBits) {
        return layout.triangle_mask == 0xFFFFFFFFU && layout.job_count == 1U;
    }
    const std::uint32_t expected_mask = (1U << layout.triangle_bits) - 1U;
    if (layout.triangle_mask != expected_mask) {
        return false;
    }
    const std::uint32_t job_bits = kSmallTriangleRankBits - layout.triangle_bits;
    const std::uint32_t max_jobs = 1U << job_bits;
    return layout.job_count <= max_jobs;
}

std::optional<std::uint32_t> pack_small_triangle_rank(const SmallTriangleRankLayout& layout,
                                                      std::uint32_t job_id_plus_1,
                                                      std::uint32_t triangle_index) noexcept {
    if (!is_valid_small_triangle_rank_layout(layout)) {
        return std::nullopt;
    }
    if (job_id_plus_1 == 0U || job_id_plus_1 > layout.job_count ||
        triangle_index >= layout.max_triangles_per_job) {
        return std::nullopt;
    }
    const std::uint32_t job_order = job_id_plus_1 - 1U;
    if (layout.triangle_bits == 0U) {
        return job_order;
    }
    if (layout.triangle_bits == kSmallTriangleRankBits) {
        return triangle_index;
    }
    return (job_order << layout.triangle_bits) | triangle_index;
}

std::optional<SmallTriangleRankId> unpack_small_triangle_rank(const SmallTriangleRankLayout& layout,
                                                              std::uint32_t rank) noexcept {
    if (!is_valid_small_triangle_rank_layout(layout)) {
        return std::nullopt;
    }
    if (layout.triangle_bits == 0U) {
        if (rank >= layout.job_count) {
            return std::nullopt;
        }
        return SmallTriangleRankId{.job_id_plus_1 = rank + 1U, .triangle_index = 0U};
    }
    if (layout.triangle_bits == kSmallTriangleRankBits) {
        if (rank >= layout.max_triangles_per_job) {
            return std::nullopt;
        }
        return SmallTriangleRankId{.job_id_plus_1 = 1U, .triangle_index = rank};
    }
    const std::uint32_t job_order = rank >> layout.triangle_bits;
    const std::uint32_t triangle_index = rank & layout.triangle_mask;
    if (job_order >= layout.job_count || triangle_index >= layout.max_triangles_per_job) {
        return std::nullopt;
    }
    return SmallTriangleRankId{.job_id_plus_1 = job_order + 1U, .triangle_index = triangle_index};
}

std::uint64_t encode_small_triangle_key(float depth, std::uint32_t rank) noexcept {
    if (!is_valid_reverse_z(depth)) {
        return kSmallTriangleEmptyKey;
    }
    const auto depth_bits = slash::bit_cast<std::uint32_t>(depth);
    return join_small_triangle_key({.inverted_rank = ~rank, .depth_bits = depth_bits});
}

SmallTriangleDecodedKey decode_small_triangle_key(std::uint64_t key) noexcept {
    if (key == kSmallTriangleEmptyKey) {
        return {};
    }
    const SmallTriangleKeyWords words = split_small_triangle_key(key);
    const auto depth = slash::bit_cast<float>(words.depth_bits);
    if (!is_valid_reverse_z(depth)) {
        return {};
    }
    return {.valid = true, .depth = depth, .rank = ~words.inverted_rank};
}

bool update_small_triangle_key(std::uint64_t& slot, float depth, std::uint32_t rank) noexcept {
    const std::uint64_t candidate = encode_small_triangle_key(depth, rank);
    if (candidate > slot) {
        slot = candidate;
        return true;
    }
    return false;
}

bool small_triangle_hardware_discarded(std::uint64_t compute_key, float hw_depth,
                                       std::uint32_t hw_rank) noexcept {
    const SmallTriangleDecodedKey winner = decode_small_triangle_key(compute_key);
    if (!winner.valid || !std::isfinite(hw_depth)) {
        return false;
    }
    return winner.depth == hw_depth && winner.rank < hw_rank;
}

bool merge_small_triangle_hardware_hit(SmallTriangleMergePixel& pixel, std::uint64_t compute_key,
                                       float hw_depth, std::uint32_t hw_rank) noexcept {
    if (!std::isfinite(hw_depth)) {
        return false;
    }
    if (small_triangle_hardware_discarded(compute_key, hw_depth, hw_rank)) {
        return false;
    }
    if (hw_depth > pixel.depth) {
        pixel = {.depth = hw_depth, .rank = hw_rank, .has_visibility = true, .from_compute = false};
        return true;
    }
    return false;
}

bool resolve_small_triangle_compute_key(SmallTriangleMergePixel& pixel,
                                        std::uint64_t compute_key) noexcept {
    const SmallTriangleDecodedKey winner = decode_small_triangle_key(compute_key);
    if (!winner.valid) {
        return false;
    }
    if (winner.depth > pixel.depth) {
        pixel = {.depth = winner.depth,
                 .rank = winner.rank,
                 .has_visibility = true,
                 .from_compute = true};
        return true;
    }
    return false;
}

}
