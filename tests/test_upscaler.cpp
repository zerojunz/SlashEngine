#include "../engine/render/src/fsr_shaders.hpp"
#include "devices.hpp"

#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/render/upscaler.hpp"
#ifndef __EMSCRIPTEN__
#include "slash/shader_compiler/shader_compiler.hpp"
#endif

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

using slash::render::Filter;
using slash::render::Frame;
using slash::render::Image;
using slash::render::RenderDevice;
using slash::render::Scaling;
using slash::render::TextureId;
using slash::render::UpscaleSize;
using slash::render::Vertex2D;

namespace {

std::vector<Vertex2D> rect(float width, float height) {
    const Vertex2D top_left{.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F};
    const Vertex2D top_right{.x = width, .y = 0.0F, .u = 1.0F, .v = 0.0F};
    const Vertex2D bottom_left{.x = 0.0F, .y = height, .u = 0.0F, .v = 1.0F};
    const Vertex2D bottom_right{.x = width, .y = height, .u = 1.0F, .v = 1.0F};
    return {top_left, top_right, bottom_left, top_right, bottom_right, bottom_left};
}

constexpr std::uint32_t kSize = 8;
std::vector<std::uint8_t> picture() {
    std::vector<std::uint8_t> pixels;
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            std::array<std::uint8_t, 4> rgba{30, 40, 50, 255};
            if (static_cast<float>(x) + (static_cast<float>(y) * 0.5F) >= 4.5F) {
                rgba = {220, 200, 180, 255};
            }
            if (x == 6 && y == 1) {
                rgba = {0, 255, 0, 255};
            }
            pixels.insert(pixels.end(), rgba.begin(), rgba.end());
        }
    }
    return pixels;
}

using Rgb = std::array<float, 3>;

struct Reference {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<Rgb> pixels;

    [[nodiscard]] Rgb at(int x, int y) const {
        x = std::clamp(x, 0, static_cast<int>(width) - 1);
        y = std::clamp(y, 0, static_cast<int>(height) - 1);
        return pixels[(static_cast<std::size_t>(y) * width) + static_cast<std::size_t>(x)];
    }
};

float rcp_lo(float a) {
    return std::bit_cast<float>(0x7ef07ebbU - std::bit_cast<std::uint32_t>(a));
}
float rsq_lo(float a) {
    return std::bit_cast<float>(0x5f347d74U - (std::bit_cast<std::uint32_t>(a) >> 1U));
}
float rcp_med(float a) {
    const float b = std::bit_cast<float>(0x7ef19fffU - std::bit_cast<std::uint32_t>(a));
    return b * (-b * a + 2.0F);
}
float luma(const Rgb& c) {
    return c[2] * 0.5F + (c[0] * 0.5F + c[1]);
}

void easu_set(float& dir_x_sum, float& dir_y_sum, float& len, float w, float la, float lb, float lc,
              float ld, float le) {
    float len_x = rcp_lo(std::max(std::abs(ld - lc), std::abs(lc - lb)));
    const float dir_x = ld - lb;
    dir_x_sum += dir_x * w;
    len_x = std::clamp(std::abs(dir_x) * len_x, 0.0F, 1.0F);
    len += len_x * len_x * w;
    float len_y = rcp_lo(std::max(std::abs(le - lc), std::abs(lc - la)));
    const float dir_y = le - la;
    dir_y_sum += dir_y * w;
    len_y = std::clamp(std::abs(dir_y) * len_y, 0.0F, 1.0F);
    len += len_y * len_y * w;
}

void easu_tap(Rgb& color, float& weight, float off_x, float off_y, float dir_x, float dir_y,
              float len_x, float len_y, float lob, float clp, const Rgb& c) {
    const float vx = ((off_x * dir_x) + (off_y * dir_y)) * len_x;
    const float vy = ((off_x * -dir_y) + (off_y * dir_x)) * len_y;
    const float d2 = std::min((vx * vx) + (vy * vy), clp);
    float wb = (2.0F / 5.0F) * d2 - 1.0F;
    float wa = lob * d2 - 1.0F;
    wb *= wb;
    wa *= wa;
    wb = (25.0F / 16.0F) * wb - (25.0F / 16.0F - 1.0F);
    const float w = wb * wa;
    for (std::size_t i = 0; i < 3; ++i) {
        color[i] += c[i] * w;
    }
    weight += w;
}

