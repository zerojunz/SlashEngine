// Virtualized geometry's cluster hierarchies: built once, then cut for a view so detail follows
// distance across one surface, with no cracks between parts drawn at different depths.

#include "gltf.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/scene3d/cluster_streaming.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/virtual_geometry.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scene3d = slash::scene3d;

namespace {

// A bumpy ground 40 meters square of 128 x 128 quads: plenty to simplify, with a rim that stays
// put (an open edge is locked). ripple is how high the bumps between
// corners go.
scene3d::ModelSurface bumpy_ground(float ripple_height = 0.02F) {
    slash::world::PlaneGeometry plane;
    plane.size = {40.0F, 40.0F};
    plane.subdivide_width = 127;
    plane.subdivide_depth = 127;
    scene3d::MeshData made = scene3d::make_mesh(scene3d::Primitive{plane}).value();
    scene3d::ModelSurface surface;
    surface.vertices = std::move(made.vertices);
    surface.indices = std::move(made.indices);
    for (slash::render::Vertex3D& vertex : surface.vertices) {
        const float x = vertex.position[0];
        const float z = vertex.position[2];
        // A smooth swell plus ripples, from integer steps so it is the same everywhere.
        const float swell = 1.5F * (1.0F - ((x * x) + (z * z)) / 800.0F);
        const int cx = static_cast<int>(std::lround(x * 3.2F));
        const int cz = static_cast<int>(std::lround(z * 3.2F));
        const float ripple =
            ripple_height * static_cast<float>(((((cx * 7) + (cz * 13)) % 5) + 5) % 5 - 2);
        vertex.position[1] = swell + ripple;
    }
    return surface;
}

using Corner = std::array<float, 3>;

// Each edge of the triangles, by its two corners' places, and how many triangles use it.
std::map<std::pair<Corner, Corner>, int> edges_of(const scene3d::ModelSurface& surface,
                                                  const std::vector<std::uint32_t>& indices) {
    std::map<std::pair<Corner, Corner>, int> edges;
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
        for (std::size_t e = 0; e < 3; ++e) {
            Corner a = surface.vertices.at(indices.at(t + e)).position;
            Corner b = surface.vertices.at(indices.at(t + ((e + 1) % 3))).position;
            if (b < a) {
                std::swap(a, b);
            }
            ++edges[{a, b}];
        }
    }
    return edges;
}

bool on_rim(const Corner& a, const Corner& b) {
    const auto at = [](float v) { return std::abs(std::abs(v) - 20.0F) < 1e-4F; };
    return (at(a[0]) && at(b[0]) && a[0] == b[0]) || (at(a[2]) && at(b[2]) && a[2] == b[2]);
}

// The area the triangles cover seen from above, which a cut must keep: 40 x 40.
double area_from_above(const scene3d::ModelSurface& surface,
                       const std::vector<std::uint32_t>& indices) {
    double area = 0.0;
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
        const Corner& a = surface.vertices.at(indices.at(t)).position;
        const Corner& b = surface.vertices.at(indices.at(t + 1)).position;
        const Corner& c = surface.vertices.at(indices.at(t + 2)).position;
        area +=
            std::abs(((static_cast<double>(b[0]) - a[0]) * (static_cast<double>(c[2]) - a[2])) -
                     ((static_cast<double>(c[0]) - a[0]) * (static_cast<double>(b[2]) - a[2]))) /
            2.0;
    }
    return area;
}

// The same, counting triangles wound the other way (folded over) as taking area away.
double signed_area_from_above(const scene3d::ModelSurface& surface,
                              const std::vector<std::uint32_t>& indices) {
    double area = 0.0;
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
        const Corner& a = surface.vertices.at(indices.at(t)).position;
        const Corner& b = surface.vertices.at(indices.at(t + 1)).position;
        const Corner& c = surface.vertices.at(indices.at(t + 2)).position;
        area += (((static_cast<double>(b[0]) - a[0]) * (static_cast<double>(c[2]) - a[2])) -
                 ((static_cast<double>(c[0]) - a[0]) * (static_cast<double>(b[2]) - a[2]))) /
                2.0;
    }
    return area;
}

scene3d::ClusterView view_from(float distance) {
    return {.camera = {0.0F, 5.0F, distance},
            .projection = 1.0F / std::tan(0.5F * 75.0F * 3.14159265F / 180.0F),
            .height = 720.0F,
            .near = 0.05F,
            .threshold = 1.0F,
            .scale = 1.0F};
}

// A surface as a glTF model.
std::string surface_gltf(const scene3d::ModelSurface& ground) {
    std::vector<float> positions;
    std::vector<float> normals;
    for (const slash::render::Vertex3D& vertex : ground.vertices) {
        positions.insert(positions.end(), vertex.position.begin(), vertex.position.end());
        normals.insert(normals.end(), vertex.normal.begin(), vertex.normal.end());
    }
    std::vector<std::uint16_t> indices;
    indices.reserve(ground.indices.size());
    // glTF's front faces wind counterclockwise, the engine's clockwise: each triangle turned.
    for (std::size_t t = 0; t + 2 < ground.indices.size(); t += 3) {
        for (const std::size_t k : {std::size_t{0}, std::size_t{2}, std::size_t{1}}) {
            indices.push_back(static_cast<std::uint16_t>(ground.indices.at(t + k)));
        }
    }
    slash::test::Gltf out;
    slash::json::Value primitive;
    primitive["attributes"]["POSITION"] = out.floats(positions, "VEC3");
    primitive["attributes"]["NORMAL"] = out.floats(normals, "VEC3");
    primitive["indices"] = out.indices(indices);
    slash::json::Value mesh;
    mesh["primitives"].push_back(std::move(primitive));
    out.document["meshes"].push_back(std::move(mesh));
    out.document["nodes"] = slash::test::gltf_json(R"([{"name": "Ground", "mesh": 0}])");
    out.document["scenes"] = slash::test::gltf_json(R"([{"nodes": [0]}])");
    out.document["scene"] = 0;
    return out.gltf();
}

