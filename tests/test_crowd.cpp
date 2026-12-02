#include "slash/asset/assets.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/npc/crowd.hpp"
#include "slash/npc/npc.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace command = slash::command;
namespace json = slash::json;
namespace navigation = slash::navigation;
namespace npc = slash::npc;
namespace world = slash::world;
using slash::Vec3;

namespace {

constexpr double kTick = 1.0 / 60.0;

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;

    asset::FileSource source() {
        return {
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
            },
        };
    }
};

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

// A world with navigation and the npc systems.
struct Scene {
    MemoryFiles files;
    asset::Assets assets{files.source()};
    world::ComponentRegistry components;
    world::World world{components};

    Scene() {
        world::register_builtin_components(components);
        navigation::install(world, assets);
        npc::install(world, assets);
    }

    entt::entity create(std::string_view id, std::string_view components_json) {
        const entt::entity entity = world.create(id).value();
        const json::Value values = parse(components_json);
        for (const auto& [name, fields] : values.as_object()) {
            std::string path;
            REQUIRE_MESSAGE(components.find(name)->assign(world, entity, fields, path).ok(), name);
        }
        return entity;
    }

    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            world.step(kTick);
        }
    }

    world::Crowd3D& crowd(entt::entity entity) { return world.ecs().get<world::Crowd3D>(entity); }
};

float flat_distance(Vec3 a, Vec3 b) {
    const auto x = static_cast<double>(a.x - b.x);
    const auto z = static_cast<double>(a.z - b.z);
    return static_cast<float>(std::sqrt((x * x) + (z * z)));
}

// The smallest distance between two agents.
float closest_pair(const std::vector<float>& agents) {
    const std::size_t n = agents.size() / npc::kCrowdAgentFloats;
    float best = 1e9F;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            best = std::min(best, flat_distance(npc::crowd_agent(agents, i).position,
                                                npc::crowd_agent(agents, j).position));
        }
    }
    return best;
}

// A 20 by 20 floor from (-10, -10) to (10, 10), cut in two by a wall along x = 0 but for a door at
// z 6 to 10.
constexpr std::string_view kRooms = R"({"format": 1,
    "vertices": [[-10, 0, -10], [-1, 0, -10], [-1, 0, 6], [-10, 0, 6],
                 [1, 0, -10], [10, 0, -10], [10, 0, 6], [1, 0, 6],
                 [-10, 0, 10], [-1, 0, 10], [1, 0, 10], [10, 0, 10]],
    "polygons": [[0, 3, 2, 1], [4, 7, 6, 5], [3, 8, 9, 2], [2, 9, 10, 7], [7, 10, 11, 6]]})";

} // namespace

