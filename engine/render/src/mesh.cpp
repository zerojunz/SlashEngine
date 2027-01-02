// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// Projections, the mesh shader's uniforms and its CPU twin (shade_mesh), which follows
// shaders/mesh.hlsl line for line in float math. pow is exp(y * ln(x)) through core/math, so the
// software device's meshes are the same pixels on every machine.

#include "checks.hpp"
#include "decal.hpp"
#include "mesh_shading.hpp"
#include "post_shading.hpp"
#include "reflection.hpp"
#include "sky_shading.hpp"
#include "vector_math.hpp"
#include "volumetric_fog.hpp"

#include "slash/core/math.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <string>

namespace slash::render {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

using detail::Float3;
using detail::Float4;

float dot3(const Float3& a, const Float3& b) {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

Float3 cross(const Float3& a, const Float3& b) {
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]),
            (a[0] * b[1]) - (a[1] * b[0])};
}

Float3 scale(const Float3& a, float s) {
    return {a[0] * s, a[1] * s, a[2] * s};
}

Float3 add(const Float3& a, const Float3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

Float3 xyz(const Float4& v) {
    return {v[0], v[1], v[2]};
}

Float3 sub(const Float3& a, const Float3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Float3 mul(const Float3& a, const Float3& b) {
    return {a[0] * b[0], a[1] * b[1], a[2] * b[2]};
}

float length(const Float3& a) {
    return std::sqrt(dot3(a, a));
}

Float3 normalize(const Float3& a) {
    return scale(a, 1.0F / length(a));
}

Float3 safe_normalize(const Float3& a, const Float3& fallback = {0.0F, 0.0F, 1.0F}) {
    const float len2 = dot3(a, a);
    if (!(len2 > 1e-16F) || !std::isfinite(len2)) {
        return fallback;
    }
    return scale(a, 1.0F / std::sqrt(len2));
}

Float3 orthogonal_fallback(const Float3& n) {
    const Float3 ref = std::abs(n[0]) < 0.9F ? Float3{1.0F, 0.0F, 0.0F} : Float3{0.0F, 1.0F, 0.0F};
    return safe_normalize(sub(ref, scale(n, dot3(ref, n))), {1.0F, 0.0F, 0.0F});
}

using detail::lerp;
using detail::lerp3;

float power(float x, float y) {
    if (!(x > 0.0F)) {
        return 0.0F;
    }
    return slash::exp(y * slash::ln(x));
}

float smoothstep(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0F, 1.0F);
    return t * t * (3.0F - (2.0F * t));
}

Float4 fog_process(const detail::MeshSceneUniforms& scene, const Float3& world) {
    const Float3 to_point = sub(world, {scene.camera[0], scene.camera[1], scene.camera[2]});
    const float distance = length(to_point);
    Float3 color{scene.fog_color[0], scene.fog_color[1], scene.fog_color[2]};
    const Float4& fog = scene.fog;
    if (fog[1] > 0.001F) {
        const Float3 view = distance > 0.0F ? scale(to_point, 1.0F / distance) : Float3{};
        const auto count = static_cast<std::size_t>(scene.camera[3]);
        for (std::size_t i = 0; i < count; ++i) {
            const detail::MeshLightUniforms& light = scene.lights.at(i);
            if (light.direction[3] == 0.0F) {
                const float amount =
                    power(std::max(dot3(view, normalize({light.direction[0], light.direction[1],
                                                         light.direction[2]})),
                                   0.0F),
                          8.0F);
                color = add(color, scale({light.color[0], light.color[1], light.color[2]},
                                         amount * fog[1]));
            }
        }
    }
    float amount = 0.0F;
    if (scene.fog_color[3] == 2.0F) {
        const float z = smoothstep(scene.fog_depth[0], scene.fog_depth[1], distance);
        amount = power(z, scene.fog_depth[2]) * fog[0];
    } else {
        amount = 1.0F - slash::exp(std::min(0.0F, -distance * fog[0]));
    }
    if (std::abs(fog[3]) >= 0.0001F) {
        amount = std::max(amount, 1.0F - slash::exp(std::min(0.0F, (world[1] - fog[2]) * fog[3])));
    }
    return {color[0], color[1], color[2], amount};
}

Float4 transform(const Mat4& m, const Float4& v) {
    Float4 out{};
    for (std::size_t row = 0; row < 4; ++row) {
        out.at(row) = (m.at(row) * v[0]) + (m.at(4 + row) * v[1]) + (m.at(8 + row) * v[2]) +
                      (m.at(12 + row) * v[3]);
    }
    return out;
}

Float3 transform3(const Mat4& m, const Float3& v) {
    const Float4 out = transform(m, {v[0], v[1], v[2], 0.0F});
    return {out[0], out[1], out[2]};
}

float schlick_fresnel(float u) {
    const float m = 1.0F - u;
    const float m2 = m * m;
    return m2 * m2 * m;
}

float d_ggx(float cos_theta_m, float alpha) {
    const float a = cos_theta_m * alpha;
    const float k = alpha / (1.0F - (cos_theta_m * cos_theta_m) + (a * a));
    return k * k * std::numbers::inv_pi_v<float>;
}

float v_ggx(float n_dot_l, float n_dot_v, float alpha) {
    return 0.5F / lerp(2.0F * n_dot_l * n_dot_v, n_dot_l + n_dot_v, alpha);
}

float d_ggx_anisotropic(float cos_theta_m, float alpha_x, float alpha_y, float cos_phi,
                        float sin_phi) {
    const float alpha2 = alpha_x * alpha_y;
    const Float3 v{alpha_y * cos_phi, alpha_x * sin_phi, alpha2 * cos_theta_m};
    const float w2 = alpha2 / dot3(v, v);
    return alpha2 * w2 * w2 * std::numbers::inv_pi_v<float>;
}

float v_ggx_anisotropic(float alpha_x, float alpha_y, float t_dot_v, float t_dot_l, float b_dot_v,
                        float b_dot_l, float n_dot_v, float n_dot_l) {
    const float lambda_v = n_dot_l * length({alpha_x * t_dot_v, alpha_y * b_dot_v, n_dot_v});
    const float lambda_l = n_dot_v * length({alpha_x * t_dot_l, alpha_y * b_dot_l, n_dot_l});
    return std::clamp(0.5F / (lambda_v + lambda_l), 0.0F, 1.0F);
}

struct Layers {
    float rim = 0.0F;
    float rim_tint = 0.0F;
    float clearcoat = 0.0F;
    float clearcoat_roughness = 0.0F;
    float anisotropy = 0.0F;
    Float3 albedo{};
    Float3 geometry{};
    Float3 tangent{};
    Float3 binormal{};
    bool transmittance = false;
    bool skin = false;
    bool enamel = false;
    Float4 transmittance_color{};
    float transmittance_depth = 0.0F;
    float transmittance_boost = 0.0F;
    bool skin_look = false;
    float skin_roughness_2 = 0.25F;
    float skin_lobe_mix = 0.85F;
    float cavity_factor = 1.0F;
    bool separate_diffuse_normal = false;
    Float3 diffuse_normal{};
};

struct LightSum {
    Float3 diffuse{};
    Float3 specular{};
};

void light_compute(const Float3& n, const Float3& l, const Float3& v, const Float3& light_color,
                   float attenuation, const Float3& f0, float roughness, float metallic,
                   float specular_amount, const Layers& layers, float transmittance_z,
                   LightSum& out) {
    const float n_dot_l = std::min(dot3(n, l), 1.0F);
    const float c_n_dot_l = std::max(n_dot_l, 0.0F);
    const float c_n_dot_v = std::max(dot3(n, v), 1e-4F);
    if (layers.transmittance) {
        const float d = 8.25F / layers.transmittance_depth * std::abs(transmittance_z);
        const float dd = -d * d;
        Float3 through{};
        if (layers.skin) {
            constexpr std::array<std::pair<Float3, float>, 6> kProfile{{
                {{0.233F, 0.455F, 0.649F}, 0.0064F},
                {{0.1F, 0.336F, 0.344F}, 0.0484F},
                {{0.118F, 0.198F, 0.0F}, 0.187F},
                {{0.113F, 0.007F, 0.007F}, 0.567F},
                {{0.358F, 0.004F, 0.0F}, 1.99F},
                {{0.078F, 0.0F, 0.0F}, 7.41F},
            }};
            for (const auto& [color, variance] : kProfile) {
                through = add(through, scale(color, slash::exp(dd / variance)));
            }
        } else if (layers.enamel) {
            through = scale(xyz(layers.transmittance_color), slash::exp(dd * 0.25F));
        } else {
            through = scale(xyz(layers.transmittance_color), slash::exp(dd));
        }
        out.diffuse = add(out.diffuse,
                          scale(mul(through, light_color),
                                layers.transmittance_color[3] *
                                    std::clamp(layers.transmittance_boost - n_dot_l, 0.0F, 1.0F) *
                                    std::numbers::inv_pi_v<float>));
    }
    if (layers.rim > 0.0F) {
        const float rim_light =
            power(std::max(1e-4F, 1.0F - c_n_dot_v), std::max(0.0F, (1.0F - roughness) * 16.0F));
        const Float3 tint = lerp3({1.0F, 1.0F, 1.0F}, layers.albedo, layers.rim_tint);
        out.diffuse = add(out.diffuse, scale(mul(tint, light_color), rim_light * layers.rim));
    }
    const Float3 h = normalize(add(v, l));
    const float c_n_dot_h = std::clamp(dot3(n, h), 0.0F, 1.0F);
    const float c_l_dot_h = std::clamp(dot3(l, h), 0.0F, 1.0F);
    if (!layers.skin_look && layers.clearcoat > 0.0F) {
        const float cc_n_dot_h = std::clamp(dot3(layers.geometry, h), 0.0F, 1.0F);
        const float dr = d_ggx(cc_n_dot_h, lerp(0.001F, 0.1F, layers.clearcoat_roughness));
        const float gr = 0.25F / ((c_l_dot_h * c_l_dot_h) + 1e-4F);
        const float fr = lerp(0.04F, 1.0F, schlick_fresnel(c_l_dot_h));
        const float clearcoat_brdf_nl = layers.clearcoat * gr * fr * dr * c_n_dot_l;
        out.specular = add(out.specular,
                           scale(light_color, clearcoat_brdf_nl * attenuation * specular_amount));
    }
    if (metallic < 1.0F) {
        const float dn_dot_l = layers.separate_diffuse_normal
                                   ? std::max(std::min(dot3(layers.diffuse_normal, l), 1.0F), 0.0F)
                                   : c_n_dot_l;
        const float dn_dot_v = layers.separate_diffuse_normal
                                   ? std::max(dot3(layers.diffuse_normal, v), 1e-4F)
                                   : c_n_dot_v;
        const float fd90_minus_1 = (2.0F * c_l_dot_h * c_l_dot_h * roughness) - 0.5F;
        const float fd_v = 1.0F + (fd90_minus_1 * schlick_fresnel(dn_dot_v));
        const float fd_l = 1.0F + (fd90_minus_1 * schlick_fresnel(dn_dot_l));
        const float diffuse_brdf_nl = std::numbers::inv_pi_v<float> * fd_v * fd_l * dn_dot_l;
        out.diffuse = add(out.diffuse, scale(light_color, diffuse_brdf_nl * attenuation));
    }
    if (layers.skin_look) {
        float spec1 = 0.0F;
        if (roughness > 0.0F) {
            const float a1 = roughness * roughness;
            spec1 = d_ggx(c_n_dot_h, a1) * v_ggx(c_n_dot_l, c_n_dot_v, a1);
        }
        float spec2 = 0.0F;
        if (layers.skin_roughness_2 > 0.0F) {
            const float a2 = layers.skin_roughness_2 * layers.skin_roughness_2;
            spec2 = d_ggx(c_n_dot_h, a2) * v_ggx(c_n_dot_l, c_n_dot_v, a2);
        }
        const float dg = lerp(spec1, spec2, layers.skin_lobe_mix) * layers.cavity_factor;
        if (dg > 0.0F) {
            const float c_l_dot_h5 = schlick_fresnel(c_l_dot_h);
            const float f90 = std::clamp(50.0F * f0[1], 0.0F, 1.0F);
            Float3 f{};
            for (std::size_t i = 0; i < 3; ++i) {
                f.at(i) = f0.at(i) + ((f90 - f0.at(i)) * c_l_dot_h5);
            }
            const Float3 specular_brdf_nl = scale(f, c_n_dot_l * dg);
            out.specular = add(out.specular, scale(mul(specular_brdf_nl, light_color),
                                                   attenuation * specular_amount));
        }
    } else if (roughness > 0.0F) {
        const float alpha_ggx = roughness * roughness;
        float d = 0.0F;
        float g = 0.0F;
        if (layers.anisotropy != 0.0F) {
            const float aspect = std::sqrt(1.0F - (layers.anisotropy * 0.9F));
            const float ax = alpha_ggx / aspect;
            const float ay = alpha_ggx * aspect;
            const Float3& t = layers.tangent;
            const Float3& b = layers.binormal;
            d = d_ggx_anisotropic(c_n_dot_h, ax, ay, dot3(t, h), dot3(b, h));
            g = v_ggx_anisotropic(ax, ay, dot3(t, v), dot3(t, l), dot3(b, v), dot3(b, l), c_n_dot_v,
                                  c_n_dot_l);
        } else {
            d = d_ggx(c_n_dot_h, alpha_ggx);
            g = v_ggx(c_n_dot_l, c_n_dot_v, alpha_ggx);
        }
        const float c_l_dot_h5 = schlick_fresnel(c_l_dot_h);
        const float f90 = std::clamp(50.0F * f0[1], 0.0F, 1.0F);
        Float3 f{};
        for (std::size_t i = 0; i < 3; ++i) {
            f.at(i) = f0.at(i) + ((f90 - f0.at(i)) * c_l_dot_h5);
        }
        const Float3 specular_brdf_nl = scale(f, c_n_dot_l * d * g);
        out.specular = add(
            out.specular, scale(mul(specular_brdf_nl, light_color), attenuation * specular_amount));
    }
}

float omni_attenuation(float distance, float inv_range, float decay) {
    float nd = distance * inv_range;
    nd *= nd;
    nd *= nd;
    nd = std::max(1.0F - nd, 0.0F);
    nd *= nd;
    return nd * power(std::max(distance, 0.0001F), -decay);
}

bool finite(std::initializer_list<float> values) {
    return std::ranges::all_of(values, [](float value) { return std::isfinite(value); });
}

bool finite(const std::array<float, 16>& matrix) {
    return std::ranges::all_of(matrix, [](float value) { return std::isfinite(value); });
}

Float4 channel_vector(TextureChannel channel) {
    switch (channel) {
    case TextureChannel::Red:
        return {1.0F, 0.0F, 0.0F, 0.0F};
    case TextureChannel::Green:
        return {0.0F, 1.0F, 0.0F, 0.0F};
    case TextureChannel::Blue:
        return {0.0F, 0.0F, 1.0F, 0.0F};
    case TextureChannel::Alpha:
        return {0.0F, 0.0F, 0.0F, 1.0F};
    case TextureChannel::Gray:
        break;
    }
    return {0.3333333F, 0.3333333F, 0.3333333F, 0.0F};
}

float smooth(float edge0, float edge1, float x) {
    if (edge0 == edge1) {
        return x < edge0 ? 0.0F : 1.0F;
    }
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0F, 1.0F);
    return t * t * (3.0F - (2.0F * t));
}

