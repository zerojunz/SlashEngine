// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"

#include <array>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <unordered_map>
#include <vector>

namespace slash::world {

class World;

struct Affine3D {
    Vec3 x{1.0F, 0.0F, 0.0F};
    Vec3 y{0.0F, 1.0F, 0.0F};
    Vec3 z{0.0F, 0.0F, 1.0F};
    Vec3 origin;

    [[nodiscard]] Vec3 apply(Vec3 p) const;
    [[nodiscard]] Vec3 basis(Vec3 v) const;
    [[nodiscard]] Affine3D operator*(const Affine3D& o) const;
    [[nodiscard]] Affine3D inverse() const;
    [[nodiscard]] std::array<float, 16> matrix() const;

    friend bool operator==(const Affine3D&, const Affine3D&) = default;
};

[[nodiscard]] Affine3D affine(const Transform3D& transform);

[[nodiscard]] Quat quaternion(Vec3 rotation);
[[nodiscard]] Affine3D rotation_basis(const Quat& q);
[[nodiscard]] Vec3 euler(const Affine3D& rotation);
[[nodiscard]] Quat nlerp(const Quat& a, const Quat& b, float weight);

class Tree3D {
public:
    explicit Tree3D(const World& world);

    [[nodiscard]] entt::entity parent(entt::entity entity) const;
    [[nodiscard]] entt::entity transform_parent(entt::entity entity) const;
    [[nodiscard]] Affine3D global(entt::entity entity) const;
    using Locals = std::unordered_map<entt::entity, Affine3D>;
    [[nodiscard]] Affine3D global(entt::entity entity, const Locals& locals) const;
    [[nodiscard]] bool visible(entt::entity entity) const;
    [[nodiscard]] const std::vector<entt::entity>& order() const { return order_; }

private:
    const World* world_;
    std::unordered_map<entt::entity, entt::entity> parents_;
    std::vector<entt::entity> order_;
    mutable std::unordered_map<entt::entity, Affine3D> global_cache_;
};

[[nodiscard]] Affine3D orthonormalized(Affine3D transform);

[[nodiscard]] Affine3D looking_at(Vec3 target, Vec3 up = {0.0F, 1.0F, 0.0F});

[[nodiscard]] entt::entity current_camera(const World& world, const Tree3D& tree);

}
