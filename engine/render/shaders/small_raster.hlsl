#if defined(SLASH_MSL)
#include <metal_stdlib>
using namespace metal;
#define U64 ulong
#define REQUIRE_DRAW() atomic_fetch_max_explicit(draws + (params.job.y - 1u) * 4u, (tri + 1u) * 3u, memory_order_relaxed)
#define BITS(v) as_type<uint>(v)
#define FLOAT(v) as_type<float>(v)
#define LOAD(src, word) src[word]
#define WRITE(word, val) flags[word] = val
#define CLAIM(pixel, key) atomic_max_explicit(keys + (pixel), key, memory_order_relaxed)
#define PROJECT(v) params.vp * (params.model * (v))
#elif defined(SLASH_VULKAN)
#define U64 uint64_t
#define REQUIRE_DRAW() atomicMax(draws[(params.job.y - 1u) * 4u], (tri + 1u) * 3u)
#define int2 ivec2
#define int3 ivec3
#define uint3 uvec3
#define uint4 uvec4
#define float3 vec3
#define float4 vec4
#define float4x4 mat4
#define BITS(v) floatBitsToUint(v)
#define FLOAT(v) uintBitsToFloat(v)
#define LOAD(src, word) src[word]
#define WRITE(word, val) flags[word] = val
#define CLAIM(pixel, key) atomicMax(keys[pixel], key)
#define PROJECT(v) params.vp * (params.model * (v))
#else
#define U64 uint64_t
#define REQUIRE_DRAW() draws.InterlockedMax((params.job.y - 1u) * 16u, (tri + 1u) * 3u)
#define BITS(v) asuint(v)
#define FLOAT(v) asfloat(v)
#define LOAD(src, word) src.Load((word) * 4u)
#define WRITE(word, val) flags.Store((word) * 4u, val)
#define CLAIM(pixel, key) keys.InterlockedMax64((pixel) * 8u, key)
#define PROJECT(v) mul(params.vp, mul(params.model, (v)))
#endif

struct SmallParams {
    float4x4 vp;
    float4x4 model;
    uint4 dims;
    uint4 job;
    uint4 limits;
};

int edge_value(int2 a, int2 b, int2 p) {
    int2 d = b - a;
    int2 q = p - a;
    return d.x * q.y - d.y * q.x;
}

int edge_bias(int2 a, int2 b) {
    return b.y < a.y || (b.y == a.y && b.x > a.x) ? 0 : 1;
}

uint significand(uint bits) {
    return (bits & 0x007fffffu) | 0x00800000u;
}

float inverse_w(float w) {
    uint bits = BITS(w);
    uint mantissa = significand(bits);
    if (mantissa == 0x00800000u) {
        return FLOAT((254u - (bits >> 23u)) << 23u);
    }
    U64 numerator = (U64(1u) << 47u) + U64(mantissa >> 1u);
    float divisor = FLOAT(0x3f800000u | (bits & 0x007fffffu));
    uint reciprocal = uint(16777216.0 / divisor);
    U64 product = U64(reciprocal) * U64(mantissa);
    if (product > numerator) {
        --reciprocal;
    } else if (product + U64(mantissa) <= numerator) {
        ++reciprocal;
    }
    product = U64(reciprocal) * U64(mantissa);
    if (product > numerator || product + U64(mantissa) <= numerator) {
        return 0.0;
    }
    return FLOAT(((252u - (bits >> 23u)) << 23u) + reciprocal);
}

int screen_subpixel(float coordinate, uint extent) {
    uint bits = BITS(coordinate);
    uint shift = 143u - ((bits >> 23u) & 255u);
    int middle = int(extent * 128u);
    if (shift > 39u) {
        return middle;
    }
    U64 value = U64(significand(bits)) * U64(extent);
    U64 half_unit = U64(1u) << (shift - 1u);
    int delta = int((value + half_unit - U64(bits >> 31u)) >> shift);
    return (bits >> 31u) != 0u ? middle - delta : middle + delta;
}

bool usable_clip(float4 v) {
    uint w = BITS(v.w);
    return w >= 0x00800000u && w < 0x7e800000u &&
           (BITS(v.x) & 0x7fffffffu) <= w && (BITS(v.y) & 0x7fffffffu) <= w &&
           BITS(v.z) >= 0x00800000u && BITS(v.z) <= w;
}

