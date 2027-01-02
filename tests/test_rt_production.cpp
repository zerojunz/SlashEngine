#include "slash/render/rt_production.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {

using namespace slash::render;

TEST_CASE("RtBlasRefitManager plans build, refit, rebuild on distortion, and static compaction") {
    RtBlasRefitManager mgr;

    BlasMeshDesc stat_mesh;
    stat_mesh.mesh_id = 1U;
    stat_mesh.vertex_count = 1000U;
    stat_mesh.index_count = 3000U;
    stat_mesh.allow_update = false;
    stat_mesh.allow_compaction = true;
    stat_mesh.bounds_min = {-1.0F, -1.0F, -1.0F};
    stat_mesh.bounds_max = {1.0F, 1.0F, 1.0F};
    mgr.upsert_mesh(stat_mesh);

    BlasMeshDesc anim_mesh;
    anim_mesh.mesh_id = 2U;
    anim_mesh.vertex_count = 500U;
    anim_mesh.index_count = 1500U;
    anim_mesh.allow_update = true;
    anim_mesh.allow_compaction = false;
    anim_mesh.bounds_min = {-1.0F, -1.0F, -1.0F};
    anim_mesh.bounds_max = {1.0F, 1.0F, 1.0F};
    mgr.upsert_mesh(anim_mesh);

    const BlasFramePlan f1 = mgr.plan_frame_updates(2.0F);
    CHECK(f1.builds.size() == 2U);
    CHECK(f1.refits.empty());
    CHECK(f1.coalesced_barriers == 1U);

    anim_mesh.bounds_max = {1.1F, 1.1F, 1.1F};
    mgr.upsert_mesh(anim_mesh);
    const BlasFramePlan f2 = mgr.plan_frame_updates(2.0F);
    CHECK(f2.builds.empty());
    REQUIRE(f2.refits.size() == 1U);
    CHECK(f2.refits[0].mesh_id == 2U);
    REQUIRE(f2.compactions.size() == 1U);
    CHECK(f2.compactions[0].mesh_id == 1U);
    CHECK(f2.coalesced_barriers == 2U);

    anim_mesh.bounds_max = {10.0F, 10.0F, 10.0F};
    mgr.upsert_mesh(anim_mesh);
    const BlasFramePlan f3 = mgr.plan_frame_updates(2.0F);
    REQUIRE(f3.builds.size() == 1U);
    CHECK(f3.builds[0].mesh_id == 2U);
    CHECK(f3.refits.empty());
    CHECK(f3.compactions.empty());
    CHECK(mgr.remove_mesh(2U));
    CHECK(mgr.mesh_count() == 1U);

    mgr.upsert_mesh(stat_mesh);
    const BlasFramePlan f4 = mgr.plan_frame_updates(2.0F);
    CHECK(f4.builds.empty());
    CHECK(f4.refits.empty());
    CHECK(f4.compactions.empty());
}

TEST_CASE("Ray-differential mip selection, GPU ReSTIR resampling, and SVGF denoising") {
    const float mip_near = compute_ray_differential_mip(0.5F, 0.002F, 1.0F, 512.0F, 8U);
    const float mip_far = compute_ray_differential_mip(20.0F, 0.002F, 1.0F, 512.0F, 8U);
    const float mip_grazing = compute_ray_differential_mip(20.0F, 0.002F, 0.25F, 512.0F, 8U);
    CHECK(mip_near == doctest::Approx(0.0));
    CHECK(mip_far > mip_near);
    CHECK(mip_grazing >= mip_far);
    CHECK(mip_grazing <= 7.0F);

    std::uint32_t rng = 12345U;
    RestirReservoir r1;
    RestirSample s0;
    s0.light_index = 1U;
    s0.target_pdf = 0.5F;
    RestirSample s1;
    s1.light_index = 2U;
    s1.target_pdf = 2.0F;
    GpuRestirResampler::update_reservoir(r1, s0, 1.0F, rng);
    GpuRestirResampler::update_reservoir(r1, s1, 4.0F, rng);
    GpuRestirResampler::finalize_reservoir(r1);
    CHECK(r1.sample_count == 2U);
    CHECK(r1.final_weight > 0.0F);

    RestirReservoir r2 = r1;
    const RestirReservoir combined =
        GpuRestirResampler::combine_reservoirs(r1, r2, r2.sample.target_pdf, 20U, rng);
    CHECK(combined.sample_count == 4U);
    CHECK(combined.final_weight > 0.0F);

    RestirReservoir saturated{};
    saturated.sample.light_index = 9U;
    saturated.sample.target_pdf = 1.0F;
    saturated.sample_count = 20U;
    saturated.final_weight = 1.0F;
    const RestirReservoir sat_combined =
        GpuRestirResampler::combine_reservoirs(saturated, saturated, 1.0F, 20U, rng);
    CHECK(sat_combined.sample_count == 20U);
    CHECK(sat_combined.final_weight == doctest::Approx(1.0).epsilon(1e-3));

    SvgfDenoiser denoiser;
    std::vector<SvgfHistoryPixel> history;
    std::vector<SvgfPixelInput> frame(16U);
    for (std::size_t i = 0U; i < 16U; ++i) {
        const float v = (i % 2U == 0U) ? 1.5F : 0.5F;
        frame[i].radiance = {v, v, v};
        frame[i].normal = {0.0F, 1.0F, 0.0F};
        frame[i].depth = 10.0F;
    }
    const auto out1 = denoiser.denoise_frame(4U, 4U, frame, history);
    REQUIRE(out1.size() == 16U);
    REQUIRE(history.size() == 16U);
    float max_diff1 = 0.0F;
    for (const auto& p : out1) {
        max_diff1 = std::max(max_diff1, std::fabs(p[0] - 1.0F));
    }
    CHECK(max_diff1 < 0.5F);

    const auto out2 = denoiser.denoise_frame(4U, 4U, frame, history);
    CHECK(history[0].history_length == doctest::Approx(2.0));
    CHECK(out2.size() == 16U);

    frame[0].depth = std::numeric_limits<float>::quiet_NaN();
    const auto out_nan = denoiser.denoise_frame(4U, 4U, frame, history);
    REQUIRE(out_nan.size() == 16U);
    for (const auto& p : out_nan) {
        CHECK(std::isfinite(p[0]));
        CHECK(std::isfinite(p[1]));
        CHECK(std::isfinite(p[2]));
    }
}

}
