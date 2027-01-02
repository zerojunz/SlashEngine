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
    bool front;
    bool skin_look;
    bool enamel_look;
    bool eye_dielectric;
    float eye_ior;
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
    float metallic;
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
static const bool _5784 = (kPass == 0u);
static const bool _5795 = (kPass == 1u);
static const bool _5809 = (kPass == 2u);
static const bool _5824 = (kPass == 3u);
static const uint3 gl_WorkGroupSize = uint3(8u, 8u, 1u);

static const float _4131[3] = { 0.5f, 0.25f, 0.25f };

ByteAddressBuffer meshes[] : register(t71, space0);
ByteAddressBuffer _912 : register(t3, space0);
cbuffer Frame : register(b0, space0)
{
    row_major float4x4 _1179_to_world : packoffset(c0);
    float4 _1179_view_rows[3] : packoffset(c4);
    uint4 _1179_size : packoffset(c7);
    float4 _1179_ambient : packoffset(c8);
    float4 _1179_sky_rows[3] : packoffset(c9);
    uint4 _1179_gi : packoffset(c12);
    uint4 _1179_paths : packoffset(c13);
};

ByteAddressBuffer _1574 : register(t4, space0);
RWByteAddressBuffer _5649 : register(u3, space0);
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
    float2 ndc = float2((((float(pixel.x) + 0.5f) / float(_1179_size.x)) * 2.0f) - 1.0f, 1.0f - (((float(pixel.y) + 0.5f) / float(_1179_size.y)) * 2.0f));
    float4 clip = mul(float4(ndc, depth, 1.0f), _1179_to_world);
    float3 world = clip.xyz / clip.w.xxx;
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1179_to_world);
    near = near_clip.xyz / near_clip.w.xxx;
    float3 seen = float3(dot(_1179_view_rows[0].xyz, world) + _1179_view_rows[0].w, dot(_1179_view_rows[1].xyz, world) + _1179_view_rows[1].w, dot(_1179_view_rows[2].xyz, world) + _1179_view_rows[2].w);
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
    normal = ((_1179_view_rows[0].xyz * (facing.x / normal_size)) + (_1179_view_rows[1].xyz * (facing.y / normal_size))) + (_1179_view_rows[2].xyz * (facing.z / normal_size));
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
    float3 _408;
    if (lensq > 0.0f)
    {
        _408 = float3(-vh.y, vh.x, 0.0f) / sqrt(lensq).xxx;
    }
    else
    {
        _408 = float3(1.0f, 0.0f, 0.0f);
    }
    float3 t1 = _408;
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
    uint _552 = address.x;
    return meshes[NonUniformResourceIndex(_552)].Load<uint>(at * 4 + 0);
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
    pixel.bi)hlsl",
    R"hlsl(normal = 0.0f.xxx;
    pixel.uv = 0.0f.xx;
    pixel.color = 0.0f.xxxx;
    float3 places[3];
    for (uint i = 0u; i < 3u; i++)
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
    uint _866 = index;
    return textures[NonUniformResourceIndex(_866)].SampleLevel(_textures_sampler[NonUniformResourceIndex(_866)], uv, 0.0f);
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
    int _901 = query_2.CandidateInstanceID();
    uint index = uint(_901);
    int _904 = query_2.CandidatePrimitiveIndex();
    uint primitive = uint(_904);
    Draw _916;
    _916.albedo = _912.Load<float4>(index * 256 + 0);
    _916.emission = _912.Load<float4>(index * 256 + 16);
    _916.surface = _912.Load<float4>(index * 256 + 32);
    _916.metallic_channel = _912.Load<float4>(index * 256 + 48);
    _916.roughness_channel = _912.Load<float4>(index * 256 + 64);
    _916.options = _912.Load<uint4>(index * 256 + 80);
    [unroll]
    for (int _7ident = 0; _7ident < 3; _7ident++)
    {
        _916.normal_rows[_7ident] = _912.Load<float4>(_7ident * 16 + index * 256 + 96);
    }
    _916.uv1 = _912.Load<float4>(index * 256 + 144);
    _916.buffers = _912.Load<uint4>(index * 256 + 160);
    _916.textures = _912.Load<uint4>(index * 256 + 176);
    _916.more = _912.Load<uint4>(index * 256 + 192);
    _916.look = _912.Load<float4>(index * 256 + 208);
    _916.look_detail = _912.Load<float4>(index * 256 + 224);
    _916.skin_textures = _912.Load<uint4>(index * 256 + 240);
    Draw _917;
    _917.albedo = _916.albedo;
    _917.emission = _916.emission;
    _917.surface = _916.surface;
    _917.metallic_channel = _916.metallic_channel;
    _917.roughness_channel = _916.roughness_channel;
    _917.options = _916.options;
    _917.normal_rows[0] = _916.normal_rows[0];
    _917.normal_rows[1] = _916.normal_rows[1];
    _917.normal_rows[2] = _916.normal_rows[2];
    _917.uv1 = _916.uv1;
    _917.buffers = _916.buffers;
    _917.textures = _916.textures;
    _917.more = _916.more;
    _917.look = _916.look;
    _917.look_detail = _916.look_detail;
    _917.skin_textures = _916.skin_textures;
    Draw draw = _917;
    uint cull = draw.more.y;
    uint flags = draw.options.x;
    bool tested = (flags & 68u) != 0u;
    if ((cull == 2u) && (!tested))
    {
        return true;
    }
    float2 _940 = query_2.CandidateTriangleBarycentrics();
    float4x3 _941 = query_2.CandidateObjectToWorld4x3();
    Draw param = draw;
    uint param_1 = primitive;
    float2 param_2 = _940;
    float4x3 param_3 = _941;
    Pixel pixel = pixel_at(param, param_1, param_2, param_3);
    bool front = dot(direction, pixel.face) > 0.0f;
    bool _959 = (cull == 0u) && (!front);
    bool _967;
    if (!_959)
    {
        _967 = (cull == 1u) && front;
    }
    else
    {
        _967 = _959;
    }
    if (_967)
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
    bool _996 = alpha >= 1.0f;
    bool _1015;
    if (!_996)
    {
        uint param_6 = primitive;
        uint _1004 = mix_bits(param_6);
        uint param_7 = index ^ _1004;
        uint _1007 = mix_bits(param_7);
        uint param_8 = seed ^ _1007;
        uint _1010 = mix_bits(param_8);
        uint param_9 = _1010;
        _1015 = unit_of(param_9) < alpha;
    }
    else
    {
        _1015 = _996;
    }
    return _1015;
}

bool is_eye_shell_draw(Draw draw)
{
    bool _1022 = draw.look.x > 1.5f;
    bool _1029;
    if (_1022)
    {
        _1029 = draw.look.x < 2.5f;
    }
    else
    {
        _1029 = _1022;
    }
    bool _1036;
    if (_1029)
    {
        _1036 = draw.look_detail.w < 0.5f;
    }
    else
    {
        _1036 = _1029;
    }
    return _1036;
}

float3 srgb_to_linear(float3 color)
{
    return color * ((color * ((color * 0.305306017398834228515625f) + 0.6821711063385009765625f.xxx)) + 0.01252287812530994415283203125f.xxx);
}

bool is_eye_cornea_uv(Draw draw, float2 uv)
{
    Draw param = draw;
    if (!is_eye_shell_draw(param))
    {
        return false;
    }
    float r_eye = max(draw.look_detail.z, 0.00200000009499490261077880859375f);
    float r_iris = max(draw.look.z, 0.0005000000237487256526947021484375f);
    float limbus = max(draw.look_detail.y, 4.9999998736893758177757263183594e-05f);
    float2 xy = (uv - 0.5f.xx) * (4.0f * r_eye);
    float rho = length(xy);
    return rho <= (r_iris + (0.5f * limbus));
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
    bool _2025;
    if (skin_look)
    {
        _2025 = (flags & 262144u) != 0u;
    }
    else
    {
        _2025 = skin_look;
    }
    bool _2031;
    if (_2025)
    {
        _2031 = draw.look_detail.x > 0.0f;
    }
    else
    {
        _2031 = _2025;
    }
    if (_2031)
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
            float3 _2070 = mapped;
            float2 _2074 = (_2070.xy * 2.0f) - 1.0f.xx;
            mapped.x = _2074.x;
            mapped.y = _2074.y;
            mapped.z = sqrt(max(0.0f, 1.0f - dot(mapped.xy, mapped.xy)));
            base_ts = normalize(lerp(base_ts, mapped, draw.surface.w.xxx));
        }
        uint param_2 = draw.skin_textures.z;
        float2 param_3 = pixel.uv * draw.look_detail.y;
        float3 dn = texel(param_2, param_3).xyz;
        float3 _2108 = dn;
        float2 _2112 = (_2108.xy * 2.0f) - 1.0f.xx;
        dn.x = _2112.)hlsl",
    R"hlsl(x;
        dn.y = _2112.y;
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
        float3 _2203 = mapped_1;
        float2 _2207 = (_2203.xy * 2.0f) - 1.0f.xx;
        mapped_1.x = _2207.x;
        mapped_1.y = _2207.y;
        mapped_1.z = sqrt(max(0.0f, 1.0f - dot(mapped_1.xy, mapped_1.xy)));
        float3 bent = ((pixel.tangent * mapped_1.x) + (pixel.binormal * mapped_1.y)) + (normal * mapped_1.z);
        return normalize(lerp(normal, bent, draw.surface.w.xxx));
    }
    return normalize(normal);
}

