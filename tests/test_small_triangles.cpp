#include "../engine/render/src/small_triangles.hpp"

#include "slash/core/bits.hpp"
#include "slash/render/mesh.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <set>
#include <utility>
#include <vector>

namespace {

namespace detail = slash::render::detail;
using detail::Float4;
using slash::render::CullMode;

constexpr std::uint64_t kSeed = 0x51A54E0600000001ULL;

struct Rng {
    std::uint64_t state = kSeed;

    std::uint64_t next_u64() noexcept {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31U);
    }

    std::int32_t range_i32(std::int32_t lo, std::int32_t hi) noexcept {
        const auto span = static_cast<std::uint64_t>(std::int64_t{hi} - std::int64_t{lo} + 1);
        return static_cast<std::int32_t>(std::int64_t{lo} +
                                         static_cast<std::int64_t>(next_u64() % span));
    }

    float unit_float() noexcept { return static_cast<float>(next_u64() >> 40U) / 16777216.0F; }
};

struct PointI {
    std::int64_t x = 0;
    std::int64_t y = 0;
};

struct OracleHit {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    float depth = 0.0F;

    auto operator<=>(const OracleHit&) const = default;
};

std::int64_t oracle_cross(PointI a, PointI b, PointI p) noexcept {
    return ((b.x - a.x) * (p.y - a.y)) - ((b.y - a.y) * (p.x - a.x));
}

bool oracle_owns_edge(PointI a, PointI b) noexcept {
    if (b.y < a.y) {
        return true;
    }
    if (b.y == a.y && b.x > a.x) {
        return true;
    }
    return false;
}

std::array<Float4, 3> clip_from_subpixel(std::array<PointI, 3> pts, std::array<float, 3> zs,
                                         std::array<float, 3> ws, std::uint32_t width,
                                         std::uint32_t height) noexcept {
    std::array<Float4, 3> out{};
    const double inv_w_px = 1.0 / (static_cast<double>(width) * 256.0);
    const double inv_h_px = 1.0 / (static_cast<double>(height) * 256.0);
    for (std::size_t i = 0; i < 3; ++i) {
        const auto ndc_x =
            static_cast<float>((static_cast<double>(pts.at(i).x) * inv_w_px * 2.0) - 1.0);
        const auto ndc_y =
            static_cast<float>(1.0 - (static_cast<double>(pts.at(i).y) * inv_h_px * 2.0));
        const float w = ws.at(i);
        out.at(i) = {ndc_x * w, ndc_y * w, zs.at(i) * w, w};
    }
    return out;
}

std::array<Float4, 3> clip_from_exact_unit(std::array<PointI, 3> pts, std::array<float, 3> zs,
                                           std::uint32_t width, std::uint32_t height) noexcept {
    return clip_from_subpixel(pts, zs, {1.0F, 1.0F, 1.0F}, width, height);
}

std::vector<OracleHit> oracle_rasterize(const std::array<Float4, 3>& clip, std::uint32_t width,
                                        std::uint32_t height, CullMode cull) {
    std::array<PointI, 3> pts{};
    std::array<float, 3> zs{};
    for (std::size_t i = 0; i < 3; ++i) {
        const float inv_w = 1.0F / clip.at(i)[3];
        const double sx =
            ((static_cast<double>(clip.at(i)[0] * inv_w) + 1.0) * 0.5 * static_cast<double>(width));
        const double sy = ((1.0 - static_cast<double>(clip.at(i)[1] * inv_w)) * 0.5 *
                           static_cast<double>(height));
        pts.at(i) = {.x = std::llround(sx * 256.0), .y = std::llround(sy * 256.0)};
        zs.at(i) = clip.at(i)[2] * inv_w;
    }
    std::int64_t area = oracle_cross(pts[0], pts[1], pts[2]);
    if (area == 0) {
        return {};
    }
    const bool front = area > 0;
    if ((cull == CullMode::Back && !front) || (cull == CullMode::Front && front)) {
        return {};
    }
    if (!front) {
        std::swap(pts[1], pts[2]);
        std::swap(zs[1], zs[2]);
        area = -area;
    }
    const std::int64_t x_lo =
        std::max<std::int64_t>(0, (std::min({pts[0].x, pts[1].x, pts[2].x}) - 128) / 256 - 1);
    const std::int64_t x_hi = std::min<std::int64_t>(
        std::int64_t{width} - 1, (std::max({pts[0].x, pts[1].x, pts[2].x}) + 256) / 256 + 1);
    const std::int64_t y_lo =
        std::max<std::int64_t>(0, (std::min({pts[0].y, pts[1].y, pts[2].y}) - 128) / 256 - 1);
    const std::int64_t y_hi = std::min<std::int64_t>(
        std::int64_t{height} - 1, (std::max({pts[0].y, pts[1].y, pts[2].y}) + 256) / 256 + 1);
    std::vector<OracleHit> out;
    for (std::int64_t py = y_lo; py <= y_hi; ++py) {
        for (std::int64_t px = x_lo; px <= x_hi; ++px) {
            const PointI p{.x = (px * 256) + 128, .y = (py * 256) + 128};
            const std::int64_t e0 = oracle_cross(pts[1], pts[2], p);
            const std::int64_t e1 = oracle_cross(pts[2], pts[0], p);
            const std::int64_t e2 = oracle_cross(pts[0], pts[1], p);
            const bool in0 = e0 > 0 || (e0 == 0 && oracle_owns_edge(pts[1], pts[2]));
            const bool in1 = e1 > 0 || (e1 == 0 && oracle_owns_edge(pts[2], pts[0]));
            const bool in2 = e2 > 0 || (e2 == 0 && oracle_owns_edge(pts[0], pts[1]));
            if (in0 && in1 && in2) {
                const double b0 = static_cast<double>(e0) / static_cast<double>(area);
                const double b1 = static_cast<double>(e1) / static_cast<double>(area);
                const double b2 = static_cast<double>(e2) / static_cast<double>(area);
                auto z = static_cast<float>((b0 * static_cast<double>(zs[0])) +
                                            (b1 * static_cast<double>(zs[1])) +
                                            (b2 * static_cast<double>(zs[2])));
                if (z == 0.0F) {
                    z = 0.0F;
                }
                out.push_back({.x = static_cast<std::uint32_t>(px),
                               .y = static_cast<std::uint32_t>(py),
                               .depth = z});
            }
        }
    }
    return out;
}

struct PointF {
    double x = 0.0;
    double y = 0.0;
};

struct RefVisBarycentrics {
    std::array<float, 3> b{1.0F, 0.0F, 0.0F};
    std::array<float, 3> db_dx{};
    std::array<float, 3> db_dy{};
    bool front = true;
    bool valid = false;
};

RefVisBarycentrics ref_eval_vis_barycentrics(const Float4& c0, const Float4& c1, const Float4& c2,
                                             float pixel_center_x, float pixel_center_y,
                                             float inv_width, float inv_height) noexcept {
    RefVisBarycentrics out;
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

std::array<Float4, 3> clip_from_subpixel_f(std::array<PointF, 3> pts, std::array<float, 3> zs,
                                           std::array<float, 3> ws, std::uint32_t width,
                                           std::uint32_t height) noexcept {
    std::array<Float4, 3> out{};
    const double inv_w_px = 1.0 / (static_cast<double>(width) * 256.0);
    const double inv_h_px = 1.0 / (static_cast<double>(height) * 256.0);
    for (std::size_t i = 0; i < 3; ++i) {
        const auto ndc_x = static_cast<float>((pts.at(i).x * inv_w_px * 2.0) - 1.0);
        const auto ndc_y = static_cast<float>(1.0 - (pts.at(i).y * inv_h_px * 2.0));
        const float w = ws.at(i);
        out.at(i) = {ndc_x * w, ndc_y * w, zs.at(i) * w, w};
    }
    return out;
}

int ref_orient_clip(const std::array<Float4, 3>& clip) noexcept {
    std::array<double, 3> u{};
    std::array<double, 3> v{};
    std::array<double, 3> w{};
    for (std::size_t i = 0; i < 3; ++i) {
        int exp = 0;
        w.at(i) = std::frexp(static_cast<double>(clip.at(i)[3]), &exp);
        u.at(i) = std::ldexp(static_cast<double>(clip.at(i)[0]), -exp);
        v.at(i) = std::ldexp(static_cast<double>(clip.at(i)[1]), -exp);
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
        return 0;
    }
    return det > 0.0 ? 1 : -1;
}

int ref_expected_sign(const std::array<Float4, 3>& clip) noexcept {
    const int clip_sign = ref_orient_clip(clip);
    std::array<Float4, 3> ndc_clip{};
    for (std::size_t i = 0; i < 3; ++i) {
        const float inv_w = 1.0F / clip.at(i)[3];
        ndc_clip.at(i) = {clip.at(i)[0] * inv_w, clip.at(i)[1] * inv_w, 0.0F, 1.0F};
    }
    const int ndc_sign = ref_orient_clip(ndc_clip);
    if (clip_sign == 0 || ndc_sign == 0 || clip_sign != ndc_sign) {
        return 0;
    }
    return clip_sign;
}

void check_emitted_samples_decode(const std::array<Float4, 3>& clip,
                                  const detail::SmallTriangleSetup& setup, std::uint32_t width,
                                  std::uint32_t height) {
    const float inv_w = 1.0F / static_cast<float>(width);
    const float inv_h = 1.0F / static_cast<float>(height);
    detail::visit_small_triangle_hits(setup, [&](const detail::SmallTriangleHit& hit) {
        const RefVisBarycentrics bary =
            ref_eval_vis_barycentrics(clip[0], clip[1], clip[2], static_cast<float>(hit.x) + 0.5F,
                                      static_cast<float>(hit.y) + 0.5F, inv_w, inv_h);
        REQUIRE(bary.valid);
        CHECK(bary.front == setup.front);
    });
}

struct SoftwareDepthTie {
    bool valid = false;
    int layer = 0;
    std::uint32_t mesh = 0;
    float depth = 0.0F;
    std::uint64_t ordinal = 0;
    std::uint32_t primitive = 0;
};

bool software_depth_tie_before(const SoftwareDepthTie& a, const SoftwareDepthTie& b) noexcept {
    if (!b.valid) {
        return false;
    }
    if (a.layer != b.layer) {
        return a.layer < b.layer;
    }
    if (a.mesh != b.mesh) {
        return a.mesh < b.mesh;
    }
    if (a.depth != b.depth) {
        return a.depth < b.depth;
    }
    if (a.ordinal != b.ordinal) {
        return a.ordinal < b.ordinal;
    }
    return a.primitive < b.primitive;
}

void check_matches_oracle(const std::array<Float4, 3>& clip, std::uint32_t width,
                          std::uint32_t height, CullMode cull) {
    const detail::SmallTriangleSetup setup =
        detail::classify_small_triangle(clip, width, height, cull);
    REQUIRE(setup.eligible);
    const detail::SmallTriangleHits hits = detail::rasterize_small_triangle(setup);
    CHECK(hits.eligible);
    CHECK(hits.status == setup.status);
    CHECK(hits.count <= detail::kSmallTriangleMaxHits);

    std::vector<OracleHit> visited;
    detail::visit_small_triangle_hits(setup, [&](const detail::SmallTriangleHit& hit) {
        visited.push_back({.x = hit.x, .y = hit.y, .depth = hit.depth});
    });
    REQUIRE(visited.size() == hits.count);
    for (std::size_t i = 0; i < visited.size(); ++i) {
        CHECK(visited[i].x == hits.items.at(i).x);
        CHECK(visited[i].y == hits.items.at(i).y);
        CHECK(slash::bit_cast<std::uint32_t>(visited[i].depth) ==
              slash::bit_cast<std::uint32_t>(hits.items.at(i).depth));
    }

    const std::vector<OracleHit> expected = oracle_rasterize(clip, width, height, cull);
    REQUIRE(visited.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(visited[i].x == expected[i].x);
        CHECK(visited[i].y == expected[i].y);
        CHECK(slash::bit_cast<std::uint32_t>(visited[i].depth) ==
              slash::bit_cast<std::uint32_t>(expected[i].depth));
    }
}

}

