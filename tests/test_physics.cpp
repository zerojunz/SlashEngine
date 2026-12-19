#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json = slash::json;
namespace physics2d = slash::physics2d;
namespace world = slash::world;
using slash::Vec2;

namespace {

constexpr double kTick = 1.0 / 60.0;

world::Collider2D rectangle(Vec2 size) {
    world::Collider2D shape;
    shape.size = size;
    return shape;
}

world::Collider2D circle(float radius) {
    world::Collider2D shape;
    shape.shape = "circle";
    shape.radius = radius;
    return shape;
}

struct Physics {
    world::ComponentRegistry components;
    world::World world{components};
    std::vector<world::Event> events;

    explicit Physics(const physics2d::Settings& settings = {}) {
        world::register_builtin_components(components);
        physics2d::install(world, settings);
        world.set_event_listener([this](const world::Event& event) { events.push_back(event); });
    }

    entt::entity add(std::string_view id, Vec2 position) {
        const entt::entity entity = world.create(id).value();
        world.ecs().emplace<world::Transform2D>(entity).position = position;
        return entity;
    }

    template <typename Component>
    Component& get(std::string_view id) {
        return world.ecs().get<Component>(world.find(id));
    }

    Vec2 position(std::string_view id) { return get<world::Transform2D>(id).position; }

    void step(int ticks = 1, const std::function<void()>& before = {}) {
        for (int i = 0; i < ticks; ++i) {
            if (before) {
                before();
            }
            world.step(kTick);
        }
    }

    entt::entity box(std::string_view id, Vec2 top_left, Vec2 bottom_right) {
        const Vec2 size = bottom_right - top_left;
        const entt::entity entity = add(id, top_left + (size * 0.5F));
        world.ecs().emplace<world::StaticBody2D>(entity);
        world.ecs().emplace<world::Collider2D>(entity, rectangle(size));
        return entity;
    }

    entt::entity crate(std::string_view id, Vec2 position, float size = 20.0F) {
        const entt::entity entity = add(id, position);
        world.ecs().emplace<world::RigidBody2D>(entity);
        world.ecs().emplace<world::Collider2D>(entity, rectangle({size, size}));
        return entity;
    }

    entt::entity hero(std::string_view id, Vec2 position) {
        const entt::entity entity = add(id, position);
        world.ecs().emplace<world::CharacterMover2D>(entity);
        world.ecs().emplace<world::Collider2D>(entity, rectangle({20.0F, 40.0F}));
        return entity;
    }

    void fall(std::string_view id) {
        auto& character = get<world::CharacterMover2D>(id);
        if (!character.on_floor) {
            character.velocity.y += 980.0F * static_cast<float>(kTick);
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

}

TEST_CASE("a rigid body falls and comes to rest on a static floor") {
    Physics physics;
    physics.box("floor", {-200.0F, 200.0F}, {200.0F, 220.0F});
    physics.crate("crate", {0.0F, 0.0F});

    physics.step();
    const auto& rigid = physics.get<world::RigidBody2D>("crate");
    CHECK(rigid.linear_velocity.y > 15.0F);
    CHECK(physics.position("crate").y > 0.0F);

    physics.step(180);
    CHECK(physics.position("crate").y == doctest::Approx(190.0F).epsilon(0.002));
    CHECK(std::abs(physics.position("crate").x) < 0.05F);
    CHECK(std::abs(rigid.linear_velocity.y) < 1.0F);
    CHECK(physics.get<world::RigidBody2D>("crate").sleeping);
}

TEST_CASE("Box2D steps on the job system's threads to the same bits as on one") {
    const auto run = [](int threads) {
        slash::jobs::Pool pool(threads);
        Physics physics;
        physics.world.set_pool(pool);
        physics.box("floor", {-600.0F, 400.0F}, {600.0F, 420.0F});
        std::vector<std::string> ids;
        for (int row = 0; row < 15; ++row) {
            for (int column = 0; column < 20; ++column) {
                ids.push_back("crate" + std::to_string(row) + "_" + std::to_string(column));
                physics.crate(ids.back(), {(static_cast<float>(column) * 22.0F) - 220.0F +
                                               static_cast<float>(row % 3),
                                           380.0F - (static_cast<float>(row) * 22.0F)});
            }
        }
        physics.step(120);
        std::vector<std::uint64_t> bits;
        for (const std::string& id : ids) {
            const auto& transform = physics.get<world::Transform2D>(id);
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(transform.position.x)));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(transform.position.y)));
            bits.push_back(std::bit_cast<std::uint64_t>(static_cast<double>(transform.rotation)));
        }
        return bits;
    };
    const std::vector<std::uint64_t> alone = run(0);
    CHECK(run(1) == alone);
    CHECK(run(3) == alone);
}

TEST_CASE("physics settings set gravity and damping") {
    Physics physics(physics2d::Settings{.gravity = 0.0F, .gravity_vector = {0.0F, 1.0F}});
    physics.crate("crate", {0.0F, 0.0F});
    physics.step(30);
    CHECK(physics.position("crate").y == 0.0F);

    physics2d::set_settings(physics.world, {.gravity = 490.0F, .gravity_vector = {-1.0F, 0.0F}});
    physics.step();
    CHECK(physics.get<world::RigidBody2D>("crate").linear_velocity.x ==
          doctest::Approx(-490.0F / 60.0F).epsilon(0.01));

    const physics2d::Settings parsed = physics2d::parse_settings(
        json::parse(R"({"gravity": 100, "gravity_vector": [1, 0], "linear_damp": 0})").value());
    CHECK(parsed == physics2d::Settings{.gravity = 100.0F,
                                        .gravity_vector = {1.0F, 0.0F},
                                        .linear_damp = 0.0F,
                                        .angular_damp = 1.0F});
    CHECK(
        json::validate(json::parse(R"({"gravity": "down"})").value(), physics2d::settings_schema())
            .size() == 1);
}

