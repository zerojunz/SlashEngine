#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/log.hpp"
#include "slash/core/math.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/soft_body.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/physics_debug.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

namespace json = slash::json;
namespace physics3d = slash::physics3d;
namespace world = slash::world;
using slash::Vec3;

namespace {

constexpr double kTick = 1.0 / 60.0;

world::Collider3D box_shape(Vec3 size) {
    world::Collider3D shape;
    shape.size = size;
    return shape;
}

world::Collider3D sphere_shape(float radius) {
    world::Collider3D shape;
    shape.shape = "sphere";
    shape.radius = radius;
    return shape;
}

world::Collider3D capsule_shape(float radius, float height) {
    world::Collider3D shape;
    shape.shape = "capsule";
    shape.radius = radius;
    shape.height = height;
    return shape;
}

struct Physics {
    world::ComponentRegistry components;
    world::World world{components};
    std::vector<world::Event> events;

    explicit Physics(const physics3d::Settings& settings = {}) {
        world::register_builtin_components(components);
        physics3d::install(world, settings);
        world.set_event_listener([this](const world::Event& event) { events.push_back(event); });
    }

    entt::entity add(std::string_view id, Vec3 position) {
        const entt::entity entity = world.create(id).value();
        world.ecs().emplace<world::Transform3D>(entity).position = position;
        return entity;
    }

    template <typename Component>
    Component& get(std::string_view id) {
        return world.ecs().get<Component>(world.find(id));
    }

    Vec3 position(std::string_view id) { return get<world::Transform3D>(id).position; }

    void step(int ticks = 1, const std::function<void()>& before = {}) {
        for (int i = 0; i < ticks; ++i) {
            if (before) {
                before();
            }
            world.step(kTick);
        }
    }

    entt::entity block(std::string_view id, Vec3 low, Vec3 high) {
        const Vec3 size = high - low;
        const entt::entity entity = add(id, low + (size * 0.5F));
        world.ecs().emplace<world::StaticBody3D>(entity);
        world.ecs().emplace<world::Collider3D>(entity, box_shape(size));
        return entity;
    }

    entt::entity floor() { return block("floor", {-10.0F, -1.0F, -10.0F}, {10.0F, 0.0F, 10.0F}); }

    entt::entity crate(std::string_view id, Vec3 position, float size = 1.0F) {
        const entt::entity entity = add(id, position);
        world.ecs().emplace<world::RigidBody3D>(entity);
        world.ecs().emplace<world::Collider3D>(entity, box_shape({size, size, size}));
        return entity;
    }

    entt::entity hero(std::string_view id, Vec3 position) {
        const entt::entity entity = add(id, position);
        world.ecs().emplace<world::CharacterMover3D>(entity);
        world.ecs().emplace<world::Collider3D>(entity, capsule_shape(0.4F, 1.8F));
        return entity;
    }

    void fall(std::string_view id) {
        auto& character = get<world::CharacterMover3D>(id);
        if (!character.on_floor) {
            character.velocity.y -= 9.8F * static_cast<float>(kTick);
        }
    }

    [[nodiscard]] std::vector<std::string> event_list() const {
        std::vector<std::string> out;
        for (const world::Event& event : events) {
            if (!event.kind.starts_with("entity.")) {
                out.push_back(event.kind + " " + event.id + " " +
                              json::write(event.data, json::Style::Compact));
            }
        }
        return out;
    }

    [[nodiscard]] std::vector<std::string> ids(const std::vector<entt::entity>& entities) const {
        std::vector<std::string> out;
        for (const entt::entity entity : entities) {
            out.emplace_back(world.id_of(entity));
        }
        return out;
    }
};

using Ids = std::vector<std::string>;

physics3d::Settings weightless(bool damped = true) {
    physics3d::Settings settings;
    settings.gravity = 0.0F;
    if (!damped) {
        settings.linear_damp = 0.0F;
        settings.angular_damp = 0.0F;
    }
    return settings;
}

float length(Vec3 v) {
    return std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
}

}

TEST_CASE("a rigid body falls and comes to rest on a static floor") {
    Physics physics;
    physics.floor();
    physics.crate("crate", {0.0F, 3.0F, 0.0F});
    physics.step(30);
    CHECK(physics.position("crate").y < 3.0F);
    CHECK(physics.get<world::RigidBody3D>("crate").linear_velocity.y < -1.0F);

    physics.step(240);
    const auto& rigid = physics.get<world::RigidBody3D>("crate");
    CHECK(physics.position("crate").y == doctest::Approx(0.5F).epsilon(0.02));
    CHECK(physics.position("crate").x == doctest::Approx(0.0F));
    CHECK(length(rigid.linear_velocity) < 0.01F);
    CHECK(rigid.sleeping);
}

TEST_CASE("bodies ten thousand kilometers out move as near the origin, in double builds") {
    constexpr bool kDouble = std::is_same_v<slash::real_t, double>;
    using slash::real_t;
    const real_t out_there = kDouble ? static_cast<real_t>(1.0e7) : 0;
    const Vec3 far{out_there, out_there / 40000, -out_there};
    const auto run = [](Vec3 at) {
        Physics physics;
        physics.block("floor", at + Vec3{-10.0F, -1.0F, -10.0F}, at + Vec3{10.0F, 0.0F, 10.0F});
        physics.crate("crate", at + Vec3{0.3F, 3.0F, -0.2F});
        physics.get<world::RigidBody3D>("crate").linear_velocity = {1.0F, 0.0F, 0.5F};
        physics.step(270);
        return physics.position("crate") - at;
    };
    const Vec3 home = run({});
    const Vec3 out = run(far);
    CHECK(home.y == doctest::Approx(0.5).epsilon(0.02));
    CHECK(out.x == doctest::Approx(home.x).epsilon(1e-3));
    CHECK(out.y == doctest::Approx(home.y).epsilon(1e-3));
    CHECK(out.z == doctest::Approx(home.z).epsilon(1e-3));
}

TEST_CASE("physics settings set gravity and damping") {
    physics3d::Settings settings;
    settings.gravity = 2.0F;
    settings.gravity_vector = {1.0F, 0.0F, 0.0F};
    settings.linear_damp = 0.0F;
    Physics physics(settings);
    physics.crate("crate", {});
    physics.step(60);
    CHECK(physics.get<world::RigidBody3D>("crate").linear_velocity.x ==
          doctest::Approx(2.0F).epsilon(0.01));
    CHECK(physics.position("crate").x == doctest::Approx(1.0F).epsilon(0.05));
    CHECK(physics.position("crate").y == doctest::Approx(0.0F));

    const auto gravity = physics3d::gravity(physics.world, physics.world.find("crate"));
    REQUIRE(gravity.has_value());
    CHECK(gravity->gravity == Vec3{2.0F, 0.0F, 0.0F});
    CHECK(gravity->angular_damp == doctest::Approx(0.1F));

    const json::Value schema = physics3d::settings_schema();
    const physics3d::Settings parsed = physics3d::parse_settings(
        json::parse(R"({"gravity": 3, "gravity_vector": [0, 0, -1], "linear_damp": 0.5,
                        "zones_detect_static_bodies": true})")
            .value());
    CHECK(json::validate(json::parse(R"({"gravity": 3, "gravity_vector": [0, 0, -1]})").value(),
                         schema)
              .empty());
    CHECK(parsed.gravity == 3.0F);
    CHECK(parsed.gravity_vector == Vec3{0.0F, 0.0F, -1.0F});
    CHECK(parsed.linear_damp == 0.5F);
    CHECK(parsed.areas_detect_static_bodies);
}

TEST_CASE("physics_3d takes every one of the Jolt settings") {
    const json::Value every = json::parse(R"({
        "velocity_steps": 20, "position_steps": 4, "baumgarte_stabilization_factor": 0.3,
        "speculative_contact_distance": 0.05, "penetration_slop": 0.01,
        "continuous_cd_movement_threshold": 0.5, "continuous_cd_max_penetration": 0.1,
        "body_pair_contact_cache_enabled": false,
        "body_pair_contact_cache_distance_threshold": 0.002,
        "body_pair_contact_cache_angle_threshold": 0.05, "bounce_velocity_threshold": 0.5,
        "allow_sleep": false, "sleep_velocity_threshold": 0.05, "sleep_time_threshold": 1,
        "use_enhanced_internal_edge_removal": false, "soft_body_point_radius": 0.02,
        "recovery_iterations": 8, "recovery_amount": 0.6,
        "motion_use_enhanced_internal_edge_removal": false, "collision_margin_fraction": 0.1,
        "active_edge_threshold": 0.5, "world_boundary_shape_size": 4000,
        "max_linear_velocity": 100, "max_angular_velocity": 20, "max_bodies": 2000,
        "max_body_pairs": 4000, "max_contact_constraints": 3000,
        "temporary_memory_buffer_size": 8})")
                                  .value();
    CHECK(json::validate(every, physics3d::settings_schema()).empty());
    CHECK_FALSE(json::validate(json::parse(R"({"velocity_steps": 1})").value(),
                               physics3d::settings_schema())
                    .empty());
    const physics3d::Settings parsed = physics3d::parse_settings(every);
    CHECK(parsed.velocity_steps == 20);
    CHECK(parsed.baumgarte_stabilization_factor == 0.3F);
    CHECK_FALSE(parsed.allow_sleep);
    CHECK_FALSE(parsed.motion_use_enhanced_internal_edge_removal);
    CHECK(parsed.active_edge_threshold == 0.5F);
    CHECK(parsed.max_contact_constraints == 3000);
    CHECK(parsed.temporary_memory_buffer_size == 8);

    physics3d::Settings slow;
    slow.max_linear_velocity = 2.0F;
    Physics physics(slow);
    physics.crate("crate", {0.0F, 100.0F, 0.0F});
    physics.step(60);
    CHECK(physics.get<world::RigidBody3D>("crate").linear_velocity.y ==
          doctest::Approx(-2.0F).epsilon(0.001));
    slow.max_linear_velocity = 1.0F;
    physics3d::set_settings(physics.world, slow);
    physics.step(30);
    CHECK(physics.get<world::RigidBody3D>("crate").linear_velocity.y ==
          doctest::Approx(-1.0F).epsilon(0.001));
    CHECK(physics.position("crate").y < 99.0F);

    for (const bool sleep : {true, false}) {
        physics3d::Settings settings;
        settings.allow_sleep = sleep;
        Physics resting(settings);
        resting.floor();
        resting.crate("crate", {0.0F, 0.5F, 0.0F});
        resting.step(120);
        CHECK(resting.get<world::RigidBody3D>("crate").sleeping == sleep);
    }
}

TEST_CASE("bodies collide when either one's mask has the other's layer") {
    Physics physics;
    physics.floor();
    physics.crate("ghost", {0.0F, 2.0F, 0.0F});
    physics.get<world::RigidBody3D>("ghost").collision_layer = 2;
    physics.get<world::RigidBody3D>("ghost").collision_mask = 2;
    physics.crate("lander", {3.0F, 2.0F, 0.0F});
    physics.get<world::RigidBody3D>("lander").collision_layer = 2;
    physics.step(120);
    CHECK(physics.position("ghost").y < -2.0F);
    CHECK(physics.position("lander").y == doctest::Approx(0.5F).epsilon(0.02));
}

TEST_CASE("an area reports bodies and areas entering and leaving") {
    Physics physics;
    const entt::entity zone = physics.add("zone", {0.0F, -3.0F, 0.0F});
    physics.world.ecs().emplace<world::Zone3D>(zone);
    physics.world.ecs().emplace<world::Collider3D>(zone, box_shape({4.0F, 2.0F, 4.0F}));
    const entt::entity sensor = physics.add("sensor", {1.5F, -3.0F, 0.0F});
    physics.world.ecs().emplace<world::Zone3D>(sensor);
    physics.world.ecs().emplace<world::Collider3D>(sensor, sphere_shape(0.25F));
    physics.crate("crate", {0.0F, 0.0F, 0.0F}, 0.5F);

    physics.step();
    CHECK(physics.event_list() ==
          Ids{R"(area_entered sensor {"area":"zone"})", R"(area_entered zone {"area":"sensor"})"});
    physics.events.clear();

    std::vector<Ids> inside;
    physics.step(90, [&] {
        inside.push_back(physics.ids(physics3d::contacts(physics.world, zone).bodies));
    });
    CHECK(physics.event_list() ==
          Ids{R"(body_entered zone {"body":"crate"})", R"(body_exited zone {"body":"crate"})"});
    CHECK(std::find(inside.begin(), inside.end(), Ids{"crate"}) != inside.end());
    CHECK(physics.position("crate").y < -5.0F);

    physics.get<world::Transform3D>("crate").position = {0.0F, -3.0F, 0.0F};
    physics.get<world::RigidBody3D>("crate").gravity_scale = 0.0F;
    physics.get<world::RigidBody3D>("crate").linear_velocity = {};
    physics.step();
    CHECK(physics.ids(physics3d::contacts(physics.world, physics.world.find("crate")).areas) ==
          Ids{"zone"});

    physics.events.clear();
    physics.get<world::Zone3D>("sensor").detectable = false;
    physics.step();
    CHECK(physics.event_list() == Ids{R"(area_exited zone {"area":"sensor"})"});

    physics.events.clear();
    physics.block("wall", {-0.2F, -3.2F, -0.2F}, {0.2F, -2.8F, 0.2F});
    physics.step();
    CHECK(physics.event_list().empty());
    physics3d::Settings settings;
    settings.areas_detect_static_bodies = true;
    physics3d::set_settings(physics.world, settings);
    physics.step();
    CHECK(physics.event_list() == Ids{R"(body_entered zone {"body":"wall"})"});
}

