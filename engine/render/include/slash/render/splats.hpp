#pragma once

#include "slash/core/result.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

struct GaussianSplats {
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 3>> scales;
    std::vector<std::array<float, 4>> rotations;
    std::vector<float> opacities;
    std::uint32_t sh_degree = 0;
    std::vector<float> sh;

    [[nodiscard]] std::size_t size() const noexcept { return positions.size(); }
    [[nodiscard]] std::uint32_t coefficients() const noexcept {
        return (sh_degree + 1) * (sh_degree + 1);
    }
};

[[nodiscard]] Result<GaussianSplats> read_splat_ply(std::string_view bytes);

[[nodiscard]] std::string write_splat_ply(const GaussianSplats& splats);

struct SplatCloud3D {
    std::shared_ptr<const GaussianSplats> splats;
    std::array<float, 16> transform{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                    0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    std::uint32_t sh_degree = 3;
    float opacity = 1.0F;
};

struct Splats3D {
    std::vector<SplatCloud3D> clouds;
};

}
