
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/library/commands.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;

void call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
}

std::string heart() {
    constexpr std::string_view kRows = "........"
                                       ".##..##."
                                       "########"
                                       "########"
                                       ".######."
                                       "..####.."
                                       "...##..."
                                       "........";
    slash::render::Image image;
    image.width = 8;
    image.height = 8;
    for (const char cell : kRows) {
        const bool filled = cell == '#';
        image.pixels.insert(image.pixels.end(),
                            {std::uint8_t{220}, std::uint8_t{40}, std::uint8_t{60},
                             filled ? std::uint8_t{255} : std::uint8_t{0}});
    }
    return slash::render::encode_png(image).value();
}

}

int main() {
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    slash::library::register_commands(commands);

    command::SessionOptions options;
    options.capture_logs = false;
    options.library_dir = "library";
    options.project_root = "game";
    command::Session game(components, commands, options);

    call(game, "asset.search", R"({"text": "slime"})");
    call(game, "asset.generate", R"({"prompt": "green slime sprite", "generator": "test",
        "width": 32, "tags": ["enemy"], "path": "art/slime.png"})");

    call(game, "asset.refine", R"({"id": "0b2fd1b5", "prompt": "make it red",
        "description": "Red slime sprite", "path": "art/slime_red.png"})");
    call(game, "asset.generate", R"({"prompt": "coin pickup chime", "type": "sound",
        "generator": "test", "seconds": 0.3, "tags": ["pickup"], "path": "sfx/coin.wav"})");

    (void)slash::platform::create_directories("game/ui");
    (void)slash::platform::write_file("game/ui/heart.png", heart());
    call(game, "asset.add", R"({"path": "ui/heart.png", "description": "Red heart icon, 8x8",
        "tags": ["ui", "health"], "license": "CC-BY-4.0", "author": "Mira"})");
    std::printf(
        "game/library.json %s\n",
        json::write(json::parse(slash::platform::read_file("game/library.json").value()).value(),
                    json::Style::Compact)
            .c_str());

    (void)slash::platform::create_directories("sequel/levels");
    (void)slash::platform::write_file("sequel/project.json", R"({"format": 1, "name": "Sequel",
        "window": {"width": 160, "height": 90},
        "rendering": {"clear_color": [0.03, 0.03, 0.06, 1], "texture_filter": "nearest"}})");
    (void)slash::platform::write_file("sequel/levels/night.scene.json", R"({"format": 1,
        "entities": {
            "red_slime": {"components": {"Sprite2D": {"texture": "art/slime_red.png"},
                                         "Transform2D": {"position": [40, 45]}}},
            "slime": {"components": {"Sprite2D": {"texture": "art/slime.png"},
                                     "Transform2D": {"position": [85, 45]}}},
            "heart": {"components": {"Sprite2D": {"texture": "ui/heart.png"},
                                     "Transform2D": {"position": [130, 45], "scale": [2, 2]}}}}})");
    options.project_root = "sequel";
    command::Session sequel(components, commands, options);
    call(sequel, "asset.generate", R"({"prompt": "green slime sprite", "generator": "test",
        "width": 32, "tags": ["enemy"], "path": "art/slime.png"})");
    call(sequel, "asset.generate", R"({"prompt": "a slime sprite, green", "generator": "test"})");
    call(sequel, "asset.search", R"({"text": "heart", "tags": ["ui"]})");
    call(sequel, "asset.use", R"({"id": "19b7f428", "path": "ui/heart.png"})");

    call(sequel, "asset.feedback", R"({"id": "833c6cd1", "verdict": "rejected",
        "reason": "too dark on the night level", "source": "playtest"})");
    call(sequel, "asset.feedback", R"({"id": "0b2fd1b5", "verdict": "accepted",
        "reason": "reads well at 32 pixels"})");
    call(sequel, "asset.search", R"({"text": "slime"})");

    call(sequel, "asset.use", R"({"id": "833c6cd1", "path": "art/slime_red.png"})");
    call(sequel, "asset.check", "{}");
    call(sequel, "asset.info", R"({"id": "833c6cd1"})");

    (void)slash::platform::create_directories("game/props");
    (void)slash::platform::write_file("game/props/bench.model.json", R"({"format": 1,
        "parameters": {"length": 1.2, "height": 0.45, "depth": 0.35},
        "materials": {"pine": {"albedo_color": [0.75, 0.6, 0.4, 1]}},
        "parts": [
            {"name": "seat", "shape": "box", "material": "pine",
             "size": ["=length", 0.05, "=depth"], "position": [0, "=height - 0.025", 0]},
            {"name": "leg", "shape": "box", "material": "pine",
             "size": [0.05, "=height - 0.05", "=depth"],
             "position": ["=-length / 2 + 0.1", "=(height - 0.05) / 2", 0],
             "array": {"count": 2, "position": ["=length - 0.2", 0, 0]}}]})");
    call(game, "asset.add", R"({"path": "props/bench.model.json",
        "description": "Pine bench for one or two", "tags": ["prop"], "license": "CC0-1.0"})");
    call(sequel, "asset.search", R"({"type": "model"})");
    call(sequel, "asset.refine", R"({"id": "edc8a071", "parameters": {"length": 2.4},
        "prompt": "long enough for four", "path": "props/long_bench.model.json"})");
    auto bench = slash::platform::read_file("game/props/bench.model.json");
    std::string deeper = bench ? bench.value() : std::string();
    const std::string_view depth = R"("depth": 0.35)";
    if (const std::size_t at = deeper.find(depth); at != std::string::npos) {
        deeper.replace(at, depth.size(), R"("depth": 0.45)");
    }
    (void)slash::platform::write_file("game/props/bench.model.json", deeper);
    call(game, "asset.add", R"({"path": "props/bench.model.json"})");

    (void)slash::platform::write_file("game/props/picnic.model.json", R"({"format": 1,
        "materials": {"pine": {"albedo_color": [0.75, 0.6, 0.4, 1]}},
        "parts": [
            {"name": "table", "shape": "box", "material": "pine", "size": [1.2, 0.05, 0.8],
             "position": [0, 0.725, 0]},
            {"name": "near", "model": "props/bench.model.json", "position": [0, 0, 0.6]},
            {"name": "far", "model": "props/bench.model.json", "position": [0, 0, -0.6],
             "rotation": [0, 3.14159265, 0]}]})");
    call(game, "asset.add", R"({"path": "props/picnic.model.json",
        "description": "Pine picnic table with a bench on each side", "tags": ["prop"],
        "license": "CC0-1.0"})");
    call(sequel, "asset.use", R"({"id": "9552a4cb", "path": "props/picnic.model.json"})");
    call(sequel, "asset.info", R"({"id": "193f1c58"})");
    call(sequel, "asset.refine", R"({"id": "9552a4cb", "parts": {"193f1c58": "55d18dff"},
        "description": "Pine picnic table with long benches"})");
    return 0;
}
