// clang-format off
#pragma once

namespace slash::render::shaders {

inline constexpr char kShadowPlainVertexGlsl[] = R"glsl(#version 300 es

layout(std140) uniform Instance
{
    layout(row_major) mat4 model;
    layout(row_major) mat4 normal_model;
    vec4 uv1;
    vec4 lightmap_uv;
} _32;

layout(std140) uniform LightView
{
    layout(row_major) mat4 view;
    layout(row_major) mat4 projection;
    vec4 pass_options;
} _41;

layout(location = 0) in vec3 input_position;
layout(location = 3) in vec2 input_uv;
layout(location = 4) in vec4 input_color;
out vec2 v_uv;
out vec4 v_color;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    vec3 _197 = ((vec4(input_position, 1.0) * spvWorkaroundRowMajor(_32.model)) * spvWorkaroundRowMajor(_41.view)).xyz;
    vec3 _299;
    if (_41.pass_options.y != 0.0)
    {
        _299 = _197 + (_197 * (_41.pass_options.x / max(length(_197), 9.9999999747524270787835121154785e-07)));
    }
    else
    {
        _299 = _197 + (_197 * (_41.pass_options.x / max(dot(_197, _197), 9.9999999600419720025001879548654e-13)));
    }
    vec4 _263 = vec4(_299, 1.0) * spvWorkaroundRowMajor(_41.projection);
    if (_41.pass_options.z != 0.0)
    {
        _263.z = min(_263.z, _263.w * 0.99989998340606689453125);
    }
    v_uv = (input_uv * _32.uv1.xy) + _32.uv1.zw;
    v_color = input_color;
    gl_Position = _263;
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
}

)glsl";

inline constexpr char kShadowPlainFragmentGlsl[] = R"glsl(#version 300 es
precision highp float;
precision highp int;

layout(std140) uniform Surface
{
    highp vec4 albedo;
    highp vec4 emission;
    highp vec4 surface;
    highp vec4 metallic_channel;
    highp vec4 roughness_channel;
    uvec4 options;
} _32;

uniform highp sampler2D albedo_texture;

in highp vec2 v_uv;
in highp vec4 v_color;

void main()
{
    highp vec4 _100 = texture(albedo_texture, v_uv);
    if ((_32.options.x & 4u) != 0u)
    {
        highp float _117 = _32.albedo.w * _100.w;
        highp float _151;
        if ((_32.options.x & 2u) != 0u)
        {
            _151 = _117 * v_color.w;
        }
        else
        {
            _151 = _117;
        }
        if (_151 < uintBitsToFloat(_32.options.y))
        {
            discard;
        }
    }
}

)glsl";

inline constexpr char kShadowPlainHlsl[] = R"hlsl(#define NO_ALPHA_HASH
// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// Shadow maps: meshes drawn into a shadow atlas from a light, depth only, as the compatibility
// renderer draws them. Depths are pushed away from the light by the pass's bias. Alpha scissor
// materials cut their holes in the shadow too. Keep it in step with shadow_vertex and shadow_keeps
// in src/shadow.cpp, its CPU twins. The vertex input, Instance and Surface are mesh.hlsl's. With
// GAME_SHADER defined, as mesh.hlsl's, a game's spatial shader's fragment() cuts the holes, and
// with GAME_VERTEX its vertex() places the corners. shadow_plain.hlsl defines NO_ALPHA_HASH, which
// leaves alpha hash out, for the OpenGL devices' shadows that don't use it.

cbuffer LightView : register(b0, space1) {
    float4x4 view;
    float4x4 projection;
    float4 pass_options;
};

#ifdef INSTANCED
cbuffer InstanceBase : register(b1, space1) {
    uint4 instance_base;
};
#if defined(SLASH_MSL)
ByteAddressBuffer instance_data : register(t2, space0);
ByteAddressBuffer instance_draws : register(t3, space0);
#elif defined(SLASH_WGSL)
ByteAddressBuffer instance_data : register(t6, space0);
ByteAddressBuffer instance_draws : register(t7, space0);
#else
ByteAddressBuffer instance_data : register(t0, space0);
ByteAddressBuffer instance_draws : register(t1, space0);
#endif
static float4x4 model;
static float4 uv1;

uint load_draw_index(uint word) {
    return instance_draws.Load(word * 4u);
}

float4 load_instance_vec4(uint index) {
    return asfloat(instance_data.Load4(index * 16u));
}

float4x4 instance_matrix(uint at) {
    return transpose(float4x4(load_instance_vec4(at), load_instance_vec4(at + 1u),
                              load_instance_vec4(at + 2u), load_instance_vec4(at + 3u)));
}
#else
cbuffer Instance : register(b1, space1) {
    float4x4 model;
    float4x4 normal_model;
    float4 uv1;
    float4 lightmap_uv;
};
#endif

struct VertexInput {
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 color : TEXCOORD4;
    float2 uv2 : TEXCOORD5;
};

#ifdef GAME_SHADER
struct VertexOutput {
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 tangent : TEXCOORD2;
    float3 binormal : TEXCOORD3;
    float2 uv : TEXCOORD4;
    float4 color : TEXCOORD5;
    float2 uv2 : TEXCOORD6;
    float4 position : SV_Position;
};
#else
struct VertexOutput {
    float2 uv : TEXCOORD0;
    float4 color : TEXCOORD1;
#ifndef NO_ALPHA_HASH
    float3 object : TEXCOORD2;
#endif
    float4 position : SV_Position;
};
#endif

