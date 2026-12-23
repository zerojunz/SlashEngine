#pragma once

#include "slash/render/device.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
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

struct YuvMipUniforms {
    std::array<std::uint32_t, 4> dims{};
    std::array<std::uint32_t, 4> flags{};
};

static_assert(sizeof(YuvMipUniforms) == 32);

enum class YuvMipPass : std::uint32_t {
    Downsample = 0U,
    Publish = 1U,
};

[[nodiscard]] constexpr std::uint32_t yuv_mip_mode_flag(MipMode mode) noexcept {
    switch (mode) {
    case MipMode::Linear:
        return 0U;
    case MipMode::Srgb:
        return 1U;
    case MipMode::Normal:
        return 2U;
    }
    return 0U;
}

struct YuvPlaneSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

[[nodiscard]] MipMode resolve_yuv_mip_mode(const TextureDesc& target_desc,
                                           std::optional<MipMode> requested) noexcept;
[[nodiscard]] YuvPlaneSize yuv_chroma_size(const YuvUpload& yuv) noexcept;
[[nodiscard]] Result<void> check_yuv_upload(const YuvUpload& yuv, const TextureDesc& target_desc,
                                            TextureId target, bool require_render_target = true);
[[nodiscard]] YuvUniforms yuv_uniforms(const YuvUpload& yuv, bool to_linear = false) noexcept;
void pack_yuv_plane(const void* plane, std::ptrdiff_t stride, std::uint32_t width,
                    std::uint32_t height, std::size_t bpp, std::vector<std::uint8_t>& out);
void yuv_to_rgba_cpu(const YuvUpload& yuv, Image& out);
[[nodiscard]] Result<std::vector<std::uint8_t>>
yuv_to_sampled_cpu_chain(const YuvUpload& yuv, const TextureDesc& target_desc,
                         bool require_render_target, std::optional<MipMode> mip_mode);

#ifdef SLASH_RENDER_TEST_HOOKS
void set_yuv_mip_rgba32f_forced_unavailable_for_test(bool forced) noexcept;
[[nodiscard]] bool yuv_mip_rgba32f_forced_unavailable_for_test() noexcept;
void record_gl_yuv_publish_fbo_for_test(std::uint32_t fbo) noexcept;
[[nodiscard]] std::uint32_t last_gl_yuv_publish_fbo_for_test() noexcept;
#endif

}
