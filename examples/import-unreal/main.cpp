
#include "slash/audio/audio.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/gameplay/host.hpp"
#include "slash/importer/commands.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace audio = slash::audio;
namespace command = slash::command;
namespace json = slash::json;
namespace scene3d = slash::scene3d;
namespace world = slash::world;

constexpr int kRate = 44100;

void write_file(const std::string& path, const std::string& contents) {
    if (!slash::platform::write_file(path, contents).ok()) {
        std::fprintf(stderr, "can't write %s\n", path.c_str());
        std::exit(1);
    }
}

scene3d::ModelSurface box(std::array<float, 3> low, std::array<float, 3> high) {
    scene3d::ModelSurface surface;
    const auto corner = [&](std::size_t c) {
        return std::array<float, 3>{(c & 1U) != 0 ? high[0] : low[0],
                                    (c & 2U) != 0 ? high[1] : low[1],
                                    (c & 4U) != 0 ? high[2] : low[2]};
    };
    const std::array<std::pair<std::array<std::size_t, 4>, std::array<float, 3>>, 6> faces{{
        {{0, 2, 3, 1}, {0.0F, 0.0F, -1.0F}},
        {{4, 5, 7, 6}, {0.0F, 0.0F, 1.0F}},
        {{0, 4, 6, 2}, {-1.0F, 0.0F, 0.0F}},
        {{1, 3, 7, 5}, {1.0F, 0.0F, 0.0F}},
        {{0, 1, 5, 4}, {0.0F, -1.0F, 0.0F}},
        {{2, 6, 7, 3}, {0.0F, 1.0F, 0.0F}},
    }};
    for (const auto& [ring, normal] : faces) {
        const auto first = static_cast<std::uint32_t>(surface.vertices.size());
        for (const std::size_t c : ring) {
            slash::render::Vertex3D vertex;
            const std::array<float, 3> at = corner(c);
            vertex.position = {at[0], at[1], at[2]};
            vertex.normal = {normal[0], normal[1], normal[2]};
            surface.vertices.push_back(vertex);
        }
        for (const std::uint32_t i : {0U, 2U, 1U, 0U, 3U, 2U}) {
            surface.indices.push_back(first + i);
        }
    }
    return surface;
}

scene3d::Model mesh_model(std::array<float, 3> low, std::array<float, 3> high,
                          std::string_view material, std::array<float, 3> color) {
    scene3d::Model model;
    scene3d::ModelMesh mesh;
    mesh.name = "Mesh";
    mesh.surfaces.push_back(box({low[0] / 100.0F, low[2] / 100.0F, low[1] / 100.0F},
                                {high[0] / 100.0F, high[2] / 100.0F, high[1] / 100.0F}));
    mesh.surfaces[0].material = 0;
    model.meshes.push_back(mesh);
    scene3d::ModelMaterial& paint = model.materials.emplace_back();
    paint.name = material;
    paint.standard.albedo_color = {color[0], color[1], color[2], 1.0F};
    scene3d::ModelNode node;
    node.name = "Mesh";
    model.nodes.push_back(node);
    model.parts.push_back(
        {.node = "Mesh", .mesh = 0, .transform = {}, .node_index = 0, .skin = -1});
    return model;
}

void write_model(const std::string& path, const scene3d::Model& model) {
    const scene3d::ModelReader none = [](std::string_view) -> slash::Result<std::string> {
        return slash::make_error(slash::ErrorCode::NotFound, "no files");
    };
    write_file(path, scene3d::write_glb(model, path, none).value());
}

void write_wind(const std::string& path) {
    std::vector<audio::Frame> out(static_cast<std::size_t>(kRate));
    int phase = 0;
    for (int i = 0; i < kRate; ++i) {
        const int hz = 100 + (i < kRate / 2 ? i : kRate - i) / 441;
        phase = (phase + (2 * hz)) % (2 * kRate);
        const float value = phase < kRate ? 0.1F : -0.1F;
        out[static_cast<std::size_t>(i)] = {.left = value, .right = value};
    }
    write_file(path, audio::encode_wav(out, kRate));
}

void write_landscape(const std::string& path) {
    std::string out;
    for (int y = 0; y < 33; ++y) {
        for (int x = 0; x < 33; ++x) {
            const int d2 = ((x - 16) * (x - 16)) + ((y - 16) * (y - 16));
            const int value = 32768 + (d2 < 200 ? (200 - d2) * 128 / 10 : 0);
            out.push_back(static_cast<char>(value & 0xFF));
            out.push_back(static_cast<char>(value >> 8));
        }
    }
    write_file(path, out);
}

void print_file(const std::string& path) {
    std::printf("--- %s\n%s", path.c_str(), slash::platform::read_file(path).value().c_str());
}

struct Agent {
    world::ComponentRegistry components;
    command::Registry commands;
    slash::gameplay::Host code{components, slash::gameplay::library_path(".")};
    std::unique_ptr<command::Session> session;

    Agent() {
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        slash::importer::register_import_commands(commands);
        command::SessionOptions options;
        options.capture_logs = false;
        options.gameplay = &code;
        session = std::make_unique<command::Session>(components, commands, options);
    }

    void call(std::string_view name, std::string_view params) const {
        const json::Value value = json::parse(params).value();
        std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                    json::write(value, json::Style::Compact).c_str());
        command::Reply reply = session->call(name, value);
        const json::Value out = reply.ok ? std::move(reply.value) : json::Value(reply.message);
        std::puts(json::write(out, json::Style::Pretty).c_str());
    }
};

}

