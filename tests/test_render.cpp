#include "devices.hpp"

#include "slash/platform/platform.hpp"
#include "slash/platform/process.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/material.hpp"
#ifndef __EMSCRIPTEN__
#include "slash/shader_compiler/shader_compiler.hpp"
#endif

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_video.h>
#include <doctest/doctest.h>

#if defined(_WIN32)
#include "../engine/render/src/cluster_cull_shaders.hpp"
#include "../engine/render/src/frame_generation_draw_shaders.hpp"
#include "../engine/render/src/frame_generation_shaders.hpp"
#include "../engine/render/src/hlsl_compiler.hpp"
#include "../engine/render/src/hzb_shaders.hpp"
#include "../engine/render/src/material_shaders.hpp"
#include "../engine/render/src/mesh_clustered_shaders.hpp"
#include "../engine/render/src/mesh_cull_shaders.hpp"
#include "../engine/render/src/mesh_shaders.hpp"
#include "../engine/render/src/particles_draw_shaders.hpp"
#include "../engine/render/src/particles_emit_shaders.hpp"
#include "../engine/render/src/particles_mesh_3d_shaders.hpp"
#include "../engine/render/src/particles_process_3d_shaders.hpp"
#include "../engine/render/src/particles_process_shaders.hpp"
#include "../engine/render/src/particles_sort_3d_shaders.hpp"
#include "../engine/render/src/particles_stages_3d_shaders.hpp"
#include "../engine/render/src/post_shaders.hpp"
#include "../engine/render/src/sdfgi_gather_shaders.hpp"
#include "../engine/render/src/sdfgi_shaders.hpp"
#include "../engine/render/src/sdfgi_voxelize_shaders.hpp"
#include "../engine/render/src/shader_code.hpp"
#include "../engine/render/src/shadow_instanced_shaders.hpp"
#include "../engine/render/src/shadow_shaders.hpp"
#include "../engine/render/src/skin_shaders.hpp"
#include "../engine/render/src/sky_shaders.hpp"
#include "../engine/render/src/small_clear_shaders.hpp"
#include "../engine/render/src/sprite_shaders.hpp"
#include "../engine/render/src/vis_material_shaders.hpp"
#include "../engine/render/src/vis_merge_shaders.hpp"
#include "../engine/render/src/vis_mesh_blend_shaders.hpp"
#include "../engine/render/src/vis_resolve_motion_shaders.hpp"
#include "../engine/render/src/vis_resolve_shaders.hpp"
#include "../engine/render/src/vis_split_shaders.hpp"
#include "../engine/render/src/vis_write_shaders.hpp"
#endif
#ifdef SLASH_RENDER_TEST_HOOKS
#include "../engine/render/src/yuv.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using slash::render::BlendMode;
using slash::render::Color;
using slash::render::create_device;
using slash::render::create_null_device;
using slash::render::distance_field_coverage;
using slash::render::DistanceField;
using slash::render::Filter;
using slash::render::Frame;
using slash::render::Image;
using slash::render::Instruction;
using slash::render::instruction;
using slash::render::Mat4;
using slash::render::Material;
using slash::render::MaterialProgram;
using slash::render::Op;
using slash::render::operand;
using slash::render::pixel_projection;
using slash::render::RenderDevice;
using slash::render::TextureDesc;
using slash::render::TextureFormat;
using slash::render::TextureId;
using slash::render::Vertex2D;
using slash::render::VsyncMode;
using slash::test::drawing_devices;
using slash::test::gl_device;
using slash::test::gpu_device;

namespace {

using Rgba = std::array<std::uint8_t, 4>;

std::vector<Vertex2D> rect(float x0, float y0, float x1, float y1,
                           Rgba rgba = {255, 255, 255, 255}) {
    const Vertex2D top_left{.x = x0, .y = y0, .u = 0.0F, .v = 0.0F, .rgba = rgba};
    const Vertex2D top_right{.x = x1, .y = y0, .u = 1.0F, .v = 0.0F, .rgba = rgba};
    const Vertex2D bottom_left{.x = x0, .y = y1, .u = 0.0F, .v = 1.0F, .rgba = rgba};
    const Vertex2D bottom_right{.x = x1, .y = y1, .u = 1.0F, .v = 1.0F, .rgba = rgba};
    return {top_left, top_right, bottom_left, top_right, bottom_right, bottom_left};
}

TextureDesc target_desc(std::uint32_t size) {
    return {.width = size, .height = size, .filter = Filter::Linear, .render_target = true};
}

std::string pixel_is(const Image& image, std::uint32_t x, std::uint32_t y, Rgba expected) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    std::string actual;
    bool close = true;
    for (std::size_t channel = 0; channel < 4; ++channel) {
        const int value = image.pixels.at(at + channel);
        close = close && std::abs(value - int{expected.at(channel)}) <= 1;
        actual += (channel == 0 ? "" : ",") + std::to_string(value);
    }
    if (close) {
        return "";
    }
    return "pixel (" + std::to_string(x) + ", " + std::to_string(y) + ") is " + actual +
           ", expected " + std::to_string(expected[0]) + "," + std::to_string(expected[1]) + "," +
           std::to_string(expected[2]) + "," + std::to_string(expected[3]);
}

template <typename T>
std::string error_of(const slash::Result<T>& result) {
    return result.ok() ? "(succeeded)" : result.error().message;
}

Image render(RenderDevice& device, TextureId target, const Frame& frame,
             const std::vector<std::pair<TextureId, std::vector<Vertex2D>>>& draws) {
    Frame with_target = frame;
    with_target.target = target;
    auto began = device.begin_frame(with_target);
    REQUIRE(began.ok());
    REQUIRE(began.value());
    for (const auto& [texture, vertices] : draws) {
        REQUIRE(device.draw(texture, vertices).ok());
    }
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target);
    REQUIRE(image.ok());
    return std::move(image).value();
}

void check_refusals(RenderDevice& device) {
    CHECK(error_of(device.create_texture(
              {.width = 0, .height = 4, .filter = Filter::Linear, .render_target = false})) ==
          "a texture is 1 to 16384 pixels wide and high, not 0x4");
    const std::vector<std::uint8_t> short_pixels(15);
    CHECK(error_of(device.create_texture(target_desc(2), short_pixels)) ==
          "a 2x2 texture takes 16 bytes of RGBA, not 15");
    TextureDesc bc7{.width = 6,
                    .height = 4,
                    .filter = Filter::Linear,
                    .render_target = false,
                    .format = slash::render::TextureFormat::Bc7};
    CHECK(error_of(device.create_texture(bc7, std::vector<std::uint8_t>(24))) ==
          "a bc7 texture is whole 4x4 blocks, so its sides are multiples of 4, not 6x4");
    bc7.width = 8;
    CHECK(error_of(device.create_texture(bc7)) ==
          "a 8x4 texture takes 32 bytes of bc7 blocks, not 0");
    TextureDesc astc = target_desc(4);
    astc.format = slash::render::TextureFormat::Astc4x4;
    CHECK(error_of(device.create_texture(astc, std::vector<std::uint8_t>(16))) ==
          "only RGBA8 textures are render targets, not astc_4x4 ones");
    TextureDesc too_many_mips{.width = 8, .height = 8, .mip_levels = 5};
    CHECK(error_of(device.create_texture(too_many_mips)) ==
          "a 8x8 texture has at most 4 mip levels, not 5");
    TextureDesc mip_target = target_desc(4);
    mip_target.mip_levels = 2;
    CHECK(error_of(device.create_texture(mip_target)) ==
          "only single-level textures are render targets, not 2 mip levels");
    TextureDesc mipped{.width = 8, .height = 8, .mip_levels = 4};
    CHECK(error_of(device.create_texture(mipped, std::vector<std::uint8_t>(256))) ==
          "a 8x8 texture takes 340 bytes of RGBA, not 256");
    TextureDesc mip_cube{.width = 32, .height = 32, .cubes = 1, .mip_levels = 2};
    CHECK(error_of(device.create_texture(mip_cube)) ==
          "a reflection atlas sets its own mip levels");
    TextureDesc aniso_zero{.width = 4, .height = 4, .max_anisotropy = 0};
    CHECK(error_of(device.create_texture(aniso_zero)) == "max_anisotropy is 1 to 16, not 0");
    TextureDesc aniso_high{.width = 4, .height = 4, .max_anisotropy = 17};
    CHECK(error_of(device.create_texture(aniso_high)) == "max_anisotropy is 1 to 16, not 17");

    auto plain = device.create_texture(
        {.width = 2, .height = 2, .filter = Filter::Nearest, .render_target = false});
    REQUIRE(plain.ok());
    auto target = device.create_texture(target_desc(4));
    REQUIRE(target.ok());

    CHECK(error_of(device.draw(TextureId::None, rect(0, 0, 1, 1))) ==
          "draw needs a frame; call begin_frame first");
    CHECK(error_of(device.end_frame()) == "end_frame needs a frame; call begin_frame first");
    CHECK(error_of(device.begin_frame({.target = plain.value(), .clear = {}, .view = {}})) ==
          "texture 1 is not a render target; create it with render_target set");
    CHECK(error_of(device.begin_frame(
              {.target = static_cast<TextureId>(99), .clear = {}, .view = {}})) == "no texture 99");
    CHECK(error_of(device.read_texture(plain.value())) ==
          "texture 1 is not a render target; create it with render_target set");

    auto began = device.begin_frame({.target = target.value(), .clear = {}, .view = {}});
    REQUIRE(began.ok());
    CHECK(error_of(device.begin_frame({.target = target.value(), .clear = {}, .view = {}})) ==
          "begin_frame can't run during a frame; call end_frame first");
    std::vector<Vertex2D> four = rect(0, 0, 1, 1);
    four.resize(4);
    CHECK(error_of(device.draw(TextureId::None, four)) ==
          "every three vertices make a triangle, so 4 vertices is not a whole number of triangles");
    CHECK(error_of(device.draw(target.value(), rect(0, 0, 1, 1))) ==
          "texture 2 is this frame's target, so it can't be drawn with until the frame ends");
    CHECK(error_of(device.draw(static_cast<TextureId>(99), rect(0, 0, 1, 1))) == "no texture 99");
    CHECK(error_of(device.read_texture(target.value())) ==
          "read_texture can't run during a frame; call end_frame first");
    Material material;
    material.program.code = {instruction(Op::Mov, 0, operand(5))};
    CHECK(error_of(device.draw(TextureId::None, rect(0, 0, 1, 1), material)) ==
          "instruction 0 reads register 5 before anything writes it");
    material.program.code = {instruction(Op::Mov, 0, operand(1))};
    material.textures[1].texture = static_cast<TextureId>(99);
    CHECK(error_of(device.draw(TextureId::None, rect(0, 0, 1, 1), material)) == "no texture 99");
    material.textures[1].texture = target.value();
    CHECK(error_of(device.draw(TextureId::None, rect(0, 0, 1, 1), material)) ==
          "texture 2 is this frame's target, so it can't be drawn with until the frame ends");
    Material bad_coverage;
    bad_coverage.coverage = true;
    bad_coverage.field.pixel_range = 4.0F;
    CHECK(error_of(device.draw(TextureId::None, rect(0, 0, 1, 1), bad_coverage)) ==
          "a coverage material can't draw a distance field too");
    bad_coverage.field.pixel_range = 0.0F;
    bad_coverage.program.code = {instruction(Op::Mov, 0, operand(1))};
    CHECK(error_of(device.draw(TextureId::None, rect(0, 0, 1, 1), bad_coverage)) ==
          "a material with a program can't use coverage sampling");
    Material too_many_constants;
    too_many_constants.coverage = true;
    too_many_constants.program.constants.assign(33, {});
    CHECK(error_of(device.draw(TextureId::None, rect(0, 0, 1, 1), too_many_constants)) ==
          "a material program has at most 32 constants, not 33");
    too_many_constants.program.constants.assign(32, {});
    CHECK(device.draw(TextureId::None, rect(0, 0, 1, 1), too_many_constants).ok());
#ifndef __EMSCRIPTEN__
    const auto compiled_canvas = slash::shader_compiler::compile({
        .path = "coverage_check.hlsl",
        .code = "float4 fragment() { return float4(1.0, 1.0, 1.0, 1.0); }",
        .type = slash::render::ShaderType::Canvas,
        .params = {},
    });
    REQUIRE_MESSAGE(compiled_canvas.ok(),
                    (compiled_canvas.ok() ? "" : compiled_canvas.error().message));
    auto shader_id = device.create_shader(compiled_canvas.value());
    REQUIRE(shader_id.ok());
    Material shader_coverage;
    shader_coverage.shader = shader_id.value();
    shader_coverage.coverage = true;
    CHECK(error_of(device.draw(TextureId::None, rect(0, 0, 1, 1), shader_coverage)) ==
          "a material with a shader can't use coverage sampling");
    device.destroy_shader(shader_id.value());
#endif
    CHECK(device.end_frame().ok());

    CHECK(error_of(device.update_texture(plain.value(), short_pixels)) ==
          "a 2x2 texture takes 16 bytes of RGBA, not 15");
    CHECK(error_of(device.update_texture_region(static_cast<TextureId>(99), 0, 0, 1, 1,
                                                std::vector<std::uint8_t>(4))) == "no texture 99");
    CHECK(error_of(device.update_texture_region(plain.value(), 0, 0, 0, 1, {})) ==
          "a texture region is at least 1x1, not 0x1");
    CHECK(error_of(device.update_texture_region(plain.value(), 0, 0, 1, 0, {})) ==
          "a texture region is at least 1x1, not 1x0");
    CHECK(error_of(device.update_texture_region(plain.value(), 2, 0, 1, 1,
                                                std::vector<std::uint8_t>(4))) ==
          "region 2,0 1x1 is outside the 2x2 texture");
    CHECK(error_of(device.update_texture_region(plain.value(),
                                                std::numeric_limits<std::uint32_t>::max(), 0, 2, 1,
                                                std::vector<std::uint8_t>(8))) ==
          "region 4294967295,0 2x1 is outside the 2x2 texture");
    CHECK(error_of(device.update_texture_region(plain.value(), 0, 0, 2, 2, short_pixels)) ==
          "a 2x2 region takes 16 bytes of RGBA, not 15");
    auto bc7_tex = device.create_texture({.width = 4, .height = 4, .format = TextureFormat::Bc7},
                                         std::vector<std::uint8_t>(16));
    REQUIRE(bc7_tex.ok());
    CHECK(error_of(device.update_texture_region(bc7_tex.value(), 0, 0, 4, 4,
                                                std::vector<std::uint8_t>(16))) ==
          "a bc7 texture can't update a region; upload the whole texture");
    device.destroy_texture(bc7_tex.value());
    CHECK(error_of(device.create_texture(
              {.width = 3, .height = 2, .render_target = true, .format = TextureFormat::R8})) ==
          "only RGBA8 textures are render targets, not r8 ones");
    CHECK(error_of(device.create_texture(
              {.width = 3, .height = 2, .format = TextureFormat::R8, .srgb = true})) ==
          "sRGB sampling is only supported on sampled RGBA8, BC7 and ASTC 4x4 2D textures");
    auto r8 = device.create_texture({.width = 3, .height = 2, .format = TextureFormat::R8});
    REQUIRE(r8.ok());
    CHECK(error_of(device.update_texture(r8.value(), std::vector<std::uint8_t>(5))) ==
          "a 3x2 texture takes 6 bytes of single-channel, not 5");
    CHECK(error_of(
              device.update_texture_region(r8.value(), 0, 0, 2, 2, std::vector<std::uint8_t>(3))) ==
          "a 2x2 region takes 4 bytes of single-channel, not 3");
    CHECK(error_of(
              device.update_texture_region(r8.value(), 0, 2, 1, 1, std::vector<std::uint8_t>(1))) ==
          "region 0,2 1x1 is outside the 3x2 texture");
    device.destroy_texture(r8.value());
    device.destroy_texture(plain.value());
    CHECK(error_of(device.update_texture(plain.value(), {})) == "no texture 1");
    auto aniso_one = device.create_texture({.width = 4, .height = 4, .max_anisotropy = 1});
    REQUIRE(aniso_one.ok());
    device.destroy_texture(aniso_one.value());
    auto aniso_max = device.create_texture({.width = 4, .height = 4, .max_anisotropy = 16});
    REQUIRE(aniso_max.ok());
    device.destroy_texture(aniso_max.value());
    CHECK(device.stats().textures == 1);
    CHECK(device.stats().texture_bytes == slash::render::texture_bytes(target_desc(4)));
}

MaterialProgram one_op(Op op, std::uint32_t aux = 0) {
    MaterialProgram program;
    program.constants = {{0.3F, 0.6F, 0.5F, 0.2F}, {1.0F, 1.0F, 1.0F, 1.0F}};
    const std::uint32_t uv = operand(slash::render::kUvRegister, {0, 1, 0, 1});
    program.code = {
        instruction(op, 4, uv, operand(32), operand(slash::render::kColorRegister), aux),
        instruction(Op::Merge, 0, operand(4), operand(33), 0, 0b1000),
    };
    return program;
}

std::array<float, 4> saturated(std::array<float, 4> color) {
    for (float& channel : color) {
        channel = channel > 0.0F ? std::min(channel, 1.0F) : 0.0F;
    }
    return color;
}

}

TEST_CASE("material programs are checked before anything runs them") {
    using slash::render::check_program;
    MaterialProgram program;
    CHECK(check_program(program).ok());
    program.code.assign(65, instruction(Op::Mov, 0, operand(0)));
    CHECK(error_of(check_program(program)) ==
          "a material program has at most 64 instructions, not 65");
    program.code = {instruction(static_cast<Op>(99), 4, operand(0))};
    CHECK(error_of(check_program(program)) == "instruction 0 has no op 99");
    program.code = {instruction(Op::Mov, 4, operand(0)),
                    instruction(Op::Add, 5, operand(4), operand(6))};
    CHECK(error_of(check_program(program)) ==
          "instruction 1 reads register 6 before anything writes it");
    program.code = {instruction(Op::Mov, 4, operand(33))};
    program.constants = {{1.0F, 1.0F, 1.0F, 1.0F}};
    CHECK(error_of(check_program(program)) ==
          "instruction 0 reads constant 1, but the program has 1");
    program.code = {instruction(Op::Mov, 40, operand(32))};
    CHECK(error_of(check_program(program)) ==
          "instruction 0 writes register 40; registers are 0 to 31");
    program.code = {instruction(Op::Dot, 4, operand(0), operand(0), 0, 5)};
    CHECK(error_of(check_program(program)) == "instruction 0 uses 5 components; use 1 to 4");
    program.code = {instruction(Op::Sample, 4, operand(0), 0, 0, 4)};
    CHECK(error_of(check_program(program)) ==
          "instruction 0 samples texture slot 4; slots are 0 to 3");
    program.code = {instruction(Op::Abs, 4, operand(0), operand(9), operand(63))};
    CHECK(check_program(program).ok());
    program.constants.assign(33, {});
    CHECK(error_of(check_program(program)) ==
          "a material program has at most 32 constants, not 33");
}

TEST_CASE("run_program runs a material program on the CPU") {
    using slash::render::run_program;
    const auto never = [](std::uint32_t, float, float) {
        FAIL("nothing samples");
        return std::array<float, 4>{};
    };
    const slash::render::PixelInput input{.uv = {0.25F, 0.75F},
                                          .color = {0.9F, 0.4F, 0.7F, 1.0F},
                                          .frag_coord = {3.5F, 1.5F},
                                          .texel = {0.5F, 0.25F}};
    CHECK(run_program({}, input, never) == std::array<float, 4>{0.25F, 0.75F, 0.0F, 0.0F});

    MaterialProgram program;
    program.constants = {{2.0F, 2.0F, 2.0F, 2.0F}, {-1.5F, 0.5F, 2.5F, -0.5F}};
    program.code = {instruction(Op::Mul, 0, operand(0, {1, 0, 0, 0}), operand(32))};
    CHECK(run_program(program, input, never) == std::array<float, 4>{1.5F, 0.5F, 0.5F, 0.5F});
    program.code = {instruction(Op::Mod, 0, operand(33), operand(32))};
    CHECK(run_program(program, input, never) == std::array<float, 4>{0.5F, 0.5F, 0.5F, 1.5F});
    program.code = {instruction(Op::Round, 0, operand(33))};
    CHECK(run_program(program, input, never) == std::array<float, 4>{-1.0F, 1.0F, 3.0F, 0.0F});
    program.code = {instruction(Op::Add, 0, operand(2), operand(3))};
    CHECK(run_program(program, input, never) == std::array<float, 4>{4.0F, 1.75F, 0.0F, 0.0F});
    program.code = {instruction(Op::Dot, 0, operand(1), operand(33), 0, 2)};
    CHECK(run_program(program, input, never)[3] == doctest::Approx(-1.15F));
    program.code = {instruction(Op::Merge, 0, operand(1), operand(33), 0, 0b0110)};
    CHECK(run_program(program, input, never) == std::array<float, 4>{0.9F, 0.5F, 2.5F, 1.0F});
    program.code = {instruction(Op::RgbToHsv, 4, operand(1)),
                    instruction(Op::HsvToRgb, 0, operand(4))};
    const auto rgb = run_program(program, input, never);
    CHECK(rgb[0] == doctest::Approx(0.9F));
    CHECK(rgb[1] == doctest::Approx(0.4F));
    CHECK(rgb[2] == doctest::Approx(0.7F));
    program.code = {instruction(Op::Sample, 0, operand(0, {1, 0, 0, 0}), 0, 0, 2)};
    const auto sampled = run_program(program, input, [](std::uint32_t slot, float u, float v) {
        return std::array<float, 4>{static_cast<float>(slot), u, v, 1.0F};
    });
    CHECK(sampled == std::array<float, 4>{2.0F, 0.75F, 0.25F, 1.0F});
}

TEST_CASE("sample_image filters and wraps as a GPU samples") {
    using slash::render::sample_image;
    const Image image{.width = 2, .height = 1, .pixels = {0, 0, 0, 255, 255, 255, 255, 255}};
    CHECK(sample_image(image, Filter::Nearest, false, 0.4F, 0.5F)[0] == 0.0F);
    CHECK(sample_image(image, Filter::Nearest, false, 0.6F, 0.5F)[0] == 1.0F);
    CHECK(sample_image(image, Filter::Linear, false, 0.5F, 0.5F)[0] == doctest::Approx(0.5F));
    CHECK(sample_image(image, Filter::Linear, false, 0.25F, 0.5F)[0] == 0.0F);
    CHECK(sample_image(image, Filter::Linear, false, 1.5F, 0.5F)[0] == 1.0F);
    CHECK(sample_image(image, Filter::Nearest, true, 1.25F, 0.5F)[0] == 0.0F);
    CHECK(sample_image(image, Filter::Linear, true, 1.0F, 0.5F)[0] == doctest::Approx(0.5F));
    CHECK(sample_image({}, Filter::Linear, false, 0.5F, 0.5F) ==
          std::array<float, 4>{1.0F, 1.0F, 1.0F, 1.0F});
}

