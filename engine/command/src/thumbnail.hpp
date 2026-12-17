#pragma once

#include "slash/history/snapshot.hpp"

#include <optional>

// Frames for what the history keeps: private to the commands.
namespace slash::command {

class Session;

// The box a thumbnail fits in, in pixels: neither side is longer.
inline constexpr int kThumbnailBox = 480;

// The session's world drawn on the CPU, scaled down (never up) to fit a kThumbnailBox square with
// its aspect ratio kept, as PNG; nullopt (with a logged warning) when it can't be drawn.
[[nodiscard]] std::optional<history::SnapshotFrame> draw_thumbnail(Session& session);

} // namespace slash::command
