// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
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
