#if defined(SLASH_RENDER_TEST_HOOKS) && !defined(__EMSCRIPTEN__)
#include "../engine/render/src/gpu_device.hpp"
#endif
#include "../engine/render/src/small_triangles.hpp"
#include "../engine/render/src/visibility.hpp"
#include "devices.hpp"

#include "slash/render/compositor.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#ifndef __EMSCRIPTEN__
#include "slash/shader_compiler/shader_compiler.hpp"
#else
#include "../engine/render/src/webgpu_device.hpp"

#include <emscripten.h>
#include <emscripten/em_js.h>
#endif

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = slash::render::detail;
#ifndef __EMSCRIPTEN__
namespace shader_compiler = slash::shader_compiler;
#endif

namespace {

using Float3 = std::array<float, 3>;
using Float4 = std::array<float, 4>;
using Mat4 = render::Mat4;

constexpr Mat4 kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

Mat4 translation(float x, float y, float z) {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
}

Mat4 rotation_y(float radians) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    return {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
}

std::array<int, 4> pixel(const render::Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    return {image.pixels.at(at), image.pixels.at(at + 1), image.pixels.at(at + 2),
            image.pixels.at(at + 3)};
}

std::pair<int, int> differing(const render::Image& a, const render::Image& b, int tolerance = 0) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    int count = 0;
    int worst = 0;
    for (std::uint32_t y = 0; y < a.height; ++y) {
        for (std::uint32_t x = 0; x < a.width; ++x) {
            const auto p = pixel(a, x, y);
            const auto q = pixel(b, x, y);
            int max_delta = 0;
            for (std::size_t c = 0; c < 4; ++c) {
                max_delta = std::max(max_delta, std::abs(p.at(c) - q.at(c)));
            }
            if (max_delta > tolerance) {
                ++count;
            }
            worst = std::max(worst, max_delta);
        }
    }
    return {count, worst};
}

struct Geometry {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<render::ClusterGroupDesc> groups;
    std::vector<render::ClusterDesc> clusters;

    [[nodiscard]] render::ClusterMeshDesc cluster_desc() const {
        return {.vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
    }
};

void finalize_single_cluster(Geometry& g) {
    Float3 low{1.0e9F, 1.0e9F, 1.0e9F};
    Float3 high{-1.0e9F, -1.0e9F, -1.0e9F};
    for (const auto& v : g.vertices) {
        for (std::size_t k = 0; k < 3; ++k) {
            low.at(k) = std::min(low.at(k), v.position.at(k));
            high.at(k) = std::max(high.at(k), v.position.at(k));
        }
    }
    const Float3 center{(low[0] + high[0]) * 0.5F, (low[1] + high[1]) * 0.5F,
                        (low[2] + high[2]) * 0.5F};
    float radius = 0.0F;
    for (const auto& v : g.vertices) {
        const float dx = v.position[0] - center[0];
        const float dy = v.position[1] - center[1];
        const float dz = v.position[2] - center[2];
        radius = std::max(radius, std::sqrt((dx * dx) + (dy * dy) + (dz * dz)));
    }
    g.groups = {{.center = center, .radius = radius, .error = std::numeric_limits<float>::max()}};
    g.clusters = {{.first_index = 0,
                   .index_count = static_cast<std::uint32_t>(g.indices.size()),
                   .center = center,
                   .radius = radius,
                   .cone_apex = center,
                   .cone_axis = {0.0F, 0.0F, -1.0F},
                   .cone_cutoff = 1.0F,
                   .refined = -1,
                   .group = 0}};
}

Geometry make_quad_geometry(float half_w, float half_h, float uv_scale = 1.0F) {
    Geometry g;
    g.vertices = {
        {.position = {-half_w, -half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, uv_scale}},
        {.position = {half_w, -half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {uv_scale, uv_scale}},
        {.position = {half_w, half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {uv_scale, 0.0F}},
        {.position = {-half_w, half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 0.0F}},
    };
    g.indices = {0, 2, 1, 0, 3, 2};
    finalize_single_cluster(g);
    return g;
}

Geometry make_cube_geometry(float half = 0.5F) {
    struct Face {
        Float3 n;
        Float3 u;
        Float3 up;
    };
    const std::array<Face, 6> faces{{
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
        {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
        {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
        {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
    }};
    Geometry g;
    for (const Face& f : faces) {
        const auto corner = [&](float s, float t) {
            return render::Vertex3D{
                .position = {(f.n[0] * half) + (((f.u[0] * s) + (f.up[0] * t)) * half),
                             (f.n[1] * half) + (((f.u[1] * s) + (f.up[1] * t)) * half),
                             (f.n[2] * half) + (((f.u[2] * s) + (f.up[2] * t)) * half)},
                .normal = f.n,
                .tangent = {f.u[0], f.u[1], f.u[2], 1.0F},
                .uv = {(s + 1.0F) * 0.5F, (1.0F - t) * 0.5F}};
        };
        const auto base = static_cast<std::uint32_t>(g.vertices.size());
        g.vertices.push_back(corner(-1, 1));
        g.vertices.push_back(corner(1, 1));
        g.vertices.push_back(corner(1, -1));
        g.vertices.push_back(corner(-1, -1));
        g.indices.insert(g.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    finalize_single_cluster(g);
    return g;
}

Geometry make_floor_geometry(float half = 5.0F, float uv_scale = 4.0F) {
    Geometry g;
    g.vertices = {
        {.position = {-half, 0.0F, -half},
         .normal = {0.0F, 1.0F, 0.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 0.0F}},
        {.position = {half, 0.0F, -half},
         .normal = {0.0F, 1.0F, 0.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {uv_scale, 0.0F}},
        {.position = {half, 0.0F, half},
         .normal = {0.0F, 1.0F, 0.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {uv_scale, uv_scale}},
        {.position = {-half, 0.0F, half},
         .normal = {0.0F, 1.0F, 0.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, uv_scale}},
    };
    g.indices = {0, 2, 1, 0, 3, 2};
    finalize_single_cluster(g);
    return g;
}

render::ClusterDrawView default_cluster_view(bool cull = false) {
    return {.camera = {0.0F, 0.0F, 3.0F},
            .projection = 1.0F,
            .height = 64.0F,
            .near = 0.05F,
            .threshold = 1.0F,
            .scale = 1.0F,
            .plane_count = 0,
            .cull_back_faces = cull,
            .enable_culling = cull};
}

render::TextureId make_target(render::RenderDevice& device, std::uint32_t w, std::uint32_t h) {
    auto made = device.create_texture(
        {.width = w, .height = h, .render_target = true, .format = render::TextureFormat::Rgba8});
    REQUIRE(made.ok());
    return made.value();
}

render::TextureId make_checker_texture(render::RenderDevice& device, std::uint32_t size = 64,
                                       bool mipmaps = true) {
    render::Image base{.width = size, .height = size, .pixels = {}};
    base.pixels.resize(std::size_t{size} * size * 4);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const bool odd = (((x / 4U) + (y / 4U)) & 1U) != 0U;
            const std::size_t at = (std::size_t{y} * size + x) * 4;
            base.pixels[at] = odd ? 220 : 40;
            base.pixels[at + 1] = odd ? 80 : 190;
            base.pixels[at + 2] = odd ? 45 : 235;
            base.pixels[at + 3] = 255;
        }
    }
    std::vector<std::uint8_t> upload = base.pixels;
    if (mipmaps) {
        auto chain = render::generate_mip_chain(base, {.mode = render::MipMode::Srgb});
        REQUIRE(chain.ok());
        upload = std::move(chain).value();
    }
    auto made = device.create_texture({.width = size,
                                       .height = size,
                                       .filter = render::Filter::Linear,
                                       .render_target = false,
                                       .format = render::TextureFormat::Rgba8,
                                       .mip_levels = mipmaps ? 0U : 1U,
                                       .srgb = true},
                                      upload);
    REQUIRE(made.ok());
    return made.value();
}

render::TextureId make_normal_texture(render::RenderDevice& device, std::uint32_t size = 32) {
    render::Image base{.width = size, .height = size, .pixels = {}};
    base.pixels.resize(std::size_t{size} * size * 4);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const std::size_t at = (std::size_t{y} * size + x) * 4;
            const auto nx = static_cast<std::uint8_t>(128 + (((x / 4U) & 1U) != 0U ? 48 : -48));
            const auto ny = static_cast<std::uint8_t>(128 + (((y / 4U) & 1U) != 0U ? 36 : -36));
            base.pixels[at] = nx;
            base.pixels[at + 1] = ny;
            base.pixels[at + 2] = 240;
            base.pixels[at + 3] = 255;
        }
    }
    auto chain = render::generate_mip_chain(base, {.mode = render::MipMode::Normal});
    REQUIRE(chain.ok());
    auto made = device.create_texture({.width = size,
                                       .height = size,
                                       .filter = render::Filter::Linear,
                                       .render_target = false,
                                       .format = render::TextureFormat::Rgba8,
                                       .mip_levels = 0U},
                                      chain.value());
    REQUIRE(made.ok());
    return made.value();
}

render::TextureId make_roughness_texture(render::RenderDevice& device, std::uint32_t size = 32) {
    render::Image base{.width = size, .height = size, .pixels = {}};
    base.pixels.resize(std::size_t{size} * size * 4);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const std::size_t at = (std::size_t{y} * size + x) * 4;
            const auto r = static_cast<std::uint8_t>(40 + (x * 180 / size));
            base.pixels[at] = r;
            base.pixels[at + 1] = r;
            base.pixels[at + 2] = r;
            base.pixels[at + 3] = 255;
        }
    }
    auto chain = render::generate_mip_chain(base, {.mode = render::MipMode::Linear});
    REQUIRE(chain.ok());
    auto made = device.create_texture({.width = size,
                                       .height = size,
                                       .filter = render::Filter::Linear,
                                       .render_target = false,
                                       .format = render::TextureFormat::Rgba8,
                                       .mip_levels = 0U},
                                      chain.value());
    REQUIRE(made.ok());
    return made.value();
}

std::shared_ptr<const render::Image> make_decal_image(std::uint32_t w, std::uint32_t h) {
    auto img = std::make_shared<render::Image>();
    img->width = w;
    img->height = h;
    img->pixels.resize(std::size_t{w} * h * 4);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t at = (std::size_t{y} * w + x) * 4;
            img->pixels[at] = x < w / 2 ? 235 : 35;
            img->pixels[at + 1] = y < h / 2 ? 60 : 210;
            img->pixels[at + 2] = 45;
            img->pixels[at + 3] = 255;
        }
    }
    return img;
}

render::Scene3D base_scene() {
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.camera = render::look_at({0.0F, 1.2F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 40.0F);
    scene.ambient = {0.2F, 0.22F, 0.25F};
    scene.ambient_energy = 1.0F;
    scene.lights.push_back({.type = render::LightType::Directional,
                            .color = {1.0F, 0.96F, 0.9F},
                            .energy = 1.4F,
                            .direction = {0.4F, -0.8F, -0.5F}});
    return scene;
}

render::Image render_pair(
    const render::Scene3D& scene, const Geometry& geom, const Mat4& model,
    const render::Material3D& mat, std::uint32_t size, bool clustered, std::uint64_t& out_vis_draws,
    const std::function<void(render::RenderDevice&)>& setup_textures = {},
    const std::optional<Mat4>& previous = std::nullopt,
    const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>>& extra_ordinary =
        {}) {
    auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const render::TextureId target = make_target(*device, size, size);
    if (setup_textures) {
        setup_textures(*device);
    }
    render::MeshId ordinary_mesh = render::MeshId::None;
    render::ClusterMeshId cluster_mesh = render::ClusterMeshId::None;
    if (clustered) {
        auto cm = device->create_cluster_mesh(geom.cluster_desc());
        REQUIRE(cm.ok());
        cluster_mesh = cm.value();
    } else {
        auto mm = device->create_mesh(geom.vertices, geom.indices);
        REQUIRE(mm.ok());
        ordinary_mesh = mm.value();
    }
    std::vector<render::MeshId> extras;
    for (const auto& [eg, _] : extra_ordinary) {
        auto em = device->create_mesh(eg.vertices, eg.indices);
        REQUIRE(em.ok());
        extras.push_back(em.value());
    }
    const render::Color clear{.r = 0.08F, .g = 0.1F, .b = 0.14F, .a = 1.0F};
    REQUIRE(device->begin_frame({.target = target, .clear = clear, .scene = scene}).ok());
    if (clustered) {
        REQUIRE(device
                    ->draw_cluster_mesh(cluster_mesh, model, mat, default_cluster_view(false), 1U,
                                        render::ShadowCasting::On, previous)
                    .ok());
    } else {
        REQUIRE(
            device->draw_mesh(ordinary_mesh, model, mat, 1U, render::ShadowCasting::On, previous)
                .ok());
    }
    for (std::size_t i = 0; i < extra_ordinary.size(); ++i) {
        REQUIRE(device
                    ->draw_mesh(extras[i], extra_ordinary[i].second.first,
                                extra_ordinary[i].second.second)
                    .ok());
    }
    REQUIRE(device->end_frame().ok());
    out_vis_draws = device->stats().visibility_draws;
    auto img = device->read_texture(target);
    REQUIRE(img.ok());
    return std::move(img).value();
}

#ifndef __EMSCRIPTEN__
render::CompiledShader compile_spatial_shader() {
    render::ShaderSource source;
    source.path = "shaders/vis_bypass_spatial.hlsl";
    source.type = render::ShaderType::Spatial;
    source.code = R"(
void fragment() {
    ALBEDO = float3(0.2, 0.7, 0.9);
}
)";
    auto compiled = shader_compiler::compile(source);
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
    return std::move(compiled).value();
}

render::CompiledShader compile_compositor_tint_shader() {
    render::ShaderSource source;
    source.path = "shaders/vis_compositor_tint.hlsl";
    source.type = render::ShaderType::Compositor;
    source.code = R"(
void fragment() {
    float4 c = screen_texture(SCREEN_UV);
    float d = depth_texture(SCREEN_UV);
    float4 nr = normal_roughness_texture(SCREEN_UV);
    COLOR = float4(c.rgb * float3(1.0, 0.85, 0.7) + float3(d * 0.05, nr.g * 0.05, 0.03), c.a);
}
)";
    auto compiled = shader_compiler::compile(source);
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
    return std::move(compiled).value();
}
#endif

}

TEST_CASE("analytic visibility barycentrics match perspective projection and derivatives") {
    constexpr std::uint32_t kW = 64;
    constexpr std::uint32_t kH = 48;
    const float inv_w = 1.0F / static_cast<float>(kW);
    const float inv_h = 1.0F / static_cast<float>(kH);
    const Mat4 vp = render::multiply(
        render::perspective(60.0F, static_cast<float>(kW) / kH, 0.1F, 40.0F),
        render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}));
    const auto project = [&](Float3 p) -> Float4 {
        Float4 c{};
        for (std::size_t row = 0; row < 4; ++row) {
            c.at(row) = (vp.at(row) * p[0]) + (vp.at(4 + row) * p[1]) + (vp.at(8 + row) * p[2]) +
                        vp.at(12 + row);
        }
        return c;
    };

    const Float4 c0 = project({-1.0F, -1.0F, 0.5F});
    const Float4 c1 = project({0.1F, 1.1F, -0.5F});
    const Float4 c2 = project({1.2F, -0.8F, -1.5F});

    const float px = 31.5F;
    const float py = 23.5F;
    const detail::VisBarycentrics bary =
        detail::eval_vis_barycentrics(c0, c1, c2, px, py, inv_w, inv_h);
    REQUIRE(bary.valid);
    CHECK(bary.front);
    CHECK(bary.b[0] + bary.b[1] + bary.b[2] == doctest::Approx(1.0F).epsilon(1.0e-5F));
    CHECK(bary.b[0] > 0.0F);
    CHECK(bary.b[1] > 0.0F);
    CHECK(bary.b[2] > 0.0F);

    const float eps = 0.01F;
    const detail::VisBarycentrics bx_p =
        detail::eval_vis_barycentrics(c0, c1, c2, px + eps, py, inv_w, inv_h);
    const detail::VisBarycentrics bx_m =
        detail::eval_vis_barycentrics(c0, c1, c2, px - eps, py, inv_w, inv_h);
    const detail::VisBarycentrics by_p =
        detail::eval_vis_barycentrics(c0, c1, c2, px, py + eps, inv_w, inv_h);
    const detail::VisBarycentrics by_m =
        detail::eval_vis_barycentrics(c0, c1, c2, px, py - eps, inv_w, inv_h);
    for (std::size_t k = 0; k < 3; ++k) {
        const float fd_x = (bx_p.b.at(k) - bx_m.b.at(k)) / (2.0F * eps);
        const float fd_y = (by_p.b.at(k) - by_m.b.at(k)) / (2.0F * eps);
        CHECK(bary.db_dx.at(k) == doctest::Approx(fd_x).epsilon(1.0e-3F));
        CHECK(bary.db_dy.at(k) == doctest::Approx(fd_y).epsilon(1.0e-3F));
    }

    const detail::VisBarycentrics flipped =
        detail::eval_vis_barycentrics(c0, c2, c1, px, py, inv_w, inv_h);
    REQUIRE(flipped.valid);
    CHECK_FALSE(flipped.front);
    CHECK(flipped.b[0] == doctest::Approx(bary.b[0]).epsilon(1.0e-5F));
    CHECK(flipped.b[1] == doctest::Approx(bary.b[2]).epsilon(1.0e-5F));
    CHECK(flipped.b[2] == doctest::Approx(bary.b[1]).epsilon(1.0e-5F));

    const detail::VisBarycentrics degenerate =
        detail::eval_vis_barycentrics(c0, c0, c1, px, py, inv_w, inv_h);
    CHECK_FALSE(degenerate.valid);
    CHECK(std::isfinite(degenerate.b[0]));
    CHECK(std::isfinite(degenerate.db_dx[0]));
    CHECK(std::isfinite(degenerate.db_dy[0]));

    const detail::VisBarycentrics zero_w =
        detail::eval_vis_barycentrics({0.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                                      {0.0F, 0.0F, 0.0F, 0.0F}, px, py, inv_w, inv_h);
    CHECK_FALSE(zero_w.valid);

    const Float4 behind0 = project({-1.5F, -1.5F, 5.0F});
    const Float4 front1 = project({0.0F, 1.5F, 0.0F});
    const Float4 front2 = project({1.5F, -1.5F, 0.0F});
    const detail::VisBarycentrics clipped =
        detail::eval_vis_barycentrics(behind0, front1, front2, px, py, inv_w, inv_h);
    REQUIRE(clipped.valid);
    CHECK(clipped.front);
    CHECK(clipped.b[0] + clipped.b[1] + clipped.b[2] == doctest::Approx(1.0F).epsilon(1.0e-4F));
}

TEST_CASE("is_visibility_eligible enforces Forward+ opaque contract") {
    render::Scene3D scene = base_scene();
    detail::MeshDraw draw;
    draw.layers = 1U;
    draw.shadows = render::ShadowCasting::On;
    draw.material.transparency = render::Transparency::Disabled;
    draw.material.shader = render::ShaderId::None;

    CHECK(detail::is_visibility_eligible(scene, draw, true));
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, false));

    scene.method = render::RenderMethod::Compatibility;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.method = render::RenderMethod::ForwardPlus;

    scene.capture = render::ProbeCapture{};
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.capture.reset();

    scene.path_trace = render::PathTrace3D{};
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.path_trace.reset();

    scene.sdfgi.enabled = true;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.sdfgi.enabled = false;

    scene.ray_tracing.shadows = true;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.ray_tracing.shadows = false;

    scene.ray_tracing.ambient_occlusion = true;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.ray_tracing.ambient_occlusion = false;

    scene.ray_tracing.reflections = true;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.ray_tracing.reflections = false;

    scene.ray_tracing.global_illumination = true;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.ray_tracing.global_illumination = false;

    scene.ray_tracing.many_lights = true;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.ray_tracing.many_lights = false;

    CHECK(detail::is_visibility_eligible(scene, draw, true));

    scene.camera_layer_mask = 2U;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    scene.camera_layer_mask = render::kRenderLayers;

    for (const auto mode : {render::Transparency::Alpha, render::Transparency::AlphaScissor,
                            render::Transparency::AlphaHash}) {
        draw.material.transparency = mode;
        CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    }
    draw.material.transparency = render::Transparency::Disabled;

    draw.material.shader =
        static_cast<render::ShaderId>(1U); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    draw.material.shader = render::ShaderId::None;

    draw.material.terrain.enabled = true;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
    draw.material.terrain.enabled = false;

    draw.shadows = render::ShadowCasting::ShadowsOnly;
    CHECK_FALSE(detail::is_visibility_eligible(scene, draw, true));
}

