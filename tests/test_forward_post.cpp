#include "../engine/render/src/forward_post.hpp"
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
#include <cstdlib>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = render::detail;
using render::GlowBlendMode;
using render::Image;
using render::Material3D;
using render::PostProcess;
using render::RenderDevice;
using render::RenderMethod;
using render::Tonemapper;
using render::Vertex3D;

namespace {

std::vector<std::unique_ptr<RenderDevice>> forward_devices() {
    std::vector<std::unique_ptr<RenderDevice>> devices;
    devices.push_back(render::create_software_device());
    if (auto gpu = slash::test::gpu_device(); gpu != nullptr) {
        devices.push_back(std::move(gpu));
    }
    return devices;
}

std::array<int, 4> pixel(const Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    return {image.pixels.at(at), image.pixels.at(at + 1), image.pixels.at(at + 2),
            image.pixels.at(at + 3)};
}

int difference(const Image& a, const Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    REQUIRE(a.pixels.size() == b.pixels.size());
    int worst = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        worst = std::max(worst, std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
    }
    return worst;
}

std::vector<Vertex3D> square() {
    const auto corner = [](float x, float y) {
        return Vertex3D{.position = {x * 0.5F, y * 0.5F, 0.0F},
                        .normal = {0.0F, 0.0F, 1.0F},
                        .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                        .uv = {(x + 1.0F) * 0.5F, (1.0F - y) * 0.5F}};
    };
    return {corner(-1, 1), corner(1, 1),  corner(1, -1),
            corner(-1, 1), corner(1, -1), corner(-1, -1)};
}

Image draw_to(RenderDevice& device, render::TextureId target, const PostProcess& post,
              const Material3D& material, render::Color clear, RenderMethod method) {
    auto mesh = device.create_mesh(square(), {});
    REQUIRE(mesh.ok());
    render::Scene3D scene;
    scene.method = method;
    scene.camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::orthogonal(2.0F, 1.0F, 0.1F, 10.0F);
    scene.post = post;
    REQUIRE(device.begin_frame({.target = target, .clear = clear, .scene = scene}).ok());
    constexpr std::array<float, 16> kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    REQUIRE(device.draw_mesh(mesh.value(), kIdentity, material).ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target);
    REQUIRE(image.ok());
    device.destroy_mesh(mesh.value());
    return std::move(image).value();
}

Image draw_size(RenderDevice& device, const PostProcess& post, const Material3D& material,
                render::Color clear, std::uint32_t width, std::uint32_t height,
                RenderMethod method = RenderMethod::ForwardPlus) {
    auto target = device.create_texture({.width = width, .height = height, .render_target = true});
    REQUIRE(target.ok());
    auto image = draw_to(device, target.value(), post, material, clear, method);
    device.destroy_texture(target.value());
    return image;
}

Image draw(RenderDevice& device, const PostProcess& post, const Material3D& material,
           render::Color clear = {0.0F, 0.0F, 0.0F, 1.0F}, std::uint32_t size = 32,
           RenderMethod method = RenderMethod::ForwardPlus) {
    return draw_size(device, post, material, clear, size, size, method);
}

const Material3D kBright{
    .albedo = {0.0F, 0.0F, 0.0F, 1.0F}, .emission = {1.0F, 1.0F, 1.0F}, .emission_energy = 4.0F};

const Material3D kDim{
    .albedo = {0.0F, 0.0F, 0.0F, 1.0F}, .emission = {1.0F, 1.0F, 1.0F}, .emission_energy = 2.5F};

constexpr std::uint32_t kInside = 16;
constexpr std::uint32_t kBeside = 26;

}

TEST_CASE("half floats round as a GPU stores them") {
    CHECK(detail::round_half(1.0F) == 1.0F);
    CHECK(detail::round_half(0.1F) == 0.0999755859375F);
    CHECK(detail::round_half(2049.0F) == 2048.0F);
    CHECK(detail::round_half(2051.0F) == 2052.0F);
    CHECK(detail::round_half(-2051.0F) == -2052.0F);
    CHECK(detail::round_half(65519.0F) == 65504.0F);
    CHECK(std::isinf(detail::round_half(65520.0F)));
    CHECK(detail::round_half(1.0e-5F) == std::ldexp(168.0F, -24));
    CHECK(detail::round_half(4.0e-8F) == std::ldexp(1.0F, -24));
    CHECK(detail::round_half(-2.0e-8F) == 0.0F);
    CHECK(std::signbit(detail::round_half(-2.0e-8F)));
    CHECK(std::isnan(detail::round_half(std::nanf(""))));
    const detail::Float4 clear = detail::forward_clear({0.5F, 0.0F, 1.0F, 0.25F});
    CHECK(clear[0] == detail::round_half(0.21404114F));
    CHECK(clear[1] == 0.0F);
    CHECK(clear[2] == 1.0F);
    CHECK(clear[3] == 0.25F);
}

TEST_CASE("glow's levels halve from half the frame's size, as far as their weights reach") {
    PostProcess post{.glow = true};
    detail::GlowPlan plan = detail::forward_glow_plan(post, 64, 48);
    CHECK(plan.sizes[0].width == 32);
    CHECK(plan.sizes[0].height == 24);
    CHECK(plan.sizes[1].width == 16);
    CHECK(plan.sizes[3].height == 3);
    CHECK(plan.sizes[6].width == 1);
    CHECK(plan.sizes[6].height == 1);
    CHECK(plan.count == 4);
    post.glow_levels[6] = 1.0F;
    CHECK(detail::forward_glow_plan(post, 64, 48).count == 5);
    post.glow_levels = {0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.01F, 0.0F};
    CHECK(detail::forward_glow_plan(post, 64, 48).count == 1);
    post.glow_levels = {1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F};
    CHECK(detail::forward_glow_plan(post, 4, 4).count == 1);
    CHECK(detail::forward_glow_plan(post, 1024, 512).count == 7);
}

TEST_CASE("the clustered renderer tonemaps with its own whites") {
    const auto white = [](const PostProcess& post) {
        return detail::forward_post_uniforms(post, detail::ForwardPass::Tonemap, 8, 8, 8, 8)
            .tonemap[1];
    };
    CHECK(white({.white = 6.0F}) == 1.0F);
    CHECK(white({.tonemapper = Tonemapper::Reinhard, .white = 0.5F}) == 1.0F);
    CHECK(white({.tonemapper = Tonemapper::Filmic, .white = 6.0F}) == 6.0F);
    CHECK(white({.tonemapper = Tonemapper::Agx, .white = 1.0F}) == 2.0F);
    CHECK(white({.tonemapper = Tonemapper::Agx, .white = 16.29F}) == 16.29F);
    const PostProcess mix{.glow = true,
                          .glow_intensity = 0.8F,
                          .glow_mix = 0.25F,
                          .glow_blend_mode = GlowBlendMode::Mix};
    CHECK(detail::forward_post_uniforms(mix, detail::ForwardPass::Tonemap, 8, 8, 8, 8)
              .levels_high[3] == 0.25F);
}

TEST_CASE("a clustered-renderer frame clears linear and comes back the color it cleared to") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const render::Color clear{0.2F, 0.4F, 0.6F, 1.0F};
        const std::array<int, 4> corner = pixel(draw(*device, {}, {}, clear), 1, 1);
        CHECK(std::abs(corner[0] - 51) <= 1);
        CHECK(std::abs(corner[1] - 102) <= 1);
        CHECK(std::abs(corner[2] - 153) <= 1);
        CHECK(corner[3] == 255);
    }
}

TEST_CASE("the clustered renderer blends alpha in linear colors, Compatibility in sRGB") {
    const Material3D half{.albedo = {1.0F, 1.0F, 1.0F, 0.5F},
                          .unshaded = true,
                          .transparency = render::Transparency::Alpha};
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        CHECK(std::abs(pixel(draw(*device, {}, half), kInside, kInside)[0] - 188) <= 1);
        const Image compatibility =
            draw(*device, {}, half, {0.0F, 0.0F, 0.0F, 1.0F}, 32, RenderMethod::Compatibility);
        CHECK(std::abs(pixel(compatibility, kInside, kInside)[0] - 128) <= 1);
    }
}

TEST_CASE("the clustered renderer glows from colors brighter than white") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image plain = draw(*device, {}, kBright);
        CHECK(pixel(plain, kInside, kInside)[0] == 255);
        CHECK(pixel(plain, kBeside, kInside)[0] == 0);
        const PostProcess glowing{.glow = true, .glow_intensity = 1.0F};
        const Image glow = draw(*device, glowing, kBright);
        CAPTURE(pixel(glow, kBeside, kInside)[0]);
        CHECK(pixel(glow, kBeside, kInside)[0] > 60);
        const Image compatibility = draw(*device, glowing, kBright, {0.0F, 0.0F, 0.0F, 1.0F}, 32,
                                         RenderMethod::Compatibility);
        CHECK(pixel(compatibility, kBeside, kInside)[0] == 0);
        const Material3D white{.unshaded = true};
        CHECK(pixel(draw(*device, glowing, white), kBeside, kInside)[0] == 0);
        PostProcess low = glowing;
        low.glow_hdr_threshold = 0.5F;
        CHECK(pixel(draw(*device, low, white), kBeside, kInside)[0] > 20);
        PostProcess strong = glowing;
        strong.glow_strength = 2.0F;
        CHECK(pixel(draw(*device, strong, kDim), kBeside, kInside)[0] >
              pixel(draw(*device, glowing, kDim), kBeside, kInside)[0]);
        PostProcess none = glowing;
        none.glow_levels = {};
        CHECK(pixel(draw(*device, none, kBright), kBeside, kInside)[0] == 0);
    }
}

