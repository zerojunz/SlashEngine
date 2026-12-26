// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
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
