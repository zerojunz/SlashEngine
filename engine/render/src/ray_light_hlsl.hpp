// clang-format off
// profile: cs_6_5
// passes: 5
#pragma once

#include <cstdint>

namespace slash::render::shaders {

inline constexpr const char* kRayLightHlsl[] = {
    R"hlsl(struct Draw
{
    float4 albedo;
    float4 emission;
    float4 surface;
    float4 metallic_channel;
    float4 roughness_channel;
    uint4 options;
    float4 normal_rows[3];
    float4 uv1;
    uint4 buffers;
    uint4 textures;
    uint4 more;
    float4 look;
    float4 look_detail;
    uint4 skin_textures;
};

struct Pixel
{
    float3 world;
    float3 face;
    float3 normal;
    float3 tangent;
    float3 binormal;
    float2 uv;
    float4 color;
};

struct Met
{
    bool hit;
    bool unshaded;
    bool skin_look;
    uint draw_index;
    float3 base;
    float3 normal;
    float metallic;
    float roughness;
    float skin_roughness_2;
    float skin_lobe_mix;
    float cavity_factor;
    float scatter_distance_m;
    float3 emitted;
    float3 _point;
    float3 face;
    float3 v;
    float3 f0;
    float3 direct;
};

struct BssrdfExit
{
    bool hit;
    float3 _point;
    float3 normal;
    float3 face;
    float3 base;
    float3 weight;
};

struct Light
{
    float4 position;
    float4 direction;
    float4 color;
    float4 params;
    uint4 masks;
    float4 shadow;
};

#ifndef SPIRV_CROSS_CONSTANT_ID_0
#define SPIRV_CROSS_CONSTANT_ID_0 0u
#endif
static const uint kPass = SPIRV_CROSS_CONSTANT_ID_0;
static const bool _5071 = (kPass == 0u);
static const bool _5082 = (kPass == 1u);
static const bool _5096 = (kPass == 2u);
static const bool _5111 = (kPass == 3u);
static const uint3 gl_WorkGroupSize = uint3(8u, 8u, 1u);

static const float _3749[3] = { 0.5f, 0.25f, 0.25f };

ByteAddressBuffer meshes[] : register(t71, space0);
ByteAddressBuffer _902 : register(t3, space0);
cbuffer Frame : register(b0, space0)
{
    row_major float4x4 _1077_to_world : packoffset(c0);
    float4 _1077_view_rows[3] : packoffset(c4);
    uint4 _1077_size : packoffset(c7);
    float4 _1077_ambient : packoffset(c8);
    float4 _1077_sky_rows[3] : packoffset(c9);
    uint4 _1077_gi : packoffset(c12);
    uint4 _1077_paths : packoffset(c13);
};

ByteAddressBuffer _1472 : register(t4, space0);
RWByteAddressBuffer _4936 : register(u3, space0);
Texture2D<float4> textures[64] : register(t6, space0);
SamplerState _textures_sampler[64] : register(s3, space0);
uniform RaytracingAccelerationStructure scene : register(t0, space0);
TextureCube<float4> environment_map : register(t5, space0);
SamplerState _environment_map_sampler : register(s2, space0);
Texture2D<float4> depth_texture : register(t1, space0);
SamplerState _depth_texture_sampler : register(s0, space0);
Texture2D<float4> normal_texture : register(t2, space0);
SamplerState _normal_texture_sampler : register(s1, space0);
RWTexture2D<float4> gi_traced : register(u1, space0);
RWTexture2D<float4> reflection_image : register(u0, space0);
RWTexture2D<float4> gi_image : register(u2, space0);
Texture2D<float4> background : register(t70, space0);
SamplerState _background_sampler : register(s67, space0);

static uint3 gl_GlobalInvocationID;
struct SPIRV_Cross_Input
{
    uint3 gl_GlobalInvocationID : SV_DispatchThreadID;
};


uint spvPackUnorm4x8(float4 value)
{
    uint4 Packed = uint4(round(saturate(value) * 255.0));
    return Packed.x | (Packed.y << 8) | (Packed.z << 16) | (Packed.w << 24);
}

float4 spvUnpackUnorm4x8(uint value)
{
    uint4 Packed = uint4(value & 0xff, (value >> 8) & 0xff, (value >> 16) & 0xff, value >> 24);
    return float4(Packed) / 255.0;
}

bool surface_at(uint2 pixel, out float3 origin, inout float3 normal, out float3 near)
{
    origin = 0.0f.xxx;
    normal = 0.0f.xxx;
    near = 0.0f.xxx;
    float depth = depth_texture.Load(int3(int2(pixel), 0)).x;
    if (!(depth > 0.0f))
    {
        return false;
    }
    float2 ndc = float2((((float(pixel.x) + 0.5f) / float(_1077_size.x)) * 2.0f) - 1.0f, 1.0f - (((float(pixel.y) + 0.5f) / float(_1077_size.y)) * 2.0f));
    float4 clip = mul(float4(ndc, depth, 1.0f), _1077_to_world);
    float3 world = clip.xyz / clip.w.xxx;
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1077_to_world);
    near = near_clip.xyz / near_clip.w.xxx;
    float3 seen = float3(dot(_1077_view_rows[0].xyz, world) + _1077_view_rows[0].w, dot(_1077_view_rows[1].xyz, world) + _1077_view_rows[1].w, dot(_1077_view_rows[2].xyz, world) + _1077_view_rows[2].w);
    float3 facing = (normal_texture.Load(int3(int2(pixel), 0)).xyz * 2.0f) - 1.0f.xxx;
    if (dot(facing, seen) > 0.0f)
    {
        facing = -facing;
    }
    float normal_size = length(facing);
    if (!(normal_size > 0.0f))
    {
        return false;
    }
    normal = ((_1077_view_rows[0].xyz * (facing.x / normal_size)) + (_1077_view_rows[1].xyz * (facing.y / normal_size))) + (_1077_view_rows[2].xyz * (facing.z / normal_size));
    origin = world + (normal * ((0.0030000000260770320892333984375f * length(seen)) + 0.00200000009499490261077880859375f));
    return true;
}

uint mix_bits(inout uint x)
{
    x ^= (x >> 16u);
    x *= 2146121005u;
    x ^= (x >> 15u);
    x *= 2221713035u;
    x ^= (x >> 16u);
    return x;
}

float unit_of(uint bits)
{
    return float(bits >> 8u) * 5.9604644775390625e-08f;
}

void basis(float3 n, out float3 t, out float3 b)
{
    float sign_z = (n.z >= 0.0f) ? 1.0f : (-1.0f);
    float a = (-1.0f) / (sign_z + n.z);
    float c = (n.x * n.y) * a;
    t = float3(1.0f + (((sign_z * n.x) * n.x) * a), sign_z * c, (-sign_z) * n.x);
    b = float3(c, sign_z + ((n.y * n.y) * a), -n.y);
}

float3 sample_visible_normal(float3 n, float3 v, float alpha, float u1, float u2)
{
    float3 param = n;
    float3 param_1;
    float3 param_2;
    basis(param, param_1, param_2);
    float3 t = param_1;
    float3 b = param_2;
    float3 vl = float3(dot(v, t), dot(v, b), dot(v, n));
    float3 vh = normalize(float3(alpha * vl.x, alpha * vl.y, vl.z));
    float lensq = (vh.x * vh.x) + (vh.y * vh.y);
    float3 _398;
    if (lensq > 0.0f)
    {
        _398 = float3(-vh.y, vh.x, 0.0f) / sqrt(lensq).xxx;
    }
    else
    {
        _398 = float3(1.0f, 0.0f, 0.0f);
    }
    float3 t1 = _398;
    float3 t2 = cross(vh, t1);
    float r = sqrt(u1);
    float turn = 6.283185482025146484375f * u2;
    float p1 = r * cos(turn);
    float p2 = r * sin(turn);
    float s = 0.5f * (1.0f + vh.z);
    p2 = ((1.0f - s) * sqrt(max(0.0f, 1.0f - (p1 * p1)))) + (s * p2);
    float3 nh = ((t1 * p1) + (t2 * p2)) + (vh * sqrt(max(0.0f, (1.0f - (p1 * p1)) - (p2 * p2))));
    float3 local = normalize(float3(alpha * nh.x, alpha * nh.y, max(0.0f, nh.z)));
    return normalize(((t * local.x) + (b * local.y)) + (n * local.z));
}

uint word(uint2 address, uint at)
{
    uint _542 = address.x;
    return meshes[NonUniformResourceIndex(_542)].Load<uint>(at * 4 + 0);
}

uint3 corners_of(Draw draw, uint primitive)
{
    uint2 _indices = draw.buffers.zw;
    uint at = primitive * 3u;
    uint2 param = _indices;
    uint param_1 = at;
    uint2 param_2 = _indices;
    uint param_3 = at + 1u;
    uint2 param_4 = _indices;
    uint param_5 = at + 2u;
    return uint3(word(param, param_1), word(param_2, param_3), word(param_4, param_5)) * uint3(15u, 15u, 15u);
}

float3 vector_at(uint2 address, uint at)
{
    uint2 param = address;
    uint param_1 = at;
    uint2 param_2 = address;
    uint param_3 = at + 1u;
    uint2 param_4 = address;
    uint param_5 = at + 2u;
    return float3(asfloat(word(param, param_1)), asfloat(word(param_2, param_3)), asfloat(word(param_4, param_5)));
}

Pixel pixel_at(Draw draw, uint primitive, float2 shares, float4x3 to_world)
{
    uint2 _vertices = draw.buffers.xy;
    Draw param = draw;
    uint param_1 = primitive;
    uint3 corners = corners_of(param, param_1);
    float3 weights = float3((1.0f - shares.x) - shares.y, shares.x, shares.y);
    float3x3 normal_model = transpose(float3x3(float3(draw.normal_rows[0].xyz), float3(draw.normal_rows[1].xyz), float3(draw.normal_rows[2].xyz)));
    Pixel pixel;
    pixel.world = 0.0f.xxx;
    pixel.normal = 0.0f.xxx;
    pixel.tangent = 0.0f.xxx;
    pixel.binormal = 0.0f.xxx;
    pixel.uv = 0.0f.xx;
    pixel.color = 0.0f.xxxx;
    float3 places[3];
    for )hlsl",
    R"hlsl((uint i = 0u; i < 3u; i++)
    {
        uint at = corners[i];
        uint2 param_2 = _vertices;
        uint param_3 = at;
        float3 position = vector_at(param_2, param_3);
        uint2 param_4 = _vertices;
        uint param_5 = at + 3u;
        float3 normal = vector_at(param_4, param_5);
        uint2 param_6 = _vertices;
        uint param_7 = at + 6u;
        float3 tangent = vector_at(param_6, param_7);
        uint2 param_8 = _vertices;
        uint param_9 = at + 9u;
        float handed = asfloat(word(param_8, param_9));
        uint2 param_10 = _vertices;
        uint param_11 = at + 10u;
        uint2 param_12 = _vertices;
        uint param_13 = at + 11u;
        float2 uv = float2(asfloat(word(param_10, param_11)), asfloat(word(param_12, param_13)));
        uint2 param_14 = _vertices;
        uint param_15 = at + 12u;
        float4 color = spvUnpackUnorm4x8(word(param_14, param_15));
        float3 binormal = normalize(cross(normal, tangent) * handed);
        places[i] = mul(float4(position, 1.0f), to_world);
        float w = weights[i];
        pixel.world += (places[i] * w);
        pixel.normal += (normalize(mul(normal, normal_model)) * w);
        pixel.tangent += (normalize(mul(tangent, normal_model)) * w);
        pixel.binormal += (normalize(mul(binormal, normal_model)) * w);
        pixel.uv += (((uv * draw.uv1.xy) + draw.uv1.zw) * w);
        pixel.color += (color * w);
    }
    pixel.face = cross(places[1] - places[0], places[2] - places[0]);
    return pixel;
}