int main() {
    const std::string exported = "unreal/FakeExport/";
    for (const char* folder :
         {"meshes/Game/Props", "meshes/Game/Characters", "materials/Game/Props",
          "animations/Game/Characters", "sounds/Game/Audio", "landscapes/Game/Maps/Main"}) {
        if (!slash::platform::create_directories(exported + folder).ok()) {
            return 1;
        }
    }
    write_model(
        exported + "meshes/Game/Props/SM_Crate.glb",
        mesh_model({-50.0F, -50.0F, 0.0F}, {50.0F, 50.0F, 100.0F}, "M_Crate", {0.7F, 0.5F, 0.3F}));
    write_model(exported + "meshes/Game/Props/SM_Floor.glb",
                mesh_model({-1000.0F, -1000.0F, -10.0F}, {1000.0F, 1000.0F, 0.0F}, "M_Grass",
                           {0.3F, 0.6F, 0.2F}));
    write_model(
        exported + "meshes/Game/Props/SM_Coin.glb",
        mesh_model({-30.0F, -5.0F, -30.0F}, {30.0F, 5.0F, 30.0F}, "M_Gold", {1.0F, 0.8F, 0.2F}));
    write_model(exported + "materials/Game/Props/MI_CrateDark.glb",
                mesh_model({-50.0F, -50.0F, -50.0F}, {50.0F, 50.0F, 50.0F}, "MI_CrateDark",
                           {0.3F, 0.2F, 0.1F}));
    const scene3d::Model hero =
        mesh_model({-20.0F, -20.0F, 0.0F}, {20.0F, 20.0F, 180.0F}, "M_Hero", {0.2F, 0.4F, 0.9F});
    write_model(exported + "meshes/Game/Characters/SK_Hero.glb", hero);
    scene3d::Model idle = hero;
    scene3d::ModelAnimation& clip = idle.animations.emplace_back();
    clip.name = "Idle";
    clip.length = 2.0;
    clip.tracks.push_back({.node = 0,
                           .property = scene3d::NodeProperty::Position,
                           .step = false,
                           .loop_wrap = true,
                           .times = {0.0F, 1.0F, 2.0F},
                           .values = {{0.0F, 0.0F, 0.0F, 0.0F},
                                      {0.0F, 0.05F, 0.0F, 0.0F},
                                      {0.0F, 0.0F, 0.0F, 0.0F}}});
    write_model(exported + "animations/Game/Characters/A_Idle.glb", idle);
    scene3d::Model wave = hero;
    scene3d::ModelAnimation& turn = wave.animations.emplace_back();
    turn.name = "Wave";
    turn.length = 1.0;
    turn.tracks.push_back({.node = 0,
                           .property = scene3d::NodeProperty::Rotation,
                           .step = false,
                           .loop_wrap = true,
                           .times = {0.0F, 0.5F, 1.0F},
                           .values = {{0.0F, 0.0F, 0.0F, 1.0F},
                                      {0.0F, 0.258819F, 0.0F, 0.9659258F},
                                      {0.0F, 0.0F, 0.0F, 1.0F}}});
    write_model(exported + "animations/Game/Characters/A_Wave.glb", wave);
    write_wind(exported + "sounds/Game/Audio/Wind.wav");
    write_landscape(exported + "landscapes/Game/Maps/Main/Landscape_0.r16");
    if (!slash::platform::create_directories("unreal/Content/Blueprints").ok() ||
        !slash::platform::create_directories("unreal/Content/UI").ok() ||
        !slash::platform::create_directories("unreal/Content/Characters").ok()) {
        return 1;
    }
    for (const char* blueprint : {"Blueprints/BP_Coin", "Blueprints/BP_CrateRunMode",
                                  "Blueprints/BP_Hero", "UI/WBP_Hud", "Characters/ABP_Guard"}) {
        write_file(std::string("unreal/Content/") + blueprint + ".uasset", "stand-in");
    }

    const Agent agent;
    agent.call("project.import", R"({"source": "unreal", "dry_run": true})");
    agent.call("project.import", R"({"source": "unreal"})");

    print_file("unreal/Content/Maps/Main.scene.json");
    print_file("import/unreal.json");
    print_file("project.json");

    agent.call("scene.open", R"({"path": "unreal/Content/Maps/Main.scene.json"})");
    agent.call("step", R"({"ticks": 90})");
    agent.call("world.query", R"({"with": ["RigidBody3D"], "include": ["Transform3D"]})");
    agent.call("world.query", R"({"with": ["AnimationPlayer"], "include": ["AnimationPlayer"]})");
    agent.call("world.query", R"({"with": ["AnimationTree"], "include": ["AnimationTree"],
                                  "omit_defaults": true})");
    agent.call("world.query", R"({"with": ["CoinPickup"], "include": ["CoinPickup"]})");
    print_file("src/imported/coin_pickup.cpp");
    agent.call("physics.raycast", R"({"from": [-6, 5, -3], "to": [-6, -5, -3]})");
    agent.call("physics.raycast", R"({"from": [-64, 50, 0], "to": [-64, -50, 0]})");
    agent.call("particles.eval", R"({"id": "embers", "list": true, "max_results": 1})");
    agent.call("physics.overlap", R"({"shape": {"shape": "sphere", "radius": 0.1},
                                      "position": [8, 0.5, 1], "collide_with_areas": true})");
    agent.call("storyboard.query", R"({"kind": "task"})");
    agent.call("storyboard.check", "{}");
    return 0;
}
