#ifdef SLASH_MSL
#define UNIFORMS register(b0)
#define GROUPS register(t1)
#define CLUSTERS register(t2)
#define SRC_INDICES register(t3)
#define HZB register(t4)
#define SCRATCH register(u5)
#define OUT_INDICES register(u6)
#else
#define UNIFORMS register(b0, space2)
#define GROUPS register(t0, space0)
#define CLUSTERS register(t1, space0)
#define SRC_INDICES register(t2, space0)
#define HZB register(t3, space0)
#define SCRATCH register(u0, space1)
#define OUT_INDICES register(u1, space1)
#endif

struct PackedPlane {
    int4 normal_q;
    uint4 offset_q;
};

cbuffer ClusterParams : UNIFORMS {
    uint4 counts;
    uint4 bases;
    float4 camera;
    float4 error_info;
    uint4 plane_info;
    float4 view_extra;
    PackedPlane planes[6];
    float4 hzb_model[4];
    float4 hzb_vp[4];
    uint4 hzb_dims;
    uint4 hzb_offsets[4];
};

ByteAddressBuffer groups : GROUPS;
ByteAddressBuffer clusters : CLUSTERS;
ByteAddressBuffer src_indices : SRC_INDICES;
ByteAddressBuffer hzb : HZB;
RWByteAddressBuffer scratch : SCRATCH;
RWByteAddressBuffer out_indices : OUT_INDICES;

uint load_group(uint word) {
    return groups.Load(word * 4u);
}

uint load_cluster(uint word) {
    return clusters.Load(word * 4u);
}

uint load_src_index(uint word) {
    return src_indices.Load(word * 4u);
}

float load_hzb(uint word) {
    return asfloat(hzb.Load(word * 4u));
}

uint load_scratch(uint word) {
    return scratch.Load(word * 4u);
}

void store_scratch(uint word, uint value) {
    scratch.Store(word * 4u, value);
}

void store_out_index(uint word, uint value) {
    out_indices.Store(word * 4u, value);
}

static const uint kGroupWords = 8u;
static const uint kClusterWords = 16u;
static const uint kArgsWords = 5u;
static const uint kInvalidOffset = 0xFFFFFFFFu;
static const float kRootError = 3.4e38;
static const float kMaxQFloat = 536870912.0;
static const uint kMaxQ = 536870912u;
static const uint kHzbMaxLevels = 16u;
static const uint kFeedbackUsed = 1u;
static const uint kFeedbackWanted = 2u;
static const uint kFeedbackPriorityShift = 2u;
static const uint kFeedbackMaxPriority = 0x3FFFFFFFu;

groupshared uint gs_cut[64];
groupshared uint gs_vis[64];

uint2 u64_add(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    uint carry = lo < a.x ? 1u : 0u;
    return uint2(lo, a.y + b.y + carry);
}

uint2 u64_neg(uint2 a) {
    return u64_add(uint2(~a.x, ~a.y), uint2(1u, 0u));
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
    uint mid = (p00 >> 16u) + (p01 & 0xFFFFu) + (p10 & 0xFFFFu);
    uint lo = (p00 & 0xFFFFu) | (mid << 16u);
    uint hi = p11 + (p01 >> 16u) + (p10 >> 16u) + (mid >> 16u);
    return uint2(lo, hi);
}

uint abs_u32(int v) {
    uint u = uint(v);
    return v < 0 ? (0u - u) : u;
}

uint2 i64_mul(int a, int b) {
    uint2 p = u64_mul(abs_u32(a), abs_u32(b));
    return ((a < 0) != (b < 0)) ? u64_neg(p) : p;
}

bool u64_ge(uint2 a, uint2 b) {
    return a.y > b.y || (a.y == b.y && a.x >= b.x);
}

bool i64_lt(uint2 a, uint2 b) {
    uint ah = a.y ^ 0x80000000u;
    uint bh = b.y ^ 0x80000000u;
    return ah < bh || (ah == bh && a.x < b.x);
}

bool is_finite_f32(float v) {
    return (asuint(v) & 0x7F800000u) != 0x7F800000u;
}

bool is_subnormal_f32(float v) {
    uint bits = asuint(v) & 0x7FFFFFFFu;
    return bits != 0u && (bits & 0x7F800000u) == 0u;
}

bool is_non_pos_or_subnormal(float v) {
    uint b = asuint(v);
    return (b & 0x7F800000u) == 0u || (b & 0x80000000u) != 0u;
}

float ftz_f32(float v) {
    return (asuint(v) & 0x7F800000u) == 0u ? 0.0 : v;
}