float power(float x, float y)
{
    float _533;
    if (x > 0.0f)
    {
        _533 = exp(y * log(x));
    }
    else
    {
        _533 = 0.0f;
    }
    return _533;
}

float3 offset(float3 _point, float3 face, float3 direction)
{
    float size = max(1.0f, max(abs(_point.x), max(abs(_point.y), abs(_point.z))));
    float amount = 9.9999997473787516355514526367188e-05f * size;
    float _1162;
    if (dot(face, direction) >= 0.0f)
    {
        _1162 = amount;
    }
    else
    {
        _1162 = -amount;
    }
    return _point + (face * _1162);
}

bool blocked(float3 origin, float3 direction, float _distance, uint caster_mask)
{
    RayQuery<RAY_FLAG_NONE> query;
    RayDesc _8ident = {origin, 0.0f, direction, _distance};
    query.TraceRayInline(scene, 0u, 2u, _8ident);
    for (;;)
    {
        bool _1093 = query.Proceed();
        if (_1093)
        {
            int _1095 = query.CandidateInstanceID();
            uint index = uint(_1095);
            Draw _1100;
            _1100.albedo = _912.Load<float4>(index * 256 + 0);
            _1100.emission = _912.Load<float4>(index * 256 + 16);
            _1100.surface = _912.Load<float4>(index * 256 + 32);
            _1100.metallic_channel = _912.Load<float4>(index * 256 + 48);
            _1100.roughness_channel = _912.Load<float4>(index * 256 + 64);
            _1100.options = _912.Load<uint4>(index * 256 + 80);
            [unroll]
            for (int _9ident = 0; _9ident < 3; _9ident++)
            {
                _1100.normal_rows[_9ident] = _912.Load<float4>(_9ident * 16 + index * 256 + 96);
            }
            _1100.uv1 = _912.Load<float4>(index * 256 + 144);
            _1100.buffers = _912.Load<uint4>(index * 256 + 160);
            _1100.textures = _912.Load<uint4>(index * 256 + 176);
            _1100.more = _912.Load<uint4>(index * 256 + 192);
            _1100.look = _912.Load<float4>(index * 256 + 208);
            _1100.look_detail = _912.Load<float4>(index * 256 + 224);
            _1100.skin_textures = _912.Load<uint4>(index * 256 + 240);
            Draw _1101;
            _1101.albedo = _1100.albedo;
            _1101.emission = _1100.emission;
            _1101.surface = _1100.surface;
            _1101.metallic_channel = _1100.metallic_channel;
            _1101.roughness_channel = _1100.roughness_channel;
            _1101.options = _1100.options;
            _1101.normal_rows[0] = _1100.normal_rows[0];
            _1101.normal_rows[1] = _1100.normal_rows[1];
            _1101.normal_rows[2] = _1100.normal_rows[2];
            _1101.uv1 = _1100.uv1;
            _1101.buffers = _1100.buffers;
            _1101.textures = _1100.textures;
            _1101.more = _1100.more;
            _1101.look = _1100.look;
            _1101.look_detail = _1100.look_detail;
            _1101.skin_textures = _1100.skin_textures;
            Draw draw = _1101;
            if ((draw.options.z & caster_mask) == 0u)
            {
                continue;
            }
            Draw param = draw;
            if (is_eye_shell_draw(param))
            {
                int _1116 = query.CandidatePrimitiveIndex();
                float2 _1118 = query.CandidateTriangleBarycentrics();
                float4x3 _1119 = query.CandidateObjectToWorld4x3();
                Draw param_1 = draw;
                uint param_2 = uint(_1116);
                float2 param_3 = _1118;
                float4x3 param_4 = _1119;
                Pixel pixel = pixel_at(param_1, param_2, param_3, param_4);
                Draw param_5 = draw;
                float2 param_6 = pixel.uv;
                if (is_eye_cornea_uv(param_5, param_6))
                {
                    continue;
                }
            }
            query.CommitNonOpaqueTriangleHit();
            query.Abort();
            continue;
        }
        else
        {
            break;
        }
    }
    uint _1135 = query.CommittedStatus();
    return _1135 != 0u;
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
            float f90_1 = clamp(50.0)hlsl",
    R"hlsl(f * f0.y, 0.0f, 1.0f);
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
    for (uint k = 0u; k < _1179_size.w; k++)
    {
        Light _1578;
        _1578.position = _1574.Load<float4>(k * 96 + 0);
        _1578.direction = _1574.Load<float4>(k * 96 + 16);
        _1578.color = _1574.Load<float4>(k * 96 + 32);
        _1578.params = _1574.Load<float4>(k * 96 + 48);
        _1578.masks = _1574.Load<uint4>(k * 96 + 64);
        _1578.shadow = _1574.Load<float4>(k * 96 + 80);
        Light _1579;
        _1579.position = _1578.position;
        _1579.direction = _1578.direction;
        _1579.color = _1578.color;
        _1579.params = _1578.params;
        _1579.masks = _1578.masks;
        _1579.shadow = _1578.shadow;
        Light light = _1579;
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
        bool _1699 = light.masks.z != 0u;
        bool _1705;
        if (_1699)
        {
            _1705 = light.shadow.x > 0.0f;
        }
        else
        {
            _1705 = _1699;
        }
        if (_1705)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1725 = blocked(param_7, param_8, param_9, param_10);
            if (_1725)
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
    met.front = true;
    met.skin_look = false;
    met.enamel_look = false;
    met.eye_dielectric = false;
    met.eye_ior = 1.37600004673004150390625f;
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
    RayDesc _10ident = {origin, 0.0f, direction, limit};
    query_1.TraceRayInline(scene, 0u, 1u, _10ident);
    for (;;)
    {
        bool _2293 = query_1.Proceed();
        if (_2293)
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
    uint _2301 = query_1.CommittedStatus();
    if (_2301 == 0u)
    {
        return met;
    }
    met.hit = true;
    int _2309 = query_1.CommittedInstanceID();
    uint index = uint(_2309);
    met.draw_index = index;
    Draw _2316;
    _2316.albedo = _912.Load<float4>(index * 256 + 0);
    _2316.emission = _912.Load<float4>(index * 256 + 16);
    _2316.surface = _912.Load<float4>(index * 256 + 32);
    _2316.metallic_channel = _912.Load<float4>(index * 256 + 48);
    _2316.roughness_channel = _912.Load<float4>(index * 256 + 64);
    _2316.options = _912.Load<uint4>(index * 256 + 80);
    [unroll]
    for (int _11ident = 0; _11ident < 3; _11ident++)
    {
        _2316.normal_rows[_11ident] = _912.Load<float4>(_11ident * 16 + index * 256 + 96);
    }
    _2316.uv1 = _912.Load<float4>(index * 256 + 144);
    _2316.buffers = _912.Load<uint4>(index * 256 + 160);
    _2316.textures = _912.Load<uint4>(index * 256 + 176);
    _2316.more = _912.Load<uint4>(index * 256 + 192);
    _2316.look = _912.Load<float4>(index * 256 + 208);
    _2316.look_detail = _912.Load<float4>(index * 256 + 224);
    _2316.skin_textures = _912.Load<uint4>(index * 256 + 240);
    Draw _2317;
    _2317.albedo = _2316.albedo;
    _2317.emission = _2316.emission;
    _2317.surface = _2316.surface;
    _2317.metallic_channel = _2316.metallic_channel;
    _2317.roughness_channel = _2316.roughness_channel;
    _2317.options = _2316.options;
    _2317.normal_rows[0] = _2316.normal_rows[0];
    _2317.normal_rows[1] = _2316.normal_rows[1];
    _2317.normal_rows[2] = _2316.normal_rows[2];
    _2317.uv1 = _2316.uv1;
    _2317.buffers = _2316.buffers;
    _2317.textures = _2316.textures;
    _2317.more = _2316.more;
    _2317.look = _2316.look;
    _2317.look_detail = _2316.look_detail;
    _2317.skin_textures = _2316.skin_textures;
    Draw draw = _2317;
    int _2319 = query_1.CommittedPrimitiveIndex();
    float2 _2321 = query_1.CommittedTriangleBarycentrics();
    float4x3 _2322 = query_1.CommittedObjectToWorld4x3();
    Draw param_2 = draw;
    uint param_3 = uint(_2319);
    float2 param_4 = _2321;
    float4x3 param_5 = _2322;
    Pixel pixel = p)hlsl",
    R"hlsl(ixel_at(param_2, param_3, param_4, param_5);
    uint flags = draw.options.x;
    bool front = dot(direction, pixel.face) > 0.0f;
    Draw param_6 = draw;
    bool is_eye_shell = is_eye_shell_draw(param_6);
    float2 _2344;
    if (is_eye_shell)
    {
        _2344 = float2(clamp(pixel.uv.x, 0.0f, 1.0f) * 0.5f, clamp(pixel.uv.y, 0.0f, 1.0f));
    }
    else
    {
        _2344 = pixel.uv;
    }
    float2 albedo_uv = _2344;
    if ((flags & 2048u) != 0u)
    {
        float3 param_7 = draw.albedo.xyz;
        uint param_8 = draw.textures.x;
        float2 param_9 = albedo_uv;
        float3 albedo_rgb = srgb_to_linear(param_7) * texel(param_8, param_9).xyz;
        if ((flags & 2u) != 0u)
        {
            float3 param_10 = pixel.color.xyz;
            albedo_rgb *= srgb_to_linear(param_10);
        }
        met.base = albedo_rgb;
    }
    else
    {
        uint param_11 = draw.textures.x;
        float2 param_12 = albedo_uv;
        float4 color = draw.albedo * texel(param_11, param_12);
        if ((flags & 2u) != 0u)
        {
            color *= pixel.color;
        }
        float3 param_13 = color.xyz;
        met.base = srgb_to_linear(param_13);
    }
    if ((flags & 1u) != 0u)
    {
        met.unshaded = true;
        return met;
    }
    uint param_14 = draw.textures.y;
    float2 param_15 = pixel.uv;
    met.metallic = draw.surface.x * dot(texel(param_14, param_15), draw.metallic_channel);
    uint param_16 = draw.textures.z;
    float2 param_17 = pixel.uv;
    met.roughness = draw.surface.y * dot(texel(param_16, param_17), draw.roughness_channel);
    bool _2457 = draw.look.x > 0.5f;
    bool _2463;
    if (_2457)
    {
        _2463 = draw.look.x < 1.5f;
    }
    else
    {
        _2463 = _2457;
    }
    bool is_skin = _2463;
    bool _2467 = draw.look.x > 1.5f;
    bool _2473;
    if (_2467)
    {
        _2473 = draw.look.x < 2.5f;
    }
    else
    {
        _2473 = _2467;
    }
    bool is_eye = _2473;
    bool _2477 = draw.look.x > 2.5f;
    bool _2484;
    if (_2477)
    {
        _2484 = draw.look.x < 3.5f;
    }
    else
    {
        _2484 = _2477;
    }
    bool is_enamel = _2484;
    bool _2492;
    if (is_eye)
    {
        _2492 = draw.look_detail.w > 0.5f;
    }
    else
    {
        _2492 = is_eye;
    }
    bool is_iris_surface = _2492;
    met.skin_look = is_skin;
    met.enamel_look = is_enamel;
    met.skin_roughness_2 = draw.look.y;
    met.skin_lobe_mix = draw.look.z;
    if (is_skin)
    {
        float _2511;
        if ((flags & 131072u) != 0u)
        {
            uint param_18 = draw.skin_textures.y;
            float2 param_19 = pixel.uv;
            _2511 = texel(param_18, param_19).x;
        }
        else
        {
            _2511 = 1.0f;
        }
        float cavity = _2511;
        met.cavity_factor = 1.0f - (draw.look.w * (1.0f - cavity));
        float _2536;
        if ((flags & 65536u) != 0u)
        {
            uint param_20 = draw.skin_textures.x;
            float2 param_21 = pixel.uv;
            _2536 = texel(param_20, param_21).x;
        }
        else
        {
            _2536 = 1.0f;
        }
        float scatter_scale = _2536;
        bool _2551 = draw.skin_textures.w != 0u;
        bool _2557;
        if (_2551)
        {
            _2557 = draw.look_detail.w > 0.0f;
        }
        else
        {
            _2557 = _2551;
        }
        if (_2557)
        {
            met.scatter_distance_m = draw.look_detail.w * scatter_scale;
        }
    }
    else
    {
        if (is_eye)
        {
            if (is_iris_surface)
            {
                float pupil_r = clamp(draw.look_detail.x, 0.0500000007450580596923828125f, 0.949999988079071044921875f);
                float ix = (pixel.uv.x - 0.75f) / 0.23999999463558197021484375f;
                float iy = (pixel.uv.y - 0.5f) / 0.4799999892711639404296875f;
                float iris_r = sqrt((ix * ix) + (iy * iy));
                float pupil_mask = 1.0f - smoothstep(pupil_r - 0.0199999995529651641845703125f, pupil_r + 0.0199999995529651641845703125f, iris_r);
                met.base = lerp(met.base, 0.0199999995529651641845703125f.xxx, pupil_mask.xxx);
                met.roughness = 0.949999988079071044921875f;
                met.skin_look = false;
            }
            else
            {
                Draw param_22 = draw;
                float2 param_23 = pixel.uv;
                if (is_eye_cornea_uv(param_22, param_23))
                {
                    met.eye_dielectric = true;
                    met.eye_ior = max(draw.look.y, 1.00010001659393310546875f);
                    met.roughness = 0.0199999995529651641845703125f;
                }
                else
                {
                    met.roughness = 0.180000007152557373046875f;
                    met.skin_look = true;
                    met.skin_roughness_2 = 0.4199999868869781494140625f;
                    met.skin_lobe_mix = 0.85000002384185791015625f;
                }
            }
        }
        else
        {
            if (is_enamel)
            {
                met.roughness = 0.2199999988079071044921875f;
                bool _2649 = draw.skin_textures.w != 0u;
                bool _2655;
                if (_2649)
                {
                    _2655 = draw.look_detail.w > 0.0f;
                }
                else
                {
                    _2655 = _2649;
                }
                if (_2655)
                {
                    met.scatter_distance_m = draw.look_detail.w;
                }
            }
        }
    }
    float view_distance = length(pixel.world - origin);
    Draw param_24 = draw;
    Pixel param_25 = pixel;
    bool param_26 = front;
    bool param_27 = is_skin;
    float param_28 = view_distance;
    float3 normal = shade_normal(param_24, param_25, param_26, param_27, param_28);
    float3 emitted;
    if ((flags & 4096u) != 0u)
    {
        float3 param_29 = draw.emission.xyz;
        emitted = srgb_to_linear(param_29);
        if ((flags & 8u) != 0u)
        {
            uint param_30 = draw.textures.w;
            float2 param_31 = pixel.uv;
            emitted += texel(param_30, param_31).xyz;
        }
        met.emitted = emitted * draw.emission.w;
    }
    else
    {
        emitted = draw.emission.xyz;
        if ((flags & 8u) != 0u)
        {
            uint param_32 = draw.textures.w;
            float2 param_33 = pixel.uv;
            emitted += texel(param_32, param_33).xyz;
        }
        float3 param_34 = emitted;
        met.emitted = srgb_to_linear(param_34) * draw.emission.w;
    }
    met.front = front;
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
    met.normal = normal;
    met._point = pixel.world;
    float specular = draw.surface.z;
    float dielectric = (0.1599999964237213134765625f * specular) * specular;
    if (met.eye_dielectric)
    {
        float r0 = (met.eye_ior - 1.0f) / (met.eye_ior + 1.0f);
        dielectric = r0 * r0;
    }
    else
    {
        if (met.skin_look)
        {
            dielectric = 0.0280000008642673492431640625f;
        }
        else
        {
            if (met.enamel_look)
            {
                dielectric = 0.04500000178813934326171875f;
            }
        }
    }
    met.f0 = dielectric.xxx + ((met.base - dielectric.xxx) * met.metallic);
    bool _2829;
    if (separate_sss)
    {
        _2829 = met.skin_look || met.enamel_look;
    }
    else
    {
        _2829 = separate_sss;
    }
    bool _2835;
    if (_2829)
    {
        _2835 = met.scatter_distance_m > 0.0f;
    }
    else
    {
        _2835 = _2829;
    }
    bool _2841;
    if (_2835)
    {
        _2841 = met.metallic < 1.0f;
    }
    else
    {
        _2841 = _2835;
    }
    bool sss_active = _2841;
    uint param_35 = draw.option)hlsl",
    R"hlsl(s.z;
    float3 param_36 = met._point;
    float3 param_37 = met.face;
    float3 param_38 = normal;
    float3 param_39 = met.v;
    float3 param_40 = met.f0;
    float param_41 = met.roughness;
    float param_42 = met.metallic;
    float3 param_43 = met.base;
    bool param_44 = met.skin_look;
    float param_45 = met.skin_roughness_2;
    float param_46 = met.skin_lobe_mix;
    float param_47 = met.cavity_factor;
    bool param_48 = sss_active || met.eye_dielectric;
    uint param_49 = counter;
    float3 _2887 = direct_light(param_35, param_36, param_37, param_38, param_39, param_40, param_41, param_42, param_43, param_44, param_45, param_46, param_47, param_48, param_49);
    counter = param_49;
    met.direct = _2887;
    return met;
}

