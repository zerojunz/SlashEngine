#include "hzb.hpp"

#include "slash/core/bits.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace slash::render::detail {

namespace {

bool is_subnormal_f32(float v) noexcept {
    const std::uint32_t bits = slash::bit_cast<std::uint32_t>(v) & 0x7FFFFFFFU;
    return bits != 0U && (bits & 0x7F800000U) == 0U;
}

float sanitize_hzb_depth(float d) noexcept {
    return std::isfinite(d) ? d : 0.0F;
}

float read_hzb_clamped(std::span<const float> pyramid, std::uint32_t offset, std::uint32_t width,
                       std::uint32_t height, std::int32_t x, std::int32_t y) noexcept {
    const auto cx =
        static_cast<std::uint32_t>(std::clamp(x, 0, static_cast<std::int32_t>(width) - 1));
    const auto cy =
        static_cast<std::uint32_t>(std::clamp(y, 0, static_cast<std::int32_t>(height) - 1));
    return pyramid[std::size_t{offset} + (std::size_t{cy} * width) + cx];
}

}

void build_hzb_cpu(std::span<const float> depth, std::uint32_t width, std::uint32_t height,
                   std::vector<float>& out) {
    if (width == 0U || height == 0U) {
        out.clear();
        return;
    }
    const std::uint32_t levels = hzb_mip_levels(width, height);
    const auto offsets = hzb_level_offsets(width, height);
    const auto total = static_cast<std::size_t>(hzb_pyramid_words(width, height));
    out.assign(total, 0.0F);
    const std::size_t level0 = std::size_t{width} * height;
    const std::size_t copy_count = std::min(level0, depth.size());
    for (std::size_t i = 0; i < copy_count; ++i) {
        out[i] = sanitize_hzb_depth(depth[i]);
    }
    for (std::uint32_t level = 1U; level < levels; ++level) {
        const auto src = hzb_level_size(width, height, level - 1U);
        const auto dst = hzb_level_size(width, height, level);
        const std::uint32_t src_offset = offsets.at(level - 1U);
        const std::uint32_t dst_offset = offsets.at(level);
        const std::uint32_t flags = hzb_reduce_flags(src[0], src[1]);
        const bool odd_w = (flags & kHzbOddWidth) != 0U;
        const bool odd_h = (flags & kHzbOddHeight) != 0U;
        for (std::uint32_t y = 0U; y < dst[1]; ++y) {
            const auto by = static_cast<std::int32_t>(y * 2U);
            for (std::uint32_t x = 0U; x < dst[0]; ++x) {
                const auto bx = static_cast<std::int32_t>(x * 2U);
                float d = read_hzb_clamped(out, src_offset, src[0], src[1], bx, by);
                d = std::min(d, read_hzb_clamped(out, src_offset, src[0], src[1], bx + 1, by));
                d = std::min(d, read_hzb_clamped(out, src_offset, src[0], src[1], bx, by + 1));
                d = std::min(d, read_hzb_clamped(out, src_offset, src[0], src[1], bx + 1, by + 1));
                if (odd_w) {
                    d = std::min(d, read_hzb_clamped(out, src_offset, src[0], src[1], bx + 2, by));
                    d = std::min(d,
                                 read_hzb_clamped(out, src_offset, src[0], src[1], bx + 2, by + 1));
                }
                if (odd_h) {
                    d = std::min(d, read_hzb_clamped(out, src_offset, src[0], src[1], bx, by + 2));
                    d = std::min(d,
                                 read_hzb_clamped(out, src_offset, src[0], src[1], bx + 1, by + 2));
                }
                if (odd_w && odd_h) {
                    d = std::min(d,
                                 read_hzb_clamped(out, src_offset, src[0], src[1], bx + 2, by + 2));
                }
                out[std::size_t{dst_offset} + (std::size_t{y} * dst[0]) + x] = d;
            }
        }
    }
}

