#pragma once

#include "slash/render/device.hpp"
#include "slash/render/splats.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::render::detail {

inline constexpr std::uint32_t kSplatTile = 16;

struct SplatFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Mat4 view_projection{};
    std::array<float, 3> camera{};
};

[[nodiscard]] std::vector<float> run_splats(const Splats3D& splats, const SplatFrame& frame,
                                            std::span<const float> depth, jobs::Pool* pool);

[[nodiscard]] std::array<float, 3> splat_color(const GaussianSplats& splats, std::size_t index,
                                               std::uint32_t degree,
                                               const std::array<float, 3>& direction);

}
