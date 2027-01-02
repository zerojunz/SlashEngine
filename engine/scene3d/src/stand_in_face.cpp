#include "slash/core/math.hpp"
#include "slash/scene3d/eye.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_sliders.hpp"
#include "slash/world/face.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <meshoptimizer.h>
#include <numbers>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::scene3d {
namespace {

constexpr std::array<std::string_view, 13> kSurfaceNames = {
    "skin",  "eye_left",  "eye_right",     "teeth_upper", "teeth_lower", "gums",       "tongue",
    "mouth", "tear_film", "eye_occlusion", "lash_strip",  "iris_left",   "iris_right",
};

constexpr std::array<std::string_view, 4> kExtraExpressions = {
    "cheekRaiserLeft",
    "cheekRaiserRight",
    "pupilDilateLeft",
    "pupilDilateRight",
};

std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

float hash_signed(std::uint32_t seed, std::uint32_t index) noexcept {
    const std::uint64_t h = splitmix64((static_cast<std::uint64_t>(seed) << 32U) | index);
    const auto bits = static_cast<std::uint32_t>(h >> 40U);
    return (static_cast<float>(bits) * (2.0F / 16777215.0F)) - 1.0F;
}

render::Vertex3D make_vertex(Vec3 pos, Vec3 normal, Vec2 uv) {
    render::Vertex3D v{};
    v.position = {to_float(pos.x), to_float(pos.y), to_float(pos.z)};
    const real_t len =
        std::sqrt((normal.x * normal.x) + (normal.y * normal.y) + (normal.z * normal.z));
    if (len > static_cast<real_t>(1e-8)) {
        v.normal = {to_float(normal.x / len), to_float(normal.y / len), to_float(normal.z / len)};
    } else {
        v.normal = {0.0F, 0.0F, 1.0F};
    }
    v.uv = {to_float(uv.x), to_float(uv.y)};
    v.tangent = {1.0F, 0.0F, 0.0F, 1.0F};
    return v;
}

ModelSurface make_ellipsoid(Vec3 center, Vec3 radii, int material, int stacks, int slices) {
    ModelSurface out;
    out.material = material;
    constexpr float kPi = std::numbers::pi_v<float>;
    for (int i = 0; i <= stacks; ++i) {
        const float v = static_cast<float>(i) / static_cast<float>(stacks);
        const Vec2f phi = cos_sin(v * kPi);
        for (int j = 0; j <= slices; ++j) {
            const float u = static_cast<float>(j) / static_cast<float>(slices);
            const Vec2f theta = cos_sin(u * 2.0F * kPi);
            const Vec3 dir{static_cast<real_t>(phi.y * theta.x), static_cast<real_t>(phi.x),
                           static_cast<real_t>(phi.y * theta.y)};
            const Vec3 pos{center.x + (dir.x * radii.x), center.y + (dir.y * radii.y),
                           center.z + (dir.z * radii.z)};
            out.vertices.push_back(
                make_vertex(pos, dir, Vec2{static_cast<real_t>(u), static_cast<real_t>(v)}));
        }
    }
    const auto row = static_cast<std::uint32_t>(slices + 1);
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            const std::uint32_t a =
                (static_cast<std::uint32_t>(i) * row) + static_cast<std::uint32_t>(j);
            const std::uint32_t b = a + row;
            out.indices.push_back(a);
            out.indices.push_back(b);
            out.indices.push_back(a + 1U);
            out.indices.push_back(a + 1U);
            out.indices.push_back(b);
            out.indices.push_back(b + 1U);
        }
    }
    return out;
}

std::uint32_t nearest_vertex(const std::vector<Vec3>& positions, Vec3 target) {
    std::uint32_t best = 0;
    double best_d2 = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < positions.size(); ++i) {
        const auto dx = static_cast<double>(positions[i].x - target.x);
        const auto dy = static_cast<double>(positions[i].y - target.y);
        const auto dz = static_cast<double>(positions[i].z - target.z);
        const double d2 = (dx * dx) + (dy * dy) + (dz * dz);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = static_cast<std::uint32_t>(i);
        }
    }
    return best;
}

Vec3 lerp3(Vec3 a, Vec3 b, double t) {
    const auto rt = static_cast<real_t>(t);
    return Vec3{a.x + ((b.x - a.x) * rt), a.y + ((b.y - a.y) * rt), a.z + ((b.z - a.z) * rt)};
}

