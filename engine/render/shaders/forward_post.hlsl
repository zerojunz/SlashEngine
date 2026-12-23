// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// Post-processing for a frame's 3D world in the clustered renderer (a gaussian glow, a luminance
// reduction and the tonemapper): the sky and meshes draw linear into a texture of half floats; with
// auto exposure, the luminance passes average its brightness down to one texel; glow's passes blur
// its bright parts into up to seven textures, the first half the target's size and each next one
// half the last; and the tonemap pass exposes the colors, blends the glow in, tonemaps, adjusts and
// corrects them as it draws over the frame's target. Every pass draws one triangle over its whole
// target. Depth of field (bokeh_dof.glsl) comes first, as the world's texture is drawn: each
// pixel's blur size from the depth buffer, the blur and a composite that blends it in. Keep it in
// step with src/forward_post.cpp, its CPU twin.

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

Texture2D<float4> source : register(t0, space2);
Texture2D<float4> glow0 : register(t1, space2);
Texture2D<float4> glow1 : register(t2, space2);
Texture2D<float4> glow2 : register(t3, space2);
Texture2D<float4> glow3 : register(t4, space2);
Texture2D<float4> glow4 : register(t5, space2);
Texture2D<float4> glow5 : register(t6, space2);
Texture2D<float4> glow6 : register(t7, space2);
Texture2D<float4> lut : register(t8, space2);
Texture2D<float4> brightness : register(t9, space2);
Texture2D<float4> luminance_source : register(t10, space2);
Texture2D<float4> depth_buffer : register(t11, space2);
Texture2D<float4> dof_world : register(t12, space2);
SamplerState source_sampler : register(s0, space2);
SamplerState glow0_sampler : register(s1, space2);
SamplerState glow1_sampler : register(s2, space2);
SamplerState glow2_sampler : register(s3, space2);
SamplerState glow3_sampler : register(s4, space2);
SamplerState glow4_sampler : register(s5, space2);
SamplerState glow5_sampler : register(s6, space2);
SamplerState glow6_sampler : register(s7, space2);
SamplerState lut_sampler : register(s8, space2);
SamplerState brightness_sampler : register(s9, space2);
SamplerState luminance_source_sampler : register(s10, space2);
SamplerState depth_buffer_sampler : register(s11, space2);
SamplerState dof_world_sampler : register(s12, space2);

static const uint kGlowFirst = 0u;
static const uint kGlowNext = 1u;
static const uint kLuminanceFirst = 3u;
static const uint kLuminance = 4u;
static const uint kLuminanceFinal = 5u;
static const uint kDofSize = 6u;
static const uint kDofBox = 7u;
static const uint kDofHexagon = 8u;
static const uint kDofCircle = 9u;
static const uint kDofComposite = 10u;
static const uint kMotionBlur = 11u;

static const uint kDofFar = 1u;
static const uint kDofNear = 2u;
static const uint kDofPhysicalFar = 4u;
static const uint kDofPhysicalNear = 8u;
static const uint kDofHalf = 16u;
static const uint kDofSecond = 32u;
static const uint kDofToWorld = 64u;
static const uint kDofJitter = 128u;

static const uint kUseGlow = 1u;
static const uint kUseAdjustments = 2u;
static const uint kUseAutoExposure = 16u;
static const float kMinLuminance = 0.0001;
static const uint kCorrection1D = 1u;
static const uint kCorrection3D = 2u;

static const uint kTonemapLinear = 0u;
static const uint kTonemapReinhard = 1u;
static const uint kTonemapFilmic = 2u;
static const uint kTonemapAces = 3u;

static const uint kGlowAdditive = 0u;
static const uint kGlowScreen = 1u;
static const uint kGlowSoftlight = 2u;
static const uint kGlowReplace = 3u;
static const uint kGlowMix = 4u;

