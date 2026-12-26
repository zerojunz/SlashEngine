
#include "../engine/render/src/mesh_cull.hpp"
#include "../engine/render/src/persistent_scene.hpp"
#include "devices.hpp"

#include "slash/core/bits.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/particles3d.hpp"
#ifndef __EMSCRIPTEN__
#include "slash/shader_compiler/shader_compiler.hpp"
#endif

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <vector>

namespace render = slash::render;
using render::Image;
using render::Mat4;
using render::MeshId;
using render::RenderDevice;
using render::Vertex3D;
using render::detail::Float3;

namespace {

std::uint32_t word(float value) {
    return slash::bit_cast<std::uint32_t>(value);
}

Mat4 translation(float x, float y, float z) {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
}

Mat4 view_projection() {
    return render::multiply(
        render::perspective(60.0F, 1.0F, 0.1F, 100.0F),
        render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}));
}

bool shows(float x, float y, float z, float half = 0.5F) {
    return render::detail::box_in_view(render::multiply(view_projection(), translation(x, y, z)),
                                       {-half, -half, -half}, {half, half, half});
}

std::vector<Vertex3D> square() {
    std::vector<Vertex3D> out;
    for (const auto& [x, y] : std::array<std::array<float, 2>, 4>{
             {{-0.5F, -0.5F}, {0.5F, -0.5F}, {-0.5F, 0.5F}, {0.5F, 0.5F}}}) {
        out.push_back({.position = {x, y, 0.0F},
                       .normal = {0.0F, 0.0F, 1.0F},
                       .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                       .uv = {x + 0.5F, 0.5F - y},
                       .rgba = {255, 255, 255, 255}});
    }
    return out;
}

const std::vector<std::uint32_t> kSquareIndices{0, 2, 1, 1, 2, 3};

Image draw(RenderDevice& device, MeshId mesh, std::span<const Float3> places,
           bool one_material = false) {
    auto target = device.create_texture({.width = 48, .height = 48, .render_target = true});
    REQUIRE(target.ok());
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    scene.ambient = {0.3F, 0.3F, 0.3F};
    scene.lights = {{.type = render::LightType::Directional,
                     .color = {1.0F, 1.0F, 1.0F},
                     .direction = {0.0F, 0.0F, -1.0F}}};
    REQUIRE(
        device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    float hue = 0.2F;
    for (const Float3& at : places) {
        CHECK(device
                  .draw_mesh(mesh, translation(at[0], at[1], at[2]),
                             {.albedo = {0.9F, hue, 0.3F, 1.0F},
                              .roughness = 0.6F,
                              .cull = render::CullMode::Disabled})
                  .ok());
        if (!one_material) {
            hue += 0.15F;
        }
    }
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    device.destroy_texture(target.value());
    return image.value();
}

int differing(const Image& a, const Image& b) {
    REQUIRE(a.pixels.size() == b.pixels.size());
    int count = 0;
    for (std::size_t at = 0; at < a.pixels.size(); at += 4) {
        for (std::size_t c = 0; c < 4; ++c) {
            if (std::abs(int{a.pixels.at(at + c)} - int{b.pixels.at(at + c)}) > 2) {
                ++count;
                break;
            }
        }
    }
    return count;
}

int lit(const Image& image) {
    int count = 0;
    for (std::size_t at = 0; at < image.pixels.size(); at += 4) {
        if (image.pixels.at(at) > 4 || image.pixels.at(at + 1) > 4 || image.pixels.at(at + 2) > 4) {
            ++count;
        }
    }
    return count;
}

}

TEST_CASE("a box is out of view only when all its corners are past one edge") {
    CHECK(shows(0.0F, 0.0F, 0.0F));
    CHECK(shows(-2.6F, 0.0F, 0.0F));
    CHECK(shows(0.0F, 2.6F, 0.0F));
    CHECK_FALSE(shows(-3.5F, 0.0F, 0.0F));
    CHECK_FALSE(shows(3.5F, 0.0F, 0.0F));
    CHECK_FALSE(shows(0.0F, -3.5F, 0.0F));
    CHECK_FALSE(shows(0.0F, 3.5F, 0.0F));
    CHECK_FALSE(shows(0.0F, 0.0F, 8.0F));
    CHECK_FALSE(shows(0.0F, 0.0F, 3.95F, 0.01F));
    CHECK(shows(0.0F, 0.0F, 3.0F));
    CHECK(shows(0.0F, 0.0F, -900.0F));
    CHECK(shows(2.7F, 2.7F, 0.0F));
    CHECK(shows(0.0F, 0.0F, 4.0F, 2.0F));
}

TEST_CASE("the margin keeps boxes just past an edge, as jitter and rounding move them") {
    const float edge = 4.0F * std::numbers::inv_sqrt3_v<float>;
    const Mat4 clip = view_projection();
    CHECK(
        render::detail::box_in_view(clip, {edge + 0.02F, -0.5F, 0.0F}, {edge + 1.0F, 0.5F, 0.0F}));
    CHECK_FALSE(
        render::detail::box_in_view(clip, {edge + 0.1F, -0.5F, 0.0F}, {edge + 1.0F, 0.5F, 0.0F}));
}

TEST_CASE("a box turned inside out is never culled") {
    const Mat4 far_away = render::multiply(view_projection(), translation(50.0F, 0.0F, 0.0F));
    CHECK_FALSE(render::detail::box_in_view(far_away, {-1, -1, -1}, {1, 1, 1}));
    CHECK(render::detail::box_in_view(far_away, {1, 1, 1}, {-1, -1, -1}));
    CHECK(render::detail::box_in_view(far_away, {-1, 1, -1}, {1, -1, 1}));
}

std::vector<Vertex3D> cube() {
    struct Face {
        std::array<float, 3> normal;
        std::array<float, 3> right;
        std::array<float, 3> up;
    };
    constexpr std::array<Face, 6> kFaces{{
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
        {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
        {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
        {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
    }};
    std::vector<Vertex3D> out;
    for (const Face& face : kFaces) {
        for (const auto& [sx, sy] : std::array<std::array<float, 2>, 4>{
                 {{-0.5F, -0.5F}, {0.5F, -0.5F}, {-0.5F, 0.5F}, {0.5F, 0.5F}}}) {
            out.push_back(
                {.position = {(face.normal[0] * 0.5F) + (face.right[0] * sx) + (face.up[0] * sy),
                              (face.normal[1] * 0.5F) + (face.right[1] * sx) + (face.up[1] * sy),
                              (face.normal[2] * 0.5F) + (face.right[2] * sx) + (face.up[2] * sy)},
                 .normal = face.normal,
                 .tangent = {face.right[0], face.right[1], face.right[2], 1.0F},
                 .uv = {sx + 0.5F, 0.5F - sy},
                 .rgba = {255, 255, 255, 255}});
        }
    }
    return out;
}

std::vector<std::uint32_t> cube_indices() {
    std::vector<std::uint32_t> out;
    for (std::uint32_t face = 0; face < 6; ++face) {
        const std::uint32_t b = face * 4;
        for (const std::uint32_t idx : {b + 0, b + 2, b + 1, b + 1, b + 2, b + 3}) {
            out.push_back(idx);
        }
    }
    return out;
}

Mat4 floor_transform() {
    return {12, 0, 0, 0, 0, 0, -12, 0, 0, 1, 0, 0, 0, 0, 0, 1};
}

Mat4 scale_translate(float sx, float sy, float sz, float x, float y, float z) {
    return {sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, sz, 0, x, y, z, 1};
}

std::vector<std::uint8_t> cutout_pixels() {
    std::vector<std::uint8_t> out(4 * 4 * 4, 255);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const bool hole = (x == 1 || x == 2) && (y == 1 || y == 2);
            out.at(((static_cast<std::size_t>(y) * 4) + static_cast<std::size_t>(x)) * 4 + 3) =
                hole ? 0 : 255;
        }
    }
    return out;
}

TEST_CASE("a draw's record is its model matrix, its box, its lod bias and its lod flags") {
    std::vector<std::uint32_t> records;
    const Mat4 transform = translation(1.0F, 2.0F, 3.0F);
    render::detail::push_cull_record(records, transform, {.low = {-1, -2, -3}, .high = {4, 5, 6}},
                                     1.5F, 2U, false);
    REQUIRE(records.size() == render::detail::kCullRecordWords);
    for (std::size_t k = 0; k < 16; ++k) {
        CHECK(records.at(k) == word(transform.at(k)));
    }
    CHECK(records.at(16) == word(-1.0F));
    CHECK(records.at(18) == word(-3.0F));
    CHECK(records.at(19) == word(4.0F));
    CHECK(records.at(21) == word(6.0F));
    CHECK(records.at(22) == word(1.5F));
    CHECK(records.at(23) == 2U);

    render::detail::push_cull_record(records, transform, {.low = {-1, -2, -3}, .high = {4, 5, 6}},
                                     0.75F, render::kAutoLod, true);
    REQUIRE(records.size() == 2 * render::detail::kCullRecordWords);
    CHECK(records.at(24 + 16) == word(-1.0F));
    CHECK(records.at(24 + 19) == word(4.0F));
    CHECK(records.at(24 + 22) == word(0.75F));
    CHECK(records.at(24 + 23) ==
          (render::detail::kCullRecordKeepBit | render::detail::kCullRecordAutoLod));
}

TEST_CASE("culling lists each run's draws in view and gives it as many instances") {
    std::vector<std::uint32_t> records;
    const render::detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    render::detail::push_cull_record(records, translation(0, 0, 0), unit, 1.0F, 0U, false);
    render::detail::push_cull_record(records, translation(9, 0, 0), unit, 1.0F, 0U, false);
    render::detail::push_cull_record(records, translation(9, 0, 0), unit, 1.0F, 0U, false);
    render::detail::push_cull_record(records, translation(0, 9, 0), unit, 1.0F, 0U, true);
    std::vector<std::uint32_t> frame_data;
    render::detail::push_cull_pass(frame_data, view_projection(), false);
    render::detail::push_cull_lod_entry(frame_data, {.first = 6, .count = 30}, 0.0F);
    render::detail::push_cull_lod_entry(frame_data, {.first = 36, .count = 12}, 0.0F);
    const std::vector<std::size_t> order{3, 2, 0, 1};
    const std::vector<std::uint32_t> active_slots{0, 1, 2, 3};
    const std::vector<std::array<std::uint32_t, 2>> meta{{0U, 1U}, {1U, 1U}, {0U, 1U}, {0U, 1U}};
    std::vector<render::detail::CullRun> runs = render::detail::cull_runs(
        std::span<const std::size_t>(order),
        [](std::size_t a, std::size_t b) { return (a == 1) == (b == 1); });
    REQUIRE(runs.size() == 2);
    runs[0].lod_offset = 0U;
    runs[0].lod_count = 1U;
    runs[0].arg_offset = 0U;
    runs[0].list_offset = 0U;
    runs[1].lod_offset = 1U;
    runs[1].lod_count = 1U;
    runs[1].arg_offset = 1U;
    runs[1].list_offset = 3U;
    CHECK(runs[0].first == 0);
    CHECK(runs[0].count == 3);
    CHECK(runs[0].pass == 0);
    CHECK(runs[1].first == 3);
    CHECK(runs[1].count == 1);
    render::detail::push_cull_runs(frame_data, runs, active_slots, meta, order);
    const render::detail::CullUniforms uniforms{
        .counts = {4U, 2U, 1U, 0U}, .offsets = {2U, 2U, 0U, 0U}, .camera = {}};
    const std::vector<std::uint32_t> out =
        render::detail::cull_meshes(records, frame_data, uniforms, 4U);
    REQUIRE(out.size() == render::detail::cull_output_words(4, 1, 2, 4));
    CHECK(std::vector<std::uint32_t>(out.begin(), out.begin() + 10) ==
          std::vector<std::uint32_t>{30, 2, 6, 0, 0, 12, 0, 36, 0, 0});
    CHECK(std::vector<std::uint32_t>(out.begin() + 10, out.begin() + 14) ==
          std::vector<std::uint32_t>{1, 0, 0, 1});
    CHECK(out.at(render::detail::cull_list_at(4, 1, 2)) == 3);
    CHECK(out.at(render::detail::cull_list_at(4, 1, 2) + 1) == 0);
    const std::vector<std::uint32_t> kept =
        render::detail::cull_meshes(records, frame_data, uniforms, 4U, true);
    CHECK(kept.at(1) == 3);
    CHECK(kept.at(6) == 1);
    CHECK(kept.at(render::detail::cull_list_at(4, 1, 2) + 1) == 2);
    CHECK(render::detail::cull_runs(std::span<const std::size_t>(), [](auto, auto) {
              return true;
          }).empty());
}

TEST_CASE("multi-pass culling applies camera margin and near plane while shadow passes omit both") {
    const float edge = 4.0F * std::numbers::inv_sqrt3_v<float>;
    const render::detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    const Mat4 vp = view_projection();
    CHECK(render::detail::box_in_view(vp, {edge + 0.02F, -0.5F, 0.0F}, {edge + 1.0F, 0.5F, 0.0F},
                                      false));
    CHECK_FALSE(render::detail::box_in_view(vp, {edge + 0.02F, -0.5F, 0.0F},
                                            {edge + 1.0F, 0.5F, 0.0F}, true));
    const Mat4 behind_near = render::multiply(vp, translation(0.0F, 0.0F, 3.95F));
    CHECK_FALSE(render::detail::box_in_view(behind_near, {-0.01F, -0.01F, -0.01F},
                                            {0.01F, 0.01F, 0.01F}, false));
    CHECK(render::detail::box_in_view(behind_near, {-0.01F, -0.01F, -0.01F}, {0.01F, 0.01F, 0.01F},
                                      true));
    const Mat4 past_far = render::multiply(vp, translation(0.0F, 0.0F, -120.0F));
    CHECK(render::detail::box_in_view(past_far, {-0.5F, -0.5F, -0.5F}, {0.5F, 0.5F, 0.5F}, false));
    CHECK_FALSE(
        render::detail::box_in_view(past_far, {-0.5F, -0.5F, -0.5F}, {0.5F, 0.5F, 0.5F}, true));
    const Mat4 far_away = render::multiply(vp, translation(80.0F, 0.0F, 0.0F));
    CHECK(render::detail::box_in_view(far_away, {1.0F, 1.0F, 1.0F}, {-1.0F, -1.0F, -1.0F}, true));

    std::vector<std::uint32_t> records;
    render::detail::push_cull_record(
        records, translation(0.0F, 0.0F, 3.95F),
        {.low = {-0.01F, -0.01F, -0.01F}, .high = {0.01F, 0.01F, 0.01F}}, 1.0F, 0U, false);
    render::detail::push_cull_record(records, translation(edge + 0.5F, 0.0F, 0.0F),
                                     {.low = {-0.48F, -0.5F, 0.0F}, .high = {0.5F, 0.5F, 0.0F}},
                                     1.0F, 0U, false);
    render::detail::push_cull_record(records, translation(0.0F, 0.0F, 0.0F), unit, 1.0F, 0U, false);
    std::vector<std::uint32_t> frame_data;
    render::detail::push_cull_pass(frame_data, vp, false);
    render::detail::push_cull_pass(frame_data, vp, true);
    render::detail::push_cull_lod_entry(frame_data, {.first = 0, .count = 6}, 0.0F);
    const std::vector<std::size_t> order{0, 1, 2, 0, 1, 2};
    const std::vector<std::uint32_t> active_slots{0, 1, 2};
    const std::vector<std::array<std::uint32_t, 2>> meta{{0U, 1U}, {0U, 1U}, {0U, 1U}};
    const std::vector<render::detail::CullRun> runs{
        {.first = 0,
         .count = 3,
         .pass = 0,
         .lod_offset = 0,
         .lod_count = 1,
         .arg_offset = 0,
         .list_offset = 0},
        {.first = 3,
         .count = 3,
         .pass = 1,
         .lod_offset = 0,
         .lod_count = 1,
         .arg_offset = 1,
         .list_offset = 3},
        {.first = 6,
         .count = 0,
         .pass = 1,
         .lod_offset = 0,
         .lod_count = 1,
         .arg_offset = 2,
         .list_offset = 6},
    };
    render::detail::push_cull_runs(frame_data, runs, active_slots, meta, order);
    const render::detail::CullUniforms uniforms{
        .counts = {3U, 3U, 2U, 0U}, .offsets = {1U, 3U, 0U, 0U}, .camera = {}};
    const std::vector<std::uint32_t> out =
        render::detail::cull_meshes(records, frame_data, uniforms, 6U);
    REQUIRE(out.size() == render::detail::cull_output_words(3, 2, 3, 6));
    const std::uint32_t flags = render::detail::cull_flags_at(3);
    CHECK(out.at(flags + 0) == 0);
    CHECK(out.at(flags + 1) == 1);
    CHECK(out.at(flags + 2) == 1);
    CHECK(out.at(flags + 3) == 1);
    CHECK(out.at(flags + 4) == 0);
    CHECK(out.at(flags + 5) == 1);
    CHECK(out.at(1) == 2);
    CHECK(out.at(6) == 2);
    CHECK(out.at(10) == 6);
    CHECK(out.at(11) == 0);
    const std::uint32_t list = render::detail::cull_list_at(3, 2, 3);
    CHECK(out.at(list + 0) == 1);
    CHECK(out.at(list + 1) == 2);
    CHECK(out.at(list + 3) == 0);
    CHECK(out.at(list + 4) == 2);
}

TEST_CASE("multi-pass shadow culling matches shadow_pass_draws across directional spot and omni") {
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 4.0F, 8.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 50.0F);
    render::Light3D dir;
    dir.type = render::LightType::Directional;
    dir.direction = {0.3F, -1.0F, -0.2F};
    dir.shadow = true;
    dir.shadow_mode = render::DirectionalShadowMode::Parallel4Splits;
    render::Light3D spot;
    spot.type = render::LightType::Spot;
    spot.position = {-2.0F, 5.0F, 2.0F};
    spot.direction = {0.2F, -1.0F, -0.2F};
    spot.range = 12.0F;
    spot.spot_angle = 40.0F;
    spot.shadow = true;
    render::Light3D omni;
    omni.type = render::LightType::Omni;
    omni.position = {3.0F, 3.0F, 0.0F};
    omni.range = 8.0F;
    omni.shadow = true;
    scene.lights = {dir, spot, omni};
    const render::detail::ShadowPlan plan = render::detail::plan_shadows(scene, 1024);
    REQUIRE(plan.passes.size() >= 11);

    const render::detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    std::vector<render::detail::MeshDraw> draws;
    for (const Float3& at :
         {Float3{0, 1, 0}, Float3{-2, 1, 1}, Float3{3, 1, 0}, Float3{100, 1, 0}, Float3{0, 1, -25},
          Float3{0, 200, 0}, Float3{-4, 1, -4}, Float3{2, 0.5F, 2}}) {
        render::detail::MeshDraw draw;
        draw.transform = translation(at[0], at[1], at[2]);
        draws.push_back(draw);
    }
    std::vector<std::uint32_t> records;
    std::vector<std::uint32_t> active_slots;
    std::vector<std::array<std::uint32_t, 2>> meta;
    for (std::size_t i = 0; i < draws.size(); ++i) {
        render::detail::push_cull_record(records, draws[i].transform, unit, 1.0F, 0U, false);
        active_slots.push_back(static_cast<std::uint32_t>(i));
        meta.push_back({0U, 1U});
    }
    std::vector<std::uint32_t> frame_data;
    render::detail::push_cull_pass(frame_data, render::multiply(scene.projection, scene.camera),
                                   false);
    for (const render::detail::ShadowPass& pass : plan.passes) {
        render::detail::push_cull_pass(
            frame_data, render::multiply(pass.uniforms.projection, pass.uniforms.view), true);
    }
    render::detail::push_cull_lod_entry(frame_data, {.first = 0, .count = 36}, 0.0F);
    const auto num_draws = static_cast<std::uint32_t>(draws.size());
    const auto num_passes = static_cast<std::uint32_t>(1 + plan.passes.size());
    std::vector<std::size_t> order;
    std::vector<render::detail::CullRun> runs;
    for (std::uint32_t p = 0; p < num_passes; ++p) {
        const auto first = static_cast<std::uint32_t>(order.size());
        for (std::uint32_t i = 0; i < num_draws; ++i) {
            order.push_back(i);
        }
        runs.push_back({.first = first,
                        .count = num_draws,
                        .pass = p,
                        .lod_offset = 0U,
                        .lod_count = 1U,
                        .arg_offset = p,
                        .list_offset = first});
    }
    render::detail::push_cull_runs(frame_data, runs, active_slots, meta, order);
    const auto num_runs = static_cast<std::uint32_t>(runs.size());
    const render::detail::CullUniforms uniforms{.counts = {num_draws, num_runs, num_passes, 0U},
                                                .offsets = {1U, num_runs, 0U, 0U},
                                                .camera = {}};
    const std::vector<std::uint32_t> out = render::detail::cull_meshes(
        records, frame_data, uniforms, static_cast<std::uint32_t>(order.size()));
    const std::uint32_t flags = render::detail::cull_flags_at(num_runs);
    for (std::size_t s = 0; s < plan.passes.size(); ++s) {
        const std::uint32_t p = static_cast<std::uint32_t>(1 + s);
        for (std::uint32_t i = 0; i < num_draws; ++i) {
            const bool gpu = out.at(flags + (p * num_draws) + i) != 0;
            const bool cpu = render::detail::shadow_pass_draws(plan.passes[s], draws[i], unit);
            CHECK(gpu == cpu);
        }
    }
}