TEST_CASE("small triangles GPU layouts, cull codes, and key word packing") {
    static_assert(sizeof(detail::SmallTriangleKeyWords) == 8);
    static_assert(alignof(detail::SmallTriangleKeyWords) == 4);
    static_assert(offsetof(detail::SmallTriangleKeyWords, inverted_rank) == 0);
    static_assert(offsetof(detail::SmallTriangleKeyWords, depth_bits) == 4);
    static_assert(sizeof(detail::SmallTriangleUniforms) == 32);
    static_assert(alignof(detail::SmallTriangleUniforms) == 16);
    static_assert(offsetof(detail::SmallTriangleUniforms, dims) == 0);
    static_assert(offsetof(detail::SmallTriangleUniforms, rank) == 16);
    static_assert(sizeof(detail::SmallTriangleGpuRecord) == 64);
    static_assert(alignof(detail::SmallTriangleGpuRecord) == 16);
    static_assert(offsetof(detail::SmallTriangleGpuRecord, a) == 0);
    static_assert(offsetof(detail::SmallTriangleGpuRecord, b) == 16);
    static_assert(offsetof(detail::SmallTriangleGpuRecord, c) == 32);
    static_assert(offsetof(detail::SmallTriangleGpuRecord, info) == 48);

    CHECK(detail::small_triangle_cull_code(CullMode::Disabled) ==
          detail::kSmallTriangleCullDisabled);
    CHECK(detail::small_triangle_cull_code(CullMode::Back) == detail::kSmallTriangleCullBack);
    CHECK(detail::small_triangle_cull_code(CullMode::Front) == detail::kSmallTriangleCullFront);

    const detail::SmallTriangleRankLayout layout = detail::make_small_triangle_rank_layout(4U, 16U);
    REQUIRE(layout.valid);
    const detail::SmallTriangleUniforms uniforms =
        detail::make_small_triangle_uniforms(64U, 32U, 7U, 3U, layout);
    CHECK(uniforms.dims == std::array<std::uint32_t, 4>{64U, 32U, 7U, 3U});
    CHECK(uniforms.rank == std::array<std::uint32_t, 4>{4U, 15U, 4U, 16U});

    const detail::SmallTriangleUniforms invalid_uniforms =
        detail::make_small_triangle_uniforms(64U, 32U, 7U, 3U, {});
    CHECK(invalid_uniforms.rank == std::array<std::uint32_t, 4>{0U, 0U, 0U, 0U});

    const auto clip = clip_from_exact_unit({PointI{128, 128}, PointI{128, 640}, PointI{640, 128}},
                                           {0.25F, 0.5F, 0.75F}, 16U, 16U);
    const detail::SmallTriangleSetup setup =
        detail::classify_small_triangle(clip, 16U, 16U, CullMode::Front);
    REQUIRE(setup.status == detail::SmallTriangleStatus::Eligible);
    CHECK(!setup.front);
    const detail::SmallTriangleGpuRecord record =
        detail::make_small_triangle_gpu_record(setup, 42U, 2U, 10U);
    CHECK(record.a ==
          std::array<std::int32_t, 4>{128, 128, slash::bit_cast<std::int32_t>(0.25F), 0});
    CHECK(record.b ==
          std::array<std::int32_t, 4>{640, 128, slash::bit_cast<std::int32_t>(0.75F), 0});
    CHECK(record.c ==
          std::array<std::int32_t, 4>{128, 640, slash::bit_cast<std::int32_t>(0.5F), 262144});
    CHECK(record.info ==
          std::array<std::uint32_t, 4>{42U, detail::kSmallTriangleCullDisabled, 2U, 10U});

    const auto const_cw_clip = clip_from_exact_unit(
        {PointI{128, 128}, PointI{640, 128}, PointI{128, 640}}, {0.625F, 0.625F, 0.625F}, 16U, 16U);
    const detail::SmallTriangleSetup const_cw_setup =
        detail::classify_small_triangle(const_cw_clip, 16U, 16U, CullMode::Back);
    REQUIRE(const_cw_setup.status == detail::SmallTriangleStatus::Eligible);
    CHECK(const_cw_setup.front);
    CHECK(const_cw_setup.constant_depth);
    const detail::SmallTriangleGpuRecord const_cw_record =
        detail::make_small_triangle_gpu_record(const_cw_setup, 9U, 5U, 3U);
    const auto const_z_bits = slash::bit_cast<std::int32_t>(0.625F);
    CHECK(const_cw_record.a == std::array<std::int32_t, 4>{128, 128, const_z_bits, 1});
    CHECK(const_cw_record.b == std::array<std::int32_t, 4>{640, 128, const_z_bits, 1});
    CHECK(const_cw_record.c == std::array<std::int32_t, 4>{128, 640, const_z_bits, 262144});
    CHECK(const_cw_record.info ==
          std::array<std::uint32_t, 4>{9U, detail::kSmallTriangleCullDisabled, 5U, 3U});

    const detail::SmallTriangleSetup culled =
        detail::classify_small_triangle(clip, 16U, 16U, CullMode::Back);
    REQUIRE(culled.status == detail::SmallTriangleStatus::Culled);
    const detail::SmallTriangleGpuRecord empty_record =
        detail::make_small_triangle_gpu_record(culled, 42U, 2U, 10U);
    CHECK(empty_record.info == std::array<std::uint32_t, 4>{0U, 0U, 0U, 0U});

    const std::uint64_t key = detail::encode_small_triangle_key(0.5F, 0x12345678U);
    const detail::SmallTriangleKeyWords words = detail::split_small_triangle_key(key);
    CHECK(words.inverted_rank == ~0x12345678U);
    CHECK(words.depth_bits == slash::bit_cast<std::uint32_t>(0.5F));
    CHECK(detail::join_small_triangle_key(words) == key);
    if constexpr (std::endian::native == std::endian::little) {
        const auto native_words = std::bit_cast<detail::SmallTriangleKeyWords>(key);
        CHECK(native_words.inverted_rank == words.inverted_rank);
        CHECK(native_words.depth_bits == words.depth_bits);
    }
}

