#include "slash/animation/motion_matching.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace slash;

const std::filesystem::path kWalker =
    std::filesystem::path(SLASH_TEST_DATA_DIR) / "models" / "walker.gltf";

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

scene3d::Model walker() {
    auto model = scene3d::load_model(read_file(kWalker), "models/walker.gltf",
                                     [](std::string_view) -> Result<std::string> {
                                         return make_error(ErrorCode::NotFound, "no files");
                                     });
    REQUIRE_MESSAGE(model, model.error().message);
    return std::move(model).value();
}

animation::MotionSettings settings() {
    return {.animations = {},
            .root = "Root",
            .bones = {"Hips", "LeftFoot", "RightFoot"},
            .trajectory_times = {0.2F, 0.4F, 0.6F},
            .pose_weight = 1.0F,
            .trajectory_weight = 1.0F,
            .frame_rate = 30.0F};
}

json::Value parse(std::string_view text) {
    auto value = json::parse(text);
    REQUIRE(value);
    return std::move(value).value();
}

// The animation the search finds best for a path, with no pose to match.
std::string best_for(const animation::MotionDatabase& database, const scene3d::Model& model,
                     Vec3 velocity, Vec3 facing) {
    const auto query = animation::motion_query(database, model, std::nullopt, velocity, facing);
    const auto found = animation::motion_search(database, query, 1, false);
    REQUIRE(found.size() == 1);
    return database.animations[database.frames[found.front().frame].animation];
}

} // namespace

TEST_CASE("a motion database samples every frame whose path it knows") {
    const scene3d::Model model = walker();
    auto built = animation::build_motion_database(model, settings());
    REQUIRE_MESSAGE(built, built.error().message);
    const animation::MotionDatabase& database = built.value();
    CHECK(database.animations == std::vector<std::string>{"Idle-loop", "Walk-loop", "Run-loop",
                                                          "StrafeLeft-loop", "StrafeRight-loop",
                                                          "TurnLeft"});
    // Looping ones at 30 a second; TurnLeft, 1.8 seconds that don't loop, up to 0.6 before its
    // end, where its path runs out.
    CHECK(database.frames.size() == 60 + 30 + 18 + 30 + 30 + 37);
    CHECK(database.dimensions == (3 * 6) + (3 * 4));
    CHECK(database.pose_dimensions == 18);
    CHECK(database.features.size() == database.frames.size() * database.dimensions);

    // The path of a walk: 1.5 meters a second along the root's +z.
    const auto features =
        animation::motion_features(database, model, {.animation = 1, .time = 0.9});
    REQUIRE(features.size() == 30);
    CHECK(features[18] == doctest::Approx(0.0F).epsilon(1e-4));
    CHECK(features[19] == doctest::Approx(0.3F).epsilon(1e-4)); // round the loop's end
    CHECK(features[21] == doctest::Approx(1.0F));               // still facing +z
    CHECK(features[27] == doctest::Approx(0.9F).epsilon(1e-4));

    const auto moved = animation::root_motion(database, model, {.animation = 1, .time = 0.9}, 0.2);
    CHECK(moved.position.z == doctest::Approx(0.3));
    const auto turned = animation::root_motion(database, model, {.animation = 5, .time = 0.0}, 5.0);
    // A quarter turn left, and no further past the end of an animation that doesn't loop.
    CHECK(turned.rotation.y == doctest::Approx(std::sqrt(0.5)).epsilon(1e-3));
}

TEST_CASE("motion matching finds the animation for the path asked") {
    const scene3d::Model model = walker();
    auto built = animation::build_motion_database(model, settings());
    REQUIRE(built);
    const animation::MotionDatabase& database = built.value();
    CHECK(best_for(database, model, {}, {}) == "Idle-loop");
    CHECK(best_for(database, model, {0.0F, 0.0F, 1.5F}, {}) == "Walk-loop");
    CHECK(best_for(database, model, {0.0F, 0.0F, 4.0F}, {}) == "Run-loop");
    CHECK(best_for(database, model, {1.5F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}) == "StrafeLeft-loop");
    CHECK(best_for(database, model, {-1.5F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F}) == "StrafeRight-loop");
    CHECK(best_for(database, model, {}, {1.0F, 0.0F, 0.0F}) == "TurnLeft");

    // With the pose, the walk goes on from where it is.
    const auto query = animation::motion_query(database, model,
                                               animation::MotionPoint{.animation = 1, .time = 0.5},
                                               {0.0F, 0.0F, 1.5F}, {});
    const auto found = animation::motion_search(database, query, 3, true);
    REQUIRE(found.size() == 3);
    CHECK(found[0].cost <= found[1].cost);
    CHECK(found[1].cost <= found[2].cost);
    const animation::MotionFrame& frame = database.frames[found.front().frame];
    CHECK(database.animations[frame.animation] == "Walk-loop");
    CHECK(frame.time == doctest::Approx(0.5).epsilon(0.05));
    CHECK(found[0].pose_cost <= found[0].cost);

    // Only the path counts without a pose.
    const auto path_only = animation::motion_search(database, query, 1, false);
    CHECK(path_only.front().pose_cost == 0.0F);
}

