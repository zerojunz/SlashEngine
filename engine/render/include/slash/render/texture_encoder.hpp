#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace slash::render {

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_texels(TextureFormat format,
                                                              std::uint32_t width,
                                                              std::uint32_t height,
                                                              std::span<const std::uint8_t> rgba);

[[nodiscard]] Result<std::vector<std::uint8_t>>
encode_mip_texels(TextureFormat format, std::uint32_t width, std::uint32_t height,
                  std::span<const std::uint8_t> rgba, bool srgb = false);

}
