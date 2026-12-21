// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/jobs.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/scene3d/cloth.hpp"
#include "slash/scene3d/collision.hpp"
#include "slash/scene3d/gridmap.hpp"
#include "slash/scene3d/hair.hpp"
#include "slash/scene3d/soft_body.hpp"
#include "slash/scene3d/terrain.hpp"
#include "slash/world/components.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/hair.hpp"
#include "slash/world/physical_bones.hpp"
#include "slash/world/physics_debug.hpp"
#include "slash/world/physics_material.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/water.hpp"
#include "slash/world/wind.hpp"

// clang-format off
#include <Jolt/Jolt.h>
#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Constraints/Constraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/SoftBody/SoftBodyContactListener.h>
// clang-format on

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace slash::world {
struct DamageProfile;
}

namespace slash::physics3d::detail {

inline constexpr float kEpsilon = 0.00001F;

enum class Kind : std::uint8_t { Rigid, Character, Animatable, Static, Area, Bone };

namespace broad {
inline constexpr JPH::BroadPhaseLayer kStatic{0};
inline constexpr JPH::BroadPhaseLayer kMoving{1};
inline constexpr JPH::BroadPhaseLayer kArea{2};
inline constexpr JPH::uint kCount = 3;
}

class Layers final : public JPH::BroadPhaseLayerInterface,
                     public JPH::ObjectVsBroadPhaseLayerFilter,
                     public JPH::ObjectLayerPairFilter {
public:
    Layers();

    [[nodiscard]] JPH::ObjectLayer to_object_layer(JPH::BroadPhaseLayer broad_phase_layer,
                                                   std::uint32_t layer, std::uint32_t mask);
    [[nodiscard]] std::tuple<JPH::BroadPhaseLayer, std::uint32_t, std::uint32_t>
    from_object_layer(JPH::ObjectLayer object_layer) const;

    [[nodiscard]] JPH::uint GetNumBroadPhaseLayers() const override { return broad::kCount; }
    [[nodiscard]] JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override;
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    [[nodiscard]] const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override;
#endif
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer,
                                     JPH::BroadPhaseLayer broad_phase_layer) const override;
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override;

private:
    std::vector<std::uint64_t> collisions_;
    std::unordered_map<std::uint64_t, JPH::ObjectLayer> by_collision_;
};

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

