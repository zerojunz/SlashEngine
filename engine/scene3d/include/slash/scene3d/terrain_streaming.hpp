#pragma once

#include "slash/core/math.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace slash::scene3d {

struct TerrainTileCoord {
    std::int32_t tx = 0;
    std::int32_t tz = 0;

    bool operator==(const TerrainTileCoord&) const = default;
    auto operator<=>(const TerrainTileCoord&) const = default;
};

struct TerrainTileCoordHash {
    [[nodiscard]] std::size_t operator()(const TerrainTileCoord& c) const noexcept {
        const std::uint64_t x = static_cast<std::uint32_t>(c.tx);
        const std::uint64_t z = static_cast<std::uint32_t>(c.tz);
        return std::hash<std::uint64_t>{}((x << 32U) ^ z);
    }
};

struct TerrainDirtyPatch {
    std::int32_t tx = 0;
    std::int32_t tz = 0;
    int min_x = 0;
    int min_z = 0;
    int max_x = 0;
    int max_z = 0;
    std::uint64_t revision = 0U;
};

struct TerrainTile {
    TerrainTileCoord coord{}; // NOLINT(readability-redundant-member-init)
    int resolution = 0;
    float world_size = 64.0F;
    std::vector<float> heights;
    float min_height = 0.0F;
    float max_height = 0.0F;
    std::uint64_t revision = 1U;
};

struct TerrainStreamingReport {
    std::size_t loaded = 0U;
    std::size_t evicted = 0U;
    std::size_t resident = 0U;
};

struct CdlodNode {
    TerrainTileCoord coord{}; // NOLINT(readability-redundant-member-init)
    int origin_x = 0;
    int origin_z = 0;
    int span_x = 0;
    int span_z = 0;
    int lod = 0;
    float morph_factor = 0.0F;
};

struct TerrainSplineStroke {
    std::vector<Vec3> control_points;
    float half_width = 4.0F;
    float blend_width = 4.0F;
    float depth_offset = 0.0F;
    bool flatten_to_spline = true;
    bool carve_river = false;
};

struct TerrainSplineResult {
    std::size_t modified_samples = 0U;
    std::size_t dirty_tiles = 0U;
    float min_x = 0.0F;
    float min_z = 0.0F;
    float max_x = 0.0F;
    float max_z = 0.0F;
};

class TerrainTileGrid {
public:
    void configure(int tile_resolution, float tile_world_size, float load_radius,
                   float unload_radius);

    [[nodiscard]] int tile_resolution() const noexcept { return tile_resolution_; }
    [[nodiscard]] float tile_world_size() const noexcept { return tile_world_size_; }
    [[nodiscard]] float load_radius() const noexcept { return load_radius_; }
    [[nodiscard]] float unload_radius() const noexcept { return unload_radius_; }

    bool set_tile(TerrainTileCoord coord, std::vector<float> heights);
    bool unload_tile(TerrainTileCoord coord);
    [[nodiscard]] const TerrainTile* tile(TerrainTileCoord coord) const noexcept;
    [[nodiscard]] TerrainTile* mutable_tile(TerrainTileCoord coord) noexcept;
    [[nodiscard]] std::size_t tile_count() const noexcept { return tiles_.size(); }

    TerrainStreamingReport
    update_streaming(Vec3 viewer,
                     const std::function<std::vector<float>(TerrainTileCoord)>& generator);

    [[nodiscard]] std::optional<float> sample_height(float world_x, float world_z) const noexcept;
    [[nodiscard]] Vec3 sample_normal(float world_x, float world_z) const noexcept;

    [[nodiscard]] std::vector<CdlodNode> select_cdlod_nodes(Vec3 viewer, float base_lod_range,
                                                            int max_lod) const;

    std::size_t edit_height_brush(float world_x, float world_z, float radius, float delta);
    TerrainSplineResult carve_spline(const TerrainSplineStroke& stroke);

    [[nodiscard]] std::vector<TerrainDirtyPatch> consume_dirty_patches();
    [[nodiscard]] std::size_t pending_dirty_patch_count() const noexcept {
        return dirty_patches_.size();
    }

private:
    void mark_dirty_sample(TerrainTile& tile, int gx, int gz);
    void recompute_bounds(TerrainTile& tile) const noexcept;

