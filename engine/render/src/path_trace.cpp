#include "path_trace.hpp"

#include "slash/core/hash.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>

namespace slash::render::detail {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr std::uint32_t kLeafSize = 4;
constexpr std::uint32_t kRouletteBounce = 3;
constexpr float kMinBounceRoughness = 0.03F;
constexpr float kBurleyRMaxFactor = 19.860224F;

Float3 add(const Float3& a, const Float3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
Float3 sub(const Float3& a, const Float3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Float3 mul(const Float3& a, const Float3& b) {
    return {a[0] * b[0], a[1] * b[1], a[2] * b[2]};
}
Float3 scale(const Float3& a, float s) {
    return {a[0] * s, a[1] * s, a[2] * s};
}
float dot(const Float3& a, const Float3& b) {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}
Float3 cross(const Float3& a, const Float3& b) {
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]),
            (a[0] * b[1]) - (a[1] * b[0])};
}
Float3 normalize(const Float3& a) {
    const float length = std::sqrt(dot(a, a));
    return length > 0.0F ? scale(a, 1.0F / length) : Float3{0.0F, 1.0F, 0.0F};
}
float luminance(const Float3& c) {
    return (c[0] * 0.2126F) + (c[1] * 0.7152F) + (c[2] * 0.0722F);
}
Float3 xyz(const Float4& v) {
    return {v[0], v[1], v[2]};
}

struct Random {
    std::uint32_t seed = 0;
    std::uint32_t counter = 0;

    float next() {
        const std::uint32_t bits = lowbias32(seed ^ lowbias32(counter++));
        return static_cast<float>(bits >> 8U) * (1.0F / 16777216.0F);
    }
};

void basis(const Float3& n, Float3& t, Float3& b) {
    const float sign = n[2] >= 0.0F ? 1.0F : -1.0F;
    const float a = -1.0F / (sign + n[2]);
    const float c = n[0] * n[1] * a;
    t = {1.0F + (sign * n[0] * n[0] * a), sign * c, -sign * n[0]};
    b = {c, sign + (n[1] * n[1] * a), -n[1]};
}

Float3 from_basis(const Float3& local, const Float3& t, const Float3& b, const Float3& n) {
    return add(add(scale(t, local[0]), scale(b, local[1])), scale(n, local[2]));
}

Float3 sample_cosine(const Float3& n, float u1, float u2) {
    const float r = std::sqrt(u1);
    const Vec2f cs = slash::cos_sin(2.0F * kPi * u2);
    const Float3 local{r * cs.x, r * cs.y, std::sqrt(std::max(0.0F, 1.0F - u1))};
    Float3 t{};
    Float3 b{};
    basis(n, t, b);
    return normalize(from_basis(local, t, b, n));
}

Float3 sample_visible_normal(const Float3& n, const Float3& v, float alpha, float u1, float u2) {
    Float3 t{};
    Float3 b{};
    basis(n, t, b);
    const Float3 vl{dot(v, t), dot(v, b), dot(v, n)};
    const Float3 vh = normalize({alpha * vl[0], alpha * vl[1], vl[2]});
    const float lensq = (vh[0] * vh[0]) + (vh[1] * vh[1]);
    const Float3 t1 = lensq > 0.0F ? scale(Float3{-vh[1], vh[0], 0.0F}, 1.0F / std::sqrt(lensq))
                                   : Float3{1.0F, 0.0F, 0.0F};
    const Float3 t2 = cross(vh, t1);
    const float r = std::sqrt(u1);
    const Vec2f cs = slash::cos_sin(2.0F * kPi * u2);
    const float p1 = r * cs.x;
    float p2 = r * cs.y;
    const float s = 0.5F * (1.0F + vh[2]);
    p2 = ((1.0F - s) * std::sqrt(std::max(0.0F, 1.0F - (p1 * p1)))) + (s * p2);
    const Float3 nh = add(add(scale(t1, p1), scale(t2, p2)),
                          scale(vh, std::sqrt(std::max(0.0F, 1.0F - (p1 * p1) - (p2 * p2)))));
    const Float3 local = normalize({alpha * nh[0], alpha * nh[1], std::max(0.0F, nh[2])});
    return normalize(from_basis(local, t, b, n));
}

float ggx(float cos_theta, float alpha) {
    const float a = cos_theta * alpha;
    const float k = alpha / (1.0F - (cos_theta * cos_theta) + (a * a));
    return k * k / kPi;
}

float smith(float cos_theta, float alpha) {
    const float a2 = alpha * alpha;
    return 2.0F * cos_theta / (cos_theta + std::sqrt(a2 + ((1.0F - a2) * cos_theta * cos_theta)));
}

struct Box {
    Float3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
               std::numeric_limits<float>::max()};
    Float3 high{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                std::numeric_limits<float>::lowest()};

    void grow(const Float3& p) {
        for (std::size_t i = 0; i < 3; ++i) {
            low.at(i) = std::min(low.at(i), p.at(i));
            high.at(i) = std::max(high.at(i), p.at(i));
        }
    }
};

Float3 corner_position(const PathScene& scene, const PathTriangle& triangle, std::size_t i) {
    return scene.corners[triangle.corners.at(i)].world;
}

void build_node(PathScene& scene, std::vector<Float3>& centers, std::vector<std::uint32_t>& order,
                std::uint32_t node, std::uint32_t first, std::uint32_t count) {
    Box box;
    for (std::uint32_t i = first; i < first + count; ++i) {
        const PathTriangle& triangle = scene.triangles[order[i]];
        for (std::size_t c = 0; c < 3; ++c) {
            box.grow(corner_position(scene, triangle, c));
        }
    }
    scene.nodes[node].low = box.low;
    scene.nodes[node].high = box.high;
    if (count <= kLeafSize) {
        scene.nodes[node].first = first;
        scene.nodes[node].count = count;
        return;
    }
    Box spread;
    for (std::uint32_t i = first; i < first + count; ++i) {
        spread.grow(centers[order[i]]);
    }
    std::size_t axis = 0;
    for (std::size_t i = 1; i < 3; ++i) {
        if (spread.high.at(i) - spread.low.at(i) > spread.high.at(axis) - spread.low.at(axis)) {
            axis = i;
        }
    }
    const auto begin = order.begin() + static_cast<std::ptrdiff_t>(first);
    std::sort(begin, begin + static_cast<std::ptrdiff_t>(count),
              [&](std::uint32_t a, std::uint32_t b) {
                  const float ca = centers[a].at(axis);
                  const float cb = centers[b].at(axis);
                  return ca < cb || (ca == cb && a < b);
              });
    const std::uint32_t half = count / 2;
    const auto left = static_cast<std::uint32_t>(scene.nodes.size());
    scene.nodes.emplace_back();
    scene.nodes.emplace_back();
    scene.nodes[node].first = left;
    scene.nodes[node].count = 0;
    build_node(scene, centers, order, left, first, half);
    build_node(scene, centers, order, left + 1, first + half, count - half);
}

