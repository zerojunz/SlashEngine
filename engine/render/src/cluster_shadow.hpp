#pragma once

#include "cluster_cull.hpp"
#include "mesh_shading.hpp"

#include "slash/render/cluster_cull.hpp"
#include "slash/render/device.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace slash::render::detail {

enum class ClusterShadowProjection : std::uint8_t {
    Orthographic,
    Perspective,
};

enum class ClusterShadowFallback : std::uint8_t {
    None,
    SingularTransform,
    SingularPassView,
    SingularProjection,
    InvalidRect,
    InvalidThreshold,
    InvalidLightOrigin,
    VertexDisplacement,
};

struct ClusterShadowScale {
    float max_scale = 0.0F;
    float min_scale = 0.0F;
    float determinant = 0.0F;
    bool reflected = false;
    bool singular = true;
};

struct ClusterShadowClip {
    std::array<std::array<float, 4>, 5> planes{};
    std::uint32_t plane_count = 0;
    bool enabled = false;
    bool reverse_cull = false;
    std::uint32_t caster_mask = 0xFFFFFFFFU;
    CullMode cull_mode = CullMode::Back;
    bool use_camera_cone = false;
    bool use_hzb = false;
    std::size_t pass_index = 0;
    std::size_t light = 0;
    AtlasRect rect{};
};

struct ClusterShadowView {
    ClusterShadowProjection projection_kind = ClusterShadowProjection::Orthographic;
    ClusterShadowFallback fallback = ClusterShadowFallback::None;
    ClusterShadowScale scale{};
    std::array<float, 3> light_origin_world{};
    std::array<float, 3> light_origin_local{};
    float texels_per_world = 0.0F;
    float raw_projection = 0.0F;
    float projection = 0.0F;
    float height = 0.0F;
    float near = 0.0F;
    float threshold = 0.0F;
    float scale_ratio = 1.0F;
    ClusterDrawView draw_view{};
    ClusterShadowClip clip{};

    [[nodiscard]] bool uses_fallback() const noexcept {
        return fallback != ClusterShadowFallback::None;
    }
};

struct ClusterShadowCutKey {
    std::uint64_t draw_key = 0;
    std::size_t draw_index = 0;
    std::size_t light = 0;
    std::uint64_t residency_revision = 0;
    ClusterShadowProjection projection_kind = ClusterShadowProjection::Orthographic;
    bool fallback = false;
    std::uint32_t density_or_proj_bits = 0;
    std::uint32_t height_bits = 0;
    std::uint32_t near_bits = 0;
    std::uint32_t threshold_bits = 0;
    std::uint32_t max_scale_bits = 0;
    std::uint32_t min_scale_bits = 0;
    std::array<std::uint32_t, 3> origin_local_bits{};

    friend constexpr bool operator==(const ClusterShadowCutKey&,
                                     const ClusterShadowCutKey&) noexcept = default;
};

struct ClusterShadowCutSelection {
    std::vector<std::uint32_t> group_fine;
    std::vector<std::uint32_t> group_feedback;
    std::vector<std::uint32_t> cut_clusters;
    std::uint32_t cut_index_count = 0;
    std::uint64_t wanted_groups = 0;
    std::uint64_t used_groups = 0;
};

struct ClusterShadowCutBudget {
    std::size_t max_cuts = std::numeric_limits<std::size_t>::max();
    std::uint64_t max_output_index_bytes = kMaxClusterImmutableBytes;
    std::uint64_t max_scratch_bytes = kMaxClusterImmutableBytes;
    std::uint64_t max_indirect_bytes = kMaxClusterImmutableBytes;
};

struct ClusterShadowCutAllocation {
    bool allocated = false;
    bool used_fallback = false;
    std::uint32_t index_offset_words = 0;
    std::uint32_t index_count = 0;
    std::uint64_t index_bytes = 0;
    std::uint32_t scratch_offset_words = 0;
    std::uint64_t scratch_bytes = 0;
    std::uint32_t indirect_offset_words = 0;
    std::uint64_t indirect_bytes = 0;
};

struct ClusterShadowSharedCut {
    ClusterShadowCutKey key{};
    ClusterShadowView view{};
    std::uint32_t group_count = 0;
    std::uint32_t cluster_count = 0;
    std::uint32_t index_capacity = 0;
    ClusterShadowCutAllocation allocation{};
    std::uint32_t pass_ref_count = 0;
};

