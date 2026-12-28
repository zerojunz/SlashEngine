cbuffer SmallView : register(b0, space3) {
    uint4 dimensions;
};

#if defined(SLASH_MSL)
ByteAddressBuffer winners : register(t1, space2);
ByteAddressBuffer counts : register(t2, space2);
#else
ByteAddressBuffer winners : register(t0, space2);
ByteAddressBuffer counts : register(t1, space2);
#endif

float4 vs_main(uint vid : SV_VertexID) : SV_Position {
    float2 uv = float2((vid << 1u) & 2u, vid & 2u);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

struct MergeOutput {
    uint2 vis : SV_Target0;
    float depth : SV_Depth;
};

MergeOutput fs_main(float4 position : SV_Position) {
    uint pixel = uint(position.y) * dimensions.x + uint(position.x);
    uint2 key = winners.Load2(pixel * 8u);
    if (key.y == 0u || key.y > 0x3f800000u) {
        discard;
    }
    uint rank = ~key.x;
    uint entry = dimensions.z == 32u ? 0u : rank >> (dimensions.z & 31u);
    uint tri = rank & dimensions.w;
    uint count = counts.Load(min(entry, dimensions.y - 1u) * 4u);
    if (entry >= dimensions.y || tri >= count) {
        discard;
    }
    MergeOutput output;
    output.vis = uint2(entry + 1u, tri);
    output.depth = asfloat(key.y);
    return output;
}
