#include "slash/render/perceptual.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace slash::render {

namespace {

double srgb_to_linear_channel(double u) {
    if (u <= 0.04045) {
        return u / 12.92;
    }
    const double base = (u + 0.055) / 1.055;
    return static_cast<double>(slash::exp(slash::ln(static_cast<float>(base)) * 2.4F));
}

double cbrt_pos(double x) {
    if (!(x > 0.0)) {
        return 0.0;
    }
    return static_cast<double>(slash::exp(slash::ln(static_cast<float>(x)) * (1.0F / 3.0F)));
}

std::array<double, 3> linear_rgb_to_oklab(double r, double g, double b) {
    const double l = (0.4122214708 * r) + (0.5363325363 * g) + (0.0514459929 * b);
    const double m = (0.2119034982 * r) + (0.6806995451 * g) + (0.1073969566 * b);
    const double s = (0.0883024619 * r) + (0.2817188376 * g) + (0.6299787005 * b);
    const double lc = cbrt_pos(l);
    const double mc = cbrt_pos(m);
    const double sc = cbrt_pos(s);
    return {
        (0.2104542553 * lc) + (0.7936177850 * mc) - (0.0040720468 * sc),
        (1.9779984951 * lc) - (2.4285922050 * mc) + (0.4505937099 * sc),
        (0.0259040371 * lc) + (0.7827717662 * mc) - (0.8086757660 * sc),
    };
}

std::vector<double> gaussian_kernel(double sigma) {
    if (!(sigma > 1e-4)) {
        return {1.0};
    }
    const int rad = std::max(1, static_cast<int>(std::ceil(3.0 * sigma)));
    const std::size_t len = (2U * static_cast<std::size_t>(rad)) + 1U;
    std::vector<double> k(len, 0.0);
    for (std::size_t idx = 0; idx < len; ++idx) {
        const int i = static_cast<int>(idx) - rad;
        const double t = static_cast<double>(i) / sigma;
        k[idx] = static_cast<double>(slash::exp(static_cast<float>(-0.5 * t * t)));
    }
    const double sum = ordered_sum(k);
    if (sum > 0.0) {
        for (double& v : k) {
            v /= sum;
        }
    }
    return k;
}

std::vector<double> gaussian_deriv1_kernel(double sigma) {
    const double s = std::max(0.5, sigma);
    const int rad = std::max(1, static_cast<int>(std::ceil(3.0 * s)));
    const std::size_t len = (2U * static_cast<std::size_t>(rad)) + 1U;
    std::vector<double> k(len, 0.0);
    std::vector<double> pos;
    for (std::size_t idx = 0; idx < len; ++idx) {
        const int i = static_cast<int>(idx) - rad;
        const double t = static_cast<double>(i) / s;
        const double v = -static_cast<double>(i) *
                         static_cast<double>(slash::exp(static_cast<float>(-0.5 * t * t)));
        k[idx] = v;
        if (v > 0.0) {
            pos.push_back(v);
        }
    }
    const double norm = ordered_sum(pos);
    if (norm > 1e-12) {
        for (double& v : k) {
            v /= norm;
        }
    }
    return k;
}

std::vector<double> gaussian_deriv2_kernel(double sigma) {
    const double s = std::max(0.5, sigma);
    const int rad = std::max(1, static_cast<int>(std::ceil(3.0 * s)));
    const std::size_t len = (2U * static_cast<std::size_t>(rad)) + 1U;
    std::vector<double> k(len, 0.0);
    for (std::size_t idx = 0; idx < len; ++idx) {
        const int i = static_cast<int>(idx) - rad;
        const double t = static_cast<double>(i) / s;
        k[idx] =
            ((t * t) - 1.0) * static_cast<double>(slash::exp(static_cast<float>(-0.5 * t * t)));
    }
    const double mean = ordered_sum(k) / static_cast<double>(k.size());
    std::vector<double> pos;
    for (double& v : k) {
        v -= mean;
        if (v > 0.0) {
            pos.push_back(v);
        }
    }
    const double norm = ordered_sum(pos);
    if (norm > 1e-12) {
        for (double& v : k) {
            v /= norm;
        }
    }
    return k;
}

void convolve_h(const std::vector<double>& src, std::vector<double>& dst, std::uint32_t width,
                std::uint32_t height, const std::vector<double>& k, jobs::Pool* pool) {
    const int rad = static_cast<int>(k.size() / 2U);
    const int w = static_cast<int>(width);
    const auto row_fn = [&](std::size_t y) {
        const std::size_t row = y * width;
        for (int x = 0; x < w; ++x) {
            double s = 0.0;
            for (std::size_t ki = 0; ki < k.size(); ++ki) {
                const int xx = std::clamp(x + static_cast<int>(ki) - rad, 0, w - 1);
                s += src[row + static_cast<std::size_t>(xx)] * k[ki];
            }
            dst[row + static_cast<std::size_t>(x)] = s;
        }
    };
    if (pool != nullptr) {
        pool->parallel_for(height, row_fn);
    } else {
        for (std::size_t y = 0; y < height; ++y) {
            row_fn(y);
        }
    }
}

void convolve_v(const std::vector<double>& src, std::vector<double>& dst, std::uint32_t width,
                std::uint32_t height, const std::vector<double>& k, jobs::Pool* pool) {
    const int rad = static_cast<int>(k.size() / 2U);
    const int h = static_cast<int>(height);
    const auto row_fn = [&](std::size_t y) {
        const std::size_t row = y * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            double s = 0.0;
            for (std::size_t ki = 0; ki < k.size(); ++ki) {
                const int yy =
                    std::clamp(static_cast<int>(y) + static_cast<int>(ki) - rad, 0, h - 1);
                s += src[(static_cast<std::size_t>(yy) * width) + x] * k[ki];
            }
            dst[row + x] = s;
        }
    };
    if (pool != nullptr) {
        pool->parallel_for(height, row_fn);
    } else {
        for (std::size_t y = 0; y < height; ++y) {
            row_fn(y);
        }
    }
}