TEST_CASE("physics_2d takes Box2D's world settings") {
    const json::Value all = json::parse(R"({"contact_hertz": 60, "contact_damping_ratio": 5,
        "max_contact_push_speed": 300, "max_linear_speed": 100, "bounce_velocity_threshold": 32,
        "hit_event_threshold": 16, "allow_sleep": false, "sleep_velocity_threshold": 2,
        "enable_continuous": false, "enable_warm_starting": false,
        "enable_speculative": false})")
                                .value();
    CHECK(json::validate(all, physics2d::settings_schema()).empty());
    CHECK(json::validate(json::parse(R"({"max_linear_speed": 0})").value(),
                         physics2d::settings_schema())
              .size() == 1);
    const physics2d::Settings parsed = physics2d::parse_settings(all);
    CHECK(parsed.contact_hertz == 60.0F);
    CHECK(parsed.contact_damping_ratio == 5.0F);
    CHECK(parsed.max_contact_push_speed == 300.0F);
    CHECK(parsed.max_linear_speed == 100.0F);
    CHECK(parsed.bounce_velocity_threshold == 32.0F);
    CHECK(parsed.hit_event_threshold == 16.0F);
    CHECK_FALSE(parsed.allow_sleep);
    CHECK(parsed.sleep_velocity_threshold == 2.0F);
    CHECK_FALSE(parsed.enable_continuous);
    CHECK_FALSE(parsed.enable_warm_starting);
    CHECK_FALSE(parsed.enable_speculative);

    Physics physics(physics2d::Settings{.linear_damp = 0.0F, .max_linear_speed = 100.0F});
    physics.crate("crate", {0.0F, 0.0F});
    physics.step(60);
    CHECK(physics.get<world::RigidBody2D>("crate").linear_velocity.y ==
          doctest::Approx(100.0F).epsilon(0.001));
    physics2d::set_settings(physics.world, {.linear_damp = 0.0F, .max_linear_speed = 50.0F});
    physics.step(5);
    CHECK(physics.get<world::RigidBody2D>("crate").linear_velocity.y ==
          doctest::Approx(50.0F).epsilon(0.001));

    const auto rests_asleep = [](bool allow_sleep) {
        Physics resting(physics2d::Settings{.allow_sleep = allow_sleep});
        resting.box("floor", {-200.0F, 200.0F}, {200.0F, 220.0F});
        resting.crate("crate", {0.0F, 170.0F});
        resting.step(180);
        return resting.get<world::RigidBody2D>("crate").sleeping;
    };
    CHECK(rests_asleep(true));
    CHECK_FALSE(rests_asleep(false));
}

TEST_CASE("bodies collide when either one's mask has the other's layer") {
    const auto lands = [](std::uint32_t crate_layer, std::uint32_t crate_mask,
                          std::uint32_t floor_layer, std::uint32_t floor_mask) {
        Physics physics;
        auto& floor = physics.world.ecs().get<world::StaticBody2D>(
            physics.box("floor", {-100.0F, 100.0F}, {100.0F, 120.0F}));
        floor.collision_layer = floor_layer;
        floor.collision_mask = floor_mask;
        auto& crate = physics.world.ecs().get<world::RigidBody2D>(physics.crate("crate", {}));
        crate.collision_layer = crate_layer;
        crate.collision_mask = crate_mask;
        physics.step(90);
        return physics.position("crate").y < 100.0F;
    };
    CHECK(lands(1, 1, 1, 1));
    CHECK(lands(2, 0, 1, 2));
    CHECK(lands(2, 1, 1, 0));
    CHECK_FALSE(lands(2, 0, 1, 0));
    CHECK_FALSE(lands(2, 4, 1, 1));
}

TEST_CASE("a one-way platform holds what lands on it and lets what rises pass") {
    Physics physics;
    const entt::entity platform = physics.box("platform", {-50.0F, 100.0F}, {50.0F, 110.0F});
    physics.get<world::Collider2D>("platform").one_way_collision = true;
    (void)platform;
    physics.crate("crate", {0.0F, 150.0F}, 10.0F);
    physics.get<world::RigidBody2D>("crate").linear_velocity = {0.0F, -600.0F};

    physics.step(10);
    CHECK(physics.position("crate").y < 100.0F);
    physics.step(120);
    CHECK(physics.position("crate").y == doctest::Approx(95.0F).epsilon(0.002));

    physics.get<world::Transform2D>("platform").rotation = std::numbers::pi_v<float>;
    physics.step(60);
    CHECK(physics.position("crate").y > 110.0F);
}

TEST_CASE("an area reports bodies and areas entering and leaving") {
    Physics physics;
    const entt::entity zone = physics.add("zone", {0.0F, 100.0F});
    physics.world.ecs().emplace<world::Zone2D>(zone);
    physics.world.ecs().emplace<world::Collider2D>(zone, rectangle({100.0F, 40.0F}));
    const entt::entity sensor = physics.add("sensor", {40.0F, 100.0F});
    physics.world.ecs().emplace<world::Zone2D>(sensor);
    physics.world.ecs().emplace<world::Collider2D>(sensor, circle(5.0F));
    physics.crate("crate", {0.0F, 0.0F}, 10.0F);

    physics.step();
    CHECK(physics.event_list() ==
          Ids{R"(area_entered sensor {"area":"zone"})", R"(area_entered zone {"area":"sensor"})"});
    physics.events.clear();

    std::vector<std::vector<std::string>> inside;
    physics.step(60, [&] {
        inside.push_back(physics.ids(physics2d::contacts(physics.world, zone).bodies));
    });
    CHECK(physics.event_list() ==
          Ids{R"(body_entered zone {"body":"crate"})", R"(body_exited zone {"body":"crate"})"});
    CHECK(std::find(inside.begin(), inside.end(), Ids{"crate"}) != inside.end());
    CHECK(physics.position("crate").y > 200.0F);

    physics.get<world::Transform2D>("crate").position = {0.0F, 100.0F};
    physics.get<world::RigidBody2D>("crate").gravity_scale = 0.0F;
    physics.get<world::RigidBody2D>("crate").linear_velocity = {};
    physics.step();
    CHECK(physics.ids(physics2d::contacts(physics.world, physics.world.find("crate")).areas) ==
          Ids{"zone"});

    physics.events.clear();
    physics.get<world::Zone2D>("sensor").detectable = false;
    physics.step();
    CHECK(physics.event_list() == Ids{R"(area_exited zone {"area":"sensor"})"});
}

TEST_CASE("contact_monitor reports the bodies a rigid body touches") {
    Physics physics;
    physics.box("floor", {-100.0F, 100.0F}, {100.0F, 120.0F});
    physics.crate("crate", {0.0F, 60.0F});
    physics.get<world::RigidBody2D>("crate").report_contacts = true;
    physics.step(60);
    CHECK(physics.event_list() == Ids{R"(body_entered crate {"body":"floor"})"});
    CHECK(physics.ids(physics2d::contacts(physics.world, physics.world.find("crate")).bodies) ==
          Ids{"floor"});

    physics.events.clear();
    physics.get<world::RigidBody2D>("crate").linear_velocity = {0.0F, -500.0F};
    physics.step(5);
    CHECK(physics.event_list() == Ids{R"(body_exited crate {"body":"floor"})"});
}

