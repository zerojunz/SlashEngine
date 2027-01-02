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
static const bool _5671 = (kPass == 0u);
static const bool _5682 = (kPass == 1u);
static const bool _5696 = (kPass == 2u);
static const bool _5711 = (kPass == 3u);
static const uint3 gl_WorkGroupSize = uint3(8u, 8u, 1u);

static const float _4041[3] = { 0.5f, 0.25f, 0.25f };

ByteAddressBuffer meshes[] : register(t71, space0);
ByteAddressBuffer _911 : register(t3, space0);
cbuffer Frame : register(b0, space0)
{
    row_major float4x4 _1178_to_world : packoffset(c0);
    float4 _1178_view_rows[3] : packoffset(c4);
    uint4 _1178_size : packoffset(c7);
    float4 _1178_ambient : packoffset(c8);
    float4 _1178_sky_rows[3] : packoffset(c9);
    uint4 _1178_gi : packoffset(c12);
    uint4 _1178_paths : packoffset(c13);
};

ByteAddressBuffer _1573 : register(t4, space0);
RWByteAddressBuffer _5536 : register(u3, space0);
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
    float2 ndc = float2((((float(pixel.x) + 0.5f) / float(_1178_size.x)) * 2.0f) - 1.0f, 1.0f - (((float(pixel.y) + 0.5f) / float(_1178_size.y)) * 2.0f));
    float4 clip = mul(float4(ndc, depth, 1.0f), _1178_to_world);
    float3 world = clip.xyz / clip.w.xxx;
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1178_to_world);
    near = near_clip.xyz / near_clip.w.xxx;
    float3 seen = float3(dot(_1178_view_rows[0].xyz, world) + _1178_view_rows[0].w, dot(_1178_view_rows[1].xyz, world) + _1178_view_rows[1].w, dot(_1178_view_rows[2].xyz, world) + _1178_view_rows[2].w);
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
    normal = ((_1178_view_rows[0].xyz * (facing.x / normal_size)) + (_1178_view_rows[1].xyz * (facing.y / normal_size))) + (_1178_view_rows[2].xyz * (facing.z / normal_size));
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
    float3 _407;
    if (lensq > 0.0f)
    {
        _407 = float3(-vh.y, vh.x, 0.0f) / sqrt(lensq).xxx;
    }
    else
    {
        _407 = float3(1.0f, 0.0f, 0.0f);
    }
    float3 t1 = _407;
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
    uint _551 = address.x;
    return meshes[NonUniformResourceIndex(_551)].Load<uint>(at * 4 + 0);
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
    pixel.uv = 0.)hlsl",
    R"hlsl(0f.xx;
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
    uint _865 = index;
    return textures[NonUniformResourceIndex(_865)].SampleLevel(_textures_sampler[NonUniformResourceIndex(_865)], uv, 0.0f);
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
    int _900 = query_2.CandidateInstanceID();
    uint index = uint(_900);
    int _903 = query_2.CandidatePrimitiveIndex();
    uint primitive = uint(_903);
    Draw _915;
    _915.albedo = _911.Load<float4>(index * 256 + 0);
    _915.emission = _911.Load<float4>(index * 256 + 16);
    _915.surface = _911.Load<float4>(index * 256 + 32);
    _915.metallic_channel = _911.Load<float4>(index * 256 + 48);
    _915.roughness_channel = _911.Load<float4>(index * 256 + 64);
    _915.options = _911.Load<uint4>(index * 256 + 80);
    [unroll]
    for (int _7ident = 0; _7ident < 3; _7ident++)
    {
        _915.normal_rows[_7ident] = _911.Load<float4>(_7ident * 16 + index * 256 + 96);
    }
    _915.uv1 = _911.Load<float4>(index * 256 + 144);
    _915.buffers = _911.Load<uint4>(index * 256 + 160);
    _915.textures = _911.Load<uint4>(index * 256 + 176);
    _915.more = _911.Load<uint4>(index * 256 + 192);
    _915.look = _911.Load<float4>(index * 256 + 208);
    _915.look_detail = _911.Load<float4>(index * 256 + 224);
    _915.skin_textures = _911.Load<uint4>(index * 256 + 240);
    Draw _916;
    _916.albedo = _915.albedo;
    _916.emission = _915.emission;
    _916.surface = _915.surface;
    _916.metallic_channel = _915.metallic_channel;
    _916.roughness_channel = _915.roughness_channel;
    _916.options = _915.options;
    _916.normal_rows[0] = _915.normal_rows[0];
    _916.normal_rows[1] = _915.normal_rows[1];
    _916.normal_rows[2] = _915.normal_rows[2];
    _916.uv1 = _915.uv1;
    _916.buffers = _915.buffers;
    _916.textures = _915.textures;
    _916.more = _915.more;
    _916.look = _915.look;
    _916.look_detail = _915.look_detail;
    _916.skin_textures = _915.skin_textures;
    Draw draw = _916;
    uint cull = draw.more.y;
    uint flags = draw.options.x;
    bool tested = (flags & 68u) != 0u;
    if ((cull == 2u) && (!tested))
    {
        return true;
    }
    float2 _939 = query_2.CandidateTriangleBarycentrics();
    float4x3 _940 = query_2.CandidateObjectToWorld4x3();
    Draw param = draw;
    uint param_1 = primitive;
    float2 param_2 = _939;
    float4x3 param_3 = _940;
    Pixel pixel = pixel_at(param, param_1, param_2, param_3);
    bool front = dot(direction, pixel.face) > 0.0f;
    bool _958 = (cull == 0u) && (!front);
    bool _966;
    if (!_958)
    {
        _966 = (cull == 1u) && front;
    }
    else
    {
        _966 = _958;
    }
    if (_966)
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
    bool _995 = alpha >= 1.0f;
    bool _1014;
    if (!_995)
    {
        uint param_6 = primitive;
        uint _1003 = mix_bits(param_6);
        uint param_7 = index ^ _1003;
        uint _1006 = mix_bits(param_7);
        uint param_8 = seed ^ _1006;
        uint _1009 = mix_bits(param_8);
        uint param_9 = _1009;
        _1014 = unit_of(param_9) < alpha;
    }
    else
    {
        _1014 = _995;
    }
    return _1014;
}

