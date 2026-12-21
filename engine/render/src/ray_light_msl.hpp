// clang-format off
#pragma once

#include <cstdint>

namespace slash::render::shaders {

inline constexpr char kRayLightMsl[] = R"msl(#pragma clang diagnostic ignored "-Wmissing-prototypes"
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
    float3 base;
    float3 normal;
    float metallic;
    float roughness;
    float3 emitted;
    float3 point;
    float3 face;
    float3 v;
    float3 f0;
    float3 direct;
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
constant bool _3231 = (kPass == 0u);
constant bool _3242 = (kPass == 1u);
constant bool _3256 = (kPass == 2u);
constant bool _3271 = (kPass == 3u);
constant uint3 gl_WorkGroupSize [[maybe_unused]] = uint3(8u, 8u, 1u);

struct spvDescriptorSetBuffer0
{
    raytracing::acceleration_structure<raytracing::instancing> scene [[id(0)]];
    depth2d<float> depth_texture [[id(1)]];
    sampler depth_textureSmplr [[id(2)]];
    texture2d<float> normal_texture [[id(3)]];
    sampler normal_textureSmplr [[id(4)]];
    texture2d<float, access::write> reflection_image [[id(5)]];
    constant Frame* m_1021 [[id(6)]];
    device Draws* m_844 [[id(7)]];
    device Lights* m_1254 [[id(8)]];
    texturecube<float> environment_map [[id(9)]];
    sampler environment_mapSmplr [[id(10)]];
    array<texture2d<float>, 64> textures [[id(11)]];
    array<sampler, 64> texturesSmplr [[id(75)]];
    texture2d<float, access::read_write> gi_traced [[id(139)]];
    texture2d<float, access::write> gi_image [[id(140)]];
    device Sums* m_3096 [[id(141)]];
    texture2d<float> background [[id(142)]];
    sampler backgroundSmplr [[id(143)]];
};

static inline __attribute__((always_inline))
bool surface_at(thread const uint2& pixel, thread float3& origin, thread float3& normal, thread float3& near, constant Frame& _1021, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    origin = float3(0.0);
    normal = float3(0.0);
    near = float3(0.0);
    float depth = float4(depth_texture.read(uint2(int2(pixel)), 0)).x;
    if (!(depth > 0.0))
    {
        return false;
    }
    float2 ndc = float2((((float(pixel.x) + 0.5) / float(_1021.size.x)) * 2.0) - 1.0, 1.0 - (((float(pixel.y) + 0.5) / float(_1021.size.y)) * 2.0));
    float4 clip = _1021.to_world * float4(ndc, depth, 1.0);
    float3 world = clip.xyz / float3(clip.w);
    float4 near_clip = _1021.to_world * float4(ndc, 1.0, 1.0);
    near = near_clip.xyz / float3(near_clip.w);
    float3 seen = float3(dot(_1021.view_rows[0].xyz, world) + _1021.view_rows[0].w, dot(_1021.view_rows[1].xyz, world) + _1021.view_rows[1].w, dot(_1021.view_rows[2].xyz, world) + _1021.view_rows[2].w);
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
    normal = ((_1021.view_rows[0].xyz * (facing.x / normal_size)) + (_1021.view_rows[1].xyz * (facing.y / normal_size))) + (_1021.view_rows[2].xyz * (facing.z / normal_size));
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
    basis(param, param_1, param_2);
    float3 t = param_1;
    float3 b = param_2;
    float3 vl = float3(dot(v, t), dot(v, b), dot(v, n));
    float3 vh = fast::normalize(float3(alpha * vl.x, alpha * vl.y, vl.z));
    float lensq = (vh.x * vh.x) + (vh.y * vh.y);
    float3 _343;
    if (lensq > 0.0)
    {
        _343 = float3(-vh.y, vh.x, 0.0) / float3(sqrt(lensq));
    }
    else
    {
        _343 = float3(1.0, 0.0, 0.0);
    }
    float3 t1 = _343;
    float3 t2 = cross(vh, t1);
    float r = sqrt(u1);
    floa)msl"
    R"msl(t turn = 6.283185482025146484375 * u2;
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
    uint _798 = index;
    return textures[_798].sample(texturesSmplr[_798], uv, level(0.0));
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
bool keeps(thread const raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, thread const float3& direction, thread const uint& seed, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _844)
{
    int _833 = query.get_candidate_user_instance_id();
    uint index = uint(_833);
    int _836 = query.get_candidate_primitive_id();
    uint primitive = uint(_836);
    Draw _849;
    _849.albedo = _844.draws[index].albedo;
    _849.emission = _844.draws[index].emission;
    _849.surface = _844.draws[index].surface;
    _849.metallic_channel = _844.draws[index].metallic_channel;
    _849.roughness_channel = _844.draws[index].roughness_channel;
    _849.options = _844.draws[index].options;
    _849.normal_rows[0] = _844.draws[index].normal_rows[0];
    _849.normal_rows[1] = _844.draws[index].normal_rows[1];
    _849.normal_rows[2] = _844.draws[index].normal_rows[2];
    _849.uv1 = _844.draws[index].uv1;
    _849.buffers = _844.draws[index].buffers;
    _849.textures = _844.draws[index].textures;
    _849.more = _844.draws[index].more;
    Draw draw = _849;
    uint cull = draw.more.y;
    uint flags = draw.options.x;
    bool tested = (flags & 68u) != 0u;
    if ((cull == 2u) && (!tested))
    {
        return true;
    }
    float2 _873 = query.get_candidate_triangle_barycentric_coord();
    float4x3 _874 = query.get_candidate_object_to_world_transform();
    Draw param = draw;
    uint param_1 = primitive;
    float2 param_2 = _873;
    float4x3 param_3 = _874;
    Pixel pixel = pixel_at(param, param_1, param_2, param_3);
    bool front = dot(direction, pixel.face) > 0.0;
    bool _892 = (cull == 0u) && (!front);
    bool _900;
    if (!_892)
    {
        _900 = (cull == 1u) && front;
    }
    else
    {
        _900 = _892;
    }
    if (_900)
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
    bool _929 = alpha >= 1.0;
    bool _948;
    if (!_929)
    {
        uint param_6 = primitive;
        uint _937 = mix_bits(param_6);
        uint param_7 = index ^ _937;
        uint _940 = mix_bits(param_7);
        uint param_8 = seed ^ _940;
        uint _943 = mix_bits(param_8);
        uint param_9 = _943;
        _948 = unit_of(param_9) < alpha;
    }
    else
    {
        _948 = _929;
    }
    return _948;
}

static inline __attribute__((always_inline))
float3 srgb_to_linear(thread const float3& color)
{
    return color * ((color * ((color * 0.305306017398834228515625) + float3(0.6821711063385009765625))) + float3(0.01252287812530994415283203125));
}

static inline __attribute__((always_inline))
float power(thread const float& x, thread const float& y)
{
    float _468;
    if (x > 0.0)
    {
        _468 = exp(y * log(x));
    }
    else
    {
        _468 = 0.0;
    }
    return _468;
}

static inline __attribute__((always_inline))
float3 offset(thread const float3& point, thread const float3& face, thread const float3& direction)
)msl"
    R"msl({
    float size = fast::max(1.0, fast::max(abs(point.x), fast::max(abs(point.y), abs(point.z))));
    float amount = 9.9999997473787516355514526367188e-05 * size;
    float _1004;
    if (dot(face, direction) >= 0.0)
    {
        _1004 = amount;
    }
    else
    {
        _1004 = -amount;
    }
    return point + (face * _1004);
}

