// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"

#include <entt/entity/entity.hpp>
#include <functional>

namespace slash::world {

class World;

struct CameraState {
    bool first = true;
    Vec2 camera_pos;
    Vec2 smoothed_camera_pos;
    float camera_angle = 0.0F;
    float drag_horizontal_offset = 0.0F;
    float drag_vertical_offset = 0.0F;
};

[[nodiscard]] Affine2D camera_transform(const Camera2D& camera, CameraState& state,
                                        const Transform2D& global, Vec2 screen_size, float delta);

[[nodiscard]] entt::entity current_camera(const World& world, const Tree2D& tree);

struct CameraView {
    entt::entity camera = entt::null;
    Affine2D canvas;
};

[[nodiscard]] CameraView camera_view(const World& world, const Tree2D& tree, Vec2 screen_size);

void add_camera_system(World& world, std::function<Vec2(const World&)> screen_size);

void reset_camera_smoothing(World& world, entt::entity camera);

}