TEST_CASE("a character lands, walks, stops at walls and stays put on slopes") {
    Physics physics;
    physics.box("floor", {-300.0F, 100.0F}, {300.0F, 120.0F});
    physics.box("wall", {100.0F, 0.0F}, {120.0F, 100.0F});
    physics.hero("hero", {0.0F, 0.0F});

    physics.step(60, [&] { physics.fall("hero"); });
    const auto& hero = physics.get<world::CharacterMover2D>("hero");
    CHECK(hero.on_floor);
    CHECK_FALSE(hero.on_wall);
    CHECK(physics.position("hero").y == doctest::Approx(80.0F).epsilon(0.002));
    CHECK(hero.floor_normal == Vec2{0.0F, -1.0F});
    CHECK(hero.velocity == Vec2{});

    physics.step(60, [&] {
        physics.fall("hero");
        physics.get<world::CharacterMover2D>("hero").velocity.x = 300.0F;
    });
    CHECK(hero.on_floor);
    CHECK(hero.on_wall);
    CHECK(hero.wall_normal.x == doctest::Approx(-1.0F));
    CHECK(physics.position("hero").x == doctest::Approx(90.0F).epsilon(0.002));
    CHECK(physics.position("hero").y == doctest::Approx(80.0F).epsilon(0.002));
    CHECK(physics2d::contacts(physics.world, physics.world.find("hero")).bodies.size() == 2);

    physics.get<world::CharacterMover2D>("hero").velocity = {0.0F, -400.0F};
    physics.step();
    CHECK_FALSE(hero.on_floor);
    CHECK(physics.position("hero").y < 80.0F);

    Physics slope;
    const entt::entity ramp = slope.add("ramp", {});
    slope.world.ecs().emplace<world::StaticBody2D>(ramp);
    slope.world.ecs().emplace<world::PolygonCollider2D>(
        ramp, world::PolygonCollider2D{.polygon = {{-200.0F, 200.0F},
                                                   {200.0F, 200.0F - 230.94F},
                                                   {200.0F, 300.0F},
                                                   {-200.0F, 300.0F}}});
    slope.hero("hero", {0.0F, 60.0F});
    slope.step(90, [&] { slope.fall("hero"); });
    const auto& climber = slope.get<world::CharacterMover2D>("hero");
    CHECK(climber.on_floor);
    const Vec2 rest = slope.position("hero");
    slope.step(60, [&] { slope.fall("hero"); });
    CHECK(slope.position("hero").x == doctest::Approx(rest.x).epsilon(0.0001));
    CHECK(slope.position("hero").y == doctest::Approx(rest.y).epsilon(0.0001));
    slope.step(30, [&] {
        slope.fall("hero");
        slope.get<world::CharacterMover2D>("hero").velocity.x = 100.0F;
    });
    CHECK(climber.on_floor);
    CHECK(slope.position("hero").x > rest.x + 35.0F);
    CHECK(slope.position("hero").y < rest.y - 20.0F);
}

TEST_CASE("a character jumps up through a one-way platform and lands on it") {
    Physics physics;
    physics.box("floor", {-300.0F, 200.0F}, {300.0F, 220.0F});
    physics.box("ledge", {-50.0F, 100.0F}, {50.0F, 110.0F});
    physics.get<world::Collider2D>("ledge").one_way_collision = true;
    physics.hero("hero", {0.0F, 180.0F});
    auto& shape = physics.get<world::Collider2D>("hero");
    shape.shape = "capsule";
    shape.radius = 10.0F;
    shape.height = 40.0F;
    physics.step(30, [&] { physics.fall("hero"); });
    REQUIRE(physics.get<world::CharacterMover2D>("hero").on_floor);
    CHECK(physics.position("hero").y == doctest::Approx(180.0F).epsilon(0.002));

    physics.get<world::CharacterMover2D>("hero").velocity.y = -600.0F;
    physics.step(90, [&] { physics.fall("hero"); });
    const auto& hero = physics.get<world::CharacterMover2D>("hero");
    CHECK(hero.on_floor);
    CHECK(physics.position("hero").y == doctest::Approx(80.0F).epsilon(0.002));
    CHECK(physics.ids(physics2d::contacts(physics.world, physics.world.find("hero")).bodies) ==
          Ids{"ledge"});

    physics.get<world::Collider2D>("ledge").one_way_collision = false;
    physics.get<world::Transform2D>("hero").position = {0.0F, 180.0F};
    physics.get<world::CharacterMover2D>("hero").velocity = {};
    physics.step(30, [&] { physics.fall("hero"); });
    physics.get<world::CharacterMover2D>("hero").velocity.y = -600.0F;
    bool bumped = false;
    physics.step(30, [&] {
        physics.fall("hero");
        bumped = bumped || physics.get<world::CharacterMover2D>("hero").on_ceiling;
    });
    CHECK(bumped);
    CHECK(physics.position("hero").y == doctest::Approx(180.0F).epsilon(0.002));
}

TEST_CASE("a floating character slides along walls and has no floor") {
    Physics physics;
    physics.box("wall", {100.0F, -200.0F}, {120.0F, 200.0F});
    const entt::entity ship = physics.add("ship", {0.0F, 0.0F});
    physics.world.ecs().emplace<world::CharacterMover2D>(ship, world::CharacterMover2D{});
    physics.get<world::CharacterMover2D>("ship").movement = "floating";
    physics.get<world::CharacterMover2D>("ship").velocity = {300.0F, 120.0F};
    physics.world.ecs().emplace<world::Collider2D>(ship, circle(10.0F));
    physics.step(30);
    const auto& character = physics.get<world::CharacterMover2D>("ship");
    CHECK(physics.position("ship").x == doctest::Approx(90.0F).epsilon(0.002));
    CHECK(physics.position("ship").y == doctest::Approx(100.6F).epsilon(0.01));
    CHECK(character.on_wall);
    CHECK_FALSE(character.on_floor);
    CHECK(character.velocity == Vec2{300.0F, 120.0F});

    physics.get<world::CharacterMover2D>("ship").velocity = {300.0F, 10.0F};
    const float y = physics.position("ship").y;
    physics.step(10);
    CHECK(physics.position("ship").y == doctest::Approx(y));
}

