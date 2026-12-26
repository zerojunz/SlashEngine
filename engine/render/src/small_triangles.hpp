#pragma once

#include "vector_math.hpp"

#include "slash/core/bits.hpp"
#include "slash/render/device.hpp"

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace slash::render::detail {

inline constexpr std::int64_t kSmallTriangleSubpixel = 256;
inline constexpr std::int64_t kSmallTriangleHalfSubpixel = kSmallTriangleSubpixel / 2;
inline constexpr std::int64_t kSmallTriangleMaxAxisPixels = 4;
inline constexpr std::int64_t kSmallTriangleMaxExtent =
    kSmallTriangleMaxAxisPixels * kSmallTriangleSubpixel;
inline constexpr std::uint32_t kSmallTriangleMaxViewportExtent = kMaxTextureSize;
inline constexpr std::size_t kSmallTriangleMaxHits =
    static_cast<std::size_t>(kSmallTriangleMaxAxisPixels * kSmallTriangleMaxAxisPixels);
inline constexpr std::uint32_t kSmallTriangleRankBits = 32U;
inline constexpr std::uint64_t kSmallTriangleEmptyKey = 0U;

inline constexpr std::uint32_t kSmallTriangleCullDisabled = 0U;
inline constexpr std::uint32_t kSmallTriangleCullBack = 1U;
inline constexpr std::uint32_t kSmallTriangleCullFront = 2U;
inline constexpr float kSmallTriangleMinWRatio = 1.0F / 4096.0F;
inline constexpr double kSmallTriangleMinDecoderSum = 1.0e-18;

enum class SmallTriangleStatus : std::uint8_t {
    Eligible,
    InvalidViewport,
    NonFiniteClip,
    NonPositiveW,
    Clipped,
    NonFiniteProjection,
    OutOfBounds,
    TooLarge,
    Degenerate,
    OrientationMismatch,
    UnsafeDecoder,
    Culled,
};

struct SmallTriangleVisBarycentrics {
    std::array<float, 3> b{1.0F, 0.0F, 0.0F};
    std::array<float, 3> db_dx{};
    std::array<float, 3> db_dy{};
    bool front = true;
    bool valid = false;
};

struct SmallTriangleVertex {
    std::int32_t x = 0;
    std::int32_t y = 0;
    float z = 0.0F;
};

struct SmallTriangleSetup {
    SmallTriangleStatus status = SmallTriangleStatus::InvalidViewport;
    bool eligible = false;
    bool front = true;
    bool constant_depth = false;
    std::array<SmallTriangleVertex, 3> vertices{};
    std::int32_t area = 0;
    std::int32_t min_x = 0;
    std::int32_t min_y = 0;
    std::int32_t max_x = 0;
    std::int32_t max_y = 0;
    std::int32_t start_x = 0;
    std::int32_t start_y = 0;
    std::int32_t end_x = 0;
    std::int32_t end_y = 0;
    std::array<std::int32_t, 3> edge_bias{};
};

struct SmallTriangleHit {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    float depth = 0.0F;
};

struct SmallTriangleHits {
    SmallTriangleStatus status = SmallTriangleStatus::InvalidViewport;
    bool eligible = false;
    bool front = true;
    std::uint8_t count = 0;
    std::array<SmallTriangleHit, kSmallTriangleMaxHits> items{};

    [[nodiscard]] constexpr std::span<const SmallTriangleHit> span() const noexcept {
        return {items.data(), count};
    }
};

struct SmallTriangleRankLayout {
    std::uint32_t triangle_bits = 0;
    std::uint32_t triangle_mask = 0;
    std::uint32_t job_count = 0;
    std::uint32_t max_triangles_per_job = 0;
    bool valid = false;
};

struct SmallTriangleRankId {
    std::uint32_t job_id_plus_1 = 0;
    std::uint32_t triangle_index = 0;
};

struct SmallTriangleKeyWords {
    std::uint32_t inverted_rank = 0;
    std::uint32_t depth_bits = 0;
};
static_assert(sizeof(SmallTriangleKeyWords) == 8);
static_assert(alignof(SmallTriangleKeyWords) == 4);
static_assert(std::is_trivially_copyable_v<SmallTriangleKeyWords>);
static_assert(std::is_standard_layout_v<SmallTriangleKeyWords>);
static_assert(offsetof(SmallTriangleKeyWords, inverted_rank) == 0);
static_assert(offsetof(SmallTriangleKeyWords, depth_bits) == 4);
static_assert(sizeof(SmallTriangleKeyWords) == sizeof(std::uint64_t));

struct alignas(16) SmallTriangleUniforms {
    std::array<std::uint32_t, 4> dims{};
    std::array<std::uint32_t, 4> rank{};
};
static_assert(sizeof(SmallTriangleUniforms) == 32);
static_assert(alignof(SmallTriangleUniforms) == 16);
static_assert(std::is_trivially_copyable_v<SmallTriangleUniforms>);
static_assert(std::is_standard_layout_v<SmallTriangleUniforms>);
static_assert(offsetof(SmallTriangleUniforms, dims) == 0);
static_assert(offsetof(SmallTriangleUniforms, rank) == 16);

struct alignas(16) SmallTriangleGpuRecord {
    std::array<std::int32_t, 4> a{};
    std::array<std::int32_t, 4> b{};
    std::array<std::int32_t, 4> c{};
    std::array<std::uint32_t, 4> info{};
};
static_assert(sizeof(SmallTriangleGpuRecord) == 64);
static_assert(alignof(SmallTriangleGpuRecord) == 16);
static_assert(std::is_trivially_copyable_v<SmallTriangleGpuRecord>);
static_assert(std::is_standard_layout_v<SmallTriangleGpuRecord>);
static_assert(offsetof(SmallTriangleGpuRecord, a) == 0);
static_assert(offsetof(SmallTriangleGpuRecord, b) == 16);
static_assert(offsetof(SmallTriangleGpuRecord, c) == 32);
static_assert(offsetof(SmallTriangleGpuRecord, info) == 48);

struct SmallTriangleDecodedKey {
    bool valid = false;
    float depth = 0.0F;
    std::uint32_t rank = 0;
};

struct SmallTriangleMergePixel {
    float depth = 0.0F;
    std::uint32_t rank = 0;
    bool has_visibility = false;
    bool from_compute = false;
};

[[nodiscard]] constexpr std::uint32_t small_triangle_cull_code(CullMode cull) noexcept {
    switch (cull) {
    case CullMode::Back:
        return kSmallTriangleCullBack;
    case CullMode::Front:
        return kSmallTriangleCullFront;
    case CullMode::Disabled:
        return kSmallTriangleCullDisabled;
    }
    return kSmallTriangleCullDisabled;
}

[[nodiscard]] constexpr std::int64_t eval_small_triangle_edge(const SmallTriangleVertex& a,
                                                              const SmallTriangleVertex& b,
                                                              std::int64_t px,
                                                              std::int64_t py) noexcept {
    return ((std::int64_t{b.x} - std::int64_t{a.x}) * (py - std::int64_t{a.y})) -
           ((std::int64_t{b.y} - std::int64_t{a.y}) * (px - std::int64_t{a.x}));
}

[[nodiscard]] constexpr bool small_triangle_top_left(const SmallTriangleVertex& a,
                                                     const SmallTriangleVertex& b) noexcept {
    const std::int64_t dy = std::int64_t{b.y} - std::int64_t{a.y};
    return dy < 0 || (dy == 0 && b.x > a.x);
}

[[nodiscard]] int small_triangle_clip_orientation(const Float4& c0, const Float4& c1,
                                                  const Float4& c2) noexcept;

[[nodiscard]] SmallTriangleVisBarycentrics
eval_small_triangle_vis_barycentrics(const Float4& c0, const Float4& c1, const Float4& c2,
                                     float pixel_center_x, float pixel_center_y, float inv_width,
                                     float inv_height) noexcept;

[[nodiscard]] float eval_small_triangle_depth(const SmallTriangleSetup& setup, std::int64_t wa,
                                              std::int64_t wb, std::int64_t wc) noexcept;

[[nodiscard]] SmallTriangleSetup classify_small_triangle(const std::array<Float4, 3>& clip,
                                                         std::uint32_t width, std::uint32_t height,
                                                         CullMode cull) noexcept;

template <typename Visitor>
    requires std::invocable<Visitor&, const SmallTriangleHit&>
void visit_small_triangle_hits(const SmallTriangleSetup& setup, Visitor&& visit) noexcept(
    noexcept(std::declval<Visitor&>()(std::declval<const SmallTriangleHit&>()))) {
    if (setup.status != SmallTriangleStatus::Eligible || !setup.eligible || setup.area <= 0) {
        return;
    }
    if (setup.start_x < 0 || setup.start_y < 0 || setup.end_x <= setup.start_x ||
        setup.end_y <= setup.start_y) {
        return;
    }
    if ((std::int64_t{setup.end_x} - std::int64_t{setup.start_x}) > kSmallTriangleMaxAxisPixels ||
        (std::int64_t{setup.end_y} - std::int64_t{setup.start_y}) > kSmallTriangleMaxAxisPixels) {
        return;
    }
    const SmallTriangleVertex& a = setup.vertices[0];
    const SmallTriangleVertex& b = setup.vertices[1];
    const SmallTriangleVertex& c = setup.vertices[2];
    const std::int64_t min_x = std::min({a.x, b.x, c.x});
    const std::int64_t max_x = std::max({a.x, b.x, c.x});
    const std::int64_t min_y = std::min({a.y, b.y, c.y});
    const std::int64_t max_y = std::max({a.y, b.y, c.y});
    if ((max_x - min_x) > kSmallTriangleMaxExtent || (max_y - min_y) > kSmallTriangleMaxExtent) {
        return;
    }
    const std::int64_t expected_area = eval_small_triangle_edge(a, b, c.x, c.y);
    if (expected_area != std::int64_t{setup.area}) {
        return;
    }
    for (std::int32_t y = setup.start_y; y < setup.end_y; ++y) {
        const std::int64_t cy =
            (std::int64_t{y} * kSmallTriangleSubpixel) + kSmallTriangleHalfSubpixel;
        for (std::int32_t x = setup.start_x; x < setup.end_x; ++x) {
            const std::int64_t cx =
                (std::int64_t{x} * kSmallTriangleSubpixel) + kSmallTriangleHalfSubpixel;
            const std::int64_t wa = eval_small_triangle_edge(b, c, cx, cy);
            const std::int64_t wb = eval_small_triangle_edge(c, a, cx, cy);
            const std::int64_t wc = eval_small_triangle_edge(a, b, cx, cy);
            if (wa >= std::int64_t{setup.edge_bias[0]} && wb >= std::int64_t{setup.edge_bias[1]} &&
                wc >= std::int64_t{setup.edge_bias[2]}) {
                const SmallTriangleHit hit{.x = static_cast<std::uint32_t>(x),
                                           .y = static_cast<std::uint32_t>(y),
                                           .depth = eval_small_triangle_depth(setup, wa, wb, wc)};
                visit(hit);
            }
        }
    }
}

[[nodiscard]] SmallTriangleHits rasterize_small_triangle(const SmallTriangleSetup& setup) noexcept;

[[nodiscard]] SmallTriangleHits rasterize_small_triangle(const std::array<Float4, 3>& clip,
                                                         std::uint32_t width, std::uint32_t height,
                                                         CullMode cull) noexcept;

[[nodiscard]] SmallTriangleGpuRecord
make_small_triangle_gpu_record(const SmallTriangleSetup& setup, std::uint32_t rank,
                               std::uint32_t job_id_plus_1, std::uint32_t triangle_index) noexcept;

[[nodiscard]] SmallTriangleUniforms
make_small_triangle_uniforms(std::uint32_t width, std::uint32_t height,
                             std::uint32_t triangle_count, std::uint32_t flags,
                             const SmallTriangleRankLayout& layout) noexcept;

[[nodiscard]] SmallTriangleRankLayout
make_small_triangle_rank_layout(std::uint32_t job_count,
                                std::uint32_t max_triangles_per_job) noexcept;

[[nodiscard]] bool
is_valid_small_triangle_rank_layout(const SmallTriangleRankLayout& layout) noexcept;

[[nodiscard]] std::optional<std::uint32_t>
pack_small_triangle_rank(const SmallTriangleRankLayout& layout, std::uint32_t job_id_plus_1,
                         std::uint32_t triangle_index) noexcept;

[[nodiscard]] std::optional<SmallTriangleRankId>
unpack_small_triangle_rank(const SmallTriangleRankLayout& layout, std::uint32_t rank) noexcept;

[[nodiscard]] constexpr SmallTriangleKeyWords split_small_triangle_key(std::uint64_t key) noexcept {
    return {.inverted_rank = static_cast<std::uint32_t>(key),
            .depth_bits = static_cast<std::uint32_t>(key >> 32U)};
}

[[nodiscard]] constexpr std::uint64_t
join_small_triangle_key(SmallTriangleKeyWords words) noexcept {
    return (std::uint64_t{words.depth_bits} << 32U) | std::uint64_t{words.inverted_rank};
}

[[nodiscard]] std::uint64_t encode_small_triangle_key(float depth, std::uint32_t rank) noexcept;

[[nodiscard]] SmallTriangleDecodedKey decode_small_triangle_key(std::uint64_t key) noexcept;

[[nodiscard]] bool update_small_triangle_key(std::uint64_t& slot, float depth,
                                             std::uint32_t rank) noexcept;

[[nodiscard]] bool small_triangle_hardware_discarded(std::uint64_t compute_key, float hw_depth,
                                                     std::uint32_t hw_rank) noexcept;

[[nodiscard]] bool merge_small_triangle_hardware_hit(SmallTriangleMergePixel& pixel,
                                                     std::uint64_t compute_key, float hw_depth,
                                                     std::uint32_t hw_rank) noexcept;

[[nodiscard]] bool resolve_small_triangle_compute_key(SmallTriangleMergePixel& pixel,
                                                      std::uint64_t compute_key) noexcept;

}
