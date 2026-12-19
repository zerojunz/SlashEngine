#pragma once

namespace slash {

#if defined(SLASH_REAL_T_IS_DOUBLE)
using real_t = double;
#else
using real_t = float;
#endif

struct Vec2 {
    real_t x = 0.0F;
    real_t y = 0.0F;

    friend constexpr bool operator==(const Vec2&, const Vec2&) = default;
    friend constexpr Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Vec2 operator*(Vec2 v, real_t s) { return {v.x * s, v.y * s}; }
};

struct Vec2i {
    int x = 0;
    int y = 0;

    friend constexpr bool operator==(const Vec2i&, const Vec2i&) = default;
    friend constexpr Vec2i operator+(Vec2i a, Vec2i b) { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2i operator-(Vec2i a, Vec2i b) { return {a.x - b.x, a.y - b.y}; }
};

struct Vec3i {
    int x = 0;
    int y = 0;
    int z = 0;

    friend constexpr bool operator==(const Vec3i&, const Vec3i&) = default;
    friend constexpr Vec3i operator+(Vec3i a, Vec3i b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend constexpr Vec3i operator-(Vec3i a, Vec3i b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
};

struct Vec3 {
    real_t x = 0.0F;
    real_t y = 0.0F;
    real_t z = 0.0F;

    friend constexpr bool operator==(const Vec3&, const Vec3&) = default;
    friend constexpr Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend constexpr Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend constexpr Vec3 operator*(Vec3 v, real_t s) { return {v.x * s, v.y * s, v.z * s}; }
};

#if defined(SLASH_REAL_T_IS_DOUBLE)
struct Vec2f {
    float x = 0.0F;
    float y = 0.0F;

    friend constexpr bool operator==(const Vec2f&, const Vec2f&) = default;
    friend constexpr Vec2f operator+(Vec2f a, Vec2f b) { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2f operator-(Vec2f a, Vec2f b) { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Vec2f operator*(Vec2f v, float s) { return {v.x * s, v.y * s}; }
    constexpr operator Vec2() const { return {x, y}; } // NOLINT(google-explicit-constructor)
};

struct Vec3f {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;

    friend constexpr bool operator==(const Vec3f&, const Vec3f&) = default;
    friend constexpr Vec3f operator+(Vec3f a, Vec3f b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend constexpr Vec3f operator-(Vec3f a, Vec3f b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend constexpr Vec3f operator*(Vec3f v, float s) { return {v.x * s, v.y * s, v.z * s}; }
    constexpr operator Vec3() const { return {x, y, z}; } // NOLINT(google-explicit-constructor)
};

[[nodiscard]] constexpr Vec2f to_float(Vec2 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y)};
}
[[nodiscard]] constexpr Vec3f to_float(Vec3 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}
[[nodiscard]] constexpr float to_float(double v) {
    return static_cast<float>(v);
}
#else
using Vec2f = Vec2;
using Vec3f = Vec3;

[[nodiscard]] constexpr Vec2f to_float(Vec2 v) {
    return v;
}
[[nodiscard]] constexpr Vec3f to_float(Vec3 v) {
    return v;
}
[[nodiscard]] constexpr float to_float(float v) {
    return v;
}
#endif

struct Vec4 {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float w = 0.0F;

    friend constexpr bool operator==(const Vec4&, const Vec4&) = default;
};

struct Quat {
    real_t x = 0.0F;
    real_t y = 0.0F;
    real_t z = 0.0F;
    real_t w = 1.0F;

    friend constexpr bool operator==(const Quat&, const Quat&) = default;
};

[[nodiscard]] Vec2f cos_sin(float radians);
[[nodiscard]] float atan2(float y, float x);
[[nodiscard]] float exp(float x);
[[nodiscard]] float ln(float x);

}
