
#include "slash/render/texture_encoder.hpp"

#include "checks.hpp"

#include <algorithm>
#include <array>
#include <astcenc.h>
#include <bc7enc.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace slash::render {
namespace {

constexpr std::uint32_t kBlock = 4;
constexpr std::size_t kBlockTexels = 16;
constexpr std::size_t kBlockBytes = 16;
constexpr std::size_t kTexelBytes = 4;

std::vector<std::uint8_t> encode_bc7(std::uint32_t width, std::uint32_t height,
                                     std::span<const std::uint8_t> rgba) {
    static std::once_flag tables;
    std::call_once(tables, [] { bc7enc_compress_block_init(); });
    bc7enc_compress_block_params params{};
    bc7enc_compress_block_params_init(&params);
    bc7enc_compress_block_params_init_linear_weights(&params);
    const std::uint32_t across = (width + kBlock - 1U) / kBlock;
    const std::uint32_t down = (height + kBlock - 1U) / kBlock;
    std::vector<std::uint8_t> blocks(std::size_t{across} * down * kBlockBytes);
    std::array<std::uint8_t, kBlockTexels * kTexelBytes> texels{};
    for (std::uint32_t by = 0; by < down; ++by) {
        for (std::uint32_t bx = 0; bx < across; ++bx) {
            const std::uint32_t base_x = bx * kBlock;
            const std::uint32_t base_y = by * kBlock;
            if (base_x + kBlock <= width && base_y + kBlock <= height) {
                for (std::uint32_t y = 0; y < kBlock; ++y) {
                    const std::size_t row = (std::size_t{base_y} + y) * width;
                    std::memcpy(&texels.at(std::size_t{y} * kBlock * kTexelBytes),
                                rgba.data() + ((row + base_x) * kTexelBytes), kBlock * kTexelBytes);
                }
            } else {
                for (std::uint32_t y = 0; y < kBlock; ++y) {
                    const std::uint32_t sy = std::min(base_y + y, height - 1U);
                    const std::size_t row = std::size_t{sy} * width;
                    for (std::uint32_t x = 0; x < kBlock; ++x) {
                        const std::uint32_t sx = std::min(base_x + x, width - 1U);
                        std::memcpy(&texels.at(((std::size_t{y} * kBlock) + x) * kTexelBytes),
                                    rgba.data() + ((row + sx) * kTexelBytes), kTexelBytes);
                    }
                }
            }
            const std::size_t block = (std::size_t{by} * across) + bx;
            bc7enc_compress_block(blocks.data() + (block * kBlockBytes), texels.data(), &params);
        }
    }
    return blocks;
}

struct AstcContextDeleter {
    void operator()(astcenc_context* context) const { astcenc_context_free(context); }
};

Result<astcenc_context*> astc_encoder(bool srgb) {
    using ContextPtr = std::unique_ptr<astcenc_context, AstcContextDeleter>;
    thread_local ContextPtr ldr_context;
    thread_local ContextPtr srgb_context;
    ContextPtr& context = srgb ? srgb_context : ldr_context;
    if (context == nullptr) {
        astcenc_config config{};
        const astcenc_profile profile = srgb ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR;
        astcenc_error status =
            astcenc_config_init(profile, kBlock, kBlock, 1, ASTCENC_PRE_MEDIUM, 0, &config);
        astcenc_context* made = nullptr;
        if (status == ASTCENC_SUCCESS) {
            status = astcenc_context_alloc(&config, 1, &made, nullptr);
        }
        if (status != ASTCENC_SUCCESS) {
            return make_error(ErrorCode::PlatformFailure,
                              std::string("could not start the ASTC encoder: ") +
                                  astcenc_get_error_string(status));
        }
        context.reset(made);
    }
    return context.get();
}

Result<std::vector<std::uint8_t>> encode_astc(std::uint32_t width, std::uint32_t height,
                                              std::span<const std::uint8_t> rgba, bool srgb) {
    auto context = astc_encoder(srgb);
    if (!context) {
        return context.error();
    }
    const std::size_t blocks_x = (std::size_t{width} + kBlock - 1U) / kBlock;
    const std::size_t blocks_y = (std::size_t{height} + kBlock - 1U) / kBlock;
    std::vector<std::uint8_t> blocks(blocks_x * blocks_y * kBlockBytes);
    void* slice =
        const_cast<std::uint8_t*>(rgba.data()); // NOLINT(cppcoreguidelines-pro-type-const-cast)
    astcenc_image image{
        .dim_x = width, .dim_y = height, .dim_z = 1, .data_type = ASTCENC_TYPE_U8, .data = &slice};
    constexpr astcenc_swizzle kRgba{
        .r = ASTCENC_SWZ_R, .g = ASTCENC_SWZ_G, .b = ASTCENC_SWZ_B, .a = ASTCENC_SWZ_A};
    const astcenc_error status =
        astcenc_compress_image(context.value(), &image, &kRgba, blocks.data(), blocks.size(), 0);
    astcenc_compress_reset(context.value());
    if (status != ASTCENC_SUCCESS) {
        return make_error(ErrorCode::PlatformFailure, std::string("could not encode ASTC: ") +
                                                          astcenc_get_error_string(status));
    }
    return blocks;
}

}

