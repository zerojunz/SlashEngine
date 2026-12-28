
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
            REQUIRE_MESSAGE(img.ok(), (img.ok() ? std::string() : img.error().message));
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
            CAPTURE(static_cast<int>(mode));
            CAPTURE(dv.enable_culling);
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
            REQUIRE_MESSAGE(img.ok(), (img.ok() ? std::string() : img.error().message));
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
    CHECK(local_out.group_feedback.size() == 1U);
    CHECK(local_out.scratch[render::detail::cluster_group_feedback_at(0U, 1U)] ==
          local_out.group_feedback[0]);
    CHECK(global_out.scratch[render::detail::cluster_group_feedback_at(scratch_stride * 2U, 1U)] ==
          local_out.group_feedback[0]);
}

TEST_CASE("cluster feedback priority, closure, merge, and paged updates on software and null") {
    CHECK(render::merge_cluster_feedback(render::kClusterFeedbackUsed, 0U) ==
          render::kClusterFeedbackUsed);
    const std::uint32_t fb_lo =
        render::kClusterFeedbackWanted | (100U << render::kClusterFeedbackPriorityShift);
    const std::uint32_t fb_hi =
        render::kClusterFeedbackWanted | (500U << render::kClusterFeedbackPriorityShift);
    const std::uint32_t merged_ab =
        render::merge_cluster_feedback(render::kClusterFeedbackUsed | fb_lo, fb_hi);
    const std::uint32_t merged_ba =
        render::merge_cluster_feedback(fb_hi, render::kClusterFeedbackUsed | fb_lo);
    CHECK(merged_ab == merged_ba);
    CHECK((merged_ab & render::kClusterFeedbackUsed) != 0U);
    CHECK((merged_ab & render::kClusterFeedbackWanted) != 0U);
    CHECK((merged_ab >> render::kClusterFeedbackPriorityShift) == 500U);

    SingleTriMesh tri;
    const render::ClusterFixedParams fp = render::make_cluster_fixed_params(
        {0.0F, 0.0F, 5.0F}, 1.732F, 720.0F, 0.05F, 1.0F, 1.0F, 20.0);
    const std::uint32_t fb_near =
        render::cluster_group_feedback({0.0F, 0.0F, 0.0F}, 1.0F, 0.02F, false, {0, 0, 5}, fp);
    const std::uint32_t fb_far =
        render::cluster_group_feedback({0.0F, 0.0F, 0.0F}, 1.0F, 0.02F, false, {0, 0, 10}, fp);
    CHECK((fb_near & render::kClusterFeedbackWanted) != 0U);
    CHECK((fb_far & render::kClusterFeedbackWanted) != 0U);
    CHECK((fb_near >> render::kClusterFeedbackPriorityShift) >
          (fb_far >> render::kClusterFeedbackPriorityShift));
    const std::uint32_t fb_huge =
        render::cluster_group_feedback({0.0F, 0.0F, 0.0F}, 1.0F, 2.0F, false, {0, 0, 5}, fp);
    CHECK((fb_huge >> render::kClusterFeedbackPriorityShift) ==
          render::kClusterFeedbackMaxPriority - 1U);
    const std::uint32_t fb_root_res = render::cluster_group_feedback(
        {0.0F, 0.0F, 0.0F}, 1.0F, std::numeric_limits<float>::max(), true, {0, 0, 5}, fp);
    CHECK(fb_root_res == render::kClusterFeedbackUsed);

    std::vector<render::Vertex3D> both_verts = tri.vertices;
    both_verts.insert(both_verts.end(), tri.vertices.begin(), tri.vertices.end());
    both_verts[3].rgba = {0, 255, 0, 255};
    both_verts[4].rgba = {0, 255, 0, 255};
    both_verts[5].rgba = {0, 255, 0, 255};
    const std::vector<std::uint32_t> root_indices{0, 1, 2};
    const std::vector<std::uint32_t> both_indices{0, 1, 2, 3, 4, 5};
    std::vector<render::ClusterGroupDesc> groups{
        {.center = {0, 0, 0},
         .radius = 1.5F,
         .error = std::numeric_limits<float>::max(),
         .resident = true},
        {.center = {0, 0, 0}, .radius = 1.5F, .error = 2.0F, .resident = false},
    };
    std::vector<render::ClusterDesc> clusters{
        {.first_index = 0,
         .index_count = 3,
         .center = {0, 0, 0},
         .radius = 1.5F,
         .cone_apex = {0, 0, 0},
         .cone_axis = {0, 0, -1},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = 0,
         .index_count = 0,
         .center = {0, 0, 0},
         .radius = 1.5F,
         .cone_apex = {0, 0, 0},
         .cone_axis = {0, 0, -1},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 1},
    };
    const render::ClusterMeshDesc initial_desc{
        .vertices = tri.vertices,
        .indices = root_indices,
        .groups = groups,
        .clusters = clusters,
    };

    const render::detail::ClusterCullUniforms u =
        render::detail::make_cluster_cull_uniforms(2U, 2U, 3U, 0U, 0U, 0U, false, 4.0,
                                                   {.camera = {0, 0, 3},
                                                    .projection = 1.732F,
                                                    .height = 64.0F,
                                                    .near = 0.05F,
                                                    .threshold = 0.5F,
                                                    .scale = 1.0F,
                                                    .enable_culling = false});
    const render::detail::ClusterCullOutput cull0 = render::detail::cull_clusters(
        render::detail::pack_cluster_groups(groups), render::detail::pack_cluster_descs(clusters),
        root_indices, u);
    CHECK(cull0.clusters_drawn == 1U);
    CHECK(cull0.vis_args[0] == 3U);
    CHECK(cull0.group_feedback[0] == render::kClusterFeedbackUsed);
    CHECK((cull0.group_feedback[1] & render::kClusterFeedbackWanted) != 0U);
    CHECK((cull0.group_feedback[1] >> render::kClusterFeedbackPriorityShift) > 0U);

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    scene.ambient = {1.0F, 1.0F, 1.0F};
    render::Material3D mat;
    mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
    mat.vertex_color_use_as_albedo = true;
    mat.cull = render::CullMode::Disabled;

    render::ClusterDrawView view_near{
        .camera = {0, 0, 3},
        .projection = scene.projection[5],
        .height = 64.0F,
        .near = 0.05F,
        .threshold = 0.5F,
        .scale = 1.0F,
        .enable_culling = false,
    };
    render::ClusterDrawView view_far = view_near;
    view_far.camera = {0, 0, 12};

    auto sw = render::create_software_device();
    auto nd = render::create_null_device();
    std::vector<std::uint32_t> sw_fb_initial;
    std::vector<std::uint32_t> nd_fb_initial;

    for (render::RenderDevice* dev : {sw.get(), nd.get()}) {
        CAPTURE(render::backend_name(dev->backend()));
        auto bad_desc = initial_desc;
        std::vector<render::ClusterDesc> bad_clusters = clusters;
        bad_clusters[1].index_count = 3;
        bad_desc.clusters = bad_clusters;
        CHECK_FALSE(dev->create_cluster_mesh(bad_desc).ok());

        auto cm = dev->create_cluster_mesh(initial_desc);
        REQUIRE(cm.ok());
        auto target = dev->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());

        REQUIRE(dev->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        const std::array<render::ClusterIndexRange, 2> bad_ranges{{{0, 3}, {3, 3}}};
        const std::array<std::uint8_t, 2> bad_res{1, 0};
        CHECK_FALSE(dev->update_cluster_mesh_pages(cm.value(), {.vertices = both_verts,
                                                                .indices = both_indices,
                                                                .cluster_ranges = bad_ranges,
                                                                .group_resident = bad_res})
                        .ok());
        REQUIRE(dev->draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_far, 1,
                                       render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev->draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_near, 1,
                                       render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev->end_frame().ok());

        auto fb = dev->read_cluster_feedback(cm.value());
        REQUIRE(fb.ok());
        REQUIRE(fb.value().size() == 2U);
        CHECK(fb.value()[0] == render::kClusterFeedbackUsed);
        CHECK((fb.value()[1] & render::kClusterFeedbackWanted) != 0U);
        if (dev == sw.get()) {
            sw_fb_initial = fb.value();
        } else {
            nd_fb_initial = fb.value();
        }

        const std::array<std::uint8_t, 1> bad_res_size{1};
        CHECK_FALSE(dev->update_cluster_mesh_pages(cm.value(), {.vertices = both_verts,
                                                                .indices = both_indices,
                                                                .cluster_ranges = bad_ranges,
                                                                .group_resident = bad_res_size})
                        .ok());
        CHECK_FALSE(dev->update_cluster_mesh_pages(cm.value(), {.vertices = both_verts,
                                                                .indices = both_indices,
                                                                .cluster_ranges = bad_ranges,
                                                                .group_resident = bad_res})
                        .ok());
        CHECK_FALSE(dev->update_cluster_mesh_pages(static_cast<render::ClusterMeshId>(9999U),
                                                   {.vertices = both_verts,
                                                    .indices = both_indices,
                                                    .cluster_ranges = bad_ranges,
                                                    .group_resident = bad_res})
                        .ok());

        const std::array<render::ClusterIndexRange, 2> good_ranges{{{0, 3}, {3, 3}}};
        const std::array<std::uint8_t, 2> both_res{1, 1};
        REQUIRE(dev->update_cluster_mesh_pages(cm.value(), {.vertices = both_verts,
                                                            .indices = both_indices,
                                                            .cluster_ranges = good_ranges,
                                                            .group_resident = both_res})
                    .ok());

        REQUIRE(dev->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(dev->draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_near, 1,
                                       render::ShadowCasting::Off)
                    .ok());
        CHECK_FALSE(dev->read_cluster_feedback(cm.value()).ok());
        REQUIRE(dev->end_frame().ok());

        auto fb2 = dev->read_cluster_feedback(cm.value());
        REQUIRE(fb2.ok());
        CHECK(fb2.value()[0] == render::kClusterFeedbackUsed);
        CHECK(fb2.value()[1] == render::kClusterFeedbackUsed);

        const std::array<render::ClusterIndexRange, 2> root_only_ranges{{{0, 3}, {0, 0}}};
        const std::array<std::uint8_t, 2> root_only_res{1, 0};
        REQUIRE(dev->update_cluster_mesh_pages(cm.value(), {.vertices = tri.vertices,
                                                            .indices = root_indices,
                                                            .cluster_ranges = root_only_ranges,
                                                            .group_resident = root_only_res})
                    .ok());
        auto fb_cleared = dev->read_cluster_feedback(cm.value());
        REQUIRE(fb_cleared.ok());
        REQUIRE(fb_cleared.value().size() == 2U);
        CHECK(fb_cleared.value()[0] == 0U);
        CHECK(fb_cleared.value()[1] == 0U);

        if (dev == sw.get()) {
            auto img = dev->read_texture(target.value());
            REQUIRE(img.ok());
            CHECK(lit_pixels(img.value()) > 100U);
        }

        dev->destroy_texture(target.value());
        dev->destroy_cluster_mesh(cm.value());
        CHECK_FALSE(dev->read_cluster_feedback(cm.value()).ok());
    }
    CHECK(sw_fb_initial == nd_fb_initial);
}

