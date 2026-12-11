// Grains (slash/world/grains.hpp): recipes, sand that piles with friction, glue that holds,
// tears and gives, dormant bodies that ride their entity and wake by activators, damage and
// infection, attachments that break, 2D grains, steps that repeat on any number of threads,
// drawing (discs, upres points, strands, surfaces), the GPU particles' colliders, VFX hooks and
// the grains.place, grains.state, grains.check and grains.preview commands.

#include "devices.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/grains.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/grains.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/vfx.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace command = slash::command;
namespace json = slash::json;
namespace scene3d = slash::scene3d;
namespace world = slash::world;
using slash::Vec3f;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

constexpr std::string_view kSand = R"({"format": 1, "name": "Sand", "grain_radius": 0.05,
    "friction": 0.6})";

constexpr std::string_view kBrick = R"({"format": 1, "name": "Brick", "grain_radius": 0.05,
    "glue": {"reach": 1.5}, "attachment": {"start": "dormant"}})";

constexpr std::string_view kSand2D = R"({"format": 1, "name": "Sand", "space": "2d",
    "grain_radius": 4})";

constexpr std::string_view kClay = R"({"format": 1, "name": "Clay", "grain_radius": 0.05,
    "glue": {"reach": 1.5}, "attachment": {"start": "dormant"},
    "look": {"color": [1, 1, 1, 1], "color_jitter": 0, "surface": true}})";

constexpr std::string_view kCrate = R"({"format": 1,
    "materials": {"wood": {"albedo_color": [0.6, 0.4, 0.2, 1]}},
    "parts": [{"name": "crate", "shape": "box", "size": [0.6, 0.4, 0.4], "material": "wood"}]})";

// A box a meter wide as grains fill it, its texture coordinates each corner's x and y plus a half.
world::GrainsVolume uv_box() {
    const scene3d::MeshData mesh = scene3d::box_mesh(world::BoxGeometry{});
    world::GrainsVolume out;
    for (const slash::render::Vertex3D& v : mesh.vertices) {
        out.positions.push_back({v.position[0], v.position[1], v.position[2]});
        out.uvs.push_back({v.position[0] + 0.5F, v.position[1] + 0.5F});
    }
    out.indices = mesh.indices;
    return out;
}

// A world with files in memory and every canvas system.
struct Scene {
    std::map<std::string, std::string, std::less<>> files;
    asset::Assets assets{asset::FileSource{
        .read = [this](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::nullopt;
            }
            return asset::FileStamp{.modified = 1, .size = it->second.size()};
        }}};
    world::ComponentRegistry components;
    world::World world{components};
    std::vector<world::Event> events;

    Scene() {
        world::register_builtin_components(components);
        files["sand.grains.json"] = std::string(kSand);
        files["brick.grains.json"] = std::string(kBrick);
        files["sand2d.grains.json"] = std::string(kSand2D);
        canvas::install(world, assets);
        world.set_event_listener([this](const world::Event& event) { events.push_back(event); });
    }

    entt::entity create(std::string_view id, std::string_view components_json) {
        const entt::entity entity = world.create(id).value();
        const json::Value values = parse(components_json);
        for (const auto& [name, fields] : values.as_object()) {
            std::string path;
            const auto assigned = components.find(name)->assign(world, entity, fields, path);
            REQUIRE_MESSAGE(assigned.ok(), (assigned.ok() ? "" : assigned.error().message));
        }
        return entity;
    }

    void step(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            world.step(1.0 / 60.0);
        }
    }

    [[nodiscard]] const world::Grains& grains(std::string_view id) const {
        const world::Grains* found = world::grains_of(world, world.find(id));
        REQUIRE(found != nullptr);
        return *found;
    }

    [[nodiscard]] int count(std::string_view kind) const {
        return static_cast<int>(
            std::ranges::count_if(events, [&](const world::Event& e) { return e.kind == kind; }));
    }
};

float extent(const world::Grains& grains, int axis, bool high) {
    float out = high ? -1e30F : 1e30F;
    for (const Vec3f& p : grains.position) {
        const float v = axis == 0 ? p.x : (axis == 1 ? p.y : p.z);
        out = high ? std::max(out, v) : std::min(out, v);
    }
    return out;
}

float closest_pair(const world::Grains& grains) {
    float best = 1e30F;
    for (std::size_t i = 0; i < grains.size(); ++i) {
        for (std::size_t j = i + 1; j < grains.size(); ++j) {
            const Vec3f d = grains.position[i] - grains.position[j];
            best = std::min(best, std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z)));
        }
    }
    return best;
}

// A project on disk opened in a command session, for drawing through frame.capture.
struct Project {
    std::string root;
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    Project(std::string name, std::string_view entities) : root(std::move(name)) {
        std::filesystem::remove_all(root);
        REQUIRE(slash::platform::create_directories(root).ok());
        REQUIRE(slash::platform::write_file(root + "/sand.grains.json", kSand).ok());
        REQUIRE(slash::platform::write_file(root + "/sand2d.grains.json", kSand2D).ok());
        REQUIRE(slash::platform::write_file(root + "/clay.grains.json", kClay).ok());
        REQUIRE(slash::platform::write_file(root + "/crate.model.json", kCrate).ok());
        REQUIRE(slash::platform::write_file(root + "/main.scene.json",
                                            R"({"format": 1, "entities": {)" +
                                                std::string(entities) + "}}")
                    .ok());
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        session = std::make_unique<command::Session>(components, commands, std::move(options));
        ok("scene.open", R"({"path": "main.scene.json"})");
    }
    Project(const Project&) = delete;
    Project& operator=(const Project&) = delete;
    Project(Project&&) = delete;
    Project& operator=(Project&&) = delete;
    ~Project() {
        session.reset();
        std::filesystem::remove_all(root);
    }

    json::Value ok(std::string_view name, std::string_view params = "{}") {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }

    void steps(int ticks) const {
        for (int i = 0; i < ticks; ++i) {
            session->world().step(1.0 / 60.0);
        }
    }
};

} // namespace

