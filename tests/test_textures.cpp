#include "blocks.hpp"
#include "devices.hpp"
#include "jpeg.hpp"

#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/texture_encoder.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace render = slash::render;
using render::Filter;
using render::Image;
using render::TextureFormat;
using render::Vertex2D;
using slash::test::astc_block;
using slash::test::bc7_block;
using slash::test::quadrant_blocks;
using slash::test::quadrant_pixels;
using slash::test::Rgba;

namespace {

constexpr std::array<Rgba, 4> kQuadrants{
    {{255, 1, 1, 255}, {1, 255, 1, 255}, {1, 1, 255, 255}, {201, 101, 51, 129}}};

template <typename T>
std::string error_of(const slash::Result<T>& result) {
    return result.ok() ? "(succeeded)" : result.error().message;
}

std::vector<std::uint8_t> gradient() {
    std::vector<std::uint8_t> out;
    for (std::uint32_t y = 0; y < 16; ++y) {
        for (std::uint32_t x = 0; x < 16; ++x) {
            out.push_back(static_cast<std::uint8_t>(x * 16));
            out.push_back(static_cast<std::uint8_t>(y * 16));
            out.push_back(static_cast<std::uint8_t>(255 - (x * 8) - (y * 4)));
            out.push_back(static_cast<std::uint8_t>(128 + (x * 4) + (y * 3)));
        }
    }
    return out;
}

int largest_difference(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    REQUIRE(a.size() == b.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        largest = std::max(largest, std::abs(int{a[i]} - int{b[i]}));
    }
    return largest;
}

double psnr(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    REQUIRE(a.size() == b.size());
    double squared = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const double difference = static_cast<double>(a[i]) - static_cast<double>(b[i]);
        squared += difference * difference;
    }
    return 10.0 * std::log10(255.0 * 255.0 * static_cast<double>(a.size()) / squared);
}

std::string ktx2_of(const Image& image) {
    auto file = render::encode_ktx2(image);
    REQUIRE(file.ok());
    return std::move(file).value();
}

void put32(std::string& bytes, std::size_t at, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
        bytes.at(at + i) = static_cast<char>((value >> (8 * i)) & 0xFFU);
    }
}

std::vector<Vertex2D> whole(float size) {
    const Vertex2D a{.x = 0, .y = 0, .u = 0, .v = 0, .rgba = {255, 255, 255, 255}};
    const Vertex2D b{.x = size, .y = 0, .u = 1, .v = 0, .rgba = {255, 255, 255, 255}};
    const Vertex2D c{.x = 0, .y = size, .u = 0, .v = 1, .rgba = {255, 255, 255, 255}};
    const Vertex2D d{.x = size, .y = size, .u = 1, .v = 1, .rgba = {255, 255, 255, 255}};
    return {a, b, c, b, d, c};
}

std::vector<std::uint8_t> drawn(render::RenderDevice& device, render::TextureId texture,
                                std::uint32_t size) {
    auto target = device.create_texture(
        {.width = size, .height = size, .filter = Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .view = {}}).ok());
    REQUIRE(device.draw(texture, whole(static_cast<float>(size))).ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    device.destroy_texture(target.value());
    return std::move(image).value().pixels;
}

std::vector<std::uint8_t> drawn_rgba(render::RenderDevice& device,
                                     const std::vector<std::uint8_t>& rgba, std::uint32_t size) {
    auto texture = device.create_texture(
        {.width = size, .height = size, .filter = Filter::Nearest, .render_target = false}, rgba);
    REQUIRE(texture.ok());
    std::vector<std::uint8_t> out = drawn(device, texture.value(), size);
    device.destroy_texture(texture.value());
    return out;
}

}

TEST_CASE("texture formats have names") {
    CHECK(render::texture_format_name(TextureFormat::Rgba8) == "rgba8");
    CHECK(render::texture_format_name(TextureFormat::Bc7) == "bc7");
    CHECK(render::texture_format_name(TextureFormat::Astc4x4) == "astc_4x4");
    CHECK(render::texture_format_name(TextureFormat::R8) == "r8");
    CHECK(render::texture_format_name(TextureFormat::R16) == "r16");
    CHECK(render::parse_texture_format("astc_4x4") == TextureFormat::Astc4x4);
    CHECK(render::parse_texture_format("r8") == TextureFormat::R8);
    CHECK(render::parse_texture_format("r16") == TextureFormat::R16);
    CHECK_FALSE(render::parse_texture_format("etc2").has_value());
    CHECK(render::texture_bytes({.width = 8,
                                 .height = 4,
                                 .filter = Filter::Linear,
                                 .render_target = false,
                                 .format = TextureFormat::Bc7}) == 32);
    CHECK(render::texture_bytes(
              {.width = 8, .height = 4, .filter = Filter::Linear, .render_target = false}) == 128);
    CHECK(render::texture_bytes({.width = 5,
                                 .height = 3,
                                 .filter = Filter::Nearest,
                                 .render_target = false,
                                 .format = TextureFormat::R8}) == 15);
    CHECK(render::texture_bytes({.width = 4,
                                 .height = 4,
                                 .filter = Filter::Linear,
                                 .render_target = false,
                                 .format = TextureFormat::R8,
                                 .mip_levels = 0}) == 21);
    CHECK(render::texture_bytes({.width = 5,
                                 .height = 3,
                                 .filter = Filter::Nearest,
                                 .render_target = false,
                                 .format = TextureFormat::R16}) == 30);
    CHECK(render::texture_bytes({.width = 4,
                                 .height = 4,
                                 .filter = Filter::Linear,
                                 .render_target = false,
                                 .format = TextureFormat::R16,
                                 .mip_levels = 0}) == 42);
    CHECK_FALSE(render::is_compressed(TextureFormat::R16));
    CHECK_FALSE(render::is_srgb_compatible(TextureFormat::R16));
}

