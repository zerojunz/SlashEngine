#include "checks.hpp"

#include "slash/render/image.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace slash::render {
namespace {

constexpr std::size_t kChannels = 4;

const std::array<float, 256>& srgb_to_linear_lut() {
    static const std::array<float, 256> kLut = [] {
        std::array<float, 256> table{};
        for (std::size_t i = 0; i < 256; ++i) {
            const float s = static_cast<float>(i) / 255.0F;
            table.at(i) = s <= 0.04045F ? s / 12.92F : std::pow((s + 0.055F) / 1.055F, 2.4F);
        }
        return table;
    }();
    return kLut;
}

float linear_to_srgb(float value) {
    const float c = std::clamp(value, 0.0F, 1.0F);
    return c <= 0.0031308F ? 12.92F * c : (1.055F * std::pow(c, 1.0F / 2.4F)) - 0.055F;
}

std::uint8_t to_byte(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

std::vector<float> unpack_level0(std::span<const std::uint8_t> rgba, const MipOptions& options) {
    const std::size_t count = rgba.size() / kChannels;
    std::vector<float> out(count * kChannels);
    const auto& lut = srgb_to_linear_lut();
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t base = i * kChannels;
        const float a = static_cast<float>(rgba[base + 3]) / 255.0F;
        if (options.mode == MipMode::Normal) {
            for (std::size_t c = 0; c < 3; ++c) {
                out[base + c] = ((static_cast<float>(rgba[base + c]) / 255.0F) * 2.0F) - 1.0F;
            }
            out[base + 3] = a;
            continue;
        }
        const float scale = options.premultiply_alpha ? a : 1.0F;
        for (std::size_t c = 0; c < 3; ++c) {
            const float v = options.mode == MipMode::Srgb
                                ? lut.at(rgba[base + c])
                                : static_cast<float>(rgba[base + c]) / 255.0F;
            out[base + c] = v * scale;
        }
        out[base + 3] = a;
    }
    return out;
}

void downsample_1d(std::uint32_t src_len, std::uint32_t dst_len, std::uint32_t dst_i,
                   std::array<std::uint32_t, 3>& indices, std::array<float, 3>& weights,
                   std::size_t& tap_count) {
    if (src_len == 1U || dst_len == src_len) {
        indices = {dst_i, 0, 0};
        weights = {1.0F, 0.0F, 0.0F};
        tap_count = 1;
        return;
    }
    if (src_len % 2U == 0U) {
        const std::uint32_t base = dst_i * 2U;
        indices = {base, base + 1U, 0};
        weights = {0.5F, 0.5F, 0.0F};
        tap_count = 2;
        return;
    }
    const auto k = static_cast<double>(dst_len);
    const auto denom = static_cast<double>(src_len);
    const auto i = static_cast<double>(dst_i);
    const std::uint32_t base = dst_i * 2U;
    indices = {base, base + 1U, base + 2U};
    weights = {static_cast<float>((k - i) / denom), static_cast<float>(k / denom),
               static_cast<float>((i + 1.0) / denom)};
    tap_count = 3;
}

std::vector<float> downsample_level(std::span<const float> src, std::uint32_t src_w,
                                    std::uint32_t src_h, std::uint32_t dst_w, std::uint32_t dst_h,
                                    MipMode mode) {
    std::vector<float> horiz(std::size_t{dst_w} * src_h * kChannels, 0.0F);
    std::array<std::uint32_t, 3> indices{};
    std::array<float, 3> weights{};
    std::size_t tap_count = 0;
    for (std::uint32_t x = 0; x < dst_w; ++x) {
        downsample_1d(src_w, dst_w, x, indices, weights, tap_count);
        for (std::uint32_t y = 0; y < src_h; ++y) {
            const std::size_t src_row = std::size_t{y} * src_w;
            const std::size_t dst_at = ((std::size_t{y} * dst_w) + x) * kChannels;
            std::array<float, kChannels> sum{};
            for (std::size_t t = 0; t < tap_count; ++t) {
                const std::size_t src_at = (src_row + indices.at(t)) * kChannels;
                const float w = weights.at(t);
                for (std::size_t c = 0; c < kChannels; ++c) {
                    sum.at(c) += src[src_at + c] * w;
                }
            }
            std::memcpy(&horiz[dst_at], sum.data(), sizeof(sum));
        }
    }

    std::vector<float> dst(std::size_t{dst_w} * dst_h * kChannels, 0.0F);
    for (std::uint32_t y = 0; y < dst_h; ++y) {
        downsample_1d(src_h, dst_h, y, indices, weights, tap_count);
        for (std::uint32_t x = 0; x < dst_w; ++x) {
            const std::size_t dst_at = ((std::size_t{y} * dst_w) + x) * kChannels;
            std::array<float, kChannels> sum{};
            for (std::size_t t = 0; t < tap_count; ++t) {
                const std::size_t src_at = ((std::size_t{indices.at(t)} * dst_w) + x) * kChannels;
                const float w = weights.at(t);
                for (std::size_t c = 0; c < kChannels; ++c) {
                    sum.at(c) += horiz[src_at + c] * w;
                }
            }
            if (mode == MipMode::Normal) {
                const float len_sq = (sum[0] * sum[0]) + (sum[1] * sum[1]) + (sum[2] * sum[2]);
                if (len_sq > 1e-12F) {
                    const float inv = 1.0F / std::sqrt(len_sq);
                    sum[0] *= inv;
                    sum[1] *= inv;
                    sum[2] *= inv;
                } else {
                    sum[0] = 0.0F;
                    sum[1] = 0.0F;
                    sum[2] = 1.0F;
                }
            }
            std::memcpy(&dst[dst_at], sum.data(), sizeof(sum));
        }
    }
    return dst;
}

void pack_level(std::span<const float> src, const MipOptions& options,
                std::vector<std::uint8_t>& out) {
    const std::size_t count = src.size() / kChannels;
    const std::size_t start = out.size();
    out.resize(start + src.size());
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t base = i * kChannels;
        const std::size_t dst = start + base;
        if (options.mode == MipMode::Normal) {
            for (std::size_t c = 0; c < 3; ++c) {
                out[dst + c] = to_byte((src[base + c] * 0.5F) + 0.5F);
            }
            out[dst + 3] = to_byte(src[base + 3]);
            continue;
        }
        const float a = std::clamp(src[base + 3], 0.0F, 1.0F);
        for (std::size_t c = 0; c < 3; ++c) {
            float v = src[base + c];
            if (options.premultiply_alpha) {
                v = a > 1e-6F ? v / a : 0.0F;
            }
            if (options.mode == MipMode::Srgb) {
                v = linear_to_srgb(v);
            }
            out[dst + c] = to_byte(v);
        }
        out[dst + 3] = to_byte(a);
    }
}

}

