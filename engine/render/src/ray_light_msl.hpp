// clang-format off
#pragma once

#include <cstdint>

namespace slash::render::shaders {

inline constexpr const char* kRayLightMsl[] = {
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

template <typename ImageT>
void spvImageFence(ImageT img) { img.fence(); }

struct Words;

struct Draw
{
    float4 albedo;
    float4 emission;
    float4 surface;
    float4 metallic_channel;
    float4 roughness_channel;
    uint4 options;
    spvUnsafeArray<float4, 3> normal_rows;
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
    short hit;
    short unshaded;
    short skin_look;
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
    float3 point;
    float3 face;
    float3 v;
    float3 f0;
    float3 direct;
};

struct BssrdfExit
{
    short hit;
    float3 point;
    float3 normal;
    float3 face;
    float3 base;
    float3 weight;
    float metallic;
};

struct Words
{
    uint words[1];
};

struct Draw_1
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

struct Draws
{
    Draw_1 draws[1];
};

struct Frame
{
    float4x4 to_world;
    float4 view_rows[3];
    uint4 size;
    float4 ambient;
    float4 sky_rows[3];
    uint4 gi;
    uint4 paths;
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

struct Light_1
{
    float4 position;
    float4 direction;
    float4 color;
    float4 params;
    uint4 masks;
    float4 shadow;
};

struct Lights
{
    Light_1 lights[1];
};

struct Sums
{
    float4 sums[1];
};

constant uint kPass_tmp [[function_constant(0)]];
constant uint kPass = is_function_constant_defined(kPass_tmp) ? kPass_tmp : 0u;
constant bool _5168 = (kPass == 0u);
constant bool _5179 = (kPass == 1u);
constant bool _5193 = (kPass == 2u);
constant bool _5208 = (kPass == 3u);
constant uint3 gl_WorkGroupSize [[maybe_unused]] = uint3(8u, 8u, 1u);

struct spvDescriptorSetBuffer0
{
    raytracing::acceleration_structure<raytracing::instancing> scene [[id(0)]];
    depth2d<float> depth_texture [[id(1)]];
    sampler depth_textureSmplr [[id(2)]];
    texture2d<float> normal_texture [[id(3)]];
    sampler normal_textureSmplr [[id(4)]];
    texture2d<float, access::write> reflection_image [[id(5)]];
    constant Frame* m_1076 [[id(6)]];
    device Draws* m_900 [[id(7)]];
    device Lights* m_1471 [[id(8)]];
    texturecube<float> environment_map [[id(9)]];
    sampler environment_mapSmplr [[id(10)]];
    array<texture2d<float>, 64> textures [[id(11)]];
    array<sampler, 64> texturesSmplr [[id(75)]];
    texture2d<float, access::read_write> gi_traced [[id(139)]];
    texture2d<float, access::write> gi_image [[id(140)]];
    device Sums* m_5033 [[id(141)]];
    texture2d<float> background [[id(142)]];
    sampler backgroundSmplr [[id(143)]];
};

constant spvUnsafeArray<float, 3> _3833 = spvUnsafeArray<float, 3>({ 0.5, 0.25, 0.25 });

static inline __attribute__((always_inline))
bool surface_at(thread const uint2& pixel, thread float3& origin, thread float3& normal, thread float3& near, constant Frame& _1076, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    origin = float3(0.0);
    normal = float3(0.0);
    near = float3(0.0);
    float depth = float4(depth_texture.read(uint2(int2(pixel)), 0)).x;
    if (!(depth > 0.0))
    {
        return false;
    }
    float2 ndc = float2((((float(pixel.x) + 0.5) / float(_1076.size.x)) * 2.0) - 1.0, 1.0 - (((float(pixel.y) + 0.5) / float(_1076.size.y)) * 2.0));
    float4 clip = _1076.to_world * float4(ndc, depth, 1.0);
    float3 world = clip.xyz / float3(clip.w);
    float4 near_clip = _1076.to_world * float4(ndc, 1.0, 1.0);
    near = near_clip.xyz / float3(near_clip.w);
    float3 seen = float3(dot(_1076.view_rows[0].xyz, world) + _1076.view_rows[0].w, dot(_1076.view_rows[1].xyz, world) + _1076.view_rows[1].w, dot(_1076.view_rows[2].xyz, world) + _1076.view_rows[2].w);
    float3 facing = (normal_texture.read(uint2(int2(pixel)), 0).xyz * 2.0) - float3(1.0);
    if (dot(facing, seen) > 0.0)
    {
        facing = -facing;
    }
    float normal_size = length(facing);
    if (!(normal_size > 0.0))
    {
        return false;
    }
    normal = ((_1076.view_rows[0].xyz * (facing.x / normal_size)) + (_1076.view_rows[1].xyz * (facing.y / normal_size))) + (_1076.view_rows[2].xyz * (facing.z / normal_size));
    origin = world + (normal * ((0.0030000000260770320892333984375 * length(seen)) + 0.00200000009499490261077880859375));
    return true;
}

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
float3 sample_visible_normal(thread const float3& n, thread const float3& v, thread const float& alpha, thread const float& u1, thread const float& u2)
{
    float3 param = n;
    float3 param_1;
    float3 param_2;
 )msl",
    R"msl(   basis(param, param_1, param_2);
    float3 t = param_1;
    float3 b = param_2;
    float3 vl = float3(dot(v, t), dot(v, b), dot(v, n));
    float3 vh = fast::normalize(float3(alpha * vl.x, alpha * vl.y, vl.z));
    float lensq = (vh.x * vh.x) + (vh.y * vh.y);
    float3 _399;
    if (lensq > 0.0)
    {
        _399 = float3(-vh.y, vh.x, 0.0) / float3(sqrt(lensq));
    }
    else
    {
        _399 = float3(1.0, 0.0, 0.0);
    }
    float3 t1 = _399;
    float3 t2 = cross(vh, t1);
    float r = sqrt(u1);
    float turn = 6.283185482025146484375 * u2;
    float p1 = r * cos(turn);
    float p2 = r * sin(turn);
    float s = 0.5 * (1.0 + vh.z);
    p2 = ((1.0 - s) * sqrt(fast::max(0.0, 1.0 - (p1 * p1)))) + (s * p2);
    float3 nh = ((t1 * p1) + (t2 * p2)) + (vh * sqrt(fast::max(0.0, (1.0 - (p1 * p1)) - (p2 * p2))));
    float3 local = fast::normalize(float3(alpha * nh.x, alpha * nh.y, fast::max(0.0, nh.z)));
    return fast::normalize(((t * local.x) + (b * local.y)) + (n * local.z));
}

static inline __attribute__((always_inline))
uint word(thread const uint2& address, thread const uint& at)
{
    return (reinterpret_cast<device Words*>(as_type<ulong>(address)))->words[at];
}

static inline __attribute__((always_inline))
uint3 corners_of(thread const Draw& draw, thread const uint& primitive)
{
    uint2 indices = draw.buffers.zw;
    uint at = primitive * 3u;
    uint2 param = indices;
    uint param_1 = at;
    uint2 param_2 = indices;
    uint param_3 = at + 1u;
    uint2 param_4 = indices;
    uint param_5 = at + 2u;
    return uint3(word(param, param_1), word(param_2, param_3), word(param_4, param_5)) * uint3(15u);
}

static inline __attribute__((always_inline))
float3 vector_at(thread const uint2& address, thread const uint& at)
{
    uint2 param = address;
    uint param_1 = at;
    uint2 param_2 = address;
    uint param_3 = at + 1u;
    uint2 param_4 = address;
    uint param_5 = at + 2u;
    return float3(as_type<float>(word(param, param_1)), as_type<float>(word(param_2, param_3)), as_type<float>(word(param_4, param_5)));
}

static inline __attribute__((always_inline))
Pixel pixel_at(thread const Draw& draw, thread const uint& primitive, thread const float2& shares, thread const float4x3& to_world)
{
    uint2 vertices = draw.buffers.xy;
    Draw param = draw;
    uint param_1 = primitive;
    uint3 corners = corners_of(param, param_1);
    float3 weights = float3((1.0 - shares.x) - shares.y, shares.x, shares.y);
    float3x3 normal_model = transpose(float3x3(float3(draw.normal_rows[0].xyz), float3(draw.normal_rows[1].xyz), float3(draw.normal_rows[2].xyz)));
    Pixel pixel;
    pixel.world = float3(0.0);
    pixel.normal = float3(0.0);
    pixel.tangent = float3(0.0);
    pixel.binormal = float3(0.0);
    pixel.uv = float2(0.0);
    pixel.color = float4(0.0);
    spvUnsafeArray<float3, 3> places;
    for (uint i = 0u; i < 3u; i++)
    {
        uint at = corners[i];
        uint2 param_2 = vertices;
        uint param_3 = at;
        float3 position = vector_at(param_2, param_3);
        uint2 param_4 = vertices;
        uint param_5 = at + 3u;
        float3 normal = vector_at(param_4, param_5);
        uint2 param_6 = vertices;
        uint param_7 = at + 6u;
        float3 tangent = vector_at(param_6, param_7);
        uint2 param_8 = vertices;
        uint param_9 = at + 9u;
        float handed = as_type<float>(word(param_8, param_9));
        uint2 param_10 = vertices;
        uint param_11 = at + 10u;
        uint2 param_12 = vertices;
        uint param_13 = at + 11u;
        float2 uv = float2(as_type<float>(word(param_10, param_11)), as_type<float>(word(param_12, param_13)));
        uint2 param_14 = vertices;
        uint param_15 = at + 12u;
        float4 color = unpack_unorm4x8_to_float(word(param_14, param_15));
        float3 binormal = fast::normalize(cross(normal, tangent) * handed);
        places[i] = to_world * float4(position, 1.0);
        float w = weights[i];
        pixel.world += (places[i] * w);
        pixel.normal += (fast::normalize(normal_model * normal) * w);
        pixel.tangent += (fast::normalize(normal_model * tangent) * w);
        pixel.binormal += (fast::normalize(normal_model * binormal) * w);
        pixel.uv += (((uv * draw.uv1.xy) + draw.uv1.zw) * w);
        pixel.color += (color * w);
    }
    pixel.face = cross(places[1] - places[0], places[2] - places[0]);
    return pixel;
}

static inline __attribute__((always_inline))
float4 texel(thread const uint& index, thread const float2& uv, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr)
{
    if (index == 4294967295u)
    {
        return float4(1.0);
    }
    uint _854 = index;
    return textures[_854].sample(texturesSmplr[_854], uv, level(0.0));
}

static inline __attribute__((always_inline))
float4 albedo_at(thread const Draw& draw, thread const Pixel& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr)
{
    uint param = draw.textures.x;
    float2 param_1 = pixel.uv;
    float4 color = draw.albedo * texel(param, param_1, textures, texturesSmplr);
    if ((draw.options.x & 2u) != 0u)
    {
        color *= pixel.color;
    }
    return color;
}

static inline __attribute__((always_inline))
bool keeps(thread const raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, thread const float3& direction, thread const uint& seed, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _900)
{
    int _889 = query.get_candidate_user_instance_id();
    uint index = uint(_889);
    int _892 = query.get_candidate_primitive_id();
    uint primitive = uint(_892);
    Draw _905;
    _905.albedo = _900.draws[index].albedo;
    _905.emission = _900.draws[index].emission;
    _905.surface = _900.draws[index].surface;
    _905.metallic_channel = _900.draws[index].metallic_channel;
    _905.roughness_channel = _900.draws[index].roughness_channel;
    _905.options = _900.draws[index].options;
    _905.normal_rows[0] = _900.draws[index].normal_rows[0];
    _905.normal_rows[1] = _900.draws[index].normal_rows[1];
    _905.normal_rows[2] = _900.draws[index].normal_rows[2];
    _905.uv1 = _900.draws[index].uv1;
    _905.buffers = _900.draws[index].buffers;
    _905.textures = _900.draws[index].textures;
    _905.more = _900.draws[index].more;
    _905.look = _900.draws[index].look;
    _905.look_detail = _900.draws[index].look_detail;
    _905.skin_textures = _900.draws[index].skin_textures;
    Draw draw = _905;
    uint cull = draw.more.y;
    uint flags = draw.options.x;
    bool tested = (flags & 68u) != 0u;
    if ((cull == 2u) && (!tested))
    {
        return true;
    }
    float2 _928 = query.get_candidate_triangle_barycentric_coord();
    float4x3 _929 = query.get_candidate_object_to_world_transform();
    Draw param = draw;
    uint param_1 = primitive;
    float2 param_2 = _928;
    float4x3 param_3 = _929;
    Pixel pixel = pixel_at(param, param_1, param_2, param_3);
    bool front = dot(direction, pixel.face) > 0.0;
    bool _947 = (cull == 0u) && (!front);
    bool _955;
    if (!_947)
    {
        _955 = (cull == 1u) && front;
    }
    else
    {
        _955 = _947;
    }
    if (_955)
    {
        return false;
    }
    if (!tested)
    {
        return true;
    }
    Draw param_4 = draw;
    Pixel param_5 = pixel;
    float alpha = albedo_at(param_4, param_5, textures, texturesSmplr).w;
    if ((flags & 4u) != 0u)
    {
        return alpha >= as_type<float>(draw.options.y);
    }
    bool _984 = alpha >= 1.0;
    bool _1003;
    if (!_984)
    {
        uint param_6 = primitive;
        uint _992 = mix_bits(param_6);
        uint param_7 = index ^ _992;
        uint _995 = mix_bits(param_7);
        uint param_8 = seed ^ _995;
        uint _998 = mix_bits(param_8);
        uint param_9 = _998;
        _1003 = unit_of(param_9) < alpha;
    }
    else
    {
        _)msl",
    R"msl(1003 = _984;
    }
    return _1003;
}

static inline __attribute__((always_inline))
float3 srgb_to_linear(thread const float3& color)
{
    return color * ((color * ((color * 0.305306017398834228515625) + float3(0.6821711063385009765625))) + float3(0.01252287812530994415283203125));
}

static inline __attribute__((always_inline))
float3 shade_normal(thread const Draw& draw, thread const Pixel& pixel, thread const bool& front, thread const bool& skin_look, thread const float& view_distance, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr)
{
    uint flags = draw.options.x;
    float3 normal = pixel.normal;
    if (((flags & 32u) != 0u) && (!front))
    {
        normal = -normal;
    }
    float detail_scale = 0.0;
    bool _1922;
    if (skin_look)
    {
        _1922 = (flags & 262144u) != 0u;
    }
    else
    {
        _1922 = skin_look;
    }
    bool _1929;
    if (_1922)
    {
        _1929 = draw.look_detail.x > 0.0;
    }
    else
    {
        _1929 = _1922;
    }
    if (_1929)
    {
        float fade_d = fast::max(draw.look_detail.z, 9.9999997473787516355514526367188e-05);
        float fade = 1.0 - fast::clamp((view_distance - fade_d) / fade_d, 0.0, 1.0);
        detail_scale = draw.look_detail.x * fade;
    }
    if (detail_scale > 0.0)
    {
        float3 base_ts = float3(0.0, 0.0, 1.0);
        if ((flags & 16u) != 0u)
        {
            uint param = draw.more.x;
            float2 param_1 = pixel.uv;
            float3 mapped = texel(param, param_1, textures, texturesSmplr).xyz;
            float3 _1968 = mapped;
            float2 _1972 = (_1968.xy * 2.0) - float2(1.0);
            mapped.x = _1972.x;
            mapped.y = _1972.y;
            mapped.z = sqrt(fast::max(0.0, 1.0 - dot(mapped.xy, mapped.xy)));
            base_ts = fast::normalize(mix(base_ts, mapped, float3(draw.surface.w)));
        }
        uint param_2 = draw.skin_textures.z;
        float2 param_3 = pixel.uv * draw.look_detail.y;
        float3 dn = texel(param_2, param_3, textures, texturesSmplr).xyz;
        float3 _2006 = dn;
        float2 _2010 = (_2006.xy * 2.0) - float2(1.0);
        dn.x = _2010.x;
        dn.y = _2010.y;
        dn.z = sqrt(fast::max(0.0, 1.0 - dot(dn.xy, dn.xy)));
        float3 detail_ts = fast::normalize(float3(dn.xy * detail_scale, fast::max(dn.z, 9.9999997473787516355514526367188e-05)));
        float3 t_rnm = float3(base_ts.xy, base_ts.z + 1.0);
        float3 u_rnm = float3(-detail_ts.xy, detail_ts.z);
        float3 rnm = fast::normalize((t_rnm * dot(t_rnm, u_rnm)) - (u_rnm * t_rnm.z));
        float3 geom_n = fast::normalize(normal);
        return fast::normalize(((pixel.tangent * rnm.x) + (pixel.binormal * rnm.y)) + (geom_n * rnm.z));
    }
    if ((flags & 16u) != 0u)
    {
        uint param_4 = draw.more.x;
        float2 param_5 = pixel.uv;
        float3 mapped_1 = texel(param_4, param_5, textures, texturesSmplr).xyz;
        float3 _2101 = mapped_1;
        float2 _2105 = (_2101.xy * 2.0) - float2(1.0);
        mapped_1.x = _2105.x;
        mapped_1.y = _2105.y;
        mapped_1.z = sqrt(fast::max(0.0, 1.0 - dot(mapped_1.xy, mapped_1.xy)));
        float3 bent = ((pixel.tangent * mapped_1.x) + (pixel.binormal * mapped_1.y)) + (normal * mapped_1.z);
        return fast::normalize(mix(normal, bent, float3(draw.surface.w)));
    }
    return fast::normalize(normal);
}

static inline __attribute__((always_inline))
float power(thread const float& x, thread const float& y)
{
    float _524;
    if (x > 0.0)
    {
        _524 = exp(y * log(x));
    }
    else
    {
        _524 = 0.0;
    }
    return _524;
}

static inline __attribute__((always_inline))
float3 offset(thread const float3& point, thread const float3& face, thread const float3& direction)
{
    float size = fast::max(1.0, fast::max(abs(point.x), fast::max(abs(point.y), abs(point.z))));
    float amount = 9.9999997473787516355514526367188e-05 * size;
    float _1059;
    if (dot(face, direction) >= 0.0)
    {
        _1059 = amount;
    }
    else
    {
        _1059 = -amount;
    }
    return point + (face * _1059);
}

static inline __attribute__((always_inline))
bool blocked(thread const float3& origin, thread const float3& direction, thread const float& _distance, thread const uint& caster_mask, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene)
{
    query.reset(ray(origin, direction, 0.0, _distance), scene, 2u, spvMakeIntersectionParams(4u));
    for (;;)
    {
        bool _1019 = query.next();
        if (_1019)
        {
            int _1021 = query.get_candidate_user_instance_id();
            uint index = uint(_1021);
            if ((((device uint*)&_900.draws[index].options)[2u] & caster_mask) != 0u)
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
    uint _1032 = uint(query.get_committed_intersection_type());
    return _1032 != 0u;
}

static inline __attribute__((always_inline))
float schlick_fresnel(thread const float& u)
{
    float m = 1.0 - u;
    float m2 = m * m;
    return (m2 * m2) * m;
}

static inline __attribute__((always_inline))
float3 light_compute_ex(thread const float3& n, thread const float3& l, thread const float3& v, thread const float3& light_color, thread const float& attenuation, thread const float3& f0, thread const float& roughness, thread const float& metallic, thread const float& specular_amount, thread const float3& base, thread const bool& skin_look, thread const float& skin_roughness_2, thread const float& skin_lobe_mix, thread const float& cavity_factor, thread const bool& specular_only)
{
    float n_dot_l = fast::min(dot(n, l), 1.0);
    float c_n_dot_l = fast::max(n_dot_l, 0.0);
    float c_n_dot_v = fast::max(dot(n, v), 9.9999997473787516355514526367188e-05);
    float3 h = fast::normalize(v + l);
    float c_n_dot_h = fast::clamp(dot(n, h), 0.0, 1.0);
    float c_l_dot_h = fast::clamp(dot(l, h), 0.0, 1.0);
    float3 diffuse = float3(0.0);
    float3 specular = float3(0.0);
    if ((!specular_only) && (metallic < 1.0))
    {
        float fd90_minus_1 = (((2.0 * c_l_dot_h) * c_l_dot_h) * roughness) - 0.5;
        float param = c_n_dot_v;
        float fd_v = 1.0 + (fd90_minus_1 * schlick_fresnel(param));
        float param_1 = c_n_dot_l;
        float fd_l = 1.0 + (fd90_minus_1 * schlick_fresnel(param_1));
        diffuse = light_color * ((((0.3183098733425140380859375 * fd_v) * fd_l) * c_n_dot_l) * attenuation);
    }
    if (skin_look)
    {
        float f90 = fast::clamp(50.0 * f0.y, 0.0, 1.0);
        float param_2 = c_l_dot_h;
        float3 f = f0 + ((float3(f90) - f0) * schlick_fresnel(param_2));
        float lobe1 = 0.0;
        if (roughness > 0.0)
        {
            float alpha1 = roughness * roughness;
            float a1 = c_n_dot_h * alpha1;
            float k1 = alpha1 / ((1.0 - (c_n_dot_h * c_n_dot_h)) + (a1 * a1));
            float d1 = (k1 * k1) * 0.3183098733425140380859375;
            float g1 = 0.5 / mix((2.0 * c_n_dot_l) * c_n_dot_v, c_n_dot_l + c_n_dot_v, alpha1);
            lobe1 = d1 * g1;
        }
        float lobe2 = 0.0;
        if (skin_roughness_2 > 0.0)
        {
            float alpha2 = skin_roughness_2 * skin_roughness_2;
            float a2 = c_n_dot_h * alpha2;
            float k2 = alpha2 / ((1.0 - (c_n_dot_h * c_n_dot_h)) + (a2 * a2));
            float d2 = (k2 * k2) * 0.3183098733425140380859375;
            float g2 = 0.5 / mix((2.0 * c_n_dot_l) * c_n_dot_v, c_n_dot_l + c_n_dot_v, alpha2);
            lobe2 = d2 * g2;
        }
        float dg = mix(lobe1, lobe2, skin_lobe_mix) * cavity_factor;
        specular = ((f * (c_n_dot_l * dg)) * light_color) * (attenuation * specular_amount);
    }
    else
    {
        if (roughness > 0.0)
        {
   )msl",
    R"msl(         float alpha = roughness * roughness;
            float a = c_n_dot_h * alpha;
            float k = alpha / ((1.0 - (c_n_dot_h * c_n_dot_h)) + (a * a));
            float d = (k * k) * 0.3183098733425140380859375;
            float g = 0.5 / mix((2.0 * c_n_dot_l) * c_n_dot_v, c_n_dot_l + c_n_dot_v, alpha);
            float f90_1 = fast::clamp(50.0 * f0.y, 0.0, 1.0);
            float param_3 = c_l_dot_h;
            float3 f_1 = f0 + ((float3(f90_1) - f0) * schlick_fresnel(param_3));
            specular = ((f_1 * ((c_n_dot_l * d) * g)) * light_color) * (attenuation * specular_amount);
        }
    }
    if (specular_only)
    {
        return specular;
    }
    return ((diffuse * base) * (1.0 - metallic)) + specular;
}

static inline __attribute__((always_inline))
float3 direct_light(thread const uint& layers, thread const float3& point, thread const float3& face, thread const float3& n, thread const float3& v, thread const float3& f0, thread const float& roughness, thread const float& metallic, thread const float3& base, thread const bool& skin_look, thread const float& skin_roughness_2, thread const float& skin_lobe_mix, thread const float& cavity_factor, thread const bool& specular_only, thread uint& counter, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1076, device Lights& _1471)
{
    float3 sum = float3(0.0);
    float3 toward;
    float _distance;
    for (uint k = 0u; k < _1076.size.w; k++)
    {
        Light _1476;
        _1476.position = _1471.lights[k].position;
        _1476.direction = _1471.lights[k].direction;
        _1476.color = _1471.lights[k].color;
        _1476.params = _1471.lights[k].params;
        _1476.masks = _1471.lights[k].masks;
        _1476.shadow = _1471.lights[k].shadow;
        Light light = _1476;
        if ((light.masks.x & layers) == 0u)
        {
            continue;
        }
        float attenuation = 1.0;
        if (light.direction.w == 0.0)
        {
            toward = fast::normalize(light.direction.xyz);
            _distance = 3.4028234663852885981170418348452e+38;
        }
        else
        {
            float3 to_light = light.position.xyz - point;
            _distance = length(to_light);
            if (!(_distance > 0.0))
            {
                continue;
            }
            toward = to_light / float3(_distance);
            float nd = _distance * light.position.w;
            nd *= nd;
            nd *= nd;
            nd = fast::max(1.0 - nd, 0.0);
            nd *= nd;
            float param = fast::max(_distance, 9.9999997473787516355514526367188e-05);
            float param_1 = -light.params.x;
            attenuation = nd * power(param, param_1);
            if (light.direction.w == 2.0)
            {
                float cone = light.params.y;
                float scos = fast::max(dot(-toward, light.direction.xyz), cone);
                float rim = fast::max(9.9999997473787516355514526367188e-05, (1.0 - scos) / (1.0 - cone));
                float param_2 = rim;
                float param_3 = light.params.z;
                attenuation *= (1.0 - power(param_2, param_3));
            }
            if (!(attenuation > 0.0))
            {
                continue;
            }
            _distance *= 0.99989998340606689453125;
        }
        if (dot(n, toward) <= 0.0)
        {
            continue;
        }
        float visible = 1.0;
        bool _1596 = light.masks.z != 0u;
        bool _1602;
        if (_1596)
        {
            _1602 = light.shadow.x > 0.0;
        }
        else
        {
            _1602 = _1596;
        }
        if (_1602)
        {
            counter++;
            float3 param_4 = point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1622 = blocked(param_7, param_8, param_9, param_10, _900, query, scene);
            if (_1622)
            {
                visible = 1.0 - light.shadow.x;
            }
        }
        if (visible <= 0.0)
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

static inline __attribute__((always_inline))
Met meet(thread const float3& origin, thread const float3& direction, thread const float& limit, thread const uint& seed, thread const bool& separate_sss, thread uint& counter, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1076, device Lights& _1471, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1)
{
    Met met;
    met.hit = short(false);
    met.unshaded = short(false);
    met.skin_look = short(false);
    met.draw_index = 0u;
    met.base = float3(0.0);
    met.normal = float3(0.0);
    met.metallic = 0.0;
    met.roughness = 0.0;
    met.skin_roughness_2 = 0.25;
    met.skin_lobe_mix = 0.85000002384185791015625;
    met.cavity_factor = 1.0;
    met.scatter_distance_m = 0.0;
    met.emitted = float3(0.0);
    met.point = float3(0.0);
    met.face = float3(0.0);
    met.v = float3(0.0);
    met.f0 = float3(0.0);
    met.direct = float3(0.0);
    query_1.reset(ray(origin, direction, 0.0, limit), scene, 1u, spvMakeIntersectionParams(0u));
    for (;;)
    {
        bool _2183 = query_1.next();
        if (_2183)
        {
            float3 param = direction;
            uint param_1 = seed;
            if (keeps(query_1, param, param_1, textures, texturesSmplr, _900))
            {
                query_1.commit_triangle_intersection();
            }
            continue;
        }
        else
        {
            break;
        }
    }
    uint _2191 = uint(query_1.get_committed_intersection_type());
    if (_2191 == 0u)
    {
        return met;
    }
    met.hit = short(true);
    int _2199 = query_1.get_committed_user_instance_id();
    uint index = uint(_2199);
    met.draw_index = index;
    Draw _2207;
    _2207.albedo = _900.draws[index].albedo;
    _2207.emission = _900.draws[index].emission;
    _2207.surface = _900.draws[index].surface;
    _2207.metallic_channel = _900.draws[index].metallic_channel;
    _2207.roughness_channel = _900.draws[index].roughness_channel;
    _2207.options = _900.draws[index].options;
    _2207.normal_rows[0] = _900.draws[index].normal_rows[0];
    _2207.normal_rows[1] = _900.draws[index].normal_rows[1];
    _2207.normal_rows[2] = _900.draws[index].normal_rows[2];
    _2207.uv1 = _900.draws[index].uv1;
    _2207.buffers = _900.draws[index].buffers;
    _2207.textures = _900.draws[index].textures;
    _2207.more = _900.draws[index].more;
    _2207.look = _900.draws[index].look;
    _2207.look_detail = _900.draws[index].look_detail;
    _2207.skin_textures = _900.draws[index].skin_textures;
    Draw draw = _2207;
    int _2209 )msl",
    R"msl(= query_1.get_committed_primitive_id();
    float2 _2211 = query_1.get_committed_triangle_barycentric_coord();
    float4x3 _2212 = query_1.get_committed_object_to_world_transform();
    Draw param_2 = draw;
    uint param_3 = uint(_2209);
    float2 param_4 = _2211;
    float4x3 param_5 = _2212;
    Pixel pixel = pixel_at(param_2, param_3, param_4, param_5);
    uint flags = draw.options.x;
    bool front = dot(direction, pixel.face) > 0.0;
    if ((flags & 2048u) != 0u)
    {
        float3 param_6 = draw.albedo.xyz;
        uint param_7 = draw.textures.x;
        float2 param_8 = pixel.uv;
        float3 albedo_rgb = srgb_to_linear(param_6) * texel(param_7, param_8, textures, texturesSmplr).xyz;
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
        float4 color = albedo_at(param_10, param_11, textures, texturesSmplr);
        float3 param_12 = color.xyz;
        met.base = srgb_to_linear(param_12);
    }
    if ((flags & 1u) != 0u)
    {
        met.unshaded = short(true);
        return met;
    }
    uint param_13 = draw.textures.y;
    float2 param_14 = pixel.uv;
    met.metallic = draw.surface.x * dot(texel(param_13, param_14, textures, texturesSmplr), draw.metallic_channel);
    uint param_15 = draw.textures.z;
    float2 param_16 = pixel.uv;
    met.roughness = draw.surface.y * dot(texel(param_15, param_16, textures, texturesSmplr), draw.roughness_channel);
    bool _2314 = draw.look.x > 0.5;
    bool _2321;
    if (_2314)
    {
        _2321 = draw.look.x < 1.5;
    }
    else
    {
        _2321 = _2314;
    }
    bool is_skin = _2321;
    met.skin_look = short(is_skin);
    met.skin_roughness_2 = draw.look.y;
    met.skin_lobe_mix = draw.look.z;
    if (is_skin)
    {
        float _2338;
        if ((flags & 131072u) != 0u)
        {
            uint param_17 = draw.skin_textures.y;
            float2 param_18 = pixel.uv;
            _2338 = texel(param_17, param_18, textures, texturesSmplr).x;
        }
        else
        {
            _2338 = 1.0;
        }
        float cavity = _2338;
        met.cavity_factor = 1.0 - (draw.look.w * (1.0 - cavity));
        float _2363;
        if ((flags & 65536u) != 0u)
        {
            uint param_19 = draw.skin_textures.x;
            float2 param_20 = pixel.uv;
            _2363 = texel(param_19, param_20, textures, texturesSmplr).x;
        }
        else
        {
            _2363 = 1.0;
        }
        float scatter_scale = _2363;
        bool _2378 = draw.skin_textures.w != 0u;
        bool _2384;
        if (_2378)
        {
            _2384 = draw.look_detail.w > 0.0;
        }
        else
        {
            _2384 = _2378;
        }
        if (_2384)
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
    float3 normal = shade_normal(param_21, param_22, param_23, param_24, param_25, textures, texturesSmplr);
    float3 emitted;
    if ((flags & 4096u) != 0u)
    {
        float3 param_26 = draw.emission.xyz;
        emitted = srgb_to_linear(param_26);
        if ((flags & 8u) != 0u)
        {
            uint param_27 = draw.textures.w;
            float2 param_28 = pixel.uv;
            emitted += texel(param_27, param_28, textures, texturesSmplr).xyz;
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
            emitted += texel(param_29, param_30, textures, texturesSmplr).xyz;
        }
        float3 param_31 = emitted;
        met.emitted = srgb_to_linear(param_31) * draw.emission.w;
    }
    met.v = -direction;
    met.face = fast::normalize(pixel.face);
    if (dot(met.face, met.v) < 0.0)
    {
        met.face = -met.face;
    }
    if (dot(normal, met.v) <= 0.0)
    {
        normal = met.face;
    }
    met.normal = normal;
    met.point = pixel.world;
    float specular = draw.surface.z;
    float _2506;
    if (is_skin)
    {
        _2506 = 0.0280000008642673492431640625;
    }
    else
    {
        _2506 = (0.1599999964237213134765625 * specular) * specular;
    }
    float dielectric = _2506;
    met.f0 = float3(dielectric) + ((met.base - float3(dielectric)) * met.metallic);
    bool _2532 = separate_sss && is_skin;
    bool _2538;
    if (_2532)
    {
        _2538 = met.scatter_distance_m > 0.0;
    }
    else
    {
        _2538 = _2532;
    }
    bool _2544;
    if (_2538)
    {
        _2544 = met.metallic < 1.0;
    }
    else
    {
        _2544 = _2538;
    }
    bool sss_active = _2544;
    uint param_32 = draw.options.z;
    float3 param_33 = met.point;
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
    float3 _2586 = direct_light(param_32, param_33, param_34, param_35, param_36, param_37, param_38, param_39, param_40, param_41, param_42, param_43, param_44, param_45, param_46, _900, query, scene, _1076, _1471);
    counter = param_46;
    met.direct = _2586;
    return met;
}

static inline __attribute__((always_inline))
float3 environment(thread const float3& direction, constant Frame& _1076, texturecube<float> environment_map, sampler environment_mapSmplr)
{
    if (_1076.ambient.w == 0.0)
    {
        return _1076.ambient.xyz;
    }
    float3 turned = float3(dot(_1076.sky_rows[0].xyz, direction), dot(_1076.sky_rows[1].xyz, direction), dot(_1076.sky_rows[2].xyz, direction));
    float3 param = environment_map.sample(environment_mapSmplr, turned, level(0.0)).xyz;
    float3 sky = srgb_to_linear(param) * _1076.sky_rows[0].w;
    return mix(_1076.ambient.xyz, sky, float3(_1076.sky_rows[1].w));
}

static inline __attribute__((always_inline))
float4 reflection(thread const float3& origin, thread const float3& direction, thread const uint& seed, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1076, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1471, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1)
{
    uint counter = 1u;
    float3 param = origin;
    float3 param_1 = direction;
    float param_2 = 3.4028234663852885981170418348452e+38;
    uint param_3 = seed;
    bool param_4 = false;
    uint param_5 = counter;
    Met _2604 = meet(param, param_1, param_2, param_3, param_4, param_5, textures, texturesSmplr, _900, query, scene, _1076, _1471, query_1);
    counter = param_5;
    Met met = _2604;
    if (!bool(met.hit))
    {
        return float4(0.0);
    }
    if (bool(met.unshaded))
    {
        return float4(met.base, 1.0);
    }
    float3 mirror = fast::normalize((met.normal * (2.0 * dot(met.v, met.normal))) - met.v);
    float3 param_6 = met.normal;
    float3 param_7 = mirror;
    float3 light = ((met.emitted + met.direct) + ((environment(param_6, _1076, environment_map, environment_mapSmplr) * met.base) * (1.0 - met.metallic))) + (environment(param_7, _1076, environment_map, e)msl",
    R"msl(nvironment_mapSmplr) * met.f0);
    return float4(light, 1.0);
}

static inline __attribute__((always_inline))
float4 reflections(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1076, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1471, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    float roughness = normal_texture.read(uint2(int2(pixel)), 0).w * 2.007874011993408203125;
    bool _2841 = !(roughness < 0.699999988079071044921875);
    float3 origin;
    float3 normal;
    float3 near;
    bool _2858;
    if (!_2841)
    {
        uint2 param = pixel;
        float3 param_1;
        float3 param_2;
        float3 param_3;
        bool _2853 = surface_at(param, param_1, param_2, param_3, _1076, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
        origin = param_1;
        normal = param_2;
        near = param_3;
        _2858 = !_2853;
    }
    else
    {
        _2858 = _2841;
    }
    if (_2858)
    {
        return float4(0.0);
    }
    float3 view = fast::normalize(near - origin);
    uint at = (pixel.y * _1076.size.x) + pixel.x;
    uint param_4 = 176u;
    uint _2880 = mix_bits(param_4);
    uint param_5 = at ^ _2880;
    uint _2883 = mix_bits(param_5);
    uint seed = _2883;
    float rough = fast::max(roughness, 0.02999999932944774627685546875);
    float3 sum = float3(0.0);
    uint met = 0u;
    for (uint s = 0u; s < _1076.size.z; s++)
    {
        uint param_6 = seed;
        float u = fract(unit_of(param_6) + (float(s) * 0.75487768650054931640625));
        uint param_7 = seed;
        uint _2913 = mix_bits(param_7);
        uint param_8 = _2913;
        float v = fract(unit_of(param_8) + (float(s) * 0.56984031200408935546875));
        float3 param_9 = normal;
        float3 param_10 = view;
        float param_11 = rough * rough;
        float param_12 = u;
        float param_13 = v;
        float3 h = sample_visible_normal(param_9, param_10, param_11, param_12, param_13);
        float3 way = fast::normalize((h * (2.0 * dot(view, h))) - view);
        if (dot(way, normal) <= 0.0)
        {
            continue;
        }
        uint param_14 = 11534336u ^ s;
        uint _2959 = mix_bits(param_14);
        uint param_15 = at ^ _2959;
        uint _2962 = mix_bits(param_15);
        float3 param_16 = origin;
        float3 param_17 = way;
        uint param_18 = _2962;
        float4 _2968 = reflection(param_16, param_17, param_18, textures, texturesSmplr, _900, query, scene, _1076, environment_map, environment_mapSmplr, _1471, query_1);
        float4 light = _2968;
        if (light.w > 0.0)
        {
            sum += light.xyz;
            met++;
        }
    }
    float share = 1.0 / float(_1076.size.z);
    return float4(sum * share, float(met) * share);
}

static inline __attribute__((always_inline))
float3 traced_light(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1076, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1471, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3008 = surface_at(param, param_1, param_2, param_3, _1076, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3008)
    {
        return float3(0.0);
    }
    uint at = (pixel.y * _1076.size.x) + pixel.x;
    uint param_4 = 192u;
    uint _3029 = mix_bits(param_4);
    uint param_5 = at ^ _3029;
    uint _3032 = mix_bits(param_5);
    uint seed = _3032;
    float3 param_6 = normal;
    float3 param_7;
    float3 param_8;
    basis(param_6, param_7, param_8);
    float3 t = param_7;
    float3 b = param_8;
    float3 sum = float3(0.0);
    float3 _3120;
    for (uint s = 0u; s < _1076.gi.x; s++)
    {
        uint param_9 = seed;
        float u = fract(unit_of(param_9) + (float(s) * 0.75487768650054931640625));
        uint param_10 = seed;
        uint _3065 = mix_bits(param_10);
        uint param_11 = _3065;
        float v = fract(unit_of(param_11) + (float(s) * 0.56984031200408935546875));
        float reach = sqrt(u);
        float turn = 6.283185482025146484375 * v;
        float3 way = fast::normalize(((t * (reach * cos(turn))) + (b * (reach * sin(turn)))) + (normal * sqrt(fast::max(0.0, 1.0 - u))));
        uint param_12 = 12582912u ^ s;
        uint _3107 = mix_bits(param_12);
        uint param_13 = at ^ _3107;
        uint _3110 = mix_bits(param_13);
        float3 param_14 = origin;
        float3 param_15 = way;
        uint param_16 = _3110;
        float4 _3116 = reflection(param_14, param_15, param_16, textures, texturesSmplr, _900, query, scene, _1076, environment_map, environment_mapSmplr, _1471, query_1);
        float4 light = _3116;
        if (light.w > 0.0)
        {
            _3120 = light.xyz;
        }
        else
        {
            float3 param_17 = way;
            _3120 = environment(param_17, _1076, environment_map, environment_mapSmplr);
        }
        sum += _3120;
    }
    return sum / float3(float(_1076.gi.x));
}

static inline __attribute__((always_inline))
float3 smoothed_light(thread const uint2& pixel, constant Frame& _1076, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr, texture2d<float, access::read_write> gi_traced)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3150 = surface_at(param, param_1, param_2, param_3, _1076, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3150)
    {
        return float3(0.0);
    }
    float reach = (0.0199999995529651641845703125 * length(near - origin)) + 0.00999999977648258209228515625;
    float3 sum = float3(0.0);
    float total = 0.0;
    float3 param_5;
    float3 param_6;
    float3 param_7;
    for (int dy = -2; dy <= 2; dy++)
    {
        for (int dx = -2; dx <= 2; dx++)
        {
            int2 other = int2(pixel) + int2(dx, dy);
            bool _3197 = other.x < 0;
            bool _3204;
            if (!_3197)
            {
                _3204 = other.y < 0;
            }
            else
            {
                _3204 = _3197;
            }
            bool _3214;
            if (!_3204)
            {
                _3214 = other.x >= int(_1076.size.x);
            }
            else
            {
                _3214 = _3204;
            }
            bool _3224;
            if (!_3214)
            {
                _3224 = other.y >= int(_1076.size.y);
            }
            else
            {
                _3224 = _3214;
            }
            if (_3224)
            {
                continue;
            }
            uint2 param_4 = uint2(other);
            bool _3237 = surface_at(param_4, param_5, param_6, param_7, _1076, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
     )msl",
    R"msl(       float3 other_origin = param_5;
            float3 other_normal = param_6;
            float3 other_near = param_7;
            if (!_3237)
            {
                continue;
            }
            float facing = fast::max(0.0, dot(normal, other_normal));
            for (int i = 0; i < 3; i++)
            {
                facing *= facing;
            }
            float off = abs(dot(normal, other_origin - origin));
            float weight = facing * fast::max(0.0, 1.0 - (off / reach));
            spvImageFence(gi_traced);
            sum += (gi_traced.read(uint2(other)).xyz * weight);
            total += weight;
        }
    }
    return sum / float3(total);
}

static inline __attribute__((always_inline))
float next_random(thread const uint& seed, thread uint& counter)
{
    uint param = counter;
    uint _3306 = mix_bits(param);
    uint param_1 = seed ^ _3306;
    uint _3309 = mix_bits(param_1);
    uint bits = _3309;
    counter++;
    uint param_2 = bits;
    return unit_of(param_2);
}

static inline __attribute__((always_inline))
float burley_profile_f(thread const float& r, thread const float& d)
{
    if (!(d > 0.0))
    {
        return 0.0;
    }
    float rs = fast::max(r, 9.9999999747524270787835121154785e-07);
    return (exp((-rs) / d) + exp((-rs) / (3.0 * d))) / ((25.1327419281005859375 * d) * rs);
}

static inline __attribute__((always_inline))
BssrdfExit sample_skin_bssrdf(thread const uint& target_draw, thread const float& scatter_distance_m, thread const float3& p_in, thread const float3& n_frame, thread const float3& ray_origin, thread const uint& seed, thread uint& counter, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _900, const raytracing::acceleration_structure<raytracing::instancing> scene, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& probe)
{
    BssrdfExit exit_out;
    exit_out.hit = short(false);
    exit_out.point = float3(0.0);
    exit_out.normal = float3(0.0);
    exit_out.face = float3(0.0);
    exit_out.base = float3(0.0);
    exit_out.weight = float3(0.0);
    exit_out.metallic = 0.0;
    float3 d_rgb = float3(1.0, 0.388999998569488525390625, 0.1940000057220458984375) * scatter_distance_m;
    uint param = seed;
    uint param_1 = counter;
    float _3392 = next_random(param, param_1);
    counter = param_1;
    float u_ch = _3392;
    float _3398;
    if (u_ch < 0.3333333432674407958984375)
    {
        _3398 = d_rgb.x;
    }
    else
    {
        float _3407;
        if (u_ch < 0.666666686534881591796875)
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
    float u_r = fast::max(_3429, 1.0000000116860974230803549289703e-07);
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
    if (!(d_ch > 0.0))
    {
        return exit_out;
    }
    float r_max = 19.8602237701416015625 * d_ch;
    float _3471;
    if (u_mix < 0.25)
    {
        _3471 = (-d_ch) * log(u_r);
    }
    else
    {
        _3471 = ((-3.0) * d_ch) * log(u_r);
    }
    float r = _3471;
    if (!(r < r_max))
    {
        return exit_out;
    }
    float half_len = sqrt(fast::max(0.0, (r_max * r_max) - (r * r)));
    if (!(half_len > 9.9999999747524270787835121154785e-07))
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
    if (u_axis < 0.5)
    {
        axis = n_frame;
        u_vec = t;
        v_vec = b;
    }
    else
    {
        if (u_axis < 0.75)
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
    float phi = 6.283185482025146484375 * u_phi;
    float3 p_disc = (p_in + (u_vec * (r * cos(phi)))) + (v_vec * (r * sin(phi)));
    float3 probe_origin = p_disc + (axis * half_len);
    float3 probe_dir = -axis;
    float probe_len = 2.0 * half_len;
    Draw _3579;
    _3579.albedo = _900.draws[target_draw].albedo;
    _3579.emission = _900.draws[target_draw].emission;
    _3579.surface = _900.draws[target_draw].surface;
    _3579.metallic_channel = _900.draws[target_draw].metallic_channel;
    _3579.roughness_channel = _900.draws[target_draw].roughness_channel;
    _3579.options = _900.draws[target_draw].options;
    _3579.normal_rows[0] = _900.draws[target_draw].normal_rows[0];
    _3579.normal_rows[1] = _900.draws[target_draw].normal_rows[1];
    _3579.normal_rows[2] = _900.draws[target_draw].normal_rows[2];
    _3579.uv1 = _900.draws[target_draw].uv1;
    _3579.buffers = _900.draws[target_draw].buffers;
    _3579.textures = _900.draws[target_draw].textures;
    _3579.more = _900.draws[target_draw].more;
    _3579.look = _900.draws[target_draw].look;
    _3579.look_detail = _900.draws[target_draw].look_detail;
    _3579.skin_textures = _900.draws[target_draw].skin_textures;
    Draw draw = _3579;
    uint flags = draw.options.x;
    bool alpha_tested = (flags & 68u) != 0u;
    uint hit_count = 0u;
    uint chosen_prim = 0u;
    float2 chosen_bary = float2(0.0);
    float4x3 chosen_xform = float4x3(float3(1.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), float3(0.0, 0.0, 1.0), float3(0.0));
    probe.reset(ray(probe_origin, probe_dir, 0.0, probe_len), scene, 1u, spvMakeIntersectionParams(2u));
    for (;;)
    {
        bool _3603 = probe.next();
        if (_3603)
        {
            int _3605 = probe.get_candidate_user_instance_id();
            uint cand_idx = uint(_3605);
            if (cand_idx != target_draw)
            {
                continue;
            }
            float _3614 = probe.get_candidate_triangle_distance();
            float cand_t = _3614;
            if (!((cand_t > 0.0) && (cand_t < probe_len)))
            {
                continue;
            }
            int _3626 = probe.get_candidate_primitive_id();
            uint cand_prim = uint(_3626);
            float2 _3629 = probe.get_candidate_triangle_barycentric_coord();
            float2 cand_bary = _3629;
            float4x3 _3631 = probe.get_candidate_object_to_world_transform();
            float4x3 cand_xform = _3631;
            if (alpha_tested)
            {
                Draw param_15 = draw;
                uint param_16 = cand_prim;
                float2 param_17 = cand_bary;
                float4x3 param_18 = cand_xform;
                Pixel cand_px = pixel_at(param_15, param_16, param_17, param_18);
                Draw param_19 = draw;
                Pixel param_20 = cand_px;
                float cand_alpha = albedo_at(param_19, param_20, textures, texturesSmplr).w;
                if ((flags & 4u) != 0u)
                {
                    if (cand_alpha < as_type<float>(draw.options.y))
                    {
                        continue;
                    }
                }
                else
                {
                    bool _3667 = cand_alpha < 1.0;
                    bool _3681;
                    if (_3667)
                    {
)msl",
    R"msl(                        uint param_21 = cand_prim;
                        uint _3673 = mix_bits(param_21);
                        uint param_22 = probe_seed ^ _3673;
                        uint _3676 = mix_bits(param_22);
                        uint param_23 = _3676;
                        _3681 = unit_of(param_23) >= cand_alpha;
                    }
                    else
                    {
                        _3681 = _3667;
                    }
                    if (_3681)
                    {
                        continue;
                    }
                }
            }
            hit_count++;
            uint param_24 = hit_count;
            uint _3691 = mix_bits(param_24);
            uint param_25 = probe_seed ^ _3691;
            uint _3694 = mix_bits(param_25);
            uint param_26 = _3694;
            float u_res = unit_of(param_26);
            bool _3698 = hit_count == 1u;
            bool _3707;
            if (!_3698)
            {
                _3707 = (u_res * float(hit_count)) < 1.0;
            }
            else
            {
                _3707 = _3698;
            }
            if (_3707)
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
        base_out = srgb_to_linear(param_31) * texel(param_32, param_33, textures, texturesSmplr).xyz;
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
        float3 param_37 = albedo_at(param_35, param_36, textures, texturesSmplr).xyz;
        base_out = srgb_to_linear(param_37);
    }
    float exit_view_dist = length(pixel.world - ray_origin);
    Draw param_38 = draw;
    Pixel param_39 = pixel;
    bool param_40 = true;
    bool param_41 = true;
    float param_42 = exit_view_dist;
    float3 n_out = shade_normal(param_38, param_39, param_40, param_41, param_42, textures, texturesSmplr);
    uint param_43 = draw.textures.y;
    float2 param_44 = pixel.uv;
    float exit_metallic = draw.surface.x * dot(texel(param_43, param_44, textures, texturesSmplr), draw.metallic_channel);
    float3 face_out = fast::normalize(-pixel.face);
    if (dot(face_out, n_out) < 0.0)
    {
        face_out = -face_out;
    }
    float3 delta = pixel.world - p_in;
    float d2 = dot(delta, delta);
    float d_3d = sqrt(d2);
    spvUnsafeArray<float3, 3> _3829 = spvUnsafeArray<float3, 3>({ n_frame, t, b });
    spvUnsafeArray<float3, 3> axes = _3829;
    float pdf_mis = 0.0;
    for (int a = 0; a < 3; a++)
    {
        float proj_n = abs(dot(face_out, axes[a]));
        if (!(proj_n > 0.0))
        {
            continue;
        }
        float z_a = dot(delta, axes[a]);
        float r_a = sqrt(fast::max(0.0, d2 - (z_a * z_a)));
        float ch_pdf = 0.0;
        if (d_3d < (19.8602237701416015625 * d_rgb.x))
        {
            float param_45 = r_a;
            float param_46 = d_rgb.x;
            ch_pdf += (0.3333333432674407958984375 * burley_profile_f(param_45, param_46));
        }
        if (d_3d < (19.8602237701416015625 * d_rgb.y))
        {
            float param_47 = r_a;
            float param_48 = d_rgb.y;
            ch_pdf += (0.3333333432674407958984375 * burley_profile_f(param_47, param_48));
        }
        if (d_3d < (19.8602237701416015625 * d_rgb.z))
        {
            float param_49 = r_a;
            float param_50 = d_rgb.z;
            ch_pdf += (0.3333333432674407958984375 * burley_profile_f(param_49, param_50));
        }
        pdf_mis += ((_3833[a] * proj_n) * ch_pdf);
    }
    if (!(pdf_mis > 9.9999996826552253889678874634872e-21))
    {
        return exit_out;
    }
    float hit_scale = float(hit_count) / pdf_mis;
    exit_out.hit = short(true);
    exit_out.point = pixel.world;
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

static inline __attribute__((always_inline))
float3 direct_diffuse_light(thread const uint& layers, thread const float3& point, thread const float3& face, thread const float3& n, thread uint& counter, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1076, device Lights& _1471)
{
    float3 sum = float3(0.0);
    float3 toward;
    float _distance;
    for (uint k = 0u; k < _1076.size.w; k++)
    {
        Light _1691;
        _1691.position = _1471.lights[k].position;
        _1691.direction = _1471.lights[k].direction;
        _1691.color = _1471.lights[k].color;
        _1691.params = _1471.lights[k].params;
        _1691.masks = _1471.lights[k].masks;
        _1691.shadow = _1471.lights[k].shadow;
        Light light = _1691;
        if ((light.masks.x & layers) == 0u)
        {
            continue;
        }
        float attenuation = 1.0;
        if (light.direction.w == 0.0)
        {
            toward = fast::normalize(light.direction.xyz);
            _distance = 3.4028234663852885981170418348452e+38;
        }
        else
        {
            float3 to_light = light.position.xyz - point;
            _distance = length(to_light);
            if (!(_distance > 0.0))
            {
                continue;
            }
            toward = to_light / float3(_distance);
            float nd = _distance * light.position.w;
            nd *= nd;
            nd *= nd;
            nd = fast::max(1.0 - nd, 0.0);
            nd *= nd;
            float param = fast::max(_distance, 9.9999997473787516355514526367188e-05);
            float param_1 = -light.params.x;
            attenuation = nd * power(param, param_1);
            if (light.direction.w == 2.0)
            {
                float cone = light.params.y;
                float scos = fast::max(dot(-toward, light.direction.xyz), cone);
                float rim = fast::max(9.9999997473787516355514526367188e-05, (1.0 - scos) / (1.0 - cone));
                float param_2 = rim;
                float param_3 = light.params.z;
                attenuation *= (1.0 - power(param_2, param_3));
            }
            if (!(attenuation > 0.0))
            {
                continue;
            }
            _distance *= 0.99989998340606689453125;
        }
        float n_dot_l = dot(n, toward);
        if (n_dot_l <= 0.0)
        {
            continue;
        }
        float visible = 1.0;
        bool _1811 = light.masks.z != 0u;
        bool _1817;
        if (_1811)
        {
            _1817 = light.shadow.x > 0.0;
        }
        else
        {
            _1817 = _1811;
        }
        if (_1817)
        {
            counter++;
            float3 param_4 = point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float para)msl",
    R"msl(m_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1837 = blocked(param_7, param_8, param_9, param_10, _900, query, scene);
            if (_1837)
            {
                visible = 1.0 - light.shadow.x;
            }
        }
        if (visible <= 0.0)
        {
            continue;
        }
        sum += (light.color.xyz * (((attenuation * visible) * n_dot_l) / 3.1415927410125732421875));
    }
    return sum;
}

static inline __attribute__((always_inline))
float ggx(thread const float& cos_theta, thread const float& alpha)
{
    float a = cos_theta * alpha;
    float k = alpha / ((1.0 - (cos_theta * cos_theta)) + (a * a));
    return (k * k) / 3.1415927410125732421875;
}

static inline __attribute__((always_inline))
float smith(thread const float& cos_theta, thread const float& alpha)
{
    float a2 = alpha * alpha;
    return (2.0 * cos_theta) / (cos_theta + sqrt(a2 + (((1.0 - a2) * cos_theta) * cos_theta)));
}

static inline __attribute__((always_inline))
float3 light_compute(thread const float3& n, thread const float3& l, thread const float3& v, thread const float3& light_color, thread const float& attenuation, thread const float3& f0, thread const float& roughness, thread const float& metallic, thread const float& specular_amount, thread const float3& base)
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
    float param_11 = 0.25;
    float param_12 = 0.85000002384185791015625;
    float param_13 = 1.0;
    bool param_14 = false;
    return light_compute_ex(param, param_1, param_2, param_3, param_4, param_5, param_6, param_7, param_8, param_9, param_10, param_11, param_12, param_13, param_14);
}

static inline __attribute__((always_inline))
bool finite(thread const float3& v)
{
    bool _3362 = !any(isnan(v));
    bool _3369;
    if (_3362)
    {
        _3369 = !any(isinf(v));
    }
    else
    {
        _3369 = _3362;
    }
    return _3369;
}

static inline __attribute__((always_inline))
float4 trace_path(thread const float& x, thread const float& y, thread const uint& seed, thread uint& counter, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1076, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1471, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& probe)
{
    float2 ndc = float2(((x / float(_1076.size.x)) * 2.0) - 1.0, 1.0 - ((y / float(_1076.size.y)) * 2.0));
    float4 near_clip = _1076.to_world * float4(ndc, 1.0, 1.0);
    float4 far_clip = _1076.to_world * float4(ndc, 0.0, 1.0);
    float3 origin = near_clip.xyz / float3(near_clip.w);
    float3 direction = (far_clip.xyz / float3(far_clip.w)) - origin;
    float limit = length(direction);
    bool _4033 = !(limit > 0.0);
    bool _4039;
    if (!_4033)
    {
        _4039 = isinf(limit);
    }
    else
    {
        _4039 = _4033;
    }
    bool _4045;
    if (!_4039)
    {
        _4045 = isnan(limit);
    }
    else
    {
        _4045 = _4039;
    }
    if (_4045)
    {
        float4 half_clip = _1076.to_world * float4(ndc, 0.5, 1.0);
        direction = (half_clip.xyz / float3(half_clip.w)) - origin;
        limit = 3.4028234663852885981170418348452e+38;
    }
    direction = fast::normalize(direction);
    float3 light = float3(0.0);
    float3 throughput = float3(1.0);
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
        uint _4078 = mix_bits(param);
        uint param_1 = seed ^ _4078;
        uint _4081 = mix_bits(param_1);
        uint trace_seed = _4081;
        counter++;
        float3 param_2 = origin;
        float3 param_3 = direction;
        float param_4 = limit;
        uint param_5 = trace_seed;
        bool param_6 = true;
        uint param_7 = counter;
        Met _4096 = meet(param_2, param_3, param_4, param_5, param_6, param_7, textures, texturesSmplr, _900, query, scene, _1076, _1471, query_1);
        counter = param_7;
        Met met = _4096;
        if (!bool(met.hit))
        {
            if (bounce == 0u)
            {
                return float4(light, 1.0);
            }
            float3 param_8 = direction;
            light += (throughput * environment(param_8, _1076, environment_map, environment_mapSmplr));
            break;
        }
        if (bool(met.unshaded))
        {
            light += (throughput * met.base);
            break;
        }
        light += (throughput * (met.emitted + met.direct));
        bool _4149;
        if (bool(met.skin_look))
        {
            _4149 = met.scatter_distance_m > 0.0;
        }
        else
        {
            _4149 = bool(met.skin_look);
        }
        bool _4155;
        if (_4149)
        {
            _4155 = met.metallic < 1.0;
        }
        else
        {
            _4155 = _4149;
        }
        bool is_skin_sss = _4155;
        bssrdf_exit.hit = short(false);
        if (is_skin_sss)
        {
            uint param_9 = met.draw_index;
            float param_10 = met.scatter_distance_m;
            float3 param_11 = met.point;
            float3 param_12 = met.face;
            float3 param_13 = origin;
            uint param_14 = seed;
            uint param_15 = counter;
            BssrdfExit _4179 = sample_skin_bssrdf(param_9, param_10, param_11, param_12, param_13, param_14, param_15, textures, texturesSmplr, _900, scene, probe);
            counter = param_15;
            bssrdf_exit = _4179;
            if (bool(bssrdf_exit.hit))
            {
                uint param_16 = ((device uint*)&_900.draws[met.draw_index].options)[2u];
                float3 param_17 = bssrdf_exit.point;
                float3 param_18 = bssrdf_exit.face;
                float3 param_19 = bssrdf_exit.normal;
                uint param_20 = counter;
                float3 _4202 = direct_diffuse_light(param_16, param_17, param_18, param_19, param_20, _900, query, scene, _1076, _1471);
                counter = param_20;
                float3 diff_light = _4202;
                light += ((((throughput * bssrdf_exit.weight) * bssrdf_exit.base) * (1.0 - bssrdf_exit.metallic)) * diff_light);
            }
        }
        if (bounce >= _1076.paths.z)
        {
            break;
        }
        float3 n = met.normal;
        float roughness = fast::max(met.roughness, 0.02999999932944774627685546875);
        float alpha = roughness * roughness;
        float n_dot_v = fast::max(dot(n, met.v), 9.9999997473787516355514526367188e-05);
        float diffuse_weight = (1.0 - met.metallic) * dot(met.base, float3(0.2125999927520751953125, 0.715200006961822509765625, 0.072200000286102294921875));
        float param_21 = n_dot_v;
        float fresnel = schlick_fresnel(param_21);
        float specular_weight = (((met.f0.x + ((1.0 - met.f0.x) * fresnel)) + (met.f0.y + ((1.0 - met.f0.y) * fresnel))) + (met.f0.z + ((1.0 - met.f0.z) * fresnel))) / 3.0;
        if (bool(met.skin_look))
        {
            specular_weight *= met.cavity_factor;
        }
        float total = diffuse_weight + specular_weight;
        if (!(total > 0.0))
        {
            break;
        }
        float specular_share = specular_weight / total;
        bool _4310 = diffuse_weight > 0.0;
        b)msl",
    R"msl(ool _4319;
        if (_4310)
        {
            _4319 = (!bool(met.skin_look)) || (specular_weight > 0.0);
        }
        else
        {
            _4319 = _4310;
        }
        if (_4319)
        {
            specular_share = fast::clamp(specular_share, 0.100000001490116119384765625, 0.89999997615814208984375);
        }
        uint param_22 = seed;
        uint param_23 = counter;
        float _4331 = next_random(param_22, param_23);
        counter = param_23;
        float pick = _4331;
        uint param_24 = seed;
        uint param_25 = counter;
        float _4338 = next_random(param_24, param_25);
        counter = param_25;
        float u1 = _4338;
        uint param_26 = seed;
        uint param_27 = counter;
        float _4345 = next_random(param_26, param_27);
        counter = param_27;
        float u2 = _4345;
        if (bool(met.skin_look))
        {
            float r2 = fast::max(met.skin_roughness_2, 0.02999999932944774627685546875);
            float a2 = r2 * r2;
            float lobe_mix = fast::clamp(met.skin_lobe_mix, 0.0, 1.0);
            if (is_skin_sss)
            {
                if (pick < specular_share)
                {
                    uint param_28 = seed;
                    uint param_29 = counter;
                    float _4376 = next_random(param_28, param_29);
                    counter = param_29;
                    float alpha_pick = (_4376 < lobe_mix) ? a2 : alpha;
                    float3 param_30 = n;
                    float3 param_31 = met.v;
                    float param_32 = alpha_pick;
                    float param_33 = u1;
                    float param_34 = u2;
                    float3 h = sample_visible_normal(param_30, param_31, param_32, param_33, param_34);
                    bounced = (h * (2.0 * dot(met.v, h))) - met.v;
                    float n_dot_l = dot(n, bounced);
                    bool _4412 = n_dot_l <= 0.0;
                    bool _4421;
                    if (!_4412)
                    {
                        _4421 = dot(met.face, bounced) <= 0.0;
                    }
                    else
                    {
                        _4421 = _4412;
                    }
                    if (_4421)
                    {
                        break;
                    }
                    float3 h_eval = fast::normalize(met.v + bounced);
                    float n_dot_h = fast::clamp(dot(n, h_eval), 0.0, 1.0);
                    float param_35 = n_dot_h;
                    float param_36 = alpha;
                    float param_37 = n_dot_v;
                    float param_38 = alpha;
                    float pdf1 = (ggx(param_35, param_36) * smith(param_37, param_38)) / (4.0 * n_dot_v);
                    float param_39 = n_dot_h;
                    float param_40 = a2;
                    float param_41 = n_dot_v;
                    float param_42 = a2;
                    float pdf2 = (ggx(param_39, param_40) * smith(param_41, param_42)) / (4.0 * n_dot_v);
                    float pdf = specular_share * mix(pdf1, pdf2, lobe_mix);
                    if (!(pdf > 0.0))
                    {
                        break;
                    }
                    float3 param_43 = n;
                    float3 param_44 = bounced;
                    float3 param_45 = met.v;
                    float3 param_46 = float3(1.0);
                    float param_47 = 1.0;
                    float3 param_48 = met.f0;
                    float param_49 = roughness;
                    float param_50 = met.metallic;
                    float param_51 = 1.0;
                    float3 param_52 = met.base;
                    bool param_53 = true;
                    float param_54 = r2;
                    float param_55 = lobe_mix;
                    float param_56 = met.cavity_factor;
                    bool param_57 = true;
                    float3 spec = light_compute_ex(param_43, param_44, param_45, param_46, param_47, param_48, param_49, param_50, param_51, param_52, param_53, param_54, param_55, param_56, param_57);
                    throughput *= (spec / float3(pdf));
                    float3 param_58 = met.point;
                    float3 param_59 = met.face;
                    float3 param_60 = bounced;
                    origin = offset(param_58, param_59, param_60);
                }
                else
                {
                    if (!bool(bssrdf_exit.hit))
                    {
                        break;
                    }
                    float3 param_61 = bssrdf_exit.normal;
                    basis(param_61, param_62, param_63);
                    float3 bt = param_62;
                    float3 bb = param_63;
                    float br = sqrt(u1);
                    float bturn = 6.283185482025146484375 * u2;
                    bounced = fast::normalize(((bt * (br * cos(bturn))) + (bb * (br * sin(bturn)))) + (bssrdf_exit.normal * sqrt(fast::max(0.0, 1.0 - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0 - bssrdf_exit.metallic)) / float3(1.0 - specular_share));
                    float3 param_64 = bssrdf_exit.point;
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
                    float _4615 = next_random(param_67, param_68);
                    counter = param_68;
                    float alpha_pick_1 = (_4615 < lobe_mix) ? a2 : alpha;
                    float3 param_69 = n;
                    float3 param_70 = met.v;
                    float param_71 = alpha_pick_1;
                    float param_72 = u1;
                    float param_73 = u2;
                    float3 h_1 = sample_visible_normal(param_69, param_70, param_71, param_72, param_73);
                    bounced = (h_1 * (2.0 * dot(met.v, h_1))) - met.v;
                }
                else
                {
                    float3 param_74 = n;
                    basis(param_74, param_75, param_76);
                    float3 t = param_75;
                    float3 b = param_76;
                    float r = sqrt(u1);
                    float turn = 6.283185482025146484375 * u2;
                    bounced = fast::normalize(((t * (r * cos(turn))) + (b * (r * sin(turn)))) + (n * sqrt(fast::max(0.0, 1.0 - u1))));
                }
                float n_dot_l_1 = dot(n, bounced);
                bool _4687 = n_dot_l_1 <= 0.0;
                bool _4696;
                if (!_4687)
                {
                    _4696 = dot(met.face, bounced) <= 0.0;
                }
                else
                {
                    _4696 = _4687;
                }
                if (_4696)
                {
                    break;
                }
                float3 h_eval_1 = fast::normalize(met.v + bounced);
                float n_dot_h_1 = fast::clamp(dot(n, h_eval_1), 0.0, 1.0);
                float param_77 = n_dot_h_1;
                float param_78 = alpha;
                float param_79 = n_dot_v;
                float param_80 = alpha;
                float pdf1_1 = (ggx(param_77, param_78) * smith(param_79, param_80)) / (4.0 * n_dot_v);
                float param_81 = n_dot_h_1;
                float param_82 = a2;
                float param_83 = n_dot_v;
                float param_84 = a2;
                float pdf2_1 = (ggx(param_81, param_82) * smith(param_83, param_84)) / (4.0 * n_dot_v);
                float specular_pdf = mix(pdf1_1, pdf2_1, lobe_mix);
   )msl",
    R"msl(             float pdf_1 = (specular_share * specular_pdf) + (((1.0 - specular_share) * n_dot_l_1) / 3.1415927410125732421875);
                if (!(pdf_1 > 0.0))
                {
                    break;
                }
                float3 param_85 = n;
                float3 param_86 = bounced;
                float3 param_87 = met.v;
                float3 param_88 = float3(1.0);
                float param_89 = 1.0;
                float3 param_90 = met.f0;
                float param_91 = roughness;
                float param_92 = met.metallic;
                float param_93 = 1.0;
                float3 param_94 = met.base;
                bool param_95 = true;
                float param_96 = r2;
                float param_97 = lobe_mix;
                float param_98 = met.cavity_factor;
                bool param_99 = false;
                float3 reflected = light_compute_ex(param_85, param_86, param_87, param_88, param_89, param_90, param_91, param_92, param_93, param_94, param_95, param_96, param_97, param_98, param_99);
                throughput *= (reflected / float3(pdf_1));
                float3 param_100 = met.point;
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
                bounced = (h_2 * (2.0 * dot(met.v, h_2))) - met.v;
            }
            else
            {
                float3 param_108 = n;
                basis(param_108, param_109, param_110);
                float3 t_1 = param_109;
                float3 b_1 = param_110;
                float r_1 = sqrt(u1);
                float turn_1 = 6.283185482025146484375 * u2;
                bounced = fast::normalize(((t_1 * (r_1 * cos(turn_1))) + (b_1 * (r_1 * sin(turn_1)))) + (n * sqrt(fast::max(0.0, 1.0 - u1))));
            }
            float n_dot_l_2 = dot(n, bounced);
            bool _4880 = n_dot_l_2 <= 0.0;
            bool _4889;
            if (!_4880)
            {
                _4889 = dot(met.face, bounced) <= 0.0;
            }
            else
            {
                _4889 = _4880;
            }
            if (_4889)
            {
                break;
            }
            float3 h_3 = fast::normalize(met.v + bounced);
            float param_111 = fast::clamp(dot(n, h_3), 0.0, 1.0);
            float param_112 = alpha;
            float param_113 = n_dot_v;
            float param_114 = alpha;
            float specular_pdf_1 = (ggx(param_111, param_112) * smith(param_113, param_114)) / (4.0 * n_dot_v);
            float pdf_2 = (specular_share * specular_pdf_1) + (((1.0 - specular_share) * n_dot_l_2) / 3.1415927410125732421875);
            if (!(pdf_2 > 0.0))
            {
                break;
            }
            float3 param_115 = n;
            float3 param_116 = bounced;
            float3 param_117 = met.v;
            float3 param_118 = float3(1.0);
            float param_119 = 1.0;
            float3 param_120 = met.f0;
            float param_121 = roughness;
            float param_122 = met.metallic;
            float param_123 = 1.0;
            float3 param_124 = met.base;
            float3 reflected_1 = light_compute(param_115, param_116, param_117, param_118, param_119, param_120, param_121, param_122, param_123, param_124);
            throughput *= (reflected_1 / float3(pdf_2));
            float3 param_125 = met.point;
            float3 param_126 = met.face;
            float3 param_127 = bounced;
            origin = offset(param_125, param_126, param_127);
        }
        if ((bounce + 1u) >= 3u)
        {
            float keep = fast::min(fast::max(throughput.x, fast::max(throughput.y, throughput.z)), 0.949999988079071044921875);
            uint param_128 = seed;
            uint param_129 = counter;
            float _4991 = next_random(param_128, param_129);
            counter = param_129;
            if (!(_4991 < keep))
            {
                break;
            }
            throughput /= float3(keep);
        }
        float3 param_130 = throughput;
        if (!finite(param_130))
        {
            break;
        }
        direction = bounced;
        limit = 3.4028234663852885981170418348452e+38;
        bounce++;
        continue;
    }
    return float4(light, 0.0);
}

static inline __attribute__((always_inline))
void trace_paths(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _900, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1076, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1471, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& probe, device Sums& _5033)
{
    uint at = (pixel.y * _1076.size.x) + pixel.x;
    float4 sum = _5033.sums[at];
    for (uint s = _1076.paths.x; s < (_1076.paths.x + _1076.paths.y); s++)
    {
        uint param = pixel.x;
        uint _5057 = mix_bits(param);
        uint param_1 = _5057 ^ pixel.y;
        uint _5062 = mix_bits(param_1);
        uint param_2 = _5062 ^ s;
        uint _5066 = mix_bits(param_2);
        uint seed = _5066;
        uint counter = 0u;
        uint param_3 = seed;
        uint param_4 = counter;
        float _5073 = next_random(param_3, param_4);
        counter = param_4;
        float jx = _5073;
        uint param_5 = seed;
        uint param_6 = counter;
        float _5080 = next_random(param_5, param_6);
        counter = param_6;
        float jy = _5080;
        float param_7 = float(pixel.x) + jx;
        float param_8 = float(pixel.y) + jy;
        uint param_9 = seed;
        uint param_10 = counter;
        float4 _5099 = trace_path(param_7, param_8, param_9, param_10, textures, texturesSmplr, _900, query, scene, _1076, environment_map, environment_mapSmplr, _1471, query_1, probe);
        counter = param_10;
        float4 light = _5099;
        for (uint c = 0u; c < 3u; c++)
        {
            bool _5113 = !isnan(light[c]);
            bool _5121;
            if (_5113)
            {
                _5121 = !isinf(light[c]);
            }
            else
            {
                _5121 = _5113;
            }
            if (_5121)
            {
                sum[c] += light[c];
            }
        }
        sum.w += light.w;
    }
    _5033.sums[at] = sum;
}

kernel void main0(constant spvDescriptorSetBuffer0& spvDescriptorSet0 [[buffer(0)]], uint3 gl_GlobalInvocationID [[thread_position_in_grid]])
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _5154 = pixel.x >= (*spvDescriptorSet0.m_1076).size.x;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> query;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> query_1;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> probe;
    bool _5163;
    if (!_5154)
    {
        _5163 = pixel.y >= (*spvDescriptorSet0.m_1076).size.y;
    }
    else
    {
        _5163 = _5154;
    }
    if (_5163)
    {
        return;
    }
    if (_5168)
    {
        uint2 param = pixel;
        float4 _5177 = reflections(param, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_900), query, spvDescriptorSet0.scene, (*spvD)msl",
    R"msl(escriptorSet0.m_1076), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1471), query_1, spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr);
        spvDescriptorSet0.reflection_image.write(_5177, uint2(int2(pixel)));
    }
    else
    {
        if (_5179)
        {
            uint2 param_1 = pixel;
            float3 _5187 = traced_light(param_1, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_900), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_1076), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1471), query_1, spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr);
            spvDescriptorSet0.gi_traced.write(float4(_5187, 1.0), uint2(int2(pixel)));
        }
        else
        {
            if (_5193)
            {
                uint2 param_2 = pixel;
                spvDescriptorSet0.gi_image.write(float4(smoothed_light(param_2, (*spvDescriptorSet0.m_1076), spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr, spvDescriptorSet0.gi_traced), 1.0), uint2(int2(pixel)));
            }
            else
            {
                if (_5208)
                {
                    uint2 param_3 = pixel;
                    trace_paths(param_3, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_900), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_1076), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1471), query_1, probe, (*spvDescriptorSet0.m_5033));
                }
                else
                {
                    uint at = (pixel.y * (*spvDescriptorSet0.m_1076).size.x) + pixel.x;
                    float4 sum = (*spvDescriptorSet0.m_5033).sums[at];
                    float3 seen = spvDescriptorSet0.background.read(uint2(int2(pixel)), 0).xyz;
                    float share = 1.0 / float((*spvDescriptorSet0.m_1076).paths.x + (*spvDescriptorSet0.m_1076).paths.y);
                    spvDescriptorSet0.reflection_image.write(float4((sum.xyz + (seen * sum.w)) * share, 1.0), uint2(int2(pixel)));
                }
            }
        }
    }
}

)msl"};

inline constexpr int kRayLightMslIds[][2] = {{0, -1}, {1, 2}, {3, 4}, {5, -1}, {6, -1}, {7, -1}, {8, -1}, {9, 10}, {11, 75}, {139, -1}, {140, -1}, {141, -1}, {142, 143}};

inline constexpr std::uint64_t kRayLightMslFrom = 0x5768f14766047cf5ULL;

}