TEST_CASE("a motion database says what it can't be made of") {
    const scene3d::Model model = walker();
    animation::MotionSettings wrong = settings();
    wrong.root = "Rot";
    auto built = animation::build_motion_database(model, wrong);
    REQUIRE_FALSE(built);
    CHECK(built.error().message == "the model has no node \"Rot\" (did you mean \"Root\"?)");
    wrong = settings();
    wrong.animations = {"Walk-lop"};
    built = animation::build_motion_database(model, wrong);
    REQUIRE_FALSE(built);
    CHECK(built.error().message == "the model has no animation \"Walk-lop\" (did you mean "
                                   "\"Walk-loop\"?)");
    wrong = settings();
    wrong.trajectory_times = {0.0F};
    built = animation::build_motion_database(model, wrong);
    REQUIRE_FALSE(built);
    CHECK(built.error().message == "trajectory times are seconds ahead, above 0");
    wrong = settings();
    wrong.animations = {"TurnLeft"};
    wrong.trajectory_times = {3.0F};
    built = animation::build_motion_database(model, wrong);
    REQUIRE_FALSE(built);
    CHECK(built.error().message ==
          "no frames: the animations are shorter than the trajectory times");
}

TEST_CASE("a MotionMatcher3D plays the animation its path asks for and reports root motion") {
    const std::filesystem::path root = "motion_matching_project";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "models");
    std::filesystem::copy_file(kWalker, root / "models/walker.gltf");
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = root.string();
    command::Session session(components, commands, std::move(options));
    const auto call = [&](std::string_view name, std::string_view params) {
        return session.call(name, parse(params));
    };
    command::Reply reply = call("entity.create", R"({"id": "walker", "components": {
        "Transform3D": {}, "Model3D": {"mesh": "models/walker.gltf"},
        "MotionMatcher3D": {"library": "models/walker.gltf", "root": "Root",
            "bones": ["Hips", "LeftFoot", "RightFoot"], "velocity": [0, 0, 1.5]}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    reply = call("step", R"({"ticks": 2})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    const auto matcher = [&] {
        return session.world().ecs().get<world::MotionMatcher3D>(session.world().find("walker"));
    };
    CHECK(matcher().invalid.empty());
    CHECK(matcher().animation == "Walk-loop");
    CHECK(matcher().blend == 1.0F);
    // A tick's walk: 1.5 meters a second at 60 ticks a second.
    CHECK(matcher().root_motion_position.z == doctest::Approx(0.025).epsilon(1e-3));

    // The root stays at rest; the feet move.
    reply = call("skeleton.get", R"({"id": "walker", "bones": ["Root", "LeftFoot"]})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    const json::Array& bones = reply.value["bones"].as_array();
    REQUIRE(bones.size() == 2);
    json::Value placed = bones[0];
    CHECK(json::write(placed["position"], json::Style::Compact) == "[0,0,0]");
    placed = bones[1];
    CHECK(json::write(placed["position"], json::Style::Compact) != "[0.15,0.1,0]");

    // Asked to run, it walks on: the walk's pose matches its own so well that it outweighs the
    // path. The search says so.
    reply = call("component.set",
                 R"({"id": "walker", "components": {"MotionMatcher3D": {"velocity": [0, 0, 4]}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    reply = call("step", R"({"ticks": 6})");
    REQUIRE(reply.ok);
    CHECK(matcher().animation == "Walk-loop");
    reply = call("motion_matching.get", R"({"id": "walker", "count": 1})");
    REQUIRE(reply.ok);
    json::Value best = reply.value["matches"].as_array().front();
    CHECK(best["pose_cost"].as_double() < best["cost"].as_double() / 10);

    // With the path counting more, it blends from the walk to the run.
    reply = call("component.set", R"({"id": "walker", "components": {"MotionMatcher3D": {
        "trajectory_weight": 2}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    reply = call("step", R"({"ticks": 6})");
    REQUIRE(reply.ok);
    CHECK(matcher().animation == "Run-loop");
    CHECK(matcher().previous == "Walk-loop");
    CHECK(matcher().blend > 0.0F);
    CHECK(matcher().blend < 1.0F);
    reply = call("step", R"({"ticks": 30})");
    REQUIRE(reply.ok);
    CHECK(matcher().animation == "Run-loop");
    CHECK(matcher().previous.empty());
    CHECK(matcher().root_motion_position.z == doctest::Approx(4.0 / 60.0).epsilon(1e-3));

    reply = call("motion_matching.get", R"({"id": "walker", "velocity": [0, 0, 0], "count": 2})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["frames"].as_int() == 205);
    CHECK(reply.value["playing"]["animation"].as_string() == "Run-loop");
    REQUIRE(reply.value["matches"].as_array().size() == 2);

    reply = call("entity.create", R"({"id": "lost", "components": {
        "MotionMatcher3D": {"library": "models/walker.gltf", "root": "Rot"}}})");
    REQUIRE(reply.ok);
    reply = call("motion_matching.get", R"({"id": "lost"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message == "/id: models/walker.gltf: the model has no node \"Rot\" (did you mean "
                           "\"Root\"?)");
    reply = call("step", R"({"ticks": 1})");
    REQUIRE(reply.ok);
    CHECK(session.world().ecs().get<world::MotionMatcher3D>(session.world().find("lost")).invalid ==
          "models/walker.gltf: the model has no node \"Rot\" (did you mean \"Root\"?)");
    std::filesystem::remove_all(root);
}