int quant_i32(float v, float q) {
    float s = clamp(v * q, -134217728.0, 134217728.0);
    return int(s);
}

uint hzb_level_offset(uint level) {
    return hzb_offsets[level >> 2u][level & 3u];
}

bool hzb_aabb_occluded(float3 low, float3 high) {
    uint w = hzb_dims.x;
    uint h = hzb_dims.y;
    uint levels = min(hzb_dims.z, kHzbMaxLevels);
    if (w == 0u || h == 0u || levels == 0u) {
        return false;
    }
    if (!is_finite_f32(low.x) || is_subnormal_f32(low.x) || !is_finite_f32(low.y) ||
        is_subnormal_f32(low.y) || !is_finite_f32(low.z) || is_subnormal_f32(low.z) ||
        !is_finite_f32(high.x) || is_subnormal_f32(high.x) || !is_finite_f32(high.y) ||
        is_subnormal_f32(high.y) || !is_finite_f32(high.z) || is_subnormal_f32(high.z)) {
        return false;
    }
    if (low.x > high.x || low.y > high.y || low.z > high.z) {
        return false;
    }
    [unroll] for (uint i = 0u; i < 4u; ++i) {
        float4 mc = hzb_model[i];
        float4 vc = hzb_vp[i];
        if (!is_finite_f32(mc.x) || is_subnormal_f32(mc.x) || !is_finite_f32(mc.y) ||
            is_subnormal_f32(mc.y) || !is_finite_f32(mc.z) || is_subnormal_f32(mc.z) ||
            !is_finite_f32(mc.w) || is_subnormal_f32(mc.w) || !is_finite_f32(vc.x) ||
            is_subnormal_f32(vc.x) || !is_finite_f32(vc.y) || is_subnormal_f32(vc.y) ||
            !is_finite_f32(vc.z) || is_subnormal_f32(vc.z) || !is_finite_f32(vc.w) ||
            is_subnormal_f32(vc.w)) {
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
    [unroll] for (uint corner = 0u; corner < 8u; ++corner) {
        float px = (corner & 1u) != 0u ? high.x : low.x;
        float py = (corner & 2u) != 0u ? high.y : low.y;
        float pz = (corner & 4u) != 0u ? high.z : low.z;
        float wx0 = hzb_model[0].x * px;
        float wx1 = hzb_model[1].x * py;
        float wx2 = hzb_model[2].x * pz;
        float wx3 = hzb_model[3].x;
        float wy0 = hzb_model[0].y * px;
        float wy1 = hzb_model[1].y * py;
        float wy2 = hzb_model[2].y * pz;
        float wy3 = hzb_model[3].y;
        float wz0 = hzb_model[0].z * px;
        float wz1 = hzb_model[1].z * py;
        float wz2 = hzb_model[2].z * pz;
        float wz3 = hzb_model[3].z;
        float ww0 = hzb_model[0].w * px;
        float ww1 = hzb_model[1].w * py;
        float ww2 = hzb_model[2].w * pz;
        float ww3 = hzb_model[3].w;
        float wx = wx0 + wx1 + wx2 + wx3;
        float wy = wy0 + wy1 + wy2 + wy3;
        float wz = wz0 + wz1 + wz2 + wz3;
        float ww = ww0 + ww1 + ww2 + ww3;
        float wx_abs = abs(wx0) + abs(wx1) + abs(wx2) + abs(wx3);
        float wy_abs = abs(wy0) + abs(wy1) + abs(wy2) + abs(wy3);
        float wz_abs = abs(wz0) + abs(wz1) + abs(wz2) + abs(wz3);
        float ww_abs = abs(ww0) + abs(ww1) + abs(ww2) + abs(ww3);
        if (!is_finite_f32(wx) || !is_finite_f32(wy) || !is_finite_f32(wz) || !is_finite_f32(ww) ||
            is_subnormal_f32(wx) || is_subnormal_f32(wy) || is_subnormal_f32(wz) ||
            is_subnormal_f32(ww) || !is_finite_f32(wx_abs) || !is_finite_f32(wy_abs) ||
            !is_finite_f32(wz_abs) || !is_finite_f32(ww_abs)) {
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
        if (!is_finite_f32(cx) || !is_finite_f32(cy) || !is_finite_f32(cz) || !is_finite_f32(cw) ||
            !is_finite_f32(cx_abs) || !is_finite_f32(cy_abs) || !is_finite_f32(cz_abs) ||
            !is_finite_f32(cw_abs) || !is_finite_f32(cx_prop) || !is_finite_f32(cy_prop) ||
            !is_finite_f32(cz_prop) || !is_finite_f32(cw_prop)) {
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
    for (uint step = 0u; step < kHzbMaxLevels; ++step) {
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
    float hzb_min = load_hzb(base + ty0 * mip_w + tx0);
    hzb_min = min(hzb_min, load_hzb(base + ty0 * mip_w + tx1));
    hzb_min = min(hzb_min, load_hzb(base + ty1 * mip_w + tx0));
    hzb_min = min(hzb_min, load_hzb(base + ty1 * mip_w + tx1));
    return z_max < hzb_min;
}

bool cluster_hzb_occluded(uint c) {
    uint at = c * kClusterWords;
    float cx = asfloat(load_cluster(at + 2u));
    float cy = asfloat(load_cluster(at + 3u));
    float cz = asfloat(load_cluster(at + 4u));
    float radius = max(asfloat(load_cluster(at + 5u)), 0.0);
    float3 center = float3(cx, cy, cz);
    float3 r = float3(radius, radius, radius);
    return hzb_aabb_occluded(center - r, center + r);
}

uint u32_msb(uint v) {
    uint r = 0u;
    if (v >= 0x10000u) {
        v >>= 16u;
        r += 16u;
    }
    if (v >= 0x100u) {
        v >>= 8u;
        r += 8u;
    }
    if (v >= 0x10u) {
        v >>= 4u;
        r += 4u;
    }
    if (v >= 0x4u) {
        v >>= 2u;
        r += 2u;
    }
    if (v >= 0x2u) {
        r += 1u;
    }
    return r;
}

uint isqrt_u64(uint2 n) {
    uint res = 0u;
    uint bit = 1u << 28u;
    [loop] for (uint i = 0u; i < 29u; ++i) {
        uint cand = res | bit;
        if (u64_ge(n, u64_mul(cand, cand))) {
            res = cand;
        }
        bit >>= 1u;
    }
    return res;
}

uint feedback_ratio_priority(uint num, uint den) {
    if (den == 0u) {
        return kFeedbackMaxPriority - 1u;
    }
    if (num == 0u) {
        return 1u;
    }
    uint msb_num = u32_msb(num);
    uint msb_den = u32_msb(den);
    int exponent = int(msb_num) - int(msb_den);
    uint shift_num = msb_num < 29u ? (29u - msb_num) : 0u;
    uint rshift_num = msb_num > 29u ? (msb_num - 29u) : 0u;
    uint shift_den = msb_den < 29u ? (29u - msb_den) : 0u;
    uint rshift_den = msb_den > 29u ? (msb_den - 29u) : 0u;
    uint num_n = (num << shift_num) >> rshift_num;
    uint den_n = (den << shift_den) >> rshift_den;
    if (num_n < den_n) {
        num_n <<= 1u;
        --exponent;
    }
    uint rem = num_n - den_n;
    uint frac = 0u;
    [loop] for (uint i = 0u; i < 20u; ++i) {
        rem <<= 1u;
        frac <<= 1u;
        if (rem >= den_n) {
            rem -= den_n;
            frac |= 1u;
        }
    }
    uint biased = uint(clamp(exponent + 64, 0, 1022));
    uint packed = (biased << 20u) | frac;
    return clamp(packed, 1u, kFeedbackMaxPriority - 2u);
}

uint f32_mant_u32(float v) {
    return (asuint(v) & 0x007FFFFFu) | 0x00800000u;
}

int f32_exp_i32(float v) {
    return int((asuint(v) >> 23u) & 0xFFu) - 127;
}

bool is_pos_normal_f32(float v) {
    uint b = asuint(v);
    uint e = b & 0x7F800000u;
    return (b & 0x80000000u) == 0u && e != 0u && e != 0x7F800000u;
}

uint ortho_group_feedback(float error, bool resident, float texels_per_world, float threshold,
                          float conservative_scale) {
    if (!(error < kRootError)) {
        return resident ? kFeedbackUsed
                        : (kFeedbackWanted | (kFeedbackMaxPriority << kFeedbackPriorityShift));
    }
    if (is_non_pos_or_subnormal(error)) {
        return 0u;
    }
    if (is_non_pos_or_subnormal(threshold)) {
        return resident
                   ? kFeedbackUsed
                   : (kFeedbackWanted | ((kFeedbackMaxPriority - 1u) << kFeedbackPriorityShift));
    }
    if (!is_finite_f32(threshold)) {
        return 0u;
    }
    if (!is_pos_normal_f32(texels_per_world) || !is_pos_normal_f32(conservative_scale)) {
        return resident
                   ? kFeedbackUsed
                   : (kFeedbackWanted | ((kFeedbackMaxPriority - 1u) << kFeedbackPriorityShift));
    }
    uint m_e = f32_mant_u32(error);
    uint m_s = f32_mant_u32(conservative_scale);
    uint m_k = f32_mant_u32(texels_per_world);
    uint m_t = f32_mant_u32(threshold);
    int e_sum =
        f32_exp_i32(error) + f32_exp_i32(conservative_scale) + f32_exp_i32(texels_per_world);
    int e_t = f32_exp_i32(threshold);
    if (e_sum + 2 < e_t) {
        return 0u;
    }
    uint2 p1 = u64_mul(m_e, m_s);
    uint2 lo = u64_mul(p1.x, m_k);
    uint2 hi = u64_mul(p1.y, m_k);
    uint w0 = lo.x;
    uint2 mid = u64_add(uint2(lo.y, 0u), hi);
    uint w1 = mid.x;
    uint w2 = mid.y;
    if (e_sum <= e_t) {
        uint diff = uint(e_t - e_sum);
        uint t2 = m_t >> (18u - diff);
        uint t1 = m_t << (14u + diff);
        if (w2 < t2 || (w2 == t2 && (w1 < t1 || (w1 == t1 && w0 == 0u)))) {
            return 0u;
        }
    }
    if (resident) {
        return kFeedbackUsed;
    }
    uint extra = 0u;
    uint num_n = 0u;
    if (w2 >= 128u) {
        extra = 2u;
        num_n = (w2 << 22u) | (w1 >> 10u);
    } else if (w2 >= 64u) {
        extra = 1u;
        num_n = (w2 << 23u) | (w1 >> 9u);
    } else {
        num_n = (w2 << 24u) | (w1 >> 8u);
    }
    uint den_n = m_t << 6u;
    int exp = (e_sum + int(extra)) - e_t;
    if (num_n < den_n) {
        num_n <<= 1u;
        --exp;
    }
    uint rem = num_n - den_n;
    uint frac = 0u;
    [loop] for (uint i = 0u; i < 20u; ++i) {
        rem <<= 1u;
        frac <<= 1u;
        if (rem >= den_n) {
            rem -= den_n;
            frac |= 1u;
        }
    }
    uint biased = uint(clamp(exp + 64, 0, 1022));
    uint packed = (biased << 20u) | frac;
    uint prio = clamp(packed, 1u, kFeedbackMaxPriority - 2u);
    return kFeedbackWanted | (prio << kFeedbackPriorityShift);
}

uint group_feedback(uint g) {
    uint at = g * kGroupWords;
    float cx = asfloat(load_group(at + 0u));
    float cy = asfloat(load_group(at + 1u));
    float cz = asfloat(load_group(at + 2u));
    float radius = asfloat(load_group(at + 3u));
    float error = asfloat(load_group(at + 4u));
    bool resident = (load_group(at + 5u) & 1u) != 0u;
    if ((bases.z & 16u) != 0u) {
        return resident ? kFeedbackUsed
                        : (kFeedbackWanted | (kFeedbackMaxPriority << kFeedbackPriorityShift));
    }
    if ((bases.z & 8u) != 0u) {
        return ortho_group_feedback(error, resident, error_info.x, error_info.w, error_info.y);
    }
    if (view_extra.z > 1.0) {
        radius = max(radius, 0.0) * view_extra.z;
        if (!is_finite_f32(radius)) {
            if (!(error < kRootError)) {
                return resident
                           ? kFeedbackUsed
                           : (kFeedbackWanted | (kFeedbackMaxPriority << kFeedbackPriorityShift));
            }
            if (is_non_pos_or_subnormal(error)) {
                return 0u;
            }
            return resident
                       ? kFeedbackUsed
                       : (kFeedbackWanted |
                          ((kFeedbackMaxPriority - 1u) << kFeedbackPriorityShift));
        }
    }
    if (!(error < kRootError)) {
        return resident ? kFeedbackUsed
                        : (kFeedbackWanted | (kFeedbackMaxPriority << kFeedbackPriorityShift));
    }
    if (is_non_pos_or_subnormal(error) || is_non_pos_or_subnormal(view_extra.x) ||
        is_non_pos_or_subnormal(view_extra.y)) {
        return 0u;
    }
    if (is_non_pos_or_subnormal(error_info.w)) {
        return resident
                   ? kFeedbackUsed
                   : (kFeedbackWanted | ((kFeedbackMaxPriority - 1u) << kFeedbackPriorityShift));
    }
    float err_dist = ftz_f32(error * error_info.x);
    if (err_dist <= ftz_f32(error_info.z)) {
        return 0u;
    }
    float q = camera.w;
    int ix = quant_i32(cx - camera.x, q);
    int iy = quant_i32(cy - camera.y, q);
    int iz = quant_i32(cz - camera.z, q);
    float rq_f = ftz_f32(max(radius, 0.0) * q);
    float eq_f = ftz_f32(error * error_info.y);
    if (!(rq_f <= kMaxQFloat) || !(eq_f <= kMaxQFloat)) {
        return resident
                   ? kFeedbackUsed
                   : (kFeedbackWanted | ((kFeedbackMaxPriority - 1u) << kFeedbackPriorityShift));
    }
    uint r_q = uint(rq_f);
    uint e_q = uint(eq_f);
    if (r_q > kMaxQ || e_q > kMaxQ || (r_q + e_q) > kMaxQ) {
        return resident
                   ? kFeedbackUsed
                   : (kFeedbackWanted | ((kFeedbackMaxPriority - 1u) << kFeedbackPriorityShift));
    }
    uint req_q = r_q + e_q;
    uint2 d2 =
        u64_add(u64_add(u64_mul(abs_u32(ix), abs_u32(ix)), u64_mul(abs_u32(iy), abs_u32(iy))),
                u64_mul(abs_u32(iz), abs_u32(iz)));
    uint2 req2 = u64_mul(req_q, req_q);
    if (u64_ge(d2, req2)) {
        return 0u;
    }
    if (resident) {
        return kFeedbackUsed;
    }
    uint dist_q = isqrt_u64(d2);
    uint raw_denom = dist_q > r_q ? (dist_q - r_q) : 0u;
    float near_qf = ftz_f32(max(error_info.z, 0.0) * q);
    uint near_q = near_qf <= kMaxQFloat ? uint(near_qf) : kMaxQ;
    uint denom = max(raw_denom, near_q);
    uint prio = feedback_ratio_priority(e_q, denom);
    return kFeedbackWanted | (prio << kFeedbackPriorityShift);
}

bool cluster_culled(uint c, bool cull_back_faces) {
    uint at = c * kClusterWords;
    float cx = asfloat(load_cluster(at + 2u));
    float cy = asfloat(load_cluster(at + 3u));
    float cz = asfloat(load_cluster(at + 4u));
    float radius = asfloat(load_cluster(at + 5u));
    uint plane_count = plane_info.x;
    if (plane_count > 0u && view_extra.y > 0.0) {
        float q = camera.w;
        float sx = cx * q;
        float sy = cy * q;
        float sz = cz * q;
        float rq_f = max(radius, 0.0) * q;
        bool coords_ok = (abs(sx) <= 134217728.0) && (abs(sy) <= 134217728.0) &&
                         (abs(sz) <= 134217728.0) && (rq_f <= kMaxQFloat);
        if (coords_ok) {
            int qcx = int(sx);
            int qcy = int(sy);
            int qcz = int(sz);
            uint rad_q = uint(rq_f);
            uint2 base_rad_q64 = u64_mul(rad_q, plane_info.y);
            for (uint p = 0u; p < plane_count && p < 6u; ++p) {
                int4 n = planes[p].normal_q;
                uint4 oq = planes[p].offset_q;
                uint2 dot_q64 = u64_add(u64_add(i64_mul(n.x, qcx), i64_mul(n.y, qcy)),
                                        u64_add(i64_mul(n.z, qcz), oq.xy));
                uint2 neg_thresh_q64 = u64_neg(u64_add(base_rad_q64, oq.zw));
                if (i64_lt(dot_q64, neg_thresh_q64)) {
                    return true;
                }
            }
        }
    }
    if (!cull_back_faces) {
        return false;
    }
    float cutoff = asfloat(load_cluster(at + 12u));
    float raw_ax = asfloat(load_cluster(at + 9u));
    float raw_ay = asfloat(load_cluster(at + 10u));
    float raw_az = asfloat(load_cluster(at + 11u));
    if (cutoff >= 1.0 || !is_finite_f32(cutoff) || !is_finite_f32(raw_ax) ||
        !is_finite_f32(raw_ay) || !is_finite_f32(raw_az) || abs(raw_ax) > 1.0 ||
        abs(raw_ay) > 1.0 || abs(raw_az) > 1.0) {
        return false;
    }
    float ax_p = asfloat(load_cluster(at + 6u));
    float ay_p = asfloat(load_cluster(at + 7u));
    float az_p = asfloat(load_cluster(at + 8u));
    float q = camera.w;
    float raw_fx = (ax_p - camera.x) * q;
    float raw_fy = (ay_p - camera.y) * q;
    float raw_fz = (az_p - camera.z) * q;
    bool from_ok = is_finite_f32(raw_fx) && is_finite_f32(raw_fy) && is_finite_f32(raw_fz) &&
                   (abs(raw_fx) <= 134217728.0) && (abs(raw_fy) <= 134217728.0) &&
                   (abs(raw_fz) <= 134217728.0);
    if (!from_ok) {
        return false;
    }
    int fx = int(raw_fx);
    int fy = int(raw_fy);
    int fz = int(raw_fz);
    if (fx == 0 && fy == 0 && fz == 0) {
        return false;
    }
    uint ufx = abs_u32(fx);
    uint ufy = abs_u32(fy);
    uint ufz = abs_u32(fz);
    uint m = max(ufx, max(ufy, ufz));
    uint sh = 0u;
    uint s = (m >= 0x00400000u) ? 8u : 0u;
    m >>= s;
    sh += s;
    s = (m >= 0x00040000u) ? 4u : 0u;
    m >>= s;
    sh += s;
    s = (m >= 0x00010000u) ? 2u : 0u;
    m >>= s;
    sh += s;
    s = (m >= 0x00008000u) ? 1u : 0u;
    sh += s;
    uint qfx = ufx >> sh;
    uint qfy = ufy >> sh;
    uint qfz = ufz >> sh;
    int sfx = fx < 0 ? -int(qfx) : int(qfx);
    int sfy = fy < 0 ? -int(qfy) : int(qfy);
    int sfz = fz < 0 ? -int(qfz) : int(qfz);
    int ax = int(clamp(raw_ax * 16384.0, -16384.0, 16384.0));
    int ay = int(clamp(raw_ay * 16384.0, -16384.0, 16384.0));
    int az = int(clamp(raw_az * 16384.0, -16384.0, 16384.0));
    int cut_q = int(clamp(cutoff * 16384.0, -16384.0, 16384.0));
    int cut_hi = cut_q + 1;
    if (cut_hi >= 16384) {
        return false;
    }
    uint uax = abs_u32(ax);
    uint uay = abs_u32(ay);
    uint uaz = abs_u32(az);
    uint f_err = (sh > 0u) ? 2u : 1u;
    uint d_err = (qfx + qfy + qfz) + f_err * (uax + uay + uaz + 3u);
    int d = sfx * ax + sfy * ay + sfz * az;
    int d_min = d - int(d_err);
    if (cut_hi >= 0) {
        if (d_min <= 0) {
            return false;
        }
        uint mx = qfx + f_err;
        uint my = qfy + f_err;
        uint mz = qfz + f_err;
        uint len_max_sq = mx * mx + my * my + mz * mz;
        uint pos_d = uint(d_min);
        uint pos_cut = uint(cut_hi);
        return u64_ge(u64_mul(pos_d, pos_d), u64_mul(pos_cut * pos_cut, len_max_sq));
    }
    if (d_min >= 0) {
        return true;
    }
    uint nx = qfx > f_err ? (qfx - f_err) : 0u;
    uint ny = qfy > f_err ? (qfy - f_err) : 0u;
    uint nz = qfz > f_err ? (qfz - f_err) : 0u;
    uint len_min_sq = nx * nx + ny * ny + nz * nz;
    uint neg_d = uint(-d_min);
    uint neg_cut = uint(-cut_hi);
    return u64_ge(u64_mul(neg_cut * neg_cut, len_min_sq), u64_mul(neg_d, neg_d));
}

[numthreads(64, 1, 1)] void cs_main(uint3 id
                                    : SV_DispatchThreadID, uint3 tid3
                                    : SV_GroupThreadID) {
    uint group_count = counts.x;
    uint cluster_count = counts.y;
    uint phase = counts.z;
    uint capacity = counts.w;
    uint cut_index_base = bases.x;
    uint vis_index_base = bases.y;
    bool enable_culling = (bases.z & 1u) != 0u;
    bool cull_back_faces = (bases.z & 2u) != 0u;
    bool write_cut = (bases.z & 4u) != 0u;
    bool cut_only = (bases.z & 32u) != 0u;
    uint scratch_base = bases.w;
    uint vis2_index_base = plane_info.z;
    uint hzb_mode = hzb_dims.w;

    uint cut_args_at = scratch_base;
    uint vis_args_at = scratch_base + kArgsWords;
    uint vis2_args_at = scratch_base + 2u * kArgsWords;
    uint group_fine_at = scratch_base + 3u * kArgsWords;
    uint group_feedback_at = group_fine_at + group_count;
    uint cut_counts_at = group_feedback_at + group_count;
    uint vis_counts_at = cut_counts_at + cluster_count;
    uint cut_offsets_at = vis_counts_at + cluster_count;
    uint vis_offsets_at = cut_offsets_at + cluster_count;
    uint pass2_flags_at = vis_offsets_at + cluster_count;

    if (hzb_mode == 2u) {
        if (phase == 1u) {
            uint c = id.x;
            if (c < cluster_count) {
                uint rescued = 0u;
                if (load_scratch(pass2_flags_at + c) != 0u) {
                    if (!cluster_hzb_occluded(c)) {
                        uint count = load_cluster(c * kClusterWords + 1u);
                        store_scratch(vis_counts_at + c, count);
                        rescued = count > 0u ? 1u : 0u;
                    }
                }
                store_scratch(pass2_flags_at + c, rescued);
            }
        } else if (phase == 2u) {
            uint tid = tid3.x;
            uint rescued_carry = 0u;
            uint vis_carry = 0u;
            for (uint chunk = 0u; chunk < cluster_count; chunk += 64u) {
                uint c = chunk + tid;
                bool in_chunk = c < cluster_count;
                uint safe_c = min(c, cluster_count - 1u);
                uint rc = 0u;
                uint vc = 0u;
                if (in_chunk) {
                    vc = load_scratch(vis_counts_at + safe_c);
                    rc = load_scratch(pass2_flags_at + safe_c) != 0u ? vc : 0u;
                }
                gs_cut[tid] = rc;
                gs_vis[tid] = vc;
                GroupMemoryBarrierWithGroupSync();
                [unroll] for (uint off = 1u; off < 64u; off <<= 1u) {
                    uint src = tid - min(tid, off);
                    uint pr = 0u;
                    uint pv = 0u;
                    if (tid >= off) {
                        pr = gs_cut[src];
                        pv = gs_vis[src];
                    }
                    GroupMemoryBarrierWithGroupSync();
                    gs_cut[tid] += pr;
                    gs_vis[tid] += pv;
                    GroupMemoryBarrierWithGroupSync();
                }
                if (in_chunk) {
                    store_scratch(vis_offsets_at + safe_c,
                                  vc > 0u ? (vis_carry + gs_vis[tid] - vc) : kInvalidOffset);
                }
                rescued_carry += gs_cut[63];
                vis_carry += gs_vis[63];
                GroupMemoryBarrierWithGroupSync();
            }
            if (tid == 0u) {
                uint drawn_vis = min(vis_carry, capacity);
                uint drawn_vis2 = min(rescued_carry, capacity);
                store_scratch(vis_args_at + 0u, drawn_vis);
                store_scratch(vis_args_at + 1u, drawn_vis > 0u ? 1u : 0u);
                store_scratch(vis_args_at + 2u, vis_index_base);
                store_scratch(vis_args_at + 3u, 0u);
                store_scratch(vis_args_at + 4u, 0u);
                store_scratch(vis2_args_at + 0u, drawn_vis2);
                store_scratch(vis2_args_at + 1u, drawn_vis2 > 0u ? 1u : 0u);
                store_scratch(vis2_args_at + 2u, vis2_index_base);
                store_scratch(vis2_args_at + 3u, 0u);
                store_scratch(vis2_args_at + 4u, 0u);
            }
        } else if (phase == 3u) {
            uint c = id.x;
            if (c < cluster_count) {
                uint at = c * kClusterWords;
                uint first = load_cluster(at + 0u);
                uint count = load_cluster(at + 1u);
                uint voff = load_scratch(vis_offsets_at + c);
                if (voff != kInvalidOffset && voff < capacity) {
                    uint limit = min(count, capacity - voff);
                    for (uint k = 0u; k < limit; ++k) {
                        store_out_index(vis_index_base + voff + k, load_src_index(first + k));
                    }
                }
            }
        }
        return;
    }

    if (phase == 2u) {
        uint tid = tid3.x;
        uint cut_carry = 0u;
        uint vis_carry = 0u;
        for (uint chunk = 0u; chunk < cluster_count; chunk += 64u) {
            uint c = chunk + tid;
            bool in_chunk = c < cluster_count;
            uint safe_c = min(c, cluster_count - 1u);
            uint cc = 0u;
            uint vc = 0u;
            if (in_chunk) {
                cc = load_scratch(cut_counts_at + safe_c);
                vc = load_scratch(vis_counts_at + safe_c);
            }
            gs_cut[tid] = cc;
            gs_vis[tid] = vc;
            GroupMemoryBarrierWithGroupSync();
            [unroll] for (uint off = 1u; off < 64u; off <<= 1u) {
                uint src = tid - min(tid, off);
                uint pc = 0u;
                uint pv = 0u;
                if (tid >= off) {
                    pc = gs_cut[src];
                    pv = gs_vis[src];
                }
                GroupMemoryBarrierWithGroupSync();
                gs_cut[tid] += pc;
                gs_vis[tid] += pv;
                GroupMemoryBarrierWithGroupSync();
            }
            if (in_chunk) {
                store_scratch(cut_offsets_at + safe_c,
                              cc > 0u ? (cut_carry + gs_cut[tid] - cc) : kInvalidOffset);
                store_scratch(vis_offsets_at + safe_c,
                              vc > 0u ? (vis_carry + gs_vis[tid] - vc) : kInvalidOffset);
            }
            cut_carry += gs_cut[63];
            vis_carry += gs_vis[63];
            GroupMemoryBarrierWithGroupSync();
        }
        if (tid == 0u) {
            uint drawn_cut = min(cut_carry, capacity);
            uint drawn_vis = min(vis_carry, capacity);
            store_scratch(cut_args_at + 0u, drawn_cut);
            store_scratch(cut_args_at + 1u, drawn_cut > 0u ? 1u : 0u);
            store_scratch(cut_args_at + 2u, cut_index_base);
            store_scratch(cut_args_at + 3u, 0u);
            store_scratch(cut_args_at + 4u, 0u);
            store_scratch(vis_args_at + 0u, drawn_vis);
            store_scratch(vis_args_at + 1u, drawn_vis > 0u ? 1u : 0u);
            store_scratch(vis_args_at + 2u, vis_index_base);
            store_scratch(vis_args_at + 3u, 0u);
            store_scratch(vis_args_at + 4u, 0u);
            store_scratch(vis2_args_at + 0u, 0u);
            store_scratch(vis2_args_at + 1u, 0u);
            store_scratch(vis2_args_at + 2u, vis2_index_base);
            store_scratch(vis2_args_at + 3u, 0u);
            store_scratch(vis2_args_at + 4u, 0u);
        }
    } else if (phase == 0u) {
        if (id.x < group_count) {
            uint fb = group_feedback(id.x);
            bool resident = (load_group(id.x * kGroupWords + 5u) & 1u) != 0u;
            bool effective_fine = !resident || (fb == 0u);
            store_scratch(group_fine_at + id.x, effective_fine ? 1u : 0u);
            store_scratch(group_feedback_at + id.x, fb);
        }
    } else if (phase == 1u) {
        uint c = id.x;
        if (c < cluster_count) {
            uint at = c * kClusterWords;
            uint index_count = load_cluster(at + 1u);
            int refined = asint(load_cluster(at + 13u));
            int grp = asint(load_cluster(at + 14u));
            bool coarse_enough = true;
            if (refined >= 0) {
                coarse_enough = load_scratch(group_fine_at + uint(refined)) != 0u;
            }
            bool not_fine = false;
            if (grp >= 0) {
                not_fine = load_scratch(group_fine_at + uint(grp)) == 0u;
            }
            bool in_cut = coarse_enough && not_fine && (index_count > 0u);
            bool visible = in_cut;
            if (in_cut && enable_culling) {
                visible = !cluster_culled(c, cull_back_faces);
            }
            uint pass2_flag = 0u;
            if (visible) {
                if (hzb_mode == 1u) {
                    if (cluster_hzb_occluded(c)) {
                        visible = false;
                        pass2_flag = 1u;
                    }
                }
            }
            store_scratch(cut_counts_at + c, in_cut ? index_count : 0u);
            store_scratch(vis_counts_at + c, visible ? index_count : 0u);
            store_scratch(pass2_flags_at + c, pass2_flag);
        }
    } else if (phase == 3u) {
        uint c = id.x;
        if (c < cluster_count) {
            uint at = c * kClusterWords;
            uint first = load_cluster(at + 0u);
            uint count = load_cluster(at + 1u);
            if (write_cut) {
                uint off = load_scratch(cut_offsets_at + c);
                if (off != kInvalidOffset && off < capacity) {
                    uint limit = min(count, capacity - off);
                    for (uint k = 0u; k < limit; ++k) {
                        store_out_index(cut_index_base + off + k, load_src_index(first + k));
                    }
                }
            }
            if (!cut_only) {
                uint voff = load_scratch(vis_offsets_at + c);
                if (voff != kInvalidOffset && voff < capacity) {
                    uint limit = min(count, capacity - voff);
                    for (uint k = 0u; k < limit; ++k) {
                        store_out_index(vis_index_base + voff + k, load_src_index(first + k));
                    }
                }
            }
        }
    }
}