TEST_CASE("SoftwareDevice visibility buffer matches ordinary mesh across Forward+ features") {
    constexpr std::uint32_t kSize = 64;

    SUBCASE("textured PBR with mipmaps and normal/roughness maps") {
        const Geometry geom = make_quad_geometry(1.2F, 1.2F, 3.0F);
        const Mat4 model = rotation_y(0.45F);
        const render::Scene3D scene = base_scene();
        render::Material3D mat;
        mat.metallic = 0.25F;
        mat.roughness = 0.85F;
        mat.normal_scale = 1.0F;
        const auto setup = [&](render::RenderDevice& device) {
            mat.albedo_texture = {.texture = make_checker_texture(device, 64, true),
                                  .repeat = true};
            mat.normal_texture = {.texture = make_normal_texture(device, 32), .repeat = true};
            mat.roughness_texture = {.texture = make_roughness_texture(device, 32), .repeat = true};
        };
        std::uint64_t ord_vis = 0;
        std::uint64_t clu_vis = 0;
        const render::Image ord =
            render_pair(scene, geom, model, mat, kSize, false, ord_vis, setup);
        const render::Image clu = render_pair(scene, geom, model, mat, kSize, true, clu_vis, setup);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 1U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "textured PBR mismatch count=", diff, " worst=", worst);
    }

    SUBCASE("decals on visibility-buffered geometry") {
        const Geometry geom = make_floor_geometry(4.0F, 2.0F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 3.2F, 3.2F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        render::Decal3D decal;
        decal.size = {3.0F, 2.0F, 3.0F};
        decal.albedo = make_decal_image(32, 32);
        scene.decals.decals.push_back(decal);
        render::Material3D mat;
        mat.albedo = {0.7F, 0.7F, 0.7F, 1.0F};
        mat.roughness = 0.6F;
        std::uint64_t ord_vis = 0;
        std::uint64_t clu_vis = 0;
        const render::Image ord = render_pair(scene, geom, kIdentity, mat, kSize, false, ord_vis);
        const render::Image clu = render_pair(scene, geom, kIdentity, mat, kSize, true, clu_vis);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 1U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "decal mismatch count=", diff, " worst=", worst);
    }

    SUBCASE("SSAO and SSR reflections") {
        const Geometry geom = make_floor_geometry(4.0F, 1.0F);
        const Geometry box = make_cube_geometry(0.6F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 2.2F, 3.5F}, {0.0F, 0.2F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.ssao.enabled = true;
        scene.ssao.radius = 1.0F;
        scene.ssao.intensity = 2.0F;
        scene.ssr.enabled = true;
        scene.ssr.max_steps = 16;
        render::Material3D floor_mat;
        floor_mat.albedo = {0.8F, 0.82F, 0.85F, 1.0F};
        floor_mat.metallic = 0.5F;
        floor_mat.roughness = 0.2F;
        render::Material3D box_mat;
        box_mat.albedo = {0.9F, 0.2F, 0.15F, 1.0F};
        box_mat.roughness = 0.5F;
        const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>> extras{
            {box, {translation(0.0F, 0.6F, 0.0F), box_mat}}};
        std::uint64_t ord_vis = 0;
        std::uint64_t clu_vis = 0;
        const render::Image ord = render_pair(scene, geom, kIdentity, floor_mat, kSize, false,
                                              ord_vis, {}, std::nullopt, extras);
        const render::Image clu = render_pair(scene, geom, kIdentity, floor_mat, kSize, true,
                                              clu_vis, {}, std::nullopt, extras);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 1U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "SSAO+SSR mismatch count=", diff, " worst=", worst);
    }

    SUBCASE("subsurface scattering") {
        const Geometry geom = make_cube_geometry(0.8F);
        render::Scene3D scene = base_scene();
        scene.subsurface.quality = render::SubsurfaceQuality::Medium;
        render::Material3D mat;
        mat.albedo = {0.85F, 0.55F, 0.45F, 1.0F};
        mat.roughness = 0.6F;
        mat.subsurface = 0.8F;
        std::uint64_t ord_vis = 0;
        std::uint64_t clu_vis = 0;
        const render::Image ord =
            render_pair(scene, geom, rotation_y(0.35F), mat, kSize, false, ord_vis);
        const render::Image clu =
            render_pair(scene, geom, rotation_y(0.35F), mat, kSize, true, clu_vis);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 1U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "subsurface mismatch count=", diff, " worst=", worst);
    }

    SUBCASE("mesh blending") {
        const Geometry floor = make_floor_geometry(4.0F, 1.0F);
        const Geometry box = make_cube_geometry(0.7F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 1.8F, 3.0F}, {0.0F, 0.2F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.mesh_blend.quality = render::MeshBlendQuality::Medium;
        render::Material3D floor_mat;
        floor_mat.albedo = {0.25F, 0.65F, 0.25F, 1.0F};
        floor_mat.mesh_blend = {.enabled = true, .id = 1U, .size = 0.25F};
        render::Material3D box_mat;
        box_mat.albedo = {0.75F, 0.35F, 0.2F, 1.0F};
        box_mat.mesh_blend = {.enabled = true, .id = 2U, .size = 0.25F};
        const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>> extras{
            {box, {translation(0.0F, 0.35F, 0.0F), box_mat}}};
        std::uint64_t ord_vis = 0;
        std::uint64_t clu_vis = 0;
        const render::Image ord = render_pair(scene, floor, kIdentity, floor_mat, kSize, false,
                                              ord_vis, {}, std::nullopt, extras);
        const render::Image clu = render_pair(scene, floor, kIdentity, floor_mat, kSize, true,
                                              clu_vis, {}, std::nullopt, extras);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 1U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "mesh blend mismatch count=", diff, " worst=", worst);
    }

    SUBCASE("TAA and moving-object motion vectors") {
        const Geometry geom = make_quad_geometry(0.9F, 0.9F);
        render::Scene3D scene = base_scene();
        scene.use_taa = true;
        render::Material3D mat;
        mat.albedo = {0.8F, 0.35F, 0.2F, 1.0F};
        mat.roughness = 0.45F;

        const auto run = [&](bool clustered) {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            render::MeshId m{};
            render::ClusterMeshId cm{};
            if (clustered) {
                cm = device->create_cluster_mesh(geom.cluster_desc()).value();
            } else {
                m = device->create_mesh(geom.vertices, geom.indices).value();
            }
            render::Image last;
            for (int f = 0; f < 2; ++f) {
                const Mat4 cur = translation(static_cast<float>(f) * 0.2F, 0.0F, 0.0F);
                const Mat4 prev = translation(static_cast<float>(f - 1) * 0.2F, 0.0F, 0.0F);
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                if (clustered) {
                    REQUIRE(device
                                ->draw_cluster_mesh(cm, cur, mat, default_cluster_view(false), 1U,
                                                    render::ShadowCasting::On, prev)
                                .ok());
                } else {
                    REQUIRE(
                        device->draw_mesh(m, cur, mat, 1U, render::ShadowCasting::On, prev).ok());
                }
                REQUIRE(device->end_frame().ok());
                last = device->read_texture(target).value();
            }
            return std::pair{last, device->stats().visibility_draws};
        };
        const auto [ord, ord_vis] = run(false);
        const auto [clu, clu_vis] = run(true);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 2U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "TAA mismatch count=", diff, " worst=", worst);
    }

    SUBCASE("FSR2 scaling") {
        const Geometry geom = make_quad_geometry(0.9F, 0.9F);
        render::Scene3D scene = base_scene();
        scene.fsr2 = render::Fsr2Scaling{.scale = 0.75F, .sharpness = 0.2F};
        render::Material3D mat;
        mat.albedo = {0.3F, 0.7F, 0.85F, 1.0F};
        mat.roughness = 0.4F;
        std::uint64_t ord_vis = 0;
        std::uint64_t clu_vis = 0;
        const render::Image ord = render_pair(scene, geom, kIdentity, mat, kSize, false, ord_vis,
                                              {}, translation(-0.1F, 0.0F, 0.0F));
        const render::Image clu = render_pair(scene, geom, kIdentity, mat, kSize, true, clu_vis, {},
                                              translation(-0.1F, 0.0F, 0.0F));
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 1U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "FSR2 mismatch count=", diff, " worst=", worst);
    }

#ifndef __EMSCRIPTEN__
    SUBCASE("compositor effects and mesh passes") {
        const Geometry geom = make_quad_geometry(1.0F, 1.0F);
        const render::CompiledShader fx_code = compile_compositor_tint_shader();
        render::Material3D mat;
        mat.albedo = {0.65F, 0.5F, 0.35F, 1.0F};
        mat.roughness = 0.5F;

        const auto run = [&](bool clustered) {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            auto fx_shader = device->create_shader(fx_code);
            REQUIRE(fx_shader.ok());
            render::Scene3D scene = base_scene();
            for (const auto cb :
                 {render::EffectCallback::PostOpaque, render::EffectCallback::PostSky,
                  render::EffectCallback::PostTransparent, render::EffectCallback::PostTonemap}) {
                scene.effects.push_back(
                    {.shader = fx_shader.value(), .callback = cb, .normal_roughness = true});
            }
            render::MeshPass3D pass;
            pass.callback = render::EffectCallback::PostOpaque;
            pass.layer_mask = 1U;
            pass.depth_test = true;
            pass.depth_write = false;
            pass.depth_compare = render::DepthCompare::Equal;
            render::Material3D tint;
            tint.albedo = {0.2F, 0.85F, 0.3F, 1.0F};
            pass.override_material = tint;
            scene.mesh_passes.push_back(pass);

            if (clustered) {
                auto cm = device->create_cluster_mesh(geom.cluster_desc());
                REQUIRE_MESSAGE(cm.ok(), (cm.ok() ? "" : cm.error().message));
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(
                    device
                        ->draw_cluster_mesh(cm.value(), kIdentity, mat, default_cluster_view(false))
                        .ok());
            } else {
                auto m = device->create_mesh(geom.vertices, geom.indices);
                REQUIRE_MESSAGE(m.ok(), (m.ok() ? "" : m.error().message));
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(device->draw_mesh(m.value(), kIdentity, mat).ok());
            }
            REQUIRE(device->end_frame().ok());
            auto read = device->read_texture(target);
            REQUIRE_MESSAGE(read.ok(), (read.ok() ? "" : read.error().message));
            return std::pair{std::move(read).value(), device->stats().visibility_draws};
        };
        const auto [ord, ord_vis] = run(false);
        const auto [clu, clu_vis] = run(true);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 1U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "compositor+mesh_passes mismatch count=", diff, " worst=", worst);
    }
#endif

    SUBCASE("two-sided and front-culled lighting") {
        const Geometry geom = make_quad_geometry(1.0F, 1.0F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 0.0F, -3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .energy = 1.5F,
                         .direction = {0.0F, 0.0F, 1.0F}}};
        for (const auto cull : {render::CullMode::Disabled, render::CullMode::Front}) {
            CAPTURE(static_cast<int>(cull));
            render::Material3D mat;
            mat.albedo = {0.8F, 0.4F, 0.25F, 1.0F};
            mat.roughness = 0.5F;
            mat.cull = cull;
            std::uint64_t ord_vis = 0;
            std::uint64_t clu_vis = 0;
            const render::Image ord =
                render_pair(scene, geom, kIdentity, mat, kSize, false, ord_vis);
            const render::Image clu =
                render_pair(scene, geom, kIdentity, mat, kSize, true, clu_vis);
            CHECK(ord_vis == 0U);
            CHECK(clu_vis == 1U);
            const auto [diff, worst] = differing(ord, clu, 1);
            CHECK_MESSAGE(diff == 0, "cull mismatch count=", diff, " worst=", worst);
        }
    }

    SUBCASE("mixed ordinary and clustered depth occlusion and depth ties") {
        const Geometry quad = make_quad_geometry(1.0F, 1.0F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        render::Material3D red;
        red.albedo = {0.9F, 0.15F, 0.15F, 1.0F};
        render::Material3D blue;
        blue.albedo = {0.15F, 0.2F, 0.9F, 1.0F};

        for (const float z_ord : {-0.5F, 0.5F}) {
            CAPTURE(z_ord);
            const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>> extras{
                {quad, {translation(0.25F, 0.0F, z_ord), blue}}};
            std::uint64_t ord_vis = 0;
            std::uint64_t clu_vis = 0;
            const render::Image ord = render_pair(scene, quad, translation(-0.25F, 0.0F, 0.0F), red,
                                                  kSize, false, ord_vis, {}, std::nullopt, extras);
            const render::Image clu = render_pair(scene, quad, translation(-0.25F, 0.0F, 0.0F), red,
                                                  kSize, true, clu_vis, {}, std::nullopt, extras);
            CHECK(ord_vis == 0U);
            CHECK(clu_vis == 1U);
            const auto [diff, worst] = differing(ord, clu, 1);
            CHECK_MESSAGE(diff == 0, "mixed depth mismatch count=", diff, " worst=", worst);
        }

        render::Material3D red_bypass = red;
        red_bypass.transparency = render::Transparency::AlphaScissor;
        red_bypass.alpha_scissor_threshold = 0.0F;
        const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>> tie_extras{
            {quad, {translation(0.25F, 0.0F, 0.0F), blue}}};
        std::uint64_t bypass_vis = 0;
        std::uint64_t vis_vis = 0;
        const render::Image tie_bypass =
            render_pair(scene, quad, translation(-0.25F, 0.0F, 0.0F), red_bypass, kSize, true,
                        bypass_vis, {}, std::nullopt, tie_extras);
        const render::Image tie_vis =
            render_pair(scene, quad, translation(-0.25F, 0.0F, 0.0F), red, kSize, true, vis_vis, {},
                        std::nullopt, tie_extras);
        CHECK(bypass_vis == 0U);
        CHECK(vis_vis == 1U);
        const auto [tie_diff, tie_worst] = differing(tie_bypass, tie_vis, 1);
        CHECK_MESSAGE(tie_diff == 0, "depth-tie mismatch count=", tie_diff, " worst=", tie_worst);
    }

    SUBCASE("two-pass HZB occlusion and disocclusion") {
        const Geometry occluder = make_quad_geometry(1.5F, 1.5F);
        const Geometry target_quad = make_quad_geometry(0.6F, 0.6F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        render::Material3D mat_occ;
        mat_occ.albedo = {0.2F, 0.2F, 0.25F, 1.0F};
        render::Material3D mat_tgt;
        mat_tgt.albedo = {0.95F, 0.75F, 0.1F, 1.0F};

        const auto run = [&](bool clustered) {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            const render::MeshId occ_m =
                device->create_mesh(occluder.vertices, occluder.indices).value();
            render::MeshId tgt_m{};
            render::ClusterMeshId tgt_cm{};
            if (clustered) {
                tgt_cm = device->create_cluster_mesh(target_quad.cluster_desc()).value();
            } else {
                tgt_m = device->create_mesh(target_quad.vertices, target_quad.indices).value();
            }
            const render::ClusterDrawView view = default_cluster_view(true);
            render::Image last;
            for (int f = 0; f < 2; ++f) {
                const Mat4 occ_model = translation(f == 0 ? 0.0F : 4.0F, 0.0F, 0.5F);
                const Mat4 tgt_model = translation(0.0F, 0.0F, -0.5F);
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(device->draw_mesh(occ_m, occ_model, mat_occ).ok());
                if (clustered) {
                    REQUIRE(device
                                ->draw_cluster_mesh(tgt_cm, tgt_model, mat_tgt, view, 1U,
                                                    render::ShadowCasting::On, tgt_model)
                                .ok());
                } else {
                    REQUIRE(device->draw_mesh(tgt_m, tgt_model, mat_tgt).ok());
                }
                REQUIRE(device->end_frame().ok());
                last = device->read_texture(target).value();
            }
            return std::pair{last, device->stats().visibility_draws};
        };
        const auto [ord, ord_vis] = run(false);
        const auto [clu, clu_vis] = run(true);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis >= 1U);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "HZB disocclusion mismatch count=", diff, " worst=", worst);
    }

    SUBCASE("bypass keeps visibility_draws zero for Compatibility, alpha, and custom shader") {
        const Geometry geom = make_quad_geometry(0.8F, 0.8F);
        render::Scene3D compat = base_scene();
        compat.method = render::RenderMethod::Compatibility;
        render::Material3D opaque;
        opaque.albedo = {0.7F, 0.3F, 0.2F, 1.0F};
        std::uint64_t vis = 99;
        (void)render_pair(compat, geom, kIdentity, opaque, kSize, true, vis);
        CHECK(vis == 0U);

        render::Scene3D fwd = base_scene();
        for (const auto mode : {render::Transparency::Alpha, render::Transparency::AlphaScissor,
                                render::Transparency::AlphaHash}) {
            render::Material3D mat = opaque;
            mat.transparency = mode;
            vis = 99;
            (void)render_pair(fwd, geom, kIdentity, mat, kSize, true, vis);
            CHECK(vis == 0U);
        }

#ifndef __EMSCRIPTEN__
        const render::CompiledShader spatial = compile_spatial_shader();
        auto device = render::create_software_device();
        const render::TextureId target = make_target(*device, kSize, kSize);
        auto sh = device->create_shader(spatial);
        REQUIRE(sh.ok());
        auto cm = device->create_cluster_mesh(geom.cluster_desc());
        REQUIRE(cm.ok());
        render::Material3D custom = opaque;
        custom.shader = sh.value();
        REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = fwd}).ok());
        REQUIRE(
            device->draw_cluster_mesh(cm.value(), kIdentity, custom, default_cluster_view(false))
                .ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().visibility_draws == 0U);
#endif
    }

#ifndef __EMSCRIPTEN__
    SUBCASE("PreOpaque sees cleared depth and coplanar ordinary meshes keep tie order") {
        const Geometry quad = make_quad_geometry(0.65F, 0.65F);
        render::ShaderSource pre_source;
        pre_source.path = "shaders/vis_preopaque_depth_check.hlsl";
        pre_source.type = render::ShaderType::Compositor;
        pre_source.code = R"(
void fragment() {
    float d = depth_texture(float2(0.32, 0.5));
    COLOR = d > 0.0 ? float4(1.0, 0.0, 1.0, 1.0) : float4(0.0, 0.75, 0.2, 1.0);
}
)";
        auto pre_compiled = shader_compiler::compile(pre_source);
        REQUIRE_MESSAGE(pre_compiled.ok(), (pre_compiled.ok() ? "" : pre_compiled.error().message));

        render::Material3D green;
        green.albedo = {0.2F, 0.85F, 0.35F, 1.0F};
        render::Material3D red;
        red.albedo = {0.9F, 0.15F, 0.15F, 1.0F};
        render::Material3D blue;
        blue.albedo = {0.15F, 0.2F, 0.9F, 1.0F};

        const auto run = [&](bool clustered) {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            auto pre_shader = device->create_shader(pre_compiled.value());
            REQUIRE(pre_shader.ok());
            render::Scene3D scene = base_scene();
            scene.camera =
                render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
            scene.ssao.enabled = true;
            scene.effects.push_back(
                {.shader = pre_shader.value(), .callback = render::EffectCallback::PreOpaque});

            const render::MeshId ord_a = device->create_mesh(quad.vertices, quad.indices).value();
            const render::MeshId ord_b = device->create_mesh(quad.vertices, quad.indices).value();
            render::MeshId vis_m{};
            render::ClusterMeshId vis_cm{};
            if (clustered) {
                vis_cm = device->create_cluster_mesh(quad.cluster_desc()).value();
            } else {
                vis_m = device->create_mesh(quad.vertices, quad.indices).value();
            }

            REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            if (clustered) {
                REQUIRE(device
                            ->draw_cluster_mesh(vis_cm, translation(-0.65F, 0.0F, 0.0F), green,
                                                default_cluster_view(false))
                            .ok());
            } else {
                REQUIRE(device->draw_mesh(vis_m, translation(-0.65F, 0.0F, 0.0F), green).ok());
            }
            REQUIRE(device->draw_mesh(ord_a, translation(0.35F, 0.0F, 0.0F), red).ok());
            REQUIRE(device->draw_mesh(ord_b, translation(0.65F, 0.0F, 0.0F), blue).ok());
            REQUIRE(device->end_frame().ok());
            auto read = device->read_texture(target);
            REQUIRE(read.ok());
            return std::pair{std::move(read).value(), device->stats().visibility_draws};
        };

        const auto [ord, ord_vis] = run(false);
        const auto [clu, clu_vis] = run(true);
        CHECK(ord_vis == 0U);
        CHECK(clu_vis == 1U);
        const auto corner = pixel(clu, 0U, 0U);
        CHECK(corner[0] < 32);
        CHECK(corner[1] > 128);
        const auto [diff, worst] = differing(ord, clu, 1);
        CHECK_MESSAGE(diff == 0, "PreOpaque/tie mismatch count=", diff, " worst=", worst);
    }
#endif
}

