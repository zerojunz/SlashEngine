#pragma once

#include "hzb.hpp"
#include "mesh_shading.hpp"

#include "slash/core/result.hpp"
#include "slash/render/cluster_cull.hpp"
#include "slash/render/device.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace slash::render::detail {

inline constexpr std::uint32_t kClusterCullThreads = 64;
inline constexpr std::uint32_t kMaxClusterCullWorkgroups = 65535U;
inline constexpr std::uint32_t kMaxClusterCullGroups =
    kMaxClusterCullWorkgroups * kClusterCullThreads;
inline constexpr std::uint32_t kMaxClusterCullClusters =
    kMaxClusterCullWorkgroups * kClusterCullThreads;
inline constexpr std::uint64_t kMaxClusterImmutableBytes =
    std::numeric_limits<std::uint32_t>::max();
inline constexpr std::uint32_t kClusterGroupWords = 8;
inline constexpr std::uint32_t kClusterDescWords = 16;
inline constexpr std::uint32_t kClusterArgsWords = 5;
inline constexpr std::uint32_t kClusterInvalidOffset = 0xFFFFFFFFU;
inline constexpr std::uint32_t kClusterMaxQ = 536870912U;
inline constexpr float kClusterRootError = 3.4e38F;

inline constexpr std::uint32_t kClusterFlagEnableCulling = 1U << 0U;
inline constexpr std::uint32_t kClusterFlagCullBackFaces = 1U << 1U;
inline constexpr std::uint32_t kClusterFlagWriteCut = 1U << 2U;
inline constexpr std::uint32_t kClusterFlagOrtho = 1U << 3U;
inline constexpr std::uint32_t kClusterFlagAllResident = 1U << 4U;
inline constexpr std::uint32_t kClusterFlagCutOnly = 1U << 5U;

struct PackedClusterUniformPlane {
    std::array<std::int32_t, 4> normal_q{};
    std::array<std::uint32_t, 4> offset_q{};
};
static_assert(sizeof(PackedClusterUniformPlane) == 32);

struct ClusterCullUniforms {
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> bases{};
    std::array<float, 4> camera{};
    std::array<float, 4> error_info{};
    std::array<std::uint32_t, 4> plane_info{};
    std::array<float, 4> view_extra{};
    std::array<PackedClusterUniformPlane, 6> planes{};
    std::array<float, 16> hzb_model{};
    std::array<float, 16> hzb_vp{};
    std::array<std::uint32_t, 4> hzb_dims{};
    std::array<std::uint32_t, 16> hzb_offsets{};
};
static_assert(sizeof(ClusterCullUniforms) == 496);

[[nodiscard]] constexpr std::uint32_t cluster_cull_groups(std::uint32_t count) noexcept {
    return (count + kClusterCullThreads - 1U) / kClusterCullThreads;
}

[[nodiscard]] constexpr std::uint32_t cluster_scratch_words(std::uint32_t group_count,
                                                            std::uint32_t cluster_count) noexcept {
    return (3U * kClusterArgsWords) + (2U * group_count) + (5U * cluster_count);
}

[[nodiscard]] constexpr std::uint32_t cluster_cut_args_at(std::uint32_t scratch_base) noexcept {
    return scratch_base;
}

[[nodiscard]] constexpr std::uint32_t cluster_vis_args_at(std::uint32_t scratch_base) noexcept {
    return scratch_base + kClusterArgsWords;
}

[[nodiscard]] constexpr std::uint32_t cluster_vis2_args_at(std::uint32_t scratch_base) noexcept {
    return scratch_base + (2U * kClusterArgsWords);
}

[[nodiscard]] constexpr std::uint32_t cluster_group_fine_at(std::uint32_t scratch_base) noexcept {
    return scratch_base + (3U * kClusterArgsWords);
}

[[nodiscard]] constexpr std::uint32_t
cluster_group_feedback_at(std::uint32_t scratch_base, std::uint32_t group_count) noexcept {
    return cluster_group_fine_at(scratch_base) + group_count;
}

[[nodiscard]] constexpr std::uint32_t cluster_cut_counts_at(std::uint32_t scratch_base,
                                                            std::uint32_t group_count) noexcept {
    return cluster_group_feedback_at(scratch_base, group_count) + group_count;
}