float filter_shadow(const detail::ShadowAtlas& atlas, float u, float v, float reference,
                    float texel, float taps, const Float4* clamp) {
    const auto tap = [&](float du, float dv) {
        float su = u + (du * texel);
        float sv = v + (dv * texel);
        if (clamp != nullptr) {
            su = std::clamp(su, (*clamp)[0], (*clamp)[2]);
            sv = std::clamp(sv, (*clamp)[1], (*clamp)[3]);
        }
        return atlas.compare(su, sv, reference);
    };
    float sum = tap(0.0F, 0.0F);
    if (taps > 12.0F) {
        sum += tap(2.0F, 0.0F) + tap(-2.0F, 0.0F) + tap(0.0F, 2.0F) + tap(0.0F, -2.0F);
        if (sum <= 0.000001F) {
            return 0.0F;
        }
        if (sum >= 4.999999F) {
            return 1.0F;
        }
        sum += tap(1.0F, 0.0F) + tap(-1.0F, 0.0F) + tap(0.0F, 1.0F) + tap(0.0F, -1.0F);
        sum += tap(1.0F, 1.0F) + tap(-1.0F, 1.0F) + tap(1.0F, -1.0F) + tap(-1.0F, -1.0F);
        return sum * (1.0F / 13.0F);
    }
    if (taps > 4.0F) {
        sum += tap(1.0F, 0.0F) + tap(-1.0F, 0.0F) + tap(0.0F, 1.0F) + tap(0.0F, -1.0F);
        return sum * (1.0F / 5.0F);
    }
    return sum;
}

float sample_shadow(const detail::ShadowAtlas& atlas, const Mat4& matrix, const Float3& point,
                    float texel, float taps, const Float4* clamp) {
    const Float4 at = transform(matrix, {point[0], point[1], point[2], 1.0F});
    return filter_shadow(atlas, at[0] / at[3], at[1] / at[3], std::clamp(at[2] / at[3], 0.0F, 1.0F),
                         texel, taps, clamp);
}

bool is_virtual(const detail::MeshShadowUniforms& u, std::size_t slot) {
    return u.virtual_shadow[0] == static_cast<float>(slot + 1);
}

float directional_shadow(const detail::MeshMaps& maps, std::size_t slot, const Float3& world,
                         const Float3& normal, const Float3& toward_light) {
    const detail::MeshShadowUniforms& u = *maps.uniforms;
    const detail::MeshDirectionalShadowUniforms& s = u.directional.at(slot);
    const float view_z = dot3(world, {u.camera_z[0], u.camera_z[1], u.camera_z[2]}) + u.camera_z[3];
    const Float3 base_bias = scale(normal, 1.0F - std::max(0.0F, -dot3(toward_light, normal)));
    const auto cascade = [&](std::size_t i) {
        return sample_shadow(maps.directional, s.matrices.at(i),
                             add(world, scale(base_bias, s.normal_bias.at(i))), s.options[1],
                             u.filters[0], nullptr);
    };
    const auto count = static_cast<std::size_t>(s.params[3]);
    const float depth_z = -view_z;
    float shadow = 1.0F;
    if (is_virtual(u, slot)) {
        if (const auto hit = detail::virtual_shadow_at(u, slot, world, base_bias)) {
            shadow = filter_shadow(maps.directional, hit->u, hit->v, hit->reference, s.options[1],
                                   u.filters[0], &hit->clamp);
        }
    } else if (count <= 1) {
        shadow = cascade(0);
    } else if (depth_z < s.splits.at(count - 1)) {
        std::size_t i = 0;
        while (i + 1 < count && !(depth_z < s.splits.at(i))) {
            ++i;
        }
        shadow = cascade(i);
        if (s.options[0] != 0.0F && i + 1 < count) {
            const float from = i == 0 ? 0.0F : s.splits.at(i - 1);
            shadow = lerp(shadow, cascade(i + 1), smooth(from, s.splits.at(i), depth_z));
        }
    }
    shadow = lerp(shadow, 1.0F, smooth(s.params[0], s.params[1], view_z));
    return lerp(1.0F, shadow, s.params[2]);
}

std::size_t omni_face(const detail::MeshPositionalShadowUniforms& s, const Float3& p) {
    const Float4 local = transform(s.light, {p[0], p[1], p[2], 1.0F});
    const float ax = std::abs(local[0]);
    const float ay = std::abs(local[1]);
    const float az = std::abs(local[2]);
    if (ax >= ay && ax >= az) {
        return local[0] > 0.0F ? 0 : 1;
    }
    if (ay >= az) {
        return local[1] < 0.0F ? 2 : 3;
    }
    return local[2] > 0.0F ? 4 : 5;
}

float positional_shadow(const detail::MeshMaps& maps, std::size_t slot, const Float3& world,
                        const Float3& normal) {
    const detail::MeshShadowUniforms& u = *maps.uniforms;
    const detail::MeshPositionalShadowUniforms& s = u.positional.at(slot);
    const Float3 to_light = sub({s.position[0], s.position[1], s.position[2]}, world);
    const float light_length = length(to_light);
    const float a_n_dot_l = std::abs(dot3(normal, scale(to_light, 1.0F / light_length)));
    const Float3 point = add(world, scale(normal, (1.0F - a_n_dot_l) * s.params[0] * light_length));
    std::size_t face = 0;
    const float taps = u.filters[1];
    if (s.params[3] > 1.5F) {
        face = omni_face(s, point);
    }
    const float shadow = sample_shadow(maps.positional, s.faces.at(face), point, s.params[2], taps,
                                       &s.rects.at(face));
    return lerp(1.0F, shadow, s.params[1]);
}

float shadow_thickness(const detail::MeshMaps& maps, bool directional, std::size_t slot,
                       const Float3& world, const Float3& normal, const Float3& geometry,
                       float fallback) {
    const detail::MeshShadowUniforms& u = *maps.uniforms;
    if (directional) {
        const detail::MeshDirectionalShadowUniforms& s = u.directional.at(slot);
        if (!(s.params[2] > 0.001F)) {
            return fallback;
        }
        const float depth_z =
            -(dot3(world, {u.camera_z[0], u.camera_z[1], u.camera_z[2]}) + u.camera_z[3]);
        const auto count = static_cast<std::size_t>(s.params[3]);
        std::size_t cascade = 0;
        while (cascade + 1 < count && !(depth_z < s.splits.at(cascade))) {
            ++cascade;
        }
        if (is_virtual(u, slot)) {
            const auto hit = detail::virtual_shadow_at(u, slot, world, {0.0F, 0.0F, 0.0F});
            if (!hit) {
                return fallback;
            }
            const Mat4& m = s.matrices.at(hit->level);
            const float range = 1.0F / length({m[2], m[6], m[10]});
            const auto moved = detail::virtual_shadow_at(
                u, slot, sub(world, scale(geometry, s.options[2] * range)), {0.0F, 0.0F, 0.0F});
            if (!moved || moved->level != hit->level) {
                return fallback;
            }
            return (moved->reference - maps.directional.depth(moved->u, moved->v)) * range;
        }
        const Mat4& m = s.matrices.at(cascade);
        const float range = 1.0F / length({m[2], m[6], m[10]});
        const Float3 p = sub(world, scale(geometry, s.options[2] * range));
        const Float4 at = transform(m, {p[0], p[1], p[2], 1.0F});
        const float caster = maps.directional.depth(at[0] / at[3], at[1] / at[3]);
        return ((at[2] / at[3]) - caster) * range;
    }
    const detail::MeshPositionalShadowUniforms& s = u.positional.at(slot);
    if (!(s.params[1] > 0.001F)) {
        return fallback;
    }
    const Float3 p = sub(world, scale(normal, s.light[3]));
    const std::size_t face = s.params[3] > 1.5F ? omni_face(s, p) : 0;
    const Mat4& m = s.faces.at(face);
    const Float4 at = transform(m, {p[0], p[1], p[2], 1.0F});
    const Float4& rect = s.rects.at(face);
    const float caster = maps.positional.depth(std::clamp(at[0] / at[3], rect[0], rect[2]),
                                               std::clamp(at[1] / at[3], rect[1], rect[3]));
    const Float3 row2{m[2], m[6], m[10]};
    const Float3 row3{m[3], m[7], m[11]};
    const float a = dot3(row2, row3) / dot3(row3, row3);
    const float b = m[14] - (a * m[15]);
    return at[3] - (b / (caster - a));
}

struct TerrainTexel {
    Float3 albedo{};
    float roughness = 1.0F;
    Float3 normal{0.0F, 1.0F, 0.0F};
    Float3 shape{0.0F, 1.0F, 0.0F};
};

Float4 depth_blended_weights(const Float4& splat, const Float4& bumps) {
    constexpr float kDh = 0.2F;
    Float4 h{};
    for (std::size_t i = 0; i < 4; ++i) {
        h.at(i) = (bumps.at(i) + splat.at(i)) * smoothstep(0.0F, 0.05F, splat.at(i));
    }
    Float4 d{};
    for (std::size_t i = 0; i < 4; ++i) {
        float highest = 0.0F;
        bool first = true;
        for (std::size_t j = 0; j < 4; ++j) {
            if (j != i) {
                highest = first ? h.at(j) : std::max(highest, h.at(j));
                first = false;
            }
        }
        d.at(i) = std::clamp(h.at(i) + kDh - highest, 0.0F, 1.0F);
    }
    return d;
}

TerrainTexel terrain_texel(const detail::MeshSurfaceUniforms& surface,
                           const std::array<Float4, detail::kMeshTextures>& texels) {
    const std::uint32_t flags = surface.options[3];
    const Float3 tint = xyz(texels[0]);
    const Float4& mapped = texels[2];
    if ((flags & detail::kMeshTerrainVirtual) != 0) {
        const Float4& ground = texels[3];
        const Float4& nr = texels[7];
        TerrainTexel out;
        out.albedo = (flags & detail::kMeshTerrainAlbedoSrgb) != 0
                         ? xyz(ground)
                         : detail::srgb_to_linear(xyz(ground));
        out.roughness = ground[3];
        const Float3 unpacked{(nr[0] * 2.0F) - 1.0F, (nr[2] * 2.0F) - 1.0F,
                              -((nr[1] * 2.0F) - 1.0F)};
        out.shape = normalize(
            {(mapped[0] * 2.0F) - 1.0F, (mapped[1] * 2.0F) - 1.0F, (mapped[2] * 2.0F) - 1.0F});
        out.normal =
            normalize({out.shape[0] + unpacked[0], out.shape[1], out.shape[2] + unpacked[2]});
        return out;
    }
    const Float4& splat = texels[1];
    std::array<Float3, 4> colors{};
    std::array<Float3, 4> normals{};
    Float4 bumps{};
    Float4 roughness{};
    for (std::size_t i = 0; i < 4; ++i) {
        const Float4& albedo_bump = texels.at(3 + i);
        const Float4 normal_roughness = (flags & (detail::kMeshTerrainNormals << i)) != 0
                                            ? texels.at(7 + i)
                                            : Float4{0.5F, 0.5F, 1.0F, 1.0F};
        const Float3 layer_rgb = (flags & (detail::kMeshTerrainAlbedoSrgb << i)) != 0
                                     ? xyz(albedo_bump)
                                     : detail::srgb_to_linear(xyz(albedo_bump));
        colors.at(i) =
            mul(layer_rgb, lerp3({1.0F, 1.0F, 1.0F}, tint, surface.terrain_opacity.at(i)));
        bumps.at(i) = albedo_bump[3];
        roughness.at(i) = normal_roughness[3];
        normals.at(i) = {(normal_roughness[0] * 2.0F) - 1.0F, (normal_roughness[2] * 2.0F) - 1.0F,
                         -((normal_roughness[1] * 2.0F) - 1.0F)};
    }
    const Float4 weights = (flags & detail::kMeshTerrainDepthBlending) != 0
                               ? depth_blended_weights(splat, bumps)
                               : splat;
    const float sum = std::max(weights[0] + weights[1] + weights[2] + weights[3], 1.0e-6F);
    TerrainTexel out;
    out.albedo = {};
    out.roughness = 0.0F;
    Float3 ground{};
    for (std::size_t i = 0; i < 4; ++i) {
        const float share = weights.at(i) / sum;
        out.albedo = add(out.albedo, scale(colors.at(i), share));
        out.roughness += roughness.at(i) * share;
        ground = add(ground, scale(normals.at(i), share));
    }
    out.shape = normalize(
        {(mapped[0] * 2.0F) - 1.0F, (mapped[1] * 2.0F) - 1.0F, (mapped[2] * 2.0F) - 1.0F});
    out.normal = normalize({out.shape[0] + ground[0], out.shape[1], out.shape[2] + ground[2]});
    return out;
}

Float3 frame_direction(const detail::MeshPixel& pixel, const Float3& v) {
    return normalize(add(add(scale(pixel.tangent, v[0]), scale(pixel.normal, v[1])),
                         scale(pixel.binormal, -v[2])));
}

}

std::array<float, 16> perspective(float fov_y, float aspect, float near, float far) {
    const Vec2f turn = slash::cos_sin(fov_y * (kPi / 180.0F) * 0.5F);
    const float cotangent = turn.x / turn.y;
    std::array<float, 16> m{};
    m[0] = cotangent / aspect;
    m[5] = cotangent;
    m[10] = near / (far - near);
    m[11] = -1.0F;
    m[14] = (near * far) / (far - near);
    return m;
}

std::array<float, 16> frustum(float tan_left, float tan_right, float tan_down, float tan_up,
                              float near, float far) {
    const float width = tan_right - tan_left;
    const float height = tan_up - tan_down;
    std::array<float, 16> m{};
    m[0] = 2.0F / width;
    m[5] = 2.0F / height;
    m[8] = (tan_right + tan_left) / width;
    m[9] = (tan_up + tan_down) / height;
    m[10] = near / (far - near);
    m[11] = -1.0F;
    m[14] = (near * far) / (far - near);
    return m;
}

std::array<float, 16> orthogonal(float size, float aspect, float near, float far) {
    std::array<float, 16> m{};
    m[0] = 2.0F / (size * aspect);
    m[5] = 2.0F / size;
    m[10] = 1.0F / (far - near);
    m[14] = far / (far - near);
    m[15] = 1.0F;
    return m;
}

std::array<float, 16> look_at(const std::array<float, 3>& eye, const std::array<float, 3>& target,
                              const std::array<float, 3>& up) {
    const Float3 z = normalize(sub(eye, target));
    const Float3 x = normalize(cross(up, z));
    const Float3 y = cross(z, x);
    const std::array<Float3, 3> axes{x, y, z};
    std::array<float, 16> m{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            m.at((column * 4) + row) = axes.at(row).at(column);
        }
        m.at(12 + row) = -dot3(axes.at(row), eye);
    }
    m[15] = 1.0F;
    return m;
}

std::optional<RenderMethod> parse_render_method(std::string_view name) {
    if (name == "forward_plus") {
        return RenderMethod::ForwardPlus;
    }
    if (name == "gl_compatibility") {
        return RenderMethod::Compatibility;
    }
    const auto index = static_cast<std::size_t>(std::ranges::find(kRenderMethodNames, name) -
                                                kRenderMethodNames.begin());
    if (index == kRenderMethodNames.size()) {
        return std::nullopt;
    }
    return static_cast<RenderMethod>(index);
}

float mesh_lod_threshold(const json::Value& rendering) {
    const json::Value* found = rendering.is_object() ? rendering.find("lod") : nullptr;
    found = found != nullptr && found->is_object() ? found->find("threshold_pixels") : nullptr;
    if (found != nullptr && found->is_number() && found->as_double() >= 0.0) {
        return static_cast<float>(found->as_double());
    }
    return 1.0F;
}

