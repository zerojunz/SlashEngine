#include "slash/core/math.hpp"

#include <cmath>
#include <limits>
#include <numbers>

namespace slash {

Vec2f cos_sin(float radians) {
    if (!std::isfinite(radians)) {
        return {1.0F, 0.0F};
    }
    constexpr double kQuarter = std::numbers::pi / 2.0;
    constexpr double kExactReduction = 1e15;
    double r = 0.0;
    int quadrant = 0;
    if (std::fabs(radians) > kExactReduction) {
        int quarters = 0;
        r = std::remquo(static_cast<double>(radians), kQuarter, &quarters);
        quadrant = ((quarters % 4) + 4) % 4;
    } else {
        const double quarters = std::nearbyint(static_cast<double>(radians) / kQuarter);
        r = static_cast<double>(radians) - (quarters * kQuarter);
        quadrant = static_cast<int>(std::fmod(quarters, 4.0) + 4.0) % 4;
    }
    const double r2 = r * r;
    const double s =
        r * (1.0 +
             (r2 * (-1.0 / 6.0 + (r2 * (1.0 / 120.0 + (r2 * (-1.0 / 5040.0 + (r2 / 362880.0))))))));
    const double c =
        1.0 +
        (r2 * (-0.5 + (r2 * (1.0 / 24.0 +
                             (r2 * (-1.0 / 720.0 + (r2 * (1.0 / 40320.0 - (r2 / 3628800.0)))))))));
    const auto fc = static_cast<float>(c);
    const auto fs = static_cast<float>(s);
    switch (quadrant) {
    case 1:
        return {-fs, fc};
    case 2:
        return {-fc, -fs};
    case 3:
        return {fs, -fc};
    default:
        return {fc, fs};
    }
}

float atan2(float y, float x) {
    if (std::isnan(x) || std::isnan(y)) {
        return 0.0F;
    }
    const double dx = x;
    const double dy = y;
    const double ax = std::fabs(dx);
    const double ay = std::fabs(dy);
    if (ax == 0.0 && ay == 0.0) {
        return 0.0F;
    }
    if (std::isinf(ax) || std::isinf(ay)) {
        const double fx = std::copysign(std::isinf(ax) ? 1.0 : 0.0, dx);
        const double fy = std::copysign(std::isinf(ay) ? 1.0 : 0.0, dy);
        return atan2(static_cast<float>(fy), static_cast<float>(fx));
    }
    const bool steep = ay > ax;
    const double t = steep ? ax / ay : ay / ax;
    double u = t;
    for (int i = 0; i < 2; ++i) {
        u = u / (1.0 + std::sqrt(1.0 + (u * u)));
    }
    const double u2 = u * u;
    double series = 1.0 / 17.0;
    for (int k = 15; k >= 1; k -= 2) {
        series = (1.0 / static_cast<double>(k)) - (u2 * series);
    }
    double angle = 4.0 * u * series;
    if (steep) {
        angle = (std::numbers::pi / 2.0) - angle;
    }
    if (dx < 0.0) {
        angle = std::numbers::pi - angle;
    }
    return static_cast<float>(std::copysign(angle, dy));
}

float exp(float x) {
    if (std::isnan(x)) {
        return x;
    }
    constexpr double kMax = 89.0;
    constexpr double kMin = -104.0;
    const double dx = x;
    if (dx > kMax) {
        return std::numeric_limits<float>::infinity();
    }
    if (dx < kMin) {
        return 0.0F;
    }
    const double k = std::nearbyint(dx / std::numbers::ln2);
    const double r = dx - (k * std::numbers::ln2);
    double series = 1.0;
    for (int n = 14; n >= 1; --n) {
        series = 1.0 + (r * series / static_cast<double>(n));
    }
    return static_cast<float>(std::ldexp(series, static_cast<int>(k)));
}

float ln(float x) {
    if (std::isnan(x) || x < 0.0F) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    if (x == 0.0F) {
        return -std::numeric_limits<float>::infinity();
    }
    if (std::isinf(x)) {
        return x;
    }
    int e = 0;
    double m = std::frexp(static_cast<double>(x), &e);
    if (m < std::numbers::sqrt2 / 2.0) {
        m *= 2.0;
        --e;
    }
    const double s = (m - 1.0) / (m + 1.0);
    const double s2 = s * s;
    double series = 1.0 / 25.0;
    for (int k = 23; k >= 1; k -= 2) {
        series = (1.0 / static_cast<double>(k)) + (s2 * series);
    }
    return static_cast<float>((2.0 * s * series) + (static_cast<double>(e) * std::numbers::ln2));
}

}
