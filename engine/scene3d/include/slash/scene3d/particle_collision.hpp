#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"
#include "slash/render/particles3d.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {
class Assets;
}

namespace slash::scene3d {

struct Problem;

inline constexpr std::string_view kParticleSdfSuffix = ".sdf.png";

[[nodiscard]] std::array<std::uint32_t, 3> particle_sdf_cells(Vec3 size,
                                                              std::string_view resolution);

[[nodiscard]] std::array<std::uint32_t, 2> particle_height_field_size(Vec3 size,
                                                                      std::string_view resolution);

struct ParticleSdfBake {
    render::ParticleSdf3D sdf;
    std::size_t meshes = 0;
    std::size_t triangles = 0;
    std::vector<Problem> problems;
};

[[nodiscard]] Result<ParticleSdfBake> bake_particle_sdf(const world::World& world,
                                                        entt::entity entity,
                                                        const ModelLoader& models,
                                                        jobs::Pool* pool = nullptr);

[[nodiscard]] Result<std::string> encode_particle_sdf(const render::ParticleSdf3D& sdf);

[[nodiscard]] Result<render::ParticleSdf3D>
particle_sdf(const render::Gray16& texture, int slices_horizontal, int slices_vertical);

[[nodiscard]] render::ParticleHeightField3D
particle_height_field(const world::World& world, const world::Tree3D& tree, entt::entity entity,
                      const ModelLoader& models, std::vector<Problem>& problems);

struct ParticleDepthView {
    world::Affine3D eye;
    world::Affine3D to_eye;
    bool orthogonal = false;
    float half_width = 1.0F;
    float half_height = 1.0F;
    float near = 0.05F;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> depths;
};

[[nodiscard]] ParticleDepthView
particle_depth_view(const world::World& world, const world::Tree3D& tree,
                    const world::Camera3D& camera, const world::Affine3D& global, float aspect,
                    std::uint32_t width, std::uint32_t height, const ModelLoader& models,
                    std::vector<Problem>& problems);

struct ParticleDepthContact {
    bool collided = false;
    Vec3 normal;
    float depth = 0.0F;
};
[[nodiscard]] ParticleDepthContact
particle_depth_contact(const ParticleDepthView& view, Vec3 position, float radius, float thickness);

void add_particle_sdf_type(asset::Assets& assets);

[[nodiscard]] std::vector<Problem> check_particle_colliders(const world::World& world);

}
