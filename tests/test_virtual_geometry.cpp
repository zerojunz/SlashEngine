
#include "../engine/render/src/cluster_cull.hpp"
#include "devices.hpp"
#include "gltf.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/math.hpp"
#include "slash/render/cluster_cull.hpp"
#include "slash/render/device.hpp"
#include "slash/runtime/project.hpp"
#include "slash/scene3d/cluster_streaming.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/virtual_geometry.hpp"
#include "slash/scene3d/voxel_gi.hpp"
#include "slash/shader_compiler/shader_compiler.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <meshoptimizer.h>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace scene3d = slash::scene3d;

namespace {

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

std::string surface_gltf(const scene3d::ModelSurface& ground) {
    std::vector<float> positions;
    std::vector<float> normals;
    for (const slash::render::Vertex3D& vertex : ground.vertices) {
        positions.insert(positions.end(), vertex.position.begin(), vertex.position.end());
        normals.insert(normals.end(), vertex.normal.begin(), vertex.normal.end());
    }
    std::vector<std::uint16_t> indices;
    indices.reserve(ground.indices.size());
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

std::string ground_gltf() {
    return surface_gltf(bumpy_ground());
}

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

}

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
            const auto& refined = hierarchy.groups.at(static_cast<std::size_t>(cluster.refined));
            const auto& own = hierarchy.groups.at(static_cast<std::size_t>(cluster.group));
            CHECK(refined.simplified.error <= own.simplified.error);
            CHECK(refined.depth < cluster.depth);
        }
    }
    CHECK(finest == hierarchy.source_triangles);

    const auto coarsest = std::ranges::count_if(hierarchy.groups, [](const auto& group) {
        return group.simplified.error == std::numeric_limits<float>::max();
    });
    CHECK(coarsest > 0);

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

        CHECK(area_from_above(ground, indices) == doctest::Approx(1600.0).epsilon(1e-6));
        for (const auto& [edge, uses] : edges_of(ground, indices)) {
            if (!on_rim(edge.first, edge.second)) {
                CHECK(uses == 2);
            }
        }
    }
    CHECK(scene3d::cluster_indices(hierarchy, scene3d::select_clusters(hierarchy, view_from(0.0F)))
              .size() >= ground.indices.size() / 2);
    CHECK(last < 2000U);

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
    CHECK(drawn() == 0);
    world.ecs().get<slash::world::Model3D>(ground).virtualized = true;
    const std::size_t near = drawn();
    CHECK(near > 1);
    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -2000.0F};
    const std::size_t far = drawn();
    CHECK(far > 0);
    CHECK(far < near);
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
    CHECK(std::ranges::none_of(hierarchy.clusters, [&](const scene3d::Cluster& cluster) {
        return scene3d::cluster_culled(cluster, view, {});
    }));

    const scene3d::ClusterCulling left{.planes = {{-1.0F, 0.0F, 0.0F, 0.0F}}, .back_faces = false};
    std::size_t beyond = 0;
    for (const scene3d::Cluster& cluster : hierarchy.clusters) {
        const bool out = cluster.bounds.center.x > cluster.bounds.radius;
        CHECK(scene3d::cluster_culled(cluster, view, left) == out);
        beyond += out ? 1 : 0;
    }
    CHECK(beyond > 0);
    view.scale = 1000.0F;
    CHECK(std::ranges::none_of(hierarchy.clusters, [&](const scene3d::Cluster& cluster) {
        return scene3d::cluster_culled(cluster, view, left);
    }));
}

namespace {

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
    slash::Result<void> update_texture_region(Id texture, std::uint32_t x, std::uint32_t y,
                                              std::uint32_t width, std::uint32_t height,
                                              std::span<const std::uint8_t> texels) override {
        return inner_->update_texture_region(texture, x, y, width, height, texels);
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
                std::span<const std::span<const std::uint32_t>> lods,
                std::span<const float> lod_distances) override {
        ++meshes_made;
        return inner_->create_mesh(vertices, indices, lods, lod_distances);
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
                                  std::uint32_t lod, float lod_bias) override {
        return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                 lod_bias);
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

}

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
    const std::size_t made = device.meshes_made;
    CHECK(made == 3);
    CHECK(device.indices_replaced == 0);
    CHECK(renderer.clusters_culled() > 0);
    const std::size_t near_clusters = renderer.clusters_drawn();

    CHECK(draw_on(device, renderer).pixels == near_view.pixels);
    CHECK(device.meshes_made == made);
    CHECK(device.indices_replaced == 0);

    place.position = {0.0F, -3.0F, -2000.0F};
    const slash::render::Image far_view = draw_on(device, renderer);
    CHECK(device.meshes_made == made);
    CHECK(device.indices_replaced > 0);
    CHECK(renderer.clusters_drawn() != near_clusters);
    CHECK(far_view.pixels == fresh().pixels);
    CHECK(far_view.pixels != near_view.pixels);

    place.position = {0.0F, -3.0F, -25.0F};
    CHECK(draw_on(device, renderer).pixels == near_view.pixels);
    CHECK(device.meshes_made == made);
    CHECK(renderer.clusters_drawn() == near_clusters);
}

TEST_CASE("virtualized geometry reports what building a hierarchy and changing a cut cost") {
    using Clock = std::chrono::steady_clock;
    const auto milliseconds = [](Clock::time_point from, Clock::time_point to) {
        return std::chrono::duration<double, std::milli>(to - from).count();
    };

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
    const slash::canvas::Capture seen = same_pixels();
    CHECK(seen.culled > 0);
    CHECK(seen.clusters > 0);

    world.ecs().get<slash::world::Model3D>(ground).mesh = "ball.gltf";
    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, 0.0F, -16.0F};
    const slash::canvas::Capture outside = same_pixels();
    CHECK(outside.culled > 0);
    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, 0.0F, 0.0F};
    const slash::canvas::Capture backs = same_pixels();
    CHECK(backs.clusters == 0);
    CHECK(backs.culled > 0);
    CHECK(backs.meshes == 1);
    world.ecs().get<slash::world::Model3D>(ground).cast_shadow = "off";
    CHECK(capture(true).meshes == 0);
    world.ecs().get<slash::world::Model3D>(ground).cast_shadow = "on";
    world.ecs().get<slash::world::Model3D>(ground).mesh = "ground.gltf";

    world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
    const entt::entity wall = world.create("wall").value();
    world.ecs().emplace<slash::world::Transform3D>(wall).position = {0.0F, 0.0F, -12.0F};
    auto& occluder = world.ecs().emplace<slash::world::Occluder3D>(wall);
    occluder.shape = "quad";
    occluder.size = {80.0F, 30.0F, 1.0F};
    world.ecs().emplace<slash::world::Model3D>(wall);
    world.ecs().emplace<slash::world::BoxGeometry>(wall).size = {80.0F, 30.0F, 0.2F};
    slash::canvas::Settings settings = slash::canvas::settings(world);
    settings.occlusion_culling = {.enabled = true, .rays_per_thread = 512, .jitter = false};
    slash::canvas::set_settings(world, settings);
    const slash::canvas::Capture occluded = same_pixels();
    CHECK(occluded.culled > seen.culled);
}

TEST_CASE("stationary CPU-culled virtualized dual draw performs zero persistent uploads") {
    scene3d::ModelSurface surf = bumpy_ground();
    surf.material = 0;
    scene3d::ModelMesh mesh;
    mesh.surfaces.push_back(std::move(surf));
    scene3d::ModelMaterial mat;
    mat.standard.albedo_color = {0.7F, 0.7F, 0.7F, 1.0F};
    scene3d::ModelPart part;
    part.mesh = 0;
    auto model = std::make_shared<scene3d::Model>();
    model->meshes.push_back(std::move(mesh));
    model->materials.push_back(std::move(mat));
    model->parts.push_back(part);

    const scene3d::ModelSource models =
        [&](const std::string& path) -> slash::Result<scene3d::SourceModel> {
        if (path == "ground.model.json") {
            return scene3d::SourceModel{.model = model, .version = 1};
        }
        return slash::make_error(slash::ErrorCode::NotFound, "missing model");
    };

    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    slash::world::World world{components};
    const entt::entity camera = world.create("camera").value();
    world.ecs().emplace<slash::world::Transform3D>(camera);
    world.ecs().emplace<slash::world::Camera3D>(camera);
    const entt::entity sun = world.create("sun").value();
    world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.3F, 1.2F, 0.0F};
    world.ecs().emplace<slash::world::SunLight3D>(sun).shadow_enabled = true;
    const entt::entity ground = world.create("ground").value();
    world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
    auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
    instance.mesh = "ground.model.json";
    instance.virtualized = true;
    instance.cast_shadow = "on";

    const auto device = slash::render::create_software_device();
    REQUIRE(device != nullptr);
    const auto target = device->create_texture(slash::render::TextureDesc{
        .width = 64,
        .height = 48,
        .render_target = true,
        .format = slash::render::TextureFormat::Rgba8,
    });
    REQUIRE(target.ok());

    scene3d::Renderer renderer(*device, nullptr, models);
    renderer.set_cluster_culling(true);
    auto run_frame = [&](double time) {
        auto frame = renderer.prepare(world, 64.0F, 48.0F, 1.0, {}, {}, time);
        REQUIRE(frame.has_value());
        REQUIRE(device
                    ->begin_frame(
                        {.target = target.value(), .clear = frame->clear, .scene = frame->scene})
                    .ok());
        REQUIRE(renderer.draw().ok());
        REQUIRE(device->end_frame().ok());
    };

    run_frame(0.0);
    CHECK(renderer.clusters_culled() > 0U);
    CHECK(device->stats().persistent_instances == 2U);
    const slash::render::Stats s1 = device->stats();

    run_frame(0.016);
    const slash::render::Stats s2 = device->stats();
    CHECK(s2.scene_instance_uploads - s1.scene_instance_uploads == 0U);
    CHECK(s2.scene_material_uploads - s1.scene_material_uploads == 0U);
    CHECK(s2.persistent_instances == 2U);

    run_frame(0.032);
    const slash::render::Stats s3 = device->stats();
    CHECK(s3.scene_instance_uploads - s2.scene_instance_uploads == 0U);
    CHECK(s3.scene_material_uploads - s2.scene_material_uploads == 0U);
    CHECK(s3.persistent_instances == 2U);

    device->destroy_texture(target.value());
}

TEST_CASE("ReflectionProbe always-update sees unculled CPU-cut virtualized mesh on frame 2+") {
    scene3d::ModelSurface surf = bumpy_ground();
    surf.material = 0;
    scene3d::ModelMesh mesh;
    mesh.surfaces.push_back(std::move(surf));
    scene3d::ModelMaterial mat;
    mat.standard.albedo_color = {1.0F, 0.05F, 0.05F, 1.0F};
    mat.standard.emission_enabled = true;
    mat.standard.emission = {1.0F, 0.0F, 0.0F, 1.0F};
    mat.standard.emission_energy_multiplier = 4.0F;
    mat.standard.cull_mode = "disabled";
    scene3d::ModelPart part;
    part.mesh = 0;
    auto model = std::make_shared<scene3d::Model>();
    model->meshes.push_back(std::move(mesh));
    model->materials.push_back(std::move(mat));
    model->parts.push_back(part);

    const scene3d::ModelSource models =
        [&](const std::string& path) -> slash::Result<scene3d::SourceModel> {
        if (path == "wall.model.json") {
            return scene3d::SourceModel{.model = model, .version = 1};
        }
        return slash::make_error(slash::ErrorCode::NotFound, "missing model");
    };

    auto run_probe_scene = [&](bool enable_culling, bool move_on_frame_2) {
        slash::world::ComponentRegistry components;
        slash::world::register_builtin_components(components);
        slash::world::World world{components};
        const entt::entity camera = world.create("camera").value();
        world.ecs().emplace<slash::world::Transform3D>(camera);
        world.ecs().emplace<slash::world::Camera3D>(camera);

        const entt::entity probe = world.create("probe").value();
        world.ecs().emplace<slash::world::Transform3D>(probe).position = {0.0F, 0.0F, -1.0F};
        auto& rp = world.ecs().emplace<slash::world::ReflectionProbe>(probe);
        rp.size = {40.0F, 40.0F, 40.0F};
        rp.update_mode = "always";

        const entt::entity mirror = world.create("mirror").value();
        world.ecs().emplace<slash::world::Transform3D>(mirror).position = {0.0F, 0.0F, -3.5F};
        world.ecs().emplace<slash::world::Model3D>(mirror);
        auto& sphere = world.ecs().emplace<slash::world::SphereGeometry>(mirror);
        sphere.radius = 1.2F;
        sphere.height = 2.4F;
        auto& mirror_surf = world.ecs().emplace<slash::world::Surface3D>(mirror);
        mirror_surf.albedo_color = {1.0F, 1.0F, 1.0F, 1.0F};
        mirror_surf.metallic = 1.0F;
        mirror_surf.roughness = 0.02F;

        const entt::entity behind = world.create("behind").value();
        auto& behind_tf = world.ecs().emplace<slash::world::Transform3D>(behind);
        behind_tf.position = {0.0F, 0.0F, 4.0F};
        behind_tf.rotation = {1.5707963F, 0.0F, 0.0F};
        behind_tf.scale = {2.0F, 2.0F, 2.0F};
        auto& instance = world.ecs().emplace<slash::world::Model3D>(behind);
        instance.mesh = "wall.model.json";
        instance.virtualized = true;

        const auto device = slash::render::create_software_device();
        REQUIRE(device != nullptr);
        const auto target = device->create_texture(slash::render::TextureDesc{
            .width = 48,
            .height = 48,
            .render_target = true,
            .format = slash::render::TextureFormat::Rgba8,
        });
        REQUIRE(target.ok());

        scene3d::Renderer renderer(*device, nullptr, models);
        renderer.set_cluster_culling(enable_culling);
        auto step = [&](double time) {
            auto frame = renderer.prepare(world, 48.0F, 48.0F, 1.0, {}, {}, time);
            REQUIRE(frame.has_value());
            REQUIRE(
                device
                    ->begin_frame(
                        {.target = target.value(), .clear = frame->clear, .scene = frame->scene})
                    .ok());
            REQUIRE(renderer.draw().ok());
            REQUIRE(device->end_frame().ok());
        };

        step(0.0);
        if (move_on_frame_2) {
            world.ecs().get<slash::world::Transform3D>(behind).position = {0.0F, 0.0F, 200.0F};
        }
        step(0.016);
        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        device->destroy_texture(target.value());
        return std::move(img).value();
    };

    const slash::render::Image ref_still = run_probe_scene(false, false);
    const slash::render::Image culled_still = run_probe_scene(true, false);
    CHECK(ref_still.pixels == culled_still.pixels);

    const slash::render::Image ref_moved = run_probe_scene(false, true);
    const slash::render::Image culled_moved = run_probe_scene(true, true);
    CHECK(ref_moved.pixels == culled_moved.pixels);
    CHECK(ref_moved.pixels != ref_still.pixels);
}

TEST_CASE("a cluster page file reads back the hierarchy, its pages loaded as views need them") {
    const scene3d::ModelSurface ground = bumpy_ground();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);
    const auto file =
        std::make_shared<const std::vector<std::uint8_t>>(scene3d::write_cluster_pages(hierarchy));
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

    std::size_t most_pending = 0;
    for (int step = 0; step <= 80; ++step) {
        CAPTURE(step);
        const float along = static_cast<float>(step <= 40 ? step : 80 - step) / 40.0F;
        scene3d::ClusterView view = view_from(0.0F);
        view.camera = {-20.0F + (40.0F * along), 2.5F, -20.0F + (40.0F * along)};
        const std::vector<std::uint32_t> cut = streamer.select(view);
        const std::vector<std::uint32_t> indices =
            scene3d::cluster_indices(streamer.hierarchy(), cut);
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
    const scene3d::ClusterStreamingStats stats = streamer.stats();
    CHECK(file->size() > settings.pool_bytes * 2);
    CHECK(stats.evictions > 0);
    CHECK(stats.loads > stats.resident_pages);
    CHECK(most_pending > 0);

    const scene3d::ClusterView far = view_from(600.0F);
    for (int k = 0; k < 4; ++k) {
        static_cast<void>(streamer.select(far));
        REQUIRE(streamer.update().ok());
    }
    CHECK(streamer.select(far) == scene3d::select_clusters(hierarchy, far));
}

TEST_CASE("project.json's rendering.virtual_geometry sets the streaming pool") {
    constexpr std::size_t kMaxPoolKb = std::numeric_limits<std::size_t>::max() / 1024U;
    constexpr std::size_t kMaxPageLoads = std::numeric_limits<std::size_t>::max();
    const scene3d::ClusterStreamingSettings off =
        scene3d::cluster_streaming_settings(slash::json::Value(slash::json::Object{}));
    CHECK(off.pool_bytes == 0);
    CHECK(off.max_page_loads == 32);
    CHECK_FALSE(off.async_reads);
    slash::json::Value rendering;
    rendering["virtual_geometry"]["streaming_pool_kb"] = 256;
    rendering["virtual_geometry"]["max_page_loads_per_frame"] = 2;
    rendering["virtual_geometry"]["async_reads"] = true;
    const scene3d::ClusterStreamingSettings on = scene3d::cluster_streaming_settings(rendering);
    CHECK(on.pool_bytes == 256U * 1024U);
    CHECK(on.max_page_loads == 2);
    CHECK(on.async_reads);

    slash::json::Value async_off;
    async_off["virtual_geometry"]["async_reads"] = false;
    CHECK_FALSE(scene3d::cluster_streaming_settings(async_off).async_reads);

    slash::json::Value valid_max;
    valid_max["virtual_geometry"]["streaming_pool_kb"] = static_cast<double>(kMaxPoolKb);
    if constexpr (sizeof(std::size_t) <= 4U) {
        const scene3d::ClusterStreamingSettings max_settings =
            scene3d::cluster_streaming_settings(valid_max);
        CHECK(max_settings.pool_bytes == kMaxPoolKb * 1024U);
    }

    slash::json::Value overflow;
    if constexpr (sizeof(std::size_t) <= 4U) {
        overflow["virtual_geometry"]["streaming_pool_kb"] =
            static_cast<std::int64_t>(kMaxPoolKb) + 1;
        overflow["virtual_geometry"]["max_page_loads_per_frame"] =
            static_cast<std::int64_t>(kMaxPageLoads) + 1;
    } else {
        overflow["virtual_geometry"]["streaming_pool_kb"] = 18014398509481984.0;
        overflow["virtual_geometry"]["max_page_loads_per_frame"] = 1e30;
    }
    const scene3d::ClusterStreamingSettings saturated =
        scene3d::cluster_streaming_settings(overflow);
    CHECK(saturated.pool_bytes == kMaxPoolKb * 1024U);
    CHECK(saturated.max_page_loads == kMaxPageLoads);

    const auto make_project = [](const slash::json::Value& vg) {
        slash::json::Value project;
        project["format"] = 1;
        project["name"] = "vg-test";
        project["main_scene"] = "scenes/main.scene.json";
        project["rendering"]["virtual_geometry"] = vg;
        return project;
    };
    slash::json::Value ok_vg;
    ok_vg["streaming_pool_kb"] = 1536;
    ok_vg["max_page_loads_per_frame"] = 2;
    ok_vg["async_reads"] = true;
    CHECK(slash::runtime::validate_project(make_project(ok_vg)).empty());
    ok_vg["async_reads"] = false;
    CHECK(slash::runtime::validate_project(make_project(ok_vg)).empty());

    const auto bad_async_errors = slash::runtime::validate_project(
        make_project(slash::json::Value(slash::json::Object{{"async_reads", "yes"}})));
    REQUIRE(!bad_async_errors.empty());
    CHECK(bad_async_errors.front().path == "/rendering/virtual_geometry/async_reads");

    const auto pool_errors =
        slash::runtime::validate_project(make_project(slash::json::Value(slash::json::Object{
            {"streaming_pool_kb", *overflow["virtual_geometry"].find("streaming_pool_kb")}})));
    REQUIRE(!pool_errors.empty());
    CHECK(pool_errors.front().path == "/rendering/virtual_geometry/streaming_pool_kb");

    const auto load_errors = slash::runtime::validate_project(make_project(slash::json::Value(
        slash::json::Object{{"max_page_loads_per_frame",
                             *overflow["virtual_geometry"].find("max_page_loads_per_frame")}})));
    REQUIRE(!load_errors.empty());
    CHECK(load_errors.front().path == "/rendering/virtual_geometry/max_page_loads_per_frame");

    const auto neg_pool_errors = slash::runtime::validate_project(
        make_project(slash::json::Value(slash::json::Object{{"streaming_pool_kb", -1}})));
    REQUIRE(!neg_pool_errors.empty());
    CHECK(neg_pool_errors.front().path == "/rendering/virtual_geometry/streaming_pool_kb");

    const auto zero_load_errors = slash::runtime::validate_project(
        make_project(slash::json::Value(slash::json::Object{{"max_page_loads_per_frame", 0}})));
    REQUIRE(!zero_load_errors.empty());
    CHECK(zero_load_errors.front().path == "/rendering/virtual_geometry/max_page_loads_per_frame");

    slash::json::Value bad_types;
    bad_types["virtual_geometry"]["streaming_pool_kb"] = -5;
    bad_types["virtual_geometry"]["max_page_loads_per_frame"] = 0;
    bad_types["virtual_geometry"]["async_reads"] = "yes";
    const scene3d::ClusterStreamingSettings defaults =
        scene3d::cluster_streaming_settings(bad_types);
    CHECK(defaults.pool_bytes == 0U);
    CHECK(defaults.max_page_loads == 32U);
    CHECK_FALSE(defaults.async_reads);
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
    later[4] = 3;
    CHECK_FALSE(opens(later));
    later[4] = 0;
    CHECK_FALSE(opens(later));
    CHECK_FALSE(opens({bytes.begin(), bytes.begin() + 100}));
    CHECK_FALSE(opens({bytes.begin(), bytes.end() - 4}));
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
    const slash::canvas::Capture whole = capture();
    CHECK(whole.pages == 0);
    CHECK(whole.pending_pages == 0);

    slash::canvas::Settings settings = slash::canvas::settings(world);
    settings.cluster_streaming = {.pool_bytes = 4 * 1024 * 1024, .max_page_loads = 4};
    slash::canvas::set_settings(world, settings);
    const slash::canvas::Capture first = capture();
    CHECK(first.pages > 0);
    CHECK(first.pending_pages > 0);
    CHECK(first.clusters < whole.clusters);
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
    const std::size_t refined = 16 + 4 + 8 + 4 + (12 * 4);
    for (std::size_t k = 0; k < 4; ++k) {
        bytes[refined + k] = 0;
    }
    const auto file = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
    CHECK_FALSE(scene3d::read_cluster_page_index(scene3d::cluster_pages_in_memory(file)).ok());
    CHECK_FALSE(scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file), {}).ok());
}

namespace {

struct PackedClusterMesh {
    std::vector<slash::render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<slash::render::ClusterGroupDesc> groups;
    std::vector<slash::render::ClusterDesc> clusters;
    std::array<float, 3> low{};
    std::array<float, 3> high{};

    [[nodiscard]] slash::render::ClusterMeshDesc desc() const {
        return {.vertices = vertices,
                .indices = indices,
                .groups = groups,
                .clusters = clusters,
                .low = low,
                .high = high};
    }
};

PackedClusterMesh pack_hierarchy(const scene3d::ModelSurface& surface,
                                 const scene3d::ClusterHierarchy& hierarchy) {
    PackedClusterMesh out;
    out.vertices = surface.vertices;
    if (!surface.vertices.empty()) {
        out.low = surface.vertices.front().position;
        out.high = surface.vertices.front().position;
        for (const slash::render::Vertex3D& v : surface.vertices) {
            for (std::size_t i = 0; i < 3; ++i) {
                out.low.at(i) = std::min(out.low.at(i), v.position.at(i));
                out.high.at(i) = std::max(out.high.at(i), v.position.at(i));
            }
        }
    }
    out.groups.reserve(hierarchy.groups.size());
    for (const scene3d::ClusterGroup& g : hierarchy.groups) {
        out.groups.push_back(
            {.center = {g.simplified.center.x, g.simplified.center.y, g.simplified.center.z},
             .radius = g.simplified.radius,
             .error = g.simplified.error});
    }
    out.clusters.reserve(hierarchy.clusters.size());
    for (const scene3d::Cluster& c : hierarchy.clusters) {
        const auto first = static_cast<std::uint32_t>(out.indices.size());
        out.indices.insert(out.indices.end(), c.indices.begin(), c.indices.end());
        out.clusters.push_back({
            .first_index = first,
            .index_count = static_cast<std::uint32_t>(c.indices.size()),
            .center = {c.bounds.center.x, c.bounds.center.y, c.bounds.center.z},
            .radius = c.bounds.radius,
            .cone_apex = {c.cone.apex.x, c.cone.apex.y, c.cone.apex.z},
            .cone_axis = {c.cone.axis.x, c.cone.axis.y, c.cone.axis.z},
            .cone_cutoff = c.cone.cutoff,
            .refined = c.refined,
            .group = c.group,
        });
    }
    return out;
}

slash::render::Mat4 translation_mat(float x, float y, float z) {
    return {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, x, y, z, 1.0F};
}

slash::render::ClusterDrawView local_view_from(const slash::render::Scene3D& scene,
                                               const std::array<float, 3>& camera_world,
                                               const slash::render::Mat4& transform, float height,
                                               float threshold, bool back_faces,
                                               bool enable_culling) {
    const float tx = transform[12];
    const float ty = transform[13];
    const float tz = transform[14];
    const slash::render::Mat4 clip = slash::render::multiply(scene.projection, scene.camera);
    const auto row_of = [&](std::size_t row) {
        return std::array<float, 4>{clip.at(row), clip.at(4 + row), clip.at(8 + row),
                                    clip.at(12 + row)};
    };
    const std::array<float, 4> x = row_of(0);
    const std::array<float, 4> y = row_of(1);
    const std::array<float, 4> w = row_of(3);
    const std::array<std::array<float, 4>, 5> world_planes{{
        {w[0] + x[0], w[1] + x[1], w[2] + x[2], w[3] + x[3]},
        {w[0] - x[0], w[1] - x[1], w[2] - x[2], w[3] - x[3]},
        {w[0] + y[0], w[1] + y[1], w[2] + y[2], w[3] + y[3]},
        {w[0] - y[0], w[1] - y[1], w[2] - y[2], w[3] - y[3]},
        w,
    }};
    slash::render::ClusterDrawView view;
    view.camera = {camera_world[0] - tx, camera_world[1] - ty, camera_world[2] - tz};
    view.projection = scene.projection[5];
    view.height = height;
    view.near = 0.05F;
    view.threshold = threshold;
    view.scale = 1.0F;
    view.cull_back_faces = back_faces;
    view.enable_culling = enable_culling;
    for (const std::array<float, 4>& plane : world_planes) {
        const float len =
            std::sqrt((plane[0] * plane[0]) + (plane[1] * plane[1]) + (plane[2] * plane[2]));
        if (len <= 0.0F) {
            continue;
        }
        std::array<float, 4> local{};
        for (std::size_t col = 0; col < 4; ++col) {
            local.at(col) =
                ((transform.at(col * 4) * plane[0]) + (transform.at((col * 4) + 1) * plane[1]) +
                 (transform.at((col * 4) + 2) * plane[2]) +
                 (transform.at((col * 4) + 3) * plane[3])) /
                len;
        }
        view.planes.at(view.plane_count++) = local;
    }
    return view;
}

std::size_t max_pixel_diff(const slash::render::Image& a, const slash::render::Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    REQUIRE(a.pixels.size() == b.pixels.size());
    std::size_t worst = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        const int diff = static_cast<int>(a.pixels[i]) - static_cast<int>(b.pixels[i]);
        worst = std::max(worst, static_cast<std::size_t>(std::abs(diff)));
    }
    return worst;
}

}