std::vector<std::uint32_t> map_standard_landmarks(const world::SculptedHead& sculpt) {
    std::unordered_map<std::string_view, Vec3> by_name;
    for (const world::FaceLandmark& lm : sculpt.landmarks) {
        by_name.emplace(lm.name, lm.position);
    }
    const auto get = [&](std::string_view name) -> Vec3 {
        const auto it = by_name.find(name);
        return it != by_name.end() ? it->second : Vec3{};
    };

    const Vec3 ear_l = get("ear_left");
    const Vec3 ear_r = get("ear_right");
    const Vec3 jaw_l = get("jaw_left");
    const Vec3 jaw_r = get("jaw_right");
    const Vec3 chin = get("chin");
    const Vec3 brow_l = get("brow_left");
    const Vec3 brow_r = get("brow_right");
    const Vec3 glabella = get("glabella");
    const Vec3 temple_l = get("temple_left");
    const Vec3 temple_r = get("temple_right");
    const Vec3 nose_bridge = get("nose_bridge");
    const Vec3 nose_tip = get("nose_tip");
    const Vec3 nostril_l = get("nostril_left");
    const Vec3 nostril_r = get("nostril_right");
    const Vec3 eye_l = get("eye_left");
    const Vec3 eye_r = get("eye_right");
    const Vec3 upper_lip = get("upper_lip");
    const Vec3 lower_lip = get("lower_lip");
    const Vec3 mouth_l = get("mouth_corner_left");
    const Vec3 mouth_r = get("mouth_corner_right");
    const Vec3 crown = get("crown");
    const Vec3 back = get("back");

    std::vector<Vec3> targets;
    targets.reserve(76);

    for (int i = 0; i <= 16; ++i) {
        if (i <= 4) {
            targets.push_back(lerp3(ear_r, jaw_r, static_cast<double>(i) / 4.0));
        } else if (i <= 8) {
            targets.push_back(lerp3(jaw_r, chin, static_cast<double>(i - 4) / 4.0));
        } else if (i <= 12) {
            targets.push_back(lerp3(chin, jaw_l, static_cast<double>(i - 8) / 4.0));
        } else {
            targets.push_back(lerp3(jaw_l, ear_l, static_cast<double>(i - 12) / 4.0));
        }
    }

    for (int i = 0; i < 5; ++i) {
        const double t = static_cast<double>(i) / 4.0;
        const Vec3 inner = lerp3(glabella, brow_l, 0.35);
        const Vec3 outer = lerp3(brow_l, temple_l, 0.55);
        targets.push_back(lerp3(inner, outer, t));
    }
    for (int i = 0; i < 5; ++i) {
        const double t = static_cast<double>(i) / 4.0;
        const Vec3 inner = lerp3(glabella, brow_r, 0.35);
        const Vec3 outer = lerp3(brow_r, temple_r, 0.55);
        targets.push_back(lerp3(inner, outer, t));
    }

    for (int i = 0; i < 4; ++i) {
        const double t = static_cast<double>(i) / 3.0;
        targets.push_back(lerp3(glabella, nose_bridge, std::min(1.0, t * 1.5)));
        if (i == 3) {
            targets.back() = nose_tip;
        }
    }
    for (int i = 0; i < 5; ++i) {
        if (i < 2) {
            targets.push_back(lerp3(nostril_r, nose_tip, static_cast<double>(i) / 2.0));
        } else if (i == 2) {
            targets.push_back(nose_tip);
        } else {
            targets.push_back(lerp3(nose_tip, nostril_l, static_cast<double>(i - 2) / 2.0));
        }
    }

    const auto eye_ring = [&](Vec3 c, double sign) {
        const auto rx = static_cast<real_t>(0.014);
        const auto ry = static_cast<real_t>(0.006);
        const auto s = static_cast<real_t>(sign);
        targets.push_back(c + Vec3{-s * rx, static_cast<real_t>(0), static_cast<real_t>(0)});
        targets.push_back(c +
                          Vec3{-s * rx * static_cast<real_t>(0.35), ry, static_cast<real_t>(0)});
        targets.push_back(c + Vec3{s * rx * static_cast<real_t>(0.35), ry, static_cast<real_t>(0)});
        targets.push_back(c + Vec3{s * rx, static_cast<real_t>(0), static_cast<real_t>(0)});
        targets.push_back(c +
                          Vec3{s * rx * static_cast<real_t>(0.35), -ry, static_cast<real_t>(0)});
        targets.push_back(c +
                          Vec3{-s * rx * static_cast<real_t>(0.35), -ry, static_cast<real_t>(0)});
    };
    eye_ring(eye_l, 1.0);
    eye_ring(eye_r, -1.0);

    const Vec3 mouth_center = lerp3(upper_lip, lower_lip, 0.5);
    for (int i = 0; i < 12; ++i) {
        if (i == 0) {
            targets.push_back(mouth_r);
        } else if (i < 6) {
            const double t = static_cast<double>(i) / 6.0;
            const Vec3 p = lerp3(mouth_r, mouth_l, t);
            targets.push_back(Vec3{p.x, upper_lip.y, upper_lip.z});
        } else if (i == 6) {
            targets.push_back(mouth_l);
        } else {
            const double t = static_cast<double>(i - 6) / 6.0;
            const Vec3 p = lerp3(mouth_l, mouth_r, t);
            targets.push_back(Vec3{p.x, lower_lip.y, lower_lip.z});
        }
    }
    for (int i = 0; i < 8; ++i) {
        const float angle = (static_cast<float>(i) / 8.0F) * 2.0F * std::numbers::pi_v<float>;
        const Vec2f cs = cos_sin(angle);
        targets.push_back(mouth_center + Vec3{static_cast<real_t>(cs.x * 0.016F),
                                              static_cast<real_t>(cs.y * 0.004F),
                                              static_cast<real_t>(0)});
    }

    targets.push_back(ear_l);
    targets.push_back(ear_r);
    targets.push_back(
        ear_l + Vec3{static_cast<real_t>(0), static_cast<real_t>(0.025), static_cast<real_t>(0)});
    targets.push_back(
        ear_r + Vec3{static_cast<real_t>(0), static_cast<real_t>(0.025), static_cast<real_t>(0)});
    targets.push_back(
        ear_l + Vec3{static_cast<real_t>(0), static_cast<real_t>(-0.022), static_cast<real_t>(0)});
    targets.push_back(
        ear_r + Vec3{static_cast<real_t>(0), static_cast<real_t>(-0.022), static_cast<real_t>(0)});
    targets.push_back(crown);
    targets.push_back(back);

    std::vector<std::uint32_t> indices;
    indices.reserve(targets.size());
    for (const Vec3& t : targets) {
        indices.push_back(nearest_vertex(sculpt.positions, t));
    }
    return indices;
}