TEST_CASE("grains: recipes take their space's defaults, and validation finds bad fields") {
    const auto sand = world::parse_grains(parse(kSand));
    REQUIRE(sand.ok());
    CHECK_FALSE(sand.value().flat);
    CHECK(sand.value().friction == doctest::Approx(0.6F));
    CHECK(sand.value().glue_reach == doctest::Approx(0.0F));
    CHECK(sand.value().start == world::GrainPhase::Free);

    const auto brick = world::parse_grains(parse(kBrick));
    REQUIRE(brick.ok());
    CHECK(brick.value().glue_reach == doctest::Approx(1.5F));
    CHECK(brick.value().start == world::GrainPhase::Dormant);

    const auto flat = world::parse_grains(parse(kSand2D));
    REQUIRE(flat.ok());
    CHECK(flat.value().flat);
    CHECK(flat.value().radius == doctest::Approx(4.0F));

    const auto errors = world::validate_grains(parse(
        R"({"format": 1, "packing": "random", "iterations": 40, "glue": {"break": -1},
            "attachment": {"start": "asleep"}})"));
    std::vector<std::string> paths;
    for (const auto& error : errors) {
        paths.push_back(error.path);
    }
    CHECK(std::ranges::find(paths, "/packing") != paths.end());
    CHECK(std::ranges::find(paths, "/iterations") != paths.end());
    CHECK(std::ranges::find(paths, "/glue/break") != paths.end());
    CHECK(std::ranges::find(paths, "/attachment/start") != paths.end());
    CHECK(world::is_grains_path("ground/sand.grains.json"));
    CHECK_FALSE(world::is_grains_path("sand.json"));

    Scene scene;
    scene.files["mud.grains.json"] =
        R"({"format": 1, "extends": "sand.grains.json", "clumping": 0.3})";
    const auto mud =
        world::load_grains(scene.world, "mud.grains.json", parse(R"({"friction": 0.9})"));
    REQUIRE(mud.ok());
    CHECK(mud.value()->clumping == doctest::Approx(0.3F));
    CHECK(mud.value()->friction == doctest::Approx(0.9F)); // the override over sand's
    CHECK_FALSE(world::load_grains(scene.world, "missing.grains.json").ok());
}

TEST_CASE("grains: hex packing fills more grains than cubic, and glue links neighbors") {
    world::GrainsRecipe recipe;
    recipe.radius = 0.5F;
    world::Grains cubic;
    world::fill_grains(recipe, cubic, world::GrainsShape::Box, {4.0F, 4.4F, 4.4F}, {}, 1);
    CHECK(cubic.size() == 64);
    CHECK(cubic.links.empty());
    recipe.hex = true;
    world::Grains hex;
    world::fill_grains(recipe, hex, world::GrainsShape::Box, {4.0F, 4.4F, 4.4F}, {}, 1);
    CHECK(hex.size() == 88); // 25 rows 0.87 apart, every other one a grain short
    CHECK(hex.size() > cubic.size());
    // A sphere keeps the grains within its radius.
    recipe.hex = false;
    recipe.glue_reach = 1.0F;
    world::Grains ball;
    world::fill_grains(recipe, ball, world::GrainsShape::Sphere, {4.0F, 0.0F, 0.0F}, {}, 1);
    CHECK(ball.size() < 64);
    CHECK(ball.size() > 20);
    for (const Vec3f& p : ball.position) {
        CHECK(std::sqrt((p.x * p.x) + (p.y * p.y) + (p.z * p.z)) <= 2.0F + 0.02F);
    }
    // Reach 1 links face neighbors only, each link its rest length a spacing.
    REQUIRE_FALSE(ball.links.empty());
    for (const world::GrainLink& link : ball.links) {
        CHECK(link.rest == doctest::Approx(1.0F).epsilon(0.03));
    }
    CHECK(ball.intact_links() == ball.links.size());
}

TEST_CASE("grains: sand falls into its box, rests on the floor and doesn't pass through itself") {
    Scene scene;
    scene.create("pit", R"({"Transform3D": {"position": [0, 1, 0]},
        "Grains3D": {"recipe": "sand.grains.json", "fill_size": [0.4, 0.4, 0.4],
                     "bounds_size": [1, 2, 1]}})");
    scene.step(1);
    const std::size_t count = scene.grains("pit").size();
    CHECK(count == 4 * 4 * 4);
    scene.step(120);
    const auto& sand = scene.grains("pit");
    CHECK(sand.size() == count);
    // On the floor a meter below the pit's middle, grains a radius above it.
    CHECK(extent(sand, 1, false) == doctest::Approx(0.05F).epsilon(0.05));
    CHECK(closest_pair(sand) > 0.08F);
    for (const Vec3f& v : sand.velocity) {
        CHECK(std::abs(v.y) < 0.5F);
    }
}

TEST_CASE("grains: friction keeps a column of sand standing taller than slippery grains") {
    const auto spread = [](std::string_view recipe) {
        Scene scene;
        scene.files["slick.grains.json"] = R"({"format": 1, "grain_radius": 0.05, "friction": 0})";
        scene.create("pit", std::string(R"({"Transform3D": {"position": [0, 0.5, 0]},
            "Grains3D": {"recipe": ")") +
                                std::string(recipe) +
                                R"(", "fill_size": [0.3, 1, 0.3], "bounds_size": [3, 1, 3]}})");
        scene.step(150);
        return extent(scene.grains("pit"), 1, true);
    };
    const float rough = spread("sand.grains.json");
    const float slick = spread("slick.grains.json");
    CHECK(rough > slick + 0.05F);
}