TEST_CASE("an Instance is fourteen float4s, as mesh_instanced.hlsl reads them") {
    std::vector<render::detail::MeshInstanceUniforms> instances;
    render::detail::push_instance(instances, translation(1, 2, 3), {}, translation(4, 5, 6));
    REQUIRE(instances.size() == 1);
    const auto* floats = reinterpret_cast<const float*>(instances.data());
    CHECK(floats[12] == 1.0F);
    CHECK(floats[14] == 3.0F);
    CHECK(floats[(10 * 4) + 12] == 4.0F);
    CHECK(floats[(10 * 4) + 14] == 6.0F);
}

TEST_CASE("opaque draws go by depth layer, then mesh, so a layer's draws of a mesh are runs") {
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 160.0F);
    std::vector<render::detail::MeshDraw> draws;
    const auto add = [&](std::uint32_t mesh, float z, bool blended = false) {
        render::detail::MeshDraw draw;
        draw.mesh = static_cast<MeshId>(mesh);
        draw.transform = translation(0.0F, 0.0F, -z);
        if (blended) {
            draw.material.transparency = render::Transparency::Alpha;
        }
        draws.push_back(draw);
    };
    add(2, 1.0F);
    add(1, 2.0F);
    add(2, 3.0F);
    add(1, 4.0F);
    add(1, 50.0F);
    add(1, 0.5F, true);
    add(2, 5.0F, true);
    const render::detail::Bounds point{};
    const std::vector<std::size_t> order =
        render::detail::mesh_draw_order(std::span<const render::detail::MeshDraw>(draws), scene,
                                        [&](std::size_t) { return point; });
    CHECK(order == std::vector<std::size_t>{1, 3, 0, 2, 4, 6, 5});
}

TEST_CASE("a culling dispatch runs a thread a draw, 64 to a group") {
    using render::detail::cull_dispatch_fits;
    using render::detail::cull_groups;
    CHECK(cull_groups(1) == 1);
    CHECK(cull_groups(64) == 1);
    CHECK(cull_groups(65) == 2);
    CHECK(cull_groups(1000) == 16);
    CHECK(cull_groups(UINT32_MAX) == 67108864U);
    CHECK(cull_dispatch_fits(12000, 365, 1000, 1000, 12000 * 365));
    CHECK_FALSE(cull_dispatch_fits(100, render::detail::kCullMaxGroups + 1U, 100, 100, 100));
    CHECK_FALSE(cull_dispatch_fits((render::detail::kCullMaxGroups * 64U) + 1U, 1, 1, 1, 1));
    CHECK_FALSE(cull_dispatch_fits(1, 1, (render::detail::kCullMaxGroups * 64U) + 1U, 1, 1));
    CHECK_FALSE(cull_dispatch_fits(1000000U, 2000U, 1, 1, 1));
    CHECK_FALSE(cull_dispatch_fits(1, 1, 1, 1, 1, (std::size_t{UINT32_MAX} / 4U) + 1U));
}

TEST_CASE("the inactive occlusion binding must be distinct from every cull argument") {
    std::array<int, 5> handles{};
    const auto valid = [&](int* pyramid) {
        return render::detail::valid_cull_pyramid_binding(pyramid, &handles[0], &handles[1],
                                                          &handles[2], &handles[3]);
    };
    CHECK_FALSE(valid(nullptr));
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK_FALSE(valid(&handles[i]));
    }
    CHECK(valid(&handles[4]));
}

TEST_CASE("ordinary HZB eligibility excludes transparent, special shadow and custom draws") {
    render::Scene3D scene;
    render::detail::MeshDraw mesh;
    const auto eligible = [&] { return render::detail::ordinary_hzb_eligible(scene, mesh, false); };
    CHECK(eligible());
    CHECK_FALSE(render::detail::ordinary_hzb_eligible(scene, mesh, true));
    mesh.material.transparency = render::Transparency::Alpha;
    CHECK_FALSE(eligible());
    mesh.material.transparency = render::Transparency::AlphaScissor;
    CHECK(eligible());
    mesh.material.transparency = render::Transparency::Disabled;
    for (const auto shadow :
         {render::ShadowCasting::DoubleSided, render::ShadowCasting::ShadowsOnly}) {
        mesh.shadows = shadow;
        CHECK_FALSE(eligible());
    }
    mesh.shadows = render::ShadowCasting::Off;
    CHECK(eligible());
    mesh.material.shader = static_cast<render::ShaderId>(1U);
    CHECK_FALSE(eligible());
    mesh.material.shader = render::ShaderId::None;
    scene.camera_layer_mask = 2;
    CHECK_FALSE(eligible());
    scene.camera_layer_mask = 1;
    scene.mesh_passes.emplace_back();
    CHECK_FALSE(eligible());
    scene.mesh_passes.front().layer_mask = 2;
    CHECK(eligible());
}

#ifdef SLASH_RENDER_TEST_HOOKS
TEST_CASE("a failed mesh culling setup aborts the frame and retries with fresh draw commands") {
    auto device = slash::test::gpu_device();
    if (!device) {
        return;
    }
    const auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
    REQUIRE(target.ok());
    const auto mesh = device->create_mesh(square(), kSquareIndices);
    REQUIRE(mesh.ok());
    render::Scene3D scene;
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    const auto frame = [&](bool reject) {
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        REQUIRE(device
                    ->draw_mesh(mesh.value(), translation(0, 0, -3),
                                {.albedo = {0.9F, 0.4F, 0.2F, 1},
                                 .unshaded = true,
                                 .cull = render::CullMode::Disabled})
                    .ok());
        render::detail::reject_next_mesh_cull = reject;
        auto ended = device->end_frame();
        render::detail::reject_next_mesh_cull = false;
        return ended;
    };
    const auto failed = frame(true);
    REQUIRE_FALSE(failed.ok());
    CHECK(failed.error().message == "rejected mesh culling setup");
    REQUIRE(frame(false).ok());
    const auto retry = device->read_texture(target.value());
    REQUIRE_MESSAGE(retry.ok(), (retry.ok() ? "" : retry.error().message));
    CHECK(lit(retry.value()) > 100);
    REQUIRE(frame(false).ok());
    const auto warm = device->read_texture(target.value());
    REQUIRE(warm.ok());
    CHECK(warm.value().pixels == retry.value().pixels);
    device->destroy_mesh(mesh.value());
    device->destroy_texture(target.value());
}
#endif

TEST_CASE("every device draws the meshes culling leaves as the software device does") {
    const std::vector<Vertex3D> vertices = square();
    const std::vector<Float3> places{{0.0F, 0.0F, 0.0F}, {-2.4F, 0.3F, 0.0F}, {0.6F, 2.4F, -0.5F},
                                     {3.4F, 0.0F, 0.0F}, {0.0F, -3.4F, 0.0F}, {0.0F, 0.0F, 6.0F},
                                     {0.0F, 0.0F, 3.99F}};
    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::drawing_devices();
    REQUIRE(!devices.empty());
    std::optional<Image> expected;
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        auto mesh = device->create_mesh(vertices, kSquareIndices);
        REQUIRE(mesh.ok());
        const Image image = draw(*device, mesh.value(), places);
        if (!expected) {
            expected = image;
            CHECK(lit(image) > 100);
            const std::vector<Float3> shown(places.begin(), places.begin() + 3);
            CHECK(differing(image, draw(*device, mesh.value(), shown)) == 0);
        } else {
            CHECK(differing(image, *expected) <= 8);
        }
        device->destroy_mesh(mesh.value());
    }
}

TEST_CASE("the software and OpenGL devices count the mesh draws they leave out of view") {
    const std::vector<Vertex3D> vertices = square();
    const std::vector<Float3> places{{0.0F, 0.0F, 0.0F},  {-2.4F, 0.3F, 0.0F}, {3.4F, 0.0F, 0.0F},
                                     {0.0F, -3.4F, 0.0F}, {0.0F, 0.0F, 6.0F},  {9.0F, 9.0F, 0.0F}};
    bool counted = false;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const render::Backend backend = device->backend();
        if (backend != render::Backend::Software && backend != render::Backend::OpenGl &&
            backend != render::Backend::OpenGlEs) {
            continue;
        }
        counted = true;
        auto mesh = device->create_mesh(vertices, kSquareIndices);
        REQUIRE(mesh.ok());
        const std::uint64_t before = device->stats().meshes_culled;
        (void)draw(*device, mesh.value(), places);
        CHECK(device->stats().meshes_culled - before == 4);
        device->destroy_mesh(mesh.value());
    }
    CHECK(counted);
}

TEST_CASE("the software and OpenGL devices don't count out-of-view draws that only cast shadows") {
    const std::vector<Vertex3D> vertices = square();
    bool counted = false;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const render::Backend backend = device->backend();
        if (backend != render::Backend::Software && backend != render::Backend::OpenGl &&
            backend != render::Backend::OpenGlEs) {
            continue;
        }
        counted = true;
        auto mesh = device->create_mesh(vertices, kSquareIndices);
        REQUIRE(mesh.ok());
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        REQUIRE(target.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        const std::uint64_t before = device->stats().meshes_culled;
        CHECK(device
                  ->draw_mesh(mesh.value(), translation(9.0F, 9.0F, 0.0F), {}, 1,
                              render::ShadowCasting::ShadowsOnly)
                  .ok());
        CHECK(device->draw_mesh(mesh.value(), translation(-9.0F, 9.0F, 0.0F), {}).ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().meshes_culled - before == 1);
        device->destroy_texture(target.value());
        device->destroy_mesh(mesh.value());
    }
    CHECK(counted);
}

TEST_CASE("devices that cull on the GPU leave out a mesh whose box is out of view") {
    const std::vector<Vertex3D> vertices = square();
    std::vector<render::SkinWeights> weights(vertices.size());
    for (render::SkinWeights& w : weights) {
        w.joints = {0, 0, 0, 0, 0, 0, 0, 0};
        w.weights = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
    }
    const std::vector<render::SkinJoint> joints{render::SkinJoint{}};
    const std::vector<Float3> center{{0.0F, 0.0F, 0.0F}};
    render::ParticleProcess3D process;
    process.gravity = {0.0F, 0.0F, 0.0F};
    render::ParticleStep3D step;
    step.delta = 1.0F / 60.0F;
    step.system_phase = step.delta;
    step.lifetime = 1.0F;
    step.explosiveness = 1.0F;
    step.time = step.delta;
    step.seed = 7;
    step.clear = true;
    bool culled_any = false;
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (!device->gpu_culling()) {
            continue;
        }
        culled_any = true;
        {
            auto system = device->create_particles_3d(1);
            REQUIRE(system.ok());
            REQUIRE(device->process_particles_3d(system.value(), process, {&step, 1}).ok());
            auto mesh = device->create_mesh(std::vector<Vertex3D>(vertices.size()), kSquareIndices);
            REQUIRE(mesh.ok());
            render::ParticleMeshDraw3D in_view;
            in_view.box_low = {-0.5F, -0.5F, -0.1F};
            in_view.box_high = {0.5F, 0.5F, 0.1F};
            REQUIRE(
                device->fill_particle_mesh(system.value(), mesh.value(), vertices, in_view).ok());
            CHECK(lit(draw(*device, mesh.value(), center)) > 50);
            render::ParticleMeshDraw3D out_of_view;
            out_of_view.box_low = {20.0F, -0.5F, -0.1F};
            out_of_view.box_high = {21.0F, 0.5F, 0.1F};
            REQUIRE(device->fill_particle_mesh(system.value(), mesh.value(), vertices, out_of_view)
                        .ok());
            CHECK(lit(draw(*device, mesh.value(), center)) == 0);
            device->destroy_mesh(mesh.value());
            device->destroy_particles_3d(system.value());
        }
        auto skin = device->create_skin({.vertices = vertices, .weights = weights});
        REQUIRE(skin.ok());
        auto mesh = device->create_mesh(vertices, kSquareIndices);
        REQUIRE(mesh.ok());
        REQUIRE(device
                    ->skin_mesh(mesh.value(), skin.value(), joints, {}, {-0.5F, -0.5F, -0.1F},
                                {0.5F, 0.5F, 0.1F})
                    .ok());
        CHECK(lit(draw(*device, mesh.value(), center)) > 50);
        REQUIRE(device
                    ->skin_mesh(mesh.value(), skin.value(), joints, {}, {20.0F, -0.5F, -0.1F},
                                {21.0F, 0.5F, 0.1F})
                    .ok());
        CHECK(lit(draw(*device, mesh.value(), center)) == 0);
        device->destroy_mesh(mesh.value());
        device->destroy_skin(skin.value());
    }
    if (!culled_any) {
        MESSAGE("no device here culls on the GPU, so GPU culling isn't checked");
    }
}

TEST_CASE("every device draws a run of one mesh's instances as the software device does") {
    const std::vector<Vertex3D> vertices = square();
    std::vector<Float3> places;
    for (int row = 0; row < 12; ++row) {
        for (int column = 0; column < 12; ++column) {
            places.push_back({(static_cast<float>(column) * 0.6F) - 3.3F,
                              (static_cast<float>(row) * 0.6F) - 3.3F,
                              -static_cast<float>((row + column) % 3)});
        }
    }
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto mesh = device->create_mesh(vertices, kSquareIndices);
        REQUIRE(mesh.ok());
        const Image image = draw(*device, mesh.value(), places, true);
        if (!expected) {
            expected = image;
            CHECK(lit(image) > 1000);
        } else {
            CHECK(differing(image, *expected) <= 24);
        }
        device->destroy_mesh(mesh.value());
    }
}

TEST_CASE(
    "every device draws cascaded spot omni and instanced shadows as the software device does") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const std::vector<Vertex3D> quad_verts = square();
    const std::vector<std::uint8_t> hole_tex = cutout_pixels();

    const auto render_scene = [&](RenderDevice& device, const render::Scene3D& scene,
                                  bool include_casters) {
        auto target = device.create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(target.ok());
        auto cube_mesh = device.create_mesh(cube_verts, cube_tris);
        auto quad_mesh = device.create_mesh(quad_verts, kSquareIndices);
        auto cutout = device.create_texture(
            {.width = 4, .height = 4, .filter = render::Filter::Nearest}, hole_tex);
        REQUIRE(cube_mesh.ok());
        REQUIRE(quad_mesh.ok());
        REQUIRE(cutout.ok());
        REQUIRE(
            device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device
                  .draw_mesh(quad_mesh.value(), floor_transform(),
                             {.albedo = {0.8F, 0.8F, 0.8F, 1.0F}, .roughness = 0.8F}, 1,
                             render::ShadowCasting::Off)
                  .ok());
        if (include_casters) {
            for (int i = 0; i < 6; ++i) {
                const float x = -2.5F + (static_cast<float>(i) * 1.0F);
                const float z = (i % 2 == 0) ? -1.0F : 0.8F;
                CHECK(device
                          .draw_mesh(cube_mesh.value(),
                                     scale_translate(0.55F, 1.2F, 0.55F, x, 0.6F, z),
                                     {.albedo = {0.2F + (0.12F * static_cast<float>(i)), 0.35F,
                                                 0.7F - (0.08F * static_cast<float>(i)), 1.0F},
                                      .roughness = 0.6F})
                          .ok());
            }
            CHECK(device
                      .draw_mesh(cube_mesh.value(), translation(150.0F, 1.0F, 0.0F),
                                 {.albedo = {0.9F, 0.1F, 0.1F, 1.0F}})
                      .ok());
            CHECK(device
                      .draw_mesh(quad_mesh.value(),
                                 scale_translate(1.4F, 1.4F, 1.0F, -1.2F, 1.1F, 2.0F),
                                 {.albedo = {0.9F, 0.9F, 0.2F, 1.0F},
                                  .albedo_texture = {.texture = cutout.value(), .repeat = false},
                                  .transparency = render::Transparency::AlphaScissor,
                                  .alpha_scissor_threshold = 0.5F,
                                  .cull = render::CullMode::Disabled},
                                 1, render::ShadowCasting::DoubleSided)
                      .ok());
            CHECK(device
                      .draw_mesh(cube_mesh.value(),
                                 scale_translate(0.8F, 1.0F, 0.8F, 1.4F, 0.8F, 1.8F),
                                 {.albedo = {0.4F, 0.9F, 0.4F, 1.0F},
                                  .transparency = render::Transparency::AlphaHash,
                                  .alpha_hash_scale = 1.0F},
                                 1, render::ShadowCasting::On)
                      .ok());
            CHECK(device
                      .draw_mesh(cube_mesh.value(),
                                 scale_translate(0.7F, 1.4F, 0.7F, 0.0F, 0.7F, 2.2F),
                                 {.albedo = {1.0F, 0.0F, 1.0F, 1.0F}}, 1,
                                 render::ShadowCasting::ShadowsOnly)
                      .ok());
        }
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_texture(cutout.value());
        device.destroy_mesh(quad_mesh.value());
        device.destroy_mesh(cube_mesh.value());
        device.destroy_texture(target.value());
        return image.value();
    };

    render::Scene3D directional;
    directional.camera =
        render::look_at({0.0F, 4.5F, 6.5F}, {0.0F, 0.4F, 0.5F}, {0.0F, 1.0F, 0.0F});
    directional.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
    directional.ambient = {0.15F, 0.15F, 0.15F};
    directional.shadows.directional_quality = render::ShadowQuality::Hard;
    directional.shadows.positional_quality = render::ShadowQuality::Hard;
    render::Light3D dir;
    dir.type = render::LightType::Directional;
    dir.color = {1.0F, 0.98F, 0.95F};
    dir.energy = 1.4F;
    dir.direction = {-0.4F, -1.0F, -0.35F};
    dir.shadow = true;
    dir.shadow_mode = render::DirectionalShadowMode::Parallel4Splits;
    directional.lights = {dir};

    render::Scene3D positional = directional;
    render::Light3D spot;
    spot.type = render::LightType::Spot;
    spot.color = {1.0F, 0.9F, 0.8F};
    spot.energy = 2.0F;
    spot.position = {-2.2F, 4.2F, 2.2F};
    spot.direction = {0.35F, -1.0F, -0.3F};
    spot.range = 14.0F;
    spot.spot_angle = 48.0F;
    spot.shadow = true;
    render::Light3D omni;
    omni.type = render::LightType::Omni;
    omni.color = {0.8F, 0.9F, 1.0F};
    omni.energy = 1.6F;
    omni.position = {2.4F, 3.2F, 1.8F};
    omni.range = 12.0F;
    omni.shadow = true;
    positional.lights = {spot, omni};

    render::Scene3D combined = directional;
    combined.lights = {dir, spot, omni};

    render::Scene3D empty_pass = directional;

    std::optional<Image> expected_dir;
    std::optional<Image> expected_pos;
    std::optional<Image> expected_combined;
    std::optional<Image> expected_empty;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image dir_img = render_scene(*device, directional, true);
        const Image pos_img = render_scene(*device, positional, true);
        const Image combined_img = render_scene(*device, combined, true);
        const Image empty_img = render_scene(*device, empty_pass, false);
        if (!expected_dir) {
            expected_dir = dir_img;
            expected_pos = pos_img;
            expected_combined = combined_img;
            expected_empty = empty_img;
            CHECK(differing(dir_img, empty_img) > 100);
            CHECK(differing(pos_img, empty_img) > 100);
            CHECK(differing(combined_img, empty_img) > 100);
        } else {
            CHECK(differing(dir_img, *expected_dir) <= 64);
            CHECK(differing(pos_img, *expected_pos) <= 64);
            CHECK(differing(combined_img, *expected_combined) <= 64);
            CHECK(differing(empty_img, *expected_empty) <= 16);
        }
    }
}