bool is_eye_shell_draw(Draw draw)
{
    bool _1021 = draw.look.x > 1.5f;
    bool _1028;
    if (_1021)
    {
        _1028 = draw.look.x < 2.5f;
    }
    else
    {
        _1028 = _1021;
    }
    bool _1035;
    if (_1028)
    {
        _1035 = draw.look_detail.w < 0.5f;
    }
    else
    {
        _1035 = _1028;
    }
    return _1035;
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
    bool _2024;
    if (skin_look)
    {
        _2024 = (flags & 262144u) != 0u;
    }
    else
    {
        _2024 = skin_look;
    }
    bool _2030;
    if (_2024)
    {
        _2030 = draw.look_detail.x > 0.0f;
    }
    else
    {
        _2030 = _2024;
    }
    if (_2030)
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
            float3 _2069 = mapped;
            float2 _2073 = (_2069.xy * 2.0f) - 1.0f.xx;
            mapped.x = _2073.x;
            mapped.y = _2073.y;
            mapped.z = sqrt(max(0.0f, 1.0f - dot(mapped.xy, mapped.xy)));
            base_ts = normalize(lerp(base_ts, mapped, draw.surface.w.xxx));
        }
        uint param_2 = draw.skin_textures.z;
        float2 param_3 = pixel.uv * draw.look_detail.y;
        float3 dn = texel(param_2, param_3).xyz;
        float3 _2107 = dn;
        float2 _2111 = (_2107.xy * 2.0f) - 1.0f.xx;
        dn.x = _2111.x;
        dn.y = _2111.y;
        d)hlsl",
    R"hlsl(n.z = sqrt(max(0.0f, 1.0f - dot(dn.xy, dn.xy)));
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
        float3 _2202 = mapped_1;
        float2 _2206 = (_2202.xy * 2.0f) - 1.0f.xx;
        mapped_1.x = _2206.x;
        mapped_1.y = _2206.y;
        mapped_1.z = sqrt(max(0.0f, 1.0f - dot(mapped_1.xy, mapped_1.xy)));
        float3 bent = ((pixel.tangent * mapped_1.x) + (pixel.binormal * mapped_1.y)) + (normal * mapped_1.z);
        return normalize(lerp(normal, bent, draw.surface.w.xxx));
    }
    return normalize(normal);
}

float power(float x, float y)
{
    float _532;
    if (x > 0.0f)
    {
        _532 = exp(y * log(x));
    }
    else
    {
        _532 = 0.0f;
    }
    return _532;
}

float3 offset(float3 _point, float3 face, float3 direction)
{
    float size = max(1.0f, max(abs(_point.x), max(abs(_point.y), abs(_point.z))));
    float amount = 9.9999997473787516355514526367188e-05f * size;
    float _1161;
    if (dot(face, direction) >= 0.0f)
    {
        _1161 = amount;
    }
    else
    {
        _1161 = -amount;
    }
    return _point + (face * _1161);
}