bool meets_box(const PathNode& node, const Float3& origin, const Float3& inverse, float limit,
               float& near) {
    float t0 = 0.0F;
    float t1 = limit;
    for (std::size_t i = 0; i < 3; ++i) {
        float a = (node.low.at(i) - origin.at(i)) * inverse.at(i);
        float b = (node.high.at(i) - origin.at(i)) * inverse.at(i);
        if (a > b) {
            std::swap(a, b);
        }
        if (std::isnan(a) || std::isnan(b)) {
            if (origin.at(i) < node.low.at(i) || origin.at(i) > node.high.at(i)) {
                return false;
            }
            continue;
        }
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1) {
            return false;
        }
    }
    near = t0;
    return true;
}

struct Crossing {
    float distance = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    bool front = true;
};
std::optional<Crossing> cross_triangle(const Float3& origin, const Float3& direction,
                                       const Float3& a, const Float3& b, const Float3& c) {
    const Float3 e1 = sub(b, a);
    const Float3 e2 = sub(c, a);
    const Float3 p = cross(direction, e2);
    const float det = dot(e1, p);
    if (det == 0.0F || !std::isfinite(det)) {
        return std::nullopt;
    }
    const float inverse = 1.0F / det;
    const Float3 s = sub(origin, a);
    const float u = dot(s, p) * inverse;
    if (u < 0.0F || u > 1.0F) {
        return std::nullopt;
    }
    const Float3 q = cross(s, e1);
    const float v = dot(direction, q) * inverse;
    if (v < 0.0F || u + v > 1.0F) {
        return std::nullopt;
    }
    const float t = dot(e2, q) * inverse;
    if (!(t > 0.0F)) {
        return std::nullopt;
    }
    return Crossing{.distance = t, .u = u, .v = v, .front = det < 0.0F};
}

enum class RayKind : std::uint8_t { Camera, Shadow };

MeshPixel pixel_at(const PathScene& scene, const PathTriangle& triangle, float u, float v,
                   bool front) {
    const MeshCorner& a = scene.corners[triangle.corners[0]];
    const MeshCorner& b = scene.corners[triangle.corners[1]];
    const MeshCorner& c = scene.corners[triangle.corners[2]];
    const float w = 1.0F - u - v;
    const auto blend3 = [&](const Float3& x, const Float3& y, const Float3& z) {
        return add(add(scale(x, w), scale(y, u)), scale(z, v));
    };
    MeshPixel pixel;
    pixel.world = blend3(a.world, b.world, c.world);
    pixel.normal = blend3(a.normal, b.normal, c.normal);
    pixel.tangent = blend3(a.tangent, b.tangent, c.tangent);
    pixel.binormal = blend3(a.binormal, b.binormal, c.binormal);
    for (std::size_t i = 0; i < 4; ++i) {
        pixel.color.at(i) = (a.color.at(i) * w) + (b.color.at(i) * u) + (c.color.at(i) * v);
    }
    pixel.uv = {(a.uv[0] * w) + (b.uv[0] * u) + (c.uv[0] * v),
                (a.uv[1] * w) + (b.uv[1] * u) + (c.uv[1] * v)};
    pixel.front = front;
    return pixel;
}

std::array<float, 2> uv_at(const PathScene& scene, const PathTriangle& triangle, float u, float v) {
    const MeshCorner& a = scene.corners[triangle.corners[0]];
    const MeshCorner& b = scene.corners[triangle.corners[1]];
    const MeshCorner& c = scene.corners[triangle.corners[2]];
    const float w = 1.0F - u - v;
    return {(a.uv[0] * w) + (b.uv[0] * u) + (c.uv[0] * v),
            (a.uv[1] * w) + (b.uv[1] * u) + (c.uv[1] * v)};
}

bool is_eye_shell_surface(const MeshSurfaceUniforms& surface) {
    return (surface.options[3] & kMeshTerrain) == 0 && surface.look[0] > 1.5F &&
           surface.look[0] < 2.5F && surface.look_detail[3] < 0.5F;
}

bool is_eye_cornea_uv(const MeshSurfaceUniforms& surface, std::array<float, 2> uv) {
    if (!is_eye_shell_surface(surface)) {
        return false;
    }
    const float r_eye = std::max(surface.look_detail[2], 0.002F);
    const float r_iris = std::max(surface.look[2], 0.0005F);
    const float limbus = std::max(surface.look_detail[1], 0.00005F);
    const float du = uv[0] - 0.5F;
    const float dv = uv[1] - 0.5F;
    const float rho = std::sqrt((du * du) + (dv * dv)) * (4.0F * r_eye);
    return rho <= (r_iris + (0.5F * limbus));
}

void sample_texels(const PathScene& scene, const PathTextures& textures, std::size_t draw,
                   std::array<float, 2> uv, MeshPixel& pixel) {
    const MeshSurfaceUniforms& surface = scene.draws[draw].surface;
    const bool eye_shell = is_eye_shell_surface(surface);
    for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
        if (slot == 0 && eye_shell) {
            pixel.texels.at(0) = textures.sample(
                draw, 0, {std::clamp(uv[0], 0.0F, 1.0F) * 0.5F, std::clamp(uv[1], 0.0F, 1.0F)});
            continue;
        }
        pixel.texels.at(slot) = textures.sample(draw, slot, mesh_texture_uv(surface, slot, uv));
    }
}

bool alpha_keeps(const PathScene& scene, const PathTextures& textures, std::uint32_t index,
                 const Crossing& crossing, std::uint32_t seed) {
    const std::optional<PathSurface> surface =
        path_surface_at(scene, textures, index, crossing.u, crossing.v, crossing.front);
    if (!surface) {
        return false;
    }
    if (surface->alpha >= 1.0F) {
        return true;
    }
    const float u =
        static_cast<float>(lowbias32(seed ^ lowbias32(index)) >> 8U) * (1.0F / 16777216.0F);
    return u < surface->alpha;
}

bool meets(const PathScene& scene, const PathTriangle& triangle, bool front, RayKind kind,
           std::uint32_t caster_mask) {
    const PathDraw& draw = scene.draws[triangle.draw];
    if (kind == RayKind::Shadow) {
        return draw.shadows != ShadowCasting::Off && (draw.layers & caster_mask) != 0;
    }
    if (draw.shadows == ShadowCasting::ShadowsOnly) {
        return false;
    }
    switch (draw.cull) {
    case CullMode::Back:
        return front;
    case CullMode::Front:
        return !front;
    default:
        return true;
    }
}

struct Found {
    std::uint32_t triangle = 0;
    Crossing crossing;
};