// The bumpy ground as a glTF model.
std::string ground_gltf() {
    return surface_gltf(bumpy_ground());
}

// A ball 20 meters across, of 128 x 64 quads.
scene3d::ModelSurface big_ball() {
    slash::world::SphereGeometry ball;
    ball.radius = 10.0F;
    ball.height = 20.0F;
    ball.radial_segments = 128;
    ball.rings = 64;
    scene3d::MeshData made = scene3d::make_mesh(scene3d::Primitive{ball}).value();
    scene3d::ModelSurface out;
    out.vertices = std::move(made.vertices);
    out.indices = std::move(made.indices);
    return out;
}

} // namespace

TEST_CASE("a cluster hierarchy holds the surface's triangles, then coarser and coarser groups") {
    const scene3d::ModelSurface ground = bumpy_ground();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);
    CHECK(hierarchy.source_triangles == 128U * 128U * 2U);
    CHECK(hierarchy.levels > 3);

    std::size_t finest = 0;
    for (const scene3d::Cluster& cluster : hierarchy.clusters) {
        CHECK(cluster.indices.size() <= 128U * 3U);
        if (cluster.refined < 0) {
            finest += cluster.indices.size() / 3;
            CHECK(cluster.depth == 0);
        } else {
            // Errors only grow toward the coarse end, so a cut is well defined.
            const auto& refined = hierarchy.groups.at(static_cast<std::size_t>(cluster.refined));
            const auto& own = hierarchy.groups.at(static_cast<std::size_t>(cluster.group));
            CHECK(refined.simplified.error <= own.simplified.error);
            CHECK(refined.depth < cluster.depth);
        }
    }
    CHECK(finest == hierarchy.source_triangles);

    // The coarsest groups are never simplified further.
    const auto coarsest = std::ranges::count_if(hierarchy.groups, [](const auto& group) {
        return group.simplified.error == std::numeric_limits<float>::max();
    });
    CHECK(coarsest > 0);

    // The same surface makes the same hierarchy.
    const scene3d::ClusterHierarchy again = scene3d::build_cluster_hierarchy(ground);
    REQUIRE(again.clusters.size() == hierarchy.clusters.size());
    for (std::size_t i = 0; i < again.clusters.size(); ++i) {
        CHECK(again.clusters[i].indices == hierarchy.clusters[i].indices);
    }
}

TEST_CASE("a view's cut follows distance and covers the surface once, with no cracks") {
    const scene3d::ModelSurface ground = bumpy_ground();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);

    std::size_t last = std::numeric_limits<std::size_t>::max();
    for (const float distance : {0.0F, 30.0F, 120.0F, 600.0F, 5000.0F}) {
        CAPTURE(distance);
        const std::vector<std::uint32_t> cut =
            scene3d::select_clusters(hierarchy, view_from(distance));
        const std::vector<std::uint32_t> indices = scene3d::cluster_indices(hierarchy, cut);
        const std::size_t triangles = indices.size() / 3;
        CHECK(triangles <= last);
        last = triangles;

        // Seen from above, the cut covers the ground once, with no folds.
        CHECK(area_from_above(ground, indices) == doctest::Approx(1600.0).epsilon(1e-6));
        // Every edge inside the rim joins two triangles: parts drawn at different depths meet.
        for (const auto& [edge, uses] : edges_of(ground, indices)) {
            if (!on_rim(edge.first, edge.second)) {
                CHECK(uses == 2);
            }
        }
    }
    // Up close the ground draws with all its triangles; from far away with a few clusters.
    CHECK(scene3d::cluster_indices(hierarchy, scene3d::select_clusters(hierarchy, view_from(0.0F)))
              .size() >= ground.indices.size() / 2);
    CHECK(last < 2000U);

    // A view from above the near corner, allowing two pixels, draws that corner finer than the far
    // one: count the triangles by where their middles are.
    scene3d::ClusterView corner = view_from(0.0F);
    corner.camera = {-20.0F, 3.0F, -20.0F};
    corner.threshold = 2.0F;
    std::size_t near_triangles = 0;
    std::size_t far_triangles = 0;
    const std::vector<std::uint32_t> seen =
        scene3d::cluster_indices(hierarchy, scene3d::select_clusters(hierarchy, corner));
    for (std::size_t t = 0; t + 2 < seen.size(); t += 3) {
        float x = 0.0F;
        float z = 0.0F;
        for (std::size_t k = 0; k < 3; ++k) {
            x += ground.vertices.at(seen.at(t + k)).position[0];
            z += ground.vertices.at(seen.at(t + k)).position[2];
        }
        near_triangles += x < 0.0F && z < 0.0F ? 1 : 0;
        far_triangles += x > 0.0F && z > 0.0F ? 1 : 0;
    }
    CHECK(near_triangles > far_triangles * 2);
}

