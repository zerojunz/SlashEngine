#pragma once


#include "slash/world/world.hpp"

#include <string>
#include <string_view>

namespace slash::world::detail {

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

void prepare_creature_cutouts(World& world);
void keep_creature_cutouts(World& world);

}
