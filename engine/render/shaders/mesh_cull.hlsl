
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
};

ByteAddressBuffer records : RECORDS;
ByteAddressBuffer frame_data : FRAME_DATA;
RWByteAddressBuffer outputs : OUT;

static const uint kRecordWords = 24u;
static const uint kPassWords = 20u;
static const uint kRunWords = 3u;
static const uint kArgsWords = 5u;
static const uint kPassShadow = 1u;
static const float kMargin = 1.0 / 64.0;

uint load_record_uint(uint word) {
    return records.Load(word * 4u);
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

bool in_pass(uint pass_idx, uint slot) {
    uint record_at = slot * kRecordWords;
    uint pass_at = pass_idx * kPassWords;
    float3 low = load_record_float3(record_at + 16u);
    float3 high = load_record_float3(record_at + 19u);
    bool shown = low.x > high.x || low.y > high.y || low.z > high.z;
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
    uint runs_at = passes * kPassWords;
    uint active_slots_at = runs_at + runs * kRunWords;
    uint flags_at = runs * kArgsWords;
    if (counts.w == 0u) {
        uint draw = id.x;
        uint pass_idx = id.y;
        if (draw < draws && pass_idx < passes) {
            uint slot = load_frame_uint(active_slots_at + draw);
            outputs.Store((flags_at + pass_idx * draws + draw) * 4u,
                          in_pass(pass_idx, slot) ? 1u : 0u);
        }
        return;
    }
    uint run = id.x;
    if (run >= runs) {
        return;
    }
    uint order_at = active_slots_at + draws;
    uint list_at = flags_at + passes * draws;
    uint run_at = runs_at + run * kRunWords;
    uint first = load_frame_uint(run_at);
    uint count = load_frame_uint(run_at + 1u);
    uint pass_idx = load_frame_uint(run_at + 2u);
    uint out_at = run * kArgsWords;
    if (count == 0u) {
        outputs.Store(out_at * 4u, 0u);
        outputs.Store((out_at + 1u) * 4u, 0u);
        outputs.Store((out_at + 2u) * 4u, 0u);
        outputs.Store((out_at + 3u) * 4u, 0u);
        outputs.Store((out_at + 4u) * 4u, 0u);
        return;
    }
    uint pass_flags_at = flags_at + pass_idx * draws;
    uint shown = 0u;
    for (uint i = 0u; i < count; ++i) {
        uint draw = load_frame_uint(order_at + first + i);
        uint flag = outputs.Load((pass_flags_at + draw) * 4u);
        if (flag != 0u) {
            uint slot = load_frame_uint(active_slots_at + draw);
            outputs.Store((list_at + first + shown) * 4u, slot);
        }
        shown += flag;
    }
    uint lead_draw = load_frame_uint(order_at + first);
    uint lead_slot = load_frame_uint(active_slots_at + lead_draw);
    uint lead = lead_slot * kRecordWords;
    outputs.Store(out_at * 4u, load_record_uint(lead + 23u));
    outputs.Store((out_at + 1u) * 4u, shown);
    outputs.Store((out_at + 2u) * 4u, load_record_uint(lead + 22u));
    outputs.Store((out_at + 3u) * 4u, 0u);
    outputs.Store((out_at + 4u) * 4u, 0u);
}
