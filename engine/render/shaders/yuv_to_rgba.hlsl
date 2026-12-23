float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

Texture2D<float> y_tex : register(t0, space2);
Texture2D<float> u_tex : register(t1, space2);
Texture2D<float> v_tex : register(t2, space2);
SamplerState y_sampler : register(s0, space2);
SamplerState u_sampler : register(s1, space2);
SamplerState v_sampler : register(s2, space2);

cbuffer YuvParams : register(b0, space3) {
    float4 row_r;
    float4 row_g;
    float4 row_b;
    float4 inv_size;
    float4 chroma_params;
};

float3 yuv_srgb_to_linear(float3 c) {
    float3 lo = c / 12.92;
    float3 hi = pow((c + 0.055) / 1.055, (float3)2.4);
    return float3(c.x <= 0.04045 ? lo.x : hi.x, c.y <= 0.04045 ? lo.y : hi.y,
                  c.z <= 0.04045 ? lo.z : hi.z);
}

float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    float2 luma_uv = position.xy * inv_size.xy;
    float2 chroma_pos = position.xy * chroma_params.xy;
    if (chroma_params.z > 0.5) {
        chroma_pos = floor(chroma_pos) + 0.5;
    }
    float2 chroma_uv = chroma_pos * inv_size.zw;
    float y = y_tex.SampleLevel(y_sampler, luma_uv, 0.0);
    float u = u_tex.SampleLevel(u_sampler, chroma_uv, 0.0);
    float v = v_tex.SampleLevel(v_sampler, chroma_uv, 0.0);
    float3 yuv = float3(y, u, v);
    float3 rgb = saturate(float3(dot(row_r.xyz, yuv) + row_r.w, dot(row_g.xyz, yuv) + row_g.w,
                                 dot(row_b.xyz, yuv) + row_b.w));
    if (chroma_params.w > 0.5) {
        rgb = yuv_srgb_to_linear(rgb);
    }
    return float4(rgb, 1.0);
}
