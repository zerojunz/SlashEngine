#include "slash/scene3d/skin_statistics.hpp"

#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d {

namespace {

constexpr std::array<std::pair<FaceRegion, std::string_view>, 13> kRegionNames{{
    {FaceRegion::Forehead, "forehead"},
    {FaceRegion::BrowRidge, "brow_ridge"},
    {FaceRegion::Temples, "temples"},
    {FaceRegion::Eyes, "eyes"},
    {FaceRegion::Nose, "nose"},
    {FaceRegion::Cheeks, "cheeks"},
    {FaceRegion::Mouth, "mouth"},
    {FaceRegion::Jaw, "jaw"},
    {FaceRegion::Chin, "chin"},
    {FaceRegion::Ears, "ears"},
    {FaceRegion::Neck, "neck"},
    {FaceRegion::Scalp, "scalp"},
    {FaceRegion::Interior, "interior"},
}};

double srgb_to_linear_d(std::uint8_t byte) {
    const float s = static_cast<float>(byte) / 255.0F;
    if (s <= 0.04045F) {
        return static_cast<double>(s / 12.92F);
    }
    return static_cast<double>(slash::exp(2.4F * slash::ln((s + 0.055F) / 1.055F)));
}

double cbrt_pos(double v) {
    if (!(v > 0.0)) {
        return 0.0;
    }
    return static_cast<double>(slash::exp(slash::ln(static_cast<float>(v)) / 3.0F));
}

std::array<double, 3> linear_rgb_to_oklab(double r, double g, double b) {
    const double l = (0.4122214708 * r) + (0.5363325363 * g) + (0.0514459929 * b);
    const double m = (0.2119034982 * r) + (0.6806995451 * g) + (0.1073969566 * b);
    const double s = (0.0883024619 * r) + (0.2817188376 * g) + (0.6299787005 * b);
    const double l_ = cbrt_pos(l);
    const double m_ = cbrt_pos(m);
    const double s_ = cbrt_pos(s);
    return {
        (0.2104542553 * l_) + (0.7936177850 * m_) - (0.0040720468 * s_),
        (1.9779984951 * l_) - (2.4285922050 * m_) + (0.4505937099 * s_),
        (0.0259040371 * l_) + (0.7827717662 * m_) - (0.8086757660 * s_),
    };
}

struct RasterTexel {
    std::uint8_t region = 255;
    std::array<float, 3> pos_mm{};
};

std::vector<RasterTexel> rasterize_skin_uv(const FaceBase& base, const StandardHead& head,
                                           std::uint32_t w, std::uint32_t h) {
    std::vector<RasterTexel> grid(std::size_t{w} * h);
    if (head.model.meshes.empty() || head.model.meshes[0].surfaces.empty()) {
        return grid;
    }
    const ModelSurface& skin = head.model.meshes[0].surfaces[0];
    const std::size_t tri_count =
        skin.indices.empty() ? (skin.vertices.size() / 3U) : (skin.indices.size() / 3U);
    const auto idx_of = [&](std::size_t k) -> std::size_t {
        return skin.indices.empty() ? k : skin.indices[k];
    };
    const auto reg_of = [&](std::size_t v) -> std::uint8_t {
        return v < base.regions.size() ? static_cast<std::uint8_t>(base.regions[v]) : 255U;
    };
    for (std::size_t t = 0; t < tri_count; ++t) {
        const std::size_t i0 = idx_of(t * 3U);
        const std::size_t i1 = idx_of((t * 3U) + 1U);
        const std::size_t i2 = idx_of((t * 3U) + 2U);
        if (i0 >= skin.vertices.size() || i1 >= skin.vertices.size() ||
            i2 >= skin.vertices.size()) {
            continue;
        }
        const auto& v0 = skin.vertices[i0];
        const auto& v1 = skin.vertices[i1];
        const auto& v2 = skin.vertices[i2];
        const float x0 = v0.uv[0] * static_cast<float>(w);
        const float y0 = v0.uv[1] * static_cast<float>(h);
        const float x1 = v1.uv[0] * static_cast<float>(w);
        const float y1 = v1.uv[1] * static_cast<float>(h);
        const float x2 = v2.uv[0] * static_cast<float>(w);
        const float y2 = v2.uv[1] * static_cast<float>(h);
        const float area = ((x1 - x0) * (y2 - y0)) - ((x2 - x0) * (y1 - y0));
        if (std::abs(area) < 1e-6F) {
            continue;
        }
        const float inv_area = 1.0F / area;
        const int min_x = std::clamp(static_cast<int>(std::floor(std::min({x0, x1, x2}))), 0,
                                     static_cast<int>(w - 1U));
        const int max_x = std::clamp(static_cast<int>(std::ceil(std::max({x0, x1, x2}))), 0,
                                     static_cast<int>(w - 1U));
        const int min_y = std::clamp(static_cast<int>(std::floor(std::min({y0, y1, y2}))), 0,
                                     static_cast<int>(h - 1U));
        const int max_y = std::clamp(static_cast<int>(std::ceil(std::max({y0, y1, y2}))), 0,
                                     static_cast<int>(h - 1U));
        const std::uint8_t r0 = reg_of(i0);
        const std::uint8_t r1 = reg_of(i1);
        const std::uint8_t r2 = reg_of(i2);
        for (int py = min_y; py <= max_y; ++py) {
            const float cy = static_cast<float>(py) + 0.5F;
            for (int px = min_x; px <= max_x; ++px) {
                const float cx = static_cast<float>(px) + 0.5F;
                const float w0 = (((x1 - cx) * (y2 - cy)) - ((x2 - cx) * (y1 - cy))) * inv_area;
                const float w1 = (((x2 - cx) * (y0 - cy)) - ((x0 - cx) * (y2 - cy))) * inv_area;
                const float w2 = 1.0F - w0 - w1;
                if (w0 < -1e-4F || w1 < -1e-4F || w2 < -1e-4F) {
                    continue;
                }
                const std::size_t at =
                    (static_cast<std::size_t>(py) * w) + static_cast<std::size_t>(px);
                std::uint8_t reg = r0;
                if (w1 >= w0 && w1 >= w2) {
                    reg = r1;
                } else if (w2 >= w0 && w2 >= w1) {
                    reg = r2;
                }
                grid[at].region = reg;
                for (std::size_t a = 0; a < 3U; ++a) {
                    grid[at].pos_mm[a] =
                        ((v0.position[a] * w0) + (v1.position[a] * w1) + (v2.position[a] * w2)) *
                        1000.0F;
                }
            }
        }
    }
    return grid;
}

float dist3_mm(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    const float dx = a[0] - b[0];
    const float dy = a[1] - b[1];
    const float dz = a[2] - b[2];
    return std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
}

}

