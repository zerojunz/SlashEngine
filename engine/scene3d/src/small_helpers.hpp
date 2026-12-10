#pragma once

// Small conversions, vector and model helpers that several 3D sources need.

#include "slash/core/math.hpp"
#include "slash/scene3d/model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace slash::scene3d::detail {

// acos, which clamps.
static inline float acos_of(float x) {
    const float c = std::clamp(x, -1.0F, 1.0F);
    return slash::atan2(std::sqrt((1.0F - c) * (1.0F + c)), c);
}

// v at length 1; the zero vector stays zero.
static inline Vec3 normalized_or_zero(Vec3 v) {
    const float length = std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
    return length > 0.0F ? v * (1.0F / length) : Vec3{};
}

// The straight blend of two colors by t.
static inline Vec4 mix4(Vec4 a, Vec4 b, float t) {
    return {a.x + ((b.x - a.x) * t), a.y + ((b.y - a.y) * t), a.z + ((b.z - a.z) * t),
            a.w + ((b.w - a.w) * t)};
}

// A channel from 0 to 1 as a byte, rounded.
static inline std::uint8_t to_byte(float value) {
    return static_cast<std::uint8_t>(std::floor((std::clamp(value, 0.0F, 1.0F) * 255.0F) + 0.5F));
}

// A color's four channels as bytes.
static inline std::array<std::uint8_t, 4> bytes_of(Vec4 c) {
    return {to_byte(c.x), to_byte(c.y), to_byte(c.z), to_byte(c.w)};
}

// A rotation's four numbers as floats.
static inline std::array<float, 4> array_of(const Quat& q) {
    return {static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z),
            static_cast<float>(q.w)};
}

// A vector's three numbers as floats.
static inline std::array<float, 3> to_floats(Vec3 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

// Grows a box to hold a point.
static inline void grow(Bounds& box, Vec3 p) {
    box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y), std::min(box.min.z, p.z)};
    box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y), std::max(box.max.z, p.z)};
}

// Whether ancestor is above bone in the model, as Skeleton3D::is_bone_parent_of.
inline bool is_bone_parent_of(const Model& model, int bone, int ancestor) {
    for (int up = model.nodes[static_cast<std::size_t>(bone)].parent; up >= 0;
         up = model.nodes[static_cast<std::size_t>(up)].parent) {
        if (up == ancestor) {
            return true;
        }
    }
    return false;
}

} // namespace slash::scene3d::detail
