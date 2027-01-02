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
    short enamel_look;
    short eye_dielectric;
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
constant bool _5669 = (kPass == 0u);
constant bool _5680 = (kPass == 1u);
constant bool _5694 = (kPass == 2u);
constant bool _5709 = (kPass == 3u);
constant uint3 gl_WorkGroupSize [[maybe_unused]] = uint3(8u, 8u, 1u);

struct spvDescriptorSetBuffer0
{
    raytracing::acceleration_structure<raytracing::instancing> scene [[id(0)]];
    depth2d<float> depth_texture [[id(1)]];
    sampler depth_textureSmplr [[id(2)]];
    texture2d<float> normal_texture [[id(3)]];
    sampler normal_textureSmplr [[id(4)]];
    texture2d<float, access::write> reflection_image [[id(5)]];
    constant Frame* m_1175 [[id(6)]];
    device Draws* m_908 [[id(7)]];
    device Lights* m_1570 [[id(8)]];
    texturecube<float> environment_map [[id(9)]];
    sampler environment_mapSmplr [[id(10)]];
    array<texture2d<float>, 64> textures [[id(11)]];
    array<sampler, 64> texturesSmplr [[id(75)]];
    texture2d<float, access::read_write> gi_traced [[id(139)]];
    texture2d<float, access::write> gi_image [[id(140)]];
    device Sums* m_5534 [[id(141)]];
    texture2d<float> background [[id(142)]];
    sampler backgroundSmplr [[id(143)]];
};

constant spvUnsafeArray<float, 3> _4038 = spvUnsafeArray<float, 3>({ 0.5, 0.25, 0.25 });

static inline __attribute__((always_inline))
bool surface_at(thread const uint2& pixel, thread float3& origin, thread float3& normal, thread float3& near, constant Frame& _1175, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    origin = float3(0.0);
    normal = float3(0.0);
    near = float3(0.0);
    float depth = float4(depth_texture.read(uint2(int2(pixel)), 0)).x;
    if (!(depth > 0.0))
    {
        return false;
    }
    float2 ndc = float2((((float(pixel.x) + 0.5) / float(_1175.size.x)) * 2.0) - 1.0, 1.0 - (((float(pixel.y) + 0.5) / float(_1175.size.y)) * 2.0));
    float4 clip = _1175.to_world * float4(ndc, depth, 1.0);
    float3 world = clip.xyz / float3(clip.w);
    float4 near_clip = _1175.to_world * float4(ndc, 1.0, 1.0);
    near = near_clip.xyz / float3(near_clip.w);
    float3 seen = float3(dot(_1175.view_rows[0].xyz, world) + _1175.view_rows[0].w, dot(_1175.view_rows[1].xyz, world) + _1175.view_rows[1].w, dot(_1175.view_rows[2].xyz, world) + _1175.view_rows[2].w);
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
    normal = ((_1175.view_rows[0].xyz * (facing.x / normal_size)) + (_1175.view_rows[1].xyz * (facing.y / normal_size))) + (_1175.view_rows[2].xyz * (facing.z / normal_size));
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
    float3 para)msl",
    R"msl(m = n;
    float3 param_1;
    float3 param_2;
    basis(param, param_1, param_2);
    float3 t = param_1;
    float3 b = param_2;
    float3 vl = float3(dot(v, t), dot(v, b), dot(v, n));
    float3 vh = fast::normalize(float3(alpha * vl.x, alpha * vl.y, vl.z));
    float lensq = (vh.x * vh.x) + (vh.y * vh.y);
    float3 _407;
    if (lensq > 0.0)
    {
        _407 = float3(-vh.y, vh.x, 0.0) / float3(sqrt(lensq));
    }
    else
    {
        _407 = float3(1.0, 0.0, 0.0);
    }
    float3 t1 = _407;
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
    uint _862 = index;
    return textures[_862].sample(texturesSmplr[_862], uv, level(0.0));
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
bool keeps(thread const raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, thread const float3& direction, thread const uint& seed, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _908)
{
    int _897 = query.get_candidate_user_instance_id();
    uint index = uint(_897);
    int _900 = query.get_candidate_primitive_id();
    uint primitive = uint(_900);
    Draw _913;
    _913.albedo = _908.draws[index].albedo;
    _913.emission = _908.draws[index].emission;
    _913.surface = _908.draws[index].surface;
    _913.metallic_channel = _908.draws[index].metallic_channel;
    _913.roughness_channel = _908.draws[index].roughness_channel;
    _913.options = _908.draws[index].options;
    _913.normal_rows[0] = _908.draws[index].normal_rows[0];
    _913.normal_rows[1] = _908.draws[index].normal_rows[1];
    _913.normal_rows[2] = _908.draws[index].normal_rows[2];
    _913.uv1 = _908.draws[index].uv1;
    _913.buffers = _908.draws[index].buffers;
    _913.textures = _908.draws[index].textures;
    _913.more = _908.draws[index].more;
    _913.look = _908.draws[index].look;
    _913.look_detail = _908.draws[index].look_detail;
    _913.skin_textures = _908.draws[index].skin_textures;
    Draw draw = _913;
    uint cull = draw.more.y;
    uint flags = draw.options.x;
    bool tested = (flags & 68u) != 0u;
    if ((cull == 2u) && (!tested))
    {
        return true;
    }
    float2 _936 = query.get_candidate_triangle_barycentric_coord();
    float4x3 _937 = query.get_candidate_object_to_world_transform();
    Draw param = draw;
    uint param_1 = primitive;
    float2 param_2 = _936;
    float4x3 param_3 = _937;
    Pixel pixel = pixel_at(param, param_1, param_2, param_3);
    bool front = dot(direction, pixel.face) > 0.0;
    bool _955 = (cull == 0u) && (!front);
    bool _963;
    if (!_955)
    {
        _963 = (cull == 1u) && front;
    }
    else
    {
        _963 = _955;
    }
    if (_963)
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
    bool _992 = alpha >= 1.0;
    bool _1011;
    if (!_992)
    {
        uint param_6 = primitive;
        uint _1000 = mix_bits(param_6);
        uint param_7 = index ^ _1000;
        uint _1003 = mix_bits(param_7);
        uint param_8 = seed ^ _1003;
        uint _1006 = mix_bits(param_8);
        uint param_9 = _1006;
        _1011 = un)msl",
    R"msl(it_of(param_9) < alpha;
    }
    else
    {
        _1011 = _992;
    }
    return _1011;
}

static inline __attribute__((always_inline))
bool is_eye_shell_draw(thread const Draw& draw)
{
    bool _1018 = draw.look.x > 1.5;
    bool _1025;
    if (_1018)
    {
        _1025 = draw.look.x < 2.5;
    }
    else
    {
        _1025 = _1018;
    }
    bool _1032;
    if (_1025)
    {
        _1032 = draw.look_detail.w < 0.5;
    }
    else
    {
        _1032 = _1025;
    }
    return _1032;
}

static inline __attribute__((always_inline))
float3 srgb_to_linear(thread const float3& color)
{
    return color * ((color * ((color * 0.305306017398834228515625) + float3(0.6821711063385009765625))) + float3(0.01252287812530994415283203125));
}

