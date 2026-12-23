#ifdef SLASH_MSL
#define UNIFORMS register(b0)
#define GROUPS register(t1)
#define CLUSTERS register(t2)
#define SRC_INDICES register(t3)
#define SCRATCH register(u4)
#define OUT_INDICES register(u5)
#else
#define UNIFORMS register(b0, space2)
#define GROUPS register(t0, space0)
#define CLUSTERS register(t1, space0)
#define SRC_INDICES register(t2, space0)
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
};

StructuredBuffer<uint> groups : GROUPS;
StructuredBuffer<uint> clusters : CLUSTERS;
StructuredBuffer<uint> src_indices : SRC_INDICES;
RWStructuredBuffer<uint> scratch : SCRATCH;
RWStructuredBuffer<uint> out_indices : OUT_INDICES;

static const uint kGroupWords = 8u;
static const uint kClusterWords = 16u;
static const uint kArgsWords = 5u;
static const uint kInvalidOffset = 0xFFFFFFFFu;
static const float kRootError = 3.4e38;
static const float kMaxQFloat = 536870912.0;
static const uint kMaxQ = 536870912u;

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

bool group_fine(uint g) {
    uint at = g * kGroupWords;
    float cx = asfloat(groups[at + 0u]);
    float cy = asfloat(groups[at + 1u]);
    float cz = asfloat(groups[at + 2u]);
    float radius = asfloat(groups[at + 3u]);
    float error = asfloat(groups[at + 4u]);
    if (!(error < kRootError)) {
        return false;
    }
    if (is_non_pos_or_subnormal(error) || is_non_pos_or_subnormal(view_extra.x) ||
        is_non_pos_or_subnormal(view_extra.y)) {
        return true;
    }
    if (is_non_pos_or_subnormal(error_info.w)) {
        return false;
    }
    float err_dist = ftz_f32(error * error_info.x);
    if (err_dist <= ftz_f32(error_info.z)) {
        return true;
    }
    float q = camera.w;
    int ix = quant_i32(cx - camera.x, q);
    int iy = quant_i32(cy - camera.y, q);
    int iz = quant_i32(cz - camera.z, q);
    float rq_f = ftz_f32(max(radius, 0.0) * q);
    float eq_f = ftz_f32(error * error_info.y);
    if (!(rq_f <= kMaxQFloat) || !(eq_f <= kMaxQFloat)) {
        return false;
    }
    uint r_q = uint(rq_f);
    uint e_q = uint(eq_f);
    if (r_q > kMaxQ || e_q > kMaxQ || (r_q + e_q) > kMaxQ) {
        return false;
    }
    uint req_q = r_q + e_q;
    uint2 d2 = u64_add(u64_add(u64_mul(abs_u32(ix), abs_u32(ix)), u64_mul(abs_u32(iy), abs_u32(iy))),
                       u64_mul(abs_u32(iz), abs_u32(iz)));
    uint2 req2 = u64_mul(req_q, req_q);
    return u64_ge(d2, req2);
}