TEST_CASE("draws with different materials are separate GPU draws") {
    auto device = create_null_device();
    auto target = device->create_texture(target_desc(4));
    REQUIRE(target.ok());
    Material glow;
    glow.blend = BlendMode::Add;
    Material tinted;
    tinted.program.code = {instruction(Op::Mul, 0, operand(1), operand(32))};
    tinted.program.constants = {{1.0F, 0.5F, 0.5F, 1.0F}};
    Material other_tint = tinted;
    other_tint.program.constants[0][1] = 0.25F;
    REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .view = {}}).ok());
    REQUIRE(device->draw(TextureId::None, rect(0, 0, 1, 1), glow).ok());
    REQUIRE(device->draw(TextureId::None, rect(1, 0, 2, 1), glow).ok());
    REQUIRE(device->draw(TextureId::None, rect(2, 0, 3, 1), tinted).ok());
    REQUIRE(device->draw(TextureId::None, rect(3, 0, 4, 1), tinted).ok());
    REQUIRE(device->draw(TextureId::None, rect(0, 1, 1, 2), other_tint).ok());
    REQUIRE(device->draw(TextureId::None, rect(1, 1, 2, 2)).ok());
    REQUIRE(device->end_frame().ok());
    CHECK(device->stats().draws == 4);

    for (const auto& gpu : drawing_devices()) {
        CAPTURE(slash::render::backend_name(gpu->backend()));
        auto gpu_target = gpu->create_texture(target_desc(4));
        REQUIRE(gpu_target.ok());
        REQUIRE(gpu->begin_frame({.target = gpu_target.value(), .clear = {}, .view = {}}).ok());
        REQUIRE(gpu->draw(TextureId::None, rect(0, 0, 1, 1), glow).ok());
        REQUIRE(gpu->draw(TextureId::None, rect(1, 0, 2, 1), glow).ok());
        REQUIRE(gpu->draw(TextureId::None, rect(2, 0, 3, 1), tinted).ok());
        REQUIRE(gpu->draw(TextureId::None, rect(3, 0, 4, 1), tinted).ok());
        REQUIRE(gpu->draw(TextureId::None, rect(0, 1, 1, 2), other_tint).ok());
        REQUIRE(gpu->draw(TextureId::None, rect(1, 1, 2, 2)).ok());
        REQUIRE(gpu->end_frame().ok());
        CHECK(gpu->stats().draws == 4);
        auto drawn = gpu->read_texture(gpu_target.value());
        REQUIRE(drawn.ok());
        CHECK(pixel_is(drawn.value(), 3, 0, {255, 128, 128, 255}).empty());
        CHECK(pixel_is(drawn.value(), 0, 1, {255, 64, 128, 255}).empty());
    }
}

TEST_CASE("the software and GPU devices run every material op as run_program does") {
    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        constexpr std::uint32_t kSize = 8;
        auto target = device->create_texture(target_desc(kSize));
        REQUIRE(target.ok());
        const Image quarters{
            .width = 2,
            .height = 2,
            .pixels = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255}};
        const Image gradient{
            .width = 4,
            .height = 1,
            .pixels = {0, 0, 0, 255, 85, 40, 20, 255, 170, 80, 40, 255, 255, 120, 60, 255}};
        auto texture0 = device->create_texture(
            {.width = 2, .height = 2, .filter = Filter::Nearest, .render_target = false},
            quarters.pixels);
        auto texture1 = device->create_texture(
            {.width = 4, .height = 1, .filter = Filter::Linear, .render_target = false},
            gradient.pixels);
        REQUIRE(texture0.ok());
        REQUIRE(texture1.ok());
        const auto sampler = [&](std::uint32_t slot, float u, float v) {
            return slot == 1 ? slash::render::sample_image(gradient, Filter::Linear, true, u, v)
                             : slash::render::sample_image(quarters, Filter::Nearest, false, u, v);
        };

        std::vector<std::pair<std::string, MaterialProgram>> programs;
        for (std::uint32_t number = 0; number < slash::render::kOpCount; ++number) {
            const auto op = static_cast<Op>(number);
            std::uint32_t aux = 0;
            if (op == Op::Dot || op == Op::Length || op == Op::Distance || op == Op::Normalize) {
                aux = 3;
            } else if (op == Op::Merge) {
                aux = 0b0101;
            }
            programs.emplace_back("op " + std::to_string(number), one_op(op, aux));
        }
        MaterialProgram sample0 = one_op(Op::Sample, 0);
        MaterialProgram sample1 = one_op(Op::Sample, 1);
        sample1.code.insert(sample1.code.begin(), instruction(Op::Add, 5, operand(0), operand(0)));
        sample1.code[1].a = operand(5);
        programs.emplace_back("sample slot 0", sample0);
        programs.emplace_back("sample slot 1, repeating", sample1);
        MaterialProgram frag;
        frag.constants = {{0.125F, 0.125F, 0.125F, 0.125F}, {1.0F, 1.0F, 1.0F, 1.0F}};
        frag.code = {instruction(Op::Mul, 4, operand(2), operand(32)),
                     instruction(Op::Mul, 5, operand(3), operand(32)),
                     instruction(Op::Merge, 4, operand(4), operand(5, {0, 0, 0, 0}), 0, 0b0100),
                     instruction(Op::Merge, 0, operand(4), operand(33), 0, 0b1000)};
        programs.emplace_back("frag_coord and texel", frag);

        for (const auto& [name, program] : programs) {
            CAPTURE(name);
            REQUIRE(slash::render::check_program(program).ok());
            Material material;
            material.program = program;
            material.textures[0] = {.texture = texture1.value(), .repeat = true};
            REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .view = {}}).ok());
            REQUIRE(device
                        ->draw(texture0.value(), rect(0, 0, kSize, kSize, {230, 102, 179, 255}),
                               material)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto drawn = device->read_texture(target.value());
            REQUIRE(drawn.ok());
            for (std::uint32_t y = 0; y < kSize; y += 3) {
                for (std::uint32_t x = 0; x < kSize; x += 3) {
                    const slash::render::PixelInput input{
                        .uv = {(static_cast<float>(x) + 0.5F) / kSize,
                               (static_cast<float>(y) + 0.5F) / kSize},
                        .color = {230.0F / 255.0F, 102.0F / 255.0F, 179.0F / 255.0F, 1.0F},
                        .frag_coord = {static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F},
                        .texel = {0.5F, 0.5F}};
                    const auto expected =
                        saturated(slash::render::run_program(program, input, sampler));
                    const auto byte = [](float channel) {
                        return static_cast<std::uint8_t>(std::lround(channel * 255.0F));
                    };
                    CHECK(pixel_is(drawn.value(), x, y,
                                   {byte(expected[0]), byte(expected[1]), byte(expected[2]), 255})
                              .empty());
                }
            }
        }
    }
}

TEST_CASE("blend modes combine colors") {
    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        auto target = device->create_texture(target_desc(2));
        REQUIRE(target.ok());
        const std::vector<std::pair<BlendMode, Rgba>> expected{
            {BlendMode::Mix, {90, 115, 204, 255}},
            {BlendMode::Add, {115, 166, 255, 255}},
            {BlendMode::Sub, {0, 38, 25, 191}},
            {BlendMode::Mul, {26, 51, 153, 128}},
            {BlendMode::PremulAlpha, {153, 179, 255, 255}},
        };
        for (const auto& [blend, rgba] : expected) {
            CAPTURE(slash::render::blend_mode_name(blend));
            Material material;
            material.blend = blend;
            REQUIRE(
                device
                    ->begin_frame(
                        {.target = target.value(), .clear = {0.2F, 0.4F, 0.6F, 1.0F}, .view = {}})
                    .ok());
            REQUIRE(device->draw(TextureId::None, rect(0, 0, 2, 2, {128, 128, 255, 128}), material)
                        .ok());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            CHECK(pixel_is(image.value(), 1, 1, rgba).empty());
        }
    }
}

TEST_CASE("blend modes have their names") {
    using slash::render::parse_blend_mode;
    CHECK(slash::render::blend_mode_name(BlendMode::PremulAlpha) == "premul_alpha");
    CHECK(parse_blend_mode("add") == BlendMode::Add);
    CHECK_FALSE(parse_blend_mode("multiply").has_value());
}

TEST_CASE("create_device knows its drivers") {
    auto device = create_device({.window = nullptr, .driver = "vulkn", .debug = false});
    REQUIRE_FALSE(device.ok());
    CHECK(device.error().message ==
          "no render driver \"vulkn\"; use auto, null, vulkan, metal, d3d12, opengl, opengl_es or "
          "webgpu; did you mean \"vulkan\"?");
    CHECK(error_of(create_device({.window = nullptr, .driver = "gles", .debug = false}))
              .starts_with("no render driver \"gles\""));

    auto null = create_device({.window = nullptr, .driver = "null", .debug = false});
    REQUIRE(null.ok());
    CHECK(null.value()->backend() == slash::render::Backend::Null);
#ifndef __EMSCRIPTEN__
    CHECK(error_of(create_device({.window = nullptr, .driver = "webgpu", .debug = false})) ==
          "the webgpu driver is the browser's, so only web builds have it");
#endif
}

TEST_CASE("the null device keeps textures, counts batched draws and reads back its clear color") {
    auto device = create_null_device();
    auto texture = device->create_texture(
        {.width = 1, .height = 1, .filter = Filter::Nearest, .render_target = false},
        std::vector<std::uint8_t>{1, 2, 3, 4});
    REQUIRE(texture.ok());
    auto target = device->create_texture(target_desc(2));
    REQUIRE(target.ok());
    CHECK(error_of(device->begin_frame({.target = TextureId::None, .clear = {}, .view = {}})) ==
          "the null device has no window; draw to a render-target texture");

    const Image image = render(*device, target.value(),
                               {.target = {}, .clear = {1.0F, 0.5F, 0.0F, 1.0F}, .view = {}},
                               {{TextureId::None, rect(0, 0, 1, 1)},
                                {TextureId::None, rect(1, 1, 2, 2)},
                                {texture.value(), rect(0, 0, 2, 2)},
                                {TextureId::None, {}}});
    CHECK(image.width == 2);
    CHECK(pixel_is(image, 1, 1, {255, 128, 0, 255}).empty());
    const auto stats = device->stats();
    CHECK(stats.frames == 1);
    CHECK(stats.draws == 2);
    CHECK(stats.triangles == 6);
    CHECK(stats.textures == 2);
    CHECK(stats.texture_bytes == 4 + 16);
}

TEST_CASE("the null device refuses mistakes") {
    auto device = create_null_device();
    check_refusals(*device);
}

TEST_CASE("pixel_projection maps a target's pixels to clip space") {
    const Mat4 m = pixel_projection(200.0F, 100.0F);
    const auto clip = [&](float x, float y) {
        return std::array<float, 2>{(m[0] * x) + (m[4] * y) + m[12],
                                    (m[1] * x) + (m[5] * y) + m[13]};
    };
    CHECK(clip(0, 0) == std::array<float, 2>{-1.0F, 1.0F});
    CHECK(clip(200, 100) == std::array<float, 2>{1.0F, -1.0F});
    CHECK(clip(100, 50) == std::array<float, 2>{0.0F, 0.0F});
}

TEST_CASE("multiply applies one matrix, then the other") {
    Mat4 doubled{};
    doubled[0] = 2.0F;
    doubled[5] = 2.0F;
    doubled[10] = 1.0F;
    doubled[12] = 3.0F;
    doubled[15] = 1.0F;
    const Mat4 m = slash::render::multiply(pixel_projection(200.0F, 100.0F), doubled);
    const auto clip = [&](float x, float y) {
        return std::array<float, 2>{(m[0] * x) + (m[4] * y) + m[12],
                                    (m[1] * x) + (m[5] * y) + m[13]};
    };
    CHECK(clip(0, 0)[0] == doctest::Approx(-0.97F));
    CHECK(clip(0, 0)[1] == 1.0F);
    CHECK(clip(48.5F, 25)[0] == doctest::Approx(0.0F));
    CHECK(clip(48.5F, 25)[1] == doctest::Approx(0.0F));
    Mat4 identity{};
    identity[0] = identity[5] = identity[10] = identity[15] = 1.0F;
    CHECK(slash::render::multiply(identity, doubled) == doubled);
}

TEST_CASE("the software and GPU devices draw, blend, sample and read back pixels") {
    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        auto target = device->create_texture(target_desc(8));
        REQUIRE(target.ok());

        {
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            CHECK(pixel_is(image.value(), 3, 3, {0, 0, 0, 0}).empty());
        }

        {
            const Image image =
                render(*device, target.value(),
                       {.target = {}, .clear = {0.25F, 0.5F, 0.75F, 1.0F}, .view = {}},
                       {{TextureId::None, rect(0, 0, 4, 8, {255, 0, 0, 255})}});
            CHECK(pixel_is(image, 1, 1, {255, 0, 0, 255}).empty());
            CHECK(pixel_is(image, 3, 7, {255, 0, 0, 255}).empty());
            CHECK(pixel_is(image, 4, 0, {64, 128, 191, 255}).empty());
            CHECK(pixel_is(image, 7, 7, {64, 128, 191, 255}).empty());
        }

        {
            const Image image =
                render(*device, target.value(),
                       {.target = {}, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .view = {}},
                       {{TextureId::None, rect(0, 0, 8, 8, {255, 255, 255, 128})}});
            CHECK(pixel_is(image, 4, 4, {128, 128, 128, 255}).empty());
        }

        {
            const std::vector<std::uint8_t> texels{255, 0, 0,   255, 0,   255, 0,   255,
                                                   0,   0, 255, 255, 255, 255, 255, 255};
            auto texture = device->create_texture(
                {.width = 2, .height = 2, .filter = Filter::Nearest, .render_target = false},
                texels);
            REQUIRE(texture.ok());
            Image image =
                render(*device, target.value(), {}, {{texture.value(), rect(0, 0, 8, 8)}});
            CHECK(pixel_is(image, 1, 1, {255, 0, 0, 255}).empty());
            CHECK(pixel_is(image, 6, 1, {0, 255, 0, 255}).empty());
            CHECK(pixel_is(image, 1, 6, {0, 0, 255, 255}).empty());
            CHECK(pixel_is(image, 6, 6, {255, 255, 255, 255}).empty());

            const std::vector<std::uint8_t> gray{200, 200, 200, 255, 200, 200, 200, 255,
                                                 200, 200, 200, 255, 200, 200, 200, 255};
            REQUIRE(device->update_texture(texture.value(), gray).ok());
            image = render(*device, target.value(), {},
                           {{texture.value(), rect(0, 0, 8, 8, {255, 128, 0, 255})}});
            CHECK(pixel_is(image, 5, 5, {200, 100, 0, 255}).empty());
        }

        {
            Mat4 view = pixel_projection(8.0F, 8.0F);
            view[12] += view[0] * 4.0F;
            const Image image =
                render(*device, target.value(), {.target = {}, .clear = {}, .view = view},
                       {{TextureId::None, rect(0, 0, 4, 8, {0, 255, 0, 255})}});
            CHECK(pixel_is(image, 1, 4, {0, 0, 0, 255}).empty());
            CHECK(pixel_is(image, 6, 4, {0, 255, 0, 255}).empty());
        }

        {
            Material moved;
            moved.transform = Mat4{2.0F, 0.0F, 0.0F, 0.0F, 0.0F, 2.0F, 0.0F, 0.0F,
                                   0.0F, 0.0F, 1.0F, 0.0F, 4.0F, 0.0F, 0.0F, 1.0F};
            REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .view = {}}).ok());
            REQUIRE(device->draw(TextureId::None, rect(0, 0, 2, 2, {255, 0, 0, 255}), moved).ok());
            REQUIRE(device->draw(TextureId::None, rect(0, 6, 2, 8, {0, 0, 255, 255})).ok());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            CHECK(pixel_is(image.value(), 1, 1, {0, 0, 0, 255}).empty());
            CHECK(pixel_is(image.value(), 4, 0, {255, 0, 0, 255}).empty());
            CHECK(pixel_is(image.value(), 7, 3, {255, 0, 0, 255}).empty());
            CHECK(pixel_is(image.value(), 7, 4, {0, 0, 0, 255}).empty());
            CHECK(pixel_is(image.value(), 1, 7, {0, 0, 255, 255}).empty());
        }

        {
            auto texture = device->create_texture(
                {.width = 1, .height = 1, .filter = Filter::Linear, .render_target = false},
                std::vector<std::uint8_t>{0, 0, 255, 255});
            REQUIRE(texture.ok());
            const slash::render::Stats before = device->stats();
            REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .view = {}}).ok());
            REQUIRE(device->draw(TextureId::None, rect(0, 0, 8, 4)).ok());
            REQUIRE(device->draw(TextureId::None, rect(0, 4, 4, 8, {255, 0, 0, 255})).ok());
            REQUIRE(device->draw(texture.value(), rect(4, 4, 8, 8)).ok());
            device->destroy_texture(texture.value());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            CHECK(pixel_is(image.value(), 2, 2, {255, 255, 255, 255}).empty());
            CHECK(pixel_is(image.value(), 2, 6, {255, 0, 0, 255}).empty());
            CHECK(pixel_is(image.value(), 6, 6, {0, 0, 255, 255}).empty());
            CHECK(device->stats().draws - before.draws == 2);
            CHECK(device->stats().triangles - before.triangles == 6);
            CHECK(device->stats().textures == before.textures - 1);
        }

        {
            auto doomed = device->create_texture(target_desc(4));
            REQUIRE(doomed.ok());
            const std::uint32_t textures = device->stats().textures;
            REQUIRE(device->begin_frame({.target = doomed.value(), .clear = {}, .view = {}}).ok());
            REQUIRE(device->draw(TextureId::None, rect(0, 0, 4, 4)).ok());
            device->destroy_texture(doomed.value());
            CHECK(device->end_frame().ok());
            CHECK(device->stats().textures == textures - 1);
            CHECK(error_of(device->read_texture(doomed.value())).starts_with("no texture"));
        }
    }
}

TEST_CASE("distance_field_coverage reads a multichannel distance field") {
    const DistanceField field{.pixel_range = 4.0F, .outline = 0.0F};
    CHECK(distance_field_coverage({0.6F, 0.5F, 0.4F, 0.0F}, field, 1.0F) == doctest::Approx(0.5F));
    CHECK(distance_field_coverage({0.9F, 0.7F, 0.1F, 0.0F}, field, 1.0F) == 1.0F);
    CHECK(distance_field_coverage({0.3F, 0.2F, 0.9F, 0.0F}, field, 1.0F) == 0.0F);
    CHECK(distance_field_coverage({0.55F, 0.55F, 0.55F, 0.0F}, field, 2.0F) ==
          doctest::Approx(0.9F));
    const DistanceField outlined{.pixel_range = 4.0F, .outline = 1.0F};
    CHECK(distance_field_coverage({0.4F, 0.4F, 0.4F, 0.4F}, outlined, 1.0F) ==
          doctest::Approx(0.6F));
    CHECK(distance_field_coverage({0.4F, 0.4F, 0.4F, 0.2F}, outlined, 1.0F) == 0.0F);
}

TEST_CASE("distance_field_coverage takes an outline wider than a narrow pixel range") {
    const DistanceField narrow{.pixel_range = 1.0F, .outline = 1.0F};
    CHECK(distance_field_coverage({0.4F, 0.4F, 0.4F, 0.4F}, narrow, 1.0F) == 0.0F);
    const DistanceField thin{.pixel_range = 1.5F, .outline = 1.0F};
    CHECK(distance_field_coverage({1.0F, 1.0F, 1.0F, 1.0F}, thin, 1.0F) == doctest::Approx(0.5F));
}

TEST_CASE("the software and GPU devices draw distance fields as distance_field_coverage does") {
    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        constexpr std::uint32_t kSize = 8;
        auto target = device->create_texture(target_desc(kSize));
        REQUIRE(target.ok());
        std::vector<std::uint8_t> texels;
        for (std::uint32_t y = 0; y < kSize; ++y) {
            for (std::uint32_t x = 0; x < kSize; ++x) {
                const auto base = static_cast<std::uint8_t>(112 + (x * 3) + y);
                texels.insert(texels.end(), {static_cast<std::uint8_t>(base + 10), base,
                                             static_cast<std::uint8_t>(base - 10),
                                             static_cast<std::uint8_t>(base - 20)});
            }
        }
        auto texture = device->create_texture(
            {.width = kSize, .height = kSize, .filter = Filter::Nearest, .render_target = false},
            texels);
        REQUIRE(texture.ok());

        for (const float outline : {0.0F, 1.0F}) {
            CAPTURE(outline);
            Material material;
            material.field = {.pixel_range = 4.0F, .outline = outline};
            auto began = device->begin_frame(
                {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .view = {}});
            REQUIRE(began.ok());
            REQUIRE(device->draw(texture.value(), rect(0, 0, kSize, kSize), material).ok());
            REQUIRE(device->end_frame().ok());
            auto image = device->read_texture(target.value());
            REQUIRE(image.ok());
            for (std::uint32_t y = 0; y < kSize; ++y) {
                for (std::uint32_t x = 0; x < kSize; ++x) {
                    const std::size_t at = (std::size_t{y} * kSize + x) * 4;
                    const std::array<float, 4> texel{static_cast<float>(texels[at]) / 255.0F,
                                                     static_cast<float>(texels[at + 1]) / 255.0F,
                                                     static_cast<float>(texels[at + 2]) / 255.0F,
                                                     static_cast<float>(texels[at + 3]) / 255.0F};
                    const auto gray = static_cast<std::uint8_t>(
                        std::lround(distance_field_coverage(texel, material.field, 1.0F) * 255.0F));
                    CHECK(pixel_is(image.value(), x, y, {gray, gray, gray, 255}).empty());
                }
            }
        }
    }
}

