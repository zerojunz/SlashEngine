// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "slash/world/tree3d.hpp"

#include "tree_parents.hpp"

#include "slash/world/world.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace slash::world {

namespace {

Vec3 scaled(Vec3 v, real_t s) {
    return {v.x * s, v.y * s, v.z * s};
}

Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

real_t dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

Quat multiply(const Quat& q, const Quat& r) {
    return {.x = (q.w * r.x) + (q.x * r.w) + (q.y * r.z) - (q.z * r.y),
            .y = (q.w * r.y) + (q.y * r.w) + (q.z * r.x) - (q.x * r.z),
            .z = (q.w * r.z) + (q.z * r.w) + (q.x * r.y) - (q.y * r.x),
            .w = (q.w * r.w) - (q.x * r.x) - (q.y * r.y) - (q.z * r.z)};
}

}

Vec3 Affine3D::basis(Vec3 v) const {
    return {(x.x * v.x) + (y.x * v.y) + (z.x * v.z), (x.y * v.x) + (y.y * v.y) + (z.y * v.z),
            (x.z * v.x) + (y.z * v.y) + (z.z * v.z)};
}

Vec3 Affine3D::apply(Vec3 p) const {
    return basis(p) + origin;
}

Affine3D Affine3D::operator*(const Affine3D& o) const {
    return {.x = basis(o.x), .y = basis(o.y), .z = basis(o.z), .origin = apply(o.origin)};
}

Affine3D Affine3D::inverse() const {
    const Vec3 r0 = cross(y, z);
    const Vec3 r1 = cross(z, x);
    const Vec3 r2 = cross(x, y);
    const real_t det = dot(x, r0);
    if (det == real_t{0} || !std::isfinite(det)) {
        return *this;
    }
    const real_t inv = real_t{1} / det;
    Affine3D out{.x = {r0.x * inv, r1.x * inv, r2.x * inv},
                 .y = {r0.y * inv, r1.y * inv, r2.y * inv},
                 .z = {r0.z * inv, r1.z * inv, r2.z * inv},
                 .origin = {}};
    const Vec3 moved = out.basis(origin);
    out.origin = {-moved.x, -moved.y, -moved.z};
    return out;
}

std::array<float, 16> Affine3D::matrix() const {
    return {static_cast<float>(x.x),      static_cast<float>(x.y),
            static_cast<float>(x.z),      0.0F,
            static_cast<float>(y.x),      static_cast<float>(y.y),
            static_cast<float>(y.z),      0.0F,
            static_cast<float>(z.x),      static_cast<float>(z.y),
            static_cast<float>(z.z),      0.0F,
            static_cast<float>(origin.x), static_cast<float>(origin.y),
            static_cast<float>(origin.z), 1.0F};
}

Affine3D affine(const Transform3D& transform) {
    const Vec2 cx = cos_sin(to_float(transform.rotation.x));
    const Vec2 cy = cos_sin(to_float(transform.rotation.y));
    const Vec2 cz = cos_sin(to_float(transform.rotation.z));
    const real_t c1 = cy.x;
    const real_t s1 = cy.y;
    const real_t c2 = cx.x;
    const real_t s2 = cx.y;
    const real_t c3 = cz.x;
    const real_t s3 = cz.y;
    const Vec3 col_x{(c1 * c3) + (s1 * s2 * s3), c2 * s3, (c1 * s2 * s3) - (s1 * c3)};
    const Vec3 col_y{(s1 * s2 * c3) - (c1 * s3), c2 * c3, (s1 * s3) + (c1 * s2 * c3)};
    const Vec3 col_z{s1 * c2, -s2, c1 * c2};
    return {.x = scaled(col_x, transform.scale.x),
            .y = scaled(col_y, transform.scale.y),
            .z = scaled(col_z, transform.scale.z),
            .origin = transform.position};
}

Quat quaternion(Vec3 rotation) {
    const Vec2 hx = cos_sin(to_float(rotation.x * real_t{0.5}));
    const Vec2 hy = cos_sin(to_float(rotation.y * real_t{0.5}));
    const Vec2 hz = cos_sin(to_float(rotation.z * real_t{0.5}));
    const Quat qx{.x = hx.y, .y = real_t{0}, .z = real_t{0}, .w = hx.x};
    const Quat qy{.x = real_t{0}, .y = hy.y, .z = real_t{0}, .w = hy.x};
    const Quat qz{.x = real_t{0}, .y = real_t{0}, .z = hz.y, .w = hz.x};
    return multiply(multiply(qy, qx), qz);
}

