#include "hzb.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace slash::render::detail {

namespace {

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

bool hzb_aabb_occluded(const Mat4& mvp, const std::array<float, 3>& low,
                       const std::array<float, 3>& high, const HzbPyramidView& hzb) noexcept {
    if (hzb.width == 0U || hzb.height == 0U || hzb.levels == 0U || hzb.data.empty()) {
        return false;
    }
    if (low[0] > high[0] || low[1] > high[1] || low[2] > high[2]) {
        return false;
    }
    const std::uint32_t levels = std::min(hzb.levels, kHzbMaxLevels);
    if (hzb.data.size() < hzb_pyramid_words(hzb.width, hzb.height)) {
        return false;
    }
    float min_u = 1.0F;
    float max_u = 0.0F;
    float min_v = 1.0F;
    float max_v = 0.0F;
    float z_max = 0.0F;
    bool first = true;
    for (std::uint32_t corner = 0U; corner < 8U; ++corner) {
        const float x = (corner & 1U) != 0U ? high[0] : low[0];
        const float y = (corner & 2U) != 0U ? high[1] : low[1];
        const float z = (corner & 4U) != 0U ? high[2] : low[2];
        const float cx = (mvp[0] * x) + (mvp[4] * y) + (mvp[8] * z) + mvp[12];
        const float cy = (mvp[1] * x) + (mvp[5] * y) + (mvp[9] * z) + mvp[13];
        const float cz = (mvp[2] * x) + (mvp[6] * y) + (mvp[10] * z) + mvp[14];
        const float cw = (mvp[3] * x) + (mvp[7] * y) + (mvp[11] * z) + mvp[15];
        if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz) || !std::isfinite(cw) ||
            !(cw > 0.0F) || cz >= cw) {
            return false;
        }
        const float ndc_x = cx / cw;
        const float ndc_y = cy / cw;
        const float ndc_z = cz / cw;
        if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y) || !std::isfinite(ndc_z) ||
            ndc_z >= 1.0F) {
            return false;
        }
        const float u = (ndc_x * 0.5F) + 0.5F;
        const float v = 0.5F - (ndc_y * 0.5F);
        if (first) {
            min_u = u;
            max_u = u;
            min_v = v;
            max_v = v;
            z_max = ndc_z;
            first = false;
        } else {
            min_u = std::min(min_u, u);
            max_u = std::max(max_u, u);
            min_v = std::min(min_v, v);
            max_v = std::max(max_v, v);
            z_max = std::max(z_max, ndc_z);
        }
    }
    if (max_u < 0.0F || min_u > 1.0F || max_v < 0.0F || min_v > 1.0F) {
        return false;
    }
    if (z_max <= 0.0F) {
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
    const float eps = std::max(1e-6F, z_max * 2e-6F);
    return (z_max + eps) < hzb_min;
}

}
