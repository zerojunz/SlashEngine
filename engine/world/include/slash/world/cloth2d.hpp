#pragma once


#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <functional>
#include <vector>

namespace slash::world {

[[nodiscard]] int cloth_columns(const Cloth2D& cloth);
[[nodiscard]] int cloth_rows(const Cloth2D& cloth);

[[nodiscard]] std::vector<Vec2> cloth_rest_2d(const Cloth2D& cloth, const Affine2D& global);

[[nodiscard]] std::vector<float> cloth_shares_2d(const Cloth2D& cloth);

struct ClothGrid2D {
    int columns = 2;
    int rows = 2;
    std::vector<std::array<int, 2>> edges;
    std::vector<int> across;
    std::vector<int> down;
    std::vector<bool> torn;
};
[[nodiscard]] ClothGrid2D cloth_grid_2d(const Cloth2D& cloth);

[[nodiscard]] std::vector<bool> cloth_triangles_2d(const ClothGrid2D& grid);

struct ClothPoints2D {
    std::vector<Vec2> previous;
    std::vector<Vec2> current;
};
using Cloth2DSource = std::function<const ClothPoints2D*(const World&, entt::entity)>;
void set_cloth_2d_source(World& world, Cloth2DSource source);
[[nodiscard]] const ClothPoints2D* cloth_points_2d(const World& world, entt::entity entity);

}
