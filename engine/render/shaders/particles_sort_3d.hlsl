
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

StructuredBuffer<Particle3D> particles : READ_ONLY;
RWStructuredBuffer<uint2> keys : READ_WRITE;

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
            float depth = dot(sort_direction.xyz, particles[slot].origin.xyz);
            keys[slot] = uint2(order_bits(depth), slot);
        } else {
            keys[slot] = uint2(0xFFFFFFFFu, 0xFFFFFFFFu);
        }
        return;
    }
    uint other = slot ^ j;
    if (other <= slot) {
        return;
    }
    uint2 a = keys[slot];
    uint2 b = keys[other];
    bool ascending = (slot & k) == 0u;
    if (ascending ? after(a, b) : after(b, a)) {
        keys[slot] = b;
        keys[other] = a;
    }
}