cbuffer ForwardPost : register(b0, space3) {
    float4 target;
    float4 glow;
    float4 glow_first;
    float4 levels_low;
    float4 levels_high;
    float4 tonemap;
    float4 tonemapper;
    float4 adjust;
    float4 exposure;
    float4 source_size;
    uint4 options;
    float4 dof;
    float4 dof_blur;
    float4 dof_depth;
    float4 dof_jitter;
    uint4 dof_options;
    float4 lens;
    float4 flare;
    float4 motion;
    float4 reprojection[4];
};

float exposure_divisor() {
    return max(brightness.Load(int3(0, 0, 0)).r, kMinLuminance) / exposure.x;
}


float luminance_pass(int2 pixel, uint kind) {
    float block[64];
    int2 origin = pixel * 8;
    int2 size = (int2)source_size.xy;
    for (int t = 0; t < 64; ++t) {
        int2 at = origin + int2(t & 7, t >> 3);
        float value = 0.0;
        if (at.x < size.x && at.y < size.y && kind == kLuminanceFirst) {
            float4 texel = source.Load(int3(at, 0));
            value = max(texel.r, max(texel.g, texel.b));
            if (options.y != 0u) {
                value = log(max(value, kMinLuminance));
            }
        } else if (at.x < size.x && at.y < size.y) {
            value = luminance_source.Load(int3(at, 0)).r;
        }
        block[t] = value;
    }
    for (int half_block = 32; half_block >= 1; half_block >>= 1) {
        for (int i = 0; i < half_block; ++i) {
            block[i] += block[i + half_block];
        }
    }
    int2 inside = min(size - origin, int2(8, 8));
    float average = block[0] / (float)(inside.x * inside.y);
    if (options.y != 0u && options.z != 0u) {
        average = exp(average);
    }
    if (kind == kLuminanceFinal) {
        float previous = brightness.Load(int3(0, 0, 0)).r;
        average = min(max(previous + (average - previous) * exposure.w, exposure.y), exposure.z);
    }
    return average;
}


static const float kGoldenAngle = 2.39996323;
static const float kTwoPi = 6.28318531;

float hash12n(float2 p) {
    p = frac(p * float2(5.3987, 5.4421));
    p += p.y * (p.x + 21.5351) + p.x * (p.y + 14.3137);
    return frac(p.x * p.y * 95.4307);
}

int2 dof_depth_pixel(int2 pixel) {
    if (dof_jitter.z == 0.0) {
        return pixel;
    }
    int2 at = (int2)(((float2)pixel + 0.5) * dof_jitter.zw * target.zw);
    return min(at, (int2)dof_jitter.zw - 1);
}

float dof_blur_size(int2 pixel) {
    float depth = depth_buffer.Load(int3(dof_depth_pixel(pixel), 0)).r;
    float distance = (dof_depth.z - depth * dof_depth.w) / (dof_depth.x - depth * dof_depth.y);
    uint flags = dof_options.y;
    if ((flags & kDofNear) != 0u && distance < dof.z) {
        if ((flags & kDofPhysicalNear) != 0u) {
            float d = abs(dof.z - distance);
            return -(d / (dof.z - d)) * dof_blur.z;
        }
        return -(1.0 - smoothstep(dof.w, dof.z, distance)) * dof_blur.x;
    }
    if ((flags & kDofFar) != 0u && distance > dof.x) {
        if ((flags & kDofPhysicalFar) != 0u) {
            float d = abs(dof.x - distance);
            return (d / (dof.x + d)) * dof_blur.y;
        }
        return smoothstep(dof.x, dof.y, distance) * dof_blur.x;
    }
    return 0.0;
}

float4 weighted_filter_dir(float2 dir, float2 uv) {
    dir *= target.zw;
    float4 color = source.SampleLevel(source_sampler, uv, 0.0);
    float4 accum = color;
    float total = 1.0;
    int steps = (int)dof_options.x;
    float blur_scale = dof_blur.x / (float)steps;
    if ((dof_options.y & kDofJitter) != 0u) {
        uv += dir * (hash12n(uv + dof_jitter.x) - 0.5);
    }
    for (int i = -steps; i <= steps; ++i) {
        if (i == 0) {
            continue;
        }
        float radius = (float)i * blur_scale;
        float4 sample_color = source.SampleLevel(source_sampler, uv + dir * radius, 0.0);
        radius = abs(radius);
        float limit = sample_color.a < color.a ? abs(sample_color.a) : abs(color.a);
        float m = smoothstep(radius - 0.5, radius + 0.5, limit);
        accum += lerp(color, sample_color, m);
        total += 1.0;
    }
    return accum / total;
}