TEST_CASE("empty paged cluster meshes reject non-finite vertices and draw cleanly on GPU") {
    const std::vector<render::ClusterGroupDesc> empty_groups{{
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 1.0F,
        .error = std::numeric_limits<float>::max(),
        .resident = false,
    }};
    const std::vector<render::ClusterDesc> empty_clusters{{
        .first_index = 0,
        .index_count = 0,
        .center = {0.0F, 0.0F, 0.0F},
        .radius = 1.0F,
        .cone_apex = {0.0F, 0.0F, 0.0F},
        .cone_axis = {0.0F, 0.0F, -1.0F},
        .cone_cutoff = 1.0F,
        .refined = -1,
        .group = 0,
    }};
    const std::array<render::Vertex3D, 1> nan_verts{{
        {.position = {std::numeric_limits<float>::quiet_NaN(), 0.0F, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F}},
    }};
    const render::ClusterMeshDesc bad_empty_desc{
        .vertices = nan_verts,
        .indices = {},
        .groups = empty_groups,
        .clusters = empty_clusters,
    };
    const render::ClusterMeshDesc empty_desc{
        .vertices = {},
        .indices = {},
        .groups = empty_groups,
        .clusters = empty_clusters,
        .low = {-2.0F, -2.0F, -2.0F},
        .high = {2.0F, 2.0F, 2.0F},
    };
    const std::array<render::ClusterIndexRange, 1> empty_ranges{{{0, 0}}};
    const std::array<std::uint8_t, 1> empty_res{0};

    auto nd = render::create_null_device();
    CHECK_FALSE(nd->create_cluster_mesh(bad_empty_desc).ok());
    auto nd_cm = nd->create_cluster_mesh(empty_desc);
    REQUIRE(nd_cm.ok());
    CHECK_FALSE(nd->update_cluster_mesh_pages(nd_cm.value(), {.vertices = nan_verts,
                                                              .indices = {},
                                                              .cluster_ranges = empty_ranges,
                                                              .group_resident = empty_res})
                    .ok());

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    render::Material3D mat;
    const render::ClusterDrawView view{
        .camera = {0, 0, 4},
        .projection = scene.projection[5],
        .height = 64.0F,
        .near = 0.05F,
        .threshold = 0.5F,
        .scale = 1.0F,
        .enable_culling = false,
    };
    auto nd_target = nd->create_texture(
        {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(nd_target.ok());
    REQUIRE(nd->begin_frame({.target = nd_target.value(), .clear = {}, .scene = scene}).ok());
    REQUIRE(nd->draw_cluster_mesh(nd_cm.value(), translation_mat(0, 0, 0), mat, view, 1,
                                  render::ShadowCasting::Off)
                .ok());
    REQUIRE(nd->end_frame().ok());
    nd->destroy_texture(nd_target.value());
    nd->destroy_cluster_mesh(nd_cm.value());

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        CHECK_FALSE(device->create_cluster_mesh(bad_empty_desc).ok());
        auto cm = device->create_cluster_mesh(empty_desc);
        REQUIRE(cm.ok());
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device
                    ->draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view, 1,
                                        render::ShadowCasting::Off)
                    .ok());
        REQUIRE(device->end_frame().ok());
        device->destroy_texture(target.value());
        device->destroy_cluster_mesh(cm.value());
    }
}

