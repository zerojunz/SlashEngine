#pragma once

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/math.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/world.hpp"

#include <limits>
#include <optional>
#include <unordered_map>
#include <vector>

namespace slash::debug {

struct ScreenRect {
    float min_x = std::numeric_limits<float>::max();
    float min_y = std::numeric_limits<float>::max();
    float max_x = std::numeric_limits<float>::lowest();
    float max_y = std::numeric_limits<float>::lowest();

    void add(float x, float y);
    [[nodiscard]] bool empty() const { return min_x > max_x; }
    [[nodiscard]] bool contains(float x, float y) const {
        return x >= min_x && y >= min_y && x <= max_x && y <= max_y;
    }
};

inline constexpr float kMarker = 12.0F;

class Placement {
public:
    void update(const world::World& world, asset::Assets& assets,
                const canvas::FrameContents& contents, Vec2 viewport, bool geometry_changed,
                const std::optional<scene3d::CameraView>& view3d = std::nullopt,
                const std::optional<world::Affine2D>& view2d = std::nullopt);

    [[nodiscard]] std::optional<ScreenRect> rect(entt::entity entity) const;

    [[nodiscard]] entt::entity pick(Vec2 point) const;

    struct Ray {
        Vec3 from;
        Vec3 toward;
    };
    [[nodiscard]] std::optional<Ray> ray(Vec2 point) const;

    [[nodiscard]] const std::optional<scene3d::CameraView>& camera() const { return camera_; }

private:
    struct Box3 {
        Vec3 min;
        Vec3 max;
    };

    const world::World* world_ = nullptr;
    const canvas::FrameContents* contents_ = nullptr;
    Vec2 viewport_;
    std::optional<scene3d::CameraView> camera_;
    std::optional<world::Affine2D> view2d_;
    std::unordered_map<entt::entity, Box3> boxes_;
};

struct Projected {
    Vec2 at;
    float depth = 0.0F;
};
[[nodiscard]] std::optional<Projected> project(const scene3d::CameraView& view, Vec3 point,
                                               Vec2 viewport);

}
