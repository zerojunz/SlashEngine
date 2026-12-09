// Mesh blending for a clustered frame's opaque meshes: where two meshes that blend meet, each side
// takes on the other's color across the seam. Each pixel of a blending mesh (its slot in the
// frame's table, which mesh_blend_id.hlsl drew) searches around itself in directions and steps as
// far as its size reaches on screen for the nearest pixel of another mesh it blends with; the
// distance to that seam in meters, over the pair's size (narrowed on a slope, moved by world-space
// noise and the pair's bias, shaped by their sharpness), says how much of the other mesh's color
// it takes, sampled as far past the seam as the pixel is before it, so both sides meet halfway with
// the same color. The pass draws one triangle over the world, reading a copy of it; it loads
// texels, so every device draws the same values. Keep it in step with src/mesh_blend.cpp, its CPU
// twin.

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

// The world before the pass, its reversed depth and each pixel's slot (red its low byte, green its
// high byte).
Texture2D<float4> world_buffer : register(t0, space2);
Texture2D<float4> depth_buffer : register(t1, space2);
Texture2D<float4> slot_buffer : register(t2, space2);
SamplerState world_sampler : register(s0, space2);
SamplerState depth_sampler : register(s1, space2);
SamplerState slot_sampler : register(s2, space2);

cbuffer MeshBlend : register(b0, space3) {
    // The frame's width and height, the directions and the steps along each.
    uint4 size;
    // The halvings, the debug view, the curve (1 smooth) and the size rule (0 min, 1 max, 2
    // average).
    uint4 options;
    // The frame's dither seed, 1 for an orthogonal camera, then 0.
    uint4 frame;
    // The strength, the slope factor, min_pixels and max_pixels.
    float4 params;
    // 1 over the noise's tile, its offset, its fade and the depth tolerance.
    float4 noise_params;
    // Where the distance fade starts and ends, pixels per meter at a clip w of 1, the largest size.
    float4 fade;
    // The inverse projection's rows, the camera's place's rows, the projection's last row.
    float4 inv_projection[4];
    float4 inv_view[3];
    float4 projection_w;
    // Each direction's x and y in pixels, y down.
    float4 directions[16];
};

cbuffer MeshBlendRecords : register(b1, space3) {
    // Each slot's size, sharpness, noise and bias; then its id, layers, mask and strength's bits.
    float4 record_params[512];
    uint4 record_info[512];
};

static const uint kDebugSeams = 1u;
static const uint kDebugSlots = 2u;
static const uint kDebugSizes = 3u;
static const uint kDebugWeight = 4u;

uint mesh_blend_hash(uint value) {
    uint x = value;
    x ^= x >> 16u;
    x *= 0x7FEB352Du;
    x ^= x >> 15u;
    x *= 0x846CA68Bu;
    x ^= x >> 16u;
    return x;
}

float lattice(int x, int y, int z) {
    uint h = mesh_blend_hash((uint)x + mesh_blend_hash((uint)y + mesh_blend_hash((uint)z)));
    return (float)(h >> 8u) * (1.0 / 16777216.0);
}

float value_noise(float3 at) {
    float3 f = floor(at);
    int x = (int)f.x;
    int y = (int)f.y;
    int z = (int)f.z;
    float3 t = at - f;
    t = t * t * (3.0 - 2.0 * t);
    float a = lerp(lattice(x, y, z), lattice(x + 1, y, z), t.x);
    float b = lerp(lattice(x, y + 1, z), lattice(x + 1, y + 1, z), t.x);
    float c = lerp(lattice(x, y, z + 1), lattice(x + 1, y, z + 1), t.x);
    float d = lerp(lattice(x, y + 1, z + 1), lattice(x + 1, y + 1, z + 1), t.x);
    return lerp(lerp(a, b, t.y), lerp(c, d, t.y), t.z);
}

bool inside(int2 p) {
    return p.x >= 0 && p.y >= 0 && p.x < (int)size.x && p.y < (int)size.y;
}

uint slot_at(int2 p) {
    float4 texel = slot_buffer.Load(int3(p, 0));
    uint low = (uint)floor(texel.r * 255.0 + 0.5);
    uint high = (uint)floor(texel.g * 255.0 + 0.5);
    return min(low + high * 256u, 511u);
}