TEST_CASE("GpuDevice visibility buffer matches SoftwareDevice across Forward+ features") {
    constexpr std::uint32_t kSize = 64;
    const auto is_forward_backend = [](render::Backend b) {
        return b != render::Backend::OpenGl && b != render::Backend::OpenGlEs;
    };

    const auto run_on_device =
        [](render::RenderDevice& device, const render::Scene3D& scene, const Geometry& geom,
           const Mat4& model, render::Material3D mat, bool clustered,
           const std::function<void(render::RenderDevice&, render::Material3D&)>& setup = {},
           const std::optional<Mat4>& previous = std::nullopt,
           const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>>& extras = {},
           bool extras_first = false) -> std::pair<render::Image, std::uint64_t> {
        const render::TextureId target = make_target(device, kSize, kSize);
        if (setup) {
            setup(device, mat);
        }
        render::MeshId ord_mesh = render::MeshId::None;
        render::ClusterMeshId clu_mesh = render::ClusterMeshId::None;
        if (clustered) {
            auto cm = device.create_cluster_mesh(geom.cluster_desc());
            REQUIRE_MESSAGE(cm.ok(), (cm.ok() ? "" : cm.error().message));
            clu_mesh = cm.value();
        } else {
            auto mm = device.create_mesh(geom.vertices, geom.indices);
            REQUIRE_MESSAGE(mm.ok(), (mm.ok() ? "" : mm.error().message));
            ord_mesh = mm.value();
        }
        std::vector<render::MeshId> extra_ids;
        for (const auto& [eg, _] : extras) {
            auto em = device.create_mesh(eg.vertices, eg.indices);
            REQUIRE(em.ok());
            extra_ids.push_back(em.value());
        }
        const render::Color clear{.r = 0.08F, .g = 0.1F, .b = 0.14F, .a = 1.0F};
        const std::uint64_t before = device.stats().visibility_draws;
        REQUIRE(device.begin_frame({.target = target, .clear = clear, .scene = scene}).ok());
        const auto draw_extras = [&] {
            for (std::size_t i = 0; i < extras.size(); ++i) {
                REQUIRE(
                    device.draw_mesh(extra_ids[i], extras[i].second.first, extras[i].second.second)
                        .ok());
            }
        };
        if (extras_first) {
            draw_extras();
        }
        if (clustered) {
            REQUIRE(device
                        .draw_cluster_mesh(clu_mesh, model, mat, default_cluster_view(false), 1U,
                                           render::ShadowCasting::On, previous)
                        .ok());
        } else {
            REQUIRE(device.draw_mesh(ord_mesh, model, mat, 1U, render::ShadowCasting::On, previous)
                        .ok());
        }
        if (!extras_first) {
            draw_extras();
        }
        REQUIRE(device.end_frame().ok());
        const std::uint64_t vis_delta = device.stats().visibility_draws - before;
        CAPTURE(clustered);
        CAPTURE(vis_delta);
        auto img = device.read_texture(target);
        REQUIRE_MESSAGE(img.ok(), (img.ok() ? "" : img.error().message));
        return {std::move(img).value(), vis_delta};
    };

    const auto check_parity =
        [&](const render::Scene3D& scene, const Geometry& geom, const Mat4& model,
            const render::Material3D& base_mat,
            const std::function<void(render::RenderDevice&, render::Material3D&)>& setup,
            const std::optional<Mat4>& previous,
            const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>>& extras,
            int tolerance, const char* label, int self_tolerance = 2) {
            INFO("scene: " << label);
            auto sw = render::create_software_device();
            REQUIRE(sw != nullptr);
            const auto [sw_img, sw_vis] =
                run_on_device(*sw, scene, geom, model, base_mat, true, setup, previous, extras);
            CHECK(sw_vis == 1U);
            bool saw_gpu = false;
            for (auto& device : slash::test::drawing_devices()) {
                if (device->backend() == render::Backend::Software ||
                    !is_forward_backend(device->backend())) {
                    continue;
                }
                saw_gpu = true;
                if (slash::platform::environment_variable("SDL_GPU_DRIVER") == "direct3d12") {
                    CHECK(device->backend() == render::Backend::D3D12);
                }
                CAPTURE(render::backend_name(device->backend()));
                const auto [gpu_img, gpu_vis] = run_on_device(*device, scene, geom, model, base_mat,
                                                              true, setup, previous, extras);
                CHECK(gpu_vis == 1U);
                const auto [diff, worst] = differing(sw_img, gpu_img, tolerance);
                CHECK_MESSAGE(diff == 0, label, " ", render::backend_name(device->backend()),
                              " vs software diff=", diff, " worst=", worst);
                const auto [own_ord, own_vis] = run_on_device(*device, scene, geom, model, base_mat,
                                                              false, setup, previous, extras);
                CHECK(own_vis == 0U);
                const auto [self_diff, self_worst] = differing(own_ord, gpu_img, self_tolerance);
                CHECK_MESSAGE(self_diff == 0, label, " ", render::backend_name(device->backend()),
                              " vis vs ordinary diff=", self_diff, " worst=", self_worst);
            }
            if (!slash::platform::environment_variable("SLASH_EXPECT_GPU").empty()) {
                CHECK(saw_gpu);
            }
        };

    SUBCASE("textured PBR with mipmaps and normal/roughness maps") {
        const Geometry geom = make_quad_geometry(1.2F, 1.2F, 3.0F);
        const Mat4 model = rotation_y(0.45F);
        const render::Scene3D scene = base_scene();
        render::Material3D mat;
        mat.metallic = 0.25F;
        mat.roughness = 0.85F;
        mat.normal_scale = 1.0F;
        const auto setup = [](render::RenderDevice& device, render::Material3D& m) {
            m.albedo_texture = {.texture = make_checker_texture(device, 64, true), .repeat = true};
            m.normal_texture = {.texture = make_normal_texture(device, 32), .repeat = true};
            m.roughness_texture = {.texture = make_roughness_texture(device, 32), .repeat = true};
        };
        check_parity(scene, geom, model, mat, setup, std::nullopt, {}, 6, "textured PBR", 24);
    }

    SUBCASE("decals on visibility-buffered geometry") {
        const Geometry geom = make_floor_geometry(4.0F, 2.0F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 3.2F, 3.2F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        render::Decal3D decal;
        decal.size = {3.0F, 2.0F, 3.0F};
        decal.albedo = make_decal_image(32, 32);
        scene.decals.decals.push_back(decal);
        render::Material3D mat;
        mat.albedo = {0.7F, 0.7F, 0.7F, 1.0F};
        mat.roughness = 0.6F;
        check_parity(scene, geom, kIdentity, mat, {}, std::nullopt, {}, 4, "decals");
    }

    SUBCASE("SSAO and unprimed SSR reflections") {
        const Geometry geom = make_floor_geometry(4.0F, 1.0F);
        const Geometry box = make_cube_geometry(0.6F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 2.2F, 3.5F}, {0.0F, 0.2F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.ssao.enabled = true;
        scene.ssao.radius = 1.0F;
        scene.ssao.intensity = 2.0F;
        scene.ssr.enabled = true;
        scene.ssr.max_steps = 16;
        render::Material3D floor_mat;
        floor_mat.albedo = {0.8F, 0.82F, 0.85F, 1.0F};
        floor_mat.metallic = 0.5F;
        floor_mat.roughness = 0.2F;
        render::Material3D box_mat;
        box_mat.albedo = {0.9F, 0.2F, 0.15F, 1.0F};
        box_mat.roughness = 0.5F;
        const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>> extras{
            {box, {translation(0.0F, 0.6F, 0.0F), box_mat}}};
        check_parity(scene, geom, kIdentity, floor_mat, {}, std::nullopt, extras, 6, "SSAO+SSR");
    }

    SUBCASE("subsurface scattering") {
        const Geometry geom = make_cube_geometry(0.8F);
        render::Scene3D scene = base_scene();
        scene.subsurface.quality = render::SubsurfaceQuality::Medium;
        render::Material3D mat;
        mat.albedo = {0.85F, 0.55F, 0.45F, 1.0F};
        mat.roughness = 0.6F;
        mat.subsurface = 0.8F;
        check_parity(scene, geom, rotation_y(0.35F), mat, {}, std::nullopt, {}, 4, "subsurface");
    }

    SUBCASE("mesh blending") {
        const Geometry floor = make_floor_geometry(4.0F, 1.0F);
        const Geometry box = make_cube_geometry(0.7F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 1.8F, 3.0F}, {0.0F, 0.2F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.mesh_blend.quality = render::MeshBlendQuality::Medium;
        render::Material3D floor_mat;
        floor_mat.albedo = {0.25F, 0.65F, 0.25F, 1.0F};
        floor_mat.mesh_blend = {.enabled = true, .id = 1U, .size = 0.25F};
        render::Material3D box_mat;
        box_mat.albedo = {0.75F, 0.35F, 0.2F, 1.0F};
        box_mat.mesh_blend = {.enabled = true, .id = 2U, .size = 0.25F};
        const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>> extras{
            {box, {translation(0.0F, 0.35F, 0.0F), box_mat}}};
        check_parity(scene, floor, kIdentity, floor_mat, {}, std::nullopt, extras, 4, "mesh blend");
    }

    SUBCASE("TAA and moving-object motion vectors") {
        const Geometry geom = make_quad_geometry(0.9F, 0.9F);
        render::Scene3D scene = base_scene();
        scene.use_taa = true;
        render::Material3D mat;
        mat.albedo = {0.8F, 0.35F, 0.2F, 1.0F};
        mat.roughness = 0.45F;

        const auto run = [&](render::RenderDevice& device, bool clustered) {
            const render::TextureId target = make_target(device, kSize, kSize);
            render::MeshId m{};
            render::ClusterMeshId cm{};
            if (clustered) {
                cm = device.create_cluster_mesh(geom.cluster_desc()).value();
            } else {
                m = device.create_mesh(geom.vertices, geom.indices).value();
            }
            const std::uint64_t before = device.stats().visibility_draws;
            render::Image last;
            for (int f = 0; f < 2; ++f) {
                const Mat4 cur = translation(static_cast<float>(f) * 0.2F, 0.0F, 0.0F);
                const Mat4 prev = translation(static_cast<float>(f - 1) * 0.2F, 0.0F, 0.0F);
                REQUIRE(device.begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                if (clustered) {
                    REQUIRE(device
                                .draw_cluster_mesh(cm, cur, mat, default_cluster_view(false), 1U,
                                                   render::ShadowCasting::On, prev)
                                .ok());
                } else {
                    REQUIRE(
                        device.draw_mesh(m, cur, mat, 1U, render::ShadowCasting::On, prev).ok());
                }
                REQUIRE(device.end_frame().ok());
                last = device.read_texture(target).value();
            }
            return std::pair{last, device.stats().visibility_draws - before};
        };

        auto sw = render::create_software_device();
        const auto [sw_img, sw_vis] = run(*sw, true);
        CHECK(sw_vis == 2U);
        for (auto& device : slash::test::drawing_devices()) {
            if (device->backend() == render::Backend::Software ||
                !is_forward_backend(device->backend())) {
                continue;
            }
            CAPTURE(render::backend_name(device->backend()));
            const auto [gpu_img, gpu_vis] = run(*device, true);
            CHECK(gpu_vis == 2U);
            const auto [diff, worst] = differing(sw_img, gpu_img, 4);
            CHECK_MESSAGE(diff == 0, "TAA cross-backend diff=", diff, " worst=", worst);
            const auto [own_ord, own_vis] = run(*device, false);
            CHECK(own_vis == 0U);
            const auto [self_diff, self_worst] = differing(own_ord, gpu_img, 2);
            CHECK_MESSAGE(self_diff == 0, "TAA vis vs ord diff=", self_diff, " worst=", self_worst);
        }
    }

    SUBCASE("FSR2 and FSR3 scaling") {
        const Geometry geom = make_quad_geometry(0.9F, 0.9F);
        render::Material3D mat;
        mat.albedo = {0.3F, 0.7F, 0.85F, 1.0F};
        mat.roughness = 0.4F;
        for (const bool use_fsr3 : {false, true}) {
            CAPTURE(use_fsr3);
            render::Scene3D scene = base_scene();
            scene.fsr2 = render::Fsr2Scaling{.scale = 0.75F, .sharpness = 0.2F, .fsr3 = use_fsr3};
            check_parity(scene, geom, kIdentity, mat, {}, translation(-0.1F, 0.0F, 0.0F), {}, 6,
                         use_fsr3 ? "FSR3" : "FSR2");
        }
    }

#ifndef __EMSCRIPTEN__
    SUBCASE("compositor effects including PreOpaque and mesh passes") {
        const Geometry geom = make_quad_geometry(1.0F, 1.0F);
        const render::CompiledShader fx_code = compile_compositor_tint_shader();
        render::ShaderSource pre_source;
        pre_source.path = "shaders/vis_preopaque_cross_backend.hlsl";
        pre_source.type = render::ShaderType::Compositor;
        pre_source.code = R"(
void fragment() {
    float d = depth_texture(float2(0.5, 0.5));
    COLOR = d > 0.0 ? float4(1.0, 0.0, 1.0, 1.0) : float4(0.0, 0.75, 0.2, 1.0);
}
)";
        auto pre_compiled = shader_compiler::compile(pre_source);
        REQUIRE_MESSAGE(pre_compiled.ok(), (pre_compiled.ok() ? "" : pre_compiled.error().message));
        render::Material3D mat;
        mat.albedo = {0.65F, 0.5F, 0.35F, 1.0F};
        mat.roughness = 0.5F;

        const auto run = [&](render::RenderDevice& device, bool clustered) {
            const render::TextureId target = make_target(device, kSize, kSize);
            auto fx_shader = device.create_shader(fx_code);
            REQUIRE(fx_shader.ok());
            auto pre_shader = device.create_shader(pre_compiled.value());
            REQUIRE(pre_shader.ok());
            render::Scene3D scene = base_scene();
            scene.effects.push_back(
                {.shader = pre_shader.value(), .callback = render::EffectCallback::PreOpaque});
            for (const auto cb :
                 {render::EffectCallback::PostOpaque, render::EffectCallback::PostSky,
                  render::EffectCallback::PostTransparent, render::EffectCallback::PostTonemap}) {
                scene.effects.push_back(
                    {.shader = fx_shader.value(), .callback = cb, .normal_roughness = true});
            }
            render::MeshPass3D pass;
            pass.callback = render::EffectCallback::PostOpaque;
            pass.layer_mask = 1U;
            pass.depth_test = true;
            pass.depth_write = false;
            pass.depth_compare = render::DepthCompare::Equal;
            render::Material3D tint;
            tint.albedo = {0.2F, 0.85F, 0.3F, 1.0F};
            pass.override_material = tint;
            scene.mesh_passes.push_back(pass);

            const std::uint64_t before = device.stats().visibility_draws;
            if (clustered) {
                auto cm = device.create_cluster_mesh(geom.cluster_desc());
                REQUIRE(cm.ok());
                REQUIRE(device.begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(
                    device
                        .draw_cluster_mesh(cm.value(), kIdentity, mat, default_cluster_view(false))
                        .ok());
            } else {
                auto m = device.create_mesh(geom.vertices, geom.indices);
                REQUIRE(m.ok());
                REQUIRE(device.begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(device.draw_mesh(m.value(), kIdentity, mat).ok());
            }
            REQUIRE(device.end_frame().ok());
            auto read = device.read_texture(target);
            REQUIRE_MESSAGE(read.ok(), (read.ok() ? "" : read.error().message));
            return std::pair{std::move(read).value(), device.stats().visibility_draws - before};
        };

        auto sw = render::create_software_device();
        const auto [sw_img, sw_vis] = run(*sw, true);
        CHECK(sw_vis == 1U);
        for (auto& device : slash::test::drawing_devices()) {
            if (device->backend() == render::Backend::Software ||
                !is_forward_backend(device->backend())) {
                continue;
            }
            CAPTURE(render::backend_name(device->backend()));
            const auto [gpu_img, gpu_vis] = run(*device, true);
            CHECK(gpu_vis == 1U);
            const auto corner = pixel(gpu_img, 0U, 0U);
            CHECK(corner[1] > corner[0]);
            const auto [diff, worst] = differing(sw_img, gpu_img, 4);
            CHECK_MESSAGE(diff == 0, "compositor cross-backend diff=", diff, " worst=", worst);
            const auto [own_ord, own_vis] = run(*device, false);
            CHECK(own_vis == 0U);
            const auto [self_diff, self_worst] = differing(own_ord, gpu_img, 2);
            CHECK_MESSAGE(self_diff == 0, "compositor vis vs ord diff=", self_diff,
                          " worst=", self_worst);
        }
    }
#endif

    SUBCASE("two-sided and front-culled lighting") {
        const Geometry geom = make_quad_geometry(1.0F, 1.0F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 0.0F, -3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .energy = 1.5F,
                         .direction = {0.0F, 0.0F, 1.0F}}};
        for (const auto cull : {render::CullMode::Disabled, render::CullMode::Front}) {
            CAPTURE(static_cast<int>(cull));
            render::Material3D mat;
            mat.albedo = {0.8F, 0.4F, 0.25F, 1.0F};
            mat.roughness = 0.5F;
            mat.cull = cull;
            check_parity(scene, geom, kIdentity, mat, {}, std::nullopt, {}, 4, "cull");
        }
    }

    SUBCASE("mixed ordinary and clustered depth occlusion and depth ties") {
        const Geometry quad = make_quad_geometry(1.0F, 1.0F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        render::Material3D red;
        red.albedo = {0.9F, 0.15F, 0.15F, 1.0F};
        render::Material3D blue;
        blue.albedo = {0.15F, 0.2F, 0.9F, 1.0F};

        for (const float z_ord : {-0.5F, 0.5F}) {
            CAPTURE(z_ord);
            const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>> extras{
                {quad, {translation(0.25F, 0.0F, z_ord), blue}}};
            check_parity(scene, quad, translation(-0.25F, 0.0F, 0.0F), red, {}, std::nullopt,
                         extras, 4, "mixed depth");
        }

        const std::vector<std::pair<Geometry, std::pair<Mat4, render::Material3D>>> tie_extras{
            {quad, {translation(0.25F, 0.0F, 0.0F), blue}}};
        auto sw = render::create_software_device();
        REQUIRE(sw != nullptr);
        const auto [sw_vis_img, sw_vis] =
            run_on_device(*sw, scene, quad, translation(-0.25F, 0.0F, 0.0F), red, true, {},
                          std::nullopt, tie_extras, true);
        CHECK(sw_vis == 1U);
        for (auto& device : slash::test::drawing_devices()) {
            if (device->backend() == render::Backend::Software ||
                !is_forward_backend(device->backend())) {
                continue;
            }
            CAPTURE(render::backend_name(device->backend()));
            const auto [gpu_vis_img, gpu_vis] =
                run_on_device(*device, scene, quad, translation(-0.25F, 0.0F, 0.0F), red, true, {},
                              std::nullopt, tie_extras, true);
            CHECK(gpu_vis == 1U);
            const auto [cross_diff, cross_worst] = differing(sw_vis_img, gpu_vis_img, 4);
            CHECK_MESSAGE(cross_diff == 0, "depth-tie cross-backend diff=", cross_diff,
                          " worst=", cross_worst);
            const auto overlap_sw = pixel(sw_vis_img, kSize / 2U, kSize / 2U);
            const auto overlap_gpu = pixel(gpu_vis_img, kSize / 2U, kSize / 2U);
            CHECK(overlap_sw[2] > overlap_sw[0]);
            CHECK(overlap_gpu[2] > overlap_gpu[0]);
            const auto left_gpu = pixel(gpu_vis_img, kSize / 4U, kSize / 2U);
            const auto right_gpu = pixel(gpu_vis_img, (3U * kSize) / 4U, kSize / 2U);
            CHECK(left_gpu[0] > left_gpu[2]);
            CHECK(right_gpu[2] > right_gpu[0]);
        }
    }

    SUBCASE("two-pass HZB occlusion and sudden disocclusion") {
        const Geometry occluder = make_quad_geometry(1.5F, 1.5F);
        const Geometry target_quad = make_quad_geometry(0.6F, 0.6F);
        render::Scene3D scene = base_scene();
        scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        render::Material3D mat_occ;
        mat_occ.albedo = {0.2F, 0.2F, 0.25F, 1.0F};
        render::Material3D mat_tgt;
        mat_tgt.albedo = {0.95F, 0.75F, 0.1F, 1.0F};

        const auto run = [&](render::RenderDevice& device, bool clustered) {
            const render::TextureId target = make_target(device, kSize, kSize);
            const render::MeshId occ_m =
                device.create_mesh(occluder.vertices, occluder.indices).value();
            render::MeshId tgt_m{};
            render::ClusterMeshId tgt_cm{};
            if (clustered) {
                tgt_cm = device.create_cluster_mesh(target_quad.cluster_desc()).value();
            } else {
                tgt_m = device.create_mesh(target_quad.vertices, target_quad.indices).value();
            }
            const render::ClusterDrawView view = default_cluster_view(true);
            const std::uint64_t before = device.stats().visibility_draws;
            render::Image last;
            for (int f = 0; f < 2; ++f) {
                const Mat4 occ_model = translation(f == 0 ? 0.0F : 4.0F, 0.0F, 0.5F);
                const Mat4 tgt_model = translation(0.0F, 0.0F, -0.5F);
                REQUIRE(device.begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(device.draw_mesh(occ_m, occ_model, mat_occ).ok());
                if (clustered) {
                    REQUIRE(device
                                .draw_cluster_mesh(tgt_cm, tgt_model, mat_tgt, view, 1U,
                                                   render::ShadowCasting::On, tgt_model)
                                .ok());
                } else {
                    REQUIRE(device.draw_mesh(tgt_m, tgt_model, mat_tgt).ok());
                }
                REQUIRE(device.end_frame().ok());
                last = device.read_texture(target).value();
            }
            return std::pair{last, device.stats().visibility_draws - before};
        };

        auto sw = render::create_software_device();
        const auto [sw_img, sw_vis] = run(*sw, true);
        CHECK(sw_vis == 2U);
        for (auto& device : slash::test::drawing_devices()) {
            if (device->backend() == render::Backend::Software ||
                !is_forward_backend(device->backend())) {
                continue;
            }
            CAPTURE(render::backend_name(device->backend()));
            const auto [gpu_img, gpu_vis] = run(*device, true);
            CHECK(gpu_vis == 2U);
            const auto [diff, worst] = differing(sw_img, gpu_img, 4);
            CHECK_MESSAGE(diff == 0, "HZB cross-backend diff=", diff, " worst=", worst);
            const auto [own_ord, own_vis] = run(*device, false);
            CHECK(own_vis == 0U);
            const auto [self_diff, self_worst] = differing(own_ord, gpu_img, 2);
            CHECK_MESSAGE(self_diff == 0, "HZB vis vs ord diff=", self_diff, " worst=", self_worst);
        }
    }

    SUBCASE("RG-04 update_cluster_mesh_pages renders cleanly through visibility buffer") {
        const Geometry initial = make_quad_geometry(0.5F, 0.5F);
        const Geometry updated = make_quad_geometry(1.1F, 1.1F);
        const render::Scene3D scene = base_scene();
        render::Material3D mat;
        mat.albedo = {0.2F, 0.85F, 0.45F, 1.0F};
        mat.roughness = 0.4F;

        const auto run = [&](render::RenderDevice& device) {
            const render::TextureId target = make_target(device, kSize, kSize);
            auto cm = device.create_cluster_mesh(initial.cluster_desc());
            REQUIRE(cm.ok());
            const std::uint64_t before = device.stats().visibility_draws;
            REQUIRE(device.begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(
                device.draw_cluster_mesh(cm.value(), kIdentity, mat, default_cluster_view(false))
                    .ok());
            REQUIRE(device.end_frame().ok());

            const std::array<render::ClusterIndexRange, 1> ranges{
                {{.first_index = 0U,
                  .index_count = static_cast<std::uint32_t>(updated.indices.size())}}};
            const std::array<std::uint8_t, 1> resident{1U};
            const render::ClusterMeshPageUpdate page_update{.vertices = updated.vertices,
                                                            .indices = updated.indices,
                                                            .cluster_ranges = ranges,
                                                            .group_resident = resident};
            REQUIRE(device.update_cluster_mesh_pages(cm.value(), page_update).ok());

            REQUIRE(device.begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(
                device.draw_cluster_mesh(cm.value(), kIdentity, mat, default_cluster_view(false))
                    .ok());
            REQUIRE(device.end_frame().ok());
            auto read = device.read_texture(target);
            REQUIRE_MESSAGE(read.ok(), (read.ok() ? "" : read.error().message));
            return std::pair{std::move(read).value(), device.stats().visibility_draws - before};
        };

        auto sw = render::create_software_device();
        const auto [sw_img, sw_vis] = run(*sw);
        CHECK(sw_vis == 2U);
        for (auto& device : slash::test::drawing_devices()) {
            if (device->backend() == render::Backend::Software ||
                !is_forward_backend(device->backend())) {
                continue;
            }
            CAPTURE(render::backend_name(device->backend()));
            const auto [gpu_img, gpu_vis] = run(*device);
            CHECK(gpu_vis == 2U);
            const auto [diff, worst] = differing(sw_img, gpu_img, 4);
            CHECK_MESSAGE(diff == 0, "page update cross-backend diff=", diff, " worst=", worst);
        }
    }

    SUBCASE("bypass keeps visibility_draws zero on GPU backends") {
        const Geometry geom = make_quad_geometry(0.8F, 0.8F);
#ifndef __EMSCRIPTEN__
        const render::CompiledShader spatial = compile_spatial_shader();
#endif
        render::Material3D opaque;
        opaque.albedo = {0.7F, 0.3F, 0.2F, 1.0F};
        for (auto& device : slash::test::drawing_devices()) {
            if (device->backend() == render::Backend::Software ||
                !is_forward_backend(device->backend())) {
                continue;
            }
            CAPTURE(render::backend_name(device->backend()));
            render::Scene3D compat = base_scene();
            compat.method = render::RenderMethod::Compatibility;
            CHECK(run_on_device(*device, compat, geom, kIdentity, opaque, true).second == 0U);

            const render::Scene3D fwd = base_scene();
            for (const auto mode : {render::Transparency::Alpha, render::Transparency::AlphaScissor,
                                    render::Transparency::AlphaHash}) {
                render::Material3D mat = opaque;
                mat.transparency = mode;
                CHECK(run_on_device(*device, fwd, geom, kIdentity, mat, true).second == 0U);
            }

            render::Material3D terrain = opaque;
            terrain.terrain.enabled = true;
            CHECK(run_on_device(*device, fwd, geom, kIdentity, terrain, true).second == 0U);

#ifndef __EMSCRIPTEN__
            auto sh = device->create_shader(spatial);
            REQUIRE(sh.ok());
            render::Material3D custom = opaque;
            custom.shader = sh.value();
            CHECK(run_on_device(*device, fwd, geom, kIdentity, custom, true).second == 0U);
#endif

            render::Scene3D sdfgi = fwd;
            sdfgi.sdfgi.enabled = true;
            const render::TextureId target = make_target(*device, kSize, kSize);
            auto cm = device->create_cluster_mesh(geom.cluster_desc());
            REQUIRE(cm.ok());
            const std::uint64_t before = device->stats().visibility_draws;
            REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = sdfgi}).ok());
            const auto res = device->draw_cluster_mesh(cm.value(), kIdentity, opaque,
                                                       default_cluster_view(false));
            CHECK_FALSE(res.ok());
            REQUIRE(device->end_frame().ok());
            CHECK(device->stats().visibility_draws == before);
        }
    }
}

#ifdef __EMSCRIPTEN__

// clang-format off
EM_JS(int, slash_vis_injector_install, (int mode), {
    const state = Module["slashWebGpu"];
    if (!state || !state.device) {
        return 0;
    }
    const device = state.device;
    if (Module["slashVisInjector"]) {
        Module["slashVisInjector"].restore();
    }
    const patches = [];
    const patchedTexProtos = new Set();
    const visTextures = new WeakSet();
    const patch = (obj, prop, makeWrapper) => {
        const saved = Object.getOwnPropertyDescriptor(obj, prop);
        const original = obj[prop];
        const value = makeWrapper(original);
        Object.defineProperty(obj, prop, saved && !saved.configurable
            ? { value } : { value, writable: true, configurable: true });
        patches.push(() => {
            if (saved) {
                Object.defineProperty(obj, prop, saved);
            } else {
                delete obj[prop];
            }
            const actual = Object.getOwnPropertyDescriptor(obj, prop);
            return saved ? actual && Object.keys(saved).every(key => Object.is(saved[key], actual[key]))
                         : !actual && obj[prop] === original;
        });
    };
    const ctx = {
        mode,
        armed: true,
        defer: mode === 6,
        visBufferPopsToDefer: 0,
        pushes: 0,
        pops: 0,
        nonDeferredPopsPending: 0,
        visTexturesCreated: 0,
        visTexturesDestroyed: 0,
        visWritePipelines: 0,
        visResolvePipelines: 0,
        visPipelinesAsyncStarted: 0,
        failedNonNull: 0,
        moduleInjected: 0,
        deferredSettledCount: 0,
        initialErrors: state.errors ? state.errors.length : 0,
        deferredPipelines: [],
        deferredVisBufferPops: [],
        restore() {
            for (const entry of [...ctx.deferredVisBufferPops, ...ctx.deferredPipelines]) {
                entry.release(false);
            }
            let ok = true;
            for (const restore of patches.reverse()) {
                ok = restore() && ok;
            }
            delete Module["slashVisInjector"];
            return ok ? 1 : 0;
        },
    };
    const createGate = (realPromise, label) => {
        let release;
        const gate = new Promise(resolve => { release = resolve; });
        const out = Promise.all([realPromise, gate]).then(([value, reject]) => {
            if (reject) {
                const error = new Error("injected visibility async pipeline rejection");
                error.reason = "validation";
                throw error;
            }
            return value;
        });
        const markSettled = () => queueMicrotask(() => { ctx.deferredSettledCount++; });
        out.then(markSettled, markSettled);
        return {
            label, out, released: false,
            release(reject) {
                if (this.released) {
                    return false;
                }
                this.released = true;
                release(reject);
                return true;
            },
        };
    };
    const trackTextureProto = (tex) => {
        const proto = Object.getPrototypeOf(tex);
        if (!proto || patchedTexProtos.has(proto)) {
            return;
        }
        patchedTexProtos.add(proto);
        patch(proto, "destroy", (origDestroy) => function() {
            if (visTextures.has(this)) {
                visTextures.delete(this);
                ctx.visTexturesDestroyed++;
            }
            return origDestroy.call(this);
        });
        patch(proto, "createView", (origCreateView) => function(desc) {
            if (ctx.armed && ctx.mode === 2 && ctx.failedNonNull === 0 && visTextures.has(this)) {
                const bad = origCreateView.call(this, { format: "rgba8unorm" });
                if (bad != null) {
                    ctx.failedNonNull++;
                }
                return bad;
            }
            return origCreateView.call(this, desc);
        });
    };
    try {
        patch(device, "pushErrorScope", (orig) => function(filter) {
            ctx.pushes++;
            return orig.call(this, filter);
        });
        patch(device, "popErrorScope", (orig) => function() {
            ctx.pops++;
            const realPromise = orig.call(this);
            if (ctx.armed && ctx.defer && ctx.visBufferPopsToDefer > 0) {
                ctx.visBufferPopsToDefer--;
                const entry = createGate(realPromise, "visibility buffer error scope");
                ctx.deferredVisBufferPops.push(entry);
                return entry.out;
            }
            ctx.nonDeferredPopsPending++;
            const markPop = () => {
                queueMicrotask(() => {
                    ctx.nonDeferredPopsPending--;
                });
            };
            realPromise.then(markPop, markPop);
            return realPromise;
        });
        patch(device, "createTexture", (orig) => function(desc) {
            if (!desc || desc.format !== "rg32uint") {
                return orig.call(this, desc);
            }
            ctx.visTexturesCreated++;
            const fail = ctx.armed && ctx.mode === 1 && ctx.failedNonNull === 0;
            const tex = orig.call(this, fail ? { ...desc, mipLevelCount: 99 } : desc);
            if (tex != null) {
                if (fail) {
                    ctx.failedNonNull++;
                }
                visTextures.add(tex);
                trackTextureProto(tex);
                if (ctx.armed && ctx.defer) {
                    ctx.visBufferPopsToDefer += 3;
                }
            }
            return tex;
        });
        patch(device, "createShaderModule", (orig) => function(desc) {
            const isVisWriteVs = desc && desc.label === "visibility write vertex";
            if (ctx.armed && ctx.mode === 4 && isVisWriteVs && ctx.failedNonNull === 0) {
                ctx.moduleInjected++;
                const bad = orig.call(this, { label: desc.label, code: "invalid wgsl {{{" });
                if (bad != null) {
                    ctx.failedNonNull++;
                }
                return bad;
            }
            return orig.call(this, desc);
        });
        patch(device, "createRenderPipeline", (orig) => function(desc) {
            const targets = desc.fragment && desc.fragment.targets;
            const format = targets && targets.length === 1 && targets[0] && targets[0].format;
            const write = desc.label === "visibility write pipeline" && format === "rg32uint";
            const resolve = desc.label === "visibility resolve pipeline" && format === "rgba8unorm";
            if (write) {
                ctx.visWritePipelines++;
            }
            const fail = (ctx.mode === 3 && write && ctx.visWritePipelines === 3) ||
                         (ctx.mode === 5 && resolve);
            if (ctx.armed && fail && ctx.failedNonNull === 0) {
                if (resolve) {
                    ctx.visResolvePipelines++;
                }
                const fragment = { ...desc.fragment, entryPoint: "missing_vis_entry" };
                const bad = orig.call(this, { ...desc, fragment });
                if (bad != null) {
                    ctx.failedNonNull++;
                }
                return bad;
            }
            return orig.call(this, desc);
        });
        patch(device, "createRenderPipelineAsync", (orig) => function(desc) {
            const label = desc && typeof desc.label === "string" ? desc.label : "";
            const isVis = label.startsWith("visibility ");
            if (isVis) {
                ctx.visPipelinesAsyncStarted++;
                if (label === "visibility write pipeline") {
                    ctx.visWritePipelines++;
                } else if (label === "visibility resolve pipeline") {
                    ctx.visResolvePipelines++;
                }
                if (ctx.armed && ctx.defer) {
                    const entry = createGate(orig.call(this, desc), label);
                    ctx.deferredPipelines.push(entry);
                    return entry.out;
                }
            }
            return orig.call(this, desc);
        });
        Module["slashVisInjector"] = ctx;
        return 1;
    } catch (err) {
        ctx.restore();
        throw err;
    }
});

EM_JS(void, slash_vis_injector_set_armed, (int armed), {
    if (Module["slashVisInjector"]) {
        Module["slashVisInjector"].armed = armed !== 0;
    }
});

EM_JS(int, slash_vis_injector_release_vis_buffer_pops, (int start, int count), {
    const ctx = Module["slashVisInjector"];
    if (!ctx) {
        return 0;
    }
    let released = 0;
    const end = Math.min(ctx.deferredVisBufferPops.length, start + count);
    for (let i = Math.max(0, start); i < end; ++i) {
        if (ctx.deferredVisBufferPops[i].release(false)) {
            released++;
        }
    }
    return released;
});

EM_JS(int, slash_vis_injector_release_pipelines, (int kind, int maxCount, int reject), {
    const ctx = Module["slashVisInjector"];
    if (!ctx) {
        return 0;
    }
    const labels = [
        "",
        "visibility write pipeline",
        "visibility resolve pipeline",
        "visibility material pipeline",
        "visibility mesh blend pipeline",
        "visibility resolve motion pipeline",
    ];
    const target = kind >= 0 && kind < labels.length ? labels[kind] : null;
    if (target === null) {
        return 0;
    }
    let released = 0;
    for (const entry of ctx.deferredPipelines) {
        if (released >= maxCount) {
            break;
        }
        if (entry.released) {
            continue;
        }
        if (target !== "" && entry.label !== target) {
            continue;
        }
        if (entry.release(reject !== 0)) {
            released++;
        }
    }
    return released;
});

EM_JS(int, slash_vis_injector_stat, (int which), {
    const ctx = Module["slashVisInjector"];
    if (!ctx) {
        return -1;
    }
    const state = Module["slashWebGpu"];
    switch (which) {
    case 0: return ctx.pushes;
    case 1: return ctx.pops;
    case 2: return ctx.visTexturesCreated;
    case 3: return ctx.visTexturesDestroyed;
    case 4: return ctx.visWritePipelines;
    case 5: return ctx.visResolvePipelines;
    case 6: return ctx.failedNonNull;
    case 7: return ctx.moduleInjected;
    case 8: return ctx.deferredPipelines.length;
    case 9: return ctx.deferredVisBufferPops.length;
    case 10: return ctx.deferredSettledCount;
    case 11: return ctx.nonDeferredPopsPending;
    case 12: return (state && state.errors ? state.errors.length : 0) - ctx.initialErrors;
    case 13: return ctx.visPipelinesAsyncStarted;
    default: return -1;
    }
});

EM_JS(int, slash_vis_injector_restore, (), {
    if (!Module["slashVisInjector"]) {
        return 1;
    }
    return Module["slashVisInjector"].restore();
});

EM_JS(int, slash_vis_injector_absent, (), {
    return Object.prototype.hasOwnProperty.call(Module, "slashVisInjector") ? 0 : 1;
});
// clang-format on

namespace {

constexpr int kStatPushes = 0;
constexpr int kStatPops = 1;
constexpr int kStatVisTexturesCreated = 2;
constexpr int kStatVisTexturesDestroyed = 3;
constexpr int kStatVisWritePipelines = 4;
constexpr int kStatVisResolvePipelines = 5;
constexpr int kStatFailedNonNull = 6;
constexpr int kStatModuleInjected = 7;
constexpr int kStatHeldPipelines = 8;
constexpr int kStatHeldVisBufferPops = 9;
constexpr int kStatSettledDeferred = 10;
constexpr int kStatNonDeferredPopsPending = 11;
constexpr int kStatUncapturedErrors = 12;
constexpr int kStatVisPipelinesAsyncStarted = 13;

constexpr int kModePassive = 0;
constexpr int kModeAsyncDefer = 6;

constexpr int kPipeKindAny = 0;
constexpr int kPipeKindWrite = 1;
constexpr int kPipeKindMaterial = 3;

bool wait_for_vis_async_settled(int expected_settled, int max_ticks = 2000) {
    for (int i = 0; i < max_ticks; ++i) {
        if (slash_vis_injector_stat(kStatSettledDeferred) >= expected_settled &&
            slash_vis_injector_stat(kStatNonDeferredPopsPending) == 0) {
            return true;
        }
        emscripten_sleep(1);
    }
    return false;
}

struct VisInjectorGuard {
    explicit VisInjectorGuard(int mode, bool* restored_ok = nullptr)
        : installed_(slash_vis_injector_install(mode) != 0), restored_ok_(restored_ok) {}
    ~VisInjectorGuard() {
        const bool ok = !installed_ || slash_vis_injector_restore() == 1;
        if (restored_ok_ != nullptr) {
            *restored_ok_ = ok;
        }
    }
    VisInjectorGuard(const VisInjectorGuard&) = delete;
    VisInjectorGuard& operator=(const VisInjectorGuard&) = delete;

private:
    bool installed_ = false;
    bool* restored_ok_ = nullptr;
};

#ifdef SLASH_RENDER_TEST_HOOKS
struct AsyncVisModeGuard {
    AsyncVisModeGuard() { detail::set_webgpu_async_visibility_for_test(true); }
    ~AsyncVisModeGuard() { detail::set_webgpu_async_visibility_for_test(false); }
    AsyncVisModeGuard(const AsyncVisModeGuard&) = delete;
    AsyncVisModeGuard& operator=(const AsyncVisModeGuard&) = delete;
};
#endif

}

TEST_CASE("WebGpuDevice validates visibility resources and evicts them on failure") {
    const Geometry geom = make_quad_geometry(1.0F, 1.0F);
    render::Material3D mat;
    mat.albedo = {0.8F, 0.35F, 0.2F, 1.0F};
    mat.roughness = 0.45F;
    const render::Color clear{.r = 0.08F, .g = 0.1F, .b = 0.14F, .a = 1.0F};

    const auto render_frame = [&](render::RenderDevice& device, render::TextureId target,
                                  const render::Scene3D& scene, bool clustered,
                                  render::ClusterMeshId cm, render::MeshId m) {
        const std::uint64_t before = device.stats().visibility_draws;
        REQUIRE(device.begin_frame({.target = target, .clear = clear, .scene = scene}).ok());
        if (clustered) {
            REQUIRE(device.draw_cluster_mesh(cm, kIdentity, mat, default_cluster_view(false)).ok());
        } else {
            REQUIRE(device.draw_mesh(m, kIdentity, mat).ok());
        }
        auto ended = device.end_frame();
        REQUIRE_MESSAGE(ended.ok(), (ended.ok() ? "" : ended.error().message));
        auto read = device.read_texture(target);
        REQUIRE_MESSAGE(read.ok(), (read.ok() ? "" : read.error().message));
        return std::pair{std::move(read).value(), device.stats().visibility_draws - before};
    };

    const auto with_guarded_device = [](int mode, bool force_async, auto&& body) -> bool {
        bool skipped = false;
        bool restored_ok = false;
        {
#ifdef SLASH_RENDER_TEST_HOOKS
            std::optional<AsyncVisModeGuard> async_mode;
            if (force_async) {
                async_mode.emplace();
            }
#else
            (void)force_async;
#endif
            VisInjectorGuard guard(mode, &restored_ok);
            auto device = slash::test::gpu_device();
            if (device == nullptr) {
                skipped = true;
            } else {
                REQUIRE(device->backend() == render::Backend::WebGpu);
                body(device);
            }
        }
        if (skipped) {
            return false;
        }
        CHECK(restored_ok);
        CHECK(slash_vis_injector_absent() == 1);
        return true;
    };

    SUBCASE("non-null failed setup falls back across two frames") {
        for (const int mode : {1, 2, 3, 4}) {
            CAPTURE(mode);
            const bool ran = with_guarded_device(mode, false, [&](auto& device) {
                const render::TextureId target = make_target(*device, 64, 64);
                const render::Scene3D scene = base_scene();
                auto cm = device->create_cluster_mesh(geom.cluster_desc());
                auto m = device->create_mesh(geom.vertices, geom.indices);
                REQUIRE(cm.ok());
                REQUIRE(m.ok());
                const auto [ord_img, ord_vis] =
                    render_frame(*device, target, scene, false, cm.value(), m.value());
                CHECK(ord_vis == 0U);
                const int pushes_before = slash_vis_injector_stat(kStatPushes);
                const int pops_before = slash_vis_injector_stat(kStatPops);
                const auto [f1_img, f1_vis] =
                    render_frame(*device, target, scene, true, cm.value(), m.value());
                const auto [f2_img, f2_vis] =
                    render_frame(*device, target, scene, true, cm.value(), m.value());
                CHECK(slash_vis_injector_stat(kStatFailedNonNull) == 1);
                CHECK(f1_vis == 0U);
                CHECK(f2_vis == 0U);
                const auto [diff1, worst1] = differing(ord_img, f1_img, 2);
                const auto [diff2, worst2] = differing(ord_img, f2_img, 2);
                CHECK_MESSAGE(diff1 == 0, "mode=", mode, " frame1 diff=", diff1, " worst=", worst1);
                CHECK_MESSAGE(diff2 == 0, "mode=", mode, " frame2 diff=", diff2, " worst=", worst2);
                CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
                CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);
                if (mode == 3) {
                    CHECK(slash_vis_injector_stat(kStatVisWritePipelines) == 3);
                }
                if (mode == 4) {
                    CHECK(slash_vis_injector_stat(kStatModuleInjected) == 1);
                }
                CHECK(slash_vis_injector_stat(kStatPushes) - slash_vis_injector_stat(kStatPops) ==
                      pushes_before - pops_before);
                CHECK(slash_vis_injector_stat(kStatUncapturedErrors) == 0);
                device.reset();
                CHECK(slash_vis_injector_stat(kStatPushes) == slash_vis_injector_stat(kStatPops));
            });
            if (!ran) {
                return;
            }
        }
    }

    SUBCASE("late resolve pipeline failure at fixed resolution evicts rg32uint texture") {
        (void)with_guarded_device(5, false, [&](auto& device) {
            slash_vis_injector_set_armed(0);
            const render::TextureId target = make_target(*device, 64, 64);
            render::Scene3D scene = base_scene();
            auto cm = device->create_cluster_mesh(geom.cluster_desc());
            auto m = device->create_mesh(geom.vertices, geom.indices);
            REQUIRE(cm.ok());
            REQUIRE(m.ok());

            const auto [f1_img, f1_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            (void)f1_img;
            CHECK(f1_vis == 1U);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 0);

            scene.ssao.enabled = true;
            const auto [ord_img, ord_vis] =
                render_frame(*device, target, scene, false, cm.value(), m.value());
            CHECK(ord_vis == 0U);
            slash_vis_injector_set_armed(1);
            const auto [f2_img, f2_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            const auto [f3_img, f3_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            CHECK(slash_vis_injector_stat(kStatFailedNonNull) == 1);
            CHECK(slash_vis_injector_stat(kStatVisResolvePipelines) == 1);
            CHECK(f2_vis == 0U);
            CHECK(f3_vis == 0U);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);
            const auto [diff2, worst2] = differing(ord_img, f2_img, 2);
            const auto [diff3, worst3] = differing(ord_img, f3_img, 2);
            CHECK_MESSAGE(diff2 == 0, "late fail frame2 diff=", diff2, " worst=", worst2);
            CHECK_MESSAGE(diff3 == 0, "late fail frame3 diff=", diff3, " worst=", worst3);
            CHECK(slash_vis_injector_stat(kStatUncapturedErrors) == 0);
            device.reset();
            CHECK(slash_vis_injector_stat(kStatPushes) == slash_vis_injector_stat(kStatPops));
        });
    }

    SUBCASE("visibility buffer resize and teardown retire textures and balance scopes") {
        (void)with_guarded_device(kModePassive, false, [&](auto& device) {
            const render::TextureId t64 = make_target(*device, 64, 64);
            const render::TextureId t96 = make_target(*device, 96, 96);
            const render::Scene3D scene = base_scene();
            auto cm = device->create_cluster_mesh(geom.cluster_desc());
            auto m = device->create_mesh(geom.vertices, geom.indices);
            REQUIRE(cm.ok());
            REQUIRE(m.ok());

            const auto [v64, v64_vis] =
                render_frame(*device, t64, scene, true, cm.value(), m.value());
            (void)v64;
            CHECK(v64_vis == 1U);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 0);

            const auto [o96, o96_vis] =
                render_frame(*device, t96, scene, false, cm.value(), m.value());
            CHECK(o96_vis == 0U);
            const auto [v96, v96_vis] =
                render_frame(*device, t96, scene, true, cm.value(), m.value());
            CHECK(v96_vis == 1U);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 2);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);
            const auto [diff96, worst96] = differing(o96, v96, 2);
            CHECK_MESSAGE(diff96 == 0, "resize96 diff=", diff96, " worst=", worst96);
            CHECK(slash_vis_injector_stat(kStatUncapturedErrors) == 0);

            device.reset();
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 2);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 2);
            CHECK(slash_vis_injector_stat(kStatPushes) == slash_vis_injector_stat(kStatPops));
        });
    }

#ifdef SLASH_RENDER_TEST_HOOKS
    SUBCASE("async visibility setup draws forward while pending then activates") {
        (void)with_guarded_device(kModeAsyncDefer, true, [&](auto& device) {
            const render::TextureId target = make_target(*device, 64, 64);
            render::Scene3D scene = base_scene();
            scene.ssao.enabled = true;
            auto cm = device->create_cluster_mesh(geom.cluster_desc());
            auto m = device->create_mesh(geom.vertices, geom.indices);
            REQUIRE(cm.ok());
            REQUIRE(m.ok());

            const auto [ord_img, ord_vis] =
                render_frame(*device, target, scene, false, cm.value(), m.value());
            CHECK(ord_vis == 0U);

            const auto [f1_img, f1_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            CHECK(f1_vis == 0U);
            const auto [diff1, worst1] = differing(ord_img, f1_img, 2);
            CHECK_MESSAGE(diff1 == 0, "async pending frame1 diff=", diff1, " worst=", worst1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 0);
            CHECK(slash_vis_injector_stat(kStatHeldVisBufferPops) == 3);
            CHECK(slash_vis_injector_stat(kStatVisWritePipelines) == 3);
            CHECK(slash_vis_injector_stat(kStatVisResolvePipelines) == 1);
            CHECK(slash_vis_injector_stat(kStatHeldPipelines) == 5);
            CHECK(slash_vis_injector_stat(kStatVisPipelinesAsyncStarted) == 5);

            int released = slash_vis_injector_release_vis_buffer_pops(0, 3);
            released += slash_vis_injector_release_pipelines(kPipeKindWrite, 2, 0);
            released += slash_vis_injector_release_pipelines(kPipeKindMaterial, 1, 0);
            REQUIRE(released == 6);
            REQUIRE(wait_for_vis_async_settled(released));

            const auto [f2_img, f2_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            CHECK(f2_vis == 0U);
            const auto [diff2, worst2] = differing(ord_img, f2_img, 2);
            CHECK_MESSAGE(diff2 == 0, "async pending frame2 diff=", diff2, " worst=", worst2);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatHeldPipelines) == 5);

            released += slash_vis_injector_release_pipelines(kPipeKindAny, 99, 0);
            REQUIRE(released == 8);
            REQUIRE(wait_for_vis_async_settled(released));

            const auto [f3_img, f3_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            const auto [f4_img, f4_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            CHECK(f3_vis == 1U);
            CHECK(f4_vis == 1U);
            const auto [diff3, worst3] = differing(ord_img, f3_img, 2);
            const auto [diff4, worst4] = differing(ord_img, f4_img, 2);
            CHECK_MESSAGE(diff3 == 0, "async active frame3 diff=", diff3, " worst=", worst3);
            CHECK_MESSAGE(diff4 == 0, "async active frame4 diff=", diff4, " worst=", worst4);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 0);
            CHECK(slash_vis_injector_stat(kStatUncapturedErrors) == 0);

            device.reset();
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);
            CHECK(slash_vis_injector_stat(kStatPushes) == slash_vis_injector_stat(kStatPops));
        });
    }

    SUBCASE("async pipeline rejection falls back without resurrection") {
        (void)with_guarded_device(kModeAsyncDefer, true, [&](auto& device) {
            const render::TextureId target = make_target(*device, 64, 64);
            const render::Scene3D scene = base_scene();
            auto cm = device->create_cluster_mesh(geom.cluster_desc());
            auto m = device->create_mesh(geom.vertices, geom.indices);
            REQUIRE(cm.ok());
            REQUIRE(m.ok());

            const auto [ord_img, ord_vis] =
                render_frame(*device, target, scene, false, cm.value(), m.value());
            CHECK(ord_vis == 0U);

            const auto [f1_img, f1_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            CHECK(f1_vis == 0U);
            const auto [diff1, worst1] = differing(ord_img, f1_img, 2);
            CHECK_MESSAGE(diff1 == 0, "async reject pending diff=", diff1, " worst=", worst1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 0);
            CHECK(slash_vis_injector_stat(kStatHeldVisBufferPops) == 3);
            CHECK(slash_vis_injector_stat(kStatVisWritePipelines) == 3);
            CHECK(slash_vis_injector_stat(kStatHeldPipelines) == 4);

            int released = slash_vis_injector_release_vis_buffer_pops(0, 3);
            released += slash_vis_injector_release_pipelines(kPipeKindWrite, 2, 0);
            REQUIRE(released == 5);
            REQUIRE(wait_for_vis_async_settled(released));

            const auto [f2_img, f2_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            CHECK(f2_vis == 0U);
            const auto [diff2, worst2] = differing(ord_img, f2_img, 2);
            CHECK_MESSAGE(diff2 == 0, "async partial write diff=", diff2, " worst=", worst2);

            released += slash_vis_injector_release_pipelines(kPipeKindWrite, 1, 1);
            REQUIRE(released == 6);
            REQUIRE(wait_for_vis_async_settled(released));
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);

            const auto [f3_img, f3_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            CHECK(f3_vis == 0U);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            const auto [diff3, worst3] = differing(ord_img, f3_img, 2);
            CHECK_MESSAGE(diff3 == 0, "async reject fallback diff=", diff3, " worst=", worst3);

            released += slash_vis_injector_release_pipelines(kPipeKindMaterial, 99, 0);
            REQUIRE(released == 7);
            REQUIRE(wait_for_vis_async_settled(released));

            const auto [f4_img, f4_vis] =
                render_frame(*device, target, scene, true, cm.value(), m.value());
            CHECK(f4_vis == 0U);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);
            const auto [diff4, worst4] = differing(ord_img, f4_img, 2);
            CHECK_MESSAGE(diff4 == 0, "async no-resurrection diff=", diff4, " worst=", worst4);
            CHECK(slash_vis_injector_stat(kStatUncapturedErrors) == 0);

            device.reset();
            CHECK(slash_vis_injector_stat(kStatPushes) == slash_vis_injector_stat(kStatPops));
        });
    }

    SUBCASE("async visibility resize ignores stale buffer callbacks") {
        (void)with_guarded_device(kModeAsyncDefer, true, [&](auto& device) {
            const render::TextureId t64 = make_target(*device, 64, 64);
            const render::TextureId t96 = make_target(*device, 96, 96);
            const render::Scene3D scene = base_scene();
            auto cm = device->create_cluster_mesh(geom.cluster_desc());
            auto m = device->create_mesh(geom.vertices, geom.indices);
            REQUIRE(cm.ok());
            REQUIRE(m.ok());

            const auto [ord96, ord96_vis] =
                render_frame(*device, t96, scene, false, cm.value(), m.value());
            CHECK(ord96_vis == 0U);

            const auto [f64_img, f64_vis] =
                render_frame(*device, t64, scene, true, cm.value(), m.value());
            (void)f64_img;
            CHECK(f64_vis == 0U);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 0);
            CHECK(slash_vis_injector_stat(kStatHeldVisBufferPops) == 3);
            CHECK(slash_vis_injector_stat(kStatHeldPipelines) == 4);

            const auto [f96_pending, f96_pending_vis] =
                render_frame(*device, t96, scene, true, cm.value(), m.value());
            CHECK(f96_pending_vis == 0U);
            const auto [diff_p, worst_p] = differing(ord96, f96_pending, 2);
            CHECK_MESSAGE(diff_p == 0, "resize pending96 diff=", diff_p, " worst=", worst_p);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 2);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);
            CHECK(slash_vis_injector_stat(kStatHeldVisBufferPops) == 6);
            CHECK(slash_vis_injector_stat(kStatHeldPipelines) == 4);

            int released = slash_vis_injector_release_vis_buffer_pops(0, 3);
            REQUIRE(released == 3);
            REQUIRE(wait_for_vis_async_settled(released));

            const auto [f96_after_stale, f96_stale_vis] =
                render_frame(*device, t96, scene, true, cm.value(), m.value());
            CHECK(f96_stale_vis == 0U);
            const auto [diff_s, worst_s] = differing(ord96, f96_after_stale, 2);
            CHECK_MESSAGE(diff_s == 0, "resize stale96 diff=", diff_s, " worst=", worst_s);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 2);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);

            released += slash_vis_injector_release_vis_buffer_pops(3, 3);
            released += slash_vis_injector_release_pipelines(kPipeKindAny, 99, 0);
            REQUIRE(released == 10);
            REQUIRE(wait_for_vis_async_settled(released));

            const auto [f96_active, f96_active_vis] =
                render_frame(*device, t96, scene, true, cm.value(), m.value());
            CHECK(f96_active_vis == 1U);
            const auto [diff_a, worst_a] = differing(ord96, f96_active, 2);
            CHECK_MESSAGE(diff_a == 0, "resize active96 diff=", diff_a, " worst=", worst_a);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 2);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);
            CHECK(slash_vis_injector_stat(kStatUncapturedErrors) == 0);

            device.reset();
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 2);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 2);
            CHECK(slash_vis_injector_stat(kStatPushes) == slash_vis_injector_stat(kStatPops));
        });
    }

    SUBCASE("async visibility teardown cancels before pending callbacks settle") {
        (void)with_guarded_device(kModeAsyncDefer, true, [&](auto& device) {
            const render::TextureId target = make_target(*device, 64, 64);
            const render::Scene3D scene = base_scene();
            auto cm = device->create_cluster_mesh(geom.cluster_desc());
            REQUIRE(cm.ok());

            const std::uint64_t before = device->stats().visibility_draws;
            REQUIRE(device->begin_frame({.target = target, .clear = clear, .scene = scene}).ok());
            REQUIRE(
                device->draw_cluster_mesh(cm.value(), kIdentity, mat, default_cluster_view(false))
                    .ok());
            auto ended = device->end_frame();
            REQUIRE_MESSAGE(ended.ok(), (ended.ok() ? "" : ended.error().message));
            CHECK(device->stats().visibility_draws == before);
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 0);
            CHECK(slash_vis_injector_stat(kStatHeldVisBufferPops) == 3);
            CHECK(slash_vis_injector_stat(kStatVisWritePipelines) == 3);
            CHECK(slash_vis_injector_stat(kStatHeldPipelines) == 4);

            device.reset();
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);

            int released = slash_vis_injector_release_vis_buffer_pops(0, 3);
            released += slash_vis_injector_release_pipelines(kPipeKindAny, 99, 0);
            REQUIRE(released == 7);
            REQUIRE(wait_for_vis_async_settled(released));
            CHECK(slash_vis_injector_stat(kStatVisTexturesCreated) == 1);
            CHECK(slash_vis_injector_stat(kStatVisTexturesDestroyed) == 1);
            CHECK(slash_vis_injector_stat(kStatPushes) == slash_vis_injector_stat(kStatPops));
            CHECK(slash_vis_injector_stat(kStatUncapturedErrors) == 0);
        });
    }
