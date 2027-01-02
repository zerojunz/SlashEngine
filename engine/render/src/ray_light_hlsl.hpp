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
static const bool _5170 = (kPass == 0u);
static const bool _5181 = (kPass == 1u);
static const bool _5195 = (kPass == 2u);
static const bool _5210 = (kPass == 3u);
static const uint3 gl_WorkGroupSize = uint3(8u, 8u, 1u);

static const float _3835[3] = { 0.5f, 0.25f, 0.25f };

ByteAddressBuffer meshes[] : register(t71, space0);
ByteAddressBuffer _903 : register(t3, space0);
cbuffer Frame : register(b0, space0)
{
    row_major float4x4 _1078_to_world : packoffset(c0);
    float4 _1078_view_rows[3] : packoffset(c4);
    uint4 _1078_size : packoffset(c7);
    float4 _1078_ambient : packoffset(c8);
    float4 _1078_sky_rows[3] : packoffset(c9);
    uint4 _1078_gi : packoffset(c12);
    uint4 _1078_paths : packoffset(c13);
};

ByteAddressBuffer _1473 : register(t4, space0);
RWByteAddressBuffer _5035 : register(u3, space0);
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
    float2 ndc = float2((((float(pixel.x) + 0.5f) / float(_1078_size.x)) * 2.0f) - 1.0f, 1.0f - (((float(pixel.y) + 0.5f) / float(_1078_size.y)) * 2.0f));
    float4 clip = mul(float4(ndc, depth, 1.0f), _1078_to_world);
    float3 world = clip.xyz / clip.w.xxx;
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1078_to_world);
    near = near_clip.xyz / near_clip.w.xxx;
    float3 seen = float3(dot(_1078_view_rows[0].xyz, world) + _1078_view_rows[0].w, dot(_1078_view_rows[1].xyz, world) + _1078_view_rows[1].w, dot(_1078_view_rows[2].xyz, world) + _1078_view_rows[2].w);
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
    normal = ((_1078_view_rows[0].xyz * (facing.x / normal_size)) + (_1078_view_rows[1].xyz * (facing.y / normal_size))) + (_1078_view_rows[2].xyz * (facing.z / normal_size));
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
    float3 _399;
    if (lensq > 0.0f)
    {
        _399 = float3(-vh.y, vh.x, 0.0f) / sqrt(lensq).xxx;
    }
    else
    {
        _399 = float3(1.0f, 0.0f, 0.0f);
    }
    float3 t1 = _399;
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
    uint _543 = address.x;
    return meshes[NonUniformResourceIndex(_543)].Load<uint>(at * 4 + 0);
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
    float3)hlsl",
    R"hlsl( places[3];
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
    uint _857 = index;
    return textures[NonUniformResourceIndex(_857)].SampleLevel(_textures_sampler[NonUniformResourceIndex(_857)], uv, 0.0f);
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
    int _892 = query_2.CandidateInstanceID();
    uint index = uint(_892);
    int _895 = query_2.CandidatePrimitiveIndex();
    uint primitive = uint(_895);
    Draw _907;
    _907.albedo = _903.Load<float4>(index * 256 + 0);
    _907.emission = _903.Load<float4>(index * 256 + 16);
    _907.surface = _903.Load<float4>(index * 256 + 32);
    _907.metallic_channel = _903.Load<float4>(index * 256 + 48);
    _907.roughness_channel = _903.Load<float4>(index * 256 + 64);
    _907.options = _903.Load<uint4>(index * 256 + 80);
    [unroll]
    for (int _6ident = 0; _6ident < 3; _6ident++)
    {
        _907.normal_rows[_6ident] = _903.Load<float4>(_6ident * 16 + index * 256 + 96);
    }
    _907.uv1 = _903.Load<float4>(index * 256 + 144);
    _907.buffers = _903.Load<uint4>(index * 256 + 160);
    _907.textures = _903.Load<uint4>(index * 256 + 176);
    _907.more = _903.Load<uint4>(index * 256 + 192);
    _907.look = _903.Load<float4>(index * 256 + 208);
    _907.look_detail = _903.Load<float4>(index * 256 + 224);
    _907.skin_textures = _903.Load<uint4>(index * 256 + 240);
    Draw _908;
    _908.albedo = _907.albedo;
    _908.emission = _907.emission;
    _908.surface = _907.surface;
    _908.metallic_channel = _907.metallic_channel;
    _908.roughness_channel = _907.roughness_channel;
    _908.options = _907.options;
    _908.normal_rows[0] = _907.normal_rows[0];
    _908.normal_rows[1] = _907.normal_rows[1];
    _908.normal_rows[2] = _907.normal_rows[2];
    _908.uv1 = _907.uv1;
    _908.buffers = _907.buffers;
    _908.textures = _907.textures;
    _908.more = _907.more;
    _908.look = _907.look;
    _908.look_detail = _907.look_detail;
    _908.skin_textures = _907.skin_textures;
    Draw draw = _908;
    uint cull = draw.more.y;
    uint flags = draw.options.x;
    bool tested = (flags & 68u) != 0u;
    if ((cull == 2u) && (!tested))
    {
        return true;
    }
    float2 _931 = query_2.CandidateTriangleBarycentrics();
    float4x3 _932 = query_2.CandidateObjectToWorld4x3();
    Draw param = draw;
    uint param_1 = primitive;
    float2 param_2 = _931;
    float4x3 param_3 = _932;
    Pixel pixel = pixel_at(param, param_1, param_2, param_3);
    bool front = dot(direction, pixel.face) > 0.0f;
    bool _950 = (cull == 0u) && (!front);
    bool _958;
    if (!_950)
    {
        _958 = (cull == 1u) && front;
    }
    else
    {
        _958 = _950;
    }
    if (_958)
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
    bool _987 = alpha >= 1.0f;
    bool _1006;
    if (!_987)
    {
        uint param_6 = primitive;
        uint _995 = mix_bits(param_6);
        uint param_7 = index ^ _995;
        uint _998 = mix_bits(param_7);
        uint param_8 = seed ^ _998;
        uint _1001 = mix_bits(param_8);
        uint param_9 = _1001;
        _1006 = unit_of(param_9) < alpha;
    }
    else
    {
        _1006 = _987;
    }
    return _1006;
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
    bool _1924;
    if (skin_look)
    {
        _1924 = (flags & 262144u) != 0u;
    }
    else
    {
        _1924 = skin_look;
    }
    bool _1931;
    if (_1924)
    {
        _1931 = draw.look_detail.x > 0.0f;
    }
    else
    {
        _1931 = _1924;
    }
    if (_1931)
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
            float3 _1970 = mapped;
            float2 _1974 = (_1970.xy * 2.0f) - 1.0f.xx;
            mapped.x = _1974.x;
            mapped.y = _1974.y;
            mapped.z = sqrt(max(0.0f, 1.0f - dot(mapped.xy, mapped.xy)));
            base_ts = normalize(lerp(base_ts, mapped, draw.surface.w.xxx));
        }
        uint param_2 = draw.skin_textures.z;
        float2 param_3 = pixel.uv * draw.look_detail.y;
        float3 dn = texel(param_2, param_3).xyz;
        float3 _2008 = dn;
        float2 _2012 = (_2008.xy * 2.0f) - 1.0f.xx;
        dn.x = _2012.x;
        dn.y = _2012.y;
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
        float3 _2103 = mapped_1;
        float2 _2107 = (_2103.xy * 2.0f) - 1.0f.xx;
        mapped_1.x = _2107.x;
        mapped_1.y = _2107.y;
        mapped_1.z = sqrt(max(0.0f, 1.0f - dot(mapped_1.xy, mapped_1.xy)));
  )hlsl",
    R"hlsl(      float3 bent = ((pixel.tangent * mapped_1.x) + (pixel.binormal * mapped_1.y)) + (normal * mapped_1.z);
        return normalize(lerp(normal, bent, draw.surface.w.xxx));
    }
    return normalize(normal);
}