float3 view_position(int2 p) {
    float d = depth_buffer.Load(int3(p, 0)).r;
    float4 clip = float4((float(p.x) + 0.5) / float(size.x) * 2.0 - 1.0,
                         1.0 - (float(p.y) + 0.5) / float(size.y) * 2.0, d, 1.0);
    float w = dot(inv_projection[3], clip);
    return float3(dot(inv_projection[0], clip) / w, dot(inv_projection[1], clip) / w,
                  dot(inv_projection[2], clip) / w);
}

float3 side_of(int2 p, float3 at, int2 by) {
    int2 high = int2(size.xy) - int2(1, 1);
    float3 a = view_position(clamp(p + by, int2(0, 0), high)) - at;
    float3 b = at - view_position(clamp(p - by, int2(0, 0), high));
    return abs(a.z) < abs(b.z) ? a : b;
}

// The surface's normal at a pixel, from its neighbors' points, each axis's nearer side.
float3 surface_normal(int2 p, float3 at) {
    float3 n = cross(side_of(p, at, int2(1, 0)), side_of(p, at, int2(0, 1)));
    float l = sqrt(dot(n, n));
    if (l <= 1.0e-12) {
        return float3(0.0, 0.0, 1.0);
    }
    n = n / l;
    return dot(n, at) > 0.0 ? -n : n;
}

int2 step_to(int2 from, float2 by) {
    return from + int2(floor(by + 0.5));
}

float4 slot_hue(uint slot) {
    uint h = mesh_blend_hash(slot * 0x9E3779B9u);
    return float4(0.25 + (float)(h & 0xFFu) / 340.0, 0.25 + (float)((h >> 8u) & 0xFFu) / 340.0,
                  0.25 + (float)((h >> 16u) & 0xFFu) / 340.0, 1.0);
}

float4 size_hue(float s) {
    float x = saturate(s / 0.4);
    bool low = x < 0.5;
    float t = low ? x * 2.0 : x * 2.0 - 1.0;
    float3 a = low ? float3(0.0, 1.0, 0.0) : float3(0.0, 0.2, 1.0);
    float3 b = low ? float3(0.0, 0.2, 1.0) : float3(1.0, 0.0, 0.0);
    return float4(lerp(a, b, t), 1.0);
}

float4 finish(float4 color, float4 other, float weight) {
    if (options.y == kDebugWeight) {
        return float4(weight, weight, weight, color.a);
    }
    float4 result = float4(lerp(color.rgb, other.rgb, weight), color.a);
    if (options.y == kDebugSeams) {
        result.rgb = lerp(result.rgb, (float3)1.0, weight * 2.0);
    }
    return result;
}