uint sample_depth(uint3 z, uint3 weight, uint area) {
    if (z.x == z.y && z.y == z.z) {
        return z.x;
    }
    uint3 e = z >> 23u;
    uint smallest = min(e.x, min(e.y, e.z));
    if (max(e.x, max(e.y, e.z)) - smallest > 8u) {
        return 0u;
    }
    U64 n = (U64(significand(z.x)) * U64(weight.x) << (e.x - smallest)) +
            (U64(significand(z.y)) * U64(weight.y) << (e.y - smallest)) +
            (U64(significand(z.z)) * U64(weight.z) << (e.z - smallest));
    uint denominator = area;
    uint exponent = smallest;
    while (n >= (U64(denominator) << 24u)) {
        denominator <<= 1u;
        ++exponent;
    }
    uint digits = uint(n / U64(denominator));
    uint twice_remainder = uint(n - U64(denominator) * U64(digits)) * 2u;
    uint gap = max(twice_remainder, denominator) - min(twice_remainder, denominator);
    if ((area & (area - 1u)) != 0u && gap <= (denominator >> 23u)) {
        return 0u;
    }
    if (twice_remainder > denominator ||
        (twice_remainder == denominator && (digits & 1u) != 0u)) {
        ++digits;
    }
    return ((exponent - 1u) << 23u) + digits;
}

