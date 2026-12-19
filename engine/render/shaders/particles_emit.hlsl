
#include "particles.hlsl"

#ifdef SLASH_MSL
#define READ_WRITE_EMISSIONS register(u1)
#define READ_WRITE_PARTICLES register(u2)
#else
#define READ_WRITE_EMISSIONS register(u0, space1)
#define READ_WRITE_PARTICLES register(u1, space1)
#endif

cbuffer Params : UNIFORMS {
    uint parents;
    uint size;
    uint tag;
    uint clear;
};

RWStructuredBuffer<uint4> emissions : READ_WRITE_EMISSIONS;
RWStructuredBuffer<Particle> particles : READ_WRITE_PARTICLES;

static const uint kThreads = 256u;
static const uint kEmissionWords = 3u;

groupshared uint sums[kThreads];
groupshared uint total;

[numthreads(256, 1, 1)]
void cs_main(uint3 id : SV_GroupThreadID) {
    uint thread = id.x;
    uint run = (parents + kThreads - 1u) / kThreads;
    uint first = min(thread * run, parents);
    uint end = min(first + run, parents);
    uint sum = 0u;
    for (uint i = first; i < end; ++i) {
        sum = min(sum + min(emissions[1u + (i * kEmissionWords)].x, size), size);
    }
    sums[thread] = sum;
    GroupMemoryBarrierWithGroupSync();
    if (thread == 0u) {
        uint running = 0u;
        for (uint t = 0u; t < kThreads; ++t) {
            uint added = sums[t];
            sums[t] = running;
            running = min(running + added, size);
        }
        total = running;
    }
    GroupMemoryBarrierWithGroupSync();
    uint offset = sums[thread];
    for (uint j = first; j < end; ++j) {
        uint at = 1u + (j * kEmissionWords);
        uint4 head = emissions[at];
        head.y = offset;
        emissions[at] = head;
        offset = min(offset + min(head.x, size), size);
    }
    if (thread == 0u) {
        uint4 flags = particles[0].flags;
        uint base = (clear != 0u || flags.z != tag) ? 0u : flags.y;
        particles[0].flags = uint4(flags.x, (base + total) % size, tag, flags.w);
        emissions[0] = uint4(base, total, (tag - 1u) % 2u, parents);
    }
}
