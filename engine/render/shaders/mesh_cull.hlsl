
#ifdef SLASH_MSL
#define UNIFORMS register(b0)
#define RECORDS register(t1)
#define OUT register(u2)
#else
#define UNIFORMS register(b0, space2)
#define RECORDS register(t0, space0)
#define OUT register(u0, space1)
#endif

cbuffer Params : UNIFORMS {
    uint4 counts;
};

StructuredBuffer<uint> records : RECORDS;
RWStructuredBuffer<uint> outputs : OUT;

static const uint kRecordWords = 24u;
static const uint kArgsWords = 5u;
static const float kMargin = 1.0 / 64.0;

float word(uint at) {
    return asfloat(records[at]);
}

bool in_view(uint draw) {
    uint at = draw * kRecordWords;
    float3 low = float3(word(at + 16u), word(at + 17u), word(at + 18u));
    float3 high = float3(word(at + 19u), word(at + 20u), word(at + 21u));
    bool shown = low.x > high.x || low.y > high.y || low.z > high.z;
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
        float4 c;
        c.x = word(at + 0u) * x + word(at + 4u) * y + word(at + 8u) * z + word(at + 12u);
        c.y = word(at + 1u) * x + word(at + 5u) * y + word(at + 9u) * z + word(at + 13u);
        c.z = word(at + 2u) * x + word(at + 6u) * y + word(at + 10u) * z + word(at + 14u);
        c.w = word(at + 3u) * x + word(at + 7u) * y + word(at + 11u) * z + word(at + 15u);
        float margin = kMargin * abs(c.w);
        left = left && c.x < -c.w - margin;
        right = right && c.x > c.w + margin;
        down = down && c.y < -c.w - margin;
        up = up && c.y > c.w + margin;
        near_edge = near_edge && c.z > c.w + margin;
        far_edge = far_edge && c.z < -margin;
    }
    return shown || !(left || right || down || up || near_edge || far_edge);
}

[numthreads(64, 1, 1)] void cs_main(uint3 id : SV_DispatchThreadID) {
    uint draws = counts.x;
    uint runs = counts.y;
    uint flags = runs * kArgsWords;
    if (counts.w == 0u) {
        if (id.x < draws) {
            outputs[flags + id.x] = in_view(id.x) ? 1u : 0u;
        }
        return;
    }
    uint run = id.x;
    if (run >= runs) {
        return;
    }
    uint runs_at = draws * kRecordWords;
    uint order_at = runs_at + runs * 2u;
    uint list = flags + draws;
    uint first = records[runs_at + run * 2u];
    uint count = records[runs_at + run * 2u + 1u];
    uint shown = 0u;
    for (uint i = 0u; i < count; ++i) {
        uint draw = records[order_at + first + i];
        uint flag = outputs[flags + draw];
        if (flag != 0u) {
            outputs[list + first + shown] = draw;
        }
        shown += flag;
    }
    uint lead = records[order_at + first] * kRecordWords;
    uint out_at = run * kArgsWords;
    outputs[out_at] = records[lead + 23u];
    outputs[out_at + 1u] = shown;
    outputs[out_at + 2u] = records[lead + 22u];
    outputs[out_at + 3u] = 0u;
    outputs[out_at + 4u] = 0u;
}