TEST_CASE("BC7 and ASTC blocks decode as their formats specify") {
    for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
        CAPTURE(render::texture_format_name(format));
        auto pixels = render::decode_texels(format, 8, 8, quadrant_blocks(format, kQuadrants));
        REQUIRE(pixels.ok());
        CHECK(pixels.value() == quadrant_pixels(kQuadrants));

        const std::string name(render::texture_format_name(format));
        CHECK(error_of(render::decode_texels(format, 6, 4, std::vector<std::uint8_t>(24))) ==
              "a " + name +
                  " texture is whole 4x4 blocks, so its sides are multiples of 4, not 6x4");
        CHECK(error_of(render::decode_texels(format, 8, 8, std::vector<std::uint8_t>(63))) ==
              "a 8x8 texture takes 64 bytes of " + name + " blocks, not 63");
    }
    auto invalid = render::decode_texels(TextureFormat::Bc7, 4, 4, std::vector<std::uint8_t>(16));
    REQUIRE(invalid.ok());
    CHECK(invalid.value() == std::vector<std::uint8_t>(64, 0));
    const std::vector<std::uint8_t> rgba = quadrant_pixels(kQuadrants);
    CHECK(render::decode_texels(TextureFormat::Rgba8, 8, 8, rgba).value() == rgba);
}

TEST_CASE("encode_texels compresses texels close to what they were, the same each time") {
    const std::vector<std::uint8_t> source = gradient();
    for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
        CAPTURE(render::texture_format_name(format));
        auto blocks = render::encode_texels(format, 16, 16, source);
        REQUIRE(blocks.ok());
        CHECK(blocks.value().size() == 256);
        CHECK(render::encode_texels(format, 16, 16, source).value() == blocks.value());
        auto decoded = render::decode_texels(format, 16, 16, blocks.value());
        REQUIRE(decoded.ok());
        CHECK(largest_difference(decoded.value(), source) <= 16);
        CHECK(psnr(decoded.value(), source) >= 33.0);

        const std::vector<std::uint8_t> flat = quadrant_pixels(kQuadrants);
        auto flat_blocks = render::encode_texels(format, 8, 8, flat);
        REQUIRE(flat_blocks.ok());
        CHECK(largest_difference(render::decode_texels(format, 8, 8, flat_blocks.value()).value(),
                                 flat) <= 1);
    }
    CHECK(render::encode_texels(TextureFormat::Rgba8, 16, 16, source).value() == source);
    CHECK(
        error_of(render::encode_texels(TextureFormat::Bc7, 6, 4, std::vector<std::uint8_t>(96))) ==
        "a bc7 texture is whole 4x4 blocks, so its sides are multiples of 4, not 6x4");
    CHECK(error_of(
              render::encode_texels(TextureFormat::Astc4x4, 4, 4, std::vector<std::uint8_t>(16))) ==
          "a 4x4 texture takes 64 bytes of RGBA, not 16");
}

TEST_CASE("JPEG files decode to RGBA, and texture paths name them") {
    CHECK(render::is_image_path("photos/beach.jpg"));
    CHECK(render::is_image_path("photos/beach.jpeg"));
    CHECK(render::is_image_path("photos/beach.png"));
    CHECK_FALSE(render::is_image_path("photos/beach.gif"));

    Image source{.width = 16, .height = 16, .pixels = {}};
    constexpr std::array<Rgba, 4> kColors{
        {{220, 30, 30, 255}, {30, 200, 40, 255}, {40, 50, 210, 255}, {128, 128, 128, 255}}};
    for (std::uint32_t y = 0; y < 16; ++y) {
        for (std::uint32_t x = 0; x < 16; ++x) {
            const Rgba& color = kColors[(y < 8 ? 0U : 2U) + (x < 8 ? 0U : 1U)];
            source.pixels.insert(source.pixels.end(), color.begin(), color.end());
        }
    }
    const std::string file = slash::test::make_jpeg(source);
    auto decoded = render::decode_image(file);
    REQUIRE_MESSAGE(decoded.ok(), error_of(decoded));
    CHECK(decoded.value().width == 16);
    CHECK(decoded.value().height == 16);
    CHECK(decoded.value().block_format == TextureFormat::Rgba8);
    for (const auto& [x, y] :
         {std::pair{3U, 3U}, std::pair{12U, 3U}, std::pair{3U, 12U}, std::pair{12U, 12U}}) {
        CAPTURE(x);
        CAPTURE(y);
        const std::size_t at = ((std::size_t{y} * 16) + x) * 4;
        const Rgba& want = kColors[(y < 8 ? 0U : 2U) + (x < 8 ? 0U : 1U)];
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK(std::abs(int{decoded.value().pixels[at + c]} - int{want[c]}) <= 6);
        }
        CHECK(decoded.value().pixels[at + 3] == 255);
    }

    auto cut = render::decode_image(file.substr(0, 40));
    REQUIRE_FALSE(cut.ok());
    CHECK(cut.error().message.starts_with("not a JPEG image it can read"));
}