Result<std::vector<std::uint8_t>> generate_mip_chain(const Image& image, MipOptions options) {
    auto level0 = decode_image_pixels(image);
    if (!level0) {
        return level0.error();
    }
    const std::uint32_t full = full_mip_count(image.width, image.height);
    const std::uint32_t levels =
        options.max_levels == 0 ? full : std::min(options.max_levels, full);
    const std::uint64_t total = texture_bytes({.width = image.width,
                                               .height = image.height,
                                               .filter = Filter::Linear,
                                               .render_target = false,
                                               .format = TextureFormat::Rgba8,
                                               .mip_levels = levels});
    std::vector<std::uint8_t> out;
    out.reserve(static_cast<std::size_t>(total));
    out.insert(out.end(), level0.value().begin(), level0.value().end());
    if (levels <= 1U) {
        return out;
    }

    std::vector<float> current = unpack_level0(level0.value(), options);
    std::uint32_t cur_w = image.width;
    std::uint32_t cur_h = image.height;
    for (std::uint32_t level = 1; level < levels; ++level) {
        const auto [next_w, next_h] = mip_size(image.width, image.height, level);
        std::vector<float> next =
            downsample_level(current, cur_w, cur_h, next_w, next_h, options.mode);
        pack_level(next, options, out);
        current = std::move(next);
        cur_w = next_w;
        cur_h = next_h;
    }
    return out;
}

Result<Image> with_mipmaps(const Image& image, MipOptions options) {
    auto chain = generate_mip_chain(image, options);
    if (!chain) {
        return chain.error();
    }
    const std::uint32_t full = full_mip_count(image.width, image.height);
    const std::uint32_t levels =
        options.max_levels == 0 ? full : std::min(options.max_levels, full);
    const std::size_t level0_bytes =
        texture_mip_bytes(TextureFormat::Rgba8, image.width, image.height);
    Image out{.width = image.width, .height = image.height, .pixels = {}};
    out.pixels.assign(chain.value().begin(),
                      chain.value().begin() + static_cast<std::ptrdiff_t>(level0_bytes));
    out.mip_levels = levels;
    if (levels > 1U) {
        out.mip_pixels.assign(chain.value().begin() + static_cast<std::ptrdiff_t>(level0_bytes),
                              chain.value().end());
    }
    out.srgb = options.mode == MipMode::Srgb;
    return out;
}

