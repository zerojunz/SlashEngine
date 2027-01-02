#include "../engine/render/src/mesh_shading.hpp"
#include "../engine/render/src/subsurface.hpp"
#include "devices.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/perceptual.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = render::detail;
namespace json = slash::json;
namespace world = slash::world;
using render::Image;
using render::Material3D;
using render::RenderDevice;
using render::TextureId;
using render::Vertex3D;
using Float3 = std::array<float, 3>;
using Mat4 = std::array<float, 16>;

namespace {

constexpr Mat4 kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

std::array<int, 4> pixel(const Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = ((static_cast<std::size_t>(y) * image.width) + x) * 4U;
    return {image.pixels.at(at), image.pixels.at(at + 1U), image.pixels.at(at + 2U),
            image.pixels.at(at + 3U)};
}

std::pair<int, int> differing(const Image& a, const Image& b, int by) {
    int count = 0;
    int worst = 0;
    for (std::uint32_t y = 0; y < a.height; ++y) {
        for (std::uint32_t x = 0; x < a.width; ++x) {
            const auto p = pixel(a, x, y);
            const auto q = pixel(b, x, y);
            int most = 0;
            for (std::size_t c = 0; c < 4U; ++c) {
                most = std::max(most, std::abs(p.at(c) - q.at(c)));
            }
            if (most > by) {
                ++count;
            }
            worst = std::max(worst, most);
        }
    }
    return {count, worst};
}

std::vector<Vertex3D> make_sphere(float radius, int rings = 16, int segments = 24) {
    const auto corner = [&](int ring, int segment) {
        const float theta =
            std::numbers::pi_v<float> * static_cast<float>(ring) / static_cast<float>(rings);
        const float phi = 2.0F * std::numbers::pi_v<float> * static_cast<float>(segment) /
                          static_cast<float>(segments);
        const slash::Vec2f cs_t = slash::cos_sin(theta);
        const slash::Vec2f cs_p = slash::cos_sin(phi);
        const Float3 n{cs_t.y * cs_p.x, cs_t.x, cs_t.y * cs_p.y};
        return Vertex3D{
            .position = {n[0] * radius, n[1] * radius, n[2] * radius},
            .normal = n,
            .tangent = {-cs_p.y, 0.0F, cs_p.x, 1.0F},
            .uv = {static_cast<float>(segment) / static_cast<float>(segments),
                   static_cast<float>(ring) / static_cast<float>(rings)},
        };
    };
    std::vector<Vertex3D> out;
    for (int ring = 0; ring < rings; ++ring) {
        for (int seg = 0; seg < segments; ++seg) {
            const Vertex3D a = corner(ring, seg);
            const Vertex3D b = corner(ring, seg + 1);
            const Vertex3D c = corner(ring + 1, seg + 1);
            const Vertex3D d = corner(ring + 1, seg);
            out.insert(out.end(), {a, b, c, a, c, d});
        }
    }
    return out;
}

std::vector<Vertex3D> make_quad(float half_w, float half_h) {
    const Vertex3D tl{.position = {-half_w, half_h, 0.0F},
                      .normal = {0.0F, 0.0F, 1.0F},
                      .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                      .uv = {0.0F, 0.0F}};
    const Vertex3D tr{.position = {half_w, half_h, 0.0F},
                      .normal = {0.0F, 0.0F, 1.0F},
                      .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                      .uv = {1.0F, 0.0F}};
    const Vertex3D br{.position = {half_w, -half_h, 0.0F},
                      .normal = {0.0F, 0.0F, 1.0F},
                      .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                      .uv = {1.0F, 1.0F}};
    const Vertex3D bl{.position = {-half_w, -half_h, 0.0F},
                      .normal = {0.0F, 0.0F, 1.0F},
                      .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                      .uv = {0.0F, 1.0F}};
    return {tl, tr, br, tl, br, bl};
}

double analytic_burley_marginal(double x, double d) {
    const double xa = std::max(x, 1e-6);
    double s = 0.0;
    constexpr double kDt = 0.01;
    for (int i = 1; i < 1200; ++i) {
        const double t = static_cast<double>(i) * kDt;
        const double et = static_cast<double>(slash::exp(static_cast<float>(t)));
        const double emt = static_cast<double>(slash::exp(static_cast<float>(-t)));
        const double ct = 0.5 * (et + emt);
        const double v = static_cast<double>(slash::exp(static_cast<float>(-xa * ct / d))) +
                         static_cast<double>(slash::exp(static_cast<float>(-xa * ct / (3.0 * d))));
        if (v < 1e-12) {
            break;
        }
        s += v;
    }
    const double v0 = static_cast<double>(slash::exp(static_cast<float>(-xa / d))) +
                      static_cast<double>(slash::exp(static_cast<float>(-xa / (3.0 * d))));
    s += 0.5 * v0;
    return (2.0 * kDt * s) / (8.0 * std::numbers::pi * d);
}

double analytic_burley_edge(double x0, double d) {
    constexpr int kN = 1000;
    const double a = x0;
    const double b = 25.0 * d;
    const double dx = (b - a) / static_cast<double>(kN);
    double s = 0.5 * (analytic_burley_marginal(a, d) + analytic_burley_marginal(b, d));
    for (int i = 1; i < kN; ++i) {
        s += analytic_burley_marginal(a + (static_cast<double>(i) * dx), d);
    }
    return s * dx;
}

double srgb_luma(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    return (0.2126 * static_cast<double>(r)) + (0.7152 * static_cast<double>(g)) +
           (0.0722 * static_cast<double>(b));
}

}

