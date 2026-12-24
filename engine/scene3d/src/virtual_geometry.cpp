
#include "slash/scene3d/virtual_geometry.hpp"

#include "slash/render/cluster_cull.hpp"

#include <algorithm>
#include <array>
#include <clusterlod.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <meshoptimizer.h>
#include <type_traits>
#include <utility>
#include <vector>

namespace slash::scene3d {

static_assert(sizeof(render::Vertex3D) == 60);
static_assert(sizeof(render::Vertex3D) % 4 == 0);
static_assert(std::is_standard_layout_v<render::Vertex3D>);
static_assert(std::is_trivially_copyable_v<render::Vertex3D>);
static_assert(offsetof(render::Vertex3D, position) == 0);
static_assert(offsetof(render::Vertex3D, normal) == 12);
static_assert(offsetof(render::Vertex3D, tangent) == 24);
static_assert(offsetof(render::Vertex3D, uv) == 40);
static_assert(offsetof(render::Vertex3D, rgba) == 48);
static_assert(offsetof(render::Vertex3D, uv2) == 52);

namespace {

constexpr float kNormalWeight = 0.5F;

ClusterBounds bounds_of(const clodBounds& bounds) {
    return {.center = {bounds.center[0], bounds.center[1], bounds.center[2]},
            .radius = bounds.radius,
            .error = bounds.error};
}

std::vector<unsigned char> open_edge_locks(const ModelSurface& surface,
                                           const std::vector<float>& positions) {
    std::vector<unsigned int> remap(surface.vertices.size());
    meshopt_generatePositionRemap(remap.data(), positions.data(), surface.vertices.size(),
                                  sizeof(float) * 3);
    std::map<std::pair<unsigned int, unsigned int>, int> edges;
    for (std::size_t t = 0; t + 2 < surface.indices.size(); t += 3) {
        for (std::size_t e = 0; e < 3; ++e) {
            unsigned int a = remap[surface.indices[t + e]];
            unsigned int b = remap[surface.indices[t + ((e + 1) % 3)]];
            if (b < a) {
                std::swap(a, b);
            }
            ++edges[{a, b}];
        }
    }
    std::vector<unsigned char> on_rim(surface.vertices.size(), 0);
    for (const auto& [edge, uses] : edges) {
        if (uses == 1) {
            on_rim[edge.first] = 1;
            on_rim[edge.second] = 1;
        }
    }
    std::vector<unsigned char> locks(surface.vertices.size(), 0);
    for (std::size_t i = 0; i < locks.size(); ++i) {
        locks[i] = on_rim[remap[i]] != 0 ? meshopt_SimplifyVertex_Lock : 0;
    }
    return locks;
}

void drop_folds(ClusterHierarchy& hierarchy) {
    std::map<int, std::vector<std::uint32_t>> made_by;
    for (std::size_t c = 0; c < hierarchy.clusters.size(); ++c) {
        if (hierarchy.clusters[c].refined >= 0) {
            made_by[hierarchy.clusters[c].refined].push_back(static_cast<std::uint32_t>(c));
        }
    }
    for (const auto& [refined, clusters] : made_by) {
        std::map<std::array<std::uint32_t, 3>, std::vector<std::pair<std::uint32_t, std::size_t>>>
            wound[2];
        for (const std::uint32_t c : clusters) {
            const std::vector<std::uint32_t>& indices = hierarchy.clusters[c].indices;
            for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
                std::array<std::uint32_t, 3> corners{indices[t], indices[t + 1], indices[t + 2]};
                std::ranges::rotate(corners, std::ranges::min_element(corners));
                const std::size_t way = corners[1] < corners[2] ? 0 : 1;
                if (way == 1) {
                    std::swap(corners[1], corners[2]);
                }
                wound[way][corners].emplace_back(c, t);
            }
        }
        std::map<std::uint32_t, std::vector<std::size_t>> dropped;
        for (auto& [corners, forward] : wound[0]) {
            const auto back = wound[1].find(corners);
            if (back == wound[1].end()) {
                continue;
            }
            const std::size_t pairs = std::min(forward.size(), back->second.size());
            for (std::size_t i = 0; i < pairs; ++i) {
                dropped[forward[i].first].push_back(forward[i].second);
                dropped[back->second[i].first].push_back(back->second[i].second);
            }
        }
        for (auto& [c, triangles] : dropped) {
            std::ranges::sort(triangles);
            std::vector<std::uint32_t>& indices = hierarchy.clusters[c].indices;
            std::vector<std::uint32_t> kept;
            kept.reserve(indices.size());
            std::size_t next = 0;
            for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
                if (next < triangles.size() && triangles[next] == t) {
                    ++next;
                    continue;
                }
                kept.insert(kept.end(), indices.begin() + static_cast<std::ptrdiff_t>(t),
                            indices.begin() + static_cast<std::ptrdiff_t>(t + 3));
            }
            indices = std::move(kept);
        }
    }
}

}