TEST_CASE("contact_monitor reports the bodies a rigid body touches") {
    Physics physics;
    physics.floor();
    physics.crate("crate", {0.0F, 1.0F, 0.0F});
    physics.get<world::RigidBody3D>("crate").report_contacts = true;
    physics.step(60);
    CHECK(physics.event_list() == Ids{R"(body_entered crate {"body":"floor"})"});
    CHECK(physics.ids(physics3d::contacts(physics.world, physics.world.find("crate")).bodies) ==
          Ids{"floor"});
    CHECK(physics.ids(physics3d::contacts(physics.world, physics.world.find("floor")).bodies) ==
          Ids{"crate"});

    physics.events.clear();
    physics.get<world::RigidBody3D>("crate").linear_velocity = {0.0F, 8.0F, 0.0F};
    physics.step(5);
    CHECK(physics.event_list() == Ids{R"(body_exited crate {"body":"floor"})"});
}

TEST_CASE("a character lands, walks, stops at walls and stays put on slopes") {
    Physics physics;
    physics.floor();
    physics.block("wall", {3.0F, 0.0F, -10.0F}, {4.0F, 3.0F, 10.0F});
    physics.hero("hero", {0.0F, 2.0F, 0.0F});
    physics.step(60, [&] { physics.fall("hero"); });
    const auto& hero = physics.get<world::CharacterMover3D>("hero");
    REQUIRE(hero.on_floor);
    CHECK(physics.position("hero").y == doctest::Approx(0.9F).epsilon(0.01));
    CHECK(hero.floor_normal.y == doctest::Approx(1.0F));
    CHECK(hero.velocity.y == 0.0F);
    CHECK(physics.ids(physics3d::contacts(physics.world, physics.world.find("hero")).bodies) ==
          Ids{"floor"});

    physics.step(60, [&] {
        physics.fall("hero");
        physics.get<world::CharacterMover3D>("hero").velocity.x = 4.0F;
    });
    CHECK(hero.on_floor);
    CHECK(hero.on_wall);
    CHECK(hero.wall_normal.x == doctest::Approx(-1.0F));
    CHECK(physics.position("hero").x == doctest::Approx(2.6F).epsilon(0.01));
    CHECK(physics.position("hero").y == doctest::Approx(0.9F).epsilon(0.01));

    Physics slope;
    slope.block("ramp", {-5.0F, -0.5F, -5.0F}, {5.0F, 0.5F, 5.0F});
    slope.get<world::Transform3D>("ramp").rotation = {0.0F, 0.0F, 0.5235988F};
    slope.hero("hero", {0.0F, 2.5F, 0.0F});
    const auto pull = [&] {
        slope.get<world::CharacterMover3D>("hero").velocity.y -= 9.8F * static_cast<float>(kTick);
    };
    slope.step(90, pull);
    REQUIRE(slope.get<world::CharacterMover3D>("hero").on_floor);
    const Vec3 rest = slope.position("hero");
    slope.step(60, pull);
    CHECK(slope.position("hero").x == doctest::Approx(rest.x).epsilon(0.001));
    CHECK(slope.position("hero").y == doctest::Approx(rest.y).epsilon(0.001));

    slope.get<world::CharacterMover3D>("hero").floor_stop_on_slope = false;
    slope.step(60, pull);
    CHECK(slope.position("hero").y < rest.y - 0.02F);
}

TEST_CASE("a floating character slides along walls and has no floor") {
    Physics physics(weightless());
    physics.block("wall", {1.0F, -5.0F, -5.0F}, {2.0F, 5.0F, 5.0F});
    const entt::entity diver = physics.add("diver", {0.0F, 0.0F, 0.0F});
    auto& character = physics.world.ecs().emplace<world::CharacterMover3D>(diver);
    character.movement = "floating";
    character.velocity = {2.0F, 0.0F, 2.0F};
    physics.world.ecs().emplace<world::Collider3D>(diver, sphere_shape(0.5F));
    physics.step(60);
    const auto& diver_body = physics.get<world::CharacterMover3D>("diver");
    CHECK_FALSE(diver_body.on_floor);
    CHECK(diver_body.on_wall);
    CHECK(physics.position("diver").x == doctest::Approx(0.5F).epsilon(0.01));
    CHECK(physics.position("diver").z > 1.0F);
}

TEST_CASE("a character rides a moving platform and keeps its velocity when it leaves") {
    Physics physics;
    const entt::entity lift = physics.add("lift", {0.0F, 0.0F, 0.0F});
    physics.world.ecs().emplace<world::MovingBody3D>(lift);
    physics.world.ecs().emplace<world::Collider3D>(lift, box_shape({20.0F, 0.5F, 20.0F}));
    physics.hero("hero", {0.0F, 1.5F, 0.0F});
    physics.step(60, [&] { physics.fall("hero"); });
    REQUIRE(physics.get<world::CharacterMover3D>("hero").on_floor);
    const Vec3 start = physics.position("hero");

    physics.step(30, [&] {
        physics.fall("hero");
        physics.get<world::Transform3D>("lift").position.x += 0.05F;
    });
    const auto& hero = physics.get<world::CharacterMover3D>("hero");
    CHECK(hero.on_floor);
    CHECK(physics.position("hero").x == doctest::Approx(start.x + 1.5F).epsilon(0.02));
    CHECK(hero.platform_velocity.x == doctest::Approx(3.0F).epsilon(0.01));

    physics.get<world::CharacterMover3D>("hero").velocity = {0.0F, 5.0F, 0.0F};
    physics.step(1, [&] { physics.get<world::Transform3D>("lift").position.x += 0.05F; });
    CHECK_FALSE(hero.on_floor);
    CHECK(hero.velocity.x == doctest::Approx(3.0F).epsilon(0.01));
}

TEST_CASE("a character stops at a rigid body, until an impulse pushes it") {
    Physics physics;
    physics.floor();
    physics.crate("crate", {1.5F, 0.5F, 0.0F});
    physics.hero("hero", {0.0F, 0.95F, 0.0F});
    const auto walk = [&] {
        physics.fall("hero");
        physics.get<world::CharacterMover3D>("hero").velocity.x = 2.0F;
    };
    physics.step(60, walk);
    CHECK(physics.position("hero").x == doctest::Approx(0.6F).epsilon(0.01));
    CHECK(physics.get<world::CharacterMover3D>("hero").on_wall);
    CHECK(physics.ids(physics3d::contacts(physics.world, physics.world.find("hero")).bodies) ==
          Ids{"crate", "floor"});

    physics3d::apply_impulse(physics.world, physics.world.find("crate"), {3.0F, 0.0F, 0.0F});
    physics.step(30, walk);
    CHECK(physics.position("crate").x > 1.8F);
    CHECK(physics.position("hero").x > 0.7F);
}

TEST_CASE("every shape kind collides") {
    Physics physics;
    physics.floor();
    world::Collider3D shapes[5];
    shapes[0] = sphere_shape(0.5F);
    shapes[1] = capsule_shape(0.3F, 1.2F);
    shapes[2].shape = "cylinder";
    shapes[2].radius = 0.4F;
    shapes[2].height = 1.0F;
    shapes[3].shape = "convex_polygon";
    shapes[3].points = {
        {-0.5F, 0.0F, -0.5F}, {0.5F, 0.0F, -0.5F}, {0.0F, 0.0F, 0.5F}, {0.0F, 0.8F, 0.0F}};
    shapes[4] = box_shape({1.0F, 0.6F, 1.0F});
    for (int i = 0; i < 5; ++i) {
        const std::string id = "body" + std::to_string(i);
        const entt::entity entity =
            physics.add(id, {(static_cast<float>(i) * 2.0F) - 4.0F, 2.0F, 0.0F});
        auto& rigid = physics.world.ecs().emplace<world::RigidBody3D>(entity);
        rigid.lock_rotation = true;
        physics.world.ecs().emplace<world::Collider3D>(entity, shapes[i]);
    }
    physics.step(180);
    CHECK(physics.position("body0").y == doctest::Approx(0.5F).epsilon(0.02));
    CHECK(physics.position("body1").y == doctest::Approx(0.6F).epsilon(0.02));
    CHECK(physics.position("body2").y == doctest::Approx(0.5F).epsilon(0.02));
    CHECK(physics.position("body3").y == doctest::Approx(0.0F).epsilon(0.02));
    CHECK(physics.position("body4").y == doctest::Approx(0.3F).epsilon(0.02));

    Physics bowl;
    const entt::entity ground = bowl.add("ground", {});
    bowl.world.ecs().emplace<world::StaticBody3D>(ground);
    world::Collider3D mesh;
    mesh.shape = "concave_polygon";
    mesh.faces = {{-4.0F, 2.0F, -4.0F}, {0.0F, 0.0F, -4.0F}, {0.0F, 0.0F, 4.0F},
                  {-4.0F, 2.0F, -4.0F}, {0.0F, 0.0F, 4.0F},  {-4.0F, 2.0F, 4.0F},
                  {0.0F, 0.0F, -4.0F},  {4.0F, 2.0F, -4.0F}, {4.0F, 2.0F, 4.0F},
                  {0.0F, 0.0F, -4.0F},  {4.0F, 2.0F, 4.0F},  {0.0F, 0.0F, 4.0F}};
    bowl.world.ecs().emplace<world::Collider3D>(ground, mesh);
    const entt::entity ball = bowl.add("ball", {2.0F, 3.0F, 0.0F});
    bowl.world.ecs().emplace<world::RigidBody3D>(ball);
    bowl.world.ecs().emplace<world::Collider3D>(ball, sphere_shape(0.25F));
    const entt::entity limit = bowl.add("limit", {0.0F, -20.0F, 0.0F});
    bowl.world.ecs().emplace<world::StaticBody3D>(limit);
    world::Collider3D boundary;
    boundary.shape = "world_boundary";
    bowl.world.ecs().emplace<world::Collider3D>(limit, boundary);
    bowl.crate("stray", {8.0F, 0.0F, 0.0F});
    bowl.step(600);
    CHECK(std::abs(bowl.position("ball").x) < 0.3F);
    CHECK(bowl.position("ball").y > 0.0F);
    CHECK(bowl.position("stray").y == doctest::Approx(-19.5F).epsilon(0.01));

    world::Collider3D bad;
    bad.shape = "convex_polygon";
    bad.points = {{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}};
    const entt::entity broken = bowl.add("broken", {0.0F, 5.0F, 0.0F});
    bowl.world.ecs().emplace<world::RigidBody3D>(broken);
    bowl.world.ecs().emplace<world::Collider3D>(broken, bad);
    bowl.step(10);
    CHECK(bowl.position("broken").y < 5.0F);
}

TEST_CASE("raycast finds the first hit and follows masks, areas and exclusions") {
    Physics physics;
    physics.floor();
    physics.crate("near", {0.0F, 0.5F, 2.0F});
    physics.get<world::RigidBody3D>("near").collision_layer = 2;
    physics.get<world::RigidBody3D>("near").frozen = true;
    const entt::entity zone = physics.add("zone", {0.0F, 0.5F, 4.0F});
    physics.world.ecs().emplace<world::Zone3D>(zone);
    physics.world.ecs().emplace<world::Collider3D>(zone, box_shape({1.0F, 1.0F, 1.0F}));

    const auto hit = physics3d::raycast(physics.world, {0.0F, 0.5F, 10.0F}, {0.0F, 0.5F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(physics.world.id_of(hit->entity) == "near");
    CHECK(hit->point.z == doctest::Approx(2.5F).epsilon(0.001));
    CHECK(hit->normal.z == doctest::Approx(1.0F));
    CHECK(hit->fraction == doctest::Approx(0.75F).epsilon(0.001));

    physics3d::QueryFilter areas;
    areas.collide_with_areas = true;
    const auto area_hit =
        physics3d::raycast(physics.world, {0.0F, 0.5F, 10.0F}, {0.0F, 0.5F, 0.0F}, areas);
    REQUIRE(area_hit.has_value());
    CHECK(physics.world.id_of(area_hit->entity) == "zone");

    physics3d::QueryFilter layer_one;
    layer_one.collision_mask = 1;
    CHECK_FALSE(
        physics3d::raycast(physics.world, {0.0F, 0.5F, 10.0F}, {0.0F, 0.5F, 0.0F}, layer_one));
    const auto down =
        physics3d::raycast(physics.world, {0.0F, 3.0F, 2.0F}, {0.0F, -3.0F, 2.0F}, layer_one);
    REQUIRE(down.has_value());
    CHECK(physics.world.id_of(down->entity) == "floor");
    CHECK(down->normal.y == doctest::Approx(1.0F));

    physics3d::QueryFilter exclude;
    exclude.exclude = {physics.world.find("near"), physics.world.find("floor")};
    CHECK_FALSE(
        physics3d::raycast(physics.world, {0.0F, 3.0F, 2.0F}, {0.0F, -3.0F, 2.0F}, exclude));
    CHECK_FALSE(
        physics3d::raycast(physics.world, {0.0F, 0.5F, 2.0F}, {0.0F, 0.5F, 3.0F}, layer_one));
}

TEST_CASE("overlap_point and overlap_shape find what is there") {
    Physics physics;
    physics.floor();
    physics.crate("a", {0.0F, 0.5F, 0.0F});
    physics.crate("b", {3.0F, 0.5F, 0.0F});
    physics.get<world::RigidBody3D>("a").frozen = true;
    physics.get<world::RigidBody3D>("b").frozen = true;
    CHECK(physics.ids(physics3d::overlap_point(physics.world, {0.1F, 0.4F, 0.1F})) == Ids{"a"});
    CHECK(physics.ids(physics3d::overlap_point(physics.world, {0.0F, -0.5F, 0.0F})) ==
          Ids{"floor"});
    CHECK(physics3d::overlap_point(physics.world, {1.5F, 2.0F, 0.0F}).empty());

    CHECK(physics.ids(physics3d::overlap_shape(physics.world, sphere_shape(1.2F),
                                               {1.5F, 0.5F, 0.0F}, {})) == Ids{"a", "b", "floor"});
    physics3d::QueryFilter only_bodies;
    only_bodies.collision_mask = 1;
    only_bodies.exclude = {physics.world.find("floor")};
    CHECK(physics
              .ids(physics3d::overlap_shape(physics.world, box_shape({1.0F, 0.2F, 0.2F}),
                                            {0.0F, 1.5F, 0.0F}, {}, only_bodies))
              .empty());
    CHECK(physics.ids(physics3d::overlap_shape(physics.world, box_shape({2.0F, 0.2F, 0.2F}),
                                               {0.0F, 1.5F, 0.0F}, {0.0F, 0.0F, 1.5707964F},
                                               only_bodies)) == Ids{"a"});
}

TEST_CASE("impulses, forces, freezing and removing bodies") {
    Physics physics(weightless(false));
    physics.crate("crate", {});
    physics.step();
    physics3d::apply_impulse(physics.world, physics.world.find("crate"), {2.0F, 0.0F, 0.0F});
    physics.step();
    CHECK(physics.get<world::RigidBody3D>("crate").linear_velocity.x ==
          doctest::Approx(2.0F).epsilon(0.001));
    physics3d::apply_torque_impulse(physics.world, physics.world.find("crate"), {0.0F, 0.1F, 0.0F});
    physics.step();
    CHECK(physics.get<world::RigidBody3D>("crate").angular_velocity.y > 0.1F);

    physics.get<world::RigidBody3D>("crate").linear_velocity = {};
    physics.get<world::RigidBody3D>("crate").angular_velocity = {};
    physics.get<world::RigidBody3D>("crate").constant_force = {0.0F, 0.0F, 1.0F};
    physics.step(60);
    CHECK(physics.get<world::RigidBody3D>("crate").linear_velocity.z ==
          doctest::Approx(1.0F).epsilon(0.02));

    physics.get<world::RigidBody3D>("crate").frozen = true;
    const Vec3 frozen = physics.position("crate");
    physics.step(10);
    CHECK(physics.position("crate") == frozen);

    physics.world.ecs().remove<world::RigidBody3D>(physics.world.find("crate"));
    physics.step();
    CHECK_FALSE(physics3d::has_body(physics.world, physics.world.find("crate")));
    CHECK_FALSE(physics3d::gravity(physics.world, physics.world.find("crate")).has_value());
}

TEST_CASE("the same scene simulates the same every time") {
    const auto run = [] {
        Physics physics;
        physics.floor();
        for (int i = 0; i < 12; ++i) {
            const float f = static_cast<float>(i);
            physics.crate("crate" + std::to_string(i),
                          {(f * 0.37F) - 2.0F, 1.0F + (f * 1.1F), (f * 0.21F) - 1.0F}, 0.8F);
        }
        physics.hero("hero", {-4.0F, 1.0F, 0.0F});
        physics.step(240, [&] {
            physics.fall("hero");
            physics.get<world::CharacterMover3D>("hero").velocity.x = 2.0F;
        });
        std::vector<std::uint64_t> bits;
        for (int i = 0; i < 12; ++i) {
            const Vec3 p = physics.position("crate" + std::to_string(i));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(p.x)));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(p.y)));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(p.z)));
        }
        bits.push_back(
            std::bit_cast<std::uint64_t>(static_cast<double>(physics.position("hero").x)));
        return bits;
    };
    CHECK(run() == run());
}