TEST_CASE("devices that cull on the GPU drop a shadow caster whose box is out of view") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const std::vector<Vertex3D> quad_verts = square();
    std::vector<render::SkinWeights> weights(cube_verts.size());
    for (render::SkinWeights& w : weights) {
        w.joints = {0, 0, 0, 0, 0, 0, 0, 0};
        w.weights = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
    }
    const std::vector<render::SkinJoint> joints{render::SkinJoint{}};
    render::ParticleProcess3D process;
    process.gravity = {0.0F, 0.0F, 0.0F};
    render::ParticleStep3D step;
    step.delta = 1.0F / 60.0F;
    step.system_phase = step.delta;
    step.lifetime = 1.0F;
    step.explosiveness = 1.0F;
    step.time = step.delta;
    step.seed = 11;
    step.clear = true;

    const auto render_shadow = [&](RenderDevice& device, std::optional<MeshId> caster) {
        auto target = device.create_texture({.width = 48, .height = 48, .render_target = true});
        auto floor_mesh = device.create_mesh(quad_verts, kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(floor_mesh.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 5.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
        scene.ambient = {0.15F, 0.15F, 0.15F};
        scene.shadows.directional_quality = render::ShadowQuality::Hard;
        render::Light3D dir;
        dir.type = render::LightType::Directional;
        dir.color = {1.0F, 1.0F, 1.0F};
        dir.energy = 1.6F;
        dir.direction = {0.0F, -1.0F, 0.0F};
        dir.shadow = true;
        dir.shadow_mode = render::DirectionalShadowMode::Orthogonal;
        dir.shadow_max_distance = 12.0F;
        scene.lights = {dir};
        REQUIRE(
            device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device
                  .draw_mesh(floor_mesh.value(), floor_transform(),
                             {.albedo = {0.9F, 0.9F, 0.9F, 1.0F}, .roughness = 0.9F}, 1,
                             render::ShadowCasting::Off)
                  .ok());
        if (caster) {
            CHECK(device
                      .draw_mesh(*caster, translation(0.0F, 1.5F, 0.0F),
                                 {.albedo = {0.5F, 0.5F, 0.5F, 1.0F}}, 1,
                                 render::ShadowCasting::ShadowsOnly)
                      .ok());
        }
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(floor_mesh.value());
        device.destroy_texture(target.value());
        return image.value();
    };

    bool culled_any = false;
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (!device->gpu_culling()) {
            continue;
        }
        culled_any = true;
        const Image no_caster = render_shadow(*device, std::nullopt);
        {
            auto system = device->create_particles_3d(1);
            REQUIRE(system.ok());
            REQUIRE(device->process_particles_3d(system.value(), process, {&step, 1}).ok());
            auto mesh = device->create_mesh(std::vector<Vertex3D>(cube_verts.size()), cube_tris);
            REQUIRE(mesh.ok());
            render::ParticleMeshDraw3D in_frustum;
            in_frustum.box_low = {-0.8F, -0.8F, -0.8F};
            in_frustum.box_high = {0.8F, 0.8F, 0.8F};
            REQUIRE(device->fill_particle_mesh(system.value(), mesh.value(), cube_verts, in_frustum)
                        .ok());
            CHECK(differing(render_shadow(*device, mesh.value()), no_caster) > 20);
            render::ParticleMeshDraw3D out_of_frustum;
            out_of_frustum.box_low = {40.0F, 40.0F, 40.0F};
            out_of_frustum.box_high = {41.0F, 41.0F, 41.0F};
            REQUIRE(
                device->fill_particle_mesh(system.value(), mesh.value(), cube_verts, out_of_frustum)
                    .ok());
            CHECK(differing(render_shadow(*device, mesh.value()), no_caster) == 0);
            device->destroy_mesh(mesh.value());
            device->destroy_particles_3d(system.value());
        }
        auto skin = device->create_skin({.vertices = cube_verts, .weights = weights});
        REQUIRE(skin.ok());
        auto mesh = device->create_mesh(cube_verts, cube_tris);
        REQUIRE(mesh.ok());
        REQUIRE(device
                    ->skin_mesh(mesh.value(), skin.value(), joints, {}, {-0.8F, -0.8F, -0.8F},
                                {0.8F, 0.8F, 0.8F})
                    .ok());
        CHECK(differing(render_shadow(*device, mesh.value()), no_caster) > 20);
        REQUIRE(device
                    ->skin_mesh(mesh.value(), skin.value(), joints, {}, {40.0F, 40.0F, 40.0F},
                                {41.0F, 41.0F, 41.0F})
                    .ok());
        CHECK(differing(render_shadow(*device, mesh.value()), no_caster) == 0);
        device->destroy_mesh(mesh.value());
        device->destroy_skin(skin.value());
    }
    if (!culled_any) {
        MESSAGE("no device here culls on the GPU, so GPU shadow culling isn't checked");
    }
}

TEST_CASE("every device keeps distinct mesh blend slots for identical camera draws") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const auto render_blend = [&](RenderDevice& device, std::uint32_t second_id,
                                  render::MeshBlendDebug debug) {
        auto target = device.create_texture({.width = 64, .height = 64, .render_target = true});
        auto mesh = device.create_mesh(cube_verts, cube_tris);
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 1.4F, 2.8F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 20.0F);
        scene.ambient = {0.25F, 0.25F, 0.25F};
        scene.mesh_blend.quality = render::MeshBlendQuality::High;
        scene.mesh_blend.frame_dither = false;
        scene.mesh_blend.debug = debug;
        render::Light3D dir;
        dir.type = render::LightType::Directional;
        dir.color = {1.0F, 1.0F, 1.0F};
        dir.energy = 1.3F;
        dir.direction = {-0.4F, -1.0F, -0.5F};
        scene.lights = {dir};
        render::Material3D first;
        first.albedo = {0.75F, 0.65F, 0.55F, 1.0F};
        first.roughness = 0.7F;
        first.mesh_blend = {.enabled = true, .id = 1, .size = 0.25F, .noise = 0.0F};
        render::Material3D second = first;
        second.mesh_blend.id = second_id;
        REQUIRE(
            device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        const Mat4 tilted{0.7071F,  0.0F, 0.7071F, 0.0F, 0.0F,  1.0F,  0.0F,  0.0F,
                          -0.7071F, 0.0F, 0.7071F, 0.0F, 0.32F, 0.25F, 0.15F, 1.0F};
        CHECK(device.draw_mesh(mesh.value(), translation(-0.32F, 0.0F, 0.0F), first).ok());
        CHECK(device.draw_mesh(mesh.value(), tilted, second).ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(mesh.value());
        device.destroy_texture(target.value());
        return image.value();
    };
    const auto software = render::create_software_device();
    const Image expected_blend = render_blend(*software, 2, render::MeshBlendDebug::None);
    const Image same_id_blend = render_blend(*software, 1, render::MeshBlendDebug::None);
    const Image expected_slots = render_blend(*software, 2, render::MeshBlendDebug::Slots);
    const Image same_id_slots = render_blend(*software, 1, render::MeshBlendDebug::Slots);
    CHECK(differing(expected_blend, same_id_blend) > 10);
    CHECK(differing(expected_slots, same_id_slots) > 100);
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        const Image blend = render_blend(*device, 2, render::MeshBlendDebug::None);
        const Image slots = render_blend(*device, 2, render::MeshBlendDebug::Slots);
        CHECK(differing(blend, expected_blend) <= 30);
        CHECK(differing(blend, same_id_blend) > 10);
        CHECK(differing(slots, expected_slots) <= 30);
        CHECK(differing(slots, same_id_slots) > 100);
    }
}

TEST_CASE("every device preserves per-instance uv1 across a shared alpha-scissor shadow run") {
    std::vector<Vertex3D> colored_quad = square();
    for (Vertex3D& v : colored_quad) {
        v.rgba = {220, 120, 60, 255};
    }
    std::vector<std::uint8_t> half_tex(4 * 4 * 4, 255);
    for (int y = 0; y < 4; ++y) {
        for (int x = 2; x < 4; ++x) {
            half_tex.at((((static_cast<std::size_t>(y) * 4) + static_cast<std::size_t>(x)) * 4) +
                        3) = 0;
        }
    }
    const auto render_pair = [&](RenderDevice& device, bool swap_uv) {
        auto target = device.create_texture({.width = 48, .height = 48, .render_target = true});
        auto quad_mesh = device.create_mesh(colored_quad, kSquareIndices);
        auto half = device.create_texture(
            {.width = 4, .height = 4, .filter = render::Filter::Nearest}, half_tex);
        REQUIRE(target.ok());
        REQUIRE(quad_mesh.ok());
        REQUIRE(half.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 5.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
        scene.ambient = {0.15F, 0.15F, 0.15F};
        scene.shadows.directional_quality = render::ShadowQuality::Hard;
        render::Light3D dir;
        dir.type = render::LightType::Directional;
        dir.color = {1.0F, 1.0F, 1.0F};
        dir.energy = 1.6F;
        dir.direction = {0.0F, -1.0F, 0.0F};
        dir.shadow = true;
        dir.shadow_mode = render::DirectionalShadowMode::Orthogonal;
        dir.shadow_max_distance = 12.0F;
        scene.lights = {dir};
        render::Material3D base;
        base.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
        base.albedo_texture = {.texture = half.value(), .repeat = false};
        base.vertex_color_use_as_albedo = true;
        base.transparency = render::Transparency::AlphaScissor;
        base.alpha_scissor_threshold = 0.5F;
        base.cull = render::CullMode::Disabled;
        base.uv1_scale = {0.5F, 1.0F};
        render::Material3D left = base;
        left.uv1_offset = {swap_uv ? 0.5F : 0.0F, 0.0F};
        render::Material3D right = base;
        right.uv1_offset = {swap_uv ? 0.0F : 0.5F, 0.0F};
        const Mat4 flat_left{1.6F, 0, 0, 0, 0, 0, -1.6F, 0, 0, 1, 0, 0, -1.2F, 1.0F, 0.0F, 1};
        const Mat4 flat_right{1.6F, 0, 0, 0, 0, 0, -1.6F, 0, 0, 1, 0, 0, 1.2F, 1.0F, 0.0F, 1};
        REQUIRE(
            device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device
                  .draw_mesh(quad_mesh.value(), floor_transform(),
                             {.albedo = {0.9F, 0.9F, 0.9F, 1.0F}, .roughness = 0.9F}, 1,
                             render::ShadowCasting::Off)
                  .ok());
        CHECK(device
                  .draw_mesh(quad_mesh.value(), flat_left, left, 1,
                             render::ShadowCasting::DoubleSided)
                  .ok());
        CHECK(device
                  .draw_mesh(quad_mesh.value(), flat_right, right, 1,
                             render::ShadowCasting::DoubleSided)
                  .ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_texture(half.value());
        device.destroy_mesh(quad_mesh.value());
        device.destroy_texture(target.value());
        return image.value();
    };
    std::optional<Image> expected_a;
    std::optional<Image> expected_b;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image a = render_pair(*device, false);
        const Image b = render_pair(*device, true);
        if (!expected_a) {
            expected_a = a;
            expected_b = b;
            CHECK(differing(a, b) > 40);
        } else {
            CHECK(differing(a, *expected_a) <= 32);
            CHECK(differing(b, *expected_b) <= 32);
        }
    }
}

TEST_CASE("every device keeps shadow casters behind the light near plane") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const std::vector<Vertex3D> quad_verts = square();
    const auto render_near = [&](RenderDevice& device, bool cast_near) {
        auto target = device.create_texture({.width = 48, .height = 48, .render_target = true});
        auto cube_mesh = device.create_mesh(cube_verts, cube_tris);
        auto quad_mesh = device.create_mesh(quad_verts, kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(cube_mesh.ok());
        REQUIRE(quad_mesh.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 5.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
        scene.ambient = {0.15F, 0.15F, 0.15F};
        scene.shadows.directional_quality = render::ShadowQuality::Hard;
        render::Light3D dir;
        dir.type = render::LightType::Directional;
        dir.color = {1.0F, 1.0F, 1.0F};
        dir.energy = 1.5F;
        dir.direction = {0.0F, -1.0F, 0.0F};
        dir.shadow = true;
        dir.shadow_mode = render::DirectionalShadowMode::Orthogonal;
        dir.shadow_max_distance = 12.0F;
        scene.lights = {dir};
        REQUIRE(
            device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device
                  .draw_mesh(quad_mesh.value(), floor_transform(),
                             {.albedo = {0.9F, 0.9F, 0.9F, 1.0F}, .roughness = 0.9F}, 1,
                             render::ShadowCasting::Off)
                  .ok());
        if (cast_near) {
            CHECK(device
                      .draw_mesh(cube_mesh.value(),
                                 scale_translate(1.5F, 0.6F, 1.5F, 0.0F, 10.5F, 0.0F),
                                 {.albedo = {0.5F, 0.5F, 0.5F, 1.0F}})
                      .ok());
        }
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(quad_mesh.value());
        device.destroy_mesh(cube_mesh.value());
        device.destroy_texture(target.value());
        return image.value();
    };
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image with = render_near(*device, true);
        const Image without = render_near(*device, false);
        CHECK(differing(with, without) > 20);
        if (!expected) {
            expected = with;
        } else {
            CHECK(differing(with, *expected) <= 24);
        }
    }
}

#ifndef __EMSCRIPTEN__
TEST_CASE("every device draws custom spatial shader shadows alongside instanced shadow runs") {
    render::ShaderSource source;
    source.code = R"(
void fragment() {
    ALBEDO = float3(0.9, 0.5, 0.2);
    ALPHA = UV.x > 0.35 && UV.x < 0.65 ? 0.0 : 1.0;
    ALPHA_SCISSOR_THRESHOLD = 0.5;
}
)";
    source.type = render::ShaderType::Spatial;
    auto compiled = slash::shader_compiler::compile(source);
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const std::vector<Vertex3D> quad_verts = square();
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto shader = device->create_shader(compiled.value());
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto cube_mesh = device->create_mesh(cube_verts, cube_tris);
        auto quad_mesh = device->create_mesh(quad_verts, kSquareIndices);
        REQUIRE(shader.ok());
        REQUIRE(target.ok());
        REQUIRE(cube_mesh.ok());
        REQUIRE(quad_mesh.ok());
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 4.0F, 5.5F}, {0.0F, 0.3F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
        scene.ambient = {0.15F, 0.15F, 0.15F};
        scene.shadows.directional_quality = render::ShadowQuality::Hard;
        render::Light3D dir;
        dir.type = render::LightType::Directional;
        dir.color = {1.0F, 1.0F, 1.0F};
        dir.energy = 1.4F;
        dir.direction = {0.0F, -1.0F, -0.3F};
        dir.shadow = true;
        dir.shadow_mode = render::DirectionalShadowMode::Orthogonal;
        scene.lights = {dir};
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device
                  ->draw_mesh(quad_mesh.value(), floor_transform(),
                              {.albedo = {0.85F, 0.85F, 0.85F, 1.0F}, .roughness = 0.85F}, 1,
                              render::ShadowCasting::Off)
                  .ok());
        render::Material3D custom;
        custom.shader = shader.value();
        custom.transparency = render::Transparency::AlphaScissor;
        custom.alpha_scissor_threshold = 0.5F;
        custom.cull = render::CullMode::Disabled;
        CHECK(device
                  ->draw_mesh(quad_mesh.value(),
                              scale_translate(1.5F, 1.5F, 1.0F, -1.0F, 1.0F, 0.5F), custom, 1,
                              render::ShadowCasting::DoubleSided)
                  .ok());
        CHECK(device
                  ->draw_mesh(cube_mesh.value(),
                              scale_translate(0.7F, 1.0F, 0.7F, 1.2F, 0.5F, 0.2F),
                              {.albedo = {0.3F, 0.6F, 0.9F, 1.0F}})
                  .ok());
        REQUIRE(device->end_frame().ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!expected) {
            expected = image.value();
            CHECK(lit(*expected) > 200);
        } else {
            CHECK(differing(image.value(), *expected) <= 48);
        }
        device->destroy_mesh(quad_mesh.value());
        device->destroy_mesh(cube_mesh.value());
        device->destroy_texture(target.value());
        device->destroy_shader(shader.value());
    }
}
#endif

TEST_CASE("persistent slot allocator coalesces free spans and trims the tail") {
    render::detail::SlotAllocator alloc;
    CHECK(alloc.live() == 0U);
    CHECK(alloc.high_water() == 0U);
    const std::optional<std::uint32_t> a = alloc.allocate(2);
    const std::optional<std::uint32_t> b = alloc.allocate(3);
    const std::optional<std::uint32_t> c = alloc.allocate(4);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(c.has_value());
    CHECK(a.value() == 0U);
    CHECK(b.value() == 2U);
    CHECK(c.value() == 5U);
    CHECK(alloc.live() == 9U);
    CHECK(alloc.high_water() == 9U);

    alloc.free(b.value(), 3);
    CHECK(alloc.live() == 6U);
    CHECK(alloc.high_water() == 9U);
    const std::optional<std::uint32_t> d = alloc.allocate(2);
    REQUIRE(d.has_value());
    CHECK(d.value() == 2U);
    CHECK(alloc.live() == 8U);

    alloc.free(c.value(), 4);
    CHECK(alloc.high_water() == 4U);
    alloc.free(d.value(), 2);
    alloc.free(a.value(), 2);
    CHECK(alloc.live() == 0U);
    CHECK(alloc.high_water() == 0U);

    const std::optional<std::uint32_t> huge =
        alloc.allocate(std::numeric_limits<std::uint32_t>::max());
    REQUIRE(huge.has_value());
    CHECK(huge.value() == 0U);
    CHECK_FALSE(alloc.allocate(1U).has_value());
    CHECK(alloc.reallocate(huge.value(), std::numeric_limits<std::uint32_t>::max(),
                           std::numeric_limits<std::uint32_t>::max()) == 0U);
    alloc.free(huge.value(), std::numeric_limits<std::uint32_t>::max());
    CHECK(alloc.high_water() == 0U);
    CHECK(alloc.live() == 0U);
}

TEST_CASE("dirty span tracker merges overlapping spans and clips to high water") {
    render::detail::DirtySpanTracker dirty;
    dirty.mark(4, 3);
    dirty.mark(1, 2);
    dirty.mark(2, 3);
    dirty.mark(10, 5);
    const std::vector<render::detail::SlotSpan> spans = dirty.flush(12);
    REQUIRE(spans.size() == 2U);
    CHECK(spans[0].start == 1U);
    CHECK(spans[0].count == 6U);
    CHECK(spans[1].start == 10U);
    CHECK(spans[1].count == 2U);
    CHECK(render::detail::count_span_slots(spans) == 8U);
    CHECK(dirty.empty());
}

TEST_CASE("split cull buffer maps dense draw indices through active_slots into places") {
    std::vector<std::uint32_t> records;
    const render::detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    render::detail::push_cull_record(records, translation(50, 0, 0), unit, 1.0F, 0U, false);
    render::detail::push_cull_record(records, translation(0, 0, 0), unit, 1.0F, 0U, false);
    render::detail::push_cull_record(records, translation(1, 0, 0), unit, 1.0F, 0U, false);
    render::detail::push_cull_record(records, translation(60, 0, 0), unit, 1.0F, 0U, false);
    std::vector<std::uint32_t> frame_data;
    render::detail::push_cull_pass(frame_data, view_projection(), false);
    render::detail::push_cull_lod_entry(frame_data, {.first = 12, .count = 18}, 0.0F);
    const std::vector<std::uint32_t> active_slots{2, 0, 1};
    const std::vector<std::array<std::uint32_t, 2>> meta{{0U, 1U}, {0U, 1U}, {0U, 1U}};
    const std::vector<std::size_t> order{0, 1, 2};
    const std::vector<render::detail::CullRun> runs{{.first = 0,
                                                     .count = 3,
                                                     .pass = 0,
                                                     .lod_offset = 0U,
                                                     .lod_count = 1U,
                                                     .arg_offset = 0U,
                                                     .list_offset = 0U}};
    render::detail::push_cull_runs(frame_data, runs, active_slots, meta, order);
    const render::detail::CullUniforms uniforms{
        .counts = {3U, 1U, 1U, 0U}, .offsets = {1U, 1U, 0U, 0U}, .camera = {}};
    const std::vector<std::uint32_t> out =
        render::detail::cull_meshes(records, frame_data, uniforms, 3U);
    CHECK(out.at(0) == 18U);
    CHECK(out.at(1) == 2U);
    CHECK(out.at(2) == 12U);
    const std::uint32_t list = render::detail::cull_list_at(3, 1, 1);
    CHECK(out.at(list + 0) == 2U);
    CHECK(out.at(list + 1) == 1U);
}