bool blocked(float3 origin, float3 direction, float _distance, uint caster_mask)
{
    RayQuery<RAY_FLAG_NONE> query;
    RayDesc _8ident = {origin, 0.0f, direction, _distance};
    query.TraceRayInline(scene, 0u, 2u, _8ident);
    for (;;)
    {
        bool _1092 = query.Proceed();
        if (_1092)
        {
            int _1094 = query.CandidateInstanceID();
            uint index = uint(_1094);
            Draw _1099;
            _1099.albedo = _911.Load<float4>(index * 256 + 0);
            _1099.emission = _911.Load<float4>(index * 256 + 16);
            _1099.surface = _911.Load<float4>(index * 256 + 32);
            _1099.metallic_channel = _911.Load<float4>(index * 256 + 48);
            _1099.roughness_channel = _911.Load<float4>(index * 256 + 64);
            _1099.options = _911.Load<uint4>(index * 256 + 80);
            [unroll]
            for (int _9ident = 0; _9ident < 3; _9ident++)
            {
                _1099.normal_rows[_9ident] = _911.Load<float4>(_9ident * 16 + index * 256 + 96);
            }
            _1099.uv1 = _911.Load<float4>(index * 256 + 144);
            _1099.buffers = _911.Load<uint4>(index * 256 + 160);
            _1099.textures = _911.Load<uint4>(index * 256 + 176);
            _1099.more = _911.Load<uint4>(index * 256 + 192);
            _1099.look = _911.Load<float4>(index * 256 + 208);
            _1099.look_detail = _911.Load<float4>(index * 256 + 224);
            _1099.skin_textures = _911.Load<uint4>(index * 256 + 240);
            Draw _1100;
            _1100.albedo = _1099.albedo;
            _1100.emission = _1099.emission;
            _1100.surface = _1099.surface;
            _1100.metallic_channel = _1099.metallic_channel;
            _1100.roughness_channel = _1099.roughness_channel;
            _1100.options = _1099.options;
            _1100.normal_rows[0] = _1099.normal_rows[0];
            _1100.normal_rows[1] = _1099.normal_rows[1];
            _1100.normal_rows[2] = _1099.normal_rows[2];
            _1100.uv1 = _1099.uv1;
            _1100.buffers = _1099.buffers;
            _1100.textures = _1099.textures;
            _1100.more = _1099.more;
            _1100.look = _1099.look;
            _1100.look_detail = _1099.look_detail;
            _1100.skin_textures = _1099.skin_textures;
            Draw draw = _1100;
            if ((draw.options.z & caster_mask) == 0u)
            {
                continue;
            }
            Draw param = draw;
            if (is_eye_shell_draw(param))
            {
                int _1115 = query.CandidatePrimitiveIndex();
                float2 _1117 = query.CandidateTriangleBarycentrics();
                float4x3 _1118 = query.CandidateObjectToWorld4x3();
                Draw param_1 = draw;
                uint param_2 = uint(_1115);
                float2 param_3 = _1117;
                float4x3 param_4 = _1118;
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
    uint _1134 = query.CommittedStatus();
    return _1134 != 0u;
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
            f)hlsl",
    R"hlsl(loat param_3 = c_l_dot_h;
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
    for (uint k = 0u; k < _1178_size.w; k++)
    {
        Light _1577;
        _1577.position = _1573.Load<float4>(k * 96 + 0);
        _1577.direction = _1573.Load<float4>(k * 96 + 16);
        _1577.color = _1573.Load<float4>(k * 96 + 32);
        _1577.params = _1573.Load<float4>(k * 96 + 48);
        _1577.masks = _1573.Load<uint4>(k * 96 + 64);
        _1577.shadow = _1573.Load<float4>(k * 96 + 80);
        Light _1578;
        _1578.position = _1577.position;
        _1578.direction = _1577.direction;
        _1578.color = _1577.color;
        _1578.params = _1577.params;
        _1578.masks = _1577.masks;
        _1578.shadow = _1577.shadow;
        Light light = _1578;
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
        bool _1698 = light.masks.z != 0u;
        bool _1704;
        if (_1698)
        {
            _1704 = light.shadow.x > 0.0f;
        }
        else
        {
            _1704 = _1698;
        }
        if (_1704)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1724 = blocked(param_7, param_8, param_9, param_10);
            if (_1724)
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
        bool _2290 = query_1.Proceed();
        if (_2290)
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
    uint _2298 = query_1.CommittedStatus();
    if (_2298 == 0u)
    {
        return met;
    }
    met.hit = true;
    int _2306 = query_1.CommittedInstanceID();
    uint index = uint(_2306);
    met.draw_index = index;
    Draw _2313;
    _2313.albedo = _911.Load<float4>(index * 256 + 0);
    _2313.emission = _911.Load<float4>(index * 256 + 16);
    _2313.surface = _911.Load<float4>(index * 256 + 32);
    _2313.metallic_channel = _911.Load<float4>(index * 256 + 48);
    _2313.roughness_channel = _911.Load<float4>(index * 256 + 64);
    _2313.options = _911.Load<uint4>(index * 256 + 80);
    [unroll]
    for (int _11ident = 0; _11ident < 3; _11ident++)
    {
        _2313.normal_rows[_11ident] = _911.Load<float4>(_11ident * 16 + index * 256 + 96);
    }
    _2313.uv1 = _911.Load<float4>(index * 256 + 144);
    _2313.buffers = _911.Load<uint4>(index * 256 + 160);
    _2313.textures = _911.Load<uint4>(index * 256 + 176);
    _2313.more = _911.Load<uint4>(index * 256 + 192);
    _2313.look = _911.Load<float4>(index * 256 + 208);
    _2313.look_detail = _911.Load<float4>(index * 256 + 224);
    _2313.skin_textures = _911.Load<uint4>(index * 256 + 240);
    Draw _2314;
    _2314.albedo = _2313.albedo;
    _2314.emission = _2313.emission;
    _2314.surface = _2313.surface;
    _2314.metallic_channel = _2313.metallic_channel;
    _2314.roughness_channel = _2313.roughness_channel;
    _2314.options = _2313.options;
    _2314.normal_rows[0] = _2313.normal_rows[0];
    _2314.normal_rows[1] = _2313.normal_rows[1];
    _2314.normal_rows[2] = _2313.normal_rows[2];
    _2314.uv1 = _2313.uv1;
    _2314.buffers = _2313.buffers;
    _2314.textures = _2313.textures;
    _2314.more = _2313.more;
    _2314.look = _2313.look;
    _2314.look_detail = _2313.look_detail;
    _2314.skin_textures = _2313.skin_textures;
    Draw draw = _2314;
    int _2316 = query_1.CommittedPrimitiveIndex();
    float2 _2318 = query_1.CommittedTriangleBarycentrics();
    float4x3 _2319 = query_1.CommittedObjectToWorld4x3();
    Draw param_2 = draw;
    uint param_3 = uint(_2316);
    float2 param_4 = _2318;
    float4x3 param_5 = _2319;
    Pixel pixel = pixel_at(param_2, param_3, param_4, param_5);
    uint flag)hlsl",
    R"hlsl(s = draw.options.x;
    bool front = dot(direction, pixel.face) > 0.0f;
    Draw param_6 = draw;
    bool is_eye_shell = is_eye_shell_draw(param_6);
    float2 _2341;
    if (is_eye_shell)
    {
        _2341 = float2(clamp(pixel.uv.x, 0.0f, 1.0f) * 0.5f, clamp(pixel.uv.y, 0.0f, 1.0f));
    }
    else
    {
        _2341 = pixel.uv;
    }
    float2 albedo_uv = _2341;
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
    bool _2454 = draw.look.x > 0.5f;
    bool _2460;
    if (_2454)
    {
        _2460 = draw.look.x < 1.5f;
    }
    else
    {
        _2460 = _2454;
    }
    bool is_skin = _2460;
    bool _2464 = draw.look.x > 1.5f;
    bool _2470;
    if (_2464)
    {
        _2470 = draw.look.x < 2.5f;
    }
    else
    {
        _2470 = _2464;
    }
    bool is_eye = _2470;
    bool _2474 = draw.look.x > 2.5f;
    bool _2481;
    if (_2474)
    {
        _2481 = draw.look.x < 3.5f;
    }
    else
    {
        _2481 = _2474;
    }
    bool is_enamel = _2481;
    bool _2489;
    if (is_eye)
    {
        _2489 = draw.look_detail.w > 0.5f;
    }
    else
    {
        _2489 = is_eye;
    }
    bool is_iris_surface = _2489;
    met.skin_look = is_skin;
    met.enamel_look = is_enamel;
    met.skin_roughness_2 = draw.look.y;
    met.skin_lobe_mix = draw.look.z;
    if (is_skin)
    {
        float _2508;
        if ((flags & 131072u) != 0u)
        {
            uint param_18 = draw.skin_textures.y;
            float2 param_19 = pixel.uv;
            _2508 = texel(param_18, param_19).x;
        }
        else
        {
            _2508 = 1.0f;
        }
        float cavity = _2508;
        met.cavity_factor = 1.0f - (draw.look.w * (1.0f - cavity));
        float _2533;
        if ((flags & 65536u) != 0u)
        {
            uint param_20 = draw.skin_textures.x;
            float2 param_21 = pixel.uv;
            _2533 = texel(param_20, param_21).x;
        }
        else
        {
            _2533 = 1.0f;
        }
        float scatter_scale = _2533;
        bool _2548 = draw.skin_textures.w != 0u;
        bool _2554;
        if (_2548)
        {
            _2554 = draw.look_detail.w > 0.0f;
        }
        else
        {
            _2554 = _2548;
        }
        if (_2554)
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
                bool _2646 = draw.skin_textures.w != 0u;
                bool _2652;
                if (_2646)
                {
                    _2652 = draw.look_detail.w > 0.0f;
                }
                else
                {
                    _2652 = _2646;
                }
                if (_2652)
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
    bool _2824;
    if (separate_sss)
    {
        _2824 = met.skin_look || met.enamel_look;
    }
    else
    {
        _2824 = separate_sss;
    }
    bool _2830;
    if (_2824)
    {
        _2830 = met.scatter_distance_m > 0.0f;
    }
    else
    {
        _2830 = _2824;
    }
    bool _2836;
    if (_2830)
    {
        _2836 = met.metallic < 1.0f;
    }
    else
    {
        _2836 = _2830;
    }
    bool sss_active = _2836;
    uint param_35 = draw.options.z;
    float3 param_36 = met._point;
    float3 param_37 = met.face;
    float3)hlsl",
    R"hlsl( param_38 = normal;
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
    float3 _2882 = direct_light(param_35, param_36, param_37, param_38, param_39, param_40, param_41, param_42, param_43, param_44, param_45, param_46, param_47, param_48, param_49);
    counter = param_49;
    met.direct = _2882;
    return met;
}

float3 environment(float3 direction)
{
    if (_1178_ambient.w == 0.0f)
    {
        return _1178_ambient.xyz;
    }
    float3 turned = float3(dot(_1178_sky_rows[0].xyz, direction), dot(_1178_sky_rows[1].xyz, direction), dot(_1178_sky_rows[2].xyz, direction));
    float3 param = environment_map.SampleLevel(_environment_map_sampler, turned, 0.0f).xyz;
    float3 sky = srgb_to_linear(param) * _1178_sky_rows[0].w;
    return lerp(_1178_ambient.xyz, sky, _1178_sky_rows[1].w.xxx);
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
    Met _2900 = meet(param, param_1, param_2, param_3, param_4, param_5);
    counter = param_5;
    Met met = _2900;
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
    bool _3136 = !(roughness < 0.699999988079071044921875f);
    float3 origin;
    float3 normal;
    float3 near;
    bool _3153;
    if (!_3136)
    {
        uint2 param = pixel;
        float3 param_1;
        float3 param_2;
        float3 param_3;
        bool _3148 = surface_at(param, param_1, param_2, param_3);
        origin = param_1;
        normal = param_2;
        near = param_3;
        _3153 = !_3148;
    }
    else
    {
        _3153 = _3136;
    }
    if (_3153)
    {
        return 0.0f.xxxx;
    }
    float3 view = normalize(near - origin);
    uint at = (pixel.y * _1178_size.x) + pixel.x;
    uint param_4 = 176u;
    uint _3175 = mix_bits(param_4);
    uint param_5 = at ^ _3175;
    uint _3178 = mix_bits(param_5);
    uint seed = _3178;
    float rough = max(roughness, 0.02999999932944774627685546875f);
    float3 sum = 0.0f.xxx;
    uint met = 0u;
    for (uint s = 0u; s < _1178_size.z; s++)
    {
        uint param_6 = seed;
        float u = frac(unit_of(param_6) + (float(s) * 0.75487768650054931640625f));
        uint param_7 = seed;
        uint _3208 = mix_bits(param_7);
        uint param_8 = _3208;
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
        uint _3254 = mix_bits(param_14);
        uint param_15 = at ^ _3254;
        uint _3257 = mix_bits(param_15);
        float3 param_16 = origin;
        float3 param_17 = way;
        uint param_18 = _3257;
        float4 _3263 = reflection(param_16, param_17, param_18);
        float4 light = _3263;
        if (light.w > 0.0f)
        {
            sum += light.xyz;
            met++;
        }
    }
    float share = 1.0f / float(_1178_size.z);
    return float4(sum * share, float(met) * share);
}

float3 traced_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3303 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3303)
    {
        return 0.0f.xxx;
    }
    uint at = (pixel.y * _1178_size.x) + pixel.x;
    uint param_4 = 192u;
    uint _3324 = mix_bits(param_4);
    uint param_5 = at ^ _3324;
    uint _3327 = mix_bits(param_5);
    uint seed = _3327;
    float3 param_6 = normal;
    float3 param_7;
    float3 param_8;
    basis(param_6, param_7, param_8);
    float3 t = param_7;
    float3 b = param_8;
    float3 sum = 0.0f.xxx;
    float3 _3415;
    for (uint s = 0u; s < _1178_gi.x; s++)
    {
        uint param_9 = seed;
        float u = frac(unit_of(param_9) + (float(s) * 0.75487768650054931640625f));
        uint param_10 = seed;
        uint _3360 = mix_bits(param_10);
        uint param_11 = _3360;
        float v = frac(unit_of(param_11) + (float(s) * 0.56984031200408935546875f));
        float reach = sqrt(u);
        float turn = 6.283185482025146484375f * v;
        float3 way = normalize(((t * (reach * cos(turn))) + (b * (reach * sin(turn)))) + (normal * sqrt(max(0.0f, 1.0f - u))));
        uint param_12 = 12582912u ^ s;
        uint _3402 = mix_bits(param_12);
        uint param_13 = at ^ _3402;
        uint _3405 = mix_bits(param_13);
        float3 param_14 = origin;
        float3 param_15 = way;
        uint param_16 = _3405;
        float4 _3411 = reflection(param_14, param_15, param_16);
        float4 light = _3411;
        if (light.w > 0.0f)
        {
            _3415 = light.xyz;
        }
        else
        {
            float3 param_17 = way;
            _3415 = environment(param_17);
        }
        sum += _3415;
    }
    return sum / float(_1178_gi.x).xxx;
}

