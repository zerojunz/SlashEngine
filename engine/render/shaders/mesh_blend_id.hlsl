#define NORMAL_ROUGHNESS
#define fs_main prepass_fs_main
#include "mesh.hlsl"
#undef fs_main

cbuffer MeshBlendDraw : register(b3, space3) {
    uint4 blend_slot;
};

float4 fs_main(VertexOutput input, bool front : SV_IsFrontFace) : SV_Target0 {
    float4 unused = prepass_fs_main(input, front);
    uint slot = blend_slot.x;
    return float4((float)(slot & 255u) / 255.0, (float)((slot >> 8u) & 255u) / 255.0,
                  unused.a * 0.0, 1.0);
}