TEST_CASE("persistent scene API validates guards, handles, transforms, and resource destruction") {
    std::vector<std::unique_ptr<RenderDevice>> devices;
    devices.push_back(render::create_null_device());
    for (auto& device : slash::test::drawing_devices()) {
        devices.push_back(std::move(device));
    }
    const std::vector<Vertex3D> quad = square();
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 32, .height = 32, .render_target = true});
        auto mesh = device->create_mesh(quad, kSquareIndices);
        auto tex = device->create_texture({.width = 2, .height = 2});
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        REQUIRE(tex.ok());

        render::Material3D mat_desc;
        mat_desc.albedo = {0.8F, 0.2F, 0.3F, 1.0F};
        mat_desc.albedo_texture = {.texture = tex.value()};
        auto mat = device->create_material(mat_desc);
        REQUIRE(mat.ok());
        CHECK(device->stats().scene_material_uploads == 1U);

        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
        const auto missing_mat = static_cast<render::MaterialId>(99999);
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
        const auto missing_mesh = static_cast<MeshId>(99999);
        CHECK_FALSE(device
                        ->create_mesh_instance({.mesh = mesh.value(),
                                                .material = missing_mat,
                                                .transform = translation(0, 0, 0)})
                        .ok());
        CHECK_FALSE(device
                        ->create_mesh_instance({.mesh = missing_mesh,
                                                .material = mat.value(),
                                                .transform = translation(0, 0, 0)})
                        .ok());
        Mat4 bad_transform = translation(0, 0, 0);
        bad_transform[12] = std::numeric_limits<float>::quiet_NaN();
        CHECK_FALSE(
            device
                ->create_mesh_instance(
                    {.mesh = mesh.value(), .material = mat.value(), .transform = bad_transform})
                .ok());
        const std::array<Mat4, 2> two{translation(-1, 0, 0), translation(1, 0, 0)};
        const std::array<Mat4, 1> one{translation(0, 0, 0)};
        CHECK_FALSE(device
                        ->create_mesh_instances({.mesh = mesh.value(),
                                                 .material = mat.value(),
                                                 .transforms = two,
                                                 .previous_transforms = one})
                        .ok());

        auto inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = mat.value(), .transform = translation(0, 0, 0)});
        REQUIRE(inst.ok());
        CHECK(device->stats().persistent_instances == 1U);

        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 4}, {0, 0, 0}, {0, 1, 0});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        CHECK_FALSE(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK_FALSE(device->create_material(mat_desc).ok());
        CHECK_FALSE(device->update_material(mat.value(), mat_desc).ok());
        CHECK_FALSE(device
                        ->create_mesh_instance({.mesh = mesh.value(),
                                                .material = mat.value(),
                                                .transform = translation(0, 0, 0)})
                        .ok());
        CHECK_FALSE(device
                        ->update_mesh_instance(inst.value(), {.mesh = mesh.value(),
                                                              .material = mat.value(),
                                                              .transform = translation(0, 0, 0)})
                        .ok());
        CHECK(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());

        device->destroy_texture(tex.value());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK_FALSE(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());

        auto tex2 = device->create_texture({.width = 2, .height = 2});
        REQUIRE(tex2.ok());
        mat_desc.albedo_texture = {.texture = tex2.value()};
        CHECK(device->update_material(mat.value(), mat_desc).ok());
        device->destroy_material(mat.value());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK_FALSE(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());

        auto mat2 = device->create_material({.albedo = {1, 1, 1, 1}});
        REQUIRE(mat2.ok());
        CHECK(device
                  ->update_mesh_instance(inst.value(), {.mesh = mesh.value(),
                                                        .material = mat2.value(),
                                                        .transform = translation(0, 0, 0)})
                  .ok());
        device->destroy_mesh(mesh.value());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK_FALSE(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());

        device->destroy_mesh_instance(inst.value());
        CHECK(device->stats().persistent_instances == 0U);
        device->destroy_material(mat2.value());
        device->destroy_texture(tex2.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent scene delta uploads report zero on stationary frames and exact counts on "
          "moves and material changes") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(square(), kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        render::Material3D mat_desc{.albedo = {0.9F, 0.4F, 0.2F, 1.0F},
                                    .roughness = 0.5F,
                                    .cull = render::CullMode::Disabled};
        const std::uint64_t mat_start = device->stats().scene_material_uploads;
        const std::uint64_t inst_start = device->stats().scene_instance_uploads;
        auto mat = device->create_material(mat_desc);
        REQUIRE(mat.ok());

        constexpr int kCount = 6;
        std::vector<render::MeshInstanceId> ids;
        for (int i = 0; i < kCount; ++i) {
            auto id = device->create_mesh_instance(
                {.mesh = mesh.value(),
                 .material = mat.value(),
                 .transform = translation(-1.5F + (static_cast<float>(i) * 0.6F), 0.0F, 0.0F)});
            REQUIRE(id.ok());
            ids.push_back(id.value());
        }
        CHECK(device->stats().persistent_instances == kCount);

        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 4}, {0, 0, 0}, {0, 1, 0});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        scene.ambient = {0.4F, 0.4F, 0.4F};
        scene.lights = {
            {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};
        const auto render_all = [&]() {
            REQUIRE(
                device
                    ->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            for (const render::MeshInstanceId id : ids) {
                CHECK(device->draw_mesh_instance(id).ok());
            }
            REQUIRE(device->end_frame().ok());
        };

        render_all();
        CHECK(device->stats().scene_material_uploads - mat_start == 1U);
        CHECK(device->stats().scene_instance_uploads - inst_start == kCount);

        const std::uint64_t after_f1_inst = device->stats().scene_instance_uploads;
        const std::uint64_t after_f1_mat = device->stats().scene_material_uploads;
        render_all();
        CHECK(device->stats().scene_instance_uploads == after_f1_inst);
        CHECK(device->stats().scene_material_uploads == after_f1_mat);

        REQUIRE(device
                    ->update_mesh_instance(ids[2], {.mesh = mesh.value(),
                                                    .material = mat.value(),
                                                    .transform = translation(0.2F, 0.7F, 0.0F),
                                                    .previous = translation(-0.3F, 0.0F, 0.0F)})
                    .ok());
        render_all();
        CHECK(device->stats().scene_instance_uploads - after_f1_inst == 1U);
        CHECK(device->stats().scene_material_uploads == after_f1_mat);

        const std::uint64_t after_move_inst = device->stats().scene_instance_uploads;
        mat_desc.albedo = {0.2F, 0.8F, 0.3F, 1.0F};
        REQUIRE(device->update_material(mat.value(), mat_desc).ok());
        render_all();
        CHECK(device->stats().scene_instance_uploads == after_move_inst);
        CHECK(device->stats().scene_material_uploads - after_f1_mat == 1U);

        const std::uint64_t after_albedo_mat = device->stats().scene_material_uploads;
        mat_desc.uv1_scale = {2.0F, 2.0F};
        REQUIRE(device->update_material(mat.value(), mat_desc).ok());
        render_all();
        CHECK(device->stats().scene_instance_uploads - after_move_inst == kCount);
        CHECK(device->stats().scene_material_uploads - after_albedo_mat == 1U);

        const std::uint64_t after_uv_inst = device->stats().scene_instance_uploads;
        const std::uint64_t after_uv_mat = device->stats().scene_material_uploads;
        render_all();
        CHECK(device->stats().scene_instance_uploads == after_uv_inst);
        CHECK(device->stats().scene_material_uploads == after_uv_mat);

        for (const render::MeshInstanceId id : ids) {
            device->destroy_mesh_instance(id);
        }
        CHECK(device->stats().persistent_instances == 0U);
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent single and MultiMesh draws match software pixels and draw MultiMesh as one "
          "draw") {
    const std::vector<Vertex3D> verts = square();
    const std::array<Mat4, 6> transforms{
        translation(-1.4F, 0.4F, 0.0F), translation(0.0F, 0.4F, 0.0F),
        translation(1.4F, 0.4F, 0.0F),  translation(-1.4F, -0.6F, 0.0F),
        translation(1.4F, -0.6F, 0.0F), translation(40.0F, 0.0F, 0.0F)};
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(verts, kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        auto mat = device->create_material({.albedo = {0.2F, 0.7F, 0.95F, 1.0F},
                                            .roughness = 0.5F,
                                            .cull = render::CullMode::Disabled});
        REQUIRE(mat.ok());
        auto multi = device->create_mesh_instances(
            {.mesh = mesh.value(), .material = mat.value(), .transforms = transforms});
        REQUIRE(multi.ok());
        CHECK(device->stats().persistent_instances == transforms.size());

        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 4.5F}, {0, 0, 0}, {0, 1, 0});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        scene.ambient = {0.3F, 0.3F, 0.3F};
        scene.lights = {
            {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};
        const render::Stats before = device->stats();
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(multi.value()).ok());
        REQUIRE(device->end_frame().ok());
        const render::Stats after = device->stats();
        CHECK(after.draws - before.draws == 1U);
        CHECK(after.triangles - before.triangles == transforms.size() * 2U);
        if (device->backend() == render::Backend::Software ||
            device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            CHECK(after.meshes_culled - before.meshes_culled == 1U);
        }
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!expected) {
            expected = image.value();
            CHECK(lit(*expected) > 100);
        } else {
            CHECK(differing(image.value(), *expected) <= 32);
        }
        device->destroy_mesh_instance(multi.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent draws keep deterministic submission order across free-list slot churn") {
    const std::vector<Vertex3D> verts = square();
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(verts, kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        auto mat_a = device->create_material(
            {.albedo = {0.9F, 0.2F, 0.2F, 1.0F}, .cull = render::CullMode::Disabled});
        auto mat_b = device->create_material(
            {.albedo = {0.2F, 0.9F, 0.2F, 1.0F}, .cull = render::CullMode::Disabled});
        auto mat_c = device->create_material(
            {.albedo = {0.2F, 0.2F, 0.9F, 1.0F}, .cull = render::CullMode::Disabled});
        auto mat_d = device->create_material(
            {.albedo = {0.95F, 0.85F, 0.1F, 1.0F}, .cull = render::CullMode::Disabled});
        REQUIRE(mat_a.ok());
        REQUIRE(mat_b.ok());
        REQUIRE(mat_c.ok());
        REQUIRE(mat_d.ok());

        auto a = device->create_mesh_instance({.mesh = mesh.value(),
                                               .material = mat_a.value(),
                                               .transform = translation(-0.2F, 0, 0)});
        auto b = device->create_mesh_instance({.mesh = mesh.value(),
                                               .material = mat_b.value(),
                                               .transform = translation(0.0F, 0, 0)});
        auto c = device->create_mesh_instance({.mesh = mesh.value(),
                                               .material = mat_c.value(),
                                               .transform = translation(0.2F, 0, 0)});
        REQUIRE(a.ok());
        REQUIRE(b.ok());
        REQUIRE(c.ok());
        device->destroy_mesh_instance(b.value());
        auto d = device->create_mesh_instance({.mesh = mesh.value(),
                                               .material = mat_d.value(),
                                               .transform = translation(0.0F, 0, 0)});
        REQUIRE(d.ok());

        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 3.5F}, {0, 0, 0}, {0, 1, 0});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        scene.ambient = {0.5F, 0.5F, 0.5F};
        scene.lights = {
            {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(a.value()).ok());
        CHECK(device->draw_mesh_instance(c.value()).ok());
        CHECK(device->draw_mesh_instance(d.value()).ok());
        REQUIRE(device->end_frame().ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!expected) {
            expected = image.value();
            CHECK(lit(*expected) > 100);
        } else {
            CHECK(differing(image.value(), *expected) == 0);
        }
        device->destroy_mesh_instance(a.value());
        device->destroy_mesh_instance(c.value());
        device->destroy_mesh_instance(d.value());
        device->destroy_material(mat_a.value());
        device->destroy_material(mat_b.value());
        device->destroy_material(mat_c.value());
        device->destroy_material(mat_d.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent buffer growth preserves earlier instances and handles mesh mutation and "
          "ignore_previous overrides") {
    const std::vector<Vertex3D> verts = square();
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(verts, kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        auto mat = device->create_material(
            {.albedo = {0.3F, 0.85F, 0.65F, 1.0F}, .cull = render::CullMode::Disabled});
        REQUIRE(mat.ok());

        std::vector<render::MeshInstanceId> ids;
        auto hero = device->create_mesh_instance({.mesh = mesh.value(),
                                                  .material = mat.value(),
                                                  .transform = translation(0.0F, 0.0F, 0.0F),
                                                  .previous = translation(-0.8F, 0.0F, 0.0F)});
        REQUIRE(hero.ok());
        ids.push_back(hero.value());

        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 4.0F}, {0, 0, 0}, {0, 1, 0});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        scene.ambient = {0.4F, 0.4F, 0.4F};
        scene.lights = {
            {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};

        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(hero.value()).ok());
        REQUIRE(device->end_frame().ok());

        std::vector<Mat4> crowd(128, translation(50.0F, 0.0F, 0.0F));
        crowd[0] = translation(-1.2F, 0.0F, 0.0F);
        auto many = device->create_mesh_instances(
            {.mesh = mesh.value(), .material = mat.value(), .transforms = crowd});
        REQUIRE(many.ok());
        ids.push_back(many.value());

        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(hero.value(), {.ignore_previous = true}).ok());
        CHECK(device->draw_mesh_instance(many.value()).ok());
        REQUIRE(device->end_frame().ok());

        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!expected) {
            expected = image.value();
            CHECK(lit(*expected) > 100);
        } else {
            CHECK(differing(image.value(), *expected) <= 32);
        }

        std::vector<Vertex3D> moved = verts;
        for (Vertex3D& v : moved) {
            v.position[0] += 0.3F;
        }
        CHECK(device->update_mesh(mesh.value(), moved).ok());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(hero.value()).ok());
        REQUIRE(device->end_frame().ok());
        auto moved_image = device->read_texture(target.value());
        REQUIRE(moved_image.ok());
        CHECK(lit(moved_image.value()) > 50);

        for (const render::MeshInstanceId id : ids) {
            device->destroy_mesh_instance(id);
        }
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent instances handle mesh_blend, probe capture, and update_mesh_indices") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const std::vector<Vertex3D> quad_verts = square();
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto atlas = device->create_texture({.width = 32, .height = 32, .cubes = 1});
        auto cube_mesh = device->create_mesh(cube_verts, cube_tris);
        auto quad_mesh = device->create_mesh(quad_verts, kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(atlas.ok());
        REQUIRE(cube_mesh.ok());
        REQUIRE(quad_mesh.ok());

        render::Material3D floor_desc{.albedo = {0.75F, 0.75F, 0.75F, 1.0F}, .roughness = 0.8F};
        floor_desc.mesh_blend.enabled = true;
        floor_desc.mesh_blend.id = 1;
        render::Material3D box_desc{.albedo = {0.9F, 0.35F, 0.25F, 1.0F}, .roughness = 0.5F};
        box_desc.mesh_blend.enabled = true;
        box_desc.mesh_blend.id = 2;
        auto floor_mat = device->create_material(floor_desc);
        auto box_mat = device->create_material(box_desc);
        REQUIRE(floor_mat.ok());
        REQUIRE(box_mat.ok());

        auto floor_inst = device->create_mesh_instance({.mesh = quad_mesh.value(),
                                                        .material = floor_mat.value(),
                                                        .transform = floor_transform(),
                                                        .shadows = render::ShadowCasting::Off});
        auto box_inst = device->create_mesh_instance(
            {.mesh = cube_mesh.value(),
             .material = box_mat.value(),
             .transform = scale_translate(1.0F, 1.0F, 1.0F, 0.0F, 0.5F, 0.0F),
             .previous = scale_translate(1.0F, 1.0F, 1.0F, -0.25F, 0.5F, 0.0F)});
        REQUIRE(floor_inst.ok());
        REQUIRE(box_inst.ok());

        render::Scene3D capture_scene;
        capture_scene.capture = render::ProbeCapture{.atlas = atlas.value(), .cube = 0, .face = 0};
        capture_scene.camera =
            render::look_at({0.0F, 1.5F, 3.0F}, {0.0F, 0.5F, 0.0F}, {0.0F, 1.0F, 0.0F});
        capture_scene.projection = render::perspective(90.0F, 1.0F, 0.1F, 20.0F);
        capture_scene.ambient = {0.3F, 0.3F, 0.3F};
        REQUIRE(device
                    ->begin_frame(
                        {.target = render::TextureId::None, .clear = {}, .scene = capture_scene})
                    .ok());
        CHECK(device->draw_mesh_instance(floor_inst.value(), {.ignore_previous = true}).ok());
        CHECK(device->draw_mesh_instance(box_inst.value(), {.ignore_previous = true}).ok());
        REQUIRE(device->end_frame().ok());

        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 2.5F, 4.0F}, {0.0F, 0.4F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
        scene.ambient = {0.35F, 0.35F, 0.35F};
        scene.mesh_blend.quality = render::MeshBlendQuality::Low;
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .direction = {0.3F, -1.0F, -0.4F}}};
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
        CHECK(device->draw_mesh_instance(box_inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!expected) {
            expected = image.value();
            CHECK(lit(expected.value()) > 150);
        } else {
            CHECK(differing(image.value(), expected.value()) <= 48);
        }

        const std::vector<std::uint32_t> half_cube(
            cube_tris.begin(),
            cube_tris.begin() + static_cast<std::ptrdiff_t>(cube_tris.size() / 2));
        REQUIRE(device->update_mesh_indices(cube_mesh.value(), half_cube).ok());
        const std::uint64_t uploads_before = device->stats().scene_instance_uploads;
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(box_inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        if (device->backend() == render::Backend::Metal ||
            device->backend() == render::Backend::Vulkan ||
            device->backend() == render::Backend::D3D12 ||
            device->backend() == render::Backend::WebGpu) {
            CHECK(device->stats().scene_instance_uploads - uploads_before == 1U);
        }

        device->destroy_mesh_instance(floor_inst.value());
        device->destroy_mesh_instance(box_inst.value());
        device->destroy_material(floor_mat.value());
        device->destroy_material(box_mat.value());
        device->destroy_mesh(quad_mesh.value());
        device->destroy_mesh(cube_mesh.value());
        device->destroy_texture(atlas.value());
        device->destroy_texture(target.value());
    }
}