bool cluster_culled(uint c, bool cull_back_faces) {
    uint at = c * kClusterWords;
    float cx = asfloat(clusters[at + 2u]);
    float cy = asfloat(clusters[at + 3u]);
    float cz = asfloat(clusters[at + 4u]);
    float radius = asfloat(clusters[at + 5u]);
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
    float cutoff = asfloat(clusters[at + 12u]);
    float raw_ax = asfloat(clusters[at + 9u]);
    float raw_ay = asfloat(clusters[at + 10u]);
    float raw_az = asfloat(clusters[at + 11u]);
    if (cutoff >= 1.0 || !is_finite_f32(cutoff) || !is_finite_f32(raw_ax) ||
        !is_finite_f32(raw_ay) || !is_finite_f32(raw_az) || abs(raw_ax) > 1.0 ||
        abs(raw_ay) > 1.0 || abs(raw_az) > 1.0) {
        return false;
    }
    float ax_p = asfloat(clusters[at + 6u]);
    float ay_p = asfloat(clusters[at + 7u]);
    float az_p = asfloat(clusters[at + 8u]);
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

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID,
                                     uint3 tid3 : SV_GroupThreadID) {
    uint group_count = counts.x;
    uint cluster_count = counts.y;
    uint phase = counts.z;
    uint capacity = counts.w;
    uint cut_index_base = bases.x;
    uint vis_index_base = bases.y;
    bool enable_culling = (bases.z & 1u) != 0u;
    bool cull_back_faces = (bases.z & 2u) != 0u;
    bool write_cut = (bases.z & 4u) != 0u;
    uint scratch_base = bases.w;

    uint cut_args_at = scratch_base;
    uint vis_args_at = scratch_base + kArgsWords;
    uint group_fine_at = scratch_base + 2u * kArgsWords;
    uint cut_counts_at = group_fine_at + group_count;
    uint vis_counts_at = cut_counts_at + cluster_count;
    uint cut_offsets_at = vis_counts_at + cluster_count;
    uint vis_offsets_at = cut_offsets_at + cluster_count;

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
                cc = scratch[cut_counts_at + safe_c];
                vc = scratch[vis_counts_at + safe_c];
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
                scratch[cut_offsets_at + safe_c] =
                    cc > 0u ? (cut_carry + gs_cut[tid] - cc) : kInvalidOffset;
                scratch[vis_offsets_at + safe_c] =
                    vc > 0u ? (vis_carry + gs_vis[tid] - vc) : kInvalidOffset;
            }
            cut_carry += gs_cut[63];
            vis_carry += gs_vis[63];
            GroupMemoryBarrierWithGroupSync();
        }
        if (tid == 0u) {
            uint drawn_cut = min(cut_carry, capacity);
            uint drawn_vis = min(vis_carry, capacity);
            scratch[cut_args_at + 0u] = drawn_cut;
            scratch[cut_args_at + 1u] = drawn_cut > 0u ? 1u : 0u;
            scratch[cut_args_at + 2u] = cut_index_base;
            scratch[cut_args_at + 3u] = 0u;
            scratch[cut_args_at + 4u] = 0u;
            scratch[vis_args_at + 0u] = drawn_vis;
            scratch[vis_args_at + 1u] = drawn_vis > 0u ? 1u : 0u;
            scratch[vis_args_at + 2u] = vis_index_base;
            scratch[vis_args_at + 3u] = 0u;
            scratch[vis_args_at + 4u] = 0u;
        }
    } else if (phase == 0u) {
        if (id.x < group_count) {
            scratch[group_fine_at + id.x] = group_fine(id.x) ? 1u : 0u;
        }
    } else if (phase == 1u) {
        uint c = id.x;
        if (c < cluster_count) {
            uint at = c * kClusterWords;
            uint index_count = clusters[at + 1u];
            int refined = asint(clusters[at + 13u]);
            int grp = asint(clusters[at + 14u]);
            bool coarse_enough = true;
            if (refined >= 0) {
                coarse_enough = scratch[group_fine_at + uint(refined)] != 0u;
            }
            bool not_fine = false;
            if (grp >= 0) {
                not_fine = scratch[group_fine_at + uint(grp)] == 0u;
            }
            bool in_cut = coarse_enough && not_fine && (index_count > 0u);
            bool visible = in_cut;
            if (in_cut && enable_culling) {
                visible = !cluster_culled(c, cull_back_faces);
            }
            scratch[cut_counts_at + c] = in_cut ? index_count : 0u;
            scratch[vis_counts_at + c] = visible ? index_count : 0u;
        }
    } else if (phase == 3u) {
        uint c = id.x;
        if (c < cluster_count) {
            uint at = c * kClusterWords;
            uint first = clusters[at + 0u];
            uint count = clusters[at + 1u];
            if (write_cut) {
                uint off = scratch[cut_offsets_at + c];
                if (off != kInvalidOffset && off < capacity) {
                    uint limit = min(count, capacity - off);
                    for (uint k = 0u; k < limit; ++k) {
                        out_indices[cut_index_base + off + k] = src_indices[first + k];
                    }
                }
            }
            uint voff = scratch[vis_offsets_at + c];
            if (voff != kInvalidOffset && voff < capacity) {
                uint limit = min(count, capacity - voff);
                for (uint k = 0u; k < limit; ++k) {
                    out_indices[vis_index_base + voff + k] = src_indices[first + k];
                }
            }
        }
    }
}