TEST_CASE("Surface3D look validation catches typos and forbids non-standard look on terrain") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);

    auto bad_typo = json::parse(R"({
        "format": 1,
        "entities": {
            "head": {"components": {"Surface3D": {"look": "skn"}}}
        }
    })");
    REQUIRE(bad_typo.ok());
    const auto typo_errors = world::validate_scene(components, bad_typo.value());
    REQUIRE_FALSE(typo_errors.empty());
    CHECK(typo_errors.front().message.find("did you mean \"skin\"") != std::string::npos);

    auto bad_terrain = json::parse(R"({
        "format": 1,
        "entities": {
            "ground": {
                "components": {
                    "Terrain3D": {},
                    "Surface3D": {"look": "skin"}
                }
            }
        }
    })");
    REQUIRE(bad_terrain.ok());
    const auto terrain_errors = world::validate_scene(components, bad_terrain.value());
    REQUIRE_FALSE(terrain_errors.empty());
    CHECK(terrain_errors.front().path == "/entities/ground/components/Surface3D/look");
}

TEST_CASE("GPUs draw two-lobe skin as the software device does") {
    constexpr std::uint32_t kSize = 64;
    const auto verts = make_sphere(0.6F);

    std::vector<std::uint8_t> cavity_px(16U * 16U * 4U, 255U);
    for (std::uint32_t y = 0; y < 16U; ++y) {
        for (std::uint32_t x = 0; x < 8U; ++x) {
            const std::size_t at = ((static_cast<std::size_t>(y) * 16U) + x) * 4U;
            cavity_px[at + 0U] = 0U;
            cavity_px[at + 1U] = 0U;
            cavity_px[at + 2U] = 0U;
        }
    }
    std::vector<std::uint8_t> detail_px(16U * 16U * 4U, 255U);
    for (std::uint32_t y = 0; y < 16U; ++y) {
        for (std::uint32_t x = 0; x < 16U; ++x) {
            const std::size_t at = ((static_cast<std::size_t>(y) * 16U) + x) * 4U;
            const bool hi = ((x / 4U) + (y / 4U)) % 2U == 0U;
            detail_px[at + 0U] = hi ? 210U : 45U;
            detail_px[at + 1U] = hi ? 185U : 70U;
            detail_px[at + 2U] = 240U;
        }
    }

    const auto draw = [&](RenderDevice& device, bool with_cavity, bool with_detail,
                          float cam_z) -> Image {
        auto target =
            device.create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = device.create_mesh(verts, {});
        REQUIRE(mesh.ok());
        std::vector<TextureId> temps;
        Material3D mat;
        mat.look = render::SurfaceLook::Skin;
        mat.albedo = {0.72F, 0.52F, 0.44F, 1.0F};
        mat.roughness = 0.25F;
        mat.skin.roughness_2 = 0.62F;
        mat.skin.lobe_mix = 0.5F;
        mat.skin.cavity_strength = 0.9F;
        mat.skin.detail_normal_scale = 0.8F;
        mat.skin.detail_uv_scale = 8.0F;
        mat.skin.detail_fade_m = 0.5F;
        if (with_cavity) {
            auto ct = device.create_texture({.width = 16, .height = 16, .srgb = false}, cavity_px);
            REQUIRE(ct.ok());
            temps.push_back(ct.value());
            mat.skin.cavity_texture = {.texture = ct.value(), .repeat = true};
        }
        if (with_detail) {
            auto dt = device.create_texture({.width = 16, .height = 16, .srgb = false}, detail_px);
            REQUIRE(dt.ok());
            temps.push_back(dt.value());
            mat.skin.detail_normal_texture = {.texture = dt.value(), .repeat = true};
        }
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, cam_z}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(45.0F, 1.0F, 0.05F, 20.0F);
        scene.ambient = {0.15F, 0.14F, 0.14F};
        scene.ambient_energy = 0.5F;
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 0.96F, 0.92F},
                         .energy = 2.0F,
                         .direction = {-0.3F, -0.4F, -0.86F}}};
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device.draw_mesh(mesh.value(), kIdentity, mat).ok());
        REQUIRE(device.end_frame().ok());
        auto img = device.read_texture(target.value());
        REQUIRE(img.ok());
        device.destroy_mesh(mesh.value());
        for (const TextureId t : temps) {
            device.destroy_texture(t);
        }
        device.destroy_texture(target.value());
        return std::move(img).value();
    };

    const auto sw = render::create_software_device();
    const Image sw_img = draw(*sw, true, true, 1.6F);
    for (auto& hw : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(hw->backend()));
        const Image hw_img = draw(*hw, true, true, 1.6F);
        const auto [count, worst] = differing(sw_img, hw_img, 2);
        CAPTURE(worst);
        CHECK(count <= 20);
    }

    {
        auto target = sw->create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = sw->create_mesh(verts, {});
        REQUIRE(mesh.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(45.0F, 1.0F, 0.05F, 20.0F);
        scene.ambient = {0.15F, 0.14F, 0.14F};
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .energy = 2.0F,
                         .direction = {-0.3F, -0.4F, -0.86F}}};

        Material3D skin_mat;
        skin_mat.look = render::SurfaceLook::Skin;
        skin_mat.albedo = {0.65F, 0.48F, 0.40F, 1.0F};
        skin_mat.roughness = 0.35F;
        skin_mat.skin.roughness_2 = 0.35F;
        skin_mat.skin.lobe_mix = 1.0F;

        Material3D std_mat;
        std_mat.albedo = skin_mat.albedo;
        std_mat.roughness = 0.35F;
        std_mat.specular = std::sqrt(0.028F / 0.16F);

        REQUIRE(sw->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(sw->draw_mesh(mesh.value(), kIdentity, skin_mat).ok());
        REQUIRE(sw->end_frame().ok());
        const Image img_skin = sw->read_texture(target.value()).value();

        REQUIRE(sw->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(sw->draw_mesh(mesh.value(), kIdentity, std_mat).ok());
        REQUIRE(sw->end_frame().ok());
        const Image img_std = sw->read_texture(target.value()).value();

        const auto [count, worst] = differing(img_skin, img_std, 1);
        CAPTURE(worst);
        CHECK(count == 0);
        sw->destroy_mesh(mesh.value());
        sw->destroy_texture(target.value());
    }

    {
        auto target = sw->create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = sw->create_mesh(make_quad(0.5F, 0.5F), {});
        REQUIRE(mesh.ok());
        auto ct = sw->create_texture({.width = 16, .height = 16, .srgb = false}, cavity_px);
        REQUIRE(ct.ok());
        Material3D mat;
        mat.look = render::SurfaceLook::Skin;
        mat.albedo = {0.02F, 0.02F, 0.02F, 1.0F};
        mat.roughness = 0.18F;
        mat.skin.roughness_2 = 0.22F;
        mat.skin.lobe_mix = 0.5F;
        mat.skin.cavity_strength = 1.0F;
        mat.skin.cavity_texture = {.texture = ct.value(), .repeat = false};
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 1.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(45.0F, 1.0F, 0.05F, 20.0F);
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .energy = 3.0F,
                         .direction = {0.0F, 0.0F, -1.0F}}};
        REQUIRE(sw->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(sw->draw_mesh(mesh.value(), kIdentity, mat).ok());
        REQUIRE(sw->end_frame().ok());
        const Image img = sw->read_texture(target.value()).value();
        double peak_left = 0.0;
        double peak_right = 0.0;
        for (std::uint32_t y = 16; y < 48; ++y) {
            for (std::uint32_t x = 14; x < 26; ++x) {
                const auto p = pixel(img, x, y);
                peak_left = std::max(peak_left, srgb_luma(static_cast<std::uint8_t>(p[0]),
                                                          static_cast<std::uint8_t>(p[1]),
                                                          static_cast<std::uint8_t>(p[2])));
            }
            for (std::uint32_t x = 38; x < 50; ++x) {
                const auto p = pixel(img, x, y);
                peak_right = std::max(peak_right, srgb_luma(static_cast<std::uint8_t>(p[0]),
                                                            static_cast<std::uint8_t>(p[1]),
                                                            static_cast<std::uint8_t>(p[2])));
            }
        }
        CHECK(peak_right > 40.0);
        CHECK(peak_left < peak_right * 0.3);
        sw->destroy_mesh(mesh.value());
        sw->destroy_texture(ct.value());
        sw->destroy_texture(target.value());
    }

    {
        auto target = sw->create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = sw->create_mesh(make_quad(0.5F, 0.5F), {});
        REQUIRE(mesh.ok());
        auto dt = sw->create_texture({.width = 16, .height = 16, .srgb = false}, detail_px);
        REQUIRE(dt.ok());
        const auto draw_quad_at = [&](float dist, bool with_detail) {
            Material3D mat;
            mat.look = render::SurfaceLook::Skin;
            mat.albedo = {0.72F, 0.52F, 0.44F, 1.0F};
            mat.roughness = 0.25F;
            mat.skin.roughness_2 = 0.55F;
            mat.skin.lobe_mix = 0.5F;
            mat.skin.detail_normal_scale = 0.8F;
            mat.skin.detail_uv_scale = 8.0F;
            mat.skin.detail_fade_m = 0.5F;
            if (with_detail) {
                mat.skin.detail_normal_texture = {.texture = dt.value(), .repeat = true};
            }
            render::Scene3D scene;
            scene.method = render::RenderMethod::ForwardPlus;
            scene.camera =
                render::look_at({0.0F, 0.0F, dist}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
            scene.projection = render::perspective(45.0F, 1.0F, 0.05F, 20.0F);
            scene.lights = {{.type = render::LightType::Directional,
                             .color = {1.0F, 1.0F, 1.0F},
                             .energy = 2.0F,
                             .direction = {-0.5F, -0.3F, -0.8F}}};
            REQUIRE(sw->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(sw->draw_mesh(mesh.value(), kIdentity, mat).ok());
            REQUIRE(sw->end_frame().ok());
            return sw->read_texture(target.value()).value();
        };
        const Image near_plain = draw_quad_at(0.3F, false);
        const Image near_detail = draw_quad_at(0.3F, true);
        CHECK(differing(near_plain, near_detail, 2).first > 50);

        const Image far_plain = draw_quad_at(1.2F, false);
        const Image far_detail = draw_quad_at(1.2F, true);
        CHECK(differing(far_plain, far_detail, 0).first == 0);

        sw->destroy_mesh(mesh.value());
        sw->destroy_texture(dt.value());
        sw->destroy_texture(target.value());
    }

    {
        const Image a = draw(*sw, true, true, 1.6F);
        const Image b = draw(*sw, true, true, 1.6F);
        CHECK(a.pixels == b.pixels);
    }
}

TEST_CASE("GPUs scatter Burley skin as the software device does and match analytic edge profile") {
    CHECK(detail::burley_profile(1.0, 1.0) > 0.0);
    CHECK(detail::burley_cdf(0.0, 1.0) == 0.0);
    CHECK(detail::burley_cdf(40.0, 1.0) > 0.99999);
    const auto radii = detail::burley_radii(16);
    for (std::size_t i = 1; i < 16U; ++i) {
        CHECK(radii[i] > radii[i - 1U]);
    }

    constexpr std::uint32_t kSize = 64;
    const auto verts = make_sphere(0.6F);
    const auto draw_sss = [&](RenderDevice& device) -> Image {
        auto target =
            device.create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = device.create_mesh(verts, {});
        REQUIRE(mesh.ok());
        Material3D mat;
        mat.look = render::SurfaceLook::Skin;
        mat.albedo = {0.78F, 0.56F, 0.46F, 1.0F};
        mat.roughness = 0.42F;
        mat.skin.roughness_2 = 0.62F;
        mat.skin.lobe_mix = 0.85F;
        mat.skin.scatter_distance_mm = 3.6F;
        mat.subsurface = 1.0F;
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.subsurface.quality = render::SubsurfaceQuality::High;
        scene.camera = render::look_at({0.0F, 0.0F, 1.6F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(45.0F, 1.0F, 0.05F, 20.0F);
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 0.96F, 0.92F},
                         .energy = 2.0F,
                         .direction = {-0.8F, 0.0F, -0.6F}}};
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device.draw_mesh(mesh.value(), kIdentity, mat).ok());
        REQUIRE(device.end_frame().ok());
        auto img = device.read_texture(target.value());
        REQUIRE(img.ok());
        device.destroy_mesh(mesh.value());
        device.destroy_texture(target.value());
        return std::move(img).value();
    };

    const auto sw = render::create_software_device();
    const Image sw_sss = draw_sss(*sw);
    for (const auto& hw : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(hw->backend()));
        if (hw->backend() == render::Backend::OpenGl ||
            hw->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        const Image hw_sss = draw_sss(*hw);
        const auto [count, worst] = differing(sw_sss, hw_sss, 2);
        CAPTURE(worst);
        CHECK(count <= 20);
    }

    {
        constexpr std::uint32_t kW = 256;
        constexpr std::uint32_t kH = 32;
        constexpr float kSpanM = 0.064F;
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.subsurface.quality = render::SubsurfaceQuality::High;
        scene.projection = render::orthogonal(kSpanM * (static_cast<float>(kH) / kW),
                                              static_cast<float>(kW) / kH, 0.1F, 10.0F);
        const auto run_half_plane = [&](float d_mm) {
            std::vector<float> diffuse(static_cast<std::size_t>(kW) * kH * 4U, 0.0F);
            std::vector<float> depth(static_cast<std::size_t>(kW) * kH, 0.5F);
            for (std::uint32_t y = 0; y < kH; ++y) {
                for (std::uint32_t x = 0; x < kW; ++x) {
                    const std::size_t off = ((static_cast<std::size_t>(y) * kW) + x) * 4U;
                    const float lit = x < (kW / 2U) ? 1.0F : 0.0F;
                    diffuse[off + 0U] = lit;
                    diffuse[off + 1U] = lit;
                    diffuse[off + 2U] = lit;
                    diffuse[off + 3U] = -(2.0F + d_mm);
                }
            }
            const auto delta = detail::run_subsurface(scene, kW, kH, diffuse, depth);
            std::vector<double> lum(kW, 0.0);
            const std::uint32_t mid_y = kH / 2U;
            for (std::uint32_t x = 0; x < kW; ++x) {
                const std::size_t off = ((static_cast<std::size_t>(mid_y) * kW) + x) * 4U;
                const double r = diffuse[off + 0U] + delta[off + 0U];
                const double g = diffuse[off + 1U] + delta[off + 1U];
                const double b = diffuse[off + 2U] + delta[off + 2U];
                lum[x] = (0.2126 * r) + (0.7152 * g) + (0.0722 * b);
            }
            return lum;
        };

        const auto full = run_half_plane(3.6F);
        const auto half = run_half_plane(1.8F);
        const double px_per_mm = static_cast<double>(kW) / (static_cast<double>(kSpanM) * 1000.0);
        for (const double dist_mm : {1.0, 2.0, 4.0}) {
            const double exact_r = analytic_burley_edge(dist_mm, 3.6 * 1.0);
            const double exact_g = analytic_burley_edge(dist_mm, 3.6 * 0.389);
            const double exact_b = analytic_burley_edge(dist_mm, 3.6 * 0.194);
            const double exact_lum = (0.2126 * exact_r) + (0.7152 * exact_g) + (0.0722 * exact_b);
            const double px_pos = (static_cast<double>(kW) * 0.5) + (dist_mm * px_per_mm) - 0.5;
            const auto i0 = static_cast<std::size_t>(std::floor(px_pos));
            const double frac = px_pos - static_cast<double>(i0);
            const double measured = full[i0] + (frac * (full[i0 + 1U] - full[i0]));
            CAPTURE(dist_mm);
            CAPTURE(exact_lum);
            CAPTURE(measured);
            CHECK(std::abs(measured - exact_lum) / exact_lum < 0.10);
        }

        const auto falloff_mm = [&](const std::vector<double>& lum) {
            const double edge_val = lum[kW / 2U];
            const double target_val = 0.5 * edge_val;
            for (std::uint32_t x = kW / 2U; x + 1U < kW; ++x) {
                if (lum[x] >= target_val && lum[x + 1U] <= target_val) {
                    const double t = (lum[x] - target_val) / std::max(1e-9, lum[x] - lum[x + 1U]);
                    return ((static_cast<double>(x - (kW / 2U)) + t + 0.5) / px_per_mm);
                }
            }
            return 0.0;
        };
        const double d_full = falloff_mm(full);
        const double d_half = falloff_mm(half);
        CAPTURE(d_full);
        CAPTURE(d_half);
        CHECK(d_full > 0.0);
        CHECK(std::abs((d_half / d_full) - 0.5) < 0.10);
    }
}