TEST_CASE("small triangles exact sample centers, top-left rule, shared edges, and Y inversion") {
    constexpr std::uint32_t kSize = 16U;

    const auto cw_square_a = clip_from_exact_unit(
        {PointI{128, 128}, PointI{640, 128}, PointI{640, 640}}, {0.4F, 0.4F, 0.4F}, kSize, kSize);
    const auto cw_square_b = clip_from_exact_unit(
        {PointI{128, 128}, PointI{640, 640}, PointI{128, 640}}, {0.4F, 0.4F, 0.4F}, kSize, kSize);
    check_matches_oracle(cw_square_a, kSize, kSize, CullMode::Back);
    check_matches_oracle(cw_square_b, kSize, kSize, CullMode::Back);

    std::array<int, std::size_t{kSize} * kSize> hits_per_pixel{};
    for (const auto& tri : {cw_square_a, cw_square_b}) {
        const detail::SmallTriangleHits hits =
            detail::rasterize_small_triangle(tri, kSize, kSize, CullMode::Back);
        for (const detail::SmallTriangleHit& hit : hits.span()) {
            ++hits_per_pixel.at((std::size_t{hit.y} * kSize) + hit.x);
        }
    }
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const int expected = (x < 2U && y < 2U) ? 1 : 0;
            CHECK(hits_per_pixel.at((std::size_t{y} * kSize) + x) == expected);
        }
    }

    const auto top_y_tri = clip_from_exact_unit({PointI{256, 0}, PointI{768, 0}, PointI{512, 512}},
                                                {0.8F, 0.8F, 0.8F}, kSize, kSize);
    const detail::SmallTriangleHits top_hits =
        detail::rasterize_small_triangle(top_y_tri, kSize, kSize, CullMode::Back);
    REQUIRE(top_hits.eligible);
    REQUIRE(top_hits.count == 2U);
    CHECK(top_hits.items[0].x == 1U);
    CHECK(top_hits.items[0].y == 0U);
    CHECK(top_hits.items[1].x == 2U);
    CHECK(top_hits.items[1].y == 0U);
    check_matches_oracle(top_y_tri, kSize, kSize, CullMode::Back);

    const auto bottom_y_tri =
        clip_from_exact_unit({PointI{256, 3584}, PointI{768, 3584}, PointI{512, 4096}},
                             {0.8F, 0.8F, 0.8F}, kSize, kSize);
    const detail::SmallTriangleHits bottom_hits =
        detail::rasterize_small_triangle(bottom_y_tri, kSize, kSize, CullMode::Back);
    REQUIRE(bottom_hits.eligible);
    REQUIRE(bottom_hits.count == 2U);
    CHECK(bottom_hits.items[0].x == 1U);
    CHECK(bottom_hits.items[0].y == 14U);
    CHECK(bottom_hits.items[1].x == 2U);
    CHECK(bottom_hits.items[1].y == 14U);
    check_matches_oracle(bottom_y_tri, kSize, kSize, CullMode::Back);

    const auto four_corners = std::array<std::array<PointI, 3>, 4>{{
        {PointI{128, 128}, PointI{384, 384}, PointI{128, 384}},
        {PointI{384, 128}, PointI{384, 384}, PointI{128, 128}},
        {PointI{384, 128}, PointI{640, 128}, PointI{384, 384}},
        {PointI{640, 128}, PointI{640, 384}, PointI{384, 384}},
    }};
    std::array<int, std::size_t{kSize} * kSize> corner_counts{};
    for (const auto& pts : four_corners) {
        const auto tri = clip_from_exact_unit(pts, {0.5F, 0.5F, 0.5F}, kSize, kSize);
        const detail::SmallTriangleHits hits =
            detail::rasterize_small_triangle(tri, kSize, kSize, CullMode::Disabled);
        REQUIRE(hits.eligible);
        for (const detail::SmallTriangleHit& hit : hits.span()) {
            ++corner_counts.at((std::size_t{hit.y} * kSize) + hit.x);
        }
        check_matches_oracle(tri, kSize, kSize, CullMode::Disabled);
    }
    CHECK(corner_counts[0] == 1);
    CHECK(corner_counts[1] == 1);
    for (std::size_t i = 2; i < corner_counts.size(); ++i) {
        CHECK(corner_counts[i] == 0);
    }

    const auto shared_fan = std::array<std::array<PointI, 3>, 4>{{
        {PointI{640, 640}, PointI{128, 128}, PointI{640, 128}},
        {PointI{640, 640}, PointI{640, 128}, PointI{1152, 640}},
        {PointI{640, 640}, PointI{1152, 640}, PointI{640, 1152}},
        {PointI{640, 640}, PointI{640, 1152}, PointI{128, 640}},
    }};
    std::array<int, std::size_t{kSize} * kSize> fan_counts{};
    for (const auto& pts : shared_fan) {
        const auto tri = clip_from_exact_unit(pts, {0.5F, 0.5F, 0.5F}, kSize, kSize);
        const detail::SmallTriangleHits hits =
            detail::rasterize_small_triangle(tri, kSize, kSize, CullMode::Disabled);
        REQUIRE(hits.eligible);
        for (const detail::SmallTriangleHit& hit : hits.span()) {
            ++fan_counts.at((std::size_t{hit.y} * kSize) + hit.x);
        }
        check_matches_oracle(tri, kSize, kSize, CullMode::Disabled);
    }
    CHECK(fan_counts.at((std::size_t{2} * kSize) + 2U) == 1);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            CHECK(fan_counts.at((std::size_t{y} * kSize) + x) <= 1);
        }
    }

    const auto exact_center_right_edge = clip_from_exact_unit(
        {PointI{128, 128}, PointI{384, 128}, PointI{384, 384}}, {0.6F, 0.6F, 0.6F}, kSize, kSize);
    const detail::SmallTriangleHits right_edge_hits =
        detail::rasterize_small_triangle(exact_center_right_edge, kSize, kSize, CullMode::Back);
    REQUIRE(right_edge_hits.count == 1U);
    CHECK(right_edge_hits.items[0].x == 0U);
    CHECK(right_edge_hits.items[0].y == 0U);

    const auto one_subpx_left = clip_from_exact_unit(
        {PointI{129, 128}, PointI{384, 128}, PointI{384, 384}}, {0.6F, 0.6F, 0.6F}, kSize, kSize);
    const detail::SmallTriangleHits miss_hits =
        detail::rasterize_small_triangle(one_subpx_left, kSize, kSize, CullMode::Back);
    REQUIRE(miss_hits.eligible);
    CHECK(miss_hits.count == 0U);

    const auto one_subpx_up = clip_from_exact_unit(
        {PointI{128, 129}, PointI{384, 128}, PointI{384, 384}}, {0.6F, 0.6F, 0.6F}, kSize, kSize);
    const detail::SmallTriangleHits miss_up_hits =
        detail::rasterize_small_triangle(one_subpx_up, kSize, kSize, CullMode::Back);
    REQUIRE(miss_up_hits.eligible);
    CHECK(miss_up_hits.count == 0U);
}

TEST_CASE("small triangles windings, cull modes, tiny/subpixel, empty, and 4px boundary") {
    constexpr std::uint32_t kSize = 16U;
    const auto cw_tri = clip_from_exact_unit({PointI{100, 100}, PointI{900, 200}, PointI{300, 900}},
                                             {0.5F, 0.5F, 0.5F}, kSize, kSize);
    const auto ccw_tri = clip_from_exact_unit(
        {PointI{100, 100}, PointI{300, 900}, PointI{900, 200}}, {0.5F, 0.5F, 0.5F}, kSize, kSize);

    const detail::SmallTriangleHits cw_back =
        detail::rasterize_small_triangle(cw_tri, kSize, kSize, CullMode::Back);
    const detail::SmallTriangleHits cw_front =
        detail::rasterize_small_triangle(cw_tri, kSize, kSize, CullMode::Front);
    const detail::SmallTriangleHits cw_none =
        detail::rasterize_small_triangle(cw_tri, kSize, kSize, CullMode::Disabled);
    CHECK(cw_back.status == detail::SmallTriangleStatus::Eligible);
    CHECK(cw_back.front);
    CHECK(cw_back.count > 0U);
    CHECK(cw_front.status == detail::SmallTriangleStatus::Culled);
    CHECK(cw_front.eligible);
    CHECK(cw_front.front);
    CHECK(cw_front.count == 0U);
    CHECK(cw_none.status == detail::SmallTriangleStatus::Eligible);
    CHECK(cw_none.count == cw_back.count);

    const detail::SmallTriangleHits ccw_back =
        detail::rasterize_small_triangle(ccw_tri, kSize, kSize, CullMode::Back);
    const detail::SmallTriangleHits ccw_front =
        detail::rasterize_small_triangle(ccw_tri, kSize, kSize, CullMode::Front);
    const detail::SmallTriangleHits ccw_none =
        detail::rasterize_small_triangle(ccw_tri, kSize, kSize, CullMode::Disabled);
    CHECK(ccw_back.status == detail::SmallTriangleStatus::Culled);
    CHECK(ccw_back.eligible);
    CHECK(!ccw_back.front);
    CHECK(ccw_back.count == 0U);
    CHECK(ccw_front.status == detail::SmallTriangleStatus::Eligible);
    CHECK(!ccw_front.front);
    REQUIRE(ccw_front.count == cw_back.count);
    CHECK(ccw_none.count == cw_back.count);
    for (std::uint8_t i = 0; i < cw_back.count; ++i) {
        CHECK(ccw_front.items.at(i).x == cw_back.items.at(i).x);
        CHECK(ccw_front.items.at(i).y == cw_back.items.at(i).y);
        CHECK(slash::bit_cast<std::uint32_t>(ccw_front.items.at(i).depth) ==
              slash::bit_cast<std::uint32_t>(cw_back.items.at(i).depth));
    }

    const auto between_centers = clip_from_exact_unit(
        {PointI{129, 129}, PointI{383, 130}, PointI{200, 383}}, {0.3F, 0.3F, 0.3F}, kSize, kSize);
    const detail::SmallTriangleHits empty_hits =
        detail::rasterize_small_triangle(between_centers, kSize, kSize, CullMode::Disabled);
    CHECK(empty_hits.status == detail::SmallTriangleStatus::Eligible);
    CHECK(empty_hits.count == 0U);

    const auto area_one = clip_from_exact_unit(
        {PointI{128, 128}, PointI{129, 128}, PointI{128, 129}}, {0.7F, 0.7F, 0.7F}, kSize, kSize);
    const detail::SmallTriangleSetup area_one_setup =
        detail::classify_small_triangle(area_one, kSize, kSize, CullMode::Disabled);
    REQUIRE(area_one_setup.status == detail::SmallTriangleStatus::Eligible);
    CHECK(area_one_setup.area == 1);
    const detail::SmallTriangleHits area_one_hits =
        detail::rasterize_small_triangle(area_one_setup);
    REQUIRE(area_one_hits.count == 1U);
    CHECK(area_one_hits.items[0].x == 0U);
    CHECK(area_one_hits.items[0].y == 0U);

    const auto exact_4px_a =
        clip_from_exact_unit({PointI{128, 128}, PointI{1152, 128}, PointI{1152, 1152}},
                             {0.5F, 0.5F, 0.5F}, kSize, kSize);
    const detail::SmallTriangleSetup setup_4px_a =
        detail::classify_small_triangle(exact_4px_a, kSize, kSize, CullMode::Disabled);
    REQUIRE(setup_4px_a.status == detail::SmallTriangleStatus::Eligible);
    CHECK(setup_4px_a.end_x - setup_4px_a.start_x == 4);
    CHECK(setup_4px_a.end_y - setup_4px_a.start_y == 4);
    check_matches_oracle(exact_4px_a, kSize, kSize, CullMode::Disabled);

    const auto exact_4px_b = clip_from_exact_unit(
        {PointI{129, 129}, PointI{1153, 129}, PointI{129, 1153}}, {0.5F, 0.5F, 0.5F}, kSize, kSize);
    const detail::SmallTriangleSetup setup_4px_b =
        detail::classify_small_triangle(exact_4px_b, kSize, kSize, CullMode::Disabled);
    REQUIRE(setup_4px_b.status == detail::SmallTriangleStatus::Eligible);
    CHECK(setup_4px_b.end_x - setup_4px_b.start_x == 4);
    CHECK(setup_4px_b.end_y - setup_4px_b.start_y == 4);
    check_matches_oracle(exact_4px_b, kSize, kSize, CullMode::Disabled);

    const auto wide_sliver = clip_from_exact_unit(
        {PointI{128, 128}, PointI{1153, 128}, PointI{512, 129}}, {0.5F, 0.5F, 0.5F}, kSize, kSize);
    const detail::SmallTriangleSetup wide_setup =
        detail::classify_small_triangle(wide_sliver, kSize, kSize, CullMode::Disabled);
    CHECK(wide_setup.status == detail::SmallTriangleStatus::TooLarge);
    CHECK(!wide_setup.eligible);

    const auto tall_sliver = clip_from_exact_unit(
        {PointI{128, 128}, PointI{129, 512}, PointI{128, 1153}}, {0.5F, 0.5F, 0.5F}, kSize, kSize);
    const detail::SmallTriangleSetup tall_setup =
        detail::classify_small_triangle(tall_sliver, kSize, kSize, CullMode::Disabled);
    CHECK(tall_setup.status == detail::SmallTriangleStatus::TooLarge);
    CHECK(!tall_setup.eligible);

    const auto max_extent_full = clip_from_exact_unit(
        {PointI{0, 0}, PointI{1024, 0}, PointI{1024, 1024}}, {0.5F, 0.5F, 0.5F}, kSize, kSize);
    const auto full_b = clip_from_exact_unit({PointI{0, 0}, PointI{1024, 1024}, PointI{0, 1024}},
                                             {0.5F, 0.5F, 0.5F}, kSize, kSize);
    const detail::SmallTriangleHits hits_a =
        detail::rasterize_small_triangle(max_extent_full, kSize, kSize, CullMode::Disabled);
    const detail::SmallTriangleHits hits_b =
        detail::rasterize_small_triangle(full_b, kSize, kSize, CullMode::Disabled);
    CHECK(hits_a.count + hits_b.count == 16U);
    check_matches_oracle(max_extent_full, kSize, kSize, CullMode::Disabled);
    check_matches_oracle(full_b, kSize, kSize, CullMode::Disabled);
}