inline JPH::Vec3 to_jolt(Vec3 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

inline Vec3 from_jolt(JPH::Vec3Arg v) {
    return {v.GetX(), v.GetY(), v.GetZ()};
}

inline JPH::RVec3 to_jolt_place(Vec3 v) {
    return {v.x, v.y, v.z};
}

inline Vec3 from_jolt_place(JPH::RVec3Arg v) {
    return {v.GetX(), v.GetY(), v.GetZ()};
}

inline Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

inline float dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

[[nodiscard]] float length(Vec3 v);
[[nodiscard]] Vec3 normalized(Vec3 v);
[[nodiscard]] Vec3 slide(Vec3 v, Vec3 n);
[[nodiscard]] bool zero_approx(Vec3 v);
[[nodiscard]] float acos(float x);

struct Unscaled {
    world::Affine3D transform;
    Vec3 scale{1.0F, 1.0F, 1.0F};
};
[[nodiscard]] Unscaled unscale(const world::Affine3D& transform);
[[nodiscard]] JPH::Quat rotation_of(const world::Affine3D& basis);
[[nodiscard]] world::Affine3D affine_of(JPH::RVec3Arg position, JPH::QuatArg rotation);
[[nodiscard]] JPH::Mat44 matrix_of(const world::Affine3D& transform);
[[nodiscard]] JPH::RMat44 place_matrix_of(const world::Affine3D& transform);

struct BuiltShape {
    JPH::RefConst<JPH::Shape> shape;
    std::string error;
};
[[nodiscard]] BuiltShape build_shape(const world::Collider3D& shape, const Settings& settings = {});
[[nodiscard]] BuiltShape build_terrain_shape(const scene3d::TerrainData& data, Vec3 map_scale,
                                             bool centered, const Settings& tuning = {});
[[nodiscard]] JPH::RefConst<JPH::Shape> scaled(const JPH::Shape* shape, Vec3 scale);

struct Part {
    entt::entity entity = entt::null;
    world::Collider3D shape;
    world::Affine3D local;

    friend bool operator==(const Part&, const Part&) = default;
};

struct ShapeKey {
    std::vector<Part> parts;
    Vec3 scale{1.0F, 1.0F, 1.0F};
    std::shared_ptr<const std::vector<Vec3>> csg;
    std::shared_ptr<const std::vector<scene3d::GridShape>> grid;
    std::shared_ptr<const scene3d::TerrainData> terrain;
    Vec3 terrain_scale{1.0F, 1.0F, 1.0F};
    bool terrain_centered = false;
    struct Model {
        std::shared_ptr<const std::vector<world::Collider3D>> shapes;
        world::Affine3D local;

        friend bool operator==(const Model&, const Model&) = default;
    };
    std::vector<Model> models{};          // NOLINT(readability-redundant-member-init)
    std::optional<Vec3> center_of_mass{}; // NOLINT(readability-redundant-member-init)

    friend bool operator==(const ShapeKey&, const ShapeKey&) = default;
};

struct RigidKey {
    JPH::EMotionType motion = JPH::EMotionType::Dynamic;
    float mass = 1.0F;
    Vec3 inertia;
    JPH::EAllowedDOFs dofs = JPH::EAllowedDOFs::All;
    bool ccd = false;
    bool can_sleep = true;

    friend bool operator==(const RigidKey&, const RigidKey&) = default;
};

struct AreaForces {
    Vec3 gravity;
    float linear_damp = 0.0F;
    float angular_damp = 0.0F;
    std::vector<entt::entity> areas{}; // NOLINT(readability-redundant-member-init): in order
};

struct CachedTransform {
    Vec3 position;
    Vec3 rotation;
    Vec3 scale{1.0F, 1.0F, 1.0F};
    bool visible = true;
    bool top_level = false;
    std::size_t child_count = 0;

    friend bool operator==(const CachedTransform&, const CachedTransform&) = default;
};

struct TransformWatch {
    entt::entity entity = entt::null;
    bool has_transform = false;
    bool affects_shape = false;
    CachedTransform cached;
};

struct Body {
    entt::entity entity = entt::null;
    std::string name;
    Kind kind = Kind::Static;
    bool generated = false;
    world::PhysicalBoneMode bone_mode = world::PhysicalBoneMode::Static;
    JPH::BodyID id;
    JPH::RefConst<JPH::Shape> shape;
    std::vector<std::pair<std::size_t, JPH::RefConst<JPH::Shape>>> parts;
    std::optional<std::size_t> grid_part;
    ShapeKey shape_key;
    RigidKey rigid_key;
    std::uint32_t layer = 1;
    std::uint32_t mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    float density = 0.0F;
    float strength = 0.0F;
    std::string surface;
    bool anchored = false;
    Vec3 constant_linear_velocity;
    Vec3 constant_angular_velocity;
    world::Affine3D placed;
    bool has_transform = false;
    bool has_parent = false;
    CachedTransform cached_transform;
    std::vector<TransformWatch> watches;
    std::vector<std::pair<entt::entity, std::string>> tracked_models;
    std::optional<world::Affine3D> target;
    Vec3 linear_velocity;
    Vec3 angular_velocity;
    bool sleeping = false;
    Vec3 gravity;
    float total_linear_damp = 0.0F;
    float total_angular_damp = 0.0F;
    std::set<entt::entity> contacts;
    std::vector<entt::entity> touching;
    entt::entity platform = entt::null;
    std::uint32_t platform_layer = 0;
    std::vector<std::pair<entt::entity, bool>> overlaps;
    std::vector<entt::entity> overlapping_areas;
};

struct Impulse {
    entt::entity entity = entt::null;
    Vec3 impulse;
    Vec3 offset;
    Vec3 torque;
};

struct MotionCollision {
    Vec3 position;
    Vec3 normal;
    Vec3 collider_velocity;
    Vec3 collider_angular_velocity;
    float depth = 0.0F;
    entt::entity collider = entt::null;
    std::uint32_t collider_layer = 0;
    bool collider_is_character = false;

    [[nodiscard]] float angle(Vec3 up) const { return acos(dot(normal, up)); }
};

struct MotionResult {
    Vec3 travel;
    Vec3 remainder;
    float collision_depth = 0.0F;
    float collision_safe_fraction = 0.0F;
    float collision_unsafe_fraction = 0.0F;
    std::vector<MotionCollision> collisions;
};

struct MotionParameters {
    world::Affine3D from;
    Vec3 motion;
    float margin = 0.001F;
    int max_collisions = 1;
    bool recovery_as_collision = false;
    std::vector<entt::entity> exclude{}; // NOLINT(readability-redundant-member-init)
};

using JointKey = std::variant<world::PinJoint3D, world::HingeJoint3D, world::SlideJoint3D,
                              world::ConeJoint3D, world::SixAxisJoint3D>;

struct Joint {
    JPH::Ref<JPH::Constraint> constraint;
    JointKey key;
    world::Transform3D own;
    entt::entity node_a = entt::null;
    entt::entity node_b = entt::null;
    entt::entity body_a = entt::null;
    entt::entity body_b = entt::null;
    JPH::BodyID id_a;
    JPH::BodyID id_b;
    world::Affine3D local_a;
    world::Affine3D local_b;
    Vec3 com_a;
    Vec3 com_b;
};

struct BoneJoint {
    Joint joint;
    world::SimulatedBone3D made;
};

struct Wheel {
    world::Affine3D mount;
    Vec3 mount_scale{1.0F, 1.0F, 1.0F};
    world::Transform3D written;
    float delta_rotation = 0.0F;
};

struct VehicleInputs {
    float engine_force = 0.0F;
    float brake = 0.0F;
    float steering = 0.0F;
};

struct SoftBody {
    entt::entity entity = entt::null;
    std::string name;
    JPH::BodyID id;
    std::string mesh_key;
    float linear_stiffness = 0.5F;
    float shrinking_factor = 0.0F;
    std::vector<int> mesh_to_physics;
    std::vector<Vec3> mesh_positions;
    world::Affine3D placed;
    std::uint32_t layer = 1;
    std::uint32_t mask = 1;
    float total_mass = 1.0F;
    float pressure = 0.0F;
    float damping = 0.01F;
    int precision = 5;
    std::vector<int> pinned;
    std::vector<int> torn;
    std::map<std::array<std::uint32_t, 3>, int> face_triangles;
    float rest_scale = 1.0F;
    entt::entity ignore = entt::null;
    std::shared_ptr<const scene3d::SoftBodyPose> pose;
    std::shared_ptr<const scene3d::ClothSection> section;
    std::optional<world::Cloth3D> cloth;
    Vec3 scale;
    std::vector<world::Affine3D> skin;
    float drag = 0.0F;
};

struct KeptPoint {
    JPH::RVec3 place;
    JPH::RVec3 before;
    JPH::Vec3 velocity;
};

struct AreaWind {
    const Body* area = nullptr;
    float magnitude = 0.0F;
    float attenuation = 0.0F;
    JPH::Vec3 direction;
    JPH::RVec3 source;
};

class PoolJobSystem final : public JPH::JobSystemWithBarrier {
public:
    explicit PoolJobSystem(jobs::Pool& pool);
    ~PoolJobSystem() override;

    PoolJobSystem(const PoolJobSystem&) = delete;
    PoolJobSystem& operator=(const PoolJobSystem&) = delete;
    PoolJobSystem(PoolJobSystem&&) = delete;
    PoolJobSystem& operator=(PoolJobSystem&&) = delete;

    [[nodiscard]] int GetMaxConcurrency() const override;
    JPH::JobHandle CreateJob(const char* name, JPH::ColorArg color, const JobFunction& job_function,
                             JPH::uint32 num_dependencies = 0) override;
    void drain();

protected:
    void QueueJob(Job* job) override;
    void QueueJobs(Job** queued, JPH::uint num_jobs) override;
    void FreeJob(Job* job) override;

private:
    using AvailableJobs = JPH::FixedSizeFreeList<Job>;

    jobs::Pool* pool_ = nullptr;
    AvailableJobs jobs_;
    std::atomic<std::size_t> in_flight_{0};
    std::mutex pending_mutex_;
    std::vector<jobs::TaskId> pending_tasks_;
    std::vector<jobs::GroupId> pending_groups_;
    std::mutex done_mutex_;
    std::condition_variable done_cv_;
};

struct ContactRecord {
    entt::entity a = entt::null;
    entt::entity b = entt::null;
};

struct ImpactRecord {
    entt::entity entity = entt::null;
    entt::entity other = entt::null;
    float impulse = 0.0F;
    Vec3 point;
};

struct DebugContactRecord {
    entt::entity a = entt::null;
    entt::entity b = entt::null;
    Vec3 point;
    Vec3 normal;
    float depth = 0.0F;
    float speed = 0.0F;
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
struct alignas(64) ContactScratch {
    std::vector<ContactRecord> contacts;
    std::vector<ImpactRecord> impacts;
    std::vector<DebugContactRecord> debug_contacts;
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

class Space;

class ContactListener final : public JPH::ContactListener, public JPH::SoftBodyContactListener {
public:
    explicit ContactListener(Space& space) : space_(&space) {}

    JPH::ValidateResult OnContactValidate(const JPH::Body& a, const JPH::Body& b,
                                          JPH::RVec3Arg base_offset,
                                          const JPH::CollideShapeResult& result) override;

    void OnContactAdded(const JPH::Body& a, const JPH::Body& b,
                        const JPH::ContactManifold& manifold,
                        JPH::ContactSettings& settings) override;
    void OnContactPersisted(const JPH::Body& a, const JPH::Body& b,
                            const JPH::ContactManifold& manifold,
                            JPH::ContactSettings& settings) override;

    JPH::SoftBodyValidateResult
    OnSoftBodyContactValidate(const JPH::Body& soft, const JPH::Body& other,
                              JPH::SoftBodyContactSettings& settings) override;

private:
    void contact(const JPH::Body& a, const JPH::Body& b, JPH::ContactSettings& settings);

    Space* space_;
};

struct Hair3DBody {
    std::string name;
    std::shared_ptr<const scene3d::HairGrowth3D> growth;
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
    void reset();
    void detach_observers();

    void sync(world::World& world);
    void step(world::World& world, float seconds);

    [[nodiscard]] JPH::PhysicsSystem* system() const noexcept { return system_.get(); }
    [[nodiscard]] int job_concurrency() const noexcept;
    [[nodiscard]] SyncStats sync_stats() const noexcept { return sync_stats_; }
    [[nodiscard]] const Layers& layers() const noexcept { return layers_; }
    [[nodiscard]] const Body* body(entt::entity entity) const;
    [[nodiscard]] Body* body(entt::entity entity);
    [[nodiscard]] static Body* body_of(const JPH::Body& body) {
        return reinterpret_cast<Body*>(body.GetUserData()); // NOLINT
    }

    void queue(const Impulse& impulse) { impulses_.push_back(impulse); }

    [[nodiscard]] Contacts contacts(const world::World& world, entt::entity entity) const;
    [[nodiscard]] AreaForces forces(const world::World& world, const Body& body,
                                    Vec3 position) const;

    bool test_motion(const Body& body, const MotionParameters& parameters,
                     MotionResult& result) const;

    [[nodiscard]] std::optional<Vec3> velocity_at(const Body& body, Vec3 position) const;

    [[nodiscard]] std::optional<RayHit> cast_ray(Vec3 from, Vec3 to, const QueryFilter& filter,
                                                 bool hit_back_faces) const;

    [[nodiscard]] std::optional<world::PhysicsMaterial> material(const world::World& world,
                                                                 const std::string& path);

    [[nodiscard]] static std::optional<Vec3i> grid_cell(const Body& body,
                                                        const JPH::SubShapeID& id);

    [[nodiscard]] bool excepted(entt::entity a, entt::entity b) const;

    [[nodiscard]] const SoftBody* soft_body(entt::entity entity) const;
    [[nodiscard]] const SoftBody* soft_body(const JPH::BodyID& id) const;
    [[nodiscard]] bool sleeping(const SoftBody& soft) const;

    void note_contact(const Body& a, const Body& b);
    void note_debug_contact(const JPH::Body& a, const JPH::Body& b,
                            const JPH::ContactManifold& manifold);
    bool note_impact(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold);
    [[nodiscard]] ContactScratch& scratch_slot();

    struct Breakable {
        float threshold = 0.0F;
        float damage = 0.0F;
        float health = 0.0F;
        bool breaks = true;

        [[nodiscard]] bool broken_by(float impulse) const {
            return breaks && impulse >= threshold && (impulse - threshold) * damage >= health;
        }
    };
    struct Impact {
        float impulse = 0.0F;
        Vec3 point;
    };
    [[nodiscard]] std::unordered_map<entt::entity, Impact> take_impacts() {
        return std::exchange(impacts_, {});
    }

    [[nodiscard]] const Settings& settings() const { return settings_; }

    [[nodiscard]] world::MemoryPart memory() const;

private:
    struct MadeShape {
        std::uint32_t layer = 1;
        std::uint32_t mask = 1;
        float friction = 1.0F;
        float bounce = 0.0F;
        std::shared_ptr<const std::vector<Vec3>> faces;
        std::shared_ptr<const std::vector<scene3d::GridShape>> grid;
        std::shared_ptr<const scene3d::TerrainData> terrain;
        Vec3 terrain_scale{1.0F, 1.0F, 1.0F};
        bool terrain_centered = false;
        std::shared_ptr<const std::vector<world::Collider3D>> model;
    };

    struct HierarchyStamp {
        std::size_t links = 0;
        std::uint64_t hash = 0;

        friend bool operator==(const HierarchyStamp&, const HierarchyStamp&) = default;
    };
    [[nodiscard]] static HierarchyStamp hierarchy_stamp(const entt::registry& registry) noexcept;

    void observe(entt::registry& registry);
    void mark_structure_dirty() noexcept { structure_dirty_ = true; }
    void mark_generated_dirty() noexcept { generated_dirty_ = true; }
    void mark_soft_dirty() noexcept { soft_dirty_ = true; }
    void mark_cloth_dirty() noexcept { cloth_dirty_ = true; }
    void mark_joints_dirty() noexcept { joints_dirty_ = true; }
    void mark_transform_constructed() noexcept {
        if (!suppress_transform_dirty_) {
            structure_dirty_ = true;
        }
    }
    void mark_transform_destroyed() noexcept {
        if (!suppress_transform_dirty_) {
            structure_dirty_ = true;
        }
    }
    void refresh_body_tracking(const world::World& world, const world::Tree3D& tree, Body& body);
    void refresh_generated_tracking(const world::World& world, const world::Tree3D& tree,
                                    const std::vector<entt::entity>& made,
                                    const std::vector<entt::entity>& terrains);
    bool try_query_fast_path(world::World& world);
    void apply_body_transform(Body& body, const world::Affine3D& global,
                              const entt::registry& registry);
    void create_system(jobs::Pool& pool);
    void ensure_job_system(jobs::Pool& pool);
    void prepare_contact_scratch(const jobs::Pool& pool);
    void merge_contacts(const world::World& world);
    void remove_stale(world::World& world, const std::vector<entt::entity>& made);
    void sync(world::World& world, const world::Tree3D& tree);
    void sync_body(world::World& world, const world::Tree3D& tree, entt::entity entity, Kind kind,
                   const MadeShape* made = nullptr);
    void create_body(Body& body, const world::Affine3D& global, const world::World& world);
    void build_shape(const world::World& world, Body& body, const ShapeKey& key);
    void destroy(Body& body);
    void wake_in(const JPH::AABox& box);
    void pre_step(const world::World& world, float seconds);
    void apply_fields(const world::World& world, const world::Tree3D& tree, float seconds);
    void apply_water(world::World& world, float seconds);
    void apply_drives(const world::World& world, float seconds);
    [[nodiscard]] float mass_of(const Body& body, float own) const;
    void read_back(world::World& world, const world::Tree3D& tree);
    void move_characters(world::World& world, const world::Tree3D& tree, float seconds);
    void find_overlaps(const world::World& world);
    void emit_events(world::World& world);
    void finish_debug(const world::World& world, float seconds);
    void sync_soft_bodies(world::World& world, const world::Tree3D& tree);
    void create_soft_body(SoftBody& soft, const scene3d::MeshData& mesh,
                          const world::SoftBody3D& component);
    void destroy(SoftBody& soft);
    [[nodiscard]] std::vector<std::optional<KeptPoint>> keep_points(const SoftBody& soft) const;
    void restore_points(SoftBody& soft, const std::vector<std::optional<KeptPoint>>& kept);
    void update_masses(SoftBody& soft);
    void pre_step_soft_bodies(const world::World& world, const world::Tree3D& tree, float seconds);
    [[nodiscard]] std::vector<AreaWind> area_winds(const world::World& world,
                                                   const world::Tree3D& tree) const;
    bool blow_soft_body(const SoftBody& soft, float drag_coefficient, JPH::Body& body,
                        const world::WindField& field, double time,
                        const std::vector<AreaWind>& areas, float seconds) const;
    void read_soft_bodies(world::World& world);
    void sync_cloths(world::World& world, const world::Tree3D& tree);
    void create_cloth(SoftBody& soft, const world::Cloth3D& cloth, const world::Affine3D& place,
                      const std::vector<world::Affine3D>& joints);
    void pre_step_cloths(const world::World& world, const world::Tree3D& tree, float seconds);
    void read_cloths(world::World& world, const world::Tree3D& tree);
    void step_hair(world::World& world, float seconds);

public:
    [[nodiscard]] const world::HairStrands* hair_strands(entt::entity entity) const;

private:
    void sync_joints(world::World& world, const world::Tree3D& tree);
    void sync_bone_joints(world::World& world, const world::Tree3D& tree);
    void drop_joints(const JPH::BodyID& id);
    void remove_joint(Joint& joint);
    void pre_step_joints(float seconds);
    void pre_step_vehicles(world::World& world, const world::Tree3D& tree, float seconds);
    void step_vehicles(world::World& world, const world::Tree3D& tree, float seconds);
    [[nodiscard]] std::vector<const Body*> override_areas(const world::World& world,
                                                          const Body& body) const;

    Settings settings_;
    Layers layers_;
    ContactListener listener_{*this};
    std::unique_ptr<JPH::TempAllocator> temp_;
    std::unique_ptr<JPH::JobSystem> jobs_;
    jobs::Pool* jobs_pool_ = nullptr;
    int jobs_threads_ = 0;
    PoolJobSystem* pool_jobs_ = nullptr;
    std::vector<ContactScratch> scratch_;
    bool debug_contacts_enabled_ = false;
    std::unique_ptr<JPH::PhysicsSystem> system_;
    EntityMap<std::unique_ptr<Body>> bodies_;
    EntityMap<std::unique_ptr<SoftBody>> soft_bodies_;
    EntityMap<std::unique_ptr<SoftBody>> cloths_;
    EntityMap<std::unique_ptr<Hair3DBody>> hairs_;
    EntityMap<Joint> joints_;
    EntityMap<BoneJoint> bone_joints_;
    std::unordered_map<entt::entity, world::PhysicalBoneLink> bone_links_;
    std::set<std::pair<entt::entity, entt::entity>> exceptions_;
    std::unordered_map<entt::entity, Breakable> breakable_;
    std::unordered_map<entt::entity, Impact> impacts_;
    world::PhysicsDebugStep* debug_ = nullptr;
    std::map<std::pair<std::string, std::string>, world::DebugContact> debug_contacts_;
    EntityMap<Wheel> wheels_;
    EntityMap<VehicleInputs> vehicles_;
    std::vector<Impulse> impulses_;
    struct CachedMaterial {
        std::uint64_t version = 0;
        std::optional<world::PhysicsMaterial> material;
    };
    std::map<std::string, CachedMaterial, std::less<>> materials_;
    std::vector<entt::entity> doomed_;
    int added_ = 0;
    bool warned_full_ = false;
    std::set<std::tuple<std::string, std::string, bool>> touching_;
    std::set<std::string, std::less<>> removed_;
    entt::registry* observed_ = nullptr;
    std::vector<entt::scoped_connection> connections_;
    bool initialized_ = false;
    bool structure_dirty_ = true;
    bool generated_dirty_ = true;
    bool soft_dirty_ = true;
    bool cloth_dirty_ = true;
    bool joints_dirty_ = true;
    bool suppress_transform_dirty_ = false;
    HierarchyStamp hierarchy_stamp_;
    std::vector<TransformWatch> tracked_generated_;
    std::vector<std::pair<entt::entity, std::shared_ptr<const scene3d::TerrainData>>>
        tracked_terrains_;
    std::vector<entt::entity> areas_;
    std::vector<entt::entity> area_touched_bodies_;
    std::vector<JPH::BodyID> overlap_ids_scratch_;
    std::map<std::string, std::shared_ptr<const world::DamageProfile>, std::less<>>
        damage_tick_cache_;
    std::vector<Body*> root_dirty_scratch_;
    std::vector<Body*> tree_dirty_scratch_;
    SyncStats sync_stats_;
};

[[nodiscard]] Space* find_space(world::World& world);
[[nodiscard]] const Space* find_space(const world::World& world);

struct OwnForces {
    float gravity_scale = 1.0F;
    std::string_view linear_damp_mode;
    float linear_damp = 0.0F;
    std::string_view angular_damp_mode;
    float angular_damp = 0.0F;
    Vec3 constant_force;
    Vec3 constant_torque;
};
[[nodiscard]] std::optional<OwnForces> own_forces(const entt::registry& registry,
                                                  entt::entity entity, Kind kind);
[[nodiscard]] float with_own(float total, std::string_view mode, float own);

void set_up_jolt();

[[nodiscard]] JPH::MassProperties mass_properties(const JPH::Shape& shape, float mass,
                                                  Vec3 inertia);

void move_character(const Space& space, Body& body, world::Affine3D& transform,
                    world::CharacterMover3D& character, float seconds);

void break_and_age(world::World& world, Space& space, float seconds);
[[nodiscard]] world::FluidHost fluid_host(const std::shared_ptr<Space>& space);
[[nodiscard]] world::WaterHost water_host(world::World& world);

}
