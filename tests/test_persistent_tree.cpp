#include "slash/core/math.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/persistent_tree.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>

namespace world = slash::world;

namespace {

bool approx_vec3(const slash::Vec3& a, const slash::Vec3& b, double eps = 1e-4) {
    return std::abs(static_cast<double>(a.x) - static_cast<double>(b.x)) <= eps &&
           std::abs(static_cast<double>(a.y) - static_cast<double>(b.y)) <= eps &&
           std::abs(static_cast<double>(a.z) - static_cast<double>(b.z)) <= eps;
}

bool approx_affine3d(const world::Affine3D& a, const world::Affine3D& b, double eps = 1e-4) {
    return approx_vec3(a.x, b.x, eps) && approx_vec3(a.y, b.y, eps) && approx_vec3(a.z, b.z, eps) &&
           approx_vec3(a.origin, b.origin, eps);
}

bool approx_affine2d(const world::Affine2D& a, const world::Affine2D& b, double eps = 1e-4) {
    return std::abs(static_cast<double>(a.x.x) - static_cast<double>(b.x.x)) <= eps &&
           std::abs(static_cast<double>(a.x.y) - static_cast<double>(b.x.y)) <= eps &&
           std::abs(static_cast<double>(a.y.x) - static_cast<double>(b.y.x)) <= eps &&
           std::abs(static_cast<double>(a.y.y) - static_cast<double>(b.y.y)) <= eps &&
           std::abs(static_cast<double>(a.origin.x) - static_cast<double>(b.origin.x)) <= eps &&
           std::abs(static_cast<double>(a.origin.y) - static_cast<double>(b.origin.y)) <= eps;
}

}

