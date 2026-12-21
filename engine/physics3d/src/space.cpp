#include "space.hpp"

#include "slash/core/assert.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/math.hpp"
#include "slash/core/profile.hpp"
#include "slash/scene3d/csg.hpp"
#include "slash/scene3d/foliage.hpp"
#include "slash/world/damage.hpp"
#include "slash/world/physics_cache.hpp"

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/RegisterTypes.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace slash::physics3d::detail {

namespace {

using world::CharacterMover3D;
using world::Collider3D;
using world::Destructible3D;
using world::MovingBody3D;
using world::RigidBody3D;
using world::SimulatedBone3D;
using world::StaticBody3D;
using world::Transform3D;
using world::Zone3D;

constexpr int kOptimizeAfter = 128;

std::atomic<std::uint64_t> g_jolt_bytes{0};
constexpr std::size_t kHeader = 16;

void* jolt_allocate(std::size_t size) {
    auto* raw = static_cast<unsigned char*>(std::malloc(size + kHeader)); // NOLINT
    if (raw == nullptr) {
        return nullptr;
    }
    std::memcpy(raw, &size, sizeof(size));
    g_jolt_bytes += size;
    return raw + kHeader; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
}

void jolt_free(void* block) {
    if (block == nullptr) {
        return;
    }
    auto* raw = static_cast<unsigned char*>(block) - kHeader; // NOLINT
    std::size_t size = 0;
    std::memcpy(&size, raw, sizeof(size));
    g_jolt_bytes -= size;
    std::free(raw); // NOLINT(cppcoreguidelines-no-malloc)
}

void* jolt_reallocate(void* block, std::size_t old_size, std::size_t new_size) {
    void* out = jolt_allocate(new_size);
    if (out != nullptr && block != nullptr) {
        std::memcpy(out, block, std::min(old_size, new_size));
    }
    jolt_free(block);
    return out;
}

void* jolt_aligned_allocate(std::size_t size, std::size_t alignment) {
    alignment = std::max(alignment, kHeader);
    auto* raw = static_cast<unsigned char*>(std::malloc(size + alignment + kHeader)); // NOLINT
    if (raw == nullptr) {
        return nullptr;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(raw) + kHeader; // NOLINT
    const std::uintptr_t aligned = (address + alignment - 1) & ~(alignment - 1);
    auto* block = reinterpret_cast<unsigned char*>(aligned); // NOLINT
    std::memcpy(block - kHeader, &raw, sizeof(raw));         // NOLINT
    std::memcpy(block - sizeof(size), &size, sizeof(size));  // NOLINT
    g_jolt_bytes += size;
    return block;
}

void jolt_aligned_free(void* block) {
    if (block == nullptr) {
        return;
    }
    auto* bytes = static_cast<unsigned char*>(block);
    unsigned char* raw = nullptr;
    std::size_t size = 0;
    std::memcpy(&raw, bytes - kHeader, sizeof(raw));        // NOLINT
    std::memcpy(&size, bytes - sizeof(size), sizeof(size)); // NOLINT
    g_jolt_bytes -= size;
    std::free(raw); // NOLINT(cppcoreguidelines-no-malloc)
}

void jolt_trace(const char* format, ...) {
    std::array<char, 512> text{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(text.data(), text.size(), format, args); // NOLINT
    va_end(args);
    log::warn("Jolt Physics", {{"message", std::string(text.data())}});
}

float combine_friction(const JPH::Body& a, const JPH::SubShapeID& /*a_part*/, const JPH::Body& b,
                       const JPH::SubShapeID& /*b_part*/) {
    return std::abs(std::min(a.GetFriction(), b.GetFriction()));
}

float combine_bounce(const JPH::Body& a, const JPH::SubShapeID& /*a_part*/, const JPH::Body& b,
                     const JPH::SubShapeID& /*b_part*/) {
    return std::clamp(a.GetRestitution() + b.GetRestitution(), 0.0F, 1.0F);
}

std::optional<Kind> kind_of(const entt::registry& registry, entt::entity entity) {
    if (registry.all_of<RigidBody3D>(entity)) {
        return Kind::Rigid;
    }
    if (registry.all_of<CharacterMover3D>(entity)) {
        return Kind::Character;
    }
    if (registry.all_of<MovingBody3D>(entity)) {
        return Kind::Animatable;
    }
    if (registry.all_of<StaticBody3D>(entity)) {
        return Kind::Static;
    }
    if (registry.all_of<Zone3D>(entity)) {
        return Kind::Area;
    }
    if (registry.all_of<SimulatedBone3D>(entity)) {
        return Kind::Bone;
    }
    return std::nullopt;
}

template <typename... Components>
bool has_any(const entt::registry& registry) {
    return (!registry.view<Components>().empty() || ...);
}

struct Fields {
    std::uint32_t layer = 1;
    std::uint32_t mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    Vec3 constant_linear_velocity;
    Vec3 constant_angular_velocity;
    std::string_view material;
};

Fields fields_of(const entt::registry& registry, entt::entity entity, Kind kind) {
    switch (kind) {
    case Kind::Rigid: {
        const auto& body = registry.get<RigidBody3D>(entity);
        return {body.collision_layer, body.collision_mask, body.friction, body.bounce, {}, {},
                body.physics_material};
    }
    case Kind::Animatable: {
        const auto& body = registry.get<MovingBody3D>(entity);
        return {body.collision_layer, body.collision_mask,           body.friction,
                body.bounce,          body.constant_linear_velocity, body.constant_angular_velocity,
                body.physics_material};
    }
    case Kind::Static: {
        const auto& body = registry.get<StaticBody3D>(entity);
        return {body.collision_layer, body.collision_mask,           body.friction,
                body.bounce,          body.constant_linear_velocity, body.constant_angular_velocity,
                body.physics_material};
    }
    case Kind::Character: {
        const auto& body = registry.get<CharacterMover3D>(entity);
        return {body.collision_layer, body.collision_mask, 0.0F, 0.0F, {}, {}, {}};
    }
    case Kind::Area: {
        const auto& area = registry.get<Zone3D>(entity);
        return {area.collision_layer, area.collision_mask, 0.0F, 0.0F, {}, {}, {}};
    }
    case Kind::Bone: {
        const auto& bone = registry.get<SimulatedBone3D>(entity);
        return {bone.collision_layer, bone.collision_mask, bone.friction, bone.bounce, {}, {},
                bone.physics_material};
    }
    }
    return {};
}

bool overrides_space(const Zone3D& area) {
    return area.gravity_mode != "disabled" || area.linear_damp_mode != "disabled" ||
           area.angular_damp_mode != "disabled";
}

CachedTransform snapshot(const Transform3D& transform) {
    return {.position = transform.position,
            .rotation = transform.rotation,
            .scale = transform.scale,
            .visible = transform.visible,
            .top_level = transform.top_level,
            .child_count = transform.children.size()};
}

bool same_transform_snapshot(const Transform3D& transform, const CachedTransform& cached) noexcept {
    return transform.position == cached.position && transform.rotation == cached.rotation &&
           transform.scale == cached.scale && transform.visible == cached.visible &&
           transform.top_level == cached.top_level &&
           transform.children.size() == cached.child_count;
}

class SuppressTransformDirty {
public:
    explicit SuppressTransformDirty(bool& flag) : flag_(flag), previous_(flag) { flag_ = true; }
    ~SuppressTransformDirty() { flag_ = previous_; }
    SuppressTransformDirty(const SuppressTransformDirty&) = delete;
    SuppressTransformDirty& operator=(const SuppressTransformDirty&) = delete;
    SuppressTransformDirty(SuppressTransformDirty&&) = delete;
    SuppressTransformDirty& operator=(SuppressTransformDirty&&) = delete;

private:
    bool& flag_;
    bool previous_;
};

bool has_csg_components(const entt::registry& registry) {
    return has_any<world::SolidGroup3D, world::SolidBox3D, world::SolidSphere3D,
                   world::SolidCylinder3D, world::SolidTorus3D, world::SolidExtrusion3D,
                   world::SolidMesh3D>(registry);
}

Vec3 scale_of(const entt::registry& registry, const world::Tree3D& tree, entt::entity entity) {
    Vec3 scale{1.0F, 1.0F, 1.0F};
    for (std::size_t steps = 0; entity != entt::null && steps < 4096; ++steps) {
        const auto* transform = registry.try_get<Transform3D>(entity);
        if (transform == nullptr) {
            break;
        }
        scale = {scale.x * transform->scale.x, scale.y * transform->scale.y,
                 scale.z * transform->scale.z};
        entity = tree.transform_parent(entity);
    }
    return scale;
}

world::Affine3D shape_transform(const Collider3D& shape) {
    Transform3D transform;
    transform.position = shape.position;
    transform.rotation = shape.rotation;
    return world::affine(transform);
}

ShapeKey shape_key_of(const entt::registry& registry, const world::Tree3D& tree,
                      entt::entity entity) {
    ShapeKey key;
    if (const auto* rigid = registry.try_get<RigidBody3D>(entity);
        rigid != nullptr && rigid->center_of_mass_mode == "custom") {
        key.center_of_mass = rigid->center_of_mass;
    }
    if (const auto* shape = registry.try_get<Collider3D>(entity); shape != nullptr) {
        key.parts.push_back({.entity = entity, .shape = *shape, .local = shape_transform(*shape)});
    }
    if (const auto* transform = registry.try_get<Transform3D>(entity); transform != nullptr) {
        for (const entt::entity child : transform->children) {
            const auto* shape =
                registry.valid(child) ? registry.try_get<Collider3D>(child) : nullptr;
            if (shape == nullptr || tree.transform_parent(child) != entity ||
                kind_of(registry, child).has_value()) {
                continue;
            }
            key.parts.push_back({.entity = child,
                                 .shape = *shape,
                                 .local = world::affine(registry.get<Transform3D>(child)) *
                                          shape_transform(*shape)});
        }
    }
    key.scale = scale_of(registry, tree, entity);
    return key;
}

void add_model_shapes(const world::World& world, const world::Tree3D& tree, entt::entity entity,
                      ShapeKey& key) {
    const entt::registry& registry = world.ecs();
    if (auto shapes = scene3d::model_shapes(world, entity); shapes != nullptr) {
        key.models.push_back({.shapes = std::move(shapes), .local = {}});
    }
    const auto* transform = registry.try_get<Transform3D>(entity);
    if (transform == nullptr) {
        return;
    }
    for (const entt::entity child : transform->children) {
        if (!registry.valid(child) || tree.transform_parent(child) != entity ||
            kind_of(registry, child).has_value()) {
            continue;
        }
        if (auto shapes = scene3d::model_shapes(world, child); shapes != nullptr) {
            key.models.push_back({.shapes = std::move(shapes),
                                  .local = world::affine(registry.get<Transform3D>(child))});
        }
    }
}

JPH::EAllowedDOFs dofs_of(const RigidBody3D& rigid, JPH::EMotionType motion) {
    using JPH::EAllowedDOFs;
    if (motion == JPH::EMotionType::Static) {
        return EAllowedDOFs::All;
    }
    auto dofs = static_cast<std::uint8_t>(EAllowedDOFs::All);
    const auto lock = [&dofs](bool locked, EAllowedDOFs axis) {
        if (locked) {
            dofs = static_cast<std::uint8_t>(dofs & ~static_cast<std::uint8_t>(axis));
        }
    };
    lock(rigid.axis_lock_linear_x, EAllowedDOFs::TranslationX);
    lock(rigid.axis_lock_linear_y, EAllowedDOFs::TranslationY);
    lock(rigid.axis_lock_linear_z, EAllowedDOFs::TranslationZ);
    lock(rigid.axis_lock_angular_x || rigid.lock_rotation, EAllowedDOFs::RotationX);
    lock(rigid.axis_lock_angular_y || rigid.lock_rotation, EAllowedDOFs::RotationY);
    lock(rigid.axis_lock_angular_z || rigid.lock_rotation, EAllowedDOFs::RotationZ);
    if (dofs == 0) {
        return EAllowedDOFs::All;
    }
    return static_cast<EAllowedDOFs>(dofs); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
}

RigidKey rigid_key_of(const RigidBody3D& rigid) {
    JPH::EMotionType motion = JPH::EMotionType::Dynamic;
    if (rigid.frozen) {
        motion = rigid.frozen_mode == "kinematic" ? JPH::EMotionType::Kinematic
                                                  : JPH::EMotionType::Static;
    }
    return {.motion = motion,
            .mass = rigid.mass,
            .inertia = rigid.inertia,
            .dofs = dofs_of(rigid, motion),
            .ccd = rigid.continuous_cd,
            .can_sleep = rigid.can_sleep};
}

RigidKey bone_key_of(const SimulatedBone3D& bone, world::PhysicalBoneMode mode) {
    JPH::EMotionType motion = JPH::EMotionType::Static;
    if (mode == world::PhysicalBoneMode::Simulate) {
        motion = JPH::EMotionType::Dynamic;
    } else if (mode == world::PhysicalBoneMode::Follow) {
        motion = JPH::EMotionType::Kinematic;
    }
    return {.motion = motion,
            .mass = bone.mass,
            .inertia = {},
            .dofs = JPH::EAllowedDOFs::All,
            .ccd = false,
            .can_sleep = bone.can_sleep};
}

JPH::EMotionType motion_of(Kind kind, const RigidKey& rigid) {
    switch (kind) {
    case Kind::Rigid:
    case Kind::Bone:
        return rigid.motion;
    case Kind::Character:
    case Kind::Animatable:
        return JPH::EMotionType::Kinematic;
    case Kind::Static:
    case Kind::Area:
        return JPH::EMotionType::Static;
    }
    return JPH::EMotionType::Static;
}

JPH::BroadPhaseLayer broad_of(Kind kind, JPH::EMotionType motion) {
    if (kind == Kind::Area) {
        return broad::kArea;
    }
    return motion == JPH::EMotionType::Static ? broad::kStatic : broad::kMoving;
}

void warn_shape(const world::World& world, entt::entity entity, std::string_view problem) {
    log::warn("physics shape left out",
              {{"entity", std::string(world.id_of(entity))}, {"problem", std::string(problem)}});
}

template <typename T, typename Get>
bool integrate(T& value, const std::string& mode, Get get) {
    if (mode == "combine") {
        value = value + get();
        return false;
    }
    if (mode == "combine_replace") {
        value = value + get();
        return true;
    }
    if (mode == "replace") {
        value = get();
        return true;
    }
    if (mode == "replace_combine") {
        value = get();
        return false;
    }
    return false;
}

class AreaBroadFilter final : public JPH::BroadPhaseLayerFilter {
public:
    AreaBroadFilter(bool statics, bool areas) : statics_(statics), areas_(areas) {}
    [[nodiscard]] bool ShouldCollide(JPH::BroadPhaseLayer layer) const override {
        return layer == broad::kMoving || (areas_ && layer == broad::kArea) ||
               (statics_ && layer == broad::kStatic);
    }

private:
    bool statics_;
    bool areas_;
};

class MaskFilter final : public JPH::ObjectLayerFilter {
public:
    MaskFilter(const Layers& layers, std::uint32_t mask) : layers_(&layers), mask_(mask) {}
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer) const override {
        return (std::get<1>(layers_->from_object_layer(layer)) & mask_) != 0;
    }

private:
    const Layers* layers_;
    std::uint32_t mask_;
};

class AreaBodyFilter final : public JPH::BodyFilter {
public:
    AreaBodyFilter(const world::World& world, JPH::BodyID self) : world_(&world), self_(self) {}
    [[nodiscard]] bool ShouldCollide(const JPH::BodyID& id) const override { return id != self_; }
    [[nodiscard]] bool ShouldCollideLocked(const JPH::Body& body) const override {
        const Body* other = Space::body_of(body);
        if (other == nullptr) {
            return false;
        }
        if (other->kind != Kind::Area) {
            return true;
        }
        const auto* area = world_->ecs().try_get<Zone3D>(other->entity);
        return area != nullptr && area->detectable;
    }

private:
    const world::World* world_;
    JPH::BodyID self_;
};

}

float with_own(float total, std::string_view mode, float own) {
    return mode == "replace" ? own : total + own;
}

std::optional<OwnForces> own_forces(const entt::registry& registry, entt::entity entity,
                                    Kind kind) {
    if (kind == Kind::Rigid) {
        const auto& rigid = registry.get<RigidBody3D>(entity);
        return OwnForces{.gravity_scale = rigid.gravity_scale,
                         .linear_damp_mode = rigid.linear_damp_mode,
                         .linear_damp = rigid.linear_damp,
                         .angular_damp_mode = rigid.angular_damp_mode,
                         .angular_damp = rigid.angular_damp,
                         .constant_force = rigid.constant_force,
                         .constant_torque = rigid.constant_torque};
    }
    if (kind == Kind::Bone) {
        const auto& bone = registry.get<SimulatedBone3D>(entity);
        return OwnForces{.gravity_scale = bone.gravity_scale,
                         .linear_damp_mode = bone.linear_damp_mode,
                         .linear_damp = bone.linear_damp,
                         .angular_damp_mode = bone.angular_damp_mode,
                         .angular_damp = bone.angular_damp,
                         .constant_force = {},
                         .constant_torque = {}};
    }
    return std::nullopt;
}

Layers::Layers() {
    collisions_.push_back(0);
    by_collision_.emplace(0, JPH::ObjectLayer{0});
}

JPH::ObjectLayer Layers::to_object_layer(JPH::BroadPhaseLayer broad_phase_layer,
                                         std::uint32_t layer, std::uint32_t mask) {
    constexpr std::size_t kIndexes = 1U << 13U;
    const std::uint64_t collision = (std::uint64_t{layer} << 32U) | mask;
    JPH::ObjectLayer index = 0;
    if (const auto found = by_collision_.find(collision); found != by_collision_.end()) {
        index = found->second;
    } else if (collisions_.size() < kIndexes) {
        index = static_cast<JPH::ObjectLayer>(collisions_.size());
        collisions_.push_back(collision);
        by_collision_.emplace(collision, index);
    } else {
        log::warn("too many collision layer and mask pairs for 3D physics",
                  {{"limit", static_cast<int>(kIndexes)}});
    }
    const auto upper =
        static_cast<unsigned>(static_cast<JPH::BroadPhaseLayer::Type>(broad_phase_layer));
    return static_cast<JPH::ObjectLayer>((upper << 13U) | index);
}

std::tuple<JPH::BroadPhaseLayer, std::uint32_t, std::uint32_t>
Layers::from_object_layer(JPH::ObjectLayer object_layer) const {
    const auto broad_phase_layer = JPH::BroadPhaseLayer(
        static_cast<JPH::BroadPhaseLayer::Type>(static_cast<unsigned>(object_layer) >> 13U));
    const std::size_t index = object_layer & 0x1FFFU;
    const std::uint64_t collision = index < collisions_.size() ? collisions_[index] : 0;
    return {broad_phase_layer, static_cast<std::uint32_t>(collision >> 32U),
            static_cast<std::uint32_t>(collision & 0xFFFFFFFFU)};
}

JPH::BroadPhaseLayer Layers::GetBroadPhaseLayer(JPH::ObjectLayer layer) const {
    return std::get<0>(from_object_layer(layer));
}

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
const char* Layers::GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const {
    if (layer == broad::kStatic) {
        return "static";
    }
    return layer == broad::kMoving ? "moving" : "area";
}
#endif

bool Layers::ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broad_phase_layer) const {
    const JPH::BroadPhaseLayer own = GetBroadPhaseLayer(layer);
    if (own == broad::kStatic) {
        return broad_phase_layer == broad::kMoving;
    }
    if (own == broad::kMoving) {
        return broad_phase_layer == broad::kMoving || broad_phase_layer == broad::kStatic;
    }
    return false;
}

bool Layers::ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const {
    const auto [broad_a, layer_a, mask_a] = from_object_layer(a);
    const auto [broad_b, layer_b, mask_b] = from_object_layer(b);
    return (mask_a & layer_b) != 0 || (mask_b & layer_a) != 0;
}

JPH::ValidateResult ContactListener::OnContactValidate(const JPH::Body& a, const JPH::Body& b,
                                                       JPH::RVec3Arg /*base_offset*/,
                                                       const JPH::CollideShapeResult& /*result*/) {
    const Body* first = Space::body_of(a);
    const Body* second = Space::body_of(b);
    if (first != nullptr && second != nullptr && space_->excepted(first->entity, second->entity)) {
        return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
    }
    return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
}

bool Space::excepted(entt::entity a, entt::entity b) const {
    return !exceptions_.empty() && exceptions_.contains(std::minmax(a, b));
}

void ContactListener::OnContactAdded(const JPH::Body& a, const JPH::Body& b,
                                     const JPH::ContactManifold& manifold,
                                     JPH::ContactSettings& settings) {
    contact(a, b, settings);
    space_->note_debug_contact(a, b, manifold);
    if (space_->note_impact(a, b, manifold)) {
        settings.mIsSensor = true;
    }
}

PoolJobSystem::PoolJobSystem(jobs::Pool& pool) : pool_(&pool) {
    Init(JPH::cMaxPhysicsBarriers);
    jobs_.Init(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsJobs);
}

PoolJobSystem::~PoolJobSystem() {
    drain();
}

int PoolJobSystem::GetMaxConcurrency() const {
    return pool_->thread_count() + 1;
}

JPH::JobHandle PoolJobSystem::CreateJob(const char* name, JPH::ColorArg color,
                                        const JobFunction& job_function,
                                        JPH::uint32 num_dependencies) {
    JPH::uint32 index = AvailableJobs::cInvalidObjectIndex;
    for (;;) {
        index = jobs_.ConstructObject(name, color, this, job_function, num_dependencies);
        if (index != AvailableJobs::cInvalidObjectIndex) {
            break;
        }
        JPH_ASSERT(false, "No jobs available!");
        std::this_thread::yield();
    }
    Job* job = &jobs_.Get(index);
    JPH::JobHandle handle(job);
    if (num_dependencies == 0) {
        QueueJob(job);
    }
    return handle;
}

void PoolJobSystem::QueueJob(Job* job) {
    if (pool_->thread_count() == 0) {
        job->AddRef();
        job->Execute();
        job->Release();
        return;
    }
    job->AddRef();
    in_flight_.fetch_add(1, std::memory_order_acq_rel);
    const jobs::TaskId id = pool_->add_task([this, job] {
        job->Execute();
        job->Release();
        if (in_flight_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            const std::lock_guard lock(done_mutex_);
            done_cv_.notify_all();
        }
    });
    const std::lock_guard lock(pending_mutex_);
    pending_tasks_.push_back(id);
}

void PoolJobSystem::QueueJobs(Job** queued, JPH::uint num_jobs) {
    JPH_ASSERT(num_jobs > 0);
    if (num_jobs == 0) {
        return;
    }
    const std::span<Job* const> list(queued, num_jobs);
    if (pool_->thread_count() == 0) {
        for (Job* job : list) {
            job->AddRef();
            job->Execute();
            job->Release();
        }
        return;
    }
    if (num_jobs == 1) {
        QueueJob(list.front());
        return;
    }
    auto batch = std::make_shared<std::vector<Job*>>(list.begin(), list.end());
    for (Job* job : *batch) {
        job->AddRef();
    }
    in_flight_.fetch_add(batch->size(), std::memory_order_acq_rel);
    const jobs::GroupId id = pool_->add_group_task(
        [this, batch](std::size_t index) {
            Job* job = (*batch)[index];
            job->Execute();
            job->Release();
            if (in_flight_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                const std::lock_guard lock(done_mutex_);
                done_cv_.notify_all();
            }
        },
        batch->size());
    const std::lock_guard lock(pending_mutex_);
    pending_groups_.push_back(id);
}

void PoolJobSystem::FreeJob(Job* job) {
    jobs_.DestructObject(job);
}

void PoolJobSystem::drain() {
    while (true) {
        std::vector<jobs::TaskId> tasks;
        std::vector<jobs::GroupId> groups;
        {
            const std::lock_guard lock(pending_mutex_);
            if (pending_tasks_.empty() && pending_groups_.empty()) {
                break;
            }
            tasks.swap(pending_tasks_);
            groups.swap(pending_groups_);
        }
        for (const jobs::TaskId id : tasks) {
            pool_->wait_for_task_completion(id);
        }
        for (const jobs::GroupId id : groups) {
            pool_->wait_for_group_task_completion(id);
        }
    }
    std::unique_lock lock(done_mutex_);
    done_cv_.wait(lock, [&] { return in_flight_.load(std::memory_order_acquire) == 0; });
}

ContactScratch& Space::scratch_slot() {
    SLASH_ASSERT(!scratch_.empty(), "contact scratch must be prepared before Jolt callbacks");
    const int index = jobs_pool_ != nullptr ? jobs_pool_->thread_index() : 0;
    const std::size_t clamped =
        std::min(static_cast<std::size_t>(std::max(index, 0)), scratch_.size() - 1);
    return scratch_[clamped];
}

void Space::prepare_contact_scratch(const jobs::Pool& pool) {
    const std::size_t count = static_cast<std::size_t>(std::max(pool.thread_count(), 0)) + 1;
    if (scratch_.size() != count) {
        scratch_.resize(count);
    }
    for (ContactScratch& slot : scratch_) {
        slot.contacts.clear();
        slot.impacts.clear();
        slot.debug_contacts.clear();
    }
}

void Space::merge_contacts(const world::World& world) {
    for (const ContactScratch& slot : scratch_) {
        for (const ContactRecord& record : slot.contacts) {
            if (Body* a = body(record.a); a != nullptr && a->kind == Kind::Rigid) {
                a->contacts.insert(record.b);
            }
            if (Body* b = body(record.b); b != nullptr && b->kind == Kind::Rigid) {
                b->contacts.insert(record.a);
            }
        }
    }
    const auto better_impact = [](const ImpactRecord& candidate, const ImpactRecord& current) {
        if (candidate.impulse != current.impulse) {
            return candidate.impulse > current.impulse;
        }
        if (candidate.other != current.other) {
            return entt::to_integral(candidate.other) < entt::to_integral(current.other);
        }
        return std::tie(candidate.point.x, candidate.point.y, candidate.point.z) <
               std::tie(current.point.x, current.point.y, current.point.z);
    };
    std::unordered_map<entt::entity, ImpactRecord> best_impacts;
    for (const ContactScratch& slot : scratch_) {
        for (const ImpactRecord& record : slot.impacts) {
            const auto found = best_impacts.find(record.entity);
            if (found == best_impacts.end() || better_impact(record, found->second)) {
                best_impacts.insert_or_assign(record.entity, record);
            }
        }
    }
    for (const auto& [entity, record] : best_impacts) {
        const auto found = impacts_.find(entity);
        if (found == impacts_.end() || record.impulse > found->second.impulse) {
            impacts_.insert_or_assign(entity,
                                      Impact{.impulse = record.impulse, .point = record.point});
        }
    }
    if (debug_contacts_enabled_) {
        const auto better_debug = [](const world::DebugContact& candidate,
                                     const world::DebugContact& current) {
            if (candidate.depth != current.depth) {
                return candidate.depth > current.depth;
            }
            if (candidate.speed != current.speed) {
                return candidate.speed > current.speed;
            }
            return std::tie(candidate.point.x, candidate.point.y, candidate.point.z,
                            candidate.normal.x, candidate.normal.y, candidate.normal.z) <
                   std::tie(current.point.x, current.point.y, current.point.z, current.normal.x,
                            current.normal.y, current.normal.z);
        };
        for (const ContactScratch& slot : scratch_) {
            for (const DebugContactRecord& record : slot.debug_contacts) {
                const std::string_view first_id = world.id_of(record.a);
                const std::string_view second_id = world.id_of(record.b);
                if (first_id.empty() || second_id.empty()) {
                    continue;
                }
                const bool swap = second_id < first_id;
                world::DebugContact contact{
                    .a = std::string(swap ? second_id : first_id),
                    .b = std::string(swap ? first_id : second_id),
                    .point = record.point,
                    .normal = swap ? record.normal * -1.0F : record.normal,
                    .depth = record.depth,
                    .speed = record.speed,
                };
                std::pair<std::string, std::string> key{contact.a, contact.b};
                const auto found = debug_contacts_.find(key);
                if (found == debug_contacts_.end()) {
                    debug_contacts_.emplace(std::move(key), std::move(contact));
                } else if (better_debug(contact, found->second)) {
                    found->second = std::move(contact);
                }
            }
        }
        debug_contacts_enabled_ = false;
    }
}

bool Space::note_impact(const JPH::Body& a, const JPH::Body& b,
                        const JPH::ContactManifold& manifold) {
    if (breakable_.empty() || a.IsSensor() || b.IsSensor() ||
        manifold.mRelativeContactPointsOn1.empty()) {
        return false;
    }
    const Body* first = Space::body_of(a);
    const Body* second = Space::body_of(b);
    if (first == nullptr || second == nullptr) {
        return false;
    }
    const auto breakable = [&](const Body& body) -> const Breakable* {
        const auto found = breakable_.find(body.entity);
        return found != breakable_.end() ? &found->second : nullptr;
    };
    const Breakable* breakable_a = breakable(*first);
    const Breakable* breakable_b = breakable(*second);
    if (breakable_a == nullptr && breakable_b == nullptr) {
        return false;
    }
    float inverse_mass = 0.0F;
    for (const JPH::Body* body : {&a, &b}) {
        if (body->IsDynamic()) {
            inverse_mass += body->GetMotionPropertiesUnchecked()->GetInverseMass();
        }
    }
    if (inverse_mass <= 0.0F) {
        return false;
    }
    const JPH::RVec3 point = manifold.GetWorldSpaceContactPointOn1(0);
    const float speed =
        (a.GetPointVelocity(point) - b.GetPointVelocity(point)).Dot(manifold.mWorldSpaceNormal);
    if (speed <= 0.0F) {
        return false;
    }
    const float impulse = speed / inverse_mass;
    const Vec3 where = from_jolt_place(point);
    bool breaks = false;
    ContactScratch& slot = scratch_slot();
    for (const auto& [body, other, limit] :
         {std::tuple{first, second, breakable_a}, std::tuple{second, first, breakable_b}}) {
        if (limit != nullptr && impulse >= limit->threshold) {
            slot.impacts.push_back({.entity = body->entity,
                                    .other = other->entity,
                                    .impulse = impulse,
                                    .point = where});
            breaks = breaks || limit->broken_by(impulse);
        }
    }
    return breaks;
}

void ContactListener::OnContactPersisted(const JPH::Body& a, const JPH::Body& b,
                                         const JPH::ContactManifold& manifold,
                                         JPH::ContactSettings& settings) {
    contact(a, b, settings);
    space_->note_debug_contact(a, b, manifold);
}

void ContactListener::contact(const JPH::Body& a, const JPH::Body& b,
                              JPH::ContactSettings& settings) {
    Body* first = Space::body_of(a);
    Body* second = Space::body_of(b);
    if (first == nullptr || second == nullptr || a.IsSensor() || b.IsSensor()) {
        return;
    }
    if (a.IsDynamic() || b.IsDynamic()) {
        const bool first_sees = (first->mask & second->layer) != 0;
        const bool second_sees = (second->mask & first->layer) != 0;
        if (first_sees && !second_sees) {
            settings.mInvMassScale2 = 0.0F;
            settings.mInvInertiaScale2 = 0.0F;
        } else if (second_sees && !first_sees) {
            settings.mInvMassScale1 = 0.0F;
            settings.mInvInertiaScale1 = 0.0F;
        }
    }
    const bool surface_a = !a.IsDynamic();
    const bool surface_b = !b.IsDynamic();
    if (surface_a != surface_b) {
        const auto moving = [](const Body& body) {
            return body.constant_linear_velocity != Vec3{} ||
                   body.constant_angular_velocity != Vec3{};
        };
        const bool has_a = surface_a && moving(*first);
        const bool has_b = surface_b && moving(*second);
        if (has_a != has_b) {
            const JPH::Vec3 linear_a = to_jolt(first->constant_linear_velocity);
            const JPH::Vec3 angular_a = to_jolt(first->constant_angular_velocity);
            const JPH::Vec3 linear_b = to_jolt(second->constant_linear_velocity);
            const JPH::Vec3 angular_b = to_jolt(second->constant_angular_velocity);
            const JPH::Vec3 offset_b =
                JPH::Vec3(b.GetCenterOfMassPosition() - a.GetCenterOfMassPosition());
            settings.mRelativeLinearSurfaceVelocity =
                (linear_b + offset_b.Cross(angular_b)) - linear_a;
            settings.mRelativeAngularSurfaceVelocity = angular_b - angular_a;
        }
    }
    space_->note_contact(*first, *second);
}

void Space::note_contact(const Body& a, const Body& b) {
    if (a.kind == Kind::Rigid || b.kind == Kind::Rigid) {
        scratch_slot().contacts.push_back({.a = a.entity, .b = b.entity});
    }
}

void set_up_jolt() {
    static std::once_flag once;
    std::call_once(once, [] {
        JPH::Allocate = jolt_allocate;
        JPH::Reallocate = jolt_reallocate;
        JPH::Free = jolt_free;
        JPH::AlignedAllocate = jolt_aligned_allocate;
        JPH::AlignedFree = jolt_aligned_free;
        JPH::Trace = jolt_trace;
        JPH::Factory::sInstance = new JPH::Factory(); // NOLINT(cppcoreguidelines-owning-memory)
        JPH::RegisterTypes();
    });
}

Space* find_space(world::World& world) {
    auto* handle = world.ecs().ctx().find<std::shared_ptr<Space>>();
    return handle != nullptr ? handle->get() : nullptr;
}

const Space* find_space(const world::World& world) {
    const auto* handle = world.ecs().ctx().find<std::shared_ptr<Space>>();
    return handle != nullptr ? handle->get() : nullptr;
}

Space::Space(const Settings& settings) : settings_(settings) {
    set_up_jolt();
}

Space::~Space() {
    detach_observers();
    for (auto& [entity, joint] : joints_) {
        remove_joint(joint);
    }
    for (auto& [entity, bone] : bone_joints_) {
        remove_joint(bone.joint);
    }
    joints_.clear();
    bone_joints_.clear();
    for (auto* bodies : {&soft_bodies_, &cloths_}) {
        for (auto& [entity, soft] : *bodies) {
            destroy(*soft);
        }
        bodies->clear();
    }
    bodies_.clear();
    system_.reset();
}

void Space::detach_observers() {
    connections_.clear();
    observed_ = nullptr;
    hierarchy_stamp_ = {};
    tracked_generated_.clear();
    tracked_terrains_.clear();
    initialized_ = false;
    structure_dirty_ = true;
    generated_dirty_ = true;
    soft_dirty_ = true;
    cloth_dirty_ = true;
    joints_dirty_ = true;
}

Space::HierarchyStamp Space::hierarchy_stamp(const entt::registry& registry) noexcept {
    HierarchyStamp out;
    const auto* transforms = registry.storage<Transform3D>();
    if (transforms == nullptr) {
        return out;
    }
    constexpr std::size_t kPage = entt::component_traits<Transform3D>::page_size;
    const std::size_t count = transforms->size();
    if (count == 0) {
        return out;
    }
    const auto* const* pages = transforms->raw();
    const entt::entity* entities = transforms->data();
    const std::size_t page_count = (count + kPage - 1) / kPage;
    for (std::size_t page_index = 0; page_index < page_count; ++page_index) {
        const std::size_t base = page_index * kPage;
        const std::size_t len = std::min(kPage, count - base);
        const Transform3D* page =
            pages[page_index]; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        for (std::size_t i = 0; i < len; ++i) {
            const auto& children =
                page[i].children; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
            if (children.empty()) {
                continue;
            }
            const entt::entity parent =
                entities[base + i]; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
            if (parent == entt::tombstone) {
                continue;
            }
            const std::uint64_t p = entt::to_integral(parent);
            out.links += children.size();
            for (std::size_t j = 0; j < children.size(); ++j) {
                const std::uint64_t c = entt::to_integral(children[j]);
                std::uint64_t x = (p * 0x9E3779B97F4A7C15ULL) ^
                                  ((static_cast<std::uint64_t>(j) + 1ULL) * 0xBF58476D1CE4E5B9ULL) ^
                                  (c + 0x517CC1B727220A95ULL);
                x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
                x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
                x ^= x >> 31U;
                out.hash += x;
            }
        }
    }
    return out;
}

void Space::observe(entt::registry& registry) {
    if (observed_ == &registry) {
        return;
    }
    connections_.clear();
    observed_ = &registry;
    const auto connect_all = [&]<typename T, auto Member>() {
        connections_.emplace_back(registry.on_construct<T>().template connect<Member>(*this));
        connections_.emplace_back(registry.on_update<T>().template connect<Member>(*this));
        connections_.emplace_back(registry.on_destroy<T>().template connect<Member>(*this));
    };
    connect_all.template operator()<RigidBody3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<CharacterMover3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<MovingBody3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<StaticBody3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<Zone3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<SimulatedBone3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<Collider3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<world::Model3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<world::FracturePiece3D, &Space::mark_structure_dirty>();
    connect_all.template operator()<world::SolidGroup3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::SolidBox3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::SolidSphere3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::SolidCylinder3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::SolidTorus3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::SolidExtrusion3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::SolidMesh3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::Spline3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::Surface3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::BoxGeometry, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::SphereGeometry, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::CylinderGeometry, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::CapsuleGeometry, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::PlaneGeometry, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::QuadGeometry, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::PrismGeometry, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::TorusGeometry, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::BlockMap3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::Foliage3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::Terrain3D, &Space::mark_generated_dirty>();
    connect_all.template operator()<world::SoftBody3D, &Space::mark_soft_dirty>();
    connect_all.template operator()<world::Cloth3D, &Space::mark_cloth_dirty>();
    connect_all.template operator()<world::PinJoint3D, &Space::mark_joints_dirty>();
    connect_all.template operator()<world::HingeJoint3D, &Space::mark_joints_dirty>();
    connect_all.template operator()<world::SlideJoint3D, &Space::mark_joints_dirty>();
    connect_all.template operator()<world::ConeJoint3D, &Space::mark_joints_dirty>();
    connect_all.template operator()<world::SixAxisJoint3D, &Space::mark_joints_dirty>();
    connect_all.template operator()<world::Ragdoll3D, &Space::mark_joints_dirty>();
    connections_.emplace_back(
        registry.on_construct<Transform3D>().connect<&Space::mark_transform_constructed>(*this));
    connections_.emplace_back(
        registry.on_destroy<Transform3D>().connect<&Space::mark_transform_destroyed>(*this));
}

void Space::reset() {
    for (auto& [entity, joint] : joints_) {
        remove_joint(joint);
    }
    for (auto& [entity, bone] : bone_joints_) {
        remove_joint(bone.joint);
    }
    joints_.clear();
    bone_joints_.clear();
    bone_links_.clear();
    exceptions_.clear();
    wheels_.clear();
    vehicles_.clear();
    hairs_.clear();
    for (auto* bodies : {&soft_bodies_, &cloths_}) {
        for (auto& [entity, soft] : *bodies) {
            destroy(*soft);
        }
        bodies->clear();
    }
    bodies_.clear();
    system_.reset();
    pool_jobs_ = nullptr;
    jobs_.reset();
    temp_.reset();
    jobs_pool_ = nullptr;
    jobs_threads_ = 0;
    scratch_.clear();
    debug_contacts_enabled_ = false;
    impulses_.clear();
    touching_.clear();
    removed_.clear();
    added_ = 0;
    hierarchy_stamp_ = {};
    tracked_generated_.clear();
    tracked_terrains_.clear();
    areas_.clear();
    area_touched_bodies_.clear();
    overlap_ids_scratch_.clear();
    damage_tick_cache_.clear();
    initialized_ = false;
    structure_dirty_ = true;
    generated_dirty_ = true;
    soft_dirty_ = true;
    cloth_dirty_ = true;
    joints_dirty_ = true;
}

namespace {

JPH::PhysicsSettings physics_settings(const Settings& settings) {
    JPH::PhysicsSettings physics;
    physics.mBaumgarte = settings.baumgarte_stabilization_factor;
    physics.mSpeculativeContactDistance = settings.speculative_contact_distance;
    physics.mPenetrationSlop = settings.penetration_slop;
    physics.mLinearCastThreshold = settings.continuous_cd_movement_threshold;
    physics.mLinearCastMaxPenetration = settings.continuous_cd_max_penetration;
    physics.mBodyPairCacheMaxDeltaPositionSq = settings.body_pair_contact_cache_distance_threshold *
                                               settings.body_pair_contact_cache_distance_threshold;
    physics.mBodyPairCacheCosMaxDeltaRotationDiv2 =
        slash::cos_sin(settings.body_pair_contact_cache_angle_threshold / 2.0F).x;
    physics.mNumVelocitySteps = static_cast<JPH::uint>(std::max(settings.velocity_steps, 2));
    physics.mNumPositionSteps = static_cast<JPH::uint>(std::max(settings.position_steps, 1));
    physics.mMinVelocityForRestitution = settings.bounce_velocity_threshold;
    physics.mTimeBeforeSleep = settings.sleep_time_threshold;
    physics.mPointVelocitySleepThreshold = settings.sleep_velocity_threshold;
    physics.mUseBodyPairContactCache = settings.body_pair_contact_cache_enabled;
    physics.mAllowSleeping = settings.allow_sleep;
    return physics;
}

JPH::Vec3 capped(JPH::Vec3 velocity, float max) {
    const float length_squared = velocity.LengthSq();
    return length_squared > max * max ? velocity * (max / std::sqrt(length_squared)) : velocity;
}

bool same_solver(const Settings& a, const Settings& b) {
    return a.velocity_steps == b.velocity_steps && a.position_steps == b.position_steps &&
           a.baumgarte_stabilization_factor == b.baumgarte_stabilization_factor &&
           a.speculative_contact_distance == b.speculative_contact_distance &&
           a.penetration_slop == b.penetration_slop &&
           a.continuous_cd_movement_threshold == b.continuous_cd_movement_threshold &&
           a.continuous_cd_max_penetration == b.continuous_cd_max_penetration &&
           a.body_pair_contact_cache_enabled == b.body_pair_contact_cache_enabled &&
           a.body_pair_contact_cache_distance_threshold ==
               b.body_pair_contact_cache_distance_threshold &&
           a.body_pair_contact_cache_angle_threshold == b.body_pair_contact_cache_angle_threshold &&
           a.bounce_velocity_threshold == b.bounce_velocity_threshold &&
           a.allow_sleep == b.allow_sleep &&
           a.sleep_velocity_threshold == b.sleep_velocity_threshold &&
           a.sleep_time_threshold == b.sleep_time_threshold;
}

bool same_bodies(const Settings& a, const Settings& b) {
    return a.max_bodies == b.max_bodies && a.max_body_pairs == b.max_body_pairs &&
           a.max_contact_constraints == b.max_contact_constraints &&
           a.temporary_memory_buffer_size == b.temporary_memory_buffer_size &&
           a.max_linear_velocity == b.max_linear_velocity &&
           a.max_angular_velocity == b.max_angular_velocity &&
           a.use_enhanced_internal_edge_removal == b.use_enhanced_internal_edge_removal &&
           a.soft_body_point_radius == b.soft_body_point_radius &&
           a.collision_margin_fraction == b.collision_margin_fraction &&
           a.active_edge_threshold == b.active_edge_threshold &&
           a.world_boundary_shape_size == b.world_boundary_shape_size;
}

}

void Space::set_settings(const Settings& settings) {
    const bool changed = settings != settings_;
    const bool gravity_changed = settings.gravity != settings_.gravity ||
                                 settings.gravity_vector != settings_.gravity_vector;
    const bool remake = !same_bodies(settings, settings_);
    const bool solver_changed = !remake && !same_solver(settings, settings_);
    settings_ = settings;
    if (changed) {
        structure_dirty_ = true;
    }
    if (system_ == nullptr) {
        return;
    }
    if (remake) {
        reset();
        return;
    }
    if (solver_changed) {
        system_->SetPhysicsSettings(physics_settings(settings_));
    }
    if (gravity_changed) {
        system_->SetGravity(to_jolt(settings_.gravity_vector * settings_.gravity));
        JPH::BodyInterface& interface = system_->GetBodyInterfaceNoLock();
        for (const auto* bodies : {&soft_bodies_, &cloths_}) {
            for (const auto& [entity, soft] : *bodies) {
                if (!soft->id.IsInvalid()) {
                    interface.ActivateBody(soft->id);
                }
            }
        }
        for (auto& [entity, body] : bodies_) {
            if ((body->kind == Kind::Rigid || body->kind == Kind::Bone) && !body->id.IsInvalid() &&
                !body->sleeping) {
                interface.ActivateBody(body->id);
            }
        }
    }
}

const Body* Space::body(entt::entity entity) const {
    const auto* found = bodies_.find(entity);
    return found != nullptr ? found->get() : nullptr;
}

Body* Space::body(entt::entity entity) {
    auto* found = bodies_.find(entity);
    return found != nullptr ? found->get() : nullptr;
}

int Space::job_concurrency() const noexcept {
    return jobs_ != nullptr ? jobs_->GetMaxConcurrency() : 0;
}

void Space::ensure_job_system(jobs::Pool& pool) {
    const int threads = pool.thread_count();
    if (jobs_ != nullptr && jobs_pool_ == &pool && jobs_threads_ == threads) {
        return;
    }
    pool_jobs_ = nullptr;
    jobs_.reset();
    jobs_pool_ = &pool;
    jobs_threads_ = threads;
    if (threads == 0) {
        jobs_ = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
    } else {
        auto pool_jobs = std::make_unique<PoolJobSystem>(pool);
        pool_jobs_ = pool_jobs.get();
        jobs_ = std::move(pool_jobs);
    }
}

void Space::create_system(jobs::Pool& pool) {
    const auto megabytes =
        static_cast<JPH::uint>(std::max(settings_.temporary_memory_buffer_size, 1));
    temp_ = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(megabytes * 1024U * 1024U);
    ensure_job_system(pool);
    system_ = std::make_unique<JPH::PhysicsSystem>();
    system_->Init(static_cast<JPH::uint>(std::max(settings_.max_bodies, 1)), 0,
                  static_cast<JPH::uint>(std::max(settings_.max_body_pairs, 8)),
                  static_cast<JPH::uint>(std::max(settings_.max_contact_constraints, 8)), layers_,
                  layers_, layers_);
    system_->SetPhysicsSettings(physics_settings(settings_));
    system_->SetGravity(to_jolt(settings_.gravity_vector * settings_.gravity));
    system_->SetContactListener(&listener_);
    system_->SetSoftBodyContactListener(&listener_);
    system_->SetCombineFriction(combine_friction);
    system_->SetCombineRestitution(combine_bounce);
}

void Space::destroy(Body& body) {
    if (system_ != nullptr && !body.id.IsInvalid()) {
        drop_joints(body.id);
        JPH::BodyInterface& interface = system_->GetBodyInterfaceNoLock();
        interface.RemoveBody(body.id);
        interface.DestroyBody(body.id);
    }
    body.id = JPH::BodyID();
}

void Space::remove_stale(world::World& world, const std::vector<entt::entity>& made) {
    const entt::registry& registry = world.ecs();
    std::unordered_set<entt::entity> made_set;
    if (!made.empty()) {
        made_set.reserve(made.size());
        made_set.insert(made.begin(), made.end());
    }
    bodies_.erase_if([&](entt::entity entity, const std::unique_ptr<Body>& body) {
        if (body->generated ? made_set.contains(entity)
                            : world.valid(entity) && kind_of(registry, entity) == body->kind) {
            return false;
        }
        removed_.insert(body->name);
        destroy(*body);
        return true;
    });
}

void Space::wake_in(const JPH::AABox& box) {
    system_->GetBodyInterfaceNoLock().ActivateBodiesInAABox(box, JPH::BroadPhaseLayerFilter(),
                                                            JPH::ObjectLayerFilter());
}

void Space::build_shape(const world::World& world, Body& body, const ShapeKey& key) {
    body.parts.clear();
    body.grid_part.reset();
    body.shape_key = key;
    JPH::StaticCompoundShapeSettings compound;
    JPH::RefConst<JPH::Shape> single;
    world::Affine3D single_transform;
    std::size_t built = 0;
    for (std::size_t i = 0; i < key.parts.size(); ++i) {
        const Part& part = key.parts[i];
        if (part.shape.disabled) {
            continue;
        }
        if (part.shape.shape == "world_boundary" && body.kind != Kind::Static) {
            warn_shape(world, part.entity, "a world boundary only works on a static body");
            continue;
        }
        const BuiltShape made = detail::build_shape(part.shape, settings_);
        if (!made.error.empty()) {
            warn_shape(world, part.entity, made.error);
            continue;
        }
        if (made.shape == nullptr) {
            continue;
        }
        const Unscaled local = unscale(part.local);
        const JPH::RefConst<JPH::Shape> shape = scaled(made.shape.GetPtr(), local.scale);
        body.parts.emplace_back(i, made.shape);
        compound.AddShape(to_jolt(local.transform.origin), rotation_of(local.transform),
                          shape.GetPtr());
        single = shape;
        single_transform = local.transform;
        ++built;
    }
    if (key.csg != nullptr && !key.csg->empty()) {
        world::Collider3D faces;
        faces.shape = "concave_polygon";
        faces.faces = *key.csg;
        const BuiltShape made = detail::build_shape(faces, settings_);
        if (!made.error.empty()) {
            warn_shape(world, body.entity, made.error);
        } else if (made.shape != nullptr) {
            compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), made.shape.GetPtr());
            single = made.shape;
            single_transform = {};
            ++built;
        }
    }
    if (key.grid != nullptr) {
        std::vector<std::pair<const world::Collider3D*, JPH::RefConst<JPH::Shape>>> shapes;
        for (std::size_t i = 0; i < key.grid->size(); ++i) {
            const scene3d::GridShape& part = (*key.grid)[i];
            JPH::RefConst<JPH::Shape> unscaled;
            const auto found = std::ranges::find_if(
                shapes, [&](const auto& each) { return *each.first == part.shape; });
            if (found != shapes.end()) {
                unscaled = found->second;
            } else {
                const BuiltShape made = detail::build_shape(part.shape, settings_);
                if (!made.error.empty()) {
                    warn_shape(world, body.entity, made.error);
                }
                unscaled = made.shape;
                shapes.emplace_back(&part.shape, unscaled);
            }
            if (unscaled == nullptr) {
                continue;
            }
            const Unscaled local = unscale(part.local);
            const JPH::RefConst<JPH::Shape> shape = scaled(unscaled.GetPtr(), local.scale);
            compound.AddShape(to_jolt(local.transform.origin), rotation_of(local.transform),
                              shape.GetPtr(), static_cast<std::uint32_t>(i));
            single = shape;
            single_transform = local.transform;
            body.grid_part = i;
            ++built;
        }
    }
    for (const ShapeKey::Model& model : key.models) {
        for (const world::Collider3D& part : *model.shapes) {
            const BuiltShape made = detail::build_shape(part, settings_);
            if (!made.error.empty()) {
                warn_shape(world, body.entity, made.error);
            }
            if (made.shape == nullptr) {
                continue;
            }
            const Unscaled local = unscale(model.local);
            const JPH::RefConst<JPH::Shape> shape = scaled(made.shape.GetPtr(), local.scale);
            compound.AddShape(to_jolt(local.transform.origin), rotation_of(local.transform),
                              shape.GetPtr());
            single = shape;
            single_transform = local.transform;
            ++built;
        }
    }
    if (key.terrain != nullptr) {
        const BuiltShape made = detail::build_terrain_shape(*key.terrain, key.terrain_scale,
                                                            key.terrain_centered, settings_);
        if (!made.error.empty()) {
            warn_shape(world, body.entity, made.error);
        } else if (made.shape != nullptr) {
            compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), made.shape.GetPtr());
            single = made.shape;
            single_transform = {};
            ++built;
        }
    }
    if (built != 1) {
        body.grid_part.reset();
    }
    JPH::RefConst<JPH::Shape> whole;
    if (built == 1) {
        whole = single;
        if (single_transform != world::Affine3D{}) {
            const JPH::ShapeSettings::ShapeResult result =
                JPH::RotatedTranslatedShapeSettings(to_jolt(single_transform.origin),
                                                    rotation_of(single_transform), single.GetPtr())
                    .Create();
            whole = result.HasError() ? single : result.Get();
        }
    } else if (built > 1) {
        const JPH::ShapeSettings::ShapeResult result = compound.Create();
        if (result.HasError()) {
            const JPH::String& error = result.GetError();
            warn_shape(world, body.entity, std::string(error.data(), error.size()));
            body.parts.clear();
        } else {
            whole = result.Get();
        }
    }
    if (whole == nullptr) {
        whole = new JPH::EmptyShape(); // NOLINT(cppcoreguidelines-owning-memory): ref counted
    } else {
        whole = scaled(whole.GetPtr(), key.scale);
        if (key.center_of_mass) {
            const JPH::ShapeSettings::ShapeResult result =
                JPH::OffsetCenterOfMassShapeSettings(
                    to_jolt(*key.center_of_mass) - whole->GetCenterOfMass(), whole.GetPtr())
                    .Create();
            if (!result.HasError()) {
                whole = result.Get();
            }
        }
    }
    body.shape = whole;
}

