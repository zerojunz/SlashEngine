#include "slash/scene3d/terrain_streaming.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace {

using namespace slash;
using namespace slash::scene3d;

std::vector<float> flat_tile_heights(int res, float h) {
    return std::vector<float>(static_cast<std::size_t>(res) * static_cast<std::size_t>(res), h);
}

TEST_CASE(
    "TerrainTileGrid streams tiles, computes CDLOD morphs, and tracks partial dirty patches") {
    TerrainTileGrid grid;
    grid.configure(17, 64.0F, 96.0F, 140.0F);

    const auto gen = [](TerrainTileCoord c) {
        std::vector<float> h(std::size_t{17} * 17U, 0.0F);
        for (int z = 0; z < 17; ++z) {
            for (int x = 0; x < 17; ++x) {
                h[static_cast<std::size_t>(z) * 17U + static_cast<std::size_t>(x)] =
                    static_cast<float>(c.tx) * 2.0F + static_cast<float>(x) * 0.25F;
            }
        }
        return h;
    };

    const TerrainStreamingReport r1 = grid.update_streaming({32.0F, 0.0F, 32.0F}, gen);
    CHECK(r1.loaded > 0U);
    CHECK(grid.tile_count() == r1.resident);
    const auto h_sample = grid.sample_height(32.0F, 32.0F);
    REQUIRE(h_sample.has_value());
    CHECK(*h_sample == doctest::Approx(2.0F).epsilon(0.01));

    const auto initial_dirty = grid.consume_dirty_patches();
    CHECK(initial_dirty.size() == r1.loaded);
    CHECK(grid.pending_dirty_patch_count() == 0U);

    const std::size_t edited = grid.edit_height_brush(32.0F, 32.0F, 8.0F, 5.0F);
    CHECK(edited > 0U);
    const auto partial_dirty = grid.consume_dirty_patches();
    REQUIRE(partial_dirty.size() == 1U);
    CHECK(partial_dirty[0].min_x > 0);
    CHECK(partial_dirty[0].max_x < 16);

    const auto nodes = grid.select_cdlod_nodes({32.0F, 5.0F, 32.0F}, 32.0F, 3);
    CHECK(nodes.size() >= grid.tile_count());
    for (const CdlodNode& n : nodes) {
        CHECK(n.morph_factor >= 0.0F);
        CHECK(n.morph_factor <= 1.0F);
    }

    const TerrainStreamingReport r2 = grid.update_streaming({1000.0F, 0.0F, 1000.0F}, gen);
    CHECK(r2.evicted > 0U);
}

TEST_CASE("TerrainRvtAtlas supports 64+ biome layers, triplanar cliffs, LRU paging, and spline "
          "carving invalidation") {
    TerrainTileGrid grid;
    grid.configure(33, 64.0F, 128.0F, 192.0F);
    std::vector<float> cliff(std::size_t{33} * 33U, 0.0F);
    for (int z = 0; z < 33; ++z) {
        for (int x = 0; x < 33; ++x) {
            cliff[static_cast<std::size_t>(z) * 33U + static_cast<std::size_t>(x)] =
                x >= 16 ? 30.0F : 0.0F;
        }
    }
    REQUIRE(grid.set_tile({0, 0}, std::move(cliff)));

    TerrainRvtAtlas rvt(16U, 4U, 32.0F);
    rvt.set_cliff_slope_threshold(0.35F);
    for (int i = 0; i < 64; ++i) {
        RvtBiomeLayer biome;
        biome.name = "biome_" + std::to_string(i);
        biome.albedo = {0.2F, 0.5F, 0.2F};
        biome.height_min = static_cast<float>(i) * 1.0F - 10.0F;
        biome.height_max = static_cast<float>(i) * 1.0F + 2.0F;
        rvt.add_biome_layer(std::move(biome));
    }
    RvtBiomeLayer cliff_layer;
    cliff_layer.name = "cliff_rock";
    cliff_layer.albedo = {0.45F, 0.42F, 0.40F};
    cliff_layer.roughness = 0.92F;
    cliff_layer.triplanar = true;
    const std::uint32_t cliff_id = rvt.add_biome_layer(std::move(cliff_layer));
    CHECK(rvt.biome_layer_count() == 65U);

    const RvtSurfaceSample steep = rvt.evaluate_surface(grid, 32.0F, 32.0F);
    CHECK(steep.cliff_blend > 0.5F);
    CHECK(steep.dominant_layer == cliff_id);

    for (std::int32_t p = 0; p < 6; ++p) {
        const RvtPhysicalPage* page =
            rvt.request_page(grid, {p, 0, 0U}, static_cast<std::uint64_t>(p + 1));
        REQUIRE(page != nullptr);
        CHECK(page->rgba_albedo.size() == std::size_t{16} * 16U * 4U);
    }
    CHECK(rvt.resident_page_count() == 4U);
    CHECK(rvt.eviction_count() == 2U);

    TerrainTileGrid flat_grid;
    flat_grid.configure(33, 64.0F, 128.0F, 192.0F);
    REQUIRE(flat_grid.set_tile({0, 0}, flat_tile_heights(33, 10.0F)));
    (void)flat_grid.consume_dirty_patches();

    TerrainSplineStroke river;
    river.control_points = {{8.0F, 10.0F, 32.0F}, {56.0F, 10.0F, 32.0F}};
    river.half_width = 4.0F;
    river.blend_width = 4.0F;
    river.depth_offset = -4.0F;
    river.carve_river = true;
    const TerrainSplineResult carved = flat_grid.carve_spline(river);
    CHECK(carved.modified_samples > 0U);
    CHECK(carved.dirty_tiles == 1U);
    const auto river_center = flat_grid.sample_height(32.0F, 32.0F);
    REQUIRE(river_center.has_value());
    CHECK(*river_center == doctest::Approx(6.0F).epsilon(0.1));

    const std::size_t inv =
        rvt.invalidate_world_rect(carved.min_x, carved.min_z, carved.max_x, carved.max_z);
    CHECK(inv >= 1U);
}

}
