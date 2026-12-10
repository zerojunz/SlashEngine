#pragma once

// Small hashed values and a turn that several systems use.

#include "slash/core/hash.hpp"
#include "slash/core/math.hpp"

#include <cstdint>

namespace slash::world::detail {

// A whole number's value from 0 to 1, as PCG's output permutation of it with the seed.
static inline float lattice(std::int64_t at, std::uint32_t seed) {
    std::uint32_t state = (static_cast<std::uint32_t>(at) * 747796405U) + 2891336453U + seed;
    state ^= static_cast<std::uint32_t>(static_cast<std::uint64_t>(at) >> 32U) * 2654435761U;
    const std::uint32_t word = ((state >> ((state >> 28U) + 4U)) ^ state) * 277803737U;
    return static_cast<float>(((word >> 22U) ^ word) >> 8U) * (1.0F / 16777216.0F);
}

// A number from 0 to 1 from a hash.
static inline float unit(std::uint32_t h) {
    return static_cast<float>(lowbias32(h) >> 8U) * (1.0F / 16777216.0F);
}

// A vector turned by an angle.
static inline Vec2 rotated(Vec2 v, float angle) {
    const Vec2 cs = cos_sin(angle);
    return {(v.x * cs.x) - (v.y * cs.y), (v.x * cs.y) + (v.y * cs.x)};
}

} // namespace slash::world::detail