float power(float x, float y)
{
    float _524;
    if (x > 0.0f)
    {
        _524 = exp(y * log(x));
    }
    else
    {
        _524 = 0.0f;
    }
    return _524;
}

float3 offset(float3 _point, float3 face, float3 direction)
{
    float size = max(1.0f, max(abs(_point.x), max(abs(_point.y), abs(_point.z))));
    float amount = 9.9999997473787516355514526367188e-05f * size;
    float _1061;
    if (dot(face, direction) >= 0.0f)
    {
        _1061 = amount;
    }
    else
    {
        _1061 = -amount;
    }
    return _point + (face * _1061);
}

bool blocked(float3 origin, float3 direction, float _distance, uint caster_mask)
{
    RayQuery<RAY_FLAG_NONE> query;
    RayDesc _7ident = {origin, 0.0f, direction, _distance};
    query.TraceRayInline(scene, 4u, 2u, _7ident);
    for (;;)
    {
        bool _1022 = query.Proceed();
        if (_1022)
        {
            int _1024 = query.CandidateInstanceID();
            uint index = uint(_1024);
            if ((_903.Load<uint>(index * 256 + 88) & caster_mask) != 0u)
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
    uint _1034 = query.CommittedStatus();
    return _1034 != 0u;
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
    for (uint k = 0u; k < _1078_size.w; k++)
    {
        Light _1477;
        _1477.position = _1473.Load<float4>(k * 96 + 0);
        _1477.direction = _1473.Load<float4>(k * 96 + 16);
        _1477.color = _1473.Load<float4>(k * 96 + 32);
        _1477.params = _1473.Load<float4>(k * 96 + 48);
        _1477.masks = _1473.Load<uint4>(k * 96 + 64);
        _1477.shadow = _1473.Load<float4>(k * 96 + 80);
        Light _1478;
        _1478.position = _1477.position;
        _1478.direction = _1477.direction;
        _1478.color = _1477.color;
        _1478.params = _1477.params;
        _1478.masks = _1477.masks;
        _1478.shadow = _1477.shadow;
        Light light = _1478;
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
        bool _1598 = light.masks.z != 0u;
        bool _1604;
        if (_1598)
        {
            _1604 = light.shadow.x > 0.0f;
        }
        else
        {
            _1604 = _1598;
        }
        if (_1604)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1624 = blocked(param_7, param_8, param_9, param_10);
  )hlsl",
    R"hlsl(          if (_1624)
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
        bool _2185 = query_1.Proceed();
        if (_2185)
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
    uint _2193 = query_1.CommittedStatus();
    if (_2193 == 0u)
    {
        return met;
    }
    met.hit = true;
    int _2201 = query_1.CommittedInstanceID();
    uint index = uint(_2201);
    met.draw_index = index;
    Draw _2208;
    _2208.albedo = _903.Load<float4>(index * 256 + 0);
    _2208.emission = _903.Load<float4>(index * 256 + 16);
    _2208.surface = _903.Load<float4>(index * 256 + 32);
    _2208.metallic_channel = _903.Load<float4>(index * 256 + 48);
    _2208.roughness_channel = _903.Load<float4>(index * 256 + 64);
    _2208.options = _903.Load<uint4>(index * 256 + 80);
    [unroll]
    for (int _9ident = 0; _9ident < 3; _9ident++)
    {
        _2208.normal_rows[_9ident] = _903.Load<float4>(_9ident * 16 + index * 256 + 96);
    }
    _2208.uv1 = _903.Load<float4>(index * 256 + 144);
    _2208.buffers = _903.Load<uint4>(index * 256 + 160);
    _2208.textures = _903.Load<uint4>(index * 256 + 176);
    _2208.more = _903.Load<uint4>(index * 256 + 192);
    _2208.look = _903.Load<float4>(index * 256 + 208);
    _2208.look_detail = _903.Load<float4>(index * 256 + 224);
    _2208.skin_textures = _903.Load<uint4>(index * 256 + 240);
    Draw _2209;
    _2209.albedo = _2208.albedo;
    _2209.emission = _2208.emission;
    _2209.surface = _2208.surface;
    _2209.metallic_channel = _2208.metallic_channel;
    _2209.roughness_channel = _2208.roughness_channel;
    _2209.options = _2208.options;
    _2209.normal_rows[0] = _2208.normal_rows[0];
    _2209.normal_rows[1] = _2208.normal_rows[1];
    _2209.normal_rows[2] = _2208.normal_rows[2];
    _2209.uv1 = _2208.uv1;
    _2209.buffers = _2208.buffers;
    _2209.textures = _2208.textures;
    _2209.more = _2208.more;
    _2209.look = _2208.look;
    _2209.look_detail = _2208.look_detail;
    _2209.skin_textures = _2208.skin_textures;
    Draw draw = _2209;
    int _2211 = query_1.CommittedPrimitiveIndex();
    float2 _2213 = query_1.CommittedTriangleBarycentrics();
    float4x3 _2214 = query_1.CommittedObjectToWorld4x3();
    Draw param_2 = draw;
    uint param_3 = uint(_2211);
    float2 param_4 = _2213;
    float4x3 param_5 = _2214;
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
    bool _2316 = draw.look.x > 0.5f;
    bool _2323;
    if (_2316)
    {
        _2323 = draw.look.x < 1.5f;
    }
    else
    {
        _2323 = _2316;
    }
    bool is_skin = _2323;
    met.skin_look = is_skin;
    met.skin_roughness_2 = draw.look.y;
    met.skin_lobe_mix = draw.look.z;
    if (is_skin)
    {
        float _2340;
        if ((flags & 131072u) != 0u)
        {
            uint param_17 = draw.skin_textures.y;
            float2 param_18 = pixel.uv;
            _2340 = texel(param_17, param_18).x;
        }
        else
        {
            _2340 = 1.0f;
        }
        float cavity = _2340;
        met.cavity_factor = 1.0f - (draw.look.w * (1.0f - cavity));
        float _2365;
        if ((flags & 65536u) != 0u)
        {
            uint param_19 = draw.skin_textures.x;
            float2 param_20 = pixel.uv;
            _2365 = texel(param_19, param_20).x;
        }
        else
        {
            _2365 = 1.0f;
        }
        float scatter_scale = _2365;
        bool _2380 = draw.skin_textures.w != 0u;
        bool _2386;
        if (_2380)
        {
            _2386 = draw.look_detail.w > 0.0f;
        }
        else
        {
            _2386 = _2380;
        }
        if (_2386)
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
  )hlsl",
    R"hlsl(  met.normal = normal;
    met._point = pixel.world;
    float specular = draw.surface.z;
    float _2508;
    if (is_skin)
    {
        _2508 = 0.0280000008642673492431640625f;
    }
    else
    {
        _2508 = (0.1599999964237213134765625f * specular) * specular;
    }
    float dielectric = _2508;
    met.f0 = dielectric.xxx + ((met.base - dielectric.xxx) * met.metallic);
    bool _2534 = separate_sss && is_skin;
    bool _2540;
    if (_2534)
    {
        _2540 = met.scatter_distance_m > 0.0f;
    }
    else
    {
        _2540 = _2534;
    }
    bool _2546;
    if (_2540)
    {
        _2546 = met.metallic < 1.0f;
    }
    else
    {
        _2546 = _2540;
    }
    bool sss_active = _2546;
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
    float3 _2588 = direct_light(param_32, param_33, param_34, param_35, param_36, param_37, param_38, param_39, param_40, param_41, param_42, param_43, param_44, param_45, param_46);
    counter = param_46;
    met.direct = _2588;
    return met;
}

float3 environment(float3 direction)
{
    if (_1078_ambient.w == 0.0f)
    {
        return _1078_ambient.xyz;
    }
    float3 turned = float3(dot(_1078_sky_rows[0].xyz, direction), dot(_1078_sky_rows[1].xyz, direction), dot(_1078_sky_rows[2].xyz, direction));
    float3 param = environment_map.SampleLevel(_environment_map_sampler, turned, 0.0f).xyz;
    float3 sky = srgb_to_linear(param) * _1078_sky_rows[0].w;
    return lerp(_1078_ambient.xyz, sky, _1078_sky_rows[1].w.xxx);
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
    Met _2606 = meet(param, param_1, param_2, param_3, param_4, param_5);
    counter = param_5;
    Met met = _2606;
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
    bool _2843 = !(roughness < 0.699999988079071044921875f);
    float3 origin;
    float3 normal;
    float3 near;
    bool _2860;
    if (!_2843)
    {
        uint2 param = pixel;
        float3 param_1;
        float3 param_2;
        float3 param_3;
        bool _2855 = surface_at(param, param_1, param_2, param_3);
        origin = param_1;
        normal = param_2;
        near = param_3;
        _2860 = !_2855;
    }
    else
    {
        _2860 = _2843;
    }
    if (_2860)
    {
        return 0.0f.xxxx;
    }
    float3 view = normalize(near - origin);
    uint at = (pixel.y * _1078_size.x) + pixel.x;
    uint param_4 = 176u;
    uint _2882 = mix_bits(param_4);
    uint param_5 = at ^ _2882;
    uint _2885 = mix_bits(param_5);
    uint seed = _2885;
    float rough = max(roughness, 0.02999999932944774627685546875f);
    float3 sum = 0.0f.xxx;
    uint met = 0u;
    for (uint s = 0u; s < _1078_size.z; s++)
    {
        uint param_6 = seed;
        float u = frac(unit_of(param_6) + (float(s) * 0.75487768650054931640625f));
        uint param_7 = seed;
        uint _2915 = mix_bits(param_7);
        uint param_8 = _2915;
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
        uint _2961 = mix_bits(param_14);
        uint param_15 = at ^ _2961;
        uint _2964 = mix_bits(param_15);
        float3 param_16 = origin;
        float3 param_17 = way;
        uint param_18 = _2964;
        float4 _2970 = reflection(param_16, param_17, param_18);
        float4 light = _2970;
        if (light.w > 0.0f)
        {
            sum += light.xyz;
            met++;
        }
    }
    float share = 1.0f / float(_1078_size.z);
    return float4(sum * share, float(met) * share);
}

float3 traced_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3010 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3010)
    {
        return 0.0f.xxx;
    }
    uint at = (pixel.y * _1078_size.x) + pixel.x;
    uint param_4 = 192u;
    uint _3031 = mix_bits(param_4);
    uint param_5 = at ^ _3031;
    uint _3034 = mix_bits(param_5);
    uint seed = _3034;
    float3 param_6 = normal;
    float3 param_7;
    float3 param_8;
    basis(param_6, param_7, param_8);
    float3 t = param_7;
    float3 b = param_8;
    float3 sum = 0.0f.xxx;
    float3 _3122;
    for (uint s = 0u; s < _1078_gi.x; s++)
    {
        uint param_9 = seed;
        float u = frac(unit_of(param_9) + (float(s) * 0.75487768650054931640625f));
        uint param_10 = seed;
        uint _3067 = mix_bits(param_10);
        uint param_11 = _3067;
        float v = frac(unit_of(param_11) + (float(s) * 0.56984031200408935546875f));
        float reach = sqrt(u);
        float turn = 6.283185482025146484375f * v;
        float3 way = normalize(((t * (reach * cos(turn))) + (b * (reach * sin(turn)))) + (normal * sqrt(max(0.0f, 1.0f - u))));
        uint param_12 = 12582912u ^ s;
        uint _3109 = mix_bits(param_12);
        uint param_13 = at ^ _3109;
        uint _3112 = mix_bits(param_13);
        float3 param_14 = origin;
        float3 param_15 = way;
        uint param_16 = _3112;
        float4 _3118 = reflection(param_14, param_15, param_16);
        float4 light = _3118;
        if (light.w > 0.0f)
        {
            _3122 = light.xyz;
        }
        else
        {
            float3 param_17 = way;
            _3122 = environment(param_17);
        }
        sum += _3122;
    }
    return sum / float(_1078_gi.x).xxx;
}

