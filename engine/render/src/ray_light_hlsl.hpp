// clang-format off
// profile: cs_6_5
// passes: 5
#pragma once

#include <cstdint>

namespace slash::render::shaders {

inline constexpr char kRayLightHlsl[] = R"hlsl(struct Draw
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
    float3 base;
    float3 normal;
    float metallic;
    float roughness;
    float3 emitted;
    float3 _point;
    float3 face;
    float3 v;
    float3 f0;
    float3 direct;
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
static const bool _3233 = (kPass == 0u);
static const bool _3244 = (kPass == 1u);
static const bool _3258 = (kPass == 2u);
static const bool _3273 = (kPass == 3u);
static const uint3 gl_WorkGroupSize = uint3(8u, 8u, 1u);

ByteAddressBuffer meshes[] : register(t71, space0);
ByteAddressBuffer _847 : register(t3, space0);
cbuffer Frame : register(b0, space0)
{
    row_major float4x4 _1023_to_world : packoffset(c0);
    float4 _1023_view_rows[3] : packoffset(c4);
    uint4 _1023_size : packoffset(c7);
    float4 _1023_ambient : packoffset(c8);
    float4 _1023_sky_rows[3] : packoffset(c9);
    uint4 _1023_gi : packoffset(c12);
    uint4 _1023_paths : packoffset(c13);
};

ByteAddressBuffer _1256 : register(t4, space0);
RWByteAddressBuffer _3098 : register(u3, space0);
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
    float2 ndc = float2((((float(pixel.x) + 0.5f) / float(_1023_size.x)) * 2.0f) - 1.0f, 1.0f - (((float(pixel.y) + 0.5f) / float(_1023_size.y)) * 2.0f));
    float4 clip = mul(float4(ndc, depth, 1.0f), _1023_to_world);
    float3 world = clip.xyz / clip.w.xxx;
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1023_to_world);
    near = near_clip.xyz / near_clip.w.xxx;
    float3 seen = float3(dot(_1023_view_rows[0].xyz, world) + _1023_view_rows[0].w, dot(_1023_view_rows[1].xyz, world) + _1023_view_rows[1].w, dot(_1023_view_rows[2].xyz, world) + _1023_view_rows[2].w);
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
    normal = ((_1023_view_rows[0].xyz * (facing.x / normal_size)) + (_1023_view_rows[1].xyz * (facing.y / normal_size))) + (_1023_view_rows[2].xyz * (facing.z / normal_size));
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
    float3 _343;
    if (lensq > 0.0f)
    {
        _343 = float3(-vh.y, vh.x, 0.0f) / sqrt(lensq).xxx;
    }
    else
    {
        _343 = float3(1.0f, 0.0f, 0.0f);
    }
    float3 t1 = _343;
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
    uint _487 = address.x;
    return meshes[NonUniformResourceIndex(_487)].Load<uint>(at * 4 + 0);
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
        float3 tangent = vector_)hlsl"
    R"hlsl(at(param_6, param_7);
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
    uint _801 = index;
    return textures[NonUniformResourceIndex(_801)].SampleLevel(_textures_sampler[NonUniformResourceIndex(_801)], uv, 0.0f);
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
    int _836 = query_2.CandidateInstanceID();
    uint index = uint(_836);
    int _839 = query_2.CandidatePrimitiveIndex();
    uint primitive = uint(_839);
    Draw _851;
    _851.albedo = _847.Load<float4>(index * 208 + 0);
    _851.emission = _847.Load<float4>(index * 208 + 16);
    _851.surface = _847.Load<float4>(index * 208 + 32);
    _851.metallic_channel = _847.Load<float4>(index * 208 + 48);
    _851.roughness_channel = _847.Load<float4>(index * 208 + 64);
    _851.options = _847.Load<uint4>(index * 208 + 80);
    [unroll]
    for (int _4ident = 0; _4ident < 3; _4ident++)
    {
        _851.normal_rows[_4ident] = _847.Load<float4>(_4ident * 16 + index * 208 + 96);
    }
    _851.uv1 = _847.Load<float4>(index * 208 + 144);
    _851.buffers = _847.Load<uint4>(index * 208 + 160);
    _851.textures = _847.Load<uint4>(index * 208 + 176);
    _851.more = _847.Load<uint4>(index * 208 + 192);
    Draw _852;
    _852.albedo = _851.albedo;
    _852.emission = _851.emission;
    _852.surface = _851.surface;
    _852.metallic_channel = _851.metallic_channel;
    _852.roughness_channel = _851.roughness_channel;
    _852.options = _851.options;
    _852.normal_rows[0] = _851.normal_rows[0];
    _852.normal_rows[1] = _851.normal_rows[1];
    _852.normal_rows[2] = _851.normal_rows[2];
    _852.uv1 = _851.uv1;
    _852.buffers = _851.buffers;
    _852.textures = _851.textures;
    _852.more = _851.more;
    Draw draw = _852;
    uint cull = draw.more.y;
    uint flags = draw.options.x;
    bool tested = (flags & 68u) != 0u;
    if ((cull == 2u) && (!tested))
    {
        return true;
    }
    float2 _876 = query_2.CandidateTriangleBarycentrics();
    float4x3 _877 = query_2.CandidateObjectToWorld4x3();
    Draw param = draw;
    uint param_1 = primitive;
    float2 param_2 = _876;
    float4x3 param_3 = _877;
    Pixel pixel = pixel_at(param, param_1, param_2, param_3);
    bool front = dot(direction, pixel.face) > 0.0f;
    bool _895 = (cull == 0u) && (!front);
    bool _903;
    if (!_895)
    {
        _903 = (cull == 1u) && front;
    }
    else
    {
        _903 = _895;
    }
    if (_903)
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
    bool _932 = alpha >= 1.0f;
    bool _951;
    if (!_932)
    {
        uint param_6 = primitive;
        uint _940 = mix_bits(param_6);
        uint param_7 = index ^ _940;
        uint _943 = mix_bits(param_7);
        uint param_8 = seed ^ _943;
        uint _946 = mix_bits(param_8);
        uint param_9 = _946;
        _951 = unit_of(param_9) < alpha;
    }
    else
    {
        _951 = _932;
    }
    return _951;
}