TEST_CASE("every shader compiles with Windows' HLSL compiler") {
#if defined(_WIN32)
    namespace shaders = slash::render::shaders;
    const std::string mesh = slash::render::detail::joined(shaders::kMeshHlsl);
    const std::string sky = slash::render::detail::joined(shaders::kSkyHlsl);
    const std::array<std::pair<const char*, std::string_view>, 6> sources{{
        {"sprite", shaders::kSpriteHlsl},
        {"material", shaders::kMaterialHlsl},
        {"mesh", mesh},
        {"shadow", shaders::kShadowHlsl},
        {"post", shaders::kPostHlsl},
        {"sky", sky},
    }};
    for (const auto& [name, hlsl] : sources) {
        for (const auto& [entry, target] :
             {std::pair{"vs_main", "vs_5_1"}, {"fs_main", "ps_5_1"}}) {
            const auto compiled = slash::render::detail::compile_hlsl(hlsl, entry, target);
            CHECK_MESSAGE(compiled.ok(), name, " ", entry, ": ",
                          (compiled.ok() ? std::string() : compiled.error().message));
        }
    }
    const auto shadow_instanced =
        slash::render::detail::compile_hlsl(shaders::kShadowInstancedHlsl, "vs_main", "vs_5_1");
    CHECK_MESSAGE(shadow_instanced.ok(), "shadow_instanced vs_main: ",
                  (shadow_instanced.ok() ? std::string() : shadow_instanced.error().message));
    const auto clustered = slash::render::detail::compile_hlsl(
        slash::render::detail::joined(shaders::kMeshClusteredHlsl), "fs_main", "ps_5_1");
    CHECK_MESSAGE(clustered.ok(), "mesh_clustered fs_main: ",
                  (clustered.ok() ? std::string() : clustered.error().message));
    for (const auto& [name, hlsl] :
         {std::pair{"particles_process", shaders::kParticlesProcessHlsl},
          std::pair{"particles_emit", shaders::kParticlesEmitHlsl},
          std::pair{"particles_draw", shaders::kParticlesDrawHlsl},
          std::pair{"particles_process_3d", shaders::kParticlesProcess3DHlsl},
          std::pair{"particles_sort_3d", shaders::kParticlesSort3DHlsl},
          std::pair{"particles_mesh_3d", shaders::kParticlesMesh3DHlsl},
          std::pair{"particles_stages_3d", shaders::kParticlesStages3DHlsl},
          std::pair{"skin", shaders::kSkinHlsl}, std::pair{"sdfgi", shaders::kSdfgiHlsl},
          std::pair{"sdfgi_voxelize", shaders::kSdfgiVoxelizeHlsl},
          std::pair{"frame_generation", shaders::kFrameGenerationHlsl},
          std::pair{"cluster_cull", shaders::kClusterCullHlsl}, std::pair{"hzb", shaders::kHzbHlsl},
          std::pair{"mesh_cull", shaders::kMeshCullHlsl},
          std::pair{"small_clear", shaders::kSmallClearHlsl}}) {
        const auto compiled = slash::render::detail::compile_hlsl(hlsl, "cs_main", "cs_5_1");
        CHECK_MESSAGE(compiled.ok(), name, ": ",
                      (compiled.ok() ? std::string() : compiled.error().message));
    }
    for (const auto& [name, hlsl] :
         {std::pair{"sdfgi_gather", shaders::kSdfgiGatherHlsl},
          std::pair{"frame_generation_draw", shaders::kFrameGenerationDrawHlsl},
          std::pair{"vis_write", shaders::kVisWriteHlsl},
          std::pair{"vis_split", shaders::kVisSplitHlsl},
          std::pair{"vis_merge", shaders::kVisMergeHlsl}}) {
        for (const auto& [entry, target] :
             {std::pair{"vs_main", "vs_5_1"}, {"fs_main", "ps_5_1"}}) {
            const auto compiled = slash::render::detail::compile_hlsl(hlsl, entry, target);
            CHECK_MESSAGE(compiled.ok(), name, " ", entry, ": ",
                          (compiled.ok() ? std::string() : compiled.error().message));
        }
    }
    const auto vis_resolve_vs = slash::render::detail::compile_hlsl(
        slash::render::detail::joined(shaders::kVisResolveHlsl), "vs_main", "vs_5_1");
    CHECK_MESSAGE(vis_resolve_vs.ok(), "vis_resolve vs_main: ",
                  (vis_resolve_vs.ok() ? std::string() : vis_resolve_vs.error().message));
    for (const auto& [name, hlsl] :
         {std::pair{"vis_resolve", slash::render::detail::joined(shaders::kVisResolveHlsl)},
          std::pair{"vis_resolve_motion",
                    slash::render::detail::joined(shaders::kVisResolveMotionHlsl)},
          std::pair{"vis_material", slash::render::detail::joined(shaders::kVisMaterialHlsl)},
          std::pair{"vis_mesh_blend", slash::render::detail::joined(shaders::kVisMeshBlendHlsl)}}) {
        const auto compiled = slash::render::detail::compile_hlsl(hlsl, "fs_main", "ps_5_1");
        CHECK_MESSAGE(compiled.ok(), name,
                      " fs_main: ", (compiled.ok() ? std::string() : compiled.error().message));
    }
#else
    MESSAGE("HLSL compiles only on Windows");
#endif
}

TEST_CASE("the GPU device refuses the same mistakes as the null device") {
    auto device = gpu_device();
    if (device == nullptr) {
        return;
    }
    check_refusals(*device);
    CHECK(error_of(device->begin_frame({.target = TextureId::None, .clear = {}, .view = {}})) ==
          "this device has no window; draw to a render-target texture");
}

TEST_CASE("the OpenGL devices refuse the same mistakes as the null device") {
    for (const char* driver : {"opengl", "opengl_es"}) {
        CAPTURE(driver);
        auto device = gl_device(driver);
        if (device == nullptr) {
            continue;
        }
        check_refusals(*device);
        CHECK(error_of(device->begin_frame({.target = TextureId::None, .clear = {}, .view = {}})) ==
              "this device has no window; draw to a render-target texture");
        CHECK(error_of(
                  device->create_texture(
                      {.width = 1, .height = 1, .filter = Filter::Linear, .render_target = false},
                      std::vector<std::uint8_t>(3)))
                  .starts_with("a 1x1 texture takes 4 bytes"));
    }
}

TEST_CASE("the opengl driver draws with OpenGL 3.3, and opengl_es with OpenGL ES 3.0") {
    if (auto device = gl_device("opengl"); device != nullptr) {
        CHECK(device->backend() == slash::render::Backend::OpenGl);
        CHECK(slash::render::backend_name(device->backend()) == "opengl");
    }
    if (auto device = gl_device("opengl_es"); device != nullptr) {
        CHECK(device->backend() == slash::render::Backend::OpenGlEs);
        CHECK(slash::render::backend_name(device->backend()) == "opengl_es");
    }
}

TEST_CASE("a GPU driver falls back to OpenGL where its backend doesn't work") {
    using slash::render::choose_driver;
#ifdef __APPLE__
    const std::string missing = "d3d12";
#else
    const std::string missing = "metal";
#endif
    CHECK(choose_driver(missing, true) == "opengl");
    CHECK(choose_driver(missing, false) == missing);
    for (const std::string driver : {"opengl", "opengl_es", "null"}) {
        CHECK(choose_driver(driver, true) == driver);
    }
    if (gpu_device() != nullptr) {
        CHECK(choose_driver("auto", true) == "auto");
    }
    CHECK(slash::render::uses_opengl("opengl_es"));
    CHECK_FALSE(slash::render::uses_opengl("vulkan"));
    CHECK_FALSE(slash::render::uses_opengl("webgpu"));
#ifdef __EMSCRIPTEN__
    if (gpu_device() != nullptr) {
        CHECK(choose_driver("webgpu", true) == "webgpu");
        CHECK_FALSE(slash::render::uses_opengl("auto"));
    }
#else
    CHECK(choose_driver("webgpu", true) == "opengl");
#endif
}

TEST_CASE("the software device refuses the same mistakes as the null device") {
    auto device = slash::render::create_software_device();
    CHECK(device->backend() == slash::render::Backend::Software);
    CHECK(slash::render::backend_name(device->backend()) == "software");
    check_refusals(*device);
    CHECK(error_of(device->begin_frame({.target = TextureId::None, .clear = {}, .view = {}})) ==
          "the software device has no window; draw to a render-target texture");
}

TEST_CASE("the software device covers the pixels a GPU does") {
    auto device = slash::render::create_software_device();
    auto target = device->create_texture(target_desc(8));
    REQUIRE(target.ok());
    const Frame black{.target = {}, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .view = {}};

    Image image =
        render(*device, target.value(), black, {{TextureId::None, rect(0.5F, 0.5F, 2.5F, 2.5F)}});
    CHECK(pixel_is(image, 0, 0, {255, 255, 255, 255}).empty());
    CHECK(pixel_is(image, 1, 1, {255, 255, 255, 255}).empty());
    CHECK(pixel_is(image, 2, 1, {0, 0, 0, 255}).empty());
    CHECK(pixel_is(image, 1, 2, {0, 0, 0, 255}).empty());

    Material add;
    add.blend = BlendMode::Add;
    REQUIRE(device->begin_frame({.target = target.value(), .clear = black.clear, .view = {}}).ok());
    REQUIRE(device->draw(TextureId::None, rect(0, 0, 8, 8, {255, 255, 255, 128}), add).ok());
    REQUIRE(device->end_frame().ok());
    image = device->read_texture(target.value()).value();
    for (std::uint32_t i = 0; i < 8; ++i) {
        CHECK(pixel_is(image, i, i, {128, 128, 128, 255}).empty());
        CHECK(pixel_is(image, 7 - i, i, {128, 128, 128, 255}).empty());
    }

    const auto corner = [](float x, float y) {
        return Vertex2D{.x = x, .y = y, .u = 0.0F, .v = 0.0F, .rgba = {255, 255, 255, 255}};
    };
    const std::vector<Vertex2D> triangles{
        corner(0.3F, 0.2F), corner(7.9F, 1.1F), corner(2.2F, 7.6F), corner(5.5F, 0.5F),
        corner(7.5F, 7.5F), corner(5.5F, 7.5F), corner(1.0F, 4.5F), corner(1.0F, 7.0F),
        corner(4.0F, 4.5F), corner(6.1F, 0.1F), corner(6.3F, 0.1F), corner(6.2F, 3.9F),
    };
    image = render(*device, target.value(), black, {{TextureId::None, triangles}});
    auto gpu = gpu_device();
    if (gpu == nullptr) {
        return;
    }
    auto gpu_target = gpu->create_texture(target_desc(8));
    REQUIRE(gpu_target.ok());
    const Image expected = render(*gpu, gpu_target.value(), black, {{TextureId::None, triangles}});
    for (std::uint32_t y = 0; y < 8; ++y) {
        for (std::uint32_t x = 0; x < 8; ++x) {
            const std::size_t at = (std::size_t{y} * 8 + x) * 4;
            CHECK(pixel_is(image, x, y,
                           {expected.pixels[at], expected.pixels[at + 1], expected.pixels[at + 2],
                            expected.pixels[at + 3]})
                      .empty());
        }
    }
}

TEST_CASE("V-Sync modes have their names") {
    for (const VsyncMode mode :
         {VsyncMode::Disabled, VsyncMode::Enabled, VsyncMode::Adaptive, VsyncMode::Mailbox}) {
        CHECK(slash::render::parse_vsync_mode(slash::render::vsync_mode_name(mode)) == mode);
    }
    CHECK(slash::render::vsync_mode_name(VsyncMode::Mailbox) == "mailbox");
    CHECK_FALSE(slash::render::parse_vsync_mode("on").has_value());
}

TEST_CASE("a device with no window records the V-Sync mode it is given") {
    auto null_device = create_null_device();
    CHECK(null_device->vsync() == VsyncMode::Enabled);
    CHECK(null_device->set_vsync(VsyncMode::Adaptive) == VsyncMode::Adaptive);
    CHECK(null_device->vsync() == VsyncMode::Adaptive);

    auto device = gpu_device();
    if (device == nullptr) {
        return;
    }
    CHECK(device->vsync() == VsyncMode::Enabled);
    CHECK(device->set_vsync(VsyncMode::Disabled) == VsyncMode::Disabled);
    CHECK(device->vsync() == VsyncMode::Disabled);

    if (auto gl = gl_device(); gl != nullptr) {
        CHECK(gl->set_vsync(VsyncMode::Mailbox) == VsyncMode::Mailbox);
    }
}

#ifndef __EMSCRIPTEN__
TEST_CASE("a window's V-Sync mode changes its present mode, falling back to enabled") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    auto platform = slash::platform::Platform::create(
        {.title = "vsync test", .width = 64, .height = 64, .headless = false});
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    std::unique_ptr<RenderDevice> device;
    if (platform.ok()) {
        auto created =
            create_device({.window = platform.value().window(), .driver = "auto", .debug = false});
        if (created.ok()) {
            device = std::move(created).value();
        }
    }
    if (device == nullptr) {
#ifdef __linux__
        if (!slash::platform::environment_variable("SLASH_EXPECT_GPU").empty()) {
            FAIL("SLASH_EXPECT_GPU is set, but no GPU device works with an offscreen window");
        }
#endif
        MESSAGE("no GPU window here, so present modes are not checked");
        return;
    }
    CHECK(device->vsync() == VsyncMode::Enabled);
    CHECK(device->set_vsync(VsyncMode::Adaptive) == VsyncMode::Enabled);
    const VsyncMode mailbox = device->set_vsync(VsyncMode::Mailbox);
    CHECK((mailbox == VsyncMode::Mailbox || mailbox == VsyncMode::Enabled));
    CHECK(device->vsync() == mailbox);
    CHECK(slash::render::draw_empty_frame(*device, slash::render::kDefaultClearColor).ok());
    const VsyncMode disabled = device->set_vsync(VsyncMode::Disabled);
    CHECK((disabled == VsyncMode::Disabled || disabled == VsyncMode::Enabled));
    CHECK(slash::render::draw_empty_frame(*device, slash::render::kDefaultClearColor).ok());
    CHECK(device->set_vsync(VsyncMode::Enabled) == VsyncMode::Enabled);
    CHECK(device->stats().frames == 2);
}

namespace {
void check_gl_window(bool es) {
    const char* driver = es ? "opengl_es" : "opengl";
    CAPTURE(driver);
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    auto platform = slash::platform::Platform::create({.title = "opengl test",
                                                       .width = 64,
                                                       .height = 48,
                                                       .headless = false,
                                                       .opengl = true,
                                                       .opengl_es = es});
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    std::unique_ptr<RenderDevice> device;
    std::string error = "no window";
    if (platform.ok()) {
        auto created =
            create_device({.window = platform.value().window(), .driver = driver, .debug = false});
        if (created.ok()) {
            device = std::move(created).value();
        } else {
            error = created.error().message;
        }
    }
    if (device == nullptr) {
#ifdef __linux__
        if (!slash::platform::environment_variable("SLASH_EXPECT_GPU").empty()) {
            FAIL("SLASH_EXPECT_GPU is set, but no OpenGL window works: " << error);
        }
#endif
        MESSAGE("no OpenGL window here, so it is not checked: " << error);
        return;
    }
    CHECK(device->backend() ==
          (es ? slash::render::Backend::OpenGlEs : slash::render::Backend::OpenGl));
    CHECK(device->vsync() == VsyncMode::Enabled);
    CHECK(device->set_vsync(VsyncMode::Mailbox) == VsyncMode::Enabled);
    const VsyncMode adaptive = device->set_vsync(VsyncMode::Adaptive);
    CHECK((adaptive == VsyncMode::Adaptive || adaptive == VsyncMode::Enabled));
    CHECK(slash::render::draw_empty_frame(*device, slash::render::kDefaultClearColor).ok());

    REQUIRE(device->begin_frame({.target = TextureId::None, .clear = {}, .view = {}}).value());
    REQUIRE(device->draw(TextureId::None, rect(0, 0, 32, 24, {255, 0, 0, 255})).ok());
    CHECK(device->end_frame().ok());
    SDL_SetWindowSize(platform.value().window(), 80, 60);
    CHECK(slash::render::draw_empty_frame(*device, slash::render::kDefaultClearColor).ok());
    CHECK(device->set_vsync(VsyncMode::Enabled) == VsyncMode::Enabled);
    CHECK(device->stats().frames == 3);
    CHECK(device->stats().draws == 1);
}

}

TEST_CASE("an OpenGL window draws frames and changes its swap interval") {
    check_gl_window(false);
    check_gl_window(true);
}

TEST_CASE("the OpenGL device needs a window made for OpenGL") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    auto platform = slash::platform::Platform::create(
        {.title = "not opengl", .width = 32, .height = 32, .headless = false, .opengl = false});
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    if (!platform.ok()) {
        MESSAGE("no offscreen window here: " << platform.error().message);
        return;
    }
    auto device =
        create_device({.window = platform.value().window(), .driver = "opengl", .debug = false});
    CHECK(error_of(device) ==
          "the window wasn't made for OpenGL; create it with SDL_WINDOW_OPENGL");
}
#endif

TEST_CASE("sampler key normalizes anisotropy for nearest, non-mipped and clamped keys") {
    using slash::render::effective_anisotropy;
    using slash::render::normalize_sampler_key;
    using slash::render::SamplerKey;

    CHECK(effective_anisotropy({.filter = Filter::Linear, .mipmaps = true, .max_anisotropy = 8}) ==
          8);
    CHECK(effective_anisotropy({.filter = Filter::Linear, .mipmaps = true, .max_anisotropy = 32}) ==
          16);
    CHECK(effective_anisotropy({.filter = Filter::Linear, .mipmaps = true, .max_anisotropy = 0}) ==
          1);
    CHECK(effective_anisotropy({.filter = Filter::Linear, .mipmaps = false, .max_anisotropy = 8}) ==
          1);
    CHECK(effective_anisotropy({.filter = Filter::Nearest, .mipmaps = true, .max_anisotropy = 8}) ==
          1);

    const SamplerKey raw{
        .filter = Filter::Nearest, .mipmaps = true, .repeat = true, .max_anisotropy = 8};
    const SamplerKey normalized = normalize_sampler_key(raw);
    CHECK(normalized.filter == Filter::Nearest);
    CHECK(normalized.mipmaps);
    CHECK(normalized.repeat);
    CHECK(normalized.max_anisotropy == 1);
    CHECK(normalized ==
          SamplerKey{
              .filter = Filter::Nearest, .mipmaps = true, .repeat = true, .max_anisotropy = 1});
}

TEST_CASE("GPU devices sample lower mip levels on multi-level textures") {
    const auto fill_level = [](std::vector<std::uint8_t>& out, std::uint32_t w, std::uint32_t h,
                               Rgba color) {
        for (std::uint32_t i = 0; i < w * h; ++i) {
            out.insert(out.end(), color.begin(), color.end());
        }
    };
    std::vector<std::uint8_t> mipped_bytes;
    fill_level(mipped_bytes, 8, 8, {255, 0, 0, 255});
    fill_level(mipped_bytes, 4, 4, {0, 255, 0, 255});
    fill_level(mipped_bytes, 2, 2, {0, 0, 255, 255});
    fill_level(mipped_bytes, 1, 1, {255, 255, 0, 255});
    std::vector<std::uint8_t> level0_bytes;
    fill_level(level0_bytes, 8, 8, {255, 0, 0, 255});

    for (const int kind : {0, 1, 2}) {
        std::unique_ptr<RenderDevice> device;
        if (kind == 0) {
            device = gpu_device();
        } else if (kind == 1) {
            device = gl_device();
        } else {
            device = slash::render::create_software_device();
        }
        if (device == nullptr) {
            continue;
        }
        CAPTURE(slash::render::backend_name(device->backend()));

        auto target2 = device->create_texture(target_desc(2));
        REQUIRE(target2.ok());
        auto target4 = device->create_texture(target_desc(4));
        REQUIRE(target4.ok());
        auto single = device->create_texture(
            {.width = 8, .height = 8, .filter = Filter::Linear, .mip_levels = 1}, level0_bytes);
        REQUIRE(single.ok());
        auto mipped_linear = device->create_texture({.width = 8,
                                                     .height = 8,
                                                     .filter = Filter::Linear,
                                                     .mip_levels = 4,
                                                     .max_anisotropy = 8},
                                                    mipped_bytes);
        REQUIRE(mipped_linear.ok());
        auto mipped_nearest = device->create_texture(
            {.width = 8, .height = 8, .filter = Filter::Nearest, .mip_levels = 4}, mipped_bytes);
        REQUIRE(mipped_nearest.ok());

        const Frame frame2{.clear = {}, .view = pixel_projection(2.0F, 2.0F)};
        const Image single_drawn =
            render(*device, target2.value(), frame2, {{single.value(), rect(0, 0, 2, 2)}});
        CHECK(single_drawn.pixels[0] >= 250);
        CHECK(single_drawn.pixels[1] <= 5);
        CHECK(single_drawn.pixels[2] <= 5);

        const Image linear2 =
            render(*device, target2.value(), frame2, {{mipped_linear.value(), rect(0, 0, 2, 2)}});
        CAPTURE(static_cast<int>(linear2.pixels[0]));
        CAPTURE(static_cast<int>(linear2.pixels[1]));
        CAPTURE(static_cast<int>(linear2.pixels[2]));
        CHECK(linear2.pixels[0] < 80);
        CHECK(linear2.pixels[2] > 150);

        const Image nearest2 =
            render(*device, target2.value(), frame2, {{mipped_nearest.value(), rect(0, 0, 2, 2)}});
        CAPTURE(static_cast<int>(nearest2.pixels[0]));
        CAPTURE(static_cast<int>(nearest2.pixels[1]));
        CAPTURE(static_cast<int>(nearest2.pixels[2]));
        CHECK(nearest2.pixels[0] < 80);
        CHECK(nearest2.pixels[2] > 150);

        const Frame frame4{.clear = {}, .view = pixel_projection(4.0F, 4.0F)};
        const Image linear4 =
            render(*device, target4.value(), frame4, {{mipped_linear.value(), rect(0, 0, 4, 4)}});
        CAPTURE(static_cast<int>(linear4.pixels[0]));
        CAPTURE(static_cast<int>(linear4.pixels[1]));
        CAPTURE(static_cast<int>(linear4.pixels[2]));
        CHECK(linear4.pixels[1] > 150);
        CHECK(linear4.pixels[0] < 80);

        device->destroy_texture(mipped_nearest.value());
        device->destroy_texture(mipped_linear.value());
        device->destroy_texture(single.value());
        device->destroy_texture(target4.value());
        device->destroy_texture(target2.value());
    }
}

TEST_CASE("R8 textures create, update odd-width regions, and account bytes identically") {
    const auto check_odd_r8 = [](RenderDevice& device, std::uint32_t width, std::uint32_t height,
                                 std::uint32_t rx, std::uint32_t ry, std::uint32_t rw,
                                 std::uint32_t rh) {
        std::vector<std::uint8_t> initial(std::size_t{width} * height);
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                initial[(std::size_t{y} * width) + x] =
                    static_cast<std::uint8_t>(((y * 37U) + (x * 23U) + 17U) & 0xFFU);
            }
        }
        const std::uint64_t before_bytes = device.stats().texture_bytes;
        auto texture = device.create_texture({.width = width,
                                              .height = height,
                                              .filter = Filter::Nearest,
                                              .format = TextureFormat::R8},
                                             initial);
        REQUIRE(texture.ok());
        CHECK(device.stats().texture_bytes - before_bytes == std::uint64_t{width} * height);

        auto target = device.create_texture(
            {.width = width, .height = height, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        const Frame frame{
            .clear = {0.0F, 0.0F, 0.0F, 0.0F},
            .view = pixel_projection(static_cast<float>(width), static_cast<float>(height))};
        const Image first = render(
            device, target.value(), frame,
            {{texture.value(), rect(0, 0, static_cast<float>(width), static_cast<float>(height))}});
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::uint8_t v = initial[(std::size_t{y} * width) + x];
                CHECK(pixel_is(first, x, y, {v, 0, 0, 255}).empty());
            }
        }

        std::vector<std::uint8_t> patch(std::size_t{rw} * rh);
        std::vector<std::uint8_t> expected = initial;
        for (std::uint32_t py = 0; py < rh; ++py) {
            for (std::uint32_t px = 0; px < rw; ++px) {
                const auto v = static_cast<std::uint8_t>((250U - (py * 40U) - (px * 31U)) & 0xFFU);
                patch[(std::size_t{py} * rw) + px] = v;
                expected[(std::size_t{ry + py} * width) + (rx + px)] = v;
            }
        }
        const std::uint64_t before_update = device.stats().texture_bytes;
        REQUIRE(device.update_texture_region(texture.value(), rx, ry, rw, rh, patch).ok());
        CHECK(device.stats().texture_bytes == before_update);

        const Image second = render(
            device, target.value(), frame,
            {{texture.value(), rect(0, 0, static_cast<float>(width), static_cast<float>(height))}});
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::uint8_t v = expected[(std::size_t{y} * width) + x];
                CHECK(pixel_is(second, x, y, {v, 0, 0, 255}).empty());
            }
        }

        std::vector<std::uint8_t> replaced(std::size_t{width} * height);
        for (std::size_t i = 0; i < replaced.size(); ++i) {
            replaced[i] = static_cast<std::uint8_t>((i * 41U + 9U) & 0xFFU);
        }
        REQUIRE(device.update_texture(texture.value(), replaced).ok());
        const Image third = render(
            device, target.value(), frame,
            {{texture.value(), rect(0, 0, static_cast<float>(width), static_cast<float>(height))}});
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::uint8_t v = replaced[(std::size_t{y} * width) + x];
                CHECK(pixel_is(third, x, y, {v, 0, 0, 255}).empty());
            }
        }

        device.destroy_texture(target.value());
        device.destroy_texture(texture.value());
    };

    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        CHECK(device->supports(TextureFormat::R8));
        check_odd_r8(*device, 5, 3, 1, 1, 3, 1);
        check_odd_r8(*device, 7, 5, 2, 1, 3, 3);

        auto empty_r8 = device->create_texture(
            {.width = 3, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::R8});
        REQUIRE(empty_r8.ok());
        auto target = device->create_texture(
            {.width = 3, .height = 2, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        const Image cleared =
            render(*device, target.value(),
                   {.clear = {0.0F, 0.0F, 0.0F, 0.0F}, .view = pixel_projection(3.0F, 2.0F)},
                   {{empty_r8.value(), rect(0, 0, 3, 2)}});
        for (std::uint32_t y = 0; y < 2; ++y) {
            for (std::uint32_t x = 0; x < 3; ++x) {
                CHECK(pixel_is(cleared, x, y, {0, 0, 0, 255}).empty());
            }
        }
        device->destroy_texture(target.value());
        device->destroy_texture(empty_r8.value());
    }
}

