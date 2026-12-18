#include "sheet.hpp"

#include "procedural.hpp"

#include "slash/canvas/sprite_sheet.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/render/image.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace slash::command::sheet {
namespace {

constexpr std::uint32_t kOpaque = 255;

std::uint8_t to_byte(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

// The byte offset of a pixel in an RGBA buffer of width pixels a row.
std::size_t pixel_offset(std::uint32_t width, int x, int y) {
    return ((static_cast<std::size_t>(y) * width) + static_cast<std::size_t>(x)) * 4;
}

// Blends a source pixel over a destination pixel in place, source over destination, in straight
// alpha with whole-number math, so the same input makes the same bytes everywhere.
void blend_over(std::uint8_t* into, const std::uint8_t* from) {
    const std::uint32_t source_alpha = from[3];
    if (source_alpha == 0) {
        return;
    }
    if (source_alpha == kOpaque) {
        into[0] = from[0];
        into[1] = from[1];
        into[2] = from[2];
        into[3] = static_cast<std::uint8_t>(kOpaque);
        return;
    }
    const std::uint32_t dest_alpha = into[3];
    const std::uint32_t out_alpha =
        source_alpha + ((dest_alpha * (kOpaque - source_alpha)) / kOpaque);
    if (out_alpha == 0) {
        into[0] = 0;
        into[1] = 0;
        into[2] = 0;
        into[3] = 0;
        return;
    }
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const std::uint64_t source =
            static_cast<std::uint64_t>(from[channel]) * source_alpha * kOpaque;
        const std::uint64_t dest =
            static_cast<std::uint64_t>(into[channel]) * dest_alpha * (kOpaque - source_alpha);
        const std::uint64_t mixed =
            (source + dest) / (static_cast<std::uint64_t>(out_alpha) * kOpaque);
        into[channel] = static_cast<std::uint8_t>(std::min<std::uint64_t>(mixed, kOpaque));
    }
    into[3] = static_cast<std::uint8_t>(out_alpha);
}

// Whether the canvas is light at (x, y): a pixel clear or brighter than mid-gray by luma.
bool light_under(const Canvas& canvas, int x, int y) {
    const render::Image& image = canvas.image();
    if (x < 0 || y < 0 || std::cmp_greater_equal(x, image.width) ||
        std::cmp_greater_equal(y, image.height)) {
        return true;
    }
    const std::uint8_t* pixel = &image.pixels[pixel_offset(image.width, x, y)];
    if (pixel[3] == 0) {
        return true;
    }
    const std::uint32_t luma = (pixel[0] * 299U) + (pixel[1] * 587U) + (pixel[2] * 114U);
    return luma >= 128U * 1000U;
}

} // namespace

Canvas::Canvas(int width, int height, Vec4 background) {
    image_.width = static_cast<std::uint32_t>(std::max(width, 0));
    image_.height = static_cast<std::uint32_t>(std::max(height, 0));
    image_.pixels.assign(static_cast<std::size_t>(image_.width) * image_.height * 4, 0);
    if (image_.width > 0 && image_.height > 0) {
        fill({0, 0, static_cast<int>(image_.width), static_cast<int>(image_.height)}, background);
    }
}

void Canvas::fill(Rect rect, Vec4 color) {
    const std::uint8_t pixel[4] = {to_byte(color.x), to_byte(color.y), to_byte(color.z),
                                   to_byte(color.w)};
    const int left = std::max(rect.x, 0);
    const int top = std::max(rect.y, 0);
    const int right = std::min(rect.x + rect.width, static_cast<int>(image_.width));
    const int bottom = std::min(rect.y + rect.height, static_cast<int>(image_.height));
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            blend_over(&image_.pixels[pixel_offset(image_.width, x, y)], pixel);
        }
    }
}

Rect Canvas::blit(const render::Image& image, Rect into) {
    if (image.width == 0 || image.height == 0 || into.width <= 0 || into.height <= 0 ||
        image_.width == 0 || image_.height == 0) {
        return {into.x, into.y, 0, 0};
    }
    std::uint32_t fit_width = static_cast<std::uint32_t>(into.width);
    auto fit_height = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(image.height) * fit_width) / image.width);
    if (fit_height > static_cast<std::uint32_t>(into.height)) {
        fit_height = static_cast<std::uint32_t>(into.height);
        fit_width = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(image.width) * fit_height) / image.height);
    }
    const render::Image fitted =
        render::resize_image(image, std::max(fit_width, 1U), std::max(fit_height, 1U));
    // Centered across the rect, standing on its bottom edge.
    const int left = into.x + ((into.width - static_cast<int>(fitted.width)) / 2);
    const int top = into.y + (into.height - static_cast<int>(fitted.height));
    for (std::uint32_t row = 0; row < fitted.height; ++row) {
        const int y = top + static_cast<int>(row);
        if (y < 0 || y >= static_cast<int>(image_.height)) {
            continue;
        }
        for (std::uint32_t column = 0; column < fitted.width; ++column) {
            const int x = left + static_cast<int>(column);
            if (x < 0 || x >= static_cast<int>(image_.width)) {
                continue;
            }
            blend_over(&image_.pixels[pixel_offset(image_.width, x, y)],
                       &fitted.pixels[pixel_offset(fitted.width, static_cast<int>(column),
                                                   static_cast<int>(row))]);
        }
    }
    return {left, top, static_cast<int>(fitted.width), static_cast<int>(fitted.height)};
}

