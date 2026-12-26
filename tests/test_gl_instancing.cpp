#include "../engine/render/src/gl_device.hpp"
#include "../engine/render/src/gl_instancing.hpp"
#include "devices.hpp"

#include "slash/render/compositor.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/shader.hpp"
#ifndef __EMSCRIPTEN__
#include "slash/shader_compiler/shader_compiler.hpp"
#endif

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

namespace render = slash::render;
using render::Image;
using render::Mat4;
using render::Material3D;
using render::MeshId;
using render::RenderDevice;
using render::Scene3D;
using render::TextureId;
using render::Vertex3D;
namespace detail = slash::render::detail;

namespace {

using Float3 = std::array<float, 3>;

Mat4 transform_trs(Float3 pos, Float3 scale = {1.0F, 1.0F, 1.0F}) {
    return {scale[0], 0.0F, 0.0F,     0.0F, 0.0F,   scale[1], 0.0F,   0.0F,
            0.0F,     0.0F, scale[2], 0.0F, pos[0], pos[1],   pos[2], 1.0F};
}

#ifndef __EMSCRIPTEN__
#ifdef SLASH_RENDER_TEST_HOOKS
std::vector<Vertex3D> make_quad_mesh(std::vector<std::uint32_t>& indices) {
    const std::array<std::array<float, 2>, 4> pts{
        {{-0.5F, -0.5F}, {0.5F, -0.5F}, {-0.5F, 0.5F}, {0.5F, 0.5F}}};
    std::vector<Vertex3D> vertices;
    vertices.reserve(pts.size());
    for (const auto& [x, y] : pts) {
        vertices.push_back({.position = {x, y, 0.0F},
                            .normal = {0.0F, 0.0F, 1.0F},
                            .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                            .uv = {x + 0.5F, 0.5F - y},
                            .rgba = {255, 255, 255, 255}});
    }
    indices = {0, 2, 1, 1, 2, 3};
    return vertices;
}

std::vector<Vertex3D> make_cube_mesh(std::vector<std::uint32_t>& indices) {
    struct Face {
        Float3 normal;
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
    std::vector<Vertex3D> vertices;
    indices.clear();
    for (const Face& f : faces) {
        const auto base = static_cast<std::uint32_t>(vertices.size());
        for (const auto& [s, t] : std::array<std::array<float, 2>, 4>{{
                 {-1.0F, 1.0F},
                 {1.0F, 1.0F},
                 {1.0F, -1.0F},
                 {-1.0F, -1.0F},
             }}) {
            Vertex3D v{};
            for (std::size_t i = 0; i < 3; ++i) {
                v.position.at(i) =
                    (f.normal.at(i) * 0.5F) + (f.u.at(i) * s * 0.5F) + (f.up.at(i) * t * 0.5F);
            }
            v.normal = f.normal;
            v.tangent = {f.u[0], f.u[1], f.u[2], 1.0F};
            v.uv = {(s + 1.0F) * 0.5F, (1.0F - t) * 0.5F};
            v.rgba = {255, 255, 255, 255};
            vertices.push_back(v);
        }
        indices.push_back(base + 0);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
        indices.push_back(base + 0);
        indices.push_back(base + 2);
        indices.push_back(base + 3);
    }
    return vertices;
}

TextureId make_checker_texture(RenderDevice& device, std::array<std::uint8_t, 4> a,
                               std::array<std::uint8_t, 4> b) {
    std::vector<std::uint8_t> pixels(std::size_t{4} * 4 * 4);
    for (std::size_t y = 0; y < 4; ++y) {
        for (std::size_t x = 0; x < 4; ++x) {
            const auto& c = ((x + y) & 1U) == 0U ? a : b;
            const std::size_t at = ((y * 4) + x) * 4;
            for (std::size_t k = 0; k < 4; ++k) {
                pixels.at(at + k) = c.at(k);
            }
        }
    }
    auto tex = device.create_texture({.width = 4, .height = 4, .srgb = true}, pixels);
    REQUIRE(tex.ok());
    return tex.value();
}

int max_pixel_diff(const Image& a, const Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    REQUIRE(a.pixels.size() == b.pixels.size());
    int worst = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        const int diff = std::abs(int{a.pixels[i]} - int{b.pixels[i]});
        if (diff > worst) {
            worst = diff;
        }
    }
    return worst;
}

Scene3D basic_scene() {
    Scene3D scene;
    scene.camera = render::look_at({0.0F, 1.5F, 6.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 100.0F);
    scene.ambient = {0.25F, 0.25F, 0.28F};
    scene.lights = {{.type = render::LightType::Directional,
                     .color = {1.0F, 0.96F, 0.9F},
                     .energy = 1.4F,
                     .direction = {-0.4F, -1.0F, -0.5F},
                     .shadow = true}};
    return scene;
}

struct GlInstancingStateGuard {
    GlInstancingStateGuard() {
        detail::set_gl_instancing_disabled_for_test(false);
        detail::set_gl_instancing_program_fail_for_test(false);
        detail::reset_gl_instancing_counters_for_test();
    }
    ~GlInstancingStateGuard() {
        detail::set_gl_instancing_disabled_for_test(false);
        detail::set_gl_instancing_program_fail_for_test(false);
    }
    GlInstancingStateGuard(const GlInstancingStateGuard&) = delete;
    GlInstancingStateGuard& operator=(const GlInstancingStateGuard&) = delete;
    GlInstancingStateGuard(GlInstancingStateGuard&&) = delete;
    GlInstancingStateGuard& operator=(GlInstancingStateGuard&&) = delete;
};

template <class DrawFn>
std::pair<Image, detail::GlInstancingCounters>
render_with_mode(RenderDevice& device, std::uint32_t size, const Scene3D& scene, bool instanced,
                 DrawFn&& draw_fn) {
    auto target = device.create_texture({.width = size, .height = size, .render_target = true});
    REQUIRE(target.ok());
    detail::set_gl_instancing_disabled_for_test(!instanced);
    detail::reset_gl_instancing_counters_for_test();
    REQUIRE(device
                .begin_frame(
                    {.target = target.value(), .clear = {0.05F, 0.07F, 0.1F, 1.0F}, .scene = scene})
                .ok());
    draw_fn();
    REQUIRE(device.end_frame().ok());
    const detail::GlInstancingCounters counters = detail::gl_instancing_counters_for_test();
    auto img = device.read_texture(target.value());
    REQUIRE(img.ok());
    device.destroy_texture(target.value());
    detail::set_gl_instancing_disabled_for_test(false);
    return {std::move(img).value(), counters};
}
#endif
#endif

}

TEST_CASE("gl instancing run planner enforces capacity, compatibility, ordering and packing") {
    static_assert(detail::kGlMaxInstances == 64);
    static_assert(detail::kGlInstanceRows == 14);
    static_assert(detail::kGlInstanceBlockBytes == 14336);
    static_assert(detail::kGlInstanceBlockBytes <= 16384);

    detail::MeshSurfaceUniforms surf_a{};
    surf_a.albedo = {1.0F, 0.5F, 0.25F, 1.0F};
    detail::MeshSurfaceUniforms surf_b = surf_a;
    surf_b.albedo[0] = 0.2F;

    auto base_key = [&](const detail::MeshSurfaceUniforms* s) {
        detail::GlCameraDrawKey k{};
        k.vertex_array = 1;
        k.index_first = 0;
        k.index_count = 36;
        k.cull = render::CullMode::Back;
        k.blend = render::BlendMode::Mix;
        k.blended = false;
        k.alpha_hashed = false;
        k.custom_shader = false;
        k.units[0] = {.texture = 10, .sampler = 20};
        k.surface = s;
        return k;
    };

    const auto run_plan = [](const std::vector<detail::GlCameraDrawKey>& keys) {
        return detail::plan_gl_instance_runs(
            keys.size(), [&](std::size_t i) { return detail::gl_camera_eligible(keys[i]); },
            [&](std::size_t a, std::size_t b) {
                return detail::gl_camera_compatible(keys[a], keys[b]);
            });
    };

    SUBCASE("singleton stays count 1 and is not packed") {
        const std::vector<detail::GlCameraDrawKey> keys{base_key(&surf_a)};
        auto runs = run_plan(keys);
        REQUIRE(runs.size() == 1);
        CHECK(runs[0].start == 0);
        CHECK(runs[0].count == 1);

        std::vector<render::detail::MeshInstanceUniforms> instances(1);
        std::vector<std::size_t> order{0};
        std::vector<std::uint8_t> bytes;
        std::optional<std::size_t> max_offset;
        detail::pack_gl_instance_runs(runs, order, instances, bytes, 256, max_offset);
        detail::finalize_gl_instance_tail(bytes, max_offset);
        CHECK_FALSE(max_offset.has_value());
        CHECK(bytes.empty());
    }

    SUBCASE("capacity split with tail preserves order") {
        const std::vector<detail::GlCameraDrawKey> keys(131, base_key(&surf_a));
        auto runs = run_plan(keys);
        REQUIRE(runs.size() == 3);
        CHECK(runs[0].start == 0);
        CHECK(runs[0].count == 64);
        CHECK(runs[1].start == 64);
        CHECK(runs[1].count == 64);
        CHECK(runs[2].start == 128);
        CHECK(runs[2].count == 3);
    }

    SUBCASE("incompatible states and custom shaders split runs without reordering") {
        std::vector<detail::GlCameraDrawKey> keys(9, base_key(&surf_a));
        keys[2] = base_key(&surf_b);
        keys[3].units[0].sampler = 21;
        keys[4].index_first = 36;
        keys[5].cull = render::CullMode::Disabled;
        keys[6].blended = true;
        keys[7].blended = true;
        keys[7].blend = render::BlendMode::Add;
        keys[8].custom_shader = true;
        auto runs = run_plan(keys);
        REQUIRE(runs.size() == 8);
        CHECK(runs[0].count == 2);
        for (std::size_t i = 1; i < runs.size(); ++i) {
            CHECK(runs[i].count == 1);
        }
        CHECK_FALSE(detail::gl_camera_eligible(keys[8]));
    }

    SUBCASE("alpha hash breaks compatibility with plain draws") {
        auto a = base_key(&surf_a);
        auto b = base_key(&surf_a);
        b.alpha_hashed = true;
        CHECK_FALSE(detail::gl_camera_compatible(a, b));
    }

    SUBCASE("shadow compatibility uses effective cull and alpha test state") {
        detail::MeshSurfaceUniforms s1{};
        s1.albedo = {1.0F, 0.1F, 0.1F, 1.0F};
        detail::MeshSurfaceUniforms s2{};
        s2.albedo = {0.1F, 0.9F, 0.2F, 1.0F};
        s2.emission = {1.0F, 1.0F, 1.0F, 1.0F};

        const auto k1 =
            detail::make_gl_shadow_draw_key(1, {.first = 0, .count = 36}, render::CullMode::Front,
                                            false, false, {.texture = 1, .sampler = 2}, s1);
        const auto k2 =
            detail::make_gl_shadow_draw_key(1, {.first = 0, .count = 36}, render::CullMode::Front,
                                            false, false, {.texture = 9, .sampler = 9}, s2);
        CHECK(detail::gl_shadow_compatible(k1, k2));

        const auto k_cull =
            detail::make_gl_shadow_draw_key(1, {.first = 0, .count = 36}, render::CullMode::Back,
                                            false, false, {.texture = 1, .sampler = 2}, s1);
        CHECK_FALSE(detail::gl_shadow_compatible(k1, k_cull));

        s1.options[0] = detail::kMeshAlphaScissor;
        s2.options[0] = detail::kMeshAlphaScissor;
        s1.options[1] = detail::same_bits<std::uint32_t>(0.5F);
        s2.options[1] = detail::same_bits<std::uint32_t>(0.5F);
        const auto sc1 =
            detail::make_gl_shadow_draw_key(1, {.first = 0, .count = 36}, render::CullMode::Front,
                                            false, false, {.texture = 1, .sampler = 2}, s1);
        const auto sc2 =
            detail::make_gl_shadow_draw_key(1, {.first = 0, .count = 36}, render::CullMode::Front,
                                            false, false, {.texture = 2, .sampler = 2}, s2);
        CHECK_FALSE(detail::gl_shadow_compatible(sc1, sc2));
        const auto sc3 =
            detail::make_gl_shadow_draw_key(1, {.first = 0, .count = 36}, render::CullMode::Front,
                                            false, false, {.texture = 1, .sampler = 2}, s2);
        CHECK(detail::gl_shadow_compatible(sc1, sc3));
    }

    SUBCASE("compact packing aligns runs and adds only one trailing full block tail") {
        std::vector<detail::GlInstanceRun> runs;
        std::vector<std::size_t> order;
        std::vector<detail::MeshInstanceUniforms> instances(20);
        for (std::size_t r = 0; r < 10; ++r) {
            runs.push_back({.start = r * 2, .count = 2});
        }
        for (std::size_t i = 0; i < 20; ++i) {
            order.push_back(i);
            instances[i].uv1 = {static_cast<float>(i), 1.0F, 0.25F, 0.5F};
            instances[i].model = transform_trs({static_cast<float>(i), 0.0F, 0.0F});
        }
        std::vector<std::uint8_t> bytes(16, 0xAA);
        std::optional<std::size_t> max_offset;
        constexpr std::size_t kAlign = 256;
        detail::pack_gl_instance_runs(runs, order, instances, bytes, kAlign, max_offset);
        detail::finalize_gl_instance_tail(bytes, max_offset);

        REQUIRE(max_offset.has_value());
        CHECK(runs[0].buffer_offset == 256);
        CHECK(runs[1].buffer_offset == 768);
        CHECK(runs[9].buffer_offset == 256 + (9 * 512));
        CHECK(bytes.size() == runs[9].buffer_offset + detail::kGlInstanceBlockBytes);
        for (const auto& run : runs) {
            CHECK(run.buffer_offset % kAlign == 0);
            CHECK(run.buffer_offset + detail::kGlInstanceBlockBytes <= bytes.size());
            for (std::size_t k = 0; k < run.count; ++k) {
                detail::MeshInstanceUniforms copied{};
                std::memcpy(&copied,
                            bytes.data() + run.buffer_offset +
                                (k * sizeof(detail::MeshInstanceUniforms)),
                            sizeof(copied));
                CHECK(copied.uv1 == instances[order[run.start + k]].uv1);
                CHECK(copied.model == instances[order[run.start + k]].model);
            }
        }
    }
}

#ifndef __EMSCRIPTEN__
#ifdef SLASH_RENDER_TEST_HOOKS
namespace {

void check_instance_runs(RenderDevice& device, const Scene3D& scene, MeshId cube,
                         TextureId checker_a, const std::vector<Vertex3D>& cube_verts,
                         const std::vector<std::uint32_t>& cube_indices) {
    SUBCASE("ordinary draw_mesh run preserves logical stats and non-uniform normal transform") {
        const Material3D mat{.albedo = {1.0F, 1.0F, 1.0F, 1.0F},
                             .albedo_texture = {.texture = checker_a},
                             .roughness = 0.55F,
                             .uv1_scale = {2.0F, 1.5F},
                             .uv1_offset = {0.25F, 0.1F}};
        const std::array<Mat4, 6> xf{
            transform_trs({-2.2F, 0.0F, 0.0F}, {0.6F, 1.1F, 0.6F}),
            transform_trs({-1.3F, 0.2F, -0.4F}, {0.8F, 0.5F, 0.7F}),
            transform_trs({-0.4F, -0.1F, 0.2F}, {0.5F, 0.9F, 0.8F}),
            transform_trs({0.5F, 0.15F, -0.2F}, {0.7F, 0.7F, 0.5F}),
            transform_trs({1.4F, -0.15F, 0.1F}, {0.6F, 1.0F, 0.6F}),
            transform_trs({2.3F, 0.05F, -0.3F}, {0.75F, 0.6F, 0.8F}),
        };
        const auto draws_before = device.stats().draws;
        const auto tris_before = device.stats().triangles;
        const auto [inst_img, inst_counts] = render_with_mode(device, 96, scene, true, [&] {
            for (const Mat4& m : xf) {
                CHECK(device.draw_mesh(cube, m, mat).ok());
            }
        });
        const auto draws_after = device.stats().draws;
        const auto tris_after = device.stats().triangles;
        const auto [ref_img, ref_counts] = render_with_mode(device, 96, scene, false, [&] {
            for (const Mat4& m : xf) {
                CHECK(device.draw_mesh(cube, m, mat).ok());
            }
        });
        CHECK(draws_after - draws_before == xf.size());
        CHECK(tris_after - tris_before == xf.size() * (cube_indices.size() / 3));
        CHECK(inst_counts.camera_instanced_draws == 1);
        CHECK(inst_counts.camera_instances_drawn == 6);
        CHECK(inst_counts.camera_scalar_draws == 0);
        CHECK(inst_counts.shadow_instanced_draws >= 1);
        CHECK(inst_counts.shadow_instances_drawn >= 6);
        CHECK(ref_counts.camera_instanced_draws == 0);
        CHECK(ref_counts.camera_scalar_draws == 6);
        CHECK(max_pixel_diff(inst_img, ref_img) <= 1);
    }

    SUBCASE("persistent MultiMesh draws in one instanced call with logical draw count 1") {
        const Material3D mat{.albedo = {0.9F, 0.85F, 0.7F, 1.0F},
                             .albedo_texture = {.texture = checker_a},
                             .roughness = 0.5F};
        auto mat_id = device.create_material(mat);
        REQUIRE(mat_id.ok());
        std::vector<Mat4> xf;
        xf.reserve(8);
        for (int i = 0; i < 8; ++i) {
            xf.push_back(transform_trs({-2.8F + (0.8F * static_cast<float>(i)), 0.0F, 0.0F},
                                       {0.5F, 0.5F, 0.5F}));
        }
        auto mm = device.create_mesh_instances(
            {.mesh = cube, .material = mat_id.value(), .transforms = xf});
        REQUIRE(mm.ok());
        const auto draws_before = device.stats().draws;
        const auto tris_before = device.stats().triangles;
        const auto [inst_img, inst_counts] = render_with_mode(
            device, 96, scene, true, [&] { CHECK(device.draw_mesh_instance(mm.value()).ok()); });
        CHECK(device.stats().draws - draws_before == 1);
        CHECK(device.stats().triangles - tris_before == xf.size() * (cube_indices.size() / 3));
        const auto [ref_img, ref_counts] = render_with_mode(
            device, 96, scene, false, [&] { CHECK(device.draw_mesh_instance(mm.value()).ok()); });
        CHECK(inst_counts.camera_instanced_draws == 1);
        CHECK(inst_counts.camera_instances_drawn == 8);
        CHECK(ref_counts.camera_instanced_draws == 0);
        CHECK(max_pixel_diff(inst_img, ref_img) <= 1);
        device.destroy_mesh_instance(mm.value());
        device.destroy_material(mat_id.value());
    }

    SUBCASE("mixed LOD ranges and culled instance match scalar reference") {
        const std::vector<std::uint32_t> lod1{0, 1, 2, 0, 2, 3};
        const std::array<std::span<const std::uint32_t>, 1> lods{lod1};
        const std::array<float, 1> dists{4.0F};
        auto lod_mesh = device.create_mesh(cube_verts, cube_indices, lods, dists);
        REQUIRE(lod_mesh.ok());
        const Material3D mat{.albedo = {0.4F, 0.85F, 0.55F, 1.0F}, .roughness = 0.6F};
        const auto culled_before = device.stats().meshes_culled;
        const auto [inst_img, inst_counts] = render_with_mode(device, 96, scene, true, [&] {
            CHECK(device
                      .draw_mesh(lod_mesh.value(),
                                 transform_trs({-1.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 0)
                      .ok());
            CHECK(device
                      .draw_mesh(lod_mesh.value(),
                                 transform_trs({0.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 0)
                      .ok());
            CHECK(device
                      .draw_mesh(lod_mesh.value(),
                                 transform_trs({1.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 1)
                      .ok());
            CHECK(device
                      .draw_mesh(lod_mesh.value(),
                                 transform_trs({2.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 1)
                      .ok());
            CHECK(device
                      .draw_mesh(lod_mesh.value(), transform_trs({50.0F, 50.0F, -20.0F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 0)
                      .ok());
        });
        CHECK(device.stats().meshes_culled > culled_before);
        const auto [ref_img, ref_counts] = render_with_mode(device, 96, scene, false, [&] {
            CHECK(device
                      .draw_mesh(lod_mesh.value(),
                                 transform_trs({-1.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 0)
                      .ok());
            CHECK(device
                      .draw_mesh(lod_mesh.value(),
                                 transform_trs({0.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 0)
                      .ok());
            CHECK(device
                      .draw_mesh(lod_mesh.value(),
                                 transform_trs({1.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 1)
                      .ok());
            CHECK(device
                      .draw_mesh(lod_mesh.value(),
                                 transform_trs({2.0F, 0.0F, 0.0F}, {0.5F, 0.5F, 0.5F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 1)
                      .ok());
            CHECK(device
                      .draw_mesh(lod_mesh.value(), transform_trs({50.0F, 50.0F, -20.0F}), mat, 1,
                                 render::ShadowCasting::On, std::nullopt, 0)
                      .ok());
        });
        CHECK(inst_counts.camera_instanced_draws == 2);
        CHECK(inst_counts.camera_instances_drawn == 4);
        CHECK(inst_counts.camera_scalar_draws == 0);
        CHECK(ref_counts.camera_scalar_draws == 4);
        CHECK(max_pixel_diff(inst_img, ref_img) <= 1);
        device.destroy_mesh(lod_mesh.value());
    }

    SUBCASE("capacity split of 67 instances renders [64, 3] tail cleanly") {
        const Material3D mat{.albedo = {0.8F, 0.65F, 0.35F, 1.0F}, .roughness = 0.5F};
        auto draw_67 = [&] {
            for (int i = 0; i < 67; ++i) {
                const int col = i % 11;
                const int row = i / 11;
                const float x = -3.0F + (0.6F * static_cast<float>(col));
                const float y = -1.8F + (0.6F * static_cast<float>(row));
                CHECK(
                    device.draw_mesh(cube, transform_trs({x, y, -1.5F}, {0.35F, 0.35F, 0.35F}), mat)
                        .ok());
            }
        };
        const auto [inst_img, inst_counts] = render_with_mode(device, 96, scene, true, draw_67);
        const auto [ref_img, ref_counts] = render_with_mode(device, 96, scene, false, draw_67);
        CHECK(inst_counts.camera_instanced_draws == 2);
        CHECK(inst_counts.camera_instances_drawn == 67);
        CHECK(inst_counts.camera_scalar_draws == 0);
        CHECK(ref_counts.camera_scalar_draws == 67);
        CHECK(max_pixel_diff(inst_img, ref_img) <= 1);
    }
}

void check_material_runs(RenderDevice& device, const Scene3D& scene, MeshId cube, MeshId quad,
                         TextureId checker_a, TextureId checker_b) {
    SUBCASE("material, texture, custom shader, shadow-only and transparent ordering match scalar") {
        const render::ShaderSource custom_src{
            .path = "gl_instancing_custom.hlsl",
            .code = "void fragment() { ALBEDO = float3(0.2, 0.9, 0.85); ROUGHNESS = 0.4; }\n",
            .type = render::ShaderType::Spatial,
            .params = {}};
        auto custom_compiled = slash::shader_compiler::compile(custom_src);
        REQUIRE(custom_compiled.ok());
        auto custom_shader = device.create_shader(custom_compiled.value());
        REQUIRE(custom_shader.ok());

        const Material3D mat_a{.albedo = {1.0F, 1.0F, 1.0F, 1.0F},
                               .albedo_texture = {.texture = checker_a},
                               .roughness = 0.5F};
        const Material3D mat_b{.albedo = {1.0F, 1.0F, 1.0F, 1.0F},
                               .albedo_texture = {.texture = checker_b},
                               .roughness = 0.5F};
        const Material3D mat_custom{.shader = custom_shader.value()};
        const Material3D mat_ground{.albedo = {0.75F, 0.75F, 0.78F, 1.0F}, .roughness = 0.9F};
        const Material3D mat_glass{.albedo = {0.95F, 0.2F, 0.2F, 0.5F},
                                   .roughness = 0.3F,
                                   .transparency = render::Transparency::Alpha,
                                   .cull = render::CullMode::Disabled};
        const Material3D mat_glass2{.albedo = {0.2F, 0.4F, 0.95F, 0.5F},
                                    .roughness = 0.3F,
                                    .transparency = render::Transparency::Alpha,
                                    .cull = render::CullMode::Disabled};

        auto draw_mixed = [&] {
            CHECK(device
                      .draw_mesh(cube, transform_trs({0.0F, -1.2F, 0.0F}, {8.0F, 0.2F, 8.0F}),
                                 mat_ground, 1, render::ShadowCasting::Off)
                      .ok());
            CHECK(
                device
                    .draw_mesh(cube, transform_trs({-1.6F, 0.0F, -0.5F}, {0.7F, 0.7F, 0.7F}), mat_a)
                    .ok());
            CHECK(
                device
                    .draw_mesh(cube, transform_trs({-0.8F, 0.0F, -0.5F}, {0.7F, 0.7F, 0.7F}), mat_a)
                    .ok());
            CHECK(device
                      .draw_mesh(cube, transform_trs({0.0F, 0.0F, -0.5F}, {0.7F, 0.7F, 0.7F}),
                                 mat_custom)
                      .ok());
            CHECK(
                device
                    .draw_mesh(cube, transform_trs({0.8F, 0.0F, -0.5F}, {0.7F, 0.7F, 0.7F}), mat_b)
                    .ok());
            CHECK(
                device
                    .draw_mesh(cube, transform_trs({1.6F, 0.0F, -0.5F}, {0.7F, 0.7F, 0.7F}), mat_b)
                    .ok());
            CHECK(device
                      .draw_mesh(cube, transform_trs({-0.5F, 1.5F, 0.0F}, {0.6F, 0.6F, 0.6F}),
                                 mat_a, 1, render::ShadowCasting::ShadowsOnly)
                      .ok());
            CHECK(device
                      .draw_mesh(cube, transform_trs({0.5F, 1.5F, 0.0F}, {0.6F, 0.6F, 0.6F}), mat_a,
                                 1, render::ShadowCasting::ShadowsOnly)
                      .ok());
            CHECK(device
                      .draw_mesh(cube, transform_trs({0.0F, 2.0F, 12.0F}, {1.0F, 1.0F, 1.0F}),
                                 mat_a, 1, render::ShadowCasting::On)
                      .ok());
            CHECK(device
                      .draw_mesh(quad, transform_trs({0.0F, 0.0F, 0.5F}, {1.8F, 1.8F, 1.0F}),
                                 mat_glass)
                      .ok());
            CHECK(device
                      .draw_mesh(quad, transform_trs({0.1F, 0.1F, 0.8F}, {1.5F, 1.5F, 1.0F}),
                                 mat_glass2)
                      .ok());
            CHECK(device
                      .draw_mesh(quad, transform_trs({-0.1F, -0.1F, 1.1F}, {1.2F, 1.2F, 1.0F}),
                                 mat_glass)
                      .ok());
        };
        const auto [inst_img, inst_counts] = render_with_mode(device, 96, scene, true, draw_mixed);
        const auto [ref_img, ref_counts] = render_with_mode(device, 96, scene, false, draw_mixed);
        CHECK(inst_counts.camera_instanced_draws >= 2);
        CHECK(inst_counts.camera_scalar_draws >= 5);
        CHECK(inst_counts.shadow_instanced_draws >= 1);
        CHECK(ref_counts.camera_instanced_draws == 0);
        CHECK(ref_counts.shadow_instanced_draws == 0);
        CHECK(max_pixel_diff(inst_img, ref_img) <= 1);
        device.destroy_shader(custom_shader.value());
    }

    SUBCASE("active compositor split and layer-filtered mesh pass with override match scalar") {
        Scene3D fx_scene = basic_scene();
        const Material3D override_mat{
            .albedo = {0.2F, 0.85F, 0.4F, 1.0F}, .roughness = 0.5F, .uv1_scale = {2.0F, 2.0F}};
        fx_scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                        .layer_mask = 2U,
                                        .queue = render::MeshPassQueue::Opaque,
                                        .output = render::kCompositorOutputScreen,
                                        .depth_test = true,
                                        .depth_write = true,
                                        .depth_compare = render::DepthCompare::LessEqual,
                                        .override_cull = render::CullMode::Back,
                                        .override_material = override_mat});
        const Material3D mat_layer1{.albedo = {0.9F, 0.4F, 0.3F, 1.0F}, .roughness = 0.5F};
        const Material3D mat_layer2{.albedo = {0.3F, 0.4F, 0.9F, 1.0F}, .roughness = 0.5F};
        auto draw_fx = [&] {
            for (int i = 0; i < 4; ++i) {
                const float x = -1.5F + (1.0F * static_cast<float>(i));
                CHECK(device
                          .draw_mesh(cube, transform_trs({x, 0.6F, 0.0F}, {0.5F, 0.5F, 0.5F}),
                                     mat_layer1, 1U)
                          .ok());
                CHECK(device
                          .draw_mesh(cube, transform_trs({x, -0.6F, 0.0F}, {0.5F, 0.5F, 0.5F}),
                                     mat_layer2, 2U)
                          .ok());
            }
        };
        const auto [inst_img, inst_counts] = render_with_mode(device, 96, fx_scene, true, draw_fx);
        const auto [ref_img, ref_counts] = render_with_mode(device, 96, fx_scene, false, draw_fx);
        CHECK(inst_counts.camera_instanced_draws >= 1);
        CHECK(inst_counts.mesh_pass_instanced_draws == 1);
        CHECK(inst_counts.mesh_pass_instances_drawn == 4);
        CHECK(ref_counts.mesh_pass_instanced_draws == 0);
        CHECK(ref_counts.mesh_pass_scalar_draws == 4);
        CHECK(max_pixel_diff(inst_img, ref_img) <= 1);
    }
}

void check_instanced_passes(RenderDevice& device, const Scene3D& scene, MeshId cube, MeshId quad,
                            TextureId checker_a) {
    SUBCASE("hashed instances and shadow-only casters use each light's own pass") {
        Scene3D lit = scene;
        lit.lights.front().shadow_mode = render::DirectionalShadowMode::Orthogonal;
        Material3D hashed;
        hashed.albedo = {0.8F, 0.5F, 0.3F, 0.55F};
        hashed.transparency = render::Transparency::AlphaHash;
        hashed.alpha_hash_scale = 1.0F;
        const auto draw = [&] {
            for (int i = 0; i < 4; ++i) {
                const auto mode =
                    i == 3 ? render::ShadowCasting::ShadowsOnly : render::ShadowCasting::On;
                REQUIRE(device
                            .draw_mesh(cube,
                                       transform_trs({static_cast<float>(i) - 1.5F, 0.0F, 0.0F}),
                                       hashed, 1, mode)
                            .ok());
            }
        };
        for (const unsigned lights : {1U, 2U}) {
            CAPTURE(lights);
            if (lights == 2U) {
                auto fill = lit.lights.front();
                fill.direction = {0.4F, -1.0F, -0.5F};
                lit.lights.push_back(fill);
            }
            const auto [batched, counts] = render_with_mode(device, 96, lit, true, draw);
            const auto [scalar, baseline] = render_with_mode(device, 96, lit, false, draw);
            CHECK(counts.camera_instanced_draws == 1U);
            CHECK(counts.camera_instances_drawn == 3U);
            CHECK(counts.shadow_instanced_draws == lights);
            CHECK(counts.shadow_instances_drawn == 4U * lights);
            CHECK(baseline.shadow_scalar_draws == 4U * lights);
            CHECK(max_pixel_diff(batched, scalar) <= 1);
        }
    }

    SUBCASE(
        "overlapping transparent meshes keep draw order and per-instance UVs after a mesh pass") {
        Scene3D transparent = scene;
        transparent.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                           .layer_mask = 2U,
                                           .depth_write = false});
        const auto draw = [&] {
            Material3D glass;
            glass.albedo = {1.0F, 1.0F, 1.0F, 0.45F};
            glass.albedo_texture.texture = checker_a;
            glass.transparency = render::Transparency::Alpha;
            glass.cull = render::CullMode::Disabled;
            glass.unshaded = true;
            Material3D solid;
            solid.cull = render::CullMode::Disabled;
            for (int i = 0; i < 3; ++i) {
                const auto step = static_cast<float>(i);
                REQUIRE(device
                            .draw_mesh(cube, transform_trs({step - 1.0F, -0.7F, -1.0F}), solid, 2U,
                                       render::ShadowCasting::Off)
                            .ok());
                glass.uv1_offset = {step * 0.25F, 0.0F};
                REQUIRE(device
                            .draw_mesh(quad,
                                       transform_trs({step * 0.08F, 0.0F, step * 0.25F},
                                                     {1.8F, 1.8F, 1.0F}),
                                       glass, 1U, render::ShadowCasting::Off)
                            .ok());
            }
        };
        const auto [batched, counts] = render_with_mode(device, 96, transparent, true, draw);
        const auto [scalar, baseline] = render_with_mode(device, 96, transparent, false, draw);
        CHECK(counts.camera_instanced_draws == 2U);
        CHECK(counts.camera_instances_drawn == 6U);
        CHECK(counts.mesh_pass_instances_drawn == 3U);
        CHECK(baseline.camera_scalar_draws == 6U);
        CHECK(max_pixel_diff(batched, scalar) <= 1);
    }

    SUBCASE("a failed lazy link stays on the scalar path and other shader variants still work") {
        const Material3D mat{.albedo = {0.9F, 0.7F, 0.25F, 1.0F}, .roughness = 0.5F};
        auto draw_4 = [&] {
            for (int i = 0; i < 4; ++i) {
                CHECK(device
                          .draw_mesh(cube,
                                     transform_trs({-1.5F + static_cast<float>(i), 0.0F, 0.0F},
                                                   {0.6F, 0.6F, 0.6F}),
                                     mat)
                          .ok());
            }
        };
        const auto [ref_img, ref_counts] = render_with_mode(device, 96, scene, false, draw_4);
        (void)ref_counts;

        detail::set_gl_instancing_program_fail_for_test(true);
        const auto [fail_img, fail_counts] = render_with_mode(device, 96, scene, true, draw_4);
        CHECK(fail_counts.camera_instanced_draws == 0);
        CHECK(fail_counts.camera_scalar_draws == 4);
        CHECK(fail_counts.shadow_instanced_draws == 0);
        CHECK(fail_counts.fallback_events > 0);
        CHECK(max_pixel_diff(fail_img, ref_img) <= 1);

        detail::set_gl_instancing_program_fail_for_test(false);
        const auto [later, counts] = render_with_mode(device, 96, scene, true, draw_4);
        CHECK(counts.camera_instanced_draws == 0);
        CHECK(counts.camera_scalar_draws == 4);
        CHECK(counts.shadow_instanced_draws == 0);
        CHECK(counts.fallback_events == 0);
        CHECK(max_pixel_diff(later, ref_img) <= 1);
        auto hashed = mat;
        hashed.transparency = render::Transparency::AlphaHash;
        hashed.albedo[3] = 0.5F;
        const auto draw_hashed = [&] {
            for (const float x : {-0.75F, 0.75F}) {
                REQUIRE(device.draw_mesh(cube, transform_trs({x, 0.0F, 0.0F}), hashed).ok());
            }
        };
        const auto [other, other_counts] = render_with_mode(device, 96, scene, true, draw_hashed);
        const auto [other_ref, other_scalar] =
            render_with_mode(device, 96, scene, false, draw_hashed);
        CHECK(other_counts.camera_instances_drawn == 2);
        CHECK(other_scalar.camera_scalar_draws == 2);
        CHECK(max_pixel_diff(other, other_ref) <= 1);
    }
}

void check_live_instancing(const char* driver) {
    CAPTURE(driver);
    auto device = slash::test::gl_device(driver);
    if (device == nullptr) {
        return;
    }
    const GlInstancingStateGuard guard;

    std::vector<std::uint32_t> cube_indices;
    const std::vector<Vertex3D> cube_verts = make_cube_mesh(cube_indices);
    auto cube = device->create_mesh(cube_verts, cube_indices);
    REQUIRE(cube.ok());

    const TextureId checker_a =
        make_checker_texture(*device, {235, 90, 60, 255}, {250, 230, 170, 255});
    const TextureId checker_b =
        make_checker_texture(*device, {60, 130, 235, 255}, {210, 240, 255, 255});

    std::vector<std::uint32_t> quad_indices;
    const std::vector<Vertex3D> quad_verts = make_quad_mesh(quad_indices);
    auto quad = device->create_mesh(quad_verts, quad_indices);
    REQUIRE(quad.ok());

    const Scene3D scene = basic_scene();

    check_instance_runs(*device, scene, cube.value(), checker_a, cube_verts, cube_indices);
    check_material_runs(*device, scene, cube.value(), quad.value(), checker_a, checker_b);
    check_instanced_passes(*device, scene, cube.value(), quad.value(), checker_a);

    device->destroy_mesh(quad.value());
    device->destroy_mesh(cube.value());
    device->destroy_texture(checker_b);
    device->destroy_texture(checker_a);
}

}

TEST_CASE("gl instancing matches scalar reference and dispatches instanced draws on live OpenGL") {
    check_live_instancing("opengl");
}

TEST_CASE("gl instancing matches scalar reference and dispatches instanced draws on OpenGL ES") {
    check_live_instancing("opengl_es");
}
#endif
#endif