TEST_CASE("a character rides a moving platform and keeps its velocity when it leaves") {
    Physics physics;
    const entt::entity lift = physics.add("lift", {0.0F, 100.0F});
    physics.world.ecs().emplace<world::MovingBody2D>(lift);
    physics.world.ecs().emplace<world::Collider2D>(lift, rectangle({200.0F, 20.0F}));
    physics.hero("hero", {0.0F, 60.0F});
    physics.step(30, [&] { physics.fall("hero"); });
    REQUIRE(physics.get<world::CharacterMover2D>("hero").on_floor);
    const Vec2 start = physics.position("hero");

    physics.step(30, [&] {
        physics.fall("hero");
        physics.get<world::Transform2D>("lift").position.x += 2.0F;
    });
    const auto& hero = physics.get<world::CharacterMover2D>("hero");
    CHECK(hero.on_floor);
    CHECK(physics.position("hero").x == doctest::Approx(start.x + 60.0F).epsilon(0.001));
    CHECK(hero.platform_velocity.x == doctest::Approx(120.0F).epsilon(0.01));

    physics.get<world::CharacterMover2D>("hero").velocity = {0.0F, -300.0F};
    physics.step(1, [&] { physics.get<world::Transform2D>("lift").position.x += 2.0F; });
    CHECK_FALSE(hero.on_floor);
    CHECK(hero.velocity.x == doctest::Approx(120.0F).epsilon(0.01));
}

TEST_CASE("concave polygons are split, and polygon segments are only edges") {
    Physics physics;
    const entt::entity cup = physics.add("cup", {});
    physics.world.ecs().emplace<world::StaticBody2D>(cup);
    physics.world.ecs().emplace<world::PolygonCollider2D>(
        cup, world::PolygonCollider2D{.polygon = {{0.0F, 0.0F},
                                                  {20.0F, 0.0F},
                                                  {20.0F, 80.0F},
                                                  {80.0F, 80.0F},
                                                  {80.0F, 0.0F},
                                                  {100.0F, 0.0F},
                                                  {100.0F, 100.0F},
                                                  {0.0F, 100.0F}}});
    CHECK(physics.ids(physics2d::overlap_point(physics.world, {10.0F, 10.0F})) == Ids{"cup"});
    CHECK(physics.ids(physics2d::overlap_point(physics.world, {50.0F, 90.0F})) == Ids{"cup"});
    CHECK(physics2d::overlap_point(physics.world, {50.0F, 40.0F}).empty());

    physics.crate("crate", {50.0F, -50.0F});
    physics.step(120);
    CHECK(physics.position("crate").y == doctest::Approx(70.0F).epsilon(0.002));

    physics.get<world::PolygonCollider2D>("cup").build_mode = "segments";
    CHECK(physics2d::overlap_point(physics.world, {50.0F, 90.0F}).empty());
    const auto hit = physics2d::raycast(physics.world, {50.0F, 200.0F}, {50.0F, 50.0F});
    REQUIRE(hit);
    CHECK(hit->point.y == doctest::Approx(100.0F));
}

TEST_CASE("raycast finds the first hit and follows masks, areas and exclusions") {
    Physics physics;
    const entt::entity near = physics.box("near", {100.0F, -50.0F}, {120.0F, 50.0F});
    physics.box("far", {200.0F, -50.0F}, {220.0F, 50.0F});
    physics.get<world::StaticBody2D>("far").collision_layer = 2;
    const entt::entity zone = physics.add("zone", {50.0F, 0.0F});
    physics.world.ecs().emplace<world::Zone2D>(zone);
    physics.world.ecs().emplace<world::Collider2D>(zone, circle(10.0F));

    const auto hit = physics2d::raycast(physics.world, {0.0F, 0.0F}, {300.0F, 0.0F});
    REQUIRE(hit);
    CHECK(physics.world.id_of(hit->entity) == "near");
    CHECK(hit->point.x == doctest::Approx(100.0F));
    CHECK(hit->normal == Vec2{-1.0F, 0.0F});
    CHECK(hit->fraction == doctest::Approx(1.0F / 3.0F));

    const auto areas = physics2d::raycast(physics.world, {0.0F, 0.0F}, {300.0F, 0.0F},
                                          {.collide_with_areas = true});
    REQUIRE(areas);
    CHECK(physics.world.id_of(areas->entity) == "zone");

    const auto past =
        physics2d::raycast(physics.world, {0.0F, 0.0F}, {300.0F, 0.0F}, {.exclude = {near}});
    REQUIRE(past);
    CHECK(physics.world.id_of(past->entity) == "far");
    CHECK_FALSE(
        physics2d::raycast(physics.world, {0.0F, 0.0F}, {300.0F, 0.0F}, {.collision_mask = 4}));
    const auto inside = physics2d::raycast(physics.world, {110.0F, 0.0F}, {300.0F, 0.0F});
    REQUIRE(inside);
    CHECK(physics.world.id_of(inside->entity) == "far");
}

TEST_CASE("overlap_shape finds what a shape would touch") {
    Physics physics;
    physics.box("a", {0.0F, 0.0F}, {20.0F, 20.0F});
    physics.box("b", {40.0F, 0.0F}, {60.0F, 20.0F});
    physics.box("c", {200.0F, 0.0F}, {220.0F, 20.0F});
    const world::Collider2D wide = rectangle({60.0F, 10.0F});
    CHECK(physics.ids(physics2d::overlap_shape(physics.world, wide, {30.0F, 10.0F}, 0.0F)) ==
          Ids{"a", "b"});
    CHECK(physics.ids(physics2d::overlap_shape(physics.world, wide, {30.0F, 10.0F}, 0.0F, {}, 1)) ==
          Ids{"a"});
    CHECK(physics2d::overlap_shape(physics.world, wide, {30.0F, 10.0F},
                                   std::numbers::pi_v<float> / 2.0F)
              .empty());
    const world::Collider2D ball = circle(15.0F);
    CHECK(physics.ids(physics2d::overlap_shape(physics.world, ball, {210.0F, 30.0F}, 0.0F)) ==
          Ids{"c"});
    world::Collider2D star;
    star.shape = "polygon";
    star.points = {{0.0F, -30.0F}, {8.0F, -8.0F},  {30.0F, 0.0F},  {8.0F, 8.0F},  {0.0F, 30.0F},
                   {-8.0F, 8.0F},  {-30.0F, 0.0F}, {-8.0F, -8.0F}, {0.0F, -25.0F}};
    CHECK(physics.ids(physics2d::overlap_shape(physics.world, star, {30.0F, 10.0F}, 0.0F)) ==
          Ids{"a", "b"});
}