float4 texel(uint index, float2 uv)
{
    if (index == 4294967295u)
    {
        return 1.0f.xxxx;
    }
    uint _856 = index;
    return textures[NonUniformResourceIndex(_856)].SampleLevel(_textures_sampler[NonUniformResourceIndex(_856)], uv, 0.0f);
}

float4 albedo_at(Draw draw, Pixel pixel)
{
    uint param = draw.textures.x;
    float2 param_1 = pixel.uv;
    float4 color = draw.albedo * texel(param, param_1);
    if ((draw.options.x & 2u) != 0u)
    {
        color *= pixel.color;
    }
    return color;
}

bool keeps(RayQuery<RAY_FLAG_NONE> query_2, float3 direction, uint seed)
{
    int _891 = query_2.CandidateInstanceID();
    uint index = uint(_891);
    int _894 = query_2.CandidatePrimitiveIndex();
    uint primitive = uint(_894);
    Draw _906;
    _906.albedo = _902.Load<float4>(index * 256 + 0);
    _906.emission = _902.Load<float4>(index * 256 + 16);
    _906.surface = _902.Load<float4>(index * 256 + 32);
    _906.metallic_channel = _902.Load<float4>(index * 256 + 48);
    _906.roughness_channel = _902.Load<float4>(index * 256 + 64);
    _906.options = _902.Load<uint4>(index * 256 + 80);
    [unroll]
    for (int _6ident = 0; _6ident < 3; _6ident++)
    {
        _906.normal_rows[_6ident] = _902.Load<float4>(_6ident * 16 + index * 256 + 96);
    }
    _906.uv1 = _902.Load<float4>(index * 256 + 144);
    _906.buffers = _902.Load<uint4>(index * 256 + 160);
    _906.textures = _902.Load<uint4>(index * 256 + 176);
    _906.more = _902.Load<uint4>(index * 256 + 192);
    _906.look = _902.Load<float4>(index * 256 + 208);
    _906.look_detail = _902.Load<float4>(index * 256 + 224);
    _906.skin_textures = _902.Load<uint4>(index * 256 + 240);
    Draw _907;
    _907.albedo = _906.albedo;
    _907.emission = _906.emission;
    _907.surface = _906.surface;
    _907.metallic_channel = _906.metallic_channel;
    _907.roughness_channel = _906.roughness_channel;
    _907.options = _906.options;
    _907.normal_rows[0] = _906.normal_rows[0];
    _907.normal_rows[1] = _906.normal_rows[1];
    _907.normal_rows[2] = _906.normal_rows[2];
    _907.uv1 = _906.uv1;
    _907.buffers = _906.buffers;
    _907.textures = _906.textures;
    _907.more = _906.more;
    _907.look = _906.look;
    _907.look_detail = _906.look_detail;
    _907.skin_textures = _906.skin_textures;
    Draw draw = _907;
    uint cull = draw.more.y;
    uint flags = draw.options.x;
    bool tested = (flags & 68u) != 0u;
    if ((cull == 2u) && (!tested))
    {
        return true;
    }
    float2 _930 = query_2.CandidateTriangleBarycentrics();
    float4x3 _931 = query_2.CandidateObjectToWorld4x3();
    Draw param = draw;
    uint param_1 = primitive;
    float2 param_2 = _930;
    float4x3 param_3 = _931;
    Pixel pixel = pixel_at(param, param_1, param_2, param_3);
    bool front = dot(direction, pixel.face) > 0.0f;
    bool _949 = (cull == 0u) && (!front);
    bool _957;
    if (!_949)
    {
        _957 = (cull == 1u) && front;
    }
    else
    {
        _957 = _949;
    }
    if (_957)
    {
        return false;
    }
    if (!tested)
    {
        return true;
    }
    Draw param_4 = draw;
    Pixel param_5 = pixel;
    float alpha = albedo_at(param_4, param_5).w;
    if ((flags & 4u) != 0u)
    {
        return alpha >= asfloat(draw.options.y);
    }
    bool _986 = alpha >= 1.0f;
    bool _1005;
    if (!_986)
    {
        uint param_6 = primitive;
        uint _994 = mix_bits(param_6);
        uint param_7 = index ^ _994;
        uint _997 = mix_bits(param_7);
        uint param_8 = seed ^ _997;
        uint _1000 = mix_bits(param_8);
        uint param_9 = _1000;
        _1005 = unit_of(param_9) < alpha;
    }
    else
    {
        _1005 = _986;
    }
    return _1005;
}

float3 srgb_to_linear(float3 color)
{
    return color * ((color * ((color * 0.305306017398834228515625f) + 0.6821711063385009765625f.xxx)) + 0.01252287812530994415283203125f.xxx);
}

float3 shade_normal(Draw draw, Pixel pixel, bool front, bool skin_look, float view_distance)
{
    uint flags = draw.options.x;
    float3 normal = pixel.normal;
    if (((flags & 32u) != 0u) && (!front))
    {
        normal = -normal;
    }
    float detail_scale = 0.0f;
    bool _1923;
    if (skin_look)
    {
        _1923 = (flags & 262144u) != 0u;
    }
    else
    {
        _1923 = skin_look;
    }
    bool _1930;
    if (_1923)
    {
        _1930 = draw.look_detail.x > 0.0f;
    }
    else
    {
        _1930 = _1923;
    }
    if (_1930)
    {
        float fade_d = max(draw.look_detail.z, 9.9999997473787516355514526367188e-05f);
        float fade = 1.0f - clamp((view_distance - fade_d) / fade_d, 0.0f, 1.0f);
        detail_scale = draw.look_detail.x * fade;
    }
    if (detail_scale > 0.0f)
    {
        float3 base_ts = float3(0.0f, 0.0f, 1.0f);
        if ((flags & 16u) != 0u)
        {
            uint param = draw.more.x;
            float2 param_1 = pixel.uv;
            float3 mapped = texel(param, param_1).xyz;
            float3 _1969 = mapped;
            float2 _1973 = (_1969.xy * 2.0f) - 1.0f.xx;
            mapped.x = _1973.x;
            mapped.y = _1973.y;
            mapped.z = sqrt(max(0.0f, 1.0f - dot(mapped.xy, mapped.xy)));
            base_ts = normalize(lerp(base_ts, mapped, draw.surface.w.xxx));
        }
        uint param_2 = draw.skin_textures.z;
        float2 param_3 = pixel.uv * draw.look_detail.y;
        float3 dn = texel(param_2, param_3).xyz;
        float3 _2007 = dn;
        float2 _2011 = (_2007.xy * 2.0f) - 1.0f.xx;
        dn.x = _2011.x;
        dn.y = _2011.y;
        dn.z = sqrt(max(0.0f, 1.0f - dot(dn.xy, dn.xy)));
        float3 detail_ts = normalize(float3(dn.xy * detail_scale, max(dn.z, 9.9999997473787516355514526367188e-05f)));
        float3 t_rnm = float3(base_ts.xy, base_ts.z + 1.0f);
        float3 u_rnm = float3(-detail_ts.xy, detail_ts.z);
        float3 rnm = normalize((t_rnm * dot(t_rnm, u_rnm)) - (u_rnm * t_rnm.z));
        float3 geom_n = normalize(normal);
        return normalize(((pixel.tangent * rnm.x) + (pixel.binormal * rnm.y)) + (geom_n * rnm.z));
    }
    if ((flags & 16u) != 0u)
    {
        uint param_4 = draw.more.x;
        float2 param_5 = pixel.uv;
        float3 mapped_1 = texel(param_4, param_5).xyz;
        float3 _2102 = mapped_1;
        float2 _2106 = (_2102.xy * 2.0f) - 1.0f.xx;
        mapped_1.x = _2106.x;
        mapped_1.y = _2106.y;
        mapped_1.z = sqrt(max(0.0f, 1.0f - dot(mapped_1.xy, mapped_1.xy)));
        float3 bent = )hlsl",
    R"hlsl(((pixel.tangent * mapped_1.x) + (pixel.binormal * mapped_1.y)) + (normal * mapped_1.z);
        return normalize(lerp(normal, bent, draw.surface.w.xxx));
    }
    return normalize(normal);
}

float power(float x, float y)
{
    float _523;
    if (x > 0.0f)
    {
        _523 = exp(y * log(x));
    }
    else
    {
        _523 = 0.0f;
    }
    return _523;
}

float3 offset(float3 _point, float3 face, float3 direction)
{
    float size = max(1.0f, max(abs(_point.x), max(abs(_point.y), abs(_point.z))));
    float amount = 9.9999997473787516355514526367188e-05f * size;
    float _1060;
    if (dot(face, direction) >= 0.0f)
    {
        _1060 = amount;
    }
    else
    {
        _1060 = -amount;
    }
    return _point + (face * _1060);
}

