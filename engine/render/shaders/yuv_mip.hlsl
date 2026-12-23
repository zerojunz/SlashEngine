float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

Texture2D<float4> src_tex : register(t0, space2);

cbuffer YuvMipParams : register(b0, space3) {
    uint4 dims;
    uint4 flags;
};

void downsample_axis(uint src_len, uint dst_len, uint dst_i, out uint idx0, out uint idx1,
                     out uint idx2, out float w0, out float w1, out float w2) {
    if (src_len == 1u || dst_len == src_len) {
        idx0 = dst_i;
        idx1 = dst_i;
        idx2 = dst_i;
        w0 = 1.0;
        w1 = 0.0;
        w2 = 0.0;
    } else if ((src_len & 1u) == 0u) {
        uint base = dst_i * 2u;
        idx0 = base;
        idx1 = base + 1u;
        idx2 = base + 1u;
        w0 = 0.5;
        w1 = 0.5;
        w2 = 0.0;
    } else {
        float k = (float)dst_len;
        float denom = (float)src_len;
        float i = (float)dst_i;
        uint base = dst_i * 2u;
        idx0 = base;
        idx1 = base + 1u;
        idx2 = base + 2u;
        w0 = (k - i) / denom;
        w1 = k / denom;
        w2 = (i + 1.0) / denom;
    }
}

float4 load_tap(uint x, uint y, bool normal_mode) {
    float4 c = src_tex.Load(int3((int)x, (int)y, 0));
    if (normal_mode) {
        c.xyz = c.xyz * 2.0 - 1.0;
    }
    return c;
}

float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    uint dst_x = min((uint)position.x, dims.z - 1u);
    uint dst_y = min((uint)position.y, dims.w - 1u);
    bool normal_mode = flags.x != 0u;

    uint x0, x1, x2;
    float wx0, wx1, wx2;
    downsample_axis(dims.x, dims.z, dst_x, x0, x1, x2, wx0, wx1, wx2);

    uint y0, y1, y2;
    float wy0, wy1, wy2;
    downsample_axis(dims.y, dims.w, dst_y, y0, y1, y2, wy0, wy1, wy2);

    float4 row0 = load_tap(x0, y0, normal_mode) * wx0;
    if (wx1 > 0.0) {
        row0 += load_tap(x1, y0, normal_mode) * wx1;
    }
    if (wx2 > 0.0) {
        row0 += load_tap(x2, y0, normal_mode) * wx2;
    }
    float4 sum = row0 * wy0;

    if (wy1 > 0.0) {
        float4 row1 = load_tap(x0, y1, normal_mode) * wx0;
        if (wx1 > 0.0) {
            row1 += load_tap(x1, y1, normal_mode) * wx1;
        }
        if (wx2 > 0.0) {
            row1 += load_tap(x2, y1, normal_mode) * wx2;
        }
        sum += row1 * wy1;
    }

    if (wy2 > 0.0) {
        float4 row2 = load_tap(x0, y2, normal_mode) * wx0;
        if (wx1 > 0.0) {
            row2 += load_tap(x1, y2, normal_mode) * wx1;
        }
        if (wx2 > 0.0) {
            row2 += load_tap(x2, y2, normal_mode) * wx2;
        }
        sum += row2 * wy2;
    }

    if (normal_mode) {
        float len_sq = dot(sum.xyz, sum.xyz);
        if (len_sq > 1e-12) {
            sum.xyz = sum.xyz * rsqrt(len_sq);
        } else {
            sum.xyz = float3(0.0, 0.0, 1.0);
        }
        sum.xyz = sum.xyz * 0.5 + 0.5;
    }

    return saturate(sum);
}
