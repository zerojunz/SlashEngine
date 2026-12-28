
#ifdef SLASH_MSL
#define UNIFORMS register(b0)
#define RECORDS register(t1)
#define FRAME_DATA register(t2)
#define INSTANCES register(t3)
#define HZB register(t4)
#define OUT register(u5)
#else
#define UNIFORMS register(b0, space2)
#define RECORDS register(t0, space0)
#define FRAME_DATA register(t1, space0)
#define INSTANCES register(t2, space0)
#define HZB register(t3, space0)
#define OUT register(u0, space1)
#endif

cbuffer Params : UNIFORMS {
    uint4 counts;
    uint4 offsets;
    float4 camera;
    float4 hzb_vp[4];
    uint4 hzb_dims;
    uint4 hzb_offsets[4];
};

ByteAddressBuffer records : RECORDS;
ByteAddressBuffer frame_data : FRAME_DATA;
ByteAddressBuffer instances : INSTANCES;
ByteAddressBuffer hzb : HZB;
RWByteAddressBuffer outputs : OUT;

static const uint kRecordWords = 24u;
static const uint kInstanceWords = 56u;
static const uint kPassWords = 20u;
static const uint kLodEntryWords = 3u;
static const uint kRunWords = 7u;
static const uint kArgsWords = 5u;
static const uint kPassShadow = 1u;
static const uint kRecordKeepBit = 0x80000000u;
static const uint kRecordLodMask = 0x7FFFFFFFu;
static const uint kRecordAutoLod = 0x7FFFFFFFu;
static const uint kDrawHzbEligibleBit = 0x80000000u;
static const uint kDrawLodMask = 0x7FFFFFFFu;
static const uint kMaxMeshLods = 16u;
static const uint kHzbMaxLevels = 16u;
static const float kMargin = 1.0 / 64.0;

uint load_record_uint(uint word) {
    return records.Load(word * 4u);
}

float load_record_float(uint word) {
    return asfloat(records.Load(word * 4u));
}

float3 load_record_float3(uint word) {
    return asfloat(records.Load3(word * 4u));
}

float4 load_record_float4(uint word) {
    return asfloat(records.Load4(word * 4u));
}

uint load_frame_uint(uint word) {
    return frame_data.Load(word * 4u);
}

float4 load_frame_float4(uint word) {
    return asfloat(frame_data.Load4(word * 4u));
}

float4 load_instance_float4(uint word) {
    return asfloat(instances.Load4(word * 4u));
}

float load_hzb_float(uint word) {
    return asfloat(hzb.Load(word * 4u));
}

uint hzb_level_offset(uint level) {
    return hzb_offsets[level >> 2u][level & 3u];
}

uint2 u64_add(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    uint carry = (lo < a.x) ? 1u : 0u;
    return uint2(lo, a.y + b.y + carry);
}

uint2 u64_mul(uint a, uint b) {
    uint a0 = a & 0xFFFFu;
    uint a1 = a >> 16u;
    uint b0 = b & 0xFFFFu;
    uint b1 = b >> 16u;
    uint p00 = a0 * b0;
    uint p01 = a0 * b1;
    uint p10 = a1 * b0;
    uint p11 = a1 * b1;
    uint mid = p01 + (p00 >> 16u);
    uint carry1 = (mid < p01) ? 1u : 0u;
    uint mid2 = mid + p10;
    uint carry2 = (mid2 < mid) ? 1u : 0u;
    uint lo = (mid2 << 16u) | (p00 & 0xFFFFu);
    uint hi = p11 + (mid2 >> 16u) + ((carry1 + carry2) << 16u);
    return uint2(lo, hi);
}

bool u64_gt(uint2 a, uint2 b) {
    return (a.y != b.y) ? (a.y > b.y) : (a.x > b.x);
}

uint isqrt_u64(uint2 n) {
    uint res = 0u;
    for (int bit = 31; bit >= 0; --bit) {
        uint cand = res | (1u << uint(bit));
        if (!u64_gt(u64_mul(cand, cand), n)) {
            res = cand;
        }
    }
    return res;
}

bool is_finite_f32(float x) {
    return (asuint(x) & 0x7F800000u) != 0x7F800000u;
}

bool is_subnormal_f32(float x) {
    uint bits = asuint(x) & 0x7FFFFFFFu;
    return bits != 0u && (bits & 0x7F800000u) == 0u;
}

