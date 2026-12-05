#pragma once

#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/tree3d.hpp"

#include <cstddef>
#include <memory>
#include <span>

// Hierarchical LODs: far away, a group of models draws as one coarse stand-in made of them all,
// which VisibilityRange3D swaps in for them (hlod.build).
namespace slash::scene3d {

// A model to merge and where it is in the world: its entity's global transform.
struct HlodSource {
    std::shared_ptr<const Model> model;
    world::Affine3D place;
};

struct Hlod {
    // One mesh, a surface per material, around center: the middle of the sources' bounds.
    Model model;
    Vec3 center;
    Bounds bounds; // in the world
    std::size_t source_triangles = 0;
    std::size_t triangles = 0;
};

// Merges models into one stand-in. Each surface of each source goes in at the finest of its LODs
// with at most detail (0 to 1) times its triangles, or its coarsest, placed where its source and
// its part put it, mirrored parts turned back to face out. Surfaces whose materials are the same
// merge into one; images go in once per source model, or once per file. Parts a skin deforms are
// left out.
[[nodiscard]] Result<Hlod> build_hlod(std::span<const HlodSource> sources, float detail);

} // namespace slash::scene3d
