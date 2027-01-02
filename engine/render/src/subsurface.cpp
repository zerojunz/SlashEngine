// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "subsurface.hpp"

#include "forward_post.hpp"

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <string_view>
#include <vector>

namespace slash::render {

SubsurfaceSettings subsurface_settings_from_json(const json::Value& value) {
    SubsurfaceSettings out;
    if (!value.is_object()) {
        return out;
    }
    if (const json::Value* found = value.find("quality"); found != nullptr && found->is_string()) {
        for (std::size_t i = 0; i < kSubsurfaceQualityNames.size(); ++i) {
            if (found->as_string() == kSubsurfaceQualityNames.at(i)) {
                out.quality = static_cast<SubsurfaceQuality>(i);
            }
        }
    }
    const auto number = [&](std::string_view key, float low, float high, float& field) {
        if (const json::Value* found = value.find(key); found != nullptr && found->is_number()) {
            const double read = found->as_double();
            if (read >= low && read <= high) {
                field = static_cast<float>(read);
            }
        }
    };
    number("scale", 0.0F, 1.0F, out.scale);
    number("depth_scale", 0.0F, 1.0F, out.depth_scale);
    return out;
}

}

namespace slash::render::detail {

namespace {

struct Tap {
    float weight;
    float offset;
    std::array<float, 3> skin;
};

constexpr std::array<Tap, 6> kKernel11{{
    {0.560479F, 0.0F, {0.560479F, 0.669086F, 0.784728F}},
    {0.0771802F, 0.08F, {0.0771802F, 0.113491F, 0.0793803F}},
    {0.0821904F, 0.32F, {0.0821904F, 0.0358608F, 0.0209261F}},
    {0.03639F, 0.72F, {0.03639F, 0.0130999F, 0.00643685F}},
    {0.0192831F, 1.28F, {0.0192831F, 0.00282018F, 0.00084214F}},
    {0.00471691F, 2.0F, {0.00471691F, 0.000184771F, 5.07565e-005F}},
}};
constexpr std::array<Tap, 9> kKernel17{{
    {0.536343F, 0.0F, {0.536343F, 0.624624F, 0.748867F}},
    {0.0324462F, 0.03125F, {0.0324462F, 0.0656718F, 0.0532821F}},
    {0.0582416F, 0.125F, {0.0582416F, 0.0659959F, 0.0411329F}},
    {0.0571056F, 0.28125F, {0.0571056F, 0.0287432F, 0.0172844F}},
    {0.0347317F, 0.5F, {0.0347317F, 0.0151085F, 0.00871983F}},
    {0.0216301F, 0.78125F, {0.0216301F, 0.00794618F, 0.00376991F}},
    {0.0144609F, 1.125F, {0.0144609F, 0.00317269F, 0.00106399F}},
    {0.0100386F, 1.53125F, {0.0100386F, 0.000914679F, 0.000275702F}},
    {0.00317394F, 2.0F, {0.00317394F, 0.000134823F, 3.77269e-005F}},
}};
constexpr std::array<Tap, 13> kKernel25{{
    {0.530605F, 0.0F, {0.530605F, 0.613514F, 0.739601F}},
    {0.0211412F, 0.0208333F, {0.0211412F, 0.0459286F, 0.0378196F}},
    {0.0402784F, 0.0833333F, {0.0402784F, 0.0657244F, 0.04631F}},
    {0.0493588F, 0.1875F, {0.0493588F, 0.0367726F, 0.0219485F}},
    {0.0410172F, 0.333333F, {0.0410172F, 0.0199899F, 0.0118481F}},
    {0.0263642F, 0.520833F, {0.0263642F, 0.0119715F, 0.00684598F}},
    {0.017924F, 0.75F, {0.017924F, 0.00711691F, 0.00347194F}},
    {0.0128496F, 1.02083F, {0.0128496F, 0.00356329F, 0.00132016F}},
    {0.0094389F, 1.33333F, {0.0094389F, 0.00139119F, 0.000416598F}},
    {0.00700976F, 1.6875F, {0.00700976F, 0.00049366F, 0.000151938F}},
    {0.00500364F, 2.08333F, {0.00500364F, 0.00020094F, 5.28848e-005F}},
    {0.00333804F, 2.52083F, {0.00333804F, 7.85443e-005F, 1.2945e-005F}},
    {0.000973794F, 3.0F, {0.000973794F, 1.11862e-005F, 9.43437e-007F}},
}};

std::span<const Tap> kernel_of(std::uint32_t samples) {
    if (samples == 13) {
        return kKernel25;
    }
    if (samples == 9) {
        return kKernel17;
    }
    return kKernel11;
}

std::array<float, 3> weight_of(const Tap& tap, bool skin) {
    return skin ? tap.skin : std::array<float, 3>{tap.weight, tap.weight, tap.weight};
}

float lerp(float a, float b, float t) {
    return a + (t * (b - a));
}

struct Source {
    std::span<const float> pixels;
    std::span<const float> depth;
    Float4 projection;
    int width;
    int height;

