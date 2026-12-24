
#include "particles_3d.hlsl"

cbuffer Params : UNIFORMS {
    uint amount;
    uint size;
    uint j;
    uint k;
    uint stage;
    uint pad0;
    uint pad1;
    uint pad2;
    float4 sort_direction;
};

ByteAddressBuffer particles : READ_ONLY;
RWByteAddressBuffer keys : READ_WRITE;

uint order_bits(float value) {
    uint bits = value == 0.0 ? 0u : asuint(value);
    return (bits & 0x80000000u) != 0u ? ~bits : (bits | 0x80000000u);
}

bool after(uint2 a, uint2 b) {
    return a.x != b.x ? a.x > b.x : a.y > b.y;
}

[numthreads(64, 1, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    uint slot = id.x;
    if (slot >= size) {
        return;
    }
    if (stage == 0u) {
        if (slot < amount) {
            float3 origin = asfloat(particles.Load3((slot * 128u) + 48u));
            float depth = dot(sort_direction.xyz, origin);
            keys.Store2(slot * 8u, uint2(order_bits(depth), slot));
        } else {
            keys.Store2(slot * 8u, uint2(0xFFFFFFFFu, 0xFFFFFFFFu));
        }
        return;
    }
    uint other = slot ^ j;
    if (other <= slot) {
        return;
    }
    uint2 a = keys.Load2(slot * 8u);
    uint2 b = keys.Load2(other * 8u);
    bool ascending = (slot & k) == 0u;
    if (ascending ? after(a, b) : after(b, a)) {
        keys.Store2(slot * 8u, b);
        keys.Store2(other * 8u, a);
    }
}
