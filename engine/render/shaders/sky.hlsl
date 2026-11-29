// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// The background of a frame's 3D world, as the compatibility renderer draws it: a SkyGradient,
// SkyScattering or SkyPanorama worked out for each pixel's view direction, or the background color
// when fog covers it, then fogged, exposed and tonemapped as meshes are; or for the clustered
// renderer, from linear colors and left linear for forward_post.hlsl. It draws one triangle over
// the whole target, before the meshes. Keep it in step with shade_sky in src/sky.cpp, its CPU twin.

#include "tonemap.hlsl"

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

// An AtmosphereSky is marched through the air for each pixel, after Hillaire (2020), and clouds
// (Clouds3D) are marched through noise over whatever the sky drew.

// A SkyGradient's sky_cover, a SkyScattering's night_sky or a
// SkyPanorama's panorama.
Texture2D<float4> sky_texture : register(t0, space2);
SamplerState sky_sampler : register(s0, space2);

static const uint kSkyColor = 1u;
static const uint kSkyProcedural = 2u;
static const uint kSkyPhysical = 3u;
static const uint kSkyPanorama = 4u;
static const uint kSkyAtmosphere = 5u;

static const uint kSkyDeband = 1u;
static const uint kSkyTexture = 2u;
static const uint kSkyLinear = 4u;

static const float kPi = 3.14159265359;

// A SunLight3D the sky shows.
struct SkyLight {
    float4 direction_energy; // toward the light, in the world; its energy
    float4 color_size;       // sRGB (linear with kSkyLinear); the cosine of its angular radius
    float4 disk;             // the cosines of a physical sky's sun disk's radius and half that
};

cbuffer Sky : register(b0, space3) {
    float4x4 orientation; // the camera's space to the sky's: the inverse of sky_rotation, times
                          // the camera's turn
    // The projection's [2][0], [0][0], [2][1] and [1][1], which turn a pixel into the direction it
    // looks in.
    float4 projection;
    float4 pixel;   // one over the target's size, then the background's energy multiplier
    float4 tonemap; // exposure, white, the tonemapper, and 1 to tonemap here (2 to stay linear)
    float4 fog_color; // linear, times its energy; then 1 when fog is on
    float4 fog;       // aerial perspective, sun scatter, sky affect
    // The material's, by its kind: see sky_uniforms in src/sky.cpp.
    float4 params[6];
    SkyLight lights[4];
    float4 camera;    // the camera's place in the world, meters; the game time in seconds
    // Clouds3D's: bottom, top, coverage, density; albedo, ambient; the wind's x and z, one over
    // scale, detail; steps, shadow steps, anisotropy, distance.
    float4 clouds[4];
    // The kind, how many lights, kSkyDeband | kSkyTexture | kSkyLinear, and 1 for clouds.
    uint4 options;
};

// Eberly's approximations: acos for -1 to 1, and atan2.
float acos_approx(float p_x) {
    float x = abs(p_x);
    float res = -0.156583 * x + (kPi / 2.0);
    res *= sqrt(1.0 - x);
    return (p_x >= 0.0) ? res : kPi - res;
}

float atan2_approx(float y, float x) {
    float a = min(abs(x), abs(y)) / max(abs(x), abs(y));
    float s = a * a;
    float poly = 0.0872929;
    poly = -0.301895 + poly * s;
    poly = 1.0 + poly * s;
    poly = poly * a;
    float r = abs(y) > abs(x) ? (kPi / 2.0) - poly : poly;
    r = x < 0.0 ? kPi - r : r;
    r = y < 0.0 ? -r : r;
    return r;
}

float3 procedural_sky(float3 eye, float4 cover) {
    float v_angle = clamp(eye.y, -1.0, 1.0);
    float3 sky = lerp(params[0].rgb, params[1].rgb, saturate(pow(1.0 - v_angle, params[0].w)));
    float sun_angle_max = params[2].w;
    float inv_sun_curve = params[3].w;
    uint count = options.y;
    for (uint i = 0u; i < count; ++i) {
        SkyLight light = lights[i];
        float3 sun = light.color_size.rgb * light.direction_energy.w;
        float sun_angle = dot(light.direction_energy.xyz, eye);
        float sun_size = light.color_size.w;
        if (sun_angle > sun_size) {
            sky = sun;
        } else if (sun_angle > sun_angle_max) {
            float c2 = (sun_size - sun_angle) / (sun_size - sun_angle_max);
            sky = lerp(sky, sun, saturate(pow(1.0 - c2, inv_sun_curve)));
        }
    }
    if ((options.z & kSkyTexture) != 0u) {
        sky += (cover.rgb * params[4].rgb) * cover.a * params[4].a;
    }
    float3 ground =
        lerp(params[2].rgb, params[3].rgb, saturate(pow(1.0 + v_angle, params[1].w)));
    return lerp(ground, sky, step(0.0, eye.y)) * params[5].x;
}