TEST_CASE("KTX2 files hold RGBA8, BC7 and ASTC textures, and other KTX2 files are refused") {
    for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
        CAPTURE(render::texture_format_name(format));
        Image image{.width = 8, .height = 8, .pixels = {}};
        image.block_format = format;
        image.blocks = quadrant_blocks(format, kQuadrants);
        const std::string file = ktx2_of(image);
        CHECK(render::is_ktx2(file));
        auto read = render::decode_image(file);
        REQUIRE(read.ok());
        CHECK(read.value().width == 8);
        CHECK(read.value().height == 8);
        CHECK(read.value().block_format == format);
        CHECK(read.value().blocks == image.blocks);
        CHECK(read.value().pixels.empty());
        auto unpacked = render::decode_image_pixels(read.value());
        REQUIRE(unpacked.ok());
        CHECK(unpacked.value() == quadrant_pixels(kQuadrants));
        Image decoded_in_place = read.value();
        REQUIRE(render::ensure_pixels(decoded_in_place).ok());
        CHECK(decoded_in_place.pixels == quadrant_pixels(kQuadrants));
        CHECK(render::ensure_pixels(decoded_in_place).ok());
        CHECK(ktx2_of(read.value()) == file);
    }

    const Image plain{.width = 8, .height = 8, .pixels = quadrant_pixels(kQuadrants)};
    const std::string rgba8 = ktx2_of(plain);
    auto read = render::decode_image(rgba8);
    REQUIRE(read.ok());
    CHECK(read.value().block_format == TextureFormat::Rgba8);
    CHECK(read.value().blocks.empty());
    CHECK(read.value().pixels == plain.pixels);
    CHECK(render::decode_image_pixels(read.value()).value() == plain.pixels);
    CHECK_FALSE(render::decode_image_pixels(Image{}).ok());
    Image malformed{.width = 4, .height = 4, .pixels = {1, 2, 3, 4}};
    CHECK_FALSE(render::decode_image_pixels(malformed).ok());
    CHECK_FALSE(render::ensure_pixels(malformed).ok());
    Image empty;
    CHECK_FALSE(render::ensure_pixels(empty).ok());

    Image bc7{.width = 8, .height = 8, .pixels = {}};
    bc7.block_format = TextureFormat::Bc7;
    bc7.blocks = quadrant_blocks(TextureFormat::Bc7, kQuadrants);
    const std::string file = ktx2_of(bc7);
    CHECK(static_cast<std::uint8_t>(file.at(12)) == 145);
    const auto level = static_cast<std::uint8_t>(file.at(80));
    CHECK(level % 16 == 0);
    CHECK(file.size() == level + 64U);

    const std::string refused = "not a KTX2 texture SlashEngine reads: ";
    CHECK(error_of(render::decode_image(file.substr(0, 90))) ==
          refused + "its header is cut short");
    std::string other = file;
    put32(other, 12, 147);
    CHECK(error_of(render::decode_image(other)) ==
          refused + "its Vulkan format 147 is not RGBA8, BC7 or ASTC 4x4");
    other = file;
    put32(other, 32, 2);
    CHECK(error_of(render::decode_image(other)) ==
          refused + "it is a 3D texture, an array or a cube map, not one 2D texture");
    other = file;
    put32(other, 44, 2);
    CHECK(error_of(render::decode_image(other)) ==
          refused + "its levels are supercompressed (scheme 2)");
    other = file;
    put32(other, 88, 48);
    CHECK(error_of(render::decode_image(other)) ==
          refused + "its first level is 48 bytes, not the 64 a 8x8 bc7 texture takes");
    CHECK(error_of(render::decode_image(file.substr(0, file.size() - 1))) ==
          refused + "its first level runs past the end of the file");
    other = file;
    put32(other, 20, 6);
    CHECK(error_of(render::decode_image(other)) ==
          "a bc7 texture is whole 4x4 blocks, so its sides are multiples of 4, not 6x8");
    other = file;
    put32(other, 40, 0);
    auto zero_levels = render::decode_image(other);
    REQUIRE(zero_levels.ok());
    CHECK(zero_levels.value().mip_levels == 1);
    other = file;
    put32(other, 40, 1000000U);
    CHECK(error_of(render::decode_image(other)) == refused + "its header is cut short");

    bc7.blocks.pop_back();
    CHECK(error_of(render::encode_ktx2(bc7)) ==
          "a 8x8 texture takes 64 bytes of bc7 blocks, not 63");
}

TEST_CASE("every device draws BC7 and ASTC textures as their decoded texels") {
    std::vector<std::unique_ptr<render::RenderDevice>> devices = slash::test::drawing_devices();
    const std::vector<std::uint8_t> source = gradient();
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        CHECK(device->supports(TextureFormat::Rgba8));
        if (device->backend() == render::Backend::Software) {
            CHECK_FALSE(device->supports(TextureFormat::Bc7));
            CHECK_FALSE(device->supports(TextureFormat::Astc4x4));
        }
        for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
            CAPTURE(render::texture_format_name(format));
            CAPTURE(device->supports(format));
            const render::TextureDesc desc{.width = 8,
                                           .height = 8,
                                           .filter = Filter::Nearest,
                                           .render_target = false,
                                           .format = format};
            const std::uint64_t before = device->stats().texture_bytes;
            auto texture = device->create_texture(desc, quadrant_blocks(format, kQuadrants));
            REQUIRE(texture.ok());
            CHECK(device->stats().texture_bytes - before ==
                  (device->supports(format) ? 64U : 256U));
            CHECK(largest_difference(drawn(*device, texture.value(), 8),
                                     drawn_rgba(*device, quadrant_pixels(kQuadrants), 8)) <= 1);

            const std::array<Rgba, 4> swapped{kQuadrants[3], kQuadrants[2], kQuadrants[1],
                                              kQuadrants[0]};
            REQUIRE(device->update_texture(texture.value(), quadrant_blocks(format, swapped)).ok());
            CHECK(largest_difference(drawn(*device, texture.value(), 8),
                                     drawn_rgba(*device, quadrant_pixels(swapped), 8)) <= 1);
            CHECK(error_of(device->update_texture(texture.value(), quadrant_pixels(swapped))) ==
                  "a 8x8 texture takes 64 bytes of " +
                      std::string(render::texture_format_name(format)) + " blocks, not 256");
            device->destroy_texture(texture.value());

            auto blocks = render::encode_texels(format, 16, 16, source);
            REQUIRE(blocks.ok());
            auto encoded = device->create_texture({.width = 16,
                                                   .height = 16,
                                                   .filter = Filter::Nearest,
                                                   .render_target = false,
                                                   .format = format},
                                                  blocks.value());
            REQUIRE(encoded.ok());
            const std::vector<std::uint8_t> decoded =
                render::decode_texels(format, 16, 16, blocks.value()).value();
            CHECK(largest_difference(drawn(*device, encoded.value(), 16),
                                     drawn_rgba(*device, decoded, 16)) <= 1);
            device->destroy_texture(encoded.value());
        }
    }
    auto null = render::create_null_device();
    CHECK(null->supports(TextureFormat::Bc7));
    CHECK(null->supports(TextureFormat::Astc4x4));
}

