// Sprite sheets: one animation's frames made into an atlas and a .frames.json, then checked.
//
// The slime's hop is generated: each frame a version of the one before it, made by the asset
// library's generator from a reference, and held to the reference's palette and outline. The
// hero's walk is sliced from a sheet an artist drew, one frame of which jumped; sprite.sheet
// and sprite.check say which. The built-in "test" generator makes placeholders, so the example
// needs no model or key; a project names real generators in providers.json and calls them the
// same way.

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

// Prints the call as an agent would make it, then the reply.
json::Value call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
    return reply.value;
}

// The artist's walk: four 12x16 frames of a figure with a dark outline, legs apart and together.
// In the first draft, the third frame is three pixels too far right.
std::string walk_sheet(bool draft) {
    constexpr int kFrames = 4;
    constexpr int kWidth = 12;
    constexpr int kHeight = 16;
    slash::render::Image sheet;
    sheet.width = kFrames * kWidth;
    sheet.height = kHeight;
    sheet.pixels.assign(static_cast<std::size_t>(sheet.width) * kHeight * 4, 0);
    const auto put = [&sheet](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        const std::size_t at =
            (static_cast<std::size_t>(y) * sheet.width + static_cast<std::size_t>(x)) * 4;
        sheet.pixels[at] = r;
        sheet.pixels[at + 1] = g;
        sheet.pixels[at + 2] = b;
        sheet.pixels[at + 3] = 255;
    };
    for (int frame = 0; frame < kFrames; ++frame) {
        const int left = frame * kWidth + 3 + (draft && frame == 2 ? 3 : 0);
        const bool apart = frame % 2 == 0;
        for (int y = 1; y < kHeight; ++y) {
            for (int x = 0; x < 6; ++x) {
                const bool body = y < 11;
                const bool leg = !body && (apart ? x < 2 || x > 3 : x > 0 && x < 5);
                if (!body && !leg) {
                    continue;
                }
                const bool edge = y == 1 || x == 0 || x == 5 || y == kHeight - 1;
                if (edge) {
                    put(left + x, y, 30, 24, 40);
                } else {
                    put(left + x, y, 60, 110, 200);
                }
            }
        }
    }
    return slash::render::encode_png(sheet).value();
}

} // namespace

int main() {
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    slash::library::register_commands(commands);

    // The library would be ~/.slash/library; the example keeps its own.
    command::SessionOptions options;
    options.capture_logs = false;
    options.library_dir = "library";
    options.project_root = "game";
    command::Session game(components, commands, options);

    // The reference: the slime as it should look in every frame.
    json::Value reference = call(game, "asset.generate", R"({"prompt": "green slime",
        "generator": "test", "width": 16})");

    // Four frames of a hop, each refined from the last; every frame keeps the reference's colors
    // and outline. The reply has the atlas's layout, each frame's library ID, and the check.
    call(game, "sprite.sheet",
         R"({"path": "sprites/slime.png", "animation": "hop", "fps": 6,
        "generate": {"reference": ")" +
             reference["id"].as_string() +
             R"(", "prompts": ["squash down", "mirror", "stretch up",
        "darker"]}})");

    // The artist's sheet, sliced into its cells and packed again: the check finds the frame that
    // jumped.
    (void)slash::platform::create_directories("game/art");
    (void)slash::platform::write_file("game/art/hero_walk.png", walk_sheet(true));
    call(game, "sprite.sheet", R"({"path": "sprites/hero.png", "animation": "walk",
        "sheet": {"path": "art/hero_walk.png", "columns": 4, "rows": 1}})");
    // The artist's second draft moves it back; packed in its place, the walk holds together.
    (void)slash::platform::write_file("game/art/hero_walk_v2.png", walk_sheet(false));
    call(game, "sprite.sheet", R"({"path": "sprites/hero.png", "animation": "walk",
        "sheet": {"path": "art/hero_walk_v2.png", "columns": 4, "rows": 1}})");

    // sprite.check measures any animation the project has: the slime's hop again, its colors
    // against the first frame's and against the reference's.
    call(game, "sprite.check", R"({"path": "sprites/slime.frames.json", "animation": "hop"})");
    call(game, "sprite.check",
         R"({"path": "sprites/slime.frames.json", "animation": "hop",
        "reference": ")" +
             reference["id"].as_string() + R"("})");
    std::printf(
        "game/sprites/hero.frames.json %s\n",
        json::write(json::parse(slash::platform::read_file("game/sprites/hero.frames.json").value())
                        .value(),
                    json::Style::Compact)
            .c_str());

    // The scene plays both.
    call(game, "scene.open", R"({"path": "main.scene.json"})");
    call(game, "step", R"({"ticks": 25})");
    command::Reply slime = game.call(
        "entity.get", json::parse(R"({"id": "slime", "components": ["Flipbook2D"]})").value());
    std::printf("the slime shows hop frame %lld after 25 ticks\n",
                static_cast<long long>(slime.value["components"]["Flipbook2D"]["frame"].as_int()));
    return 0;
}