TEST_CASE("a jagged surface's hierarchy keeps no folds of a triangle over itself") {
    // Bumps as high as the quads are wide, where the simplifier can fold a triangle back over
    // another; those pairs are taken out, so cuts still cover the ground once.
    const scene3d::ModelSurface ground = bumpy_ground(0.15F);
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);
    std::map<std::array<std::uint32_t, 3>, int> wound;
    for (const scene3d::Cluster& cluster : hierarchy.clusters) {
        for (std::size_t t = 0; t + 2 < cluster.indices.size(); t += 3) {
            std::array<std::uint32_t, 3> corners{cluster.indices[t], cluster.indices[t + 1],
                                                 cluster.indices[t + 2]};
            std::ranges::rotate(corners, std::ranges::min_element(corners));
            const bool back = corners[2] < corners[1];
            if (back) {
                std::swap(corners[1], corners[2]);
            }
            // Clusters of one simplification share a refined group; one of each way is a fold.
            const int way = back ? 2 : 1;
            int& seen = wound[corners];
            CHECK((seen & (3 - way)) == 0);
            seen |= way;
        }
        wound.clear();
    }
    for (const float distance : {0.0F, 30.0F, 120.0F, 600.0F}) {
        CAPTURE(distance);
        const std::vector<std::uint32_t> indices = scene3d::cluster_indices(
            hierarchy, scene3d::select_clusters(hierarchy, view_from(distance)));
        CHECK(signed_area_from_above(ground, indices) == doctest::Approx(1600.0).epsilon(1e-6));
    }
}

TEST_CASE("a virtualized Model3D draws the clusters its distance needs") {
    // A world drawn at 320x320 through a camera at the origin looking down -z, the ground below.
    std::map<std::string, std::string, std::less<>> files{{"ground.gltf", ground_gltf()}};
    slash::asset::Assets assets{slash::asset::FileSource{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [&](std::string_view path) -> std::optional<slash::asset::FileStamp> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::nullopt;
            }
            return slash::asset::FileStamp{.modified = 1, .size = it->second.size()};
        }}};
    slash::world::ComponentRegistry components;
    slash::world::World world{components};
    slash::world::register_builtin_components(components);
    slash::canvas::install(world, assets);
    slash::ui::Settings ui;
    ui.viewport = {320.0F, 320.0F};
    slash::ui::set_settings(world, ui);
    const entt::entity camera = world.create("camera").value();
    world.ecs().emplace<slash::world::Transform3D>(camera);
    world.ecs().emplace<slash::world::Camera3D>(camera);
    const entt::entity ground = world.create("ground").value();
    world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
    world.ecs().emplace<slash::world::Model3D>(ground).mesh = "ground.gltf";

    const auto drawn = [&] {
        const auto captured = slash::canvas::capture(world, assets);
        REQUIRE(captured.ok());
        CHECK(captured.value().meshes == 1);
        return captured.value().clusters;
    };
    // Not virtualized, it draws as a model: no clusters.
    CHECK(drawn() == 0);
    world.ecs().get<slash::world::Model3D>(ground).virtualized = true;
    const std::size_t near = drawn();
    CHECK(near > 1);
    // Far away, the same ground is cut into fewer, coarser clusters.
    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -2000.0F};
    const std::size_t far = drawn();
    CHECK(far > 0);
    CHECK(far < near);
    // Brought back, it is cut as before.
    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
    CHECK(drawn() == near);
}

TEST_CASE("a cluster's cone faces its triangles' way and culls only clusters seen from behind") {
    slash::world::SphereGeometry ball;
    ball.radius = 2.0F;
    ball.height = 4.0F;
    ball.radial_segments = 128;
    ball.rings = 64;
    scene3d::MeshData made = scene3d::make_mesh(scene3d::Primitive{ball}).value();
    scene3d::ModelSurface sphere;
    sphere.vertices = std::move(made.vertices);
    sphere.indices = std::move(made.indices);
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    REQUIRE(hierarchy.clusters.size() > 8);

    using V = std::array<double, 3>;
    const auto position = [&](std::uint32_t index) {
        const auto& p = sphere.vertices.at(index).position;
        return V{p[0], p[1], p[2]};
    };
    const auto sub = [](const V& a, const V& b) {
        return V{a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    };
    const auto dot = [](const V& a, const V& b) {
        return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
    };
    const auto cross = [](const V& a, const V& b) {
        return V{(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]),
                 (a[0] * b[1]) - (a[1] * b[0])};
    };
    // A triangle's front, by the side its corners' normals take (so whichever way the engine
    // winds them).
    const auto front_of = [&](const std::vector<std::uint32_t>& indices, std::size_t t) {
        const V a = position(indices.at(t));
        const V n = cross(sub(position(indices.at(t + 1)), a), sub(position(indices.at(t + 2)), a));
        V normals{};
        for (std::size_t k = 0; k < 3; ++k) {
            const auto& from = sphere.vertices.at(indices.at(t + k)).normal;
            normals = {normals[0] + from[0], normals[1] + from[1], normals[2] + from[2]};
        }
        return dot(n, normals) >= 0.0 ? n : V{-n[0], -n[1], -n[2]};
    };

    // Each cone's axis leans the way its triangles face: out of the ball.
    std::size_t coned = 0;
    for (const scene3d::Cluster& cluster : hierarchy.clusters) {
        if (cluster.depth != 0 || cluster.cone.cutoff >= 1.0F) {
            continue;
        }
        ++coned;
        V facing{};
        for (std::size_t t = 0; t + 2 < cluster.indices.size(); t += 3) {
            const V front = front_of(cluster.indices, t);
            facing = {facing[0] + front[0], facing[1] + front[1], facing[2] + front[2]};
        }
        const V axis{cluster.cone.axis.x, cluster.cone.axis.y, cluster.cone.axis.z};
        CHECK(dot(axis, facing) > 0.0);
    }
    CHECK(coned > 4);

    // Seen from 10 meters along +z, the clusters culled as seen from behind are on the far side,
    // and every triangle of them faces away (or, at the poles, has no area).
    scene3d::ClusterView view = view_from(10.0F);
    view.camera = {0.0F, 0.0F, 10.0F};
    const scene3d::ClusterCulling back{.planes = {}, .back_faces = true};
    std::size_t culled = 0;
    for (const scene3d::Cluster& cluster : hierarchy.clusters) {
        if (!scene3d::cluster_culled(cluster, view, back)) {
            continue;
        }
        ++culled;
        CHECK(cluster.bounds.center.z < 0.5F);
        for (std::size_t t = 0; t + 2 < cluster.indices.size(); t += 3) {
            const V to_camera = sub(V{0.0, 0.0, 10.0}, position(cluster.indices.at(t)));
            CHECK(dot(front_of(cluster.indices, t), to_camera) <= 0.0);
        }
    }
    CHECK(culled > hierarchy.clusters.size() / 4);
    // Turned off, nothing is culled that way.
    CHECK(std::ranges::none_of(hierarchy.clusters, [&](const scene3d::Cluster& cluster) {
        return scene3d::cluster_culled(cluster, view, {});
    }));

    // A plane culls just the clusters whose spheres lie wholly beyond it: here x > 0 is out.
    const scene3d::ClusterCulling left{.planes = {{-1.0F, 0.0F, 0.0F, 0.0F}}, .back_faces = false};
    std::size_t beyond = 0;
    for (const scene3d::Cluster& cluster : hierarchy.clusters) {
        const bool out = cluster.bounds.center.x > cluster.bounds.radius;
        CHECK(scene3d::cluster_culled(cluster, view, left) == out);
        beyond += out ? 1 : 0;
    }
    CHECK(beyond > 0);
    // Scaled up in the world, the same spheres reach further, and fewer lie beyond it.
    view.scale = 1000.0F;
    CHECK(std::ranges::none_of(hierarchy.clusters, [&](const scene3d::Cluster& cluster) {
        return scene3d::cluster_culled(cluster, view, left);
    }));
}