bool hzb_aabb_occluded(float4 m0, float4 m1, float4 m2, float4 m3, float3 low, float3 high) {
    uint w = hzb_dims.x;
    uint h = hzb_dims.y;
    uint levels = min(hzb_dims.z, kHzbMaxLevels);
    if (w == 0u || h == 0u || levels == 0u) {
        return false;
    }
    if (!is_finite_f32(low.x) || is_subnormal_f32(low.x) ||
        !is_finite_f32(low.y) || is_subnormal_f32(low.y) ||
        !is_finite_f32(low.z) || is_subnormal_f32(low.z) ||
        !is_finite_f32(high.x) || is_subnormal_f32(high.x) ||
        !is_finite_f32(high.y) || is_subnormal_f32(high.y) ||
        !is_finite_f32(high.z) || is_subnormal_f32(high.z)) {
        return false;
    }
    if (low.x > high.x || low.y > high.y || low.z > high.z) {
        return false;
    }
    float4 model[4];
    model[0] = m0;
    model[1] = m1;
    model[2] = m2;
    model[3] = m3;
    [loop] for (uint i = 0u; i < 4u; ++i) {
        float4 mc = model[i];
        float4 vc = hzb_vp[i];
        if (!is_finite_f32(mc.x) || is_subnormal_f32(mc.x) ||
            !is_finite_f32(mc.y) || is_subnormal_f32(mc.y) ||
            !is_finite_f32(mc.z) || is_subnormal_f32(mc.z) ||
            !is_finite_f32(mc.w) || is_subnormal_f32(mc.w) ||
            !is_finite_f32(vc.x) || is_subnormal_f32(vc.x) ||
            !is_finite_f32(vc.y) || is_subnormal_f32(vc.y) ||
            !is_finite_f32(vc.z) || is_subnormal_f32(vc.z) ||
            !is_finite_f32(vc.w) || is_subnormal_f32(vc.w)) {
            return false;
        }
    }
    float k_dot_err = 4.0 * 1.1920929e-7;
    float k_flt_min = 1.17549435e-38;
    float k_min_cw_lo = 1e-30;
    float k_max_cw_hi = 1e30;
    float min_u = 1.0;
    float max_u = 0.0;
    float min_v = 1.0;
    float max_v = 0.0;
    float z_max = 0.0;
    bool first = true;
    [loop] for (uint corner = 0u; corner < 8u; ++corner) {
        float px = (corner & 1u) != 0u ? high.x : low.x;
        float py = (corner & 2u) != 0u ? high.y : low.y;
        float pz = (corner & 4u) != 0u ? high.z : low.z;
        float wx0 = m0.x * px;
        float wx1 = m1.x * py;
        float wx2 = m2.x * pz;
        float wx3 = m3.x;
        float wy0 = m0.y * px;
        float wy1 = m1.y * py;
        float wy2 = m2.y * pz;
        float wy3 = m3.y;
        float wz0 = m0.z * px;
        float wz1 = m1.z * py;
        float wz2 = m2.z * pz;
        float wz3 = m3.z;
        float ww0 = m0.w * px;
        float ww1 = m1.w * py;
        float ww2 = m2.w * pz;
        float ww3 = m3.w;
        float wx = wx0 + wx1 + wx2 + wx3;
        float wy = wy0 + wy1 + wy2 + wy3;
        float wz = wz0 + wz1 + wz2 + wz3;
        float ww = ww0 + ww1 + ww2 + ww3;
        float wx_abs = abs(wx0) + abs(wx1) + abs(wx2) + abs(wx3);
        float wy_abs = abs(wy0) + abs(wy1) + abs(wy2) + abs(wy3);
        float wz_abs = abs(wz0) + abs(wz1) + abs(wz2) + abs(wz3);
        float ww_abs = abs(ww0) + abs(ww1) + abs(ww2) + abs(ww3);
        if (!is_finite_f32(wx) || !is_finite_f32(wy) || !is_finite_f32(wz) ||
            !is_finite_f32(ww) || is_subnormal_f32(wx) || is_subnormal_f32(wy) ||
            is_subnormal_f32(wz) || is_subnormal_f32(ww) || !is_finite_f32(wx_abs) ||
            !is_finite_f32(wy_abs) || !is_finite_f32(wz_abs) || !is_finite_f32(ww_abs)) {
            return false;
        }
        float wx_err = k_dot_err * wx_abs + 4.0 * k_flt_min;
        float wy_err = k_dot_err * wy_abs + 4.0 * k_flt_min;
        float wz_err = k_dot_err * wz_abs + 4.0 * k_flt_min;
        float ww_err = k_dot_err * ww_abs + 4.0 * k_flt_min;
        if (!is_finite_f32(wx_err) || !is_finite_f32(wy_err) || !is_finite_f32(wz_err) ||
            !is_finite_f32(ww_err)) {
            return false;
        }
        float cx0 = hzb_vp[0].x * wx;
        float cx1 = hzb_vp[1].x * wy;
        float cx2 = hzb_vp[2].x * wz;
        float cx3 = hzb_vp[3].x * ww;
        float cy0 = hzb_vp[0].y * wx;
        float cy1 = hzb_vp[1].y * wy;
        float cy2 = hzb_vp[2].y * wz;
        float cy3 = hzb_vp[3].y * ww;
        float cz0 = hzb_vp[0].z * wx;
        float cz1 = hzb_vp[1].z * wy;
        float cz2 = hzb_vp[2].z * wz;
        float cz3 = hzb_vp[3].z * ww;
        float cw0 = hzb_vp[0].w * wx;
        float cw1 = hzb_vp[1].w * wy;
        float cw2 = hzb_vp[2].w * wz;
        float cw3 = hzb_vp[3].w * ww;
        float cx = cx0 + cx1 + cx2 + cx3;
        float cy = cy0 + cy1 + cy2 + cy3;
        float cz = cz0 + cz1 + cz2 + cz3;
        float cw = cw0 + cw1 + cw2 + cw3;
        float cx_abs = abs(cx0) + abs(cx1) + abs(cx2) + abs(cx3);
        float cy_abs = abs(cy0) + abs(cy1) + abs(cy2) + abs(cy3);
        float cz_abs = abs(cz0) + abs(cz1) + abs(cz2) + abs(cz3);
        float cw_abs = abs(cw0) + abs(cw1) + abs(cw2) + abs(cw3);
        float cx_prop = abs(hzb_vp[0].x) * wx_err + abs(hzb_vp[1].x) * wy_err +
                        abs(hzb_vp[2].x) * wz_err + abs(hzb_vp[3].x) * ww_err;
        float cy_prop = abs(hzb_vp[0].y) * wx_err + abs(hzb_vp[1].y) * wy_err +
                        abs(hzb_vp[2].y) * wz_err + abs(hzb_vp[3].y) * ww_err;
        float cz_prop = abs(hzb_vp[0].z) * wx_err + abs(hzb_vp[1].z) * wy_err +
                        abs(hzb_vp[2].z) * wz_err + abs(hzb_vp[3].z) * ww_err;
        float cw_prop = abs(hzb_vp[0].w) * wx_err + abs(hzb_vp[1].w) * wy_err +
                        abs(hzb_vp[2].w) * wz_err + abs(hzb_vp[3].w) * ww_err;
        if (!is_finite_f32(cx) || !is_finite_f32(cy) || !is_finite_f32(cz) ||
            !is_finite_f32(cw) || !is_finite_f32(cx_abs) || !is_finite_f32(cy_abs) ||
            !is_finite_f32(cz_abs) || !is_finite_f32(cw_abs) || !is_finite_f32(cx_prop) ||
            !is_finite_f32(cy_prop) || !is_finite_f32(cz_prop) || !is_finite_f32(cw_prop)) {
            return false;
        }
        float cx_err = cx_prop * (1.0 + k_dot_err) + k_dot_err * cx_abs + 4.0 * k_flt_min;
        float cy_err = cy_prop * (1.0 + k_dot_err) + k_dot_err * cy_abs + 4.0 * k_flt_min;
        float cz_err = cz_prop * (1.0 + k_dot_err) + k_dot_err * cz_abs + 4.0 * k_flt_min;
        float cw_err = cw_prop * (1.0 + k_dot_err) + k_dot_err * cw_abs + 4.0 * k_flt_min;
        if (!is_finite_f32(cx_err) || !is_finite_f32(cy_err) || !is_finite_f32(cz_err) ||
            !is_finite_f32(cw_err)) {
            return false;
        }
        float cw_lo = cw - cw_err;
        float cw_hi = cw + cw_err;
        float cz_hi = cz + cz_err;
        if (!(cw_lo >= k_min_cw_lo) || !is_finite_f32(cw_hi) || !(cw_hi <= k_max_cw_hi) ||
            !is_finite_f32(cz_hi) || cz_hi >= cw_lo) {
            return false;
        }
        float cx_lo = cx - cx_err;
        float cx_hi = cx + cx_err;
        float cy_lo = cy - cy_err;
        float cy_hi = cy + cy_err;
        float ndc_x_lo = (cx_lo >= 0.0) ? (cx_lo / cw_hi) : (cx_lo / cw_lo);
        float ndc_x_hi = (cx_hi >= 0.0) ? (cx_hi / cw_lo) : (cx_hi / cw_hi);
        float ndc_y_lo = (cy_lo >= 0.0) ? (cy_lo / cw_hi) : (cy_lo / cw_lo);
        float ndc_y_hi = (cy_hi >= 0.0) ? (cy_hi / cw_lo) : (cy_hi / cw_hi);
        float ndc_z_raw = (cz_hi >= 0.0) ? (cz_hi / cw_lo) : (cz_hi / cw_hi);
        float ndc_z_hi = ndc_z_raw + max(1e-7, abs(ndc_z_raw) * k_dot_err);
        if (!is_finite_f32(ndc_x_lo) || !is_finite_f32(ndc_x_hi) || !is_finite_f32(ndc_y_lo) ||
            !is_finite_f32(ndc_y_hi) || !is_finite_f32(ndc_z_hi) || ndc_z_hi >= 1.0) {
            return false;
        }
        float u_lo = ndc_x_lo * 0.5 + 0.5;
        float u_hi = ndc_x_hi * 0.5 + 0.5;
        float v_lo = 0.5 - ndc_y_hi * 0.5;
        float v_hi = 0.5 - ndc_y_lo * 0.5;
        if (first) {
            min_u = u_lo;
            max_u = u_hi;
            min_v = v_lo;
            max_v = v_hi;
            z_max = ndc_z_hi;
            first = false;
        } else {
            min_u = min(min_u, u_lo);
            max_u = max(max_u, u_hi);
            min_v = min(min_v, v_lo);
            max_v = max(max_v, v_hi);
            z_max = max(z_max, ndc_z_hi);
        }
    }
    if (max_u < 0.0 || min_u > 1.0 || max_v < 0.0 || min_v > 1.0) {
        return false;
    }
    if (z_max <= 0.0 || z_max >= 1.0) {
        return false;
    }
    float fw = float(w);
    float fh = float(h);
    uint ix0 = uint(clamp(floor(min_u * fw), 0.0, fw - 1.0));
    uint ix1 = uint(clamp(floor(max_u * fw), 0.0, fw - 1.0));
    uint iy0 = uint(clamp(floor(min_v * fh), 0.0, fh - 1.0));
    uint iy1 = uint(clamp(floor(max_v * fh), 0.0, fh - 1.0));
    uint tx0 = ix0;
    uint tx1 = ix1;
    uint ty0 = iy0;
    uint ty1 = iy1;
    uint mip_w = w;
    uint mip_h = h;
    uint level = 0u;
    [loop] for (uint step = 0u; step < kHzbMaxLevels; ++step) {
        if (level + 1u >= levels || ((tx1 - tx0) <= 1u && (ty1 - ty0) <= 1u)) {
            break;
        }
        level += 1u;
        mip_w = max(1u, mip_w >> 1u);
        mip_h = max(1u, mip_h >> 1u);
        tx0 = min(tx0 >> 1u, mip_w - 1u);
        tx1 = min(tx1 >> 1u, mip_w - 1u);
        ty0 = min(ty0 >> 1u, mip_h - 1u);
        ty1 = min(ty1 >> 1u, mip_h - 1u);
    }
    uint base = hzb_level_offset(level);
    float hzb_min = load_hzb_float(base + ty0 * mip_w + tx0);
    hzb_min = min(hzb_min, load_hzb_float(base + ty0 * mip_w + tx1));
    hzb_min = min(hzb_min, load_hzb_float(base + ty1 * mip_w + tx0));
    hzb_min = min(hzb_min, load_hzb_float(base + ty1 * mip_w + tx1));
    return z_max < hzb_min;
}

