#pragma once

#include "slash/core/math.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace slash::scene3d {

struct SurfaceHit {
    std::uint32_t triangle = 0;
    Vec3 barycentric;
    Vec3 point;
    double distance = 0.0;
};

class SurfaceTree {
public:
    SurfaceTree(std::span<const Vec3> positions, std::span<const std::uint32_t> indices);

    [[nodiscard]] std::optional<SurfaceHit>
    closest(Vec3 p, double max_distance = std::numeric_limits<double>::infinity()) const;

    [[nodiscard]] std::optional<SurfaceHit>
    ray(Vec3 origin, Vec3 direction,
        double max_distance = std::numeric_limits<double>::infinity()) const;

private:
    struct Node {
        double min[3] = {0.0, 0.0, 0.0};
        double max[3] = {0.0, 0.0, 0.0};
        std::uint32_t left = 0;
        std::uint32_t right = 0;
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };

    std::uint32_t build(std::uint32_t begin, std::uint32_t end);

    std::vector<Vec3> positions_;
    std::vector<std::uint32_t> indices_;
    std::vector<std::uint32_t> order_;
    std::vector<Node> nodes_;
};

}