TEST_CASE("persistent_tree3d: parity with Tree3D and subtree-only dirty recomputation") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World w(components);

    const entt::entity root = w.create("root").value();
    const entt::entity branch_a = w.create("branch_a").value();
    const entt::entity leaf_a = w.create("leaf_a").value();
    const entt::entity branch_b = w.create("branch_b").value();
    const entt::entity leaf_b = w.create("leaf_b").value();
    const entt::entity detached = w.create("detached").value();

    w.ecs().emplace<world::Transform3D>(
        root,
        world::Transform3D{.position = {slash::real_t{10}, slash::real_t{2}, slash::real_t{-3}},
                           .rotation = {slash::real_t{0}, slash::real_t{0.5}, slash::real_t{0}},
                           .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                           .visible = true,
                           .top_level = false,
                           .children = {branch_a, branch_b}});
    w.ecs().emplace<world::Transform3D>(
        branch_a,
        world::Transform3D{.position = {slash::real_t{1}, slash::real_t{2}, slash::real_t{3}},
                           .rotation = {slash::real_t{0.25}, slash::real_t{0}, slash::real_t{0}},
                           .scale = {slash::real_t{2}, slash::real_t{2}, slash::real_t{2}},
                           .visible = true,
                           .top_level = false,
                           .children = {leaf_a, detached}});
    w.ecs().emplace<world::Transform3D>(
        leaf_a,
        world::Transform3D{.position = {slash::real_t{4}, slash::real_t{0}, slash::real_t{0}},
                           .rotation = {},
                           .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                           .visible = true,
                           .top_level = false,
                           .children = {}});
    w.ecs().emplace<world::Transform3D>(
        detached,
        world::Transform3D{.position = {slash::real_t{50}, slash::real_t{0}, slash::real_t{0}},
                           .rotation = {},
                           .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                           .visible = true,
                           .top_level = true,
                           .children = {}});
    w.ecs().emplace<world::Transform3D>(
        branch_b,
        world::Transform3D{.position = {slash::real_t{-5}, slash::real_t{1}, slash::real_t{0}},
                           .rotation = {},
                           .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                           .visible = false,
                           .top_level = false,
                           .children = {leaf_b}});
    w.ecs().emplace<world::Transform3D>(
        leaf_b,
        world::Transform3D{.position = {slash::real_t{0}, slash::real_t{3}, slash::real_t{0}},
                           .rotation = {},
                           .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                           .visible = true,
                           .top_level = false,
                           .children = {}});

    world::PersistentTree3D& ptree = world::persistent_tree3d(w);
    ptree.sync(w);
    CHECK(ptree.topology_rebuilds() == 1U);
    CHECK(ptree.last_recomputed_count() == 6U);

    const world::Tree3D ref(w);
    CHECK(ptree.order() == ref.order());
    for (const entt::entity e : ref.order()) {
        CHECK(ptree.parent(e) == ref.parent(e));
        CHECK(ptree.transform_parent(e) == ref.transform_parent(e));
        CHECK(ptree.visible(e) == ref.visible(e));
        CHECK(approx_affine3d(ptree.global(e), ref.global(e)));
    }
    CHECK_FALSE(ptree.visible(leaf_b));
    CHECK(ptree.visible(leaf_a));
    CHECK((ptree.transform_parent(detached) == entt::null));

    ptree.sync(w);
    CHECK(ptree.topology_rebuilds() == 1U);
    CHECK(ptree.last_recomputed_count() == 0U);

    w.ecs().get<world::Transform3D>(leaf_a).position.x = slash::real_t{9};
    ptree.sync(w);
    CHECK(ptree.topology_rebuilds() == 1U);
    CHECK(ptree.last_recomputed_count() == 1U);
    CHECK(approx_affine3d(ptree.global(leaf_a), world::Tree3D(w).global(leaf_a)));

    w.ecs().get<world::Transform3D>(branch_a).position.y = slash::real_t{7};
    ptree.sync(w);
    CHECK(ptree.topology_rebuilds() == 1U);
    CHECK(ptree.last_recomputed_count() == 3U);
    const world::Tree3D ref2(w);
    CHECK(approx_affine3d(ptree.global(branch_a), ref2.global(branch_a)));
    CHECK(approx_affine3d(ptree.global(leaf_a), ref2.global(leaf_a)));
    CHECK(approx_affine3d(ptree.global(detached), ref2.global(detached)));

    world::Tree3D::Locals overrides;
    overrides.emplace(
        branch_a,
        world::Affine3D{.x = {slash::real_t{1}, slash::real_t{0}, slash::real_t{0}},
                        .y = {slash::real_t{0}, slash::real_t{1}, slash::real_t{0}},
                        .z = {slash::real_t{0}, slash::real_t{0}, slash::real_t{1}},
                        .origin = {slash::real_t{100}, slash::real_t{0}, slash::real_t{0}}});
    CHECK(approx_affine3d(ptree.global(leaf_a, overrides), ref2.global(leaf_a, overrides)));
}