TEST_CASE("a crowd walks to goals, keeps apart and draws one instance per agent") {
    Scene scene;
    const entt::entity crowd = scene.create("crowd", R"({"Transform3D": {},
        "Crowd3D": {"count": 40, "extents": [6, 0, 6], "use_navigation": false},
        "ModelInstances3D": {"mesh": "walker.glb"}})");
    scene.run(1);
    REQUIRE(scene.crowd(crowd).agents.size() == 40 * npc::kCrowdAgentFloats);
    for (std::size_t i = 0; i < 40; ++i) {
        const npc::CrowdAgent agent = npc::crowd_agent(scene.crowd(crowd).agents, i);
        CHECK(std::abs(agent.position.x) <= 6.0F);
        CHECK(std::abs(agent.position.z) <= 6.0F);
        CHECK(std::abs(agent.goal.x) <= 6.0F);
        CHECK(std::abs(agent.goal.z) <= 6.0F);
    }
    // No viewer: every agent is near, moves each tick and is drawn.
    CHECK(scene.world.ecs().get<world::ModelInstances3D>(crowd).instances.size() == 40);
    scene.run(600);
    const npc::CrowdStats stats = npc::crowd_stats(scene.world, crowd);
    CHECK(stats.count == 40);
    CHECK(stats.lod == std::array<int, 4>{40, 0, 0, 0});
    CHECK(stats.arrived > 40);
    CHECK(stats.average_speed > 0.8F);
    CHECK(stats.low.x >= -6.5F);
    CHECK(stats.high.x <= 6.5F);
    CHECK(closest_pair(scene.crowd(crowd).agents) > 0.15F);
    // An instance faces the way its agent walks: models face -z.
    const npc::CrowdAgent first = npc::crowd_agent(scene.crowd(crowd).agents, 0);
    const world::MultiMeshInstance& drawn =
        scene.world.ecs().get<world::ModelInstances3D>(crowd).instances[0];
    CHECK(flat_distance(drawn.position, first.position) < 1e-4F);
    CHECK(static_cast<float>(drawn.rotation.y) ==
          doctest::Approx(std::atan2(-static_cast<float>(first.velocity.x),
                                     -static_cast<float>(first.velocity.z))));

    // The same seed walks the same way.
    Scene again;
    const entt::entity twin = again.create("crowd", R"({"Transform3D": {},
        "Crowd3D": {"count": 40, "extents": [6, 0, 6], "use_navigation": false}})");
    again.run(601);
    CHECK(again.crowd(twin).agents == scene.crowd(crowd).agents);

    // Fewer agents drop the last ones; disabled agents stand still.
    scene.crowd(crowd).count = 10;
    scene.crowd(crowd).enabled = false;
    const std::vector<float> before(scene.crowd(crowd).agents.begin(),
                                    scene.crowd(crowd).agents.begin() +
                                        static_cast<std::ptrdiff_t>(10 * npc::kCrowdAgentFloats));
    scene.run(30);
    CHECK(scene.crowd(crowd).agents == before);
    CHECK(scene.world.ecs().get<world::ModelInstances3D>(crowd).instances.size() == 10);
}

TEST_CASE("crowd agents far from the viewer move less often and past the cull distance hide") {
    Scene scene;
    const entt::entity viewer = scene.create("viewer", R"({"Transform3D": {}})");
    const entt::entity crowd = scene.create("crowd", R"({"Transform3D": {},
        "Crowd3D": {"count": 200, "extents": [100, 0, 100], "use_navigation": false,
                    "lod_distances": [20, 50, 80]},
        "ModelInstances3D": {"mesh": "walker.glb"}})");
    scene.crowd(crowd).viewer = viewer;
    scene.run(1);
    npc::CrowdStats stats = npc::crowd_stats(scene.world, crowd);
    CHECK(stats.lod[0] + stats.lod[1] + stats.lod[2] + stats.lod[3] == 200);
    CHECK(stats.lod[0] > 0);
    CHECK(stats.lod[1] > 0);
    CHECK(stats.lod[2] > 0);
    CHECK(stats.lod[3] > 0);
    CHECK(scene.world.ecs().get<world::ModelInstances3D>(crowd).instances.size() ==
          static_cast<std::size_t>(200 - stats.lod[3]));

    // Over 16 ticks a near agent moves 16 times, a middle one 4 and a far one once.
    std::vector<float> last = scene.crowd(crowd).agents;
    std::vector<int> moves(200, 0);
    for (int tick = 0; tick < 16; ++tick) {
        scene.run(1);
        const std::vector<float>& now = scene.crowd(crowd).agents;
        for (std::size_t i = 0; i < 200; ++i) {
            if (flat_distance(npc::crowd_agent(now, i).position,
                              npc::crowd_agent(last, i).position) > 0.0F) {
                ++moves[i];
            }
        }
        last = now;
    }
    const auto tier_of = [&](std::size_t i) {
        const float away = flat_distance(npc::crowd_agent(last, i).position, Vec3{});
        if (away > 80.0F) {
            return 3;
        }
        if (away > 50.0F) {
            return 2;
        }
        return away > 20.0F ? 1 : 0;
    };
    const std::array<int, 4> expected{16, 4, 1, 1};
    int checked = 0;
    for (std::size_t i = 0; i < 200; ++i) {
        // Agents that crossed a line in these ticks may have changed tier.
        const float away = flat_distance(npc::crowd_agent(last, i).position, Vec3{});
        if (std::abs(away - 20.0F) < 1.0F || std::abs(away - 50.0F) < 1.0F ||
            std::abs(away - 80.0F) < 1.0F) {
            continue;
        }
        CHECK(moves[i] == expected[static_cast<std::size_t>(tier_of(i))]);
        ++checked;
    }
    CHECK(checked > 150);

    // A viewer far away culls them all.
    scene.world.ecs().get<world::Transform3D>(viewer).position = {1000, 0, 1000};
    scene.run(1);
    CHECK(npc::crowd_stats(scene.world, crowd).lod[3] == 200);
    CHECK(scene.world.ecs().get<world::ModelInstances3D>(crowd).instances.empty());
}