TEST_CASE("R8 coverage sampling matches RGBA8 alpha masks on every drawing device") {
    constexpr std::uint32_t kW = 5;
    constexpr std::uint32_t kH = 3;
    const std::vector<std::uint8_t> cov{
        0, 64, 128, 191, 255, 255, 191, 128, 64, 0, 32, 96, 160, 224, 255,
    };
    std::vector<std::uint8_t> rgba;
    rgba.reserve(cov.size() * 4);
    for (const std::uint8_t a : cov) {
        rgba.insert(rgba.end(), {255, 255, 255, a});
    }
    const Rgba tint{200, 100, 50, 180};
    const Color bg{.r = 20.0F / 255.0F, .g = 40.0F / 255.0F, .b = 60.0F / 255.0F, .a = 1.0F};

    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        auto r8 = device->create_texture(
            {.width = kW, .height = kH, .filter = Filter::Nearest, .format = TextureFormat::R8},
            cov);
        REQUIRE(r8.ok());
        auto mask = device->create_texture(
            {.width = kW, .height = kH, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            rgba);
        REQUIRE(mask.ok());
        auto target_r8 = device->create_texture(
            {.width = kW, .height = kH, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target_r8.ok());
        auto target_rgba = device->create_texture(
            {.width = kW, .height = kH, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target_rgba.ok());

        const Frame frame{.clear = bg,
                          .view = pixel_projection(static_cast<float>(kW), static_cast<float>(kH))};
        const std::vector<Vertex2D> quad =
            rect(0, 0, static_cast<float>(kW), static_cast<float>(kH), tint);

        Material coverage_mat;
        coverage_mat.coverage = true;
        Frame r8_frame = frame;
        r8_frame.target = target_r8.value();
        REQUIRE(device->begin_frame(r8_frame).ok());
        REQUIRE(device->draw(r8.value(), quad, coverage_mat).ok());
        REQUIRE(device->end_frame().ok());
        auto img_r8 = device->read_texture(target_r8.value());
        REQUIRE(img_r8.ok());

        Frame rgba_frame = frame;
        rgba_frame.target = target_rgba.value();
        REQUIRE(device->begin_frame(rgba_frame).ok());
        REQUIRE(device->draw(mask.value(), quad, Material{}).ok());
        REQUIRE(device->end_frame().ok());
        auto img_rgba = device->read_texture(target_rgba.value());
        REQUIRE(img_rgba.ok());

        for (std::uint32_t y = 0; y < kH; ++y) {
            for (std::uint32_t x = 0; x < kW; ++x) {
                const std::size_t at = ((std::size_t{y} * kW) + x) * 4;
                const Rgba expected{img_rgba.value().pixels[at], img_rgba.value().pixels[at + 1],
                                    img_rgba.value().pixels[at + 2],
                                    img_rgba.value().pixels[at + 3]};
                CHECK(pixel_is(img_r8.value(), x, y, expected).empty());
            }
        }

        const std::uint64_t draws_before = device->stats().draws;
        REQUIRE(device->begin_frame(r8_frame).ok());
        REQUIRE(device->draw(r8.value(), quad, Material{}).ok());
        REQUIRE(device->draw(r8.value(), quad, coverage_mat).ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().draws - draws_before == 2);

        device->destroy_texture(target_rgba.value());
        device->destroy_texture(target_r8.value());
        device->destroy_texture(mask.value());
        device->destroy_texture(r8.value());
    }
}

TEST_CASE("update_texture_region updates RGBA8 and RGBA16F sub-rects without touching borders") {
    const auto pack_half_rgba = [](const std::array<float, 4>& color) {
        std::array<std::uint8_t, 8> out{};
        for (std::size_t i = 0; i < 4; ++i) {
            const std::uint16_t bits = slash::render::float_to_half(color.at(i));
            out.at(i * 2) = static_cast<std::uint8_t>(bits & 0xFFU);
            out.at((i * 2) + 1) = static_cast<std::uint8_t>(bits >> 8U);
        }
        return out;
    };

    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        auto target = device->create_texture(
            {.width = 4, .height = 4, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        const Frame frame{.clear = {}, .view = pixel_projection(4.0F, 4.0F)};

        std::vector<std::uint8_t> base_rgba;
        for (int i = 0; i < 16; ++i) {
            base_rgba.insert(base_rgba.end(), {10, 20, 30, 255});
        }
        auto rgba_tex = device->create_texture(
            {.width = 4, .height = 4, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            base_rgba);
        REQUIRE(rgba_tex.ok());
        const std::vector<std::uint8_t> patch_rgba{
            255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255,
        };
        REQUIRE(device->update_texture_region(rgba_tex.value(), 1, 1, 2, 2, patch_rgba).ok());
        const Image rgba_out =
            render(*device, target.value(), frame, {{rgba_tex.value(), rect(0, 0, 4, 4)}});
        CHECK(pixel_is(rgba_out, 0, 0, {10, 20, 30, 255}).empty());
        CHECK(pixel_is(rgba_out, 3, 3, {10, 20, 30, 255}).empty());
        CHECK(pixel_is(rgba_out, 1, 1, {255, 0, 0, 255}).empty());
        CHECK(pixel_is(rgba_out, 2, 1, {0, 255, 0, 255}).empty());
        CHECK(pixel_is(rgba_out, 1, 2, {0, 0, 255, 255}).empty());
        CHECK(pixel_is(rgba_out, 2, 2, {255, 255, 0, 255}).empty());
        device->destroy_texture(rgba_tex.value());

        const auto base_half = pack_half_rgba({0.0F, 0.25F, 0.5F, 1.0F});
        std::vector<std::uint8_t> base_f16;
        for (int i = 0; i < 16; ++i) {
            base_f16.insert(base_f16.end(), base_half.begin(), base_half.end());
        }
        auto f16_tex = device->create_texture(
            {.width = 4, .height = 4, .filter = Filter::Nearest, .format = TextureFormat::Rgba16F},
            base_f16);
        REQUIRE(f16_tex.ok());
        const auto patch_half = pack_half_rgba({1.0F, 0.0F, 0.5F, 1.0F});
        std::vector<std::uint8_t> patch_f16;
        for (int i = 0; i < 4; ++i) {
            patch_f16.insert(patch_f16.end(), patch_half.begin(), patch_half.end());
        }
        REQUIRE(device->update_texture_region(f16_tex.value(), 1, 1, 2, 2, patch_f16).ok());
        const Image f16_out =
            render(*device, target.value(), frame, {{f16_tex.value(), rect(0, 0, 4, 4)}});
        CHECK(pixel_is(f16_out, 0, 0, {0, 64, 128, 255}).empty());
        CHECK(pixel_is(f16_out, 3, 3, {0, 64, 128, 255}).empty());
        CHECK(pixel_is(f16_out, 1, 1, {255, 0, 128, 255}).empty());
        CHECK(pixel_is(f16_out, 2, 2, {255, 0, 128, 255}).empty());
        device->destroy_texture(f16_tex.value());
        device->destroy_texture(target.value());
    }
}

TEST_CASE("minified mipmapped R8 coverage matches RGBA8 and region updates keep lower mips") {
    const auto fill_r8 = [](std::vector<std::uint8_t>& out, std::uint32_t w, std::uint32_t h,
                            std::uint8_t value) {
        out.insert(out.end(), std::size_t{w} * h, value);
    };
    const auto fill_rgba = [](std::vector<std::uint8_t>& out, std::uint32_t w, std::uint32_t h,
                              std::array<std::uint8_t, 4> value) {
        for (std::size_t i = 0; i < std::size_t{w} * h; ++i) {
            out.insert(out.end(), value.begin(), value.end());
        }
    };

    std::vector<std::uint8_t> r8_chain;
    fill_r8(r8_chain, 8, 8, 255);
    fill_r8(r8_chain, 4, 4, 128);
    fill_r8(r8_chain, 2, 2, 0);
    fill_r8(r8_chain, 1, 1, 64);

    std::vector<std::uint8_t> rgba_chain;
    fill_rgba(rgba_chain, 8, 8, {255, 255, 255, 255});
    fill_rgba(rgba_chain, 4, 4, {255, 255, 255, 128});
    fill_rgba(rgba_chain, 2, 2, {255, 255, 255, 0});
    fill_rgba(rgba_chain, 1, 1, {255, 255, 255, 64});

    std::vector<std::uint8_t> r8_levels;
    fill_r8(r8_levels, 8, 8, 255);
    fill_r8(r8_levels, 4, 4, 128);
    fill_r8(r8_levels, 2, 2, 64);
    fill_r8(r8_levels, 1, 1, 32);

    std::vector<std::uint8_t> normal_chain;
    fill_rgba(normal_chain, 8, 8, {128, 128, 255, 255});
    fill_rgba(normal_chain, 4, 4, {128, 128, 255, 255});
    fill_rgba(normal_chain, 2, 2, {192, 128, 210, 255});
    fill_rgba(normal_chain, 1, 1, {64, 128, 210, 255});

    std::vector<std::uint8_t> spec_chain;
    fill_rgba(spec_chain, 8, 8, {0, 0, 0, 255});
    fill_rgba(spec_chain, 4, 4, {128, 128, 128, 255});
    fill_rgba(spec_chain, 2, 2, {180, 100, 60, 255});
    fill_rgba(spec_chain, 1, 1, {0, 255, 0, 255});

    std::vector<std::uint8_t> lit_r8_chain;
    fill_r8(lit_r8_chain, 8, 8, 64);
    fill_r8(lit_r8_chain, 4, 4, 128);
    fill_r8(lit_r8_chain, 2, 2, 192);
    fill_r8(lit_r8_chain, 1, 1, 32);

    std::vector<std::uint8_t> lit_rgba_chain;
    fill_rgba(lit_rgba_chain, 8, 8, {255, 255, 255, 64});
    fill_rgba(lit_rgba_chain, 4, 4, {255, 255, 255, 128});
    fill_rgba(lit_rgba_chain, 2, 2, {255, 255, 255, 192});
    fill_rgba(lit_rgba_chain, 1, 1, {255, 255, 255, 32});

    std::vector<std::uint8_t> ref_base_mip2;
    fill_rgba(ref_base_mip2, 2, 2, {255, 255, 255, 192});
    std::vector<std::uint8_t> ref_base_mip0;
    fill_rgba(ref_base_mip0, 2, 2, {255, 255, 255, 64});
    std::vector<std::uint8_t> ref_normal_mip2;
    fill_rgba(ref_normal_mip2, 2, 2, {192, 128, 210, 255});
    std::vector<std::uint8_t> ref_normal_mip0;
    fill_rgba(ref_normal_mip0, 2, 2, {128, 128, 255, 255});
    std::vector<std::uint8_t> ref_spec_mip2;
    fill_rgba(ref_spec_mip2, 2, 2, {180, 100, 60, 255});
    std::vector<std::uint8_t> ref_spec_mip0;
    fill_rgba(ref_spec_mip0, 2, 2, {0, 0, 0, 255});

    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        auto target2 = device->create_texture(
            {.width = 2, .height = 2, .filter = Filter::Nearest, .render_target = true});
        auto target8 = device->create_texture(
            {.width = 8, .height = 8, .filter = Filter::Nearest, .render_target = true});
        auto r8 = device->create_texture({.width = 8,
                                          .height = 8,
                                          .filter = Filter::Nearest,
                                          .format = TextureFormat::R8,
                                          .mip_levels = 4},
                                         r8_chain);
        auto rgba = device->create_texture({.width = 8,
                                            .height = 8,
                                            .filter = Filter::Nearest,
                                            .format = TextureFormat::Rgba8,
                                            .mip_levels = 4},
                                           rgba_chain);
        REQUIRE(target2.ok());
        REQUIRE(target8.ok());
        REQUIRE(r8.ok());
        REQUIRE(rgba.ok());

        const std::vector<Vertex2D> quad2 = rect(0, 0, 2, 2, {255, 255, 255, 255});
        Material coverage;
        coverage.coverage = true;

        Frame frame2{.target = target2.value(),
                     .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                     .view = pixel_projection(2.0F, 2.0F)};
        REQUIRE(device->begin_frame(frame2).ok());
        REQUIRE(device->draw(r8.value(), quad2, coverage).ok());
        REQUIRE(device->end_frame().ok());
        auto cov_img = device->read_texture(target2.value());
        REQUIRE(cov_img.ok());

        REQUIRE(device->begin_frame(frame2).ok());
        REQUIRE(device->draw(rgba.value(), quad2, Material{}).ok());
        REQUIRE(device->end_frame().ok());
        auto ref_img = device->read_texture(target2.value());
        REQUIRE(ref_img.ok());

        CHECK(pixel_is(cov_img.value(), 0, 0, {0, 0, 0, 255}).empty());
        CHECK(pixel_is(ref_img.value(), 0, 0, {0, 0, 0, 255}).empty());

        auto lit_r8 = device->create_texture({.width = 8,
                                              .height = 8,
                                              .filter = Filter::Nearest,
                                              .format = TextureFormat::R8,
                                              .mip_levels = 4},
                                             lit_r8_chain);
        auto lit_rgba = device->create_texture({.width = 8,
                                                .height = 8,
                                                .filter = Filter::Nearest,
                                                .format = TextureFormat::Rgba8,
                                                .mip_levels = 4},
                                               lit_rgba_chain);
        auto normal = device->create_texture({.width = 8,
                                              .height = 8,
                                              .filter = Filter::Nearest,
                                              .format = TextureFormat::Rgba8,
                                              .mip_levels = 4},
                                             normal_chain);
        auto spec = device->create_texture({.width = 8,
                                            .height = 8,
                                            .filter = Filter::Nearest,
                                            .format = TextureFormat::Rgba8,
                                            .mip_levels = 4},
                                           spec_chain);
        auto base_mip2 = device->create_texture(
            {.width = 2, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            ref_base_mip2);
        auto base_mip0 = device->create_texture(
            {.width = 2, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            ref_base_mip0);
        auto normal_mip2 = device->create_texture(
            {.width = 2, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            ref_normal_mip2);
        auto normal_mip0 = device->create_texture(
            {.width = 2, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            ref_normal_mip0);
        auto spec_mip2 = device->create_texture(
            {.width = 2, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            ref_spec_mip2);
        auto spec_mip0 = device->create_texture(
            {.width = 2, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            ref_spec_mip0);
        REQUIRE(lit_r8.ok());
        REQUIRE(lit_rgba.ok());
        REQUIRE(normal.ok());
        REQUIRE(spec.ok());
        REQUIRE(base_mip2.ok());
        REQUIRE(base_mip0.ok());
        REQUIRE(normal_mip2.ok());
        REQUIRE(normal_mip0.ok());
        REQUIRE(spec_mip2.ok());
        REQUIRE(spec_mip0.ok());

        slash::render::Light light;
        light.position = {4.0F, 1.0F};
        light.height = 1.0F;
        light.color = {0.7F, 0.7F, 0.7F, 1.0F};
        light.blend = BlendMode::Add;
        Frame lit_frame = frame2;
        lit_frame.lighting.lights = {light};

        Material lit_cov;
        lit_cov.coverage = true;
        lit_cov.shading.mode = slash::render::LightMode::Normal;
        lit_cov.shading.ambient = {0.1F, 0.1F, 0.1F, 1.0F};
        lit_cov.shading.normal_map = normal.value();
        lit_cov.shading.specular_map = spec.value();
        lit_cov.shading.specular = {1.0F, 1.0F, 1.0F, 0.25F};

        const auto draw_lit = [&](TextureId tex, const Material& mat) -> Image {
            REQUIRE(device->begin_frame(lit_frame).ok());
            REQUIRE(device->draw(tex, quad2, mat).ok());
            REQUIRE(device->end_frame().ok());
            auto out = device->read_texture(target2.value());
            REQUIRE(out.ok());
            return std::move(out).value();
        };
        const auto max_diff = [](const Image& a, const Image& b) -> int {
            int worst = 0;
            for (std::size_t i = 0; i < a.pixels.size(); ++i) {
                worst = std::max(worst, std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
            }
            return worst;
        };

        const Image lit_cov_img = draw_lit(lit_r8.value(), lit_cov);

        Material lit_ref = lit_cov;
        lit_ref.coverage = false;
        lit_ref.shading.normal_map = normal_mip2.value();
        lit_ref.shading.specular_map = spec_mip2.value();
        const Image lit_ref_img = draw_lit(base_mip2.value(), lit_ref);

        for (std::uint32_t y = 0; y < 2; ++y) {
            for (std::uint32_t x = 0; x < 2; ++x) {
                const std::size_t at = ((std::size_t{y} * 2) + x) * 4;
                const Rgba want{lit_ref_img.pixels[at], lit_ref_img.pixels[at + 1],
                                lit_ref_img.pixels[at + 2], lit_ref_img.pixels[at + 3]};
                CHECK(pixel_is(lit_cov_img, x, y, want).empty());
            }
        }

        const Image diff_base = draw_lit(base_mip0.value(), lit_ref);
        CHECK(max_diff(lit_ref_img, diff_base) > 4);

        Material lit_normal_mip0 = lit_ref;
        lit_normal_mip0.shading.normal_map = normal_mip0.value();
        const Image diff_normal = draw_lit(base_mip2.value(), lit_normal_mip0);
        CHECK(max_diff(lit_ref_img, diff_normal) > 4);

        Material lit_spec_mip0 = lit_ref;
        lit_spec_mip0.shading.specular_map = spec_mip0.value();
        const Image diff_spec = draw_lit(base_mip2.value(), lit_spec_mip0);
        CHECK(max_diff(lit_ref_img, diff_spec) > 4);

        if (device->backend() != slash::render::Backend::Software) {
            Material lit_mipped_level0 = lit_cov;
            lit_mipped_level0.coverage = false;
            const Image mipped_level0_img = draw_lit(lit_rgba.value(), lit_mipped_level0);
            CHECK(max_diff(lit_cov_img, mipped_level0_img) > 4);
        }

        auto mipped = device->create_texture({.width = 8,
                                              .height = 8,
                                              .filter = Filter::Nearest,
                                              .format = TextureFormat::R8,
                                              .mip_levels = 4},
                                             r8_levels);
        REQUIRE(mipped.ok());
        const std::vector<std::uint8_t> zeros(64, 0);
        REQUIRE(device->update_texture_region(mipped.value(), 0, 0, 8, 8, zeros).ok());

        const Image level0 =
            render(*device, target8.value(),
                   {.clear = {0.0F, 0.0F, 0.0F, 0.0F}, .view = pixel_projection(8.0F, 8.0F)},
                   {{mipped.value(), rect(0, 0, 8, 8)}});
        CHECK(pixel_is(level0, 0, 0, {0, 0, 0, 255}).empty());
        CHECK(pixel_is(level0, 7, 7, {0, 0, 0, 255}).empty());

        const Image level2 =
            render(*device, target2.value(),
                   {.clear = {0.0F, 0.0F, 0.0F, 0.0F}, .view = pixel_projection(2.0F, 2.0F)},
                   {{mipped.value(), rect(0, 0, 2, 2)}});
        CHECK(pixel_is(level2, 0, 0, {64, 0, 0, 255}).empty());

        device->destroy_texture(mipped.value());
        device->destroy_texture(spec_mip0.value());
        device->destroy_texture(spec_mip2.value());
        device->destroy_texture(normal_mip0.value());
        device->destroy_texture(normal_mip2.value());
        device->destroy_texture(base_mip0.value());
        device->destroy_texture(base_mip2.value());
        device->destroy_texture(spec.value());
        device->destroy_texture(normal.value());
        device->destroy_texture(lit_rgba.value());
        device->destroy_texture(lit_r8.value());
        device->destroy_texture(rgba.value());
        device->destroy_texture(r8.value());
        device->destroy_texture(target8.value());
        device->destroy_texture(target2.value());
    }
}

TEST_CASE("hardware scissor validates, culls, batches, clamps, and matches across backends") {
    constexpr std::uint32_t kW = 64;
    constexpr std::uint32_t kH = 48;
    const auto full_quad =
        rect(0.0F, 0.0F, static_cast<float>(kW), static_cast<float>(kH), {255, 0, 0, 255});
    const auto green_quad =
        rect(0.0F, 0.0F, static_cast<float>(kW), static_cast<float>(kH), {0, 255, 0, 255});
    const auto blue_quad =
        rect(0.0F, 0.0F, static_cast<float>(kW), static_cast<float>(kH), {0, 0, 255, 255});
    const auto white_quad =
        rect(0.0F, 0.0F, static_cast<float>(kW), static_cast<float>(kH), {255, 255, 255, 255});

    {
        auto null_dev = create_device({.window = nullptr, .driver = "null", .debug = false});
        REQUIRE(null_dev.ok());
        auto target = null_dev.value()->create_texture(
            {.width = kW, .height = kH, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        REQUIRE(null_dev.value()
                    ->begin_frame(
                        {.target = target.value(),
                         .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                         .view = pixel_projection(static_cast<float>(kW), static_cast<float>(kH))})
                    .value());
        slash::render::Material bad_w;
        bad_w.scissor = std::array<std::int32_t, 4>{0, 0, -1, 10};
        CHECK_FALSE(null_dev.value()->draw(TextureId::None, full_quad, bad_w).ok());
        slash::render::Material bad_h;
        bad_h.scissor = std::array<std::int32_t, 4>{0, 0, 10, -2};
        CHECK_FALSE(null_dev.value()->draw(TextureId::None, full_quad, bad_h).ok());

        const std::uint64_t draws_before = null_dev.value()->stats().draws;
        const std::uint64_t tris_before = null_dev.value()->stats().triangles;
        slash::render::Material empty_s;
        empty_s.scissor = std::array<std::int32_t, 4>{80, 10, 16, 16};
        REQUIRE(null_dev.value()->draw(TextureId::None, full_quad, empty_s).ok());
        slash::render::Material zero_s;
        zero_s.scissor = std::array<std::int32_t, 4>{4, 4, 0, 10};
        REQUIRE(null_dev.value()->draw(TextureId::None, full_quad, zero_s).ok());
        CHECK(null_dev.value()->stats().draws == draws_before);
        CHECK(null_dev.value()->stats().triangles == tris_before);

        slash::render::Material extrema_lo;
        extrema_lo.scissor = std::array<std::int32_t, 4>{
            std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::max()};
        REQUIRE(null_dev.value()->draw(TextureId::None, full_quad, extrema_lo).ok());
        slash::render::Material extrema_hi;
        extrema_hi.scissor = std::array<std::int32_t, 4>{
            std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::max(),
            std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::max()};
        REQUIRE(null_dev.value()->draw(TextureId::None, full_quad, extrema_hi).ok());
        CHECK(null_dev.value()->stats().draws == draws_before);
        CHECK(null_dev.value()->stats().triangles == tris_before);

        auto particles = null_dev.value()->create_particles(4);
        REQUIRE(particles.ok());
        slash::render::Material s1;
        s1.scissor = std::array<std::int32_t, 4>{2, 3, 10, 8};
        REQUIRE(null_dev.value()->draw(TextureId::None, full_quad, s1).ok());
        REQUIRE(
            null_dev.value()->draw_particles(particles.value(), TextureId::None, {}, empty_s).ok());
        REQUIRE(null_dev.value()->draw(TextureId::None, green_quad, s1).ok());
        CHECK(null_dev.value()->stats().draws == draws_before + 1);
        CHECK(null_dev.value()->stats().triangles == tris_before + 4);
        slash::render::Material s2;
        s2.scissor = std::array<std::int32_t, 4>{40, 30, 12, 10};
        REQUIRE(null_dev.value()->draw(TextureId::None, blue_quad, s2).ok());
        CHECK(null_dev.value()->stats().draws == draws_before + 2);
        CHECK(null_dev.value()->stats().triangles == tris_before + 6);
        null_dev.value()->destroy_particles(particles.value());
        REQUIRE(null_dev.value()->end_frame().ok());
        null_dev.value()->destroy_texture(target.value());
    }

    {
        auto sw = slash::render::create_software_device();
        auto target = sw->create_texture(
            {.width = kW, .height = kH, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        auto particles = sw->create_particles(4);
        REQUIRE(particles.ok());
        REQUIRE(sw->begin_frame(
                      {.target = target.value(),
                       .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                       .view = pixel_projection(static_cast<float>(kW), static_cast<float>(kH))})
                    .value());
        const std::uint64_t draws_before = sw->stats().draws;
        const std::uint64_t tris_before = sw->stats().triangles;
        slash::render::Material s1;
        s1.scissor = std::array<std::int32_t, 4>{2, 3, 10, 8};
        slash::render::Material empty_s;
        empty_s.scissor = std::array<std::int32_t, 4>{80, 10, 16, 16};
        slash::render::Material bad_s;
        bad_s.scissor = std::array<std::int32_t, 4>{0, 0, -1, 10};
        CHECK_FALSE(sw->draw_particles(particles.value(), TextureId::None, {}, bad_s).ok());
        REQUIRE(sw->draw(TextureId::None, full_quad, s1).ok());
        REQUIRE(sw->draw_particles(particles.value(), TextureId::None, {}, empty_s).ok());
        REQUIRE(sw->draw(TextureId::None, green_quad, s1).ok());
        CHECK(sw->stats().draws == draws_before + 1);
        CHECK(sw->stats().triangles == tris_before + 4);
        REQUIRE(sw->end_frame().ok());
        sw->destroy_particles(particles.value());
        sw->destroy_texture(target.value());
    }

    std::optional<Image> reference;
    for (const int kind : {2, 0, 1}) {
        std::unique_ptr<RenderDevice> device;
        if (kind == 0) {
            device = gpu_device();
        } else if (kind == 1) {
            device = gl_device();
        } else {
            device = slash::render::create_software_device();
        }
        if (device == nullptr) {
            continue;
        }
        CAPTURE(slash::render::backend_name(device->backend()));
        auto target = device->create_texture(
            {.width = kW, .height = kH, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        const Mat4 view = pixel_projection(static_cast<float>(kW), static_cast<float>(kH));
        REQUIRE(device
                    ->begin_frame(
                        {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .view = view})
                    .value());

        slash::render::Material top_left;
        top_left.scissor = std::array<std::int32_t, 4>{-4, -3, 14, 11};
        REQUIRE(device->draw(TextureId::None, full_quad, top_left).ok());

        slash::render::Material bottom_right;
        bottom_right.scissor = std::array<std::int32_t, 4>{50, 34, 24, 20};
        REQUIRE(device->draw(TextureId::None, green_quad, bottom_right).ok());

        slash::render::Material offscreen;
        offscreen.scissor = std::array<std::int32_t, 4>{-30, 10, 20, 20};
        REQUIRE(device->draw(TextureId::None, blue_quad, offscreen).ok());

        slash::render::Material full;
        REQUIRE(device
                    ->draw(TextureId::None, rect(24.0F, 18.0F, 32.0F, 26.0F, {255, 255, 255, 255}),
                           full)
                    .ok());

        slash::render::Material bad;
        bad.scissor = std::array<std::int32_t, 4>{0, 0, 5, -1};
        CHECK_FALSE(device->draw(TextureId::None, white_quad, bad).ok());
        REQUIRE(device->end_frame().ok());

        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        CHECK(pixel_is(image.value(), 0, 0, {255, 0, 0, 255}).empty());
        CHECK(pixel_is(image.value(), 9, 7, {255, 0, 0, 255}).empty());
        CHECK(pixel_is(image.value(), 10, 7, {0, 0, 0, 255}).empty());
        CHECK(pixel_is(image.value(), 9, 8, {0, 0, 0, 255}).empty());

        CHECK(pixel_is(image.value(), 50, 34, {0, 255, 0, 255}).empty());
        CHECK(pixel_is(image.value(), 63, 47, {0, 255, 0, 255}).empty());
        CHECK(pixel_is(image.value(), 49, 34, {0, 0, 0, 255}).empty());
        CHECK(pixel_is(image.value(), 50, 33, {0, 0, 0, 255}).empty());

        CHECK(pixel_is(image.value(), 28, 22, {255, 255, 255, 255}).empty());
        CHECK(pixel_is(image.value(), 0, 47, {0, 0, 0, 255}).empty());
        CHECK(pixel_is(image.value(), 63, 0, {0, 0, 0, 255}).empty());

        if (!reference) {
            reference = image.value();
        } else {
            CHECK(image.value().pixels == reference->pixels);
        }
        device->destroy_texture(target.value());
    }
}

TEST_CASE("Shading z_index is ignored for Unshaded batching and preserved for Lit draws") {
    const auto device = slash::render::create_null_device();
    REQUIRE(device != nullptr);
    auto target = device->create_texture(
        {.width = 32, .height = 32, .filter = Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    const auto quad = rect(0.0F, 0.0F, 8.0F, 8.0F, {255, 255, 255, 255});

    REQUIRE(device
                ->begin_frame({.target = target.value(),
                               .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                               .view = pixel_projection(32.0F, 32.0F)})
                .value());
    const std::uint64_t draws_before = device->stats().draws;

    slash::render::Material unshaded_a;
    unshaded_a.shading.mode = slash::render::LightMode::Unshaded;
    unshaded_a.shading.z_index = 0;
    slash::render::Material unshaded_b = unshaded_a;
    unshaded_b.shading.z_index = 5;
    unshaded_b.shading.light_mask = 7;
    unshaded_b.shading.layer = 3;
    CHECK(unshaded_a == unshaded_b);
    REQUIRE(device->draw(TextureId::None, quad, unshaded_a).ok());
    REQUIRE(device->draw(TextureId::None, quad, unshaded_b).ok());
    CHECK(device->stats().draws - draws_before == 1);

    slash::render::Material lit_a;
    lit_a.shading.mode = slash::render::LightMode::Normal;
    lit_a.shading.z_index = 0;
    slash::render::Material lit_b = lit_a;
    lit_b.shading.z_index = 5;
    CHECK(lit_a != lit_b);
    REQUIRE(device->draw(TextureId::None, quad, lit_a).ok());
    REQUIRE(device->draw(TextureId::None, quad, lit_b).ok());
    CHECK(device->stats().draws - draws_before == 3);

    slash::render::Material normal_a = unshaded_a;
    normal_a.shading.normal_map = target.value();
    CHECK(normal_a != unshaded_a);

    slash::render::Material unshaded_spec_a = unshaded_a;
    unshaded_spec_a.shading.specular = {1.0F, 0.0F, 0.0F, 1.0F};
    slash::render::Material unshaded_spec_b = unshaded_a;
    unshaded_spec_b.shading.specular = {0.0F, 0.0F, 1.0F, 1.0F};
    CHECK(unshaded_spec_a != unshaded_spec_b);

    REQUIRE(device->end_frame().ok());
    device->destroy_texture(target.value());
}

#ifndef __EMSCRIPTEN__
TEST_CASE("unshaded custom shader draws with distinct specular colors never merge") {
    const auto compiled = slash::shader_compiler::compile({
        .path = "unshaded_specular.hlsl",
        .code = "void fragment() { COLOR = SPECULAR_SHININESS; }",
        .type = slash::render::ShaderType::Canvas,
        .params = {},
    });
    REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
    const std::vector<std::uint8_t> white_px{255, 255, 255, 255};
    const std::vector<Vertex2D> left_tri{
        {.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F, .rgba = {255, 255, 255, 255}},
        {.x = 16.0F, .y = 0.0F, .u = 1.0F, .v = 0.0F, .rgba = {255, 255, 255, 255}},
        {.x = 0.0F, .y = 16.0F, .u = 0.0F, .v = 1.0F, .rgba = {255, 255, 255, 255}},
    };
    const std::vector<Vertex2D> right_tri{
        {.x = 16.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F, .rgba = {255, 255, 255, 255}},
        {.x = 32.0F, .y = 0.0F, .u = 1.0F, .v = 0.0F, .rgba = {255, 255, 255, 255}},
        {.x = 16.0F, .y = 16.0F, .u = 0.0F, .v = 1.0F, .rgba = {255, 255, 255, 255}},
    };

    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        auto target = device->create_texture(
            {.width = 32, .height = 16, .filter = Filter::Nearest, .render_target = true});
        auto tex = device->create_texture(
            {.width = 1, .height = 1, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            white_px);
        auto spec_map = device->create_texture(
            {.width = 1, .height = 1, .filter = Filter::Nearest, .format = TextureFormat::Rgba8},
            white_px);
        auto shader = device->create_shader(compiled.value());
        REQUIRE(target.ok());
        REQUIRE(tex.ok());
        REQUIRE(spec_map.ok());
        REQUIRE(shader.ok());

        slash::render::Material first;
        first.shader = shader.value();
        first.shading.mode = slash::render::LightMode::Unshaded;
        first.shading.specular_map = spec_map.value();
        first.shading.specular = {1.0F, 0.0F, 0.0F, 1.0F};

        slash::render::Material second = first;
        second.shading.specular = {0.0F, 0.0F, 1.0F, 1.0F};

        const std::uint64_t draws_before = device->stats().draws;
        REQUIRE(device
                    ->begin_frame({.target = target.value(),
                                   .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                   .view = pixel_projection(32.0F, 16.0F)})
                    .value());
        REQUIRE(device->draw(tex.value(), left_tri, first).ok());
        REQUIRE(device->draw(tex.value(), right_tri, second).ok());
        REQUIRE(device->end_frame().ok());
        CHECK(device->stats().draws - draws_before == 2);

        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        const auto exact_pixel = [](const Image& img, std::uint32_t x, std::uint32_t y) {
            const std::size_t at = (std::size_t{y} * img.width + x) * 4;
            return std::array<std::uint8_t, 4>{img.pixels.at(at), img.pixels.at(at + 1),
                                               img.pixels.at(at + 2), img.pixels.at(at + 3)};
        };
        CHECK(exact_pixel(image.value(), 2, 2) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
        CHECK(exact_pixel(image.value(), 18, 2) == std::array<std::uint8_t, 4>{0, 0, 255, 255});

        device->destroy_shader(shader.value());
        device->destroy_texture(spec_map.value());
        device->destroy_texture(tex.value());
        device->destroy_texture(target.value());
    }
}
#endif

TEST_CASE("TextureFormat::R16 uploads, updates regions, and reports platform support") {
    auto null = slash::render::create_null_device();
    CHECK(null->supports(TextureFormat::R16));
    const std::vector<std::uint8_t> r16_init{
        0x00, 0x00, 0x00, 0x40, 0x00, 0x80, 0xFF, 0xFF, 0x00, 0x20, 0x00, 0x60,
    };
    const std::vector<std::uint8_t> r16_patch{0x00, 0xC0, 0xFF, 0xFF};
    auto null_tex = null->create_texture(
        {.width = 3, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::R16},
        r16_init);
    REQUIRE(null_tex.ok());
    CHECK(null->update_texture_region(null_tex.value(), 1, 0, 2, 1, r16_patch).ok());
    CHECK_FALSE(
        null->update_texture_region(null_tex.value(), 0, 0, 2, 1, std::vector<std::uint8_t>(3))
            .ok());
    CHECK(error_of(null->create_texture(
              {.width = 3, .height = 2, .render_target = true, .format = TextureFormat::R16})) ==
          "only RGBA8 textures are render targets, not r16 ones");
    null->destroy_texture(null_tex.value());

    const std::vector<Vertex2D> quad{
        {.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F, .rgba = {255, 255, 255, 255}},
        {.x = 3.0F, .y = 0.0F, .u = 1.0F, .v = 0.0F, .rgba = {255, 255, 255, 255}},
        {.x = 3.0F, .y = 2.0F, .u = 1.0F, .v = 1.0F, .rgba = {255, 255, 255, 255}},
        {.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F, .rgba = {255, 255, 255, 255}},
        {.x = 3.0F, .y = 2.0F, .u = 1.0F, .v = 1.0F, .rgba = {255, 255, 255, 255}},
        {.x = 0.0F, .y = 2.0F, .u = 0.0F, .v = 1.0F, .rgba = {255, 255, 255, 255}},
    };

    for (const auto& device : drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        if (device->backend() == slash::render::Backend::WebGpu ||
            device->backend() == slash::render::Backend::OpenGlEs) {
            CHECK_FALSE(device->supports(TextureFormat::R16));
        } else if (device->backend() == slash::render::Backend::Software ||
                   device->backend() == slash::render::Backend::OpenGl) {
            CHECK(device->supports(TextureFormat::R16));
        }
        auto tex = device->create_texture(
            {.width = 3, .height = 2, .filter = Filter::Nearest, .format = TextureFormat::R16},
            r16_init);
        REQUIRE(tex.ok());
        REQUIRE(device->update_texture_region(tex.value(), 1, 0, 2, 1, r16_patch).ok());
        auto target = device->create_texture(
            {.width = 3, .height = 2, .filter = Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        REQUIRE(device
                    ->begin_frame({.target = target.value(),
                                   .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                   .view = pixel_projection(3.0F, 2.0F)})
                    .value());
        REQUIRE(device->draw(tex.value(), quad).ok());
        REQUIRE(device->end_frame().ok());
        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        const auto red_at = [&](std::uint32_t x, std::uint32_t y) {
            return int{img.value().pixels[((std::size_t{y} * 3) + x) * 4]};
        };
        CHECK(std::abs(red_at(0, 0) - 0) <= 1);
        CHECK(std::abs(red_at(1, 0) - 192) <= 1);
        CHECK(std::abs(red_at(2, 0) - 255) <= 1);
        CHECK(std::abs(red_at(0, 1) - 255) <= 1);
        CHECK(std::abs(red_at(1, 1) - 32) <= 1);
        CHECK(std::abs(red_at(2, 1) - 96) <= 1);
        device->destroy_texture(target.value());
        device->destroy_texture(tex.value());
    }
}

TEST_CASE("convert_yuv_to_rgba validates arguments and matches CPU across backends") {
    using slash::render::YuvMatrix;
    using slash::render::YuvUpload;

    struct YuvCase {
        const char* name;
        std::uint32_t width;
        std::uint32_t height;
        int bits;
        bool ss_x;
        bool ss_y;
        bool monochrome;
        bool full_range;
        YuvMatrix matrix;
        std::size_t pad_y;
        std::size_t pad_c;
        Filter filter;
    };

    const std::array<YuvCase, 11> cases{{
        {"bt709_limited_i420_8b", 8, 6, 8, true, true, false, false, YuvMatrix::Bt709, 0, 0,
         Filter::Nearest},
        {"bt601_full_i420_8b", 8, 6, 8, true, true, false, true, YuvMatrix::Bt601, 5, 3,
         Filter::Nearest},
        {"bt2020_limited_i422_8b", 7, 5, 8, true, false, false, false, YuvMatrix::Bt2020, 4, 2,
         Filter::Nearest},
        {"identity_full_i444_8b", 5, 3, 8, false, false, false, true, YuvMatrix::Identity, 3, 3,
         Filter::Nearest},
        {"identity_limited_i444_8b", 6, 4, 8, false, false, false, false, YuvMatrix::Identity, 0, 0,
         Filter::Nearest},
        {"bt709_limited_i400_8b", 5, 3, 8, true, true, true, false, YuvMatrix::Bt709, 7, 0,
         Filter::Nearest},
        {"identity_limited_i400_8b", 4, 4, 8, true, true, true, false, YuvMatrix::Identity, 2, 0,
         Filter::Nearest},
        {"bt709_limited_i420_10b", 8, 6, 10, true, true, false, false, YuvMatrix::Bt709, 6, 4,
         Filter::Nearest},
        {"bt2020_full_i444_12b", 5, 3, 12, false, false, false, true, YuvMatrix::Bt2020, 4, 2,
         Filter::Nearest},
        {"bt601_limited_i420_10b_mono", 7, 5, 10, true, true, true, false, YuvMatrix::Bt601, 2, 0,
         Filter::Nearest},
        {"bt709_limited_i420_8b_linear", 8, 6, 8, true, true, false, false, YuvMatrix::Bt709, 0, 0,
         Filter::Linear},
    }};

    const auto make_planes = [](const YuvCase& c, std::vector<std::uint8_t>& y_buf,
                                std::vector<std::uint8_t>& u_buf,
                                std::vector<std::uint8_t>& v_buf) {
        const std::size_t bpp = c.bits > 8 ? 2U : 1U;
        const int extra = c.bits - 8;
        const int max_val = (1 << c.bits) - 1;
        const int y_lo = c.full_range ? 0 : (16 << extra);
        const int y_hi = c.full_range ? max_val : (235 << extra);
        const int c_lo = c.full_range ? 0 : (16 << extra);
        const int c_hi = c.full_range ? max_val : (240 << extra);
        const std::uint32_t cw = c.ss_x ? (c.width + 1U) / 2U : c.width;
        const std::uint32_t ch = c.ss_y ? (c.height + 1U) / 2U : c.height;
        const std::size_t y_stride = (std::size_t{c.width} * bpp) + c.pad_y;
        const std::size_t c_stride = c.monochrome ? 0 : ((std::size_t{cw} * bpp) + c.pad_c);
        y_buf.assign(y_stride * c.height, 0xA5);
        u_buf.assign(c_stride * ch, 0x5A);
        v_buf.assign(c_stride * ch, 0x3C);
        const auto put = [&](std::vector<std::uint8_t>& buf, std::size_t stride, std::uint32_t x,
                             std::uint32_t y, int val) {
            const std::size_t at = (std::size_t{y} * stride) + (std::size_t{x} * bpp);
            if (bpp == 2U) {
                const auto v = static_cast<std::uint16_t>(std::clamp(val, 0, max_val));
                buf[at] = static_cast<std::uint8_t>(v & 0xFFU);
                buf[at + 1] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
            } else {
                buf[at] = static_cast<std::uint8_t>(std::clamp(val, 0, 255));
            }
        };
        for (std::uint32_t y = 0; y < c.height; ++y) {
            for (std::uint32_t x = 0; x < c.width; ++x) {
                const int val = y_lo + static_cast<int>(((x * 37U + y * 53U) % 101U) *
                                                        static_cast<unsigned>(y_hi - y_lo) / 100U);
                put(y_buf, y_stride, x, y, val);
            }
        }
        if (!c.monochrome) {
            for (std::uint32_t y = 0; y < ch; ++y) {
                for (std::uint32_t x = 0; x < cw; ++x) {
                    const int u_val =
                        c_lo + static_cast<int>(((x * 29U + y * 71U) % 101U) *
                                                static_cast<unsigned>(c_hi - c_lo) / 100U);
                    const int v_val =
                        c_lo + static_cast<int>(((x * 61U + y * 19U) % 101U) *
                                                static_cast<unsigned>(c_hi - c_lo) / 100U);
                    put(u_buf, c_stride, x, y, u_val);
                    put(v_buf, c_stride, x, y, v_val);
                }
            }
        }
        YuvUpload upload;
        upload.width = c.width;
        upload.height = c.height;
        upload.bits = c.bits;
        upload.ss_x = c.ss_x;
        upload.ss_y = c.ss_y;
        upload.monochrome = c.monochrome;
        upload.full_range = c.full_range;
        upload.matrix = c.matrix;
        upload.chroma_filter = c.filter;
        upload.planes[0] = y_buf.data();
        upload.planes[1] = c.monochrome ? nullptr : u_buf.data();
        upload.planes[2] = c.monochrome ? nullptr : v_buf.data();
        upload.strides[0] = static_cast<std::ptrdiff_t>(y_stride);
        upload.strides[1] = static_cast<std::ptrdiff_t>(c_stride);
        return upload;
    };

    auto ref_device = slash::render::create_software_device();
    std::vector<std::unique_ptr<RenderDevice>> devices = drawing_devices();
    devices.push_back(slash::render::create_null_device());

    for (const auto& device : devices) {
        CAPTURE(slash::render::backend_name(device->backend()));
        auto target_rt = device->create_texture({.width = 4, .height = 4, .render_target = true});
        auto target_plain =
            device->create_texture({.width = 4, .height = 4, .render_target = false});
        auto target_r8 =
            device->create_texture({.width = 4, .height = 4, .format = TextureFormat::R8});
        REQUIRE(target_rt.ok());
        REQUIRE(target_plain.ok());
        REQUIRE(target_r8.ok());

        std::vector<std::uint8_t> y4(16, 128);
        std::vector<std::uint8_t> c4(4, 128);
        YuvUpload bad;
        bad.width = 4;
        bad.height = 4;
        bad.planes[0] = y4.data();
        bad.planes[1] = c4.data();
        bad.planes[2] = c4.data();
        bad.strides[0] = 4;
        bad.strides[1] = 2;

        CHECK_FALSE(device->convert_yuv_to_rgba(bad, static_cast<TextureId>(9999)).ok());
        CHECK_FALSE(device->convert_yuv_to_rgba(bad, target_plain.value()).ok());
        CHECK_FALSE(device->convert_yuv_to_rgba(bad, target_r8.value()).ok());

        YuvUpload wrong_dim = bad;
        wrong_dim.width = 2;
        CHECK_FALSE(device->convert_yuv_to_rgba(wrong_dim, target_rt.value()).ok());

        YuvUpload bad_bits = bad;
        bad_bits.bits = 9;
        CHECK_FALSE(device->convert_yuv_to_rgba(bad_bits, target_rt.value()).ok());

        YuvUpload null_y = bad;
        null_y.planes[0] = nullptr;
        CHECK_FALSE(device->convert_yuv_to_rgba(null_y, target_rt.value()).ok());

        YuvUpload null_u = bad;
        null_u.planes[1] = nullptr;
        CHECK_FALSE(device->convert_yuv_to_rgba(null_u, target_rt.value()).ok());

        YuvUpload short_y = bad;
        short_y.strides[0] = 3;
        CHECK_FALSE(device->convert_yuv_to_rgba(short_y, target_rt.value()).ok());

        YuvUpload short_c = bad;
        short_c.strides[1] = 1;
        CHECK_FALSE(device->convert_yuv_to_rgba(short_c, target_rt.value()).ok());

        auto target_5x5 = device->create_texture({.width = 5, .height = 5, .render_target = true});
        REQUIRE(target_5x5.ok());
        std::vector<std::uint8_t> y5(25, 128);
        std::vector<std::uint8_t> c5(9, 128);
        YuvUpload overflow_y;
        overflow_y.width = 5;
        overflow_y.height = 5;
        overflow_y.planes[0] = y5.data();
        overflow_y.planes[1] = c5.data();
        overflow_y.planes[2] = c5.data();
        overflow_y.strides[0] = std::numeric_limits<std::ptrdiff_t>::max();
        overflow_y.strides[1] = 3;
        CHECK_FALSE(device->convert_yuv_to_rgba(overflow_y, target_5x5.value()).ok());

        YuvUpload overflow_c = overflow_y;
        overflow_c.strides[0] = 5;
        overflow_c.strides[1] = std::numeric_limits<std::ptrdiff_t>::max();
        CHECK_FALSE(device->convert_yuv_to_rgba(overflow_c, target_5x5.value()).ok());
        device->destroy_texture(target_5x5.value());

        auto target_4x1 = device->create_texture({.width = 4, .height = 1, .render_target = true});
        REQUIRE(target_4x1.ok());
        std::vector<std::uint8_t> y_row{16, 100, 180, 235};
        YuvUpload one_row;
        one_row.width = 4;
        one_row.height = 1;
        one_row.monochrome = true;
        one_row.planes[0] = y_row.data();
        one_row.strides[0] = std::numeric_limits<std::ptrdiff_t>::max();
        CHECK_MESSAGE(device->convert_yuv_to_rgba(one_row, target_4x1.value()).ok(),
                      "single-row YUV frame with large stride should succeed");
        device->destroy_texture(target_4x1.value());

        REQUIRE(device
                    ->begin_frame({.target = target_rt.value(),
                                   .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                   .view = pixel_projection(4.0F, 4.0F)})
                    .value());
        CHECK_FALSE(device->convert_yuv_to_rgba(bad, target_rt.value()).ok());
        REQUIRE(device->end_frame().ok());

        device->destroy_texture(target_r8.value());
        device->destroy_texture(target_plain.value());
        device->destroy_texture(target_rt.value());

        for (const YuvCase& c : cases) {
            const std::string_view case_name(c.name);
            CAPTURE(case_name);
            std::vector<std::uint8_t> y_buf;
            std::vector<std::uint8_t> u_buf;
            std::vector<std::uint8_t> v_buf;
            const YuvUpload upload = make_planes(c, y_buf, u_buf, v_buf);
            auto target = device->create_texture(
                {.width = c.width, .height = c.height, .render_target = true});
            REQUIRE(target.ok());
            auto converted = device->convert_yuv_to_rgba(upload, target.value());
            REQUIRE_MESSAGE(converted.ok(), error_of(converted));
            if (device->backend() != slash::render::Backend::Null) {
                auto got = device->read_texture(target.value());
                REQUIRE(got.ok());
                if (c.filter == Filter::Nearest) {
                    auto ref_target = ref_device->create_texture(
                        {.width = c.width, .height = c.height, .render_target = true});
                    REQUIRE(ref_target.ok());
                    REQUIRE(ref_device->convert_yuv_to_rgba(upload, ref_target.value()).ok());
                    auto expected = ref_device->read_texture(ref_target.value());
                    REQUIRE(expected.ok());
                    int max_diff = 0;
                    std::size_t worst_i = 0;
                    for (std::size_t i = 0; i < expected.value().pixels.size(); ++i) {
                        const int diff =
                            std::abs(int{got.value().pixels[i]} - int{expected.value().pixels[i]});
                        if (diff > max_diff) {
                            max_diff = diff;
                            worst_i = i;
                        }
                    }
                    INFO("worst pixel=", (worst_i / 4U) % c.width, ",", (worst_i / 4U) / c.width,
                         " ch=", worst_i % 4U, " got=", int{got.value().pixels[worst_i]},
                         " exp=", int{expected.value().pixels[worst_i]});
                    CHECK(max_diff <= 1);
                    ref_device->destroy_texture(ref_target.value());
                } else {
                    for (std::size_t i = 3; i < got.value().pixels.size(); i += 4) {
                        CHECK(got.value().pixels[i] == 255);
                    }
                }
            }
            device->destroy_texture(target.value());
        }

        if (device->backend() != slash::render::Backend::Null &&
            device->backend() != slash::render::Backend::Software) {
            for (const std::uint32_t dim : {5U, 6U}) {
                CAPTURE(dim);
                const std::uint32_t cw = (dim + 1U) / 2U;
                const std::uint32_t ch = (dim + 1U) / 2U;
                std::vector<std::uint8_t> y_ramp(std::size_t{dim} * dim);
                std::vector<std::uint8_t> u_ramp(std::size_t{cw} * ch);
                std::vector<std::uint8_t> v_ramp(std::size_t{cw} * ch);
                for (std::uint32_t y = 0; y < dim; ++y) {
                    for (std::uint32_t x = 0; x < dim; ++x) {
                        y_ramp[(std::size_t{y} * dim) + x] =
                            static_cast<std::uint8_t>((x * 255U) / (dim - 1U));
                    }
                }
                for (std::uint32_t y = 0; y < ch; ++y) {
                    for (std::uint32_t x = 0; x < cw; ++x) {
                        u_ramp[(std::size_t{y} * cw) + x] =
                            cw > 1U ? static_cast<std::uint8_t>((x * 255U) / (cw - 1U)) : 128;
                        v_ramp[(std::size_t{y} * cw) + x] =
                            ch > 1U ? static_cast<std::uint8_t>((y * 255U) / (ch - 1U)) : 128;
                    }
                }
                YuvUpload ramp;
                ramp.width = dim;
                ramp.height = dim;
                ramp.bits = 8;
                ramp.ss_x = true;
                ramp.ss_y = true;
                ramp.full_range = true;
                ramp.matrix = YuvMatrix::Identity;
                ramp.chroma_filter = Filter::Linear;
                ramp.planes[0] = y_ramp.data();
                ramp.planes[1] = u_ramp.data();
                ramp.planes[2] = v_ramp.data();
                ramp.strides[0] = static_cast<std::ptrdiff_t>(dim);
                ramp.strides[1] = static_cast<std::ptrdiff_t>(cw);
                auto target =
                    device->create_texture({.width = dim, .height = dim, .render_target = true});
                REQUIRE(target.ok());
                REQUIRE(device->convert_yuv_to_rgba(ramp, target.value()).ok());
                auto got = device->read_texture(target.value());
                REQUIRE(got.ok());
                const auto sample_linear = [](const std::vector<std::uint8_t>& plane,
                                              std::uint32_t w, std::uint32_t h, float px,
                                              float py) {
                    const float u = std::clamp(px - 0.5F, 0.0F, static_cast<float>(w - 1U));
                    const float v = std::clamp(py - 0.5F, 0.0F, static_cast<float>(h - 1U));
                    const auto x0 = static_cast<std::uint32_t>(std::floor(u));
                    const auto y0 = static_cast<std::uint32_t>(std::floor(v));
                    const std::uint32_t x1 = std::min(x0 + 1U, w - 1U);
                    const std::uint32_t y1 = std::min(y0 + 1U, h - 1U);
                    const float fx = u - static_cast<float>(x0);
                    const float fy = v - static_cast<float>(y0);
                    const float p00 = plane[(std::size_t{y0} * w) + x0];
                    const float p10 = plane[(std::size_t{y0} * w) + x1];
                    const float p01 = plane[(std::size_t{y1} * w) + x0];
                    const float p11 = plane[(std::size_t{y1} * w) + x1];
                    const float top = p00 + ((p10 - p00) * fx);
                    const float bot = p01 + ((p11 - p01) * fx);
                    return top + ((bot - top) * fy);
                };
                int max_diff = 0;
                for (std::uint32_t y = 0; y < dim; ++y) {
                    for (std::uint32_t x = 0; x < dim; ++x) {
                        const float px = (static_cast<float>(x) + 0.5F) * 0.5F;
                        const float py = (static_cast<float>(y) + 0.5F) * 0.5F;
                        const int exp_r =
                            static_cast<int>(std::lround(sample_linear(v_ramp, cw, ch, px, py)));
                        const int exp_g = y_ramp[(std::size_t{y} * dim) + x];
                        const int exp_b =
                            static_cast<int>(std::lround(sample_linear(u_ramp, cw, ch, px, py)));
                        const std::size_t at = ((std::size_t{y} * dim) + x) * 4U;
                        max_diff =
                            std::max(max_diff, std::abs(int{got.value().pixels[at]} - exp_r));
                        max_diff =
                            std::max(max_diff, std::abs(int{got.value().pixels[at + 1]} - exp_g));
                        max_diff =
                            std::max(max_diff, std::abs(int{got.value().pixels[at + 2]} - exp_b));
                        CHECK(got.value().pixels[at + 3] == 255);
                    }
                }
                CHECK(max_diff <= 1);
                device->destroy_texture(target.value());
            }
        }
    }
}

TEST_CASE("RenderDevice default YUV conversion returns an error safely") {
    struct StubDevice final : RenderDevice {
        [[nodiscard]] slash::render::Backend backend() const override {
            return slash::render::Backend::Null;
        }
        [[nodiscard]] bool supports(TextureFormat /*format*/) const override { return false; }
        [[nodiscard]] slash::Result<TextureId>
        create_texture(const TextureDesc& /*desc*/,
                       std::span<const std::uint8_t> /*texels*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<void>
        update_texture(TextureId /*texture*/, std::span<const std::uint8_t> /*texels*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<void>
        update_texture_region(TextureId /*texture*/, std::uint32_t /*x*/, std::uint32_t /*y*/,
                              std::uint32_t /*width*/, std::uint32_t /*height*/,
                              std::span<const std::uint8_t> /*texels*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        void destroy_texture(TextureId /*texture*/) override {}
        [[nodiscard]] slash::Result<slash::render::ShaderId>
        create_shader(const slash::render::CompiledShader& /*shader*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        void destroy_shader(slash::render::ShaderId /*shader*/) override {}
        [[nodiscard]] slash::Result<slash::render::ParticlesId>
        create_particles(std::uint32_t /*amount*/, std::uint32_t /*trail*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        void destroy_particles(slash::render::ParticlesId /*particles*/) override {}
        [[nodiscard]] slash::Result<void>
        process_particle_chain(std::span<const slash::render::ParticleRun> /*chain*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<void>
        draw_particles(slash::render::ParticlesId /*particles*/, TextureId /*texture*/,
                       const slash::render::ParticleDraw& /*look*/,
                       const Material& /*material*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<std::vector<slash::render::Particle>>
        read_particles(slash::render::ParticlesId /*particles*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<slash::render::MeshId>
        create_mesh(std::span<const slash::render::Vertex3D> /*vertices*/,
                    std::span<const std::uint32_t> /*indices*/,
                    std::span<const std::span<const std::uint32_t>> /*lods*/,
                    std::span<const float> /*lod_distances*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<void>
        update_mesh(slash::render::MeshId /*mesh*/,
                    std::span<const slash::render::Vertex3D> /*vertices*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_indices(slash::render::MeshId /*mesh*/,
                            std::span<const std::uint32_t> /*indices*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        void destroy_mesh(slash::render::MeshId /*mesh*/) override {}
        [[nodiscard]] slash::Result<bool> begin_frame(const Frame& /*frame*/) override {
            return false;
        }
        [[nodiscard]] slash::Result<void> draw(TextureId /*texture*/,
                                               std::span<const Vertex2D> /*vertices*/,
                                               const Material& /*material*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<void>
        draw_mesh(slash::render::MeshId /*mesh*/, const Mat4& /*transform*/,
                  const slash::render::Material3D& /*material*/, std::uint32_t /*layers*/,
                  slash::render::ShadowCasting /*shadows*/, const std::optional<Mat4>& /*previous*/,
                  std::uint32_t /*lod*/, float /*lod_bias*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<void> end_frame() override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        [[nodiscard]] slash::Result<Image> read_texture(TextureId /*texture*/) override {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "stub");
        }
        VsyncMode set_vsync(VsyncMode mode) override { return mode; }
        [[nodiscard]] VsyncMode vsync() const override { return VsyncMode::Disabled; }
        [[nodiscard]] slash::render::Stats stats() const override { return {}; }
    };
    StubDevice stub;
    slash::render::YuvUpload malformed;
    malformed.width = 4;
    malformed.height = 4;
    malformed.bits = 99;
    malformed.planes[0] = nullptr;
    malformed.strides[0] = -10;
    CHECK_FALSE(stub.convert_yuv_to_rgba(malformed, TextureId::None).ok());
    CHECK_FALSE(stub.convert_yuv_to_sampled(malformed, TextureId::None).ok());
}

#ifndef __EMSCRIPTEN__
TEST_CASE("OpenGL convert_yuv_to_rgba ignores dirty unpack state and restores GL bindings") {
    auto device = gl_device();
    if (!device || device->backend() != slash::render::Backend::OpenGl) {
        return;
    }
    using GLenum = unsigned int;
    using GLuint = unsigned int;
    using GLint = int;
    using GLsizei = int;
    auto load = [](const char* name) { return SDL_GL_GetProcAddress(name); };
    const auto gl_gen_fbo = reinterpret_cast<void (*)(GLsizei, GLuint*)>(load("glGenFramebuffers"));
    const auto gl_del_fbo =
        reinterpret_cast<void (*)(GLsizei, const GLuint*)>(load("glDeleteFramebuffers"));
    const auto gl_bind_fbo = reinterpret_cast<void (*)(GLenum, GLuint)>(load("glBindFramebuffer"));
    const auto gl_gen_tex = reinterpret_cast<void (*)(GLsizei, GLuint*)>(load("glGenTextures"));
    const auto gl_del_tex =
        reinterpret_cast<void (*)(GLsizei, const GLuint*)>(load("glDeleteTextures"));
    const auto gl_bind_tex = reinterpret_cast<void (*)(GLenum, GLuint)>(load("glBindTexture"));
    const auto gl_gen_smp = reinterpret_cast<void (*)(GLsizei, GLuint*)>(load("glGenSamplers"));
    const auto gl_del_smp =
        reinterpret_cast<void (*)(GLsizei, const GLuint*)>(load("glDeleteSamplers"));
    const auto gl_bind_smp = reinterpret_cast<void (*)(GLuint, GLuint)>(load("glBindSampler"));
    const auto gl_active = reinterpret_cast<void (*)(GLenum)>(load("glActiveTexture"));
    const auto gl_pixel_storei = reinterpret_cast<void (*)(GLenum, GLint)>(load("glPixelStorei"));
    const auto gl_get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(load("glGetIntegerv"));
    REQUIRE(gl_gen_fbo != nullptr);
    REQUIRE(gl_bind_fbo != nullptr);
    REQUIRE(gl_gen_tex != nullptr);
    REQUIRE(gl_bind_tex != nullptr);
    REQUIRE(gl_gen_smp != nullptr);
    REQUIRE(gl_bind_smp != nullptr);
    REQUIRE(gl_active != nullptr);
    REQUIRE(gl_pixel_storei != nullptr);
    REQUIRE(gl_get_int != nullptr);

    constexpr GLenum kReadFbo = 0x8CA8;
    constexpr GLenum kDrawFbo = 0x8CA9;
    constexpr GLenum kReadFboBinding = 0x8CAA;
    constexpr GLenum kDrawFboBinding = 0x8CA6;
    constexpr GLenum kTexture2D = 0x0DE1;
    constexpr GLenum kTextureBinding2D = 0x8069;
    constexpr GLenum kSamplerBinding = 0x8919;
    constexpr GLenum kTexture0 = 0x84C0;
    constexpr GLenum kActiveTexture = 0x84E0;
    constexpr GLenum kUnpackRowLength = 0x0CF2;
    constexpr GLenum kUnpackSkipRows = 0x0CF3;
    constexpr GLenum kUnpackSkipPixels = 0x0CF4;
    constexpr GLenum kUnpackAlignment = 0x0CF5;

    auto target = device->create_texture({.width = 3, .height = 3, .render_target = true});
    REQUIRE(target.ok());

    GLuint read_fbo = 0;
    GLuint draw_fbo = 0;
    GLuint tex = 0;
    GLuint smp = 0;
    gl_gen_fbo(1, &read_fbo);
    gl_gen_fbo(1, &draw_fbo);
    gl_gen_tex(1, &tex);
    gl_gen_smp(1, &smp);

    gl_bind_fbo(kReadFbo, read_fbo);
    gl_bind_fbo(kDrawFbo, draw_fbo);
    gl_active(kTexture0 + 3U);
    gl_bind_tex(kTexture2D, tex);
    gl_bind_smp(3U, smp);
    gl_pixel_storei(kUnpackRowLength, 4);
    gl_pixel_storei(kUnpackSkipRows, 1);
    gl_pixel_storei(kUnpackSkipPixels, 1);
    gl_pixel_storei(kUnpackAlignment, 8);

    const std::array<std::uint8_t, 9> plane{10, 20, 30, 40, 50, 60, 70, 80, 90};
    slash::render::YuvUpload upload;
    upload.width = 3;
    upload.height = 3;
    upload.bits = 8;
    upload.monochrome = true;
    upload.full_range = true;
    upload.matrix = slash::render::YuvMatrix::Bt709;
    upload.chroma_filter = Filter::Nearest;
    upload.planes[0] = plane.data();
    upload.strides[0] = 3;
    REQUIRE(device->convert_yuv_to_rgba(upload, target.value()).ok());

    auto sampled_target = device->create_texture(
        {.width = 3, .height = 3, .filter = Filter::Linear, .mip_levels = 2, .srgb = true});
    REQUIRE(sampled_target.ok());
    REQUIRE(device->convert_yuv_to_sampled(upload, sampled_target.value()).ok());
    device->destroy_texture(sampled_target.value());

    GLint got_read_fbo = -1;
    GLint got_draw_fbo = -1;
    GLint got_active = -1;
    GLint got_tex = -1;
    GLint got_smp = -1;
    GLint got_row_len = -1;
    GLint got_skip_rows = -1;
    GLint got_skip_pixels = -1;
    GLint got_align = -1;
    gl_get_int(kReadFboBinding, &got_read_fbo);
    gl_get_int(kDrawFboBinding, &got_draw_fbo);
    gl_get_int(kActiveTexture, &got_active);
    gl_get_int(kTextureBinding2D, &got_tex);
    gl_get_int(kSamplerBinding, &got_smp);
    gl_get_int(kUnpackRowLength, &got_row_len);
    gl_get_int(kUnpackSkipRows, &got_skip_rows);
    gl_get_int(kUnpackSkipPixels, &got_skip_pixels);
    gl_get_int(kUnpackAlignment, &got_align);

    CHECK(static_cast<GLuint>(got_read_fbo) == read_fbo);
    CHECK(static_cast<GLuint>(got_draw_fbo) == draw_fbo);
    CHECK(static_cast<GLenum>(got_active) == kTexture0 + 3U);
    CHECK(static_cast<GLuint>(got_tex) == tex);
    CHECK(static_cast<GLuint>(got_smp) == smp);
    CHECK(got_row_len == 4);
    CHECK(got_skip_rows == 1);
    CHECK(got_skip_pixels == 1);
    CHECK(got_align == 8);

    gl_pixel_storei(kUnpackRowLength, 0);
    gl_pixel_storei(kUnpackSkipRows, 0);
    gl_pixel_storei(kUnpackSkipPixels, 0);
    gl_pixel_storei(kUnpackAlignment, 4);
    gl_bind_fbo(kReadFbo, 0);
    gl_bind_fbo(kDrawFbo, 0);
    gl_bind_tex(kTexture2D, 0);
    gl_bind_smp(3U, 0);
    gl_active(kTexture0);
    gl_del_smp(1, &smp);
    gl_del_tex(1, &tex);
    gl_del_fbo(1, &read_fbo);
    gl_del_fbo(1, &draw_fbo);

    auto read = device->read_texture(target.value());
    REQUIRE(read.ok());
    for (std::size_t i = 0; i < plane.size(); ++i) {
        CHECK(std::abs(int{read.value().pixels[i * 4U]} - int{plane.at(i)}) <= 1);
    }
    device->destroy_texture(target.value());
}
#endif

TEST_CASE("convert_yuv_to_sampled matches generate_mip_chain across modes, bits, and odd dims") {
    const auto draw_minified = [](slash::render::RenderDevice& device, TextureId tex,
                                  std::uint32_t out_w,
                                  std::uint32_t out_h) -> slash::Result<Image> {
        auto rt = device.create_texture(
            {.width = out_w, .height = out_h, .filter = Filter::Nearest, .render_target = true});
        if (!rt.ok()) {
            return rt.error();
        }
        const float w = static_cast<float>(out_w);
        const float h = static_cast<float>(out_h);
        Frame frame{.target = rt.value(),
                    .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                    .view = pixel_projection(w, h)};
        const auto began = device.begin_frame(frame);
        if (!began.ok()) {
            device.destroy_texture(rt.value());
            return began.error();
        }
        const std::vector<Vertex2D> quad = rect(0.0F, 0.0F, w, h, {255, 255, 255, 255});
        auto drawn = device.draw(tex, quad);
        auto ended = device.end_frame();
        if (!drawn.ok()) {
            device.destroy_texture(rt.value());
            return drawn.error();
        }
        if (!ended.ok()) {
            device.destroy_texture(rt.value());
            return ended.error();
        }
        auto img = device.read_texture(rt.value());
        device.destroy_texture(rt.value());
        return img;
    };

    const auto max_channel_diff = [](const Image& a, const Image& b) {
        int worst = 0;
        for (std::size_t i = 0; i < a.pixels.size(); ++i) {
            if ((i % 4U) == 3U) {
                continue;
            }
            worst = std::max(worst, std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
        }
        return worst;
    };

    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));

        for (const int bits : {8, 10}) {
            CAPTURE(bits);
            const std::uint32_t w = 8;
            const std::uint32_t h = 8;
            std::vector<std::uint8_t> y8(std::size_t{w} * h);
            std::vector<std::uint16_t> y10(std::size_t{w} * h);
            Image base;
            base.width = w;
            base.height = h;
            base.pixels.resize(std::size_t{w} * h * 4U);
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const bool hi = ((x + y) & 1U) == 0U;
                    const std::uint8_t c = hi ? 255 : 0;
                    const std::size_t idx = (std::size_t{y} * w) + x;
                    y8[idx] = c;
                    y10[idx] = static_cast<std::uint16_t>(hi ? 1023 : 0);
                    base.pixels[(idx * 4U) + 0U] = c;
                    base.pixels[(idx * 4U) + 1U] = c;
                    base.pixels[(idx * 4U) + 2U] = c;
                    base.pixels[(idx * 4U) + 3U] = 255;
                }
            }
            slash::render::YuvUpload yuv;
            yuv.width = w;
            yuv.height = h;
            yuv.bits = bits;
            yuv.monochrome = true;
            yuv.full_range = true;
            yuv.matrix = slash::render::YuvMatrix::Bt709;
            yuv.chroma_filter = Filter::Nearest;
            if (bits == 8) {
                yuv.planes[0] = y8.data();
                yuv.strides[0] = static_cast<std::ptrdiff_t>(w);
            } else {
                yuv.planes[0] = y10.data();
                yuv.strides[0] = static_cast<std::ptrdiff_t>(w * 2U);
            }
            for (const bool srgb : {false, true}) {
                CAPTURE(srgb);
                const auto mode =
                    srgb ? slash::render::MipMode::Srgb : slash::render::MipMode::Linear;
                const auto levels = slash::render::full_mip_count(w, h);
                auto ref_chain = slash::render::generate_mip_chain(
                    base, {.mode = mode, .premultiply_alpha = false, .max_levels = levels});
                REQUIRE(ref_chain.ok());
                const slash::render::TextureDesc desc{.width = w,
                                                      .height = h,
                                                      .filter = Filter::Linear,
                                                      .mip_levels = levels,
                                                      .srgb = srgb};
                auto ref_tex = device->create_texture(desc, ref_chain.value());
                REQUIRE(ref_tex.ok());
                auto got_tex = device->create_texture(desc);
                REQUIRE(got_tex.ok());
                auto conv = device->convert_yuv_to_sampled(yuv, got_tex.value(), mode);
                REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));
                auto ref_img = draw_minified(*device, ref_tex.value(), 2, 2);
                auto got_img = draw_minified(*device, got_tex.value(), 2, 2);
                REQUIRE(ref_img.ok());
                REQUIRE(got_img.ok());
                const int diff = max_channel_diff(ref_img.value(), got_img.value());
                INFO("checker8 ref_r=", int{ref_img.value().pixels[0]},
                     " got_r=", int{got_img.value().pixels[0]}, " max_diff=", diff);
                CHECK(diff <= 2);
                device->destroy_texture(ref_tex.value());
                device->destroy_texture(got_tex.value());
            }
        }

        {
            const std::uint32_t w = 7;
            const std::uint32_t h = 7;
            std::vector<std::uint8_t> y8(std::size_t{w} * h);
            Image base;
            base.width = w;
            base.height = h;
            base.pixels.resize(std::size_t{w} * h * 4U);
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::uint8_t c = (x & 1U) == 0U ? 255 : 0;
                    const std::size_t idx = (std::size_t{y} * w) + x;
                    y8[idx] = c;
                    base.pixels[(idx * 4U) + 0U] = c;
                    base.pixels[(idx * 4U) + 1U] = c;
                    base.pixels[(idx * 4U) + 2U] = c;
                    base.pixels[(idx * 4U) + 3U] = 255;
                }
            }
            slash::render::YuvUpload yuv;
            yuv.width = w;
            yuv.height = h;
            yuv.bits = 8;
            yuv.monochrome = true;
            yuv.full_range = true;
            yuv.matrix = slash::render::YuvMatrix::Bt709;
            yuv.chroma_filter = Filter::Nearest;
            yuv.planes[0] = y8.data();
            yuv.strides[0] = static_cast<std::ptrdiff_t>(w);
            for (const bool srgb : {false, true}) {
                CAPTURE(srgb);
                const auto mode =
                    srgb ? slash::render::MipMode::Srgb : slash::render::MipMode::Linear;
                const auto levels = slash::render::full_mip_count(w, h);
                auto ref_chain = slash::render::generate_mip_chain(
                    base, {.mode = mode, .premultiply_alpha = false, .max_levels = levels});
                REQUIRE(ref_chain.ok());
                const slash::render::TextureDesc desc{.width = w,
                                                      .height = h,
                                                      .filter = Filter::Linear,
                                                      .mip_levels = levels,
                                                      .srgb = srgb};
                auto ref_tex = device->create_texture(desc, ref_chain.value());
                REQUIRE(ref_tex.ok());
                auto got_tex = device->create_texture(desc);
                REQUIRE(got_tex.ok());
                auto conv = device->convert_yuv_to_sampled(yuv, got_tex.value(), mode);
                REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));
                auto ref_img = draw_minified(*device, ref_tex.value(), 2, 2);
                auto got_img = draw_minified(*device, got_tex.value(), 2, 2);
                REQUIRE(ref_img.ok());
                REQUIRE(got_img.ok());
                const int diff = max_channel_diff(ref_img.value(), got_img.value());
                INFO("odd7 ref_r=", int{ref_img.value().pixels[0]},
                     " got_r=", int{got_img.value().pixels[0]}, " max_diff=", diff);
                CHECK(diff <= 2);
                device->destroy_texture(ref_tex.value());
                device->destroy_texture(got_tex.value());
            }
        }

        {
            const std::uint32_t w = 8;
            const std::uint32_t h = 8;
            std::vector<std::uint8_t> y_plane(std::size_t{w} * h);
            std::vector<std::uint8_t> u_plane(std::size_t{w} * h);
            std::vector<std::uint8_t> v_plane(std::size_t{w} * h);
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::size_t idx = (std::size_t{y} * w) + x;
                    const bool hi = (x & 1U) == 0U;
                    v_plane[idx] = hi ? 235 : 20;
                    y_plane[idx] = 128;
                    u_plane[idx] = 160;
                }
            }
            slash::render::YuvUpload yuv;
            yuv.width = w;
            yuv.height = h;
            yuv.bits = 8;
            yuv.ss_x = false;
            yuv.ss_y = false;
            yuv.monochrome = false;
            yuv.full_range = true;
            yuv.matrix = slash::render::YuvMatrix::Identity;
            yuv.chroma_filter = Filter::Nearest;
            yuv.planes[0] = y_plane.data();
            yuv.planes[1] = u_plane.data();
            yuv.planes[2] = v_plane.data();
            yuv.strides[0] = static_cast<std::ptrdiff_t>(w);
            yuv.strides[1] = static_cast<std::ptrdiff_t>(w);

            Image base;
            slash::render::detail::yuv_to_rgba_cpu(yuv, base);
            const auto levels = slash::render::full_mip_count(w, h);
            auto ref_chain =
                slash::render::generate_mip_chain(base, {.mode = slash::render::MipMode::Normal,
                                                         .premultiply_alpha = false,
                                                         .max_levels = levels});
            REQUIRE(ref_chain.ok());
            const slash::render::TextureDesc desc{.width = w,
                                                  .height = h,
                                                  .filter = Filter::Linear,
                                                  .mip_levels = levels,
                                                  .srgb = false};
            auto ref_tex = device->create_texture(desc, ref_chain.value());
            REQUIRE(ref_tex.ok());
            auto got_tex = device->create_texture(desc);
            REQUIRE(got_tex.ok());
            auto conv = device->convert_yuv_to_sampled(yuv, got_tex.value(),
                                                       slash::render::MipMode::Normal);
            REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));
            auto ref_img = draw_minified(*device, ref_tex.value(), 2, 2);
            auto got_img = draw_minified(*device, got_tex.value(), 2, 2);
            REQUIRE(ref_img.ok());
            REQUIRE(got_img.ok());
            const int diff = max_channel_diff(ref_img.value(), got_img.value());
            INFO("normal8 ref=(", int{ref_img.value().pixels[0]}, ",",
                 int{ref_img.value().pixels[1]}, ",", int{ref_img.value().pixels[2]}, ") got=(",
                 int{got_img.value().pixels[0]}, ",", int{got_img.value().pixels[1]}, ",",
                 int{got_img.value().pixels[2]}, ") max_diff=", diff);
            CHECK(diff <= 3);
            device->destroy_texture(ref_tex.value());
            device->destroy_texture(got_tex.value());
        }

        for (const int bits : {8, 10}) {
            CAPTURE(bits);
            const std::uint32_t w = 8;
            const std::uint32_t h = 8;
            std::vector<std::uint8_t> y8(std::size_t{w} * h);
            std::vector<std::uint8_t> u8(std::size_t{w} * h);
            std::vector<std::uint8_t> v8(std::size_t{w} * h);
            std::vector<std::uint16_t> y10(std::size_t{w} * h);
            std::vector<std::uint16_t> u10(std::size_t{w} * h);
            std::vector<std::uint16_t> v10(std::size_t{w} * h);
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::size_t idx = (std::size_t{y} * w) + x;
                    const bool high_v = ((x / 2U) & 1U) == 0U;
                    const bool odd_y = (y & 1U) != 0U;
                    v8[idx] = high_v ? 255 : 0;
                    y8[idx] = odd_y ? 128 : 127;
                    u8[idx] = 128;
                    v10[idx] = static_cast<std::uint16_t>(high_v ? 1023 : 0);
                    y10[idx] = static_cast<std::uint16_t>(odd_y ? 513 : 510);
                    u10[idx] = 514;
                }
            }
            slash::render::YuvUpload yuv;
            yuv.width = w;
            yuv.height = h;
            yuv.bits = bits;
            yuv.ss_x = false;
            yuv.ss_y = false;
            yuv.monochrome = false;
            yuv.full_range = true;
            yuv.matrix = slash::render::YuvMatrix::Identity;
            yuv.chroma_filter = Filter::Nearest;
            if (bits == 8) {
                yuv.planes[0] = y8.data();
                yuv.planes[1] = u8.data();
                yuv.planes[2] = v8.data();
                yuv.strides[0] = static_cast<std::ptrdiff_t>(w);
                yuv.strides[1] = static_cast<std::ptrdiff_t>(w);
            } else {
                yuv.planes[0] = y10.data();
                yuv.planes[1] = u10.data();
                yuv.planes[2] = v10.data();
                yuv.strides[0] = static_cast<std::ptrdiff_t>(w * 2U);
                yuv.strides[1] = static_cast<std::ptrdiff_t>(w * 2U);
            }

            Image base;
            slash::render::detail::yuv_to_rgba_cpu(yuv, base);
            const auto levels = slash::render::full_mip_count(w, h);
            auto ref_chain =
                slash::render::generate_mip_chain(base, {.mode = slash::render::MipMode::Normal,
                                                         .premultiply_alpha = false,
                                                         .max_levels = levels});
            REQUIRE(ref_chain.ok());
            const slash::render::TextureDesc desc{.width = w,
                                                  .height = h,
                                                  .filter = Filter::Linear,
                                                  .mip_levels = levels,
                                                  .srgb = false};
            auto ref_tex = device->create_texture(desc, ref_chain.value());
            REQUIRE(ref_tex.ok());
            auto got_tex = device->create_texture(desc);
            REQUIRE(got_tex.ok());
            auto conv = device->convert_yuv_to_sampled(yuv, got_tex.value(),
                                                       slash::render::MipMode::Normal);
            REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));

            for (const std::uint32_t dim : {4U, 2U}) {
                CAPTURE(dim);
                auto ref_img = draw_minified(*device, ref_tex.value(), dim, dim);
                auto got_img = draw_minified(*device, got_tex.value(), dim, dim);
                REQUIRE(ref_img.ok());
                REQUIRE(got_img.ok());
                const int diff = max_channel_diff(ref_img.value(), got_img.value());
                INFO("normal_cancel ref=(", int{ref_img.value().pixels[0]}, ",",
                     int{ref_img.value().pixels[1]}, ",", int{ref_img.value().pixels[2]}, ") got=(",
                     int{got_img.value().pixels[0]}, ",", int{got_img.value().pixels[1]}, ",",
                     int{got_img.value().pixels[2]}, ") max_diff=", diff);
                CHECK(diff <= 1);
            }
            device->destroy_texture(ref_tex.value());
            device->destroy_texture(got_tex.value());
        }

        {
            const std::uint32_t w = 8;
            const std::uint32_t h = 8;
            std::vector<std::uint8_t> y8(std::size_t{w} * h);
            Image base;
            base.width = w;
            base.height = h;
            base.pixels.resize(std::size_t{w} * h * 4U);
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::uint8_t c = ((x + y) & 1U) == 0U ? 255 : 0;
                    const std::size_t idx = (std::size_t{y} * w) + x;
                    y8[idx] = c;
                    base.pixels[(idx * 4U) + 0U] = c;
                    base.pixels[(idx * 4U) + 1U] = c;
                    base.pixels[(idx * 4U) + 2U] = c;
                    base.pixels[(idx * 4U) + 3U] = 255;
                }
            }
            slash::render::YuvUpload yuv;
            yuv.width = w;
            yuv.height = h;
            yuv.bits = 8;
            yuv.monochrome = true;
            yuv.full_range = true;
            yuv.matrix = slash::render::YuvMatrix::Bt709;
            yuv.chroma_filter = Filter::Nearest;
            yuv.planes[0] = y8.data();
            yuv.strides[0] = static_cast<std::ptrdiff_t>(w);

            const auto levels = slash::render::full_mip_count(w, h);
            const auto run_seq = [&](const slash::render::TextureDesc& desc,
                                     slash::render::MipMode mode) {
                auto tex = device->create_texture(desc);
                REQUIRE(tex.ok());
                auto conv = device->convert_yuv_to_sampled(yuv, tex.value(), mode);
                REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));
                return tex.value();
            };

            const TextureId t1 = run_seq({.width = w,
                                          .height = h,
                                          .filter = Filter::Linear,
                                          .mip_levels = levels,
                                          .srgb = false},
                                         slash::render::MipMode::Linear);
            const TextureId t2 = run_seq(
                {.width = w, .height = h, .filter = Filter::Linear, .mip_levels = 2U, .srgb = true},
                slash::render::MipMode::Srgb);
            const slash::render::TextureDesc srgb4_desc{.width = w,
                                                        .height = h,
                                                        .filter = Filter::Linear,
                                                        .mip_levels = levels,
                                                        .srgb = true};
            const TextureId t3 = run_seq(srgb4_desc, slash::render::MipMode::Srgb);
            auto ref_chain =
                slash::render::generate_mip_chain(base, {.mode = slash::render::MipMode::Srgb,
                                                         .premultiply_alpha = false,
                                                         .max_levels = levels});
            REQUIRE(ref_chain.ok());
            auto ref_tex = device->create_texture(srgb4_desc, ref_chain.value());
            REQUIRE(ref_tex.ok());
            auto ref_img = draw_minified(*device, ref_tex.value(), 2U, 2U);
            auto got_img = draw_minified(*device, t3, 2U, 2U);
            REQUIRE(ref_img.ok());
            REQUIRE(got_img.ok());
            const int diff = max_channel_diff(ref_img.value(), got_img.value());
            INFO("scratch_seq_a ref_r=", int{ref_img.value().pixels[0]},
                 " got_r=", int{got_img.value().pixels[0]}, " max_diff=", diff);
            CHECK(diff <= 1);
            device->destroy_texture(ref_tex.value());
            device->destroy_texture(t1);
            device->destroy_texture(t2);
            device->destroy_texture(t3);

            const std::uint32_t big = 64;
            std::vector<std::uint8_t> gray(std::size_t{big} * big, 190);
            Image gray_base;
            gray_base.width = big;
            gray_base.height = big;
            gray_base.pixels.resize(std::size_t{big} * big * 4U);
            for (std::size_t i = 0; i < std::size_t{big} * big; ++i) {
                gray_base.pixels[(i * 4U) + 0U] = 190;
                gray_base.pixels[(i * 4U) + 1U] = 190;
                gray_base.pixels[(i * 4U) + 2U] = 190;
                gray_base.pixels[(i * 4U) + 3U] = 255;
            }
            slash::render::YuvUpload big_yuv = yuv;
            big_yuv.width = big;
            big_yuv.height = big;
            big_yuv.planes[0] = gray.data();
            big_yuv.strides[0] = static_cast<std::ptrdiff_t>(big);
            const TextureId b1 = run_seq({.width = w,
                                          .height = h,
                                          .filter = Filter::Linear,
                                          .mip_levels = levels,
                                          .srgb = false},
                                         slash::render::MipMode::Linear);
            auto b2 = device->create_texture({.width = big,
                                              .height = big,
                                              .filter = Filter::Linear,
                                              .mip_levels = 2U,
                                              .srgb = false});
            REQUIRE(b2.ok());
            auto c2 =
                device->convert_yuv_to_sampled(big_yuv, b2.value(), slash::render::MipMode::Linear);
            REQUIRE_MESSAGE(c2.ok(), (c2.ok() ? "" : c2.error().message));
            const auto big_levels = slash::render::full_mip_count(big, big);
            const slash::render::TextureDesc big_desc{.width = big,
                                                      .height = big,
                                                      .filter = Filter::Linear,
                                                      .mip_levels = big_levels,
                                                      .srgb = false};
            auto b3 = device->create_texture(big_desc);
            REQUIRE(b3.ok());
            auto c3 =
                device->convert_yuv_to_sampled(big_yuv, b3.value(), slash::render::MipMode::Linear);
            REQUIRE_MESSAGE(c3.ok(), (c3.ok() ? "" : c3.error().message));
            auto big_ref = slash::render::generate_mip_chain(
                gray_base, {.mode = slash::render::MipMode::Linear,
                            .premultiply_alpha = false,
                            .max_levels = big_levels});
            REQUIRE(big_ref.ok());
            auto big_ref_tex = device->create_texture(big_desc, big_ref.value());
            REQUIRE(big_ref_tex.ok());
            auto big_ref_img = draw_minified(*device, big_ref_tex.value(), 4U, 4U);
            auto big_got_img = draw_minified(*device, b3.value(), 4U, 4U);
            REQUIRE(big_ref_img.ok());
            REQUIRE(big_got_img.ok());
            const int big_diff = max_channel_diff(big_ref_img.value(), big_got_img.value());
            INFO("scratch_seq_b ref_r=", int{big_ref_img.value().pixels[0]},
                 " got_r=", int{big_got_img.value().pixels[0]}, " max_diff=", big_diff);
            CHECK(big_diff <= 1);
            device->destroy_texture(big_ref_tex.value());
            device->destroy_texture(b1);
            device->destroy_texture(b2.value());
            device->destroy_texture(b3.value());
        }

        {
            const std::uint32_t w = 8;
            const std::uint32_t h = 8;
            std::vector<std::uint8_t> y8(std::size_t{w} * h);
            Image base;
            base.width = w;
            base.height = h;
            base.pixels.resize(std::size_t{w} * h * 4U);
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::uint8_t c = ((x + y) & 1U) == 0U ? 255 : 0;
                    const std::size_t idx = (std::size_t{y} * w) + x;
                    y8[idx] = c;
                    base.pixels[(idx * 4U) + 0U] = c;
                    base.pixels[(idx * 4U) + 1U] = c;
                    base.pixels[(idx * 4U) + 2U] = c;
                    base.pixels[(idx * 4U) + 3U] = 255;
                }
            }
            slash::render::YuvUpload yuv;
            yuv.width = w;
            yuv.height = h;
            yuv.bits = 8;
            yuv.monochrome = true;
            yuv.full_range = true;
            yuv.matrix = slash::render::YuvMatrix::Bt709;
            yuv.chroma_filter = Filter::Nearest;
            yuv.planes[0] = y8.data();
            yuv.strides[0] = static_cast<std::ptrdiff_t>(w);
            const auto levels = slash::render::full_mip_count(w, h);
            for (const bool srgb : {false, true}) {
                for (const auto mode :
                     {slash::render::MipMode::Linear, slash::render::MipMode::Srgb}) {
                    CAPTURE(srgb);
                    CAPTURE(mode);
                    auto ref_chain = slash::render::generate_mip_chain(
                        base, {.mode = mode, .premultiply_alpha = false, .max_levels = levels});
                    REQUIRE(ref_chain.ok());
                    const slash::render::TextureDesc desc{.width = w,
                                                          .height = h,
                                                          .filter = Filter::Linear,
                                                          .mip_levels = levels,
                                                          .srgb = srgb};
                    auto ref_tex = device->create_texture(desc, ref_chain.value());
                    REQUIRE(ref_tex.ok());
                    auto got_tex = device->create_texture(desc);
                    REQUIRE(got_tex.ok());
                    auto conv = device->convert_yuv_to_sampled(yuv, got_tex.value(), mode);
                    REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));
                    auto ref_img = draw_minified(*device, ref_tex.value(), 2U, 2U);
                    auto got_img = draw_minified(*device, got_tex.value(), 2U, 2U);
                    REQUIRE(ref_img.ok());
                    REQUIRE(got_img.ok());
                    const int diff = max_channel_diff(ref_img.value(), got_img.value());
                    INFO("mode_pair srgb=", srgb, " mode=", static_cast<int>(mode),
                         " ref_r=", int{ref_img.value().pixels[0]},
                         " got_r=", int{got_img.value().pixels[0]}, " max_diff=", diff);
                    CHECK(diff <= 1);
                    device->destroy_texture(ref_tex.value());
                    device->destroy_texture(got_tex.value());
                }
            }
        }

        {
            const std::uint32_t w = 8;
            const std::uint32_t h = 8;
            std::vector<std::uint8_t> y_plane(std::size_t{w} * h);
            std::vector<std::uint8_t> u_plane(std::size_t{w} * h);
            std::vector<std::uint8_t> v_plane(std::size_t{w} * h);
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::size_t idx = (std::size_t{y} * w) + x;
                    v_plane[idx] = (x & 1U) == 0U ? 235 : 20;
                    y_plane[idx] = 128;
                    u_plane[idx] = 160;
                }
            }
            slash::render::YuvUpload yuv;
            yuv.width = w;
            yuv.height = h;
            yuv.bits = 8;
            yuv.ss_x = false;
            yuv.ss_y = false;
            yuv.monochrome = false;
            yuv.full_range = true;
            yuv.matrix = slash::render::YuvMatrix::Identity;
            yuv.chroma_filter = Filter::Nearest;
            yuv.planes[0] = y_plane.data();
            yuv.planes[1] = u_plane.data();
            yuv.planes[2] = v_plane.data();
            yuv.strides[0] = static_cast<std::ptrdiff_t>(w);
            yuv.strides[1] = static_cast<std::ptrdiff_t>(w);

            Image base;
            slash::render::detail::yuv_to_rgba_cpu(yuv, base);
            const auto full_levels = slash::render::full_mip_count(w, h);
            for (const std::uint32_t levels : {1U, full_levels}) {
                CAPTURE(levels);
                auto ref_chain =
                    slash::render::generate_mip_chain(base, {.mode = slash::render::MipMode::Normal,
                                                             .premultiply_alpha = false,
                                                             .max_levels = levels});
                REQUIRE(ref_chain.ok());
                const slash::render::TextureDesc desc{.width = w,
                                                      .height = h,
                                                      .filter = Filter::Linear,
                                                      .mip_levels = levels,
                                                      .srgb = true};
                auto ref_tex = device->create_texture(desc, ref_chain.value());
                REQUIRE(ref_tex.ok());
                auto got_tex = device->create_texture(desc);
                REQUIRE(got_tex.ok());
                auto conv = device->convert_yuv_to_sampled(yuv, got_tex.value(),
                                                           slash::render::MipMode::Normal);
                REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));
                const std::uint32_t out_dim = levels == 1U ? 8U : 2U;
                auto ref_img = draw_minified(*device, ref_tex.value(), out_dim, out_dim);
                auto got_img = draw_minified(*device, got_tex.value(), out_dim, out_dim);
                REQUIRE(ref_img.ok());
                REQUIRE(got_img.ok());
                const int diff = max_channel_diff(ref_img.value(), got_img.value());
                INFO("srgb_normal levels=", levels, " ref=(", int{ref_img.value().pixels[0]}, ",",
                     int{ref_img.value().pixels[1]}, ",", int{ref_img.value().pixels[2]}, ") got=(",
                     int{got_img.value().pixels[0]}, ",", int{got_img.value().pixels[1]}, ",",
                     int{got_img.value().pixels[2]}, ") max_diff=", diff);
                CHECK(diff <= 1);
                device->destroy_texture(ref_tex.value());
                device->destroy_texture(got_tex.value());
            }
        }

        for (const bool alternating_u : {true, false}) {
            for (const int bits : {8, 10}) {
                CAPTURE(alternating_u);
                CAPTURE(bits);
                const std::uint32_t w = 8;
                const std::uint32_t h = 8;
                const auto scale10 = [](std::uint8_t value) -> std::uint16_t {
                    return static_cast<std::uint16_t>((std::uint32_t{value} * 1023U + 127U) / 255U);
                };
                std::vector<std::uint8_t> y8(std::size_t{w} * h);
                std::vector<std::uint8_t> u8(std::size_t{w} * h);
                std::vector<std::uint8_t> v8(std::size_t{w} * h);
                std::vector<std::uint16_t> y10(std::size_t{w} * h);
                std::vector<std::uint16_t> u10(std::size_t{w} * h);
                std::vector<std::uint16_t> v10(std::size_t{w} * h);
                for (std::uint32_t y = 0; y < h; ++y) {
                    for (std::uint32_t x = 0; x < w; ++x) {
                        const std::size_t idx = (std::size_t{y} * w) + x;
                        const bool first_band = ((x / 2U) & 1U) == 0U;
                        const std::uint8_t v_val = first_band ? 216 : 40;
                        const std::uint8_t y_val = first_band ? 221 : 35;
                        const std::uint8_t u_val =
                            alternating_u ? ((y & 1U) == 0U ? 127 : 128) : 128;
                        v8[idx] = v_val;
                        y8[idx] = y_val;
                        u8[idx] = u_val;
                        v10[idx] = scale10(v_val);
                        y10[idx] = scale10(y_val);
                        u10[idx] = scale10(u_val);
                    }
                }
                slash::render::YuvUpload yuv;
                yuv.width = w;
                yuv.height = h;
                yuv.bits = bits;
                yuv.ss_x = false;
                yuv.ss_y = false;
                yuv.monochrome = false;
                yuv.full_range = true;
                yuv.matrix = slash::render::YuvMatrix::Identity;
                yuv.chroma_filter = Filter::Nearest;
                if (bits == 8) {
                    yuv.planes[0] = y8.data();
                    yuv.planes[1] = u8.data();
                    yuv.planes[2] = v8.data();
                    yuv.strides[0] = static_cast<std::ptrdiff_t>(w);
                    yuv.strides[1] = static_cast<std::ptrdiff_t>(w);
                } else {
                    yuv.planes[0] = y10.data();
                    yuv.planes[1] = u10.data();
                    yuv.planes[2] = v10.data();
                    yuv.strides[0] = static_cast<std::ptrdiff_t>(w * 2U);
                    yuv.strides[1] = static_cast<std::ptrdiff_t>(w * 2U);
                }

                Image base;
                slash::render::detail::yuv_to_rgba_cpu(yuv, base);
                const auto levels = slash::render::full_mip_count(w, h);
                auto ref_chain =
                    slash::render::generate_mip_chain(base, {.mode = slash::render::MipMode::Normal,
                                                             .premultiply_alpha = false,
                                                             .max_levels = levels});
                REQUIRE(ref_chain.ok());
                const slash::render::TextureDesc desc{.width = w,
                                                      .height = h,
                                                      .filter = Filter::Linear,
                                                      .mip_levels = levels,
                                                      .srgb = false};
                auto ref_tex = device->create_texture(desc, ref_chain.value());
                REQUIRE(ref_tex.ok());
                auto got_tex = device->create_texture(desc);
                REQUIRE(got_tex.ok());
                auto conv = device->convert_yuv_to_sampled(yuv, got_tex.value(),
                                                           slash::render::MipMode::Normal);
                REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));

                for (const std::uint32_t dim : {4U, 2U}) {
                    CAPTURE(dim);
                    auto ref_img = draw_minified(*device, ref_tex.value(), dim, dim);
                    auto got_img = draw_minified(*device, got_tex.value(), dim, dim);
                    REQUIRE(ref_img.ok());
                    REQUIRE(got_img.ok());
                    const int diff = max_channel_diff(ref_img.value(), got_img.value());
                    INFO("diag_normal_cancel alt_u=", alternating_u, " bits=", bits, " dim=", dim,
                         " ref=(", int{ref_img.value().pixels[0]}, ",",
                         int{ref_img.value().pixels[1]}, ",", int{ref_img.value().pixels[2]},
                         ") got=(", int{got_img.value().pixels[0]}, ",",
                         int{got_img.value().pixels[1]}, ",", int{got_img.value().pixels[2]},
                         ") max_diff=", diff);
                    CHECK(diff <= 1);
                }
                device->destroy_texture(ref_tex.value());
                device->destroy_texture(got_tex.value());
            }
        }

        for (const int bits : {8, 10}) {
            CAPTURE(bits);
            const std::uint32_t w = 8;
            const std::uint32_t h = 8;
            const auto scale10 = [](std::uint8_t value) -> std::uint16_t {
                return static_cast<std::uint16_t>((std::uint32_t{value} * 1023U + 127U) / 255U);
            };
            std::vector<std::uint8_t> plane8(std::size_t{w} * h);
            std::vector<std::uint16_t> plane10(std::size_t{w} * h);
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::size_t idx = (std::size_t{y} * w) + x;
                    const std::uint8_t val = (x & 1U) == 0U ? 255 : 254;
                    plane8[idx] = val;
                    plane10[idx] = scale10(val);
                }
            }
            slash::render::YuvUpload yuv;
            yuv.width = w;
            yuv.height = h;
            yuv.bits = bits;
            yuv.ss_x = false;
            yuv.ss_y = false;
            yuv.monochrome = false;
            yuv.full_range = true;
            yuv.matrix = slash::render::YuvMatrix::Identity;
            yuv.chroma_filter = Filter::Nearest;
            if (bits == 8) {
                yuv.planes[0] = plane8.data();
                yuv.planes[1] = plane8.data();
                yuv.planes[2] = plane8.data();
                yuv.strides[0] = static_cast<std::ptrdiff_t>(w);
                yuv.strides[1] = static_cast<std::ptrdiff_t>(w);
            } else {
                yuv.planes[0] = plane10.data();
                yuv.planes[1] = plane10.data();
                yuv.planes[2] = plane10.data();
                yuv.strides[0] = static_cast<std::ptrdiff_t>(w * 2U);
                yuv.strides[1] = static_cast<std::ptrdiff_t>(w * 2U);
            }

            Image base;
            slash::render::detail::yuv_to_rgba_cpu(yuv, base);
            const auto levels = slash::render::full_mip_count(w, h);
            auto ref_chain =
                slash::render::generate_mip_chain(base, {.mode = slash::render::MipMode::Linear,
                                                         .premultiply_alpha = false,
                                                         .max_levels = levels});
            REQUIRE(ref_chain.ok());
            const slash::render::TextureDesc desc{.width = w,
                                                  .height = h,
                                                  .filter = Filter::Linear,
                                                  .mip_levels = levels,
                                                  .srgb = true};
            auto ref_tex = device->create_texture(desc, ref_chain.value());
            REQUIRE(ref_tex.ok());
            auto got_tex = device->create_texture(desc);
            REQUIRE(got_tex.ok());
            auto conv = device->convert_yuv_to_sampled(yuv, got_tex.value(),
                                                       slash::render::MipMode::Linear);
            REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));

            for (const std::uint32_t dim : {8U, 4U, 2U}) {
                CAPTURE(dim);
                auto ref_img = draw_minified(*device, ref_tex.value(), dim, dim);
                auto got_img = draw_minified(*device, got_tex.value(), dim, dim);
                REQUIRE(ref_img.ok());
                REQUIRE(got_img.ok());
                const int diff = max_channel_diff(ref_img.value(), got_img.value());
                INFO("bright_srgb_linear bits=", bits, " dim=", dim, " ref=(",
                     int{ref_img.value().pixels[0]}, ",", int{ref_img.value().pixels[1]}, ",",
                     int{ref_img.value().pixels[2]}, ") got=(", int{got_img.value().pixels[0]}, ",",
                     int{got_img.value().pixels[1]}, ",", int{got_img.value().pixels[2]},
                     ") max_diff=", diff);
                CHECK(diff <= 1);
            }
            device->destroy_texture(ref_tex.value());
            device->destroy_texture(got_tex.value());
        }
    }
}