TEST_CASE("small triangles deterministic random coverage matches independent oracle") {
    Rng rng;
    constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 5> kViewports{{
        {8U, 8U},
        {1920U, 1080U},
        {17U, 16384U},
        {16384U, 17U},
        {16384U, 16384U},
    }};
    constexpr std::array<CullMode, 3> kCulls{CullMode::Back, CullMode::Front, CullMode::Disabled};

    for (const auto& [w, h] : kViewports) {
        std::size_t eligible_count = 0U;
        std::size_t covered_count = 0U;
        std::size_t culled_count = 0U;
        const auto max_x = static_cast<std::int32_t>(w * 256U);
        const auto max_y = static_cast<std::int32_t>(h * 256U);
        const std::int32_t span_x = std::min(1020, max_x);
        const std::int32_t span_y = std::min(1020, max_y);
        for (int i = 0; i < 400; ++i) {
            const std::int32_t base_x = rng.range_i32(0, max_x - span_x);
            const std::int32_t base_y = rng.range_i32(0, max_y - span_y);
            const std::array<PointI, 3> pts{{
                {.x = base_x + rng.range_i32(0, span_x), .y = base_y + rng.range_i32(0, span_y)},
                {.x = base_x + rng.range_i32(0, span_x), .y = base_y + rng.range_i32(0, span_y)},
                {.x = base_x + rng.range_i32(0, span_x), .y = base_y + rng.range_i32(0, span_y)},
            }};
            const std::int64_t snapped_area = oracle_cross(pts[0], pts[1], pts[2]);
            if (snapped_area == 0) {
                continue;
            }
            const std::array<float, 3> zs{rng.unit_float(), rng.unit_float(), rng.unit_float()};
            const std::array<float, 3> ws{0.5F + (rng.unit_float() * 3.5F),
                                          0.5F + (rng.unit_float() * 3.5F),
                                          0.5F + (rng.unit_float() * 3.5F)};
            const auto clip = clip_from_subpixel(pts, zs, ws, w, h);
            const int expected_sign = ref_expected_sign(clip);
            const int snapped_sign = snapped_area > 0 ? 1 : -1;
            if (expected_sign != snapped_sign) {
                continue;
            }
            const std::array<PointI, 3> oracle_pts = [&] {
                std::array<PointI, 3> p{};
                for (std::size_t k = 0; k < 3; ++k) {
                    const float inv_w = 1.0F / clip.at(k)[3];
                    const double sx = (static_cast<double>(clip.at(k)[0] * inv_w) + 1.0) * 0.5 *
                                      static_cast<double>(w);
                    const double sy = (1.0 - static_cast<double>(clip.at(k)[1] * inv_w)) * 0.5 *
                                      static_cast<double>(h);
                    p.at(k) = {.x = std::llround(sx * 256.0), .y = std::llround(sy * 256.0)};
                }
                return p;
            }();
            const std::int64_t reproj_area =
                oracle_cross(oracle_pts[0], oracle_pts[1], oracle_pts[2]);
            if (reproj_area == 0 || (reproj_area > 0 ? 1 : -1) != expected_sign) {
                continue;
            }
            const std::int64_t min_ox =
                std::min({oracle_pts[0].x, oracle_pts[1].x, oracle_pts[2].x});
            const std::int64_t max_ox =
                std::max({oracle_pts[0].x, oracle_pts[1].x, oracle_pts[2].x});
            const std::int64_t min_oy =
                std::min({oracle_pts[0].y, oracle_pts[1].y, oracle_pts[2].y});
            const std::int64_t max_oy =
                std::max({oracle_pts[0].y, oracle_pts[1].y, oracle_pts[2].y});
            if (min_ox < 0 || min_oy < 0 || max_ox > max_x || max_oy > max_y ||
                (max_ox - min_ox) > 1024 || (max_oy - min_oy) > 1024) {
                continue;
            }
            const double min_area_px = std::fabs(static_cast<double>(reproj_area)) /
                                       (static_cast<double>(w) * static_cast<double>(h) * 16384.0);
            if (min_area_px < 1.0e-12) {
                continue;
            }
            ++eligible_count;
            for (const CullMode cull : kCulls) {
                const detail::SmallTriangleSetup setup =
                    detail::classify_small_triangle(clip, w, h, cull);
                REQUIRE(setup.eligible);
                if (setup.status == detail::SmallTriangleStatus::Culled) {
                    ++culled_count;
                } else {
                    REQUIRE(setup.status == detail::SmallTriangleStatus::Eligible);
                    check_emitted_samples_decode(clip, setup, w, h);
                    covered_count += detail::rasterize_small_triangle(setup).count;
                }
                check_matches_oracle(clip, w, h, cull);
            }
        }
        CHECK(eligible_count >= 300U);
        CHECK(culled_count >= 300U);
        CHECK(covered_count > 0U);
    }

    constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 5> kExplicitAsymmetric{{
        {1920U, 1080U},
        {16384U, 4U},
        {4U, 16384U},
        {1U, 16384U},
        {16384U, 1U},
    }};
    for (const auto& [w, h] : kExplicitAsymmetric) {
        const auto tri = clip_from_exact_unit({PointI{0, 0}, PointI{256, 0}, PointI{256, 256}},
                                              {0.5F, 0.5F, 0.5F}, w, h);
        const detail::SmallTriangleSetup setup =
            detail::classify_small_triangle(tri, w, h, CullMode::Back);
        REQUIRE(setup.status == detail::SmallTriangleStatus::Eligible);
        REQUIRE(setup.eligible);
        check_emitted_samples_decode(tri, setup, w, h);
        check_matches_oracle(tri, w, h, CullMode::Back);
    }
}

TEST_CASE("small triangles reject uncertain projection and unusable covered samples") {
    using Status = detail::SmallTriangleStatus;
    const auto check = [](std::uint32_t size, std::array<PointF, 3> points,
                          std::array<float, 3> weights, Status expected) {
        const auto tri = clip_from_subpixel_f(points, {0.5F, 0.5F, 0.5F}, weights, size, size);
        for (const bool reversed : {false, true}) {
            const auto winding = reversed ? std::array{tri[0], tri[2], tri[1]} : tri;
            for (const CullMode cull : {CullMode::Back, CullMode::Front, CullMode::Disabled}) {
                if (expected == Status::UnsafeDecoder &&
                    cull == (reversed ? CullMode::Back : CullMode::Front)) {
                    continue;
                }
                CAPTURE(size);
                CAPTURE(points[1].x);
                CAPTURE(reversed);
                CAPTURE(static_cast<int>(cull));
                const auto setup = detail::classify_small_triangle(winding, size, size, cull);
                CHECK_FALSE(setup.eligible);
                CHECK(setup.status == expected);
                CHECK(detail::rasterize_small_triangle(setup).count == 0U);
            }
        }
    };
    check(16384U, {PointF{128.375, 128.375}, PointF{129.0, 128.0}, PointF{128.0, 128.625}},
          {1.0F, 1.0F, 5.0F}, Status::Degenerate);
    check(16384U, {PointF{128.375, 128.375}, PointF{128.875, 128.0}, PointF{128.0, 128.625}},
          {1.0F, 1.0F, 3.0F}, Status::OrientationMismatch);
    for (const double x : {384.0, 383.75}) {
        check(16U, {PointF{128.25, 128.0}, PointF{x, 128.0}, PointF{128.25, 384.0}},
              {1.0F, 1.0F / 1024.0F, 1.0F}, Status::UnsafeDecoder);
    }
}