std::optional<Found> trace(const PathScene& scene, const PathTextures* textures,
                           const Float3& origin, const Float3& direction, float limit, RayKind kind,
                           std::uint32_t caster_mask, std::uint32_t seed) {
    if (scene.nodes.empty()) {
        return std::nullopt;
    }
    const Float3 inverse{1.0F / direction[0], 1.0F / direction[1], 1.0F / direction[2]};
    std::array<std::uint32_t, 64> stack{};
    std::size_t depth = 0;
    stack[depth++] = 0;
    std::optional<Found> best;
    float reach = limit;
    while (depth > 0) {
        const PathNode& node = scene.nodes[stack[--depth]];
        float near = 0.0F;
        if (!meets_box(node, origin, inverse, reach, near)) {
            continue;
        }
        if (node.count == 0) {
            float near_a = 0.0F;
            float near_b = 0.0F;
            const bool a = meets_box(scene.nodes[node.first], origin, inverse, reach, near_a);
            const bool b = meets_box(scene.nodes[node.first + 1], origin, inverse, reach, near_b);
            if (a && b) {
                const bool a_first = near_a <= near_b;
                stack.at(depth++) = node.first + (a_first ? 1 : 0);
                stack.at(depth++) = node.first + (a_first ? 0 : 1);
            } else if (a) {
                stack.at(depth++) = node.first;
            } else if (b) {
                stack.at(depth++) = node.first + 1;
            }
            continue;
        }
        for (std::uint32_t i = node.first; i < node.first + node.count; ++i) {
            const PathTriangle& triangle = scene.triangles[i];
            const std::optional<Crossing> crossing = cross_triangle(
                origin, direction, corner_position(scene, triangle, 0),
                corner_position(scene, triangle, 1), corner_position(scene, triangle, 2));
            if (!crossing || crossing->distance > reach ||
                (best && crossing->distance == reach && i > best->triangle)) {
                continue;
            }
            if (!meets(scene, triangle, crossing->front, kind, caster_mask)) {
                continue;
            }
            if (kind == RayKind::Shadow &&
                is_eye_cornea_uv(scene.draws[triangle.draw].surface,
                                 uv_at(scene, triangle, crossing->u, crossing->v))) {
                continue;
            }
            if (textures != nullptr && scene.draws[triangle.draw].alpha_tested &&
                !alpha_keeps(scene, *textures, i, *crossing, seed)) {
                continue;
            }
            if (kind == RayKind::Shadow) {
                return Found{.triangle = i, .crossing = *crossing};
            }
            if (!best || crossing->distance < reach || i < best->triangle) {
                best = Found{.triangle = i, .crossing = *crossing};
                reach = crossing->distance;
            }
        }
    }
    return best;
}

Float3 offset(const Float3& point, const Float3& face, const Float3& direction) {
    const float size = std::max({1.0F, std::abs(point[0]), std::abs(point[1]), std::abs(point[2])});
    const float amount = 1e-4F * size;
    return add(point, scale(face, dot(face, direction) >= 0.0F ? amount : -amount));
}

Float3 environment(const PathScene& scene, const PathTextures& textures, const Float3& direction) {
    if (!scene.environment_sky) {
        return scene.ambient;
    }
    const Float3 eye = normalize({dot(scene.to_sky[0], direction), dot(scene.to_sky[1], direction),
                                  dot(scene.to_sky[2], direction)});
    const SkyRay ray = sky_ray_toward(eye);
    const Float4 sky =
        shade_sky(scene.environment_uniforms, ray, textures.sky(true, ray.coords), 0.0F, 0.0F);
    const Float3 light = scale(xyz(sky), scene.environment_scale);
    return add(scale(scene.ambient, 1.0F - scene.sky_share), scale(light, scene.sky_share));
}

Float3 background(const PathScene& scene, const PathTextures& textures, float x, float y) {
    if (!scene.sky) {
        return xyz(scene.clear);
    }
    const SkyRay ray = sky_ray(scene.sky_uniforms, x, y);
    return xyz(shade_sky(scene.sky_uniforms, ray, textures.sky(false, ray.coords), x, y));
}

Float3 direct_light(const PathScene& scene, const PathTextures& textures, const PathDraw& draw,
                    const PathSurface& surface, const Float3& point, const Float3& face,
                    const Float3& v, const Float3& f0, bool specular_only, Random& random) {
    Float3 sum{};
    for (const PathLight& light : scene.lights) {
        if ((static_cast<std::uint32_t>(light.uniforms.params[3]) & draw.surface.options[2]) == 0) {
            continue;
        }
        const std::optional<LightReach> reach = light_reach(light.uniforms, point);
        if (!reach || dot(surface.normal, reach->toward) <= 0.0F) {
            continue;
        }
        float visible = 1.0F;
        if (light.shadow && light.shadow_opacity > 0.0F) {
            const Float3 from = offset(point, face, reach->toward);
            const float limit = std::isfinite(reach->distance) ? reach->distance * (1.0F - 1e-4F)
                                                               : std::numeric_limits<float>::max();
            const std::uint32_t seed = lowbias32(random.seed ^ lowbias32(random.counter++));
            if (trace(scene, &textures, from, reach->toward, limit, RayKind::Shadow,
                      light.caster_mask, seed)) {
                visible = 1.0F - light.shadow_opacity;
            }
        }
        if (visible <= 0.0F) {
            continue;
        }
        const LightResponse response =
            light_response(surface.normal, reach->toward, v, xyz(light.uniforms.color),
                           reach->attenuation * visible, f0, surface.roughness, surface.metallic,
                           light.uniforms.color[3], &surface);
        if (specular_only) {
            sum = add(sum, response.specular);
        } else {
            sum = add(sum, add(mul(response.diffuse, scale(surface.base, 1.0F - surface.metallic)),
                               response.specular));
        }
    }
    return sum;
}

Float3 direct_diffuse_light(const PathScene& scene, const PathTextures& textures,
                            const PathDraw& draw, const Float3& point, const Float3& face,
                            const Float3& n, Random& random) {
    Float3 sum{};
    for (const PathLight& light : scene.lights) {
        if ((static_cast<std::uint32_t>(light.uniforms.params[3]) & draw.surface.options[2]) == 0) {
            continue;
        }
        const std::optional<LightReach> reach = light_reach(light.uniforms, point);
        if (!reach) {
            continue;
        }
        const float n_dot_l = dot(n, reach->toward);
        if (n_dot_l <= 0.0F) {
            continue;
        }
        float visible = 1.0F;
        if (light.shadow && light.shadow_opacity > 0.0F) {
            const Float3 from = offset(point, face, reach->toward);
            const float limit = std::isfinite(reach->distance) ? reach->distance * (1.0F - 1e-4F)
                                                               : std::numeric_limits<float>::max();
            const std::uint32_t seed = lowbias32(random.seed ^ lowbias32(random.counter++));
            if (trace(scene, &textures, from, reach->toward, limit, RayKind::Shadow,
                      light.caster_mask, seed)) {
                visible = 1.0F - light.shadow_opacity;
            }
        }
        if (visible <= 0.0F) {
            continue;
        }
        sum = add(sum,
                  scale(xyz(light.uniforms.color), (reach->attenuation * visible * n_dot_l) / kPi));
    }
    return sum;
}

