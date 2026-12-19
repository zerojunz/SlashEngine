#pragma once

#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/render/grains.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/gpu_particles.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <vector>

namespace slash::scene3d {

void grain_quads(const world::GrainsRecipe& recipe, const world::Grains& grains, Vec3f right,
                 Vec3f up, Vec3f shift, std::vector<render::Vertex3D>& vertices,
                 std::vector<std::uint32_t>& indices);

void grain_surface(const world::GrainsRecipe& recipe, const world::Grains& grains, Vec3f shift,
                   std::vector<render::Vertex3D>& vertices, std::vector<std::uint32_t>& indices);

[[nodiscard]] world::GrainsVolume grains_volume(const Model& model);

void install_grains_colliders(world::World& world, SdfLoader sdfs);

[[nodiscard]] render::GrainsSolveDesc grains_solve_desc(const world::GrainsPasses& passes);

void install_grains_solver(world::World& world, render::RenderDevice& device);

void install_grains_models(world::World& world, ModelLoader load);

}
