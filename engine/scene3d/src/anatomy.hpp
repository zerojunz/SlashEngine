#pragma once

// A character's anatomy (slash/world/flesh.hpp) as meshes on its rig, for its model's
// "::skeleton" and "::muscles" forms (src/character.cpp).

#include "rig_builder.hpp"

#include "slash/world/flesh.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

namespace slash::scene3d::rig {

// Smoothstep from from to to, which may be either way round.
static inline real_t ramp(real_t from, real_t to, real_t x) {
    const real_t t = std::clamp<real_t>((x - from) / (to - from), 0.0F, 1.0F);
    return t * t * (3.0F - (2.0F * t));
}

// The index of the bone of that name, or 0 when there is none.
inline std::size_t bone_index(const std::vector<Bone>& bones, std::string_view name) {
    for (std::size_t i = 0; i < bones.size(); ++i) {
        if (bones[i].name == name) {
            return i;
        }
    }
    return 0;
}

// Adds the anatomy's bones, drawn "bone", and with muscles its muscles, "muscle" with their
// tendons "tendon", each moved by the rig's bones of its name.
void add_anatomy(const world::Anatomy& anatomy, const std::vector<Bone>& bones, Builder& out,
                 bool muscles);

} // namespace slash::scene3d::rig
