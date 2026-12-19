// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/particles.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace slash::render {

struct ParticleCurve3 {
    std::array<ParticleCurve, 3> axes;

    [[nodiscard]] bool empty() const {
        return axes[0].empty() && axes[1].empty() && axes[2].empty();
    }
    bool operator==(const ParticleCurve3&) const = default;
};

struct ParticleProcess3D {
    EmissionShape emission_shape = EmissionShape::Point;
    Vec3f emission_shape_offset;
    Vec3f emission_shape_scale{1.0F, 1.0F, 1.0F};
    float emission_sphere_radius = 1.0F;
    Vec3f emission_box_extents{1.0F, 1.0F, 1.0F};
    std::vector<Vec3f> emission_points;
    std::vector<Vec3f> emission_normals;
    std::vector<Vec4> emission_colors;
    Vec3f emission_ring_axis{0.0F, 0.0F, 1.0F};
    float emission_ring_height = 1.0F;
    float emission_ring_radius = 1.0F;
    float emission_ring_inner_radius = 0.0F;
    float emission_ring_cone_angle = 90.0F;
    Vec3f direction{1.0F, 0.0F, 0.0F};
    float spread = 45.0F;
    float flatness = 0.0F;
    float inherit_velocity_ratio = 0.0F;
    Vec3f velocity_pivot;
    Vec3f gravity{0.0F, -9.8F, 0.0F};
    std::array<float, kParticleParams> param_min{0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.1F, 0};
    std::array<float, kParticleParams> param_max{0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.1F, 0};
    std::array<ParticleCurve, kParticleParams> param_curve;
    ParticleCurve3 scale_curve;
    ParticleCurve3 orbit_velocity_curve;
    float directional_velocity_min = 1.0F;
    float directional_velocity_max = 1.0F;
    ParticleCurve3 directional_velocity_curve;
    bool directional_velocity_global = false;
    float scale_over_velocity_min = 0.0F;
    float scale_over_velocity_max = 0.0F;
    ParticleCurve3 scale_over_velocity_curve;
    ParticleCurve velocity_limit_curve;
    ParticleCurve alpha_curve;
    ParticleCurve emission_curve;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    ParticleGradient color_ramp;
    ParticleGradient color_initial_ramp;
    float lifetime_randomness = 0.0F;
    bool align_y = false;
    bool rotate_y = false;
    bool disable_z = false;
    bool damping_as_friction = false;
    bool turbulence_enabled = false;
    float turbulence_noise_strength = 1.0F;
    float turbulence_noise_scale = 9.0F;
    Vec3f turbulence_noise_speed;
    float turbulence_noise_speed_random = 0.2F;
    bool attractor_interaction = true;
    ParticleCollision collision_mode = ParticleCollision::Disabled;
    float collision_friction = 0.0F;
    float collision_bounce = 0.0F;
    bool collision_use_scale = false;

    bool operator==(const ParticleProcess3D&) const = default;
};

using ParticleTransform = std::array<float, 12>;
inline constexpr ParticleTransform kParticleIdentity{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};

struct ParticleField3D {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t depth = 0;
    std::vector<Vec4> texels;

    bool operator==(const ParticleField3D&) const = default;
};

enum class AttractorShape3D : std::uint8_t { Sphere, Box, VectorField };

struct ParticleAttractor3D {
    AttractorShape3D shape = AttractorShape3D::Sphere;
    ParticleTransform transform = kParticleIdentity;
    Vec3f extents{1.0F, 1.0F, 1.0F};
    float strength = 1.0F;
    float attenuation = 1.0F;
    float directionality = 0.0F;
    std::shared_ptr<const ParticleField3D> field;

    bool operator==(const ParticleAttractor3D&) const = default;
};

struct ParticleSdf3D {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t depth = 0;
    std::vector<std::uint16_t> distances;

    bool operator==(const ParticleSdf3D&) const = default;
};

struct ParticleHeightField3D {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> heights;

    bool operator==(const ParticleHeightField3D&) const = default;
};

enum class ColliderShape3D : std::uint8_t { Sphere, Box, Sdf, HeightField };

struct ParticleCollider3D {
    ColliderShape3D shape = ColliderShape3D::Sphere;
    ParticleTransform transform = kParticleIdentity;
    Vec3f extents{1.0F, 1.0F, 1.0F};
    float scale = 1.0F;
    std::shared_ptr<const ParticleSdf3D> sdf;
    std::shared_ptr<const ParticleHeightField3D> heights;

    bool operator==(const ParticleCollider3D&) const = default;
};

inline constexpr std::size_t kMaxParticleColliders3D = 32;
inline constexpr std::size_t kMaxParticleSdfCells3D = std::size_t{1} << 21U;
inline constexpr std::size_t kMaxParticleHeightTexels3D = std::size_t{1} << 20U;

inline constexpr std::size_t kMaxParticleAttractors3D = 32;
inline constexpr std::size_t kMaxParticleFieldTexels3D = std::size_t{1} << 18U;

inline constexpr std::uint32_t kMaxParticleNeighbors3D = 32;

struct ParticleStages3D {
    float neighbor_radius = 0.0F;
    std::uint32_t max_neighbors = 16;
    float separation = 0.0F;
    float cohesion = 0.0F;
    float alignment = 0.0F;
    float curl_strength = 0.0F;
    float curl_scale = 1.0F;
    float curl_speed = 0.0F;
    float drag = 0.0F;
    float min_speed = 0.0F;
    float max_speed = 0.0F;

