
#include "particles.hlsl"

struct Particle3D {
    float4 x;
    float4 y;
    float4 z;
    float4 origin;
    float3 velocity;
    uint flags;
    float4 color;
    float4 custom;
    float4 userdata;
};

Particle3D load_particle_3d(ByteAddressBuffer buffer, uint index) {
    uint at = index * 128u;
    Particle3D particle;
    particle.x = asfloat(buffer.Load4(at));
    particle.y = asfloat(buffer.Load4(at + 16u));
    particle.z = asfloat(buffer.Load4(at + 32u));
    particle.origin = asfloat(buffer.Load4(at + 48u));
    uint4 v = buffer.Load4(at + 64u);
    particle.velocity = asfloat(v.xyz);
    particle.flags = v.w;
    particle.color = asfloat(buffer.Load4(at + 80u));
    particle.custom = asfloat(buffer.Load4(at + 96u));
    particle.userdata = asfloat(buffer.Load4(at + 112u));
    return particle;
}

Particle3D load_particle_3d_rw(RWByteAddressBuffer buffer, uint index) {
    uint at = index * 128u;
    Particle3D particle;
    particle.x = asfloat(buffer.Load4(at));
    particle.y = asfloat(buffer.Load4(at + 16u));
    particle.z = asfloat(buffer.Load4(at + 32u));
    particle.origin = asfloat(buffer.Load4(at + 48u));
    uint4 v = buffer.Load4(at + 64u);
    particle.velocity = asfloat(v.xyz);
    particle.flags = v.w;
    particle.color = asfloat(buffer.Load4(at + 80u));
    particle.custom = asfloat(buffer.Load4(at + 96u));
    particle.userdata = asfloat(buffer.Load4(at + 112u));
    return particle;
}

void store_particle_3d(RWByteAddressBuffer buffer, uint index, Particle3D particle) {
    uint at = index * 128u;
    buffer.Store4(at, asuint(particle.x));
    buffer.Store4(at + 16u, asuint(particle.y));
    buffer.Store4(at + 32u, asuint(particle.z));
    buffer.Store4(at + 48u, asuint(particle.origin));
    buffer.Store4(at + 64u, uint4(asuint(particle.velocity), particle.flags));
    buffer.Store4(at + 80u, asuint(particle.color));
    buffer.Store4(at + 96u, asuint(particle.custom));
    buffer.Store4(at + 112u, asuint(particle.userdata));
}

struct Affine {
    float3 x;
    float3 y;
    float3 z;
    float3 origin;
};

float length_of(float3 v) {
    return sqrt(dot(v, v));
}

float3 unit(float3 v) {
    float l = length_of(v);
    return l > 0.0 ? v / l : float3(0.0, 0.0, 0.0);
}

float3 basis(Affine a, float3 v) {
    return (a.x * v.x) + (a.y * v.y) + (a.z * v.z);
}

float3 apply(Affine a, float3 p) {
    return basis(a, p) + a.origin;
}

Affine inverse(Affine a) {
    float det = dot(a.x, cross(a.y, a.z));
    float inv = det != 0.0 ? 1.0 / det : 0.0;
    float3 r0 = cross(a.y, a.z) * inv;
    float3 r1 = cross(a.z, a.x) * inv;
    float3 r2 = cross(a.x, a.y) * inv;
    Affine out_;
    out_.x = float3(r0.x, r1.x, r2.x);
    out_.y = float3(r0.y, r1.y, r2.y);
    out_.z = float3(r0.z, r1.z, r2.z);
    out_.origin = basis(out_, a.origin) * -1.0;
    return out_;
}