TEST_CASE("a body takes the shapes of child entities with no body of their own") {
    Physics physics;
    physics.floor();
    const entt::entity bell = physics.add("bell", {0.0F, 2.0F, 0.0F});
    auto& rigid = physics.world.ecs().emplace<world::RigidBody3D>(bell);
    rigid.lock_rotation = true;
    for (const float side : {-1.0F, 1.0F}) {
        const std::string id = side < 0.0F ? "left" : "right";
        const entt::entity end = physics.add(id, {side, 0.0F, 0.0F});
        physics.world.ecs().emplace<world::Collider3D>(end, sphere_shape(0.3F));
        physics.world.ecs().get<world::Transform3D>(bell).children.push_back(end);
    }
    physics.step(120);
    CHECK(physics.position("bell").y == doctest::Approx(0.3F).epsilon(0.02));
    CHECK(physics.ids(physics3d::overlap_point(physics.world, {1.0F, 0.3F, 0.0F})) == Ids{"bell"});
    CHECK(physics3d::overlap_point(physics.world, {0.0F, 0.3F, 0.0F}).empty());
}

TEST_CASE("an area's space overrides change gravity and damping, by priority") {
    Physics physics;
    const entt::entity low = physics.add("low", {});
    auto& low_area = physics.world.ecs().emplace<world::Zone3D>(low);
    low_area.gravity_mode = "replace";
    low_area.gravity_direction = {1.0F, 0.0F, 0.0F};
    low_area.gravity = 4.0F;
    physics.world.ecs().emplace<world::Collider3D>(low, box_shape({10.0F, 10.0F, 10.0F}));
    const entt::entity high = physics.add("high", {});
    auto& high_area = physics.world.ecs().emplace<world::Zone3D>(high);
    high_area.priority = 1;
    high_area.gravity_mode = "combine";
    high_area.gravity_direction = {0.0F, 0.0F, 1.0F};
    high_area.gravity = 1.0F;
    high_area.linear_damp_mode = "replace";
    high_area.linear_damp = 2.0F;
    physics.world.ecs().emplace<world::Collider3D>(high, box_shape({10.0F, 10.0F, 10.0F}));
    physics.crate("crate", {});
    physics.step(2);
    const auto gravity = physics3d::gravity(physics.world, physics.world.find("crate"));
    REQUIRE(gravity.has_value());
    CHECK(gravity->gravity == Vec3{4.0F, 0.0F, 0.0F});
    CHECK(gravity->linear_damp == doctest::Approx(2.0F));
    CHECK(gravity->angular_damp == doctest::Approx(0.1F));
    CHECK(physics.ids(gravity->areas) == Ids{"high", "low"});
    physics.step(30);
    CHECK(physics.position("crate").x > 0.1F);
    CHECK(physics.position("crate").y > -0.1F);
    CHECK(physics.position("crate").z == 0.0F);
}

TEST_CASE("constant velocities carry what touches a body without moving it") {
    Physics physics;
    const entt::entity belt = physics.floor();
    physics.world.ecs().get<world::StaticBody3D>(belt).constant_linear_velocity = {1.0F, 0.0F,
                                                                                   0.0F};
    physics.crate("crate", {0.0F, 0.6F, 0.0F});
    physics.hero("hero", {0.0F, 1.0F, 3.0F});
    physics.step(120, [&] { physics.fall("hero"); });
    CHECK(physics.position("floor").x == doctest::Approx(0.0F));
    CHECK(physics.position("crate").x > 1.0F);
    CHECK(physics.get<world::CharacterMover3D>("hero").platform_velocity.x ==
          doctest::Approx(1.0F).epsilon(0.01));
    CHECK(physics.position("hero").x > 1.0F);
}

TEST_CASE("3D physics reports its memory") {
    Physics physics;
    physics.floor();
    physics.crate("crate", {0.0F, 2.0F, 0.0F});
    const entt::entity pin = physics.add("pin", {0.0F, 3.0F, 0.0F});
    physics.world.ecs().emplace<world::PinJoint3D>(pin).body_a = physics.world.find("crate");
    physics.step();
    const auto parts = physics.world.memory();
    const auto found = std::find_if(parts.begin(), parts.end(), [](const world::MemoryPart& part) {
        return part.name == "physics3d";
    });
    REQUIRE(found != parts.end());
    CHECK(found->bytes > 0);
    CHECK(found->counts.at("bodies") == 2);
    CHECK(found->counts.at("active") == 1);
    CHECK(found->counts.at("joints") == 1);
}

namespace {

float angle_between(Vec3 a, Vec3 b) {
    const float d = ((a.x * b.x) + (a.y * b.y) + (a.z * b.z)) / (length(a) * length(b));
    return std::acos(std::clamp(d, -1.0F, 1.0F));
}

float distance(Vec3 a, Vec3 b) {
    return length(a - b);
}

}

TEST_CASE("a pin joint swings a body from the world and holds two bodies together") {
    Physics physics;
    const entt::entity ball = physics.crate("ball", {1.0F, 0.0F, 0.0F}, 0.2F);
    const entt::entity pin = physics.add("pin", {});
    physics.world.ecs().emplace<world::PinJoint3D>(pin).body_a = ball;
    physics.step(30);
    CHECK(physics.position("ball").y < -0.5F);
    CHECK(distance(physics.position("ball"), {}) == doctest::Approx(1.0F).epsilon(0.02));
    physics.step(30);
    CHECK(distance(physics.position("ball"), {}) == doctest::Approx(1.0F).epsilon(0.02));

    Physics weightless_physics(weightless(false));
    const entt::entity a = weightless_physics.crate("a", {-1.0F, 0.0F, 0.0F}, 0.5F);
    const entt::entity b = weightless_physics.crate("b", {1.0F, 0.0F, 0.0F}, 0.5F);
    auto& joint = weightless_physics.world.ecs().emplace<world::PinJoint3D>(
        weightless_physics.add("joint", {}));
    joint.body_a = a;
    joint.body_b = b;
    weightless_physics.step();
    physics3d::apply_impulse(weightless_physics.world, a, {1.0F, 0.0F, 0.0F});
    weightless_physics.step(60);
    CHECK(weightless_physics.position("b").x > 1.3F);
    CHECK(distance(weightless_physics.position("a"), weightless_physics.position("b")) ==
          doctest::Approx(2.0F).epsilon(0.02));
}

TEST_CASE("a hinge turns about its z axis within its limits, and its motor drives it") {
    const auto door = [](Physics& physics) {
        const entt::entity slab = physics.add("door", {0.5F, 0.0F, 0.0F});
        physics.world.ecs().emplace<world::RigidBody3D>(slab);
        physics.world.ecs().emplace<world::Collider3D>(slab, box_shape({1.0F, 2.0F, 0.1F}));
        const entt::entity hinge = physics.add("hinge", {});
        physics.get<world::Transform3D>("hinge").rotation.x = -std::numbers::pi_v<float> / 2.0F;
        auto& joint = physics.world.ecs().emplace<world::HingeJoint3D>(hinge);
        joint.body_a = slab;
        return &joint;
    };
    {
        Physics physics(weightless(false));
        door(physics);
        physics.step();
        physics3d::apply_impulse(physics.world, physics.world.find("door"), {0.0F, 0.0F, 1.0F},
                                 {0.5F, 0.0F, 0.0F});
        physics.step(30);
        const Vec3 p = physics.position("door");
        CHECK(p.z > 0.2F);
        CHECK(p.y == doctest::Approx(0.0F).epsilon(0.01));
        CHECK(length({p.x, 0.0F, p.z}) == doctest::Approx(0.5F).epsilon(0.02));
        const Vec3 spin = physics.get<world::RigidBody3D>("door").angular_velocity;
        CHECK(std::abs(spin.x) < 0.01F);
        CHECK(std::abs(spin.z) < 0.01F);
    }
    {
        Physics physics(weightless(false));
        world::HingeJoint3D* joint = door(physics);
        joint->angular_limit_enabled = true;
        joint->angular_limit_lower = -0.5F;
        joint->angular_limit_upper = 0.5F;
        physics.step();
        physics3d::apply_impulse(physics.world, physics.world.find("door"), {0.0F, 0.0F, 3.0F},
                                 {0.5F, 0.0F, 0.0F});
        physics.step(60);
        const Vec3 p = physics.position("door");
        CHECK(angle_between({p.x, 0.0F, p.z}, {1.0F, 0.0F, 0.0F}) < 0.55F);
    }
    {
        Physics physics(weightless(false));
        world::HingeJoint3D* joint = door(physics);
        joint->motor_enabled = true;
        joint->motor_target_velocity = 2.0F;
        joint->motor_max_impulse = 10.0F;
        physics.step(30);
        CHECK(std::abs(physics.get<world::RigidBody3D>("door").angular_velocity.y) ==
              doctest::Approx(2.0F).epsilon(0.02));
    }
}

TEST_CASE("a slider moves a body along its x axis within its limits and keeps it from turning") {
    Physics physics(weightless(false));
    const entt::entity crate = physics.crate("crate", {});
    auto& joint = physics.world.ecs().emplace<world::SlideJoint3D>(physics.add("slider", {}));
    joint.body_a = crate;
    physics.step();
    physics3d::apply_impulse(physics.world, crate, {0.5F, 0.5F, 0.5F}, {0.0F, 0.5F, 0.0F});
    physics.step(30);
    const Vec3 p = physics.position("crate");
    CHECK(p.x > 0.2F);
    CHECK(std::abs(p.y) < 0.01F);
    CHECK(std::abs(p.z) < 0.01F);
    CHECK(length(physics.get<world::RigidBody3D>("crate").angular_velocity) < 0.01F);
    physics.step(120);
    CHECK(physics.position("crate").x == doctest::Approx(1.0F).epsilon(0.03));
}

TEST_CASE("a cone twist joint keeps a hanging body's swing within its span") {
    Physics physics;
    const entt::entity weight = physics.crate("weight", {0.0F, -1.0F, 0.0F}, 0.2F);
    const entt::entity cone = physics.add("cone", {});
    physics.get<world::Transform3D>("cone").rotation.z = -std::numbers::pi_v<float> / 2.0F;
    auto& joint = physics.world.ecs().emplace<world::ConeJoint3D>(cone);
    joint.body_a = weight;
    joint.swing_span = 0.3F;
    physics.step();
    physics3d::apply_impulse(physics.world, weight, {1.5F, 0.0F, 0.0F});
    float widest = 0.0F;
    physics.step(60, [&] {
        widest = std::max(widest, angle_between(physics.position("weight"), {0.0F, -1.0F, 0.0F}));
    });
    CHECK(widest > 0.2F);
    CHECK(widest < 0.4F);
    CHECK(distance(physics.position("weight"), {}) == doctest::Approx(1.0F).epsilon(0.02));
}