bool blocked(float3 origin, float3 direction, float _distance, uint caster_mask)
{
    RayQuery<RAY_FLAG_NONE> query;
    RayDesc _7ident = {origin, 0.0f, direction, _distance};
    query.TraceRayInline(scene, 4u, 2u, _7ident);
    for (;;)
    {
        bool _1021 = query.Proceed();
        if (_1021)
        {
            int _1023 = query.CandidateInstanceID();
            uint index = uint(_1023);
            if ((_902.Load<uint>(index * 256 + 88) & caster_mask) != 0u)
            {
                query.CommitNonOpaqueTriangleHit();
            }
            continue;
        }
        else
        {
            break;
        }
    }
    uint _1033 = query.CommittedStatus();
    return _1033 != 0u;
}

float schlick_fresnel(float u)
{
    float m = 1.0f - u;
    float m2 = m * m;
    return (m2 * m2) * m;
}

float3 light_compute_ex(float3 n, float3 l, float3 v, float3 light_color, float attenuation, float3 f0, float roughness, float metallic, float specular_amount, float3 base, bool skin_look, float skin_roughness_2, float skin_lobe_mix, float cavity_factor, bool specular_only)
{
    float n_dot_l = min(dot(n, l), 1.0f);
    float c_n_dot_l = max(n_dot_l, 0.0f);
    float c_n_dot_v = max(dot(n, v), 9.9999997473787516355514526367188e-05f);
    float3 h = normalize(v + l);
    float c_n_dot_h = clamp(dot(n, h), 0.0f, 1.0f);
    float c_l_dot_h = clamp(dot(l, h), 0.0f, 1.0f);
    float3 diffuse = 0.0f.xxx;
    float3 specular = 0.0f.xxx;
    if ((!specular_only) && (metallic < 1.0f))
    {
        float fd90_minus_1 = (((2.0f * c_l_dot_h) * c_l_dot_h) * roughness) - 0.5f;
        float param = c_n_dot_v;
        float fd_v = 1.0f + (fd90_minus_1 * schlick_fresnel(param));
        float param_1 = c_n_dot_l;
        float fd_l = 1.0f + (fd90_minus_1 * schlick_fresnel(param_1));
        diffuse = light_color * ((((0.3183098733425140380859375f * fd_v) * fd_l) * c_n_dot_l) * attenuation);
    }
    if (skin_look)
    {
        float f90 = clamp(50.0f * f0.y, 0.0f, 1.0f);
        float param_2 = c_l_dot_h;
        float3 f = f0 + ((f90.xxx - f0) * schlick_fresnel(param_2));
        float lobe1 = 0.0f;
        if (roughness > 0.0f)
        {
            float alpha1 = roughness * roughness;
            float a1 = c_n_dot_h * alpha1;
            float k1 = alpha1 / ((1.0f - (c_n_dot_h * c_n_dot_h)) + (a1 * a1));
            float d1 = (k1 * k1) * 0.3183098733425140380859375f;
            float g1 = 0.5f / lerp((2.0f * c_n_dot_l) * c_n_dot_v, c_n_dot_l + c_n_dot_v, alpha1);
            lobe1 = d1 * g1;
        }
        float lobe2 = 0.0f;
        if (skin_roughness_2 > 0.0f)
        {
            float alpha2 = skin_roughness_2 * skin_roughness_2;
            float a2 = c_n_dot_h * alpha2;
            float k2 = alpha2 / ((1.0f - (c_n_dot_h * c_n_dot_h)) + (a2 * a2));
            float d2 = (k2 * k2) * 0.3183098733425140380859375f;
            float g2 = 0.5f / lerp((2.0f * c_n_dot_l) * c_n_dot_v, c_n_dot_l + c_n_dot_v, alpha2);
            lobe2 = d2 * g2;
        }
        float dg = lerp(lobe1, lobe2, skin_lobe_mix) * cavity_factor;
        specular = ((f * (c_n_dot_l * dg)) * light_color) * (attenuation * specular_amount);
    }
    else
    {
        if (roughness > 0.0f)
        {
            float alpha = roughness * roughness;
            float a = c_n_dot_h * alpha;
            float k = alpha / ((1.0f - (c_n_dot_h * c_n_dot_h)) + (a * a));
            float d = (k * k) * 0.3183098733425140380859375f;
            float g = 0.5f / lerp((2.0f * c_n_dot_l) * c_n_dot_v, c_n_dot_l + c_n_dot_v, alpha);
            float f90_1 = clamp(50.0f * f0.y, 0.0f, 1.0f);
            float param_3 = c_l_dot_h;
            float3 f_1 = f0 + ((f90_1.xxx - f0) * schlick_fresnel(param_3));
            specular = ((f_1 * ((c_n_dot_l * d) * g)) * light_color) * (attenuation * specular_amount);
        }
    }
    if (specular_only)
    {
        return specular;
    }
    return ((diffuse * base) * (1.0f - metallic)) + specular;
}

float3 direct_light(uint layers, float3 _point, float3 face, float3 n, float3 v, float3 f0, float roughness, float metallic, float3 base, bool skin_look, float skin_roughness_2, float skin_lobe_mix, float cavity_factor, bool specular_only, inout uint counter)
{
    float3 sum = 0.0f.xxx;
    float3 toward;
    float _distance;
    for (uint k = 0u; k < _1077_size.w; k++)
    {
        Light _1476;
        _1476.position = _1472.Load<float4>(k * 96 + 0);
        _1476.direction = _1472.Load<float4>(k * 96 + 16);
        _1476.color = _1472.Load<float4>(k * 96 + 32);
        _1476.params = _1472.Load<float4>(k * 96 + 48);
        _1476.masks = _1472.Load<uint4>(k * 96 + 64);
        _1476.shadow = _1472.Load<float4>(k * 96 + 80);
        Light _1477;
        _1477.position = _1476.position;
        _1477.direction = _1476.direction;
        _1477.color = _1476.color;
        _1477.params = _1476.params;
        _1477.masks = _1476.masks;
        _1477.shadow = _1476.shadow;
        Light light = _1477;
        if ((light.masks.x & layers) == 0u)
        {
            continue;
        }
        float attenuation = 1.0f;
        if (light.direction.w == 0.0f)
        {
            toward = normalize(light.direction.xyz);
            _distance = 3.4028234663852885981170418348452e+38f;
        }
        else
        {
            float3 to_light = light.position.xyz - _point;
            _distance = length(to_light);
            if (!(_distance > 0.0f))
            {
                continue;
            }
            toward = to_light / _distance.xxx;
            float nd = _distance * light.position.w;
            nd *= nd;
            nd *= nd;
            nd = max(1.0f - nd, 0.0f);
            nd *= nd;
            float param = max(_distance, 9.9999997473787516355514526367188e-05f);
            float param_1 = -light.params.x;
            attenuation = nd * power(param, param_1);
            if (light.direction.w == 2.0f)
            {
                float cone = light.params.y;
                float scos = max(dot(-toward, light.direction.xyz), cone);
                float rim = max(9.9999997473787516355514526367188e-05f, (1.0f - scos) / (1.0f - cone));
                float param_2 = rim;
                float param_3 = light.params.z;
                attenuation *= (1.0f - power(param_2, param_3));
            }
            if (!(attenuation > 0.0f))
            {
                continue;
            }
            _distance *= 0.99989998340606689453125f;
        }
        if (dot(n, toward) <= 0.0f)
        {
            continue;
        }
        float visible = 1.0f;
        bool _1597 = light.masks.z != 0u;
        bool _1603;
        if (_1597)
        {
            _1603 = light.shadow.x > 0.0f;
        }
        else
        {
            _1603 = _1597;
        }
        if (_1603)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1623 = blocked(param_7, param_8, param_9, param_10);
            if (_1623))hlsl",
    R"hlsl(
            {
                visible = 1.0f - light.shadow.x;
            }
        }
        if (visible <= 0.0f)
        {
            continue;
        }
        float3 param_11 = n;
        float3 param_12 = toward;
        float3 param_13 = v;
        float3 param_14 = light.color.xyz;
        float param_15 = attenuation * visible;
        float3 param_16 = f0;
        float param_17 = roughness;
        float param_18 = metallic;
        float param_19 = light.color.w;
        float3 param_20 = base;
        bool param_21 = skin_look;
        float param_22 = skin_roughness_2;
        float param_23 = skin_lobe_mix;
        float param_24 = cavity_factor;
        bool param_25 = specular_only;
        sum += light_compute_ex(param_11, param_12, param_13, param_14, param_15, param_16, param_17, param_18, param_19, param_20, param_21, param_22, param_23, param_24, param_25);
    }
    return sum;
}

