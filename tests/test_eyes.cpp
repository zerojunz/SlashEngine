#include "../engine/render/src/mesh_shading.hpp"
#include "devices.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/perceptual.hpp"
#include "slash/scene3d/eye.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/face.hpp"
#include "slash/world/painted_skin.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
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

double srgb_to_lin_d(double s) {
    const double c = std::clamp(s, 0.0, 1.0);
    if (c <= 0.04045) {
        return c / 12.92;
    }
    return std::pow((c + 0.055) / 1.055, 2.4);
}

std::array<double, 3> linear_to_oklab(double r, double g, double b) {
    const double l = (0.4122214708 * r) + (0.5363325363 * g) + (0.0514459929 * b);
    const double m = (0.2119034982 * r) + (0.6806995451 * g) + (0.1073969566 * b);
    const double s = (0.0883024619 * r) + (0.2817188376 * g) + (0.6299787005 * b);
    const double l_ = std::cbrt(std::max(l, 0.0));
    const double m_ = std::cbrt(std::max(m, 0.0));
    const double s_ = std::cbrt(std::max(s, 0.0));
    return {(0.2104542553 * l_) + (0.7936177850 * m_) - (0.0040720468 * s_),
            (1.9779984951 * l_) - (2.4285922050 * m_) + (0.4505937099 * s_),
            (0.0259040371 * l_) + (0.7827717662 * m_) - (0.8086757660 * s_)};
}

Image make_eye_atlas_for_test(const slash::world::CharacterFace& face, int size = 256) {
    return slash::world::paint_eye(face, size, 17U, nullptr);
}

Material3D make_eye_shell_material(slash::render::TextureId atlas, float pupil = 0.35F) {
    Material3D mat;
    mat.look = slash::render::SurfaceLook::Eye;
    mat.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
    mat.albedo_texture = {.texture = atlas, .repeat = false};
    mat.metallic = 0.0F;
    mat.roughness = 0.02F;
    mat.eye.ior = 1.376F;
    mat.eye.iris_radius_mm = 6.0F;
    mat.eye.iris_depth_mm = 2.5F;
    mat.eye.pupil = pupil;
    mat.eye.limbus_mm = 0.5F;
    return mat;
}

Material3D make_iris_material(slash::render::TextureId atlas, float pupil = 0.35F) {
    Material3D mat = make_eye_shell_material(atlas, pupil);
    mat.eye.ior = 1.0F;
    mat.eye.iris_surface = true;
    mat.specular = 0.0F;
    mat.roughness = 0.95F;
    return mat;
}

Image render_eye_frame(RenderDevice& device, const slash::scene3d::EyeParts& eye,
                       const Image& atlas, float angle_deg, float pupil, bool path_traced,
                       std::uint32_t size = 96, std::uint32_t samples = 32) {
    auto target = device.create_texture({.width = size, .height = size, .render_target = true});
    REQUIRE(target.ok());
    auto tex = device.create_texture({.width = atlas.width, .height = atlas.height, .srgb = true},
                                     atlas.pixels);
    REQUIRE(tex.ok());
    auto shell_mesh = device.create_mesh(eye.shell, eye.shell_indices);
    REQUIRE(shell_mesh.ok());
    auto iris_mesh = device.create_mesh(eye.iris, eye.iris_indices);
    REQUIRE(iris_mesh.ok());

    const float rad = angle_deg * (std::numbers::pi_v<float> / 180.0F);
    const slash::Vec2f cs = slash::cos_sin(rad);
    const float dist = 0.045F;
    slash::render::Scene3D scene;
    scene.method = slash::render::RenderMethod::ForwardPlus;
    scene.camera = slash::render::look_at({dist * cs.y, 0.0F, dist * cs.x}, {0.0F, 0.0F, 0.008F},
                                          {0.0F, 1.0F, 0.0F});
    scene.projection = slash::render::perspective(34.0F, 1.0F, 0.002F, 2.0F);
    scene.ambient = {0.06F, 0.06F, 0.06F};
    scene.ambient_energy = 1.0F;
    scene.lights = {{.type = slash::render::LightType::Directional,
                     .color = {1.0F, 0.98F, 0.95F},
                     .energy = 2.4F,
                     .direction = {-0.35F, -0.45F, -0.82F},
                     .shadow = path_traced}};
    if (path_traced) {
        scene.path_trace = slash::render::PathTrace3D{.samples = samples, .bounces = 1};
    }

    const Material3D shell_mat = make_eye_shell_material(tex.value(), pupil);
    const Material3D iris_mat = make_iris_material(tex.value(), pupil);

    REQUIRE(device
                .begin_frame(
                    {.target = target.value(), .clear = {0.4F, 0.4F, 0.4F, 1.0F}, .scene = scene})
                .ok());
    REQUIRE(device.draw_mesh(shell_mesh.value(), kIdentity, shell_mat).ok());
    if (path_traced) {
        REQUIRE(device.draw_mesh(iris_mesh.value(), kIdentity, iris_mat).ok());
    }
    REQUIRE(device.end_frame().ok());
    auto img = device.read_texture(target.value());
    REQUIRE(img.ok());

    device.destroy_mesh(iris_mesh.value());
    device.destroy_mesh(shell_mesh.value());
    device.destroy_texture(tex.value());
    device.destroy_texture(target.value());
    return std::move(img).value();
}

}