RayTracing3D ray_tracing(const json::Value& rendering) {
    RayTracing3D out;
    const json::Value* found = rendering.is_object() ? rendering.find("ray_tracing") : nullptr;
    if (found == nullptr || !found->is_object()) {
        return out;
    }
    const auto flag = [&](const char* key, bool& value) {
        if (const json::Value* v = found->find(key); v != nullptr && v->is_bool()) {
            value = v->as_bool();
        }
    };
    const auto count = [&](const char* key, std::uint32_t& value, double most) {
        if (const json::Value* v = found->find(key); v != nullptr && v->is_number()) {
            value = static_cast<std::uint32_t>(std::clamp(v->as_double(), 1.0, most));
        }
    };
    const auto most_samples = static_cast<double>(kMaxRayShadowSamples);
    flag("shadows", out.shadows);
    count("shadow_samples", out.shadow_samples, most_samples);
    flag("ambient_occlusion", out.ambient_occlusion);
    count("ambient_occlusion_samples", out.ambient_occlusion_samples, most_samples);
    flag("reflections", out.reflections);
    count("reflection_samples", out.reflection_samples, most_samples);
    flag("global_illumination", out.global_illumination);
    count("global_illumination_samples", out.global_illumination_samples, most_samples);
    flag("many_lights", out.many_lights);
    count("many_light_candidates", out.many_light_candidates, 32.0);
    count("many_light_samples", out.many_light_samples, 4.0);
    if (const json::Value* denoiser = found->find("denoiser");
        denoiser != nullptr && denoiser->is_string()) {
        out.denoiser = denoiser->as_string();
    }
    return out;
}

OcclusionCulling occlusion_culling(const json::Value& rendering) {
    OcclusionCulling out;
    const json::Value* found =
        rendering.is_object() ? rendering.find("occlusion_culling") : nullptr;
    if (found == nullptr || !found->is_object()) {
        return out;
    }
    if (const json::Value* use = found->find("enabled"); use != nullptr && use->is_bool()) {
        out.enabled = use->as_bool();
    }
    if (const json::Value* rays = found->find("rays_per_thread");
        rays != nullptr && rays->is_number() && rays->as_double() >= 1.0 &&
        rays->as_double() <= 65536.0) {
        out.rays_per_thread = static_cast<int>(rays->as_double());
    }
    if (const json::Value* jitter = found->find("jitter_projection");
        jitter != nullptr && jitter->is_bool()) {
        out.jitter = jitter->as_bool();
    }
    return out;
}

std::array<float, 16> Scene3D::perspective_default() {
    return perspective(75.0F, 1.0F, 0.05F, 4000.0F);
}

}

namespace slash::render::detail {

float srgb_to_linear_exact(float value) {
    return value < 0.04045F ? value * (1.0F / 12.92F)
                            : power((value + 0.055F) * (1.0F / 1.055F), 2.4F);
}

MeshCameraUniforms mesh_camera_uniforms(const Scene3D& scene) {
    const Mat4 view_projection = multiply(scene.projection, scene.camera);
    return {.view_projection = view_projection,
            .previous_view_projection = view_projection,
            .jitter = {}};
}

MeshInstanceUniforms mesh_instance_uniforms(const Mat4& transform, const Material3D& material) {
    return mesh_instance_uniforms(transform, material, transform);
}

MeshInstanceUniforms mesh_instance_uniforms(const Mat4& transform, const Material3D& material,
                                            const Mat4& previous) {
    MeshInstanceUniforms out;
    out.model = transform;
    out.previous_model = previous;
    const auto a = [&](std::size_t row, std::size_t column) {
        return transform.at((column * 4) + row);
    };
    std::array<float, 9> cofactor{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            const std::size_t r0 = (row + 1) % 3;
            const std::size_t r1 = (row + 2) % 3;
            const std::size_t c0 = (column + 1) % 3;
            const std::size_t c1 = (column + 2) % 3;
            cofactor.at((row * 3) + column) = (a(r0, c0) * a(r1, c1)) - (a(r0, c1) * a(r1, c0));
        }
    }
    const float determinant =
        (a(0, 0) * cofactor[0]) + (a(0, 1) * cofactor[1]) + (a(0, 2) * cofactor[2]);
    const float sign = determinant < 0.0F ? -1.0F : 1.0F;
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            out.normal_model.at((column * 4) + row) = cofactor.at((row * 3) + column) * sign;
        }
    }
    out.normal_model[15] = 1.0F;
    out.uv1 = {material.uv1_scale[0], material.uv1_scale[1], material.uv1_offset[0],
               material.uv1_offset[1]};
    out.lightmap_uv = material.lightmap.uv_rect;
    return out;
}

MeshVoxelGIUniforms voxel_gi_uniforms(const VoxelGIProbe& probe) {
    MeshVoxelGIUniforms out;
    const std::array<float, 12>& m = probe.to_cell;
    out.rows = {Float4{m[0], m[1], m[2], m[3]}, Float4{m[4], m[5], m[6], m[7]},
                Float4{m[8], m[9], m[10], m[11]}};
    const std::uint32_t levels =
        std::clamp<std::uint32_t>(probe.levels, 1, static_cast<std::uint32_t>(kMaxVoxelGILevels));
    out.size = {static_cast<float>(probe.size[0]), static_cast<float>(probe.size[1]),
                static_cast<float>(probe.size[2]), static_cast<float>(levels)};
    out.params = {probe.energy, probe.bias, probe.normal_bias, probe.blend_ambient ? 1.0F : 0.0F};
    for (std::size_t i = 0; i < levels; ++i) {
        const std::array<std::uint32_t, 3>& place = probe.placement.at(i);
        out.levels.at(i) = {static_cast<float>(place[0]), static_cast<float>(place[1]),
                            static_cast<float>(std::max<std::uint32_t>(place[2], 1)), 0.0F};
    }
    return out;
}

Material3D without_virtual_ground(const Material3D& material) {
    Material3D layered = material;
    layered.terrain.virtual_ground = {};
    layered.terrain.virtual_normal = {};
    layered.terrain.virtual_rect = TerrainShading{}.virtual_rect;
    return layered;
}

std::array<MaterialTexture, kMeshTextures> mesh_texture_slots(const Material3D& material) {
    std::array<MaterialTexture, kMeshTextures> slots{};
    if (material.shader != ShaderId::None) {
        std::copy(material.shader_textures.begin(), material.shader_textures.end(), slots.begin());
        slots[5] = {.texture = material.voxel_gi.atlas, .repeat = false};
        slots[10] = {.texture = material.lightmap.texture, .repeat = false};
        return slots;
    }
    if (!material.terrain.enabled) {
        slots[0] = material.albedo_texture;
        slots[1] = material.metallic_texture;
        slots[2] = material.roughness_texture;
        slots[3] = material.emission_texture;
        slots[4] = material.normal_texture;
        slots[5] = {.texture = material.voxel_gi.atlas, .repeat = false};
        slots[6] = material.skin.scatter_texture;
        slots[7] = material.skin.cavity_texture;
        slots[8] = material.skin.detail_normal_texture;
        slots[10] = {.texture = material.lightmap.texture, .repeat = false};
        return slots;
    }
    const TerrainShading& terrain = material.terrain;
    slots[0] = terrain.colormap;
    slots[1] = terrain.splatmap;
    slots[2] = terrain.normalmap;
    if (terrain.virtual_ground.texture != TextureId::None) {
        slots[3] = terrain.virtual_ground;
        slots[7] = terrain.virtual_normal;
        return slots;
    }
    for (std::size_t i = 0; i < 4; ++i) {
        slots.at(3 + i) = terrain.layers.at(i).albedo_bump;
        slots.at(7 + i) = terrain.layers.at(i).normal_roughness;
    }
    return slots;
}

std::array<float, 2> mesh_texture_uv(const MeshSurfaceUniforms& surface, std::size_t slot,
                                     std::array<float, 2> uv) {
    if ((surface.options[3] & kMeshTerrain) == 0) {
        if (slot == 8 && (surface.options[0] & kMeshDetailNormal) != 0) {
            return {uv[0] * surface.look_detail[1], uv[1] * surface.look_detail[1]};
        }
        return uv;
    }
    if (slot < 3) {
        return uv;
    }
    if ((surface.options[3] & kMeshTerrainVirtual) != 0) {
        if (slot != 3 && slot != 7) {
            return uv;
        }
        return {(uv[0] * surface.terrain_uv[0]) + surface.terrain_uv[2],
                (uv[1] * surface.terrain_uv[1]) + surface.terrain_uv[3]};
    }
    const float tiles = surface.terrain_uv.at((slot - 3) % 4);
    return {uv[0] * tiles, uv[1] * tiles};
}

SpatialUniforms spatial_uniforms(const Mat4& view, const Mat4& projection,
                                 const MeshInstanceUniforms& instance, const Material3D& material,
                                 std::uint32_t width, std::uint32_t height) {
    const auto to_floats = [](const std::array<double, 16>& m) {
        Mat4 out{};
        for (std::size_t i = 0; i < out.size(); ++i) {
            out.at(i) = static_cast<float>(m.at(i));
        }
        return out;
    };
    SpatialUniforms out;
    out.constants = material.shader_constants;
    out.model = instance.model;
    out.view = view;
    out.inv_view = to_floats(inverse_matrix(view));
    out.projection = projection;
    out.inv_projection = to_floats(inverse_matrix(projection));
    out.viewport = {static_cast<float>(width), static_cast<float>(height), 0.0F, 0.0F};
    const Mat4& m = instance.model;
    const float determinant = (m[0] * ((m[5] * m[10]) - (m[9] * m[6]))) -
                              (m[4] * ((m[1] * m[10]) - (m[9] * m[2]))) +
                              (m[8] * ((m[1] * m[6]) - (m[5] * m[2])));
    const float size = std::abs(determinant);
    out.normal_model = instance.normal_model;
    if (size > 0.0F) {
        for (float& value : out.normal_model) {
            value /= size;
        }
        out.normal_model[15] = 1.0F;
    }
    out.previous_model = instance.previous_model;
    return out;
}

SpatialUniforms spatial_uniforms(const Scene3D& scene, const Mat4& transform,
                                 const Material3D& material, std::uint32_t width,
                                 std::uint32_t height, const Mat4& previous) {
    return spatial_uniforms(scene.camera, scene.projection,
                            mesh_instance_uniforms(transform, material, previous), material, width,
                            height);
}

MeshSurfaceUniforms mesh_surface_uniforms(const Material3D& material, std::uint32_t layers) {
    MeshSurfaceUniforms out;
    out.albedo = material.albedo;
    out.emission = {material.emission[0], material.emission[1], material.emission[2],
                    material.emission_energy};
    out.surface = {material.metallic, material.roughness, material.specular, material.normal_scale};
    out.metallic_channel = channel_vector(material.metallic_channel);
    out.roughness_channel = channel_vector(material.roughness_channel);
    std::uint32_t flags = 0;
    if (material.unshaded) {
        flags |= kMeshUnshaded;
    }
    if (material.vertex_color_use_as_albedo) {
        flags |= kMeshVertexColorAlbedo;
    }
    if (material.transparency == Transparency::AlphaScissor) {
        flags |= kMeshAlphaScissor;
    }
    if (material.albedo_texture.texture != TextureId::None) {
        flags |= kMeshAlbedoTexture;
    }
    if (material.metallic_texture.texture != TextureId::None) {
        flags |= kMeshMetallicTexture;
    }
    if (material.roughness_texture.texture != TextureId::None) {
        flags |= kMeshRoughnessTexture;
    }
    if (material.emission_texture.texture != TextureId::None) {
        flags |= kMeshEmissionTexture;
    }
    if (material.normal_texture.texture != TextureId::None) {
        flags |= kMeshNormalMap;
    }
    if (!material.terrain.enabled) {
        if (material.skin.scatter_texture.texture != TextureId::None) {
            flags |= kMeshScatterTexture;
        }
        if (material.skin.cavity_texture.texture != TextureId::None) {
            flags |= kMeshCavityTexture;
        }
        if (material.skin.detail_normal_texture.texture != TextureId::None) {
            flags |= kMeshDetailNormal;
        }
        if (material.look == SurfaceLook::Eye) {
            out.look = {static_cast<float>(material.look), std::max(material.eye.ior, 1.0F),
                        std::max(material.eye.iris_radius_mm, 0.5F) * 0.001F,
                        std::max(material.eye.iris_depth_mm, 0.2F) * 0.001F};
            out.look_detail = {std::clamp(material.eye.pupil, 0.05F, 0.95F),
                               std::max(material.eye.limbus_mm, 0.05F) * 0.001F,
                               std::max(material.eye.radius_mm, 2.0F) * 0.001F,
                               (material.eye.iris_surface || material.eye.ior <= 1.0F) ? 1.0F
                                                                                       : 0.0F};
        } else if (material.look == SurfaceLook::Enamel) {
            out.look = {static_cast<float>(material.look), 0.22F, 1.0F, 0.0F};
            out.look_detail = {0.0F, 1.0F, 1.0F,
                               std::max(material.skin.scatter_distance_mm, 0.0F) * 0.001F};
        } else {
            out.look = {static_cast<float>(material.look),
                        std::clamp(material.skin.roughness_2, 0.0F, 1.0F),
                        std::clamp(material.skin.lobe_mix, 0.0F, 1.0F),
                        std::clamp(material.skin.cavity_strength, 0.0F, 1.0F)};
            out.look_detail = {std::max(material.skin.detail_normal_scale, 0.0F),
                               std::max(material.skin.detail_uv_scale, 0.001F),
                               std::max(material.skin.detail_fade_m, 0.001F),
                               std::max(material.skin.scatter_distance_mm, 0.0F) * 0.001F};
        }
    }
    if (material.cull == CullMode::Disabled) {
        flags |= kMeshSideCheck;
    }
    if (material.transparency != Transparency::Disabled) {
        flags |= kMeshHasAlpha;
    }
    if (material.disable_fog) {
        flags |= kMeshDisableFog;
    }
    if (material.lightmap.texture != TextureId::None && !material.terrain.enabled) {
        flags |= kMeshLightmap;
        out.lightmap = {material.lightmap.exposure, material.lightmap.bicubic ? 1.0F : 0.0F, 0.0F,
                        0.0F};
    } else if (material.capture.enabled && !material.terrain.enabled) {
        flags |= kMeshLightmapCapture;
        for (std::size_t i = 0; i < 9; ++i) {
            const std::array<float, 3>& c = material.capture.sh.at(i);
            out.capture.at(i) = {c[0], c[1], c[2], 0.0F};
        }
    } else if (const VoxelGIShading& gi = material.voxel_gi;
               gi.atlas != TextureId::None && !material.terrain.enabled) {
        const std::uint32_t count = std::min<std::uint32_t>(gi.count, 2);
        out.voxel_gi = {static_cast<float>(count), 0.0F, 0.0F, 0.0F};
        for (std::size_t i = 0; i < count; ++i) {
            out.voxel_gis.at(i) = voxel_gi_uniforms(gi.probes.at(i));
        }
    }
    out.lightmap[2] = std::max(material.rim, 0.0F);
    out.lightmap[3] = material.rim_tint;
    out.voxel_gi[1] = std::max(material.clearcoat, 0.0F);
    out.voxel_gi[2] = material.clearcoat_roughness;
    out.voxel_gi[3] = std::clamp(material.anisotropy, -1.0F, 1.0F);
    const float strength = std::clamp(material.subsurface, 0.0F, 1.0F);
    const bool is_skin_look = !material.terrain.enabled && material.look == SurfaceLook::Skin;
    out.subsurface = {(material.subsurface_skin || is_skin_look) ? -strength : strength,
                      std::max(material.transmittance_depth, 0.001F), material.transmittance_boost,
                      material.transmittance && strength > 0.0F ? 1.0F : 0.0F};
    out.transmittance = {srgb_to_linear_exact(material.transmittance_color[0]),
                         srgb_to_linear_exact(material.transmittance_color[1]),
                         srgb_to_linear_exact(material.transmittance_color[2]),
                         material.transmittance_color[3]};
    float threshold = material.shader != ShaderId::None ? 0.0F : material.alpha_scissor_threshold;
    if (material.transparency == Transparency::AlphaHash && material.shader == ShaderId::None) {
        flags |= kMeshAlphaScissor | kMeshAlphaHash;
        threshold = std::max(material.alpha_hash_scale, 1e-6F);
    }
    std::uint32_t terrain = 0;
    if (material.terrain.enabled) {
        flags |= kMeshAlphaScissor | kMeshHasAlpha;
        flags &= ~(kMeshEmissionTexture | kMeshNormalMap | kMeshAlphaHash | kMeshAlbedoTexture |
                   kMeshMetallicTexture | kMeshRoughnessTexture);
        threshold = 0.5F;
        terrain = kMeshTerrain;
        if (material.terrain.depth_blending) {
            terrain |= kMeshTerrainDepthBlending;
        }
        const auto resolution = static_cast<float>(material.terrain.resolution);
        if (material.terrain.virtual_ground.texture != TextureId::None) {
            terrain |= kMeshTerrainVirtual;
            terrain &= ~kMeshTerrainDepthBlending;
            const std::array<float, 4>& rect = material.terrain.virtual_rect;
            out.terrain_uv = {rect[0], rect[1], rect[2], rect[3]};
            out.options = {flags, same_bits<std::uint32_t>(threshold), layers, terrain};
            return out;
        }
        for (std::size_t i = 0; i < 4; ++i) {
            const TerrainLayer& layer = material.terrain.layers.at(i);
            if (layer.normal_roughness.texture != TextureId::None) {
                terrain |= kMeshTerrainNormals << i;
            }
            out.terrain_uv.at(i) = resolution / layer.uv_scale;
            out.terrain_opacity.at(i) = layer.colormap_opacity;
        }
    }
    out.options = {flags, same_bits<std::uint32_t>(threshold), layers, terrain};
    return out;
}