float3 smoothed_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3152 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3152)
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
            bool _3199 = other.x < 0;
            bool _3206;
            if (!_3199)
            {
                _3206 = other.y < 0;
            }
            else
            {
                _3206 = _3199;
            }
            bool _3216;
            if (!_3206)
            {
  )hlsl",
    R"hlsl(              _3216 = other.x >= int(_1078_size.x);
            }
            else
            {
                _3216 = _3206;
            }
            bool _3226;
            if (!_3216)
            {
                _3226 = other.y >= int(_1078_size.y);
            }
            else
            {
                _3226 = _3216;
            }
            if (_3226)
            {
                continue;
            }
            uint2 param_4 = uint2(other);
            bool _3239 = surface_at(param_4, param_5, param_6, param_7);
            float3 other_origin = param_5;
            float3 other_normal = param_6;
            float3 other_near = param_7;
            if (!_3239)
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
    uint _3308 = mix_bits(param);
    uint param_1 = seed ^ _3308;
    uint _3311 = mix_bits(param_1);
    uint bits = _3311;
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
    float _3394 = next_random(param, param_1);
    counter = param_1;
    float u_ch = _3394;
    float _3400;
    if (u_ch < 0.3333333432674407958984375f)
    {
        _3400 = d_rgb.x;
    }
    else
    {
        float _3409;
        if (u_ch < 0.666666686534881591796875f)
        {
            _3409 = d_rgb.y;
        }
        else
        {
            _3409 = d_rgb.z;
        }
        _3400 = _3409;
    }
    float d_ch = _3400;
    uint param_2 = seed;
    uint param_3 = counter;
    float _3424 = next_random(param_2, param_3);
    counter = param_3;
    float u_mix = _3424;
    uint param_4 = seed;
    uint param_5 = counter;
    float _3431 = next_random(param_4, param_5);
    counter = param_5;
    float u_r = max(_3431, 1.0000000116860974230803549289703e-07f);
    uint param_6 = seed;
    uint param_7 = counter;
    float _3440 = next_random(param_6, param_7);
    counter = param_7;
    float u_phi = _3440;
    uint param_8 = seed;
    uint param_9 = counter;
    float _3447 = next_random(param_8, param_9);
    counter = param_9;
    float u_axis = _3447;
    uint param_10 = counter;
    uint _3453 = mix_bits(param_10);
    uint param_11 = seed ^ _3453;
    uint _3456 = mix_bits(param_11);
    uint probe_seed = _3456;
    counter++;
    if (!(d_ch > 0.0f))
    {
        return exit_out;
    }
    float r_max = 19.8602237701416015625f * d_ch;
    float _3473;
    if (u_mix < 0.25f)
    {
        _3473 = (-d_ch) * log(u_r);
    }
    else
    {
        _3473 = ((-3.0f) * d_ch) * log(u_r);
    }
    float r = _3473;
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
    Draw _3580;
    _3580.albedo = _903.Load<float4>(target_draw * 256 + 0);
    _3580.emission = _903.Load<float4>(target_draw * 256 + 16);
    _3580.surface = _903.Load<float4>(target_draw * 256 + 32);
    _3580.metallic_channel = _903.Load<float4>(target_draw * 256 + 48);
    _3580.roughness_channel = _903.Load<float4>(target_draw * 256 + 64);
    _3580.options = _903.Load<uint4>(target_draw * 256 + 80);
    [unroll]
    for (int _10ident = 0; _10ident < 3; _10ident++)
    {
        _3580.normal_rows[_10ident] = _903.Load<float4>(_10ident * 16 + target_draw * 256 + 96);
    }
    _3580.uv1 = _903.Load<float4>(target_draw * 256 + 144);
    _3580.buffers = _903.Load<uint4>(target_draw * 256 + 160);
    _3580.textures = _903.Load<uint4>(target_draw * 256 + 176);
    _3580.more = _903.Load<uint4>(target_draw * 256 + 192);
    _3580.look = _903.Load<float4>(target_draw * 256 + 208);
    _3580.look_detail = _903.Load<float4>(target_draw * 256 + 224);
    _3580.skin_textures = _903.Load<uint4>(target_draw * 256 + 240);
    Draw _3581;
    _3581.albedo = _3580.albedo;
    _3581.emission = _3580.emission;
    _3581.surface = _3580.surface;
    _3581.metallic_channel = _3580.metallic_channel;
    _3581.roughness_channel = _3580.roughness_channel;
    _3581.options = _3580.options;
    _3581.normal_rows[0] = _3580.normal_rows[0];
    _3581.normal_rows[1] = _3580.normal_rows[1];
    _3581.normal_rows[2] = _3580.normal_rows[2];
    _3581.uv1 = _3580.uv1;
    _3581.buffers = _3580.buffers;
    _3581.textures = _3580.textures;
    _3581.more = _3580.more;
    _3581.look = _3580.look;
    _3581.look_detail = _3580.look_detail;
    _3581.skin_textures = _3580.skin_textures;
    Draw draw = _3581;
    uint flags = draw.options.x;
    bool alpha_tested = (flags & 68u) != 0u;
    uint hit_count = 0u;
    uint chosen_prim = 0u;
    float2 chosen_bary = 0.0f.xx;
    float4x3 chosen_xform = float4x3(float3(1.0f, 0.0f, 0.0f), float3(0.0f, 1.0f, 0.0f), float3(0.0f, 0.0f, 1.0f), 0.0f.xxx);
    RayDesc _11ident = {probe_origin, 0.0f, probe_dir, probe_len};
    probe.TraceRayInline(scene, 2u, 1u, _11ident);
    for (;;)
    {
        bool _3605 = probe.Proceed();
        if (_3605)
        {
            int _3607 = probe.CandidateInstanceID();
            uint cand_idx = uint(_3607);
            if (cand_idx != target_draw)
            {
                continue;
            }
            float _3616 = probe.CandidateTriangleRayT();
            float cand_t = _3616;
            if (!((cand_t > 0.0f) && (cand_t < probe_len)))
            {
                continue;
            }
            int _3628 = probe.CandidatePrimitiveIndex();
            uint cand_prim = uint(_3628);
            float2 _3631 = probe.CandidateTriangleBarycentrics();
            float2 cand_bary = _3631;
            float4x3 _3633 = probe.CandidateObjectToWorld4x3();
            float4x3 cand_xform = _3633;
            if (alpha_tested)
            {
                Draw param_15 = draw;
                uint param_16 = cand_prim;
                float2 param_17 = cand_bary;
                float4x3 param_18 )hlsl",
    R"hlsl(= cand_xform;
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
                    bool _3669 = cand_alpha < 1.0f;
                    bool _3683;
                    if (_3669)
                    {
                        uint param_21 = cand_prim;
                        uint _3675 = mix_bits(param_21);
                        uint param_22 = probe_seed ^ _3675;
                        uint _3678 = mix_bits(param_22);
                        uint param_23 = _3678;
                        _3683 = unit_of(param_23) >= cand_alpha;
                    }
                    else
                    {
                        _3683 = _3669;
                    }
                    if (_3683)
                    {
                        continue;
                    }
                }
            }
            hit_count++;
            uint param_24 = hit_count;
            uint _3693 = mix_bits(param_24);
            uint param_25 = probe_seed ^ _3693;
            uint _3696 = mix_bits(param_25);
            uint param_26 = _3696;
            float u_res = unit_of(param_26);
            bool _3700 = hit_count == 1u;
            bool _3709;
            if (!_3700)
            {
                _3709 = (u_res * float(hit_count)) < 1.0f;
            }
            else
            {
                _3709 = _3700;
            }
            if (_3709)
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
    float3 _3831[3] = { n_frame, t, b };
    float3 axes[3] = _3831;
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
        pdf_mis += ((_3835[a] * proj_n) * ch_pdf);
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
    for (uint k = 0u; k < _1078_size.w; k++)
    {
        Light _1692;
        _1692.position = _1473.Load<float4>(k * 96 + 0);
        _1692.direction = _1473.Load<float4>(k * 96 + 16);
        _1692.color = _1473.Load<float4>(k * 96 + 32);
        _1692.params = _1473.Load<float4>(k * 96 + 48);
        _1692.masks = _1473.Load<uint4>(k * 96 + 64);
        _1692.shadow = _1473.Load<float4>(k * 96 + 80);
        Light _1693;
        _1693.position = _1692.position;
        _1693.direction = _1692.direction;
        _1693.color = _1692.color;
        _1693.params = _1692.params;
        _1693.masks = _1692.masks;
        _1693.shadow = _1692.shadow;
        Light light = _1693;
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
        bool _1813 = light.masks.z != 0u;
        bool _1819;
        if)hlsl",
    R"hlsl( (_1813)
        {
            _1819 = light.shadow.x > 0.0f;
        }
        else
        {
            _1819 = _1813;
        }
        if (_1819)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1839 = blocked(param_7, param_8, param_9, param_10);
            if (_1839)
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
    bool _3364 = !any(isnan(v));
    bool _3371;
    if (_3364)
    {
        _3371 = !any(isinf(v));
    }
    else
    {
        _3371 = _3364;
    }
    return _3371;
}