TEST_CASE("GPU paged cluster meshes and feedback match SoftwareDevice bit-for-bit") {
    const SingleTriMesh tri;
    std::vector<render::Vertex3D> both_verts = tri.vertices;
    for (const render::Vertex3D& v : tri.vertices) {
        render::Vertex3D c = v;
        c.position[0] += 0.25F;
        c.rgba = {80, 220, 120, 255};
        both_verts.push_back(c);
    }
    const std::vector<std::uint32_t> root_indices{0, 1, 2};
    const std::vector<std::uint32_t> both_indices{0, 1, 2, 3, 4, 5};
    const std::vector<render::ClusterGroupDesc> groups{
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = 2.0F,
         .error = std::numeric_limits<float>::max(),
         .resident = true},
        {.center = {0.25F, 0.0F, 0.0F}, .radius = 2.0F, .error = 5.0F, .resident = false},
    };
    const std::vector<render::ClusterDesc> clusters{
        {.first_index = 0,
         .index_count = 3,
         .center = {0.0F, 0.0F, 0.0F},
         .radius = 2.0F,
         .cone_apex = {0.0F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 0.0F, 1.0F},
         .cone_cutoff = 1.0F,
         .refined = 1,
         .group = 0},
        {.first_index = 0,
         .index_count = 0,
         .center = {0.25F, 0.0F, 0.0F},
         .radius = 2.0F,
         .cone_apex = {0.25F, 0.0F, 0.0F},
         .cone_axis = {0.0F, 0.0F, 1.0F},
         .cone_cutoff = 1.0F,
         .refined = -1,
         .group = 1},
    };
    const render::ClusterMeshDesc initial_desc{
        .vertices = tri.vertices,
        .indices = root_indices,
        .groups = groups,
        .clusters = clusters,
        .low = {-2.0F, -2.0F, -2.0F},
        .high = {2.0F, 2.0F, 2.0F},
    };

    render::Scene3D scene_sync;
    scene_sync.camera = render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene_sync.projection = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    scene_sync.ambient = {1.0F, 1.0F, 1.0F};
    scene_sync.ambient_energy = 1.0F;
    scene_sync.sync_cluster_feedback = true;
    render::Material3D mat;
    mat.unshaded = true;
    const render::ClusterDrawView view_near{
        .camera = {0.0F, 0.0F, 4.0F},
        .projection = scene_sync.projection[5],
        .height = 64.0F,
        .near = 0.05F,
        .threshold = 0.5F,
        .scale = 1.0F,
        .enable_culling = false,
    };
    const render::ClusterDrawView view_far{
        .camera = {0.0F, 0.0F, 5000.0F},
        .projection = scene_sync.projection[5],
        .height = 64.0F,
        .near = 0.05F,
        .threshold = 1000.0F,
        .scale = 1.0F,
        .enable_culling = false,
    };

    const std::array<render::ClusterIndexRange, 2> both_ranges{{{0, 3}, {3, 3}}};
    const std::array<std::uint8_t, 2> both_res{1, 1};
    const std::array<render::ClusterIndexRange, 2> root_ranges{{{0, 3}, {0, 0}}};
    const std::array<std::uint8_t, 2> root_res{1, 0};

    auto run_sequence = [&](render::RenderDevice& dev, std::vector<std::uint32_t>& fb_root,
                            std::vector<std::uint32_t>& fb_both,
                            std::vector<std::uint32_t>& fb_evicted,
                            std::vector<std::uint32_t>& fb_multi,
                            std::vector<std::uint32_t>& fb_after_probe, render::Image& img_root,
                            render::Image& img_both) {
        auto cm = dev.create_cluster_mesh(initial_desc);
        REQUIRE_MESSAGE(cm.ok(), (cm.ok() ? std::string() : cm.error().message));
        auto target = dev.create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());

        REQUIRE(dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync}).ok());
        REQUIRE(dev.draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_near, 1,
                                      render::ShadowCasting::Off)
                    .ok());
        CHECK_FALSE(dev.read_cluster_feedback(cm.value()).ok());
        CHECK_FALSE(dev.update_cluster_mesh_pages(cm.value(), {.vertices = both_verts,
                                                               .indices = both_indices,
                                                               .cluster_ranges = both_ranges,
                                                               .group_resident = both_res})
                        .ok());
        REQUIRE(dev.end_frame().ok());
        auto fb1 = dev.read_cluster_feedback(cm.value());
        REQUIRE(fb1.ok());
        fb_root = fb1.value();
        auto r1 = dev.read_texture(target.value());
        REQUIRE(r1.ok());
        img_root = std::move(r1).value();

        const std::array<std::uint8_t, 1> bad_res{1};
        CHECK_FALSE(dev.update_cluster_mesh_pages(cm.value(), {.vertices = both_verts,
                                                               .indices = both_indices,
                                                               .cluster_ranges = both_ranges,
                                                               .group_resident = bad_res})
                        .ok());
        CHECK_FALSE(dev.update_cluster_mesh_pages(static_cast<render::ClusterMeshId>(99999U),
                                                  {.vertices = both_verts,
                                                   .indices = both_indices,
                                                   .cluster_ranges = both_ranges,
                                                   .group_resident = both_res})
                        .ok());

        REQUIRE(dev.update_cluster_mesh_pages(cm.value(), {.vertices = both_verts,
                                                           .indices = both_indices,
                                                           .cluster_ranges = both_ranges,
                                                           .group_resident = both_res})
                    .ok());
        auto fb_cleared = dev.read_cluster_feedback(cm.value());
        REQUIRE(fb_cleared.ok());
        CHECK(fb_cleared.value()[0] == 0U);
        CHECK(fb_cleared.value()[1] == 0U);

        REQUIRE(dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync}).ok());
        REQUIRE(dev.draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_near, 1,
                                      render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev.end_frame().ok());
        auto fb2 = dev.read_cluster_feedback(cm.value());
        REQUIRE(fb2.ok());
        fb_both = fb2.value();
        auto r2 = dev.read_texture(target.value());
        REQUIRE(r2.ok());
        img_both = std::move(r2).value();

        REQUIRE(dev.update_cluster_mesh_pages(cm.value(), {.vertices = tri.vertices,
                                                           .indices = root_indices,
                                                           .cluster_ranges = root_ranges,
                                                           .group_resident = root_res})
                    .ok());
        REQUIRE(dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync}).ok());
        REQUIRE(dev.draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_near, 1,
                                      render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev.end_frame().ok());
        auto fb3 = dev.read_cluster_feedback(cm.value());
        REQUIRE(fb3.ok());
        fb_evicted = fb3.value();

        REQUIRE(dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync}).ok());
        REQUIRE(dev.draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_far, 1,
                                      render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev.draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_near, 1,
                                      render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev.end_frame().ok());
        auto fb4 = dev.read_cluster_feedback(cm.value());
        REQUIRE(fb4.ok());
        fb_multi = fb4.value();

        auto atlas = dev.create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Linear, .cubes = 1});
        REQUIRE(atlas.ok());
        render::Scene3D probe_scene = scene_sync;
        probe_scene.capture = render::ProbeCapture{.atlas = atlas.value(), .cube = 0, .face = 0};
        REQUIRE(
            dev.begin_frame({.target = render::TextureId::None, .clear = {}, .scene = probe_scene})
                .ok());
        REQUIRE(dev.draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_far, 1,
                                      render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev.end_frame().ok());
        auto fb5 = dev.read_cluster_feedback(cm.value());
        REQUIRE(fb5.ok());
        fb_after_probe = fb5.value();
        dev.destroy_texture(atlas.value());

        dev.destroy_texture(target.value());
        dev.destroy_cluster_mesh(cm.value());
        CHECK_FALSE(dev.read_cluster_feedback(cm.value()).ok());
    };

    auto sw = render::create_software_device();
    std::vector<std::uint32_t> sw_root, sw_both, sw_evicted, sw_multi, sw_after_probe;
    render::Image sw_img_root, sw_img_both;
    run_sequence(*sw, sw_root, sw_both, sw_evicted, sw_multi, sw_after_probe, sw_img_root,
                 sw_img_both);
    REQUIRE(sw_root.size() == 2U);
    CHECK(sw_root[0] == render::kClusterFeedbackUsed);
    CHECK((sw_root[1] & render::kClusterFeedbackWanted) != 0U);
    CHECK(sw_both ==
          std::vector<std::uint32_t>{render::kClusterFeedbackUsed, render::kClusterFeedbackUsed});
    CHECK(sw_evicted == sw_root);
    CHECK(sw_multi == sw_root);
    CHECK(sw_after_probe == sw_multi);

    std::vector<std::uint32_t> sw_far;
    {
        auto cm = sw->create_cluster_mesh(initial_desc);
        REQUIRE(cm.ok());
        auto target = sw->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        REQUIRE(sw->begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync}).ok());
        REQUIRE(sw->draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_far, 1,
                                      render::ShadowCasting::Off)
                    .ok());
        REQUIRE(sw->end_frame().ok());
        auto fb = sw->read_cluster_feedback(cm.value());
        REQUIRE(fb.ok());
        sw_far = fb.value();
        sw->destroy_texture(target.value());
        sw->destroy_cluster_mesh(cm.value());
    }
    REQUIRE(sw_far != sw_root);

    const auto check_probe_isolation = [&](render::RenderDevice& dev) {
        auto cm = dev.create_cluster_mesh(initial_desc);
        REQUIRE_MESSAGE(cm.ok(), (cm.ok() ? std::string() : cm.error().message));
        auto target = dev.create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        REQUIRE(dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync}).ok());
        REQUIRE(dev.draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_near, 1,
                                      render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev.end_frame().ok());
        auto before = dev.read_cluster_feedback(cm.value());
        REQUIRE(before.ok());
        CHECK(before.value() == sw_root);

        auto atlas = dev.create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Linear, .cubes = 1});
        if (atlas.ok()) {
            render::Scene3D probe_scene = scene_sync;
            probe_scene.capture =
                render::ProbeCapture{.atlas = atlas.value(), .cube = 0, .face = 0};
            if (dev.begin_frame(
                    {.target = render::TextureId::None, .clear = {}, .scene = probe_scene})) {
                REQUIRE(dev.draw_cluster_mesh(cm.value(), translation_mat(0, 0, 0), mat, view_far,
                                              1, render::ShadowCasting::Off)
                            .ok());
                REQUIRE(dev.end_frame().ok());
            }
            dev.destroy_texture(atlas.value());
        }
        auto after = dev.read_cluster_feedback(cm.value());
        REQUIRE(after.ok());
        CHECK(after.value() == before.value());
        dev.destroy_texture(target.value());
        dev.destroy_cluster_mesh(cm.value());
    };

    {
        auto nd = render::create_null_device();
        CAPTURE("null");
        check_probe_isolation(*nd);
    }
    {
        CAPTURE("software");
        check_probe_isolation(*sw);
    }

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        check_probe_isolation(*device);
        if (!device->gpu_cluster_culling()) {
            continue;
        }
        std::vector<std::uint32_t> gpu_root, gpu_both, gpu_evicted, gpu_multi, gpu_after_probe;
        render::Image gpu_img_root, gpu_img_both;
        run_sequence(*device, gpu_root, gpu_both, gpu_evicted, gpu_multi, gpu_after_probe,
                     gpu_img_root, gpu_img_both);
        CHECK(gpu_root == sw_root);
        CHECK(gpu_both == sw_both);
        CHECK(gpu_evicted == sw_evicted);
        CHECK(gpu_multi == sw_multi);
        CHECK(gpu_after_probe == sw_after_probe);
        CHECK(differing_pixels(gpu_img_root, sw_img_root) == 0U);
        CHECK(differing_pixels(gpu_img_both, sw_img_both) == 0U);

        auto async_cm = device->create_cluster_mesh(initial_desc);
        REQUIRE(async_cm.ok());
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        render::Scene3D scene_async = scene_sync;
        scene_async.sync_cluster_feedback = false;
        std::vector<std::uint32_t> async_fb;
        for (int i = 0; i < 8; ++i) {
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene_async})
                    .ok());
            REQUIRE(device
                        ->draw_cluster_mesh(async_cm.value(), translation_mat(0, 0, 0), mat,
                                            view_near, 1, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto polled = device->read_cluster_feedback(async_cm.value());
            REQUIRE(polled.ok());
            async_fb = polled.value();
            if (async_fb == sw_root) {
                break;
            }
        }
        CHECK(async_fb == sw_root);

        for (int trial = 0; trial < 4; ++trial) {
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene_async})
                    .ok());
            REQUIRE(device
                        ->draw_cluster_mesh(async_cm.value(), translation_mat(0, 0, 0), mat,
                                            view_near, 1, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device->end_frame().ok());

            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync})
                    .ok());
            REQUIRE(device
                        ->draw_cluster_mesh(async_cm.value(), translation_mat(0, 0, 0), mat,
                                            view_far, 1, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device->end_frame().ok());

            auto immediate = device->read_cluster_feedback(async_cm.value());
            REQUIRE(immediate.ok());
            CHECK(immediate.value() == sw_far);

            for (int idle = 0; idle < 4; ++idle) {
                REQUIRE(
                    device
                        ->begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync})
                        .ok());
                REQUIRE(device->end_frame().ok());
                auto settled = device->read_cluster_feedback(async_cm.value());
                REQUIRE(settled.ok());
                CHECK(settled.value() == sw_far);
            }
        }

        device->destroy_cluster_mesh(async_cm.value());

        auto rev_cm = device->create_cluster_mesh(initial_desc);
        REQUIRE(rev_cm.ok());
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene_async})
                    .ok());
        REQUIRE(device
                    ->draw_cluster_mesh(rev_cm.value(), translation_mat(0, 0, 0), mat, view_near, 1,
                                        render::ShadowCasting::Off)
                    .ok());
        REQUIRE(device->end_frame().ok());
        REQUIRE(device
                    ->update_cluster_mesh_pages(rev_cm.value(), {.vertices = both_verts,
                                                                 .indices = both_indices,
                                                                 .cluster_ranges = both_ranges,
                                                                 .group_resident = both_res})
                    .ok());
        for (int idle = 0; idle < 6; ++idle) {
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene_sync})
                    .ok());
            REQUIRE(device->end_frame().ok());
            auto stale_check = device->read_cluster_feedback(rev_cm.value());
            REQUIRE(stale_check.ok());
            CHECK(stale_check.value() == std::vector<std::uint32_t>{0U, 0U});
        }
        device->destroy_texture(target.value());
        device->destroy_cluster_mesh(rev_cm.value());
    }
}
