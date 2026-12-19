#pragma once

#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <cstddef>
#include <optional>
#include <string>

namespace slash::scene3d {

struct CleanupOptions {
    std::string up{}; // NOLINT(readability-redundant-member-init)
    float scale = 0.0F;
    float height = 0.0F;
    std::optional<Vec3> pivot{}; // NOLINT(readability-redundant-member-init)
    std::size_t triangles = 0;
    bool uvs = false;
    bool replace_uvs = false;
    std::string collision{}; // NOLINT(readability-redundant-member-init)
    std::size_t max_hulls = 0;
    float delight = 0.0F;
    ModelReader read{}; // NOLINT(readability-redundant-member-init)
};

struct CleanupReport {
    std::size_t triangles_before = 0;
    std::size_t triangles = 0;
    Bounds bounds_before;
    std::size_t unwrapped = 0;
    std::size_t shared = 0;
    std::size_t collision = 0;
    std::size_t delit = 0;
    std::optional<Vec3> light{}; // NOLINT(readability-redundant-member-init)
};

struct DelightReport {
    std::size_t textures = 0;
    std::optional<Vec3> light{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] Result<DelightReport> delight_textures(Model& model, const ModelReader& read,
                                                     float strength = 1.0F);

[[nodiscard]] Result<CleanupReport> cleanup_model(Model& model, const CleanupOptions& options);

}
