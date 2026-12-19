#pragma once

#include "slash/render/mesh.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/components.hpp"

#include <cstdint>
#include <entt/entity/entity.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace slash::scene3d {

struct SurfaceMaterial {
    std::optional<world::Surface3D> standard;
    std::string model_path;
    std::shared_ptr<const Model> model;
    int model_material = -1;
    entt::entity entity = entt::null;

    friend bool operator==(const SurfaceMaterial& a, const SurfaceMaterial& b) {
        return a.standard == b.standard && a.model == b.model &&
               a.model_material == b.model_material;
    }
};

struct MeshSurface {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    SurfaceMaterial material;
};

}
