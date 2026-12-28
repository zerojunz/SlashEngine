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
#ifdef SMALL_TRIANGLE_VISIBILITY
    uint4 small_params;
#endif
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

#ifdef SMALL_TRIANGLE_VISIBILITY
#ifdef SLASH_MSL
ByteAddressBuffer classification : register(t5, space0);
#else
ByteAddressBuffer classification : register(t2, space0);
#endif
ByteAddressBuffer winners : register(t0, space2);
#endif

struct VisWriteOutput {
#ifdef SMALL_TRIANGLE_VISIBILITY
    nointerpolation uint4 vis : TEXCOORD0;
#else
    nointerpolation uint2 vis : TEXCOORD0;
#endif
    float4 position : SV_Position;
};

VisWriteOutput vs_main(uint vid : SV_VertexID) {
    uint global_idx = vis_write_params.z + vid;
    uint local_idx = global_idx - vis_write_params.y;
    uint tri_id = local_idx / 3u;
#ifdef SMALL_TRIANGLE_VISIBILITY
    if (classification.Load((small_params.x + tri_id) * 4u) != 0u) {
        VisWriteOutput skipped;
        skipped.position = float4(0.0, 0.0, -1.0, 1.0);
        skipped.vis = uint4(0u, 0u, 0u, 0u);
        return skipped;
    }
#endif
    uint vertex_index = cluster_indices.Load(global_idx * 4u);
    float3 pos = asfloat(cluster_vertices.Load3(vertex_index * 60u));
    float4 world = mul(model, float4(pos, 1.0));
    VisWriteOutput output;
    output.position = mul(view_projection, world);
#ifdef SMALL_TRIANGLE_VISIBILITY
    output.vis = uint4(vis_write_params.x, tri_id, small_params.y | tri_id, small_params.z);
#else
    output.vis = uint2(vis_write_params.x, tri_id);
#endif
    return output;
}

uint2 fs_main(VisWriteOutput input) : SV_Target0 {
#ifdef SMALL_TRIANGLE_VISIBILITY
    uint pixel = uint(input.position.y) * input.vis.w + uint(input.position.x);
    uint2 key = winners.Load2(pixel * 8u);
    if (key.y != 0u && key.y == asuint(input.position.z) && (~key.x) < input.vis.z) {
        discard;
    }
    return input.vis.xy;
#else
    return input.vis;
#endif
}