TEST_CASE("persistent_tree3d: quaternion rotation composition, gimbal safety, and large coords") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World w(components);

    const entt::entity parent = w.create("parent").value();
    const entt::entity child = w.create("child").value();
    w.ecs().emplace<world::Transform3D>(
        parent, world::Transform3D{
                    .position = {slash::real_t{10000000}, slash::real_t{0}, slash::real_t{0}},
                    .rotation = {},
                    .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                    .visible = true,
                    .top_level = false,
                    .children = {child}});
    w.ecs().emplace<world::Transform3D>(
        child,
        world::Transform3D{.position = {slash::real_t{1}, slash::real_t{0}, slash::real_t{0}},
                           .rotation = {},
                           .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                           .visible = true,
                           .top_level = false,
                           .children = {}});

    world::PersistentTree3D& ptree = world::persistent_tree3d(w);
    const auto half_pi = static_cast<float>(std::numbers::pi * 0.5);
    const slash::Vec2f cs = slash::cos_sin(half_pi * 0.5F);
    const slash::Quat q_y90{.x = slash::real_t{0},
                            .y = static_cast<slash::real_t>(cs.y),
                            .z = slash::real_t{0},
                            .w = static_cast<slash::real_t>(cs.x)};
    ptree.set_local_rotation_quat(w, parent, q_y90);
    ptree.set_local_rotation_quat(w, child, q_y90);
    ptree.sync(w);

    const slash::Quat gq = ptree.global_rotation(child);
    const double q_norm = std::sqrt((static_cast<double>(gq.x) * static_cast<double>(gq.x)) +
                                    (static_cast<double>(gq.y) * static_cast<double>(gq.y)) +
                                    (static_cast<double>(gq.z) * static_cast<double>(gq.z)) +
                                    (static_cast<double>(gq.w) * static_cast<double>(gq.w)));
    CHECK(q_norm == doctest::Approx(1.0).epsilon(1e-4));
    CHECK(std::abs(static_cast<double>(gq.x)) == doctest::Approx(0.0).epsilon(1e-4));
    CHECK(std::abs(static_cast<double>(gq.y)) == doctest::Approx(1.0).epsilon(1e-4));
    CHECK(std::abs(static_cast<double>(gq.z)) == doctest::Approx(0.0).epsilon(1e-4));
    CHECK(std::abs(static_cast<double>(gq.w)) == doctest::Approx(0.0).epsilon(1e-4));

    const slash::Vec3 gp = ptree.global_position(child);
    CHECK(static_cast<double>(gp.x) == doctest::Approx(10000000.0).epsilon(1e-3));
    CHECK(static_cast<double>(gp.z) == doctest::Approx(-1.0).epsilon(1e-3));

    const slash::Quat q_ident{
        .x = slash::real_t{0}, .y = slash::real_t{0}, .z = slash::real_t{0}, .w = slash::real_t{1}};
    ptree.set_local_rotation_quat(w, parent, q_ident);
    ptree.set_local_rotation_quat(w, child, q_ident);
    ptree.sync(w);
    const slash::Vec3 same_axis_gp = ptree.global_position(child);
    CHECK(static_cast<double>(same_axis_gp.x) == doctest::Approx(10000001.0).epsilon(1e-6));

    const slash::Quat q_x90{.x = static_cast<slash::real_t>(cs.y),
                            .y = slash::real_t{0},
                            .z = slash::real_t{0},
                            .w = static_cast<slash::real_t>(cs.x)};
    const slash::Quat q_xn90{.x = static_cast<slash::real_t>(-cs.y),
                             .y = slash::real_t{0},
                             .z = slash::real_t{0},
                             .w = static_cast<slash::real_t>(cs.x)};
    ptree.set_local_rotation_quat(w, parent, q_x90);
    ptree.set_local_rotation_quat(w, child, q_y90);
    ptree.sync(w);
    const slash::Quat gimbal_gq = ptree.global_rotation(child);
    CHECK(static_cast<double>(gimbal_gq.x) == doctest::Approx(0.5).epsilon(1e-4));
    CHECK(static_cast<double>(gimbal_gq.y) == doctest::Approx(0.5).epsilon(1e-4));
    CHECK(static_cast<double>(gimbal_gq.z) == doctest::Approx(0.5).epsilon(1e-4));
    CHECK(static_cast<double>(gimbal_gq.w) == doctest::Approx(0.5).epsilon(1e-4));

    ptree.set_local_rotation_quat(w, parent, q_xn90);
    ptree.sync(w);
    const slash::Quat neg_gimbal_gq = ptree.global_rotation(child);
    CHECK(static_cast<double>(neg_gimbal_gq.x) == doctest::Approx(-0.5).epsilon(1e-4));
    CHECK(static_cast<double>(neg_gimbal_gq.y) == doctest::Approx(0.5).epsilon(1e-4));
    CHECK(static_cast<double>(neg_gimbal_gq.z) == doctest::Approx(-0.5).epsilon(1e-4));
    CHECK(static_cast<double>(neg_gimbal_gq.w) == doctest::Approx(0.5).epsilon(1e-4));

    const slash::Quat zero_quat{
        .x = slash::real_t{0}, .y = slash::real_t{0}, .z = slash::real_t{0}, .w = slash::real_t{0}};
    ptree.set_local_rotation_quat(w, child, zero_quat);
    ptree.sync(w);
    const slash::Quat from_zero = ptree.local_rotation(child);
    CHECK(static_cast<double>(from_zero.w) == doctest::Approx(1.0));

    const slash::Quat bad_quat{.x = std::numeric_limits<slash::real_t>::quiet_NaN(),
                               .y = slash::real_t{0},
                               .z = slash::real_t{0},
                               .w = slash::real_t{0}};
    ptree.set_local_rotation_quat(w, child, bad_quat);
    ptree.sync(w);
    const slash::Quat safe_q = ptree.local_rotation(child);
    CHECK(static_cast<double>(safe_q.w) == doctest::Approx(1.0));

    w.ecs().get<world::Transform3D>(child).rotation = {slash::real_t{0}, slash::real_t{0.6F},
                                                       slash::real_t{0}};
    ptree.sync(w);
    const slash::Quat expected_euler_q =
        world::quaternion({slash::real_t{0}, slash::real_t{0.6F}, slash::real_t{0}});
    const slash::Quat after_euler_q = ptree.local_rotation(child);
    CHECK(static_cast<double>(after_euler_q.y) ==
          doctest::Approx(static_cast<double>(expected_euler_q.y)).epsilon(1e-4));
    CHECK(static_cast<double>(after_euler_q.w) ==
          doctest::Approx(static_cast<double>(expected_euler_q.w)).epsilon(1e-4));
}