float3 environment(float3 direction)
{
    if (_1179_ambient.w == 0.0f)
    {
        return _1179_ambient.xyz;
    }
    float3 turned = float3(dot(_1179_sky_rows[0].xyz, direction), dot(_1179_sky_rows[1].xyz, direction), dot(_1179_sky_rows[2].xyz, direction));
    float3 param = environment_map.SampleLevel(_environment_map_sampler, turned, 0.0f).xyz;
    float3 sky = srgb_to_linear(param) * _1179_sky_rows[0].w;
    return lerp(_1179_ambient.xyz, sky, _1179_sky_rows[1].w.xxx);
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
    Met _2905 = meet(param, param_1, param_2, param_3, param_4, param_5);
    counter = param_5;
    Met met = _2905;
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
    bool _3141 = !(roughness < 0.699999988079071044921875f);
    float3 origin;
    float3 normal;
    float3 near;
    bool _3158;
    if (!_3141)
    {
        uint2 param = pixel;
        float3 param_1;
        float3 param_2;
        float3 param_3;
        bool _3153 = surface_at(param, param_1, param_2, param_3);
        origin = param_1;
        normal = param_2;
        near = param_3;
        _3158 = !_3153;
    }
    else
    {
        _3158 = _3141;
    }
    if (_3158)
    {
        return 0.0f.xxxx;
    }
    float3 view = normalize(near - origin);
    uint at = (pixel.y * _1179_size.x) + pixel.x;
    uint param_4 = 176u;
    uint _3180 = mix_bits(param_4);
    uint param_5 = at ^ _3180;
    uint _3183 = mix_bits(param_5);
    uint seed = _3183;
    float rough = max(roughness, 0.02999999932944774627685546875f);
    float3 sum = 0.0f.xxx;
    uint met = 0u;
    for (uint s = 0u; s < _1179_size.z; s++)
    {
        uint param_6 = seed;
        float u = frac(unit_of(param_6) + (float(s) * 0.75487768650054931640625f));
        uint param_7 = seed;
        uint _3213 = mix_bits(param_7);
        uint param_8 = _3213;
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
        uint _3259 = mix_bits(param_14);
        uint param_15 = at ^ _3259;
        uint _3262 = mix_bits(param_15);
        float3 param_16 = origin;
        float3 param_17 = way;
        uint param_18 = _3262;
        float4 _3268 = reflection(param_16, param_17, param_18);
        float4 light = _3268;
        if (light.w > 0.0f)
        {
            sum += light.xyz;
            met++;
        }
    }
    float share = 1.0f / float(_1179_size.z);
    return float4(sum * share, float(met) * share);
}

