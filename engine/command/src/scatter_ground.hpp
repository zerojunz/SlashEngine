#pragma once

#include "slash/command/session.hpp"
#include "slash/core/result.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/procedural/scatter.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <set>
#include <string>
#include <vector>

namespace slash::command {

[[nodiscard]] world::Transform3D local_3d(const world::Affine3D& to_local,
                                          const procedural::ScatterPlace& place);
[[nodiscard]] world::Transform2D local_2d(const world::Affine2D& to_local,
                                          const procedural::ScatterPlace& place);

void add_area(const std::array<float, 4>& area, bool flat,
              std::vector<procedural::ScatterTriangle>& out);

[[nodiscard]] std::vector<procedural::ScatterTriangle>
ground_3d(const std::vector<navigation::EntityGeometry>& geometry, const world::Tree3D& tree,
          const std::set<entt::entity>& on);

[[nodiscard]] Result<std::vector<procedural::ScatterTriangle>>
ground_2d(Session& session, const std::vector<std::string>& tiles,
          const std::vector<entt::entity>& on, const std::string& path);

void collect_descendants(const world::World& world, entt::entity entity,
                         std::vector<entt::entity>& out);

}
