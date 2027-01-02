#include "devices.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/perceptual.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/standard_head.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

namespace {

using slash::render::Image;
using slash::render::Material3D;
using slash::render::RenderDevice;
using slash::render::Vertex3D;

constexpr std::array<float, 16> kIdentity{
    1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F,
};

std::pair<std::size_t, int> differing(const Image& a, const Image& b, int tolerance) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    REQUIRE(a.pixels.size() == b.pixels.size());
    std::size_t count = 0;
    int worst = 0;
    for (std::size_t i = 0; i + 3U < a.pixels.size(); i += 4U) {
        int delta = 0;
        for (std::size_t c = 0; c < 3U; ++c) {
            delta = std::max(delta, std::abs(static_cast<int>(a.pixels[i + c]) -
                                             static_cast<int>(b.pixels[i + c])));
        }
        worst = std::max(worst, delta);
        if (delta > tolerance) {
            ++count;
        }
    }
    return {count, worst};
}

std::pair<std::vector<Vertex3D>, std::vector<std::uint32_t>> make_box(float hx, float hy,
                                                                      float hz) {
    std::vector<Vertex3D> verts;
    std::vector<std::uint32_t> idx;
    const auto add_face = [&](std::array<float, 3> n, std::array<float, 3> t,
                              std::array<std::array<float, 3>, 4> pts) {
        const auto base = static_cast<std::uint32_t>(verts.size());
        const std::array<std::array<float, 2>, 4> uvs{
            {{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}}};
        for (std::size_t i = 0; i < 4U; ++i) {
            verts.push_back(Vertex3D{.position = pts[i],
                                     .normal = n,
                                     .tangent = {t[0], t[1], t[2], 1.0F},
                                     .uv = uvs[i],
                                     .rgba = {255U, 255U, 255U, 255U}});
        }
        idx.insert(idx.end(), {base, base + 2U, base + 1U, base, base + 3U, base + 2U});
    };
    add_face({0.0F, 0.0F, 1.0F}, {1.0F, 0.0F, 0.0F},
             {{{-hx, -hy, hz}, {hx, -hy, hz}, {hx, hy, hz}, {-hx, hy, hz}}});
    add_face({0.0F, 0.0F, -1.0F}, {-1.0F, 0.0F, 0.0F},
             {{{hx, -hy, -hz}, {-hx, -hy, -hz}, {-hx, hy, -hz}, {hx, hy, -hz}}});
    add_face({1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F},
             {{{hx, -hy, hz}, {hx, -hy, -hz}, {hx, hy, -hz}, {hx, hy, hz}}});
    add_face({-1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F},
             {{{-hx, -hy, -hz}, {-hx, -hy, hz}, {-hx, hy, hz}, {-hx, hy, -hz}}});
    add_face({0.0F, 1.0F, 0.0F}, {1.0F, 0.0F, 0.0F},
             {{{-hx, hy, hz}, {hx, hy, hz}, {hx, hy, -hz}, {-hx, hy, -hz}}});
    add_face({0.0F, -1.0F, 0.0F}, {1.0F, 0.0F, 0.0F},
             {{{-hx, -hy, -hz}, {hx, -hy, -hz}, {hx, -hy, hz}, {-hx, -hy, hz}}});
    return {verts, idx};
}

double center_luminance(const Image& img) {
    double sum = 0.0;
    std::size_t n = 0;
    const std::uint32_t x0 = img.width / 3U;
    const std::uint32_t x1 = (img.width * 2U) / 3U;
    const std::uint32_t y0 = img.height / 3U;
    const std::uint32_t y1 = (img.height * 2U) / 3U;
    for (std::uint32_t y = y0; y < y1; ++y) {
        for (std::uint32_t x = x0; x < x1; ++x) {
            const std::size_t o = ((std::size_t{y} * img.width) + x) * 4U;
            const auto to_lin = [](std::uint8_t v) {
                const double s = static_cast<double>(v) / 255.0;
                return s <= 0.04045 ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
            };
            sum += (0.2126 * to_lin(img.pixels[o])) + (0.7152 * to_lin(img.pixels[o + 1U])) +
                   (0.0722 * to_lin(img.pixels[o + 2U]));
            ++n;
        }
    }
    return n > 0U ? sum / static_cast<double>(n) : 0.0;
}

}