#ifndef __EMSCRIPTEN__
TEST_CASE("persistent materials draw custom spatial shaders and refuse draws after shader "
          "destroy") {
    const std::vector<Vertex3D> quad_verts = square();
    render::ShaderSource source;
    source.code = R"(
void fragment() {
    ALBEDO = float3(0.2, 0.9, 0.4);
    ROUGHNESS = 0.4;
}
)";
    source.type = render::ShaderType::Spatial;
    auto compiled = slash::shader_compiler::compile(source);
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto shader = device->create_shader(compiled.value());
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(quad_verts, kSquareIndices);
        REQUIRE(shader.ok());
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        render::Material3D custom;
        custom.shader = shader.value();
        custom.cull = render::CullMode::Disabled;
        auto mat = device->create_material(custom);
        REQUIRE(mat.ok());
        auto inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = mat.value(), .transform = translation(0, 0, 0)});
        REQUIRE(inst.ok());

        render::Scene3D scene;
        scene.camera = render::look_at({0, 0, 3.0F}, {0, 0, 0}, {0, 1, 0});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 40.0F);
        scene.ambient = {0.4F, 0.4F, 0.4F};
        scene.lights = {
            {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!expected) {
            expected = image.value();
            CHECK(lit(*expected) > 150);
        } else {
            CHECK(differing(image.value(), *expected) <= 32);
        }

        device->destroy_shader(shader.value());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK_FALSE(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}
#endif

TEST_CASE("persistent shadows, motion vectors with TAA, and mesh blend match software output") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const std::vector<Vertex3D> quad_verts = square();
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto cube_mesh = device->create_mesh(cube_verts, cube_tris);
        auto quad_mesh = device->create_mesh(quad_verts, kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(cube_mesh.ok());
        REQUIRE(quad_mesh.ok());
        auto floor_mat =
            device->create_material({.albedo = {0.85F, 0.85F, 0.85F, 1.0F}, .roughness = 0.85F});
        auto caster_mat =
            device->create_material({.albedo = {0.9F, 0.35F, 0.25F, 1.0F}, .roughness = 0.5F});
        REQUIRE(floor_mat.ok());
        REQUIRE(caster_mat.ok());
        auto floor_inst = device->create_mesh_instance({.mesh = quad_mesh.value(),
                                                        .material = floor_mat.value(),
                                                        .transform = floor_transform(),
                                                        .shadows = render::ShadowCasting::Off});
        auto caster_inst = device->create_mesh_instance(
            {.mesh = cube_mesh.value(),
             .material = caster_mat.value(),
             .transform = scale_translate(0.9F, 1.2F, 0.9F, 0.0F, 0.6F, 0.0F),
             .previous = scale_translate(0.9F, 1.2F, 0.9F, -0.3F, 0.6F, 0.0F)});
        REQUIRE(floor_inst.ok());
        REQUIRE(caster_inst.ok());

        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 3.8F, 5.2F}, {0.0F, 0.4F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
        scene.ambient = {0.15F, 0.15F, 0.15F};
        scene.use_taa = true;
        scene.shadows.directional_quality = render::ShadowQuality::Hard;
        render::Light3D dir;
        dir.type = render::LightType::Directional;
        dir.color = {1.0F, 1.0F, 1.0F};
        dir.energy = 1.4F;
        dir.direction = {0.4F, -1.0F, -0.3F};
        dir.shadow = true;
        dir.shadow_mode = render::DirectionalShadowMode::Orthogonal;
        scene.lights = {dir};

        for (int frame = 0; frame < 2; ++frame) {
            const std::uint64_t uploads_before = device->stats().scene_instance_uploads;
            if (frame == 1) {
                CHECK(device
                          ->update_mesh_instance(
                              caster_inst.value(),
                              {.mesh = cube_mesh.value(),
                               .material = caster_mat.value(),
                               .transform = scale_translate(0.9F, 1.2F, 0.9F, 0.0F, 0.6F, 0.0F)})
                          .ok());
            }
            REQUIRE(
                device
                    ->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
            CHECK(device->draw_mesh_instance(caster_inst.value()).ok());
            REQUIRE(device->end_frame().ok());
            if (frame == 1) {
                CHECK(device->stats().scene_instance_uploads - uploads_before == 1U);
            }
        }
        const std::uint64_t settled_before = device->stats().scene_instance_uploads;
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
        CHECK(device->draw_mesh_instance(caster_inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().scene_instance_uploads == settled_before);

        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!expected) {
            expected = image.value();
            CHECK(lit(*expected) > 200);
        } else if (device->backend() == render::Backend::OpenGl ||
                   device->backend() == render::Backend::OpenGlEs) {
            CHECK(lit(image.value()) > 200);
        } else {
            CHECK(differing(image.value(), *expected) <= 64);
        }
        device->destroy_mesh_instance(floor_inst.value());
        device->destroy_mesh_instance(caster_inst.value());
        device->destroy_material(floor_mat.value());
        device->destroy_material(caster_mat.value());
        device->destroy_mesh(quad_mesh.value());
        device->destroy_mesh(cube_mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent culling updates bounds after skin_mesh and resets moved") {
    const std::vector<Vertex3D> quad_verts = square();
    std::vector<render::SkinWeights> weights;
    weights.reserve(quad_verts.size());
    for (std::size_t i = 0; i < quad_verts.size(); ++i) {
        render::SkinWeights w{};
        w.joints = {0, 1, 0, 0, 0, 0, 0, 0};
        w.weights = {0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
        weights.push_back(w);
    }
    const std::vector<render::SkinJoint> pose_in{
        render::SkinJoint{},
        {.x = {1, 0, 0}, .y = {0, 1, 0}, .z = {0, 0, 1}, .origin = {0.0F, 0.0F, 0.0F}}};
    const std::vector<render::SkinJoint> pose_out{
        render::SkinJoint{},
        {.x = {1, 0, 0}, .y = {0, 1, 0}, .z = {0, 0, 1}, .origin = {20.0F, 0.0F, 0.0F}}};
    const std::vector<render::SkinJoint> pose_back{
        render::SkinJoint{},
        {.x = {1, 0, 0}, .y = {0, 1, 0}, .z = {0, 0, 1}, .origin = {0.3F, 0.0F, 0.0F}}};

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    scene.ambient = {0.4F, 0.4F, 0.4F};
    scene.use_taa = true;
    scene.lights = {
        {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};

    std::optional<Image> expected_in;
    std::optional<Image> expected_back;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (!device->gpu_skinning()) {
            continue;
        }
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(quad_verts, kSquareIndices);
        auto skin = device->create_skin({.vertices = quad_verts, .weights = weights});
        auto mat = device->create_material({.albedo = {0.2F, 0.85F, 0.35F, 1.0F},
                                            .roughness = 0.6F,
                                            .cull = render::CullMode::Disabled});
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        REQUIRE(skin.ok());
        REQUIRE(mat.ok());
        auto inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = mat.value(), .transform = translation(0, 0, 0)});
        REQUIRE(inst.ok());

        const auto draw_once = [&]() {
            REQUIRE(
                device
                    ->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            CHECK(device->draw_mesh_instance(inst.value()).ok());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            return image.value();
        };

        REQUIRE(device
                    ->skin_mesh(mesh.value(), skin.value(), pose_in, {}, {-0.5F, -0.5F, -0.1F},
                                {0.5F, 0.5F, 0.1F})
                    .ok());
        const Image in_view = draw_once();
        if (!expected_in) {
            expected_in = in_view;
            CHECK(lit(expected_in.value()) >= 64);
        } else {
            CHECK(differing(in_view, expected_in.value()) <= 32);
        }

        REQUIRE(device
                    ->skin_mesh(mesh.value(), skin.value(), pose_out, {}, {19.5F, -0.5F, -0.1F},
                                {20.5F, 0.5F, 0.1F})
                    .ok());
        const Image out_view = draw_once();
        CHECK(lit(out_view) == 0);

        REQUIRE(device
                    ->skin_mesh(mesh.value(), skin.value(), pose_back, {}, {-0.2F, -0.5F, -0.1F},
                                {0.8F, 0.5F, 0.1F})
                    .ok());
        const Image back_view = draw_once();
        if (!expected_back) {
            expected_back = back_view;
            CHECK(lit(expected_back.value()) > 100);
        } else {
            CHECK(differing(back_view, expected_back.value()) <= 32);
        }

        const std::uint64_t settled_before = device->stats().scene_instance_uploads;
        const Image settled = draw_once();
        CHECK(lit(settled) > 100);
        CHECK(device->stats().scene_instance_uploads == settled_before);

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_skin(skin.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent culling updates bounds after fill_particle_mesh") {
    const std::vector<Vertex3D> quad = square();
    std::vector<Vertex3D> card;
    card.reserve(kSquareIndices.size());
    for (const std::uint32_t index : kSquareIndices) {
        card.push_back(quad.at(index));
    }
    render::ParticleProcess3D process;
    process.gravity = {0.0F, 0.0F, 0.0F};
    process.spread = 0.0F;
    process.direction = {0.0F, 0.0F, 0.0F};
    process.color = {0.9F, 0.4F, 0.2F, 1.0F};
    render::ParticleStep3D step;
    step.delta = 0.1F;
    step.lifetime = 2.0F;
    const std::vector<render::ParticleStep3D> steps{step};

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    scene.ambient = {0.5F, 0.5F, 0.5F};
    scene.lights = {
        {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};

    std::optional<Image> expected_in;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto system = device->create_particles_3d(1);
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(std::vector<Vertex3D>(card.size()), {});
        auto mat = device->create_material(
            {.albedo = {1, 1, 1, 1}, .unshaded = true, .cull = render::CullMode::Disabled});
        REQUIRE(system.ok());
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        REQUIRE(mat.ok());
        REQUIRE(device->process_particles_3d(system.value(), process, steps).ok());
        auto inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = mat.value(), .transform = translation(0, 0, 0)});
        REQUIRE(inst.ok());

        const auto fill_and_draw = [&](const render::ParticleMeshDraw3D& draw) {
            REQUIRE(device->fill_particle_mesh(system.value(), mesh.value(), card, draw).ok());
            REQUIRE(
                device
                    ->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            CHECK(device->draw_mesh_instance(inst.value()).ok());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            return image.value();
        };

        render::ParticleMeshDraw3D in_draw;
        in_draw.transform = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        in_draw.box_low = {-0.6F, -0.6F, -0.2F};
        in_draw.box_high = {0.6F, 0.6F, 0.2F};
        const Image in_view = fill_and_draw(in_draw);
        if (!expected_in) {
            expected_in = in_view;
            CHECK(lit(expected_in.value()) >= 64);
        } else {
            CHECK(differing(in_view, expected_in.value()) <= 24);
        }

        render::ParticleMeshDraw3D out_draw = in_draw;
        out_draw.transform = {1, 0, 0, 0, 1, 0, 0, 0, 1, 20, 0, 0};
        out_draw.box_low = {19.4F, -0.6F, -0.2F};
        out_draw.box_high = {20.6F, 0.6F, 0.2F};
        const Image out_view = fill_and_draw(out_draw);
        CHECK(lit(out_view) == 0);

        const Image back_view = fill_and_draw(in_draw);
        CHECK(differing(back_view, expected_in.value()) <= 24);

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
        device->destroy_particles_3d(system.value());
    }
}

TEST_CASE("empty multi-mesh instances draw cleanly and resize 0 -> N -> 0") {
    const std::vector<Vertex3D> quad_verts = square();
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    scene.ambient = {0.4F, 0.4F, 0.4F};
    scene.lights = {
        {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(quad_verts, kSquareIndices);
        auto mat = device->create_material(
            {.albedo = {0.8F, 0.7F, 0.2F, 1.0F}, .cull = render::CullMode::Disabled});
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        REQUIRE(mat.ok());

        const std::uint64_t before_create = device->stats().scene_instance_uploads;
        auto inst = device->create_mesh_instances({.mesh = mesh.value(), .material = mat.value()});
        REQUIRE(inst.ok());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().scene_instance_uploads == before_create);
        auto empty_img = device->read_texture(target.value());
        REQUIRE(empty_img.ok());
        CHECK(lit(empty_img.value()) == 0);

        const std::array<Mat4, 2> two{translation(-0.8F, 0.0F, 0.0F),
                                      translation(0.8F, 0.0F, 0.0F)};
        REQUIRE(device
                    ->update_mesh_instances(
                        inst.value(),
                        {.mesh = mesh.value(), .material = mat.value(), .transforms = two})
                    .ok());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        auto two_img = device->read_texture(target.value());
        REQUIRE(two_img.ok());
        CHECK(lit(two_img.value()) > 100);

        REQUIRE(device
                    ->update_mesh_instances(inst.value(),
                                            {.mesh = mesh.value(), .material = mat.value()})
                    .ok());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        auto empty_again = device->read_texture(target.value());
        REQUIRE(empty_again.ok());
        CHECK(lit(empty_again.value()) == 0);

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent draw overrides for lod, layers, and shadows match immediate draws") {
    const std::vector<Vertex3D> quad_verts = square();
    const std::vector<std::uint32_t> half_lod{0, 2, 1};
    const std::array<std::span<const std::uint32_t>, 1> lods{half_lod};

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 2.8F, 4.2F}, {0.0F, 0.2F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
    scene.ambient = {0.2F, 0.2F, 0.2F};
    scene.shadows.directional_quality = render::ShadowQuality::Hard;
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.color = {1, 1, 1};
    sun.energy = 1.6F;
    sun.direction = {0.4F, -1.0F, -0.3F};
    sun.shadow = true;
    sun.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    scene.lights = {sun};

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target_p = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto target_i = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(quad_verts, kSquareIndices, lods);
        auto floor_mesh = device->create_mesh(quad_verts, kSquareIndices);
        const render::Material3D mat_desc{.albedo = {0.9F, 0.3F, 0.2F, 1.0F},
                                          .roughness = 0.6F,
                                          .cull = render::CullMode::Disabled};
        const render::Material3D floor_desc{.albedo = {0.85F, 0.85F, 0.85F, 1.0F},
                                            .roughness = 0.9F};
        auto mat = device->create_material(mat_desc);
        auto floor_mat = device->create_material(floor_desc);
        REQUIRE(target_p.ok());
        REQUIRE(target_i.ok());
        REQUIRE(mesh.ok());
        REQUIRE(floor_mesh.ok());
        REQUIRE(mat.ok());
        REQUIRE(floor_mat.ok());
        const Mat4 card_xf = scale_translate(1.2F, 1.2F, 1.0F, 0.0F, 0.7F, 0.0F);
        auto floor_inst = device->create_mesh_instance({.mesh = floor_mesh.value(),
                                                        .material = floor_mat.value(),
                                                        .transform = floor_transform(),
                                                        .shadows = render::ShadowCasting::Off});
        auto card_inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = mat.value(), .transform = card_xf, .lod = 0});
        REQUIRE(floor_inst.ok());
        REQUIRE(card_inst.ok());

        for (const auto shadows : {render::ShadowCasting::Off, render::ShadowCasting::ShadowsOnly,
                                   render::ShadowCasting::DoubleSided}) {
            REQUIRE(device
                        ->begin_frame(
                            {.target = target_p.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                        .ok());
            CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
            CHECK(device
                      ->draw_mesh_instance(card_inst.value(),
                                           {.shadows = shadows, .lod = 1U, .layers = 2U})
                      .ok());
            REQUIRE(device->end_frame().ok());
            REQUIRE(device
                        ->begin_frame(
                            {.target = target_i.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                        .ok());
            CHECK(device
                      ->draw_mesh(floor_mesh.value(), floor_transform(), floor_desc, 1U,
                                  render::ShadowCasting::Off)
                      .ok());
            CHECK(device->draw_mesh(mesh.value(), card_xf, mat_desc, 2U, shadows, std::nullopt, 1U)
                      .ok());
            REQUIRE(device->end_frame().ok());
            const auto p_img = device->read_texture(target_p.value());
            const auto i_img = device->read_texture(target_i.value());
            REQUIRE(p_img.ok());
            REQUIRE(i_img.ok());
            CHECK(differing(p_img.value(), i_img.value()) <= 16);
        }

        const std::uint64_t before_lod0 = device->stats().scene_instance_uploads;
        REQUIRE(
            device->begin_frame({.target = target_p.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
        CHECK(device->draw_mesh_instance(card_inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        const auto p_lod0 = device->read_texture(target_p.value());
        REQUIRE(
            device->begin_frame({.target = target_i.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device
                  ->draw_mesh(floor_mesh.value(), floor_transform(), floor_desc, 1U,
                              render::ShadowCasting::Off)
                  .ok());
        CHECK(device
                  ->draw_mesh(mesh.value(), card_xf, mat_desc, 1U, render::ShadowCasting::On,
                              std::nullopt, 0U)
                  .ok());
        REQUIRE(device->end_frame().ok());
        const auto i_lod0 = device->read_texture(target_i.value());
        REQUIRE(p_lod0.ok());
        REQUIRE(i_lod0.ok());
        CHECK(differing(p_lod0.value(), i_lod0.value()) <= 16);
        CHECK(device->stats().scene_instance_uploads == before_lod0);

        device->destroy_mesh_instance(floor_inst.value());
        device->destroy_mesh_instance(card_inst.value());
        device->destroy_material(floor_mat.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(floor_mesh.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target_p.value());
        device->destroy_texture(target_i.value());
    }
}

TEST_CASE("persistent instances sharing a blended material keep separate blend slots") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 2.0F, 3.2F}, {0.0F, 0.2F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 20.0F);
    scene.mesh_blend.quality = render::MeshBlendQuality::Low;
    render::Material3D floor_desc;
    floor_desc.albedo = {0.1F, 0.65F, 0.25F, 1.0F};
    floor_desc.unshaded = true;
    floor_desc.mesh_blend = {.enabled = true, .id = 1, .size = 0.25F};
    render::Material3D shared_desc;
    shared_desc.albedo = {0.9F, 0.15F, 0.1F, 1.0F};
    shared_desc.unshaded = true;
    shared_desc.mesh_blend = {.enabled = true, .id = 2, .size = 0.25F};

    const Mat4 floor_xf = scale_translate(4.0F, 0.2F, 4.0F, 0.0F, -0.1F, 0.0F);
    const Mat4 left_xf = scale_translate(0.9F, 0.9F, 0.9F, -0.75F, 0.35F, 0.0F);
    const Mat4 right_xf = scale_translate(0.9F, 0.9F, 0.9F, 0.75F, 0.35F, 0.0F);

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target_p = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto target_i = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto mesh = device->create_mesh(cube_verts, cube_tris);
        auto floor_mat = device->create_material(floor_desc);
        auto shared_mat = device->create_material(shared_desc);
        REQUIRE(target_p.ok());
        REQUIRE(target_i.ok());
        REQUIRE(mesh.ok());
        REQUIRE(floor_mat.ok());
        REQUIRE(shared_mat.ok());
        auto floor_inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = floor_mat.value(), .transform = floor_xf});
        auto left_inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = shared_mat.value(), .transform = left_xf});
        auto right_inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = shared_mat.value(), .transform = right_xf});
        REQUIRE(floor_inst.ok());
        REQUIRE(left_inst.ok());
        REQUIRE(right_inst.ok());

        REQUIRE(
            device->begin_frame({.target = target_p.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
        CHECK(device->draw_mesh_instance(left_inst.value()).ok());
        CHECK(device->draw_mesh_instance(right_inst.value()).ok());
        REQUIRE(device->end_frame().ok());

        REQUIRE(
            device->begin_frame({.target = target_i.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh(mesh.value(), floor_xf, floor_desc).ok());
        CHECK(device->draw_mesh(mesh.value(), left_xf, shared_desc).ok());
        CHECK(device->draw_mesh(mesh.value(), right_xf, shared_desc).ok());
        REQUIRE(device->end_frame().ok());

        const auto p_img = device->read_texture(target_p.value());
        const auto i_img = device->read_texture(target_i.value());
        REQUIRE(p_img.ok());
        REQUIRE(i_img.ok());
        CHECK(lit(p_img.value()) > 200);
        CHECK(differing(p_img.value(), i_img.value()) <= 16);

        device->destroy_mesh_instance(floor_inst.value());
        device->destroy_mesh_instance(left_inst.value());
        device->destroy_mesh_instance(right_inst.value());
        device->destroy_material(floor_mat.value());
        device->destroy_material(shared_mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target_p.value());
        device->destroy_texture(target_i.value());
    }
}

TEST_CASE("texture destruction and recreation with changed srgb refreshes cached material") {
    const std::vector<Vertex3D> quad_verts = square();
    const std::array<std::uint8_t, 4> mid_gray{128, 128, 128, 255};
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 2.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
    scene.ambient = {0.5F, 0.5F, 0.5F};
    scene.lights = {
        {.type = render::LightType::Directional, .color = {1, 1, 1}, .direction = {0, 0, -1}}};

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 24, .height = 24, .render_target = true});
        auto mesh = device->create_mesh(quad_verts, kSquareIndices);
        auto tex = device->create_texture({.width = 1, .height = 1, .srgb = false}, mid_gray);
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());
        REQUIRE(tex.ok());
        render::Material3D mat_desc;
        mat_desc.albedo_texture.texture = tex.value();
        mat_desc.unshaded = true;
        mat_desc.cull = render::CullMode::Disabled;
        auto mat = device->create_material(mat_desc);
        REQUIRE(mat.ok());
        auto inst = device->create_mesh_instance(
            {.mesh = mesh.value(), .material = mat.value(), .transform = translation(0, 0, 0)});
        REQUIRE(inst.ok());

        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        const auto linear_img = device->read_texture(target.value());
        REQUIRE(linear_img.ok());

        device->destroy_texture(tex.value());
        auto tex_srgb = device->create_texture({.width = 1, .height = 1, .srgb = true}, mid_gray);
        REQUIRE(tex_srgb.ok());
        mat_desc.albedo_texture.texture = tex_srgb.value();
        REQUIRE(device->update_material(mat.value(), mat_desc).ok());
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        const auto srgb_img = device->read_texture(target.value());
        REQUIRE(srgb_img.ok());

        auto target_ref =
            device->create_texture({.width = 24, .height = 24, .render_target = true});
        REQUIRE(target_ref.ok());
        REQUIRE(
            device
                ->begin_frame({.target = target_ref.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh(mesh.value(), translation(0, 0, 0), mat_desc).ok());
        REQUIRE(device->end_frame().ok());
        const auto ref_img = device->read_texture(target_ref.value());
        REQUIRE(ref_img.ok());
        CHECK(differing(srgb_img.value(), ref_img.value()) <= 8);
        CHECK(lit(linear_img.value()) >= 64);
        CHECK(differing(srgb_img.value(), linear_img.value()) <= 8);

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(tex_srgb.value());
        device->destroy_texture(target.value());
        device->destroy_texture(target_ref.value());
    }
}

TEST_CASE("persistent instances draw through sdfgi, ray shadows, and path tracing") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const std::vector<Vertex3D> quad_verts = square();
    const Mat4 box_xf = scale_translate(0.9F, 0.9F, 0.9F, 0.0F, 0.45F, 0.0F);
    const render::Material3D floor_desc{.albedo = {0.85F, 0.85F, 0.85F, 1.0F}, .roughness = 0.85F};
    const render::Material3D box_desc{.albedo = {0.9F, 0.25F, 0.2F, 1.0F}, .roughness = 0.5F};

    render::Scene3D base_scene;
    base_scene.camera =
        render::look_at({0.0F, 3.5F, 4.5F}, {0.0F, 0.35F, 0.0F}, {0.0F, 1.0F, 0.0F});
    base_scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
    base_scene.ambient = {0.25F, 0.25F, 0.25F};
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.color = {1, 1, 1};
    sun.energy = 1.4F;
    sun.direction = {0.4F, -1.0F, -0.3F};
    sun.shadow = true;
    sun.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    base_scene.lights = {sun};

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target_p = device->create_texture({.width = 32, .height = 32, .render_target = true});
        auto target_i = device->create_texture({.width = 32, .height = 32, .render_target = true});
        auto quad_mesh = device->create_mesh(quad_verts, kSquareIndices);
        auto cube_mesh = device->create_mesh(cube_verts, cube_tris);
        auto floor_mat = device->create_material(floor_desc);
        auto box_mat = device->create_material(box_desc);
        REQUIRE(target_p.ok());
        REQUIRE(target_i.ok());
        REQUIRE(quad_mesh.ok());
        REQUIRE(cube_mesh.ok());
        REQUIRE(floor_mat.ok());
        REQUIRE(box_mat.ok());
        auto floor_inst = device->create_mesh_instance({.mesh = quad_mesh.value(),
                                                        .material = floor_mat.value(),
                                                        .transform = floor_transform(),
                                                        .shadows = render::ShadowCasting::Off});
        auto box_inst = device->create_mesh_instance(
            {.mesh = cube_mesh.value(), .material = box_mat.value(), .transform = box_xf});
        REQUIRE(floor_inst.ok());
        REQUIRE(box_inst.ok());

        const auto compare = [&](const render::Scene3D& scene, int frames) {
            for (int f = 0; f < frames; ++f) {
                REQUIRE(device
                            ->begin_frame(
                                {.target = target_p.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                            .ok());
                CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
                CHECK(device->draw_mesh_instance(box_inst.value()).ok());
                REQUIRE(device->end_frame().ok());
                REQUIRE(device
                            ->begin_frame(
                                {.target = target_i.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                            .ok());
                CHECK(device
                          ->draw_mesh(quad_mesh.value(), floor_transform(), floor_desc, 1U,
                                      render::ShadowCasting::Off)
                          .ok());
                CHECK(device->draw_mesh(cube_mesh.value(), box_xf, box_desc).ok());
                REQUIRE(device->end_frame().ok());
            }
            const auto p_img = device->read_texture(target_p.value());
            const auto i_img = device->read_texture(target_i.value());
            REQUIRE(p_img.ok());
            REQUIRE(i_img.ok());
            CHECK(lit(p_img.value()) > 100);
            CHECK(differing(p_img.value(), i_img.value()) <= 16);
        };

        render::Scene3D sdfgi_scene = base_scene;
        sdfgi_scene.sdfgi.enabled = true;
        sdfgi_scene.sdfgi.cascades = 1;
        sdfgi_scene.sdfgi.cascade_size = 32;
        sdfgi_scene.sdfgi.min_cell_size = 0.5F;
        sdfgi_scene.sdfgi.frames_to_converge = 2;
        sdfgi_scene.sdfgi.read_sky_light = false;
        compare(sdfgi_scene, 2);

        render::Scene3D ray_scene = base_scene;
        ray_scene.ray_tracing.shadows = true;
        compare(ray_scene, 1);

        render::Scene3D path_scene = base_scene;
        path_scene.path_trace = render::PathTrace3D{};
        compare(path_scene, 1);

        device->destroy_mesh_instance(floor_inst.value());
        device->destroy_mesh_instance(box_inst.value());
        device->destroy_material(floor_mat.value());
        device->destroy_material(box_mat.value());
        device->destroy_mesh(quad_mesh.value());
        device->destroy_mesh(cube_mesh.value());
        device->destroy_texture(target_p.value());
        device->destroy_texture(target_i.value());
    }
}

TEST_CASE("back-to-back probe faces, slot reuse, and scratch draws stay hazard free") {
    const std::vector<Vertex3D> cube_verts = cube();
    const std::vector<std::uint32_t> cube_tris = cube_indices();
    const std::vector<Vertex3D> quad_verts = square();
    std::optional<Image> expected;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        auto atlas = device->create_texture({.width = 32, .height = 32, .cubes = 1});
        auto target = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto quad_mesh = device->create_mesh(quad_verts, kSquareIndices);
        auto cube_mesh = device->create_mesh(cube_verts, cube_tris);
        auto floor_mat =
            device->create_material({.albedo = {0.8F, 0.8F, 0.8F, 1.0F}, .roughness = 0.8F});
        auto box_mat =
            device->create_material({.albedo = {0.9F, 0.35F, 0.2F, 1.0F}, .roughness = 0.5F});
        REQUIRE(atlas.ok());
        REQUIRE(target.ok());
        REQUIRE(quad_mesh.ok());
        REQUIRE(cube_mesh.ok());
        REQUIRE(floor_mat.ok());
        REQUIRE(box_mat.ok());

        auto floor_inst = device->create_mesh_instance({.mesh = quad_mesh.value(),
                                                        .material = floor_mat.value(),
                                                        .transform = floor_transform(),
                                                        .shadows = render::ShadowCasting::Off});
        auto temp_inst = device->create_mesh_instance(
            {.mesh = cube_mesh.value(),
             .material = box_mat.value(),
             .transform = scale_translate(0.7F, 0.7F, 0.7F, -0.8F, 0.35F, 0.0F)});
        REQUIRE(floor_inst.ok());
        REQUIRE(temp_inst.ok());

        render::Scene3D capture_scene;
        capture_scene.camera =
            render::look_at({0.0F, 1.5F, 3.0F}, {0.0F, 0.4F, 0.0F}, {0.0F, 1.0F, 0.0F});
        capture_scene.projection = render::perspective(90.0F, 1.0F, 0.1F, 20.0F);
        capture_scene.ambient = {0.3F, 0.3F, 0.3F};
        for (std::uint32_t face = 0; face < 6U; ++face) {
            capture_scene.capture =
                render::ProbeCapture{.atlas = atlas.value(), .cube = 0, .face = face};
            REQUIRE(
                device
                    ->begin_frame(
                        {.target = render::TextureId::None, .clear = {}, .scene = capture_scene})
                    .ok());
            CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
            CHECK(device->draw_mesh_instance(temp_inst.value()).ok());
            CHECK(device
                      ->draw_mesh(cube_mesh.value(),
                                  scale_translate(0.5F, 0.5F, 0.5F, 1.1F, 0.25F, 0.0F),
                                  {.albedo = {0.2F, 0.4F, 0.9F, 1.0F}, .roughness = 0.5F})
                      .ok());
            REQUIRE(device->end_frame().ok());
        }

        device->destroy_mesh_instance(temp_inst.value());
        auto reused_inst = device->create_mesh_instance(
            {.mesh = cube_mesh.value(),
             .material = box_mat.value(),
             .transform = scale_translate(0.8F, 1.0F, 0.8F, 0.0F, 0.5F, 0.0F)});
        REQUIRE(reused_inst.ok());

        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 2.5F, 4.0F}, {0.0F, 0.4F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
        scene.ambient = {0.35F, 0.35F, 0.35F};
        scene.lights = {{.type = render::LightType::Directional,
                         .color = {1.0F, 1.0F, 1.0F},
                         .direction = {0.3F, -1.0F, -0.4F}}};
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        CHECK(device->draw_mesh_instance(floor_inst.value()).ok());
        CHECK(device->draw_mesh_instance(reused_inst.value()).ok());
        CHECK(device
                  ->draw_mesh(cube_mesh.value(),
                              scale_translate(0.5F, 0.5F, 0.5F, 1.1F, 0.25F, 0.0F),
                              {.albedo = {0.2F, 0.4F, 0.9F, 1.0F}, .roughness = 0.5F})
                  .ok());
        REQUIRE(device->end_frame().ok());
        const auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!expected) {
            expected = image.value();
            CHECK(lit(expected.value()) > 150);
        } else {
            CHECK(differing(image.value(), expected.value()) <= 48);
        }

        device->destroy_mesh_instance(floor_inst.value());
        device->destroy_mesh_instance(reused_inst.value());
        device->destroy_material(floor_mat.value());
        device->destroy_material(box_mat.value());
        device->destroy_mesh(quad_mesh.value());
        device->destroy_mesh(cube_mesh.value());
        device->destroy_texture(atlas.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("persistent slot allocator coalesces tail and bridge frees cleanly") {
    const std::vector<Vertex3D> verts = square();
    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    const auto mesh = device->create_mesh(verts, kSquareIndices);
    const auto mat = device->create_material({});
    REQUIRE(mesh.ok());
    REQUIRE(mat.ok());

    for (int round = 0; round < 4; ++round) {
        std::array<render::MeshInstanceId, 5> ids{};
        for (std::size_t i = 0; i < ids.size(); ++i) {
            auto made = device->create_mesh_instance(
                {.mesh = mesh.value(), .material = mat.value(), .transform = translation(0, 0, 0)});
            REQUIRE(made.ok());
            ids.at(i) = made.value();
        }
        CHECK(device->stats().persistent_instances == 5U);
        if (round % 2 == 0) {
            device->destroy_mesh_instance(ids.at(0));
            device->destroy_mesh_instance(ids.at(1));
            device->destroy_mesh_instance(ids.at(2));
            device->destroy_mesh_instance(ids.at(3));
            device->destroy_mesh_instance(ids.at(4));
        } else {
            device->destroy_mesh_instance(ids.at(0));
            device->destroy_mesh_instance(ids.at(2));
            device->destroy_mesh_instance(ids.at(1));
            device->destroy_mesh_instance(ids.at(4));
            device->destroy_mesh_instance(ids.at(3));
        }
        CHECK(device->stats().persistent_instances == 0U);
    }

    device->destroy_material(mat.value());
    device->destroy_mesh(mesh.value());
}

TEST_CASE("fixed-point pick_mesh_lod handles distances, orthogonal, bias, extremes and guards") {
    const Mat4 cam = render::look_at({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
    const Mat4 persp = render::perspective(90.0F, 1.0F, 0.1F, 500.0F);
    const Mat4 ortho = render::orthogonal(10.0F, 1.0F, 0.1F, 100.0F);
    const render::LodView view = render::make_lod_view(cam, persp, 100.0F, 1.0F);
    const render::LodView ortho_view = render::make_lod_view(cam, ortho, 100.0F, 1.0F);
    const render::LodView off_view = render::make_lod_view(cam, persp, 100.0F, 0.0F);
    const std::array<float, 3> low{-0.5F, -0.5F, -0.5F};
    const std::array<float, 3> high{0.5F, 0.5F, 0.5F};
    const std::array<float, 2> dists{0.1F, 0.5F};

    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -4.0F), low, high, dists, 1.0F,
                                render::kAutoLod, 3U) == 0U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -15.0F), low, high, dists, 1.0F,
                                render::kAutoLod, 3U) == 1U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, dists, 1.0F,
                                render::kAutoLod, 3U) == 2U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, dists, 0.0F,
                                render::kAutoLod, 3U) == 2U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, dists, 100.0F,
                                render::kAutoLod, 3U) == 0U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, 0.0F), low, high, dists, 1.0F,
                                render::kAutoLod, 3U) == 0U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, 0.0F), low, high, dists, 0.0F,
                                render::kAutoLod, 3U) == 2U);
    CHECK(render::pick_mesh_lod(off_view, translation(0.0F, 0.0F, -40.0F), low, high, dists, 1.0F,
                                render::kAutoLod, 3U) == 0U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, dists, 1.0F, 1U,
                                3U) == 1U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, {}, 1.0F,
                                render::kAutoLod, 3U) == 0U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, {}, 0.0F,
                                render::kAutoLod, 3U) == 0U);
    const std::array<float, 1> neg_sentinel{-1.0F};
    const std::array<float, 1> nan_sentinel{std::numeric_limits<float>::quiet_NaN()};
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, neg_sentinel,
                                0.0F, render::kAutoLod, 2U) == 0U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, nan_sentinel,
                                0.0F, render::kAutoLod, 2U) == 0U);
    const std::array<float, render::kMaxMeshLods> many_dists{0.1F, 0.2F, 0.3F, 0.4F, 0.5F, 0.6F,
                                                             0.7F, 0.8F, 0.9F, 1.0F, 1.1F, 1.2F,
                                                             1.3F, 1.4F, 1.5F, 1.6F};
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, many_dists, 0.0F,
                                render::kAutoLod,
                                render::kMaxMeshLods + 4U) == render::kMaxMeshLods - 1U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -40.0F), low, high, dists, 0.0F,
                                render::kAutoLod, 8U) == 2U);

    const std::array<float, 2> ortho_dists{0.05F, 0.2F};
    CHECK(render::pick_mesh_lod(ortho_view, translation(0.0F, 0.0F, -5.0F), low, high, ortho_dists,
                                1.0F, render::kAutoLod, 3U) == 1U);
    CHECK(render::pick_mesh_lod(ortho_view, translation(0.0F, 0.0F, -50.0F), low, high, ortho_dists,
                                1.0F, render::kAutoLod, 3U) == 1U);

    Mat4 zero_scale{};
    zero_scale[15] = 1.0F;
    CHECK(render::pick_mesh_lod(view, zero_scale, low, high, dists, 1.0F, render::kAutoLod, 3U) ==
          2U);
    CHECK(render::pick_mesh_lod(view, zero_scale, low, high, {}, 1.0F, render::kAutoLod, 3U) == 0U);
    CHECK(render::pick_mesh_lod(view, zero_scale, low, high, neg_sentinel, 1.0F, render::kAutoLod,
                                2U) == 0U);

    Mat4 subnormal_x = translation(0.0F, 0.0F, -4.0F);
    subnormal_x[0] = 1e-38F;
    const std::array<float, 1> daz_dist{0.09F};
    CHECK(render::pick_mesh_lod(view, subnormal_x, {3e38F, 0.0F, 0.0F}, {3e38F, 0.0F, 0.0F},
                                daz_dist, 1.0F, render::kAutoLod, 2U) == 0U);

    Mat4 huge_scale{};
    huge_scale[0] = 1e30F;
    huge_scale[5] = 1e30F;
    huge_scale[10] = 1e30F;
    huge_scale[14] = -30.0F;
    huge_scale[15] = 1.0F;
    const std::array<float, 2> huge_dists{0.1F, 1.0F};
    CHECK(render::pick_mesh_lod(view, huge_scale, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F},
                                huge_dists, 1e-30F, render::kAutoLod, 3U) == 1U);

    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -200.0F), low, high, dists,
                                std::numeric_limits<float>::quiet_NaN(), render::kAutoLod,
                                3U) == 0U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -200.0F), low, high, dists, -1.0F,
                                render::kAutoLod, 3U) == 0U);
    CHECK(render::pick_mesh_lod(view, translation(0.0F, 0.0F, -200.0F), low, high, dists,
                                std::numeric_limits<float>::infinity(), render::kAutoLod,
                                3U) == 0U);
}