namespace {

// The software device, counting the meshes made and the indices replaced.
class CountingDevice final : public slash::render::RenderDevice {
public:
    using Id = slash::render::TextureId;

    std::size_t meshes_made = 0;
    std::size_t indices_replaced = 0;

    [[nodiscard]] slash::render::Backend backend() const override { return inner_->backend(); }
    [[nodiscard]] bool supports(slash::render::TextureFormat format) const override {
        return inner_->supports(format);
    }
    slash::Result<Id> create_texture(const slash::render::TextureDesc& desc,
                                     std::span<const std::uint8_t> texels) override {
        return inner_->create_texture(desc, texels);
    }
    slash::Result<void> update_texture(Id texture, std::span<const std::uint8_t> texels) override {
        return inner_->update_texture(texture, texels);
    }
    void destroy_texture(Id texture) override { inner_->destroy_texture(texture); }
    slash::Result<slash::render::ShaderId>
    create_shader(const slash::render::CompiledShader& shader) override {
        return inner_->create_shader(shader);
    }
    void destroy_shader(slash::render::ShaderId shader) override { inner_->destroy_shader(shader); }
    slash::Result<slash::render::ParticlesId> create_particles(std::uint32_t amount,
                                                               std::uint32_t trail) override {
        return inner_->create_particles(amount, trail);
    }
    void destroy_particles(slash::render::ParticlesId particles) override {
        inner_->destroy_particles(particles);
    }
    slash::Result<void>
    process_particle_chain(std::span<const slash::render::ParticleRun> chain) override {
        return inner_->process_particle_chain(chain);
    }
    slash::Result<void> draw_particles(slash::render::ParticlesId particles, Id texture,
                                       const slash::render::ParticleDraw& look,
                                       const slash::render::Material& material) override {
        return inner_->draw_particles(particles, texture, look, material);
    }
    slash::Result<std::vector<slash::render::Particle>>
    read_particles(slash::render::ParticlesId particles) override {
        return inner_->read_particles(particles);
    }
    slash::Result<slash::render::MeshId>
    create_mesh(std::span<const slash::render::Vertex3D> vertices,
                std::span<const std::uint32_t> indices,
                std::span<const std::span<const std::uint32_t>> lods) override {
        ++meshes_made;
        return inner_->create_mesh(vertices, indices, lods);
    }
    slash::Result<void> update_mesh(slash::render::MeshId mesh,
                                    std::span<const slash::render::Vertex3D> vertices) override {
        return inner_->update_mesh(mesh, vertices);
    }
    slash::Result<void> update_mesh_indices(slash::render::MeshId mesh,
                                            std::span<const std::uint32_t> indices) override {
        ++indices_replaced;
        return inner_->update_mesh_indices(mesh, indices);
    }
    void destroy_mesh(slash::render::MeshId mesh) override { inner_->destroy_mesh(mesh); }
    slash::Result<bool> begin_frame(const slash::render::Frame& frame) override {
        return inner_->begin_frame(frame);
    }
    slash::Result<void> draw(Id texture, std::span<const slash::render::Vertex2D> vertices,
                             const slash::render::Material& material) override {
        return inner_->draw(texture, vertices, material);
    }
    slash::Result<void> draw_mesh(slash::render::MeshId mesh, const slash::render::Mat4& transform,
                                  const slash::render::Material3D& material, std::uint32_t layers,
                                  slash::render::ShadowCasting shadows,
                                  const std::optional<slash::render::Mat4>& previous,
                                  std::uint32_t lod) override {
        return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod);
    }
    slash::Result<void> end_frame() override { return inner_->end_frame(); }
    slash::Result<slash::render::Image> read_texture(Id texture) override {
        return inner_->read_texture(texture);
    }
    slash::render::VsyncMode set_vsync(slash::render::VsyncMode mode) override {
        return inner_->set_vsync(mode);
    }
    [[nodiscard]] slash::render::VsyncMode vsync() const override { return inner_->vsync(); }
    [[nodiscard]] slash::render::Stats stats() const override { return inner_->stats(); }

private:
    std::unique_ptr<slash::render::RenderDevice> inner_ = slash::render::create_software_device();
};

} // namespace