TEST_CASE("small triangles orientation mismatch and extreme perspective decoder safety") {
    constexpr std::uint32_t kSize = 16U;
    constexpr std::array<CullMode, 3> kCulls{CullMode::Back, CullMode::Front, CullMode::Disabled};
    const float inv_s = 1.0F / static_cast<float>(kSize);

    const auto check_rejected_both_windings = [&](const std::array<Float4, 3>& tri,
                                                  detail::SmallTriangleStatus expected_status) {
        const std::array<Float4, 3> reversed{tri[0], tri[2], tri[1]};
        for (const auto& winding : {tri, reversed}) {
            for (const CullMode cull : kCulls) {
                const detail::SmallTriangleSetup setup =
                    detail::classify_small_triangle(winding, kSize, kSize, cull);
                CHECK(!setup.eligible);
                CHECK(setup.status == expected_status);
                CHECK(detail::rasterize_small_triangle(setup).count == 0U);
            }
        }
    };

    const auto row1_collinear = clip_from_subpixel_f(
        {PointF{128.375, 128.375}, PointF{128.75, 128.0}, PointF{128.0, 128.75}},
        {0.5F, 0.5F, 0.5F}, {1.0F, 1.0F, 1.0F}, kSize, kSize);
    CHECK(detail::small_triangle_clip_orientation(row1_collinear[0], row1_collinear[1],
                                                  row1_collinear[2]) == 0);
    CHECK(!ref_eval_vis_barycentrics(row1_collinear[0], row1_collinear[1], row1_collinear[2], 0.5F,
                                     0.5F, inv_s, inv_s)
               .valid);
    CHECK(!detail::eval_small_triangle_vis_barycentrics(row1_collinear[0], row1_collinear[1],
                                                        row1_collinear[2], 0.5F, 0.5F, inv_s, inv_s)
               .valid);
    check_rejected_both_windings(row1_collinear, detail::SmallTriangleStatus::Degenerate);

    const auto row2_flipped = clip_from_subpixel_f(
        {PointF{128.4375, 128.4375}, PointF{128.75, 128.0}, PointF{128.0, 128.75}},
        {0.5F, 0.5F, 0.5F}, {1.0F, 1.0F, 1.0F}, kSize, kSize);
    CHECK(detail::small_triangle_clip_orientation(row2_flipped[0], row2_flipped[1],
                                                  row2_flipped[2]) == -1);
    const RefVisBarycentrics row2_bary = ref_eval_vis_barycentrics(
        row2_flipped[0], row2_flipped[1], row2_flipped[2], 0.5F, 0.5F, inv_s, inv_s);
    const detail::SmallTriangleVisBarycentrics row2_helper =
        detail::eval_small_triangle_vis_barycentrics(row2_flipped[0], row2_flipped[1],
                                                     row2_flipped[2], 0.5F, 0.5F, inv_s, inv_s);
    REQUIRE(row2_bary.valid);
    CHECK(!row2_bary.front);
    CHECK(row2_helper.valid == row2_bary.valid);
    CHECK(row2_helper.front == row2_bary.front);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(slash::bit_cast<std::uint32_t>(row2_helper.b.at(i)) ==
              slash::bit_cast<std::uint32_t>(row2_bary.b.at(i)));
        CHECK(slash::bit_cast<std::uint32_t>(row2_helper.db_dx.at(i)) ==
              slash::bit_cast<std::uint32_t>(row2_bary.db_dx.at(i)));
        CHECK(slash::bit_cast<std::uint32_t>(row2_helper.db_dy.at(i)) ==
              slash::bit_cast<std::uint32_t>(row2_bary.db_dy.at(i)));
    }
    check_rejected_both_windings(row2_flipped, detail::SmallTriangleStatus::OrientationMismatch);

    const auto row3_area1 =
        clip_from_subpixel_f({PointF{128.0, 128.0}, PointF{129.0, 128.0}, PointF{128.0, 129.0}},
                             {0.5F, 0.5F, 0.5F}, {1.0F, 1.0F, 1.0F}, kSize, kSize);
    CHECK(detail::small_triangle_clip_orientation(row3_area1[0], row3_area1[1], row3_area1[2]) ==
          1);
    const RefVisBarycentrics row3_bary = ref_eval_vis_barycentrics(
        row3_area1[0], row3_area1[1], row3_area1[2], 0.5F, 0.5F, inv_s, inv_s);
    const detail::SmallTriangleVisBarycentrics row3_helper =
        detail::eval_small_triangle_vis_barycentrics(row3_area1[0], row3_area1[1], row3_area1[2],
                                                     0.5F, 0.5F, inv_s, inv_s);
    REQUIRE(row3_bary.valid);
    CHECK(row3_bary.front);
    CHECK(row3_helper.valid == row3_bary.valid);
    CHECK(row3_helper.front == row3_bary.front);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(slash::bit_cast<std::uint32_t>(row3_helper.b.at(i)) ==
              slash::bit_cast<std::uint32_t>(row3_bary.b.at(i)));
        CHECK(slash::bit_cast<std::uint32_t>(row3_helper.db_dx.at(i)) ==
              slash::bit_cast<std::uint32_t>(row3_bary.db_dx.at(i)));
        CHECK(slash::bit_cast<std::uint32_t>(row3_helper.db_dy.at(i)) ==
              slash::bit_cast<std::uint32_t>(row3_bary.db_dy.at(i)));
    }
    const std::array<Float4, 3> row3_rev{row3_area1[0], row3_area1[2], row3_area1[1]};
    CHECK(detail::small_triangle_clip_orientation(row3_rev[0], row3_rev[1], row3_rev[2]) == -1);
    for (const CullMode cull : kCulls) {
        const auto fwd = detail::classify_small_triangle(row3_area1, kSize, kSize, cull);
        REQUIRE(fwd.eligible);
        if (cull == CullMode::Front) {
            CHECK(fwd.status == detail::SmallTriangleStatus::Culled);
        } else {
            REQUIRE(fwd.status == detail::SmallTriangleStatus::Eligible);
            CHECK(fwd.front);
            CHECK(fwd.area == 1);
            const auto hits = detail::rasterize_small_triangle(fwd);
            REQUIRE(hits.count == 1U);
            CHECK(hits.items[0].x == 0U);
            CHECK(hits.items[0].y == 0U);
            CHECK(hits.items[0].depth == 0.5F);
            check_emitted_samples_decode(row3_area1, fwd, kSize, kSize);
        }

        const auto rev = detail::classify_small_triangle(row3_rev, kSize, kSize, cull);
        REQUIRE(rev.eligible);
        if (cull == CullMode::Back) {
            CHECK(rev.status == detail::SmallTriangleStatus::Culled);
        } else {
            REQUIRE(rev.status == detail::SmallTriangleStatus::Eligible);
            CHECK(!rev.front);
            CHECK(rev.area == 1);
            const auto hits = detail::rasterize_small_triangle(rev);
            REQUIRE(hits.count == 1U);
            CHECK(hits.items[0].x == 0U);
            CHECK(hits.items[0].y == 0U);
            CHECK(hits.items[0].depth == 0.5F);
            check_emitted_samples_decode(row3_rev, rev, kSize, kSize);
        }
    }

    const float w_tiny = std::ldexp(1.0F, -32);
    const auto extreme_perspective =
        clip_from_subpixel_f({PointF{128.0, 128.0}, PointF{512.0, 128.0}, PointF{128.0, 512.0}},
                             {0.5F, 0.5F, 0.5F}, {1.0F, w_tiny, w_tiny}, kSize, kSize);
    for (const auto& [px, py] :
         std::array<std::pair<std::uint32_t, std::uint32_t>, 3>{{{0U, 0U}, {1U, 0U}, {0U, 1U}}}) {
        CHECK(!ref_eval_vis_barycentrics(extreme_perspective[0], extreme_perspective[1],
                                         extreme_perspective[2], static_cast<float>(px) + 0.5F,
                                         static_cast<float>(py) + 0.5F, inv_s, inv_s)
                   .valid);
        CHECK(!detail::eval_small_triangle_vis_barycentrics(
                   extreme_perspective[0], extreme_perspective[1], extreme_perspective[2],
                   static_cast<float>(px) + 0.5F, static_cast<float>(py) + 0.5F, inv_s, inv_s)
                   .valid);
    }
    check_rejected_both_windings(extreme_perspective, detail::SmallTriangleStatus::UnsafeDecoder);

    for (const float bad_ratio : {1.0e-8F, 1.0e-7F, 1.0e-6F, 1.0F / 4097.0F}) {
        const auto bad_persp =
            clip_from_subpixel_f({PointF{128.0, 128.0}, PointF{512.0, 128.0}, PointF{128.0, 512.0}},
                                 {0.5F, 0.5F, 0.5F}, {1.0F, bad_ratio, bad_ratio}, kSize, kSize);
        check_rejected_both_windings(bad_persp, detail::SmallTriangleStatus::UnsafeDecoder);
    }

    const auto boundary_persp = clip_from_subpixel_f(
        {PointF{128.0, 128.0}, PointF{512.0, 128.0}, PointF{128.0, 512.0}}, {0.5F, 0.5F, 0.5F},
        {1.0F, detail::kSmallTriangleMinWRatio, detail::kSmallTriangleMinWRatio}, kSize, kSize);
    const auto boundary_setup =
        detail::classify_small_triangle(boundary_persp, kSize, kSize, CullMode::Back);
    REQUIRE(boundary_setup.status == detail::SmallTriangleStatus::Eligible);
    check_emitted_samples_decode(boundary_persp, boundary_setup, kSize, kSize);

    const auto normal_persp =
        clip_from_subpixel_f({PointF{128.0, 128.0}, PointF{512.0, 128.0}, PointF{128.0, 512.0}},
                             {0.5F, 0.5F, 0.5F}, {1.0F, 0.25F, 0.5F}, kSize, kSize);
    const auto normal_setup =
        detail::classify_small_triangle(normal_persp, kSize, kSize, CullMode::Back);
    REQUIRE(normal_setup.status == detail::SmallTriangleStatus::Eligible);
    check_emitted_samples_decode(normal_persp, normal_setup, kSize, kSize);

    CHECK(detail::small_triangle_clip_orientation(
              {0.0F, 0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 1.0F, 0.0F, 1.0F}) == 0);
    CHECK(detail::small_triangle_clip_orientation(
              {std::numeric_limits<float>::quiet_NaN(), 0.0F, 0.0F, 1.0F}, {1.0F, 0.0F, 0.0F, 1.0F},
              {0.0F, 1.0F, 0.0F, 1.0F}) == 0);

    const std::uint32_t kMax = 16384U;
    const auto c0 = static_cast<double>((kMax - 1U) * 256U);
    const auto area1_16k =
        clip_from_subpixel_f({PointF{c0 + 128.0, c0 + 128.0}, PointF{c0 + 129.0, c0 + 128.0},
                              PointF{c0 + 128.0, c0 + 129.0}},
                             {0.5F, 0.5F, 0.5F}, {1.0F, 1.0F, 1.0F}, kMax, kMax);
    const auto area1_16k_setup =
        detail::classify_small_triangle(area1_16k, kMax, kMax, CullMode::Back);
    REQUIRE(area1_16k_setup.status == detail::SmallTriangleStatus::Eligible);
    check_emitted_samples_decode(area1_16k, area1_16k_setup, kMax, kMax);

    const auto area1_16k_ok_w =
        clip_from_subpixel_f({PointF{c0 + 128.0, c0 + 128.0}, PointF{c0 + 129.0, c0 + 128.0},
                              PointF{c0 + 128.0, c0 + 129.0}},
                             {0.5F, 0.5F, 0.5F}, {1.0F, 1.0e-2F, 1.0e-2F}, kMax, kMax);
    const auto area1_16k_ok_setup =
        detail::classify_small_triangle(area1_16k_ok_w, kMax, kMax, CullMode::Back);
    REQUIRE(area1_16k_ok_setup.status == detail::SmallTriangleStatus::Eligible);
    check_emitted_samples_decode(area1_16k_ok_w, area1_16k_ok_setup, kMax, kMax);

    for (const float low_w : {1.0e-3F, 1.0e-4F}) {
        const auto area1_16k_bad_w =
            clip_from_subpixel_f({PointF{c0 + 128.0, c0 + 128.0}, PointF{c0 + 129.0, c0 + 128.0},
                                  PointF{c0 + 128.0, c0 + 129.0}},
                                 {0.5F, 0.5F, 0.5F}, {1.0F, low_w, low_w}, kMax, kMax);
        const auto area1_16k_bad_setup =
            detail::classify_small_triangle(area1_16k_bad_w, kMax, kMax, CullMode::Back);
        CHECK(!area1_16k_bad_setup.eligible);
        CHECK(area1_16k_bad_setup.status == detail::SmallTriangleStatus::UnsafeDecoder);
    }
}

