#pragma once

#include "slash/history/snapshot.hpp"

#include <optional>

// Frames for what the history keeps: private to the commands.
namespace slash::command {

class Session;

// How wide a thumbnail may be, in pixels.
inline constexpr int kThumbnailWidth = 480;

// The session's world drawn on the CPU at most kThumbnailWidth wide, as PNG; nullopt (with a
// logged warning) when it can't be drawn.
[[nodiscard]] std::optional<history::SnapshotFrame> draw_thumbnail(Session& session);

} // namespace slash::command
