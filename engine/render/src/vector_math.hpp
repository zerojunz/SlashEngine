#pragma once

#include <array>
#include <cstddef>

namespace slash::render::detail {

using Float3 = std::array<float, 3>;
using Float4 = std::array<float, 4>;

// a + (b - a) * t.
static inline float lerp(float a, float b, float t) {
    return a + ((b - a) * t);
}

// lerp of each of the three components.
static inline Float3 lerp3(const Float3& a, const Float3& b, float t) {
    return {lerp(a[0], b[0], t), lerp(a[1], b[1], t), lerp(a[2], b[2], t)};
}

// lerp of each of the four components.
static inline Float4 lerp4(const Float4& a, const Float4& b, float t) {
    return {lerp(a[0], b[0], t), lerp(a[1], b[1], t), lerp(a[2], b[2], t), lerp(a[3], b[3], t)};
}

// The dot product of two four-component vectors.
static inline float dot4(const Float4& a, const Float4& b) {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]) + (a[3] * b[3]);
}

// The cross product of two three-component vectors.
static inline Float3 cross3(const Float3& a, const Float3& b) {
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]),
            (a[0] * b[1]) - (a[1] * b[0])};
}

// The 3x3 matrix whose rows are r, times the column c, as HLSL's mul(float3x3(r...), c).
static inline Float3 rows_times(const std::array<Float3, 3>& r, const Float3& c) {
    Float3 out{};
    for (std::size_t i = 0; i < 3; ++i) {
        out.at(i) = (r.at(i)[0] * c[0]) + (r.at(i)[1] * c[1]) + (r.at(i)[2] * c[2]);
    }
    return out;
}

// The row c times the 3x3 matrix whose rows are r, as HLSL's mul(c, float3x3(r...)).
static inline Float3 times_rows(const Float3& c, const std::array<Float3, 3>& r) {
    Float3 out{};
    for (std::size_t j = 0; j < 3; ++j) {
        out.at(j) = (c[0] * r[0].at(j)) + (c[1] * r[1].at(j)) + (c[2] * r[2].at(j));
    }
    return out;
}

} // namespace slash::render::detail