TEST_CASE(
    "a virtualized Model3D keeps its cut's meshes, sending only indices when the cut changes") {
    std::map<std::string, std::string, std::less<>> files{{"ground.gltf", ground_gltf()}};
    slash::asset::Assets assets{slash::asset::FileSource{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [&](std::string_view path) -> std::optional<slash::asset::FileStamp> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::nullopt;
            }
            return slash::asset::FileStamp{.modified = 1, .size = it->second.size()};
        }}};
    slash::world::ComponentRegistry components;
    slash::world::World world{components};
    slash::world::register_builtin_components(components);
    slash::canvas::install(world, assets);
    slash::ui::Settings ui;
    ui.viewport = {160.0F, 120.0F};
    slash::ui::set_settings(world, ui);
    const entt::entity camera = world.create("camera").value();
    world.ecs().emplace<slash::world::Transform3D>(camera);
    world.ecs().emplace<slash::world::Camera3D>(camera);
    const entt::entity ground = world.create("ground").value();
    auto& place = world.ecs().emplace<slash::world::Transform3D>(ground);
    place.position = {0.0F, -3.0F, -25.0F};
    auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
    instance.mesh = "ground.gltf";
    instance.virtualized = true;

    const auto draw_on = [&](CountingDevice& device, slash::canvas::CanvasRenderer& renderer) {
        auto target = device.create_texture({.width = 160,
                                             .height = 120,
                                             .filter = slash::render::Filter::Linear,
                                             .render_target = true},
                                            {});
        REQUIRE(target.ok());
        slash::canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 160.0F;
        options.height = 120.0F;
        options.pixel_width = 160;
        options.pixel_height = 120;
        options.interpolation = 1.0;
        REQUIRE(renderer.draw(world, options).ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_texture(target.value());
        return std::move(image).value();
    };
    // The view as a renderer on a device of its own draws it, every mesh new.
    const auto fresh = [&] {
        CountingDevice other;
        slash::canvas::CanvasRenderer clean(other, assets);
        const slash::render::Image image = draw_on(other, clean);
        CHECK(other.indices_replaced == 0);
        return image;
    };

    CountingDevice device;
    slash::canvas::CanvasRenderer renderer(device, assets);
    const slash::render::Image near_view = draw_on(device, renderer);
    // The ground's own mesh, its cut, and the part of the cut the camera sees, which reaches past
    // the view.
    const std::size_t made = device.meshes_made;
    CHECK(made == 3);
    CHECK(device.indices_replaced == 0);
    CHECK(renderer.clusters_culled() > 0);
    const std::size_t near_clusters = renderer.clusters_drawn();

    // Drawn again as it is, nothing is sent.
    CHECK(draw_on(device, renderer).pixels == near_view.pixels);
    CHECK(device.meshes_made == made);
    CHECK(device.indices_replaced == 0);

    // A different cut and different clusters in view: the meshes stay and their indices change.
    place.position = {0.0F, -3.0F, -2000.0F};
    const slash::render::Image far_view = draw_on(device, renderer);
    CHECK(device.meshes_made == made);
    CHECK(device.indices_replaced > 0);
    CHECK(renderer.clusters_drawn() != near_clusters);
    CHECK(far_view.pixels == fresh().pixels);
    CHECK(far_view.pixels != near_view.pixels);

    // And back: the first cut's pixels again, with no mesh made.
    place.position = {0.0F, -3.0F, -25.0F};
    CHECK(draw_on(device, renderer).pixels == near_view.pixels);
    CHECK(device.meshes_made == made);
    CHECK(renderer.clusters_drawn() == near_clusters);
}