TEST_CASE("mip helpers size power-of-two, NPOT and compressed mip chains") {
    CHECK(render::full_mip_count(0, 0) == 1);
    CHECK(render::full_mip_count(1, 1) == 1);
    CHECK(render::full_mip_count(8, 8) == 4);
    CHECK(render::full_mip_count(12, 6) == 4);

    CHECK(render::mip_size(8, 8, 0) == std::pair{8U, 8U});
    CHECK(render::mip_size(8, 8, 1) == std::pair{4U, 4U});
    CHECK(render::mip_size(8, 8, 2) == std::pair{2U, 2U});
    CHECK(render::mip_size(8, 8, 3) == std::pair{1U, 1U});
    CHECK(render::mip_size(8, 8, 32) == std::pair{1U, 1U});
    CHECK(render::mip_size(12, 6, 0) == std::pair{12U, 6U});
    CHECK(render::mip_size(12, 6, 1) == std::pair{6U, 3U});
    CHECK(render::mip_size(12, 6, 2) == std::pair{3U, 1U});
    CHECK(render::mip_size(12, 6, 3) == std::pair{1U, 1U});

    const render::TextureDesc rgba_one{.width = 8, .height = 8, .mip_levels = 1};
    const render::TextureDesc rgba_auto{.width = 8, .height = 8, .mip_levels = 0};
    const render::TextureDesc rgba_full{.width = 8, .height = 8, .mip_levels = 4};
    CHECK(render::effective_mip_levels(rgba_one) == 1);
    CHECK(render::effective_mip_levels(rgba_auto) == 4);
    CHECK(render::effective_mip_levels(rgba_full) == 4);
    CHECK(render::texture_bytes(rgba_one) == 256);
    CHECK(render::texture_bytes(rgba_auto) == 340);
    CHECK(render::texture_bytes(rgba_full) == 340);

    const render::TextureDesc npot_rgba{.width = 12, .height = 6, .mip_levels = 0};
    CHECK(render::texture_bytes(npot_rgba) == (12U * 6U + 6U * 3U + 3U * 1U + 1U * 1U) * 4U);

    CHECK(render::texture_mip_bytes(TextureFormat::Rgba8, 8, 8) == 256);
    CHECK(render::texture_mip_bytes(TextureFormat::Rgba8, 1, 1) == 4);
    CHECK(render::texture_mip_bytes(TextureFormat::Rgba16F, 8, 8) == 512);
    CHECK(render::texture_mip_bytes(TextureFormat::Rgba16F, 1, 1) == 8);

    for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
        CAPTURE(render::texture_format_name(format));
        CHECK(render::texture_mip_bytes(format, 8, 8) == 64);
        CHECK(render::texture_mip_bytes(format, 4, 4) == 16);
        CHECK(render::texture_mip_bytes(format, 2, 2) == 16);
        CHECK(render::texture_mip_bytes(format, 1, 1) == 16);
        CHECK(render::texture_mip_bytes(format, 6, 3) == 32);
        CHECK(render::texture_mip_bytes(format, 3, 1) == 16);
        CHECK(render::texture_bytes({.width = 8, .height = 8, .format = format, .mip_levels = 1}) ==
              64);
        CHECK(render::texture_bytes({.width = 8, .height = 8, .format = format, .mip_levels = 0}) ==
              112);
        CHECK(render::texture_bytes({.width = 8, .height = 8, .format = format, .mip_levels = 4}) ==
              112);
    }
}

TEST_CASE("decode_mip_texels decodes sub-4x4 BC7 and ASTC mip levels") {
    constexpr Rgba kTeal{32, 200, 180, 255};
    for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
        CAPTURE(render::texture_format_name(format));
        const std::array<std::uint8_t, 16> block =
            format == TextureFormat::Bc7 ? bc7_block(kTeal) : astc_block(kTeal);
        for (const auto& [w, h] : {std::pair{2U, 2U}, std::pair{1U, 1U}}) {
            CAPTURE(w);
            CAPTURE(h);
            auto decoded = render::decode_mip_texels(format, w, h, block);
            REQUIRE_MESSAGE(decoded.ok(), error_of(decoded));
            REQUIRE(decoded.value().size() == std::size_t{w} * h * 4);
            for (std::size_t i = 0; i < std::size_t{w} * h; ++i) {
                for (std::size_t c = 0; c < 4; ++c) {
                    CHECK(std::abs(int{decoded.value()[(i * 4) + c]} - int{kTeal[c]}) <= 1);
                }
            }
        }
        CHECK_FALSE(render::decode_mip_texels(format, 2, 2, std::vector<std::uint8_t>(15)).ok());
    }
    const std::vector<std::uint8_t> row{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    auto plain = render::decode_mip_texels(TextureFormat::Rgba8, 3, 1, row);
    REQUIRE(plain.ok());
    CHECK(plain.value() == row);
    const std::vector<std::uint8_t> r16{0x00, 0x00, 0x01, 0x01, 0x00, 0x80, 0xFF, 0xFF};
    auto r16_decoded = render::decode_mip_texels(TextureFormat::R16, 2, 2, r16);
    REQUIRE(r16_decoded.ok());
    CHECK(r16_decoded.value() ==
          std::vector<std::uint8_t>{0, 0, 0, 255, 1, 0, 0, 255, 128, 0, 0, 255, 255, 0, 0, 255});
    CHECK_FALSE(
        render::decode_mip_texels(TextureFormat::R16, 2, 2, std::vector<std::uint8_t>(7)).ok());
}

namespace {

std::vector<std::uint8_t> packed_rgba_mips(std::uint32_t size, std::span<const Rgba> colors) {
    std::vector<std::uint8_t> out;
    for (std::uint32_t level = 0; level < colors.size(); ++level) {
        const auto [w, h] = render::mip_size(size, size, level);
        for (std::uint32_t i = 0; i < w * h; ++i) {
            out.insert(out.end(), colors[level].begin(), colors[level].end());
        }
    }
    return out;
}

std::vector<std::uint8_t> packed_block_mips(TextureFormat format, std::uint32_t size,
                                            std::span<const Rgba> colors) {
    std::vector<std::uint8_t> out;
    for (std::uint32_t level = 0; level < colors.size(); ++level) {
        const auto [w, h] = render::mip_size(size, size, level);
        const std::uint32_t blocks = ((w + 3U) / 4U) * ((h + 3U) / 4U);
        const std::array<std::uint8_t, 16> block =
            format == TextureFormat::Bc7 ? bc7_block(colors[level]) : astc_block(colors[level]);
        for (std::uint32_t i = 0; i < blocks; ++i) {
            out.insert(out.end(), block.begin(), block.end());
        }
    }
    return out;
}

}