Result<Rect> Canvas::text(Session& session, std::string_view text, int x, int y, float size,
                          Vec4 color) {
    json::Value settings = json::Object{};
    settings["text"] = std::string(text);
    settings["size"] = static_cast<std::int64_t>(std::lround(size));
    settings["color"] = json::Array{static_cast<double>(color.x), static_cast<double>(color.y),
                                    static_cast<double>(color.z), static_cast<double>(color.w)};
    auto drawn = draw_text_stamp(session, settings, 0, 0);
    if (!drawn) {
        return drawn.error();
    }
    const render::Image& stamp = drawn.value();
    for (std::uint32_t row = 0; row < stamp.height; ++row) {
        const int py = y + static_cast<int>(row);
        if (py < 0 || py >= static_cast<int>(image_.height)) {
            continue;
        }
        for (std::uint32_t column = 0; column < stamp.width; ++column) {
            const int px = x + static_cast<int>(column);
            if (px < 0 || px >= static_cast<int>(image_.width)) {
                continue;
            }
            blend_over(&image_.pixels[pixel_offset(image_.width, px, py)],
                       &stamp.pixels[pixel_offset(stamp.width, static_cast<int>(column),
                                                  static_cast<int>(row))]);
        }
    }
    return Rect{x, y, static_cast<int>(stamp.width), static_cast<int>(stamp.height)};
}

render::Image& Canvas::image() {
    return image_;
}

const render::Image& Canvas::image() const {
    return image_;
}

void swatches(Canvas& canvas, Session& session, std::span<const Swatch> colors, Rect row) {
    const int count = static_cast<int>(colors.size());
    if (count == 0 || row.width <= 0 || row.height <= 0) {
        return;
    }
    constexpr int kGap = 8;
    constexpr float kLabelMinSize = 8.0F;
    constexpr float kLabelMaxSize = 16.0F;
    // A line of Roboto is about 1.17 times its size tall, and a stamp has a two-pixel margin
    // on each side.
    constexpr float kLabelLineHeight = 1.25F;
    constexpr int kLabelMargin = 4;
    // A hex code at the smallest size is about 35 pixels wide.
    constexpr int kLabelMinCell = 40;
    constexpr Vec4 kLightLabel{0.86F, 0.87F, 0.89F, 1.0F};
    constexpr Vec4 kDarkLabel{0.14F, 0.15F, 0.17F, 1.0F};
    constexpr Vec4 kMissingColor{1.0F, 0.0F, 0.0F, 1.0F};
    const int cell = std::max(1, (row.width - (kGap * (count - 1))) / count);
    const float label_size =
        std::clamp(static_cast<float>(cell) / 5.0F, kLabelMinSize, kLabelMaxSize);
    const int label_height =
        static_cast<int>(std::ceil(label_size * kLabelLineHeight)) + kLabelMargin;
    // Each square leaves a gap and room for its hex code beneath it inside the row, when the
    // codes fit.
    const bool labels = cell >= kLabelMinCell && row.height > label_height + kGap;
    const int side =
        std::max(1, std::min(cell, labels ? row.height - label_height - kGap : row.height));
    const int mark = std::min(side, std::max(3, side / 5));
    for (int i = 0; i < count; ++i) {
        const Swatch& swatch = colors[static_cast<std::size_t>(i)];
        const int x = row.x + (i * (cell + kGap));
        canvas.fill({x, row.y, side, side}, swatch.color);
        if (!swatch.in_palette) {
            canvas.fill({x + side - mark, row.y, mark, mark}, kMissingColor);
        }
        if (!labels) {
            continue;
        }
        const std::string hex =
            canvas::hex_color({to_byte(swatch.color.x), to_byte(swatch.color.y),
                               to_byte(swatch.color.z), to_byte(swatch.color.w)});
        const int label_y = row.y + side + kGap;
        auto drawn = canvas.text(session, hex, x, label_y, label_size,
                                 light_under(canvas, x, label_y) ? kDarkLabel : kLightLabel);
        if (!drawn) {
            log::warn("could not draw a swatch's hex code",
                      {{"text", hex}, {"reason", drawn.error().message}});
        }
    }
}

} // namespace slash::command::sheet
