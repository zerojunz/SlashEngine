
#include "../engine/render/src/cluster_cull.hpp"
#include "devices.hpp"

#include "slash/core/bits.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace render = slash::render;

namespace {

render::Mat4 translation_mat(float x, float y, float z) {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
}

std::size_t lit_pixels(const render::Image& img) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < img.pixels.size(); i += 4U) {
        if (img.pixels[i] > 4U || img.pixels[i + 1U] > 4U || img.pixels[i + 2U] > 4U) {
            ++count;
        }
    }
    return count;
}

std::size_t differing_pixels(const render::Image& a, const render::Image& b, int tol = 2) {
    REQUIRE(a.pixels.size() == b.pixels.size());
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.pixels.size(); i += 4U) {
        for (std::size_t c = 0; c < 4U; ++c) {
            if (std::abs(int{a.pixels[i + c]} - int{b.pixels[i + c]}) > tol) {
                ++count;
                break;
            }
        }
    }
    return count;
}

struct SingleTriMesh {
    std::vector<render::Vertex3D> vertices{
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
    std::vector<std::uint32_t> indices{0, 1, 2};
    std::vector<render::ClusterGroupDesc> groups{
        {.center = {0.0F, 0.0F, 0.0F}, .radius = 1.5F, .error = std::numeric_limits<float>::max()}};
    std::vector<render::ClusterDesc> clusters{{.first_index = 0,
                                               .index_count = 3,
                                               .center = {0.0F, 0.0F, 0.0F},
                                               .radius = 1.5F,
                                               .cone_apex = {0.0F, 0.0F, 0.0F},
                                               .cone_axis = {0.0F, 0.0F, -1.0F},
                                               .cone_cutoff = 1.0F,
                                               .refined = -1,
                                               .group = 0}};

    [[nodiscard]] render::ClusterMeshDesc desc() const {
        return {.vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
    }
};

struct CubeMesh {
    std::vector<render::Vertex3D> vertices{
        {.position = {-1, -1, 1}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {1, -1, 1}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {1, 1, 1}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {-1, 1, 1}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {-1, -1, -1}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {1, -1, -1}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {1, 1, -1}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {-1, 1, -1}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
    };
    std::vector<std::uint32_t> indices{
        0, 1, 2, 0, 2, 3, 5, 4, 7, 5, 7, 6, 4, 0, 3, 4, 3, 7,
        1, 5, 6, 1, 6, 2, 3, 2, 6, 3, 6, 7, 4, 5, 1, 4, 1, 0,
    };
    std::vector<render::ClusterGroupDesc> groups{
        {.center = {0.0F, 0.0F, 0.0F}, .radius = 2.0F, .error = std::numeric_limits<float>::max()}};
    std::vector<render::ClusterDesc> clusters{{.first_index = 0,
                                               .index_count = 36,
                                               .center = {0.0F, 0.0F, 0.0F},
                                               .radius = 2.0F,
                                               .cone_apex = {0.0F, 0.0F, 0.0F},
                                               .cone_axis = {0.0F, 0.0F, -1.0F},
                                               .cone_cutoff = 1.0F,
                                               .refined = -1,
                                               .group = 0}};

    [[nodiscard]] render::ClusterMeshDesc desc() const {
        return {.vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
    }
};

}

TEST_CASE("cluster cull validator enforces dispatch workgroup and byte limits") {
    SingleTriMesh tri;
    CHECK(render::detail::kMaxClusterCullWorkgroups == 65535U);
    CHECK(render::detail::kMaxClusterCullGroups == 65535U * 64U);
    CHECK(render::detail::kMaxClusterCullClusters == 65535U * 64U);

    REQUIRE(render::detail::validate_cluster_mesh_desc(tri.desc()).ok());

    std::vector<render::ClusterGroupDesc> oversized_groups(
        static_cast<std::size_t>(render::detail::kMaxClusterCullGroups) + 1U,
        render::ClusterGroupDesc{.center = {0, 0, 0}, .radius = 1.0F, .error = 1.0F});
    const render::ClusterMeshDesc bad_desc{.vertices = tri.vertices,
                                           .indices = tri.indices,
                                           .groups = oversized_groups,
                                           .clusters = tri.clusters};
    CHECK_FALSE(render::detail::validate_cluster_mesh_desc(bad_desc).ok());
}

TEST_CASE("cluster cull handles subnormal group errors consistently across devices") {
    const std::array<std::uint32_t, 4> bits{0x00000000U, 0x00000001U, 0x007FFFFFU, 0x00800000U};
    const std::array<bool, 4> expect_lit{false, false, false, true};

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    scene.ambient = {1.0F, 1.0F, 1.0F};
    render::Material3D mat;
    mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
    mat.cull = render::CullMode::Disabled;

    render::ClusterDrawView view;
    view.camera = {0.0F, 0.0F, 3.0F};
    view.projection = scene.projection[5];
    view.height = 64.0F;
    view.near = 0.05F;
    view.threshold = 0.0F;
    view.scale = 1.0F;
    view.enable_culling = false;

    bool saw_software = false;
    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
        for (std::size_t i = 0; i < bits.size(); ++i) {
            CAPTURE(bits.at(i));
            SingleTriMesh tri;
            tri.groups[0].error = slash::bit_cast<float>(bits.at(i));
            auto cm = device->create_cluster_mesh(tri.desc());
            REQUIRE(cm.ok());
            auto target = device->create_texture({.width = 64,
                                                  .height = 64,
                                                  .filter = render::Filter::Nearest,
                                                  .render_target = true});
            REQUIRE(target.ok());
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device
                        ->draw_cluster_mesh(cm.value(), translation_mat(0.0F, 0.0F, 0.0F), mat,
                                            view, 1, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            if (expect_lit.at(i)) {
                CHECK(lit_pixels(img.value()) > 100U);
            } else {
                CHECK(lit_pixels(img.value()) == 0U);
            }
            device->destroy_texture(target.value());
            device->destroy_cluster_mesh(cm.value());
        }
    }
    CHECK(saw_software);
}

TEST_CASE("direct cluster mesh draws reject SDFGI and path tracing cleanly on GPU backends") {
    SingleTriMesh tri;
    render::Material3D mat;
    mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
    mat.cull = render::CullMode::Disabled;

    render::ClusterDrawView view;
    view.camera = {0.0F, 0.0F, 3.0F};
    view.height = 64.0F;
    view.near = 0.05F;
    view.scale = 1.0F;
    view.enable_culling = false;

    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (!device->gpu_cluster_culling()) {
            continue;
        }
        auto cm = device->create_cluster_mesh(tri.desc());
        REQUIRE(cm.ok());
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());

        render::Scene3D sdfgi_scene;
        sdfgi_scene.method = render::RenderMethod::ForwardPlus;
        sdfgi_scene.camera =
            render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        sdfgi_scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
        sdfgi_scene.sdfgi.enabled = true;
        sdfgi_scene.sdfgi.cascades = 2;
        sdfgi_scene.sdfgi.cascade_size = 64;
        sdfgi_scene.sdfgi.frames_to_converge = 4;
        view.projection = sdfgi_scene.projection[5];
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = sdfgi_scene})
                    .ok());
        CHECK_FALSE(device
                        ->draw_cluster_mesh(cm.value(), translation_mat(0.0F, 0.0F, 0.0F), mat,
                                            view, 1, render::ShadowCasting::On)
                        .ok());
        REQUIRE(device->end_frame().ok());

        render::Scene3D path_scene = sdfgi_scene;
        path_scene.sdfgi.enabled = false;
        path_scene.path_trace = render::PathTrace3D{.samples = 1, .bounces = 1};
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {}, .scene = path_scene}).ok());
        CHECK_FALSE(device
                        ->draw_cluster_mesh(cm.value(), translation_mat(0.0F, 0.0F, 0.0F), mat,
                                            view, 1, render::ShadowCasting::On)
                        .ok());
        REQUIRE(device->end_frame().ok());

        device->destroy_texture(target.value());
        device->destroy_cluster_mesh(cm.value());
    }
}