float henyey_greenstein(float cos_theta, float g) {
    const float k = 0.0795774715459;
    return k * (1.0 - g * g) / (pow(1.0 + g * g - 2.0 * g * cos_theta, 1.5));
}

float3 physical_sky(float3 eye, float4 night) {
    bool use_night = (options.z & kSkyTexture) != 0u;
    float exposure = params[3].z;
    if (options.y == 0u) {
        // There is no sun, so it shows the night sky and nothing else.
        return (use_night ? night.rgb : (float3)0.0) * exposure;
    }
    SkyLight light = lights[0];
    float3 toward = light.direction_energy.xyz;
    float zenith_angle = clamp(toward.y, -1.0, 1.0);
    float sun_energy = max(0.0, 0.757 * zenith_angle) * light.direction_energy.w;
    float sun_fade = 1.0 - saturate(1.0 - exp(toward.y));

    float rayleigh_coefficient = params[0].w - (1.0 * (1.0 - sun_fade));
    float3 rayleigh_beta = rayleigh_coefficient * params[0].rgb * 0.0001;
    // Mie coefficients from Preetham.
    float3 mie_beta = params[3].x * params[1].w * params[1].rgb * 0.000434;

    // The optical length at the zenith is 8400 for molecules and 1250 for aerosols.
    float zenith = max(0.0, eye.y);
    float optical_mass = 1.0 / (zenith + 0.15 * pow(3.885 + 54.5 * zenith, -1.253));
    float rayleigh_scatter = 8.4e3 * optical_mass;
    float mie_scatter = 1.25e3 * optical_mass;

    // Light extinction by the thickness of the atmosphere.
    float3 extinction = exp(-(rayleigh_beta * rayleigh_scatter + mie_beta * mie_scatter));

    // In scattering.
    float cos_theta = dot(eye, toward);
    float rayleigh_phase = (3.0 / (16.0 * kPi)) * (1.0 + pow(cos_theta * 0.5 + 0.5, 2.0));
    float3 beta_r_theta = rayleigh_beta * rayleigh_phase;
    float mie_phase = henyey_greenstein(cos_theta, params[2].w);
    float3 beta_m_theta = mie_beta * mie_phase;
    float3 scattered = sun_energy * ((beta_r_theta + beta_m_theta) / (rayleigh_beta + mie_beta));
    float3 lin = pow(scattered * (1.0 - extinction), (float3)1.5);
    // A hack from three.js's Sky.js.
    lin *= lerp((float3)1.0, pow(scattered * extinction, (float3)0.5),
                saturate(pow(1.0 - zenith_angle, 5.0)));
    // And the ground color, hacked in.
    lin *= lerp(params[2].rgb, (float3)1.0, smoothstep(-0.1, 0.1, eye.y));

    // The solar disk and out-scattering.
    float sundisk = smoothstep(light.disk.x, light.disk.y, cos_theta);
    float3 l0 = (sun_energy * extinction) * sundisk * light.color_size.rgb;
    if (use_night) {
        l0 += night.rgb * extinction;
    }
    float3 color = lin + l0;
    return pow(color, (float3)(1.0 / (1.2 + (1.2 * sun_fade)))) * exposure;
}

// An atmosphere's sun is this bright at an energy of 1, and its disk this.
static const float kAtmosphereSun = 10.0;
static const float kAtmosphereSunDisk = 40.0;
static const uint kAtmosphereSteps = 16u;
static const uint kAtmosphereLightSteps = 6u;

// A light's color, linear, times its energy.
float3 sky_light_color(uint i) {
    SkyLight light = lights[i];
    float3 color = light.color_size.rgb;
    if ((options.z & kSkyLinear) == 0u) {
        color = srgb_to_linear(color);
    }
    return color * light.direction_energy.w;
}

// Where a ray from height h over a planet of radius r, at the cosine mu from straight up, meets the
// sphere height top over the ground: how far along the ray it goes in and out, or -1s when it
// misses. Kept in heights so that floats keep their precision so far from the planet's center.
float2 shell_hits(float r, float h, float mu, float top) {
    float b = (r + h) * mu;
    float c = (h - top) * (2.0 * r + h + top);
    float d = b * b - c;
    if (d < 0.0) {
        return float2(-1.0, -1.0);
    }
    float s = sqrt(d);
    return float2(-b - s, -b + s);
}

