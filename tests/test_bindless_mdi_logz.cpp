#include "slash/render/bindless_mdi.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

using namespace slash::render;

TEST_CASE("BindlessDescriptorTable generational allocation, recycling, and >64 capacity") {
    BindlessDescriptorTable table(256U);
    CHECK(table.capacity() == 256U);

    std::vector<BindlessHandle> handles;
    handles.reserve(128U);
    for (std::uint64_t i = 1U; i <= 128U; ++i) {
        const auto h = table.allocate(i * 100U, BindlessResourceKind::Texture2D);
        REQUIRE(h.ok());
        CHECK(table.is_alive(h.value()));
        handles.push_back(h.value());
    }
    CHECK(table.active_count() == 128U);
    const auto dirty1 = table.consume_dirty_indices();
    CHECK(dirty1.size() == 128U);
    CHECK(table.consume_dirty_indices().empty());

    const BindlessHandle victim = handles[10];
    CHECK(table.release(victim));
    CHECK_FALSE(table.is_alive(victim));
    CHECK_FALSE(table.release(victim));
    CHECK_FALSE(table.lookup(victim).has_value());
    const auto dirty_after_release = table.consume_dirty_indices();
    REQUIRE(dirty_after_release.size() == 1U);
    CHECK(dirty_after_release[0] == victim.index);

    const auto reused = table.allocate(999999U, BindlessResourceKind::Texture3D);
    REQUIRE(reused.ok());
    CHECK(reused.value().index == victim.index);
    CHECK(reused.value().generation == victim.generation + 1U);
    CHECK_FALSE(table.is_alive(victim));
    CHECK(table.is_alive(reused.value()));
    const auto entry = table.lookup(reused.value());
    REQUIRE(entry.has_value());
    CHECK(entry->kind == BindlessResourceKind::Texture3D);
    CHECK_FALSE(table.allocate(0U, BindlessResourceKind::Sampler).ok());

    BindlessDescriptorTable tiny(0U);
    CHECK(tiny.capacity() == 1U);
    REQUIRE(tiny.allocate(1U, BindlessResourceKind::StorageBuffer).ok());
    CHECK_FALSE(tiny.allocate(2U, BindlessResourceKind::StorageBuffer).ok());
}

TEST_CASE("MultiDrawIndirect batching, Log-Z light clustering, and Texture3D byte sizing") {
    std::vector<MultiDrawBatchItem> items;
    MultiDrawBatchItem a;
    a.pipeline_hash = 200U;
    a.material_bindless_index = 11U;
    a.command.index_count = 36U;
    a.command.instance_count = 2U;
    items.push_back(a);

    MultiDrawBatchItem b;
    b.pipeline_hash = 100U;
    b.material_bindless_index = 22U;
    b.command.index_count = 12U;
    b.command.instance_count = 1U;
    items.push_back(b);

    MultiDrawBatchItem c;
    c.pipeline_hash = 200U;
    c.material_bindless_index = 33U;
    c.command.index_count = 72U;
    c.command.instance_count = 4U;
    items.push_back(c);

    MultiDrawBatchItem empty;
    empty.pipeline_hash = 300U;
    empty.command.index_count = 0U;
    items.push_back(empty);

    const MultiDrawIndirectBuffer mdi = build_multi_draw_indirect(items);
    REQUIRE(mdi.groups.size() == 2U);
    CHECK(mdi.groups[0].pipeline_hash == 100U);
    CHECK(mdi.groups[0].command_count == 1U);
    CHECK(mdi.groups[1].pipeline_hash == 200U);
    CHECK(mdi.groups[1].command_count == 2U);
    CHECK(mdi.commands.size() == 3U);
    REQUIRE(mdi.material_bindless_indices.size() == 3U);
    CHECK(mdi.material_bindless_indices[0] == 22U);
    CHECK(mdi.material_bindless_indices[1] == 11U);
    CHECK(mdi.material_bindless_indices[2] == 33U);
    CHECK(mdi.draw_counts.size() == 2U);

    LogZClusterConfig cfg;
    cfg.tiles_x = 8U;
    cfg.tiles_y = 4U;
    cfg.slices_z = 16U;
    cfg.near_z = 0.25F;
    cfg.far_z = 256.0F;
    cfg.max_lights_per_cluster = 1U;
    const LogZClusterGrid grid(cfg);
    CHECK(grid.cluster_count() == 512U);
    CHECK(grid.slice_for_view_z(0.25F) == 0U);
    CHECK(grid.slice_for_view_z(256.0F) == 15U);

    const auto b0 = grid.slice_z_bounds(0U);
    const auto b15 = grid.slice_z_bounds(15U);
    CHECK(b0.first == doctest::Approx(0.25).epsilon(1e-3));
    CHECK(b15.second == doctest::Approx(256.0).epsilon(1e-1));
    CHECK((b15.second - b15.first) > (b0.second - b0.first) * 10.0F);

    ClusterPointLight light;
    light.view_position = {0.0F, 0.0F, 8.0F};
    light.radius = 2.0F;
    light.light_index = 7U;
    ClusterPointLight dup = light;
    dup.light_index = 8U;
    const LogZClusterAssignment assigned =
        grid.assign_point_lights({light, dup}, 1.0472F, 16.0F / 9.0F);
    CHECK(assigned.offsets.size() == 512U);
    CHECK_FALSE(assigned.indices.empty());
    CHECK(std::ranges::find(assigned.indices, 7U) != assigned.indices.end());
    CHECK(assigned.overflow_drops > 0U);

    LogZClusterConfig extreme;
    extreme.near_z = 0.1F;
    extreme.far_z = 1.0e38F;
    const LogZClusterGrid clamped_grid(extreme);
    const auto eb0 = clamped_grid.slice_z_bounds(0U);
    CHECK(eb0.first > 0.0F);
    CHECK(eb0.second > eb0.first);

    Texture3DVolumeDesc vol;
    vol.width = 64U;
    vol.height = 32U;
    vol.depth = 64U;
    vol.mip_levels = 3U;
    vol.format = Texture3DFormat::Rgba16Float;
    const auto bytes = compute_texture3d_byte_size(vol);
    REQUIRE(bytes.ok());
    const std::uint64_t expected =
        (64ULL * 32ULL * 64ULL + 32ULL * 16ULL * 32ULL + 16ULL * 8ULL * 16ULL) * 8ULL;
    CHECK(bytes.value() == expected);

    Texture3DVolumeDesc bc7_vol;
    bc7_vol.width = 8U;
    bc7_vol.height = 8U;
    bc7_vol.depth = 4U;
    bc7_vol.mip_levels = 1U;
    bc7_vol.format = Texture3DFormat::Bc7Unorm;
    const auto bc7_bytes = compute_texture3d_byte_size(bc7_vol);
    REQUIRE(bc7_bytes.ok());
    CHECK(bc7_bytes.value() == 2ULL * 2ULL * 16ULL * 4ULL);

    Texture3DVolumeDesc bad_vol;
    bad_vol.width = 0U;
    CHECK_FALSE(compute_texture3d_byte_size(bad_vol).ok());

    Texture3DVolumeDesc bad_mips;
    bad_mips.width = 1U;
    bad_mips.height = 1U;
    bad_mips.depth = 1U;
    bad_mips.mip_levels = 2U;
    CHECK_FALSE(compute_texture3d_byte_size(bad_mips).ok());
}

}