TEST_CASE("small triangles constant, sloped, and perspective depth accuracy") {
    constexpr std::uint32_t kSize = 16U;
    const std::array<float, 7> constant_depths{
        0.2F,
        0.3F,
        0.5F,
        0.500000059604644775390625F,
        1.0F,
        std::numeric_limits<float>::denorm_min(),
        std::numeric_limits<float>::min(),
    };
    for (const float z0 : constant_depths) {
        const auto clip =
            clip_from_subpixel({PointI{100, 100}, PointI{1100, 200}, PointI{300, 1050}},
                               {z0, z0, z0}, {1.0F, 2.0F, 8.0F}, kSize, kSize);
        const detail::SmallTriangleSetup setup =
            detail::classify_small_triangle(clip, kSize, kSize, CullMode::Back);
        REQUIRE(setup.status == detail::SmallTriangleStatus::Eligible);
        CHECK(setup.constant_depth);
        const detail::SmallTriangleHits hits = detail::rasterize_small_triangle(setup);
        REQUIRE(hits.count > 0U);
        for (const detail::SmallTriangleHit& hit : hits.span()) {
            CHECK(slash::bit_cast<std::uint32_t>(hit.depth) == slash::bit_cast<std::uint32_t>(z0));
        }
    }

    const auto rounded_nonconst =
        clip_from_subpixel({PointI{100, 100}, PointI{1100, 200}, PointI{300, 1050}},
                           {0.2F, 0.2F, 0.2F}, {0.5F, 3.0F, 9.5F}, kSize, kSize);
    CHECK(!detail::classify_small_triangle(rounded_nonconst, kSize, kSize, CullMode::Back)
               .constant_depth);
    check_matches_oracle(rounded_nonconst, kSize, kSize, CullMode::Back);

    const auto neg_zero_clip =
        clip_from_subpixel({PointI{100, 100}, PointI{900, 100}, PointI{500, 900}},
                           {-0.0F, -0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}, kSize, kSize);
    const detail::SmallTriangleSetup nz_setup =
        detail::classify_small_triangle(neg_zero_clip, kSize, kSize, CullMode::Back);
    REQUIRE(nz_setup.status == detail::SmallTriangleStatus::Eligible);
    CHECK(nz_setup.constant_depth);
    const detail::SmallTriangleHits nz_hits = detail::rasterize_small_triangle(nz_setup);
    REQUIRE(nz_hits.count > 0U);
    for (const detail::SmallTriangleHit& hit : nz_hits.span()) {
        CHECK(slash::bit_cast<std::uint32_t>(hit.depth) == 0U);
        CHECK(detail::encode_small_triangle_key(hit.depth, 0U) == detail::kSmallTriangleEmptyKey);
    }

    const auto sloped_cw =
        clip_from_subpixel({PointI{0, 0}, PointI{1024, 0}, PointI{0, 1024}}, {0.1F, 0.9F, 0.47F},
                           {0.25F, 1.5F, 9.0F}, kSize, kSize);
    const detail::SmallTriangleSetup sloped_setup =
        detail::classify_small_triangle(sloped_cw, kSize, kSize, CullMode::Disabled);
    REQUIRE(sloped_setup.status == detail::SmallTriangleStatus::Eligible);
    CHECK(!sloped_setup.constant_depth);
    check_matches_oracle(sloped_cw, kSize, kSize, CullMode::Disabled);
    const detail::SmallTriangleHits sloped_hits = detail::rasterize_small_triangle(sloped_setup);
    REQUIRE(sloped_hits.count >= 3U);
    std::set<std::uint32_t> distinct_depths;
    for (const detail::SmallTriangleHit& hit : sloped_hits.span()) {
        distinct_depths.insert(slash::bit_cast<std::uint32_t>(hit.depth));
        const double px = static_cast<double>(hit.x) + 0.5;
        const double py = static_cast<double>(hit.y) + 0.5;
        const double u = px / 4.0;
        const double v = py / 4.0;
        const double exact_z = ((1.0 - u - v) * 0.1) + (u * 0.9) + (v * 0.47);
        CHECK(hit.depth == doctest::Approx(static_cast<float>(exact_z)).epsilon(1e-3F));
    }
    CHECK(distinct_depths.size() == sloped_hits.count);

    const auto sloped_ccw =
        clip_from_subpixel({PointI{0, 0}, PointI{0, 1024}, PointI{1024, 0}}, {0.1F, 0.47F, 0.9F},
                           {0.25F, 9.0F, 1.5F}, kSize, kSize);
    const detail::SmallTriangleHits sloped_ccw_hits =
        detail::rasterize_small_triangle(sloped_ccw, kSize, kSize, CullMode::Front);
    REQUIRE(sloped_ccw_hits.count == sloped_hits.count);
    for (std::uint8_t i = 0; i < sloped_hits.count; ++i) {
        CHECK(sloped_ccw_hits.items.at(i).x == sloped_hits.items.at(i).x);
        CHECK(sloped_ccw_hits.items.at(i).y == sloped_hits.items.at(i).y);
        CHECK(slash::bit_cast<std::uint32_t>(sloped_ccw_hits.items.at(i).depth) ==
              slash::bit_cast<std::uint32_t>(sloped_hits.items.at(i).depth));
    }

    const auto partial_zero_z =
        clip_from_subpixel({PointI{0, 0}, PointI{1024, 0}, PointI{0, 1024}}, {0.0F, 0.8F, 0.4F},
                           {1.0F, 2.0F, 4.0F}, kSize, kSize);
    const detail::SmallTriangleHits pzz_hits =
        detail::rasterize_small_triangle(partial_zero_z, kSize, kSize, CullMode::Back);
    REQUIRE(pzz_hits.eligible);
    REQUIRE(pzz_hits.count > 0U);
    for (const detail::SmallTriangleHit& hit : pzz_hits.span()) {
        CHECK(hit.depth > 0.0F);
        CHECK(detail::encode_small_triangle_key(hit.depth, 3U) != detail::kSmallTriangleEmptyKey);
    }
}

TEST_CASE("small triangles fallback for viewport, non-finite, W, guard bands, and degenerate") {
    const auto good = clip_from_exact_unit({PointI{128, 128}, PointI{640, 128}, PointI{128, 640}},
                                           {0.5F, 0.5F, 0.5F}, 16U, 16U);

    CHECK(detail::classify_small_triangle(good, 0U, 16U, CullMode::Back).status ==
          detail::SmallTriangleStatus::InvalidViewport);
    CHECK(detail::classify_small_triangle(good, 16U, 0U, CullMode::Back).status ==
          detail::SmallTriangleStatus::InvalidViewport);
    CHECK(detail::classify_small_triangle(good, 16385U, 16U, CullMode::Back).status ==
          detail::SmallTriangleStatus::InvalidViewport);
    CHECK(detail::classify_small_triangle(good, 16U, 16385U, CullMode::Back).status ==
          detail::SmallTriangleStatus::InvalidViewport);
    CHECK(detail::classify_small_triangle(good, std::numeric_limits<std::uint32_t>::max(), 1U,
                                          CullMode::Back)
              .status == detail::SmallTriangleStatus::InvalidViewport);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (std::size_t v = 0; v < 3; ++v) {
        for (std::size_t c = 0; c < 4; ++c) {
            for (const float bad : {nan, inf, -inf}) {
                auto tri = good;
                tri.at(v).at(c) = bad;
                const auto setup = detail::classify_small_triangle(tri, 16U, 16U, CullMode::Back);
                CHECK(setup.status == detail::SmallTriangleStatus::NonFiniteClip);
                CHECK(!setup.eligible);
            }
        }
    }

    for (const float bad_w : {0.0F, -0.0F, -1.0F, -1e-6F}) {
        auto tri = good;
        tri[1][3] = bad_w;
        const auto setup = detail::classify_small_triangle(tri, 16U, 16U, CullMode::Back);
        CHECK(setup.status == detail::SmallTriangleStatus::NonPositiveW);
        CHECK(!setup.eligible);
    }

    for (const float extreme_w : {1e-40F, std::numeric_limits<float>::denorm_min(), 1e38F,
                                  std::numeric_limits<float>::max()}) {
        const std::array<Float4, 3> tri{{
            {0.0F, 0.0F, 0.5F * extreme_w, extreme_w},
            {0.1F * extreme_w, 0.0F, 0.5F * extreme_w, extreme_w},
            {0.0F, 0.1F * extreme_w, 0.5F * extreme_w, extreme_w},
        }};
        const auto setup = detail::classify_small_triangle(tri, 16U, 16U, CullMode::Back);
        CHECK(setup.status == detail::SmallTriangleStatus::NonFiniteProjection);
        CHECK(!setup.eligible);
    }

    const std::array<Float4, 10> guard_band_cases{{
        {1.001F, 0.0F, 0.5F, 1.0F},
        {-1.001F, 0.0F, 0.5F, 1.0F},
        {0.0F, 1.001F, 0.5F, 1.0F},
        {0.0F, -1.001F, 0.5F, 1.0F},
        {2.0F, 0.0F, 0.5F, 1.0F},
        {255.9F, 0.0F, 0.5F, 1.0F},
        {257.0F, 0.0F, 0.5F, 1.0F},
        {0.0F, 0.0F, -1e-6F, 1.0F},
        {0.0F, 0.0F, 1.0001F, 1.0F},
        {0.0F, 0.0F, 1.5F, 1.0F},
    }};
    for (const Float4& outside : guard_band_cases) {
        auto tri = good;
        tri[2] = outside;
        const auto setup = detail::classify_small_triangle(tri, 16U, 16U, CullMode::Disabled);
        CHECK(setup.status == detail::SmallTriangleStatus::Clipped);
        CHECK(!setup.eligible);
    }

    const auto min_viewport = clip_from_exact_unit({PointI{0, 0}, PointI{256, 0}, PointI{256, 256}},
                                                   {0.5F, 0.5F, 0.5F}, 1U, 1U);
    const auto min_vp_hits = detail::rasterize_small_triangle(min_viewport, 1U, 1U, CullMode::Back);
    REQUIRE(min_vp_hits.status == detail::SmallTriangleStatus::Eligible);
    REQUIRE(min_vp_hits.count == 1U);
    CHECK(min_vp_hits.items[0].x == 0U);
    CHECK(min_vp_hits.items[0].y == 0U);
    check_matches_oracle(min_viewport, 1U, 1U, CullMode::Back);

    const std::array<Float4, 3> exact_boundary{{
        {49.0F, 49.0F, 49.0F, 49.0F},
        {49.0F * 0.6F, 49.0F, 49.0F * 0.5F, 49.0F},
        {49.0F, 49.0F * 0.6F, 49.0F * 0.5F, 49.0F},
    }};
    const auto boundary_setup =
        detail::classify_small_triangle(exact_boundary, 16U, 16U, CullMode::Disabled);
    REQUIRE(boundary_setup.status == detail::SmallTriangleStatus::Eligible);
    check_matches_oracle(exact_boundary, 16U, 16U, CullMode::Disabled);

    const std::array<std::array<PointI, 3>, 4> degenerates{{
        {PointI{100, 100}, PointI{500, 100}, PointI{900, 100}},
        {PointI{100, 100}, PointI{100, 500}, PointI{100, 900}},
        {PointI{100, 100}, PointI{300, 300}, PointI{700, 700}},
        {PointI{256, 256}, PointI{256, 256}, PointI{512, 256}},
    }};
    for (const auto& pts : degenerates) {
        const auto tri = clip_from_exact_unit(pts, {0.5F, 0.5F, 0.5F}, 16U, 16U);
        const auto setup = detail::classify_small_triangle(tri, 16U, 16U, CullMode::Disabled);
        CHECK(setup.status == detail::SmallTriangleStatus::Degenerate);
        CHECK(!setup.eligible);
        CHECK(detail::rasterize_small_triangle(setup).count == 0U);
    }

    const auto corner_16k = clip_from_exact_unit(
        {PointI{4193280, 4193280}, PointI{4194304, 4193280}, PointI{4194304, 4194304}},
        {0.5F, 0.5F, 0.5F}, 16384U, 16384U);
    const auto corner_setup =
        detail::classify_small_triangle(corner_16k, 16384U, 16384U, CullMode::Back);
    REQUIRE(corner_setup.status == detail::SmallTriangleStatus::Eligible);
    check_matches_oracle(corner_16k, 16384U, 16384U, CullMode::Back);

    auto corrupted = corner_setup;
    corrupted.end_x = corrupted.start_x + 5;
    std::size_t visited = 0;
    detail::visit_small_triangle_hits(corrupted,
                                      [&](const detail::SmallTriangleHit&) { ++visited; });
    CHECK(visited == 0U);

    auto wrong_area = corner_setup;
    wrong_area.area += 1;
    detail::visit_small_triangle_hits(wrong_area,
                                      [&](const detail::SmallTriangleHit&) { ++visited; });
    CHECK(visited == 0U);
}

