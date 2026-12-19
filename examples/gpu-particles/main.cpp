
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

#include <algorithm>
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

void write_dot() {
    constexpr std::uint32_t kSize = 8;
    render::Image image{.width = kSize, .height = kSize, .pixels = {}};
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const int dx = (static_cast<int>(x) * 2) - 7;
            const int dy = (static_cast<int>(y) * 2) - 7;
            const int alpha = std::clamp(255 - (((dx * dx) + (dy * dy)) * 4), 0, 255);
            image.pixels.insert(image.pixels.end(),
                                {255, 255, 255, static_cast<std::uint8_t>(alpha)});
        }
    }
    check(slash::platform::write_file("dot.png", render::encode_png(image).value()));
    std::puts("wrote dot.png: 8x8");
}

void write_streak() {
    constexpr std::uint32_t kWidth = 8;
    constexpr std::uint32_t kHeight = 32;
    render::Image image{.width = kWidth, .height = kHeight, .pixels = {}};
    for (std::uint32_t y = 0; y < kHeight; ++y) {
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            const int dx = (static_cast<int>(x) * 2) - 7;
            const int across = 255 - (dx * dx * 5);
            const int alpha = std::clamp(
                across * static_cast<int>(kHeight - y) / static_cast<int>(kHeight), 0, 255);
            image.pixels.insert(image.pixels.end(),
                                {255, 255, 255, static_cast<std::uint8_t>(alpha)});
        }
    }
    check(slash::platform::write_file("streak.png", render::encode_png(image).value()));
    std::puts("wrote streak.png: 8x32");
}

json::Value call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
    return reply.value;
}

}

int main() {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.capture_logs = false;
    command::Session session(components, commands, options);

    write_dot();
    write_streak();
    call(session, "scene.open", R"({"path": "main.scene.json"})");

    call(session, "particles.eval", R"({"id": "fire", "time": 0.5})");
    call(session, "events.subscribe", R"({"kinds": ["finished"]})");
    call(session, "step", R"({"ticks": 30})");
    call(session, "particles.eval", R"({"id": "fire"})");

    call(session, "particles.eval", R"({"id": "sparks", "list": true, "max_results": 2})");
    call(session, "particles.eval", R"({"id": "snow"})");
    call(session, "particles.eval", R"({"id": "smoke", "list": true, "max_results": 2})");

    call(session, "step", R"({"ticks": 30})");
    call(session, "events.read", R"({"subscription": "events_1"})");
    call(session, "entity.get",
         R"({"id": "sparks", "components": ["GpuEmitter2D"], "omit_defaults": true})");
    call(session, "component.set",
         R"({"id": "sparks", "components": {"GpuEmitter2D": {"emitting": true}}})");
    call(session, "step", R"({"ticks": 30})");
    call(session, "particles.eval", R"({"id": "sparks", "list": true, "max_results": 2})");

    call(session, "particles.eval", R"({"id": "rain", "list": true, "max_results": 3})");

    call(session, "particles.eval", R"({"id": "rockets"})");
    call(session, "particles.eval", R"({"id": "burst"})");

    call(session, "particles.eval", R"({"id": "comets", "list": true, "max_results": 1})");

    call(session, "particles.eval", R"({"id": "fireflies", "list": true, "max_results": 2})");

    check(slash::platform::write_file("broken.particles.json",
                                      R"({"format": 1, "emission_shape": "sphear"})"));
    call(session, "component.set",
         R"({"id": "fire", "components": {"GpuEmitter2D": {"process_material":
             "broken.particles.json"}}})");
    call(session, "particles.eval", R"({"id": "fire"})");
    call(session, "undo", "{}");

    call(session, "frame.capture", R"({"points": [[80, 140], [130, 140]]})");

    const auto device =
        render::create_device_or_null({.window = nullptr, .driver = "auto", .debug = false});
    canvas::CanvasRenderer renderer(*device, session.assets());
    const render::TextureId target = device
                                         ->create_texture({.width = 320,
                                                           .height = 180,
                                                           .filter = render::Filter::Linear,
                                                           .render_target = true})
                                         .value();
    check(renderer.draw(session.world(), {.target = target,
                                          .clear = render::kDefaultClearColor,
                                          .width = 0.0F,
                                          .height = 0.0F,
                                          .interpolation = 1.0,
                                          .texture_filter = render::Filter::Linear,
                                          .time = 0.0}));
    std::printf("particles drawn: %zu, GPU draws: %llu\n", renderer.particles_drawn(),
                static_cast<unsigned long long>(device->stats().draws));
    return 0;
}
