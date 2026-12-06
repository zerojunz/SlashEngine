#pragma once

#include "slash/core/math.hpp"
#include "slash/render/mesh.hpp"
#include "slash/world/grains.hpp"

#include <cstdint>
#include <vector>

// Drawing grains (slash/world/grains.hpp): each grain's points (world::grain_draw_points) as
// round discs facing the viewer, with the fluids' disc image (scene3d::kFluidDisc), and stretched
// glue (world::grain_strands) as flat strips between them.
namespace slash::scene3d {

// A quad facing the viewer (right and up, a unit apart) at each point the grains draw, colored
// by world::grain_color and moved by shift, its normals bulging out round the disc so light
// rounds each grain; then a strip a strand wide along each strand, across the line of sight.
void grain_quads(const world::GrainsRecipe& recipe, const world::Grains& grains, Vec3f right,
                 Vec3f up, Vec3f shift, std::vector<render::Vertex3D>& vertices,
                 std::vector<std::uint32_t>& indices);

} // namespace slash::scene3d
