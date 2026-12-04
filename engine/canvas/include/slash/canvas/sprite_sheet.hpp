#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Sprite sheets: one animation's frames cut from a sheet, packed into an atlas of equal cells
// that a .frames.json names by "hframes" and "vframes", held to one palette and outline, and
// measured for how well each frame follows the last (sprite.sheet and sprite.check).
namespace slash::canvas {

using Rgba = std::array<std::uint8_t, 4>;

// The frames in a sheet of columns by rows cells, left to right, then down. Cells with no
// opaque pixel are left out when skip_empty is set. The sheet's width and height must divide by
// columns and rows.
[[nodiscard]] Result<std::vector<render::Image>>
slice_sheet(const render::Image& sheet, int columns, int rows, bool skip_empty);

struct PackedSheet {
    render::Image atlas;
    int columns = 0;
    int rows = 0;
    int cell_width = 0;
    int cell_height = 0;
};

// The frames in cells as big as the biggest, columns to a row (0: as square as it can be), each
// frame centered across its cell and standing on its bottom, as a character's feet do.
[[nodiscard]] Result<PackedSheet> pack_frames(const std::vector<render::Image>& frames,
                                              int columns);

// The image's colors, most used first, at most count; pixels under half alpha are left out.
[[nodiscard]] std::vector<Rgba> palette_of(const render::Image& image, int count);
// Every pixel at or over half alpha takes the nearest palette color and full alpha; the rest
// become clear.
void quantize(render::Image& image, const std::vector<Rgba>& palette);
// The color most of the shape's edge pixels (opaque, next to a clear pixel or the border) have,
// when at least 60% of them have it: the outline the artist drew.
[[nodiscard]] std::optional<Rgba> outline_of(const render::Image& image);
// Gives the shape's edge pixels that color.
void draw_outline(render::Image& image, Rgba color);

// One frame that doesn't follow the one before it.
struct FrameIssue {
    int frame = 0;    // the frame that changed, from 0
    std::string kind; // "empty", "silhouette", "jump", "size" or "palette"
    double value = 0; // what was measured, as in SheetCheck
    std::string message;
};

// How consistent an animation's frames are, each with the one before it (and the first with the
// last, when it loops).
struct SheetCheck {
    int frames = 0;
    int cell_width = 0;
    int cell_height = 0;
    // Silhouette overlap (intersection over union of the opaque pixels): the least and the mean.
    double min_iou = 1.0;
    double mean_iou = 1.0;
    // The most the shape's center moved, in pixels, and the most its width or height changed, as
    // a share of the bigger.
    double max_jump = 0.0;
    double max_size_change = 0.0;
    // Colors in all frames, and the biggest share of a frame's pixels in colors the first frame
    // (or the palette checked against) lacks.
    int colors = 0;
    double max_palette_drift = 0.0;
    std::vector<FrameIssue> issues;
};

// Measures the frames. Issues: an empty frame, overlap under 0.5, a jump over 15% of the cell's
// bigger side, a size change over 25%, and drift over 10%. Drift is from palette when it has
// colors (a reference's), else from the first frame's.
[[nodiscard]] SheetCheck check_frames(const std::vector<render::Image>& frames, bool loop,
                                      const std::vector<Rgba>& palette = {});
[[nodiscard]] json::Value to_json(const SheetCheck& check);

// "#rrggbb", or "#rrggbbaa" when the color isn't opaque.
[[nodiscard]] std::string hex_color(Rgba color);

} // namespace slash::canvas
