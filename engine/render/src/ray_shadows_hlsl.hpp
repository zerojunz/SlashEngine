// clang-format off
// profile: cs_6_5
// passes: 1
#pragma once

#include <cstdint>

namespace slash::render::shaders {

inline constexpr const char* kRayShadowsHlsl[] = {
    R"hlsl(struct Light
{
    float4 place;
    float4 params;
    uint4 mask;
};

static const uint3 gl_WorkGroupSize = uint3(8u, 8u, 1u);

static const float4 _256[2] = { 1.0f.xxxx, 1.0f.xxxx };

cbuffer Frame : register(b0, space0)
{
    row_major float4x4 _174_to_world : packoffset(c0);
    float4 _174_view_rows[3] : packoffset(c4);
    uint4 _174_size : packoffset(c7);
    uint4 _174_options : packoffset(c8);
    float4 _174_occlusion : packoffset(c9);
    Light _174_lights[8] : packoffset(c10);
};

ByteAddressBuffer _210 : register(t3, space0);
uniform RaytracingAccelerationStructure scene : register(t0, space0);
Texture2D<float4> depth_texture : register(t1, space0);
SamplerState _depth_texture_sampler : register(s0, space0);
Texture2D<float4> normal_texture : register(t2, space0);
SamplerState _normal_texture_sampler : register(s1, space0);
RWTexture2D<float4> low : register(u0, space0);
RWTexture2D<float4> high : register(u1, space0);
RWTexture2D<float4> occlusion_image : register(u2, space0);

static uint3 gl_GlobalInvocationID;
struct SPIRV_Cross_Input
{
    uint3 gl_GlobalInvocationID : SV_DispatchThreadID;
};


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

float3 disk_point(float3 n, float r, float u, float v)
{
    float3 param = n;
    float3 param_1;
    float3 param_2;
    basis(param, param_1, param_2);
    float3 t = param_1;
    float3 b = param_2;
    float reach = sqrt(u) * r;
    float turn = 6.283185482025146484375f * v;
    return (t * (reach * cos(turn))) + (b * (reach * sin(turn)));
}

bool blocked(float3 origin, float3 direction, float _distance, uint caster_mask)
{
    RayQuery<RAY_FLAG_NONE> query;
    uint flags = 4u;
    if (_174_options.x != 0u)
    {
        flags |= 1u;
    }
    RayDesc _1ident = {origin, 0.0f, direction, _distance};
    query.TraceRayInline(scene, flags, 2u, _1ident);
    for (;;)
    {
        bool _201 = query.Proceed();
        if (_201)
        {
            int _205 = query.CandidateInstanceID();
            uint draw = uint(_205);
            if ((_210.Load<uint>(draw * 4 + 0) & caster_mask) != 0u)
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
    uint _222 = query.CommittedStatus();
    return _222 != 0u;
}

void comp_main()
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _239 = pixel.x >= _174_size.x;
    bool _248;
    if (!_239)
    {
        _248 = pixel.y >= _174_size.y;
    }
    else
    {
        _248 = _239;
    }
    if (_248)
    {
        return;
    }
    float4 visible[2] = _256;
    float ao = 1.0f;
    float depth = depth_texture.Load(int3(int2(pixel), 0)).x;
    if (depth > 0.0f)
    {
        float2 ndc = float2((((float(pixel.x) + 0.5f) / float(_174_size.x)) * 2.0f) - 1.0f, 1.0f - (((float(pixel.y) + 0.5f) / float(_174_size.y)) * 2.0f));
        float4 clip = mul(float4(ndc, depth, 1.0f), _174_to_world);
        float3 world = clip.xyz / clip.w.xxx;
        float3 seen = float3(dot(_174_view_rows[0].xyz, world) + _174_view_rows[0].w, dot(_174_view_rows[1].xyz, world) + _174_view_rows[1].w, dot(_174_view_rows[2].xyz, world) + _174_view_rows[2].w);
        float3 normal = (normal_texture.Load(int3(int2(pixel), 0)).xyz * 2.0f) - 1.0f.xxx;
        if (dot(normal, seen) > 0.0f)
        {
            normal = -normal;
        }
        float3 origin = world;
        float normal_size = length(normal);
        float3 out_normal = 0.0f.xxx;
        if (normal_size > 0.0f)
        {
            out_normal = ((_174_view_rows[0].xyz * (normal.x / normal_size)) + (_174_view_rows[1].xyz * (normal.y / normal_size))) + (_174_view_rows[2].xyz * (normal.z / normal_size));
            origin += (out_normal * ((0.0030000000260770320892333984375f * length(seen)) + 0.00200000009499490261077880859375f));
        }
        bool _417 = (_174_options.y != 0u) && (normal_size > 0.0f);
        bool _424;
        if (_417)
        {
            _424 = _174_occlusion.x > 0.0f;
        }
        else
        {
            _424 = _417;
        }
        if (_424)
        {
            uint samples = uint(_174_occlusion.z);
            uint param = 160u;
            uint _442 = mix_bits(param);
            uint param_1 = ((pixel.y * _174_size.x) + pixel.x) ^ _442;
            uint _445 = mix_bits(param_1);
            uint seed = _445;
            uint stopped = 0u;
            for (uint s = 0u; s < samples; s++)
            {
                uint param_2 = seed;
                float u = frac(unit_of(param_2) + (float(s) * 0.75487768650054931640625f));
                uint param_3 = seed;
                uint _469 = mix_bits(param_3);
                uint param_4 = _469;
                float v = frac(unit_of(param_4) + (float(s) * 0.56984031200408935546875f));
                float3 param_5 = out_normal;
                float param_6 = 1.0f;
                float param_7 = u;
                float param_8 = v;
                float3 way = normalize(disk_point(param_5, param_6, param_7, param_8) + (out_normal * sqrt(max(0.0f, 1.0f - u))));
                float3 param_9 = origin;
                float3 param_10 = way;
                float param_11 = _174_occlusion.x;
                uint param_12 = 4294967295u;
                bool _504 = blocked(param_9, param_10, param_11, param_12);
                if (_504)
                {
                    stopped++;
                }
            }
            float share = float(stopped) / float(samples);
            ao = exp(_174_occlusion.y * log(1.0f - min(_174_occlusion.w * share, 0.980000019073486328125f)));
        }
        float3 direction;
        float _distance;
        for (uint k = 0u; k < _174_size.w; k++)
        {
            Light _547;
            _547.place = _174_lights[k].place;
            _547.params = _174_lights[k].params;
            _547.mask = _174_lights[k].mask;
            Light light = _547;
            uint slot = uint(light.params.z);
            uint param_13 = slot;
            uint _563 = mix_bits(param_13);
            uint param_14 = ((pixel.y * _174_size.x) + pixel.x) ^ _563;
            uint _566 = mix_bits(param_14);
            uint seed_1 = _566;
            uint hits = 0u;
            for (uint s_1 = 0u; s_1 < _174_size.z; s_1++)
            {
                uint param_15 = seed_1;
                float u_1 = frac(unit_of(param_15) + (float(s_1) * 0.75487768650054931640625f));
                uint param_16 = seed_1;
                uint _590 = mix_bits(param_16);
                uint param_17 = _590;
                float v_1 = frac(unit_of(param_17) + (float(s_1) * 0.56984031200408935546875f));
                if (light.params.y != 0.0f)
                {
                    direction = light.place.xyz;
                    if (light.place.w > 0.0f)
                    {
                        float3 param_18 = direction;
                        float param_19 = light.place.w;
                        float param_20 = u_1;
                        float param_21 = v_1;
                        direction = normalize(direction + disk_point(param_18, param_19, param_20, param_21));
                    }
                    _distance = 3.4028234663852885981170418348452e+38f;
                }
                else
                {
                    float3 target = light.place.xyz;
                    float3 to = target - origin;
                    float reach = length(to);
                    if (!(re)hlsl",
    R"hlsl(ach > 0.0f))
                    {
                        continue;
                    }
                    if (light.place.w > 0.0f)
                    {
                        float3 param_22 = to / reach.xxx;
                        float param_23 = light.place.w;
                        float param_24 = u_1;
                        float param_25 = v_1;
                        target += disk_point(param_22, param_23, param_24, param_25);
                    }
                    float3 way_1 = target - origin;
                    _distance = length(way_1);
                    if (!(_distance > 0.0f))
                    {
                        continue;
                    }
                    direction = way_1 / _distance.xxx;
                    _distance *= 0.99989998340606689453125f;
                }
                float3 param_26 = origin;
                float3 param_27 = direction;
                float param_28 = _distance;
                uint param_29 = light.mask.x;
                bool _693 = blocked(param_26, param_27, param_28, param_29);
                if (_693)
                {
                    hits++;
                }
            }
            float share_1 = float(hits) / float(_174_size.z);
            visible[slot >> 2u][slot & 3u] = 1.0f - (light.params.x * share_1);
        }
    }
    low[int2(pixel)] = visible[0];
    high[int2(pixel)] = visible[1];
    if (_174_options.y != 0u)
    {
        occlusion_image[int2(pixel)] = float4(ao, ao, ao, 1.0f);
    }
}

[RootSignature("DescriptorTable(CBV(b0, numDescriptors = 1, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE), SRV(t0, numDescriptors = 4, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE), UAV(u0, numDescriptors = 3, flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE)), DescriptorTable(Sampler(s0, numDescriptors = 2, flags = DESCRIPTORS_VOLATILE))")]
[numthreads(8, 8, 1)]
void main(SPIRV_Cross_Input stage_input)
{
    gl_GlobalInvocationID = stage_input.gl_GlobalInvocationID;
    comp_main();
}
)hlsl"};

inline constexpr int kRayShadowsHlslSlots[][2] = {{1, -1}, {2, 0}, {3, 1}, {5, -1}, {6, -1}, {0, -1}, {4, -1}, {7, -1}};

inline constexpr std::uint32_t kRayShadowsHlslSamplers = 2;

inline constexpr std::uint64_t kRayShadowsHlslFrom = 0xc32f97927d9b64ffULL;

}
