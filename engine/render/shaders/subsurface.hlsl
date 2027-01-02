// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// Subsurface scattering for a clustered frame's opaque meshes: the subsurface pass's diffuse light
// (mesh_subsurface.hlsl) blurred across, then down, by each pixel's strength, over a width that
// narrows with its depth, through Jimenez's kernels (skin's own profile for a strength below 0),
// stopping at pixels with none. The pass draws one triangle over its target; it loads texels and
// filters them in code, keeping every load inside its texture, so every device draws the same
// values. The pass down gives the change to the pixel's diffuse light, which is added to the frame,
// where the specular light is added back. Keep it in step with src/subsurface.cpp, its CPU twin.

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

Texture2D<float4> source_buffer : register(t0, space2);
Texture2D<float4> depth_buffer : register(t1, space2);
Texture2D<float4> diffuse_buffer : register(t2, space2);
SamplerState source_sampler : register(s0, space2);
SamplerState depth_sampler : register(s1, space2);
SamplerState diffuse_sampler : register(s2, space2);

cbuffer Subsurface : register(b0, space3) {
    uint4 size;
    float4 params;
    float4 projection;
};

static const float2 kKernel11[6] = {float2(0.560479, 0.0),  float2(0.0771802, 0.08),
                                    float2(0.0821904, 0.32), float2(0.03639, 0.72),
                                    float2(0.0192831, 1.28), float2(0.00471691, 2.0)};
static const float3 kSkin11[6] = {
    float3(0.560479, 0.669086, 0.784728),     float3(0.0771802, 0.113491, 0.0793803),
    float3(0.0821904, 0.0358608, 0.0209261), float3(0.03639, 0.0130999, 0.00643685),
    float3(0.0192831, 0.00282018, 0.00084214), float3(0.00471691, 0.000184771, 5.07565e-005)};
static const float2 kKernel17[9] = {
    float2(0.536343, 0.0),     float2(0.0324462, 0.03125), float2(0.0582416, 0.125),
    float2(0.0571056, 0.28125), float2(0.0347317, 0.5),     float2(0.0216301, 0.78125),
    float2(0.0144609, 1.125),  float2(0.0100386, 1.53125), float2(0.00317394, 2.0)};
static const float3 kSkin17[9] = {
    float3(0.536343, 0.624624, 0.748867),      float3(0.0324462, 0.0656718, 0.0532821),
    float3(0.0582416, 0.0659959, 0.0411329),   float3(0.0571056, 0.0287432, 0.0172844),
    float3(0.0347317, 0.0151085, 0.00871983),  float3(0.0216301, 0.00794618, 0.00376991),
    float3(0.0144609, 0.00317269, 0.00106399), float3(0.0100386, 0.000914679, 0.000275702),
    float3(0.00317394, 0.000134823, 3.77269e-005)};
static const float2 kKernel25[13] = {
    float2(0.530605, 0.0),      float2(0.0211412, 0.0208333), float2(0.0402784, 0.0833333),
    float2(0.0493588, 0.1875),  float2(0.0410172, 0.333333),  float2(0.0263642, 0.520833),
    float2(0.017924, 0.75),     float2(0.0128496, 1.02083),   float2(0.0094389, 1.33333),
    float2(0.00700976, 1.6875), float2(0.00500364, 2.08333),  float2(0.00333804, 2.52083),
    float2(0.000973794, 3.0)};
static const float3 kSkin25[13] = {
    float3(0.530605, 0.613514, 0.739601),       float3(0.0211412, 0.0459286, 0.0378196),
    float3(0.0402784, 0.0657244, 0.04631),      float3(0.0493588, 0.0367726, 0.0219485),
    float3(0.0410172, 0.0199899, 0.0118481),    float3(0.0263642, 0.0119715, 0.00684598),
    float3(0.017924, 0.00711691, 0.00347194),   float3(0.0128496, 0.00356329, 0.00132016),
    float3(0.0094389, 0.00139119, 0.000416598), float3(0.00700976, 0.00049366, 0.000151938),
    float3(0.00500364, 0.00020094, 5.28848e-005), float3(0.00333804, 7.85443e-005, 1.2945e-005),
    float3(0.000973794, 1.11862e-005, 9.43437e-007)};