    [[nodiscard]] Float4 load(int x, int y) const {
        const int cx = std::clamp(x, 0, width - 1);
        const int cy = std::clamp(y, 0, height - 1);
        const std::size_t at = (static_cast<std::size_t>(cy) * static_cast<std::size_t>(width) +
                                static_cast<std::size_t>(cx)) *
                               4;
        return {pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
    }

    [[nodiscard]] float load_depth(int x, int y) const {
        const int cx = std::clamp(x, 0, width - 1);
        const int cy = std::clamp(y, 0, height - 1);
        return depth[(static_cast<std::size_t>(cy) * static_cast<std::size_t>(width)) +
                     static_cast<std::size_t>(cx)];
    }

    [[nodiscard]] float view_z(float raw) const {
        if (!(raw > 0.0F)) {
            return -1e6F;
        }
        const float denom = projection[0] - (raw * projection[1]);
        if (!(std::abs(denom) > 1e-20F)) {
            return -1e6F;
        }
        const float z = ((raw * projection[3]) - projection[2]) / denom;
        return std::abs(z) < 1e20F ? z : -1e6F;
    }
};

bool depth_rejected(float center_z, float sample_z) {
    const float threshold =
        std::max(0.02F, std::min(std::abs(center_z), std::abs(sample_z)) * 0.08F);
    return std::abs(sample_z - center_z) > threshold;
}

void filter(const Source& source, std::span<const Tap> kernel, std::array<float, 3>& color,
            std::array<float, 3>& divisor, int x, int y, float step, bool skin, bool vertical,
            float center_view_z) {
    const int size_axis = vertical ? source.height : source.width;
    const int center_axis = vertical ? y : x;
    const auto max_axis = static_cast<float>(size_axis - 1);
    for (std::size_t i = 1; i < kernel.size(); ++i) {
        const float raw = static_cast<float>(center_axis) +
                          (kernel[i].offset * step * static_cast<float>(size_axis));
        const float coord = std::clamp(raw, 0.0F, max_axis);
        float base_f = std::floor(coord);
        float f = coord - base_f;
        if (f < 1e-4F) {
            f = 0.0F;
        } else if (f > (1.0F - 1e-4F)) {
            base_f += 1.0F;
            f = 0.0F;
        }
        const int p0 = static_cast<int>(base_f);
        const int x0 = vertical ? x : p0;
        const int y0 = vertical ? p0 : y;
        if (depth_rejected(center_view_z, source.view_z(source.load_depth(x0, y0)))) {
            break;
        }
        Float4 sampled = source.load(x0, y0);
        if (f > 0.0F) {
            const int x1 = vertical ? x : p0 + 1;
            const int y1 = vertical ? p0 + 1 : y;
            if (depth_rejected(center_view_z, source.view_z(source.load_depth(x1, y1)))) {
                break;
            }
            const Float4 second = source.load(x1, y1);
            for (std::size_t c = 0; c < 4; ++c) {
                sampled.at(c) = lerp(sampled.at(c), second.at(c), f);
            }
        }
        if (std::abs(sampled[3]) < 0.001F) {
            break;
        }
        const std::array<float, 3> w = weight_of(kernel[i], skin);
        for (std::size_t c = 0; c < 3; ++c) {
            color.at(c) += sampled.at(c) * w.at(c);
            divisor.at(c) += w.at(c);
        }
    }
}

constexpr std::array<float, 16> kBurleyRadii{
    0.063835F, 0.200143F, 0.349582F, 0.514500F, 0.697870F, 0.903511F, 1.136420F, 1.403281F,
    1.713275F, 2.079442F, 2.521155F, 3.069029F, 3.776038F, 4.747760F, 6.253750F, 9.535895F,
};

constexpr std::array<float, 3> kBurleyW0{0.051930F, 0.108913F, 0.182156F};

constexpr std::array<std::array<float, 3>, 16> kBurleyWeights{{
    {0.051623F, 0.094634F, 0.135607F},
    {0.052200F, 0.082313F, 0.097899F},
    {0.043865F, 0.059856F, 0.059663F},
    {0.038733F, 0.046235F, 0.039322F},
    {0.035063F, 0.036774F, 0.026789F},
    {0.032219F, 0.029709F, 0.018386F},
    {0.029895F, 0.024159F, 0.012458F},
    {0.027917F, 0.019616F, 0.008181F},
    {0.026174F, 0.015764F, 0.005106F},
    {0.024585F, 0.012399F, 0.002959F},
    {0.023085F, 0.009405F, 0.001544F},
    {0.021615F, 0.006731F, 0.000693F},
    {0.020123F, 0.004392F, 0.000247F},
    {0.018575F, 0.002446F, 0.000061F},
    {0.017176F, 0.000988F, 0.000007F},
    {0.011188F, 0.000123F, 0.000000F},
}};

void filter_burley(const Source& source, std::array<float, 3>& color, std::array<float, 3>& divisor,
                   int x, int y, float step_px, bool vertical, float center_view_z) {
    const int size_axis = vertical ? source.height : source.width;
    const int center_axis = vertical ? y : x;
    const auto max_axis = static_cast<float>(size_axis - 1);
    for (std::size_t i = 0; i < kBurleyRadii.size(); ++i) {
        const float raw = static_cast<float>(center_axis) + (kBurleyRadii[i] * step_px);
        const float coord = std::clamp(raw, 0.0F, max_axis);
        float base_f = std::floor(coord);
        float f = coord - base_f;
        if (f < 1e-4F) {
            f = 0.0F;
        } else if (f > (1.0F - 1e-4F)) {
            base_f += 1.0F;
            f = 0.0F;
        }
        const int p0 = static_cast<int>(base_f);
        const int x0 = vertical ? x : p0;
        const int y0 = vertical ? p0 : y;
        if (depth_rejected(center_view_z, source.view_z(source.load_depth(x0, y0)))) {
            break;
        }
        Float4 sampled = source.load(x0, y0);
        if (f > 0.0F) {
            const int x1 = vertical ? x : p0 + 1;
            const int y1 = vertical ? p0 + 1 : y;
            if (depth_rejected(center_view_z, source.view_z(source.load_depth(x1, y1)))) {
                break;
            }
            const Float4 second = source.load(x1, y1);
            for (std::size_t c = 0; c < 4; ++c) {
                sampled.at(c) = lerp(sampled.at(c), second.at(c), f);
            }
        }
        if (std::abs(sampled[3]) < 0.001F) {
            break;
        }
        const std::array<float, 3>& w = kBurleyWeights[i];
        for (std::size_t c = 0; c < 3; ++c) {
            color.at(c) += sampled.at(c) * w.at(c);
            divisor.at(c) += w.at(c);
        }
    }
}

}

double burley_profile(double r, double d) {
    if (!(r > 0.0) || !(d > 0.0)) {
        return 0.0;
    }
    const double e1 = static_cast<double>(slash::exp(static_cast<float>(-r / d)));
    const double e3 = static_cast<double>(slash::exp(static_cast<float>(-r / (3.0 * d))));
    return (e1 + e3) / (8.0 * std::numbers::pi * d * r);
}

double burley_cdf(double r, double d) {
    if (!(r > 0.0) || !(d > 0.0)) {
        return 0.0;
    }
    const double e1 = static_cast<double>(slash::exp(static_cast<float>(-r / d)));
    const double e3 = static_cast<double>(slash::exp(static_cast<float>(-r / (3.0 * d))));
    return std::clamp(1.0 - (0.25 * e1) - (0.75 * e3), 0.0, 1.0);
}

std::array<float, 16> burley_radii(int samples) {
    std::array<float, 16> out{};
    const int n = std::clamp(samples, 1, 16);
    for (int k = 0; k < n; ++k) {
        const double q = (static_cast<double>(k) + 0.5) / static_cast<double>(n);
        double lo = 0.0;
        double hi = 40.0;
        for (int it = 0; it < 40; ++it) {
            const double mid = 0.5 * (lo + hi);
            if (burley_cdf(mid, 1.0) < q) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        out.at(static_cast<std::size_t>(k)) = static_cast<float>(0.5 * (lo + hi));
    }
    return out;
}

bool uses_subsurface(const Scene3D& scene) {
    return scene.method == RenderMethod::ForwardPlus &&
           scene.subsurface.quality != SubsurfaceQuality::Disabled && !scene.capture &&
           !scene.path_trace;
}

bool draws_subsurface(const Material3D& material) {
    return material.subsurface > 0.0F && !material.unshaded &&
           material.transparency != Transparency::Alpha && material.shader == ShaderId::None;
}

std::uint32_t subsurface_samples(SubsurfaceQuality quality) {
    switch (quality) {
    case SubsurfaceQuality::Medium:
        return 9;
    case SubsurfaceQuality::High:
        return 13;
    default:
        return 6;
    }
}

SubsurfaceUniforms subsurface_uniforms(const Scene3D& scene, std::uint32_t width,
                                       std::uint32_t height, bool down) {
    const std::array<float, 16>& m = scene.projection;
    const bool orthogonal = m[11] == 0.0F;
    const float x = m[0] - m[8] + m[12];
    const float w = m[3] - m[11] + m[15];
    const float unit_size = w != 0.0F ? x / w : 0.0F;
    SubsurfaceUniforms out;
    out.size = {width, height, down ? 1U : 0U, orthogonal ? 1U : 0U};
    out.params = {unit_size, scene.subsurface.scale, scene.subsurface.depth_scale,
                  static_cast<float>(subsurface_samples(scene.subsurface.quality))};
    out.projection = {m[10], m[11], m[14], m[15]};
    return out;
}

std::vector<float> run_subsurface_pass(const SubsurfaceUniforms& uniforms,
                                       std::span<const float> source, std::span<const float> depth,
                                       std::span<const float> diffuse) {
    const auto width = static_cast<int>(uniforms.size[0]);
    const auto height = static_cast<int>(uniforms.size[1]);
    const bool down = uniforms.size[2] != 0;
    const bool orthogonal = uniforms.size[3] != 0;
    const auto samples = static_cast<std::uint32_t>(uniforms.params[3]);
    const std::span<const Tap> kernel = kernel_of(samples);
    const Source from{.pixels = source,
                      .depth = depth,
                      .projection = uniforms.projection,
                      .width = width,
                      .height = height};
    std::vector<float> out(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t pixel =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) +
                static_cast<std::size_t>(x);
            Float4 base = from.load(x, y);
            const bool burley = base[3] < -1.5F;
            const float strength = std::abs(base[3]);
            if (burley) {
                const float d_m = std::max(0.0F, (-base[3] - 2.0F) * 0.001F);
                if (d_m > 0.0F) {
                    const float view_z = from.view_z(depth[pixel]);
                    const float depth_scale =
                        orthogonal ? uniforms.params[0] : uniforms.params[0] / -view_z;
                    const float step_px = d_m * 0.5F * depth_scale * static_cast<float>(width);
                    std::array<float, 3> divisor = kBurleyW0;
                    std::array<float, 3> color{base[0] * divisor[0], base[1] * divisor[1],
                                               base[2] * divisor[2]};
                    filter_burley(from, color, divisor, x, y, step_px, down, view_z);
                    filter_burley(from, color, divisor, x, y, -step_px, down, view_z);
                    for (std::size_t c = 0; c < 3; ++c) {
                        base.at(c) = color.at(c) / divisor.at(c);
                    }
                }
            } else if (strength > 0.0F) {
                const float view_z = from.view_z(depth[pixel]);
                const float depth_scale =
                    orthogonal ? uniforms.params[0] : uniforms.params[0] / -view_z;
                const float scale = lerp(uniforms.params[1], depth_scale, uniforms.params[2]);
                const float step = scale * strength / 3.0F;
                const bool skin = base[3] < 0.0F;
                std::array<float, 3> divisor = weight_of(kernel[0], skin);
                std::array<float, 3> color{base[0] * divisor[0], base[1] * divisor[1],
                                           base[2] * divisor[2]};
                filter(from, kernel, color, divisor, x, y, step, skin, down, view_z);
                filter(from, kernel, color, divisor, x, y, -step, skin, down, view_z);
                for (std::size_t c = 0; c < 3; ++c) {
                    base.at(c) = color.at(c) / divisor.at(c);
                }
            }
            float* to = &out[pixel * 4];
            if (!down) {
                std::copy(base.begin(), base.end(), to);
                continue;
            }
            for (std::size_t c = 0; c < 3; ++c) {
                to[c] = strength > 0.0F ? base.at(c) - diffuse[(pixel * 4) + c] : 0.0F;
            }
            to[3] = 0.0F;
        }
    }
    return out;
}

std::vector<float> run_subsurface(const Scene3D& scene, std::uint32_t width, std::uint32_t height,
                                  std::span<const float> diffuse, std::span<const float> depth) {
    std::vector<float> across = run_subsurface_pass(
        subsurface_uniforms(scene, width, height, false), diffuse, depth, diffuse);
    for (float& value : across) {
        value = round_half(value);
    }
    return run_subsurface_pass(subsurface_uniforms(scene, width, height, true), across, depth,
                               diffuse);
}

}