float burley_profile_f(float r, float d) {
    if (!(d > 0.0F)) {
        return 0.0F;
    }
    const float rs = std::max(r, 1e-6F);
    return (slash::exp(-rs / d) + slash::exp(-rs / (3.0F * d))) / (8.0F * kPi * d * rs);
}

struct ProbeResult {
    Found chosen;
    std::uint32_t count = 0;
};

ProbeResult trace_same_surface(const PathScene& scene, const PathTextures& textures,
                               std::uint32_t target_surface, const Float3& origin,
                               const Float3& direction, float limit, std::uint32_t probe_seed) {
    ProbeResult result;
    if (scene.nodes.empty() || !(limit > 0.0F)) {
        return result;
    }
    const Float3 inverse{1.0F / direction[0], 1.0F / direction[1], 1.0F / direction[2]};
    std::array<std::uint32_t, 64> stack{};
    std::size_t depth = 0;
    stack[depth++] = 0;
    while (depth > 0) {
        const PathNode& node = scene.nodes[stack[--depth]];
        float near = 0.0F;
        if (!meets_box(node, origin, inverse, limit, near)) {
            continue;
        }
        if (node.count == 0) {
            stack.at(depth++) = node.first;
            stack.at(depth++) = node.first + 1;
            continue;
        }
        for (std::uint32_t i = node.first; i < node.first + node.count; ++i) {
            const PathTriangle& triangle = scene.triangles[i];
            const PathDraw& draw = scene.draws[triangle.draw];
            if (draw.surface_id != target_surface) {
                continue;
            }
            const std::optional<Crossing> crossing = cross_triangle(
                origin, direction, corner_position(scene, triangle, 0),
                corner_position(scene, triangle, 1), corner_position(scene, triangle, 2));
            if (!crossing || crossing->distance >= limit) {
                continue;
            }
            if (draw.alpha_tested && !alpha_keeps(scene, textures, i, *crossing, probe_seed)) {
                continue;
            }
            ++result.count;
            const float u =
                static_cast<float>(lowbias32(probe_seed ^ lowbias32(result.count)) >> 8U) *
                (1.0F / 16777216.0F);
            if (result.count == 1 || u * static_cast<float>(result.count) < 1.0F) {
                result.chosen = Found{.triangle = i, .crossing = *crossing};
            }
        }
    }
    return result;
}

struct BssrdfExit {
    Float3 point{};
    Float3 normal{};
    Float3 face{};
    Float3 base{};
    Float3 weight{};
    float metallic = 0.0F;
};

std::optional<BssrdfExit> sample_skin_bssrdf(const PathScene& scene, const PathTextures& textures,
                                             std::uint32_t target_surface, float scatter_distance_m,
                                             const Float3& p_in, const Float3& n_frame,
                                             const Float3& ray_origin, Random& random) {
    const std::array<float, 3> d_rgb{scatter_distance_m * kBurleyRatio.x,
                                     scatter_distance_m * kBurleyRatio.y,
                                     scatter_distance_m * kBurleyRatio.z};
    const std::size_t ch = std::min<std::size_t>(2, static_cast<std::size_t>(random.next() * 3.0F));
    const float d_ch = d_rgb.at(ch);
    const float u_mix = random.next();
    const float u_r = std::max(random.next(), 1e-7F);
    const float u_phi = random.next();
    const float u_axis = random.next();
    const std::uint32_t probe_seed = lowbias32(random.seed ^ lowbias32(random.counter++));
    if (!(d_ch > 0.0F)) {
        return std::nullopt;
    }
    const float r_max = kBurleyRMaxFactor * d_ch;
    const float r = u_mix < 0.25F ? (-d_ch * slash::ln(u_r)) : (-3.0F * d_ch * slash::ln(u_r));
    if (!(r < r_max)) {
        return std::nullopt;
    }
    const float half_len = std::sqrt(std::max(0.0F, (r_max * r_max) - (r * r)));
    if (!(half_len > 1e-6F)) {
        return std::nullopt;
    }
    Float3 t{};
    Float3 b{};
    basis(n_frame, t, b);
    Float3 axis{};
    Float3 u_vec{};
    Float3 v_vec{};
    if (u_axis < 0.5F) {
        axis = n_frame;
        u_vec = t;
        v_vec = b;
    } else if (u_axis < 0.75F) {
        axis = t;
        u_vec = b;
        v_vec = n_frame;
    } else {
        axis = b;
        u_vec = n_frame;
        v_vec = t;
    }
    const Vec2f cs = slash::cos_sin(2.0F * kPi * u_phi);
    const Float3 p_disc = add(p_in, add(scale(u_vec, r * cs.x), scale(v_vec, r * cs.y)));
    const Float3 probe_origin = add(p_disc, scale(axis, half_len));
    const Float3 probe_dir = scale(axis, -1.0F);
    const ProbeResult probe = trace_same_surface(scene, textures, target_surface, probe_origin,
                                                 probe_dir, 2.0F * half_len, probe_seed);
    if (probe.count == 0) {
        return std::nullopt;
    }
    const PathTriangle& tri = scene.triangles[probe.chosen.triangle];
    const PathDraw& draw = scene.draws[tri.draw];
    MeshPixel pixel = pixel_at(scene, tri, probe.chosen.crossing.u, probe.chosen.crossing.v, true);
    sample_texels(scene, textures, tri.draw,
                  uv_at(scene, tri, probe.chosen.crossing.u, probe.chosen.crossing.v), pixel);
    const Float3 to_ray = sub(pixel.world, ray_origin);
    const float exit_view_dist = std::sqrt(dot(to_ray, to_ray));
    const std::optional<PathSurface> exit_surf = path_surface(draw.surface, pixel, exit_view_dist);
    if (!exit_surf) {
        return std::nullopt;
    }
    Float3 face_out =
        normalize(scale(cross(sub(corner_position(scene, tri, 1), corner_position(scene, tri, 0)),
                              sub(corner_position(scene, tri, 2), corner_position(scene, tri, 0))),
                        -1.0F));
    if (dot(face_out, exit_surf->normal) < 0.0F) {
        face_out = scale(face_out, -1.0F);
    }
    const Float3 delta = sub(pixel.world, p_in);
    const float d2 = dot(delta, delta);
    const float d_3d = std::sqrt(d2);
    const std::array<Float3, 3> axes{n_frame, t, b};
    const std::array<float, 3> probs{0.5F, 0.25F, 0.25F};
    float pdf_mis = 0.0F;
    for (std::size_t a = 0; a < 3; ++a) {
        const float proj_n = std::abs(dot(face_out, axes.at(a)));
        if (!(proj_n > 0.0F)) {
            continue;
        }
        const float z_a = dot(delta, axes.at(a));
        const float r_a = std::sqrt(std::max(0.0F, d2 - (z_a * z_a)));
        float ch_pdf = 0.0F;
        for (std::size_t c = 0; c < 3; ++c) {
            if (d_3d < kBurleyRMaxFactor * d_rgb.at(c)) {
                ch_pdf += (1.0F / 3.0F) * burley_profile_f(r_a, d_rgb.at(c));
            }
        }
        pdf_mis += probs.at(a) * proj_n * ch_pdf;
    }
    if (!(pdf_mis > 1e-20F)) {
        return std::nullopt;
    }
    const float hit_scale = static_cast<float>(probe.count) / pdf_mis;
    const Float3 weight{burley_profile_f(d_3d, d_rgb[0]) * hit_scale,
                        burley_profile_f(d_3d, d_rgb[1]) * hit_scale,
                        burley_profile_f(d_3d, d_rgb[2]) * hit_scale};
    return BssrdfExit{.point = pixel.world,
                      .normal = exit_surf->normal,
                      .face = face_out,
                      .base = exit_surf->base,
                      .weight = weight,
                      .metallic = exit_surf->metallic};
}