Rgb easu(const Reference& in, std::uint32_t out_width, std::uint32_t out_height, int ox, int oy) {
    const float px = ((static_cast<float>(ox) + 0.5F) * static_cast<float>(in.width) /
                      static_cast<float>(out_width)) -
                     0.5F;
    const float py = ((static_cast<float>(oy) + 0.5F) * static_cast<float>(in.height) /
                      static_cast<float>(out_height)) -
                     0.5F;
    const float fx = std::floor(px);
    const float fy = std::floor(py);
    const float ppx = px - fx;
    const float ppy = py - fy;
    const int x = static_cast<int>(fx);
    const int y = static_cast<int>(fy);
    const Rgb b = in.at(x, y - 1);
    const Rgb c = in.at(x + 1, y - 1);
    const Rgb e = in.at(x - 1, y);
    const Rgb f = in.at(x, y);
    const Rgb g = in.at(x + 1, y);
    const Rgb h = in.at(x + 2, y);
    const Rgb i = in.at(x - 1, y + 1);
    const Rgb j = in.at(x, y + 1);
    const Rgb k = in.at(x + 1, y + 1);
    const Rgb l = in.at(x + 2, y + 1);
    const Rgb n = in.at(x, y + 2);
    const Rgb o = in.at(x + 1, y + 2);
    float dir_x = 0.0F;
    float dir_y = 0.0F;
    float len = 0.0F;
    easu_set(dir_x, dir_y, len, (1.0F - ppx) * (1.0F - ppy), luma(b), luma(e), luma(f), luma(g),
             luma(j));
    easu_set(dir_x, dir_y, len, ppx * (1.0F - ppy), luma(c), luma(f), luma(g), luma(h), luma(k));
    easu_set(dir_x, dir_y, len, (1.0F - ppx) * ppy, luma(f), luma(i), luma(j), luma(k), luma(n));
    easu_set(dir_x, dir_y, len, ppx * ppy, luma(g), luma(j), luma(k), luma(l), luma(o));
    float dir_r = (dir_x * dir_x) + (dir_y * dir_y);
    const bool zero = dir_r < 1.0F / 32768.0F;
    dir_r = zero ? 1.0F : rsq_lo(dir_r);
    dir_x = zero ? 1.0F : dir_x;
    dir_x *= dir_r;
    dir_y *= dir_r;
    len = len * 0.5F;
    len *= len;
    const float stretch =
        ((dir_x * dir_x) + (dir_y * dir_y)) * rcp_lo(std::max(std::abs(dir_x), std::abs(dir_y)));
    const float len_x = 1.0F + (stretch - 1.0F) * len;
    const float len_y = 1.0F - 0.5F * len;
    const float lob = 0.5F + ((1.0F / 4.0F - 0.04F) - 0.5F) * len;
    const float clp = rcp_lo(lob);
    Rgb color{};
    float weight = 0.0F;
    const auto tap = [&](float dx, float dy, const Rgb& texel) {
        easu_tap(color, weight, dx - ppx, dy - ppy, dir_x, dir_y, len_x, len_y, lob, clp, texel);
    };
    tap(0, -1, b);
    tap(1, -1, c);
    tap(-1, 1, i);
    tap(0, 1, j);
    tap(0, 0, f);
    tap(-1, 0, e);
    tap(1, 1, k);
    tap(2, 1, l);
    tap(2, 0, h);
    tap(1, 0, g);
    tap(1, 2, o);
    tap(0, 2, n);
    Rgb out{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const float lo = std::min({f[ch], g[ch], j[ch], k[ch]});
        const float hi = std::max({f[ch], g[ch], j[ch], k[ch]});
        out[ch] = std::min(hi, std::max(lo, color[ch] * (1.0F / weight)));
    }
    return out;
}

Rgb rcas(const Reference& in, int x, int y, float sharpness) {
    const Rgb b = in.at(x, y - 1);
    const Rgb d = in.at(x - 1, y);
    const Rgb e = in.at(x, y);
    const Rgb f = in.at(x + 1, y);
    const Rgb h = in.at(x, y + 1);
    float lobe = -1.0F;
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const float mn4 = std::min({b[ch], d[ch], f[ch], h[ch]});
        const float mx4 = std::max({b[ch], d[ch], f[ch], h[ch]});
        const float hit_min = std::min(mn4, e[ch]) / (4.0F * mx4);
        const float hit_max = (1.0F - std::max(mx4, e[ch])) / (4.0F * mn4 - 4.0F);
        float channel = std::max(-hit_min, hit_max);
        if (std::isnan(hit_min)) {
            channel = hit_max;
        } else if (std::isnan(hit_max)) {
            channel = -hit_min;
        }
        lobe = std::max(lobe, channel);
    }
    lobe = std::max(-(0.25F - (1.0F / 16.0F)), std::min(lobe, 0.0F)) * sharpness;
    const float rcp_l = rcp_med(4.0F * lobe + 1.0F);
    Rgb out{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        out[ch] = (lobe * b[ch] + lobe * d[ch] + lobe * h[ch] + lobe * f[ch] + e[ch]) * rcp_l;
    }
    return out;
}

float to_unorm(float value) {
    return std::round(std::clamp(value, 0.0F, 1.0F) * 255.0F) / 255.0F;
}

Reference fsr_reference(std::uint32_t out_size, float sharpness_stops) {
    Reference in{.width = kSize, .height = kSize, .pixels = {}};
    const std::vector<std::uint8_t> pixels = picture();
    for (std::size_t p = 0; p < pixels.size(); p += 4) {
        in.pixels.push_back({static_cast<float>(pixels[p]) / 255.0F,
                             static_cast<float>(pixels[p + 1]) / 255.0F,
                             static_cast<float>(pixels[p + 2]) / 255.0F});
    }
    Reference scaled{.width = out_size, .height = out_size, .pixels = {}};
    for (int y = 0; y < static_cast<int>(out_size); ++y) {
        for (int x = 0; x < static_cast<int>(out_size); ++x) {
            Rgb c = easu(in, out_size, out_size, x, y);
            for (float& channel : c) {
                channel = to_unorm(channel);
            }
            scaled.pixels.push_back(c);
        }
    }
    Reference out{.width = out_size, .height = out_size, .pixels = {}};
    const float sharpness = std::exp2(-sharpness_stops);
    for (int y = 0; y < static_cast<int>(out_size); ++y) {
        for (int x = 0; x < static_cast<int>(out_size); ++x) {
            out.pixels.push_back(rcas(scaled, x, y, sharpness));
        }
    }
    return out;
}

Image upscale(RenderDevice& device, std::string_view name, std::uint32_t out_size,
              const Scaling& scaling) {
    auto upscaler = slash::render::find_upscaler(name);
    REQUIRE(upscaler.has_value());
    std::unique_ptr<slash::render::Upscaler> made = upscaler->make();
    const UpscaleSize size{.render_width = kSize,
                           .render_height = kSize,
                           .output_width = out_size,
                           .output_height = out_size};
    auto input = made->input(device, size);
    REQUIRE(input.ok());
    auto source = device.create_texture(
        {.width = kSize, .height = kSize, .filter = Filter::Nearest, .render_target = false},
        picture());
    REQUIRE(source.ok());
    Frame frame;
    frame.target = input.value();
    REQUIRE(device.begin_frame(frame).ok());
    REQUIRE(device.draw(source.value(), rect(kSize, kSize)).ok());
    REQUIRE(device.end_frame().ok());
    auto drawn = made->upscale(device, size, scaling);
    REQUIRE(drawn.ok());
    auto target = device.create_texture(
        {.width = out_size, .height = out_size, .filter = Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    frame.target = target.value();
    REQUIRE(device.begin_frame(frame).ok());
    REQUIRE(device
                .draw(drawn.value().texture,
                      rect(static_cast<float>(out_size), static_cast<float>(out_size)),
                      drawn.value().material)
                .ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    made->release(device);
    device.destroy_texture(source.value());
    device.destroy_texture(target.value());
    return std::move(image).value();
}

int largest_difference(const Image& image, const Reference& reference) {
    int largest = 0;
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const Rgb want = reference.at(static_cast<int>(x), static_cast<int>(y));
            for (std::size_t ch = 0; ch < 3; ++ch) {
                const int got = image.pixels[((std::size_t{y} * image.width + x) * 4) + ch];
                const int expected = static_cast<int>(std::lround(want[ch] * 255.0F));
                largest = std::max(largest, std::abs(got - expected));
            }
        }
    }
    return largest;
}

}