struct ImagePlanes {
    std::array<std::vector<double>, 3> rgb;
    std::vector<double> lum;
};

ImagePlanes extract_linear(const Image& img, jobs::Pool* pool) {
    const std::size_t count = static_cast<std::size_t>(img.width) * img.height;
    ImagePlanes out;
    out.rgb[0].assign(count, 0.0);
    out.rgb[1].assign(count, 0.0);
    out.rgb[2].assign(count, 0.0);
    out.lum.assign(count, 0.0);
    const bool srgb = img.srgb;
    const auto row_fn = [&](std::size_t y) {
        const std::size_t row = y * img.width;
        for (std::uint32_t x = 0; x < img.width; ++x) {
            const std::size_t idx = row + x;
            const std::size_t off = idx * 4U;
            double r = static_cast<double>(img.pixels[off + 0U]) / 255.0;
            double g = static_cast<double>(img.pixels[off + 1U]) / 255.0;
            double b = static_cast<double>(img.pixels[off + 2U]) / 255.0;
            if (srgb) {
                r = srgb_to_linear_channel(r);
                g = srgb_to_linear_channel(g);
                b = srgb_to_linear_channel(b);
            }
            out.rgb[0][idx] = r;
            out.rgb[1][idx] = g;
            out.rgb[2][idx] = b;
            out.lum[idx] = linear_rgb_to_oklab(r, g, b)[0];
        }
    };
    if (pool != nullptr) {
        pool->parallel_for(img.height, row_fn);
    } else {
        for (std::size_t y = 0; y < img.height; ++y) {
            row_fn(y);
        }
    }
    return out;
}

