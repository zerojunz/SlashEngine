#include "yuv.hpp"

#include "slash/render/image.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>

namespace slash::render::detail {
namespace {

constexpr int kShift = 16;
constexpr std::int64_t kHalf = std::int64_t{1} << (kShift - 1);

struct YuvWeights {
    double kr = 0.2126;
    double kb = 0.0722;
};

YuvWeights yuv_weights(YuvMatrix matrix) noexcept {
    switch (matrix) {
    case YuvMatrix::Bt601:
        return {0.299, 0.114};
    case YuvMatrix::Bt2020:
        return {0.2627, 0.0593};
    case YuvMatrix::Bt709:
    case YuvMatrix::Identity:
        break;
    }
    return {0.2126, 0.0722};
}

std::int64_t fixed(double value) {
    return std::llround(value * static_cast<double>(std::int64_t{1} << kShift));
}

std::uint8_t clamp_byte(std::int64_t value) {
    return static_cast<std::uint8_t>(std::clamp<std::int64_t>(value, 0, 255));
}

int sample_plane(const void* plane, std::ptrdiff_t stride, std::uint32_t x, std::uint32_t y,
                 bool wide) {
    const auto* row =
        static_cast<const std::uint8_t*>(plane) + (static_cast<std::ptrdiff_t>(y) * stride);
    if (wide) {
        std::uint16_t value = 0;
        std::memcpy(&value, row + (static_cast<std::size_t>(x) * 2U), sizeof(value));
        return value;
    }
    return row[x];
}

bool plane_span_fits(std::uint32_t height, std::ptrdiff_t stride,
                     std::ptrdiff_t row_bytes) noexcept {
    if (stride < row_bytes) {
        return false;
    }
    if (height <= 1U) {
        return true;
    }
    const std::ptrdiff_t max_off = std::numeric_limits<std::ptrdiff_t>::max();
    const auto rows_after_first = static_cast<std::ptrdiff_t>(height - 1U);
    return stride <= (max_off - row_bytes) / rows_after_first;
}

}

MipMode resolve_yuv_mip_mode(const TextureDesc& target_desc,
                             std::optional<MipMode> requested) noexcept {
    if (requested.has_value()) {
        return *requested;
    }
    return target_desc.srgb ? MipMode::Srgb : MipMode::Linear;
}

YuvPlaneSize yuv_chroma_size(const YuvUpload& yuv) noexcept {
    return {.width = yuv.ss_x ? (yuv.width + 1U) / 2U : yuv.width,
            .height = yuv.ss_y ? (yuv.height + 1U) / 2U : yuv.height};
}

Result<void> check_yuv_upload(const YuvUpload& yuv, const TextureDesc& target_desc,
                              TextureId target, bool require_render_target) {
    if (target_desc.cubes > 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "a reflection atlas can't receive a YUV conversion");
    }
    if (target_desc.format != TextureFormat::Rgba8) {
        return make_error(ErrorCode::InvalidArgument,
                          "YUV conversion target must be RGBA8, not " +
                              std::string(texture_format_name(target_desc.format)));
    }
    if (require_render_target && !target_desc.render_target) {
        return make_error(ErrorCode::InvalidArgument,
                          "texture " + std::to_string(static_cast<std::uint32_t>(target)) +
                              " is not a render target; create it with render_target set");
    }
    if (yuv.width == 0 || yuv.height == 0 || yuv.width > kMaxTextureSize ||
        yuv.height > kMaxTextureSize) {
        return make_error(ErrorCode::InvalidArgument,
                          "a YUV frame is 1 to " + std::to_string(kMaxTextureSize) +
                              " pixels wide and high, not " + std::to_string(yuv.width) + "x" +
                              std::to_string(yuv.height));
    }
    if (target_desc.width != yuv.width || target_desc.height != yuv.height) {
        return make_error(ErrorCode::InvalidArgument, "YUV frame " + std::to_string(yuv.width) +
                                                          "x" + std::to_string(yuv.height) +
                                                          " doesn't match target texture " +
                                                          std::to_string(target_desc.width) + "x" +
                                                          std::to_string(target_desc.height));
    }
    if (yuv.bits != 8 && yuv.bits != 10 && yuv.bits != 12) {
        return make_error(ErrorCode::InvalidArgument,
                          "YUV bit depth must be 8, 10 or 12, not " + std::to_string(yuv.bits));
    }
    if (yuv.planes[0] == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "YUV luma plane is null");
    }
    const std::size_t bpp = yuv.bits > 8 ? 2U : 1U;
    const auto y_row = static_cast<std::ptrdiff_t>(std::size_t{yuv.width} * bpp);
    if (yuv.strides[0] < y_row) {
        return make_error(ErrorCode::InvalidArgument,
                          "YUV luma stride " + std::to_string(yuv.strides[0]) +
                              " is smaller than row size " + std::to_string(y_row));
    }
    if (!plane_span_fits(yuv.height, yuv.strides[0], y_row)) {
        return make_error(ErrorCode::InvalidArgument,
                          "YUV luma stride " + std::to_string(yuv.strides[0]) +
                              " overflows plane offsets for height " + std::to_string(yuv.height));
    }
    if (!yuv.monochrome) {
        if (yuv.planes[1] == nullptr || yuv.planes[2] == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "YUV chroma plane is null");
        }
        const YuvPlaneSize chroma = yuv_chroma_size(yuv);
        if (chroma.width == 0 || chroma.height == 0) {
            return make_error(ErrorCode::InvalidArgument, "YUV chroma plane is empty");
        }
        const auto c_row = static_cast<std::ptrdiff_t>(std::size_t{chroma.width} * bpp);
        if (yuv.strides[1] < c_row) {
            return make_error(ErrorCode::InvalidArgument,
                              "YUV chroma stride " + std::to_string(yuv.strides[1]) +
                                  " is smaller than row size " + std::to_string(c_row));
        }
        if (!plane_span_fits(chroma.height, yuv.strides[1], c_row)) {
            return make_error(ErrorCode::InvalidArgument,
                              "YUV chroma stride " + std::to_string(yuv.strides[1]) +
                                  " overflows plane offsets for height " +
                                  std::to_string(chroma.height));
        }
    }
    return {};
}