[[nodiscard]] constexpr std::uint32_t cluster_vis_counts_at(std::uint32_t scratch_base,
                                                            std::uint32_t group_count,
                                                            std::uint32_t cluster_count) noexcept {
    return cluster_cut_counts_at(scratch_base, group_count) + cluster_count;
}

[[nodiscard]] constexpr std::uint32_t cluster_cut_offsets_at(std::uint32_t scratch_base,
                                                             std::uint32_t group_count,
                                                             std::uint32_t cluster_count) noexcept {
    return cluster_vis_counts_at(scratch_base, group_count, cluster_count) + cluster_count;
}

[[nodiscard]] constexpr std::uint32_t cluster_vis_offsets_at(std::uint32_t scratch_base,
                                                             std::uint32_t group_count,
                                                             std::uint32_t cluster_count) noexcept {
    return cluster_cut_offsets_at(scratch_base, group_count, cluster_count) + cluster_count;
}

[[nodiscard]] constexpr std::uint32_t cluster_pass2_flags_at(std::uint32_t scratch_base,
                                                             std::uint32_t group_count,
                                                             std::uint32_t cluster_count) noexcept {
    return cluster_vis_offsets_at(scratch_base, group_count, cluster_count) + cluster_count;
}

[[nodiscard]] Result<void> validate_cluster_mesh_desc(const ClusterMeshDesc& desc);
[[nodiscard]] Result<void>
validate_cluster_mesh_page_update(std::uint32_t group_count, std::uint32_t cluster_count,
                                  std::span<const std::uint32_t> clusters,
                                  const ClusterMeshPageUpdate& update);
void apply_cluster_mesh_page_update(std::span<std::uint32_t> groups,
                                    std::span<std::uint32_t> clusters,
                                    const ClusterMeshPageUpdate& update) noexcept;
[[nodiscard]] Result<void> check_cluster_draw_view(const ClusterDrawView& view);
[[nodiscard]] Error unknown_cluster_mesh(ClusterMeshId mesh);

[[nodiscard]] Bounds resolve_cluster_mesh_bounds(const ClusterMeshDesc& desc) noexcept;
[[nodiscard]] double cluster_mesh_max_extent(const ClusterMeshDesc& desc) noexcept;

[[nodiscard]] std::vector<std::uint32_t>
pack_cluster_groups(std::span<const ClusterGroupDesc> groups);

[[nodiscard]] std::vector<std::uint32_t> pack_cluster_descs(std::span<const ClusterDesc> clusters);

[[nodiscard]] ClusterCullUniforms
make_cluster_cull_uniforms(std::uint32_t group_count, std::uint32_t cluster_count,
                           std::uint32_t output_index_capacity, std::uint32_t cut_index_base,
                           std::uint32_t vis_index_base, std::uint32_t scratch_base, bool write_cut,
                           double max_extent, const ClusterDrawView& view) noexcept;

void set_cluster_cull_hzb(ClusterCullUniforms& uniforms, std::uint32_t mode, const Mat4& model,
                          const Mat4& vp, std::uint32_t width, std::uint32_t height,
                          std::uint32_t levels,
                          const std::array<std::uint32_t, kHzbMaxLevels>& offsets,
                          std::uint32_t vis2_index_base) noexcept;

struct ClusterCullOutput {
    std::vector<std::uint32_t> scratch;
    std::vector<std::uint32_t> out_indices;
    std::vector<std::uint32_t> group_feedback;
    std::array<std::uint32_t, kClusterArgsWords> cut_args{};
    std::array<std::uint32_t, kClusterArgsWords> vis_args{};
    std::array<std::uint32_t, kClusterArgsWords> vis2_args{};
    std::uint64_t clusters_drawn = 0;
    std::uint64_t clusters_culled = 0;
    std::uint64_t clusters_pending = 0;
};

[[nodiscard]] ClusterCullOutput cull_clusters(std::span<const std::uint32_t> groups,
                                              std::span<const std::uint32_t> clusters,
                                              std::span<const std::uint32_t> src_indices,
                                              const ClusterCullUniforms& uniforms,
                                              const HzbPyramidView* hzb = nullptr);

[[nodiscard]] ClusterCullOutput cull_clusters_pass2(std::span<const std::uint32_t> clusters,
                                                    std::span<const std::uint32_t> src_indices,
                                                    const ClusterCullUniforms& uniforms,
                                                    const HzbPyramidView& hzb,
                                                    std::span<std::uint32_t> scratch,
                                                    std::vector<std::uint32_t>& out_indices);

}