#ifdef INSTANCED
VertexOutput vs_main(VertexInput input, uint instance : SV_InstanceID) {
    uint at = load_draw_index(instance_base.x + instance) * 14u;
    model = instance_matrix(at);
    uv1 = load_instance_vec4(at + 8u);
#else
VertexOutput vs_main(VertexInput input) {
#endif
    VertexOutput output;
#ifdef GAME_VERTEX
    GameVertex moved = game_vertex(input.position, input.normal, input.tangent, input.uv,
                                   input.uv2, input.color, false);
    float4 world = float4(moved.world, 1.0);
#else
    float4 world = mul(model, float4(input.position, 1.0));
#endif
    float3 v = mul(view, world).xyz;
    if (pass_options.y != 0.0) {
        v += v * (pass_options.x / max(length(v), 1e-6));
    } else {
        v += v * (pass_options.x / max(dot(v, v), 1e-12));
    }
    output.position = mul(projection, float4(v, 1.0));
    if (pass_options.z != 0.0) {
        output.position.z = min(output.position.z, output.position.w * 0.9999);
    }
#if defined(GAME_VERTEX)
    output.world = world.xyz;
    output.normal = normalize(moved.normal);
    output.tangent = normalize(moved.tangent);
    output.binormal = normalize(moved.binormal);
    output.uv = moved.uv;
    output.color = moved.color;
    output.uv2 = moved.uv2 * lightmap_uv.zw + lightmap_uv.xy;
#elif defined(GAME_SHADER)
    float3 binormal = normalize(cross(input.normal, input.tangent.xyz) * input.tangent.w);
    output.world = world.xyz;
    output.normal = normalize(mul((float3x3)normal_model, input.normal));
    output.tangent = normalize(mul((float3x3)normal_model, input.tangent.xyz));
    output.binormal = normalize(mul((float3x3)normal_model, binormal));
    output.uv = input.uv * uv1.xy + uv1.zw;
    output.color = input.color;
    output.uv2 = input.uv2 * lightmap_uv.zw + lightmap_uv.xy;
#else
    output.uv = input.uv * uv1.xy + uv1.zw;
    output.color = input.color;
#ifndef NO_ALPHA_HASH
    output.object = input.position;
#endif
#endif
    return output;
}

#ifndef GAME_SHADER
Texture2D<float4> albedo_texture : register(t0, space2);
SamplerState albedo_sampler : register(s0, space2);
#endif

static const uint kVertexColorAlbedo = 2u;
static const uint kAlphaScissor = 4u;
static const uint kAlphaHash = 1024u;

cbuffer Surface : register(b0, space3) {
    float4 albedo;
    float4 emission;
    float4 surface;
    float4 metallic_channel;
    float4 roughness_channel;
    uint4 options;
};

#ifdef GAME_SHADER
void fs_main(VertexOutput input, bool front : SV_IsFrontFace) {
    if ((options.x & kAlphaScissor) != 0u) {
        GameSurface game =
            game_surface(input.world, input.normal, input.tangent, input.binormal, input.uv,
                         input.uv2, input.color, float4(input.position.xyz, 1.0), front, false);
        if (game.albedo.a < game.normal.w) {
            discard;
        }
    }
}
#else
#ifndef NO_ALPHA_HASH
float alpha_hash_value(float3 cell) {
    uint3 v = uint3(int3(clamp(cell, -1073741824.0, 1073741824.0))) * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return float(v.x >> 8u) * (1.0 / 16777216.0);
}

float alpha_hash_threshold(float3 pos, float3 dx, float3 dy, float hash_scale) {
    float delta_max = max(length(dx), length(dy));
    float level = clamp(log2(1.0 / (hash_scale * delta_max)), -64.0, 64.0);
    float low = floor(level);
    float lerp_factor = level - low;
    float high = lerp_factor > 0.0 ? low + 1.0 : low;
    float a_low = alpha_hash_value(floor(exp2(low) * pos));
    float a_high = alpha_hash_value(floor(exp2(high) * pos));
    float a_interp = (1.0 - lerp_factor) * a_low + lerp_factor * a_high;
    float min_lerp = min(lerp_factor, 1.0 - lerp_factor);
    float threshold;
    if (a_interp < 1.0 - min_lerp) {
        threshold = a_interp < min_lerp
                        ? a_interp * a_interp / (2.0 * min_lerp * (1.0 - min_lerp))
                        : (a_interp - 0.5 * min_lerp) / (1.0 - min_lerp);
    } else {
        threshold = 1.0 - ((1.0 - a_interp) * (1.0 - a_interp) / (2.0 * min_lerp * (1.0 - min_lerp)));
    }
    return clamp(threshold, 0.00001, 1.0);
}
#endif

void fs_main(VertexOutput input) {
    float4 texel = albedo_texture.Sample(albedo_sampler, input.uv);
    if ((options.x & kAlphaScissor) != 0u) {
        float alpha = albedo.a * texel.a;
        if ((options.x & kVertexColorAlbedo) != 0u) {
            alpha *= input.color.a;
        }
        float threshold = asfloat(options.y);
#ifndef NO_ALPHA_HASH
        if ((options.x & kAlphaHash) != 0u) {
            threshold = alpha_hash_threshold(input.object, ddx(input.object), ddy(input.object),
                                             threshold);
        }
#endif
        if (alpha < threshold) {
            discard;
        }
    }
}
#endif
)hlsl";

}
// clang-format on
