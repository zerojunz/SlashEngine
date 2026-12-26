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

    const bool front = signed_area > 0;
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
    const auto max_w = static_cast<std::int32_t>(width);
    const auto max_h = static_cast<std::int32_t>(height);
    setup.status = SmallTriangleStatus::Eligible;
    setup.eligible = true;
    setup.vertices = projected;
    setup.area = front ? signed_area : -signed_area;
    setup.start_x = std::min(pixel_bound(min_x), max_w);
    setup.start_y = std::min(pixel_bound(min_y), max_h);
    setup.end_x = std::min(pixel_bound(max_x), max_w);
    setup.end_y = std::min(pixel_bound(max_y), max_h);
    setup.edge_bias = {small_triangle_top_left(projected[1], projected[2]) ? 0 : 1,
                       small_triangle_top_left(projected[2], projected[0]) ? 0 : 1,
                       small_triangle_top_left(projected[0], projected[1]) ? 0 : 1};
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
