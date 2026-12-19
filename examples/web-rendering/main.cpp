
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
#include <memory>
#include <string>
#include <vector>

namespace {

namespace canvas = slash::canvas;
namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace world = slash::world;

using Rgba = std::array<std::uint8_t, 4>;

void check(const slash::Result<void>& result) {
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error().message.c_str());
        std::exit(1);
    }
}

void write_png(const char* path, std::uint32_t width, std::uint32_t height, Rgba color) {
    render::Image image{.width = width, .height = height, .pixels = {}};
    for (std::uint32_t i = 0; i < width * height; ++i) {
        image.pixels.insert(image.pixels.end(), color.begin(), color.end());
    }
    check(slash::platform::write_file(path, render::encode_png(image).value()));
}

char what(const render::Image& image, std::uint32_t x, std::uint32_t y) {
    struct Named {
        char symbol;
        Rgba color;
    };
    constexpr std::array<Named, 5> kColors{{{'.', {64, 128, 255, 255}},
                                            {'#', {120, 72, 32, 255}},
                                            {'o', {255, 220, 0, 255}},
                                            {'t', {0, 153, 0, 255}},
                                            {'h', {255, 128, 128, 255}}}};
    const std::size_t at = ((std::size_t{y} * image.width) + x) * 4;
    char best = '?';
    int best_distance = 3 * 16 * 16;
    for (const Named& named : kColors) {
        int distance = 0;
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const int d = int{image.pixels[at + channel]} - int{named.color.at(channel)};
            distance += d * d;
        }
        if (distance < best_distance) {
            best_distance = distance;
            best = named.symbol;
        }
    }
    return best;
}

}

int main() {
    write_png("ground.png", 32, 3, {120, 72, 32, 255});
    write_png("hero.png", 4, 5, {255, 0, 0, 255});
    write_png("sun.png", 4, 4, {255, 220, 0, 255});
    write_png("white.png", 1, 1, {255, 255, 255, 255});

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.capture_logs = false;
    command::Session session(components, commands, options);
    const command::Reply opened =
        session.call("scene.open", json::parse(R"({"path": "main.scene.json"})").value());
    std::printf("scene.open: %s\n", json::write(opened.value, json::Style::Compact).c_str());

    auto created =
        render::create_device({.window = nullptr, .driver = "opengl_es", .debug = false});
    const std::unique_ptr<render::RenderDevice> device =
        created ? std::move(created).value() : render::create_software_device();

    canvas::CanvasRenderer renderer(*device, session.assets());
    const render::TextureId target = device
                                         ->create_texture({.width = 32,
                                                           .height = 12,
                                                           .filter = render::Filter::Nearest,
                                                           .render_target = true})
                                         .value();
    check(renderer.draw(session.world(), {.target = target,
                                          .clear = {.r = 0.25F, .g = 0.5F, .b = 1.0F, .a = 1.0F},
                                          .width = 0.0F,
                                          .height = 0.0F,
                                          .interpolation = 1.0,
                                          .texture_filter = render::Filter::Nearest,
                                          .time = 0.0}));
    const render::Image image = device->read_texture(target).value();
    for (std::uint32_t y = 0; y < image.height; ++y) {
        std::string row;
        for (std::uint32_t x = 0; x < image.width; ++x) {
            row += what(image, x, y);
        }
        std::printf("%s\n", row.c_str());
    }
    const render::Stats stats = device->stats();
    std::printf("sprites drawn: %zu, draws: %llu, triangles: %llu\n", renderer.sprites_drawn(),
                static_cast<unsigned long long>(stats.draws),
                static_cast<unsigned long long>(stats.triangles));
    return 0;
}
