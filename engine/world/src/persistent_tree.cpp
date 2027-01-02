#include "slash/world/persistent_tree.hpp"

#include "tree_parents.hpp"

#include "slash/world/world.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <ranges>
#include <unordered_set>

namespace slash::world {

namespace {

constexpr Quat kIdentityQuat{.x = real_t{0}, .y = real_t{0}, .z = real_t{0}, .w = real_t{1}};

[[nodiscard]] bool is_finite_quat(const Quat& q) noexcept {
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

[[nodiscard]] Quat normalize_quat(const Quat& q) noexcept {
    if (!is_finite_quat(q)) {
        return kIdentityQuat;
    }
    const real_t d = (q.x * q.x) + (q.y * q.y) + (q.z * q.z) + (q.w * q.w);
    if (!(d > real_t{0}) || !std::isfinite(d)) {
        return kIdentityQuat;
    }
    const real_t inv = real_t{1} / std::sqrt(d);
    return {.x = q.x * inv, .y = q.y * inv, .z = q.z * inv, .w = q.w * inv};
}

[[nodiscard]] Quat multiply_quat(const Quat& q, const Quat& r) noexcept {
    return normalize_quat({.x = (q.w * r.x) + (q.x * r.w) + (q.y * r.z) - (q.z * r.y),
                           .y = (q.w * r.y) + (q.y * r.w) + (q.z * r.x) - (q.x * r.z),
                           .z = (q.w * r.z) + (q.z * r.w) + (q.x * r.y) - (q.y * r.x),
                           .w = (q.w * r.w) - (q.x * r.x) - (q.y * r.y) - (q.z * r.z)});
}

[[nodiscard]] Affine3D affine_from_trs(const Vec3& pos, const Quat& rot, const Vec3& scale) {
    Affine3D out = rotation_basis(rot);
    out.x = {out.x.x * scale.x, out.x.y * scale.x, out.x.z * scale.x};
    out.y = {out.y.x * scale.y, out.y.y * scale.y, out.y.z * scale.y};
    out.z = {out.z.x * scale.z, out.z.y * scale.z, out.z.z * scale.z};
    out.origin = pos;
    return out;
}

[[nodiscard]] Transform2D compose_2d(const Transform2D& parent, const Transform2D& local) {
    if (parent.skew == 0.0F && parent.scale.x == parent.scale.y && parent.scale.x > real_t{0}) {
        const real_t s = parent.scale.x;
        const Vec2 cs = cos_sin(parent.rotation);
        Transform2D out;
        out.position = {
            parent.position.x + (s * ((cs.x * local.position.x) - (cs.y * local.position.y))),
            parent.position.y + (s * ((cs.y * local.position.x) + (cs.x * local.position.y)))};
        out.rotation = parent.rotation + local.rotation;
        out.scale = {local.scale.x * s, local.scale.y * s};
        out.skew = local.skew;
        return out;
    }
    return parts(affine(parent) * affine(local));
}

}

PersistentTree3D::PersistentTree3D(World& world) {
    attach(world);
}

PersistentTree3D::~PersistentTree3D() {
    detach();
}

void PersistentTree3D::attach(World& world) {
    detach();
    world_ = &world;
    auto& ecs = world.ecs();
    conn_construct_ =
        ecs.on_construct<Transform3D>().connect<&PersistentTree3D::on_transform_construct>(*this);
    conn_update_ =
        ecs.on_update<Transform3D>().connect<&PersistentTree3D::on_transform_update>(*this);
    conn_destroy_ =
        ecs.on_destroy<Transform3D>().connect<&PersistentTree3D::on_transform_destroy>(*this);
    topology_dirty_ = true;
}

void PersistentTree3D::detach() {
    conn_construct_.release();
    conn_update_.release();
    conn_destroy_.release();
    world_ = nullptr;
}

void PersistentTree3D::clear() {
    nodes_.clear();
    order_.clear();
    topology_dirty_ = true;
    last_recomputed_count_ = 0U;
}

void PersistentTree3D::mark_dirty(entt::entity entity) {
    if (const auto it = nodes_.find(entity); it != nodes_.end()) {
        it->second.dirty = true;
    }
}

void PersistentTree3D::on_transform_construct(entt::registry& /*registry*/, entt::entity entity) {
    topology_dirty_ = true;
    mark_dirty(entity);
}

void PersistentTree3D::on_transform_update(entt::registry& registry, entt::entity entity) {
    const auto it = nodes_.find(entity);
    if (it == nodes_.end()) {
        topology_dirty_ = true;
        return;
    }
    it->second.dirty = true;
    if (const auto* tf = registry.try_get<Transform3D>(entity);
        tf != nullptr && tf->children != it->second.last_children) {
        topology_dirty_ = true;
    }
}

void PersistentTree3D::on_transform_destroy(entt::registry& /*registry*/, entt::entity entity) {
    nodes_.erase(entity);
    topology_dirty_ = true;
}

void PersistentTree3D::rebuild_topology(const World& world) {
    const auto& ecs = world.ecs();
    const std::vector<entt::entity> entities = made_order<Transform3D>(world);
    const std::unordered_map<entt::entity, entt::entity> parents =
        link_parents<Transform3D>(world, entities);

    std::unordered_set<entt::entity> alive(entities.begin(), entities.end());
    std::erase_if(nodes_, [&](const auto& kv) { return !alive.contains(kv.first); });

    order_.clear();
    order_.reserve(entities.size());
    std::unordered_set<entt::entity> visited;
    visited.reserve(entities.size());
    std::vector<entt::entity> stack;
    for (const entt::entity root : entities) {
        if (parents.contains(root)) {
            continue;
        }
        stack.push_back(root);
        while (!stack.empty()) {
            const entt::entity entity = stack.back();
            stack.pop_back();
            if (!visited.insert(entity).second) {
                continue;
            }
            order_.push_back(entity);
            for (const entt::entity child :
                 std::views::reverse(ecs.get<Transform3D>(entity).children)) {
                if (const auto found = parents.find(child);
                    found != parents.end() && found->second == entity) {
                    stack.push_back(child);
                }
            }
        }
    }

    for (const entt::entity entity : order_) {
        const auto parent_it = parents.find(entity);
        const entt::entity new_parent =
            parent_it != parents.end() ? parent_it->second : entt::entity{entt::null};
        auto [it, inserted] = nodes_.try_emplace(entity);
        Node& node = it->second;
        if (inserted || node.parent != new_parent) {
            node.parent = new_parent;
            node.dirty = true;
        }
        node.last_children = ecs.get<Transform3D>(entity).children;
    }

    topology_dirty_ = false;
    ++topology_rebuilds_;
}

void PersistentTree3D::sync(const World& world) {
    if (world_ != nullptr && world_ != &world) {
        detach();
        clear();
    }
    world_ = &world;
    const auto& ecs = world.ecs();

    if (!topology_dirty_) {
        const auto view = ecs.view<const Transform3D>();
        if (view.size() != nodes_.size()) {
            topology_dirty_ = true;
        } else {
            for (const entt::entity entity : order_) {
                const auto* tf = world.valid(entity) ? ecs.try_get<Transform3D>(entity) : nullptr;
                const auto it = nodes_.find(entity);
                if (tf == nullptr || it == nodes_.end() ||
                    tf->children != it->second.last_children) {
                    topology_dirty_ = true;
                    break;
                }
            }
        }
    }

    if (topology_dirty_) {
        rebuild_topology(world);
    }

    std::unordered_set<entt::entity> recomputed;
    std::size_t count = 0U;

    for (const entt::entity entity : order_) {
        const auto* tf = ecs.try_get<Transform3D>(entity);
        if (tf == nullptr) {
            continue;
        }
        Node& node = nodes_.at(entity);
        const bool rot_changed = tf->rotation != node.last_rotation;
        const bool local_changed = node.dirty || tf->position != node.last_position ||
                                   rot_changed || tf->scale != node.last_scale ||
                                   tf->visible != node.last_visible ||
                                   tf->top_level != node.last_top_level;
        const entt::entity tparent = tf->top_level ? entt::entity{entt::null} : node.parent;
        const bool parent_dirty = node.parent != entt::null && recomputed.contains(node.parent);

        if (!local_changed && !parent_dirty) {
            continue;
        }

        if (local_changed) {
            if (rot_changed) {
                node.has_quat_override = false;
            }
            if (node.has_quat_override) {
                node.local_affine = affine_from_trs(tf->position, node.local_quat, tf->scale);
            } else {
                node.local_quat = normalize_quat(quaternion(tf->rotation));
                node.local_affine = affine(*tf);
            }
            node.last_position = tf->position;
            node.last_rotation = tf->rotation;
            node.last_scale = tf->scale;
            node.last_visible = tf->visible;
            node.last_top_level = tf->top_level;
            node.dirty = false;
        }

        if (tparent == entt::null) {
            node.global_affine = node.local_affine;
            node.global_quat = node.local_quat;
        } else {
            const Node& pnode = nodes_.at(tparent);
            node.global_affine = pnode.global_affine * node.local_affine;
            node.global_quat = multiply_quat(pnode.global_quat, node.local_quat);
        }

        if (node.parent == entt::null) {
            node.global_visible = tf->visible;
        } else {
            node.global_visible = tf->visible && nodes_.at(node.parent).global_visible;
        }

        recomputed.insert(entity);
        ++count;
    }

    last_recomputed_count_ = count;
    total_recomputed_count_ += count;
}

void PersistentTree3D::set_local_rotation_quat(World& world, entt::entity entity,
                                               const Quat& rotation) {
    if (!world.valid(entity)) {
        return;
    }
    const Quat q = normalize_quat(rotation);
    auto& tf = world.ecs().get_or_emplace<Transform3D>(entity);
    tf.rotation = euler(rotation_basis(q));
    auto [it, inserted] = nodes_.try_emplace(entity);
    if (inserted) {
        topology_dirty_ = true;
    }
    Node& node = it->second;
    node.local_quat = q;
    node.has_quat_override = true;
    node.last_rotation = tf.rotation;
    node.dirty = true;
}

entt::entity PersistentTree3D::parent(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.parent : entt::entity{entt::null};
}

entt::entity PersistentTree3D::transform_parent(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    if (it == nodes_.end() || it->second.last_top_level) {
        return entt::null;
    }
    return it->second.parent;
}

Affine3D PersistentTree3D::global(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.global_affine : Affine3D{};
}

Affine3D PersistentTree3D::global(entt::entity entity, const Tree3D::Locals& locals) const {
    if (locals.empty()) {
        return global(entity);
    }
    const auto it = nodes_.find(entity);
    if (it == nodes_.end()) {
        return {};
    }
    std::vector<entt::entity> chain;
    entt::entity cur = entity;
    for (std::size_t steps = 0U; cur != entt::null && steps <= nodes_.size(); ++steps) {
        const auto cur_it = nodes_.find(cur);
        if (cur_it == nodes_.end()) {
            break;
        }
        chain.push_back(cur);
        if (cur_it->second.last_top_level) {
            break;
        }
        cur = cur_it->second.parent;
    }
    Affine3D accum;
    bool has_accum = false;
    for (const entt::entity node_id : std::ranges::reverse_view(chain)) {
        const auto ov = locals.find(node_id);
        const Affine3D& local_m = ov != locals.end() ? ov->second : nodes_.at(node_id).local_affine;
        accum = has_accum ? (accum * local_m) : local_m;
        has_accum = true;
    }
    return accum;
}

Quat PersistentTree3D::local_rotation(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.local_quat : kIdentityQuat;
}

Quat PersistentTree3D::global_rotation(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.global_quat : kIdentityQuat;
}

Vec3 PersistentTree3D::global_position(entt::entity entity) const {
    return global(entity).origin;
}

bool PersistentTree3D::visible(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.global_visible : true;
}

PersistentTree2D::PersistentTree2D(World& world) {
    attach(world);
}

PersistentTree2D::~PersistentTree2D() {
    detach();
}

void PersistentTree2D::attach(World& world) {
    detach();
    world_ = &world;
    auto& ecs = world.ecs();
    conn_construct_ =
        ecs.on_construct<Transform2D>().connect<&PersistentTree2D::on_transform_construct>(*this);
    conn_update_ =
        ecs.on_update<Transform2D>().connect<&PersistentTree2D::on_transform_update>(*this);
    conn_destroy_ =
        ecs.on_destroy<Transform2D>().connect<&PersistentTree2D::on_transform_destroy>(*this);
    topology_dirty_ = true;
}

void PersistentTree2D::detach() {
    conn_construct_.release();
    conn_update_.release();
    conn_destroy_.release();
    world_ = nullptr;
}

void PersistentTree2D::clear() {
    nodes_.clear();
    order_.clear();
    has_parents_ = false;
    topology_dirty_ = true;
    last_recomputed_count_ = 0U;
}

void PersistentTree2D::mark_dirty(entt::entity entity) {
    if (const auto it = nodes_.find(entity); it != nodes_.end()) {
        it->second.dirty = true;
    }
}

void PersistentTree2D::on_transform_construct(entt::registry& /*registry*/, entt::entity entity) {
    topology_dirty_ = true;
    mark_dirty(entity);
}

void PersistentTree2D::on_transform_update(entt::registry& registry, entt::entity entity) {
    const auto it = nodes_.find(entity);
    if (it == nodes_.end()) {
        topology_dirty_ = true;
        return;
    }
    it->second.dirty = true;
    if (const auto* tf = registry.try_get<Transform2D>(entity);
        tf != nullptr &&
        (tf->children != it->second.last_children || tf->top_level != it->second.last_top_level)) {
        topology_dirty_ = true;
    }
}

void PersistentTree2D::on_transform_destroy(entt::registry& /*registry*/, entt::entity entity) {
    nodes_.erase(entity);
    topology_dirty_ = true;
}

void PersistentTree2D::rebuild_topology(const World& world) {
    const auto& ecs = world.ecs();
    const std::vector<entt::entity> entities = made_order<Transform2D>(world);
    const std::unordered_map<entt::entity, entt::entity> parents =
        link_parents<Transform2D>(world, entities);
    has_parents_ = !parents.empty();

    std::unordered_set<entt::entity> alive(entities.begin(), entities.end());
    std::erase_if(nodes_, [&](const auto& kv) { return !alive.contains(kv.first); });

    struct Visit {
        entt::entity entity;
        std::size_t item;
    };
    order_.clear();
    order_.reserve(entities.size());
    std::unordered_set<entt::entity> visited;
    visited.reserve(entities.size());
    std::unordered_map<entt::entity, std::uint64_t> keys;
    std::vector<Visit> stack;
    std::vector<Visit> visits;
    for (const entt::entity root : entities) {
        if (parents.contains(root)) {
            continue;
        }
        const auto& root_children = ecs.get<Transform2D>(root).children;
        if (root_children.empty()) {
            if (visited.insert(root).second) {
                order_.push_back(root);
                keys[root] = static_cast<std::uint64_t>(entt::to_entity(root)) << 32U;
            }
            continue;
        }
        visits.clear();
        stack.push_back({root, 0U});
        while (!stack.empty()) {
            Visit visit = stack.back();
            stack.pop_back();
            if (!visited.insert(visit.entity).second) {
                continue;
            }
            order_.push_back(visit.entity);
            if (visit.entity != root && ecs.get<Transform2D>(visit.entity).top_level) {
                visit.item = visits.size();
            }
            visits.push_back(visit);
            const auto& children = ecs.get<Transform2D>(visit.entity).children;
            for (const entt::entity child : std::views::reverse(children)) {
                if (const auto found = parents.find(child);
                    found != parents.end() && found->second == visit.entity) {
                    stack.push_back({child, visit.item});
                }
            }
        }
        std::ranges::stable_sort(visits, {}, &Visit::item);
        const std::uint64_t base = static_cast<std::uint64_t>(entt::to_entity(root)) << 32U;
        for (std::size_t i = 0U; i < visits.size(); ++i) {
            keys[visits[i].entity] = base + i;
        }
    }

    for (const entt::entity entity : order_) {
        const auto parent_it = parents.find(entity);
        const entt::entity new_parent =
            parent_it != parents.end() ? parent_it->second : entt::entity{entt::null};
        auto [it, inserted] = nodes_.try_emplace(entity);
        Node& node = it->second;
        if (inserted || node.parent != new_parent) {
            node.parent = new_parent;
            node.dirty = true;
        }
        node.key = keys[entity];
        node.last_children = ecs.get<Transform2D>(entity).children;
    }

    topology_dirty_ = false;
    ++topology_rebuilds_;
}

void PersistentTree2D::sync(const World& world) {
    if (world_ != nullptr && world_ != &world) {
        detach();
        clear();
    }
    world_ = &world;
    const auto& ecs = world.ecs();

    if (!topology_dirty_) {
        const auto view = ecs.view<const Transform2D>();
        if (view.size() != nodes_.size()) {
            topology_dirty_ = true;
        } else {
            for (const entt::entity entity : order_) {
                const auto* tf = world.valid(entity) ? ecs.try_get<Transform2D>(entity) : nullptr;
                const auto it = nodes_.find(entity);
                if (tf == nullptr || it == nodes_.end() ||
                    tf->children != it->second.last_children ||
                    tf->top_level != it->second.last_top_level) {
                    topology_dirty_ = true;
                    break;
                }
            }
        }
    }

    if (topology_dirty_) {
        rebuild_topology(world);
    }

    std::unordered_set<entt::entity> recomputed;
    std::size_t count = 0U;

    for (const entt::entity entity : order_) {
        const auto* tf = ecs.try_get<Transform2D>(entity);
        if (tf == nullptr) {
            continue;
        }
        Node& node = nodes_.at(entity);
        const bool local_changed = node.dirty || tf->position != node.last_position ||
                                   tf->rotation != node.last_rotation ||
                                   tf->scale != node.last_scale || tf->skew != node.last_skew ||
                                   tf->top_level != node.last_top_level;
        const entt::entity tparent = tf->top_level ? entt::entity{entt::null} : node.parent;
        const bool parent_dirty = tparent != entt::null && recomputed.contains(tparent);

        if (!local_changed && !parent_dirty) {
            continue;
        }

        Transform2D local;
        local.position = tf->position;
        local.rotation = tf->rotation;
        local.scale = tf->scale;
        local.skew = tf->skew;

        if (tparent == entt::null) {
            node.global_transform = local;
        } else {
            node.global_transform = compose_2d(nodes_.at(tparent).global_transform, local);
        }
        node.global_mat = affine(node.global_transform);

        node.last_position = tf->position;
        node.last_rotation = tf->rotation;
        node.last_scale = tf->scale;
        node.last_skew = tf->skew;
        node.last_top_level = tf->top_level;
        node.dirty = false;

        recomputed.insert(entity);
        ++count;
    }

    last_recomputed_count_ = count;
    total_recomputed_count_ += count;
}

entt::entity PersistentTree2D::parent(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.parent : entt::entity{entt::null};
}

entt::entity PersistentTree2D::transform_parent(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    if (it == nodes_.end() || it->second.last_top_level) {
        return entt::null;
    }
    return it->second.parent;
}

Transform2D PersistentTree2D::global(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.global_transform : Transform2D{};
}

Affine2D PersistentTree2D::global_affine(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.global_mat : Affine2D{};
}

std::uint64_t PersistentTree2D::draw_key(entt::entity entity) const {
    const auto it = nodes_.find(entity);
    return it != nodes_.end() ? it->second.key
                              : static_cast<std::uint64_t>(entt::to_entity(entity)) << 32U;
}

PersistentTree3D& persistent_tree3d(World& world) {
    if (world.persistent_tree3d_ == nullptr) {
        world.persistent_tree3d_ = std::make_unique<PersistentTree3D>(world);
    }
    return *world.persistent_tree3d_;
}

PersistentTree2D& persistent_tree2d(World& world) {
    if (world.persistent_tree2d_ == nullptr) {
        world.persistent_tree2d_ = std::make_unique<PersistentTree2D>(world);
    }
    return *world.persistent_tree2d_;
}

}