float4 dof_pass(int2 pixel, uint kind) {
    uint flags = dof_options.y;
    float4 world = dof_world.Load(int3(pixel, 0));
    if (kind == kDofSize) {
        return float4(world.rgb, dof_blur_size(pixel));
    }
    float offset = 0.5;
    if ((flags & kDofHalf) != 0u && (kind == kDofCircle || (flags & kDofSecond) == 0u)) {
        offset = 0.25;
    }
    float2 uv = ((float2)pixel + offset) * target.zw;
    if (kind == kDofComposite) {
        float size = dof_blur_size(pixel);
        float4 bokeh = source.SampleLevel(source_sampler, uv, 0.0);
        float amount = bokeh.a < size ? min(1.0, max(0.0, max(abs(size), abs(bokeh.a))))
                                      : min(1.0, max(0.0, abs(size)));
        return float4(lerp(world.rgb, bokeh.rgb, amount), world.a);
    }
    float4 color;
    bool second = (flags & kDofSecond) != 0u;
    if (kind == kDofBox) {
        color = weighted_filter_dir(second ? float2(0.0, 1.0) : float2(1.0, 0.0), uv);
    } else if (kind == kDofHexagon) {
        color = weighted_filter_dir(second ? float2(0.866025404, 0.5) : float2(0.0, 1.0), uv);
        if (second) {
            float4 other = weighted_filter_dir(float2(-0.866025404, 0.5), uv);
            color.rgb = min(color.rgb, other.rgb);
            color.a = (color.a + other.a) * 0.5;
        }
    } else {
        float2 pixel_size = target.zw * 0.5;
        color = source.SampleLevel(source_sampler, uv, 0.0);
        float initial_blur = color.a;
        float accum = 1.0;
        float radius = dof_blur.w;
        float angle = 0.0;
        [loop] while (radius < dof_blur.x) {
            float2 suv = uv + float2(cos(angle), sin(angle)) * pixel_size * radius;
            float4 sample_color = source.SampleLevel(source_sampler, suv, 0.0);
            float sample_size = abs(sample_color.a);
            if (sample_color.a > initial_blur) {
                sample_size = clamp(sample_size, 0.0, abs(initial_blur) * 2.0);
            }
            float m = smoothstep(radius - 0.5, radius + 0.5, sample_size);
            color += lerp(color / accum, sample_color, m);
            accum += 1.0;
            radius += dof_blur.w / radius;
            angle += kGoldenAngle;
            if (angle >= kTwoPi) {
                angle -= kTwoPi;
            }
        }
        color /= accum;
    }
    if ((flags & kDofToWorld) != 0u) {
        color.a = world.a;
    }
    return color;
}


float glow_place(int n, float size) {
    if (size <= 1.0) {
        return 0.5;
    }
    bool odd = (n & 1) != 0;
    float even = (float)(odd ? n - 1 : n);
    return min(max(even + 0.5, 0.5), size - 1.5) + (odd ? 1.0 : 0.0);
}

float glow_kernel(int offset) {
    int i = abs(offset);
    return i == 0 ? 0.2024 : (i == 1 ? 0.1790 : (i == 2 ? 0.1240 : (i == 3 ? 0.0672 : 0.0285)));
}

static const float kGlowWeightSum = 0.2024 + 2.0 * (0.1790 + 0.1240 + 0.0672 + 0.0285);
static const float kGlowWeightSumSq = kGlowWeightSum * kGlowWeightSum;

