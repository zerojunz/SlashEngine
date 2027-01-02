#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"
#include "slash/xr/openxr.hpp"
#include "slash/xr/xr.hpp"

#include <doctest/doctest.h>

#include <cmath>

namespace {

using namespace slash;

TEST_CASE("P1-04 multiview builds distinct per-eye matrices, falls back for mono, and decouples "
          "desktop V-Sync") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World world(components);

    xr::Settings settings;
    settings.enabled = true;
    settings.shaders = true;
    settings.view_configuration = "stereo";
    xr::install(world, settings);

    const xr::XrPacingPolicy before_hmd = xr::pacing_policy(world);
    CHECK_FALSE(before_hmd.hmd_owns_pacing);
    CHECK(before_hmd.desktop_mirror_vsync);

    xr::TestInterface& test = xr::use_test_interface(world);
    test.set_ipd(0.064F);
    const entt::entity origin = world.create("origin").value();
    const entt::entity cam = world.create("cam").value();
    world.ecs().emplace<world::Transform3D>(origin);
    world.ecs().emplace<world::XROrigin3D>(origin);
    world.ecs().emplace<world::Transform3D>(cam);
    world.ecs().emplace<world::Camera3D>(cam);
    world.ecs().emplace<world::XRCamera3D>(cam);
    world.ecs().get<world::Transform3D>(origin).children.push_back(cam);

    const xr::XrPacingPolicy active_hmd = xr::pacing_policy(world);
    CHECK(active_hmd.hmd_owns_pacing);
    CHECK_FALSE(active_hmd.desktop_mirror_vsync);

    const xr::MultiviewState mv = xr::multiview_state(world, 0.1F, 500.0F);
    CHECK(mv.requested);
    CHECK(mv.active);
    CHECK(mv.desktop_vsync_decoupled);
    CHECK(mv.mode == "single_pass_multiview");
    REQUIRE(mv.eyes.size() == 2U);
    CHECK(mv.eyes[0].view[12] != doctest::Approx(mv.eyes[1].view[12]));
    CHECK(std::abs(mv.eyes[0].view[12] - mv.eyes[1].view[12]) ==
          doctest::Approx(0.064F).epsilon(1e-3F));
    CHECK(mv.eyes[0].projection[0] > 0.0F);
    CHECK(mv.eyes[0].projection[5] > 0.0F);
    CHECK(mv.eyes[0].projection[11] == doctest::Approx(-1.0F));

    world::World mono_world(components);
    xr::Settings mono_settings = settings;
    mono_settings.view_configuration = "mono";
    xr::install(mono_world, mono_settings);
    (void)xr::use_test_interface(mono_world);
    const xr::MultiviewState mv_mono = xr::multiview_state(mono_world);
    CHECK(mv_mono.requested);
    CHECK_FALSE(mv_mono.active);
    CHECK(mv_mono.mode == "dual_pass_fallback");
    CHECK(mv_mono.eyes.size() == 1U);
}

}