static inline __attribute__((always_inline))
bool blocked(thread const float3& origin, thread const float3& direction, thread const float& _distance, thread const uint& caster_mask, device Draws& _844, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene)
{
    query.reset(ray(origin, direction, 0.0, _distance), scene, 2u, spvMakeIntersectionParams(4u));
    for (;;)
    {
        bool _964 = query.next();
        if (_964)
        {
            int _966 = query.get_candidate_user_instance_id();
            uint index = uint(_966);
            if ((((device uint*)&_844.draws[index].options)[2u] & caster_mask) != 0u)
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
    uint _977 = uint(query.get_committed_intersection_type());
    return _977 != 0u;
}

static inline __attribute__((always_inline))
float schlick_fresnel(thread const float& u)
{
    float m = 1.0 - u;
    float m2 = m * m;
    return (m2 * m2) * m;
}

static inline __attribute__((always_inline))
float3 light_compute(thread const float3& n, thread const float3& l, thread const float3& v, thread const float3& light_color, thread const float& attenuation, thread const float3& f0, thread const float& roughness, thread const float& metallic, thread const float& specular_amount, thread const float3& base)
{
    float n_dot_l = fast::min(dot(n, l), 1.0);
    float c_n_dot_l = fast::max(n_dot_l, 0.0);
    float c_n_dot_v = fast::max(dot(n, v), 9.9999997473787516355514526367188e-05);
    float3 h = fast::normalize(v + l);
    float c_n_dot_h = fast::clamp(dot(n, h), 0.0, 1.0);
    float c_l_dot_h = fast::clamp(dot(l, h), 0.0, 1.0);
    float3 diffuse = float3(0.0);
    float3 specular = float3(0.0);
    if (metallic < 1.0)
    {
        float fd90_minus_1 = (((2.0 * c_l_dot_h) * c_l_dot_h) * roughness) - 0.5;
        float param = c_n_dot_v;
        float fd_v = 1.0 + (fd90_minus_1 * schlick_fresnel(param));
        float param_1 = c_n_dot_l;
        float fd_l = 1.0 + (fd90_minus_1 * schlick_fresnel(param_1));
        diffuse = light_color * ((((0.3183098733425140380859375 * fd_v) * fd_l) * c_n_dot_l) * attenuation);
    }
    if (roughness > 0.0)
    {
        float alpha = roughness * roughness;
        float a = c_n_dot_h * alpha;
        float k = alpha / ((1.0 - (c_n_dot_h * c_n_dot_h)) + (a * a));
        float d = (k * k) * 0.3183098733425140380859375;
        float g = 0.5 / mix((2.0 * c_n_dot_l) * c_n_dot_v, c_n_dot_l + c_n_dot_v, alpha);
        float f90 = fast::clamp(50.0 * f0.y, 0.0, 1.0);
        float param_2 = c_l_dot_h;
        float3 f = f0 + ((float3(f90) - f0) * schlick_fresnel(param_2));
        specular = ((f * ((c_n_dot_l * d) * g)) * light_color) * (attenuation * specular_amount);
    }
    return ((diffuse * base) * (1.0 - metallic)) + specular;
}

static inline __attribute__((always_inline))
float3 direct_light(thread const uint& layers, thread const float3& point, thread const float3& face, thread const float3& n, thread const float3& v, thread const float3& f0, thread const float& roughness, thread const float& metallic, thread const float3& base, thread uint& counter, device Draws& _844, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1021, device Lights& _1254)
{
    float3 sum = float3(0.0);
    float3 toward;
    float _distance;
    for (uint k = 0u; k < _1021.size.w; k++)
    {
        Light _1259;
        _1259.position = _1254.lights[k].position;
        _1259.direction = _1254.lights[k].direction;
        _1259.color = _1254.lights[k].color;
        _1259.params = _1254.lights[k].params;
        _1259.masks = _1254.lights[k].masks;
        _1259.shadow = _1254.lights[k].shadow;
        Light light = _1259;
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
        bool _1379 = light.masks.z != 0u;
        bool _1385;
        if (_1379)
        {
            _1385 = light.shadow.x > 0.0;
        }
        else
        {
            _1385 = _1379;
        }
        if (_1385)
        {
            counter++;
            float3 param_4 = point;
            float3 param_5 = face;
            float3 param_6 = toward;
            float3 param_7 = offset(param_4, param_5, param_6);
            float3 param_8 = toward;
            float param_9 = _distance;
            uint param_10 = light.masks.y;
            bool _1405 = blocked(param_7, param_8, param_9, param_10, _844, query, scene);
            if (_1405)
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
        sum += light_compute(param_11, param_12, param_13, param_14, param_15, param_16, param_17, param_18, param_19, param_20);
    }
    return sum;
}

static inline __attribute__((always_inline))
Met meet(thread const float3& origin, thread const float3& direction, thread const float& limit, thread const uint& seed, thread uint& counter, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _844, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1021, device Lights& _1254, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1)
{
    Met met;
    met.hit = short(false);
    met.unshad)msl"
    R"msl(ed = short(false);
    met.base = float3(0.0);
    met.normal = float3(0.0);
    met.metallic = 0.0;
    met.roughness = 0.0;
    met.emitted = float3(0.0);
    met.point = float3(0.0);
    met.face = float3(0.0);
    met.v = float3(0.0);
    met.f0 = float3(0.0);
    met.direct = float3(0.0);
    query_1.reset(ray(origin, direction, 0.0, limit), scene, 1u, spvMakeIntersectionParams(0u));
    for (;;)
    {
        bool _1474 = query_1.next();
        if (_1474)
        {
            float3 param = direction;
            uint param_1 = seed;
            if (keeps(query_1, param, param_1, textures, texturesSmplr, _844))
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
    uint _1482 = uint(query_1.get_committed_intersection_type());
    if (_1482 == 0u)
    {
        return met;
    }
    met.hit = short(true);
    int _1490 = query_1.get_committed_user_instance_id();
    uint index = uint(_1490);
    Draw _1496;
    _1496.albedo = _844.draws[index].albedo;
    _1496.emission = _844.draws[index].emission;
    _1496.surface = _844.draws[index].surface;
    _1496.metallic_channel = _844.draws[index].metallic_channel;
    _1496.roughness_channel = _844.draws[index].roughness_channel;
    _1496.options = _844.draws[index].options;
    _1496.normal_rows[0] = _844.draws[index].normal_rows[0];
    _1496.normal_rows[1] = _844.draws[index].normal_rows[1];
    _1496.normal_rows[2] = _844.draws[index].normal_rows[2];
    _1496.uv1 = _844.draws[index].uv1;
    _1496.buffers = _844.draws[index].buffers;
    _1496.textures = _844.draws[index].textures;
    _1496.more = _844.draws[index].more;
    Draw draw = _1496;
    int _1498 = query_1.get_committed_primitive_id();
    float2 _1500 = query_1.get_committed_triangle_barycentric_coord();
    float4x3 _1501 = query_1.get_committed_object_to_world_transform();
    Draw param_2 = draw;
    uint param_3 = uint(_1498);
    float2 param_4 = _1500;
    float4x3 param_5 = _1501;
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
    float3 normal = pixel.normal;
    if (((flags & 32u) != 0u) && (!front))
    {
        normal = -normal;
    }
    if ((flags & 16u) != 0u)
    {
        uint param_17 = draw.more.x;
        float2 param_18 = pixel.uv;
        float3 mapped = texel(param_17, param_18, textures, texturesSmplr).xyz;
        float3 _1628 = mapped;
        float2 _1632 = (_1628.xy * 2.0) - float2(1.0);
        mapped.x = _1632.x;
        mapped.y = _1632.y;
        mapped.z = sqrt(fast::max(0.0, 1.0 - dot(mapped.xy, mapped.xy)));
        float3 bent = ((pixel.tangent * mapped.x) + (pixel.binormal * mapped.y)) + (normal * mapped.z);
        normal = fast::normalize(mix(normal, bent, float3(draw.surface.w)));
    }
    else
    {
        normal = fast::normalize(normal);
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
            emitted += texel(param_20, param_21, textures, texturesSmplr).xyz;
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
            emitted += texel(param_22, param_23, textures, texturesSmplr).xyz;
        }
        float3 param_24 = emitted;
        met.emitted = srgb_to_linear(param_24) * draw.emission.w;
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
    met.f0 = float3(dielectric) + ((met.base - float3(dielectric)) * met.metallic);
    uint param_25 = draw.options.z;
    float3 param_26 = met.point;
    float3 param_27 = met.face;
    float3 param_28 = normal;
    float3 param_29 = met.v;
    float3 param_30 = met.f0;
    float param_31 = met.roughness;
    float param_32 = met.metallic;
    float3 param_33 = met.base;
    uint param_34 = counter;
    float3 _1813 = direct_light(param_25, param_26, param_27, param_28, param_29, param_30, param_31, param_32, param_33, param_34, _844, query, scene, _1021, _1254);
    counter = param_34;
    met.direct = _1813;
    return met;
}

static inline __attribute__((always_inline))
float3 environment(thread const float3& direction, constant Frame& _1021, texturecube<float> environment_map, sampler environment_mapSmplr)
{
    if (_1021.ambient.w == 0.0)
    {
        return _1021.ambient.xyz;
    }
    float3 turned = float3(dot(_1021.sky_rows[0].xyz, direction), dot(_1021.sky_rows[1].xyz, direction), dot(_1021.sky_rows[2].xyz, direction));
    float3 param = environment_map.sample(environment_mapSmplr, turned, level(0.0)).xyz;
    float3 sky = srgb_to_linear(param) * _1021.sky_rows[0].w;
    return mix(_1021.ambient.xyz, sky, float3(_1021.sky_rows[1].w));
}

static inline __attribute__((always_inline))
float4 reflection(thread const float3& origin, thread const float3& direction, thread const uint& seed, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _844, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1021, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1254, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1)
{
    uint counter = 1u;
    float3 param = origin;
    float3 param_1 = direction;
    float param_2 = 3.4028234663852885981170418348452e+38;
    uint param_3 = seed;
    uint param_4 = counter;
    Met _1830 = meet(param, param_1, param_2, param_3, param_4, textures, texturesSmplr, _844, query, scene, _1021, _1254, query_1);
    counter = param_4;
    Met met = _1830;
    if (!bool(met.hit))
    {
        return float4(0.0);
    }
    if (bool(met.unshaded))
    {
        return float4(met.base, 1.0);
    }
    float3 mirror = fast::normalize((met.normal * (2.0 * dot(met.v, met.normal))) - met.v);
    float3 param_5 = met.normal;
    float3 param_6 = mirror;
    float3 light = ((met.emitted + met.direct) + ((environment(param_5, _1021, environment_map, e)msl"
    R"msl(nvironment_mapSmplr) * met.base) * (1.0 - met.metallic))) + (environment(param_6, _1021, environment_map, environment_mapSmplr) * met.f0);
    return float4(light, 1.0);
}

static inline __attribute__((always_inline))
float4 reflections(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _844, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1021, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1254, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    float roughness = normal_texture.read(uint2(int2(pixel)), 0).w * 2.007874011993408203125;
    bool _2067 = !(roughness < 0.699999988079071044921875);
    float3 origin;
    float3 normal;
    float3 near;
    bool _2084;
    if (!_2067)
    {
        uint2 param = pixel;
        float3 param_1;
        float3 param_2;
        float3 param_3;
        bool _2079 = surface_at(param, param_1, param_2, param_3, _1021, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
        origin = param_1;
        normal = param_2;
        near = param_3;
        _2084 = !_2079;
    }
    else
    {
        _2084 = _2067;
    }
    if (_2084)
    {
        return float4(0.0);
    }
    float3 view = fast::normalize(near - origin);
    uint at = (pixel.y * _1021.size.x) + pixel.x;
    uint param_4 = 176u;
    uint _2106 = mix_bits(param_4);
    uint param_5 = at ^ _2106;
    uint _2109 = mix_bits(param_5);
    uint seed = _2109;
    float rough = fast::max(roughness, 0.02999999932944774627685546875);
    float3 sum = float3(0.0);
    uint met = 0u;
    for (uint s = 0u; s < _1021.size.z; s++)
    {
        uint param_6 = seed;
        float u = fract(unit_of(param_6) + (float(s) * 0.75487768650054931640625));
        uint param_7 = seed;
        uint _2139 = mix_bits(param_7);
        uint param_8 = _2139;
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
        uint _2185 = mix_bits(param_14);
        uint param_15 = at ^ _2185;
        uint _2188 = mix_bits(param_15);
        float3 param_16 = origin;
        float3 param_17 = way;
        uint param_18 = _2188;
        float4 _2194 = reflection(param_16, param_17, param_18, textures, texturesSmplr, _844, query, scene, _1021, environment_map, environment_mapSmplr, _1254, query_1);
        float4 light = _2194;
        if (light.w > 0.0)
        {
            sum += light.xyz;
            met++;
        }
    }
    float share = 1.0 / float(_1021.size.z);
    return float4(sum * share, float(met) * share);
}

static inline __attribute__((always_inline))
float3 traced_light(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _844, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1021, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1254, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _2234 = surface_at(param, param_1, param_2, param_3, _1021, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_2234)
    {
        return float3(0.0);
    }
    uint at = (pixel.y * _1021.size.x) + pixel.x;
    uint param_4 = 192u;
    uint _2255 = mix_bits(param_4);
    uint param_5 = at ^ _2255;
    uint _2258 = mix_bits(param_5);
    uint seed = _2258;
    float3 param_6 = normal;
    float3 param_7;
    float3 param_8;
    basis(param_6, param_7, param_8);
    float3 t = param_7;
    float3 b = param_8;
    float3 sum = float3(0.0);
    float3 _2346;
    for (uint s = 0u; s < _1021.gi.x; s++)
    {
        uint param_9 = seed;
        float u = fract(unit_of(param_9) + (float(s) * 0.75487768650054931640625));
        uint param_10 = seed;
        uint _2291 = mix_bits(param_10);
        uint param_11 = _2291;
        float v = fract(unit_of(param_11) + (float(s) * 0.56984031200408935546875));
        float reach = sqrt(u);
        float turn = 6.283185482025146484375 * v;
        float3 way = fast::normalize(((t * (reach * cos(turn))) + (b * (reach * sin(turn)))) + (normal * sqrt(fast::max(0.0, 1.0 - u))));
        uint param_12 = 12582912u ^ s;
        uint _2333 = mix_bits(param_12);
        uint param_13 = at ^ _2333;
        uint _2336 = mix_bits(param_13);
        float3 param_14 = origin;
        float3 param_15 = way;
        uint param_16 = _2336;
        float4 _2342 = reflection(param_14, param_15, param_16, textures, texturesSmplr, _844, query, scene, _1021, environment_map, environment_mapSmplr, _1254, query_1);
        float4 light = _2342;
        if (light.w > 0.0)
        {
            _2346 = light.xyz;
        }
        else
        {
            float3 param_17 = way;
            _2346 = environment(param_17, _1021, environment_map, environment_mapSmplr);
        }
        sum += _2346;
    }
    return sum / float3(float(_1021.gi.x));
}

static inline __attribute__((always_inline))
float3 smoothed_light(thread const uint2& pixel, constant Frame& _1021, depth2d<float> depth_texture, sampler depth_textureSmplr, texture2d<float> normal_texture, sampler normal_textureSmplr, texture2d<float, access::read_write> gi_traced)
{
    uint2 param = pixel;
    float3 param_1;
    float3 param_2;
    float3 param_3;
    bool _2376 = surface_at(param, param_1, param_2, param_3, _1021, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
    float3 origin = param_1;
    float3 normal = param_2;
    float3 near = param_3;
    if (!_2376)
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
            bool _2423 = other.x < 0;
            bool _2430;
            if (!_2423)
            {
                _2430 = other.y < 0;
            }
            else
            {
                _2430 = _2423;
            }
            bool _2440;
            if (!_2430)
            {
                _2440 = other.x >= int(_1021.size.x);
            }
            else
            {
                _2440 = _2430;
            }
            bool _2450;
            if (!_2440)
            {
                _2450 = other.y >= int(_1021.size.y);
            }
            else
            {
                _2450 = _2440;
            }
            if (_2450)
            {
                continue;
            }
            uint2 param_4 = uint2(other);
            bool _2463 = surface_at(param_4, param)msl"
    R"msl(_5, param_6, param_7, _1021, depth_texture, depth_textureSmplr, normal_texture, normal_textureSmplr);
            float3 other_origin = param_5;
            float3 other_normal = param_6;
            float3 other_near = param_7;
            if (!_2463)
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
    uint _2532 = mix_bits(param);
    uint param_1 = seed ^ _2532;
    uint _2535 = mix_bits(param_1);
    uint bits = _2535;
    counter++;
    uint param_2 = bits;
    return unit_of(param_2);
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
bool finite(thread const float3& v)
{
    bool _2589 = !any(isnan(v));
    bool _2596;
    if (_2589)
    {
        _2596 = !any(isinf(v));
    }
    else
    {
        _2596 = _2589;
    }
    return _2596;
}

static inline __attribute__((always_inline))
float4 trace_path(thread const float& x, thread const float& y, thread const uint& seed, thread uint& counter, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _844, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1021, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1254, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1)
{
    float2 ndc = float2(((x / float(_1021.size.x)) * 2.0) - 1.0, 1.0 - ((y / float(_1021.size.y)) * 2.0));
    float4 near_clip = _1021.to_world * float4(ndc, 1.0, 1.0);
    float4 far_clip = _1021.to_world * float4(ndc, 0.0, 1.0);
    float3 origin = near_clip.xyz / float3(near_clip.w);
    float3 direction = (far_clip.xyz / float3(far_clip.w)) - origin;
    float limit = length(direction);
    bool _2652 = !(limit > 0.0);
    bool _2658;
    if (!_2652)
    {
        _2658 = isinf(limit);
    }
    else
    {
        _2658 = _2652;
    }
    bool _2664;
    if (!_2658)
    {
        _2664 = isnan(limit);
    }
    else
    {
        _2664 = _2658;
    }
    if (_2664)
    {
        float4 half_clip = _1021.to_world * float4(ndc, 0.5, 1.0);
        direction = (half_clip.xyz / float3(half_clip.w)) - origin;
        limit = 3.4028234663852885981170418348452e+38;
    }
    direction = fast::normalize(direction);
    float3 light = float3(0.0);
    float3 throughput = float3(1.0);
    float3 bounced;
    float3 param_21;
    float3 param_22;
    uint bounce = 0u;
    for (;;)
    {
        uint param = counter;
        uint _2697 = mix_bits(param);
        uint param_1 = seed ^ _2697;
        uint _2700 = mix_bits(param_1);
        uint trace_seed = _2700;
        counter++;
        float3 param_2 = origin;
        float3 param_3 = direction;
        float param_4 = limit;
        uint param_5 = trace_seed;
        uint param_6 = counter;
        Met _2714 = meet(param_2, param_3, param_4, param_5, param_6, textures, texturesSmplr, _844, query, scene, _1021, _1254, query_1);
        counter = param_6;
        Met met = _2714;
        if (!bool(met.hit))
        {
            if (bounce == 0u)
            {
                return float4(light, 1.0);
            }
            float3 param_7 = direction;
            light += (throughput * environment(param_7, _1021, environment_map, environment_mapSmplr));
            break;
        }
        if (bool(met.unshaded))
        {
            light += (throughput * met.base);
            break;
        }
        light += (throughput * (met.emitted + met.direct));
        if (bounce >= _1021.paths.z)
        {
            break;
        }
        float3 n = met.normal;
        float roughness = fast::max(met.roughness, 0.02999999932944774627685546875);
        float alpha = roughness * roughness;
        float n_dot_v = fast::max(dot(n, met.v), 9.9999997473787516355514526367188e-05);
        float diffuse_weight = (1.0 - met.metallic) * dot(met.base, float3(0.2125999927520751953125, 0.715200006961822509765625, 0.072200000286102294921875));
        float param_8 = n_dot_v;
        float fresnel = schlick_fresnel(param_8);
        float specular_weight = (((met.f0.x + ((1.0 - met.f0.x) * fresnel)) + (met.f0.y + ((1.0 - met.f0.y) * fresnel))) + (met.f0.z + ((1.0 - met.f0.z) * fresnel))) / 3.0;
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
        uint param_9 = seed;
        uint param_10 = counter;
        float _2855 = next_random(param_9, param_10);
        counter = param_10;
        float pick = _2855;
        uint param_11 = seed;
        uint param_12 = counter;
        float _2862 = next_random(param_11, param_12);
        counter = param_12;
        float u1 = _2862;
        uint param_13 = seed;
        uint param_14 = counter;
        float _2869 = next_random(param_13, param_14);
        counter = param_14;
        float u2 = _2869;
        if (pick < specular_share)
        {
            float3 param_15 = n;
            float3 param_16 = met.v;
            float param_17 = alpha;
            float param_18 = u1;
            float param_19 = u2;
            float3 h = sample_visible_normal(param_15, param_16, param_17, param_18, param_19);
            bounced = (h * (2.0 * dot(met.v, h))) - met.v;
        }
        else
        {
            float3 param_20 = n;
            basis(param_20, param_21, param_22);
            float3 t = param_21;
            float3 b = param_22;
            float r = sqrt(u1);
            float turn = 6.283185482025146484375 * u2;
            bounced = fast::normalize(((t * (r * cos(turn))) + (b * (r * sin(turn)))) + (n * sqrt(fast::max(0.0, 1.0 - u1))));
        }
        float n_dot_l = dot(n, bounced);
        bool _2942 = n_dot_l <= 0.0;
        bool _2951;
        if (!_2942)
        {
            _2951 = dot(met.face, bounced) <= 0.0;
        }
        else
        {
            _2951 = _2942;
        }
        if (_2951)
        {
            break;
        }
        float3 h_1 = fast::normalize(met.v + bounced);
        float param_23 = fast::clamp(dot(n, h_1), 0.0, 1.0);
        float param_24 = alpha;
        float param_25 = n_dot_v;
        float param_26 = alpha;
        float specular_pdf = (ggx(param_23, param_24) * smith(param_25, param_26)) / (4.0 * n_dot_v);
        float pdf = (specular_share * specular_pdf) + (((1.0 - specular_share) * n_dot_l) / 3.1415927410125732421875);
        if (!(pdf > 0.0))
        {
            break;
        }
        float3 param_27 = n;
        float3 param_28 = bounced;
        float3 param_29 = met.v;
        float3 param_)msl"
    R"msl(30 = float3(1.0);
        float param_31 = 1.0;
        float3 param_32 = met.f0;
        float param_33 = roughness;
        float param_34 = met.metallic;
        float param_35 = 1.0;
        float3 param_36 = met.base;
        float3 reflected = light_compute(param_27, param_28, param_29, param_30, param_31, param_32, param_33, param_34, param_35, param_36);
        throughput *= (reflected / float3(pdf));
        if ((bounce + 1u) >= 3u)
        {
            float keep = fast::min(fast::max(throughput.x, fast::max(throughput.y, throughput.z)), 0.949999988079071044921875);
            uint param_37 = seed;
            uint param_38 = counter;
            float _3045 = next_random(param_37, param_38);
            counter = param_38;
            if (!(_3045 < keep))
            {
                break;
            }
            throughput /= float3(keep);
        }
        float3 param_39 = throughput;
        if (!finite(param_39))
        {
            break;
        }
        float3 param_40 = met.point;
        float3 param_41 = met.face;
        float3 param_42 = bounced;
        origin = offset(param_40, param_41, param_42);
        direction = bounced;
        limit = 3.4028234663852885981170418348452e+38;
        bounce++;
        continue;
    }
    return float4(light, 0.0);
}

static inline __attribute__((always_inline))
void trace_paths(thread const uint2& pixel, constant array<texture2d<float>, 64>& textures, constant array<sampler, 64>& texturesSmplr, device Draws& _844, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query, const raytracing::acceleration_structure<raytracing::instancing> scene, constant Frame& _1021, texturecube<float> environment_map, sampler environment_mapSmplr, device Lights& _1254, thread raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data>& query_1, device Sums& _3096)
{
    uint at = (pixel.y * _1021.size.x) + pixel.x;
    float4 sum = _3096.sums[at];
    for (uint s = _1021.paths.x; s < (_1021.paths.x + _1021.paths.y); s++)
    {
        uint param = pixel.x;
        uint _3120 = mix_bits(param);
        uint param_1 = _3120 ^ pixel.y;
        uint _3125 = mix_bits(param_1);
        uint param_2 = _3125 ^ s;
        uint _3129 = mix_bits(param_2);
        uint seed = _3129;
        uint counter = 0u;
        uint param_3 = seed;
        uint param_4 = counter;
        float _3136 = next_random(param_3, param_4);
        counter = param_4;
        float jx = _3136;
        uint param_5 = seed;
        uint param_6 = counter;
        float _3143 = next_random(param_5, param_6);
        counter = param_6;
        float jy = _3143;
        float param_7 = float(pixel.x) + jx;
        float param_8 = float(pixel.y) + jy;
        uint param_9 = seed;
        uint param_10 = counter;
        float4 _3162 = trace_path(param_7, param_8, param_9, param_10, textures, texturesSmplr, _844, query, scene, _1021, environment_map, environment_mapSmplr, _1254, query_1);
        counter = param_10;
        float4 light = _3162;
        for (uint c = 0u; c < 3u; c++)
        {
            bool _3176 = !isnan(light[c]);
            bool _3184;
            if (_3176)
            {
                _3184 = !isinf(light[c]);
            }
            else
            {
                _3184 = _3176;
            }
            if (_3184)
            {
                sum[c] += light[c];
            }
        }
        sum.w += light.w;
    }
    _3096.sums[at] = sum;
}

kernel void main0(constant spvDescriptorSetBuffer0& spvDescriptorSet0 [[buffer(0)]], uint3 gl_GlobalInvocationID [[thread_position_in_grid]])
{
    uint2 pixel = gl_GlobalInvocationID.xy;
    bool _3217 = pixel.x >= (*spvDescriptorSet0.m_1021).size.x;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> query;
    raytracing::intersection_query<raytracing::instancing, raytracing::triangle_data> query_1;
    bool _3226;
    if (!_3217)
    {
        _3226 = pixel.y >= (*spvDescriptorSet0.m_1021).size.y;
    }
    else
    {
        _3226 = _3217;
    }
    if (_3226)
    {
        return;
    }
    if (_3231)
    {
        uint2 param = pixel;
        float4 _3240 = reflections(param, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_844), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_1021), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1254), query_1, spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr);
        spvDescriptorSet0.reflection_image.write(_3240, uint2(int2(pixel)));
    }
    else
    {
        if (_3242)
        {
            uint2 param_1 = pixel;
            float3 _3250 = traced_light(param_1, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_844), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_1021), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1254), query_1, spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr);
            spvDescriptorSet0.gi_traced.write(float4(_3250, 1.0), uint2(int2(pixel)));
        }
        else
        {
            if (_3256)
            {
                uint2 param_2 = pixel;
                spvDescriptorSet0.gi_image.write(float4(smoothed_light(param_2, (*spvDescriptorSet0.m_1021), spvDescriptorSet0.depth_texture, spvDescriptorSet0.depth_textureSmplr, spvDescriptorSet0.normal_texture, spvDescriptorSet0.normal_textureSmplr, spvDescriptorSet0.gi_traced), 1.0), uint2(int2(pixel)));
            }
            else
            {
                if (_3271)
                {
                    uint2 param_3 = pixel;
                    trace_paths(param_3, spvDescriptorSet0.textures, spvDescriptorSet0.texturesSmplr, (*spvDescriptorSet0.m_844), query, spvDescriptorSet0.scene, (*spvDescriptorSet0.m_1021), spvDescriptorSet0.environment_map, spvDescriptorSet0.environment_mapSmplr, (*spvDescriptorSet0.m_1254), query_1, (*spvDescriptorSet0.m_3096));
                }
                else
                {
                    uint at = (pixel.y * (*spvDescriptorSet0.m_1021).size.x) + pixel.x;
                    float4 sum = (*spvDescriptorSet0.m_3096).sums[at];
                    float3 seen = spvDescriptorSet0.background.read(uint2(int2(pixel)), 0).xyz;
                    float share = 1.0 / float((*spvDescriptorSet0.m_1021).paths.x + (*spvDescriptorSet0.m_1021).paths.y);
                    spvDescriptorSet0.reflection_image.write(float4((sum.xyz + (seen * sum.w)) * share, 1.0), uint2(int2(pixel)));
                }
            }
        }
    }
}

)msl";

inline constexpr int kRayLightMslIds[][2] = {{0, -1}, {1, 2}, {3, 4}, {5, -1}, {6, -1}, {7, -1}, {8, -1}, {9, 10}, {11, 75}, {139, -1}, {140, -1}, {141, -1}, {142, 143}};

inline constexpr std::uint64_t kRayLightMslFrom = 0xd917f350d9ee0572ULL;

}