TEST_CASE("persistent_tree2d: parity with Tree2D, draw keys, and dirty-only recomputation") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World w(components);

    const entt::entity a = w.create("a").value();
    const entt::entity b = w.create("b").value();
    const entt::entity c = w.create("c").value();

    w.ecs().emplace<world::Transform2D>(a, world::Transform2D{.position = {10.0F, 20.0F},
                                                              .rotation = 0.5F,
                                                              .scale = {2.0F, 2.0F},
                                                              .skew = 0.0F,
                                                              .top_level = false,
                                                              .children = {b}});
    w.ecs().emplace<world::Transform2D>(b, world::Transform2D{.position = {3.0F, -4.0F},
                                                              .rotation = 0.25F,
                                                              .scale = {1.0F, 1.0F},
                                                              .skew = 0.0F,
                                                              .top_level = false,
                                                              .children = {c}});
    w.ecs().emplace<world::Transform2D>(c, world::Transform2D{.position = {1.0F, 2.0F},
                                                              .rotation = 0.0F,
                                                              .scale = {1.0F, 1.0F},
                                                              .skew = 0.0F,
                                                              .top_level = false,
                                                              .children = {}});

    world::PersistentTree2D& ptree = world::persistent_tree2d(w);
    ptree.sync(w);
    CHECK(ptree.nested());
    CHECK(ptree.topology_rebuilds() == 1U);
    CHECK(ptree.last_recomputed_count() == 3U);

    const world::Tree2D ref(w);
    for (const entt::entity e : {a, b, c}) {
        CHECK(ptree.parent(e) == ref.parent(e));
        CHECK(ptree.transform_parent(e) == ref.transform_parent(e));
        CHECK(ptree.draw_key(e) == ref.draw_key(e));
        CHECK(approx_affine2d(ptree.global_affine(e), ref.global_affine(e)));
    }

    ptree.sync(w);
    CHECK(ptree.last_recomputed_count() == 0U);

    w.ecs().get<world::Transform2D>(c).position.x = 7.0F;
    ptree.sync(w);
    CHECK(ptree.topology_rebuilds() == 1U);
    CHECK(ptree.last_recomputed_count() == 1U);
    CHECK(approx_affine2d(ptree.global_affine(c), world::Tree2D(w).global_affine(c)));

    const entt::entity d = w.create("d").value();
    w.ecs().emplace<world::Transform2D>(d, world::Transform2D{.position = {2.0F, 0.0F},
                                                              .rotation = 0.0F,
                                                              .scale = {1.0F, 1.0F},
                                                              .skew = 0.0F,
                                                              .top_level = false,
                                                              .children = {}});
    w.ecs().get<world::Transform2D>(a).children.push_back(d);
    ptree.sync(w);
    const std::uint64_t rebuilds_before_toggle = ptree.topology_rebuilds();

    w.ecs().get<world::Transform2D>(b).top_level = true;
    ptree.sync(w);
    CHECK(ptree.topology_rebuilds() == rebuilds_before_toggle + 1U);
    const world::Tree2D ref_top(w);
    for (const entt::entity e : {a, b, c, d}) {
        CHECK(ptree.draw_key(e) == ref_top.draw_key(e));
        CHECK(approx_affine2d(ptree.global_affine(e), ref_top.global_affine(e)));
    }

    w.ecs().get<world::Transform2D>(b).top_level = false;
    ptree.sync(w);
    CHECK(ptree.topology_rebuilds() == rebuilds_before_toggle + 2U);
    const world::Tree2D ref_back(w);
    for (const entt::entity e : {a, b, c, d}) {
        CHECK(ptree.draw_key(e) == ref_back.draw_key(e));
        CHECK(approx_affine2d(ptree.global_affine(e), ref_back.global_affine(e)));
    }
}