float3 smoothed_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3445 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3445)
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
            bool _3491 = other.x < 0;
            bool _3498;
            if (!_3491)
            {
                _3498 = other.y < 0;
            }
            else
            {
                _3498 = _3491;
            }
            bool _3508;
            if (!_3498)
            {
                _3508 = other.x >= int(_1178_size.x);
            }
            else
            {
                _3508 = _3498;
            }
            bool _3518;
            if (!_3508)
            {
                _3518 = other.y >= int(_1178_size.y);
            }
            else
            {
                _3518 = _3508;
            }
            if (_3518)
            {
                continue;
            }
            uint2 param_4 = uint2(other);
            bool _3531 = surface_at(param_4, param_5, param_6, param_7);
            float3 other_origin = param_5;
            float3 other_normal = param_6;
            float3 other_near = param_7;
            if (!_3531)
            {
                continue;
            }
            float facing = max(0.0f, dot(normal, o)hlsl",
    R"hlsl(ther_normal));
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
    uint _3600 = mix_bits(param);
    uint param_1 = seed ^ _3600;
    uint _3603 = mix_bits(param_1);
    uint bits = _3603;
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
    float _3685 = next_random(param, param_1);
    counter = param_1;
    float u_ch = _3685;
    float _3691;
    if (u_ch < 0.3333333432674407958984375f)
    {
        _3691 = d_rgb.x;
    }
    else
    {
        float _3700;
        if (u_ch < 0.666666686534881591796875f)
        {
            _3700 = d_rgb.y;
        }
        else
        {
            _3700 = d_rgb.z;
        }
        _3691 = _3700;
    }
    float d_ch = _3691;
    uint param_2 = seed;
    uint param_3 = counter;
    float _3715 = next_random(param_2, param_3);
    counter = param_3;
    float u_mix = _3715;
    uint param_4 = seed;
    uint param_5 = counter;
    float _3722 = next_random(param_4, param_5);
    counter = param_5;
    float u_r = max(_3722, 1.0000000116860974230803549289703e-07f);
    uint param_6 = seed;
    uint param_7 = counter;
    float _3731 = next_random(param_6, param_7);
    counter = param_7;
    float u_phi = _3731;
    uint param_8 = seed;
    uint param_9 = counter;
    float _3738 = next_random(param_8, param_9);
    counter = param_9;
    float u_axis = _3738;
    uint param_10 = counter;
    uint _3744 = mix_bits(param_10);
    uint param_11 = seed ^ _3744;
    uint _3747 = mix_bits(param_11);
    uint probe_seed = _3747;
    counter++;
    if (!(d_ch > 0.0f))
    {
        return exit_out;
    }
    float r_max = 19.8602237701416015625f * d_ch;
    float _3764;
    if (u_mix < 0.25f)
    {
        _3764 = (-d_ch) * log(u_r);
    }
    else
    {
        _3764 = ((-3.0f) * d_ch) * log(u_r);
    }
    float r = _3764;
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
    RayDesc _12ident = {probe_origin, 0.0f, probe_dir, probe_len};
    probe.TraceRayInline(scene, 2u, 1u, _12ident);
    for (;;)
    {
        bool _3883 = probe.Proceed();
        if (_3883)
        {
            int _3885 = probe.CandidateInstanceID();
            uint cand_idx = uint(_3885);
            if (cand_idx != target_draw)
            {
                continue;
            }
            float _3894 = probe.CandidateTriangleRayT();
            float cand_t = _3894;
            if (!((cand_t > 0.0f) && (cand_t < probe_len)))
            {
                continue;
            }
            hit_count++;
            uint param_15 = hit_count;
            uint _3911 = mix_bits(param_15);
            uint param_16 = probe_seed ^ _3911;
            uint _3914 = mix_bits(param_16);
            uint param_17 = _3914;
            float u_res = unit_of(param_17);
            bool _3918 = hit_count == 1u;
            bool _3927;
            if (!_3918)
            {
                _3927 = (u_res * float(hit_count)) < 1.0f;
            }
            else
            {
                _3927 = _3918;
            }
            if (_3927)
            {
                int _3930 = probe.CandidatePrimitiveIndex();
                chosen_prim = uint(_3930);
                float2 _3932 = probe.CandidateTriangleBarycentrics();
                chosen_bary = _3932;
                float4x3 _3933 = probe.CandidateObjectToWorld4x3();
                chosen_xform = _3933;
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
    Draw _3943;
    _3943.albedo = _911.Load<float4>(target_draw * 256 + 0);
    _3943.emission = _911.Load<float4>(target_draw * 256 + 16);
    _3943.surface = _911.Load<float4>(target_draw * 256 + 32);
    _3943.metallic_channel = _911.Load<float4>(target_draw * 256 + 48);
    _3943.roughness_channel = _911.Load<float4>(target_draw * 256 + 64);
    _3943.options = _911.Load<uint4>(target_draw * 256 + 80);
    [unroll]
    for (int _13ident = 0; _13ident < 3; _13ident++)
    {
        _3943.normal_rows[_13ident] = _911.Load<float4>(_13ident * 16 + target_draw * 256 + 96);
    }
    _3943.uv1 = _911.Load<float4>(target_draw * 256 + 144);
    _3943.buffers = _911.Load<uint4>(target_draw * 256 + 160);
    _3943.textures = _911.Load<uint4>(target_draw * 256 + 176);
    _3943.more = _911.Load<uint4>(target_draw * 256 + 192);
    _3943.look = _911.Load<float4>(target_draw * 256 + 208);
    _3943.look_detail = _911.Load<float4>(target_draw * 256 + 224);
    _3943.skin_textures = _911.Load<uint4>(target_draw * 256 + 240);
    Draw _3944;
    _3944.albedo = _3943.albedo;
    _3944.emission = _3943.emission;
    _3944.surface = _3943.surface;
    _3944.metallic_channel = _3943.metallic_channel;
    _3944.roughness_channel = _3943.roughness_channel;
    _3944.options = _3943.options;
    _3944.normal_rows[0] = _3943.normal_rows[0];
    _3944.normal_rows[1] = _3943.normal_rows[1];
    _3944.normal_rows[2] = _3943.normal_rows[2];
    _3944.uv1 = _3943.uv1;
    _3944.buffers = _3943.buffers;
    _3944.textures = _3943.textures;
    _3944.more = _3943.more;
    _3944.look = _3943.look;
    _3944.look_detail = _3943.look_detail;
    _3944.skin_textures = _3943.skin_textures;
    Draw draw = _3944;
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
    )hlsl",
    R"hlsl(    float2 param_24 = pixel.uv;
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
    float3 _4037[3] = { n_frame, t, b };
    float3 axes[3] = _4037;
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
        pdf_mis += ((_4041[a] * proj_n) * ch_pdf);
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
    for (uint k = 0u; k < _1178_size.w; k++)
    {
        Light _1792;
        _1792.position = _1573.Load<float4>(k * 96 + 0);
        _1792.direction = _1573.Load<float4>(k * 96 + 16);
        _1792.color = _1573.Load<float4>(k * 96 + 32);
        _1792.params = _1573.Load<float4>(k * 96 + 48);
        _1792.masks = _1573.Load<uint4>(k * 96 + 64);
        _1792.shadow = _1573.Load<float4>(k * 96 + 80);
        Light _1793;
        _1793.position = _1792.position;
        _1793.direction = _1792.direction;
        _1793.color = _1792.color;
        _1793.params = _1792.params;
        _1793.masks = _1792.masks;
        _1793.shadow = _1792.shadow;
        Light light = _1793;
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
        bool _1913 = light.masks.z != 0u;
        bool _1919;
        if (_1913)
        {
            _1919 = light.shadow.x > 0.0f;
        }
        else
        {
            _1919 = _1913;
        }
        if (_1919)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1939 = blocked(param_7, param_8, param_9, param_10);
            if (_1939)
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
    return light_compute_ex(param, param_1, param_2, param_3, param_4, param_5, param_6, param_7, param_8, param_9, param_10, param_11, param_12, param_13, param_14);
}

bool finite(float3 v)
{
    bool _3656 = !any(isnan(v));
    bool _3663;
    if (_3656)
    {
        _3663 = !any(isinf(v));
    }
    else
    {
        _3663 = _3656;
    }
    return _3663;
}

float4 trace_path(float x, float y, uint seed, inout uint counter)
{
    float2 ndc = float2(((x / float(_1178_size.x)) * 2.0f) - 1.0f, 1.0f - ((y / float(_1178_size.y)) * 2.0f));
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1178_to_world);
    float4 far_clip = mul(float4(ndc, 0.0f, 1.0f), _1178_to_world);
    float3 origin = near_clip.xyz / near_clip.w.xxx;
    float3 direction = (far_clip.xyz / far_clip.w.xxx) - origin;
    float limit = length(direction);
    bool _4239 = !(limit > 0.0f);
    bool _4245;
)hlsl",
    R"hlsl(    if (!_4239)
    {
        _4245 = isinf(limit);
    }
    else
    {
        _4245 = _4239;
    }
    bool _4251;
    if (!_4245)
    {
        _4251 = isnan(limit);
    }
    else
    {
        _4251 = _4245;
    }
    if (_4251)
    {
        float4 half_clip = mul(float4(ndc, 0.5f, 1.0f), _1178_to_world);
        direction = (half_clip.xyz / half_clip.w.xxx) - origin;
        limit = 3.4028234663852885981170418348452e+38f;
    }
    direction = normalize(direction);
    float3 light = 0.0f.xxx;
    float3 throughput = 1.0f.xxx;
    uint glass = 0u;
    uint bounce = 0u;
    float3 next_dir;
    BssrdfExit bssrdf_exit;
    float3 bounced;
    float3 param_67;
    float3 param_68;
    float3 param_80;
    float3 param_81;
    float3 param_136;
    float3 param_137;
    float3 param_147;
    float3 param_148;
    for (;;)
    {
        uint param = counter;
        uint _4285 = mix_bits(param);
        uint param_1 = seed ^ _4285;
        uint _4288 = mix_bits(param_1);
        uint trace_seed = _4288;
        counter++;
        float3 param_2 = origin;
        float3 param_3 = direction;
        float param_4 = limit;
        uint param_5 = trace_seed;
        bool param_6 = true;
        uint param_7 = counter;
        Met _4303 = meet(param_2, param_3, param_4, param_5, param_6, param_7);
        counter = param_7;
        Met met = _4303;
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
            float eta = 1.0f / max(met.eye_ior, 1.00010001659393310546875f);
            float sin2_t = (eta * eta) * max(0.0f, 1.0f - (cos_i * cos_i));
            uint param_10 = seed;
            uint param_11 = counter;
            float _4397 = next_random(param_10, param_11);
            counter = param_11;
            if ((_4397 < fresnel) || (sin2_t >= 1.0f))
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
        bool _4457 = met.skin_look || met.enamel_look;
        bool _4463;
        if (_4457)
        {
            _4463 = met.scatter_distance_m > 0.0f;
        }
        else
        {
            _4463 = _4457;
        }
        bool _4469;
        if (_4463)
        {
            _4469 = met.metallic < 1.0f;
        }
        else
        {
            _4469 = _4463;
        }
        bool is_skin_sss = _4469;
        bssrdf_exit.hit = false;
        if (is_skin_sss)
        {
            uint param_15 = met.draw_index;
            float param_16 = met.scatter_distance_m;
            float3 param_17 = met._point;
            float3 param_18 = met.face;
            uint param_19 = seed;
            uint param_20 = counter;
            BssrdfExit _4491 = sample_skin_bssrdf(param_15, param_16, param_17, param_18, param_19, param_20);
            counter = param_20;
            bssrdf_exit = _4491;
            if (bssrdf_exit.hit)
            {
                uint param_21 = _911.Load<uint>(met.draw_index * 256 + 88);
                float3 param_22 = bssrdf_exit._point;
                float3 param_23 = bssrdf_exit.face;
                float3 param_24 = bssrdf_exit.normal;
                uint param_25 = counter;
                float3 _4514 = direct_diffuse_light(param_21, param_22, param_23, param_24, param_25);
                counter = param_25;
                float3 diff_light = _4514;
                light += ((((throughput * bssrdf_exit.weight) * bssrdf_exit.base) * (1.0f - met.metallic)) * diff_light);
            }
        }
        if (bounce >= _1178_paths.z)
        {
            break;
        }
        float3 n = met.normal;
        float roughness = max(met.roughness, 0.02999999932944774627685546875f);
        float alpha = roughness * roughness;
        float n_dot_v = max(dot(n, met.v), 9.9999997473787516355514526367188e-05f);
        float diffuse_weight = (1.0f - met.metallic) * dot(met.base, float3(0.2125999927520751953125f, 0.715200006961822509765625f, 0.072200000286102294921875f));
        float param_26 = n_dot_v;
        float fresnel_1 = schlick_fresnel(param_26);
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
        float specular_share = specular_weight / total;
        if (diffuse_weight > 0.0f)
        {
            specular_share = clamp(specular_share, 0.100000001490116119384765625f, 0.89999997615814208984375f);
        }
        uint param_27 = seed;
        uint param_28 = counter;
        float _4634 = next_random(param_27, param_28);
        counter = param_28;
        float pick = _4634;
        uint param_29 = seed;
        uint param_30 = counter;
        float _4641 = next_random(param_29, param_30);
        counter = param_30;
        float u1 = _4641;
        uint param_31 = seed;
        uint param_32 = counter;
        float _4648 = next_random(param_31, param_32);
        counter = param_32;
        float u2 = _4648;
        if (met.skin_look)
        {
            float r2 = max(met.skin_roughness_2, 0.02999999932944774627685546875f);
            float a2 = r2 * r2;
            float lobe_mix = clamp(met.skin_lobe_mix, 0.0f, 1.0f);
            if (is_skin_sss)
            {
                if (pick < specular_share)
                {
                    uint param_33 = seed;
                    uint param_34 = counter;
                    float _4679 = next_random(param_33, param_34);
                    counter = param_34;
                    float alpha_pick = (_4679 < lobe_mix) ? a2 : alpha;
                    float3 param_35 = n;
                    float3 param_36 = met.v;
                    float param_37 = alpha_pick;
                    float param_38 = u1;
                    float param_39 = u2;
                    float3 h = sample_visible_normal(param_35, param_36, param_37, param_38, param_39);
                    bounced = (h * (2.0f * dot(met.v, h))) - met.v;
                    float n_dot_l = dot(n, bounced);
                    bool _4715 = n_dot_l <= 0.0f;
                    bool _4724;
                    if (!_4715)
                    {
                        _4724 = dot(met.face, bounced) <= 0.0f;
                    }
                    else
                    {
                        _4724 = _4715;
                    }
                    if (_4724)
                    {
                        break;
                    }
                    float3 h_eval = normalize(met.v + bounced);
                    float n_dot_h )hlsl",
    R"hlsl(= clamp(dot(n, h_eval), 0.0f, 1.0f);
                    float param_40 = n_dot_h;
                    float param_41 = alpha;
                    float param_42 = n_dot_v;
                    float param_43 = alpha;
                    float pdf1 = (ggx(param_40, param_41) * smith(param_42, param_43)) / (4.0f * n_dot_v);
                    float param_44 = n_dot_h;
                    float param_45 = a2;
                    float param_46 = n_dot_v;
                    float param_47 = a2;
                    float pdf2 = (ggx(param_44, param_45) * smith(param_46, param_47)) / (4.0f * n_dot_v);
                    float pdf = specular_share * lerp(pdf1, pdf2, lobe_mix);
                    if (!(pdf > 0.0f))
                    {
                        break;
                    }
                    float3 param_48 = n;
                    float3 param_49 = bounced;
                    float3 param_50 = met.v;
                    float3 param_51 = 1.0f.xxx;
                    float param_52 = 1.0f;
                    float3 param_53 = met.f0;
                    float param_54 = roughness;
                    float param_55 = met.metallic;
                    float param_56 = 1.0f;
                    float3 param_57 = met.base;
                    bool param_58 = true;
                    float param_59 = r2;
                    float param_60 = lobe_mix;
                    float param_61 = met.cavity_factor;
                    bool param_62 = true;
                    float3 spec = light_compute_ex(param_48, param_49, param_50, param_51, param_52, param_53, param_54, param_55, param_56, param_57, param_58, param_59, param_60, param_61, param_62);
                    throughput *= (spec / pdf.xxx);
                    float3 param_63 = met._point;
                    float3 param_64 = met.face;
                    float3 param_65 = bounced;
                    origin = offset(param_63, param_64, param_65);
                }
                else
                {
                    if (!bssrdf_exit.hit)
                    {
                        break;
                    }
                    float3 param_66 = bssrdf_exit.normal;
                    basis(param_66, param_67, param_68);
                    float3 bt = param_67;
                    float3 bb = param_68;
                    float br = sqrt(u1);
                    float bturn = 6.283185482025146484375f * u2;
                    bounced = normalize(((bt * (br * cos(bturn))) + (bb * (br * sin(bturn)))) + (bssrdf_exit.normal * sqrt(max(0.0f, 1.0f - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0f)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0f - met.metallic)) / (1.0f - specular_share).xxx);
                    float3 param_69 = bssrdf_exit._point;
                    float3 param_70 = bssrdf_exit.face;
                    float3 param_71 = bounced;
                    origin = offset(param_69, param_70, param_71);
                }
            }
            else
            {
                if (pick < specular_share)
                {
                    uint param_72 = seed;
                    uint param_73 = counter;
                    float _4917 = next_random(param_72, param_73);
                    counter = param_73;
                    float alpha_pick_1 = (_4917 < lobe_mix) ? a2 : alpha;
                    float3 param_74 = n;
                    float3 param_75 = met.v;
                    float param_76 = alpha_pick_1;
                    float param_77 = u1;
                    float param_78 = u2;
                    float3 h_1 = sample_visible_normal(param_74, param_75, param_76, param_77, param_78);
                    bounced = (h_1 * (2.0f * dot(met.v, h_1))) - met.v;
                }
                else
                {
                    float3 param_79 = n;
                    basis(param_79, param_80, param_81);
                    float3 t = param_80;
                    float3 b = param_81;
                    float r = sqrt(u1);
                    float turn = 6.283185482025146484375f * u2;
                    bounced = normalize(((t * (r * cos(turn))) + (b * (r * sin(turn)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
                }
                float n_dot_l_1 = dot(n, bounced);
                bool _4989 = n_dot_l_1 <= 0.0f;
                bool _4998;
                if (!_4989)
                {
                    _4998 = dot(met.face, bounced) <= 0.0f;
                }
                else
                {
                    _4998 = _4989;
                }
                if (_4998)
                {
                    break;
                }
                float3 h_eval_1 = normalize(met.v + bounced);
                float n_dot_h_1 = clamp(dot(n, h_eval_1), 0.0f, 1.0f);
                float param_82 = n_dot_h_1;
                float param_83 = alpha;
                float param_84 = n_dot_v;
                float param_85 = alpha;
                float pdf1_1 = (ggx(param_82, param_83) * smith(param_84, param_85)) / (4.0f * n_dot_v);
                float param_86 = n_dot_h_1;
                float param_87 = a2;
                float param_88 = n_dot_v;
                float param_89 = a2;
                float pdf2_1 = (ggx(param_86, param_87) * smith(param_88, param_89)) / (4.0f * n_dot_v);
                float specular_pdf = lerp(pdf1_1, pdf2_1, lobe_mix);
                float pdf_1 = (specular_share * specular_pdf) + (((1.0f - specular_share) * n_dot_l_1) / 3.1415927410125732421875f);
                if (!(pdf_1 > 0.0f))
                {
                    break;
                }
                float3 param_90 = n;
                float3 param_91 = bounced;
                float3 param_92 = met.v;
                float3 param_93 = 1.0f.xxx;
                float param_94 = 1.0f;
                float3 param_95 = met.f0;
                float param_96 = roughness;
                float param_97 = met.metallic;
                float param_98 = 1.0f;
                float3 param_99 = met.base;
                bool param_100 = true;
                float param_101 = r2;
                float param_102 = lobe_mix;
                float param_103 = met.cavity_factor;
                bool param_104 = false;
                float3 reflected = light_compute_ex(param_90, param_91, param_92, param_93, param_94, param_95, param_96, param_97, param_98, param_99, param_100, param_101, param_102, param_103, param_104);
                throughput *= (reflected / pdf_1.xxx);
                float3 param_105 = met._point;
                float3 param_106 = met.face;
                float3 param_107 = bounced;
                origin = offset(param_105, param_106, param_107);
            }
        }
        else
        {
            if (is_skin_sss)
            {
                if (pick < specular_share)
                {
                    float3 param_108 = n;
                    float3 param_109 = met.v;
                    float param_110 = alpha;
                    float param_111 = u1;
                    float param_112 = u2;
                    float3 h_2 = sample_visible_normal(param_108, param_109, param_110, param_111, param_112);
                    bounced = (h_2 * (2.0f * dot(met.v, h_2))) - met.v;
                    float n_dot_l_2 = dot(n, bounced);
                    bool _5148 = n_dot_l_2 <= 0.0f;
                    bool _5157;
                    if (!_5148)
                    {
                        _5157 = dot(met.face, bounced) <= 0.0f;
                    }
                    else
                    {
                        _5157 = _5148;
                    }
                    if (_5157)
                    {
                        break;
                    }
                    float3 h_eval_2 = normalize(met.v + bounced);
                    float param_113 =)hlsl",
    R"hlsl( clamp(dot(n, h_eval_2), 0.0f, 1.0f);
                    float param_114 = alpha;
                    float param_115 = n_dot_v;
                    float param_116 = alpha;
                    float pdf_2 = ((specular_share * ggx(param_113, param_114)) * smith(param_115, param_116)) / (4.0f * n_dot_v);
                    if (!(pdf_2 > 0.0f))
                    {
                        break;
                    }
                    float3 param_117 = n;
                    float3 param_118 = bounced;
                    float3 param_119 = met.v;
                    float3 param_120 = 1.0f.xxx;
                    float param_121 = 1.0f;
                    float3 param_122 = met.f0;
                    float param_123 = roughness;
                    float param_124 = met.metallic;
                    float param_125 = 1.0f;
                    float3 param_126 = met.base;
                    bool param_127 = false;
                    float param_128 = 0.25f;
                    float param_129 = 0.85000002384185791015625f;
                    float param_130 = 1.0f;
                    bool param_131 = true;
                    float3 spec_1 = light_compute_ex(param_117, param_118, param_119, param_120, param_121, param_122, param_123, param_124, param_125, param_126, param_127, param_128, param_129, param_130, param_131);
                    throughput *= (spec_1 / pdf_2.xxx);
                    float3 param_132 = met._point;
                    float3 param_133 = met.face;
                    float3 param_134 = bounced;
                    origin = offset(param_132, param_133, param_134);
                }
                else
                {
                    if (!bssrdf_exit.hit)
                    {
                        break;
                    }
                    float3 param_135 = bssrdf_exit.normal;
                    basis(param_135, param_136, param_137);
                    float3 bt_1 = param_136;
                    float3 bb_1 = param_137;
                    float br_1 = sqrt(u1);
                    float bturn_1 = 6.283185482025146484375f * u2;
                    bounced = normalize(((bt_1 * (br_1 * cos(bturn_1))) + (bb_1 * (br_1 * sin(bturn_1)))) + (bssrdf_exit.normal * sqrt(max(0.0f, 1.0f - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0f)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0f - met.metallic)) / (1.0f - specular_share).xxx);
                    float3 param_138 = bssrdf_exit._point;
                    float3 param_139 = bssrdf_exit.face;
                    float3 param_140 = bounced;
                    origin = offset(param_138, param_139, param_140);
                }
            }
            else
            {
                if (pick < specular_share)
                {
                    float3 param_141 = n;
                    float3 param_142 = met.v;
                    float param_143 = alpha;
                    float param_144 = u1;
                    float param_145 = u2;
                    float3 h_3 = sample_visible_normal(param_141, param_142, param_143, param_144, param_145);
                    bounced = (h_3 * (2.0f * dot(met.v, h_3))) - met.v;
                }
                else
                {
                    float3 param_146 = n;
                    basis(param_146, param_147, param_148);
                    float3 t_1 = param_147;
                    float3 b_1 = param_148;
                    float r_1 = sqrt(u1);
                    float turn_1 = 6.283185482025146484375f * u2;
                    bounced = normalize(((t_1 * (r_1 * cos(turn_1))) + (b_1 * (r_1 * sin(turn_1)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
                }
                float n_dot_l_3 = dot(n, bounced);
                bool _5384 = n_dot_l_3 <= 0.0f;
                bool _5393;
                if (!_5384)
                {
                    _5393 = dot(met.face, bounced) <= 0.0f;
                }
                else
                {
                    _5393 = _5384;
                }
                if (_5393)
                {
                    break;
                }
                float3 h_4 = normalize(met.v + bounced);
                float param_149 = clamp(dot(n, h_4), 0.0f, 1.0f);
                float param_150 = alpha;
                float param_151 = n_dot_v;
                float param_152 = alpha;
                float specular_pdf_1 = (ggx(param_149, param_150) * smith(param_151, param_152)) / (4.0f * n_dot_v);
                float pdf_3 = (specular_share * specular_pdf_1) + (((1.0f - specular_share) * n_dot_l_3) / 3.1415927410125732421875f);
                if (!(pdf_3 > 0.0f))
                {
                    break;
                }
                float3 param_153 = n;
                float3 param_154 = bounced;
                float3 param_155 = met.v;
                float3 param_156 = 1.0f.xxx;
                float param_157 = 1.0f;
                float3 param_158 = met.f0;
                float param_159 = roughness;
                float param_160 = met.metallic;
                float param_161 = 1.0f;
                float3 param_162 = met.base;
                float3 reflected_1 = light_compute(param_153, param_154, param_155, param_156, param_157, param_158, param_159, param_160, param_161, param_162);
                throughput *= (reflected_1 / pdf_3.xxx);
                float3 param_163 = met._point;
                float3 param_164 = met.face;
                float3 param_165 = bounced;
                origin = offset(param_163, param_164, param_165);
            }
        }
        if ((bounce + 1u) >= 3u)
        {
            float keep = min(max(throughput.x, max(throughput.y, throughput.z)), 0.949999988079071044921875f);
            uint param_166 = seed;
            uint param_167 = counter;
            float _5494 = next_random(param_166, param_167);
            counter = param_167;
            if (!(_5494 < keep))
            {
                break;
            }
            throughput /= keep.xxx;
        }
        float3 param_168 = throughput;
        if (!finite(param_168))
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
    uint at = (pixel.y * _1178_size.x) + pixel.x;
    float4 sum = _5536.Load<float4>(at * 16 + 0);
    for (uint s = _1178_paths.x; s < (_1178_paths.x + _1178_paths.y); s++)
    {
        uint param = pixel.x;
        uint _5560 = mix_bits(param);
        uint param_1 = _5560 ^ pixel.y;
        uint _5565 = mix_bits(param_1);
        uint param_2 = _5565 ^ s;
        uint _5569 = mix_bits(param_2);
        uint seed = _5569;
        uint counter = 0u;
        uint param_3 = seed;
        uint param_4 = counter;
        float _5576 = next_random(param_3, param_4);
        counter = param_4;
        float jx = _5576;
        uint param_5 = seed;
        uint param_6 = counter;
        float _5583 = next_random(param_5, param_6);
        counter = param_6;
        float jy = _5583;
        float param_7 = float(pixel.x) + jx;
        float param_8 = float(pixel.y) + jy;
        uint param_9 = seed;
        uint param_10 = counter;
        float4 _5602 = trace_path(param_7, param_8, param_9, param_10);
        counter = param_10;
        float4 light = _5602;
        for (uint c = 0u; c < 3u; c++)
        {
            bool _5616 = !isnan(light[c]);
            bool _5624;
            if (_5616)
            {
                _5624 = !isinf(light[c]);
            }
            else
            {
                _5624 = _5616;
            }
            if (_5624)
            {
                sum[c] += light[c];
            }
        }
        sum.w += light.w;
    }
    _5536.Store<float4>(at * 1)hlsl",
    R"hlsl(6 + 0, sum);
}

void comp_main()
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _5657 = pixel.x >= _1178_size.x;
    bool _5666;
    if (!_5657)
    {
        _5666 = pixel.y >= _1178_size.y;
    }
    else
    {
        _5666 = _5657;
    }
    if (_5666)
    {
        return;
    }
    if (_5671)
    {
        uint2 param = pixel;
        float4 _5680 = reflections(param);
        reflection_image[int2(pixel)] = _5680;
    }
    else
    {
        if (_5682)
        {
            uint2 param_1 = pixel;
            float3 _5690 = traced_light(param_1);
            gi_traced[int2(pixel)] = float4(_5690, 1.0f);
        }
        else
        {
            if (_5696)
            {
                uint2 param_2 = pixel;
                gi_image[int2(pixel)] = float4(smoothed_light(param_2), 1.0f);
            }
            else
            {
                if (_5711)
                {
                    uint2 param_3 = pixel;
                    trace_paths(param_3);
                }
                else
                {
                    uint at = (pixel.y * _1178_size.x) + pixel.x;
                    float4 sum = _5536.Load<float4>(at * 16 + 0);
                    float3 seen = background.Load(int3(int2(pixel), 0)).xyz;
                    float share = 1.0f / float(_1178_paths.x + _1178_paths.y);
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

inline constexpr std::uint64_t kRayLightHlslFrom = 0x2b94a7b1305cdb2cULL;

}