Affine3D rotation_basis(const Quat& q) {
    const real_t d = (q.x * q.x) + (q.y * q.y) + (q.z * q.z) + (q.w * q.w);
    if (d == real_t{0}) {
        return {};
    }
    const real_t s = real_t{2} / d;
    const real_t xs = q.x * s;
    const real_t ys = q.y * s;
    const real_t zs = q.z * s;
    const real_t wx = q.w * xs;
    const real_t wy = q.w * ys;
    const real_t wz = q.w * zs;
    const real_t xx = q.x * xs;
    const real_t xy = q.x * ys;
    const real_t xz = q.x * zs;
    const real_t yy = q.y * ys;
    const real_t yz = q.y * zs;
    const real_t zz = q.z * zs;
    return {.x = {real_t{1} - (yy + zz), xy + wz, xz - wy},
            .y = {xy - wz, real_t{1} - (xx + zz), yz + wx},
            .z = {xz + wy, yz - wx, real_t{1} - (xx + yy)},
            .origin = {}};
}

Vec3 euler(const Affine3D& rotation) {
    constexpr auto kEpsilon = static_cast<real_t>(0.00001);
    constexpr auto kHalfPi = static_cast<real_t>(1.57079632679489661923);
    const auto asin = [](real_t v) -> real_t {
        return slash::atan2(to_float(v),
                            to_float(std::sqrt(std::max(real_t{0}, real_t{1} - (v * v)))));
    };
    const real_t m12 = rotation.z.y;
    if (m12 >= real_t{1} - kEpsilon) {
        return {-kHalfPi, -slash::atan2(to_float(rotation.y.x), to_float(rotation.x.x)), real_t{0}};
    }
    if (m12 <= -(real_t{1} - kEpsilon)) {
        return {kHalfPi, slash::atan2(to_float(rotation.y.x), to_float(rotation.x.x)), real_t{0}};
    }
    if (rotation.x.y == real_t{0} && rotation.y.x == real_t{0} && rotation.z.x == real_t{0} &&
        rotation.x.z == real_t{0} && rotation.x.x == real_t{1}) {
        return {slash::atan2(to_float(-m12), to_float(rotation.y.y)), real_t{0}, real_t{0}};
    }
    return {asin(-m12), slash::atan2(to_float(rotation.z.x), to_float(rotation.z.z)),
            slash::atan2(to_float(rotation.x.y), to_float(rotation.y.y))};
}

Quat nlerp(const Quat& a, const Quat& b, float weight) {
    const real_t d = (a.x * b.x) + (a.y * b.y) + (a.z * b.z) + (a.w * b.w);
    const real_t sign = d < real_t{0} ? real_t{-1} : real_t{1};
    const real_t w = weight;
    const real_t keep = real_t{1} - w;
    const real_t take = w * sign;
    const Quat q{.x = (a.x * keep) + (b.x * take),
                 .y = (a.y * keep) + (b.y * take),
                 .z = (a.z * keep) + (b.z * take),
                 .w = (a.w * keep) + (b.w * take)};
    const real_t length = std::sqrt((q.x * q.x) + (q.y * q.y) + (q.z * q.z) + (q.w * q.w));
    if (length == real_t{0}) {
        return b;
    }
    return {.x = q.x / length, .y = q.y / length, .z = q.z / length, .w = q.w / length};
}

Tree3D::Tree3D(const World& world) : world_(&world) {
    const auto& ecs = world.ecs();
    const std::vector<entt::entity> entities = made_order<Transform3D>(world);
    parents_ = link_parents<Transform3D>(world, entities);
    order_.reserve(entities.size());
    std::vector<entt::entity> stack;
    for (const entt::entity root : entities) {
        if (parents_.contains(root)) {
            continue;
        }
        stack.push_back(root);
        while (!stack.empty()) {
            const entt::entity entity = stack.back();
            stack.pop_back();
            order_.push_back(entity);
            for (const entt::entity child :
                 std::views::reverse(ecs.get<Transform3D>(entity).children)) {
                if (const auto found = parents_.find(child);
                    found != parents_.end() && found->second == entity) {
                    stack.push_back(child);
                }
            }
        }
    }
}

entt::entity Tree3D::parent(entt::entity entity) const {
    const auto found = parents_.find(entity);
    return found != parents_.end() ? found->second : entt::entity{entt::null};
}