YuvUniforms yuv_uniforms(const YuvUpload& yuv, bool to_linear) noexcept {
    const int extra = yuv.bits - 8;
    const auto max = static_cast<double>((1 << yuv.bits) - 1);
    const double sample_scale = yuv.bits > 8 ? 65535.0 : 255.0;
    const double y_offset = yuv.full_range ? 0.0 : static_cast<double>(16 << extra);
    const double c_offset = static_cast<double>(128 << extra);
    const double a_y = yuv.full_range ? (1.0 / max) : (1.0 / static_cast<double>(219 << extra));
    const double a_c = yuv.full_range ? (1.0 / max) : (1.0 / static_cast<double>(224 << extra));
    const double ky_s = sample_scale * a_y;
    const double off_y = -y_offset * a_y;

    const YuvPlaneSize chroma = yuv_chroma_size(yuv);
    const auto inv_w = 1.0F / static_cast<float>(yuv.width);
    const auto inv_h = 1.0F / static_cast<float>(yuv.height);
    const auto inv_cw = yuv.monochrome ? inv_w : (1.0F / static_cast<float>(chroma.width));
    const auto inv_ch = yuv.monochrome ? inv_h : (1.0F / static_cast<float>(chroma.height));
    YuvUniforms u{};
    u.inv_size = {inv_w, inv_h, inv_cw, inv_ch};
    u.chroma_params = {yuv.ss_x ? 0.5F : 1.0F, yuv.ss_y ? 0.5F : 1.0F,
                       yuv.chroma_filter == Filter::Nearest ? 1.0F : 0.0F, to_linear ? 1.0F : 0.0F};

    if (yuv.monochrome) {
        if (yuv.matrix == YuvMatrix::Identity) {
            const auto off_c = static_cast<float>((c_offset - y_offset) * a_y);
            u.row_r = {0.0F, 0.0F, 0.0F, off_c};
            u.row_g = {static_cast<float>(ky_s), 0.0F, 0.0F, static_cast<float>(off_y)};
            u.row_b = {0.0F, 0.0F, 0.0F, off_c};
        } else {
            const std::array<float, 4> row{static_cast<float>(ky_s), 0.0F, 0.0F,
                                           static_cast<float>(off_y)};
            u.row_r = row;
            u.row_g = row;
            u.row_b = row;
        }
        return u;
    }

    if (yuv.matrix == YuvMatrix::Identity) {
        u.row_r = {0.0F, 0.0F, static_cast<float>(ky_s), static_cast<float>(off_y)};
        u.row_g = {static_cast<float>(ky_s), 0.0F, 0.0F, static_cast<float>(off_y)};
        u.row_b = {0.0F, static_cast<float>(ky_s), 0.0F, static_cast<float>(off_y)};
        return u;
    }

    const YuvWeights w = yuv_weights(yuv.matrix);
    const double kg = 1.0 - w.kr - w.kb;
    const double cr_r = 2.0 * (1.0 - w.kr) * a_c;
    const double cb_b = 2.0 * (1.0 - w.kb) * a_c;
    const double cb_g = -2.0 * w.kb * (1.0 - w.kb) / kg * a_c;
    const double cr_g = -2.0 * w.kr * (1.0 - w.kr) / kg * a_c;
    u.row_r = {static_cast<float>(ky_s), 0.0F, static_cast<float>(sample_scale * cr_r),
               static_cast<float>(off_y - (c_offset * cr_r))};
    u.row_g = {static_cast<float>(ky_s), static_cast<float>(sample_scale * cb_g),
               static_cast<float>(sample_scale * cr_g),
               static_cast<float>(off_y - (c_offset * (cb_g + cr_g)))};
    u.row_b = {static_cast<float>(ky_s), static_cast<float>(sample_scale * cb_b), 0.0F,
               static_cast<float>(off_y - (c_offset * cb_b))};
    return u;
}