TEST_CASE("Eye geometry is closed, matches cornea apex, encloses iris, and clears blink") {
    const slash::scene3d::EyeShape shape{};
    const slash::scene3d::EyeParts eye = slash::scene3d::build_eye(shape);
    const slash::scene3d::EyeParts again = slash::scene3d::build_eye(shape);
    REQUIRE(eye.shell.size() == again.shell.size());
    REQUIRE(eye.shell_indices == again.shell_indices);
    REQUIRE(eye.iris.size() == again.iris.size());
    REQUIRE(eye.iris_indices == again.iris_indices);
    CHECK(std::memcmp(eye.shell.data(), again.shell.data(), eye.shell.size() * sizeof(Vertex3D)) ==
          0);
    CHECK(std::memcmp(eye.iris.data(), again.iris.data(), eye.iris.size() * sizeof(Vertex3D)) == 0);

    std::map<std::pair<std::uint32_t, std::uint32_t>, int> edge_counts;
    for (std::size_t t = 0; t + 2U < eye.shell_indices.size(); t += 3U) {
        const std::array<std::uint32_t, 3> tri = {eye.shell_indices[t], eye.shell_indices[t + 1U],
                                                  eye.shell_indices[t + 2U]};
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t a = tri[static_cast<std::size_t>(e)];
            const std::uint32_t b = tri[static_cast<std::size_t>((e + 1) % 3)];
            ++edge_counts[{std::min(a, b), std::max(a, b)}];
        }
    }
    REQUIRE(!edge_counts.empty());
    for (const auto& [edge, count] : edge_counts) {
        CHECK(count == 2);
    }

    double max_z_mm = -1e9;
    for (const Vertex3D& v : eye.shell) {
        max_z_mm = std::max(max_z_mm, static_cast<double>(v.position[2]) * 1000.0);
    }
    const double expected_z_c =
        std::sqrt((12.0 * 12.0) - (6.0 * 6.0)) - std::sqrt((7.8 * 7.8) - (6.0 * 6.0));
    const double expected_apex = expected_z_c + 7.8;
    CHECK(std::abs(expected_z_c - 5.4083) < 0.002);
    CHECK(std::abs(max_z_mm - expected_apex) <= 0.01);

    for (const Vertex3D& iv : eye.iris) {
        const double x = static_cast<double>(iv.position[0]) * 1000.0;
        const double y = static_cast<double>(iv.position[1]) * 1000.0;
        const double z = static_cast<double>(iv.position[2]) * 1000.0;
        const double r_sclera = std::sqrt((x * x) + (y * y) + (z * z));
        const double r_cornea =
            std::sqrt((x * x) + (y * y) + ((z - expected_z_c) * (z - expected_z_c)));
        CHECK(r_sclera <= shape.radius_mm - 0.2);
        CHECK(r_cornea <= shape.cornea_radius_mm - 0.2);
    }

    const auto base = slash::scene3d::face_base(true);
    REQUIRE(base.ok());
    const auto& mesh = base.value()->rest.meshes[0];
    REQUIRE(mesh.surfaces.size() == 13U);
    REQUIRE(mesh.surfaces[1].vertices.size() > 10U);
    std::array<double, 3> eye_l_center{0.0, 0.0, 0.0};
    for (const Vertex3D& v : mesh.surfaces[1].vertices) {
        eye_l_center[0] += v.position[0];
        eye_l_center[1] += v.position[1];
        eye_l_center[2] += v.position[2];
    }
    const double inv_n = 1.0 / static_cast<double>(mesh.surfaces[1].vertices.size());
    for (double& c : eye_l_center) {
        c *= inv_n;
    }
    double max_shell_r = 0.0;
    for (const Vertex3D& v : mesh.surfaces[1].vertices) {
        const double dx = v.position[0] - eye_l_center[0];
        const double dy = v.position[1] - eye_l_center[1];
        const double dz = v.position[2] - eye_l_center[2];
        max_shell_r = std::max(max_shell_r, std::sqrt((dx * dx) + (dy * dy) + (dz * dz)));
    }
    const auto find_expr = [&](std::string_view name) -> const slash::scene3d::FaceMode* {
        for (const auto& e : base.value()->expressions) {
            if (e.name == name) {
                return &e;
            }
        }
        return nullptr;
    };
    const auto* blink_l = find_expr("eyeBlinkLeft");
    REQUIRE(blink_l != nullptr);
    const auto& skin = mesh.surfaces[0];
    std::vector<std::array<double, 3>> skin_blink(skin.vertices.size());
    for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
        skin_blink[i] = {skin.vertices[i].position[0], skin.vertices[i].position[1],
                         skin.vertices[i].position[2]};
    }
    for (std::size_t k = 0; k < blink_l->vertices.size(); ++k) {
        const std::uint32_t vi = blink_l->vertices[k];
        if (vi < skin_blink.size()) {
            skin_blink[vi][0] += static_cast<double>(blink_l->offsets[k].x);
            skin_blink[vi][1] += static_cast<double>(blink_l->offsets[k].y);
            skin_blink[vi][2] += static_cast<double>(blink_l->offsets[k].z);
        }
    }
    double min_lid_clear_mm = 1e9;
    std::size_t lid_verts = 0;
    for (std::size_t k = 0; k < blink_l->vertices.size(); ++k) {
        const std::uint32_t vi = blink_l->vertices[k];
        if (vi >= skin_blink.size()) {
            continue;
        }
        const double dx = skin_blink[vi][0] - eye_l_center[0];
        const double dy = skin_blink[vi][1] - eye_l_center[1];
        const double dz = skin_blink[vi][2] - eye_l_center[2];
        const double d = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
        min_lid_clear_mm = std::min(min_lid_clear_mm, (d - max_shell_r) * 1000.0);
        ++lid_verts;
    }
    REQUIRE(lid_verts > 0U);
    CAPTURE(min_lid_clear_mm);
    CHECK(min_lid_clear_mm >= 0.1);
}

