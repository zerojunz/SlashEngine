#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/world/painted_skin.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace slash::world {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTwoPi = 2.0F * kPi;

float clamp01(float v) {
    return std::clamp(v, 0.0F, 1.0F);
}

std::uint32_t lowbias32(std::uint32_t x) {
    x ^= x >> 16U;
    x *= 0x7FEB352DU;
    x ^= x >> 15U;
    x *= 0x846CA68BU;
    x ^= x >> 16U;
    return x;
}

float hash01(std::uint32_t a, std::uint32_t b, std::uint32_t seed) {
    const std::uint32_t h = lowbias32(lowbias32(a ^ seed) ^ b);
    return static_cast<float>(h >> 8U) * (1.0F / 16777216.0F);
}

float smoothstep_f(float e0, float e1, float x) {
    const float t = clamp01((x - e0) / std::max(e1 - e0, 1e-6F));
    return t * t * (3.0F - (2.0F * t));
}

float power_f(float base, float exp_v) {
    if (!(base > 0.0F)) {
        return 0.0F;
    }
    return slash::exp(exp_v * slash::ln(base));
}

float srgb_to_linear_f(float s) {
    const float v = clamp01(s);
    if (v <= 0.04045F) {
        return v / 12.92F;
    }
    return power_f((v + 0.055F) / 1.055F, 2.4F);
}

float linear_to_srgb_f(float c) {
    const float v = clamp01(c);
    if (v <= 0.0031308F) {
        return v * 12.92F;
    }
    return (1.055F * power_f(v, 1.0F / 2.4F)) - 0.055F;
}

std::uint8_t to_byte(float v) {
    const float safe = std::isfinite(v) ? clamp01(v) : 0.0F;
    return static_cast<std::uint8_t>(std::lround(safe * 255.0F));
}

float polar_band_noise(float angle, int bins, std::uint32_t seed) {
    float norm = angle / kTwoPi;
    norm -= std::floor(norm);
    const float pos = norm * static_cast<float>(bins);
    const auto i0 = static_cast<int>(std::floor(pos)) % bins;
    const int i1 = (i0 + 1) % bins;
    const float f = pos - std::floor(pos);
    const float t = f * f * (3.0F - (2.0F * f));
    const float v0 = hash01(static_cast<std::uint32_t>(i0), static_cast<std::uint32_t>(bins), seed);
    const float v1 = hash01(static_cast<std::uint32_t>(i1), static_cast<std::uint32_t>(bins), seed);
    return (v0 + ((v1 - v0) * t)) - 0.5F;
}

struct CryptBlob {
    float r = 0.5F;
    float angle = 0.0F;
    float rad_r = 0.08F;
    float rad_a = 0.14F;
    float depth = 0.25F;
};

}