TEST_CASE("the clustered renderer blends glow in by its blend mode") {
    const render::Color gray{0.5F, 0.5F, 0.5F, 1.0F};
    PostProcess post{.glow = true,
                     .glow_intensity = 1.0F,
                     .glow_levels = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F}};
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const auto beside = [&](GlowBlendMode mode, float mix = 0.05F) {
            PostProcess blended = post;
            blended.glow_blend_mode = mode;
            blended.glow_mix = mix;
            return draw(*device, blended, kDim, gray, 64);
        };
        constexpr std::uint32_t kEdge = 48;
        constexpr std::uint32_t kMiddle = 32;
        const Image additive = beside(GlowBlendMode::Additive);
        const Image screen = beside(GlowBlendMode::Screen);
        const Image softlight = beside(GlowBlendMode::Softlight);
        const Image replace = beside(GlowBlendMode::Replace);
        CHECK(pixel(additive, kEdge, kMiddle)[0] > pixel(screen, kEdge, kMiddle)[0]);
        CHECK(pixel(screen, kEdge, kMiddle)[0] > 128);
        CHECK(pixel(softlight, kEdge, kMiddle)[0] > 128);
        CHECK(std::abs(pixel(screen, 1, 1)[0] - 128) <= 1);
        CHECK(std::abs(pixel(additive, 1, 1)[0] - 128) <= 1);
        CHECK(pixel(replace, 1, 1)[0] == 0);
        CHECK(pixel(replace, kEdge, kMiddle)[0] > 0);
        PostProcess off = post;
        off.glow = false;
        CHECK(difference(beside(GlowBlendMode::Mix, 0.0F), draw(*device, off, kDim, gray, 64)) <=
              1);
        CHECK(pixel(beside(GlowBlendMode::Mix, 1.0F), 1, 1)[0] == 0);
    }
}

TEST_CASE("chromatic aberration splits red and blue toward the frame's edges") {
    const Material3D white{.unshaded = true};
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image split = draw(*device, PostProcess{.chromatic_aberration = 0.1F}, white);
        CHECK(pixel(split, 8, kInside) == std::array<int, 4>{0, 255, 255, 255});
        CHECK(pixel(split, 23, kInside) == std::array<int, 4>{0, 255, 255, 255});
        CHECK(pixel(split, 7, kInside) == std::array<int, 4>{0, 0, 255, 255});
        CHECK(pixel(split, kInside, kInside) == std::array<int, 4>{255, 255, 255, 255});
        const Image plain = draw(*device, {}, white);
        CHECK(pixel(plain, 8, kInside) == std::array<int, 4>{255, 255, 255, 255});
    }
}

TEST_CASE("a vignette darkens the corners and film grain adds noise") {
    const render::Color gray{0.502F, 0.502F, 0.502F, 1.0F};
    const Material3D black{.albedo = {0.0F, 0.0F, 0.0F, 1.0F}, .unshaded = true};
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image plain = draw(*device, {}, black, gray);
        CHECK(std::abs(pixel(plain, 0, 0)[0] - 128) <= 1);
        const Image vignette = draw(*device, PostProcess{.vignette = 0.5F}, black, gray);
        CHECK(std::abs(pixel(vignette, 0, 0)[0] - 68) <= 2);
        CHECK(pixel(vignette, 16, 0)[0] > pixel(vignette, 0, 0)[0]);
        CHECK(pixel(vignette, 16, 0)[0] < 128);
        const auto row = [&](std::uint32_t seed) {
            const Image grain = draw(
                *device, PostProcess{.film_grain = 0.2F, .film_grain_seed = seed}, black, gray);
            std::array<int, 8> out{};
            for (std::uint32_t x = 0; x < out.size(); ++x) {
                out.at(x) = pixel(grain, x, 0)[0];
            }
            return out;
        };
        const std::array<int, 8> first = row(7);
        int lowest = 255;
        int highest = 0;
        for (const int value : first) {
            CHECK(std::abs(value - 128) <= 26);
            lowest = std::min(lowest, value);
            highest = std::max(highest, value);
        }
        CHECK(highest - lowest > 4);
        CHECK(row(7) == first);
        CHECK(row(8) != first);
    }
}

TEST_CASE("lens flares mirror glow through the frame's middle") {
    const PostProcess glowing{.glow = true,
                              .glow_intensity = 1.0F,
                              .glow_levels = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F}};
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image glow = draw(*device, glowing, kBright);
        CHECK(pixel(glow, 3, 3)[0] == 0);
        PostProcess flared = glowing;
        flared.lens_flare = 1.0F;
        const Image flare = draw(*device, flared, kBright);
        CAPTURE(pixel(flare, 3, 3)[0]);
        CHECK(pixel(flare, 3, 3)[0] > 40);
        flared.lens_flare_ghosts = 0;
        flared.lens_flare_halo = 1.0F;
        CHECK(pixel(draw(*device, flared, kBright), 3, 3)[0] <= 1);
        PostProcess dark{.lens_flare = 1.0F};
        CHECK(pixel(draw(*device, dark, kBright), 3, 3)[0] == 0);
    }
}

TEST_CASE("GPUs post-process the clustered renderer's frames as the software device does") {
    const std::array<PostProcess, 4> posts{
        PostProcess{.tonemapper = Tonemapper::Filmic,
                    .exposure = 1.5F,
                    .white = 4.0F,
                    .glow = true,
                    .glow_intensity = 0.6F,
                    .glow_blend_mode = GlowBlendMode::Additive,
                    .glow_bloom = 0.1F},
        PostProcess{.tonemapper = Tonemapper::Agx,
                    .white = 16.29F,
                    .glow = true,
                    .glow_levels = {0.5F, 0.5F, 0.5F, 0.5F, 0.5F, 0.5F, 0.5F},
                    .glow_strength = 1.3F,
                    .glow_blend_mode = GlowBlendMode::Softlight,
                    .adjustments = true,
                    .brightness = 1.1F,
                    .contrast = 1.2F,
                    .saturation = 0.8F},
        PostProcess{.tonemapper = Tonemapper::Aces,
                    .white = 2.0F,
                    .glow = true,
                    .glow_mix = 0.3F,
                    .glow_blend_mode = GlowBlendMode::Mix,
                    .glow_hdr_threshold = 0.8F},
        PostProcess{.tonemapper = Tonemapper::Filmic,
                    .glow = true,
                    .glow_intensity = 0.5F,
                    .chromatic_aberration = 0.05F,
                    .lens_flare = 0.8F,
                    .vignette = 0.4F,
                    .film_grain = 0.1F,
                    .film_grain_seed = 42}};
    const render::Color clear{0.1F, 0.2F, 0.3F, 1.0F};
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    for (std::size_t i = 0; i < posts.size(); ++i) {
        CAPTURE(i);
        const Image expected =
            draw(*render::create_software_device(), posts.at(i), kBright, clear, 48);
        const Image image = draw(*gpu, posts.at(i), kBright, clear, 48);
        CHECK(difference(image, expected) <= 3);
    }
}

TEST_CASE("auto exposure measures a frame in blocks of 8") {
    using detail::PostSize;
    const auto sizes = [](std::uint32_t width, std::uint32_t height) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
        for (const PostSize size : detail::luminance_plan(width, height)) {
            out.emplace_back(size.width, size.height);
        }
        return out;
    };
    using Sizes = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
    CHECK(sizes(32, 32) == Sizes{{4, 4}, {1, 1}});
    CHECK(sizes(1000, 600) == Sizes{{125, 75}, {15, 9}, {1, 1}});
    CHECK(sizes(100, 30) == Sizes{{12, 3}, {1, 1}});
    CHECK(sizes(7, 5) == Sizes{{1, 1}});

    detail::HdrImage world{
        .width = 20, .height = 9, .pixels = std::vector<float>(std::size_t{20} * 9 * 4)};
    for (std::uint32_t y = 0; y < 9; ++y) {
        for (std::uint32_t x = 0; x < 20; ++x) {
            const std::size_t at = ((std::size_t{y} * 20) + x) * 4;
            const bool left_out = x >= 16 || y == 8;
            world.pixels[at] = left_out ? 100.0F : (x < 8 ? 0.5F : 0.0F);
            world.pixels[at + 1] = x >= 8 && !left_out ? 2.0F : 0.0F;
            world.pixels[at + 2] = 0.1F;
            world.pixels[at + 3] = 1.0F;
        }
    }
    PostProcess post{.auto_exposure = true, .auto_exposure_max = 10.0F};
    detail::LuminanceImage blocks;
    detail::run_luminance_pass(
        detail::luminance_uniforms(post, detail::ForwardPass::LuminanceFirst, {20, 9}, {2, 1}),
        world, blocks);
    CHECK(blocks.values == std::vector<float>{0.5F, 2.0F});

    const auto last = [&](float previous) {
        detail::LuminanceImage out;
        detail::run_luminance_pass(
            detail::luminance_uniforms(post, detail::ForwardPass::LuminanceFinal, {2, 1}, {1, 1}),
            blocks, previous, out);
        REQUIRE(out.values.size() == 1);
        return out.values[0];
    };
    post.auto_exposure_adjust = 0.5F;
    CHECK(last(0.25F) == 0.75F);
    post.auto_exposure_max = 0.6F;
    CHECK(last(0.25F) == 0.6F);
    post.auto_exposure_max = 10.0F;
    post.auto_exposure_min = 0.9F;
    CHECK(last(0.25F) == 0.9F);
    detail::LuminanceImage average;
    detail::run_luminance_pass(
        detail::luminance_uniforms(post, detail::ForwardPass::Luminance, {2, 1}, {1, 1}), blocks,
        0.25F, average);
    CHECK(average.values == std::vector<float>{1.25F});
}