float kernel_offset(uint samples, uint i) {
    uint i25 = min(i, 12u);
    uint i17 = min(i, 8u);
    uint i11 = min(i, 5u);
    return samples == 13u ? kKernel25[i25].y : (samples == 9u ? kKernel17[i17].y : kKernel11[i11].y);
}
float3 kernel_weight(uint samples, uint i, bool skin) {
    uint i25 = min(i, 12u);
    uint i17 = min(i, 8u);
    uint i11 = min(i, 5u);
    if (skin) {
        return samples == 13u ? kSkin25[i25] : (samples == 9u ? kSkin17[i17] : kSkin11[i11]);
    }
    return (float3)(samples == 13u ? kKernel25[i25].x
                                   : (samples == 9u ? kKernel17[i17].x : kKernel11[i11].x));
}

float4 load_source(int2 texel) {
    return source_buffer.Load(int3(clamp(texel, int2(0, 0), int2(size.xy) - int2(1, 1)), 0));
}

float load_depth(int2 texel) {
    return depth_buffer.Load(int3(clamp(texel, int2(0, 0), int2(size.xy) - int2(1, 1)), 0)).r;
}

float linear_view_z(float depth) {
    if (!(depth > 0.0)) {
        return -1e6;
    }
    float denom = projection.x - depth * projection.y;
    if (!(abs(denom) > 1e-20)) {
        return -1e6;
    }
    float z = (depth * projection.w - projection.z) / denom;
    return abs(z) < 1e20 ? z : -1e6;
}

bool depth_rejected(float center_z, float sample_z) {
    float threshold = max(0.02, min(abs(center_z), abs(sample_z)) * 0.08);
    return abs(sample_z - center_z) > threshold;
}

void filter(inout float3 color, inout float3 divisor, int2 pixel, float step, bool skin,
            float center_view_z) {
    uint samples = (uint)params.w;
    bool vertical = size.z != 0u;
    int size_axis = vertical ? (int)size.y : (int)size.x;
    int center_axis = vertical ? pixel.y : pixel.x;
    float max_axis = (float)(size_axis - 1);
    [loop] for (uint i = 1u; i < samples; ++i) {
        float coord = clamp((float)center_axis + kernel_offset(samples, i) * step * (float)size_axis,
                            0.0, max_axis);
        float base_f = floor(coord);
        float f = coord - base_f;
        if (f < 1e-4) {
            f = 0.0;
        } else if (f > 1.0 - 1e-4) {
            base_f += 1.0;
            f = 0.0;
        }
        int p0 = (int)base_f;
        int2 t0 = vertical ? int2(pixel.x, p0) : int2(p0, pixel.y);
        if (depth_rejected(center_view_z, linear_view_z(load_depth(t0)))) {
            break;
        }
        float4 sampled = load_source(t0);
        if (f > 0.0) {
            int2 t1 = vertical ? int2(pixel.x, p0 + 1) : int2(p0 + 1, pixel.y);
            if (depth_rejected(center_view_z, linear_view_z(load_depth(t1)))) {
                break;
            }
            sampled = lerp(sampled, load_source(t1), f);
        }
        if (abs(sampled.a) < 0.001) {
            break;
        }
        float3 w = kernel_weight(samples, i, skin);
        color += sampled.rgb * w;
        divisor += w;
    }
}

static const float kBurleyRadii[16] = {
    0.063835, 0.200143, 0.349582, 0.514500, 0.697870, 0.903511, 1.136420, 1.403281,
    1.713275, 2.079442, 2.521155, 3.069029, 3.776038, 4.747760, 6.253750, 9.535895};