TEST_CASE("direct cluster draws cover multi-job, shadow cut_args, and in-frame destroy") {
    CubeMesh cube;
    const std::vector<render::Vertex3D> floor_v{
        {.position = {-6.0F, -1.0F, -6.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {6.0F, -1.0F, -6.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {-6.0F, -1.0F, 6.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {6.0F, -1.0F, 6.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> floor_i{0, 1, 2, 1, 3, 2};

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 6.0F, 6.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    scene.ambient = {0.2F, 0.2F, 0.2F};
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.direction = {-0.3F, -1.0F, -0.2F};
    sun.energy = 2.5F;
    sun.shadow = true;
    scene.lights.push_back(sun);

    render::Material3D floor_mat;
    floor_mat.albedo = {0.8F, 0.8F, 0.8F, 1.0F};
    floor_mat.cull = render::CullMode::Back;
    render::Material3D cube_mat;
    cube_mat.albedo = {0.9F, 0.3F, 0.2F, 1.0F};
    cube_mat.cull = render::CullMode::Back;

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

    render::ClusterDrawView keep_all = cull_all;
    keep_all.enable_culling = false;
    keep_all.plane_count = 0;

    bool saw_software = false;
    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
        auto floor_m = device->create_mesh(floor_v, floor_i);
        auto cube_cm = device->create_cluster_mesh(cube.desc());
        REQUIRE(floor_m.ok());
        REQUIRE(cube_cm.ok());

        const auto render_mode = [&](render::ShadowCasting mode,
                                     const render::ClusterDrawView& dv) {
            auto target = device->create_texture({.width = 64,
                                                  .height = 64,
                                                  .filter = render::Filter::Nearest,
                                                  .render_target = true});
            REQUIRE(target.ok());
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device
                        ->draw_mesh(floor_m.value(), translation_mat(0.0F, 0.0F, 0.0F), floor_mat,
                                    1, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device
                        ->draw_cluster_mesh(cube_cm.value(), translation_mat(0.0F, 0.5F, 0.0F),
                                            cube_mat, dv, 1, mode)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            device->destroy_texture(target.value());
            return std::move(img).value();
        };

        const render::Image on_img = render_mode(render::ShadowCasting::On, cull_all);
        const render::Image only_img = render_mode(render::ShadowCasting::ShadowsOnly, cull_all);
        const render::Image off_img = render_mode(render::ShadowCasting::Off, cull_all);
        CHECK(lit_pixels(off_img) > 100U);
        CHECK(on_img.pixels == only_img.pixels);
        CHECK(differing_pixels(on_img, off_img) > 10U);

        const render::Image dbl_culled = render_mode(render::ShadowCasting::DoubleSided, cull_all);
        const render::Image dbl_kept = render_mode(render::ShadowCasting::DoubleSided, keep_all);
        CHECK(dbl_culled.pixels == dbl_kept.pixels);

        auto target_multi = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target_multi.ok());
        REQUIRE(device->begin_frame({.target = target_multi.value(), .clear = {}, .scene = scene})
                    .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(cube_cm.value(), translation_mat(-2.0F, 0.0F, 1.0F),
                                        cube_mat, keep_all, 1, render::ShadowCasting::Off)
                    .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(cube_cm.value(), translation_mat(2.0F, 0.0F, -2.5F),
                                        cube_mat, keep_all, 1, render::ShadowCasting::Off)
                    .ok());
        device->destroy_cluster_mesh(cube_cm.value());
        REQUIRE(device->end_frame().ok());
        auto multi_img = device->read_texture(target_multi.value());
        REQUIRE(multi_img.ok());
        CHECK(lit_pixels(multi_img.value()) > 100U);
        device->destroy_texture(target_multi.value());

        device->destroy_mesh(floor_m.value());
    }
    CHECK(saw_software);
}

TEST_CASE("local-slice CPU twin matches global-base output across multiple jobs") {
    SingleTriMesh tri;
    const std::vector<std::uint32_t> groups = render::detail::pack_cluster_groups(tri.groups);
    const std::vector<std::uint32_t> clusters = render::detail::pack_cluster_descs(tri.clusters);
    render::ClusterDrawView view;
    view.camera = {0.0F, 0.0F, 3.0F};
    view.projection = 1.732F;
    view.height = 64.0F;
    view.near = 0.05F;
    view.threshold = 0.0F;
    view.scale = 1.0F;
    view.enable_culling = false;

    const std::uint32_t scratch_stride = render::detail::cluster_scratch_words(1U, 1U);
    const render::detail::ClusterCullUniforms local_u =
        render::detail::make_cluster_cull_uniforms(1U, 1U, 3U, 0U, 3U, 0U, true, 2.0, view);
    const render::detail::ClusterCullUniforms global_u = render::detail::make_cluster_cull_uniforms(
        1U, 1U, 3U, 6U, 9U, scratch_stride * 2U, true, 2.0, view);

    const render::detail::ClusterCullOutput local_out =
        render::detail::cull_clusters(groups, clusters, tri.indices, local_u);
    const render::detail::ClusterCullOutput global_out =
        render::detail::cull_clusters(groups, clusters, tri.indices, global_u);

    CHECK(local_out.scratch.size() == scratch_stride);
    CHECK(global_out.scratch.size() == scratch_stride * 3U);
    CHECK(local_out.cut_args[0] == global_out.cut_args[0]);
    CHECK(local_out.vis_args[0] == global_out.vis_args[0]);
    CHECK(local_out.clusters_drawn == global_out.clusters_drawn);
    CHECK(local_out.clusters_culled == global_out.clusters_culled);
}