TEST_CASE("log-average auto exposure measures a frame's geometric mean, as Unreal meters") {
    detail::HdrImage world{
        .width = 16, .height = 8, .pixels = std::vector<float>(std::size_t{16} * 8 * 4)};
    for (std::uint32_t y = 0; y < 8; ++y) {
        for (std::uint32_t x = 0; x < 16; ++x) {
            const std::size_t at = ((std::size_t{y} * 16) + x) * 4;
            world.pixels[at + 1] = x < 8 ? 1.0F : 64.0F;
            world.pixels[at + 3] = 1.0F;
        }
    }
    const auto measure = [&](bool log) {
        const PostProcess post{
            .auto_exposure = true, .auto_exposure_max = 100.0F, .auto_exposure_log = log};
        detail::LuminanceImage blocks;
        detail::run_luminance_pass(
            detail::luminance_uniforms(post, detail::ForwardPass::LuminanceFirst, {16, 8}, {2, 1}),
            world, blocks);
        detail::LuminanceImage out;
        detail::run_luminance_pass(detail::luminance_uniforms(post,
                                                              detail::ForwardPass::LuminanceFinal,
                                                              {2, 1}, {1, 1}, true),
                                   blocks, 0.0F, out);
        REQUIRE(out.values.size() == 1);
        return out.values[0];
    };
    CHECK(measure(false) == 32.5F);
    CHECK(measure(true) == doctest::Approx(8.0F).epsilon(1e-5));

    const PostProcess post{.auto_exposure = true, .auto_exposure_log = true};
    detail::LuminanceImage blocks;
    detail::run_luminance_pass(
        detail::luminance_uniforms(post, detail::ForwardPass::LuminanceFirst, {16, 8}, {2, 1}),
        world, blocks);
    detail::LuminanceImage out;
    detail::run_luminance_pass(
        detail::luminance_uniforms(post, detail::ForwardPass::Luminance, {2, 1}, {1, 1}, true),
        blocks, 0.0F, out);
    REQUIRE(out.values.size() == 1);
    CHECK(out.values[0] == doctest::Approx(8.0F).epsilon(1e-5));

    const render::Color clear{0.1F, 0.2F, 0.3F, 1.0F};
    const Material3D shining{.albedo = {0.0F, 0.0F, 0.0F, 1.0F},
                             .emission = {1.0F, 0.5F, 0.25F},
                             .emission_energy = 2.0F};
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const PostProcess logged{.auto_exposure = true,
                                 .auto_exposure_max = 100.0F,
                                 .auto_exposure_version = 1,
                                 .auto_exposure_log = true};
        const Image first = draw(*device, logged, shining, clear, 48);
        const Image second = draw(*device, logged, shining, clear, 48);
        CHECK(pixel(first, 0, 0)[0] < 255);
        CHECK(difference(first, second) <= 1);
    }
}

TEST_CASE("two live targets adapt exposure to their own previous views") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const auto a = device->create_texture({.width = 32, .height = 32, .render_target = true});
        const auto b = device->create_texture({.width = 32, .height = 32, .render_target = true});
        REQUIRE(a.ok());
        REQUIRE(b.ok());
        const PostProcess post{.auto_exposure = true,
                               .auto_exposure_scale = 0.1F,
                               .auto_exposure_max = 10.0F,
                               .auto_exposure_adjust = 0.5F,
                               .auto_exposure_version = 7};
        const auto red = [&](render::TextureId target, float energy) {
            const Material3D mat{.albedo = {0.0F, 0.0F, 0.0F, 1.0F},
                                 .emission = {1.0F, 1.0F, 1.0F},
                                 .emission_energy = energy};
            return pixel(
                draw_to(*device, target, post, mat, {0, 0, 0, 1}, RenderMethod::ForwardPlus),
                kInside, kInside)[0];
        };
        CHECK(std::abs(red(a.value(), 4.0F) - 170) <= 1);
        CHECK(std::abs(red(b.value(), 0.5F) - 170) <= 1);
        CHECK(std::abs(red(a.value(), 0.5F) - 84) <= 1);
        CHECK(std::abs(red(b.value(), 0.5F) - 170) <= 1);
        device->destroy_texture(a.value());
        device->destroy_texture(b.value());
    }
}

TEST_CASE("a new exposure meter never inherits a destroyed target's lighting on a live view") {
    for (const auto version : {0U, 7U}) {
        CAPTURE(version);
        for (const bool metered_first : {false, true}) {
            CAPTURE(metered_first);
            for (auto& device : forward_devices()) {
                CAPTURE(render::backend_name(device->backend()));
                const auto make_target = [&]() {
                    auto made =
                        device->create_texture({.width = 32, .height = 32, .render_target = true});
                    REQUIRE(made.ok());
                    return made.value();
                };
                const auto first = make_target();
                const auto second = make_target();
                const auto metered = metered_first ? first : second;
                const auto existing = metered_first ? second : first;
                const PostProcess post{.auto_exposure = true,
                                       .auto_exposure_scale = 0.1F,
                                       .auto_exposure_max = 10.0F,
                                       .auto_exposure_adjust = 0.5F,
                                       .auto_exposure_version = version};
                Material3D dark = kBright;
                dark.emission_energy = 0.5F;
                const auto red = [&](render::TextureId target, const Material3D& mat,
                                     const PostProcess& settings) {
                    return pixel(draw_to(*device, target, settings, mat, {0, 0, 0, 1},
                                         RenderMethod::ForwardPlus),
                                 kInside, kInside)[0];
                };
                CHECK(red(existing, dark, {}) == 188);
                CHECK(std::abs(red(metered, kBright, post) - 170) <= 1);
                device->destroy_texture(metered);
                CHECK(std::abs(red(existing, dark, post) - 170) <= 1);
                CHECK(std::abs(red(existing, dark, post) - 170) <= 1);
                device->destroy_texture(existing);
            }
        }
    }
}

TEST_CASE("resizing a replacement view resets exposure even when its meter is off") {
    for (const auto version : {0U, 7U}) {
        CAPTURE(version);
        for (auto& device : forward_devices()) {
            CAPTURE(render::backend_name(device->backend()));
            PostProcess post{.auto_exposure = true,
                             .auto_exposure_scale = 0.1F,
                             .auto_exposure_max = 10.0F,
                             .auto_exposure_adjust = 0.5F,
                             .auto_exposure_version = version};
            Material3D dark = kBright;
            dark.emission_energy = 0.5F;
            for (const auto& [width, height] : {std::pair{48U, 32U}, std::pair{32U, 48U}}) {
                CAPTURE(width);
                CAPTURE(height);
                (void)draw(*device, post, kBright);
                (void)draw_size(*device, {}, dark, {0, 0, 0, 1}, width, height);
                const auto first = draw(*device, post, dark);
                const auto second = draw(*device, post, dark);
                ++post.auto_exposure_version;
                const auto fresh = draw(*device, post, dark);
                CHECK(difference(first, fresh) <= 1);
                CHECK(difference(second, fresh) <= 1);
                post.auto_exposure_version = version;
            }
        }
    }
}

TEST_CASE("clustered-renderer auto exposure brightens a dark frame and darkens a bright one") {
    const auto exposed = [](std::uint64_t version, float adjust = 1.0F) {
        return PostProcess{.auto_exposure = true,
                           .auto_exposure_scale = 0.1F,
                           .auto_exposure_max = 10.0F,
                           .auto_exposure_adjust = adjust,
                           .auto_exposure_version = version};
    };
    const auto shining = [](float energy) {
        return Material3D{.albedo = {0.0F, 0.0F, 0.0F, 1.0F},
                          .emission = {1.0F, 1.0F, 1.0F},
                          .emission_energy = energy};
    };
    const auto red = [](const Image& image) { return pixel(image, kInside, kInside)[0]; };
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        CHECK(red(draw(*device, {}, shining(0.5F))) == 188);
        CHECK(red(draw(*device, {}, shining(4.0F))) == 255);
        CHECK(std::abs(red(draw(*device, exposed(0, 0.5F), shining(4.0F))) - 170) <= 1);
        CHECK(std::abs(red(draw(*device, exposed(0, 0.5F), shining(0.5F))) - 84) <= 1);
        CHECK(std::abs(red(draw(*device, exposed(1), shining(0.5F))) - 170) <= 1);
        CHECK(std::abs(red(draw(*device, exposed(2), shining(4.0F))) - 170) <= 1);
        CHECK(std::abs(red(draw(*device, exposed(2, 0.5F), shining(0.5F))) - 84) <= 1);
        CHECK(std::abs(red(draw(*device, exposed(3, 0.0F), shining(0.5F))) - 170) <= 1);
        PostProcess capped = exposed(4);
        capped.auto_exposure_max = 0.05F;
        (void)draw(*device, capped, shining(4.0F));
        CHECK(red(draw(*device, capped, shining(4.0F))) == 255);
        PostProcess floored = exposed(5);
        floored.auto_exposure_min = 2.0F;
        (void)draw(*device, floored, shining(0.5F));
        CHECK(std::abs(red(draw(*device, floored, shining(0.5F))) - 44) <= 1);
        PostProcess glowing = exposed(6);
        glowing.glow = true;
        glowing.glow_intensity = 1.0F;
        CHECK(pixel(draw(*device, glowing, kBright), kBeside, kInside)[0] == 0);
        glowing.auto_exposure = false;
        CHECK(pixel(draw(*device, glowing, kBright), kBeside, kInside)[0] > 60);
    }
}

