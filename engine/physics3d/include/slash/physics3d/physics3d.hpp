// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/damage.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::physics3d {

struct Settings {
    float gravity = 9.8F;
    Vec3 gravity_vector{0.0F, -1.0F, 0.0F};
    float linear_damp = 0.1F;
    float angular_damp = 0.1F;
    bool areas_detect_static_bodies = false;
    int substeps = 1;
    int break_budget = 0;

    int velocity_steps = 10;
    int position_steps = 2;
    float baumgarte_stabilization_factor = 0.2F;
    float speculative_contact_distance = 0.02F;
    float penetration_slop = 0.02F;
    float continuous_cd_movement_threshold = 0.75F;
    float continuous_cd_max_penetration = 0.25F;
    bool body_pair_contact_cache_enabled = true;
    float body_pair_contact_cache_distance_threshold = 0.001F;
    float body_pair_contact_cache_angle_threshold = 0.034906585F;
    float bounce_velocity_threshold = 1.0F;
    bool allow_sleep = true;
    float sleep_velocity_threshold = 0.03F;
    float sleep_time_threshold = 0.5F;
    bool use_enhanced_internal_edge_removal = true;
    float soft_body_point_radius = 0.01F;
    int recovery_iterations = 4;
    float recovery_amount = 0.4F;
    bool motion_use_enhanced_internal_edge_removal = true;
    float collision_margin_fraction = 0.08F;
    float active_edge_threshold = 0.87266463F;
    float world_boundary_shape_size = 2000.0F;
    float max_linear_velocity = 500.0F;
    float max_angular_velocity = 47.1238898F;
    int max_bodies = 10240;
    int max_body_pairs = 65536;
    int max_contact_constraints = 20480;
    int temporary_memory_buffer_size = 4;

    friend bool operator==(const Settings&, const Settings&) = default;
};

[[nodiscard]] json::Value settings_schema();
[[nodiscard]] Settings parse_settings(const json::Value& settings);

void install(world::World& world, const Settings& settings = {});
void set_settings(world::World& world, const Settings& settings);
void reset(world::World& world);

struct QueryFilter {
    std::uint32_t collision_mask = 0xFFFFFFFFU;
    bool collide_with_bodies = true;
    bool collide_with_areas = false;
    std::vector<entt::entity> exclude{}; // NOLINT(readability-redundant-member-init)
};

struct RayHit {
    entt::entity entity = entt::null;
    Vec3 point;
    Vec3 normal;
    float fraction = 0.0F;
    std::optional<Vec3i> cell{}; // NOLINT(readability-redundant-member-init)
    std::string surface;
};

[[nodiscard]] std::optional<RayHit> raycast(world::World& world, Vec3 from, Vec3 to,
                                            const QueryFilter& filter = {});

[[nodiscard]] std::vector<entt::entity> overlap_point(world::World& world, Vec3 point,
                                                      const QueryFilter& filter = {},
                                                      std::size_t max_results = 32);

[[nodiscard]] std::vector<entt::entity> overlap_shape(world::World& world,
                                                      const world::Collider3D& shape, Vec3 position,
                                                      Vec3 rotation, const QueryFilter& filter = {},
                                                      std::size_t max_results = 32);

[[nodiscard]] std::optional<Vec3> closest_point(world::World& world, entt::entity entity,
                                                Vec3 point);

struct Contacts {
    std::vector<entt::entity> bodies;
    std::vector<entt::entity> areas;
};
[[nodiscard]] Contacts contacts(world::World& world, entt::entity entity);

struct Gravity {
    Vec3 gravity;
    float linear_damp = 0.0F;
    float angular_damp = 0.0F;
    std::vector<entt::entity> areas{}; // NOLINT(readability-redundant-member-init): in order
};
[[nodiscard]] std::optional<Gravity> gravity(world::World& world, entt::entity entity);

struct SoftBodyPoints {
    std::vector<Vec3> points;
    bool sleeping = false;
};
[[nodiscard]] std::optional<SoftBodyPoints> soft_body_points(world::World& world,
                                                             entt::entity entity);

std::vector<int> tear_soft_body(world::World& world, entt::entity entity, Vec3 center,
                                float radius);
std::vector<int> tear_cloth(world::World& world, entt::entity entity, Vec3 center, float radius);

[[nodiscard]] bool has_body(const world::World& world, entt::entity entity);

void apply_impulse(world::World& world, entt::entity entity, Vec3 impulse, Vec3 offset = {});
void apply_torque_impulse(world::World& world, entt::entity entity, Vec3 impulse);

[[nodiscard]] Result<std::vector<entt::entity>> break_body(world::World& world, entt::entity entity,
                                                           float push = 0.0F,
                                                           std::optional<Vec3> from = std::nullopt);

struct DamageReport {
    std::string id;
    float dealt = 0.0F;
    float health = 0.0F;
    int state = 0;
    bool broke = false;
    std::vector<std::string> pieces;
    bool fell = false;
    std::string deformed;
    bool killed = false;
    bool wrecked = false;
    bool queued = false;
    std::vector<std::string> effects;
};

[[nodiscard]] Result<DamageReport> damage_body(world::World& world, entt::entity entity,
                                               float amount, std::string_view kind,
                                               std::optional<Vec3> at, float push = 0.0F,
                                               std::optional<Vec3> direction = std::nullopt,
                                               std::string_view by = {});
std::string deform_body(world::World& world, entt::entity entity,
                        const world::DamageProfile& profile, float dealt, std::string_view kind,
                        std::optional<Vec3> at, std::optional<Vec3> direction = std::nullopt);
[[nodiscard]] std::vector<DamageReport> damage_area(world::World& world, Vec3 center, float radius,
                                                    float amount, std::string_view kind,
                                                    float push = 0.0F, std::string_view by = {});
std::vector<std::string> settle_group(world::World& world, std::string_view group);

[[nodiscard]] std::vector<Vec3> convex_hull_triangles(std::span<const Vec3> points);

[[nodiscard]] bool deterministic_build() noexcept;

namespace detail {

struct SyncStats {
    std::uint64_t full_syncs = 0;
    std::uint64_t query_fast_paths = 0;
    std::uint64_t transform_updates = 0;
};

[[nodiscard]] int space_job_concurrency(const world::World& world);
[[nodiscard]] SyncStats sync_stats(const world::World& world);
[[nodiscard]] bool has_jolt_body(const world::World& world, entt::entity entity);

}

}