#if defined(SLASH_MSL)
kernel void cs_main(constant SmallParams& params [[buffer(0)]],
                    const device uint* vertices [[buffer(1)]],
                    const device uint* indices [[buffer(2)]],
                    const device uint* counts [[buffer(3)]],
                    device atomic_ulong* keys [[buffer(4)]],
                    device uint* flags [[buffer(5)]],
                    device atomic_uint* draws [[buffer(6)]],
                    uint3 gid [[thread_position_in_grid]]) {
#elif defined(SLASH_VULKAN)
layout(local_size_x = 64) in;
layout(set = 2, binding = 0, std140) uniform Data { SmallParams params; };
layout(set = 0, binding = 0, std430) readonly buffer Vertices { uint vertices[]; };
layout(set = 0, binding = 1, std430) readonly buffer Indices { uint indices[]; };
layout(set = 0, binding = 2, std430) readonly buffer Counts { uint counts[]; };
layout(set = 1, binding = 0, std430) buffer Keys { uint64_t keys[]; };
layout(set = 1, binding = 1, std430) writeonly buffer Flags { uint flags[]; };
layout(set = 1, binding = 2, std430) buffer Draws { uint draws[]; };
void main() {
    uint3 gid = gl_GlobalInvocationID;
#else
cbuffer Data : register(b0, space2) { SmallParams params; };
ByteAddressBuffer vertices : register(t0, space0);
ByteAddressBuffer indices : register(t1, space0);
ByteAddressBuffer counts : register(t2, space0);
RWByteAddressBuffer keys : register(u0, space1);
RWByteAddressBuffer flags : register(u1, space1);
RWByteAddressBuffer draws : register(u2, space1);
[numthreads(64, 1, 1)]
void main(uint3 gid : SV_DispatchThreadID) {
#endif
    uint tri = gid.x + gid.y * params.limits.w;
    if (tri >= params.dims.z) {
        return;
    }
    uint active_indices = params.limits.z;
    if (active_indices == 0xffffffffu) {
        active_indices = LOAD(counts, params.job.w);
    }
    uint count = min(active_indices / 3u, params.dims.z);
    if (tri == 0u) {
        WRITE(params.job.y - 1u, count);
    }
    if (tri >= count) {
        return;
    }
    uint flag = params.limits.x + tri;
    WRITE(flag, 0u);
    int2 xy[3];
    uint3 z = uint3(0u, 0u, 0u);
    float min_w = FLOAT(0x7f7fffffu);
    float max_w = 0.0;
    for (uint i = 0u; i < 3u; ++i) {
        uint index = LOAD(indices, params.job.z + tri * 3u + i);
        if (index >= params.limits.y) {
            REQUIRE_DRAW();
            return;
        }
        uint first = index * 15u;
        float4 pos = float4(FLOAT(LOAD(vertices, first)), FLOAT(LOAD(vertices, first + 1u)),
                            FLOAT(LOAD(vertices, first + 2u)), 1.0);
        float4 clip_position = PROJECT(pos);
        if (!usable_clip(clip_position)) {
            REQUIRE_DRAW();
            return;
        }
        min_w = min(min_w, clip_position.w);
        max_w = max(max_w, clip_position.w);
        float3 ndc = clip_position.xyz * inverse_w(clip_position.w);
        if ((BITS(ndc.x) & 0x7fffffffu) > 0x3f800000u ||
            (BITS(ndc.y) & 0x7fffffffu) > 0x3f800000u ||
            BITS(ndc.z) < 0x00800000u || BITS(ndc.z) > 0x3f800000u) {
            REQUIRE_DRAW();
            return;
        }
        xy[i] = int2(screen_subpixel(ndc.x, params.dims.x),
                     screen_subpixel(-ndc.y, params.dims.y));
        z[i] = BITS(ndc.z);
    }
    int2 a = xy[0], b = xy[1], c = xy[2];
    int2 low = min(a, min(b, c)), high = max(a, max(b, c));
    int2 span = high - low;
    if (span.x > 1024 || span.y > 1024 || min_w < 0.5 * max_w) {
        REQUIRE_DRAW();
        return;
    }
    int area = edge_value(a, b, c);
    int margin = 4 + int(max(params.dims.x, params.dims.y) >> 9u);
    if (abs(area) <= margin * (span.x + span.y + 2)) {
        REQUIRE_DRAW();
        return;
    }
    if ((params.dims.w == 1u && area < 0) || (params.dims.w == 2u && area > 0)) {
        WRITE(flag, 1u);
        return;
    }
    if (area < 0) {
        area = -area;
        b = xy[2];
        c = xy[1];
        z = z.xzy;
    }
    int2 start = (low + 127) / 256;
    int2 end_xy = (high + 127) / 256;
    int ba = edge_bias(b, c), bb = edge_bias(c, a), bc = edge_bias(a, b);
    uint rank = params.job.x | tri;
    if (start.x == end_xy.x || start.y == end_xy.y) {
        WRITE(flag, 1u);
        return;
    }
    if (end_xy.x - start.x == 1 && end_xy.y - start.y == 1) {
        int2 p = start * 256 + 128;
        int wa = edge_value(b, c, p), wb = edge_value(c, a, p), wc = edge_value(a, b, p);
        if (wa >= ba && wb >= bb && wc >= bc) {
            uint depth = sample_depth(z, uint3(wa, wb, wc), uint(area));
            if (depth == 0u) {
                REQUIRE_DRAW();
                return;
            }
            U64 key = (U64(depth) << 32u) | U64(~rank);
            CLAIM(uint(start.y) * params.dims.x + uint(start.x), key);
        }
        WRITE(flag, 1u);
        return;
    }
    uint depths[16];
    uint hit_mask = 0u;
    for (int y = start.y; y < end_xy.y; ++y) {
        for (int x = start.x; x < end_xy.x; ++x) {
            int2 p = int2(x, y) * 256 + 128;
            int wa = edge_value(b, c, p), wb = edge_value(c, a, p), wc = edge_value(a, b, p);
            if (wa < ba || wb < bb || wc < bc) {
                continue;
            }
            uint depth = sample_depth(z, uint3(wa, wb, wc), uint(area));
            if (depth == 0u) {
                REQUIRE_DRAW();
                return;
            }
            uint lane = uint((y - start.y) * 4 + x - start.x);
            depths[lane] = depth;
            hit_mask |= 1u << lane;
        }
    }
    WRITE(flag, 1u);
    for (uint lane = 0u; lane < 16u; ++lane) {
        if ((hit_mask & (1u << lane)) != 0u) {
            uint x = uint(start.x) + (lane & 3u);
            uint y = uint(start.y) + (lane >> 2u);
            U64 key = (U64(depths[lane]) << 32u) | U64(~rank);
            CLAIM(y * params.dims.x + x, key);
        }
    }
}
