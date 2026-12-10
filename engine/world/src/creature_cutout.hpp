#pragma once

// What the character_2d system calls to keep Creature2Ds' cut-outs as it keeps Character2Ds'
// (src/creature.cpp).

#include "slash/world/world.hpp"

#include <string>
#include <string_view>

namespace slash::world::detail {

// The ID of the entity that holds a cut-out's bone: the owner's, an underscore and the bone's
// name, cut to 64 characters.
inline std::string bone_entity_id(std::string_view owner, std::string_view bone) {
    std::string id(owner);
    id += '_';
    id += bone;
    if (id.size() > 64) {
        id.resize(64);
    }
    return id;
}

// Gives the world the state creatures' cut-outs keep, once.
void prepare_creature_cutouts(World& world);
// Makes each Creature2D's bone children, or makes them again when its recipe changes, and
// mirrors it by its flip_h.
void keep_creature_cutouts(World& world);

} // namespace slash::world::detail
