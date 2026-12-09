// The 3D shader's fragment stage for the clustered renderer's mesh blending slots: the
// normal-roughness prepass's (mesh.hlsl with NORMAL_ROUGHNESS), so alpha scissor, alpha hash and
// a terrain's holes cut the same pixels, writing the draw's slot in the frame's table of blending
// meshes in place of its normal: its low byte in red, its high byte in green. The blending meshes
// draw it again where they drew, after the opaque pass, for mesh_blend.hlsl to read.
#define NORMAL_ROUGHNESS
#define fs_main prepass_fs_main
#include "mesh.hlsl"
#undef fs_main

cbuffer MeshBlendDraw : register(b3, space3) {
    uint4 blend_slot; // the draw's slot, in x
};

float4 fs_main(VertexOutput input, bool front : SV_IsFrontFace) : SV_Target0 {
    // The prepass's stage discards where the surface is cut; its normal isn't needed.
    float4 unused = prepass_fs_main(input, front);
    uint slot = blend_slot.x;
    return float4((float)(slot & 255u) / 255.0, (float)((slot >> 8u) & 255u) / 255.0,
                  unused.a * 0.0, 1.0);
}