TEST_CASE("every device uploads and draws multi-level RGBA8, BC7 and ASTC textures") {
    constexpr std::array<Rgba, 4> kFirst{
        {{255, 10, 10, 255}, {10, 255, 10, 255}, {10, 10, 255, 255}, {250, 220, 20, 255}}};
    constexpr std::array<Rgba, 4> kSecond{
        {{20, 20, 250, 255}, {250, 20, 250, 255}, {20, 250, 250, 255}, {200, 200, 200, 255}}};

    std::vector<std::unique_ptr<render::RenderDevice>> devices = slash::test::drawing_devices();
    for (const auto& device : devices) {
        CAPTURE(render::backend_name(device->backend()));
        const render::TextureDesc rgba_desc{
            .width = 8, .height = 8, .filter = Filter::Nearest, .mip_levels = 4};
        const std::uint64_t before_rgba = device->stats().texture_bytes;
        auto rgba_tex = device->create_texture(rgba_desc, packed_rgba_mips(8, kFirst));
        REQUIRE_MESSAGE(rgba_tex.ok(), error_of(rgba_tex));
        CHECK(device->stats().texture_bytes - before_rgba == 340U);
        const std::vector<std::uint8_t> base_first =
            packed_rgba_mips(8, std::span<const Rgba>(kFirst.data(), 1));
        CHECK(drawn(*device, rgba_tex.value(), 8) == drawn_rgba(*device, base_first, 8));

        REQUIRE(device->update_texture(rgba_tex.value(), packed_rgba_mips(8, kSecond)).ok());
        const std::vector<std::uint8_t> base_second =
            packed_rgba_mips(8, std::span<const Rgba>(kSecond.data(), 1));
        CHECK(drawn(*device, rgba_tex.value(), 8) == drawn_rgba(*device, base_second, 8));
        device->destroy_texture(rgba_tex.value());

        for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
            CAPTURE(render::texture_format_name(format));
            CAPTURE(device->supports(format));
            const render::TextureDesc desc{.width = 8,
                                           .height = 8,
                                           .filter = Filter::Nearest,
                                           .format = format,
                                           .mip_levels = 4};
            const std::uint64_t before = device->stats().texture_bytes;
            auto tex = device->create_texture(desc, packed_block_mips(format, 8, kFirst));
            REQUIRE_MESSAGE(tex.ok(), error_of(tex));
            CHECK(device->stats().texture_bytes - before ==
                  (device->supports(format) ? 112U : 340U));
            CHECK(largest_difference(drawn(*device, tex.value(), 8),
                                     drawn_rgba(*device, base_first, 8)) <= 1);

            REQUIRE(
                device->update_texture(tex.value(), packed_block_mips(format, 8, kSecond)).ok());
            CHECK(largest_difference(drawn(*device, tex.value(), 8),
                                     drawn_rgba(*device, base_second, 8)) <= 1);
            device->destroy_texture(tex.value());
        }
    }

    auto null = render::create_null_device();
    const std::uint64_t null_before = null->stats().texture_bytes;
    auto null_tex = null->create_texture(
        {.width = 8, .height = 8, .format = TextureFormat::Bc7, .mip_levels = 4},
        packed_block_mips(TextureFormat::Bc7, 8, kFirst));
    REQUIRE_MESSAGE(null_tex.ok(), error_of(null_tex));
    CHECK(null->stats().texture_bytes - null_before == 112U);
    null->destroy_texture(null_tex.value());
}