Met meet(float3 origin, float3 direction, float limit, uint seed, bool separate_sss, inout uint counter)
{
    RayQuery<RAY_FLAG_NONE> query_1;
    Met met;
    met.hit = false;
    met.unshaded = false;
    met.skin_look = false;
    met.draw_index = 0u;
    met.base = 0.0f.xxx;
    met.normal = 0.0f.xxx;
    met.metallic = 0.0f;
    met.roughness = 0.0f;
    met.skin_roughness_2 = 0.25f;
    met.skin_lobe_mix = 0.85000002384185791015625f;
    met.cavity_factor = 1.0f;
    met.scatter_distance_m = 0.0f;
    met.emitted = 0.0f.xxx;
    met._point = 0.0f.xxx;
    met.face = 0.0f.xxx;
    met.v = 0.0f.xxx;
    met.f0 = 0.0f.xxx;
    met.direct = 0.0f.xxx;
    RayDesc _8ident = {origin, 0.0f, direction, limit};
    query_1.TraceRayInline(scene, 0u, 1u, _8ident);
    for (;;)
    {
        bool _2184 = query_1.Proceed();
        if (_2184)
        {
            float3 param = direction;
            uint param_1 = seed;
            if (keeps(query_1, param, param_1))
            {
                query_1.CommitNonOpaqueTriangleHit();
            }
            continue;
        }
        else
        {
            break;
        }
    }
    uint _2192 = query_1.CommittedStatus();
    if (_2192 == 0u)
    {
        return met;
    }
    met.hit = true;
    int _2200 = query_1.CommittedInstanceID();
    uint index = uint(_2200);
    met.draw_index = index;
    Draw _2207;
    _2207.albedo = _902.Load<float4>(index * 256 + 0);
    _2207.emission = _902.Load<float4>(index * 256 + 16);
    _2207.surface = _902.Load<float4>(index * 256 + 32);
    _2207.metallic_channel = _902.Load<float4>(index * 256 + 48);
    _2207.roughness_channel = _902.Load<float4>(index * 256 + 64);
    _2207.options = _902.Load<uint4>(index * 256 + 80);
    [unroll]
    for (int _9ident = 0; _9ident < 3; _9ident++)
    {
        _2207.normal_rows[_9ident] = _902.Load<float4>(_9ident * 16 + index * 256 + 96);
    }
    _2207.uv1 = _902.Load<float4>(index * 256 + 144);
    _2207.buffers = _902.Load<uint4>(index * 256 + 160);
    _2207.textures = _902.Load<uint4>(index * 256 + 176);
    _2207.more = _902.Load<uint4>(index * 256 + 192);
    _2207.look = _902.Load<float4>(index * 256 + 208);
    _2207.look_detail = _902.Load<float4>(index * 256 + 224);
    _2207.skin_textures = _902.Load<uint4>(index * 256 + 240);
    Draw _2208;
    _2208.albedo = _2207.albedo;
    _2208.emission = _2207.emission;
    _2208.surface = _2207.surface;
    _2208.metallic_channel = _2207.metallic_channel;
    _2208.roughness_channel = _2207.roughness_channel;
    _2208.options = _2207.options;
    _2208.normal_rows[0] = _2207.normal_rows[0];
    _2208.normal_rows[1] = _2207.normal_rows[1];
    _2208.normal_rows[2] = _2207.normal_rows[2];
    _2208.uv1 = _2207.uv1;
    _2208.buffers = _2207.buffers;
    _2208.textures = _2207.textures;
    _2208.more = _2207.more;
    _2208.look = _2207.look;
    _2208.look_detail = _2207.look_detail;
    _2208.skin_textures = _2207.skin_textures;
    Draw draw = _2208;
    int _2210 = query_1.CommittedPrimitiveIndex();
    float2 _2212 = query_1.CommittedTriangleBarycentrics();
    float4x3 _2213 = query_1.CommittedObjectToWorld4x3();
    Draw param_2 = draw;
    uint param_3 = uint(_2210);
    float2 param_4 = _2212;
    float4x3 param_5 = _2213;
    Pixel pixel = pixel_at(param_2, param_3, param_4, param_5);
    uint flags = draw.options.x;
    bool front = dot(direction, pixel.face) > 0.0f;
    if ((flags & 2048u) != 0u)
    {
        float3 param_6 = draw.albedo.xyz;
        uint param_7 = draw.textures.x;
        float2 param_8 = pixel.uv;
        float3 albedo_rgb = srgb_to_linear(param_6) * texel(param_7, param_8).xyz;
        if ((flags & 2u) != 0u)
        {
            float3 param_9 = pixel.color.xyz;
            albedo_rgb *= srgb_to_linear(param_9);
        }
        met.base = albedo_rgb;
    }
    else
    {
        Draw param_10 = draw;
        Pixel param_11 = pixel;
        float4 color = albedo_at(param_10, param_11);
        float3 param_12 = color.xyz;
        met.base = srgb_to_linear(param_12);
    }
    if ((flags & 1u) != 0u)
    {
        met.unshaded = true;
        return met;
    }
    uint param_13 = draw.textures.y;
    float2 param_14 = pixel.uv;
    met.metallic = draw.surface.x * dot(texel(param_13, param_14), draw.metallic_channel);
    uint param_15 = draw.textures.z;
    float2 param_16 = pixel.uv;
    met.roughness = draw.surface.y * dot(texel(param_15, param_16), draw.roughness_channel);
    bool _2315 = draw.look.x > 0.5f;
    bool _2322;
    if (_2315)
    {
        _2322 = draw.look.x < 1.5f;
    }
    else
    {
        _2322 = _2315;
    }
    bool is_skin = _2322;
    met.skin_look = is_skin;
    met.skin_roughness_2 = draw.look.y;
    met.skin_lobe_mix = draw.look.z;
    if (is_skin)
    {
        float _2339;
        if ((flags & 131072u) != 0u)
        {
            uint param_17 = draw.skin_textures.y;
            float2 param_18 = pixel.uv;
            _2339 = texel(param_17, param_18).x;
        }
        else
        {
            _2339 = 1.0f;
        }
        float cavity = _2339;
        met.cavity_factor = 1.0f - (draw.look.w * (1.0f - cavity));
        float _2364;
        if ((flags & 65536u) != 0u)
        {
            uint param_19 = draw.skin_textures.x;
            float2 param_20 = pixel.uv;
            _2364 = texel(param_19, param_20).x;
        }
        else
        {
            _2364 = 1.0f;
        }
        float scatter_scale = _2364;
        bool _2379 = draw.skin_textures.w != 0u;
        bool _2385;
        if (_2379)
        {
            _2385 = draw.look_detail.w > 0.0f;
        }
        else
        {
            _2385 = _2379;
        }
        if (_2385)
        {
            met.scatter_distance_m = draw.look_detail.w * scatter_scale;
        }
    }
    float view_distance = length(pixel.world - origin);
    Draw param_21 = draw;
    Pixel param_22 = pixel;
    bool param_23 = front;
    bool param_24 = is_skin;
    float param_25 = view_distance;
    float3 normal = shade_normal(param_21, param_22, param_23, param_24, param_25);
    float3 emitted;
    if ((flags & 4096u) != 0u)
    {
        float3 param_26 = draw.emission.xyz;
        emitted = srgb_to_linear(param_26);
        if ((flags & 8u) != 0u)
        {
            uint param_27 = draw.textures.w;
            float2 param_28 = pixel.uv;
            emitted += texel(param_27, param_28).xyz;
        }
        met.emitted = emitted * draw.emission.w;
    }
    else
    {
        emitted = draw.emission.xyz;
        if ((flags & 8u) != 0u)
        {
            uint param_29 = draw.textures.w;
            float2 param_30 = pixel.uv;
            emitted += texel(param_29, param_30).xyz;
        }
        float3 param_31 = emitted;
        met.emitted = srgb_to_linear(param_31) * draw.emission.w;
    }
    met.v = -direction;
    met.face = normalize(pixel.face);
    if (dot(met.face, met.v) < 0.0f)
    {
        met.face = -met.face;
    }
    if (dot(normal, met.v) <= 0.0f)
    {
        normal = met.face;
    }
    met.normal = norma)hlsl",
    R"hlsl(l;
    met._point = pixel.world;
    float specular = draw.surface.z;
    float _2507;
    if (is_skin)
    {
        _2507 = 0.0280000008642673492431640625f;
    }
    else
    {
        _2507 = (0.1599999964237213134765625f * specular) * specular;
    }
    float dielectric = _2507;
    met.f0 = dielectric.xxx + ((met.base - dielectric.xxx) * met.metallic);
    bool _2533 = separate_sss && is_skin;
    bool _2539;
    if (_2533)
    {
        _2539 = met.scatter_distance_m > 0.0f;
    }
    else
    {
        _2539 = _2533;
    }
    bool _2545;
    if (_2539)
    {
        _2545 = met.metallic < 1.0f;
    }
    else
    {
        _2545 = _2539;
    }
    bool sss_active = _2545;
    uint param_32 = draw.options.z;
    float3 param_33 = met._point;
    float3 param_34 = met.face;
    float3 param_35 = normal;
    float3 param_36 = met.v;
    float3 param_37 = met.f0;
    float param_38 = met.roughness;
    float param_39 = met.metallic;
    float3 param_40 = met.base;
    bool param_41 = is_skin;
    float param_42 = met.skin_roughness_2;
    float param_43 = met.skin_lobe_mix;
    float param_44 = met.cavity_factor;
    bool param_45 = sss_active;
    uint param_46 = counter;
    float3 _2587 = direct_light(param_32, param_33, param_34, param_35, param_36, param_37, param_38, param_39, param_40, param_41, param_42, param_43, param_44, param_45, param_46);
    counter = param_46;
    met.direct = _2587;
    return met;
}

float3 environment(float3 direction)
{
    if (_1077_ambient.w == 0.0f)
    {
        return _1077_ambient.xyz;
    }
    float3 turned = float3(dot(_1077_sky_rows[0].xyz, direction), dot(_1077_sky_rows[1].xyz, direction), dot(_1077_sky_rows[2].xyz, direction));
    float3 param = environment_map.SampleLevel(_environment_map_sampler, turned, 0.0f).xyz;
    float3 sky = srgb_to_linear(param) * _1077_sky_rows[0].w;
    return lerp(_1077_ambient.xyz, sky, _1077_sky_rows[1].w.xxx);
}

float4 reflection(float3 origin, float3 direction, uint seed)
{
    uint counter = 1u;
    float3 param = origin;
    float3 param_1 = direction;
    float param_2 = 3.4028234663852885981170418348452e+38f;
    uint param_3 = seed;
    bool param_4 = false;
    uint param_5 = counter;
    Met _2605 = meet(param, param_1, param_2, param_3, param_4, param_5);
    counter = param_5;
    Met met = _2605;
    if (!met.hit)
    {
        return 0.0f.xxxx;
    }
    if (met.unshaded)
    {
        return float4(met.base, 1.0f);
    }
    float3 mirror = normalize((met.normal * (2.0f * dot(met.v, met.normal))) - met.v);
    float3 param_6 = met.normal;
    float3 param_7 = mirror;
    float3 light = ((met.emitted + met.direct) + ((environment(param_6) * met.base) * (1.0f - met.metallic))) + (environment(param_7) * met.f0);
    return float4(light, 1.0f);
}

