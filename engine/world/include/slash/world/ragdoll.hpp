#pragma once


#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace slash::world {

struct RagdollBone {
    std::string shape = "capsule";
    float radius = 0.05F;
    float height = 0.3F;
    Vec3 size{0.1F, 0.1F, 0.1F};
    Vec3 offset;
    Vec3 rotation;
    float mass = 1.0F;
    std::string joint = "cone";
    Vec3 joint_rotation;
    float swing_span = 0.7853982F;
    float twist_span = 0.5235988F;
    float lower = -1.5707964F;
    float upper = 1.5707964F;
    std::string drive = "local";
    float stiffness = 0.0F;
    float damping = 0.0F;
    float strength = 1.0F;
    float max_acceleration = 0.0F;
    float pin = 0.0F;
    float pin_damping = 0.0F;
    float linear_damp = 0.0F;
    float angular_damp = 0.0F;
    std::string physics_material;

    friend bool operator==(const RagdollBone&, const RagdollBone&) = default;
};

struct RagdollBalance {
    std::string bone;
    float stiffness = 0.0F;
    float damping = 0.0F;
    float position_stiffness = 0.0F;
    float position_damping = 0.0F;
    float max_tilt = 0.7853982F;

    friend bool operator==(const RagdollBalance&, const RagdollBalance&) = default;
};

struct RagdollHit {
    float weaken = 0.5F;
    float spread = 0.5F;
    float recovery = 1.0F;
    float knockdown = 0.0F;

    friend bool operator==(const RagdollHit&, const RagdollHit&) = default;
};

struct RagdollGetUp {
    bool enabled = true;
    float settle_speed = 0.3F;
    float settle_time = 0.5F;
    std::string face_up;
    std::string face_down;
    float blend = 0.4F;
    Vec3 forward{0.0F, 0.0F, 1.0F};

    friend bool operator==(const RagdollGetUp&, const RagdollGetUp&) = default;
};

struct RagdollProfile {
    std::string model;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    bool self_collision = false;
    std::map<std::string, RagdollBone> bones;
    RagdollBalance balance;
    RagdollHit hit;
    RagdollGetUp get_up;

    friend bool operator==(const RagdollProfile&, const RagdollProfile&) = default;
};

[[nodiscard]] json::Value ragdoll_schema();
[[nodiscard]] json::Value merge_patch(const json::Value& base, const json::Value& patch);
[[nodiscard]] Result<RagdollProfile> parse_ragdoll(const json::Value& file,
                                                   const json::Value& overrides = {});
[[nodiscard]] bool is_ragdoll_path(std::string_view path);

}