float3 srgb_to_linear(float3 color)
{
    return color * ((color * ((color * 0.305306017398834228515625f) + 0.6821711063385009765625f.xxx)) + 0.01252287812530994415283203125f.xxx);
}

float power(float x, float y)
{
    float _468;
    if (x > 0.0f)
    {
        _468 = exp(y * log(x));
    }
    else
    {
        _468 = 0.0f;
    }
    return _468;
}

float3 offset(float3 _point, float3 face, float3 direction)
{
    float size = max(1.0f, max(abs(_point.x), max(abs(_point.y), abs(_point.z))));
    float amount = 9.9999997473787516355514526367188e-05f * size;
    float _1006;
    if (dot(face, direction) >= 0.0f)
    {
        _1006 = amount;
    }
    else
    {
        _1006 = -amount;
    }
    return _point + (face * _1006);
}

bool blocked(float3 origin, float3 direction, float _distance, uint caster_mask)
{
    RayQuery<RAY_FLAG_NONE> query;
    RayDesc _5ident = {origin, 0.0f, direction, _distance};
    query.TraceRayInline(scene, 4u, 2u, _5ident);
    for (;;)
    {
        bool _967 = query.Proceed();
        if (_967)
        {
            int _969 = query.CandidateInstanceID();
            uint index = uint(_969);
            if ((_847.Load<uint>(index * 208 + 88) & caster_mask) != 0u)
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
    uint _979 = query.CommittedStatus();
    return _979 != 0u;
}

float schlick_fresnel(float u)
{
    float m = 1.0f - u;
    float m2 = m * m;
    return (m2 * m2) * m;
}

float3 light_compute(float3 n, float3 l, float3 v, float3 light_color, float attenuation, float3 f0, float roughness, float metallic, float specular_amount, float3 base)
{
    float n_dot_l = min(dot(n, l), 1.0f);
    float c_n_dot_l = max(n_dot_l, 0.0f);
    float c_n_dot_v = max(dot(n, v), 9.9999997473787516355514526367188e-05f);
    float3 h = normalize(v + l);
    float c_n_dot_h = clamp(dot(n, h), 0.0f, 1.0f);
    float c_l_dot_h = clamp(dot(l, h), 0.0f, 1.0f);
    float3 diffuse = 0.0f.xxx;
    float3 specular = 0.0f.xxx;
    if (metallic < 1.0f)
    {
        float fd90_minus_1 = (((2.0f * c_l_dot_h) * c_l_dot_h) * roughness) - 0.5f;
        float param = c_n_dot_v;
        float fd_v = 1.0f + (fd90_minus_1 * schlick_fresnel(param));
        float param_1 = c_n_dot_l;
        float fd_l = 1.0f + (fd90_minus_1 * schlick_fresnel(param_1));
        diffuse = light_color * ((((0.3183098733425140380859375f * fd_v) * fd_l) * c_n_dot_l) * attenuation);
    }
    if (roughness > 0.0f)
    {
        float alpha = roughness * roughness;
        float a = c_n_dot_h * alpha;
        float k = alpha / ((1.0f - (c_n_dot_h * c_n_dot_h)) + (a * a));
        float d = (k * k) * 0.3183098733425140380859375f;
        float g = 0.5f / lerp((2.0f * c_n_dot_l) * c_n_dot_v, c_n_dot_l + c_n_dot_v, alpha);
        float f90 = clamp(50.0f * f0.y, 0.0f, 1.0f);
        float param_2 = c_l_dot_h;
        float3 f = f0 + ((f90.xxx - f0) * schlick_fresnel(param_2));
        specular = ((f * ((c_n_dot_l * d) * g)) * light_color) * (attenuation * specular_amount);
    }
    return ((diffuse * base) * (1.0f - metallic)) + specular;
}

float3 direct_light(uint layers, float3 _point, float3 face, float3 n, float3 v, float3 f0, float roughness, float metallic, float3 base, inout uint counter)
{
    float3 sum = 0.0f.xxx;
    float3 toward;
    float _distance;
    for (uint k = 0u; k )hlsl"
    R"hlsl(< _1023_size.w; k++)
    {
        Light _1260;
        _1260.position = _1256.Load<float4>(k * 96 + 0);
        _1260.direction = _1256.Load<float4>(k * 96 + 16);
        _1260.color = _1256.Load<float4>(k * 96 + 32);
        _1260.params = _1256.Load<float4>(k * 96 + 48);
        _1260.masks = _1256.Load<uint4>(k * 96 + 64);
        _1260.shadow = _1256.Load<float4>(k * 96 + 80);
        Light _1261;
        _1261.position = _1260.position;
        _1261.direction = _1260.direction;
        _1261.color = _1260.color;
        _1261.params = _1260.params;
        _1261.masks = _1260.masks;
        _1261.shadow = _1260.shadow;
        Light light = _1261;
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
        bool _1381 = light.masks.z != 0u;
        bool _1387;
        if (_1381)
        {
            _1387 = light.shadow.x > 0.0f;
        }
        else
        {
            _1387 = _1381;
        }
        if (_1387)
        {
            counter++;
            float3 param_4 = _point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1407 = blocked(param_7, param_8, param_9, param_10);
            if (_1407)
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
        sum += light_compute(param_11, param_12, param_13, param_14, param_15, param_16, param_17, param_18, param_19, param_20);
    }
    return sum;
}

Met meet(float3 origin, float3 direction, float limit, uint seed, inout uint counter)
{
    RayQuery<RAY_FLAG_NONE> query_1;
    Met met;
    met.hit = false;
    met.unshaded = false;
    met.base = 0.0f.xxx;
    met.normal = 0.0f.xxx;
    met.metallic = 0.0f;
    met.roughness = 0.0f;
    met.emitted = 0.0f.xxx;
    met._point = 0.0f.xxx;
    met.face = 0.0f.xxx;
    met.v = 0.0f.xxx;
    met.f0 = 0.0f.xxx;
    met.direct = 0.0f.xxx;
    RayDesc _6ident = {origin, 0.0f, direction, limit};
    query_1.TraceRayInline(scene, 0u, 1u, _6ident);
    for (;;)
    {
        bool _1476 = query_1.Proceed();
        if (_1476)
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
    uint _1484 = query_1.CommittedStatus();
    if (_1484 == 0u)
    {
        return met;
    }
    met.hit = true;
    int _1492 = query_1.CommittedInstanceID();
    uint index = uint(_1492);
    Draw _1497;
    _1497.albedo = _847.Load<float4>(index * 208 + 0);
    _1497.emission = _847.Load<float4>(index * 208 + 16);
    _1497.surface = _847.Load<float4>(index * 208 + 32);
    _1497.metallic_channel = _847.Load<float4>(index * 208 + 48);
    _1497.roughness_channel = _847.Load<float4>(index * 208 + 64);
    _1497.options = _847.Load<uint4>(index * 208 + 80);
    [unroll]
    for (int _7ident = 0; _7ident < 3; _7ident++)
    {
        _1497.normal_rows[_7ident] = _847.Load<float4>(_7ident * 16 + index * 208 + 96);
    }
    _1497.uv1 = _847.Load<float4>(index * 208 + 144);
    _1497.buffers = _847.Load<uint4>(index * 208 + 160);
    _1497.textures = _847.Load<uint4>(index * 208 + 176);
    _1497.more = _847.Load<uint4>(index * 208 + 192);
    Draw _1498;
    _1498.albedo = _1497.albedo;
    _1498.emission = _1497.emission;
    _1498.surface = _1497.surface;
    _1498.metallic_channel = _1497.metallic_channel;
    _1498.roughness_channel = _1497.roughness_channel;
    _1498.options = _1497.options;
    _1498.normal_rows[0] = _1497.normal_rows[0];
    _1498.normal_rows[1] = _1497.normal_rows[1];
    _1498.normal_rows[2] = _1497.normal_rows[2];
    _1498.uv1 = _1497.uv1;
    _1498.buffers = _1497.buffers;
    _1498.textures = _1497.textures;
    _1498.more = _1497.more;
    Draw draw = _1498;
    int _1500 = query_1.CommittedPrimitiveIndex();
    float2 _1502 = query_1.CommittedTriangleBarycentrics();
    float4x3 _1503 = query_1.CommittedObjectToWorld4x3();
    Draw param_2 = draw;
    uint param_3 = uint(_1500);
    float2 param_4 = _1502;
    float4x3 param_5 = _1503;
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
    float3 normal = pixel.normal;
    if (((flags & 32u) != 0u) && (!front))
    {
        normal = -normal;
    }
    if ((flags & 16u) != 0u)
    {
        uint param_17 = draw.more.x;
        float2 param_18 = pixel.uv;
        float3 mapped = texel(param_17, param_18).xyz;
        float3 _1630 = mapped;
        float2 _1634 = (_1630.xy * 2.0f) - 1.0f.xx;
        mapped.x = _1634.x;
        mapped.y = _1634.y;
        mapped.z = sqrt(max(0.0f, 1.0f - dot(mapped.xy, mapped.xy)));
  )hlsl"
    R"hlsl(      float3 bent = ((pixel.tangent * mapped.x) + (pixel.binormal * mapped.y)) + (normal * mapped.z);
        normal = normalize(lerp(normal, bent, draw.surface.w.xxx));
    }
    else
    {
        normal = normalize(normal);
    }
    float3 emitted;
    if ((flags & 4096u) != 0u)
    {
        float3 param_19 = draw.emission.xyz;
        emitted = srgb_to_linear(param_19);
        if ((flags & 8u) != 0u)
        {
            uint param_20 = draw.textures.w;
            float2 param_21 = pixel.uv;
            emitted += texel(param_20, param_21).xyz;
        }
        met.emitted = emitted * draw.emission.w;
    }
    else
    {
        emitted = draw.emission.xyz;
        if ((flags & 8u) != 0u)
        {
            uint param_22 = draw.textures.w;
            float2 param_23 = pixel.uv;
            emitted += texel(param_22, param_23).xyz;
        }
        float3 param_24 = emitted;
        met.emitted = srgb_to_linear(param_24) * draw.emission.w;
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
    met.f0 = dielectric.xxx + ((met.base - dielectric.xxx) * met.metallic);
    uint param_25 = draw.options.z;
    float3 param_26 = met._point;
    float3 param_27 = met.face;
    float3 param_28 = normal;
    float3 param_29 = met.v;
    float3 param_30 = met.f0;
    float param_31 = met.roughness;
    float param_32 = met.metallic;
    float3 param_33 = met.base;
    uint param_34 = counter;
    float3 _1815 = direct_light(param_25, param_26, param_27, param_28, param_29, param_30, param_31, param_32, param_33, param_34);
    counter = param_34;
    met.direct = _1815;
    return met;
}

float3 environment(float3 direction)
{
    if (_1023_ambient.w == 0.0f)
    {
        return _1023_ambient.xyz;
    }
    float3 turned = float3(dot(_1023_sky_rows[0].xyz, direction), dot(_1023_sky_rows[1].xyz, direction), dot(_1023_sky_rows[2].xyz, direction));
    float3 param = environment_map.SampleLevel(_environment_map_sampler, turned, 0.0f).xyz;
    float3 sky = srgb_to_linear(param) * _1023_sky_rows[0].w;
    return lerp(_1023_ambient.xyz, sky, _1023_sky_rows[1].w.xxx);
}

float4 reflection(float3 origin, float3 direction, uint seed)
{
    uint counter = 1u;
    float3 param = origin;
    float3 param_1 = direction;
    float param_2 = 3.4028234663852885981170418348452e+38f;
    uint param_3 = seed;
    uint param_4 = counter;
    Met _1832 = meet(param, param_1, param_2, param_3, param_4);
    counter = param_4;
    Met met = _1832;
    if (!met.hit)
    {
        return 0.0f.xxxx;
    }
    if (met.unshaded)
    {
        return float4(met.base, 1.0f);
    }
    float3 mirror = normalize((met.normal * (2.0f * dot(met.v, met.normal))) - met.v);
    float3 param_5 = met.normal;
    float3 param_6 = mirror;
    float3 light = ((met.emitted + met.direct) + ((environment(param_5) * met.base) * (1.0f - met.metallic))) + (environment(param_6) * met.f0);
    return float4(light, 1.0f);
}

float4 reflections(uint2 pixel)
{
    float roughness = normal_texture.Load(int3(int2(pixel), 0)).w * 2.007874011993408203125f;
    bool _2069 = !(roughness < 0.699999988079071044921875f);
    float3 origin;
    float3 normal;
    float3 near;
    bool _2086;
    if (!_2069)
    {
        uint2 param = pixel;
        float3 param_1;
        float3 param_2;
        float3 param_3;
        bool _2081 = surface_at(param, param_1, param_2, param_3);
        origin = param_1;
        normal = param_2;
        near = param_3;
        _2086 = !_2081;
    }
    else
    {
        _2086 = _2069;
    }
    if (_2086)
    {
        return 0.0f.xxxx;
    }
    float3 view = normalize(near - origin);
    uint at = (pixel.y * _1023_size.x) + pixel.x;
    uint param_4 = 176u;
    uint _2108 = mix_bits(param_4);
    uint param_5 = at ^ _2108;
    uint _2111 = mix_bits(param_5);
    uint seed = _2111;
    float rough = max(roughness, 0.02999999932944774627685546875f);
    float3 sum = 0.0f.xxx;
    uint met = 0u;
    for (uint s = 0u; s < _1023_size.z; s++)
    {
        uint param_6 = seed;
        float u = frac(unit_of(param_6) + (float(s) * 0.75487768650054931640625f));
        uint param_7 = seed;
        uint _2141 = mix_bits(param_7);
        uint param_8 = _2141;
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
        uint _2187 = mix_bits(param_14);
        uint param_15 = at ^ _2187;
        uint _2190 = mix_bits(param_15);
        float3 param_16 = origin;
        float3 param_17 = way;
        uint param_18 = _2190;
        float4 _2196 = reflection(param_16, param_17, param_18);
        float4 light = _2196;
        if (light.w > 0.0f)
        {
            sum += light.xyz;
            met++;
        }
    }
    float share = 1.0f / float(_1023_size.z);
    return float4(sum * share, float(met) * share);
}

float3 traced_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _2236 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_2236)
    {
        return 0.0f.xxx;
    }
    uint at = (pixel.y * _1023_size.x) + pixel.x;
    uint param_4 = 192u;
    uint _2257 = mix_bits(param_4);
    uint param_5 = at ^ _2257;
    uint _2260 = mix_bits(param_5);
    uint seed = _2260;
    float3 param_6 = normal;
    float3 param_7;
    float3 param_8;
    basis(param_6, param_7, param_8);
    float3 t = param_7;
    float3 b = param_8;
    float3 sum = 0.0f.xxx;
    float3 _2348;
    for (uint s = 0u; s < _1023_gi.x; s++)
    {
        uint param_9 = seed;
        float u = frac(unit_of(param_9) + (float(s) * 0.75487768650054931640625f));
        uint param_10 = seed;
        uint _2293 = mix_bits(param_10);
        uint param_11 = _2293;
        float v = frac(unit_of(param_11) + (float(s) * 0.56984031200408935546875f));
        float reach = sqrt(u);
        float turn = 6.283185482025146484375f * v;
        float3 way = normalize(((t * (reach * cos(turn))) + (b * (reach * sin(turn)))) + (normal * sqrt(max(0.0f, 1.0f - u))));
        uint param_12 = 12582912u ^ s;
        uint _2335 = mix_bits(param_12);
        uint param_13 = at ^ _2335;
        uint _2338 = mix_bits(param_13);
        float3 param_14 = origin;
        float3 param_15 = way;
        uint param_16 = _2338;
        float4 _2344 = reflection(param_14, param_15, param_16);
        float4 light = _2344;
        if (light.w > 0.0f)
        {
            _2348 = light.xyz;
        }
        else
        {
            float3 param_17 = way;
            _2348 = environment(param_17);
        }
        sum += _2348;
    }
    return sum / float(_1023_gi.x).xxx;
}

float3 smoothed_light(uint2 pixel)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _2378 = surface_at(param, param_1, param_2, param_3);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_2378)
    {
        return 0.0f.xxx;
    }
    float reach = (0.0199999995529651641845703125f * length(near - origin)) + 0.00999999977648258209228515625f;
    float3 sum = 0.0f.xxx;
    float total = 0.0f;
    float3 param_5;
    float3 param_6;
  )hlsl"
    R"hlsl(  float3 param_7;
    for (int dy = -2; dy <= 2; dy++)
    {
        for (int dx = -2; dx <= 2; dx++)
        {
            int2 other = int2(pixel) + int2(dx, dy);
            bool _2425 = other.x < 0;
            bool _2432;
            if (!_2425)
            {
                _2432 = other.y < 0;
            }
            else
            {
                _2432 = _2425;
            }
            bool _2442;
            if (!_2432)
            {
                _2442 = other.x >= int(_1023_size.x);
            }
            else
            {
                _2442 = _2432;
            }
            bool _2452;
            if (!_2442)
            {
                _2452 = other.y >= int(_1023_size.y);
            }
            else
            {
                _2452 = _2442;
            }
            if (_2452)
            {
                continue;
            }
            uint2 param_4 = uint2(other);
            bool _2465 = surface_at(param_4, param_5, param_6, param_7);
            float3 other_origin = param_5;
            float3 other_normal = param_6;
            float3 other_near = param_7;
            if (!_2465)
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
    uint _2534 = mix_bits(param);
    uint param_1 = seed ^ _2534;
    uint _2537 = mix_bits(param_1);
    uint bits = _2537;
    counter++;
    uint param_2 = bits;
    return unit_of(param_2);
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

bool finite(float3 v)
{
    bool _2591 = !any(isnan(v));
    bool _2598;
    if (_2591)
    {
        _2598 = !any(isinf(v));
    }
    else
    {
        _2598 = _2591;
    }
    return _2598;
}

float4 trace_path(float x, float y, uint seed, inout uint counter)
{
    float2 ndc = float2(((x / float(_1023_size.x)) * 2.0f) - 1.0f, 1.0f - ((y / float(_1023_size.y)) * 2.0f));
    float4 near_clip = mul(float4(ndc, 1.0f, 1.0f), _1023_to_world);
    float4 far_clip = mul(float4(ndc, 0.0f, 1.0f), _1023_to_world);
    float3 origin = near_clip.xyz / near_clip.w.xxx;
    float3 direction = (far_clip.xyz / far_clip.w.xxx) - origin;
    float limit = length(direction);
    bool _2654 = !(limit > 0.0f);
    bool _2660;
    if (!_2654)
    {
        _2660 = isinf(limit);
    }
    else
    {
        _2660 = _2654;
    }
    bool _2666;
    if (!_2660)
    {
        _2666 = isnan(limit);
    }
    else
    {
        _2666 = _2660;
    }
    if (_2666)
    {
        float4 half_clip = mul(float4(ndc, 0.5f, 1.0f), _1023_to_world);
        direction = (half_clip.xyz / half_clip.w.xxx) - origin;
        limit = 3.4028234663852885981170418348452e+38f;
    }
    direction = normalize(direction);
    float3 light = 0.0f.xxx;
    float3 throughput = 1.0f.xxx;
    float3 bounced;
    float3 param_21;
    float3 param_22;
    uint bounce = 0u;
    for (;;)
    {
        uint param = counter;
        uint _2699 = mix_bits(param);
        uint param_1 = seed ^ _2699;
        uint _2702 = mix_bits(param_1);
        uint trace_seed = _2702;
        counter++;
        float3 param_2 = origin;
        float3 param_3 = direction;
        float param_4 = limit;
        uint param_5 = trace_seed;
        uint param_6 = counter;
        Met _2716 = meet(param_2, param_3, param_4, param_5, param_6);
        counter = param_6;
        Met met = _2716;
        if (!met.hit)
        {
            if (bounce == 0u)
            {
                return float4(light, 1.0f);
            }
            float3 param_7 = direction;
            light += (throughput * environment(param_7));
            break;
        }
        if (met.unshaded)
        {
            light += (throughput * met.base);
            break;
        }
        light += (throughput * (met.emitted + met.direct));
        if (bounce >= _1023_paths.z)
        {
            break;
        }
        float3 n = met.normal;
        float roughness = max(met.roughness, 0.02999999932944774627685546875f);
        float alpha = roughness * roughness;
        float n_dot_v = max(dot(n, met.v), 9.9999997473787516355514526367188e-05f);
        float diffuse_weight = (1.0f - met.metallic) * dot(met.base, float3(0.2125999927520751953125f, 0.715200006961822509765625f, 0.072200000286102294921875f));
        float param_8 = n_dot_v;
        float fresnel = schlick_fresnel(param_8);
        float specular_weight = (((met.f0.x + ((1.0f - met.f0.x) * fresnel)) + (met.f0.y + ((1.0f - met.f0.y) * fresnel))) + (met.f0.z + ((1.0f - met.f0.z) * fresnel))) / 3.0f;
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
        uint param_9 = seed;
        uint param_10 = counter;
        float _2857 = next_random(param_9, param_10);
        counter = param_10;
        float pick = _2857;
        uint param_11 = seed;
        uint param_12 = counter;
        float _2864 = next_random(param_11, param_12);
        counter = param_12;
        float u1 = _2864;
        uint param_13 = seed;
        uint param_14 = counter;
        float _2871 = next_random(param_13, param_14);
        counter = param_14;
        float u2 = _2871;
        if (pick < specular_share)
        {
            float3 param_15 = n;
            float3 param_16 = met.v;
            float param_17 = alpha;
            float param_18 = u1;
            float param_19 = u2;
            float3 h = sample_visible_normal(param_15, param_16, param_17, param_18, param_19);
            bounced = (h * (2.0f * dot(met.v, h))) - met.v;
        }
        else
        {
            float3 param_20 = n;
            basis(param_20, param_21, param_22);
            float3 t = param_21;
            float3 b = param_22;
            float r = sqrt(u1);
            float turn = 6.283185482025146484375f * u2;
            bounced = normalize(((t * (r * cos(turn))) + (b * (r * sin(turn)))) + (n * sqrt(max(0.0f, 1.0f - u1))));
        }
        float n_dot_l = dot(n, bounced);
        bool _2944 = n_dot_l <= 0.0f;
        bool _2953;
        if (!_2944)
        {
            _2953 = dot(met.face, bounced) <= 0.0f;
        }
        else
        {
            _2953 = _2944;
        }
        if (_2953)
        {
            break;
        }
        float3 h_1 = normalize(met.v + bounced);
        float param_23 = clamp(dot(n, h_1), 0.0f, 1.0f);
        float param_24 = alpha;
        float param_25 = n_dot_v;
        float param_26 = alpha;
        float specular_pdf = (ggx(param_23, param_24) * smith(param_25, param_26)) / (4.0f * n_dot_v);
        float pdf = (specular_share * specular_pdf) + (((1.0f - specular_share) * n_dot_l) / 3.1415927410125732421875f);
        if (!(pdf > 0.0f))
        {
            break;
        }
        float3 param_27 = n;
        float3 param_28 = bounced;
        float3 param_29 = met.v;
        float3 param_30 = 1.0f.xxx;
        float param_31 = 1.0f;
        float3 param_32 = met.f0;
        float param_33 = roughness;
        float param_34 = met.metalli)hlsl"
    R"hlsl(c;
        float param_35 = 1.0f;
        float3 param_36 = met.base;
        float3 reflected = light_compute(param_27, param_28, param_29, param_30, param_31, param_32, param_33, param_34, param_35, param_36);
        throughput *= (reflected / pdf.xxx);
        if ((bounce + 1u) >= 3u)
        {
            float keep = min(max(throughput.x, max(throughput.y, throughput.z)), 0.949999988079071044921875f);
            uint param_37 = seed;
            uint param_38 = counter;
            float _3047 = next_random(param_37, param_38);
            counter = param_38;
            if (!(_3047 < keep))
            {
                break;
            }
            throughput /= keep.xxx;
        }
        float3 param_39 = throughput;
        if (!finite(param_39))
        {
            break;
        }
        float3 param_40 = met._point;
        float3 param_41 = met.face;
        float3 param_42 = bounced;
        origin = offset(param_40, param_41, param_42);
        direction = bounced;
        limit = 3.4028234663852885981170418348452e+38f;
        bounce++;
        continue;
    }
    return float4(light, 0.0f);
}

void trace_paths(uint2 pixel)
{
    uint at = (pixel.y * _1023_size.x) + pixel.x;
    float4 sum = _3098.Load<float4>(at * 16 + 0);
    for (uint s = _1023_paths.x; s < (_1023_paths.x + _1023_paths.y); s++)
    {
        uint param = pixel.x;
        uint _3122 = mix_bits(param);
        uint param_1 = _3122 ^ pixel.y;
        uint _3127 = mix_bits(param_1);
        uint param_2 = _3127 ^ s;
        uint _3131 = mix_bits(param_2);
        uint seed = _3131;
        uint counter = 0u;
        uint param_3 = seed;
        uint param_4 = counter;
        float _3138 = next_random(param_3, param_4);
        counter = param_4;
        float jx = _3138;
        uint param_5 = seed;
        uint param_6 = counter;
        float _3145 = next_random(param_5, param_6);
        counter = param_6;
        float jy = _3145;
        float param_7 = float(pixel.x) + jx;
        float param_8 = float(pixel.y) + jy;
        uint param_9 = seed;
        uint param_10 = counter;
        float4 _3164 = trace_path(param_7, param_8, param_9, param_10);
        counter = param_10;
        float4 light = _3164;
        for (uint c = 0u; c < 3u; c++)
        {
            bool _3178 = !isnan(light[c]);
            bool _3186;
            if (_3178)
            {
                _3186 = !isinf(light[c]);
            }
            else
            {
                _3186 = _3178;
            }
            if (_3186)
            {
                sum[c] += light[c];
            }
        }
        sum.w += light.w;
    }
    _3098.Store<float4>(at * 16 + 0, sum);
}

void comp_main()
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _3219 = pixel.x >= _1023_size.x;
    bool _3228;
    if (!_3219)
    {
        _3228 = pixel.y >= _1023_size.y;
    }
    else
    {
        _3228 = _3219;
    }
    if (_3228)
    {
        return;
    }
    if (_3233)
    {
        uint2 param = pixel;
        float4 _3242 = reflections(param);
        reflection_image[int2(pixel)] = _3242;
    }
    else
    {
        if (_3244)
        {
            uint2 param_1 = pixel;
            float3 _3252 = traced_light(param_1);
            gi_traced[int2(pixel)] = float4(_3252, 1.0f);
        }
        else
        {
            if (_3258)
            {
                uint2 param_2 = pixel;
                gi_image[int2(pixel)] = float4(smoothed_light(param_2), 1.0f);
            }
            else
            {
                if (_3273)
                {
                    uint2 param_3 = pixel;
                    trace_paths(param_3);
                }
                else
                {
                    uint at = (pixel.y * _1023_size.x) + pixel.x;
                    float4 sum = _3098.Load<float4>(at * 16 + 0);
                    float3 seen = background.Load(int3(int2(pixel), 0)).xyz;
                    float share = 1.0f / float(_1023_paths.x + _1023_paths.y);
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
)hlsl";

inline constexpr int kRayLightHlslSlots[][2] = {{1, -1}, {2, 0}, {3, 1}, {72, -1}, {0, -1}, {4, -1}, {5, -1}, {6, 2}, {7, 3}, {73, -1}, {74, -1}, {75, -1}, {71, 67}, {76, -1}};

inline constexpr std::uint32_t kRayLightHlslSamplers = 68;

inline constexpr std::uint64_t kRayLightHlslFrom = 0xd917f350d9ee0572ULL;

}
