// clang-format off
#pragma once

namespace slash::render::shaders {

inline constexpr const char* kMeshGlInstancedVertexGlsl[] = {
R"glsl(#version 300 es

layout(std140) uniform Instances
{
    vec4 instance_rows[896];
} _29;

layout(std140) uniform Camera
{
    layout(row_major) mat4 view_projection;
    layout(row_major) mat4 previous_view_projection;
    vec4 jitter;
} _124;

layout(location = 0) in vec3 input_position;
layout(location = 1) in vec3 input_normal;
layout(location = 2) in vec4 input_tangent;
layout(location = 3) in vec2 input_uv;
layout(location = 4) in vec4 input_color;
layout(location = 5) in vec2 input_uv2;
out vec3 v_world;
out vec3 v_normal;
out vec3 v_tangent;
out vec3 v_binormal;
out vec2 v_uv;
out vec4 v_color;
out vec2 v_uv2;
out vec3 v_object;

highp mat4 spvWorkaroundRowMajor(highp mat4 wrap) { return wrap; }
mediump mat4 spvWorkaroundRowMajorMP(mediump mat4 wrap) { return wrap; }

void main()
{
    uint _292 = uint(gl_InstanceID) * 14u;
    mat4 _473 = transpose(mat4(_29.instance_rows[_292 + 4u], _29.instance_rows[_292 + 5u], _29.instance_rows[_292 + 6u], _29.instance_rows[_292 + 7u]));
    uint _299 = _292 + 8u;
    uint _303 = _292 + 9u;
    vec4 _313 = vec4(input_position, 1.0) * transpose(mat4(_29.instance_rows[_292], _29.instance_rows[_292 + 1u], _29.instance_rows[_292 + 2u], _29.instance_rows[_292 + 3u]));
    v_world = _313.xyz;
    v_normal = normalize(input_normal * mat3(_473[0].xyz, _473[1].xyz, _473[2].xyz));
    v_tangent = normalize(input_tangent.xyz * mat3(_473[0].xyz, _473[1].xyz, _473[2].xyz));
    v_binormal = normalize(normalize(cross(input_normal, input_tangent.xyz) * input_tangent.w) * mat3(_473[0].xyz, _473[1].xyz, _473[2].xyz));
    v_uv = (input_uv * _29.instance_rows[_299].xy) + _29.instance_rows[_299].zw;
    v_color = input_color;
    v_uv2 = (input_uv2 * _29.instance_rows[_303].zw) + _29.instance_rows[_303].xy;
    v_object = input_position;
    gl_Position = _313 * spvWorkaroundRowMajor(_124.view_projection);
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
}

)glsl"};

inline constexpr const char* kMeshGlInstancedHlsl[] = {
R"hlsl(// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
cbuffer Camera : register(b0, space1) {
    float4x4 view_projection;
    float4x4 previous_view_projection;
    float4 jitter;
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
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 tangent : TEXCOORD2;
    float3 binormal : TEXCOORD3;
    float2 uv : TEXCOORD4;
    float4 color : TEXCOORD5;
    float2 uv2 : TEXCOORD6;
#ifndef NO_ALPHA_HASH
    float3 object : TEXCOORD9;
#endif
    float4 position : SV_Position;
};

VertexOutput vs_main(VertexInput input, uint instance : SV_InstanceID) {
    uint at = instance * 14u;
    float4x4 model = instance_matrix(at);
    float4x4 normal_model = instance_matrix(at + 4u);
    float4 uv1 = instance_rows[at + 8u];
    float4 lightmap_uv = instance_rows[at + 9u];
    VertexOutput output;
    float4 world = mul(model, float4(input.position, 1.0));
    output.world = world.xyz;
    output.position = mul(view_projection, world);
    float3 binormal = normalize(cross(input.normal, input.tangent.xyz) * input.tangent.w);
    output.normal = normalize(mul((float3x3)normal_model, input.normal));
    output.tangent = normalize(mul((float3x3)normal_model, input.tangent.xyz));
    output.binormal = normalize(mul((float3x3)normal_model, binormal));
    output.uv = input.uv * uv1.xy + uv1.zw;
    output.color = input.color;
    output.uv2 = input.uv2 * lightmap_uv.zw + lightmap_uv.xy;
#ifndef NO_ALPHA_HASH
    output.object = input.position;
#endif
    return output;
}
)hlsl"};

}
// clang-format on