TEST_CASE("generate_mip_chain handles sRGB, linear, alpha, NPOT and normal maps") {
    {
        Image checker{
            .width = 2,
            .height = 2,
            .pixels = {0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255}};
        auto srgb_chain = render::generate_mip_chain(checker, {.mode = render::MipMode::Srgb});
        REQUIRE_MESSAGE(srgb_chain.ok(), error_of(srgb_chain));
        REQUIRE(srgb_chain.value().size() == 20U);
        CHECK(srgb_chain.value()[16] == 188);
        CHECK(srgb_chain.value()[17] == 188);
        CHECK(srgb_chain.value()[18] == 188);
        CHECK(srgb_chain.value()[19] == 255);

        auto linear_chain = render::generate_mip_chain(checker, {.mode = render::MipMode::Linear});
        REQUIRE_MESSAGE(linear_chain.ok(), error_of(linear_chain));
        REQUIRE(linear_chain.value().size() == 20U);
        CHECK(linear_chain.value()[16] == 128);
        CHECK(linear_chain.value()[17] == 128);
        CHECK(linear_chain.value()[18] == 128);
        CHECK(linear_chain.value()[19] == 255);

        auto mipped = render::with_mipmaps(checker, {.mode = render::MipMode::Srgb});
        REQUIRE_MESSAGE(mipped.ok(), error_of(mipped));
        CHECK(mipped.value().mip_levels == 2);
        CHECK(mipped.value().srgb);
        CHECK(mipped.value().pixels == checker.pixels);
        CHECK(mipped.value().mip_pixels.size() == 4U);
        CHECK(mipped.value().mip_pixels[0] == 188);
        CHECK(mipped.value().mip_pixels[3] == 255);

        auto capped = render::generate_mip_chain(checker, {.max_levels = 1});
        REQUIRE(capped.ok());
        CHECK(capped.value() == checker.pixels);
    }

    {
        const Image alpha_edge{.width = 2, .height = 1, .pixels = {0, 0, 0, 0, 255, 0, 0, 255}};
        auto chain = render::generate_mip_chain(
            alpha_edge, {.mode = render::MipMode::Srgb, .premultiply_alpha = true});
        REQUIRE_MESSAGE(chain.ok(), error_of(chain));
        REQUIRE(chain.value().size() == 12U);
        CHECK(chain.value()[8] == 255);
        CHECK(chain.value()[9] == 0);
        CHECK(chain.value()[10] == 0);
        CHECK(chain.value()[11] == 128);

        const Image clear{.width = 2, .height = 2, .pixels = std::vector<std::uint8_t>(16, 0)};
        auto clear_chain = render::generate_mip_chain(clear, {.mode = render::MipMode::Srgb});
        REQUIRE(clear_chain.ok());
        CHECK(clear_chain.value() == std::vector<std::uint8_t>(20, 0));
    }

    for (const auto& [w, h] : {std::pair{5U, 5U}, std::pair{7U, 3U}, std::pair{9U, 5U}}) {
        CAPTURE(w);
        CAPTURE(h);
        Image solid{.width = w, .height = h, .pixels = {}};
        Image stripes{.width = w, .height = h, .pixels = {}};
        double src_energy = 0.0;
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                solid.pixels.insert(solid.pixels.end(), {123, 64, 211, 255});
                const auto val = static_cast<std::uint8_t>(((x + y) % 2U == 0U) ? 20 : 230);
                stripes.pixels.insert(stripes.pixels.end(), {val, val, val, 255});
                src_energy += static_cast<double>(val) / 255.0;
            }
        }
        src_energy /= static_cast<double>(std::size_t{w} * h);

        auto solid_chain = render::generate_mip_chain(solid, {.mode = render::MipMode::Linear});
        REQUIRE(solid_chain.ok());
        const auto [mw, mh] = render::mip_size(w, h, 1);
        const std::size_t off1 = std::size_t{w} * h * 4;
        for (std::size_t i = 0; i < std::size_t{mw} * mh; ++i) {
            CHECK(std::abs(int{solid_chain.value()[off1 + (i * 4) + 0]} - 123) <= 1);
            CHECK(std::abs(int{solid_chain.value()[off1 + (i * 4) + 1]} - 64) <= 1);
            CHECK(std::abs(int{solid_chain.value()[off1 + (i * 4) + 2]} - 211) <= 1);
            CHECK(solid_chain.value()[off1 + (i * 4) + 3] == 255);
        }

        auto stripe_chain = render::generate_mip_chain(stripes, {.mode = render::MipMode::Linear});
        REQUIRE(stripe_chain.ok());
        double dst_energy = 0.0;
        for (std::size_t i = 0; i < std::size_t{mw} * mh; ++i) {
            dst_energy += static_cast<double>(stripe_chain.value()[off1 + (i * 4)]) / 255.0;
        }
        dst_energy /= static_cast<double>(std::size_t{mw} * mh);
        CHECK(std::abs(dst_energy - src_energy) <= 0.01);
    }

    {
        const Image normals{
            .width = 2, .height = 1, .pixels = {255, 128, 255, 0, 255, 128, 255, 255}};
        auto nchain = render::generate_mip_chain(normals, {.mode = render::MipMode::Normal});
        REQUIRE_MESSAGE(nchain.ok(), error_of(nchain));
        REQUIRE(nchain.value().size() == 12U);
        const float nx = (static_cast<float>(nchain.value()[8]) / 255.0F) * 2.0F - 1.0F;
        const float ny = (static_cast<float>(nchain.value()[9]) / 255.0F) * 2.0F - 1.0F;
        const float nz = (static_cast<float>(nchain.value()[10]) / 255.0F) * 2.0F - 1.0F;
        const float len = std::sqrt((nx * nx) + (ny * ny) + (nz * nz));
        CHECK(std::abs(len - 1.0F) <= 0.02F);
        CHECK(nchain.value()[11] == 128);

        const Image canceling{
            .width = 2, .height = 1, .pixels = {0, 128, 128, 255, 255, 127, 127, 255}};
        auto cchain = render::generate_mip_chain(canceling, {.mode = render::MipMode::Normal});
        REQUIRE(cchain.ok());
        CHECK(std::abs(int{cchain.value()[8]} - 128) <= 1);
        CHECK(std::abs(int{cchain.value()[9]} - 128) <= 1);
        CHECK(cchain.value()[10] == 255);
    }

    {
        Image compressed{.width = 8, .height = 8, .pixels = {}};
        compressed.block_format = TextureFormat::Bc7;
        compressed.blocks = quadrant_blocks(TextureFormat::Bc7, kQuadrants);
        auto chain = render::generate_mip_chain(compressed, {.mode = render::MipMode::Srgb});
        REQUIRE_MESSAGE(chain.ok(), error_of(chain));
        CHECK(chain.value().size() == 340U);
    }
}

TEST_CASE("encode_mip_texels handles sub-4x4 BC7 and ASTC blocks and sRGB profiles") {
    constexpr Rgba kCoral{220, 120, 80, 255};
    for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
        CAPTURE(render::texture_format_name(format));
        for (const bool srgb : {false, true}) {
            CAPTURE(srgb);
            for (const auto& [w, h] : {std::pair{2U, 2U}, std::pair{1U, 1U}, std::pair{3U, 1U}}) {
                CAPTURE(w);
                CAPTURE(h);
                std::vector<std::uint8_t> rgba;
                for (std::uint32_t i = 0; i < w * h; ++i) {
                    rgba.insert(rgba.end(), kCoral.begin(), kCoral.end());
                }
                auto encoded = render::encode_mip_texels(format, w, h, rgba, srgb);
                REQUIRE_MESSAGE(encoded.ok(), error_of(encoded));
                CHECK(encoded.value().size() == 16U);
                auto decoded = render::decode_mip_texels(format, w, h, encoded.value(), srgb);
                REQUIRE_MESSAGE(decoded.ok(), error_of(decoded));
                CHECK(largest_difference(decoded.value(), rgba) <= 2);
            }
        }
        CHECK_FALSE(render::encode_mip_texels(format, 2, 2, std::vector<std::uint8_t>(12)).ok());
    }
}

