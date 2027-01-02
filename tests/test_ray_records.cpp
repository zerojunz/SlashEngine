#include "../engine/render/src/lightmap_light_hlsl.hpp"
#include "../engine/render/src/lightmap_light_msl.hpp"
#include "../engine/render/src/lightmap_light_shaders.hpp"
#include "../engine/render/src/ray_light_hlsl.hpp"
#include "../engine/render/src/ray_light_msl.hpp"
#include "../engine/render/src/ray_light_shaders.hpp"
#include "../engine/render/src/ray_records.hpp"
#include "../engine/render/src/ray_shadows_hlsl.hpp"
#include "../engine/render/src/ray_shadows_msl.hpp"
#include "../engine/render/src/ray_shadows_shaders.hpp"

#include <doctest/doctest.h>

#include <slash/core/sha256.hpp>

#if __has_include("../engine/render/src/ray_shadows_dxil.hpp")
#include "../engine/render/src/lightmap_light_dxil.hpp"
#include "../engine/render/src/ray_light_dxil.hpp"
#include "../engine/render/src/ray_shadows_dxil.hpp"
#define SLASH_HAS_RAY_DXIL 1
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace slash::render;
using namespace slash::render::detail;

namespace {

std::uint64_t fnv1a(std::string_view text) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const char c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

SDL_GPUTexture* fake_texture(std::uintptr_t n) {
    return reinterpret_cast<SDL_GPUTexture*>(n * 16); // NOLINT(performance-no-int-to-ptr)
}

std::string join_pieces(std::span<const char* const> pieces) {
    std::string out;
    for (const char* piece : pieces) {
        out += piece;
    }
    return out;
}

}

TEST_CASE("the ray shaders' MSL was made from the GLSL their SPIR-V was") {
    CHECK(fnv1a(shaders::kRayShadowsGlsl) == shaders::kRayShadowsMslFrom);
    CHECK(fnv1a(shaders::kRayLightGlsl) == shaders::kRayLightMslFrom);
    CHECK(fnv1a(shaders::kLightmapLightGlsl) == shaders::kLightmapLightMslFrom);
    CHECK(join_pieces(shaders::kRayShadowsMsl).find("depth2d<float> depth_texture") !=
          std::string::npos);
}

TEST_CASE("the ray shaders' HLSL was made from their GLSL, and their DXIL from the HLSL") {
    CHECK(fnv1a(shaders::kRayShadowsGlsl) == shaders::kRayShadowsHlslFrom);
    CHECK(fnv1a(shaders::kRayLightGlsl) == shaders::kRayLightHlslFrom);
    CHECK(fnv1a(shaders::kLightmapLightGlsl) == shaders::kLightmapLightHlslFrom);
    const std::string shadows_hlsl = join_pieces(shaders::kRayShadowsHlsl);
    const std::string light_hlsl = join_pieces(shaders::kRayLightHlsl);
    const std::string lightmap_hlsl = join_pieces(shaders::kLightmapLightHlsl);
    for (const std::string_view hlsl :
         {std::string_view(shadows_hlsl), std::string_view(light_hlsl),
          std::string_view(lightmap_hlsl)}) {
        CHECK(hlsl.find("[RootSignature(\"DescriptorTable(") != std::string_view::npos);
        CHECK(hlsl.find("RayQuery<") != std::string_view::npos);
    }
#ifdef SLASH_HAS_RAY_DXIL
    CHECK(slash::sha256_hex(shadows_hlsl) == shaders::kRayShadowsDxilFrom);
    CHECK(slash::sha256_hex(light_hlsl) == shaders::kRayLightDxilFrom);
    CHECK(slash::sha256_hex(lightmap_hlsl) == shaders::kLightmapLightDxilFrom);
#endif
}