TEST_CASE("grains: a glued body holds together as it lands; a blast tears weak glue and says "
          "so") {
    Scene scene;
    scene.files["block.grains.json"] =
        R"({"format": 1, "grain_radius": 0.05, "glue": {"reach": 1.5}})";
    scene.files["crumb.grains.json"] = R"({"format": 1, "grain_radius": 0.05,
        "glue": {"reach": 1.5, "break": 0.05}, "attachment": {"start": "attached"}})";
    scene.create("block", R"({"Transform3D": {"position": [0, 1.5, 0]},
        "Grains3D": {"recipe": "block.grains.json", "fill_size": [0.4, 0.4, 0.4],
                     "bounds_size": [1, 3, 1]}})");
    scene.create("crumb", R"({"Transform3D": {"position": [3, 1, 0]},
        "Grains3D": {"recipe": "crumb.grains.json", "fill_size": [0.4, 0.4, 0.4]}})");
    scene.step(1);
    const std::size_t links = scene.grains("block").links.size();
    REQUIRE(links > 0);
    scene.step(120);
    const auto& block = scene.grains("block");
    CHECK(block.intact_links() == links);
    // Still a block about 0.4 tall, on the floor.
    CHECK(extent(block, 1, true) - extent(block, 1, false) == doctest::Approx(0.3F).epsilon(0.15));
    // A blast in the crumb's middle frees its grains and throws them apart.
    const auto& crumb = scene.grains("crumb");
    CHECK(crumb.intact_links() == crumb.links.size());
    const auto hit =
        world::wake_grains_area(scene.world, slash::Vec3{3.0F, 1.0F, 0.0F}, 1.0F, false, 3.0F);
    REQUIRE(hit.size() == 1);
    CHECK(hit[0].second == crumb.size());
    scene.step(5);
    CHECK(crumb.intact_links() < crumb.links.size());
    CHECK(scene.count("grains_torn") > 0);
    CHECK(std::ranges::count(crumb.wounded, std::uint8_t{1}) > 0);
}

TEST_CASE("grains: plastic glue keeps the length it is stretched to") {
    world::GrainsRecipe recipe;
    recipe.radius = 0.05F;
    recipe.glue_reach = 1.0F;
    recipe.plasticity = 200.0F;
    recipe.yield = 0.05F;
    recipe.gravity_scale = 0.0F;
    world::Grains pair;
    pair.add({0.0F, 0.0F, 0.0F}, {}, world::GrainPhase::Free, 0.0F);
    pair.add({0.1F, 0.0F, 0.0F}, {}, world::GrainPhase::Free, 0.0F);
    pair.glue(0.11F, false);
    REQUIRE(pair.links.size() == 1);
    // Pulled apart to 0.15: the glue gives, keeping most of the stretch past its yield.
    pair.position[1].x = 0.15F;
    world::GrainsStepInputs inputs;
    inputs.gravity = {};
    (void)world::step_grains(recipe, pair, inputs);
    CHECK(pair.links[0].rest > 0.12F);
    CHECK_FALSE(pair.links[0].broken);
}

TEST_CASE("grains: a dormant wall rides its entity until an activator, damage or infection wakes "
          "it") {
    Scene scene;
    const entt::entity wall = scene.create("wall", R"({"Transform3D": {"position": [0, 1, 0]},
        "Grains3D": {"recipe": "brick.grains.json", "fill_size": [1, 0.6, 0.2]}})");
    scene.step(30);
    const auto& bricks = scene.grains("wall");
    const std::size_t count = bricks.size();
    CHECK(bricks.count(world::GrainPhase::Dormant) == count);
    // Held in the air, not fallen.
    CHECK(extent(bricks, 1, false) > 0.7F);
    // Moved, it carries its grains.
    scene.world.ecs().patch<world::Transform3D>(wall,
                                                [](world::Transform3D& t) { t.position.x = 2.0F; });
    scene.step(1);
    CHECK(extent(bricks, 0, false) > 1.4F);

    // An activator at its bottom corner wakes the grains in its sphere, which fall.
    scene.create("hammer", R"({"Transform3D": {"position": [2.5, 0.7, 0]},
        "GrainsActivator3D": {"radius": 0.2}})");
    scene.step(1);
    const std::size_t woke = bricks.count(world::GrainPhase::Free);
    CHECK(woke > 0);
    CHECK(woke < count);
    CHECK(scene.count("grains_woke") == 1);
    scene.world.destroy(scene.world.find("hammer"));
    scene.step(30);
    CHECK(extent(bricks, 1, false) < 0.5F);

    // Damage wakes the grains near where it hits.
    const auto hit =
        world::wake_grains_area(scene.world, slash::Vec3{1.5F, 1.0F, 0.0F}, 0.15F, false, 1.0F);
    REQUIRE(hit.size() == 1);
    CHECK(hit[0].second > 0);
}

TEST_CASE("grains: infection spreads waking through glue until the body is awake") {
    Scene scene;
    scene.files["rot.grains.json"] = R"({"format": 1, "grain_radius": 0.05,
        "glue": {"reach": 1.5}, "attachment": {"start": "dormant"}, "infection": 20,
        "gravity_scale": 0})";
    scene.create("log", R"({"Transform3D": {}, "Grains3D": {"recipe": "rot.grains.json",
        "fill_size": [1, 0.2, 0.2]}})");
    scene.step(1);
    auto* grains = world::grains_of_mut(scene.world, scene.world.find("log"));
    REQUIRE(grains != nullptr);
    const std::size_t count = grains->size();
    REQUIRE(world::wake_grains(*grains, grains->position[0], 0.01F, world::GrainPhase::Free, 0.0F,
                               false) == 1);
    scene.step(10);
    const std::size_t early = grains->count(world::GrainPhase::Free);
    CHECK(early > 1);
    CHECK(early < count);
    scene.step(120);
    CHECK(grains->count(world::GrainPhase::Free) == count);
}

TEST_CASE("grains: attached grains follow their place on a spring until pulled too far") {
    Scene scene;
    scene.files["flesh.grains.json"] = R"({"format": 1, "grain_radius": 0.05,
        "glue": {"reach": 1.5, "stiffness": 0.3}, "attachment": {"start": "attached",
        "stiffness": 0.5, "break": 0.3}, "gravity_scale": 0})";
    scene.create("bone", R"({"Transform3D": {"position": [0, 1, 0]}})");
    scene.create("meat", R"({"Transform3D": {"position": [0, 1, 0]},
        "Grains3D": {"recipe": "flesh.grains.json", "fill_size": [0.3, 0.3, 0.3],
                     "attach_to": "bone"}})");
    scene.step(10);
    const auto& meat = scene.grains("meat");
    CHECK(meat.count(world::GrainPhase::Attached) == meat.size());
    // The bone moves a little: the meat follows.
    const entt::entity bone = scene.world.find("bone");
    scene.world.ecs().patch<world::Transform3D>(bone,
                                                [](world::Transform3D& t) { t.position.x = 0.1F; });
    scene.step(30);
    CHECK(extent(meat, 0, false) > -0.1F);
    CHECK(meat.count(world::GrainPhase::Attached) == meat.size());
    // The bone jumps far: the attachments break and the meat stays behind.
    scene.world.ecs().patch<world::Transform3D>(bone,
                                                [](world::Transform3D& t) { t.position.x = 5.0F; });
    scene.step(2);
    CHECK(meat.count(world::GrainPhase::Free) == meat.size());
    CHECK(scene.count("grains_detached") > 0);
    CHECK(extent(meat, 0, true) < 1.0F);
}