ClusterHierarchy build_cluster_hierarchy(const ModelSurface& surface,
                                         const ClusterSettings& settings) {
    ClusterHierarchy hierarchy;
    hierarchy.source_triangles = surface.indices.size() / 3;
    if (surface.indices.size() < 3 || surface.vertices.empty()) {
        return hierarchy;
    }
    const std::size_t max_triangles = std::clamp<std::size_t>(settings.max_triangles, 4, 256);
    clodConfig config = clodDefaultConfig(max_triangles);
    config.max_vertices = std::clamp<std::size_t>(settings.max_vertices, 3, 256);
    config.simplify_permissive = false;
    config.simplify_fallback_sloppy = false;

    std::vector<float> positions;
    std::vector<float> normals;
    positions.reserve(surface.vertices.size() * 3);
    normals.reserve(surface.vertices.size() * 3);
    for (const render::Vertex3D& vertex : surface.vertices) {
        positions.insert(positions.end(), vertex.position.begin(), vertex.position.end());
        normals.insert(normals.end(), vertex.normal.begin(), vertex.normal.end());
    }
    const std::array<float, 3> weights{kNormalWeight, kNormalWeight, kNormalWeight};
    const std::vector<unsigned char> locks = open_edge_locks(surface, positions);
    clodMesh mesh{};
    mesh.indices = surface.indices.data();
    mesh.index_count = surface.indices.size();
    mesh.vertex_count = surface.vertices.size();
    mesh.vertex_positions = positions.data();
    mesh.vertex_positions_stride = sizeof(float) * 3;
    mesh.vertex_attributes = normals.data();
    mesh.vertex_attributes_stride = sizeof(float) * 3;
    mesh.attribute_weights = weights.data();
    mesh.attribute_count = weights.size();
    mesh.vertex_lock = locks.data();

    clodBuild(
        config, mesh, [&](clodGroup group, const clodCluster* clusters, std::size_t count) -> int {
            const int id = static_cast<int>(hierarchy.groups.size());
            ClusterGroup made{
                .simplified = bounds_of(group.simplified), .depth = group.depth, .clusters = {}};
            for (std::size_t i = 0; i < count; ++i) {
                const clodCluster& from = clusters[i]; // NOLINT(*-pointer-arithmetic)
                made.clusters.push_back(static_cast<std::uint32_t>(hierarchy.clusters.size()));
                hierarchy.clusters.push_back(Cluster{
                    .vertices = {},
                    .indices = {from.indices, from.indices + from.index_count}, // NOLINT
                    .bounds = bounds_of(from.bounds),
                    .cone = {},
                    .refined = from.refined,
                    .group = id,
                    .depth = group.depth,
                });
                hierarchy.levels = std::max(hierarchy.levels, group.depth + 1);
            }
            hierarchy.groups.push_back(std::move(made));
            return id;
        });
    drop_folds(hierarchy);
    std::vector<unsigned int> turned;
    for (Cluster& cluster : hierarchy.clusters) {
        if (cluster.indices.size() < 3) {
            continue;
        }
        turned.assign(cluster.indices.begin(), cluster.indices.end());
        for (std::size_t t = 0; t + 2 < turned.size(); t += 3) {
            std::swap(turned[t + 1], turned[t + 2]);
        }
        const meshopt_Bounds cone =
            meshopt_computeClusterBounds(turned.data(), turned.size(), positions.data(),
                                         surface.vertices.size(), sizeof(float) * 3);
        cluster.bounds.center = {cone.center[0], cone.center[1], cone.center[2]};
        cluster.bounds.radius = cone.radius;
        cluster.cone = {.apex = {cone.cone_apex[0], cone.cone_apex[1], cone.cone_apex[2]},
                        .axis = {cone.cone_axis[0], cone.cone_axis[1], cone.cone_axis[2]},
                        .cutoff = cone.cone_cutoff};
    }
    return hierarchy;
}