// The air's density over the ground at a height: Rayleigh's, Mie's and ozone's.
float3 air_densities(float height) {
    float h = max(height, 0.0);
    return float3(exp(-h / params[0].w), exp(-h / params[1].z),
                  max(0.0, 1.0 - abs(height - 25.0) / 15.0));
}

float3 air_extinction(float3 densities) {
    return params[0].rgb * densities.x + (params[1].x + params[1].y) * densities.y +
           params[2].rgb * densities.z;
}

// How much of a sun's light reaches a point at height h, coming from toward.
float3 sun_transmittance(float h, float mu) {
    float r = params[4].x;
    if (shell_hits(r, h, mu, 0.0).x > 0.0) {
        return (float3)0.0;
    }
    float span = max(shell_hits(r, h, mu, params[4].y).y, 0.0);
    float step_length = span / (float)kAtmosphereLightSteps;
    float3 depth = (float3)0.0;
    [loop] for (uint i = 0u; i < kAtmosphereLightSteps; ++i) {
        float t = ((float)i + 0.5) * step_length;
        // The height and cosine there, by the law of cosines.
        float far = sqrt(max((r + h) * (r + h) + t * (2.0 * (r + h) * mu + t), 0.0));
        depth += air_extinction(air_densities(far - r)) * step_length;
    }
    return exp(-depth);
}

float rayleigh_phase(float c) {
    return 3.0 / (16.0 * kPi) * (1.0 + c * c);
}

float3 atmosphere_sky(float3 eye) {
    float r = params[4].x;
    float h = params[4].z;
    float2 top = shell_hits(r, h, eye.y, params[4].y);
    float3 color = (float3)0.0;
    if (top.y > 0.0) {
        float2 ground = shell_hits(r, h, eye.y, 0.0);
        bool hits_ground = ground.x > 0.0;
        float start = max(top.x, 0.0);
        float end = hits_ground ? ground.x : top.y;
        float step_length = (end - start) / (float)kAtmosphereSteps;
        float g = params[1].w;
        float isotropic = params[2].w / (4.0 * kPi);
        uint count = options.y;
        float3 transmittance = (float3)1.0;
        [loop] for (uint i = 0u; i < kAtmosphereSteps; ++i) {
            float t = start + ((float)i + 0.5) * step_length;
            float3 p = float3(0.0, r + h, 0.0) + eye * t;
            float distance_out = length(p);
            float height = distance_out - r;
            float3 up = p * (1.0 / distance_out);
            float3 densities = air_densities(height);
            float3 extinction = air_extinction(densities);
            float3 scattered = (float3)0.0;
            [loop] for (uint l = 0u; l < count; ++l) {
                float3 toward = lights[l].direction_energy.xyz;
                float c = dot(eye, toward);
                float3 phased = params[0].rgb * densities.x * (rayleigh_phase(c) + isotropic) +
                                params[1].x * densities.y * (henyey_greenstein(c, g) + isotropic);
                scattered += sky_light_color(l) * sun_transmittance(height, dot(up, toward)) *
                             phased;
            }
            // Integrated over the step, as Hillaire does, so that thick steps keep their energy.
            float3 step_transmittance = exp(-extinction * step_length);
            color += transmittance * scattered * (1.0 - step_transmittance) /
                     max(extinction, (float3)1e-6);
            transmittance *= step_transmittance;
        }
        for (uint l = 0u; l < count; ++l) {
            SkyLight light = lights[l];
            float3 toward = light.direction_energy.xyz;
            if (hits_ground) {
                float3 p = float3(0.0, r + h, 0.0) + eye * end;
                float3 up = normalize(p);
                float mu = dot(up, toward);
                color += transmittance * sky_light_color(l) * sun_transmittance(0.01, mu) *
                         max(mu, 0.0) * params[3].rgb / kPi;
            } else {
                float disk = smoothstep(light.disk.x, light.disk.y, dot(eye, toward));
                color += transmittance * sky_light_color(l) * disk *
                         (kAtmosphereSunDisk / kAtmosphereSun);
            }
        }
    }
    return color * kAtmosphereSun * params[3].w;
}