TEST_CASE("the ray shaders' descriptor tables hold each binding in its range") {
    const auto& light = shaders::kRayLightHlslSlots;
    REQUIRE(std::size(light) == 14);
    CHECK(light[4][0] == 0);
    CHECK(light[12][0] - light[8][0] == static_cast<int>(kRayTextures));
    CHECK(light[12][1] - light[8][1] == static_cast<int>(kRayTextures));
    CHECK(light[13][0] == 76);
    CHECK(shaders::kRayLightHlslSamplers == 68);
    for (const auto& slot : shaders::kRayShadowsHlslSlots) {
        CHECK(slot[0] >= 0);
    }
    CHECK(shaders::kRayShadowsHlslSamplers == 2);
    CHECK(shaders::kLightmapLightHlslSamplers == 0);
}

TEST_CASE("the ray shaders' argument buffers place each binding where Metal's side sets it") {
    const auto& light = shaders::kRayLightMslIds;
    REQUIRE(std::size(light) == 13);
    CHECK(light[9][0] - light[8][0] == static_cast<int>(2 * kRayTextures));
    CHECK(light[8][1] - light[8][0] == static_cast<int>(kRayTextures));
    for (const std::size_t sampled : {1U, 2U, 7U, 8U, 12U}) {
        CAPTURE(sampled);
        CHECK(light[sampled][1] >= 0);
    }
    const auto& shadows = shaders::kRayShadowsMslIds;
    REQUIRE(std::size(shadows) == 8);
    CHECK(shadows[1][1] >= 0);
    CHECK(shadows[2][1] >= 0);
    CHECK(shadows[7][1] == -1);
    CHECK(std::size(shaders::kLightmapLightMslIds) == 15);
}

TEST_CASE("rays meet a draw by how it casts shadows and whether the frame is lit") {
    RayDraw draw;
    CHECK(ray_mask(draw, false) == kRayCastMask);
    CHECK(ray_mask(draw, true) == (kRayCastMask | kRaySeeMask));
    draw.shadows = ShadowCasting::ShadowsOnly;
    CHECK(ray_mask(draw, true) == kRayCastMask);
    draw.shadows = ShadowCasting::Off;
    CHECK(ray_mask(draw, false) == 0);
    CHECK(ray_mask(draw, true) == kRaySeeMask);
}

TEST_CASE("ray shadows' uniforms say when every draw casts for every light") {
    std::array<RayShadowLight, 2> lights{};
    lights[0].directional = true;
    lights[0].toward = {0.0F, 1.0F, 0.0F};
    lights[0].size = 0.1F;
    lights[1].position = {1.0F, 2.0F, 3.0F};
    lights[1].slot = 4;
    RayWork work;
    work.lights = lights;
    RayShadowFrame frame;
    frame.width = 64;
    frame.height = 32;
    frame.samples = 2;
    frame.to_world.at(5) = 2.0;
    RayShadowsUniforms uniforms = ray_shadows_uniforms(work, frame, true);
    CHECK(uniforms.size == std::array<std::uint32_t, 4>{64, 32, 2, 2});
    CHECK(uniforms.to_world.at(5) == 2.0F);
    CHECK(uniforms.options[0] == 1);
    CHECK(uniforms.options[1] == 0);
    CHECK(uniforms.lights[0].place == std::array<float, 4>{0.0F, 1.0F, 0.0F, 0.1F});
    CHECK(uniforms.lights[0].params[1] == 1.0F);
    CHECK(uniforms.lights[1].place == std::array<float, 4>{1.0F, 2.0F, 3.0F, 0.0F});
    CHECK(uniforms.lights[1].params[2] == 4.0F);
    CHECK(ray_shadows_uniforms(work, frame, false).options[0] == 0);
    lights[1].caster_mask = 1;
    work.occlusion = RayOcclusion{.samples = 8, .radius = 2.0F, .intensity = 3.0F, .power = 1.0F};
    uniforms = ray_shadows_uniforms(work, frame, true);
    CHECK(uniforms.options[0] == 0);
    CHECK(uniforms.options[1] == 1);
    CHECK(uniforms.occlusion == std::array<float, 4>{2.0F, 1.0F, 8.0F, 3.0F});
}