// Times what a cut costs. The times are reported, never asserted on: they differ between machines
// and runs. The checks are on what was timed, so the measurement is of work that happened.
TEST_CASE("virtualized geometry reports what building a hierarchy and changing a cut cost") {
    using Clock = std::chrono::steady_clock;
    const auto milliseconds = [](Clock::time_point from, Clock::time_point to) {
        return std::chrono::duration<double, std::milli>(to - from).count();
    };

    // Building the hierarchy of the sphere big_ball makes (128 segments, 64 rings).
    const scene3d::ModelSurface ball = big_ball();
    const Clock::time_point build_start = Clock::now();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ball);
    const double build_ms = milliseconds(build_start, Clock::now());
    CHECK(hierarchy.source_triangles == ball.indices.size() / 3);
    CHECK(!hierarchy.clusters.empty());
    CHECK(hierarchy.levels > 1);
    MESSAGE("build_cluster_hierarchy: " << build_ms << " ms for " << hierarchy.source_triangles
                                        << " triangles, " << hierarchy.clusters.size()
                                        << " clusters");
    slash::log::info("virtualized geometry: hierarchy built",
                     {{"ms", build_ms},
                      {"triangles", hierarchy.source_triangles},
                      {"clusters", hierarchy.clusters.size()}});

    // One cut change through the renderer: the camera moves, the cut is selected and culled and
    // its indices sent to the device, as a frame's draw does.
    std::map<std::string, std::string, std::less<>> files{{"ball.gltf", surface_gltf(ball)}};
    slash::asset::Assets assets{slash::asset::FileSource{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [&](std::string_view path) -> std::optional<slash::asset::FileStamp> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::nullopt;
            }
            return slash::asset::FileStamp{.modified = 1, .size = it->second.size()};
        }}};
    slash::world::ComponentRegistry components;
    slash::world::World world{components};
    slash::world::register_builtin_components(components);
    slash::canvas::install(world, assets);
    slash::ui::Settings ui;
    ui.viewport = {160.0F, 120.0F};
    slash::ui::set_settings(world, ui);
    const entt::entity camera = world.create("camera").value();
    world.ecs().emplace<slash::world::Transform3D>(camera);
    world.ecs().emplace<slash::world::Camera3D>(camera);
    const entt::entity body = world.create("ball").value();
    auto& place = world.ecs().emplace<slash::world::Transform3D>(body);
    place.position = {0.0F, 0.0F, -40.0F};
    world.ecs().emplace<slash::world::Model3D>(body).virtualized = true;
    world.ecs().get<slash::world::Model3D>(body).mesh = "ball.gltf";

    CountingDevice device;
    slash::canvas::CanvasRenderer renderer(device, assets);
    auto target = device.create_texture({.width = 160,
                                         .height = 120,
                                         .filter = slash::render::Filter::Linear,
                                         .render_target = true},
                                        {});
    REQUIRE(target.ok());
    slash::canvas::CanvasOptions options;
    options.target = target.value();
    options.width = 160.0F;
    options.height = 120.0F;
    options.pixel_width = 160;
    options.pixel_height = 120;
    options.interpolation = 1.0;
    // The first draw makes the hierarchy and the meshes; it is not what is timed.
    REQUIRE(renderer.draw(world, options).ok());
    const std::size_t near_clusters = renderer.clusters_drawn();
    const std::size_t meshes = device.meshes_made;
    CHECK(near_clusters > 0);
    CHECK(device.indices_replaced == 0);

    place.position = {0.0F, 0.0F, -4000.0F};
    const Clock::time_point change_start = Clock::now();
    const auto changed = renderer.draw(world, options);
    const double change_ms = milliseconds(change_start, Clock::now());
    REQUIRE(changed.ok());
    CHECK(device.meshes_made == meshes);
    CHECK(device.indices_replaced > 0);
    CHECK(renderer.clusters_drawn() > 0);
    CHECK(renderer.clusters_drawn() != near_clusters);
    MESSAGE("one cut change through the renderer: " << change_ms << " ms, " << near_clusters
                                                    << " clusters drawn before, "
                                                    << renderer.clusters_drawn() << " after");
    slash::log::info("virtualized geometry: cut changed",
                     {{"ms", change_ms},
                      {"clusters_before", near_clusters},
                      {"clusters_after", renderer.clusters_drawn()}});
}

TEST_CASE("a virtualized Model3D leaves out the clusters the camera can't see") {
    std::map<std::string, std::string, std::less<>> files{{"ground.gltf", ground_gltf()},
                                                          {"ball.gltf", surface_gltf(big_ball())}};
    slash::asset::Assets assets{slash::asset::FileSource{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [&](std::string_view path) -> std::optional<slash::asset::FileStamp> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::nullopt;
            }
            return slash::asset::FileStamp{.modified = 1, .size = it->second.size()};
        }}};
    slash::world::ComponentRegistry components;
    slash::world::World world{components};
    slash::world::register_builtin_components(components);
    slash::canvas::install(world, assets);
    slash::ui::Settings ui;
    ui.viewport = {160.0F, 120.0F};
    slash::ui::set_settings(world, ui);
    const entt::entity camera = world.create("camera").value();
    world.ecs().emplace<slash::world::Transform3D>(camera);
    world.ecs().emplace<slash::world::Camera3D>(camera);
    // A low sun casting shadows, so clusters out of view still shade what is in it.
    const entt::entity sun = world.create("sun").value();
    world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.3F, 1.2F, 0.0F};
    world.ecs().emplace<slash::world::SunLight3D>(sun).shadow_enabled = true;
    const entt::entity ground = world.create("ground").value();
    world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
    auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
    instance.mesh = "ground.gltf";
    instance.virtualized = true;

    const auto capture = [&](bool cull) {
        slash::canvas::CaptureOptions options;
        options.cull_clusters = cull;
        auto captured = slash::canvas::capture(world, assets, options);
        REQUIRE(captured.ok());
        return std::move(captured).value();
    };
    const auto same_pixels = [&] {
        const slash::canvas::Capture whole = capture(false);
        CHECK(whole.culled == 0);
        const slash::canvas::Capture culled = capture(true);
        CHECK(culled.image.pixels == whole.image.pixels);
        CHECK(culled.clusters + culled.culled == whole.clusters);
        CHECK(culled.meshes == whole.meshes);
        return culled;
    };
    // The ground reaches past both sides of the view near the camera: those clusters are culled,
    // and the frame (shadows included) is the same.
    const slash::canvas::Capture seen = same_pixels();
    CHECK(seen.culled > 0);
    CHECK(seen.clusters > 0);

    // A ball seen from outside: the clusters on its far side face away.
    world.ecs().get<slash::world::Model3D>(ground).mesh = "ball.gltf";
    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, 0.0F, -16.0F};
    const slash::canvas::Capture outside = same_pixels();
    CHECK(outside.culled > 0);
    // From its middle, the camera sees only its backs, which its material culls: every cluster is
    // left out of the camera's draw, which still casts.
    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, 0.0F, 0.0F};
    const slash::canvas::Capture backs = same_pixels();
    CHECK(backs.clusters == 0);
    CHECK(backs.culled > 0);
    CHECK(backs.meshes == 1);
    // Casting no shadow, it isn't drawn at all.
    world.ecs().get<slash::world::Model3D>(ground).cast_shadow = "off";
    CHECK(capture(true).meshes == 0);
    world.ecs().get<slash::world::Model3D>(ground).cast_shadow = "on";
    world.ecs().get<slash::world::Model3D>(ground).mesh = "ground.gltf";

    // Behind an occluder, with occlusion culling on, the far clusters are culled too.
    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
    const entt::entity wall = world.create("wall").value();
    world.ecs().emplace<slash::world::Transform3D>(wall).position = {0.0F, 0.0F, -12.0F};
    auto& occluder = world.ecs().emplace<slash::world::Occluder3D>(wall);
    occluder.shape = "quad";
    occluder.size = {80.0F, 30.0F, 1.0F};
    // Occluders draw nothing: a wall where it is hides what it hides.
    world.ecs().emplace<slash::world::Model3D>(wall);
    world.ecs().emplace<slash::world::BoxGeometry>(wall).size = {80.0F, 30.0F, 0.2F};
    slash::canvas::Settings settings = slash::canvas::settings(world);
    settings.occlusion_culling = {.enabled = true, .rays_per_thread = 512, .jitter = false};
    slash::canvas::set_settings(world, settings);
    const slash::canvas::Capture occluded = same_pixels();
    CHECK(occluded.culled > seen.culled);
}