TEST_CASE("crowd agents follow the navigation map's paths through doors") {
    Scene scene;
    scene.files.files["rooms.navmesh.json"] = std::string(kRooms);
    scene.create("floor", R"({"Transform3D": {}, "NavArea3D":
        {"navmesh": "rooms.navmesh.json"}})");
    const entt::entity crowd = scene.create("crowd", R"({"Transform3D": {},
        "Crowd3D": {"count": 30, "extents": [10, 0, 10], "seed": 7, "separation": 0}})");
    scene.run(1);
    for (std::size_t i = 0; i < 30; ++i) {
        const npc::CrowdAgent agent = npc::crowd_agent(scene.crowd(crowd).agents, i);
        // Placed on the map, not in the wall.
        CHECK_FALSE(
            (std::abs(static_cast<float>(agent.position.x)) < 0.99F && agent.position.z < 6.0F));
    }
    // Walking for a minute, no agent goes through the wall.
    bool crossed_wall = false;
    int door_crossings = 0;
    std::vector<float> last = scene.crowd(crowd).agents;
    for (int tick = 0; tick < 3600; ++tick) {
        scene.run(1);
        const std::vector<float>& now = scene.crowd(crowd).agents;
        for (std::size_t i = 0; i < 30; ++i) {
            const Vec3 a = npc::crowd_agent(last, i).position;
            const Vec3 b = npc::crowd_agent(now, i).position;
            if ((a.x < 0.0F) != (b.x < 0.0F)) {
                ++door_crossings;
                if (std::min(a.z, b.z) < 5.5F) {
                    crossed_wall = true;
                }
            }
        }
        last = now;
    }
    CHECK_FALSE(crossed_wall);
    CHECK(door_crossings > 5);
    CHECK(npc::crowd_stats(scene.world, crowd).arrived > 30);
}

TEST_CASE("crowd.get reports a crowd and lists its first agents") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands, command::SessionOptions{.capture_logs = false});
    const auto call = [&](std::string_view name, std::string_view params) {
        return session.call(name, parse(params));
    };
    command::Reply reply = call("entity.create", R"({"id": "crowd", "components": {
        "Transform3D": {}, "Crowd3D": {"count": 5, "use_navigation": false}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    reply = call("step", R"({"ticks": 60})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    reply = call("crowd.get", R"({"id": "crowd", "agents": 2})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["count"] == json::Value(5));
    CHECK(reply.value["lod"] == parse(R"({"near": 5, "middle": 0, "far": 0, "culled": 0})"));
    CHECK(reply.value["agents"].size() == 2);
    CHECK(reply.value["agents"].as_array().front().find("goal") != nullptr);
    CHECK(reply.value["bounds"]["low"].size() == 3);
    reply = call("crowd.get", R"({"id": "crowd"})");
    CHECK(reply.value.find("agents") == nullptr);

    REQUIRE(call("entity.create", R"({"id": "rock", "components": {"Transform3D": {}}})").ok);
    reply = call("crowd.get", R"({"id": "rock"})");
    CHECK_FALSE(reply.ok);
    CHECK(reply.message == "/id: the entity has no Crowd3D");
}