struct Met {
    PathSurface surface;
    Float3 point{};
    Float3 face{};
    Float3 v{};
    Float3 f0{};
    Float3 direct{};
    std::uint32_t draw_index = 0;
    bool unshaded = false;
    bool front = true;
};
std::optional<Met> meet(const PathScene& scene, const PathTextures& textures, const Found& found,
                        const Float3& direction, bool separate_sss, Random& random) {
    const PathTriangle& triangle = scene.triangles[found.triangle];
    const PathDraw& draw = scene.draws[triangle.draw];
    MeshPixel pixel =
        pixel_at(scene, triangle, found.crossing.u, found.crossing.v, found.crossing.front);
    sample_texels(scene, textures, triangle.draw,
                  uv_at(scene, triangle, found.crossing.u, found.crossing.v), pixel);
    std::optional<PathSurface> surface = path_surface(draw.surface, pixel, found.crossing.distance);
    if (!surface) {
        return std::nullopt;
    }
    Met met;
    met.draw_index = triangle.draw;
    met.front = found.crossing.front;
    if (surface->unshaded) {
        met.surface = *surface;
        met.unshaded = true;
        return met;
    }
    met.point = pixel.world;
    met.v = scale(direction, -1.0F);
    Float3 face = normalize(
        cross(sub(corner_position(scene, triangle, 1), corner_position(scene, triangle, 0)),
              sub(corner_position(scene, triangle, 2), corner_position(scene, triangle, 0))));
    if (dot(face, met.v) < 0.0F) {
        face = scale(face, -1.0F);
    }
    if (dot(surface->normal, met.v) <= 0.0F) {
        surface->normal = face;
    }
    met.face = face;
    const float specular = draw.surface.surface[2];
    float dielectric = 0.16F * specular * specular;
    if (surface->eye_dielectric) {
        const float r0 = (surface->eye_ior - 1.0F) / (surface->eye_ior + 1.0F);
        dielectric = r0 * r0;
    } else if (surface->skin_look) {
        dielectric = 0.028F;
    } else if (surface->enamel_look) {
        dielectric = 0.045F;
    }
    for (std::size_t i = 0; i < 3; ++i) {
        met.f0.at(i) = dielectric + ((surface->base.at(i) - dielectric) * surface->metallic);
    }
    const bool sss_active = separate_sss && (surface->skin_look || surface->enamel_look) &&
                            surface->scatter_distance_m > 0.0F && surface->metallic < 1.0F;
    met.direct = direct_light(scene, textures, draw, *surface, met.point, met.face, met.v, met.f0,
                              sss_active || surface->eye_dielectric, random);
    met.surface = *surface;
    return met;
}

