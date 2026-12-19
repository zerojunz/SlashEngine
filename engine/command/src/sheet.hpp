#pragma once

#include "slash/command/session.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace slash::command::sheet {

struct Rect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

class Canvas {
public:
    Canvas(int width, int height, Vec4 background);

    void fill(Rect rect, Vec4 color);

    Rect blit(const render::Image& image, Rect into);

    Result<Rect> text(Session& session, std::string_view text, int x, int y, float size,
                      Vec4 color);

    [[nodiscard]] render::Image& image();
    [[nodiscard]] const render::Image& image() const;

private:
    render::Image image_;
};

struct Swatch {
    Vec4 color;
    bool in_palette = true;
};

void swatches(Canvas& canvas, Session& session, std::span<const Swatch> colors, Rect row);

}