Float3 camera_place(const Mat4& c) {
    Float3 place{};
    for (std::size_t row = 0; row < 3; ++row) {
        const Float3 axis{c.at(row), c.at(4 + row), c.at(8 + row)};
        const float squared = dot3(axis, axis);
        place = add(place, scale(axis, -c.at(12 + row) / squared));
    }
    return place;
}

MeshSceneUniforms mesh_scene_uniforms(const Scene3D& scene) {
    MeshSceneUniforms out;
    const Mat4& c = scene.camera;
    const Float3 place = camera_place(c);
    out.camera = {place[0], place[1], place[2], 0.0F};
    const Mat4 clip = multiply(scene.projection, c);
    out.clip_rows = {Float4{clip[0], clip[4], clip[8], clip[12]},
                     Float4{clip[1], clip[5], clip[9], clip[13]},
                     Float4{clip[3], clip[7], clip[11], clip[15]}};
    out.view_rows = {Float4{c[0], c[4], c[8], c[12]}, Float4{c[1], c[5], c[9], c[13]},
                     Float4{c[2], c[6], c[10], c[14]}};
    if (const Ssao3D& ssao = scene.ssao;
        ssao.enabled && scene.method == RenderMethod::ForwardPlus) {
        out.ssao = {1.0F, ssao.light_affect, ssao.ao_channel_affect, 0.0F};
    }
    if (scene.ssr.enabled && scene.method == RenderMethod::ForwardPlus) {
        out.ssao[3] = 1.0F;
    }
    if (scene.method == RenderMethod::ForwardPlus && !scene.capture) {
        out.reflections = reflections_uniform(scene.reflections);
        out.voxel_gi = {1.0F, scene.voxel_gi_high_quality ? 1.0F : 0.0F, 0.0F, 0.0F};
    }
    const float energy = scene.ambient_energy;
    out.ambient = {srgb_to_linear_exact(scene.ambient[0]) * energy,
                   srgb_to_linear_exact(scene.ambient[1]) * energy,
                   srgb_to_linear_exact(scene.ambient[2]) * energy, 0.0F};
    out.tonemap = {scene.post.exposure, scene.post.white, static_cast<float>(scene.post.tonemapper),
                   color_stage(scene)};
    if (const Fog3D& fog = scene.fog; fog.enabled) {
        out.fog_color = {srgb_to_linear_exact(fog.light_color[0]) * fog.light_energy,
                         srgb_to_linear_exact(fog.light_color[1]) * fog.light_energy,
                         srgb_to_linear_exact(fog.light_color[2]) * fog.light_energy,
                         fog.depth ? 2.0F : 1.0F};
        out.fog = {fog.density, fog.sun_scatter, fog.height, fog.height_density};
        const float far = far_plane(scene.projection);
        const float end = fog.depth_end > 0.0F ? fog.depth_end : far;
        out.fog_depth = {std::min(fog.depth_begin, end - 0.001F), end, fog.depth_curve, 0.0F};
    }
    if (radiance_used(scene)) {
        const Radiance3D& radiance = scene.radiance;
        out.sky = {radiance.ambient ? 1.0F : 0.0F, radiance.reflections ? 1.0F : 0.0F,
                   scene.sky.energy, radiance.ambient_mix};
        const Mat4& o = scene.sky.orientation;
        out.sky_rows = {Float4{o[0], o[4], o[8], 0.0F}, Float4{o[1], o[5], o[9], 0.0F},
                        Float4{o[2], o[6], o[10], 0.0F}};
    }
    const std::vector<int> slots = shadow_slots(scene);
    const std::vector<int> rays = ray_shadow_slots(scene);
    std::size_t count = 0;
    for (std::size_t i = 0; i < lights_drawn(scene); ++i) {
        const Light3D& light = scene.lights[i];
        if (scene.method == RenderMethod::ForwardPlus && light.type != LightType::Directional) {
            continue;
        }
        out.lights.at(count++) = mesh_light_uniforms(light, slots.at(i), rays.at(i));
    }
    out.camera[3] = static_cast<float>(count);
    return out;
}

MeshLightUniforms mesh_light_uniforms(const Light3D& light, int shadow_slot, int ray_slot) {
    MeshLightUniforms packed;
    packed.position = {light.position[0], light.position[1], light.position[2],
                       1.0F / std::max(0.001F, light.range)};
    Float3 direction = normalize(light.direction);
    float type = 0.0F;
    if (light.type == LightType::Directional) {
        direction = scale(direction, -1.0F);
    } else {
        type = light.type == LightType::Omni ? 1.0F : 2.0F;
    }
    packed.direction = {direction[0], direction[1], direction[2], type};
    const float scaled = light.energy * kPi;
    const float specular =
        light.type == LightType::Directional ? light.specular : light.specular * 2.0F;
    packed.color = {srgb_to_linear_exact(light.color[0]) * scaled,
                    srgb_to_linear_exact(light.color[1]) * scaled,
                    srgb_to_linear_exact(light.color[2]) * scaled, specular};
    const Vec2f cone = slash::cos_sin(light.spot_angle * (kPi / 180.0F));
    packed.params = {light.attenuation, cone.x, 1.0F / light.spot_attenuation,
                     static_cast<float>(light.cull_mask & kRenderLayers)};
    packed.shadow = {static_cast<float>(shadow_slot), light.baked ? 1.0F : 0.0F,
                     light.volumetric_fog_energy, static_cast<float>(ray_slot + 1)};
    return packed;
}

std::size_t lights_drawn(const Scene3D& scene) {
    return scene.method == RenderMethod::Compatibility ? std::min(scene.lights.size(), kMaxLights3D)
                                                       : scene.lights.size();
}

Bounds mesh_bounds(std::span<const Vertex3D> vertices) {
    if (vertices.empty()) {
        return {};
    }
    Bounds bounds{.low = vertices[0].position, .high = vertices[0].position};
    for (const Vertex3D& vertex : vertices) {
        for (std::size_t i = 0; i < 3; ++i) {
            bounds.low.at(i) = std::min(bounds.low.at(i), vertex.position.at(i));
            bounds.high.at(i) = std::max(bounds.high.at(i), vertex.position.at(i));
        }
    }
    return bounds;
}

float mesh_draw_depth(const MeshDraw& draw, const Bounds& bounds, const Scene3D& scene) {
    const Float3 center = scale(add(bounds.low, bounds.high), 0.5F);
    const Float4 world = transform(draw.transform, {center[0], center[1], center[2], 1.0F});
    const Float4 seen = transform(scene.camera, world);
    return -seen[2];
}

namespace {

Result<void> check_vertices(std::span<const Vertex3D> vertices) {
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const Vertex3D& v = vertices[i];
        if (!finite({v.position[0], v.position[1], v.position[2], v.normal[0], v.normal[1],
                     v.normal[2], v.tangent[0], v.tangent[1], v.tangent[2], v.tangent[3], v.uv[0],
                     v.uv[1]})) {
            return make_error(ErrorCode::InvalidArgument,
                              "vertex " + std::to_string(i) + "'s numbers are finite");
        }
    }
    return {};
}

}

Result<void> check_mesh_vertices(std::span<const Vertex3D> vertices) {
    if (vertices.size() > kMaxMeshVertices) {
        return make_error(ErrorCode::InvalidArgument,
                          "a mesh has at most " + std::to_string(kMaxMeshVertices) +
                              " vertices, not " + std::to_string(vertices.size()));
    }
    return check_vertices(vertices);
}

Result<void> check_mesh(std::span<const Vertex3D> vertices, std::span<const std::uint32_t> indices,
                        std::span<const std::span<const std::uint32_t>> lods,
                        std::span<const float> lod_distances) {
    if (1 + lods.size() > kMaxMeshLods) {
        return make_error(ErrorCode::InvalidArgument,
                          "a mesh has at most " + std::to_string(kMaxMeshLods) +
                              " LOD levels including its base mesh, not " +
                              std::to_string(1 + lods.size()));
    }
    if (!lod_distances.empty()) {
        if (lod_distances.size() != lods.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "a mesh's lod_distances matches lods' size (" +
                                  std::to_string(lods.size()) + "), not " +
                                  std::to_string(lod_distances.size()));
        }
        for (std::size_t i = 0; i < lod_distances.size(); ++i) {
            if (!std::isfinite(lod_distances[i]) || lod_distances[i] < 0.0F) {
                return make_error(ErrorCode::InvalidArgument, "a mesh's LOD distance " +
                                                                  std::to_string(i + 1) +
                                                                  " is finite and at least 0");
            }
        }
    }
    std::size_t all_indices = indices.empty() ? vertices.size() : indices.size();
    for (std::size_t lod = 0; lod < lods.size(); ++lod) {
        const std::span<const std::uint32_t> lod_indices = lods[lod];
        all_indices += lod_indices.size();
        if (lod_indices.empty() || lod_indices.size() % 3 != 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "a mesh's LOD " + std::to_string(lod + 1) +
                                  " has a multiple of 3 indices, more than none, not " +
                                  std::to_string(lod_indices.size()));
        }
        for (std::size_t i = 0; i < lod_indices.size(); ++i) {
            if (lod_indices[i] >= vertices.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "index " + std::to_string(i) + " of LOD " +
                                      std::to_string(lod + 1) + " is " +
                                      std::to_string(lod_indices[i]) + ", past the mesh's " +
                                      std::to_string(vertices.size()) + " vertices");
            }
        }
    }
    if (all_indices > kMaxMeshIndices) {
        return make_error(ErrorCode::InvalidArgument,
                          "a mesh has at most " + std::to_string(kMaxMeshIndices) +
                              " indices with its LODs', not " + std::to_string(all_indices));
    }
    if (vertices.size() > kMaxMeshVertices) {
        return make_error(ErrorCode::InvalidArgument,
                          "a mesh has at most " + std::to_string(kMaxMeshVertices) +
                              " vertices, not " + std::to_string(vertices.size()));
    }
    if (indices.size() > kMaxMeshIndices) {
        return make_error(ErrorCode::InvalidArgument,
                          "a mesh has at most " + std::to_string(kMaxMeshIndices) +
                              " indices, not " + std::to_string(indices.size()));
    }
    const std::size_t corners = indices.empty() ? vertices.size() : indices.size();
    if (corners == 0 || corners % 3 != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          indices.empty()
                              ? "a mesh without indices has a multiple of 3 vertices, not " +
                                    std::to_string(vertices.size())
                              : "a mesh has a multiple of 3 indices, not " +
                                    std::to_string(indices.size()));
    }
    for (std::size_t i = 0; i < indices.size(); ++i) {
        if (indices[i] >= vertices.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "index " + std::to_string(i) + " is " + std::to_string(indices[i]) +
                                  ", past the mesh's " + std::to_string(vertices.size()) +
                                  " vertices");
        }
    }
    return check_vertices(vertices);
}

std::vector<std::uint32_t> mesh_index_buffer(std::size_t vertex_count,
                                             std::span<const std::uint32_t> indices,
                                             std::span<const std::span<const std::uint32_t>> lods,
                                             std::vector<IndexRange>& ranges) {
    std::vector<std::uint32_t> out;
    ranges.clear();
    if (indices.empty()) {
        out.resize(vertex_count);
        std::iota(out.begin(), out.end(), 0U);
    } else {
        out.assign(indices.begin(), indices.end());
    }
    ranges.push_back({.first = 0, .count = static_cast<std::uint32_t>(out.size())});
    for (const std::span<const std::uint32_t> lod : lods) {
        ranges.push_back({.first = static_cast<std::uint32_t>(out.size()),
                          .count = static_cast<std::uint32_t>(lod.size())});
        out.insert(out.end(), lod.begin(), lod.end());
    }
    return out;
}

Result<void> check_lod(std::uint32_t lod, std::size_t lod_count) {
    if (lod == kAutoLod) {
        return {};
    }
    if (lod > lod_count) {
        return make_error(ErrorCode::InvalidArgument, "a mesh with " + std::to_string(lod_count) +
                                                          " LODs has no LOD " +
                                                          std::to_string(lod));
    }
    return {};
}

Result<void> check_lod_bias(float lod_bias) {
    if (!std::isfinite(lod_bias) || lod_bias < 0.0F) {
        return make_error(ErrorCode::InvalidArgument, "a mesh's lod_bias is finite and at least 0");
    }
    return {};
}

Result<void> check_mesh_update(std::span<const Vertex3D> vertices, std::size_t count) {
    if (vertices.size() != count) {
        return make_error(ErrorCode::InvalidArgument,
                          "a mesh's new vertices are as many as it has, " + std::to_string(count) +
                              ", not " + std::to_string(vertices.size()));
    }
    return check_vertices(vertices);
}

Result<void> check_mesh_indices(std::span<const std::uint32_t> indices, std::size_t vertex_count) {
    if (indices.empty() || indices.size() % 3 != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "a mesh's new indices are a multiple of 3, more than none, not " +
                              std::to_string(indices.size()));
    }
    if (indices.size() > kMaxMeshIndices) {
        return make_error(ErrorCode::InvalidArgument,
                          "a mesh has at most " + std::to_string(kMaxMeshIndices) +
                              " indices, not " + std::to_string(indices.size()));
    }
    for (std::size_t i = 0; i < indices.size(); ++i) {
        if (indices[i] >= vertex_count) {
            return make_error(ErrorCode::InvalidArgument,
                              "index " + std::to_string(i) + " is " + std::to_string(indices[i]) +
                                  ", past the mesh's " + std::to_string(vertex_count) +
                                  " vertices");
        }
    }
    return {};
}