TEST_CASE("KTX2 round-trips multi-level and sRGB RGBA8, BC7 and ASTC textures") {
    const Image base{.width = 8, .height = 8, .pixels = quadrant_pixels(kQuadrants)};
    const std::uint32_t levels = render::full_mip_count(8, 8);
    CHECK(levels == 4);

    for (const TextureFormat format :
         {TextureFormat::Rgba8, TextureFormat::Bc7, TextureFormat::Astc4x4}) {
        CAPTURE(render::texture_format_name(format));
        for (const bool srgb : {false, true}) {
            CAPTURE(srgb);
            const render::MipMode mode = srgb ? render::MipMode::Srgb : render::MipMode::Linear;
            auto mipped = render::with_mipmaps(base, {.mode = mode});
            REQUIRE(mipped.ok());
            Image src = std::move(mipped).value();
            src.block_format = format;
            if (render::is_compressed(format)) {
                auto chain = render::generate_mip_chain(base, {.mode = mode});
                REQUIRE(chain.ok());
                std::size_t off = 0;
                for (std::uint32_t level = 0; level < levels; ++level) {
                    const auto [mw, mh] = render::mip_size(8, 8, level);
                    const std::size_t bytes =
                        render::texture_mip_bytes(TextureFormat::Rgba8, mw, mh);
                    auto blocks = render::encode_mip_texels(
                        format, mw, mh, std::span(chain.value()).subspan(off, bytes), srgb);
                    REQUIRE_MESSAGE(blocks.ok(), error_of(blocks));
                    src.blocks.insert(src.blocks.end(), blocks.value().begin(),
                                      blocks.value().end());
                    off += bytes;
                }
                src.pixels.clear();
                src.mip_pixels.clear();
            }

            const std::string file = ktx2_of(src);
            const auto vk = static_cast<std::uint8_t>(file.at(12));
            if (format == TextureFormat::Rgba8) {
                CHECK(vk == (srgb ? 43 : 37));
            } else if (format == TextureFormat::Bc7) {
                CHECK(vk == (srgb ? 146 : 145));
            } else {
                CHECK(vk == (srgb ? 158 : 157));
            }
            CHECK(static_cast<std::uint8_t>(file.at(40)) == levels);

            auto read = render::decode_ktx2(file);
            REQUIRE_MESSAGE(read.ok(), error_of(read));
            CHECK(read.value().width == 8);
            CHECK(read.value().height == 8);
            CHECK(read.value().block_format == format);
            CHECK(read.value().mip_levels == levels);
            CHECK(read.value().srgb == srgb);
            if (render::is_compressed(format)) {
                CHECK(read.value().pixels.empty());
                CHECK(read.value().mip_pixels.empty());
                CHECK(read.value().blocks == src.blocks);
                auto level0 = render::decode_image_pixels(read.value());
                REQUIRE_MESSAGE(level0.ok(), error_of(level0));
                CHECK(level0.value().size() == 256U);
                CHECK(largest_difference(level0.value(), base.pixels) <= 2);
                Image copy = read.value();
                REQUIRE_MESSAGE(render::ensure_pixels(copy).ok(), "ensure_pixels failed");
                CHECK(copy.pixels == level0.value());
                Image bad_blocks = read.value();
                bad_blocks.blocks.pop_back();
                CHECK_FALSE(render::decode_image_pixels(bad_blocks).ok());
                CHECK_FALSE(render::ensure_pixels(bad_blocks).ok());
            } else {
                CHECK(read.value().blocks.empty());
                CHECK(read.value().pixels == src.pixels);
                CHECK(read.value().mip_pixels == src.mip_pixels);
            }
        }
    }

    auto mipped_rgba = render::with_mipmaps(base, {.mode = render::MipMode::Srgb});
    REQUIRE(mipped_rgba.ok());
    const std::string valid_multi = ktx2_of(mipped_rgba.value());
    std::string bad = valid_multi;
    put32(bad, 40, 5);
    CHECK_FALSE(render::decode_ktx2(bad).ok());
    CHECK_FALSE(render::decode_ktx2(valid_multi.substr(0, 110)).ok());
    bad = valid_multi;
    put32(bad, 80 + 24 + 8, 12);
    CHECK_FALSE(render::decode_ktx2(bad).ok());
    bad = valid_multi;
    put32(bad, 80 + 24, static_cast<std::uint32_t>(valid_multi.size() + 16));
    CHECK_FALSE(render::decode_ktx2(bad).ok());

    Image bad_rgba = mipped_rgba.value();
    bad_rgba.mip_pixels.pop_back();
    CHECK_FALSE(render::encode_ktx2(bad_rgba).ok());

    for (const TextureFormat unsupported :
         {TextureFormat::R16, TextureFormat::R8, TextureFormat::Rgba16F}) {
        CAPTURE(render::texture_format_name(unsupported));
        Image image;
        image.width = 2;
        image.height = 2;
        image.block_format = unsupported;
        image.pixels.assign(static_cast<std::size_t>(render::texture_bytes(
                                {.width = 2, .height = 2, .format = unsupported})),
                            0);
        CHECK_FALSE(render::encode_ktx2(image).ok());
    }
}

TEST_CASE("is_srgb_compatible and create_texture validate sRGB textures") {
    CHECK(render::is_srgb_compatible(TextureFormat::Rgba8));
    CHECK(render::is_srgb_compatible(TextureFormat::Bc7));
    CHECK(render::is_srgb_compatible(TextureFormat::Astc4x4));
    CHECK_FALSE(render::is_srgb_compatible(TextureFormat::Rgba16F));
    CHECK_FALSE(render::is_srgb_compatible(TextureFormat::R8));
    CHECK_FALSE(render::is_srgb_compatible(TextureFormat::R16));

    auto null = render::create_null_device();
    CHECK(null->create_texture(
                  {.width = 4, .height = 4, .format = TextureFormat::Rgba8, .srgb = true})
              .ok());
    CHECK(error_of(null->create_texture(
              {.width = 4, .height = 4, .format = TextureFormat::Rgba16F, .srgb = true})) ==
          "sRGB sampling is only supported on sampled RGBA8, BC7 and ASTC 4x4 2D textures");
    CHECK(error_of(null->create_texture(
              {.width = 4, .height = 4, .format = TextureFormat::R8, .srgb = true})) ==
          "sRGB sampling is only supported on sampled RGBA8, BC7 and ASTC 4x4 2D textures");
    CHECK(error_of(null->create_texture(
              {.width = 4, .height = 4, .format = TextureFormat::R16, .srgb = true})) ==
          "sRGB sampling is only supported on sampled RGBA8, BC7 and ASTC 4x4 2D textures");
    CHECK(error_of(null->create_texture(
              {.width = 4, .height = 4, .render_target = true, .format = TextureFormat::R16})) ==
          "only RGBA8 textures are render targets, not r16 ones");
    CHECK(error_of(null->create_texture({.width = 4,
                                         .height = 4,
                                         .render_target = true,
                                         .format = TextureFormat::Rgba8,
                                         .srgb = true})) ==
          "sRGB sampling is only supported on sampled RGBA8, BC7 and ASTC 4x4 2D textures");
    CHECK(error_of(null->create_texture({.width = 32,
                                         .height = 32,
                                         .format = TextureFormat::Rgba8,
                                         .cubes = 1,
                                         .srgb = true})) ==
          "sRGB sampling is only supported on sampled RGBA8, BC7 and ASTC 4x4 2D textures");
}

