#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/flesh.hpp"
#include "slash/world/ragdoll.hpp"
#include "slash/world/world.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

void add_ragdoll_system(world::World& world, ModelLoader load);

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
                                                   std::string_view bone, Vec3 impulse);

struct RagdollOptions {
    float mass = 70.0F;
    float stiffness = 400.0F;
    float damping = 40.0F;
    float pin = 200.0F;
    float pin_damping = 28.0F;
    float min_length = 0.0F;
    const world::Anatomy* anatomy = nullptr;
};

[[nodiscard]] Result<json::Value> generate_ragdoll(const Model& model,
                                                   const RagdollOptions& options = {});

struct RagdollProblem {
    std::string path;
    std::string message;
};
[[nodiscard]] std::vector<RagdollProblem> check_ragdoll(const world::World& world,
                                                        entt::entity entity, const Model* model);

}