Result<void> check_scene(const Scene3D& scene) {
    if (!scene.pipeline_order.valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "a pipeline order must include each stage once after its dependencies");
    }
    if (!finite(scene.camera) || !finite(scene.projection) ||
        !finite({scene.ambient[0], scene.ambient[1], scene.ambient[2], scene.ambient_energy,
                 scene.mesh_lod_threshold})) {
        return make_error(ErrorCode::InvalidArgument,
                          "a scene's camera, projection and ambient light are finite");
    }
    if (const std::optional<PathTrace3D>& paths = scene.path_trace;
        paths && (paths->samples < 1 || paths->samples > kMaxPathSamples ||
                  paths->bounces > kMaxPathBounces)) {
        return make_error(ErrorCode::InvalidArgument,
                          "a path-traced frame takes 1 to " + std::to_string(kMaxPathSamples) +
                              " samples and up to " + std::to_string(kMaxPathBounces) + " bounces");
    }
    const auto directional = static_cast<std::size_t>(
        std::ranges::count(scene.lights, LightType::Directional, &Light3D::type));
    if (directional > kMaxDirectionalLights3D) {
        return make_error(ErrorCode::InvalidArgument,
                          "a scene takes up to " + std::to_string(kMaxDirectionalLights3D) +
                              " directional lights, not " + std::to_string(directional));
    }
    if (scene.lights.size() - directional > kMaxClusteredLights3D) {
        return make_error(ErrorCode::InvalidArgument,
                          "a scene takes up to " + std::to_string(kMaxClusteredLights3D) +
                              " omni and spot lights, not " +
                              std::to_string(scene.lights.size() - directional));
    }
    for (std::size_t i = 0; i < scene.lights.size(); ++i) {
        const Light3D& l = scene.lights[i];
        if (!finite({l.color[0], l.color[1], l.color[2], l.energy, l.specular, l.position[0],
                     l.position[1], l.position[2], l.direction[0], l.direction[1], l.direction[2],
                     l.range, l.attenuation, l.spot_angle, l.spot_attenuation})) {
            return make_error(ErrorCode::InvalidArgument,
                              "light " + std::to_string(i) + "'s numbers are finite");
        }
        if (l.type != LightType::Omni && dot3(l.direction, l.direction) == 0.0F) {
            return make_error(ErrorCode::InvalidArgument,
                              "light " + std::to_string(i) + " has a direction");
        }
        if (!finite({l.up[0], l.up[1], l.up[2], l.shadow_bias, l.shadow_normal_bias,
                     l.shadow_transmittance_bias, l.shadow_opacity, l.shadow_splits[0],
                     l.shadow_splits[1], l.shadow_splits[2], l.shadow_fade_start,
                     l.shadow_max_distance, l.shadow_pancake_size})) {
            return make_error(ErrorCode::InvalidArgument,
                              "light " + std::to_string(i) + "'s shadow numbers are finite");
        }
    }
    if (!valid_shadow_atlas_size(scene.shadows.directional_size) ||
        !valid_shadow_atlas_size(scene.shadows.positional_size)) {
        return make_error(ErrorCode::InvalidArgument,
                          "shadow atlases are powers of two from 256 to " +
                              std::to_string(kMaxTextureSize) + " texels across");
    }
    return check_decals(scene.decals);
}

Error unknown_mesh(MeshId mesh) {
    return make_error(ErrorCode::NotFound,
                      "no mesh " + std::to_string(static_cast<std::uint32_t>(mesh)));
}

Error not_spatial_shader(ShaderId shader) {
    return make_error(ErrorCode::InvalidArgument,
                      "shader " + std::to_string(static_cast<std::uint32_t>(shader)) +
                          " isn't a spatial shader made on this device");
}

Error no_scene() {
    return make_error(ErrorCode::InvalidArgument,
                      "draw_mesh needs a frame with a scene (Frame::scene)");
}

Result<void> check_previous_transform(const std::optional<Mat4>& previous) {
    if (previous &&
        !std::ranges::all_of(*previous, [](float value) { return std::isfinite(value); })) {
        return make_error(ErrorCode::InvalidArgument, "a mesh's previous transform is finite");
    }
    return {};
}

MeshCorner mesh_vertex(const MeshCameraUniforms& camera, const MeshInstanceUniforms& instance,
                       const Vertex3D& vertex) {
    return mesh_vertex(camera, instance, vertex, vertex.position);
}

MeshCorner mesh_vertex(const MeshCameraUniforms& camera, const MeshInstanceUniforms& instance,
                       const Vertex3D& vertex, const Float3& previous) {
    MeshCorner out;
    const Float4 world = transform(
        instance.model, {vertex.position[0], vertex.position[1], vertex.position[2], 1.0F});
    out.world = {world[0], world[1], world[2]};
    out.clip = transform(camera.view_projection, world);
    out.motion_clip = out.clip;
    out.motion_clip[0] -= camera.jitter[0] * out.clip[3];
    out.motion_clip[1] -= camera.jitter[1] * out.clip[3];
    out.previous_clip = transform(
        camera.previous_view_projection,
        transform(instance.previous_model, {previous[0], previous[1], previous[2], 1.0F}));
    const Float3 tangent{vertex.tangent[0], vertex.tangent[1], vertex.tangent[2]};
    const Float3 binormal = normalize(scale(cross(vertex.normal, tangent), vertex.tangent[3]));
    out.normal = normalize(transform3(instance.normal_model, vertex.normal));
    out.tangent = normalize(transform3(instance.normal_model, tangent));
    out.binormal = normalize(transform3(instance.normal_model, binormal));
    out.uv = {(vertex.uv[0] * instance.uv1[0]) + instance.uv1[2],
              (vertex.uv[1] * instance.uv1[1]) + instance.uv1[3]};
    constexpr float kByte = 255.0F;
    out.color = {
        static_cast<float>(vertex.rgba[0]) / kByte, static_cast<float>(vertex.rgba[1]) / kByte,
        static_cast<float>(vertex.rgba[2]) / kByte, static_cast<float>(vertex.rgba[3]) / kByte};
    out.uv2 = {(vertex.uv2[0] * instance.lightmap_uv[2]) + instance.lightmap_uv[0],
               (vertex.uv2[1] * instance.lightmap_uv[3]) + instance.lightmap_uv[1]};
    return out;
}

MeshCorner mesh_vertex(const MeshCameraUniforms& camera, const MeshInstanceUniforms& instance,
                       const GameCorner& corner, const Float3& previous_world) {
    MeshCorner out;
    const Float4 world{corner.world[0], corner.world[1], corner.world[2], 1.0F};
    out.world = corner.world;
    out.clip = transform(camera.view_projection, world);
    out.motion_clip = out.clip;
    out.motion_clip[0] -= camera.jitter[0] * out.clip[3];
    out.motion_clip[1] -= camera.jitter[1] * out.clip[3];
    out.previous_clip = transform(camera.previous_view_projection,
                                  {previous_world[0], previous_world[1], previous_world[2], 1.0F});
    out.normal = normalize(corner.normal);
    out.tangent = normalize(corner.tangent);
    out.binormal = normalize(corner.binormal);
    out.uv = corner.uv;
    out.color = corner.color;
    out.uv2 = {(corner.uv2[0] * instance.lightmap_uv[2]) + instance.lightmap_uv[0],
               (corner.uv2[1] * instance.lightmap_uv[3]) + instance.lightmap_uv[1]};
    return out;
}

Float4 sample_linear(const FloatImage& image, std::array<float, 2> uv) {
    if (image.width == 0 || image.height == 0 ||
        image.rgba.size() != std::size_t{image.width} * image.height * 4) {
        return {1.0F, 1.0F, 1.0F, 1.0F};
    }
    const auto texel = [&](float x, float y) {
        const auto column =
            static_cast<std::size_t>(std::clamp(x, 0.0F, static_cast<float>(image.width - 1)));
        const auto row =
            static_cast<std::size_t>(std::clamp(y, 0.0F, static_cast<float>(image.height - 1)));
        const std::size_t at = ((row * image.width) + column) * 4;
        return Float4{image.rgba[at], image.rgba[at + 1], image.rgba[at + 2], image.rgba[at + 3]};
    };
    const float x = (uv[0] * static_cast<float>(image.width)) - 0.5F;
    const float y = (uv[1] * static_cast<float>(image.height)) - 0.5F;
    const float x0 = std::floor(x);
    const float y0 = std::floor(y);
    const float tx = x - x0;
    const float ty = y - y0;
    const Float4 top_left = texel(x0, y0);
    const Float4 top_right = texel(x0 + 1.0F, y0);
    const Float4 bottom_left = texel(x0, y0 + 1.0F);
    const Float4 bottom_right = texel(x0 + 1.0F, y0 + 1.0F);
    Float4 color{};
    for (std::size_t channel = 0; channel < 4; ++channel) {
        const float top =
            top_left.at(channel) + ((top_right.at(channel) - top_left.at(channel)) * tx);
        const float bottom =
            bottom_left.at(channel) + ((bottom_right.at(channel) - bottom_left.at(channel)) * tx);
        color.at(channel) = top + ((bottom - top) * ty);
    }
    return color;
}

Float3 lightmap_light(const MeshSurfaceUniforms& surface, const FloatImage& image,
                      std::array<float, 2> uv) {
    Float3 light{};
    if (surface.lightmap[1] != 0.0F && image.width > 0 && image.height > 0) {
        const auto w0 = [](float a) {
            return (1.0F / 6.0F) * ((a * ((a * (-a + 3.0F)) - 3.0F)) + 1.0F);
        };
        const auto w1 = [](float a) {
            return (1.0F / 6.0F) * ((a * a * ((3.0F * a) - 6.0F)) + 4.0F);
        };
        const auto w2 = [](float a) {
            return (1.0F / 6.0F) * ((a * ((a * ((-3.0F * a) + 3.0F)) + 3.0F)) + 1.0F);
        };
        const auto w3 = [](float a) { return (1.0F / 6.0F) * (a * a * a); };
        const std::array<float, 2> size{static_cast<float>(image.width),
                                        static_cast<float>(image.height)};
        std::array<float, 2> iuv{};
        std::array<float, 2> g0{};
        std::array<float, 2> g1{};
        std::array<float, 2> h0{};
        std::array<float, 2> h1{};
        for (std::size_t axis = 0; axis < 2; ++axis) {
            const float at = (uv.at(axis) * size.at(axis)) + 0.5F;
            iuv.at(axis) = std::floor(at);
            const float f = at - iuv.at(axis);
            g0.at(axis) = w0(f) + w1(f);
            g1.at(axis) = w2(f) + w3(f);
            h0.at(axis) = -1.0F + (w1(f) / g0.at(axis));
            h1.at(axis) = 1.0F + (w3(f) / g1.at(axis));
        }
        const auto tap = [&](float hx, float hy) {
            return xyz(sample_linear(
                image, {(iuv[0] + hx - 0.5F) / size[0], (iuv[1] + hy - 0.5F) / size[1]}));
        };
        light = add(
            scale(add(scale(tap(h0[0], h0[1]), g0[0]), scale(tap(h1[0], h0[1]), g1[0])), g0[1]),
            scale(add(scale(tap(h0[0], h1[1]), g0[0]), scale(tap(h1[0], h1[1]), g1[0])), g1[1]));
    } else {
        light = xyz(sample_linear(image, uv));
    }
    return scale(light, surface.lightmap[0]);
}

Float3 capture_light(const MeshSurfaceUniforms& surface, const Float3& n) {
    const std::array<Float4, 9>& c = surface.capture;
    Float3 out{};
    for (std::size_t i = 0; i < 3; ++i) {
        float sum = 0.886227F * c[0].at(i);
        sum += 1.023327F * c[1].at(i) * n[1];
        sum += 1.023327F * c[2].at(i) * n[2];
        sum += 1.023327F * c[3].at(i) * n[0];
        sum += 0.858086F * c[4].at(i) * (n[0] * n[1]);
        sum += 0.858086F * c[5].at(i) * (n[1] * n[2]);
        sum += 0.247708F * c[6].at(i) * ((3.0F * n[2] * n[2]) - 1.0F);
        sum += 0.858086F * c[7].at(i) * (n[0] * n[2]);
        sum += 0.429043F * c[8].at(i) * ((n[0] * n[0]) - (n[1] * n[1]));
        out.at(i) = sum;
    }
    return out;
}

std::uint32_t range_mask(std::uint32_t word, std::uint32_t first, std::uint32_t end) {
    const auto at = static_cast<std::int64_t>(word) * 32;
    const std::int64_t low =
        std::clamp(static_cast<std::int64_t>(first) - at, std::int64_t{0}, std::int64_t{32});
    const std::int64_t high =
        std::clamp(static_cast<std::int64_t>(end) - at, std::int64_t{0}, std::int64_t{32});
    const std::uint32_t below_high = high >= 32 ? 0xFFFFFFFFU : (1U << high) - 1U;
    const std::uint32_t below_low = low >= 32 ? 0xFFFFFFFFU : (1U << low) - 1U;
    return below_high & ~below_low;
}

float alpha_hash_value(const Float3& cell) {
    constexpr float kLimit = 1073741824.0F;
    std::array<std::uint32_t, 3> v{};
    for (std::size_t i = 0; i < 3; ++i) {
        v.at(i) = (static_cast<std::uint32_t>(
                       static_cast<std::int32_t>(std::clamp(cell.at(i), -kLimit, kLimit))) *
                   1664525U) +
                  1013904223U;
    }
    const auto mix = [&] {
        v[0] += v[1] * v[2];
        v[1] += v[2] * v[0];
        v[2] += v[0] * v[1];
    };
    mix();
    for (std::uint32_t& lane : v) {
        lane ^= lane >> 16U;
    }
    mix();
    return static_cast<float>(v[0] >> 8U) * (1.0F / 16777216.0F);
}

float alpha_hash_threshold(const Float3& position, const Float3& dx, const Float3& dy,
                           float hash_scale) {
    const float delta_max = std::max(length(dx), length(dy));
    const float scaled = hash_scale * delta_max;
    float level = 64.0F;
    if (scaled > 0.0F && std::isfinite(scaled)) {
        int exponent = 0;
        const float mantissa = std::frexp(scaled, &exponent);
        level = static_cast<float>(-exponent) - (slash::ln(mantissa) / std::numbers::ln2_v<float>);
    } else if (std::isinf(scaled)) {
        level = -64.0F;
    }
    level = std::clamp(level, -64.0F, 64.0F);
    const float low = std::floor(level);
    const float lerp_factor = level - low;
    const float high = lerp_factor > 0.0F ? low + 1.0F : low;
    const auto noise = [&](float at_level) {
        const float scale = std::ldexp(1.0F, static_cast<int>(at_level));
        return alpha_hash_value({std::floor(scale * position[0]), std::floor(scale * position[1]),
                                 std::floor(scale * position[2])});
    };
    const float a_interp = ((1.0F - lerp_factor) * noise(low)) + (lerp_factor * noise(high));
    const float min_lerp = std::min(lerp_factor, 1.0F - lerp_factor);
    float threshold = 0.0F;
    if (a_interp < 1.0F - min_lerp) {
        threshold = a_interp < min_lerp
                        ? a_interp * a_interp / (2.0F * min_lerp * (1.0F - min_lerp))
                        : (a_interp - (0.5F * min_lerp)) / (1.0F - min_lerp);
    } else {
        threshold =
            1.0F - ((1.0F - a_interp) * (1.0F - a_interp) / (2.0F * min_lerp * (1.0F - min_lerp)));
    }
    return std::clamp(threshold, 0.00001F, 1.0F);
}

