#pragma once

#include "slash/history/snapshot.hpp"

#include <optional>

namespace slash::command {

class Session;

inline constexpr int kThumbnailBox = 480;

[[nodiscard]] std::optional<history::SnapshotFrame> draw_thumbnail(Session& session);

}
