#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/components.hpp"
#include "slash/world/damage.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::physics2d {

struct Settings {
    float gravity = 980.0F;
    Vec2 gravity_vector{0.0F, 1.0F};
    float linear_damp = 0.1F;
    float angular_damp = 1.0F;
    int substeps = 4;
    int break_budget = 0;
    float contact_hertz = 30.0F;
    float contact_damping_ratio = 10.0F;
    float max_contact_push_speed = 192.0F;
    float max_linear_speed = 25600.0F;
    float bounce_velocity_threshold = 64.0F;
    float hit_event_threshold = 64.0F;
    bool allow_sleep = true;
    float sleep_velocity_threshold = 3.2F;
    bool enable_continuous = true;
    bool enable_warm_starting = true;
    bool enable_speculative = true;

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
    Vec2 point;
    Vec2 normal;
    float fraction = 0.0F;
    std::optional<Vec2i> cell{}; // NOLINT(readability-redundant-member-init)
    std::string surface;
};

[[nodiscard]] std::optional<RayHit> raycast(world::World& world, Vec2 from, Vec2 to,
                                            const QueryFilter& filter = {});

[[nodiscard]] std::vector<entt::entity> overlap_point(world::World& world, Vec2 point,
                                                      const QueryFilter& filter = {},
                                                      std::size_t max_results = 32);

[[nodiscard]] std::vector<entt::entity>
overlap_shape(world::World& world, const world::Collider2D& shape, Vec2 position, float rotation,
              const QueryFilter& filter = {}, std::size_t max_results = 32);

struct Contacts {
    std::vector<entt::entity> bodies;
    std::vector<entt::entity> areas;
};
[[nodiscard]] Contacts contacts(world::World& world, entt::entity entity);

struct Gravity {
    Vec2 gravity;
    float linear_damp = 0.0F;
    float angular_damp = 0.0F;
    std::vector<entt::entity> areas{}; // NOLINT(readability-redundant-member-init): in order
};
[[nodiscard]] std::optional<Gravity> gravity(world::World& world, entt::entity entity);

struct TileShape {
    Vec2i cell;
    std::vector<Vec2> points;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    bool one_way = false;
    float one_way_margin = 1.0F;
};
using TileShapes = std::shared_ptr<const std::vector<TileShape>>;
using TileShapeSource = std::function<TileShapes(const world::World& world, entt::entity layer)>;

void set_tile_shape_source(world::World& world, TileShapeSource source);
[[nodiscard]] TileShapes tile_shapes(const world::World& world, entt::entity layer);

void apply_impulse(world::World& world, entt::entity entity, Vec2 impulse, Vec2 offset = {});
void apply_torque_impulse(world::World& world, entt::entity entity, float impulse);

struct DamageReport2D {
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

using TileCarver = std::function<int(world::World& world, entt::entity layer, Vec2 center,
                                     float radius, bool apply)>;
void set_tile_carver(world::World& world, TileCarver carver);

std::string deform_body_2d(world::World& world, entt::entity entity,
                           const world::DamageProfile& profile, float dealt, std::string_view kind,
                           std::optional<Vec2> at, std::optional<Vec2> direction = std::nullopt);

[[nodiscard]] Result<std::vector<entt::entity>>
break_body_2d(world::World& world, entt::entity entity, float push = 0.0F,
              std::optional<Vec2> from = std::nullopt);
std::vector<int> tear_cloth_2d(world::World& world, entt::entity entity, Vec2 center, float radius);
[[nodiscard]] Result<DamageReport2D>
damage_body_2d(world::World& world, entt::entity entity, float amount, std::string_view kind,
               std::optional<Vec2> at = std::nullopt, float push = 0.0F,
               std::optional<Vec2> direction = std::nullopt, std::string_view by = {});
[[nodiscard]] std::vector<DamageReport2D> damage_area_2d(world::World& world, Vec2 center,
                                                         float radius, float amount,
                                                         std::string_view kind, float push = 0.0F,
                                                         std::string_view by = {});
std::vector<std::string> settle_group_2d(world::World& world, std::string_view group);

}