TEST_CASE("joints pin, spring and slide bodies") {
    Physics physics;
    physics.crate("bob", {100.0F, 0.0F}, 10.0F);
    const entt::entity pin = physics.add("pin", {0.0F, 0.0F});
    physics.world.ecs().emplace<world::PinJoint2D>(
        pin, world::PinJoint2D{.body_b = physics.world.find("bob")});
    physics.crate("weight", {300.0F, 50.0F}, 10.0F);
    const entt::entity spring = physics.add("spring", {300.0F, 0.0F});
    physics.world.ecs().emplace<world::SpringJoint2D>(
        spring, world::SpringJoint2D{
                    .body_b = physics.world.find("weight"), .stiffness = 200.0F, .damping = 5.0F});
    physics.crate("bead", {517.678F, 17.678F}, 10.0F);
    const entt::entity groove = physics.add("groove", {500.0F, 0.0F});
    physics.get<world::Transform2D>("groove").rotation = -std::numbers::pi_v<float> / 4.0F;
    physics.world.ecs().emplace<world::TrackJoint2D>(
        groove, world::TrackJoint2D{.body_b = physics.world.find("bead"), .length = 100.0F});

    physics.step(120);
    const auto distance = [](Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); };
    CHECK(distance(physics.position("bob"), {0.0F, 0.0F}) == doctest::Approx(100.0F).epsilon(0.01));
    CHECK(physics.position("bob").y > 50.0F);
    CHECK(physics.position("weight").x == doctest::Approx(300.0F).epsilon(0.001));
    CHECK(physics.position("weight").y == doctest::Approx(54.9F).epsilon(0.02));
    CHECK(physics.position("bead").x == doctest::Approx(570.7F).epsilon(0.002));
    CHECK(physics.position("bead").y == doctest::Approx(70.7F).epsilon(0.002));

    physics.world.destroy(pin);
    physics.step(60);
    CHECK(physics.position("bob").y > 150.0F);
}

TEST_CASE("a joint stays where it was made when a parent carries it") {
    Physics physics;
    const entt::entity bob = physics.crate("bob", {100.0F, 0.0F}, 10.0F);
    const entt::entity pin = physics.add("pin", {-100.0F, 0.0F});
    physics.get<world::Transform2D>("bob").children.push_back(pin);
    physics.world.ecs().emplace<world::PinJoint2D>(pin, world::PinJoint2D{.body_b = bob});
    physics.step(120);
    const auto distance = [](Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); };
    CHECK(distance(physics.position("bob"), {0.0F, 0.0F}) == doctest::Approx(100.0F).epsilon(0.01));
    CHECK(physics.position("bob").y > 50.0F);

    physics.get<world::Transform2D>("pin").position = {-50.0F, 0.0F};
    const Vec2 pivot = world::Tree2D(physics.world).global(pin).position;
    physics.step(120);
    CHECK(distance(physics.position("bob"), pivot) == doctest::Approx(50.0F).epsilon(0.02));

    physics.crate("bead", {500.0F, 50.0F}, 10.0F);
    const entt::entity groove = physics.add("groove", {500.0F, 0.0F});
    physics.get<world::Transform2D>("groove").scale = {2.0F, 2.0F};
    physics.world.ecs().emplace<world::TrackJoint2D>(
        groove, world::TrackJoint2D{.body_b = physics.world.find("bead")});
    physics.step(120);
    CHECK(physics.position("bead").x == doctest::Approx(500.0F).epsilon(0.002));
    CHECK(physics.position("bead").y == doctest::Approx(100.0F).epsilon(0.002));
}

TEST_CASE("a pin's motor turns its body up to the limit and no further") {
    Physics physics(physics2d::Settings{.gravity = 0.0F,
                                        .gravity_vector = {0.0F, 1.0F},
                                        .linear_damp = 0.0F,
                                        .angular_damp = 0.0F});
    const entt::entity door = physics.crate("door", {0.0F, 0.0F}, 20.0F);
    const entt::entity hinge = physics.add("hinge", {0.0F, 0.0F});
    physics.world.ecs().emplace<world::PinJoint2D>(
        hinge, world::PinJoint2D{.body_b = door,
                                 .angular_limit_enabled = true,
                                 .angular_limit_lower = -0.5F,
                                 .angular_limit_upper = 1.0F,
                                 .motor_enabled = true,
                                 .motor_target_velocity = 2.0F});
    physics.step(30);
    CHECK(physics.get<world::Transform2D>("door").rotation == doctest::Approx(1.0F).epsilon(0.05));
    physics.step(120);
    CHECK(physics.get<world::Transform2D>("door").rotation == doctest::Approx(1.0F).epsilon(0.05));
}

TEST_CASE("impulses, forces, freezing and removing bodies") {
    Physics physics(physics2d::Settings{.gravity = 0.0F,
                                        .gravity_vector = {0.0F, 1.0F},
                                        .linear_damp = 0.0F,
                                        .angular_damp = 0.0F});
    const entt::entity crate = physics.crate("crate", {});
    physics.get<world::RigidBody2D>("crate").mass = 2.0F;
    physics2d::apply_impulse(physics.world, crate, {120.0F, 0.0F});
    physics.step();
    CHECK(physics.get<world::RigidBody2D>("crate").linear_velocity.x == doctest::Approx(60.0F));
    physics2d::apply_torque_impulse(physics.world, crate, 1000.0F);
    physics.step();
    CHECK(physics.get<world::RigidBody2D>("crate").angular_velocity > 0.0F);

    physics.get<world::RigidBody2D>("crate").frozen = true;
    physics.get<world::RigidBody2D>("crate").linear_velocity = {};
    physics.get<world::RigidBody2D>("crate").angular_velocity = 0.0F;
    const Vec2 frozen = physics.position("crate");
    physics2d::apply_impulse(physics.world, crate, {120.0F, 0.0F});
    physics.step(10);
    CHECK(physics.position("crate") == frozen);

    physics.get<world::RigidBody2D>("crate").frozen = false;
    physics.get<world::RigidBody2D>("crate").constant_force = {0.0F, 200.0F};
    physics.step(60);
    CHECK(physics.get<world::RigidBody2D>("crate").linear_velocity.y ==
          doctest::Approx(100.0F).epsilon(0.01));

    physics.world.ecs().remove<world::RigidBody2D>(crate);
    const Vec2 left = physics.position("crate");
    physics.step(10);
    CHECK(physics.position("crate") == left);
    CHECK(physics2d::overlap_point(physics.world, left).empty());
}