TEST_CASE("GPUs measure auto exposure as the software device does") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    const auto software = render::create_software_device();
    const render::Color clear{0.1F, 0.2F, 0.3F, 1.0F};
    PostProcess post{.tonemapper = Tonemapper::Filmic,
                     .glow = true,
                     .glow_intensity = 0.6F,
                     .auto_exposure = true,
                     .auto_exposure_scale = 0.3F,
                     .auto_exposure_max = 4.0F,
                     .auto_exposure_version = 7};
    const std::array<std::pair<float, float>, 3> frames{{{1.0F, 4.0F}, {0.3F, 1.5F}, {0.3F, 1.5F}}};
    for (const bool log : {false, true}) {
        CAPTURE(log);
        post.auto_exposure_log = log;
        post.auto_exposure_version = log ? 8 : 7;
        for (std::size_t i = 0; i < frames.size(); ++i) {
            CAPTURE(i);
            post.auto_exposure_adjust = frames.at(i).first;
            const Material3D material{.albedo = {0.0F, 0.0F, 0.0F, 1.0F},
                                      .emission = {1.0F, 0.5F, 0.25F},
                                      .emission_energy = frames.at(i).second};
            const Image expected = draw(*software, post, material, clear, 75);
            const Image image = draw(*gpu, post, material, clear, 75);
            CHECK(difference(image, expected) <= 3);
        }
    }
}

namespace {

Image draw_depths(RenderDevice& device, const PostProcess& post, std::uint32_t size = 48) {
    auto target = device.create_texture({.width = size, .height = size, .render_target = true});
    REQUIRE(target.ok());
    std::vector<std::uint8_t> texels;
    for (int i = 0; i < 16; ++i) {
        const bool light = ((i % 4) + (i / 4)) % 2 == 0;
        for (const std::uint8_t channel : light ? std::array<std::uint8_t, 4>{230, 220, 160, 255}
                                                : std::array<std::uint8_t, 4>{40, 90, 60, 255}) {
            texels.push_back(channel);
        }
    }
    auto checker =
        device.create_texture({.width = 4, .height = 4, .filter = render::Filter::Nearest}, texels);
    REQUIRE(checker.ok());
    auto mesh = device.create_mesh(square(), {});
    REQUIRE(mesh.ok());
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.5F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
    scene.post = post;
    REQUIRE(device
                .begin_frame(
                    {.target = target.value(), .clear = {0.1F, 0.2F, 0.3F, 1.0F}, .scene = scene})
                .ok());
    constexpr std::array<float, 16> kFloor{8, 0, 0, 0, 0, 0, -8, 0, 0, 8, 0, 0, 0, -0.5F, -2, 1};
    constexpr std::array<float, 16> kStanding{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    REQUIRE(device
                .draw_mesh(mesh.value(), kFloor,
                           {.albedo_texture = {.texture = checker.value(), .repeat = true},
                            .unshaded = true,
                            .cull = render::CullMode::Disabled,
                            .uv1_scale = {4.0F, 4.0F}})
                .ok());
    REQUIRE(device
                .draw_mesh(mesh.value(), kStanding,
                           {.albedo = {1.0F, 0.4F, 0.1F, 1.0F},
                            .unshaded = true,
                            .cull = render::CullMode::Disabled})
                .ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    device.destroy_mesh(mesh.value());
    device.destroy_texture(checker.value());
    device.destroy_texture(target.value());
    return image.value();
}

std::size_t differing(const Image& a, const Image& b, int by) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        count += std::abs(int{a.pixels[i]} - int{b.pixels[i]}) > by ? 1U : 0U;
    }
    return count;
}

}

TEST_CASE("depth of field plans its passes for each bokeh shape and quality") {
    using detail::DofTexture;
    using detail::ForwardPass;
    PostProcess post{.dof_far = true};
    const auto steps = [&](std::uint32_t width, std::uint32_t height) {
        std::vector<
            std::tuple<ForwardPass, DofTexture, DofTexture, std::uint32_t, std::uint32_t, bool>>
            out;
        for (const detail::DofStep& step : detail::dof_plan(post, width, height)) {
            out.emplace_back(step.pass, step.source, step.target, step.size.width, step.size.height,
                             step.second);
        }
        return out;
    };
    using Steps = std::vector<
        std::tuple<ForwardPass, DofTexture, DofTexture, std::uint32_t, std::uint32_t, bool>>;
    CHECK(steps(101, 50) ==
          Steps{{ForwardPass::DofSize, DofTexture::World, DofTexture::Sized, 101, 50, false},
                {ForwardPass::DofHexagon, DofTexture::Sized, DofTexture::Half0, 50, 25, false},
                {ForwardPass::DofHexagon, DofTexture::Half0, DofTexture::Half1, 50, 25, true},
                {ForwardPass::DofComposite, DofTexture::Half1, DofTexture::Out, 101, 50, false}});
    post.depth_of_field = {.bokeh_shape = render::BokehShape::Box,
                           .bokeh_quality = render::BokehQuality::Medium};
    CHECK(steps(32, 16) ==
          Steps{{ForwardPass::DofSize, DofTexture::World, DofTexture::Sized, 32, 16, false},
                {ForwardPass::DofBox, DofTexture::Sized, DofTexture::Secondary, 32, 16, false},
                {ForwardPass::DofBox, DofTexture::Secondary, DofTexture::Out, 32, 16, true}});
    post.depth_of_field.bokeh_shape = render::BokehShape::Circle;
    CHECK(steps(32, 16) ==
          Steps{{ForwardPass::DofSize, DofTexture::World, DofTexture::Sized, 32, 16, false},
                {ForwardPass::DofCircle, DofTexture::Sized, DofTexture::Half0, 16, 8, false},
                {ForwardPass::DofComposite, DofTexture::Half0, DofTexture::Out, 32, 16, false}});
    CHECK(steps(8, 8).size() == 3);
    CHECK(steps(7, 100).empty());
    post.dof_amount = 0.0F;
    CHECK(steps(32, 16).empty());
    post = {};
    CHECK_FALSE(detail::uses_dof(post));
    post.dof_near = true;
    CHECK(detail::uses_dof(post));
}

TEST_CASE("depth of field's uniforms are its push constants") {
    using detail::DofStep;
    using detail::DofTexture;
    using detail::ForwardPass;
    const std::array<float, 16> projection = render::perspective(70.0F, 1.5F, 0.05F, 100.0F);
    PostProcess post{.dof_far = true,
                     .dof_far_distance = 8.0F,
                     .dof_far_transition = 4.0F,
                     .dof_near_distance = 3.0F,
                     .dof_near_transition = 2.0F,
                     .dof_amount = 0.25F};
    const auto uniforms = [&](ForwardPass pass, bool second = false,
                              DofTexture target = DofTexture::Half0) {
        return detail::dof_uniforms(post,
                                    DofStep{.pass = pass,
                                            .target = target,
                                            .size = {.width = 40, .height = 20},
                                            .second = second},
                                    projection);
    };
    detail::ForwardPostUniforms size = uniforms(ForwardPass::DofSize, false, DofTexture::Sized);
    CHECK(size.target == render::detail::Float4{40.0F, 20.0F, 1.0F / 40.0F, 1.0F / 20.0F});
    CHECK(size.options[0] == static_cast<std::uint32_t>(ForwardPass::DofSize));
    CHECK(size.dof == render::detail::Float4{8.0F, 12.0F, 3.0F, 1.0F});
    CHECK(size.dof_blur == render::detail::Float4{16.0F, 16.0F, 16.0F, 0.5F});
    CHECK(size.dof_depth ==
          render::detail::Float4{projection[10], projection[11], projection[14], projection[15]});
    CHECK(size.dof_options == std::array<std::uint32_t, 4>{0, detail::kDofFar, 0, 0});
    detail::ForwardPostUniforms hexagon = uniforms(ForwardPass::DofHexagon);
    CHECK(hexagon.dof_blur[0] == 8.0F);
    CHECK(hexagon.dof_options[0] == 12);
    CHECK(hexagon.dof_options[1] == (detail::kDofFar | detail::kDofHalf));
    CHECK(uniforms(ForwardPass::DofHexagon, true).dof_options[1] ==
          (detail::kDofFar | detail::kDofHalf | detail::kDofSecond));
    post.depth_of_field.bokeh_quality = render::BokehQuality::High;
    hexagon = uniforms(ForwardPass::DofHexagon, true, DofTexture::Out);
    CHECK(hexagon.dof_blur[0] == 16.0F);
    CHECK(hexagon.dof_options[0] == 24);
    CHECK(hexagon.dof_options[1] == (detail::kDofFar | detail::kDofSecond | detail::kDofToWorld));
    for (const auto& [quality, step] : std::array<std::pair<render::BokehQuality, float>, 4>{
             {{render::BokehQuality::VeryLow, 8.0F},
              {render::BokehQuality::Low, 4.0F},
              {render::BokehQuality::Medium, 1.0F},
              {render::BokehQuality::High, 0.5F}}}) {
        post.depth_of_field.bokeh_quality = quality;
        const detail::ForwardPostUniforms circle = uniforms(ForwardPass::DofCircle);
        CHECK(circle.dof_blur == render::detail::Float4{16.0F, 16.0F, 16.0F, step});
        CHECK(circle.dof_options ==
              std::array<std::uint32_t, 4>{0, detail::kDofFar | detail::kDofHalf, 0, 0});
    }
    post.dof_far_transition = -1.0F;
    post.dof_near = true;
    post.depth_of_field.use_jitter = true;
    post.dof_jitter_seed = 250.0F;
    size = uniforms(ForwardPass::DofSize, false, DofTexture::Sized);
    CHECK(size.dof_blur[0] == 16.0F);
    CHECK(size.dof_options[1] ==
          (detail::kDofFar | detail::kDofNear | detail::kDofPhysicalFar | detail::kDofJitter));
    CHECK(size.dof_jitter[0] == 250.0F);
    post.dof_near_transition = -1.0F;
    size = uniforms(ForwardPass::DofSize, false, DofTexture::Sized);
    CHECK(size.dof_blur == render::detail::Float4{32.0F, 16.0F, 16.0F, 0.5F});
}