float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    int2 pixel = int2(position.xy);
    float4 color = world_buffer.Load(int3(pixel, 0));
    uint self = slot_at(pixel);
    if (self == 0u) {
        if (options.y == kDebugSlots || options.y == kDebugSizes) {
            return float4(color.rgb * 0.25, color.a);
        }
        if (options.y == kDebugWeight) {
            return float4(0.0, 0.0, 0.0, color.a);
        }
        return color;
    }
    float4 own = record_params[self];
    uint4 own_info = record_info[self];
    if (options.y == kDebugSlots) {
        return slot_hue(self);
    }
    if (options.y == kDebugSizes) {
        return size_hue(own.x);
    }
    float3 p = view_position(pixel);
    float clip_w = dot(projection_w, float4(p, 1.0));
    float per_meter = fade.z / max(clip_w, 1.0e-6);
    float range = sqrt(dot(p, p));
    float faded = 1.0;
    if (fade.y > fade.x) {
        faded = 1.0 - saturate((range - fade.x) / (fade.y - fade.x));
    }
    if (faded <= 0.0) {
        return finish(color, color, 0.0);
    }
    float reach_meters = options.w == 0u ? own.x : fade.w;
    float reach = clamp(reach_meters * per_meter, params.z, params.w);
    uint seed = mesh_blend_hash((uint)pixel.x + ((uint)pixel.y << 16u) + frame.x * 0x9E3779B9u);
    float jitter = (float)(seed >> 8u) * (1.0 / 16777216.0);
    float steps = (float)size.w;
    // The nearest pixel of another mesh by its distance on screen, and how far along its
    // direction it was.
    float best = 1.0e30;
    float best_t = 0.0;
    uint best_slot = 0u;
    float2 best_dir = (float2)0.0;
    int2 best_at = pixel;
    [loop] for (uint i = 0u; i < size.z; ++i) {
        float2 dir = directions[i].xy;
        float last = 0.0;
        bool searching = true;
        [loop] for (uint j = 1u; j <= size.w && searching; ++j) {
            float t = reach * ((float)j - jitter) / steps;
            int2 q = step_to(pixel, dir * t);
            uint s = 0u;
            if (inside(q)) {
                s = slot_at(q);
            }
            if (s == self) {
                last = t;
            } else {
                // The first pixel off the mesh ends this direction's search: another mesh's is a
                // seam, found more nearly by halving the step it was found in.
                searching = false;
                if (s != 0u) {
                    float lo = last;
                    float hi = t;
                    [loop] for (uint k = 0u; k < options.x; ++k) {
                        float mid = 0.5 * (lo + hi);
                        if (slot_at(step_to(pixel, dir * mid)) == self) {
                            lo = mid;
                        } else {
                            hi = mid;
                        }
                    }
                    int2 h = step_to(pixel, dir * hi);
                    uint hs = slot_at(h);
                    if (hs == self || hs == 0u) {
                        h = q;
                        hs = s;
                        hi = t;
                    }
                    float2 apart_px = float2(h - pixel);
                    float seen = dot(apart_px, apart_px);
                    if (seen < best) {
                        best = seen;
                        best_t = hi;
                        best_slot = hs;
                        best_dir = dir;
                        best_at = h;
                    }
                }
            }
        }
    }
    if (best_slot == 0u) {
        return finish(color, color, 0.0);
    }
    float4 theirs = record_params[best_slot];
    uint4 their_info = record_info[best_slot];
    if (own_info.x == their_info.x || (own_info.y & their_info.z) == 0u ||
        (their_info.y & own_info.z) == 0u) {
        return finish(color, color, 0.0);
    }
    float blend_size = min(own.x, theirs.x);
    if (options.w == 1u) {
        blend_size = max(own.x, theirs.x);
    } else if (options.w == 2u) {
        blend_size = 0.5 * (own.x + theirs.x);
    }
    float3 q = view_position(best_at);
    float facing = saturate(dot(surface_normal(pixel, p), surface_normal(best_at, q)));
    blend_size = blend_size / (1.0 + (params.y - 1.0) * (1.0 - facing));
    blend_size = clamp(blend_size, params.z / per_meter, params.w / per_meter);
    float3 gap = q - p;
    float apart = sqrt(dot(gap, gap));
    if (apart > blend_size * (1.0 + noise_params.w) + 1.0 / per_meter) {
        return finish(color, color, 0.0);
    }
    float along = max(apart - 0.5 / per_meter, 0.0) / blend_size;
    float4 view_point = float4(p, 1.0);
    float3 world_point = float3(dot(inv_view[0], view_point), dot(inv_view[1], view_point),
                                dot(inv_view[2], view_point));
    float n = value_noise(world_point * noise_params.x);
    float amount = 0.5 * (own.z + theirs.z) * lerp(1.0, saturate(1.0 - along), noise_params.z);
    float side = self < best_slot ? 1.0 : -1.0;
    along += side * amount * (2.0 * n - 1.0 + noise_params.y);
    float lean = 0.5 * (theirs.w - own.w);
    float mine = saturate((along - lean + 1.0) * 0.5);
    float sharpness = 0.5 * (own.y + theirs.y);
    mine = saturate((mine - 0.5) * sharpness + 0.5);
    if (options.z == 1u) {
        mine = mine * mine * (3.0 - 2.0 * mine);
    }
    float strength = min(asfloat(own_info.w), asfloat(their_info.w));
    float weight = (1.0 - mine) * strength * params.x * faded;
    // The other side's color as far past the seam as this pixel is before it.
    int2 mirrored = step_to(pixel, best_dir * (2.0 * best_t - 1.0));
    if (!inside(mirrored) || slot_at(mirrored) != best_slot) {
        mirrored = best_at;
    }
    return finish(color, world_buffer.Load(int3(mirrored, 0)), weight);
}