Float3 trace_path(const PathScene& scene, const PathTextures& textures, float x, float y,
                  Random& random) {
    const double ndc_x = (static_cast<double>(x) / scene.width * 2.0) - 1.0;
    const double ndc_y = 1.0 - (static_cast<double>(y) / scene.height * 2.0);
    const auto unproject = [&](double z) {
        const std::array<double, 16>& m = scene.to_world;
        std::array<double, 4> out{};
        for (std::size_t row = 0; row < 4; ++row) {
            out.at(row) = (m.at(row) * ndc_x) + (m.at(4 + row) * ndc_y) + (m.at(8 + row) * z) +
                          m.at(12 + row);
        }
        return Float3{static_cast<float>(out[0] / out[3]), static_cast<float>(out[1] / out[3]),
                      static_cast<float>(out[2] / out[3])};
    };
    Float3 origin = unproject(1.0);
    const Float3 far = unproject(0.0);
    Float3 direction = sub(far, origin);
    float limit = std::sqrt(dot(direction, direction));
    if (!(limit > 0.0F) || !std::isfinite(limit)) {
        direction = sub(unproject(0.5), origin);
        limit = std::numeric_limits<float>::max();
    }
    direction = normalize(direction);

    Float3 light{};
    Float3 throughput{1.0F, 1.0F, 1.0F};
    std::uint32_t glass = 0;
    for (std::uint32_t bounce = 0;;) {
        const std::uint32_t seed = lowbias32(random.seed ^ lowbias32(random.counter++));
        const std::optional<Found> found =
            trace(scene, &textures, origin, direction, limit, RayKind::Camera, 0, seed);
        if (!found) {
            const Float3 seen = (bounce == 0 && glass == 0)
                                    ? background(scene, textures, x, y)
                                    : environment(scene, textures, direction);
            light = add(light, mul(throughput, seen));
            break;
        }
        std::optional<Met> met = meet(scene, textures, *found, direction, true, random);
        if (!met) {
            break;
        }
        if (met->unshaded) {
            light = add(light, mul(throughput, met->surface.base));
            break;
        }
        light = add(light, mul(throughput, met->surface.emitted));
        light = add(light, mul(throughput, met->direct));
        const PathSurface* surface = &met->surface;
        const Float3& point = met->point;
        const Float3& face = met->face;
        const Float3& v = met->v;
        const Float3& f0 = met->f0;
        if (surface->eye_dielectric) {
            if (glass >= 4) {
                break;
            }
            const float cos_i = std::clamp(dot(surface->normal, v), 0.0F, 1.0F);
            const float m_f = 1.0F - cos_i;
            const float fresnel = f0[0] + ((1.0F - f0[0]) * (m_f * m_f * m_f * m_f * m_f));
            Float3 next{};
            if (random.next() < fresnel ||
                !refract_dielectric(direction, surface->normal, surface->eye_ior, next,
                                    met->front)) {
                next = normalize(sub(scale(surface->normal, 2.0F * dot(surface->normal, v)), v));
            }
            origin = offset(point, face, next);
            direction = next;
            limit = std::numeric_limits<float>::max();
            ++glass;
            continue;
        }
        const bool is_skin_sss = (surface->skin_look || surface->enamel_look) &&
                                 surface->scatter_distance_m > 0.0F && surface->metallic < 1.0F;
        std::optional<BssrdfExit> bssrdf_exit;
        if (is_skin_sss) {
            const PathDraw& draw = scene.draws[met->draw_index];
            bssrdf_exit =
                sample_skin_bssrdf(scene, textures, draw.surface_id, surface->scatter_distance_m,
                                   point, face, origin, random);
            if (bssrdf_exit) {
                const Float3 diff_light =
                    direct_diffuse_light(scene, textures, draw, bssrdf_exit->point,
                                         bssrdf_exit->face, bssrdf_exit->normal, random);
                light =
                    add(light, mul(throughput,
                                   mul(bssrdf_exit->weight,
                                       mul(scale(bssrdf_exit->base, 1.0F - bssrdf_exit->metallic),
                                           diff_light))));
            }
        }
        if (bounce >= scene.bounces) {
            break;
        }

        const Float3& n = surface->normal;
        const float roughness = std::max(surface->roughness, kMinBounceRoughness);
        const float alpha = roughness * roughness;
        const float n_dot_v = std::max(dot(n, v), 1e-4F);
        const float diffuse_weight = (1.0F - surface->metallic) * luminance(surface->base);
        const float m = 1.0F - n_dot_v;
        const float fresnel = m * m * m * m * m;
        float specular_weight = 0.0F;
        for (std::size_t i = 0; i < 3; ++i) {
            specular_weight += f0.at(i) + ((1.0F - f0.at(i)) * fresnel);
        }
        specular_weight /= 3.0F;
        if (surface->skin_look) {
            specular_weight *= surface->cavity_factor;
        }
        const float total = diffuse_weight + specular_weight;
        if (!(total > 0.0F)) {
            break;
        }
        float specular_share = specular_weight / total;
        if (diffuse_weight > 0.0F && (!surface->skin_look || specular_weight > 0.0F)) {
            specular_share = std::clamp(specular_share, 0.1F, 0.9F);
        }
        const float pick = random.next();
        const float u1 = random.next();
        const float u2 = random.next();
        Float3 next{};
        if (surface->skin_look) {
            const float r2 = std::max(surface->skin_roughness_2, kMinBounceRoughness);
            const float a2 = r2 * r2;
            const float lobe_mix = std::clamp(surface->skin_lobe_mix, 0.0F, 1.0F);
            PathSurface clamped = *surface;
            clamped.roughness = roughness;
            clamped.skin_roughness_2 = r2;
            if (is_skin_sss) {
                if (pick < specular_share) {
                    const float alpha_pick = random.next() < lobe_mix ? a2 : alpha;
                    const Float3 h = sample_visible_normal(n, v, alpha_pick, u1, u2);
                    next = sub(scale(h, 2.0F * dot(v, h)), v);
                    const float n_dot_l = dot(n, next);
                    if (n_dot_l <= 0.0F || dot(face, next) <= 0.0F) {
                        break;
                    }
                    const Float3 h_eval = normalize(add(v, next));
                    const float n_dot_h = std::clamp(dot(n, h_eval), 0.0F, 1.0F);
                    const float pdf1 =
                        ggx(n_dot_h, alpha) * smith(n_dot_v, alpha) / (4.0F * n_dot_v);
                    const float pdf2 = ggx(n_dot_h, a2) * smith(n_dot_v, a2) / (4.0F * n_dot_v);
                    const float pdf =
                        specular_share * (((1.0F - lobe_mix) * pdf1) + (lobe_mix * pdf2));
                    if (!(pdf > 0.0F)) {
                        break;
                    }
                    const LightResponse response =
                        light_response(n, next, v, {1.0F, 1.0F, 1.0F}, 1.0F, f0, roughness,
                                       surface->metallic, 1.0F, &clamped);
                    throughput = mul(throughput, scale(response.specular, 1.0F / pdf));
                    origin = offset(point, face, next);
                } else {
                    if (!bssrdf_exit) {
                        break;
                    }
                    next = sample_cosine(bssrdf_exit->normal, u1, u2);
                    if (dot(bssrdf_exit->face, next) <= 0.0F) {
                        break;
                    }
                    throughput =
                        mul(throughput,
                            scale(mul(bssrdf_exit->weight,
                                      scale(bssrdf_exit->base, 1.0F - bssrdf_exit->metallic)),
                                  1.0F / (1.0F - specular_share)));
                    origin = offset(bssrdf_exit->point, bssrdf_exit->face, next);
                }
            } else {
                if (pick < specular_share) {
                    const float alpha_pick = random.next() < lobe_mix ? a2 : alpha;
                    const Float3 h = sample_visible_normal(n, v, alpha_pick, u1, u2);
                    next = sub(scale(h, 2.0F * dot(v, h)), v);
                } else {
                    next = sample_cosine(n, u1, u2);
                }
                const float n_dot_l = dot(n, next);
                if (n_dot_l <= 0.0F || dot(face, next) <= 0.0F) {
                    break;
                }
                const Float3 h_eval = normalize(add(v, next));
                const float n_dot_h = std::clamp(dot(n, h_eval), 0.0F, 1.0F);
                const float pdf1 = ggx(n_dot_h, alpha) * smith(n_dot_v, alpha) / (4.0F * n_dot_v);
                const float pdf2 = ggx(n_dot_h, a2) * smith(n_dot_v, a2) / (4.0F * n_dot_v);
                const float specular_pdf = ((1.0F - lobe_mix) * pdf1) + (lobe_mix * pdf2);
                const float pdf =
                    (specular_share * specular_pdf) + ((1.0F - specular_share) * n_dot_l / kPi);
                if (!(pdf > 0.0F)) {
                    break;
                }
                const LightResponse response =
                    light_response(n, next, v, {1.0F, 1.0F, 1.0F}, 1.0F, f0, roughness,
                                   surface->metallic, 1.0F, &clamped);
                const Float3 reflected =
                    add(mul(response.diffuse, scale(surface->base, 1.0F - surface->metallic)),
                        response.specular);
                throughput = mul(throughput, scale(reflected, 1.0F / pdf));
                origin = offset(point, face, next);
            }
        } else if (is_skin_sss) {
            if (pick < specular_share) {
                const Float3 h = sample_visible_normal(n, v, alpha, u1, u2);
                next = sub(scale(h, 2.0F * dot(v, h)), v);
                const float n_dot_l = dot(n, next);
                if (n_dot_l <= 0.0F || dot(face, next) <= 0.0F) {
                    break;
                }
                const Float3 h_eval = normalize(add(v, next));
                const float pdf = specular_share *
                                  ggx(std::clamp(dot(n, h_eval), 0.0F, 1.0F), alpha) *
                                  smith(n_dot_v, alpha) / (4.0F * n_dot_v);
                if (!(pdf > 0.0F)) {
                    break;
                }
                const LightResponse response = light_response(
                    n, next, v, {1.0F, 1.0F, 1.0F}, 1.0F, f0, roughness, surface->metallic, 1.0F);
                throughput = mul(throughput, scale(response.specular, 1.0F / pdf));
                origin = offset(point, face, next);
            } else {
                if (!bssrdf_exit) {
                    break;
                }
                next = sample_cosine(bssrdf_exit->normal, u1, u2);
                if (dot(bssrdf_exit->face, next) <= 0.0F) {
                    break;
                }
                throughput =
                    mul(throughput, scale(mul(bssrdf_exit->weight,
                                              scale(bssrdf_exit->base, 1.0F - surface->metallic)),
                                          1.0F / (1.0F - specular_share)));
                origin = offset(bssrdf_exit->point, bssrdf_exit->face, next);
            }
        } else {
            if (pick < specular_share) {
                const Float3 h = sample_visible_normal(n, v, alpha, u1, u2);
                next = sub(scale(h, 2.0F * dot(v, h)), v);
            } else {
                next = sample_cosine(n, u1, u2);
            }
            const float n_dot_l = dot(n, next);
            if (n_dot_l <= 0.0F || dot(face, next) <= 0.0F) {
                break;
            }
            const Float3 h = normalize(add(v, next));
            const float specular_pdf = ggx(std::clamp(dot(n, h), 0.0F, 1.0F), alpha) *
                                       smith(n_dot_v, alpha) / (4.0F * n_dot_v);
            const float pdf =
                (specular_share * specular_pdf) + ((1.0F - specular_share) * n_dot_l / kPi);
            if (!(pdf > 0.0F)) {
                break;
            }
            const LightResponse response = light_response(n, next, v, {1.0F, 1.0F, 1.0F}, 1.0F, f0,
                                                          roughness, surface->metallic, 1.0F);
            const Float3 reflected =
                add(mul(response.diffuse, scale(surface->base, 1.0F - surface->metallic)),
                    response.specular);
            throughput = mul(throughput, scale(reflected, 1.0F / pdf));
            origin = offset(point, face, next);
        }
        if (bounce + 1 >= kRouletteBounce) {
            const float keep =
                std::min(std::max({throughput[0], throughput[1], throughput[2]}), 0.95F);
            if (!(random.next() < keep)) {
                break;
            }
            throughput = scale(throughput, 1.0F / keep);
        }
        if (!std::isfinite(throughput[0] + throughput[1] + throughput[2])) {
            break;
        }
        direction = next;
        limit = std::numeric_limits<float>::max();
        ++bounce;
    }
    return light;
}

