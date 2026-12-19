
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

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace platform = slash::platform;
namespace render = slash::render;
namespace world = slash::world;

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "%s\n", message.c_str());
    std::exit(1);
}

void write(const std::string& path, const std::string& data) {
    const std::size_t slash = path.rfind('/');
    if (!platform::create_directories(path.substr(0, slash)).ok() ||
        !platform::write_file(path, data).ok()) {
        fail("can't write " + path);
    }
}

std::string atlas_png() {
    render::Image image{.width = 32, .height = 16, .pixels = {}};
    for (std::uint32_t y = 0; y < 16; ++y) {
        for (std::uint32_t x = 0; x < 32; ++x) {
            const bool hopper = x < 16 && (x == 0 || x == 15 || y == 0 || y == 15 || y > 4);
            const bool star = x >= 18 && x < 30 && y >= 2 && y < 14;
            const std::uint8_t alpha = hopper || star ? 255 : 0;
            image.pixels.insert(image.pixels.end(),
                                {static_cast<std::uint8_t>(star ? 250 : 60),
                                 static_cast<std::uint8_t>(star ? 210 : 180),
                                 static_cast<std::uint8_t>(star ? 40 : 70), alpha});
        }
    }
    return render::encode_png(image).value();
}

std::string serialized_file() {
    std::string header(48, '\0');
    header[11] = 22;
    return header + "2022.3.20f1" + std::string(1, '\0');
}

void print_lines(const std::string& path, std::string_view text) {
    std::printf("--- %s, the lines with \"%.*s\"\n", path.c_str(), static_cast<int>(text.size()),
                text.data());
    std::istringstream lines(platform::read_file(path).value());
    for (std::string line; std::getline(lines, line);) {
        if (line.find(text) != std::string::npos) {
            std::printf("%s\n", line.c_str());
        }
    }
}

void print_file(const std::string& path) {
    std::printf("--- %s\n%s", path.c_str(), platform::read_file(path).value().c_str());
}

struct Agent {
    world::ComponentRegistry components;
    command::Registry commands;
    slash::gameplay::Host code{components, slash::gameplay::library_path(".")};
    std::unique_ptr<command::Session> session;

    explicit Agent(std::vector<command::Capability> capabilities) {
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        slash::importer::register_import_commands(commands);
        command::SessionOptions options;
        options.capture_logs = false;
        options.gameplay = &code;
        options.capabilities = std::move(capabilities);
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
    write("shipped/Hopper/Hopper.x86_64", "\x7f"
                                          "ELF");
    write("shipped/Hopper/UnityPlayer.so", "\x7f"
                                           "ELF");
    write("shipped/Hopper/GameAssembly.so", "\x7f"
                                            "ELF");
    write("shipped/Hopper/Hopper_Data/globalgamemanagers", serialized_file());
    write("shipped/Hopper/Hopper_Data/level0", serialized_file());
    write("shipped/Hopper/Hopper_Data/il2cpp_data/Metadata/global-metadata.dat",
          "\xaf\x1b\xb1\xfa");
    write("ripped/Assets/Texture2D/Atlas.png", atlas_png());

    const Agent reader(
        {command::Capability::Read, command::Capability::Edit, command::Capability::Filesystem});
    reader.call("project.import", R"({"source": "shipped/Hopper"})");

    const Agent agent(command::SessionOptions{}.capabilities);
    agent.call("project.import", R"({"source": "shipped/Hopper", "unpack_to": "unity"})");

    print_lines("unity/Assets/Scenes/Main.unity", "m_Script:");
    const auto scripts = platform::list_files("unity/Assets/Scripts");
    std::puts("--- unity/Assets/Scripts");
    for (const std::string& path : scripts.value()) {
        std::printf("  %s\n", path.c_str());
    }
    print_file("unity/Assets/Scripts/Assembly-CSharp/Hopper.cs");

    print_file("unity/Assets/Scenes/Main.scene.json");
    print_file("project.json");
    agent.call("scene.open", R"({"path": "unity/Assets/Scenes/Main.scene.json"})");
    agent.call("world.query",
               R"({"with": ["Sprite2D"], "include": ["Sprite2D", "Transform2D"],
                   "omit_defaults": true})");
    agent.call("storyboard.query", R"({"kind": "task"})");
}