TEST_CASE("fixed-point cluster math handles 64-bit arithmetic and edge cases") {
    namespace render = slash::render;
    const auto i64_val = [](render::ClusterU64 v) {
        return static_cast<std::int64_t>((static_cast<std::uint64_t>(v.hi) << 32U) | v.lo);
    };

    CHECK(i64_val(render::cluster_i64_mul(std::numeric_limits<std::int32_t>::min(), 1)) ==
          static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()));
    CHECK(i64_val(render::cluster_i64_mul(-3, 7)) == -21);
    CHECK(i64_val(render::cluster_i64_mul(-3, -7)) == 21);
    CHECK(render::cluster_i64_lt(render::cluster_i64_mul(-1, 1), {0U, 0U}));
    CHECK_FALSE(render::cluster_i64_lt({0U, 0U}, render::cluster_i64_mul(-1, 1)));
    CHECK(render::cluster_u64_ge({10U, 2U}, {10U, 2U}));
    CHECK(render::cluster_u64_le({9U, 2U}, {10U, 2U}));

    const std::array<float, 3> origin{0.0F, 0.0F, 0.0F};
    const render::ClusterFixedParams base =
        render::make_cluster_fixed_params(origin, 1.5F, 720.0F, 0.05F, 1.0F, 1.0F, 100.0F);
    CHECK_FALSE(
        render::cluster_group_fine(origin, 1.0F, std::numeric_limits<float>::max(), origin, base));
    CHECK(render::cluster_group_fine(origin, 1.0F, 0.0F, origin, base));
    CHECK(render::cluster_group_fine(origin, 1.0F, -1.0F, origin, base));
    CHECK_FALSE(render::cluster_group_fine({1000.0F, 0.0F, 0.0F}, 1.0F, 1e20F, origin, base));

    const render::ClusterFixedParams zero_proj =
        render::make_cluster_fixed_params(origin, 0.0F, 720.0F, 0.05F, 1.0F, 1.0F, 100.0F);
    CHECK(render::cluster_group_fine(origin, 1.0F, 1.0F, origin, zero_proj));

    const render::ClusterFixedParams zero_thresh =
        render::make_cluster_fixed_params(origin, 1.5F, 720.0F, 0.05F, 0.0F, 1.0F, 100.0F);
    CHECK_FALSE(render::cluster_group_fine({100.0F, 0.0F, 0.0F}, 1.0F, 0.01F, origin, zero_thresh));

    const render::ClusterFixedParams zero_scale =
        render::make_cluster_fixed_params(origin, 1.5F, 720.0F, 0.05F, 1.0F, 0.0F, 100.0F);
    CHECK(render::cluster_group_fine(origin, 1.0F, 1.0F, origin, zero_scale));

    const render::ClusterFixedParams near_p =
        render::make_cluster_fixed_params(origin, 1.5F, 720.0F, 500.0F, 1.0F, 1.0F, 100.0F);
    CHECK(render::cluster_group_fine(origin, 1.0F, 0.5F, origin, near_p));

    for (const float coord : {-1e6F, -12.5F, 0.0F, 0.001F, 1e6F}) {
        const std::array<float, 3> cam{coord, -coord * 0.5F, coord * 0.25F};
        const double extent = render::cluster_draw_max_extent(
            std::max(std::abs(static_cast<double>(coord)) * 2.0, 10.0), cam);
        const render::ClusterFixedParams p =
            render::make_cluster_fixed_params(cam, 1.2F, 720.0F, 0.05F, 1.0F, 1.0F, extent);
        CHECK_FALSE(render::cluster_sphere_cone_culled(cam, 1.0F, cam, {0.0F, 0.0F, 1.0F}, -0.5F,
                                                       cam, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(cam, 1.0F, {cam[0], cam[1], cam[2] - 10.0F},
                                                       {0.0F, 0.0F, 1.0F}, 1.0F, cam, p, true));
        CHECK(render::cluster_sphere_cone_culled(cam, 1.0F, {cam[0], cam[1], cam[2] + 10.0F},
                                                 {0.0F, 0.0F, 1.0F}, 0.5F, cam, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(cam, 1.0F, {cam[0], cam[1], cam[2] - 10.0F},
                                                       {0.0F, 0.0F, 1.0F}, 0.5F, cam, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(cam, 1.0F, {cam[0], cam[1], cam[2] - 10.0F},
                                                       {0.0F, 0.0F, 1.0F}, -1.0F, cam, p, true));
        CHECK(render::cluster_sphere_cone_culled(cam, 1.0F,
                                                 {cam[0] + 10.0F, cam[1], cam[2] - 10.0F},
                                                 {0.0F, 0.0F, 1.0F}, -1.0F, cam, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(cam, 1.0F, {cam[0], cam[1], cam[2] - 10.0F},
                                                       {0.0F, 0.0F, 1.0F}, -0.99F, cam, p, true));
        CHECK(render::cluster_sphere_cone_culled(cam, 1.0F, {cam[0], cam[1], cam[2] + 10.0F},
                                                 {0.0F, 0.0F, 1.0F}, -0.5F, cam, p, true));
    }

    const std::array<std::array<float, 4>, 1> plane{{{1.0F, 0.0F, 0.0F, 0.0F}}};
    const render::ClusterFixedParams pp =
        render::make_cluster_fixed_params(origin, 1.2F, 720.0F, 0.05F, 1.0F, 1.0F, 100.0F, plane);
    CHECK_FALSE(render::cluster_sphere_cone_culled({-1.0F, 0.0F, 0.0F}, 1.0F, origin,
                                                   {0.0F, 1.0F, 0.0F}, 1.0F, origin, pp, false));
    CHECK(render::cluster_sphere_cone_culled({-1.01F, 0.0F, 0.0F}, 1.0F, origin, {0.0F, 1.0F, 0.0F},
                                             1.0F, origin, pp, false));
}

TEST_CASE("cluster_cull CPU twin matches scene3d select_clusters and cluster_culled") {
    namespace render = slash::render;
    const scene3d::ModelSurface sphere = big_ball();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    const PackedClusterMesh packed = pack_hierarchy(sphere, hierarchy);
    const std::vector<std::uint32_t> gpu_groups =
        render::detail::pack_cluster_groups(packed.groups);
    const std::vector<std::uint32_t> gpu_clusters =
        render::detail::pack_cluster_descs(packed.clusters);
    const double mesh_extent = render::detail::cluster_mesh_max_extent(packed.desc());
    const auto capacity = static_cast<std::uint32_t>(packed.indices.size());

    const std::array<std::array<float, 4>, 2> planes{{
        {1.0F, 0.0F, 0.0F, 2.0F},
        {0.0F, 1.0F, 0.0F, 1.0F},
    }};
    for (const float distance : {0.0F, 15.0F, 30.0F, 120.0F, 600.0F, 5000.0F}) {
        for (const float scale : {0.25F, 1.0F, 4.0F}) {
            for (const bool back_faces : {false, true}) {
                CAPTURE(distance);
                CAPTURE(scale);
                CAPTURE(back_faces);
                scene3d::ClusterView view = view_from(distance);
                view.camera = {0.0F, 0.0F, distance};
                view.scale = scale;
                const scene3d::ClusterCulling culling{.planes = {planes.begin(), planes.end()},
                                                      .back_faces = back_faces};

                const std::vector<std::uint32_t> ref_cut =
                    scene3d::select_clusters(hierarchy, view);
                std::vector<std::uint32_t> ref_cut_indices;
                std::vector<std::uint32_t> ref_vis_indices;
                std::uint64_t ref_drawn = 0;
                std::uint64_t ref_culled = 0;
                for (const std::uint32_t c : ref_cut) {
                    const scene3d::Cluster& cluster = hierarchy.clusters.at(c);
                    if (cluster.indices.empty()) {
                        continue;
                    }
                    ref_cut_indices.insert(ref_cut_indices.end(), cluster.indices.begin(),
                                           cluster.indices.end());
                    if (scene3d::cluster_culled(cluster, view, culling)) {
                        ++ref_culled;
                    } else {
                        ++ref_drawn;
                        ref_vis_indices.insert(ref_vis_indices.end(), cluster.indices.begin(),
                                               cluster.indices.end());
                    }
                }

                render::ClusterDrawView draw_view;
                draw_view.camera = {view.camera.x, view.camera.y, view.camera.z};
                draw_view.projection = view.projection;
                draw_view.height = view.height;
                draw_view.near = view.near;
                draw_view.threshold = view.threshold;
                draw_view.scale = view.scale;
                draw_view.planes[0] = planes[0];
                draw_view.planes[1] = planes[1];
                draw_view.plane_count = 2;
                draw_view.cull_back_faces = back_faces;
                draw_view.enable_culling = true;

                const double max_extent =
                    render::cluster_draw_max_extent(mesh_extent, draw_view.camera);
                const render::detail::ClusterCullUniforms uniforms =
                    render::detail::make_cluster_cull_uniforms(
                        static_cast<std::uint32_t>(packed.groups.size()),
                        static_cast<std::uint32_t>(packed.clusters.size()), capacity, 0U, capacity,
                        0U, true, max_extent, draw_view);
                const render::detail::ClusterCullOutput out = render::detail::cull_clusters(
                    gpu_groups, gpu_clusters, packed.indices, uniforms);

                CHECK(out.clusters_drawn == ref_drawn);
                CHECK(out.clusters_culled == ref_culled);
                CHECK(out.cut_args[0] == ref_cut_indices.size());
                CHECK(out.cut_args[1] == (ref_cut_indices.empty() ? 0U : 1U));
                CHECK(out.cut_args[2] == 0U);
                CHECK(out.vis_args[0] == ref_vis_indices.size());
                CHECK(out.vis_args[1] == (ref_vis_indices.empty() ? 0U : 1U));
                CHECK(out.vis_args[2] == capacity);
                for (std::size_t k = 0; k < ref_cut_indices.size(); ++k) {
                    CHECK(out.out_indices.at(k) == ref_cut_indices[k]);
                }
                for (std::size_t k = 0; k < ref_vis_indices.size(); ++k) {
                    CHECK(out.out_indices.at(capacity + k) == ref_vis_indices[k]);
                }
            }
        }
    }

    render::ClusterDrawView inside;
    inside.camera = {0.0F, 0.0F, 0.0F};
    inside.projection = 1.3F;
    inside.height = 720.0F;
    inside.near = 0.05F;
    inside.threshold = 1.0F;
    inside.scale = 1.0F;
    inside.cull_back_faces = true;
    inside.enable_culling = true;
    const render::detail::ClusterCullUniforms no_write_cut =
        render::detail::make_cluster_cull_uniforms(
            static_cast<std::uint32_t>(packed.groups.size()),
            static_cast<std::uint32_t>(packed.clusters.size()), capacity, 0U, 0U, 0U, false,
            mesh_extent, inside);
    const render::detail::ClusterCullOutput all_culled =
        render::detail::cull_clusters(gpu_groups, gpu_clusters, packed.indices, no_write_cut);
    CHECK(all_culled.clusters_drawn == 0U);
    CHECK(all_culled.clusters_culled > 0U);
    CHECK(all_culled.cut_args[0] > 0U);
    CHECK(all_culled.vis_args[0] == 0U);
    CHECK(all_culled.vis_args[1] == 0U);

    const render::detail::ClusterCullUniforms capped = render::detail::make_cluster_cull_uniforms(
        static_cast<std::uint32_t>(packed.groups.size()),
        static_cast<std::uint32_t>(packed.clusters.size()), 9U, 0U, 9U, 0U, true, mesh_extent,
        {.camera = {0.0F, 0.0F, 30.0F},
         .projection = 1.3F,
         .height = 720.0F,
         .near = 0.05F,
         .threshold = 1.0F,
         .scale = 1.0F});
    const render::detail::ClusterCullOutput capped_out =
        render::detail::cull_clusters(gpu_groups, gpu_clusters, packed.indices, capped);
    CHECK(capped_out.cut_args[0] <= 9U);
    CHECK(capped_out.vis_args[0] <= 9U);
    CHECK(capped_out.out_indices.size() <= 18U);
}

TEST_CASE("cluster mesh API validates arguments and frame lifetime") {
    namespace render = slash::render;
    const scene3d::ModelSurface sphere = big_ball();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    const PackedClusterMesh packed = pack_hierarchy(sphere, hierarchy);

    std::vector<std::unique_ptr<render::RenderDevice>> devices;
    devices.push_back(render::create_null_device());
    devices.push_back(render::create_software_device());
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        CHECK_FALSE(device->gpu_cluster_culling());

        render::ClusterMeshDesc bad = packed.desc();
        bad.vertices = {};
        CHECK_FALSE(device->create_cluster_mesh(bad).ok());
        bad = packed.desc();
        bad.indices = {};
        CHECK_FALSE(device->create_cluster_mesh(bad).ok());
        bad = packed.desc();
        bad.groups = {};
        CHECK_FALSE(device->create_cluster_mesh(bad).ok());
        bad = packed.desc();
        bad.clusters = {};
        CHECK_FALSE(device->create_cluster_mesh(bad).ok());

        std::vector<render::ClusterDesc> bad_clusters = packed.clusters;
        bad_clusters[0].first_index = static_cast<std::uint32_t>(packed.indices.size());
        bad_clusters[0].index_count = 3;
        bad = packed.desc();
        bad.clusters = bad_clusters;
        CHECK_FALSE(device->create_cluster_mesh(bad).ok());

        bad_clusters = packed.clusters;
        bad_clusters[0].group = static_cast<std::int32_t>(packed.groups.size());
        bad = packed.desc();
        bad.clusters = bad_clusters;
        CHECK_FALSE(device->create_cluster_mesh(bad).ok());

        bad_clusters = packed.clusters;
        bad_clusters[0].refined = static_cast<std::int32_t>(packed.groups.size());
        bad = packed.desc();
        bad.clusters = bad_clusters;
        CHECK_FALSE(device->create_cluster_mesh(bad).ok());

        auto mesh = device->create_cluster_mesh(packed.desc());
        REQUIRE(mesh.ok());

        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Linear, .render_target = true});
        REQUIRE(target.ok());

        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 30.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 500.0F);
        render::Material3D material;
        const render::Mat4 identity = translation_mat(0.0F, 0.0F, 0.0F);
        const render::ClusterDrawView view =
            local_view_from(scene, {0.0F, 0.0F, 30.0F}, identity, 64.0F, 1.0F, true, true);

        CHECK_FALSE(device->draw_cluster_mesh(mesh.value(), identity, material, view).ok());

        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        CHECK_FALSE(device->create_cluster_mesh(packed.desc()).ok());
        CHECK_FALSE(device
                        ->draw_cluster_mesh(static_cast<render::ClusterMeshId>(999), identity,
                                            material, view)
                        .ok());
        render::ClusterDrawView bad_view = view;
        bad_view.plane_count = 7;
        CHECK_FALSE(device->draw_cluster_mesh(mesh.value(), identity, material, bad_view).ok());

        REQUIRE(device->draw_cluster_mesh(mesh.value(), identity, material, view).ok());
        device->destroy_cluster_mesh(mesh.value());
        REQUIRE(device->end_frame().ok());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("SoftwareDevice and GlDevice draw_cluster_mesh match draw_mesh pixels") {
    namespace render = slash::render;
    const scene3d::ModelSurface sphere = big_ball();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    const PackedClusterMesh packed = pack_hierarchy(sphere, hierarchy);

    render::Scene3D scene;
    const std::array<float, 3> eye{0.0F, 0.0F, 28.0F};
    scene.camera = render::look_at(eye, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 160.0F / 120.0F, 0.05F, 1000.0F);
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.direction = {-0.3F, -0.5F, -0.8F};
    sun.energy = 2.0F;
    sun.shadow = false;
    scene.lights.push_back(sun);

    const render::Mat4 near_xform = translation_mat(-8.0F, 0.0F, 0.0F);
    const render::Mat4 far_xform = translation_mat(22.0F, 0.0F, -120.0F);
    const render::ClusterDrawView near_view =
        local_view_from(scene, eye, near_xform, 120.0F, 1.0F, true, true);
    const render::ClusterDrawView far_view =
        local_view_from(scene, eye, far_xform, 120.0F, 1.0F, true, true);
    const render::ClusterDrawView near_whole_view =
        local_view_from(scene, eye, near_xform, 120.0F, 1.0F, false, false);
    const render::ClusterDrawView far_whole_view =
        local_view_from(scene, eye, far_xform, 120.0F, 1.0F, false, false);

    render::Material3D material;
    material.albedo = {0.8F, 0.5F, 0.3F, 1.0F};
    material.cull = render::CullMode::Back;

    const auto indices_for = [&](const render::ClusterDrawView& view) {
        scene3d::ClusterView sv;
        sv.camera = {view.camera[0], view.camera[1], view.camera[2]};
        sv.projection = view.projection;
        sv.height = view.height;
        sv.near = view.near;
        sv.threshold = view.threshold;
        sv.scale = view.scale;
        return scene3d::cluster_indices(hierarchy, scene3d::select_clusters(hierarchy, sv));
    };

    const auto render_ref = [&](render::RenderDevice& dev, const render::Scene3D& sc,
                                const std::vector<std::uint32_t>& near_idx,
                                const std::vector<std::uint32_t>& far_idx) {
        auto target = dev.create_texture(
            {.width = 160, .height = 120, .filter = render::Filter::Linear, .render_target = true});
        REQUIRE(target.ok());
        auto m_near = dev.create_mesh(packed.vertices, near_idx);
        auto m_far = dev.create_mesh(packed.vertices, far_idx);
        REQUIRE(m_near.ok());
        REQUIRE(m_far.ok());
        REQUIRE(dev.begin_frame(
                       {.target = target.value(), .clear = {0.1F, 0.1F, 0.15F, 1.0F}, .scene = sc})
                    .ok());
        REQUIRE(dev.draw_mesh(m_near.value(), near_xform, material).ok());
        REQUIRE(dev.draw_mesh(m_far.value(), far_xform, material).ok());
        REQUIRE(dev.end_frame().ok());
        auto img = dev.read_texture(target.value());
        REQUIRE(img.ok());
        dev.destroy_mesh(m_near.value());
        dev.destroy_mesh(m_far.value());
        dev.destroy_texture(target.value());
        return std::move(img).value();
    };

    auto software = render::create_software_device();
    const render::Image ref_pixels =
        render_ref(*software, scene, indices_for(near_whole_view), indices_for(far_whole_view));

    bool saw_software = false;
    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        if (backend != render::Backend::Software && backend != render::Backend::OpenGl &&
            backend != render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(backend));
        auto target = device->create_texture(
            {.width = 160, .height = 120, .filter = render::Filter::Linear, .render_target = true});
        REQUIRE(target.ok());
        auto cm = device->create_cluster_mesh(packed.desc());
        REQUIRE(cm.ok());

        const render::Stats before = device->stats();
        REQUIRE(
            device
                ->begin_frame(
                    {.target = target.value(), .clear = {0.1F, 0.1F, 0.15F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(device->draw_cluster_mesh(cm.value(), near_xform, material, near_view).ok());
        REQUIRE(device->draw_cluster_mesh(cm.value(), far_xform, material, far_view).ok());
        REQUIRE(device->end_frame().ok());
        const render::Stats after = device->stats();
        CHECK(after.clusters_drawn > before.clusters_drawn);
        CHECK(after.clusters_culled > before.clusters_culled);

        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        if (backend == render::Backend::Software) {
            saw_software = true;
            CHECK(after.visibility_draws > before.visibility_draws);
            CHECK(max_pixel_diff(img.value(), ref_pixels) <= 16U);
            std::size_t large_diffs = 0;
            for (std::size_t i = 0; i < img.value().pixels.size(); ++i) {
                const int a = img.value().pixels[i];
                const int b = ref_pixels.pixels[i];
                if (std::abs(a - b) > 1) {
                    ++large_diffs;
                }
            }
            CHECK(large_diffs <= 64U);

            render::Scene3D compat_scene = scene;
            compat_scene.method = render::RenderMethod::Compatibility;
            const render::Image compat_ref = render_ref(
                *device, compat_scene, indices_for(near_whole_view), indices_for(far_whole_view));
            const render::Stats before_compat = device->stats();
            REQUIRE(device
                        ->begin_frame({.target = target.value(),
                                       .clear = {0.1F, 0.1F, 0.15F, 1.0F},
                                       .scene = compat_scene})
                        .ok());
            REQUIRE(device->draw_cluster_mesh(cm.value(), near_xform, material, near_view).ok());
            REQUIRE(device->draw_cluster_mesh(cm.value(), far_xform, material, far_view).ok());
            REQUIRE(device->end_frame().ok());
            const render::Stats after_compat = device->stats();
            CHECK(after_compat.visibility_draws == before_compat.visibility_draws);
            auto compat_img = device->read_texture(target.value());
            REQUIRE(compat_img.ok());
            CHECK(compat_img.value().pixels == compat_ref.pixels);
        } else {
            const render::Image own_ref = render_ref(*device, scene, indices_for(near_whole_view),
                                                     indices_for(far_whole_view));
            CHECK(img.value().pixels == own_ref.pixels);
            CHECK(max_pixel_diff(img.value(), ref_pixels) <= 24);
        }

        const render::Stats before_ds = device->stats();
        REQUIRE(
            device
                ->begin_frame(
                    {.target = target.value(), .clear = {0.1F, 0.1F, 0.15F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(cm.value(), near_xform, material, near_view, 1,
                                        render::ShadowCasting::DoubleSided)
                    .ok());
        REQUIRE(device->end_frame().ok());
        const render::Stats after_ds = device->stats();
        CHECK(after_ds.clusters_culled == before_ds.clusters_culled);
        CHECK(after_ds.clusters_drawn > before_ds.clusters_drawn);

        render::Scene3D inside_scene = scene;
        const std::array<float, 3> inside_eye{0.0F, 0.0F, 0.0F};
        inside_scene.camera = render::look_at(inside_eye, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
        const render::Mat4 centered = translation_mat(0.0F, 0.0F, 0.0F);
        const render::ClusterDrawView inside_view =
            local_view_from(inside_scene, inside_eye, centered, 120.0F, 1.0F, true, true);
        const render::Stats before_in = device->stats();
        REQUIRE(device
                    ->begin_frame({.target = target.value(),
                                   .clear = {0.1F, 0.1F, 0.15F, 1.0F},
                                   .scene = inside_scene})
                    .ok());
        REQUIRE(device->draw_cluster_mesh(cm.value(), centered, material, inside_view).ok());
        REQUIRE(device->end_frame().ok());
        const render::Stats after_in = device->stats();
        CHECK(after_in.clusters_drawn == before_in.clusters_drawn);
        CHECK(after_in.clusters_culled > before_in.clusters_culled);

        device->destroy_cluster_mesh(cm.value());
        device->destroy_texture(target.value());
    }
    CHECK(saw_software);
}

TEST_CASE("cluster culling regression tests cover C1, I1-I7, M2, and receiver shadows") {
    namespace render = slash::render;
    const std::array<float, 3> origin{0.0F, 0.0F, 0.0F};

    SUBCASE("I1: all 8 sign combinations of (+-32767, +-32767, +-32767) avoid overflow") {
        const render::ClusterFixedParams p =
            render::make_cluster_fixed_params(origin, 1.2F, 720.0F, 0.05F, 1.0F, 1.0F, 67108864.0);
        REQUIRE(p.quant_scale == 1.0F);
        for (const float sx : {-32767.0F, 32767.0F}) {
            for (const float sy : {-32767.0F, 32767.0F}) {
                for (const float sz : {-32767.0F, 32767.0F}) {
                    const float inv_len = 1.0F / std::sqrt(3.0F);
                    const std::array<float, 3> axis_same{
                        (sx > 0.0F ? inv_len : -inv_len),
                        (sy > 0.0F ? inv_len : -inv_len),
                        (sz > 0.0F ? inv_len : -inv_len),
                    };
                    const std::array<float, 3> axis_opp{-axis_same[0], -axis_same[1],
                                                        -axis_same[2]};
                    CHECK(render::cluster_sphere_cone_culled(origin, 1.0F, {sx, sy, sz}, axis_same,
                                                             0.5F, origin, p, true));
                    CHECK_FALSE(render::cluster_sphere_cone_culled(
                        origin, 1.0F, {sx, sy, sz}, axis_opp, 0.5F, origin, p, true));
                }
            }
        }
    }

    SUBCASE("M2: 4-step branchless cone normalization handles powers of two and neighbors") {
        const auto norm_shift = [](std::uint32_t m) {
            std::uint32_t sh = 0;
            std::uint32_t s = (m >= 0x00400000U) ? 8U : 0U;
            m >>= s;
            sh += s;
            s = (m >= 0x00040000U) ? 4U : 0U;
            m >>= s;
            sh += s;
            s = (m >= 0x00010000U) ? 2U : 0U;
            m >>= s;
            sh += s;
            s = (m >= 0x00008000U) ? 1U : 0U;
            sh += s;
            return sh;
        };
        for (std::uint32_t bit = 0; bit < 30; ++bit) {
            const std::uint32_t p2 = 1U << bit;
            for (const std::int64_t delta : {-1LL, 0LL, 1LL}) {
                const std::int64_t val = static_cast<std::int64_t>(p2) + delta;
                if (val <= 0 || val >= (1LL << 30)) {
                    continue;
                }
                const auto m = static_cast<std::uint32_t>(val);
                const std::uint32_t sh = norm_shift(m);
                const std::uint32_t shifted = m >> sh;
                CHECK(shifted <= 32767U);
                if (m >= 32768U) {
                    CHECK(shifted >= 16384U);
                } else {
                    CHECK(sh == 0U);
                }
            }
        }
    }

    SUBCASE("I3: tilted plane error bound and extreme finite coordinates do not false-cull") {
        const std::array<std::array<float, 4>, 1> tilted{{{0.6F, 0.8F, 0.0F, -5999.9F}}};
        const std::array<float, 3> c_tilted{10000.0F, 0.0F, 0.0F};
        const double ext_tilted = render::cluster_draw_max_extent(10000.1, origin);
        const render::ClusterFixedParams p_tilted = render::make_cluster_fixed_params(
            origin, 1.0F, 720.0F, 0.05F, 1.0F, 1.0F, ext_tilted, tilted);
        CHECK_FALSE(render::cluster_sphere_cone_culled(c_tilted, 0.1F, origin, {0.0F, 1.0F, 0.0F},
                                                       1.0F, origin, p_tilted, false));

        const std::array<std::array<float, 4>, 1> extreme_plane{{{1.0F, 0.0F, 0.0F, -5e29F}}};
        const std::array<float, 3> c_extreme{1e30F, 0.0F, 0.0F};
        const double ext_extreme = render::cluster_draw_max_extent(1e30, origin);
        const render::ClusterFixedParams p_extreme = render::make_cluster_fixed_params(
            origin, 1.0F, 720.0F, 0.05F, 1.0F, 1.0F, ext_extreme, extreme_plane);
        CHECK_FALSE(render::cluster_sphere_cone_culled(c_extreme, 1.0F, origin, {0.0F, 1.0F, 0.0F},
                                                       1.0F, origin, p_extreme, false));

        const float huge = std::numeric_limits<float>::max();
        const double ext_huge = render::cluster_draw_max_extent(huge, {huge, 0.0F, 0.0F});
        CHECK(std::isfinite(ext_huge));
        CHECK(render::choose_cluster_quant_scale(ext_huge) < 1.0F);

        const render::ClusterFixedParams p_unrep = render::make_cluster_fixed_params(
            origin, 1.0F, 720.0F, 0.05F, 1.0F, 1e-30F, 100.0, extreme_plane);
        CHECK(p_unrep.plane_count == 0U);
    }

    SUBCASE("I2 and I7: canonical extent and prepared culling match packed device path") {
        scene3d::ClusterHierarchy h1;
        h1.groups.push_back(
            {.simplified = {.center = {1000.0F, 0.0F, 0.0F}, .radius = 0.25F, .error = 0.75001F},
             .depth = 0,
             .clusters = {0}});
        h1.clusters.push_back(
            {.vertices = {},
             .indices = {0, 1, 2},
             .bounds = {.center = {1000.0F, 0.0F, 0.0F}, .radius = 0.25F, .error = 0.0F},
             .cone = {.apex = {1000.0F, 0.0F, 0.0F}, .axis = {0.0F, 1.0F, 0.0F}, .cutoff = 1.0F},
             .refined = -1,
             .group = 0,
             .depth = 0});
        const scene3d::ClusterView v1{.camera = {999.0F, 0.0F, 0.0F},
                                      .projection = 1.0F,
                                      .height = 2.0F,
                                      .near = 0.05F,
                                      .threshold = 1.0F,
                                      .scale = 1.0F};
        const std::vector<std::uint32_t> sel1 = scene3d::select_clusters(h1, v1);

        const std::vector<render::ClusterGroupDesc> g1{
            {.center = {1000.0F, 0.0F, 0.0F}, .radius = 0.25F, .error = 0.75001F}};
        const std::vector<render::ClusterDesc> c1{{.first_index = 0,
                                                   .index_count = 3,
                                                   .center = {1000.0F, 0.0F, 0.0F},
                                                   .radius = 0.25F,
                                                   .cone_apex = {1000.0F, 0.0F, 0.0F},
                                                   .cone_axis = {0.0F, 1.0F, 0.0F},
                                                   .cone_cutoff = 1.0F,
                                                   .refined = -1,
                                                   .group = 0}};
        const std::vector<std::uint32_t> idx1{0, 1, 2};
        const render::ClusterDrawView dv1{.camera = {999.0F, 0.0F, 0.0F},
                                          .projection = 1.0F,
                                          .height = 2.0F,
                                          .near = 0.05F,
                                          .threshold = 1.0F,
                                          .scale = 1.0F,
                                          .enable_culling = false};
        const double ext1 = render::cluster_draw_max_extent(1000.25, dv1.camera);
        const render::detail::ClusterCullOutput out1 = render::detail::cull_clusters(
            render::detail::pack_cluster_groups(g1), render::detail::pack_cluster_descs(c1), idx1,
            render::detail::make_cluster_cull_uniforms(1U, 1U, 3U, 0U, 0U, 0U, false, ext1, dv1));
        CHECK(out1.clusters_drawn == sel1.size());

        scene3d::ClusterHierarchy h2;
        h2.groups.push_back(
            {.simplified = {.center = {0.0F, 0.0F, 0.0F}, .radius = 4096.0F, .error = 1.0F},
             .depth = 0,
             .clusters = {0}});
        h2.clusters.push_back(
            {.vertices = {},
             .indices = {0, 1, 2},
             .bounds = {.center = {-1.00001F, 0.0F, 0.0F}, .radius = 1.0F, .error = 0.0F},
             .cone = {.apex = {-1.00001F, 0.0F, 0.0F}, .axis = {0.0F, 1.0F, 0.0F}, .cutoff = 1.0F},
             .refined = -1,
             .group = 0,
             .depth = 0});
        const scene3d::ClusterView v2{.camera = {0.0F, 0.0F, 0.0F},
                                      .projection = 1.0F,
                                      .height = 720.0F,
                                      .near = 0.05F,
                                      .threshold = 1.0F,
                                      .scale = 1.0F};
        const scene3d::ClusterCulling cull2{.planes = {{1.0F, 0.0F, 0.0F, 0.0F}},
                                            .back_faces = false};
        const scene3d::ClusterCullParams prep2 = scene3d::prepare_cluster_culling(h2, v2, cull2);
        const bool scene_culled2 = scene3d::cluster_culled(h2.clusters[0], prep2);

        const std::vector<render::ClusterGroupDesc> g2{
            {.center = {0.0F, 0.0F, 0.0F}, .radius = 4096.0F, .error = 1.0F}};
        const std::vector<render::ClusterDesc> c2{{.first_index = 0,
                                                   .index_count = 3,
                                                   .center = {-1.00001F, 0.0F, 0.0F},
                                                   .radius = 1.0F,
                                                   .cone_apex = {-1.00001F, 0.0F, 0.0F},
                                                   .cone_axis = {0.0F, 1.0F, 0.0F},
                                                   .cone_cutoff = 1.0F,
                                                   .refined = -1,
                                                   .group = 0}};
        render::ClusterDrawView dv2;
        dv2.camera = origin;
        dv2.projection = 1.0F;
        dv2.height = 720.0F;
        dv2.near = 0.05F;
        dv2.threshold = 1.0F;
        dv2.scale = 1.0F;
        dv2.planes[0] = {1.0F, 0.0F, 0.0F, 0.0F};
        dv2.plane_count = 1;
        dv2.enable_culling = true;
        const double ext2 = render::cluster_draw_max_extent(4096.0, dv2.camera);
        const render::detail::ClusterCullOutput out2 = render::detail::cull_clusters(
            render::detail::pack_cluster_groups(g2), render::detail::pack_cluster_descs(c2), idx1,
            render::detail::make_cluster_cull_uniforms(1U, 1U, 3U, 0U, 0U, 0U, false, ext2, dv2));
        CHECK_FALSE(scene_culled2);
        CHECK(out2.clusters_drawn == 1U);
        CHECK(out2.clusters_culled == 0U);
    }

    SUBCASE("C1: scan handles 1, 63, 64, 65, and 129 clusters with minimal scratch") {
        for (const std::uint32_t count : {1U, 63U, 64U, 65U, 129U}) {
            CAPTURE(count);
            std::vector<render::ClusterGroupDesc> groups{
                {.center = origin, .radius = 1.0F, .error = 1.0F}};
            std::vector<render::ClusterDesc> clusters;
            std::vector<std::uint32_t> indices;
            clusters.reserve(count);
            indices.reserve(std::size_t{count} * 3);
            for (std::uint32_t c = 0; c < count; ++c) {
                clusters.push_back({.first_index = c * 3U,
                                    .index_count = 3U,
                                    .center = origin,
                                    .radius = 1.0F,
                                    .cone_apex = origin,
                                    .cone_axis = {0.0F, 1.0F, 0.0F},
                                    .cone_cutoff = 1.0F,
                                    .refined = -1,
                                    .group = 0});
                indices.push_back(c * 3U);
                indices.push_back((c * 3U) + 1U);
                indices.push_back((c * 3U) + 2U);
            }
            const std::uint32_t cap = count * 3U;
            const std::uint32_t scratch_words = render::detail::cluster_scratch_words(1U, count);
            const render::ClusterDrawView dv{.camera = origin,
                                             .projection = 1.0F,
                                             .height = 720.0F,
                                             .near = 0.05F,
                                             .threshold = 1.0F,
                                             .scale = 1.0F};
            const render::detail::ClusterCullUniforms u0 =
                render::detail::make_cluster_cull_uniforms(1U, count, cap, 0U, cap, 0U, true, 1.0,
                                                           dv);
            const render::detail::ClusterCullOutput o0 = render::detail::cull_clusters(
                render::detail::pack_cluster_groups(groups),
                render::detail::pack_cluster_descs(clusters), indices, u0);
            CHECK(o0.scratch.size() == scratch_words);
            CHECK(o0.clusters_drawn == count);
            CHECK(o0.cut_args[0] == cap);
            CHECK(o0.vis_args[0] == cap);

            const render::detail::ClusterCullUniforms u1 =
                render::detail::make_cluster_cull_uniforms(1U, count, cap, 0U, cap, scratch_words,
                                                           true, 1.0, dv);
            const render::detail::ClusterCullOutput o1 = render::detail::cull_clusters(
                render::detail::pack_cluster_groups(groups),
                render::detail::pack_cluster_descs(clusters), indices, u1);
            CHECK(o1.scratch.size() == static_cast<std::size_t>(scratch_words) * 2);
            CHECK(o1.vis_args[0] == cap);
            for (std::size_t k = 0; k < cap; ++k) {
                CHECK(o1.out_indices.at(cap + k) == indices[k]);
            }
        }
    }

    SUBCASE("I4: overlapping and over-budget cluster index ranges are rejected") {
        std::vector<render::Vertex3D> verts(3);
        verts[0].position = {0.0F, 0.0F, 0.0F};
        verts[1].position = {1.0F, 0.0F, 0.0F};
        verts[2].position = {0.0F, 1.0F, 0.0F};
        const std::vector<std::uint32_t> indices{0, 1, 2};
        const std::vector<render::ClusterGroupDesc> groups{
            {.center = origin, .radius = 1.0F, .error = 1.0F}};
        const std::vector<render::ClusterDesc> overlapping{
            {.first_index = 0, .index_count = 3, .group = 0},
            {.first_index = 0, .index_count = 3, .group = 0},
        };
        const render::ClusterMeshDesc bad_overlap{
            .vertices = verts, .indices = indices, .groups = groups, .clusters = overlapping};
        auto sw = render::create_software_device();
        CHECK_FALSE(sw->create_cluster_mesh(bad_overlap).ok());
        auto null_dev = render::create_null_device();
        CHECK_FALSE(null_dev->create_cluster_mesh(bad_overlap).ok());
    }

    SUBCASE("I5: default and undersized bounds still render, inverted bounds are rejected") {
        const auto make_cube = [](float cx) {
            std::vector<render::Vertex3D> verts;
            std::vector<std::uint32_t> indices;
            const auto quad = [&](std::array<float, 3> a, std::array<float, 3> b,
                                  std::array<float, 3> c, std::array<float, 3> d,
                                  std::array<float, 3> n) {
                const auto base = static_cast<std::uint32_t>(verts.size());
                verts.push_back({.position = {a[0] + cx, a[1], a[2]}, .normal = n});
                verts.push_back({.position = {b[0] + cx, b[1], b[2]}, .normal = n});
                verts.push_back({.position = {c[0] + cx, c[1], c[2]}, .normal = n});
                verts.push_back({.position = {d[0] + cx, d[1], d[2]}, .normal = n});
                indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
            };
            quad({-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}, {0, 0, 1});
            quad({1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}, {0, 0, -1});
            quad({-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1}, {-1, 0, 0});
            quad({1, -1, 1}, {1, -1, -1}, {1, 1, -1}, {1, 1, 1}, {1, 0, 0});
            quad({-1, 1, 1}, {1, 1, 1}, {1, 1, -1}, {-1, 1, -1}, {0, 1, 0});
            quad({-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}, {0, -1, 0});
            return std::pair{verts, indices};
        };
        const auto [verts, indices] = make_cube(-100.0F);
        const std::vector<render::ClusterGroupDesc> groups{
            {.center = {-100.0F, 0.0F, 0.0F}, .radius = 2.0F, .error = 1.0F}};
        const std::vector<render::ClusterDesc> clusters{
            {.first_index = 0,
             .index_count = static_cast<std::uint32_t>(indices.size()),
             .center = {-100.0F, 0.0F, 0.0F},
             .radius = 2.0F,
             .cone_apex = {-100.0F, 0.0F, 0.0F},
             .cone_axis = {0.0F, 0.0F, 1.0F},
             .cone_cutoff = 1.0F,
             .refined = -1,
             .group = 0}};

        render::ClusterMeshDesc inverted{.vertices = verts,
                                         .indices = indices,
                                         .groups = groups,
                                         .clusters = clusters,
                                         .low = {1.0F, 0.0F, 0.0F},
                                         .high = {-1.0F, 0.0F, 0.0F}};
        auto sw = render::create_software_device();
        CHECK_FALSE(sw->create_cluster_mesh(inverted).ok());

        render::ClusterMeshDesc omitted{
            .vertices = verts, .indices = indices, .groups = groups, .clusters = clusters};
        render::ClusterMeshDesc undersized{.vertices = verts,
                                           .indices = indices,
                                           .groups = groups,
                                           .clusters = clusters,
                                           .low = {-0.01F, -0.01F, -0.01F},
                                           .high = {0.01F, 0.01F, 0.01F}};
        render::ClusterMeshDesc enclosing{.vertices = verts,
                                          .indices = indices,
                                          .groups = groups,
                                          .clusters = clusters,
                                          .low = {-101.0F, -1.0F, -1.0F},
                                          .high = {-99.0F, 1.0F, 1.0F}};

        render::Scene3D scene;
        const std::array<float, 3> eye{0.0F, 0.0F, 6.0F};
        scene.camera = render::look_at(eye, origin, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
        render::Light3D sun;
        sun.type = render::LightType::Directional;
        sun.direction = {0.0F, 0.0F, -1.0F};
        sun.energy = 2.0F;
        scene.lights.push_back(sun);
        render::Material3D mat;
        mat.albedo = {0.9F, 0.1F, 0.1F, 1.0F};
        const render::Mat4 xform = translation_mat(100.0F, 0.0F, 0.0F);
        const render::ClusterDrawView dv =
            local_view_from(scene, eye, xform, 32.0F, 1.0F, false, false);

        for (auto& device : slash::test::drawing_devices()) {
            const render::Backend backend = device->backend();
            if (backend != render::Backend::Software && backend != render::Backend::OpenGl &&
                backend != render::Backend::OpenGlEs) {
                continue;
            }
            CAPTURE(render::backend_name(backend));
            const auto render_desc = [&](const render::ClusterMeshDesc& desc) {
                auto target = device->create_texture({.width = 32,
                                                      .height = 32,
                                                      .filter = render::Filter::Nearest,
                                                      .render_target = true});
                REQUIRE(target.ok());
                auto cm = device->create_cluster_mesh(desc);
                REQUIRE(cm.ok());
                REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene})
                            .ok());
                REQUIRE(device->draw_cluster_mesh(cm.value(), xform, mat, dv).ok());
                REQUIRE(device->end_frame().ok());
                auto img = device->read_texture(target.value());
                REQUIRE(img.ok());
                device->destroy_cluster_mesh(cm.value());
                device->destroy_texture(target.value());
                return std::move(img).value();
            };
            const render::Image ref = render_desc(enclosing);
            const render::Image def = render_desc(omitted);
            const render::Image small = render_desc(undersized);
            const std::size_t center_r = ((16U * 32U) + 16U) * 4U;
            CHECK(ref.pixels[center_r] > 100U);
            CHECK(def.pixels == ref.pixels);
            CHECK(small.pixels == ref.pixels);
        }
    }

    SUBCASE("I6: SoftwareDevice cleans up cluster resources on capture and error exits") {
        auto sw = render::create_software_device();
        std::vector<render::Vertex3D> verts(3);
        verts[0].position = {-1.0F, -1.0F, 0.0F};
        verts[1].position = {1.0F, -1.0F, 0.0F};
        verts[2].position = {0.0F, 1.0F, 0.0F};
        const std::vector<std::uint32_t> indices{0, 1, 2};
        const std::vector<render::ClusterGroupDesc> groups{
            {.center = origin, .radius = 2.0F, .error = 1.0F}};
        const std::vector<render::ClusterDesc> clusters{{.first_index = 0,
                                                         .index_count = 3,
                                                         .center = origin,
                                                         .radius = 2.0F,
                                                         .cone_apex = origin,
                                                         .cone_axis = {0.0F, 0.0F, 1.0F},
                                                         .cone_cutoff = 1.0F,
                                                         .refined = -1,
                                                         .group = 0}};
        const render::ClusterMeshDesc desc{
            .vertices = verts, .indices = indices, .groups = groups, .clusters = clusters};
        auto atlas = sw->create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Linear, .cubes = 1});
        REQUIRE(atlas.ok());
        render::Scene3D cap_scene;
        cap_scene.camera = render::look_at({0.0F, 0.0F, 4.0F}, origin, {0.0F, 1.0F, 0.0F});
        cap_scene.projection = render::perspective(90.0F, 1.0F, 0.05F, 50.0F);
        cap_scene.capture = render::ProbeCapture{.atlas = atlas.value(), .cube = 0, .face = 0};
        render::ClusterDrawView dv{.camera = {0.0F, 0.0F, 4.0F},
                                   .projection = 1.0F,
                                   .height = 32.0F,
                                   .near = 0.05F,
                                   .threshold = 1.0F,
                                   .scale = 1.0F};
        for (int i = 0; i < 3; ++i) {
            auto cm = sw->create_cluster_mesh(desc);
            REQUIRE(cm.ok());
            REQUIRE(sw->begin_frame(
                          {.target = render::TextureId::None, .clear = {}, .scene = cap_scene})
                        .ok());
            REQUIRE(
                sw->draw_cluster_mesh(cm.value(), translation_mat(0.0F, 0.0F, 0.0F), {}, dv).ok());
            sw->destroy_cluster_mesh(cm.value());
            REQUIRE(sw->end_frame().ok());
        }
        sw->destroy_texture(atlas.value());

        auto target = sw->create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        render::Scene3D bad_fsr;
        bad_fsr.method = render::RenderMethod::ForwardPlus;
        bad_fsr.camera = render::look_at({0.0F, 0.0F, 4.0F}, origin, {0.0F, 1.0F, 0.0F});
        bad_fsr.projection = render::perspective(60.0F, 1.0F, 0.05F, 50.0F);
        bad_fsr.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .upscaler = "no_such_upscaler"};
        auto cm = sw->create_cluster_mesh(desc);
        REQUIRE(cm.ok());
        REQUIRE(sw->begin_frame({.target = target.value(), .clear = {}, .scene = bad_fsr}).ok());
        REQUIRE(sw->draw_cluster_mesh(cm.value(), translation_mat(0.0F, 0.0F, 0.0F), {}, dv).ok());
        sw->destroy_cluster_mesh(cm.value());
        CHECK_FALSE(sw->end_frame().ok());
        sw->destroy_texture(target.value());
    }

    SUBCASE("receiver shadow regression: culled On matches ShadowsOnly and differs from Off") {
        std::vector<render::Vertex3D> floor_v{
            {.position = {-6.0F, 0.0F, -6.0F}, .normal = {0.0F, 1.0F, 0.0F}},
            {.position = {6.0F, 0.0F, -6.0F}, .normal = {0.0F, 1.0F, 0.0F}},
            {.position = {6.0F, 0.0F, 6.0F}, .normal = {0.0F, 1.0F, 0.0F}},
            {.position = {-6.0F, 0.0F, 6.0F}, .normal = {0.0F, 1.0F, 0.0F}},
        };
        const std::vector<std::uint32_t> floor_i{0, 1, 2, 0, 2, 3};
        std::vector<render::Vertex3D> cube_v;
        std::vector<std::uint32_t> cube_i;
        const auto quad = [&](std::array<float, 3> a, std::array<float, 3> b,
                              std::array<float, 3> c, std::array<float, 3> d,
                              std::array<float, 3> n) {
            const auto base = static_cast<std::uint32_t>(cube_v.size());
            cube_v.push_back({.position = a, .normal = n});
            cube_v.push_back({.position = b, .normal = n});
            cube_v.push_back({.position = c, .normal = n});
            cube_v.push_back({.position = d, .normal = n});
            cube_i.insert(cube_i.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
        };
        quad({-1, 0.5F, 1}, {1, 0.5F, 1}, {1, 2.5F, 1}, {-1, 2.5F, 1}, {0, 0, 1});
        quad({1, 0.5F, -1}, {-1, 0.5F, -1}, {-1, 2.5F, -1}, {1, 2.5F, -1}, {0, 0, -1});
        quad({-1, 0.5F, -1}, {-1, 0.5F, 1}, {-1, 2.5F, 1}, {-1, 2.5F, -1}, {-1, 0, 0});
        quad({1, 0.5F, 1}, {1, 0.5F, -1}, {1, 2.5F, -1}, {1, 2.5F, 1}, {1, 0, 0});
        quad({-1, 2.5F, 1}, {1, 2.5F, 1}, {1, 2.5F, -1}, {-1, 2.5F, -1}, {0, 1, 0});
        quad({-1, 0.5F, -1}, {1, 0.5F, -1}, {1, 0.5F, 1}, {-1, 0.5F, 1}, {0, -1, 0});

        const std::vector<render::ClusterGroupDesc> groups{
            {.center = {0.0F, 1.5F, 0.0F}, .radius = 2.0F, .error = 1.0F}};
        const std::vector<render::ClusterDesc> clusters{
            {.first_index = 0,
             .index_count = static_cast<std::uint32_t>(cube_i.size()),
             .center = {0.0F, 1.5F, 0.0F},
             .radius = 2.0F,
             .cone_apex = {0.0F, 1.5F, 0.0F},
             .cone_axis = {0.0F, 1.0F, 0.0F},
             .cone_cutoff = 1.0F,
             .refined = -1,
             .group = 0}};
        const render::ClusterMeshDesc cube_desc{
            .vertices = cube_v, .indices = cube_i, .groups = groups, .clusters = clusters};

        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 6.0F, 6.0F}, origin, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
        render::Light3D sun;
        sun.type = render::LightType::Directional;
        sun.direction = {0.0F, -1.0F, -0.05F};
        sun.energy = 2.0F;
        sun.shadow = true;
        scene.lights.push_back(sun);
        render::Material3D floor_mat;
        floor_mat.albedo = {0.2F, 0.8F, 0.2F, 1.0F};
        render::Material3D cube_mat;
        cube_mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
        render::ClusterDrawView cull_all;
        cull_all.camera = {0.0F, 6.0F, 6.0F};
        cull_all.projection = scene.projection[5];
        cull_all.height = 64.0F;
        cull_all.near = 0.05F;
        cull_all.threshold = 1.0F;
        cull_all.scale = 1.0F;
        cull_all.planes[0] = {1.0F, 0.0F, 0.0F, -100.0F};
        cull_all.plane_count = 1;
        cull_all.enable_culling = true;

        bool saw_software = false;
        for (auto& device : slash::test::drawing_devices()) {
            const render::Backend backend = device->backend();
            CAPTURE(render::backend_name(backend));
            if (backend == render::Backend::Software) {
                saw_software = true;
            }
            auto floor_m = device->create_mesh(floor_v, floor_i);
            auto cube_cm = device->create_cluster_mesh(cube_desc);
            REQUIRE(floor_m.ok());
            REQUIRE(cube_cm.ok());
            const auto render_mode = [&](render::ShadowCasting mode) {
                auto target = device->create_texture({.width = 64,
                                                      .height = 64,
                                                      .filter = render::Filter::Nearest,
                                                      .render_target = true});
                REQUIRE(target.ok());
                REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene})
                            .ok());
                REQUIRE(
                    device->draw_mesh(floor_m.value(), translation_mat(0.0F, 0.0F, 0.0F), floor_mat)
                        .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(cube_cm.value(), translation_mat(0.0F, 0.0F, 0.0F),
                                                cube_mat, cull_all, 1, mode)
                            .ok());
                REQUIRE(device->end_frame().ok());
                auto img = device->read_texture(target.value());
                REQUIRE(img.ok());
                device->destroy_texture(target.value());
                return std::move(img).value();
            };
            const render::Image on_img = render_mode(render::ShadowCasting::On);
            const render::Image only_img = render_mode(render::ShadowCasting::ShadowsOnly);
            const render::Image off_img = render_mode(render::ShadowCasting::Off);
            std::size_t receiver_lit = 0;
            for (std::size_t i = 0; i < off_img.pixels.size(); i += 4U) {
                if (off_img.pixels[i] > 4U || off_img.pixels[i + 1U] > 4U ||
                    off_img.pixels[i + 2U] > 4U) {
                    ++receiver_lit;
                }
            }
            CHECK(receiver_lit > 100U);
            CHECK(on_img.pixels == only_img.pixels);
            CHECK(on_img.pixels != off_img.pixels);
            device->destroy_cluster_mesh(cube_cm.value());
            device->destroy_mesh(floor_m.value());
        }
        CHECK(saw_software);
    }

    SUBCASE("I2: decision quantization extent ignores explicit bounds and unused vertices") {
        const auto run_probe_a = [&](const char* label, const std::vector<render::Vertex3D>& verts,
                                     std::array<float, 3> low, std::array<float, 3> high,
                                     bool expect_high_1100) {
            CAPTURE(label);
            const std::vector<std::uint32_t> tri_idx{0, 1, 2};
            const std::vector<render::ClusterGroupDesc> groups{
                {.center = {1000.0F, 0.0F, 0.0F}, .radius = 0.25F, .error = 0.75002F}};
            const std::vector<render::ClusterDesc> clusters{{.first_index = 0,
                                                             .index_count = 3,
                                                             .center = {1000.0F, 0.0F, 0.0F},
                                                             .radius = 0.25F,
                                                             .cone_apex = {1000.0F, 0.0F, 0.0F},
                                                             .cone_axis = {0.0F, 1.0F, 0.0F},
                                                             .cone_cutoff = 1.0F,
                                                             .refined = -1,
                                                             .group = 0}};
            const render::ClusterMeshDesc desc{.vertices = verts,
                                               .indices = tri_idx,
                                               .groups = groups,
                                               .clusters = clusters,
                                               .low = low,
                                               .high = high};
            REQUIRE(render::detail::validate_cluster_mesh_desc(desc).ok());
            const render::detail::Bounds resolved =
                render::detail::resolve_cluster_mesh_bounds(desc);
            if (expect_high_1100) {
                CHECK(resolved.high[0] >= 1100.0F);
            } else {
                CHECK(resolved.high[0] == doctest::Approx(1000.0F));
            }
            const double mesh_ext = render::detail::cluster_mesh_max_extent(desc);
            CHECK(mesh_ext == doctest::Approx(1000.25));

            scene3d::ClusterHierarchy h;
            h.groups.push_back({.simplified = {.center = {1000.0F, 0.0F, 0.0F},
                                               .radius = 0.25F,
                                               .error = 0.75002F},
                                .depth = 0,
                                .clusters = {0}});
            h.clusters.push_back(
                {.vertices = {},
                 .indices = tri_idx,
                 .bounds = {.center = {1000.0F, 0.0F, 0.0F}, .radius = 0.25F, .error = 0.0F},
                 .cone = {.apex = {1000.0F, 0.0F, 0.0F},
                          .axis = {0.0F, 1.0F, 0.0F},
                          .cutoff = 1.0F},
                 .refined = -1,
                 .group = 0,
                 .depth = 0});
            const scene3d::ClusterView sv{.camera = {999.0F, 0.0F, 0.0F},
                                          .projection = 1.0F,
                                          .height = 2.0F,
                                          .near = 0.05F,
                                          .threshold = 1.0F,
                                          .scale = 1.0F};
            const std::vector<std::uint32_t> sel = scene3d::select_clusters(h, sv);

            const render::ClusterDrawView dv{.camera = {999.0F, 0.0F, 0.0F},
                                             .projection = 1.0F,
                                             .height = 2.0F,
                                             .near = 0.05F,
                                             .threshold = 1.0F,
                                             .scale = 1.0F,
                                             .enable_culling = false};
            const double draw_ext = render::cluster_draw_max_extent(mesh_ext, dv.camera);
            CHECK(draw_ext == doctest::Approx(1999.25));
            const render::detail::ClusterCullUniforms u =
                render::detail::make_cluster_cull_uniforms(1U, 1U, 3U, 0U, 0U, 0U, false, draw_ext,
                                                           dv);
            CHECK(u.camera[3] == 65536.0F);
            const render::detail::ClusterCullOutput out = render::detail::cull_clusters(
                render::detail::pack_cluster_groups(desc.groups),
                render::detail::pack_cluster_descs(desc.clusters), desc.indices, u);
            CHECK(sel.size() == 1U);
            CHECK(out.clusters_drawn == sel.size());

            auto null_dev = render::create_null_device();
            auto created = null_dev->create_cluster_mesh(desc);
            REQUIRE(created.ok());
            null_dev->destroy_cluster_mesh(created.value());
        };

        const std::vector<render::Vertex3D> base_verts{
            {.position = {1000.0F, 0.0F, 0.0F}},
            {.position = {1000.0F, 0.1F, 0.0F}},
            {.position = {1000.0F, 0.0F, 0.1F}},
        };
        std::vector<render::Vertex3D> unused_verts = base_verts;
        unused_verts.push_back({.position = {1100.0F, 0.0F, 0.0F}});

        run_probe_a("default bounds", base_verts, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, false);
        run_probe_a("loose explicit bounds", base_verts, {999.75F, -0.25F, -0.25F},
                    {1100.0F, 0.25F, 0.25F}, true);
        run_probe_a("unused vertex at 1100", unused_verts, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F},
                    true);

        scene3d::ModelSurface surf_b;
        surf_b.vertices = {
            {.position = {-1.0F, -1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}},
            {.position = {0.0F, 1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}},
            {.position = {1.0F, -1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}},
            {.position = {100000000.0F, 0.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}},
        };
        surf_b.indices = {0, 1, 2};
        const scene3d::ClusterHierarchy h_b = scene3d::build_cluster_hierarchy(surf_b);
        REQUIRE(h_b.clusters.size() == 1U);
        const PackedClusterMesh packed_b = pack_hierarchy(surf_b, h_b);
        const render::ClusterMeshDesc desc_b = packed_b.desc();
        REQUIRE(render::detail::validate_cluster_mesh_desc(desc_b).ok());
        const render::detail::Bounds resolved_b =
            render::detail::resolve_cluster_mesh_bounds(desc_b);
        CHECK(resolved_b.high[0] == 100000000.0F);
        const double mesh_ext_b = render::detail::cluster_mesh_max_extent(desc_b);
        CHECK(mesh_ext_b < 10.0);

        const scene3d::ClusterView sv_b{.camera = {0.0F, 0.0F, 0.0F},
                                        .projection = 1.0F,
                                        .height = 720.0F,
                                        .near = 0.05F,
                                        .threshold = 1.0F,
                                        .scale = 1.0F};
        const scene3d::ClusterCulling cull_b{.planes = {{0.0F, 0.0F, 1.0F, -2.0F}},
                                             .back_faces = false};
        const scene3d::ClusterCullParams prep_b =
            scene3d::prepare_cluster_culling(h_b, sv_b, cull_b);
        REQUIRE(prep_b.batches.size() == 1U);
        const bool scene_culled_b = scene3d::cluster_culled(h_b.clusters[0], prep_b);

        render::ClusterDrawView dv_b;
        dv_b.camera = origin;
        dv_b.projection = 1.0F;
        dv_b.height = 720.0F;
        dv_b.near = 0.05F;
        dv_b.threshold = 1.0F;
        dv_b.scale = 1.0F;
        dv_b.planes[0] = {0.0F, 0.0F, 1.0F, -2.0F};
        dv_b.plane_count = 1;
        dv_b.cull_back_faces = false;
        dv_b.enable_culling = true;
        const double draw_ext_b = render::cluster_draw_max_extent(mesh_ext_b, dv_b.camera);
        const render::detail::ClusterCullUniforms u_b = render::detail::make_cluster_cull_uniforms(
            static_cast<std::uint32_t>(desc_b.groups.size()),
            static_cast<std::uint32_t>(desc_b.clusters.size()),
            static_cast<std::uint32_t>(desc_b.indices.size()), 0U, 0U, 0U, false, draw_ext_b, dv_b);
        CHECK(u_b.camera[3] == prep_b.batches[0].quant_scale);
        CHECK(u_b.camera[3] == 67108864.0F);
        const render::detail::ClusterCullOutput out_b = render::detail::cull_clusters(
            render::detail::pack_cluster_groups(desc_b.groups),
            render::detail::pack_cluster_descs(desc_b.clusters), desc_b.indices, u_b);
        CHECK(scene_culled_b);
        CHECK(out_b.clusters_drawn == 0U);
        CHECK(out_b.clusters_culled == 1U);
    }

    SUBCASE("I8: long triangle stays visible with conservative cone culling across all devices") {
        scene3d::ModelSurface surf;
        surf.vertices = {
            {.position = {-1.0F, -1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}},
            {.position = {-1.0F, 1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}},
            {.position = {10000.0F, 0.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}},
        };
        surf.indices = {0, 1, 2};
        const scene3d::ClusterHierarchy h = scene3d::build_cluster_hierarchy(surf);
        REQUIRE(h.clusters.size() == 1U);
        const PackedClusterMesh packed = pack_hierarchy(surf, h);
        const render::ClusterMeshDesc desc = packed.desc();
        REQUIRE(render::detail::validate_cluster_mesh_desc(desc).ok());

        render::Scene3D scene;
        const std::array<float, 3> eye{0.0F, 0.0F, 0.1F};
        scene.camera = render::look_at(eye, origin, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
        render::Light3D sun;
        sun.type = render::LightType::Directional;
        sun.direction = {0.0F, 0.0F, -1.0F};
        sun.energy = 2.0F;
        scene.lights.push_back(sun);
        render::Material3D mat;
        mat.albedo = {0.9F, 0.2F, 0.2F, 1.0F};
        mat.cull = render::CullMode::Back;
        const render::Mat4 xform = translation_mat(0.0F, 0.0F, 0.0F);

        const render::ClusterDrawView dv_culled =
            local_view_from(scene, eye, xform, 64.0F, 1.0F, true, true);
        const render::ClusterDrawView dv_off =
            local_view_from(scene, eye, xform, 64.0F, 1.0F, true, false);

        const scene3d::ClusterView sv{.camera = {eye[0], eye[1], eye[2]},
                                      .projection = dv_culled.projection,
                                      .height = dv_culled.height,
                                      .near = dv_culled.near,
                                      .threshold = dv_culled.threshold,
                                      .scale = dv_culled.scale};
        REQUIRE(scene3d::select_clusters(h, sv).size() == 1U);
        scene3d::ClusterCulling scull;
        scull.back_faces = true;
        for (std::uint32_t p = 0; p < dv_culled.plane_count; ++p) {
            scull.planes.push_back(dv_culled.planes.at(p));
        }
        const scene3d::ClusterCullParams sprep = scene3d::prepare_cluster_culling(h, sv, scull);
        CHECK_FALSE(scene3d::cluster_culled(h.clusters[0], sprep));

        const double draw_ext = render::cluster_draw_max_extent(
            render::detail::cluster_mesh_max_extent(desc), dv_culled.camera);
        const render::detail::ClusterCullUniforms u = render::detail::make_cluster_cull_uniforms(
            static_cast<std::uint32_t>(desc.groups.size()),
            static_cast<std::uint32_t>(desc.clusters.size()),
            static_cast<std::uint32_t>(desc.indices.size()), 0U, 0U, 0U, false, draw_ext,
            dv_culled);
        const render::detail::ClusterCullOutput out = render::detail::cull_clusters(
            render::detail::pack_cluster_groups(desc.groups),
            render::detail::pack_cluster_descs(desc.clusters), desc.indices, u);
        CHECK(out.clusters_drawn == 1U);
        CHECK(out.clusters_culled == 0U);

        bool saw_software = false;
        std::optional<render::Image> ref_img;
        for (auto& device : slash::test::drawing_devices()) {
            const render::Backend backend = device->backend();
            CAPTURE(render::backend_name(backend));
            auto cm = device->create_cluster_mesh(desc);
            REQUIRE(cm.ok());
            const auto render_view = [&](const render::ClusterDrawView& dv) {
                auto target = device->create_texture({.width = 64,
                                                      .height = 64,
                                                      .filter = render::Filter::Nearest,
                                                      .render_target = true});
                REQUIRE(target.ok());
                REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene})
                            .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(cm.value(), xform, mat, dv, 1,
                                                render::ShadowCasting::Off)
                            .ok());
                REQUIRE(device->end_frame().ok());
                auto img = device->read_texture(target.value());
                REQUIRE(img.ok());
                device->destroy_texture(target.value());
                return std::move(img).value();
            };
            const render::Image img_on = render_view(dv_culled);
            const render::Image img_off = render_view(dv_off);
            std::size_t lit_on = 0;
            std::size_t lit_off = 0;
            for (std::size_t i = 0; i < img_on.pixels.size(); i += 4U) {
                if (img_on.pixels[i] > 0U || img_on.pixels[i + 1U] > 0U ||
                    img_on.pixels[i + 2U] > 0U) {
                    ++lit_on;
                }
                if (img_off.pixels[i] > 0U || img_off.pixels[i + 1U] > 0U ||
                    img_off.pixels[i + 2U] > 0U) {
                    ++lit_off;
                }
            }
            CHECK(lit_off == 4096U);
            CHECK(lit_on == 4096U);
            CHECK(img_on.pixels == img_off.pixels);
            if (backend == render::Backend::Software) {
                saw_software = true;
                ref_img = img_on;
            } else if (ref_img) {
                std::size_t diff = 0;
                for (std::size_t i = 0; i < img_on.pixels.size(); i += 4U) {
                    for (std::size_t c = 0; c < 4U; ++c) {
                        if (std::abs(int{img_on.pixels[i + c]} - int{ref_img->pixels[i + c]}) > 2) {
                            ++diff;
                            break;
                        }
                    }
                }
                CHECK(diff == 0U);
            }
            device->destroy_cluster_mesh(cm.value());
        }
        CHECK(saw_software);
    }

    SUBCASE(
        "I8: conservative cone error bounds cover positive, zero, negative, and extreme cases") {
        const render::ClusterFixedParams p =
            render::make_cluster_fixed_params(origin, 1.0F, 720.0F, 0.05F, 1.0F, 1.0F, 10000.0);
        const std::array<float, 3> axis_z{0.0F, 0.0F, 1.0F};

        CHECK(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, 10.0F}, axis_z, 0.5F,
                                                 origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, -10.0F}, axis_z,
                                                       0.5F, origin, p, true));
        const float exact_pos = 10.0F / std::sqrt(3.0F);
        CHECK_FALSE(render::cluster_sphere_cone_culled(
            origin, 1.0F, {exact_pos * std::sqrt(3.0F), 0.0F, exact_pos}, axis_z, 0.5F, origin, p,
            true));

        CHECK(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, 10.0F}, axis_z, 0.0F,
                                                 origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, -10.0F}, axis_z,
                                                       0.0F, origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {4999.5F, -0.5F, -0.1F},
                                                       axis_z, 0.0F, origin, p, true));

        CHECK(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, 10.0F}, axis_z, -0.5F,
                                                 origin, p, true));
        CHECK(render::cluster_sphere_cone_culled(origin, 1.0F, {10.0F, 0.0F, -2.0F}, axis_z, -0.5F,
                                                 origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {10.0F, 0.0F, -8.0F}, axis_z,
                                                       -0.5F, origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(
            origin, 1.0F, {exact_pos * std::sqrt(3.0F), 0.0F, -exact_pos}, axis_z, -0.5F, origin, p,
            true));

        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, 10.0F}, axis_z,
                                                       0.99999F, origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, -10.0F}, axis_z,
                                                       -2.0F, origin, p, true));
        CHECK(render::cluster_sphere_cone_culled(origin, 1.0F, {10.0F, 0.0F, -10.0F}, axis_z, -2.0F,
                                                 origin, p, true));

        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {1.0e9F, 0.0F, 1.0e9F}, axis_z,
                                                       0.0F, origin, p, true));
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {qnan, 0.0F, 10.0F}, axis_z,
                                                       0.0F, origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, inf}, axis_z,
                                                       0.0F, origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, 10.0F},
                                                       {0.0F, 0.0F, qnan}, 0.0F, origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, 10.0F}, axis_z,
                                                       qnan, origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(origin, 1.0F, {0.0F, 0.0F, 10.0F},
                                                       {2.0F, 0.0F, 1.0F}, 0.0F, origin, p, true));
        CHECK_FALSE(render::cluster_sphere_cone_culled(
            origin, 1.0F, {0.0F, 0.0F, 10.0F}, {0.0F, -1.001F, 0.0F}, 0.0F, origin, p, true));
    }

    SUBCASE("I9: scaled cone axis outside [-1, 1] stays visible across all devices") {
        scene3d::ModelSurface surf;
        surf.vertices = {
            {.position = {-1.0F, -1.0F, 2.0F}, .normal = {0.8944272F, 0.0F, 0.4472136F}},
            {.position = {-1.0F, 1.0F, 2.0F}, .normal = {0.8944272F, 0.0F, 0.4472136F}},
            {.position = {1.0F, 0.0F, -2.0F}, .normal = {0.8944272F, 0.0F, 0.4472136F}},
        };
        surf.indices = {0, 1, 2};
        scene3d::ClusterHierarchy h = scene3d::build_cluster_hierarchy(surf);
        REQUIRE(h.clusters.size() == 1U);
        h.clusters[0].cone.axis = {2.0F, 0.0F, 1.0F};
        h.clusters[0].cone.cutoff = 0.0F;
        const PackedClusterMesh packed = pack_hierarchy(surf, h);
        const render::ClusterMeshDesc desc = packed.desc();
        REQUIRE(render::detail::validate_cluster_mesh_desc(desc).ok());

        const std::array<float, 3> eye{h.clusters[0].cone.apex.x + 3.0F, h.clusters[0].cone.apex.y,
                                       h.clusters[0].cone.apex.z - 4.0F};
        render::Scene3D scene;
        scene.camera = render::look_at(eye, origin, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
        render::Light3D sun;
        sun.type = render::LightType::Directional;
        sun.direction = {-0.8944272F, 0.0F, -0.4472136F};
        sun.energy = 2.0F;
        scene.lights.push_back(sun);
        render::Material3D mat;
        mat.albedo = {0.9F, 0.2F, 0.2F, 1.0F};
        mat.cull = render::CullMode::Back;
        const render::Mat4 xform = translation_mat(0.0F, 0.0F, 0.0F);

        const render::ClusterDrawView dv_on =
            local_view_from(scene, eye, xform, 64.0F, 1.0F, true, true);
        const render::ClusterDrawView dv_off =
            local_view_from(scene, eye, xform, 64.0F, 1.0F, true, false);
        const scene3d::ClusterView sv{.camera = {eye[0], eye[1], eye[2]},
                                      .projection = dv_on.projection,
                                      .height = dv_on.height,
                                      .near = dv_on.near,
                                      .threshold = dv_on.threshold,
                                      .scale = dv_on.scale};
        REQUIRE(scene3d::select_clusters(h, sv).size() == 1U);
        scene3d::ClusterCulling scull;
        scull.back_faces = true;
        for (std::uint32_t p = 0; p < dv_on.plane_count; ++p) {
            scull.planes.push_back(dv_on.planes.at(p));
        }
        const scene3d::ClusterCullParams sprep = scene3d::prepare_cluster_culling(h, sv, scull);
        CHECK_FALSE(scene3d::cluster_culled(h.clusters[0], sprep));

        const double draw_ext = render::cluster_draw_max_extent(
            render::detail::cluster_mesh_max_extent(desc), dv_on.camera);
        const render::detail::ClusterCullUniforms u = render::detail::make_cluster_cull_uniforms(
            static_cast<std::uint32_t>(desc.groups.size()),
            static_cast<std::uint32_t>(desc.clusters.size()),
            static_cast<std::uint32_t>(desc.indices.size()), 0U, 0U, 0U, false, draw_ext, dv_on);
        const render::detail::ClusterCullOutput out = render::detail::cull_clusters(
            render::detail::pack_cluster_groups(desc.groups),
            render::detail::pack_cluster_descs(desc.clusters), desc.indices, u);
        CHECK(out.clusters_drawn == 1U);
        CHECK(out.clusters_culled == 0U);

        bool saw_software = false;
        std::optional<render::Image> ref_img;
        for (auto& device : slash::test::drawing_devices()) {
            const render::Backend backend = device->backend();
            CAPTURE(render::backend_name(backend));
            auto cm = device->create_cluster_mesh(desc);
            REQUIRE(cm.ok());
            const auto render_view = [&](const render::ClusterDrawView& dv) {
                auto target = device->create_texture({.width = 64,
                                                      .height = 64,
                                                      .filter = render::Filter::Nearest,
                                                      .render_target = true});
                REQUIRE(target.ok());
                REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene})
                            .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(cm.value(), xform, mat, dv, 1,
                                                render::ShadowCasting::Off)
                            .ok());
                REQUIRE(device->end_frame().ok());
                auto img = device->read_texture(target.value());
                REQUIRE(img.ok());
                device->destroy_texture(target.value());
                return std::move(img).value();
            };
            const render::Image img_on = render_view(dv_on);
            const render::Image img_off = render_view(dv_off);
            std::size_t lit_on = 0;
            std::size_t lit_off = 0;
            for (std::size_t i = 0; i < img_on.pixels.size(); i += 4U) {
                if (img_on.pixels[i] > 0U || img_on.pixels[i + 1U] > 0U ||
                    img_on.pixels[i + 2U] > 0U) {
                    ++lit_on;
                }
                if (img_off.pixels[i] > 0U || img_off.pixels[i + 1U] > 0U ||
                    img_off.pixels[i + 2U] > 0U) {
                    ++lit_off;
                }
            }
            CHECK(lit_off > 0U);
            CHECK(lit_on == lit_off);
            CHECK(img_on.pixels == img_off.pixels);
            if (backend == render::Backend::Software) {
                saw_software = true;
                ref_img = img_on;
            } else if (ref_img) {
                std::size_t diff = 0;
                for (std::size_t i = 0; i < img_on.pixels.size(); i += 4U) {
                    for (std::size_t c = 0; c < 4U; ++c) {
                        if (std::abs(int{img_on.pixels[i + c]} - int{ref_img->pixels[i + c]}) > 2) {
                            ++diff;
                            break;
                        }
                    }
                }
                CHECK(diff <= 4U);
            }
            device->destroy_cluster_mesh(cm.value());
        }
        CHECK(saw_software);
    }
}