TEST_CASE("grains: 2D grains stay at z 0 and fall down the screen") {
    Scene scene;
    scene.create("pit", R"({"Transform2D": {"position": [100, 100]},
        "Grains2D": {"recipe": "sand2d.grains.json", "fill_size": [40, 40],
                     "bounds_size": [200, 200]}})");
    scene.step(60);
    const auto& sand = scene.grains("pit");
    CHECK(sand.size() == 25);
    for (const Vec3f& p : sand.position) {
        CHECK(p.z == 0.0F);
    }
    // Fallen to the pit's floor, 100 px below its middle (y down).
    CHECK(extent(sand, 1, true) == doctest::Approx(196.0F).epsilon(0.01));
    // A 3D recipe on a Grains2D says so.
    scene.create("wrong", R"({"Transform2D": {}, "Grains2D": {"recipe": "sand.grains.json",
        "fill_size": [40, 40]}})");
    scene.step(1);
    CHECK(scene.count("grains_failed") == 1);
}

TEST_CASE("grains: steps come out the same on any number of threads") {
    const auto run = [](int threads) {
        slash::jobs::Pool pool(threads);
        Scene scene;
        scene.world.set_pool(pool);
        scene.files["mud.grains.json"] = R"({"format": 1, "grain_radius": 0.05,
            "glue": {"reach": 1.5, "break": 0.2, "plasticity": 2}, "clumping": 0.2})";
        scene.create("pit", R"({"Transform3D": {},
            "Grains3D": {"recipe": "mud.grains.json", "fill_size": [0.8, 0.8, 0.8],
                         "bounds_size": [1.2, 3, 1.2]}})");
        scene.step(30);
        return scene.grains("pit").position;
    };
    const auto one = run(0);
    const auto many = run(4);
    REQUIRE(one.size() == many.size());
    REQUIRE(one.size() > 256); // enough to split over the pool
    CHECK(std::memcmp(one.data(), many.data(), one.size() * sizeof(Vec3f)) == 0);
}

TEST_CASE("grains: upres draws more, smaller points between glued grains; strands show stretched "
          "glue") {
    auto parsed = world::parse_grains(parse(R"({"format": 1, "grain_radius": 0.05,
        "glue": {"reach": 1.5}, "look": {"upres": 4, "strands": true, "strand_width": 0.5}})"));
    REQUIRE(parsed.ok());
    const world::GrainsRecipe& recipe = parsed.value();
    CHECK(recipe.upres == 4);
    CHECK(recipe.strands);
    CHECK(world::validate_grains(parse(R"({"format": 1, "look": {"upres": 9}})")).size() == 1);
    world::Grains grains;
    world::fill_grains(recipe, grains, world::GrainsShape::Box, {0.4F, 0.4F, 0.4F}, {}, 1);
    REQUIRE(grains.size() == 64);
    std::vector<world::GrainDrawPoint> points;
    world::grain_draw_points(recipe, grains, points);
    CHECK(points.size() == 256);
    // Each point is smaller, so the four keep a grain's bulk: 2.3 radii across over cbrt(4).
    CHECK(points[0].size == doctest::Approx(0.115F / std::cbrt(4.0F)));
    // The extra points lie between a grain and its glued neighbors, inside the body.
    for (const world::GrainDrawPoint& point : points) {
        const Vec3f d = point.position - grains.position[point.grain];
        CHECK(std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z)) < 0.075F);
        CHECK(std::abs(point.position.x) < 0.2F);
    }
    // At rest nothing is stretched: no strands.
    std::vector<world::GrainStrand> strands;
    world::grain_strands(recipe, grains, strands);
    CHECK(strands.empty());
    // Pull the top layer up 5 cm: the glue to the layer below stretches into strands.
    const float top = extent(grains, 1, true);
    for (Vec3f& p : grains.position) {
        if (p.y > top - 0.01F) {
            p.y += 0.05F;
        }
    }
    world::grain_strands(recipe, grains, strands);
    CHECK(strands.size() >= 16);
    CHECK(strands[0].width == doctest::Approx(0.05F));
    // Torn glue draws no strand and no points along it.
    for (world::GrainLink& link : grains.links) {
        link.broken = true;
    }
    world::grain_strands(recipe, grains, strands);
    CHECK(strands.empty());

    // As quads facing the camera down -z: one per point and strand, every normal toward it.
    for (world::GrainLink& link : grains.links) {
        link.broken = false;
    }
    std::vector<slash::render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    scene3d::grain_quads(recipe, grains, {1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {}, vertices,
                         indices);
    world::grain_strands(recipe, grains, strands);
    CHECK(vertices.size() == (256 + strands.size()) * 4);
    CHECK(indices.size() == (256 + strands.size()) * 6);
    CHECK(std::ranges::all_of(vertices,
                              [](const slash::render::Vertex3D& v) { return v.normal[2] > 0.5F; }));
    // Sand's color, shaded a little each.
    CHECK(vertices[0].rgba[0] > 170);
    CHECK(vertices[0].rgba[2] < 130);
}