TEST_CASE("upscalers are built in or added by name, and temporal ones are refused for now") {
    slash::render::clear_added_upscalers();
    CHECK(slash::render::upscaler_names() ==
          std::vector<std::string>{"bilinear", "fsr", "metalfx_spatial"});
    CHECK(slash::render::find_upscaler("fsr").has_value());
    CHECK_FALSE(slash::render::find_upscaler("dlss").has_value());

    struct Copy final : slash::render::Upscaler {
        slash::Result<TextureId> input(RenderDevice& /*device*/,
                                       const UpscaleSize& /*size*/) override {
            return TextureId::None;
        }
        slash::Result<slash::render::UpscaleDraw> upscale(RenderDevice& /*device*/,
                                                          const UpscaleSize& /*size*/,
                                                          const Scaling& /*scaling*/) override {
            return slash::render::UpscaleDraw{};
        }
        void release(RenderDevice& /*device*/) override {}
    };
    const auto make = [] {
        return std::unique_ptr<slash::render::Upscaler>(std::make_unique<Copy>());
    };
    auto temporal = slash::render::add_upscaler(
        {.name = "dlss", .temporal = true, .supports = {}, .make = make, .make_temporal = {}});
    REQUIRE_FALSE(temporal.ok());
    CHECK(temporal.error().message ==
          "upscaler dlss makes nothing: a temporal upscaler needs make_temporal");
    CHECK_FALSE(
        slash::render::add_upscaler(
            {.name = "fsr", .temporal = false, .supports = {}, .make = make, .make_temporal = {}})
            .ok());
    CHECK_FALSE(slash::render::add_upscaler({.name = "Bad Name",
                                             .temporal = false,
                                             .supports = {},
                                             .make = make,
                                             .make_temporal = {}})
                    .ok());
    REQUIRE(slash::render::add_upscaler({.name = "vendor",
                                         .temporal = false,
                                         .supports =
                                             [](const RenderDevice& device) {
                                                 return device.backend() ==
                                                        slash::render::Backend::Null;
                                             },
                                         .make = make,
                                         .make_temporal = {}})
                .ok());
    CHECK(slash::render::upscaler_names() ==
          std::vector<std::string>{"bilinear", "fsr", "metalfx_spatial", "vendor"});

    const auto null = slash::render::create_null_device();
    const auto software = slash::render::create_software_device();
    const auto choose = [&](const Scaling& scaling, const RenderDevice& device) {
        return slash::render::choose_upscaler(scaling, device);
    };
    CHECK(choose({}, *null).empty());
    CHECK(choose({.mode = "bilinear", .scale = 0.5F, .fsr_sharpness = 0.2F, .upscaler = {}},
                 *null) == "bilinear");
    CHECK(choose({.mode = "fsr", .scale = 1.0F, .fsr_sharpness = 0.2F, .upscaler = {}}, *null) ==
          "fsr");
    CHECK(choose({.mode = "fsr", .scale = 1.5F, .fsr_sharpness = 0.2F, .upscaler = {}}, *null) ==
          "bilinear");
    const Scaling vendor{.mode = "fsr", .scale = 0.5F, .fsr_sharpness = 0.2F, .upscaler = "vendor"};
    CHECK(choose(vendor, *null) == "vendor");
    CHECK(choose(vendor, *software) == "fsr");
    slash::render::clear_added_upscalers();

    CHECK(slash::render::render_size(1280, 0.5F) == 640);
    CHECK(slash::render::render_size(1281, 0.77F) == 986);
    CHECK(slash::render::render_size(3, 0.25F) == 1);
    CHECK(slash::render::render_size(10000, 2.0F) == slash::render::kMaxTextureSize);
    CHECK(slash::render::scaling_mode_problem("fsr").empty());
    CHECK(slash::render::scaling_mode_problem("fsr2").empty());
    CHECK(slash::render::scaling_mode_problem("fsr3").empty());
    CHECK(slash::render::scaling_mode_problem("metalfx_spatial").empty());
    CHECK(slash::render::scaling_mode_problem("metalfx_temporal").empty());
    CHECK(slash::render::scaling_mode_problem("fsr1") ==
          "unknown scaling mode fsr1; expected bilinear, fsr, fsr2, fsr3, metalfx_spatial or "
          "metalfx_temporal (did you mean fsr?)");

    const Scaling fsr2{.mode = "fsr2", .scale = 0.5F, .fsr_sharpness = 0.2F, .upscaler = {}};
    using slash::render::RenderMethod;
    CHECK(slash::render::uses_fsr2(fsr2, RenderMethod::ForwardPlus, *software));
    CHECK(slash::render::uses_fsr2(fsr2, RenderMethod::ForwardPlus, *null));
    CHECK_FALSE(slash::render::uses_fsr2(fsr2, RenderMethod::Compatibility, *software));
    CHECK_FALSE(slash::render::uses_fsr2(
        {.mode = "fsr2", .scale = 1.0F, .fsr_sharpness = 0.2F, .upscaler = {}},
        RenderMethod::ForwardPlus, *software));
    CHECK_FALSE(slash::render::uses_fsr2(
        {.mode = "fsr", .scale = 0.5F, .fsr_sharpness = 0.2F, .upscaler = {}},
        RenderMethod::ForwardPlus, *software));
    CHECK(choose(fsr2, *software) == "bilinear");
    CHECK(choose({.mode = "fsr2", .scale = 1.0F, .fsr_sharpness = 0.2F, .upscaler = {}}, *software)
              .empty());
}