TEST_CASE("GPU cluster culling matches software pixels across all drawing devices") {
    namespace render = slash::render;
    slash::world::SphereGeometry ball;
    ball.radius = 1.5F;
    ball.height = 3.0F;
    ball.radial_segments = 48;
    ball.rings = 24;
    scene3d::MeshData made = scene3d::make_mesh(scene3d::Primitive{ball}).value();
    scene3d::ModelSurface sphere;
    sphere.vertices = std::move(made.vertices);
    sphere.indices = std::move(made.indices);
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    REQUIRE(hierarchy.clusters.size() > 4U);
    const PackedClusterMesh packed = pack_hierarchy(sphere, hierarchy);
    const render::ClusterMeshDesc desc = packed.desc();
    REQUIRE(render::detail::validate_cluster_mesh_desc(desc).ok());

    const std::vector<render::Vertex3D> floor_verts{
        {.position = {-6.0F, 0.0F, -10.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {6.0F, 0.0F, -10.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {1.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {-6.0F, 0.0F, 4.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {6.0F, 0.0F, 4.0F},
         .normal = {0.0F, 1.0F, 0.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {1.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> floor_indices{0, 1, 2, 1, 3, 2};

    const auto differing = [](const render::Image& a, const render::Image& b) {
        REQUIRE(a.pixels.size() == b.pixels.size());
        std::size_t count = 0;
        for (std::size_t i = 0; i < a.pixels.size(); i += 4U) {
            for (std::size_t c = 0; c < 4U; ++c) {
                if (std::abs(int{a.pixels[i + c]} - int{b.pixels[i + c]}) > 2) {
                    ++count;
                    break;
                }
            }
        }
        return count;
    };
    const auto lit_pixels = [](const render::Image& img) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < img.pixels.size(); i += 4U) {
            if (img.pixels[i] > 4U || img.pixels[i + 1U] > 4U || img.pixels[i + 2U] > 4U) {
                ++count;
            }
        }
        return count;
    };

    const std::array<float, 3> eye{0.0F, 2.5F, 5.5F};
    render::Scene3D scene;
    scene.camera = render::look_at(eye, {0.0F, 0.5F, -2.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    scene.ambient = {0.25F, 0.25F, 0.25F};
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.direction = {-0.3F, -0.9F, -0.3F};
    sun.energy = 2.0F;
    sun.shadow = true;
    scene.lights.push_back(sun);

    render::Material3D sphere_mat;
    sphere_mat.albedo = {0.85F, 0.45F, 0.25F, 1.0F};
    sphere_mat.roughness = 0.6F;
    sphere_mat.cull = render::CullMode::Back;
    render::Material3D floor_mat;
    floor_mat.albedo = {0.75F, 0.75F, 0.75F, 1.0F};
    floor_mat.roughness = 0.9F;
    floor_mat.cull = render::CullMode::Back;

    const render::Mat4 near_xform = translation_mat(-1.6F, 1.8F, 0.5F);
    const render::Mat4 far_xform = translation_mat(2.2F, 1.8F, -6.5F);
    const render::Mat4 floor_xform = translation_mat(0.0F, 0.0F, 0.0F);
    const render::Mat4 offscreen_xform = translation_mat(0.0F, 1.8F, 12.0F);
    const render::Mat4 shadow_caster_xform = translation_mat(0.0F, 2.2F, -1.5F);

    const std::array<float, 3> shadow_eye{0.0F, 4.0F, 4.0F};
    render::Scene3D shadow_scene = scene;
    shadow_scene.camera = render::look_at(shadow_eye, {0.0F, 0.0F, -1.5F}, {0.0F, 1.0F, 0.0F});

    std::optional<render::Image> ref_dual_on;
    std::optional<render::Image> ref_shadow_on;
    bool saw_software = false;
    std::size_t devices_tested = 0;

    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        ++devices_tested;
        const bool expect_gpu =
            backend == render::Backend::Vulkan || backend == render::Backend::Metal ||
            backend == render::Backend::D3D12 || backend == render::Backend::WebGpu;
        CHECK(device->gpu_cluster_culling() == expect_gpu);
        if (backend == render::Backend::Software) {
            saw_software = true;
        }

        auto cm = device->create_cluster_mesh(desc);
        REQUIRE(cm.ok());
        auto floor_mesh = device->create_mesh(floor_verts, floor_indices);
        REQUIRE(floor_mesh.ok());

        const auto render_dual = [&](bool enable_cull) {
            auto target = device->create_texture({.width = 96,
                                                  .height = 96,
                                                  .filter = render::Filter::Nearest,
                                                  .render_target = true});
            REQUIRE(target.ok());
            const render::ClusterDrawView dv_near =
                local_view_from(scene, eye, near_xform, 96.0F, 1.0F, enable_cull, enable_cull);
            const render::ClusterDrawView dv_far =
                local_view_from(scene, eye, far_xform, 96.0F, 1.0F, enable_cull, enable_cull);
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device
                        ->draw_cluster_mesh(cm.value(), near_xform, sphere_mat, dv_near, 1,
                                            render::ShadowCasting::On)
                        .ok());
            REQUIRE(device
                        ->draw_cluster_mesh(cm.value(), far_xform, sphere_mat, dv_far, 1,
                                            render::ShadowCasting::On)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            device->destroy_texture(target.value());
            return std::move(img).value();
        };

        const render::Image dual_on = render_dual(true);
        const render::Image dual_off = render_dual(false);
        CHECK(lit_pixels(dual_on) > 100U);
        CHECK(differing(dual_on, dual_off) == 0U);
        if (backend == render::Backend::Software) {
            ref_dual_on = dual_on;
        } else if (ref_dual_on && backend != render::Backend::OpenGl &&
                   backend != render::Backend::OpenGlEs) {
            CHECK(differing(dual_on, *ref_dual_on) <= 64U);
        }

        const auto render_shadow = [&](render::ShadowCasting casting, bool enable_cull,
                                       const render::Mat4& caster_xform, bool with_floor) {
            auto target = device->create_texture({.width = 96,
                                                  .height = 96,
                                                  .filter = render::Filter::Nearest,
                                                  .render_target = true});
            REQUIRE(target.ok());
            const render::ClusterDrawView dv = local_view_from(
                shadow_scene, shadow_eye, caster_xform, 96.0F, 1.0F, enable_cull, enable_cull);
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = shadow_scene})
                    .ok());
            if (with_floor) {
                REQUIRE(device
                            ->draw_mesh(floor_mesh.value(), floor_xform, floor_mat, 1,
                                        render::ShadowCasting::Off)
                            .ok());
            }
            REQUIRE(device->draw_cluster_mesh(cm.value(), caster_xform, sphere_mat, dv, 1, casting)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            device->destroy_texture(target.value());
            return std::move(img).value();
        };

        const render::Image sh_on =
            render_shadow(render::ShadowCasting::On, true, shadow_caster_xform, true);
        const render::Image sh_only =
            render_shadow(render::ShadowCasting::ShadowsOnly, true, shadow_caster_xform, true);
        const render::Image sh_off =
            render_shadow(render::ShadowCasting::Off, true, shadow_caster_xform, true);
        const render::Image sh_dbl_on =
            render_shadow(render::ShadowCasting::DoubleSided, true, shadow_caster_xform, true);
        const render::Image sh_dbl_off =
            render_shadow(render::ShadowCasting::DoubleSided, false, shadow_caster_xform, true);
        CHECK(lit_pixels(sh_off) > 100U);
        CHECK(differing(sh_on, sh_off) > 20U);
        CHECK(differing(sh_only, sh_off) > 20U);
        CHECK(differing(sh_dbl_on, sh_dbl_off) == 0U);
        if (backend == render::Backend::Software) {
            ref_shadow_on = sh_on;
        } else if (ref_shadow_on && backend != render::Backend::OpenGl &&
                   backend != render::Backend::OpenGlEs) {
            CHECK(differing(sh_on, *ref_shadow_on) <= 96U);
        }

        const render::Image all_culled =
            render_shadow(render::ShadowCasting::Off, true, offscreen_xform, false);
        CHECK(lit_pixels(all_culled) == 0U);

        const auto target = device->create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        const render::ClusterDrawView dv_destroy =
            local_view_from(scene, eye, near_xform, 32.0F, 1.0F, true, true);
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device
                    ->draw_cluster_mesh(cm.value(), near_xform, sphere_mat, dv_destroy, 1,
                                        render::ShadowCasting::Off)
                    .ok());
        device->destroy_cluster_mesh(cm.value());
        CHECK_FALSE(device
                        ->draw_cluster_mesh(cm.value(), near_xform, sphere_mat, dv_destroy, 1,
                                            render::ShadowCasting::Off)
                        .ok());
        REQUIRE(device->end_frame().ok());
        device->destroy_texture(target.value());
        device->destroy_mesh(floor_mesh.value());
    }
    CHECK(saw_software);
    CHECK(devices_tested >= 1U);
}

TEST_CASE("virtualized Model3D renders matching pixels across all drawing devices") {
    namespace render = slash::render;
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
    ui.viewport = {128.0F, 128.0F};
    slash::ui::set_settings(world, ui);

    const entt::entity camera = world.create("camera").value();
    world.ecs().emplace<slash::world::Transform3D>(camera).position = {0.0F, 1.5F, 0.0F};
    world.ecs().emplace<slash::world::Camera3D>(camera);
    const entt::entity sun = world.create("sun").value();
    world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
    auto& light = world.ecs().emplace<slash::world::SunLight3D>(sun);
    light.light_energy = 2.0F;
    light.shadow_enabled = true;
    const entt::entity ground = world.create("ground").value();
    world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -2.5F, -20.0F};
    auto& model = world.ecs().emplace<slash::world::Model3D>(ground);
    model.mesh = "ground.gltf";
    model.virtualized = true;

    const auto differing = [](const render::Image& a, const render::Image& b) {
        REQUIRE(a.pixels.size() == b.pixels.size());
        std::size_t count = 0;
        for (std::size_t i = 0; i < a.pixels.size(); i += 4U) {
            for (std::size_t c = 0; c < 4U; ++c) {
                if (std::abs(int{a.pixels[i + c]} - int{b.pixels[i + c]}) > 2) {
                    ++count;
                    break;
                }
            }
        }
        return count;
    };

    std::optional<render::Image> ref_near;
    std::optional<render::Image> ref_far;
    bool saw_software = false;

    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
        slash::canvas::CanvasRenderer renderer(*device, assets);
        const auto render_at = [&](float z, bool cull_clusters) {
            world.ecs().get<slash::world::Transform3D>(ground).position = {0.0F, -2.5F, z};
            auto target = device->create_texture({.width = 128,
                                                  .height = 128,
                                                  .filter = render::Filter::Nearest,
                                                  .render_target = true});
            REQUIRE(target.ok());
            slash::canvas::CanvasOptions options;
            options.target = target.value();
            options.pixel_width = 128;
            options.pixel_height = 128;
            options.cull_clusters = cull_clusters;
            REQUIRE(renderer.draw(world, options).ok());
            auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            device->destroy_texture(target.value());
            return std::move(img).value();
        };

        const render::Image near_on = render_at(-20.0F, true);
        const render::Image near_off = render_at(-20.0F, false);
        const render::Image far_on = render_at(-120.0F, true);
        CHECK(differing(near_on, near_off) == 0U);
        if (backend == render::Backend::Software) {
            ref_near = near_on;
            ref_far = far_on;
        } else if (ref_near && ref_far) {
            CHECK(differing(near_on, *ref_near) <= 128U);
            CHECK(differing(far_on, *ref_far) <= 128U);
        }
    }
    CHECK(saw_software);
}

TEST_CASE("virtualized Model3D path traces and transitions reflection probes to ray tracing") {
    namespace render = slash::render;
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

    const auto lit_pixels = [](const render::Image& img) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < img.pixels.size(); i += 4U) {
            if (img.pixels[i] > 4U || img.pixels[i + 1U] > 4U || img.pixels[i + 2U] > 4U) {
                ++count;
            }
        }
        return count;
    };

    const auto make_world = [&](bool virtualized, bool with_probe) {
        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        auto world = std::make_unique<slash::world::World>(*components);
        slash::canvas::install(*world, assets);
        slash::ui::Settings ui;
        ui.viewport = {128.0F, 128.0F};
        slash::ui::set_settings(*world, ui);

        const entt::entity camera = world->create("camera").value();
        world->ecs().emplace<slash::world::Transform3D>(camera).position = {0.0F, 1.5F, 0.0F};
        world->ecs().emplace<slash::world::Camera3D>(camera);
        const entt::entity sun = world->create("sun").value();
        world->ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
        auto& light = world->ecs().emplace<slash::world::SunLight3D>(sun);
        light.light_energy = 2.0F;
        light.shadow_enabled = true;
        const entt::entity g1 = world->create("ground").value();
        world->ecs().emplace<slash::world::Transform3D>(g1).position = {0.0F, -2.5F, -20.0F};
        auto& m1 = world->ecs().emplace<slash::world::Model3D>(g1);
        m1.mesh = "ground.gltf";
        m1.virtualized = virtualized;
        if (with_probe) {
            const entt::entity g2 = world->create("ground2").value();
            world->ecs().emplace<slash::world::Transform3D>(g2).position = {12.0F, -2.5F, -20.0F};
            auto& m2 = world->ecs().emplace<slash::world::Model3D>(g2);
            m2.mesh = "ground.gltf";
            m2.virtualized = virtualized;
            const entt::entity probe_e = world->create("probe").value();
            world->ecs().emplace<slash::world::Transform3D>(probe_e).position = {0.0F, 0.0F,
                                                                                 -10.0F};
            auto& probe = world->ecs().emplace<slash::world::ReflectionProbe>(probe_e);
            probe.update_mode = "always";
            probe.enable_shadows = true;
            probe.size = {40.0F, 40.0F, 40.0F};
        }
        return std::pair{components, std::move(world)};
    };

    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend != render::Backend::Software && !device->ray_tracing()) {
            continue;
        }
        {
            auto [c_virt, w_virt] = make_world(true, false);
            auto [c_ctrl, w_ctrl] = make_world(false, false);
            slash::canvas::CanvasRenderer r_virt(*device, assets);
            slash::canvas::CanvasRenderer r_ctrl(*device, assets);
            auto t_virt =
                device->create_texture({.width = 128, .height = 128, .render_target = true});
            auto t_ctrl =
                device->create_texture({.width = 128, .height = 128, .render_target = true});
            REQUIRE(t_virt.ok());
            REQUIRE(t_ctrl.ok());
            slash::canvas::CanvasOptions opt_v;
            opt_v.target = t_virt.value();
            opt_v.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            opt_v.pixel_width = 128;
            opt_v.pixel_height = 128;
            opt_v.path_trace = render::PathTrace3D{.samples = 1, .bounces = 1};
            slash::canvas::CanvasOptions opt_c = opt_v;
            opt_c.target = t_ctrl.value();
            slash::canvas::FrameContents virt_contents;
            slash::canvas::FrameContents ctrl_contents;
            opt_v.contents = &virt_contents;
            opt_c.contents = &ctrl_contents;
            REQUIRE(r_virt.draw(*w_virt, opt_v).ok());
            REQUIRE(r_ctrl.draw(*w_ctrl, opt_c).ok());
            CHECK(virt_contents.problems.empty());
            CHECK(ctrl_contents.problems.empty());
            CHECK(device->path_samples(t_virt.value()) > 0U);
            CHECK(device->path_samples(t_ctrl.value()) > 0U);
            auto img_v = device->read_texture(t_virt.value());
            auto img_c = device->read_texture(t_ctrl.value());
            REQUIRE(img_v.ok());
            REQUIRE(img_c.ok());
            const std::size_t lit_v = lit_pixels(img_v.value());
            CHECK(lit_v > 100U);
            CHECK(lit_v < 128U * 128U);
            CHECK(img_v.value().pixels == img_c.value().pixels);
            device->destroy_texture(t_virt.value());
            device->destroy_texture(t_ctrl.value());
        }
        {
            auto [c_probe, w_probe] = make_world(true, true);
            slash::canvas::CanvasRenderer renderer(*device, assets);
            auto target =
                device->create_texture({.width = 96, .height = 96, .render_target = true});
            REQUIRE(target.ok());
            const auto draw_checked = [&](const char* label) {
                slash::canvas::FrameContents contents;
                slash::canvas::CanvasOptions opts;
                opts.target = target.value();
                opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
                opts.pixel_width = 96;
                opts.pixel_height = 96;
                opts.contents = &contents;
                const std::uint64_t draws_before = device->stats().draws;
                CAPTURE(label);
                REQUIRE(renderer.draw(*w_probe, opts).ok());
                const std::uint64_t draws_delta = device->stats().draws - draws_before;
                CHECK(contents.problems.empty());
                if (backend != render::Backend::Software) {
                    CHECK(draws_delta == 14U);
                } else {
                    CHECK(draws_delta >= 14U);
                }
                auto img = device->read_texture(target.value());
                REQUIRE(img.ok());
                const std::size_t lit = lit_pixels(img.value());
                CHECK(lit > 100U);
                CHECK(lit < 96U * 96U);
                return std::move(img).value();
            };

            slash::canvas::Settings s = slash::canvas::settings(*w_probe);
            s.mesh_lod_threshold = 1.0F;
            slash::canvas::set_settings(*w_probe, s);
            (void)draw_checked("raster 1");
            (void)draw_checked("raster 2");

            s.ray_tracing.shadows = true;
            s.reflection_atlas.reflection_size = 64;
            slash::canvas::set_settings(*w_probe, s);
            const render::Image ray1 = draw_checked("ray 1");
            (void)draw_checked("ray 2");

            s.ray_tracing.shadows = false;
            s.mesh_lod_threshold = 0.0F;
            slash::canvas::set_settings(*w_probe, s);
            (void)draw_checked("raster threshold 0");

            s.ray_tracing.shadows = true;
            s.mesh_lod_threshold = 1.0F;
            slash::canvas::set_settings(*w_probe, s);
            const render::Image ray_reenter = draw_checked("ray re-enter");
            CHECK(ray_reenter.pixels == ray1.pixels);
            device->destroy_texture(target.value());
        }
    }
}

