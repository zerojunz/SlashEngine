#include "../engine/render/src/cluster_cull.hpp"
#include "../engine/render/src/hzb.hpp"
#include "devices.hpp"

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
#include <tuple>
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
    REQUIRE(img.ok());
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
    for (const auto [w, h] : {std::pair{8U, 8U}, std::pair{16U, 12U}, std::pair{7U, 5U},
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
    const detail::HzbPyramidView full_wall{
        .data = pyramid,
        .width = kW,
        .height = kH,
        .levels = detail::hzb_mip_levels(kW, kH),
        .offsets = detail::hzb_level_offsets(kW, kH),
    };
    const render::Mat4 ortho = render::orthogonal(4.0F, 1.0F, 1.0F, 10.0F);

    CHECK(detail::hzb_aabb_occluded(ortho, {-0.5F, -0.5F, -6.0F}, {0.5F, 0.5F, -5.0F}, full_wall));
    CHECK_FALSE(
        detail::hzb_aabb_occluded(ortho, {-0.5F, -0.5F, -3.0F}, {0.5F, 0.5F, -2.0F}, full_wall));
    CHECK_FALSE(
        detail::hzb_aabb_occluded(ortho, {-0.5F, -0.5F, -4.0F}, {0.5F, 0.5F, -3.7F}, full_wall));
    CHECK_FALSE(
        detail::hzb_aabb_occluded(ortho, {-0.5F, -0.5F, -2.0F}, {0.5F, 0.5F, 0.5F}, full_wall));

    const render::Mat4 scaled_visible = mul(ortho, scale_mat(1.0F, 1.0F, 0.25F));
    CHECK_FALSE(detail::hzb_aabb_occluded(scaled_visible, {-0.5F, -0.5F, -6.0F},
                                          {0.5F, 0.5F, -5.0F}, full_wall));
    const render::Mat4 scaled_occluded = mul(ortho, scale_mat(1.0F, 1.0F, 1.25F));
    CHECK(detail::hzb_aabb_occluded(scaled_occluded, {-0.5F, -0.5F, -6.0F}, {0.5F, 0.5F, -5.0F},
                                    full_wall));

    const render::Mat4 persp = render::perspective(60.0F, 1.0F, 1.0F, 20.0F);
    CHECK_FALSE(
        detail::hzb_aabb_occluded(persp, {-0.5F, -0.5F, -2.0F}, {0.5F, 0.5F, 0.5F}, full_wall));

    depth.assign(std::size_t{kW} * kH, 0.5F);
    detail::build_hzb_cpu(depth, kW, kH, pyramid);
    CHECK_FALSE(
        detail::hzb_aabb_occluded(ortho, {-0.5F, -0.5F, -6.0F}, {0.5F, 0.5F, -5.5F}, full_wall));

    depth.assign(std::size_t{kW} * kH, 0.7F);
    depth[(std::size_t{8} * kW) + 8U] = 0.0F;
    detail::build_hzb_cpu(depth, kW, kH, pyramid);
    CHECK_FALSE(
        detail::hzb_aabb_occluded(ortho, {-0.5F, -0.5F, -6.0F}, {0.5F, 0.5F, -5.0F}, full_wall));
    CHECK(
        detail::hzb_aabb_occluded(ortho, {-1.5F, -1.5F, -6.0F}, {-0.5F, -0.5F, -5.0F}, full_wall));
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
    auto dev_hzb = render::create_software_device();
    auto dev_ref = render::create_software_device();
    const render::TextureId t_hzb = make_target(*dev_hzb, 64, 64);
    const render::TextureId t_ref = make_target(*dev_ref, 64, 64);
    const render::MeshId floor_hzb = make_quad_mesh(*dev_hzb, 6.0F, 6.0F);
    const render::MeshId floor_ref = make_quad_mesh(*dev_ref, 6.0F, 6.0F);
    const render::MeshId wall_hzb = make_quad_mesh(*dev_hzb, 2.5F, 2.5F);
    const render::MeshId wall_ref = make_quad_mesh(*dev_ref, 2.5F, 2.5F);
    const QuadClusterMesh caster_src(0.8F, 0.8F);
    const render::ClusterMeshId c_hzb = dev_hzb->create_cluster_mesh(caster_src.desc()).value();
    const render::ClusterMeshId c_ref = dev_ref->create_cluster_mesh(caster_src.desc()).value();

    render::Material3D floor_mat;
    floor_mat.albedo = {0.9F, 0.9F, 0.9F, 1.0F};
    floor_mat.cull = render::CullMode::Disabled;
    const render::Material3D wall_mat = solid_material({0.2F, 0.4F, 0.7F, 1.0F});
    const render::Material3D caster_mat = solid_material({0.8F, 0.1F, 0.1F, 1.0F});
    const render::Material3D alpha_mat =
        solid_material({0.1F, 0.9F, 0.1F, 0.5F}, render::Transparency::Alpha);

    const auto run = [&](render::RenderDevice& dev, render::TextureId target, render::MeshId floor,
                         render::MeshId wall, render::ClusterMeshId cluster, bool culling) {
        render::Scene3D scene = base_scene();
        scene.lights.front().shadow = true;
        scene.lights.front().direction = {0.4F, 0.0F, -1.0F};
        REQUIRE(
            dev.begin_frame({.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(dev.draw_mesh(floor, translation_mat(0.0F, 0.0F, -14.0F), floor_mat).ok());
        REQUIRE(dev.draw_mesh(wall, translation_mat(0.0F, 0.0F, -4.0F), wall_mat).ok());
        REQUIRE(dev.draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -10.0F), caster_mat,
                                      default_view(64, culling), 1U, render::ShadowCasting::On)
                    .ok());
        REQUIRE(dev.draw_cluster_mesh(cluster, translation_mat(0.0F, 0.0F, -8.0F), alpha_mat,
                                      default_view(64, culling), 1U, render::ShadowCasting::Off)
                    .ok());
        REQUIRE(dev.end_frame().ok());
    };

    std::pair<std::uint64_t, std::uint64_t> last_hzb{};
    for (int f = 0; f < 2; ++f) {
        const auto before = dev_hzb->stats();
        run(*dev_hzb, t_hzb, floor_hzb, wall_hzb, c_hzb, true);
        const auto after = dev_hzb->stats();
        last_hzb = {after.clusters_drawn - before.clusters_drawn,
                    after.clusters_culled - before.clusters_culled};
        run(*dev_ref, t_ref, floor_ref, wall_ref, c_ref, false);
    }
    CHECK(last_hzb.first == 1U);
    CHECK(last_hzb.second == 1U);
    CHECK(diff_bytes(read_target(*dev_hzb, t_hzb), read_target(*dev_ref, t_ref)) == 0U);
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
