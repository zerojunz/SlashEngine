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

// A body of grains as one smooth surface: surface nets over the sum of a soft bump round each
// grain (a lone grain's surface 1.3 radii out), each corner colored by the grain nearest it and
// taking its texture coordinates (world::Grains::uv), normals down the sum's slope; moved by
// shift. Grains that drift apart make surfaces of their own, so torn pieces show their insides.
void grain_surface(const world::GrainsRecipe& recipe, const world::Grains& grains, Vec3f shift,
                   std::vector<render::Vertex3D>& vertices, std::vector<std::uint32_t>& indices);

// A model's volume as grains fill it: every part's triangles where its node puts them at rest,
// with their texture coordinates.
[[nodiscard]] world::GrainsVolume grains_volume(const Model& model);

// Sets the world's grains contact source (world::set_grains_contact_source) to the visible
// ParticleColliderSphere3D, ParticleColliderBox3D and ParticleColliderSdf3D shapes, as CPU
// particles collide with them (render::particle_contact_3d), SDFs' textures read with sdfs;
// canvas::install calls it.
void install_grains_colliders(world::World& world, SdfLoader sdfs);

// A substep's passes as a render device solves them.
[[nodiscard]] render::GrainsSolveDesc grains_solve_desc(const world::GrainsPasses& passes);

// Sets the world's grains solver (world::set_grains_solver) to device's solve_grains when the
// device solves grains on the GPU, and to none when it doesn't; the device must outlive the
// solver (set an empty one before it goes). The game calls it when it makes its device.
void install_grains_solver(world::World& world, render::RenderDevice& device);

// Sets the world's grains model reader (world::set_grains_model_reader) to read models with
// load; canvas::install calls it.
void install_grains_models(world::World& world, ModelLoader load);

} // namespace slash::scene3d