#endif
}

#endif

#ifdef SLASH_RENDER_TEST_HOOKS

namespace {

struct SmallTriangleDisableGuard {
    explicit SmallTriangleDisableGuard(bool disabled) noexcept {
        detail::set_small_triangles_disabled_for_test(disabled);
    }
    ~SmallTriangleDisableGuard() { detail::set_small_triangles_disabled_for_test(false); }
    SmallTriangleDisableGuard(const SmallTriangleDisableGuard&) = delete;
    SmallTriangleDisableGuard& operator=(const SmallTriangleDisableGuard&) = delete;
    SmallTriangleDisableGuard(SmallTriangleDisableGuard&&) = delete;
    SmallTriangleDisableGuard& operator=(SmallTriangleDisableGuard&&) = delete;
};

void add_tri(Geometry& g, Float3 a, Float3 b, Float3 c, Float3 normal = {0.0F, 0.0F, 1.0F},
             std::array<std::uint8_t, 4> rgba = {255, 255, 255, 255}) {
    const auto base = static_cast<std::uint32_t>(g.vertices.size());
    g.vertices.push_back({.position = a,
                          .normal = normal,
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {0.0F, 0.0F},
                          .rgba = rgba});
    g.vertices.push_back({.position = b,
                          .normal = normal,
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {1.0F, 0.0F},
                          .rgba = rgba});
    g.vertices.push_back({.position = c,
                          .normal = normal,
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {0.0F, 1.0F},
                          .rgba = rgba});
    g.indices.push_back(base);
    g.indices.push_back(base + 1U);
    g.indices.push_back(base + 2U);
}

void finalize_multi_cluster(Geometry& g,
                            const std::vector<std::pair<std::uint32_t, std::uint32_t>>& ranges) {
    g.groups.clear();
    g.clusters.clear();
    for (std::size_t idx = 0; idx < ranges.size(); ++idx) {
        const auto [first, count] = ranges.at(idx);
        Float3 low{1.0e9F, 1.0e9F, 1.0e9F};
        Float3 high{-1.0e9F, -1.0e9F, -1.0e9F};
        for (std::uint32_t k = 0U; k < count; ++k) {
            const auto& p = g.vertices.at(g.indices.at(std::size_t{first} + k)).position;
            for (std::size_t c = 0; c < 3; ++c) {
                low.at(c) = std::min(low.at(c), p.at(c));
                high.at(c) = std::max(high.at(c), p.at(c));
            }
        }
        const Float3 center{(low[0] + high[0]) * 0.5F, (low[1] + high[1]) * 0.5F,
                            (low[2] + high[2]) * 0.5F};
        float radius = 0.0F;
        for (std::uint32_t k = 0U; k < count; ++k) {
            const auto& p = g.vertices.at(g.indices.at(std::size_t{first} + k)).position;
            const float dx = p[0] - center[0];
            const float dy = p[1] - center[1];
            const float dz = p[2] - center[2];
            radius = std::max(radius, std::sqrt((dx * dx) + (dy * dy) + (dz * dz)));
        }
        const auto group_id = static_cast<std::int32_t>(idx);
        g.groups.push_back(
            {.center = center, .radius = radius, .error = std::numeric_limits<float>::max()});
        g.clusters.push_back({.first_index = first,
                              .index_count = count,
                              .center = center,
                              .radius = radius,
                              .cone_apex = center,
                              .cone_axis = {0.0F, 0.0F, -1.0F},
                              .cone_cutoff = 1.0F,
                              .refined = -1,
                              .group = group_id});
    }
}

render::Scene3D ortho_scene(float size, float aspect = 1.0F, float near_p = 0.0F,
                            float far_p = 10.0F) {
    render::Scene3D scene = base_scene();
    scene.camera = kIdentity;
    scene.projection = render::orthogonal(size, aspect, near_p, far_p);
    scene.lights = {{.type = render::LightType::Directional,
                     .color = {1.0F, 1.0F, 1.0F},
                     .energy = 1.0F,
                     .direction = {0.0F, 0.0F, -1.0F}}};
    return scene;
}

render::Material3D unshaded_ish(Float3 rgb, render::CullMode cull = render::CullMode::Back) {
    render::Material3D mat;
    mat.albedo = {rgb[0], rgb[1], rgb[2], 1.0F};
    mat.roughness = 0.9F;
    mat.metallic = 0.0F;
    mat.cull = cull;
    return mat;
}

struct SwRunResult {
    render::Image image;
    render::Stats stats;
};

template <typename Fn>
std::pair<SwRunResult, SwRunResult> compare_small_triangle_modes(Fn&& render_fn) {
    SwRunResult enabled;
    {
        const SmallTriangleDisableGuard guard(false);
        enabled = render_fn();
    }
    SwRunResult disabled;
    {
        const SmallTriangleDisableGuard guard(true);
        disabled = render_fn();
    }
    return {enabled, disabled};
}

void require_exact_parity(const SwRunResult& enabled, const SwRunResult& disabled,
                          std::string_view label) {
    const auto [diff, worst] = differing(enabled.image, disabled.image, 0);
    CHECK_MESSAGE(diff == 0, label, " mismatch count=", diff, " worst=", worst);
    CHECK(disabled.stats.small_triangle_draws == 0U);
    CHECK(enabled.stats.visibility_draws == disabled.stats.visibility_draws);
}

}