template <typename T>
void hash_bytes(std::uint64_t& hash, const T& value) {
    std::array<unsigned char, sizeof(T)> bytes{};
    std::memcpy(bytes.data(), &value, sizeof(T));
    for (const unsigned char byte : bytes) {
        hash ^= byte;
        hash *= 0x100000001B3ULL;
    }
}

}

PathScene build_path_scene(const Scene3D& scene, std::span<const PathMesh> meshes,
                           std::uint32_t width, std::uint32_t height, const Float4& clear) {
    PathScene out;
    out.width = width;
    out.height = height;
    out.bounces = scene.path_trace ? scene.path_trace->bounces : 0;
    const MeshCameraUniforms camera = mesh_camera_uniforms(scene);
    for (const PathMesh& mesh : meshes) {
        const MeshDraw& draw = *mesh.draw;
        const auto draw_index = static_cast<std::uint32_t>(out.draws.size());
        PathDraw& path_draw = out.draws.emplace_back();
        path_draw.surface = traced_surface(mesh_surface_uniforms(draw.material, draw.layers));
        path_draw.cull = draw.material.cull;
        path_draw.shadows = draw.shadows;
        path_draw.layers = draw.layers;
        path_draw.surface_id = draw_index;
        path_draw.alpha_tested = (path_draw.surface.options[0] & kMeshAlphaScissor) != 0 ||
                                 (path_draw.surface.options[0] & kMeshHasAlpha) != 0;
        const MeshInstanceUniforms instance = mesh_instance_uniforms(draw.transform, draw.material);
        const auto base = static_cast<std::uint32_t>(out.corners.size());
        for (const Vertex3D& vertex : mesh.vertices) {
            out.corners.push_back(mesh_vertex(camera, instance, vertex, vertex.position));
        }
        for (std::size_t i = 0; i + 2 < mesh.triangles.size(); i += 3) {
            out.triangles.push_back(
                PathTriangle{.corners = {base + mesh.triangles[i], base + mesh.triangles[i + 1],
                                         base + mesh.triangles[i + 2]},
                             .draw = draw_index});
        }
    }
    if (!out.triangles.empty()) {
        std::vector<Float3> centers;
        centers.reserve(out.triangles.size());
        for (const PathTriangle& triangle : out.triangles) {
            Float3 center{};
            for (std::size_t c = 0; c < 3; ++c) {
                center = add(center, corner_position(out, triangle, c));
            }
            centers.push_back(scale(center, 1.0F / 3.0F));
        }
        std::vector<std::uint32_t> order(out.triangles.size());
        for (std::size_t i = 0; i < order.size(); ++i) {
            order[i] = static_cast<std::uint32_t>(i);
        }
        out.nodes.reserve(out.triangles.size());
        out.nodes.emplace_back();
        build_node(out, centers, order, 0, 0, static_cast<std::uint32_t>(order.size()));
        std::vector<PathTriangle> sorted;
        sorted.reserve(order.size());
        for (const std::uint32_t i : order) {
            sorted.push_back(out.triangles[i]);
        }
        out.triangles = std::move(sorted);
    }
    for (const Light3D& light : scene.lights) {
        out.lights.push_back(PathLight{.uniforms = mesh_light_uniforms(light, -1),
                                       .shadow = light.shadow,
                                       .shadow_opacity = light.shadow_opacity,
                                       .caster_mask = light.shadow_caster_mask});
    }
    out.to_world = inverse_matrix(multiply(scene.projection, scene.camera));
    out.sky = sky_draws(scene);
    if (out.sky) {
        out.sky_uniforms = sky_uniforms(scene, width, height);
    }
    out.clear = clear;
    const MeshSceneUniforms uniforms = mesh_scene_uniforms(scene);
    out.ambient = xyz(uniforms.ambient);
    if (radiance_used(scene) && scene.radiance.ambient) {
        out.environment_sky = true;
        out.environment_uniforms = radiance_face_uniforms(scene, 0);
        out.environment_uniforms.tonemap[3] = 2.0F;
        out.environment_scale = scene.post.exposure * uniforms.sky[2];
        out.sky_share = uniforms.sky[3];
        for (std::size_t i = 0; i < 3; ++i) {
            out.to_sky.at(i) = xyz(uniforms.sky_rows.at(i));
        }
    }
    return out;
}