FaceRegion classify_skin_vertex(Vec3 p, const world::SculptedHead& sculpt) {
    if (p.z < static_cast<real_t>(-0.01)) {
        return FaceRegion::Scalp;
    }
    if (p.y > static_cast<real_t>(0.07)) {
        return FaceRegion::Scalp;
    }
    if (p.y < static_cast<real_t>(-0.095)) {
        return FaceRegion::Neck;
    }
    if (std::abs(p.x) > static_cast<real_t>(0.082)) {
        return FaceRegion::Ears;
    }
    if (p.y > static_cast<real_t>(0.035)) {
        return std::abs(p.x) > static_cast<real_t>(0.055) ? FaceRegion::Temples
                                                          : FaceRegion::Forehead;
    }
    if (p.y > static_cast<real_t>(0.015)) {
        return std::abs(p.x) > static_cast<real_t>(0.055) ? FaceRegion::Temples
                                                          : FaceRegion::BrowRidge;
    }
    if (p.y > static_cast<real_t>(-0.012) && std::abs(p.x) > static_cast<real_t>(0.014) &&
        std::abs(p.x) < static_cast<real_t>(0.055)) {
        return FaceRegion::Eyes;
    }
    if (p.y > static_cast<real_t>(-0.035) && std::abs(p.x) <= static_cast<real_t>(0.022)) {
        return FaceRegion::Nose;
    }
    if (p.y > static_cast<real_t>(-0.068) && std::abs(p.x) <= static_cast<real_t>(0.034)) {
        return FaceRegion::Mouth;
    }
    if (p.y <= static_cast<real_t>(-0.068) && std::abs(p.x) <= static_cast<real_t>(0.028)) {
        return FaceRegion::Chin;
    }
    if (p.y <= static_cast<real_t>(-0.045)) {
        return FaceRegion::Jaw;
    }
    (void)sculpt;
    return FaceRegion::Cheeks;
}