TEST_CASE("virtualized Model3D starting in ray mode draws first reflection probe") {
    namespace render = slash::render;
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

    const auto lit_pixels = [](const render::Image& img) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < img.pixels.size(); i += 4U) {
            if (img.pixels[i] > 4U || img.pixels[i + 1U] > 4U || img.pixels[i + 2U] > 4U) {
                ++count;
            }
        }
        return count;
    };

    const auto run_mode = [&](render::RenderDevice& device, std::string_view update_mode,
                              std::uint64_t expected_first, std::uint64_t expected_second) {
        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        slash::world::World world(*components);
        slash::canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {96.0F, 96.0F};
        slash::ui::set_settings(world, ui);

        slash::canvas::Settings s = slash::canvas::settings(world);
        s.mesh_lod_threshold = 1.0F;
        s.ray_tracing.shadows = true;
        s.reflection_atlas.reflection_size = 64;
        slash::canvas::set_settings(world, s);

        const entt::entity camera = world.create("camera").value();
        world.ecs().emplace<slash::world::Transform3D>(camera).position = {0.0F, 1.5F, 0.0F};
        world.ecs().emplace<slash::world::Camera3D>(camera);
        const entt::entity sun = world.create("sun").value();
        world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
        auto& light = world.ecs().emplace<slash::world::SunLight3D>(sun);
        light.light_energy = 2.0F;
        light.shadow_enabled = true;
        const entt::entity g1 = world.create("ground").value();
        world.ecs().emplace<slash::world::Transform3D>(g1).position = {0.0F, -2.5F, -20.0F};
        auto& m1 = world.ecs().emplace<slash::world::Model3D>(g1);
        m1.mesh = "ground.gltf";
        m1.virtualized = true;
        const entt::entity g2 = world.create("ground2").value();
        world.ecs().emplace<slash::world::Transform3D>(g2).position = {12.0F, -2.5F, -20.0F};
        auto& m2 = world.ecs().emplace<slash::world::Model3D>(g2);
        m2.mesh = "ground.gltf";
        m2.virtualized = true;
        const entt::entity probe_e = world.create("probe").value();
        world.ecs().emplace<slash::world::Transform3D>(probe_e).position = {0.0F, 0.0F, -10.0F};
        auto& probe = world.ecs().emplace<slash::world::ReflectionProbe>(probe_e);
        probe.update_mode = std::string(update_mode);
        probe.enable_shadows = true;
        probe.size = {40.0F, 40.0F, 40.0F};

        slash::canvas::CanvasRenderer renderer(device, assets);
        auto target = device.create_texture({.width = 96, .height = 96, .render_target = true});
        REQUIRE(target.ok());

        const auto draw_once = [&](std::uint64_t expected_draws) {
            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts;
            opts.target = target.value();
            opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            opts.pixel_width = 96;
            opts.pixel_height = 96;
            opts.contents = &contents;
            const std::uint64_t before = device.stats().draws;
            REQUIRE(renderer.draw(world, opts).ok());
            const std::uint64_t delta = device.stats().draws - before;
            CHECK(contents.problems.empty());
            CHECK(delta == expected_draws);
            auto img = device.read_texture(target.value());
            REQUIRE(img.ok());
            const std::size_t lit = lit_pixels(img.value());
            CHECK(lit > 100U);
            CHECK(lit < 96U * 96U);
        };

        CAPTURE(update_mode);
        draw_once(expected_first);
        draw_once(expected_second);
        device.destroy_texture(target.value());
    };

    bool saw_software = false;
    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        } else if (!device->ray_tracing()) {
            continue;
        }
        run_mode(*device, "once", 14U, 2U);
        run_mode(*device, "always", 14U, 14U);
    }
    CHECK(saw_software);
}

TEST_CASE("failed main-view index update preserves cached GPU view for probe retry") {
    namespace render = slash::render;
    struct FailingUpdateDevice final : render::RenderDevice {
        explicit FailingUpdateDevice(render::RenderDevice& inner) : inner_(inner) {}

        [[nodiscard]] render::Backend backend() const override { return inner_.backend(); }
        [[nodiscard]] bool supports(render::TextureFormat format) const override {
            return inner_.supports(format);
        }
        [[nodiscard]] slash::Result<render::TextureId>
        create_texture(const render::TextureDesc& desc,
                       std::span<const std::uint8_t> texels = {}) override {
            return inner_.create_texture(desc, texels);
        }
        [[nodiscard]] slash::Result<void>
        update_texture(render::TextureId texture, std::span<const std::uint8_t> texels) override {
            return inner_.update_texture(texture, texels);
        }
        [[nodiscard]] slash::Result<void>
        update_texture_region(render::TextureId texture, std::uint32_t x, std::uint32_t y,
                              std::uint32_t width, std::uint32_t height,
                              std::span<const std::uint8_t> texels) override {
            return inner_.update_texture_region(texture, x, y, width, height, texels);
        }
        void destroy_texture(render::TextureId texture) override {
            inner_.destroy_texture(texture);
        }
        [[nodiscard]] slash::Result<render::ShaderId>
        create_shader(const render::CompiledShader& shader) override {
            return inner_.create_shader(shader);
        }
        void destroy_shader(render::ShaderId shader) override { inner_.destroy_shader(shader); }
        [[nodiscard]] slash::Result<render::ParticlesId>
        create_particles(std::uint32_t amount, std::uint32_t trail = 1) override {
            return inner_.create_particles(amount, trail);
        }
        void destroy_particles(render::ParticlesId particles) override {
            inner_.destroy_particles(particles);
        }
        [[nodiscard]] slash::Result<void>
        process_particle_chain(std::span<const render::ParticleRun> chain) override {
            return inner_.process_particle_chain(chain);
        }
        [[nodiscard]] slash::Result<void> draw_particles(render::ParticlesId particles,
                                                         render::TextureId texture,
                                                         const render::ParticleDraw& look,
                                                         const render::Material& mat) override {
            return inner_.draw_particles(particles, texture, look, mat);
        }
        [[nodiscard]] slash::Result<std::vector<render::Particle>>
        read_particles(render::ParticlesId particles) override {
            return inner_.read_particles(particles);
        }
        [[nodiscard]] slash::Result<render::MeshId>
        create_mesh(std::span<const render::Vertex3D> vertices,
                    std::span<const std::uint32_t> indices,
                    std::span<const std::span<const std::uint32_t>> lods = {},
                    std::span<const float> lod_distances = {}) override {
            auto created = inner_.create_mesh(vertices, indices, lods, lod_distances);
            if (created) {
                mesh_triangles_[created.value()] = indices.size() / 3U;
            }
            return created;
        }
        [[nodiscard]] slash::Result<void>
        update_mesh(render::MeshId mesh, std::span<const render::Vertex3D> v) override {
            return inner_.update_mesh(mesh, v);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_indices(render::MeshId mesh, std::span<const std::uint32_t> indices) override {
            if (fail_updates) {
                ++failed_updates;
                return slash::make_error(slash::ErrorCode::PlatformFailure,
                                         "injected update_mesh_indices failure");
            }
            auto updated = inner_.update_mesh_indices(mesh, indices);
            if (updated) {
                mesh_triangles_[mesh] = indices.size() / 3U;
            }
            return updated;
        }
        void destroy_mesh(render::MeshId mesh) override {
            mesh_triangles_.erase(mesh);
            inner_.destroy_mesh(mesh);
        }
        [[nodiscard]] bool gpu_skinning() const override { return inner_.gpu_skinning(); }
        [[nodiscard]] bool gpu_culling() const override { return inner_.gpu_culling(); }
        [[nodiscard]] bool gpu_cluster_culling() const override {
            return inner_.gpu_cluster_culling();
        }
        [[nodiscard]] slash::Result<render::ClusterMeshId>
        create_cluster_mesh(const render::ClusterMeshDesc& desc) override {
            return inner_.create_cluster_mesh(desc);
        }
        void destroy_cluster_mesh(render::ClusterMeshId mesh) override {
            inner_.destroy_cluster_mesh(mesh);
        }
        [[nodiscard]] slash::Result<void>
        draw_cluster_mesh(render::ClusterMeshId mesh, const render::Mat4& transform,
                          const render::Material3D& material, const render::ClusterDrawView& view,
                          std::uint32_t layers = 1,
                          render::ShadowCasting shadows = render::ShadowCasting::On,
                          const std::optional<render::Mat4>& previous = std::nullopt) override {
            return inner_.draw_cluster_mesh(mesh, transform, material, view, layers, shadows,
                                            previous);
        }
        [[nodiscard]] slash::Result<bool> begin_frame(const render::Frame& frame) override {
            in_probe_face0_ = frame.scene.has_value() && frame.scene->capture.has_value() &&
                              frame.scene->capture->face == 0U;
            return inner_.begin_frame(frame);
        }
        [[nodiscard]] slash::Result<void> draw(render::TextureId texture,
                                               std::span<const render::Vertex2D> vertices,
                                               const render::Material& material) override {
            return inner_.draw(texture, vertices, material);
        }
        [[nodiscard]] slash::Result<void>
        draw_mesh(render::MeshId mesh, const render::Mat4& transform,
                  const render::Material3D& material, std::uint32_t layers = 1,
                  render::ShadowCasting shadows = render::ShadowCasting::On,
                  const std::optional<render::Mat4>& previous = std::nullopt, std::uint32_t lod = 0,
                  float lod_bias = 1.0F) override {
            if (in_probe_face0_) {
                const auto it = mesh_triangles_.find(mesh);
                probe_face0_triangles.push_back(it == mesh_triangles_.end() ? 0U : it->second);
            }
            return inner_.draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                    lod_bias);
        }
        [[nodiscard]] slash::Result<void> end_frame() override {
            in_probe_face0_ = false;
            return inner_.end_frame();
        }
        [[nodiscard]] slash::Result<render::Image> read_texture(render::TextureId tex) override {
            return inner_.read_texture(tex);
        }
        render::VsyncMode set_vsync(render::VsyncMode mode) override {
            return inner_.set_vsync(mode);
        }
        [[nodiscard]] render::VsyncMode vsync() const override { return inner_.vsync(); }
        [[nodiscard]] render::Stats stats() const override { return inner_.stats(); }
        [[nodiscard]] bool ray_tracing() const override { return inner_.ray_tracing(); }

        render::RenderDevice& inner_;
        bool fail_updates = false;
        std::size_t failed_updates = 0;
        std::vector<std::size_t> probe_face0_triangles;

    private:
        std::unordered_map<render::MeshId, std::size_t> mesh_triangles_;
        bool in_probe_face0_ = false;
    };

    const std::size_t full_triangles = bumpy_ground().indices.size() / 3U;
    REQUIRE(full_triangles == 32768U);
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

    const auto run_retry = [&](render::RenderDevice& raw_device, std::string_view update_mode) {
        FailingUpdateDevice wrapper(raw_device);
        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        slash::world::World world(*components);
        slash::canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {96.0F, 96.0F};
        slash::ui::set_settings(world, ui);

        const entt::entity camera = world.create("camera").value();
        world.ecs().emplace<slash::world::Transform3D>(camera).position = {0.0F, 1.5F, 0.0F};
        world.ecs().emplace<slash::world::Camera3D>(camera);
        const entt::entity sun = world.create("sun").value();
        world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
        auto& light = world.ecs().emplace<slash::world::SunLight3D>(sun);
        light.light_energy = 2.0F;
        light.shadow_enabled = true;
        const entt::entity g1 = world.create("ground").value();
        world.ecs().emplace<slash::world::Transform3D>(g1).position = {0.0F, -2.5F, -20.0F};
        auto& m1 = world.ecs().emplace<slash::world::Model3D>(g1);
        m1.mesh = "ground.gltf";
        m1.virtualized = true;
        const entt::entity g2 = world.create("ground2").value();
        world.ecs().emplace<slash::world::Transform3D>(g2).position = {12.0F, -2.5F, -20.0F};
        auto& m2 = world.ecs().emplace<slash::world::Model3D>(g2);
        m2.mesh = "ground.gltf";
        m2.virtualized = true;
        const entt::entity probe_e = world.create("probe").value();
        world.ecs().emplace<slash::world::Transform3D>(probe_e).position = {0.0F, 0.0F, -10.0F};
        auto& probe = world.ecs().emplace<slash::world::ReflectionProbe>(probe_e);
        probe.update_mode = std::string(update_mode);
        probe.enable_shadows = true;
        probe.size = {40.0F, 40.0F, 40.0F};

        slash::canvas::CanvasRenderer renderer(wrapper, assets);
        auto target = wrapper.create_texture({.width = 96, .height = 96, .render_target = true});
        REQUIRE(target.ok());

        const auto draw_frame = [&]() {
            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts;
            opts.target = target.value();
            opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            opts.pixel_width = 96;
            opts.pixel_height = 96;
            opts.contents = &contents;
            wrapper.probe_face0_triangles.clear();
            const std::uint64_t before = wrapper.stats().draws;
            REQUIRE(renderer.draw(world, opts).ok());
            return std::pair{wrapper.stats().draws - before, std::move(contents)};
        };

        CAPTURE(update_mode);
        slash::canvas::Settings s = slash::canvas::settings(world);
        s.mesh_lod_threshold = 1.0F;
        s.reflection_atlas.reflection_size = 64;
        slash::canvas::set_settings(world, s);
        REQUIRE(draw_frame().second.problems.empty());

        s.ray_tracing.shadows = true;
        if (update_mode == "once") {
            s.reflection_atlas.reflection_size = 128;
        }
        slash::canvas::set_settings(world, s);
        auto [ray_draws, ray_contents] = draw_frame();
        CHECK(ray_contents.problems.empty());
        CHECK(ray_draws == 14U);
        REQUIRE(wrapper.probe_face0_triangles.size() == 2U);
        CHECK(wrapper.probe_face0_triangles[0] < full_triangles);
        CHECK(wrapper.probe_face0_triangles[1] < full_triangles);

        s.ray_tracing.shadows = false;
        s.mesh_lod_threshold = 0.0F;
        slash::canvas::set_settings(world, s);
        REQUIRE(draw_frame().second.problems.empty());

        s.ray_tracing.shadows = true;
        s.mesh_lod_threshold = 0.0F;
        if (update_mode == "once") {
            s.reflection_atlas.reflection_size = 64;
        }
        slash::canvas::set_settings(world, s);
        wrapper.fail_updates = true;
        wrapper.failed_updates = 0;
        auto [failed_draws, failed_contents] = draw_frame();
        (void)failed_draws;
        CHECK(wrapper.failed_updates >= 3U);
        CHECK(failed_contents.problems.size() >= 3U);

        wrapper.fail_updates = false;
        auto [retry_draws, retry_contents] = draw_frame();
        CHECK(retry_contents.problems.empty());
        CHECK(retry_draws == 14U);
        REQUIRE(wrapper.probe_face0_triangles.size() == 2U);
        CHECK(wrapper.probe_face0_triangles[0] == full_triangles);
        CHECK(wrapper.probe_face0_triangles[1] == full_triangles);
        if (update_mode == "once") {
            auto [cached_draws, cached_contents] = draw_frame();
            CHECK(cached_contents.problems.empty());
            CHECK(cached_draws == 2U);
        }
        wrapper.destroy_texture(target.value());
    };

    for (auto& device : slash::test::drawing_devices()) {
        if (!device->gpu_cluster_culling() || !device->ray_tracing()) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));
        run_retry(*device, "always");
        run_retry(*device, "once");
    }
}