namespace {

class MetalFxDevice final : public RenderDevice {
public:
    explicit MetalFxDevice(slash::render::MetalFxSupport support)
        : null_(slash::render::create_null_device()), support_(support) {}

    [[nodiscard]] slash::render::Backend backend() const override {
        return slash::render::Backend::Metal;
    }
    [[nodiscard]] bool supports(slash::render::TextureFormat format) const override {
        return null_->supports(format);
    }
    slash::Result<TextureId> create_texture(const slash::render::TextureDesc& desc,
                                            std::span<const std::uint8_t> texels) override {
        return null_->create_texture(desc, texels);
    }
    slash::Result<void> update_texture(TextureId texture,
                                       std::span<const std::uint8_t> texels) override {
        return null_->update_texture(texture, texels);
    }
    slash::Result<void> update_texture_region(TextureId texture, std::uint32_t x, std::uint32_t y,
                                              std::uint32_t width, std::uint32_t height,
                                              std::span<const std::uint8_t> texels) override {
        return null_->update_texture_region(texture, x, y, width, height, texels);
    }
    void destroy_texture(TextureId texture) override { null_->destroy_texture(texture); }
    slash::Result<slash::render::ShaderId>
    create_shader(const slash::render::CompiledShader& shader) override {
        return null_->create_shader(shader);
    }
    void destroy_shader(slash::render::ShaderId shader) override { null_->destroy_shader(shader); }
    slash::Result<slash::render::ParticlesId> create_particles(std::uint32_t amount,
                                                               std::uint32_t trail) override {
        return null_->create_particles(amount, trail);
    }
    void destroy_particles(slash::render::ParticlesId particles) override {
        null_->destroy_particles(particles);
    }
    slash::Result<void>
    process_particle_chain(std::span<const slash::render::ParticleRun> chain) override {
        return null_->process_particle_chain(chain);
    }
    slash::Result<void> draw_particles(slash::render::ParticlesId particles, TextureId texture,
                                       const slash::render::ParticleDraw& look,
                                       const slash::render::Material& material) override {
        return null_->draw_particles(particles, texture, look, material);
    }
    slash::Result<std::vector<slash::render::Particle>>
    read_particles(slash::render::ParticlesId particles) override {
        return null_->read_particles(particles);
    }
    slash::Result<slash::render::MeshId>
    create_mesh(std::span<const slash::render::Vertex3D> vertices,
                std::span<const std::uint32_t> indices,
                std::span<const std::span<const std::uint32_t>> lods,
                std::span<const float> lod_distances) override {
        return null_->create_mesh(vertices, indices, lods, lod_distances);
    }
    slash::Result<void> update_mesh(slash::render::MeshId mesh,
                                    std::span<const slash::render::Vertex3D> vertices) override {
        return null_->update_mesh(mesh, vertices);
    }
    slash::Result<void> update_mesh_indices(slash::render::MeshId mesh,
                                            std::span<const std::uint32_t> indices) override {
        return null_->update_mesh_indices(mesh, indices);
    }
    void destroy_mesh(slash::render::MeshId mesh) override { null_->destroy_mesh(mesh); }
    slash::Result<bool> begin_frame(const Frame& frame) override {
        return null_->begin_frame(frame);
    }
    slash::Result<void> draw(TextureId texture, std::span<const Vertex2D> vertices,
                             const slash::render::Material& material) override {
        return null_->draw(texture, vertices, material);
    }
    slash::Result<void> draw_mesh(slash::render::MeshId mesh, const slash::render::Mat4& transform,
                                  const slash::render::Material3D& material, std::uint32_t layers,
                                  slash::render::ShadowCasting shadows,
                                  const std::optional<slash::render::Mat4>& previous,
                                  std::uint32_t lod, float lod_bias) override {
        return null_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                lod_bias);
    }
    slash::Result<void> end_frame() override { return null_->end_frame(); }
    slash::Result<Image> read_texture(TextureId texture) override {
        return null_->read_texture(texture);
    }
    slash::render::VsyncMode set_vsync(slash::render::VsyncMode mode) override {
        return null_->set_vsync(mode);
    }
    [[nodiscard]] slash::render::VsyncMode vsync() const override { return null_->vsync(); }
    [[nodiscard]] slash::render::Stats stats() const override { return null_->stats(); }
    [[nodiscard]] slash::render::MetalFxSupport metalfx() const override { return support_; }

private:
    std::unique_ptr<RenderDevice> null_;
    slash::render::MetalFxSupport support_;
};

}