float4 glow_sample_h(int x, int y, bool first) {
    float2 place = float2(glow_place(x, target.x), (float)y + 0.5);
    float4 color = source.SampleLevel(source_sampler, place * target.zw, 0.0);
    if (first) {
        float inv =
            1.0 / (1.0 + dot(color.rgb, float3(0.299, 0.587, 0.114) / max(glow_first.y, 6.0)));
        return float4(color.rgb * inv, inv);
    }
    return float4(color.rgb, 1.0);
}

float4 glow_sample_v(int x, int y) {
    float2 place = float2((float)x + 0.5, glow_place(y, target.y));
    return source.SampleLevel(source_sampler, place * target.zw, 0.0);
}

static const int kGlowTaps[9] = {0, 1, 2, 3, -1, -2, -3, 4, -4};

float4 glow_pass(int2 pixel, bool first, bool horizontal) {
    float4 color = 0.0;
    if (horizontal) {
        for (int i = 0; i < 9; ++i) {
            int dx = kGlowTaps[i];
            color += glow_sample_h(pixel.x + dx, pixel.y, first) * glow_kernel(dx);
        }
        if (!first) {
            color.a = 1.0;
        }
        return color;
    }
    for (int j = 0; j < 9; ++j) {
        int dy = kGlowTaps[j];
        color += glow_sample_v(pixel.x, pixel.y + dy) * glow_kernel(dy);
    }
    float3 rgb = color.rgb;
    if (first) {
        float denom = max(color.a + (1.0 - kGlowWeightSumSq), kMinLuminance);
        rgb /= denom;
    }
    rgb *= glow.x;
    if (first && (options.z & kUseAutoExposure) != 0u) {
        rgb /= exposure_divisor();
    }
    if (first) {
        rgb *= glow_first.x;
        float luminance = max(rgb.r, max(rgb.g, rgb.b));
        float feedback = max(smoothstep(glow.z, glow.z + glow.w, luminance), glow.y);
        rgb = min(rgb * feedback, (float3)glow_first.y);
    }
    return float4(rgb, 1.0);
}


float3 tonemap_reinhard(float3 color) {
    float white_squared = tonemapper.x;
    float3 white_squared_color = white_squared * color;
    return (white_squared_color + color * color) / (white_squared_color + white_squared);
}

float3 tonemap_filmic(float3 color) {
    const float A = 0.22 * 2.0 * 2.0;
    const float B = 0.30 * 2.0;
    const float C = 0.10;
    const float D = 0.20;
    const float E = 0.01;
    const float F = 0.30;
    float3 mapped =
        ((color * (A * color + C * B) + D * E) / (color * (A * color + B) + D * F)) - E / F;
    return mapped / tonemapper.x;
}

// From https://github.com/TheRealMJP/BakingLab/blob/master/BakingLab/ACES.hlsl (MIT License), as
// adapted here. GLSL's mat3 takes columns, so these rows are its columns and its color *= m is
// mul(m, color).
float3 tonemap_aces(float3 color) {
    const float bias = 1.8;
    const float A = 0.0245786;
    const float B = 0.000090537;
    const float C = 0.983729;
    const float D = 0.432951;
    const float E = 0.238081;
    const float3x3 rgb_to_rrt = float3x3(
        float3(0.59719 * bias, 0.35458 * bias, 0.04823 * bias),
        float3(0.07600 * bias, 0.90834 * bias, 0.01566 * bias),
        float3(0.02840 * bias, 0.13383 * bias, 0.83777 * bias));
    const float3x3 odt_to_rgb = float3x3(float3(1.60475, -0.53108, -0.07367),
                                         float3(-0.10208, 1.10813, -0.00605),
                                         float3(-0.00327, -0.07276, 1.07602));
    color = mul(rgb_to_rrt, color);
    float3 mapped = (color * (color + A) - B) / (color * (C * color + D) + E);
    mapped = mul(odt_to_rgb, mapped);
    return mapped / tonemapper.x;
}

