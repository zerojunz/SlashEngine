#pragma once

// What the character_2d system calls to keep Creature2Ds' cut-outs as it keeps Character2Ds'
// (src/creature.cpp).

#include "slash/world/world.hpp"

#include <string>
#include <string_view>

namespace slash::world::detail {

// The ID of the entity that holds a cut-out's bone: the owner's, an underscore and the bone's
// name, its last part (what follows the instances an instanced owner's ID names) cut to the 64
// characters an ID holds.
inline std::string bone_entity_id(std::string_view owner, std::string_view bone) {
    std::string id(owner);
    id += '_';
    id += bone;
    const std::size_t slash = id.rfind('/');
    const std::size_t start = slash == std::string::npos ? 0 : slash + 1;
    if (id.size() - start > 64) {
        id.resize(start + 64);
    }
    return id;
}

// Gives the world the state creatures' cut-outs keep, once.
void prepare_creature_cutouts(World& world);
// Makes each Creature2D's bone children, or makes them again when its recipe changes, and
// mirrors it by its flip_h.
void keep_creature_cutouts(World& world);

} // namespace slash::world::detail
