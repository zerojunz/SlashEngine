
#ifdef SLASH_MSL
#define UNIFORMS register(b0)
#define RECORDS register(t1)
#define FRAME_DATA register(t2)
#define OUT register(u3)
#else
#define UNIFORMS register(b0, space2)
#define RECORDS register(t0, space0)
#define FRAME_DATA register(t1, space0)
#define OUT register(u0, space1)
#endif

cbuffer Params : UNIFORMS {
    uint4 counts;
    uint4 offsets;
    float4 camera;
};

ByteAddressBuffer records : RECORDS;
ByteAddressBuffer frame_data : FRAME_DATA;
RWByteAddressBuffer outputs : OUT;

static const uint kRecordWords = 24u;
static const uint kPassWords = 20u;
static const uint kLodEntryWords = 3u;
static const uint kRunWords = 7u;
static const uint kArgsWords = 5u;
static const uint kPassShadow = 1u;
static const uint kRecordKeepBit = 0x80000000u;
static const uint kRecordLodMask = 0x7FFFFFFFu;
static const uint kRecordAutoLod = 0x7FFFFFFFu;
static const uint kMaxMeshLods = 16u;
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
    uint lod_entries = offsets.x;
    uint total_args = offsets.y;
    uint lod_entries_at = passes * kPassWords;
    uint runs_at = lod_entries_at + lod_entries * kLodEntryWords;
    uint active_slots_at = runs_at + runs * kRunWords;
    uint draw_lod_meta_at = active_slots_at + draws;
    uint flags_at = total_args * kArgsWords;
    uint picked_at = flags_at + passes * draws;
    if (counts.w == 0u) {
        uint draw = id.x;
        uint pass_idx = id.y;
        if (draw < draws && pass_idx < passes) {
            uint slot = load_frame_uint(active_slots_at + draw);
            outputs.Store((flags_at + pass_idx * draws + draw) * 4u,
                          in_pass(pass_idx, slot) ? 1u : 0u);
            if (pass_idx == 0u) {
                uint meta_at = draw_lod_meta_at + draw * 2u;
                uint lod_offset = load_frame_uint(meta_at);
                uint lod_count = load_frame_uint(meta_at + 1u);
                uint picked = pick_lod_for_slot(slot, lod_entries_at, lod_offset, lod_count);
                outputs.Store((picked_at + draw) * 4u, picked);
            }
        }
        return;
    }
    uint run = id.x;
    if (run >= runs) {
        return;
    }
    uint order_at = draw_lod_meta_at + draws * 2u;
    uint list_at = picked_at + draws;
    uint run_at = runs_at + run * kRunWords;
    uint first = load_frame_uint(run_at);
    uint count = load_frame_uint(run_at + 1u);
    uint pass_idx = load_frame_uint(run_at + 2u);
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
