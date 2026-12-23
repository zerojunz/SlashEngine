#pragma once

#include "slash/render/device.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace slash::render::detail {

struct YuvUniforms {
    std::array<float, 4> row_r{};
    std::array<float, 4> row_g{};
    std::array<float, 4> row_b{};
    std::array<float, 4> inv_size{};
    std::array<float, 4> chroma_params{};
};

static_assert(sizeof(YuvUniforms) == 80);

struct YuvPlaneSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

[[nodiscard]] YuvPlaneSize yuv_chroma_size(const YuvUpload& yuv) noexcept;
[[nodiscard]] Result<void> check_yuv_upload(const YuvUpload& yuv, const TextureDesc& target_desc,
                                            TextureId target, bool require_render_target = true);
[[nodiscard]] YuvUniforms yuv_uniforms(const YuvUpload& yuv, bool to_linear = false) noexcept;
void pack_yuv_plane(const void* plane, std::ptrdiff_t stride, std::uint32_t width,
                    std::uint32_t height, std::size_t bpp, std::vector<std::uint8_t>& out);
void yuv_to_rgba_cpu(const YuvUpload& yuv, Image& out);

}
