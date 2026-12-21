// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

inline constexpr std::array<std::string_view, 5> kImageSuffixes{".png", ".bmp", ".jpg", ".jpeg",
                                                                ".ktx2"};
[[nodiscard]] bool is_image_path(std::string_view path);

[[nodiscard]] Result<Image> decode_image(std::string_view bytes);

[[nodiscard]] bool is_ktx2(std::string_view bytes);
[[nodiscard]] Result<Image> decode_ktx2(std::string_view bytes);
[[nodiscard]] Result<std::string> encode_ktx2(const Image& image);

[[nodiscard]] std::string texture_form_path(std::string_view texture, TextureFormat format);

[[nodiscard]] Result<std::vector<std::uint8_t>>
decode_texels(TextureFormat format, std::uint32_t width, std::uint32_t height,
              std::span<const std::uint8_t> texels, bool srgb = false);
[[nodiscard]] Result<std::vector<std::uint8_t>>
decode_mip_texels(TextureFormat format, std::uint32_t width, std::uint32_t height,
                  std::span<const std::uint8_t> texels, bool srgb = false);
[[nodiscard]] Result<std::vector<std::uint8_t>> decode_image_pixels(const Image& image);
[[nodiscard]] Result<void> ensure_pixels(Image& image);

enum class MipMode : std::uint8_t {
    Linear,
    Srgb,
    Normal,
};

struct MipOptions {
    MipMode mode = MipMode::Srgb;
    bool premultiply_alpha = true;
    std::uint32_t max_levels = 0;
};

[[nodiscard]] Result<std::vector<std::uint8_t>> generate_mip_chain(const Image& image,
                                                                   MipOptions options = {});
[[nodiscard]] Result<Image> with_mipmaps(const Image& image, MipOptions options = {});

struct PreparedTexture {
    TextureDesc desc;
    std::vector<std::uint8_t> owned;
    std::span<const std::uint8_t> borrowed;

    [[nodiscard]] std::span<const std::uint8_t> texels() const noexcept {
        return owned.empty() ? borrowed : std::span<const std::uint8_t>(owned);
    }
};

[[nodiscard]] Result<PreparedTexture>
prepare_image_texture(const Image& image, const RenderDevice& device, Filter filter, bool mipmaps,
                      std::uint8_t max_anisotropy, bool srgb = false,
                      MipMode mip_mode = MipMode::Srgb);

[[nodiscard]] Image resize_image(const Image& image, std::uint32_t width, std::uint32_t height);

[[nodiscard]] Result<std::string> encode_png(const Image& image);
[[nodiscard]] Result<std::string> encode_jpeg(const Image& image, int quality = 90);

struct Gray16 {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint16_t> values;

    bool operator==(const Gray16&) const = default;
};
[[nodiscard]] Result<Gray16> decode_gray16(std::string_view bytes);
[[nodiscard]] Result<std::string> encode_gray16_png(const Gray16& image);

[[nodiscard]] Result<std::string> inflate_zlib(std::string_view bytes, std::size_t expected = 0);

struct HdrImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> rgb;

    bool operator==(const HdrImage&) const = default;
};
[[nodiscard]] Result<HdrImage> decode_hdr(std::string_view bytes);
[[nodiscard]] Result<std::string> encode_hdr(const HdrImage& image);

[[nodiscard]] HdrImage
ambient_panorama(const Scene3D& scene, std::uint32_t width, std::uint32_t height,
                 const std::function<std::array<float, 4>(const std::array<float, 2>&)>& sky_texel);

[[nodiscard]] std::array<float, 4> sample_image(const Image& image, Filter filter, bool repeat,
                                                float u, float v, bool srgb = false);

}