TEST_CASE("depth of field sizes each pixel's blur by its distance") {
    const std::array<float, 16> projection = render::perspective(60.0F, 1.0F, 0.5F, 50.0F);
    const auto depth = [&](float distance) {
        return (projection[10] * -distance + projection[14]) / (projection[11] * -distance);
    };
    const std::array<float, 4> distances{1.0F, 4.0F, 11.0F, 30.0F};
    std::vector<float> depths;
    detail::HdrImage world{.width = 4, .height = 1, .pixels = {}};
    for (const float distance : distances) {
        depths.push_back(depth(distance));
        world.pixels.insert(world.pixels.end(), {0.5F, 0.25F, 1.0F, 0.75F});
    }
    PostProcess post{.dof_far = true,
                     .dof_far_distance = 10.0F,
                     .dof_far_transition = 4.0F,
                     .dof_near = true,
                     .dof_near_distance = 3.0F,
                     .dof_near_transition = 4.0F,
                     .dof_amount = 0.5F};
    const auto sizes = [&] {
        detail::HdrImage sized;
        detail::run_dof_size_pass(detail::dof_uniforms(post,
                                                       {.pass = detail::ForwardPass::DofSize,
                                                        .target = detail::DofTexture::Sized,
                                                        .size = {.width = 4, .height = 1}},
                                                       projection),
                                  world, depths, sized);
        REQUIRE(sized.pixels.size() == 16);
        CHECK(sized.pixels[0] == 0.5F);
        CHECK(sized.pixels[2] == 1.0F);
        return std::array<float, 4>{sized.pixels[3], sized.pixels[7], sized.pixels[11],
                                    sized.pixels[15]};
    };
    const auto smooth = [](float t) { return t * t * (3.0F - (2.0F * t)); };
    std::array<float, 4> read = sizes();
    CHECK(read[0] == doctest::Approx(-(1.0F - smooth(0.5F)) * 32.0F).epsilon(0.002));
    CHECK(read[1] == 0.0F);
    CHECK(read[2] == doctest::Approx(smooth(0.25F) * 32.0F).epsilon(0.002));
    CHECK(read[3] == 32.0F);
    post.dof_near_transition = -1.0F;
    post.dof_far_transition = -1.0F;
    read = sizes();
    CHECK(read[0] == doctest::Approx(-(2.0F / 1.0F) * 32.0F).epsilon(0.002));
    CHECK(read[2] == doctest::Approx((1.0F / 11.0F) * 32.0F).epsilon(0.002));
    CHECK(read[3] == doctest::Approx((20.0F / 30.0F) * 32.0F).epsilon(0.002));
}

TEST_CASE("clustered-renderer depth of field blurs what is past or nearer than its distances") {
    const auto beside = [](const Image& image) { return pixel(image, kBeside, kInside)[0]; };
    const auto inside = [](const Image& image) { return pixel(image, kInside, kInside)[0]; };
    const auto square = [](const Image& image) {
        std::vector<std::array<int, 4>> pixels;
        for (std::uint32_t y = 8; y < 24; ++y) {
            for (std::uint32_t x = 8; x < 24; ++x) {
                pixels.push_back(pixel(image, x, y));
            }
        }
        return pixels;
    };
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image sharp = draw(*device, {}, kBright);
        REQUIRE(beside(sharp) == 0);
        PostProcess post{.dof_far = true, .dof_far_distance = 7.0F, .dof_far_transition = 1.0F};
        const Image background = draw(*device, post, kBright);
        CHECK(square(background) == square(sharp));
        post.dof_far_distance = 3.0F;
        const Image far = draw(*device, post, kBright);
        CHECK(beside(far) > beside(background));
        CHECK(inside(far) == 255);
        post = {.dof_near = true, .dof_near_distance = 7.0F, .dof_near_transition = 1.0F};
        CHECK(beside(draw(*device, post, kBright)) > 0);
        for (const render::BokehShape shape :
             {render::BokehShape::Box, render::BokehShape::Hexagon, render::BokehShape::Circle}) {
            for (const render::BokehQuality quality :
                 {render::BokehQuality::VeryLow, render::BokehQuality::High}) {
                CAPTURE(static_cast<int>(shape));
                CAPTURE(static_cast<int>(quality));
                post.depth_of_field = {.bokeh_shape = shape, .bokeh_quality = quality};
                post.dof_amount = 0.2F;
                CHECK(beside(draw(*device, post, kBright)) > 0);
                post.dof_amount = 0.0F;
                CHECK(beside(draw(*device, post, kBright)) == 0);
            }
        }
    }
}

TEST_CASE("GPUs draw depth of field as the software device does") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    const auto software = render::create_software_device();
    PostProcess base{.dof_far = true,
                     .dof_far_distance = 3.5F,
                     .dof_far_transition = 2.0F,
                     .dof_near = true,
                     .dof_near_distance = 2.5F,
                     .dof_near_transition = 1.0F,
                     .dof_amount = 0.12F};
    std::vector<PostProcess> posts;
    for (const render::BokehShape shape :
         {render::BokehShape::Box, render::BokehShape::Hexagon, render::BokehShape::Circle}) {
        for (const render::BokehQuality quality :
             {render::BokehQuality::Low, render::BokehQuality::Medium}) {
            PostProcess post = base;
            post.depth_of_field = {.bokeh_shape = shape, .bokeh_quality = quality};
            posts.push_back(post);
        }
    }
    PostProcess physical = base;
    physical.dof_far_transition = -1.0F;
    physical.dof_near_transition = -1.0F;
    posts.push_back(physical);
    PostProcess jittered = base;
    jittered.depth_of_field.use_jitter = true;
    jittered.dof_jitter_seed = 123.0F;
    posts.push_back(jittered);
    PostProcess exposed = base;
    exposed.auto_exposure = true;
    exposed.auto_exposure_max = 4.0F;
    exposed.glow = true;
    exposed.glow_intensity = 0.6F;
    posts.push_back(exposed);
    for (std::size_t i = 0; i < posts.size(); ++i) {
        CAPTURE(i);
        const Image expected = draw_depths(*software, posts.at(i));
        const Image image = draw_depths(*gpu, posts.at(i));
        CHECK(differing(image, expected, 3) <= image.pixels.size() / 100);
        const bool physical_blur = posts.at(i).dof_near_transition < 0.0F;
        if (!posts.at(i).depth_of_field.use_jitter && !physical_blur) {
            CHECK(difference(image, expected) <= 40);
        }
    }
}

TEST_CASE("the GPU device runs the clustered renderer's post passes as a frame graph, sharing "
          "their textures") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        MESSAGE("no GPU device");
        return;
    }
    draw(*gpu, {}, kBright);
    render::Stats stats = gpu->stats();
    CHECK(stats.graph_passes == 4);
    CHECK(stats.graph_culled == 0);
    CHECK(stats.transient_bytes > 0);
    const PostProcess post{
        .glow = true, .dof_far = true, .dof_far_distance = 3.0F, .dof_far_transition = 1.0F};
    const auto steps = render::detail::dof_plan(post, 32, 32).size();
    const auto levels = render::detail::forward_glow_plan(post, 32, 32).count;
    draw(*gpu, post, kBright);
    stats = gpu->stats();
    CHECK(stats.graph_passes == steps + (std::size_t{levels} * 2) + 4);
    CHECK(stats.graph_groups == stats.graph_passes);
    CHECK(stats.transient_bytes > 0);
    CHECK(stats.transient_allocated_bytes < stats.transient_bytes);
}

