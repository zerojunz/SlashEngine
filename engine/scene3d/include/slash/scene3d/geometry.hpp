#pragma once

#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <cstddef>
#include <optional>

namespace slash::scene3d {

struct GeometryReport {
    std::size_t open_edges = 0;
    std::size_t holes = 0;
    std::size_t degenerate = 0;
    std::optional<float> texel_density;
};

[[nodiscard]] Result<GeometryReport> check_geometry(const Model& model, const ModelReader& read);

}
