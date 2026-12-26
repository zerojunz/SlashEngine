
#pragma once

#include "hzb.hpp"
#include "mesh_shading.hpp"

#include "slash/render/device.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kCullThreads = 64;
inline constexpr std::uint32_t kCullMaxGroups = 65535;
inline constexpr std::uint32_t kCullRecordWords = 24;
inline constexpr std::uint32_t kCullPassWords = 20;
inline constexpr std::uint32_t kCullLodEntryWords = 3;
inline constexpr std::uint32_t kCullRunWords = 7;
inline constexpr std::uint32_t kCullArgsWords = 5;
inline constexpr std::uint32_t kCullPassShadow = 1;
inline constexpr std::uint32_t kCullRecordKeepBit = 1U << 31U;
inline constexpr std::uint32_t kCullRecordLodMask = 0x7FFFFFFFU;
inline constexpr std::uint32_t kCullRecordAutoLod = 0x7FFFFFFFU;
inline constexpr std::uint32_t kCullDrawHzbEligibleBit = 1U << 31U;
inline constexpr std::uint32_t kCullDrawLodMask = 0x7FFFFFFFU;
inline constexpr std::uint32_t kInstanceFloat4s = 14;
inline constexpr float kCullMargin = 1.0F / 64.0F;

[[nodiscard]] bool ordinary_hzb_eligible(const Scene3D& scene, const MeshDraw& draw,
                                         bool clustered);

template <typename Handle>
[[nodiscard]] constexpr bool valid_cull_pyramid_binding(Handle pyramid, Handle records,
                                                        Handle frame, Handle instances,
                                                        Handle output) noexcept {
    return pyramid != nullptr && pyramid != records && pyramid != frame && pyramid != instances &&
           pyramid != output;
}

#ifdef SLASH_RENDER_TEST_HOOKS
inline thread_local bool reject_next_mesh_cull = false;
#endif

struct CullUniforms {
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> offsets{};
    std::array<float, 4> camera{};
    Mat4 hzb_vp{};
    std::array<std::uint32_t, 4> hzb_dims{};
    std::array<std::uint32_t, kHzbMaxLevels> hzb_offsets{};
};
static_assert(sizeof(CullUniforms) == 192);
static_assert(sizeof(MeshInstanceUniforms) == std::size_t{kInstanceFloat4s} * 16);

struct InstanceBaseUniforms {
    std::array<std::uint32_t, 4> base{};
};
static_assert(sizeof(InstanceBaseUniforms) == 16);

struct CullRun {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t pass = 0;
    std::uint32_t lod_offset = 0;
    std::uint32_t lod_count = 1;
    std::uint32_t arg_offset = 0;
    std::uint32_t list_offset = 0;
};

template <typename Same>
[[nodiscard]] std::vector<CullRun> cull_runs(std::span<const std::size_t> order, const Same& same,
                                             std::uint32_t pass = 0) {
    std::vector<CullRun> runs;
    for (std::size_t place = 0; place < order.size(); ++place) {
        if (runs.empty() || !same(order[place - 1], order[place])) {
            runs.push_back({.first = static_cast<std::uint32_t>(place), .count = 0, .pass = pass});
        }
        ++runs.back().count;
    }
    return runs;
}

[[nodiscard]] constexpr std::uint32_t encode_cull_lod(std::uint32_t fixed_lod, bool keep) noexcept {
    const std::uint32_t lod_bits =
        fixed_lod == kAutoLod ? kCullRecordAutoLod : (fixed_lod & kCullRecordLodMask);
    return (keep ? kCullRecordKeepBit : 0U) | lod_bits;
}

void push_cull_record(std::vector<std::uint32_t>& words, const Mat4& transform,
                      const Bounds& bounds, float lod_bias, std::uint32_t fixed_lod, bool keep);

void write_cull_record(std::span<std::uint32_t> dst, const Mat4& transform, const Bounds& bounds,
                       float lod_bias, std::uint32_t fixed_lod, bool keep);

void push_cull_pass(std::vector<std::uint32_t>& words, const Mat4& view_projection, bool shadow);

void push_cull_lod_entry(std::vector<std::uint32_t>& words, IndexRange range, float distance);

[[nodiscard]] bool box_in_view(const Mat4& clip, const Float3& low, const Float3& high,
                               bool shadow = false);

void push_cull_runs(std::vector<std::uint32_t>& words, std::span<const CullRun> runs,
                    std::span<const std::uint32_t> active_slots,
                    std::span<const std::array<std::uint32_t, 2>> draw_lod_meta,
                    std::span<const std::size_t> order);

