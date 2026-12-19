// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once


#include "slash/asset/assets.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/world.hpp"

#include <memory>
#include <optional>
#include <vector>

namespace slash::animation::detail {

class TreePlayer {
public:
    explicit TreePlayer(asset::Assets& assets);
    ~TreePlayer();
    TreePlayer(const TreePlayer&) = delete;
    TreePlayer& operator=(const TreePlayer&) = delete;
    TreePlayer(TreePlayer&&) = delete;
    TreePlayer& operator=(TreePlayer&&) = delete;

    void run(world::World& world, double tick_seconds);

    [[nodiscard]] std::optional<std::vector<scene3d::ClipSample>> clips(const world::World& world,
                                                                        entt::entity entity);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}
