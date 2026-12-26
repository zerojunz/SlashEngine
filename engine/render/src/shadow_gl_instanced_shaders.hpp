// clang-format off
#pragma once

namespace slash::render::shaders {

inline constexpr char kShadowGlInstancedVertexGlsl[] = R"glsl(#version 300 es

layout(std140) uniform Instances
{
    vec4 instance_rows[896];
} _29;

layout(std140) uniform LightView
{
    layout(row_major) mat4 view;
    layout(row_major) mat4 projection;
    vec4 pass_options;
} _107;

layout(location = 0) in vec3 input_position;
layout(location = 3) in vec2 input_uv;
layout(location = 4) in vec4 input_color;
out vec2 v_uv;
out vec4 v_color;
out vec3 v_object;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    uint _251 = uint(gl_InstanceID) * 14u;
    uint _255 = _251 + 8u;
    vec3 _270 = ((vec4(input_position, 1.0) * transpose(mat4(_29.instance_rows[_251], _29.instance_rows[_251 + 1u], _29.instance_rows[_251 + 2u], _29.instance_rows[_251 + 3u]))) * spvWorkaroundRowMajor(_107.view)).xyz;
    vec3 _416;
    if (_107.pass_options.y != 0.0)
    {
        _416 = _270 + (_270 * (_107.pass_options.x / max(length(_270), 9.9999999747524270787835121154785e-07)));
    }
    else
    {
        _416 = _270 + (_270 * (_107.pass_options.x / max(dot(_270, _270), 9.9999999600419720025001879548654e-13)));
    }
    vec4 _377 = vec4(_416, 1.0) * spvWorkaroundRowMajor(_107.projection);
    if (_107.pass_options.z != 0.0)
    {
        _377.z = min(_377.z, _377.w * 0.99989998340606689453125);
    }
    v_uv = (input_uv * _29.instance_rows[_255].xy) + _29.instance_rows[_255].zw;
    v_color = input_color;
    v_object = input_position;
    gl_Position = _377;
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
}

)glsl";

inline constexpr char kShadowGlInstancedHlsl[] = R"hlsl(// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
cbuffer LightView : register(b0, space1) {
    float4x4 view;
    float4x4 projection;
    float4 pass_options;
};

cbuffer Instances : register(b1, space1) {
    float4 instance_rows[896];
};

float4x4 instance_matrix(uint at) {
    return transpose(float4x4(instance_rows[at], instance_rows[at + 1u],
                              instance_rows[at + 2u], instance_rows[at + 3u]));
}

struct VertexInput {
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 color : TEXCOORD4;
    float2 uv2 : TEXCOORD5;
};

struct VertexOutput {
    float2 uv : TEXCOORD0;
    float4 color : TEXCOORD1;
#ifndef NO_ALPHA_HASH
    float3 object : TEXCOORD2;
#endif
    float4 position : SV_Position;
};

VertexOutput vs_main(VertexInput input, uint instance : SV_InstanceID) {
    uint at = instance * 14u;
    float4x4 model = instance_matrix(at);
    float4 uv1 = instance_rows[at + 8u];
    VertexOutput output;
    float4 world = mul(model, float4(input.position, 1.0));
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
    output.uv = input.uv * uv1.xy + uv1.zw;
    output.color = input.color;
#ifndef NO_ALPHA_HASH
    output.object = input.position;
#endif
    return output;
}
)hlsl";

}
// clang-format on