TEST_CASE("multi-LOD detail::cull_meshes compacts per-instance LODs and reuses camera LOD for "
          "shadows") {
    std::vector<std::uint32_t> records;
    const render::detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    render::detail::push_cull_record(records, translation(0.0F, 0.0F, -5.0F), unit, 1.0F,
                                     render::kAutoLod, false);
    render::detail::push_cull_record(records, translation(0.0F, 0.0F, -40.0F), unit, 1.0F,
                                     render::kAutoLod, false);
    render::detail::push_cull_record(records, translation(0.0F, 0.0F, 50.0F), unit, 1.0F,
                                     render::kAutoLod, false);
    render::detail::push_cull_record(records, translation(0.0F, 0.0F, -40.0F), unit, 1.0F, 0U,
                                     false);
    const Mat4 cam = render::look_at({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
    const Mat4 persp = render::perspective(90.0F, 1.0F, 0.1F, 500.0F);
    const render::LodView view = render::make_lod_view(cam, persp, 100.0F, 1.0F);
    std::vector<std::uint32_t> frame_data;
    render::detail::push_cull_pass(frame_data, render::multiply(persp, cam), false);
    render::detail::push_cull_pass(frame_data, render::orthogonal(120.0F, 1.0F, -100.0F, 100.0F),
                                   true);
    render::detail::push_cull_lod_entry(frame_data, {.first = 0U, .count = 36U}, 0.0F);
    render::detail::push_cull_lod_entry(frame_data, {.first = 36U, .count = 12U}, 0.5F);
    const std::vector<std::uint32_t> active_slots{0U, 1U, 2U, 3U};
    const std::vector<std::array<std::uint32_t, 2>> meta{{0U, 2U}, {0U, 2U}, {0U, 2U}, {0U, 2U}};
    const std::vector<std::size_t> order{0U, 1U, 2U, 3U, 0U, 1U, 2U, 3U};
    const std::vector<render::detail::CullRun> runs{
        {.first = 0U,
         .count = 4U,
         .pass = 0U,
         .lod_offset = 0U,
         .lod_count = 2U,
         .arg_offset = 0U,
         .list_offset = 0U},
        {.first = 4U,
         .count = 4U,
         .pass = 1U,
         .lod_offset = 0U,
         .lod_count = 2U,
         .arg_offset = 2U,
         .list_offset = 8U},
        {.first = 8U,
         .count = 0U,
         .pass = 1U,
         .lod_offset = 0U,
         .lod_count = 2U,
         .arg_offset = 4U,
         .list_offset = 16U},
    };
    render::detail::push_cull_runs(frame_data, runs, active_slots, meta, order);
    const render::detail::CullUniforms uniforms{
        .counts = {4U, 3U, 2U, 0U},
        .offsets = {2U, 6U, 0U, 0U},
        .camera = {view.camera_pos[0], view.camera_pos[1], view.camera_pos[2], view.lod_scale}};
    const std::vector<std::uint32_t> out =
        render::detail::cull_meshes(records, frame_data, uniforms, 16U);
    REQUIRE(out.size() == render::detail::cull_output_words(4U, 2U, 6U, 16U));
    const std::uint32_t picked_at = render::detail::cull_picked_at(4U, 2U, 6U);
    CHECK(out.at(picked_at + 0U) == 0U);
    CHECK(out.at(picked_at + 1U) == 1U);
    CHECK(out.at(picked_at + 2U) == 1U);
    CHECK(out.at(picked_at + 3U) == 0U);
    CHECK(out.at(0U * 5U + 1U) == 2U);
    CHECK(out.at(1U * 5U + 1U) == 1U);
    CHECK(out.at(2U * 5U + 1U) == 2U);
    CHECK(out.at(3U * 5U + 1U) == 2U);
    CHECK(out.at(4U * 5U + 1U) == 0U);
    CHECK(out.at(5U * 5U + 1U) == 0U);
}

TEST_CASE("create_mesh validates lod_distances and kMaxMeshLods and MultiMesh picks per-instance "
          "LODs") {
    const std::vector<Vertex3D> verts = square();
    const std::array<std::uint32_t, 3> lod1{0U, 1U, 2U};
    const std::array<std::span<const std::uint32_t>, 1> one_lod{lod1};
    const std::array<float, 1> good_dist{0.5F};
    const std::array<float, 2> wrong_count{0.5F, 0.1F};
    const std::array<float, 1> neg_dist{-0.1F};
    std::vector<std::span<const std::uint32_t>> too_many(render::kMaxMeshLods, lod1);

    std::vector<std::unique_ptr<RenderDevice>> devices;
    devices.push_back(render::create_null_device());
    for (auto& device : slash::test::drawing_devices()) {
        devices.push_back(std::move(device));
    }
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        CHECK_FALSE(device->create_mesh(verts, kSquareIndices, too_many).ok());
        CHECK_FALSE(device->create_mesh(verts, kSquareIndices, one_lod, wrong_count).ok());
        CHECK_FALSE(device->create_mesh(verts, kSquareIndices, one_lod, neg_dist).ok());
        auto mesh = device->create_mesh(verts, kSquareIndices, one_lod, good_dist);
        REQUIRE(mesh.ok());
        auto mat = device->create_material({});
        REQUIRE(mat.ok());
        auto target = device->create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(target.ok());
        const std::array<Mat4, 2> xforms{translation(0.0F, 0.0F, -5.0F),
                                         translation(0.0F, 0.0F, -200.0F)};
        CHECK_FALSE(device
                        ->create_mesh_instances({.mesh = mesh.value(),
                                                 .material = mat.value(),
                                                 .transforms = xforms,
                                                 .lod = render::kAutoLod,
                                                 .lod_bias = -1.0F})
                        .ok());
        auto inst = device->create_mesh_instances({.mesh = mesh.value(),
                                                   .material = mat.value(),
                                                   .transforms = xforms,
                                                   .lod = render::kAutoLod,
                                                   .lod_bias = 1.0F});
        REQUIRE(inst.ok());
        const std::uint64_t before_tris = device->stats().triangles;
        render::Scene3D scene;
        scene.camera = render::look_at({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(90.0F, 1.0F, 0.1F, 500.0F);
        scene.mesh_lod_threshold = 1.0F;
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        REQUIRE(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().triangles - before_tris == 3U);

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("detail::cull_meshes returns LOD 0 for negative sentinel distances even when bias or "
          "scale is zero") {
    const render::detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    Mat4 zero_scale{};
    zero_scale[14] = -40.0F;
    zero_scale[15] = 1.0F;
    std::vector<std::uint32_t> records;
    render::detail::push_cull_record(records, translation(0.0F, 0.0F, -40.0F), unit, 0.0F,
                                     render::kAutoLod, false);
    render::detail::push_cull_record(records, zero_scale, unit, 1.0F, render::kAutoLod, false);
    const Mat4 cam = render::look_at({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
    const Mat4 persp = render::perspective(90.0F, 1.0F, 0.1F, 500.0F);
    const render::LodView view = render::make_lod_view(cam, persp, 100.0F, 1.0F);
    std::vector<std::uint32_t> frame_data;
    render::detail::push_cull_pass(frame_data, render::multiply(persp, cam), false);
    render::detail::push_cull_lod_entry(frame_data, {.first = 0U, .count = 6U}, 0.0F);
    render::detail::push_cull_lod_entry(frame_data, {.first = 6U, .count = 3U}, -1.0F);
    const std::vector<std::uint32_t> active_slots{0U, 1U};
    const std::vector<std::array<std::uint32_t, 2>> meta{{0U, 2U}, {0U, 2U}};
    const std::vector<std::size_t> order{0U, 1U};
    const std::vector<render::detail::CullRun> runs{{.first = 0U,
                                                     .count = 2U,
                                                     .pass = 0U,
                                                     .lod_offset = 0U,
                                                     .lod_count = 2U,
                                                     .arg_offset = 0U,
                                                     .list_offset = 0U}};
    render::detail::push_cull_runs(frame_data, runs, active_slots, meta, order);
    const render::detail::CullUniforms uniforms{
        .counts = {2U, 1U, 1U, 0U},
        .offsets = {2U, 2U, 0U, 0U},
        .camera = {view.camera_pos[0], view.camera_pos[1], view.camera_pos[2], view.lod_scale}};
    const std::vector<std::uint32_t> out =
        render::detail::cull_meshes(records, frame_data, uniforms, 4U);
    const std::uint32_t picked_at = render::detail::cull_picked_at(2U, 1U, 2U);
    CHECK(out.at(picked_at + 0U) == 0U);
    CHECK(out.at(picked_at + 1U) == 0U);
}

TEST_CASE("auto LOD uses target frame_width_ under FSR2 across draw_mesh and draw_mesh_instance") {
    const std::vector<Vertex3D> verts = square();
    const std::array<std::uint32_t, 3> lod1{0U, 1U, 2U};
    const std::array<std::span<const std::uint32_t>, 1> one_lod{lod1};
    const std::array<float, 1> dist{0.3F};
    std::vector<std::unique_ptr<RenderDevice>> devices;
    devices.push_back(render::create_null_device());
    for (auto& device : slash::test::drawing_devices()) {
        devices.push_back(std::move(device));
    }
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        auto mesh = device->create_mesh(verts, kSquareIndices, one_lod, dist);
        auto mat = device->create_material({});
        auto target = device->create_texture({.width = 100, .height = 100, .render_target = true});
        REQUIRE(mesh.ok());
        REQUIRE(mat.ok());
        REQUIRE(target.ok());
        const Mat4 xf = translation(0.0F, 0.0F, -10.5F);
        auto inst = device->create_mesh_instance({.mesh = mesh.value(),
                                                  .material = mat.value(),
                                                  .transform = xf,
                                                  .lod = render::kAutoLod,
                                                  .lod_bias = 1.0F});
        REQUIRE(inst.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(90.0F, 1.0F, 0.1F, 500.0F);
        scene.mesh_lod_threshold = 1.0F;
        scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F};
        const std::uint64_t before_draw = device->stats().triangles;
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        REQUIRE(device
                    ->draw_mesh(mesh.value(), xf, {}, 1U, render::ShadowCasting::On, std::nullopt,
                                render::kAutoLod, 1.0F)
                    .ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().triangles - before_draw == 2U);

        const std::uint64_t before_inst = device->stats().triangles;
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        REQUIRE(device->draw_mesh_instance(inst.value()).ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().triangles - before_inst == 2U);

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

namespace {

std::vector<Vertex3D> multi_lod_verts() {
    const auto make_v = [](float x, float y, float z) {
        return Vertex3D{.position = {x, y, z},
                        .normal = {0.0F, 0.0F, 1.0F},
                        .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                        .uv = {x + 0.5F, 0.5F - y},
                        .rgba = {255, 255, 255, 255}};
    };
    return {
        make_v(-0.5F, -0.5F, 0.0F), make_v(0.5F, -0.5F, 0.0F),   make_v(-0.5F, 0.5F, 0.0F),
        make_v(0.5F, 0.5F, 0.0F),   make_v(-0.5F, -0.18F, 0.0F), make_v(0.5F, -0.18F, 0.0F),
        make_v(-0.5F, 0.18F, 0.0F), make_v(0.5F, 0.18F, 0.0F),   make_v(-0.18F, -0.5F, 0.0F),
        make_v(0.18F, -0.5F, 0.0F), make_v(0.0F, 0.5F, 0.0F),
    };
}

const std::vector<std::uint32_t> kLod0Full{0U, 1U, 2U, 2U, 1U, 3U};
const std::vector<std::uint32_t> kLod1Bar{4U, 5U, 6U, 6U, 5U, 7U};
const std::vector<std::uint32_t> kLod2Sliver{8U, 9U, 10U};

}

TEST_CASE("multi-LOD MultiMeshInstanceDesc renders distinct per-instance LODs in one run with "
          "zero camera-move uploads") {
    const std::vector<Vertex3D> verts = multi_lod_verts();
    const std::array<std::span<const std::uint32_t>, 2> lods{kLod1Bar, kLod2Sliver};
    const std::array<float, 2> dists{0.10F, 0.25F};
    const std::array<Mat4, 3> xforms{translation(-1.4F, 0.0F, -2.5F),
                                     translation(0.0F, 0.0F, -7.0F),
                                     translation(3.2F, 0.0F, -20.0F)};
    const render::Material3D mat_desc{.albedo = {0.95F, 0.35F, 0.15F, 1.0F},
                                      .roughness = 0.6F,
                                      .cull = render::CullMode::Disabled};
    const Mat4 proj = render::perspective(70.0F, 2.0F, 0.1F, 100.0F);
    const Mat4 cam0 = render::look_at({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
    const Mat4 cam1 = render::look_at({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
    const Mat4 cam2 = render::look_at({0.0F, 0.0F, 15.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});

    const auto expected_tris = [&](const Mat4& cam) {
        const render::LodView view = render::make_lod_view(cam, proj, 128.0F, 1.0F);
        std::array<std::uint32_t, 3> picked{};
        std::uint64_t total = 0;
        for (std::size_t i = 0; i < xforms.size(); ++i) {
            picked.at(i) =
                render::pick_mesh_lod(view, xforms.at(i), {-0.5F, -0.5F, 0.0F}, {0.5F, 0.5F, 0.0F},
                                      dists, 1.0F, render::kAutoLod, 3U);
            total += picked.at(i) == 2U ? 1U : 2U;
        }
        return std::pair{picked, total};
    };
    const auto [p0, t0] = expected_tris(cam0);
    REQUIRE(p0[0] == 0U);
    REQUIRE(p0[1] == 1U);
    REQUIRE(p0[2] == 2U);

    std::optional<Image> sw_img;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto mesh = device->create_mesh(verts, kLod0Full, lods, dists);
        auto mat = device->create_material(mat_desc);
        auto target = device->create_texture({.width = 128, .height = 64, .render_target = true});
        REQUIRE(mesh.ok());
        REQUIRE(mat.ok());
        REQUIRE(target.ok());
        auto inst = device->create_mesh_instances({.mesh = mesh.value(),
                                                   .material = mat.value(),
                                                   .transforms = xforms,
                                                   .lod = render::kAutoLod,
                                                   .lod_bias = 1.0F});
        REQUIRE(inst.ok());

        const auto render_cam = [&](const Mat4& cam, std::optional<std::uint32_t> override_lod) {
            render::Scene3D scene;
            scene.camera = cam;
            scene.projection = proj;
            scene.ambient = {0.5F, 0.5F, 0.5F};
            scene.lights = {{.type = render::LightType::Directional,
                             .color = {1.0F, 1.0F, 1.0F},
                             .direction = {0.0F, 0.0F, -1.0F}}};
            scene.mesh_lod_threshold = 1.0F;
            const auto before_uploads = device->stats().scene_instance_uploads;
            const auto before_draws = device->stats().draws;
            const auto before_tris = device->stats().triangles;
            REQUIRE(
                device
                    ->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            REQUIRE(device->draw_mesh_instance(inst.value(), {.lod = override_lod}).ok());
            REQUIRE(device->end_frame().ok());
            const auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            return std::tuple{img.value(), device->stats().scene_instance_uploads - before_uploads,
                              device->stats().draws - before_draws,
                              device->stats().triangles - before_tris};
        };

        const auto [auto0, up0, dr0, tr0] = render_cam(cam0, std::nullopt);
        CHECK(dr0 == 1U);
        CHECK(tr0 == t0);
        if (!sw_img) {
            sw_img = auto0;
            CHECK(lit(*sw_img) > 100);
            const auto [pin0, up_p0, dr_p0, tr_p0] = render_cam(cam0, 0U);
            const auto [pin1, up_p1, dr_p1, tr_p1] = render_cam(cam0, 1U);
            const auto [pin2, up_p2, dr_p2, tr_p2] = render_cam(cam0, 2U);
            (void)up_p0;
            (void)dr_p0;
            (void)tr_p0;
            (void)up_p1;
            (void)dr_p1;
            (void)tr_p1;
            (void)up_p2;
            (void)dr_p2;
            (void)tr_p2;
            CHECK(differing(auto0, pin0) > 0);
            CHECK(differing(auto0, pin1) > 0);
            CHECK(differing(auto0, pin2) > 0);
        } else {
            CHECK(differing(auto0, *sw_img) <= 12);
        }

        const auto [auto1, up1, dr1, tr1] = render_cam(cam1, std::nullopt);
        const auto [auto2, up2, dr2, tr2] = render_cam(cam2, std::nullopt);
        (void)auto1;
        (void)auto2;
        (void)up0;
        CHECK(dr1 == 1U);
        CHECK(dr2 == 1U);
        CHECK(tr1 == expected_tris(cam1).second);
        CHECK(tr2 == expected_tris(cam2).second);
        if (device->gpu_culling()) {
            CHECK(up1 == 0U);
            CHECK(up2 == 0U);
        }

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("same mesh draws at different distances share one run across camera, shadow, ortho, "
          "and lod_bias") {
    const std::vector<Vertex3D> verts = multi_lod_verts();
    const std::vector<Vertex3D> floor_verts = square();
    const std::array<std::span<const std::uint32_t>, 2> lods{kLod1Bar, kLod2Sliver};
    const std::array<float, 2> dists{0.11F, 0.22F};
    const render::Material3D mat_desc{
        .albedo = {0.3F, 0.7F, 0.95F, 1.0F}, .roughness = 0.6F, .cull = render::CullMode::Disabled};
    const render::Material3D floor_desc{.albedo = {0.85F, 0.85F, 0.85F, 1.0F}, .roughness = 0.9F};

    const Mat4 near_xf = translation(-1.2F, 0.7F, -2.5F);
    const Mat4 mid_xf = translation(0.2F, 0.7F, -7.0F);
    const Mat4 bias0_xf = translation(1.5F, 0.7F, -2.5F);
    const Mat4 bias_big_xf = translation(-0.2F, 1.4F, -12.0F);
    const Mat4 behind_xf = translation(0.0F, 2.5F, 9.0F);

    render::Scene3D persp_scene;
    persp_scene.camera =
        render::look_at({0.0F, 2.0F, 2.0F}, {0.0F, 0.3F, -4.0F}, {0.0F, 1.0F, 0.0F});
    persp_scene.projection = render::perspective(65.0F, 1.0F, 0.1F, 80.0F);
    persp_scene.ambient = {0.2F, 0.2F, 0.2F};
    persp_scene.mesh_lod_threshold = 1.0F;
    persp_scene.shadows.directional_quality = render::ShadowQuality::Hard;
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.color = {1.0F, 1.0F, 1.0F};
    sun.energy = 1.5F;
    sun.direction = {0.0F, -0.212F, -0.977F};
    sun.shadow = true;
    sun.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    persp_scene.lights = {sun};

    const render::LodView view = render::make_lod_view(persp_scene.camera, persp_scene.projection,
                                                       64.0F, persp_scene.mesh_lod_threshold);
    const std::uint32_t behind_lod =
        render::pick_mesh_lod(view, behind_xf, {-0.5F, -0.5F, 0.0F}, {0.5F, 0.5F, 0.0F}, dists,
                              1.0F, render::kAutoLod, 3U);
    REQUIRE(behind_lod > 0U);
    REQUIRE_FALSE(render::detail::box_in_view(
        render::multiply(render::multiply(persp_scene.projection, persp_scene.camera), behind_xf),
        {-0.5F, -0.5F, 0.0F}, {0.5F, 0.5F, 0.0F}, false));

    std::optional<Image> expected_persp;
    std::optional<Image> expected_ortho;
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto mesh = device->create_mesh(verts, kLod0Full, lods, dists);
        auto floor_mesh = device->create_mesh(floor_verts, kSquareIndices);
        auto mat = device->create_material(mat_desc);
        auto floor_mat = device->create_material(floor_desc);
        auto target = device->create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(mesh.ok());
        REQUIRE(floor_mesh.ok());
        REQUIRE(mat.ok());
        REQUIRE(floor_mat.ok());
        REQUIRE(target.ok());

        auto i_floor = device->create_mesh_instance({.mesh = floor_mesh.value(),
                                                     .material = floor_mat.value(),
                                                     .transform = floor_transform(),
                                                     .shadows = render::ShadowCasting::Off});
        auto i_near = device->create_mesh_instance({.mesh = mesh.value(),
                                                    .material = mat.value(),
                                                    .transform = near_xf,
                                                    .lod = render::kAutoLod,
                                                    .lod_bias = 1.0F});
        auto i_mid = device->create_mesh_instance({.mesh = mesh.value(),
                                                   .material = mat.value(),
                                                   .transform = mid_xf,
                                                   .lod = render::kAutoLod,
                                                   .lod_bias = 1.0F});
        auto i_bias0 = device->create_mesh_instance({.mesh = mesh.value(),
                                                     .material = mat.value(),
                                                     .transform = bias0_xf,
                                                     .lod = render::kAutoLod,
                                                     .lod_bias = 0.0F});
        auto i_bias_big = device->create_mesh_instance({.mesh = mesh.value(),
                                                        .material = mat.value(),
                                                        .transform = bias_big_xf,
                                                        .lod = render::kAutoLod,
                                                        .lod_bias = 100.0F});
        auto i_behind = device->create_mesh_instance({.mesh = mesh.value(),
                                                      .material = mat.value(),
                                                      .transform = behind_xf,
                                                      .lod = render::kAutoLod,
                                                      .lod_bias = 1.0F});
        REQUIRE(i_floor.ok());
        REQUIRE(i_near.ok());
        REQUIRE(i_mid.ok());
        REQUIRE(i_bias0.ok());
        REQUIRE(i_bias_big.ok());
        REQUIRE(i_behind.ok());

        const auto run_scene = [&](const render::Scene3D& scene, bool with_behind,
                                   std::optional<std::uint32_t> behind_override) {
            REQUIRE(
                device
                    ->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            REQUIRE(device->draw_mesh_instance(i_floor.value()).ok());
            REQUIRE(device->draw_mesh_instance(i_near.value()).ok());
            REQUIRE(device->draw_mesh_instance(i_mid.value()).ok());
            REQUIRE(device->draw_mesh_instance(i_bias0.value()).ok());
            REQUIRE(device->draw_mesh_instance(i_bias_big.value()).ok());
            if (with_behind) {
                REQUIRE(
                    device->draw_mesh_instance(i_behind.value(), {.lod = behind_override}).ok());
            }
            REQUIRE(device->end_frame().ok());
            auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            return img.value();
        };

        const Image p_auto = run_scene(persp_scene, true, std::nullopt);
        const Image p_pin = run_scene(persp_scene, true, behind_lod);
        const Image p_no_behind = run_scene(persp_scene, false, std::nullopt);
        CHECK(differing(p_auto, p_pin) == 0);
        CHECK(differing(p_auto, p_no_behind) > 0);
        if (!expected_persp) {
            expected_persp = p_auto;
            CHECK(lit(*expected_persp) > 200);
        } else {
            CHECK(differing(p_auto, *expected_persp) <= 24);
        }

        render::Scene3D ortho_scene = persp_scene;
        ortho_scene.camera =
            render::look_at({0.0F, 4.0F, 12.0F}, {0.0F, 0.3F, -2.0F}, {0.0F, 1.0F, 0.0F});
        ortho_scene.projection = render::orthogonal(8.0F, 1.0F, 0.1F, 80.0F);
        const render::LodView o_view = render::make_lod_view(
            ortho_scene.camera, ortho_scene.projection, 64.0F, ortho_scene.mesh_lod_threshold);
        const auto pick_o = [&](const Mat4& xf, float bias) {
            return render::pick_mesh_lod(o_view, xf, {-0.5F, -0.5F, 0.0F}, {0.5F, 0.5F, 0.0F},
                                         dists, bias, render::kAutoLod, 3U);
        };
        const Image o_auto = run_scene(ortho_scene, true, std::nullopt);
        REQUIRE(device
                    ->begin_frame(
                        {.target = target.value(), .clear = {0, 0, 0, 1}, .scene = ortho_scene})
                    .ok());
        REQUIRE(device->draw_mesh_instance(i_floor.value()).ok());
        REQUIRE(device->draw_mesh_instance(i_near.value(), {.lod = pick_o(near_xf, 1.0F)}).ok());
        REQUIRE(device->draw_mesh_instance(i_mid.value(), {.lod = pick_o(mid_xf, 1.0F)}).ok());
        REQUIRE(device->draw_mesh_instance(i_bias0.value(), {.lod = pick_o(bias0_xf, 0.0F)}).ok());
        REQUIRE(device->draw_mesh_instance(i_bias_big.value(), {.lod = pick_o(bias_big_xf, 100.0F)})
                    .ok());
        REQUIRE(
            device->draw_mesh_instance(i_behind.value(), {.lod = pick_o(behind_xf, 1.0F)}).ok());
        REQUIRE(device->end_frame().ok());
        const auto o_pin = device->read_texture(target.value());
        REQUIRE(o_pin.ok());
        CHECK(differing(o_auto, o_pin.value()) == 0);
        if (!expected_ortho) {
            expected_ortho = o_auto;
            CHECK(lit(*expected_ortho) > 200);
        } else {
            CHECK(differing(o_auto, *expected_ortho) <= 24);
        }

        device->destroy_mesh_instance(i_floor.value());
        device->destroy_mesh_instance(i_near.value());
        device->destroy_mesh_instance(i_mid.value());
        device->destroy_mesh_instance(i_bias0.value());
        device->destroy_mesh_instance(i_bias_big.value());
        device->destroy_mesh_instance(i_behind.value());
        device->destroy_material(mat.value());
        device->destroy_material(floor_mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_mesh(floor_mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("pinned draw override, custom spatial vertex shader, SDFGI, and ray shadows agree on "
          "auto LOD selection") {
    const std::vector<Vertex3D> verts = multi_lod_verts();
    const std::vector<Vertex3D> floor_verts = square();
    const std::array<std::span<const std::uint32_t>, 2> lods{kLod1Bar, kLod2Sliver};
    const std::array<float, 2> dists{0.08F, 0.25F};
    const render::Material3D mat_desc{
        .albedo = {0.9F, 0.7F, 0.2F, 1.0F}, .roughness = 0.5F, .cull = render::CullMode::Disabled};
    const render::Material3D floor_desc{.albedo = {0.85F, 0.85F, 0.85F, 1.0F}, .roughness = 0.9F};

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 1.0F, 0.0F}, {0.0F, 0.3F, -4.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(65.0F, 1.0F, 0.1F, 60.0F);
    scene.ambient = {0.25F, 0.25F, 0.25F};
    scene.mesh_lod_threshold = 1.0F;
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.color = {1.0F, 1.0F, 1.0F};
    sun.energy = 1.5F;
    sun.direction = {0.3F, -1.0F, -0.3F};
    sun.shadow = true;
    sun.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    scene.lights = {sun};

#ifndef __EMSCRIPTEN__
    render::ShaderSource source;
    source.code = R"(
void vertex() {
    VERTEX.y += 0.05;
}
void fragment() {
    ALBEDO = float3(0.2, 0.9, 0.4);
}
)";
    source.type = render::ShaderType::Spatial;
    auto compiled = slash::shader_compiler::compile(source);
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
#endif

    const Mat4 xf_far = translation(0.0F, 0.5F, -6.0F);
    const render::LodView view =
        render::make_lod_view(scene.camera, scene.projection, 48.0F, scene.mesh_lod_threshold);
    const std::uint32_t expected_lod = render::pick_mesh_lod(
        view, xf_far, {-0.5F, -0.5F, 0.0F}, {0.5F, 0.5F, 0.0F}, dists, 1.0F, render::kAutoLod, 3U);
    REQUIRE(expected_lod > 0U);

    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto mesh = device->create_mesh(verts, kLod0Full, lods, dists);
        auto floor_mesh = device->create_mesh(floor_verts, kSquareIndices);
        auto mat = device->create_material(mat_desc);
        auto target_a = device->create_texture({.width = 48, .height = 48, .render_target = true});
        auto target_b = device->create_texture({.width = 48, .height = 48, .render_target = true});
        REQUIRE(mesh.ok());
        REQUIRE(floor_mesh.ok());
        REQUIRE(mat.ok());
        REQUIRE(target_a.ok());
        REQUIRE(target_b.ok());

        auto inst = device->create_mesh_instance({.mesh = mesh.value(),
                                                  .material = mat.value(),
                                                  .transform = xf_far,
                                                  .lod = render::kAutoLod,
                                                  .lod_bias = 1.0F});
        REQUIRE(inst.ok());

        const auto compare_auto_vs_pin = [&](const render::Scene3D& s, int frames) {
            for (int f = 0; f < frames; ++f) {
                REQUIRE(device
                            ->begin_frame(
                                {.target = target_a.value(), .clear = {0, 0, 0, 1}, .scene = s})
                            .ok());
                REQUIRE(device
                            ->draw_mesh(floor_mesh.value(), floor_transform(), floor_desc, 1U,
                                        render::ShadowCasting::Off)
                            .ok());
                REQUIRE(device->draw_mesh_instance(inst.value()).ok());
                REQUIRE(device->end_frame().ok());

                REQUIRE(device
                            ->begin_frame(
                                {.target = target_b.value(), .clear = {0, 0, 0, 1}, .scene = s})
                            .ok());
                REQUIRE(device
                            ->draw_mesh(floor_mesh.value(), floor_transform(), floor_desc, 1U,
                                        render::ShadowCasting::Off)
                            .ok());
                REQUIRE(device->draw_mesh_instance(inst.value(), {.lod = expected_lod}).ok());
                REQUIRE(device->end_frame().ok());
            }
            auto img_a = device->read_texture(target_a.value());
            auto img_b = device->read_texture(target_b.value());
            REQUIRE(img_a.ok());
            REQUIRE(img_b.ok());
            CHECK(differing(img_a.value(), img_b.value()) == 0);
        };

        compare_auto_vs_pin(scene, 1);

        render::Scene3D sdfgi_scene = scene;
        sdfgi_scene.sdfgi.enabled = true;
        sdfgi_scene.sdfgi.cascades = 1;
        sdfgi_scene.sdfgi.cascade_size = 32;
        sdfgi_scene.sdfgi.min_cell_size = 0.5F;
        sdfgi_scene.sdfgi.frames_to_converge = 2;
        sdfgi_scene.sdfgi.read_sky_light = false;
        compare_auto_vs_pin(sdfgi_scene, 2);

        render::Scene3D ray_scene = scene;
        ray_scene.ray_tracing.shadows = true;
        compare_auto_vs_pin(ray_scene, 1);

#ifndef __EMSCRIPTEN__
        auto shader = device->create_shader(compiled.value());
        REQUIRE(shader.ok());
        render::Material3D game_mat;
        game_mat.shader = shader.value();
        game_mat.cull = render::CullMode::Disabled;
        REQUIRE(
            device->begin_frame({.target = target_a.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        REQUIRE(device
                    ->draw_mesh(mesh.value(), xf_far, game_mat, 1U, render::ShadowCasting::On,
                                std::nullopt, render::kAutoLod, 1.0F)
                    .ok());
        REQUIRE(device->end_frame().ok());
        REQUIRE(
            device->begin_frame({.target = target_b.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                .ok());
        REQUIRE(device
                    ->draw_mesh(mesh.value(), xf_far, game_mat, 1U, render::ShadowCasting::On,
                                std::nullopt, expected_lod, 1.0F)
                    .ok());
        REQUIRE(device->end_frame().ok());
        auto game_a = device->read_texture(target_a.value());
        auto game_b = device->read_texture(target_b.value());
        REQUIRE(game_a.ok());
        REQUIRE(game_b.ok());
        CHECK(differing(game_a.value(), game_b.value()) == 0);
        device->destroy_shader(shader.value());
#endif

        device->destroy_mesh_instance(inst.value());
        device->destroy_material(mat.value());
        device->destroy_mesh(mesh.value());
        device->destroy_mesh(floor_mesh.value());
        device->destroy_texture(target_a.value());
        device->destroy_texture(target_b.value());
    }
}

TEST_CASE("destroying a multi-LOD mesh mid-frame preserves distinct LOD draws and shadows") {
    const std::vector<Vertex3D> verts = multi_lod_verts();
    const std::vector<Vertex3D> floor_verts = square();
    const std::array<std::span<const std::uint32_t>, 2> lods{kLod1Bar, kLod2Sliver};
    const std::array<float, 2> dists{0.08F, 0.25F};
    const render::Material3D mat_desc{
        .albedo = {0.9F, 0.3F, 0.2F, 1.0F}, .roughness = 0.6F, .cull = render::CullMode::Disabled};
    const render::Material3D floor_desc{.albedo = {0.85F, 0.85F, 0.85F, 1.0F}, .roughness = 0.9F};

    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.8F, 3.2F}, {0.0F, 0.3F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(55.0F, 1.0F, 0.1F, 40.0F);
    scene.ambient = {0.25F, 0.25F, 0.25F};
    render::Light3D sun;
    sun.type = render::LightType::Directional;
    sun.color = {1.0F, 1.0F, 1.0F};
    sun.energy = 1.5F;
    sun.direction = {0.25F, -1.0F, -0.35F};
    sun.shadow = true;
    sun.shadow_mode = render::DirectionalShadowMode::Orthogonal;
    scene.lights = {sun};

    const Mat4 xf_left = translation(-0.9F, 0.5F, 0.0F);
    const Mat4 xf_mid = translation(0.0F, 0.5F, 0.0F);
    const Mat4 xf_right = translation(0.9F, 0.5F, 0.0F);

    std::vector<std::unique_ptr<RenderDevice>> devices = slash::test::drawing_devices();
    REQUIRE(!devices.empty());
    std::optional<Image> expected_software;
    for (auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 64, .height = 64, .render_target = true});
        auto floor_mesh = device->create_mesh(floor_verts, kSquareIndices);
        REQUIRE(target.ok());
        REQUIRE(floor_mesh.ok());

        const auto render_case = [&](std::uint32_t mid_lod, bool destroy_before_end) {
            auto mesh = device->create_mesh(verts, kLod0Full, lods, dists);
            REQUIRE(mesh.ok());
            REQUIRE(
                device
                    ->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            REQUIRE(device
                        ->draw_mesh(floor_mesh.value(), floor_transform(), floor_desc, 1U,
                                    render::ShadowCasting::Off)
                        .ok());
            REQUIRE(device
                        ->draw_mesh(mesh.value(), xf_left, mat_desc, 1U, render::ShadowCasting::On,
                                    std::nullopt, 0U)
                        .ok());
            REQUIRE(device
                        ->draw_mesh(mesh.value(), xf_mid, mat_desc, 1U, render::ShadowCasting::On,
                                    std::nullopt, mid_lod)
                        .ok());
            REQUIRE(device
                        ->draw_mesh(mesh.value(), xf_right, mat_desc, 1U, render::ShadowCasting::On,
                                    std::nullopt, 0U)
                        .ok());
            if (destroy_before_end) {
                device->destroy_mesh(mesh.value());
            }
            REQUIRE(device->end_frame().ok());
            if (!destroy_before_end) {
                device->destroy_mesh(mesh.value());
            }
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            return image.value();
        };

        const Image alive = render_case(1U, false);
        const Image all_lod0 = render_case(0U, false);
        const Image destroyed = render_case(1U, true);
        CHECK(differing(destroyed, alive) == 0);
        CHECK(differing(destroyed, all_lod0) > 20);
        if (!expected_software) {
            expected_software = destroyed;
        } else {
            CHECK(differing(destroyed, *expected_software) <= 16);
        }

        device->destroy_mesh(floor_mesh.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE(
    "detail::cull_meshes two-pass HZB occludes, rescues, and preserves shadows and bypasses") {
    constexpr std::uint32_t kW = 64U;
    constexpr std::uint32_t kH = 64U;
    const render::Mat4 vp = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    const render::detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    const render::Mat4 hidden_model = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.0F, 0.0F, -6.0F, 1};
    const render::Mat4 visible_model = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1.5F, 0.0F, -6.0F, 1};

    std::vector<float> occluded_depth(std::size_t{kW} * kH, 0.0F);
    for (std::uint32_t y = 16U; y < 48U; ++y) {
        for (std::uint32_t x = 16U; x < 48U; ++x) {
            occluded_depth[(std::size_t{y} * kW) + x] = 0.8F;
        }
    }
    std::vector<float> prev_pyr;
    render::detail::build_hzb_cpu(occluded_depth, kW, kH, prev_pyr);
    const render::detail::HzbPyramidView prev_hzb{
        .data = prev_pyr,
        .width = kW,
        .height = kH,
        .levels = render::detail::hzb_mip_levels(kW, kH),
        .offsets = render::detail::hzb_level_offsets(kW, kH),
    };
    const std::vector<float> clear_depth(std::size_t{kW} * kH, 0.0F);
    std::vector<float> curr_pyr;
    render::detail::build_hzb_cpu(clear_depth, kW, kH, curr_pyr);
    const render::detail::HzbPyramidView curr_hzb{
        .data = curr_pyr,
        .width = kW,
        .height = kH,
        .levels = render::detail::hzb_mip_levels(kW, kH),
        .offsets = render::detail::hzb_level_offsets(kW, kH),
    };

    std::vector<std::uint32_t> records;
    std::vector<render::detail::MeshInstanceUniforms> instances;
    const auto push_draw = [&](const Mat4& model, const Mat4& prev_model, bool rec_keep) {
        render::detail::push_cull_record(records, model, unit, 1.0F, render::kAutoLod, rec_keep);
        render::detail::MeshInstanceUniforms inst{};
        inst.model = model;
        inst.previous_model = prev_model;
        instances.push_back(inst);
    };
    push_draw(hidden_model, hidden_model, false);
    push_draw(visible_model, hidden_model, false);
    push_draw(hidden_model, hidden_model, false);
    push_draw(hidden_model, hidden_model, true);

    std::vector<std::uint32_t> frame_data;
    render::detail::push_cull_pass(frame_data, vp, false);
    render::detail::push_cull_pass(frame_data, vp, true);
    render::detail::push_cull_lod_entry(frame_data, {.first = 0U, .count = 6U}, 0.0F);
    render::detail::push_cull_lod_entry(frame_data, {.first = 6U, .count = 6U}, 1.0F);
    const std::array<render::detail::CullRun, 2> runs{{
        {.first = 0U,
         .count = 4U,
         .pass = 0U,
         .lod_offset = 0U,
         .lod_count = 2U,
         .arg_offset = 0U,
         .list_offset = 0U},
        {.first = 4U,
         .count = 4U,
         .pass = 1U,
         .lod_offset = 0U,
         .lod_count = 2U,
         .arg_offset = 2U,
         .list_offset = 8U},
    }};
    const std::array<std::uint32_t, 4> active_slots{0U, 1U, 2U, 3U};
    const std::array<std::array<std::uint32_t, 2>, 4> meta{{
        {0U, 2U | render::detail::kCullDrawHzbEligibleBit},
        {0U, 2U | render::detail::kCullDrawHzbEligibleBit},
        {0U, 2U},
        {0U, 2U | render::detail::kCullDrawHzbEligibleBit},
    }};
    const std::array<std::size_t, 8> order{0U, 1U, 2U, 3U, 0U, 1U, 2U, 3U};
    render::detail::push_cull_runs(frame_data, runs, active_slots, meta, order);

    render::detail::CullUniforms pass1_u{
        .counts = {4U, 2U, 2U, 0U},
        .offsets = {2U, 4U, 1U, 0U},
        .camera = {0.0F, 0.0F, 0.0F, 100.0F},
        .hzb_vp = vp,
        .hzb_dims = {prev_hzb.width, prev_hzb.height, prev_hzb.levels, 1U},
        .hzb_offsets = prev_hzb.offsets,
    };
    std::vector<std::uint32_t> out =
        render::detail::cull_meshes(records, frame_data, pass1_u, 16U, false, instances, &prev_hzb);
    const std::uint32_t flags_at = render::detail::cull_flags_at(4U);
    const std::uint32_t picked_at = render::detail::cull_picked_at(4U, 2U, 4U);
    const std::uint32_t pass2_at = render::detail::cull_pass2_flags_at(4U, 2U, 4U);

    CHECK(out[flags_at + 0U] == 0U);
    CHECK(out[pass2_at + 0U] == 1U);
    CHECK(out[flags_at + 1U] == 0U);
    CHECK(out[pass2_at + 1U] == 1U);
    CHECK(out[flags_at + 2U] == 1U);
    CHECK(out[pass2_at + 2U] == 0U);
    CHECK(out[flags_at + 3U] == 1U);
    CHECK(out[pass2_at + 3U] == 0U);

    for (std::uint32_t i = 0; i < 4U; ++i) {
        CHECK(out[flags_at + 4U + i] == 1U);
    }
    const std::uint32_t saved_shadow_lod0 = out[(2U * render::detail::kCullArgsWords) + 1U];
    const std::uint32_t saved_shadow_lod1 = out[(3U * render::detail::kCullArgsWords) + 1U];
    CHECK(saved_shadow_lod0 + saved_shadow_lod1 == 4U);
    const std::vector<std::uint32_t> saved_picked(
        out.begin() + static_cast<std::ptrdiff_t>(picked_at),
        out.begin() + static_cast<std::ptrdiff_t>(picked_at + 4U));

    render::detail::CullUniforms pass2_u = pass1_u;
    pass2_u.hzb_dims = {curr_hzb.width, curr_hzb.height, curr_hzb.levels, 2U};
    pass2_u.hzb_offsets = curr_hzb.offsets;
    render::detail::cull_meshes_pass2(records, frame_data, pass2_u, curr_hzb, out);

    CHECK(out[flags_at + 0U] == 1U);
    CHECK(out[pass2_at + 0U] == 0U);
    CHECK(out[flags_at + 1U] == 1U);
    CHECK(out[pass2_at + 1U] == 0U);
    CHECK(out[(2U * render::detail::kCullArgsWords) + 1U] == saved_shadow_lod0);
    CHECK(out[(3U * render::detail::kCullArgsWords) + 1U] == saved_shadow_lod1);
    for (std::uint32_t i = 0; i < 4U; ++i) {
        CHECK(out[picked_at + i] == saved_picked[i]);
    }
    CHECK(out[0U * render::detail::kCullArgsWords + 1U] +
              out[1U * render::detail::kCullArgsWords + 1U] ==
          4U);

    pass2_u.hzb_dims = {prev_hzb.width, prev_hzb.height, prev_hzb.levels, 2U};
    pass2_u.hzb_offsets = prev_hzb.offsets;
    out =
        render::detail::cull_meshes(records, frame_data, pass1_u, 16U, false, instances, &prev_hzb);
    render::detail::cull_meshes_pass2(records, frame_data, pass2_u, prev_hzb, out);
    CHECK(out[flags_at + 0U] == 0U);
    CHECK(out[pass2_at + 0U] == 1U);
    CHECK(out[flags_at + 1U] == 1U);
    CHECK(out[pass2_at + 1U] == 0U);
}

TEST_CASE("every device isolates camera_layer_mask and runs layer-filtered mesh passes") {
    const std::vector<Vertex3D> quad_verts = square();
    const auto make_unlit = [](float r, float g, float b) {
        render::Material3D mat;
        mat.albedo = {r, g, b, 1.0F};
        mat.unshaded = true;
        mat.cull = render::CullMode::Disabled;
        return mat;
    };
    const auto pixel_rgb = [](const Image& img, std::uint32_t x, std::uint32_t y) {
        const std::size_t at = ((static_cast<std::size_t>(y) * img.width) + x) * 4;
        return std::array<std::uint8_t, 3>{img.pixels.at(at), img.pixels.at(at + 1),
                                           img.pixels.at(at + 2)};
    };
    const auto base_scene = []() {
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        return scene;
    };
    const auto placed = [](float x, float y, float z, float scale = 2.0F) {
        return Mat4{scale, 0, 0, 0, 0, scale, 0, 0, 0, 0, 1, 0, x, y, z, 1};
    };

    SUBCASE("camera_layer_mask isolates excluded layers on every backend including OpenGL") {
        for (auto& device : slash::test::drawing_devices()) {
            CAPTURE(render::backend_name(device->backend()));
            auto target =
                device->create_texture({.width = 32, .height = 32, .render_target = true});
            auto mesh = device->create_mesh(quad_verts, kSquareIndices);
            REQUIRE(target.ok());
            REQUIRE(mesh.ok());
            render::Scene3D scene = base_scene();
            scene.camera_layer_mask = 1U;
            REQUIRE(
                device
                    ->begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                    .ok());
            CHECK(device->draw_mesh(mesh.value(), placed(0, 0, 0, 4.0F), make_unlit(0, 1, 0), 1U)
                      .ok());
            CHECK(device->draw_mesh(mesh.value(), placed(0, 0, 1.0F, 2.0F), make_unlit(1, 0, 0), 2U)
                      .ok());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            const auto center = pixel_rgb(image.value(), 16, 16);
            CHECK(center[0] < 20);
            CHECK(center[1] > 200);
            device->destroy_mesh(mesh.value());
            device->destroy_texture(target.value());
        }
    }

    const auto sw = render::create_software_device();
    for (auto& device : slash::test::hardware_devices()) {
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));

        SUBCASE("layer-filtered PostOpaque mesh pass and >64-draw uv1 override match software") {
            std::vector<std::uint8_t> split_tex(4 * 4 * 4, 0);
            for (std::size_t y = 0; y < 4; ++y) {
                for (std::size_t x = 0; x < 4; ++x) {
                    const std::size_t at = ((y * 4) + x) * 4;
                    split_tex.at(at) = x < 2 ? 255 : 0;
                    split_tex.at(at + 1) = x >= 2 ? 255 : 0;
                    split_tex.at(at + 3) = 255;
                }
            }
            const auto run = [&](RenderDevice& dev) {
                auto target =
                    dev.create_texture({.width = 32, .height = 32, .render_target = true});
                auto mesh = dev.create_mesh(quad_verts, kSquareIndices);
                auto tex = dev.create_texture(
                    {.width = 4, .height = 4, .filter = render::Filter::Nearest}, split_tex);
                REQUIRE(target.ok());
                REQUIRE(mesh.ok());
                REQUIRE(tex.ok());
                render::Material3D over = make_unlit(1.0F, 1.0F, 1.0F);
                over.albedo_texture = {.texture = tex.value(), .repeat = false};
                over.uv1_scale = {0.5F, 1.0F};
                over.uv1_offset = {0.5F, 0.0F};
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 0,
                                             .layer_mask = 2U,
                                             .output = render::kCompositorOutputScreen,
                                             .depth_test = true,
                                             .depth_write = false,
                                             .depth_compare = render::DepthCompare::Greater,
                                             .override_material = over});
                REQUIRE(dev.begin_frame(
                               {.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                            .ok());
                for (int i = 0; i < 64; ++i) {
                    CHECK(
                        dev.draw_mesh(mesh.value(), placed(0, 0, 0, 4.0F), make_unlit(0, 0, 1), 1U)
                            .ok());
                }
                for (int i = 0; i < 6; ++i) {
                    CHECK(dev.draw_mesh(mesh.value(), placed(0, 0, -1.0F, 2.0F),
                                        make_unlit(1, 0, 0), 2U)
                              .ok());
                }
                REQUIRE(dev.end_frame().ok());
                auto image = dev.read_texture(target.value());
                REQUIRE(image.ok());
                dev.destroy_texture(tex.value());
                dev.destroy_mesh(mesh.value());
                dev.destroy_texture(target.value());
                return image.value();
            };
            const Image expected = run(*sw);
            const Image actual = run(*device);
            CHECK(differing(expected, actual) <= 16);
            const auto center = pixel_rgb(actual, 16, 16);
            CHECK(center[0] < 30);
            CHECK(center[1] > 180);
            CHECK(center[2] < 30);
        }

        SUBCASE("depth_test false with depth_write true overwrites depth unconditionally") {
            const auto run = [&](RenderDevice& dev) {
                auto target =
                    dev.create_texture({.width = 32, .height = 32, .render_target = true});
                auto mesh = dev.create_mesh(quad_verts, kSquareIndices);
                REQUIRE(target.ok());
                REQUIRE(mesh.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 0,
                                             .layer_mask = 2U,
                                             .output = render::kCompositorOutputScreen,
                                             .depth_test = false,
                                             .depth_write = true});
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 1,
                                             .layer_mask = 4U,
                                             .output = render::kCompositorOutputScreen,
                                             .depth_test = true,
                                             .depth_write = false,
                                             .depth_compare = render::DepthCompare::Less});
                REQUIRE(dev.begin_frame(
                               {.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                            .ok());
                CHECK(dev.draw_mesh(mesh.value(), placed(0, 0, 0.8F, 4.0F), make_unlit(0, 0, 1), 1U)
                          .ok());
                CHECK(dev.draw_mesh(mesh.value(), placed(0, 0, 0.2F, 4.0F), make_unlit(1, 0, 0), 2U)
                          .ok());
                CHECK(dev.draw_mesh(mesh.value(), placed(0, 0, 0.5F, 4.0F), make_unlit(0, 1, 0), 4U)
                          .ok());
                REQUIRE(dev.end_frame().ok());
                auto image = dev.read_texture(target.value());
                REQUIRE(image.ok());
                dev.destroy_mesh(mesh.value());
                dev.destroy_texture(target.value());
                return image.value();
            };
            const Image expected = run(*sw);
            const Image actual = run(*device);
            CHECK(differing(expected, actual) <= 16);
            const auto center = pixel_rgb(actual, 16, 16);
            CHECK(center[0] < 30);
            CHECK(center[1] > 200);
        }

        SUBCASE("named mismatched lit clustered targets and history target execute cleanly") {
            auto target =
                device->create_texture({.width = 32, .height = 32, .render_target = true});
            auto mesh = device->create_mesh(quad_verts, kSquareIndices);
            REQUIRE(target.ok());
            REQUIRE(mesh.ok());
            render::Scene3D scene = base_scene();
            scene.camera_layer_mask = 1U;
            scene.ambient = {0.05F, 0.05F, 0.05F};
            render::Light3D point;
            point.type = render::LightType::Omni;
            point.position = {-0.75F, 0.65F, 1.0F};
            point.color = {1.0F, 0.35F, 0.2F};
            point.energy = 6.0F;
            point.range = 4.0F;
            render::Light3D spot;
            spot.type = render::LightType::Spot;
            spot.position = {0.75F, -0.65F, 1.2F};
            spot.direction = {0.0F, 0.0F, -1.0F};
            spot.color = {0.2F, 0.6F, 1.0F};
            spot.energy = 8.0F;
            spot.range = 5.0F;
            spot.spot_angle = 45.0F;
            scene.lights = {point, spot};
            scene.effect_textures.push_back({.name = "half_lit",
                                             .format = render::CompositorTextureFormat::Rgba16f,
                                             .scale = 0.5F,
                                             .history = true});
            scene.effect_textures.push_back({.name = "large_lit",
                                             .format = render::CompositorTextureFormat::Rgba16f,
                                             .width = 64,
                                             .height = 64,
                                             .history = true});
            scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                         .order = 0,
                                         .layer_mask = 2U,
                                         .output = 0,
                                         .clear_output = true,
                                         .depth_test = false,
                                         .depth_write = false});
            scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                         .order = 1,
                                         .layer_mask = 2U,
                                         .output = 1,
                                         .clear_output = true,
                                         .depth_test = false,
                                         .depth_write = false});
            render::Material3D lit_mat;
            lit_mat.albedo = {0.9F, 0.9F, 0.9F, 1.0F};
            lit_mat.roughness = 0.8F;
            lit_mat.cull = render::CullMode::Disabled;
            for (int frame = 0; frame < 2; ++frame) {
                scene.mesh_passes[0].clear_output = frame == 0;
                scene.mesh_passes[1].clear_output = frame == 0;
                REQUIRE(device
                            ->begin_frame(
                                {.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene})
                            .ok());
                CHECK(
                    device->draw_mesh(mesh.value(), placed(0, 0, -1, 4.0F), make_unlit(0, 1, 0), 1U)
                        .ok());
                CHECK(device->draw_mesh(mesh.value(), placed(0, 0, 0, 2.0F), lit_mat, 2U).ok());
                REQUIRE(device->end_frame().ok());
            }
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            CHECK(pixel_rgb(image.value(), 16, 16)[1] > 200);
            device->destroy_mesh(mesh.value());
            device->destroy_texture(target.value());
        }
    }
}
