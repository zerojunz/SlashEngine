#pragma once

#include "slash/core/result.hpp"
#include "slash/render/image.hpp"
#include "slash/render/particles3d.hpp"
#include "slash/scene3d/particle_collision.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

inline constexpr std::size_t kMaxParticleSteps3D = 4096;

struct ParticleSteps3D {
    std::uint64_t serial = 0;
    std::uint32_t amount = 1;
    std::uint64_t first = 0;
    std::span<const render::ParticleStep3D> steps;
    float remainder = 0.0F;
};

using ImageLoader =
    std::function<Result<std::shared_ptr<const render::Image>>(const std::string& path)>;

using SdfLoader =
    std::function<Result<std::shared_ptr<const render::Gray16>>(const std::string& path)>;

inline constexpr std::size_t kMaxParticleFields3D = 7;

void add_gpu_particles_system(world::World& world, ImageLoader images = {}, SdfLoader sdfs = {},
                              ModelLoader models = {});

struct ParticleSurroundings3D {
    std::vector<render::ParticleAttractor3D> attractors;
    std::vector<render::ParticleCollider3D> colliders;
};
[[nodiscard]] ParticleSurroundings3D particle_surroundings_3d(world::World& world,
                                                              const world::Tree3D& tree);

[[nodiscard]] std::optional<ParticleDepthView> camera_depth_view(world::World& world,
                                                                 const world::Tree3D& tree,
                                                                 std::uint32_t width,
                                                                 std::uint32_t height);

[[nodiscard]] Result<render::ParticleField3D>
particle_field(const render::Image& image, int slices_horizontal, int slices_vertical);

[[nodiscard]] std::optional<ParticleSteps3D> particle_steps_3d(const world::World& world,
                                                               entt::entity entity);

[[nodiscard]] std::uint32_t gpu_particle_seed(const world::GpuEmitter3D& settings,
                                              std::string_view id, std::uint32_t restarts);

[[nodiscard]] render::ParticleOrder3D particle_order_3d(std::string_view draw_order);
[[nodiscard]] render::ParticleAlign particle_align(std::string_view transform_align);

[[nodiscard]] std::vector<render::Particle3D>
run_steps_3d(std::uint32_t amount, const render::ParticleProcess3D& process,
             std::span<const render::ParticleStep3D> steps);

[[nodiscard]] std::vector<render::Particle3D>
live_particles_3d(std::span<const render::Particle3D> particles, render::ParticleOrder3D order,
                  float phase);

[[nodiscard]] std::vector<render::Particle3D>
gpu_particles_3d(const world::World& world, entt::entity entity,
                 const render::ParticleProcess3D& process);

[[nodiscard]] render::ParticleStages3D gpu_stages(const world::ParticleSimulation& simulation);

[[nodiscard]] std::vector<render::Particle3D>
simulate_gpu(const world::GpuEmitter3D& settings, const world::Affine3D& transform,
             const render::ParticleProcess3D& process, std::string_view id, double seconds,
             double tick_seconds, const render::ParticleStages3D& stages = {});

[[nodiscard]] render::ParticleTransform particle_transform(const world::Affine3D& affine);

using ParticleProcessSource =
    std::function<Result<std::shared_ptr<const render::ParticleProcess3D>>(
        const std::string& path)>;

}