std::string_view face_region_name(FaceRegion region) {
    for (const auto& [r, name] : kRegionNames) {
        if (r == region) {
            return name;
        }
    }
    return "unknown";
}

std::optional<FaceRegion> face_region_from_name(std::string_view name) {
    for (const auto& [r, rname] : kRegionNames) {
        if (rname == name) {
            return r;
        }
    }
    return std::nullopt;
}

SkinStatistics measure_skin(const FaceBase& base, const StandardHead& head,
                            const render::Image& albedo, const render::Image& normal_or_cavity,
                            const render::Image& roughness) {
    SkinStatistics stats;
    const std::uint32_t w = albedo.width;
    const std::uint32_t h = albedo.height;
    if (w == 0U || h == 0U || albedo.pixels.size() < std::size_t{w} * h * 4U ||
        normal_or_cavity.width != w || normal_or_cavity.height != h ||
        normal_or_cavity.pixels.size() < std::size_t{w} * h * 4U || roughness.width != w ||
        roughness.height != h || roughness.pixels.size() < std::size_t{w} * h * 4U) {
        return stats;
    }

    const std::vector<RasterTexel> grid = rasterize_skin_uv(base, head, w, h);
    const std::size_t total = std::size_t{w} * h;

    double rb_diff_sum = 0.0;
    std::size_t valid_count = 0;
    for (std::size_t i = 0; i < total; ++i) {
        if (grid[i].region == 255U) {
            continue;
        }
        const std::size_t off = i * 4U;
        rb_diff_sum += std::abs(static_cast<double>(normal_or_cavity.pixels[off + 0U]) -
                                static_cast<double>(normal_or_cavity.pixels[off + 2U]));
        ++valid_count;
    }
    const bool is_normal_map =
        valid_count > 0U && (rb_diff_sum / static_cast<double>(valid_count)) > 16.0;

    std::vector<float> height(total, 1.0F);
    if (!is_normal_map) {
        for (std::size_t i = 0; i < total; ++i) {
            height[i] = static_cast<float>(normal_or_cavity.pixels[i * 4U]) / 255.0F;
        }
    } else {
        std::vector<float> gx(total, 0.0F);
        std::vector<float> gy(total, 0.0F);
        for (std::size_t i = 0; i < total; ++i) {
            if (grid[i].region == 255U) {
                continue;
            }
            const std::size_t off = i * 4U;
            const float nx =
                (static_cast<float>(normal_or_cavity.pixels[off + 0U]) / 127.5F) - 1.0F;
            const float ny =
                (static_cast<float>(normal_or_cavity.pixels[off + 1U]) / 127.5F) - 1.0F;
            const float nz = std::max(
                0.15F, (static_cast<float>(normal_or_cavity.pixels[off + 2U]) / 127.5F) - 1.0F);
            gx[i] = -nx / nz;
            gy[i] = -ny / nz;
        }
        std::vector<float> div(total, 0.0F);
        for (std::uint32_t y = 1U; y + 1U < h; ++y) {
            for (std::uint32_t x = 1U; x + 1U < w; ++x) {
                const std::size_t i = (std::size_t{y} * w) + x;
                if (grid[i].region == 255U) {
                    continue;
                }
                div[i] = 0.5F * ((gx[i + 1U] - gx[i - 1U]) + (gy[i + w] - gy[i - w]));
            }
        }
        height.assign(total, 0.0F);
        std::vector<float> next_h(total, 0.0F);
        for (int iter = 0; iter < 12; ++iter) {
            for (std::uint32_t y = 1U; y + 1U < h; ++y) {
                for (std::uint32_t x = 1U; x + 1U < w; ++x) {
                    const std::size_t i = (std::size_t{y} * w) + x;
                    if (grid[i].region == 255U) {
                        continue;
                    }
                    next_h[i] = 0.25F * (height[i - 1U] + height[i + 1U] + height[i - w] +
                                         height[i + w] - div[i]);
                }
            }
            height.swap(next_h);
        }
        float hmin = std::numeric_limits<float>::max();
        float hmax = std::numeric_limits<float>::lowest();
        for (std::size_t i = 0; i < total; ++i) {
            if (grid[i].region != 255U) {
                hmin = std::min(hmin, height[i]);
                hmax = std::max(hmax, height[i]);
            }
        }
        const float hspan = std::max(hmax - hmin, 1e-5F);
        for (std::size_t i = 0; i < total; ++i) {
            height[i] = grid[i].region != 255U ? ((height[i] - hmin) / hspan) : 1.0F;
        }
    }

    const int bg_radius = std::clamp(static_cast<int>(w / 160U), 4, 16);
    std::vector<float> bg_h(total, 1.0F);
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::size_t row = std::size_t{y} * w;
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = row + x;
            if (grid[i].region == 255U) {
                continue;
            }
            const int x0 = std::max(0, static_cast<int>(x) - bg_radius);
            const int x1 = std::min(static_cast<int>(w) - 1, static_cast<int>(x) + bg_radius);
            float sum = 0.0F;
            int cnt = 0;
            for (int nx = x0; nx <= x1; ++nx) {
                const std::size_t ni = row + static_cast<std::size_t>(nx);
                if (grid[ni].region == grid[i].region) {
                    sum += height[ni];
                    ++cnt;
                }
            }
            bg_h[i] = cnt > 0 ? (sum / static_cast<float>(cnt)) : height[i];
        }
    }
    std::vector<float> bg(total, 1.0F);
    for (std::uint32_t y = 0; y < h; ++y) {
        const int y0 = std::max(0, static_cast<int>(y) - bg_radius);
        const int y1 = std::min(static_cast<int>(h) - 1, static_cast<int>(y) + bg_radius);
        const std::size_t row = std::size_t{y} * w;
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = row + x;
            if (grid[i].region == 255U) {
                continue;
            }
            float sum = 0.0F;
            int cnt = 0;
            for (int ny = y0; ny <= y1; ++ny) {
                const std::size_t ni = (static_cast<std::size_t>(ny) * w) + x;
                if (grid[ni].region == grid[i].region) {
                    sum += bg_h[ni];
                    ++cnt;
                }
            }
            bg[i] = cnt > 0 ? (sum / static_cast<float>(cnt)) : bg_h[i];
        }
    }
    std::vector<float> bg2_h(total, 1.0F);
    for (int pass = 0; pass < 2; ++pass) {
        for (std::uint32_t y = 0; y < h; ++y) {
            const std::size_t row = std::size_t{y} * w;
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t i = row + x;
                if (grid[i].region == 255U) {
                    continue;
                }
                const int x0 = std::max(0, static_cast<int>(x) - bg_radius);
                const int x1 = std::min(static_cast<int>(w) - 1, static_cast<int>(x) + bg_radius);
                const float thresh = bg[i];
                float sum = 0.0F;
                int cnt = 0;
                for (int nx = x0; nx <= x1; ++nx) {
                    const std::size_t ni = row + static_cast<std::size_t>(nx);
                    if (grid[ni].region == grid[i].region && height[ni] >= thresh) {
                        sum += height[ni];
                        ++cnt;
                    }
                }
                bg2_h[i] = cnt > 0 ? (sum / static_cast<float>(cnt)) : bg[i];
            }
        }
        for (std::uint32_t y = 0; y < h; ++y) {
            const int y0 = std::max(0, static_cast<int>(y) - bg_radius);
            const int y1 = std::min(static_cast<int>(h) - 1, static_cast<int>(y) + bg_radius);
            const std::size_t row = std::size_t{y} * w;
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t i = row + x;
                if (grid[i].region == 255U) {
                    continue;
                }
                const float thresh = bg[i];
                float sum = 0.0F;
                float hi_v = bg[i];
                int cnt = 0;
                for (int ny = y0; ny <= y1; ++ny) {
                    const std::size_t ni = (static_cast<std::size_t>(ny) * w) + x;
                    if (grid[ni].region == grid[i].region && bg2_h[ni] >= thresh) {
                        sum += bg2_h[ni];
                        hi_v = std::max(hi_v, bg2_h[ni]);
                        ++cnt;
                    }
                }
                if (cnt > 0) {
                    const float avg = sum / static_cast<float>(cnt);
                    bg[i] = std::max(bg[i], (0.5F * avg) + (0.5F * hi_v));
                }
            }
        }
    }

    struct RegionAccum {
        std::vector<double> r_vals;
        std::vector<double> g_vals;
        std::vector<double> b_vals;
        std::vector<double> ok_l;
        std::vector<double> ok_a;
        std::vector<double> ok_b;
        std::vector<double> rough_vals;
        std::vector<double> pore_radii_mm;
        std::vector<std::array<float, 3>> pore_pos_mm;
    };
    std::array<RegionAccum, 13> accum;

    constexpr std::array<std::pair<int, int>, 8> kDirs{{
        {1, 0},
        {-1, 0},
        {0, 1},
        {0, -1},
        {1, 1},
        {-1, 1},
        {1, -1},
        {-1, -1},
    }};

    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = (std::size_t{y} * w) + x;
            const std::uint8_t reg = grid[i].region;
            if (reg >= accum.size()) {
                continue;
            }
            RegionAccum& ra = accum[reg];
            const std::size_t off = i * 4U;
            const double lr = srgb_to_linear_d(albedo.pixels[off + 0U]);
            const double lg = srgb_to_linear_d(albedo.pixels[off + 1U]);
            const double lb = srgb_to_linear_d(albedo.pixels[off + 2U]);
            ra.r_vals.push_back(lr);
            ra.g_vals.push_back(lg);
            ra.b_vals.push_back(lb);
            const auto ok = linear_rgb_to_oklab(lr, lg, lb);
            ra.ok_l.push_back(ok[0]);
            ra.ok_a.push_back(ok[1]);
            ra.ok_b.push_back(ok[2]);
            ra.rough_vals.push_back(static_cast<double>(roughness.pixels[off + 1U]) / 255.0);

            if (x == 0U || y == 0U || x + 1U >= w || y + 1U >= h) {
                continue;
            }
            const float h0 = height[i];
            const float depth = bg[i] - h0;
            const float min_depth = is_normal_map ? 0.06F : 0.18F;
            if (depth < min_depth) {
                continue;
            }
            bool is_min = true;
            for (const auto& [dx, dy] : kDirs) {
                const std::size_t ni = (static_cast<std::size_t>(static_cast<int>(y) + dy) * w) +
                                       static_cast<std::size_t>(static_cast<int>(x) + dx);
                if (grid[ni].region != reg) {
                    is_min = false;
                    break;
                }
                const float hn = height[ni];
                if (hn < h0 || (hn == h0 && ni < i)) {
                    is_min = false;
                    break;
                }
            }
            if (!is_min) {
                continue;
            }

            const float half_level = h0 + (0.5F * depth);
            const int max_step = std::clamp(static_cast<int>(w / 128U), 6, 24);
            constexpr std::array<std::pair<int, int>, 4> kAxes{{
                {1, 0},
                {0, 1},
                {1, 1},
                {1, -1},
            }};
            constexpr double kLn2 = std::numbers::ln2;

            const auto trace_ray = [&](int dx, int dy, double& out_r, int& out_step, float& out_d1,
                                       float& out_s1) -> bool {
                float prev_h = h0;
                std::array<float, 3> prev_p = grid[i].pos_mm;
                out_step = 0;
                out_d1 = 0.0F;
                out_s1 = 0.0F;
                for (int step = 1; step <= max_step; ++step) {
                    const int nx = static_cast<int>(x) + (dx * step);
                    const int ny = static_cast<int>(y) + (dy * step);
                    if (nx < 0 || ny < 0 || nx >= static_cast<int>(w) ||
                        ny >= static_cast<int>(h)) {
                        return false;
                    }
                    const std::size_t ni =
                        (static_cast<std::size_t>(ny) * w) + static_cast<std::size_t>(nx);
                    if (grid[ni].region != reg) {
                        return false;
                    }
                    const float cur_h = height[ni];
                    if (step == 1) {
                        out_d1 = std::max(0.0F, bg[i] - cur_h);
                        out_s1 = dist3_mm(grid[i].pos_mm, grid[ni].pos_mm);
                    }
                    if (cur_h >= half_level) {
                        const float denom = std::max(cur_h - prev_h, 1e-6F);
                        const float frac = std::clamp((half_level - prev_h) / denom, 0.0F, 1.0F);
                        const std::array<float, 3> hit_p{
                            prev_p[0] + (frac * (grid[ni].pos_mm[0] - prev_p[0])),
                            prev_p[1] + (frac * (grid[ni].pos_mm[1] - prev_p[1])),
                            prev_p[2] + (frac * (grid[ni].pos_mm[2] - prev_p[2]))};
                        out_r = static_cast<double>(dist3_mm(grid[i].pos_mm, hit_p));
                        out_step = step;
                        return true;
                    }
                    prev_h = cur_h;
                    prev_p = grid[ni].pos_mm;
                }
                return false;
            };

            struct AxisSample {
                double r = 0.0;
                float s_avg = 0.0F;
            };
            std::array<AxisSample, 4> resolved_samples{};
            int resolved_count = 0;
            float min_s1 = std::numeric_limits<float>::max();
            int valid_axes = 0;
            for (const auto& [dx, dy] : kAxes) {
                double rp = 0.0;
                double rn = 0.0;
                int sp = 0;
                int sn = 0;
                float dp1 = 0.0F;
                float dn1 = 0.0F;
                float s1p = 0.0F;
                float s1n = 0.0F;
                const bool ok_p = trace_ray(dx, dy, rp, sp, dp1, s1p);
                const bool ok_n = trace_ray(-dx, -dy, rn, sn, dn1, s1n);
                if (!ok_p || !ok_n) {
                    continue;
                }
                ++valid_axes;
                const float s_avg = 0.5F * (s1p + s1n);
                if (s_avg > 1e-4F) {
                    min_s1 = std::min(min_s1, s_avg);
                }
                if (sp >= 2 && sn >= 2) {
                    resolved_samples[static_cast<std::size_t>(resolved_count++)] = {0.5 * (rp + rn),
                                                                                    s_avg};
                } else {
                    const float min_d = std::max(0.05F * depth, 0.012F);
                    const float max_d = 0.94F * depth;
                    if (dp1 >= min_d && dn1 >= min_d && dp1 <= max_d && dn1 <= max_d &&
                        s_avg > 1e-4F) {
                        const float ratio = (depth * depth) / std::max(dp1 * dn1, 1e-9F);
                        const auto log_ratio = static_cast<double>(slash::ln(ratio));
                        if (log_ratio > 1e-4) {
                            const double r_g =
                                static_cast<double>(s_avg) * std::sqrt((2.0 * kLn2) / log_ratio);
                            resolved_samples[static_cast<std::size_t>(resolved_count++)] = {r_g,
                                                                                            s_avg};
                        }
                    } else if (sp >= 2) {
                        resolved_samples[static_cast<std::size_t>(resolved_count++)] = {rp, s_avg};
                    } else if (sn >= 2) {
                        resolved_samples[static_cast<std::size_t>(resolved_count++)] = {rn, s_avg};
                    }
                }
            }
            if (resolved_count > 0) {
                double sum = 0.0;
                int used = 0;
                for (int k = 0; k < resolved_count; ++k) {
                    if (resolved_samples[static_cast<std::size_t>(k)].s_avg <= (min_s1 * 1.45F)) {
                        sum += resolved_samples[static_cast<std::size_t>(k)].r;
                        ++used;
                    }
                }
                if (used == 0) {
                    for (int k = 0; k < resolved_count; ++k) {
                        sum += resolved_samples[static_cast<std::size_t>(k)].r;
                    }
                    used = resolved_count;
                }
                ra.pore_radii_mm.push_back(sum / static_cast<double>(used));
                ra.pore_pos_mm.push_back(grid[i].pos_mm);
            } else if (valid_axes >= 2 && min_s1 < std::numeric_limits<float>::max()) {
                const double log_floor =
                    static_cast<double>(slash::ln(std::max(depth / 0.006F, 2.0F)));
                const double r_est =
                    static_cast<double>(min_s1) * std::sqrt(kLn2 / std::max(log_floor, 1e-4));
                ra.pore_radii_mm.push_back(r_est);
                ra.pore_pos_mm.push_back(grid[i].pos_mm);
            }
        }
    }

    for (std::size_t r = 0; r < accum.size(); ++r) {
        const RegionAccum& ra = accum[r];
        if (ra.r_vals.empty()) {
            continue;
        }
        const double inv_n = 1.0 / static_cast<double>(ra.r_vals.size());
        RegionSkin rs;
        rs.colour_mean = {static_cast<real_t>(ordered_sum(ra.r_vals) * inv_n),
                          static_cast<real_t>(ordered_sum(ra.g_vals) * inv_n),
                          static_cast<real_t>(ordered_sum(ra.b_vals) * inv_n)};
        const double ml = ordered_sum(ra.ok_l) * inv_n;
        const double ma = ordered_sum(ra.ok_a) * inv_n;
        const double mb = ordered_sum(ra.ok_b) * inv_n;
        std::vector<double> sq_dists;
        sq_dists.reserve(ra.ok_l.size());
        for (std::size_t k = 0; k < ra.ok_l.size(); ++k) {
            const double dl = ra.ok_l[k] - ml;
            const double da = ra.ok_a[k] - ma;
            const double db = ra.ok_b[k] - mb;
            sq_dists.push_back((dl * dl) + (da * da) + (db * db));
        }
        rs.colour_spread = std::sqrt(ordered_sum(sq_dists) * inv_n);
        rs.gloss = 1.0 - (ordered_sum(ra.rough_vals) * inv_n);

        if (!ra.pore_radii_mm.empty()) {
            std::vector<double> sorted_r = ra.pore_radii_mm;
            std::ranges::sort(sorted_r);
            const std::size_t mid = sorted_r.size() / 2U;
            rs.pore_mm = (sorted_r.size() % 2U == 1U)
                             ? sorted_r[mid]
                             : (0.5 * (sorted_r[mid - 1U] + sorted_r[mid]));
        }
        if (ra.pore_pos_mm.size() >= 2U) {
            constexpr float kCell = 2.0F;
            using CellKey = std::array<std::int32_t, 3>;
            std::map<CellKey, std::vector<std::size_t>> cells;
            for (std::size_t k = 0; k < ra.pore_pos_mm.size(); ++k) {
                const auto& p = ra.pore_pos_mm[k];
                const CellKey ck{static_cast<std::int32_t>(std::floor(p[0] / kCell)),
                                 static_cast<std::int32_t>(std::floor(p[1] / kCell)),
                                 static_cast<std::int32_t>(std::floor(p[2] / kCell))};
                cells[ck].push_back(k);
            }
            std::vector<double> nn_dists;
            nn_dists.reserve(ra.pore_pos_mm.size());
            for (std::size_t k = 0; k < ra.pore_pos_mm.size(); ++k) {
                const auto& p = ra.pore_pos_mm[k];
                const CellKey ck{static_cast<std::int32_t>(std::floor(p[0] / kCell)),
                                 static_cast<std::int32_t>(std::floor(p[1] / kCell)),
                                 static_cast<std::int32_t>(std::floor(p[2] / kCell))};
                float best = std::numeric_limits<float>::max();
                for (std::int32_t dz = -1; dz <= 1; ++dz) {
                    for (std::int32_t dy = -1; dy <= 1; ++dy) {
                        for (std::int32_t dx = -1; dx <= 1; ++dx) {
                            const auto it = cells.find({ck[0] + dx, ck[1] + dy, ck[2] + dz});
                            if (it == cells.end()) {
                                continue;
                            }
                            for (const std::size_t other : it->second) {
                                if (other == k) {
                                    continue;
                                }
                                const float d = dist3_mm(p, ra.pore_pos_mm[other]);
                                if (d > 1e-4F && d < best) {
                                    best = d;
                                }
                            }
                        }
                    }
                }
                if (best < std::numeric_limits<float>::max()) {
                    nn_dists.push_back(static_cast<double>(best));
                }
            }
            if (!nn_dists.empty()) {
                rs.pore_spacing_mm = ordered_sum(nn_dists) / static_cast<double>(nn_dists.size());
            }
        }
        stats.regions.emplace_back(std::string(face_region_name(static_cast<FaceRegion>(r))), rs);
    }
    return stats;
}

