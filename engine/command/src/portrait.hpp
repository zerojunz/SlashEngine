#pragma once

#include "slash/command/session.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace slash::command::portrait {

inline constexpr float kBodyView = 1.12F;

using Files = std::map<std::string, std::string, std::less<>>;

enum class Framing : std::uint8_t { Head, Body };

struct View3D {
    std::string recipe;
    float turn = 0.0F;
    Framing framing = Framing::Head;
    std::vector<std::pair<std::string, float>>
        expressions{}; // NOLINT(readability-redundant-member-init)
    Vec4 background{0.22F, 0.23F, 0.26F, 1.0F};
};

struct ModelView3D {
    std::string model;
    Vec3 center;
    Vec3 half_extents;
    float turn = 0.0F;
    std::vector<std::pair<std::string, float>>
        expressions{}; // NOLINT(readability-redundant-member-init)
    Vec4 background{0.22F, 0.23F, 0.26F, 1.0F};
};

[[nodiscard]] Result<void> stage_3d(Session& stage, const View3D& view, Vec2 viewport);

[[nodiscard]] Result<void> stage_model_3d(Session& stage, const ModelView3D& view, Vec2 viewport);

struct SpriteView3D {
    std::string recipe;
    float turn = 0.0F;
    float pitch = 0.0F;
    float pixels_per_meter = 100.0F;
    Vec4 background{0.0F, 0.0F, 0.0F, 0.0F};
};

[[nodiscard]] Result<void> stage_sprite_3d(Session& stage, const SpriteView3D& view, Vec2 viewport);

[[nodiscard]] float body_aspect(const Session& host, const std::string& recipe,
                                const Files& files = {});

[[nodiscard]] Result<void> stage_2d(Session& stage, const std::string& recipe,
                                    float pixels_per_meter, bool flip,
                                    const std::vector<std::pair<std::string, float>>& expressions,
                                    Vec4 background, Vec2 viewport, Vec2 focus);

[[nodiscard]] Result<render::Image> draw(Session& host, const std::string& recipe_path,
                                         std::optional<std::string> recipe_text,
                                         const std::function<Result<void>(Session&)>& stage,
                                         Vec2 viewport);

[[nodiscard]] Result<render::Image> draw(Session& host, const Files& files,
                                         const std::function<Result<void>(Session&)>& stage,
                                         Vec2 viewport);

struct FrameRun {
    std::function<Result<void>(Session&)> stage;
    std::function<Result<void>(Session&, int)> start_group;
    std::function<Result<void>(Session&, int)> pose;
    std::function<Result<void>(int, const std::vector<render::Image>&)> take;
    int groups = 1;
    int count = 0;
};

[[nodiscard]] Result<void> draw_frames(Session& host, const Files& files, const FrameRun& run,
                                       Vec2 viewport);

}