TEST_CASE("custom vertex shader displacement disables cluster culling across devices") {
    namespace render = slash::render;
    render::ShaderSource src;
    src.path = "shaders/shift_left.hlsl";
    src.type = render::ShaderType::Spatial;
    src.code = R"(
void vertex() {
    VERTEX.x -= 8.0;
}
void fragment() {
    ALBEDO = float3(1.0, 1.0, 1.0);
}
)";
    auto compiled = slash::shader_compiler::compile(src);
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));

    const std::vector<render::Vertex3D> verts{
        {.position = {-1.0F, -1.0F, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {1.0F, -1.0F, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {1.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {0.0F, 1.0F, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.5F, 1.0F},
         .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> idx{0, 1, 2};
    const std::vector<render::ClusterGroupDesc> groups{
        {.center = {0.0F, 0.0F, 0.0F}, .radius = 1.5F, .error = std::numeric_limits<float>::max()}};
    const std::vector<render::ClusterDesc> clusters{{.first_index = 0,
                                                     .index_count = 3,
                                                     .center = {0.0F, 0.0F, 0.0F},
                                                     .radius = 1.5F,
                                                     .cone_apex = {0.0F, 0.0F, 0.0F},
                                                     .cone_axis = {0.0F, 0.0F, -1.0F},
                                                     .cone_cutoff = 1.0F,
                                                     .refined = -1,
                                                     .group = 0}};
    const render::ClusterMeshDesc desc{
        .vertices = verts, .indices = idx, .groups = groups, .clusters = clusters};

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    scene.ambient = {1.0F, 1.0F, 1.0F};
    const render::Mat4 xform = translation_mat(8.0F, 0.0F, 0.0F);
    const render::ClusterDrawView dv_culled =
        local_view_from(scene, {0.0F, 0.0F, 3.0F}, xform, 96.0F, 1.0F, true, true);
    render::ClusterDrawView dv_unculled = dv_culled;
    dv_unculled.enable_culling = false;
    dv_unculled.plane_count = 0;

    const auto lit_pixels = [](const render::Image& img) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < img.pixels.size(); i += 4U) {
            if (img.pixels[i] > 4U || img.pixels[i + 1U] > 4U || img.pixels[i + 2U] > 4U) {
                ++count;
            }
        }
        return count;
    };

    bool saw_software = false;
    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
        auto shader = device->create_shader(compiled.value());
        REQUIRE(shader.ok());
        auto cm = device->create_cluster_mesh(desc);
        auto mesh = device->create_mesh(verts, idx);
        REQUIRE(cm.ok());
        REQUIRE(mesh.ok());
        render::Material3D mat;
        mat.shader = shader.value();
        mat.cull = render::CullMode::Disabled;

        const auto draw_cluster = [&](const render::ClusterDrawView& dv) {
            auto target =
                device->create_texture({.width = 96, .height = 96, .render_target = true});
            REQUIRE(target.ok());
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(
                device->draw_cluster_mesh(cm.value(), xform, mat, dv, 1, render::ShadowCasting::Off)
                    .ok());
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            device->destroy_texture(target.value());
            return std::move(img).value();
        };
        const auto draw_plain = [&]() {
            auto target =
                device->create_texture({.width = 96, .height = 96, .render_target = true});
            REQUIRE(target.ok());
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(
                device->draw_mesh(mesh.value(), xform, mat, 1, render::ShadowCasting::Off).ok());
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            device->destroy_texture(target.value());
            return std::move(img).value();
        };

        const render::Image culled_img = draw_cluster(dv_culled);
        const render::Image unculled_img = draw_cluster(dv_unculled);
        const render::Image plain_img = draw_plain();
        CHECK(lit_pixels(plain_img) > 100U);
        CHECK(culled_img.pixels == unculled_img.pixels);
        CHECK(culled_img.pixels == plain_img.pixels);

        device->destroy_mesh(mesh.value());
        device->destroy_cluster_mesh(cm.value());
        device->destroy_shader(shader.value());
    }
    CHECK(saw_software);
}

TEST_CASE("orthogonal camera selects depth-0 triangles for virtualized geometry") {
    const scene3d::ModelSurface ground = bumpy_ground();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);
    REQUIRE(hierarchy.source_triangles > 0U);
    const scene3d::ClusterView ortho_view{.camera = {0.0F, 4.0F, 20.0F},
                                          .projection = 1.0F,
                                          .height = 2.0F,
                                          .near = 0.05F,
                                          .threshold = 0.0F,
                                          .scale = 1.0F};
    const std::vector<std::uint32_t> chosen = scene3d::select_clusters(hierarchy, ortho_view);
    const std::vector<std::uint32_t> indices = scene3d::cluster_indices(hierarchy, chosen);
    CHECK(indices.size() / 3U == hierarchy.source_triangles);
    for (const std::uint32_t c : chosen) {
        CHECK(hierarchy.clusters.at(c).depth == 0);
    }
}

TEST_CASE("enabling streaming during ray re-entry preserves previous GPU cut for probe") {
    namespace render = slash::render;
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

    const auto lit_pixels = [](const render::Image& img) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < img.pixels.size(); i += 4U) {
            if (img.pixels[i] > 4U || img.pixels[i + 1U] > 4U || img.pixels[i + 2U] > 4U) {
                ++count;
            }
        }
        return count;
    };

    const auto run_mode = [&](render::RenderDevice& device, std::string_view update_mode,
                              std::uint64_t expected_second, std::uint64_t expected_third) {
        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        slash::world::World world(*components);
        slash::canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {96.0F, 96.0F};
        slash::ui::set_settings(world, ui);

        slash::canvas::Settings s = slash::canvas::settings(world);
        s.mesh_lod_threshold = 1.0F;
        s.ray_tracing.shadows = false;
        s.reflection_atlas.reflection_size = 64;
        s.cluster_streaming = {};
        slash::canvas::set_settings(world, s);

        const entt::entity camera = world.create("camera").value();
        world.ecs().emplace<slash::world::Transform3D>(camera).position = {0.0F, 1.5F, 0.0F};
        world.ecs().emplace<slash::world::Camera3D>(camera);
        const entt::entity sun = world.create("sun").value();
        world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
        auto& light = world.ecs().emplace<slash::world::SunLight3D>(sun);
        light.light_energy = 2.0F;
        light.shadow_enabled = true;
        const entt::entity g1 = world.create("ground").value();
        world.ecs().emplace<slash::world::Transform3D>(g1).position = {0.0F, -2.5F, -20.0F};
        auto& m1 = world.ecs().emplace<slash::world::Model3D>(g1);
        m1.mesh = "ground.gltf";
        m1.virtualized = true;
        const entt::entity g2 = world.create("ground2").value();
        world.ecs().emplace<slash::world::Transform3D>(g2).position = {12.0F, -2.5F, -20.0F};
        auto& m2 = world.ecs().emplace<slash::world::Model3D>(g2);
        m2.mesh = "ground.gltf";
        m2.virtualized = true;
        const entt::entity probe_e = world.create("probe").value();
        world.ecs().emplace<slash::world::Transform3D>(probe_e).position = {0.0F, 0.0F, -10.0F};
        auto& probe = world.ecs().emplace<slash::world::ReflectionProbe>(probe_e);
        probe.update_mode = std::string(update_mode);
        probe.enable_shadows = true;
        probe.size = {40.0F, 40.0F, 40.0F};

        slash::canvas::CanvasRenderer renderer(device, assets);
        auto target = device.create_texture({.width = 96, .height = 96, .render_target = true});
        REQUIRE(target.ok());

        const auto draw_once = [&](std::uint64_t expected_draws) {
            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts;
            opts.target = target.value();
            opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            opts.pixel_width = 96;
            opts.pixel_height = 96;
            opts.contents = &contents;
            const std::uint64_t before = device.stats().draws;
            REQUIRE(renderer.draw(world, opts).ok());
            const std::uint64_t delta = device.stats().draws - before;
            CHECK(contents.problems.empty());
            CHECK(delta == expected_draws);
            auto img = device.read_texture(target.value());
            REQUIRE(img.ok());
            const std::size_t lit = lit_pixels(img.value());
            CHECK(lit > 100U);
            CHECK(lit < 96U * 96U);
        };

        CAPTURE(update_mode);
        draw_once(device.backend() == render::Backend::Software ? 16U : 14U);
        s.ray_tracing.shadows = true;
        s.cluster_streaming = {.pool_bytes = 4U * 1024U * 1024U, .max_page_loads = 4U};
        if (update_mode == "once") {
            s.reflection_atlas.reflection_size = 128;
        }
        slash::canvas::set_settings(world, s);
        draw_once(expected_second);
        draw_once(expected_third);
        device.destroy_texture(target.value());
    };

    bool saw_software = false;
    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        } else if (!device->ray_tracing()) {
            continue;
        }
        run_mode(*device, "once", 14U, 2U);
        run_mode(*device, "always", 14U, 14U);
    }
    CHECK(saw_software);
}

TEST_CASE("scene3d virtualized models match unculled pixels under HZB occlusion and motion") {
    namespace render = slash::render;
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

    const auto run_sequence = [&](render::RenderDevice& device, bool cull_clusters) {
        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        slash::world::World world(*components);
        slash::canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {65.0F, 49.0F};
        slash::ui::set_settings(world, ui);

        slash::canvas::Settings s = slash::canvas::settings(world);
        s.mesh_lod_threshold = 1.0F;
        slash::canvas::set_settings(world, s);

        const entt::entity camera = world.create("camera").value();
        world.ecs().emplace<slash::world::Transform3D>(camera).position = {0.0F, 0.0F, 6.0F};
        world.ecs().emplace<slash::world::Camera3D>(camera);
        const entt::entity sun = world.create("sun").value();
        world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
        world.ecs().emplace<slash::world::SunLight3D>(sun).light_energy = 2.0F;

        const entt::entity wall = world.create("wall").value();
        auto& wall_tf = world.ecs().emplace<slash::world::Transform3D>(wall);
        wall_tf.position = {0.0F, 0.0F, 2.0F};
        wall_tf.rotation = {1.5707963F, 0.0F, 0.0F};
        wall_tf.scale = {2.0F, 1.0F, 2.0F};
        world.ecs().emplace<slash::world::Model3D>(wall).mesh = "ground.gltf";

        const entt::entity back = world.create("back").value();
        auto& back_tf = world.ecs().emplace<slash::world::Transform3D>(back);
        back_tf.position = {0.0F, 0.0F, -4.0F};
        back_tf.rotation = {1.5707963F, 0.0F, 0.0F};
        auto& back_m = world.ecs().emplace<slash::world::Model3D>(back);
        back_m.mesh = "ground.gltf";
        back_m.virtualized = true;

        slash::canvas::CanvasRenderer renderer(device, assets);
        auto target = device.create_texture(
            {.width = 65, .height = 49, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());

        std::vector<render::Image> frames;
        const auto step = [&](float wall_x, float back_x) {
            world.ecs().get<slash::world::Transform3D>(wall).position.x = wall_x;
            world.ecs().get<slash::world::Transform3D>(back).position.x = back_x;
            slash::canvas::CanvasOptions opts;
            opts.target = target.value();
            opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            opts.pixel_width = 65;
            opts.pixel_height = 49;
            opts.cull_clusters = cull_clusters;
            REQUIRE(renderer.draw(world, opts).ok());
            auto img = device.read_texture(target.value());
            REQUIRE(img.ok());
            frames.push_back(std::move(img).value());
        };
        step(0.0F, 0.0F);
        step(0.0F, 0.0F);
        step(40.0F, 0.0F);
        step(0.0F, 0.0F);
        step(0.0F, 8.0F);
        device.destroy_texture(target.value());
        return frames;
    };

    bool saw_software = false;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::Software) {
            saw_software = true;
        }
        const auto hzb = run_sequence(*device, true);
        const auto ref = run_sequence(*device, false);
        REQUIRE(hzb.size() == ref.size());
        for (std::size_t f = 0; f < hzb.size(); ++f) {
            CAPTURE(f);
            CHECK(hzb[f].pixels == ref[f].pixels);
        }
    }
    CHECK(saw_software);
}

TEST_CASE("scene3d Renderer advances HZB origin revision across floating-origin boundaries") {
    namespace render = slash::render;
    auto components = std::make_shared<slash::world::ComponentRegistry>();
    slash::world::register_builtin_components(*components);
    slash::world::World world(*components);

    const entt::entity cam = world.create("camera").value();
    auto& cam_tf = world.ecs().emplace<slash::world::Transform3D>(cam);
    cam_tf.position = {slash::real_t{511}, slash::real_t{0}, slash::real_t{0}};
    world.ecs().emplace<slash::world::Camera3D>(cam);

    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    slash::scene3d::Renderer renderer(*device, {});

    const std::array<slash::real_t, 5> xs{slash::real_t{511}, slash::real_t{511},
                                          slash::real_t{513}, slash::real_t{513},
                                          slash::real_t{511}};
    std::vector<std::uint64_t> revs;
    for (const slash::real_t x : xs) {
        world.ecs().get<slash::world::Transform3D>(cam).position.x = x;
        auto prepared =
            renderer.prepare(world, 65.0F, 49.0F, 1.0, render::Color{0.0F, 0.0F, 0.0F, 1.0F});
        REQUIRE(prepared.has_value());
        revs.push_back(prepared->scene.hzb_origin_revision);
    }
    if constexpr (std::is_same_v<slash::real_t, double>) {
        CHECK(revs[0] != 0U);
        CHECK(revs[0] == revs[1]);
        CHECK(revs[2] != revs[1]);
        CHECK(revs[2] == revs[3]);
        CHECK(revs[4] != revs[3]);
        CHECK(revs[4] != revs[0]);
    } else {
        CHECK(revs[0] != 0U);
        CHECK(revs[0] == revs[1]);
        CHECK(revs[1] == revs[2]);
        CHECK(revs[2] == revs[3]);
        CHECK(revs[3] == revs[4]);
    }

    std::uint64_t r1_rev = 0U;
    {
        slash::scene3d::Renderer r1(*device, {});
        world.ecs().get<slash::world::Transform3D>(cam).position.x = slash::real_t{1535};
        auto f1 = r1.prepare(world, 65.0F, 49.0F, 1.0, render::Color{0.0F, 0.0F, 0.0F, 1.0F});
        auto f2 = r1.prepare(world, 65.0F, 49.0F, 1.0, render::Color{0.0F, 0.0F, 0.0F, 1.0F});
        REQUIRE(f1.has_value());
        REQUIRE(f2.has_value());
        CHECK(f1->scene.hzb_origin_revision == f2->scene.hzb_origin_revision);
        r1_rev = f2->scene.hzb_origin_revision;

        slash::scene3d::Renderer r2_live(*device, {});
        world.ecs().get<slash::world::Transform3D>(cam).position.x = slash::real_t{1537};
        auto f3 = r2_live.prepare(world, 65.0F, 49.0F, 1.0, render::Color{0.0F, 0.0F, 0.0F, 1.0F});
        auto f4 = r2_live.prepare(world, 65.0F, 49.0F, 1.0, render::Color{0.0F, 0.0F, 0.0F, 1.0F});
        REQUIRE(f3.has_value());
        REQUIRE(f4.has_value());
        CHECK(f3->scene.hzb_origin_revision != r1_rev);
        CHECK(f3->scene.hzb_origin_revision == f4->scene.hzb_origin_revision);
    }
    slash::scene3d::Renderer r2_replaced(*device, {});
    world.ecs().get<slash::world::Transform3D>(cam).position.x = slash::real_t{1537};
    auto f5 = r2_replaced.prepare(world, 65.0F, 49.0F, 1.0, render::Color{0.0F, 0.0F, 0.0F, 1.0F});
    auto f6 = r2_replaced.prepare(world, 65.0F, 49.0F, 1.0, render::Color{0.0F, 0.0F, 0.0F, 1.0F});
    REQUIRE(f5.has_value());
    REQUIRE(f6.has_value());
    CHECK(f5->scene.hzb_origin_revision != r1_rev);
    CHECK(f5->scene.hzb_origin_revision == f6->scene.hzb_origin_revision);
}

namespace {

void put_u32_le(std::vector<std::uint8_t>& buf, std::size_t at, std::uint32_t value) {
    for (std::size_t k = 0; k < 4; ++k) {
        buf.at(at + k) = static_cast<std::uint8_t>((value >> (8U * k)) & 0xFFU);
    }
}

void put_u64_le(std::vector<std::uint8_t>& buf, std::size_t at, std::uint64_t value) {
    put_u32_le(buf, at, static_cast<std::uint32_t>(value & 0xFFFFFFFFU));
    put_u32_le(buf, at + 4, static_cast<std::uint32_t>(value >> 32U));
}

std::uint32_t get_u32_le(const std::vector<std::uint8_t>& buf, std::size_t at) {
    std::uint32_t value = 0;
    for (std::size_t k = 0; k < 4; ++k) {
        value |= static_cast<std::uint32_t>(buf.at(at + k)) << (8U * k);
    }
    return value;
}

std::uint64_t get_u64_le(const std::vector<std::uint8_t>& buf, std::size_t at) {
    return static_cast<std::uint64_t>(get_u32_le(buf, at)) |
           (static_cast<std::uint64_t>(get_u32_le(buf, at + 4)) << 32U);
}

std::size_t v2_group_entry_offset(const std::vector<std::uint8_t>& bytes, std::size_t group_index) {
    const std::size_t cluster_count = get_u32_le(bytes, 16);
    std::size_t at = 16 + 16 + (cluster_count * 76);
    for (std::size_t g = 0; g < group_index; ++g) {
        const std::size_t count = get_u32_le(bytes, at + 24);
        at += 44 + (count * 4);
    }
    return at;
}

class PagingProbeDevice final : public slash::render::RenderDevice {
public:
    explicit PagingProbeDevice(slash::render::RenderDevice& inner) : inner_(inner) {}

    std::size_t meshes_made = 0;
    std::size_t meshes_destroyed = 0;
    std::size_t indices_replaced = 0;
    std::size_t vertices_uploaded = 0;
    std::size_t vertex_updates = 0;
    std::size_t last_created_vertices = 0;
    std::size_t last_created_indices = 0;
    std::size_t last_replaced_indices = 0;
    std::size_t max_created_vertices = 0;
    std::size_t cluster_meshes_made = 0;
    std::size_t cluster_meshes_destroyed = 0;
    std::size_t cluster_mesh_page_updates = 0;
    std::size_t cluster_feedback_reads = 0;
    std::size_t cluster_mesh_draws = 0;
    std::size_t max_cluster_vertices = 0;
    bool fail_creates = false;
    bool fail_page_updates = false;
    bool force_cpu_culling = false;
    bool used_destroyed_id = false;
    bool saw_none_mesh_draw = false;
    slash::render::MeshId last_drawn_mesh = slash::render::MeshId::None;
    std::map<slash::render::MeshId, std::pair<std::size_t, std::size_t>> live_meshes;
    std::map<slash::render::ClusterMeshId, std::size_t> live_cluster_meshes;
    std::map<slash::render::MeshId, std::size_t> mesh_index_updates;
    std::map<slash::render::TextureId, slash::render::TextureDesc> live_textures;
    std::set<slash::render::MeshId> destroyed_ids;

    [[nodiscard]] slash::render::Backend backend() const override { return inner_.backend(); }
    [[nodiscard]] bool supports(slash::render::TextureFormat format) const override {
        return inner_.supports(format);
    }
    [[nodiscard]] bool gpu_cluster_culling() const override {
        return !force_cpu_culling && inner_.gpu_cluster_culling();
    }
    [[nodiscard]] bool ray_tracing() const override { return inner_.ray_tracing(); }
    slash::Result<slash::render::TextureId>
    create_texture(const slash::render::TextureDesc& desc,
                   std::span<const std::uint8_t> texels) override {
        auto made = inner_.create_texture(desc, texels);
        if (made) {
            live_textures[made.value()] = desc;
        }
        return made;
    }
    slash::Result<void> update_texture(slash::render::TextureId texture,
                                       std::span<const std::uint8_t> texels) override {
        return inner_.update_texture(texture, texels);
    }
    slash::Result<void> update_texture_region(slash::render::TextureId texture, std::uint32_t x,
                                              std::uint32_t y, std::uint32_t width,
                                              std::uint32_t height,
                                              std::span<const std::uint8_t> texels) override {
        return inner_.update_texture_region(texture, x, y, width, height, texels);
    }
    void destroy_texture(slash::render::TextureId texture) override {
        if (texture != slash::render::TextureId::None) {
            live_textures.erase(texture);
        }
        inner_.destroy_texture(texture);
    }
    slash::Result<slash::render::ShaderId>
    create_shader(const slash::render::CompiledShader& shader) override {
        return inner_.create_shader(shader);
    }
    void destroy_shader(slash::render::ShaderId shader) override { inner_.destroy_shader(shader); }
    slash::Result<slash::render::ParticlesId> create_particles(std::uint32_t amount,
                                                               std::uint32_t trail) override {
        return inner_.create_particles(amount, trail);
    }
    void destroy_particles(slash::render::ParticlesId particles) override {
        inner_.destroy_particles(particles);
    }
    slash::Result<void>
    process_particle_chain(std::span<const slash::render::ParticleRun> chain) override {
        return inner_.process_particle_chain(chain);
    }
    slash::Result<void> draw_particles(slash::render::ParticlesId particles,
                                       slash::render::TextureId texture,
                                       const slash::render::ParticleDraw& look,
                                       const slash::render::Material& material) override {
        return inner_.draw_particles(particles, texture, look, material);
    }
    slash::Result<std::vector<slash::render::Particle>>
    read_particles(slash::render::ParticlesId particles) override {
        return inner_.read_particles(particles);
    }
    slash::Result<slash::render::MeshId>
    create_mesh(std::span<const slash::render::Vertex3D> vertices,
                std::span<const std::uint32_t> indices,
                std::span<const std::span<const std::uint32_t>> lods,
                std::span<const float> lod_distances) override {
        if (fail_creates) {
            return slash::make_error(slash::ErrorCode::InvalidArgument, "injected create failure");
        }
        auto made = inner_.create_mesh(vertices, indices, lods, lod_distances);
        if (made) {
            ++meshes_made;
            vertices_uploaded += vertices.size();
            last_created_vertices = vertices.size();
            last_created_indices = indices.size();
            max_created_vertices = std::max(max_created_vertices, vertices.size());
            live_meshes[made.value()] = {vertices.size(), indices.size()};
            mesh_index_updates.erase(made.value());
            destroyed_ids.erase(made.value());
        }
        return made;
    }
    slash::Result<void> update_mesh(slash::render::MeshId mesh,
                                    std::span<const slash::render::Vertex3D> vertices) override {
        if (destroyed_ids.contains(mesh)) {
            used_destroyed_id = true;
        }
        auto updated = inner_.update_mesh(mesh, vertices);
        if (updated) {
            ++vertex_updates;
            vertices_uploaded += vertices.size();
            if (auto it = live_meshes.find(mesh); it != live_meshes.end()) {
                it->second.first = vertices.size();
            }
        }
        return updated;
    }
    slash::Result<void> update_mesh_indices(slash::render::MeshId mesh,
                                            std::span<const std::uint32_t> indices) override {
        if (destroyed_ids.contains(mesh)) {
            used_destroyed_id = true;
        }
        auto updated = inner_.update_mesh_indices(mesh, indices);
        if (updated) {
            ++indices_replaced;
            ++mesh_index_updates[mesh];
            last_replaced_indices = indices.size();
            if (auto it = live_meshes.find(mesh); it != live_meshes.end()) {
                it->second.second = indices.size();
            }
        }
        return updated;
    }
    void destroy_mesh(slash::render::MeshId mesh) override {
        if (mesh != slash::render::MeshId::None) {
            ++meshes_destroyed;
            live_meshes.erase(mesh);
            mesh_index_updates.erase(mesh);
            destroyed_ids.insert(mesh);
        }
        inner_.destroy_mesh(mesh);
    }
    slash::Result<slash::render::ClusterMeshId>
    create_cluster_mesh(const slash::render::ClusterMeshDesc& desc) override {
        auto made = inner_.create_cluster_mesh(desc);
        if (made) {
            ++cluster_meshes_made;
            max_cluster_vertices = std::max(max_cluster_vertices, desc.vertices.size());
            live_cluster_meshes[made.value()] = desc.vertices.size();
        }
        return made;
    }
    slash::Result<void>
    update_cluster_mesh_pages(slash::render::ClusterMeshId mesh,
                              const slash::render::ClusterMeshPageUpdate& update) override {
        if (fail_page_updates) {
            return slash::make_error(slash::ErrorCode::InvalidArgument,
                                     "injected page update failure");
        }
        auto updated = inner_.update_cluster_mesh_pages(mesh, update);
        if (updated) {
            ++cluster_mesh_page_updates;
            max_cluster_vertices = std::max(max_cluster_vertices, update.vertices.size());
            if (auto it = live_cluster_meshes.find(mesh); it != live_cluster_meshes.end()) {
                it->second = update.vertices.size();
            }
        }
        return updated;
    }
    slash::Result<std::vector<std::uint32_t>>
    read_cluster_feedback(slash::render::ClusterMeshId mesh) override {
        ++cluster_feedback_reads;
        return inner_.read_cluster_feedback(mesh);
    }
    void destroy_cluster_mesh(slash::render::ClusterMeshId mesh) override {
        if (mesh != slash::render::ClusterMeshId::None) {
            ++cluster_meshes_destroyed;
            live_cluster_meshes.erase(mesh);
        }
        inner_.destroy_cluster_mesh(mesh);
    }
    slash::Result<void>
    draw_cluster_mesh(slash::render::ClusterMeshId mesh, const slash::render::Mat4& transform,
                      const slash::render::Material3D& material,
                      const slash::render::ClusterDrawView& view, std::uint32_t layers,
                      slash::render::ShadowCasting shadows,
                      const std::optional<slash::render::Mat4>& previous) override {
        ++cluster_mesh_draws;
        return inner_.draw_cluster_mesh(mesh, transform, material, view, layers, shadows, previous);
    }
    slash::Result<bool> begin_frame(const slash::render::Frame& frame) override {
        return inner_.begin_frame(frame);
    }
    slash::Result<void> draw(slash::render::TextureId texture,
                             std::span<const slash::render::Vertex2D> vertices,
                             const slash::render::Material& material) override {
        return inner_.draw(texture, vertices, material);
    }
    slash::Result<void> draw_mesh(slash::render::MeshId mesh, const slash::render::Mat4& transform,
                                  const slash::render::Material3D& material, std::uint32_t layers,
                                  slash::render::ShadowCasting shadows,
                                  const std::optional<slash::render::Mat4>& previous,
                                  std::uint32_t lod, float lod_bias) override {
        if (mesh == slash::render::MeshId::None) {
            saw_none_mesh_draw = true;
        } else if (destroyed_ids.contains(mesh)) {
            used_destroyed_id = true;
        }
        if (shadows != slash::render::ShadowCasting::ShadowsOnly) {
            last_drawn_mesh = mesh;
        }
        return inner_.draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                lod_bias);
    }
    slash::Result<void> end_frame() override { return inner_.end_frame(); }
    slash::Result<slash::render::Image> read_texture(slash::render::TextureId texture) override {
        return inner_.read_texture(texture);
    }
    slash::render::VsyncMode set_vsync(slash::render::VsyncMode mode) override {
        return inner_.set_vsync(mode);
    }
    [[nodiscard]] slash::render::VsyncMode vsync() const override { return inner_.vsync(); }
    [[nodiscard]] slash::render::Stats stats() const override { return inner_.stats(); }

private:
    slash::render::RenderDevice& inner_;
};

}

