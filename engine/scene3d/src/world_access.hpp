#pragma once

// What the 3D modules read of a world: its entities in order, trees, files and registry.

#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d::detail {

// The entities with a component in the order they were made.
template <typename T>
std::vector<entt::entity> made(const world::World& world) {
    std::vector<entt::entity> out;
    for (const entt::entity entity : world.ecs().view<const T>()) {
        out.push_back(entity);
    }
    std::ranges::sort(out, {}, [](entt::entity entity) { return entt::to_entity(entity); });
    return out;
}

// Whether entity is in the subtree under scope, or is scope (every entity for a null scope).
inline bool at_or_under(const world::Tree3D& tree, entt::entity entity, entt::entity scope) {
    if (scope == entt::null) {
        return true;
    }
    for (entt::entity at = entity; at != entt::null; at = tree.parent(at)) {
        if (at == scope) {
            return true;
        }
    }
    return false;
}

// The path of the model file an entity's Model3D names, or null when it names none.
inline const std::string* model_path(const world::World& world, entt::entity entity) {
    const auto* instance = world.ecs().try_get<const world::Model3D>(entity);
    if (instance == nullptr || instance->mesh.empty() || !is_model_path(instance->mesh)) {
        return nullptr;
    }
    return &instance->mesh;
}

// Reads a file through the world's file reader.
inline Result<std::string> read_file(const world::World& world, const std::string& path) {
    const world::FileReader& reader = world.file_reader();
    if (!reader) {
        return Error{.code = ErrorCode::NotFound, .message = "files can't be read here"};
    }
    auto bytes = reader(path);
    if (!bytes) {
        return Error{.code = bytes.error().code,
                     .message = "\"" + path + "\" could not be read: " + bytes.error().message};
    }
    return bytes;
}

// The engine's own components.
inline const world::ComponentRegistry& builtin_components() {
    static const std::unique_ptr<const world::ComponentRegistry> registry = [] {
        auto created = std::make_unique<world::ComponentRegistry>();
        world::register_builtin_components(*created);
        return std::unique_ptr<const world::ComponentRegistry>(std::move(created));
    }();
    return *registry;
}

// Whether a surface material is opaque (none counts as opaque).
inline bool opaque(const world::Surface3D* material) {
    return material == nullptr || material->transparency == "disabled";
}

} // namespace slash::scene3d::detail