TEST_CASE("CPU path tracer shades skin with Burley BSSRDF and matches real-time skin") {
    const auto srgb_to_lin = [](std::uint8_t v) -> double {
        const float s = static_cast<float>(v) / 255.0F;
        return static_cast<double>(
            s <= 0.04045F ? (s / 12.92F) : slash::exp(2.4F * slash::ln((s + 0.055F) / 1.055F)));
    };

    const auto make_rect = [](float x0, float x1, float y0, float y1, float z) {
        const Vertex3D tl{.position = {x0, y1, z},
                          .normal = {0.0F, 0.0F, 1.0F},
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {0.0F, 0.0F}};
        const Vertex3D tr{.position = {x1, y1, z},
                          .normal = {0.0F, 0.0F, 1.0F},
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {1.0F, 0.0F}};
        const Vertex3D br{.position = {x1, y0, z},
                          .normal = {0.0F, 0.0F, 1.0F},
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {1.0F, 1.0F}};
        const Vertex3D bl{.position = {x0, y0, z},
                          .normal = {0.0F, 0.0F, 1.0F},
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {0.0F, 1.0F}};
        return std::vector<Vertex3D>{tl, tr, br, tl, br, bl};
    };

    {
        slash::jobs::Pool pool(4);
        const auto sw = render::create_software_device(&pool);
        constexpr std::uint32_t kW = 128;
        constexpr std::uint32_t kH = 48;
        constexpr float kSpanX = 0.064F;
        const float span_y = kSpanX * (static_cast<float>(kH) / static_cast<float>(kW));
        auto target = sw->create_texture({.width = kW, .height = kH, .render_target = true});
        REQUIRE(target.ok());
        auto plane = sw->create_mesh(make_rect(-0.1F, 0.1F, -0.1F, 0.1F, 0.0F), {});
        REQUIRE(plane.ok());
        auto blocker = sw->create_mesh(make_rect(0.0F, 0.2F, -0.2F, 0.2F, 0.05F), {});
        REQUIRE(blocker.ok());

        Material3D skin_mat;
        skin_mat.look = render::SurfaceLook::Skin;
        skin_mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
        skin_mat.roughness = 0.45F;
        skin_mat.skin.roughness_2 = 0.65F;
        skin_mat.skin.lobe_mix = 0.85F;
        skin_mat.skin.scatter_distance_mm = 3.6F;
        skin_mat.skin.cavity_strength = 0.0F;
        skin_mat.subsurface = 1.0F;

        Material3D blocker_mat;
        blocker_mat.albedo = {0.0F, 0.0F, 0.0F, 1.0F};

        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 0.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::orthogonal(span_y, static_cast<float>(kW) / kH, 0.05F, 5.0F);
        scene.ambient = {0.0F, 0.0F, 0.0F};
        scene.ambient_energy = 0.0F;
        scene.post.tonemapper = render::Tonemapper::Linear;
        scene.post.exposure = 1.0F;
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .energy = 0.8F,
                         .specular = 0.0F,
                         .direction = {0.0F, 0.0F, -1.0F},
                         .shadow = true}};
        scene.path_trace = render::PathTrace3D{.samples = 256, .bounces = 0};

        REQUIRE(sw->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(sw->draw_mesh(plane.value(), kIdentity, skin_mat).ok());
        REQUIRE(sw->draw_mesh(blocker.value(), kIdentity, blocker_mat, 1,
                              render::ShadowCasting::ShadowsOnly)
                    .ok());
        REQUIRE(sw->end_frame().ok());
        const Image img = sw->read_texture(target.value()).value();

        std::vector<double> col_lum(kW, 0.0);
        for (std::uint32_t x = 0; x < kW; ++x) {
            double sum = 0.0;
            for (std::uint32_t y = 4; y < kH - 4U; ++y) {
                const std::size_t off = ((static_cast<std::size_t>(y) * kW) + x) * 4U;
                const double r = srgb_to_lin(img.pixels[off + 0U]);
                const double g = srgb_to_lin(img.pixels[off + 1U]);
                const double b = srgb_to_lin(img.pixels[off + 2U]);
                sum += (0.2126 * r) + (0.7152 * g) + (0.0722 * b);
            }
            col_lum[x] = sum / static_cast<double>(kH - 8U);
        }
        double lit_ref = 0.0;
        for (std::uint32_t x = 8; x < 24; ++x) {
            lit_ref += col_lum[x];
        }
        lit_ref /= 16.0;
        REQUIRE(lit_ref > 0.3);

        const double px_per_mm = static_cast<double>(kW) / (static_cast<double>(kSpanX) * 1000.0);
        for (const double dist_mm : {1.0, 2.0, 4.0}) {
            const double exact_r = analytic_burley_edge(dist_mm, 3.6 * 1.0);
            const double exact_g = analytic_burley_edge(dist_mm, 3.6 * 0.389);
            const double exact_b = analytic_burley_edge(dist_mm, 3.6 * 0.194);
            const double exact_lum = (0.2126 * exact_r) + (0.7152 * exact_g) + (0.0722 * exact_b);
            const double px_pos = (static_cast<double>(kW) * 0.5) + (dist_mm * px_per_mm) - 0.5;
            const auto i0 = static_cast<std::size_t>(std::floor(px_pos));
            const double frac = px_pos - static_cast<double>(i0);
            const double measured =
                (col_lum[i0] + (frac * (col_lum[i0 + 1U] - col_lum[i0]))) / lit_ref;
            CAPTURE(dist_mm);
            CAPTURE(exact_lum);
            CAPTURE(measured);
            CHECK(std::abs(measured - exact_lum) / exact_lum < 0.10);
        }

        sw->destroy_mesh(plane.value());
        sw->destroy_mesh(blocker.value());
        sw->destroy_texture(target.value());
    }

    {
        slash::jobs::Pool pool(4);
        const auto sw = render::create_software_device(&pool);
        constexpr std::uint32_t kSize = 64;
        auto target_rt =
            sw->create_texture({.width = kSize, .height = kSize, .render_target = true});
        auto target_pt =
            sw->create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target_rt.ok());
        REQUIRE(target_pt.ok());
        auto slab = sw->create_mesh(make_rect(-0.08F, 0.08F, -0.08F, 0.08F, 0.0F), {});
        REQUIRE(slab.ok());

        Material3D mat;
        mat.look = render::SurfaceLook::Skin;
        mat.albedo = {0.78F, 0.56F, 0.46F, 1.0F};
        mat.roughness = 0.42F;
        mat.skin.roughness_2 = 0.62F;
        mat.skin.lobe_mix = 0.85F;
        mat.skin.scatter_distance_mm = 3.6F;
        mat.subsurface = 1.0F;

        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.subsurface.quality = render::SubsurfaceQuality::High;
        scene.camera = render::look_at({0.0F, 0.0F, 0.30F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(35.0F, 1.0F, 0.02F, 5.0F);
        scene.ambient = {0.05F, 0.05F, 0.05F};
        scene.ambient_energy = 1.0F;
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 0.96F, 0.92F},
                         .energy = 2.0F,
                         .direction = {-0.4F, -0.2F, -0.9F}}};

        REQUIRE(sw->begin_frame({.target = target_rt.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(sw->draw_mesh(slab.value(), kIdentity, mat).ok());
        REQUIRE(sw->end_frame().ok());
        const Image rt_img = sw->read_texture(target_rt.value()).value();

        render::Scene3D pt_scene = scene;
        pt_scene.path_trace = render::PathTrace3D{.samples = 1024, .bounces = 1};
        REQUIRE(
            sw->begin_frame({.target = target_pt.value(), .clear = {}, .scene = pt_scene}).ok());
        REQUIRE(sw->draw_mesh(slab.value(), kIdentity, mat).ok());
        REQUIRE(sw->end_frame().ok());
        const Image pt_img = sw->read_texture(target_pt.value()).value();

        Image region_mask{.width = kSize,
                          .height = kSize,
                          .pixels = std::vector<std::uint8_t>(std::size_t{kSize} * kSize * 4U, 0)};
        for (std::uint32_t y = 8; y < kSize - 8U; ++y) {
            for (std::uint32_t x = 8; x < kSize - 8U; ++x) {
                const std::size_t off = ((static_cast<std::size_t>(y) * kSize) + x) * 4U;
                region_mask.pixels[off + 0U] = 255;
                region_mask.pixels[off + 3U] = 255;
            }
        }
        const std::array<std::pair<std::string, slash::Vec4>, 1> regions{
            {{"slab", {1.0F, 0.0F, 0.0F, 1.0F}}}};
        const auto diffs = render::perceptual_difference(
            rt_img, pt_img, region_mask, regions, render::pixels_per_degree(kSize, 36.0, 50.0));
        REQUIRE(diffs.size() == 1U);
        CAPTURE(diffs[0].mean);
        CAPTURE(diffs[0].p95);
        CHECK(diffs[0].mean < 0.08);

        sw->destroy_mesh(slab.value());
        sw->destroy_texture(target_rt.value());
        sw->destroy_texture(target_pt.value());
    }

    {
        const auto trace_skin = [](slash::jobs::Pool* pool, int frames, std::uint32_t spp) {
            const auto sw = render::create_software_device(pool);
            constexpr std::uint32_t kSize = 32;
            auto target =
                sw->create_texture({.width = kSize, .height = kSize, .render_target = true});
            REQUIRE(target.ok());
            auto sphere = sw->create_mesh(make_sphere(0.1F, 8, 12), {});
            REQUIRE(sphere.ok());
            Material3D mat;
            mat.look = render::SurfaceLook::Skin;
            mat.albedo = {0.78F, 0.56F, 0.46F, 1.0F};
            mat.roughness = 0.42F;
            mat.skin.roughness_2 = 0.62F;
            mat.skin.lobe_mix = 0.85F;
            mat.skin.scatter_distance_mm = 3.6F;
            mat.subsurface = 1.0F;
            render::Scene3D scene;
            scene.camera =
                render::look_at({0.0F, 0.0F, 0.35F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
            scene.projection = render::perspective(40.0F, 1.0F, 0.02F, 5.0F);
            scene.lights = {{.type = render::LightType::Directional,
                             .color = {1.0F, 0.96F, 0.92F},
                             .energy = 2.0F,
                             .direction = {-0.6F, -0.3F, -0.7F}}};
            scene.path_trace = render::PathTrace3D{.samples = spp, .bounces = 2};
            for (int f = 0; f < frames; ++f) {
                REQUIRE(
                    sw->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(sw->draw_mesh(sphere.value(), kIdentity, mat).ok());
                REQUIRE(sw->end_frame().ok());
            }
            const Image out = sw->read_texture(target.value()).value();
            sw->destroy_mesh(sphere.value());
            sw->destroy_texture(target.value());
            return out;
        };
        slash::jobs::Pool pool0(0);
        slash::jobs::Pool pool4(4);
        const Image single_0 = trace_skin(&pool0, 1, 64);
        const Image single_4 = trace_skin(&pool4, 1, 64);
        const Image accum_4 = trace_skin(&pool4, 2, 32);
        CHECK(single_0.pixels == single_4.pixels);
        CHECK(single_4.pixels == accum_4.pixels);
    }
}

TEST_CASE("GPUs path trace skin as the software device does") {
    const auto make_rect = [](float x0, float x1, float y0, float y1, float z) {
        const Vertex3D tl{.position = {x0, y1, z},
                          .normal = {0.0F, 0.0F, 1.0F},
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {0.0F, 0.0F}};
        const Vertex3D tr{.position = {x1, y1, z},
                          .normal = {0.0F, 0.0F, 1.0F},
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {1.0F, 0.0F}};
        const Vertex3D br{.position = {x1, y0, z},
                          .normal = {0.0F, 0.0F, 1.0F},
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {1.0F, 1.0F}};
        const Vertex3D bl{.position = {x0, y0, z},
                          .normal = {0.0F, 0.0F, 1.0F},
                          .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                          .uv = {0.0F, 1.0F}};
        return std::vector<Vertex3D>{tl, tr, br, tl, br, bl};
    };

    const auto trace_slab = [&](RenderDevice& device) {
        constexpr std::uint32_t kSize = 64;
        auto target =
            device.create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target.ok());
        auto slab = device.create_mesh(make_rect(-0.08F, 0.08F, -0.08F, 0.08F, 0.0F), {});
        REQUIRE(slab.ok());
        Material3D mat;
        mat.look = render::SurfaceLook::Skin;
        mat.albedo = {0.78F, 0.56F, 0.46F, 1.0F};
        mat.roughness = 0.42F;
        mat.skin.roughness_2 = 0.62F;
        mat.skin.lobe_mix = 0.85F;
        mat.skin.scatter_distance_mm = 3.6F;
        mat.subsurface = 1.0F;
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 0.30F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(35.0F, 1.0F, 0.02F, 5.0F);
        scene.ambient = {0.05F, 0.05F, 0.05F};
        scene.ambient_energy = 1.0F;
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 0.96F, 0.92F},
                         .energy = 2.0F,
                         .direction = {-0.4F, -0.2F, -0.9F}}};
        scene.path_trace = render::PathTrace3D{.samples = 256, .bounces = 1};
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device.draw_mesh(slab.value(), kIdentity, mat).ok());
        REQUIRE(device.end_frame().ok());
        const Image out = device.read_texture(target.value()).value();
        device.destroy_mesh(slab.value());
        device.destroy_texture(target.value());
        return out;
    };

    const auto trace_half_plane = [&](RenderDevice& device) {
        constexpr std::uint32_t kSize = 64;
        auto target =
            device.create_texture({.width = kSize, .height = kSize, .render_target = true});
        REQUIRE(target.ok());
        auto plane = device.create_mesh(make_rect(-0.1F, 0.1F, -0.1F, 0.1F, 0.0F), {});
        auto blocker = device.create_mesh(make_rect(0.0F, 0.2F, -0.2F, 0.2F, 0.05F), {});
        REQUIRE(plane.ok());
        REQUIRE(blocker.ok());
        Material3D mat;
        mat.look = render::SurfaceLook::Skin;
        mat.albedo = {0.82F, 0.62F, 0.52F, 1.0F};
        mat.roughness = 0.45F;
        mat.skin.roughness_2 = 0.65F;
        mat.skin.lobe_mix = 0.85F;
        mat.skin.scatter_distance_mm = 3.6F;
        mat.subsurface = 1.0F;
        Material3D blocker_mat;
        blocker_mat.albedo = {0.0F, 0.0F, 0.0F, 1.0F};
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 0.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::orthogonal(0.064F, 1.0F, 0.05F, 5.0F);
        scene.ambient = {0.0F, 0.0F, 0.0F};
        scene.ambient_energy = 0.0F;
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .energy = 1.2F,
                         .specular = 0.0F,
                         .direction = {0.0F, 0.0F, -1.0F},
                         .shadow = true}};
        scene.path_trace = render::PathTrace3D{.samples = 256, .bounces = 0};
        REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device.draw_mesh(plane.value(), kIdentity, mat).ok());
        REQUIRE(device
                    .draw_mesh(blocker.value(), kIdentity, blocker_mat, 1,
                               render::ShadowCasting::ShadowsOnly)
                    .ok());
        REQUIRE(device.end_frame().ok());
        const Image out = device.read_texture(target.value()).value();
        device.destroy_mesh(plane.value());
        device.destroy_mesh(blocker.value());
        device.destroy_texture(target.value());
        return out;
    };

    slash::jobs::Pool pool(4);
    const auto sw = render::create_software_device(&pool);
    const Image sw_slab = trace_slab(*sw);
    const Image sw_plane = trace_half_plane(*sw);
    for (const auto& hw : slash::test::hardware_devices()) {
        if (!hw->ray_tracing()) {
            continue;
        }
        CAPTURE(render::backend_name(hw->backend()));
        const Image hw_slab = trace_slab(*hw);
        const auto [slab_diff, slab_worst] = differing(sw_slab, hw_slab, 2);
        CAPTURE(slab_diff);
        CAPTURE(slab_worst);
        CHECK(slab_diff <= 20);

        const Image hw_plane = trace_half_plane(*hw);
        const auto [plane_diff, plane_worst] = differing(sw_plane, hw_plane, 2);
        CAPTURE(plane_diff);
        CAPTURE(plane_worst);
        CHECK(plane_diff <= 20);
    }
}