TEST_CASE("prepare_image_texture packs every upload branch") {
    auto soft = render::create_software_device();
    auto null = render::create_null_device();

    Image checker{.width = 2,
                  .height = 2,
                  .pixels = {0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255}};

    auto gen_srgb = render::prepare_image_texture(checker, *soft, Filter::Linear, true, 8, true,
                                                  render::MipMode::Srgb);
    REQUIRE_MESSAGE(gen_srgb.ok(), error_of(gen_srgb));
    CHECK(gen_srgb.value().desc.format == TextureFormat::Rgba8);
    CHECK(gen_srgb.value().desc.mip_levels == 2);
    CHECK(gen_srgb.value().desc.max_anisotropy == 8);
    CHECK(gen_srgb.value().desc.srgb);
    CHECK(gen_srgb.value().texels().size() == 20U);
    CHECK(std::abs(int{gen_srgb.value().texels()[16]} - 188) <= 2);

    auto gen_linear = render::prepare_image_texture(checker, *soft, Filter::Linear, true, 8, false,
                                                    render::MipMode::Linear);
    REQUIRE_MESSAGE(gen_linear.ok(), error_of(gen_linear));
    CHECK_FALSE(gen_linear.value().desc.srgb);
    CHECK(std::abs(int{gen_linear.value().texels()[16]} - 128) <= 2);

    Image with_mips{.width = 4, .height = 4, .pixels = std::vector<std::uint8_t>(64, 10)};
    with_mips.mip_levels = 3;
    with_mips.mip_pixels = std::vector<std::uint8_t>((4U + 1U) * 4U, 200);
    auto packed_rgba = render::prepare_image_texture(with_mips, *soft, Filter::Linear, true, 4,
                                                     false, render::MipMode::Linear);
    REQUIRE_MESSAGE(packed_rgba.ok(), error_of(packed_rgba));
    CHECK(packed_rgba.value().desc.mip_levels == 3);
    CHECK(packed_rgba.value().desc.max_anisotropy == 4);
    CHECK(packed_rgba.value().texels().size() == 84U);
    CHECK(packed_rgba.value().texels()[0] == 10);
    CHECK(packed_rgba.value().texels()[64] == 200);

    render::PreparedTexture copied = packed_rgba.value();
    REQUIRE(copied.texels().data() == copied.owned.data());
    REQUIRE(copied.texels().data() != packed_rgba.value().owned.data());
    packed_rgba.value().owned.assign(84U, 77);
    CHECK(copied.texels()[0] == 10);
    CHECK(copied.texels()[64] == 200);

    const std::array<Rgba, 4> mips_color{
        {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 255}}};
    Image compressed{.width = 8, .height = 8, .pixels = {}};
    compressed.block_format = TextureFormat::Bc7;
    compressed.mip_levels = 4;
    compressed.blocks = packed_block_mips(TextureFormat::Bc7, 8, mips_color);
    compressed.srgb = true;

    auto native_multi = render::prepare_image_texture(compressed, *null, Filter::Linear, true, 8,
                                                      true, render::MipMode::Srgb);
    REQUIRE_MESSAGE(native_multi.ok(), error_of(native_multi));
    CHECK(native_multi.value().desc.format == TextureFormat::Bc7);
    CHECK(native_multi.value().desc.mip_levels == 4);
    CHECK(native_multi.value().desc.max_anisotropy == 8);
    CHECK(native_multi.value().desc.srgb);
    CHECK(native_multi.value().texels().size() == compressed.blocks.size());

    auto native_single = render::prepare_image_texture(compressed, *null, Filter::Linear, false, 8,
                                                       true, render::MipMode::Srgb);
    REQUIRE_MESSAGE(native_single.ok(), error_of(native_single));
    CHECK(native_single.value().desc.format == TextureFormat::Bc7);
    CHECK(native_single.value().desc.mip_levels == 1);
    CHECK(native_single.value().desc.max_anisotropy == 1);
    CHECK(native_single.value().texels().size() == 64U);

    auto soft_multi = render::prepare_image_texture(compressed, *soft, Filter::Linear, true, 8,
                                                    true, render::MipMode::Srgb);
    REQUIRE_MESSAGE(soft_multi.ok(), error_of(soft_multi));
    CHECK(soft_multi.value().desc.format == TextureFormat::Rgba8);
    CHECK(soft_multi.value().desc.mip_levels == 4);
    CHECK(soft_multi.value().desc.max_anisotropy == 8);
    CHECK(soft_multi.value().desc.srgb);
    CHECK(soft_multi.value().texels().size() == 340U);
    CHECK(std::abs(int{soft_multi.value().texels()[0]} - 255) <= 2);
    CHECK(std::abs(int{soft_multi.value().texels()[256 + 1]} - 255) <= 2);

    auto soft_single = render::prepare_image_texture(compressed, *soft, Filter::Linear, false, 8,
                                                     true, render::MipMode::Srgb);
    REQUIRE_MESSAGE(soft_single.ok(), error_of(soft_single));
    CHECK(soft_single.value().desc.format == TextureFormat::Rgba8);
    CHECK(soft_single.value().desc.mip_levels == 1);
    CHECK(soft_single.value().texels().size() == 256U);
}