TEST_CASE("grains: a Grains3D draws as one mesh and a Grains2D in its colors") {
    const auto meshes = [](Project& project) {
        // A count of none is left out.
        json::Value captured = project.ok("frame.capture", R"({"points": [[0, 0]]})");
        const json::Value* found = captured["drawn"].find("meshes");
        return found != nullptr ? found->as_int() : std::int64_t{0};
    };
    Project bare("grains_bare_project", R"("camera": {"components": {
        "Transform3D": {"position": [0, 0, 3]}, "Camera3D": {"current": true}}})");
    const std::int64_t alone = meshes(bare);
    Project sandy("grains_3d_project", R"("camera": {"components": {
        "Transform3D": {"position": [0, 0, 3]}, "Camera3D": {"current": true}}},
      "pit": {"components": {"Transform3D": {}, "Grains3D": {"recipe": "sand.grains.json",
        "fill_size": [0.4, 0.4, 0.4], "bounds_size": [1, 1, 1]}}})");
    sandy.steps(1);
    CHECK(meshes(sandy) == alone + 1);
    // Hidden, it draws nothing.
    sandy.ok("component.set", R"({"id": "pit", "components": {"Grains3D": {"visible": false}}})");
    CHECK(meshes(sandy) == alone);

    Project flat("grains_2d_project", R"("pit": {"components": {
        "Transform2D": {"position": [80, 40]}, "Grains2D": {"recipe": "sand2d.grains.json",
        "fill_size": [40, 40], "bounds_size": [80, 80]}}})");
    flat.steps(1);
    json::Value captured = flat.ok("frame.capture", R"({"points": [[80, 40], [10, 10]]})");
    const json::Value& sand = captured["colors"].as_array()[0];
    CHECK(sand.as_array()[0].as_double() > 0.6);
    CHECK(sand.as_array()[2].as_double() < 0.55);
    // Away from the pile, the clear color.
    CHECK(captured["colors"].as_array()[1].as_array()[0].as_double() < 0.4);
}

TEST_CASE("grains: a model's volume fills with grains that keep its texture coordinates") {
    auto parsed = world::parse_grains(parse(kBrick));
    REQUIRE(parsed.ok());
    const world::GrainsRecipe& recipe = parsed.value();
    world::Grains block;
    world::fill_grains_volume(recipe, block, uv_box(), {}, 1);
    // Ten a side in a meter box, none outside it.
    CHECK(block.size() == 1000);
    CHECK(extent(block, 0, true) < 0.5F);
    CHECK(extent(block, 2, false) > -0.5F);
    REQUIRE(block.uv.size() == block.size());
    // A grain by the front face takes the coordinates of the point on it in front of it.
    for (std::size_t i = 0; i < block.size(); ++i) {
        const Vec3f p = block.position[i];
        if (p.z > 0.44F && std::abs(p.x) < 0.3F && std::abs(p.y) < 0.3F) {
            CHECK(block.uv[i].x == doctest::Approx(p.x + 0.5F).epsilon(0.001));
            CHECK(block.uv[i].y == doctest::Approx(p.y + 0.5F).epsilon(0.001));
        }
    }
    // A sphere's volume holds about as many grains as its volume over a grain's cube.
    scene3d::Model ball;
    const scene3d::MeshData sphere = scene3d::sphere_mesh(world::SphereGeometry{});
    scene3d::ModelSurface surface;
    surface.vertices = sphere.vertices;
    surface.indices = sphere.indices;
    scene3d::ModelMesh mesh;
    mesh.name = "ball";
    mesh.surfaces.push_back(std::move(surface));
    ball.meshes.push_back(std::move(mesh));
    scene3d::ModelPart part;
    part.node = "ball";
    ball.parts.push_back(std::move(part));
    const world::GrainsVolume round = scene3d::grains_volume(ball);
    CHECK(round.uvs.size() == round.positions.size());
    world::Grains filled;
    world::fill_grains_volume(recipe, filled, round, {}, 1);
    const double expected = 4.0 / 3.0 * 3.14159265 * 0.125 / 0.001;
    CHECK(static_cast<double>(filled.size()) > expected * 0.85);
    CHECK(static_cast<double>(filled.size()) < expected * 1.1);
    // In 2D, an outline: a right triangle holds about half its box.
    auto flat = world::parse_grains(parse(kSand2D));
    REQUIRE(flat.ok());
    world::Grains wedge;
    world::fill_grains_volume(
        flat.value(), wedge,
        world::GrainsVolume{
            .positions = {{0.0F, 0.0F, 0.0F}, {80.0F, 0.0F, 0.0F}, {0.0F, 80.0F, 0.0F}},
            .uvs = {},
            .indices = {}},
        {}, 1);
    CHECK(wedge.size() > 40);
    CHECK(wedge.size() < 60);
    for (const Vec3f& p : wedge.position) {
        CHECK(p.x + p.y < 80.0F);
    }
}