static const float3 kBurleyW0 = float3(0.051930, 0.108913, 0.182156);
static const float3 kBurleyWeights[16] = {
    float3(0.051623, 0.094634, 0.135607), float3(0.052200, 0.082313, 0.097899),
    float3(0.043865, 0.059856, 0.059663), float3(0.038733, 0.046235, 0.039322),
    float3(0.035063, 0.036774, 0.026789), float3(0.032219, 0.029709, 0.018386),
    float3(0.029895, 0.024159, 0.012458), float3(0.027917, 0.019616, 0.008181),
    float3(0.026174, 0.015764, 0.005106), float3(0.024585, 0.012399, 0.002959),
    float3(0.023085, 0.009405, 0.001544), float3(0.021615, 0.006731, 0.000693),
    float3(0.020123, 0.004392, 0.000247), float3(0.018575, 0.002446, 0.000061),
    float3(0.017176, 0.000988, 0.000007), float3(0.011188, 0.000123, 0.000000)};

void filter_burley(inout float3 color, inout float3 divisor, int2 pixel, float step_px,
                   float center_view_z) {
    bool vertical = size.z != 0u;
    int size_axis = vertical ? (int)size.y : (int)size.x;
    int center_axis = vertical ? pixel.y : pixel.x;
    float max_axis = (float)(size_axis - 1);
    [loop] for (uint i = 0u; i < 16u; ++i) {
        float coord = clamp((float)center_axis + kBurleyRadii[i] * step_px, 0.0, max_axis);
        float base_f = floor(coord);
        float f = coord - base_f;
        if (f < 1e-4) {
            f = 0.0;
        } else if (f > 1.0 - 1e-4) {
            base_f += 1.0;
            f = 0.0;
        }
        int p0 = (int)base_f;
        int2 t0 = vertical ? int2(pixel.x, p0) : int2(p0, pixel.y);
        if (depth_rejected(center_view_z, linear_view_z(load_depth(t0)))) {
            break;
        }
        float4 sampled = load_source(t0);
        if (f > 0.0) {
            int2 t1 = vertical ? int2(pixel.x, p0 + 1) : int2(p0 + 1, pixel.y);
            if (depth_rejected(center_view_z, linear_view_z(load_depth(t1)))) {
                break;
            }
            sampled = lerp(sampled, load_source(t1), f);
        }
        if (abs(sampled.a) < 0.001) {
            break;
        }
        float3 w = kBurleyWeights[i];
        color += sampled.rgb * w;
        divisor += w;
    }
}

float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    int2 pixel = int2(position.xy);
    float4 base = load_source(pixel);
    bool burley = base.a < -1.5;
    float strength = abs(base.a);
    if (burley) {
        float d_m = max(0.0, (-base.a - 2.0) * 0.001);
        if (d_m > 0.0) {
            float view_z = linear_view_z(depth_buffer.Load(int3(pixel, 0)).r);
            float depth_scale = size.w != 0u ? params.x : params.x / -view_z;
            float step_px = d_m * 0.5 * depth_scale * (float)size.x;
            float3 divisor = kBurleyW0;
            float3 color = base.rgb * divisor;
            filter_burley(color, divisor, pixel, step_px, view_z);
            filter_burley(color, divisor, pixel, -step_px, view_z);
            base.rgb = color / divisor;
        }
    } else if (strength > 0.0) {
        float view_z = linear_view_z(depth_buffer.Load(int3(pixel, 0)).r);
        float depth_scale = size.w != 0u ? params.x : params.x / -view_z;
        float scale = lerp(params.y, depth_scale, params.z);
        float step = scale * strength / 3.0;
        bool skin = base.a < 0.0;
        float3 divisor = kernel_weight((uint)params.w, 0u, skin);
        float3 color = base.rgb * divisor;
        filter(color, divisor, pixel, step, skin, view_z);
        filter(color, divisor, pixel, -step, skin, view_z);
        base.rgb = color / divisor;
    }
    if (size.z == 0u) {
        return base;
    }
    float3 diffuse = diffuse_buffer.Load(int3(pixel, 0)).rgb;
    return float4(strength > 0.0 ? base.rgb - diffuse : (float3)0.0, 0.0);
}
