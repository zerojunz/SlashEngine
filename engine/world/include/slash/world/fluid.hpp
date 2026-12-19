#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kFluidSuffix = ".fluid.json";
[[nodiscard]] bool is_fluid_path(std::string_view path);

inline constexpr std::size_t kMaxFluidParticles = 65536;

struct FluidRecipe {
    std::string name;
    bool gas = false;
    bool flat = false;
    float radius = 0.05F;
    float rest_density = 1000.0F;
    int iterations = 3;
    int substeps = 1;
    float relaxation = 0.2F;
    float viscosity = 0.02F;
    float surface_tension = 0.2F;
    float vorticity = 0.05F;
    float gravity_scale = 1.0F;
    float drag = 0.0F;
    float lifetime = 0.0F;
    std::size_t max_particles = 4096;
    float bounce = 0.0F;
    float friction = 0.1F;
    float buoyancy = 1.5F;
    float ambient_temperature = 20.0F;
    float cooling = 0.6F;
    float diffusion = 0.3F;
    float dissipation = 0.15F;
    float ignition = 250.0F;
    float burn_rate = 1.5F;
    float heat = 600.0F;
    float smoke_yield = 1.0F;
    float vortex_share = 0.1F;
    float vortex_strength = 0.5F;
    float spread = 0.05F;
    Vec4 color{0.2F, 0.45F, 0.85F, 0.85F};
    Vec4 foam{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 smoke{0.35F, 0.35F, 0.38F, 0.6F};
    Vec4 fire{1.0F, 0.55F, 0.15F, 1.0F};
    bool surface = true;
    float depth = 0.0F;
    float self_shadow = 1.0F;
    std::size_t budget_particles = 0;
    std::size_t budget_work = 0;
};

[[nodiscard]] json::Value fluid_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_fluid(const json::Value& doc);
[[nodiscard]] Result<FluidRecipe> parse_fluid(const json::Value& doc);
[[nodiscard]] Result<std::shared_ptr<const FluidRecipe>>
load_fluid(const World& world, std::string_view path, const json::Value& overrides = {});

struct FluidParticles {
    std::vector<Vec3f> position;
    std::vector<Vec3f> velocity;
    std::vector<float> age;
    std::vector<float> temperature;
    std::vector<float> smoke;
    std::vector<float> fuel;
    std::vector<float> density;
    std::vector<std::uint32_t> id;
    std::uint32_t next_id = 0;
    bool filled = false;
    std::size_t contacts = 0;
    std::size_t work = 0;

    [[nodiscard]] std::size_t size() const { return position.size(); }
    void add(Vec3f p, Vec3f v, float temperature, float smoke, float fuel);
    void remove_if(const std::function<bool(std::size_t)>& doomed);
};

struct FluidContact {
    Vec3f normal;
    float depth = 0.0F;
    Vec3f velocity;
    entt::entity body{entt::null};
};

struct FluidHost {
    std::function<void(std::span<const Vec3f> points, float radius,
                       std::vector<std::optional<FluidContact>>& out)>
        collide;
    std::function<void(entt::entity body, Vec3f impulse, Vec3f at, float mass)> push;
    std::function<Vec3f()> gravity;
};
void set_fluid_host_3d(World& world, FluidHost host);
void set_fluid_host_2d(World& world, FluidHost host);
[[nodiscard]] const FluidHost* fluid_host(const World& world, bool flat);

struct FluidStepInputs {
    float seconds = 1.0F / 60.0F;
    Vec3f gravity{0.0F, -9.8F, 0.0F};
    std::optional<Affine3D> bounds;
    Vec3f bounds_half;
    const FluidHost* host = nullptr;
    std::function<Vec3f(Vec3f)> acceleration;
    jobs::Pool* pool = nullptr;
};

void step_fluid(const FluidRecipe& recipe, FluidParticles& particles,
                const FluidStepInputs& inputs);

[[nodiscard]] float fluid_particle_mass(const FluidRecipe& recipe);
[[nodiscard]] float fluid_particle_volume(const FluidRecipe& recipe);

[[nodiscard]] Vec4 fluid_color(const FluidRecipe& recipe, const FluidParticles& particles,
                               std::size_t i, float light = 1.0F);
[[nodiscard]] bool fluid_is_spray(const FluidRecipe& recipe, const FluidParticles& particles,
                                  std::size_t i);
[[nodiscard]] std::vector<float> fluid_transmittance(const FluidRecipe& recipe,
                                                     const FluidParticles& particles, Vec3f toward);
[[nodiscard]] float fluid_draw_size(const FluidRecipe& recipe);

[[nodiscard]] const FluidParticles* fluid_particles(const World& world, entt::entity entity);
[[nodiscard]] FluidParticles* fluid_particles_mut(World& world, entt::entity entity);

void install_fluids(World& world);

}
