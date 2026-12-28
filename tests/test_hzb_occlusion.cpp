#include "../engine/render/src/cluster_cull.hpp"
#include "../engine/render/src/hzb.hpp"
#include "devices.hpp"

#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#ifndef __EMSCRIPTEN__
#include "slash/shader_compiler/shader_compiler.hpp"
#endif

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = slash::render::detail;

namespace {

render::Mat4 translation_mat(float x, float y, float z) {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
}

render::Mat4 scale_mat(float x, float y, float z) {
    return {x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0, 0, 0, 0, 1};
}

render::Mat4 mul(const render::Mat4& a, const render::Mat4& b) {
    return render::multiply(a, b);
}

render::MeshId make_quad_mesh(render::RenderDevice& device, float half_w, float half_h) {
    const std::vector<render::Vertex3D> verts{
        {.position = {-half_w, -half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {half_w, -half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {1.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {half_w, half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {1.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {-half_w, half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    auto made = device.create_mesh(verts, indices);
    REQUIRE(made.ok());
    return made.value();
}

struct QuadClusterMesh {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    std::vector<render::ClusterGroupDesc> groups;
    std::vector<render::ClusterDesc> clusters;

    explicit QuadClusterMesh(float half_w = 0.5F, float half_h = 0.5F) {
        const float r = std::sqrt((half_w * half_w) + (half_h * half_h));
        vertices = {
            {.position = {-half_w, -half_h, 0.0F},
             .normal = {0.0F, 0.0F, 1.0F},
             .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
             .uv = {0.0F, 0.0F},
             .rgba = {255, 255, 255, 255}},
            {.position = {half_w, -half_h, 0.0F},
             .normal = {0.0F, 0.0F, 1.0F},
             .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
             .uv = {1.0F, 0.0F},
             .rgba = {255, 255, 255, 255}},
            {.position = {half_w, half_h, 0.0F},
             .normal = {0.0F, 0.0F, 1.0F},
             .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
             .uv = {1.0F, 1.0F},
             .rgba = {255, 255, 255, 255}},
            {.position = {-half_w, half_h, 0.0F},
             .normal = {0.0F, 0.0F, 1.0F},
             .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
             .uv = {0.0F, 1.0F},
             .rgba = {255, 255, 255, 255}},
        };
        groups = {{.center = {0.0F, 0.0F, 0.0F},
                   .radius = r,
                   .error = std::numeric_limits<float>::max()}};
        clusters = {{.first_index = 0,
                     .index_count = 6,
                     .center = {0.0F, 0.0F, 0.0F},
                     .radius = r,
                     .cone_apex = {0.0F, 0.0F, 0.0F},
                     .cone_axis = {0.0F, 0.0F, -1.0F},
                     .cone_cutoff = 1.0F,
                     .refined = -1,
                     .group = 0}};
    }

    [[nodiscard]] render::ClusterMeshDesc desc() const {
        return {.vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
    }
};

render::TextureId make_target(render::RenderDevice& device, std::uint32_t w, std::uint32_t h) {
    auto made = device.create_texture(
        {.width = w, .height = h, .render_target = true, .format = render::TextureFormat::Rgba8});
    REQUIRE(made.ok());
    return made.value();
}

render::Image read_target(render::RenderDevice& device, render::TextureId target) {
    auto img = device.read_texture(target);
    REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
    return img.value();
}

render::Scene3D base_scene(render::RenderMethod method = render::RenderMethod::ForwardPlus) {
    render::Scene3D scene;
    scene.method = method;
    scene.projection = render::perspective(60.0F, 1.0F, 0.5F, 50.0F);
    scene.camera = translation_mat(0.0F, 0.0F, 0.0F);
    scene.ambient = {0.4F, 0.4F, 0.4F};
    scene.ambient_energy = 1.0F;
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.direction = {0.0F, 0.0F, -1.0F};
    sun.color = {1.0F, 1.0F, 1.0F};
    sun.energy = 1.0F;
    scene.lights.push_back(sun);
    return scene;
}

render::ClusterDrawView default_view(std::uint32_t height, bool enable_culling) {
    return {.camera = {0.0F, 0.0F, 0.0F},
            .projection = 1.0F,
            .height = static_cast<float>(height),
            .near = 0.5F,
            .threshold = 1.0F,
            .scale = 1.0F,
            .plane_count = 0,
            .cull_back_faces = false,
            .enable_culling = enable_culling};
}

render::Material3D solid_material(std::array<float, 4> color,
                                  render::Transparency trans = render::Transparency::Disabled) {
    render::Material3D mat;
    mat.albedo = color;
    mat.unshaded = true;
    mat.cull = render::CullMode::Disabled;
    mat.transparency = trans;
    return mat;
}

std::size_t diff_bytes(const render::Image& a, const render::Image& b) {
    REQUIRE(a.pixels.size() == b.pixels.size());
    std::size_t diffs = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        if (a.pixels[i] != b.pixels[i]) {
            ++diffs;
        }
    }
    return diffs;
}

void verify_hzb_pyramid(std::span<const float> depth, std::uint32_t w, std::uint32_t h) {
    std::vector<float> pyramid;
    detail::build_hzb_cpu(depth, w, h, pyramid);
    const std::uint32_t levels = detail::hzb_mip_levels(w, h);
    const auto offsets = detail::hzb_level_offsets(w, h);
    REQUIRE(pyramid.size() == detail::hzb_pyramid_words(w, h));
    for (std::uint32_t i = 0; i < w * h; ++i) {
        CHECK(pyramid[i] == depth[i]);
    }
    for (std::uint32_t level = 1; level < levels; ++level) {
        const auto src = detail::hzb_level_size(w, h, level - 1U);
        const auto dst = detail::hzb_level_size(w, h, level);
        const std::uint32_t src_off = offsets.at(level - 1U);
        const std::uint32_t dst_off = offsets.at(level);
        const bool odd_w = src[0] > 1U && (src[0] & 1U) != 0U;
        const bool odd_h = src[1] > 1U && (src[1] & 1U) != 0U;
        for (std::uint32_t y = 0; y < dst[1]; ++y) {
            for (std::uint32_t x = 0; x < dst[0]; ++x) {
                float expected = std::numeric_limits<float>::infinity();
                const std::uint32_t kx_end = odd_w ? 3U : 2U;
                const std::uint32_t ky_end = odd_h ? 3U : 2U;
                for (std::uint32_t ky = 0; ky < ky_end; ++ky) {
                    const std::uint32_t sy = std::min((y * 2U) + ky, src[1] - 1U);
                    for (std::uint32_t kx = 0; kx < kx_end; ++kx) {
                        const std::uint32_t sx = std::min((x * 2U) + kx, src[0] - 1U);
                        expected = std::min(expected, pyramid[src_off + (sy * src[0]) + sx]);
                    }
                }
                CHECK(pyramid[dst_off + (y * dst[0]) + x] == expected);
            }
        }
    }
}

std::vector<float> make_pattern_depth(std::uint32_t w, std::uint32_t h) {
    std::vector<float> depth(std::size_t{w} * h, 0.8F);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const float fx = static_cast<float>(((x * 37U) + (y * 13U)) % 97U) / 100.0F;
            depth[(std::size_t{y} * w) + x] = 0.03F + fx;
        }
    }
    depth[depth.size() - 1U] = 0.01F;
    return depth;
}

}

TEST_CASE("HZB pyramid construction uses conservative reverse-Z min on even and odd sizes") {
    for (const auto& [w, h] : {std::pair{8U, 8U}, std::pair{16U, 12U}, std::pair{7U, 5U},
                               std::pair{9U, 9U}, std::pair{65U, 49U}}) {
        CAPTURE(w);
        CAPTURE(h);
        std::vector<float> depth = make_pattern_depth(w, h);
        verify_hzb_pyramid(depth, w, h);

        depth[(std::size_t{h - 1U} * w) + (w - 1U)] = 0.0F;
        std::vector<float> pyramid;
        detail::build_hzb_cpu(depth, w, h, pyramid);
        const std::uint32_t levels = detail::hzb_mip_levels(w, h);
        const auto offsets = detail::hzb_level_offsets(w, h);
        CHECK(pyramid[offsets.at(levels - 1U)] == 0.0F);
    }
}

TEST_CASE("HZB AABB occlusion test handles occluders, edges, near plane, ortho, scale, and sky") {
    constexpr std::uint32_t kW = 16;
    constexpr std::uint32_t kH = 16;
    std::vector<float> depth(std::size_t{kW} * kH, 0.7F);
    std::vector<float> pyramid;
    detail::build_hzb_cpu(depth, kW, kH, pyramid);
    const auto make_view = [&](const std::vector<float>& data) {
        return detail::HzbPyramidView{
            .data = data,
            .width = kW,
            .height = kH,
            .levels = detail::hzb_mip_levels(kW, kH),
            .offsets = detail::hzb_level_offsets(kW, kH),
        };
    };
    const render::Mat4 identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const render::Mat4 ortho = render::orthogonal(4.0F, 1.0F, 1.0F, 10.0F);
    const detail::HzbPyramidView wall_view = make_view(pyramid);

    CHECK(detail::hzb_aabb_occluded(identity, ortho, {-0.5F, -0.5F, -6.0F}, {0.5F, 0.5F, -5.0F},
                                    wall_view));
    CHECK_FALSE(detail::hzb_aabb_occluded(identity, ortho, {-0.5F, -0.5F, -3.0F},
                                          {0.5F, 0.5F, -2.0F}, wall_view));
    CHECK_FALSE(detail::hzb_aabb_occluded(identity, ortho, {-0.5F, -0.5F, -4.0F},
                                          {0.5F, 0.5F, -3.7F}, wall_view));
    CHECK_FALSE(detail::hzb_aabb_occluded(identity, ortho, {-0.5F, -0.5F, -2.0F},
                                          {0.5F, 0.5F, 0.5F}, wall_view));

    CHECK_FALSE(detail::hzb_aabb_occluded(scale_mat(1.0F, 1.0F, 0.25F), ortho,
                                          {-0.5F, -0.5F, -6.0F}, {0.5F, 0.5F, -5.0F}, wall_view));
    CHECK(detail::hzb_aabb_occluded(scale_mat(1.0F, 1.0F, 1.25F), ortho, {-0.5F, -0.5F, -6.0F},
                                    {0.5F, 0.5F, -5.0F}, wall_view));

    const render::Mat4 persp = render::perspective(60.0F, 1.0F, 1.0F, 20.0F);
    CHECK_FALSE(detail::hzb_aabb_occluded(identity, persp, {-0.5F, -0.5F, -2.0F},
                                          {0.5F, 0.5F, 0.5F}, wall_view));

    depth.assign(std::size_t{kW} * kH, 0.5F);
    detail::build_hzb_cpu(depth, kW, kH, pyramid);
    const detail::HzbPyramidView half_view = make_view(pyramid);
    CHECK_FALSE(detail::hzb_aabb_occluded(identity, ortho, {-0.5F, -0.5F, -6.0F},
                                          {0.5F, 0.5F, -5.5F}, half_view));

    depth.assign(std::size_t{kW} * kH, 0.7F);
    depth[(std::size_t{8} * kW) + 8U] = 0.0F;
    detail::build_hzb_cpu(depth, kW, kH, pyramid);
    const detail::HzbPyramidView hole_view = make_view(pyramid);
    CHECK_FALSE(detail::hzb_aabb_occluded(identity, ortho, {-0.5F, -0.5F, -6.0F},
                                          {0.5F, 0.5F, -5.0F}, hole_view));
    CHECK(detail::hzb_aabb_occluded(identity, ortho, {-1.5F, -1.5F, -6.0F}, {-0.5F, -0.5F, -5.0F},
                                    hole_view));
}

TEST_CASE("SoftwareDevice two-pass HZB culls occluded clusters and matches no-HZB pixels") {
    auto dev = render::create_software_device();
    REQUIRE(dev != nullptr);
    const render::TextureId target = make_target(*dev, 64, 64);
    const render::TextureId ref_target = make_target(*dev, 64, 64);
    const render::MeshId wall_mesh = make_quad_mesh(*dev, 4.0F, 4.0F);
    const QuadClusterMesh cluster_src(0.8F, 0.8F);
    const render::ClusterMeshId cluster_mesh = dev->create_cluster_mesh(cluster_src.desc()).value();
    const render::Material3D wall_mat = solid_material({0.2F, 0.6F, 0.9F, 1.0F});
    const render::Material3D behind_mat = solid_material({0.95F, 0.2F, 0.1F, 1.0F});

    const auto render_frame = [&](render::TextureId rt, bool culling) {
        const auto before = dev->stats();
        const render::Scene3D scene = base_scene();
        REQUIRE(dev->begin_frame({.target = rt, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                    .ok());
        REQUIRE(dev->draw_mesh(wall_mesh, translation_mat(0.0F, 0.0F, -4.0F), wall_mat).ok());
        REQUIRE(dev->draw_cluster_mesh(cluster_mesh, translation_mat(0.0F, 0.0F, -10.0F),
                                       behind_mat, default_view(64, culling))
                    .ok());
        REQUIRE(dev->end_frame().ok());
        const auto after = dev->stats();
        return std::pair{after.clusters_drawn - before.clusters_drawn,
                         after.clusters_culled - before.clusters_culled};
    };

    const auto [ref_drawn, ref_culled] = render_frame(ref_target, false);
    const render::Image ref = read_target(*dev, ref_target);
    CHECK(ref_drawn == 1U);
    CHECK(ref_culled == 0U);

    const auto [f0_drawn, f0_culled] = render_frame(target, true);
    const render::Image frame0 = read_target(*dev, target);
    CHECK(f0_drawn == 1U);
    CHECK(f0_culled == 0U);
    CHECK(diff_bytes(frame0, ref) == 0U);

    const auto [f1_drawn, f1_culled] = render_frame(target, true);
    const render::Image frame1 = read_target(*dev, target);
    CHECK(f1_drawn == 0U);
    CHECK(f1_culled == 1U);
    CHECK(diff_bytes(frame1, ref) == 0U);

    dev->destroy_cluster_mesh(cluster_mesh);
    dev->destroy_mesh(wall_mesh);
    dev->destroy_texture(ref_target);
    dev->destroy_texture(target);
}

TEST_CASE("SoftwareDevice Pass 2 rescues sudden disocclusion with zero pop-in") {
    auto dev = render::create_software_device();
    REQUIRE(dev != nullptr);
    const render::TextureId target = make_target(*dev, 64, 64);
    const render::MeshId wall_mesh = make_quad_mesh(*dev, 4.0F, 4.0F);
    const QuadClusterMesh cluster_src(0.8F, 0.8F);
    const render::ClusterMeshId cluster_mesh = dev->create_cluster_mesh(cluster_src.desc()).value();
    const render::Material3D wall_mat = solid_material({0.2F, 0.5F, 0.9F, 1.0F});
    const render::Material3D back_mat = solid_material({0.9F, 0.1F, 0.1F, 1.0F});

    const auto draw = [&](float wall_x, bool culling) {
        const auto before = dev->stats();
        const render::Scene3D scene = base_scene();
        REQUIRE(
            dev->begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(dev->draw_mesh(wall_mesh, translation_mat(wall_x, 0.0F, -4.0F), wall_mat).ok());
        REQUIRE(dev->draw_cluster_mesh(cluster_mesh, translation_mat(0.0F, 0.0F, -10.0F), back_mat,
                                       default_view(64, culling))
                    .ok());
        REQUIRE(dev->end_frame().ok());
        const auto after = dev->stats();
        return std::tuple{read_target(*dev, target), after.clusters_drawn - before.clusters_drawn,
                          after.clusters_culled - before.clusters_culled};
    };

    (void)draw(0.0F, true);
    const auto [img1, d1, c1] = draw(0.0F, true);
    (void)img1;
    CHECK(d1 == 0U);
    CHECK(c1 == 1U);

    const auto [disoccluded, d2, c2] = draw(20.0F, true);
    CHECK(d2 == 1U);
    CHECK(c2 == 0U);

    const auto [reference, dr, cr] = draw(20.0F, false);
    CHECK(dr == 1U);
    CHECK(cr == 0U);
    CHECK(diff_bytes(disoccluded, reference) == 0U);
}

TEST_CASE("SoftwareDevice Pass 2 rescues moving cluster using previous transform") {
    auto dev = render::create_software_device();
    REQUIRE(dev != nullptr);
    const render::TextureId target = make_target(*dev, 64, 64);
    const render::MeshId wall_mesh = make_quad_mesh(*dev, 2.0F, 4.0F);
    const QuadClusterMesh cluster_src(0.5F, 0.5F);
    const render::ClusterMeshId cluster_mesh = dev->create_cluster_mesh(cluster_src.desc()).value();
    const render::Material3D wall_mat = solid_material({0.1F, 0.6F, 0.2F, 1.0F});
    const render::Material3D mover_mat = solid_material({1.0F, 0.8F, 0.1F, 1.0F});

    const auto draw = [&](float x, float prev_x, bool culling) {
        const auto before = dev->stats();
        const render::Scene3D scene = base_scene();
        REQUIRE(
            dev->begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(dev->draw_mesh(wall_mesh, translation_mat(0.0F, 0.0F, -4.0F), wall_mat).ok());
        REQUIRE(dev->draw_cluster_mesh(cluster_mesh, translation_mat(x, 0.0F, -10.0F), mover_mat,
                                       default_view(64, culling), 1U, render::ShadowCasting::On,
                                       translation_mat(prev_x, 0.0F, -10.0F))
                    .ok());
        REQUIRE(dev->end_frame().ok());
        const auto after = dev->stats();
        return std::tuple{read_target(*dev, target), after.clusters_drawn - before.clusters_drawn,
                          after.clusters_culled - before.clusters_culled};
    };

    (void)draw(0.0F, 0.0F, true);
    const auto [moved, dm, cm] = draw(4.0F, 0.0F, true);
    CHECK(dm == 1U);
    CHECK(cm == 0U);
    const auto [ref, dr, cr] = draw(4.0F, 0.0F, false);
    CHECK(dr == 1U);
    CHECK(cr == 0U);
    CHECK(diff_bytes(moved, ref) == 0U);
}

TEST_CASE("SoftwareDevice two-pass HZB matches no-HZB under TAA and FSR2 jitter") {
    for (const bool use_fsr2 : {false, true}) {
        CAPTURE(use_fsr2);
        auto dev_hzb = render::create_software_device();
        auto dev_ref = render::create_software_device();
        REQUIRE(dev_hzb != nullptr);
        REQUIRE(dev_ref != nullptr);
        const render::TextureId t_hzb = make_target(*dev_hzb, 64, 48);
        const render::TextureId t_ref = make_target(*dev_ref, 64, 48);
        const render::MeshId w_hzb = make_quad_mesh(*dev_hzb, 4.0F, 4.0F);
        const render::MeshId w_ref = make_quad_mesh(*dev_ref, 4.0F, 4.0F);
        const QuadClusterMesh cluster_src(0.8F, 0.8F);
        const render::ClusterMeshId c_hzb =
            dev_hzb->create_cluster_mesh(cluster_src.desc()).value();
        const render::ClusterMeshId c_ref =
            dev_ref->create_cluster_mesh(cluster_src.desc()).value();
        const render::Material3D wall_mat = solid_material({0.3F, 0.4F, 0.8F, 1.0F});
        const render::Material3D back_mat = solid_material({0.9F, 0.3F, 0.2F, 1.0F});

        for (int frame = 0; frame < 4; ++frame) {
            const float wall_x = (frame == 2) ? 20.0F : 0.0F;
            render::Scene3D scene = base_scene();
            if (use_fsr2) {
                scene.fsr2 = render::Fsr2Scaling{.scale = 0.75F, .sharpness = 0.0F};
            } else {
                scene.use_taa = true;
            }
            const auto run_one = [&](render::RenderDevice& dev, render::TextureId target,
                                     render::MeshId wall, render::ClusterMeshId cluster,
                                     bool culling) {
                const auto before = dev.stats();
                REQUIRE(
                    dev.begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
                REQUIRE(dev.draw_mesh(wall, translation_mat(wall_x, 0.0F, -4.0F), wall_mat).ok());
                REQUIRE(dev.draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -10.0F),
                                              back_mat, default_view(48, culling))
                            .ok());
                REQUIRE(dev.end_frame().ok());
                const auto after = dev.stats();
                return std::pair{after.clusters_drawn - before.clusters_drawn,
                                 after.clusters_culled - before.clusters_culled};
            };
            const auto [dh, ch] = run_one(*dev_hzb, t_hzb, w_hzb, c_hzb, true);
            (void)run_one(*dev_ref, t_ref, w_ref, c_ref, false);
            CHECK(diff_bytes(read_target(*dev_hzb, t_hzb), read_target(*dev_ref, t_ref)) == 0U);
            if (frame == 1) {
                CHECK(dh == 0U);
                CHECK(ch == 1U);
            }
            if (frame == 2) {
                CHECK(dh == 1U);
                CHECK(ch == 0U);
            }
        }
    }
}

TEST_CASE("SoftwareDevice preserves shadows of HZB-occluded clusters and excludes alpha") {
    struct CubeClusterMesh {
        std::vector<render::Vertex3D> vertices{
            {.position = {-0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        };
        std::vector<std::uint32_t> indices{
            0, 1, 2, 0, 2, 3, 5, 4, 7, 5, 7, 6, 4, 0, 3, 4, 3, 7,
            1, 5, 6, 1, 6, 2, 3, 2, 6, 3, 6, 7, 4, 5, 1, 4, 1, 0,
        };
        std::vector<render::ClusterGroupDesc> groups{{.center = {0.0F, 0.0F, 0.0F},
                                                      .radius = 0.87F,
                                                      .error = std::numeric_limits<float>::max()}};
        std::vector<render::ClusterDesc> clusters{{.first_index = 0,
                                                   .index_count = 36,
                                                   .center = {0.0F, 0.0F, 0.0F},
                                                   .radius = 0.87F,
                                                   .cone_apex = {0.0F, 0.0F, 0.0F},
                                                   .cone_axis = {0.0F, 0.0F, -1.0F},
                                                   .cone_cutoff = 1.0F,
                                                   .refined = -1,
                                                   .group = 0}};

        [[nodiscard]] render::ClusterMeshDesc desc() const {
            return {
                .vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
        }
    };

    const std::vector<render::Vertex3D> floor_v{
        {.position = {-8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {-8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> floor_i{0, 1, 2, 1, 3, 2};
    const CubeClusterMesh caster_src;
    const render::Mat4 cam =
        render::look_at({0.0F, 6.0F, 6.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    const render::Mat4 proj = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    const auto invert_rigid = [](const render::Mat4& m) {
        const float tx = m[12];
        const float ty = m[13];
        const float tz = m[14];
        return render::Mat4{m[0],
                            m[4],
                            m[8],
                            0.0F,
                            m[1],
                            m[5],
                            m[9],
                            0.0F,
                            m[2],
                            m[6],
                            m[10],
                            0.0F,
                            -((m[0] * tx) + (m[1] * ty) + (m[2] * tz)),
                            -((m[4] * tx) + (m[5] * ty) + (m[6] * tz)),
                            -((m[8] * tx) + (m[9] * ty) + (m[10] * tz)),
                            1.0F};
    };
    const render::Mat4 blocker_xf = invert_rigid(cam);

    const auto render_scenario = [&](bool culling, render::ShadowCasting caster_shadow) {
        auto dev = render::create_software_device();
        REQUIRE(dev != nullptr);
        const render::TextureId target = make_target(*dev, 64, 64);
        const render::MeshId floor = dev->create_mesh(floor_v, floor_i).value();
        const render::MeshId blocker = make_quad_mesh(*dev, 1.15F, 1.15F);
        const render::ClusterMeshId cluster = dev->create_cluster_mesh(caster_src.desc()).value();

        render::Material3D floor_mat;
        floor_mat.albedo = {0.8F, 0.8F, 0.8F, 1.0F};
        floor_mat.cull = render::CullMode::Back;
        const render::Material3D blocker_mat = solid_material({0.2F, 0.4F, 0.7F, 1.0F});
        const render::Material3D caster_mat = solid_material({0.8F, 0.1F, 0.1F, 1.0F});
        const render::Material3D alpha_mat =
            solid_material({0.1F, 0.9F, 0.1F, 0.5F}, render::Transparency::Alpha);

        render::ClusterDrawView view;
        view.camera = {0.0F, 6.0F, 6.0F};
        view.projection = proj[5];
        view.height = 64.0F;
        view.near = 0.05F;
        view.threshold = 1.0F;
        view.scale = 1.0F;
        view.plane_count = 0;
        view.cull_back_faces = false;
        view.enable_culling = culling;

        std::pair<std::uint64_t, std::uint64_t> last_stats{};
        for (int f = 0; f < 2; ++f) {
            const auto before = dev->stats();
            render::Scene3D scene;
            scene.method = render::RenderMethod::ForwardPlus;
            scene.camera = cam;
            scene.projection = proj;
            scene.ambient = {0.2F, 0.2F, 0.2F};
            render::Light3D sun;
            sun.type = render::LightType::Directional;
            sun.direction = {-1.0F, -0.4F, -0.1F};
            sun.energy = 2.5F;
            sun.shadow = true;
            scene.lights.push_back(sun);
            REQUIRE(dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            REQUIRE(dev->draw_mesh(floor, translation_mat(0.0F, 0.0F, 0.0F), floor_mat, 1U,
                                   render::ShadowCasting::Off)
                        .ok());
            REQUIRE(dev->draw_mesh(blocker, mul(blocker_xf, translation_mat(0.0F, 0.0F, -4.0F)),
                                   blocker_mat, 1U, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(dev->draw_cluster_mesh(cluster, translation_mat(0.0F, 0.5F, 0.0F), caster_mat,
                                           view, 1U, caster_shadow)
                        .ok());
            REQUIRE(dev->draw_cluster_mesh(cluster, translation_mat(3.0F, 0.5F, 0.0F), alpha_mat,
                                           view, 1U, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(dev->end_frame().ok());
            const auto after = dev->stats();
            last_stats = {after.clusters_drawn - before.clusters_drawn,
                          after.clusters_culled - before.clusters_culled};
        }
        return std::pair{read_target(*dev, target), last_stats};
    };

    const auto [hzb_img, hzb_stats] = render_scenario(true, render::ShadowCasting::On);
    const auto [ref_on_img, ref_on_stats] = render_scenario(false, render::ShadowCasting::On);
    const auto [ref_off_img, ref_off_stats] = render_scenario(false, render::ShadowCasting::Off);
    (void)ref_on_stats;
    (void)ref_off_stats;
    CHECK(diff_bytes(ref_on_img, ref_off_img) > 0U);
    CHECK(hzb_stats.first == 1U);
    CHECK(hzb_stats.second == 1U);
    CHECK(diff_bytes(hzb_img, ref_on_img) == 0U);
}

TEST_CASE("SoftwareDevice isolates HZB history across targets, resize, destroy, and capture") {
    auto dev = render::create_software_device();
    REQUIRE(dev != nullptr);
    const render::TextureId t1 = make_target(*dev, 64, 64);
    const render::TextureId t2 = make_target(*dev, 64, 64);
    const render::TextureId atlas =
        dev->create_texture({.width = 32, .height = 32, .cubes = 1}).value();
    const render::MeshId wall = make_quad_mesh(*dev, 4.0F, 4.0F);
    const QuadClusterMesh cluster_src(0.8F, 0.8F);
    const render::ClusterMeshId cluster = dev->create_cluster_mesh(cluster_src.desc()).value();
    const render::Material3D wall_mat = solid_material({0.2F, 0.6F, 0.8F, 1.0F});
    const render::Material3D back_mat = solid_material({0.9F, 0.2F, 0.2F, 1.0F});

    const auto draw = [&](render::TextureId target, std::uint32_t h, bool with_wall) {
        const auto before = dev->stats();
        const render::Scene3D scene = base_scene();
        REQUIRE(
            dev->begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        if (with_wall) {
            REQUIRE(dev->draw_mesh(wall, translation_mat(0.0F, 0.0F, -4.0F), wall_mat).ok());
        }
        REQUIRE(dev->draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -10.0F), back_mat,
                                       default_view(h, true))
                    .ok());
        REQUIRE(dev->end_frame().ok());
        const auto after = dev->stats();
        return after.clusters_culled - before.clusters_culled;
    };

    CHECK(draw(t1, 64, true) == 0U);
    CHECK(draw(t2, 64, false) == 0U);

    render::Scene3D capture_scene = base_scene();
    capture_scene.capture = render::ProbeCapture{.atlas = atlas, .cube = 0, .face = 0};
    REQUIRE(dev->begin_frame({.target = render::TextureId::None,
                              .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                              .scene = capture_scene})
                .ok());
    REQUIRE(dev->draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -10.0F), back_mat,
                                   default_view(32, true))
                .ok());
    REQUIRE(dev->end_frame().ok());

    CHECK(draw(t1, 64, true) == 1U);
    CHECK(draw(t2, 64, true) == 0U);

    dev->destroy_texture(t1);
    const render::TextureId t3 = make_target(*dev, 64, 64);
    CHECK(draw(t3, 64, true) == 0U);
    CHECK(draw(t3, 64, true) == 1U);

    dev->destroy_texture(t3);
    const render::TextureId t4 = make_target(*dev, 48, 48);
    CHECK(draw(t4, 48, true) == 0U);

    const auto draw_scaled = [&](render::TextureId target, float scale) {
        const auto before = dev->stats();
        render::Scene3D scene = base_scene();
        scene.fsr2 = render::Fsr2Scaling{.scale = scale, .sharpness = 0.0F};
        REQUIRE(
            dev->begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(dev->draw_mesh(wall, translation_mat(0.0F, 0.0F, -4.0F), wall_mat).ok());
        REQUIRE(
            dev->draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -10.0F), back_mat,
                                   default_view(static_cast<std::uint32_t>(48.0F * scale), true))
                .ok());
        REQUIRE(dev->end_frame().ok());
        const auto after = dev->stats();
        return after.clusters_culled - before.clusters_culled;
    };
    CHECK(draw_scaled(t4, 1.0F) == 1U);
    CHECK(draw_scaled(t4, 0.5F) == 0U);
    CHECK(draw_scaled(t4, 0.5F) == 1U);
}

TEST_CASE("Compatibility keeps the sky when shadow casters use a split cluster draw") {
    const QuadClusterMesh source(0.8F, 0.8F);
    const auto back = translation_mat(0.0F, 0.0F, -6.0F);
    const auto red = solid_material({0.9F, 0.1F, 0.1F, 1.0F});
    auto scene = base_scene(render::RenderMethod::Compatibility);
    scene.sky.kind = render::SkyKind::Color;
    scene.sky.color = {0.1F, 0.85F, 0.15F};
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const auto wall = make_quad_mesh(*device, 4.0F, 4.0F);
        const auto cluster = device->create_cluster_mesh(source.desc());
        REQUIRE(cluster.ok());
        for (const bool cull : {false, true}) {
            CAPTURE(cull);
            const auto target = make_target(*device, 65, 49);
            const auto draw_at = [&](float x) {
                REQUIRE(
                    device->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene})
                        .ok());
                REQUIRE(device->draw_mesh(wall, translation_mat(x, 0.0F, -2.0F), red).ok());
                REQUIRE(device
                            ->draw_cluster_mesh(cluster.value(), back, red, default_view(49, cull),
                                                1, render::ShadowCasting::Off, back)
                            .ok());
                REQUIRE(device->end_frame().ok());
                return read_target(*device, target);
            };
            (void)draw_at(0.0F);
            (void)draw_at(0.0F);
            const auto revealed = draw_at(10.0F);
            CHECK(revealed.pixels[1] > 190U);
            CHECK(revealed.pixels[0] < 100U);
            CHECK(revealed.pixels[((24U * 65U) + 32U) * 4U] > 180U);
            device->destroy_texture(target);
        }
        device->destroy_cluster_mesh(cluster.value());
        device->destroy_mesh(wall);
    }
}

TEST_CASE("SoftwareDevice path tracing renders direct cluster draws identically to meshes") {
    const auto render_mode = [](bool use_cluster, bool draw_anything) {
        auto dev = render::create_software_device();
        REQUIRE(dev != nullptr);
        const render::TextureId target = make_target(*dev, 65, 49);
        const render::MeshId quad = make_quad_mesh(*dev, 1.0F, 1.0F);
        const QuadClusterMesh cluster_src(1.0F, 1.0F);
        const render::ClusterMeshId cluster = dev->create_cluster_mesh(cluster_src.desc()).value();
        const render::Material3D red = solid_material({1.0F, 0.0F, 0.0F, 1.0F});

        render::Scene3D scene = base_scene();
        scene.path_trace = render::PathTrace3D{.samples = 1};
        const auto before = dev->stats();
        REQUIRE(
            dev->begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        if (draw_anything) {
            if (use_cluster) {
                REQUIRE(dev->draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -5.0F), red,
                                               default_view(49, false))
                            .ok());
            } else {
                REQUIRE(dev->draw_mesh(quad, translation_mat(0.0F, 0.0F, -5.0F), red).ok());
            }
        }
        REQUIRE(dev->end_frame().ok());
        const auto after = dev->stats();
        return std::tuple{read_target(*dev, target), after.draws - before.draws,
                          after.clusters_drawn - before.clusters_drawn};
    };

    const auto [empty_img, empty_draws, empty_clusters] = render_mode(false, false);
    const auto [mesh_img, mesh_draws, mesh_clusters] = render_mode(false, true);
    const auto [cluster_img, cluster_draws, cluster_clusters] = render_mode(true, true);
    (void)empty_draws;
    (void)empty_clusters;
    (void)mesh_clusters;
    CHECK(diff_bytes(mesh_img, empty_img) > 0U);
    CHECK(mesh_draws == 1U);
    CHECK(cluster_draws == 1U);
    CHECK(cluster_clusters == 1U);
    CHECK(diff_bytes(cluster_img, mesh_img) == 0U);
}

TEST_CASE("SoftwareDevice Pass 2 preserves opaque depth ties with and without prepass") {
    for (const bool use_taa : {false, true}) {
        CAPTURE(use_taa);
        const auto run = [&](bool culling) {
            auto dev = render::create_software_device();
            REQUIRE(dev != nullptr);
            const render::TextureId target = make_target(*dev, 65, 49);
            const render::MeshId wall = make_quad_mesh(*dev, 6.0F, 6.0F);
            const QuadClusterMesh quad_src(1.0F, 1.0F);
            const render::ClusterMeshId red_cluster =
                dev->create_cluster_mesh(quad_src.desc()).value();
            const render::ClusterMeshId blue_cluster =
                dev->create_cluster_mesh(quad_src.desc()).value();
            const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.2F, 1.0F});
            const render::Material3D red = solid_material({1.0F, 0.0F, 0.0F, 1.0F});
            const render::Material3D blue = solid_material({0.0F, 0.0F, 1.0F, 1.0F});

            render::Scene3D scene = base_scene();
            scene.use_taa = use_taa;
            REQUIRE(dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            REQUIRE(dev->draw_mesh(wall, translation_mat(0.0F, 0.0F, -2.0F), wall_mat).ok());
            REQUIRE(dev->draw_cluster_mesh(red_cluster, translation_mat(0.0F, 0.0F, -5.0F), red,
                                           default_view(49, culling))
                        .ok());
            REQUIRE(dev->draw_cluster_mesh(blue_cluster, translation_mat(20.0F, 0.0F, -5.0F), blue,
                                           default_view(49, culling))
                        .ok());
            REQUIRE(dev->end_frame().ok());

            const auto before = dev->stats();
            REQUIRE(dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            REQUIRE(dev->draw_cluster_mesh(red_cluster, translation_mat(0.0F, 0.0F, -5.0F), red,
                                           default_view(49, culling), 1U, render::ShadowCasting::On,
                                           translation_mat(0.0F, 0.0F, -5.0F))
                        .ok());
            REQUIRE(dev->draw_cluster_mesh(blue_cluster, translation_mat(0.0F, 0.0F, -5.0F), blue,
                                           default_view(49, culling), 1U, render::ShadowCasting::On,
                                           translation_mat(20.0F, 0.0F, -5.0F))
                        .ok());
            REQUIRE(dev->end_frame().ok());
            const auto after = dev->stats();
            return std::tuple{read_target(*dev, target),
                              after.clusters_drawn - before.clusters_drawn,
                              after.clusters_culled - before.clusters_culled};
        };

        const auto [hzb_img, hzb_drawn, hzb_culled] = run(true);
        const auto [ref_img, ref_drawn, ref_culled] = run(false);
        CHECK(hzb_drawn == 2U);
        CHECK(hzb_culled == 0U);
        CHECK(ref_drawn == 2U);
        CHECK(ref_culled == 0U);
        const std::size_t center = ((std::size_t{24} * 65U) + 32U) * 4U;
        CHECK(hzb_img.pixels[center] > hzb_img.pixels[center + 2U]);
        CHECK(diff_bytes(hzb_img, ref_img) == 0U);
    }
}

TEST_CASE("SoftwareDevice preserves mixed transparent submission order") {
    const auto render_order = [](bool first_cluster, bool second_cluster) {
        auto dev = render::create_software_device();
        REQUIRE(dev != nullptr);
        const render::TextureId target = make_target(*dev, 65, 49);
        const render::MeshId quad_a = make_quad_mesh(*dev, 1.0F, 1.0F);
        const render::MeshId quad_b = make_quad_mesh(*dev, 1.0F, 1.0F);
        const QuadClusterMesh cluster_src(1.0F, 1.0F);
        const render::ClusterMeshId ca = dev->create_cluster_mesh(cluster_src.desc()).value();
        const render::ClusterMeshId cb = dev->create_cluster_mesh(cluster_src.desc()).value();
        const render::Material3D red =
            solid_material({1.0F, 0.0F, 0.0F, 0.5F}, render::Transparency::Alpha);
        const render::Material3D blue =
            solid_material({0.0F, 0.0F, 1.0F, 0.5F}, render::Transparency::Alpha);

        const render::Scene3D scene = base_scene();
        REQUIRE(
            dev->begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        if (first_cluster) {
            REQUIRE(dev->draw_cluster_mesh(ca, translation_mat(0.0F, 0.0F, -5.0F), red,
                                           default_view(49, false))
                        .ok());
        } else {
            REQUIRE(dev->draw_mesh(quad_a, translation_mat(0.0F, 0.0F, -5.0F), red).ok());
        }
        if (second_cluster) {
            REQUIRE(dev->draw_cluster_mesh(cb, translation_mat(0.0F, 0.0F, -5.0F), blue,
                                           default_view(49, false))
                        .ok());
        } else {
            REQUIRE(dev->draw_mesh(quad_b, translation_mat(0.0F, 0.0F, -5.0F), blue).ok());
        }
        REQUIRE(dev->end_frame().ok());
        return read_target(*dev, target);
    };

    const render::Image ref = render_order(false, false);
    const render::Image cluster_then_mesh = render_order(true, false);
    const render::Image mesh_then_cluster = render_order(false, true);
    CHECK(diff_bytes(cluster_then_mesh, ref) == 0U);
    CHECK(diff_bytes(mesh_then_cluster, ref) == 0U);
}

TEST_CASE("SoftwareDevice releases HZB history when active target is destroyed mid-frame") {
    auto dev = render::create_software_device();
    REQUIRE(dev != nullptr);
    const QuadClusterMesh cluster_src(1.0F, 1.0F);
    const render::ClusterMeshId cluster = dev->create_cluster_mesh(cluster_src.desc()).value();
    const render::Material3D red = solid_material({1.0F, 0.0F, 0.0F, 1.0F});

    for (int i = 0; i < 4; ++i) {
        const render::TextureId target = make_target(*dev, 65, 49);
        const render::Scene3D scene = base_scene();
        REQUIRE(
            dev->begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(dev->draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -5.0F), red,
                                       default_view(49, true))
                    .ok());
        dev->destroy_texture(target);
        REQUIRE(dev->end_frame().ok());
        CHECK(detail::software_hzb_history_count(*dev) == 0U);
    }
}

TEST_CASE("HZB handles near-plane equality, rounding sweep, and nonfinite depth inputs") {
    const render::Mat4 identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const std::array<float, 1> unit_depth{1.0F};
    std::vector<float> pyramid;
    const detail::HzbPyramidView unit_view{
        .data = unit_depth,
        .width = 1U,
        .height = 1U,
        .levels = detail::hzb_mip_levels(1U, 1U),
        .offsets = detail::hzb_level_offsets(1U, 1U),
    };
    const render::Mat4 near_eq{1,           0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0.209999993F,
                               0.209999993F};
    CHECK_FALSE(detail::hzb_aabb_occluded(identity, near_eq, {-0.1F, -0.1F, -0.1F},
                                          {0.1F, 0.1F, 0.1F}, unit_view));

    render::Mat4 sweep_mvp{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1.72F, 0, 0, 0, -1.02F, 1};
    std::uint32_t rejected = 0;
    for (int i = 0; i < 100; ++i) {
        const auto x = static_cast<float>(0.8 + (static_cast<double>(i) * 0.001));
        const float r = 0.125F;
        const float cz = x - r;
        const float high_z = (1.72F * x) + (-1.02F);
        const std::array<float, 1> sweep_depth{high_z};
        detail::build_hzb_cpu(sweep_depth, 1U, 1U, pyramid);
        const detail::HzbPyramidView sweep_view{
            .data = pyramid,
            .width = 1U,
            .height = 1U,
            .levels = detail::hzb_mip_levels(1U, 1U),
            .offsets = detail::hzb_level_offsets(1U, 1U),
        };
        if (detail::hzb_aabb_occluded(identity, sweep_mvp, {-r, -r, cz - r}, {r, r, cz + r},
                                      sweep_view)) {
            ++rejected;
        }
    }
    CHECK(rejected == 0U);

    render::Mat4 translated_sweep_mvp{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1.72F, 0, 0, 0, -137.24F, 1};
    std::uint32_t translated_rejected = 0;
    for (int i = 0; i < 100; ++i) {
        const auto x = static_cast<float>(80.0 + (static_cast<double>(i) * 0.001));
        const float r = 0.125F;
        const float cz = x - r;
        const float high_z = (1.72F * x) + (-137.24F);
        const std::array<float, 1> sweep_depth{high_z};
        detail::build_hzb_cpu(sweep_depth, 1U, 1U, pyramid);
        const detail::HzbPyramidView sweep_view{
            .data = pyramid,
            .width = 1U,
            .height = 1U,
            .levels = detail::hzb_mip_levels(1U, 1U),
            .offsets = detail::hzb_level_offsets(1U, 1U),
        };
        if (detail::hzb_aabb_occluded(identity, translated_sweep_mvp, {-r, -r, cz - r},
                                      {r, r, cz + r}, sweep_view)) {
            ++translated_rejected;
        }
    }
    CHECK(translated_rejected == 0U);

    const render::Mat4 translated_near_mvp{1, 0, 0,     0, 0, 1, 0,       0,
                                           0, 0, 1.72F, 0, 0, 0, -136.6F, 1};
    const float near_r = 0.125F;
    const float near_cz = 80.0F - near_r;
    CHECK(unit_view.data[0] == 1.0F);
    CHECK_FALSE(detail::hzb_aabb_occluded(identity, translated_near_mvp,
                                          {-near_r, -near_r, near_cz - near_r},
                                          {near_r, near_r, near_cz + near_r}, unit_view));

    const auto check_unit_depth = [&](const render::Mat4& model, const render::Mat4& vp,
                                      const std::array<float, 3>& low,
                                      const std::array<float, 3>& high, float d) {
        const std::array<float, 1> single{d};
        const detail::HzbPyramidView view{
            .data = single,
            .width = 1U,
            .height = 1U,
            .levels = detail::hzb_mip_levels(1U, 1U),
            .offsets = detail::hzb_level_offsets(1U, 1U),
        };
        return detail::hzb_aabb_occluded(model, vp, low, high, view);
    };

    const float s125 = std::ldexp(1.0F, -125);
    const render::Mat4 vp_s125_a{s125, 0, 0,    0, 0, s125, 0,           0,
                                 0,    0, s125, 0, 0, 0,    0.5F * s125, s125};
    const render::Mat4 vp_s125_b{s125, 0,    0, 0, 0, s125,         0,   0, 0,
                                 0,    s125, 0, 0, 0, 0.75F * s125, s125};
    std::uint32_t s125_rejected = 0U;
    s125_rejected += check_unit_depth(identity, vp_s125_a, {-0.125F, -0.125F, 0.0F},
                                      {0.125F, 0.125F, 0.25F}, 0.75F)
                         ? 1U
                         : 0U;
    s125_rejected += check_unit_depth(identity, vp_s125_a, {-0.125F, -0.125F, 0.0F},
                                      {0.125F, 0.125F, 0.25F}, 0.70F)
                         ? 1U
                         : 0U;
    s125_rejected += check_unit_depth(identity, vp_s125_b, {-0.125F, -0.125F, 0.0F},
                                      {0.125F, 0.125F, 0.25F}, 1.0F)
                         ? 1U
                         : 0U;
    s125_rejected += check_unit_depth(identity, vp_s125_b, {-0.125F, -0.125F, 0.0F},
                                      {0.125F, 0.125F, 0.25F}, 0.95F)
                         ? 1U
                         : 0U;
    CHECK(s125_rejected == 0U);

    const float s120 = std::ldexp(1.0F, -120);
    const render::Mat4 vp_s120_a{s120,          0, 0, 0, 0,    s120, 0, 0, 0, 0,
                                 s120 / 128.0F, 0, 0, 0, 0.0F, s120};
    const render::Mat4 vp_s120_b{
        s120, 0, 0, 0, 0, s120, 0, 0, 0, 0, s120 / 128.0F, 0, 0, 0, 0.375F * s120, s120};
    std::uint32_t s120_rejected = 0U;
    s120_rejected += check_unit_depth(identity, vp_s120_a, {-0.125F, -0.125F, 79.75F},
                                      {0.125F, 0.125F, 80.0F}, 0.625F)
                         ? 1U
                         : 0U;
    s120_rejected += check_unit_depth(identity, vp_s120_b, {-0.125F, -0.125F, 79.75F},
                                      {0.125F, 0.125F, 80.0F}, 1.0F)
                         ? 1U
                         : 0U;
    CHECK(s120_rejected == 0U);

    const auto scaled_identity = [](float s) {
        return render::Mat4{s, 0, 0, 0, 0, s, 0, 0, 0, 0, s, 0, 0, 0, 0, s};
    };
    const float s127 = std::ldexp(1.0F, 127);
    const std::array<float, 3> large_scales{0x1.00008p126F, 0x1.8p126F, s127};
    for (const float scale : large_scales) {
        CAPTURE(scale);
        CHECK_FALSE(check_unit_depth(identity, scaled_identity(scale), {-0.125F, -0.125F, 0.5F},
                                     {0.125F, 0.125F, 0.75F}, 0.5625F));
    }
    CHECK_FALSE(check_unit_depth(scaled_identity(std::ldexp(1.0F, 63)),
                                 scaled_identity(std::ldexp(1.0F, 64)), {-0.125F, -0.125F, 0.5F},
                                 {0.125F, 0.125F, 0.75F}, 0.5625F));
    const render::Mat4 vp_s127 = scaled_identity(s127);
    for (const float high_z : {0.25F, 0.5F, 0.75F, 0.875F}) {
        CAPTURE(high_z);
        const std::array<float, 3> low{-0.125F, -0.125F, high_z - 0.25F};
        const std::array<float, 3> high{0.125F, 0.125F, high_z};
        CHECK_FALSE(check_unit_depth(identity, vp_s127, low, high, high_z));
        CHECK_FALSE(check_unit_depth(identity, vp_s127, low, high, high_z - 0.125F));
    }

    CHECK(check_unit_depth(identity, identity, {-0.1F, -0.1F, 0.2F}, {0.1F, 0.1F, 0.4F}, 0.8F));

    constexpr std::uint32_t kW = 65;
    constexpr std::uint32_t kH = 49;
    for (const float bad :
         {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
          -std::numeric_limits<float>::infinity()}) {
        CAPTURE(bad);
        std::vector<float> depth(std::size_t{kW} * kH, 0.8F);
        const std::size_t mid = (std::size_t{kH / 2U} * kW) + (kW / 2U);
        depth[mid] = bad;
        detail::build_hzb_cpu(depth, kW, kH, pyramid);
        const detail::HzbPyramidView bad_view{
            .data = pyramid,
            .width = kW,
            .height = kH,
            .levels = detail::hzb_mip_levels(kW, kH),
            .offsets = detail::hzb_level_offsets(kW, kH),
        };
        CHECK(pyramid[mid] == 0.0F);
        CHECK(pyramid[bad_view.offsets.at(bad_view.levels - 1U)] == 0.0F);
        CHECK_FALSE(detail::hzb_aabb_occluded(identity, identity, {-0.1F, -0.1F, 0.2F},
                                              {0.1F, 0.1F, 0.4F}, bad_view));
    }
}

TEST_CASE("SoftwareDevice preserves primitive order when one cluster mesh splits across passes") {
    struct TwoClusterCoplanarMesh {
        std::vector<render::Vertex3D> vertices;
        std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        std::vector<render::ClusterGroupDesc> groups;
        std::vector<render::ClusterDesc> clusters;

        TwoClusterCoplanarMesh() {
            const float r0 = std::sqrt(2.0F);
            const float r1 = std::sqrt((2.3F * 2.3F) + (2.3F * 2.3F));
            vertices = {
                {.position = {-1.0F, -1.0F, 0.0F},
                 .normal = {0.0F, 0.0F, 1.0F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {0.0F, 0.0F},
                 .rgba = {255, 0, 0, 255}},
                {.position = {1.0F, -1.0F, 0.0F},
                 .normal = {0.0F, 0.0F, 1.0F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {1.0F, 0.0F},
                 .rgba = {255, 0, 0, 255}},
                {.position = {1.0F, 1.0F, 0.0F},
                 .normal = {0.0F, 0.0F, 1.0F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {1.0F, 1.0F},
                 .rgba = {255, 0, 0, 255}},
                {.position = {-1.0F, 1.0F, 0.0F},
                 .normal = {0.0F, 0.0F, 1.0F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {0.0F, 1.0F},
                 .rgba = {255, 0, 0, 255}},
                {.position = {-2.3F, -2.3F, 0.0F},
                 .normal = {0.8F, 0.0F, 0.6F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {0.0F, 0.0F},
                 .rgba = {0, 0, 255, 255}},
                {.position = {2.3F, -2.3F, 0.0F},
                 .normal = {0.8F, 0.0F, 0.6F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {1.0F, 0.0F},
                 .rgba = {0, 0, 255, 255}},
                {.position = {2.3F, 2.3F, 0.0F},
                 .normal = {0.8F, 0.0F, 0.6F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {1.0F, 1.0F},
                 .rgba = {0, 0, 255, 255}},
                {.position = {-2.3F, 2.3F, 0.0F},
                 .normal = {0.8F, 0.0F, 0.6F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {0.0F, 1.0F},
                 .rgba = {0, 0, 255, 255}},
            };
            groups = {{.center = {0.0F, 0.0F, 0.0F},
                       .radius = r1,
                       .error = std::numeric_limits<float>::max()}};
            clusters = {{.first_index = 0,
                         .index_count = 6,
                         .center = {0.0F, 0.0F, 0.0F},
                         .radius = r0,
                         .cone_apex = {0.0F, 0.0F, 0.0F},
                         .cone_axis = {0.0F, 0.0F, -1.0F},
                         .cone_cutoff = 1.0F,
                         .refined = -1,
                         .group = 0},
                        {.first_index = 6,
                         .index_count = 6,
                         .center = {0.0F, 0.0F, 0.0F},
                         .radius = r1,
                         .cone_apex = {0.0F, 0.0F, 0.0F},
                         .cone_axis = {0.0F, 0.0F, -1.0F},
                         .cone_cutoff = 1.0F,
                         .refined = -1,
                         .group = 0}};
        }

        [[nodiscard]] render::ClusterMeshDesc desc() const {
            return {
                .vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
        }
    };

    for (const bool use_taa : {false, true}) {
        CAPTURE(use_taa);
        const auto run = [&](bool culling) {
            auto dev = render::create_software_device();
            REQUIRE(dev != nullptr);
            const render::TextureId target = make_target(*dev, 65, 49);
            const render::MeshId wall = make_quad_mesh(*dev, 6.0F, 6.0F);
            const TwoClusterCoplanarMesh mesh_src;
            const render::ClusterMeshId cluster = dev->create_cluster_mesh(mesh_src.desc()).value();
            const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.2F, 1.0F});
            render::Material3D mesh_mat = solid_material({1.0F, 1.0F, 1.0F, 1.0F});
            mesh_mat.vertex_color_use_as_albedo = true;

            render::Scene3D scene = base_scene();
            scene.use_taa = use_taa;
            REQUIRE(dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            REQUIRE(dev->draw_mesh(wall, translation_mat(0.0F, 0.0F, -2.0F), wall_mat).ok());
            REQUIRE(dev->draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -5.0F), mesh_mat,
                                           default_view(49, culling), 1U,
                                           render::ShadowCasting::Off)
                        .ok());
            REQUIRE(dev->end_frame().ok());

            const auto before = dev->stats();
            REQUIRE(dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            REQUIRE(dev->draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -5.0F), mesh_mat,
                                           default_view(49, culling), 1U,
                                           render::ShadowCasting::Off,
                                           translation_mat(0.0F, 0.0F, -5.0F))
                        .ok());
            REQUIRE(dev->end_frame().ok());
            const auto after = dev->stats();
            return std::tuple{read_target(*dev, target),
                              after.clusters_drawn - before.clusters_drawn,
                              after.clusters_culled - before.clusters_culled};
        };

        const auto [hzb_img, hzb_drawn, hzb_culled] = run(true);
        const auto [ref_img, ref_drawn, ref_culled] = run(false);
        CHECK(hzb_drawn == 2U);
        CHECK(hzb_culled == 0U);
        CHECK(ref_drawn == 2U);
        CHECK(ref_culled == 0U);
        const std::size_t center = ((std::size_t{24} * 65U) + 32U) * 4U;
        CHECK(hzb_img.pixels[center] > hzb_img.pixels[center + 2U]);
        CHECK(diff_bytes(hzb_img, ref_img) == 0U);
    }
}

TEST_CASE("SoftwareDevice does not let far-plane ties overwrite cleared depth pixels") {
    for (const bool use_taa : {false, true}) {
        CAPTURE(use_taa);
        const auto run = [&](bool culling) {
            auto dev = render::create_software_device();
            REQUIRE(dev != nullptr);
            const render::TextureId target = make_target(*dev, 65, 49);
            const render::MeshId wall = make_quad_mesh(*dev, 8.0F, 8.0F);
            const render::MeshId far_quad = make_quad_mesh(*dev, 1.0F, 1.0F);
            const QuadClusterMesh cluster_src(1.0F, 1.0F);
            const render::ClusterMeshId red_cluster =
                dev->create_cluster_mesh(cluster_src.desc()).value();
            const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.2F, 1.0F});
            const render::Material3D red = solid_material({1.0F, 0.0F, 0.0F, 1.0F});
            const render::Material3D blue = solid_material({0.0F, 0.0F, 1.0F, 1.0F});

            render::Scene3D scene = base_scene();
            scene.projection = render::orthogonal(8.0F, 1.0F, 1.0F, 9.0F);
            scene.use_taa = use_taa;
            REQUIRE(dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            REQUIRE(dev->draw_mesh(wall, translation_mat(0.0F, 0.0F, -2.0F), wall_mat).ok());
            REQUIRE(dev->draw_cluster_mesh(red_cluster, translation_mat(0.0F, 0.0F, -5.0F), red,
                                           default_view(49, culling))
                        .ok());
            REQUIRE(dev->draw_mesh(far_quad, translation_mat(1.5F, 0.0F, -9.0F), blue).ok());
            REQUIRE(dev->end_frame().ok());

            const auto before = dev->stats();
            REQUIRE(dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            REQUIRE(dev->draw_cluster_mesh(red_cluster, translation_mat(0.0F, 0.0F, -5.0F), red,
                                           default_view(49, culling), 1U, render::ShadowCasting::On,
                                           translation_mat(0.0F, 0.0F, -5.0F))
                        .ok());
            REQUIRE(dev->draw_mesh(far_quad, translation_mat(2.5F, 0.0F, -9.0F), blue, 1U,
                                   render::ShadowCasting::On, translation_mat(1.5F, 0.0F, -9.0F))
                        .ok());
            REQUIRE(dev->end_frame().ok());
            const auto after = dev->stats();
            return std::tuple{read_target(*dev, target),
                              after.clusters_drawn - before.clusters_drawn,
                              after.clusters_culled - before.clusters_culled};
        };

        const auto [hzb_img, hzb_drawn, hzb_culled] = run(true);
        const auto [ref_img, ref_drawn, ref_culled] = run(false);
        CHECK(hzb_drawn == 1U);
        CHECK(hzb_culled == 0U);
        CHECK(ref_drawn == 1U);
        CHECK(ref_culled == 0U);
        CHECK(diff_bytes(hzb_img, ref_img) == 0U);
    }
}

TEST_CASE("SoftwareDevice preserves staged world-space rounding ties under HZB culling") {
    const auto make_offset_quad = [](float half_size, float local_z, float radius) {
        QuadClusterMesh mesh(half_size, half_size);
        for (render::Vertex3D& v : mesh.vertices) {
            v.position[2] = local_z;
        }
        mesh.groups[0].center = {0.0F, 0.0F, local_z};
        mesh.groups[0].radius = radius;
        mesh.clusters[0].center = {0.0F, 0.0F, local_z};
        mesh.clusters[0].radius = radius;
        return mesh;
    };

    const render::Mat4 red_model{1, 0, 0, 0,       0, 1, 0, 0, 0, 0, std::ldexp(1.0F, -18),
                                 0, 0, 0, 1019.0F, 1};
    const render::Mat4 blue_model = translation_mat(0.0F, 0.0F, std::nextafter(1019.0F, 1024.0F));
    const render::Mat4 wall_model = translation_mat(0.0F, 0.0F, 1022.0F);

    for (const float local_z : {12.875F, 9.0F}) {
        CAPTURE(local_z);
        for (const bool use_taa : {false, true}) {
            CAPTURE(use_taa);
            const auto run = [&](bool culling, bool keep_wall) {
                auto dev = render::create_software_device();
                REQUIRE(dev != nullptr);
                const render::TextureId target = make_target(*dev, 65, 49);
                const render::MeshId wall = make_quad_mesh(*dev, 8.0F, 8.0F);
                const QuadClusterMesh red_src = make_offset_quad(1.0F, local_z, 1.5F);
                const QuadClusterMesh blue_src(8.0F, 8.0F);
                const render::ClusterMeshId red_cluster =
                    dev->create_cluster_mesh(red_src.desc()).value();
                const render::ClusterMeshId blue_cluster =
                    dev->create_cluster_mesh(blue_src.desc()).value();
                const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.2F, 1.0F});
                const render::Material3D red = solid_material({1.0F, 0.0F, 0.0F, 1.0F});
                const render::Material3D blue = solid_material({0.0F, 0.0F, 1.0F, 1.0F});

                render::Scene3D scene = base_scene();
                scene.projection = render::orthogonal(8.0F, 1.0F, 1.0F, 9.0F);
                scene.camera = translation_mat(0.0F, 0.0F, -1024.0F);
                scene.use_taa = use_taa;
                render::ClusterDrawView view = default_view(49, culling);
                view.camera = {0.0F, 0.0F, 1024.0F};
                view.near = 1.0F;

                REQUIRE(
                    dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
                REQUIRE(dev->draw_mesh(wall, wall_model, wall_mat, 1U, render::ShadowCasting::Off)
                            .ok());
                REQUIRE(dev->draw_cluster_mesh(red_cluster, red_model, red, view, 1U,
                                               render::ShadowCasting::Off, red_model)
                            .ok());
                REQUIRE(dev->draw_cluster_mesh(blue_cluster, blue_model, blue, view, 1U,
                                               render::ShadowCasting::Off, blue_model)
                            .ok());
                REQUIRE(dev->end_frame().ok());

                const auto before = dev->stats();
                REQUIRE(
                    dev->begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
                if (keep_wall) {
                    REQUIRE(
                        dev->draw_mesh(wall, wall_model, wall_mat, 1U, render::ShadowCasting::Off)
                            .ok());
                }
                REQUIRE(dev->draw_cluster_mesh(red_cluster, red_model, red, view, 1U,
                                               render::ShadowCasting::Off, red_model)
                            .ok());
                REQUIRE(dev->draw_cluster_mesh(blue_cluster, blue_model, blue, view, 1U,
                                               render::ShadowCasting::Off, blue_model)
                            .ok());
                REQUIRE(dev->end_frame().ok());
                const auto after = dev->stats();
                return std::tuple{read_target(*dev, target),
                                  after.clusters_drawn - before.clusters_drawn,
                                  after.clusters_culled - before.clusters_culled};
            };

            const auto [hzb_img, hzb_drawn, hzb_culled] = run(true, false);
            const auto [ref_img, ref_drawn, ref_culled] = run(false, false);
            CHECK(hzb_drawn == 2U);
            CHECK(hzb_culled == 0U);
            CHECK(ref_drawn == 2U);
            CHECK(ref_culled == 0U);
            const std::size_t center = ((std::size_t{24} * 65U) + 32U) * 4U;
            CHECK(hzb_img.pixels[center] > hzb_img.pixels[center + 2U]);
            CHECK(diff_bytes(hzb_img, ref_img) == 0U);

            const auto [occ_img, occ_drawn, occ_culled] = run(true, true);
            const auto [occ_ref, occ_ref_drawn, occ_ref_culled] = run(false, true);
            (void)occ_ref_drawn;
            (void)occ_ref_culled;
            CHECK(occ_drawn == 1U);
            CHECK(occ_culled == 1U);
            CHECK(diff_bytes(occ_img, occ_ref) == 0U);
        }
    }
}

namespace {

std::size_t pixel_diffs_within(const render::Image& a, const render::Image& b, int tol = 1) {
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

render::Image render_hzb_frame(
    render::RenderDevice& dev, render::TextureId target, const render::Scene3D& scene,
    render::MeshId wall, const render::Mat4& wall_model, render::ClusterMeshId back_cluster,
    const render::Mat4& back_model, const std::optional<render::Mat4>& back_prev,
    const render::Material3D& back_mat, const render::ClusterDrawView& view,
    render::ShadowCasting back_shadows = render::ShadowCasting::Off, bool draw_wall = true) {
    const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.2F, 1.0F});
    REQUIRE(dev.begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
    if (draw_wall) {
        REQUIRE(dev.draw_mesh(wall, wall_model, wall_mat, 1U, render::ShadowCasting::Off).ok());
    }
    REQUIRE(
        dev.draw_cluster_mesh(back_cluster, back_model, back_mat, view, 1U, back_shadows, back_prev)
            .ok());
    REQUIRE(dev.end_frame().ok());
    return read_target(dev, target);
}

}

TEST_CASE("an empty Compatibility frame forgets the previous occlusion pyramid") {
    auto device = slash::test::gpu_device();
    if (!device) {
        return;
    }
    const auto wall = make_quad_mesh(*device, 4.0F, 4.0F);
    const QuadClusterMesh source(0.8F, 0.8F);
    const auto mesh = device->create_cluster_mesh(source.desc());
    REQUIRE(mesh.ok());
    const auto scene = base_scene(render::RenderMethod::Compatibility);
    const auto model = translation_mat(0, 0, -6);
    const auto draw = [&](render::TextureId target, float x) {
        return render_hzb_frame(*device, target, scene, wall, translation_mat(x, 0, -2),
                                mesh.value(), model, model, solid_material({0.9F, 0.1F, 0.1F, 1}),
                                default_view(49, true));
    };
    const auto old = make_target(*device, 65, 49);
    const auto fresh = make_target(*device, 65, 49);
    (void)draw(old, 0);
    const auto initial = device->stats().graph_passes;
    (void)draw(old, 0);
    if (device->backend() == render::Backend::Metal) {
        REQUIRE(device->stats().graph_passes > initial);
    }
    REQUIRE(device->begin_frame({.target = old, .clear = {}, .scene = scene}).ok());
    REQUIRE(device->end_frame().ok());
    const auto resumed = draw(old, 10);
    const auto resumed_passes = device->stats().graph_passes;
    const auto reference = draw(fresh, 10);
    CHECK(resumed_passes == device->stats().graph_passes);
    CHECK(resumed.pixels == reference.pixels);
    device->destroy_texture(fresh);
    device->destroy_texture(old);
    device->destroy_cluster_mesh(mesh.value());
    device->destroy_mesh(wall);
}

TEST_CASE("Two-pass HZB occlusion and Pass 2 disocclusion match no-HZB across backends") {
    const QuadClusterMesh back_src(0.8F, 0.8F);
    const render::Material3D back_mat = solid_material({0.9F, 0.1F, 0.1F, 1.0F});
    const render::Mat4 wall_model = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 wall_moved = translation_mat(10.0F, 0.0F, -2.0F);
    const render::Mat4 back_model = translation_mat(0.0F, 0.0F, -6.0F);

    bool saw_software = false;
    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        CAPTURE(render::backend_name(backend));
        if (backend == render::Backend::Software) {
            saw_software = true;
        }
        auto wall_made = device->create_mesh(QuadClusterMesh(4.0F, 4.0F).vertices,
                                             QuadClusterMesh(4.0F, 4.0F).indices);
        auto back_made = device->create_cluster_mesh(back_src.desc());
        REQUIRE(wall_made.ok());
        REQUIRE(back_made.ok());

        for (const auto& [use_taa, pre_opaque] : {std::pair{false, false}, std::pair{true, false},
                                                  std::pair{false, true}, std::pair{true, true}}) {
            CAPTURE(pre_opaque);
            CAPTURE(use_taa);
            render::Scene3D scene = base_scene();
            scene.use_taa = use_taa;
            if (pre_opaque) {
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PreOpaque,
                                             .layer_mask = 2U,
                                             .clear_output = true,
                                             .clear_color = {0.0F, 0.0F, 0.5F, 1.0F},
                                             .depth_test = false,
                                             .depth_write = false});
            }
            const render::TextureId t_hzb = make_target(*device, 65, 49);
            const render::TextureId t_ref = make_target(*device, 65, 49);
            const render::ClusterDrawView v_hzb = default_view(49, true);
            const render::ClusterDrawView v_ref = default_view(49, false);

            (void)render_hzb_frame(*device, t_hzb, scene, wall_made.value(), wall_model,
                                   back_made.value(), back_model, back_model, back_mat, v_hzb);
            (void)render_hzb_frame(*device, t_ref, scene, wall_made.value(), wall_model,
                                   back_made.value(), back_model, back_model, back_mat, v_ref);

            const render::Image occ_hzb =
                render_hzb_frame(*device, t_hzb, scene, wall_made.value(), wall_model,
                                 back_made.value(), back_model, back_model, back_mat, v_hzb);
            const render::Image occ_ref =
                render_hzb_frame(*device, t_ref, scene, wall_made.value(), wall_model,
                                 back_made.value(), back_model, back_model, back_mat, v_ref);
            CHECK(pixel_diffs_within(occ_hzb, occ_ref, 0) == 0U);

            const render::Image dis_hzb =
                render_hzb_frame(*device, t_hzb, scene, wall_made.value(), wall_moved,
                                 back_made.value(), back_model, back_model, back_mat, v_hzb);
            const render::Image dis_ref =
                render_hzb_frame(*device, t_ref, scene, wall_made.value(), wall_moved,
                                 back_made.value(), back_model, back_model, back_mat, v_ref);
            const std::size_t center = ((std::size_t{24} * 65U) + 32U) * 4U;
            CHECK(dis_hzb.pixels[center] > 100U);
            if (pre_opaque) {
                CHECK(dis_hzb.pixels[2] > 32U);
            }
            CHECK(pixel_diffs_within(dis_hzb, dis_ref, 0) == 0U);

            device->destroy_texture(t_hzb);
            device->destroy_texture(t_ref);
        }

        device->destroy_cluster_mesh(back_made.value());
        device->destroy_mesh(wall_made.value());
    }
    CHECK(saw_software);
}

TEST_CASE("Two-pass HZB rescues moving cluster using previous transform across backends") {
    const QuadClusterMesh back_src(0.8F, 0.8F);
    const render::Material3D back_mat = solid_material({0.1F, 0.9F, 0.2F, 1.0F});
    const render::Mat4 wall_model = translation_mat(-1.5F, 0.0F, -2.0F);
    const render::Mat4 start_pos = translation_mat(-1.5F, 0.0F, -6.0F);
    const render::Mat4 end_pos = translation_mat(2.5F, 0.0F, -6.0F);

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto wall_made = device->create_mesh(QuadClusterMesh(2.0F, 4.0F).vertices,
                                             QuadClusterMesh(2.0F, 4.0F).indices);
        auto back_made = device->create_cluster_mesh(back_src.desc());
        REQUIRE(wall_made.ok());
        REQUIRE(back_made.ok());

        const render::TextureId t_hzb = make_target(*device, 65, 49);
        const render::TextureId t_ref = make_target(*device, 65, 49);
        const render::Scene3D scene = base_scene();
        const render::ClusterDrawView v_hzb = default_view(49, true);
        const render::ClusterDrawView v_ref = default_view(49, false);

        (void)render_hzb_frame(*device, t_hzb, scene, wall_made.value(), wall_model,
                               back_made.value(), start_pos, start_pos, back_mat, v_hzb);
        (void)render_hzb_frame(*device, t_ref, scene, wall_made.value(), wall_model,
                               back_made.value(), start_pos, start_pos, back_mat, v_ref);

        const render::Image moved_hzb =
            render_hzb_frame(*device, t_hzb, scene, wall_made.value(), wall_model,
                             back_made.value(), end_pos, start_pos, back_mat, v_hzb);
        const render::Image moved_ref =
            render_hzb_frame(*device, t_ref, scene, wall_made.value(), wall_model,
                             back_made.value(), end_pos, start_pos, back_mat, v_ref);
        CHECK(pixel_diffs_within(moved_hzb, moved_ref, 0) == 0U);
        bool saw_green = false;
        for (std::size_t i = 0; i < moved_hzb.pixels.size(); i += 4U) {
            if (moved_hzb.pixels[i + 1U] > 100U && moved_hzb.pixels[i] < 40U) {
                saw_green = true;
                break;
            }
        }
        CHECK(saw_green);

        device->destroy_texture(t_hzb);
        device->destroy_texture(t_ref);
        device->destroy_cluster_mesh(back_made.value());
        device->destroy_mesh(wall_made.value());
    }
}

TEST_CASE("Two-pass HZB matches no-HZB under FSR2 and FSR3 jitter across backends") {
    const QuadClusterMesh back_src(0.8F, 0.8F);
    const render::Material3D back_mat = solid_material({0.2F, 0.4F, 0.95F, 1.0F});
    const render::Mat4 wall_model = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 back_model = translation_mat(0.0F, 0.0F, -6.0F);

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto wall_made = device->create_mesh(QuadClusterMesh(4.0F, 4.0F).vertices,
                                             QuadClusterMesh(4.0F, 4.0F).indices);
        auto back_made = device->create_cluster_mesh(back_src.desc());
        REQUIRE(wall_made.ok());
        REQUIRE(back_made.ok());

        for (const bool use_fsr3 : {false, true}) {
            CAPTURE(use_fsr3);
            render::Scene3D scene = base_scene();
            scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.0F, .fsr3 = use_fsr3};
            const render::TextureId t_hzb = make_target(*device, 96, 64);
            const render::TextureId t_ref = make_target(*device, 96, 64);
            const render::ClusterDrawView v_hzb = default_view(32, true);
            const render::ClusterDrawView v_ref = default_view(32, false);

            for (int frame = 0; frame < 3; ++frame) {
                const bool show_wall = frame < 2;
                const render::Image hzb_img = render_hzb_frame(
                    *device, t_hzb, scene, wall_made.value(), wall_model, back_made.value(),
                    back_model, back_model, back_mat, v_hzb, render::ShadowCasting::Off, show_wall);
                const render::Image ref_img = render_hzb_frame(
                    *device, t_ref, scene, wall_made.value(), wall_model, back_made.value(),
                    back_model, back_model, back_mat, v_ref, render::ShadowCasting::Off, show_wall);
                CHECK(pixel_diffs_within(hzb_img, ref_img, 0) == 0U);
            }

            device->destroy_texture(t_hzb);
            device->destroy_texture(t_ref);
        }

        device->destroy_cluster_mesh(back_made.value());
        device->destroy_mesh(wall_made.value());
    }
}

TEST_CASE("Two-pass HZB preserves shadows, excludes alpha, and isolates targets across backends") {
    const QuadClusterMesh back_src(0.8F, 0.8F);
    const render::Material3D alpha_mat =
        solid_material({0.9F, 0.9F, 0.1F, 0.5F}, render::Transparency::Alpha);
    const render::Material3D opaque_mat = solid_material({0.8F, 0.2F, 0.2F, 1.0F});
    const render::Mat4 wall_model = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 back_model = translation_mat(0.0F, 0.0F, -6.0F);

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto wall_made = device->create_mesh(QuadClusterMesh(4.0F, 4.0F).vertices,
                                             QuadClusterMesh(4.0F, 4.0F).indices);
        auto floor_made = device->create_mesh(QuadClusterMesh(10.0F, 10.0F).vertices,
                                              QuadClusterMesh(10.0F, 10.0F).indices);
        auto back_made = device->create_cluster_mesh(back_src.desc());
        REQUIRE(wall_made.ok());
        REQUIRE(floor_made.ok());
        REQUIRE(back_made.ok());

        render::Scene3D scene = base_scene();
        scene.projection = render::perspective(60.0F, 1.0F, 0.5F, 50.0F);
        const render::TextureId t_alpha = make_target(*device, 65, 49);
        const render::TextureId t_alpha_ref = make_target(*device, 65, 49);
        const render::ClusterDrawView v_hzb = default_view(49, true);
        const render::ClusterDrawView v_ref = default_view(49, false);

        (void)render_hzb_frame(*device, t_alpha, scene, wall_made.value(), wall_model,
                               back_made.value(), back_model, back_model, opaque_mat, v_hzb);
        (void)render_hzb_frame(*device, t_alpha_ref, scene, wall_made.value(), wall_model,
                               back_made.value(), back_model, back_model, opaque_mat, v_ref);
        const render::Image alpha_hzb = render_hzb_frame(
            *device, t_alpha, scene, wall_made.value(), wall_model, back_made.value(), back_model,
            back_model, alpha_mat, v_hzb, render::ShadowCasting::Off, false);
        const render::Image alpha_ref = render_hzb_frame(
            *device, t_alpha_ref, scene, wall_made.value(), wall_model, back_made.value(),
            back_model, back_model, alpha_mat, v_ref, render::ShadowCasting::Off, false);
        CHECK(pixel_diffs_within(alpha_hzb, alpha_ref, 0) == 0U);

        const render::TextureId t_mid = make_target(*device, 64, 64);
        REQUIRE(device->begin_frame({.target = t_mid, .clear = {}, .scene = scene}).ok());
        REQUIRE(device
                    ->draw_cluster_mesh(back_made.value(), back_model, opaque_mat, v_hzb, 1U,
                                        render::ShadowCasting::Off, back_model)
                    .ok());
        device->destroy_texture(t_mid);
        REQUIRE(device->end_frame().ok());

        const render::TextureId t_shadow = make_target(*device, 64, 64);
        const render::TextureId t_shadow_ref = make_target(*device, 64, 64);
        const render::TextureId t_shadow_off = make_target(*device, 64, 64);
        const std::vector<render::Vertex3D> floor_v{
            {.position = {-8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
            {.position = {8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
            {.position = {-8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
            {.position = {8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        };
        const std::vector<std::uint32_t> floor_i{0, 1, 2, 1, 3, 2};
        const std::vector<render::Vertex3D> cube_v{
            {.position = {-0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        };
        const std::vector<std::uint32_t> cube_i{
            0, 1, 2, 0, 2, 3, 5, 4, 7, 5, 7, 6, 4, 0, 3, 4, 3, 7,
            1, 5, 6, 1, 6, 2, 3, 2, 6, 3, 6, 7, 4, 5, 1, 4, 1, 0,
        };
        const std::vector<render::ClusterGroupDesc> cube_g{{
            .center = {0.0F, 0.0F, 0.0F},
            .radius = 0.87F,
            .error = std::numeric_limits<float>::max(),
        }};
        const std::vector<render::ClusterDesc> cube_c{{
            .first_index = 0,
            .index_count = 36,
            .center = {0.0F, 0.0F, 0.0F},
            .radius = 0.87F,
            .cone_apex = {0.0F, 0.0F, 0.0F},
            .cone_axis = {0.0F, 0.0F, -1.0F},
            .cone_cutoff = 1.0F,
            .refined = -1,
            .group = 0,
        }};
        auto sh_floor = device->create_mesh(floor_v, floor_i);
        auto sh_blocker = device->create_mesh(QuadClusterMesh(1.15F, 1.15F).vertices,
                                              QuadClusterMesh(1.15F, 1.15F).indices);
        auto sh_caster = device->create_cluster_mesh(
            {.vertices = cube_v, .indices = cube_i, .groups = cube_g, .clusters = cube_c});
        REQUIRE(sh_floor.ok());
        REQUIRE(sh_blocker.ok());
        REQUIRE(sh_caster.ok());
        const render::Mat4 cam =
            render::look_at({0.0F, 6.0F, 6.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        const render::Mat4 proj = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
        const render::Mat4 blocker_xf{
            cam[0],
            cam[4],
            cam[8],
            0.0F,
            cam[1],
            cam[5],
            cam[9],
            0.0F,
            cam[2],
            cam[6],
            cam[10],
            0.0F,
            -((cam[0] * cam[12]) + (cam[1] * cam[13]) + (cam[2] * cam[14])),
            -((cam[4] * cam[12]) + (cam[5] * cam[13]) + (cam[6] * cam[14])),
            -((cam[8] * cam[12]) + (cam[9] * cam[13]) + (cam[10] * cam[14])),
            1.0F};
        render::Scene3D shadow_scene;
        shadow_scene.method = render::RenderMethod::ForwardPlus;
        shadow_scene.camera = cam;
        shadow_scene.projection = proj;
        shadow_scene.ambient = {0.2F, 0.2F, 0.2F};
        render::Light3D sun;
        sun.type = render::LightType::Directional;
        sun.direction = {-1.0F, -0.4F, -0.1F};
        sun.energy = 2.5F;
        sun.shadow = true;
        shadow_scene.lights.push_back(sun);
        render::Material3D floor_mat;
        floor_mat.albedo = {0.8F, 0.8F, 0.8F, 1.0F};
        floor_mat.cull = render::CullMode::Back;
        const render::Material3D blocker_mat = solid_material({0.2F, 0.4F, 0.7F, 1.0F});
        const render::Material3D caster_mat = solid_material({0.8F, 0.1F, 0.1F, 1.0F});
        render::ClusterDrawView sv_hzb;
        sv_hzb.camera = {0.0F, 6.0F, 6.0F};
        sv_hzb.projection = proj[5];
        sv_hzb.height = 64.0F;
        sv_hzb.near = 0.05F;
        sv_hzb.threshold = 1.0F;
        sv_hzb.scale = 1.0F;
        sv_hzb.plane_count = 0;
        sv_hzb.cull_back_faces = false;
        sv_hzb.enable_culling = true;
        render::ClusterDrawView sv_ref = sv_hzb;
        sv_ref.enable_culling = false;
        const render::Mat4 id_tf = translation_mat(0.0F, 0.0F, 0.0F);
        const render::Mat4 blk_tf = mul(blocker_xf, translation_mat(0.0F, 0.0F, -4.0F));
        const auto run_shadow = [&](render::TextureId tgt, const render::ClusterDrawView& sv,
                                    render::ShadowCasting casting) {
            REQUIRE(device->begin_frame({.target = tgt, .clear = {}, .scene = shadow_scene}).ok());
            REQUIRE(
                device
                    ->draw_mesh(sh_floor.value(), id_tf, floor_mat, 1U, render::ShadowCasting::Off)
                    .ok());
            REQUIRE(device
                        ->draw_mesh(sh_blocker.value(), blk_tf, blocker_mat, 1U,
                                    render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device
                        ->draw_cluster_mesh(sh_caster.value(), id_tf, caster_mat, sv, 1U, casting,
                                            id_tf)
                        .ok());
            REQUIRE(device->end_frame().ok());
            return read_target(*device, tgt);
        };
        (void)run_shadow(t_shadow, sv_hzb, render::ShadowCasting::On);
        (void)run_shadow(t_shadow_ref, sv_ref, render::ShadowCasting::On);
        const render::Image sh_hzb = run_shadow(t_shadow, sv_hzb, render::ShadowCasting::On);
        const render::Image sh_ref = run_shadow(t_shadow_ref, sv_ref, render::ShadowCasting::On);
        const render::Image sh_off = run_shadow(t_shadow_off, sv_ref, render::ShadowCasting::Off);
        CHECK(pixel_diffs_within(sh_hzb, sh_ref, 0) == 0U);
        CHECK(pixel_diffs_within(sh_hzb, sh_off, 2) > 4U);

        device->destroy_cluster_mesh(sh_caster.value());
        device->destroy_mesh(sh_blocker.value());
        device->destroy_mesh(sh_floor.value());

        device->destroy_texture(t_alpha);
        device->destroy_texture(t_alpha_ref);
        device->destroy_texture(t_shadow);
        device->destroy_texture(t_shadow_ref);
        device->destroy_texture(t_shadow_off);
        device->destroy_cluster_mesh(back_made.value());
        device->destroy_mesh(floor_made.value());
        device->destroy_mesh(wall_made.value());
    }
}

TEST_CASE("Two-pass HZB handles resize and probe capture isolation across backends") {
    const QuadClusterMesh back_src(0.8F, 0.8F);
    const render::Material3D back_mat = solid_material({0.8F, 0.3F, 0.9F, 1.0F});
    const render::Mat4 wall_model = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 back_model = translation_mat(0.0F, 0.0F, -6.0F);

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto wall_made = device->create_mesh(QuadClusterMesh(4.0F, 4.0F).vertices,
                                             QuadClusterMesh(4.0F, 4.0F).indices);
        auto back_made = device->create_cluster_mesh(back_src.desc());
        REQUIRE(wall_made.ok());
        REQUIRE(back_made.ok());

        const render::Scene3D scene = base_scene();
        const render::TextureId t_small = make_target(*device, 33, 25);
        const render::TextureId t_large = make_target(*device, 65, 49);
        const render::TextureId t_ref = make_target(*device, 65, 49);
        const render::ClusterDrawView v_small = default_view(25, true);
        const render::ClusterDrawView v_large = default_view(49, true);
        const render::ClusterDrawView v_ref = default_view(49, false);

        (void)render_hzb_frame(*device, t_small, scene, wall_made.value(), wall_model,
                               back_made.value(), back_model, back_model, back_mat, v_small);
        (void)render_hzb_frame(*device, t_large, scene, wall_made.value(), wall_model,
                               back_made.value(), back_model, back_model, back_mat, v_large);
        (void)render_hzb_frame(*device, t_ref, scene, wall_made.value(), wall_model,
                               back_made.value(), back_model, back_model, back_mat, v_ref);

        auto probe_atlas = device->create_texture({.width = 32, .height = 32, .cubes = 1});
        if (probe_atlas.ok()) {
            render::Scene3D probe_scene = base_scene();
            probe_scene.capture =
                render::ProbeCapture{.atlas = probe_atlas.value(), .cube = 0, .face = 0};
            REQUIRE(device
                        ->begin_frame(
                            {.target = render::TextureId::None, .clear = {}, .scene = probe_scene})
                        .ok());
            REQUIRE(device
                        ->draw_cluster_mesh(back_made.value(), back_model, back_mat, v_large, 1U,
                                            render::ShadowCasting::Off, back_model)
                        .ok());
            REQUIRE(device->end_frame().ok());
            device->destroy_texture(probe_atlas.value());
        }

        const render::Image after_hzb = render_hzb_frame(
            *device, t_large, scene, wall_made.value(), wall_model, back_made.value(), back_model,
            back_model, back_mat, v_large, render::ShadowCasting::Off, false);
        const render::Image after_ref = render_hzb_frame(
            *device, t_ref, scene, wall_made.value(), wall_model, back_made.value(), back_model,
            back_model, back_mat, v_ref, render::ShadowCasting::Off, false);
        CHECK(pixel_diffs_within(after_hzb, after_ref, 0) == 0U);

        device->destroy_texture(t_small);
        device->destroy_texture(t_large);
        device->destroy_texture(t_ref);
        device->destroy_cluster_mesh(back_made.value());
        device->destroy_mesh(wall_made.value());
    }
}

TEST_CASE("Two-pass HZB preserves opaque depth ties across backends") {
    struct TwoClusterCoplanarMesh {
        std::vector<render::Vertex3D> vertices;
        std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        std::vector<render::ClusterGroupDesc> groups;
        std::vector<render::ClusterDesc> clusters;

        TwoClusterCoplanarMesh() {
            const float r0 = std::sqrt(2.0F);
            const float r1 = std::sqrt((2.3F * 2.3F) + (2.3F * 2.3F));
            vertices = {
                {.position = {-1.0F, -1.0F, 0.0F},
                 .normal = {0.0F, 0.0F, 1.0F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {0.0F, 0.0F},
                 .rgba = {255, 0, 0, 255}},
                {.position = {1.0F, -1.0F, 0.0F},
                 .normal = {0.0F, 0.0F, 1.0F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {1.0F, 0.0F},
                 .rgba = {255, 0, 0, 255}},
                {.position = {1.0F, 1.0F, 0.0F},
                 .normal = {0.0F, 0.0F, 1.0F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {1.0F, 1.0F},
                 .rgba = {255, 0, 0, 255}},
                {.position = {-1.0F, 1.0F, 0.0F},
                 .normal = {0.0F, 0.0F, 1.0F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {0.0F, 1.0F},
                 .rgba = {255, 0, 0, 255}},
                {.position = {-2.3F, -2.3F, 0.0F},
                 .normal = {0.8F, 0.0F, 0.6F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {0.0F, 0.0F},
                 .rgba = {0, 0, 255, 255}},
                {.position = {2.3F, -2.3F, 0.0F},
                 .normal = {0.8F, 0.0F, 0.6F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {1.0F, 0.0F},
                 .rgba = {0, 0, 255, 255}},
                {.position = {2.3F, 2.3F, 0.0F},
                 .normal = {0.8F, 0.0F, 0.6F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {1.0F, 1.0F},
                 .rgba = {0, 0, 255, 255}},
                {.position = {-2.3F, 2.3F, 0.0F},
                 .normal = {0.8F, 0.0F, 0.6F},
                 .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                 .uv = {0.0F, 1.0F},
                 .rgba = {0, 0, 255, 255}},
            };
            groups = {{.center = {0.0F, 0.0F, 0.0F},
                       .radius = r1,
                       .error = std::numeric_limits<float>::max()}};
            clusters = {{.first_index = 0,
                         .index_count = 6,
                         .center = {0.0F, 0.0F, 0.0F},
                         .radius = r0,
                         .cone_apex = {0.0F, 0.0F, 0.0F},
                         .cone_axis = {0.0F, 0.0F, -1.0F},
                         .cone_cutoff = 1.0F,
                         .refined = -1,
                         .group = 0},
                        {.first_index = 6,
                         .index_count = 6,
                         .center = {0.0F, 0.0F, 0.0F},
                         .radius = r1,
                         .cone_apex = {0.0F, 0.0F, 0.0F},
                         .cone_axis = {0.0F, 0.0F, -1.0F},
                         .cone_cutoff = 1.0F,
                         .refined = -1,
                         .group = 0}};
        }

        [[nodiscard]] render::ClusterMeshDesc desc() const {
            return {
                .vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
        }
    };

    const QuadClusterMesh wall_src(6.0F, 6.0F);
    const QuadClusterMesh quad_src(1.0F, 1.0F);
    const TwoClusterCoplanarMesh split_src;
    const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.2F, 1.0F});
    const render::Material3D red = solid_material({1.0F, 0.0F, 0.0F, 1.0F});
    const render::Material3D blue = solid_material({0.0F, 0.0F, 1.0F, 1.0F});
    render::Material3D split_mat = solid_material({1.0F, 1.0F, 1.0F, 1.0F});
    split_mat.vertex_color_use_as_albedo = true;
    const std::size_t center = ((std::size_t{24} * 65U) + 32U) * 4U;

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto wall = device->create_mesh(wall_src.vertices, wall_src.indices);
        auto red_cluster = device->create_cluster_mesh(quad_src.desc());
        auto blue_cluster = device->create_cluster_mesh(quad_src.desc());
        auto split_cluster = device->create_cluster_mesh(split_src.desc());
        REQUIRE(wall.ok());
        REQUIRE(red_cluster.ok());
        REQUIRE(blue_cluster.ok());
        REQUIRE(split_cluster.ok());

        for (const bool use_taa : {false, true}) {
            CAPTURE(use_taa);
            render::Scene3D scene = base_scene();
            scene.use_taa = use_taa;

            const auto run_two_jobs = [&](bool culling) {
                const render::TextureId target = make_target(*device, 65, 49);
                REQUIRE(
                    device
                        ->begin_frame(
                            {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
                REQUIRE(
                    device->draw_mesh(wall.value(), translation_mat(0.0F, 0.0F, -2.0F), wall_mat)
                        .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(red_cluster.value(),
                                                translation_mat(0.0F, 0.0F, -5.0F), red,
                                                default_view(49, culling))
                            .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(blue_cluster.value(),
                                                translation_mat(20.0F, 0.0F, -5.0F), blue,
                                                default_view(49, culling))
                            .ok());
                REQUIRE(device->end_frame().ok());

                REQUIRE(
                    device
                        ->begin_frame(
                            {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(
                                red_cluster.value(), translation_mat(0.0F, 0.0F, -5.0F), red,
                                default_view(49, culling), 1U, render::ShadowCasting::On,
                                translation_mat(0.0F, 0.0F, -5.0F))
                            .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(
                                blue_cluster.value(), translation_mat(0.0F, 0.0F, -5.0F), blue,
                                default_view(49, culling), 1U, render::ShadowCasting::On,
                                translation_mat(20.0F, 0.0F, -5.0F))
                            .ok());
                REQUIRE(device->end_frame().ok());
                const render::Image out = read_target(*device, target);
                device->destroy_texture(target);
                return out;
            };

            const render::Image two_hzb = run_two_jobs(true);
            const render::Image two_ref = run_two_jobs(false);
            CHECK(two_hzb.pixels[center] > two_hzb.pixels[center + 2U]);
            CHECK(pixel_diffs_within(two_hzb, two_ref, 0) == 0U);

            const auto run_single_split = [&](bool culling) {
                const render::TextureId target = make_target(*device, 65, 49);
                REQUIRE(
                    device
                        ->begin_frame(
                            {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
                REQUIRE(
                    device->draw_mesh(wall.value(), translation_mat(0.0F, 0.0F, -2.0F), wall_mat)
                        .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(split_cluster.value(),
                                                translation_mat(0.0F, 0.0F, -5.0F), split_mat,
                                                default_view(49, culling), 1U,
                                                render::ShadowCasting::Off)
                            .ok());
                REQUIRE(device->end_frame().ok());

                REQUIRE(
                    device
                        ->begin_frame(
                            {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(
                                split_cluster.value(), translation_mat(0.0F, 0.0F, -5.0F),
                                split_mat, default_view(49, culling), 1U,
                                render::ShadowCasting::Off, translation_mat(0.0F, 0.0F, -5.0F))
                            .ok());
                REQUIRE(device->end_frame().ok());
                const render::Image out = read_target(*device, target);
                device->destroy_texture(target);
                return out;
            };

            const render::Image split_hzb = run_single_split(true);
            const render::Image split_ref = run_single_split(false);
            CHECK(split_hzb.pixels[center] > split_hzb.pixels[center + 2U]);
            CHECK(pixel_diffs_within(split_hzb, split_ref, 0) == 0U);
        }

        device->destroy_cluster_mesh(split_cluster.value());
        device->destroy_cluster_mesh(blue_cluster.value());
        device->destroy_cluster_mesh(red_cluster.value());
        device->destroy_mesh(wall.value());
    }
}

TEST_CASE("HZB two-pass preserves single-pass 12-draw cluster index budget") {
    constexpr std::uint32_t kClusters = 2560U;
    constexpr std::uint32_t kIndicesPerCluster = 384U;
    std::vector<render::Vertex3D> vertices{
        {.position = {0.0F, 0.0F, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 0.0F}},
        {.position = {0.01F, 0.0F, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {1.0F, 0.0F}},
        {.position = {0.0F, 0.01F, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 1.0F}},
    };
    std::vector<std::uint32_t> indices(std::size_t{kClusters} * kIndicesPerCluster, 0U);
    for (std::size_t i = 0; i < indices.size(); i += 3U) {
        indices[i] = 0U;
        indices[i + 1U] = 1U;
        indices[i + 2U] = 2U;
    }
    const std::vector<render::ClusterGroupDesc> groups{
        {.center = {0.0F, 0.0F, 0.0F},
         .radius = 0.02F,
         .error = std::numeric_limits<float>::max()}};
    std::vector<render::ClusterDesc> clusters;
    clusters.reserve(kClusters);
    for (std::uint32_t c = 0; c < kClusters; ++c) {
        clusters.push_back({.first_index = c * kIndicesPerCluster,
                            .index_count = kIndicesPerCluster,
                            .center = {0.0F, 0.0F, 0.0F},
                            .radius = 0.02F,
                            .cone_apex = {0.0F, 0.0F, 0.0F},
                            .cone_axis = {0.0F, 0.0F, -1.0F},
                            .cone_cutoff = 1.0F,
                            .refined = -1,
                            .group = 0});
    }
    const render::ClusterMeshDesc desc{
        .vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
    const render::Material3D mat = solid_material({0.6F, 0.7F, 0.8F, 1.0F});
    const render::Mat4 offscreen = translation_mat(50.0F, 0.0F, -5.0F);
    const render::Scene3D scene = base_scene();

    for (auto& device : slash::test::drawing_devices()) {
        if (device->backend() == render::Backend::Software) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));
        auto mesh = device->create_cluster_mesh(desc);
        REQUIRE(mesh.ok());
        const render::TextureId target = make_target(*device, 65, 49);
        for (const render::ShadowCasting shadows :
             {render::ShadowCasting::Off, render::ShadowCasting::On}) {
            CAPTURE(static_cast<int>(shadows));
            REQUIRE(device
                        ->begin_frame(
                            {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            for (int i = 0; i < 12; ++i) {
                REQUIRE(device
                            ->draw_cluster_mesh(mesh.value(), offscreen, mat,
                                                default_view(49, true), 1U, shadows, offscreen)
                            .ok());
            }
            REQUIRE(device->end_frame().ok());
        }
        device->destroy_texture(target);
        device->destroy_cluster_mesh(mesh.value());
    }
}

TEST_CASE("HZB history resets cleanly on floating-origin rebase") {
    constexpr std::uint32_t kW = 65U;
    constexpr std::uint32_t kH = 49U;
    std::vector<float> depth(std::size_t{kW} * kH, 0.23F);
    std::vector<float> pyramid;
    detail::build_hzb_cpu(depth, kW, kH, pyramid);
    const detail::HzbPyramidView view{
        .data = pyramid,
        .width = kW,
        .height = kH,
        .levels = detail::hzb_mip_levels(kW, kH),
        .offsets = detail::hzb_level_offsets(kW, kH),
    };
    const render::Mat4 proj =
        render::perspective(60.0F, static_cast<float>(kW) / static_cast<float>(kH), 0.1F, 100.0F);
    const render::Mat4 prev_cam =
        render::look_at({511.0F, 0.0F, 0.0F}, {511.0F, 0.0F, -10.0F}, {0.0F, 1.0F, 0.0F});
    const render::Mat4 prev_vp = render::multiply(proj, prev_cam);
    const render::Mat4 old_basis_model = translation_mat(512.0F, 0.0F, -6.0F);
    const render::Mat4 rebased_model = translation_mat(-512.0F, 0.0F, -6.0F);
    CHECK(detail::hzb_aabb_occluded(old_basis_model, prev_vp, {-0.25F, -0.25F, -0.25F},
                                    {0.25F, 0.25F, 0.25F}, view));
    CHECK_FALSE(detail::hzb_aabb_occluded(rebased_model, prev_vp, {-0.25F, -0.25F, -0.25F},
                                          {0.25F, 0.25F, 0.25F}, view));

    const QuadClusterMesh back_src(0.8F, 0.8F);
    const render::Material3D back_mat = solid_material({0.1F, 0.9F, 0.2F, 1.0F});
    const render::Mat4 wall_model = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 wall_moved = translation_mat(10.0F, 0.0F, -2.0F);
    const render::Mat4 back_model = translation_mat(0.0F, 0.0F, -6.0F);
    const std::size_t center = ((std::size_t{24} * kW) + 32U) * 4U;

    {
        auto soft = render::create_software_device();
        REQUIRE(soft != nullptr);
        auto wall = soft->create_mesh(QuadClusterMesh(4.0F, 4.0F).vertices,
                                      QuadClusterMesh(4.0F, 4.0F).indices);
        auto back = soft->create_cluster_mesh(back_src.desc());
        REQUIRE(wall.ok());
        REQUIRE(back.ok());
        const render::TextureId target_a = make_target(*soft, kW, kH);
        const render::TextureId target_b = make_target(*soft, kW, kH);

        const auto run_stat = [&](render::TextureId target, std::uint64_t rev) {
            const auto before = soft->stats();
            render::Scene3D scene = base_scene();
            scene.hzb_origin_revision = rev;
            (void)render_hzb_frame(*soft, target, scene, wall.value(), wall_model, back.value(),
                                   back_model, back_model, back_mat, default_view(kH, true));
            const auto after = soft->stats();
            return std::pair{after.clusters_drawn - before.clusters_drawn,
                             after.clusters_culled - before.clusters_culled};
        };
        const auto [a1_drawn, a1_culled] = run_stat(target_a, 0U);
        CHECK(a1_drawn == 1U);
        CHECK(a1_culled == 0U);
        const auto [a2_drawn, a2_culled] = run_stat(target_a, 0U);
        CHECK(a2_drawn == 0U);
        CHECK(a2_culled == 1U);
        const auto [b1_drawn, b1_culled] = run_stat(target_b, 1U);
        CHECK(b1_drawn == 1U);
        CHECK(b1_culled == 0U);
        const auto [a3_drawn, a3_culled] = run_stat(target_a, 1U);
        CHECK(a3_drawn == 1U);
        CHECK(a3_culled == 0U);
        const auto [a4_drawn, a4_culled] = run_stat(target_a, 1U);
        CHECK(a4_drawn == 0U);
        CHECK(a4_culled == 1U);

        soft->destroy_texture(target_a);
        soft->destroy_texture(target_b);
        soft->destroy_cluster_mesh(back.value());
        soft->destroy_mesh(wall.value());
    }

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto wall = device->create_mesh(QuadClusterMesh(4.0F, 4.0F).vertices,
                                        QuadClusterMesh(4.0F, 4.0F).indices);
        auto back = device->create_cluster_mesh(back_src.desc());
        REQUIRE(wall.ok());
        REQUIRE(back.ok());

        const render::TextureId t_hzb_a = make_target(*device, kW, kH);
        const render::TextureId t_hzb_b = make_target(*device, kW, kH);
        const render::TextureId t_ref_a = make_target(*device, kW, kH);
        render::Scene3D scene = base_scene();
        (void)render_hzb_frame(*device, t_hzb_a, scene, wall.value(), wall_model, back.value(),
                               back_model, back_model, back_mat, default_view(kH, true));
        (void)render_hzb_frame(*device, t_hzb_a, scene, wall.value(), wall_model, back.value(),
                               back_model, back_model, back_mat, default_view(kH, true));
        (void)render_hzb_frame(*device, t_ref_a, scene, wall.value(), wall_model, back.value(),
                               back_model, back_model, back_mat, default_view(kH, false));

        render::Scene3D rebase_scene = scene;
        rebase_scene.hzb_origin_revision = 1U;
        (void)render_hzb_frame(*device, t_hzb_b, rebase_scene, wall.value(), wall_model,
                               back.value(), back_model, back_model, back_mat,
                               default_view(kH, true));

        const render::Image img_hzb =
            render_hzb_frame(*device, t_hzb_a, rebase_scene, wall.value(), wall_moved, back.value(),
                             back_model, back_model, back_mat, default_view(kH, true));
        const render::Image img_ref =
            render_hzb_frame(*device, t_ref_a, rebase_scene, wall.value(), wall_moved, back.value(),
                             back_model, back_model, back_mat, default_view(kH, false));
        CHECK(img_hzb.pixels[center + 1U] > 100U);
        CHECK(pixel_diffs_within(img_hzb, img_ref, 0) == 0U);

        const render::Image img_hzb_after =
            render_hzb_frame(*device, t_hzb_a, rebase_scene, wall.value(), wall_model, back.value(),
                             back_model, back_model, back_mat, default_view(kH, true));
        const render::Image img_ref_after =
            render_hzb_frame(*device, t_ref_a, rebase_scene, wall.value(), wall_model, back.value(),
                             back_model, back_model, back_mat, default_view(kH, false));
        CHECK(pixel_diffs_within(img_hzb_after, img_ref_after, 0) == 0U);

        device->destroy_texture(t_hzb_a);
        device->destroy_texture(t_hzb_b);
        device->destroy_texture(t_ref_a);
        device->destroy_cluster_mesh(back.value());
        device->destroy_mesh(wall.value());
    }
}

TEST_CASE("HZB history invalidates across FSR2 render-scale growth and return") {
    constexpr std::uint32_t kW = 160U;
    constexpr std::uint32_t kH = 120U;
    const QuadClusterMesh back_src(0.8F, 0.8F);
    const render::Material3D back_mat = solid_material({0.1F, 0.9F, 0.2F, 1.0F});
    const render::Mat4 wall_model = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 wall_moved = translation_mat(10.0F, 0.0F, -2.0F);
    const render::Mat4 back_model = translation_mat(0.0F, 0.0F, -6.0F);

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto wall = device->create_mesh(QuadClusterMesh(4.0F, 4.0F).vertices,
                                        QuadClusterMesh(4.0F, 4.0F).indices);
        auto back = device->create_cluster_mesh(back_src.desc());
        REQUIRE(wall.ok());
        REQUIRE(back.ok());

        const render::TextureId t_hzb = make_target(*device, kW, kH);
        const render::TextureId t_ref = make_target(*device, kW, kH);

        render::Scene3D fsr2_scene = base_scene();
        fsr2_scene.projection = render::perspective(
            60.0F, static_cast<float>(kW) / static_cast<float>(kH), 0.1F, 100.0F);
        fsr2_scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.0F};

        render::Scene3D full_scene = base_scene();
        full_scene.projection = fsr2_scene.projection;

        for (int f = 0; f < 4; ++f) {
            (void)render_hzb_frame(*device, t_hzb, fsr2_scene, wall.value(), wall_model,
                                   back.value(), back_model, back_model, back_mat,
                                   default_view(kH / 2U, true));
            (void)render_hzb_frame(*device, t_ref, fsr2_scene, wall.value(), wall_model,
                                   back.value(), back_model, back_model, back_mat,
                                   default_view(kH / 2U, false));
        }

        const render::Image full_hzb =
            render_hzb_frame(*device, t_hzb, full_scene, wall.value(), wall_model, back.value(),
                             back_model, back_model, back_mat, default_view(kH, true));
        const render::Image full_ref =
            render_hzb_frame(*device, t_ref, full_scene, wall.value(), wall_model, back.value(),
                             back_model, back_model, back_mat, default_view(kH, false));
        CHECK(pixel_diffs_within(full_hzb, full_ref, 0) == 0U);

        const render::Image ret_hzb =
            render_hzb_frame(*device, t_hzb, fsr2_scene, wall.value(), wall_moved, back.value(),
                             back_model, back_model, back_mat, default_view(kH / 2U, true));
        const render::Image ret_ref =
            render_hzb_frame(*device, t_ref, fsr2_scene, wall.value(), wall_moved, back.value(),
                             back_model, back_model, back_mat, default_view(kH / 2U, false));
        CHECK(pixel_diffs_within(ret_hzb, ret_ref, 0) == 0U);

        const render::Image next_hzb =
            render_hzb_frame(*device, t_hzb, fsr2_scene, wall.value(), wall_model, back.value(),
                             back_model, back_model, back_mat, default_view(kH / 2U, true));
        const render::Image next_ref =
            render_hzb_frame(*device, t_ref, fsr2_scene, wall.value(), wall_model, back.value(),
                             back_model, back_model, back_mat, default_view(kH / 2U, false));
        CHECK(pixel_diffs_within(next_hzb, next_ref, 0) == 0U);

        device->destroy_texture(t_hzb);
        device->destroy_texture(t_ref);
        device->destroy_cluster_mesh(back.value());
        device->destroy_mesh(wall.value());
    }
}

TEST_CASE("SoftwareDevice two-pass HZB occludes ordinary meshes, rescues disocclusion, and "
          "preserves shadows") {
    constexpr std::uint32_t kW = 96U;
    constexpr std::uint32_t kH = 96U;
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);

    const QuadClusterMesh wall_src(0.5F, 0.5F);
    const QuadClusterMesh back_src(0.35F, 0.35F);
    const QuadClusterMesh floor_src(6.0F, 6.0F);
    auto wall = device->create_mesh(wall_src.vertices, wall_src.indices);
    auto back = device->create_mesh(back_src.vertices, back_src.indices);
    auto floor_mesh = device->create_mesh(floor_src.vertices, floor_src.indices);
    REQUIRE(wall.ok());
    REQUIRE(back.ok());
    REQUIRE(floor_mesh.ok());

    const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.8F, 1.0F});
    const render::Material3D back_mat = solid_material({0.1F, 0.9F, 0.2F, 1.0F});
    render::Material3D floor_mat;
    floor_mat.albedo = {0.8F, 0.8F, 0.8F, 1.0F};
    floor_mat.roughness = 1.0F;
    floor_mat.metallic = 0.0F;
    floor_mat.unshaded = false;
    floor_mat.cull = render::CullMode::Disabled;

    const render::Mat4 wall_front = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 wall_aside = translation_mat(1.2F, 0.0F, -2.0F);
    const render::Mat4 back_hidden = translation_mat(0.0F, 0.0F, -6.0F);
    const render::Mat4 back_side = translation_mat(3.8F, 0.0F, -6.0F);

    render::Scene3D scene = base_scene();
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    const render::TextureId target = make_target(*device, kW, kH);

    const auto draw_pair = [&](const render::Scene3D& sc, const render::Mat4& w_model,
                               const render::Mat4& b_model, const render::Mat4& b_prev,
                               render::ShadowCasting b_shadows = render::ShadowCasting::On) {
        const std::uint64_t culled_before = device->stats().meshes_culled;
        REQUIRE(device->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = sc}).ok());
        REQUIRE(device->draw_mesh(wall.value(), w_model, wall_mat).ok());
        REQUIRE(device->draw_mesh(back.value(), b_model, back_mat, 1, b_shadows, b_prev).ok());
        REQUIRE(device->end_frame().ok());
        const auto img = device->read_texture(target);
        REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
        return std::pair{img.value(), device->stats().meshes_culled - culled_before};
    };

    const auto [f1_img, f1_culled] = draw_pair(scene, wall_front, back_hidden, back_hidden);
    CHECK(f1_culled == 0U);
    CHECK(detail::software_hzb_history_count(*device) == 1U);

    const auto [f2_img, f2_culled] = draw_pair(scene, wall_front, back_hidden, back_hidden);
    CHECK(f2_culled == 1U);
    CHECK(pixel_diffs_within(f1_img, f2_img, 0) == 0U);

    const auto [f3_img, f3_culled] = draw_pair(scene, wall_aside, back_hidden, back_hidden);
    CHECK(f3_culled == 0U);
    const std::size_t center_at = ((std::size_t{kH / 2U} * kW) + (kW / 2U)) * 4U;
    CHECK(f3_img.pixels[center_at + 1U] > 180U);
    CHECK(f3_img.pixels[center_at + 2U] < 80U);

    (void)draw_pair(scene, wall_front, back_hidden, back_hidden);
    const auto [f5_img, f5_culled] = draw_pair(scene, wall_front, back_side, back_hidden);
    CHECK(f5_culled == 0U);
    const auto side_ref_target = make_target(*device, kW, kH);
    REQUIRE(device->begin_frame({.target = side_ref_target, .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
    REQUIRE(device->draw_mesh(wall.value(), wall_front, wall_mat).ok());
    REQUIRE(device->draw_mesh(back.value(), back_side, back_mat).ok());
    REQUIRE(device->end_frame().ok());
    const auto side_ref = device->read_texture(side_ref_target);
    REQUIRE(side_ref.ok());
    CHECK(pixel_diffs_within(f5_img, side_ref.value(), 0) == 0U);
    device->destroy_texture(side_ref_target);

    scene.hzb_origin_revision = 1U;
    const auto [f6_img, f6_culled] = draw_pair(scene, wall_front, back_hidden, back_hidden);
    CHECK(f6_culled == 0U);
    CHECK(pixel_diffs_within(f1_img, f6_img, 0) == 0U);

    const auto atlas_made = device->create_texture({.width = 32U, .height = 32U, .cubes = 1U});
    REQUIRE(atlas_made.ok());
    const render::TextureId atlas = atlas_made.value();
    render::Scene3D probe_scene = scene;
    probe_scene.capture = render::ProbeCapture{.atlas = atlas, .cube = 0U, .face = 0U};
    REQUIRE(
        device
            ->begin_frame(
                {.target = render::TextureId::None, .clear = {0, 0, 0, 1}, .scene = probe_scene})
            .ok());
    REQUIRE(device->draw_mesh(wall.value(), wall_front, wall_mat).ok());
    REQUIRE(device->end_frame().ok());
    device->destroy_texture(atlas);
    const auto [f7_img, f7_culled] = draw_pair(scene, wall_front, back_hidden, back_hidden);
    CHECK(f7_culled == 1U);
    CHECK(pixel_diffs_within(f1_img, f7_img, 0) == 0U);

    const std::vector<render::Vertex3D> floor_v{
        {.position = {-8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {-8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> floor_i{0, 1, 2, 1, 3, 2};
    const std::vector<render::Vertex3D> cube_v{
        {.position = {-0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {-0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {-0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {-0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> cube_i{
        0, 1, 2, 0, 2, 3, 5, 4, 7, 5, 7, 6, 4, 0, 3, 4, 3, 7,
        1, 5, 6, 1, 6, 2, 3, 2, 6, 3, 6, 7, 4, 5, 1, 4, 1, 0,
    };
    auto sh_floor = device->create_mesh(floor_v, floor_i);
    auto sh_blocker = device->create_mesh(QuadClusterMesh(1.15F, 1.15F).vertices,
                                          QuadClusterMesh(1.15F, 1.15F).indices);
    auto sh_caster = device->create_mesh(cube_v, cube_i);
    REQUIRE(sh_floor.ok());
    REQUIRE(sh_blocker.ok());
    REQUIRE(sh_caster.ok());
    const render::Mat4 cam =
        render::look_at({0.0F, 6.0F, 6.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    const render::Mat4 proj = render::perspective(60.0F, 1.0F, 0.05F, 100.0F);
    const render::Mat4 blocker_xf{cam[0],
                                  cam[4],
                                  cam[8],
                                  0.0F,
                                  cam[1],
                                  cam[5],
                                  cam[9],
                                  0.0F,
                                  cam[2],
                                  cam[6],
                                  cam[10],
                                  0.0F,
                                  -((cam[0] * cam[12]) + (cam[1] * cam[13]) + (cam[2] * cam[14])),
                                  -((cam[4] * cam[12]) + (cam[5] * cam[13]) + (cam[6] * cam[14])),
                                  -((cam[8] * cam[12]) + (cam[9] * cam[13]) + (cam[10] * cam[14])),
                                  1.0F};
    render::Scene3D shadow_scene;
    shadow_scene.method = render::RenderMethod::ForwardPlus;
    shadow_scene.camera = cam;
    shadow_scene.projection = proj;
    shadow_scene.ambient = {0.2F, 0.2F, 0.2F};
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.direction = {-1.0F, -0.4F, -0.1F};
    sun.energy = 2.5F;
    sun.shadow = true;
    shadow_scene.lights.push_back(sun);
    const render::Mat4 identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const render::TextureId shadow_t = make_target(*device, kW, kH);
    const render::TextureId shadow_ref_t = make_target(*device, kW, kH);
    const auto render_shadow = [&](render::TextureId dst, bool with_caster) {
        const std::uint64_t before = device->stats().meshes_culled;
        REQUIRE(device->begin_frame({.target = dst, .clear = {0, 0, 0, 1}, .scene = shadow_scene})
                    .ok());
        REQUIRE(device
                    ->draw_mesh(sh_blocker.value(),
                                mul(blocker_xf, translation_mat(0.0F, 0.0F, -4.0F)), wall_mat, 1,
                                render::ShadowCasting::Off)
                    .ok());
        REQUIRE(
            device->draw_mesh(sh_floor.value(), identity, floor_mat, 1, render::ShadowCasting::Off)
                .ok());
        if (with_caster) {
            REQUIRE(
                device
                    ->draw_mesh(sh_caster.value(), identity, back_mat, 1, render::ShadowCasting::On)
                    .ok());
        }
        REQUIRE(device->end_frame().ok());
        const auto img = device->read_texture(dst);
        REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
        return std::pair{img.value(), device->stats().meshes_culled - before};
    };
    (void)render_shadow(shadow_t, true);
    const auto [sh_with, sh_culled] = render_shadow(shadow_t, true);
    const auto [sh_without, sh_ref_culled] = render_shadow(shadow_ref_t, false);
    (void)sh_ref_culled;
    CHECK(sh_culled == 1U);
    CHECK(pixel_diffs_within(sh_with, sh_without, 4) > 20U);

    device->destroy_mesh(sh_caster.value());
    device->destroy_mesh(sh_blocker.value());
    device->destroy_mesh(sh_floor.value());
    device->destroy_texture(shadow_t);
    device->destroy_texture(shadow_ref_t);
    device->destroy_texture(target);
    device->destroy_mesh(floor_mesh.value());
    device->destroy_mesh(back.value());
    device->destroy_mesh(wall.value());
}

TEST_CASE("Ordinary-mesh two-pass HZB matches SoftwareDevice across paths, disocclusion, motion, "
          "and shadows") {
    constexpr std::uint32_t kW = 65U;
    constexpr std::uint32_t kH = 49U;
    const QuadClusterMesh wall_src(1.0F, 1.0F);
    const QuadClusterMesh back_src(0.35F, 0.35F);
    const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.85F, 1.0F});
    const render::Material3D back_mat = solid_material({0.1F, 0.9F, 0.2F, 1.0F});
    const render::Mat4 wall_front = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 wall_aside = translation_mat(2.5F, 0.0F, -2.0F);
    const render::Mat4 back_hidden = translation_mat(0.0F, 0.0F, -6.0F);
    const render::Mat4 back_side = translation_mat(3.8F, 0.0F, -6.0F);
    const float aspect = static_cast<float>(kW) / static_cast<float>(kH);
    const render::Mat4 proj = render::perspective(60.0F, aspect, 0.1F, 100.0F);
    const std::size_t center = ((std::size_t{kH / 2U} * kW) + (kW / 2U)) * 4U;

    const auto make_method_scene = [&](render::RenderMethod method, bool ssao) {
        render::Scene3D sc = base_scene();
        sc.method = method;
        sc.projection = proj;
        sc.ssao.enabled = ssao;
        return sc;
    };

    const std::array<std::tuple<render::RenderMethod, bool, const char*>, 3> modes{{
        {render::RenderMethod::ForwardPlus, false, "forward_no_prepass"},
        {render::RenderMethod::ForwardPlus, true, "forward_prepass_ssao"},
        {render::RenderMethod::Compatibility, false, "compatibility"},
    }};

    std::array<std::optional<render::Image>, 3> sw_occ{};
    std::array<std::optional<render::Image>, 3> sw_dis{};
    std::array<std::optional<render::Image>, 3> sw_move{};
    std::array<std::optional<render::Image>, 3> sw_pan{};
    std::optional<render::Image> sw_shadow;
    bool saw_software = false;

    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        const bool is_gl =
            backend == render::Backend::OpenGl || backend == render::Backend::OpenGlEs;
        const bool is_sw = backend == render::Backend::Software;
        if (is_sw) {
            saw_software = true;
        }
        CAPTURE(render::backend_name(backend));

        auto wall = device->create_mesh(wall_src.vertices, wall_src.indices);
        auto back = device->create_mesh(back_src.vertices, back_src.indices);
        REQUIRE(wall.ok());
        REQUIRE(back.ok());

        for (std::size_t m = 0; m < modes.size(); ++m) {
            const auto [method, ssao, label] = modes[m];
            if (is_gl && ssao) {
                continue;
            }
            CAPTURE(label);
            render::Scene3D scene = make_method_scene(method, ssao);
            const render::TextureId target = make_target(*device, kW, kH);
            const render::TextureId ref_target = make_target(*device, kW, kH);

            const auto draw_pair = [&](render::TextureId dst, const render::Scene3D& sc,
                                       const render::Mat4& w_xf, const render::Mat4& b_xf,
                                       const render::Mat4& b_prev) {
                const std::uint64_t before = device->stats().meshes_culled;
                REQUIRE(
                    device->begin_frame({.target = dst, .clear = {0, 0, 0, 1}, .scene = sc}).ok());
                REQUIRE(device->draw_mesh(wall.value(), w_xf, wall_mat).ok());
                REQUIRE(device
                            ->draw_mesh(back.value(), b_xf, back_mat, 1U, render::ShadowCasting::On,
                                        b_prev)
                            .ok());
                REQUIRE(device->end_frame().ok());
                const auto img = device->read_texture(dst);
                REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
                return std::pair{img.value(), device->stats().meshes_culled - before};
            };
            std::uint64_t ref_rev = 0U;
            const auto draw_ref = [&](const render::Scene3D& sc, const render::Mat4& w_xf,
                                      const render::Mat4& b_xf, const render::Mat4& b_prev) {
                render::Scene3D ref_sc = sc;
                ref_sc.hzb_origin_revision = ++ref_rev;
                return draw_pair(ref_target, ref_sc, w_xf, b_xf, b_prev);
            };
            const auto count_green = [](const render::Image& img) {
                std::uint32_t count = 0U;
                for (std::size_t p = 0; p < img.pixels.size(); p += 4U) {
                    if (img.pixels[p + 1U] > 180U && img.pixels[p + 2U] < 80U) {
                        ++count;
                    }
                }
                return count;
            };

            const auto [f1_img, f1_culled] =
                draw_pair(target, scene, wall_front, back_hidden, back_hidden);
            if (is_sw) {
                CHECK(f1_culled == 0U);
            }

            const auto [f2_img, f2_culled] =
                draw_pair(target, scene, wall_front, back_hidden, back_hidden);
            if (is_sw) {
                CHECK(f2_culled == 1U);
                sw_occ[m] = f2_img;
            }
            CHECK(pixel_diffs_within(f1_img, f2_img, 0) == 0U);
            if (sw_occ[m].has_value()) {
                CHECK(pixel_diffs_within(f2_img, *sw_occ[m], 2) <= 24U);
            }

            const auto [f3_img, f3_culled] =
                draw_pair(target, scene, wall_aside, back_hidden, back_hidden);
            const auto [dis_ref, dis_ref_culled] =
                draw_ref(scene, wall_aside, back_hidden, back_hidden);
            if (is_sw) {
                CHECK(f3_culled == 0U);
                CHECK(dis_ref_culled == 0U);
                sw_dis[m] = f3_img;
            }
            CHECK(f3_img.pixels[center + 1U] > 180U);
            CHECK(f3_img.pixels[center + 2U] < 80U);
            CHECK(pixel_diffs_within(f3_img, dis_ref, 0) == 0U);
            if (sw_dis[m].has_value()) {
                CHECK(pixel_diffs_within(f3_img, *sw_dis[m], 2) <= 24U);
            }

            (void)draw_pair(target, scene, wall_front, back_hidden, back_hidden);
            const auto [f5_img, f5_culled] =
                draw_pair(target, scene, wall_front, back_side, back_hidden);
            const auto [side_ref, side_ref_culled] =
                draw_ref(scene, wall_front, back_side, back_side);
            if (is_sw) {
                CHECK(f5_culled == 0U);
                CHECK(side_ref_culled == 0U);
                sw_move[m] = f5_img;
            }
            CHECK(count_green(f5_img) > 4U);
            CHECK(pixel_diffs_within(f5_img, side_ref, 0) == 0U);
            if (sw_move[m].has_value()) {
                CHECK(pixel_diffs_within(f5_img, *sw_move[m], 2) <= 24U);
            }

            (void)draw_pair(target, scene, wall_front, back_hidden, back_hidden);
            render::Scene3D pan_scene = scene;
            pan_scene.camera =
                render::look_at({3.0F, 0.0F, -1.0F}, {0.0F, 0.0F, -6.0F}, {0.0F, 1.0F, 0.0F});
            const auto [pan_img, pan_culled] =
                draw_pair(target, pan_scene, wall_front, back_hidden, back_hidden);
            const auto [pan_ref, pan_ref_culled] =
                draw_ref(pan_scene, wall_front, back_hidden, back_hidden);
            if (is_sw) {
                CHECK(pan_culled == 0U);
                CHECK(pan_ref_culled == 0U);
                sw_pan[m] = pan_img;
            }
            CHECK(count_green(pan_img) > 4U);
            CHECK(pixel_diffs_within(pan_img, pan_ref, 0) == 0U);
            if (sw_pan[m].has_value()) {
                CHECK(pixel_diffs_within(pan_img, *sw_pan[m], 2) <= 24U);
            }

            scene.hzb_origin_revision = 1U;
            const auto [rebase_img, rebase_culled] =
                draw_pair(target, scene, wall_front, back_hidden, back_hidden);
            if (is_sw) {
                CHECK(rebase_culled == 0U);
            }
            CHECK(pixel_diffs_within(rebase_img, f1_img, 0) == 0U);

            if (!is_gl) {
                auto atlas = device->create_texture({.width = 32, .height = 32, .cubes = 1});
                REQUIRE(atlas.ok());
                render::Scene3D cap_scene = scene;
                cap_scene.capture =
                    render::ProbeCapture{.atlas = atlas.value(), .cube = 0, .face = 0};
                REQUIRE(
                    device
                        ->begin_frame(
                            {.target = render::TextureId::None, .clear = {}, .scene = cap_scene})
                        .ok());
                REQUIRE(device->draw_mesh(wall.value(), wall_front, wall_mat).ok());
                REQUIRE(device->end_frame().ok());
                device->destroy_texture(atlas.value());
                const auto [after_cap, after_cap_culled] =
                    draw_pair(target, scene, wall_front, back_hidden, back_hidden);
                if (is_sw) {
                    CHECK(after_cap_culled == 1U);
                }
                CHECK(pixel_diffs_within(after_cap, f1_img, 0) == 0U);
            }

            device->destroy_texture(ref_target);
            device->destroy_texture(target);
        }

        const std::vector<render::Vertex3D> floor_v{
            {.position = {-8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
            {.position = {8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
            {.position = {-8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
            {.position = {8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        };
        const std::vector<std::uint32_t> floor_i{0, 1, 2, 1, 3, 2};
        const std::vector<render::Vertex3D> cube_v{
            {.position = {-0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
            {.position = {-0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        };
        const std::vector<std::uint32_t> cube_i{
            0, 1, 2, 0, 2, 3, 5, 4, 7, 5, 7, 6, 4, 0, 3, 4, 3, 7,
            1, 5, 6, 1, 6, 2, 3, 2, 6, 3, 6, 7, 4, 5, 1, 4, 1, 0,
        };
        auto sh_floor = device->create_mesh(floor_v, floor_i);
        auto sh_blocker = device->create_mesh(QuadClusterMesh(1.15F, 1.15F).vertices,
                                              QuadClusterMesh(1.15F, 1.15F).indices);
        auto sh_caster = device->create_mesh(cube_v, cube_i);
        REQUIRE(sh_floor.ok());
        REQUIRE(sh_blocker.ok());
        REQUIRE(sh_caster.ok());

        const render::Mat4 cam =
            render::look_at({0.0F, 6.0F, 6.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        const render::Mat4 blocker_xf{
            cam[0],
            cam[4],
            cam[8],
            0.0F,
            cam[1],
            cam[5],
            cam[9],
            0.0F,
            cam[2],
            cam[6],
            cam[10],
            0.0F,
            -((cam[0] * cam[12]) + (cam[1] * cam[13]) + (cam[2] * cam[14])),
            -((cam[4] * cam[12]) + (cam[5] * cam[13]) + (cam[6] * cam[14])),
            -((cam[8] * cam[12]) + (cam[9] * cam[13]) + (cam[10] * cam[14])),
            1.0F};
        render::Material3D floor_mat;
        floor_mat.albedo = {0.8F, 0.8F, 0.8F, 1.0F};
        floor_mat.roughness = 1.0F;
        floor_mat.metallic = 0.0F;
        floor_mat.unshaded = false;
        floor_mat.cull = render::CullMode::Disabled;
        render::Scene3D sh_scene;
        sh_scene.method = render::RenderMethod::ForwardPlus;
        sh_scene.camera = cam;
        sh_scene.projection = render::perspective(60.0F, aspect, 0.05F, 100.0F);
        sh_scene.ambient = {0.2F, 0.2F, 0.2F};
        render::Light3D sun;
        sun.type = render::LightType::Directional;
        sun.direction = {-1.0F, -0.4F, -0.1F};
        sun.energy = 2.5F;
        sun.shadow = true;
        sh_scene.lights.push_back(sun);
        const render::Mat4 identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const render::TextureId sh_target = make_target(*device, kW, kH);
        const render::TextureId sh_ref_target = make_target(*device, kW, kH);
        const auto render_shadow = [&](render::TextureId dst, bool with_caster) {
            const std::uint64_t before = device->stats().meshes_culled;
            REQUIRE(device->begin_frame({.target = dst, .clear = {0, 0, 0, 1}, .scene = sh_scene})
                        .ok());
            REQUIRE(device
                        ->draw_mesh(sh_blocker.value(),
                                    mul(blocker_xf, translation_mat(0.0F, 0.0F, -4.0F)), wall_mat,
                                    1U, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device
                        ->draw_mesh(sh_floor.value(), identity, floor_mat, 1U,
                                    render::ShadowCasting::Off)
                        .ok());
            if (with_caster) {
                REQUIRE(device
                            ->draw_mesh(sh_caster.value(), identity, back_mat, 1U,
                                        render::ShadowCasting::On, identity)
                            .ok());
            }
            REQUIRE(device->end_frame().ok());
            const auto img = device->read_texture(dst);
            REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
            return std::pair{img.value(), device->stats().meshes_culled - before};
        };
        const auto [sh_f1, sh_f1_culled] = render_shadow(sh_target, true);
        const auto [sh_with, sh_culled] = render_shadow(sh_target, true);
        const auto [sh_without, sh_without_culled] = render_shadow(sh_ref_target, false);
        (void)sh_f1_culled;
        (void)sh_without_culled;
        if (is_sw) {
            CHECK(sh_culled == 1U);
            sw_shadow = sh_with;
        }
        CHECK(pixel_diffs_within(sh_f1, sh_with, 0) == 0U);
        CHECK(pixel_diffs_within(sh_with, sh_without, 4) > 20U);
        if (sw_shadow.has_value()) {
            CHECK(pixel_diffs_within(sh_with, *sw_shadow, 12) <= 24U);
        }

        device->destroy_texture(sh_ref_target);
        device->destroy_texture(sh_target);
        device->destroy_mesh(sh_caster.value());
        device->destroy_mesh(sh_blocker.value());
        device->destroy_mesh(sh_floor.value());
        device->destroy_mesh(back.value());
        device->destroy_mesh(wall.value());
    }
    CHECK(saw_software);
}

TEST_CASE("Combined ordinary and cluster HZB occlusion and Pass 2 rescue match SoftwareDevice "
          "across backends") {
    constexpr std::uint32_t kW = 65U;
    constexpr std::uint32_t kH = 49U;
    const QuadClusterMesh wall_src(1.2F, 1.2F);
    const QuadClusterMesh ord_src(0.35F, 0.35F);
    const QuadClusterMesh cluster_src(0.35F, 0.35F);
    const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.85F, 1.0F});
    const render::Material3D ord_mat = solid_material({0.95F, 0.15F, 0.15F, 1.0F});
    const render::Material3D cluster_mat = solid_material({0.15F, 0.95F, 0.25F, 1.0F});
    const render::Mat4 wall_front = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 wall_moved = translation_mat(2.6F, 0.0F, -2.0F);
    const render::Mat4 ord_back = translation_mat(-0.6F, 0.0F, -6.0F);
    const render::Mat4 cluster_back = translation_mat(0.6F, 0.0F, -6.0F);
    const render::ClusterDrawView v_hzb = default_view(kH, true);
    const render::ClusterDrawView v_ref = default_view(kH, false);

    std::optional<render::Image> sw_dis;
    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        const bool is_gl =
            backend == render::Backend::OpenGl || backend == render::Backend::OpenGlEs;
        const bool is_sw = backend == render::Backend::Software;
        CAPTURE(render::backend_name(backend));

        auto wall = device->create_mesh(wall_src.vertices, wall_src.indices);
        auto ord = device->create_mesh(ord_src.vertices, ord_src.indices);
        auto cluster = device->create_cluster_mesh(cluster_src.desc());
        REQUIRE(wall.ok());
        REQUIRE(ord.ok());
        REQUIRE(cluster.ok());

        for (const bool ssao : {false, true}) {
            if (ssao && is_gl) {
                continue;
            }
            CAPTURE(ssao);
            render::Scene3D scene = base_scene();
            scene.projection = render::perspective(
                60.0F, static_cast<float>(kW) / static_cast<float>(kH), 0.1F, 100.0F);
            scene.ssao.enabled = ssao;
            const render::TextureId t_hzb = make_target(*device, kW, kH);
            const render::TextureId t_ref = make_target(*device, kW, kH);
            std::uint64_t ref_rev = 0U;
            const auto run_combo = [&](render::TextureId dst, const render::Scene3D& sc,
                                       const render::Mat4& w_xf,
                                       const render::ClusterDrawView& cv) {
                const std::uint64_t m_before = device->stats().meshes_culled;
                const std::uint64_t c_before = device->stats().clusters_culled;
                REQUIRE(
                    device->begin_frame({.target = dst, .clear = {0, 0, 0, 1}, .scene = sc}).ok());
                REQUIRE(device->draw_mesh(wall.value(), w_xf, wall_mat).ok());
                REQUIRE(device
                            ->draw_mesh(ord.value(), ord_back, ord_mat, 1U,
                                        render::ShadowCasting::Off, ord_back)
                            .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(cluster.value(), cluster_back, cluster_mat, cv, 1U,
                                                render::ShadowCasting::Off, cluster_back)
                            .ok());
                REQUIRE(device->end_frame().ok());
                const auto img = device->read_texture(dst);
                REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
                return std::tuple{img.value(), device->stats().meshes_culled - m_before,
                                  device->stats().clusters_culled - c_before};
            };
            const auto run_combo_ref = [&](const render::Mat4& w_xf) {
                render::Scene3D ref_sc = scene;
                ref_sc.hzb_origin_revision = ++ref_rev;
                return run_combo(t_ref, ref_sc, w_xf, v_ref);
            };

            const auto [p1, p1_m, p1_c] = run_combo(t_hzb, scene, wall_front, v_hzb);
            (void)p1;
            if (is_sw) {
                CHECK(p1_m == 0U);
                CHECK(p1_c == 0U);
            }
            const auto [occ, occ_m, occ_c] = run_combo(t_hzb, scene, wall_front, v_hzb);
            const auto [occ_ref, occ_ref_m, occ_ref_c] = run_combo_ref(wall_front);
            if (is_sw) {
                CHECK(occ_m == 1U);
                CHECK(occ_c == 1U);
                CHECK(occ_ref_m == 0U);
                CHECK(occ_ref_c == 0U);
            }
            CHECK(pixel_diffs_within(occ, occ_ref, 0) == 0U);

            const auto [dis, dis_m, dis_c] = run_combo(t_hzb, scene, wall_moved, v_hzb);
            const auto [dis_ref, dis_ref_m, dis_ref_c] = run_combo_ref(wall_moved);
            if (is_sw) {
                CHECK(dis_m == 0U);
                CHECK(dis_c == 0U);
                CHECK(dis_ref_m == 0U);
                CHECK(dis_ref_c == 0U);
                if (!ssao) {
                    sw_dis = dis;
                }
            }
            CHECK(pixel_diffs_within(dis, dis_ref, 0) == 0U);
            std::uint32_t red_pixels = 0U;
            std::uint32_t green_pixels = 0U;
            for (std::size_t p = 0; p < dis.pixels.size(); p += 4U) {
                if (dis.pixels[p] > 180U && dis.pixels[p + 1U] < 80U) {
                    ++red_pixels;
                }
                if (dis.pixels[p + 1U] > 180U && dis.pixels[p] < 80U) {
                    ++green_pixels;
                }
            }
            CHECK(red_pixels > 4U);
            CHECK(green_pixels > 4U);
            if (!ssao && sw_dis.has_value()) {
                CHECK(pixel_diffs_within(dis, *sw_dis, 2) <= 24U);
            }

            device->destroy_texture(t_ref);
            device->destroy_texture(t_hzb);
        }

        device->destroy_cluster_mesh(cluster.value());
        device->destroy_mesh(ord.value());
        device->destroy_mesh(wall.value());
    }
}

TEST_CASE("Ordinary HZB bypasses Alpha, DoubleSided, ShadowsOnly, and custom vertex shader draws "
          "across backends") {
    constexpr std::uint32_t kW = 65U;
    constexpr std::uint32_t kH = 49U;
    const QuadClusterMesh wall_src(1.0F, 1.0F);
    const QuadClusterMesh back_src(0.35F, 0.35F);
    const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.85F, 1.0F});
    render::Material3D alpha_mat = solid_material({0.9F, 0.2F, 0.2F, 0.5F});
    alpha_mat.transparency = render::Transparency::Alpha;
    const render::Material3D double_mat = solid_material({0.2F, 0.9F, 0.2F, 1.0F});
    const render::Mat4 wall_front = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 back_hidden = translation_mat(0.0F, 0.0F, -6.0F);
    const float aspect = static_cast<float>(kW) / static_cast<float>(kH);
    const render::Scene3D scene = [&]() {
        render::Scene3D sc = base_scene();
        sc.projection = render::perspective(60.0F, aspect, 0.1F, 100.0F);
        return sc;
    }();

#ifndef __EMSCRIPTEN__
    std::optional<render::Image> sw_lit;
    bool saw_d3d12 = false;
    render::ShaderSource source;
    source.type = render::ShaderType::Spatial;
    source.code = R"(
void vertex() {
    VERTEX.x += 3.8;
}
void fragment() {
    ALBEDO = float3(0.0, 1.0, 0.0) * COLOR.rgb;
    ROUGHNESS = 0.6;
    EMISSION = float3(0.0, 1.0, 0.0) * COLOR.rgb;
}
)";
    auto compiled = slash::shader_compiler::compile(source);
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
#endif

    for (auto& device : slash::test::drawing_devices()) {
        const bool is_sw = device->backend() == render::Backend::Software;
        CAPTURE(render::backend_name(device->backend()));

        auto wall = device->create_mesh(wall_src.vertices, wall_src.indices);
        auto back = device->create_mesh(back_src.vertices, back_src.indices);
        REQUIRE(wall.ok());
        REQUIRE(back.ok());

        const render::TextureId target = make_target(*device, kW, kH);
        REQUIRE(
            device->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
        REQUIRE(device->draw_mesh(wall.value(), wall_front, wall_mat).ok());
        REQUIRE(device->end_frame().ok());

        const std::uint64_t before = device->stats().meshes_culled;
        REQUIRE(
            device->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
        REQUIRE(device->draw_mesh(wall.value(), wall_front, wall_mat).ok());
        REQUIRE(device
                    ->draw_mesh(back.value(), back_hidden, alpha_mat, 1U,
                                render::ShadowCasting::Off, back_hidden)
                    .ok());
        REQUIRE(device
                    ->draw_mesh(back.value(), back_hidden, double_mat, 1U,
                                render::ShadowCasting::DoubleSided, back_hidden)
                    .ok());
        REQUIRE(device
                    ->draw_mesh(back.value(), back_hidden, double_mat, 1U,
                                render::ShadowCasting::ShadowsOnly, back_hidden)
                    .ok());
        REQUIRE(device->end_frame().ok());
        if (is_sw) {
            CHECK(device->stats().meshes_culled - before == 0U);
        }

#ifndef __EMSCRIPTEN__
        saw_d3d12 |= device->backend() == render::Backend::D3D12;
        auto shader = device->create_shader(compiled.value());
        REQUIRE(shader.ok());
        render::Material3D custom_mat;
        custom_mat.shader = shader.value();
        custom_mat.cull = render::CullMode::Disabled;
        const auto draw_displaced = [&](const char* phase, const render::Scene3D& frame_scene) {
            INFO("displaced frame ", std::string_view(phase));
            CAPTURE(frame_scene.lights.size());
            CAPTURE(frame_scene.hzb_origin_revision);
            REQUIRE(
                device->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = frame_scene})
                    .ok());
            REQUIRE(device->draw_mesh(wall.value(), wall_front, wall_mat).ok());
            REQUIRE(device
                        ->draw_mesh(back.value(), back_hidden, custom_mat, 1U,
                                    render::ShadowCasting::Off, back_hidden)
                        .ok());
            REQUIRE(device->end_frame().ok());
            return read_target(*device, target);
        };
        const auto displaced = draw_displaced("displaced", scene);
        std::uint32_t green_pixels = 0U;
        for (std::size_t p = 0; p < displaced.pixels.size(); p += 4U) {
            if (displaced.pixels[p + 1U] > 140U && displaced.pixels[p + 2U] < 90U) {
                ++green_pixels;
            }
        }
        CHECK(green_pixels > 4U);
        render::Scene3D lit = scene;
        lit.post.exposure = 0.125F;
        lit.lights.clear();
        lit.lights.push_back({.type = render::LightType::Omni,
                              .color = {1.0F, 0.0F, 0.0F},
                              .energy = 4.0F,
                              .position = {-3.8F, 0.0F, -4.0F},
                              .range = 1.5F});
        const auto dark = draw_displaced("dark", lit);
        lit.lights.push_back({.type = render::LightType::Omni,
                              .color = {0.0F, 1.0F, 0.0F},
                              .energy = 4.0F,
                              .position = {3.8F, 0.0F, -6.75F},
                              .range = 1.5F});
        const auto illuminated = draw_displaced("illuminated", lit);
        ++lit.hzb_origin_revision;
        const auto fresh = draw_displaced("fresh", lit);
        CHECK(illuminated.pixels == fresh.pixels);
        if (is_sw) {
            sw_lit = illuminated;
        }
        REQUIRE(sw_lit.has_value());
        for (std::size_t y = 23; y <= 25; ++y) {
            for (std::size_t x = 58; x <= 60; ++x) {
                CAPTURE(x);
                CAPTURE(y);
                const std::size_t green = 4 * (y * kW + x) + 1;
                const int value = illuminated.pixels.at(green);
                CAPTURE(value);
                CAPTURE(dark.pixels.at(green));
                CHECK(value > dark.pixels.at(green) + 10);
                CHECK(std::abs(value - sw_lit->pixels.at(green)) <= 2);
            }
        }
        device->destroy_shader(shader.value());
#endif

        device->destroy_texture(target);
        device->destroy_mesh(back.value());
        device->destroy_mesh(wall.value());
    }
#ifndef __EMSCRIPTEN__
    if (slash::platform::environment_variable("SDL_GPU_DRIVER") == "direct3d12" &&
        !slash::platform::environment_variable("SLASH_EXPECT_GPU").empty()) {
        CHECK(saw_d3d12);
    }
#endif
}

TEST_CASE("Multi-LOD ModelInstances3D partial HZB occlusion and shadow pass match SoftwareDevice "
          "across backends") {
    constexpr std::uint32_t kW = 65U;
    constexpr std::uint32_t kH = 49U;
    const QuadClusterMesh wall_src(1.0F, 1.0F);
    const std::vector<render::Vertex3D> floor_v{
        {.position = {-8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {8.0F, -1.0F, -8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {-8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
        {.position = {8.0F, -1.0F, 8.0F}, .normal = {0, 1, 0}, .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> floor_i{0, 1, 2, 1, 3, 2};
    const std::vector<render::Vertex3D> cube_v{
        {.position = {-0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {0.5F, -0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {-0.5F, 0.5F, 0.5F}, .normal = {0, 0, 1}, .rgba = {255, 255, 255, 255}},
        {.position = {-0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {0.5F, -0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
        {.position = {-0.5F, 0.5F, -0.5F}, .normal = {0, 0, -1}, .rgba = {255, 255, 255, 255}},
    };
    const std::vector<std::uint32_t> lod0_i{
        0, 1, 2, 0, 2, 3, 5, 4, 7, 5, 7, 6, 4, 0, 3, 4, 3, 7,
        1, 5, 6, 1, 6, 2, 3, 2, 6, 3, 6, 7, 4, 5, 1, 4, 1, 0,
    };
    const std::vector<std::uint32_t> lod1_i{0, 1, 2, 0, 2, 3, 5, 4, 7, 5, 7, 6};
    const std::array<std::span<const std::uint32_t>, 1> extra_lods{lod1_i};
    const std::array<float, 1> lod_distances{12.0F};

    const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.85F, 1.0F});
    const render::Material3D inst_mat = solid_material({0.95F, 0.65F, 0.1F, 1.0F});
    render::Material3D floor_mat;
    floor_mat.albedo = {0.8F, 0.8F, 0.8F, 1.0F};
    floor_mat.roughness = 1.0F;
    floor_mat.metallic = 0.0F;
    floor_mat.unshaded = false;
    floor_mat.cull = render::CullMode::Disabled;

    const render::Mat4 cam =
        render::look_at({0.0F, 6.0F, 6.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    const render::Mat4 blocker_xf{cam[0],
                                  cam[4],
                                  cam[8],
                                  0.0F,
                                  cam[1],
                                  cam[5],
                                  cam[9],
                                  0.0F,
                                  cam[2],
                                  cam[6],
                                  cam[10],
                                  0.0F,
                                  -((cam[0] * cam[12]) + (cam[1] * cam[13]) + (cam[2] * cam[14])),
                                  -((cam[4] * cam[12]) + (cam[5] * cam[13]) + (cam[6] * cam[14])),
                                  -((cam[8] * cam[12]) + (cam[9] * cam[13]) + (cam[10] * cam[14])),
                                  1.0F};
    const render::Mat4 identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const std::array<render::Mat4, 2> xforms{identity, translation_mat(2.5F, 0.0F, 0.0F)};
    const std::array<render::Mat4, 1> visible_only{translation_mat(2.5F, 0.0F, 0.0F)};

    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.camera = cam;
    scene.projection =
        render::perspective(60.0F, static_cast<float>(kW) / static_cast<float>(kH), 0.05F, 100.0F);
    scene.ambient = {0.2F, 0.2F, 0.2F};
    scene.mesh_lod_threshold = 4.0F;
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.direction = {-1.0F, -0.4F, -0.1F};
    sun.energy = 2.5F;
    sun.shadow = true;
    scene.lights.push_back(sun);

    std::optional<render::Image> sw_img;
    for (auto& device : slash::test::drawing_devices()) {
        const bool is_sw = device->backend() == render::Backend::Software;
        CAPTURE(render::backend_name(device->backend()));

        auto wall = device->create_mesh(wall_src.vertices, wall_src.indices);
        auto floor_m = device->create_mesh(floor_v, floor_i);
        auto cube = device->create_mesh(cube_v, lod0_i, extra_lods, lod_distances);
        auto mat_id = device->create_material(inst_mat);
        REQUIRE(wall.ok());
        REQUIRE(floor_m.ok());
        REQUIRE(cube.ok());
        REQUIRE(mat_id.ok());

        auto multi = device->create_mesh_instances({.mesh = cube.value(),
                                                    .material = mat_id.value(),
                                                    .transforms = xforms,
                                                    .previous_transforms = xforms,
                                                    .shadows = render::ShadowCasting::On,
                                                    .lod = render::kAutoLod});
        auto multi_ref = device->create_mesh_instances({.mesh = cube.value(),
                                                        .material = mat_id.value(),
                                                        .transforms = visible_only,
                                                        .previous_transforms = visible_only,
                                                        .shadows = render::ShadowCasting::On,
                                                        .lod = render::kAutoLod});
        REQUIRE(multi.ok());
        REQUIRE(multi_ref.ok());

        const render::TextureId t = make_target(*device, kW, kH);
        const render::TextureId t_ref = make_target(*device, kW, kH);
        const auto draw_scene = [&](render::TextureId dst, render::MeshInstanceId inst) {
            const std::uint64_t before = device->stats().meshes_culled;
            REQUIRE(
                device->begin_frame({.target = dst, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
            REQUIRE(device
                        ->draw_mesh(wall.value(),
                                    mul(blocker_xf, translation_mat(0.0F, 0.0F, -4.0F)), wall_mat,
                                    1U, render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device
                        ->draw_mesh(floor_m.value(), identity, floor_mat, 1U,
                                    render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device->draw_mesh_instance(inst).ok());
            REQUIRE(device->end_frame().ok());
            const auto img = device->read_texture(dst);
            REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
            return std::pair{img.value(), device->stats().meshes_culled - before};
        };

        const auto [f1, f1_culled] = draw_scene(t, multi.value());
        const auto [f2, f2_culled] = draw_scene(t, multi.value());
        const auto [no_hidden, no_hidden_culled] = draw_scene(t_ref, multi_ref.value());
        (void)f1_culled;
        (void)no_hidden_culled;
        if (is_sw) {
            CHECK(f2_culled == 1U);
            sw_img = f2;
        }
        CHECK(pixel_diffs_within(f1, f2, 0) == 0U);
        CHECK(pixel_diffs_within(f2, no_hidden, 4) > 20U);
        if (sw_img.has_value()) {
            CHECK(pixel_diffs_within(f2, *sw_img, 12) <= 24U);
        }

        device->destroy_texture(t_ref);
        device->destroy_texture(t);
        device->destroy_mesh_instance(multi_ref.value());
        device->destroy_mesh_instance(multi.value());
        device->destroy_material(mat_id.value());
        device->destroy_mesh(cube.value());
        device->destroy_mesh(floor_m.value());
        device->destroy_mesh(wall.value());
    }
}

TEST_CASE("Ordinary HZB handles FSR2 render-scale transition across backends") {
    constexpr std::uint32_t kW = 160U;
    constexpr std::uint32_t kH = 120U;
    const QuadClusterMesh wall_src(4.0F, 4.0F);
    const QuadClusterMesh back_src(0.8F, 0.8F);
    const render::Material3D wall_mat = solid_material({0.2F, 0.2F, 0.85F, 1.0F});
    const render::Material3D back_mat = solid_material({0.1F, 0.9F, 0.2F, 1.0F});
    const render::Mat4 wall_front = translation_mat(0.0F, 0.0F, -2.0F);
    const render::Mat4 wall_moved = translation_mat(5.0F, 0.0F, -2.0F);
    const render::Mat4 back_hidden = translation_mat(0.0F, 0.0F, -6.0F);

    for (auto& device : slash::test::drawing_devices()) {
        const render::Backend backend = device->backend();
        if (backend == render::Backend::OpenGl || backend == render::Backend::OpenGlEs) {
            continue;
        }
        const bool is_sw = backend == render::Backend::Software;
        CAPTURE(render::backend_name(backend));
        auto wall = device->create_mesh(wall_src.vertices, wall_src.indices);
        auto back = device->create_mesh(back_src.vertices, back_src.indices);
        REQUIRE(wall.ok());
        REQUIRE(back.ok());

        const render::TextureId t_hzb = make_target(*device, kW, kH);
        const render::TextureId t_ref = make_target(*device, kW, kH);
        render::Scene3D fsr2_scene = base_scene();
        fsr2_scene.projection = render::perspective(
            60.0F, static_cast<float>(kW) / static_cast<float>(kH), 0.1F, 100.0F);
        fsr2_scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.0F};
        render::Scene3D full_scene = base_scene();
        full_scene.projection = fsr2_scene.projection;

        const auto draw_frame = [&](render::TextureId dst, const render::Scene3D& sc,
                                    const render::Mat4& w_xf) {
            const std::uint64_t before = device->stats().meshes_culled;
            REQUIRE(device->begin_frame({.target = dst, .clear = {0, 0, 0, 1}, .scene = sc}).ok());
            REQUIRE(device->draw_mesh(wall.value(), w_xf, wall_mat).ok());
            REQUIRE(device
                        ->draw_mesh(back.value(), back_hidden, back_mat, 1U,
                                    render::ShadowCasting::Off, back_hidden)
                        .ok());
            REQUIRE(device->end_frame().ok());
            const auto img = device->read_texture(dst);
            REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
            return std::pair{img.value(), device->stats().meshes_culled - before};
        };
        std::uint64_t ref_rev = 0U;
        const auto draw_ref = [&](const render::Scene3D& sc, const render::Mat4& w_xf) {
            render::Scene3D ref_sc = sc;
            ref_sc.hzb_origin_revision = ++ref_rev;
            return draw_frame(t_ref, ref_sc, w_xf);
        };

        for (int f = 0; f < 3; ++f) {
            const auto [hzb_f, hzb_culled] = draw_frame(t_hzb, fsr2_scene, wall_front);
            const auto [ref_f, ref_culled] = draw_ref(fsr2_scene, wall_front);
            if (is_sw) {
                CHECK(hzb_culled == (f == 0 ? 0U : 1U));
                CHECK(ref_culled == 0U);
            }
            CHECK(pixel_diffs_within(hzb_f, ref_f, 0) == 0U);
        }

        const auto [full_hzb, full_hzb_culled] = draw_frame(t_hzb, full_scene, wall_front);
        const auto [full_ref, full_ref_culled] = draw_ref(full_scene, wall_front);
        if (is_sw) {
            CHECK(full_hzb_culled == 0U);
            CHECK(full_ref_culled == 0U);
        }
        CHECK(pixel_diffs_within(full_hzb, full_ref, 0) == 0U);

        const auto [ret_hzb, ret_hzb_culled] = draw_frame(t_hzb, fsr2_scene, wall_moved);
        const auto [ret_ref, ret_ref_culled] = draw_ref(fsr2_scene, wall_moved);
        if (is_sw) {
            CHECK(ret_hzb_culled == 0U);
            CHECK(ret_ref_culled == 0U);
        }
        std::uint32_t ret_green = 0U;
        for (std::size_t p = 0; p < ret_hzb.pixels.size(); p += 4U) {
            if (ret_hzb.pixels[p + 1U] > 180U && ret_hzb.pixels[p + 2U] < 80U) {
                ++ret_green;
            }
        }
        CHECK(ret_green > 20U);
        CHECK(pixel_diffs_within(ret_hzb, ret_ref, 0) == 0U);

        const auto [next_hzb, next_hzb_culled] = draw_frame(t_hzb, fsr2_scene, wall_front);
        const auto [next_ref, next_ref_culled] = draw_ref(fsr2_scene, wall_front);
        if (is_sw) {
            CHECK(next_hzb_culled == 0U);
            CHECK(next_ref_culled == 0U);
        }
        CHECK(pixel_diffs_within(next_hzb, next_ref, 0) == 0U);

        const auto [reprimed_hzb, reprimed_hzb_culled] = draw_frame(t_hzb, fsr2_scene, wall_front);
        const auto [reprimed_ref, reprimed_ref_culled] = draw_ref(fsr2_scene, wall_front);
        if (is_sw) {
            CHECK(reprimed_hzb_culled == 1U);
            CHECK(reprimed_ref_culled == 0U);
        }
        CHECK(pixel_diffs_within(reprimed_hzb, reprimed_ref, 0) == 0U);

        device->destroy_texture(t_ref);
        device->destroy_texture(t_hzb);
        device->destroy_mesh(back.value());
        device->destroy_mesh(wall.value());
    }
}

TEST_CASE("PreOpaque depth masks visibility draws after ordinary HZB rescue") {
    constexpr std::uint32_t kW = 65;
    constexpr std::uint32_t kH = 49;
    const QuadClusterMesh wall_src(1.2F, 1.2F);
    const QuadClusterMesh object_src(0.35F, 0.35F);
    for (auto& device : slash::test::drawing_devices()) {
        const auto backend = device->backend();
        if (backend == render::Backend::OpenGl || backend == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(backend));
        const auto wall = device->create_mesh(wall_src.vertices, wall_src.indices);
        const auto object = device->create_mesh(object_src.vertices, object_src.indices);
        const auto cluster = device->create_cluster_mesh(object_src.desc());
        REQUIRE(wall.ok());
        REQUIRE(object.ok());
        REQUIRE(cluster.ok());
        for (bool prepass : {false, true}) {
            CAPTURE(prepass);
            auto scene = base_scene();
            scene.projection = render::perspective(
                60.0F, static_cast<float>(kW) / static_cast<float>(kH), 0.1F, 100.0F);
            scene.camera_layer_mask = 1;
            scene.ssao.enabled = prepass;
            scene.effect_textures.push_back({.name = "depth_mask"});
            scene.mesh_passes.push_back({.callback = render::EffectCallback::PreOpaque,
                                         .layer_mask = 2U,
                                         .output = 0,
                                         .clear_output = true,
                                         .depth_test = true,
                                         .depth_write = true});
            const auto target = make_target(*device, kW, kH);
            const auto draw = [&](float wall_x, bool coplanar = false) {
                REQUIRE(
                    device->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene})
                        .ok());
                REQUIRE(device
                            ->draw_mesh(object.value(),
                                        coplanar ? translation_mat(1.2F, 0, -6)
                                                 : translation_mat(0.4F, 0, -2),
                                        solid_material({1, 1, 1, 1}), 2U,
                                        render::ShadowCasting::Off)
                            .ok());
                REQUIRE(device
                            ->draw_mesh(wall.value(), translation_mat(wall_x, 0, -2),
                                        solid_material({0, 0, 1, 1}), 1U,
                                        render::ShadowCasting::Off)
                            .ok());
                REQUIRE(device
                            ->draw_mesh(object.value(), translation_mat(-0.75F, 0, -6),
                                        solid_material({1, 0, 0, 1}), 1U,
                                        render::ShadowCasting::Off)
                            .ok());
                REQUIRE(device
                            ->draw_cluster_mesh(cluster.value(), translation_mat(1.2F, 0, -6),
                                                solid_material({0, 1, 0, 1}),
                                                default_view(kH, false), 1U,
                                                render::ShadowCasting::Off)
                            .ok());
                const auto end = device->end_frame();
                REQUIRE_MESSAGE(end.ok(), (end.ok() ? "" : end.error().message));
                return read_target(*device, target);
            };
            const auto vis = device->stats().visibility_draws;
            draw(0);
            const auto before = device->stats().meshes_culled;
            const auto hidden = draw(0);
            if (backend == render::Backend::Software) {
                CHECK(device->stats().meshes_culled > before);
            }
            const auto rescued = draw(3.2F);
            ++scene.hzb_origin_revision;
            const auto fresh = draw(3.2F);
            CHECK(device->stats().visibility_draws == vis + 4U);
            CHECK(pixel_diffs_within(rescued, fresh, 0) == 0);
            constexpr auto kObject = 4U * (24U * kW + 27U);
            constexpr auto kMask = 4U * (24U * kW + 40U);
            CHECK(hidden.pixels[kObject] == 0);
            CHECK(rescued.pixels[kObject] == 255);
            for (const auto* image : {&rescued, &fresh}) {
                CHECK(image->pixels[kMask] == 0);
                CHECK(image->pixels[kMask + 1] == 0);
                CHECK(image->pixels[kMask + 2] == 0);
            }
            ++scene.hzb_origin_revision;
            const auto equal_depth = draw(3.2F, true);
            CHECK(equal_depth.pixels[kMask + 1] == 0);
            scene.mesh_passes.front().depth_write = false;
            ++scene.hzb_origin_revision;
            const auto visible = draw(3.2F, true);
            CHECK(visible.pixels[kMask + 1] == 255);
            device->destroy_texture(target);
        }
        device->destroy_cluster_mesh(cluster.value());
        device->destroy_mesh(object.value());
        device->destroy_mesh(wall.value());
    }
}
