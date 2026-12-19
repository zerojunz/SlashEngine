#pragma once


#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d {

struct ClothSection {
    std::shared_ptr<const Model> model;
    struct Piece {
        std::size_t part = 0;
        std::size_t surface = 0;
        std::size_t first = 0;
        std::size_t count = 0;
        std::size_t first_triangle = 0;
    };
    std::vector<Piece> pieces;
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec2> uvs;
    std::vector<std::array<float, 4>> colors;
    std::vector<std::array<std::pair<std::uint32_t, float>, 4>> weights;
    std::vector<std::uint32_t> indices;
    struct Joint {
        int skin = -1;
        std::size_t index = 0;
    };
    std::vector<Joint> joints;
    std::vector<world::Affine3D> rest;
};

[[nodiscard]] std::string cloth_key(const world::World& world, entt::entity entity);

[[nodiscard]] Result<std::shared_ptr<const ClothSection>> cloth_section(const world::World& world,
                                                                        entt::entity entity);

[[nodiscard]] Result<std::shared_ptr<const ClothSection>>
model_section(const world::World& world, entt::entity entity, const std::string& name);

[[nodiscard]] std::vector<world::Affine3D> cloth_joints(const world::World& world,
                                                        const world::Tree3D& tree,
                                                        entt::entity entity,
                                                        const ClothSection& section);

[[nodiscard]] std::vector<float> cloth_shares(const world::Cloth3D& cloth,
                                              const ClothSection& section);

[[nodiscard]] std::vector<Problem> check_cloths(const world::World& world);

}