entt::entity Tree3D::transform_parent(entt::entity entity) const {
    const entt::entity up = parent(entity);
    if (up == entt::null || world_->ecs().get<Transform3D>(entity).top_level) {
        return entt::null;
    }
    return up;
}

Affine3D Tree3D::global(entt::entity entity) const {
    if (const auto cached = global_cache_.find(entity); cached != global_cache_.end()) {
        return cached->second;
    }
    const auto* own = world_->valid(entity) ? world_->ecs().try_get<Transform3D>(entity) : nullptr;
    if (own == nullptr) {
        return {};
    }
    const Affine3D local = affine(*own);
    const entt::entity up = own->top_level ? entt::entity{entt::null} : parent(entity);
    const Affine3D result = up == entt::null ? local : (global(up) * local);
    global_cache_.emplace(entity, result);
    return result;
}

Affine3D Tree3D::global(entt::entity entity, const Locals& locals) const {
    const auto* own = world_->valid(entity) ? world_->ecs().try_get<Transform3D>(entity) : nullptr;
    if (own == nullptr) {
        return {};
    }
    const auto replaced = locals.find(entity);
    const Affine3D local = replaced != locals.end() ? replaced->second : affine(*own);
    const entt::entity up = own->top_level ? entt::entity{entt::null} : parent(entity);
    if (up == entt::null) {
        return local;
    }
    return global(up, locals) * local;
}

bool Tree3D::visible(entt::entity entity) const {
    const auto& ecs = world_->ecs();
    for (std::size_t steps = 0; entity != entt::null && steps <= parents_.size(); ++steps) {
        const auto* own = world_->valid(entity) ? ecs.try_get<Transform3D>(entity) : nullptr;
        if (own == nullptr) {
            return true;
        }
        if (!own->visible) {
            return false;
        }
        entity = parent(entity);
    }
    return true;
}

Affine3D orthonormalized(Affine3D transform) {
    const auto normalized = [](Vec3 v) {
        const real_t length = std::sqrt(dot(v, v));
        return length == real_t{0} ? v : scaled(v, real_t{1} / length);
    };
    transform.x = normalized(transform.x);
    transform.y = normalized(transform.y - scaled(transform.x, dot(transform.x, transform.y)));
    transform.z = normalized(transform.z - scaled(transform.x, dot(transform.x, transform.z)) -
                             scaled(transform.y, dot(transform.y, transform.z)));
    return transform;
}

Affine3D looking_at(Vec3 target, Vec3 up) {
    const auto normalized = [](Vec3 v) {
        const real_t l = dot(v, v);
        return l == real_t{0} ? Vec3{} : scaled(v, real_t{1} / std::sqrt(l));
    };
    const auto is_zero_approx = [](Vec3 v) {
        constexpr auto kEpsilon = static_cast<real_t>(0.00001);
        return std::abs(v.x) < kEpsilon && std::abs(v.y) < kEpsilon && std::abs(v.z) < kEpsilon;
    };
    const Vec3 z = scaled(normalized(target), real_t{-1});
    Vec3 x = cross(up, z);
    if (is_zero_approx(x)) {
        const bool right = std::abs(up.x) <= std::abs(up.y) && std::abs(up.x) <= std::abs(up.z);
        x = normalized(cross(up, right ? Vec3{real_t{1}, real_t{0}, real_t{0}}
                                       : Vec3{real_t{0}, real_t{1}, real_t{0}}));
    }
    x = normalized(x);
    return {.x = x, .y = cross(z, x), .z = z, .origin = {}};
}

entt::entity current_camera(const World& world, const Tree3D& tree) {
    const auto& ecs = world.ecs();
    entt::entity first = entt::null;
    for (const entt::entity entity : tree.order()) {
        if (const auto* camera = ecs.try_get<Camera3D>(entity); camera != nullptr) {
            if (camera->current) {
                return entity;
            }
            if (first == entt::null) {
                first = entity;
            }
        }
    }
    std::vector<entt::entity> loose;
    for (const entt::entity entity : ecs.view<const Camera3D>()) {
        if (!ecs.all_of<Transform3D>(entity)) {
            loose.push_back(entity);
        }
    }
    std::ranges::sort(loose, {}, [](entt::entity entity) { return entt::to_entity(entity); });
    for (const entt::entity entity : loose) {
        if (ecs.get<const Camera3D>(entity).current) {
            return entity;
        }
        if (first == entt::null) {
            first = entity;
        }
    }
    return first;
}

}