float projected_error(const ClusterBounds& bounds, const ClusterView& view) {
    if (bounds.error == std::numeric_limits<float>::max()) {
        return bounds.error;
    }
    const Vec3f to{bounds.center.x - view.camera.x, bounds.center.y - view.camera.y,
                   bounds.center.z - view.camera.z};
    const float distance =
        (std::sqrt((to.x * to.x) + (to.y * to.y) + (to.z * to.z)) - bounds.radius) * view.scale;
    return bounds.error * view.scale / std::max(distance, view.near) * (view.projection * 0.5F) *
           view.height;
}

double hierarchy_mesh_extent(const ClusterHierarchy& hierarchy) noexcept {
    double extent = 0.0;
    const auto grow = [&](const Vec3f& p, float pad = 0.0F) {
        const double pad_d = std::max(static_cast<double>(pad), 0.0);
        for (const float c : {p.x, p.y, p.z}) {
            const double v = std::abs(static_cast<double>(c)) + pad_d;
            if (std::isfinite(v)) {
                extent = std::max(extent, v);
            }
        }
    };
    for (const ClusterGroup& group : hierarchy.groups) {
        grow(group.simplified.center, group.simplified.radius);
    }
    for (const Cluster& cluster : hierarchy.clusters) {
        grow(cluster.bounds.center, cluster.bounds.radius);
        grow(cluster.cone.apex);
    }
    return extent;
}

double cluster_mesh_extent(const Cluster& cluster) noexcept {
    double extent = 0.0;
    const auto grow = [&](const Vec3f& p, float pad = 0.0F) {
        const double pad_d = std::max(static_cast<double>(pad), 0.0);
        for (const float c : {p.x, p.y, p.z}) {
            const double v = std::abs(static_cast<double>(c)) + pad_d;
            if (std::isfinite(v)) {
                extent = std::max(extent, v);
            }
        }
    };
    grow(cluster.bounds.center, cluster.bounds.radius);
    grow(cluster.cone.apex);
    return extent;
}

ClusterCullParams prepare_culling_with_extent(double mesh_extent, const ClusterView& view,
                                              const ClusterCulling& culling) {
    ClusterCullParams out;
    out.camera = {view.camera.x, view.camera.y, view.camera.z};
    out.back_faces = culling.back_faces;
    const double max_extent = render::cluster_draw_max_extent(mesh_extent, out.camera);
    if (culling.planes.empty()) {
        if (culling.back_faces) {
            out.batches.push_back(render::make_cluster_fixed_params(
                out.camera, view.projection, view.height, view.near, view.threshold, view.scale,
                max_extent));
        }
        return out;
    }
    out.batches.reserve((culling.planes.size() + 5) / 6);
    for (std::size_t first = 0; first < culling.planes.size(); first += 6) {
        const std::size_t count = std::min<std::size_t>(6, culling.planes.size() - first);
        out.batches.push_back(render::make_cluster_fixed_params(
            out.camera, view.projection, view.height, view.near, view.threshold, view.scale,
            max_extent, std::span(culling.planes).subspan(first, count)));
    }
    return out;
}

std::vector<std::uint32_t> select_clusters(const ClusterHierarchy& hierarchy,
                                           const ClusterView& view) {
    const std::array<float, 3> camera{view.camera.x, view.camera.y, view.camera.z};
    const double max_extent =
        render::cluster_draw_max_extent(hierarchy_mesh_extent(hierarchy), camera);
    const render::ClusterFixedParams params = render::make_cluster_fixed_params(
        camera, view.projection, view.height, view.near, view.threshold, view.scale, max_extent);
    std::vector<bool> group_fine;
    group_fine.reserve(hierarchy.groups.size());
    for (const ClusterGroup& group : hierarchy.groups) {
        const ClusterBounds& b = group.simplified;
        group_fine.push_back(render::cluster_group_fine({b.center.x, b.center.y, b.center.z},
                                                        b.radius, b.error, camera, params));
    }
    std::vector<std::uint32_t> chosen;
    for (std::size_t i = 0; i < hierarchy.clusters.size(); ++i) {
        const Cluster& cluster = hierarchy.clusters[i];
        const bool coarse_enough =
            cluster.refined < 0 || group_fine.at(static_cast<std::size_t>(cluster.refined));
        const bool too_fine_to_drop =
            cluster.group >= 0 && !group_fine.at(static_cast<std::size_t>(cluster.group));
        if (coarse_enough && too_fine_to_drop) {
            chosen.push_back(static_cast<std::uint32_t>(i));
        }
    }
    return chosen;
}

