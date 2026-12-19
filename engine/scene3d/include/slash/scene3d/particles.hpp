#pragma once

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace slash::scene3d {

struct Particle3D {
    world::Affine3D transform;
    Vec3 previous;
    Vec3 velocity;
    float angle = 0.0F;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    float age = 0.0F;
    float lifetime = 1.0F;
    float frame = 0.0F;
    std::uint32_t index = 0;
};

void add_particles_system(world::World& world);

[[nodiscard]] std::uint32_t particle_seed(std::string_view id, int seed);

[[nodiscard]] std::vector<Particle3D> particles_3d(const world::World& world, entt::entity entity);

[[nodiscard]] std::vector<Particle3D> simulate(const world::Emitter3D& settings,
                                               const world::Affine3D& transform, std::uint32_t seed,
                                               double seconds, double tick_seconds);

void sort_by_depth(std::vector<Particle3D>& particles, Vec3 camera_z);

enum class Billboard : std::uint8_t { Disabled, Enabled, FixedY, Particles };

[[nodiscard]] Billboard billboard_of(std::string_view mode);

[[nodiscard]] world::Affine3D billboard(const world::Affine3D& model, const world::Affine3D& camera,
                                        Billboard mode, bool keep_scale, float angle);

[[nodiscard]] Vec2 particle_frame_uv(Vec2 uv, float frame, int h_frames, int v_frames, bool loop);

}
