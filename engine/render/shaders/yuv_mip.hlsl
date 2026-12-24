float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

Texture2D<float4> src_tex : register(t0, space2);

cbuffer YuvMipParams : register(b0, space3) {
    uint4 dims;
    uint4 flags;
};

float3 yuv_mip_srgb_to_linear(float3 c) {
    float3 lo = c / 12.92;
    float3 hi = pow((c + 0.055) / 1.055, (float3)2.4);
    return float3(c.x <= 0.04045 ? lo.x : hi.x, c.y <= 0.04045 ? lo.y : hi.y,
                  c.z <= 0.04045 ? lo.z : hi.z);
}

float3 yuv_mip_linear_to_srgb(float3 c) {
    c = saturate(c);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(max(c, (float3)1e-7), (float3)(1.0 / 2.4)) - 0.055;
    return float3(c.x <= 0.0031308 ? lo.x : hi.x, c.y <= 0.0031308 ? lo.y : hi.y,
                  c.z <= 0.0031308 ? lo.z : hi.z);
}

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

float4 load_tap(uint x, uint y, uint mip_mode, bool input_is_raw) {
    float4 c = src_tex.Load(int3((int)x, (int)y, 0));
    if (input_is_raw) {
        if (mip_mode == 1u) {
            c.xyz = yuv_mip_srgb_to_linear(saturate(c.xyz));
        } else if (mip_mode == 2u) {
            c.xyz = saturate(c.xyz) * 2.0 - 1.0;
        }
    }
    return c;
}

float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    uint dst_x = min((uint)position.x, dims.z - 1u);
    uint dst_y = min((uint)position.y, dims.w - 1u);
    bool publish = flags.x != 0u;
    uint mip_mode = flags.y;
    bool input_is_raw = flags.z != 0u;
    bool target_is_srgb = flags.w != 0u;

    if (publish) {
        float4 c = src_tex.Load(int3((int)dst_x, (int)dst_y, 0));
        float3 rgb;
        if (input_is_raw) {
            rgb = saturate(c.xyz);
            if (target_is_srgb) {
                rgb = yuv_mip_srgb_to_linear(rgb);
            }
        } else if (mip_mode == 1u) {
            rgb = saturate(c.xyz);
            if (!target_is_srgb) {
                rgb = yuv_mip_linear_to_srgb(rgb);
            }
        } else if (mip_mode == 2u) {
            rgb = saturate(c.xyz * 0.5 + 0.5);
            if (target_is_srgb) {
                rgb = yuv_mip_srgb_to_linear(rgb);
            }
        } else {
            rgb = saturate(c.xyz);
            if (target_is_srgb) {
                rgb = yuv_mip_srgb_to_linear(rgb);
            }
        }
        return float4(rgb, saturate(c.w));
    }

    uint x0, x1, x2;
    float wx0, wx1, wx2;
    downsample_axis(dims.x, dims.z, dst_x, x0, x1, x2, wx0, wx1, wx2);

    uint y0, y1, y2;
    float wy0, wy1, wy2;
    downsample_axis(dims.y, dims.w, dst_y, y0, y1, y2, wy0, wy1, wy2);

    float4 row0 = load_tap(x0, y0, mip_mode, input_is_raw) * wx0;
    if (wx1 > 0.0) {
        row0 += load_tap(x1, y0, mip_mode, input_is_raw) * wx1;
    }
    if (wx2 > 0.0) {
        row0 += load_tap(x2, y0, mip_mode, input_is_raw) * wx2;
    }
    float4 sum = row0 * wy0;

    if (wy1 > 0.0) {
        float4 row1 = load_tap(x0, y1, mip_mode, input_is_raw) * wx0;
        if (wx1 > 0.0) {
            row1 += load_tap(x1, y1, mip_mode, input_is_raw) * wx1;
        }
        if (wx2 > 0.0) {
            row1 += load_tap(x2, y1, mip_mode, input_is_raw) * wx2;
        }
        sum += row1 * wy1;
    }

    if (wy2 > 0.0) {
        float4 row2 = load_tap(x0, y2, mip_mode, input_is_raw) * wx0;
        if (wx1 > 0.0) {
            row2 += load_tap(x1, y2, mip_mode, input_is_raw) * wx1;
        }
        if (wx2 > 0.0) {
            row2 += load_tap(x2, y2, mip_mode, input_is_raw) * wx2;
        }
        sum += row2 * wy2;
    }

    if (mip_mode == 2u) {
        float len_sq = dot(sum.xyz, sum.xyz);
        if (len_sq > 1e-12) {
            sum.xyz = sum.xyz * rsqrt(len_sq);
        } else {
            sum.xyz = float3(0.0, 0.0, 1.0);
        }
        return float4(sum.xyz, saturate(sum.w));
    }

    return saturate(sum);
}
