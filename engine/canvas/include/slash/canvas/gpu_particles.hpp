// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/render/particles.hpp"
#include "slash/render/particles3d.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::canvas {

inline constexpr std::string_view kProcessMaterialSuffix = ".particles.json";

[[nodiscard]] json::Value process_material_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_process_material(const json::Value& doc);

[[nodiscard]] Result<render::ParticleProcess> parse_process_material(const json::Value& doc);

[[nodiscard]] std::vector<json::ValidationError> unsupported_3d_features(const json::Value& doc);

[[nodiscard]] Result<render::ParticleProcess3D> parse_process_material_3d(const json::Value& doc);

struct ProcessMaterial {
    render::ParticleProcess flat;
    render::ParticleProcess3D space;
    std::string unsupported_3d;
};

[[nodiscard]] Result<ProcessMaterial> parse_process_material_both(const json::Value& doc);

inline constexpr std::size_t kMaxParticleSteps = 4096;

struct ParticleSteps {
    std::uint64_t serial = 0;
    std::uint32_t amount = 1;
    std::uint32_t trail = 1;
    std::uint64_t first = 0;
    std::span<const render::ParticleStep> steps;
    std::span<const render::ParticleShape> shapes;
    float remainder = 0.0F;
    std::uint32_t link = 0;
    std::uint32_t links = 1;
};

struct ParticleChainMember {
    entt::entity entity = entt::null;
    ParticleSteps steps;
};

void add_gpu_particles_system(world::World& world, asset::Assets* assets = nullptr);

struct SubEmitterProblem {
    std::string id;
    std::string message;
};

[[nodiscard]] std::vector<SubEmitterProblem> check_sub_emitters(const world::World& world);

[[nodiscard]] std::vector<json::ValidationError>
check_sub_emitters(const world::ComponentRegistry& components, const json::Value& scene,
                   const world::FileReader& reader);

[[nodiscard]] std::optional<ParticleSteps> particle_steps(const world::World& world,
                                                          entt::entity entity);

[[nodiscard]] std::vector<ParticleChainMember> particle_chain(const world::World& world,
                                                              entt::entity entity);

[[nodiscard]] std::uint32_t gpu_particle_seed(const world::GpuEmitter2D& settings,
                                              std::string_view id, std::uint32_t restarts);

[[nodiscard]] render::ParticleOrder particle_order(std::string_view draw_order);

[[nodiscard]] std::vector<render::Particle>
run_steps(std::uint32_t amount, const render::ParticleProcess& process,
          std::span<const render::ParticleStep> steps,
          std::span<const render::ParticleShape> shapes = {}, std::uint32_t trail = 1);

struct ChainRun {
    std::uint32_t amount = 1;
    const render::ParticleProcess* process = nullptr;
    std::span<const render::ParticleStep> steps;
    std::span<const render::ParticleShape> shapes;
    std::uint32_t trail = 1;
};

[[nodiscard]] std::vector<std::vector<render::Particle>> run_chain(std::span<const ChainRun> chain);

struct ParticleTrail {
    render::Particle particle;
    std::vector<render::Particle> copies;
};

[[nodiscard]] Result<std::vector<render::Particle>>
gpu_particles(const world::World& world, entt::entity entity, asset::Assets& assets,
              std::vector<ParticleTrail>* trails = nullptr);

[[nodiscard]] std::vector<render::Particle>
simulate(const world::GpuEmitter2D& settings, const render::ParticleProcess& process,
         const world::Transform2D& transform, std::string_view id, double seconds,
         double tick_seconds, std::vector<ParticleTrail>* trails = nullptr);

[[nodiscard]] std::vector<render::Particle>
live_particles(std::span<const render::Particle> particles, render::ParticleOrder order,
               double phase, std::uint32_t trail = 1);

[[nodiscard]] std::vector<ParticleTrail> live_trails(std::span<const render::Particle> particles,
                                                     render::ParticleOrder order, double phase,
                                                     std::uint32_t trail);

[[nodiscard]] std::vector<render::ParticleShape>
particle_collision_shapes(const world::World& world, const world::Tree2D& tree,
                          asset::Assets* assets);

}
