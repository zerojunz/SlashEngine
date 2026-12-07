#include "slash/editor/editor.hpp"
#include "slash/render/image.hpp"
#include "slash/ui/ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

namespace slash::editor {

Frame::Frame(render::RenderDevice& device, asset::Assets& assets)
    : device_(&device), assets_(&assets),
      canvas_(std::make_unique<canvas::CanvasRenderer>(device, assets)) {}

Frame::~Frame() {
    canvas_.reset();
    if (target_ != render::TextureId::None) {
        device_->destroy_texture(target_);
    }
}

Result<void> Frame::draw(Editor& editor, const world::World& game,
                         canvas::CanvasRenderer& game_canvas, canvas::CanvasOptions game_options,
                         const canvas::CanvasOptions& window_options) {
    // The viewport's pixels at the window's density.
    const Rect viewport = editor.viewport();
    const float view_width = to_float(viewport.size.x);
    const float view_height = to_float(viewport.size.y);
    const float density =
        window_options.width > 0.0F && window_options.pixel_width > 0
            ? static_cast<float>(window_options.pixel_width) / window_options.width
            : 1.0F;
    const auto width = static_cast<std::uint32_t>(std::max(1.0F, std::round(view_width * density)));
    const auto height =
        static_cast<std::uint32_t>(std::max(1.0F, std::round(view_height * density)));
    if (target_ != render::TextureId::None &&
        (width != target_width_ || height != target_height_)) {
        canvas_->set_target(kViewportTarget, render::TextureId::None, 0, 0);
        device_->destroy_texture(target_);
        target_ = render::TextureId::None;
    }
    if (target_ == render::TextureId::None) {
        auto made = device_->create_texture({.width = width,
                                             .height = height,
                                             .filter = render::Filter::Linear,
                                             .render_target = true});
        if (!made) {
            return made.error();
        }
        target_ = made.value();
        target_width_ = width;
        target_height_ = height;
    }

    game_options.target = target_;
    game_options.width = std::max(1.0F, view_width);
    game_options.height = std::max(1.0F, view_height);
    game_options.pixel_width = width;
    game_options.pixel_height = height;
    // The editor camera's views in Edit mode, and what the frame drew, to pick and outline.
    if (auto view = editor.view2d()) {
        game_options.view2d = view;
    }
    if (auto view = editor.view3d()) {
        game_options.view3d = view;
    }
    game_options.contents = &contents_;
    if (auto drawn = game_canvas.draw(game, game_options); !drawn) {
        return drawn;
    }
    editor.frame_drawn(contents_, *assets_);
    // A prompt that sends the view gets this frame of it.
    if (editor.wants_view()) {
        std::string png;
        if (auto pixels = device_->read_texture(target_)) {
            if (auto encoded = render::encode_png(pixels.value())) {
                png = std::move(encoded).value();
            }
        }
        editor.view_drawn(std::move(png));
    }

    canvas_->set_target(kViewportTarget, target_, width, height);
    ui::set_target_size(editor.ui(), kViewportTarget,
                        {static_cast<float>(width), static_cast<float>(height)});
    return canvas_->draw(*editor.world(), window_options);
}

} // namespace slash::editor
