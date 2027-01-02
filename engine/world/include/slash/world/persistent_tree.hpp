#pragma once

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <cstddef>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <entt/signal/sigh.hpp>
#include <unordered_map>
#include <vector>

namespace slash::world {

class World;

class PersistentTree3D {
public:
    PersistentTree3D() = default;
    explicit PersistentTree3D(World& world);
    ~PersistentTree3D();

    PersistentTree3D(const PersistentTree3D&) = delete;
    PersistentTree3D& operator=(const PersistentTree3D&) = delete;
    PersistentTree3D(PersistentTree3D&&) = delete;
    PersistentTree3D& operator=(PersistentTree3D&&) = delete;

    void attach(World& world);
    void detach();
    void clear();

    void mark_dirty(entt::entity entity);
    void mark_topology_dirty() noexcept { topology_dirty_ = true; }
    void sync(const World& world);

    void set_local_rotation_quat(World& world, entt::entity entity, const Quat& rotation);

    [[nodiscard]] entt::entity parent(entt::entity entity) const;
    [[nodiscard]] entt::entity transform_parent(entt::entity entity) const;
    [[nodiscard]] Affine3D global(entt::entity entity) const;
    [[nodiscard]] Affine3D global(entt::entity entity, const Tree3D::Locals& locals) const;
    [[nodiscard]] Quat local_rotation(entt::entity entity) const;
    [[nodiscard]] Quat global_rotation(entt::entity entity) const;
    [[nodiscard]] Vec3 global_position(entt::entity entity) const;
    [[nodiscard]] bool visible(entt::entity entity) const;
    [[nodiscard]] const std::vector<entt::entity>& order() const noexcept { return order_; }

    [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::uint64_t topology_rebuilds() const noexcept { return topology_rebuilds_; }
    [[nodiscard]] std::size_t last_recomputed_count() const noexcept {
        return last_recomputed_count_;
    }
    [[nodiscard]] std::uint64_t total_recomputed_count() const noexcept {
        return total_recomputed_count_;
    }

private:
    struct Node {
        Vec3 last_position;
        Vec3 last_rotation;
        Vec3 last_scale{real_t{1}, real_t{1}, real_t{1}};
        bool last_visible = true;
        bool last_top_level = false;
        std::vector<entt::entity> last_children;

        entt::entity parent = entt::null;
        Quat local_quat{.x = real_t{0}, .y = real_t{0}, .z = real_t{0}, .w = real_t{1}};
        Quat global_quat{.x = real_t{0}, .y = real_t{0}, .z = real_t{0}, .w = real_t{1}};
        Affine3D local_affine;
        Affine3D global_affine;
        bool global_visible = true;
        bool has_quat_override = false;
        bool dirty = true;
    };

    void on_transform_construct(entt::registry& registry, entt::entity entity);
    void on_transform_update(entt::registry& registry, entt::entity entity);
    void on_transform_destroy(entt::registry& registry, entt::entity entity);
    void rebuild_topology(const World& world);

    const World* world_ = nullptr;
    entt::scoped_connection conn_construct_;
    entt::scoped_connection conn_update_;
    entt::scoped_connection conn_destroy_;
    std::unordered_map<entt::entity, Node> nodes_;
    std::vector<entt::entity> order_;
    bool topology_dirty_ = true;
    std::uint64_t topology_rebuilds_ = 0U;
    std::size_t last_recomputed_count_ = 0U;
    std::uint64_t total_recomputed_count_ = 0U;
};

class PersistentTree2D {
public:
    PersistentTree2D() = default;
    explicit PersistentTree2D(World& world);
    ~PersistentTree2D();

    PersistentTree2D(const PersistentTree2D&) = delete;
    PersistentTree2D& operator=(const PersistentTree2D&) = delete;
    PersistentTree2D(PersistentTree2D&&) = delete;
    PersistentTree2D& operator=(PersistentTree2D&&) = delete;

    void attach(World& world);
    void detach();
    void clear();

    void mark_dirty(entt::entity entity);
    void mark_topology_dirty() noexcept { topology_dirty_ = true; }
    void sync(const World& world);

    [[nodiscard]] entt::entity parent(entt::entity entity) const;
    [[nodiscard]] entt::entity transform_parent(entt::entity entity) const;
    [[nodiscard]] bool nested() const noexcept { return has_parents_; }
    [[nodiscard]] Transform2D global(entt::entity entity) const;
    [[nodiscard]] Affine2D global_affine(entt::entity entity) const;
    [[nodiscard]] std::uint64_t draw_key(entt::entity entity) const;

    [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::uint64_t topology_rebuilds() const noexcept { return topology_rebuilds_; }
    [[nodiscard]] std::size_t last_recomputed_count() const noexcept {
        return last_recomputed_count_;
    }
    [[nodiscard]] std::uint64_t total_recomputed_count() const noexcept {
        return total_recomputed_count_;
    }

private:
    struct Node {
        Vec2 last_position;
        float last_rotation = 0.0F;
        Vec2 last_scale{1.0F, 1.0F};
        float last_skew = 0.0F;
        bool last_top_level = false;
        std::vector<entt::entity> last_children;

        entt::entity parent = entt::null;
        std::uint64_t key = 0U;
        Transform2D global_transform;
        Affine2D global_mat;
        bool dirty = true;
    };

    void on_transform_construct(entt::registry& registry, entt::entity entity);
    void on_transform_update(entt::registry& registry, entt::entity entity);
    void on_transform_destroy(entt::registry& registry, entt::entity entity);
    void rebuild_topology(const World& world);

    const World* world_ = nullptr;
    entt::scoped_connection conn_construct_;
    entt::scoped_connection conn_update_;
    entt::scoped_connection conn_destroy_;
    std::unordered_map<entt::entity, Node> nodes_;
    std::vector<entt::entity> order_;
    bool has_parents_ = false;
    bool topology_dirty_ = true;
    std::uint64_t topology_rebuilds_ = 0U;
    std::size_t last_recomputed_count_ = 0U;
    std::uint64_t total_recomputed_count_ = 0U;
};

[[nodiscard]] PersistentTree3D& persistent_tree3d(World& world);
[[nodiscard]] PersistentTree2D& persistent_tree2d(World& world);

}