Result<PreparedTexture> prepare_image_texture(const Image& image, const RenderDevice& device,
                                              Filter filter, bool mipmaps,
                                              std::uint8_t max_anisotropy, bool srgb,
                                              MipMode mip_mode) {
    const std::uint8_t aniso = effective_anisotropy(
        {.filter = filter, .mipmaps = mipmaps, .max_anisotropy = max_anisotropy});
    const bool blocks = !image.blocks.empty() && device.supports(image.block_format);
    const TextureFormat format = blocks ? image.block_format : TextureFormat::Rgba8;
    PreparedTexture out;
    std::span<const std::uint8_t> texels = image.pixels;
    std::uint32_t mip_levels = 1;
    std::uint8_t desc_aniso = 1;
    if (blocks) {
        const std::span<const std::uint8_t> all_blocks(image.blocks);
        if (mipmaps && image.mip_levels > 1) {
            const TextureDesc full_desc{.width = image.width,
                                        .height = image.height,
                                        .filter = filter,
                                        .format = image.block_format,
                                        .mip_levels = image.mip_levels};
            if (all_blocks.size() == texture_bytes(full_desc)) {
                texels = all_blocks;
                mip_levels = image.mip_levels;
                desc_aniso = aniso;
            }
        }
        if (mip_levels == 1) {
            const std::size_t level0 =
                texture_mip_bytes(image.block_format, image.width, image.height);
            texels = image.mip_levels > 1 && all_blocks.size() >= level0 ? all_blocks.first(level0)
                                                                         : all_blocks;
        }
    } else if (mipmaps) {
        if (image.mip_levels > 1 && !image.pixels.empty() && !image.mip_pixels.empty()) {
            const TextureDesc full_desc{.width = image.width,
                                        .height = image.height,
                                        .filter = filter,
                                        .format = TextureFormat::Rgba8,
                                        .mip_levels = image.mip_levels};
            if (image.pixels.size() + image.mip_pixels.size() == texture_bytes(full_desc)) {
                out.owned.reserve(image.pixels.size() + image.mip_pixels.size());
                out.owned.insert(out.owned.end(), image.pixels.begin(), image.pixels.end());
                out.owned.insert(out.owned.end(), image.mip_pixels.begin(), image.mip_pixels.end());
                mip_levels = image.mip_levels;
                desc_aniso = aniso;
            }
        }
        if (mip_levels == 1 && image.mip_levels > 1 && !image.blocks.empty() &&
            is_compressed(image.block_format)) {
            const TextureDesc block_desc{.width = image.width,
                                         .height = image.height,
                                         .format = image.block_format,
                                         .mip_levels = image.mip_levels};
            if (image.blocks.size() == texture_bytes(block_desc)) {
                const TextureDesc rgba_desc{.width = image.width,
                                            .height = image.height,
                                            .format = TextureFormat::Rgba8,
                                            .mip_levels = image.mip_levels};
                out.owned.reserve(static_cast<std::size_t>(texture_bytes(rgba_desc)));
                const std::span<const std::uint8_t> all_blocks(image.blocks);
                std::size_t offset = 0;
                bool ok = true;
                for (std::uint32_t level = 0; level < image.mip_levels; ++level) {
                    const auto [w, h] = mip_size(image.width, image.height, level);
                    const std::size_t level_bytes = texture_mip_bytes(image.block_format, w, h);
                    auto decoded_mip = decode_mip_texels(
                        image.block_format, w, h, all_blocks.subspan(offset, level_bytes), srgb);
                    if (!decoded_mip) {
                        ok = false;
                        break;
                    }
                    out.owned.insert(out.owned.end(), decoded_mip.value().begin(),
                                     decoded_mip.value().end());
                    offset += level_bytes;
                }
                if (ok) {
                    mip_levels = image.mip_levels;
                    desc_aniso = aniso;
                } else {
                    out.owned.clear();
                }
            }
        }
        if (mip_levels == 1) {
            auto chain = generate_mip_chain(image, {.mode = mip_mode});
            if (!chain) {
                return chain.error();
            }
            out.owned = std::move(chain).value();
            mip_levels = full_mip_count(image.width, image.height);
            desc_aniso = aniso;
        }
    } else if (image.pixels.empty() && !image.blocks.empty()) {
        if (is_compressed(image.block_format)) {
            const std::size_t level0 =
                texture_mip_bytes(image.block_format, image.width, image.height);
            const std::span<const std::uint8_t> all_blocks(image.blocks);
            if (image.mip_levels > 1) {
                const TextureDesc block_desc{.width = image.width,
                                             .height = image.height,
                                             .format = image.block_format,
                                             .mip_levels = image.mip_levels};
                if (auto checked = detail::check_pixels(block_desc, all_blocks, false); !checked) {
                    return checked.error();
                }
            }
            const std::span<const std::uint8_t> first =
                image.mip_levels > 1 && all_blocks.size() >= level0 ? all_blocks.first(level0)
                                                                    : all_blocks;
            auto pixels =
                decode_mip_texels(image.block_format, image.width, image.height, first, srgb);
            if (!pixels) {
                return pixels.error();
            }
            out.owned = std::move(pixels).value();
        } else {
            auto pixels = decode_image_pixels(image);
            if (!pixels) {
                return pixels.error();
            }
            out.owned = std::move(pixels).value();
        }
    }
    out.desc = {.width = image.width,
                .height = image.height,
                .filter = filter,
                .render_target = false,
                .format = format,
                .mip_levels = mip_levels,
                .max_anisotropy = desc_aniso,
                .srgb = srgb};
    out.borrowed = out.owned.empty() ? texels : std::span<const std::uint8_t>{};
    return out;
}

}