std::shared_ptr<const FaceBase> build_stand_in() {
    auto base = std::make_shared<FaceBase>();
    base->key = "stand-in";
    base->stand_in = true;

    const world::CharacterFace face{};
    const world::HeadShape head_shape{};
    const world::SculptedHead sculpt = world::sculpt_head(face, head_shape);

    ModelMesh mesh;
    mesh.name = "head";

    for (const std::string_view surface_name : kSurfaceNames) {
        ModelMaterial mat;
        mat.name = std::string(surface_name);
        if (surface_name == "skin") {
            mat.standard.albedo_color = {0.78F, 0.62F, 0.54F, 1.0F};
            mat.standard.roughness = 0.55F;
        } else if (surface_name == "eye_left" || surface_name == "eye_right") {
            mat.standard.albedo_color = {0.92F, 0.9F, 0.86F, 1.0F};
            mat.standard.roughness = 0.15F;
        } else if (surface_name == "iris_left" || surface_name == "iris_right") {
            mat.standard.albedo_color = {0.3F, 0.22F, 0.12F, 1.0F};
            mat.standard.roughness = 0.18F;
        } else if (surface_name == "teeth_upper" || surface_name == "teeth_lower") {
            mat.standard.albedo_color = {0.92F, 0.9F, 0.84F, 1.0F};
            mat.standard.roughness = 0.25F;
        } else if (surface_name == "gums" || surface_name == "tongue" || surface_name == "mouth") {
            mat.standard.albedo_color = {0.45F, 0.16F, 0.16F, 1.0F};
            mat.standard.roughness = 0.45F;
        } else if (surface_name == "lash_strip") {
            mat.standard.albedo_color = {0.0F, 0.0F, 0.0F, 0.0F};
            mat.standard.transparency = "alpha_scissor";
            mat.standard.alpha_scissor_threshold = 0.5F;
        } else {
            mat.standard.albedo_color = {0.95F, 0.95F, 0.95F, 0.2F};
            mat.standard.transparency = "alpha";
            mat.standard.roughness = 0.1F;
        }
        base->rest.materials.push_back(std::move(mat));
    }

    ModelSurface skin;
    skin.material = 0;
    skin.vertices.reserve(sculpt.positions.size());
    for (std::size_t i = 0; i < sculpt.positions.size(); ++i) {
        skin.vertices.push_back(make_vertex(sculpt.positions[i], sculpt.normals[i], sculpt.uvs[i]));
    }
    skin.indices = sculpt.indices;
    mesh.surfaces.push_back(std::move(skin));

    const real_t er = sculpt.eyes.radius > static_cast<real_t>(0) ? sculpt.eyes.radius
                                                                  : static_cast<real_t>(0.012);
    const double er_mm = static_cast<double>(er) * 1000.0;
    const double eye_scale = er_mm / 12.0;
    EyeShape eye_shape;
    eye_shape.radius_mm = er_mm;
    eye_shape.cornea_radius_mm = 7.8 * eye_scale;
    eye_shape.iris_radius_mm = 6.0 * eye_scale;
    eye_shape.iris_depth_mm = 2.5 * eye_scale;
    eye_shape.limbus_mm = 0.5 * eye_scale;
    const EyeParts eye_parts = build_eye(eye_shape);
    const Vec3 eye_shift{static_cast<real_t>(0.0), static_cast<real_t>(0.0),
                         static_cast<real_t>(-0.14 * static_cast<double>(er))};
    const Vec3 eye_l_center = sculpt.eyes.left + eye_shift;
    const Vec3 eye_r_center = sculpt.eyes.right + eye_shift;
    const auto place_eye_surf = [](const std::vector<render::Vertex3D>& src_verts,
                                   const std::vector<std::uint32_t>& src_idx, Vec3 center,
                                   int material) {
        ModelSurface surf;
        surf.material = material;
        surf.vertices = src_verts;
        for (render::Vertex3D& v : surf.vertices) {
            v.position[0] += to_float(center.x);
            v.position[1] += to_float(center.y);
            v.position[2] += to_float(center.z);
        }
        surf.indices = src_idx;
        return surf;
    };
    mesh.surfaces.push_back(
        place_eye_surf(eye_parts.shell, eye_parts.shell_indices, eye_l_center, 1));
    mesh.surfaces.push_back(
        place_eye_surf(eye_parts.shell, eye_parts.shell_indices, eye_r_center, 2));

    const real_t mouth_y = sculpt.mouth;
    mesh.surfaces.push_back(make_ellipsoid(
        {static_cast<real_t>(0), mouth_y + static_cast<real_t>(0.005), static_cast<real_t>(0.068)},
        {static_cast<real_t>(0.022), static_cast<real_t>(0.005), static_cast<real_t>(0.014)}, 3, 4,
        6));
    mesh.surfaces.push_back(make_ellipsoid(
        {static_cast<real_t>(0), mouth_y - static_cast<real_t>(0.005), static_cast<real_t>(0.066)},
        {static_cast<real_t>(0.020), static_cast<real_t>(0.005), static_cast<real_t>(0.013)}, 4, 4,
        6));
    mesh.surfaces.push_back(make_ellipsoid(
        {static_cast<real_t>(0), mouth_y, static_cast<real_t>(0.062)},
        {static_cast<real_t>(0.024), static_cast<real_t>(0.010), static_cast<real_t>(0.016)}, 5, 4,
        6));
    mesh.surfaces.push_back(make_ellipsoid(
        {static_cast<real_t>(0), mouth_y - static_cast<real_t>(0.006), static_cast<real_t>(0.056)},
        {static_cast<real_t>(0.016), static_cast<real_t>(0.006), static_cast<real_t>(0.020)}, 6, 4,
        6));
    ModelSurface mouth_surf;
    mouth_surf.material = 7;
    {
        constexpr int kRings = 8;
        constexpr int kSegs = 16;
        constexpr double kPi = std::numbers::pi;
        const double rx = 0.026;
        const double ry = 0.014;
        const double rz = 0.028;
        const double z_rim = 0.072;
        const double my = static_cast<double>(mouth_y);
        for (int r = 0; r <= kRings; ++r) {
            const double frac = static_cast<double>(r) / static_cast<double>(kRings);
            const auto th = static_cast<float>(0.5 * kPi * frac);
            const Vec2f cs_th = cos_sin(th);
            const double rad_xy = static_cast<double>(cs_th.x);
            const double depth = static_cast<double>(cs_th.y);
            const double z = z_rim - (rz * depth);
            const double t = 1.0 - depth;
            const auto ao = static_cast<std::uint8_t>(std::lround(18.0 + (222.0 * t * t)));
            for (int s = 0; s < kSegs; ++s) {
                const auto phi = static_cast<float>((2.0 * kPi * static_cast<double>(s)) /
                                                    static_cast<double>(kSegs));
                const Vec2f cs_p = cos_sin(phi);
                const double x = rx * rad_xy * static_cast<double>(cs_p.x);
                const double y = my + (ry * rad_xy * static_cast<double>(cs_p.y));
                render::Vertex3D v{};
                v.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                v.normal = {static_cast<float>(-static_cast<double>(cs_p.x) * depth),
                            static_cast<float>(-static_cast<double>(cs_p.y) * depth),
                            static_cast<float>(std::max(0.25, rad_xy))};
                const float nlen =
                    std::sqrt((v.normal[0] * v.normal[0]) + (v.normal[1] * v.normal[1]) +
                              (v.normal[2] * v.normal[2]));
                if (nlen > 1e-6F) {
                    v.normal[0] /= nlen;
                    v.normal[1] /= nlen;
                    v.normal[2] /= nlen;
                }
                v.tangent = {1.0F, 0.0F, 0.0F, 1.0F};
                v.uv = {static_cast<float>(s) / static_cast<float>(kSegs),
                        static_cast<float>(frac)};
                v.rgba = {ao, ao, ao, 255U};
                mouth_surf.vertices.push_back(v);
            }
        }
        for (int r = 0; r < kRings; ++r) {
            const auto row0 = static_cast<std::uint32_t>(r * kSegs);
            const auto row1 = static_cast<std::uint32_t>((r + 1) * kSegs);
            for (int s = 0; s < kSegs; ++s) {
                const auto sn = static_cast<std::uint32_t>((s + 1) % kSegs);
                const std::uint32_t a = row0 + static_cast<std::uint32_t>(s);
                const std::uint32_t b = row0 + sn;
                const std::uint32_t c = row1 + static_cast<std::uint32_t>(s);
                const std::uint32_t d = row1 + sn;
                mouth_surf.indices.push_back(a);
                mouth_surf.indices.push_back(c);
                mouth_surf.indices.push_back(d);
                mouth_surf.indices.push_back(a);
                mouth_surf.indices.push_back(d);
                mouth_surf.indices.push_back(b);
            }
        }
    }
    mesh.surfaces.push_back(std::move(mouth_surf));
    mesh.surfaces.push_back(make_ellipsoid(
        sculpt.eyes.left + Vec3{static_cast<real_t>(0), static_cast<real_t>(-er * 0.4),
                                static_cast<real_t>(er * 0.85)},
        {er * static_cast<real_t>(0.6), er * static_cast<real_t>(0.1),
         er * static_cast<real_t>(0.1)},
        8, 3, 4));
    mesh.surfaces.push_back(
        make_ellipsoid(sculpt.eyes.left + Vec3{static_cast<real_t>(0), static_cast<real_t>(0),
                                               static_cast<real_t>(er * 0.92)},
                       {er * static_cast<real_t>(0.85), er * static_cast<real_t>(0.6),
                        er * static_cast<real_t>(0.15)},
                       9, 3, 4));
    mesh.surfaces.push_back(make_ellipsoid(
        sculpt.eyes.left + Vec3{static_cast<real_t>(0), static_cast<real_t>(er * 0.5),
                                static_cast<real_t>(er * 0.95)},
        {er * static_cast<real_t>(0.8), er * static_cast<real_t>(0.08),
         er * static_cast<real_t>(0.12)},
        10, 3, 4));
    mesh.surfaces.push_back(
        place_eye_surf(eye_parts.iris, eye_parts.iris_indices, eye_l_center, 11));
    mesh.surfaces.push_back(
        place_eye_surf(eye_parts.iris, eye_parts.iris_indices, eye_r_center, 12));

    base->rest.meshes.push_back(std::move(mesh));
    ModelPart part;
    part.node = "head";
    part.mesh = 0;
    base->rest.parts.push_back(std::move(part));

    base->landmarks = map_standard_landmarks(sculpt);

    base->regions.reserve(base->vertex_count());
    for (const Vec3& pos : sculpt.positions) {
        base->regions.push_back(classify_skin_vertex(pos, sculpt));
    }
    for (std::size_t s = 1; s < base->rest.meshes[0].surfaces.size(); ++s) {
        const FaceRegion region =
            (s == 1 || s == 2 || s == 8 || s == 9 || s == 10 || s == 11 || s == 12)
                ? FaceRegion::Eyes
                : FaceRegion::Interior;
        base->regions.insert(base->regions.end(), base->rest.meshes[0].surfaces[s].vertices.size(),
                             region);
    }

    std::unordered_map<std::string_view, Vec3> proc_lm;
    for (const world::FaceLandmark& lm : sculpt.landmarks) {
        proc_lm.emplace(lm.name, lm.position);
    }
    const auto std_lm_pos = [&](std::string_view name) -> Vec3 {
        const auto& names = world::standard_landmark_names();
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (names[i] == name) {
                return sculpt.positions[base->landmarks[i]];
            }
        }
        return Vec3{};
    };
    const std::array<Vec3, 8> mode_centers = {
        std_lm_pos("nose_base_2"),  std_lm_pos("jaw_08"),   proc_lm["cheekbone_left"],
        proc_lm["cheekbone_right"], std_lm_pos("brow_l_2"), std_lm_pos("brow_r_2"),
        std_lm_pos("lip_outer_3"),  std_lm_pos("vertex"),
    };
    constexpr float kBumpMeters = 0.003F;
    constexpr float kInvTwoSigmaSq = 1.0F / (2.0F * 0.025F * 0.025F);
    for (std::size_t m = 0; m < mode_centers.size(); ++m) {
        FaceMode mode;
        mode.name = "mode_0" + std::to_string(m);
        mode.sigma = 1.0F;
        const Vec3 center = mode_centers[m];
        for (std::size_t v = 0; v < sculpt.positions.size(); ++v) {
            const float dx = to_float(sculpt.positions[v].x - center.x);
            const float dy = to_float(sculpt.positions[v].y - center.y);
            const float dz = to_float(sculpt.positions[v].z - center.z);
            const float d2 = (dx * dx) + (dy * dy) + (dz * dz);
            const float weight = slash::exp(-d2 * kInvTwoSigmaSq);
            const float amp = kBumpMeters * weight;
            if (amp > 1e-7F) {
                const Vec3& n = sculpt.normals[v];
                Vec3 dir = n;
                if (m == 0 || m == 1) {
                    dir = Vec3{0.0F, 0.0F, 1.0F};
                } else if (m == 6) {
                    const float sx =
                        std::clamp(to_float(sculpt.positions[v].x) / 0.015F, -1.0F, 1.0F);
                    dir = Vec3{static_cast<real_t>(sx), static_cast<real_t>(0.0F),
                               static_cast<real_t>(0.0F)};
                }
                mode.vertices.push_back(static_cast<std::uint32_t>(v));
                mode.offsets.push_back(Vec3{dir.x * static_cast<real_t>(amp),
                                            dir.y * static_cast<real_t>(amp),
                                            dir.z * static_cast<real_t>(amp)});
            }
        }
        base->identity.push_back(std::move(mode));
    }

    const auto& arkit_names = world::face_expression_names();
    const std::vector<std::vector<Vec3>> proc_exprs =
        world::face_expressions(face, head_shape, sculpt);
    const auto is_live_stand_in = [](std::string_view name) {
        return name == "jawOpen" || name == "eyeBlinkLeft" || name == "eyeBlinkRight" ||
               name == "mouthSmileLeft";
    };
    base->expressions.reserve(arkit_names.size() + kExtraExpressions.size());
    for (std::size_t i = 0; i < arkit_names.size(); ++i) {
        FaceMode mode;
        mode.name = std::string(arkit_names[i]);
        mode.sigma = 1.0F;
        if (is_live_stand_in(arkit_names[i]) && i < proc_exprs.size()) {
            const auto& deltas = proc_exprs[i];
            const bool is_blink_l = arkit_names[i] == "eyeBlinkLeft";
            const bool is_blink_r = arkit_names[i] == "eyeBlinkRight";
            const double max_eye_r = static_cast<double>(er) * (13.20833 / 12.0) + 0.0003;
            for (std::size_t v = 0; v < deltas.size(); ++v) {
                Vec3 d = deltas[v];
                const double len_sq = (static_cast<double>(d.x) * static_cast<double>(d.x)) +
                                      (static_cast<double>(d.y) * static_cast<double>(d.y)) +
                                      (static_cast<double>(d.z) * static_cast<double>(d.z));
                if (len_sq > 1e-14) {
                    if (is_blink_l || is_blink_r) {
                        const Vec3 ec = is_blink_l ? eye_l_center : eye_r_center;
                        const double px = static_cast<double>(sculpt.positions[v].x + d.x) -
                                          static_cast<double>(ec.x);
                        const double py = static_cast<double>(sculpt.positions[v].y + d.y) -
                                          static_cast<double>(ec.y);
                        const double pz = static_cast<double>(sculpt.positions[v].z + d.z) -
                                          static_cast<double>(ec.z);
                        const double dist = std::sqrt((px * px) + (py * py) + (pz * pz));
                        if (dist > 1e-6 && dist < max_eye_r) {
                            const double push = max_eye_r / dist;
                            d.x = static_cast<real_t>((px * push) + static_cast<double>(ec.x) -
                                                      static_cast<double>(sculpt.positions[v].x));
                            d.y = static_cast<real_t>((py * push) + static_cast<double>(ec.y) -
                                                      static_cast<double>(sculpt.positions[v].y));
                            d.z = static_cast<real_t>((pz * push) + static_cast<double>(ec.z) -
                                                      static_cast<double>(sculpt.positions[v].z));
                        }
                    }
                    mode.vertices.push_back(static_cast<std::uint32_t>(v));
                    mode.offsets.push_back(d);
                }
            }
        }
        base->expressions.push_back(std::move(mode));
    }
    for (const std::string_view extra : kExtraExpressions) {
        FaceMode mode;
        mode.name = std::string(extra);
        mode.sigma = 1.0F;
        base->expressions.push_back(std::move(mode));
    }

    base->region_sliders = build_region_sliders(*base);
    return base;
}