bool hzb_aabb_occluded(const Mat4& model, const Mat4& vp, const std::array<float, 3>& low,
                       const std::array<float, 3>& high, const HzbPyramidView& hzb) noexcept {
    if (hzb.width == 0U || hzb.height == 0U || hzb.levels == 0U || hzb.data.empty()) {
        return false;
    }
    for (std::size_t i = 0; i < 3U; ++i) {
        if (!std::isfinite(low.at(i)) || is_subnormal_f32(low.at(i)) ||
            !std::isfinite(high.at(i)) || is_subnormal_f32(high.at(i))) {
            return false;
        }
    }
    if (low[0] > high[0] || low[1] > high[1] || low[2] > high[2]) {
        return false;
    }
    for (std::size_t i = 0; i < 16U; ++i) {
        if (!std::isfinite(model.at(i)) || is_subnormal_f32(model.at(i)) ||
            !std::isfinite(vp.at(i)) || is_subnormal_f32(vp.at(i))) {
            return false;
        }
    }
    const std::uint32_t levels = std::min(hzb.levels, kHzbMaxLevels);
    if (hzb.data.size() < hzb_pyramid_words(hzb.width, hzb.height)) {
        return false;
    }
    constexpr float kDotErr = 4.0F * 1.1920929e-7F;
    constexpr float kFltMin = 1.17549435e-38F;
    constexpr float kMinCwLo = 1e-30F;
    constexpr float kMaxCwHi = 1e30F;
    float min_u = 1.0F;
    float max_u = 0.0F;
    float min_v = 1.0F;
    float max_v = 0.0F;
    float z_max = 0.0F;
    bool first = true;
    for (std::uint32_t corner = 0U; corner < 8U; ++corner) {
        const float px = (corner & 1U) != 0U ? high[0] : low[0];
        const float py = (corner & 2U) != 0U ? high[1] : low[1];
        const float pz = (corner & 4U) != 0U ? high[2] : low[2];
        const float wx0 = model[0] * px;
        const float wx1 = model[4] * py;
        const float wx2 = model[8] * pz;
        const float wx3 = model[12];
        const float wy0 = model[1] * px;
        const float wy1 = model[5] * py;
        const float wy2 = model[9] * pz;
        const float wy3 = model[13];
        const float wz0 = model[2] * px;
        const float wz1 = model[6] * py;
        const float wz2 = model[10] * pz;
        const float wz3 = model[14];
        const float ww0 = model[3] * px;
        const float ww1 = model[7] * py;
        const float ww2 = model[11] * pz;
        const float ww3 = model[15];
        const float wx = wx0 + wx1 + wx2 + wx3;
        const float wy = wy0 + wy1 + wy2 + wy3;
        const float wz = wz0 + wz1 + wz2 + wz3;
        const float ww = ww0 + ww1 + ww2 + ww3;
        const float wx_abs = std::abs(wx0) + std::abs(wx1) + std::abs(wx2) + std::abs(wx3);
        const float wy_abs = std::abs(wy0) + std::abs(wy1) + std::abs(wy2) + std::abs(wy3);
        const float wz_abs = std::abs(wz0) + std::abs(wz1) + std::abs(wz2) + std::abs(wz3);
        const float ww_abs = std::abs(ww0) + std::abs(ww1) + std::abs(ww2) + std::abs(ww3);
        if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz) || !std::isfinite(ww) ||
            is_subnormal_f32(wx) || is_subnormal_f32(wy) || is_subnormal_f32(wz) ||
            is_subnormal_f32(ww) || !std::isfinite(wx_abs) || !std::isfinite(wy_abs) ||
            !std::isfinite(wz_abs) || !std::isfinite(ww_abs)) {
            return false;
        }
        const float wx_err = (kDotErr * wx_abs) + (4.0F * kFltMin);
        const float wy_err = (kDotErr * wy_abs) + (4.0F * kFltMin);
        const float wz_err = (kDotErr * wz_abs) + (4.0F * kFltMin);
        const float ww_err = (kDotErr * ww_abs) + (4.0F * kFltMin);
        if (!std::isfinite(wx_err) || !std::isfinite(wy_err) || !std::isfinite(wz_err) ||
            !std::isfinite(ww_err)) {
            return false;
        }
        const float cx0 = vp[0] * wx;
        const float cx1 = vp[4] * wy;
        const float cx2 = vp[8] * wz;
        const float cx3 = vp[12] * ww;
        const float cy0 = vp[1] * wx;
        const float cy1 = vp[5] * wy;
        const float cy2 = vp[9] * wz;
        const float cy3 = vp[13] * ww;
        const float cz0 = vp[2] * wx;
        const float cz1 = vp[6] * wy;
        const float cz2 = vp[10] * wz;
        const float cz3 = vp[14] * ww;
        const float cw0 = vp[3] * wx;
        const float cw1 = vp[7] * wy;
        const float cw2 = vp[11] * wz;
        const float cw3 = vp[15] * ww;
        const float cx = cx0 + cx1 + cx2 + cx3;
        const float cy = cy0 + cy1 + cy2 + cy3;
        const float cz = cz0 + cz1 + cz2 + cz3;
        const float cw = cw0 + cw1 + cw2 + cw3;
        const float cx_abs = std::abs(cx0) + std::abs(cx1) + std::abs(cx2) + std::abs(cx3);
        const float cy_abs = std::abs(cy0) + std::abs(cy1) + std::abs(cy2) + std::abs(cy3);
        const float cz_abs = std::abs(cz0) + std::abs(cz1) + std::abs(cz2) + std::abs(cz3);
        const float cw_abs = std::abs(cw0) + std::abs(cw1) + std::abs(cw2) + std::abs(cw3);
        const float cx_prop = (std::abs(vp[0]) * wx_err) + (std::abs(vp[4]) * wy_err) +
                              (std::abs(vp[8]) * wz_err) + (std::abs(vp[12]) * ww_err);
        const float cy_prop = (std::abs(vp[1]) * wx_err) + (std::abs(vp[5]) * wy_err) +
                              (std::abs(vp[9]) * wz_err) + (std::abs(vp[13]) * ww_err);
        const float cz_prop = (std::abs(vp[2]) * wx_err) + (std::abs(vp[6]) * wy_err) +
                              (std::abs(vp[10]) * wz_err) + (std::abs(vp[14]) * ww_err);
        const float cw_prop = (std::abs(vp[3]) * wx_err) + (std::abs(vp[7]) * wy_err) +
                              (std::abs(vp[11]) * wz_err) + (std::abs(vp[15]) * ww_err);
        if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz) || !std::isfinite(cw) ||
            !std::isfinite(cx_abs) || !std::isfinite(cy_abs) || !std::isfinite(cz_abs) ||
            !std::isfinite(cw_abs) || !std::isfinite(cx_prop) || !std::isfinite(cy_prop) ||
            !std::isfinite(cz_prop) || !std::isfinite(cw_prop)) {
            return false;
        }
        const float cx_err = (cx_prop * (1.0F + kDotErr)) + (kDotErr * cx_abs) + (4.0F * kFltMin);
        const float cy_err = (cy_prop * (1.0F + kDotErr)) + (kDotErr * cy_abs) + (4.0F * kFltMin);
        const float cz_err = (cz_prop * (1.0F + kDotErr)) + (kDotErr * cz_abs) + (4.0F * kFltMin);
        const float cw_err = (cw_prop * (1.0F + kDotErr)) + (kDotErr * cw_abs) + (4.0F * kFltMin);
        if (!std::isfinite(cx_err) || !std::isfinite(cy_err) || !std::isfinite(cz_err) ||
            !std::isfinite(cw_err)) {
            return false;
        }
        const float cw_lo = cw - cw_err;
        const float cw_hi = cw + cw_err;
        const float cz_hi = cz + cz_err;
        if (!(cw_lo >= kMinCwLo) || !std::isfinite(cw_hi) || !(cw_hi <= kMaxCwHi) ||
            !std::isfinite(cz_hi) || cz_hi >= cw_lo) {
            return false;
        }
        const float cx_lo = cx - cx_err;
        const float cx_hi = cx + cx_err;
        const float cy_lo = cy - cy_err;
        const float cy_hi = cy + cy_err;
        const float ndc_x_lo = (cx_lo >= 0.0F) ? (cx_lo / cw_hi) : (cx_lo / cw_lo);
        const float ndc_x_hi = (cx_hi >= 0.0F) ? (cx_hi / cw_lo) : (cx_hi / cw_hi);
        const float ndc_y_lo = (cy_lo >= 0.0F) ? (cy_lo / cw_hi) : (cy_lo / cw_lo);
        const float ndc_y_hi = (cy_hi >= 0.0F) ? (cy_hi / cw_lo) : (cy_hi / cw_hi);
        const float ndc_z_raw = (cz_hi >= 0.0F) ? (cz_hi / cw_lo) : (cz_hi / cw_hi);
        const float ndc_z_hi = ndc_z_raw + std::max(1e-7F, std::abs(ndc_z_raw) * kDotErr);
        if (!std::isfinite(ndc_x_lo) || !std::isfinite(ndc_x_hi) || !std::isfinite(ndc_y_lo) ||
            !std::isfinite(ndc_y_hi) || !std::isfinite(ndc_z_hi) || ndc_z_hi >= 1.0F) {
            return false;
        }
        const float u_lo = (ndc_x_lo * 0.5F) + 0.5F;
        const float u_hi = (ndc_x_hi * 0.5F) + 0.5F;
        const float v_lo = 0.5F - (ndc_y_hi * 0.5F);
        const float v_hi = 0.5F - (ndc_y_lo * 0.5F);
        if (first) {
            min_u = u_lo;
            max_u = u_hi;
            min_v = v_lo;
            max_v = v_hi;
            z_max = ndc_z_hi;
            first = false;
        } else {
            min_u = std::min(min_u, u_lo);
            max_u = std::max(max_u, u_hi);
            min_v = std::min(min_v, v_lo);
            max_v = std::max(max_v, v_hi);
            z_max = std::max(z_max, ndc_z_hi);
        }
    }
    if (max_u < 0.0F || min_u > 1.0F || max_v < 0.0F || min_v > 1.0F) {
        return false;
    }
    if (z_max <= 0.0F || z_max >= 1.0F) {
        return false;
    }
    const auto fw = static_cast<float>(hzb.width);
    const auto fh = static_cast<float>(hzb.height);
    const auto ix0 =
        static_cast<std::uint32_t>(std::clamp(std::floor(min_u * fw), 0.0F, fw - 1.0F));
    const auto ix1 =
        static_cast<std::uint32_t>(std::clamp(std::floor(max_u * fw), 0.0F, fw - 1.0F));
    const auto iy0 =
        static_cast<std::uint32_t>(std::clamp(std::floor(min_v * fh), 0.0F, fh - 1.0F));
    const auto iy1 =
        static_cast<std::uint32_t>(std::clamp(std::floor(max_v * fh), 0.0F, fh - 1.0F));
    std::uint32_t tx0 = ix0;
    std::uint32_t tx1 = ix1;
    std::uint32_t ty0 = iy0;
    std::uint32_t ty1 = iy1;
    std::uint32_t mip_w = hzb.width;
    std::uint32_t mip_h = hzb.height;
    std::uint32_t level = 0U;
    while (level + 1U < levels && ((tx1 - tx0) > 1U || (ty1 - ty0) > 1U)) {
        ++level;
        mip_w = std::max(1U, mip_w >> 1U);
        mip_h = std::max(1U, mip_h >> 1U);
        tx0 = std::min(tx0 >> 1U, mip_w - 1U);
        tx1 = std::min(tx1 >> 1U, mip_w - 1U);
        ty0 = std::min(ty0 >> 1U, mip_h - 1U);
        ty1 = std::min(ty1 >> 1U, mip_h - 1U);
    }
    const std::size_t base = hzb.offsets.at(level);
    float hzb_min = hzb.data[base + (std::size_t{ty0} * mip_w) + tx0];
    hzb_min = std::min(hzb_min, hzb.data[base + (std::size_t{ty0} * mip_w) + tx1]);
    hzb_min = std::min(hzb_min, hzb.data[base + (std::size_t{ty1} * mip_w) + tx0]);
    hzb_min = std::min(hzb_min, hzb.data[base + (std::size_t{ty1} * mip_w) + tx1]);
    return z_max < hzb_min;
}

}