    [[nodiscard]] bool active() const {
        return neighbor_radius > 0.0F || curl_strength != 0.0F || drag > 0.0F || min_speed > 0.0F ||
               max_speed > 0.0F;
    }
    bool operator==(const ParticleStages3D&) const = default;
};

struct ParticleStep3D {
    ParticleTransform emission = kParticleIdentity;
    Vec3f emitter_velocity;
    float system_phase = 0.0F;
    float prev_system_phase = 0.0F;
    float delta = 0.0F;
    float lifetime = 1.0F;
    float explosiveness = 0.0F;
    float randomness = 0.0F;
    float amount_ratio = 1.0F;
    float interp_to_end = 0.0F;
    float time = 0.0F;
    std::uint32_t cycle = 0;
    std::uint32_t seed = 0;
    bool emitting = true;
    bool fractional_delta = true;
    bool clear = false;
    std::vector<ParticleAttractor3D> attractors;
    std::vector<ParticleCollider3D> colliders;
    float collision_size = 0.01F;
    ParticleStages3D stages;

    bool operator==(const ParticleStep3D&) const = default;
};

struct Particle3D {
    Vec4 x{1.0F, 0.0F, 0.0F, 0.0F};
    Vec4 y{0.0F, 1.0F, 0.0F, 0.0F};
    Vec4 z{0.0F, 0.0F, 1.0F, 0.0F};
    Vec4 origin;
    Vec3f velocity;
    std::uint32_t flags = 0;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 custom;
    Vec4 userdata;

    [[nodiscard]] bool active() const { return (flags & kParticleActive) != 0; }
};
static_assert(sizeof(Particle3D) == 128);

void process_particles_3d(std::span<Particle3D> particles, const ParticleProcess3D& process,
                          std::span<const ParticleStep3D> steps);

void run_particle_stages_3d(std::span<Particle3D> particles, const ParticleStep3D& step, bool flat);

[[nodiscard]] std::uint32_t particle_cell_code_3d(std::int32_t x, std::int32_t y, std::int32_t z);

[[nodiscard]] Vec3f particle_curl_3d(Vec3f p, float time, std::uint32_t seed, bool flat);

struct ParticleContact3D {
    bool collided = false;
    Vec3f normal;
    float depth = 0.0F;
};
[[nodiscard]] ParticleContact3D particle_contact_3d(std::span<const ParticleCollider3D> colliders,
                                                    Vec3f position, float size);

[[nodiscard]] Vec3f particle_attraction_3d(std::span<const ParticleAttractor3D> attractors,
                                           Vec3f position);

enum class ParticleOrder3D : std::uint8_t {
    Index,
    Lifetime,
    ReverseLifetime,
    ViewDepth,
};

enum class ParticleAlign : std::uint8_t {
    Disabled,
    ZBillboard,
    YToVelocity,
    ZBillboardYToVelocity,
};

enum class ParticleBillboard : std::uint8_t { Disabled, Enabled, FixedY, Particles };

struct ParticleMeshDraw3D {
    ParticleOrder3D order = ParticleOrder3D::Index;
    std::uint32_t lifetime_split = 0;
    float remainder = 0.0F;
    ParticleAlign align = ParticleAlign::Disabled;
    ParticleTransform transform = kParticleIdentity;
    Vec3f sort_direction{0.0F, 0.0F, 1.0F};
    Vec3f align_up{0.0F, 1.0F, 0.0F};
    ParticleTransform camera = kParticleIdentity;
    ParticleBillboard billboard = ParticleBillboard::Disabled;
    bool keep_scale = false;
    std::uint32_t h_frames = 1;
    std::uint32_t v_frames = 1;
    bool anim_loop = false;
    std::array<float, 2> uv_scale{1.0F, 1.0F};
    std::array<float, 2> uv_offset{0.0F, 0.0F};
    std::array<float, 3> box_low{1.0F, 1.0F, 1.0F};
    std::array<float, 3> box_high{0.0F, 0.0F, 0.0F};

    [[nodiscard]] bool has_box() const {
        return box_low[0] <= box_high[0] && box_low[1] <= box_high[1] && box_low[2] <= box_high[2];
    }
    bool operator==(const ParticleMeshDraw3D&) const = default;
};

[[nodiscard]] std::uint32_t particle_draw_index_3d(std::uint32_t slot, std::uint32_t total,
                                                   ParticleOrder3D order,
                                                   std::uint32_t lifetime_split);

void particle_mesh_vertices_3d(std::span<const Particle3D> particles,
                               std::span<const Vertex3D> source, const ParticleMeshDraw3D& draw,
                               std::span<Vertex3D> out);

// NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class Particles3DId : std::uint32_t { None = 0 };

inline constexpr std::uint32_t kMaxParticles3D = 1000000;

namespace detail {

class ParticleStore3D {
public:
    [[nodiscard]] Result<Particles3DId> create(std::uint32_t amount);
    void destroy(Particles3DId particles);
    [[nodiscard]] Result<void> process(Particles3DId particles, const ParticleProcess3D& process,
                                       std::span<const ParticleStep3D> steps);
    [[nodiscard]] Result<std::span<const Particle3D>> particles(Particles3DId particles) const;

private:
    std::map<std::uint32_t, std::vector<Particle3D>> systems_;
    std::uint32_t next_ = 0;
};

}

}