TEST_CASE("GPUs draw eyes as the software device does, refract iris, and scale pupil") {
    slash::world::CharacterFace face;
    face.eyes = {0.26F, 0.46F, 0.68F, 1.0F};
    face.iris.limbal_ring = 0.7F;
    face.iris.veins = 0.25F;
    const Image atlas = make_eye_atlas_for_test(face, 256);
    const slash::scene3d::EyeParts eye = slash::scene3d::build_eye(slash::scene3d::EyeShape{});

    slash::jobs::Pool pool1(1);
    slash::jobs::Pool pool4(4);
    const auto sw1 = slash::render::create_software_device(&pool1);
    const auto sw4 = slash::render::create_software_device(&pool4);
    const Image frame1 = render_eye_frame(*sw1, eye, atlas, 30.0F, 0.35F, false, 96);
    const Image frame4 = render_eye_frame(*sw4, eye, atlas, 30.0F, 0.35F, false, 96);
    CHECK(frame1.pixels == frame4.pixels);

    for (auto& hw : slash::test::hardware_devices()) {
        if (hw->backend() == slash::render::Backend::OpenGl ||
            hw->backend() == slash::render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(slash::render::backend_name(hw->backend()));
        const Image hw_frame = render_eye_frame(*hw, eye, atlas, 30.0F, 0.35F, false, 96);
        const auto [count, worst] = differing(frame1, hw_frame, 2);
        CAPTURE(worst);
        CHECK(count <= 20U);
    }

    Material3D mat_def;
    mat_def.look = slash::render::SurfaceLook::Eye;
    mat_def.eye.ior = 1.376F;
    mat_def.eye.iris_radius_mm = 6.0F;
    mat_def.eye.iris_depth_mm = 2.5F;
    mat_def.eye.pupil = 0.35F;
    mat_def.eye.limbus_mm = 0.5F;
    const auto u_refract = slash::render::detail::mesh_surface_uniforms(mat_def, 1U);
    Material3D mat_plain = mat_def;
    mat_plain.eye.ior = 1.0001F;
    const auto u_plain = slash::render::detail::mesh_surface_uniforms(mat_plain, 1U);

    const float rad = 30.0F * (std::numbers::pi_v<float> / 180.0F);
    const slash::Vec2f cs = slash::cos_sin(rad);
    const slash::render::detail::Float3 world{0.0F, 0.0F, 0.013208F};
    const slash::render::detail::Float3 cam{0.05F * cs.y, 0.0F, world[2] + (0.05F * cs.x)};
    const slash::render::detail::Float3 nrm{0.0F, 0.0F, 1.0F};
    const slash::render::detail::Float3 tan{1.0F, 0.0F, 0.0F};
    const auto er_refr =
        slash::render::detail::eye_refract_uvs(u_refract, cam, world, nrm, tan, {0.5F, 0.5F});
    const auto er_unrefr =
        slash::render::detail::eye_refract_uvs(u_plain, cam, world, nrm, tan, {0.5F, 0.5F});
    const float shift_mm = er_refr.iris_xy_mm[0] - er_unrefr.iris_xy_mm[0];
    CAPTURE(shift_mm);
    CHECK(shift_mm >= 0.2F);
    CHECK(shift_mm <= 0.8F);

    const auto count_dark = [](const Image& img) {
        std::size_t n = 0;
        for (std::uint32_t y = 24; y + 24 < img.height; ++y) {
            for (std::uint32_t x = 24; x + 24 < img.width; ++x) {
                const std::size_t o = ((std::size_t{y} * img.width) + x) * 4U;
                const int r = img.pixels[o];
                const int g = img.pixels[o + 1U];
                const int b = img.pixels[o + 2U];
                const int lum = (r + g + b) / 3;
                if (lum < 66 && std::abs(r - b) < 12) {
                    ++n;
                }
            }
        }
        return n;
    };
    const Image p_small = render_eye_frame(*sw1, eye, atlas, 0.0F, 0.2F, false, 128);
    const Image p_large = render_eye_frame(*sw1, eye, atlas, 0.0F, 0.6F, false, 128);
    const std::size_t n_small = count_dark(p_small);
    const std::size_t n_large = count_dark(p_large);
    REQUIRE(n_small > 10U);
    const double ratio = static_cast<double>(n_large) / static_cast<double>(n_small);
    CAPTURE(n_small);
    CAPTURE(n_large);
    CAPTURE(ratio);
    CHECK(ratio >= 7.0);
    CHECK(ratio <= 11.0);
}

TEST_CASE("Eye cornea glass path traces consistently and matches real-time rendering") {
    slash::render::detail::Float3 out_dir{};
    REQUIRE(slash::render::detail::refract_dielectric({0.0F, 0.0F, -1.0F}, {0.0F, 0.0F, 1.0F},
                                                      1.376F, out_dir));
    CHECK(std::abs(out_dir[0]) < 1e-6F);
    CHECK(std::abs(out_dir[1]) < 1e-6F);
    CHECK(std::abs(out_dir[2] - (-1.0F)) < 1e-6F);

    slash::render::detail::Float3 exit_dir{};
    REQUIRE(slash::render::detail::refract_dielectric({0.3F, 0.0F, -0.953939F}, {0.0F, 0.0F, 1.0F},
                                                      1.376F, exit_dir, false));
    CHECK(exit_dir[0] > 0.3F);
    CHECK_FALSE(slash::render::detail::refract_dielectric(
        {0.9F, 0.0F, -0.43589F}, {0.0F, 0.0F, 1.0F}, 1.376F, exit_dir, false));

    slash::render::Material3D eye_mat;
    eye_mat.look = slash::render::SurfaceLook::Eye;
    eye_mat.eye.pupil = 0.85F;
    slash::scene3d::apply_eye_shape_weights("eye_left", {{"pupilDilateLeft", 1.0F}}, eye_mat);
    CHECK(eye_mat.eye.pupil >= 0.85F);

    const auto u_eye = slash::render::detail::mesh_surface_uniforms(eye_mat, 1U);
    const auto zero_tan_er = slash::render::detail::eye_refract_uvs(
        u_eye, {0.0F, 0.0F, 0.05F}, {0.0F, 0.0F, 0.012F}, {0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, 0.0F},
        {0.5F, 0.5F});
    CHECK(std::isfinite(zero_tan_er.iris_uv[0]));
    CHECK(std::isfinite(zero_tan_er.iris_uv[1]));
    CHECK(std::isfinite(zero_tan_er.iris_normal[2]));

    slash::world::CharacterFace face;
    face.eyes = {0.28F, 0.45F, 0.62F, 1.0F};
    face.iris.limbal_ring = 0.6F;
    face.iris.veins = 0.1F;
    const Image atlas = make_eye_atlas_for_test(face, 256);
    const slash::scene3d::EyeParts eye = slash::scene3d::build_eye(slash::scene3d::EyeShape{});

    slash::jobs::Pool pool(4);
    const auto sw = slash::render::create_software_device(&pool);
    const Image rt = render_eye_frame(*sw, eye, atlas, 30.0F, 0.35F, false, 64);
    const Image pt = render_eye_frame(*sw, eye, atlas, 30.0F, 0.35F, true, 64, 128);

    std::vector<Vertex3D> mask_verts;
    mask_verts.reserve(eye.shell_indices.size());
    for (std::size_t t = 0; t + 2U < eye.shell_indices.size(); t += 3U) {
        const Vertex3D& v0 = eye.shell[eye.shell_indices[t]];
        const Vertex3D& v1 = eye.shell[eye.shell_indices[t + 1U]];
        const Vertex3D& v2 = eye.shell[eye.shell_indices[t + 2U]];
        const float cu = (v0.uv[0] + v1.uv[0] + v2.uv[0]) / 3.0F;
        const float cv = (v0.uv[1] + v1.uv[1] + v2.uv[1]) / 3.0F;
        const float rho_mm =
            std::sqrt(((cu - 0.5F) * (cu - 0.5F)) + ((cv - 0.5F) * (cv - 0.5F))) * 48.0F;
        std::array<std::uint8_t, 4> col{0U, 0U, 0U, 255U};
        if (rho_mm < 5.2F) {
            col = {255U, 0U, 0U, 255U};
        } else if (rho_mm > 6.8F && rho_mm < 11.2F) {
            col = {0U, 255U, 0U, 255U};
        }
        for (const Vertex3D& v : {v0, v1, v2}) {
            Vertex3D mv = v;
            mv.rgba = col;
            mask_verts.push_back(mv);
        }
    }
    auto mask_target = sw->create_texture({.width = 64, .height = 64, .render_target = true});
    REQUIRE(mask_target.ok());
    auto mask_mesh = sw->create_mesh(mask_verts, {});
    REQUIRE(mask_mesh.ok());
    const float rad = 30.0F * (std::numbers::pi_v<float> / 180.0F);
    const slash::Vec2f cs = slash::cos_sin(rad);
    slash::render::Scene3D mask_scene;
    mask_scene.method = slash::render::RenderMethod::ForwardPlus;
    mask_scene.camera = slash::render::look_at({0.045F * cs.y, 0.0F, 0.045F * cs.x},
                                               {0.0F, 0.0F, 0.008F}, {0.0F, 1.0F, 0.0F});
    mask_scene.projection = slash::render::perspective(34.0F, 1.0F, 0.002F, 2.0F);
    mask_scene.post.tonemapper = slash::render::Tonemapper::Linear;
    Material3D mask_mat;
    mask_mat.unshaded = true;
    mask_mat.vertex_color_use_as_albedo = true;
    REQUIRE(sw->begin_frame({.target = mask_target.value(),
                             .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                             .scene = mask_scene})
                .ok());
    REQUIRE(sw->draw_mesh(mask_mesh.value(), kIdentity, mask_mat).ok());
    REQUIRE(sw->end_frame().ok());
    const Image region_mask = sw->read_texture(mask_target.value()).value();
    sw->destroy_mesh(mask_mesh.value());
    sw->destroy_texture(mask_target.value());

    const std::array<std::pair<std::string, slash::Vec4>, 2> regions{{
        {"iris", {1.0F, 0.0F, 0.0F, 1.0F}},
        {"sclera", {0.0F, 1.0F, 0.0F, 1.0F}},
    }};
    const auto diffs = slash::render::perceptual_difference(
        rt, pt, region_mask, regions, slash::render::pixels_per_degree(64U, 34.0, 50.0));
    REQUIRE(diffs.size() == 2U);
    CAPTURE(diffs[0].mean);
    CAPTURE(diffs[1].mean);
    CHECK(diffs[0].mean < 0.08);
    CHECK(diffs[1].mean < 0.06);

    for (auto& hw : slash::test::hardware_devices()) {
        if (!hw->ray_tracing()) {
            continue;
        }
        CAPTURE(slash::render::backend_name(hw->backend()));
        const Image hw_pt = render_eye_frame(*hw, eye, atlas, 30.0F, 0.35F, true, 64, 128);
        const auto [count, worst] = differing(pt, hw_pt, 2);
        CAPTURE(worst);
        CHECK(count <= 20U);
    }
}

TEST_CASE("Painted eye matches colour, limbal ring, smooth veins=0 sclera, determinism, and pupil "
          "tracks") {
    slash::world::CharacterFace face;
    face.eyes = {0.22F, 0.52F, 0.72F, 1.0F};
    face.iris.veins = 0.0F;
    face.iris.limbal_ring = 1.0F;

    slash::jobs::Pool pool1(1);
    slash::jobs::Pool pool4(4);
    const Image a1 = slash::world::paint_eye(face, 256, 42U, &pool1);
    const Image a4 = slash::world::paint_eye(face, 256, 42U, &pool4);
    REQUIRE(a1.width == 256U);
    REQUIRE(a1.height == 128U);
    CHECK(a1.pixels == a4.pixels);

    const std::uint32_t half = a1.width / 2U;
    double mean_r = 0.0;
    double mean_g = 0.0;
    double mean_b = 0.0;
    std::size_t iris_n = 0;
    double mid_l = 0.0;
    std::size_t mid_n = 0;
    double rim_l = 0.0;
    std::size_t rim_n = 0;
    for (std::uint32_t y = 0; y < half; ++y) {
        const double fy = ((static_cast<double>(y) + 0.5) / static_cast<double>(half)) - 0.5;
        for (std::uint32_t x = 0; x < half; ++x) {
            const double fx = ((static_cast<double>(x) + 0.5) / static_cast<double>(half)) - 0.5;
            const double r = std::sqrt((fx * fx) + (fy * fy)) / 0.48;
            if (r > 0.98) {
                continue;
            }
            const std::size_t off = ((std::size_t{y} * a1.width) + (half + x)) * 4U;
            const double lr = srgb_to_lin_d(static_cast<double>(a1.pixels[off]) / 255.0);
            const double lg = srgb_to_lin_d(static_cast<double>(a1.pixels[off + 1U]) / 255.0);
            const double lb = srgb_to_lin_d(static_cast<double>(a1.pixels[off + 2U]) / 255.0);
            const auto lab = linear_to_oklab(lr, lg, lb);
            if (r < 0.80) {
                mean_r += lr;
                mean_g += lg;
                mean_b += lb;
                ++iris_n;
            }
            if (r >= 0.45 && r <= 0.65) {
                mid_l += lab[0];
                ++mid_n;
            }
            if (r >= 0.90 && r <= 0.97) {
                rim_l += lab[0];
                ++rim_n;
            }
        }
    }
    REQUIRE(iris_n > 100U);
    const auto mean_lab =
        linear_to_oklab(mean_r / static_cast<double>(iris_n), mean_g / static_cast<double>(iris_n),
                        mean_b / static_cast<double>(iris_n));
    const auto target_lab = linear_to_oklab(srgb_to_lin_d(static_cast<double>(face.eyes.x)),
                                            srgb_to_lin_d(static_cast<double>(face.eyes.y)),
                                            srgb_to_lin_d(static_cast<double>(face.eyes.z)));
    const double de_ok = std::sqrt(((mean_lab[0] - target_lab[0]) * (mean_lab[0] - target_lab[0])) +
                                   ((mean_lab[1] - target_lab[1]) * (mean_lab[1] - target_lab[1])) +
                                   ((mean_lab[2] - target_lab[2]) * (mean_lab[2] - target_lab[2])));
    CAPTURE(de_ok);
    CHECK(de_ok < 0.05);

    const double delta_l_1 =
        (mid_l / static_cast<double>(mid_n)) - (rim_l / static_cast<double>(rim_n));
    CAPTURE(delta_l_1);
    CHECK(delta_l_1 > 0.20);

    face.iris.limbal_ring = 0.0F;
    const Image no_ring = slash::world::paint_eye(face, 256, 42U, nullptr);
    double mid_l0 = 0.0;
    double rim_l0 = 0.0;
    std::size_t mid_n0 = 0;
    std::size_t rim_n0 = 0;
    for (std::uint32_t y = 0; y < half; ++y) {
        const double fy = ((static_cast<double>(y) + 0.5) / static_cast<double>(half)) - 0.5;
        for (std::uint32_t x = 0; x < half; ++x) {
            const double fx = ((static_cast<double>(x) + 0.5) / static_cast<double>(half)) - 0.5;
            const double r = std::sqrt((fx * fx) + (fy * fy)) / 0.48;
            const std::size_t off = ((std::size_t{y} * no_ring.width) + (half + x)) * 4U;
            const auto lab = linear_to_oklab(
                srgb_to_lin_d(static_cast<double>(no_ring.pixels[off]) / 255.0),
                srgb_to_lin_d(static_cast<double>(no_ring.pixels[off + 1U]) / 255.0),
                srgb_to_lin_d(static_cast<double>(no_ring.pixels[off + 2U]) / 255.0));
            if (r >= 0.45 && r <= 0.65) {
                mid_l0 += lab[0];
                ++mid_n0;
            }
            if (r >= 0.90 && r <= 0.97) {
                rim_l0 += lab[0];
                ++rim_n0;
            }
        }
    }
    const double delta_l_0 =
        std::abs((mid_l0 / static_cast<double>(mid_n0)) - (rim_l0 / static_cast<double>(rim_n0)));
    CAPTURE(delta_l_0);
    CHECK(delta_l_0 < 0.05);

    double s_sum = 0.0;
    double s_sq = 0.0;
    std::size_t s_n = 0;
    for (std::uint32_t y = 0; y < half; ++y) {
        for (std::uint32_t x = 0; x < half; ++x) {
            const std::size_t off = ((std::size_t{y} * a1.width) + x) * 4U;
            const double lum = (0.2126 * (static_cast<double>(a1.pixels[off]) / 255.0)) +
                               (0.7152 * (static_cast<double>(a1.pixels[off + 1U]) / 255.0)) +
                               (0.0722 * (static_cast<double>(a1.pixels[off + 2U]) / 255.0));
            s_sum += lum;
            s_sq += lum * lum;
            ++s_n;
        }
    }
    const double s_mean = s_sum / static_cast<double>(s_n);
    const double s_var = (s_sq / static_cast<double>(s_n)) - (s_mean * s_mean);
    CAPTURE(s_var);
    CHECK(s_var < 1e-4);

    Material3D left_mat = make_eye_shell_material(slash::render::TextureId::None, 0.35F);
    Material3D right_mat = make_eye_shell_material(slash::render::TextureId::None, 0.35F);
    const std::map<std::string, float> shapes{{"pupilDilateLeft", 1.0F},
                                              {"pupilDilateRight", 0.0F}};
    slash::scene3d::apply_eye_shape_weights("eye_left", shapes, left_mat);
    slash::scene3d::apply_eye_shape_weights("eye_right", shapes, right_mat);
    CHECK(std::abs(left_mat.eye.pupil - 0.75F) < 1e-5F);
    CHECK(std::abs(right_mat.eye.pupil - 0.35F) < 1e-5F);
}
