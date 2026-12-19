#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/csg.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/components.hpp"

#include <cstdint>
#include <entt/entity/entity.hpp>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

struct FracturePiece {
    CsgMesh mesh;
    std::vector<Vec3> hull;
    Vec3 center;
    double volume = 0.0;
    Vec3 low;
    Vec3 high;
    std::vector<std::pair<int, float>> neighbors;
};

struct Fracture {
    std::vector<FracturePiece> pieces;
    std::vector<Problem> problems;
};

[[nodiscard]] std::shared_ptr<const Fracture> fracture(const CsgTree& mesh,
                                                       std::span<const world::FractureCut> cuts);
[[nodiscard]] std::shared_ptr<const Fracture> fracture(const CsgTree& mesh, int cells,
                                                       std::uint32_t seed);

[[nodiscard]] std::vector<world::FractureCut> piece_cuts(const world::FracturePiece3D& piece);

[[nodiscard]] Result<std::shared_ptr<const Fracture>>
fracture_of(const world::World& world, entt::entity entity,
            std::span<const world::FractureCut> cuts);
[[nodiscard]] Result<std::shared_ptr<const Fracture>>
fracture_of(const world::World& world, entt::entity entity, int cells, std::uint32_t seed);

[[nodiscard]] bool draws_damaged(const world::World& world, entt::entity entity);
[[nodiscard]] Result<std::shared_ptr<const FracturePiece>>
damaged_piece_of(const world::World& world, entt::entity entity);

[[nodiscard]] std::vector<Problem> check_destructibles(const world::World& world);

}