TEST_CASE("forward glow uniforms encode the separable pass axis without shifting the ABI") {
    static_assert(sizeof(detail::ForwardPostUniforms) == 368);
    CHECK(static_cast<std::uint32_t>(detail::ForwardPass::GlowFirst) == 0U);
    CHECK(static_cast<std::uint32_t>(detail::ForwardPass::GlowNext) == 1U);
    CHECK(static_cast<std::uint32_t>(detail::ForwardPass::Tonemap) == 2U);
    CHECK(static_cast<std::uint32_t>(detail::ForwardPass::LuminanceFirst) == 3U);
    CHECK(static_cast<std::uint32_t>(detail::ForwardPass::DofSize) == 6U);
    CHECK(static_cast<std::uint32_t>(detail::ForwardPass::MotionBlur) == 11U);
    const PostProcess post{.tonemapper = Tonemapper::Aces, .glow = true};
    const detail::ForwardPostUniforms first_h = detail::forward_post_uniforms(
        post, detail::ForwardPass::GlowFirst, 8, 8, 16, 16, 0, 0, true);
    const detail::ForwardPostUniforms first_v = detail::forward_post_uniforms(
        post, detail::ForwardPass::GlowFirst, 8, 8, 16, 16, 0, 0, false);
    const detail::ForwardPostUniforms next_h = detail::forward_post_uniforms(
        post, detail::ForwardPass::GlowNext, 4, 4, 16, 16, 0, 0, true);
    const detail::ForwardPostUniforms next_v = detail::forward_post_uniforms(
        post, detail::ForwardPass::GlowNext, 4, 4, 16, 16, 0, 0, false);
    const detail::ForwardPostUniforms tonemap =
        detail::forward_post_uniforms(post, detail::ForwardPass::Tonemap, 16, 16, 16, 16);
    CHECK(first_h.options[1] == 1U);
    CHECK(first_v.options[1] == 0U);
    CHECK(next_h.options[1] == 1U);
    CHECK(next_v.options[1] == 0U);
    CHECK(tonemap.options[1] == static_cast<std::uint32_t>(Tonemapper::Aces));
}

TEST_CASE("separable forward glow matches a direct 2D 81-tap blur on even and odd dimensions") {
    constexpr std::array<float, 5> kWeights{0.2024F, 0.1790F, 0.1240F, 0.0672F, 0.0285F};
    constexpr std::array<int, 9> kTaps{0, 1, 2, 3, -1, -2, -3, 4, -4};
    const auto kernel = [&](int offset) {
        return kWeights.at(static_cast<std::size_t>(std::abs(offset)));
    };
    const auto place = [](int n, float size) {
        if (size <= 1.0F) {
            return 0.5F;
        }
        const bool odd = (n & 1) != 0;
        const auto even = static_cast<float>(odd ? n - 1 : n);
        return std::min(std::max(even + 0.5F, 0.5F), size - 1.5F) + (odd ? 1.0F : 0.0F);
    };
    const auto sample_linear = [](const detail::HdrImage& image, float u, float v) {
        const auto texel = [&](float x, float y) {
            const auto col =
                static_cast<std::size_t>(std::clamp(x, 0.0F, static_cast<float>(image.width - 1)));
            const auto row =
                static_cast<std::size_t>(std::clamp(y, 0.0F, static_cast<float>(image.height - 1)));
            const std::size_t at = ((row * image.width) + col) * 4;
            return std::array<float, 4>{image.pixels[at], image.pixels[at + 1],
                                        image.pixels[at + 2], image.pixels[at + 3]};
        };
        const float x = (u * static_cast<float>(image.width)) - 0.5F;
        const float y = (v * static_cast<float>(image.height)) - 0.5F;
        const float x0 = std::floor(x);
        const float y0 = std::floor(y);
        const float tx = x - x0;
        const float ty = y - y0;
        const auto a = texel(x0, y0);
        const auto b = texel(x0 + 1.0F, y0);
        const auto c = texel(x0, y0 + 1.0F);
        const auto d = texel(x0 + 1.0F, y0 + 1.0F);
        std::array<float, 4> out{};
        for (std::size_t k = 0; k < 4; ++k) {
            const float top = a.at(k) + ((b.at(k) - a.at(k)) * tx);
            const float bot = c.at(k) + ((d.at(k) - c.at(k)) * tx);
            out.at(k) = top + ((bot - top) * ty);
        }
        return out;
    };
    const auto smooth = [](float low, float high, float x) {
        const float t = std::clamp((x - low) / (high - low), 0.0F, 1.0F);
        return t * t * (3.0F - (2.0F * t));
    };
    const auto ref_2d = [&](const detail::ForwardPostUniforms& uniforms,
                            const detail::HdrImage& source, float luminance) {
        const auto width = static_cast<std::uint32_t>(uniforms.target[0]);
        const auto height = static_cast<std::uint32_t>(uniforms.target[1]);
        const bool first =
            uniforms.options[0] == static_cast<std::uint32_t>(detail::ForwardPass::GlowFirst);
        const float cap = uniforms.glow_first[1];
        const float scale = 1.0F / std::max(cap, 6.0F);
        const auto karis = [&](const std::array<float, 4>& c) {
            return (c[0] * 0.299F * scale) + (c[1] * 0.587F * scale) + (c[2] * 0.114F * scale);
        };
        detail::HdrImage out{
            .width = width, .height = height, .pixels = std::vector<float>(width * height * 4)};
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                std::array<float, 4> color{};
                for (const int dy : kTaps) {
                    const float v =
                        place(static_cast<int>(y) + dy, uniforms.target[1]) * uniforms.target[3];
                    std::array<float, 4> row{};
                    for (const int dx : kTaps) {
                        const float u = place(static_cast<int>(x) + dx, uniforms.target[0]) *
                                        uniforms.target[2];
                        std::array<float, 4> s = sample_linear(source, u, v);
                        if (first) {
                            const float inv = 1.0F / (1.0F + karis(s));
                            for (float& ch : s) {
                                ch *= inv;
                            }
                        }
                        const float w = kernel(dx);
                        for (std::size_t k = 0; k < 4; ++k) {
                            row.at(k) += s.at(k) * w;
                        }
                    }
                    const float wy = kernel(dy);
                    for (std::size_t k = 0; k < 4; ++k) {
                        color.at(k) += row.at(k) * wy;
                    }
                }
                if (first) {
                    const float inv = 1.0F / (1.0F - karis(color));
                    for (std::size_t k = 0; k < 3; ++k) {
                        color.at(k) *= inv;
                    }
                }
                for (std::size_t k = 0; k < 3; ++k) {
                    color.at(k) *= uniforms.glow[0];
                }
                if (first && (uniforms.options[2] & detail::kForwardAutoExposure) != 0) {
                    const float divisor =
                        std::max(luminance, detail::kMinLuminance) / uniforms.exposure[0];
                    for (std::size_t k = 0; k < 3; ++k) {
                        color.at(k) /= divisor;
                    }
                }
                if (first) {
                    for (std::size_t k = 0; k < 3; ++k) {
                        color.at(k) *= uniforms.glow_first[0];
                    }
                    const float luma = std::max(color[0], std::max(color[1], color[2]));
                    const float feedback = std::max(
                        smooth(uniforms.glow[2], uniforms.glow[2] + uniforms.glow[3], luma),
                        uniforms.glow[1]);
                    for (std::size_t k = 0; k < 3; ++k) {
                        color.at(k) = std::min(color.at(k) * feedback, cap);
                    }
                }
                color[3] = 1.0F;
                const std::size_t at = ((std::size_t{y} * width) + x) * 4;
                for (std::size_t k = 0; k < 4; ++k) {
                    out.pixels[at + k] = detail::round_half(color.at(k));
                }
            }
        }
        return out;
    };

    const std::array<std::array<std::uint32_t, 4>, 7> cases{{
        {32, 32, 16, 16},
        {20, 12, 10, 6},
        {10, 10, 5, 5},
        {14, 18, 7, 9},
        {2, 6, 1, 3},
        {6, 2, 3, 1},
        {11, 13, 5, 6},
    }};
    for (const auto& [sw, sh, tw, th] : cases) {
        CAPTURE(sw);
        CAPTURE(sh);
        CAPTURE(tw);
        CAPTURE(th);
        detail::HdrImage src{
            .width = sw, .height = sh, .pixels = std::vector<float>(std::size_t{sw} * sh * 4)};
        for (std::uint32_t y = 0; y < sh; ++y) {
            for (std::uint32_t x = 0; x < sw; ++x) {
                const bool border = x == 0 || y == 0 || x + 1 == sw || y + 1 == sh;
                const bool spike = (x == 0 && y == 0) || (x + 1 == sw && y + 1 == sh) ||
                                   (x == sw / 2 && y == sh / 2);
                const std::size_t at = ((std::size_t{y} * sw) + x) * 4;
                const float pattern = static_cast<float>((x * 3 + y * 7) % 11) * 0.25F;
                src.pixels[at] = spike ? 12.0F : (border ? 3.5F : pattern);
                src.pixels[at + 1] = spike ? 5.0F : (border ? 1.25F : pattern * 0.7F);
                src.pixels[at + 2] = spike ? 8.0F : (border ? 0.5F : pattern * 0.4F);
                src.pixels[at + 3] = 1.0F;
            }
        }
        for (const bool first : {true, false}) {
            for (const bool auto_exp : {false, true}) {
                CAPTURE(first);
                CAPTURE(auto_exp);
                const PostProcess post{.glow = true,
                                       .glow_strength = 1.2F,
                                       .glow_bloom = 0.1F,
                                       .glow_hdr_threshold = 0.8F,
                                       .glow_hdr_scale = 2.0F,
                                       .glow_hdr_luminance_cap = 10.0F,
                                       .auto_exposure = auto_exp,
                                       .auto_exposure_scale = 0.5F};
                const detail::ForwardPass kind =
                    first ? detail::ForwardPass::GlowFirst : detail::ForwardPass::GlowNext;
                const detail::ForwardPostUniforms h_uni =
                    detail::forward_post_uniforms(post, kind, tw, th, sw, sh, 0, 0, true);
                const detail::ForwardPostUniforms v_uni =
                    detail::forward_post_uniforms(post, kind, tw, th, sw, sh, 0, 0, false);
                const float lum = auto_exp ? 2.0F : 1.0F;
                detail::HdrImage mid;
                detail::HdrImage out;
                detail::run_forward_glow_pass(h_uni, src, mid, lum);
                REQUIRE(mid.width == tw);
                REQUIRE(mid.height == th);
                detail::run_forward_glow_pass(v_uni, mid, out, lum);
                REQUIRE(out.width == tw);
                REQUIRE(out.height == th);
                for (const float value : mid.pixels) {
                    CHECK(std::isfinite(value));
                }
                for (const float value : out.pixels) {
                    CHECK(std::isfinite(value));
                }
                const detail::HdrImage expected = ref_2d(v_uni, src, lum);
                float worst = 0.0F;
                for (std::size_t i = 0; i < expected.pixels.size(); ++i) {
                    const float tol = std::max(0.01F, std::abs(expected.pixels[i]) * 0.01F);
                    const float err = std::abs(out.pixels[i] - expected.pixels[i]);
                    worst = std::max(worst, err);
                    CHECK(err <= tol);
                }
                CAPTURE(worst);
                if (!first && auto_exp) {
                    const PostProcess no_exp_post{.glow = true,
                                                  .glow_strength = 1.2F,
                                                  .glow_bloom = 0.1F,
                                                  .glow_hdr_threshold = 0.8F,
                                                  .glow_hdr_scale = 2.0F,
                                                  .glow_hdr_luminance_cap = 10.0F,
                                                  .auto_exposure = false,
                                                  .auto_exposure_scale = 0.5F};
                    const detail::ForwardPostUniforms no_exp_h = detail::forward_post_uniforms(
                        no_exp_post, kind, tw, th, sw, sh, 0, 0, true);
                    const detail::ForwardPostUniforms no_exp_v = detail::forward_post_uniforms(
                        no_exp_post, kind, tw, th, sw, sh, 0, 0, false);
                    detail::HdrImage no_exp_mid;
                    detail::HdrImage no_exp_out;
                    detail::run_forward_glow_pass(no_exp_h, src, no_exp_mid, 1.0F);
                    detail::run_forward_glow_pass(no_exp_v, no_exp_mid, no_exp_out, 1.0F);
                    CHECK(out.pixels == no_exp_out.pixels);
                }
            }
        }
    }
}

