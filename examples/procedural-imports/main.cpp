
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/importer/commands.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace world = slash::world;

void write(const std::string& path, const std::string& bytes) {
    if (!slash::platform::write_file(path, bytes).ok()) {
        std::fprintf(stderr, "can't write %s\n", path.c_str());
        std::exit(1);
    }
}

void print_file(const std::string& path) {
    std::printf("--- %s\n%s", path.c_str(), slash::platform::read_file(path).value().c_str());
}

struct Agent {
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    Agent() {
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        slash::importer::register_import_commands(commands);
        command::SessionOptions options;
        options.capture_logs = false;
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
    constexpr int kSize = 129;
    std::string heights;
    render::Image splat{.width = kSize, .height = kSize, .pixels = {}};
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const int across = x < 64 ? 64 - x : x - 64;
            const int value = (across * across * 12) + (y * 8);
            heights.push_back(static_cast<char>(value & 0xFF));
            heights.push_back(static_cast<char>(value >> 8));
            const bool rock = across > 40;
            splat.pixels.insert(splat.pixels.end(),
                                {static_cast<std::uint8_t>(rock ? 0 : 255),
                                 static_cast<std::uint8_t>(rock ? 255 : 0), 0, 0});
        }
    }
    if (!slash::platform::create_directories("terrain").ok()) {
        return 1;
    }
    write("terrain/valley.r16", heights);
    write("terrain/valley_splat.png", render::encode_png(splat).value());

    const Agent agent;
    agent.call("project.import", R"({"source": "godot"})");
    print_file("godot/pond_noise_texture2d_water.texture.json");
    print_file("godot/pond_gradient_texture2d_glow.texture.json");
    agent.call("texture.generate", R"({"path": "godot/pond_noise_texture2d_water.texture.json"})");

    agent.call("entity.create", R"({"id": "valley", "components": {"Transform3D": {},
        "HTerrain": {"heightmap": "terrain/valley.height.png", "splatmap":
                     "terrain/valley.splat.png", "resolution": 65}}})");
    agent.call("terrain.import", R"({"id": "valley", "heightmap": "terrain/valley.r16",
        "min_height": -5, "max_height": 120, "splatmap": "terrain/valley_splat.png"})");
    agent.call("terrain.get", R"({"id": "valley", "points": [[64, 0], [64, 128], [10, 64]]})");
    return 0;
}
