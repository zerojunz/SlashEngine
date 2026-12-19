#pragma once

#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/tree3d.hpp"

#include <cstddef>
#include <memory>
#include <span>

namespace slash::scene3d {

struct HlodSource {
    std::shared_ptr<const Model> model;
    world::Affine3D place;
};

struct Hlod {
    Model model;
    Vec3 center;
    Bounds bounds;
    std::size_t source_triangles = 0;
    std::size_t triangles = 0;
};

[[nodiscard]] Result<Hlod> build_hlod(std::span<const HlodSource> sources, float detail);

}
