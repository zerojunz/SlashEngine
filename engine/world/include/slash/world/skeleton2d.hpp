#pragma once

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace slash::world {

class World;

struct SkeletonBone2D {
    entt::entity entity{entt::null};
    entt::entity parent{entt::null};
    Affine2D rest;
    Affine2D pose;
    Vec2 tip;
};

[[nodiscard]] std::vector<SkeletonBone2D> skeleton_bones_2d(const World& world, const Tree2D& tree,
                                                            entt::entity skeleton);

struct Skin2D {
    std::vector<Vec2> points;
    std::string path;
    std::string problem;
};

[[nodiscard]] std::optional<Skin2D> skin_2d(const World& world, const Tree2D& tree,
                                            entt::entity polygon, std::span<const Vec2> points);

std::size_t set_rest_2d(World& world, entt::entity skeleton);

[[nodiscard]] std::vector<BoneWeights2D> auto_weights_2d(const World& world, const Tree2D& tree,
                                                         entt::entity skeleton,
                                                         entt::entity polygon,
                                                         int bones_per_point = 2);

}