TEST_CASE("grains: a surface wraps a glued body and its torn-off pieces apart") {
    auto parsed = world::parse_grains(parse(kClay));
    REQUIRE(parsed.ok());
    const world::GrainsRecipe& recipe = parsed.value();
    CHECK(recipe.surface);
    world::Grains grains;
    world::fill_grains(recipe, grains, world::GrainsShape::Box, {0.4F, 0.4F, 0.4F}, {}, 1);
    std::vector<slash::render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    scene3d::grain_surface(recipe, grains, {}, vertices, indices);
    REQUIRE_FALSE(vertices.empty());
    REQUIRE(indices.size() % 3 == 0);
    CHECK(std::ranges::all_of(indices, [&](std::uint32_t k) { return k < vertices.size(); }));
    // Round the block, a little outside its grains, every normal pointing out.
    std::size_t outward = 0;
    for (const slash::render::Vertex3D& v : vertices) {
        const Vec3f p{v.position[0], v.position[1], v.position[2]};
        const float out = std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)});
        CHECK(out > 0.15F);
        CHECK(out < 0.3F);
        outward += (p.x * v.normal[0]) + (p.y * v.normal[1]) + (p.z * v.normal[2]) > 0.0F ? 1U : 0U;
    }
    CHECK(outward == vertices.size());
    // Faces wound clockwise seen from outside: each triangle's normal by its corners points
    // against its corners' normals (the few with no area aside).
    std::size_t clockwise = 0;
    std::size_t flat = 0;
    for (std::size_t k = 0; k < indices.size(); k += 3) {
        const auto& a = vertices[indices[k]].position;
        const auto& b = vertices[indices[k + 1]].position;
        const auto& c = vertices[indices[k + 2]].position;
        const Vec3f ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        const Vec3f ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const Vec3f n{(ab.y * ac.z) - (ab.z * ac.y), (ab.z * ac.x) - (ab.x * ac.z),
                      (ab.x * ac.y) - (ab.y * ac.x)};
        const auto& na = vertices[indices[k]].normal;
        const auto& nb = vertices[indices[k + 1]].normal;
        const auto& nc = vertices[indices[k + 2]].normal;
        const float along = (n.x * (na[0] + nb[0] + nc[0])) + (n.y * (na[1] + nb[1] + nc[1])) +
                            (n.z * (na[2] + nb[2] + nc[2]));
        if ((n.x * n.x) + (n.y * n.y) + (n.z * n.z) < 1e-12F) {
            ++flat;
        } else {
            clockwise += along < 0.0F ? 1U : 0U;
        }
    }
    CHECK(clockwise + flat == indices.size() / 3);
    CHECK(flat < indices.size() / 30);
    // White grains, white surface.
    CHECK(vertices[0].rgba[0] == 255);
    // A piece moved a meter off makes a surface of its own there.
    const std::size_t alone = vertices.size();
    grains.add({1.0F, 0.0F, 0.0F}, {}, world::GrainPhase::Free, 0.0F);
    scene3d::grain_surface(recipe, grains, {}, vertices, indices);
    CHECK(vertices.size() > alone);
    CHECK(std::ranges::any_of(
        vertices, [](const slash::render::Vertex3D& v) { return v.position[0] > 0.9F; }));
    CHECK(std::ranges::none_of(vertices, [](const slash::render::Vertex3D& v) {
        return v.position[0] > 0.5F && v.position[0] < 0.85F;
    }));
}

TEST_CASE("grains: a Grains3D fills its model and draws as one surface") {
    Project project("grains_model_project", R"("camera": {"components": {
        "Transform3D": {"position": [0, 0, 3]}, "Camera3D": {"current": true}}},
      "crate": {"components": {"Transform3D": {"position": [0, 1, 0]},
        "Grains3D": {"recipe": "clay.grains.json", "shape": "model",
                     "model": "crate.model.json"}}})");
    project.steps(1);
    const world::Grains* crate =
        world::grains_of(project.session->world(), project.session->world().find("crate"));
    REQUIRE(crate != nullptr);
    // 6 by 4 by 4 grains in the 0.6 by 0.4 by 0.4 box, a meter up.
    CHECK(crate->size() == 96);
    CHECK(crate->count(world::GrainPhase::Dormant) == 96);
    CHECK(extent(*crate, 1, false) > 0.8F);
    json::Value captured = project.ok("frame.capture", R"({"points": [[0, 0]]})");
    CHECK(captured["drawn"]["meshes"].as_int() == 1);
    // A model that isn't there says so.
    project.ok("entity.create", R"({"id": "ghost", "components": {"Transform3D": {},
        "Grains3D": {"recipe": "clay.grains.json", "shape": "model", "model": "no.model.json"}}})");
    project.steps(1);
    const world::Grains* ghost =
        world::grains_of(project.session->world(), project.session->world().find("ghost"));
    CHECK((ghost == nullptr || ghost->size() == 0));
}

TEST_CASE("grains: the GPU particles' colliders hold falling grains up") {
    Scene scene;
    scene.create("table", R"({"Transform3D": {"position": [0, 0, 0]},
        "ParticleColliderBox3D": {"size": [2, 0.2, 2]}})");
    scene.create("ball", R"({"Transform3D": {"position": [3, 0, 0]},
        "ParticleColliderSphere3D": {"radius": 0.5}})");
    scene.create("pile", R"({"Transform3D": {"position": [0, 0.8, 0]},
        "Grains3D": {"recipe": "sand.grains.json", "fill_size": [0.3, 0.3, 0.3]}})");
    scene.create("drop", R"({"Transform3D": {"position": [3, 1.2, 0]},
        "Grains3D": {"recipe": "sand.grains.json", "fill_size": [0.1, 0.1, 0.1]}})");
    scene.step(90);
    // On the table's top (0.1), a radius up, and not through it.
    const auto& pile = scene.grains("pile");
    CHECK(extent(pile, 1, false) == doctest::Approx(0.15F).epsilon(0.1));
    CHECK(pile.contacts > 0);
    // Grains dropped on the ball stay outside it.
    for (const Vec3f& p : scene.grains("drop").position) {
        const Vec3f d = p - Vec3f{3.0F, 0.0F, 0.0F};
        CHECK(std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z)) > 0.5F);
    }
}

TEST_CASE("grains: a recipe's vfx hooks play where its glue tears") {
    Scene scene;
    scene.files["fx/dust.vfx.json"] = R"({"format": 1, "dimension": "3d", "duration": 0.5,
        "layers": [{"name": "dust", "components": {"Emitter3D": {"amount": 8}}}]})";
    scene.files["crumb.grains.json"] = R"({"format": 1, "grain_radius": 0.05,
        "glue": {"reach": 1.5, "break": 0.05}, "attachment": {"start": "attached"},
        "vfx": {"grains_torn": "fx/dust.vfx.json"}})";
    const entt::entity crumb = scene.create("crumb", R"({"Transform3D": {"position": [3, 1, 0]},
        "Grains3D": {"recipe": "crumb.grains.json", "fill_size": [0.4, 0.4, 0.4]}})");
    scene.step(1);
    REQUIRE(world::vfx_hooks_of(scene.world, crumb).size() == 1);
    world::wake_grains_area(scene.world, slash::Vec3{3.0F, 1.0F, 0.0F}, 1.0F, false, 3.0F);
    scene.step(4);
    REQUIRE(scene.count("grains_torn") > 0);
    const entt::entity dust = scene.world.find("crumb_grains_torn");
    REQUIRE((dust != entt::null));
    const auto& ecs = scene.world.ecs();
    CHECK(ecs.get<const world::VisualEffect3D>(dust).recipe == "fx/dust.vfx.json");
    // At the torn glue's middle, near the blast, not at the entity's origin.
    CHECK(ecs.get<const world::Transform3D>(dust).position.x == doctest::Approx(3.0).epsilon(0.1));
}