    int tile_resolution_ = 33;
    float tile_world_size_ = 64.0F;
    float load_radius_ = 128.0F;
    float unload_radius_ = 192.0F;
    std::map<TerrainTileCoord, TerrainTile> tiles_;
    std::map<TerrainTileCoord, TerrainDirtyPatch> dirty_patches_;
};

struct RvtBiomeLayer {
    std::string name;
    std::array<float, 3> albedo{0.5F, 0.5F, 0.5F};
    float roughness = 0.8F;
    float height_min = -10000.0F;
    float height_max = 10000.0F;
    float slope_min = 0.0F;
    float slope_max = 1.0F;
    bool triplanar = false;
    float uv_scale = 0.25F;
};

struct RvtPageKey {
    std::int32_t page_x = 0;
    std::int32_t page_z = 0;
    std::uint8_t mip = 0U;

    bool operator==(const RvtPageKey&) const = default;
    auto operator<=>(const RvtPageKey&) const = default;
};

struct RvtPageKeyHash {
    [[nodiscard]] std::size_t operator()(const RvtPageKey& k) const noexcept {
        const std::uint64_t x = static_cast<std::uint32_t>(k.page_x);
        const std::uint64_t z = static_cast<std::uint32_t>(k.page_z);
        return std::hash<std::uint64_t>{}(
            ((x << 32U) ^ z) ^ (static_cast<std::uint64_t>(k.mip) * 0x9E3779B97F4A7C15ULL));
    }
};

struct RvtPhysicalPage {
    RvtPageKey key{}; // NOLINT(readability-redundant-member-init)
    std::uint32_t physical_slot = 0U;
    std::uint64_t last_used_tick = 0U;
    bool dirty = true;
    std::vector<std::uint8_t> rgba_albedo;
    std::vector<std::uint8_t> roughness_map;
};

struct RvtSurfaceSample {
    std::array<float, 3> albedo{0.5F, 0.5F, 0.5F};
    float roughness = 0.8F;
    float cliff_blend = 0.0F;
    std::uint32_t dominant_layer = 0U;
};

class TerrainRvtAtlas {
public:
    TerrainRvtAtlas(std::uint32_t page_texels = 32U, std::uint32_t max_physical_pages = 64U,
                    float page_world_size = 32.0F);

    std::uint32_t add_biome_layer(RvtBiomeLayer layer);
    [[nodiscard]] std::size_t biome_layer_count() const noexcept { return layers_.size(); }

    void set_cliff_slope_threshold(float threshold) noexcept;
    [[nodiscard]] float cliff_slope_threshold() const noexcept { return cliff_slope_threshold_; }

    [[nodiscard]] RvtSurfaceSample evaluate_surface(const TerrainTileGrid& grid, float world_x,
                                                    float world_z) const noexcept;

    const RvtPhysicalPage* request_page(const TerrainTileGrid& grid, RvtPageKey key,
                                        std::uint64_t tick);

    std::size_t invalidate_world_rect(float min_x, float min_z, float max_x, float max_z);

    [[nodiscard]] std::size_t resident_page_count() const noexcept { return page_table_.size(); }
    [[nodiscard]] std::uint64_t eviction_count() const noexcept { return evictions_; }
    [[nodiscard]] std::uint32_t page_texels() const noexcept { return page_texels_; }
    [[nodiscard]] std::uint32_t max_physical_pages() const noexcept { return max_physical_pages_; }

private:
    void bake_page(const TerrainTileGrid& grid, RvtPhysicalPage& page) const;

    std::uint32_t page_texels_ = 32U;
    std::uint32_t max_physical_pages_ = 64U;
    float page_world_size_ = 32.0F;
    float cliff_slope_threshold_ = 0.45F;
    std::vector<RvtBiomeLayer> layers_;
    std::unordered_map<RvtPageKey, RvtPhysicalPage, RvtPageKeyHash> page_table_;
    std::uint32_t next_slot_ = 0U;
    std::uint64_t evictions_ = 0U;
};

}