#if !defined(__EMSCRIPTEN__) && defined(SLASH_RENDER_TEST_HOOKS)
TEST_CASE("OpenGL YUV mip fallback works without float attachments and detaches publish FBO") {
    auto device = gl_device();
    if (!device || device->backend() != slash::render::Backend::OpenGl) {
        return;
    }

    using GLenum = unsigned int;
    using GLuint = unsigned int;
    using GLint = int;
    using GLsizei = int;
    auto load = [](const char* name) { return SDL_GL_GetProcAddress(name); };
    const auto gl_gen_fbo = reinterpret_cast<void (*)(GLsizei, GLuint*)>(load("glGenFramebuffers"));
    const auto gl_del_fbo =
        reinterpret_cast<void (*)(GLsizei, const GLuint*)>(load("glDeleteFramebuffers"));
    const auto gl_bind_fbo = reinterpret_cast<void (*)(GLenum, GLuint)>(load("glBindFramebuffer"));
    const auto gl_get_fbo_att = reinterpret_cast<void (*)(GLenum, GLenum, GLenum, GLint*)>(
        load("glGetFramebufferAttachmentParameteriv"));
    const auto gl_gen_tex = reinterpret_cast<void (*)(GLsizei, GLuint*)>(load("glGenTextures"));
    const auto gl_del_tex =
        reinterpret_cast<void (*)(GLsizei, const GLuint*)>(load("glDeleteTextures"));
    const auto gl_bind_tex = reinterpret_cast<void (*)(GLenum, GLuint)>(load("glBindTexture"));
    const auto gl_gen_smp = reinterpret_cast<void (*)(GLsizei, GLuint*)>(load("glGenSamplers"));
    const auto gl_del_smp =
        reinterpret_cast<void (*)(GLsizei, const GLuint*)>(load("glDeleteSamplers"));
    const auto gl_bind_smp = reinterpret_cast<void (*)(GLuint, GLuint)>(load("glBindSampler"));
    const auto gl_active = reinterpret_cast<void (*)(GLenum)>(load("glActiveTexture"));
    const auto gl_pixel_storei = reinterpret_cast<void (*)(GLenum, GLint)>(load("glPixelStorei"));
    const auto gl_get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(load("glGetIntegerv"));
    const auto gl_get_error = reinterpret_cast<GLenum (*)()>(load("glGetError"));
    REQUIRE(gl_gen_fbo != nullptr);
    REQUIRE(gl_bind_fbo != nullptr);
    REQUIRE(gl_get_fbo_att != nullptr);
    REQUIRE(gl_get_int != nullptr);
    REQUIRE(gl_get_error != nullptr);

    constexpr GLenum kFramebuffer = 0x8D40;
    constexpr GLenum kReadFbo = 0x8CA8;
    constexpr GLenum kDrawFbo = 0x8CA9;
    constexpr GLenum kReadFboBinding = 0x8CAA;
    constexpr GLenum kDrawFboBinding = 0x8CA6;
    constexpr GLenum kColorAttachment0 = 0x8CE0;
    constexpr GLenum kFramebufferAttachmentObjectType = 0x8CD0;
    constexpr GLenum kNone = 0;
    constexpr GLenum kTexture2D = 0x0DE1;
    constexpr GLenum kTextureBinding2D = 0x8069;
    constexpr GLenum kSamplerBinding = 0x8919;
    constexpr GLenum kTexture0 = 0x84C0;
    constexpr GLenum kActiveTexture = 0x84E0;
    constexpr GLenum kUnpackRowLength = 0x0CF2;
    constexpr GLenum kUnpackSkipRows = 0x0CF3;
    constexpr GLenum kUnpackSkipPixels = 0x0CF4;
    constexpr GLenum kUnpackAlignment = 0x0CF5;

    const auto draw_minified = [](slash::render::RenderDevice& dev, TextureId tex,
                                  std::uint32_t out_w,
                                  std::uint32_t out_h) -> slash::Result<Image> {
        auto rt = dev.create_texture(
            {.width = out_w, .height = out_h, .filter = Filter::Nearest, .render_target = true});
        if (!rt.ok()) {
            return rt.error();
        }
        const float w = static_cast<float>(out_w);
        const float h = static_cast<float>(out_h);
        Frame frame{.target = rt.value(),
                    .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                    .view = pixel_projection(w, h)};
        const auto began = dev.begin_frame(frame);
        if (!began.ok()) {
            dev.destroy_texture(rt.value());
            return began.error();
        }
        const std::vector<Vertex2D> quad = rect(0.0F, 0.0F, w, h, {255, 255, 255, 255});
        auto drawn = dev.draw(tex, quad);
        auto ended = dev.end_frame();
        if (!drawn.ok()) {
            dev.destroy_texture(rt.value());
            return drawn.error();
        }
        if (!ended.ok()) {
            dev.destroy_texture(rt.value());
            return ended.error();
        }
        auto img = dev.read_texture(rt.value());
        dev.destroy_texture(rt.value());
        return img;
    };

    const auto max_channel_diff = [](const Image& a, const Image& b) -> int {
        REQUIRE(a.width == b.width);
        REQUIRE(a.height == b.height);
        REQUIRE(a.pixels.size() == b.pixels.size());
        int best = 0;
        for (std::size_t i = 0; i < a.pixels.size(); ++i) {
            best = std::max(best, std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
        }
        return best;
    };

    {
        const std::uint32_t big = 64;
        std::vector<std::uint8_t> gray(std::size_t{big} * big, 190);
        slash::render::YuvUpload big_yuv;
        big_yuv.width = big;
        big_yuv.height = big;
        big_yuv.bits = 8;
        big_yuv.monochrome = true;
        big_yuv.full_range = true;
        big_yuv.matrix = slash::render::YuvMatrix::Bt709;
        big_yuv.chroma_filter = Filter::Nearest;
        big_yuv.planes[0] = gray.data();
        big_yuv.strides[0] = static_cast<std::ptrdiff_t>(big);
        const auto levels = slash::render::full_mip_count(big, big);
        auto big_tex = device->create_texture({.width = big,
                                               .height = big,
                                               .filter = Filter::Linear,
                                               .mip_levels = levels,
                                               .srgb = false});
        REQUIRE(big_tex.ok());
        gl_pixel_storei(kUnpackAlignment, 3);
        auto prior_err = device->convert_yuv_to_sampled(big_yuv, big_tex.value(),
                                                        slash::render::MipMode::Linear);
        CHECK_FALSE(prior_err.ok());
        CHECK(gl_get_error() == 0);
        auto conv = device->convert_yuv_to_sampled(big_yuv, big_tex.value(),
                                                   slash::render::MipMode::Linear);
        REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));
        device->destroy_texture(big_tex.value());

        const GLuint publish_fbo = slash::render::detail::last_gl_yuv_publish_fbo_for_test();
        REQUIRE(publish_fbo != 0);
        GLint prev_read = 0;
        GLint prev_draw = 0;
        gl_get_int(kReadFboBinding, &prev_read);
        gl_get_int(kDrawFboBinding, &prev_draw);
        gl_bind_fbo(kFramebuffer, publish_fbo);
        GLint obj_type = -1;
        gl_get_fbo_att(kFramebuffer, kColorAttachment0, kFramebufferAttachmentObjectType,
                       &obj_type);
        const GLenum err = gl_get_error();
        gl_bind_fbo(kReadFbo, static_cast<GLuint>(prev_read));
        gl_bind_fbo(kDrawFbo, static_cast<GLuint>(prev_draw));
        CHECK(err == 0);
        CHECK(static_cast<GLenum>(obj_type) == kNone);
    }

    {
        struct ForcedFallbackGuard {
            ForcedFallbackGuard() {
                slash::render::detail::set_yuv_mip_rgba32f_forced_unavailable_for_test(true);
            }
            ForcedFallbackGuard(const ForcedFallbackGuard&) = delete;
            ForcedFallbackGuard& operator=(const ForcedFallbackGuard&) = delete;
            ForcedFallbackGuard(ForcedFallbackGuard&&) = delete;
            ForcedFallbackGuard& operator=(ForcedFallbackGuard&&) = delete;
            ~ForcedFallbackGuard() {
                slash::render::detail::set_yuv_mip_rgba32f_forced_unavailable_for_test(false);
            }
        } fallback_guard;

        GLuint read_fbo = 0;
        GLuint draw_fbo = 0;
        GLuint tex = 0;
        GLuint smp = 0;
        gl_gen_fbo(1, &read_fbo);
        gl_gen_fbo(1, &draw_fbo);
        gl_gen_tex(1, &tex);
        gl_gen_smp(1, &smp);

        gl_bind_fbo(kReadFbo, read_fbo);
        gl_bind_fbo(kDrawFbo, draw_fbo);
        gl_active(kTexture0 + 3U);
        gl_bind_tex(kTexture2D, tex);
        gl_bind_smp(3U, smp);
        gl_pixel_storei(kUnpackRowLength, 4);
        gl_pixel_storei(kUnpackSkipRows, 1);
        gl_pixel_storei(kUnpackSkipPixels, 1);
        gl_pixel_storei(kUnpackAlignment, 8);

        const std::uint32_t w = 8;
        const std::uint32_t h = 8;
        std::vector<std::uint8_t> y8(std::size_t{w} * h);
        Image base;
        base.width = w;
        base.height = h;
        base.pixels.resize(std::size_t{w} * h * 4U);
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t c = ((x + y) & 1U) == 0U ? 255 : 0;
                const std::size_t idx = (std::size_t{y} * w) + x;
                y8[idx] = c;
                base.pixels[(idx * 4U) + 0U] = c;
                base.pixels[(idx * 4U) + 1U] = c;
                base.pixels[(idx * 4U) + 2U] = c;
                base.pixels[(idx * 4U) + 3U] = 255;
            }
        }
        slash::render::YuvUpload yuv;
        yuv.width = w;
        yuv.height = h;
        yuv.bits = 8;
        yuv.monochrome = true;
        yuv.full_range = true;
        yuv.matrix = slash::render::YuvMatrix::Bt709;
        yuv.chroma_filter = Filter::Nearest;
        yuv.planes[0] = y8.data();
        yuv.strides[0] = static_cast<std::ptrdiff_t>(w);

        const auto levels = slash::render::full_mip_count(w, h);
        const slash::render::TextureDesc desc{
            .width = w, .height = h, .filter = Filter::Linear, .mip_levels = levels, .srgb = false};
        auto got_tex = device->create_texture(desc);
        REQUIRE(got_tex.ok());
        auto conv =
            device->convert_yuv_to_sampled(yuv, got_tex.value(), slash::render::MipMode::Linear);
        REQUIRE_MESSAGE(conv.ok(), (conv.ok() ? "" : conv.error().message));

        GLint got_read_fbo = -1;
        GLint got_draw_fbo = -1;
        GLint got_active = -1;
        GLint got_bound_tex = -1;
        GLint got_smp = -1;
        GLint got_row_len = -1;
        GLint got_skip_rows = -1;
        GLint got_skip_pixels = -1;
        GLint got_align = -1;
        gl_get_int(kReadFboBinding, &got_read_fbo);
        gl_get_int(kDrawFboBinding, &got_draw_fbo);
        gl_get_int(kActiveTexture, &got_active);
        gl_get_int(kTextureBinding2D, &got_bound_tex);
        gl_get_int(kSamplerBinding, &got_smp);
        gl_get_int(kUnpackRowLength, &got_row_len);
        gl_get_int(kUnpackSkipRows, &got_skip_rows);
        gl_get_int(kUnpackSkipPixels, &got_skip_pixels);
        gl_get_int(kUnpackAlignment, &got_align);

        CHECK(static_cast<GLuint>(got_read_fbo) == read_fbo);
        CHECK(static_cast<GLuint>(got_draw_fbo) == draw_fbo);
        CHECK(static_cast<GLenum>(got_active) == kTexture0 + 3U);
        CHECK(static_cast<GLuint>(got_bound_tex) == tex);
        CHECK(static_cast<GLuint>(got_smp) == smp);
        CHECK(got_row_len == 4);
        CHECK(got_skip_rows == 1);
        CHECK(got_skip_pixels == 1);
        CHECK(got_align == 8);

        gl_pixel_storei(kUnpackRowLength, 0);
        gl_pixel_storei(kUnpackSkipRows, 0);
        gl_pixel_storei(kUnpackSkipPixels, 0);
        gl_pixel_storei(kUnpackAlignment, 4);
        gl_bind_fbo(kReadFbo, 0);
        gl_bind_fbo(kDrawFbo, 0);
        gl_bind_tex(kTexture2D, 0);
        gl_bind_smp(3U, 0);
        gl_active(kTexture0);
        gl_del_smp(1, &smp);
        gl_del_tex(1, &tex);
        gl_del_fbo(1, &read_fbo);
        gl_del_fbo(1, &draw_fbo);

        auto ref_chain =
            slash::render::generate_mip_chain(base, {.mode = slash::render::MipMode::Linear,
                                                     .premultiply_alpha = false,
                                                     .max_levels = levels});
        REQUIRE(ref_chain.ok());
        auto ref_tex = device->create_texture(desc, ref_chain.value());
        REQUIRE(ref_tex.ok());
        for (const std::uint32_t dim : {4U, 2U}) {
            CAPTURE(dim);
            auto ref_img = draw_minified(*device, ref_tex.value(), dim, dim);
            auto got_img = draw_minified(*device, got_tex.value(), dim, dim);
            REQUIRE(ref_img.ok());
            REQUIRE(got_img.ok());
            CHECK(max_channel_diff(ref_img.value(), got_img.value()) <= 1);
        }
        device->destroy_texture(ref_tex.value());
        device->destroy_texture(got_tex.value());
    }
}
#endif
