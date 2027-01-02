#include "slash/render/bindless_mdi.hpp"

#include <doctest/doctest.h>

#include <cmath>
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
}

TEST_CASE("MultiDrawIndirect batching, Log-Z light clustering, and Texture3D byte sizing") {
    std::vector<MultiDrawBatchItem> items;
    MultiDrawBatchItem a;
    a.pipeline_hash = 200U;
    a.command.index_count = 36U;
    a.command.instance_count = 2U;
    items.push_back(a);

    MultiDrawBatchItem b;
    b.pipeline_hash = 100U;
    b.command.index_count = 12U;
    b.command.instance_count = 1U;
    items.push_back(b);

    MultiDrawBatchItem c;
    c.pipeline_hash = 200U;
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
    CHECK(mdi.draw_counts.size() == 2U);

    LogZClusterConfig cfg;
    cfg.tiles_x = 8U;
    cfg.tiles_y = 4U;
    cfg.slices_z = 16U;
    cfg.near_z = 0.25F;
    cfg.far_z = 256.0F;
    LogZClusterGrid grid(cfg);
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
    const LogZClusterAssignment assigned = grid.assign_point_lights({light}, 1.0472F, 16.0F / 9.0F);
    CHECK(assigned.offsets.size() == 512U);
    CHECK_FALSE(assigned.indices.empty());
    CHECK(assigned.overflow_drops == 0U);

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

    Texture3DVolumeDesc bad_vol;
    bad_vol.width = 0U;
    CHECK_FALSE(compute_texture3d_byte_size(bad_vol).ok());
}

}
