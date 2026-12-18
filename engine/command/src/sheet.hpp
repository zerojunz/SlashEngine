#pragma once

#include "slash/command/session.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <span>
#include <string_view>

// The canvas a character sheet is laid out on: a pixel buffer with blits that fit images into
// rects, text in the project's fonts and palette swatches.
namespace slash::command::sheet {

// A rectangle on the canvas, in pixels from its top-left corner.
struct Rect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// A pixel buffer drawn on the CPU, so a sheet comes out the same bytes on every machine.
class Canvas {
public:
    // A canvas of width by height pixels filled with the background color.
    Canvas(int width, int height, Vec4 background);

    // Fills a rect with a color, blended over what is already there.
    void fill(Rect rect, Vec4 color);

    // Fits an image inside a rect keeping its aspect, centers it horizontally and stands it on
    // the rect's bottom edge, blends it over the canvas and returns the rect it covered.
    Rect blit(const render::Image& image, Rect into);

    // Draws text in the project's fonts, blended over the canvas, and returns the rect of the
    // stamp it drew, whose top-left is (x, y). The glyphs start two pixels inside it (the stamp's
    // margin). size is rounded to a whole pixel.
    Result<Rect> text(Session& session, std::string_view text, int x, int y, float size,
                      Vec4 color);

    [[nodiscard]] render::Image& image();
    [[nodiscard]] const render::Image& image() const;

private:
    render::Image image_;
};

// A color of a palette, marked when the storyboard's palette lacks it.
struct Swatch {
    Vec4 color;
    bool in_palette = true;
};

// Draws the colors as squares left to right across row, each with its hex code beneath, and a
// red corner mark on each square whose color the palette lacks. Hex codes need squares at least
// 40 pixels apart and room beneath them in the row; without it the squares take the whole row
// and the codes are left out. Codes are dark over a light background and light over a dark one.
void swatches(Canvas& canvas, Session& session, std::span<const Swatch> colors, Rect row);

} // namespace slash::command::sheet
