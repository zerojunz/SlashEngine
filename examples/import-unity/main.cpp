
#include "slash/audio/audio.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/gameplay/host.hpp"
#include "slash/importer/commands.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace audio = slash::audio;
namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace world = slash::world;

constexpr int kRate = 44100;

void write_file(const std::string& path, const std::string& contents) {
    if (!slash::platform::write_file(path, contents).ok()) {
        std::fprintf(stderr, "can't write %s\n", path.c_str());
        std::exit(1);
    }
}

void write_texture(const std::string& path, std::uint32_t width, std::uint32_t height,
                   std::array<std::uint8_t, 3> color) {
    render::Image image{.width = width, .height = height, .pixels = {}};
    image.pixels.resize(std::size_t{width} * height * 4);
    for (std::size_t at = 0; at < image.pixels.size(); at += 4) {
        image.pixels[at] = color[0];
        image.pixels[at + 1] = color[1];
        image.pixels[at + 2] = color[2];
        image.pixels[at + 3] = 255;
    }
    write_file(path, render::encode_png(image).value());
}

void write_sound(const std::string& path, int from_hz, int to_hz, float amplitude, int frames) {
    std::vector<audio::Frame> out(static_cast<std::size_t>(frames));
    int phase = 0;
    for (int i = 0; i < frames; ++i) {
        const int hz = from_hz + ((to_hz - from_hz) * i / frames);
        phase = (phase + (2 * hz)) % (2 * kRate);
        const float value = (phase < kRate ? amplitude : -amplitude) *
                            static_cast<float>(frames - i) / static_cast<float>(frames);
        out[static_cast<std::size_t>(i)] = {.left = value, .right = value};
    }
    write_file(path, audio::encode_wav(out, kRate));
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
    if (!slash::platform::create_directories("unity/Assets/Sprites").ok() ||
        !slash::platform::create_directories("unity/Assets/Audio").ok()) {
        return 1;
    }
    write_texture("unity/Assets/Sprites/frog.png", 32, 32, {80, 170, 60});
    write_texture("unity/Assets/Sprites/frog_blink.png", 32, 32, {60, 140, 45});
    write_texture("unity/Assets/Sprites/coins.png", 32, 32, {250, 210, 50});
    write_texture("unity/Assets/Sprites/lily_pad.png", 64, 16, {40, 120, 50});
    write_texture("unity/Assets/Sprites/sky.png", 640, 360, {110, 175, 220});
    write_texture("unity/Assets/Sprites/hat.png", 16, 8, {200, 50, 50});
    write_texture("unity/Assets/Sprites/bank.png", 96, 32, {120, 90, 50});
    write_sound("unity/Assets/Audio/croak.wav", 220, 110, 0.5F, kRate / 4);
    write_sound("unity/Assets/Audio/pond.wav", 330, 330, 0.2F, kRate);

    const Agent agent;
    agent.call("project.import", R"({"source": "unity", "dry_run": true})");
    agent.call("project.import", R"({"source": "unity"})");

    print_file("unity/Assets/Scenes/Pond.scene.json");
    print_file("unity/Assets/Prefabs/Frog.scene.json");
    print_file("unity/Assets/Prefabs/Gold Coin.scene.json");
    print_file("unity/Assets/tiles.tileset.json");
    print_file("unity/Assets/Animations/Frog.anim.json");
    print_file("unity/Assets/Animations/Frog.animtree.json");
    print_file("unity/Assets/Audio/Pond.bus_layout.json");
    print_file("unity/Assets/Audio/pond.loop.audio.json");
    print_file("project.json");

    agent.call("scene.open", R"({"path": "unity/Assets/Scenes/Pond.scene.json"})");
    agent.call("events.subscribe", R"({"kinds": ["Ribbit"]})");
    agent.call("step", R"({"ticks": 60})");
    agent.call("world.query", R"({"with": ["RigidBody2D"], "include": ["Transform2D"]})");
    agent.call("step", R"({"ticks": 50})");
    agent.call("events.read", R"({"subscription": "events_1"})");
    agent.call("entity.get", R"({"id": "frog/frog_sprite", "components": ["Sprite2D"],
                                 "omit_defaults": true})");
    agent.call("animation.set_parameters", R"({"id": "frog", "parameters": {"Hop": true}})");
    agent.call("step", R"({"ticks": 16})");
    agent.call("entity.get", R"({"id": "frog/feet", "components": ["Transform2D"]})");
    agent.call("ui.layout", R"({"ids": ["coins", "icon", "count", "pause", "hint"]})");
    agent.call("entity.get", R"({"id": "global_light_2d", "components": ["CanvasModulate"]})");
    agent.call("entity.get", R"({"id": "lantern", "components": ["PointLight2D"],
                                 "omit_defaults": true})");
    agent.call("light.sample", R"({"points": [[-160, -32], [144, 112]]})");
    agent.call("animation.eval", R"({"path": "unity/Assets/Animations/Frog.anim.json",
                                     "animation": "Hop", "times": [0, 0.25],
                                     "tracks": ["Feet:Transform2D/position/y"]})");
    agent.call("physics.raycast", R"({"from": [176, 0], "to": [176, 200]})");
    agent.call("physics.overlap", R"({"shape": {"shape": "rectangle", "size": [96, 16]},
                                      "position": [-16, 128], "collide_with_areas": true})");
    agent.call("storyboard.query", R"({"kind": "task"})");
    agent.call("storyboard.check", "{}");
    return 0;
}
