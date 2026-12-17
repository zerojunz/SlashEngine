#include "thumbnail.hpp"

#include "slash/canvas/canvas.hpp"
#include "slash/command/session.hpp"
#include "slash/core/log.hpp"
#include "slash/render/image.hpp"
#include "slash/ui/ui.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace slash::command {

std::optional<history::SnapshotFrame> draw_thumbnail(Session& session) {
    const Vec2 viewport = ui::settings(session.world()).viewport;
    double scale = 1.0;
    if (viewport.x > kThumbnailBox) {
        scale = static_cast<double>(kThumbnailBox) / viewport.x;
    }
    if (viewport.y > kThumbnailBox) {
        scale = std::min(scale, static_cast<double>(kThumbnailBox) / viewport.y);
    }
    auto captured =
        canvas::capture(session.world(), session.assets(), {.scale = static_cast<float>(scale)});
    if (!captured) {
        log::warn("the world could not be drawn for a thumbnail",
                  {{"error", captured.error().message}});
        return std::nullopt;
    }
    auto encoded = render::encode_png(captured.value().image);
    if (!encoded) {
        log::warn("a thumbnail could not be encoded", {{"error", encoded.error().message}});
        return std::nullopt;
    }
    history::SnapshotFrame frame;
    frame.png = std::move(encoded).value();
    frame.width = static_cast<int>(captured.value().image.width);
    frame.height = static_cast<int>(captured.value().image.height);
    return frame;
}

} // namespace slash::command
