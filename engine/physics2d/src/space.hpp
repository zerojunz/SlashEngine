// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/assert.hpp"
#include "slash/core/jobs.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/world/cloth2d.hpp"
#include "slash/world/components.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/hair.hpp"
#include "slash/world/physics_debug.hpp"
#include "slash/world/physics_material.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/water.hpp"

#include <algorithm>
#include <array>
#include <box2d/box2d.h>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace slash::physics2d::detail {

inline constexpr float kPixelsPerMeter = 64.0F;
inline constexpr float kLinearSlop = 0.005F * kPixelsPerMeter;

inline constexpr std::uint64_t kShapeBit = std::uint64_t{1} << 32U;
inline constexpr std::uint64_t kQueryBit = std::uint64_t{1} << 33U;

enum class Kind : std::uint8_t { Rigid, Character, Animatable, Static, Area };

template <typename T>
class EntityMap {
public:
    using Entry = std::pair<entt::entity, T>;

    [[nodiscard]] T* find(entt::entity entity) {
        const auto found = index_.find(entity);
        return found != index_.end() ? &entries_[found->second].second : nullptr;
    }
    [[nodiscard]] const T* find(entt::entity entity) const {
        const auto found = index_.find(entity);
        return found != index_.end() ? &entries_[found->second].second : nullptr;
    }
    T& emplace(entt::entity entity, T value) {
        SLASH_ASSERT(!index_.contains(entity), "an entity is in the map once");
        index_.emplace(entity, entries_.size());
        return entries_.emplace_back(entity, std::move(value)).second;
    }
    template <typename Remove>
    void erase_if(Remove remove) {
        std::size_t kept = 0;
        for (Entry& entry : entries_) {
            if (!remove(entry.first, entry.second)) {
                if (&entries_[kept] != &entry) {
                    entries_[kept] = std::move(entry);
                }
                ++kept;
            }
        }
        entries_.resize(kept);
        index_.clear();
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            index_.emplace(entries_[i].first, i);
        }
    }
    void erase(entt::entity entity) {
        erase_if([entity](entt::entity other, const T& /*value*/) { return other == entity; });
    }
    void clear() {
        entries_.clear();
        index_.clear();
    }

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    [[nodiscard]] auto begin() { return entries_.begin(); }
    [[nodiscard]] auto end() { return entries_.end(); }
    [[nodiscard]] auto begin() const { return entries_.begin(); }
    [[nodiscard]] auto end() const { return entries_.end(); }

private:
    std::vector<Entry> entries_;
    std::unordered_map<entt::entity, std::size_t> index_;
};

inline b2Vec2 to_b2(Vec2 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y)};
}

inline Vec2 from_b2(b2Vec2 v) {
    return {v.x, v.y};
}

struct ShapePlacement {
    b2Rot rotation = b2Rot_identity;
    Vec2 position;
    Vec2 scale{1.0F, 1.0F};
    std::optional<world::Affine2D> owner;

    [[nodiscard]] b2Vec2 point(Vec2 local) const {
        b2Vec2 turned = b2Add(to_b2(position), b2RotateVector(rotation, to_b2(local)));
        if (owner) {
            turned = to_b2(owner->apply(from_b2(turned)));
        }
        return {static_cast<float>(turned.x * scale.x), static_cast<float>(turned.y * scale.y)};
    }
    [[nodiscard]] float radius(float value) const {
        float factor = std::max(std::abs(scale.x), std::abs(scale.y));
        if (owner) {
            const auto length = [](Vec2 v) { return std::sqrt((v.x * v.x) + (v.y * v.y)); };
            factor *= std::max(length(owner->x), length(owner->y));
        }
        return value * factor;
    }
    [[nodiscard]] b2Vec2 up() const {
        b2Vec2 turned = b2RotateVector(rotation, {0.0F, -1.0F});
        if (owner) {
            const Vec2 placed{(owner->x.x * turned.x) + (owner->y.x * turned.y),
                              (owner->x.y * turned.x) + (owner->y.y * turned.y)};
            turned = b2Normalize(to_b2(placed));
        }
        return turned;
    }
};

struct ShapeInfo {
    entt::entity entity = entt::null;
    Kind kind = Kind::Static;
    std::uint32_t layer = 1;
    std::uint32_t mask = 1;
    bool monitorable = true;
    bool one_way = false;
    float one_way_margin = 1.0F;
    b2Vec2 one_way_up{0.0F, -1.0F};
    std::optional<Vec2i> cell{};    // NOLINT(readability-redundant-member-init): a tile's cell
};