TEST_CASE("a 6DOF joint locks its axes, frees the ones without limits and drives them") {
    {
        Physics physics(weightless(false));
        const entt::entity a = physics.crate("a", {0.0F, 0.0F, 0.0F}, 0.5F);
        const entt::entity b = physics.crate("b", {1.0F, 0.0F, 0.0F}, 0.5F);
        auto& joint = physics.world.ecs().emplace<world::SixAxisJoint3D>(physics.add("weld", {}));
        joint.body_a = a;
        joint.body_b = b;
        physics.step();
        physics3d::apply_impulse(physics.world, a, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.25F});
        physics.step(60);
        const Vec3 offset = physics.position("b") - physics.position("a");
        CHECK(physics.position("a").y > 0.3F);
        CHECK(length(offset) == doctest::Approx(1.0F).epsilon(0.02));
        CHECK(
            physics.get<world::RigidBody3D>("a").angular_velocity.x ==
            doctest::Approx(physics.get<world::RigidBody3D>("b").angular_velocity.x).epsilon(0.02));
    }
    {
        Physics physics;
        const entt::entity crate = physics.crate("crate", {});
        auto& joint = physics.world.ecs().emplace<world::SixAxisJoint3D>(physics.add("rail", {}));
        joint.body_a = crate;
        joint.linear_y.limit_enabled = false;
        physics.step(30,
                     [&] { physics.get<world::RigidBody3D>("crate").linear_velocity.x += 0.1F; });
        CHECK(physics.position("crate").y < -0.5F);
        CHECK(std::abs(physics.position("crate").x) < 0.01F);
    }
    {
        Physics physics(weightless(false));
        const entt::entity crate = physics.crate("crate", {});
        auto& joint = physics.world.ecs().emplace<world::SixAxisJoint3D>(physics.add("drive", {}));
        joint.body_a = crate;
        joint.linear_x.limit_enabled = false;
        joint.linear_x.motor_enabled = true;
        joint.linear_x.motor_target_velocity = 1.5F;
        joint.linear_x.motor_force_limit = 100.0F;
        physics.step(30);
        CHECK(std::abs(physics.get<world::RigidBody3D>("crate").linear_velocity.x) ==
              doctest::Approx(1.5F).epsilon(0.02));
    }
}

TEST_CASE("jointed bodies pass through each other unless the joint lets them collide") {
    const auto run = [](bool exclude) {
        Physics physics(weightless(false));
        const entt::entity a = physics.crate("a", {0.0F, 0.0F, 0.0F});
        const entt::entity b = physics.crate("b", {0.5F, 0.0F, 0.0F});
        auto& joint = physics.world.ecs().emplace<world::SixAxisJoint3D>(physics.add("joint", {}));
        joint.body_a = a;
        joint.body_b = b;
        joint.exclude_nodes_from_collision = exclude;
        joint.linear_x.limit_enabled = false;
        joint.linear_y.limit_enabled = false;
        joint.linear_z.limit_enabled = false;
        physics.step(60);
        return distance(physics.position("a"), physics.position("b"));
    };
    CHECK(run(true) == doctest::Approx(0.5F).epsilon(0.01));
    CHECK(run(false) > 0.95F);
}

TEST_CASE("a joint is made again when its transform or bodies change, and goes with them") {
    Physics physics;
    const entt::entity first = physics.crate("first", {0.0F, 5.0F, 0.0F}, 0.5F);
    const entt::entity second = physics.crate("second", {3.0F, 5.0F, 0.0F}, 0.5F);
    const entt::entity pin = physics.add("pin", {0.0F, 5.0F, 0.0F});
    physics.world.ecs().emplace<world::PinJoint3D>(pin).body_a = first;
    physics.step(30);
    CHECK(physics.position("first").y == doctest::Approx(5.0F).epsilon(0.01));
    CHECK(physics.position("second").y < 4.5F);

    const float held = physics.position("second").y;
    physics.get<world::Transform3D>("pin").position = physics.position("second");
    physics.get<world::PinJoint3D>("pin").body_a = second;
    physics.step(30);
    CHECK(physics.position("second").y == doctest::Approx(held).epsilon(0.01));
    CHECK(physics.position("first").y < 4.5F);

    physics.world.ecs().remove<world::PinJoint3D>(pin);
    physics.step(30);
    CHECK(physics.position("second").y < held - 0.5F);
}

namespace {

struct Car {
    Physics physics;

    Car() {
        physics.block("ground", {-200.0F, -1.0F, -200.0F}, {200.0F, 0.0F, 200.0F});
        const entt::entity car = physics.add("car", {0.0F, 1.0F, 0.0F});
        physics.world.ecs().emplace<world::RigidBody3D>(car).mass = 40.0F;
        physics.world.ecs().emplace<world::WheeledBody3D>(car);
        physics.world.ecs().emplace<world::Collider3D>(car, box_shape({2.0F, 0.5F, 4.0F}));
        for (const auto& [id, x, z] :
             {std::tuple{"front_left", 1.0F, 1.5F}, std::tuple{"front_right", -1.0F, 1.5F},
              std::tuple{"rear_left", 1.0F, -1.5F}, std::tuple{"rear_right", -1.0F, -1.5F}}) {
            const entt::entity wheel = physics.add(id, {x, -0.3F, z});
            auto& component = physics.world.ecs().emplace<world::Wheel3D>(wheel);
            component.use_as_steering = z > 0.0F;
            component.use_as_traction = z < 0.0F;
            component.wheel_radius = 0.4F;
            component.wheel_rest_length = 0.3F;
            component.suspension_travel = 0.3F;
            component.suspension_stiffness = 30.0F;
            physics.get<world::Transform3D>("car").children.push_back(wheel);
        }
    }

    world::WheeledBody3D& controls() { return physics.get<world::WheeledBody3D>("car"); }
    world::Wheel3D& wheel(std::string_view id) { return physics.get<world::Wheel3D>(id); }
    Vec3 velocity() { return physics.get<world::RigidBody3D>("car").linear_velocity; }
};

}

TEST_CASE("a vehicle settles on its suspension, drives, steers and brakes") {
    Car car;
    car.physics.step(120);
    for (const std::string_view id : {"front_left", "front_right", "rear_left", "rear_right"}) {
        const world::Wheel3D& wheel = car.wheel(id);
        CHECK(wheel.in_contact);
        CHECK(car.physics.world.id_of(wheel.contact_body) == "ground");
        CHECK(wheel.contact_normal.y == doctest::Approx(1.0F));
        CHECK(wheel.suspension_length > 0.0F);
        CHECK(wheel.suspension_length < 0.3F);
        CHECK(wheel.skid_info == doctest::Approx(1.0F));
        CHECK(car.physics.position(id).y ==
              doctest::Approx(-0.3F - wheel.suspension_length).epsilon(0.001));
    }
    const float resting = car.physics.position("car").y;
    CHECK(resting > 0.85F);
    CHECK(resting < 0.95F);
    CHECK(length(car.velocity()) < 0.05F);

    car.controls().engine_force = 50.0F;
    car.physics.step(120);
    CHECK(car.wheel("rear_left").engine_force == 50.0F);
    CHECK(car.wheel("front_left").engine_force == 0.0F);
    CHECK(car.physics.position("car").z > 2.0F);
    CHECK(car.velocity().z > 2.0F);
    CHECK(std::abs(car.physics.position("car").x) < 0.05F);
    CHECK(car.wheel("rear_left").rpm > 10.0F);
    CHECK(car.wheel("front_left").rotation > 1.0F);

    car.controls().steering = 0.3F;
    car.physics.step(60);
    CHECK(car.wheel("front_left").steering == doctest::Approx(0.3F));
    CHECK(car.wheel("rear_left").steering == 0.0F);
    CHECK(car.physics.position("car").x > 0.3F);
    CHECK(car.physics.get<world::Transform3D>("car").rotation.y > 0.1F);
    const Vec3 axle = world::affine(car.physics.get<world::Transform3D>("front_left")).x;
    CHECK(axle.x == doctest::Approx(std::cos(0.3F)).epsilon(0.001));
    CHECK(axle.y == doctest::Approx(0.0F).epsilon(0.001));
    CHECK(axle.z == doctest::Approx(-std::sin(0.3F)).epsilon(0.001));

    car.controls().engine_force = 0.0F;
    car.controls().steering = 0.0F;
    car.controls().brake = 2.0F;
    car.physics.step(120);
    CHECK(car.wheel("rear_right").brake == 2.0F);
    CHECK(length(car.velocity()) < 0.1F);
    CHECK(car.physics.position("car").y > 0.85F);
    CHECK(car.physics.position("car").y < 0.95F);
}

TEST_CASE("a vehicle asleep wakes when it is given throttle, and drives the same every time") {
    const auto run = [] {
        Car car;
        car.physics.step(240);
        car.controls().engine_force = 50.0F;
        car.controls().steering = -0.2F;
        car.physics.step(90);
        CHECK(car.velocity().z > 1.0F);
        CHECK(car.physics.position("car").x < -0.1F);
        std::vector<std::uint32_t> bits;
        for (const std::string_view id : {"car", "front_left", "rear_right"}) {
            const world::Transform3D& transform = car.physics.get<world::Transform3D>(id);
            for (const float f : {transform.position.x, transform.position.y, transform.position.z,
                                  transform.rotation.x, transform.rotation.y}) {
                bits.push_back(std::bit_cast<std::uint32_t>(f));
            }
        }
        return bits;
    };
    CHECK(run() == run());
}

TEST_CASE("a wheel moved by hand is mounted where it was put") {
    Car car;
    car.physics.step(60);
    car.physics.get<world::Transform3D>("front_left").position.y += 1.0F;
    car.physics.step(2);
    CHECK_FALSE(car.wheel("front_left").in_contact);
    CHECK(car.wheel("front_left").suspension_length == doctest::Approx(0.3F));
    CHECK(car.wheel("rear_left").in_contact);
}

