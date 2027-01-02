#include "slash/procedural/pcg_streaming.hpp"
#include "slash/scene3d/foliage_hism.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace slash;
using namespace slash::scene3d;
using namespace slash::procedural;

TEST_CASE("FoliageChunkGrid batches GPU instances with fade, parting, density culling, and "
          "impostor LOD switch") {
    FoliageChunkGrid grid(32.0F);
    for (std::uint32_t i = 0U; i < 40U; ++i) {
        FoliageGpuInstance inst;
        inst.position = {static_cast<float>(i) * 3.0F, 0.0F, 0.0F};
        inst.archetype_id = i % 2U;
        inst.seed = 100U + i;
        grid.add_instance(inst);
    }
    CHECK(grid.chunk_count() >= 3U);
    CHECK(grid.total_instance_count() == 40U);

    FoliageCullParams params;
    params.camera_position = {0.0F, 1.0F, 0.0F};
    params.near_fade_start = 60.0F;
    params.far_cull_distance = 100.0F;
    params.impostor_switch_distance = 40.0F;
    params.density_scale = 1.0F;
    params.actor_position = {3.0F, 0.0F, 0.0F};
    params.actor_parting_radius = 5.0F;
    params.actor_parting_strength = 0.8F;
    params.time_seconds = 2.0F;

    const auto batches = grid.build_gpu_batches(params);
    REQUIRE(batches.size() == 2U);
    std::size_t mesh_count = 0U;
    std::size_t imp_count = 0U;
    bool saw_parted = false;
    bool saw_faded = false;
    for (const FoliageDrawBatch& b : batches) {
        mesh_count += b.mesh_instances.size();
        imp_count += b.impostor_instances.size();
        for (const FoliageGpuInstance& inst : b.mesh_instances) {
            if (std::fabs(inst.parting_offset.x) > 0.05F) {
                saw_parted = true;
            }
        }
        for (const FoliageGpuInstance& inst : b.impostor_instances) {
            if (inst.fade < 0.99F) {
                saw_faded = true;
            }
        }
    }
    CHECK(mesh_count > 0U);
    CHECK(imp_count > 0U);
    CHECK(mesh_count + imp_count < 40U);
    CHECK(saw_parted);
    CHECK(saw_faded);

    params.density_scale = 0.4F;
    const auto thinned = grid.build_gpu_batches(params);
    std::size_t thin_total = 0U;
    for (const FoliageDrawBatch& b : thinned) {
        thin_total += b.mesh_instances.size() + b.impostor_instances.size();
    }
    CHECK(thin_total < mesh_count + imp_count);
}

TEST_CASE("Octahedral impostor encoding round-trips and bakes atlas texels") {
    const Vec3 dir{0.4F, 0.8F, -0.4472136F};
    const Vec2f oct = encode_octahedral_hemi(dir);
    const Vec3 decoded = decode_octahedral_hemi(oct);
    CHECK(decoded.x == doctest::Approx(dir.x).epsilon(0.02));
    CHECK(decoded.y == doctest::Approx(dir.y).epsilon(0.02));
    CHECK(decoded.z == doctest::Approx(dir.z).epsilon(0.02));

    const std::vector<Vec3> tree{{-0.5F, 0.0F, -0.5F}, {0.5F, 0.0F, 0.5F}, {0.0F, 2.0F, 0.0F}};
    const OctahedralImpostorAtlas atlas =
        bake_octahedral_impostor(tree, {0.2F, 0.6F, 0.25F}, 4U, 8U);
    CHECK(atlas.atlas_width == 32U);
    CHECK(atlas.atlas_height == 32U);
    CHECK(atlas.rgba_albedo.size() == 32U * 32U * 4U);
    std::size_t non_zero_alpha = 0U;
    for (std::size_t i = 3U; i < atlas.rgba_albedo.size(); i += 4U) {
        if (atlas.rgba_albedo[i] == 255U) {
            ++non_zero_alpha;
        }
    }
    CHECK(non_zero_alpha >= 16U);
}

TEST_CASE("PcgPartitionGrid streams hierarchical cells, runs reusable subgraphs, and packs "
          "compute batches") {
    PcgPartitionGrid pcg(32.0F);
    CHECK(pcg.cell_size_for_level(0U) == doctest::Approx(32.0F));
    CHECK(pcg.cell_size_for_level(2U) == doctest::Approx(128.0F));

    PcgSubgraph sub;
    sub.name = "forest_tag";
    PcgSubgraphStep tag_step;
    tag_step.op = "set_attribute";
    tag_step.attribute_name = "biome";
    tag_step.attribute_value = std::string("pine");
    PcgSubgraphStep scale_step;
    scale_step.op = "scale";
    scale_step.scale_factor = 1.5F;
    PcgSubgraphStep filter_step;
    filter_step.op = "filter_density";
    filter_step.min_value = 0.25F;
    filter_step.max_value = 1.0F;
    sub.steps = {tag_step, scale_step, filter_step};
    pcg.register_subgraph(std::move(sub));

    const std::size_t resident =
        pcg.stream_cells({16.0F, 0.0F, 16.0F}, 48.0F, 72.0F, 0U, 8.0F, 42U, {"forest_tag"});
    CHECK(resident > 0U);

    const auto* pts = pcg.cell_points({0, 0, 0U});
    REQUIRE(pts != nullptr);
    REQUIRE_FALSE(pts->empty());
    for (const PcgRichPoint& p : *pts) {
        CHECK(p.base.scale == doctest::Approx(1.5F));
        CHECK(p.base.density >= 0.25F);
        const auto attr_it = p.attributes.find("biome");
        REQUIRE(attr_it != p.attributes.end());
        CHECK(std::get<std::string>(attr_it->second) == "pine");
    }

    const PcgComputeBatch batch = PcgPartitionGrid::pack_compute_batch({0, 0, 0U}, *pts);
    CHECK(batch.point_count == pts->size());
    CHECK(batch.pos_xyz.size() == pts->size() * 3U);
    CHECK(batch.scale_density.size() == pts->size() * 2U);
    CHECK(batch.seeds.size() == pts->size());

    const std::size_t after_move =
        pcg.stream_cells({500.0F, 0.0F, 500.0F}, 48.0F, 72.0F, 0U, 8.0F, 42U, {"forest_tag"});
    CHECK(after_move > 0U);
    CHECK(pcg.cell_points({0, 0, 0U}) == nullptr);
}

}