TEST_CASE("GPUs draw enamel as the software device does and enamel matches path tracer") {
    const auto [verts, idx] = make_box(0.02F, 0.02F, 0.004F);
    const auto render_slab = [&](RenderDevice& device, bool path_traced,
                                 std::uint32_t size = 64) -> Image {
        auto target = device.create_texture({.width = size, .height = size, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = device.create_mesh(verts, idx);
        REQUIRE(mesh.ok());

        Material3D mat;
        mat.look = slash::render::SurfaceLook::Enamel;
        mat.albedo = {0.92F, 0.90F, 0.84F, 1.0F};
        mat.roughness = 0.22F;
        mat.skin.scatter_distance_mm = 0.6F;
        mat.subsurface = 1.0F;

        slash::render::Scene3D scene;
        scene.method = slash::render::RenderMethod::ForwardPlus;
        scene.subsurface.quality = slash::render::SubsurfaceQuality::High;
        scene.camera =
            slash::render::look_at({0.015F, 0.01F, 0.06F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = slash::render::perspective(42.0F, 1.0F, 0.005F, 2.0F);
        scene.ambient = {0.15F, 0.15F, 0.15F};
        scene.ambient_energy = 1.0F;
        scene.lights = {{.type = slash::render::LightType::Directional,
                         .color = {1.0F, 0.98F, 0.95F},
                         .energy = 2.0F,
                         .direction = {-0.4F, -0.5F, -0.75F}}};
        if (path_traced) {
            scene.path_trace = slash::render::PathTrace3D{.samples = 128, .bounces = 2};
        }

        REQUIRE(
            device
                .begin_frame(
                    {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        REQUIRE(device.draw_mesh(mesh.value(), kIdentity, mat).ok());
        REQUIRE(device.end_frame().ok());
        auto img = device.read_texture(target.value());
        REQUIRE(img.ok());
        device.destroy_mesh(mesh.value());
        device.destroy_texture(target.value());
        return std::move(img).value();
    };

    slash::jobs::Pool pool(4);
    const auto sw = slash::render::create_software_device(&pool);
    const Image sw_rt = render_slab(*sw, false, 64);
    for (auto& hw : slash::test::hardware_devices()) {
        if (hw->backend() == slash::render::Backend::OpenGl ||
            hw->backend() == slash::render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(slash::render::backend_name(hw->backend()));
        const Image hw_rt = render_slab(*hw, false, 64);
        const auto [count, worst] = differing(sw_rt, hw_rt, 2);
        CAPTURE(worst);
        CHECK(count <= 20U);
    }

    const Image sw_pt = render_slab(*sw, true, 64);
    Image region_mask{.width = 64U,
                      .height = 64U,
                      .pixels = std::vector<std::uint8_t>(std::size_t{64} * 64U * 4U, 0U)};
    for (std::size_t i = 0; i < std::size_t{64} * 64U; ++i) {
        const std::size_t o = i * 4U;
        if (sw_rt.pixels[o] + sw_rt.pixels[o + 1U] + sw_rt.pixels[o + 2U] > 12) {
            region_mask.pixels[o + 0U] = 255U;
            region_mask.pixels[o + 3U] = 255U;
        }
    }
    const std::array<std::pair<std::string, slash::Vec4>, 1> regions{
        {{"slab", {1.0F, 0.0F, 0.0F, 1.0F}}}};
    const auto diffs = slash::render::perceptual_difference(
        sw_rt, sw_pt, region_mask, regions, slash::render::pixels_per_degree(64U, 42.0, 50.0));
    REQUIRE(diffs.size() == 1U);
    CAPTURE(diffs[0].mean);
    CHECK(diffs[0].mean < 0.08);
}

TEST_CASE(
    "Backlit enamel tooth transmits at least 1.5x skin-look tooth and jawOpen darkens inward") {
    const auto [verts, idx] = make_box(0.015F, 0.015F, 0.003F);
    slash::jobs::Pool pool(4);
    const auto sw = slash::render::create_software_device(&pool);

    const auto render_backlit = [&](slash::render::SurfaceLook look_kind, bool skin_mode) -> Image {
        auto target = sw->create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(target.ok());
        auto mesh = sw->create_mesh(verts, idx);
        REQUIRE(mesh.ok());

        Material3D mat;
        mat.look = look_kind;
        mat.albedo = {0.92F, 0.90F, 0.84F, 1.0F};
        mat.roughness = 0.22F;
        mat.subsurface = 1.0F;
        mat.subsurface_skin = skin_mode;
        mat.transmittance = true;
        mat.transmittance_color = {0.96F, 0.94F, 0.88F, 1.0F};
        mat.transmittance_depth = 0.04F;
        mat.transmittance_boost = 0.5F;

        slash::render::Scene3D scene;
        scene.method = slash::render::RenderMethod::ForwardPlus;
        scene.camera =
            slash::render::look_at({0.0F, 0.0F, 0.05F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = slash::render::perspective(42.0F, 1.0F, 0.005F, 2.0F);
        scene.ambient = {0.0F, 0.0F, 0.0F};
        scene.ambient_energy = 0.0F;
        scene.lights = {{.type = slash::render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .energy = 3.0F,
                         .direction = {0.0F, 0.0F, 1.0F},
                         .shadow = true}};
        REQUIRE(sw->begin_frame(
                      {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                    .ok());
        REQUIRE(sw->draw_mesh(mesh.value(), kIdentity, mat).ok());
        REQUIRE(sw->end_frame().ok());
        auto img = sw->read_texture(target.value());
        REQUIRE(img.ok());
        sw->destroy_mesh(mesh.value());
        sw->destroy_texture(target.value());
        return std::move(img).value();
    };

    const Image enamel_img = render_backlit(slash::render::SurfaceLook::Enamel, false);
    const Image skin_img = render_backlit(slash::render::SurfaceLook::Skin, true);
    const double lum_enamel = center_luminance(enamel_img);
    const double lum_skin = center_luminance(skin_img);
    CAPTURE(lum_enamel);
    CAPTURE(lum_skin);
    REQUIRE(lum_skin > 0.0);
    CHECK(lum_enamel >= 1.5 * lum_skin);

    const auto base = slash::scene3d::face_base(true);
    REQUIRE(base.ok());
    const slash::world::CharacterFace face{};
    const auto built = slash::scene3d::build_standard_head(*base.value(), face, {});
    REQUIRE(built.ok());
    const auto& head_mesh = built.value().model.meshes[0];
    REQUIRE(head_mesh.surfaces.size() == 13U);

    const auto& mouth_surf = head_mesh.surfaces[7];
    REQUIRE(!mouth_surf.vertices.empty());
    float min_y = 1e9F;
    float max_y = -1e9F;
    float min_z = 1e9F;
    float max_z = -1e9F;
    for (const Vertex3D& v : mouth_surf.vertices) {
        min_y = std::min(min_y, v.position[1]);
        max_y = std::max(max_y, v.position[1]);
        min_z = std::min(min_z, v.position[2]);
        max_z = std::max(max_z, v.position[2]);
    }
    const float mid_y = 0.5F * (min_y + max_y);
    const float mid_z = 0.5F * (min_z + max_z);

    auto target = sw->create_texture({.width = 96, .height = 96, .render_target = true});
    REQUIRE(target.ok());
    auto mouth_mesh = sw->create_mesh(mouth_surf.vertices, mouth_surf.indices);
    REQUIRE(mouth_mesh.ok());

    Material3D mouth_mat;
    mouth_mat.albedo = {0.45F, 0.16F, 0.16F, 1.0F};
    mouth_mat.roughness = 0.45F;
    mouth_mat.vertex_color_use_as_albedo = true;
    mouth_mat.cull = slash::render::CullMode::Disabled;

    slash::render::Scene3D scene;
    scene.method = slash::render::RenderMethod::ForwardPlus;
    scene.camera = slash::render::look_at({0.0F, mid_y, max_z + 0.045F}, {0.0F, mid_y, mid_z},
                                          {0.0F, 1.0F, 0.0F});
    scene.projection = slash::render::perspective(40.0F, 1.0F, 0.002F, 2.0F);
    scene.ambient = {0.6F, 0.6F, 0.6F};
    scene.ambient_energy = 1.0F;
    scene.lights = {{.type = slash::render::LightType::Directional,
                     .color = {1.0F, 1.0F, 1.0F},
                     .energy = 1.5F,
                     .direction = {0.0F, 0.0F, -1.0F}}};
    REQUIRE(sw->begin_frame(
                  {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
    REQUIRE(sw->draw_mesh(mouth_mesh.value(), kIdentity, mouth_mat).ok());
    REQUIRE(sw->end_frame().ok());
    auto mouth_img = sw->read_texture(target.value());
    REQUIRE(mouth_img.ok());
    sw->destroy_mesh(mouth_mesh.value());
    sw->destroy_texture(target.value());

    std::array<double, 3> band_sum{0.0, 0.0, 0.0};
    std::array<std::size_t, 3> band_cnt{0U, 0U, 0U};
    for (std::uint32_t y = 0; y < 96U; ++y) {
        for (std::uint32_t x = 0; x < 96U; ++x) {
            const std::size_t o = ((std::size_t{y} * 96U) + x) * 4U;
            if (mouth_img.value().pixels[o] + mouth_img.value().pixels[o + 1U] +
                    mouth_img.value().pixels[o + 2U] <
                6) {
                continue;
            }
            const float dx = static_cast<float>(x) - 48.0F;
            const float dy = static_cast<float>(y) - 48.0F;
            const float r = std::sqrt((dx * dx) + (dy * dy));
            const double lum = (0.2126 * static_cast<double>(mouth_img.value().pixels[o])) +
                               (0.7152 * static_cast<double>(mouth_img.value().pixels[o + 1U])) +
                               (0.0722 * static_cast<double>(mouth_img.value().pixels[o + 2U]));
            if (r >= 20.0F && r < 30.0F) {
                band_sum[0] += lum;
                ++band_cnt[0];
            } else if (r >= 10.0F && r < 20.0F) {
                band_sum[1] += lum;
                ++band_cnt[1];
            } else if (r < 10.0F) {
                band_sum[2] += lum;
                ++band_cnt[2];
            }
        }
    }
    REQUIRE(band_cnt[0] > 10U);
    REQUIRE(band_cnt[1] > 10U);
    REQUIRE(band_cnt[2] > 10U);
    const double outer = band_sum[0] / static_cast<double>(band_cnt[0]);
    const double mid = band_sum[1] / static_cast<double>(band_cnt[1]);
    const double inner = band_sum[2] / static_cast<double>(band_cnt[2]);
    CAPTURE(outer);
    CAPTURE(mid);
    CAPTURE(inner);
    CHECK(outer > mid);
    CHECK(mid > inner);
}