TEST_CASE("small triangles rank packing, unpacking, zero-width, 32-bit shift, and overflow") {
    CHECK(!detail::make_small_triangle_rank_layout(0U, 1U).valid);
    CHECK(!detail::make_small_triangle_rank_layout(1U, 0U).valid);
    CHECK(!detail::make_small_triangle_rank_layout(0x10001U, 0x10000U).valid);
    CHECK(!detail::make_small_triangle_rank_layout(0x10000U, 0x10001U).valid);
    CHECK(!detail::make_small_triangle_rank_layout(3U, 0x80000000U).valid);
    CHECK(!detail::make_small_triangle_rank_layout(2U, 0x80000001U).valid);
    CHECK(!detail::make_small_triangle_rank_layout(std::numeric_limits<std::uint32_t>::max(), 2U)
               .valid);

    const auto zero_width_one = detail::make_small_triangle_rank_layout(1U, 1U);
    REQUIRE(zero_width_one.valid);
    CHECK(zero_width_one.triangle_bits == 0U);
    CHECK(zero_width_one.triangle_mask == 0U);
    CHECK(detail::pack_small_triangle_rank(zero_width_one, 1U, 0U) == 0U);
    CHECK(!detail::pack_small_triangle_rank(zero_width_one, 0U, 0U).has_value());
    CHECK(!detail::pack_small_triangle_rank(zero_width_one, 2U, 0U).has_value());
    CHECK(!detail::pack_small_triangle_rank(zero_width_one, 1U, 1U).has_value());
    const auto unpacked_one = detail::unpack_small_triangle_rank(zero_width_one, 0U);
    REQUIRE(unpacked_one.has_value());
    CHECK(unpacked_one->job_id_plus_1 == 1U);
    CHECK(unpacked_one->triangle_index == 0U);
    CHECK(!detail::unpack_small_triangle_rank(zero_width_one, 1U).has_value());

    const auto zero_width_max =
        detail::make_small_triangle_rank_layout(std::numeric_limits<std::uint32_t>::max(), 1U);
    REQUIRE(zero_width_max.valid);
    CHECK(zero_width_max.triangle_bits == 0U);
    const std::uint32_t max_job = std::numeric_limits<std::uint32_t>::max();
    const auto max_job_rank = detail::pack_small_triangle_rank(zero_width_max, max_job, 0U);
    REQUIRE(max_job_rank == max_job - 1U);
    const auto unpacked_max_job = detail::unpack_small_triangle_rank(zero_width_max, *max_job_rank);
    REQUIRE(unpacked_max_job.has_value());
    CHECK(unpacked_max_job->job_id_plus_1 == max_job);
    CHECK(unpacked_max_job->triangle_index == 0U);
    CHECK(!detail::unpack_small_triangle_rank(zero_width_max, max_job).has_value());

    const auto bits_31 = detail::make_small_triangle_rank_layout(2U, 0x80000000U);
    REQUIRE(bits_31.valid);
    CHECK(bits_31.triangle_bits == 31U);
    CHECK(bits_31.triangle_mask == 0x7FFFFFFFU);
    const auto r_max31 = detail::pack_small_triangle_rank(bits_31, 2U, 0x7FFFFFFFU);
    REQUIRE(r_max31 == 0xFFFFFFFFU);
    const auto u_max31 = detail::unpack_small_triangle_rank(bits_31, *r_max31);
    REQUIRE(u_max31.has_value());
    CHECK(u_max31->job_id_plus_1 == 2U);
    CHECK(u_max31->triangle_index == 0x7FFFFFFFU);
    CHECK(!detail::pack_small_triangle_rank(bits_31, 2U, 0x80000000U).has_value());

    const auto bits_1 = detail::make_small_triangle_rank_layout(0x80000000U, 2U);
    REQUIRE(bits_1.valid);
    CHECK(bits_1.triangle_bits == 1U);
    const auto r_bits1 = detail::pack_small_triangle_rank(bits_1, 0x80000000U, 1U);
    REQUIRE(r_bits1 == 0xFFFFFFFFU);
    const auto u_bits1 = detail::unpack_small_triangle_rank(bits_1, *r_bits1);
    REQUIRE(u_bits1.has_value());
    CHECK(u_bits1->job_id_plus_1 == 0x80000000U);
    CHECK(u_bits1->triangle_index == 1U);

    const auto bits_32 = detail::make_small_triangle_rank_layout(1U, 0x80000001U);
    REQUIRE(bits_32.valid);
    CHECK(bits_32.triangle_bits == 32U);
    CHECK(bits_32.triangle_mask == 0xFFFFFFFFU);
    const auto r_32 = detail::pack_small_triangle_rank(bits_32, 1U, 0x80000000U);
    REQUIRE(r_32 == 0x80000000U);
    const auto u_32 = detail::unpack_small_triangle_rank(bits_32, *r_32);
    REQUIRE(u_32.has_value());
    CHECK(u_32->job_id_plus_1 == 1U);
    CHECK(u_32->triangle_index == 0x80000000U);
    CHECK(!detail::pack_small_triangle_rank(bits_32, 2U, 0U).has_value());
    CHECK(!detail::pack_small_triangle_rank(bits_32, 1U, 0x80000001U).has_value());
    CHECK(!detail::unpack_small_triangle_rank(bits_32, 0x80000001U).has_value());

    const auto bits_32_max =
        detail::make_small_triangle_rank_layout(1U, std::numeric_limits<std::uint32_t>::max());
    REQUIRE(bits_32_max.valid);
    CHECK(
        !detail::unpack_small_triangle_rank(bits_32_max, std::numeric_limits<std::uint32_t>::max())
             .has_value());

    const auto mixed = detail::make_small_triangle_rank_layout(3U, 5U);
    REQUIRE(mixed.valid);
    CHECK(mixed.triangle_bits == 3U);
    CHECK(mixed.triangle_mask == 7U);
    CHECK(!detail::pack_small_triangle_rank(mixed, 1U, 5U).has_value());
    CHECK(!detail::pack_small_triangle_rank(mixed, 1U, 6U).has_value());
    CHECK(!detail::unpack_small_triangle_rank(mixed, (0U << 3U) | 5U).has_value());
    std::uint32_t previous_rank = 0U;
    bool have_prev = false;
    for (std::uint32_t job = 1U; job <= 3U; ++job) {
        for (std::uint32_t tri = 0U; tri < 5U; ++tri) {
            const auto packed = detail::pack_small_triangle_rank(mixed, job, tri);
            REQUIRE(packed.has_value());
            if (have_prev) {
                CHECK(*packed > previous_rank);
            }
            previous_rank = *packed;
            have_prev = true;
            const auto unpacked = detail::unpack_small_triangle_rank(mixed, *packed);
            REQUIRE(unpacked.has_value());
            CHECK(unpacked->job_id_plus_1 == job);
            CHECK(unpacked->triangle_index == tri);
        }
    }

    const std::array<detail::SmallTriangleRankLayout, 5> bad_layouts{{
        {.triangle_bits = 33U,
         .triangle_mask = 0xFFFFFFFFU,
         .job_count = 1U,
         .max_triangles_per_job = 1U,
         .valid = true},
        {.triangle_bits = 32U,
         .triangle_mask = 0xFFFFFFFFU,
         .job_count = 2U,
         .max_triangles_per_job = 0x80000001U,
         .valid = true},
        {.triangle_bits = 0U,
         .triangle_mask = 0U,
         .job_count = 2U,
         .max_triangles_per_job = 2U,
         .valid = true},
        {.triangle_bits = 3U,
         .triangle_mask = 3U,
         .job_count = 2U,
         .max_triangles_per_job = 5U,
         .valid = true},
        {.triangle_bits = 16U,
         .triangle_mask = 0xFFFFU,
         .job_count = 0x10001U,
         .max_triangles_per_job = 0x10000U,
         .valid = true},
    }};
    for (const auto& bad : bad_layouts) {
        CHECK(!detail::is_valid_small_triangle_rank_layout(bad));
        CHECK(!detail::pack_small_triangle_rank(bad, 1U, 0U).has_value());
        CHECK(!detail::unpack_small_triangle_rank(bad, 0U).has_value());
    }
}