TEST_CASE("a frame's textures take a place each, with the sampler their draws sample them by") {
    RayTextureTable table;
    CHECK(table.index({}) == kRayNoTexture);
    CHECK(table.index({.texture = fake_texture(1)}) == 0);
    CHECK(table.index({.texture = fake_texture(2), .repeat = true}) == 1);
    CHECK(table.index({.texture = fake_texture(1)}) == 0);
    CHECK(table.index({.texture = fake_texture(1), .nearest = true}) == 2);
    REQUIRE(table.used().size() == 3);
    CHECK(table.used()[1].second == 2);
    CHECK(table.used()[2].second == 1);
    for (std::uintptr_t i = 3; table.used().size() < kRayTextures; ++i) {
        const std::uint32_t index = table.index({.texture = fake_texture(i)});
        CHECK(index == table.used().size() - 1);
    }
    CHECK(table.index({.texture = fake_texture(1000)}) == kRayNoTexture);

    RayDraw draw;
    draw.layers = 5;
    draw.cull = CullMode::Front;
    draw.textures[4] = {.texture = fake_texture(1)};
    draw.textures[6] = {.texture = fake_texture(2), .repeat = true};
    draw.textures[7] = {.texture = fake_texture(1), .nearest = true};
    draw.textures[8] = {.texture = fake_texture(1)};
    draw.surface.look = {1.0F, 0.62F, 0.85F, 0.6F};
    draw.surface.look_detail = {0.4F, 40.0F, 0.5F, 0.0036F};
    draw.surface.subsurface = {1.0F, 0.0F, 0.0F, 0.0F};
    const RayDrawRecord record = ray_draw_record(draw, 0x1234567890ULL, 0xABCDEF012ULL, table);
    CHECK(record.buffers == std::array<std::uint32_t, 4>{0x34567890U, 0x12U, 0xBCDEF012U, 0xAU});
    CHECK(record.options[2] == 5);
    CHECK(record.textures[0] == kRayNoTexture);
    CHECK(record.more[0] == 0);
    CHECK(record.more[1] == 1);
    CHECK(record.look == std::array<float, 4>{1.0F, 0.62F, 0.85F, 0.6F});
    CHECK(record.look_detail == std::array<float, 4>{0.4F, 40.0F, 0.5F, 0.0036F});
    CHECK(record.skin_textures == std::array<std::uint32_t, 4>{1, 2, 0, 1});
}

TEST_CASE("a lightmap's dispatches go a region of a slice, then a pass of rays, at a time") {
    std::vector<std::array<float, 4>> texels(std::size_t{600} * 500 * 2);
    std::vector<std::array<float, 4>> sky(4);
    std::vector<std::array<float, 3>> probes(5);
    LightmapTrace trace;
    trace.vertices.resize(3);
    trace.indices = {0, 1, 2};
    trace.triangles.resize(1);
    trace.width = 600;
    trace.height = 500;
    trace.slices = 2;
    trace.albedo = texels;
    trace.emission = texels;
    trace.position = texels;
    trace.normal = texels;
    trace.environment_width = 2;
    trace.environment_height = 2;
    trace.environment = sky;
    trace.rays = 70;
    trace.bounces = 1;
    trace.probe_points = probes;
    trace.probe_rays = 100;
    CHECK(lightmap_trace_fits(trace));

    std::array<std::size_t, kBakePasses> runs{};
    std::uint32_t direct_texels = 0;
    std::uint32_t last_rays = 0;
    REQUIRE(run_lightmap_passes(trace, 0,
                                [&](std::size_t pass, std::uint32_t count,
                                    const LightmapParams& params) -> slash::Result<void> {
                                    ++runs.at(pass);
                                    if (pass == 0) {
                                        direct_texels += count;
                                        CHECK(params.flags[2] - params.flags[1] == count);
                                    }
                                    if (pass == 2) {
                                        CHECK(count == 5);
                                        last_rays = params.step[2];
                                    }
                                    return {};
                                }));
    CHECK(runs[0] == 4);
    CHECK(direct_texels == 600000);
    CHECK(runs[1] == 12);
    CHECK(runs[2] == 2);
    CHECK(last_rays == 100);

    trace.normal = std::span<const std::array<float, 4>>(texels).first(10);
    CHECK_FALSE(lightmap_trace_fits(trace));
}