namespace {

template <typename AddLight>
void add_cluster_lights(const LightClusters& clusters, const MeshShadowUniforms& shadows,
                        const MeshPixel& pixel, const AddLight& add_light) {
    const std::uint32_t tile_x = std::min(pixel.x / kClusterSize, clusters.tiles_across - 1);
    const std::uint32_t tile_y = std::min(pixel.y / kClusterSize, clusters.tiles_down - 1);
    const std::uint32_t words = clusters.words;
    const std::size_t cell =
        ((std::size_t{tile_y} * clusters.tiles_across) + tile_x) * clusters.stride();
    const float depth =
        -(dot3(pixel.world, {shadows.camera_z[0], shadows.camera_z[1], shadows.camera_z[2]}) +
          shadows.camera_z[3]);
    const auto slice = static_cast<std::uint32_t>(std::clamp(
        depth * clusters.slices_per_depth, 0.0F, static_cast<float>(kClusterSlices - 1)));
    const std::uint32_t range = clusters.cells[cell + words + slice];
    const std::uint32_t first = range & 0xFFFFU;
    const std::uint32_t end = range >> 16U;
    for (std::uint32_t word = first >> 5U; word < (end + 31U) >> 5U; ++word) {
        std::uint32_t mask = clusters.cells[cell + word] & range_mask(word, first, end);
        while (mask != 0) {
            const auto bit = static_cast<std::uint32_t>(std::countr_zero(mask));
            mask &= mask - 1U;
            add_light(clusters.lights[(word * 32U) + bit]);
        }
    }
}

struct SurfacePixel {
    Float3 base{};
    float alpha = 1.0F;
    float metallic = 0.0F;
    float roughness = 0.0F;
    Float3 normal{};
    bool terrain = false;
    TerrainTexel ground;
};

std::optional<SurfacePixel> surface_pixel(const MeshSurfaceUniforms& surface,
                                          const MeshPixel& pixel, float view_distance = 0.0F) {
    const std::uint32_t flags = surface.options[0];
    if (pixel.game) {
        const GameSurface& game = *pixel.game;
        SurfacePixel out;
        out.alpha = (flags & kMeshHasAlpha) != 0 ? game.albedo[3] : 1.0F;
        if ((flags & kMeshAlphaScissor) != 0) {
            if (out.alpha < game.normal[3]) {
                return std::nullopt;
            }
            out.alpha = 1.0F;
        }
        out.base = xyz(game.albedo);
        out.metallic = game.material[0];
        out.roughness = game.material[1];
        out.normal = xyz(game.normal);
        return out;
    }
    Float4 color{};
    for (std::size_t i = 0; i < 4; ++i) {
        color.at(i) = surface.albedo.at(i) * pixel.texels[0].at(i);
    }
    if ((flags & kMeshVertexColorAlbedo) != 0) {
        for (std::size_t i = 0; i < 4; ++i) {
            color.at(i) *= pixel.color.at(i);
        }
    }
    SurfacePixel out;
    out.alpha = (flags & kMeshHasAlpha) != 0 ? color[3] : 1.0F;
    if ((flags & kMeshAlphaScissor) != 0) {
        const float threshold =
            (flags & kMeshAlphaHash) != 0 ? pixel.alpha_hash : same_bits<float>(surface.options[1]);
        if (out.alpha < threshold) {
            return std::nullopt;
        }
        out.alpha = 1.0F;
    }
    out.terrain = (surface.options[3] & kMeshTerrain) != 0;
    if (out.terrain) {
        out.ground = terrain_texel(surface, pixel.texels);
    }
    if (out.terrain) {
        out.base = mul(srgb_to_linear(xyz(surface.albedo)), out.ground.albedo);
    } else if ((flags & kMeshAlbedoTextureSrgb) != 0) {
        out.base = mul(srgb_to_linear(xyz(surface.albedo)), xyz(pixel.texels[0]));
        if ((flags & kMeshVertexColorAlbedo) != 0) {
            out.base = mul(out.base, srgb_to_linear(xyz(pixel.color)));
        }
    } else {
        out.base = srgb_to_linear({color[0], color[1], color[2]});
    }
    const auto dot4 = [](const Float4& a, const Float4& b) {
        return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]) + (a[3] * b[3]);
    };
    out.metallic = out.terrain
                       ? surface.surface[0]
                       : surface.surface[0] * dot4(pixel.texels[1], surface.metallic_channel);
    out.roughness = out.terrain
                        ? surface.surface[1] * out.ground.roughness
                        : surface.surface[1] * dot4(pixel.texels[2], surface.roughness_channel);
    Float3 normal = out.terrain ? frame_direction(pixel, out.ground.normal) : pixel.normal;
    if ((flags & kMeshSideCheck) != 0 && !pixel.front) {
        normal = scale(normal, -1.0F);
    }
    const bool is_skin = !out.terrain && surface.look[0] > 0.5F && surface.look[0] < 1.5F;
    float detail_scale = 0.0F;
    if (is_skin && (flags & kMeshDetailNormal) != 0 && surface.look_detail[0] > 0.0F) {
        const float fade_d = std::max(surface.look_detail[2], 1e-4F);
        const float fade = 1.0F - std::clamp((view_distance - fade_d) / fade_d, 0.0F, 1.0F);
        detail_scale = surface.look_detail[0] * fade;
    }
    if (detail_scale > 0.0F) {
        Float3 base_ts{0.0F, 0.0F, 1.0F};
        if ((flags & kMeshNormalMap) != 0) {
            Float3 mapped = xyz(pixel.texels[4]);
            mapped[0] = (mapped[0] * 2.0F) - 1.0F;
            mapped[1] = (mapped[1] * 2.0F) - 1.0F;
            mapped[2] = std::sqrt(
                std::max(0.0F, 1.0F - ((mapped[0] * mapped[0]) + (mapped[1] * mapped[1]))));
            base_ts = normalize(lerp3(base_ts, mapped, surface.surface[3]));
        }
        Float3 dn = xyz(pixel.texels[8]);
        dn[0] = (dn[0] * 2.0F) - 1.0F;
        dn[1] = (dn[1] * 2.0F) - 1.0F;
        dn[2] = std::sqrt(std::max(0.0F, 1.0F - ((dn[0] * dn[0]) + (dn[1] * dn[1]))));
        const Float3 detail_ts =
            normalize({dn[0] * detail_scale, dn[1] * detail_scale, std::max(dn[2], 1e-4F)});
        const Float3 t{base_ts[0], base_ts[1], base_ts[2] + 1.0F};
        const Float3 u{-detail_ts[0], -detail_ts[1], detail_ts[2]};
        const Float3 rnm = normalize(sub(scale(t, dot3(t, u)), scale(u, t[2])));
        const Float3 geom_n = normalize(normal);
        out.normal = normalize(add(add(scale(pixel.tangent, rnm[0]), scale(pixel.binormal, rnm[1])),
                                   scale(geom_n, rnm[2])));
    } else if ((flags & kMeshNormalMap) != 0) {
        Float3 mapped = xyz(pixel.texels[4]);
        mapped[0] = (mapped[0] * 2.0F) - 1.0F;
        mapped[1] = (mapped[1] * 2.0F) - 1.0F;
        mapped[2] =
            std::sqrt(std::max(0.0F, 1.0F - ((mapped[0] * mapped[0]) + (mapped[1] * mapped[1]))));
        const Float3 bent =
            add(add(scale(pixel.tangent, mapped[0]), scale(pixel.binormal, mapped[1])),
                scale(normal, mapped[2]));
        out.normal = normalize(lerp3(normal, bent, surface.surface[3]));
    } else {
        out.normal = normalize(normal);
    }
    return out;
}

}

EyeRefractResult eye_refract_uvs(const MeshSurfaceUniforms& surface, const Float3& camera_pos,
                                 const Float3& world, const Float3& normal, const Float3& tangent,
                                 std::array<float, 2> uv) {
    EyeRefractResult out;
    out.sclera_uv = {std::clamp(uv[0], 0.0F, 1.0F) * 0.5F, std::clamp(uv[1], 0.0F, 1.0F)};
    const Float3 geom_n = safe_normalize(normal, {0.0F, 0.0F, 1.0F});
    out.iris_normal = geom_n;
    const bool is_iris_surface = surface.look_detail[3] > 0.5F;
    const float pupil_r = std::clamp(surface.look_detail[0], 0.05F, 0.95F);
    if (is_iris_surface) {
        const float ix = (uv[0] - 0.75F) / 0.24F;
        const float iy = (uv[1] - 0.5F) / 0.48F;
        const float iris_r = std::sqrt((ix * ix) + (iy * iy));
        out.iris_uv = uv;
        out.iris_xy_mm = {ix * surface.look[2] * 1000.0F, iy * surface.look[2] * 1000.0F};
        out.limbus_t = 0.0F;
        out.pupil_mask = 1.0F - smoothstep(pupil_r - 0.02F, pupil_r + 0.02F, iris_r);
        out.on_cornea = false;
        return out;
    }

    const float r_eye = std::max(surface.look_detail[2], 0.002F);
    const float r_iris = std::max(surface.look[2], 0.0005F);
    const float iris_depth = std::max(surface.look[3], 0.0002F);
    const float limbus = std::max(surface.look_detail[1], 0.00005F);
    const float du = uv[0] - 0.5F;
    const float dv = uv[1] - 0.5F;
    const float xy_x = du * (4.0F * r_eye);
    const float xy_y = dv * (4.0F * r_eye);
    const float rho = std::sqrt((xy_x * xy_x) + (xy_y * xy_y));
    out.limbus_t = smoothstep(r_iris - (0.5F * limbus), r_iris + (0.5F * limbus), rho);
    out.on_cornea = rho <= (r_iris + (0.5F * limbus));

    const Float3 view_v = safe_normalize(sub(camera_pos, world), geom_n);
    const float eta = 1.0F / std::max(surface.look[1], 1.0001F);
    const float cos_i = std::clamp(dot3(view_v, geom_n), 0.0F, 1.0F);
    const float sin2_t = eta * eta * std::max(0.0F, 1.0F - (cos_i * cos_i));
    const float cos_t = std::sqrt(std::max(0.0F, 1.0F - sin2_t));
    const Float3 r_in = add(scale(view_v, -eta), scale(geom_n, (eta * cos_i) - cos_t));

    const float r_c = (7.8F / 6.0F) * r_iris;
    const float rho_clamped = std::min(rho, r_c * 0.99F);
    const float cos_a =
        std::sqrt(std::max(0.01F, 1.0F - ((rho_clamped * rho_clamped) / (r_c * r_c))));
    const Float3 t_raw = sub(tangent, scale(geom_n, dot3(tangent, geom_n)));
    const Float3 t_eye = safe_normalize(t_raw, orthogonal_fallback(geom_n));
    const Float3 b_eye = safe_normalize(cross(geom_n, t_eye), orthogonal_fallback(t_eye));
    const Float3 z_eye = safe_normalize(
        sub(sub(scale(geom_n, cos_a), scale(t_eye, xy_x / r_c)), scale(b_eye, xy_y / r_c)), geom_n);
    const Float3 x_eye =
        safe_normalize(sub(t_eye, scale(z_eye, dot3(t_eye, z_eye))), orthogonal_fallback(z_eye));
    const Float3 y_eye = safe_normalize(cross(z_eye, x_eye), b_eye);
    out.iris_normal = z_eye;

    const float z_join = std::sqrt(std::max((r_eye * r_eye) - (r_iris * r_iris), 0.0F));
    const float z_c = z_join - std::sqrt(std::max((r_c * r_c) - (r_iris * r_iris), 0.0F));
    const float z_apex = z_c + r_c;
    const float r_iris_out = std::max(0.0005F, r_iris - 0.00025F);
    const float margin = 0.0003F;
    const float r_s_safe = std::max(r_eye - margin, r_iris_out + 0.00005F);
    const float r_c_safe = std::max(r_c - margin, r_iris_out + 0.00005F);
    const float z_max_s =
        std::sqrt(std::max((r_s_safe * r_s_safe) - (r_iris_out * r_iris_out), 0.0F));
    const float z_max_c =
        z_c + std::sqrt(std::max((r_c_safe * r_c_safe) - (r_iris_out * r_iris_out), 0.0F));
    const float z_rim = std::min({z_apex - iris_depth - 0.0003F, z_max_s, z_max_c});
    const float z_center = std::min(z_rim + 0.0003F, z_apex - margin);
    const float z_surf = z_c + std::sqrt(std::max(0.0F, (r_c * r_c) - (rho_clamped * rho_clamped)));
    const float frac_r = std::min(rho / r_iris_out, 1.0F);
    const float z_iris_here = z_center + ((z_rim - z_center) * frac_r);
    const float z_local = std::max(0.0002F, z_surf - z_iris_here);

    const float step_t = z_local / std::max(-dot3(r_in, z_eye), 0.2F);
    const float iris_x = xy_x + (dot3(r_in, x_eye) * step_t);
    const float iris_y = xy_y + (dot3(r_in, y_eye) * step_t);
    out.iris_xy_mm = {iris_x * 1000.0F, iris_y * 1000.0F};
    const float nx = iris_x / r_iris;
    const float ny = iris_y / r_iris;
    const float iris_r = std::sqrt((nx * nx) + (ny * ny));
    out.pupil_mask = 1.0F - smoothstep(pupil_r - 0.02F, pupil_r + 0.02F, iris_r);
    out.iris_uv = {std::clamp(0.75F + (0.24F * nx), 0.505F, 0.995F),
                   std::clamp(0.5F + (0.48F * ny), 0.005F, 0.995F)};
    return out;
}

bool refract_dielectric(const Float3& direction, const Float3& normal, float ior,
                        Float3& out_direction, bool entering) {
    if (!(dot3(normal, normal) > 1e-16F) || !(dot3(direction, direction) > 1e-16F)) {
        return false;
    }
    const Float3 n = safe_normalize(normal, {0.0F, 0.0F, 1.0F});
    const Float3 d = safe_normalize(direction, {0.0F, 0.0F, -1.0F});
    const float cos_i = std::clamp(-dot3(d, n), 0.0F, 1.0F);
    const float clamped_ior = std::max(ior, 1.0001F);
    const float eta = entering ? (1.0F / clamped_ior) : clamped_ior;
    const float sin2_t = eta * eta * std::max(0.0F, 1.0F - (cos_i * cos_i));
    if (sin2_t >= 1.0F) {
        return false;
    }
    const float cos_t = std::sqrt(std::max(0.0F, 1.0F - sin2_t));
    out_direction = safe_normalize(add(scale(d, eta), scale(n, (eta * cos_i) - cos_t)), d);
    return true;
}