TEST_CASE("small triangles 64-bit keys, shuffled ties, and split merge equivalence") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const float invalid_depth : {0.0F, -0.0F, -0.25F, 1.0000001F, 2.0F, nan, inf, -inf}) {
        CHECK(detail::encode_small_triangle_key(invalid_depth, 0U) ==
              detail::kSmallTriangleEmptyKey);
    }
    CHECK(!detail::decode_small_triangle_key(detail::kSmallTriangleEmptyKey).valid);
    CHECK(!detail::decode_small_triangle_key(
               detail::join_small_triangle_key({.inverted_rank = 0U, .depth_bits = 0x80000000U}))
               .valid);
    CHECK(!detail::decode_small_triangle_key(
               detail::join_small_triangle_key({.inverted_rank = 0U, .depth_bits = 0x3F800001U}))
               .valid);
    CHECK(!detail::decode_small_triangle_key(
               detail::join_small_triangle_key({.inverted_rank = 0U, .depth_bits = 0x7FC00000U}))
               .valid);

    for (const float z :
         {std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::min(), 0.2F, 0.5F,
          std::nextafter(0.5F, 1.0F), 1.0F}) {
        for (const std::uint32_t rank : {0U, 1U, 0x7FFFFFFFU, 0xFFFFFFFEU, 0xFFFFFFFFU}) {
            const std::uint64_t key = detail::encode_small_triangle_key(z, rank);
            REQUIRE(key != detail::kSmallTriangleEmptyKey);
            const detail::SmallTriangleDecodedKey decoded = detail::decode_small_triangle_key(key);
            REQUIRE(decoded.valid);
            CHECK(slash::bit_cast<std::uint32_t>(decoded.depth) ==
                  slash::bit_cast<std::uint32_t>(z));
            CHECK(decoded.rank == rank);
        }
    }

    const std::array<std::uint32_t, 6> ranks{0U, 1U, 17U, 0x7FFFFFFFU, 0xFFFFFFFEU, 0xFFFFFFFFU};
    std::uint64_t sole_max_rank = detail::kSmallTriangleEmptyKey;
    REQUIRE(detail::update_small_triangle_key(sole_max_rank, 0.5F,
                                              std::numeric_limits<std::uint32_t>::max()));
    const detail::SmallTriangleDecodedKey sole_decoded =
        detail::decode_small_triangle_key(sole_max_rank);
    REQUIRE(sole_decoded.valid);
    CHECK(sole_decoded.depth == 0.5F);
    CHECK(sole_decoded.rank == std::numeric_limits<std::uint32_t>::max());

    std::uint64_t descending_slot = detail::kSmallTriangleEmptyKey;
    for (std::size_t i = ranks.size(); i > 0U; --i) {
        const std::uint32_t r = ranks.at(i - 1U);
        REQUIRE(detail::update_small_triangle_key(descending_slot, 0.5F, r));
        const detail::SmallTriangleDecodedKey current =
            detail::decode_small_triangle_key(descending_slot);
        REQUIRE(current.valid);
        CHECK(current.depth == 0.5F);
        CHECK(current.rank == r);
    }

    for (const std::uint32_t high_rank : {0x80000000U, std::numeric_limits<std::uint32_t>::max()}) {
        const float closer_depth = std::nextafter(0.5F, 1.0F);
        std::uint64_t depth_slot = detail::kSmallTriangleEmptyKey;
        REQUIRE(detail::update_small_triangle_key(depth_slot, 0.5F, 0U));
        REQUIRE(detail::update_small_triangle_key(depth_slot, closer_depth, high_rank));
        const detail::SmallTriangleDecodedKey decoded =
            detail::decode_small_triangle_key(depth_slot);
        REQUIRE(decoded.valid);
        CHECK(decoded.depth == closer_depth);
        CHECK(decoded.rank == high_rank);

        detail::SmallTriangleMergePixel resolved{
            .depth = 0.5F, .rank = 0U, .has_visibility = true, .from_compute = false};
        REQUIRE(detail::resolve_small_triangle_compute_key(resolved, depth_slot));
        CHECK(resolved.has_visibility);
        CHECK(resolved.from_compute);
        CHECK(resolved.depth == closer_depth);
        CHECK(resolved.rank == high_rank);
    }

    const std::array<std::array<std::size_t, 6>, 6> start_perms{{
        {0U, 5U, 4U, 3U, 2U, 1U},
        {1U, 0U, 5U, 4U, 3U, 2U},
        {2U, 1U, 0U, 5U, 4U, 3U},
        {3U, 2U, 1U, 0U, 5U, 4U},
        {4U, 3U, 2U, 1U, 0U, 5U},
        {5U, 4U, 3U, 2U, 1U, 0U},
    }};
    for (const auto& perm : start_perms) {
        std::uint64_t slot = detail::kSmallTriangleEmptyKey;
        for (const std::size_t idx : perm) {
            (void)detail::update_small_triangle_key(slot, 0.5F, ranks.at(idx));
        }
        const detail::SmallTriangleDecodedKey winner = detail::decode_small_triangle_key(slot);
        REQUIRE(winner.valid);
        CHECK(winner.depth == 0.5F);
        CHECK(winner.rank == 0U);
    }

    constexpr unsigned kCount = 6U;
    constexpr unsigned kNone = ~0U;
    const std::array<float, 4> kDepths{
        0.0F,
        0.2F,
        0.5F,
        std::nextafter(0.5F, 1.0F),
    };
    const std::array<unsigned, kCount> shuffled{4U, 0U, 5U, 3U, 1U, 2U};
    std::array<SoftwareDepthTie, kCount> order{};
    for (unsigned i = 0; i < kCount; ++i) {
        order.at(i) = {.valid = true,
                       .layer = static_cast<int>(i / 5U),
                       .mesh = 2U + (i / 4U),
                       .depth = 0.5F,
                       .ordinal = i / 2U,
                       .primitive = i % 2U};
    }

    std::size_t checks = 0;
    for (const float initial : kDepths) {
        for (unsigned code = 0; code < (1U << (kCount * 2U)); ++code) {
            std::array<float, kCount> hit_depths{};
            for (unsigned i = 0; i < kCount; ++i) {
                hit_depths.at(i) = kDepths.at((code >> (i * 2U)) & 3U);
            }
            float ref_z = initial;
            unsigned ref_id = kNone;
            for (const unsigned i : shuffled) {
                const float hz = hit_depths.at(i);
                if (hz > ref_z || (ref_id != kNone && hz == ref_z &&
                                   software_depth_tie_before(order.at(i), order.at(ref_id)))) {
                    ref_z = hz;
                    ref_id = i;
                }
            }
            for (unsigned mask = 0; mask < (1U << kCount); ++mask) {
                std::uint64_t compute_key = detail::kSmallTriangleEmptyKey;
                for (const unsigned i : shuffled) {
                    if (((mask >> i) & 1U) != 0U) {
                        (void)detail::update_small_triangle_key(compute_key, hit_depths.at(i), i);
                    }
                }
                detail::SmallTriangleMergePixel pixel{.depth = initial,
                                                      .rank = kNone,
                                                      .has_visibility = false,
                                                      .from_compute = false};
                for (unsigned i = 0; i < kCount; ++i) {
                    if (((mask >> i) & 1U) != 0U) {
                        continue;
                    }
                    (void)detail::merge_small_triangle_hardware_hit(pixel, compute_key,
                                                                    hit_depths.at(i), i);
                }
                (void)detail::resolve_small_triangle_compute_key(pixel, compute_key);
                const unsigned actual_id = pixel.has_visibility ? pixel.rank : kNone;
                REQUIRE(actual_id == ref_id);
                REQUIRE(pixel.depth == ref_z);
                ++checks;
            }
        }
    }
    CHECK(checks == 1048576U);

    detail::SmallTriangleMergePixel ordinary{
        .depth = 0.6F, .rank = 999U, .has_visibility = false, .from_compute = false};
    const std::uint64_t tied_compute = detail::encode_small_triangle_key(0.6F, 0U);
    CHECK(detail::small_triangle_hardware_discarded(tied_compute, 0.6F, 5U));
    CHECK(!detail::merge_small_triangle_hardware_hit(ordinary, tied_compute, 0.6F, 5U));
    CHECK(!detail::merge_small_triangle_hardware_hit(ordinary, tied_compute, 0.6F, 0U));
    CHECK(!detail::resolve_small_triangle_compute_key(ordinary, tied_compute));
    CHECK(ordinary.depth == 0.6F);
    CHECK(ordinary.rank == 999U);
    CHECK(!ordinary.has_visibility);

    const std::uint64_t closer_compute =
        detail::encode_small_triangle_key(std::nextafter(0.6F, 1.0F), 7U);
    CHECK(detail::resolve_small_triangle_compute_key(ordinary, closer_compute));
    CHECK(ordinary.has_visibility);
    CHECK(ordinary.from_compute);
    CHECK(ordinary.rank == 7U);

    constexpr std::uint32_t kSize = 8U;
    const auto layout = detail::make_small_triangle_rank_layout(2U, 4U);
    REQUIRE(layout.valid);
    const auto late_submission_early_camera = detail::pack_small_triangle_rank(layout, 1U, 0U);
    const auto early_submission_late_camera = detail::pack_small_triangle_rank(layout, 2U, 0U);
    REQUIRE(late_submission_early_camera.has_value());
    REQUIRE(early_submission_late_camera.has_value());

    const auto tri = clip_from_exact_unit({PointI{128, 128}, PointI{640, 128}, PointI{128, 640}},
                                          {0.5F, 0.5F, 0.5F}, kSize, kSize);
    const auto hits = detail::rasterize_small_triangle(tri, kSize, kSize, CullMode::Back);
    REQUIRE(hits.count > 0U);

    std::array<std::uint64_t, std::size_t{kSize} * kSize> keys{};
    const auto submit = [&](std::uint32_t rank) {
        detail::visit_small_triangle_hits(
            detail::classify_small_triangle(tri, kSize, kSize, CullMode::Back),
            [&](const detail::SmallTriangleHit& hit) {
                (void)detail::update_small_triangle_key(
                    keys.at((std::size_t{hit.y} * kSize) + hit.x), hit.depth, rank);
            });
    };
    submit(*early_submission_late_camera);
    submit(*late_submission_early_camera);

    for (const detail::SmallTriangleHit& hit : hits.span()) {
        const auto key = keys.at((std::size_t{hit.y} * kSize) + hit.x);
        const auto decoded = detail::decode_small_triangle_key(key);
        REQUIRE(decoded.valid);
        const auto id = detail::unpack_small_triangle_rank(layout, decoded.rank);
        REQUIRE(id.has_value());
        CHECK(id->job_id_plus_1 == 1U);
        CHECK(id->triangle_index == 0U);
    }
}