struct ShapeSource {
    entt::entity entity = entt::null;
    std::optional<world::Collider2D> shape;
    std::optional<world::PolygonCollider2D> polygon;
    std::optional<world::Affine2D> owner;

    friend bool operator==(const ShapeSource&, const ShapeSource&) = default;
};

struct ShapeKey {
    std::vector<ShapeSource> sources;
    Vec2 scale{1.0F, 1.0F};
    std::uint32_t layer = 1;
    std::uint32_t mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    bool monitoring = true;
    bool monitorable = true;
    bool overrides = false;
    bool hits = false;

    friend bool operator==(const ShapeKey&, const ShapeKey&) = default;
};

struct RigidKey {
    b2BodyType type = b2_dynamicBody;
    float mass = 1.0F;
    float inertia = 0.0F;
    float gravity_scale = 1.0F;
    float linear_damping = 0.0F;
    float angular_damping = 0.0F;
    bool fixed_rotation = false;
    bool bullet = false;
    bool sleep_enabled = true;
    float density = 0.0F;
    bool custom_center = false;
    Vec2 center;

    friend bool operator==(const RigidKey&, const RigidKey&) = default;
};

struct Environment {
    float gravity_scale = 1.0F;
    float linear_damping = 0.0F;
    float angular_damping = 0.0F;
    Vec2 pull;

    friend bool operator==(const Environment&, const Environment&) = default;
};

struct AreaForces {
    Vec2 gravity;
    float linear_damp = 0.0F;
    float angular_damp = 0.0F;
    bool gravity_overridden = false;
    std::vector<entt::entity> areas{}; // NOLINT(readability-redundant-member-init): in order
};

struct Body {
    entt::entity entity = entt::null;
    std::string name;
    Kind kind = Kind::Static;
    b2BodyId id = b2_nullBodyId;
    std::vector<ShapeInfo> info;
    std::vector<b2ShapeId> shapes;
    ShapeKey shape_key;
    RigidKey rigid_key;
    Environment environment;
    Vec2 constant_linear_velocity;
    float constant_angular_velocity = 0.0F;
    Vec2 position;
    float rotation = 0.0F;
    Vec2 linear_velocity;
    float angular_velocity = 0.0F;
    bool sleeping = false;
    std::vector<entt::entity> touching;
    entt::entity platform = entt::null;
    b2BodyId platform_body = b2_nullBodyId;
    std::uint32_t platform_layer = 0;
    TileShapes tiles;
    std::string surface;
    bool anchored = false;
    b2MassData anchored_mass{};
};

using JointKey = std::variant<world::PinJoint2D, world::SpringJoint2D, world::TrackJoint2D>;

struct Joint {
    b2JointId id = b2_nullJointId;
    JointKey key;
    Vec2 position;
    float rotation = 0.0F;
    b2BodyId body_a = b2_nullBodyId;
    b2BodyId body_b = b2_nullBodyId;
};

struct Impulse {
    entt::entity entity = entt::null;
    Vec2 impulse;
    Vec2 offset;
    float torque = 0.0F;
};

struct Tasks {
    jobs::Pool* pool = nullptr;
    std::deque<jobs::GroupId> groups;
};

struct Cloth2DBody {
    entt::entity entity{entt::null};
    std::string name;
    int columns = 0;
    int rows = 0;
    std::vector<Vec2> velocity;
    std::vector<Vec2> targets;
    std::vector<std::array<int, 2>> edges;
    std::vector<std::array<int, 2>> bends;
    std::vector<std::array<int, 4>> bend_sides;
    world::ClothPoints2D points;
    std::vector<std::array<int, 2>> outline;
    std::vector<std::array<int, 3>> triangles;
    std::vector<float> inverse_mass;
    float radius = 0.0F;
};

struct Hair2DBody {
    std::string name;
    std::string key;
    world::Strands strands;
    world::HairStrands out;
};

class Space {
public:
    explicit Space(const Settings& settings);
    ~Space();

    Space(const Space&) = delete;
    Space& operator=(const Space&) = delete;
    Space(Space&&) = delete;
    Space& operator=(Space&&) = delete;

    void set_settings(const Settings& settings);
    void apply_world_settings();
    void reset();

    void sync(world::World& world);
    void step(world::World& world, float seconds);