TEST_CASE("persistent_tree: world lifetime, reset, duplicate children, and Tree3D mutation") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);

    {
        world::World w(components);
        const entt::entity a = w.create("a").value();
        const entt::entity b = w.create("b").value();
        w.ecs().emplace<world::Transform3D>(
            a,
            world::Transform3D{.position = {slash::real_t{1}, slash::real_t{0}, slash::real_t{0}},
                               .rotation = {},
                               .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                               .visible = true,
                               .top_level = false,
                               .children = {b, b}});
        w.ecs().emplace<world::Transform3D>(
            b,
            world::Transform3D{.position = {slash::real_t{2}, slash::real_t{0}, slash::real_t{0}},
                               .rotation = {},
                               .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                               .visible = true,
                               .top_level = false,
                               .children = {}});
        w.ecs().emplace<world::Transform2D>(a, world::Transform2D{.position = {1.0F, 0.0F},
                                                                  .rotation = 0.0F,
                                                                  .scale = {1.0F, 1.0F},
                                                                  .skew = 0.0F,
                                                                  .top_level = false,
                                                                  .children = {b, b}});
        w.ecs().emplace<world::Transform2D>(b, world::Transform2D{.position = {2.0F, 0.0F},
                                                                  .rotation = 0.0F,
                                                                  .scale = {1.0F, 1.0F},
                                                                  .skew = 0.0F,
                                                                  .top_level = false,
                                                                  .children = {}});

        world::PersistentTree3D& t3 = world::persistent_tree3d(w);
        world::PersistentTree2D& t2 = world::persistent_tree2d(w);
        t3.sync(w);
        t2.sync(w);
        CHECK(t3.order().size() == 2U);
        CHECK(t3.last_recomputed_count() == 2U);
        CHECK(t2.last_recomputed_count() == 2U);

        const world::Tree3D live_tree(w);
        CHECK(static_cast<double>(live_tree.global(b).origin.x) == doctest::Approx(3.0));
        w.ecs().get<world::Transform3D>(b).position.x = slash::real_t{10};
        CHECK(static_cast<double>(live_tree.global(b).origin.x) == doctest::Approx(11.0));

        w.reset_state();
        CHECK(t3.node_count() == 0U);
        CHECK(t2.node_count() == 0U);
        t3.sync(w);
        t2.sync(w);
        CHECK(t3.node_count() == 2U);
        CHECK(t2.node_count() == 2U);
    }

    world::World w1(components);
    world::World w2(components);
    const entt::entity e1 = w1.create("e1").value();
    const entt::entity e2 = w2.create("e2").value();
    w1.ecs().emplace<world::Transform3D>(
        e1, world::Transform3D{.position = {slash::real_t{5}, slash::real_t{0}, slash::real_t{0}},
                               .rotation = {},
                               .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                               .visible = true,
                               .top_level = false,
                               .children = {}});
    w2.ecs().emplace<world::Transform3D>(
        e2, world::Transform3D{.position = {slash::real_t{9}, slash::real_t{0}, slash::real_t{0}},
                               .rotation = {},
                               .scale = {slash::real_t{1}, slash::real_t{1}, slash::real_t{1}},
                               .visible = true,
                               .top_level = false,
                               .children = {}});
    world::PersistentTree3D standalone(w1);
    standalone.sync(w1);
    CHECK(static_cast<double>(standalone.global_position(e1).x) == doctest::Approx(5.0));
    standalone.sync(w2);
    CHECK(standalone.node_count() == 1U);
    CHECK(static_cast<double>(standalone.global_position(e2).x) == doctest::Approx(9.0));
}