std::vector<std::string> skin_outside(const SkinStatistics& painted,
                                      const SkinStatistics& reference, double widen) {
    std::vector<std::string> out;
    const double w = std::max(0.0, widen);
    const auto outside_scalar = [&](double val, double ref) {
        if (ref <= 1e-9) {
            return false;
        }
        const double lo = ref * (1.0 - w);
        const double hi = ref * (1.0 + w);
        return val < lo || val > hi;
    };
    for (const auto& [rname, ref] : reference.regions) {
        const auto it = std::ranges::find_if(
            painted.regions, [&](const auto& entry) { return entry.first == rname; });
        if (it == painted.regions.end()) {
            continue;
        }
        const RegionSkin& p = it->second;
        if (outside_scalar(p.pore_mm, ref.pore_mm)) {
            out.push_back(rname + ".pore_mm");
        }
        if (outside_scalar(p.pore_spacing_mm, ref.pore_spacing_mm)) {
            out.push_back(rname + ".pore_spacing_mm");
        }
        if (ref.colour_spread > 0.005 && outside_scalar(p.colour_spread, ref.colour_spread)) {
            out.push_back(rname + ".colour_spread");
        }
        if (outside_scalar(p.gloss, ref.gloss)) {
            out.push_back(rname + ".gloss");
        }
        const auto ok_p = linear_rgb_to_oklab(static_cast<double>(p.colour_mean.x),
                                              static_cast<double>(p.colour_mean.y),
                                              static_cast<double>(p.colour_mean.z));
        const auto ok_r = linear_rgb_to_oklab(static_cast<double>(ref.colour_mean.x),
                                              static_cast<double>(ref.colour_mean.y),
                                              static_cast<double>(ref.colour_mean.z));
        const double de = std::sqrt(((ok_p[0] - ok_r[0]) * (ok_p[0] - ok_r[0])) +
                                    ((ok_p[1] - ok_r[1]) * (ok_p[1] - ok_r[1])) +
                                    ((ok_p[2] - ok_r[2]) * (ok_p[2] - ok_r[2])));
        if (de > 0.08 * (1.0 + w)) {
            out.push_back(rname + ".colour_mean");
        }
    }
    return out;
}

}