TEST_CASE("a cluster page file reads back the hierarchy, its pages loaded as views need them") {
    const scene3d::ModelSurface ground = bumpy_ground();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);
    const auto file =
        std::make_shared<const std::vector<std::uint8_t>>(scene3d::write_cluster_pages(hierarchy));
    // The same hierarchy writes the same bytes.
    CHECK(scene3d::write_cluster_pages(hierarchy) == *file);

    const auto index = scene3d::read_cluster_page_index(scene3d::cluster_pages_in_memory(file));
    REQUIRE(index.ok());
    const scene3d::ClusterHierarchy& skeleton = index.value().hierarchy;
    REQUIRE(skeleton.clusters.size() == hierarchy.clusters.size());
    REQUIRE(skeleton.groups.size() == hierarchy.groups.size());
    CHECK(skeleton.source_triangles == hierarchy.source_triangles);
    CHECK(skeleton.levels == hierarchy.levels);
    for (std::size_t c = 0; c < hierarchy.clusters.size(); ++c) {
        CHECK(skeleton.clusters[c].indices.empty());
        CHECK(index.value().index_counts[c] == hierarchy.clusters[c].indices.size());
        CHECK(skeleton.clusters[c].refined == hierarchy.clusters[c].refined);
        CHECK(skeleton.clusters[c].bounds.error == hierarchy.clusters[c].bounds.error);
        CHECK(skeleton.clusters[c].cone.cutoff == hierarchy.clusters[c].cone.cutoff);
    }

    // With no pool limit, a view's pages load over a few updates until its cut is the full one.
    auto opened = scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file),
                                                 {.pool_bytes = 0, .max_page_loads = 8});
    REQUIRE(opened.ok());
    scene3d::ClusterStreamer streamer = std::move(opened).value();
    const scene3d::ClusterStreamingStats start = streamer.stats();
    CHECK(start.resident_pages > 0);
    CHECK(start.resident_pages < hierarchy.groups.size());
    CHECK(start.loads == 0);
    const scene3d::ClusterView view = view_from(30.0F);
    const std::vector<std::uint32_t> full = scene3d::select_clusters(hierarchy, view);
    int updates = 0;
    while (true) {
        const std::vector<std::uint32_t> cut = streamer.select(view);
        REQUIRE(streamer.update().ok());
        if (cut == full) {
            break;
        }
        CHECK(streamer.stats().loads <= 8U * static_cast<std::size_t>(updates + 1));
        REQUIRE(++updates < 200);
    }
    CHECK(updates > 1);
    CHECK(streamer.stats().pending_pages == 0);
    CHECK(scene3d::cluster_indices(streamer.hierarchy(), full) ==
          scene3d::cluster_indices(hierarchy, full));
}

TEST_CASE("streamed cuts cover the surface once while pages load and drop within the pool") {
    const scene3d::ModelSurface ground = bumpy_ground();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);
    const auto file =
        std::make_shared<const std::vector<std::uint8_t>>(scene3d::write_cluster_pages(hierarchy));
    const scene3d::ClusterStreamingSettings settings{.pool_bytes = 260 * 1024, .max_page_loads = 6};
    auto opened = scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file), settings);
    REQUIRE(opened.ok());
    scene3d::ClusterStreamer streamer = std::move(opened).value();
    const std::size_t roots = streamer.stats().resident_bytes;

    // A camera walking over the ground from one corner to the other and back, low down.
    std::size_t most_pending = 0;
    for (int step = 0; step <= 80; ++step) {
        CAPTURE(step);
        const float along = static_cast<float>(step <= 40 ? step : 80 - step) / 40.0F;
        scene3d::ClusterView view = view_from(0.0F);
        view.camera = {-20.0F + (40.0F * along), 2.5F, -20.0F + (40.0F * along)};
        const std::vector<std::uint32_t> cut = streamer.select(view);
        const std::vector<std::uint32_t> indices =
            scene3d::cluster_indices(streamer.hierarchy(), cut);
        // Whatever has loaded, the cut covers the ground once, its parts meeting. (Coarse cuts
        // can turn a sliver over without folding it onto its twin, hence the signed area.)
        CHECK(signed_area_from_above(ground, indices) == doctest::Approx(1600.0).epsilon(1e-6));
        for (const auto& [edge, uses] : edges_of(ground, indices)) {
            if (!on_rim(edge.first, edge.second)) {
                CHECK(uses == 2);
            }
        }
        REQUIRE(streamer.update().ok());
        const scene3d::ClusterStreamingStats stats = streamer.stats();
        CHECK(stats.resident_bytes <= std::max(settings.pool_bytes, roots));
        most_pending = std::max(most_pending, stats.pending_pages);
    }
    // The pool can't hold every page the walk needs, so pages were dropped and loaded again.
    const scene3d::ClusterStreamingStats stats = streamer.stats();
    CHECK(file->size() > settings.pool_bytes * 2);
    CHECK(stats.evictions > 0);
    CHECK(stats.loads > stats.resident_pages);
    CHECK(most_pending > 0);

    // Far away, the few pages a cut needs are loaded and it is the full cut.
    const scene3d::ClusterView far = view_from(600.0F);
    for (int k = 0; k < 4; ++k) {
        static_cast<void>(streamer.select(far));
        REQUIRE(streamer.update().ok());
    }
    CHECK(streamer.select(far) == scene3d::select_clusters(hierarchy, far));
}