TEST_CASE("RG-06 software small-triangle visibility integration") {
    constexpr std::uint32_t kSize = 32U;

    SUBCASE("mixed eligible, large, clipped, zero-depth, unsafe-decoder, and ordinary geometry") {
        Geometry mixed;
        add_tri(mixed, {-10.0F, 6.0F, -5.0F}, {-7.0F, 6.0F, -5.0F}, {-10.0F, 3.0F, -5.0F});
        add_tri(mixed, {-2.0F, 6.0F, -5.0F}, {2.0F, 6.0F, -5.0F}, {-2.0F, 2.0F, -5.0F});
        add_tri(mixed, {5.0F, 6.0F, -5.0F}, {9.1F, 6.0F, -5.0F}, {5.0F, 2.0F, -5.0F});
        add_tri(mixed, {14.0F, 12.0F, -5.0F}, {18.0F, 12.0F, -5.0F}, {14.0F, 8.0F, -5.0F});
        add_tri(mixed, {-10.0F, -4.0F, -10.0F}, {-7.0F, -4.0F, -10.0F}, {-10.0F, -7.0F, -10.0F});
        add_tri(mixed, {-4.0F, -4.0F, -5.0F}, {-1.0F, -4.0F, -5.0F}, {-4.0F, -7.0F, -5.0F});
        finalize_single_cluster(mixed);

        Geometry large_only;
        add_tri(large_only, {-10.0F, -10.0F, -5.0F}, {10.0F, -10.0F, -5.0F},
                {-10.0F, 10.0F, -5.0F});
        finalize_single_cluster(large_only);

        Geometry ord_geom;
        add_tri(ord_geom, {-12.0F, -12.0F, -6.0F}, {12.0F, -12.0F, -6.0F}, {-12.0F, 12.0F, -6.0F});
        finalize_single_cluster(ord_geom);

        const render::Scene3D scene = ortho_scene(32.0F);
        const render::Material3D mixed_mat = unshaded_ish({0.95F, 0.25F, 0.2F});
        const render::Material3D large_mat = unshaded_ish({0.2F, 0.85F, 0.25F});
        const render::Material3D ord_mat = unshaded_ish({0.2F, 0.35F, 0.9F});

        const auto run_mixed = [&]() {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            const render::MeshId om =
                device->create_mesh(ord_geom.vertices, ord_geom.indices).value();
            const render::ClusterMeshId cm =
                device->create_cluster_mesh(mixed.cluster_desc()).value();
            REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(device->draw_mesh(om, kIdentity, ord_mat).ok());
            REQUIRE(device->draw_cluster_mesh(cm, kIdentity, mixed_mat, default_cluster_view(false))
                        .ok());
            REQUIRE(device->end_frame().ok());
            return SwRunResult{.image = device->read_texture(target).value(),
                               .stats = device->stats()};
        };
        const auto [en, dis] = compare_small_triangle_modes(run_mixed);
        require_exact_parity(en, dis, "mixed ortho");
        CHECK(en.stats.visibility_draws == 1U);
        CHECK(en.stats.small_triangle_draws == 1U);

        const auto run_large = [&]() {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            const render::ClusterMeshId cm =
                device->create_cluster_mesh(large_only.cluster_desc()).value();
            REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(device->draw_cluster_mesh(cm, kIdentity, large_mat, default_cluster_view(false))
                        .ok());
            REQUIRE(device->end_frame().ok());
            return SwRunResult{.image = device->read_texture(target).value(),
                               .stats = device->stats()};
        };
        const auto [large_en, large_dis] = compare_small_triangle_modes(run_large);
        require_exact_parity(large_en, large_dis, "large only");
        CHECK(large_en.stats.visibility_draws == 1U);
        CHECK(large_en.stats.small_triangle_draws == 0U);

        render::Scene3D persp_scene = base_scene();
        persp_scene.camera = kIdentity;
        persp_scene.projection = render::perspective(60.0F, 1.0F, 0.001F, 100.0F);
        persp_scene.lights = {{.type = render::LightType::Directional,
                               .color = {1.0F, 1.0F, 1.0F},
                               .energy = 1.0F,
                               .direction = {0.0F, 0.0F, -1.0F}}};
        const auto back_project = [&](float sx, float sy, float w) -> Float3 {
            const float ndc_x = ((2.0F * sx) / static_cast<float>(kSize)) - 1.0F;
            const float ndc_y = 1.0F - ((2.0F * sy) / static_cast<float>(kSize));
            return {(ndc_x * w) / persp_scene.projection[0],
                    (ndc_y * w) / persp_scene.projection[5], -w};
        };
        const Float3 u0 = back_project(20.0F, 10.0F, 16.0F);
        const Float3 u1 = back_project(23.0F, 10.0F, 0.002F);
        const Float3 u2 = back_project(20.0F, 13.0F, 16.0F);
        const auto project_clip = [&](const Float3& p) -> Float4 {
            const Mat4& m = persp_scene.projection;
            return {(m[0] * p[0]) + (m[4] * p[1]) + (m[8] * p[2]) + m[12],
                    (m[1] * p[0]) + (m[5] * p[1]) + (m[9] * p[2]) + m[13],
                    (m[2] * p[0]) + (m[6] * p[1]) + (m[10] * p[2]) + m[14],
                    (m[3] * p[0]) + (m[7] * p[1]) + (m[11] * p[2]) + m[15]};
        };
        const detail::SmallTriangleSetup unsafe_setup =
            detail::classify_small_triangle({project_clip(u0), project_clip(u1), project_clip(u2)},
                                            kSize, kSize, render::CullMode::Back);
        REQUIRE(unsafe_setup.status == detail::SmallTriangleStatus::UnsafeDecoder);

        Geometry persp_geom;
        add_tri(persp_geom, {-0.12F, 0.0F, -2.0F}, {0.12F, 0.0F, -2.0F}, {-0.12F, -0.24F, -2.0F});
        add_tri(persp_geom, u0, u1, u2);
        add_tri(persp_geom, {-0.8F, 0.8F, -2.0F}, {0.8F, 0.8F, -2.0F}, {-0.8F, -0.8F, -2.0F});
        finalize_single_cluster(persp_geom);
        const auto run_persp = [&]() {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            const render::ClusterMeshId cm =
                device->create_cluster_mesh(persp_geom.cluster_desc()).value();
            REQUIRE(
                device->begin_frame({.target = target, .clear = {}, .scene = persp_scene}).ok());
            REQUIRE(device->draw_cluster_mesh(cm, kIdentity, mixed_mat, default_cluster_view(false))
                        .ok());
            REQUIRE(device->end_frame().ok());
            return SwRunResult{.image = device->read_texture(target).value(),
                               .stats = device->stats()};
        };
        const auto [persp_en, persp_dis] = compare_small_triangle_modes(run_persp);
        require_exact_parity(persp_en, persp_dis, "mixed perspective");
        CHECK(persp_en.stats.visibility_draws == 1U);
        CHECK(persp_en.stats.small_triangle_draws == 1U);
        int unsafe_lit = 0;
        for (std::uint32_t y = 10U; y < 14U; ++y) {
            for (std::uint32_t x = 20U; x < 24U; ++x) {
                const auto p = pixel(persp_en.image, x, y);
                if (p[0] > p[2]) {
                    ++unsafe_lit;
                }
            }
        }
        CHECK(unsafe_lit >= 2);
    }

    SUBCASE("opposite equal-depth orders for clustered-clustered, mixed-same-draw, and ordinary") {
        const render::Scene3D scene = ortho_scene(32.0F, 1.0F, 0.0F, 10.0F);
        const render::Material3D red = unshaded_ish({0.95F, 0.1F, 0.1F});
        const render::Material3D blue = unshaded_ish({0.1F, 0.2F, 0.95F});
        const render::Material3D green = unshaded_ish({0.1F, 0.9F, 0.2F});

        Geometry small_a;
        add_tri(small_a, {-1.0F, 1.0F, -5.0F}, {2.0F, 1.0F, -5.0F}, {-1.0F, -2.0F, -5.0F});
        finalize_single_cluster(small_a);

        Geometry small_b;
        add_tri(small_b, {-1.0F, 1.0F, -5.0F}, {2.0F, 1.0F, -5.0F}, {-1.0F, -2.0F, -5.0F});
        finalize_single_cluster(small_b);

        for (const bool reverse_submit : {false, true}) {
            CAPTURE(reverse_submit);
            const auto run_pair = [&]() {
                auto device = render::create_software_device();
                const render::TextureId target = make_target(*device, kSize, kSize);
                const render::ClusterMeshId cm_a =
                    device->create_cluster_mesh(small_a.cluster_desc()).value();
                const render::ClusterMeshId cm_b =
                    device->create_cluster_mesh(small_b.cluster_desc()).value();
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                if (reverse_submit) {
                    REQUIRE(
                        device
                            ->draw_cluster_mesh(cm_b, kIdentity, blue, default_cluster_view(false))
                            .ok());
                    REQUIRE(
                        device->draw_cluster_mesh(cm_a, kIdentity, red, default_cluster_view(false))
                            .ok());
                } else {
                    REQUIRE(
                        device->draw_cluster_mesh(cm_a, kIdentity, red, default_cluster_view(false))
                            .ok());
                    REQUIRE(
                        device
                            ->draw_cluster_mesh(cm_b, kIdentity, blue, default_cluster_view(false))
                            .ok());
                }
                REQUIRE(device->end_frame().ok());
                return SwRunResult{.image = device->read_texture(target).value(),
                                   .stats = device->stats()};
            };
            const auto [en, dis] = compare_small_triangle_modes(run_pair);
            require_exact_parity(en, dis, "equal depth pair");
            CHECK(en.stats.visibility_draws == 2U);
            CHECK(en.stats.small_triangle_draws == 2U);
            const auto p = pixel(en.image, 15U, 15U);
            if (reverse_submit) {
                CHECK(p[2] > p[0]);
            } else {
                CHECK(p[0] > p[2]);
            }
        }

        const std::array<std::uint8_t, 4> red_vc{255U, 25U, 25U, 255U};
        const std::array<std::uint8_t, 4> blue_vc{25U, 50U, 255U, 255U};
        render::Material3D vc_mat = unshaded_ish({1.0F, 1.0F, 1.0F});
        vc_mat.vertex_color_use_as_albedo = true;

        Geometry small_plus_large_small_first;
        add_tri(small_plus_large_small_first, {-1.0F, 1.0F, -5.0F}, {2.0F, 1.0F, -5.0F},
                {-1.0F, -2.0F, -5.0F}, {0.0F, 0.0F, 1.0F}, red_vc);
        add_tri(small_plus_large_small_first, {-6.0F, 6.0F, -5.0F}, {6.0F, 6.0F, -5.0F},
                {-6.0F, -6.0F, -5.0F}, {0.0F, 0.0F, 1.0F}, blue_vc);
        finalize_single_cluster(small_plus_large_small_first);

        Geometry small_plus_large_large_first;
        add_tri(small_plus_large_large_first, {-6.0F, 6.0F, -5.0F}, {6.0F, 6.0F, -5.0F},
                {-6.0F, -6.0F, -5.0F}, {0.0F, 0.0F, 1.0F}, red_vc);
        add_tri(small_plus_large_large_first, {-1.0F, 1.0F, -5.0F}, {2.0F, 1.0F, -5.0F},
                {-1.0F, -2.0F, -5.0F}, {0.0F, 0.0F, 1.0F}, blue_vc);
        finalize_single_cluster(small_plus_large_large_first);

        for (const bool large_first : {false, true}) {
            CAPTURE(large_first);
            const Geometry& g =
                large_first ? small_plus_large_large_first : small_plus_large_small_first;
            const auto run_same = [&]() {
                auto device = render::create_software_device();
                const render::TextureId target = make_target(*device, kSize, kSize);
                const render::ClusterMeshId cm =
                    device->create_cluster_mesh(g.cluster_desc()).value();
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(
                    device->draw_cluster_mesh(cm, kIdentity, vc_mat, default_cluster_view(false))
                        .ok());
                REQUIRE(device->end_frame().ok());
                return SwRunResult{.image = device->read_texture(target).value(),
                                   .stats = device->stats()};
            };
            const auto [en, dis] = compare_small_triangle_modes(run_same);
            require_exact_parity(en, dis, "equal depth mixed same draw");
            CHECK(en.stats.small_triangle_draws == 1U);
            const auto same_p = pixel(en.image, 15U, 15U);
            CHECK(same_p[0] > same_p[2]);
        }

        Geometry ord_earlier_layer;
        add_tri(ord_earlier_layer, {-6.0F, 6.0F, -5.0F}, {6.0F, 6.0F, -5.0F},
                {-6.0F, -6.0F, -5.0F});
        finalize_single_cluster(ord_earlier_layer);

        Geometry ord_later_layer;
        add_tri(ord_later_layer, {-6.0F, 6.0F, -5.0F}, {6.0F, 6.0F, -5.0F}, {-6.0F, -6.0F, -5.0F});
        add_tri(ord_later_layer, {14.0F, 14.0F, -9.5F}, {15.0F, 14.0F, -9.5F},
                {14.0F, 13.0F, -9.5F});
        finalize_single_cluster(ord_later_layer);

        for (const bool ord_behind_layer : {false, true}) {
            CAPTURE(ord_behind_layer);
            const Geometry& og = ord_behind_layer ? ord_later_layer : ord_earlier_layer;
            const auto run_ord = [&]() {
                auto device = render::create_software_device();
                const render::TextureId target = make_target(*device, kSize, kSize);
                const render::MeshId om = device->create_mesh(og.vertices, og.indices).value();
                const render::ClusterMeshId cm =
                    device->create_cluster_mesh(small_a.cluster_desc()).value();
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(device->draw_mesh(om, kIdentity, green).ok());
                REQUIRE(device->draw_cluster_mesh(cm, kIdentity, red, default_cluster_view(false))
                            .ok());
                REQUIRE(device->end_frame().ok());
                return SwRunResult{.image = device->read_texture(target).value(),
                                   .stats = device->stats()};
            };
            const auto [en, dis] = compare_small_triangle_modes(run_ord);
            require_exact_parity(en, dis, "equal depth ordinary vs small");
            CHECK(en.stats.small_triangle_draws == 1U);
            const auto p = pixel(en.image, 15U, 15U);
            if (ord_behind_layer) {
                CHECK(p[0] > p[1]);
            } else {
                CHECK(p[1] > p[0]);
            }
        }

        Geometry far_layer_small;
        add_tri(far_layer_small, {-1.0F, 1.0F, -5.0F}, {2.0F, 1.0F, -5.0F}, {-1.0F, -2.0F, -5.0F});
        add_tri(far_layer_small, {12.0F, 12.0F, -9.5F}, {14.0F, 12.0F, -9.5F},
                {12.0F, 10.0F, -9.5F});
        finalize_single_cluster(far_layer_small);

        const auto run_reversed_camera_order = [&]() {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            const render::ClusterMeshId cm_far =
                device->create_cluster_mesh(far_layer_small.cluster_desc()).value();
            const render::ClusterMeshId cm_near =
                device->create_cluster_mesh(small_b.cluster_desc()).value();
            REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(device->draw_cluster_mesh(cm_far, kIdentity, red, default_cluster_view(false))
                        .ok());
            REQUIRE(device->draw_cluster_mesh(cm_near, kIdentity, blue, default_cluster_view(false))
                        .ok());
            REQUIRE(device->end_frame().ok());
            return SwRunResult{.image = device->read_texture(target).value(),
                               .stats = device->stats()};
        };
        const auto [rev_en, rev_dis] = compare_small_triangle_modes(run_reversed_camera_order);
        require_exact_parity(rev_en, rev_dis, "reversed camera vs submission order");
        CHECK(rev_en.stats.visibility_draws == 2U);
        CHECK(rev_en.stats.small_triangle_draws == 2U);
        const auto rev_p = pixel(rev_en.image, 15U, 15U);
        CHECK(rev_p[2] > rev_p[0]);
    }

    SUBCASE("adjacent reverse-Z depths win independent of draw order") {
        constexpr float kFar = 8.0F;
        const render::Scene3D scene = ortho_scene(32.0F, 1.0F, 0.0F, kFar);
        const float z_far = -3.25F;
        const float ndc_far = (z_far + kFar) / kFar;
        const float ndc_near = std::nextafter(ndc_far, 1.0F);
        const float z_near = (ndc_near * kFar) - kFar;
        REQUIRE(ndc_far == 0x1.3p-1F);
        REQUIRE(ndc_near == 0x1.300002p-1F);
        REQUIRE(z_near > z_far);
        const int far_layer = static_cast<int>(std::floor(-z_far * 16.0F / kFar));
        const int near_layer = static_cast<int>(std::floor(-z_near * 16.0F / kFar));
        REQUIRE(far_layer == near_layer);

        Geometry g_far;
        add_tri(g_far, {-1.0F, 1.0F, z_far}, {2.0F, 1.0F, z_far}, {-1.0F, -2.0F, z_far});
        finalize_single_cluster(g_far);
        Geometry g_near;
        add_tri(g_near, {-1.0F, 1.0F, z_near}, {2.0F, 1.0F, z_near}, {-1.0F, -2.0F, z_near});
        finalize_single_cluster(g_near);

        const render::Material3D far_mat = unshaded_ish({0.1F, 0.2F, 0.95F});
        const render::Material3D near_mat = unshaded_ish({0.95F, 0.85F, 0.1F});

        for (const bool near_first : {false, true}) {
            CAPTURE(near_first);
            const auto run_adj = [&]() {
                auto device = render::create_software_device();
                const render::TextureId target = make_target(*device, kSize, kSize);
                const render::ClusterMeshId cm_far =
                    device->create_cluster_mesh(g_far.cluster_desc()).value();
                const render::ClusterMeshId cm_near =
                    device->create_cluster_mesh(g_near.cluster_desc()).value();
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                if (near_first) {
                    REQUIRE(device
                                ->draw_cluster_mesh(cm_near, kIdentity, near_mat,
                                                    default_cluster_view(false))
                                .ok());
                    REQUIRE(device
                                ->draw_cluster_mesh(cm_far, kIdentity, far_mat,
                                                    default_cluster_view(false))
                                .ok());
                } else {
                    REQUIRE(device
                                ->draw_cluster_mesh(cm_far, kIdentity, far_mat,
                                                    default_cluster_view(false))
                                .ok());
                    REQUIRE(device
                                ->draw_cluster_mesh(cm_near, kIdentity, near_mat,
                                                    default_cluster_view(false))
                                .ok());
                }
                REQUIRE(device->end_frame().ok());
                return SwRunResult{.image = device->read_texture(target).value(),
                                   .stats = device->stats()};
            };
            const auto [en, dis] = compare_small_triangle_modes(run_adj);
            require_exact_parity(en, dis, "adjacent depth");
            CHECK(en.stats.small_triangle_draws == 2U);
            const auto p = pixel(en.image, 15U, 15U);
            CHECK(p[0] > p[2]);
        }
    }

    SUBCASE("shared-edge coverage, all cull modes, and non-first draw") {
        const render::Scene3D scene = ortho_scene(32.0F);
        Geometry shared_quad;
        add_tri(shared_quad, {-1.0F, 1.0F, -5.0F}, {2.0F, 1.0F, -5.0F}, {2.0F, -2.0F, -5.0F});
        add_tri(shared_quad, {-1.0F, 1.0F, -5.0F}, {2.0F, -2.0F, -5.0F}, {-1.0F, -2.0F, -5.0F});
        add_tri(shared_quad, {5.0F, 1.0F, -5.0F}, {5.0F, -2.0F, -5.0F}, {8.0F, 1.0F, -5.0F});
        finalize_single_cluster(shared_quad);

        for (const render::CullMode cull :
             {render::CullMode::Back, render::CullMode::Front, render::CullMode::Disabled}) {
            CAPTURE(static_cast<int>(cull));
            const render::Material3D mat = unshaded_ish({0.9F, 0.35F, 0.15F}, cull);
            const auto run_cull = [&]() {
                auto device = render::create_software_device();
                const render::TextureId target = make_target(*device, kSize, kSize);
                const render::ClusterMeshId cm =
                    device->create_cluster_mesh(shared_quad.cluster_desc()).value();
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(device->draw_cluster_mesh(cm, kIdentity, mat, default_cluster_view(false))
                            .ok());
                REQUIRE(device->end_frame().ok());
                return SwRunResult{.image = device->read_texture(target).value(),
                                   .stats = device->stats()};
            };
            const auto [en, dis] = compare_small_triangle_modes(run_cull);
            require_exact_parity(en, dis, "cull mode coverage");
            CHECK(en.stats.visibility_draws == 1U);
            CHECK(en.stats.small_triangle_draws == 1U);
            const auto cw_p = pixel(en.image, 16U, 16U);
            const auto ccw_p = pixel(en.image, 21U, 15U);
            if (cull == render::CullMode::Back) {
                CHECK(cw_p[0] > cw_p[2]);
                CHECK(ccw_p[0] < cw_p[0]);
            } else if (cull == render::CullMode::Front) {
                CHECK(ccw_p[0] > ccw_p[2]);
                CHECK(cw_p[0] < ccw_p[0]);
            } else {
                CHECK(cw_p[0] > cw_p[2]);
                CHECK(ccw_p[0] > ccw_p[2]);
            }
        }

        Geometry culled_only;
        add_tri(culled_only, {-1.0F, 1.0F, -5.0F}, {-1.0F, -2.0F, -5.0F}, {2.0F, 1.0F, -5.0F});
        finalize_single_cluster(culled_only);
        const auto run_culled_only = [&]() {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            const render::ClusterMeshId cm =
                device->create_cluster_mesh(culled_only.cluster_desc()).value();
            REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(device
                        ->draw_cluster_mesh(
                            cm, kIdentity, unshaded_ish({0.9F, 0.1F, 0.1F}, render::CullMode::Back),
                            default_cluster_view(false))
                        .ok());
            REQUIRE(device->end_frame().ok());
            return SwRunResult{.image = device->read_texture(target).value(),
                               .stats = device->stats()};
        };
        const auto [cull_en, cull_dis] = compare_small_triangle_modes(run_culled_only);
        require_exact_parity(cull_en, cull_dis, "culled only");
        CHECK(cull_en.stats.visibility_draws == 1U);
        CHECK(cull_en.stats.small_triangle_draws == 0U);

        Geometry large_first;
        add_tri(large_first, {-14.0F, 14.0F, -7.0F}, {14.0F, 14.0F, -7.0F},
                {-14.0F, -14.0F, -7.0F});
        finalize_single_cluster(large_first);
        Geometry tiny_second;
        add_tri(tiny_second, {-1.0F, 1.0F, -4.0F}, {2.0F, 1.0F, -4.0F}, {-1.0F, -2.0F, -4.0F});
        finalize_single_cluster(tiny_second);
        Geometry ord_bg;
        add_tri(ord_bg, {-16.0F, 16.0F, -8.0F}, {16.0F, 16.0F, -8.0F}, {-16.0F, -16.0F, -8.0F});
        finalize_single_cluster(ord_bg);
        const auto run_non_first = [&]() {
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            const render::MeshId om = device->create_mesh(ord_bg.vertices, ord_bg.indices).value();
            const render::ClusterMeshId cm0 =
                device->create_cluster_mesh(large_first.cluster_desc()).value();
            const render::ClusterMeshId cm1 =
                device->create_cluster_mesh(tiny_second.cluster_desc()).value();
            REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(device->draw_mesh(om, kIdentity, unshaded_ish({0.15F, 0.15F, 0.15F})).ok());
            REQUIRE(device
                        ->draw_cluster_mesh(cm0, kIdentity, unshaded_ish({0.2F, 0.4F, 0.9F}),
                                            default_cluster_view(false))
                        .ok());
            REQUIRE(device
                        ->draw_cluster_mesh(cm1, kIdentity, unshaded_ish({0.95F, 0.8F, 0.15F}),
                                            default_cluster_view(false))
                        .ok());
            REQUIRE(device->end_frame().ok());
            return SwRunResult{.image = device->read_texture(target).value(),
                               .stats = device->stats()};
        };
        const auto [nf_en, nf_dis] = compare_small_triangle_modes(run_non_first);
        require_exact_parity(nf_en, nf_dis, "non-first draw");
        CHECK(nf_en.stats.visibility_draws == 2U);
        CHECK(nf_en.stats.small_triangle_draws == 1U);
        const auto nf_px = pixel(nf_en.image, 15U, 15U);
        CHECK(nf_px[0] > nf_px[2]);
    }

    SUBCASE("resolution changes across frames") {
        Geometry tiny;
        add_tri(tiny, {-0.5F, 0.5F, -5.0F}, {2.0F, 0.5F, -5.0F}, {-0.5F, -2.0F, -5.0F});
        finalize_single_cluster(tiny);
        const render::Material3D mat = unshaded_ish({0.85F, 0.25F, 0.75F});
        const std::array<std::pair<std::uint32_t, std::uint32_t>, 4> sizes{
            {{32U, 32U}, {48U, 20U}, {19U, 13U}, {32U, 32U}}};

        const auto run_res = [&](bool disabled) {
            const SmallTriangleDisableGuard guard(disabled);
            auto device = render::create_software_device();
            const render::ClusterMeshId cm =
                device->create_cluster_mesh(tiny.cluster_desc()).value();
            std::vector<SwRunResult> frames;
            for (const auto& [w, h] : sizes) {
                const render::TextureId target = make_target(*device, w, h);
                const render::Scene3D scene =
                    ortho_scene(32.0F, static_cast<float>(w) / static_cast<float>(h));
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(device->draw_cluster_mesh(cm, kIdentity, mat, default_cluster_view(false))
                            .ok());
                REQUIRE(device->end_frame().ok());
                frames.push_back(
                    {.image = device->read_texture(target).value(), .stats = device->stats()});
            }
            return frames;
        };
        const std::vector<SwRunResult> en_frames = run_res(false);
        const std::vector<SwRunResult> dis_frames = run_res(true);
        REQUIRE(en_frames.size() == dis_frames.size());
        for (std::size_t i = 0; i < en_frames.size(); ++i) {
            CAPTURE(i);
            require_exact_parity(en_frames[i], dis_frames[i], "resize frame");
        }
        CHECK(en_frames.back().stats.small_triangle_draws > 0U);
        CHECK(dis_frames.back().stats.small_triangle_draws == 0U);
    }

    SUBCASE("invalid first sort depth falls back instead of dropping visibility draws") {
        render::Scene3D scene = base_scene();
        scene.camera = kIdentity;
        scene.projection = {1.0F, 0.0F, 0.0F, 0.0F,  0.0F, 1.0F, 0.0F, 0.0F,
                            0.0F, 0.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.5F, 0.0F};
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .energy = 1.0F,
                         .direction = {0.0F, 0.0F, -1.0F}}};

        Geometry geom;
        add_tri(geom, {-0.25F, 0.25F, -1.0F}, {0.5F, 0.25F, -1.0F}, {-0.25F, -0.5F, -1.0F});
        finalize_single_cluster(geom);

        render::ClusterMeshDesc overflow_desc = geom.cluster_desc();
        overflow_desc.low = {-1.0F, -1.0F, -1.0F};
        overflow_desc.high = {1.0F, 1.0F, std::numeric_limits<float>::max()};
        const render::ClusterMeshDesc natural_desc = geom.cluster_desc();

        const Mat4 scale_z4{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                            0.0F, 0.0F, 4.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
        const Mat4 scale_z4_tx1{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                0.0F, 0.0F, 4.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F};
        const render::Material3D red = unshaded_ish({0.95F, 0.1F, 0.1F});

        for (const bool invalid_first : {true, false}) {
            CAPTURE(invalid_first);
            const auto run_overflow = [&]() {
                auto device = render::create_software_device();
                const render::TextureId target = make_target(*device, kSize, kSize);
                const render::ClusterMeshId cm_overflow =
                    device->create_cluster_mesh(overflow_desc).value();
                const render::ClusterMeshId cm_valid =
                    device->create_cluster_mesh(natural_desc).value();
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                if (invalid_first) {
                    REQUIRE(device
                                ->draw_cluster_mesh(cm_overflow, scale_z4, red,
                                                    default_cluster_view(false))
                                .ok());
                    REQUIRE(device
                                ->draw_cluster_mesh(cm_valid, scale_z4_tx1, red,
                                                    default_cluster_view(false))
                                .ok());
                } else {
                    REQUIRE(device
                                ->draw_cluster_mesh(cm_valid, scale_z4_tx1, red,
                                                    default_cluster_view(false))
                                .ok());
                    REQUIRE(device
                                ->draw_cluster_mesh(cm_overflow, scale_z4, red,
                                                    default_cluster_view(false))
                                .ok());
                }
                REQUIRE(device->end_frame().ok());
                return SwRunResult{.image = device->read_texture(target).value(),
                                   .stats = device->stats()};
            };
            const auto [en, dis] = compare_small_triangle_modes(run_overflow);
            require_exact_parity(en, dis, "invalid sort depth fallback");
            CHECK(en.stats.visibility_draws == 2U);
            CHECK(en.stats.small_triangle_draws == 0U);
            const auto p0 = pixel(en.image, 15U, 15U);
            const auto p1 = pixel(en.image, 19U, 15U);
            CHECK(p0[0] > p0[2]);
            CHECK(p1[0] > p1[2]);
        }
    }

    SUBCASE("HZB full replay with multi-cluster tri_ranks and mixed triangles") {
        Geometry multi;
        constexpr Float3 kNormal{0, 0, 1};
        constexpr std::array<std::uint8_t, 4> kBlue{0, 0, 255, 255};
        add_tri(multi, {-10.0F, 4.0F, -5.0F}, {-7.0F, 4.0F, -5.0F}, {-10.0F, 1.0F, -5.0F}, kNormal,
                kBlue);
        add_tri(multi, {-12.0F, 6.0F, -5.0F}, {-4.0F, 6.0F, -5.0F}, {-12.0F, -2.0F, -5.0F});
        add_tri(multi, {4.0F, 3.0F, -8.0F}, {7.0F, 3.0F, -8.0F}, {4.0F, 0.0F, -8.0F}, kNormal,
                kBlue);
        add_tri(multi, {4.0F, 3.0F, -8.0F}, {11.0F, 3.0F, -8.0F}, {4.0F, -4.0F, -8.0F});
        finalize_multi_cluster(multi, {{6U, 6U}, {0U, 6U}});

        Geometry occluder;
        add_tri(occluder, {0.0F, 8.0F, -2.0F}, {16.0F, 8.0F, -2.0F}, {0.0F, -8.0F, -2.0F});
        add_tri(occluder, {16.0F, 8.0F, -2.0F}, {16.0F, -8.0F, -2.0F}, {0.0F, -8.0F, -2.0F});
        finalize_single_cluster(occluder);

        const render::Material3D occ_mat = unshaded_ish({0.25F, 0.25F, 0.3F});
        render::Material3D tgt_mat = unshaded_ish({0.95F, 0.7F, 0.1F});
        tgt_mat.vertex_color_use_as_albedo = true;
        const render::ClusterDrawView view = default_cluster_view(true);

        for (const bool with_ssao : {false, true}) {
            CAPTURE(with_ssao);
            render::Scene3D scene = ortho_scene(32.0F);
            if (with_ssao) {
                scene.ssao.enabled = true;
                scene.ssao.radius = 2.0F;
                scene.ssao.intensity = 1.5F;
            }
            const auto run_hzb = [&](bool disabled, render::ShadowCasting casting) {
                const SmallTriangleDisableGuard guard(disabled);
                auto device = render::create_software_device();
                const render::TextureId target = make_target(*device, kSize, kSize);
                const render::MeshId occ_m =
                    device->create_mesh(occluder.vertices, occluder.indices).value();
                const render::ClusterMeshId tgt_cm =
                    device->create_cluster_mesh(multi.cluster_desc()).value();
                std::vector<SwRunResult> frames;
                for (int f = 0; f < 2; ++f) {
                    const Mat4 occ_model = translation(f == 0 ? 0.0F : 32.0F, 0.0F, 0.0F);
                    REQUIRE(
                        device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                    REQUIRE(device->draw_mesh(occ_m, occ_model, occ_mat).ok());
                    REQUIRE(device
                                ->draw_cluster_mesh(tgt_cm, kIdentity, tgt_mat, view, 1U, casting,
                                                    kIdentity)
                                .ok());
                    REQUIRE(device->end_frame().ok());
                    frames.push_back(
                        {.image = device->read_texture(target).value(), .stats = device->stats()});
                }
                return frames;
            };
            const std::vector<SwRunResult> en_frames = run_hzb(false, render::ShadowCasting::On);
            const std::vector<SwRunResult> dis_frames = run_hzb(true, render::ShadowCasting::On);
            const auto no_caster = run_hzb(false, render::ShadowCasting::Off);
            for (std::size_t i = 0; i < 2U; ++i) {
                CAPTURE(i);
                CHECK(en_frames[i].image.pixels == no_caster[i].image.pixels);
                CHECK(en_frames[i].stats.draws == no_caster[i].stats.draws);
                CHECK(en_frames[i].stats.triangles == no_caster[i].stats.triangles);
                CHECK(en_frames[i].stats.visibility_draws == no_caster[i].stats.visibility_draws);
                CHECK(en_frames[i].stats.small_triangle_draws ==
                      no_caster[i].stats.small_triangle_draws);
                require_exact_parity(en_frames[i], dis_frames[i], "HZB replay");
            }
            CHECK(en_frames[0].stats.visibility_draws == 1U);
            CHECK(en_frames[0].stats.small_triangle_draws == 1U);
            CHECK(en_frames[1].stats.visibility_draws == 2U);
            CHECK(en_frames[1].stats.small_triangle_draws == 2U);
            CHECK(en_frames[1].stats.draws == en_frames[0].stats.draws + 3U);
            CHECK(dis_frames[1].stats.draws == dis_frames[0].stats.draws + 3U);
            CHECK(en_frames[1].stats.triangles == en_frames[0].stats.triangles + 6U);
            CHECK(dis_frames[1].stats.triangles == dis_frames[0].stats.triangles + 6U);
            for (const auto& [x, y] : {std::pair{6U, 12U}, std::pair{20U, 13U}}) {
                const auto tiny = pixel(en_frames[1].image, x, y);
                CHECK(tiny[2] > tiny[0]);
            }
            const auto disocc_px = pixel(en_frames[1].image, 21U, 14U);
            CHECK(disocc_px[0] > disocc_px[2]);
        }
    }

    SUBCASE("active prepass with SSAO, TAA, and moving small+large clustered geometry") {
        Geometry mixed;
        add_tri(mixed, {-1.0F, 1.0F, -5.0F}, {2.0F, 1.0F, -5.0F}, {-1.0F, -2.0F, -5.0F});
        add_tri(mixed, {-8.0F, -2.0F, -5.0F}, {8.0F, -2.0F, -5.0F}, {-8.0F, -10.0F, -5.0F});
        finalize_single_cluster(mixed);

        Geometry ord_floor;
        add_tri(ord_floor, {-14.0F, 14.0F, -7.0F}, {14.0F, 14.0F, -7.0F}, {-14.0F, -14.0F, -7.0F});
        finalize_single_cluster(ord_floor);

        render::Scene3D scene = ortho_scene(32.0F);
        scene.ssao.enabled = true;
        scene.ssao.radius = 2.0F;
        scene.ssao.intensity = 1.5F;
        scene.use_taa = true;

        const render::Material3D mat = unshaded_ish({0.9F, 0.35F, 0.2F});
        const render::Material3D floor_mat = unshaded_ish({0.6F, 0.65F, 0.7F});

        const auto run_prepass = [&](bool disabled) {
            const SmallTriangleDisableGuard guard(disabled);
            auto device = render::create_software_device();
            const render::TextureId target = make_target(*device, kSize, kSize);
            const render::MeshId om =
                device->create_mesh(ord_floor.vertices, ord_floor.indices).value();
            const render::ClusterMeshId cm =
                device->create_cluster_mesh(mixed.cluster_desc()).value();
            std::vector<SwRunResult> frames;
            for (int f = 0; f < 2; ++f) {
                const Mat4 cur = translation(static_cast<float>(f) * 1.0F, 0.0F, 0.0F);
                const Mat4 prev = translation(static_cast<float>(f - 1) * 1.0F, 0.0F, 0.0F);
                REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(device->draw_mesh(om, kIdentity, floor_mat).ok());
                REQUIRE(device
                            ->draw_cluster_mesh(cm, cur, mat, default_cluster_view(false), 1U,
                                                render::ShadowCasting::On, prev)
                            .ok());
                REQUIRE(device->end_frame().ok());
                frames.push_back(
                    {.image = device->read_texture(target).value(), .stats = device->stats()});
            }
            return frames;
        };
        const std::vector<SwRunResult> en_frames = run_prepass(false);
        const std::vector<SwRunResult> dis_frames = run_prepass(true);
        for (std::size_t i = 0; i < 2U; ++i) {
            CAPTURE(i);
            require_exact_parity(en_frames[i], dis_frames[i], "active prepass");
        }
        CHECK(en_frames[0].stats.visibility_draws == 1U);
        CHECK(en_frames[0].stats.small_triangle_draws == 1U);
        CHECK(en_frames[1].stats.visibility_draws == 2U);
        CHECK(en_frames[1].stats.small_triangle_draws == 2U);
    }
}