void pack_yuv_plane(const void* plane, std::ptrdiff_t stride, std::uint32_t width,
                    std::uint32_t height, std::size_t bpp, std::vector<std::uint8_t>& out) {
    const std::size_t row_bytes = std::size_t{width} * bpp;
    out.resize(row_bytes * std::size_t{height});
    const auto* src = static_cast<const std::uint8_t*>(plane);
    for (std::uint32_t y = 0; y < height; ++y) {
        std::memcpy(out.data() + (std::size_t{y} * row_bytes),
                    src + (static_cast<std::ptrdiff_t>(y) * stride), row_bytes);
    }
}

void yuv_to_rgba_cpu(const YuvUpload& yuv, Image& out) {
    out.width = yuv.width;
    out.height = yuv.height;
    out.pixels.resize(static_cast<std::size_t>(yuv.width) * yuv.height * 4);
    out.blocks.clear();
    out.block_format = TextureFormat::Rgba8;
    out.mip_levels = 1;
    out.mip_pixels.clear();
    out.srgb = false;
    const bool wide = yuv.bits > 8;
    const int extra = yuv.bits - 8;
    const auto max = static_cast<double>((1 << yuv.bits) - 1);
    const std::int64_t y_offset = yuv.full_range ? 0 : (16 << extra);
    const std::int64_t c_offset = 128 << extra;
    const double y_scale = yuv.full_range ? 255.0 / max : 255.0 / (219 << extra);
    const double c_scale = yuv.full_range ? 255.0 / max : 255.0 / (224 << extra);
    const YuvWeights w = yuv_weights(yuv.matrix);
    const double kg = 1.0 - w.kr - w.kb;
    const std::int64_t ky = fixed(y_scale);
    const std::int64_t cr_r = fixed(2.0 * (1.0 - w.kr) * c_scale);
    const std::int64_t cb_b = fixed(2.0 * (1.0 - w.kb) * c_scale);
    const std::int64_t cb_g = fixed(2.0 * w.kb * (1.0 - w.kb) / kg * c_scale);
    const std::int64_t cr_g = fixed(2.0 * w.kr * (1.0 - w.kr) / kg * c_scale);
    const unsigned sx = yuv.ss_x ? 1U : 0U;
    const unsigned sy = yuv.ss_y ? 1U : 0U;
    for (std::uint32_t y = 0; y < yuv.height; ++y) {
        for (std::uint32_t x = 0; x < yuv.width; ++x) {
            const std::int64_t luma =
                sample_plane(yuv.planes[0], yuv.strides[0], x, y, wide) - y_offset;
            std::int64_t u = 0;
            std::int64_t v = 0;
            if (!yuv.monochrome) {
                u = sample_plane(yuv.planes[1], yuv.strides[1], x >> sx, y >> sy, wide) - c_offset;
                v = sample_plane(yuv.planes[2], yuv.strides[1], x >> sx, y >> sy, wide) - c_offset;
            }
            std::uint8_t* pixel = &out.pixels[((static_cast<std::size_t>(y) * yuv.width) + x) * 4];
            if (yuv.matrix == YuvMatrix::Identity) {
                pixel[0] = clamp_byte(((v + c_offset - y_offset) * ky + kHalf) >> kShift);
                pixel[1] = clamp_byte((luma * ky + kHalf) >> kShift);
                pixel[2] = clamp_byte(((u + c_offset - y_offset) * ky + kHalf) >> kShift);
            } else {
                const std::int64_t base = luma * ky;
                pixel[0] = clamp_byte((base + (v * cr_r) + kHalf) >> kShift);
                pixel[1] = clamp_byte((base - (u * cb_g) - (v * cr_g) + kHalf) >> kShift);
                pixel[2] = clamp_byte((base + (u * cb_b) + kHalf) >> kShift);
            }
            pixel[3] = 255;
        }
    }
}