// allenwp's tonemapping curve (https://allenwp.com/blog/2025/05/29/allenwp-tonemapping-curve/),
float3 allenwp_curve(float3 x) {
    const float crossover = 0.18;
    const float shoulder_max = 1.0 - crossover;
    float3 s = x - crossover;
    float3 slope_s = tonemapper.z * s;
    s = slope_s * (1.0 + s / tonemapper.w) / (1.0 + (slope_s / shoulder_max));
    s += crossover;
    float3 t = pow(x, tonemapper.x);
    t = t / (t + tonemapper.y);
    return float3(x.r < crossover ? t.r : s.r, x.g < crossover ? t.g : s.g,
                  x.b < crossover ? t.b : s.b);
}

// (https://github.com/EaryChow/AgX_LUT_Gen/blob/main/AgXBasesRGB.py): Rec. 709 to Rec. 2020 with
float3 tonemap_agx(float3 color) {
    const float3x3 inset = float3x3(
        float3(0.544814746488245, 0.140416948464053, 0.0888104196149096),
        float3(0.373787398372697, 0.754137554567394, 0.178871756420858),
        float3(0.0813978551390581, 0.105445496968552, 0.732317823964232));
    const float3x3 outset = float3x3(
        float3(1.96488741169489, -0.299313364904742, -0.164352742528393),
        float3(-0.855988495690215, 1.32639796461980, -0.238183969428088),
        float3(-0.108898916004672, -0.0270845997150571, 1.40253671195648));
    color = mul(color, inset);
    color = allenwp_curve(color);
    color = min((float3)1.0, color);
    return mul(color, outset);
}

float3 apply_tonemapping(float3 color, uint kind) {
    if (kind == kTonemapLinear) {
        return color;
    }
    color = max((float3)0.0, color);
    if (kind == kTonemapReinhard) {
        return tonemap_reinhard(color);
    }
    if (kind == kTonemapFilmic) {
        return tonemap_filmic(color);
    }
    if (kind == kTonemapAces) {
        return tonemap_aces(color);
    }
    return tonemap_agx(color);
}

float3 linear_to_srgb(float3 color) {
    float3 curve = 1.055 * pow(max(color, 0.0), 1.0 / 2.4) - 0.055;
    float3 toe = 12.92 * color;
    return float3(color.r < 0.0031308 ? toe.r : curve.r, color.g < 0.0031308 ? toe.g : curve.g,
                  color.b < 0.0031308 ? toe.b : curve.b);
}

float w0(float a) {
    return (1.0 / 6.0) * (a * (a * (-a + 3.0) - 3.0) + 1.0);
}
float w1(float a) {
    return (1.0 / 6.0) * (a * a * (3.0 * a - 6.0) + 4.0);
}
float w2(float a) {
    return (1.0 / 6.0) * (a * (a * (-3.0 * a + 3.0) + 3.0) + 1.0);
}
float w3(float a) {
    return (1.0 / 6.0) * (a * a * a);
}
float g0(float a) {
    return w0(a) + w1(a);
}
float g1(float a) {
    return w2(a) + w3(a);
}
float h0(float a) {
    return -1.0 + w1(a) / (w0(a) + w1(a));
}
float h1(float a) {
    return 1.0 + w3(a) / (w2(a) + w3(a));
}

float3 bicubic(Texture2D<float4> image, SamplerState state, float2 uv, float2 size) {
    float2 pixel_size = 1.0 / size;
    uv = uv * size + 0.5;
    float2 iuv = floor(uv);
    float2 fuv = frac(uv);
    float g0x = g0(fuv.x);
    float g1x = g1(fuv.x);
    float h0x = h0(fuv.x);
    float h1x = h1(fuv.x);
    float h0y = h0(fuv.y);
    float h1y = h1(fuv.y);
    float2 p0 = (float2(iuv.x + h0x, iuv.y + h0y) - 0.5) * pixel_size;
    float2 p1 = (float2(iuv.x + h1x, iuv.y + h0y) - 0.5) * pixel_size;
    float2 p2 = (float2(iuv.x + h0x, iuv.y + h1y) - 0.5) * pixel_size;
    float2 p3 = (float2(iuv.x + h1x, iuv.y + h1y) - 0.5) * pixel_size;
    return ((g0(fuv.y) * (g0x * image.SampleLevel(state, p0, 0.0) +
                          g1x * image.SampleLevel(state, p1, 0.0))) +
            (g1(fuv.y) * (g0x * image.SampleLevel(state, p2, 0.0) +
                          g1x * image.SampleLevel(state, p3, 0.0))))
        .rgb;
}