TEST_CASE("MetalFX's modes run where Metal has its scalers and fall back elsewhere") {
    using slash::render::RenderMethod;
    const auto scaling = [](const char* mode, float scale) {
        return Scaling{.mode = mode, .scale = scale, .fsr_sharpness = 0.2F, .upscaler = {}};
    };
    const auto none = slash::render::create_null_device();
    const MetalFxDevice spatial({.spatial = true, .temporal = false});
    const MetalFxDevice both(
        {.spatial = true, .temporal = true, .min_scale = 0.5F, .max_scale = 1.0F});

    CHECK(slash::render::scaling_mode_on(scaling("metalfx_spatial", 0.5F), *none) == "fsr");
    CHECK(slash::render::scaling_mode_on(scaling("metalfx_temporal", 0.5F), *none) == "fsr2");
    CHECK(slash::render::choose_upscaler(scaling("metalfx_spatial", 0.5F), *none) == "fsr");
    CHECK(slash::render::uses_fsr2(scaling("metalfx_temporal", 0.5F), RenderMethod::ForwardPlus,
                                   *none));

    CHECK(slash::render::scaling_mode_on(scaling("metalfx_temporal", 0.5F), spatial) ==
          "metalfx_spatial");
    CHECK(slash::render::choose_upscaler(scaling("metalfx_spatial", 0.5F), spatial) ==
          "metalfx_spatial");
    CHECK(slash::render::choose_upscaler(scaling("metalfx_temporal", 0.5F), spatial) ==
          "metalfx_spatial");
    CHECK_FALSE(slash::render::uses_fsr2(scaling("metalfx_temporal", 0.5F),
                                         RenderMethod::ForwardPlus, spatial));
    CHECK(slash::render::choose_upscaler(scaling("metalfx_spatial", 1.5F), spatial) == "bilinear");

    CHECK(slash::render::scaling_mode_on(scaling("metalfx_temporal", 0.5F), both) ==
          "metalfx_temporal");
    CHECK(slash::render::uses_fsr2(scaling("metalfx_temporal", 0.5F), RenderMethod::ForwardPlus,
                                   both));
    CHECK(slash::render::scaling_mode_on(scaling("metalfx_temporal", 0.25F), both) == "fsr2");
    CHECK_FALSE(slash::render::uses_fsr2(scaling("metalfx_temporal", 0.5F),
                                         RenderMethod::Compatibility, both));
    CHECK(slash::render::choose_upscaler(scaling("metalfx_temporal", 0.5F), both) == "bilinear");

    const std::optional<slash::render::UpscalerInfo> info =
        slash::render::find_upscaler("metalfx_spatial");
    REQUIRE(info.has_value());
    if (info.has_value()) {
        CHECK_FALSE(info->supports(*none));
        CHECK(info->supports(spatial));
    }
}

#ifndef __EMSCRIPTEN__
TEST_CASE("the FSR shaders committed in engine/render/src match their HLSL") {
    const std::string root = std::string(SLASH_TEST_DATA_DIR) + "/../..";
    const auto compile = [&](const std::string& path,
                             std::vector<slash::render::ShaderSource::Param> params) {
        auto code = slash::platform::read_file(root + "/" + path);
        REQUIRE(code.ok());
        auto compiled = slash::shader_compiler::compile(
            {.path = path, .code = std::move(code).value(), .params = std::move(params)});
        REQUIRE_MESSAGE(compiled.ok(), (compiled.ok() ? "" : compiled.error().message));
        return std::move(compiled).value();
    };
    const auto same = [](const slash::render::CompiledShader& made,
                         const slash::render::CompiledShader& committed) {
        CHECK(made.spirv_vertex == committed.spirv_vertex);
        CHECK(made.spirv_fragment == committed.spirv_fragment);
        CHECK(made.cpu_vertex == committed.cpu_vertex);
        CHECK(made.cpu_fragment == committed.cpu_fragment);
        CHECK(made.wgsl_vertex == committed.wgsl_vertex);
        CHECK(made.wgsl_fragment == committed.wgsl_fragment);
        CHECK(made.hlsl == committed.hlsl);
        CHECK(made.normal_map_used == committed.normal_map_used);
        CHECK(made.specular_used == committed.specular_used);
        CHECK_FALSE(committed.msl_fragment.empty());
        CHECK_FALSE(committed.glsl_fragment.empty());
    };
    same(compile("engine/render/shaders/fsr_easu.hlsl", {}), slash::render::shaders::fsr_easu());
    same(compile("engine/render/shaders/fsr_rcas.hlsl",
                 {{.name = "sharpness", .components = 1, .slot = 0}}),
         slash::render::shaders::fsr_rcas());
}
#endif

TEST_CASE("FSR scales up as AMD's EASU and RCAS do, on the software and GPU devices") {
    for (const float stops : {0.2F, 0.0F, 2.0F}) {
        CAPTURE(stops);
        const Reference reference = fsr_reference(16, stops);
        const Scaling scaling{.mode = "fsr", .scale = 0.5F, .fsr_sharpness = stops, .upscaler = {}};
        for (const auto& device : slash::test::drawing_devices()) {
            CAPTURE(slash::render::backend_name(device->backend()));
            const Image image = upscale(*device, "fsr", 16, scaling);
            REQUIRE(image.width == 16);
            const bool software = device->backend() == slash::render::Backend::Software;
            CHECK(largest_difference(image, reference) <= (software ? 1 : 2));
            CHECK(image.pixels[0] == 30);
            CHECK(image.pixels[3] == 255);
        }
    }
}

TEST_CASE("bilinear scaling stretches the render, filtered") {
    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(slash::render::backend_name(device->backend()));
        const Image image = upscale(*device, "bilinear", 16, {});
        const std::size_t at = ((std::size_t{3} * 16) + 13) * 4;
        CHECK(std::abs(image.pixels[at] - 96) <= 1);
        CHECK(std::abs(image.pixels[at + 1] - 231) <= 1);
    }
}

