#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/flesh.hpp"
#include "slash/world/ragdoll.hpp"
#include "slash/world/world.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slash::physics2d {

void add_ragdoll_systems(world::World& world);

[[nodiscard]] Result<world::RagdollProfile> ragdoll_profile(const world::World& world,
                                                            entt::entity entity);

[[nodiscard]] std::map<std::string, entt::entity> ragdoll_bones(const world::World& world,
                                                                entt::entity entity);

struct RagdollHitReport {
    std::string state;
    std::map<std::string, float> weakness;
    bool knocked_down = false;
};

[[nodiscard]] Result<RagdollHitReport> hit_ragdoll(world::World& world, entt::entity entity,
                                                   std::string_view bone, Vec2 impulse);

struct RagdollOptions {
    float mass = 70.0F;
    float stiffness = 400.0F;
    float damping = 40.0F;
    float pin = 200.0F;
    float pin_damping = 28.0F;
    float min_length = 0.0F;
    const world::Anatomy* anatomy = nullptr;
};

[[nodiscard]] Result<json::Value> generate_ragdoll(const world::World& world, entt::entity entity,
                                                   const RagdollOptions& options = {});

struct RagdollProblem {
    std::string path;
    std::string message;
};
[[nodiscard]] std::vector<RagdollProblem> check_ragdoll(const world::World& world,
                                                        entt::entity entity);
[[nodiscard]] std::vector<json::ValidationError>
check_ragdolls(const world::ComponentRegistry& components, const json::Value& scene,
               const world::FileReader& reader);

}
