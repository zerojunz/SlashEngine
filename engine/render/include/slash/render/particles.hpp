// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/render/material.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render {

struct Vertex2D;

// NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class ParticlesId : std::uint32_t { None = 0 };

inline constexpr std::uint32_t kMaxParticles = 1000000;
inline constexpr std::size_t kMaxParticleCurvePoints = 32;
inline constexpr std::uint32_t kMaxParticleTrail = 129;
inline constexpr std::uint32_t kMaxParticleTrailSteps = 65536;

enum class EmissionShape : std::uint8_t {
    Point,
    Sphere,
    SphereSurface,
    Box,
    Points,
    DirectedPoints,
    Ring,
};

enum class ParticleParam : std::uint8_t {
    InitialVelocity,
    AngularVelocity,
    OrbitVelocity,
    LinearAccel,
    RadialAccel,
    TangentialAccel,
    Damping,
    Angle,
    Scale,
    HueVariation,
    AnimSpeed,
    AnimOffset,
    RadialVelocity,
    TurbulenceInfluence,
    TurbulenceDisplacement,
    Count
};
inline constexpr std::size_t kParticleParams = static_cast<std::size_t>(ParticleParam::Count);

enum class SubEmitterMode : std::uint8_t {
    Disabled,
    Constant,
    AtEnd,
    AtCollision,
    AtStart,
};

enum class ParticleCollision : std::uint8_t {
    Disabled,
    Rigid,
    HideOnContact,
};

using ParticleCurve = std::vector<Vec2f>;

struct GradientStop {
    float offset = 0.0F;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};

    bool operator==(const GradientStop&) const = default;
};
using ParticleGradient = std::vector<GradientStop>;

inline constexpr std::uint32_t kParticleMotionRegister = 0;
inline constexpr std::uint32_t kParticleColorRegister = 1;
inline constexpr std::uint32_t kParticleLookRegister = 2;
inline constexpr std::uint32_t kParticleLifeRegister = 3;
inline constexpr std::uint32_t kParticleNumberRegister = 4;
inline constexpr std::uint32_t kParticleRandomRegister = 5;
inline constexpr std::uint32_t kParticleEmitterRegister = 6;
inline constexpr std::uint32_t kParticleContactRegister = 7;
inline constexpr std::uint32_t kParticleOutRegister = 8;
inline constexpr std::uint32_t kParticleFirstFreeRegister = 11;

inline constexpr std::uint32_t kParticleOutPosition = 1U;
inline constexpr std::uint32_t kParticleOutVelocity = 2U;
inline constexpr std::uint32_t kParticleOutColor = 4U;
inline constexpr std::uint32_t kParticleOutAngle = 8U;
inline constexpr std::uint32_t kParticleOutScale = 16U;
inline constexpr std::uint32_t kParticleOutFrame = 32U;
inline constexpr std::uint32_t kParticleOutActive = 64U;
inline constexpr std::uint32_t kParticleStartOutputs =
    kParticleOutPosition | kParticleOutVelocity | kParticleOutActive;
inline constexpr std::uint32_t kParticleProcessOutputs = 127U;

struct ParticleProgram {
    MaterialProgram program;
    std::uint32_t outputs = 0;

    bool operator==(const ParticleProgram&) const = default;
};

struct ParticleProcess {
    EmissionShape emission_shape = EmissionShape::Point;
    Vec2f emission_shape_offset;
    Vec2f emission_shape_scale{1.0F, 1.0F};
    float emission_sphere_radius = 1.0F;
    Vec2f emission_box_extents{1.0F, 1.0F};
    std::vector<Vec2f> emission_points;
    std::vector<Vec2f> emission_normals;
    std::vector<Vec4> emission_colors;
    float emission_ring_radius = 1.0F;
    float emission_ring_inner_radius = 0.0F;
    Vec2f direction{1.0F, 0.0F};
    float spread = 45.0F;
    float inherit_velocity_ratio = 0.0F;
    Vec2f velocity_pivot;
    Vec2f gravity{0.0F, 98.0F};
    std::array<float, kParticleParams> param_min{0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.1F, 0};
    std::array<float, kParticleParams> param_max{0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.1F, 0};
    std::array<ParticleCurve, kParticleParams> param_curve;
    ParticleCurve velocity_limit_curve;
    ParticleCurve alpha_curve;
    ParticleCurve emission_curve;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    ParticleGradient color_ramp;
    ParticleGradient color_initial_ramp;
    float lifetime_randomness = 0.0F;
    bool align_y = false;
    bool damping_as_friction = false;
    bool turbulence_enabled = false;
    float turbulence_noise_strength = 1.0F;
    float turbulence_noise_scale = 9.0F;
    Vec3f turbulence_noise_speed;
    float turbulence_noise_speed_random = 0.2F;
    ParticleCollision collision_mode = ParticleCollision::Disabled;
    float collision_friction = 0.0F;
    float collision_bounce = 0.0F;
    bool collision_use_scale = false;
    SubEmitterMode sub_emitter_mode = SubEmitterMode::Disabled;
    float sub_emitter_frequency = 4.0F;
    std::uint32_t sub_emitter_amount_at_end = 1;
    std::uint32_t sub_emitter_amount_at_collision = 1;
    std::uint32_t sub_emitter_amount_at_start = 1;
    bool sub_emitter_keep_velocity = false;
    ParticleProgram start_program;
    ParticleProgram process_program;