static inline __attribute__((always_inline))
bool is_eye_cornea_uv(thread const Draw& draw, thread const float2& uv)
{
    Draw param = draw;
    if (!is_eye_shell_draw(param))
    {
        return false;
    }
    float r_eye = fast::max(draw.look_detail.z, 0.00200000009499490261077880859375);
    float r_iris = fast::max(draw.look.z, 0.0005000000237487256526947021484375);
    float limbus = fast::max(draw.look_detail.y, 4.9999998736893758177757263183594e-05);
    float2 xy = (uv - float2(0.5)) * (4.0 * r_eye);
    float rho = length(xy);
    return rho <= (r_iris + (0.5 * limbus));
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
    bool _2021;
    if (skin_look)
    {
        _2021 = (flags & 262144u) != 0u;
    }
    else
    {
        _2021 = skin_look;
    }
    bool _2027;
    if (_2021)
    {
        _2027 = draw.look_detail.x > 0.0;
    }
    else
    {
        _2027 = _2021;
    }
    if (_2027)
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
            float3 _2066 = mapped;
            float2 _2070 = (_2066.xy * 2.0) - float2(1.0);
            mapped.x = _2070.x;
            mapped.y = _2070.y;
            mapped.z = sqrt(fast::max(0.0, 1.0 - dot(mapped.xy, mapped.xy)));
            base_ts = fast::normalize(mix(base_ts, mapped, float3(draw.surface.w)));
        }
        uint param_2 = draw.skin_textures.z;
        float2 param_3 = pixel.uv * draw.look_detail.y;
        float3 dn = texel(param_2, param_3, textures, texturesSmplr).xyz;
        float3 _2104 = dn;
        float2 _2108 = (_2104.xy * 2.0) - float2(1.0);
        dn.x = _2108.x;
        dn.y = _2108.y;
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
        float3 _2199 = mapped_1;
        float2 _2203 = (_2199.xy * 2.0) - float2(1.0);
        mapped_1.x = _2203.x;
        mapped_1.y = _2203.y;
        mapped_1.z = sqrt(fast::max(0.0, 1.0 - dot(mapped_1.xy, mapped_1.xy)));
        float3 bent = ((pixel.tangent * mapped_1.x) + (pixel.binormal * mapped_1.y)) + (normal * mapped_1.z);
        return fast::normalize(mix(normal, bent, float3(draw.surface.w)));
    }
    return fast::normalize(normal);
}

static inline __attribute__((always_inline))
float power(thread const float& x, thread const float& y)
{
    float _532;
    if (x > 0.0)
    {
        _532 = exp(y * log(x));
    }
    else
    {
        _532 = 0.0;
    }
    return _532;
}

static inline __attribute__((always_inline))
float3 offset(thread const float3& point, thread const float3& face, thread const float3& direction)
{
    float size = fast::max(1.0, fast::max(abs(point.x), fast::max(abs(point.y), abs(point.z))));
    float amount = 9.9999997473787516355514526367188e-05 * size;
    float _1158;
    if (dot(face, direction) >= 0.0)
    {
        _1158 = amount;
    }
    else
    {
        _1158 = -amount;
    }
    return point + (face * _1158);
}

static inline __attribute__((always_inline))
bool blocked(thread const float3& origin, thread const float3& direction, thread const float& _distance, thread const uint& caster_mask, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene)
{
    query.reset(ray(origin, direction, 0.0, _distance), scene, 2u, spvMakeIntersectionParams(0u));
    for (;;)
    {
        bool _1089 = query.next();
        if (_1089)
        {
            int _1091 = query.get_candidate_user_instance_id();
            uint index = uint(_1091);
            Draw _1097;
            _1097.albedo = _908.draws[index].albedo;
            _1097.emission = _908.draws[index].emission;
            _1097.surface = _908.draws[index].surface;
            _1097.metallic_channel = _908.draws[index].metallic_channel;
            _1097.roughness_channel = _908.draws[index].roughness_channel;
            _1097.options = _908.draws[index].options;
            _1097.normal_rows[0] = _908.draws[index].normal_rows[0];
            _1097.normal_rows[1] = _908.draws[index].normal_rows[1];
            _1097.normal_rows[2] = _908.draws[index].normal_rows[2];
            _1097.uv1 = _908.draws[index].uv1;
            _1097.buffers = _908.draws[index].buffers;
            _1097.textures = _908.draws[index].textures;
            _1097.more = _908.draws[index].more;
            _1097.look = _908.draws[index].look;
            _1097.look_detail = _908.draws[index].look_detail;
            _1097.skin_textures = _908.draws[index].skin_textures;
            Draw draw = _1097;
            if ((draw.options.z & caster_mask) == 0u)
            {
                continue;
            }
            Draw param = draw;
            if (is_eye_shell_draw(param))
            {
                int _1112 = query.get_candidate_primitive_id();
                float2 _1114 = query.get_candidate_triangle_barycentric_coord();
                float4x3 _1115 = query.get_candidate_object_to_world_transform();
                Draw param_1 = draw;
                uint param_2 = uint(_1112);
                float2 param_3 = _1114;
                float4x3 param_4 = _1115;
                Pixel pixel = pixel_at(param_1, param_2, param_3, param_4);
                Draw param_5 = draw;
                float2 param_6 = pixel.uv;
                if (is_eye_cornea_uv(param_5, param_6))
                {
                    continue;
                }
            }
            query.commit_triangle_intersection();
            query.abort();
            continue;
        }
        else
        {
            break;
        }
    }
    uint _1131 = uint(query.get_committed_intersection_type());
    return _1131 != 0u;
}