Vec3 rotate_xyz(Vec3 p, Vec3 r) {
    const Vec2f cx = cos_sin(to_float(r.x));
    const Vec2f cy = cos_sin(to_float(r.y));
    const Vec2f cz = cos_sin(to_float(r.z));
    const double y1 = (static_cast<double>(p.y) * cx.x) - (static_cast<double>(p.z) * cx.y);
    const double z1 = (static_cast<double>(p.y) * cx.y) + (static_cast<double>(p.z) * cx.x);
    const double x2 = (static_cast<double>(p.x) * cy.x) + (z1 * cy.y);
    const double z2 = (-static_cast<double>(p.x) * cy.y) + (z1 * cy.x);
    const double x3 = (x2 * cz.x) - (y1 * cz.y);
    const double y3 = (x2 * cz.y) + (y1 * cz.x);
    return Vec3{static_cast<real_t>(x3), static_cast<real_t>(y3), static_cast<real_t>(z2)};
}

}

std::shared_ptr<const FaceBase> stand_in_base() {
    static const std::shared_ptr<const FaceBase> kInstance = build_stand_in();
    return kInstance;
}

StandInScan stand_in_scan(const StandInScanOptions& options) {
    const auto base = stand_in_base();
    const ModelSurface& skin = base->rest.meshes[0].surfaces[0];
    std::vector<Vec3> positions(skin.vertices.size());
    std::vector<Vec3> normals(skin.vertices.size());
    for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
        positions[i] = Vec3{static_cast<real_t>(skin.vertices[i].position[0]),
                            static_cast<real_t>(skin.vertices[i].position[1]),
                            static_cast<real_t>(skin.vertices[i].position[2])};
        normals[i] = Vec3{static_cast<real_t>(skin.vertices[i].normal[0]),
                          static_cast<real_t>(skin.vertices[i].normal[1]),
                          static_cast<real_t>(skin.vertices[i].normal[2])};
    }

    const std::size_t mode_count = std::min(options.weights.size(), base->identity.size());
    for (std::size_t m = 0; m < mode_count; ++m) {
        const auto w = static_cast<double>(options.weights[m]);
        if (w == 0.0) {
            continue;
        }
        const FaceMode& mode = base->identity[m];
        for (std::size_t k = 0; k < mode.vertices.size(); ++k) {
            const std::uint32_t v = mode.vertices[k];
            if (v < positions.size()) {
                positions[v].x += static_cast<real_t>(static_cast<double>(mode.offsets[k].x) * w);
                positions[v].y += static_cast<real_t>(static_cast<double>(mode.offsets[k].y) * w);
                positions[v].z += static_cast<real_t>(static_cast<double>(mode.offsets[k].z) * w);
            }
        }
    }

    const Vec3 translation_m{
        static_cast<real_t>(static_cast<double>(options.translation_mm.x) * 0.001),
        static_cast<real_t>(static_cast<double>(options.translation_mm.y) * 0.001),
        static_cast<real_t>(static_cast<double>(options.translation_mm.z) * 0.001),
    };
    const auto scale = static_cast<double>(options.scale);
    const auto transform_point = [&](Vec3 p) {
        const Vec3 scaled{static_cast<real_t>(static_cast<double>(p.x) * scale),
                          static_cast<real_t>(static_cast<double>(p.y) * scale),
                          static_cast<real_t>(static_cast<double>(p.z) * scale)};
        const Vec3 rotated = rotate_xyz(scaled, options.rotation_radians);
        return Vec3{rotated.x + translation_m.x, rotated.y + translation_m.y,
                    rotated.z + translation_m.z};
    };

    StandInScan out;
    out.landmark_points.reserve(base->landmarks.size());
    for (const std::uint32_t idx : base->landmarks) {
        out.landmark_points.push_back(transform_point(positions[idx]));
    }

    const double noise_m = static_cast<double>(options.noise_mm) * 0.001;
    ModelSurface surface;
    surface.material = 0;
    surface.vertices.resize(skin.vertices.size());
    for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
        Vec3 p = positions[i];
        if (noise_m > 0.0) {
            const double n =
                static_cast<double>(hash_signed(options.seed, static_cast<std::uint32_t>(i))) *
                noise_m;
            p.x += static_cast<real_t>(static_cast<double>(normals[i].x) * n);
            p.y += static_cast<real_t>(static_cast<double>(normals[i].y) * n);
            p.z += static_cast<real_t>(static_cast<double>(normals[i].z) * n);
        }
        const Vec3 moved = transform_point(p);
        const Vec3 nrot = rotate_xyz(normals[i], options.rotation_radians);
        surface.vertices[i] = skin.vertices[i];
        surface.vertices[i].position = {to_float(moved.x), to_float(moved.y), to_float(moved.z)};
        surface.vertices[i].normal = {to_float(nrot.x), to_float(nrot.y), to_float(nrot.z)};
    }

    if (options.keep_triangles > 0.0F && options.keep_triangles < 1.0F && !skin.indices.empty()) {
        const std::size_t tri_count = skin.indices.size() / 3;
        const std::size_t target_tris = std::max<std::size_t>(
            1, static_cast<std::size_t>(std::llround(static_cast<double>(tri_count) *
                                                     static_cast<double>(options.keep_triangles))));
        const std::size_t target_indices = target_tris * 3;
        std::vector<float> pos_floats(surface.vertices.size() * 3);
        for (std::size_t i = 0; i < surface.vertices.size(); ++i) {
            pos_floats[(i * 3) + 0] = surface.vertices[i].position[0];
            pos_floats[(i * 3) + 1] = surface.vertices[i].position[1];
            pos_floats[(i * 3) + 2] = surface.vertices[i].position[2];
        }
        surface.indices.resize(skin.indices.size());
        float error = 0.0F;
        const std::size_t kept = meshopt_simplify(
            surface.indices.data(), skin.indices.data(), skin.indices.size(), pos_floats.data(),
            surface.vertices.size(), sizeof(float) * 3, target_indices, 1.0F, 0, &error);
        surface.indices.resize(kept);
    } else {
        surface.indices = skin.indices;
    }

    ModelMaterial mat;
    mat.name = "scan";
    mat.standard.albedo_color = {0.78F, 0.62F, 0.54F, 1.0F};
    mat.standard.roughness = 0.55F;
    out.scan.materials.push_back(std::move(mat));

    ModelMesh mesh;
    mesh.name = "scan";
    mesh.surfaces.push_back(std::move(surface));
    out.scan.meshes.push_back(std::move(mesh));
    ModelPart part;
    part.node = "scan";
    part.mesh = 0;
    out.scan.parts.push_back(std::move(part));
    return out;
}

}
