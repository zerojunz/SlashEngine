#pragma once

#include "values.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace slash::command {

// Draws a stage's world at `size`, writes the PNG to `full` and says where it is (`out`), its
// size and how much of the frame differs from the clear color.
inline Result<json::Value> capture_stage(Session& session, world::World& world,
                                         asset::Assets& assets, Vec2 size, const std::string& out,
                                         const std::string& full) {
    canvas::CaptureOptions options;
    options.viewport = size;
    auto image = canvas::capture(world, assets, options);
    if (!image) {
        return image.error();
    }
    const render::Image& picture = image.value().image;
    std::size_t changed = 0;
    const std::size_t pixels = picture.pixels.size() / 4;
    for (std::size_t i = 0; i < pixels; ++i) {
        const std::size_t at = i * 4;
        if (picture.pixels[at] != picture.pixels[0] ||
            picture.pixels[at + 1] != picture.pixels[1] ||
            picture.pixels[at + 2] != picture.pixels[2]) {
            ++changed;
        }
    }
    auto png = render::encode_png(picture);
    if (!png) {
        return png.error();
    }
    if (auto written = session.write_file(full, png.value()); !written) {
        return written.error();
    }
    json::Value shot;
    shot["path"] = out;
    shot["size"] = json::Array{static_cast<std::int64_t>(picture.width),
                               static_cast<std::int64_t>(picture.height)};
    shot["covered"] =
        pixels == 0 ? 0.0 : rounded(static_cast<double>(changed) / static_cast<double>(pixels));
    return shot;
}

} // namespace slash::command
