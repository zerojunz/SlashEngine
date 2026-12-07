// One solver pass of glued grains on the GPU, a thread a grain: each grain gathers its own
// corrections from the grains it overlaps (with friction), clumping, its glue and its attachment,
// averages them (Jacobi) and moves by them, kept in its bounds. A substep runs iterations of these
// passes, reading the last pass's places and writing the next. render::solve_grains
// (src/grains_solve.cpp) is its CPU twin and world::step_grains' passes (engine/world/src/
// grains.cpp) the engine's own; keep the three in step.

#ifdef SLASH_MSL
#define UNIFORMS register(b0)
#define FIXED register(t1)
#define NEIGHBORS register(t2)
#define LINKS register(t3)
#define PLACES register(t4)
#define MOVED register(u5)
#else
#define UNIFORMS register(b0, space2)
#define FIXED register(t0, space0)
#define NEIGHBORS register(t1, space0)
#define LINKS register(t2, space0)
#define PLACES register(t3, space0)
#define MOVED register(u0, space1)
#endif

cbuffer Params : UNIFORMS {
    // The grains, 1 for 2D grains, 1 when they have bounds, the neighbors a grain has room for.
    uint4 counts;
    // Twice the radius, friction, clumping, glue stiffness.
    float4 solve;
    // Attachment stiffness, the radius.
    float4 more;
    // The bounds' placement and its inverse, as rows: x, y and z of a point are
    // dot(row.xyz, p) + row.w.
    float4 place[3];
    float4 unplace[3];
    // The bounds' half size.
    float4 half_size;
};

// A grain's place before the substep and its attachment's place: 8 words.
StructuredBuffer<float4> fixed_words : FIXED;
// Each grain's neighbors' count, then counts.w slots a grain of their indices.
StructuredBuffer<uint> neighbors : NEIGHBORS;
// Each grain's first link (n + 1 starts), then a link's other grain and its rest length (negative
// when torn), two words each.
StructuredBuffer<uint> links : LINKS;
// The last pass's places, each with its phase in w (0 free, 1 attached, 2 dormant).
StructuredBuffer<float4> places : PLACES;
RWStructuredBuffer<float4> moved : MOVED;

static const float kTiny = 1e-9;

float inverse_mass(float phase) {
    return phase > 1.5 ? 0.0 : 1.0;
}

float3 placed(float4 rows[3], float3 p) {
    return float3(dot(rows[0].xyz, p) + rows[0].w, dot(rows[1].xyz, p) + rows[1].w,
                  dot(rows[2].xyz, p) + rows[2].w);
}

// Moves p back into the bounds.
float3 keep_in(float3 p) {
    float4 rows[3] = {unplace[0], unplace[1], unplace[2]};
    float3 local = placed(rows, p);
    bool out_of = false;
    const float radius = more.y;
    for (uint axis = 0u; axis < 3u; ++axis) {
        if (axis == 2u && counts.y != 0u) {
            break;
        }
        const float limit = max(half_size[axis] - radius, 0.0);
        if (local[axis] > limit) {
            local[axis] = limit;
            out_of = true;
        } else if (local[axis] < -limit) {
            local[axis] = -limit;
            out_of = true;
        }
    }
    if (!out_of) {
        return p;
    }
    float4 back[3] = {place[0], place[1], place[2]};
    float3 back_out = placed(back, local);
    if (counts.y != 0u) {
        back_out.z = 0.0;
    }
    return back_out;
}

[numthreads(64, 1, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x + (id.y * 65536u);
    const uint n = counts.x;
    if (i >= n) {
        return;
    }
    const float4 here = places[i];
    const float3 p = here.xyz;
    const float phase = here.w;
    const float wi = inverse_mass(phase);
    float3 delta = float3(0.0, 0.0, 0.0);
    if (wi > 0.0) {
        const float spacing = solve.x;
        const float friction = solve.y;
        const float clumping = solve.z;
        const float3 moved_i = p - fixed_words[i * 2u].xyz;
        float3 d = float3(0.0, 0.0, 0.0);
        uint constraints = 0u;
        float3 grip_fix = float3(0.0, 0.0, 0.0);
        uint gripping = 0u;
        const uint found = neighbors[i];
        const uint slots = n + (i * counts.w);
        for (uint k = 0u; k < found; ++k) {
            const uint j = neighbors[slots + k];
            const float4 there = places[j];
            const float3 r = p - there.xyz;
            const float distance = length(r);
            if (distance <= kTiny) {
                continue;
            }
            const float3 normal = r * (1.0 / distance);
            const float wj = inverse_mass(there.w);
            const float share = wi / (wi + wj);
            if (distance < spacing) {
                const float depth = spacing - distance;
                const float3 fix = normal * (depth * share);
                const float3 slide_all = moved_i - (there.xyz - fixed_words[j * 2u].xyz);
                const float3 slide = slide_all - (normal * dot(slide_all, normal));
                const float slid = length(slide);
                if (slid > kTiny && friction > 0.0) {
                    const float grip = friction * depth;
                    const float taken = slid <= grip ? 1.0 : grip / slid;
                    grip_fix = grip_fix - (slide * (taken * share));
                    ++gripping;
                }
                d = d + fix;
                ++constraints;
            } else if (clumping > 0.0 && phase < 0.5 && there.w < 0.5) {
                d = d - (normal * ((distance - spacing) * clumping * share));
                ++constraints;
            }
        }
        const uint first = links[i];
        const uint last = links[i + 1u];
        for (uint k = first; k < last; ++k) {
            const float rest = asfloat(links[n + 1u + (k * 2u) + 1u]);
            if (rest < 0.0) {
                continue;
            }
            const uint j = links[n + 1u + (k * 2u)];
            const float4 there = places[j];
            const float3 r = p - there.xyz;
            const float distance = length(r);
            if (distance <= kTiny) {
                continue;
            }
            const float wj = inverse_mass(there.w);
            const float share = wi / (wi + wj);
            d = d - (r * ((distance - rest) / distance * share * solve.w));
            ++constraints;
        }
        if (phase > 0.5) {
            d = d + ((fixed_words[(i * 2u) + 1u].xyz - p) * more.x);
            ++constraints;
        }
        if (constraints > 0u) {
            delta = d * min(1.0, 1.5 / float(constraints));
        }
        if (gripping > 0u) {
            delta = delta + (grip_fix * (1.0 / float(gripping)));
        }
    }
    float3 next = p + delta;
    if (counts.y != 0u) {
        next.z = 0.0;
    }
    if (wi > 0.0 && counts.z != 0u) {
        next = keep_in(next);
    }
    moved[i] = float4(next, phase);
}