Result<std::vector<std::uint8_t>> yuv_to_sampled_cpu_chain(const YuvUpload& yuv,
                                                           const TextureDesc& target_desc,
                                                           bool require_render_target,
                                                           std::optional<MipMode> mip_mode) {
    Image level0;
    yuv_to_rgba_cpu(yuv, level0);
    if (require_render_target) {
        return std::move(level0.pixels);
    }
    const std::uint32_t levels = effective_mip_levels(target_desc);
    if (levels <= 1U) {
        return std::move(level0.pixels);
    }
    const MipMode mode = resolve_yuv_mip_mode(target_desc, mip_mode);
    return generate_mip_chain(level0,
                              {.mode = mode, .premultiply_alpha = false, .max_levels = levels});
}

#ifdef SLASH_RENDER_TEST_HOOKS
namespace {

bool g_yuv_mip_rgba32f_forced_unavailable = false;
std::uint32_t g_last_gl_yuv_publish_fbo = 0;

}

void set_yuv_mip_rgba32f_forced_unavailable_for_test(bool forced) noexcept {
    g_yuv_mip_rgba32f_forced_unavailable = forced;
}

bool yuv_mip_rgba32f_forced_unavailable_for_test() noexcept {
    return g_yuv_mip_rgba32f_forced_unavailable;
}

void record_gl_yuv_publish_fbo_for_test(std::uint32_t fbo) noexcept {
    g_last_gl_yuv_publish_fbo = fbo;
}

std::uint32_t last_gl_yuv_publish_fbo_for_test() noexcept {
    return g_last_gl_yuv_publish_fbo;
}
#endif

}