ClusterCullParams prepare_cluster_culling(const ClusterHierarchy& hierarchy,
                                          const ClusterView& view, const ClusterCulling& culling) {
    return prepare_culling_with_extent(hierarchy_mesh_extent(hierarchy), view, culling);
}

bool cluster_culled(const Cluster& cluster, const ClusterCullParams& params) {
    const ClusterBounds& sphere = cluster.bounds;
    const ClusterCone& cone = cluster.cone;
    const std::array<float, 3> center{sphere.center.x, sphere.center.y, sphere.center.z};
    const std::array<float, 3> apex{cone.apex.x, cone.apex.y, cone.apex.z};
    const std::array<float, 3> axis{cone.axis.x, cone.axis.y, cone.axis.z};
    for (std::size_t i = 0; i < params.batches.size(); ++i) {
        const bool test_cone = params.back_faces && (i + 1 == params.batches.size());
        if (render::cluster_sphere_cone_culled(center, sphere.radius, apex, axis, cone.cutoff,
                                               params.camera, params.batches[i], test_cone)) {
            return true;
        }
    }
    return false;
}

bool cluster_culled(const Cluster& cluster, const ClusterView& view,
                    const ClusterCulling& culling) {
    const ClusterCullParams params =
        prepare_culling_with_extent(cluster_mesh_extent(cluster), view, culling);
    return cluster_culled(cluster, params);
}

ClusterGeometry cluster_geometry(const ClusterHierarchy& hierarchy,
                                 std::span<const std::uint32_t> clusters) {
    constexpr std::uint64_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    constexpr std::size_t kMaxSize = std::numeric_limits<std::size_t>::max();
    ClusterGeometry out;
    const std::size_t max_vertices = out.vertices.max_size();
    const std::size_t max_indices = out.indices.max_size();
    std::size_t total_vertices = 0;
    std::size_t total_indices = 0;
    for (const std::uint32_t c : clusters) {
        const Cluster& cluster = hierarchy.clusters.at(c);
        const std::size_t v = cluster.vertices.size();
        const std::size_t idx = cluster.indices.size();
        if (v > kMaxU32 || static_cast<std::uint64_t>(v) > kMaxU32 - total_vertices ||
            v > max_vertices - total_vertices || idx > kMaxSize - total_indices ||
            idx > max_indices - total_indices) {
            return {};
        }
        total_vertices += v;
        total_indices += idx;
    }
    if (clusters.size() > out.bases.max_size()) {
        return {};
    }
    out.vertices.reserve(total_vertices);
    out.indices.reserve(total_indices);
    out.bases.reserve(clusters.size());
    for (const std::uint32_t c : clusters) {
        const Cluster& cluster = hierarchy.clusters.at(c);
        const auto base = static_cast<std::uint32_t>(out.vertices.size());
        out.bases.push_back(base);
        out.vertices.insert(out.vertices.end(), cluster.vertices.begin(), cluster.vertices.end());
        for (const std::uint32_t local_index : cluster.indices) {
            if (local_index >= cluster.vertices.size()) {
                return {};
            }
            out.indices.push_back(base + local_index);
        }
    }
    return out;
}

std::vector<std::uint32_t> cluster_indices(const ClusterHierarchy& hierarchy,
                                           const std::vector<std::uint32_t>& clusters) {
    std::vector<std::uint32_t> indices;
    for (const std::uint32_t c : clusters) {
        const std::vector<std::uint32_t>& own = hierarchy.clusters.at(c).indices;
        indices.insert(indices.end(), own.begin(), own.end());
    }
    return indices;
}

}