float4 reflections(uint2 pixel)
{
    float roughness = normal_texture.Load(int3(int2(pixel), 0)).w * 2.007874011993408203125f;
    bool _2842 = !(roughness < 0.699999988079071044921875f);
    float3 origin;
    float3 normal;
    float3 near;
    bool _2859;
    if (!_2842)
    {
        uint2 param = pixel;
        float3 param_1;
        float3 param_2;
        float3 param_3;
        bool _2854 = surface_at(param, param_1, param_2, param_3);
        origin = param_1;
        normal = param_2;
        near = param_3;
        _2859 = !_2854;
    }
    else
    {
        _2859 = _2842;
    }
    if (_2859)
    {
        return 0.0f.xxxx;
    }
    float3 view = normalize(near - origin);
    uint at = (pixel.y * _1077_size.x) + pixel.x;
    uint param_4 = 176u;
    uint _2881 = mix_bits(param_4);
    uint param_5 = at ^ _2881;
    uint _2884 = mix_bits(param_5);
    uint seed = _2884;
    float rough = max(roughness, 0.02999999932944774627685546875f);
    float3 sum = 0.0f.xxx;
    uint met = 0u;
    for (uint s = 0u; s < _1077_size.z; s++)
    {
        uint param_6 = seed;
        float u = frac(unit_of(param_6) + (float(s) * 0.75487768650054931640625f));
        uint param_7 = seed;
        uint _2914 = mix_bits(param_7);
        uint param_8 = _2914;
        float v = frac(unit_of(param_8) + (float(s) * 0.56984031200408935546875f));
        float3 param_9 = normal;
        float3 param_10 = view;
        float param_11 = rough * rough;
        float param_12 = u;
        float param_13 = v;
        float3 h = sample_visible_normal(param_9, param_10, param_11, param_12, param_13);
        float3 way = normalize((h * (2.0f * dot(view, h))) - view);
        if (dot(way, normal) <= 0.0f)
        {
            continue;
        }
        uint param_14 = 11534336u ^ s;
        uint _2960 = mix_bits(param_14);
        uint param_15 = at ^ _2960;
        uint _2963 = mix_bits(param_15);
        float3 param_16 = origin;
        float3 param_17 = way;
        uint param_18 = _2963;
        float4 _2969 = reflection(param_16, param_17, param_18);
        float4 light = _2969;
        if (light.w > 0.0f)
        {
            sum += light.xyz;
            met++;
        }
    }
    float share = 1.0f / float(_1077_size.z);
    return float4(sum * share, float(met) * share);
}

float3 traced_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3009 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3009)
    {
        return 0.0f.xxx;
    }
    uint at = (pixel.y * _1077_size.x) + pixel.x;
    uint param_4 = 192u;
    uint _3030 = mix_bits(param_4);
    uint param_5 = at ^ _3030;
    uint _3033 = mix_bits(param_5);
    uint seed = _3033;
    float3 param_6 = normal;
    float3 param_7;
    float3 param_8;
    basis(param_6, param_7, param_8);
    float3 t = param_7;
    float3 b = param_8;
    float3 sum = 0.0f.xxx;
    float3 _3121;
    for (uint s = 0u; s < _1077_gi.x; s++)
    {
        uint param_9 = seed;
        float u = frac(unit_of(param_9) + (float(s) * 0.75487768650054931640625f));
        uint param_10 = seed;
        uint _3066 = mix_bits(param_10);
        uint param_11 = _3066;
        float v = frac(unit_of(param_11) + (float(s) * 0.56984031200408935546875f));
        float reach = sqrt(u);
        float turn = 6.283185482025146484375f * v;
        float3 way = normalize(((t * (reach * cos(turn))) + (b * (reach * sin(turn)))) + (normal * sqrt(max(0.0f, 1.0f - u))));
        uint param_12 = 12582912u ^ s;
        uint _3108 = mix_bits(param_12);
        uint param_13 = at ^ _3108;
        uint _3111 = mix_bits(param_13);
        float3 param_14 = origin;
        float3 param_15 = way;
        uint param_16 = _3111;
        float4 _3117 = reflection(param_14, param_15, param_16);
        float4 light = _3117;
        if (light.w > 0.0f)
        {
            _3121 = light.xyz;
        }
        else
        {
            float3 param_17 = way;
            _3121 = environment(param_17);
        }
        sum += _3121;
    }
    return sum / float(_1077_gi.x).xxx;
}

float3 smoothed_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3151 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3151)
    {
        return 0.0f.xxx;
    }
    float reach = (0.0199999995529651641845703125f * length(near - origin)) + 0.00999999977648258209228515625f;
    float3 sum = 0.0f.xxx;
    float total = 0.0f;
    float3 param_5;
    float3 param_6;
    float3 param_7;
    for (int dy = -2; dy <= 2; dy++)
    {
        for (int dx = -2; dx <= 2; dx++)
        {
            int2 other = int2(pixel) + int2(dx, dy);
            bool _3198 = other.x < 0;
            bool _3205;
            if (!_3198)
            {
                _3205 = other.y < 0;
            }
            else
            {
                _3205 = _3198;
            }
            bool _3215;
            if (!_3205)
            {
                _3215 )hlsl",
    R"hlsl(= other.x >= int(_1077_size.x);
            }
            else
            {
                _3215 = _3205;
            }
            bool _3225;
            if (!_3215)
            {
                _3225 = other.y >= int(_1077_size.y);
            }
            else
            {
                _3225 = _3215;
            }
            if (_3225)
            {
                continue;
            }
            uint2 param_4 = uint2(other);
            bool _3238 = surface_at(param_4, param_5, param_6, param_7);
            float3 other_origin = param_5;
            float3 other_normal = param_6;
            float3 other_near = param_7;
            if (!_3238)
            {
                continue;
            }
            float facing = max(0.0f, dot(normal, other_normal));
            for (int i = 0; i < 3; i++)
            {
                facing *= facing;
            }
            float off = abs(dot(normal, other_origin - origin));
            float weight = facing * max(0.0f, 1.0f - (off / reach));
            sum += (gi_traced[other].xyz * weight);
            total += weight;
        }
    }
    return sum / total.xxx;
}

float next_random(uint seed, inout uint counter)
{
    uint param = counter;
    uint _3307 = mix_bits(param);
    uint param_1 = seed ^ _3307;
    uint _3310 = mix_bits(param_1);
    uint bits = _3310;
    counter++;
    uint param_2 = bits;
    return unit_of(param_2);
}

float burley_profile_f(float r, float d)
{
    if (!(d > 0.0f))
    {
        return 0.0f;
    }
    float rs = max(r, 9.9999999747524270787835121154785e-07f);
    return (exp((-rs) / d) + exp((-rs) / (3.0f * d))) / ((25.1327419281005859375f * d) * rs);
}