TEST_CASE("separable glow preserves chromatic precision on extreme HDR patches and dark pixels") {
    constexpr std::array<float, 5> kWeights{0.2024F, 0.1790F, 0.1240F, 0.0672F, 0.0285F};
    constexpr std::array<int, 9> kTaps{0, 1, 2, 3, -1, -2, -3, 4, -4};
    const auto kernel = [&](int offset) {
        return kWeights.at(static_cast<std::size_t>(std::abs(offset)));
    };
    const auto smooth = [](float low, float high, float x) {
        const float t = std::clamp((x - low) / (high - low), 0.0F, 1.0F);
        return t * t * (3.0F - (2.0F * t));
    };
    const auto ref_2d_exact = [&](const detail::ForwardPostUniforms& uni,
                                  const detail::HdrImage& src) {
        const auto tw = static_cast<std::uint32_t>(uni.target[0]);
        const auto th = static_cast<std::uint32_t>(uni.target[1]);
        const float cap = uni.glow_first[1];
        const float scale = 1.0F / std::max(cap, 6.0F);
        const auto luma_w = [&](const std::array<double, 3>& c) {
            return (c[0] * 0.299 + c[1] * 0.587 + c[2] * 0.114) * static_cast<double>(scale);
        };
        const auto load = [&](int x, int y) {
            const auto col =
                static_cast<std::size_t>(std::clamp(x, 0, static_cast<int>(src.width) - 1));
            const auto row =
                static_cast<std::size_t>(std::clamp(y, 0, static_cast<int>(src.height) - 1));
            const std::size_t at = ((row * src.width) + col) * 4;
            return std::array<double, 3>{src.pixels[at], src.pixels[at + 1], src.pixels[at + 2]};
        };
        detail::HdrImage out{
            .width = tw, .height = th, .pixels = std::vector<float>(std::size_t{tw} * th * 4)};
        for (std::uint32_t y = 0; y < th; ++y) {
            for (std::uint32_t x = 0; x < tw; ++x) {
                std::array<double, 3> sum{};
                for (const int dy : kTaps) {
                    const double wy = kernel(dy);
                    const int sy = static_cast<int>(y) + dy;
                    for (const int dx : kTaps) {
                        const double wx = kernel(dx);
                        const int sx = static_cast<int>(x) + dx;
                        const auto s = load(sx, sy);
                        const double inv = 1.0 / (1.0 + luma_w(s));
                        for (std::size_t c = 0; c < 3; ++c) {
                            sum.at(c) += s.at(c) * inv * wx * wy;
                        }
                    }
                }
                const double denom = 1.0 - luma_w(sum);
                std::array<float, 3> rgb{};
                for (std::size_t c = 0; c < 3; ++c) {
                    rgb.at(c) =
                        static_cast<float>(sum.at(c) / denom) * uni.glow[0] * uni.glow_first[0];
                }
                const float brightest = std::max(rgb[0], std::max(rgb[1], rgb[2]));
                const float feedback = std::max(
                    smooth(uni.glow[2], uni.glow[2] + uni.glow[3], brightest), uni.glow[1]);
                const std::size_t at = ((std::size_t{y} * tw) + x) * 4;
                for (std::size_t c = 0; c < 3; ++c) {
                    out.pixels[at + c] = std::min(rgb.at(c) * feedback, cap);
                }
                out.pixels[at + 3] = 1.0F;
            }
        }
        return out;
    };
    const auto make_image = [](std::uint32_t w, std::uint32_t h, const std::array<float, 3>& fill) {
        detail::HdrImage img{
            .width = w, .height = h, .pixels = std::vector<float>(std::size_t{w} * h * 4)};
        for (std::size_t p = 0; p < std::size_t{w} * h; ++p) {
            img.pixels[p * 4] = fill[0];
            img.pixels[p * 4 + 1] = fill[1];
            img.pixels[p * 4 + 2] = fill[2];
            img.pixels[p * 4 + 3] = 1.0F;
        }
        return img;
    };
    constexpr std::uint32_t kSize = 12;
    const PostProcess post{.glow = true,
                           .glow_strength = 1.0F,
                           .glow_bloom = 0.0F,
                           .glow_hdr_threshold = 1.0F,
                           .glow_hdr_scale = 2.0F,
                           .glow_hdr_luminance_cap = 12.0F,
                           .auto_exposure = false};
    const detail::ForwardPostUniforms h_uni = detail::forward_post_uniforms(
        post, detail::ForwardPass::GlowFirst, kSize, kSize, kSize, kSize, 0, 0, true);
    const detail::ForwardPostUniforms v_uni = detail::forward_post_uniforms(
        post, detail::ForwardPass::GlowFirst, kSize, kSize, kSize, kSize, 0, 0, false);

    detail::HdrImage spike = make_image(kSize, kSize, {0.0F, 0.0F, 0.0F});
    const std::size_t center = ((std::size_t{kSize / 2} * kSize) + (kSize / 2)) * 4;
    spike.pixels[center] = 65504.0F;
    spike.pixels[center + 1] = 1.0F;
    spike.pixels[center + 2] = 1.0F;

    const std::array<std::pair<const char*, detail::HdrImage>, 5> cases{{
        {"red_patch", make_image(kSize, kSize, {65504.0F, 1.0F, 1.0F})},
        {"green_patch", make_image(kSize, kSize, {1.0F, 65504.0F, 1.0F})},
        {"isolated_spike", spike},
        {"black", make_image(kSize, kSize, {0.0F, 0.0F, 0.0F})},
        {"near_black", make_image(kSize, kSize, {1e-4F, 2e-4F, 3e-4F})},
    }};
    for (const auto& [name, src] : cases) {
        CAPTURE(name);
        detail::HdrImage mid;
        detail::HdrImage out;
        detail::run_forward_glow_pass(h_uni, src, mid, 1.0F);
        detail::run_forward_glow_pass(v_uni, mid, out, 1.0F);
        for (const float v : mid.pixels) {
            CHECK(std::isfinite(v));
        }
        for (const float v : out.pixels) {
            CHECK(std::isfinite(v));
        }
        const detail::HdrImage exact = ref_2d_exact(v_uni, src);
        float max_err = 0.0F;
        for (std::size_t i = 0; i < exact.pixels.size(); ++i) {
            const float err = std::abs(out.pixels[i] - exact.pixels[i]);
            const float tol = std::max(1e-3F, std::abs(exact.pixels[i]) * 0.01F);
            max_err = std::max(max_err, err);
            CHECK(err <= tol);
        }
        CAPTURE(max_err);
        for (std::size_t p = 0; p < std::size_t{kSize} * kSize; ++p) {
            CHECK(out.pixels[p * 4 + 3] == 1.0F);
        }
    }
}

