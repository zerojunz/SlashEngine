#ifdef SLASH_MSL
#define UNIFORMS register(b0)
#define HZB_OUT register(u1)
#else
#define UNIFORMS register(b0, space2)
#define HZB_OUT register(u0, space1)
#endif

Texture2D<float4> depth_tex : register(t0, space0);
SamplerState depth_sampler : register(s0, space0);

cbuffer HzbParams : UNIFORMS {
    uint4 dims;
    uint4 offsets;
};

RWByteAddressBuffer hzb_out : HZB_OUT;

static const uint kHzbOddWidth = 1u;
static const uint kHzbOddHeight = 2u;

float sanitize_hzb_depth(float d) {
    return ((asuint(d) & 0x7f800000u) == 0x7f800000u) ? 0.0 : d;
}

float read_hzb(uint offset, uint w, uint h, int2 p) {
    int2 clamped = clamp(p, int2(0, 0), int2(int(w) - 1, int(h) - 1));
    return asfloat(hzb_out.Load((offset + uint(clamped.y) * w + uint(clamped.x)) * 4u));
}

[numthreads(8, 8, 1)] void cs_main(uint3 id
                                   : SV_DispatchThreadID) {
    uint src_w = dims.x;
    uint src_h = dims.y;
    uint dst_w = dims.z;
    uint dst_h = dims.w;
    if (id.x >= dst_w || id.y >= dst_h) {
        return;
    }
    uint src_offset = offsets.x;
    uint dst_offset = offsets.y;
    uint mode = offsets.z;
    uint flags = offsets.w;
    if (mode == 0u) {
        int2 p = clamp(int2(id.xy), int2(0, 0), int2(int(src_w) - 1, int(src_h) - 1));
        hzb_out.Store((dst_offset + id.y * dst_w + id.x) * 4u,
                      asuint(sanitize_hzb_depth(depth_tex.Load(int3(p, 0)).r)));
        return;
    }
    int2 base = int2(id.xy) * 2;
    float d = read_hzb(src_offset, src_w, src_h, base);
    d = min(d, read_hzb(src_offset, src_w, src_h, base + int2(1, 0)));
    d = min(d, read_hzb(src_offset, src_w, src_h, base + int2(0, 1)));
    d = min(d, read_hzb(src_offset, src_w, src_h, base + int2(1, 1)));
    bool odd_w = (flags & kHzbOddWidth) != 0u;
    bool odd_h = (flags & kHzbOddHeight) != 0u;
    if (odd_w) {
        d = min(d, read_hzb(src_offset, src_w, src_h, base + int2(2, 0)));
        d = min(d, read_hzb(src_offset, src_w, src_h, base + int2(2, 1)));
    }
    if (odd_h) {
        d = min(d, read_hzb(src_offset, src_w, src_h, base + int2(0, 2)));
        d = min(d, read_hzb(src_offset, src_w, src_h, base + int2(1, 2)));
    }
    if (odd_w && odd_h) {
        d = min(d, read_hzb(src_offset, src_w, src_h, base + int2(2, 2)));
    }
    hzb_out.Store((dst_offset + id.y * dst_w + id.x) * 4u, asuint(d));
}