namespace {

struct ClearUpscalersGuard {
    ClearUpscalersGuard() { slash::render::clear_added_upscalers(); }
    ClearUpscalersGuard(const ClearUpscalersGuard&) = delete;
    ClearUpscalersGuard& operator=(const ClearUpscalersGuard&) = delete;
    ClearUpscalersGuard(ClearUpscalersGuard&&) = delete;
    ClearUpscalersGuard& operator=(ClearUpscalersGuard&&) = delete;
    ~ClearUpscalersGuard() { slash::render::clear_added_upscalers(); }
};

struct TemporalCall {
    slash::render::Backend backend = slash::render::Backend::Null;
    bool reset = false;
    bool failed = false;
};

struct ScriptedTemporalState {
    std::vector<TemporalCall> calls;
    bool fail_all = false;
    std::size_t fail_on_call = 0;
};

ScriptedTemporalState& scripted_state() {
    static ScriptedTemporalState state;
    return state;
}

class ScriptedTemporal final : public slash::render::TemporalUpscaler {
public:
    slash::Result<void> upscale(const slash::render::TemporalFrame& frame) override {
        ScriptedTemporalState& state = scripted_state();
        const std::size_t call_index = state.calls.size() + 1U;
        const bool should_fail =
            state.fail_all || (state.fail_on_call > 0U && call_index == state.fail_on_call);
        state.calls.push_back(
            {.backend = frame.device.backend, .reset = frame.reset, .failed = should_fail});
        if (should_fail) {
            return slash::make_error(slash::ErrorCode::PlatformFailure,
                                     "expected upscaler failure");
        }
        if (frame.device.backend == slash::render::Backend::Software) {
            for (std::uint32_t y = 0; y < frame.output.height; ++y) {
                for (std::uint32_t x = 0; x < frame.output.width; ++x) {
                    const std::uint32_t sx = x * frame.color.width / frame.output.width;
                    const std::uint32_t sy = y * frame.color.height / frame.output.height;
                    for (std::size_t c = 0; c < 4U; ++c) {
                        frame.output.pixels[((std::size_t{y} * frame.output.width + x) * 4U) + c] =
                            frame.color
                                .pixels[((std::size_t{sy} * frame.color.width + sx) * 4U) + c];
                    }
                }
            }
        }
        return {};
    }
};

std::size_t differing_pixels(const Image& a, const Image& b, int tol) {
    REQUIRE(a.pixels.size() == b.pixels.size());
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.pixels.size(); i += 4U) {
        for (std::size_t c = 0; c < 4U; ++c) {
            if (std::abs(int{a.pixels[i + c]} - int{b.pixels[i + c]}) > tol) {
                ++count;
                break;
            }
        }
    }
    return count;
}

std::size_t differing_channels(const Image& a, const Image& b, int tol) {
    REQUIRE(a.pixels.size() == b.pixels.size());
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        count += std::abs(int{a.pixels[i]} - int{b.pixels[i]}) > tol ? 1U : 0U;
    }
    return count;
}

int max_channel_diff(const Image& a, const Image& b) {
    REQUIRE(a.pixels.size() == b.pixels.size());
    int worst = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        worst = std::max(worst, std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
    }
    return worst;
}

int channel_at(const Image& image, std::uint32_t x, std::uint32_t y, std::size_t ch) {
    return image.pixels.at(((std::size_t{y} * image.width + x) * 4U) + ch);
}

slash::Result<slash::render::MeshId> make_quad_mesh(RenderDevice& device) {
    const std::vector<slash::render::Vertex3D> vertices{
        {.position = {-0.55F, -0.55F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 0.0F}},
        {.position = {0.55F, -0.55F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 0.0F}},
        {.position = {0.55F, 0.55F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 1.0F}},
        {.position = {-0.55F, 0.55F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 1.0F}},
    };
    const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    return device.create_mesh(vertices, indices);
}

slash::Result<void> draw_solid_3d(RenderDevice& device, TextureId target, std::uint32_t width,
                                  std::uint32_t height, slash::render::MeshId mesh,
                                  slash::render::Color clear, std::array<float, 4> albedo,
                                  std::optional<slash::render::Fsr2Scaling> fsr2 = std::nullopt) {
    slash::render::Scene3D scene;
    scene.method = slash::render::RenderMethod::ForwardPlus;
    scene.projection = slash::render::orthogonal(
        1.5F, static_cast<float>(width) / static_cast<float>(height), 0.1F, 10.0F);
    scene.fsr2 = fsr2;
    slash::render::Mat4 model = scene.camera;
    model[14] = -2.0F;
    slash::render::Material3D mat;
    mat.albedo = albedo;
    mat.unshaded = true;
    mat.cull = slash::render::CullMode::Disabled;
    auto begun = device.begin_frame({.target = target, .clear = clear, .scene = scene});
    if (!begun.ok()) {
        return begun.error();
    }
    auto drawn = device.draw_mesh(mesh, model, mat);
    if (!drawn.ok()) {
        return drawn.error();
    }
    return device.end_frame();
}

void clear_target(RenderDevice& device, TextureId target, slash::render::Color clear) {
    Frame frame;
    frame.target = target;
    frame.clear = clear;
    REQUIRE(device.begin_frame(frame).ok());
    REQUIRE(device.end_frame().ok());
}

}