float2 level_size(uint i) {
    return max(floor(glow_first.zw / (float)(1u << i)), 1.0);
}

float3 gather_glow(float2 uv) {
    float3 color = 0.0;
    if (levels_low.x > 0.0) {
        color += bicubic(glow0, glow0_sampler, uv, level_size(0u)) * levels_low.x;
    }
    if (levels_low.y > 0.0) {
        color += bicubic(glow1, glow1_sampler, uv, level_size(1u)) * levels_low.y;
    }
    if (levels_low.z > 0.0) {
        color += bicubic(glow2, glow2_sampler, uv, level_size(2u)) * levels_low.z;
    }
    if (levels_low.w > 0.0) {
        color += bicubic(glow3, glow3_sampler, uv, level_size(3u)) * levels_low.w;
    }
    if (levels_high.x > 0.0) {
        color += bicubic(glow4, glow4_sampler, uv, level_size(4u)) * levels_high.x;
    }
    if (levels_high.y > 0.0) {
        color += bicubic(glow5, glow5_sampler, uv, level_size(5u)) * levels_high.y;
    }
    if (levels_high.z > 0.0) {
        color += bicubic(glow6, glow6_sampler, uv, level_size(6u)) * levels_high.z;
    }
    return color;
}

float3 apply_glow(float3 color, float3 bloom, float white, uint mode) {
    if (mode == kGlowAdditive) {
        return color + bloom;
    }
    if (mode == kGlowScreen) {
        bloom = clamp(bloom, 0.0, white);
        return color + bloom - (color * bloom / white);
    }
    if (mode == kGlowSoftlight) {
        bloom = clamp(bloom, 0.0, 1.0);
        float3 lifted = float3(
            color.r <= 0.25 ? ((16.0 * color.r - 12.0) * color.r + 4.0) * color.r : sqrt(color.r),
            color.g <= 0.25 ? ((16.0 * color.g - 12.0) * color.g + 4.0) * color.g : sqrt(color.g),
            color.b <= 0.25 ? ((16.0 * color.b - 12.0) * color.b + 4.0) * color.b
                            : sqrt(color.b));
        float3 soft = color + bloom * (lifted - color);
        return float3(color.r > 1.0 ? color.r : soft.r, color.g > 1.0 ? color.g : soft.g,
                      color.b > 1.0 ? color.b : soft.b);
    }
    return bloom;
}

float3 lut_3d(float3 color) {
    float size = tonemap.z;
    float3 texel = clamp(color * size - 0.5, 0.0, size - 1.0);
    float slice = min(floor(texel.z), size - 2.0);
    float blend = texel.z - slice;
    if (size < 2.0) {
        slice = 0.0;
        blend = 0.0;
    }
    float2 within = float2(texel.x + 0.5, texel.y + 0.5);
    float2 width = float2(size * size, size);
    float3 low = lut.SampleLevel(lut_sampler, (within + float2(slice * size, 0.0)) / width, 0.0).rgb;
    float3 high =
        lut.SampleLevel(lut_sampler, (within + float2((slice + 1.0) * size, 0.0)) / width, 0.0)
            .rgb;
    return lerp(low, high, blend);
}


