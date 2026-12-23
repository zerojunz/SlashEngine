// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/world/camera2d.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"

#include <cstddef>
#include <entt/entity/entity.hpp>
#include <functional>
#include <unordered_map>
#include <vector>

namespace slash::world {

class World;

struct Canvas {
    entt::entity layer = entt::null;
    int order = 0;
    bool visible = true;
    Affine2D transform;
};

[[nodiscard]] Affine2D canvas_layer_transform(const ScreenLayer& layer, const Affine2D& world,
                                              Vec2 screen_size);

class Canvases {
public:
    Canvases(const World& world, const Tree2D& tree, const CameraView& view, Vec2 screen_size);

    [[nodiscard]] const std::vector<Canvas>& all() const { return canvases_; }
    [[nodiscard]] std::size_t of(entt::entity entity) const;
    [[nodiscard]] std::size_t of_cached(entt::entity entity,
                                        std::unordered_map<entt::entity, std::size_t>& memo,
                                        std::vector<entt::entity>& trail) const;
    [[nodiscard]] std::size_t world_canvas() const { return world_; }
    [[nodiscard]] bool layered() const { return !held_.empty(); }

private:
    std::vector<Canvas> canvases_;
    std::size_t world_ = 0;
    std::unordered_map<entt::entity, std::size_t> held_;
    std::unordered_map<entt::entity, entt::entity> parents_;
};

[[nodiscard]] Canvases canvases(const World& world, const Tree2D& tree, Vec2 screen_size);

[[nodiscard]] Affine2D screen_transform(const World& world, const Canvases& canvases,
                                        entt::entity entity);

[[nodiscard]] Vec2 parallax_screen_offset(const CameraView& view, Vec2 screen_size);

[[nodiscard]] Vec2 parallax_position(const Parallax2D& parallax, Vec2 scale, Vec2 screen_size);

void add_parallax_system(World& world, std::function<Vec2(const World&)> screen_size);

}