TEST_CASE("a failing external temporal upscaler propagates the error, isolates pooled targets, "
          "and resets history") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr || gpu->backend() == slash::render::Backend::WebGpu) {
        MESSAGE("no supported GPU backend for external temporal upscalers; skipped");
        return;
    }
    CAPTURE(slash::render::backend_name(gpu->backend()));
    ClearUpscalersGuard guard;
    scripted_state() = {};
    REQUIRE(slash::render::add_upscaler(
                {.name = "scripted_fail",
                 .temporal = true,
                 .supports = {},
                 .make = {},
                 .make_temporal = [] { return std::make_unique<ScriptedTemporal>(); }})
                .ok());

    const auto software = slash::render::create_software_device();
    const auto gpu_mesh = make_quad_mesh(*gpu);
    const auto sw_mesh = make_quad_mesh(*software);
    REQUIRE(gpu_mesh.ok());
    REQUIRE(sw_mesh.ok());

    const auto target_a =
        gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto target_b =
        gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto target_c =
        gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto sw_target_a =
        software->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto sw_target_c =
        software->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    REQUIRE(target_a.ok());
    REQUIRE(target_b.ok());
    REQUIRE(target_c.ok());
    REQUIRE(sw_target_a.ok());
    REQUIRE(sw_target_c.ok());

    const slash::render::Color clear_red{0.35F, 0.02F, 0.02F, 1.0F};
    const std::array<float, 4> color_red{0.95F, 0.08F, 0.08F, 1.0F};
    const slash::render::Color clear_green{0.02F, 0.15F, 0.02F, 1.0F};
    const std::array<float, 4> color_green{0.05F, 0.95F, 0.05F, 1.0F};
    const slash::render::Color clear_blue{0.02F, 0.04F, 0.85F, 1.0F};
    const std::array<float, 4> color_yellow{0.95F, 0.9F, 0.1F, 1.0F};
    const slash::render::Color clear_dark{0.04F, 0.04F, 0.08F, 1.0F};

    const slash::render::Fsr2Scaling builtin_fsr2{.scale = 0.5F, .sharpness = 0.2F};
    REQUIRE(draw_solid_3d(*gpu, target_c.value(), 64, 64, gpu_mesh.value(), clear_dark,
                          color_yellow, builtin_fsr2)
                .ok());
    REQUIRE(draw_solid_3d(*gpu, target_c.value(), 64, 64, gpu_mesh.value(), clear_dark,
                          color_yellow, builtin_fsr2)
                .ok());
    const slash::render::Stats c_steady = gpu->stats();
    auto img_c_before = gpu->read_texture(target_c.value());
    REQUIRE(img_c_before.ok());
    REQUIRE(draw_solid_3d(*software, sw_target_c.value(), 64, 64, sw_mesh.value(), clear_dark,
                          color_yellow, builtin_fsr2)
                .ok());
    REQUIRE(draw_solid_3d(*software, sw_target_c.value(), 64, 64, sw_mesh.value(), clear_dark,
                          color_yellow, builtin_fsr2)
                .ok());

    REQUIRE(
        draw_solid_3d(*gpu, target_a.value(), 64, 64, gpu_mesh.value(), clear_red, color_red).ok());
    auto img_a = gpu->read_texture(target_a.value());
    REQUIRE(img_a.ok());
    CHECK(channel_at(img_a.value(), 32, 32, 0) > 200);

    clear_target(*gpu, target_b.value(), clear_blue);
    const auto original_b = gpu->read_texture(target_b.value());
    REQUIRE(original_b.ok());
    const slash::render::Fsr2Scaling failing_upscaler{.scale = 0.5F, .upscaler = "scripted_fail"};
    scripted_state().fail_all = true;

    const auto fail_1 = draw_solid_3d(*gpu, target_b.value(), 64, 64, gpu_mesh.value(), clear_green,
                                      color_green, failing_upscaler);
    CHECK_FALSE(fail_1.ok());
    if (!fail_1.ok()) {
        CHECK_FALSE(fail_1.error().message.empty());
    }
    REQUIRE(scripted_state().calls.size() == 1U);
    CHECK(scripted_state().calls[0].reset);
    auto after_b1 = gpu->read_texture(target_b.value());
    REQUIRE(after_b1.ok());
    CHECK(max_channel_diff(after_b1.value(), original_b.value()) == 0);
    CHECK(differing_pixels(after_b1.value(), img_a.value(), 16) == 64U * 64U);
    CHECK(differing_pixels(after_b1.value(), img_c_before.value(), 16) == 64U * 64U);
    CHECK(channel_at(after_b1.value(), 32, 32, 0) < 80);

    const auto fail_2 = draw_solid_3d(*gpu, target_b.value(), 64, 64, gpu_mesh.value(), clear_green,
                                      color_green, failing_upscaler);
    CHECK_FALSE(fail_2.ok());
    if (!fail_2.ok()) {
        CHECK_FALSE(fail_2.error().message.empty());
    }
    REQUIRE(scripted_state().calls.size() == 2U);
    CHECK(scripted_state().calls[1].reset);
    auto after_b2 = gpu->read_texture(target_b.value());
    REQUIRE(after_b2.ok());
    CHECK(max_channel_diff(after_b2.value(), original_b.value()) == 0);
    CHECK(differing_pixels(after_b2.value(), img_a.value(), 16) == 64U * 64U);
    CHECK(differing_pixels(after_b2.value(), img_c_before.value(), 16) == 64U * 64U);
    CHECK(channel_at(after_b2.value(), 32, 32, 0) < 80);

    REQUIRE(draw_solid_3d(*gpu, target_c.value(), 64, 64, gpu_mesh.value(), clear_dark,
                          color_yellow, builtin_fsr2)
                .ok());
    CHECK(gpu->stats().graph_passes == c_steady.graph_passes);
    REQUIRE(draw_solid_3d(*software, sw_target_c.value(), 64, 64, sw_mesh.value(), clear_dark,
                          color_yellow, builtin_fsr2)
                .ok());
    auto img_c = gpu->read_texture(target_c.value());
    auto sw_img_c = software->read_texture(sw_target_c.value());
    REQUIRE(img_c.ok());
    REQUIRE(sw_img_c.ok());
    CHECK(differing_channels(img_c.value(), sw_img_c.value(), 3) <=
          img_c.value().pixels.size() / 50);
    CHECK(max_channel_diff(img_c.value(), sw_img_c.value()) <= 24);

    REQUIRE(
        draw_solid_3d(*gpu, target_a.value(), 64, 64, gpu_mesh.value(), clear_red, color_red).ok());
    REQUIRE(
        draw_solid_3d(*software, sw_target_a.value(), 64, 64, sw_mesh.value(), clear_red, color_red)
            .ok());
    auto img_a2 = gpu->read_texture(target_a.value());
    auto sw_img_a = software->read_texture(sw_target_a.value());
    REQUIRE(img_a2.ok());
    REQUIRE(sw_img_a.ok());
    CHECK(max_channel_diff(img_a2.value(), img_a.value()) == 0);
    CHECK(max_channel_diff(img_a2.value(), sw_img_a.value()) <= 2);

    const auto target_d =
        gpu->create_texture({.width = 48, .height = 48, .render_target = true}, {});
    const auto target_e =
        gpu->create_texture({.width = 48, .height = 48, .render_target = true}, {});
    REQUIRE(target_d.ok());
    REQUIRE(target_e.ok());
    scripted_state() = {.calls = {}, .fail_all = false, .fail_on_call = 2U};

    REQUIRE(draw_solid_3d(*gpu, target_d.value(), 48, 48, gpu_mesh.value(), clear_green,
                          color_green, failing_upscaler)
                .ok());
    REQUIRE(scripted_state().calls.size() == 1U);
    CHECK(scripted_state().calls[0].reset);
    auto before_d2 = gpu->read_texture(target_d.value());
    REQUIRE(before_d2.ok());

    REQUIRE(
        draw_solid_3d(*gpu, target_e.value(), 48, 48, gpu_mesh.value(), clear_red, color_red).ok());
    auto img_e = gpu->read_texture(target_e.value());
    REQUIRE(img_e.ok());

    const auto fail_d2 = draw_solid_3d(*gpu, target_d.value(), 48, 48, gpu_mesh.value(),
                                       clear_green, color_green, failing_upscaler);
    CHECK_FALSE(fail_d2.ok());
    if (!fail_d2.ok()) {
        CHECK_FALSE(fail_d2.error().message.empty());
    }
    REQUIRE(scripted_state().calls.size() == 2U);
    CHECK_FALSE(scripted_state().calls[1].reset);
    auto after_d2 = gpu->read_texture(target_d.value());
    REQUIRE(after_d2.ok());
    CHECK(max_channel_diff(after_d2.value(), before_d2.value()) == 0);
    CHECK(channel_at(img_e.value(), 24, 24, 0) > 200);

    REQUIRE(draw_solid_3d(*gpu, target_d.value(), 48, 48, gpu_mesh.value(), clear_green,
                          color_green, failing_upscaler)
                .ok());
    REQUIRE(scripted_state().calls.size() == 3U);
    CHECK(scripted_state().calls[2].reset);

    gpu->destroy_texture(target_a.value());
    gpu->destroy_texture(target_b.value());
    gpu->destroy_texture(target_c.value());
    gpu->destroy_texture(target_d.value());
    gpu->destroy_texture(target_e.value());
    gpu->destroy_mesh(gpu_mesh.value());
    software->destroy_texture(sw_target_a.value());
    software->destroy_texture(sw_target_c.value());
    software->destroy_mesh(sw_mesh.value());
}