#endif

#if defined(SLASH_RENDER_TEST_HOOKS) && !defined(__EMSCRIPTEN__)
namespace {
struct SmallTriangleCapture {
    detail::SmallTriangleProbe probe;
    detail::SmallTriangleProbe* previous = detail::small_triangle_probe;
    SmallTriangleCapture() {
        probe.force_sparse = true;
        detail::small_triangle_probe = &probe;
    }
    ~SmallTriangleCapture() { detail::small_triangle_probe = previous; }
    SmallTriangleCapture(const SmallTriangleCapture&) = delete;
    SmallTriangleCapture& operator=(const SmallTriangleCapture&) = delete;
};
}

TEST_CASE("failed optional visibility allocation falls back for one frame and retries") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    detail::GpuGraphProbe probe;
    const auto target = make_target(*gpu, 32, 32);
    const auto scene = ortho_scene(32);
    const auto mesh = gpu->create_cluster_mesh(make_quad_geometry(6, 6).cluster_desc());
    REQUIRE(mesh.ok());
    const auto draw = [&] {
        REQUIRE(gpu->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
        REQUIRE(gpu->draw_cluster_mesh(mesh.value(), translation(0, 0, -4),
                                       {.unshaded = true, .cull = render::CullMode::Disabled},
                                       default_cluster_view(false))
                    .ok());
        const auto result = gpu->end_frame();
        REQUIRE_MESSAGE(result.ok(), (result.ok() ? "" : result.error().message));
        auto read = gpu->read_texture(target);
        REQUIRE(read.ok());
        return std::move(read).value();
    };
    const auto before = gpu->stats().visibility_draws;
    probe.failure = detail::GpuGraphProbe::Failure::Allocation;
    const auto fallback = draw();
    CHECK(gpu->stats().visibility_draws == before);
    CHECK(pixel(fallback, 16, 16)[0] > 200);
    const auto retry = draw();
    CHECK(gpu->stats().visibility_draws == before + 1U);
    CHECK(retry.pixels == fallback.pixels);
    const auto created = probe.texture_creations;
    CHECK(draw().pixels == retry.pixels);
    CHECK(probe.texture_creations == created);
    gpu->destroy_cluster_mesh(mesh.value());
    gpu->destroy_texture(target);
}