std::optional<PathSurface> path_surface(const MeshSurfaceUniforms& surface, const MeshPixel& pixel,
                                        float view_distance) {
    const std::optional<SurfacePixel> found = surface_pixel(surface, pixel, view_distance);
    if (!found) {
        return std::nullopt;
    }
    const std::uint32_t flags = surface.options[0];
    const bool is_skin = !found->terrain && surface.look[0] > 0.5F && surface.look[0] < 1.5F;
    const bool is_eye = !found->terrain && surface.look[0] > 1.5F && surface.look[0] < 2.5F;
    const bool is_enamel = !found->terrain && surface.look[0] > 2.5F && surface.look[0] < 3.5F;
    const bool is_iris_surface = is_eye && surface.look_detail[3] > 0.5F;
    const float cavity = is_skin && (flags & kMeshCavityTexture) != 0 ? pixel.texels[7][0] : 1.0F;
    const float cavity_factor = is_skin ? (1.0F - (surface.look[3] * (1.0F - cavity))) : 1.0F;
    const float scatter_scale =
        is_skin && (flags & kMeshScatterTexture) != 0 ? pixel.texels[6][0] : 1.0F;
    const float scatter_distance_m =
        (is_skin || is_enamel) && surface.subsurface[0] != 0.0F && surface.look_detail[3] > 0.0F
            ? (surface.look_detail[3] * scatter_scale)
            : 0.0F;

    Float3 base = found->base;
    float rough = found->roughness;
    bool two_lobe = is_skin;
    float rough2 = surface.look[1];
    float lobe_mix = surface.look[2];
    bool eye_dielectric = false;
    float eye_ior = 1.376F;

    if (is_eye) {
        if (is_iris_surface) {
            const EyeRefractResult er =
                eye_refract_uvs(surface, {}, pixel.world, pixel.normal, pixel.tangent, pixel.uv);
            base = lerp3(base, {0.02F, 0.02F, 0.02F}, er.pupil_mask);
            rough = 0.95F;
            two_lobe = false;
        } else {
            const float r_eye = std::max(surface.look_detail[2], 0.002F);
            const float r_iris = std::max(surface.look[2], 0.0005F);
            const float limbus = std::max(surface.look_detail[1], 0.00005F);
            const float du = pixel.uv[0] - 0.5F;
            const float dv = pixel.uv[1] - 0.5F;
            const float rho = std::sqrt((du * du) + (dv * dv)) * (4.0F * r_eye);
            if (rho <= (r_iris + (0.5F * limbus))) {
                eye_dielectric = true;
                eye_ior = std::max(surface.look[1], 1.0001F);
                rough = 0.02F;
            } else {
                rough = 0.18F;
                two_lobe = true;
                rough2 = 0.42F;
                lobe_mix = 0.85F;
            }
        }
    } else if (is_enamel) {
        rough = 0.22F;
    }

    PathSurface out{.base = base,
                    .alpha = found->alpha,
                    .metallic = found->metallic,
                    .roughness = rough,
                    .normal = found->normal,
                    .emitted = {},
                    .unshaded = (flags & kMeshUnshaded) != 0,
                    .skin_look = two_lobe,
                    .enamel_look = is_enamel,
                    .eye_dielectric = eye_dielectric,
                    .eye_ior = eye_ior,
                    .skin_roughness_2 = rough2,
                    .skin_lobe_mix = lobe_mix,
                    .cavity_factor = cavity_factor,
                    .scatter_distance_m = scatter_distance_m};
    if (!out.unshaded) {
        if ((flags & kMeshEmissionTextureSrgb) != 0) {
            Float3 emitted = srgb_to_linear(xyz(surface.emission));
            if ((flags & kMeshEmissionTexture) != 0) {
                emitted = add(emitted, xyz(pixel.texels[3]));
            }
            out.emitted = scale(emitted, surface.emission[3]);
        } else {
            Float3 emitted{surface.emission[0], surface.emission[1], surface.emission[2]};
            if ((flags & kMeshEmissionTexture) != 0) {
                emitted = add(emitted, xyz(pixel.texels[3]));
            }
            out.emitted = scale(srgb_to_linear(emitted), surface.emission[3]);
        }
    }
    return out;
}

LightResponse light_response(const Float3& n, const Float3& l, const Float3& v,
                             const Float3& light_color, float attenuation, const Float3& f0,
                             float roughness, float metallic, float specular_amount,
                             const PathSurface* skin) {
    LightSum sum;
    Layers layers{};
    if (skin != nullptr && skin->skin_look) {
        layers.skin_look = true;
        layers.skin_roughness_2 = skin->skin_roughness_2;
        layers.skin_lobe_mix = skin->skin_lobe_mix;
        layers.cavity_factor = skin->cavity_factor;
    }
    light_compute(n, l, v, light_color, attenuation, f0, roughness, metallic, specular_amount,
                  layers, 0.0F, sum);
    return {.diffuse = sum.diffuse, .specular = sum.specular};
}

float spot_cone(const MeshLightUniforms& light, const Float3& toward) {
    const float cone = light.params[1];
    const float scos = std::max(
        dot3(scale(toward, -1.0F), {light.direction[0], light.direction[1], light.direction[2]}),
        cone);
    const float rim = std::max(0.0001F, (1.0F - scos) / (1.0F - cone));
    return 1.0F - power(rim, light.params[2]);
}

std::optional<LightReach> light_reach(const MeshLightUniforms& light, const Float3& world) {
    const float type = light.direction[3];
    if (type == 0.0F) {
        return LightReach{
            .toward = normalize({light.direction[0], light.direction[1], light.direction[2]}),
            .distance = std::numeric_limits<float>::infinity(),
            .attenuation = 1.0F};
    }
    const Float3 to_light = sub({light.position[0], light.position[1], light.position[2]}, world);
    const float distance = length(to_light);
    if (!(distance > 0.0F)) {
        return std::nullopt;
    }
    const Float3 toward = scale(to_light, 1.0F / distance);
    float attenuation = omni_attenuation(distance, light.position[3], light.params[0]);
    if (type == 2.0F) {
        attenuation *= spot_cone(light, toward);
    }
    if (!(attenuation > 0.0F)) {
        return std::nullopt;
    }
    return LightReach{.toward = toward, .distance = distance, .attenuation = attenuation};
}

float light_falloff(const MeshLightUniforms& light, const Float3& world) {
    const Float3 to_light = sub({light.position[0], light.position[1], light.position[2]}, world);
    float attenuation = omni_attenuation(length(to_light), light.position[3], light.params[0]);
    if (light.direction[3] == 2.0F) {
        attenuation *= spot_cone(light, normalize(to_light));
    }
    return attenuation;
}

float ray_shadow(const MeshMaps& maps, std::size_t slot, std::uint32_t x, std::uint32_t y) {
    return maps.ray_shadows[(((std::size_t{y} * maps.ao_width) + x) * kMaxRayShadowLights) + slot];
}

std::optional<Float4> mesh_normal_roughness(const MeshSurfaceUniforms& surface,
                                            const MeshSceneUniforms& scene,
                                            const MeshPixel& pixel) {
    const float view_distance =
        length(sub({scene.camera[0], scene.camera[1], scene.camera[2]}, pixel.world));
    const std::optional<SurfacePixel> found = surface_pixel(surface, pixel, view_distance);
    if (!found) {
        return std::nullopt;
    }
    const Float3& n = found->normal;
    const Float3 view =
        normalize({dot3(xyz(scene.view_rows[0]), n), dot3(xyz(scene.view_rows[1]), n),
                   dot3(xyz(scene.view_rows[2]), n)});
    return Float4{(view[0] * 0.5F) + 0.5F, (view[1] * 0.5F) + 0.5F, (view[2] * 0.5F) + 0.5F,
                  found->roughness * (127.0F / 255.0F)};
}

