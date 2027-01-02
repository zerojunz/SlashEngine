#include "slash/render/gi_vsm_splats.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <vector>

namespace {

using namespace slash::render;

TEST_CASE("SdfgiBrickUpdater invalidates only intersecting dynamic object bricks") {
    SdfgiBrickUpdater updater(2.0F, 3U);
    CHECK(updater.brick_size_for_cascade(0U) == doctest::Approx(2.0));
    CHECK(updater.brick_size_for_cascade(2U) == doctest::Approx(8.0));

    SdfgiDynamicObject box;
    box.object_id = 1U;
    box.bounds_min = {0.1F, 0.1F, 0.1F};
    box.bounds_max = {1.5F, 1.5F, 1.5F};
    const std::size_t marked1 = updater.update_object(box);
    CHECK(marked1 == 3U);
    const auto bricks1 = updater.consume_dirty_bricks();
    CHECK(bricks1.size() == 3U);
    CHECK(updater.dirty_brick_count() == 0U);

    box.bounds_min = {0.101F, 0.1F, 0.1F};
    box.bounds_max = {1.501F, 1.5F, 1.5F};
    const std::size_t marked2 = updater.update_object(box);
    CHECK(marked2 == 3U);
    CHECK(updater.remove_object(1U) == 0U);
    (void)updater.consume_dirty_bricks();
}

TEST_CASE("VirtualShadowMapPool LRU caching, PCSS, radix splat sort, LTC area light, and sky LUT") {
    VirtualShadowMapPool vsm(3U);
    for (std::int32_t x = 0; x < 5; ++x) {
        const VsmPhysicalPage* p = vsm.request_page({0U, x, 0}, static_cast<std::uint64_t>(x + 1));
        REQUIRE(p != nullptr);
    }
    CHECK(vsm.resident_pages() == 3U);
    CHECK(vsm.evictions() == 2U);
    CHECK(vsm.mark_static_cached({0U, 4, 0}));
    CHECK(vsm.invalidate_dynamic_pages(0U, 3, -1, 5, 1) >= 2U);
    CHECK(vsm.clear_dynamic_dirty({0U, 4, 0}));
    const VsmPhysicalPage* p4 = vsm.request_page({0U, 4, 0}, 10U);
    REQUIRE(p4 != nullptr);
    CHECK_FALSE(p4->dynamic_dirty);

    const float pcss_near = compute_pcss_penumbra_radius(10.0F, 9.0F, 0.5F);
    const float pcss_far = compute_pcss_penumbra_radius(10.0F, 2.0F, 0.5F);
    CHECK(pcss_far > pcss_near);
    CHECK(compute_pcss_penumbra_radius(5.0F, 6.0F, 0.5F) == doctest::Approx(0.0));
    CHECK(std::isfinite(
        compute_pcss_penumbra_radius(std::numeric_limits<float>::max(), 2.0e-5F, 10.0F)));

    std::vector<GaussianSplatInput> splats(4U);
    splats[0] = {.splat_id = 1U,
                 .view_depth = 12.0F,
                 .screen_x = 10.0F,
                 .screen_y = 10.0F,
                 .screen_radius = 4.0F};
    splats[1] = {.splat_id = 2U,
                 .view_depth = 2.0F,
                 .screen_x = 20.0F,
                 .screen_y = 10.0F,
                 .screen_radius = 4.0F};
    splats[2] = {.splat_id = 3U,
                 .view_depth = 6.0F,
                 .screen_x = 10.0F,
                 .screen_y = 10.0F,
                 .screen_radius = 4.0F};
    splats[3] = {.splat_id = 4U,
                 .view_depth = -0.0F,
                 .screen_x = 40.0F,
                 .screen_y = 40.0F,
                 .screen_radius = 2.0F};
    const SplatTileSortResult sorted = radix_sort_and_bin_splats(splats, 64U, 64U, 16U);
    REQUIRE(sorted.sorted_indices.size() == 4U);
    CHECK(sorted.sorted_indices[0] == 3U);
    CHECK(sorted.sorted_indices[1] == 1U);
    CHECK(sorted.sorted_indices[2] == 2U);
    CHECK(sorted.sorted_indices[3] == 0U);
    CHECK(sorted.tile_counts[0] == 2U);

    LtcAreaLightDesc area;
    area.position = {0.0F, 4.0F, 0.0F};
    area.normal = {0.0F, -1.0F, 0.0F};
    area.half_width = 2.0F;
    area.half_height = 2.0F;
    area.radiance = {10.0F, 8.0F, 6.0F};
    const auto lit = evaluate_ltc_area_light({0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, 0.35F, area);
    CHECK(lit[0] > lit[1]);
    CHECK(lit[1] > lit[2]);
    CHECK(lit[2] > 0.0F);

    AtmosphereParams atm;
    const auto zenith = evaluate_hillaire_sky_transmittance(0.0F, 1.0F, atm);
    const auto mid = evaluate_hillaire_sky_transmittance(0.0F, 0.2F, atm);
    const auto horizon = evaluate_hillaire_sky_transmittance(0.0F, 0.05F, atm);
    const auto ground = evaluate_hillaire_sky_transmittance(0.0F, -0.2F, atm);
    CHECK(zenith[0] > mid[0]);
    CHECK(mid[0] > horizon[0]);
    CHECK(zenith[0] > zenith[2]);
    CHECK(ground[0] == doctest::Approx(0.0));
}

}
