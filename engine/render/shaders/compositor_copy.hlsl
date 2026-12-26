float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

Texture2D<float4> source_tex : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    return source_tex.Load(int3((int)position.x, (int)position.y, 0));
}