TEST_CASE("a model's collision makes a static body, or is the shape of the body that draws it") {
    const std::map<std::string, std::string, std::less<>> files{{"floor.obj", R"(o Floor-colonly
v -2 0 -2
v 2 0 -2
v 2 0 2
v -2 0 2
f 1 4 3
f 1 3 2
)"},
                                                                {"crate.obj", R"(o Crate-convcolonly
v -0.5 -0.5 -0.5
v 0.5 -0.5 -0.5
v 0.5 0.5 -0.5
v -0.5 0.5 -0.5
v -0.5 -0.5 0.5
v 0.5 -0.5 0.5
v 0.5 0.5 0.5
v -0.5 0.5 0.5
f 1 3 2
f 1 4 3
f 5 6 7
f 5 7 8
f 1 2 6
f 1 6 5
f 4 8 7
f 4 7 3
f 1 5 8
f 1 8 4
f 2 3 7
f 2 7 6
)"}};
    Physics physics;
    physics.world.set_file_reader([&files](std::string_view path) -> slash::Result<std::string> {
        const auto found = files.find(path);
        if (found == files.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no such file");
        }
        return found->second;
    });
    physics.world.ecs().emplace<world::Model3D>(physics.add("floor", {})).mesh = "floor.obj";
    const entt::entity ball = physics.add("ball", {0.0F, 2.0F, 0.0F});
    physics.world.ecs().emplace<world::RigidBody3D>(ball);
    physics.world.ecs().emplace<world::Collider3D>(ball, sphere_shape(0.25F));
    const entt::entity crate = physics.add("crate", {1.25F, 3.0F, 0.0F});
    physics.world.ecs().emplace<world::RigidBody3D>(crate);
    physics.world.ecs().emplace<world::Model3D>(crate).mesh = "crate.obj";
    physics.step(180);
    CHECK(physics.position("ball").y == doctest::Approx(0.25F).epsilon(0.02));
    CHECK(physics.position("crate").y == doctest::Approx(0.5F).epsilon(0.02));
    const auto hit = physics3d::raycast(physics.world, {-1.0F, 1.0F, 1.0F}, {-1.0F, -1.0F, 1.0F});
    REQUIRE(hit.has_value());
    CHECK(physics.world.id_of(hit->entity) == "floor");
    CHECK(hit->point.y == doctest::Approx(0.0F));

    physics.get<world::Model3D>("floor").mesh = "";
    physics.step(60);
    CHECK(physics.position("ball").y < 0.0F);
}

namespace {

entt::entity cloth(Physics& physics, std::string_view id, Vec3 position, float size = 2.0F,
                   int cells = 8) {
    const entt::entity entity = physics.add(id, position);
    auto& plane = physics.world.ecs().emplace<world::PlaneGeometry>(entity);
    plane.size = {size, size};
    plane.subdivide_width = cells - 1;
    plane.subdivide_depth = cells - 1;
    physics.world.ecs().emplace<world::Model3D>(entity);
    physics.world.ecs().emplace<world::SoftBody3D>(entity);
    return entity;
}

int vertex_near(const slash::scene3d::Primitive& primitive, Vec3 point) {
    const auto mesh = slash::scene3d::make_mesh(primitive);
    REQUIRE(mesh);
    int best = -1;
    float nearest = 0.0F;
    for (std::size_t i = 0; i < mesh.value().vertices.size(); ++i) {
        const auto& [x, y, z] = mesh.value().vertices[i].position;
        const float d = length(Vec3{x, y, z} - point);
        if (best < 0 || d < nearest) {
            best = static_cast<int>(i);
            nearest = d;
        }
    }
    return best;
}

struct Bounds {
    Vec3 low;
    Vec3 high;
};

Bounds bounds_of(const std::vector<Vec3>& points) {
    Bounds out{points.front(), points.front()};
    for (const Vec3 p : points) {
        out.low = {std::min(out.low.x, p.x), std::min(out.low.y, p.y), std::min(out.low.z, p.z)};
        out.high = {std::max(out.high.x, p.x), std::max(out.high.y, p.y),
                    std::max(out.high.z, p.z)};
    }
    return out;
}

physics3d::SoftBodyPoints points_of(Physics& physics, std::string_view id) {
    const auto points = physics3d::soft_body_points(physics.world, physics.world.find(id));
    REQUIRE(points.has_value());
    return *points;
}

}

TEST_CASE("a cloth falls, drapes over a box and comes to rest") {
    Physics physics;
    physics.floor();
    physics.block("table", {-0.5F, 0.0F, -0.5F}, {0.5F, 1.0F, 0.5F});
    cloth(physics, "cloth", {0.0F, 2.0F, 0.0F});
    const physics3d::SoftBodyPoints start = points_of(physics, "cloth");
    CHECK(start.points.size() == 81);
    CHECK(bounds_of(start.points).low.y == doctest::Approx(2.0F));
    CHECK(bounds_of(start.points).high.x == doctest::Approx(1.0F));

    physics.step(600);
    const physics3d::SoftBodyPoints rest = points_of(physics, "cloth");
    const Bounds bounds = bounds_of(rest.points);
    CHECK(bounds.high.y == doctest::Approx(1.0F).epsilon(0.05));
    CHECK(bounds.low.y < 0.8F);
    CHECK(bounds.low.y > -0.05F);
    CHECK(bounds.high.x - bounds.low.x < 1.9F);
    CHECK(rest.sleeping);
    CHECK(physics.position("cloth") == Vec3{0.0F, 2.0F, 0.0F});
}

TEST_CASE("pinned points hold still, and those with an attachment follow it") {
    Physics physics;
    const entt::entity curtain = cloth(physics, "curtain", {0.0F, 2.0F, 0.0F});
    world::PlaneGeometry plane = physics.get<world::PlaneGeometry>("curtain");
    plane.orientation = "z";
    physics.world.ecs().replace<world::PlaneGeometry>(curtain, plane);
    const int left = vertex_near(plane, {-1.0F, 1.0F, 0.0F});
    const int right = vertex_near(plane, {1.0F, 1.0F, 0.0F});
    const entt::entity hook = physics.add("hook", {1.0F, 3.0F, 0.0F});
    auto& soft = physics.get<world::SoftBody3D>("curtain");
    soft.pinned_points = {{.point = left, .attachment = entt::null, .offset = {}},
                          {.point = right, .attachment = hook, .offset = {}}};
    physics.step(120);
    physics3d::SoftBodyPoints points = points_of(physics, "curtain");
    CHECK(points.points[static_cast<std::size_t>(left)] == Vec3{-1.0F, 3.0F, 0.0F});
    CHECK(points.points[static_cast<std::size_t>(right)] == Vec3{1.0F, 3.0F, 0.0F});
    const Bounds hanging = bounds_of(points.points);
    CHECK(hanging.high.y == doctest::Approx(3.0F));
    CHECK(hanging.low.y > 0.5F);
    CHECK(hanging.low.y < 1.1F);

    physics.get<world::Transform3D>("hook").position = {2.0F, 3.0F, 0.5F};
    physics.step(60);
    points = points_of(physics, "curtain");
    const Vec3 moved = points.points[static_cast<std::size_t>(right)];
    CHECK(moved.x == doctest::Approx(2.0F));
    CHECK(moved.z == doctest::Approx(0.5F));
    CHECK(points.points[static_cast<std::size_t>(left)] == Vec3{-1.0F, 3.0F, 0.0F});

    const auto middle = [&] {
        Vec3 sum;
        const std::vector<Vec3> all = points_of(physics, "curtain").points;
        for (const Vec3 p : all) {
            sum = sum + p;
        }
        return sum * (1.0F / static_cast<float>(all.size()));
    };
    const float hung = middle().y;
    soft.pinned_points.clear();
    physics.step(60);
    CHECK(middle().y < hung - 2.0F);
}

TEST_CASE("pressure keeps a soft ball round where one without it flattens") {
    const auto drop = [](float pressure) {
        Physics physics;
        physics.floor();
        const entt::entity ball = physics.add("ball", {0.0F, 1.0F, 0.0F});
        auto& sphere = physics.world.ecs().emplace<world::SphereGeometry>(ball);
        sphere.radial_segments = 16;
        sphere.rings = 8;
        physics.world.ecs().emplace<world::Model3D>(ball);
        auto& soft = physics.world.ecs().emplace<world::SoftBody3D>(ball);
        soft.pressure_coefficient = pressure;
        soft.linear_stiffness = 0.1F;
        physics.step(240);
        return bounds_of(points_of(physics, "ball").points);
    };
    const Bounds flat = drop(0.0F);
    const Bounds round = drop(50.0F);
    CHECK(flat.low.y > -0.05F);
    CHECK(round.low.y > -0.05F);
    CHECK(round.high.y - round.low.y > flat.high.y - flat.low.y + 0.1F);
    CHECK(round.high.y - round.low.y > 0.7F);
}

TEST_CASE("moving a soft body's transform moves its points with it") {
    Physics physics(weightless());
    cloth(physics, "cloth", {0.0F, 2.0F, 0.0F}, 2.0F, 2);
    physics.step();
    const Bounds before = bounds_of(points_of(physics, "cloth").points);
    physics.get<world::Transform3D>("cloth").position = {5.0F, 2.0F, 0.0F};
    physics.step();
    const Bounds after = bounds_of(points_of(physics, "cloth").points);
    CHECK(after.low.x == doctest::Approx(before.low.x + 5.0F));
    CHECK(after.high.x == doctest::Approx(before.high.x + 5.0F));
    CHECK(after.low.y == doctest::Approx(before.low.y));
}

TEST_CASE("a soft body passes through its parent_collision_ignore and by layers") {
    const auto drop = [](bool ignore, std::uint32_t mask) {
        Physics physics;
        physics.floor();
        const entt::entity table = physics.block("table", {-2.0F, 0.0F, -2.0F}, {2.0F, 1.0F, 2.0F});
        cloth(physics, "cloth", {0.0F, 2.0F, 0.0F}, 1.0F, 2);
        auto& soft = physics.get<world::SoftBody3D>("cloth");
        soft.parent_collision_ignore = ignore ? table : entt::null;
        soft.collision_mask = mask;
        physics.get<world::StaticBody3D>("table").collision_mask = mask;
        physics.step(120);
        return bounds_of(points_of(physics, "cloth").points).low.y;
    };
    CHECK(drop(false, 1) == doctest::Approx(1.0F).epsilon(0.02));
    CHECK(drop(true, 1) == doctest::Approx(0.0F).epsilon(0.02));
    CHECK(drop(false, 0) < -1.0F);
}

TEST_CASE("soft bodies simulate the same every time") {
    const auto run = [] {
        Physics physics;
        physics.floor();
        physics.crate("crate", {0.3F, 0.5F, 0.2F});
        cloth(physics, "cloth", {0.0F, 2.0F, 0.0F});
        physics.step(120);
        std::vector<std::uint64_t> bits;
        for (const Vec3 p : points_of(physics, "cloth").points) {
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(p.x)));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(p.y)));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(p.z)));
        }
        const Vec3 crate = physics.position("crate");
        bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(crate.y)));
        return bits;
    };
    CHECK(run() == run());
}

TEST_CASE("soft bodies are made again for a new mesh and dropped with their component") {
    Physics physics;
    const entt::entity entity = cloth(physics, "cloth", {}, 2.0F, 2);
    CHECK(points_of(physics, "cloth").points.size() == 9);
    physics.get<world::PlaneGeometry>("cloth").subdivide_width = 2;
    physics.world.ecs().patch<world::PlaneGeometry>(entity);
    CHECK(points_of(physics, "cloth").points.size() == 12);
    physics.step();
    auto parts = physics.world.memory();
    auto found = std::find_if(parts.begin(), parts.end(), [](const world::MemoryPart& part) {
        return part.name == "physics3d";
    });
    REQUIRE(found != parts.end());
    CHECK(found->counts.at("soft_bodies") == 1);
    physics.world.ecs().remove<world::SoftBody3D>(entity);
    CHECK_FALSE(physics3d::soft_body_points(physics.world, entity).has_value());
    physics.world.ecs().emplace<world::SoftBody3D>(entity);
    physics.world.ecs().get<world::Model3D>(entity).mesh = "crate.glb";
    CHECK_FALSE(physics3d::soft_body_points(physics.world, entity).has_value());
}

TEST_CASE("check_soft_bodies reports what keeps a soft body from being made") {
    Physics physics;
    const entt::entity bare = physics.add("bare", {});
    physics.world.ecs().emplace<world::SoftBody3D>(bare);
    const entt::entity model = cloth(physics, "model", {});
    physics.world.ecs().get<world::Model3D>(model).mesh = "crate.glb";
    cloth(physics, "pinned", {}, 2.0F, 2);
    const entt::entity loose = physics.world.create("loose").value();
    physics.get<world::SoftBody3D>("pinned").pinned_points = {
        {.point = 9, .attachment = entt::null, .offset = {}},
        {.point = 0, .attachment = bare, .offset = {}},
        {.point = 1, .attachment = loose, .offset = {}}};
    std::vector<std::string> found;
    for (const slash::scene3d::Problem& problem :
         slash::scene3d::check_soft_bodies(physics.world)) {
        found.push_back(std::string(physics.world.id_of(problem.entity)) + " " + problem.path +
                        ": " + problem.message);
    }
    std::sort(found.begin(), found.end());
    CHECK(found == std::vector<std::string>{
                       "bare /components/SoftBody3D: a soft body needs a Model3D drawing "
                       "its mesh; it is ignored until it has one",
                       "model /components/Model3D/mesh: a soft body simulates a primitive "
                       "mesh component, not a model file, yet",
                       "pinned /components/SoftBody3D/pinned_points/0/point: point 9 is out of "
                       "bounds: the mesh has 9 vertices",
                       "pinned /components/SoftBody3D/pinned_points/2/attachment: the attachment "
                       "has no Transform3D to follow",
                   });
}

namespace {

struct BodyBits {
    std::string id;
    std::vector<std::uint64_t> values;

    friend bool operator==(const BodyBits&, const BodyBits&) = default;
};

struct DebugContactBits {
    std::uint64_t tick = 0;
    std::string a;
    std::string b;
    std::vector<std::uint64_t> values;

    friend bool operator==(const DebugContactBits&, const DebugContactBits&) = default;
};

void push_vec3_bits(std::vector<std::uint64_t>& out, Vec3 v) {
    out.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(v.x)));
    out.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(v.y)));
    out.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(v.z)));
}

void push_float_bits(std::vector<std::uint64_t>& out, float v) {
    out.push_back(std::bit_cast<std::uint32_t>(v));
}

struct Snapshot {
    int concurrency = 0;
    int broken_bodies = 0;
    int bodies_with_contacts = 0;
    std::vector<BodyBits> bodies;
    std::vector<std::pair<std::string, Ids>> contacts;
    std::vector<std::vector<std::uint64_t>> soft_points;
    std::vector<DebugContactBits> debug_contacts;
    std::vector<std::tuple<std::string, std::string, std::string>> events;
};

Snapshot run_multi_body_scene(slash::jobs::Pool& pool) {
    Physics physics;
    physics.world.set_pool(pool);
    world::record_physics(physics.world, 60);
    physics.floor();
    for (int i = 0; i < 64; ++i) {
        const int col = i % 4;
        const int row = (i / 4) % 4;
        const int layer = i / 16;
        const std::string id = "body" + std::to_string(i);
        const Vec3 pos{
            (static_cast<float>(col) - 1.5F) * 0.95F + (static_cast<float>(layer) * 0.08F),
            1.2F + (static_cast<float>(layer) * 1.15F),
            (static_cast<float>(row) - 1.5F) * 0.95F - (static_cast<float>(layer) * 0.05F),
        };
        const entt::entity entity = physics.add(id, pos);
        auto& rigid = physics.world.ecs().emplace<world::RigidBody3D>(entity);
        rigid.report_contacts = true;
        if (i % 2 == 0) {
            physics.world.ecs().emplace<world::Collider3D>(entity, box_shape({0.8F, 0.8F, 0.8F}));
        } else {
            physics.world.ecs().emplace<world::Collider3D>(entity, sphere_shape(0.45F));
        }
        if (i % 4 == 0) {
            physics.world.ecs().emplace<world::BoxGeometry>(entity).size = {0.8F, 0.8F, 0.8F};
            physics.world.ecs().emplace<world::Model3D>(entity);
            auto& destructible = physics.world.ecs().emplace<world::Destructible3D>(entity);
            destructible.damage_threshold = 2.0F;
        }
    }
    const entt::entity sheet = cloth(physics, "sheet", {0.0F, 0.6F, 0.0F}, 3.0F, 4);
    const auto rest_soft = physics3d::soft_body_points(physics.world, sheet);
    REQUIRE(rest_soft.has_value());
    physics.step(60);

    Snapshot snap;
    snap.concurrency = physics3d::detail::space_job_concurrency(physics.world);
    bool soft_moved = false;
    for (int i = 0; i < 64; ++i) {
        const std::string id = "body" + std::to_string(i);
        const entt::entity entity = physics.world.find(id);
        if (entity == entt::null) {
            ++snap.broken_bodies;
            continue;
        }
        const auto& transform = physics.world.ecs().get<world::Transform3D>(entity);
        const auto& rigid = physics.world.ecs().get<world::RigidBody3D>(entity);
        BodyBits bits{.id = id, .values = {}};
        push_vec3_bits(bits.values, transform.position);
        push_vec3_bits(bits.values, transform.rotation);
        push_vec3_bits(bits.values, rigid.linear_velocity);
        push_vec3_bits(bits.values, rigid.angular_velocity);
        snap.bodies.push_back(std::move(bits));
        Ids touching = physics.ids(physics3d::contacts(physics.world, entity).bodies);
        if (!touching.empty()) {
            ++snap.bodies_with_contacts;
        }
        snap.contacts.emplace_back(id, std::move(touching));
    }
    if (const auto points = physics3d::soft_body_points(physics.world, sheet); points.has_value()) {
        REQUIRE(points->points.size() == rest_soft->points.size());
        for (std::size_t i = 0; i < points->points.size(); ++i) {
            const Vec3 p = points->points[i];
            if (distance(p, rest_soft->points[i]) > 0.01F) {
                soft_moved = true;
            }
            std::vector<std::uint64_t> values;
            push_vec3_bits(values, p);
            snap.soft_points.push_back(std::move(values));
        }
    }
    CHECK(soft_moved);
    if (const world::PhysicsDebug* debug = world::physics_debug(physics.world); debug != nullptr) {
        for (const world::PhysicsDebugStep& step : debug->steps()) {
            for (const world::DebugContact& contact : step.contacts) {
                DebugContactBits bits{
                    .tick = step.tick, .a = contact.a, .b = contact.b, .values = {}};
                push_vec3_bits(bits.values, contact.point);
                push_vec3_bits(bits.values, contact.normal);
                push_float_bits(bits.values, contact.depth);
                push_float_bits(bits.values, contact.speed);
                snap.debug_contacts.push_back(std::move(bits));
            }
        }
    }
    for (const world::Event& event : physics.events) {
        snap.events.emplace_back(event.kind, event.id, json::write(event.data));
    }
    return snap;
}

}

