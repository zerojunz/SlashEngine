
struct Particle {
    float4 basis;
    float4 origin_velocity;
    float4 color;
    float4 custom;
    float4 userdata;
    uint4 flags;
};

static const uint kParticleActive = 1u;
static const uint kParticleStarted = 2u;
static const uint kParticleTrailed = 4u;
static const uint kParticleCycleShift = 16u;

#ifdef SLASH_MSL
#define UNIFORMS register(b0)
#define READ_ONLY register(t1)
#define READ_WRITE register(u2)
#else
#define UNIFORMS register(b0, space2)
#define READ_ONLY register(t0, space0)
#define READ_WRITE register(u0, space1)
#endif
