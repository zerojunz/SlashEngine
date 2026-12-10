#pragma once

#include <cstdint>
#include <string_view>

namespace slash {

// FNV-1a over a text's bytes: 32 bits that are the same on every machine, for seeding random
// numbers from an entity's ID or a name.
[[nodiscard]] constexpr std::uint32_t fnv1a_32(std::string_view text) {
    std::uint32_t hash = 2166136261U;
    for (const char c : text) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 16777619U;
    }
    return hash;
}

// Mixes a number's bits so that numbers next to each other come out far apart (Chris Wellons's
// lowbias32), for making random numbers of counters, cells and seeds.
[[nodiscard]] constexpr std::uint32_t lowbias32(std::uint32_t x) {
    x ^= x >> 16U;
    x *= 0x7FEB352DU;
    x ^= x >> 15U;
    x *= 0x846CA68BU;
    x ^= x >> 16U;
    return x;
}

} // namespace slash