TEST_CASE("multi-threaded physics matches single-threaded simulation bit-for-bit") {
    slash::jobs::Pool st_pool(0);
    slash::jobs::Pool mt_pool(4);
    const Snapshot st = run_multi_body_scene(st_pool);
    const Snapshot mt = run_multi_body_scene(mt_pool);
    CHECK(st.concurrency == 1);
    CHECK(mt.concurrency == 5);
    CHECK(st.broken_bodies > 0);
    CHECK(st.bodies_with_contacts > 0);
    CHECK_FALSE(st.soft_points.empty());
    CHECK_FALSE(st.debug_contacts.empty());
    CHECK_FALSE(st.events.empty());
    CHECK(st.broken_bodies == mt.broken_bodies);
    CHECK(st.bodies_with_contacts == mt.bodies_with_contacts);
    CHECK(st.bodies == mt.bodies);
    CHECK(st.contacts == mt.contacts);
    CHECK(st.soft_points == mt.soft_points);
    CHECK(st.debug_contacts == mt.debug_contacts);
    CHECK(st.events == mt.events);
}

TEST_CASE("physics_3d capacities apply to the Jolt space and memory report") {
    struct WarningCapture {
        std::vector<std::string> lines;
        slash::log::Sink previous = slash::log::sink();
        WarningCapture() {
            slash::log::set_sink([this](slash::log::Level level, std::string_view line) {
                if (level == slash::log::Level::Warn) {
                    lines.emplace_back(line);
                }
            });
        }
        ~WarningCapture() { slash::log::set_sink(previous); }
        WarningCapture(const WarningCapture&) = delete;
        WarningCapture& operator=(const WarningCapture&) = delete;
        WarningCapture(WarningCapture&&) = delete;
        WarningCapture& operator=(WarningCapture&&) = delete;
        [[nodiscard]] bool saw(std::string_view needle) const {
            return std::ranges::any_of(lines, [&](const std::string& line) {
                return line.find(needle) != std::string::npos;
            });
        }
    };
    const auto reported_bytes = [](const world::World& w) -> std::uint64_t {
        for (const world::MemoryPart& part : w.memory()) {
            if (part.name == "physics3d") {
                return part.bytes;
            }
        }
        return 0;
    };

    SUBCASE("max_bodies drops excess bodies with a warning") {
        const WarningCapture warnings;
        physics3d::Settings tiny;
        tiny.max_bodies = 2;
        tiny.max_body_pairs = 8;
        tiny.max_contact_constraints = 8;
        tiny.temporary_memory_buffer_size = 1;
        Physics physics(tiny);
        physics.floor();
        physics.crate("a", {0.0F, 1.0F, 0.0F});
        physics.crate("b", {0.0F, 2.5F, 0.0F});
        physics.step();
        CHECK(warnings.saw("too many 3D physics bodies"));
        const entt::entity floor = physics.world.find("floor");
        const entt::entity a = physics.world.find("a");
        const entt::entity b = physics.world.find("b");
        const int live = static_cast<int>(physics3d::detail::has_jolt_body(physics.world, floor)) +
                         static_cast<int>(physics3d::detail::has_jolt_body(physics.world, a)) +
                         static_cast<int>(physics3d::detail::has_jolt_body(physics.world, b));
        CHECK(live == 2);
        CHECK(physics3d::has_body(physics.world, a));
        CHECK(physics3d::detail::has_jolt_body(physics.world, a));
        CHECK(physics3d::detail::has_jolt_body(physics.world, b));
        CHECK_FALSE(physics3d::detail::has_jolt_body(physics.world, floor));
        CHECK_FALSE(
            physics3d::raycast(physics.world, {5.0F, 1.0F, 5.0F}, {5.0F, -2.0F, 5.0F}).has_value());
    }

    SUBCASE("max_body_pairs and max_contact_constraints scale Jolt memory and step cleanly") {
        const WarningCapture warnings;
        physics3d::Settings small_contacts;
        small_contacts.max_bodies = 64;
        small_contacts.max_body_pairs = 128;
        small_contacts.max_contact_constraints = 128;
        small_contacts.temporary_memory_buffer_size = 1;
        std::uint64_t small_bytes = 0;
        {
            Physics small(small_contacts);
            small.floor();
            small.crate("a", {0.0F, 0.5F, 0.0F});
            small.crate("b", {0.0F, 1.5F, 0.0F});
            small.step(4);
            small_bytes = reported_bytes(small.world);
        }

        physics3d::Settings large_contacts = small_contacts;
        large_contacts.max_body_pairs = 65536;
        large_contacts.max_contact_constraints = 128;
        std::uint64_t pair_bytes = 0;
        {
            Physics large_pairs(large_contacts);
            large_pairs.floor();
            large_pairs.crate("a", {0.0F, 0.5F, 0.0F});
            large_pairs.crate("b", {0.0F, 1.5F, 0.0F});
            large_pairs.step(4);
            pair_bytes = reported_bytes(large_pairs.world);
        }

        large_contacts.max_body_pairs = 128;
        large_contacts.max_contact_constraints = 32768;
        std::uint64_t constraint_bytes = 0;
        {
            Physics large_constraints(large_contacts);
            large_constraints.floor();
            large_constraints.crate("a", {0.0F, 0.5F, 0.0F});
            large_constraints.crate("b", {0.0F, 1.5F, 0.0F});
            large_constraints.step(4);
            constraint_bytes = reported_bytes(large_constraints.world);
        }

        CHECK_FALSE(warnings.saw("too many 3D physics bodies"));
        CHECK_FALSE(warnings.saw("ran out of room for contacts"));
        CHECK(pair_bytes > small_bytes + (1024ULL * 1024ULL));
        CHECK(constraint_bytes > small_bytes + (1024ULL * 1024ULL));
    }

    SUBCASE("temporary_memory_buffer_size scales reported memory") {
        const WarningCapture warnings;
        physics3d::Settings small_temp;
        small_temp.max_bodies = 64;
        small_temp.max_body_pairs = 256;
        small_temp.max_contact_constraints = 256;
        small_temp.temporary_memory_buffer_size = 1;
        std::uint64_t small_bytes = 0;
        {
            Physics small(small_temp);
            small.floor();
            small.crate("crate", {0.0F, 1.0F, 0.0F});
            small.step();
            small_bytes = reported_bytes(small.world);
        }

        physics3d::Settings large_temp = small_temp;
        large_temp.temporary_memory_buffer_size = 8;
        std::uint64_t large_bytes = 0;
        {
            Physics large(large_temp);
            large.floor();
            large.crate("crate", {0.0F, 1.0F, 0.0F});
            large.step();
            large_bytes = reported_bytes(large.world);
        }

        CHECK_FALSE(warnings.saw("too many 3D physics bodies"));
        CHECK_FALSE(warnings.saw("ran out of room for contacts"));
        CHECK(large_bytes > small_bytes + (6ULL * 1024ULL * 1024ULL));
    }
}

TEST_CASE("deterministic build flag matches Jolt determinism configuration") {
#if defined(SLASH_PHYSICS_DETERMINISTIC)
    CHECK(physics3d::deterministic_build() == (SLASH_PHYSICS_DETERMINISTIC != 0));
#else
    CHECK(physics3d::deterministic_build());
#endif
}

TEST_CASE("physics switches pools across steps and tears down cleanly with workers") {
    slash::jobs::Pool st_pool(0);
    slash::jobs::Pool mt_pool(4);
    {
        Physics physics;
        physics.floor();
        physics.crate("crate", {0.0F, 3.0F, 0.0F});
        physics.world.set_pool(st_pool);
        physics.step(5);
        CHECK(physics3d::detail::space_job_concurrency(physics.world) == 1);
        physics.world.set_pool(mt_pool);
        physics.step(5);
        CHECK(physics3d::detail::space_job_concurrency(physics.world) == 5);
        physics.world.set_pool(st_pool);
        physics.step(5);
        CHECK(physics3d::detail::space_job_concurrency(physics.world) == 1);
        physics.world.set_pool(mt_pool);
        physics.step(5);
        CHECK(physics3d::detail::space_job_concurrency(physics.world) == 5);
    }
    for (int run = 0; run < 16; ++run) {
        Physics physics;
        physics.world.set_pool(mt_pool);
        world::record_physics(physics.world, 10);
        physics.floor();
        for (int i = 0; i < 16; ++i) {
            const int col = i % 4;
            const int row = i / 4;
            const entt::entity e = physics.crate(
                "c" + std::to_string(i),
                {static_cast<float>(col) * 0.9F, 1.0F + (static_cast<float>(row) * 1.1F), 0.0F},
                0.8F);
            physics.world.ecs().get<world::RigidBody3D>(e).report_contacts = true;
            if (i % 4 == 0) {
                physics.world.ecs().emplace<world::Destructible3D>(e).damage_threshold = 4.0F;
            }
        }
        physics.step(10);
        CHECK(physics3d::detail::space_job_concurrency(physics.world) == 5);
    }
}

TEST_CASE("1000 consecutive raycasts on 1000 bodies perform only one full sync") {
    Physics physics;
    physics.floor();
    std::vector<entt::entity> boxes;
    boxes.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        const int x = i % 25;
        const int z = i / 25;
        const entt::entity entity =
            physics.add("b" + std::to_string(i),
                        {static_cast<float>(x) * 2.0F, 0.5F, static_cast<float>(z) * 2.0F});
        auto& rigid = physics.world.ecs().emplace<world::RigidBody3D>(entity);
        rigid.frozen = true;
        physics.world.ecs().emplace<world::Collider3D>(entity, box_shape({1.0F, 1.0F, 1.0F}));
        boxes.push_back(entity);
    }

    const auto start = std::chrono::steady_clock::now();
    int hits = 0;
    for (int i = 0; i < 1000; ++i) {
        const int x = i % 25;
        const int z = i / 25;
        const Vec3 origin{static_cast<float>(x) * 2.0F, 5.0F, static_cast<float>(z) * 2.0F};
        const Vec3 target{origin.x, -1.0F, origin.z};
        const auto hit = physics3d::raycast(physics.world, origin, target);
        if (hit.has_value() && hit->entity == boxes[static_cast<std::size_t>(i)] &&
            std::abs(hit->point.y - 1.0F) < 0.01F) {
            ++hits;
        }
    }
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    MESSAGE("1000 bodies x 1000 raycasts: " << ms << " ms");
    CHECK(hits == 1000);
    const physics3d::detail::SyncStats stats = physics3d::detail::sync_stats(physics.world);
    MESSAGE("full_syncs=" << stats.full_syncs << " query_fast_paths=" << stats.query_fast_paths
                          << " transform_updates=" << stats.transform_updates);
    CHECK(stats.full_syncs == 1);
    CHECK(stats.query_fast_paths == 999);
}