BssrdfExit sample_skin_bssrdf(uint target_draw, float scatter_distance_m, float3 p_in, float3 n_frame, uint seed, inout uint counter)
{
    RayQuery<RAY_FLAG_NONE> probe;
    BssrdfExit exit_out;
    exit_out.hit = false;
    exit_out._point = 0.0f.xxx;
    exit_out.normal = 0.0f.xxx;
    exit_out.face = 0.0f.xxx;
    exit_out.base = 0.0f.xxx;
    exit_out.weight = 0.0f.xxx;
    float3 d_rgb = float3(1.0f, 0.388999998569488525390625f, 0.1940000057220458984375f) * scatter_distance_m;
    uint param = seed;
    uint param_1 = counter;
    float _3392 = next_random(param, param_1);
    counter = param_1;
    float u_ch = _3392;
    float _3398;
    if (u_ch < 0.3333333432674407958984375f)
    {
        _3398 = d_rgb.x;
    }
    else
    {
        float _3407;
        if (u_ch < 0.666666686534881591796875f)
        {
            _3407 = d_rgb.y;
        }
        else
        {
            _3407 = d_rgb.z;
        }
        _3398 = _3407;
    }
    float d_ch = _3398;
    uint param_2 = seed;
    uint param_3 = counter;
    float _3422 = next_random(param_2, param_3);
    counter = param_3;
    float u_mix = _3422;
    uint param_4 = seed;
    uint param_5 = counter;
    float _3429 = next_random(param_4, param_5);
    counter = param_5;
    float u_r = max(_3429, 1.0000000116860974230803549289703e-07f);
    uint param_6 = seed;
    uint param_7 = counter;
    float _3438 = next_random(param_6, param_7);
    counter = param_7;
    float u_phi = _3438;
    uint param_8 = seed;
    uint param_9 = counter;
    float _3445 = next_random(param_8, param_9);
    counter = param_9;
    float u_axis = _3445;
    uint param_10 = counter;
    uint _3451 = mix_bits(param_10);
    uint param_11 = seed ^ _3451;
    uint _3454 = mix_bits(param_11);
    uint probe_seed = _3454;
    counter++;
    if (!(d_ch > 0.0f))
    {
        return exit_out;
    }
    float r_max = 19.8602237701416015625f * d_ch;
    float _3471;
    if (u_mix < 0.25f)
    {
        _3471 = (-d_ch) * log(u_r);
    }
    else
    {
        _3471 = ((-3.0f) * d_ch) * log(u_r);
    }
    float r = _3471;
    if (!(r < r_max))
    {
        return exit_out;
    }
    float half_len = sqrt(max(0.0f, (r_max * r_max) - (r * r)));
    if (!(half_len > 9.9999999747524270787835121154785e-07f))
    {
        return exit_out;
    }
    float3 param_12 = n_frame;
    float3 param_13;
    float3 param_14;
    basis(param_12, param_13, param_14);
    float3 t = param_13;
    float3 b = param_14;
    float3 axis;
    float3 u_vec;
    float3 v_vec;
    if (u_axis < 0.5f)
    {
        axis = n_frame;
        u_vec = t;
        v_vec = b;
    }
    else
    {
        if (u_axis < 0.75f)
        {
            axis = t;
            u_vec = b;
            v_vec = n_frame;
        }
        else
        {
            axis = b;
            u_vec = n_frame;
            v_vec = t;
        }
    }
    float phi = 6.283185482025146484375f * u_phi;
    float3 p_disc = (p_in + (u_vec * (r * cos(phi)))) + (v_vec * (r * sin(phi)));
    float3 probe_origin = p_disc + (axis * half_len);
    float3 probe_dir = -axis;
    float probe_len = 2.0f * half_len;
    uint hit_count = 0u;
    uint chosen_prim = 0u;
    float2 chosen_bary = 0.0f.xx;
    float4x3 chosen_xform = float4x3(float3(1.0f, 0.0f, 0.0f), float3(0.0f, 1.0f, 0.0f), float3(0.0f, 0.0f, 1.0f), 0.0f.xxx);
    RayDesc _10ident = {probe_origin, 0.0f, probe_dir, probe_len};
    probe.TraceRayInline(scene, 2u, 1u, _10ident);
    for (;;)
    {
        bool _3591 = probe.Proceed();
        if (_3591)
        {
            int _3593 = probe.CandidateInstanceID();
            uint cand_idx = uint(_3593);
            if (cand_idx != target_draw)
            {
                continue;
            }
            float _3602 = probe.CandidateTriangleRayT();
            float cand_t = _3602;
            if (!((cand_t > 0.0f) && (cand_t < probe_len)))
            {
                continue;
            }
            hit_count++;
            uint param_15 = hit_count;
            uint _3619 = mix_bits(param_15);
            uint param_16 = probe_seed ^ _3619;
            uint _3622 = mix_bits(param_16);
            uint param_17 = _3622;
            float u_res = unit_of(param_17);
            bool _3626 = hit_count == 1u;
            bool _3635;
            if (!_3626)
            {
                _3635 = (u_res * float(hit_count)) < 1.0f;
            }
            else
            {
                _3635 = _3626;
            }
            if (_3635)
            {
                int _3638 = probe.CandidatePrimitiveIndex();
                chosen_prim = uint(_3638);
                float2 _3640 = probe.CandidateTriangleBarycentrics();
                chosen_bary = _3640;
                float4x3 _3641 = probe.CandidateObjectToWorld4x3();
                chosen_xform = _3641;
            }
            continue;
        }
        else
        {
            break;
        }
    }
    if (hit_count == 0u)
    {
        return exit_out;
    }
    Draw _3651;
    _3651.albedo = _902.Load<float4>(target_draw * 256 + 0);
    _3651.emission = _902.Load<float4>(target_draw * 256 + 16);
    _3651.surface = _902.Load<float4>(target_draw * 256 + 32);
    _3651.metallic_channel = _902.Load<float4>(target_draw * 256 + 48);
    _3651.roughness_channel = _902.Load<float4>(target_draw * 256 + 64);
    _3651.options = _902.Load<uint4>(target_draw * 256 + 80);
    [unroll]
    for (int _11ident = 0; _11ident < 3; _11ident++)
    {
        _3651.normal_rows[_11ident] = _902.Load<float4>(_11ident * 16 + target_draw * 256 + 96);
    }
    _3651.uv1 = _902.Load<float4>(target_draw * 256 + 144);
    _3651.buffers = _902.Load<uint4>(target_draw * 256 + 160);
    _3651.textures = _902.Load<uint4>(target_draw * 256 + 176);
    _3651.more = _902.Load<uint4>(target_draw * 256 + 192);
    _3651.look = _902.Load<float4>(target_draw * 256 + 208);
    _3651.look_detail = _902.Load<float4>(target_draw * 256 + 224);
    _3651.skin_textures = _902.Load<uint4>(target_draw * 256 + 240);
    Draw _3652;
    _3652.albedo = _3651.albedo;
    _3652.emission = _3651.emission;
    _3652.surface = _3651.surface;
    _3652.metallic_channel = _3651.metallic_channel;
    _3652.roughness_channel = _3651.roughness_channel;
    _3652.options = _3651.options;
    _3652.normal_rows)hlsl",
    R"hlsl([0] = _3651.normal_rows[0];
    _3652.normal_rows[1] = _3651.normal_rows[1];
    _3652.normal_rows[2] = _3651.normal_rows[2];
    _3652.uv1 = _3651.uv1;
    _3652.buffers = _3651.buffers;
    _3652.textures = _3651.textures;
    _3652.more = _3651.more;
    _3652.look = _3651.look;
    _3652.look_detail = _3651.look_detail;
    _3652.skin_textures = _3651.skin_textures;
    Draw draw = _3652;
    Draw param_18 = draw;
    uint param_19 = chosen_prim;
    float2 param_20 = chosen_bary;
    float4x3 param_21 = chosen_xform;
    Pixel pixel = pixel_at(param_18, param_19, param_20, param_21);
    uint flags = draw.options.x;
    float3 base_out;
    if ((flags & 2048u) != 0u)
    {
        float3 param_22 = draw.albedo.xyz;
        uint param_23 = draw.textures.x;
        float2 param_24 = pixel.uv;
        base_out = srgb_to_linear(param_22) * texel(param_23, param_24).xyz;
        if ((flags & 2u) != 0u)
        {
            float3 param_25 = pixel.color.xyz;
            base_out *= srgb_to_linear(param_25);
        }
    }
    else
    {
        Draw param_26 = draw;
        Pixel param_27 = pixel;
        float3 param_28 = albedo_at(param_26, param_27).xyz;
        base_out = srgb_to_linear(param_28);
    }
    Draw param_29 = draw;
    Pixel param_30 = pixel;
    bool param_31 = true;
    bool param_32 = true;
    float param_33 = 0.0f;
    float3 n_out = shade_normal(param_29, param_30, param_31, param_32, param_33);
    float3 face_out = normalize(-pixel.face);
    if (dot(face_out, n_out) < 0.0f)
    {
        face_out = -face_out;
    }
    float3 delta = pixel.world - p_in;
    float d2 = dot(delta, delta);
    float d_3d = sqrt(d2);
    float3 _3745[3] = { n_frame, t, b };
    float3 axes[3] = _3745;
    float pdf_mis = 0.0f;
    for (int a = 0; a < 3; a++)
    {
        float proj_n = abs(dot(face_out, axes[a]));
        if (!(proj_n > 0.0f))
        {
            continue;
        }
        float z_a = dot(delta, axes[a]);
        float r_a = sqrt(max(0.0f, d2 - (z_a * z_a)));
        float ch_pdf = 0.0f;
        if (d_3d < (19.8602237701416015625f * d_rgb.x))
        {
            float param_34 = r_a;
            float param_35 = d_rgb.x;
            ch_pdf += (0.3333333432674407958984375f * burley_profile_f(param_34, param_35));
        }
        if (d_3d < (19.8602237701416015625f * d_rgb.y))
        {
            float param_36 = r_a;
            float param_37 = d_rgb.y;
            ch_pdf += (0.3333333432674407958984375f * burley_profile_f(param_36, param_37));
        }
        if (d_3d < (19.8602237701416015625f * d_rgb.z))
        {
            float param_38 = r_a;
            float param_39 = d_rgb.z;
            ch_pdf += (0.3333333432674407958984375f * burley_profile_f(param_38, param_39));
        }
        pdf_mis += ((_3749[a] * proj_n) * ch_pdf);
    }
    if (!(pdf_mis > 9.9999996826552253889678874634872e-21f))
    {
        return exit_out;
    }
    float hit_scale = float(hit_count) / pdf_mis;
    exit_out.hit = true;
    exit_out._point = pixel.world;
    exit_out.normal = n_out;
    exit_out.face = face_out;
    exit_out.base = base_out;
    float param_40 = d_3d;
    float param_41 = d_rgb.x;
    float param_42 = d_3d;
    float param_43 = d_rgb.y;
    float param_44 = d_3d;
    float param_45 = d_rgb.z;
    exit_out.weight = float3(burley_profile_f(param_40, param_41), burley_profile_f(param_42, param_43), burley_profile_f(param_44, param_45)) * hit_scale;
    return exit_out;
}

float3 direct_diffuse_light(uint layers, float3 _point, float3 face, float3 n, inout uint counter)
{
    float3 sum = 0.0f.xxx;
    float3 toward;
    float _distance;
    for (uint k = 0u; k < _1077_size.w; k++)
    {
        Light _1691;
        _1691.position = _1472.Load<float4>(k * 96 + 0);
        _1691.direction = _1472.Load<float4>(k * 96 + 16);
        _1691.color = _1472.Load<float4>(k * 96 + 32);
        _1691.params = _1472.Load<float4>(k * 96 + 48);
        _1691.masks = _1472.Load<uint4>(k * 96 + 64);
        _1691.shadow = _1472.Load<float4>(k * 96 + 80);
        Light _1692;
        _1692.position = _1691.position;
        _1692.direction = _1691.direction;
        _1692.color = _1691.color;
        _1692.params = _1691.params;
        _1692.masks = _1691.masks;
        _1692.shadow = _1691.shadow;
        Light light = _1692;
        if ((light.masks.x & layers) == 0u)
        {
            continue;
        }
        float attenuation = 1.0f;
        if (light.direction.w == 0.0f)
        {
            toward = normalize(light.direction.xyz);
            _distance = 3.4028234663852885981170418348452e+38f;
        }
        else
        {
            float3 to_light = light.position.xyz - _point;
            _distance = length(to_light);
            if (!(_distance > 0.0f))
            {
                continue;
            }
            toward = to_light / _distance.xxx;
            float nd = _distance * light.position.w;
            nd *= nd;
            nd *= nd;
            nd = max(1.0f - nd, 0.0f);
            nd *= nd;
            float param = max(_distance, 9.9999997473787516355514526367188e-05f);
            float param_1 = -light.params.x;
            attenuation = nd * power(param, param_1);
            if (light.direction.w == 2.0f)
            {
                float cone = light.params.y;
                float scos = max(dot(-toward, light.direction.xyz), cone);
                float rim = max(9.9999997473787516355514526367188e-05f, (1.0f - scos) / (1.0f - cone));
                float param_2 = rim;
                float param_3 = light.params.z;
                attenuation *= (1.0f - power(param_2, param_3));
            }
            if (!(attenuation > 0.0f))
            {
                continue;
            }
            _distance *= 0.99989998340606689453125f;
        }
        float n_dot_l = dot(n, toward);
        if (n_dot_l <= 0.0f)
        {
            continue;
        }
        float visible = 1.0f;
        bool _1812 = light.masks.z != 0u;
        bool _1818;
        if (_1812)
        {
            _1818 = light.shadow.x > 0.0f;
        }
        else
        {
            _1818 = _1812;
        }
        if (_1818)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1838 = blocked(param_7, param_8, param_9, param_10);
            if (_1838)
            {
                visible = 1.0f - light.shadow.x;
            }
        }
        if (visible <= 0.0f)
        {
            continue;
        }
        sum += (light.color.xyz * (((attenuation * visible) * n_dot_l) / 3.1415927410125732421875f));
    }
    return sum;
}

float ggx(float cos_theta, float alpha)
{
    float a = cos_theta * alpha;
    float k = alpha / ((1.0f - (cos_theta * cos_theta)) + (a * a));
    return (k * k) / 3.1415927410125732421875f;
}

float smith(float cos_theta, float alpha)
{
    float a2 = alpha * alpha;
    return (2.0f * cos_theta) / (cos_theta + sqrt(a2 + (((1.0f - a2) * cos_theta) * cos_theta)));
}