void Space::create_body(Body& body, const world::Affine3D& global, const world::World& world) {
    const entt::registry& registry = world.ecs();
    const Unscaled placed = unscale(global);
    const JPH::EMotionType motion = motion_of(body.kind, body.rigid_key);
    JPH::BodyCreationSettings settings(
        body.shape.GetPtr(), to_jolt_place(placed.transform.origin), rotation_of(placed.transform),
        motion, layers_.to_object_layer(broad_of(body.kind, motion), body.layer, body.mask));
    settings.mUserData = reinterpret_cast<std::uint64_t>(&body); // NOLINT
    settings.mFriction = body.friction;
    settings.mRestitution = body.bounce;
    settings.mLinearDamping = 0.0F;
    settings.mAngularDamping = 0.0F;
    settings.mGravityFactor = 0.0F;
    settings.mMaxLinearVelocity = settings_.max_linear_velocity;
    settings.mMaxAngularVelocity = settings_.max_angular_velocity;
    settings.mEnhancedInternalEdgeRemoval = settings_.use_enhanced_internal_edge_removal;
    bool awake = false;
    if (body.kind == Kind::Area) {
        settings.mIsSensor = true;
    } else if (body.kind != Kind::Static) {
        settings.mAllowDynamicOrKinematic = true;
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
        float mass = 1.0F;
        Vec3 inertia;
        if (body.kind == Kind::Rigid) {
            const auto& rigid = registry.get<RigidBody3D>(body.entity);
            mass = mass_of(body, rigid.mass);
            inertia = rigid.inertia;
            settings.mAllowedDOFs = body.rigid_key.dofs;
            settings.mMotionQuality = body.rigid_key.ccd ? JPH::EMotionQuality::LinearCast
                                                         : JPH::EMotionQuality::Discrete;
            settings.mAllowSleeping = body.rigid_key.can_sleep;
            settings.mUseManifoldReduction = !rigid.report_contacts;
            settings.mLinearVelocity =
                capped(to_jolt(rigid.linear_velocity), settings_.max_linear_velocity);
            settings.mAngularVelocity =
                capped(to_jolt(rigid.angular_velocity), settings_.max_angular_velocity);
            awake = motion == JPH::EMotionType::Dynamic && !rigid.sleeping;
        } else if (body.kind == Kind::Bone) {
            const auto& bone = registry.get<SimulatedBone3D>(body.entity);
            mass = mass_of(body, bone.mass);
            settings.mAllowSleeping = body.rigid_key.can_sleep;
            settings.mLinearVelocity =
                capped(to_jolt(bone.linear_velocity), settings_.max_linear_velocity);
            settings.mAngularVelocity =
                capped(to_jolt(bone.angular_velocity), settings_.max_angular_velocity);
            awake = motion == JPH::EMotionType::Dynamic;
        }
        settings.mMassPropertiesOverride = mass_properties(*body.shape, mass, inertia);
    }
    JPH::BodyInterface& interface = system_->GetBodyInterfaceNoLock();
    const JPH::Body* created = interface.CreateBody(settings);
    if (created == nullptr) {
        log::warn("3D physics body left out",
                  {{"entity", body.name}, {"problem", "too many 3D physics bodies"}});
        return;
    }
    body.id = created->GetID();
    interface.AddBody(body.id, awake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    ++added_;
}

void Space::sync_body(world::World& world, const world::Tree3D& tree, entt::entity entity,
                      Kind kind, const MadeShape* made_shape) {
    entt::registry& registry = world.ecs();
    const world::Affine3D global = tree.global(entity);
    Fields fields = made_shape != nullptr ? Fields{made_shape->layer,
                                                   made_shape->mask,
                                                   made_shape->friction,
                                                   made_shape->bounce,
                                                   {},
                                                   {},
                                                   {}}
                                          : fields_of(registry, entity, kind);
    float density = 0.0F;
    float strength = 0.0F;
    std::string surface;
    if (!fields.material.empty()) {
        if (const std::optional<world::PhysicsMaterial> material =
                this->material(world, std::string(fields.material))) {
            fields.friction = world::computed_friction(*material);
            fields.bounce = world::computed_bounce(*material);
            density = material->density;
            strength = material->strength;
            surface = material->surface;
        }
    }
    auto bone_mode = world::PhysicalBoneMode::Static;
    if (kind == Kind::Bone) {
        const auto link = bone_links_.find(entity);
        bone_mode = link != bone_links_.end() ? link->second.mode : world::PhysicalBoneMode::Static;
        if (bone_mode == world::PhysicalBoneMode::Off) {
            fields.layer = 0;
            fields.mask = 0;
        }
    }
    ShapeKey shape_key;
    if (made_shape != nullptr) {
        shape_key.scale = scale_of(registry, tree, entity);
        shape_key.csg = made_shape->faces;
        shape_key.grid = made_shape->grid;
        shape_key.terrain = made_shape->terrain;
        shape_key.terrain_scale = made_shape->terrain_scale;
        shape_key.terrain_centered = made_shape->terrain_centered;
        if (made_shape->model != nullptr) {
            shape_key.models.push_back({.shapes = made_shape->model, .local = {}});
        }
    } else {
        shape_key = shape_key_of(registry, tree, entity);
        add_model_shapes(world, tree, entity, shape_key);
    }
    JPH::BodyInterface& interface = system_->GetBodyInterfaceNoLock();
    const JPH::BodyLockInterfaceNoLock& locks = system_->GetBodyLockInterfaceNoLock();

    std::unique_ptr<Body>* found = bodies_.find(entity);
    if (found == nullptr) {
        auto made = std::make_unique<Body>();
        made->entity = entity;
        made->name = world.id_of(entity);
        made->kind = kind;
        made->generated = made_shape != nullptr;
        made->layer = fields.layer;
        made->mask = fields.mask;
        made->friction = fields.friction;
        made->bounce = fields.bounce;
        made->density = density;
        made->strength = strength;
        made->surface = surface;
        made->constant_linear_velocity = fields.constant_linear_velocity;
        made->constant_angular_velocity = fields.constant_angular_velocity;
        made->placed = global;
        made->bone_mode = bone_mode;
        if (kind == Kind::Rigid) {
            const auto& rigid = registry.get<RigidBody3D>(entity);
            made->rigid_key = rigid_key_of(rigid);
            made->linear_velocity = rigid.linear_velocity;
            made->angular_velocity = rigid.angular_velocity;
            made->sleeping = rigid.sleeping;
        } else if (kind == Kind::Bone) {
            const auto& bone = registry.get<SimulatedBone3D>(entity);
            made->rigid_key = bone_key_of(bone, bone_mode);
            made->linear_velocity = bone.linear_velocity;
            made->angular_velocity = bone.angular_velocity;
        }
        found = &bodies_.emplace(entity, std::move(made));
        build_shape(world, **found, shape_key);
        create_body(**found, global, world);
        return;
    }
    Body& body = **found;
    if (body.id.IsInvalid()) {
        return;
    }
    JPH::Body* jolt = locks.TryGetBody(body.id);
    if (jolt == nullptr) {
        return;
    }

    if (shape_key != body.shape_key) {
        const JPH::AABox before = jolt->GetWorldSpaceBounds();
        build_shape(world, body, shape_key);
        interface.SetShape(body.id, body.shape.GetPtr(), false, JPH::EActivation::DontActivate);
        if (jolt->IsDynamic()) {
            interface.ActivateBody(body.id);
        } else if (kind != Kind::Area) {
            JPH::AABox box = before;
            box.Encapsulate(jolt->GetWorldSpaceBounds());
            wake_in(box);
        }
        body.rigid_key.mass = -1.0F;
    }

    if (fields.layer != body.layer || fields.mask != body.mask) {
        body.layer = fields.layer;
        body.mask = fields.mask;
        interface.SetObjectLayer(
            body.id,
            layers_.to_object_layer(broad_of(kind, jolt->GetMotionType()), body.layer, body.mask));
    }
    if (fields.friction != body.friction) {
        body.friction = fields.friction;
        interface.SetFriction(body.id, body.friction);
    }
    if (fields.bounce != body.bounce) {
        body.bounce = fields.bounce;
        interface.SetRestitution(body.id, body.bounce);
    }
    body.density = density;
    body.strength = strength;
    body.surface = std::move(surface);
    body.constant_linear_velocity = fields.constant_linear_velocity;
    body.constant_angular_velocity = fields.constant_angular_velocity;

    const auto update_motion = [&](const RigidKey& key, Vec3 linear_velocity, Vec3 angular_velocity,
                                   bool asleep) {
        if (key != body.rigid_key) {
            const JPH::EMotionType motion = body.anchored && key.motion == JPH::EMotionType::Dynamic
                                                ? JPH::EMotionType::Kinematic
                                                : key.motion;
            if (motion != jolt->GetMotionType()) {
                interface.SetMotionType(body.id, motion, JPH::EActivation::DontActivate);
                interface.SetObjectLayer(body.id, layers_.to_object_layer(broad_of(kind, motion),
                                                                          body.layer, body.mask));
            }
            jolt->GetMotionPropertiesUnchecked()->SetMassProperties(
                key.dofs, mass_properties(*body.shape, key.mass, key.inertia));
            interface.SetMotionQuality(body.id, key.ccd ? JPH::EMotionQuality::LinearCast
                                                        : JPH::EMotionQuality::Discrete);
            jolt->SetAllowSleeping(key.can_sleep);
            if (key.motion == JPH::EMotionType::Dynamic && !asleep) {
                interface.ActivateBody(body.id);
            }
            body.rigid_key = key;
        }
        const bool dynamic = jolt->IsDynamic();
        if (linear_velocity != body.linear_velocity) {
            if (dynamic) {
                interface.SetLinearVelocity(body.id, to_jolt(linear_velocity));
            }
            body.linear_velocity = linear_velocity;
        }
        if (angular_velocity != body.angular_velocity) {
            if (dynamic) {
                interface.SetAngularVelocity(body.id, to_jolt(angular_velocity));
            }
            body.angular_velocity = angular_velocity;
        }
    };
    if (kind == Kind::Rigid) {
        const auto& rigid = registry.get<RigidBody3D>(entity);
        RigidKey key = rigid_key_of(rigid);
        key.mass = mass_of(body, key.mass);
        update_motion(key, rigid.linear_velocity, rigid.angular_velocity, rigid.sleeping);
        if (jolt->GetUseManifoldReduction() == rigid.report_contacts) {
            jolt->SetUseManifoldReduction(!rigid.report_contacts);
        }
        const bool dynamic = jolt->IsDynamic();
        if (rigid.sleeping != body.sleeping) {
            if (dynamic && rigid.sleeping) {
                interface.DeactivateBody(body.id);
            } else if (dynamic) {
                interface.ActivateBody(body.id);
            }
            body.sleeping = rigid.sleeping;
        }
    } else if (kind == Kind::Bone) {
        const auto& bone = registry.get<SimulatedBone3D>(entity);
        body.bone_mode = bone_mode;
        RigidKey key = bone_key_of(bone, bone_mode);
        key.mass = mass_of(body, key.mass);
        update_motion(key, bone.linear_velocity, bone.angular_velocity, false);
        if (bone_mode != world::PhysicalBoneMode::Follow) {
            body.target.reset();
        }
    }

    if (global == body.placed) {
        return;
    }
    const Unscaled placed = unscale(global);
    body.placed = global;
    if ((kind == Kind::Animatable && registry.get<MovingBody3D>(entity).sync_to_physics) ||
        (kind == Kind::Bone && bone_mode == world::PhysicalBoneMode::Follow)) {
        body.target = placed.transform;
        return;
    }
    const JPH::AABox before = jolt->GetWorldSpaceBounds();
    const bool dynamic = jolt->IsDynamic();
    interface.SetPositionAndRotation(
        body.id, to_jolt_place(placed.transform.origin), rotation_of(placed.transform),
        dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    body.target.reset();
    if (!dynamic && kind != Kind::Area) {
        JPH::AABox box = before;
        box.Encapsulate(jolt->GetWorldSpaceBounds());
        wake_in(box);
    }
}

void Space::refresh_body_tracking(const world::World& world, const world::Tree3D& tree,
                                  Body& body) {
    const entt::registry& registry = world.ecs();
    const auto* own = registry.try_get<Transform3D>(body.entity);
    body.has_transform = own != nullptr;
    body.cached_transform = own != nullptr ? snapshot(*own) : CachedTransform{};
    body.watches.clear();
    const entt::entity first_parent = tree.transform_parent(body.entity);
    body.has_parent = first_parent != entt::null;
    for (entt::entity up = first_parent, steps = entt::entity{0};
         up != entt::null && entt::to_integral(steps) < 4096;
         up = tree.transform_parent(up), steps = entt::entity{entt::to_integral(steps) + 1}) {
        const auto* transform = registry.try_get<Transform3D>(up);
        body.watches.push_back(
            {.entity = up,
             .has_transform = transform != nullptr,
             .affects_shape = false,
             .cached = transform != nullptr ? snapshot(*transform) : CachedTransform{}});
    }
    body.tracked_models.clear();
    const auto* model_pool = registry.storage<world::Model3D>();
    if (model_pool != nullptr && model_pool->contains(body.entity)) {
        body.tracked_models.emplace_back(body.entity, model_pool->get(body.entity).mesh);
    }
    if (!body.generated) {
        for (const Part& part : body.shape_key.parts) {
            if (part.entity == body.entity) {
                continue;
            }
            const auto* transform = registry.try_get<Transform3D>(part.entity);
            body.watches.push_back(
                {.entity = part.entity,
                 .has_transform = transform != nullptr,
                 .affects_shape = true,
                 .cached = transform != nullptr ? snapshot(*transform) : CachedTransform{}});
        }
        if (own != nullptr && model_pool != nullptr && !model_pool->empty()) {
            for (const entt::entity child : own->children) {
                if (!registry.valid(child) || tree.transform_parent(child) != body.entity ||
                    kind_of(registry, child).has_value() || !model_pool->contains(child)) {
                    continue;
                }
                body.tracked_models.emplace_back(child, model_pool->get(child).mesh);
                const auto* transform = registry.try_get<Transform3D>(child);
                body.watches.push_back(
                    {.entity = child,
                     .has_transform = transform != nullptr,
                     .affects_shape = true,
                     .cached = transform != nullptr ? snapshot(*transform) : CachedTransform{}});
            }
        }
    }
}

void Space::refresh_generated_tracking(const world::World& world, const world::Tree3D& tree,
                                       const std::vector<entt::entity>& made,
                                       const std::vector<entt::entity>& terrains) {
    tracked_generated_.clear();
    tracked_terrains_.clear();
    const entt::registry& registry = world.ecs();
    std::unordered_set<entt::entity> seen;
    const auto add_chain = [&](entt::entity entity) {
        for (entt::entity current = entity, steps = entt::entity{0};
             current != entt::null && entt::to_integral(steps) < 4096;
             current = tree.transform_parent(current),
                          steps = entt::entity{entt::to_integral(steps) + 1}) {
            if (!seen.insert(current).second) {
                break;
            }
            const auto* transform = registry.try_get<Transform3D>(current);
            tracked_generated_.push_back(
                {.entity = current,
                 .has_transform = transform != nullptr,
                 .affects_shape = true,
                 .cached = transform != nullptr ? snapshot(*transform) : CachedTransform{}});
        }
    };
    for (const entt::entity entity : made) {
        add_chain(entity);
    }
    for (const entt::entity entity : terrains) {
        if (const Body* found = body(entity); found != nullptr && found->shape_key.terrain) {
            tracked_terrains_.emplace_back(entity, found->shape_key.terrain);
        }
    }
    if (has_csg_components(registry)) {
        const auto track_view = [&]<typename T>() {
            for (const entt::entity entity : registry.view<const T>()) {
                add_chain(entity);
            }
        };
        track_view.template operator()<world::SolidGroup3D>();
        track_view.template operator()<world::SolidBox3D>();
        track_view.template operator()<world::SolidSphere3D>();
        track_view.template operator()<world::SolidCylinder3D>();
        track_view.template operator()<world::SolidTorus3D>();
        track_view.template operator()<world::SolidExtrusion3D>();
        track_view.template operator()<world::SolidMesh3D>();
    }
}

void Space::apply_body_transform(Body& body, const world::Affine3D& global,
                                 const entt::registry& registry) {
    if (global == body.placed || body.id.IsInvalid() || system_ == nullptr) {
        return;
    }
    JPH::Body* jolt = system_->GetBodyLockInterfaceNoLock().TryGetBody(body.id);
    if (jolt == nullptr) {
        return;
    }
    const Unscaled placed = unscale(global);
    body.placed = global;
    if ((body.kind == Kind::Animatable &&
         registry.get<MovingBody3D>(body.entity).sync_to_physics) ||
        (body.kind == Kind::Bone && body.bone_mode == world::PhysicalBoneMode::Follow)) {
        body.target = placed.transform;
        return;
    }
    JPH::BodyInterface& interface = system_->GetBodyInterfaceNoLock();
    const JPH::AABox before = jolt->GetWorldSpaceBounds();
    const bool dynamic = jolt->IsDynamic();
    interface.SetPositionAndRotation(
        body.id, to_jolt_place(placed.transform.origin), rotation_of(placed.transform),
        dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    body.target.reset();
    ++sync_stats_.transform_updates;
    if (!dynamic && body.kind != Kind::Area) {
        JPH::AABox box = before;
        box.Encapsulate(jolt->GetWorldSpaceBounds());
        wake_in(box);
    }
}

bool Space::try_query_fast_path(world::World& world) {
    if (!initialized_ || structure_dirty_ || generated_dirty_ || soft_dirty_ || cloth_dirty_ ||
        joints_dirty_) {
        return false;
    }
    const entt::registry& registry = world.ecs();
    if (hierarchy_stamp(registry) != hierarchy_stamp_) {
        structure_dirty_ = true;
        return false;
    }
    const auto* transforms = registry.storage<Transform3D>();
    for (const TransformWatch& watch : tracked_generated_) {
        if (!world.valid(watch.entity)) {
            generated_dirty_ = true;
            return false;
        }
        const bool present = transforms != nullptr && transforms->contains(watch.entity);
        if (present != watch.has_transform ||
            (present && !same_transform_snapshot(transforms->get(watch.entity), watch.cached))) {
            generated_dirty_ = true;
            return false;
        }
    }
    if (!tracked_terrains_.empty()) {
        const auto* terrain_pool = registry.storage<world::Terrain3D>();
        for (const auto& [entity, cached_data] : tracked_terrains_) {
            if (!world.valid(entity) || terrain_pool == nullptr ||
                !terrain_pool->contains(entity) ||
                scene3d::terrain_data(world, entity) != cached_data) {
                generated_dirty_ = true;
                return false;
            }
        }
    }
    const auto* colliders = registry.storage<Collider3D>();
    const auto* models = registry.storage<world::Model3D>();
    const auto* rigids = registry.storage<RigidBody3D>();
    const auto* characters = registry.storage<CharacterMover3D>();
    const auto* movings = registry.storage<MovingBody3D>();
    const auto* statics = registry.storage<StaticBody3D>();
    const auto* zones = registry.storage<Zone3D>();
    const auto check_layer_mask = [&](entt::entity entity, Kind kind, std::uint32_t layer,
                                      std::uint32_t mask) noexcept {
        switch (kind) {
        case Kind::Rigid:
            return rigids != nullptr && rigids->contains(entity) &&
                   rigids->get(entity).collision_layer == layer &&
                   rigids->get(entity).collision_mask == mask;
        case Kind::Character:
            return characters != nullptr && characters->contains(entity) &&
                   characters->get(entity).collision_layer == layer &&
                   characters->get(entity).collision_mask == mask;
        case Kind::Animatable:
            return movings != nullptr && movings->contains(entity) &&
                   movings->get(entity).collision_layer == layer &&
                   movings->get(entity).collision_mask == mask;
        case Kind::Static:
            return statics != nullptr && statics->contains(entity) &&
                   statics->get(entity).collision_layer == layer &&
                   statics->get(entity).collision_mask == mask;
        case Kind::Area:
            return zones != nullptr && zones->contains(entity) &&
                   zones->get(entity).collision_layer == layer &&
                   zones->get(entity).collision_mask == mask;
        case Kind::Bone:
            return true;
        }
        return false;
    };
    root_dirty_scratch_.clear();
    tree_dirty_scratch_.clear();
    for (auto& [entity, body_ptr] : bodies_) {
        Body& body = *body_ptr;
        const bool has_t = transforms != nullptr && transforms->contains(entity);
        if (has_t != body.has_transform) {
            structure_dirty_ = true;
            return false;
        }
        bool own_moved = false;
        if (has_t) {
            const Transform3D& transform = transforms->get(entity);
            const CachedTransform& cached = body.cached_transform;
            if (!same_transform_snapshot(transform, cached)) {
                if (transform.scale != cached.scale || transform.visible != cached.visible ||
                    transform.top_level != cached.top_level ||
                    transform.children.size() != cached.child_count) {
                    structure_dirty_ = true;
                    return false;
                }
                own_moved = true;
            }
        }
        bool watch_moved = false;
        if (!body.watches.empty()) {
            for (const TransformWatch& watch : body.watches) {
                if (!world.valid(watch.entity)) {
                    structure_dirty_ = true;
                    return false;
                }
                const bool present = transforms != nullptr && transforms->contains(watch.entity);
                if (present != watch.has_transform) {
                    structure_dirty_ = true;
                    return false;
                }
                if (present) {
                    const Transform3D& watched = transforms->get(watch.entity);
                    const CachedTransform& cached = watch.cached;
                    if (!same_transform_snapshot(watched, cached)) {
                        if (watch.affects_shape || watched.scale != cached.scale ||
                            watched.visible != cached.visible ||
                            watched.top_level != cached.top_level ||
                            watched.children.size() != cached.child_count) {
                            structure_dirty_ = true;
                            return false;
                        }
                        watch_moved = true;
                    }
                }
            }
        }
        if (!body.tracked_models.empty()) {
            for (const auto& [model_entity, mesh] : body.tracked_models) {
                if (models == nullptr || !models->contains(model_entity) ||
                    models->get(model_entity).mesh != mesh) {
                    structure_dirty_ = true;
                    return false;
                }
            }
        }
        if (!body.generated) {
            if (!body.shape_key.parts.empty()) {
                for (const Part& part : body.shape_key.parts) {
                    if (colliders == nullptr || !colliders->contains(part.entity) ||
                        colliders->get(part.entity) != part.shape) {
                        structure_dirty_ = true;
                        return false;
                    }
                }
            }
            if (!check_layer_mask(entity, body.kind, body.layer, body.mask)) {
                structure_dirty_ = true;
                return false;
            }
        }
        if (own_moved || watch_moved) {
            if (body.has_parent || watch_moved) {
                tree_dirty_scratch_.push_back(&body);
            } else {
                root_dirty_scratch_.push_back(&body);
            }
        }
    }
    for (Body* body : root_dirty_scratch_) {
        const auto& transform = transforms->get(body->entity);
        body->cached_transform = snapshot(transform);
        apply_body_transform(*body, world::affine(transform), registry);
    }
    if (!tree_dirty_scratch_.empty()) {
        const world::Tree3D tree(world);
        for (Body* body : tree_dirty_scratch_) {
            apply_body_transform(*body, tree.global(body->entity), registry);
            refresh_body_tracking(world, tree, *body);
        }
    }
    ++sync_stats_.query_fast_paths;
    return true;
}

void Space::sync(world::World& world) {
    observe(world.ecs());
    if (try_query_fast_path(world)) {
        return;
    }
    const world::Tree3D tree(world);
    sync(world, tree);
}

void Space::sync(world::World& world, const world::Tree3D& tree) {
    observe(world.ecs());
    ++sync_stats_.full_syncs;
    entt::registry& registry = world.ecs();
    std::vector<scene3d::CsgBody> csg;
    if (has_csg_components(registry)) {
        csg = scene3d::csg_bodies(world, tree);
        std::erase_if(csg, [&](const scene3d::CsgBody& body) {
            return kind_of(registry, body.entity).has_value();
        });
    }
    std::vector<scene3d::GridBody> grids;
    if (!registry.view<const world::BlockMap3D>().empty()) {
        grids = scene3d::grid_bodies(world);
        std::erase_if(grids, [&](const scene3d::GridBody& body) {
            return kind_of(registry, body.entity).has_value() ||
                   std::ranges::any_of(csg, [&](const scene3d::CsgBody& root) {
                       return root.entity == body.entity;
                   });
        });
    }
    for (scene3d::GridBody& body : scene3d::foliage_bodies(world)) {
        if (!kind_of(registry, body.entity).has_value() &&
            std::ranges::none_of(
                grids, [&](const scene3d::GridBody& grid) { return grid.entity == body.entity; })) {
            grids.push_back(std::move(body));
        }
    }
    std::vector<scene3d::TerrainBody> terrains;
    if (!registry.view<const world::Terrain3D>().empty()) {
        terrains = scene3d::terrain_bodies(world);
        std::erase_if(terrains, [&](const scene3d::TerrainBody& body) {
            return kind_of(registry, body.entity).has_value() ||
                   std::ranges::any_of(
                       csg,
                       [&](const scene3d::CsgBody& root) { return root.entity == body.entity; }) ||
                   std::ranges::any_of(grids, [&](const scene3d::GridBody& grid) {
                       return grid.entity == body.entity;
                   });
        });
    }
    std::vector<scene3d::ModelBody> models;
    if (!registry.view<const world::Model3D>().empty()) {
        models = scene3d::model_bodies(world);
        std::erase_if(models, [&](const scene3d::ModelBody& body) {
            const entt::entity parent = tree.transform_parent(body.entity);
            const auto same = [&](const auto& made) { return made.entity == body.entity; };
            return kind_of(registry, body.entity).has_value() ||
                   (parent != entt::null && kind_of(registry, parent).has_value()) ||
                   std::ranges::any_of(csg, same) || std::ranges::any_of(grids, same) ||
                   std::ranges::any_of(terrains, same);
        });
    }
    if (system_ == nullptr) {
        if (csg.empty() && grids.empty() && terrains.empty() && models.empty() &&
            !has_any<RigidBody3D, CharacterMover3D, MovingBody3D, StaticBody3D, Zone3D,
                     SimulatedBone3D, world::SoftBody3D, world::Cloth3D>(registry)) {
            tracked_generated_.clear();
            tracked_terrains_.clear();
            areas_.clear();
            area_touched_bodies_.clear();
            hierarchy_stamp_ = hierarchy_stamp(registry);
            initialized_ = true;
            structure_dirty_ = false;
            generated_dirty_ = false;
            soft_dirty_ = false;
            cloth_dirty_ = false;
            joints_dirty_ = false;
            return;
        }
        create_system(world.pool());
    }
    bone_links_.clear();
    if (!registry.view<SimulatedBone3D>().empty()) {
        for (auto& [entity, link] : world::physical_bone_links(world)) {
            bone_links_.insert_or_assign(entity, std::move(link));
        }
    }
    std::vector<entt::entity> made;
    std::vector<entt::entity> terrain_entities;
    made.reserve(csg.size() + grids.size() + terrains.size() + models.size());
    terrain_entities.reserve(terrains.size());
    for (const scene3d::CsgBody& body : csg) {
        made.push_back(body.entity);
    }
    for (const scene3d::GridBody& body : grids) {
        made.push_back(body.entity);
    }
    for (const scene3d::TerrainBody& body : terrains) {
        made.push_back(body.entity);
        terrain_entities.push_back(body.entity);
    }
    for (const scene3d::ModelBody& body : models) {
        made.push_back(body.entity);
    }
    remove_stale(world, made);
    const auto each = [&]<typename Component>(Kind kind) {
        for (const entt::entity entity : registry.view<Component>()) {
            if (kind_of(registry, entity) == kind) {
                sync_body(world, tree, entity, kind);
            }
        }
    };
    each.template operator()<RigidBody3D>(Kind::Rigid);
    each.template operator()<CharacterMover3D>(Kind::Character);
    each.template operator()<MovingBody3D>(Kind::Animatable);
    each.template operator()<StaticBody3D>(Kind::Static);
    each.template operator()<Zone3D>(Kind::Area);
    each.template operator()<SimulatedBone3D>(Kind::Bone);
    for (scene3d::CsgBody& body : csg) {
        const MadeShape shape{.layer = body.layer,
                              .mask = body.mask,
                              .friction = 1.0F,
                              .bounce = 0.0F,
                              .faces = std::move(body.faces),
                              .grid = nullptr,
                              .terrain = nullptr,
                              .terrain_scale = {1.0F, 1.0F, 1.0F},
                              .terrain_centered = false,
                              .model = nullptr};
        sync_body(world, tree, body.entity, Kind::Static, &shape);
    }
    for (scene3d::GridBody& body : grids) {
        const MadeShape shape{.layer = body.layer,
                              .mask = body.mask,
                              .friction = body.friction,
                              .bounce = body.bounce,
                              .faces = nullptr,
                              .grid = std::move(body.shapes),
                              .terrain = nullptr,
                              .terrain_scale = {1.0F, 1.0F, 1.0F},
                              .terrain_centered = false,
                              .model = nullptr};
        sync_body(world, tree, body.entity, Kind::Static, &shape);
    }
    for (scene3d::TerrainBody& body : terrains) {
        const MadeShape shape{.layer = body.layer,
                              .mask = body.mask,
                              .friction = body.friction,
                              .bounce = body.bounce,
                              .faces = nullptr,
                              .grid = nullptr,
                              .terrain = std::move(body.data),
                              .terrain_scale = body.map_scale,
                              .terrain_centered = body.centered,
                              .model = nullptr};
        sync_body(world, tree, body.entity, Kind::Static, &shape);
    }
    for (scene3d::ModelBody& body : models) {
        const MadeShape shape{.layer = 1,
                              .mask = 1,
                              .friction = 1.0F,
                              .bounce = 0.0F,
                              .faces = nullptr,
                              .grid = nullptr,
                              .terrain = nullptr,
                              .terrain_scale = {1.0F, 1.0F, 1.0F},
                              .terrain_centered = false,
                              .model = std::move(body.shapes)};
        sync_body(world, tree, body.entity, Kind::Static, &shape);
    }
    sync_soft_bodies(world, tree);
    sync_cloths(world, tree);
    sync_joints(world, tree);
    areas_.clear();
    for (auto& [entity, body] : bodies_) {
        if (body->kind == Kind::Area) {
            areas_.push_back(entity);
        }
        refresh_body_tracking(world, tree, *body);
    }
    refresh_generated_tracking(world, tree, made, terrain_entities);
    hierarchy_stamp_ = hierarchy_stamp(registry);
    initialized_ = true;
    structure_dirty_ = false;
    generated_dirty_ = false;
    soft_dirty_ = false;
    cloth_dirty_ = false;
    joints_dirty_ = false;
    if (added_ >= kOptimizeAfter) {
        system_->OptimizeBroadPhase();
        added_ = 0;
    }
}

std::vector<const Body*> Space::override_areas(const world::World& world, const Body& body) const {
    if (body.overlapping_areas.empty()) {
        return {};
    }
    const entt::registry& registry = world.ecs();
    std::vector<const Body*> areas;
    areas.reserve(body.overlapping_areas.size());
    for (const entt::entity entity : body.overlapping_areas) {
        const Body* area = this->body(entity);
        if (area == nullptr || area->kind != Kind::Area) {
            continue;
        }
        const auto* component = registry.try_get<Zone3D>(entity);
        if (component != nullptr && overrides_space(*component)) {
            areas.push_back(area);
        }
    }
    std::ranges::stable_sort(areas, std::greater<>(), [&](const Body* area) {
        return registry.get<Zone3D>(area->entity).priority;
    });
    return areas;
}

AreaForces Space::forces(const world::World& world, const Body& body, Vec3 position) const {
    AreaForces out;
    bool gravity_done = false;
    bool linear_done = false;
    bool angular_done = false;
    if (!body.overlapping_areas.empty()) {
        const std::vector<const Body*> areas = override_areas(world, body);
        for (const Body* area : areas) {
            const auto& component = world.ecs().get<Zone3D>(area->entity);
            out.areas.push_back(area->entity);
            if (!gravity_done) {
                gravity_done = integrate(out.gravity, component.gravity_mode, [&] {
                    if (!component.gravity_point) {
                        return component.gravity_direction * component.gravity;
                    }
                    const Vec3 point = area->placed.apply(component.gravity_point_center);
                    const Vec3 to_point = point - position;
                    const float distance_squared = std::max(dot(to_point, to_point), kEpsilon);
                    const Vec3 direction = to_point * (1.0F / std::sqrt(distance_squared));
                    if (component.gravity_point_unit_distance == 0.0F) {
                        return direction * component.gravity;
                    }
                    const float unit_squared = component.gravity_point_unit_distance *
                                               component.gravity_point_unit_distance;
                    return direction * (component.gravity * unit_squared / distance_squared);
                });
            }
            if (!linear_done) {
                linear_done = integrate(out.linear_damp, component.linear_damp_mode,
                                        [&] { return component.linear_damp; });
            }
            if (!angular_done) {
                angular_done = integrate(out.angular_damp, component.angular_damp_mode,
                                         [&] { return component.angular_damp; });
            }
        }
    }
    if (!gravity_done) {
        out.gravity = out.gravity + (settings_.gravity_vector * settings_.gravity);
    }
    if (!linear_done) {
        out.linear_damp += settings_.linear_damp;
    }
    if (!angular_done) {
        out.angular_damp += settings_.angular_damp;
    }
    return out;
}

void Space::pre_step(const world::World& world, float seconds) {
    const entt::registry& registry = world.ecs();
    JPH::BodyInterface& interface = system_->GetBodyInterfaceNoLock();
    const JPH::BodyLockInterfaceNoLock& locks = system_->GetBodyLockInterfaceNoLock();
    pre_step_joints(seconds);

    for (const Impulse& impulse : impulses_) {
        const Body* target = body(impulse.entity);
        const JPH::Body* jolt =
            target != nullptr && (target->kind == Kind::Rigid || target->kind == Kind::Bone) &&
                    !target->id.IsInvalid()
                ? locks.TryGetBody(target->id)
                : nullptr;
        if (jolt == nullptr || !jolt->IsDynamic()) {
            continue;
        }
        if (impulse.impulse != Vec3{}) {
            interface.AddImpulse(target->id, to_jolt(impulse.impulse),
                                 jolt->GetPosition() + to_jolt(impulse.offset));
        }
        if (impulse.torque != Vec3{}) {
            interface.AddAngularImpulse(target->id, to_jolt(impulse.torque));
        }
    }
    impulses_.clear();

    for (auto& [entity, body] : bodies_) {
        if (body->id.IsInvalid() || body->kind == Kind::Area || body->kind == Kind::Static) {
            continue;
        }
        JPH::Body* jolt = locks.TryGetBody(body->id);
        if (jolt == nullptr) {
            continue;
        }
        if (jolt->IsKinematic()) {
            if (jolt->IsActive()) {
                jolt->SetLinearVelocity(JPH::Vec3::sZero());
                jolt->SetAngularVelocity(JPH::Vec3::sZero());
            }
            if (body->kind == Kind::Rigid) {
                body->contacts.clear();
            }
            if (const std::optional<world::Affine3D>& target = body->target; target.has_value()) {
                const JPH::RVec3 position = to_jolt_place(target->origin);
                const JPH::Quat rotation = rotation_of(*target);
                if (position != jolt->GetPosition() || rotation != jolt->GetRotation()) {
                    interface.MoveKinematic(body->id, position, rotation, seconds);
                }
            }
            continue;
        }
        const std::optional<OwnForces> own = own_forces(registry, entity, body->kind);
        if (!own) {
            continue;
        }
        if (!jolt->IsDynamic()) {
            body->contacts.clear();
            continue;
        }
        if (!jolt->IsActive()) {
            if (own->constant_force == Vec3{} && own->constant_torque == Vec3{}) {
                continue;
            }
            interface.ActivateBody(body->id);
        }
        body->contacts.clear();
        const AreaForces forces = this->forces(world, *body, from_jolt_place(jolt->GetPosition()));
        body->gravity = forces.gravity * own->gravity_scale;
        body->total_linear_damp =
            with_own(forces.linear_damp, own->linear_damp_mode, own->linear_damp);
        body->total_angular_damp =
            with_own(forces.angular_damp, own->angular_damp_mode, own->angular_damp);
        JPH::MotionProperties& motion = *jolt->GetMotionProperties();
        JPH::Vec3 linear = motion.GetLinearVelocity();
        JPH::Vec3 angular = motion.GetAngularVelocity();
        linear *= std::max(1.0F - (body->total_linear_damp * seconds), 0.0F);
        angular *= std::max(1.0F - (body->total_angular_damp * seconds), 0.0F);
        linear += to_jolt(body->gravity) * seconds;
        motion.SetLinearVelocityClamped(linear);
        motion.SetAngularVelocityClamped(angular);
        jolt->AddForce(to_jolt(own->constant_force));
        jolt->AddTorque(to_jolt(own->constant_torque));
    }
}

void Space::read_back(world::World& world, const world::Tree3D& tree) {
    entt::registry& registry = world.ecs();
    const JPH::BodyLockInterfaceNoLock& locks = system_->GetBodyLockInterfaceNoLock();
    std::vector<Body*> moved;
    for (auto& [entity, body] : bodies_) {
        if ((body->kind != Kind::Rigid && body->kind != Kind::Bone) || body->id.IsInvalid() ||
            !world.valid(entity)) {
            continue;
        }
        const JPH::Body* jolt = locks.TryGetBody(body->id);
        if (jolt == nullptr || !jolt->IsDynamic() || (!jolt->IsActive() && body->sleeping)) {
            continue;
        }
        moved.push_back(body.get());
    }
    const auto depth = [&](const Body* body) {
        std::size_t count = 0;
        for (entt::entity up = tree.transform_parent(body->entity);
             up != entt::null && count < 4096; up = tree.transform_parent(up)) {
            ++count;
        }
        return count;
    };
    std::ranges::stable_sort(moved, {}, depth);
    {
        const SuppressTransformDirty guard(suppress_transform_dirty_);
        for (Body* body : moved) {
            const JPH::Body& jolt = *locks.TryGetBody(body->id);
            const world::Affine3D global = affine_of(jolt.GetPosition(), jolt.GetRotation());
            auto& transform = registry.get_or_emplace<Transform3D>(body->entity);
            const entt::entity parent = tree.transform_parent(body->entity);
            if (parent == entt::null) {
                transform.position = global.origin;
                transform.rotation = world::euler(global);
            } else {
                const Vec3 scale = body->shape_key.scale;
                world::Affine3D scaled_global = global;
                scaled_global.x = global.x * scale.x;
                scaled_global.y = global.y * scale.y;
                scaled_global.z = global.z * scale.z;
                const world::Affine3D local = tree.global(parent).inverse() * scaled_global;
                transform.position = local.origin;
                transform.rotation = world::euler(unscale(local).transform);
            }
            body->linear_velocity = from_jolt(jolt.GetLinearVelocity());
            body->angular_velocity = from_jolt(jolt.GetAngularVelocity());
            body->sleeping = !jolt.IsActive();
            if (body->kind == Kind::Rigid) {
                auto& rigid = registry.get<RigidBody3D>(body->entity);
                rigid.linear_velocity = body->linear_velocity;
                rigid.angular_velocity = body->angular_velocity;
                rigid.sleeping = body->sleeping;
            } else {
                auto& bone = registry.get<SimulatedBone3D>(body->entity);
                bone.linear_velocity = body->linear_velocity;
                bone.angular_velocity = body->angular_velocity;
            }
            body->has_transform = true;
            body->cached_transform = snapshot(transform);
            body->placed = tree.global(body->entity);
        }
    }
    if (!moved.empty()) {
        for (Body* body : moved) {
            if (!body->watches.empty()) {
                refresh_body_tracking(world, tree, *body);
            }
        }
    }
}

void Space::move_characters(world::World& world, const world::Tree3D& tree, float seconds) {
    entt::registry& registry = world.ecs();
    std::vector<Body*> moved;
    {
        const SuppressTransformDirty guard(suppress_transform_dirty_);
        for (const entt::entity entity : registry.view<CharacterMover3D>()) {
            Body* found = body(entity);
            if (found == nullptr || found->kind != Kind::Character || found->id.IsInvalid()) {
                continue;
            }
            Body& character_body = *found;
            world::Affine3D global = tree.global(entity);
            const Vec3 before = global.origin;
            auto& character = registry.get<CharacterMover3D>(entity);
            move_character(*this, character_body, global, character, seconds);
            if (global.origin != before) {
                auto& transform = registry.get_or_emplace<Transform3D>(entity);
                const entt::entity parent = tree.transform_parent(entity);
                transform.position = parent == entt::null
                                         ? global.origin
                                         : tree.global(parent).inverse().apply(global.origin);
                character_body.has_transform = true;
                character_body.cached_transform = snapshot(transform);
                character_body.placed = tree.global(entity);
                moved.push_back(&character_body);
            }
            character_body.target = unscale(character_body.placed).transform;
        }
    }
    if (!moved.empty()) {
        for (Body* character_body : moved) {
            if (!character_body->watches.empty()) {
                refresh_body_tracking(world, tree, *character_body);
            }
        }
    }
}

void Space::find_overlaps(const world::World& world) {
    for (const entt::entity touched : area_touched_bodies_) {
        if (Body* found = body(touched); found != nullptr) {
            found->overlapping_areas.clear();
        }
    }
    area_touched_bodies_.clear();
    if (areas_.empty()) {
        return;
    }
    const entt::registry& registry = world.ecs();
    std::size_t detectable_areas = 0;
    for (const entt::entity entity : areas_) {
        const auto* component = registry.try_get<Zone3D>(entity);
        if (component != nullptr && component->detectable) {
            ++detectable_areas;
        }
    }
    const JPH::NarrowPhaseQuery& query = system_->GetNarrowPhaseQueryNoLock();
    const JPH::BodyLockInterfaceNoLock& locks = system_->GetBodyLockInterfaceNoLock();
    for (const entt::entity entity : areas_) {
        Body* area = body(entity);
        if (area == nullptr || area->kind != Kind::Area) {
            continue;
        }
        area->overlaps.clear();
        const auto& component = registry.get<Zone3D>(entity);
        if ((!component.detects && !overrides_space(component)) || area->mask == 0 ||
            area->id.IsInvalid() || area->parts.empty()) {
            continue;
        }
        const JPH::Body* jolt = locks.TryGetBody(area->id);
        if (jolt == nullptr) {
            continue;
        }
        const bool check_areas = detectable_areas > (component.detectable ? 1U : 0U);
        const AreaBroadFilter broad_filter(settings_.areas_detect_static_bodies, check_areas);
        const MaskFilter object_filter(layers_, area->mask);
        const AreaBodyFilter body_filter(world, area->id);
        JPH::CollideShapeSettings settings;
        settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
        query.CollideShape(jolt->GetShape(), JPH::Vec3::sOne(), jolt->GetCenterOfMassTransform(),
                           settings, JPH::RVec3::sZero(), hits, broad_filter, object_filter,
                           body_filter);
        overlap_ids_scratch_.clear();
        overlap_ids_scratch_.reserve(hits.mHits.size());
        for (const JPH::CollideShapeResult& hit : hits.mHits) {
            overlap_ids_scratch_.push_back(hit.mBodyID2);
        }
        std::sort(overlap_ids_scratch_.begin(), overlap_ids_scratch_.end());
        overlap_ids_scratch_.erase(
            std::unique(overlap_ids_scratch_.begin(), overlap_ids_scratch_.end()),
            overlap_ids_scratch_.end());
        for (const JPH::BodyID id : overlap_ids_scratch_) {
            const JPH::Body* other = locks.TryGetBody(id);
            Body* found = other != nullptr ? body_of(*other) : nullptr;
            if (found != nullptr) {
                area->overlaps.emplace_back(found->entity, found->kind == Kind::Area);
                if (found->overlapping_areas.empty()) {
                    area_touched_bodies_.push_back(found->entity);
                }
                found->overlapping_areas.push_back(entity);
            }
        }
    }
}

void Space::step(world::World& world, float seconds) {
    const world::Tree3D tree(world);
    sync(world, tree);
    impacts_.clear();
    breakable_.clear();
    damage_tick_cache_.clear();
    for (const auto [entity, destructible] : world.ecs().view<const Destructible3D>().each()) {
        if (!destructible.profile.empty()) {
            const bool patched =
                destructible.overrides.is_object() && !destructible.overrides.as_object().empty();
            std::shared_ptr<const world::DamageProfile> loaded;
            if (!patched) {
                if (const auto found = damage_tick_cache_.find(destructible.profile);
                    found != damage_tick_cache_.end()) {
                    loaded = found->second;
                } else {
                    auto profile =
                        world::load_damage(world, destructible.profile, destructible.overrides);
                    loaded = profile ? std::move(profile).value() : nullptr;
                    damage_tick_cache_.emplace(destructible.profile, loaded);
                }
            } else {
                const std::string key = destructible.profile + '\0' +
                                        json::write(destructible.overrides, json::Style::Compact);
                if (const auto found = damage_tick_cache_.find(key);
                    found != damage_tick_cache_.end()) {
                    loaded = found->second;
                } else {
                    auto profile =
                        world::load_damage(world, destructible.profile, destructible.overrides);
                    loaded = profile ? std::move(profile).value() : nullptr;
                    damage_tick_cache_.emplace(key, loaded);
                }
            }
            if (!loaded) {
                continue;
            }
            const world::DamageProfile& p = *loaded;
            const float per = world::damage_taken(p, p.impact_damage, "impact");
            if (per > 0.0F) {
                breakable_.emplace(
                    entity,
                    Breakable{.threshold = p.impact_threshold,
                              .damage = per,
                              .health = destructible.health < 0.0F ? p.health : destructible.health,
                              .breaks = p.fracture.pattern != "none"});
            }
        } else if (destructible.damage_threshold > 0.0F) {
            breakable_.emplace(entity, Breakable{.threshold = destructible.damage_threshold,
                                                 .damage = 1.0F,
                                                 .health = 0.0F,
                                                 .breaks = true});
        } else if (const Body* made = body(entity); made != nullptr && made->strength > 0.0F) {
            breakable_.emplace(entity, Breakable{.threshold = made->strength,
                                                 .damage = 1.0F,
                                                 .health = 0.0F,
                                                 .breaks = true});
        }
    }
    if (system_ == nullptr) {
        impulses_.clear();
        step_hair(world, seconds);
        return;
    }
    ensure_job_system(world.pool());
    prepare_contact_scratch(world.pool());
    world::PhysicsDebug* debug = world::physics_debug(world);
    debug_ = debug != nullptr ? &debug->add(world.tick(), 3) : nullptr;
    debug_contacts_enabled_ = debug_ != nullptr;
    debug_contacts_.clear();
    pre_step_vehicles(world, tree, seconds);
    pre_step(world, seconds);
    apply_fields(world, tree, seconds);
    apply_water(world, seconds);
    apply_drives(world, seconds);
    pre_step_soft_bodies(world, tree, seconds);
    pre_step_cloths(world, tree, seconds);
    {
        SLASH_PROFILE_ZONE("Jolt step");
        const JPH::EPhysicsUpdateError errors =
            system_->Update(seconds, std::max(settings_.substeps, 1), temp_.get(), jobs_.get());
        if (pool_jobs_ != nullptr) {
            pool_jobs_->drain();
        }
        if (errors != JPH::EPhysicsUpdateError::None && !warned_full_) {
            warned_full_ = true;
            log::warn("3D physics ran out of room for contacts; some were ignored",
                      {{"max_body_pairs", settings_.max_body_pairs},
                       {"max_contact_constraints", settings_.max_contact_constraints}});
        }
    }
    merge_contacts(world);
    read_soft_bodies(world);
    read_cloths(world, tree);
    step_vehicles(world, tree, seconds);
    read_back(world, tree);
    move_characters(world, tree, seconds);
    step_hair(world, seconds);
    find_overlaps(world);
    emit_events(world);
    finish_debug(world, seconds);
    if (world::PhysicsCache* cache = world::physics_cache(world); cache != nullptr) {
        for (const auto& [entity, body] : bodies_) {
            const auto* transform = world.ecs().try_get<const Transform3D>(entity);
            if (body->kind == Kind::Rigid && transform != nullptr && cache->records(entity)) {
                cache->add(body->name, 3, world.tick(), seconds, transform->position,
                           transform->rotation);
            }
        }
    }
    for (const entt::entity entity : std::exchange(doomed_, {})) {
        if (world.valid(entity)) {
            world.emit("field_killed", world.id_of(entity));
            world.destroy(entity);
        }
    }
}

void Space::emit_events(world::World& world) {
    const entt::registry& registry = world.ecs();
    std::set<std::tuple<std::string, std::string, bool>> now;
    for (const auto& [entity, body] : bodies_) {
        const std::string_view id = world.id_of(entity);
        if (id.empty()) {
            continue;
        }
        if (body->kind == Kind::Rigid && registry.get<RigidBody3D>(entity).report_contacts) {
            for (const entt::entity other : body->contacts) {
                if (const std::string_view other_id = world.id_of(other);
                    !other_id.empty() && this->body(other) != nullptr) {
                    now.emplace(id, other_id, false);
                }
            }
        } else if (body->kind == Kind::Area && registry.get<Zone3D>(entity).detects) {
            for (const auto& [other, is_area] : body->overlaps) {
                if (const std::string_view other_id = world.id_of(other); !other_id.empty()) {
                    now.emplace(id, other_id, is_area);
                }
            }
        }
    }
    const auto emit = [&](const std::tuple<std::string, std::string, bool>& pair, bool entered) {
        const auto& [id, other, is_area] = pair;
        const std::string what = is_area ? "area" : "body";
        json::Value data;
        data[what] = other;
        world.emit(what + (entered ? "_entered" : "_exited"), id, std::move(data));
    };
    const auto replaced = [&](const std::tuple<std::string, std::string, bool>& pair) {
        const auto& [id, other, is_area] = pair;
        const auto back = [&](const std::string& name) {
            return removed_.contains(name) && world.find(name) != entt::null;
        };
        return back(id) || back(other);
    };
    for (const auto& pair : touching_) {
        if (!now.contains(pair) && !replaced(pair) && world.find(std::get<0>(pair)) != entt::null) {
            emit(pair, false);
        }
    }
    for (const auto& pair : now) {
        if (!touching_.contains(pair) && !replaced(pair)) {
            emit(pair, true);
        }
    }
    touching_ = std::move(now);
    removed_.clear();
}

world::MemoryPart Space::memory() const {
    world::MemoryPart part{"physics3d", 0, {}, {}};
    std::uint64_t shapes = 0;
    for (const auto& [entity, body] : bodies_) {
        shapes += body->parts.size();
    }
    std::uint64_t points = 0;
    for (const auto* bodies : {&soft_bodies_, &cloths_}) {
        for (const auto& [entity, soft] : *bodies) {
            points += soft->mesh_to_physics.size();
        }
    }
    part.counts = {{"active", 0},
                   {"bodies", bodies_.size()},
                   {"shapes", shapes},
                   {"joints", joints_.size()},
                   {"soft_bodies", soft_bodies_.size()}};
    if (system_ != nullptr) {
        part.bytes = g_jolt_bytes.load();
        part.counts["active"] = system_->GetNumActiveBodies(JPH::EBodyType::RigidBody);
    }
    part.bytes += bodies_.size() * (sizeof(Body) + sizeof(EntityMap<std::unique_ptr<Body>>::Entry));
    part.bytes += (joints_.size() * sizeof(EntityMap<Joint>::Entry)) +
                  (wheels_.size() * sizeof(EntityMap<Wheel>::Entry));
    part.bytes += ((soft_bodies_.size() + cloths_.size()) *
                   (sizeof(SoftBody) + sizeof(EntityMap<std::unique_ptr<SoftBody>>::Entry))) +
                  (points * (sizeof(int) + sizeof(Vec3)));
    return part;
}

Contacts Space::contacts(const world::World& world, entt::entity entity) const {
    Contacts out;
    const Body* target = body(entity);
    if (target == nullptr || system_ == nullptr) {
        return out;
    }
    if (target->kind == Kind::Area) {
        for (const auto& [other, is_area] : target->overlaps) {
            (is_area ? out.areas : out.bodies).push_back(other);
        }
    } else {
        if (target->kind == Kind::Character) {
            out.bodies = target->touching;
            if (target->platform != entt::null) {
                out.bodies.push_back(target->platform);
            }
        }
        out.bodies.insert(out.bodies.end(), target->contacts.begin(), target->contacts.end());
        for (const auto& [other, body] : bodies_) {
            if (body->kind == Kind::Rigid && body->contacts.contains(entity)) {
                out.bodies.push_back(other);
            }
        }
        for (const entt::entity other : target->overlapping_areas) {
            if (const Body* area = body(other); area != nullptr && area->kind == Kind::Area) {
                out.areas.push_back(other);
            }
        }
    }
    const auto tidy = [&](std::vector<entt::entity>& list) {
        std::erase_if(list, [&](entt::entity other) { return body(other) == nullptr; });
        std::ranges::sort(
            list, [&](entt::entity a, entt::entity b) { return world.id_of(a) < world.id_of(b); });
        list.erase(std::unique(list.begin(), list.end()), list.end());
    };
    tidy(out.bodies);
    tidy(out.areas);
    return out;
}

}