// Clouds' noise: a hash of a lattice point, then value noise between them.
float cloud_lattice(int3 cell) {
    uint3 u = (uint3)cell;
    uint h = (u.x * 0x8da6b343u) ^ (u.y * 0xd8163841u) ^ (u.z * 0xcb1ab31fu);
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    h *= 0x846ca68bu;
    h ^= h >> 16u;
    return (float)(h & 0xFFFFFFu) / 16777216.0;
}

float value_noise(float3 p) {
    float3 floored = floor(p);
    float3 f = p - floored;
    float3 w = f * f * (3.0 - 2.0 * f);
    int3 c = (int3)floored;
    float x00 = lerp(cloud_lattice(c), cloud_lattice(c + int3(1, 0, 0)), w.x);
    float x10 = lerp(cloud_lattice(c + int3(0, 1, 0)), cloud_lattice(c + int3(1, 1, 0)), w.x);
    float x01 = lerp(cloud_lattice(c + int3(0, 0, 1)), cloud_lattice(c + int3(1, 0, 1)), w.x);
    float x11 = lerp(cloud_lattice(c + int3(0, 1, 1)), cloud_lattice(c + int3(1, 1, 1)), w.x);
    return lerp(lerp(x00, x10, w.y), lerp(x01, x11, w.y), w.z);
}

// The clouds' density at a place in the world, light stopped a meter.
float cloud_density(float3 position) {
    float fraction = (position.y - clouds[0].x) / (clouds[0].y - clouds[0].x);
    float density = 0.0;
    if (fraction > 0.0 && fraction < 1.0) {
        float profile = saturate(fraction * 5.0) * saturate((1.0 - fraction) * 2.0);
        float3 p = (position - float3(clouds[2].x, 0.0, clouds[2].y) * camera.w) * clouds[2].z;
        float base = value_noise(p);
        float fine = value_noise(p * 2.03) * 0.5 + value_noise(p * 4.11) * 0.25;
        float shape = lerp(base, (base + fine) / 1.75, clouds[2].w);
        density = saturate((shape - (1.0 - clouds[0].z)) * 4.0) * profile * clouds[0].w;
    }
    return density;
}

// The sky with the clouds in front of it, linear.
float3 cloudy_sky(float3 eye, float3 background) {
    float3 origin = camera.xyz;
    float bottom = clouds[0].x;
    float top = clouds[0].y;
    float near = 0.0;
    float far = 0.0;
    if (abs(eye.y) > 1e-5) {
        float a = (bottom - origin.y) / eye.y;
        float b = (top - origin.y) / eye.y;
        near = max(min(a, b), 0.0);
        far = max(a, b);
    } else if (origin.y > bottom && origin.y < top) {
        far = clouds[3].w;
    }
    far = min(far, clouds[3].w);
    float3 color = background;
    if (far > near && options.y > 0u) {
        uint steps = (uint)clouds[3].x;
        float step_length = (far - near) / (float)steps;
        float3 toward = lights[0].direction_energy.xyz;
        float3 sun = sky_light_color(0u);
#if !defined(SKY_NO_ATMOSPHERE)
        if (options.x == kSkyAtmosphere) {
            // Sunlight through the air down to the clouds: red at sunset.
            float height = params[4].z + (bottom + top) * 0.0005;
            sun *= sun_transmittance(height, toward.y);
        }
#endif
        float c = dot(eye, toward);
        float phase = 0.5 + 0.5 * henyey_greenstein(c, clouds[3].z) * 4.0 * kPi;
        // Light from the sky all round, grayer than the sky behind them, and the sun's from above.
        float gray = dot(background, float3(0.2126, 0.7152, 0.0722));
        float3 ambient = (background * 0.3 + gray * 0.7 + sun * (0.1 * max(toward.y, 0.0))) *
                         clouds[1].w;
        // Each sample in a cloud is lit by the sun through the clouds toward it, marched in
        // shadow_steps, with the light scattered more than once as Wrenninge's octaves: each a
        // half as bright, through a quarter as much cloud. Both marches are one loop, each
        // sample's shadow samples after it, as WARP loses the device running a loop in a loop.
        uint shadow_steps = (uint)clouds[3].y;
        float shadow_length =
            (top - bottom) / ((float)shadow_steps * max(abs(toward.y), 0.2)) * 0.5;
        uint group = shadow_steps + 1u;
        float transmittance = 1.0;
        float3 light = (float3)0.0;
        float3 p = (float3)0.0;
        float density = 0.0;
        float depth = 0.0;
        [loop] for (uint k = 0u; k < steps * group; ++k) {
            uint i = k / group;
            uint j = k - i * group;
            float3 at = j == 0u ? origin + eye * (near + ((float)i + 0.5) * step_length)
                                : p + toward * (((float)(j - 1u) + 0.5) * shadow_length);
            float sampled = cloud_density(at);
            if (j == 0u) {
                p = at;
                density = sampled;
                depth = 0.0;
                if (density <= 0.0) {
                    k += shadow_steps; // no shadow outside the clouds
                }
            } else {
                depth += sampled;
                if (j == shadow_steps) {
                    float optical = depth * shadow_length;
                    float shadow = (exp(-optical) + 0.5 * exp(-optical * 0.25) +
                                    0.25 * exp(-optical * 0.0625)) /
                                   1.75;
                    float3 lit = (ambient + sun * shadow * phase) * clouds[1].rgb;
                    float step_transmittance = exp(-density * step_length);
                    light += transmittance * lit * (1.0 - step_transmittance);
                    transmittance *= step_transmittance;
                }
            }
        }
        float fade = saturate(1.0 - near / clouds[3].w);
        color = lerp(background, background * transmittance + light, fade * fade);
    }
    return color;
}