float ftz_f32(float x) {
    uint bits = asuint(x);
    return ((bits & 0x7F800000u) == 0u) ? 0.0 : x;
}

int f32_exp(float x) {
    uint bits = asuint(x);
    return int((bits >> 23u) & 0xFFu) - 127;
}

float f32_mant(float x) {
    uint bits = asuint(x);
    return asfloat((bits & 0x007FFFFFu) | 0x3F800000u);
}

float pow2_f32(int exp) {
    return asfloat(uint(exp + 127) << 23u);
}

float mul_pow2(float x, int exp) {
    int e1 = clamp(exp, -126, 127);
    int e2 = exp - e1;
    float v = ftz_f32(x) * pow2_f32(e1);
    if (e2 != 0) {
        v = ftz_f32(v) * pow2_f32(clamp(e2, -126, 127));
    }
    return ftz_f32(v);
}

uint pick_lod_for_slot(uint slot, uint lod_entries_at, uint lod_offset, uint lod_count) {
    uint clamped_count = min(lod_count, kMaxMeshLods);
    if (clamped_count <= 1u) {
        return 0u;
    }
    uint record_at = slot * kRecordWords;
    uint fixed_lod = load_record_uint(record_at + 23u) & kRecordLodMask;
    if (fixed_lod != kRecordAutoLod) {
        return min(fixed_lod, clamped_count - 1u);
    }
    float lod_scale = ftz_f32(camera.w);
    if (!is_finite_f32(lod_scale) || lod_scale <= 0.0) {
        return 0u;
    }
    float raw_d0 = asfloat(load_frame_uint(lod_entries_at + (lod_offset + 1u) * kLodEntryWords + 2u));
    if (!is_finite_f32(raw_d0) || raw_d0 < 0.0) {
        return 0u;
    }
    float raw_bias = load_record_float(record_at + 22u);
    if (!is_finite_f32(raw_bias) || raw_bias < 0.0) {
        return 0u;
    }
    float bias = ftz_f32(raw_bias);
    uint max_steps = clamped_count - 1u;
    if (bias == 0.0) {
        return max_steps;
    }
    float4 m0 = load_record_float4(record_at + 0u);
    float4 m1 = load_record_float4(record_at + 4u);
    float4 m2 = load_record_float4(record_at + 8u);
    float4 m3 = load_record_float4(record_at + 12u);
    float3 low = load_record_float3(record_at + 16u);
    float3 high = load_record_float3(record_at + 19u);

    float max_s = 0.0;
    float3 c0 = abs(m0.xyz);
    float3 c1 = abs(m1.xyz);
    float3 c2 = abs(m2.xyz);
    if (!is_finite_f32(c0.x) || !is_finite_f32(c0.y) || !is_finite_f32(c0.z) ||
        !is_finite_f32(c1.x) || !is_finite_f32(c1.y) || !is_finite_f32(c1.z) ||
        !is_finite_f32(c2.x) || !is_finite_f32(c2.y) || !is_finite_f32(c2.z)) {
        return 0u;
    }
    max_s = max(max_s, ftz_f32(c0.x));
    max_s = max(max_s, ftz_f32(c0.y));
    max_s = max(max_s, ftz_f32(c0.z));
    max_s = max(max_s, ftz_f32(c1.x));
    max_s = max(max_s, ftz_f32(c1.y));
    max_s = max(max_s, ftz_f32(c1.z));
    max_s = max(max_s, ftz_f32(c2.x));
    max_s = max(max_s, ftz_f32(c2.y));
    max_s = max(max_s, ftz_f32(c2.z));
    if (max_s == 0.0) {
        return max_steps;
    }
    int scale_shift = 21 - f32_exp(max_s);
    uint qx0 = uint(mul_pow2(ftz_f32(c0.x), scale_shift));
    uint qy0 = uint(mul_pow2(ftz_f32(c0.y), scale_shift));
    uint qz0 = uint(mul_pow2(ftz_f32(c0.z), scale_shift));
    uint2 max_col2 = u64_add(u64_add(u64_mul(qx0, qx0), u64_mul(qy0, qy0)), u64_mul(qz0, qz0));
    uint qx1 = uint(mul_pow2(ftz_f32(c1.x), scale_shift));
    uint qy1 = uint(mul_pow2(ftz_f32(c1.y), scale_shift));
    uint qz1 = uint(mul_pow2(ftz_f32(c1.z), scale_shift));
    uint2 len2_1 = u64_add(u64_add(u64_mul(qx1, qx1), u64_mul(qy1, qy1)), u64_mul(qz1, qz1));
    if (u64_gt(len2_1, max_col2)) {
        max_col2 = len2_1;
    }
    uint qx2 = uint(mul_pow2(ftz_f32(c2.x), scale_shift));
    uint qy2 = uint(mul_pow2(ftz_f32(c2.y), scale_shift));
    uint qz2 = uint(mul_pow2(ftz_f32(c2.z), scale_shift));
    uint2 len2_2 = u64_add(u64_add(u64_mul(qx2, qx2), u64_mul(qy2, qy2)), u64_mul(qz2, qz2));
    if (u64_gt(len2_2, max_col2)) {
        max_col2 = len2_2;
    }
    uint scale_q = isqrt_u64(max_col2);
    if (scale_q == 0u) {
        return max_steps;
    }
    int coord_shift = 25;
    uint2 dist2_q64 = uint2(0u, 0u);
    if (offsets.w != 0u) {
        uint q_unit = 1u << 25u;
        dist2_q64 = u64_mul(q_unit, q_unit);
    } else {
        if (!is_finite_f32(m3.x) || !is_finite_f32(m3.y) || !is_finite_f32(m3.z) ||
            !is_finite_f32(camera.x) || !is_finite_f32(camera.y) || !is_finite_f32(camera.z) ||
            !is_finite_f32(low.x) || !is_finite_f32(low.y) || !is_finite_f32(low.z) ||
            !is_finite_f32(high.x) || !is_finite_f32(high.y) || !is_finite_f32(high.z)) {
            return 0u;
        }
        float3 t_rel = float3(ftz_f32(ftz_f32(m3.x) - ftz_f32(camera.x)),
                              ftz_f32(ftz_f32(m3.y) - ftz_f32(camera.y)),
                              ftz_f32(ftz_f32(m3.z) - ftz_f32(camera.z)));
        if (!is_finite_f32(t_rel.x) || !is_finite_f32(t_rel.y) || !is_finite_f32(t_rel.z)) {
            return 0u;
        }
        float fm0x = ftz_f32(m0.x);
        float fm0y = ftz_f32(m0.y);
        float fm0z = ftz_f32(m0.z);
        float fm1x = ftz_f32(m1.x);
        float fm1y = ftz_f32(m1.y);
        float fm1z = ftz_f32(m1.z);
        float fm2x = ftz_f32(m2.x);
        float fm2y = ftz_f32(m2.y);
        float fm2z = ftz_f32(m2.z);
        float flx = ftz_f32(low.x);
        float fly = ftz_f32(low.y);
        float flz = ftz_f32(low.z);
        float fhx = ftz_f32(high.x);
        float fhy = ftz_f32(high.y);
        float fhz = ftz_f32(high.z);
        float3 p0_lo = float3(ftz_f32(fm0x * flx), ftz_f32(fm0y * flx), ftz_f32(fm0z * flx));
        float3 p0_hi = float3(ftz_f32(fm0x * fhx), ftz_f32(fm0y * fhx), ftz_f32(fm0z * fhx));
        float3 p1_lo = float3(ftz_f32(fm1x * fly), ftz_f32(fm1y * fly), ftz_f32(fm1z * fly));
        float3 p1_hi = float3(ftz_f32(fm1x * fhy), ftz_f32(fm1y * fhy), ftz_f32(fm1z * fhy));
        float3 p2_lo = float3(ftz_f32(fm2x * flz), ftz_f32(fm2y * flz), ftz_f32(fm2z * flz));
        float3 p2_hi = float3(ftz_f32(fm2x * fhz), ftz_f32(fm2y * fhz), ftz_f32(fm2z * fhz));
        float3 mn0 = min(p0_lo, p0_hi);
        float3 mx0 = max(p0_lo, p0_hi);
        float3 mn1 = min(p1_lo, p1_hi);
        float3 mx1 = max(p1_lo, p1_hi);
        float3 mn2 = min(p2_lo, p2_hi);
        float3 mx2 = max(p2_lo, p2_hi);
        if (!is_finite_f32(mn0.x) || !is_finite_f32(mn0.y) || !is_finite_f32(mn0.z) ||
            !is_finite_f32(mx0.x) || !is_finite_f32(mx0.y) || !is_finite_f32(mx0.z) ||
            !is_finite_f32(mn1.x) || !is_finite_f32(mn1.y) || !is_finite_f32(mn1.z) ||
            !is_finite_f32(mx1.x) || !is_finite_f32(mx1.y) || !is_finite_f32(mx1.z) ||
            !is_finite_f32(mn2.x) || !is_finite_f32(mn2.y) || !is_finite_f32(mn2.z) ||
            !is_finite_f32(mx2.x) || !is_finite_f32(mx2.y) || !is_finite_f32(mx2.z)) {
            return 0u;
        }
        float max_c = 0.0;
        max_c = max(max_c, abs(t_rel.x));
        max_c = max(max_c, abs(t_rel.y));
        max_c = max(max_c, abs(t_rel.z));
        max_c = max(max_c, max(abs(mn0.x), abs(mx0.x)));
        max_c = max(max_c, max(abs(mn0.y), abs(mx0.y)));
        max_c = max(max_c, max(abs(mn0.z), abs(mx0.z)));
        max_c = max(max_c, max(abs(mn1.x), abs(mx1.x)));
        max_c = max(max_c, max(abs(mn1.y), abs(mx1.y)));
        max_c = max(max_c, max(abs(mn1.z), abs(mx1.z)));
        max_c = max(max_c, max(abs(mn2.x), abs(mx2.x)));
        max_c = max(max_c, max(abs(mn2.y), abs(mx2.y)));
        max_c = max(max_c, max(abs(mn2.z), abs(mx2.z)));
        if (max_c > 0.0) {
            coord_shift = 25 - f32_exp(max_c);
            int qtx = int(mul_pow2(t_rel.x, coord_shift));
            int wmin_x = qtx + int(mul_pow2(mn0.x, coord_shift)) +
                         int(mul_pow2(mn1.x, coord_shift)) + int(mul_pow2(mn2.x, coord_shift));
            int wmax_x = qtx + int(mul_pow2(mx0.x, coord_shift)) +
                         int(mul_pow2(mx1.x, coord_shift)) + int(mul_pow2(mx2.x, coord_shift));
            uint dx = (wmin_x > 0) ? uint(wmin_x) : ((wmax_x < 0) ? uint(-wmax_x) : 0u);
            int qty = int(mul_pow2(t_rel.y, coord_shift));
            int wmin_y = qty + int(mul_pow2(mn0.y, coord_shift)) +
                         int(mul_pow2(mn1.y, coord_shift)) + int(mul_pow2(mn2.y, coord_shift));
            int wmax_y = qty + int(mul_pow2(mx0.y, coord_shift)) +
                         int(mul_pow2(mx1.y, coord_shift)) + int(mul_pow2(mx2.y, coord_shift));
            uint dy = (wmin_y > 0) ? uint(wmin_y) : ((wmax_y < 0) ? uint(-wmax_y) : 0u);
            int qtz = int(mul_pow2(t_rel.z, coord_shift));
            int wmin_z = qtz + int(mul_pow2(mn0.z, coord_shift)) +
                         int(mul_pow2(mn1.z, coord_shift)) + int(mul_pow2(mn2.z, coord_shift));
            int wmax_z = qtz + int(mul_pow2(mx0.z, coord_shift)) +
                         int(mul_pow2(mx1.z, coord_shift)) + int(mul_pow2(mx2.z, coord_shift));
            uint dz = (wmin_z > 0) ? uint(wmin_z) : ((wmax_z < 0) ? uint(-wmax_z) : 0u);
            dist2_q64 = u64_add(u64_add(u64_mul(dx, dx), u64_mul(dy, dy)), u64_mul(dz, dz));
        }
    }
    bool dist_zero = (dist2_q64.x == 0u && dist2_q64.y == 0u);
    float scale_qf = float(scale_q);
    float mb = f32_mant(bias);
    int eb = f32_exp(bias);
    float mc = f32_mant(lod_scale);
    int ec = f32_exp(lod_scale);
    float ms = f32_mant(scale_qf);
    int es = f32_exp(scale_qf);
    uint current = 0u;
    for (uint i = 0u; i < max_steps; ++i) {
        uint entry_at = lod_entries_at + (lod_offset + i + 1u) * kLodEntryWords;
        float raw_d = asfloat(load_frame_uint(entry_at + 2u));
        if (!is_finite_f32(raw_d) || raw_d < 0.0) {
            return 0u;
        }
        float di = ftz_f32(raw_d);
        if (di == 0.0) {
            current = i + 1u;
            continue;
        }
        if (dist_zero) {
            break;
        }
        float ma = f32_mant(di);
        int ea = f32_exp(di);
        float mant = ftz_f32(ftz_f32(ftz_f32(ma * mb) * mc) * ms);
        int exp_total = ea + eb + ec + es + coord_shift - scale_shift;
        if (exp_total >= 30) {
            break;
        }
        if (exp_total >= -4) {
            float lhs_f = mant * pow2_f32(exp_total);
            if (lhs_f >= 4294967296.0) {
                break;
            }
            uint lhs_q = uint(lhs_f);
            if (u64_gt(u64_mul(lhs_q, lhs_q), dist2_q64)) {
                break;
            }
        }
        current = i + 1u;
    }
    return current;
}

