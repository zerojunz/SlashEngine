// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"

#include <cstdint>
#include <entt/entity/entity.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace slash::world {

class World;

struct Affine2D {
    Vec2 x{1.0F, 0.0F};
    Vec2 y{0.0F, 1.0F};
    Vec2 origin;

    [[nodiscard]] Vec2 apply(Vec2 p) const;
    [[nodiscard]] Affine2D operator*(const Affine2D& o) const;
    [[nodiscard]] Affine2D inverse() const;

    friend bool operator==(const Affine2D&, const Affine2D&) = default;
};

[[nodiscard]] Affine2D affine(const Transform2D& transform);
[[nodiscard]] Transform2D parts(const Affine2D& matrix);

class Tree2D {
public:
    explicit Tree2D(const World& world);

    [[nodiscard]] entt::entity parent(entt::entity entity) const;
    [[nodiscard]] entt::entity transform_parent(entt::entity entity) const;
    [[nodiscard]] bool nested() const { return !parents_.empty(); }
    [[nodiscard]] Transform2D global(entt::entity entity) const;
    [[nodiscard]] Affine2D global_affine(entt::entity entity) const;
    void set_global_position(World& world, entt::entity entity, Vec2 position) const;
    void set_global_rotation(World& world, entt::entity entity, float rotation) const;
    [[nodiscard]] std::uint64_t draw_key(entt::entity entity) const;

private:
    const World* world_;
    std::unordered_map<entt::entity, entt::entity> parents_;
    std::unordered_map<entt::entity, std::uint64_t> keys_;
};

struct TreeProblem {
    std::string path;
    std::string message;
};
[[nodiscard]] std::vector<TreeProblem> check_tree(const World& world);

}