float3 interleaved_gradient_noise(float2 position) {
    // https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare
    const float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    float res = frac(magic.z * frac(dot(position, magic.xy))) * 2.0 - 1.0;
    return float3(res, -res, res) / 255.0;
}

float4 fs_main(float4 position : SV_Position) : SV_Target0 {
    float2 uv = position.xy * pixel.xy;
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float3 eye = float3((ndc.x + projection.x) / projection.y,
                        (ndc.y + projection.z) / projection.w, -1.0);
    eye = normalize(mul((float3x3)orientation, eye));
    float2 coords = float2(atan2_approx(eye.x, -eye.z), acos_approx(eye.y));
    if (coords.x < 0.0) {
        coords.x += kPi * 2.0;
    }
    coords /= float2(kPi * 2.0, kPi);
    // Sampled first, while control flow is uniform, as WGSL requires.
    float4 texel = sky_texture.SampleLevel(sky_sampler, coords, 0.0);
    bool linear_sky = (options.z & kSkyLinear) != 0u;
    if (linear_sky) {
        // The clustered renderer samples a source_color texture as sRGB.
        texel.rgb = srgb_to_linear(texel.rgb);
    }

    uint kind = options.x;
    float3 color = (float3)0.0;
    if (kind == kSkyColor) {
        color = params[0].rgb;
    } else if (kind == kSkyProcedural) {
        color = procedural_sky(eye, texel);
    } else if (kind == kSkyPhysical) {
        color = physical_sky(eye, texel);
#if !defined(SKY_NO_ATMOSPHERE)
    } else if (kind == kSkyAtmosphere) {
        color = atmosphere_sky(eye);
#endif
    } else if (kind == kSkyPanorama && (options.z & kSkyTexture) != 0u) {
        // With no texture, it is black.
        color = texel.rgb * params[0].x;
    }
    color *= pixel.z;
    if ((!linear_sky && kind != kSkyAtmosphere) || kind == kSkyColor) {
        // The Compatibility renderer makes its sky linear here; both make the background color
        // fog covers linear. An atmosphere is worked out linear.
        color = srgb_to_linear(color);
    }
#if !defined(SKY_NO_CLOUDS)
    if (options.w != 0u) {
        color = cloudy_sky(eye, color);
    }
#endif

    if (fog_color.w != 0.0) {
        float3 fogged = lerp(fog_color.rgb, color, fog.x);
        if (fog.y > 0.001) {
            uint count = options.y;
            for (uint i = 0u; i < count; ++i) {
                SkyLight light = lights[i];
                float3 light_color =
                    (linear_sky ? light.color_size.rgb : srgb_to_linear(light.color_size.rgb)) *
                    light.direction_energy.w;
                float amount = pow(max(dot(eye, light.direction_energy.xyz), 0.0), 8.0) * kPi;
                fogged += light_color * amount * fog.y;
            }
        }
        color = lerp(color, fogged, fog.z);
    }

    if (tonemap.w == 2.0) {
        return float4(color, 1.0);
    }
    color *= tonemap.x;
    if (tonemap.w != 0.0) {
        color = apply_tonemapping(color, tonemap.y, (uint)tonemap.z);
    }
    color = linear_to_srgb(color);
    if ((options.z & kSkyDeband) != 0u) {
        color += interleaved_gradient_noise(position.xy) * pixel.z;
    }
    return float4(color, 1.0);
}
