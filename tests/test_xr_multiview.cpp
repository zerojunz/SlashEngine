#include "slash/render/mesh.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"
#include "slash/xr/xr.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <entt/entity/entity.hpp>
#include <limits>

namespace {

using namespace slash;

TEST_CASE("P1-04 BUG-05: xr.shaders.enabled produces stereo multiview state matching reversed-Z "
          "frustum and orthonormalized view matrix") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World world(components);

    xr::Settings settings;
    settings.enabled = true;
    settings.shaders = true;
    settings.view_configuration = "stereo";
    xr::install(world, settings);

    CHECK(xr::check_nodes(world).empty());

    const xr::XrPacingPolicy before_hmd = xr::pacing_policy(world);
    CHECK_FALSE(before_hmd.hmd_owns_pacing);
    CHECK(before_hmd.desktop_mirror_vsync);

    const xr::MultiviewState inactive = xr::multiview_state(world);
    CHECK(inactive.requested);
    CHECK_FALSE(inactive.active);
    CHECK(inactive.mode == "inactive");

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
    CHECK(mv.mode == "single_pass_multiview");
    CHECK(mv.desktop_vsync_decoupled);
    REQUIRE(mv.eyes.size() == 2U);

    CHECK(mv.eyes[0].transform.origin.x != doctest::Approx(mv.eyes[1].transform.origin.x));
    CHECK(std::abs(mv.eyes[0].view[12] - mv.eyes[1].view[12]) ==
          doctest::Approx(0.064F).epsilon(1e-3F));

    for (const xr::MultiviewEye& eye : mv.eyes) {
        const xr::Matrix4 expected_proj =
            render::frustum(eye.fov.left, eye.fov.right, eye.fov.down, eye.fov.up, 0.1F, 500.0F);
        const xr::Matrix4 expected_view = world::orthonormalized(eye.transform).inverse().matrix();
        for (std::size_t i = 0U; i < 16U; ++i) {
            CHECK(eye.projection[i] == doctest::Approx(expected_proj[i]));
            CHECK(eye.view[i] == doctest::Approx(expected_view[i]));
        }
        CHECK(eye.projection[10] == doctest::Approx(0.1F / (500.0F - 0.1F)));
        CHECK(eye.projection[11] == doctest::Approx(-1.0F));
        CHECK(eye.projection[14] == doctest::Approx((0.1F * 500.0F) / (500.0F - 0.1F)));
    }

    world::Affine3D scaled;
    scaled.x = {2.0F, 0.0F, 0.0F};
    scaled.y = {0.0F, 2.0F, 0.0F};
    scaled.z = {0.0F, 0.0F, 2.0F};
    scaled.origin = {1.0F, 2.0F, 3.0F};
    const xr::Matrix4 ortho_view = xr::view_matrix(scaled);
    const xr::Matrix4 ref_view = world::orthonormalized(scaled).inverse().matrix();
    for (std::size_t i = 0U; i < 16U; ++i) {
        CHECK(ortho_view[i] == doctest::Approx(ref_view[i]));
    }

    const json::Value state = xr::state_json(world);
    const json::Value* mv_json = state.find("multiview");
    REQUIRE(mv_json != nullptr);
    REQUIRE(mv_json->find("requested") != nullptr);
    CHECK(mv_json->find("requested")->as_bool());
    REQUIRE(mv_json->find("active") != nullptr);
    CHECK(mv_json->find("active")->as_bool());
    REQUIRE(mv_json->find("mode") != nullptr);
    CHECK(mv_json->find("mode")->as_string() == "single_pass_multiview");
    REQUIRE(mv_json->find("render_mode") != nullptr);
    CHECK(mv_json->find("render_mode")->as_string() == "multiview");
    REQUIRE(mv_json->find("view_count") != nullptr);
    CHECK(mv_json->find("view_count")->as_int() == 2);
    REQUIRE(mv_json->find("depth_layer_supported") != nullptr);
    CHECK_FALSE(mv_json->find("depth_layer_supported")->as_bool());
    REQUIRE(mv_json->find("desktop_vsync_decoupled") != nullptr);
    CHECK(mv_json->find("desktop_vsync_decoupled")->as_bool());

    world::World mono_world(components);
    xr::Settings mono_settings = settings;
    mono_settings.view_configuration = "mono";
    xr::install(mono_world, mono_settings);
    const json::Value inactive_state = xr::state_json(mono_world);
    const json::Value* mv_inactive = inactive_state.find("multiview");
    REQUIRE(mv_inactive != nullptr);
    REQUIRE(mv_inactive->find("render_mode") != nullptr);
    CHECK(mv_inactive->find("render_mode")->as_string() == "inactive");
    REQUIRE(mv_inactive->find("view_count") != nullptr);
    CHECK(mv_inactive->find("view_count")->as_int() == 0);

    (void)xr::use_test_interface(mono_world);
    const xr::MultiviewState mv_mono = xr::multiview_state(mono_world);
    CHECK(mv_mono.requested);
    CHECK_FALSE(mv_mono.active);
    CHECK(mv_mono.mode == "mono");
    CHECK(mv_mono.render_mode == "mono");
    CHECK(mv_mono.eyes.size() == 1U);
    const json::Value mono_state = xr::state_json(mono_world);
    const json::Value* mv_mono_json = mono_state.find("multiview");
    REQUIRE(mv_mono_json != nullptr);
    REQUIRE(mv_mono_json->find("render_mode") != nullptr);
    CHECK(mv_mono_json->find("render_mode")->as_string() == "mono");

    world::World off_world(components);
    xr::Settings off = settings;
    off.shaders = false;
    xr::install(off_world, off);
    (void)xr::use_test_interface(off_world);
    const xr::MultiviewState mv_off = xr::multiview_state(off_world);
    CHECK_FALSE(mv_off.requested);
    CHECK_FALSE(mv_off.active);
    CHECK(mv_off.mode == "disabled");
    CHECK(mv_off.render_mode == "stereo");
    const json::Value off_state = xr::state_json(off_world);
    const json::Value* mv_off_json = off_state.find("multiview");
    REQUIRE(mv_off_json != nullptr);
    REQUIRE(mv_off_json->find("render_mode") != nullptr);
    CHECK(mv_off_json->find("render_mode")->as_string() == "stereo");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const xr::Fov bad_fov{.left = nan, .right = -2.0F, .down = 1.0F, .up = 0.5F};
    const xr::Matrix4 fallback_proj = xr::projection_matrix(bad_fov, -1.0F, 0.01F);
    const xr::Matrix4 expected_fallback = render::frustum(-1.0F, 1.0F, 1.0F, 3.0F, 0.05F, 1000.05F);
    for (std::size_t i = 0U; i < 16U; ++i) {
        CHECK(std::isfinite(fallback_proj[i]));
        CHECK(fallback_proj[i] == doctest::Approx(expected_fallback[i]));
    }
}

}