TEST_CASE(
    "SLCP v2 pages compress vertices and indices losslessly and round-trip deterministically") {
    const auto check_surface = [](const char* label, const scene3d::ModelSurface& surface) {
        CAPTURE(label);
        const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(surface);
        const std::vector<std::uint8_t> bytes =
            scene3d::write_cluster_pages(hierarchy, surface.vertices);
        REQUIRE(!bytes.empty());
        CHECK(scene3d::write_cluster_pages(hierarchy, surface.vertices) == bytes);

        const auto file = std::make_shared<const std::vector<std::uint8_t>>(bytes);
        const auto index = scene3d::read_cluster_page_index(scene3d::cluster_pages_in_memory(file));
        REQUIRE(index.ok());
        CHECK(index.value().version == 2U);
        REQUIRE(index.value().hierarchy.clusters.size() == hierarchy.clusters.size());
        REQUIRE(index.value().hierarchy.groups.size() == hierarchy.groups.size());

        std::uint64_t total_decoded = 0;
        std::uint64_t total_compressed = 0;
        for (const scene3d::ClusterPage& page : index.value().pages) {
            total_decoded += page.decoded_bytes;
            total_compressed += page.bytes;
        }
        const double ratio = total_decoded > 0 ? static_cast<double>(total_compressed) /
                                                     static_cast<double>(total_decoded)
                                               : 1.0;
        CHECK(total_compressed < total_decoded);
        CHECK(bytes.size() < total_decoded);
        MESSAGE(label << " SLCP v2: file=" << bytes.size() << " B, compressed=" << total_compressed
                      << " B, decoded=" << total_decoded << " B, ratio=" << ratio);
        slash::log::info("SLCP v2 compression metrics", {{"surface", label},
                                                         {"file_bytes", bytes.size()},
                                                         {"compressed_bytes", total_compressed},
                                                         {"decoded_bytes", total_decoded},
                                                         {"ratio", ratio}});

        auto opened = scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file),
                                                     {.pool_bytes = 0, .max_page_loads = 10000});
        REQUIRE(opened.ok());
        scene3d::ClusterStreamer streamer = std::move(opened).value();
        CHECK(streamer.paged_vertices());
        const scene3d::ClusterStreamingStats start = streamer.stats();
        CHECK(start.compressed_bytes > 0);
        CHECK(start.compressed_bytes < start.resident_bytes);

        const scene3d::ClusterGeometry empty_geom =
            scene3d::cluster_geometry(streamer.hierarchy(), {});
        CHECK(empty_geom.vertices.empty());
        CHECK(empty_geom.indices.empty());

        for (const float distance : {0.0F, 15.0F, 40.0F, 200.0F, 2000.0F}) {
            const scene3d::ClusterView view = view_from(distance);
            const std::vector<std::uint32_t> full = scene3d::select_clusters(hierarchy, view);
            for (int step = 0; step < 32; ++step) {
                const auto cut = streamer.select(view);
                REQUIRE(streamer.update().ok());
                if (cut == full) {
                    break;
                }
            }
            REQUIRE(streamer.select(view) == full);
            const scene3d::ClusterGeometry geom =
                scene3d::cluster_geometry(streamer.hierarchy(), full);
            const std::vector<std::uint32_t> ref_indices =
                scene3d::cluster_indices(hierarchy, full);
            REQUIRE(geom.indices.size() == ref_indices.size());
            for (std::size_t t = 0; t + 2 < ref_indices.size(); t += 3) {
                const auto same_vertex = [](const slash::render::Vertex3D& a,
                                            const slash::render::Vertex3D& b) {
                    return std::memcmp(&a, &b, sizeof(slash::render::Vertex3D)) == 0;
                };
                for (std::size_t k = 0; k < 3; ++k) {
                    REQUIRE(geom.indices[t + k] < geom.vertices.size());
                }
                const slash::render::Vertex3D& g0 = geom.vertices[geom.indices[t]];
                const slash::render::Vertex3D& g1 = geom.vertices[geom.indices[t + 1]];
                const slash::render::Vertex3D& g2 = geom.vertices[geom.indices[t + 2]];
                const slash::render::Vertex3D& e0 = surface.vertices.at(ref_indices[t]);
                const slash::render::Vertex3D& e1 = surface.vertices.at(ref_indices[t + 1]);
                const slash::render::Vertex3D& e2 = surface.vertices.at(ref_indices[t + 2]);
                const bool rot0 = same_vertex(g0, e0) && same_vertex(g1, e1) && same_vertex(g2, e2);
                const bool rot1 = same_vertex(g0, e1) && same_vertex(g1, e2) && same_vertex(g2, e0);
                const bool rot2 = same_vertex(g0, e2) && same_vertex(g1, e0) && same_vertex(g2, e1);
                CHECK((rot0 || rot1 || rot2));
            }
        }
    };

    check_surface("bumpy_ground", bumpy_ground());
    check_surface("big_ball", big_ball());

    const scene3d::ModelSurface ground = bumpy_ground();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);
    const std::vector<std::uint8_t> short_verts =
        scene3d::write_cluster_pages(hierarchy, std::span(ground.vertices).subspan(0, 1));
    CHECK(short_verts.empty());

    scene3d::ClusterHierarchy with_empty;
    with_empty.source_triangles = 0;
    with_empty.levels = 1;
    with_empty.clusters.push_back(scene3d::Cluster{.vertices = {},
                                                   .indices = {},
                                                   .bounds = {},
                                                   .cone = {},
                                                   .refined = -1,
                                                   .group = 0,
                                                   .depth = 0});
    with_empty.groups.push_back(
        scene3d::ClusterGroup{.simplified = {}, .depth = 0, .clusters = {0}});
    const std::vector<std::uint8_t> empty_bytes = scene3d::write_cluster_pages(with_empty, {});
    REQUIRE(!empty_bytes.empty());
    const auto empty_file = std::make_shared<const std::vector<std::uint8_t>>(empty_bytes);
    auto empty_open =
        scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(empty_file), {});
    REQUIRE(empty_open.ok());
    CHECK(empty_open.value().paged_vertices());
    CHECK(empty_open.value().stats().resident_bytes == 0);
    CHECK(empty_open.value().stats().compressed_bytes == 0);
}

TEST_CASE("streamed v2 pages free vertices and indices on eviction and stay crack-free") {
    const scene3d::ModelSurface ground = bumpy_ground();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ground);
    const auto file = std::make_shared<const std::vector<std::uint8_t>>(
        scene3d::write_cluster_pages(hierarchy, ground.vertices));
    REQUIRE(!file->empty());

    auto probe = scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file),
                                                {.pool_bytes = 0, .max_page_loads = 1});
    REQUIRE(probe.ok());
    const std::size_t root_pages = probe.value().stats().resident_pages;
    const std::size_t roots = probe.value().stats().resident_bytes;
    const scene3d::ClusterStreamingSettings settings{.pool_bytes = roots + (1024U * 1024U),
                                                     .max_page_loads = 6};
    auto opened = scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file), settings);
    REQUIRE(opened.ok());
    scene3d::ClusterStreamer streamer = std::move(opened).value();
    REQUIRE(streamer.paged_vertices());

    for (int step = 0; step <= 80; ++step) {
        CAPTURE(step);
        const float along = static_cast<float>(step <= 40 ? step : 80 - step) / 40.0F;
        scene3d::ClusterView view = view_from(0.0F);
        view.camera = {-20.0F + (40.0F * along), 2.5F, -20.0F + (40.0F * along)};
        const std::vector<std::uint32_t> cut = streamer.select(view);
        const scene3d::ClusterGeometry geom = scene3d::cluster_geometry(streamer.hierarchy(), cut);
        scene3d::ModelSurface assembled;
        assembled.vertices = geom.vertices;
        assembled.indices = geom.indices;
        CHECK(signed_area_from_above(assembled, assembled.indices) ==
              doctest::Approx(1600.0).epsilon(1e-6));
        for (const auto& [edge, uses] : edges_of(assembled, assembled.indices)) {
            if (!on_rim(edge.first, edge.second)) {
                CHECK(uses == 2);
            }
        }
        REQUIRE(streamer.update().ok());
        const scene3d::ClusterStreamingStats stats = streamer.stats();
        CHECK(stats.resident_bytes <= std::max(settings.pool_bytes, roots));
        CHECK(stats.compressed_bytes <= stats.resident_bytes);
        for (std::size_t g = 0; g < streamer.hierarchy().groups.size(); ++g) {
            if (!streamer.resident(g)) {
                for (const std::uint32_t c : streamer.hierarchy().groups[g].clusters) {
                    const scene3d::Cluster& cluster = streamer.hierarchy().clusters[c];
                    CHECK(cluster.vertices.empty());
                    CHECK(cluster.vertices.capacity() == 0);
                    CHECK(cluster.indices.empty());
                    CHECK(cluster.indices.capacity() == 0);
                }
            }
        }
    }
    const scene3d::ClusterStreamingStats stats = streamer.stats();
    CHECK(stats.evictions > 0);
    CHECK(stats.loads + root_pages == stats.resident_pages + stats.evictions);
    CHECK(stats.loads + root_pages > stats.resident_pages);
}

TEST_CASE("malformed SLCP v2 cluster page files are refused while v1 remains readable") {
    const scene3d::ModelSurface ball = big_ball();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(ball);
    const std::vector<std::uint8_t> v1_bytes = scene3d::write_cluster_pages(hierarchy);
    const std::vector<std::uint8_t> v2_bytes =
        scene3d::write_cluster_pages(hierarchy, ball.vertices);
    REQUIRE(!v2_bytes.empty());

    const auto opens = [](std::vector<std::uint8_t> file) {
        return scene3d::ClusterStreamer::open(
                   scene3d::cluster_pages_in_memory(
                       std::make_shared<const std::vector<std::uint8_t>>(std::move(file))),
                   {})
            .ok();
    };
    const auto opens_all = [](std::vector<std::uint8_t> file) {
        const auto ptr = std::make_shared<const std::vector<std::uint8_t>>(std::move(file));
        auto opened = scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(ptr),
                                                     {.pool_bytes = 0, .max_page_loads = 10000});
        if (!opened) {
            return false;
        }
        const scene3d::ClusterView close = view_from(1.0F);
        for (int step = 0; step < 32; ++step) {
            static_cast<void>(opened.value().select(close));
            if (!opened.value().update()) {
                return false;
            }
            if (opened.value().stats().pending_pages == 0) {
                break;
            }
        }
        return true;
    };

    const auto v1_file = std::make_shared<const std::vector<std::uint8_t>>(v1_bytes);
    auto v1_open = scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(v1_file), {});
    REQUIRE(v1_open.ok());
    CHECK_FALSE(v1_open.value().paged_vertices());
    CHECK(opens_all(v2_bytes));

    {
        auto m = v2_bytes;
        m[0] = 'X';
        CHECK_FALSE(opens(m));
    }
    for (const std::uint32_t bad_ver : {0U, 3U, 99U}) {
        auto m = v2_bytes;
        put_u32_le(m, 4, bad_ver);
        CHECK_FALSE(opens(m));
    }
    CHECK_FALSE(opens({v2_bytes.begin(), v2_bytes.begin() + 10}));
    CHECK_FALSE(opens({v2_bytes.begin(), v2_bytes.begin() + 100}));
    CHECK_FALSE(opens({v2_bytes.begin(), v2_bytes.end() - 4}));

    {
        auto m = v2_bytes;
        put_u32_le(m, 8, std::numeric_limits<std::uint32_t>::max());
        CHECK_FALSE(opens(m));
    }
    {
        auto m = v2_bytes;
        const std::size_t refined_at = 16 + 16 + (12 * 4);
        put_u32_le(m, refined_at, 0U);
        CHECK_FALSE(opens(m));
    }
    {
        auto m = v2_bytes;
        const std::size_t refined_at = 16 + 16 + (12 * 4);
        put_u32_le(m, refined_at, 1U);
        CHECK_FALSE(opens(m));
    }
    {
        auto m = v2_bytes;
        const std::size_t vcount_at = 16 + 16 + (16 * 4);
        put_u32_le(m, vcount_at, 0U);
        CHECK_FALSE(opens(m));
    }
    {
        auto m = v2_bytes;
        const std::size_t evbytes_at = 16 + 16 + (17 * 4);
        put_u32_le(m, evbytes_at, 0U);
        CHECK_FALSE(opens(m));
    }
    {
        const std::size_t g0_at = v2_group_entry_offset(v2_bytes, 0);
        const std::size_t g0_count = get_u32_le(v2_bytes, g0_at + 24);
        const std::size_t g0_off_at = g0_at + 28 + (g0_count * 4);
        auto m = v2_bytes;
        put_u64_le(m, g0_off_at, 0U);
        CHECK_FALSE(opens(m));
    }
    {
        const std::size_t g0_at = v2_group_entry_offset(v2_bytes, 0);
        const std::size_t g0_count = get_u32_le(v2_bytes, g0_at + 24);
        const std::size_t g0_off_at = g0_at + 28 + (g0_count * 4);
        auto m = v2_bytes;
        put_u64_le(m, g0_off_at, std::numeric_limits<std::uint64_t>::max() - 1U);
        CHECK_FALSE(opens(m));
    }
    if (hierarchy.groups.size() >= 2) {
        const std::size_t g0_at = v2_group_entry_offset(v2_bytes, 0);
        const std::size_t g0_count = get_u32_le(v2_bytes, g0_at + 24);
        const std::size_t g0_off_at = g0_at + 28 + (g0_count * 4);
        const std::size_t g1_at = v2_group_entry_offset(v2_bytes, 1);
        const std::size_t g1_count = get_u32_le(v2_bytes, g1_at + 24);
        const std::size_t g1_off_at = g1_at + 28 + (g1_count * 4);
        auto m = v2_bytes;
        put_u64_le(m, g1_off_at, get_u64_le(v2_bytes, g0_off_at));
        CHECK_FALSE(opens(m));
    }
    {
        const std::size_t g0_at = v2_group_entry_offset(v2_bytes, 0);
        const std::size_t g0_count = get_u32_le(v2_bytes, g0_at + 24);
        if (g0_count >= 2) {
            auto m = v2_bytes;
            const std::uint32_t first_c = get_u32_le(m, g0_at + 28);
            put_u32_le(m, g0_at + 32, first_c);
            CHECK_FALSE(opens(m));
        }
    }
    {
        const std::size_t root_g = hierarchy.groups.size() - 1U;
        const std::size_t g_at = v2_group_entry_offset(v2_bytes, root_g);
        const std::size_t g_count = get_u32_le(v2_bytes, g_at + 24);
        REQUIRE(g_count > 0U);
        const std::size_t first_c = get_u32_le(v2_bytes, g_at + 28);
        const std::size_t evbytes_c = get_u32_le(v2_bytes, 16 + 16 + (first_c * 76) + (17 * 4));
        const std::size_t payload =
            static_cast<std::size_t>(get_u64_le(v2_bytes, g_at + 28 + (g_count * 4)));
        auto bad_vert = v2_bytes;
        bad_vert.at(payload) ^= 0xFFU;
        CHECK_FALSE(opens(bad_vert));
        auto bad_idx = v2_bytes;
        bad_idx.at(payload + evbytes_c) ^= 0xFFU;
        CHECK_FALSE(opens(bad_idx));
    }
    {
        const std::vector<slash::render::Vertex3D> verts(3);
        const std::array<std::uint32_t, 3> bad_indices{0U, 1U, 3U};
        std::vector<std::uint8_t> ev(
            meshopt_encodeVertexBufferBound(verts.size(), sizeof(slash::render::Vertex3D)));
        const std::size_t ev_size =
            meshopt_encodeVertexBufferLevel(ev.data(), ev.size(), verts.data(), verts.size(),
                                            sizeof(slash::render::Vertex3D), 2, 1);
        REQUIRE(ev_size > 0);
        ev.resize(ev_size);
        std::vector<std::uint8_t> ei(
            meshopt_encodeIndexBufferBound(bad_indices.size(), verts.size()));
        const std::size_t ei_size =
            meshopt_encodeIndexBuffer(ei.data(), ei.size(), bad_indices.data(), bad_indices.size());
        REQUIRE(ei_size > 0);
        ei.resize(ei_size);

        std::vector<std::uint8_t> forged;
        const auto append_u32 = [&](std::uint32_t v) {
            for (int shift = 0; shift < 32; shift += 8) {
                forged.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFFU));
            }
        };
        const auto append_u64 = [&](std::uint64_t v) {
            append_u32(static_cast<std::uint32_t>(v & 0xFFFFFFFFU));
            append_u32(static_cast<std::uint32_t>(v >> 32U));
        };
        const std::uint32_t idx_bytes = 16U + 76U + 44U + 4U;
        forged.insert(forged.end(), {'S', 'L', 'C', 'P'});
        append_u32(2U);
        append_u32(idx_bytes);
        append_u32(1U);
        append_u32(1U);
        append_u64(1U);
        append_u32(1U);
        for (int k = 0; k < 12; ++k) {
            append_u32(0U);
        }
        append_u32(0xFFFFFFFFU);
        append_u32(0U);
        append_u32(0U);
        append_u32(3U);
        append_u32(3U);
        append_u32(static_cast<std::uint32_t>(ev.size()));
        append_u32(static_cast<std::uint32_t>(ei.size()));
        for (int k = 0; k < 6; ++k) {
            append_u32(0U);
        }
        append_u32(1U);
        append_u32(0U);
        append_u64(16ULL + idx_bytes);
        append_u32(static_cast<std::uint32_t>(ev.size() + ei.size()));
        append_u32(static_cast<std::uint32_t>((3U * sizeof(slash::render::Vertex3D)) +
                                              (3U * sizeof(std::uint32_t))));
        forged.insert(forged.end(), ev.begin(), ev.end());
        forged.insert(forged.end(), ei.begin(), ei.end());
        CHECK_FALSE(opens(forged));
    }
}

TEST_CASE("streamed v2 virtualized Model3D pages vertices and matches pixels across devices") {
    namespace render = slash::render;
    const scene3d::ModelSurface ground_surface = bumpy_ground();
    std::map<std::string, std::string, std::less<>> files{
        {"ground.gltf", surface_gltf(ground_surface)}};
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

    bool saw_software = false;
#if defined(__APPLE__)
    bool saw_metal = false;
    bool saw_opengl = false;
#endif
    for (auto& raw_device : slash::test::drawing_devices()) {
        const render::Backend backend = raw_device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
#if defined(__APPLE__)
        else if (backend == render::Backend::Metal) {
            saw_metal = true;
        } else if (backend == render::Backend::OpenGl) {
            saw_opengl = true;
        }
#endif

        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        slash::world::World world(*components);
        slash::canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {160.0F, 120.0F};
        slash::ui::set_settings(world, ui);

        const entt::entity camera = world.create("camera").value();
        auto& cam_tf = world.ecs().emplace<slash::world::Transform3D>(camera);
        world.ecs().emplace<slash::world::Camera3D>(camera);
        const entt::entity sun = world.create("sun").value();
        world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
        world.ecs().emplace<slash::world::SunLight3D>(sun).light_energy = 2.0F;
        const entt::entity ground = world.create("ground").value();
        world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
        auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
        instance.mesh = "ground.gltf";
        instance.virtualized = true;

        PagingProbeDevice device(*raw_device);
        slash::canvas::CanvasRenderer renderer(device, assets);
        auto target =
            device.create_texture({.width = 160, .height = 120, .render_target = true}, {});
        REQUIRE(target.ok());

        const auto draw_once = [&] {
            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts;
            opts.target = target.value();
            opts.width = 160.0F;
            opts.height = 120.0F;
            opts.pixel_width = 160;
            opts.pixel_height = 120;
            opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
            opts.contents = &contents;
            REQUIRE(renderer.draw(world, opts).ok());
            CHECK(contents.problems.empty());
            auto img = device.read_texture(target.value());
            REQUIRE(img.ok());
            return std::move(img).value();
        };

        slash::canvas::Settings s = slash::canvas::settings(world);
        s.cluster_streaming = {};
        slash::canvas::set_settings(world, s);
        const render::Image ref_img = draw_once();

        device.meshes_made = 0;
        device.meshes_destroyed = 0;
        device.indices_replaced = 0;
        device.vertices_uploaded = 0;
        device.last_created_vertices = 0;
        device.last_created_indices = 0;
        device.last_replaced_indices = 0;

        s.cluster_streaming = {.pool_bytes = 8U * 1024U * 1024U, .max_page_loads = 4U};
        slash::canvas::set_settings(world, s);
        const std::size_t cm_made_before = device.cluster_meshes_made;
        const std::size_t cm_destroyed_before = device.cluster_meshes_destroyed;
        const render::Image first_streamed = draw_once();
        if (device.gpu_cluster_culling()) {
            CHECK(device.cluster_meshes_made > cm_made_before);
            CHECK(device.max_cluster_vertices > 0U);
            CHECK(device.live_meshes.empty());
        } else {
            CHECK(device.last_created_vertices > 0U);
            CHECK(device.last_created_vertices < ground_surface.vertices.size());
        }
        CHECK(first_streamed.pixels.size() == ref_img.pixels.size());

        render::Image streamed_img = first_streamed;
        int frames = 0;
        while (renderer.cluster_pages_pending() > 0 && frames < 120) {
            streamed_img = draw_once();
            ++frames;
        }
        streamed_img = draw_once();
        CHECK(renderer.cluster_pages_pending() == 0U);
        const std::size_t diff = max_pixel_diff(streamed_img, ref_img);
        CHECK(diff <= (backend == render::Backend::Software ? 0U : 2U));

        const std::size_t made_before_toggle = device.meshes_made;
        const std::size_t destroyed_before_toggle = device.meshes_destroyed;
        const std::size_t cm_destroyed_before_toggle = device.cluster_meshes_destroyed;
        s.cluster_streaming = {};
        slash::canvas::set_settings(world, s);
        const render::Image back_off = draw_once();
        CHECK(max_pixel_diff(back_off, ref_img) == 0U);
        if (device.gpu_cluster_culling()) {
            CHECK(device.cluster_meshes_destroyed >= cm_destroyed_before_toggle + 1U);
            CHECK(device.cluster_meshes_destroyed > cm_destroyed_before);
        } else {
            CHECK(device.meshes_destroyed >= destroyed_before_toggle + 1U);
        }

        s.cluster_streaming = {.pool_bytes = 8U * 1024U * 1024U, .max_page_loads = 4U};
        slash::canvas::set_settings(world, s);
        const std::size_t cm_made_before_re = device.cluster_meshes_made;
        render::Image back_on = draw_once();
        for (int k = 0; k < 120 && renderer.cluster_pages_pending() > 0; ++k) {
            back_on = draw_once();
        }
        back_on = draw_once();
        if (device.gpu_cluster_culling()) {
            CHECK(device.cluster_meshes_made > cm_made_before_re);
            CHECK(max_pixel_diff(back_on, ref_img) <= 2U);
            const std::size_t draws_before_pan = device.cluster_mesh_draws;
            cam_tf.rotation = {0.0F, 0.35F, 0.0F};
            static_cast<void>(draw_once());
            CHECK(device.cluster_mesh_draws > draws_before_pan);
        } else {
            CHECK(device.meshes_made > made_before_toggle);
            CHECK(max_pixel_diff(back_on, ref_img) <=
                  (backend == render::Backend::Software ? 0U : 2U));

            const render::MeshId before_pan_mesh = device.last_drawn_mesh;
            REQUIRE(before_pan_mesh != render::MeshId::None);
            const auto before_pan_live = device.live_meshes.find(before_pan_mesh);
            REQUIRE(before_pan_live != device.live_meshes.end());
            const std::size_t before_pan_made = device.meshes_made;
            const std::size_t before_pan_uploads = device.vertices_uploaded;
            const std::size_t before_pan_vertex_updates = device.vertex_updates;
            const std::size_t before_pan_idx = device.indices_replaced;
            const std::size_t before_pan_mesh_idx = device.mesh_index_updates[before_pan_mesh];
            const std::size_t before_pan_count = before_pan_live->second.second;
            cam_tf.rotation = {0.0F, 0.35F, 0.0F};
            static_cast<void>(draw_once());
            CHECK(device.meshes_made == before_pan_made);
            CHECK(device.vertices_uploaded == before_pan_uploads);
            CHECK(device.vertex_updates == before_pan_vertex_updates);
            CHECK(device.indices_replaced == before_pan_idx + 1U);
            CHECK(device.last_drawn_mesh == before_pan_mesh);
            const auto after_pan_live = device.live_meshes.find(before_pan_mesh);
            REQUIRE(after_pan_live != device.live_meshes.end());
            CHECK(device.mesh_index_updates[before_pan_mesh] == before_pan_mesh_idx + 1U);
            CHECK(after_pan_live->second.second > 0U);
            CHECK(after_pan_live->second.second != before_pan_count);
        }
        CHECK_FALSE(device.used_destroyed_id);
        CHECK_FALSE(device.saw_none_mesh_draw);
        device.destroy_texture(target.value());
        CHECK(device.live_textures.empty());
    }
    CHECK(saw_software);
#if defined(__APPLE__)
    const bool expect_gpu = !slash::platform::environment_variable("SLASH_EXPECT_GPU").empty();
    const bool skip_gl = !slash::platform::environment_variable("SLASH_SKIP_GL_TESTS").empty();
    if (expect_gpu) {
        CHECK(saw_metal);
        if (!skip_gl) {
            CHECK(saw_opengl);
        }
    }
#endif
}

TEST_CASE("cold-start streamed v2 virtualized Model3D avoids uploading full source mesh") {
    namespace render = slash::render;
    const scene3d::ModelSurface ground_surface = bumpy_ground();
    std::map<std::string, std::string, std::less<>> files{
        {"ground.gltf", surface_gltf(ground_surface)}};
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

    bool saw_software = false;
    for (auto& raw_device : slash::test::drawing_devices()) {
        const render::Backend backend = raw_device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        slash::world::World world(*components);
        slash::canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {160.0F, 120.0F};
        slash::ui::set_settings(world, ui);

        const entt::entity camera = world.create("camera").value();
        world.ecs().emplace<slash::world::Transform3D>(camera);
        world.ecs().emplace<slash::world::Camera3D>(camera);
        const entt::entity sun = world.create("sun").value();
        world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
        world.ecs().emplace<slash::world::SunLight3D>(sun).light_energy = 2.0F;
        const entt::entity ground = world.create("ground").value();
        world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
        auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
        instance.mesh = "ground.gltf";
        instance.virtualized = true;

        slash::canvas::Settings s = slash::canvas::settings(world);
        s.cluster_streaming = {.pool_bytes = 8U * 1024U * 1024U, .max_page_loads = 4U};
        slash::canvas::set_settings(world, s);

        PagingProbeDevice device(*raw_device);
        const auto has_full_mesh = [&] {
            for (const auto& [id, sizes] : device.live_meshes) {
                if (sizes.first == ground_surface.vertices.size()) {
                    return true;
                }
            }
            return false;
        };

        auto target =
            device.create_texture({.width = 160, .height = 120, .render_target = true}, {});
        REQUIRE(target.ok());

        {
            slash::canvas::CanvasRenderer renderer(device, assets);
            const auto draw_once = [&] {
                slash::canvas::FrameContents contents;
                slash::canvas::CanvasOptions opts;
                opts.target = target.value();
                opts.width = 160.0F;
                opts.height = 120.0F;
                opts.pixel_width = 160;
                opts.pixel_height = 120;
                opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
                opts.contents = &contents;
                REQUIRE(renderer.draw(world, opts).ok());
                CHECK(contents.problems.empty());
                auto img = device.read_texture(target.value());
                REQUIRE(img.ok());
                return std::move(img).value();
            };

            const render::Image first = draw_once();
            CHECK_FALSE(device.saw_none_mesh_draw);
            CHECK_FALSE(has_full_mesh());
            const std::size_t first_max_verts = device.gpu_cluster_culling()
                                                    ? device.max_cluster_vertices
                                                    : device.max_created_vertices;
            CHECK(first_max_verts > 0U);
            CHECK(first_max_verts < ground_surface.vertices.size());

            render::Image settled = first;
            for (int k = 0; k < 120 && renderer.cluster_pages_pending() > 0; ++k) {
                settled = draw_once();
            }
            settled = draw_once();
            CHECK(renderer.cluster_pages_pending() == 0U);
            CHECK_FALSE(has_full_mesh());
            if (device.gpu_cluster_culling()) {
                CHECK(device.cluster_mesh_page_updates > 0U);
            } else {
                CHECK(device.max_created_vertices < ground_surface.vertices.size());
            }

            if (backend != render::Backend::OpenGl && backend != render::Backend::OpenGlEs) {
                const entt::entity probe = world.create("probe").value();
                world.ecs().emplace<slash::world::Transform3D>(probe).position = {0.0F, 0.0F,
                                                                                  -25.0F};
                auto& rp = world.ecs().emplace<slash::world::ReflectionProbe>(probe);
                rp.size = {40.0F, 20.0F, 40.0F};
                rp.update_mode = "always";
                static_cast<void>(draw_once());
                CHECK_FALSE(device.saw_none_mesh_draw);
                CHECK_FALSE(has_full_mesh());
                world.destroy(probe);
            }

            const entt::entity ordinary = world.create("ordinary").value();
            world.ecs().emplace<slash::world::Transform3D>(ordinary).position = {0.0F, -3.0F,
                                                                                 -25.0F};
            auto& ord_model = world.ecs().emplace<slash::world::Model3D>(ordinary);
            ord_model.mesh = "ground.gltf";
            ord_model.virtualized = false;
            static_cast<void>(draw_once());
            CHECK(has_full_mesh());

            world.destroy(ordinary);
            static_cast<void>(draw_once());
            CHECK_FALSE(has_full_mesh());

            s.cluster_streaming = {};
            slash::canvas::set_settings(world, s);
            const render::Image ref_img = draw_once();
            CHECK(max_pixel_diff(settled, ref_img) <=
                  (backend == render::Backend::Software ? 0U : 2U));

            s.cluster_streaming = {.pool_bytes = 8U * 1024U * 1024U, .max_page_loads = 4U};
            slash::canvas::set_settings(world, s);
            for (int k = 0; k < 120 && renderer.cluster_pages_pending() > 0; ++k) {
                static_cast<void>(draw_once());
            }
            static_cast<void>(draw_once());
            CHECK_FALSE(has_full_mesh());
        }
        CHECK(device.live_meshes.empty());
        CHECK_FALSE(device.used_destroyed_id);
        CHECK_FALSE(device.saw_none_mesh_draw);

        if (backend != render::Backend::OpenGl && backend != render::Backend::OpenGlEs) {
            const entt::entity probe = world.create("cold_probe").value();
            world.ecs().emplace<slash::world::Transform3D>(probe).position = {0.0F, 0.0F, -25.0F};
            auto& rp = world.ecs().emplace<slash::world::ReflectionProbe>(probe);
            rp.size = {40.0F, 20.0F, 40.0F};
            rp.update_mode = "always";
            {
                slash::canvas::CanvasRenderer renderer(device, assets);
                slash::canvas::FrameContents contents;
                slash::canvas::CanvasOptions opts;
                opts.target = target.value();
                opts.width = 160.0F;
                opts.height = 120.0F;
                opts.pixel_width = 160;
                opts.pixel_height = 120;
                opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
                opts.contents = &contents;
                REQUIRE(renderer.draw(world, opts).ok());
                CHECK(contents.problems.empty());
                CHECK_FALSE(device.saw_none_mesh_draw);
                CHECK_FALSE(has_full_mesh());
                bool saw_cube_atlas = false;
                for (const auto& [tex_id, desc] : device.live_textures) {
                    if (desc.cubes == 1U) {
                        saw_cube_atlas = true;
                    }
                }
                CHECK(saw_cube_atlas);
            }
            CHECK(device.live_meshes.empty());
            CHECK(device.live_textures.size() == 1U);
            CHECK(device.live_textures.contains(target.value()));

            {
                slash::canvas::CanvasRenderer renderer(device, assets);
                slash::canvas::FrameContents contents;
                slash::canvas::CanvasOptions opts;
                opts.target = target.value();
                opts.width = 160.0F;
                opts.height = 120.0F;
                opts.pixel_width = 160;
                opts.pixel_height = 120;
                opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
                opts.contents = &contents;
                device.fail_creates = true;
                REQUIRE(renderer.draw(world, opts).ok());
                CHECK_FALSE(contents.problems.empty());
                CHECK_FALSE(device.saw_none_mesh_draw);
                device.fail_creates = false;
                contents.problems.clear();
                REQUIRE(renderer.draw(world, opts).ok());
                CHECK(contents.problems.empty());
                CHECK_FALSE(device.saw_none_mesh_draw);
                CHECK_FALSE(has_full_mesh());
            }
            CHECK(device.live_meshes.empty());
            CHECK(device.live_textures.size() == 1U);
            CHECK(device.live_textures.contains(target.value()));
        }
        CHECK(device.live_meshes.empty());
        CHECK_FALSE(device.used_destroyed_id);
        device.destroy_texture(target.value());
        CHECK(device.live_textures.empty());
    }
    CHECK(saw_software);
}

