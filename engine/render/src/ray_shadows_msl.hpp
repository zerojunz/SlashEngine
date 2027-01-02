// clang-format off
#pragma once

#include <cstdint>

namespace slash::render::shaders {

inline constexpr const char* kRayShadowsMsl[] = {
    R"msl(#pragma clang diagnostic ignored "-Wmissing-prototypes"
#pragma clang diagnostic ignored "-Wmissing-braces"

#include <metal_stdlib>
#include <simd/simd.h>
#if __METAL_VERSION__ >= 230
#include <metal_raytracing>
using namespace metal::raytracing;
#endif

using namespace metal;

template<typename T, size_t Num>
struct spvUnsafeArray
{
    T elements[Num ? Num : 1];
    
    thread T& operator [] (size_t pos) thread
    {
        return elements[pos];
    }
    constexpr const thread T& operator [] (size_t pos) const thread
    {
        return elements[pos];
    }
    
    device T& operator [] (size_t pos) device
    {
        return elements[pos];
    }
    constexpr const device T& operator [] (size_t pos) const device
    {
        return elements[pos];
    }
    
    constexpr const constant T& operator [] (size_t pos) const constant
    {
        return elements[pos];
    }
    
    threadgroup T& operator [] (size_t pos) threadgroup
    {
        return elements[pos];
    }
    constexpr const threadgroup T& operator [] (size_t pos) const threadgroup
    {
        return elements[pos];
    }
};

intersection_params spvMakeIntersectionParams(uint flags)
{
    intersection_params ip;
    if ((flags & 1) != 0)
        ip.force_opacity(forced_opacity::opaque);
    if ((flags & 2) != 0)
        ip.force_opacity(forced_opacity::non_opaque);
    if ((flags & 4) != 0)
        ip.accept_any_intersection(true);
    if ((flags & 16) != 0)
        ip.set_triangle_cull_mode(triangle_cull_mode::back);
    if ((flags & 32) != 0)
        ip.set_triangle_cull_mode(triangle_cull_mode::front);
    if ((flags & 64) != 0)
        ip.set_opacity_cull_mode(opacity_cull_mode::opaque);
    if ((flags & 128) != 0)
        ip.set_opacity_cull_mode(opacity_cull_mode::non_opaque);
    if ((flags & 256) != 0)
        ip.set_geometry_cull_mode(geometry_cull_mode::triangle);
    if ((flags & 512) != 0)
        ip.set_geometry_cull_mode(geometry_cull_mode::bounding_box);
    return ip;
}

struct Light
{
    float4 place;
    float4 params;
    uint4 mask;
};

struct Frame
{
    float4x4 to_world;
    float4 view_rows[3];
    uint4 size;
    uint4 options;
    float4 occlusion;
    Light lights[8];
};

struct Draws
{
    uint draw_layers[1];
};

struct Light_1
{
    float4 place;
    float4 params;
    uint4 mask;
};

constant uint3 gl_WorkGroupSize [[maybe_unused]] = uint3(8u, 8u, 1u);

struct spvDescriptorSetBuffer0
{
    raytracing::acceleration_structure<raytracing::instancing> scene [[id(0)]];
    depth2d<float> depth_texture [[id(1)]];
    sampler depth_textureSmplr [[id(2)]];
    texture2d<float> normal_texture [[id(3)]];
    sampler normal_textureSmplr [[id(4)]];
    texture2d<float, access::write> low [[id(5)]];
    texture2d<float, access::write> high [[id(6)]];
    constant Frame* m_174 [[id(7)]];
    const device Draws* m_210 [[id(8)]];
    texture2d<float, access::write> occlusion_image [[id(9)]];
};

constant spvUnsafeArray<float4, 2> _256 = spvUnsafeArray<float4, 2>({ float4(1.0), float4(1.0) });

static inline __attribute__((always_inline))
uint mix_bits(thread uint& x)
{
    x ^= (x >> 16u);
    x *= 2146121005u;
    x ^= (x >> 15u);
    x *= 2221713035u;
    x ^= (x >> 16u);
    return x;
}

static inline __attribute__((always_inline))
float unit_of(thread const uint& bits)
{
    return float(bits >> 8u) * 5.9604644775390625e-08;
}

static inline __attribute__((always_inline))
void basis(thread const float3& n, thread float3& t, thread float3& b)
{
    float sign_z = (n.z >= 0.0) ? 1.0 : (-1.0);
    float a = (-1.0) / (sign_z + n.z);
    float c = (n.x * n.y) * a;
    t = float3(1.0 + (((sign_z * n.x) * n.x) * a), sign_z * c, (-sign_z) * n.x);
    b = float3(c, sign_z + ((n.y * n.y) * a), -n.y);
}

static inline __attribute__((always_inline))
float3 disk_point(thread const float3& n, thread const float& r, thread const float& u, thread const float& v)
{
    float3 param = n;
    float3 param_1;
    float3 param_2;
    basis(param, param_1, param_2);
    float3 t = param_1;
    float3 b = param_2;
    float reach = sqrt(u) * r;
    float turn = 6.283185482025146484375 * v;
    return (t * (reach * cos(turn))) + (b * (reach * sin(turn)));
}

static inline __attribute__((always_inline))
bool blocked(thread const float3& origin, thread const float3& direction, thread const float& _distance, thread const uint& caster_mask, constant Frame& _174, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, const device Draws& _210)
{
    uint flags = 4u;
    if (_174.options.x != 0u)
    {
        flags |= 1u;
    }
    query.reset(ray(origin, direction, 0.0, _distance), scene, 2u, spvMakeIntersectionParams(flags));
    for (;;)
    {
        bool _201 = query.next();
        if (_201)
        {
            int _205 = query.get_candidate_user_instance_id();
            uint draw = uint(_205);
            if ((_210.draw_layers[draw] & caster_mask) != 0u)
            {
                query.commit_triangle_intersection();
            }
            continue;
        }
        else
        {
            break;
        }
    }
    uint _222 = uint(query.get_committed_intersection_type());
    return _222 != 0u;
}

kernel void main0(constant spvDescriptorSetBuffer0& spvDescriptorSet0 [[buffer(0)]], uint3 gl_GlobalInvocationID [[thread_position_in_grid]])
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _239 = pixel.x >= (*spvDescriptorSet0.m_174).size.x;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> query;
    bool _248;
    if (!_239)
    {
        _248 = pixel.y >= (*spvDescriptorSet0.m_174).size.y;
    }
    else
    {
        _248 = _239;
    }
    if (_248)
    {
        return;
    }
    spvUnsafeArray<float4, 2> visible = spvUnsafeArray<float4, 2>({ float4(1.0), float4(1.0) });
    float ao = 1.0;
    float depth = float4(spvDescriptorSet0.depth_texture.read(uint2(int2(pixel)), 0)).x;
    if (depth > 0.0)
    {
        float2 ndc = float2((((float(pixel.x) + 0.5) / float((*spvDescriptorSet0.m_174).size.x)) * 2.0) - 1.0, 1.0 - (((float(pixel.y) + 0.5) / float((*spvDescriptorSet0.m_174).size.y)) * 2.0));
        float4 clip = (*spvDescriptorSet0.m_174).to_world * float4(ndc, depth, 1.0);
        float3 world = clip.xyz / float3(clip.w);
        float3 seen = float3(dot((*spvDescriptorSet0.m_174).view_rows[0].xyz, world) + (*spvDescriptorSet0.m_174).view_rows[0].w, dot((*spvDescriptorSet0.m_174).view_rows[1].xyz, world) + (*spvDescriptorSet0.m_174).view_rows[1].w, dot((*spvDescriptorSet0.m_174).view_rows[2].xyz, world) + (*spvDescriptorSet0.m_174).view_rows[2].w);
        float3 normal = (spvDescriptorSet0.normal_texture.read(uint2(int2(pixel)), 0).xyz * 2.0) - float3(1.0);
        if (dot(normal, seen) > 0.0)
        {
            normal = -normal;
        }
        float3 origin = world;
        float normal_size = length(normal);
        float3 out_normal = float3(0.0);
        if (normal_size > 0.0)
        {
            out_normal = (((*spvDescriptorSet0.m_174).view_rows[0].xyz * (normal.x / normal_size)) + ((*spvDescriptorSet0.m_174).view_rows[1].xyz * (normal.y / normal_size))) + ((*spvDescriptorSet0.m_174).view_rows[2].xyz * (normal.z / normal_size));
            origin += (out_normal * ((0.0030000000260770320892333984375 * length(seen)) + 0.00200000009499490261077880859375));
        }
        bool _417 = ((*spvDescriptorSet0.m_174).options.y != 0u) && (normal_size > 0.0);
        bool _424;
        if (_417)
        {
            _424 = (*spvDescriptorSet0.m_174).occlusion.x > 0.0;
        }
        else
        {
            _424 = _417;
        }
        if (_424)
        {
            uint samples = uint((*spvDescriptorSet0.m_174).occlusion.z);
            uint param = 160u;
            uint _442 = mix_bits(param);
            uint param_1 = ((pixel.y * (*spvDescriptorSet0.m_174).size.x) + pixel.x) ^ _)msl",
    R"msl(442;
            uint _445 = mix_bits(param_1);
            uint seed = _445;
            uint stopped = 0u;
            for (uint s = 0u; s < samples; s++)
            {
                uint param_2 = seed;
                float u = fract(unit_of(param_2) + (float(s) * 0.75487768650054931640625));
                uint param_3 = seed;
                uint _469 = mix_bits(param_3);
                uint param_4 = _469;
                float v = fract(unit_of(param_4) + (float(s) * 0.56984031200408935546875));
                float3 param_5 = out_normal;
                float param_6 = 1.0;
                float param_7 = u;
                float param_8 = v;
                float3 way = fast::normalize(disk_point(param_5, param_6, param_7, param_8) + (out_normal * sqrt(fast::max(0.0, 1.0 - u))));
                float3 param_9 = origin;
                float3 param_10 = way;
                float param_11 = (*spvDescriptorSet0.m_174).occlusion.x;
                uint param_12 = 4294967295u;
                bool _504 = blocked(param_9, param_10, param_11, param_12, (*spvDescriptorSet0.m_174), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_210));
                if (_504)
                {
                    stopped++;
                }
            }
            float share = float(stopped) / float(samples);
            ao = exp((*spvDescriptorSet0.m_174).occlusion.y * log(1.0 - fast::min((*spvDescriptorSet0.m_174).occlusion.w * share, 0.980000019073486328125)));
        }
        float3 direction;
        float _distance;
        for (uint k = 0u; k < (*spvDescriptorSet0.m_174).size.w; k++)
        {
            Light_1 _547;
            _547.place = (*spvDescriptorSet0.m_174).lights[k].place;
            _547.params = (*spvDescriptorSet0.m_174).lights[k].params;
            _547.mask = (*spvDescriptorSet0.m_174).lights[k].mask;
            Light_1 light = _547;
            uint slot = uint(light.params.z);
            uint param_13 = slot;
            uint _563 = mix_bits(param_13);
            uint param_14 = ((pixel.y * (*spvDescriptorSet0.m_174).size.x) + pixel.x) ^ _563;
            uint _566 = mix_bits(param_14);
            uint seed_1 = _566;
            uint hits = 0u;
            for (uint s_1 = 0u; s_1 < (*spvDescriptorSet0.m_174).size.z; s_1++)
            {
                uint param_15 = seed_1;
                float u_1 = fract(unit_of(param_15) + (float(s_1) * 0.75487768650054931640625));
                uint param_16 = seed_1;
                uint _590 = mix_bits(param_16);
                uint param_17 = _590;
                float v_1 = fract(unit_of(param_17) + (float(s_1) * 0.56984031200408935546875));
                if (light.params.y != 0.0)
                {
                    direction = light.place.xyz;
                    if (light.place.w > 0.0)
                    {
                        float3 param_18 = direction;
                        float param_19 = light.place.w;
                        float param_20 = u_1;
                        float param_21 = v_1;
                        direction = fast::normalize(direction + disk_point(param_18, param_19, param_20, param_21));
                    }
                    _distance = 3.4028234663852885981170418348452e+38;
                }
                else
                {
                    float3 target = light.place.xyz;
                    float3 to = target - origin;
                    float reach = length(to);
                    if (!(reach > 0.0))
                    {
                        continue;
                    }
                    if (light.place.w > 0.0)
                    {
                        float3 param_22 = to / float3(reach);
                        float param_23 = light.place.w;
                        float param_24 = u_1;
                        float param_25 = v_1;
                        target += disk_point(param_22, param_23, param_24, param_25);
                    }
                    float3 way_1 = target - origin;
                    _distance = length(way_1);
                    if (!(_distance > 0.0))
                    {
                        continue;
                    }
                    direction = way_1 / float3(_distance);
                    _distance *= 0.99989998340606689453125;
                }
                float3 param_26 = origin;
                float3 param_27 = direction;
                float param_28 = _distance;
                uint param_29 = light.mask.x;
                bool _693 = blocked(param_26, param_27, param_28, param_29, (*spvDescriptorSet0.m_174), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_210));
                if (_693)
                {
                    hits++;
                }
            }
            float share_1 = float(hits) / float((*spvDescriptorSet0.m_174).size.z);
            visible[slot >> 2u][slot & 3u] = 1.0 - (light.params.x * share_1);
        }
    }
    spvDescriptorSet0.low.write(visible[0], uint2(int2(pixel)));
    spvDescriptorSet0.high.write(visible[1], uint2(int2(pixel)));
    if ((*spvDescriptorSet0.m_174).options.y != 0u)
    {
        spvDescriptorSet0.occlusion_image.write(float4(ao, ao, ao, 1.0), uint2(int2(pixel)));
    }
}

)msl"};

inline constexpr int kRayShadowsMslIds[][2] = {{0, -1}, {1, 2}, {3, 4}, {5, -1}, {6, -1}, {7, -1}, {8, -1}, {9, -1}};

inline constexpr std::uint64_t kRayShadowsMslFrom = 0xc32f97927d9b64ffULL;

}
