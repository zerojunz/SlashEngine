#pragma once


#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace slash::npc {

struct Noise {
    Vec3 position{};
    float loudness = 1.0F;
    entt::entity maker = entt::null;
    std::string group{}; // NOLINT(readability-redundant-member-init): "" for its maker's group
    bool flat = false;
};

void make_noise(world::World& world, const Noise& noise);

[[nodiscard]] std::vector<Noise> pending_noises(world::World& world);

void install_perception(world::World& world);

struct SightCheck {
    bool sees = false;
    std::string reason;
    real_t distance = 0.0F;
    float angle = 0.0F;
    entt::entity blocker = entt::null;
};
[[nodiscard]] SightCheck check_sight(world::World& world, entt::entity perceiver,
                                     entt::entity target);

[[nodiscard]] const world::Perceived* latest(const world::Perceiver& perceiver,
                                             std::string_view sense);

}