std::optional<Float4> shade_mesh(const MeshSurfaceUniforms& surface, const MeshSceneUniforms& scene,
                                 const MeshMaps& maps, const MeshPixel& pixel, Float4* subsurface) {
    const std::uint32_t flags = surface.options[0];
    const float view_distance =
        length(sub({scene.camera[0], scene.camera[1], scene.camera[2]}, pixel.world));
    const std::optional<SurfacePixel> found = surface_pixel(surface, pixel, view_distance);
    if (!found) {
        return std::nullopt;
    }
    float alpha = found->alpha;
    const auto finish = [&](Float3 lit) {
        const bool fog_on = (flags & kMeshDisableFog) == 0;
        if (scene.volumetric_fog[0] != 0.0F && fog_on && maps.uniforms != nullptr) {
            Float4 fog{0.0F, 0.0F, 0.0F, 1.0F};
            if (scene.fog_color[3] != 0.0F) {
                const Float4 plain = fog_process(scene, pixel.world);
                fog = {plain[0] * plain[3], plain[1] * plain[3], plain[2] * plain[3],
                       1.0F - plain[3]};
            }
            const Float4& z = maps.uniforms->camera_z;
            const float depth = -((pixel.world[0] * z[0]) + (pixel.world[1] * z[1]) +
                                  (pixel.world[2] * z[2]) + z[3]);
            const Float4 volume =
                sample_fog_volume(maps.fog,
                                  {static_cast<std::uint32_t>(scene.fog_volume[0]),
                                   static_cast<std::uint32_t>(scene.fog_volume[1]),
                                   static_cast<std::uint32_t>(scene.fog_volume[2])},
                                  scene.volumetric_fog,
                                  {(static_cast<float>(pixel.x) + 0.5F) / scene.screen[0],
                                   (static_cast<float>(pixel.y) + 0.5F) / scene.screen[1]},
                                  depth);
            fog = {(fog[0] * volume[3]) + volume[0], (fog[1] * volume[3]) + volume[1],
                   (fog[2] * volume[3]) + volume[2], fog[3] * volume[3]};
            lit = add(scale(lit, fog[3]), {fog[0], fog[1], fog[2]});
        } else if (scene.fog_color[3] != 0.0F && fog_on) {
            const Float4 fogged = fog_process(scene, pixel.world);
            lit = lerp3(lit, {fogged[0], fogged[1], fogged[2]}, fogged[3]);
        }
        if (scene.tonemap[3] == 2.0F) {
            return Float4{lit[0], lit[1], lit[2], alpha};
        }
        Float3 exposed = scale(lit, scene.tonemap[0]);
        if (scene.tonemap[3] != 0.0F) {
            exposed =
                tonemap(exposed, scene.tonemap[1],
                        static_cast<Tonemapper>(static_cast<std::uint32_t>(scene.tonemap[2])));
        }
        const Float3 out = linear_to_srgb(exposed);
        return Float4{out[0], out[1], out[2], alpha};
    };
    const bool terrain = found->terrain;
    const TerrainTexel& ground = found->ground;
    Float3 emitted{};
    if ((flags & kMeshUnshaded) == 0 && pixel.game) {
        emitted = xyz(pixel.game->emission);
    } else if ((flags & kMeshUnshaded) == 0) {
        if ((flags & kMeshEmissionTextureSrgb) != 0) {
            emitted = srgb_to_linear(xyz(surface.emission));
            if ((flags & kMeshEmissionTexture) != 0) {
                emitted = add(emitted, xyz(pixel.texels[3]));
            }
            emitted = scale(emitted, surface.emission[3]);
        } else {
            emitted = {surface.emission[0], surface.emission[1], surface.emission[2]};
            if ((flags & kMeshEmissionTexture) != 0) {
                emitted = add(emitted, xyz(pixel.texels[3]));
            }
            emitted = scale(srgb_to_linear(emitted), surface.emission[3]);
        }
    }
    const Float3 geometry =
        terrain ? frame_direction(pixel, ground.shape) : normalize(pixel.normal);
    DecalSurface decaled{.base = found->base,
                         .normal = found->normal,
                         .ao = pixel.game ? pixel.game->material[3] : 1.0F,
                         .roughness = found->roughness,
                         .metallic = found->metallic,
                         .emitted = emitted};
    if (maps.decal_atlas != nullptr) {
        const bool flipped = (flags & kMeshSideCheck) != 0 && !pixel.front;
        apply_decals(scene, maps, pixel, surface.options[2],
                     flipped ? scale(geometry, -1.0F) : geometry, decaled);
    }
    Float3 base = decaled.base;
    if ((flags & kMeshUnshaded) != 0) {
        if (subsurface != nullptr) {
            const Float4 none = finish({});
            *subsurface = {none[0], none[1], none[2], surface.subsurface[0]};
        }
        return finish(base);
    }

    const float metallic = decaled.metallic;
    float roughness = decaled.roughness;
    const Float3& normal = decaled.normal;
    emitted = decaled.emitted;
    float ao = decaled.ao;
    float ao_light_affect = pixel.game ? pixel.game->emission[3] : 0.0F;
    const bool opaque = (flags & kMeshHasAlpha) == 0 || (flags & kMeshAlphaScissor) != 0;
    if (scene.ssao[0] != 0.0F && opaque && !maps.ao.empty()) {
        ao = std::min(ao, maps.ao[(std::size_t{pixel.y} * maps.ao_width) + pixel.x]);
        ao_light_affect +=
            (std::max(ao_light_affect, scene.ssao[1]) - ao_light_affect) * scene.ssao[2];
    }
    const float ao_direct = 1.0F + ((ao - 1.0F) * ao_light_affect);
    const bool traced = scene.screen[2] != 0.0F && opaque && !maps.ray_shadows.empty();
    Float4 ssr{0.0F, 0.0F, 0.0F, -1.0F};
    if (scene.ssao[3] != 0.0F && opaque && !maps.ssr.empty()) {
        const std::size_t at = ((std::size_t{pixel.y} * maps.ao_width) + pixel.x) * 4;
        ssr = {maps.ssr[at], maps.ssr[at + 1], maps.ssr[at + 2], maps.ssr[at + 3]};
    }
    const float specular = pixel.game ? pixel.game->material[2] : surface.surface[2];

    const Float3 cam_pos{scene.camera[0], scene.camera[1], scene.camera[2]};
    const Float3 view = normalize(sub(cam_pos, pixel.world));
    const bool is_skin_look =
        !pixel.game && !terrain && surface.look[0] > 0.5F && surface.look[0] < 1.5F;
    const bool is_eye_look =
        !pixel.game && !terrain && surface.look[0] > 1.5F && surface.look[0] < 2.5F;
    const bool is_enamel_look =
        !pixel.game && !terrain && surface.look[0] > 2.5F && surface.look[0] < 3.5F;
    const float cavity =
        is_skin_look && (flags & kMeshCavityTexture) != 0 ? pixel.texels[7][0] : 1.0F;
    const float cavity_factor = is_skin_look ? (1.0F - (surface.look[3] * (1.0F - cavity))) : 1.0F;
    float dielectric = is_skin_look ? 0.028F : (0.16F * specular * specular);
    bool two_lobe = is_skin_look;
    float rough2 = surface.look[1];
    float lobe_mix = surface.look[2];
    bool separate_diffuse_normal = false;
    Float3 diffuse_normal = normal;

    if (is_eye_look) {
        const EyeRefractResult er =
            eye_refract_uvs(surface, cam_pos, pixel.world, pixel.normal, pixel.tangent, pixel.uv);
        const bool is_iris_surface = surface.look_detail[3] > 0.5F;
        if (is_iris_surface) {
            base = lerp3(base, {0.02F, 0.02F, 0.02F}, er.pupil_mask);
            roughness = 0.95F;
            two_lobe = false;
        } else {
            Float3 iris_rgb =
                (flags & kMeshAlbedoTextureSrgb) != 0
                    ? mul(srgb_to_linear(xyz(surface.albedo)), xyz(pixel.eye_iris_texel))
                    : srgb_to_linear(mul(xyz(surface.albedo), xyz(pixel.eye_iris_texel)));
            if ((flags & kMeshVertexColorAlbedo) != 0) {
                iris_rgb = mul(iris_rgb, srgb_to_linear(xyz(pixel.color)));
            }
            iris_rgb = lerp3(iris_rgb, {0.02F, 0.02F, 0.02F}, er.pupil_mask);
            base = lerp3(iris_rgb, base, er.limbus_t);
            const float ior = std::max(surface.look[1], 1.0001F);
            const float r0 = (ior - 1.0F) / (ior + 1.0F);
            const float cornea_f0 = r0 * r0;
            dielectric = cornea_f0 + ((0.028F - cornea_f0) * er.limbus_t);
            roughness = 0.02F + ((0.18F - 0.02F) * er.limbus_t);
            two_lobe = true;
            rough2 = 0.02F + ((0.42F - 0.02F) * er.limbus_t);
            lobe_mix = 0.85F * er.limbus_t;
            separate_diffuse_normal = er.limbus_t < 1.0F;
            diffuse_normal = safe_normalize(lerp3(er.iris_normal, normal, er.limbus_t), normal);
        }
    } else if (is_enamel_look) {
        dielectric = 0.045F;
        roughness = 0.22F;
    }

    const Float3 f0 = lerp3({dielectric, dielectric, dielectric}, base, metallic);

    Layers layers{
        .rim = surface.lightmap[2],
        .rim_tint = surface.lightmap[3],
        .clearcoat = surface.voxel_gi[1],
        .clearcoat_roughness = surface.voxel_gi[2],
        .anisotropy = surface.voxel_gi[3],
        .albedo = base,
        .geometry = geometry,
        .transmittance = maps.clusters != nullptr && surface.subsurface[3] != 0.0F,
        .skin = !is_enamel_look && surface.subsurface[0] < 0.0F,
        .enamel = is_enamel_look,
        .transmittance_color = {surface.transmittance[0], surface.transmittance[1],
                                surface.transmittance[2],
                                surface.transmittance[3] * std::abs(surface.subsurface[0])},
        .transmittance_depth = surface.subsurface[1],
        .transmittance_boost = surface.subsurface[2],
        .skin_look = two_lobe,
        .skin_roughness_2 = rough2,
        .skin_lobe_mix = lobe_mix,
        .cavity_factor = cavity_factor,
        .separate_diffuse_normal = separate_diffuse_normal,
        .diffuse_normal = diffuse_normal};
    if (layers.anisotropy != 0.0F) {
        const Float3 tangent = normalize(pixel.tangent);
        const Float3 binormal = normalize(pixel.binormal);
        if (layers.anisotropy > 0.01F) {
            const float flow = ((128.0F / 255.0F) * 2.0F) - 1.0F;
            layers.tangent = normalize(add(tangent, scale(binormal, flow)));
            layers.binormal = normalize(add(scale(tangent, -flow), binormal));
        } else {
            layers.tangent = tangent;
            layers.binormal = binormal;
        }
    }

    LightSum light_sum;
    float light_alpha = pixel.game ? pixel.game->albedo[3] : alpha;
    bool discarded = false;
    const auto compute = [&](const Float3& toward, const Float3& light_color, float attenuation,
                             float specular_amount, bool directional, float rim_fade, float slot) {
        if (!pixel.game_light) {
            Layers lit = layers;
            lit.rim *= rim_fade;
            float transmittance_z = lit.transmittance_depth;
            if (lit.transmittance) {
                lit.transmittance_color[3] *= rim_fade;
                if (slot >= 0.0F && maps.uniforms != nullptr) {
                    transmittance_z =
                        shadow_thickness(maps, directional, static_cast<std::size_t>(slot),
                                         pixel.world, normal, geometry, transmittance_z);
                }
            }
            light_compute(normal, toward, view, light_color, attenuation, f0, roughness, metallic,
                          specular_amount, lit, transmittance_z, light_sum);
            return;
        }
        if (discarded) {
            return;
        }
        discarded = !pixel.game_light({.normal = normal,
                                       .toward = toward,
                                       .view = view,
                                       .color = light_color,
                                       .directional = directional,
                                       .attenuation = attenuation,
                                       .specular_amount = specular_amount,
                                       .albedo = base,
                                       .metallic = metallic,
                                       .roughness = roughness},
                                      light_sum.diffuse, light_sum.specular, light_alpha);
    };
    const bool lightmapped = (flags & kMeshLightmap) != 0;
    const bool captured = (flags & kMeshLightmapCapture) != 0;
    const auto add_light = [&](const MeshLightUniforms& light) {
        if ((static_cast<std::uint32_t>(light.params[3]) & surface.options[2]) == 0) {
            return;
        }
        const auto light_bits = static_cast<std::uint32_t>(light.shadow[1]);
        if ((light_bits & 1U) != 0 && lightmapped) {
            return;
        }
        const float type = light.direction[3];
        Float3 light_color{light.color[0], light.color[1], light.color[2]};
        if ((light_bits >> 1U) != 0 && maps.uniforms != nullptr) {
            const Float3 projected =
                projector_light(scene, maps, light_bits >> 1U, type == 2.0F, pixel.world);
            light_color = {light_color[0] * projected[0], light_color[1] * projected[1],
                           light_color[2] * projected[2]};
        }
        float slot = light.shadow[0];
        float traced_shadow = 1.0F;
        if (traced && light.shadow[3] > 0.0F) {
            traced_shadow =
                ray_shadow(maps, static_cast<std::size_t>(light.shadow[3]) - 1, pixel.x, pixel.y);
            slot = -1.0F;
        }
        if (type == 0.0F) {
            const Float3 toward =
                normalize({light.direction[0], light.direction[1], light.direction[2]});
            const float shadow = slot >= 0.0F && maps.uniforms != nullptr
                                     ? directional_shadow(maps, static_cast<std::size_t>(slot),
                                                          pixel.world, geometry, toward)
                                     : traced_shadow;
            compute(toward, light_color, shadow, light.color[3], true, 1.0F, light.shadow[0]);
            return;
        }
        const Float3 to_light =
            sub({light.position[0], light.position[1], light.position[2]}, pixel.world);
        const float distance = length(to_light);
        float attenuation = omni_attenuation(distance, light.position[3], light.params[0]);
        if (type == 2.0F) {
            attenuation *= spot_cone(light, normalize(to_light));
        }
        const float rim_fade = attenuation;
        if (slot >= 0.0F && maps.uniforms != nullptr) {
            attenuation *=
                positional_shadow(maps, static_cast<std::size_t>(slot), pixel.world, geometry);
        }
        attenuation *= traced_shadow;
        compute(normalize(to_light), light_color, attenuation, light.color[3], false, rim_fade,
                light.shadow[0]);
    };
    const auto count = static_cast<std::size_t>(scene.camera[3]);
    for (std::size_t i = 0; i < count && i < kMaxLights3D; ++i) {
        add_light(scene.lights.at(i));
    }
    if (!maps.restir.empty() && maps.clusters != nullptr) {
        const std::size_t at =
            ((std::size_t{pixel.y} * maps.ao_width) + pixel.x) * maps.restir_samples * 2;
        for (std::size_t s = 0; s < maps.restir_samples; ++s) {
            const float index = maps.restir[at + (s * 2)];
            if (index < 0.0F) {
                continue;
            }
            MeshLightUniforms light = maps.clusters->lights.at(static_cast<std::size_t>(index));
            const float weight =
                maps.restir[at + (s * 2) + 1] / static_cast<float>(maps.restir_samples);
            for (std::size_t c = 0; c < 3; ++c) {
                light.color.at(c) *= weight;
            }
            light.shadow[0] = -1.0F;
            light.shadow[3] = 0.0F;
            add_light(light);
        }
    } else if (maps.clusters != nullptr && maps.uniforms != nullptr) {
        add_cluster_lights(*maps.clusters, *maps.uniforms, pixel, add_light);
    }
    if (discarded) {
        return std::nullopt;
    }
    if (pixel.game_light && (flags & kMeshHasAlpha) != 0 && (flags & kMeshAlphaScissor) == 0) {
        alpha = light_alpha;
    }

    auto ambient_light = Float3{scene.ambient[0], scene.ambient[1], scene.ambient[2]};
    if (lightmapped) {
        ambient_light = pixel.lightmap;
    } else if (captured) {
        ambient_light = capture_light(surface, normal);
    }
    Float3 reflected{};
    Float3 reflected_skin2{};
    bool has_radiance_skin2 = false;
    if (maps.radiance != nullptr) {
        const auto to_sky = [&](const Float3& v) {
            return Float3{dot3(xyz(scene.sky_rows[0]), v), dot3(xyz(scene.sky_rows[1]), v),
                          dot3(xyz(scene.sky_rows[2]), v)};
        };
        if (scene.sky[1] != 0.0F) {
            Float3 bent = normal;
            if (layers.anisotropy != 0.0F) {
                const Float3& direction =
                    layers.anisotropy >= 0.0F ? layers.binormal : layers.tangent;
                const Float3 anisotropic_normal = cross(cross(direction, view), direction);
                bent = normalize(
                    lerp3(normal, anisotropic_normal,
                          std::abs(layers.anisotropy) * std::clamp(5.0F * roughness, 0.0F, 1.0F)));
            }
            Float3 ray = sub(scale(bent, 2.0F * dot3(bent, view)), view);
            ray = lerp3(ray, bent, roughness * roughness);
            const float horizon = std::min(1.0F + dot3(ray, normal), 1.0F);
            const Float4 texel =
                maps.radiance->sample(to_sky(ray), std::sqrt(roughness) * kRadianceMaxLevel);
            reflected = scale(srgb_to_linear(xyz(texel)), horizon * horizon * scene.sky[2]);
            if (layers.skin_look) {
                const float r2 = layers.skin_roughness_2;
                Float3 ray2 = sub(scale(normal, 2.0F * dot3(normal, view)), view);
                ray2 = lerp3(ray2, normal, r2 * r2);
                const float horizon2 = std::min(1.0F + dot3(ray2, normal), 1.0F);
                const Float4 texel2 =
                    maps.radiance->sample(to_sky(ray2), std::sqrt(r2) * kRadianceMaxLevel);
                reflected_skin2 =
                    scale(srgb_to_linear(xyz(texel2)), horizon2 * horizon2 * scene.sky[2]);
                has_radiance_skin2 = true;
            }
        }
        if (scene.sky[0] != 0.0F && !lightmapped && !captured) {
            const Float4 texel = maps.radiance->sample(to_sky(normal), kRadianceMaxLevel);
            ambient_light =
                lerp3(ambient_light, scale(srgb_to_linear(xyz(texel)), scene.sky[2]), scene.sky[3]);
        }
        if (scene.sky[1] != 0.0F && !layers.skin_look && layers.clearcoat > 0.0F) {
            const float coat_n_dot_v = std::max(dot3(geometry, view), 0.0001F);
            Float3 ray = sub(scale(geometry, 2.0F * dot3(geometry, view)), view);
            ray = lerp3(ray, geometry, layers.clearcoat_roughness * layers.clearcoat_roughness);
            const float fc = layers.clearcoat * (0.04F + (0.96F * schlick_fresnel(coat_n_dot_v)));
            ambient_light = scale(ambient_light, 1.0F - fc);
            reflected = scale(reflected, 1.0F - fc);
            const float horizon = std::min(1.0F + dot3(ray, normal), 1.0F);
            const float level =
                lerp(0.001F, 0.1F, std::sqrt(layers.clearcoat_roughness)) * kRadianceMaxLevel;
            const Float4 texel = maps.radiance->sample(to_sky(ray), level);
            reflected = add(reflected, scale(srgb_to_linear(xyz(texel)),
                                             horizon * horizon * fc * scene.sky[2]));
        }
    }
    if (opaque && !maps.sdfgi.empty() && !lightmapped && !captured) {
        const std::size_t at = ((std::size_t{pixel.y} * maps.ao_width) + pixel.x) * 8;
        const std::span<const float, 8> buffer(maps.sdfgi.subspan(at, 8));
        ambient_light = lerp3(ambient_light, {buffer[0], buffer[1], buffer[2]}, buffer[3]);
        reflected = lerp3(reflected, {buffer[4], buffer[5], buffer[6]}, buffer[7]);
    }
    if (scene.voxel_gi[0] != 0.0F && surface.voxel_gi[0] > 0.0F && pixel.voxel_gi != nullptr &&
        !lightmapped && !captured) {
        const VoxelGILight gi = trace_voxel_gis(surface, scene.voxel_gi[1] != 0.0F, *pixel.voxel_gi,
                                                pixel.world, normal, view, roughness);
        ambient_light = lerp3(ambient_light, xyz(gi.ambient), gi.ambient[3]);
        reflected = lerp3(reflected, xyz(gi.reflection), gi.reflection[3]);
    }
    if (scene.reflections[0] > 0.0F && !maps.probes.empty() && maps.probe_cubes != nullptr) {
        const ProbeLight probe =
            reflect_probes(maps.probes, *maps.probe_cubes, scene.reflections[2], pixel.world,
                           normal, view, roughness, surface.options[2]);
        const Float4& r = probe.reflection;
        const Float4& a = probe.ambient;
        for (std::size_t i = 0; i < 3; ++i) {
            if (r[3] > 0.0F) {
                reflected.at(i) =
                    r[3] < 1.0F ? (reflected.at(i) * (1.0F - r[3])) + r.at(i) : r.at(i);
            }
            if (a[3] > 0.0F && !lightmapped && !captured) {
                ambient_light.at(i) =
                    a[3] < 1.0F ? (ambient_light.at(i) * (1.0F - a[3])) + a.at(i) : a.at(i);
            }
        }
    }
    if (scene.screen[3] != 0.0F && opaque && !maps.gi.empty() && !lightmapped) {
        const std::size_t at = ((std::size_t{pixel.y} * maps.ao_width) + pixel.x) * 3;
        ambient_light = {maps.gi[at], maps.gi[at + 1], maps.gi[at + 2]};
    }
    ambient_light = scale(ambient_light, ao);
    float occlusion =
        ((ambient_light[0] * 0.3F) + (ambient_light[1] * 0.59F) + (ambient_light[2] * 0.11F)) *
        2.0F;
    occlusion = std::min(occlusion * 4.0F, 1.0F);
    const float reflective = (1.0F - roughness) * metallic;
    occlusion = std::max(std::min(reflective * occlusion * 10.0F, 1.0F), occlusion);
    const float n_dot_v = std::clamp(dot3(normal, view), 0.0F, 1.0F);
    const auto env_brdf = [&](float r_val) {
        const Float4 r{1.0F - r_val, (r_val * -0.0275F) + 0.0425F, (r_val * -0.572F) + 1.04F,
                       (r_val * 0.022F) - 0.04F};
        const float a004 =
            (std::min(r[0] * r[0], slash::exp(-9.28F * n_dot_v * std::numbers::ln2_v<float>)) *
             r[0]) +
            r[1];
        const float ex = (-1.04F * a004) + r[2];
        const float ey = (1.04F * a004) + r[3];
        const float eg = std::min(std::max(50.0F * f0[1], metallic), 1.0F);
        return Float3{(ex * f0[0]) + (ey * eg), (ex * f0[1]) + (ey * eg), (ex * f0[2]) + (ey * eg)};
    };
    const auto apply_env = [&](Float3 refl, float r_val) {
        const Float3 brdf = env_brdf(r_val);
        if (ssr[3] < 0.0F) {
            for (std::size_t i = 0; i < 3; ++i) {
                refl.at(i) *= occlusion * brdf.at(i);
            }
        } else {
            const float fade =
                smoothstep(0.0F, 1.0F, 1.0F - std::clamp((r_val - 0.6F) / 0.1F, 0.0F, 1.0F));
            const float cover = ssr[3] * fade;
            for (std::size_t i = 0; i < 3; ++i) {
                refl.at(i) *= occlusion;
                refl.at(i) = (refl.at(i) * (1.0F - cover)) + (ssr.at(i) * fade);
                refl.at(i) *= brdf.at(i);
            }
        }
        return refl;
    };
    if (layers.skin_look) {
        const Float3 lobe1 = apply_env(reflected, roughness);
        const Float3 lobe2 =
            apply_env(has_radiance_skin2 ? reflected_skin2 : reflected, layers.skin_roughness_2);
        reflected = scale(lerp3(lobe1, lobe2, layers.skin_lobe_mix), layers.cavity_factor);
    } else {
        reflected = apply_env(reflected, roughness);
    }

    ambient_light = scale(mul(ambient_light, base), 1.0F - metallic);
    const Float3 diffuse_light =
        mul(light_sum.diffuse, scale(scale(base, ao_direct), 1.0F - metallic));
    const Float3 specular_light = scale(light_sum.specular, ao_direct);
    const Float3 lit =
        add(add(add(add(diffuse_light, specular_light), reflected), emitted), ambient_light);
    if (subsurface != nullptr) {
        float sss_alpha = surface.subsurface[0];
        if ((is_skin_look || is_enamel_look) && surface.subsurface[0] != 0.0F &&
            surface.look_detail[3] > 0.0F) {
            const float scatter_scale =
                is_skin_look && (flags & kMeshScatterTexture) != 0 ? pixel.texels[6][0] : 1.0F;
            const float d_mm = surface.look_detail[3] * 1000.0F * scatter_scale;
            sss_alpha = d_mm > 0.0F ? -(2.0F + d_mm) : 0.0F;
        }
        const Float4 diffuse = finish(add(add(emitted, diffuse_light), ambient_light));
        *subsurface = {diffuse[0], diffuse[1], diffuse[2], sss_alpha};
    }
    return finish(lit);
}

}
