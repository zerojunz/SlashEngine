#pragma once

#include "slash/core/math.hpp"
#include "slash/render/device.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace slash::scene3d {

struct EyeShape {
    double radius_mm = 12.0;
    double cornea_radius_mm = 7.8;
    double iris_radius_mm = 6.0;
    double iris_depth_mm = 2.5;
    double limbus_mm = 0.5;
    int rings = 48;
    int segments = 64;
};

struct EyeParts {
    std::vector<render::Vertex3D> shell;
    std::vector<std::uint32_t> shell_indices;
    std::vector<render::Vertex3D> iris;
    std::vector<std::uint32_t> iris_indices;
};

struct EyeSphereFit {
    Vec3 center;
    real_t radius = static_cast<real_t>(0.012);
};

[[nodiscard]] EyeParts build_eye(const EyeShape& shape = {});

[[nodiscard]] EyeSphereFit fit_eye_sphere(std::span<const Vec3> points);

}