uint grain_hash(uint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

float grain_noise(uint2 pixel, uint seed) {
    return (float)(grain_hash(pixel.x + grain_hash(pixel.y + grain_hash(seed))) >> 8u) *
           (1.0 / 16777216.0);
}

float flare_fade(float2 uv, float power) {
    return pow(saturate(1.0 - length(0.5 - uv) / 0.70710678), power);
}

float4 tonemap_pass(float4 position) {
    float2 uv = position.xy * target.zw;
    float4 color = source.Load(int3((int2)position.xy, 0));
    if (lens.x > 0.0) {
        float2 shift = (uv - 0.5) * lens.x * target.xy;
        int2 last = (int2)target.xy - 1;
        color.r = source.Load(int3(clamp((int2)floor(position.xy + shift), 0, last), 0)).r;
        color.b = source.Load(int3(clamp((int2)floor(position.xy - shift), 0, last), 0)).b;
    }
    uint flags = options.z;
    float exposed = tonemap.x;
    if ((flags & kUseAutoExposure) != 0u) {
        exposed *= 1.0 / exposure_divisor();
    }
    color.rgb *= exposed;
    uint mode = options.w;
    bool glowing = (flags & kUseGlow) != 0u;
    float intensity = levels_high.w;
    float3 bloom = 0.0;
    float3 flared = 0.0;
    float2 flipped = 1.0 - uv;
    float2 spacing = (0.5 - flipped) * flare.z;
    float apart = length(spacing);
    int ghosts = (int)flare.y;
    int first = glowing ? -1 : 0;
    int last = flare.x > 0.0 ? ghosts : -1;
    [loop] for (int i = first; i <= last; ++i) {
        float2 at = uv;
        float weight = 1.0;
        if (i >= 0 && i < ghosts) {
            at = frac(flipped + spacing * (float)i);
            weight = flare_fade(at, 10.0);
        } else if (i >= 0 && apart > 0.0) {
            at = frac(flipped + spacing / apart * flare.w);
            weight = flare_fade(at, 5.0);
        } else if (i >= 0) {
            break;
        }
        if (weight > 0.0) {
            float3 gathered = gather_glow(at);
            if (i < 0) {
                bloom = gathered * intensity;
            } else {
                flared += gathered * weight;
            }
        }
    }
    color.rgb += flared * flare.x;
    if (glowing && mode != kGlowSoftlight) {
        if (mode == kGlowMix) {
            color.rgb = color.rgb * (1.0 - intensity) + bloom;
        } else {
            color.rgb = apply_glow(color.rgb, bloom, tonemap.y, mode);
        }
    }
    color.rgb = apply_tonemapping(color.rgb, options.y);
    if (glowing && mode == kGlowSoftlight) {
        color.rgb = apply_glow(color.rgb, apply_tonemapping(bloom, options.y), tonemap.y, mode);
    }
    if ((flags & kUseAdjustments) != 0u) {
        color.rgb *= adjust.x;
        color.rgb = linear_to_srgb(color.rgb);
        color.rgb = lerp((float3)0.5, color.rgb, adjust.y);
        color.rgb = lerp((float3)(dot((float3)1.0, color.rgb) * (1.0 / 3.0)), color.rgb, adjust.z);
        uint correction = (flags >> 2u) & 3u;
        if (correction != 0u) {
            color.rgb = clamp(color.rgb, 0.0, 1.0);
        }
        if (correction == kCorrection1D) {
            color.r = lut.SampleLevel(lut_sampler, float2(color.r, 0.5), 0.0).r;
            color.g = lut.SampleLevel(lut_sampler, float2(color.g, 0.5), 0.0).g;
            color.b = lut.SampleLevel(lut_sampler, float2(color.b, 0.5), 0.0).b;
        } else if (correction == kCorrection3D) {
            color.rgb = lut_3d(color.rgb);
        }
    } else {
        color.rgb = linear_to_srgb(color.rgb);
    }
    if (lens.y > 0.0) {
        float2 from_center = uv - 0.5;
        color.rgb *= 1.0 - lens.y * 2.0 * dot(from_center, from_center);
    }
    if (lens.z > 0.0) {
        color.rgb += (grain_noise((uint2)position.xy, (uint)lens.w) - 0.5) * lens.z;
    }
    return color;
}


float2 blur_motion(int2 pixel) {
    if (motion.w == 0.0) {
        int2 at = dof_depth_pixel(pixel);
        if (depth_buffer.Load(int3(at, 0)).r > 0.0) {
            return dof_world.Load(int3(at, 0)).xy;
        }
    }
    float2 uv = ((float2)pixel + 0.5) * target.zw;
    float x = uv.x * 2.0 - 1.0;
    float y = 1.0 - uv.y * 2.0;
    float4 previous = (reprojection[0] * x + reprojection[1] * y) + reprojection[3];
    if (previous.w <= 0.0) {
        return float2(0.0, 0.0);
    }
    float px = previous.x / previous.w;
    float py = previous.y / previous.w;
    return float2((0.5 + px * 0.5) - uv.x, (0.5 - py * 0.5) - uv.y);
}

float2 blur_vector(int2 pixel) {
    float2 moved = blur_motion(pixel) * motion.x * target.xy;
    float length_squared = moved.x * moved.x + moved.y * moved.y;
    if (length_squared > motion.y * motion.y) {
        moved *= motion.y / sqrt(length_squared);
    }
    return moved;
}

float blur_depth(int2 pixel) {
    return depth_buffer.Load(int3(dof_depth_pixel(pixel), 0)).r;
}

static const uint kBlurRings = 4u;
static const float2 kBlurDirections[8] = {
    float2(1.0, 0.0),          float2(0.70710678, 0.70710678),   float2(0.0, 1.0),
    float2(-0.70710678, 0.70710678), float2(-1.0, 0.0),        float2(-0.70710678, -0.70710678),
    float2(0.0, -1.0),         float2(0.70710678, -0.70710678)};

float4 motion_blur_pass(int2 pixel) {
    float4 here = source.Load(int3(pixel, 0));
    int2 most = (int2)target.xy - 1;
    float2 moved = float2(0.0, 0.0);
    float longest = -1.0;
    float depth = motion.w == 0.0 ? blur_depth(pixel) : 0.0;
    uint count = motion.w == 0.0 ? 1u + kBlurRings * 8u : 1u;
    [loop] for (uint k = 0u; k < count; ++k) {
        int2 at = pixel;
        if (k > 0u) {
            uint ring = (k - 1u) / 8u + 1u;
            float reach = motion.y * 0.5 * (float)ring / (float)kBlurRings;
            float2 place = floor(((float2)pixel + 0.5) + kBlurDirections[(k - 1u) % 8u] * reach);
            at = clamp((int2)place, int2(0, 0), most);
            if (blur_depth(at) < depth) {
                continue;
            }
        }
        float2 other = blur_vector(at);
        float other_squared = other.x * other.x + other.y * other.y;
        float2 apart = (float2)(at - pixel);
        float apart_squared = apart.x * apart.x + apart.y * apart.y;
        if ((k == 0u || other_squared * 0.25 >= apart_squared) && other_squared > longest) {
            moved = other;
            longest = other_squared;
        }
    }
    float3 sum = float3(0.0, 0.0, 0.0);
    uint samples = (uint)motion.z;
    [loop] for (uint i = 0u; i < samples; ++i) {
        float t = ((float)i + 0.5) / motion.z - 0.5;
        float2 place = floor(((float2)pixel + 0.5) + moved * t);
        int2 at = clamp((int2)place, int2(0, 0), most);
        sum += source.Load(int3(at, 0)).rgb;
    }
    return float4(sum / motion.z, here.a);
}

float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    uint pass_kind = options.x;
    if (pass_kind == kGlowFirst || pass_kind == kGlowNext) {
        return glow_pass((int2)position.xy, pass_kind == kGlowFirst, options.y != 0u);
    }
    if (pass_kind == kMotionBlur) {
        return motion_blur_pass((int2)position.xy);
    }
    if (pass_kind >= kDofSize) {
        return dof_pass((int2)position.xy, pass_kind);
    }
    if (pass_kind >= kLuminanceFirst) {
        return (float4)luminance_pass((int2)position.xy, pass_kind);
    }
    return tonemap_pass(position);
}