TEST_CASE("grains: place, state, check and preview through commands") {
    Project project("grains_commands_project", R"("camera": {"components": {
        "Transform3D": {"position": [0, 0, 3]}, "Camera3D": {"current": true}}})");
    json::Value placed = project.ok("grains.place", R"({"recipe": "clay.grains.json", "id": "wall",
        "at": [0, 1, 0], "fill": [0.4, 0.4, 0.4]})");
    CHECK(placed["id"].as_string() == "wall");
    CHECK(placed["space"].as_string() == "3d");
    CHECK(placed["grains"].as_int() == 64);
    CHECK(placed["links"].as_int() > 64);
    CHECK(placed["mass"].as_double() > 0.0);
    // The count it said is the count it fills.
    project.steps(1);
    json::Value state = project.ok("grains.state", R"({"ids": ["wall"], "points": 4})");
    CHECK(state["grains"]["wall"]["grains"].as_int() == 64);
    CHECK(state["grains"]["wall"]["dormant"].as_int() == 64);
    CHECK(state["grains"]["wall"]["torn"].as_int() == 0);
    CHECK(state["grains"]["wall"]["points"].as_array().size() == 4);
    // A model fills too; 2D grains take a polygon, not a model.
    placed = project.ok("grains.place",
                        R"({"recipe": "clay.grains.json", "shape": "model",
                            "model": "crate.model.json", "at": [2, 1, 0]})");
    CHECK(placed["id"].as_string() == "clay");
    CHECK(placed["grains"].as_int() == 96);
    const command::Reply bad = project.session->call(
        "grains.place", parse(R"({"recipe": "sand2d.grains.json", "shape": "model",
                                   "model": "crate.model.json"})"));
    CHECK_FALSE(bad.ok);
    placed = project.ok("grains.place", R"({"recipe": "sand2d.grains.json", "shape": "polygon",
        "polygon": [[0, 0], [40, 0], [0, 40]]})");
    CHECK(placed["space"].as_string() == "2d");
    CHECK(placed["grains"].as_int() == 10);

    // A loose block of sand spreads; glued clay holds its shape and its glue.
    json::Value sand = project.ok("grains.check", R"({"recipe": "sand.grains.json"})");
    json::Value clay = project.ok("grains.check", R"({"recipe": "clay.grains.json"})");
    json::Value sand_stage = sand["recipes"]["sand.grains.json"]["stage"];
    json::Value clay_stage = clay["recipes"]["clay.grains.json"]["stage"];
    CHECK(sand["recipes"]["sand.grains.json"]["glued"].as_bool() == false);
    CHECK(clay_stage["held"].as_double() == doctest::Approx(1.0));
    CHECK(clay_stage["height"].as_double() > sand_stage["height"].as_double());
    // The world's bodies are checked: an activator naming no body says what it meant.
    project.ok("entity.create", R"({"id": "hammer", "components": {"Transform3D": {},
        "GrainsActivator3D": {"grains": "wal"}}})");
    json::Value world_check = project.ok("grains.check", R"({"stage": false})");
    CHECK(world_check["recipes"].as_object().size() == 2);
    REQUIRE(world_check.find("problems") != nullptr);
    CHECK(world_check["problems"].as_array()[0]["id"].as_string() == "hammer");
    CHECK(world_check["problems"].as_array()[0]["error"].as_string().find("\"wall\"") !=
          std::string::npos);

    // A preview samples the stage and draws it.
    json::Value preview =
        project.ok("grains.preview", R"({"recipe": "sand.grains.json", "times": [0.25, 1],
                              "capture": {"at": 1, "size": [64, 48]}})");
    REQUIRE(preview["samples"].as_array().size() == 2);
    CHECK(preview["samples"].as_array()[1]["t"].as_double() == doctest::Approx(1.0));
    CHECK(preview["capture"]["covered"].as_double() > 0.0);
    CHECK(std::filesystem::exists(project.root + "/previews/sand.png"));

    // A capture is taken within the times a preview may sample.
    const command::Reply late = project.session->call(
        "grains.preview",
        parse(R"({"recipe": "sand.grains.json", "capture": {"at": 61, "size": [8, 8]}})"));
    REQUIRE_FALSE(late.ok);
    CHECK(late.message.find("/capture/at") != std::string::npos);
    // A fluid's preview holds its capture to the same times.
    REQUIRE(slash::platform::write_file(project.root + "/water.fluid.json",
                                        R"({"format": 1, "kind": "liquid"})")
                .ok());
    const command::Reply wet = project.session->call(
        "fluid.preview",
        parse(R"({"recipe": "water.fluid.json", "capture": {"at": 61, "size": [8, 8]}})"));
    REQUIRE_FALSE(wet.ok);
    CHECK(wet.message.find("/capture/at") != std::string::npos);
}

TEST_CASE("grains: a solver elsewhere runs big bodies' passes as the CPU does") {
    const auto drop = [](bool elsewhere, std::string_view solver, int& calls) {
        Scene scene;
        scene.files["big.grains.json"] =
            std::string(R"({"format": 1, "grain_radius": 0.05, "friction": 0.5,
                "glue": {"reach": 1.5, "break": 0.4}, "solver": ")") +
            std::string(solver) + R"("})";
        if (elsewhere) {
            world::set_grains_solver(
                scene.world, [&calls](const world::GrainsPasses& passes, std::vector<Vec3f>& out) {
                    ++calls;
                    out.clear();
                    for (const auto& p :
                         slash::render::solve_grains(scene3d::grains_solve_desc(passes))) {
                        out.push_back({p[0], p[1], p[2]});
                    }
                    return true;
                });
        }
        // 16 by 8 by 16 grains: 2048, as many as use the solver.
        scene.create("block", R"({"Transform3D": {"position": [0, 1, 0]},
            "Grains3D": {"recipe": "big.grains.json", "fill_size": [1.6, 0.8, 1.6],
                         "bounds_size": [3, 3, 3]}})");
        scene.step(20);
        return scene.grains("block").position;
    };
    int cpu_calls = 0;
    int twin_calls = 0;
    int skipped_calls = 0;
    const std::vector<Vec3f> cpu = drop(false, "auto", cpu_calls);
    const std::vector<Vec3f> twin = drop(true, "auto", twin_calls);
    const std::vector<Vec3f> skipped = drop(true, "cpu", skipped_calls);
    REQUIRE(cpu.size() == world::kGrainsSolverFrom);
    REQUIRE(twin.size() == cpu.size());
    // Every substep of every tick, two a tick.
    CHECK(twin_calls == 20 * 2);
    // A recipe with solver "cpu" never hands it over, and steps the same bits.
    CHECK(skipped_calls == 0);
    CHECK(skipped == cpu);
    float worst = 0.0F;
    for (std::size_t i = 0; i < cpu.size(); ++i) {
        const Vec3f d = cpu[i] - twin[i];
        worst = std::max({worst, std::abs(d.x), std::abs(d.y), std::abs(d.z)});
    }
    CHECK(worst < 1e-4F);
}

