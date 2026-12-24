#pragma once

#include "slash/core/math.hpp"
#include "slash/render/cluster_cull.hpp"
#include "slash/scene3d/model.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::scene3d {

struct ClusterBounds {
    Vec3f center;
    float radius = 0.0F;
    float error = 0.0F;
};

struct ClusterCone {
    Vec3f apex;
    Vec3f axis;
    float cutoff = 1.0F;
};

struct Cluster {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    ClusterBounds bounds;
    ClusterCone cone;
    int refined = -1;
    int group = -1;
    int depth = 0;
};

struct ClusterGroup {
    ClusterBounds simplified;
    int depth = 0;
    std::vector<std::uint32_t> clusters;
};

struct ClusterHierarchy {
    std::vector<Cluster> clusters;
    std::vector<ClusterGroup> groups;
    std::size_t source_triangles = 0;
    int levels = 0;
};

struct ClusterSettings {
    std::size_t max_triangles = 128;
    std::size_t max_vertices = 128;
};

[[nodiscard]] ClusterHierarchy build_cluster_hierarchy(const ModelSurface& surface,
                                                       const ClusterSettings& settings = {});

struct ClusterView {
    Vec3f camera;
    float projection = 1.0F;
    float height = 1080.0F;
    float near = 0.05F;
    float threshold = 1.0F;
    float scale = 1.0F;
};

[[nodiscard]] float projected_error(const ClusterBounds& bounds, const ClusterView& view);

[[nodiscard]] std::vector<std::uint32_t> select_clusters(const ClusterHierarchy& hierarchy,
                                                         const ClusterView& view);

struct ClusterCulling {
    std::vector<std::array<float, 4>> planes;
    bool back_faces = false;
};

struct ClusterCullParams {
    std::array<float, 3> camera{};
    std::vector<render::ClusterFixedParams> batches;
    bool back_faces = false;
};

[[nodiscard]] ClusterCullParams prepare_cluster_culling(const ClusterHierarchy& hierarchy,
                                                        const ClusterView& view,
                                                        const ClusterCulling& culling);

[[nodiscard]] bool cluster_culled(const Cluster& cluster, const ClusterCullParams& params);

[[nodiscard]] bool cluster_culled(const Cluster& cluster, const ClusterView& view,
                                  const ClusterCulling& culling);

struct ClusterGeometry {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> bases;
};

[[nodiscard]] ClusterGeometry cluster_geometry(const ClusterHierarchy& hierarchy,
                                               std::span<const std::uint32_t> clusters);

[[nodiscard]] std::vector<std::uint32_t>
cluster_indices(const ClusterHierarchy& hierarchy, const std::vector<std::uint32_t>& clusters);

}
