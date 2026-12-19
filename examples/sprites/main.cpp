
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace {

namespace canvas = slash::canvas;
namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace world = slash::world;

void check(const slash::Result<void>& result) {
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error().message.c_str());
        std::exit(1);
    }
}

void write_sheet(const char* path) {
    constexpr std::uint32_t kFrame = 16;
    constexpr std::array<std::array<std::uint8_t, 4>, 4> kColors{{
        {255, 0, 0, 255},
        {0, 255, 0, 255},
        {0, 0, 255, 255},
        {255, 255, 255, 255},
    }};
    render::Image sheet{.width = kFrame * 4, .height = kFrame, .pixels = {}};
    sheet.pixels.resize(std::size_t{sheet.width} * sheet.height * 4);
    for (std::uint32_t y = 0; y < sheet.height; ++y) {
        for (std::uint32_t x = 0; x < sheet.width; ++x) {
            const std::size_t at = ((std::size_t{y} * sheet.width) + x) * 4;
            for (std::size_t channel = 0; channel < 4; ++channel) {
                sheet.pixels[at + channel] = kColors.at(x / kFrame).at(channel);
            }
        }
    }
    check(slash::platform::write_file(path, render::encode_png(sheet).value()));
    std::printf("wrote %s: %ux%u, 4 frames\n", path, sheet.width, sheet.height);
}

void call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
}

}

int main() {
    write_sheet("hero.png");

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.capture_logs = false;
    command::Session session(components, commands, options);

    call(session, "scene.open", R"({"path": "main.scene.json"})");
    call(session, "events.subscribe", R"({"kinds": ["animation_finished"]})");
    call(session, "step", R"({"ticks": 3, "tick_seconds": 0.0625})");
    call(session, "entity.get", R"({"id": "hero", "components": ["Flipbook2D", "Sprite2D"],
        "omit_defaults": true})");
    call(session, "component.set", R"({"id": "hero", "components": {"Flipbook2D":
        {"animation": "jump", "frame": 0, "frame_progress": 0}}})");
    call(session, "run.until", R"({"with": ["Flipbook2D"], "tick_seconds": 0.0625,
        "where": [{"component": "Flipbook2D", "field": "playing", "op": "==", "value": false}],
        "include": ["Flipbook2D"]})");
    call(session, "events.read", R"({"subscription": "events_1"})");

    const world::World& game = session.world();
    const entt::entity sign = game.find("sign");
    const auto quad = canvas::sprite_quad(game.ecs().get<world::Sprite2D>(sign),
                                          game.ecs().get<world::Transform2D>(sign), 64, 16)
                          .value();
    std::puts("sign corners (x, y, u, v):");
    for (const std::size_t corner : std::array<std::size_t, 4>{0, 1, 4, 2}) {
        const render::Vertex2D& vertex = quad.at(corner);
        std::printf("  %g, %g, %g, %g\n", vertex.x, vertex.y, vertex.u, vertex.v);
    }

    world::Transform2D before;
    before.rotation = 3.0F;
    world::Transform2D now;
    now.position = {10.0F, 0.0F};
    now.rotation = -3.0F;
    const world::Transform2D halfway = canvas::interpolate(before, now, 0.5);
    std::printf("halfway: position %g, %g, rotation %.4f\n", halfway.position.x, halfway.position.y,
                halfway.rotation);

    const auto device =
        render::create_device_or_null({.window = nullptr, .driver = "auto", .debug = false});
    canvas::CanvasRenderer renderer(*device, session.assets());
    const render::TextureId target = device
                                         ->create_texture({.width = 128,
                                                           .height = 96,
                                                           .filter = render::Filter::Linear,
                                                           .render_target = true})
                                         .value();
    check(renderer.draw(game, {.target = target,
                               .clear = render::kDefaultClearColor,
                               .width = 0.0F,
                               .height = 0.0F,
                               .interpolation = 1.0,
                               .texture_filter = render::Filter::Nearest}));
    const render::Stats stats = device->stats();
    std::printf("sprites drawn: %zu, GPU draws: %llu, triangles: %llu, textures: %u\n",
                renderer.sprites_drawn(), static_cast<unsigned long long>(stats.draws),
                static_cast<unsigned long long>(stats.triangles), stats.textures);
    return 0;
}