float3 traced_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3308 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3308)
    {
        return 0.0f.xxx;
    }
    uint at = (pixel.y * _1179_size.x) + pixel.x;
    uint param_4 = 192u;
    uint _3329 = mix_bits(param_4);
    uint param_5 = at ^ _3329;
    uint _3332 = mix_bits(param_5);
    uint seed = _3332;
    float3 param_6 = normal;
    float3 param_7;
    float3 param_8;
    basis(param_6, param_7, param_8);
    float3 t = param_7;
    float3 b = param_8;
    float3 sum = 0.0f.xxx;
    float3 _3420;
    for (uint s = 0u; s < _1179_gi.x; s++)
    {
        uint param_9 = seed;
        float u = frac(unit_of(param_9) + (float(s) * 0.75487768650054931640625f));
        uint param_10 = seed;
        uint _3365 = mix_bits(param_10);
        uint param_11 = _3365;
        float v = frac(unit_of(param_11) + (float(s) * 0.56984031200408935546875f));
        float reach = sqrt(u);
        float turn = 6.283185482025146484375f * v;
        float3 way = normalize(((t * (reach * cos(turn))) + (b * (reach * sin(turn)))) + (normal * sqrt(max(0.0f, 1.0f - u))));
        uint param_12 = 12582912u ^ s;
        uint _3407 = mix_bits(param_12);
        uint param_13 = at ^ _3407;
        uint _3410 = mix_bits(param_13);
        float3 param_14 = origin;
        float3 param_15 = way;
        uint param_16 = _3410;
        float4 _3416 = reflection(param_14, param_15, param_16);
        float4 light = _3416;
        if (light.w > 0.0f)
        {
            _3420 = light.xyz;
        }
        else
        {
            float3 param_17 = way;
            _3420 = environment(param_17);
        }
        sum += _3420;
    }
    return sum / float(_1179_gi.x).xxx;
}

float3 smoothed_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3450 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3450)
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
            bool _3496 = other.x < 0;
            bool _3503;
            if (!_3496)
            {
                _3503 = other.y < 0;
            }
            else
            {
                _3503 = _3496;
            }
            bool _3513;
            if (!_3503)
            {
                _3513 = other.x >= int(_1179_size.x);
            }
            else
            {
                _3513 = _3503;
            }
            bool _3523;
            if (!_3513)
            {
                _3523 = other.y >= int(_1179_size.y);
            }
            else
            {
                _3523 = _3513;
            }
            if (_3523)
            {
                continue;
            }
            uint2 param_4 = uint2(other);
            bool _3536 = surface_at(param_4, param_5, param_6, param_7);
            float3 other_origin = param_5;
            float3 other_normal = param_6;
            float3 other_near = param_7;
            if (!_3536)
            {
         )hlsl",
    R"hlsl(       continue;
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
    uint _3605 = mix_bits(param);
    uint param_1 = seed ^ _3605;
    uint _3608 = mix_bits(param_1);
    uint bits = _3608;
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