TEST_CASE("small GPU triangles use compute for dense draws and bypass sparse draws") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    SmallTriangleCapture capture;
    auto& probe = capture.probe;
    probe.force_sparse = false;
    const auto scene = ortho_scene(16.0F);
    const auto target = make_target(*gpu, 16, 16);
    Geometry grid;
    for (int y = -8; y < 8; ++y) {
        for (int x = -8; x < 8; ++x) {
            const auto a = static_cast<float>(x);
            const auto b = static_cast<float>(y);
            add_tri(grid, {a, b + 1, -4}, {a + 1, b + 1, -4}, {a, b, -4});
            add_tri(grid, {a + 1, b + 1, -4}, {a + 1, b, -4}, {a, b, -4});
        }
    }
    finalize_multi_cluster(grid, {{0, 384}, {384, 384}, {768, 384}, {1152, 384}});
    const auto dense = gpu->create_cluster_mesh(grid.cluster_desc());
    const auto sparse = gpu->create_cluster_mesh(make_quad_geometry(3, 3).cluster_desc());
    REQUIRE(dense.ok());
    REQUIRE(sparse.ok());
    const auto draw = [&](render::ClusterMeshId mesh, const Mat4& model) {
        REQUIRE(gpu->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
        REQUIRE(gpu->draw_cluster_mesh(mesh, model,
                                       {.unshaded = true, .cull = render::CullMode::Disabled},
                                       default_cluster_view(false))
                    .ok());
        const auto ended = gpu->end_frame();
        REQUIRE_MESSAGE(ended.ok(), (ended.ok() ? "" : ended.error().message));
        auto read = gpu->read_texture(target);
        REQUIRE(read.ok());
        return std::move(read).value();
    };
    const auto before = gpu->stats().small_triangle_draws;
    const auto actual = draw(dense.value(), kIdentity);
    if (!slash::platform::environment_variable("SLASH_EXPECT_SMALL_TRIANGLES").empty()) {
        REQUIRE(probe.available);
    }
    if (probe.available) {
        CHECK(gpu->stats().small_triangle_draws == before + 1U);
        REQUIRE(probe.arguments.size() == 4U);
        CHECK(probe.arguments[0] == 0U);
        REQUIRE(probe.keys.size() == 256U);
        CHECK(std::ranges::all_of(probe.keys, [](std::uint64_t key) { return key != 0U; }));
    }
    {
        const SmallTriangleDisableGuard scalar(true);
        CHECK(draw(dense.value(), kIdentity).pixels == actual.pixels);
    }
    const auto active = gpu->stats().small_triangle_draws;
    const auto single = draw(sparse.value(), translation(0, 0, -4));
    CHECK(pixel(single, 8, 8)[0] > 200);
    CHECK(gpu->stats().small_triangle_draws == active);
    CHECK(probe.keys.empty());
    gpu->destroy_cluster_mesh(sparse.value());
    gpu->destroy_cluster_mesh(dense.value());
    gpu->destroy_texture(target);
}