TEST_CASE("separable glow centers collapsed singleton axes with analytic values") {
    constexpr double kS = 0.2024 + 2.0 * (0.1790 + 0.1240 + 0.0672 + 0.0285);
    constexpr double kS2 = kS * kS;
    const auto make_stripe = [](std::uint32_t w, std::uint32_t h, bool along_x,
                                std::span<const float> vals) {
        detail::HdrImage img{
            .width = w, .height = h, .pixels = std::vector<float>(std::size_t{w} * h * 4)};
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const float v = vals[along_x ? x : y];
                const std::size_t at = ((std::size_t{y} * w) + x) * 4;
                img.pixels[at] = v;
                img.pixels[at + 1] = v;
                img.pixels[at + 2] = v;
                img.pixels[at + 3] = 1.0F;
            }
        }
        return img;
    };
    const PostProcess post{.glow = true,
                           .glow_strength = 1.0F,
                           .glow_bloom = 1.0F,
                           .glow_hdr_threshold = 0.0F,
                           .glow_hdr_scale = 1.0F,
                           .glow_hdr_luminance_cap = 12.0F,
                           .auto_exposure = false};
    const auto run_pair = [&](detail::ForwardPass kind, const detail::HdrImage& src,
                              std::uint32_t tw, std::uint32_t th) {
        const detail::ForwardPostUniforms h_uni =
            detail::forward_post_uniforms(post, kind, tw, th, src.width, src.height, 0, 0, true);
        const detail::ForwardPostUniforms v_uni =
            detail::forward_post_uniforms(post, kind, tw, th, src.width, src.height, 0, 0, false);
        detail::HdrImage mid;
        detail::HdrImage out;
        detail::run_forward_glow_pass(h_uni, src, mid, 1.0F);
        detail::run_forward_glow_pass(v_uni, mid, out, 1.0F);
        return out;
    };

    const std::array<float, 2> two{0.0F, 1.0F};
    const std::array<float, 3> three{0.0F, 1.0F, 2.0F};
    const auto expected_first = [&](double val) {
        const double inv = 1.0 / (1.0 + (val / 12.0));
        return static_cast<float>((kS2 * val * inv) / ((kS2 * inv) + (1.0 - kS2)));
    };
    const auto check_all = [&](const detail::HdrImage& out, float expected) {
        REQUIRE(out.width * out.height == 3U);
        for (std::size_t p = 0; p < 3; ++p) {
            CHECK(out.pixels[p * 4] == doctest::Approx(expected).epsilon(1e-3));
            CHECK(out.pixels[p * 4 + 1] == doctest::Approx(expected).epsilon(1e-3));
            CHECK(out.pixels[p * 4 + 2] == doctest::Approx(expected).epsilon(1e-3));
            CHECK(out.pixels[p * 4 + 3] == 1.0F);
        }
    };

    check_all(run_pair(detail::ForwardPass::GlowNext, make_stripe(2, 6, true, two), 1, 3),
              static_cast<float>(0.5 * kS2));
    check_all(run_pair(detail::ForwardPass::GlowNext, make_stripe(6, 2, false, two), 3, 1),
              static_cast<float>(0.5 * kS2));
    check_all(run_pair(detail::ForwardPass::GlowFirst, make_stripe(2, 6, true, two), 1, 3),
              expected_first(0.5));
    check_all(run_pair(detail::ForwardPass::GlowFirst, make_stripe(6, 2, false, two), 3, 1),
              expected_first(0.5));

    check_all(run_pair(detail::ForwardPass::GlowNext, make_stripe(3, 6, true, three), 1, 3),
              static_cast<float>(1.0 * kS2));
    check_all(run_pair(detail::ForwardPass::GlowNext, make_stripe(6, 3, false, three), 3, 1),
              static_cast<float>(1.0 * kS2));
    check_all(run_pair(detail::ForwardPass::GlowFirst, make_stripe(3, 6, true, three), 1, 3),
              expected_first(1.0));
    check_all(run_pair(detail::ForwardPass::GlowFirst, make_stripe(6, 3, false, three), 3, 1),
              expected_first(1.0));
}

TEST_CASE("GPUs match software separable glow across even and odd frame sizes") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    const auto software = render::create_software_device();
    const PostProcess post{.glow = true,
                           .glow_intensity = 1.0F,
                           .glow_levels = {1.0F, 0.5F, 0.25F, 0.0F, 0.0F, 0.0F, 0.0F},
                           .glow_strength = 1.2F,
                           .glow_bloom = 0.1F,
                           .glow_hdr_threshold = 0.6F};
    const PostProcess no_glow{.glow = false};
    const render::Color clear{0.05F, 0.1F, 0.15F, 1.0F};
    const std::array<std::pair<std::uint32_t, std::uint32_t>, 7> sizes{
        {{32, 32}, {20, 12}, {10, 10}, {14, 18}, {2, 6}, {6, 2}, {11, 13}}};
    for (const auto& [w, h] : sizes) {
        CAPTURE(w);
        CAPTURE(h);
        const Image expected = draw_size(*software, post, kBright, clear, w, h);
        const Image actual = draw_size(*gpu, post, kBright, clear, w, h);
        CHECK(difference(actual, expected) <= 3);
    }

    const Material3D asymmetric{.albedo = {0.0F, 0.0F, 0.0F, 1.0F},
                                .emission = {1.0F, 0.45F, 0.15F},
                                .emission_energy = 1.6F};
    const Image asym_sw =
        draw_size(*software, post, asymmetric, {0.08F, 0.12F, 0.18F, 1.0F}, 32, 32);
    const Image asym_gpu = draw_size(*gpu, post, asymmetric, {0.08F, 0.12F, 0.18F, 1.0F}, 32, 32);
    CHECK(difference(asym_gpu, asym_sw) <= 3);

    const Image off_sw = draw_size(*software, no_glow, kBright, {0.05F, 0.1F, 0.15F, 1.0F}, 32, 32);
    const Image on_sw = draw_size(*software, post, kBright, {0.05F, 0.1F, 0.15F, 1.0F}, 32, 32);
    const Image on_gpu = draw_size(*gpu, post, kBright, {0.05F, 0.1F, 0.15F, 1.0F}, 32, 32);
    CHECK(pixel(on_sw, 4, 4)[0] > pixel(off_sw, 4, 4)[0]);
    CHECK(pixel(on_gpu, 4, 4)[0] > pixel(off_sw, 4, 4)[0]);

    PostProcess exposed = post;
    exposed.auto_exposure = true;
    exposed.auto_exposure_scale = 0.5F;
    const Image exp_sw = draw_size(*software, exposed, kBright, clear, 32, 32);
    const Image exp_gpu = draw_size(*gpu, exposed, kBright, clear, 32, 32);
    CHECK(difference(exp_gpu, exp_sw) <= 3);

    const auto draw_patch = [&](RenderDevice& device, const PostProcess& p) {
        constexpr std::uint32_t kW = 37;
        constexpr std::uint32_t kH = 23;
        auto target = device.create_texture({.width = kW, .height = kH, .render_target = true});
        REQUIRE(target.ok());
        const auto corner = [](float x, float y) {
            return Vertex3D{.position = {x, y, 0.0F},
                            .normal = {0.0F, 0.0F, 1.0F},
                            .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                            .uv = {0.5F, 0.5F}};
        };
        const std::vector<Vertex3D> verts{corner(-0.75F, 0.55F), corner(-0.25F, 0.55F),
                                          corner(-0.25F, 0.1F),  corner(-0.75F, 0.55F),
                                          corner(-0.25F, 0.1F),  corner(-0.75F, 0.1F)};
        auto mesh = device.create_mesh(verts, {});
        REQUIRE(mesh.ok());
        render::Scene3D scene;
        scene.method = RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::orthogonal(2.0F, static_cast<float>(kW) / kH, 0.1F, 10.0F);
        scene.post = p;
        REQUIRE(device
                    .begin_frame({.target = target.value(),
                                  .clear = {0.05F, 0.08F, 0.12F, 1.0F},
                                  .scene = scene})
                    .ok());
        constexpr std::array<float, 16> kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const Material3D patch{.albedo = {0.0F, 0.0F, 0.0F, 1.0F},
                               .emission = {0.9F, 0.75F, 0.6F},
                               .emission_energy = 0.85F};
        REQUIRE(device.draw_mesh(mesh.value(), kIdentity, patch).ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(mesh.value());
        device.destroy_texture(target.value());
        return image.value();
    };
    const Image patch_off_sw = draw_patch(*software, no_glow);
    const Image patch_on_sw = draw_patch(*software, post);
    const Image patch_off_gpu = draw_patch(*gpu, no_glow);
    const Image patch_on_gpu = draw_patch(*gpu, post);
    CHECK(difference(patch_off_gpu, patch_off_sw) <= 3);
    CHECK(difference(patch_on_gpu, patch_on_sw) <= 3);
    const auto interior_sw = pixel(patch_on_sw, 11, 7);
    const auto interior_gpu = pixel(patch_on_gpu, 11, 7);
    CHECK(interior_sw[0] < 250);
    CHECK(interior_gpu[0] < 250);
    CHECK(interior_sw[1] < 250);
    CHECK(interior_gpu[1] < 250);
    CHECK(pixel(patch_on_gpu, 18, 7)[0] > pixel(patch_off_gpu, 18, 7)[0]);
    CHECK(pixel(patch_on_gpu, 18, 7)[1] > pixel(patch_off_gpu, 18, 7)[1]);
}