float3 light_compute(float3 n, float3 l, float3 v, float3 light_color, float attenuation, float3 f0, float roughness, float metallic, float specular_amount, float3 base)
{
    float3 param = n;
    float3 param_1 = l;
    float3 param_2 = v;
    float3 param_3 = light_color;
    float param_4 = attenuation;
    float3 param_5 = f0;
    float param_6 = roughness;
    float param_7 = metallic;
    float param_8 = specular_amount;
    float3 param_9 = base;
    bool param_10 = false;
    float param_11 = 0.25f;
    float param_12 = 0.85000002384185791015625f;
    float param_13 = 1.0f;
    bool param_14 = false;
    return light_compute_ex(param, param_1, param_2, param_3, param_4, param_5, param_6, param_7, param_8, param_9)hlsl",
    R"hlsl(, param_10, param_11, param_12, param_13, param_14);
}

bool finite(float3 v)
{
    bool _3363 = !any(isnan(v));
    bool _3370;
    if (_3363)
    {
        _3370 = !any(isinf(v));
    }
    else
    {
        _3370 = _3363;
    }
    return _3370;
}

float4 trace_path(float x, float y, uint seed, inout uint counter)
{
    float2 ndc = float2(((x / float(_1077_size.x)) * 2.0f) - 1.0f, 1.0f - ((y / float(_1077_size.y)) * 2.0f));
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1077_to_world);
    float4 far_clip = mul(float4(ndc, 0.0f, 1.0f), _1077_to_world);
    float3 origin = near_clip.xyz / near_clip.w.xxx;
    float3 direction = (far_clip.xyz / far_clip.w.xxx) - origin;
    float limit = length(direction);
    bool _3947 = !(limit > 0.0f);
    bool _3953;
    if (!_3947)
    {
        _3953 = isinf(limit);
    }
    else
    {
        _3953 = _3947;
    }
    bool _3959;
    if (!_3953)
    {
        _3959 = isnan(limit);
    }
    else
    {
        _3959 = _3953;
    }
    if (_3959)
    {
        float4 half_clip = mul(float4(ndc, 0.5f, 1.0f), _1077_to_world);
        direction = (half_clip.xyz / half_clip.w.xxx) - origin;
        limit = 3.4028234663852885981170418348452e+38f;
    }
    direction = normalize(direction);
    float3 light = 0.0f.xxx;
    float3 throughput = 1.0f.xxx;
    BssrdfExit bssrdf_exit;
    float3 bounced;
    float3 param_61;
    float3 param_62;
    float3 param_74;
    float3 param_75;
    float3 param_108;
    float3 param_109;
    uint bounce = 0u;
    for (;;)
    {
        uint param = counter;
        uint _3992 = mix_bits(param);
        uint param_1 = seed ^ _3992;
        uint _3995 = mix_bits(param_1);
        uint trace_seed = _3995;
        counter++;
        float3 param_2 = origin;
        float3 param_3 = direction;
        float param_4 = limit;
        uint param_5 = trace_seed;
        bool param_6 = true;
        uint param_7 = counter;
        Met _4010 = meet(param_2, param_3, param_4, param_5, param_6, param_7);
        counter = param_7;
        Met met = _4010;
        if (!met.hit)
        {
            if (bounce == 0u)
            {
                return float4(light, 1.0f);
            }
            float3 param_8 = direction;
            light += (throughput * environment(param_8));
            break;
        }
        if (met.unshaded)
        {
            light += (throughput * met.base);
            break;
        }
        light += (throughput * (met.emitted + met.direct));
        bool _4063;
        if (met.skin_look)
        {
            _4063 = met.scatter_distance_m > 0.0f;
        }
        else
        {
            _4063 = met.skin_look;
        }
        bool _4069;
        if (_4063)
        {
            _4069 = met.metallic < 1.0f;
        }
        else
        {
            _4069 = _4063;
        }
        bool is_skin_sss = _4069;
        bssrdf_exit.hit = false;
        if (is_skin_sss)
        {
            uint param_9 = met.draw_index;
            float param_10 = met.scatter_distance_m;
            float3 param_11 = met._point;
            float3 param_12 = met.face;
            uint param_13 = seed;
            uint param_14 = counter;
            BssrdfExit _4091 = sample_skin_bssrdf(param_9, param_10, param_11, param_12, param_13, param_14);
            counter = param_14;
            bssrdf_exit = _4091;
            if (bssrdf_exit.hit)
            {
                uint param_15 = _902.Load<uint>(met.draw_index * 256 + 88);
                float3 param_16 = bssrdf_exit._point;
                float3 param_17 = bssrdf_exit.face;
                float3 param_18 = bssrdf_exit.normal;
                uint param_19 = counter;
                float3 _4114 = direct_diffuse_light(param_15, param_16, param_17, param_18, param_19);
                counter = param_19;
                float3 diff_light = _4114;
                light += ((((throughput * bssrdf_exit.weight) * bssrdf_exit.base) * (1.0f - met.metallic)) * diff_light);
            }
        }
        if (bounce >= _1077_paths.z)
        {
            break;
        }
        float3 n = met.normal;
        float roughness = max(met.roughness, 0.02999999932944774627685546875f);
        float alpha = roughness * roughness;
        float n_dot_v = max(dot(n, met.v), 9.9999997473787516355514526367188e-05f);
        float diffuse_weight = (1.0f - met.metallic) * dot(met.base, float3(0.2125999927520751953125f, 0.715200006961822509765625f, 0.072200000286102294921875f));
        float param_20 = n_dot_v;
        float fresnel = schlick_fresnel(param_20);
        float specular_weight = (((met.f0.x + ((1.0f - met.f0.x) * fresnel)) + (met.f0.y + ((1.0f - met.f0.y) * fresnel))) + (met.f0.z + ((1.0f - met.f0.z) * fresnel))) / 3.0f;
        if (met.skin_look)
        {
            specular_weight *= met.cavity_factor;
        }
        float total = diffuse_weight + specular_weight;
        if (!(total > 0.0f))
        {
            break;
        }
        float specular_share = specular_weight / total;
        if (diffuse_weight > 0.0f)
        {
            specular_share = clamp(specular_share, 0.100000001490116119384765625f, 0.89999997615814208984375f);
        }
        uint param_21 = seed;
        uint param_22 = counter;
        float _4234 = next_random(param_21, param_22);
        counter = param_22;
        float pick = _4234;
        uint param_23 = seed;
        uint param_24 = counter;
        float _4241 = next_random(param_23, param_24);
        counter = param_24;
        float u1 = _4241;
        uint param_25 = seed;
        uint param_26 = counter;
        float _4248 = next_random(param_25, param_26);
        counter = param_26;
        float u2 = _4248;
        if (met.skin_look)
        {
            float r2 = max(met.skin_roughness_2, 0.02999999932944774627685546875f);
            float a2 = r2 * r2;
            float lobe_mix = clamp(met.skin_lobe_mix, 0.0f, 1.0f);
            if (is_skin_sss)
            {
                if (pick < specular_share)
                {
                    uint param_27 = seed;
                    uint param_28 = counter;
                    float _4279 = next_random(param_27, param_28);
                    counter = param_28;
                    float alpha_pick = (_4279 < lobe_mix) ? a2 : alpha;
                    float3 param_29 = n;
                    float3 param_30 = met.v;
                    float param_31 = alpha_pick;
                    float param_32 = u1;
                    float param_33 = u2;
                    float3 h = sample_visible_normal(param_29, param_30, param_31, param_32, param_33);
                    bounced = (h * (2.0f * dot(met.v, h))) - met.v;
                    float n_dot_l = dot(n, bounced);
                    bool _4315 = n_dot_l <= 0.0f;
                    bool _4324;
                    if (!_4315)
                    {
                        _4324 = dot(met.face, bounced) <= 0.0f;
                    }
                    else
                    {
                        _4324 = _4315;
                    }
                    if (_4324)
                    {
                        break;
                    }
                    float3 h_eval = normalize(met.v + bounced);
                    float n_dot_h = clamp(dot(n, h_eval), 0.0f, 1.0f);
                    float param_34 = n_dot_h;
                    float param_35 = alpha;
                    float param_36 = n_dot_v;
                    float param_37 = alpha;
                    float pdf1 = (ggx(param_34, param_35) * smith(param_36, param_37)) / (4.0f * n_dot_v);
                    float param_38 = n_dot_h;
                    float param_39 = a2;
                    float param_40 = n_dot_v;
                    float param_41 = a2;
                    float pdf2 = (ggx(param_38, param_39) * smith(param_40, param_41)) / (4.0f * n_dot_v);
                    float pdf = specular_share * lerp(pdf1, pdf2, lobe_mix);
                    if (!(pdf > 0.0)hlsl",
    R"hlsl(f))
                    {
                        break;
                    }
                    float3 param_42 = n;
                    float3 param_43 = bounced;
                    float3 param_44 = met.v;
                    float3 param_45 = 1.0f.xxx;
                    float param_46 = 1.0f;
                    float3 param_47 = met.f0;
                    float param_48 = roughness;
                    float param_49 = met.metallic;
                    float param_50 = 1.0f;
                    float3 param_51 = met.base;
                    bool param_52 = true;
                    float param_53 = r2;
                    float param_54 = lobe_mix;
                    float param_55 = met.cavity_factor;
                    bool param_56 = true;
                    float3 spec = light_compute_ex(param_42, param_43, param_44, param_45, param_46, param_47, param_48, param_49, param_50, param_51, param_52, param_53, param_54, param_55, param_56);
                    throughput *= (spec / pdf.xxx);
                    float3 param_57 = met._point;
                    float3 param_58 = met.face;
                    float3 param_59 = bounced;
                    origin = offset(param_57, param_58, param_59);
                }
                else
                {
                    if (!bssrdf_exit.hit)
                    {
                        break;
                    }
                    float3 param_60 = bssrdf_exit.normal;
                    basis(param_60, param_61, param_62);
                    float3 bt = param_61;
                    float3 bb = param_62;
                    float br = sqrt(u1);
                    float bturn = 6.283185482025146484375f * u2;
                    bounced = normalize(((bt * (br * cos(bturn))) + (bb * (br * sin(bturn)))) + (bssrdf_exit.normal * sqrt(max(0.0f, 1.0f - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0f)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0f - met.metallic)) / (1.0f - specular_share).xxx);
                    float3 param_63 = bssrdf_exit._point;
                    float3 param_64 = bssrdf_exit.face;
                    float3 param_65 = bounced;
                    origin = offset(param_63, param_64, param_65);
                }
            }
            else
            {
                if (pick < specular_share)
                {
                    uint param_66 = seed;
                    uint param_67 = counter;
                    float _4518 = next_random(param_66, param_67);
                    counter = param_67;
                    float alpha_pick_1 = (_4518 < lobe_mix) ? a2 : alpha;
                    float3 param_68 = n;
                    float3 param_69 = met.v;
                    float param_70 = alpha_pick_1;
                    float param_71 = u1;
                    float param_72 = u2;
                    float3 h_1 = sample_visible_normal(param_68, param_69, param_70, param_71, param_72);
                    bounced = (h_1 * (2.0f * dot(met.v, h_1))) - met.v;
                }
                else
                {
                    float3 param_73 = n;
                    basis(param_73, param_74, param_75);
                    float3 t = param_74;
                    float3 b = param_75;
                    float r = sqrt(u1);
                    float turn = 6.283185482025146484375f * u2;
                    bounced = normalize(((t * (r * cos(turn))) + (b * (r * sin(turn)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
                }
                float n_dot_l_1 = dot(n, bounced);
                bool _4590 = n_dot_l_1 <= 0.0f;
                bool _4599;
                if (!_4590)
                {
                    _4599 = dot(met.face, bounced) <= 0.0f;
                }
                else
                {
                    _4599 = _4590;
                }
                if (_4599)
                {
                    break;
                }
                float3 h_eval_1 = normalize(met.v + bounced);
                float n_dot_h_1 = clamp(dot(n, h_eval_1), 0.0f, 1.0f);
                float param_76 = n_dot_h_1;
                float param_77 = alpha;
                float param_78 = n_dot_v;
                float param_79 = alpha;
                float pdf1_1 = (ggx(param_76, param_77) * smith(param_78, param_79)) / (4.0f * n_dot_v);
                float param_80 = n_dot_h_1;
                float param_81 = a2;
                float param_82 = n_dot_v;
                float param_83 = a2;
                float pdf2_1 = (ggx(param_80, param_81) * smith(param_82, param_83)) / (4.0f * n_dot_v);
                float specular_pdf = lerp(pdf1_1, pdf2_1, lobe_mix);
                float pdf_1 = (specular_share * specular_pdf) + (((1.0f - specular_share) * n_dot_l_1) / 3.1415927410125732421875f);
                if (!(pdf_1 > 0.0f))
                {
                    break;
                }
                float3 param_84 = n;
                float3 param_85 = bounced;
                float3 param_86 = met.v;
                float3 param_87 = 1.0f.xxx;
                float param_88 = 1.0f;
                float3 param_89 = met.f0;
                float param_90 = roughness;
                float param_91 = met.metallic;
                float param_92 = 1.0f;
                float3 param_93 = met.base;
                bool param_94 = true;
                float param_95 = r2;
                float param_96 = lobe_mix;
                float param_97 = met.cavity_factor;
                bool param_98 = false;
                float3 reflected = light_compute_ex(param_84, param_85, param_86, param_87, param_88, param_89, param_90, param_91, param_92, param_93, param_94, param_95, param_96, param_97, param_98);
                throughput *= (reflected / pdf_1.xxx);
                float3 param_99 = met._point;
                float3 param_100 = met.face;
                float3 param_101 = bounced;
                origin = offset(param_99, param_100, param_101);
            }
        }
        else
        {
            if (pick < specular_share)
            {
                float3 param_102 = n;
                float3 param_103 = met.v;
                float param_104 = alpha;
                float param_105 = u1;
                float param_106 = u2;
                float3 h_2 = sample_visible_normal(param_102, param_103, param_104, param_105, param_106);
                bounced = (h_2 * (2.0f * dot(met.v, h_2))) - met.v;
            }
            else
            {
                float3 param_107 = n;
                basis(param_107, param_108, param_109);
                float3 t_1 = param_108;
                float3 b_1 = param_109;
                float r_1 = sqrt(u1);
                float turn_1 = 6.283185482025146484375f * u2;
                bounced = normalize(((t_1 * (r_1 * cos(turn_1))) + (b_1 * (r_1 * sin(turn_1)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
            }
            float n_dot_l_2 = dot(n, bounced);
            bool _4783 = n_dot_l_2 <= 0.0f;
            bool _4792;
            if (!_4783)
            {
                _4792 = dot(met.face, bounced) <= 0.0f;
            }
            else
            {
                _4792 = _4783;
            }
            if (_4792)
            {
                break;
            }
            float3 h_3 = normalize(met.v + bounced);
            float param_110 = clamp(dot(n, h_3), 0.0f, 1.0f);
            float param_111 = alpha;
            float param_112 = n_dot_v;
            float param_113 = alpha;
            float specular_pdf_1 = (ggx(param_110, param_111) * smith(param_112, param_113)) / (4.0f * n_dot_v);
            float pdf_2 = (specular_share * specular_pdf_1) + (((1.0f - specular_share) * n_dot_l_2) / 3.1415927410125732421875f);
            if (!(pdf_2 > 0.0f))
            {
                break;
            }
         )hlsl",
    R"hlsl(   float3 param_114 = n;
            float3 param_115 = bounced;
            float3 param_116 = met.v;
            float3 param_117 = 1.0f.xxx;
            float param_118 = 1.0f;
            float3 param_119 = met.f0;
            float param_120 = roughness;
            float param_121 = met.metallic;
            float param_122 = 1.0f;
            float3 param_123 = met.base;
            float3 reflected_1 = light_compute(param_114, param_115, param_116, param_117, param_118, param_119, param_120, param_121, param_122, param_123);
            throughput *= (reflected_1 / pdf_2.xxx);
            float3 param_124 = met._point;
            float3 param_125 = met.face;
            float3 param_126 = bounced;
            origin = offset(param_124, param_125, param_126);
        }
        if ((bounce + 1u) >= 3u)
        {
            float keep = min(max(throughput.x, max(throughput.y, throughput.z)), 0.949999988079071044921875f);
            uint param_127 = seed;
            uint param_128 = counter;
            float _4894 = next_random(param_127, param_128);
            counter = param_128;
            if (!(_4894 < keep))
            {
                break;
            }
            throughput /= keep.xxx;
        }
        float3 param_129 = throughput;
        if (!finite(param_129))
        {
            break;
        }
        direction = bounced;
        limit = 3.4028234663852885981170418348452e+38f;
        bounce++;
        continue;
    }
    return float4(light, 0.0f);
}

void trace_paths(uint2 pixel)
{
    uint at = (pixel.y * _1077_size.x) + pixel.x;
    float4 sum = _4936.Load<float4>(at * 16 + 0);
    for (uint s = _1077_paths.x; s < (_1077_paths.x + _1077_paths.y); s++)
    {
        uint param = pixel.x;
        uint _4960 = mix_bits(param);
        uint param_1 = _4960 ^ pixel.y;
        uint _4965 = mix_bits(param_1);
        uint param_2 = _4965 ^ s;
        uint _4969 = mix_bits(param_2);
        uint seed = _4969;
        uint counter = 0u;
        uint param_3 = seed;
        uint param_4 = counter;
        float _4976 = next_random(param_3, param_4);
        counter = param_4;
        float jx = _4976;
        uint param_5 = seed;
        uint param_6 = counter;
        float _4983 = next_random(param_5, param_6);
        counter = param_6;
        float jy = _4983;
        float param_7 = float(pixel.x) + jx;
        float param_8 = float(pixel.y) + jy;
        uint param_9 = seed;
        uint param_10 = counter;
        float4 _5002 = trace_path(param_7, param_8, param_9, param_10);
        counter = param_10;
        float4 light = _5002;
        for (uint c = 0u; c < 3u; c++)
        {
            bool _5016 = !isnan(light[c]);
            bool _5024;
            if (_5016)
            {
                _5024 = !isinf(light[c]);
            }
            else
            {
                _5024 = _5016;
            }
            if (_5024)
            {
                sum[c] += light[c];
            }
        }
        sum.w += light.w;
    }
    _4936.Store<float4>(at * 16 + 0, sum);
}

void comp_main()
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _5057 = pixel.x >= _1077_size.x;
    bool _5066;
    if (!_5057)
    {
        _5066 = pixel.y >= _1077_size.y;
    }
    else
    {
        _5066 = _5057;
    }
    if (_5066)
    {
        return;
    }
    if (_5071)
    {
        uint2 param = pixel;
        float4 _5080 = reflections(param);
        reflection_image[int2(pixel)] = _5080;
    }
    else
    {
        if (_5082)
        {
            uint2 param_1 = pixel;
            float3 _5090 = traced_light(param_1);
            gi_traced[int2(pixel)] = float4(_5090, 1.0f);
        }
        else
        {
            if (_5096)
            {
                uint2 param_2 = pixel;
                gi_image[int2(pixel)] = float4(smoothed_light(param_2), 1.0f);
            }
            else
            {
                if (_5111)
                {
                    uint2 param_3 = pixel;
                    trace_paths(param_3);
                }
                else
                {
                    uint at = (pixel.y * _1077_size.x) + pixel.x;
                    float4 sum = _4936.Load<float4>(at * 16 + 0);
                    float3 seen = background.Load(int3(int2(pixel), 0)).xyz;
                    float share = 1.0f / float(_1077_paths.x + _1077_paths.y);
                    reflection_image[int2(pixel)] = float4((sum.xyz + (seen * sum.w)) * share, 1.0f);
                }
            }
        }
    }
}

[RootSignature("DescriptorTable(CBV(b0, numDescriptors = 1, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE), SRV(t0, numDescriptors = 71, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE), UAV(u0, numDescriptors = 4, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE), SRV(t71, numDescriptors = unbounded, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE)), DescriptorTable(Sampler(s0, numDescriptors = 68, flags = DESCRIPTORS_VOLATILE))")]
[numthreads(8, 8, 1)]
void main(SPIRV_Cross_Input stage_input)
{
    gl_GlobalInvocationID = stage_input.gl_GlobalInvocationID;
    comp_main();
}
)hlsl"};

inline constexpr int kRayLightHlslSlots[][2] = {{1, -1}, {2, 0}, {3, 1}, {72, -1}, {0, -1}, {4, -1}, {5, -1}, {6, 2}, {7, 3}, {73, -1}, {74, -1}, {75, -1}, {71, 67}, {76, -1}};

inline constexpr std::uint32_t kRayLightHlslSamplers = 68;

inline constexpr std::uint64_t kRayLightHlslFrom = 0x6170c1ff4ac870eeULL;

}