bool in_pass(uint pass_idx, uint slot) {
    uint record_at = slot * kRecordWords;
    uint pass_at = pass_idx * kPassWords;
    float3 low = load_record_float3(record_at + 16u);
    float3 high = load_record_float3(record_at + 19u);
    bool keep_flag = (load_record_uint(record_at + 23u) & kRecordKeepBit) != 0u;
    bool shown = keep_flag || low.x > high.x || low.y > high.y || low.z > high.z;
    bool shadow = (load_frame_uint(pass_at + 16u) & kPassShadow) != 0u;
    float4 m0 = load_record_float4(record_at + 0u);
    float4 m1 = load_record_float4(record_at + 4u);
    float4 m2 = load_record_float4(record_at + 8u);
    float4 m3 = load_record_float4(record_at + 12u);
    float4 vp0 = load_frame_float4(pass_at + 0u);
    float4 vp1 = load_frame_float4(pass_at + 4u);
    float4 vp2 = load_frame_float4(pass_at + 8u);
    float4 vp3 = load_frame_float4(pass_at + 12u);
    float4 c0 = vp0 * m0.x + vp1 * m0.y + vp2 * m0.z + vp3 * m0.w;
    float4 c1 = vp0 * m1.x + vp1 * m1.y + vp2 * m1.z + vp3 * m1.w;
    float4 c2 = vp0 * m2.x + vp1 * m2.y + vp2 * m2.z + vp3 * m2.w;
    float4 c3 = vp0 * m3.x + vp1 * m3.y + vp2 * m3.z + vp3 * m3.w;
    bool left = true;
    bool right = true;
    bool down = true;
    bool up = true;
    bool near_edge = true;
    bool far_edge = true;
    [unroll] for (uint corner = 0u; corner < 8u; ++corner) {
        float x = (corner & 1u) != 0u ? high.x : low.x;
        float y = (corner & 2u) != 0u ? high.y : low.y;
        float z = (corner & 4u) != 0u ? high.z : low.z;
        float4 c = c0 * x + c1 * y + c2 * z + c3;
        float margin = shadow ? 0.0 : kMargin * abs(c.w);
        left = left && c.x < -c.w - margin;
        right = right && c.x > c.w + margin;
        down = down && c.y < -c.w - margin;
        up = up && c.y > c.w + margin;
        near_edge = near_edge && (!shadow && c.z > c.w + margin);
        far_edge = far_edge && c.z < -margin;
    }
    return shown || !(left || right || down || up || near_edge || far_edge);
}

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID) {
    uint draws = counts.x;
    uint runs = counts.y;
    uint passes = counts.z;
    uint step = counts.w;
    uint lod_entries = offsets.x;
    uint total_args = offsets.y;
    uint camera_runs = offsets.z;
    uint lod_entries_at = passes * kPassWords;
    uint runs_at = lod_entries_at + lod_entries * kLodEntryWords;
    uint active_slots_at = runs_at + runs * kRunWords;
    uint draw_lod_meta_at = active_slots_at + draws;
    uint flags_at = total_args * kArgsWords;
    uint picked_at = flags_at + passes * draws;
    uint pass2_flags_at = picked_at + draws;
    if (step == 0u) {
        uint draw = id.x;
        uint pass_idx = id.y;
        if (draw < draws && pass_idx < passes) {
            uint slot = load_frame_uint(active_slots_at + draw);
            bool vis = in_pass(pass_idx, slot);
            if (pass_idx == 0u) {
                uint meta_at = draw_lod_meta_at + draw * 2u;
                uint lod_offset = load_frame_uint(meta_at);
                uint meta_word1 = load_frame_uint(meta_at + 1u);
                uint lod_count = meta_word1 & kDrawLodMask;
                bool hzb_eligible = (meta_word1 & kDrawHzbEligibleBit) != 0u;
                uint picked = pick_lod_for_slot(slot, lod_entries_at, lod_offset, lod_count);
                outputs.Store((picked_at + draw) * 4u, picked);
                uint pass2_flag = 0u;
                if (vis && hzb_dims.w == 1u && hzb_eligible) {
                    uint record_at = slot * kRecordWords;
                    bool rec_keep = (load_record_uint(record_at + 23u) & kRecordKeepBit) != 0u;
                    if (!rec_keep) {
                        uint inst_at = slot * kInstanceWords + 40u;
                        float4 pm0 = load_instance_float4(inst_at + 0u);
                        float4 pm1 = load_instance_float4(inst_at + 4u);
                        float4 pm2 = load_instance_float4(inst_at + 8u);
                        float4 pm3 = load_instance_float4(inst_at + 12u);
                        float3 low = load_record_float3(record_at + 16u);
                        float3 high = load_record_float3(record_at + 19u);
                        if (hzb_aabb_occluded(pm0, pm1, pm2, pm3, low, high)) {
                            vis = false;
                            pass2_flag = 1u;
                        }
                    }
                }
                outputs.Store((pass2_flags_at + draw) * 4u, pass2_flag);
            }
            outputs.Store((flags_at + pass_idx * draws + draw) * 4u, vis ? 1u : 0u);
        }
        return;
    }
    if (step == 2u) {
        uint draw = id.x;
        if (draw < draws && hzb_dims.w == 2u &&
            outputs.Load((pass2_flags_at + draw) * 4u) != 0u) {
            uint slot = load_frame_uint(active_slots_at + draw);
            uint record_at = slot * kRecordWords;
            float4 m0 = load_record_float4(record_at + 0u);
            float4 m1 = load_record_float4(record_at + 4u);
            float4 m2 = load_record_float4(record_at + 8u);
            float4 m3 = load_record_float4(record_at + 12u);
            float3 low = load_record_float3(record_at + 16u);
            float3 high = load_record_float3(record_at + 19u);
            if (!hzb_aabb_occluded(m0, m1, m2, m3, low, high)) {
                outputs.Store((flags_at + draw) * 4u, 1u);
                outputs.Store((pass2_flags_at + draw) * 4u, 0u);
            }
        }
        return;
    }
    uint run = id.x;
    uint run_limit = (step == 3u) ? min(camera_runs, runs) : runs;
    if (run >= run_limit) {
        return;
    }
    uint order_at = draw_lod_meta_at + draws * 2u;
    uint list_at = pass2_flags_at + draws;
    uint run_at = runs_at + run * kRunWords;
    uint first = load_frame_uint(run_at);
    uint count = load_frame_uint(run_at + 1u);
    uint pass_idx = load_frame_uint(run_at + 2u);
    if (step == 3u && pass_idx != 0u) {
        return;
    }
    uint lod_offset = load_frame_uint(run_at + 3u);
    uint lod_count = load_frame_uint(run_at + 4u);
    uint arg_offset = load_frame_uint(run_at + 5u);
    uint list_offset = load_frame_uint(run_at + 6u);
    uint pass_flags_at = flags_at + pass_idx * draws;
    for (uint l = 0u; l < lod_count; ++l) {
        uint shown = 0u;
        uint lod_list_base = list_at + list_offset + l * count;
        for (uint i = 0u; i < count; ++i) {
            uint draw = load_frame_uint(order_at + first + i);
            uint flag = outputs.Load((pass_flags_at + draw) * 4u);
            if (flag != 0u && outputs.Load((picked_at + draw) * 4u) == l) {
                uint slot = load_frame_uint(active_slots_at + draw);
                outputs.Store((lod_list_base + shown) * 4u, slot);
                ++shown;
            }
        }
        uint entry_at = lod_entries_at + (lod_offset + l) * kLodEntryWords;
        uint out_at = (arg_offset + l) * kArgsWords;
        outputs.Store(out_at * 4u, load_frame_uint(entry_at + 1u));
        outputs.Store((out_at + 1u) * 4u, shown);
        outputs.Store((out_at + 2u) * 4u, load_frame_uint(entry_at + 0u));
        outputs.Store((out_at + 3u) * 4u, 0u);
        outputs.Store((out_at + 4u) * 4u, 0u);
    }
}