render::Image paint_eye(const CharacterFace& face, int size, std::uint32_t seed, jobs::Pool* pool) {
    const int clamped_size = std::max(size, 64);
    const auto w = static_cast<std::uint32_t>((clamped_size + 1) & ~1);
    const std::uint32_t half = w / 2U;
    const std::uint32_t h = half;

    render::Image out;
    out.width = w;
    out.height = h;
    out.pixels.assign(std::size_t{w} * h * 4U, 255U);

    const std::uint32_t eff_seed = [&]() noexcept -> std::uint32_t {
        if (seed != 0U) {
            return seed;
        }
        if (face.seed != 0U) {
            return face.seed;
        }
        return 0xE7E5U;
    }();
    const float veins_strength = clamp01(face.iris.veins);
    const float limbal_strength = clamp01(face.iris.limbal_ring);

    std::vector<float> vein_mask(std::size_t{half} * h, 0.0F);
    if (veins_strength > 0.0F) {
        constexpr int kVeins = 28;
        constexpr int kSteps = 32;
        const auto half_f = static_cast<float>(half);
        for (int v = 0; v < kVeins; ++v) {
            const auto vu = static_cast<std::uint32_t>(v);
            float ang = hash01(vu, 1U, eff_seed) * kTwoPi;
            float r = 0.26F + (0.04F * hash01(vu, 2U, eff_seed));
            const float step_r = 0.024F;
            const float thick = 0.7F + (0.7F * hash01(vu, 3U, eff_seed));
            const Vec2f cs_init = slash::cos_sin(ang);
            float x0 = (0.5F + (0.48F * r * cs_init.x)) * half_f;
            float y0 = (0.5F + (0.48F * r * cs_init.y)) * half_f;
            for (int st = 0; st < kSteps; ++st) {
                const auto su = static_cast<std::uint32_t>(st);
                const float jitter = (hash01((vu * 64U) + su, 4U, eff_seed) - 0.5F) * 0.22F;
                ang += jitter;
                const float next_r = std::min(0.98F, r + step_r);
                const Vec2f cs1 = slash::cos_sin(ang);
                const float x1 = (0.5F + (0.48F * next_r * cs1.x)) * half_f;
                const float y1 = (0.5F + (0.48F * next_r * cs1.y)) * half_f;
                const float dx = x1 - x0;
                const float dy = y1 - y0;
                const float len2 = std::max((dx * dx) + (dy * dy), 1e-4F);
                const float fade =
                    smoothstep_f(0.25F, 0.42F, r) * (1.0F - smoothstep_f(0.85F, 0.99F, r));
                const float amp =
                    veins_strength * fade *
                    (0.45F +
                     (0.35F * (1.0F - (static_cast<float>(st) / static_cast<float>(kSteps)))));
                const int pad = static_cast<int>(std::ceil(thick + 1.5F));
                const int min_x = std::clamp(static_cast<int>(std::floor(std::min(x0, x1))) - pad,
                                             0, static_cast<int>(half - 1U));
                const int max_x = std::clamp(static_cast<int>(std::ceil(std::max(x0, x1))) + pad, 0,
                                             static_cast<int>(half - 1U));
                const int min_y = std::clamp(static_cast<int>(std::floor(std::min(y0, y1))) - pad,
                                             0, static_cast<int>(h - 1U));
                const int max_y = std::clamp(static_cast<int>(std::ceil(std::max(y0, y1))) + pad, 0,
                                             static_cast<int>(h - 1U));
                for (int py = min_y; py <= max_y; ++py) {
                    for (int px = min_x; px <= max_x; ++px) {
                        const float fx = static_cast<float>(px) + 0.5F - x0;
                        const float fy = static_cast<float>(py) + 0.5F - y0;
                        const float t = clamp01(((fx * dx) + (fy * dy)) / len2);
                        const float ex = fx - (t * dx);
                        const float ey = fy - (t * dy);
                        const float dist = std::sqrt((ex * ex) + (ey * ey));
                        const float cov = 1.0F - smoothstep_f(thick * 0.4F, thick + 1.0F, dist);
                        if (cov > 0.0F) {
                            float& cell = vein_mask[(static_cast<std::size_t>(py) * half) +
                                                    static_cast<std::size_t>(px)];
                            cell = std::max(cell, amp * cov);
                        }
                    }
                }
                r = next_r;
                x0 = x1;
                y0 = y1;
            }
        }
    }

    constexpr std::size_t kCryptCount = 18;
    std::array<CryptBlob, kCryptCount> crypts{};
    for (std::size_t i = 0; i < kCryptCount; ++i) {
        const auto iu = static_cast<std::uint32_t>(i);
        crypts[i].r = 0.34F + (0.44F * hash01(iu, 11U, eff_seed));
        crypts[i].angle = hash01(iu, 12U, eff_seed) * kTwoPi;
        crypts[i].rad_r = 0.05F + (0.06F * hash01(iu, 13U, eff_seed));
        crypts[i].rad_a = 0.09F + (0.12F * hash01(iu, 14U, eff_seed));
        crypts[i].depth = 0.14F + (0.14F * hash01(iu, 15U, eff_seed));
    }

    const Vec3 eye_lin{static_cast<real_t>(srgb_to_linear_f(to_float(face.eyes.x))),
                       static_cast<real_t>(srgb_to_linear_f(to_float(face.eyes.y))),
                       static_cast<real_t>(srgb_to_linear_f(to_float(face.eyes.z)))};
    const float er = to_float(eye_lin.x);
    const float eg = to_float(eye_lin.y);
    const float eb = to_float(eye_lin.z);

    const auto half_f = static_cast<float>(half);
    const auto paint_row = [&](std::size_t y) {
        const float fy = ((static_cast<float>(y) + 0.5F) / half_f) - 0.5F;
        for (std::uint32_t x = 0; x < half; ++x) {
            const float fx = ((static_cast<float>(x) + 0.5F) / half_f) - 0.5F;
            const float r = std::sqrt((fx * fx) + (fy * fy)) * 2.0F;
            const float cast = smoothstep_f(0.45F, 1.0F, r) * 0.025F;
            float sr = 0.875F + (cast * 0.5F);
            float sg = 0.865F - (cast * 0.35F);
            float sb = 0.845F - (cast * 0.85F);
            const float vm = vein_mask[(y * half) + x];
            if (vm > 0.0F) {
                const float a = clamp01(vm);
                sr = (sr * (1.0F - a)) + (0.62F * a);
                sg = (sg * (1.0F - a)) + (0.12F * a);
                sb = (sb * (1.0F - a)) + (0.14F * a);
            }
            const std::size_t off = ((y * w) + x) * 4U;
            out.pixels[off + 0U] = to_byte(linear_to_srgb_f(sr));
            out.pixels[off + 1U] = to_byte(linear_to_srgb_f(sg));
            out.pixels[off + 2U] = to_byte(linear_to_srgb_f(sb));
            out.pixels[off + 3U] = 255U;
        }

        for (std::uint32_t x = 0; x < half; ++x) {
            const float fx = ((static_cast<float>(x) + 0.5F) / half_f) - 0.5F;
            const float ix = fx / 0.48F;
            const float iy = fy / 0.48F;
            const float r = std::sqrt((ix * ix) + (iy * iy));
            const float ang = slash::atan2(iy, ix);
            const float f_coarse = polar_band_noise(ang, 48, eff_seed ^ 0x1111U);
            const float f_fine = polar_band_noise(ang + (r * 0.12F), 144, eff_seed ^ 0x2222U);
            const float fibre = (0.16F * f_coarse) + (0.10F * f_fine);

            const float col_wave = 0.40F + (0.04F * polar_band_noise(ang, 24, eff_seed ^ 0x3333U));
            const float d_col = (r - col_wave) / 0.055F;
            const float collarette = 0.16F * slash::exp(-(d_col * d_col));

            float crypt_dark = 0.0F;
            for (const CryptBlob& cb : crypts) {
                float da = ang - cb.angle;
                while (da > kPi) {
                    da -= kTwoPi;
                }
                while (da < -kPi) {
                    da += kTwoPi;
                }
                const float dr = (r - cb.r) / cb.rad_r;
                const float daf = da / cb.rad_a;
                const float q2 = (dr * dr) + (daf * daf);
                if (q2 < 4.0F) {
                    crypt_dark = std::max(crypt_dark, cb.depth * slash::exp(-q2));
                }
            }

            const float limbal_band = smoothstep_f(0.82F, 0.96F, r);
            const float limbal_mult = 1.0F - (limbal_strength * 0.97F * limbal_band);

            const float base_gain = 1.04F + fibre + collarette - crypt_dark;
            const float gain = std::max(0.005F, base_gain * limbal_mult);
            const float ir = clamp01(er * gain);
            const float ig = clamp01(eg * gain);
            const float ib = clamp01(eb * gain);

            const std::size_t off = ((y * w) + (half + x)) * 4U;
            out.pixels[off + 0U] = to_byte(linear_to_srgb_f(ir));
            out.pixels[off + 1U] = to_byte(linear_to_srgb_f(ig));
            out.pixels[off + 2U] = to_byte(linear_to_srgb_f(ib));
            out.pixels[off + 3U] = 255U;
        }
    };

    if (pool != nullptr) {
        pool->parallel_for(h, paint_row);
    } else {
        for (std::size_t y = 0; y < h; ++y) {
            paint_row(y);
        }
    }
    return out;
}

}