struct ClusterShadowAssignment {
    std::size_t pass_index = 0;
    std::size_t draw_index = 0;
    std::uint64_t draw_key = 0;
    std::size_t cut_index = 0;
    ClusterShadowClip clip{};
};

struct ClusterShadowCutPlan {
    std::vector<ClusterShadowSharedCut> cuts;
    std::vector<ClusterShadowAssignment> assignments;
    std::uint64_t total_index_bytes = 0;
    std::uint64_t total_scratch_bytes = 0;
    std::uint64_t total_indirect_bytes = 0;
    std::size_t fallback_cuts = 0;
    std::size_t skipped_ineligible = 0;
    std::size_t rejected_overflow = 0;
};

struct ClusterShadowCasterInput {
    std::uint64_t draw_key = 0;
    MeshDraw draw{};
    std::uint32_t group_count = 0;
    std::uint32_t cluster_count = 0;
    std::uint32_t index_capacity = 0;
    std::uint64_t residency_revision = 0;
    double mesh_max_extent = std::numeric_limits<double>::infinity();
};

[[nodiscard]] ClusterShadowScale analyze_cluster_shadow_scale(const Mat4& transform) noexcept;

[[nodiscard]] ClusterShadowView
derive_cluster_shadow_view(const ShadowPass& pass, const MeshDraw& draw, float threshold,
                           const std::array<float, 3>* light_origin_override = nullptr,
                           std::size_t pass_index = 0,
                           double mesh_max_extent = std::numeric_limits<double>::infinity(),
                           const ClusterShadowScale* analyzed_scale = nullptr) noexcept;

[[nodiscard]] ClusterShadowCutKey make_cluster_shadow_cut_key(std::uint64_t draw_key,
                                                              std::size_t light,
                                                              std::uint64_t residency_revision,
                                                              const ClusterShadowView& view,
                                                              std::size_t draw_index = 0) noexcept;

[[nodiscard]] std::uint32_t cluster_shadow_ortho_feedback(float error, bool resident,
                                                          float texels_per_world, float threshold,
                                                          float conservative_scale) noexcept;

[[nodiscard]] std::uint32_t
cluster_shadow_group_feedback(const std::array<float, 3>& center, float radius, float error,
                              bool resident, const ClusterShadowView& view,
                              const ClusterFixedParams& perspective_params) noexcept;

struct ClusterShadowSelector {
    std::span<const std::uint32_t> groups;
    const ClusterShadowView& view;
    ClusterFixedParams perspective{};

    ClusterShadowSelector(std::span<const std::uint32_t> group_words,
                          const ClusterShadowView& light_view, double mesh_max_extent) noexcept;
    [[nodiscard]] std::uint32_t feedback(std::size_t group) const noexcept;
    [[nodiscard]] bool includes(std::span<const std::uint32_t> descriptor,
                                std::span<const std::uint32_t> cached_feedback = {}) const noexcept;
};

#ifdef SLASH_RENDER_TEST_HOOKS
struct SoftwareShadowProbe {
    bool deny_cache = false;
    std::size_t byte_limit = std::numeric_limits<std::size_t>::max();
    std::size_t allocated_bytes = 0;
    std::size_t cache_hits = 0;
    std::size_t selections = 0;
    std::size_t streamed = 0;
    std::size_t scale_analyses = 0;
};
inline thread_local SoftwareShadowProbe* software_shadow_probe = nullptr;
#endif

[[nodiscard]] ClusterShadowCutSelection
select_cluster_shadow_cut(std::span<const std::uint32_t> groups,
                          std::span<const std::uint32_t> clusters, const ClusterShadowView& view,
                          double mesh_max_extent);

[[nodiscard]] ClusterCullUniforms
make_cluster_shadow_cull_uniforms(std::uint32_t group_count, std::uint32_t cluster_count,
                                  std::uint32_t output_index_capacity, std::uint32_t cut_index_base,
                                  std::uint32_t scratch_base, double mesh_max_extent,
                                  const ClusterShadowView& view) noexcept;

[[nodiscard]] ClusterShadowCutPlan
plan_cluster_shadow_cuts(std::span<const ShadowPass> passes,
                         std::span<const ClusterShadowCasterInput> casters, float threshold,
                         const ClusterShadowCutBudget& budget = {}, const Scene3D* scene = nullptr);

}
