#pragma once

// NPC senses, after Unreal's AI Perception: each tick the perception system has every Perceiver see
// the PerceptionSources in front of it, near enough and (with line_of_sight) with no physics body
// in between, and hear the noises made since the last tick, near enough for their loudness. What
// it senses goes in its known list, remembered for its memory seconds after; an NpcAgent's brain
// gets it as the facts sees and hears, and go_to "$seen" and "$heard" walk to it (the npc system,
// src/npc.cpp). Gameplay code makes noises with make_noise, and agents with perception.noise.

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace slash::npc {

// A noise, heard by Perceivers within their hearing_range times its loudness.
struct Noise {
    Vec3 position{};                 // (x, y, 0) in 2D
    float loudness = 1.0F;           // 1 is heard as far as a Perceiver's hearing_range
    entt::entity maker = entt::null; // who made it, if anyone: not heard by itself
    std::string group{}; // NOLINT(readability-redundant-member-init): "" for its maker's group
    bool flat = false;   // a 2D noise, heard by 2D Perceivers only
};

// Makes a noise, which the perception system has Perceivers hear at its next tick.
void make_noise(world::World& world, const Noise& noise);

// The noises made since the perception system last ran.
[[nodiscard]] std::vector<Noise> pending_noises(world::World& world);

// Adds the perception system (priority 962, after navigation and before the npc system) to a world.
// npc::install does.
void install_perception(world::World& world);

// Whether a Perceiver would see an entity now, and if not why: what perception.check answers.
struct SightCheck {
    bool sees = false;
    // Why not: "" when it sees it, else one of "no Perceiver", "not a PerceptionSource",
    // "not visible", "group not noticed", "too far", "outside its sight angle", "blocked",
    // "not in the same 2D or 3D world", "no place".
    std::string reason;
    real_t distance = 0.0F;
    float angle = 0.0F;                // degrees from its forward to the entity
    entt::entity blocker = entt::null; // what is in the way, when blocked
};
[[nodiscard]] SightCheck check_sight(world::World& world, entt::entity perceiver,
                                     entt::entity target);

// The most recent thing a Perceiver senses or remembers by a sense ("sight" or "hearing"), or
// null when it has none.
[[nodiscard]] const world::Perceived* latest(const world::Perceiver& perceiver,
                                             std::string_view sense);

} // namespace slash::npc
