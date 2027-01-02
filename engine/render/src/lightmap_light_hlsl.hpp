// clang-format off
// profile: cs_6_5
// passes: 5
#pragma once

#include <cstdint>

namespace slash::render::shaders {

inline constexpr const char* kLightmapLightHlsl[] = {
    R"hlsl(struct Hit
{
    uint kind;
    float _distance;
    uint _triangle;
    float3 barycentric;
};

struct Surface
{
    float3 position;
    float3 normal;
    float u;
    float v;
    int slice;
};

struct Vertex
{
    float4 position_u;
    float4 normal_v;
};

struct Light
{
    float4 position;
    float4 direction;
    float4 color;
    float4 shape;
    float4 more;
};

#ifndef SPIRV_CROSS_CONSTANT_ID_0
#define SPIRV_CROSS_CONSTANT_ID_0 0u
#endif
static const uint kPass = SPIRV_CROSS_CONSTANT_ID_0;
static const bool _2941 = (kPass == 2u);
static const bool _2977 = (kPass == 0u);
static const bool _2990 = (kPass == 1u);
static const bool _3003 = (kPass == 3u);
static const uint3 gl_WorkGroupSize = uint3(64u, 1u, 1u);

static const float2 _1617[16] = { float2(0.5f, 0.3333333432674407958984375f), float2(0.25f, 0.666666686534881591796875f), float2(0.75f, 0.111111111938953399658203125f), float2(0.125f, 0.4444444477558135986328125f), float2(0.625f, 0.77777779102325439453125f), float2(0.375f, 0.22222222387790679931640625f), float2(0.875f, 0.5555555820465087890625f), float2(0.0625f, 0.888888895511627197265625f), float2(0.5625f, 0.0370370410382747650146484375f), float2(0.3125f, 0.3703703582286834716796875f), float2(0.8125f, 0.703703701496124267578125f), float2(0.1875f, 0.1481481492519378662109375f), float2(0.6875f, 0.481481492519378662109375f), float2(0.4375f, 0.8148148059844970703125f), float2(0.9375f, 0.2592592537403106689453125f), float2(0.03125f, 0.59259259700775146484375f) };

ByteAddressBuffer _386 : register(t1, space0);
ByteAddressBuffer _439 : register(t8, space0);
ByteAddressBuffer _569 : register(t6, space0);
ByteAddressBuffer _593 : register(t7, space0);
RWByteAddressBuffer _610 : register(u0, space0);
ByteAddressBuffer _746 : register(t10, space0);
ByteAddressBuffer _809 : register(t2, space0);
ByteAddressBuffer _813 : register(t3, space0);
ByteAddressBuffer _961 : register(t4, space0);
ByteAddressBuffer _1356 : register(t5, space0);
ByteAddressBuffer _2230 : register(t9, space0);
RWByteAddressBuffer _2359 : register(u1, space0);
ByteAddressBuffer _2485 : register(t11, space0);
RWByteAddressBuffer _2515 : register(u2, space0);
uniform RaytracingAccelerationStructure scene : register(t0, space0);

static uint3 gl_GlobalInvocationID;
struct SPIRV_Cross_Input
{
    uint3 gl_GlobalInvocationID : SV_DispatchThreadID;
};


float mod(float x, float y)
{
    return x - y * floor(x / y);
}

float2 mod(float2 x, float2 y)
{
    return x - y * floor(x / y);
}

float3 mod(float3 x, float3 y)
{
    return x - y * floor(x / y);
}

float4 mod(float4 x, float4 y)
{
    return x - y * floor(x / y);
}

uint hash(uint value)
{
    uint state = (value * 747796405u) + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

uint random_seed(uint x, uint y, uint z)
{
    uint param = z;
    uint param_1 = y ^ hash(param);
    uint param_2 = x ^ hash(param_1);
    return hash(param_2);
}

float randomize(inout uint value)
{
    uint param = value;
    value = hash(param);
    return float(value) / 4294967296.0f;
}

float3 sphere_uniform_direction(inout uint _noise)
{
    uint param = _noise;
    float _308 = randomize(param);
    _noise = param;
    float theta = 6.283185482025146484375f * _308;
    uint param_1 = _noise;
    float _314 = randomize(param_1);
    _noise = param_1;
    float z = 1.0f - (2.0f * _314);
    float sin_phi = sqrt(max(0.0f, (1.0f - z) * (1.0f + z)));
    return float3(sin_phi * cos(theta), sin_phi * sin(theta), z);
}

float3 unit(float3 v)
{
    float l = length(v);
    float3 _187;
    if (l > 0.0f)
    {
        _187 = v / l.xxx;
    }
    else
    {
        _187 = 0.0f.xxx;
    }
    return _187;
}

bool test(uint index, float3 from, float3 dir, float max_distance, float bias, inout float best, inout Hit hit)
{
    float3 p0 = _809.Load<float4>(_813.Load<uint>((index * 3u) * 4 + 0) * 32 + 0).xyz;
    float3 p1 = _809.Load<float4>(_813.Load<uint>(((index * 3u) + 1u) * 4 + 0) * 32 + 0).xyz;
    float3 p2 = _809.Load<float4>(_813.Load<uint>(((index * 3u) + 2u) * 4 + 0) * 32 + 0).xyz;
    float3 e0 = p1 - p0;
    float3 e1 = p0 - p2;
    float3 triangle_normal = cross(e1, e0);
    float n_dot_dir = dot(triangle_normal, dir);
    if (abs(n_dot_dir) < 9.9999997473787516355514526367188e-06f)
    {
        return false;
    }
    float3 e2 = (p0 - from) * (1.0f / n_dot_dir);
    float3 i = cross(dir, e2);
    float3 barycentric;
    barycentric.y = dot(i, e1);
    barycentric.z = dot(i, e0);
    barycentric.x = 1.0f - (barycentric.z + barycentric.y);
    float _distance = dot(triangle_normal, e2);
    bool _901 = (_distance > bias) && (_distance < max_distance);
    bool _907;
    if (_901)
    {
        _907 = barycentric.x >= 0.0f;
    }
    else
    {
        _907 = _901;
    }
    bool _913;
    if (_907)
    {
        _913 = barycentric.y >= 0.0f;
    }
    else
    {
        _913 = _907;
    }
    bool _919;
    if (_913)
    {
        _919 = barycentric.z >= 0.0f;
    }
    else
    {
        _919 = _913;
    }
    bool hits = _919;
    if (!hits)
    {
        return false;
    }
    float3 param = cross(p0 - p1, p0 - p2);
    float3 normal = unit(param) * (-1.0f);
    bool backface = dot(normal, dir) >= 0.0f;
    if (!backface)
    {
        _distance = max(bias, _distance - bias);
    }
    if (_distance >= best)
    {
        return false;
    }
    uint cull = _961.Load<uint>(index * 8 + 4);
    if (cull == 2u)
    {
        backface = false;
    }
    else
    {
        if (cull == 1u)
        {
            backface = !backface;
        }
    }
    hit.kind = backface ? 2u : 1u;
    best = _distance;
    hit._distance = _distance;
    hit._triangle = index;
    hit.barycentric = barycentric;
    return true;
}

Hit trace(float3 from, float3 to)
{
    RayQuery<RAY_FLAG_NONE> query;
    Hit hit;
    hit.kind = 0u;
    hit._distance = 0.0f;
    hit._triangle = 0u;
    hit.barycentric = 0.0f.xxx;
    float3 rel = to - from;
    float rel_len = length(rel);
    if (!(rel_len > 0.0f))
    {
        return hit;
    }
    float3 param = rel;
    float3 dir = unit(param);
    float best = 100000002004087734272.0f;
    RayDesc _1ident = {from, 0.0f, dir, rel_len};
    query.TraceRayInline(scene, 2u, 255u, _1ident);
    for (;;)
    {
        bool _1032 = query.Proceed();
        if (_1032)
        {
            int _1034 = query.CandidatePrimitiveIndex();
            uint index = uint(_1034);
            uint param_1 = index;
            float3 param_2 = from;
            float3 param_3 = dir;
            float param_4 = rel_len;
            float param_5 = _386.Load<float>(64);
            float param_6 = best;
            Hit param_7 = hit;
            bool _1053 = test(param_1, param_2, param_3, param_4, param_5, param_6, param_7);
            best = param_6;
            hit = param_7;
            bool _1061;
            if (_1053)
            {
                _1061 = hit.kind == 1u;
            }
            else
            {
                _1061 = _1053;
            }
            if (_1061)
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
    return hit;
}

int wrap(int i, int count)
{
    return int(mod(float(i), float(count)));
}

float3 environment_color(float3 ray_dir)
{
    float3 param = ray_dir;
    float3 sky_dir = unit(param);
    float s = atan2(sky_dir.x, sky_dir.z);
    float y = clamp(sky_dir.y, -1.0f, 1.0f);
    float t = atan2(sqrt((1.0f - y) * (1.0f + y)), y);
    if (s < 0.0f)
    {
        s += 6.283185482025146484375f;
    }
    int w = int(_386.Load<uint>(12));
    int h = int(_386.Load<uint>(16));
    float x = ((s / 6.283185482025146484375f) * float(w)) - 0.5f;
    float yy = ((t / 3.1415927410125732421875f) * float(h)) - 0.5f;
    float fx = floor(x);
    float fy = floor(yy);
    float tx = x - fx;
    float ty = yy - fy;
  )hlsl",
    R"hlsl(  int param_1 = int(fx);
    int param_2 = w;
    int x0 = wrap(param_1, param_2);
    int param_3 = int(fy);
    int param_4 = h;
    int y0 = wrap(param_3, param_4);
    int param_5 = x0 + 1;
    int param_6 = w;
    int x1 = wrap(param_5, param_6);
    int param_7 = y0 + 1;
    int param_8 = h;
    int y1 = wrap(param_7, param_8);
    float4 ta = _746.Load<float4>(((y0 * w) + x0) * 16 + 0);
    float4 tb = _746.Load<float4>(((y0 * w) + x1) * 16 + 0);
    float4 tc = _746.Load<float4>(((y1 * w) + x0) * 16 + 0);
    float4 td = _746.Load<float4>(((y1 * w) + x1) * 16 + 0);
    float4 top = ta + ((tb - ta) * tx);
    float4 bottom = tc + ((td - tc) * tx);
    return (top + ((bottom - top) * ty)).xyz;
}

Surface surface_of(Hit hit)
{
    Vertex _1077;
    _1077.position_u = _809.Load<float4>(_813.Load<uint>((hit._triangle * 3u) * 4 + 0) * 32 + 0);
    _1077.normal_v = _809.Load<float4>(_813.Load<uint>((hit._triangle * 3u) * 4 + 0) * 32 + 16);
    Vertex _1078;
    _1078.position_u = _1077.position_u;
    _1078.normal_v = _1077.normal_v;
    Vertex a = _1078;
    Vertex _1087;
    _1087.position_u = _809.Load<float4>(_813.Load<uint>(((hit._triangle * 3u) + 1u) * 4 + 0) * 32 + 0);
    _1087.normal_v = _809.Load<float4>(_813.Load<uint>(((hit._triangle * 3u) + 1u) * 4 + 0) * 32 + 16);
    Vertex _1088;
    _1088.position_u = _1087.position_u;
    _1088.normal_v = _1087.normal_v;
    Vertex b = _1088;
    Vertex _1097;
    _1097.position_u = _809.Load<float4>(_813.Load<uint>(((hit._triangle * 3u) + 2u) * 4 + 0) * 32 + 0);
    _1097.normal_v = _809.Load<float4>(_813.Load<uint>(((hit._triangle * 3u) + 2u) * 4 + 0) * 32 + 16);
    Vertex _1098;
    _1098.position_u = _1097.position_u;
    _1098.normal_v = _1097.normal_v;
    Vertex c = _1098;
    float3 w = hit.barycentric;
    Surface s;
    s.u = ((w.x * a.position_u.w) + (w.y * b.position_u.w)) + (w.z * c.position_u.w);
    s.v = ((w.x * a.normal_v.w) + (w.y * b.normal_v.w)) + (w.z * c.normal_v.w);
    s.position = ((a.position_u.xyz * w.x) + (b.position_u.xyz * w.y)) + (c.position_u.xyz * w.z);
    s.normal = ((a.normal_v.xyz * w.x) + (b.normal_v.xyz * w.y)) + (c.normal_v.xyz * w.z);
    s.slice = int(_961.Load<uint>(hit._triangle * 8 + 0));
    return s;
}

uint texel_at(int slice, int x, int y)
{
    return uint((((slice * int(_386.Load<uint>(4))) + y) * int(_386.Load<uint>(0))) + x);
}

float4 sample_atlas(uint layer, int slice, float u, float v)
{
    float x = (u * float(_386.Load<uint>(0))) - 0.5f;
    float y = (v * float(_386.Load<uint>(4))) - 0.5f;
    float fx = floor(x);
    float fy = floor(y);
    float tx = x - fx;
    float ty = y - fy;
    int param = int(fx);
    int param_1 = int(_386.Load<uint>(0));
    int x0 = wrap(param, param_1);
    int param_2 = int(fy);
    int param_3 = int(_386.Load<uint>(4));
    int y0 = wrap(param_2, param_3);
    int param_4 = x0 + 1;
    int param_5 = int(_386.Load<uint>(0));
    int x1 = wrap(param_4, param_5);
    int param_6 = y0 + 1;
    int param_7 = int(_386.Load<uint>(4));
    int y1 = wrap(param_6, param_7);
    int param_8 = slice;
    int param_9 = x0;
    int param_10 = y0;
    uint a = texel_at(param_8, param_9, param_10);
    int param_11 = slice;
    int param_12 = x1;
    int param_13 = y0;
    uint b = texel_at(param_11, param_12, param_13);
    int param_14 = slice;
    int param_15 = x0;
    int param_16 = y1;
    uint c = texel_at(param_14, param_15, param_16);
    int param_17 = slice;
    int param_18 = x1;
    int param_19 = y1;
    uint d = texel_at(param_17, param_18, param_19);
    float4 ta;
    float4 tb;
    float4 tc;
    float4 td;
    if (layer == 0u)
    {
        ta = _569.Load<float4>(a * 16 + 0);
        tb = _569.Load<float4>(b * 16 + 0);
        tc = _569.Load<float4>(c * 16 + 0);
        td = _569.Load<float4>(d * 16 + 0);
    }
    else
    {
        if (layer == 1u)
        {
            ta = _593.Load<float4>(a * 16 + 0);
            tb = _593.Load<float4>(b * 16 + 0);
            tc = _593.Load<float4>(c * 16 + 0);
            td = _593.Load<float4>(d * 16 + 0);
        }
        else
        {
            ta = _610.Load<float4>(a * 16 + 0);
            tb = _610.Load<float4>(b * 16 + 0);
            tc = _610.Load<float4>(c * 16 + 0);
            td = _610.Load<float4>(d * 16 + 0);
        }
    }
    float4 top = ta + ((tb - ta) * tx);
    float4 bottom = tc + ((td - tc) * tx);
    return top + ((bottom - top) * ty);
}

float power(float base, float exponent)
{
    float _214;
    if (base > 0.0f)
    {
        _214 = exp(exponent * log(base));
    }
    else
    {
        _214 = 0.0f;
    }
    return _214;
}

float omni_attenuation(float _distance, float inv_range, float decay)
{
    float nd = _distance * inv_range;
    nd *= nd;
    nd *= nd;
    nd = max(1.0f - nd, 0.0f);
    nd *= nd;
    float param = max(_distance, 9.9999997473787516355514526367188e-05f);
    float param_1 = -decay;
    return nd * power(param, param_1);
}

float2 vogel_disk(float i, float rotation, float sample_count_sqrt)
{
    float r = sqrt(i + 0.5f) / sample_count_sqrt;
    float theta = (i * 2.400000095367431640625f) + rotation;
    return float2(cos(theta) * r, sin(theta) * r);
}

float4 shadow_ray(float3 from, float3 to, float3 light_dir, float3 light_color, bool count, inout uint hits)
{
    float power_left = 0.0f;
    float3 color = light_color;
    bool did_hit = false;
    float3 origin = from;
    for (uint iter = 0u; iter < 8u; iter++)
    {
        float3 param = origin;
        float3 param_1 = to;
        Hit _1261 = trace(param, param_1);
        Hit hit = _1261;
        if (hit.kind == 0u)
        {
            if (!did_hit)
            {
                power_left = 1.0f;
            }
            if (count)
            {
                hits++;
            }
            break;
        }
        Hit param_2 = hit;
        Surface s = surface_of(param_2);
        uint param_3 = 0u;
        int param_4 = s.slice;
        float param_5 = s.u;
        float param_6 = s.v;
        float4 hit_albedo = sample_atlas(param_3, param_4, param_5, param_6);
        bool contribute = (hit.kind == 1u) || (!did_hit);
        if (!did_hit)
        {
            power_left = 1.0f;
            did_hit = true;
        }
        if (count)
        {
            hits++;
        }
        if (contribute)
        {
            color = lerp(color, color * hit_albedo.xyz, hit_albedo.w.xxx);
            power_left *= (1.0f - hit_albedo.w);
        }
        origin = s.position + (light_dir * _386.Load<float>(64));
        if ((power_left - 9.9999997473787516355514526367188e-06f) <= 0.0f)
        {
            break;
        }
    }
    return float4(power_left, color);
}

float3 direct_light(float3 position, float3 normal, uint index, bool soft_shadowing, inout uint _noise, float texel_size)
{
    Light _1360;
    _1360.position = _1356.Load<float4>(index * 80 + 0);
    _1360.direction = _1356.Load<float4>(index * 80 + 16);
    _1360.color = _1356.Load<float4>(index * 80 + 32);
    _1360.shape = _1356.Load<float4>(index * 80 + 48);
    _1360.more = _1356.Load<float4>(index * 80 + 64);
    Light _1361;
    _1361.position = _1360.position;
    _1361.direction = _1360.direction;
    _1361.color = _1360.color;
    _1361.shape = _1360.shape;
    _1361.more = _1360.more;
    Light light = _1361;
    uint type = uint(light.position.w);
    float light_size = light.shape.x;
    float range = light.shape.y;
    float shadow_blur = light.more.y;
    float dist = 0.0f;
    float attenuation = 1.0f;
    float disk_size = 0.0f;
    float3 light_pos;
    float3 light_dir;
    if (type == 0u)
    {
        light_pos = position - (light.direction.xyz * _386.Load<float>(76));
        float3 param = light_pos - position;
        light_dir = unit(param);
        dist = _386.Load<float>(76);
        disk_size = light_size;
    }
    else
    {
        light_pos = light.position.xyz;
        float3 param_1 = light_pos - position;
        light_dir = unit(param_1);)hlsl",
    R"hlsl(
        dist = length(position - light_pos);
        if (dist > range)
        {
            return 0.0f.xxx;
        }
        disk_size = light_size / dist;
        float param_2 = dist;
        float param_3 = 1.0f / range;
        float param_4 = light.shape.z;
        attenuation = omni_attenuation(param_2, param_3, param_4);
        if (type == 2u)
        {
            float3 param_5 = position - light_pos;
            float3 rel = unit(param_5);
            float cos_angle = dot(rel, light.direction.xyz);
            if (cos_angle < light.shape.w)
            {
                return 0.0f.xxx;
            }
            float scos = max(cos_angle, light.shape.w);
            float spot_rim = max(9.9999997473787516355514526367188e-05f, (1.0f - scos) / (1.0f - light.shape.w));
            float param_6 = spot_rim;
            float param_7 = light.more.x;
            attenuation *= (1.0f - power(param_6, param_7));
        }
    }
    attenuation *= max(0.0f, dot(normal, light_dir));
    if (attenuation <= 9.9999997473787516355514526367188e-05f)
    {
        return 0.0f.xxx;
    }
    float penumbra = 0.0f;
    float3 penumbra_color = 0.0f.xxx;
    uint unused = 0u;
    if (soft_shadowing)
    {
        bool use_soft_shadows = light_size > 0.0f;
        uint ray_count = 16u;
        uint _1500;
        if (use_soft_shadows)
        {
            _1500 = _386.Load<uint>(24);
        }
        else
        {
            _1500 = ray_count;
        }
        uint total_ray_count = _1500;
        uint shadowing_ray_count = max(1u, (_386.Load<uint>(24) / ray_count));
        float shadowing_ray_count_sqrt = sqrt(float(total_ray_count));
        float3 aux = (normal.y < 0.777000010013580322265625f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
        float3 param_8 = cross(normal, aux);
        float3 tangent = unit(param_8);
        float3 param_9 = cross(normal, tangent);
        float3 bitan = unit(param_9);
        float3 light_to_point = light_dir * (-1.0f);
        float3 light_aux = (light_to_point.y < 0.777000010013580322265625f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
        float3 param_10 = cross(light_to_point, light_aux);
        float3 light_to_point_tan = unit(param_10);
        float3 param_11 = cross(light_to_point, light_to_point_tan);
        float3 light_to_point_bitan = unit(param_11);
        float aa_power = 0.0f;
        for (uint i = 0u; i < ray_count; i++)
        {
            float2 halton = _1617[i];
            float2 disk_sample = float2(((halton.x - 0.5f) * texel_size) * shadow_blur, ((halton.y - 0.5f) * texel_size) * shadow_blur);
            float3 disk_aligned = (tangent * disk_sample.x) + (bitan * disk_sample.y);
            float3 origin = position - disk_aligned;
            float disk_length = sqrt((disk_sample.x * disk_sample.x) + (disk_sample.y * disk_sample.y));
            float power_sum = 0.0f;
            float3 light_color = 0.0f.xxx;
            uint power_accm = 0u;
            if (use_soft_shadows)
            {
                uint soft_shadow_hits = 0u;
                for (uint j = 0u; j < shadowing_ray_count; j++)
                {
                    bool _1683 = j > 0u;
                    bool _1690;
                    if (_1683)
                    {
                        _1690 = j == (shadowing_ray_count / 2u);
                    }
                    else
                    {
                        _1690 = _1683;
                    }
                    if (_1690)
                    {
                        if ((soft_shadow_hits == j) || (soft_shadow_hits == 0u))
                        {
                            break;
                        }
                    }
                    uint param_12 = _noise;
                    float _1705 = randomize(param_12);
                    _noise = param_12;
                    float a = (_1705 * 2.0f) * 3.1415927410125732421875f;
                    float vogel_index = float((total_ray_count - 1u) - ((i * shadowing_ray_count) + j));
                    float param_13 = vogel_index;
                    float param_14 = a;
                    float param_15 = shadowing_ray_count_sqrt;
                    float2 d = vogel_disk(param_13, param_14, param_15);
                    float2 light_disk = float2((d.x * disk_size) * shadow_blur, (d.y * disk_size) * shadow_blur);
                    float3 param_16 = (light_to_point + (light_to_point_tan * light_disk.x)) + (light_to_point_bitan * light_disk.y);
                    float3 light_disk_to_point = unit(param_16);
                    float3 param_17 = origin - (light_disk_to_point * (_386.Load<float>(64) + disk_length));
                    float3 param_18 = position - (light_disk_to_point * dist);
                    float3 param_19 = light_dir;
                    float3 param_20 = light.color.xyz;
                    bool param_21 = true;
                    uint param_22 = soft_shadow_hits;
                    float4 _1780 = shadow_ray(param_17, param_18, param_19, param_20, param_21, param_22);
                    soft_shadow_hits = param_22;
                    float4 shadow = _1780;
                    power_sum += shadow.x;
                    light_color += shadow.yzw;
                    power_accm++;
                }
            }
            else
            {
                float3 param_23 = light_pos - origin;
                float3 to_light = unit(param_23);
                float3 param_24 = origin + (to_light * (_386.Load<float>(64) + disk_length));
                float3 param_25 = light_pos;
                float3 param_26 = light_dir;
                float3 param_27 = light.color.xyz;
                bool param_28 = false;
                uint param_29 = unused;
                float4 _1822 = shadow_ray(param_24, param_25, param_26, param_27, param_28, param_29);
                unused = param_29;
                float4 shadow_1 = _1822;
                power_sum = shadow_1.x;
                light_color = shadow_1.yzw;
                power_accm = 1u;
            }
            aa_power += (power_sum / float(power_accm));
            penumbra_color += (light_color * (1.0f / float(power_accm)));
        }
        penumbra = aa_power / float(ray_count);
        penumbra_color *= (1.0f / float(ray_count));
    }
    else
    {
        float3 param_30 = position + (light_dir * _386.Load<float>(64));
        float3 param_31 = light_pos;
        float3 param_32 = light_dir;
        float3 param_33 = light.color.xyz;
        bool param_34 = false;
        uint param_35 = unused;
        float4 _1872 = shadow_ray(param_30, param_31, param_32, param_33, param_34, param_35);
        unused = param_35;
        float4 shadow_2 = _1872;
        penumbra = clamp(shadow_2.x, 0.0f, 1.0f);
        penumbra_color = shadow_2.yzw;
    }
    return penumbra_color * ((light.direction.w * attenuation) * penumbra);
}

float3 bounce_direct(Surface s, float3 position, float3 normal, inout uint _noise, float texel_size)
{
    if (_386.Load<uint>(48) != 0u)
    {
        uint param = 2u;
        int param_1 = s.slice;
        float param_2 = s.u;
        float param_3 = s.v;
        return sample_atlas(param, param_1, param_2, param_3).xyz;
    }
    float3 direct = 0.0f.xxx;
    for (uint i = 0u; i < _386.Load<uint>(20); i++)
    {
        float3 param_4 = position;
        float3 param_5 = normal;
        uint param_6 = i;
        bool param_7 = false;
        uint param_8 = _noise;
        float param_9 = texel_size;
        float3 _1930 = direct_light(param_4, param_5, param_6, param_7, param_8, param_9);
        _noise = param_8;
        float3 lit = _1930;
        direct += (lit * _1356.Load<float>(i * 80 + 44));
    }
    return direct * _386.Load<float>(72);
}

float max3(float3 v)
{
    return max(max(v.x, v.y), v.z);
}

float3 hemisphere_cosine_weighted_direction(inout uint _noise)
{
    uint param = _noise;
    float _276 = randomize(param);
    _noise = p)hlsl",
    R"hlsl(aram;
    float _noise1 = _276;
    uint param_1 = _noise;
    float _281 = randomize(param_1);
    _noise = param_1;
    float _noise2 = (_281 * 2.0f) * 3.1415927410125732421875f;
    return float3(sqrt(_noise1) * cos(_noise2), sqrt(_noise1) * sin(_noise2), sqrt(1.0f - _noise1));
}

float3 ray_dir_from_normal(float3 normal, inout uint _noise)
{
    float3 v0 = (abs(normal.z) < 0.999000012874603271484375f) ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 1.0f, 0.0f);
    float3 param = cross(v0, normal);
    float3 tangent = unit(param);
    float3 param_1 = cross(tangent, normal);
    float3 bitangent = unit(param_1);
    uint param_2 = _noise;
    float3 _362 = hemisphere_cosine_weighted_direction(param_2);
    _noise = param_2;
    float3 h = _362;
    return ((tangent * h.x) + (bitangent * h.y)) + (normal * h.z);
}

float3 indirect_light(float3 start, float3 start_dir, inout uint _noise, float texel_size)
{
    float3 position = start;
    float3 ray_dir = start_dir;
    int max_depth = max(int(_386.Load<uint>(28)), 1);
    int transparency_rays_left = 8;
    float3 throughput = 1.0f.xxx;
    float3 light = 0.0f.xxx;
    for (int depth = 0; depth < max_depth; depth++)
    {
        float3 param = position + (ray_dir * _386.Load<float>(64));
        float3 param_1 = position + (ray_dir * _386.Load<float>(76));
        Hit _1985 = trace(param, param_1);
        Hit hit = _1985;
        if (hit.kind == 0u)
        {
            float3 param_2 = ray_dir;
            light += (throughput * environment_color(param_2));
            break;
        }
        Hit param_3 = hit;
        Surface s = surface_of(param_3);
        position = s.position;
        float3 normal = s.normal;
        uint param_4 = 0u;
        int param_5 = s.slice;
        float param_6 = s.u;
        float param_7 = s.v;
        float4 albedo_alpha = sample_atlas(param_4, param_5, param_6, param_7);
        float alpha = albedo_alpha.w;
        if (hit.kind == 1u)
        {
            float3 prev_normal = ray_dir;
            Surface param_8 = s;
            float3 param_9 = position;
            float3 param_10 = normal;
            uint param_11 = _noise;
            float param_12 = texel_size;
            float3 _2041 = bounce_direct(param_8, param_9, param_10, param_11, param_12);
            _noise = param_11;
            float3 direct = _2041;
            uint param_13 = 1u;
            int param_14 = s.slice;
            float param_15 = s.u;
            float param_16 = s.v;
            float3 emissive = sample_atlas(param_13, param_14, param_15, param_16).xyz * _386.Load<float>(72);
            light += ((throughput * emissive) * alpha);
            throughput = lerp(throughput, throughput * albedo_alpha.xyz, alpha.xxx);
            light += ((throughput * direct) * (_386.Load<float>(80) * alpha));
            if (alpha < 1.0f)
            {
                transparency_rays_left--;
                depth--;
                if (transparency_rays_left <= 0)
                {
                    break;
                }
                float pa = alpha * alpha;
                uint param_17 = _noise;
                float _2104 = randomize(param_17);
                _noise = param_17;
                if (_2104 > pa)
                {
                    normal = prev_normal;
                }
                position += (normal * _386.Load<float>(64));
            }
            float3 param_18 = throughput;
            float p = max3(param_18);
            uint param_19 = _noise;
            float _2123 = randomize(param_19);
            _noise = param_19;
            if (_2123 > p)
            {
                break;
            }
            throughput *= (1.0f / p);
            float3 param_20 = normal;
            uint param_21 = _noise;
            float3 _2138 = ray_dir_from_normal(param_20, param_21);
            _noise = param_21;
            ray_dir = _2138;
            continue;
        }
        transparency_rays_left--;
        depth--;
        if (transparency_rays_left <= 0)
        {
            break;
        }
        Surface param_22 = s;
        float3 param_23 = position;
        float3 param_24 = normal;
        uint param_25 = _noise;
        float param_26 = texel_size;
        float3 _2161 = bounce_direct(param_22, param_23, param_24, param_25, param_26);
        _noise = param_25;
        float3 direct_1 = _2161;
        uint param_27 = 1u;
        int param_28 = s.slice;
        float param_29 = s.u;
        float param_30 = s.v;
        float3 emissive_1 = sample_atlas(param_27, param_28, param_29, param_30).xyz * _386.Load<float>(72);
        light += ((throughput * emissive_1) * alpha);
        throughput = lerp(lerp(throughput, throughput * albedo_alpha.xyz, alpha.xxx), 0.0f.xxx, alpha.xxx);
        light += ((throughput * direct_1) * (_386.Load<float>(80) * alpha));
        position += (ray_dir * _386.Load<float>(64));
    }
    return light;
}

void probe_pass(uint probe)
{
    float3 position = _2485.Load<float4>(probe * 16 + 0).xyz;
    uint param = _386.Load<uint>(36);
    uint param_1 = probe;
    uint param_2 = 49502741u;
    uint _noise = random_seed(param, param_1, param_2);
    float3 sums[9];
    for (uint j = 0u; j < 9u; j++)
    {
        sums[j] = _2515.Load<float4>(((probe * 9u) + j) * 16 + 0).xyz;
    }
    for (uint i = _386.Load<uint>(36); i < _386.Load<uint>(40); i++)
    {
        uint param_3 = _noise;
        float3 _2541 = sphere_uniform_direction(param_3);
        _noise = param_3;
        float3 d = _2541;
        float3 ray_dir = ((_386.Load<float4>(96).xyz * d.x) + (_386.Load<float4>(112).xyz * d.y)) + (_386.Load<float4>(128).xyz * d.z);
        float3 param_4 = position;
        float3 param_5 = ray_dir;
        uint param_6 = _noise;
        float param_7 = 0.0f;
        float3 _2573 = indirect_light(param_4, param_5, param_6, param_7);
        _noise = param_6;
        float3 light = _2573;
        float _2631[9] = { 0.2820949852466583251953125f, 0.48860299587249755859375f * d.y, 0.48860299587249755859375f * d.z, 0.48860299587249755859375f * d.x, (1.09254801273345947265625f * d.x) * d.y, (1.09254801273345947265625f * d.y) * d.z, 0.3153919875621795654296875f * (((3.0f * d.z) * d.z) - 1.0f), (1.09254801273345947265625f * d.x) * d.z, 0.546274006366729736328125f * ((d.x * d.x) - (d.y * d.y)) };
        float c[9] = _2631;
        for (uint j_1 = 0u; j_1 < 9u; j_1++)
        {
            sums[j_1] += (light * c[j_1]);
        }
    }
    for (uint j_2 = 0u; j_2 < 9u; j_2++)
    {
        _2515.Store<float4>(((probe * 9u) + j_2) * 16 + 0, float4(sums[j_2], 0.0f));
    }
}

bool inside(int x, int y)
{
    bool _408 = (x >= 0) && (y >= 0);
    bool _416;
    if (_408)
    {
        _416 = x < int(_386.Load<uint>(0));
    }
    else
    {
        _416 = _408;
    }
    bool _424;
    if (_416)
    {
        _424 = y < int(_386.Load<uint>(4));
    }
    else
    {
        _424 = _416;
    }
    return _424;
}

float4 fetch_position(int slice, int x, int y)
{
    int param = x;
    int param_1 = y;
    float4 _433;
    if (inside(param, param_1))
    {
        int param_2 = slice;
        int param_3 = x;
        int param_4 = y;
        _433 = _439.Load<float4>(texel_at(param_2, param_3, param_4) * 16 + 0);
    }
    else
    {
        _433 = 0.0f.xxxx;
    }
    return _433;
}

void direct_pass(int slice, int x, int y)
{
    int param = slice;
    int param_1 = x;
    int param_2 = y;
    uint at = texel_at(param, param_1, param_2);
    float3 normal = _2230.Load<float4>(at * 16 + 0).xyz;
    if (length(normal) < 0.5f)
    {
        return;
    }
    float3 position = _439.Load<float4>(at * 16 + 0).xyz;
    int param_3 = slice;
    int param_4 = x + 1;
    int param_5 = y;
    float4 neighbor = fetch_position(param_3, param_4, param_5);
    if (neighbor.w < 0.001000000047497451305389404296875f)
    {
        int param_6 = slice;
        int param_7 = x - 1;
        int param_8 = y;
        float4 left = fetch_position(param_6,)hlsl",
    R"hlsl( param_7, param_8);
        neighbor = float4(left.xyz, neighbor.w);
    }
    float texel_size = length(position - neighbor.xyz) * _386.Load<float>(68);
    float3 light_for_texture = 0.0f.xxx;
    float3 light_for_bounces = 0.0f.xxx;
    uint param_9 = uint(x);
    uint param_10 = uint(y);
    uint param_11 = 43573547u;
    uint _noise = random_seed(param_9, param_10, param_11);
    for (uint i = 0u; i < _386.Load<uint>(20); i++)
    {
        float3 param_12 = position;
        float3 param_13 = normal;
        uint param_14 = i;
        bool param_15 = true;
        uint param_16 = _noise;
        float param_17 = texel_size;
        float3 _2321 = direct_light(param_12, param_13, param_14, param_15, param_16, param_17);
        _noise = param_16;
        float3 lit = _2321;
        if (_1356.Load<float>(i * 80 + 72) != 0.0f)
        {
            light_for_texture += lit;
        }
        light_for_bounces += (lit * _1356.Load<float>(i * 80 + 44));
    }
    light_for_bounces *= _386.Load<float>(72);
    light_for_texture *= _386.Load<float>(72);
    _610.Store<float4>(at * 16 + 0, float4(light_for_bounces, 1.0f));
    _2359.Store<float4>(at * 16 + 0, float4(light_for_texture, 1.0f));
}

void bounce_pass(int slice, int x, int y)
{
    int param = slice;
    int param_1 = x;
    int param_2 = y;
    uint at = texel_at(param, param_1, param_2);
    float3 normal = _2230.Load<float4>(at * 16 + 0).xyz;
    if (length(normal) < 0.5f)
    {
        return;
    }
    float3 position = _439.Load<float4>(at * 16 + 0).xyz;
    int neighbor_offset = (x < (int(_386.Load<uint>(0)) - 1)) ? 1 : (-1);
    int param_3 = slice;
    int param_4 = x + neighbor_offset;
    int param_5 = y;
    float texel_size = length(position - fetch_position(param_3, param_4, param_5).xyz);
    uint param_6 = _386.Load<uint>(36);
    uint param_7 = uint(x);
    uint param_8 = uint(y);
    uint _noise = random_seed(param_6, param_7, param_8);
    float3 light_accum = 0.0f.xxx;
    for (uint i = _386.Load<uint>(36); i < _386.Load<uint>(40); i++)
    {
        float3 param_9 = normal;
        uint param_10 = _noise;
        float3 _2443 = ray_dir_from_normal(param_9, param_10);
        _noise = param_10;
        float3 ray_dir = _2443;
        float3 param_11 = position;
        float3 param_12 = ray_dir;
        uint param_13 = _noise;
        float param_14 = texel_size;
        float3 _2454 = indirect_light(param_11, param_12, param_13, param_14);
        _noise = param_13;
        light_accum += _2454;
    }
    float3 added = light_accum * (1.0f / float(_386.Load<uint>(24)));
    _2359.Store<float4>(at * 16 + 0, float4(_2359.Load<float4>(at * 16 + 0).xyz + added, _2359.Load<float>(at * 16 + 12)));
}

void mesh_occlusion_pass(int x, int y)
{
    int param = 0;
    int param_1 = x;
    int param_2 = y;
    uint at = texel_at(param, param_1, param_2);
    float3 normal = _2230.Load<float4>(at * 16 + 0).xyz;
    if (length(normal) < 0.5f)
    {
        return;
    }
    float3 position = _439.Load<float4>(at * 16 + 0).xyz;
    uint rays = max(_386.Load<uint>(24), 1u);
    uint param_3 = uint(x);
    uint param_4 = uint(y);
    uint param_5 = 1u;
    uint _noise = random_seed(param_3, param_4, param_5);
    float open = 0.0f;
    for (uint i = 0u; i < rays; i++)
    {
        float3 param_6 = normal;
        uint param_7 = _noise;
        float3 _2728 = ray_dir_from_normal(param_6, param_7);
        _noise = param_7;
        float3 ray_dir = _2728;
        float3 param_8 = position;
        float3 param_9 = position + (ray_dir * _386.Load<float>(84));
        Hit _2739 = trace(param_8, param_9);
        if (_2739.kind == 0u)
        {
            open += 1.0f;
        }
    }
    uint param_10 = uint(x);
    uint param_11 = uint(y);
    uint param_12 = 2u;
    _noise = random_seed(param_10, param_11, param_12);
    float sky = 0.0f;
    for (uint i_1 = 0u; i_1 < rays; i_1++)
    {
        float3 param_13 = normal;
        uint param_14 = _noise;
        float3 _2771 = ray_dir_from_normal(param_13, param_14);
        _noise = param_14;
        float3 ray_dir_1 = _2771;
        bool _2775 = ray_dir_1.y > 0.0f;
        bool _2790;
        if (_2775)
        {
            float3 param_15 = position;
            float3 param_16 = position + (ray_dir_1 * _386.Load<float>(76));
            Hit _2787 = trace(param_15, param_16);
            _2790 = _2787.kind == 0u;
        }
        else
        {
            _2790 = _2775;
        }
        if (_2790)
        {
            sky += 1.0f;
        }
    }
    uint param_17 = uint(x);
    uint param_18 = uint(y);
    uint param_19 = 3u;
    _noise = random_seed(param_17, param_18, param_19);
    float through = 0.0f;
    float _2837;
    for (uint i_2 = 0u; i_2 < rays; i_2++)
    {
        float3 param_20 = normal * (-1.0f);
        uint param_21 = _noise;
        float3 _2821 = ray_dir_from_normal(param_20, param_21);
        _noise = param_21;
        float3 ray_dir_2 = _2821;
        float3 param_22 = position;
        float3 param_23 = position + (ray_dir_2 * _386.Load<float>(88));
        Hit _2833 = trace(param_22, param_23);
        Hit hit = _2833;
        if (hit.kind == 0u)
        {
            _2837 = _386.Load<float>(88);
        }
        else
        {
            _2837 = min(hit._distance, _386.Load<float>(88));
        }
        through += _2837;
    }
    float count = float(rays);
    _610.Store<float4>(at * 16 + 0, float4(open / count, sky / count, through / (count * _386.Load<float>(88)), 1.0f));
}

void mesh_hits_pass(int x, int y)
{
    int param = 0;
    int param_1 = x;
    int param_2 = y;
    uint at = texel_at(param, param_1, param_2);
    float3 normal = _2230.Load<float4>(at * 16 + 0).xyz;
    if (length(normal) < 0.5f)
    {
        return;
    }
    float3 position = _439.Load<float4>(at * 16 + 0).xyz;
    float3 outside = position + (normal * _386.Load<float>(92));
    float3 param_3 = outside;
    float3 param_4 = position - (normal * _386.Load<float>(92));
    Hit _2911 = trace(param_3, param_4);
    Hit hit = _2911;
    if (hit.kind == 0u)
    {
        _610.Store<float4>(at * 16 + 0, 0.0f.xxxx);
        return;
    }
    _610.Store<float4>(at * 16 + 0, float4(float(hit._triangle + 1u), hit.barycentric.y, hit.barycentric.z, hit._distance));
}

void comp_main()
{
    uint id = gl_GlobalInvocationID.x;
    if (_2941)
    {
        if (id < _386.Load<uint>(44))
        {
            uint param = id;
            probe_pass(param);
        }
        return;
    }
    id += _386.Load<uint>(52);
    if (id >= _386.Load<uint>(56))
    {
        return;
    }
    int x = int(id % _386.Load<uint>(0));
    int y = int(id / _386.Load<uint>(0));
    if (_2977)
    {
        int param_1 = int(_386.Load<uint>(32));
        int param_2 = x;
        int param_3 = y;
        direct_pass(param_1, param_2, param_3);
    }
    else
    {
        if (_2990)
        {
            int param_4 = int(_386.Load<uint>(32));
            int param_5 = x;
            int param_6 = y;
            bounce_pass(param_4, param_5, param_6);
        }
        else
        {
            if (_3003)
            {
                int param_7 = x;
                int param_8 = y;
                mesh_occlusion_pass(param_7, param_8);
            }
            else
            {
                int param_9 = x;
                int param_10 = y;
                mesh_hits_pass(param_9, param_10);
            }
        }
    }
}

[RootSignature("DescriptorTable(SRV(t0, numDescriptors = 12, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE), UAV(u0, numDescriptors = 3, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE))")]
[numthreads(64, 1, 1)]
void main(SPIRV_Cross_Input stage_input)
{
    gl_GlobalInvocationID = stage_input.gl_GlobalInvocationID;
    comp_main();
}
)hlsl"};

inline constexpr int kLightmapLightHlslSlots[][2] = {{0, -1}, {1, -1}, {2, -1}, {3, -1}, {4, -1}, {5, -1}, {6, -1}, {7, -1}, {8, -1}, {9, -1}, {10, -1}, {12, -1}, {13, -1}, {11, -1}, {14, -1}};

inline constexpr std::uint32_t kLightmapLightHlslSamplers = 0;

inline constexpr std::uint64_t kLightmapLightHlslFrom = 0xe11aa7bf35619c2eULL;

}
