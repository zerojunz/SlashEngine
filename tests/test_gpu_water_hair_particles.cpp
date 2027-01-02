#include "slash/scene3d/hair_gpu.hpp"
#include "slash/scene3d/water_gpu.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

namespace {

using namespace slash;
using namespace slash::scene3d;

TEST_CASE("SpectralWaterSurface evaluates Gerstner waves, Beer-Lambert optics, clipmap rings, and "
          "FFT tiles") {
    SpectralWaterSurface water;
    const WaterSurfaceSample s0 = water.evaluate_surface(4.0F, 2.0F, 0.0F);
    const WaterSurfaceSample s1 = water.evaluate_surface(4.0F, 2.0F, 1.5F);
    CHECK(std::fabs(s1.displaced_position.y - s0.displaced_position.y) > 0.01F);
    CHECK(s0.normal.y > 0.5F);

    const WaterShadingResult shallow =
        water.evaluate_optics(0.3F, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.2F, 0.9F, 0.1F},
                              {0.8F, 0.7F, 0.5F}, 1.0F, 1.0F, 0.5F);
    const WaterShadingResult deep =
        water.evaluate_optics(12.0F, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.2F, 0.9F, 0.1F},
                              {0.8F, 0.7F, 0.5F}, 1.0F, 1.0F, 0.5F);
    CHECK(shallow.transmittance_rgb[0] > deep.transmittance_rgb[0]);
    CHECK(deep.transmittance_rgb[2] > deep.transmittance_rgb[0]);
    CHECK(shallow.shoreline_foam > deep.shoreline_foam);

    const auto rings = water.build_clipmap_rings({17.5F, 5.0F, -9.2F}, 1.0F, 4);
    REQUIRE(rings.size() == 4U);
    CHECK(rings[1].cell_size == doctest::Approx(2.0F));
    CHECK(rings[1].inner_radius == doctest::Approx(rings[0].outer_radius));

    const auto tile = water.generate_fft_height_tile(16U, 32.0F, 1.0F);
    CHECK(tile.size() == 256U);
}

TEST_CASE("GpuHairGroom simulates PBD strands, Marschner lobes, deep opacity shadow, LODs, and "
          "groom import") {
    GpuHairGroom groom;
    groom.add_strand({{0.0F, 1.0F, 0.0F}, {0.0F, 0.9F, 0.0F}, {0.0F, 0.8F, 0.0F}});
    HairSimParams sim;
    sim.wind = {5.0F, 0.0F, 0.0F};
    for (int i = 0; i < 10; ++i) {
        groom.simulate_step(0.016F, sim);
    }
    REQUIRE(groom.strand_count() == 1U);
    CHECK(groom.strands()[0].positions[0].y == doctest::Approx(1.0F));
    CHECK(groom.strands()[0].positions[2].x > 0.005F);

    MarschnerHairMaterial mat;
    const MarschnerEvalResult m = GpuHairGroom::evaluate_marschner(
        {0.0F, -1.0F, 0.0F}, {0.2F, 0.8F, 0.5F}, {0.0F, 0.2F, 0.98F}, mat);
    CHECK(m.total[0] > 0.0F);
    CHECK(m.r_lobe[0] >= 0.0F);
    CHECK(m.trt_lobe[0] >= 0.0F);

    DeepOpacityLayer dom;
    dom.front_depth = 1.0F;
    dom.optical_depth = {0.4F, 0.4F, 0.4F, 0.4F};
    const float tr_front = GpuHairGroom::evaluate_deep_opacity_shadow(dom, 0.9F, 0.25F);
    const float tr_deep = GpuHairGroom::evaluate_deep_opacity_shadow(dom, 2.0F, 0.25F);
    CHECK(tr_front == doctest::Approx(1.0F));
    CHECK(tr_deep < 0.3F);

    CHECK(GpuHairGroom::select_lod(2.0F, 8.0F, 24.0F).mode == HairLodMode::Strands);
    CHECK(GpuHairGroom::select_lod(12.0F, 8.0F, 24.0F).mode == HairLodMode::Cards);
    CHECK(GpuHairGroom::select_lod(30.0F, 8.0F, 24.0F).mode == HairLodMode::ProxyMesh);

    const auto bad = GpuHairGroom::import_groom_curves("obj", {{{0, 0, 0}, {0, 1, 0}}});
    CHECK_FALSE(bad.ok());
    const auto ok = GpuHairGroom::import_groom_curves("alembic", {{{0, 0, 0}, {0, -0.2F, 0}}});
    REQUIRE(ok.ok());
    CHECK(ok.value().strands.size() == 1U);
}

TEST_CASE("GpuParticleFluidSystem runs sub-emitters, radix sort, ribbon trails, and PBF fluid") {
    GpuParticleFluidSystem sys;
    GpuParticle3D p1;
    p1.position = {0.0F, 1.0F, 2.0F};
    p1.lifetime = 0.2F;
    p1.sub_emitter_id = 1U;
    GpuParticle3D p2;
    p2.position = {0.0F, 1.0F, 10.0F};
    p2.lifetime = 5.0F;
    GpuParticle3D p3;
    p3.position = {0.0F, 1.0F, 5.0F};
    p3.lifetime = 5.0F;
    sys.spawn(p1);
    sys.spawn(p2);
    sys.spawn(p3);

    const auto order = sys.radix_sort_back_to_front({0.0F, 1.0F, 0.0F});
    REQUIRE(order.size() == 3U);
    CHECK(sys.particles()[order[0]].position.z > sys.particles()[order[1]].position.z);
    CHECK(sys.particles()[order[1]].position.z > sys.particles()[order[2]].position.z);

    const std::size_t spawned = sys.step_particles(0.25F, {0.0F, -9.81F, 0.0F}, 4U);
    CHECK(spawned == 4U);
    CHECK(sys.alive_count() == 6U);

    const auto ribbon = GpuParticleFluidSystem::build_ribbon_trail(
        {{0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 2.0F, 0.0F}}, {0.0F, 1.0F, 5.0F}, 0.25F);
    CHECK(ribbon.size() == 6U);

    std::vector<PbfFluidParticle> fluid(2U);
    fluid[0].position = {0.0F, 0.5F, 0.0F};
    fluid[1].position = {0.05F, 0.5F, 0.0F};
    GpuParticleFluidSystem::step_pbf_fluid(fluid, 0.016F, 0.3F, 1000.0F);
    CHECK(fluid[0].density > 0.0F);
    CHECK(std::fabs(fluid[1].position.x - fluid[0].position.x) > 0.05F);
}

}