TEST_CASE("grains: GPU devices solve grains' passes as the CPU twin does") {
    // A row of overlapping grains, some glued, one attached, one dormant, in a box.
    slash::render::GrainsSolveDesc desc;
    constexpr std::uint32_t kCount = 300;
    for (std::uint32_t i = 0; i < kCount; ++i) {
        const auto x = static_cast<float>(i % 30) * 0.08F;
        const auto y = static_cast<float>(i / 30) * 0.08F;
        float phase = slash::render::kGrainFree;
        if (i == 7) {
            phase = slash::render::kGrainAttached;
        } else if (i == 11) {
            phase = slash::render::kGrainDormant;
        }
        desc.places.push_back({x, y, 0.01F * static_cast<float>(i % 3), phase});
        desc.fixed.push_back({x, y + 0.01F, 0.0F, 0.0F});
        desc.fixed.push_back({x + 0.05F, y, 0.0F, 0.0F});
    }
    desc.neighbor_counts.assign(kCount, 0);
    desc.neighbors.assign(std::size_t{kCount} * slash::render::kGrainNeighbors, 0);
    for (std::uint32_t i = 0; i < kCount; ++i) {
        for (const std::uint32_t j : {i - 1, i + 1, i - 30, i + 30}) {
            if (j < kCount) {
                desc.neighbors[(i * slash::render::kGrainNeighbors) + desc.neighbor_counts[i]] = j;
                ++desc.neighbor_counts[i];
            }
        }
    }
    desc.link_start.push_back(0);
    for (std::uint32_t i = 0; i < kCount; ++i) {
        if (i + 1 < kCount && i % 4 == 0) {
            desc.link_other.push_back(i + 1);
            desc.link_rest.push_back(i % 8 == 0 ? 0.1F : -1.0F); // every other one torn
        }
        desc.link_start.push_back(static_cast<std::uint32_t>(desc.link_other.size()));
    }
    desc.spacing = 0.1F;
    desc.radius = 0.05F;
    desc.clumping = 0.2F;
    desc.bounded = true;
    desc.place = {{{1, 0, 0, 1}, {0, 1, 0, 0.4F}, {0, 0, 1, 0}}};
    desc.unplace = {{{1, 0, 0, -1}, {0, 1, 0, -0.4F}, {0, 0, 1, 0}}};
    desc.half = {1.0F, 1.0F, 1.0F};
    const std::vector<std::array<float, 4>> twin = slash::render::solve_grains(desc);
    REQUIRE(twin.size() == kCount);
    // The overlapping grains moved apart and into the box (x up to 2 - a radius); the dormant one
    // held still.
    CHECK(twin[11] == desc.places[11]);
    CHECK(std::ranges::all_of(twin, [](const std::array<float, 4>& p) { return p[0] <= 1.951F; }));
    CHECK(twin[0][0] != desc.places[0][0]);
    for (auto& device : slash::test::hardware_devices()) {
        if (!device->gpu_grains()) {
            continue;
        }
        auto solved = device->solve_grains(desc);
        REQUIRE_MESSAGE(solved.ok(), (solved.ok() ? "" : solved.error().message));
        float worst = 0.0F;
        for (std::size_t i = 0; i < kCount; ++i) {
            for (std::size_t c = 0; c < 4; ++c) {
                worst = std::max(worst, std::abs(solved.value()[i].at(c) - twin[i].at(c)));
            }
        }
        CAPTURE(slash::render::backend_name(device->backend()));
        // Metal compiles compute shaders with fast math (approximate divides and square roots), so
        // its places drift further over the passes (1.9e-3 on macOS CI): within a tenth of a
        // radius there, float rounding elsewhere.
        const bool fast_math = device->backend() == slash::render::Backend::Metal;
        CHECK(worst < (fast_math ? 0.1F * desc.radius : 1e-4F));
    }
}

TEST_CASE("grains: resting on the bounds or a particle collider pushes no body") {
    Scene scene;
    std::vector<entt::entity> pushed;
    world::FluidHost host;
    host.gravity = [] { return Vec3f{0.0F, -9.8F, 0.0F}; };
    host.collide = [](std::span<const Vec3f> points, float,
                      std::vector<std::optional<world::FluidContact>>& out) {
        out.assign(points.size(), std::nullopt);
    };
    host.push = [&pushed](entt::entity body, Vec3f, Vec3f, float) { pushed.push_back(body); };
    world::set_fluid_host_3d(scene.world, std::move(host));
    scene.create("table", R"({"Transform3D": {"position": [3, 0, 0]},
        "ParticleColliderBox3D": {"size": [2, 0.2, 2]}})");
    scene.create("pit", R"({"Transform3D": {"position": [0, 1, 0]},
        "Grains3D": {"recipe": "sand.grains.json", "fill_size": [0.4, 0.4, 0.4],
                     "bounds_size": [1, 2, 1]}})");
    scene.create("pile", R"({"Transform3D": {"position": [3, 0.8, 0]},
        "Grains3D": {"recipe": "sand.grains.json", "fill_size": [0.3, 0.3, 0.3]}})");
    scene.step(90);
    CHECK(scene.grains("pit").contacts > 0);
    CHECK(scene.grains("pile").contacts > 0);
    CHECK(pushed.empty());
}
