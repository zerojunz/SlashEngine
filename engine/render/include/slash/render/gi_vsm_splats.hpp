#pragma once

#include "slash/core/math.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace slash::render {

struct SdfgiBrickCoord {
    std::int32_t bx = 0;
    std::int32_t by = 0;
    std::int32_t bz = 0;
    std::uint8_t cascade = 0U;

    bool operator==(const SdfgiBrickCoord&) const = default;
    auto operator<=>(const SdfgiBrickCoord&) const = default;
};

struct SdfgiDynamicObject {
    std::uint64_t object_id = 0U;
    Vec3 bounds_min{};
    Vec3 bounds_max{};
};

class SdfgiBrickUpdater {
public:
    explicit SdfgiBrickUpdater(float base_brick_size = 2.0F,
                               std::uint8_t cascade_count = 4U) noexcept;

    [[nodiscard]] float brick_size_for_cascade(std::uint8_t cascade) const noexcept;
    std::size_t update_object(const SdfgiDynamicObject& obj);
    std::size_t remove_object(std::uint64_t object_id);
    [[nodiscard]] std::vector<SdfgiBrickCoord> consume_dirty_bricks();
    [[nodiscard]] std::size_t dirty_brick_count() const noexcept { return dirty_bricks_.size(); }
    [[nodiscard]] std::size_t truncated_updates() const noexcept { return truncated_updates_; }

private:
    std::size_t mark_aabb_dirty(const Vec3& bmin, const Vec3& bmax);

    float base_brick_size_ = 2.0F;
    std::uint8_t cascade_count_ = 4U;
    std::size_t truncated_updates_ = 0U;
    std::map<std::uint64_t, SdfgiDynamicObject> objects_;
    std::set<SdfgiBrickCoord> dirty_bricks_;
};

struct VsmPageCoord {
    std::uint32_t clipmap = 0U;
    std::int32_t page_x = 0;
    std::int32_t page_y = 0;

    bool operator==(const VsmPageCoord&) const = default;
    auto operator<=>(const VsmPageCoord&) const = default;
};

struct VsmPhysicalPage {
    VsmPageCoord coord{}; // NOLINT(readability-redundant-member-init)
    std::uint32_t physical_slot = 0U;
    std::uint64_t last_used_frame = 0U;
    bool static_cached = false;
    bool dynamic_dirty = true;
};

class VirtualShadowMapPool {
public:
    explicit VirtualShadowMapPool(std::uint32_t max_physical_pages = 256U) noexcept;

    const VsmPhysicalPage* request_page(VsmPageCoord coord, std::uint64_t frame_index);
    bool mark_static_cached(VsmPageCoord coord);
    bool clear_dynamic_dirty(VsmPageCoord coord);
    std::size_t invalidate_dynamic_pages(std::uint32_t clipmap, std::int32_t min_px,
                                         std::int32_t min_py, std::int32_t max_px,
                                         std::int32_t max_py);
    [[nodiscard]] std::size_t resident_pages() const noexcept { return pages_.size(); }
    [[nodiscard]] std::uint64_t evictions() const noexcept { return evictions_; }

private:
    std::uint32_t max_pages_ = 256U;
    std::uint32_t next_slot_ = 0U;
    std::uint64_t evictions_ = 0U;
    std::map<VsmPageCoord, VsmPhysicalPage> pages_;
};

[[nodiscard]] float compute_pcss_penumbra_radius(float receiver_depth, float avg_blocker_depth,
                                                 float light_angular_size) noexcept;

struct GaussianSplatInput {
    std::uint32_t splat_id = 0U;
    float view_depth = 0.0F;
    float screen_x = 0.0F;
    float screen_y = 0.0F;
    float screen_radius = 1.0F;
};

struct SplatTileSortResult {
    std::vector<std::uint32_t> sorted_indices;
    std::vector<std::uint32_t> tile_counts;
};

[[nodiscard]] SplatTileSortResult
radix_sort_and_bin_splats(const std::vector<GaussianSplatInput>& splats,
                          std::uint32_t viewport_width, std::uint32_t viewport_height,
                          std::uint32_t tile_size = 16U);

struct LtcAreaLightDesc {
    Vec3 position{};
    Vec3 normal{0.0F, -1.0F, 0.0F};
    float half_width = 1.0F;
    float half_height = 1.0F;
    std::array<float, 3> radiance{1.0F, 1.0F, 1.0F};
};

[[nodiscard]] std::array<float, 3> evaluate_ltc_area_light(const Vec3& shading_pos,
                                                           const Vec3& shading_normal,
                                                           float roughness,
                                                           const LtcAreaLightDesc& light) noexcept;

struct AtmosphereParams {
    float planet_radius_km = 6360.0F;
    float atmosphere_radius_km = 6460.0F;
    float rayleigh_scale_height_km = 8.0F;
    float mie_scale_height_km = 1.2F;
    float multi_scatter_factor = 0.25F;
};

[[nodiscard]] std::array<float, 3>
evaluate_hillaire_sky_transmittance(float altitude_km, float cos_zenith,
                                    const AtmosphereParams& params) noexcept;

}