TEST_CASE("the software device isolates a failing external temporal upscaler and leaves other "
          "targets usable") {
    ClearUpscalersGuard guard;
    scripted_state() = {};
    REQUIRE(slash::render::add_upscaler(
                {.name = "scripted_sw",
                 .temporal = true,
                 .supports = {},
                 .make = {},
                 .make_temporal = [] { return std::make_unique<ScriptedTemporal>(); }})
                .ok());

    const auto software = slash::render::create_software_device();
    const auto mesh = make_quad_mesh(*software);
    REQUIRE(mesh.ok());
    const auto target_a =
        software->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto target_b =
        software->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto target_c =
        software->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    REQUIRE(target_a.ok());
    REQUIRE(target_b.ok());
    REQUIRE(target_c.ok());

    const slash::render::Color clear_red{0.35F, 0.02F, 0.02F, 1.0F};
    const std::array<float, 4> color_red{0.95F, 0.08F, 0.08F, 1.0F};
    const slash::render::Color clear_green{0.02F, 0.15F, 0.02F, 1.0F};
    const std::array<float, 4> color_green{0.05F, 0.95F, 0.05F, 1.0F};
    const slash::render::Color clear_dark{0.04F, 0.04F, 0.08F, 1.0F};
    const std::array<float, 4> color_yellow{0.95F, 0.9F, 0.1F, 1.0F};
    const slash::render::Fsr2Scaling scripted{.scale = 0.5F, .upscaler = "scripted_sw"};

    REQUIRE(draw_solid_3d(*software, target_a.value(), 64, 64, mesh.value(), clear_red, color_red)
                .ok());
    auto img_a = software->read_texture(target_a.value());
    REQUIRE(img_a.ok());
    CHECK(channel_at(img_a.value(), 32, 32, 0) > 200);

    scripted_state().fail_on_call = 2U;
    REQUIRE(draw_solid_3d(*software, target_b.value(), 64, 64, mesh.value(), clear_green,
                          color_green, scripted)
                .ok());
    REQUIRE(scripted_state().calls.size() == 1U);
    CHECK(scripted_state().calls[0].backend == slash::render::Backend::Software);
    CHECK(scripted_state().calls[0].reset);
    auto ok_b1 = software->read_texture(target_b.value());
    REQUIRE(ok_b1.ok());
    CHECK(channel_at(ok_b1.value(), 32, 32, 1) > 200);

    const auto failed = draw_solid_3d(*software, target_b.value(), 64, 64, mesh.value(),
                                      clear_green, color_green, scripted);
    REQUIRE_FALSE(failed.ok());
    CHECK(failed.error().message == "expected upscaler failure");
    REQUIRE(scripted_state().calls.size() == 2U);
    CHECK(scripted_state().calls[1].failed);
    auto after_b2 = software->read_texture(target_b.value());
    REQUIRE(after_b2.ok());
    CHECK(differing_pixels(after_b2.value(), img_a.value(), 16) == 64U * 64U);
    CHECK(channel_at(after_b2.value(), 32, 32, 0) < 80);
    REQUIRE(draw_solid_3d(*software, target_b.value(), 64, 64, mesh.value(), clear_green,
                          color_green, scripted)
                .ok());
    REQUIRE(scripted_state().calls.size() == 3U);
    CHECK(scripted_state().calls.back().reset);

    REQUIRE(draw_solid_3d(*software, target_c.value(), 64, 64, mesh.value(), clear_dark,
                          color_yellow,
                          slash::render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.2F})
                .ok());
    auto img_c = software->read_texture(target_c.value());
    REQUIRE(img_c.ok());
    CHECK(channel_at(img_c.value(), 32, 32, 0) > 200);
    CHECK(channel_at(img_c.value(), 32, 32, 1) > 180);

    REQUIRE(draw_solid_3d(*software, target_a.value(), 64, 64, mesh.value(), clear_red, color_red)
                .ok());
    auto img_a2 = software->read_texture(target_a.value());
    REQUIRE(img_a2.ok());
    CHECK(max_channel_diff(img_a2.value(), img_a.value()) == 0);

    software->destroy_texture(target_a.value());
    software->destroy_texture(target_b.value());
    software->destroy_texture(target_c.value());
    software->destroy_mesh(mesh.value());
}