[[nodiscard]] constexpr std::uint64_t cull_flags_at_u64(std::uint32_t total_args) {
    return std::uint64_t{total_args} * kCullArgsWords;
}
[[nodiscard]] constexpr std::uint64_t cull_picked_at_u64(std::uint32_t draws, std::uint32_t passes,
                                                         std::uint32_t total_args) {
    return cull_flags_at_u64(total_args) + (std::uint64_t{draws} * std::uint64_t{passes});
}
[[nodiscard]] constexpr std::uint64_t
cull_pass2_flags_at_u64(std::uint32_t draws, std::uint32_t passes, std::uint32_t total_args) {
    return cull_picked_at_u64(draws, passes, total_args) + std::uint64_t{draws};
}
[[nodiscard]] constexpr std::uint64_t cull_list_at_u64(std::uint32_t draws, std::uint32_t passes,
                                                       std::uint32_t total_args) {
    return cull_pass2_flags_at_u64(draws, passes, total_args) + std::uint64_t{draws};
}
[[nodiscard]] constexpr std::uint64_t cull_output_words_u64(std::uint32_t draws,
                                                            std::uint32_t passes,
                                                            std::uint32_t total_args,
                                                            std::uint32_t total_list_slots) {
    return cull_list_at_u64(draws, passes, total_args) + std::uint64_t{total_list_slots};
}
[[nodiscard]] constexpr std::uint32_t cull_flags_at(std::uint32_t total_args) {
    return static_cast<std::uint32_t>(cull_flags_at_u64(total_args));
}
[[nodiscard]] constexpr std::uint32_t cull_picked_at(std::uint32_t draws, std::uint32_t passes,
                                                     std::uint32_t total_args) {
    return static_cast<std::uint32_t>(cull_picked_at_u64(draws, passes, total_args));
}
[[nodiscard]] constexpr std::uint32_t cull_pass2_flags_at(std::uint32_t draws, std::uint32_t passes,
                                                          std::uint32_t total_args) {
    return static_cast<std::uint32_t>(cull_pass2_flags_at_u64(draws, passes, total_args));
}
[[nodiscard]] constexpr std::uint32_t cull_list_at(std::uint32_t draws, std::uint32_t passes,
                                                   std::uint32_t total_args) {
    return static_cast<std::uint32_t>(cull_list_at_u64(draws, passes, total_args));
}
[[nodiscard]] constexpr std::uint32_t cull_output_words(std::uint32_t draws, std::uint32_t passes,
                                                        std::uint32_t total_args,
                                                        std::uint32_t total_list_slots) {
    return static_cast<std::uint32_t>(
        cull_output_words_u64(draws, passes, total_args, total_list_slots));
}

[[nodiscard]] std::uint32_t cull_groups(std::uint32_t count);

[[nodiscard]] inline bool cull_dispatch_fits(std::uint32_t draws, std::uint32_t passes,
                                             std::uint32_t runs, std::uint32_t total_args,
                                             std::uint32_t total_list_slots,
                                             std::size_t record_words = 0,
                                             std::size_t frame_words = 0) {
    if (passes > kCullMaxGroups || cull_groups(draws) > kCullMaxGroups ||
        cull_groups(runs) > kCullMaxGroups) {
        return false;
    }
    constexpr std::uint64_t kMaxWords =
        std::numeric_limits<std::uint32_t>::max() / sizeof(std::uint32_t);
    if (record_words > kMaxWords || frame_words > kMaxWords) {
        return false;
    }
    const std::uint64_t words = cull_output_words_u64(draws, passes, total_args, total_list_slots);
    return words <= kMaxWords;
}

[[nodiscard]] std::vector<std::uint32_t>
cull_meshes(std::span<const std::uint32_t> records, std::span<const std::uint32_t> frame_data,
            const CullUniforms& uniforms, std::uint32_t total_list_slots, bool keep = false,
            std::span<const MeshInstanceUniforms> instances = {},
            const HzbPyramidView* hzb = nullptr);

void cull_meshes_pass2(std::span<const std::uint32_t> records,
                       std::span<const std::uint32_t> frame_data, const CullUniforms& uniforms,
                       const HzbPyramidView& hzb, std::span<std::uint32_t> outputs);

void push_instance(std::vector<MeshInstanceUniforms>& instances, const Mat4& transform,
                   const Material3D& material, const Mat4& previous);

}