stati)msl",
    R"msl(c inline __attribute__((always_inline))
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
            float alpha = roughness * roughness;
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
float3 direct_light(thread const uint& layers, thread const float3& point, thread const float3& face, thread const float3& n, thread const float3& v, thread const float3& f0, thread const float& roughness, thread const float& metallic, thread const float3& base, thread const bool& skin_look, thread const float& skin_roughness_2, thread const float& skin_lobe_mix, thread const float& cavity_factor, thread const bool& specular_only, thread uint& counter, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1175, device Lights& _1570)
{
    float3 sum = float3(0.0);
    float3 toward;
    float _distance;
    for (uint k = 0u; k < _1175.size.w; k++)
    {
        Light _1575;
        _1575.position = _1570.lights[k].position;
        _1575.direction = _1570.lights[k].direction;
        _1575.color = _1570.lights[k].color;
        _1575.params = _1570.lights[k].params;
        _1575.masks = _1570.lights[k].masks;
        _1575.shadow = _1570.lights[k].shadow;
        Light light = _1575;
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
        bool _1695 = light.masks.z != 0u;
        bool _1701;
        if (_1695)
        {
            _1701 = light.shadow.x > 0.0;
        }
        else
        {
            _1701 = _1695;
        }
        if (_1701)
        {
            counter++;
            float3 param_4 = point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1721 = blocked(param_7, param_8, param_9, param_10, _908, query, scene);
            if (_1721)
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

static)msl",
    R"msl( inline __attribute__((always_inline))
Met meet(thread const float3& origin, thread const float3& direction, thread const float& limit, thread const uint& seed, thread const bool& separate_sss, thread uint& counter, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1175, device Lights& _1570, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1)
{
    Met met;
    met.hit = short(false);
    met.unshaded = short(false);
    met.skin_look = short(false);
    met.enamel_look = short(false);
    met.eye_dielectric = short(false);
    met.eye_ior = 1.37600004673004150390625;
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
        bool _2287 = query_1.next();
        if (_2287)
        {
            float3 param = direction;
            uint param_1 = seed;
            if (keeps(query_1, param, param_1, textures, texturesSmplr, _908))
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
    uint _2295 = uint(query_1.get_committed_intersection_type());
    if (_2295 == 0u)
    {
        return met;
    }
    met.hit = short(true);
    int _2303 = query_1.get_committed_user_instance_id();
    uint index = uint(_2303);
    met.draw_index = index;
    Draw _2311;
    _2311.albedo = _908.draws[index].albedo;
    _2311.emission = _908.draws[index].emission;
    _2311.surface = _908.draws[index].surface;
    _2311.metallic_channel = _908.draws[index].metallic_channel;
    _2311.roughness_channel = _908.draws[index].roughness_channel;
    _2311.options = _908.draws[index].options;
    _2311.normal_rows[0] = _908.draws[index].normal_rows[0];
    _2311.normal_rows[1] = _908.draws[index].normal_rows[1];
    _2311.normal_rows[2] = _908.draws[index].normal_rows[2];
    _2311.uv1 = _908.draws[index].uv1;
    _2311.buffers = _908.draws[index].buffers;
    _2311.textures = _908.draws[index].textures;
    _2311.more = _908.draws[index].more;
    _2311.look = _908.draws[index].look;
    _2311.look_detail = _908.draws[index].look_detail;
    _2311.skin_textures = _908.draws[index].skin_textures;
    Draw draw = _2311;
    int _2313 = query_1.get_committed_primitive_id();
    float2 _2315 = query_1.get_committed_triangle_barycentric_coord();
    float4x3 _2316 = query_1.get_committed_object_to_world_transform();
    Draw param_2 = draw;
    uint param_3 = uint(_2313);
    float2 param_4 = _2315;
    float4x3 param_5 = _2316;
    Pixel pixel = pixel_at(param_2, param_3, param_4, param_5);
    uint flags = draw.options.x;
    bool front = dot(direction, pixel.face) > 0.0;
    Draw param_6 = draw;
    bool is_eye_shell = is_eye_shell_draw(param_6);
    float2 _2338;
    if (is_eye_shell)
    {
        _2338 = float2(fast::clamp(pixel.uv.x, 0.0, 1.0) * 0.5, fast::clamp(pixel.uv.y, 0.0, 1.0));
    }
    else
    {
        _2338 = pixel.uv;
    }
    float2 albedo_uv = _2338;
    if ((flags & 2048u) != 0u)
    {
        float3 param_7 = draw.albedo.xyz;
        uint param_8 = draw.textures.x;
        float2 param_9 = albedo_uv;
        float3 albedo_rgb = srgb_to_linear(param_7) * texel(param_8, param_9, textures, texturesSmplr).xyz;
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
        float4 color = draw.albedo * texel(param_11, param_12, textures, texturesSmplr);
        if ((flags & 2u) != 0u)
        {
            color *= pixel.color;
        }
        float3 param_13 = color.xyz;
        met.base = srgb_to_linear(param_13);
    }
    if ((flags & 1u) != 0u)
    {
        met.unshaded = short(true);
        return met;
    }
    uint param_14 = draw.textures.y;
    float2 param_15 = pixel.uv;
    met.metallic = draw.surface.x * dot(texel(param_14, param_15, textures, texturesSmplr), draw.metallic_channel);
    uint param_16 = draw.textures.z;
    float2 param_17 = pixel.uv;
    met.roughness = draw.surface.y * dot(texel(param_16, param_17, textures, texturesSmplr), draw.roughness_channel);
    bool _2451 = draw.look.x > 0.5;
    bool _2457;
    if (_2451)
    {
        _2457 = draw.look.x < 1.5;
    }
    else
    {
        _2457 = _2451;
    }
    bool is_skin = _2457;
    bool _2461 = draw.look.x > 1.5;
    bool _2467;
    if (_2461)
    {
        _2467 = draw.look.x < 2.5;
    }
    else
    {
        _2467 = _2461;
    }
    bool is_eye = _2467;
    bool _2471 = draw.look.x > 2.5;
    bool _2478;
    if (_2471)
    {
        _2478 = draw.look.x < 3.5;
    }
    else
    {
        _2478 = _2471;
    }
    bool is_enamel = _2478;
    bool _2486;
    if (is_eye)
    {
        _2486 = draw.look_detail.w > 0.5;
    }
    else
    {
        _2486 = is_eye;
    }
    bool is_iris_surface = _2486;
    met.skin_look = short(is_skin);
    met.enamel_look = short(is_enamel);
    met.skin_roughness_2 = draw.look.y;
    met.skin_lobe_mix = draw.look.z;
    if (is_skin)
    {
        float _2505;
        if ((flags & 131072u) != 0u)
        {
            uint param_18 = draw.skin_textures.y;
            float2 param_19 = pixel.uv;
            _2505 = texel(param_18, param_19, textures, texturesSmplr).x;
        }
        else
        {
            _2505 = 1.0;
        }
        float cavity = _2505;
        met.cavity_factor = 1.0 - (draw.look.w * (1.0 - cavity));
        float _2530;
        if ((flags & 65536u) != 0u)
        {
            uint param_20 = draw.skin_textures.x;
            float2 param_21 = pixel.uv;
            _2530 = texel(param_20, param_21, textures, texturesSmplr).x;
        }
        else
        {
            _2530 = 1.0;
        }
        float scatter_scale = _2530;
        bool _2545 = draw.skin_textures.w != 0u;
        bool _2551;
        if (_2545)
        {
            _2551 = draw.look_detail.w > 0.0;
        }
        else
        {
            _2551 = _2545;
        }
        if (_2551)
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
                float pupil_r = fast::clamp(draw.look_detail.x, 0.0500000007450580596923828125, 0.949999988079071044921875);
                float ix = (pixel.uv.x - 0.75) / 0.23999999463558197021484375;
                float iy = (pixel.uv.y - 0.5) / 0.4799999892711639404296875;
                float iris_r = sqrt((ix * ix) + (iy * iy));
                float pupil_mask = 1.0 - smoothstep(pupil_r - 0.0199999995529651641845703125, pupil_r + 0.0199999995529651641845703125, iris_r);
                met.base = mix(met.base, float3(0.0199999995529651641845703125), float3(pupil_mask));
                met.roughness = 0.949999988079071044921875;
                met.skin_look = short(false);
            }
            else
            {
                Draw param_22 = draw;
                float2 param_23 = pixel.uv;
                if (is_eye_cornea_uv(param_22, param_23))
                {
                    met.eye_dielectric = short(true))msl",
    R"msl(;
                    met.eye_ior = fast::max(draw.look.y, 1.00010001659393310546875);
                    met.roughness = 0.0199999995529651641845703125;
                }
                else
                {
                    met.roughness = 0.180000007152557373046875;
                    met.skin_look = short(true);
                    met.skin_roughness_2 = 0.4199999868869781494140625;
                    met.skin_lobe_mix = 0.85000002384185791015625;
                }
            }
        }
        else
        {
            if (is_enamel)
            {
                met.roughness = 0.2199999988079071044921875;
                bool _2643 = draw.skin_textures.w != 0u;
                bool _2649;
                if (_2643)
                {
                    _2649 = draw.look_detail.w > 0.0;
                }
                else
                {
                    _2649 = _2643;
                }
                if (_2649)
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
    float3 normal = shade_normal(param_24, param_25, param_26, param_27, param_28, textures, texturesSmplr);
    float3 emitted;
    if ((flags & 4096u) != 0u)
    {
        float3 param_29 = draw.emission.xyz;
        emitted = srgb_to_linear(param_29);
        if ((flags & 8u) != 0u)
        {
            uint param_30 = draw.textures.w;
            float2 param_31 = pixel.uv;
            emitted += texel(param_30, param_31, textures, texturesSmplr).xyz;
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
            emitted += texel(param_32, param_33, textures, texturesSmplr).xyz;
        }
        float3 param_34 = emitted;
        met.emitted = srgb_to_linear(param_34) * draw.emission.w;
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
    float dielectric = (0.1599999964237213134765625 * specular) * specular;
    if (bool(met.eye_dielectric))
    {
        float r0 = (met.eye_ior - 1.0) / (met.eye_ior + 1.0);
        dielectric = r0 * r0;
    }
    else
    {
        if (bool(met.skin_look))
        {
            dielectric = 0.0280000008642673492431640625;
        }
        else
        {
            if (bool(met.enamel_look))
            {
                dielectric = 0.04500000178813934326171875;
            }
        }
    }
    met.f0 = float3(dielectric) + ((met.base - float3(dielectric)) * met.metallic);
    bool _2821;
    if (separate_sss)
    {
        _2821 = bool(met.skin_look) || bool(met.enamel_look);
    }
    else
    {
        _2821 = separate_sss;
    }
    bool _2827;
    if (_2821)
    {
        _2827 = met.scatter_distance_m > 0.0;
    }
    else
    {
        _2827 = _2821;
    }
    bool _2833;
    if (_2827)
    {
        _2833 = met.metallic < 1.0;
    }
    else
    {
        _2833 = _2827;
    }
    bool sss_active = _2833;
    uint param_35 = draw.options.z;
    float3 param_36 = met.point;
    float3 param_37 = met.face;
    float3 param_38 = normal;
    float3 param_39 = met.v;
    float3 param_40 = met.f0;
    float param_41 = met.roughness;
    float param_42 = met.metallic;
    float3 param_43 = met.base;
    bool param_44 = bool(met.skin_look);
    float param_45 = met.skin_roughness_2;
    float param_46 = met.skin_lobe_mix;
    float param_47 = met.cavity_factor;
    bool param_48 = sss_active || bool(met.eye_dielectric);
    uint param_49 = counter;
    float3 _2879 = direct_light(param_35, param_36, param_37, param_38, param_39, param_40, param_41, param_42, param_43, param_44, param_45, param_46, param_47, param_48, param_49, _908, query, scene, _1175, _1570);
    counter = param_49;
    met.direct = _2879;
    return met;
}

static inline __attribute__((always_inline))
float3 environment(thread const float3& direction, constant Frame& _1175, texturecube<float> environment_map, sampler environment_mapSmplr)
{
    if (_1175.ambient.w == 0.0)
    {
        return _1175.ambient.xyz;
    }
    float3 turned = float3(dot(_1175.sky_rows[0].xyz, direction), dot(_1175.sky_rows[1].xyz, direction), dot(_1175.sky_rows[2].xyz, direction));
    float3 param = environment_map.sample(environment_mapSmplr, turned, level(0.0)).xyz;
    float3 sky = srgb_to_linear(param) * _1175.sky_rows[0].w;
    return mix(_1175.ambient.xyz, sky, float3(_1175.sky_rows[1].w));
}

static inline __attribute__((always_inline))
float4 reflection(thread const float3& origin, thread const float3& direction, thread const uint& seed, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1175, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1570, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1)
{
    uint counter = 1u;
    float3 param = origin;
    float3 param_1 = direction;
    float param_2 = 3.4028234663852885981170418348452e+38;
    uint param_3 = seed;
    bool param_4 = false;
    uint param_5 = counter;
    Met _2897 = meet(param, param_1, param_2, param_3, param_4, param_5, textures, texturesSmplr, _908, query, scene, _1175, _1570, query_1);
    counter = param_5;
    Met met = _2897;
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
    float3 light = ((met.emitted + met.direct) + ((environment(param_6, _1175, environment_map, environment_mapSmplr) * met.base) * (1.0 - met.metallic))) + (environment(param_7, _1175, environment_map, environment_mapSmplr) * met.f0);
    return float4(light, 1.0);
}

static inline __attribute__((always_inline))
float4 reflections(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1175, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1570, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    float roughness = normal_texture.read(uint2(int2(pixel)), 0).w * 2.007874011993408203125;
    bool _3133 = !(roughness < 0.699999988079071044921875);
    float3 origin;
    float3 normal;
    float3 near;
    bool _3150;
    if (!_3133)
    {
        uint2 param = pixel;
        float3 param_1;
        float3 param_2;
        float3 param_3;
        bool _3145 = surface_at(param, param_1, param_2, param_3, _1175, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
        origin = param_1;
        normal = param_2;
        near = param_3;
        _3150 = !_3145;
    }
    else
    {
        _3150 = _3133;
    }
    if (_3150)
    {
        return float4)msl",
    R"msl((0.0);
    }
    float3 view = fast::normalize(near - origin);
    uint at = (pixel.y * _1175.size.x) + pixel.x;
    uint param_4 = 176u;
    uint _3172 = mix_bits(param_4);
    uint param_5 = at ^ _3172;
    uint _3175 = mix_bits(param_5);
    uint seed = _3175;
    float rough = fast::max(roughness, 0.02999999932944774627685546875);
    float3 sum = float3(0.0);
    uint met = 0u;
    for (uint s = 0u; s < _1175.size.z; s++)
    {
        uint param_6 = seed;
        float u = fract(unit_of(param_6) + (float(s) * 0.75487768650054931640625));
        uint param_7 = seed;
        uint _3205 = mix_bits(param_7);
        uint param_8 = _3205;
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
        uint _3251 = mix_bits(param_14);
        uint param_15 = at ^ _3251;
        uint _3254 = mix_bits(param_15);
        float3 param_16 = origin;
        float3 param_17 = way;
        uint param_18 = _3254;
        float4 _3260 = reflection(param_16, param_17, param_18, textures, texturesSmplr, _908, query, scene, _1175, environment_map, environment_mapSmplr, _1570, query_1);
        float4 light = _3260;
        if (light.w > 0.0)
        {
            sum += light.xyz;
            met++;
        }
    }
    float share = 1.0 / float(_1175.size.z);
    return float4(sum * share, float(met) * share);
}

static inline __attribute__((always_inline))
float3 traced_light(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1175, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1570, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3300 = surface_at(param, param_1, param_2, param_3, _1175, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3300)
    {
        return float3(0.0);
    }
    uint at = (pixel.y * _1175.size.x) + pixel.x;
    uint param_4 = 192u;
    uint _3321 = mix_bits(param_4);
    uint param_5 = at ^ _3321;
    uint _3324 = mix_bits(param_5);
    uint seed = _3324;
    float3 param_6 = normal;
    float3 param_7;
    float3 param_8;
    basis(param_6, param_7, param_8);
    float3 t = param_7;
    float3 b = param_8;
    float3 sum = float3(0.0);
    float3 _3412;
    for (uint s = 0u; s < _1175.gi.x; s++)
    {
        uint param_9 = seed;
        float u = fract(unit_of(param_9) + (float(s) * 0.75487768650054931640625));
        uint param_10 = seed;
        uint _3357 = mix_bits(param_10);
        uint param_11 = _3357;
        float v = fract(unit_of(param_11) + (float(s) * 0.56984031200408935546875));
        float reach = sqrt(u);
        float turn = 6.283185482025146484375 * v;
        float3 way = fast::normalize(((t * (reach * cos(turn))) + (b * (reach * sin(turn)))) + (normal * sqrt(fast::max(0.0, 1.0 - u))));
        uint param_12 = 12582912u ^ s;
        uint _3399 = mix_bits(param_12);
        uint param_13 = at ^ _3399;
        uint _3402 = mix_bits(param_13);
        float3 param_14 = origin;
        float3 param_15 = way;
        uint param_16 = _3402;
        float4 _3408 = reflection(param_14, param_15, param_16, textures, texturesSmplr, _908, query, scene, _1175, environment_map, environment_mapSmplr, _1570, query_1);
        float4 light = _3408;
        if (light.w > 0.0)
        {
            _3412 = light.xyz;
        }
        else
        {
            float3 param_17 = way;
            _3412 = environment(param_17, _1175, environment_map, environment_mapSmplr);
        }
        sum += _3412;
    }
    return sum / float3(float(_1175.gi.x));
}

static inline __attribute__((always_inline))
float3 smoothed_light(thread const uint2& pixel, constant Frame& _1175, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr, texture2d<float, access::read_write> gi_traced)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _3442 = surface_at(param, param_1, param_2, param_3, _1175, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_3442)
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
            bool _3488 = other.x < 0;
            bool _3495;
            if (!_3488)
            {
                _3495 = other.y < 0;
            }
            else
            {
                _3495 = _3488;
            }
            bool _3505;
            if (!_3495)
            {
                _3505 = other.x >= int(_1175.size.x);
            }
            else
            {
                _3505 = _3495;
            }
            bool _3515;
            if (!_3505)
            {
                _3515 = other.y >= int(_1175.size.y);
            }
            else
            {
                _3515 = _3505;
            }
            if (_3515)
            {
                continue;
            }
            uint2 param_4 = uint2(other);
            bool _3528 = surface_at(param_4, param_5, param_6, param_7, _1175, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
            float3 other_origin = param_5;
            float3 other_normal = param_6;
            float3 other_near = param_7;
            if (!_3528)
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
    uint _3597 = mix_bits(param);
    uint param_1 = seed ^ _3597;
    uint _3600 = mix_bits(param_1);
    uint bits = _3600;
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
BssrdfExit sample_skin_bssrdf(thread const uint& tar)msl",
    R"msl(get_draw, thread const float& scatter_distance_m, thread const float3& p_in, thread const float3& n_frame, thread const uint& seed, thread uint& counter, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _908, const raytracing::acceleration_structure<raytracing::instancing> scene, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& probe)
{
    BssrdfExit exit_out;
    exit_out.hit = short(false);
    exit_out.point = float3(0.0);
    exit_out.normal = float3(0.0);
    exit_out.face = float3(0.0);
    exit_out.base = float3(0.0);
    exit_out.weight = float3(0.0);
    float3 d_rgb = float3(1.0, 0.388999998569488525390625, 0.1940000057220458984375) * scatter_distance_m;
    uint param = seed;
    uint param_1 = counter;
    float _3682 = next_random(param, param_1);
    counter = param_1;
    float u_ch = _3682;
    float _3688;
    if (u_ch < 0.3333333432674407958984375)
    {
        _3688 = d_rgb.x;
    }
    else
    {
        float _3697;
        if (u_ch < 0.666666686534881591796875)
        {
            _3697 = d_rgb.y;
        }
        else
        {
            _3697 = d_rgb.z;
        }
        _3688 = _3697;
    }
    float d_ch = _3688;
    uint param_2 = seed;
    uint param_3 = counter;
    float _3712 = next_random(param_2, param_3);
    counter = param_3;
    float u_mix = _3712;
    uint param_4 = seed;
    uint param_5 = counter;
    float _3719 = next_random(param_4, param_5);
    counter = param_5;
    float u_r = fast::max(_3719, 1.0000000116860974230803549289703e-07);
    uint param_6 = seed;
    uint param_7 = counter;
    float _3728 = next_random(param_6, param_7);
    counter = param_7;
    float u_phi = _3728;
    uint param_8 = seed;
    uint param_9 = counter;
    float _3735 = next_random(param_8, param_9);
    counter = param_9;
    float u_axis = _3735;
    uint param_10 = counter;
    uint _3741 = mix_bits(param_10);
    uint param_11 = seed ^ _3741;
    uint _3744 = mix_bits(param_11);
    uint probe_seed = _3744;
    counter++;
    if (!(d_ch > 0.0))
    {
        return exit_out;
    }
    float r_max = 19.8602237701416015625 * d_ch;
    float _3761;
    if (u_mix < 0.25)
    {
        _3761 = (-d_ch) * log(u_r);
    }
    else
    {
        _3761 = ((-3.0) * d_ch) * log(u_r);
    }
    float r = _3761;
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
    uint hit_count = 0u;
    uint chosen_prim = 0u;
    float2 chosen_bary = float2(0.0);
    float4x3 chosen_xform = float4x3(float3(1.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), float3(0.0, 0.0, 1.0), float3(0.0));
    probe.reset(ray(probe_origin, probe_dir, 0.0, probe_len), scene, 1u, spvMakeIntersectionParams(2u));
    for (;;)
    {
        bool _3880 = probe.next();
        if (_3880)
        {
            int _3882 = probe.get_candidate_user_instance_id();
            uint cand_idx = uint(_3882);
            if (cand_idx != target_draw)
            {
                continue;
            }
            float _3891 = probe.get_candidate_triangle_distance();
            float cand_t = _3891;
            if (!((cand_t > 0.0) && (cand_t < probe_len)))
            {
                continue;
            }
            hit_count++;
            uint param_15 = hit_count;
            uint _3908 = mix_bits(param_15);
            uint param_16 = probe_seed ^ _3908;
            uint _3911 = mix_bits(param_16);
            uint param_17 = _3911;
            float u_res = unit_of(param_17);
            bool _3915 = hit_count == 1u;
            bool _3924;
            if (!_3915)
            {
                _3924 = (u_res * float(hit_count)) < 1.0;
            }
            else
            {
                _3924 = _3915;
            }
            if (_3924)
            {
                int _3927 = probe.get_candidate_primitive_id();
                chosen_prim = uint(_3927);
                float2 _3929 = probe.get_candidate_triangle_barycentric_coord();
                chosen_bary = _3929;
                float4x3 _3930 = probe.get_candidate_object_to_world_transform();
                chosen_xform = _3930;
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
    Draw _3941;
    _3941.albedo = _908.draws[target_draw].albedo;
    _3941.emission = _908.draws[target_draw].emission;
    _3941.surface = _908.draws[target_draw].surface;
    _3941.metallic_channel = _908.draws[target_draw].metallic_channel;
    _3941.roughness_channel = _908.draws[target_draw].roughness_channel;
    _3941.options = _908.draws[target_draw].options;
    _3941.normal_rows[0] = _908.draws[target_draw].normal_rows[0];
    _3941.normal_rows[1] = _908.draws[target_draw].normal_rows[1];
    _3941.normal_rows[2] = _908.draws[target_draw].normal_rows[2];
    _3941.uv1 = _908.draws[target_draw].uv1;
    _3941.buffers = _908.draws[target_draw].buffers;
    _3941.textures = _908.draws[target_draw].textures;
    _3941.more = _908.draws[target_draw].more;
    _3941.look = _908.draws[target_draw].look;
    _3941.look_detail = _908.draws[target_draw].look_detail;
    _3941.skin_textures = _908.draws[target_draw].skin_textures;
    Draw draw = _3941;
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
        base_out = srgb_to_linear(param_22) * texel(param_23, param_24, textures, texturesSmplr).xyz;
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
        float3 param_28 = albedo_at(param_26, param_27, textures, texturesSmplr).xyz;
        base_out = srgb_to_linear(param_28);
    }
    Draw param_29 = draw;
    Pixel param_30 = pixel;
    bool param_31 = true;
    bool param_32 = true;
    float param_33 = 0.0;
    float3 n_out = shade_normal(param_29, param_30, param_31, param_32, param_33, textures, texturesSmplr);
    float3 face_out = fast::normalize(-pixel.face);
    if (dot(face_out, n_out) < 0.0)
    {
        face_out = -face_out;
    }
    float3 delta = pixel.world - p_in;
    float d2 = dot(delta, delta);
    float d_3d = sqrt(d2);
    spvUnsafeArray<float3, 3> _4034 = spvUnsafeArray<float3, 3>({ n_frame, t, b });
    spvUnsafeArray<float3, 3> axes = _4034;
    float pdf_mis = 0.0;
    for (int a = 0; a < 3; a++)
    {
        float proj_n = abs(dot(face_out, axes[a]));
        if (!(proj_n > 0.0))
        {
            continue;
        }
        float z_a = dot(delta, axes[a]);
        float )msl",
    R"msl(r_a = sqrt(fast::max(0.0, d2 - (z_a * z_a)));
        float ch_pdf = 0.0;
        if (d_3d < (19.8602237701416015625 * d_rgb.x))
        {
            float param_34 = r_a;
            float param_35 = d_rgb.x;
            ch_pdf += (0.3333333432674407958984375 * burley_profile_f(param_34, param_35));
        }
        if (d_3d < (19.8602237701416015625 * d_rgb.y))
        {
            float param_36 = r_a;
            float param_37 = d_rgb.y;
            ch_pdf += (0.3333333432674407958984375 * burley_profile_f(param_36, param_37));
        }
        if (d_3d < (19.8602237701416015625 * d_rgb.z))
        {
            float param_38 = r_a;
            float param_39 = d_rgb.z;
            ch_pdf += (0.3333333432674407958984375 * burley_profile_f(param_38, param_39));
        }
        pdf_mis += ((_4038[a] * proj_n) * ch_pdf);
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
    float param_40 = d_3d;
    float param_41 = d_rgb.x;
    float param_42 = d_3d;
    float param_43 = d_rgb.y;
    float param_44 = d_3d;
    float param_45 = d_rgb.z;
    exit_out.weight = float3(burley_profile_f(param_40, param_41), burley_profile_f(param_42, param_43), burley_profile_f(param_44, param_45)) * hit_scale;
    return exit_out;
}

static inline __attribute__((always_inline))
float3 direct_diffuse_light(thread const uint& layers, thread const float3& point, thread const float3& face, thread const float3& n, thread uint& counter, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1175, device Lights& _1570)
{
    float3 sum = float3(0.0);
    float3 toward;
    float _distance;
    for (uint k = 0u; k < _1175.size.w; k++)
    {
        Light _1790;
        _1790.position = _1570.lights[k].position;
        _1790.direction = _1570.lights[k].direction;
        _1790.color = _1570.lights[k].color;
        _1790.params = _1570.lights[k].params;
        _1790.masks = _1570.lights[k].masks;
        _1790.shadow = _1570.lights[k].shadow;
        Light light = _1790;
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
        bool _1910 = light.masks.z != 0u;
        bool _1916;
        if (_1910)
        {
            _1916 = light.shadow.x > 0.0;
        }
        else
        {
            _1916 = _1910;
        }
        if (_1916)
        {
            counter++;
            float3 param_4 = point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1936 = blocked(param_7, param_8, param_9, param_10, _908, query, scene);
            if (_1936)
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
    bool _3653 = !any(isnan(v));
    bool _3660;
    if (_3653)
    {
        _3660 = !any(isinf(v));
    }
    else
    {
        _3660 = _3653;
    }
    return _3660;
}

static inline __attribute__((always_inline))
float4 trace_path(thread const float& x, thread const float& y, thread const uint& seed, thread uint& counter, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1175, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1570, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& probe)
{
    float2 ndc = float2(((x / float(_1175.size.x)) * 2.0) - 1.0, 1.0 - ((y / float(_1175.size.y)) * 2.0));
    float4 near_clip = _1175.to_world * float4(ndc, 1.0, 1.0);
    float4 far_clip = _1175.to_world * float4(ndc, 0.0, 1.0);
    float3 origin = near_clip.xyz / float3(near_clip.w);
    float3 direction = (far_clip.xyz / float3(far_clip.w)) - origin;
    float limit = length(direction);
    bool _4236 = !(limit > 0.0);
    bool _4242;
    if (!_4236)
    {
        _4242 = isinf(limit);
    }
    else
    {
      )msl",
    R"msl(  _4242 = _4236;
    }
    bool _4248;
    if (!_4242)
    {
        _4248 = isnan(limit);
    }
    else
    {
        _4248 = _4242;
    }
    if (_4248)
    {
        float4 half_clip = _1175.to_world * float4(ndc, 0.5, 1.0);
        direction = (half_clip.xyz / float3(half_clip.w)) - origin;
        limit = 3.4028234663852885981170418348452e+38;
    }
    direction = fast::normalize(direction);
    float3 light = float3(0.0);
    float3 throughput = float3(1.0);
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
        uint _4282 = mix_bits(param);
        uint param_1 = seed ^ _4282;
        uint _4285 = mix_bits(param_1);
        uint trace_seed = _4285;
        counter++;
        float3 param_2 = origin;
        float3 param_3 = direction;
        float param_4 = limit;
        uint param_5 = trace_seed;
        bool param_6 = true;
        uint param_7 = counter;
        Met _4300 = meet(param_2, param_3, param_4, param_5, param_6, param_7, textures, texturesSmplr, _908, query, scene, _1175, _1570, query_1);
        counter = param_7;
        Met met = _4300;
        if (!bool(met.hit))
        {
            if ((bounce == 0u) && (glass == 0u))
            {
                return float4(light, 1.0);
            }
            float3 param_8 = direction;
            light += (throughput * environment(param_8, _1175, environment_map, environment_mapSmplr));
            break;
        }
        if (bool(met.unshaded))
        {
            light += (throughput * met.base);
            break;
        }
        light += (throughput * (met.emitted + met.direct));
        if (bool(met.eye_dielectric))
        {
            if (glass >= 4u)
            {
                break;
            }
            float cos_i = fast::clamp(dot(met.normal, met.v), 0.0, 1.0);
            float param_9 = cos_i;
            float fresnel = met.f0.x + ((1.0 - met.f0.x) * schlick_fresnel(param_9));
            float eta = 1.0 / fast::max(met.eye_ior, 1.00010001659393310546875);
            float sin2_t = (eta * eta) * fast::max(0.0, 1.0 - (cos_i * cos_i));
            uint param_10 = seed;
            uint param_11 = counter;
            float _4394 = next_random(param_10, param_11);
            counter = param_11;
            if ((_4394 < fresnel) || (sin2_t >= 1.0))
            {
                next_dir = fast::normalize((met.normal * (2.0 * dot(met.normal, met.v))) - met.v);
            }
            else
            {
                float cos_t = sqrt(fast::max(0.0, 1.0 - sin2_t));
                next_dir = fast::normalize((direction * eta) + (met.normal * ((eta * cos_i) - cos_t)));
            }
            float3 param_12 = met.point;
            float3 param_13 = met.face;
            float3 param_14 = next_dir;
            origin = offset(param_12, param_13, param_14);
            direction = next_dir;
            limit = 3.4028234663852885981170418348452e+38;
            glass++;
            continue;
        }
        bool _4454 = bool(met.skin_look) || bool(met.enamel_look);
        bool _4460;
        if (_4454)
        {
            _4460 = met.scatter_distance_m > 0.0;
        }
        else
        {
            _4460 = _4454;
        }
        bool _4466;
        if (_4460)
        {
            _4466 = met.metallic < 1.0;
        }
        else
        {
            _4466 = _4460;
        }
        bool is_skin_sss = _4466;
        bssrdf_exit.hit = short(false);
        if (is_skin_sss)
        {
            uint param_15 = met.draw_index;
            float param_16 = met.scatter_distance_m;
            float3 param_17 = met.point;
            float3 param_18 = met.face;
            uint param_19 = seed;
            uint param_20 = counter;
            BssrdfExit _4488 = sample_skin_bssrdf(param_15, param_16, param_17, param_18, param_19, param_20, textures, texturesSmplr, _908, scene, probe);
            counter = param_20;
            bssrdf_exit = _4488;
            if (bool(bssrdf_exit.hit))
            {
                uint param_21 = ((device uint*)&_908.draws[met.draw_index].options)[2u];
                float3 param_22 = bssrdf_exit.point;
                float3 param_23 = bssrdf_exit.face;
                float3 param_24 = bssrdf_exit.normal;
                uint param_25 = counter;
                float3 _4512 = direct_diffuse_light(param_21, param_22, param_23, param_24, param_25, _908, query, scene, _1175, _1570);
                counter = param_25;
                float3 diff_light = _4512;
                light += ((((throughput * bssrdf_exit.weight) * bssrdf_exit.base) * (1.0 - met.metallic)) * diff_light);
            }
        }
        if (bounce >= _1175.paths.z)
        {
            break;
        }
        float3 n = met.normal;
        float roughness = fast::max(met.roughness, 0.02999999932944774627685546875);
        float alpha = roughness * roughness;
        float n_dot_v = fast::max(dot(n, met.v), 9.9999997473787516355514526367188e-05);
        float diffuse_weight = (1.0 - met.metallic) * dot(met.base, float3(0.2125999927520751953125, 0.715200006961822509765625, 0.072200000286102294921875));
        float param_26 = n_dot_v;
        float fresnel_1 = schlick_fresnel(param_26);
        float specular_weight = (((met.f0.x + ((1.0 - met.f0.x) * fresnel_1)) + (met.f0.y + ((1.0 - met.f0.y) * fresnel_1))) + (met.f0.z + ((1.0 - met.f0.z) * fresnel_1))) / 3.0;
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
        if (diffuse_weight > 0.0)
        {
            specular_share = fast::clamp(specular_share, 0.100000001490116119384765625, 0.89999997615814208984375);
        }
        uint param_27 = seed;
        uint param_28 = counter;
        float _4632 = next_random(param_27, param_28);
        counter = param_28;
        float pick = _4632;
        uint param_29 = seed;
        uint param_30 = counter;
        float _4639 = next_random(param_29, param_30);
        counter = param_30;
        float u1 = _4639;
        uint param_31 = seed;
        uint param_32 = counter;
        float _4646 = next_random(param_31, param_32);
        counter = param_32;
        float u2 = _4646;
        if (bool(met.skin_look))
        {
            float r2 = fast::max(met.skin_roughness_2, 0.02999999932944774627685546875);
            float a2 = r2 * r2;
            float lobe_mix = fast::clamp(met.skin_lobe_mix, 0.0, 1.0);
            if (is_skin_sss)
            {
                if (pick < specular_share)
                {
                    uint param_33 = seed;
                    uint param_34 = counter;
                    float _4677 = next_random(param_33, param_34);
                    counter = param_34;
                    float alpha_pick = (_4677 < lobe_mix) ? a2 : alpha;
                    float3 param_35 = n;
                    float3 param_36 = met.v;
                    float param_37 = alpha_pick;
                    float param_38 = u1;
                    float param_39 = u2;
                    float3 h = sample_visible_normal(param_35, param_36, param_37, param_38, param_39);
                    bounced = (h * (2.0 * dot(met.v, h))) - met.v;
                    float n_dot_l = dot(n, bounced);
                    bool _4713 = n_dot_l <= 0.0;
                    bool _4722;
                    if (!_4713)
                    {
                        _4722 = dot(met.face, bounced) <= 0.0;
                    }
                    else
                    {
                        _4722 = _4713;
        )msl",
    R"msl(            }
                    if (_4722)
                    {
                        break;
                    }
                    float3 h_eval = fast::normalize(met.v + bounced);
                    float n_dot_h = fast::clamp(dot(n, h_eval), 0.0, 1.0);
                    float param_40 = n_dot_h;
                    float param_41 = alpha;
                    float param_42 = n_dot_v;
                    float param_43 = alpha;
                    float pdf1 = (ggx(param_40, param_41) * smith(param_42, param_43)) / (4.0 * n_dot_v);
                    float param_44 = n_dot_h;
                    float param_45 = a2;
                    float param_46 = n_dot_v;
                    float param_47 = a2;
                    float pdf2 = (ggx(param_44, param_45) * smith(param_46, param_47)) / (4.0 * n_dot_v);
                    float pdf = specular_share * mix(pdf1, pdf2, lobe_mix);
                    if (!(pdf > 0.0))
                    {
                        break;
                    }
                    float3 param_48 = n;
                    float3 param_49 = bounced;
                    float3 param_50 = met.v;
                    float3 param_51 = float3(1.0);
                    float param_52 = 1.0;
                    float3 param_53 = met.f0;
                    float param_54 = roughness;
                    float param_55 = met.metallic;
                    float param_56 = 1.0;
                    float3 param_57 = met.base;
                    bool param_58 = true;
                    float param_59 = r2;
                    float param_60 = lobe_mix;
                    float param_61 = met.cavity_factor;
                    bool param_62 = true;
                    float3 spec = light_compute_ex(param_48, param_49, param_50, param_51, param_52, param_53, param_54, param_55, param_56, param_57, param_58, param_59, param_60, param_61, param_62);
                    throughput *= (spec / float3(pdf));
                    float3 param_63 = met.point;
                    float3 param_64 = met.face;
                    float3 param_65 = bounced;
                    origin = offset(param_63, param_64, param_65);
                }
                else
                {
                    if (!bool(bssrdf_exit.hit))
                    {
                        break;
                    }
                    float3 param_66 = bssrdf_exit.normal;
                    basis(param_66, param_67, param_68);
                    float3 bt = param_67;
                    float3 bb = param_68;
                    float br = sqrt(u1);
                    float bturn = 6.283185482025146484375 * u2;
                    bounced = fast::normalize(((bt * (br * cos(bturn))) + (bb * (br * sin(bturn)))) + (bssrdf_exit.normal * sqrt(fast::max(0.0, 1.0 - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0 - met.metallic)) / float3(1.0 - specular_share));
                    float3 param_69 = bssrdf_exit.point;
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
                    float _4915 = next_random(param_72, param_73);
                    counter = param_73;
                    float alpha_pick_1 = (_4915 < lobe_mix) ? a2 : alpha;
                    float3 param_74 = n;
                    float3 param_75 = met.v;
                    float param_76 = alpha_pick_1;
                    float param_77 = u1;
                    float param_78 = u2;
                    float3 h_1 = sample_visible_normal(param_74, param_75, param_76, param_77, param_78);
                    bounced = (h_1 * (2.0 * dot(met.v, h_1))) - met.v;
                }
                else
                {
                    float3 param_79 = n;
                    basis(param_79, param_80, param_81);
                    float3 t = param_80;
                    float3 b = param_81;
                    float r = sqrt(u1);
                    float turn = 6.283185482025146484375 * u2;
                    bounced = fast::normalize(((t * (r * cos(turn))) + (b * (r * sin(turn)))) + (n * sqrt(fast::max(0.0, 1.0 - u1))));
                }
                float n_dot_l_1 = dot(n, bounced);
                bool _4987 = n_dot_l_1 <= 0.0;
                bool _4996;
                if (!_4987)
                {
                    _4996 = dot(met.face, bounced) <= 0.0;
                }
                else
                {
                    _4996 = _4987;
                }
                if (_4996)
                {
                    break;
                }
                float3 h_eval_1 = fast::normalize(met.v + bounced);
                float n_dot_h_1 = fast::clamp(dot(n, h_eval_1), 0.0, 1.0);
                float param_82 = n_dot_h_1;
                float param_83 = alpha;
                float param_84 = n_dot_v;
                float param_85 = alpha;
                float pdf1_1 = (ggx(param_82, param_83) * smith(param_84, param_85)) / (4.0 * n_dot_v);
                float param_86 = n_dot_h_1;
                float param_87 = a2;
                float param_88 = n_dot_v;
                float param_89 = a2;
                float pdf2_1 = (ggx(param_86, param_87) * smith(param_88, param_89)) / (4.0 * n_dot_v);
                float specular_pdf = mix(pdf1_1, pdf2_1, lobe_mix);
                float pdf_1 = (specular_share * specular_pdf) + (((1.0 - specular_share) * n_dot_l_1) / 3.1415927410125732421875);
                if (!(pdf_1 > 0.0))
                {
                    break;
                }
                float3 param_90 = n;
                float3 param_91 = bounced;
                float3 param_92 = met.v;
                float3 param_93 = float3(1.0);
                float param_94 = 1.0;
                float3 param_95 = met.f0;
                float param_96 = roughness;
                float param_97 = met.metallic;
                float param_98 = 1.0;
                float3 param_99 = met.base;
                bool param_100 = true;
                float param_101 = r2;
                float param_102 = lobe_mix;
                float param_103 = met.cavity_factor;
                bool param_104 = false;
                float3 reflected = light_compute_ex(param_90, param_91, param_92, param_93, param_94, param_95, param_96, param_97, param_98, param_99, param_100, param_101, param_102, param_103, param_104);
                throughput *= (reflected / float3(pdf_1));
                float3 param_105 = met.point;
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
                    bounced = (h_2 * (2.0 * dot(met.v, h_2))) - met.v;
                    float n_dot_l_2 = dot(n, bounced);
                    bool _5146 = n_dot_l_2 <= 0.0;
                    bool _5155;
                    if (!_5146)
                    {
                        _5155 = dot(met.face, bounced) <= 0.0;
                    }
                    else
                    {
                  )msl",
    R"msl(      _5155 = _5146;
                    }
                    if (_5155)
                    {
                        break;
                    }
                    float3 h_eval_2 = fast::normalize(met.v + bounced);
                    float param_113 = fast::clamp(dot(n, h_eval_2), 0.0, 1.0);
                    float param_114 = alpha;
                    float param_115 = n_dot_v;
                    float param_116 = alpha;
                    float pdf_2 = ((specular_share * ggx(param_113, param_114)) * smith(param_115, param_116)) / (4.0 * n_dot_v);
                    if (!(pdf_2 > 0.0))
                    {
                        break;
                    }
                    float3 param_117 = n;
                    float3 param_118 = bounced;
                    float3 param_119 = met.v;
                    float3 param_120 = float3(1.0);
                    float param_121 = 1.0;
                    float3 param_122 = met.f0;
                    float param_123 = roughness;
                    float param_124 = met.metallic;
                    float param_125 = 1.0;
                    float3 param_126 = met.base;
                    bool param_127 = false;
                    float param_128 = 0.25;
                    float param_129 = 0.85000002384185791015625;
                    float param_130 = 1.0;
                    bool param_131 = true;
                    float3 spec_1 = light_compute_ex(param_117, param_118, param_119, param_120, param_121, param_122, param_123, param_124, param_125, param_126, param_127, param_128, param_129, param_130, param_131);
                    throughput *= (spec_1 / float3(pdf_2));
                    float3 param_132 = met.point;
                    float3 param_133 = met.face;
                    float3 param_134 = bounced;
                    origin = offset(param_132, param_133, param_134);
                }
                else
                {
                    if (!bool(bssrdf_exit.hit))
                    {
                        break;
                    }
                    float3 param_135 = bssrdf_exit.normal;
                    basis(param_135, param_136, param_137);
                    float3 bt_1 = param_136;
                    float3 bb_1 = param_137;
                    float br_1 = sqrt(u1);
                    float bturn_1 = 6.283185482025146484375 * u2;
                    bounced = fast::normalize(((bt_1 * (br_1 * cos(bturn_1))) + (bb_1 * (br_1 * sin(bturn_1)))) + (bssrdf_exit.normal * sqrt(fast::max(0.0, 1.0 - u1))));
                    if (dot(bssrdf_exit.face, bounced) <= 0.0)
                    {
                        break;
                    }
                    throughput *= (((bssrdf_exit.weight * bssrdf_exit.base) * (1.0 - met.metallic)) / float3(1.0 - specular_share));
                    float3 param_138 = bssrdf_exit.point;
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
                    bounced = (h_3 * (2.0 * dot(met.v, h_3))) - met.v;
                }
                else
                {
                    float3 param_146 = n;
                    basis(param_146, param_147, param_148);
                    float3 t_1 = param_147;
                    float3 b_1 = param_148;
                    float r_1 = sqrt(u1);
                    float turn_1 = 6.283185482025146484375 * u2;
                    bounced = fast::normalize(((t_1 * (r_1 * cos(turn_1))) + (b_1 * (r_1 * sin(turn_1)))) + (n * sqrt(fast::max(0.0, 1.0 - u1))));
                }
                float n_dot_l_3 = dot(n, bounced);
                bool _5382 = n_dot_l_3 <= 0.0;
                bool _5391;
                if (!_5382)
                {
                    _5391 = dot(met.face, bounced) <= 0.0;
                }
                else
                {
                    _5391 = _5382;
                }
                if (_5391)
                {
                    break;
                }
                float3 h_4 = fast::normalize(met.v + bounced);
                float param_149 = fast::clamp(dot(n, h_4), 0.0, 1.0);
                float param_150 = alpha;
                float param_151 = n_dot_v;
                float param_152 = alpha;
                float specular_pdf_1 = (ggx(param_149, param_150) * smith(param_151, param_152)) / (4.0 * n_dot_v);
                float pdf_3 = (specular_share * specular_pdf_1) + (((1.0 - specular_share) * n_dot_l_3) / 3.1415927410125732421875);
                if (!(pdf_3 > 0.0))
                {
                    break;
                }
                float3 param_153 = n;
                float3 param_154 = bounced;
                float3 param_155 = met.v;
                float3 param_156 = float3(1.0);
                float param_157 = 1.0;
                float3 param_158 = met.f0;
                float param_159 = roughness;
                float param_160 = met.metallic;
                float param_161 = 1.0;
                float3 param_162 = met.base;
                float3 reflected_1 = light_compute(param_153, param_154, param_155, param_156, param_157, param_158, param_159, param_160, param_161, param_162);
                throughput *= (reflected_1 / float3(pdf_3));
                float3 param_163 = met.point;
                float3 param_164 = met.face;
                float3 param_165 = bounced;
                origin = offset(param_163, param_164, param_165);
            }
        }
        if ((bounce + 1u) >= 3u)
        {
            float keep = fast::min(fast::max(throughput.x, fast::max(throughput.y, throughput.z)), 0.949999988079071044921875);
            uint param_166 = seed;
            uint param_167 = counter;
            float _5492 = next_random(param_166, param_167);
            counter = param_167;
            if (!(_5492 < keep))
            {
                break;
            }
            throughput /= float3(keep);
        }
        float3 param_168 = throughput;
        if (!finite(param_168))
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
void trace_paths(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _908, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1175, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1570, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& probe, device Sums& _5534)
{
    uint at = (pixel.y * _1175.size.x) + pixel.x;
    float4 sum = _5534.sums[at];
    for (uint s = _1175.paths.x; s < (_1175.paths.x + _1175.paths.y); s++)
    {
        uint param = pixel.x;
        uint _5558 = mix_bits(param);
        uint param_1 = _5558 ^ pixel.y;
        uint _5563 = mix_bits(param_1);
        uint param_2 = _5563 ^ s;
        uint _5567 = mix_bits(param_2);
        uint seed = _5567;
        uint counter = 0u;
        uint param_3 = seed;
        uint param_4 = counter;
        float _5574 = next_random(param_)msl",
    R"msl(3, param_4);
        counter = param_4;
        float jx = _5574;
        uint param_5 = seed;
        uint param_6 = counter;
        float _5581 = next_random(param_5, param_6);
        counter = param_6;
        float jy = _5581;
        float param_7 = float(pixel.x) + jx;
        float param_8 = float(pixel.y) + jy;
        uint param_9 = seed;
        uint param_10 = counter;
        float4 _5600 = trace_path(param_7, param_8, param_9, param_10, textures, texturesSmplr, _908, query, scene, _1175, environment_map, environment_mapSmplr, _1570, query_1, probe);
        counter = param_10;
        float4 light = _5600;
        for (uint c = 0u; c < 3u; c++)
        {
            bool _5614 = !isnan(light[c]);
            bool _5622;
            if (_5614)
            {
                _5622 = !isinf(light[c]);
            }
            else
            {
                _5622 = _5614;
            }
            if (_5622)
            {
                sum[c] += light[c];
            }
        }
        sum.w += light.w;
    }
    _5534.sums[at] = sum;
}

kernel void main0(constant spvDescriptorSetBuffer0& spvDescriptorSet0 [[buffer(0)]], uint3 gl_GlobalInvocationID [[thread_position_in_grid]])
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _5655 = pixel.x >= (*spvDescriptorSet0.m_1175).size.x;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> query;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> query_1;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> probe;
    bool _5664;
    if (!_5655)
    {
        _5664 = pixel.y >= (*spvDescriptorSet0.m_1175).size.y;
    }
    else
    {
        _5664 = _5655;
    }
    if (_5664)
    {
        return;
    }
    if (_5669)
    {
        uint2 param = pixel;
        float4 _5678 = reflections(param, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_908), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_1175), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1570), query_1, spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr);
        spvDescriptorSet0.reflection_image.write(_5678, uint2(int2(pixel)));
    }
    else
    {
        if (_5680)
        {
            uint2 param_1 = pixel;
            float3 _5688 = traced_light(param_1, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_908), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_1175), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1570), query_1, spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr);
            spvDescriptorSet0.gi_traced.write(float4(_5688, 1.0), uint2(int2(pixel)));
        }
        else
        {
            if (_5694)
            {
                uint2 param_2 = pixel;
                spvDescriptorSet0.gi_image.write(float4(smoothed_light(param_2, (*spvDescriptorSet0.m_1175), spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr, spvDescriptorSet0.gi_traced), 1.0), uint2(int2(pixel)));
            }
            else
            {
                if (_5709)
                {
                    uint2 param_3 = pixel;
                    trace_paths(param_3, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_908), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_1175), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1570), query_1, probe, (*spvDescriptorSet0.m_5534));
                }
                else
                {
                    uint at = (pixel.y * (*spvDescriptorSet0.m_1175).size.x) + pixel.x;
                    float4 sum = (*spvDescriptorSet0.m_5534).sums[at];
                    float3 seen = spvDescriptorSet0.background.read(uint2(int2(pixel)), 0).xyz;
                    float share = 1.0 / float((*spvDescriptorSet0.m_1175).paths.x + (*spvDescriptorSet0.m_1175).paths.y);
                    spvDescriptorSet0.reflection_image.write(float4((sum.xyz + (seen * sum.w)) * share, 1.0), uint2(int2(pixel)));
                }
            }
        }
    }
}

)msl"};

inline constexpr int kRayLightMslIds[][2] = {{0, -1}, {1, 2}, {3, 4}, {5, -1}, {6, -1}, {7, -1}, {8, -1}, {9, 10}, {11, 75}, {139, -1}, {140, -1}, {141, -1}, {142, 143}};

inline constexpr std::uint64_t kRayLightMslFrom = 0x2b94a7b1305cdb2cULL;

}
