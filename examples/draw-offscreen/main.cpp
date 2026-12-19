
#include "slash/render/device.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

namespace render = slash::render;

using Rgba = std::array<std::uint8_t, 4>;

std::vector<render::Vertex2D> rect(float x0, float y0, float x1, float y1, Rgba rgba) {
    const render::Vertex2D top_left{.x = x0, .y = y0, .u = 0.0F, .v = 0.0F, .rgba = rgba};
    const render::Vertex2D top_right{.x = x1, .y = y0, .u = 1.0F, .v = 0.0F, .rgba = rgba};
    const render::Vertex2D bottom_left{.x = x0, .y = y1, .u = 0.0F, .v = 1.0F, .rgba = rgba};
    const render::Vertex2D bottom_right{.x = x1, .y = y1, .u = 1.0F, .v = 1.0F, .rgba = rgba};
    return {top_left, top_right, bottom_left, top_right, bottom_right, bottom_left};
}

void check(const slash::Result<void>& result) {
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error().message.c_str());
        std::exit(1);
    }
}

}

int main() {
    const auto device =
        render::create_device_or_null({.window = nullptr, .driver = "auto", .debug = false});

    const render::TextureId target = device
                                         ->create_texture({.width = 64,
                                                           .height = 64,
                                                           .filter = render::Filter::Linear,
                                                           .render_target = true})
                                         .value();
    const std::vector<std::uint8_t> checker_texels{
        255, 255, 255, 255, 0,   0,   0,   255,
        0,   0,   0,   255, 255, 255, 255, 255,
    };
    const render::TextureId checker = device
                                          ->create_texture({.width = 2,
                                                            .height = 2,
                                                            .filter = render::Filter::Nearest,
                                                            .render_target = false},
                                                           checker_texels)
                                          .value();

    const render::Color clear{.r = 0.2F, .g = 0.4F, .b = 0.6F, .a = 1.0F};
    if (!device->begin_frame({.target = target, .clear = clear, .view = {}}).value()) {
        return 1;
    }
    check(device->draw(render::TextureId::None, rect(8, 8, 24, 24, {255, 0, 0, 255})));
    check(device->draw(render::TextureId::None, rect(40, 8, 56, 24, {0, 255, 0, 255})));
    check(device->draw(checker, rect(8, 32, 56, 56, {255, 255, 255, 255})));

    std::vector<render::Vertex2D> four = rect(0, 0, 4, 4, {255, 255, 255, 255});
    four.resize(4);
    std::printf("draw 4 vertices: %s\n",
                device->draw(render::TextureId::None, four).error().message.c_str());
    check(device->end_frame());

    const render::Image image = device->read_texture(target).value();
    const std::size_t corner = ((std::size_t{60} * image.width) + 60) * 4;
    std::printf("image: %ux%u, pixel (60, 60) = %u,%u,%u,%u\n", image.width, image.height,
                image.pixels[corner], image.pixels[corner + 1], image.pixels[corner + 2],
                image.pixels[corner + 3]);

    const render::Stats stats = device->stats();
    std::printf("frames: %llu, GPU draws: %llu, triangles: %llu, textures: %u\n",
                static_cast<unsigned long long>(stats.frames),
                static_cast<unsigned long long>(stats.draws),
                static_cast<unsigned long long>(stats.triangles), stats.textures);
    return 0;
}