TEST_CASE("failed paged cut replacement preserves full fallback cut across eviction and retry") {
    namespace render = slash::render;
    const scene3d::ModelSurface ground_surface = bumpy_ground();
    std::map<std::string, std::string, std::less<>> files{
        {"ground.gltf", surface_gltf(ground_surface)}};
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

    bool saw_software = false;
    for (auto& raw_device : slash::test::drawing_devices()) {
        const render::Backend backend = raw_device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
        const auto run_scenario = [&](std::size_t reduced_pool_bytes) {
            auto components = std::make_shared<slash::world::ComponentRegistry>();
            slash::world::register_builtin_components(*components);
            slash::world::World world(*components);
            slash::canvas::install(world, assets);
            slash::ui::Settings ui;
            ui.viewport = {160.0F, 120.0F};
            slash::ui::set_settings(world, ui);

            const entt::entity camera = world.create("camera").value();
            auto& cam_tf = world.ecs().emplace<slash::world::Transform3D>(camera);
            cam_tf.position = {-12.0F, 0.0F, -33.0F};
            cam_tf.rotation = {0.0F, 3.14F, 0.0F};
            world.ecs().emplace<slash::world::Camera3D>(camera);
            const entt::entity sun = world.create("sun").value();
            world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
            world.ecs().emplace<slash::world::SunLight3D>(sun).light_energy = 2.0F;
            const entt::entity ground = world.create("ground").value();
            world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
            auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
            instance.mesh = "ground.gltf";
            instance.virtualized = true;

            slash::canvas::Settings s = slash::canvas::settings(world);
            s.cluster_streaming = {.pool_bytes = 8U * 1024U * 1024U, .max_page_loads = 100U};
            slash::canvas::set_settings(world, s);

            PagingProbeDevice device(*raw_device);
            device.force_cpu_culling = true;
            auto target =
                device.create_texture({.width = 160, .height = 120, .render_target = true}, {});
            REQUIRE(target.ok());

            struct ResultFrames {
                render::Image pan1;
                render::Image pan2;
                std::size_t pages_after_pan1 = 0;
            } out;
            {
                slash::canvas::CanvasRenderer renderer(device, assets);
                const auto draw_once = [&](bool expect_clean) {
                    slash::canvas::FrameContents contents;
                    slash::canvas::CanvasOptions opts;
                    opts.target = target.value();
                    opts.width = 160.0F;
                    opts.height = 120.0F;
                    opts.pixel_width = 160;
                    opts.pixel_height = 120;
                    opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
                    opts.contents = &contents;
                    REQUIRE(renderer.draw(world, opts).ok());
                    if (expect_clean) {
                        CHECK(contents.problems.empty());
                    } else {
                        CHECK(!contents.problems.empty());
                    }
                    auto img = device.read_texture(target.value());
                    REQUIRE(img.ok());
                    return std::move(img).value();
                };

                for (int k = 0; k < 3; ++k) {
                    static_cast<void>(draw_once(true));
                }
                cam_tf.position = {12.0F, 0.0F, -15.0F};
                cam_tf.rotation = {0.0F, 0.30F, 0.0F};
                s.cluster_streaming = {.pool_bytes = reduced_pool_bytes, .max_page_loads = 100U};
                slash::canvas::set_settings(world, s);
                device.fail_creates = true;
                out.pan1 = draw_once(false);
                out.pages_after_pan1 = renderer.cluster_pages();

                cam_tf.rotation = {0.0F, 0.75F, 0.0F};
                out.pan2 = draw_once(false);

                device.fail_creates = false;
                static_cast<void>(draw_once(true));
            }
            CHECK(device.live_meshes.empty());
            CHECK_FALSE(device.used_destroyed_id);
            CHECK_FALSE(device.saw_none_mesh_draw);
            device.destroy_texture(target.value());
            return out;
        };

        const auto control = run_scenario(8U * 1024U * 1024U);
        const auto reduced = run_scenario(320U * 1024U);
        CHECK(reduced.pages_after_pan1 < control.pages_after_pan1);
        CHECK(max_pixel_diff(control.pan1, reduced.pan1) == 0U);
        CHECK(max_pixel_diff(control.pan2, reduced.pan2) == 0U);
    }
    CHECK(saw_software);
}

