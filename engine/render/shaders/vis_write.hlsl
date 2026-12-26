cbuffer Camera : register(b0, space1) {
    float4x4 view_projection;
    float4x4 previous_view_projection;
    float4 jitter;
};

cbuffer Instance : register(b1, space1) {
    float4x4 model;
    float4x4 normal_model;
    float4 uv1;
    float4 lightmap_uv;
    float4x4 previous_model;
};

cbuffer VisWrite : register(b2, space1) {
    uint4 vis_write_params;
};

#if defined(SLASH_MSL)
ByteAddressBuffer cluster_vertices : register(t3, space0);
ByteAddressBuffer cluster_indices : register(t4, space0);
#elif defined(SLASH_WGSL)
ByteAddressBuffer cluster_vertices : register(t0, space0);
ByteAddressBuffer cluster_indices : register(t1, space0);
#else
ByteAddressBuffer cluster_vertices : register(t0, space0);
ByteAddressBuffer cluster_indices : register(t1, space0);
#endif

struct VisWriteOutput {
    nointerpolation uint2 vis : TEXCOORD0;
    float4 position : SV_Position;
};

VisWriteOutput vs_main(uint vid : SV_VertexID) {
    uint global_idx = vis_write_params.z + vid;
    uint local_idx = global_idx - vis_write_params.y;
    uint tri_id = local_idx / 3u;
    uint vertex_index = cluster_indices.Load(global_idx * 4u);
    float3 pos = asfloat(cluster_vertices.Load3(vertex_index * 60u));
    float4 world = mul(model, float4(pos, 1.0));
    VisWriteOutput output;
    output.position = mul(view_projection, world);
    output.vis = uint2(vis_write_params.x, tri_id);
    return output;
}

uint2 fs_main(VisWriteOutput input) : SV_Target0 {
    return input.vis;
}