void compute_features(const std::vector<double>& lum, std::uint32_t width, std::uint32_t height,
                      const std::vector<double>& kg, const std::vector<double>& kd1,
                      const std::vector<double>& kd2, std::vector<double>& edge,
                      std::vector<double>& point, jobs::Pool* pool) {
    const std::size_t count = static_cast<std::size_t>(width) * height;
    std::vector<double> tmp(count, 0.0);
    std::vector<double> gx(count, 0.0);
    std::vector<double> gy(count, 0.0);
    std::vector<double> gxx(count, 0.0);
    std::vector<double> gyy(count, 0.0);

    convolve_h(lum, tmp, width, height, kd1, pool);
    convolve_v(tmp, gx, width, height, kg, pool);
    convolve_h(lum, tmp, width, height, kg, pool);
    convolve_v(tmp, gy, width, height, kd1, pool);

    convolve_h(lum, tmp, width, height, kd2, pool);
    convolve_v(tmp, gxx, width, height, kg, pool);
    convolve_h(lum, tmp, width, height, kg, pool);
    convolve_v(tmp, gyy, width, height, kd2, pool);

    edge.assign(count, 0.0);
    point.assign(count, 0.0);
    const auto row_fn = [&](std::size_t y) {
        const std::size_t row = y * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t i = row + x;
            edge[i] = std::sqrt((gx[i] * gx[i]) + (gy[i] * gy[i]));
            point[i] = std::sqrt((gxx[i] * gxx[i]) + (gyy[i] * gyy[i]));
        }
    };
    if (pool != nullptr) {
        pool->parallel_for(height, row_fn);
    } else {
        for (std::size_t y = 0; y < height; ++y) {
            row_fn(y);
        }
    }
}

bool color_matches(const Image& regions, std::size_t idx, Vec4 target) {
    const std::size_t off = idx * 4U;
    const double r = static_cast<double>(regions.pixels[off + 0U]) / 255.0;
    const double g = static_cast<double>(regions.pixels[off + 1U]) / 255.0;
    const double b = static_cast<double>(regions.pixels[off + 2U]) / 255.0;
    const double a = static_cast<double>(regions.pixels[off + 3U]) / 255.0;
    constexpr double kTol = (1.0 / 255.0) + 1e-6;
    if (std::abs(r - static_cast<double>(target.x)) > kTol ||
        std::abs(g - static_cast<double>(target.y)) > kTol ||
        std::abs(b - static_cast<double>(target.z)) > kTol) {
        return false;
    }
    if (target.w > 0.0F && std::abs(a - static_cast<double>(target.w)) > kTol) {
        return false;
    }
    return true;
}

}

double pixels_per_degree(int width_px, double sensor_width_mm, double focal_mm) {
    if (width_px <= 0 || !(sensor_width_mm > 0.0) || !(focal_mm > 0.0)) {
        return 0.0;
    }
    const auto half_fov = static_cast<double>(
        slash::atan2(static_cast<float>(0.5 * sensor_width_mm), static_cast<float>(focal_mm)));
    const double fov_deg = (2.0 * half_fov) * (180.0 / std::numbers::pi);
    if (!(fov_deg > 0.0)) {
        return 0.0;
    }
    return static_cast<double>(width_px) / fov_deg;
}