TEST_CASE("queries immediately see structural, shape, and in-place transform edits without step") {
    Physics physics;
    const entt::entity floor = physics.floor();
    REQUIRE(physics3d::raycast(physics.world, {0.0F, 5.0F, 0.0F}, {0.0F, -5.0F, 0.0F}).has_value());
    CHECK(physics3d::detail::sync_stats(physics.world).full_syncs == 1);

    const entt::entity crate = physics.crate("crate", {0.0F, 2.0F, 0.0F}, 1.0F);
    auto hit = physics3d::raycast(physics.world, {0.0F, 5.0F, 0.0F}, {0.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == crate);
    CHECK(hit->point.y == doctest::Approx(2.5F).epsilon(0.01));

    physics.world.destroy(crate);
    hit = physics3d::raycast(physics.world, {0.0F, 5.0F, 0.0F}, {0.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == floor);

    const entt::entity box = physics.crate("box", {0.0F, 2.0F, 0.0F}, 1.0F);
    REQUIRE(physics3d::raycast(physics.world, {0.0F, 5.0F, 0.0F}, {0.0F, -5.0F, 0.0F}).has_value());
    physics.world.ecs().patch<world::Collider3D>(
        box, [](world::Collider3D& shape) { shape.size = {1.0F, 2.0F, 1.0F}; });
    hit = physics3d::raycast(physics.world, {0.0F, 5.0F, 0.0F}, {0.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == box);
    CHECK(hit->point.y == doctest::Approx(3.0F).epsilon(0.01));

    physics.world.ecs().get<world::Collider3D>(box).size = {1.0F, 4.0F, 1.0F};
    hit = physics3d::raycast(physics.world, {0.0F, 6.0F, 0.0F}, {0.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == box);
    CHECK(hit->point.y == doctest::Approx(4.0F).epsilon(0.01));

    physics.world.ecs().get<world::Transform3D>(box).position = {5.0F, 2.0F, 0.0F};
    CHECK_FALSE(
        physics3d::raycast(physics.world, {0.0F, 6.0F, 0.0F}, {0.0F, 0.5F, 0.0F}).has_value());
    hit = physics3d::raycast(physics.world, {5.0F, 6.0F, 0.0F}, {5.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == box);
    CHECK(hit->point.y == doctest::Approx(4.0F).epsilon(0.01));

    physics.world.ecs().get<world::Transform3D>(box).rotation = {0.0F, 0.0F,
                                                                 std::numbers::pi_v<float> * 0.5F};
    hit = physics3d::raycast(physics.world, {5.0F, 6.0F, 0.0F}, {5.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == box);
    CHECK(hit->point.y == doctest::Approx(2.5F).epsilon(0.01));

    physics.world.ecs().get<world::Transform3D>(box).scale = {2.0F, 1.0F, 1.0F};
    hit = physics3d::raycast(physics.world, {5.0F, 6.0F, 0.0F}, {5.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == box);
    CHECK(hit->point.y == doctest::Approx(3.0F).epsilon(0.01));

    const entt::entity parent = physics.add("parent", {10.0F, 0.0F, 0.0F});
    const entt::entity child = physics.crate("child", {0.0F, 1.0F, 0.0F}, 1.0F);
    hit = physics3d::raycast(physics.world, {0.0F, 5.0F, 0.0F}, {0.0F, 0.2F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == child);
    CHECK_FALSE(
        physics3d::raycast(physics.world, {10.0F, 5.0F, 0.0F}, {10.0F, 0.2F, 0.0F}).has_value());

    physics.world.ecs().get<world::Transform3D>(parent).children.push_back(child);
    CHECK_FALSE(
        physics3d::raycast(physics.world, {0.0F, 5.0F, 0.0F}, {0.0F, 0.2F, 0.0F}).has_value());
    hit = physics3d::raycast(physics.world, {10.0F, 5.0F, 0.0F}, {10.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == child);

    physics.world.ecs().get<world::Transform3D>(parent).position = {14.0F, 0.0F, 0.0F};
    CHECK_FALSE(
        physics3d::raycast(physics.world, {10.0F, 5.0F, 0.0F}, {10.0F, 0.2F, 0.0F}).has_value());
    hit = physics3d::raycast(physics.world, {14.0F, 5.0F, 0.0F}, {14.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == child);

    const entt::entity other_child = physics.crate("other_child", {-20.0F, 1.0F, 0.0F}, 1.0F);
    REQUIRE(
        physics3d::raycast(physics.world, {-20.0F, 5.0F, 0.0F}, {-20.0F, 0.2F, 0.0F}).has_value());
    physics.world.ecs().get<world::Transform3D>(parent).children[0] = other_child;
    hit = physics3d::raycast(physics.world, {-6.0F, 5.0F, 0.0F}, {-6.0F, 0.2F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == other_child);
    physics.world.destroy(other_child);
    physics.world.ecs().get<world::Transform3D>(parent).children[0] = child;

    const entt::entity grand = physics.add("grand", {2.0F, 0.0F, 0.0F});
    physics.world.ecs().get<world::Transform3D>(grand).children.push_back(parent);
    hit = physics3d::raycast(physics.world, {16.0F, 5.0F, 0.0F}, {16.0F, 0.2F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == child);
    physics.world.ecs().get<world::Transform3D>(grand).position = {6.0F, 0.0F, 0.0F};
    CHECK_FALSE(
        physics3d::raycast(physics.world, {16.0F, 5.0F, 0.0F}, {16.0F, 0.2F, 0.0F}).has_value());
    hit = physics3d::raycast(physics.world, {20.0F, 5.0F, 0.0F}, {20.0F, 0.2F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == child);

    physics.world.ecs().get<world::Transform3D>(child).top_level = true;
    hit = physics3d::raycast(physics.world, {0.0F, 5.0F, 0.0F}, {0.0F, 0.2F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == child);
    physics.world.ecs().get<world::Transform3D>(child).top_level = false;
    hit = physics3d::raycast(physics.world, {20.0F, 5.0F, 0.0F}, {20.0F, 0.2F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == child);

    physics.world.ecs().get<world::RigidBody3D>(child).collision_layer = 2;
    physics3d::QueryFilter layer1;
    layer1.collision_mask = 1;
    CHECK_FALSE(physics3d::raycast(physics.world, {20.0F, 5.0F, 0.0F}, {20.0F, 0.2F, 0.0F}, layer1)
                    .has_value());
    physics3d::QueryFilter layer2;
    layer2.collision_mask = 2;
    hit = physics3d::raycast(physics.world, {20.0F, 5.0F, 0.0F}, {20.0F, 0.2F, 0.0F}, layer2);
    REQUIRE(hit.has_value());
    CHECK(hit->entity == child);
    physics.world.ecs().get<world::RigidBody3D>(child).collision_layer = 1;

    const entt::entity shape_host = physics.add("shape_host", {30.0F, 1.0F, 0.0F});
    physics.world.ecs().emplace<world::StaticBody3D>(shape_host);
    const entt::entity shape_child = physics.add("shape_child", {0.0F, 0.0F, 0.0F});
    physics.world.ecs().emplace<world::Collider3D>(shape_child, box_shape({1.0F, 1.0F, 1.0F}));
    physics.world.ecs().get<world::Transform3D>(shape_host).children.push_back(shape_child);
    hit = physics3d::raycast(physics.world, {30.0F, 5.0F, 0.0F}, {30.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == shape_host);
    CHECK(hit->point.y == doctest::Approx(1.5F).epsilon(0.01));

    physics.world.ecs().get<world::Collider3D>(shape_child).size = {1.0F, 3.0F, 1.0F};
    hit = physics3d::raycast(physics.world, {30.0F, 5.0F, 0.0F}, {30.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == shape_host);
    CHECK(hit->point.y == doctest::Approx(2.5F).epsilon(0.01));

    physics.world.ecs().get<world::Transform3D>(shape_child).position = {2.0F, 0.0F, 0.0F};
    CHECK_FALSE(
        physics3d::raycast(physics.world, {30.0F, 5.0F, 0.0F}, {30.0F, 0.2F, 0.0F}).has_value());
    hit = physics3d::raycast(physics.world, {32.0F, 5.0F, 0.0F}, {32.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == shape_host);
    physics.world.destroy(shape_child);
    physics.world.destroy(shape_host);

    const entt::entity solid = physics.add("solid", {40.0F, 1.0F, 0.0F});
    auto& solid_box = physics.world.ecs().emplace<world::SolidBox3D>(solid);
    solid_box.size = {2.0F, 2.0F, 2.0F};
    solid_box.use_collision = true;
    hit = physics3d::raycast(physics.world, {40.0F, 5.0F, 0.0F}, {40.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == solid);

    physics.world.ecs().get<world::Transform3D>(solid).position = {45.0F, 1.0F, 0.0F};
    CHECK_FALSE(
        physics3d::raycast(physics.world, {40.0F, 5.0F, 0.0F}, {40.0F, 0.2F, 0.0F}).has_value());
    hit = physics3d::raycast(physics.world, {45.0F, 5.0F, 0.0F}, {45.0F, -5.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == solid);

    physics.step(2);
    const std::uint64_t syncs_after_step = physics3d::detail::sync_stats(physics.world).full_syncs;
    const std::uint64_t fast_after_step =
        physics3d::detail::sync_stats(physics.world).query_fast_paths;
    CHECK(physics3d::raycast(physics.world, {45.0F, 5.0F, 0.0F}, {45.0F, -5.0F, 0.0F}).has_value());
    CHECK(physics3d::raycast(physics.world, {20.0F, 5.0F, 0.0F}, {20.0F, 0.2F, 0.0F}).has_value());
    CHECK(physics3d::raycast(physics.world, {5.0F, 6.0F, 0.0F}, {5.0F, -5.0F, 0.0F}).has_value());
    const physics3d::detail::SyncStats after_queries = physics3d::detail::sync_stats(physics.world);
    CHECK(after_queries.full_syncs == syncs_after_step);
    CHECK(after_queries.query_fast_paths == fast_after_step + 3);

    physics.world.destroy(solid);
    CHECK_FALSE(
        physics3d::raycast(physics.world, {45.0F, 5.0F, 0.0F}, {45.0F, -5.0F, 0.0F}).has_value());
    (void)floor;
}

TEST_CASE("queries after step see unmoved descendants of moved parents") {
    SUBCASE("rigid body parent with static and zone children") {
        Physics physics;
        const entt::entity parent = physics.crate("parent", {0.0F, 10.0F, 0.0F}, 0.5F);
        physics.get<world::RigidBody3D>("parent").linear_velocity = {0.0F, -20.0F, 0.0F};
        const entt::entity plate = physics.add("plate", {2.0F, 0.0F, 0.0F});
        physics.world.ecs().emplace<world::StaticBody3D>(plate);
        physics.world.ecs().emplace<world::Collider3D>(plate, box_shape({1.0F, 1.0F, 1.0F}));
        const entt::entity zone = physics.add("zone", {-2.0F, 0.0F, 0.0F});
        physics.world.ecs().emplace<world::Zone3D>(zone);
        physics.world.ecs().emplace<world::Collider3D>(zone, box_shape({1.5F, 1.5F, 1.5F}));
        physics.world.ecs().get<world::Transform3D>(parent).children = {plate, zone};

        physics.step(10);
        const Vec3 parent_pos = physics.position("parent");
        REQUIRE(parent_pos.y < 7.0F);
        const Vec3 plate_pos{parent_pos.x + 2.0F, parent_pos.y, parent_pos.z};
        const Vec3 zone_pos{parent_pos.x - 2.0F, parent_pos.y, parent_pos.z};
        const auto hit = physics3d::raycast(physics.world, {plate_pos.x, plate_pos.y + 3.0F, 0.0F},
                                            {plate_pos.x, plate_pos.y - 3.0F, 0.0F});
        REQUIRE(hit.has_value());
        CHECK(hit->entity == plate);
        CHECK(std::abs(hit->point.y - (plate_pos.y + 0.5F)) < 0.01F);
        physics3d::QueryFilter zone_filter;
        zone_filter.collide_with_bodies = false;
        zone_filter.collide_with_areas = true;
        CHECK(physics.ids(physics3d::overlap_point(physics.world, zone_pos, zone_filter)) ==
              Ids{"zone"});
    }

    SUBCASE("character parent with static child") {
        Physics physics;
        const entt::entity hero = physics.hero("hero", {0.0F, 5.0F, 0.0F});
        const entt::entity shield = physics.add("shield", {2.0F, 0.0F, 0.0F});
        physics.world.ecs().emplace<world::StaticBody3D>(shield);
        physics.world.ecs().emplace<world::Collider3D>(shield, box_shape({1.0F, 1.0F, 1.0F}));
        physics.world.ecs().get<world::Transform3D>(hero).children = {shield};

        physics.step(5, [&] {
            physics.get<world::CharacterMover3D>("hero").velocity = {0.0F, -30.0F, 0.0F};
        });
        const Vec3 hero_pos = physics.position("hero");
        REQUIRE(hero_pos.y < 3.0F);
        const Vec3 shield_pos{hero_pos.x + 2.0F, hero_pos.y, hero_pos.z};
        const auto hit =
            physics3d::raycast(physics.world, {shield_pos.x, shield_pos.y + 3.0F, 0.0F},
                               {shield_pos.x, shield_pos.y - 3.0F, 0.0F});
        REQUIRE(hit.has_value());
        CHECK(hit->entity == shield);
        CHECK(std::abs(hit->point.y - (shield_pos.y + 0.5F)) < 0.01F);
    }
}

TEST_CASE("overlapping areas apply priority override modes and clear reverse index") {
    Physics physics;
    const auto make_zone = [&](std::string_view id, int priority, std::string_view g_mode,
                               Vec3 g_dir, float g_val, std::string_view ld_mode, float ld_val,
                               std::string_view ad_mode, float ad_val) {
        const entt::entity entity = physics.add(id, {0.0F, 0.0F, 0.0F});
        auto& zone = physics.world.ecs().emplace<world::Zone3D>(entity);
        zone.priority = priority;
        zone.gravity_mode = std::string(g_mode);
        zone.gravity_direction = g_dir;
        zone.gravity = g_val;
        zone.linear_damp_mode = std::string(ld_mode);
        zone.linear_damp = ld_val;
        zone.angular_damp_mode = std::string(ad_mode);
        zone.angular_damp = ad_val;
        physics.world.ecs().emplace<world::Collider3D>(entity, box_shape({6.0F, 6.0F, 6.0F}));
        return entity;
    };

    const entt::entity z_low = make_zone("z_low", 1, "replace", {1.0F, 0.0F, 0.0F}, 3.0F, "combine",
                                         5.0F, "replace", 9.0F);
    const entt::entity z_mid = make_zone("z_mid", 2, "combine_replace", {0.0F, 1.0F, 0.0F}, 2.0F,
                                         "replace_combine", 1.0F, "replace", 7.0F);
    const entt::entity z_high = make_zone("z_high", 3, "combine", {0.0F, 0.0F, 1.0F}, 4.0F,
                                          "combine", 0.25F, "combine", 0.25F);
    const entt::entity body = physics.crate("body", {0.0F, 0.0F, 0.0F});

    physics.step();
    auto g = physics3d::gravity(physics.world, body);
    REQUIRE(g.has_value());
    CHECK(physics.ids(g->areas) == Ids{"z_high", "z_mid", "z_low"});
    CHECK(g->gravity == Vec3{0.0F, 2.0F, 4.0F});
    CHECK(g->linear_damp == doctest::Approx(6.1F));
    CHECK(g->angular_damp == doctest::Approx(7.0F));
    CHECK(physics.ids(physics3d::contacts(physics.world, body).areas) ==
          Ids{"z_high", "z_low", "z_mid"});

    physics.world.ecs().get<world::Transform3D>(body).position = {20.0F, 0.0F, 0.0F};
    physics.step();
    g = physics3d::gravity(physics.world, body);
    REQUIRE(g.has_value());
    CHECK(g->areas.empty());
    CHECK(g->gravity == Vec3{0.0F, -9.8F, 0.0F});
    CHECK(physics3d::contacts(physics.world, body).areas.empty());

    physics.world.ecs().get<world::Transform3D>(body).position = {0.0F, 0.0F, 0.0F};
    physics.step();
    CHECK(physics.ids(physics3d::contacts(physics.world, body).areas) ==
          Ids{"z_high", "z_low", "z_mid"});

    physics.world.destroy(z_mid);
    CHECK(physics.ids(physics3d::contacts(physics.world, body).areas) == Ids{"z_high", "z_low"});
    g = physics3d::gravity(physics.world, body);
    REQUIRE(g.has_value());
    CHECK(physics.ids(g->areas) == Ids{"z_high", "z_low"});
    CHECK(g->gravity == Vec3{3.0F, 0.0F, 0.0F});
    CHECK(g->linear_damp == doctest::Approx(5.35F));
    CHECK(g->angular_damp == doctest::Approx(9.0F));

    physics.world.ecs().emplace<world::RigidBody3D>(z_low);
    CHECK(physics.ids(physics3d::contacts(physics.world, body).areas) == Ids{"z_high"});
    (void)z_high;
}

TEST_CASE("in-place Zone3D override edit is immediately visible to gravity without step") {
    Physics physics;
    const entt::entity zone = physics.add("zone", {0.0F, 0.0F, 0.0F});
    physics.world.ecs().emplace<world::Zone3D>(zone);
    physics.world.ecs().emplace<world::Collider3D>(zone, box_shape({4.0F, 4.0F, 4.0F}));
    const entt::entity body = physics.crate("body", {0.0F, 0.0F, 0.0F});

    physics.step();
    auto g = physics3d::gravity(physics.world, body);
    REQUIRE(g.has_value());
    CHECK(g->areas.empty());
    CHECK(g->gravity == Vec3{0.0F, -9.8F, 0.0F});

    auto& zone_comp = physics.world.ecs().get<world::Zone3D>(zone);
    zone_comp.gravity_mode = "replace";
    zone_comp.gravity_direction = {0.0F, 1.0F, 0.0F};
    zone_comp.gravity = 5.0F;
    g = physics3d::gravity(physics.world, body);
    REQUIRE(g.has_value());
    CHECK(physics.ids(g->areas) == Ids{"zone"});
    CHECK(g->gravity == Vec3{0.0F, 5.0F, 0.0F});
}

TEST_CASE("queries immediately see raw Model3D mesh edits and Spline3D or Surface3D patches") {
    const std::map<std::string, std::string, std::less<>> files{{"short.obj", R"(o Short-convcolonly
v -0.5 0 -0.5
v 0.5 0 -0.5
v 0.5 1 -0.5
v -0.5 1 -0.5
v -0.5 0 0.5
v 0.5 0 0.5
v 0.5 1 0.5
v -0.5 1 0.5
f 1 3 2
f 1 4 3
f 5 6 7
f 5 7 8
f 1 2 6
f 1 6 5
f 4 8 7
f 4 7 3
f 1 5 8
f 1 8 4
f 2 3 7
f 2 7 6
)"},
                                                                {"tall.obj", R"(o Tall-convcolonly
v -0.5 0 -0.5
v 0.5 0 -0.5
v 0.5 4 -0.5
v -0.5 4 -0.5
v -0.5 0 0.5
v 0.5 0 0.5
v 0.5 4 0.5
v -0.5 4 0.5
f 1 3 2
f 1 4 3
f 5 6 7
f 5 7 8
f 1 2 6
f 1 6 5
f 4 8 7
f 4 7 3
f 1 5 8
f 1 8 4
f 2 3 7
f 2 7 6
)"}};
    Physics physics;
    physics.world.set_file_reader([&files](std::string_view path) -> slash::Result<std::string> {
        const auto found = files.find(path);
        if (found == files.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no such file");
        }
        return found->second;
    });

    const entt::entity host = physics.add("host", {0.0F, 0.0F, 0.0F});
    physics.world.ecs().emplace<world::StaticBody3D>(host);
    const entt::entity child = physics.add("child", {0.0F, 0.0F, 0.0F});
    physics.world.ecs().emplace<world::Model3D>(child).mesh = "short.obj";
    physics.world.ecs().get<world::Transform3D>(host).children.push_back(child);

    const entt::entity solo = physics.add("solo", {10.0F, 0.0F, 0.0F});
    physics.world.ecs().emplace<world::Model3D>(solo).mesh = "short.obj";

    auto hit = physics3d::raycast(physics.world, {0.0F, 6.0F, 0.0F}, {0.0F, -1.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == host);
    CHECK(hit->point.y == doctest::Approx(1.0F).epsilon(0.02));
    hit = physics3d::raycast(physics.world, {10.0F, 6.0F, 0.0F}, {10.0F, -1.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == solo);
    CHECK(hit->point.y == doctest::Approx(1.0F).epsilon(0.02));

    physics.world.ecs().get<world::Model3D>(child).mesh = "tall.obj";
    hit = physics3d::raycast(physics.world, {0.0F, 6.0F, 0.0F}, {0.0F, -1.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == host);
    CHECK(hit->point.y == doctest::Approx(4.0F).epsilon(0.02));

    physics.world.ecs().get<world::Model3D>(solo).mesh = "tall.obj";
    hit = physics3d::raycast(physics.world, {10.0F, 6.0F, 0.0F}, {10.0F, -1.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == solo);
    CHECK(hit->point.y == doctest::Approx(4.0F).epsilon(0.02));

    const entt::entity spline_entity = physics.add("spline", {20.0F, 0.0F, 0.0F});
    auto& spline = physics.world.ecs().emplace<world::Spline3D>(spline_entity);
    spline.points = {
        world::CurvePoint3D{.position = {0.0F, 0.0F, 0.0F}, .in = {}, .out = {}, .tilt = 0.0F},
        world::CurvePoint3D{.position = {0.0F, 0.0F, 4.0F}, .in = {}, .out = {}, .tilt = 0.0F}};
    const entt::entity rail = physics.add("rail", {20.0F, 0.0F, 0.0F});
    auto& extrusion = physics.world.ecs().emplace<world::SolidExtrusion3D>(rail);
    extrusion.mode = "path";
    extrusion.path = spline_entity;
    extrusion.path_local = true;
    extrusion.polygon = {{-0.5F, -0.5F}, {0.5F, -0.5F}, {0.5F, 0.5F}, {-0.5F, 0.5F}};
    extrusion.use_collision = true;
    physics.world.ecs().emplace<world::Surface3D>(rail);

    hit = physics3d::raycast(physics.world, {20.0F, 4.0F, 2.0F}, {20.0F, -4.0F, 2.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == rail);
    CHECK_FALSE(
        physics3d::raycast(physics.world, {26.0F, 4.0F, 2.0F}, {26.0F, -4.0F, 2.0F}).has_value());

    physics.world.ecs().patch<world::Spline3D>(spline_entity, [](world::Spline3D& s) {
        s.points = {
            world::CurvePoint3D{.position = {6.0F, 0.0F, 0.0F}, .in = {}, .out = {}, .tilt = 0.0F},
            world::CurvePoint3D{.position = {6.0F, 0.0F, 4.0F}, .in = {}, .out = {}, .tilt = 0.0F}};
    });
    CHECK_FALSE(
        physics3d::raycast(physics.world, {20.0F, 4.0F, 2.0F}, {20.0F, -4.0F, 2.0F}).has_value());
    hit = physics3d::raycast(physics.world, {26.0F, 4.0F, 2.0F}, {26.0F, -4.0F, 2.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == rail);

    const std::uint64_t syncs_before_surface =
        physics3d::detail::sync_stats(physics.world).full_syncs;
    physics.world.ecs().patch<world::Surface3D>(
        rail, [](world::Surface3D& mat) { mat.roughness = 0.25F; });
    CHECK(physics3d::raycast(physics.world, {26.0F, 4.0F, 2.0F}, {26.0F, -4.0F, 2.0F}).has_value());
    CHECK(physics3d::detail::sync_stats(physics.world).full_syncs == syncs_before_surface + 1);
}

TEST_CASE("zone detectable and areas_detect_static_bodies toggle at runtime") {
    Physics physics;
    const entt::entity zone_a = physics.add("zone_a", {0.0F, 0.0F, 0.0F});
    physics.world.ecs().emplace<world::Zone3D>(zone_a);
    physics.world.ecs().emplace<world::Collider3D>(zone_a, box_shape({4.0F, 4.0F, 4.0F}));
    const entt::entity zone_b = physics.add("zone_b", {1.0F, 0.0F, 0.0F});
    physics.world.ecs().emplace<world::Zone3D>(zone_b);
    physics.world.ecs().emplace<world::Collider3D>(zone_b, box_shape({4.0F, 4.0F, 4.0F}));
    physics.block("pillar", {-0.5F, -0.5F, -0.5F}, {0.5F, 0.5F, 0.5F});

    physics.step();
    CHECK(physics.event_list() == Ids{R"(area_entered zone_a {"area":"zone_b"})",
                                      R"(area_entered zone_b {"area":"zone_a"})"});

    physics.events.clear();
    physics.world.ecs().get<world::Zone3D>(zone_b).detectable = false;
    physics.step();
    CHECK(physics.event_list() == Ids{R"(area_exited zone_a {"area":"zone_b"})"});

    physics.events.clear();
    physics3d::Settings settings;
    settings.areas_detect_static_bodies = true;
    physics3d::set_settings(physics.world, settings);
    physics.step();
    CHECK(physics.event_list() == Ids{R"(body_entered zone_a {"body":"pillar"})",
                                      R"(body_entered zone_b {"body":"pillar"})"});

    physics.events.clear();
    settings.areas_detect_static_bodies = false;
    physics3d::set_settings(physics.world, settings);
    physics.step();
    CHECK(physics.event_list() == Ids{R"(body_exited zone_a {"body":"pillar"})",
                                      R"(body_exited zone_b {"body":"pillar"})"});

    physics.events.clear();
    physics.world.ecs().get<world::Zone3D>(zone_b).detectable = true;
    physics.step();
    CHECK(physics.event_list() == Ids{R"(area_entered zone_a {"area":"zone_b"})"});

    physics.events.clear();
    physics.world.ecs().get<world::Zone3D>(zone_a).detectable = false;
    physics.world.ecs().get<world::Zone3D>(zone_b).detectable = false;
    physics.step();
    CHECK(physics.event_list() == Ids{R"(area_exited zone_a {"area":"zone_b"})",
                                      R"(area_exited zone_b {"area":"zone_a"})"});

    physics.events.clear();
    physics.world.ecs().get<world::Zone3D>(zone_a).detectable = true;
    physics.world.ecs().get<world::Zone3D>(zone_b).detectable = true;
    settings.areas_detect_static_bodies = true;
    physics3d::set_settings(physics.world, settings);
    physics.step();
    REQUIRE(physics.event_list() == Ids{R"(body_entered zone_a {"body":"pillar"})",
                                        R"(area_entered zone_a {"area":"zone_b"})",
                                        R"(body_entered zone_b {"body":"pillar"})",
                                        R"(area_entered zone_b {"area":"zone_a"})"});

    physics.events.clear();
    physics.world.ecs().get<world::Zone3D>(zone_a).collision_mask = 0;
    physics.step();
    CHECK(physics.event_list() == Ids{R"(body_exited zone_a {"body":"pillar"})",
                                      R"(area_exited zone_a {"area":"zone_b"})"});
}

TEST_CASE("1000 dynamic bodies with 16 zones match across single and multi-threaded pools") {
    const auto run = [](slash::jobs::Pool& pool) {
        Physics physics;
        physics.world.set_pool(pool);
        physics.floor();
        for (int z = 0; z < 16; ++z) {
            const float x = (static_cast<float>(z % 4) - 1.5F) * 6.0F;
            const float cz = (static_cast<float>(z / 4) - 1.5F) * 6.0F;
            const entt::entity zone = physics.add("zone" + std::to_string(z), {x, 2.0F, cz});
            auto& component = physics.world.ecs().emplace<world::Zone3D>(zone);
            if (z % 2 == 0) {
                component.gravity_mode = "combine";
                component.gravity_direction = {0.0F, 1.0F, 0.0F};
                component.gravity = 1.0F;
            }
            physics.world.ecs().emplace<world::Collider3D>(zone, box_shape({5.0F, 6.0F, 5.0F}));
        }
        std::vector<entt::entity> crates;
        crates.reserve(1000);
        for (int i = 0; i < 1000; ++i) {
            const float x = static_cast<float>((i % 25) - 12) * 0.9F;
            const float cz = static_cast<float>((i / 25) - 20) * 0.9F;
            const float y = 2.0F + static_cast<float>(i % 5) * 0.6F;
            crates.push_back(physics.crate("c" + std::to_string(i), {x, y, cz}, 0.25F));
        }
        const auto start = std::chrono::steady_clock::now();
        physics.step(5);
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count();
        MESSAGE("1000 bodies + 16 zones x 5 steps (threads=" << pool.thread_count() << "): " << ms
                                                             << " ms");
        std::vector<std::uint64_t> bits;
        bits.reserve(1000 * 3);
        int in_zones = 0;
        int overridden = 0;
        for (const entt::entity crate : crates) {
            const Vec3 pos = physics.world.ecs().get<world::Transform3D>(crate).position;
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(pos.x)));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(pos.y)));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(pos.z)));
            const auto areas = physics.ids(physics3d::contacts(physics.world, crate).areas);
            bits.push_back(static_cast<std::uint64_t>(areas.size()));
            for (const std::string& id : areas) {
                for (const char ch : id) {
                    bits.push_back(static_cast<std::uint64_t>(static_cast<unsigned char>(ch)));
                }
            }
            if (!areas.empty()) {
                ++in_zones;
            }
            if (const auto g = physics3d::gravity(physics.world, crate); g.has_value()) {
                bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(g->gravity.y)));
                if (g->gravity.y > -9.7F) {
                    ++overridden;
                }
            }
        }
        CHECK(in_zones > 0);
        CHECK(overridden > 0);
        return bits;
    };
    slash::jobs::Pool st(0);
    slash::jobs::Pool mt(4);
    CHECK(run(st) == run(mt));
}