std::uint64_t path_scene_key(const PathScene& scene) {
    std::uint64_t hash = 0xCBF29CE484222325ULL;
    hash_bytes(hash, scene.width);
    hash_bytes(hash, scene.height);
    hash_bytes(hash, scene.bounces);
    for (const MeshCorner& corner : scene.corners) {
        hash_bytes(hash, corner.world);
        hash_bytes(hash, corner.normal);
        hash_bytes(hash, corner.tangent);
        hash_bytes(hash, corner.binormal);
        hash_bytes(hash, corner.uv);
        hash_bytes(hash, corner.color);
    }
    for (const PathTriangle& triangle : scene.triangles) {
        hash_bytes(hash, triangle);
    }
    for (const PathDraw& draw : scene.draws) {
        hash_bytes(hash, draw.surface);
        hash_bytes(hash, draw.cull);
        hash_bytes(hash, draw.shadows);
        hash_bytes(hash, draw.layers);
        hash_bytes(hash, draw.surface_id);
        hash_bytes(hash, draw.alpha_tested);
    }
    for (const PathLight& light : scene.lights) {
        hash_bytes(hash, light.uniforms);
        hash_bytes(hash, light.shadow);
        hash_bytes(hash, light.shadow_opacity);
        hash_bytes(hash, light.caster_mask);
    }
    hash_bytes(hash, scene.to_world);
    hash_bytes(hash, scene.sky);
    hash_bytes(hash, scene.sky_uniforms);
    hash_bytes(hash, scene.clear);
    hash_bytes(hash, scene.environment_sky);
    hash_bytes(hash, scene.environment_uniforms);
    hash_bytes(hash, scene.to_sky);
    hash_bytes(hash, scene.environment_scale);
    hash_bytes(hash, scene.sky_share);
    hash_bytes(hash, scene.ambient);
    return hash;
}

void trace_paths(const PathScene& scene, const PathTextures& textures, std::uint32_t first,
                 std::uint32_t samples, std::span<float> sums, jobs::Pool* pool) {
    const auto row = [&](std::size_t y) {
        for (std::uint32_t x = 0; x < scene.width; ++x) {
            const std::size_t at = ((y * scene.width) + x) * 3;
            for (std::uint32_t s = first; s < first + samples; ++s) {
                Random random{
                    .seed = lowbias32(lowbias32(lowbias32(x) ^ static_cast<std::uint32_t>(y)) ^ s),
                    .counter = 0};
                const float jx = random.next();
                const float jy = random.next();
                const Float3 light = trace_path(scene, textures, static_cast<float>(x) + jx,
                                                static_cast<float>(y) + jy, random);
                for (std::size_t c = 0; c < 3; ++c) {
                    if (std::isfinite(light.at(c))) {
                        sums[at + c] += light.at(c);
                    }
                }
            }
        }
    };
    if (pool != nullptr) {
        pool->parallel_for(scene.height, row);
    } else {
        for (std::size_t y = 0; y < scene.height; ++y) {
            row(y);
        }
    }
}

Float3 path_reflection_ray(const Float3& n, const Float3& v, float roughness, float u1, float u2) {
    const float r = std::max(roughness, kMinBounceRoughness);
    const Float3 h = sample_visible_normal(n, v, r * r, u1, u2);
    return normalize(sub(scale(h, 2.0F * dot(v, h)), v));
}

std::optional<Float3> path_reflection(const PathScene& scene, const PathTextures& textures,
                                      const Float3& origin, const Float3& direction,
                                      std::uint32_t seed) {
    Random random{.seed = seed, .counter = 0};
    const std::uint32_t trace_seed = lowbias32(random.seed ^ lowbias32(random.counter++));
    const std::optional<Found> found =
        trace(scene, &textures, origin, direction, std::numeric_limits<float>::max(),
              RayKind::Camera, 0, trace_seed);
    if (!found) {
        return std::nullopt;
    }
    const std::optional<Met> met = meet(scene, textures, *found, direction, false, random);
    if (!met) {
        return std::nullopt;
    }
    const PathSurface& surface = met->surface;
    if (met->unshaded) {
        return surface.base;
    }
    const Float3& n = surface.normal;
    const Float3 mirror = normalize(sub(scale(n, 2.0F * dot(met->v, n)), met->v));
    const Float3 ambient =
        mul(environment(scene, textures, n), scale(surface.base, 1.0F - surface.metallic));
    const Float3 shine = mul(environment(scene, textures, mirror), met->f0);
    return add(add(surface.emitted, met->direct), add(ambient, shine));
}

Float3 path_environment(const PathScene& scene, const PathTextures& textures,
                        const Float3& direction) {
    return environment(scene, textures, direction);
}

std::optional<PathHit> path_hit(const PathScene& scene, const Float3& origin,
                                const Float3& direction, float distance) {
    const std::optional<Found> found =
        trace(scene, nullptr, origin, direction, distance, RayKind::Camera, 0, 0);
    if (!found) {
        return std::nullopt;
    }
    return PathHit{.triangle = found->triangle,
                   .distance = found->crossing.distance,
                   .u = found->crossing.u,
                   .v = found->crossing.v};
}

bool path_blocked(const PathScene& scene, const PathTextures* textures, const Float3& origin,
                  const Float3& direction, float distance, std::uint32_t caster_mask,
                  std::uint32_t seed) {
    return trace(scene, textures, origin, direction, distance, RayKind::Shadow, caster_mask, seed)
        .has_value();
}

std::optional<PathSurface> path_surface_at(const PathScene& scene, const PathTextures& textures,
                                           std::size_t triangle, float u, float v, bool front) {
    const PathTriangle& met = scene.triangles[triangle];
    MeshPixel pixel = pixel_at(scene, met, u, v, front);
    sample_texels(scene, textures, met.draw, uv_at(scene, met, u, v), pixel);
    return path_surface(scene.draws[met.draw].surface, pixel);
}

}
