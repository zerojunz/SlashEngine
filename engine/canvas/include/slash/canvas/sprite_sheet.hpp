#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace slash::canvas {

using Rgba = std::array<std::uint8_t, 4>;

[[nodiscard]] Result<std::vector<render::Image>>
slice_sheet(const render::Image& sheet, int columns, int rows, bool skip_empty);

struct PackedSheet {
    render::Image atlas;
    int columns = 0;
    int rows = 0;
    int cell_width = 0;
    int cell_height = 0;
};

[[nodiscard]] Result<PackedSheet> pack_frames(const std::vector<render::Image>& frames,
                                              int columns);

[[nodiscard]] std::vector<Rgba> palette_of(const render::Image& image, int count);
void quantize(render::Image& image, const std::vector<Rgba>& palette);
[[nodiscard]] std::optional<Rgba> outline_of(const render::Image& image);
void draw_outline(render::Image& image, Rgba color);

struct FrameIssue {
    int frame = 0;
    std::string kind;
    double value = 0;
    std::string message;
};

struct SheetCheck {
    int frames = 0;
    int cell_width = 0;
    int cell_height = 0;
    double min_iou = 1.0;
    double mean_iou = 1.0;
    double max_jump = 0.0;
    double max_size_change = 0.0;
    int colors = 0;
    double max_palette_drift = 0.0;
    std::vector<FrameIssue> issues;
};

[[nodiscard]] float silhouette_overlap(const render::Image& a, const render::Image& b);

[[nodiscard]] SheetCheck check_frames(const std::vector<render::Image>& frames, bool loop,
                                      const std::vector<Rgba>& palette = {});
[[nodiscard]] json::Value to_json(const SheetCheck& check);

[[nodiscard]] std::string hex_color(Rgba color);

}