TEST_CASE("shrinking cluster streaming pool trims unused pages down to root budget") {
    const auto make_three_group = [] {
        scene3d::ClusterHierarchy h;
        h.source_triangles = 4;
        h.levels = 2;
        const auto add_tri = [&](float x0, float y0, float x1, float y1, float x2, float y2,
                                 std::vector<slash::render::Vertex3D>& verts,
                                 std::vector<std::uint32_t>& idx) {
            const auto base = static_cast<std::uint32_t>(verts.size());
            verts.push_back({.position = {x0, y0, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
            verts.push_back({.position = {x1, y1, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
            verts.push_back({.position = {x2, y2, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
            idx.push_back(base);
            idx.push_back(base + 1);
            idx.push_back(base + 2);
        };
        std::vector<slash::render::Vertex3D> all_verts;
        for (int g = 0; g < 2; ++g) {
            std::vector<std::uint32_t> idx;
            const float ox = static_cast<float>(g) * 10.0F;
            add_tri(ox, 0.0F, ox + 1.0F, 0.0F, ox, 1.0F, all_verts, idx);
            add_tri(ox + 1.0F, 0.0F, ox + 1.0F, 1.0F, ox, 1.0F, all_verts, idx);
            h.clusters.push_back(scene3d::Cluster{
                .vertices = {},
                .indices = idx,
                .bounds = {.center = {ox + 0.5F, 0.5F, 0.0F}, .radius = 1.0F, .error = 0.0F},
                .cone = {},
                .refined = -1,
                .group = g,
                .depth = 0,
            });
            h.groups.push_back(scene3d::ClusterGroup{
                .simplified = {.center = {ox + 0.5F, 0.5F, 0.0F}, .radius = 1.0F, .error = 100.0F},
                .depth = 0,
                .clusters = {static_cast<std::uint32_t>(g)},
            });
        }
        std::vector<std::uint32_t> root_idx0;
        add_tri(0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, all_verts, root_idx0);
        h.clusters.push_back(scene3d::Cluster{
            .vertices = {},
            .indices = root_idx0,
            .bounds = {.center = {0.5F, 0.5F, 0.0F}, .radius = 1.0F, .error = 0.0F},
            .cone = {},
            .refined = 0,
            .group = 2,
            .depth = 1,
        });
        std::vector<std::uint32_t> root_idx1;
        add_tri(10.0F, 0.0F, 11.0F, 0.0F, 10.0F, 1.0F, all_verts, root_idx1);
        h.clusters.push_back(scene3d::Cluster{
            .vertices = {},
            .indices = root_idx1,
            .bounds = {.center = {10.5F, 0.5F, 0.0F}, .radius = 1.0F, .error = 0.0F},
            .cone = {},
            .refined = 1,
            .group = 2,
            .depth = 1,
        });
        h.groups.push_back(scene3d::ClusterGroup{
            .simplified = {.center = {5.5F, 0.5F, 0.0F},
                           .radius = 6.0F,
                           .error = std::numeric_limits<float>::max()},
            .depth = 1,
            .clusters = {2U, 3U},
        });
        return std::pair{std::move(h), std::move(all_verts)};
    };

    const auto check_version = [&](bool v2) {
        CAPTURE(v2);
        const auto [h, verts] = make_three_group();
        const auto file = std::make_shared<const std::vector<std::uint8_t>>(
            v2 ? scene3d::write_cluster_pages(h, verts) : scene3d::write_cluster_pages(h));
        REQUIRE(!file->empty());

        auto root_probe =
            scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file), {});
        REQUIRE(root_probe.ok());
        const std::size_t root_bytes = root_probe.value().stats().resident_bytes;
        const std::size_t root_compressed = root_probe.value().stats().compressed_bytes;
        REQUIRE(root_bytes > 0U);

        auto streamer_res =
            scene3d::ClusterStreamer::open(scene3d::cluster_pages_in_memory(file),
                                           {.pool_bytes = root_bytes * 2U, .max_page_loads = 1U});
        REQUIRE(streamer_res.ok());
        scene3d::ClusterStreamer streamer = std::move(streamer_res).value();
        const scene3d::ClusterView close_view{.camera = {0.5F, 0.5F, 2.0F},
                                              .projection = 1.0F,
                                              .height = 1000.0F,
                                              .near = 0.05F,
                                              .threshold = 1.0F,
                                              .scale = 1.0F};
        const scene3d::ClusterView far_view{.camera = {0.5F, 0.5F, 1000000.0F},
                                            .projection = 1.0F,
                                            .height = 100.0F,
                                            .near = 0.05F,
                                            .threshold = 1000.0F,
                                            .scale = 1.0F};

        static_cast<void>(streamer.select(close_view));
        REQUIRE(streamer.update().ok());
        REQUIRE(streamer.stats().resident_pages == 2U);
        REQUIRE(streamer.stats().resident_bytes == root_bytes * 2U);

        streamer.set_settings({.pool_bytes = root_bytes, .max_page_loads = 1U});
        const auto active_cut = streamer.select(close_view);
        REQUIRE(streamer.update().ok());
        CHECK(streamer.stats().resident_pages == 2U);
        CHECK(streamer.stats().resident_bytes == root_bytes * 2U);
        CHECK(!active_cut.empty());

        const auto root_only = streamer.select(far_view);
        REQUIRE(root_only.size() == 2U);
        REQUIRE(root_only[0] == 2U);
        REQUIRE(root_only[1] == 3U);
        REQUIRE(streamer.update().ok());
        const scene3d::ClusterStreamingStats after = streamer.stats();
        CHECK(after.resident_pages == 1U);
        CHECK(after.resident_bytes == root_bytes);
        CHECK(after.compressed_bytes == root_compressed);
        CHECK(after.evictions >= 1U);
        CHECK(after.pending_pages == 0U);
        for (std::size_t g = 0U; g < 2U; ++g) {
            CHECK_FALSE(streamer.resident(g));
            for (const std::uint32_t c : streamer.hierarchy().groups[g].clusters) {
                CHECK(streamer.hierarchy().clusters[c].vertices.capacity() == 0U);
                CHECK(streamer.hierarchy().clusters[c].indices.capacity() == 0U);
            }
        }
    };
    check_version(true);
    check_version(false);

    const scene3d::ModelSurface ground_surface = bumpy_ground();
    std::map<std::string, std::string, std::less<>> files{
        {"ground.gltf", surface_gltf(ground_surface)}};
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

    auto components = std::make_shared<slash::world::ComponentRegistry>();
    slash::world::register_builtin_components(*components);
    slash::world::World world(*components);
    slash::canvas::install(world, assets);
    slash::ui::Settings ui;
    ui.viewport = {160.0F, 120.0F};
    slash::ui::set_settings(world, ui);

    const entt::entity camera = world.create("camera").value();
    auto& cam_tf = world.ecs().emplace<slash::world::Transform3D>(camera);
    world.ecs().emplace<slash::world::Camera3D>(camera);
    const entt::entity ground = world.create("ground").value();
    world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
    auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
    instance.mesh = "ground.gltf";
    instance.virtualized = true;

    auto device = slash::render::create_software_device();
    slash::canvas::CanvasRenderer renderer(*device, assets);
    auto target = device->create_texture({.width = 160, .height = 120, .render_target = true}, {});
    REQUIRE(target.ok());
    const auto draw_once = [&] {
        slash::canvas::CanvasOptions opts;
        opts.target = target.value();
        opts.width = 160.0F;
        opts.height = 120.0F;
        opts.pixel_width = 160;
        opts.pixel_height = 120;
        opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
        REQUIRE(renderer.draw(world, opts).ok());
    };
    slash::canvas::Settings s = slash::canvas::settings(world);
    s.cluster_streaming = {.pool_bytes = 8U * 1024U * 1024U, .max_page_loads = 100U};
    slash::canvas::set_settings(world, s);
    draw_once();
    draw_once();
    const std::size_t warmed_pages = renderer.cluster_pages();
    REQUIRE(warmed_pages > 1U);

    cam_tf.position = {0.0F, 0.0F, 100000.0F};
    s.cluster_streaming = {.pool_bytes = 1U, .max_page_loads = 0U};
    slash::canvas::set_settings(world, s);
    draw_once();
    CHECK(renderer.cluster_pages_pending() == 0U);
    CHECK(renderer.cluster_pages() < warmed_pages);
    device->destroy_texture(target.value());
}

TEST_CASE("cluster_geometry populates per-cluster bases and rejects overflowed cuts") {
    scene3d::ClusterHierarchy h;
    scene3d::Cluster c0;
    c0.vertices.resize(3);
    c0.indices = {0U, 1U, 2U};
    scene3d::Cluster c1;
    c1.vertices.resize(4);
    c1.indices = {0U, 2U, 3U};
    h.clusters.push_back(std::move(c0));
    h.clusters.push_back(std::move(c1));
    const std::vector<std::uint32_t> cut{0U, 1U};
    const scene3d::ClusterGeometry geom = scene3d::cluster_geometry(h, cut);
    REQUIRE(geom.bases.size() == 2U);
    CHECK(geom.bases[0] == 0U);
    CHECK(geom.bases[1] == 3U);
    CHECK(geom.vertices.size() == 7U);
    CHECK(geom.indices == std::vector<std::uint32_t>{0U, 1U, 2U, 3U, 5U, 6U});

    h.clusters[1].indices = {0U, 1U, 4U};
    const scene3d::ClusterGeometry bad = scene3d::cluster_geometry(h, cut);
    CHECK(bad.vertices.empty());
    CHECK(bad.indices.empty());
    CHECK(bad.bases.empty());

    scene3d::ClusterHierarchy repeated;
    scene3d::Cluster big;
    big.vertices.resize(65536U);
    big.indices = {0U, 1U, 2U};
    repeated.clusters.push_back(std::move(big));
    const std::size_t max_vertices = std::vector<slash::render::Vertex3D>{}.max_size();
    const std::size_t max_u32 = std::numeric_limits<std::uint32_t>::max();
    const std::size_t vertex_limit = std::min(max_vertices, max_u32);
    const std::size_t repeat_count = (vertex_limit / 65536U) + 1U;
    const std::vector<std::uint32_t> too_many(repeat_count, 0U);
    const scene3d::ClusterGeometry overflowed = scene3d::cluster_geometry(repeated, too_many);
    CHECK(overflowed.vertices.empty());
    CHECK(overflowed.indices.empty());
    CHECK(overflowed.bases.empty());
}

TEST_CASE("cold-start streamed Model3D receives VoxelLighting3D on frame 1") {
    namespace render = slash::render;
    const scene3d::ModelSurface ground_surface = bumpy_ground();
    std::map<std::string, std::string, std::less<>> files{
        {"ground.gltf", surface_gltf(ground_surface)}};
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

    std::string baked_voxel_json;
    {
        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        slash::world::World bake_world(*components);
        const entt::entity emitter = bake_world.create("emitter").value();
        bake_world.ecs().emplace<slash::world::Transform3D>(emitter).position = {0.0F, 4.5F,
                                                                                 -25.0F};
        bake_world.ecs().emplace<slash::world::Model3D>(emitter);
        bake_world.ecs().emplace<slash::world::PlaneGeometry>(emitter).size = {28.0F, 28.0F};
        auto& surf = bake_world.ecs().emplace<slash::world::Surface3D>(emitter);
        surf.cull_mode = "disabled";
        surf.emission_enabled = true;
        surf.emission = {1.0F, 0.35F, 0.1F, 1.0F};
        surf.emission_energy_multiplier = 6.0F;
        const entt::entity gi = bake_world.create("gi").value();
        bake_world.ecs().emplace<slash::world::Transform3D>(gi).position = {0.0F, -3.0F, -25.0F};
        auto& vl = bake_world.ecs().emplace<slash::world::VoxelLighting3D>(gi);
        vl.subdiv = "64";
        vl.size = {40.0F, 40.0F, 40.0F};
        vl.interior = true;
        const auto baked = scene3d::bake_voxel_gi(bake_world, gi, {});
        REQUIRE(baked.ok());
        baked_voxel_json = slash::json::write(scene3d::voxel_gi_json(baked.value().data),
                                              slash::json::Style::Compact);
    }
    files.emplace("gi.voxellight.json", baked_voxel_json);

    bool saw_software = false;
#if defined(__APPLE__)
    bool saw_metal = false;
#endif
    for (auto& raw_device : slash::test::drawing_devices()) {
        const render::Backend backend = raw_device->backend();
        if (backend == render::Backend::OpenGl || backend == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
#if defined(__APPLE__)
        else if (backend == render::Backend::Metal) {
            saw_metal = true;
        }
#endif

        const auto run_scene = [&](bool with_voxel) -> std::pair<render::Image, render::Image> {
            auto components = std::make_shared<slash::world::ComponentRegistry>();
            slash::world::register_builtin_components(*components);
            slash::world::World world(*components);
            slash::canvas::install(world, assets);
            slash::ui::Settings ui;
            ui.viewport = {160.0F, 120.0F};
            slash::ui::set_settings(world, ui);

            const entt::entity camera = world.create("camera").value();
            world.ecs().emplace<slash::world::Transform3D>(camera);
            world.ecs().emplace<slash::world::Camera3D>(camera);
            const entt::entity env_ent = world.create("env").value();
            auto& env = world.ecs().emplace<slash::world::Environment3D>(env_ent);
            env.ambient_light_source = "color";
            env.ambient_light_color = {0.1F, 0.2F, 0.6F, 1.0F};
            const entt::entity sun = world.create("sun").value();
            world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
            world.ecs().emplace<slash::world::SunLight3D>(sun).light_energy = 0.1F;
            const entt::entity ground = world.create("ground").value();
            world.ecs().emplace<slash::world::Transform3D>(ground).position = {0.0F, -3.0F, -25.0F};
            auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
            instance.mesh = "ground.gltf";
            instance.virtualized = true;
            if (with_voxel) {
                const entt::entity gi = world.create("gi").value();
                world.ecs().emplace<slash::world::Transform3D>(gi).position = {0.0F, -3.0F, -25.0F};
                auto& vl = world.ecs().emplace<slash::world::VoxelLighting3D>(gi);
                vl.subdiv = "64";
                vl.size = {40.0F, 40.0F, 40.0F};
                vl.interior = true;
                vl.data = "gi.voxellight.json";
            }

            slash::canvas::Settings s = slash::canvas::settings(world);
            s.cluster_streaming = {.pool_bytes = 1024U, .max_page_loads = 4U};
            slash::canvas::set_settings(world, s);

            PagingProbeDevice device(*raw_device);
            auto target =
                device.create_texture({.width = 160, .height = 120, .render_target = true}, {});
            REQUIRE(target.ok());
            render::Image frame1;
            render::Image frame2;
            {
                slash::canvas::CanvasRenderer renderer(device, assets);
                const auto draw_once = [&] {
                    slash::canvas::FrameContents contents;
                    slash::canvas::CanvasOptions opts;
                    opts.target = target.value();
                    opts.width = 160.0F;
                    opts.height = 120.0F;
                    opts.pixel_width = 160;
                    opts.pixel_height = 120;
                    opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
                    opts.contents = &contents;
                    REQUIRE(renderer.draw(world, opts).ok());
                    CHECK(contents.problems.empty());
                    auto img = device.read_texture(target.value());
                    REQUIRE(img.ok());
                    return std::move(img).value();
                };
                frame1 = draw_once();
                for (const auto& [id, sizes] : device.live_meshes) {
                    CHECK(sizes.first != ground_surface.vertices.size());
                }
                frame2 = draw_once();
                for (const auto& [id, sizes] : device.live_meshes) {
                    CHECK(sizes.first != ground_surface.vertices.size());
                }
                CHECK_FALSE(device.saw_none_mesh_draw);
                const std::size_t max_verts = device.gpu_cluster_culling()
                                                  ? device.max_cluster_vertices
                                                  : device.max_created_vertices;
                CHECK(max_verts > 0U);
                CHECK(max_verts < ground_surface.vertices.size());
                for (const auto& [id, verts] : device.live_cluster_meshes) {
                    CHECK(verts != ground_surface.vertices.size());
                }
            }
            CHECK(device.live_meshes.empty());
            device.destroy_texture(target.value());
            CHECK(device.live_textures.empty());
            return {std::move(frame1), std::move(frame2)};
        };

        const auto [lit1, lit2] = run_scene(true);
        const auto [unlit1, unlit2] = run_scene(false);
        CHECK(max_pixel_diff(lit1, lit2) == 0U);
        CHECK(max_pixel_diff(unlit1, unlit2) == 0U);
        CHECK(max_pixel_diff(lit1, unlit1) > 10U);
    }
    CHECK(saw_software);
#if defined(__APPLE__)
    const bool expect_gpu = !slash::platform::environment_variable("SLASH_EXPECT_GPU").empty();
    if (expect_gpu) {
        CHECK(saw_metal);
    }
#endif
}

TEST_CASE("cold-start streamed Model3D honors CPU whole-mesh occlusion on frame 1") {
    namespace render = slash::render;
    const scene3d::ModelSurface ground_surface = bumpy_ground();
    std::map<std::string, std::string, std::less<>> files{
        {"ground.gltf", surface_gltf(ground_surface)}};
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

    bool saw_software = false;
#if defined(__APPLE__)
    bool saw_metal = false;
    bool saw_opengl = false;
#endif
    for (auto& raw_device : slash::test::drawing_devices()) {
        const render::Backend backend = raw_device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
#if defined(__APPLE__)
        else if (backend == render::Backend::Metal) {
            saw_metal = true;
        } else if (backend == render::Backend::OpenGl) {
            saw_opengl = true;
        }
#endif

        for (const bool cull_clusters : {false, true}) {
            CAPTURE(cull_clusters);
            auto components = std::make_shared<slash::world::ComponentRegistry>();
            slash::world::register_builtin_components(*components);
            slash::world::World world(*components);
            slash::canvas::install(world, assets);
            slash::ui::Settings ui;
            ui.viewport = {160.0F, 120.0F};
            slash::ui::set_settings(world, ui);

            const entt::entity camera = world.create("camera").value();
            world.ecs().emplace<slash::world::Transform3D>(camera);
            world.ecs().emplace<slash::world::Camera3D>(camera);
            const entt::entity sun = world.create("sun").value();
            world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
            world.ecs().emplace<slash::world::SunLight3D>(sun).light_energy = 2.0F;
            const entt::entity ground = world.create("ground").value();
            auto& gtf = world.ecs().emplace<slash::world::Transform3D>(ground);
            gtf.position = {0.0F, 0.0F, -60.0F};
            gtf.rotation = {1.3F, 0.0F, 0.0F};
            auto& instance = world.ecs().emplace<slash::world::Model3D>(ground);
            instance.mesh = "ground.gltf";
            instance.virtualized = true;
            instance.cast_shadow = "off";

            const entt::entity wall = world.create("occluder").value();
            world.ecs().emplace<slash::world::Transform3D>(wall).position = {0.0F, 0.0F, -5.0F};
            auto& occluder = world.ecs().emplace<slash::world::Occluder3D>(wall);
            occluder.shape = "quad";
            occluder.size = {30.0F, 30.0F, 1.0F};

            slash::canvas::Settings s = slash::canvas::settings(world);
            s.cluster_streaming = {.pool_bytes = 1024U, .max_page_loads = 4U};
            s.occlusion_culling = {.enabled = true, .rays_per_thread = 512, .jitter = false};
            slash::canvas::set_settings(world, s);

            PagingProbeDevice device(*raw_device);
            auto target =
                device.create_texture({.width = 160, .height = 120, .render_target = true}, {});
            REQUIRE(target.ok());
            {
                slash::canvas::CanvasRenderer renderer(device, assets);
                const auto draw_once = [&] {
                    slash::canvas::FrameContents contents;
                    slash::canvas::CanvasOptions opts;
                    opts.target = target.value();
                    opts.width = 160.0F;
                    opts.height = 120.0F;
                    opts.pixel_width = 160;
                    opts.pixel_height = 120;
                    opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
                    opts.cull_clusters = cull_clusters;
                    opts.contents = &contents;
                    REQUIRE(renderer.draw(world, opts).ok());
                    CHECK(contents.problems.empty());
                    auto img = device.read_texture(target.value());
                    REQUIRE(img.ok());
                    return std::move(img).value();
                };
                const render::Image frame1 = draw_once();
                CHECK(renderer.meshes_occluded() == 1U);
                CHECK(device.meshes_made == 0U);
                const render::Image frame2 = draw_once();
                CHECK(renderer.meshes_occluded() == 1U);
                CHECK(max_pixel_diff(frame1, frame2) == 0U);
                for (const auto& [id, sizes] : device.live_meshes) {
                    CHECK(sizes.first != ground_surface.vertices.size());
                }
                CHECK_FALSE(device.saw_none_mesh_draw);
            }
            CHECK(device.live_meshes.empty());
            device.destroy_texture(target.value());
            CHECK(device.live_textures.empty());
        }
    }
    CHECK(saw_software);
#if defined(__APPLE__)
    const bool expect_gpu = !slash::platform::environment_variable("SLASH_EXPECT_GPU").empty();
    const bool skip_gl = !slash::platform::environment_variable("SLASH_SKIP_GL_TESTS").empty();
    if (expect_gpu) {
        CHECK(saw_metal);
        if (!skip_gl) {
            CHECK(saw_opengl);
        }
    }
#endif
}

TEST_CASE("ClusterStreamPool enforces global budgets, eviction, and surface lifecycle") {
    const scene3d::ModelSurface sphere = big_ball();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    REQUIRE(hierarchy.groups.size() >= 3U);
    auto file = std::make_shared<const std::vector<std::uint8_t>>(
        scene3d::write_cluster_pages(hierarchy, sphere.vertices));

    scene3d::ClusterStreamPool pool({.pool_bytes = 0, .max_page_loads = 2, .async_reads = false});
    auto s1_res = pool.add_surface(scene3d::cluster_pages_in_memory(file));
    auto s2_res = pool.add_surface(scene3d::cluster_pages_in_memory(file));
    REQUIRE(s1_res.ok());
    REQUIRE(s2_res.ok());
    const scene3d::ClusterStreamSurfaceId s1 = s1_res.value();
    const scene3d::ClusterStreamSurfaceId s2 = s2_res.value();
    CHECK(pool.paged_vertices(s1));
    CHECK(pool.residency_revision(s1) == 1U);
    const std::size_t root_bytes = pool.stats().resident_bytes;
    const std::size_t root_pages = pool.stats().resident_pages;
    REQUIRE(root_pages >= 2U);

    const scene3d::ClusterView close = view_from(15.0F);
    (void)pool.select(s1, close);
    (void)pool.select(s2, close);
    REQUIRE(pool.update().ok());
    CHECK(pool.stats().loads <= 2U);
    CHECK(pool.stats().in_flight_pages == 0U);
    const std::size_t after_load_bytes = pool.stats().resident_bytes;
    CHECK(after_load_bytes > root_bytes);

    pool.set_settings({.pool_bytes = root_bytes, .max_page_loads = 2, .async_reads = false});
    REQUIRE(pool.update().ok());
    CHECK(pool.stats().resident_bytes <= root_bytes);
    CHECK(pool.stats().evictions > 0U);
    CHECK(pool.residency_revision(s1) + pool.residency_revision(s2) > 2U);

    const std::size_t before_remove = pool.stats().resident_bytes;
    pool.remove_surface(s1);
    CHECK(pool.stats().resident_bytes < before_remove);
    CHECK(pool.hierarchy(s1) == nullptr);
    CHECK(pool.residency_revision(s1) == 0U);
    pool.remove_surface(s2);
    CHECK(pool.stats().resident_bytes == 0U);
    CHECK(pool.stats().resident_pages == 0U);
}

TEST_CASE("ClusterStreamPool async reads match sync mode and handle removal and errors") {
    const scene3d::ModelSurface sphere = big_ball();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    auto file = std::make_shared<const std::vector<std::uint8_t>>(
        scene3d::write_cluster_pages(hierarchy, sphere.vertices));

    const scene3d::ClusterView close = view_from(15.0F);
    scene3d::ClusterStreamPool sync_pool(
        {.pool_bytes = 0, .max_page_loads = 4, .async_reads = false});
    scene3d::ClusterStreamPool async_pool(
        {.pool_bytes = 0, .max_page_loads = 4, .async_reads = true});
    const auto sync_s = sync_pool.add_surface(scene3d::cluster_pages_in_memory(file)).value();
    const auto async_s = async_pool.add_surface(scene3d::cluster_pages_in_memory(file)).value();

    for (int step = 0; step < 30; ++step) {
        (void)sync_pool.select(sync_s, close);
        REQUIRE(sync_pool.update().ok());
        if (sync_pool.stats().pending_pages == 0U) {
            break;
        }
    }
    for (int step = 0; step < 30; ++step) {
        (void)async_pool.select(async_s, close);
        REQUIRE(async_pool.update().ok());
        REQUIRE(async_pool.wait_idle().ok());
        if (async_pool.stats().pending_pages == 0U && async_pool.stats().in_flight_pages == 0U) {
            break;
        }
    }

    CHECK(async_pool.stats().resident_pages == sync_pool.stats().resident_pages);
    CHECK(async_pool.stats().resident_bytes == sync_pool.stats().resident_bytes);
    CHECK(async_pool.stats().in_flight_pages == 0U);
    for (std::size_t g = 0; g < hierarchy.groups.size(); ++g) {
        CHECK(async_pool.resident(async_s, g) == sync_pool.resident(sync_s, g));
    }

    auto mid_s = async_pool.add_surface(scene3d::cluster_pages_in_memory(file)).value();
    (void)async_pool.select(mid_s, close);
    REQUIRE(async_pool.update().ok());
    async_pool.remove_surface(mid_s);
    REQUIRE(async_pool.wait_idle().ok());
    CHECK(async_pool.stats().in_flight_pages == 0U);

    auto index_opt = scene3d::read_cluster_page_index(scene3d::cluster_pages_in_memory(file));
    REQUIRE(index_opt.ok());
    const scene3d::ClusterPageIndex& idx = index_opt.value();
    std::vector<bool> has_parent(idx.pages.size(), false);
    for (const scene3d::Cluster& c : idx.hierarchy.clusters) {
        if (c.refined >= 0 && static_cast<std::size_t>(c.refined) < has_parent.size()) {
            has_parent[static_cast<std::size_t>(c.refined)] = true;
        }
    }
    std::size_t fail_group = idx.pages.size();
    for (const scene3d::Cluster& c : idx.hierarchy.clusters) {
        if (c.group >= 0 && static_cast<std::size_t>(c.group) < has_parent.size() &&
            !has_parent[static_cast<std::size_t>(c.group)] && c.refined >= 0 &&
            static_cast<std::size_t>(c.refined) < idx.pages.size()) {
            fail_group = static_cast<std::size_t>(c.refined);
            break;
        }
    }
    REQUIRE(fail_group < idx.pages.size());
    const scene3d::ClusterPage fail_page = idx.pages[fail_group];
    auto flaky = [file, fail_page](std::uint64_t offset,
                                   std::size_t bytes) -> slash::Result<std::vector<std::uint8_t>> {
        if (offset == fail_page.offset && bytes == fail_page.bytes) {
            return slash::make_error(slash::ErrorCode::PlatformFailure,
                                     "simulated page read error");
        }
        return scene3d::cluster_pages_in_memory(file)(offset, bytes);
    };
    scene3d::ClusterStreamPool err_pool(
        {.pool_bytes = 0, .max_page_loads = 4, .async_reads = true});
    auto err_s_res = err_pool.add_surface(flaky);
    REQUIRE(err_s_res.ok());
    const auto err_s = err_s_res.value();
    const std::size_t baseline_pages = err_pool.stats().resident_pages;
    bool saw_err = false;
    const scene3d::ClusterView super_close = view_from(1.0F);
    for (int step = 0; step < 32 && !saw_err; ++step) {
        (void)err_pool.select(err_s, super_close);
        if (!err_pool.update().ok()) {
            saw_err = true;
            break;
        }
        if (!err_pool.wait_idle().ok()) {
            saw_err = true;
            break;
        }
    }
    CHECK(saw_err);
    CHECK_FALSE(err_pool.resident(err_s, fail_group));
    CHECK(err_pool.stats().resident_pages >= baseline_pages);
    CHECK(err_pool.stats().in_flight_pages == 0U);
}

TEST_CASE("ClusterStreamPool depth tie-breaking loads coarser first and evicts finer first") {
    std::vector<slash::render::Vertex3D> verts;
    const auto add_tri = [&](float x) {
        const auto base = static_cast<std::uint32_t>(verts.size());
        verts.push_back({.position = {x, 0.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
        verts.push_back({.position = {x + 1.0F, 0.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
        verts.push_back({.position = {x, 1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
        return std::vector<std::uint32_t>{base, base + 1U, base + 2U};
    };

    scene3d::ClusterHierarchy h;

    const std::vector<std::uint32_t> i0 = add_tri(0.0F);
    const std::vector<std::uint32_t> i1 = add_tri(2.0F);
    const std::vector<std::uint32_t> i2 = add_tri(4.0F);
    const std::vector<std::uint32_t> i3 = add_tri(6.0F);

    const scene3d::ClusterBounds child_bounds{
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 1.0F,
        .error = 10.0F,
    };
    const scene3d::ClusterBounds root_bounds{
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 2.0F,
        .error = std::numeric_limits<float>::max(),
    };

    h.clusters.push_back({.vertices = {},
                          .indices = i2,
                          .bounds = child_bounds,
                          .cone = {},
                          .refined = -1,
                          .group = 0,
                          .depth = 0});
    h.clusters.push_back({.vertices = {},
                          .indices = i3,
                          .bounds = child_bounds,
                          .cone = {},
                          .refined = -1,
                          .group = 1,
                          .depth = 1});
    h.clusters.push_back({.vertices = {},
                          .indices = i0,
                          .bounds = root_bounds,
                          .cone = {},
                          .refined = 0,
                          .group = 2,
                          .depth = 2});
    h.clusters.push_back({.vertices = {},
                          .indices = i1,
                          .bounds = root_bounds,
                          .cone = {},
                          .refined = 1,
                          .group = 2,
                          .depth = 2});
    h.groups.push_back({.simplified = child_bounds, .depth = 0, .clusters = {0}});
    h.groups.push_back({.simplified = child_bounds, .depth = 1, .clusters = {1}});
    h.groups.push_back({.simplified = root_bounds, .depth = 2, .clusters = {2, 3}});

    auto file =
        std::make_shared<const std::vector<std::uint8_t>>(scene3d::write_cluster_pages(h, verts));
    auto idx_res = scene3d::read_cluster_page_index(scene3d::cluster_pages_in_memory(file));
    REQUIRE(idx_res.ok());
    const std::size_t root_bytes = idx_res.value().pages[2].decoded_bytes;
    const std::size_t child_bytes = idx_res.value().pages[0].decoded_bytes;
    REQUIRE(child_bytes == idx_res.value().pages[1].decoded_bytes);

    scene3d::ClusterStreamPool load_pool(
        {.pool_bytes = 0, .max_page_loads = 1, .async_reads = false});
    const auto ls = load_pool.add_surface(scene3d::cluster_pages_in_memory(file)).value();
    const scene3d::ClusterView close = view_from(5.0F);
    (void)load_pool.select(ls, close);
    REQUIRE(load_pool.update().ok());
    CHECK_FALSE(load_pool.resident(ls, 0));
    CHECK(load_pool.resident(ls, 1));

    scene3d::ClusterStreamPool evict_pool(
        {.pool_bytes = 0, .max_page_loads = 2, .async_reads = false});
    const auto es = evict_pool.add_surface(scene3d::cluster_pages_in_memory(file)).value();
    (void)evict_pool.select(es, close);
    REQUIRE(evict_pool.update().ok());
    REQUIRE(evict_pool.resident(es, 0));
    REQUIRE(evict_pool.resident(es, 1));

    evict_pool.set_settings(
        {.pool_bytes = root_bytes + child_bytes, .max_page_loads = 0, .async_reads = false});
    REQUIRE(evict_pool.update().ok());
    CHECK_FALSE(evict_pool.resident(es, 0));
    CHECK(evict_pool.resident(es, 1));
}

TEST_CASE("ClusterStreamPool drains in-flight reads when async_reads turns false") {
    const scene3d::ModelSurface sphere = big_ball();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    auto file = std::make_shared<const std::vector<std::uint8_t>>(
        scene3d::write_cluster_pages(hierarchy, sphere.vertices));
    auto idx_res = scene3d::read_cluster_page_index(scene3d::cluster_pages_in_memory(file));
    REQUIRE(idx_res.ok());
    const std::uint64_t pages_start = idx_res.value().pages.front().offset;

    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool gate_armed = false;
    bool gate_entered = false;
    bool gate_release = false;

    auto gated_reader =
        [file, pages_start, &gate_mu, &gate_cv, &gate_armed, &gate_entered, &gate_release](
            std::uint64_t offset, std::size_t bytes) -> slash::Result<std::vector<std::uint8_t>> {
        if (offset >= pages_start) {
            std::unique_lock<std::mutex> lock(gate_mu);
            if (gate_armed && !gate_release) {
                gate_entered = true;
                gate_cv.notify_all();
                gate_cv.wait(lock, [&] { return gate_release; });
            }
        }
        return scene3d::cluster_pages_in_memory(file)(offset, bytes);
    };

    scene3d::ClusterStreamPool pool({.pool_bytes = 0, .max_page_loads = 2, .async_reads = true});
    const auto s = pool.add_surface(gated_reader).value();
    const std::size_t root_pages = pool.stats().resident_pages;
    {
        const std::lock_guard<std::mutex> lock(gate_mu);
        gate_armed = true;
    }

    const scene3d::ClusterView close = view_from(15.0F);
    (void)pool.select(s, close);
    REQUIRE(pool.update().ok());
    CHECK(pool.stats().in_flight_pages > 0U);
    CHECK(pool.stats().pending_pages > 0U);

    {
        std::unique_lock<std::mutex> lock(gate_mu);
        gate_cv.wait(lock, [&] { return gate_entered; });
    }

    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        const std::lock_guard<std::mutex> lock(gate_mu);
        gate_release = true;
        gate_cv.notify_all();
    });

    pool.set_settings({.pool_bytes = 0, .max_page_loads = 2, .async_reads = false});
    REQUIRE(pool.update().ok());
    releaser.join();

    CHECK(pool.stats().in_flight_pages == 0U);
    CHECK(pool.stats().resident_pages > root_pages);
    CHECK(pool.stats().pending_pages == 0U);
}

TEST_CASE("ClusterStreamPool async budgeting avoids premature eviction and drains by priority") {
    std::vector<slash::render::Vertex3D> verts;
    const auto add_tri = [&](float x) {
        const auto base = static_cast<std::uint32_t>(verts.size());
        verts.push_back({.position = {x, 0.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
        verts.push_back({.position = {x + 1.0F, 0.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
        verts.push_back({.position = {x, 1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
        return std::vector<std::uint32_t>{base, base + 1U, base + 2U};
    };

    scene3d::ClusterHierarchy h;

    const std::vector<std::uint32_t> i2 = add_tri(4.0F);
    const std::vector<std::uint32_t> i3 = add_tri(6.0F);
    const std::vector<std::uint32_t> i4 = add_tri(8.0F);

    const auto root_base = static_cast<std::uint32_t>(verts.size());
    verts.push_back({.position = {0.0F, 0.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
    verts.push_back({.position = {1.0F, 0.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
    verts.push_back({.position = {0.0F, 1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
    verts.push_back({.position = {1.0F, 1.0F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}});
    const std::vector<std::uint32_t> root_i{root_base,      root_base + 1U, root_base + 2U,
                                            root_base + 1U, root_base + 3U, root_base + 2U};

    const scene3d::ClusterBounds root_bounds{
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 2.0F,
        .error = std::numeric_limits<float>::max(),
    };
    const scene3d::ClusterBounds low_bounds{
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 1.0F,
        .error = 1.0F,
    };
    const scene3d::ClusterBounds high_bounds{
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 1.0F,
        .error = 20.0F,
    };
    const scene3d::ClusterBounds mid_bounds{
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 1.0F,
        .error = 0.5F,
    };

    h.clusters.push_back({.vertices = {},
                          .indices = i2,
                          .bounds = low_bounds,
                          .cone = {},
                          .refined = -1,
                          .group = 0,
                          .depth = 0});
    h.clusters.push_back({.vertices = {},
                          .indices = i3,
                          .bounds = high_bounds,
                          .cone = {},
                          .refined = -1,
                          .group = 1,
                          .depth = 0});
    h.clusters.push_back({.vertices = {},
                          .indices = i4,
                          .bounds = mid_bounds,
                          .cone = {},
                          .refined = -1,
                          .group = 2,
                          .depth = 0});
    h.clusters.push_back({.vertices = {},
                          .indices = root_i,
                          .bounds = root_bounds,
                          .cone = {},
                          .refined = 0,
                          .group = 3,
                          .depth = 1});
    h.clusters.push_back({.vertices = {},
                          .indices = {},
                          .bounds = root_bounds,
                          .cone = {},
                          .refined = 1,
                          .group = 3,
                          .depth = 1});
    h.clusters.push_back({.vertices = {},
                          .indices = {},
                          .bounds = root_bounds,
                          .cone = {},
                          .refined = 2,
                          .group = 3,
                          .depth = 1});
    h.groups.push_back({.simplified = low_bounds, .depth = 0, .clusters = {0}});
    h.groups.push_back({.simplified = high_bounds, .depth = 0, .clusters = {1}});
    h.groups.push_back({.simplified = mid_bounds, .depth = 0, .clusters = {2}});
    h.groups.push_back({.simplified = root_bounds, .depth = 1, .clusters = {3, 4, 5}});

    auto file =
        std::make_shared<const std::vector<std::uint8_t>>(scene3d::write_cluster_pages(h, verts));
    auto idx_res = scene3d::read_cluster_page_index(scene3d::cluster_pages_in_memory(file));
    REQUIRE(idx_res.ok());
    const scene3d::ClusterPageIndex& idx = idx_res.value();
    const std::size_t root_bytes = idx.pages[3].decoded_bytes;
    const std::size_t child_bytes = idx.pages[0].decoded_bytes;
    REQUIRE(child_bytes == idx.pages[1].decoded_bytes);
    REQUIRE(child_bytes == idx.pages[2].decoded_bytes);
    REQUIRE(root_bytes >= child_bytes);
    REQUIRE(root_bytes < 2U * child_bytes);

    const std::size_t tight_pool = root_bytes + child_bytes;

    {
        std::atomic<bool> fail_group1{false};
        auto reader = [file, &idx, &fail_group1](
                          std::uint64_t offset,
                          std::size_t bytes) -> slash::Result<std::vector<std::uint8_t>> {
            if (fail_group1.load() && offset == idx.pages[1].offset &&
                bytes == idx.pages[1].bytes) {
                return slash::make_error(slash::ErrorCode::PlatformFailure, "forced async failure");
            }
            return scene3d::cluster_pages_in_memory(file)(offset, bytes);
        };
        scene3d::ClusterStreamPool pool(
            {.pool_bytes = tight_pool, .max_page_loads = 4, .async_reads = false});
        const auto s = pool.add_surface(reader).value();
        std::vector<std::uint32_t> fb_load0{slash::render::kClusterFeedbackWanted | (10U << 2U), 0U,
                                            0U, slash::render::kClusterFeedbackUsed};
        pool.apply_feedback(s, fb_load0);
        REQUIRE(pool.update().ok());
        REQUIRE(pool.resident(s, 0));
        CHECK(pool.stats().evictions == 0U);

        fail_group1.store(true);
        pool.set_settings({.pool_bytes = tight_pool, .max_page_loads = 4, .async_reads = true});
        std::vector<std::uint32_t> fb_fail1{0U, slash::render::kClusterFeedbackWanted | (50U << 2U),
                                            0U, slash::render::kClusterFeedbackUsed};
        pool.apply_feedback(s, fb_fail1);
        REQUIRE(pool.update().ok());
        CHECK_FALSE(pool.wait_idle().ok());
        CHECK(pool.resident(s, 0));
        CHECK_FALSE(pool.resident(s, 1));
        CHECK(pool.stats().evictions == 0U);
        CHECK(pool.stats().in_flight_pages == 0U);
        CHECK(pool.stats().pending_pages == 1U);
    }

    {
        std::atomic<std::size_t> reads_started{0};
        std::mutex mu;
        std::condition_variable cv;
        bool low_done = false;
        auto ordered_reader = [file, &idx, &reads_started, &mu, &cv, &low_done](
                                  std::uint64_t offset,
                                  std::size_t bytes) -> slash::Result<std::vector<std::uint8_t>> {
            const bool is_low = offset == idx.pages[0].offset && bytes == idx.pages[0].bytes;
            const bool is_high = offset == idx.pages[1].offset && bytes == idx.pages[1].bytes;
            const bool is_mid = offset == idx.pages[2].offset && bytes == idx.pages[2].bytes;
            if (is_low || is_high || is_mid) {
                reads_started.fetch_add(1U);
            }
            if (is_high) {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait_for(lock, std::chrono::milliseconds(50), [&] { return low_done; });
            }
            auto res = scene3d::cluster_pages_in_memory(file)(offset, bytes);
            if (is_low) {
                const std::lock_guard<std::mutex> lock(mu);
                low_done = true;
                cv.notify_all();
            }
            return res;
        };
        scene3d::ClusterStreamPool pool(
            {.pool_bytes = tight_pool, .max_page_loads = 4, .async_reads = true});
        const auto s = pool.add_surface(ordered_reader).value();
        std::vector<std::uint32_t> fb{slash::render::kClusterFeedbackWanted | (10U << 2U),
                                      slash::render::kClusterFeedbackWanted | (100U << 2U),
                                      slash::render::kClusterFeedbackWanted | (5U << 2U),
                                      slash::render::kClusterFeedbackUsed};
        pool.apply_feedback(s, fb);
        REQUIRE(pool.update().ok());
        CHECK(pool.stats().in_flight_pages == 2U);
        REQUIRE(pool.wait_idle().ok());
        CHECK(reads_started.load() == 2U);
        CHECK(pool.resident(s, 1));
        CHECK_FALSE(pool.resident(s, 0));
        CHECK_FALSE(pool.resident(s, 2));
        CHECK(pool.stats().in_flight_pages == 0U);
        CHECK(pool.stats().pending_pages == 2U);
    }
}

TEST_CASE("ClusterStreamPool apply_feedback matches CPU select on SoftwareDevice") {
    const scene3d::ModelSurface sphere = big_ball();
    const scene3d::ClusterHierarchy hierarchy = scene3d::build_cluster_hierarchy(sphere);
    auto file = std::make_shared<const std::vector<std::uint8_t>>(
        scene3d::write_cluster_pages(hierarchy, sphere.vertices));

    scene3d::ClusterStreamPool cpu_pool(
        {.pool_bytes = 0, .max_page_loads = 8, .async_reads = false});
    scene3d::ClusterStreamPool fb_pool(
        {.pool_bytes = 0, .max_page_loads = 8, .async_reads = false});
    const auto cpu_s = cpu_pool.add_surface(scene3d::cluster_pages_in_memory(file)).value();
    const auto fb_s = fb_pool.add_surface(scene3d::cluster_pages_in_memory(file)).value();

    const scene3d::ClusterView view = view_from(15.0F);
    auto sw = slash::render::create_software_device();
    auto target = sw->create_texture({.width = 64,
                                      .height = 64,
                                      .filter = slash::render::Filter::Nearest,
                                      .render_target = true});
    REQUIRE(target.ok());

    slash::render::Scene3D scene;
    scene.camera = slash::render::look_at({0, 0, 15}, {0, 0, 0}, {0, 1, 0});
    scene.projection = slash::render::perspective(60.0F, 1.0F, 0.05F, 500.0F);
    slash::render::Material3D mat;
    const slash::render::Mat4 identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const slash::render::ClusterDrawView draw_view{
        .camera = {view.camera.x, view.camera.y, view.camera.z},
        .projection = view.projection,
        .height = view.height,
        .near = view.near,
        .threshold = view.threshold,
        .scale = view.scale,
        .enable_culling = false,
    };

    const scene3d::ClusterHierarchy& h = *fb_pool.hierarchy(fb_s);
    std::vector<slash::render::Vertex3D> init_verts;
    std::vector<std::uint32_t> init_indices;
    std::vector<slash::render::ClusterGroupDesc> groups;
    std::vector<slash::render::ClusterDesc> clusters;
    groups.reserve(h.groups.size());
    for (std::size_t g = 0; g < h.groups.size(); ++g) {
        const auto& grp = h.groups[g];
        groups.push_back(
            {.center = {grp.simplified.center.x, grp.simplified.center.y, grp.simplified.center.z},
             .radius = grp.simplified.radius,
             .error = grp.simplified.error,
             .resident = fb_pool.resident(fb_s, g)});
    }
    clusters.reserve(h.clusters.size());
    for (const auto& c : h.clusters) {
        const auto first = static_cast<std::uint32_t>(init_indices.size());
        const auto base = static_cast<std::uint32_t>(init_verts.size());
        if (fb_pool.resident(fb_s, static_cast<std::size_t>(c.group))) {
            init_verts.insert(init_verts.end(), c.vertices.begin(), c.vertices.end());
            for (const std::uint32_t idx : c.indices) {
                init_indices.push_back(base + idx);
            }
        }
        clusters.push_back({.first_index = first,
                            .index_count = static_cast<std::uint32_t>(init_indices.size() - first),
                            .center = {c.bounds.center.x, c.bounds.center.y, c.bounds.center.z},
                            .radius = c.bounds.radius,
                            .cone_apex = {c.cone.apex.x, c.cone.apex.y, c.cone.apex.z},
                            .cone_axis = {c.cone.axis.x, c.cone.axis.y, c.cone.axis.z},
                            .cone_cutoff = c.cone.cutoff,
                            .refined = c.refined,
                            .group = c.group});
    }
    auto cm = sw->create_cluster_mesh(
        {.vertices = init_verts, .indices = init_indices, .groups = groups, .clusters = clusters});
    REQUIRE(cm.ok());

    for (int step = 0; step < 3; ++step) {
        (void)cpu_pool.select(cpu_s, view);
        REQUIRE(cpu_pool.update().ok());

        REQUIRE(sw->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(sw->draw_cluster_mesh(cm.value(), identity, mat, draw_view, 1,
                                      slash::render::ShadowCasting::Off)
                    .ok());
        REQUIRE(sw->end_frame().ok());
        auto fb = sw->read_cluster_feedback(cm.value());
        REQUIRE(fb.ok());
        fb_pool.apply_feedback(fb_s, fb.value());
        REQUIRE(fb_pool.update().ok());

        std::vector<slash::render::Vertex3D> verts;
        std::vector<std::uint32_t> indices;
        std::vector<slash::render::ClusterIndexRange> ranges;
        std::vector<std::uint8_t> res(h.groups.size(), 0U);
        for (std::size_t g = 0; g < h.groups.size(); ++g) {
            res[g] = fb_pool.resident(fb_s, g) ? 1U : 0U;
        }
        ranges.reserve(h.clusters.size());
        for (const auto& c : h.clusters) {
            const auto first = static_cast<std::uint32_t>(indices.size());
            if (fb_pool.resident(fb_s, static_cast<std::size_t>(c.group))) {
                const auto base = static_cast<std::uint32_t>(verts.size());
                verts.insert(verts.end(), c.vertices.begin(), c.vertices.end());
                for (const std::uint32_t idx : c.indices) {
                    indices.push_back(base + idx);
                }
            }
            ranges.push_back({.first_index = first,
                              .index_count = static_cast<std::uint32_t>(indices.size() - first)});
        }
        REQUIRE(sw->update_cluster_mesh_pages(cm.value(), {.vertices = verts,
                                                           .indices = indices,
                                                           .cluster_ranges = ranges,
                                                           .group_resident = res})
                    .ok());
    }

    CHECK(fb_pool.stats().resident_pages > 0U);
    CHECK(fb_pool.stats().resident_pages == cpu_pool.stats().resident_pages);
    for (std::size_t g = 0; g < hierarchy.groups.size(); ++g) {
        CHECK(fb_pool.resident(fb_s, g) == cpu_pool.resident(cpu_s, g));
    }

    sw->destroy_cluster_mesh(cm.value());
    sw->destroy_texture(target.value());
}

TEST_CASE("global ClusterStreamPool budgets multiple virtualized surfaces and uses GPU feedback") {
    namespace render = slash::render;
    const scene3d::ModelSurface ground_a = bumpy_ground();
    const scene3d::ModelSurface ground_b = bumpy_ground();
    std::map<std::string, std::string, std::less<>> files{
        {"a.gltf", surface_gltf(ground_a)},
        {"b.gltf", surface_gltf(ground_b)},
    };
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

    const auto non_bg_pixels = [](const render::Image& img) {
        if (img.pixels.size() < 4U) {
            return std::size_t{0};
        }
        const std::array<std::uint8_t, 4> bg{img.pixels[0], img.pixels[1], img.pixels[2],
                                             img.pixels[3]};
        std::size_t count = 0;
        for (std::size_t i = 0; i < img.pixels.size(); i += 4U) {
            for (std::size_t c = 0; c < 4U; ++c) {
                if (std::abs(int{img.pixels[i + c]} - int{bg[c]}) > 4) {
                    ++count;
                    break;
                }
            }
        }
        return count;
    };

    const auto run_world = [&](render::RenderDevice& raw_device, bool async_reads,
                               bool sync_override, int frames, bool wait_for_stable,
                               PagingProbeDevice* out_probe,
                               std::size_t* out_pages = nullptr) -> render::Image {
        auto components = std::make_shared<slash::world::ComponentRegistry>();
        slash::world::register_builtin_components(*components);
        slash::world::World world(*components);
        slash::canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {160.0F, 120.0F};
        slash::ui::set_settings(world, ui);

        const entt::entity camera = world.create("camera").value();
        world.ecs().emplace<slash::world::Transform3D>(camera);
        world.ecs().emplace<slash::world::Camera3D>(camera);
        const entt::entity sun = world.create("sun").value();
        world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
        world.ecs().emplace<slash::world::SunLight3D>(sun).light_energy = 2.0F;

        const entt::entity model_a = world.create("a").value();
        world.ecs().emplace<slash::world::Transform3D>(model_a).position = {-8.0F, -3.0F, -25.0F};
        auto& inst_a = world.ecs().emplace<slash::world::Model3D>(model_a);
        inst_a.mesh = "a.gltf";
        inst_a.virtualized = true;

        const entt::entity model_b = world.create("b").value();
        world.ecs().emplace<slash::world::Transform3D>(model_b).position = {8.0F, -3.0F, -25.0F};
        auto& inst_b = world.ecs().emplace<slash::world::Model3D>(model_b);
        inst_b.mesh = "b.gltf";
        inst_b.virtualized = true;

        slash::canvas::Settings s = slash::canvas::settings(world);
        s.cluster_streaming = {
            .pool_bytes = 2U * 1024U * 1024U,
            .max_page_loads = 2U,
            .async_reads = async_reads,
        };
        slash::canvas::set_settings(world, s);

        PagingProbeDevice local_probe(raw_device);
        PagingProbeDevice& probe = out_probe != nullptr ? *out_probe : local_probe;
        auto target =
            probe.create_texture({.width = 160, .height = 120, .render_target = true}, {});
        REQUIRE(target.ok());

        render::Image last;
        {
            slash::canvas::CanvasRenderer renderer(probe, assets);
            std::size_t prev_pages = 0;
            int stable_frames = 0;
            const int max_frames = wait_for_stable ? std::max(frames, 80) : frames;
            for (int f = 0; f < max_frames; ++f) {
                slash::canvas::FrameContents contents;
                slash::canvas::CanvasOptions opts;
                opts.target = target.value();
                opts.width = 160.0F;
                opts.height = 120.0F;
                opts.pixel_width = 160;
                opts.pixel_height = 120;
                opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
                opts.contents = &contents;
                opts.sync_cluster_streaming = sync_override;
                REQUIRE(renderer.draw(world, opts).ok());
                CHECK(contents.problems.empty());
                const std::size_t pages = renderer.cluster_pages();
                if (f > 0 && pages > prev_pages && !async_reads) {
                    CHECK(pages - prev_pages <= 2U);
                }
                if (wait_for_stable && f + 1 >= frames) {
                    if (pages == prev_pages && renderer.cluster_pages_pending() == 0U) {
                        if (++stable_frames >= 4) {
                            prev_pages = pages;
                            break;
                        }
                    } else if (pages == prev_pages) {
                        if (++stable_frames >= 12) {
                            prev_pages = pages;
                            break;
                        }
                    } else {
                        stable_frames = 0;
                    }
                }
                prev_pages = pages;
                auto img = probe.read_texture(target.value());
                REQUIRE(img.ok());
                last = std::move(img).value();
            }
            if (out_pages != nullptr) {
                *out_pages = prev_pages;
            }
        }
        CHECK(probe.live_cluster_meshes.empty());
        probe.destroy_texture(target.value());
        return last;
    };

    auto sw = render::create_software_device();
    const render::Image sw_img_1 = run_world(*sw, true, true, 10, false, nullptr);
    const render::Image sw_img_2 = run_world(*sw, true, true, 10, false, nullptr);
    CHECK(sw_img_1.pixels == sw_img_2.pixels);
    CHECK(non_bg_pixels(sw_img_1) > 0U);

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        PagingProbeDevice sync_probe(*device);
        std::size_t sync_pages = 0;
        const render::Image sync_img =
            run_world(*device, false, true, 12, false, &sync_probe, &sync_pages);
        if (device->gpu_cluster_culling()) {
            CHECK(sync_probe.cluster_meshes_made == 2U);
            CHECK(sync_probe.cluster_mesh_page_updates > 0U);
            CHECK(sync_probe.max_cluster_vertices < ground_a.vertices.size());
            CHECK(sync_probe.cluster_mesh_draws > 0U);
            CHECK(sync_probe.cluster_feedback_reads > 0U);
            CHECK(sync_probe.cluster_meshes_destroyed == sync_probe.cluster_meshes_made);
            CHECK(sync_probe.live_meshes.empty());
            CHECK(non_bg_pixels(sync_img) > 0U);

            std::size_t async_pages = 0;
            const render::Image async_img =
                run_world(*device, true, false, 20, true, nullptr, &async_pages);
            CHECK(non_bg_pixels(async_img) > 0U);
            CHECK(async_pages > 0U);
            const auto diff_share = [](const render::Image& a, const render::Image& b, int tol) {
                REQUIRE(a.pixels.size() == b.pixels.size());
                std::size_t diff = 0;
                for (std::size_t i = 0; i < a.pixels.size(); i += 4U) {
                    for (std::size_t c = 0; c < 4U; ++c) {
                        if (std::abs(int{a.pixels[i + c]} - int{b.pixels[i + c]}) > tol) {
                            ++diff;
                            break;
                        }
                    }
                }
                return static_cast<double>(diff) / static_cast<double>(a.pixels.size() / 4U);
            };
            CHECK(diff_share(sync_img, async_img, 4) < 0.01);
            CHECK(diff_share(sync_img, sw_img_1, 4) < 0.02);

            auto components = std::make_shared<slash::world::ComponentRegistry>();
            slash::world::register_builtin_components(*components);
            slash::world::World world(*components);
            slash::canvas::install(world, assets);
            slash::ui::Settings ui;
            ui.viewport = {160.0F, 120.0F};
            slash::ui::set_settings(world, ui);

            const entt::entity camera = world.create("camera").value();
            world.ecs().emplace<slash::world::Transform3D>(camera);
            world.ecs().emplace<slash::world::Camera3D>(camera);
            const entt::entity sun = world.create("sun").value();
            world.ecs().emplace<slash::world::Transform3D>(sun).rotation = {-0.6F, 0.3F, 0.0F};
            world.ecs().emplace<slash::world::SunLight3D>(sun).light_energy = 2.0F;
            const entt::entity model_a = world.create("a").value();
            world.ecs().emplace<slash::world::Transform3D>(model_a).position = {0.0F, -3.0F,
                                                                                -25.0F};
            auto& inst_a = world.ecs().emplace<slash::world::Model3D>(model_a);
            inst_a.mesh = "a.gltf";
            inst_a.virtualized = true;

            slash::canvas::Settings s = slash::canvas::settings(world);
            s.cluster_streaming = {
                .pool_bytes = 2U * 1024U * 1024U,
                .max_page_loads = 2U,
                .async_reads = false,
            };
            slash::canvas::set_settings(world, s);

            PagingProbeDevice err_probe(*device);
            auto target =
                err_probe.create_texture({.width = 160, .height = 120, .render_target = true}, {});
            REQUIRE(target.ok());
            {
                slash::canvas::CanvasRenderer renderer(err_probe, assets);
                const auto draw_once = [&]() {
                    slash::canvas::FrameContents contents;
                    slash::canvas::CanvasOptions opts;
                    opts.target = target.value();
                    opts.width = 160.0F;
                    opts.height = 120.0F;
                    opts.pixel_width = 160;
                    opts.pixel_height = 120;
                    opts.clear = {0.05F, 0.06F, 0.08F, 1.0F};
                    opts.contents = &contents;
                    opts.sync_cluster_streaming = true;
                    REQUIRE(renderer.draw(world, opts).ok());
                    CHECK(contents.problems.empty());
                    auto img = err_probe.read_texture(target.value());
                    REQUIRE(img.ok());
                    return std::move(img).value();
                };
                CHECK(non_bg_pixels(draw_once()) > 0U);
                err_probe.fail_page_updates = true;
                for (int f = 0; f < 4; ++f) {
                    CHECK(non_bg_pixels(draw_once()) > 0U);
                }
                CHECK(err_probe.cluster_mesh_page_updates == 0U);
                err_probe.fail_page_updates = false;
                for (int f = 0; f < 4; ++f) {
                    CHECK(non_bg_pixels(draw_once()) > 0U);
                }
                CHECK(err_probe.cluster_mesh_page_updates > 0U);
            }
            CHECK(err_probe.live_cluster_meshes.empty());
            err_probe.destroy_texture(target.value());
        }
    }
}
