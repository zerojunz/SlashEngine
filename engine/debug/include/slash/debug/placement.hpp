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

// Where a frame showed each entity, in the viewport's pixels: what the watch window outlines and
// what the editor picks and outlines. A 2D entity covers what it and its children drew in the
// frame (sprites, tiles, polygons, particles, controls); a 3D entity covers its own and its
// children's meshes and shapes (the geometry a navigation bake reads) as the camera sees them.
// An entity that drew nothing is a small square at its origin.
namespace slash::debug {

// A rect in viewport pixels.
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

// The square round an entity that drew nothing, in pixels across.
inline constexpr float kMarker = 12.0F;

class Placement {
public:
    // Reads a frame of a world: the 2D items contents holds, and the 3D world through view3d,
    // else its current Camera3D, in a viewport of this size; 2D origins go through view2d, else
    // the current Camera2D. geometry_changed reads the 3D geometry again, as after an edit.
    void update(const world::World& world, asset::Assets& assets,
                const canvas::FrameContents& contents, Vec2 viewport, bool geometry_changed,
                const std::optional<scene3d::CameraView>& view3d = std::nullopt,
                const std::optional<world::Affine2D>& view2d = std::nullopt);

    // Where the entity shows, or nothing for a 3D entity behind the camera or with no camera.
    [[nodiscard]] std::optional<ScreenRect> rect(entt::entity entity) const;

    // The entity shown at a point of the viewport: the 2D item drawn last that covers it, else
    // the 3D entity whose box the ray through it enters first, else the nearest origin within
    // kMarker / 2. entt::null for none. Entities with no ID take no part.
    [[nodiscard]] entt::entity pick(Vec2 point) const;

    // The ray from the 3D camera through a point of the viewport: where it starts (the eye, or the
    // near plane of an orthographic camera) and its unit direction. Nothing with no camera.
    struct Ray {
        Vec3 from;
        Vec3 toward;
    };
    [[nodiscard]] std::optional<Ray> ray(Vec2 point) const;

    // The camera the 3D world was seen through, if any.
    [[nodiscard]] const std::optional<scene3d::CameraView>& camera() const { return camera_; }

private:
    // Each 3D entity's own geometry's box in the world, as navigation::world_geometry reads it.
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

// A world point on the screen through a camera's view and projection, with its depth in front of
// the camera, or nothing for a point behind it.
struct Projected {
    Vec2 at;
    float depth = 0.0F;
};
[[nodiscard]] std::optional<Projected> project(const scene3d::CameraView& view, Vec3 point,
                                               Vec2 viewport);

} // namespace slash::debug