float4 trace_path(float x, float y, uint seed, inout uint counter)
{
    float2 ndc = float2(((x / float(_1078_size.x)) * 2.0f) - 1.0f, 1.0f - ((y / float(_1078_size.y)) * 2.0f));
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1078_to_world);
    float4 far_clip = mul(float4(ndc, 0.0f, 1.0f), _1078_to_world);
    float3 origin = near_clip.xyz / near_clip.w.xxx;
    float3 direction = (far_clip.xyz / far_clip.w.xxx) - origin;
    float limit = length(direction);
    bool _4035 = !(limit > 0.0f);
    bool _4041;
    if (!_4035)
    {
        _4041 = isinf(limit);
    }
    else
    {
        _4041 = _4035;
    }
    bool _4047;
    if (!_4041)
    {
        _4047 = isnan(limit);
    }
    else
    {
        _4047 = _4041;
    }
    if (_4047)
    {
        float4 half_clip = mul(float4(ndc, 0.5f, 1.0f), _1078_to_world);
        direction = (half_clip.xyz / half_clip.w.xxx) - origin;
        limit = 3.4028234663852885981170418348452e+38f;
    }
    direction = normalize(direction);
    float3 light = 0.0f.xxx;
    float3 throughput = 1.0f.xxx;
    BssrdfExit bssrdf_exit;
    float3 bounced;
    float3 param_62;
    float3 param_63;
    float3 param_75;
    float3 param_76;
    float3 param_109;
    float3 param_110;
    uint bounce = 0u;
    for (;;)
    {
        uint param = counter;
        uint _4080 = mix_bits(param);
        uint param_1 = seed ^ _4080;
        uint _4083 = mix_bits(param_1);
        uint trace_seed = _4083;
        counter++;
        float3 param_2 = origin;
        float3 param_3 = direction;
        float param_4 = limit;
        uint param_5 = trace_seed;
        bool param_6 = true;
        uint param_7 = counter;
        Met _4098 = meet(param_2, param_3, param_4, param_5, param_6, param_7);
        counter = param_7;
        Met met = _4098;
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
        bool _4151;
        if (met.skin_look)
        {
            _4151 = met.scatter_distance_m > 0.0f;
        }
        else
        {
            _4151 = met.skin_look;
        }
        bool _4157;
        if (_4151)
        {
            _4157 = met.metallic < 1.0f;
        }
        else
        {
            _4157 = _4151;
        }
        bool is_skin_sss = _4157;
        bssrdf_exit.hit = false;
        if (is_skin_sss)
        {
            uint param_9 = met.draw_index;
            float param_10 = met.scatter_distance_m;
            float3 param_11 = met._point;
            float3 param_12 = met.face;
            float3 param_13 = origin;
            uint param_14 = seed;
            uint param_15 = counter;
            BssrdfExit _4181 = sample_skin_bssrdf(param_9, param_10, param_11, param_12, param_13, param_14, param_15);
            counter = param_15;
            bssrdf_exit = _4181;
            if (bssrdf_exit.hit)
            {
                uint param_16 = _903.Load<uint>(met.draw_index * 256 + 88);
                float3 param_17 = bssrdf_exit._point;
                float3 param_18 = bssrdf_exit.face;
                float3 param_19 = bssrdf_exit.normal;
                uint param_20 = counter;
                float3 _4204 = direct_diffuse_light(param_16, param_17, param_18, param_19, param_20);
                counter = param_20;
                float3 diff_light = _4204;
                light += ((((throughput * bssrdf_exit.weight) * bssrdf_exit.base) * (1.0f - bssrdf_exit.metallic)) * diff_light);
            }
        }
        if (bounce >= _1078_paths.z)
        {
            break;
        }
        float3 n = met.normal;
        float roughness = max(met.roughness, 0.02999999932944774627685546875f);
        float alpha = roughness * roughness;
        float n_dot_v = max(dot(n, met.v), 9.9999997473787516355514526367188e-05f);
        float diffuse_weight = (1.0f - met.metallic) * dot(met.base, float3(0.2125999927520751953125f, 0.715200006961822509765625f, 0.072200000286102294921875f));
        float param_21 = n_dot_v;
        float fresnel = schlick_fresnel(param_21);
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
        bool _4312 = diffuse_weight > 0.0f;
        bool _4321;
        if (_4312)
        {
            _4321 = (!met.skin_look) || (specular_weight > 0.0f);
        }
        else
        {
            _4321 = _4312;
        }
        if (_4321)
        {
            specular_share = clamp(specular_share, 0.100000001490116119384765625f, 0.89999997615814208984375f);
        }
        uint param_22 = seed;
        uint param_23 = counter;
        float _4333 = next_random(param_22, param_23);
        counter = param_23;
        float pick = _4333;
        uint param_24 = seed;
        uint param_25 = counter;
        float _4340 = next_random(param_24, param_25);
        counter = param_25;
        float u1 = _4340;
        uint param_26 = seed;
        uint param_27 = counter;
        float _4347 = next_random(param_26, param_27);
        counter = param_27;
        float u2 = _4347;
        if (met.skin_look)
        {
            float r2 =)hlsl",
    R"hlsl( max(met.skin_roughness_2, 0.02999999932944774627685546875f);
            float a2 = r2 * r2;
            float lobe_mix = clamp(met.skin_lobe_mix, 0.0f, 1.0f);
            if (is_skin_sss)
            {
                if (pick < specular_share)
                {
                    uint param_28 = seed;
                    uint param_29 = counter;
                    float _4378 = next_random(param_28, param_29);
                    counter = param_29;
                    float alpha_pick = (_4378 < lobe_mix) ? a2 : alpha;
                    float3 param_30 = n;
                    float3 param_31 = met.v;
                    float param_32 = alpha_pick;
                    float param_33 = u1;
                    float param_34 = u2;
                    float3 h = sample_visible_normal(param_30, param_31, param_32, param_33, param_34);
                    bounced = (h * (2.0f * dot(met.v, h))) - met.v;
                    float n_dot_l = dot(n, bounced);
                    bool _4414 = n_dot_l <= 0.0f;
                    bool _4423;
                    if (!_4414)
                    {
                        _4423 = dot(met.face, bounced) <= 0.0f;
                    }
                    else
                    {
                        _4423 = _4414;
                    }
                    if (_4423)
                    {
                        break;
                    }
                    float3 h_eval = normalize(met.v + bounced);
                    float n_dot_h = clamp(dot(n, h_eval), 0.0f, 1.0f);
                    float param_35 = n_dot_h;
                    float param_36 = alpha;
                    float param_37 = n_dot_v;
                    float param_38 = alpha;
                    float pdf1 = (ggx(param_35, param_36) * smith(param_37, param_38)) / (4.0f * n_dot_v);
                    float param_39 = n_dot_h;
                    float param_40 = a2;
                    float param_41 = n_dot_v;
                    float param_42 = a2;
                    float pdf2 = (ggx(param_39, param_40) * smith(param_41, param_42)) / (4.0f * n_dot_v);
                    float pdf = specular_share * lerp(pdf1, pdf2, lobe_mix);
                    if (!(pdf > 0.0f))
                    {
                        break;
                    }
                    float3 param_43 = n;
                    float3 param_44 = bounced;
                    float3 param_45 = met.v;
                    float3 param_46 = 1.0f.xxx;
                    float param_47 = 1.0f;
                    float3 param_48 = met.f0;
                    float param_49 = roughness;
                    float param_50 = met.metallic;
                    float param_51 = 1.0f;
                    float3 param_52 = met.base;
                    bool param_53 = true;
                    float param_54 = r2;
                    float param_55 = lobe_mix;
                    float param_56 = met.cavity_factor;
                    bool param_57 = true;
                    float3 spec = light_compute_ex(param_43, param_44, param_45, param_46, param_47, param_48, param_49, param_50, param_51, param_52, param_53, param_54, param_55, param_56, param_57);
                    throughput *= (spec / pdf.xxx);
                    float3 param_58 = met._point;
                    float3 param_59 = met.face;
                    float3 param_60 = bounced;
                    origin = offset(param_58, param_59, param_60);
                }
                else
                {
                    if (!bssrdf_exit.hit)
                    {
                        break;
                    }
                    float3 param_61 = bssrdf_exit.normal;
                    basis(param_61, param_62, param_63);
                    float3 bt = param_62;
                    float3 bb = param_63;
                    float br = sqrt(u1);
                    float bturn = 6.283185482025146484375f * u2;
                    bounced = normalize(((bt * (br * cos(bturn))) + (bb * (br * sin(bturn)))) + (bssrdf_exit.normal * sqrt(max(0.0f, 1.0f - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0f)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0f - bssrdf_exit.metallic)) / (1.0f - specular_share).xxx);
                    float3 param_64 = bssrdf_exit._point;
                    float3 param_65 = bssrdf_exit.face;
                    float3 param_66 = bounced;
                    origin = offset(param_64, param_65, param_66);
                }
            }
            else
            {
                if (pick < specular_share)
                {
                    uint param_67 = seed;
                    uint param_68 = counter;
                    float _4617 = next_random(param_67, param_68);
                    counter = param_68;
                    float alpha_pick_1 = (_4617 < lobe_mix) ? a2 : alpha;
                    float3 param_69 = n;
                    float3 param_70 = met.v;
                    float param_71 = alpha_pick_1;
                    float param_72 = u1;
                    float param_73 = u2;
                    float3 h_1 = sample_visible_normal(param_69, param_70, param_71, param_72, param_73);
                    bounced = (h_1 * (2.0f * dot(met.v, h_1))) - met.v;
                }
                else
                {
                    float3 param_74 = n;
                    basis(param_74, param_75, param_76);
                    float3 t = param_75;
                    float3 b = param_76;
                    float r = sqrt(u1);
                    float turn = 6.283185482025146484375f * u2;
                    bounced = normalize(((t * (r * cos(turn))) + (b * (r * sin(turn)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
                }
                float n_dot_l_1 = dot(n, bounced);
                bool _4689 = n_dot_l_1 <= 0.0f;
                bool _4698;
                if (!_4689)
                {
                    _4698 = dot(met.face, bounced) <= 0.0f;
                }
                else
                {
                    _4698 = _4689;
                }
                if (_4698)
                {
                    break;
                }
                float3 h_eval_1 = normalize(met.v + bounced);
                float n_dot_h_1 = clamp(dot(n, h_eval_1), 0.0f, 1.0f);
                float param_77 = n_dot_h_1;
                float param_78 = alpha;
                float param_79 = n_dot_v;
                float param_80 = alpha;
                float pdf1_1 = (ggx(param_77, param_78) * smith(param_79, param_80)) / (4.0f * n_dot_v);
                float param_81 = n_dot_h_1;
                float param_82 = a2;
                float param_83 = n_dot_v;
                float param_84 = a2;
                float pdf2_1 = (ggx(param_81, param_82) * smith(param_83, param_84)) / (4.0f * n_dot_v);
                float specular_pdf = lerp(pdf1_1, pdf2_1, lobe_mix);
                float pdf_1 = (specular_share * specular_pdf) + (((1.0f - specular_share) * n_dot_l_1) / 3.1415927410125732421875f);
                if (!(pdf_1 > 0.0f))
                {
                    break;
                }
                float3 param_85 = n;
                float3 param_86 = bounced;
                float3 param_87 = met.v;
                float3 param_88 = 1.0f.xxx;
                float param_89 = 1.0f;
                float3 param_90 = met.f0;
                float param_91 = roughness;
                float param_92 = met.metallic;
                float param_93 = 1.0f;
                float3 param_94 = met.base;
                bool param_95 = true;
                float param_96 = r2;
                float param_97 = lobe_mix;
                float param_98 = met.cavity_factor;
                bool param_99 = false;
                float3 reflected = light_compute_ex(param_85, param_86, param_87, param_88, param_89, )hlsl",
    R"hlsl(param_90, param_91, param_92, param_93, param_94, param_95, param_96, param_97, param_98, param_99);
                throughput *= (reflected / pdf_1.xxx);
                float3 param_100 = met._point;
                float3 param_101 = met.face;
                float3 param_102 = bounced;
                origin = offset(param_100, param_101, param_102);
            }
        }
        else
        {
            if (pick < specular_share)
            {
                float3 param_103 = n;
                float3 param_104 = met.v;
                float param_105 = alpha;
                float param_106 = u1;
                float param_107 = u2;
                float3 h_2 = sample_visible_normal(param_103, param_104, param_105, param_106, param_107);
                bounced = (h_2 * (2.0f * dot(met.v, h_2))) - met.v;
            }
            else
            {
                float3 param_108 = n;
                basis(param_108, param_109, param_110);
                float3 t_1 = param_109;
                float3 b_1 = param_110;
                float r_1 = sqrt(u1);
                float turn_1 = 6.283185482025146484375f * u2;
                bounced = normalize(((t_1 * (r_1 * cos(turn_1))) + (b_1 * (r_1 * sin(turn_1)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
            }
            float n_dot_l_2 = dot(n, bounced);
            bool _4882 = n_dot_l_2 <= 0.0f;
            bool _4891;
            if (!_4882)
            {
                _4891 = dot(met.face, bounced) <= 0.0f;
            }
            else
            {
                _4891 = _4882;
            }
            if (_4891)
            {
                break;
            }
            float3 h_3 = normalize(met.v + bounced);
            float param_111 = clamp(dot(n, h_3), 0.0f, 1.0f);
            float param_112 = alpha;
            float param_113 = n_dot_v;
            float param_114 = alpha;
            float specular_pdf_1 = (ggx(param_111, param_112) * smith(param_113, param_114)) / (4.0f * n_dot_v);
            float pdf_2 = (specular_share * specular_pdf_1) + (((1.0f - specular_share) * n_dot_l_2) / 3.1415927410125732421875f);
            if (!(pdf_2 > 0.0f))
            {
                break;
            }
            float3 param_115 = n;
            float3 param_116 = bounced;
            float3 param_117 = met.v;
            float3 param_118 = 1.0f.xxx;
            float param_119 = 1.0f;
            float3 param_120 = met.f0;
            float param_121 = roughness;
            float param_122 = met.metallic;
            float param_123 = 1.0f;
            float3 param_124 = met.base;
            float3 reflected_1 = light_compute(param_115, param_116, param_117, param_118, param_119, param_120, param_121, param_122, param_123, param_124);
            throughput *= (reflected_1 / pdf_2.xxx);
            float3 param_125 = met._point;
            float3 param_126 = met.face;
            float3 param_127 = bounced;
            origin = offset(param_125, param_126, param_127);
        }
        if ((bounce + 1u) >= 3u)
        {
            float keep = min(max(throughput.x, max(throughput.y, throughput.z)), 0.949999988079071044921875f);
            uint param_128 = seed;
            uint param_129 = counter;
            float _4993 = next_random(param_128, param_129);
            counter = param_129;
            if (!(_4993 < keep))
            {
                break;
            }
            throughput /= keep.xxx;
        }
        float3 param_130 = throughput;
        if (!finite(param_130))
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
    uint at = (pixel.y * _1078_size.x) + pixel.x;
    float4 sum = _5035.Load<float4>(at * 16 + 0);
    for (uint s = _1078_paths.x; s < (_1078_paths.x + _1078_paths.y); s++)
    {
        uint param = pixel.x;
        uint _5059 = mix_bits(param);
        uint param_1 = _5059 ^ pixel.y;
        uint _5064 = mix_bits(param_1);
        uint param_2 = _5064 ^ s;
        uint _5068 = mix_bits(param_2);
        uint seed = _5068;
        uint counter = 0u;
        uint param_3 = seed;
        uint param_4 = counter;
        float _5075 = next_random(param_3, param_4);
        counter = param_4;
        float jx = _5075;
        uint param_5 = seed;
        uint param_6 = counter;
        float _5082 = next_random(param_5, param_6);
        counter = param_6;
        float jy = _5082;
        float param_7 = float(pixel.x) + jx;
        float param_8 = float(pixel.y) + jy;
        uint param_9 = seed;
        uint param_10 = counter;
        float4 _5101 = trace_path(param_7, param_8, param_9, param_10);
        counter = param_10;
        float4 light = _5101;
        for (uint c = 0u; c < 3u; c++)
        {
            bool _5115 = !isnan(light[c]);
            bool _5123;
            if (_5115)
            {
                _5123 = !isinf(light[c]);
            }
            else
            {
                _5123 = _5115;
            }
            if (_5123)
            {
                sum[c] += light[c];
            }
        }
        sum.w += light.w;
    }
    _5035.Store<float4>(at * 16 + 0, sum);
}

void comp_main()
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _5156 = pixel.x >= _1078_size.x;
    bool _5165;
    if (!_5156)
    {
        _5165 = pixel.y >= _1078_size.y;
    }
    else
    {
        _5165 = _5156;
    }
    if (_5165)
    {
        return;
    }
    if (_5170)
    {
        uint2 param = pixel;
        float4 _5179 = reflections(param);
        reflection_image[int2(pixel)] = _5179;
    }
    else
    {
        if (_5181)
        {
            uint2 param_1 = pixel;
            float3 _5189 = traced_light(param_1);
            gi_traced[int2(pixel)] = float4(_5189, 1.0f);
        }
        else
        {
            if (_5195)
            {
                uint2 param_2 = pixel;
                gi_image[int2(pixel)] = float4(smoothed_light(param_2), 1.0f);
            }
            else
            {
                if (_5210)
                {
                    uint2 param_3 = pixel;
                    trace_paths(param_3);
                }
                else
                {
                    uint at = (pixel.y * _1078_size.x) + pixel.x;
                    float4 sum = _5035.Load<float4>(at * 16 + 0);
                    float3 seen = background.Load(int3(int2(pixel), 0)).xyz;
                    float share = 1.0f / float(_1078_paths.x + _1078_paths.y);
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

inline constexpr std::uint64_t kRayLightHlslFrom = 0x5768f14766047cf5ULL;

}