BssrdfExit sample_skin_bssrdf(uint target_draw, float scatter_distance_m, float3 p_in, float3 n_frame, float3 ray_origin, uint seed, inout uint counter)
{
    RayQuery<RAY_FLAG_NONE> probe;
    BssrdfExit exit_out;
    exit_out.hit = false;
    exit_out._point = 0.0f.xxx;
    exit_out.normal = 0.0f.xxx;
    exit_out.face = 0.0f.xxx;
    exit_out.base = 0.0f.xxx;
    exit_out.weight = 0.0f.xxx;
    exit_out.metallic = 0.0f;
    float3 d_rgb = float3(1.0f, 0.388999998569488525390625f, 0.1940000057220458984375f) * scatter_distance_m;
    uint param = seed;
    uint param_1 = counter;
    float _3691 = next_random(param, param_1);
    counter = param_1;
    float u_ch = _3691;
    float _3697;
    if (u_ch < 0.3333333432674407958984375f)
    {
        _3697 = d_rgb.x;
    }
    else
    {
        float _3706;
        if (u_ch < 0.666666686534881591796875f)
        {
            _3706 = d_rgb.y;
        }
        else
        {
            _3706 = d_rgb.z;
        }
        _3697 = _3706;
    }
    float d_ch = _3697;
    uint param_2 = seed;
    uint param_3 = counter;
    float _3721 = next_random(param_2, param_3);
    counter = param_3;
    float u_mix = _3721;
    uint param_4 = seed;
    uint param_5 = counter;
    float _3728 = next_random(param_4, param_5);
    counter = param_5;
    float u_r = max(_3728, 1.0000000116860974230803549289703e-07f);
    uint param_6 = seed;
    uint param_7 = counter;
    float _3737 = next_random(param_6, param_7);
    counter = param_7;
    float u_phi = _3737;
    uint param_8 = seed;
    uint param_9 = counter;
    float _3744 = next_random(param_8, param_9);
    counter = param_9;
    float u_axis = _3744;
    uint param_10 = counter;
    uint _3750 = mix_bits(param_10);
    uint param_11 = seed ^ _3750;
    uint _3753 = mix_bits(param_11);
    uint probe_seed = _3753;
    counter++;
    if (!(d_ch > 0.0f))
    {
        return exit_out;
    }
    float r_max = 19.8602237701416015625f * d_ch;
    float _3770;
    if (u_mix < 0.25f)
    {
        _3770 = (-d_ch) * log(u_r);
    }
    else
    {
        _3770 = ((-3.0f) * d_ch) * log(u_r);
    }
    float r = _3770;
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
    Draw _3876;
    _3876.albedo = _912.Load<float4>(target_draw * 256 + 0);
    _3876.emission = _912.Load<float4>(target_draw * 256 + 16);
    _3876.surface = _912.Load<float4>(target_draw * 256 + 32);
    _3876.metallic_channel = _912.Load<float4>(target_draw * 256 + 48);
    _3876.roughness_channel = _912.Load<float4>(target_draw * 256 + 64);
    _3876.options = _912.Load<uint4>(target_draw * 256 + 80);
    [unroll]
    for (int _12ident = 0; _12ident < 3; _12ident++)
    {
        _3876.normal_rows[_12ident] = _912.Load<float4>(_12ident * 16 + target_draw * 256 + 96);
    }
    _3876.uv1 = _912.Load<float4>(target_draw * 256 + 144);
    _3876.buffers = _912.Load<uint4>(target_draw * 256 + 160);
    _3876.textures = _912.Load<uint4>(target_draw * 256 + 176);
    _3876.more = _912.Load<uint4>(target_draw * 256 + 192);
    _3876.look = _912.Load<float4>(target_draw * 256 + 208);
    _3876.look_detail = _912.Load<float4>(target_draw * 256 + 224);
    _3876.skin_textures = _912.Load<uint4>(target_draw * 256 + 240);
    Draw _3877;
    _3877.albedo = _3876.albedo;
    _3877.emission = _3876.emission;
    _3877.surface = _3876.surface;
    _3877.metallic_channel = _3876.metallic_channel;
    _3877.roughness_channel = _3876.roughness_channel;
    _3877.options = _3876.options;
    _3877.normal_rows[0] = _3876.normal_rows[0];
    _3877.normal_rows[1] = _3876.normal_rows[1];
    _3877.normal_rows[2] = _3876.normal_rows[2];
    _3877.uv1 = _3876.uv1;
    _3877.buffers = _3876.buffers;
    _3877.textures = _3876.textures;
    _3877.more = _3876.more;
    _3877.look = _3876.look;
    _3877.look_detail = _3876.look_detail;
    _3877.skin_textures = _3876.skin_textures;
    Draw draw = _3877;
    uint flags = draw.options.x;
    bool alpha_tested = (flags & 68u) != 0u;
    uint hit_count = 0u;
    uint chosen_prim = 0u;
    float2 chosen_bary = 0.0f.xx;
    float4x3 chosen_xform = float4x3(float3(1.0f, 0.0f, 0.0f), float3(0.0f, 1.0f, 0.0f), float3(0.0f, 0.0f, 1.0f), 0.0f.xxx);
    RayDesc _13ident = {probe_origin, 0.0f, probe_dir, probe_len};
    probe.TraceRayInline(scene, 2u, 1u, _13ident);
    for (;;)
    {
        bool _3901 = probe.Proceed();
        if (_3901)
        {
            int _3903 = probe.CandidateInstanceID();
            uint cand_idx = uint(_3903);
            if (cand_idx != target_draw)
            {
                continue;
            }
            float _3912 = probe.CandidateTriangleRayT();
            float cand_t = _3912;
            if (!((cand_t > 0.0f) && (cand_t < probe_len)))
            {
                continue;
            }
            int _3924 = probe.CandidatePrimitiveIndex();
            uint cand_prim = uint(_3924);
            float2 _3927 = probe.CandidateTriangleBarycentrics();
            float2 cand_bary = _3927;
            float4x3 _3929 = probe.CandidateObjectToWorld4x3();
            float4x3 cand_xform = _3929;
            if (alpha_tested)
            {
                Draw param_15 = draw;
                uint param_16 = cand_prim;
                float2 param_17 = cand_bary;
                float4x3 param_18 = cand_xform;
                Pixel cand_px = pixel_at(param_15, param_16, param_17, param_18);
                Draw param_19 = draw;
                Pixel param_20 = cand_px;
                float cand_alpha = albedo_at(param_19, param_20).w;
                if ((flags & 4u) != 0u)
                {
                    if (cand_alpha < asfloat(draw.options.y))
                    {
                        continue;
                    }
                }
                else
                {
                    bool _3965 = cand_alpha < 1.0f;
                    bool _3979;
                    if (_3965)
                    {
                        uint param_21 = cand_prim;
                        uin)hlsl",
    R"hlsl(t _3971 = mix_bits(param_21);
                        uint param_22 = probe_seed ^ _3971;
                        uint _3974 = mix_bits(param_22);
                        uint param_23 = _3974;
                        _3979 = unit_of(param_23) >= cand_alpha;
                    }
                    else
                    {
                        _3979 = _3965;
                    }
                    if (_3979)
                    {
                        continue;
                    }
                }
            }
            hit_count++;
            uint param_24 = hit_count;
            uint _3989 = mix_bits(param_24);
            uint param_25 = probe_seed ^ _3989;
            uint _3992 = mix_bits(param_25);
            uint param_26 = _3992;
            float u_res = unit_of(param_26);
            bool _3996 = hit_count == 1u;
            bool _4005;
            if (!_3996)
            {
                _4005 = (u_res * float(hit_count)) < 1.0f;
            }
            else
            {
                _4005 = _3996;
            }
            if (_4005)
            {
                chosen_prim = cand_prim;
                chosen_bary = cand_bary;
                chosen_xform = cand_xform;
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
    Draw param_27 = draw;
    uint param_28 = chosen_prim;
    float2 param_29 = chosen_bary;
    float4x3 param_30 = chosen_xform;
    Pixel pixel = pixel_at(param_27, param_28, param_29, param_30);
    float3 base_out;
    if ((flags & 2048u) != 0u)
    {
        float3 param_31 = draw.albedo.xyz;
        uint param_32 = draw.textures.x;
        float2 param_33 = pixel.uv;
        base_out = srgb_to_linear(param_31) * texel(param_32, param_33).xyz;
        if ((flags & 2u) != 0u)
        {
            float3 param_34 = pixel.color.xyz;
            base_out *= srgb_to_linear(param_34);
        }
    }
    else
    {
        Draw param_35 = draw;
        Pixel param_36 = pixel;
        float3 param_37 = albedo_at(param_35, param_36).xyz;
        base_out = srgb_to_linear(param_37);
    }
    float exit_view_dist = length(pixel.world - ray_origin);
    Draw param_38 = draw;
    Pixel param_39 = pixel;
    bool param_40 = true;
    bool param_41 = true;
    float param_42 = exit_view_dist;
    float3 n_out = shade_normal(param_38, param_39, param_40, param_41, param_42);
    uint param_43 = draw.textures.y;
    float2 param_44 = pixel.uv;
    float exit_metallic = draw.surface.x * dot(texel(param_43, param_44), draw.metallic_channel);
    float3 face_out = normalize(-pixel.face);
    if (dot(face_out, n_out) < 0.0f)
    {
        face_out = -face_out;
    }
    float3 delta = pixel.world - p_in;
    float d2 = dot(delta, delta);
    float d_3d = sqrt(d2);
    float3 _4127[3] = { n_frame, t, b };
    float3 axes[3] = _4127;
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
            float param_45 = r_a;
            float param_46 = d_rgb.x;
            ch_pdf += (0.3333333432674407958984375f * burley_profile_f(param_45, param_46));
        }
        if (d_3d < (19.8602237701416015625f * d_rgb.y))
        {
            float param_47 = r_a;
            float param_48 = d_rgb.y;
            ch_pdf += (0.3333333432674407958984375f * burley_profile_f(param_47, param_48));
        }
        if (d_3d < (19.8602237701416015625f * d_rgb.z))
        {
            float param_49 = r_a;
            float param_50 = d_rgb.z;
            ch_pdf += (0.3333333432674407958984375f * burley_profile_f(param_49, param_50));
        }
        pdf_mis += ((_4131[a] * proj_n) * ch_pdf);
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
    exit_out.metallic = exit_metallic;
    float param_51 = d_3d;
    float param_52 = d_rgb.x;
    float param_53 = d_3d;
    float param_54 = d_rgb.y;
    float param_55 = d_3d;
    float param_56 = d_rgb.z;
    exit_out.weight = float3(burley_profile_f(param_51, param_52), burley_profile_f(param_53, param_54), burley_profile_f(param_55, param_56)) * hit_scale;
    return exit_out;
}

float3 direct_diffuse_light(uint layers, float3 _point, float3 face, float3 n, inout uint counter)
{
    float3 sum = 0.0f.xxx;
    float3 toward;
    float _distance;
    for (uint k = 0u; k < _1179_size.w; k++)
    {
        Light _1793;
        _1793.position = _1574.Load<float4>(k * 96 + 0);
        _1793.direction = _1574.Load<float4>(k * 96 + 16);
        _1793.color = _1574.Load<float4>(k * 96 + 32);
        _1793.params = _1574.Load<float4>(k * 96 + 48);
        _1793.masks = _1574.Load<uint4>(k * 96 + 64);
        _1793.shadow = _1574.Load<float4>(k * 96 + 80);
        Light _1794;
        _1794.position = _1793.position;
        _1794.direction = _1793.direction;
        _1794.color = _1793.color;
        _1794.params = _1793.params;
        _1794.masks = _1793.masks;
        _1794.shadow = _1793.shadow;
        Light light = _1794;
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
        bool _1914 = light.masks.z != 0u;
        bool _1920;
        if (_1914)
        {
            _1920 = light.shadow.x > 0.0f;
        }
        else
        {
            _1920 = _1914;
        }
        if (_1920)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1940 = blocked(param_7, param_8, param_9, param_10);
            if (_1940)
            {
                visible = 1.0f - light.shadow.x;
            }
        }
        if (visible <= 0.0f)
        {
            contin)hlsl",
    R"hlsl(ue;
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
    return light_compute_ex(param, param_1, param_2, param_3, param_4, param_5, param_6, param_7, param_8, param_9, param_10, param_11, param_12, param_13, param_14);
}

bool finite(float3 v)
{
    bool _3661 = !any(isnan(v));
    bool _3668;
    if (_3661)
    {
        _3668 = !any(isinf(v));
    }
    else
    {
        _3668 = _3661;
    }
    return _3668;
}

float4 trace_path(float x, float y, uint seed, inout uint counter)
{
    float2 ndc = float2(((x / float(_1179_size.x)) * 2.0f) - 1.0f, 1.0f - ((y / float(_1179_size.y)) * 2.0f));
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1179_to_world);
    float4 far_clip = mul(float4(ndc, 0.0f, 1.0f), _1179_to_world);
    float3 origin = near_clip.xyz / near_clip.w.xxx;
    float3 direction = (far_clip.xyz / far_clip.w.xxx) - origin;
    float limit = length(direction);
    bool _4331 = !(limit > 0.0f);
    bool _4337;
    if (!_4331)
    {
        _4337 = isinf(limit);
    }
    else
    {
        _4337 = _4331;
    }
    bool _4343;
    if (!_4337)
    {
        _4343 = isnan(limit);
    }
    else
    {
        _4343 = _4337;
    }
    if (_4343)
    {
        float4 half_clip = mul(float4(ndc, 0.5f, 1.0f), _1179_to_world);
        direction = (half_clip.xyz / half_clip.w.xxx) - origin;
        limit = 3.4028234663852885981170418348452e+38f;
    }
    direction = normalize(direction);
    float3 light = 0.0f.xxx;
    float3 throughput = 1.0f.xxx;
    uint glass = 0u;
    uint bounce = 0u;
    float _4477;
    float3 next_dir;
    BssrdfExit bssrdf_exit;
    float3 bounced;
    float3 param_68;
    float3 param_69;
    float3 param_81;
    float3 param_82;
    float3 param_137;
    float3 param_138;
    float3 param_148;
    float3 param_149;
    for (;;)
    {
        uint param = counter;
        uint _4377 = mix_bits(param);
        uint param_1 = seed ^ _4377;
        uint _4380 = mix_bits(param_1);
        uint trace_seed = _4380;
        counter++;
        float3 param_2 = origin;
        float3 param_3 = direction;
        float param_4 = limit;
        uint param_5 = trace_seed;
        bool param_6 = true;
        uint param_7 = counter;
        Met _4395 = meet(param_2, param_3, param_4, param_5, param_6, param_7);
        counter = param_7;
        Met met = _4395;
        if (!met.hit)
        {
            if ((bounce == 0u) && (glass == 0u))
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
        if (met.eye_dielectric)
        {
            if (glass >= 4u)
            {
                break;
            }
            float cos_i = clamp(dot(met.normal, met.v), 0.0f, 1.0f);
            float param_9 = cos_i;
            float fresnel = met.f0.x + ((1.0f - met.f0.x) * schlick_fresnel(param_9));
            float ior = max(met.eye_ior, 1.00010001659393310546875f);
            if (met.front)
            {
                _4477 = 1.0f / ior;
            }
            else
            {
                _4477 = ior;
            }
            float eta = _4477;
            float sin2_t = (eta * eta) * max(0.0f, 1.0f - (cos_i * cos_i));
            uint param_10 = seed;
            uint param_11 = counter;
            float _4499 = next_random(param_10, param_11);
            counter = param_11;
            if ((_4499 < fresnel) || (sin2_t >= 1.0f))
            {
                next_dir = normalize((met.normal * (2.0f * dot(met.normal, met.v))) - met.v);
            }
            else
            {
                float cos_t = sqrt(max(0.0f, 1.0f - sin2_t));
                next_dir = normalize((direction * eta) + (met.normal * ((eta * cos_i) - cos_t)));
            }
            float3 param_12 = met._point;
            float3 param_13 = met.face;
            float3 param_14 = next_dir;
            origin = offset(param_12, param_13, param_14);
            direction = next_dir;
            limit = 3.4028234663852885981170418348452e+38f;
            glass++;
            continue;
        }
        bool _4559 = met.skin_look || met.enamel_look;
        bool _4565;
        if (_4559)
        {
            _4565 = met.scatter_distance_m > 0.0f;
        }
        else
        {
            _4565 = _4559;
        }
        bool _4571;
        if (_4565)
        {
            _4571 = met.metallic < 1.0f;
        }
        else
        {
            _4571 = _4565;
        }
        bool is_skin_sss = _4571;
        bssrdf_exit.hit = false;
        if (is_skin_sss)
        {
            uint param_15 = met.draw_index;
            float param_16 = met.scatter_distance_m;
            float3 param_17 = met._point;
            float3 param_18 = met.face;
            float3 param_19 = origin;
            uint param_20 = seed;
            uint param_21 = counter;
            BssrdfExit _4595 = sample_skin_bssrdf(param_15, param_16, param_17, param_18, param_19, param_20, param_21);
            counter = param_21;
            bssrdf_exit = _4595;
            if (bssrdf_exit.hit)
            {
                uint param_22 = _912.Load<uint>(met.draw_index * 256 + 88);
                float3 param_23 = bssrdf_exit._point;
                float3 param_24 = bssrdf_exit.face;
                float3 param_25 = bssrdf_exit.normal;
                uint param_26 = counter;
                float3 _4618 = direct_diffuse_light(param_22, param_23, param_24, param_25, param_26);
                counter = param_26;
                float3 diff_light = _4618;
                light += ((((throughput * bssrdf_exit.weight) * bssrdf_exit.base) * (1.0f - bssrdf_exit.metallic)) * diff_light);
            }
        }
        if (bounce >= _1179_paths.z)
        {
            break;
        }
        float3 n = met.normal;
        float roughness = max(met.roughness, 0.02999999932944774627685546875f);
        float alpha = roughness * roughness;
        float n_dot_v = max(dot(n, met.v), 9.9999997473787516355514526367188e-05f);
        float diffuse_weight = (1.0f - met.metallic) * dot(met.base, float3(0.2125999927520751953125f, 0.715200006961822509765625f, 0.072200000286102294921875f));
        float param_27 = n_dot_v;
        float fresnel_1 = schlick_fresnel(param_27);
        float specular_weight = (((met.f0.x + ((1.0f - met.f0.x) * fresnel_1)) + (met.f0.y + ((1.0f - met.f0.y) * fresnel_1))) + (met.f0.z + ((1.0f - met.f0.z) * fresnel_1))) / 3.0f;
        if (met.skin_look)
        {
            specular_weight *= met.cavity_factor;
        }
        float total = diffuse_weight + specular_weight;
        if (!(total > 0.0f))
        {
            break;
        }
        float specular_share )hlsl",
    R"hlsl(= specular_weight / total;
        bool _4726 = diffuse_weight > 0.0f;
        bool _4735;
        if (_4726)
        {
            _4735 = (!met.skin_look) || (specular_weight > 0.0f);
        }
        else
        {
            _4735 = _4726;
        }
        if (_4735)
        {
            specular_share = clamp(specular_share, 0.100000001490116119384765625f, 0.89999997615814208984375f);
        }
        uint param_28 = seed;
        uint param_29 = counter;
        float _4747 = next_random(param_28, param_29);
        counter = param_29;
        float pick = _4747;
        uint param_30 = seed;
        uint param_31 = counter;
        float _4754 = next_random(param_30, param_31);
        counter = param_31;
        float u1 = _4754;
        uint param_32 = seed;
        uint param_33 = counter;
        float _4761 = next_random(param_32, param_33);
        counter = param_33;
        float u2 = _4761;
        if (met.skin_look)
        {
            float r2 = max(met.skin_roughness_2, 0.02999999932944774627685546875f);
            float a2 = r2 * r2;
            float lobe_mix = clamp(met.skin_lobe_mix, 0.0f, 1.0f);
            if (is_skin_sss)
            {
                if (pick < specular_share)
                {
                    uint param_34 = seed;
                    uint param_35 = counter;
                    float _4792 = next_random(param_34, param_35);
                    counter = param_35;
                    float alpha_pick = (_4792 < lobe_mix) ? a2 : alpha;
                    float3 param_36 = n;
                    float3 param_37 = met.v;
                    float param_38 = alpha_pick;
                    float param_39 = u1;
                    float param_40 = u2;
                    float3 h = sample_visible_normal(param_36, param_37, param_38, param_39, param_40);
                    bounced = (h * (2.0f * dot(met.v, h))) - met.v;
                    float n_dot_l = dot(n, bounced);
                    bool _4828 = n_dot_l <= 0.0f;
                    bool _4837;
                    if (!_4828)
                    {
                        _4837 = dot(met.face, bounced) <= 0.0f;
                    }
                    else
                    {
                        _4837 = _4828;
                    }
                    if (_4837)
                    {
                        break;
                    }
                    float3 h_eval = normalize(met.v + bounced);
                    float n_dot_h = clamp(dot(n, h_eval), 0.0f, 1.0f);
                    float param_41 = n_dot_h;
                    float param_42 = alpha;
                    float param_43 = n_dot_v;
                    float param_44 = alpha;
                    float pdf1 = (ggx(param_41, param_42) * smith(param_43, param_44)) / (4.0f * n_dot_v);
                    float param_45 = n_dot_h;
                    float param_46 = a2;
                    float param_47 = n_dot_v;
                    float param_48 = a2;
                    float pdf2 = (ggx(param_45, param_46) * smith(param_47, param_48)) / (4.0f * n_dot_v);
                    float pdf = specular_share * lerp(pdf1, pdf2, lobe_mix);
                    if (!(pdf > 0.0f))
                    {
                        break;
                    }
                    float3 param_49 = n;
                    float3 param_50 = bounced;
                    float3 param_51 = met.v;
                    float3 param_52 = 1.0f.xxx;
                    float param_53 = 1.0f;
                    float3 param_54 = met.f0;
                    float param_55 = roughness;
                    float param_56 = met.metallic;
                    float param_57 = 1.0f;
                    float3 param_58 = met.base;
                    bool param_59 = true;
                    float param_60 = r2;
                    float param_61 = lobe_mix;
                    float param_62 = met.cavity_factor;
                    bool param_63 = true;
                    float3 spec = light_compute_ex(param_49, param_50, param_51, param_52, param_53, param_54, param_55, param_56, param_57, param_58, param_59, param_60, param_61, param_62, param_63);
                    throughput *= (spec / pdf.xxx);
                    float3 param_64 = met._point;
                    float3 param_65 = met.face;
                    float3 param_66 = bounced;
                    origin = offset(param_64, param_65, param_66);
                }
                else
                {
                    if (!bssrdf_exit.hit)
                    {
                        break;
                    }
                    float3 param_67 = bssrdf_exit.normal;
                    basis(param_67, param_68, param_69);
                    float3 bt = param_68;
                    float3 bb = param_69;
                    float br = sqrt(u1);
                    float bturn = 6.283185482025146484375f * u2;
                    bounced = normalize(((bt * (br * cos(bturn))) + (bb * (br * sin(bturn)))) + (bssrdf_exit.normal * sqrt(max(0.0f, 1.0f - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0f)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0f - bssrdf_exit.metallic)) / (1.0f - specular_share).xxx);
                    float3 param_70 = bssrdf_exit._point;
                    float3 param_71 = bssrdf_exit.face;
                    float3 param_72 = bounced;
                    origin = offset(param_70, param_71, param_72);
                }
            }
            else
            {
                if (pick < specular_share)
                {
                    uint param_73 = seed;
                    uint param_74 = counter;
                    float _5030 = next_random(param_73, param_74);
                    counter = param_74;
                    float alpha_pick_1 = (_5030 < lobe_mix) ? a2 : alpha;
                    float3 param_75 = n;
                    float3 param_76 = met.v;
                    float param_77 = alpha_pick_1;
                    float param_78 = u1;
                    float param_79 = u2;
                    float3 h_1 = sample_visible_normal(param_75, param_76, param_77, param_78, param_79);
                    bounced = (h_1 * (2.0f * dot(met.v, h_1))) - met.v;
                }
                else
                {
                    float3 param_80 = n;
                    basis(param_80, param_81, param_82);
                    float3 t = param_81;
                    float3 b = param_82;
                    float r = sqrt(u1);
                    float turn = 6.283185482025146484375f * u2;
                    bounced = normalize(((t * (r * cos(turn))) + (b * (r * sin(turn)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
                }
                float n_dot_l_1 = dot(n, bounced);
                bool _5102 = n_dot_l_1 <= 0.0f;
                bool _5111;
                if (!_5102)
                {
                    _5111 = dot(met.face, bounced) <= 0.0f;
                }
                else
                {
                    _5111 = _5102;
                }
                if (_5111)
                {
                    break;
                }
                float3 h_eval_1 = normalize(met.v + bounced);
                float n_dot_h_1 = clamp(dot(n, h_eval_1), 0.0f, 1.0f);
                float param_83 = n_dot_h_1;
                float param_84 = alpha;
                float param_85 = n_dot_v;
                float param_86 = alpha;
                float pdf1_1 = (ggx(param_83, param_84) * smith(param_85, param_86)) / (4.0f * n_dot_v);
                float param_87 = n_dot_h_1;
                float param_88 = a2;
                float param_89 = n_dot_v;
                float param_90 = a2;
                float pdf2_1 = (ggx(param_87, param_88) * smith(param_89, param_90)) / (4.0f * n_dot_v);
                float specular_pdf = lerp(pdf1_1,)hlsl",
    R"hlsl( pdf2_1, lobe_mix);
                float pdf_1 = (specular_share * specular_pdf) + (((1.0f - specular_share) * n_dot_l_1) / 3.1415927410125732421875f);
                if (!(pdf_1 > 0.0f))
                {
                    break;
                }
                float3 param_91 = n;
                float3 param_92 = bounced;
                float3 param_93 = met.v;
                float3 param_94 = 1.0f.xxx;
                float param_95 = 1.0f;
                float3 param_96 = met.f0;
                float param_97 = roughness;
                float param_98 = met.metallic;
                float param_99 = 1.0f;
                float3 param_100 = met.base;
                bool param_101 = true;
                float param_102 = r2;
                float param_103 = lobe_mix;
                float param_104 = met.cavity_factor;
                bool param_105 = false;
                float3 reflected = light_compute_ex(param_91, param_92, param_93, param_94, param_95, param_96, param_97, param_98, param_99, param_100, param_101, param_102, param_103, param_104, param_105);
                throughput *= (reflected / pdf_1.xxx);
                float3 param_106 = met._point;
                float3 param_107 = met.face;
                float3 param_108 = bounced;
                origin = offset(param_106, param_107, param_108);
            }
        }
        else
        {
            if (is_skin_sss)
            {
                if (pick < specular_share)
                {
                    float3 param_109 = n;
                    float3 param_110 = met.v;
                    float param_111 = alpha;
                    float param_112 = u1;
                    float param_113 = u2;
                    float3 h_2 = sample_visible_normal(param_109, param_110, param_111, param_112, param_113);
                    bounced = (h_2 * (2.0f * dot(met.v, h_2))) - met.v;
                    float n_dot_l_2 = dot(n, bounced);
                    bool _5261 = n_dot_l_2 <= 0.0f;
                    bool _5270;
                    if (!_5261)
                    {
                        _5270 = dot(met.face, bounced) <= 0.0f;
                    }
                    else
                    {
                        _5270 = _5261;
                    }
                    if (_5270)
                    {
                        break;
                    }
                    float3 h_eval_2 = normalize(met.v + bounced);
                    float param_114 = clamp(dot(n, h_eval_2), 0.0f, 1.0f);
                    float param_115 = alpha;
                    float param_116 = n_dot_v;
                    float param_117 = alpha;
                    float pdf_2 = ((specular_share * ggx(param_114, param_115)) * smith(param_116, param_117)) / (4.0f * n_dot_v);
                    if (!(pdf_2 > 0.0f))
                    {
                        break;
                    }
                    float3 param_118 = n;
                    float3 param_119 = bounced;
                    float3 param_120 = met.v;
                    float3 param_121 = 1.0f.xxx;
                    float param_122 = 1.0f;
                    float3 param_123 = met.f0;
                    float param_124 = roughness;
                    float param_125 = met.metallic;
                    float param_126 = 1.0f;
                    float3 param_127 = met.base;
                    bool param_128 = false;
                    float param_129 = 0.25f;
                    float param_130 = 0.85000002384185791015625f;
                    float param_131 = 1.0f;
                    bool param_132 = true;
                    float3 spec_1 = light_compute_ex(param_118, param_119, param_120, param_121, param_122, param_123, param_124, param_125, param_126, param_127, param_128, param_129, param_130, param_131, param_132);
                    throughput *= (spec_1 / pdf_2.xxx);
                    float3 param_133 = met._point;
                    float3 param_134 = met.face;
                    float3 param_135 = bounced;
                    origin = offset(param_133, param_134, param_135);
                }
                else
                {
                    if (!bssrdf_exit.hit)
                    {
                        break;
                    }
                    float3 param_136 = bssrdf_exit.normal;
                    basis(param_136, param_137, param_138);
                    float3 bt_1 = param_137;
                    float3 bb_1 = param_138;
                    float br_1 = sqrt(u1);
                    float bturn_1 = 6.283185482025146484375f * u2;
                    bounced = normalize(((bt_1 * (br_1 * cos(bturn_1))) + (bb_1 * (br_1 * sin(bturn_1)))) + (bssrdf_exit.normal * sqrt(max(0.0f, 1.0f - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0f)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0f - met.metallic)) / (1.0f - specular_share).xxx);
                    float3 param_139 = bssrdf_exit._point;
                    float3 param_140 = bssrdf_exit.face;
                    float3 param_141 = bounced;
                    origin = offset(param_139, param_140, param_141);
                }
            }
            else
            {
                if (pick < specular_share)
                {
                    float3 param_142 = n;
                    float3 param_143 = met.v;
                    float param_144 = alpha;
                    float param_145 = u1;
                    float param_146 = u2;
                    float3 h_3 = sample_visible_normal(param_142, param_143, param_144, param_145, param_146);
                    bounced = (h_3 * (2.0f * dot(met.v, h_3))) - met.v;
                }
                else
                {
                    float3 param_147 = n;
                    basis(param_147, param_148, param_149);
                    float3 t_1 = param_148;
                    float3 b_1 = param_149;
                    float r_1 = sqrt(u1);
                    float turn_1 = 6.283185482025146484375f * u2;
                    bounced = normalize(((t_1 * (r_1 * cos(turn_1))) + (b_1 * (r_1 * sin(turn_1)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
                }
                float n_dot_l_3 = dot(n, bounced);
                bool _5497 = n_dot_l_3 <= 0.0f;
                bool _5506;
                if (!_5497)
                {
                    _5506 = dot(met.face, bounced) <= 0.0f;
                }
                else
                {
                    _5506 = _5497;
                }
                if (_5506)
                {
                    break;
                }
                float3 h_4 = normalize(met.v + bounced);
                float param_150 = clamp(dot(n, h_4), 0.0f, 1.0f);
                float param_151 = alpha;
                float param_152 = n_dot_v;
                float param_153 = alpha;
                float specular_pdf_1 = (ggx(param_150, param_151) * smith(param_152, param_153)) / (4.0f * n_dot_v);
                float pdf_3 = (specular_share * specular_pdf_1) + (((1.0f - specular_share) * n_dot_l_3) / 3.1415927410125732421875f);
                if (!(pdf_3 > 0.0f))
                {
                    break;
                }
                float3 param_154 = n;
                float3 param_155 = bounced;
                float3 param_156 = met.v;
                float3 param_157 = 1.0f.xxx;
                float param_158 = 1.0f;
                float3 param_159 = met.f0;
                float param_160 = roughness;
                float param_161 = met.metallic;
                float param_162 = 1.0f;
                float3 param_163 = met.base;
                float3 reflected_1 = light_compute(param_154, param_155, param_156, param_157, param_158, param_159, param_160, param_161, param_162, param_163);
                throughput *= (reflected_1 / pdf_3.xxx)hlsl",
    R"hlsl();
                float3 param_164 = met._point;
                float3 param_165 = met.face;
                float3 param_166 = bounced;
                origin = offset(param_164, param_165, param_166);
            }
        }
        if ((bounce + 1u) >= 3u)
        {
            float keep = min(max(throughput.x, max(throughput.y, throughput.z)), 0.949999988079071044921875f);
            uint param_167 = seed;
            uint param_168 = counter;
            float _5607 = next_random(param_167, param_168);
            counter = param_168;
            if (!(_5607 < keep))
            {
                break;
            }
            throughput /= keep.xxx;
        }
        float3 param_169 = throughput;
        if (!finite(param_169))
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
    uint at = (pixel.y * _1179_size.x) + pixel.x;
    float4 sum = _5649.Load<float4>(at * 16 + 0);
    for (uint s = _1179_paths.x; s < (_1179_paths.x + _1179_paths.y); s++)
    {
        uint param = pixel.x;
        uint _5673 = mix_bits(param);
        uint param_1 = _5673 ^ pixel.y;
        uint _5678 = mix_bits(param_1);
        uint param_2 = _5678 ^ s;
        uint _5682 = mix_bits(param_2);
        uint seed = _5682;
        uint counter = 0u;
        uint param_3 = seed;
        uint param_4 = counter;
        float _5689 = next_random(param_3, param_4);
        counter = param_4;
        float jx = _5689;
        uint param_5 = seed;
        uint param_6 = counter;
        float _5696 = next_random(param_5, param_6);
        counter = param_6;
        float jy = _5696;
        float param_7 = float(pixel.x) + jx;
        float param_8 = float(pixel.y) + jy;
        uint param_9 = seed;
        uint param_10 = counter;
        float4 _5715 = trace_path(param_7, param_8, param_9, param_10);
        counter = param_10;
        float4 light = _5715;
        for (uint c = 0u; c < 3u; c++)
        {
            bool _5729 = !isnan(light[c]);
            bool _5737;
            if (_5729)
            {
                _5737 = !isinf(light[c]);
            }
            else
            {
                _5737 = _5729;
            }
            if (_5737)
            {
                sum[c] += light[c];
            }
        }
        sum.w += light.w;
    }
    _5649.Store<float4>(at * 16 + 0, sum);
}

void comp_main()
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _5770 = pixel.x >= _1179_size.x;
    bool _5779;
    if (!_5770)
    {
        _5779 = pixel.y >= _1179_size.y;
    }
    else
    {
        _5779 = _5770;
    }
    if (_5779)
    {
        return;
    }
    if (_5784)
    {
        uint2 param = pixel;
        float4 _5793 = reflections(param);
        reflection_image[int2(pixel)] = _5793;
    }
    else
    {
        if (_5795)
        {
            uint2 param_1 = pixel;
            float3 _5803 = traced_light(param_1);
            gi_traced[int2(pixel)] = float4(_5803, 1.0f);
        }
        else
        {
            if (_5809)
            {
                uint2 param_2 = pixel;
                gi_image[int2(pixel)] = float4(smoothed_light(param_2), 1.0f);
            }
            else
            {
                if (_5824)
                {
                    uint2 param_3 = pixel;
                    trace_paths(param_3);
                }
                else
                {
                    uint at = (pixel.y * _1179_size.x) + pixel.x;
                    float4 sum = _5649.Load<float4>(at * 16 + 0);
                    float3 seen = background.Load(int3(int2(pixel), 0)).xyz;
                    float share = 1.0f / float(_1179_paths.x + _1179_paths.y);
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

inline constexpr std::uint64_t kRayLightHlslFrom = 0x5f13401cbcf946edULL;

}
