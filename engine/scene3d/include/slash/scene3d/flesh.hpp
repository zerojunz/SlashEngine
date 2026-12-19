#pragma once


#include "slash/scene3d/skeleton.hpp"
#include "slash/world/flesh.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <memory>
#include <vector>

namespace slash::scene3d {

struct FleshPose {
    struct Surface {
        std::size_t part = 0;
        std::size_t surface = 0;
        std::vector<Vec3> before;
        std::vector<Vec3> now;
    };
    std::vector<Surface> surfaces;
};

void install_flesh(world::World& world, ModelLoader load);
[[nodiscard]] std::shared_ptr<const FleshPose> flesh_pose(const world::World& world,
                                                          entt::entity entity);
[[nodiscard]] world::FleshView flesh_3d(const world::World& world, entt::entity entity);

}