TEST_CASE("project.json's rendering.virtual_geometry sets the streaming pool") {
    const scene3d::ClusterStreamingSettings off =
        scene3d::cluster_streaming_settings(slash::json::Value(slash::json::Object{}));
    CHECK(off.pool_bytes == 0);
    CHECK(off.max_page_loads == 32);
    slash::json::Value rendering;
    rendering["virtual_geometry"]["streaming_pool_kb"] = 256;
    rendering["virtual_geometry"]["max_page_loads_per_frame"] = 2;
    const scene3d::ClusterStreamingSettings on = scene3d::cluster_streaming_settings(rendering);
    CHECK(on.pool_bytes == 256U * 1024U);
    CHECK(on.max_page_loads == 2);
}

TEST_CASE("a broken cluster page file is refused") {
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(big_ball());
    std::vector<std::uint8_t> bytes = scene3d::write_cluster_pages(hierarchy);
    const auto opens = [](std::vector<std::uint8_t> file) {
        return scene3d::ClusterStreamer::open(
                   scene3d::cluster_pages_in_memory(
                       std::make_shared<const std::vector<std::uint8_t>>(std::move(file))),
                   {})
            .ok();
    };
    CHECK(opens(bytes));
    std::vector<std::uint8_t> renamed = bytes;
    renamed[0] = 'X';
    CHECK_FALSE(opens(renamed));
    std::vector<std::uint8_t> later = bytes;
    later[4] = 2; // version 2
    CHECK_FALSE(opens(later));
    // Cut off inside the index, and inside the coarsest groups' pages.
    CHECK_FALSE(opens({bytes.begin(), bytes.begin() + 100}));
    CHECK_FALSE(opens({bytes.begin(), bytes.end() - 4}));
    // A cluster in no group: the first one's group field, after its header, counts, bounds,
    // cone and refined group.
    std::vector<std::uint8_t> linked = bytes;
    const std::size_t group = 16 + 4 + 8 + 4 + (12 * 4) + 4;
    for (std::size_t k = 0; k < 4; ++k) {
        linked[group + k] = 0xFF;
    }
    CHECK_FALSE(opens(linked));
}

TEST_CASE("a virtualized Model3D streams its cluster pages with a pool") {
    std::map<std::string, std::string, std::less<>> files{{"ground.gltf", ground_gltf()}};
    slash::asset::Assets assets{slash::asset::FileSource{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [&](std::string_view path) -> std::optional<slash::asset::FileStamp> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::nullopt;
            }
            return slash::asset::FileStamp{.modified = 1, .size = it->second.size()};
        }}};
    slash::world::ComponentRegistry components;
    slash::world::World world{components};
    slash::world::register_builtin_components(components);
    slash::canvas::install(world, assets);
    slash::ui::Settings ui;
    ui.viewport = {320.0F, 320.0F};
    slash::ui::set_settings(world, ui);
    const entt::entity camera = world.create("camera").value();
    world.ecs().emplace<slash::world::Transform3D>(camera);
    world.ecs().emplace<slash::world::Camera3D>(camera);
    const entt::entity ground = world.create("ground").value();
    world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
    auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
    instance.mesh = "ground.gltf";
    instance.virtualized = true;

    const auto capture = [&] {
        auto captured = slash::canvas::capture(world, assets);
        REQUIRE(captured.ok());
        return std::move(captured).value();
    };
    // Without a pool, every page is loaded: none are counted.
    const slash::canvas::Capture whole = capture();
    CHECK(whole.pages == 0);
    CHECK(whole.pending_pages == 0);

    // With one, the first frame draws from the coarsest pages and asks for the rest.
    slash::canvas::Settings settings = slash::canvas::settings(world);
    settings.cluster_streaming = {.pool_bytes = 4 * 1024 * 1024, .max_page_loads = 4};
    slash::canvas::set_settings(world, settings);
    const slash::canvas::Capture first = capture();
    CHECK(first.pages > 0);
    CHECK(first.pending_pages > 0);
    CHECK(first.clusters < whole.clusters);
    // Frame by frame the cut fills in until it is the same as without streaming.
    std::size_t frames = 1;
    slash::canvas::Capture now = first;
    while (now.pending_pages > 0 || now.clusters != whole.clusters) {
        now = capture();
        REQUIRE(++frames < 200);
    }
    CHECK(frames > 2);
    CHECK(now.pages > first.pages);
    CHECK(now.image.pixels == whole.image.pixels);
}

TEST_CASE("a cluster page file whose cluster refines its own group is refused") {
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(big_ball());
    REQUIRE(!hierarchy.clusters.empty());
    REQUIRE(hierarchy.clusters[0].group == 0);
    std::vector<std::uint8_t> bytes = scene3d::write_cluster_pages(hierarchy);
    // The first cluster's refined group, just before its group field, set to its own group.
    const std::size_t refined = 16 + 4 + 8 + 4 + (12 * 4);
    for (std::size_t k = 0; k < 4; ++k) {
        bytes[refined + k] = 0;
    }
    const auto file = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
    CHECK_FALSE(scene3d::read_cluster_page_index(scene3d::cluster_pages_in_memory(file)).ok());
    CHECK_FALSE(scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file), {}).ok());
}