Result<std::vector<std::uint8_t>> encode_mip_texels(TextureFormat format, std::uint32_t width,
                                                    std::uint32_t height,
                                                    std::span<const std::uint8_t> rgba, bool srgb) {
    if (width == 0 || height == 0 || width > kMaxTextureSize || height > kMaxTextureSize) {
        return make_error(ErrorCode::InvalidArgument,
                          "a texture is 1 to " + std::to_string(kMaxTextureSize) +
                              " pixels wide and high, not " + std::to_string(width) + "x" +
                              std::to_string(height));
    }
    const std::size_t expected = texture_mip_bytes(TextureFormat::Rgba8, width, height);
    if (rgba.size() != expected) {
        return make_error(ErrorCode::InvalidArgument,
                          "a " + std::to_string(width) + "x" + std::to_string(height) +
                              " mip takes " + std::to_string(expected) + " bytes of RGBA, not " +
                              std::to_string(rgba.size()));
    }
    switch (format) {
    case TextureFormat::Rgba8:
        break;
    case TextureFormat::Bc7:
        return encode_bc7(width, height, rgba);
    case TextureFormat::Astc4x4:
        return encode_astc(width, height, rgba, srgb);
    case TextureFormat::Rgba16F: {
        std::vector<std::uint8_t> halves(rgba.size() * 2);
        for (std::size_t i = 0; i < rgba.size(); ++i) {
            const std::uint16_t bits = float_to_half(static_cast<float>(rgba[i]) / 255.0F);
            halves[i * 2] = static_cast<std::uint8_t>(bits & 0xFFU);
            halves[(i * 2) + 1] = static_cast<std::uint8_t>(bits >> 8U);
        }
        return halves;
    }
    case TextureFormat::R8: {
        std::vector<std::uint8_t> red(std::size_t{width} * height);
        for (std::size_t i = 0; i < red.size(); ++i) {
            red[i] = rgba[i * 4];
        }
        return red;
    }
    case TextureFormat::R16: {
        std::vector<std::uint8_t> red(std::size_t{width} * height * 2U);
        for (std::size_t i = 0; i < std::size_t{width} * height; ++i) {
            const std::uint32_t value = std::uint32_t{rgba[i * 4]} * 257U;
            red[i * 2U] = static_cast<std::uint8_t>(value & 0xFFU);
            red[(i * 2U) + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
        }
        return red;
    }
    }
    return std::vector<std::uint8_t>(rgba.begin(), rgba.end());
}

Result<std::vector<std::uint8_t>> encode_texels(TextureFormat format, std::uint32_t width,
                                                std::uint32_t height,
                                                std::span<const std::uint8_t> rgba) {
    const TextureDesc desc{.width = width,
                           .height = height,
                           .filter = Filter::Linear,
                           .render_target = false,
                           .format = format};
    if (auto checked = detail::check_texture_desc(desc); !checked) {
        return checked.error();
    }
    if (auto checked = detail::check_pixels(
            {.width = width, .height = height, .filter = Filter::Linear, .render_target = false},
            rgba, false);
        !checked) {
        return checked.error();
    }
    return encode_mip_texels(format, width, height, rgba, false);
}

}