    bool operator==(const ParticleProcess&) const = default;
};

struct ParticleShape {
    std::vector<Vec2f> points;
    bool closed = true;

    bool operator==(const ParticleShape&) const = default;
};
inline constexpr std::size_t kMaxParticleShapePoints = 1024;

struct ParticleStep {
    std::array<float, 6> emission{1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F};
    Vec2f emitter_velocity;
    float system_phase = 0.0F;
    float prev_system_phase = 0.0F;
    float delta = 0.0F;
    float lifetime = 1.0F;
    float explosiveness = 0.0F;
    float randomness = 0.0F;
    float amount_ratio = 1.0F;
    float interp_to_end = 0.0F;
    float time = 0.0F;
    std::uint32_t shape_first = 0;
    std::uint32_t shape_count = 0;
    float collision_size = 1.0F;
    std::array<float, 6> to_shapes{1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, 4> from_shapes{1.0F, 0.0F, 0.0F, 1.0F};
    std::uint32_t cycle = 0;
    std::uint32_t seed = 0;
    std::uint32_t trail_steps = 1;
    bool emitting = true;
    bool fractional_delta = true;
    bool clear = false;

    bool operator==(const ParticleStep&) const = default;
};

inline constexpr std::uint32_t kParticleActive = 1U;
inline constexpr std::uint32_t kParticleStarted = 2U;
inline constexpr std::uint32_t kParticleTrailed = 4U;
inline constexpr std::uint32_t kParticleCycleShift = 16U;

struct Particle {
    Vec4 basis{1.0F, 0.0F, 0.0F, 1.0F};
    Vec2f origin;
    Vec2f velocity;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 custom;
    Vec4 userdata;
    std::uint32_t flags = 0;
    std::array<std::uint32_t, 3> spare{};

    [[nodiscard]] bool active() const { return (flags & kParticleActive) != 0; }
};
static_assert(sizeof(Particle) == 96);

enum class ParticleOrder : std::uint8_t {
    Index,
    Lifetime,
    ReverseLifetime,
};

struct ParticleDraw {
    ParticleOrder order = ParticleOrder::Index;
    std::uint32_t lifetime_split = 0;
    float remainder = 0.0F;
    Vec2f size{1.0F, 1.0F};
    std::uint32_t hframes = 1;
    std::uint32_t vframes = 1;
    bool anim_loop = false;
    std::array<float, 6> transform{1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F};
    Vec4 modulate{1.0F, 1.0F, 1.0F, 1.0F};
    std::uint32_t trail_subdivisions = 1;
    std::uint32_t trail_steps = 1;
    float step_delta = 0.0F;

    bool operator==(const ParticleDraw&) const = default;
};
inline constexpr std::uint32_t kMaxParticleTrailSubdivisions = 1024;

void process_particles(std::span<Particle> particles, const ParticleProcess& process,
                       std::span<const ParticleStep> steps,
                       std::span<const ParticleShape> shapes = {});

struct ParticleChainLink {
    std::span<Particle> particles;
    const ParticleProcess* process = nullptr;
    std::span<const ParticleStep> steps;
    std::span<const ParticleShape> shapes;
    std::uint32_t trail = 1;
    std::size_t history = 0;
};
inline constexpr std::size_t kMaxParticleChain = 8;

void process_particle_chain(std::span<const ParticleChainLink> links);

struct ParticleContact {
    bool collided = false;
    Vec2f normal;
    float depth = 0.0F;
};
[[nodiscard]] ParticleContact particle_contact(Vec2f point, float size,
                                               std::span<const ParticleShape> shapes);

void particle_vertices(std::span<const Particle> particles, const ParticleDraw& draw,
                       std::vector<Vertex2D>& out, std::uint32_t trail = 1);

[[nodiscard]] std::uint32_t particle_vertex_count(std::uint32_t trail, const ParticleDraw& draw);

[[nodiscard]] std::uint32_t particle_lifetime_split(std::uint32_t amount, double phase);

[[nodiscard]] float turbulence_frequency(float noise_scale);

[[nodiscard]] float sample_curve(const ParticleCurve& curve, float offset, float fallback);
[[nodiscard]] Vec4 sample_gradient(const ParticleGradient& gradient, float offset);

}
