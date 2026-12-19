#pragma once

#include "slash/core/math.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

namespace slash::scene3d {

struct SoftBodyPose {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<int> torn;
    struct Surface {
        std::size_t part = 0;
        std::size_t surface = 0;
        std::vector<Vec3> positions;
        std::vector<Vec3> normals;
        std::vector<int> torn;
    };
    std::vector<Surface> surfaces;
};

using SoftBodySource =
    std::function<std::shared_ptr<const SoftBodyPose>(const world::World&, entt::entity)>;
void set_soft_body_source(world::World& world, SoftBodySource source);
[[nodiscard]] std::shared_ptr<const SoftBodyPose> soft_body_pose(const world::World& world,
                                                                 entt::entity entity);

[[nodiscard]] std::vector<Problem> check_soft_bodies(const world::World& world);

}