TEST_CASE("small GPU triangles share visibility and reverse depth with hardware") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    SmallTriangleCapture capture;
    auto& probe = capture.probe;
    auto& device = *gpu;
    const auto target = make_target(device, 32, 32);
    const auto scene = ortho_scene(32.0F, 1.0F, 0.0F, 8.0F);
    render::Material3D material;
    material.cull = render::CullMode::Disabled;
    material.vertex_color_use_as_albedo = true;
    material.unshaded = true;
    const auto geometry = [](bool small_first) {
        Geometry g;
        const auto tiny = [&] {
            add_tri(g, {-1, 1, -4}, {2, 1, -4}, {-1, -2, -4}, {0, 0, 1}, {255, 0, 0, 255});
        };
        const auto large = [&] {
            add_tri(g, {-6, 6, -4}, {6, 6, -4}, {-6, -6, -4}, {0, 0, 1}, {0, 0, 255, 255});
        };
        if (small_first) {
            tiny();
            large();
        } else {
            large();
            tiny();
        }
        finalize_single_cluster(g);
        return g;
    };
    for (const bool small_first : {false, true}) {
        CAPTURE(small_first);
        const auto mesh = device.create_cluster_mesh(geometry(small_first).cluster_desc());
        REQUIRE(mesh.ok());
        const auto draw = [&](bool disabled) {
            const SmallTriangleDisableGuard guard(disabled);
            REQUIRE(
                device.begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
            REQUIRE(device
                        .draw_cluster_mesh(mesh.value(), kIdentity, material,
                                           default_cluster_view(false))
                        .ok());
            const auto ended = device.end_frame();
            REQUIRE_MESSAGE(ended.ok(), (ended.ok() ? "" : ended.error().message));
            auto read = device.read_texture(target);
            REQUIRE_MESSAGE(read.ok(), (read.ok() ? "" : read.error().message));
            return std::move(read).value();
        };
        const auto expected = draw(true);
        const auto before = device.stats().small_triangle_draws;
        const auto actual = draw(false);
        CAPTURE(probe.dispatches);
        CAPTURE(probe.available);
        CHECK(actual.pixels == expected.pixels);
        const auto center = pixel(actual, 15, 15);
        CHECK(center[small_first ? 0 : 2] > 220);
        if (!slash::platform::environment_variable("SLASH_EXPECT_SMALL_TRIANGLES").empty()) {
            REQUIRE(probe.available);
        }
        if (probe.available) {
            REQUIRE(device.stats().small_triangle_draws == before + 1);
            REQUIRE(probe.arguments.size() == 4U);
            CHECK(probe.arguments[0] == (small_first ? 6U : 3U));
            CHECK(probe.arguments[1] == 1U);
            CHECK(probe.arguments[2] == 0U);
            CHECK(probe.arguments[3] == 0U);
            REQUIRE(probe.flags.size() == 3U);
            CHECK(probe.flags[0] == 2U);
            CHECK(probe.flags[1] == (small_first ? 1U : 0U));
            CHECK(probe.flags[2] == (small_first ? 0U : 1U));
            REQUIRE(probe.keys.size() == 1024U);
            const auto key = detail::decode_small_triangle_key(probe.keys[15U * 32U + 15U]);
            CHECK(key.valid);
            CHECK(key.depth == 0.5F);
            CHECK(key.rank == (small_first ? 0U : 1U));
            probe.reject_buffers = true;
            CHECK(draw(false).pixels == expected.pixels);
            CHECK(probe.keys.empty());
            CHECK(device.stats().small_triangle_draws == before + 1);
            CHECK(draw(false).pixels == expected.pixels);
            CHECK(device.stats().small_triangle_draws == before + 2);
        }
        device.destroy_cluster_mesh(mesh.value());
    }
    device.destroy_texture(target);
}

TEST_CASE("small GPU triangles keep per-job ranks and defer ambiguous subpixels and slopes") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    SmallTriangleCapture capture;
    auto& probe = capture.probe;
    auto scene = base_scene();
    scene.camera = kIdentity;
    scene.projection = kIdentity;
    scene.projection[10] = -1.0F;
    render::Material3D material;
    material.cull = render::CullMode::Disabled;
    material.unshaded = true;
    const auto run = [&](std::uint32_t w, std::uint32_t h, double x, bool slopes, bool fallback) {
        const auto position = [&](double sx, double sy, float depth) {
            return Float3{static_cast<float>(sx * 2.0 / w - 1.0),
                          static_cast<float>(1.0 - sy * 2.0 / h), -depth};
        };
        Geometry left;
        Geometry right;
        add_tri(left, position(6, 0, 0.25F), position(9, 0, 0.25F), position(6, 3, 0.25F));
        finalize_single_cluster(left);
        const double span = slopes ? 4.0 : 2.0;
        add_tri(right, position(x, 0, slopes ? 0.1F : 0.5F),
                position(x + span, 0, slopes ? 0.9F : 0.5F),
                position(x, span, slopes ? 0.47F : 0.5F));
        finalize_single_cluster(right);
        const auto first = gpu->create_cluster_mesh(left.cluster_desc());
        const auto second = gpu->create_cluster_mesh(right.cluster_desc());
        REQUIRE(first.ok());
        REQUIRE(second.ok());
        const auto target = make_target(*gpu, w, h);
        const auto draw = [&](bool disabled) {
            const SmallTriangleDisableGuard guard(disabled);
            REQUIRE(gpu->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(gpu->draw_cluster_mesh(first.value(), kIdentity, material,
                                           default_cluster_view(false))
                        .ok());
            REQUIRE(gpu->draw_cluster_mesh(second.value(), kIdentity, material,
                                           default_cluster_view(false))
                        .ok());
            const auto ended = gpu->end_frame();
            REQUIRE_MESSAGE(ended.ok(), (ended.ok() ? "" : ended.error().message));
            const auto image = gpu->read_texture(target);
            REQUIRE(image.ok());
            return image.value();
        };
        const auto expected = draw(true);
        const auto actual = draw(false);
        CHECK(actual.pixels == expected.pixels);
        if (probe.available) {
            REQUIRE(probe.keys.size() == std::size_t{w} * h);
            REQUIRE(probe.flags.size() == 4U);
            CHECK(probe.flags[0] == 1U);
            CHECK(probe.flags[1] == 1U);
            CHECK(probe.flags[2] == 1U);
            CHECK(probe.flags[3] == (fallback ? 0U : 1U));
            const auto other = detail::decode_small_triangle_key(probe.keys[6U]);
            REQUIRE(other.valid);
            CHECK(other.depth == 0.25F);
            const std::uint32_t at = w == 16U ? 2U : 12288U;
            const auto sample = detail::decode_small_triangle_key(probe.keys[at]);
            REQUIRE(probe.arguments.size() == 8U);
            CHECK(probe.arguments[4] == (fallback ? 3U : 0U));
            if (fallback) {
                CHECK_FALSE(sample.valid);
                if (slopes) {
                    CHECK(pixel(actual, at, 0U)[0] > 200);
                }
            } else {
                REQUIRE(sample.valid);
                CHECK(sample.rank != other.rank);
                CHECK(sample.depth == 0.5F);
                CHECK(pixel(actual, at, 0U)[0] > 200);
                CHECK(probe.keys[at + 1U] != 0U);
                CHECK(probe.keys[w + at] != 0U);
            }
        }
        gpu->destroy_cluster_mesh(second.value());
        gpu->destroy_cluster_mesh(first.value());
        gpu->destroy_texture(target);
    };
    run(16, 8, 0.0, true, true);
    if (probe.available) {
        run(16384, 4, 3145856.375 / 256.0, false, true);
        run(16384, 4, 12288.5, false, false);
        run(16, 8, 0.0, true, true);
    }
}

TEST_CASE("small GPU triangles regenerate the winning keys after a disocclusion") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    detail::GpuGraphProbe graph;
    SmallTriangleCapture capture;
    auto& probe = capture.probe;
    Geometry multi;
    constexpr Float3 kNormal{0, 0, 1};
    constexpr std::array<std::uint8_t, 4> kBlue{0, 0, 255, 255};
    add_tri(multi, {-10, 4, -5}, {-7, 4, -5}, {-10, 1, -5}, kNormal, kBlue);
    add_tri(multi, {-12, 6, -5}, {-4, 6, -5}, {-12, -2, -5});
    add_tri(multi, {4, 3, -8}, {7, 3, -8}, {4, 0, -8}, kNormal, kBlue);
    add_tri(multi, {4, 3, -8}, {11, 3, -8}, {4, -4, -8});
    finalize_multi_cluster(multi, {{6, 6}, {0, 6}});
    Geometry wall;
    add_tri(wall, {0, 8, -2}, {16, 8, -2}, {0, -8, -2});
    add_tri(wall, {16, 8, -2}, {16, -8, -2}, {0, -8, -2});
    auto occluder = gpu->create_mesh(wall.vertices, wall.indices);
    auto mesh = gpu->create_cluster_mesh(multi.cluster_desc());
    REQUIRE(occluder.ok());
    REQUIRE(mesh.ok());
    render::Material3D mat;
    mat.albedo = {1, 0.5F, 0.25F, 1};
    mat.unshaded = true;
    mat.vertex_color_use_as_albedo = true;
    for (bool prepass : {false, true}) {
        CAPTURE(prepass);
        auto scene = ortho_scene(32);
        scene.ssao.enabled = prepass;
        const auto target = make_target(*gpu, 32, 32);
        const auto draw = [&](float shift) {
            REQUIRE(gpu->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
            REQUIRE(gpu->draw_mesh(occluder.value(), translation(shift, 0, 0),
                                   {.unshaded = true, .cull = render::CullMode::Disabled})
                        .ok());
            REQUIRE(gpu->draw_cluster_mesh(mesh.value(), kIdentity, mat, default_cluster_view(true),
                                           1, render::ShadowCasting::On, kIdentity)
                        .ok());
            const auto end = gpu->end_frame();
            REQUIRE_MESSAGE(end.ok(), (end.ok() ? "" : end.error().message));
            auto img = gpu->read_texture(target);
            REQUIRE(img.ok());
            return std::move(img).value();
        };
        const auto blocked = draw(0);
        const auto before = probe.dispatches;
        const auto exposed = draw(32);
        if (probe.available) {
            REQUIRE(probe.keys.size() == 1024);
            if (gpu->backend() != render::Backend::D3D12) {
                CHECK(probe.dispatches == before + (prepass ? 3U : 2U));
                REQUIRE(graph.visibility_images.size() == (prepass ? 3U : 2U));
                REQUIRE(graph.visibility_images.front() != nullptr);
                CHECK(std::ranges::all_of(graph.visibility_images, [&](const auto image) {
                    return image == graph.visibility_images.front();
                }));
                if (!prepass) {
                    REQUIRE(graph.world_images.size() == 2U);
                    REQUIRE(graph.world_images[0] != nullptr);
                    CHECK(graph.world_images[0] == graph.world_images[1]);
                }
            }
            CHECK(probe.flags == std::vector<std::uint32_t>{4, 1, 0, 1, 0});
            CHECK(probe.keys[13U * 32U + 20U] != 0);
            CHECK(probe.keys[12U * 32U + 6U] != 0);
        }
        CHECK(pixel(blocked, 20, 13) != pixel(exposed, 20, 13));
        for (const auto& [x, y] : {std::pair{6U, 12U}, std::pair{20U, 13U}}) {
            const auto p = pixel(exposed, x, y);
            CHECK(p[2] > p[0]);
        }
        const auto large = pixel(exposed, 21, 14);
        CHECK(large[0] > large[2]);
        {
            const SmallTriangleDisableGuard hardware_only(true);
            ++scene.hzb_origin_revision;
            CHECK(draw(32).pixels == exposed.pixels);
        }
        gpu->destroy_texture(target);
    }
    gpu->destroy_cluster_mesh(mesh.value());
    gpu->destroy_mesh(occluder.value());
}

TEST_CASE("small GPU triangles preserve moving visibility across TAA and FSR histories") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    SmallTriangleCapture capture;
    Geometry square;
    add_tri(square, {-1, 2, -4}, {2, 2, -4}, {-1, -1, -4});
    add_tri(square, {2, 2, -4}, {2, -1, -4}, {-1, -1, -4});
    finalize_single_cluster(square);
    const auto mesh = gpu->create_cluster_mesh(square.cluster_desc());
    REQUIRE(mesh.ok());
    render::Material3D mat;
    mat.unshaded = true;
    mat.albedo = {1, 0, 0, 1};
    mat.cull = render::CullMode::Disabled;
    for (int mode : {0, 2, 3}) {
        CAPTURE(mode);
        auto scene = ortho_scene(32.0F, 1.0F, 0.0F, 8.0F);
        if (mode == 0) {
            scene.use_taa = true;
        } else {
            scene.fsr2 = render::Fsr2Scaling{.scale = 0.75F, .sharpness = 0.2F, .fsr3 = mode == 3};
        }
        const auto hardware = make_target(*gpu, 32, 32);
        const auto mixed = make_target(*gpu, 32, 32);
        for (int frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            const auto model = translation(static_cast<float>(frame), 0, 0);
            const auto previous = translation(static_cast<float>(std::max(frame - 1, 0)), 0, 0);
            const auto draw = [&](render::TextureId target, bool disabled) {
                const SmallTriangleDisableGuard guard(disabled);
                REQUIRE(gpu->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
                REQUIRE(gpu->draw_cluster_mesh(mesh.value(), model, mat,
                                               default_cluster_view(false), 1U,
                                               render::ShadowCasting::On, previous)
                            .ok());
                const auto end = gpu->end_frame();
                REQUIRE_MESSAGE(end.ok(), (end.ok() ? "" : end.error().message));
                auto read = gpu->read_texture(target);
                REQUIRE(read.ok());
                return std::move(read).value();
            };
            const auto reference = draw(hardware, true);
            CHECK(capture.probe.keys.empty());
            const auto image = draw(mixed, false);
            if (capture.probe.available) {
                const std::size_t side = mode == 0 ? 32U : 24U;
                REQUIRE(capture.probe.keys.size() == side * side);
                CHECK(std::ranges::any_of(capture.probe.keys,
                                          [](std::uint64_t key) { return key != 0U; }));
                REQUIRE(capture.probe.arguments.size() == 4U);
                CHECK(capture.probe.arguments[0] == 0U);
            }
            CHECK(pixel(reference, static_cast<std::uint32_t>(16 + frame), 15U)[0] > 100);
            CHECK(image.pixels == reference.pixels);
        }
        gpu->destroy_texture(mixed);
        gpu->destroy_texture(hardware);
    }
    gpu->destroy_cluster_mesh(mesh.value());
}

TEST_CASE("small GPU triangles preserve coverage at a mixed seam near a snap boundary") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    SmallTriangleCapture capture;
    auto& probe = capture.probe;
    probe.force_sparse = false;
    constexpr std::uint32_t kWidth = 1920;
    constexpr std::uint32_t kHeight = 4;
    auto scene = base_scene();
    scene.camera = kIdentity;
    scene.projection = kIdentity;
    scene.projection[10] = -1.0F;
    const auto position = [](double x, double y) {
        return Float3{static_cast<float>(x * 2.0 / kWidth - 1.0),
                      static_cast<float>(1.0 - y * 2.0 / kHeight), -0.5F};
    };
    const auto target = make_target(*gpu, kWidth, kHeight);
    render::Material3D mat;
    mat.cull = render::CullMode::Disabled;
    mat.unshaded = true;
    mat.vertex_color_use_as_albedo = true;
    for (const bool small_left : {true, false}) {
        CAPTURE(small_left);
        constexpr double kEdge = 1488.5 + 31.0 / 16384.0;
        Geometry seam;
        add_tri(seam, position(kEdge, 0), position(kEdge, 4),
                position(kEdge - (small_left ? 3 : 7), 2), {0, 0, 1}, {255, 0, 0, 255});
        add_tri(seam, position(kEdge, 4), position(kEdge, 0),
                position(kEdge + (small_left ? 7 : 3), 2), {0, 0, 1}, {0, 0, 255, 255});
        add_tri(seam, position(0, 0), position(0.25, 0), position(0, 0.25));
        for (std::uint32_t i = 3; i < kWidth * kHeight; ++i) {
            seam.indices.insert(seam.indices.end(), {6U, 7U, 8U});
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
        for (std::uint32_t first = 0; first < seam.indices.size(); first += 384U) {
            ranges.emplace_back(first, 384U);
        }
        finalize_multi_cluster(seam, ranges);
        const auto mesh = gpu->create_cluster_mesh(seam.cluster_desc());
        REQUIRE(mesh.ok());
        const auto draw = [&](bool disabled) {
            const SmallTriangleDisableGuard guard(disabled);
            REQUIRE(
                gpu->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene}).ok());
            REQUIRE(
                gpu->draw_cluster_mesh(mesh.value(), kIdentity, mat, default_cluster_view(false))
                    .ok());
            REQUIRE(gpu->end_frame().ok());
            auto read = gpu->read_texture(target);
            REQUIRE(read.ok());
            return std::move(read).value();
        };
        const auto hardware = draw(true);
        const auto mixed = draw(false);
        for (std::uint32_t y = 0; y < kHeight; ++y) {
            const auto p = pixel(hardware, 1488, y);
            CHECK(p[0] + p[2] > 200);
        }
        CHECK(mixed.pixels == hardware.pixels);
        if (probe.available) {
            REQUIRE(probe.flags.size() == 1U + kWidth * kHeight);
            CHECK(probe.flags[1] == 0U);
            CHECK(probe.flags[2] == 0U);
            CHECK(probe.flags[3] == 1U);
        }
        gpu->destroy_cluster_mesh(mesh.value());
    }
    gpu->destroy_texture(target);
}

TEST_CASE("small GPU triangles preserve ordinary depth on slopes and perspective overlaps") {
    auto gpu = slash::test::gpu_device();
    if (!gpu) {
        return;
    }
    SmallTriangleCapture capture;
    capture.probe.force_sparse = false;
    const auto target = make_target(*gpu, 16, 16);
    for (const bool perspective : {false, true}) {
        CAPTURE(perspective);
        auto scene = base_scene();
        scene.camera = kIdentity;
        scene.projection = kIdentity;
        scene.projection[10] = -1.0F;
        if (perspective) {
            scene.projection = {};
            scene.projection[0] = scene.projection[5] = scene.projection[14] = 1;
            scene.projection[11] = -1;
        }
        const auto vertex = [perspective](float x, float y, float depth) {
            const float w = perspective ? 2.01171875F : 1.0F;
            return Float3{(x / 8.0F - 1.0F) * w, (1.0F - y / 8.0F) * w, perspective ? -w : -depth};
        };
        for (int offset : {-1, 0, 1}) {
            if (perspective && offset != 0) {
                continue;
            }
            CAPTURE(offset);
            Geometry ordinary;
            add_tri(ordinary, vertex(0, 0, 0.25F), vertex(3, 0, 0.75F), vertex(0, 3, 0.25F));
            Geometry clustered = ordinary;
            if (offset != 0) {
                for (auto& v : clustered.vertices) {
                    v.position[2] = std::nextafter(v.position[2], static_cast<float>(-offset));
                }
            }
            add_tri(clustered, vertex(0, 8, 0.25F), vertex(0.25F, 8, 0.25F),
                    vertex(0, 8.25F, 0.25F));
            for (int i = 2; i < 256; ++i) {
                clustered.indices.insert(clustered.indices.end(), {3U, 4U, 5U});
            }
            finalize_multi_cluster(clustered, {{0, 384}, {384, 384}});
            const auto red = gpu->create_mesh(ordinary.vertices, ordinary.indices);
            const auto blue = gpu->create_cluster_mesh(clustered.cluster_desc());
            REQUIRE(red.ok());
            REQUIRE(blue.ok());
            for (const bool first : {false, true}) {
                CAPTURE(first);
                const auto draw = [&](bool disabled) {
                    const SmallTriangleDisableGuard guard(disabled);
                    REQUIRE(
                        gpu->begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene})
                            .ok());
                    const auto draw_blue = [&] {
                        REQUIRE(gpu->draw_cluster_mesh(blue.value(), kIdentity,
                                                       {.albedo = {0, 0, 1, 1},
                                                        .unshaded = true,
                                                        .cull = render::CullMode::Disabled},
                                                       default_cluster_view(false))
                                    .ok());
                    };
                    if (first) {
                        draw_blue();
                    }
                    REQUIRE(gpu->draw_mesh(red.value(), kIdentity,
                                           {.albedo = {1, 0, 0, 1},
                                            .unshaded = true,
                                            .cull = render::CullMode::Disabled})
                                .ok());
                    if (!first) {
                        draw_blue();
                    }
                    REQUIRE(gpu->end_frame().ok());
                    auto read = gpu->read_texture(target);
                    REQUIRE(read.ok());
                    return std::move(read).value();
                };
                const auto hardware = draw(true);
                const auto mixed = draw(false);
                if (offset == 0) {
                    CHECK(pixel(hardware, 0, 0)[0] > 200);
                }
                CHECK(mixed.pixels == hardware.pixels);
                if (capture.probe.available) {
                    REQUIRE(capture.probe.flags.size() == 257U);
                    CHECK(capture.probe.flags[1] == 0U);
                }
            }
            gpu->destroy_mesh(red.value());
            gpu->destroy_cluster_mesh(blue.value());
        }
    }
    gpu->destroy_texture(target);
}
#endif