std::vector<RegionDifference>
perceptual_difference(const Image& a, const Image& b, const Image& regions,
                      std::span<const std::pair<std::string, Vec4>> region_colors,
                      double pixels_per_degree, jobs::Pool* pool) {
    std::vector<RegionDifference> results;
    results.reserve(region_colors.size());
    for (const auto& [name, col] : region_colors) {
        (void)col;
        results.push_back({.region = name});
    }

    const std::uint32_t width = a.width;
    const std::uint32_t height = a.height;
    const std::size_t count = static_cast<std::size_t>(width) * height;
    if (width == 0 || height == 0 || b.width != width || b.height != height ||
        regions.width != width || regions.height != height || a.pixels.size() < count * 4U ||
        b.pixels.size() < count * 4U || regions.pixels.size() < count * 4U) {
        return results;
    }

    const double ppd = std::max(1.0, pixels_per_degree);
    const ImagePlanes pa = extract_linear(a, pool);
    const ImagePlanes pb = extract_linear(b, pool);

    const std::vector<double> kc = gaussian_kernel(0.5 * ppd / 30.0);
    std::array<std::vector<double>, 3> blur_a;
    std::array<std::vector<double>, 3> blur_b;
    std::vector<double> tmp(count, 0.0);
    for (std::size_t ch = 0; ch < 3U; ++ch) {
        blur_a[ch].assign(count, 0.0);
        blur_b[ch].assign(count, 0.0);
        convolve_h(pa.rgb[ch], tmp, width, height, kc, pool);
        convolve_v(tmp, blur_a[ch], width, height, kc, pool);
        convolve_h(pb.rgb[ch], tmp, width, height, kc, pool);
        convolve_v(tmp, blur_b[ch], width, height, kc, pool);
    }

    const double sigma_f = std::max(0.5, 0.082 * ppd);
    const std::vector<double> kg = gaussian_kernel(sigma_f);
    const std::vector<double> kd1 = gaussian_deriv1_kernel(sigma_f);
    const std::vector<double> kd2 = gaussian_deriv2_kernel(sigma_f);
    std::vector<double> edge_a;
    std::vector<double> point_a;
    std::vector<double> edge_b;
    std::vector<double> point_b;
    compute_features(pa.lum, width, height, kg, kd1, kd2, edge_a, point_a, pool);
    compute_features(pb.lum, width, height, kg, kd1, kd2, edge_b, point_b, pool);

    std::vector<double> error_map(count, 0.0);
    const auto err_row = [&](std::size_t y) {
        const std::size_t row = y * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t i = row + x;
            const auto ok_a = linear_rgb_to_oklab(blur_a[0][i], blur_a[1][i], blur_a[2][i]);
            const auto ok_b = linear_rgb_to_oklab(blur_b[0][i], blur_b[1][i], blur_b[2][i]);
            const double da = ok_a[1] - ok_b[1];
            const double db = ok_a[2] - ok_b[2];
            const double hyab = std::abs(ok_a[0] - ok_b[0]) + std::sqrt((da * da) + (db * db));
            const double raw_c = std::min(1.0, hyab / 0.25);
            const auto sin_c = static_cast<double>(
                slash::cos_sin(static_cast<float>(0.5 * std::numbers::pi * raw_c)).y);
            const double c = sin_c * sin_c;
            const double f = std::min(1.0, (std::abs(edge_a[i] - edge_b[i]) / 0.4) +
                                               (std::abs(point_a[i] - point_b[i]) / 0.4));
            double e = 0.0;
            const auto cf = static_cast<float>(c);
            if (cf > 0.0F) {
                const double exponent = 1.0 - f;
                e = exponent <= 0.0 ? 1.0
                                    : std::clamp(static_cast<double>(slash::exp(
                                                     slash::ln(cf) * static_cast<float>(exponent))),
                                                 0.0, 1.0);
            }
            error_map[i] = e;
        }
    };
    if (pool != nullptr) {
        pool->parallel_for(height, err_row);
    } else {
        for (std::size_t y = 0; y < height; ++y) {
            err_row(y);
        }
    }

    for (std::size_t r = 0; r < region_colors.size(); ++r) {
        std::vector<double> vals;
        for (std::size_t i = 0; i < count; ++i) {
            if (color_matches(regions, i, region_colors[r].second)) {
                vals.push_back(error_map[i]);
            }
        }
        results[r].pixels = static_cast<std::uint32_t>(vals.size());
        if (!vals.empty()) {
            results[r].mean = ordered_sum(vals) / static_cast<double>(vals.size());
            std::sort(vals.begin(), vals.end());
            const std::size_t p95_idx = std::min(
                vals.size() - 1U,
                static_cast<std::size_t>(std::floor(0.95 * static_cast<double>(vals.size() - 1U))));
            results[r].p95 = vals[p95_idx];
        }
    }
    return results;
}

}
