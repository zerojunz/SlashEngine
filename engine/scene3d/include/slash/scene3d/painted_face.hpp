#pragma once

#include "slash/core/result.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/skin_statistics.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/face.hpp"
#include "slash/world/painted_skin.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace slash::jobs {
class Pool;
}

namespace slash::scene3d {

inline constexpr int kPaintedSkinVersion = 1;

using PaintedSkinCacheHook = std::function<Result<std::optional<world::PaintedSkin>>(
    std::string_view key, const std::function<Result<world::PaintedSkin>()>& paint)>;

void set_painted_skin_cache(PaintedSkinCacheHook hook);

[[nodiscard]] std::string painted_skin_cache_key(const FaceBase& base,
                                                 const world::CharacterFace& face, int size,
                                                 const SkinStatistics* target_stats = nullptr);

[[nodiscard]] world::SkinCanvas skin_canvas(const FaceBase& base, const StandardHead& head,
                                            int size);

[[nodiscard]] Result<world::PaintedSkin>
painted_face_maps(const FaceBase& base, const StandardHead& head, const world::CharacterFace& face,
                  int size, jobs::Pool* pool = nullptr,
                  const SkinStatistics* target_stats = nullptr);

}