TEST_CASE("the same scene simulates the same every time") {
    const auto run = [] {
        Physics physics;
        physics.box("floor", {-300.0F, 300.0F}, {300.0F, 320.0F});
        for (int i = 0; i < 12; ++i) {
            const std::string id = "crate" + std::to_string(i);
            physics.crate(
                id, {static_cast<float>((i % 4) * 25) - 40.0F, static_cast<float>(i / 4) * -30.0F});
            physics.get<world::Transform2D>(id).rotation = 0.1F * static_cast<float>(i);
        }
        physics.hero("hero", {150.0F, 200.0F});
        physics.step(240, [&] {
            physics.fall("hero");
            physics.get<world::CharacterMover2D>("hero").velocity.x = -120.0F;
        });
        std::string out;
        for (const std::string_view id : physics.world.ids()) {
            const auto& transform = physics.get<world::Transform2D>(id);
            out += std::string(id) + " " + std::to_string(transform.position.x) + " " +
                   std::to_string(transform.position.y) + " " + std::to_string(transform.rotation) +
                   "\n";
        }
        return out;
    };
    CHECK(run() == run());
}

TEST_CASE("a body takes the shapes of child entities with no body of their own") {
    Physics physics;
    const entt::entity wall = physics.add("wall", {100.0F, 100.0F});
    physics.world.ecs().emplace<world::StaticBody2D>(wall);
    const entt::entity near = physics.add("near", {0.0F, 0.0F});
    physics.world.ecs().emplace<world::Collider2D>(near, rectangle({20.0F, 20.0F}));
    const entt::entity far = physics.add("far", {60.0F, 0.0F});
    physics.get<world::Transform2D>("far").rotation = std::numbers::pi_v<float> / 4.0F;
    physics.get<world::Transform2D>("far").scale = {2.0F, 2.0F};
    physics.world.ecs().emplace<world::Collider2D>(far, rectangle({10.0F, 10.0F}));
    physics.get<world::Transform2D>("wall").children = {near, far};
    physics.step();

    auto hit = physics2d::raycast(physics.world, {100.0F, 0.0F}, {100.0F, 200.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == wall);
    CHECK(hit->point.y == doctest::Approx(90.0F));
    hit = physics2d::raycast(physics.world, {160.0F, 0.0F}, {160.0F, 200.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == wall);
    CHECK(hit->point.y == doctest::Approx(100.0F - (10.0F * std::numbers::sqrt2_v<float>)));
    CHECK_FALSE(physics2d::raycast(physics.world, {130.0F, 0.0F}, {130.0F, 200.0F}).has_value());

    physics.get<world::Transform2D>("near").position = {-40.0F, 0.0F};
    physics.step();
    CHECK_FALSE(physics2d::raycast(physics.world, {100.0F, 0.0F}, {100.0F, 200.0F}).has_value());
    hit = physics2d::raycast(physics.world, {60.0F, 0.0F}, {60.0F, 200.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == wall);

    physics.world.ecs().emplace<world::StaticBody2D>(near);
    physics.step();
    hit = physics2d::raycast(physics.world, {60.0F, 0.0F}, {60.0F, 200.0F});
    REQUIRE(hit.has_value());
    CHECK(hit->entity == near);
}

TEST_CASE("rigid bodies, characters and areas use their children's shapes") {
    Physics physics;
    const entt::entity floor = physics.add("floor", {0.0F, 200.0F});
    physics.world.ecs().emplace<world::StaticBody2D>(floor);
    const entt::entity slab = physics.add("slab", {});
    physics.world.ecs().emplace<world::Collider2D>(slab, rectangle({400.0F, 20.0F}));
    physics.get<world::Transform2D>("floor").children = {slab};
    const entt::entity ball = physics.add("ball", {-100.0F, 100.0F});
    physics.world.ecs().emplace<world::RigidBody2D>(ball);
    const entt::entity round = physics.add("round", {0.0F, 0.0F});
    physics.world.ecs().emplace<world::Collider2D>(round, circle(10.0F));
    physics.get<world::Transform2D>("ball").children = {round};
    physics.step(120);
    CHECK(physics.position("ball").y == doctest::Approx(180.0F).epsilon(0.002));

    const entt::entity hero = physics.add("hero", {100.0F, 100.0F});
    physics.world.ecs().emplace<world::CharacterMover2D>(hero);
    const entt::entity feet = physics.add("feet", {0.0F, 10.0F});
    physics.world.ecs().emplace<world::Collider2D>(feet, rectangle({20.0F, 20.0F}));
    physics.get<world::Transform2D>("hero").children = {feet};
    physics.step(60, [&] { physics.fall("hero"); });
    CHECK(physics.get<world::CharacterMover2D>("hero").on_floor);
    CHECK(physics.position("hero").y == doctest::Approx(170.0F).epsilon(0.002));

    physics.events.clear();
    const entt::entity zone = physics.add("zone", {-100.0F, 0.0F});
    physics.world.ecs().emplace<world::Zone2D>(zone);
    const entt::entity field = physics.add("field", {0.0F, 175.0F});
    physics.world.ecs().emplace<world::Collider2D>(field, rectangle({20.0F, 20.0F}));
    physics.get<world::Transform2D>("zone").children = {field};
    physics.step();
    CHECK(physics.event_list() == Ids{R"(body_entered zone {"body":"ball"})"});
    CHECK(physics.ids(physics2d::contacts(physics.world, ball).areas) == Ids{"zone"});
}

TEST_CASE("an area's space overrides change gravity and damping, by priority") {
    Physics physics;
    const entt::entity zone = physics.add("zone", {100.0F, 0.0F});
    auto& area = physics.world.ecs().emplace<world::Zone2D>(zone);
    area.detects = false;
    area.detectable = false;
    area.gravity_mode = "replace";
    area.gravity = 0.0F;
    physics.world.ecs().emplace<world::Collider2D>(zone, rectangle({200.0F, 200.0F}));
    physics.crate("floating", {150.0F, 0.0F});
    physics.crate("falling", {-100.0F, 0.0F});
    const auto gravity = [&](std::string_view id) {
        return physics2d::gravity(physics.world, physics.world.find(id)).value();
    };

    physics.step(30);
    CHECK(physics.position("floating").y < 10.0F);
    CHECK(physics.position("falling").y > 100.0F);
    CHECK(gravity("floating").gravity == Vec2{});
    CHECK(physics.ids(gravity("floating").areas) == Ids{"zone"});
    CHECK(gravity("falling").gravity == Vec2{0.0F, 980.0F});
    CHECK(gravity("falling").areas.empty());
    CHECK(gravity("falling").linear_damp == doctest::Approx(0.1F));
    CHECK(gravity("falling").angular_damp == doctest::Approx(1.0F));
    CHECK_FALSE(physics2d::gravity(physics.world, zone).has_value());

    auto& crate = physics.get<world::RigidBody2D>("floating");
    physics.get<world::Transform2D>("floating").position = {150.0F, 0.0F};
    crate.linear_velocity = {};
    area.gravity_point = true;
    area.gravity_point_center = {0.0F, 0.0F};
    area.gravity = 500.0F;
    physics.step();
    CHECK(gravity("floating").gravity.x == doctest::Approx(-500.0F));
    CHECK(gravity("floating").gravity.y == doctest::Approx(0.0F));
    CHECK(crate.linear_velocity.x == doctest::Approx(-500.0F / 60.0F).epsilon(0.01));
    area.gravity_point_unit_distance = 25.0F;
    CHECK(gravity("floating").gravity.x == doctest::Approx(-125.0F).epsilon(0.02));

    const entt::entity upper = physics.add("upper", {100.0F, 0.0F});
    auto& second = physics.world.ecs().emplace<world::Zone2D>(upper);
    second.priority = 1;
    second.gravity_direction = {0.0F, -1.0F};
    second.gravity = 50.0F;
    physics.world.ecs().emplace<world::Collider2D>(upper, rectangle({200.0F, 200.0F}));
    area.gravity_point = false;
    area.gravity_direction = {1.0F, 0.0F};
    area.gravity = 100.0F;
    const auto modes = [&](std::string_view high, std::string_view low) {
        physics.get<world::Zone2D>("upper").gravity_mode = std::string(high);
        physics.get<world::Zone2D>("zone").gravity_mode = std::string(low);
        physics.step();
        return gravity("floating");
    };
    physics2d::Gravity found = modes("replace_combine", "combine");
    CHECK(found.gravity == Vec2{100.0F, 930.0F});
    CHECK(physics.ids(found.areas) == Ids{"upper", "zone"});
    found = modes("combine_replace", "combine");
    CHECK(found.gravity == Vec2{0.0F, -50.0F});
    CHECK(physics.ids(found.areas) == Ids{"upper"});
    found = modes("combine", "replace");
    CHECK(found.gravity == Vec2{100.0F, 0.0F});
    CHECK(physics.ids(found.areas) == Ids{"upper", "zone"});
    crate.linear_velocity = {};
    physics.step();
    CHECK(crate.linear_velocity.x == doctest::Approx(100.0F / 60.0F).epsilon(0.01));
    CHECK(crate.linear_velocity.y == doctest::Approx(0.0F));

    second.gravity_mode = "disabled";
    area.linear_damp_mode = "replace";
    area.linear_damp = 5.0F;
    crate.gravity_scale = 2.0F;
    physics.step();
    found = gravity("floating");
    CHECK(found.gravity == Vec2{200.0F, 0.0F});
    CHECK(found.linear_damp == doctest::Approx(5.0F));
    CHECK(found.angular_damp == doctest::Approx(1.0F));
    crate.linear_damp_mode = "replace";
    crate.linear_damp = 2.0F;
    CHECK(gravity("floating").linear_damp == doctest::Approx(2.0F));

    area.collision_mask = 2;
    physics.step(2);
    CHECK(gravity("floating").gravity == Vec2{0.0F, 1960.0F});
    CHECK(gravity("floating").areas.empty());

    area.collision_mask = 1;
    physics.hero("hero", {50.0F, 0.0F});
    physics.step();
    CHECK(gravity("hero").gravity == Vec2{100.0F, 0.0F});
}

TEST_CASE("a body resting in an area wakes when the area's gravity changes") {
    Physics physics;
    physics.box("floor", {-200.0F, 100.0F}, {200.0F, 120.0F});
    const entt::entity zone = physics.add("zone", {0.0F, 0.0F});
    physics.world.ecs().emplace<world::Zone2D>(zone);
    physics.world.ecs().emplace<world::Collider2D>(zone, rectangle({400.0F, 400.0F}));
    physics.crate("crate", {0.0F, 89.0F});
    physics.step(180);
    REQUIRE(physics.get<world::RigidBody2D>("crate").sleeping);

    auto& area = physics.get<world::Zone2D>("zone");
    area.gravity_mode = "replace";
    area.gravity_direction = {0.0F, -1.0F};
    physics.step(30);
    CHECK_FALSE(physics.get<world::RigidBody2D>("crate").sleeping);
    CHECK(physics.position("crate").y < 60.0F);
}

TEST_CASE("constant velocities carry what touches a body without moving it") {
    Physics physics;
    physics.box("belt", {-300.0F, 100.0F}, {300.0F, 120.0F});
    auto& belt = physics.get<world::StaticBody2D>("belt");
    belt.constant_linear_velocity = {60.0F, 0.0F};
    physics.crate("crate", {0.0F, 89.0F});
    physics.hero("hero", {-200.0F, 70.0F});
    physics.step(60, [&] { physics.fall("hero"); });

    const auto& crate = physics.get<world::RigidBody2D>("crate");
    CHECK(crate.linear_velocity.x == doctest::Approx(60.0F).epsilon(0.01));
    CHECK(physics.position("crate").x > 50.0F);
    CHECK(physics.position("crate").y == doctest::Approx(90.0F).epsilon(0.002));
    const auto& hero = physics.get<world::CharacterMover2D>("hero");
    CHECK(hero.on_floor);
    CHECK(hero.platform_velocity.x == doctest::Approx(60.0F).epsilon(0.001));
    CHECK(physics.position("hero").x > -160.0F);
    CHECK(physics.position("belt") == Vec2{0.0F, 110.0F});
    const auto hit = physics2d::raycast(physics.world, {250.0F, 0.0F}, {250.0F, 200.0F});
    REQUIRE(hit.has_value());
    CHECK(physics.world.id_of(hit->entity) == "belt");
    CHECK(hit->point.y == doctest::Approx(100.0F));

    belt.constant_linear_velocity = {};
    physics.step(30, [&] { physics.fall("hero"); });
    CHECK(std::abs(crate.linear_velocity.x) < 0.5F);
    CHECK(hero.platform_velocity == Vec2{});
    const float x = physics.position("hero").x;
    physics.step(10, [&] { physics.fall("hero"); });
    CHECK(physics.position("hero").x == doctest::Approx(x));

    belt.constant_angular_velocity = 1.0F;
    physics.step(30, [&] { physics.fall("hero"); });
    CHECK(crate.linear_velocity.x > 1.0F);
    CHECK(physics.get<world::Transform2D>("belt").rotation == 0.0F);

    Physics lift_world;
    const entt::entity lift = lift_world.add("lift", {0.0F, 100.0F});
    lift_world.world.ecs().emplace<world::MovingBody2D>(lift).constant_linear_velocity = {60.0F,
                                                                                          0.0F};
    lift_world.world.ecs().emplace<world::Collider2D>(lift, rectangle({400.0F, 20.0F}));
    lift_world.hero("hero", {0.0F, 60.0F});
    lift_world.step(30, [&] { lift_world.fall("hero"); });
    lift_world.step(10, [&] {
        lift_world.fall("hero");
        lift_world.get<world::Transform2D>("lift").position.x += 2.0F;
    });
    CHECK(lift_world.get<world::CharacterMover2D>("hero").platform_velocity.x ==
          doctest::Approx(180.0F).epsilon(0.01));
}

TEST_CASE("a character's floor and wall options work") {
    const auto ramp_world = [](Physics& physics) {
        const entt::entity ramp = physics.add("ramp", {});
        physics.world.ecs().emplace<world::StaticBody2D>(ramp);
        physics.world.ecs().emplace<world::PolygonCollider2D>(
            ramp, world::PolygonCollider2D{.polygon = {{-200.0F, 200.0F},
                                                       {200.0F, 200.0F - 230.94F},
                                                       {200.0F, 300.0F},
                                                       {-200.0F, 300.0F}}});
        physics.hero("hero", {0.0F, 60.0F});
        physics.step(90, [&] { physics.fall("hero"); });
    };
    const auto walk = [](Physics& physics, float speed, int ticks) {
        const Vec2 start = physics.position("hero");
        bool always_on_floor = true;
        physics.step(ticks, [&] {
            always_on_floor =
                always_on_floor && physics.get<world::CharacterMover2D>("hero").on_floor;
            physics.fall("hero");
            physics.get<world::CharacterMover2D>("hero").velocity.x = speed;
        });
        CHECK(always_on_floor);
        return physics.position("hero") - start;
    };

    const auto length = [](Vec2 v) { return std::sqrt((v.x * v.x) + (v.y * v.y)); };
    Physics constant;
    ramp_world(constant);
    constant.get<world::CharacterMover2D>("hero").floor_constant_speed = true;
    const Vec2 up = walk(constant, 100.0F, 30);
    CHECK(length(up) == doctest::Approx(50.0F).epsilon(0.01));
    CHECK(up.y < -24.0F);
    const Vec2 down = walk(constant, -100.0F, 30);
    CHECK(length(down) == doctest::Approx(50.0F).epsilon(0.01));
    CHECK(down.y > 24.0F);
    Physics plain;
    ramp_world(plain);
    CHECK(length(walk(plain, 100.0F, 30)) < 45.0F);
    CHECK(length(walk(plain, -100.0F, 30)) > 55.0F);

    const auto steep = [&](bool block) {
        Physics physics;
        physics.box("floor", {-300.0F, 100.0F}, {300.0F, 120.0F});
        const entt::entity wall = physics.add("cliff", {});
        physics.world.ecs().emplace<world::StaticBody2D>(wall);
        physics.world.ecs().emplace<world::PolygonCollider2D>(
            wall, world::PolygonCollider2D{
                      .polygon = {{50.0F, 100.0F}, {150.0F, -73.2F}, {150.0F, 100.0F}}});
        physics.hero("hero", {0.0F, 79.0F});
        physics.get<world::CharacterMover2D>("hero").floor_block_on_wall = block;
        physics.step(10, [&] { physics.fall("hero"); });
        const float rest = physics.position("hero").y;
        float highest = rest;
        physics.step(30, [&] {
            physics.fall("hero");
            physics.get<world::CharacterMover2D>("hero").velocity.x = 200.0F;
            highest = std::min<slash::real_t>(highest, physics.position("hero").y);
        });
        CHECK(physics.get<world::CharacterMover2D>("hero").on_wall);
        return rest - highest;
    };
    CHECK(steep(true) == 0.0F);
    CHECK(steep(false) > 4.0F);

    const auto skim = [](float angle) {
        Physics physics;
        physics.box("wall", {100.0F, -200.0F}, {120.0F, 200.0F});
        const entt::entity ship = physics.add("ship", {80.0F, 0.0F});
        auto& character = physics.world.ecs().emplace<world::CharacterMover2D>(ship);
        character.movement = "floating";
        character.wall_min_slide_angle = angle;
        physics.world.ecs().emplace<world::Collider2D>(ship, circle(10.0F));
        physics.step(
            10, [&] { physics.get<world::CharacterMover2D>("ship").velocity = {300.0F, 10.0F}; });
        return physics.position("ship").y;
    };
    CHECK(skim(0.261799F) < 3.0F);
    CHECK(skim(0.0F) > 30.0F);

    const auto beside = [](float margin) {
        Physics physics;
        physics.box("wall", {100.0F, -200.0F}, {120.0F, 200.0F});
        const entt::entity ship = physics.add("ship", {88.5F, 0.0F});
        auto& character = physics.world.ecs().emplace<world::CharacterMover2D>(ship);
        character.movement = "floating";
        character.safe_margin = margin;
        character.velocity = {0.0F, 60.0F};
        physics.world.ecs().emplace<world::Collider2D>(ship, circle(10.0F));
        physics.step();
        return physics.get<world::CharacterMover2D>("ship").on_wall;
    };
    CHECK_FALSE(beside(0.08F));
    CHECK(beside(2.0F));

    Physics riding;
    const entt::entity lift = riding.add("lift", {0.0F, 100.0F});
    riding.world.ecs().emplace<world::MovingBody2D>(lift);
    riding.world.ecs().emplace<world::Collider2D>(lift, rectangle({400.0F, 20.0F}));
    riding.hero("hero", {0.0F, 60.0F});
    riding.get<world::CharacterMover2D>("hero").platform_floor_layers = 2;
    riding.step(30, [&] { riding.fall("hero"); });
    const float x = riding.position("hero").x;
    riding.step(30, [&] {
        riding.fall("hero");
        riding.get<world::Transform2D>("lift").position.x += 2.0F;
    });
    CHECK(riding.position("hero").x == doctest::Approx(x));
    CHECK(riding.get<world::CharacterMover2D>("hero").on_floor);
}

TEST_CASE("overlap_shape of a polygon with no points touches nothing") {
    Physics physics;
    physics.box("a", {0.0F, 0.0F}, {20.0F, 20.0F});
    world::Collider2D empty;
    empty.shape = "polygon";
    CHECK(physics2d::overlap_shape(physics.world, empty, {10.0F, 10.0F}, 0.0F).empty());
}
