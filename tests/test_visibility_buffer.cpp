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