    [[nodiscard]] b2WorldId id() const noexcept { return world_; }
    [[nodiscard]] const Body* body(entt::entity entity) const;
    [[nodiscard]] const world::ClothPoints2D* cloth_points(entt::entity entity) const;
    [[nodiscard]] const EntityMap<std::unique_ptr<Cloth2DBody>>& cloth_bodies() const {
        return cloths_;
    }
    [[nodiscard]] Cloth2DBody* cloth_body(entt::entity entity);
    [[nodiscard]] const world::HairStrands* hair_strands(entt::entity entity) const;

    void queue(const Impulse& impulse) { impulses_.push_back(impulse); }

    struct Impact {
        float impulse = 0.0F;
        Vec2 point;
    };
    [[nodiscard]] std::unordered_map<entt::entity, Impact> take_impacts() {
        return std::exchange(impacts_, {});
    }
    [[nodiscard]] const Settings& settings() const { return settings_; }

    [[nodiscard]] Contacts contacts(const world::World& world, entt::entity entity) const;

    [[nodiscard]] world::MemoryPart memory() const;
    [[nodiscard]] AreaForces forces(const world::World& world, const world::Tree2D& tree,
                                    entt::entity entity) const;
    std::optional<world::PhysicsMaterial> material(const world::World& world,
                                                   const std::string& path);

private:
    void create_world(jobs::Pool& pool);
    void remove_stale(world::World& world);
    void sync(world::World& world, const world::Tree2D& tree);
    void sync_body(world::World& world, const world::Tree2D& tree, entt::entity entity, Kind kind);
    void build_shapes(world::World& world, Body& body, const ShapeKey& key);
    void sync_joints(world::World& world, const world::Tree2D& tree);
    void sync_tiles(world::World& world, const world::Tree2D& tree);
    void build_tile_shapes(world::World& world, Body& body, TileShapes tiles, Vec2 scale);
    void read_back(world::World& world, const world::Tree2D& tree);
    void move_characters(world::World& world, const world::Tree2D& tree, float seconds);
    using AreaLists = std::unordered_map<entt::entity, std::vector<const Body*>>;
    [[nodiscard]] AreaLists area_lists(const world::World& world) const;
    [[nodiscard]] AreaForces forces(const world::World& world, const world::Tree2D& tree,
                                    const Body& body, const std::vector<const Body*>* areas) const;
    void apply_areas(world::World& world, const world::Tree2D& tree);
    void emit_events(world::World& world);
    void destroy(Body& body);
    void apply_fields(world::World& world, const world::Tree2D& tree, float seconds);
    void apply_water(world::World& world, float seconds);
    void destroy_doomed(world::World& world);
    void finish_debug(const world::World& world, world::PhysicsDebugStep& step) const;
    void step_cloths(world::World& world, const world::Tree2D& tree, float seconds);
    void step_hair_2d(world::World& world, float seconds);
    void collect_hits();

    struct CachedMaterial {
        std::uint64_t version = 0;
        std::optional<world::PhysicsMaterial> material;
    };
    std::map<std::string, CachedMaterial, std::less<>> materials_;
    std::vector<entt::entity> doomed_;
    world::PhysicsDebugStep* debug_ = nullptr;

    Settings settings_;
    Tasks tasks_;
    b2WorldId world_ = b2_nullWorldId;
    b2BodyId ground_ = b2_nullBodyId;
    EntityMap<std::unique_ptr<Body>> bodies_;
    EntityMap<std::unique_ptr<Body>> tiles_;
    EntityMap<Joint> joints_;
    EntityMap<std::unique_ptr<Cloth2DBody>> cloths_;
    EntityMap<std::unique_ptr<Hair2DBody>> hairs_;
    std::vector<Impulse> impulses_;
    std::unordered_map<entt::entity, Impact> impacts_;
    std::set<std::tuple<std::string, std::string, bool>> touching_;
    std::set<std::string, std::less<>> removed_;
};

inline const ShapeInfo* info_of(b2ShapeId shape) {
    return static_cast<const ShapeInfo*>(b2Shape_GetUserData(shape));
}

[[nodiscard]] Space* find_space(world::World& world);

void move_character(b2WorldId space, Body& body, world::Transform2D& transform,
                    world::CharacterMover2D& character, float seconds);

[[nodiscard]] bool is_vehicle_wheel(const world::World& world, entt::entity entity);

void break_and_age_2d(world::World& world, Space& space, float seconds);
[[nodiscard]] world::FluidHost fluid_host_2d(const std::shared_ptr<Space>& space);
[[nodiscard]] world::WaterHost water_host_2d(world::World& world);

}
