#include "slash/scene3d/character.hpp"

#include "anatomy.hpp"
#include "rig_builder.hpp"

#include "slash/core/json.hpp"
#include "slash/scene3d/humanoid.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {
namespace {

using world::Affine3D;
using world::CharacterMeasures;
using world::CharacterRecipe;
using world::Covering;
using world::Garment;
using world::Region;
using namespace rig; // NOLINT(google-build-using-namespace)

std::pair<float, float> surface_of(std::string_view material) {
    if (material == "leather") {
        return {0.55F, 0.0F};
    }
    if (material == "metal") {
        return {0.35F, 1.0F};
    }
    if (material == "silk") {
        return {0.3F, 0.0F};
    }
    if (material == "fur") {
        return {1.0F, 0.0F};
    }
    return {0.9F, 0.0F};
}

constexpr std::array<std::string_view, 2> kSides{"Left", "Right"};
constexpr std::array<std::string_view, 4> kFingers{"Index", "Middle", "Ring", "Little"};
constexpr std::array<std::string_view, 3> kPhalanges{"Proximal", "Intermediate", "Distal"};
constexpr std::array<std::string_view, 3> kThumb{"ThumbMetacarpal", "ThumbProximal", "ThumbDistal"};

real_t side_sign(std::string_view side) {
    return side == "Left" ? 1.0F : -1.0F;
}

Affine3D arc(Vec3 a, Vec3 b) {
    a = normalized(a);
    b = normalized(b);
    const real_t c = dot(a, b);
    Affine3D out;
    if (c < -0.9999F) {
        const Vec3 axis = normalized(std::abs(a.x) < 0.9F ? cross(a, {1.0F, 0.0F, 0.0F})
                                                          : cross(a, {0.0F, 1.0F, 0.0F}));
        out.x = (axis * (2.0F * axis.x)) - Vec3{1.0F, 0.0F, 0.0F};
        out.y = (axis * (2.0F * axis.y)) - Vec3{0.0F, 1.0F, 0.0F};
        out.z = (axis * (2.0F * axis.z)) - Vec3{0.0F, 0.0F, 1.0F};
        return out;
    }
    const Vec3 v = cross(a, b);
    const real_t k = 1.0F / (1.0F + c);
    const auto turn = [&](Vec3 u) { return (u * c) + cross(v, u) + (v * (dot(v, u) * k)); };
    out.x = turn({1.0F, 0.0F, 0.0F});
    out.y = turn({0.0F, 1.0F, 0.0F});
    out.z = turn({0.0F, 0.0F, 1.0F});
    return out;
}

Quat turn_about(Vec3 axis, float angle) {
    const Vec3 a = normalized(axis);
    const Vec2f cs = cos_sin(angle * 0.5F);
    return {a.x * cs.y, a.y * cs.y, a.z * cs.y, cs.x};
}

struct HandFrame {
    Vec3 wrist;
    Vec3 along;
    Vec3 front;
    Vec3 palm;
};

HandFrame hand_frame(Vec3 lower, Vec3 wrist, real_t side) {
    HandFrame f;
    f.wrist = wrist;
    f.along = normalized(wrist - lower);
    f.front = normalized(Vec3{0.0F, 0.0F, 1.0F} - (f.along * f.along.z));
    const Vec3 n = cross(f.along, f.front);
    f.palm = n.x * side < 0.0F ? n : n * -1.0F;
    return f;
}

struct FingerShape {
    real_t along;
    real_t across;
    real_t spread;
    real_t length;
    real_t radius;
};
constexpr std::array<FingerShape, 4> kFingerShapes{{
    {0.97F, 0.72F, 0.06F, 0.92F, 0.21F},
    {1.0F, 0.24F, 0.0F, 1.0F, 0.22F},
    {0.97F, -0.24F, -0.05F, 0.95F, 0.21F},
    {0.9F, -0.68F, -0.12F, 0.76F, 0.18F},
}};
constexpr std::array<real_t, 3> kPhalanxShares{0.45F, 0.30F, 0.25F};
constexpr std::array<real_t, 3> kThumbShares{0.38F, 0.34F, 0.28F};
constexpr real_t kThumbRadius = 0.26F;

real_t palm_length(const CharacterMeasures& m) {
    return m.hand * 0.45F;
}

real_t finger_length(const CharacterMeasures& m) {
    return m.hand * 0.55F;
}

real_t palm_half_width(const CharacterMeasures& m) {
    return m.forearm_radius * 1.1F;
}

struct StandardHeadPlacement {
    Vec3 offset;
    Vec3 neck;
    Vec3 head;
    Vec3 jaw;
    Vec3 left_eye;
    Vec3 right_eye;
    real_t mouth_y = 0.0F;
};

std::optional<std::size_t> standard_landmark_idx(std::string_view name) {
    const auto& names = world::standard_landmark_names();
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == name) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<Vec3> surface_centroid(const ModelSurface& surf) {
    if (surf.vertices.empty()) {
        return std::nullopt;
    }
    double sx = 0.0;
    double sy = 0.0;
    double sz = 0.0;
    for (const render::Vertex3D& v : surf.vertices) {
        sx += static_cast<double>(v.position[0]);
        sy += static_cast<double>(v.position[1]);
        sz += static_cast<double>(v.position[2]);
    }
    const double inv = 1.0 / static_cast<double>(surf.vertices.size());
    return Vec3{static_cast<real_t>(sx * inv), static_cast<real_t>(sy * inv),
                static_cast<real_t>(sz * inv)};
}

StandardHeadPlacement compute_standard_head_placement(const StandardHead& head,
                                                      const CharacterMeasures& m) {
    StandardHeadPlacement out;
    const ModelSurface& skin = head.model.meshes[0].surfaces[0];
    float min_y = std::numeric_limits<float>::infinity();
    for (const render::Vertex3D& v : skin.vertices) {
        min_y = std::min(min_y, v.position[1]);
    }
    if (!std::isfinite(min_y)) {
        min_y = 0.0F;
    }
    const float collar_band = min_y + 0.012F;
    double cx_sum = 0.0;
    double cz_sum = 0.0;
    std::size_t collar_count = 0;
    for (const render::Vertex3D& v : skin.vertices) {
        if (v.position[1] <= collar_band) {
            cx_sum += static_cast<double>(v.position[0]);
            cz_sum += static_cast<double>(v.position[2]);
            ++collar_count;
        }
    }
    const real_t collar_cx =
        collar_count > 0 ? static_cast<real_t>(cx_sum / static_cast<double>(collar_count)) : 0.0F;
    const real_t collar_cz =
        collar_count > 0 ? static_cast<real_t>(cz_sum / static_cast<double>(collar_count)) : 0.0F;
    out.offset = {-collar_cx, static_cast<real_t>(m.shoulder) - static_cast<real_t>(min_y),
                  -collar_cz};
    out.neck = {0.0F, m.shoulder, 0.0F};

    const auto eye_l_c = head.model.meshes[0].surfaces.size() > 1
                             ? surface_centroid(head.model.meshes[0].surfaces[1])
                             : std::nullopt;
    const auto eye_r_c = head.model.meshes[0].surfaces.size() > 2
                             ? surface_centroid(head.model.meshes[0].surfaces[2])
                             : std::nullopt;
    const real_t default_eye_y = m.head_base + (m.head_height * 0.52F);
    out.left_eye = eye_l_c ? (*eye_l_c + out.offset)
                           : Vec3{m.head_radius * 0.35F, default_eye_y, m.head_radius * 0.72F};
    out.right_eye = eye_r_c ? (*eye_r_c + out.offset)
                            : Vec3{-m.head_radius * 0.35F, default_eye_y, m.head_radius * 0.72F};

    std::optional<Vec3> tragus_mid;
    const auto tl = standard_landmark_idx("tragus_l");
    const auto tr = standard_landmark_idx("tragus_r");
    if (tl && tr && *tl < head.landmarks.size() && *tr < head.landmarks.size() &&
        head.landmarks[*tl] < skin.vertices.size() && head.landmarks[*tr] < skin.vertices.size()) {
        const auto& pl = skin.vertices[head.landmarks[*tl]].position;
        const auto& pr = skin.vertices[head.landmarks[*tr]].position;
        tragus_mid = Vec3{static_cast<real_t>(
                              0.5 * (static_cast<double>(pl[0]) + static_cast<double>(pr[0]))),
                          static_cast<real_t>(
                              0.5 * (static_cast<double>(pl[1]) + static_cast<double>(pr[1]))),
                          static_cast<real_t>(
                              0.5 * (static_cast<double>(pl[2]) + static_cast<double>(pr[2])))} +
                     out.offset;
    }

    std::optional<Vec3> baked_head;
    std::optional<Vec3> baked_jaw;
    if (!tragus_mid && !head.model.nodes.empty()) {
        const std::vector<Affine3D> globals = node_globals(head.model, rest_pose(head.model));
        for (std::size_t i = 0; i < head.model.nodes.size() && i < globals.size(); ++i) {
            if (head.model.nodes[i].name == "Head") {
                baked_head = globals[i].origin + out.offset;
            } else if (head.model.nodes[i].name == "Jaw") {
                baked_jaw = globals[i].origin + out.offset;
            }
        }
    }

    if (tragus_mid) {
        out.jaw = *tragus_mid;
        out.head = {tragus_mid->x, std::max<real_t>(m.shoulder + 0.015F, tragus_mid->y - 0.025F),
                    tragus_mid->z};
    } else if (baked_head || baked_jaw) {
        const Vec3 fallback_jaw{0.0F, m.head_base + (m.head_height * 0.45F), 0.0F};
        out.jaw = baked_jaw.value_or(baked_head ? (*baked_head + Vec3{0.0F, 0.025F, 0.0F})
                                                : fallback_jaw);
        out.head = baked_head.value_or(
            Vec3{out.jaw.x, std::max<real_t>(m.shoulder + 0.015F, out.jaw.y - 0.025F), out.jaw.z});
    } else {
        out.jaw = {0.0F, m.head_base + (m.head_height * 0.45F), 0.0F};
        out.head = {0.0F, std::max<real_t>(m.shoulder + 0.015F, out.jaw.y - 0.025F), 0.0F};
    }

    out.mouth_y = m.head_base + (m.head_height * 0.30F);
    if (const auto lip = standard_landmark_idx("lip_outer_3");
        lip && *lip < head.landmarks.size() && head.landmarks[*lip] < skin.vertices.size()) {
        out.mouth_y =
            static_cast<real_t>(skin.vertices[head.landmarks[*lip]].position[1]) + out.offset.y;
    }
    return out;
}

std::vector<Bone> skeleton(const CharacterMeasures& m, const world::CharacterFace& face,
                           const StandardHeadPlacement* standard = nullptr) {
    const std::span<const ProfileBone> profile = humanoid_profile();
    std::vector<Bone> bones(profile.size());
    std::vector<bool> aimed(profile.size(), false);
    const auto bone = [&](std::string_view name) -> Bone& {
        return bones.at(static_cast<std::size_t>(find_profile_bone(name)));
    };
    const auto aim = [&](std::string_view name, Vec3 tail) {
        bone(name).tail = tail;
        aimed.at(static_cast<std::size_t>(find_profile_bone(name))) = true;
    };
    for (std::size_t i = 0; i < profile.size(); ++i) {
        bones[i].name = std::string(profile[i].name);
        bones[i].parent = find_profile_bone(profile[i].parent);
    }
    const real_t base = m.head_base;
    const real_t hr = m.head_radius;
    const real_t hh = m.head_height;
    bone("Hips").head = {0.0F, m.hip, 0.0F};
    bone("Spine").head = {0.0F, m.waist, 0.0F};
    bone("Chest").head = {0.0F, m.chest, 0.0F};
    bone("UpperChest").head = {0.0F, m.chest + ((m.shoulder - m.chest) * 0.5F), 0.0F};
    if (standard != nullptr) {
        bone("Neck").head = standard->neck;
        bone("Head").head = standard->head;
        bone("Jaw").head = standard->jaw;
    } else {
        bone("Neck").head = {0.0F, m.shoulder, 0.0F};
        bone("Head").head = {0.0F, base, 0.0F};
        bone("Jaw").head = {0.0F, base + (hh * 0.42F), hr * 0.1F};
    }
    const world::FaceEyes eyes =
        standard != nullptr
            ? world::FaceEyes{.left = standard->left_eye, .right = standard->right_eye}
            : world::face_eyes(face, world::character_head(m));
    const Vec2 out = cos_sin(world::kRestArmOut);
    for (const std::string_view side_name : kSides) {
        const real_t side = side_sign(side_name);
        const std::string name(side_name);
        bone(name + "Eye").head = side > 0.0F ? eyes.left : eyes.right;
        const Vec3 down{side * out.y, -out.x, 0.0F};
        const Vec3 upper{side * m.shoulder_half_width, m.shoulder - (m.arm_radius * 0.5F), 0.0F};
        const Vec3 lower = upper + (down * m.upper_arm);
        const Vec3 wrist = lower + (down * m.lower_arm);
        bone(name + "Shoulder").head = {side * m.neck_radius, m.shoulder, 0.0F};
        bone(name + "UpperArm").head = upper;
        bone(name + "LowerArm").head = lower;
        bone(name + "Hand").head = wrist;
        const HandFrame f = hand_frame(lower, wrist, side);
        const real_t pl = palm_length(m);
        const real_t w = palm_half_width(m);
        for (std::size_t i = 0; i < kFingers.size(); ++i) {
            const FingerShape& shape = kFingerShapes[i];
            const Vec3 dir = normalized(f.along + (f.front * shape.spread));
            const real_t length = finger_length(m) * shape.length;
            Vec3 at = wrist + (f.along * (pl * shape.along)) + (f.front * (w * shape.across));
            for (std::size_t j = 0; j < kPhalanges.size(); ++j) {
                const std::string phalanx =
                    name + std::string(kFingers[i]) + std::string(kPhalanges[j]);
                bone(phalanx).head = at;
                at = at + (dir * (length * kPhalanxShares[j]));
                aim(phalanx, at);
            }
        }
        const Vec3 thumb_dir = normalized((f.along * 0.7F) + (f.front * 0.62F) + (f.palm * 0.25F));
        const real_t thumb = m.hand * 0.52F;
        Vec3 at =
            wrist + (f.along * (pl * 0.12F)) + (f.front * (w * 0.55F)) + (f.palm * (w * 0.15F));
        for (std::size_t j = 0; j < kThumb.size(); ++j) {
            const std::string phalanx = name + std::string(kThumb[j]);
            bone(phalanx).head = at;
            at = at + (thumb_dir * (thumb * kThumbShares[j]));
            aim(phalanx, at);
        }
        bone(name + "UpperLeg").head = {side * m.leg_offset, m.hip, 0.0F};
        bone(name + "LowerLeg").head = {side * m.leg_offset, m.knee, 0.0F};
        bone(name + "Foot").head = {side * m.leg_offset, m.ankle, 0.0F};
        bone(name + "Toes").head = {side * m.leg_offset, 0.0F, m.foot_length * 0.6F};
        aim(name + "Toes", {side * m.leg_offset, 0.0F, m.foot_length * 0.95F});
    }

    for (std::size_t i = 0; i < profile.size(); ++i) {
        if (aimed[i]) {
            continue;
        }
        if (profile[i].tail_direction == TailDirection::SpecificChild) {
            bones[i].tail = bone(profile[i].tail).head;
            aimed[i] = true;
        } else if (profile[i].tail_direction == TailDirection::AverageChildren) {
            Vec3 sum;
            int count = 0;
            for (std::size_t c = 0; c < profile.size(); ++c) {
                if (bones[c].parent == static_cast<int>(i)) {
                    sum = sum + bones[c].head;
                    ++count;
                }
            }
            if (count > 0) {
                bones[i].tail = sum * (1.0F / static_cast<real_t>(count));
                aimed[i] = true;
            }
        }
    }
    std::vector<Affine3D> reference(profile.size());
    for (std::size_t i = 0; i < profile.size(); ++i) {
        const std::array<float, 9>& b = profile[i].basis;
        Affine3D local;
        local.x = {b[0], b[3], b[6]};
        local.y = {b[1], b[4], b[7]};
        local.z = {b[2], b[5], b[8]};
        reference[i] = bones[i].parent >= 0
                           ? reference[static_cast<std::size_t>(bones[i].parent)] * local
                           : local;
        const Vec3 span = bones[i].tail - bones[i].head;
        if (aimed[i] && length(span) > 0.000001F) {
            bones[i].turn = arc(reference[i].y, span) * reference[i];
        } else if (bones[i].parent >= 0) {
            const auto p = static_cast<std::size_t>(bones[i].parent);
            bones[i].turn = (bones[p].turn * reference[p].inverse()) * reference[i];
            bones[i].tail = bones[i].head;
        } else {
            bones[i].turn = reference[i];
            bones[i].tail = bones[i].head;
        }
    }
    for (const std::string_view side_name : kSides) {
        const std::string name(side_name);
        const auto twist = [&](const std::string& limb, const std::string& next, real_t share) {
            const Bone& parent = bone(name + limb);
            const Vec3 head = lerp(parent.head, bone(name + next).head, share);
            bones.push_back({.name = name + limb + "Twist",
                             .parent = find_profile_bone(name + limb),
                             .head = head,
                             .turn = parent.turn,
                             .tail = parent.tail});
        };
        twist("UpperArm", "LowerArm", 0.3F);
        twist("LowerArm", "Hand", 0.65F);
        twist("UpperLeg", "LowerLeg", 0.3F);
        twist("LowerLeg", "Foot", 0.65F);
    }
    return bones;
}

struct Body {
    const CharacterMeasures& m;
    const std::vector<Bone>& bones;
    Builder& out;
    real_t mouth_line = 0.0F;

    [[nodiscard]] std::size_t bone(std::string_view name) const { return bone_index(bones, name); }
    [[nodiscard]] Vec3 head_of(std::string_view name) const { return bones[bone(name)].head; }

    void limb(Vec3 a, Vec3 b, float radius, float from, float to, int material,
              const Weigh& weigh) const {
        const Vec3 start = lerp(a, b, from);
        const Vec3 end = lerp(a, b, to);
        const real_t span = length(end - start);
        out.add(capsule(radius, static_cast<float>(span)),
                placed(facing(end - start), {1, 1, 1}, lerp(start, end, 0.5F)), material, weigh);
    }

    void limb(Vec3 a, Vec3 b, float radius, float from, float to, int material,
              std::size_t joint) const {
        const VertexWeights weights = one_joint(joint);
        limb(a, b, radius, from, to, material, [weights](Vec3) { return weights; });
    }

    [[nodiscard]] Weigh along(Vec3 a, Vec3 b, std::string_view before, std::string_view self,
                              std::string_view twist, bool upper, std::string_view after) const {
        const std::size_t first = bone(before);
        const std::size_t own = bone(self);
        const std::size_t turned = twist.empty() ? own : bone(twist);
        const std::size_t next = bone(after);
        const Vec3 span = b - a;
        const real_t span2 = std::max<real_t>(dot(span, span), 0.000001F);
        return [=](Vec3 p) {
            const real_t at = dot(p - a, span) / span2;
            const real_t share = upper ? 1.0F - ramp(0.1F, 0.75F, at) : ramp(0.25F, 0.9F, at);
            VertexWeights weights = blend_joints(own, turned, static_cast<float>(share));
            const real_t into_first = std::clamp<real_t>(1.0F - (at / 0.15F), 0.0F, 1.0F);
            const real_t into_next = std::clamp<real_t>((at - 0.85F) / 0.15F, 0.0F, 1.0F);
            weights = mix_weights(weights, one_joint(first), static_cast<float>(0.5F * into_first));
            return mix_weights(weights, one_joint(next), static_cast<float>(0.5F * into_next));
        };
    }

    [[nodiscard]] VertexWeights trunk_at(real_t y) const {
        const real_t upper = head_of("UpperChest").y;
        const std::array<std::pair<real_t, std::size_t>, 4> centers{{
            {(m.hip + m.waist) * 0.5F, bone("Hips")},
            {(m.waist + m.chest) * 0.5F, bone("Spine")},
            {(m.chest + upper) * 0.5F, bone("Chest")},
            {(upper + m.shoulder) * 0.5F, bone("UpperChest")},
        }};
        if (y <= centers[0].first) {
            return one_joint(centers[0].second);
        }
        for (std::size_t i = 0; i + 1 < centers.size(); ++i) {
            if (y <= centers[i + 1].first) {
                return blend_joints(
                    centers[i].second, centers[i + 1].second,
                    static_cast<float>(ramp(centers[i].first, centers[i + 1].first, y)));
            }
        }
        return one_joint(centers.back().second);
    }

    [[nodiscard]] Weigh trunk() const {
        return [this](Vec3 p) { return trunk_at(p.y); };
    }

    void torso(float grow, int material) const {
        const Vec3 center{0.0F, ((m.waist + m.shoulder) * 0.5F) - (0.02F * m.scale), 0.0F};
        const Vec3 radii{m.chest_half_width + grow,
                         ((m.shoulder - m.waist) * 0.5F) + (0.03F * m.scale) + grow,
                         m.chest_depth + grow};
        out.add(unit_sphere(), placed(radii, center), material, trunk());
        const Vec3 left = head_of("LeftUpperArm");
        const Vec3 right = head_of("RightUpperArm");
        const std::size_t chest = bone("UpperChest");
        const std::array<std::size_t, 2> shoulders{bone("LeftShoulder"), bone("RightShoulder")};
        const std::array<std::size_t, 2> arms{bone("LeftUpperArmTwist"),
                                              bone("RightUpperArmTwist")};
        const real_t inner = m.neck_radius;
        const real_t outer = m.shoulder_half_width;
        out.add(capsule((m.arm_radius * 1.1F) + grow, static_cast<float>(length(left - right))),
                placed(facing(left - right), {1, 1, 1}, lerp(left, right, 0.5F)), material,
                [=](Vec3 p) {
                    const std::size_t s = p.x >= 0.0F ? 0 : 1;
                    const real_t x = std::abs(p.x);
                    const VertexWeights weights = blend_joints(
                        chest, shoulders.at(s), static_cast<float>(ramp(inner, outer, x)));
                    return mix_weights(
                        weights, one_joint(arms.at(s)),
                        static_cast<float>(0.5F * ramp(outer * 0.85F, outer * 1.15F, x)));
                });
    }

    void pelvis(float grow, int material) const {
        const Vec3 center{0.0F, (m.hip + m.waist) * 0.5F, 0.0F};
        const Vec3 radii{m.hip_half_width + grow,
                         ((m.waist - m.hip) * 0.5F) + (0.06F * m.scale) + grow, m.hip_depth + grow};
        out.add(unit_sphere(), placed(radii, center), material, trunk());
    }

    void hand(std::string_view side_name, float grow, int material) const {
        const std::string side(side_name);
        const HandFrame f =
            hand_frame(head_of(side + "LowerArm"), head_of(side + "Hand"), side_sign(side));
        const real_t pl = palm_length(m);
        const real_t w = palm_half_width(m);
        Affine3D turn;
        turn.x = f.front;
        turn.y = f.along;
        turn.z = cross(f.front, f.along);
        out.add(unit_sphere(),
                placed(turn, {w + grow, (pl * 0.58F) + grow, (w * 0.5F) + grow},
                       f.wrist + (f.along * (pl * 0.5F))),
                material, bone(side + "Hand"));
        const auto phalanx = [&](const std::string& name, real_t radius) {
            const Bone& b = bones[bone(name)];
            limb(b.head, b.tail, static_cast<float>(radius) + grow, 0.0F, 1.0F, material,
                 bone(name));
        };
        for (std::size_t i = 0; i < kFingers.size(); ++i) {
            for (std::size_t j = 0; j < kPhalanges.size(); ++j) {
                const real_t taper = j == 2 ? 0.9F : 1.0F;
                phalanx(side + std::string(kFingers[i]) + std::string(kPhalanges[j]),
                        w * kFingerShapes[i].radius * taper);
            }
        }
        for (std::size_t j = 0; j < kThumb.size(); ++j) {
            phalanx(side + std::string(kThumb[j]), w * kThumbRadius * (j == 2 ? 0.9F : 1.0F));
        }
    }

    void arms(Region region, float grow, float from, float to, int material) const {
        for (const std::string_view side_name : kSides) {
            const std::string side(side_name);
            const Vec3 upper = head_of(side + "UpperArm");
            const Vec3 lower = head_of(side + "LowerArm");
            const Vec3 hand_at = head_of(side + "Hand");
            if (region == Region::UpperArms) {
                limb(upper, lower, m.arm_radius + grow, from, to, material,
                     along(upper, lower, side + "Shoulder", side + "UpperArm",
                           side + "UpperArmTwist", true, side + "LowerArm"));
            } else if (region == Region::LowerArms) {
                limb(lower, hand_at, m.forearm_radius + grow, from, to, material,
                     along(lower, hand_at, side + "UpperArm", side + "LowerArm",
                           side + "LowerArmTwist", false, side + "Hand"));
            } else {
                hand(side, grow, material);
            }
        }
    }

    void legs(Region region, float grow, float from, float to, int material) const {
        for (const std::string_view side_name : kSides) {
            const std::string side(side_name);
            const Vec3 hip = head_of(side + "UpperLeg");
            const Vec3 knee = head_of(side + "LowerLeg");
            const Vec3 ankle = head_of(side + "Foot");
            if (region == Region::UpperLegs) {
                limb(hip, knee, m.thigh_radius + grow, from, to, material,
                     along(hip, knee, "Hips", side + "UpperLeg", side + "UpperLegTwist", true,
                           side + "LowerLeg"));
            } else if (region == Region::LowerLegs) {
                const float radius = m.calf_radius + grow;
                const Vec3 end{ankle.x, std::max<real_t>(ankle.y, radius), ankle.z};
                limb(knee, end, radius, from, to, material,
                     along(knee, ankle, side + "UpperLeg", side + "LowerLeg",
                           side + "LowerLegTwist", false, side + "Foot"));
            } else {
                const real_t half = (m.ankle * 0.6F) + grow;
                const Vec3 center{ankle.x, half, m.foot_length * 0.3F};
                const std::size_t foot = bone(side + "Foot");
                const std::size_t toes = bone(side + "Toes");
                const real_t start = m.foot_length * 0.45F;
                const real_t end = m.foot_length * 0.7F;
                out.add(
                    unit_sphere(),
                    placed({(m.calf_radius * 1.05F) + grow, half, (m.foot_length * 0.6F) + grow},
                           center),
                    material, [=](Vec3 p) {
                        return blend_joints(foot, toes, static_cast<float>(ramp(start, end, p.z)));
                    });
            }
        }
    }

    [[nodiscard]] real_t mouth() const { return mouth_line; }
    [[nodiscard]] Weigh jaw_weights() const {
        const std::size_t head = bone("Head");
        const std::size_t jaw = bone("Jaw");
        const real_t line = mouth();
        const real_t hh = m.head_height;
        const real_t hr = m.head_radius;
        return [=](Vec3 p) {
            const real_t below = 1.0F - ramp(line - (hh * 0.02F), line + (hh * 0.01F), p.y);
            const real_t front = ramp(0.0F, hr * 0.5F, p.z);
            return blend_joints(head, jaw, static_cast<float>(below * front));
        };
    }
};

template <typename Keep>
MeshData head_part(const world::SculptedHead& head, Keep keep, real_t grow = 0.0F,
                   std::vector<std::uint32_t>* from = nullptr) {
    MeshData out;
    std::vector<std::uint32_t> remap(head.positions.size(), UINT32_MAX);
    for (std::size_t t = 0; t < head.areas.size(); ++t) {
        if (!keep(t)) {
            continue;
        }
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t index = head.indices[(t * 3) + k];
            if (remap[index] == UINT32_MAX) {
                remap[index] = static_cast<std::uint32_t>(out.vertices.size());
                if (from != nullptr) {
                    from->push_back(index);
                }
                const Vec3 n = head.normals[index];
                const Vec3 p = head.positions[index] + (n * grow);
                Vec3 tangent = cross({0.0F, 1.0F, 0.0F}, n);
                tangent = length(tangent) > 0.0F ? normalized(tangent) : Vec3{1.0F, 0.0F, 0.0F};
                render::Vertex3D vertex;
                vertex.position = {static_cast<float>(p.x), static_cast<float>(p.y),
                                   static_cast<float>(p.z)};
                vertex.normal = {static_cast<float>(n.x), static_cast<float>(n.y),
                                 static_cast<float>(n.z)};
                vertex.tangent = {static_cast<float>(tangent.x), static_cast<float>(tangent.y),
                                  static_cast<float>(tangent.z), 1.0F};
                vertex.uv = {static_cast<float>(head.uvs[index].x),
                             static_cast<float>(head.uvs[index].y)};
                out.vertices.push_back(vertex);
            }
            out.indices.push_back(remap[index]);
        }
    }
    return out;
}

struct CollarNode {
    Vec3 pos;
    std::vector<std::uint32_t> skin_vertices;
};

using WeldKey = std::array<std::int64_t, 3>;

WeldKey weld_key(const std::array<float, 3>& p) {
    return {std::llround(static_cast<double>(p[0]) * 10000.0),
            std::llround(static_cast<double>(p[1]) * 10000.0),
            std::llround(static_cast<double>(p[2]) * 10000.0)};
}

std::vector<CollarNode> extract_collar_ring(const ModelSurface& skin) {
    std::map<WeldKey, std::size_t> key_to_weld;
    std::vector<std::vector<std::uint32_t>> weld_members;
    std::vector<Vec3> weld_pos;
    std::vector<std::size_t> vert_to_weld(skin.vertices.size(), 0);
    for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
        const WeldKey k = weld_key(skin.vertices[i].position);
        const auto [it, inserted] = key_to_weld.emplace(k, weld_members.size());
        if (inserted) {
            weld_members.emplace_back();
            weld_pos.push_back({static_cast<real_t>(skin.vertices[i].position[0]),
                                static_cast<real_t>(skin.vertices[i].position[1]),
                                static_cast<real_t>(skin.vertices[i].position[2])});
        }
        vert_to_weld[i] = it->second;
        weld_members[it->second].push_back(static_cast<std::uint32_t>(i));
    }

    std::map<std::pair<std::size_t, std::size_t>, int> edge_counts;
    for (std::size_t t = 0; t + 2 < skin.indices.size(); t += 3) {
        const std::array<std::size_t, 3> tri = {
            vert_to_weld[skin.indices[t]],
            vert_to_weld[skin.indices[t + 1]],
            vert_to_weld[skin.indices[t + 2]],
        };
        if (tri[0] == tri[1] || tri[1] == tri[2] || tri[2] == tri[0]) {
            continue;
        }
        for (int e = 0; e < 3; ++e) {
            ++edge_counts[{tri[static_cast<std::size_t>(e)],
                           tri[static_cast<std::size_t>((e + 1) % 3)]}];
        }
    }

    std::map<std::size_t, std::vector<std::size_t>> boundary_next;
    for (const auto& [edge, count] : edge_counts) {
        if (count == 1 && !edge_counts.contains({edge.second, edge.first})) {
            boundary_next[edge.first].push_back(edge.second);
        }
    }

    std::set<std::pair<std::size_t, std::size_t>> visited;
    std::vector<std::size_t> best_loop;
    double best_avg_y = std::numeric_limits<double>::infinity();
    for (const auto& [start, nexts] : boundary_next) {
        for (const std::size_t first_next : nexts) {
            if (visited.contains({start, first_next})) {
                continue;
            }
            std::vector<std::size_t> loop;
            std::size_t curr = start;
            std::size_t nxt = first_next;
            std::set<std::size_t> in_loop;
            bool closed = false;
            for (std::size_t step = 0; step <= boundary_next.size() + 2; ++step) {
                visited.insert({curr, nxt});
                loop.push_back(curr);
                in_loop.insert(curr);
                if (nxt == start) {
                    closed = true;
                    break;
                }
                if (in_loop.contains(nxt)) {
                    break;
                }
                const auto it = boundary_next.find(nxt);
                if (it == boundary_next.end() || it->second.empty()) {
                    break;
                }
                std::size_t chosen = it->second.front();
                for (const std::size_t cand : it->second) {
                    if (!visited.contains({nxt, cand})) {
                        chosen = cand;
                        break;
                    }
                }
                curr = nxt;
                nxt = chosen;
            }
            if (!closed || loop.size() < 8) {
                continue;
            }
            double cx = 0.0;
            double cy = 0.0;
            double cz = 0.0;
            for (const std::size_t w : loop) {
                cx += static_cast<double>(weld_pos[w].x);
                cy += static_cast<double>(weld_pos[w].y);
                cz += static_cast<double>(weld_pos[w].z);
            }
            const double inv = 1.0 / static_cast<double>(loop.size());
            cx *= inv;
            cy *= inv;
            cz *= inv;
            unsigned quads = 0;
            for (const std::size_t w : loop) {
                const double dx = static_cast<double>(weld_pos[w].x) - cx;
                const double dz = static_cast<double>(weld_pos[w].z) - cz;
                const unsigned q = (dx >= 0.0 ? 0U : 1U) | (dz >= 0.0 ? 0U : 2U);
                quads |= (1U << q);
            }
            if (quads == 0xFU && cy < best_avg_y) {
                best_avg_y = cy;
                best_loop = std::move(loop);
            }
        }
    }

    std::vector<CollarNode> ring;
    if (!best_loop.empty()) {
        ring.reserve(best_loop.size());
        for (const std::size_t w : best_loop) {
            ring.push_back({.pos = weld_pos[w], .skin_vertices = weld_members[w]});
        }
    } else {
        float min_y = std::numeric_limits<float>::infinity();
        for (const render::Vertex3D& v : skin.vertices) {
            min_y = std::min(min_y, v.position[1]);
        }
        double cx = 0.0;
        double cz = 0.0;
        std::size_t cnt = 0;
        for (const render::Vertex3D& v : skin.vertices) {
            if (v.position[1] <= min_y + 0.02F) {
                cx += static_cast<double>(v.position[0]);
                cz += static_cast<double>(v.position[2]);
                ++cnt;
            }
        }
        if (cnt > 0) {
            cx /= static_cast<double>(cnt);
            cz /= static_cast<double>(cnt);
        }
        constexpr std::size_t kBins = 32;
        std::array<std::optional<std::size_t>, kBins> bins;
        std::array<double, kBins> bin_y{};
        bin_y.fill(std::numeric_limits<double>::infinity());
        for (const float band : {0.015F, 0.030F, 0.050F}) {
            std::size_t filled = 0;
            for (std::size_t w = 0; w < weld_pos.size(); ++w) {
                if (static_cast<double>(weld_pos[w].y) > static_cast<double>(min_y + band)) {
                    continue;
                }
                const double dx = static_cast<double>(weld_pos[w].x) - cx;
                const double dz = static_cast<double>(weld_pos[w].z) - cz;
                if ((dx * dx) + (dz * dz) < 0.008 * 0.008) {
                    continue;
                }
                const float angle = slash::atan2(static_cast<float>(dz), static_cast<float>(dx));
                const float norm =
                    (angle + std::numbers::pi_v<float>) / (2.0F * std::numbers::pi_v<float>);
                const auto bin = static_cast<std::size_t>(
                    std::clamp<int>(static_cast<int>(std::floor(norm * static_cast<float>(kBins))),
                                    0, static_cast<int>(kBins) - 1));
                if (static_cast<double>(weld_pos[w].y) < bin_y[bin]) {
                    if (!bins[bin]) {
                        ++filled;
                    }
                    bins[bin] = w;
                    bin_y[bin] = static_cast<double>(weld_pos[w].y);
                }
            }
            if (filled >= 12) {
                break;
            }
        }
        for (const auto& b : bins) {
            if (b) {
                ring.push_back({.pos = weld_pos[*b], .skin_vertices = weld_members[*b]});
            }
        }
    }

    if (ring.size() >= 3) {
        double cx = 0.0;
        double cz = 0.0;
        for (const CollarNode& n : ring) {
            cx += static_cast<double>(n.pos.x);
            cz += static_cast<double>(n.pos.z);
        }
        cx /= static_cast<double>(ring.size());
        cz /= static_cast<double>(ring.size());
        double signed_area = 0.0;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const Vec3& a = ring[i].pos;
            const Vec3& b = ring[(i + 1) % ring.size()].pos;
            signed_area += ((static_cast<double>(a.x) - cx) * (static_cast<double>(b.z) - cz)) -
                           ((static_cast<double>(b.x) - cx) * (static_cast<double>(a.z) - cz));
        }
        if (signed_area < 0.0) {
            std::ranges::reverse(ring);
        }
    }
    return ring;
}

void join_rings(const std::vector<Vec3>& body_ring, const std::vector<Vec3>& bust_ring,
                const std::vector<VertexWeights>& body_weights,
                const std::vector<VertexWeights>& bust_weights, int skin_material, Builder& out) {
    const std::size_t n = bust_ring.size();
    if (n < 3 || body_ring.size() != n || body_weights.size() != n || bust_weights.size() != n) {
        return;
    }
    MeshData strip;
    strip.vertices.reserve(n * 2);
    strip.indices.reserve(n * 6);

    double cx = 0.0;
    double cz = 0.0;
    for (const Vec3& p : bust_ring) {
        cx += static_cast<double>(p.x);
        cz += static_cast<double>(p.z);
    }
    cx /= static_cast<double>(n);
    cz /= static_cast<double>(n);

    const auto make_v = [&](Vec3 p, float u, float v) {
        const Vec3 radial = rig::normalized(
            Vec3{p.x - static_cast<real_t>(cx), 0.0F, p.z - static_cast<real_t>(cz)});
        const Vec3 tangent = rig::normalized(cross({0.0F, 1.0F, 0.0F}, radial));
        render::Vertex3D vert{};
        vert.position = {to_float(p.x), to_float(p.y), to_float(p.z)};
        vert.normal = {to_float(radial.x), to_float(radial.y), to_float(radial.z)};
        vert.tangent = {to_float(tangent.x), to_float(tangent.y), to_float(tangent.z), 1.0F};
        vert.uv = {u, v};
        return vert;
    };

    for (std::size_t i = 0; i < n; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(n);
        strip.vertices.push_back(make_v(body_ring[i], u, 0.0F));
    }
    for (std::size_t i = 0; i < n; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(n);
        strip.vertices.push_back(make_v(bust_ring[i], u, 1.0F));
    }
    for (std::size_t i = 0; i < n; ++i) {
        const auto next = (i + 1) % n;
        const auto b0 = static_cast<std::uint32_t>(i);
        const auto b1 = static_cast<std::uint32_t>(next);
        const auto t0 = static_cast<std::uint32_t>(n + i);
        const auto t1 = static_cast<std::uint32_t>(n + next);
        strip.indices.insert(strip.indices.end(), {b0, t0, t1, b0, t1, b1});
    }

    out.add(strip, Affine3D{}, skin_material, WeighEach([&](std::size_t v, Vec3) {
                return v < n ? body_weights[v] : bust_weights[v - n];
            }));
}

void add_standard_head(const StandardHead& head, const StandardHeadPlacement& place,
                       const Body& body, int body_skin_material) {
    const CharacterMeasures& m = body.m;
    Builder& out = body.out;
    const ModelMesh& src_mesh = head.model.meshes[0];

    const auto image_base = static_cast<int>(out.model.images.size());
    out.model.images.insert(out.model.images.end(), head.model.images.begin(),
                            head.model.images.end());

    std::vector<int> material_map;
    material_map.reserve(head.model.materials.size());
    for (const ModelMaterial& mat : head.model.materials) {
        ModelMaterial copy = mat;
        for (int* img : {&copy.albedo_image, &copy.metallic_image, &copy.roughness_image,
                         &copy.normal_image, &copy.emission_image}) {
            if (*img >= 0) {
                *img += image_base;
            }
        }
        if (std::ranges::any_of(out.model.materials, [&](const ModelMaterial& existing) {
                return existing.name == copy.name;
            })) {
            copy.name = "head_" + copy.name;
            for (int n = 2; std::ranges::any_of(
                     out.model.materials,
                     [&](const ModelMaterial& existing) { return existing.name == copy.name; });
                 ++n) {
                copy.name = "head_" + mat.name + "_" + std::to_string(n);
            }
        }
        out.model.materials.push_back(std::move(copy));
        out.surface_of.push_back(-1);
        material_map.push_back(static_cast<int>(out.model.materials.size()) - 1);
    }

    if (!src_mesh.blend_shapes.empty()) {
        std::vector<std::string_view> names;
        names.reserve(src_mesh.blend_shapes.size());
        for (const std::string& name : src_mesh.blend_shapes) {
            names.emplace_back(name);
        }
        out.set_blend_shapes(names);
    }

    const std::size_t neck_bone = body.bone("Neck");
    const std::size_t head_bone = body.bone("Head");
    const std::size_t jaw_bone = body.bone("Jaw");
    const std::size_t left_eye_bone = body.bone("LeftEye");
    const std::size_t right_eye_bone = body.bone("RightEye");

    std::vector<std::uint16_t> joint_remap;
    if (!head.model.skins.empty()) {
        const ModelSkin& src_skin = head.model.skins[0];
        joint_remap.reserve(src_skin.joints.size());
        for (const std::size_t node_idx : src_skin.joints) {
            const std::string_view name = node_idx < head.model.nodes.size()
                                              ? std::string_view(head.model.nodes[node_idx].name)
                                              : std::string_view{};
            if (name == "Neck") {
                joint_remap.push_back(static_cast<std::uint16_t>(neck_bone));
            } else if (name == "Jaw") {
                joint_remap.push_back(static_cast<std::uint16_t>(jaw_bone));
            } else if (name == "LeftEye") {
                joint_remap.push_back(static_cast<std::uint16_t>(left_eye_bone));
            } else if (name == "RightEye") {
                joint_remap.push_back(static_cast<std::uint16_t>(right_eye_bone));
            } else {
                joint_remap.push_back(static_cast<std::uint16_t>(head_bone));
            }
        }
    }

    const std::size_t first_head_surface = out.body.surfaces.size();
    for (std::size_t s = 0; s < src_mesh.surfaces.size(); ++s) {
        const ModelSurface& src = src_mesh.surfaces[s];
        ModelSurface dst;
        dst.material =
            (src.material >= 0 && static_cast<std::size_t>(src.material) < material_map.size())
                ? material_map[static_cast<std::size_t>(src.material)]
                : body_skin_material;
        dst.vertices = src.vertices;
        dst.indices = src.indices;
        dst.blend_shapes = src.blend_shapes;
        for (render::Vertex3D& v : dst.vertices) {
            v.position[0] += to_float(place.offset.x);
            v.position[1] += to_float(place.offset.y);
            v.position[2] += to_float(place.offset.z);
        }

        dst.weights.reserve(dst.vertices.size());
        const bool has_src_weights =
            src.weights.size() == src.vertices.size() && !joint_remap.empty();
        for (std::size_t i = 0; i < dst.vertices.size(); ++i) {
            if (has_src_weights) {
                VertexWeights w = src.weights[i];
                for (std::size_t k = 0; k < w.joints.size(); ++k) {
                    if (w.weights[k] > 0.0F && w.joints[k] < joint_remap.size()) {
                        w.joints[k] = joint_remap[w.joints[k]];
                    }
                }
                dst.weights.push_back(w);
            } else if (s == 1) {
                dst.weights.push_back(one_joint(left_eye_bone));
            } else if (s == 2) {
                dst.weights.push_back(one_joint(right_eye_bone));
            } else if (s == 4 || s == 6) {
                dst.weights.push_back(one_joint(jaw_bone));
            } else if (s == 0) {
                const Vec3 p{static_cast<real_t>(dst.vertices[i].position[0]),
                             static_cast<real_t>(dst.vertices[i].position[1]),
                             static_cast<real_t>(dst.vertices[i].position[2])};
                const auto to_head =
                    static_cast<float>(ramp(place.neck.y + 0.005F, place.head.y + 0.01F, p.y));
                VertexWeights w = blend_joints(neck_bone, head_bone, to_head);
                const auto jaw_share =
                    static_cast<float>((1.0F - ramp(place.mouth_y - (m.head_height * 0.02F),
                                                    place.mouth_y + (m.head_height * 0.01F), p.y)) *
                                       ramp(0.0F, m.head_radius * 0.5F, p.z) *
                                       ramp(place.neck.y + 0.02F, place.head.y, p.y));
                if (jaw_share > 0.0F) {
                    w = mix_weights(w, one_joint(jaw_bone), jaw_share);
                }
                dst.weights.push_back(w);
            } else {
                dst.weights.push_back(one_joint(head_bone));
            }
        }
        out.body.surfaces.push_back(std::move(dst));
    }

    if (first_head_surface < out.body.surfaces.size()) {
        ModelSurface& placed_skin = out.body.surfaces[first_head_surface];
        const std::vector<CollarNode> collar = extract_collar_ring(placed_skin);
        if (collar.size() >= 3) {
            std::vector<Vec3> bust_ring;
            std::vector<Vec3> body_ring;
            std::vector<VertexWeights> bust_w;
            std::vector<VertexWeights> body_w;
            bust_ring.reserve(collar.size());
            body_ring.reserve(collar.size());
            bust_w.reserve(collar.size());
            body_w.reserve(collar.size());

            double cx = 0.0;
            double cz = 0.0;
            for (const CollarNode& node : collar) {
                cx += static_cast<double>(node.pos.x);
                cz += static_cast<double>(node.pos.z);
            }
            cx /= static_cast<double>(collar.size());
            cz /= static_cast<double>(collar.size());

            const real_t drop = 0.025F * m.scale;
            for (const CollarNode& node : collar) {
                const VertexWeights torso_w = body.trunk_at(node.pos.y);
                const VertexWeights head_w = placed_skin.weights[node.skin_vertices.front()];
                const VertexWeights seam_w = mix_weights(torso_w, head_w, 0.5F);
                for (const std::uint32_t sv : node.skin_vertices) {
                    placed_skin.weights[sv] = seam_w;
                }
                bust_ring.push_back(node.pos);
                bust_w.push_back(seam_w);

                const double dx = static_cast<double>(node.pos.x) - cx;
                const double dz = static_cast<double>(node.pos.z) - cz;
                const double r = std::sqrt((dx * dx) + (dz * dz));
                const double ux = r > 1e-6 ? dx / r : 1.0;
                const double uz = r > 1e-6 ? dz / r : 0.0;
                const double rx = std::clamp(r * 1.04, static_cast<double>(m.neck_radius * 0.75F),
                                             static_cast<double>(m.chest_half_width * 0.92F));
                const double rz = std::clamp(r * 1.04, static_cast<double>(m.neck_radius * 0.75F),
                                             static_cast<double>(m.chest_depth * 0.92F));
                const Vec3 bot{static_cast<real_t>(ux * rx),
                               std::min<real_t>(node.pos.y - (0.015F * m.scale), m.shoulder - drop),
                               static_cast<real_t>(uz * rz)};
                body_ring.push_back(bot);
                body_w.push_back(body.trunk_at(bot.y));
            }
            join_rings(body_ring, bust_ring, body_w, bust_w, body_skin_material, out);
        }
    }
}

void add_face(const CharacterRecipe& recipe, const Body& body, int skin) {
    const CharacterMeasures& m = body.m;
    Builder& out = body.out;
    const std::size_t head = body.bone("Head");
    const std::size_t jaw = body.bone("Jaw");
    const real_t hr = m.head_radius;
    const real_t hh = m.head_height;
    const real_t base = m.head_base;
    const world::CharacterFace& face = recipe.face;
    const Vec3 neck_low{0.0F, m.shoulder - (0.03F * m.scale), 0.0F};
    const Vec3 neck_high{0.0F, base + (0.02F * m.scale), 0.0F};
    const float neck_radius =
        static_cast<float>(m.neck_radius) * (1.0F + (0.12F * face.control("neck.width")));
    body.limb(neck_low, neck_high, neck_radius, 0.0F, 1.0F, skin,
              body.along(neck_low, neck_high, "UpperChest", "Neck", "", false, "Head"));
    const world::HeadShape head_shape = world::character_head(m);
    const world::SculptedHead sculpt = world::sculpt_head(face, head_shape);
    const std::vector<std::vector<Vec3>> expressions =
        world::face_expressions(face, head_shape, sculpt);
    out.set_blend_shapes(world::face_expression_names());
    const auto is = [&](world::FaceArea area) {
        return [&sculpt, area](std::size_t t) { return sculpt.areas[t] == area; };
    };
    const Affine3D none;
    const VertexWeights head_only = one_joint(head);
    const VertexWeights jaw_only = one_joint(jaw);
    const auto add_head = [&](const auto& keep, int material, const Weigh& weigh, real_t grow) {
        std::vector<std::uint32_t> from;
        const MeshData part = head_part(sculpt, keep, grow, &from);
        out.add_shaped(
            part, none, material, WeighEach([&](std::size_t v, Vec3 p) {
                const std::uint8_t side = sculpt.seam[from[v]];
                if (side == 0) {
                    return weigh(p);
                }
                return side == 1 ? head_only : jaw_only;
            }),
            [&](std::size_t shape, std::size_t v) { return expressions[shape][from[v]]; });
    };
    int face_skin = skin;
    if (world::FaceSkinMaps maps = world::face_skin_maps(face, head_shape, recipe.body.skin);
        maps.width > 0) {
        const auto image = [&](std::vector<std::uint8_t> pixels) {
            ModelImage made;
            made.image = {.width = maps.width, .height = maps.height, .pixels = std::move(pixels)};
            out.model.images.push_back(std::move(made));
            return static_cast<int>(out.model.images.size()) - 1;
        };
        ModelMaterial made;
        made.name = "face";
        made.standard.albedo_color = {1.0F, 1.0F, 1.0F, 1.0F};
        made.standard.roughness = 1.0F;
        made.standard.roughness_texture_channel = "red";
        made.standard.normal_enabled = true;
        made.albedo_image = image(std::move(maps.albedo));
        made.normal_image = image(std::move(maps.normal));
        made.roughness_image = image(std::move(maps.roughness));
        out.model.materials.push_back(std::move(made));
        face_skin = static_cast<int>(out.model.materials.size()) - 1;
    }
    add_head(
        [&](std::size_t t) {
            return sculpt.areas[t] == world::FaceArea::Skin ||
                   sculpt.areas[t] == world::FaceArea::Hidden ||
                   (sculpt.areas[t] == world::FaceArea::Brows && face.brows.thickness <= 0.0F);
        },
        face_skin, body.jaw_weights(), 0.0F);
    const int lips = face_skin != skin ? face_skin : out.material("lips", face.lips, 0.5F, 0.0F);
    add_head(is(world::FaceArea::Lips), lips, body.jaw_weights(), 0.0F);
    const int inside = out.material("mouth", {0.25F, 0.08F, 0.08F, 1.0F}, 0.7F, 0.0F);
    add_head(is(world::FaceArea::Mouth), face_skin != skin ? face_skin : inside, body.jaw_weights(),
             0.0F);
    if (face.brows.thickness > 0.0F) {
        const Vec4 color = face.brows.color.w > 0.0F
                               ? face.brows.color
                               : Vec4{recipe.hair.color.x * 0.8F, recipe.hair.color.y * 0.8F,
                                      recipe.hair.color.z * 0.8F, 1.0F};
        const int brows = out.material("brows", color, 0.85F, 0.0F);
        add_head(is(world::FaceArea::Brows), brows, Weigh([head](Vec3) { return one_joint(head); }),
                 0.0006F * m.scale);
    }
    const std::optional<std::size_t> tongue_out = world::face_expression_index("tongueOut");
    const auto with_jaw = [&](const MeshData& mesh, const Affine3D& place, int material,
                              bool tongue) {
        std::vector<Vec3> corners;
        corners.reserve(mesh.vertices.size());
        for (const render::Vertex3D& vertex : mesh.vertices) {
            corners.push_back(
                place.apply({vertex.position[0], vertex.position[1], vertex.position[2]}));
        }
        out.add_shaped(mesh, place, material, Weigh([jaw](Vec3) { return one_joint(jaw); }),
                       [&](std::size_t shape, std::size_t v) {
                           Vec3 moved = world::face_jaw_offset(face, head_shape, shape, corners[v]);
                           if (tongue && tongue_out && shape == *tongue_out) {
                               moved =
                                   moved + Vec3{0.0F, -0.03F * m.head_height, 0.4F * m.head_radius};
                           }
                           return moved;
                       });
    };
    const int white = out.material("eye_white", {0.92F, 0.9F, 0.86F, 1.0F}, 0.15F, 0.0F);
    const int iris = out.material("eyes", face.eyes, 0.2F, 0.0F);
    const int pupil = out.material("pupil", {0.02F, 0.02F, 0.02F, 1.0F}, 0.1F, 0.0F);
    const real_t eye = sculpt.eyes.radius;
    for (const std::string_view side : kSides) {
        const std::size_t ball = body.bone(std::string(side) + "Eye");
        const Vec3 at = body.bones[ball].head;
        out.add(unit_sphere(), placed(Vec3{1, 1, 1} * eye, at), white, ball);
        out.add(unit_sphere(),
                placed({eye * 0.55F, eye * 0.55F, eye * 0.18F}, at + Vec3{0.0F, 0.0F, eye * 0.88F}),
                iris, ball);
        out.add(unit_sphere(),
                placed({eye * 0.24F, eye * 0.24F, eye * 0.12F}, at + Vec3{0.0F, 0.0F, eye * 0.98F}),
                pupil, ball);
    }
    const real_t ears = face.ears * (1.0F + (0.25F * face.control("ears.size")));
    for (const world::FaceLandmark& mark : sculpt.landmarks) {
        if (!mark.name.starts_with("ear_")) {
            continue;
        }
        const real_t side = mark.name == "ear_left" ? 1.0F : -1.0F;
        const Vec2 cs = cos_sin(to_float(side * 0.35F * face.control("ears.angle")));
        Affine3D turn;
        turn.x = {cs.x, 0.0F, -cs.y};
        turn.z = {cs.y, 0.0F, cs.x};
        const Affine3D place = placed(turn, Vec3{0.15F, 0.32F, 0.22F} * (hr * ears),
                                      mark.position - Vec3{side * hr * 0.02F, 0.0F, 0.0F});
        out.add(unit_sphere(), place, skin, head);
    }
    const real_t line = body.mouth();
    real_t seam_z = hr * 0.9F;
    for (const Vec3& p : sculpt.positions) {
        if (std::abs(p.x) < hr * 0.002F && p.z > 0.0F && std::abs(p.y - line) < hh * 0.01F) {
            seam_z = std::min(seam_z, p.z);
        }
    }
    const real_t front = seam_z - (hr * 0.01F);
    out.add(unit_sphere(),
            placed({hr * 0.25F, hh * 0.08F, hr * 0.25F}, {0.0F, line, front - (hr * 0.25F)}),
            inside, [=](Vec3 p) {
                return blend_joints(
                    head, jaw,
                    static_cast<float>(1.0F - ramp(line - (hh * 0.01F), line + (hh * 0.01F), p.y)));
            });
    const int teeth = out.material("teeth", {0.92F, 0.9F, 0.82F, 1.0F}, 0.3F, 0.0F);
    out.add(unit_sphere(),
            placed({hr * 0.22F, hh * 0.03F, hr * 0.12F},
                   {0.0F, line + (hh * 0.015F), front - (hr * 0.12F)}),
            teeth, head);
    with_jaw(unit_sphere(),
             placed({hr * 0.2F, hh * 0.03F, hr * 0.12F},
                    {0.0F, line - (hh * 0.015F), front - (hr * 0.14F)}),
             teeth, false);
    const int tongue = out.material("tongue", {0.75F, 0.35F, 0.38F, 1.0F}, 0.5F, 0.0F);
    with_jaw(unit_sphere(),
             placed({hr * 0.15F, hh * 0.025F, hr * 0.25F},
                    {0.0F, line - (hh * 0.03F), front - (hr * 0.3F)}),
             tongue, true);
    if (face.beard != "none") {
        const int hair = out.material("hair", recipe.hair.color, 0.8F, 0.0F);
        real_t grow = 0.007F;
        if (face.beard == "stubble") {
            grow = 0.001F;
        } else if (face.beard == "long") {
            grow = 0.012F;
        }
        add_head([&](std::size_t t) { return sculpt.bearded[t] != 0; }, hair, body.jaw_weights(),
                 grow * m.scale);
        if (face.beard == "long") {
            body.limb({0.0F, base + (hh * 0.1F), hr * 0.9F},
                      {0.0F, m.shoulder - (0.08F * m.scale), m.chest_depth + (0.02F * m.scale)},
                      static_cast<float>(hr * 0.35F), 0.0F, 1.0F, hair, jaw);
        }
    }
}

void add_hair(const CharacterRecipe& recipe, const Body& body) {
    const world::CharacterHair& hair = recipe.hair;
    if (hair.style == "none" && hair.groom.empty()) {
        return;
    }
    const CharacterMeasures& m = body.m;
    Builder& out = body.out;
    const std::size_t head = body.bone("Head");
    const real_t hr = m.head_radius;
    const real_t hh = m.head_height;
    const real_t base = m.head_base;
    const bool groomed = !hair.groom.empty();
    const int material = groomed ? out.material("scalp", hair.color, 0.9F, 0.0F)
                                 : out.material("hair", hair.color, 0.8F, 0.0F);
    if (groomed || hair.style != "mohawk") {
        out.add(
            unit_sphere(true),
            placed({hr * 1.07F, hh * 0.45F, hr * 1.16F}, {0.0F, base + (hh * 0.62F), -hr * 0.04F}),
            material, head);
        out.add(
            unit_sphere(),
            placed({hr * 1.02F, hh * 0.38F, hr * 0.85F}, {0.0F, base + (hh * 0.55F), -hr * 0.35F}),
            material, head);
    }
    if (groomed) {
        return;
    }
    const real_t long_hair = hair.length * 0.5F * m.scale;
    if (hair.style == "long") {
        out.add(unit_sphere(),
                placed({hr * 1.05F, (long_hair * 0.5F) + (hh * 0.2F), hr * 0.5F},
                       {0.0F, base + (hh * 0.5F) - (long_hair * 0.5F), -hr * 0.55F}),
                material, head);
    } else if (hair.style == "ponytail") {
        body.limb({0.0F, base + (hh * 0.7F), -hr * 1.1F},
                  {0.0F, base + (hh * 0.7F) - ((0.1F * m.scale) + long_hair), -hr * 1.3F},
                  static_cast<float>(hr * 0.22F), 0.0F, 1.0F, material, head);
    } else if (hair.style == "bun") {
        out.add(unit_sphere(),
                placed(Vec3{1, 1, 1} * (hr * 0.42F), {0.0F, base + (hh * 0.9F), -hr * 0.9F}),
                material, head);
    } else if (hair.style == "mohawk") {
        out.add(unit_sphere(),
                placed({hr * 0.18F, (hh * 0.32F) + (hair.length * 0.1F * m.scale), hr * 1.0F},
                       {0.0F, base + (hh * 0.85F), -hr * 0.1F}),
                material, head);
    }
}

void add_garment(const CharacterRecipe& recipe, std::size_t index, const Body& body) {
    const Garment& garment = recipe.clothing[index];
    const CharacterMeasures& m = body.m;
    Builder& out = body.out;
    const float grow = world::garment_offset(recipe, index);
    const auto [roughness, metallic] = surface_of(garment.material);
    for (const Covering& cover : world::garment_coverage(garment)) {
        const bool free = cover.region == Region::Skirt || cover.region == Region::Cape;
        const std::string name = garment.cloth && !free ? garment.kind + "_fitted" : garment.kind;
        const int material = out.material(name, garment.color, roughness, metallic, free);
        switch (cover.region) {
        case Region::Torso:
            body.torso(grow, material);
            break;
        case Region::Plate:
            body.torso(grow + (0.01F * m.scale), material);
            break;
        case Region::Pelvis:
            body.pelvis(grow, material);
            break;
        case Region::UpperArms:
        case Region::LowerArms:
        case Region::Hands:
            body.arms(cover.region, grow, cover.from, cover.to, material);
            break;
        case Region::UpperLegs:
        case Region::LowerLegs:
        case Region::Feet:
            body.legs(cover.region, grow, cover.from, cover.to, material);
            break;
        case Region::Skirt: {
            const real_t height = cover.to * (m.waist - (0.02F * m.scale));
            const float flare = 1.3F + (0.5F * garment.loose);
            out.add(open_tube(flare),
                    placed({m.hip_half_width + grow, height, (m.hip_depth * 1.3F) + grow},
                           {0.0F, m.waist - (height * 0.5F), 0.0F}),
                    material, body.bone("Hips"));
            break;
        }
        case Region::Cape: {
            const real_t height = cover.to * (m.shoulder - (0.05F * m.scale));
            world::PlaneGeometry plane;
            plane.size = {1.0F, 1.0F};
            plane.subdivide_width = 6;
            plane.subdivide_depth = 12;
            plane.orientation = "z";
            Affine3D back;
            back.x = {-1.0F, 0.0F, 0.0F};
            back.z = {0.0F, 0.0F, -1.0F};
            out.add(plane_mesh(plane),
                    placed(back, {m.shoulder_half_width * 2.4F, height, 1.0F},
                           {0.0F, m.shoulder - (height * 0.5F),
                            -(m.chest_depth + grow + (0.03F * m.scale))}),
                    material, body.bone("UpperChest"));
            break;
        }
        case Region::Belt:
            out.add(open_tube(),
                    placed({(m.hip_half_width * 0.95F) + grow, 0.035F * m.scale,
                            (m.hip_depth * 1.05F) + grow},
                           {0.0F, m.waist, 0.0F}),
                    material, body.bone("Hips"));
            break;
        case Region::Shoulders:
            for (const std::string side : {"Left", "Right"}) {
                out.add(unit_sphere(true),
                        placed(Vec3{1, 1, 1} * ((m.arm_radius * 1.7F) + grow),
                               body.head_of(side + "UpperArm")),
                        material, body.bone(side + "UpperArm"));
            }
            break;
        case Region::Hat: {
            const real_t hr = m.head_radius;
            const real_t brim = m.head_base + (m.head_height * 0.82F);
            const real_t crown = m.head_height * (0.3F + (0.5F * garment.length));
            out.add(disc_cylinder(),
                    placed({(hr * 1.7F) + grow, 0.012F * m.scale, (hr * 1.7F) + grow},
                           {0.0F, brim, 0.0F}),
                    material, body.bone("Head"));
            out.add(disc_cylinder(1.1F),
                    placed({(hr * 0.95F) + grow, crown, (hr * 1.05F) + grow},
                           {0.0F, brim + (crown * 0.5F), 0.0F}),
                    material, body.bone("Head"));
            break;
        }
        case Region::Hood: {
            Affine3D open;
            open.y = {0.0F, 0.0F, -1.0F};
            open.z = {0.0F, 1.0F, 0.0F};
            const real_t hr = m.head_radius;
            out.add(
                unit_sphere(true),
                placed(open,
                       {(hr * 1.2F) + grow, (hr * 1.35F) + grow, (m.head_height * 0.62F) + grow},
                       {0.0F, m.head_base + (m.head_height * 0.55F), hr * 0.2F}),
                material, body.bone("Head"));
            out.add(open_tube(1.2F),
                    placed(Vec3{1, 1, 1} * ((m.neck_radius * 2.2F) + grow),
                           {0.0F, (m.shoulder + m.head_base) * 0.5F, 0.0F}),
                    material, body.bone("Neck"));
            break;
        }
        case Region::Helmet:
            out.add(unit_sphere(true),
                    placed({(m.head_radius * 1.15F) + grow, (m.head_height * 0.6F) + grow,
                            (m.head_radius * 1.25F) + grow},
                           {0.0F, m.head_base + (m.head_height * 0.5F), 0.0F}),
                    material, body.bone("Head"));
            break;
        case Region::Scarf: {
            world::TorusGeometry torus;
            torus.inner_radius = 0.6F;
            torus.outer_radius = 1.0F;
            torus.rings = 16;
            torus.ring_segments = 8;
            const real_t size = (m.neck_radius * 1.9F) + grow;
            out.add(torus_mesh(torus),
                    placed({size, size, size}, {0.0F, m.shoulder + (0.02F * m.scale), 0.0F}),
                    material, body.bone("Neck"));
            body.limb({m.neck_radius * 0.3F, m.shoulder, m.neck_radius * 1.5F},
                      {m.neck_radius * 0.5F, m.chest - (0.05F * m.scale),
                       m.chest_depth + grow + (0.01F * m.scale)},
                      m.neck_radius * 0.5F, 0.0F, garment.length, material,
                      body.bone("UpperChest"));
            break;
        }
        }
    }
}

struct Point {
    std::string_view name;
    std::string_view bone;
    Vec3 at;
};

std::vector<Point> points(const CharacterMeasures& m, const std::vector<Bone>& bones) {
    const auto hand_point = [&](std::string_view side) {
        const std::string prefix(side);
        const Vec3 lower = bones[bone_index(bones, prefix + "LowerArm")].head;
        const Vec3 hand = bones[bone_index(bones, prefix + "Hand")].head;
        return hand + (normalized(hand - lower) * (m.hand * 0.45F));
    };
    return {
        {"right_hand", "RightHand", hand_point("Right")},
        {"left_hand", "LeftHand", hand_point("Left")},
        {"back",
         "UpperChest",
         {0.0F, (m.chest + m.shoulder) * 0.5F, -(m.chest_depth + (0.02F * m.scale))}},
        {"hip_left",
         "Hips",
         {m.hip_half_width + (0.01F * m.scale), (m.hip + m.waist) * 0.5F, 0.0F}},
        {"hip_right",
         "Hips",
         {-(m.hip_half_width + (0.01F * m.scale)), (m.hip + m.waist) * 0.5F, 0.0F}},
        {"head_top", "Head", {0.0F, m.top, 0.0F}},
    };
}

Result<void> add_prop(const world::CharacterProp& prop, const Point& point, std::size_t joint,
                      Builder& out, const ModelReader& read) {
    auto bytes = read(prop.model);
    if (!bytes) {
        return make_error(ErrorCode::NotFound, "the prop \"" + prop.model +
                                                   "\" can't be read: " + bytes.error().message);
    }
    auto loaded = load_model(bytes.value(), prop.model, read);
    if (!loaded) {
        return make_error(ErrorCode::InvalidArgument,
                          "the prop \"" + prop.model +
                              "\" doesn't load: " + loaded.error().message);
    }
    const Model& model = loaded.value();
    const auto image_base = static_cast<int>(out.model.images.size());
    out.model.images.insert(out.model.images.end(), model.images.begin(), model.images.end());
    std::vector<int> materials;
    for (const ModelMaterial& material : model.materials) {
        ModelMaterial copy = material;
        for (int* image : {&copy.albedo_image, &copy.metallic_image, &copy.roughness_image,
                           &copy.normal_image, &copy.emission_image}) {
            if (*image >= 0) {
                *image += image_base;
            }
        }
        for (int n = 2; std::ranges::any_of(
                 out.model.materials,
                 [&](const ModelMaterial& other) { return other.name == copy.name; });
             ++n) {
            copy.name = material.name + "_" + std::to_string(n);
        }
        out.model.materials.push_back(std::move(copy));
        materials.push_back(static_cast<int>(out.model.materials.size()) - 1);
    }
    world::Transform3D local;
    local.position = prop.position;
    local.rotation = prop.rotation;
    local.scale = Vec3{1, 1, 1} * prop.scale;
    const Affine3D at = moved(point.at) * world::affine(local);
    for (const ModelPart& part : model.parts) {
        for (const ModelSurface& surface : model.meshes.at(part.mesh).surfaces) {
            const MeshData data{surface.vertices, surface.indices};
            const int material =
                surface.material >= 0
                    ? materials.at(static_cast<std::size_t>(surface.material))
                    : out.material("prop_default", {1.0F, 1.0F, 1.0F, 1.0F}, 1.0F, 0.0F);
            out.add(data, at * part.transform, material, joint);
        }
    }
    return {};
}

struct HandPose {
    std::string_view name;
    std::array<std::array<float, 3>, 5> degrees;
};
constexpr std::array<HandPose, 4> kHandPoses{{
    {"relaxed", {{{5, 10, 10}, {15, 25, 15}, {15, 25, 15}, {15, 25, 15}, {20, 30, 20}}}},
    {"fist", {{{25, 35, 45}, {85, 100, 70}, {85, 100, 70}, {85, 100, 70}, {85, 100, 70}}}},
    {"grip", {{{20, 25, 20}, {55, 65, 45}, {55, 65, 45}, {55, 65, 45}, {55, 65, 45}}}},
    {"point", {{{25, 35, 45}, {0, 0, 0}, {85, 100, 70}, {85, 100, 70}, {85, 100, 70}}}},
}};
constexpr float kJawOpenDegrees = 22.0F;
constexpr float kRadians = 0.017453292519943295F;

Quat bend_rotation(const Model& model, const std::vector<Bone>& bones, std::size_t index,
                   const Quat& turn) {
    const Quat frame = decompose(bones[index].turn).rotation;
    return normalized(
        multiply(model.nodes[index].rotation, multiply(inverse(frame), multiply(turn, frame))));
}

std::array<float, 4> key_of(const Quat& q) {
    return {static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z),
            static_cast<float>(q.w)};
}

NodeTrack bend_track(const Model& model, const std::vector<Bone>& bones, std::size_t index,
                     const Quat& turn) {
    NodeTrack track;
    track.node = index;
    track.property = NodeProperty::Rotation;
    track.times = {0.0F};
    track.values = {key_of(bend_rotation(model, bones, index, turn))};
    return track;
}

void add_clips(Model& model, const std::vector<Bone>& bones) {
    const auto clip = [](std::string name) {
        ModelAnimation animation;
        animation.name = std::move(name);
        animation.length = 1.0 / 30.0;
        return animation;
    };
    for (const std::string_view side : kSides) {
        const std::string prefix(side);
        const auto at = [&](std::string_view name) {
            return bone_index(bones, prefix + std::string(name));
        };
        const HandFrame f =
            hand_frame(bones[at("LowerArm")].head, bones[at("Hand")].head, side_sign(side));
        const Vec3 curl = cross(f.along, f.palm);
        const Vec3 thumb_dir =
            bones[at("ThumbMetacarpal")].tail - bones[at("ThumbMetacarpal")].head;
        const Vec3 thumb_curl = cross(thumb_dir, f.palm);
        for (const HandPose& pose : kHandPoses) {
            ModelAnimation animation = clip(std::string(pose.name) + "_" +
                                            (side == "Left" ? std::string("left") : "right"));
            for (std::size_t j = 0; j < kThumb.size(); ++j) {
                animation.tracks.push_back(
                    bend_track(model, bones, at(kThumb[j]),
                               turn_about(thumb_curl, pose.degrees[0][j] * kRadians)));
            }
            for (std::size_t i = 0; i < kFingers.size(); ++i) {
                for (std::size_t j = 0; j < kPhalanges.size(); ++j) {
                    animation.tracks.push_back(bend_track(
                        model, bones, at(std::string(kFingers[i]) + std::string(kPhalanges[j])),
                        turn_about(curl, pose.degrees[i + 1][j] * kRadians)));
                }
            }
            model.animations.push_back(std::move(animation));
        }
    }
    ModelAnimation jaw = clip("jaw_open");
    jaw.tracks.push_back(bend_track(model, bones, bone_index(bones, "Jaw"),
                                    turn_about({1.0F, 0.0F, 0.0F}, kJawOpenDegrees * kRadians)));
    model.animations.push_back(std::move(jaw));
}

constexpr int kCycleKeys = world::kCycleKeys;

template <typename Turn>
NodeTrack cycle_track(const Model& model, const std::vector<Bone>& bones, std::string_view name,
                      double length, const Turn& turn) {
    const std::size_t index = bone_index(bones, name);
    NodeTrack track;
    track.node = index;
    track.property = NodeProperty::Rotation;
    for (int k = 0; k < kCycleKeys; ++k) {
        const float phase = static_cast<float>(k) / static_cast<float>(kCycleKeys);
        track.times.push_back(static_cast<float>(length * static_cast<double>(k) / kCycleKeys));
        track.values.push_back(key_of(bend_rotation(model, bones, index, turn(phase))));
    }
    track.times.push_back(static_cast<float>(length));
    track.values.push_back(track.values.front());
    return track;
}

constexpr Vec3 kForward{-1.0F, 0.0F, 0.0F};

Quat swing(float radians) {
    return turn_about(kForward, radians);
}

Quat arm_turn(float side, float out_radians, float swing_radians) {
    return multiply(swing(swing_radians),
                    turn_about({0.0F, 0.0F, 1.0F}, side * (out_radians - world::kRestArmOut)));
}

world::CycleAngles angles_of(std::string_view clip, float phase) {
    return world::cycle_angles(clip, phase).value_or(world::CycleAngles{});
}

world::CycleSide side_angles(std::string_view clip, bool left, float phase) {
    const world::CycleAngles angles = angles_of(clip, phase);
    return left ? angles.left : angles.right;
}

void add_cycles(Model& model, const std::vector<Bone>& bones, float height) {
    ModelAnimation idle;
    idle.name = "idle";
    idle.length = world::cycle_length(idle.name);
    idle.loop = true;
    ModelAnimation walk;
    walk.name = "walk";
    walk.length = world::cycle_length(walk.name);
    walk.loop = true;
    const auto breathe = [](float phase) { return swing(angles_of("idle", phase).spine); };
    idle.tracks.push_back(cycle_track(model, bones, "Spine", idle.length, breathe));
    idle.tracks.push_back(cycle_track(model, bones, "Chest", idle.length, breathe));
    for (const std::string_view side : kSides) {
        const auto sign = static_cast<float>(side_sign(side));
        const bool left = sign > 0.0F;
        const std::string prefix(side);
        const auto arm = [&](std::string_view clip) {
            return [clip, sign, left](float phase) {
                const world::CycleSide angles = side_angles(clip, left, phase);
                return arm_turn(sign, angles.arm_out, angles.upper_arm);
            };
        };
        idle.tracks.push_back(
            cycle_track(model, bones, prefix + "UpperArm", idle.length, arm("idle")));
        walk.tracks.push_back(
            cycle_track(model, bones, prefix + "UpperLeg", walk.length, [left](float phase) {
                return swing(side_angles("walk", left, phase).upper_leg);
            }));
        walk.tracks.push_back(
            cycle_track(model, bones, prefix + "LowerLeg", walk.length, [left](float phase) {
                return swing(side_angles("walk", left, phase).lower_leg);
            }));
        walk.tracks.push_back(
            cycle_track(model, bones, prefix + "UpperArm", walk.length, arm("walk")));
    }
    model.animations.push_back(std::move(idle));
    const std::size_t hips = bone_index(bones, "Hips");
    NodeTrack bob;
    bob.node = hips;
    bob.property = NodeProperty::Position;
    for (int k = 0; k < kCycleKeys; ++k) {
        const float phase = static_cast<float>(k) / static_cast<float>(kCycleKeys);
        bob.times.push_back(static_cast<float>(walk.length * static_cast<double>(k) / kCycleKeys));
        const Vec3 at = model.nodes[hips].position;
        bob.values.push_back(
            {static_cast<float>(at.x),
             static_cast<float>(at.y) + (height * angles_of("walk", phase).hip_dip),
             static_cast<float>(at.z)});
    }
    bob.times.push_back(static_cast<float>(walk.length));
    bob.values.push_back(bob.values.front());
    walk.tracks.push_back(std::move(bob));
    model.animations.push_back(std::move(walk));
}

void fill_triangle(Silhouette& out, std::array<Vec2, 3> corners) {
    const auto edge = [](Vec2 a, Vec2 b, Vec2 p) {
        return ((b.x - a.x) * (p.y - a.y)) - ((b.y - a.y) * (p.x - a.x));
    };
    const real_t area = edge(corners[0], corners[1], corners[2]);
    if (area == 0.0F) {
        return;
    }
    const real_t sign = area > 0.0F ? 1.0F : -1.0F;
    real_t low_x = corners[0].x;
    real_t high_x = corners[0].x;
    real_t low_y = corners[0].y;
    real_t high_y = corners[0].y;
    for (const Vec2 c : corners) {
        low_x = std::min(low_x, c.x);
        high_x = std::max(high_x, c.x);
        low_y = std::min(low_y, c.y);
        high_y = std::max(high_y, c.y);
    }
    const int size = out.size;
    const int x0 = std::max(0, static_cast<int>(std::floor(low_x - 0.5F)));
    const int x1 = std::min(size - 1, static_cast<int>(std::ceil(high_x - 0.5F)));
    const int y0 = std::max(0, static_cast<int>(std::floor(low_y - 0.5F)));
    const int y1 = std::min(size - 1, static_cast<int>(std::ceil(high_y - 0.5F)));
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const Vec2 p{static_cast<real_t>(x) + 0.5F, static_cast<real_t>(y) + 0.5F};
            if (sign * edge(corners[0], corners[1], p) >= 0.0F &&
                sign * edge(corners[1], corners[2], p) >= 0.0F &&
                sign * edge(corners[2], corners[0], p) >= 0.0F) {
                out.cells[(static_cast<std::size_t>(y) * static_cast<std::size_t>(size)) +
                          static_cast<std::size_t>(x)] = 1;
            }
        }
    }
}

Model finish(Builder& out, const CharacterRecipe& recipe) {
    out.body.name = recipe.name.empty() ? std::string("Body") : recipe.name;
    out.model.parts.push_back({.node = "Body",
                               .mesh = 0,
                               .transform = {},
                               .node_index = static_cast<int>(out.model.nodes.size()),
                               .skin = 0});
    ModelNode node;
    node.name = "Body";
    node.file_index = static_cast<int>(out.model.nodes.size());
    out.model.nodes.push_back(std::move(node));
    out.finish_blend_shapes();
    out.model.meshes.push_back(std::move(out.body));
    return std::move(out.model);
}

}

Result<Model> build_character(const CharacterRecipe& recipe, const ModelReader& read,
                              std::string_view form) {
    if (!form.empty() && form != "skeleton" && form != "muscles") {
        return make_error(ErrorCode::InvalidArgument,
                          "a character's forms are skeleton and muscles, not " + std::string(form));
    }
    std::optional<StandardHead> standard_head;
    std::optional<world::StandardHeadInfo> head_info;
    if (recipe.face.head == "standard") {
        auto resolved = resolve_standard_head(recipe.face, read);
        if (!resolved) {
            return resolved.error();
        }
        head_info = standard_head_info(resolved.value());
        standard_head = std::move(resolved).value();
    }
    const CharacterMeasures m = head_info ? world::character_measures(recipe, *head_info)
                                          : world::character_measures(recipe);
    const std::optional<StandardHeadPlacement> standard_placement =
        standard_head ? std::optional<StandardHeadPlacement>(
                            compute_standard_head_placement(*standard_head, m))
                      : std::nullopt;
    const std::vector<Bone> bones =
        skeleton(m, recipe.face, standard_placement ? &*standard_placement : nullptr);
    Builder out;
    const auto global_of = [&](std::size_t i) {
        Affine3D global = bones[i].turn;
        global.origin = bones[i].head;
        return global;
    };
    for (std::size_t i = 0; i < bones.size(); ++i) {
        const Bone& bone = bones[i];
        const Affine3D local =
            bone.parent < 0
                ? global_of(i)
                : global_of(static_cast<std::size_t>(bone.parent)).inverse() * global_of(i);
        ModelNode node;
        node.name = bone.name;
        node.parent = bone.parent;
        node.position = local.origin;
        node.rotation = decompose(local).rotation;
        node.file_index = static_cast<int>(out.model.nodes.size());
        out.model.nodes.push_back(std::move(node));
    }
    const std::vector<Point> placed_points = points(m, bones);
    for (const Point& point : placed_points) {
        const std::size_t parent = bone_index(bones, point.bone);
        const Affine3D from_bone = global_of(parent).inverse();
        Affine3D local = from_bone;
        local.origin = from_bone.apply(point.at);
        ModelNode node;
        node.name = std::string(point.name);
        node.parent = static_cast<int>(parent);
        node.position = local.origin;
        node.rotation = decompose(local).rotation;
        node.file_index = static_cast<int>(out.model.nodes.size());
        out.model.nodes.push_back(std::move(node));
    }
    const std::vector<Affine3D> rests = node_globals(out.model, rest_pose(out.model));
    ModelSkin skin;
    skin.name = "Skeleton";
    for (std::size_t i = 0; i < bones.size(); ++i) {
        skin.joints.push_back(i);
        skin.inverse_binds.push_back(rests[i].inverse());
    }
    out.model.skins.push_back(std::move(skin));
    add_clips(out.model, bones);
    add_cycles(out.model, bones, m.top);

    if (!form.empty()) {
        add_anatomy(world::make_anatomy(recipe, world::body_frames_3d(m)), bones, out,
                    form == "muscles");
        return finish(out, recipe);
    }
    const real_t mouth_line = standard_placement
                                  ? standard_placement->mouth_y
                                  : world::face_mouth(recipe.face, world::character_head(m));
    const Body body{m, bones, out, mouth_line};
    const int skin_material = out.material("skin", recipe.body.skin, 0.6F, 0.0F);
    body.torso(0.0F, skin_material);
    body.pelvis(0.0F, skin_material);
    for (const Region region : {Region::UpperArms, Region::LowerArms, Region::Hands}) {
        body.arms(region, 0.0F, 0.0F, 1.0F, skin_material);
    }
    for (const Region region : {Region::UpperLegs, Region::LowerLegs, Region::Feet}) {
        body.legs(region, 0.0F, 0.0F, 1.0F, skin_material);
    }
    if (standard_head && standard_placement) {
        add_standard_head(*standard_head, *standard_placement, body, skin_material);
    } else {
        add_face(recipe, body, skin_material);
    }
    add_hair(recipe, body);
    for (std::size_t i = 0; i < recipe.clothing.size(); ++i) {
        add_garment(recipe, i, body);
    }
    for (const world::CharacterProp& prop : recipe.props) {
        const auto point = std::ranges::find_if(
            placed_points, [&](const Point& p) { return p.name == prop.point; });
        if (point == placed_points.end()) {
            return make_error(ErrorCode::InvalidArgument,
                              "a prop is at \"" + prop.point + "\", which is no point");
        }
        if (auto added = add_prop(prop, *point, bone_index(bones, point->bone), out, read);
            !added) {
            return added.error();
        }
    }
    return finish(out, recipe);
}

Result<Model> load_character_model(std::string_view bytes, const ModelReader& read,
                                   std::string_view form) {
    auto doc = json::parse(bytes);
    if (!doc) {
        return doc.error();
    }
    auto recipe = world::parse_character(doc.value(), read);
    if (!recipe) {
        return recipe.error();
    }
    return build_character(recipe.value(), read, form);
}

std::vector<json::ValidationError> check_character_model(std::string_view bytes,
                                                         const ModelReader& read) {
    auto doc = json::parse(bytes);
    if (!doc) {
        return {{"", doc.error().message}};
    }
    auto resolved = world::resolve_character(doc.value(), read);
    if (!resolved) {
        return {{"/extends", resolved.error().message}};
    }
    std::vector<json::ValidationError> errors = world::validate_character(resolved.value());
    if (!errors.empty()) {
        return errors;
    }
    auto recipe = world::parse_character(doc.value(), read);
    if (!recipe) {
        return {{"", recipe.error().message}};
    }
    for (std::size_t i = 0; i < recipe.value().props.size(); ++i) {
        const std::string& file = recipe.value().props[i].model;
        auto text = read(file);
        if (!text) {
            errors.push_back({"/props/" + std::to_string(i) + "/model",
                              "\"" + file + "\" can't be read: " + text.error().message});
            continue;
        }
        if (auto model = load_model(text.value(), file, read); !model) {
            errors.push_back({"/props/" + std::to_string(i) + "/model",
                              "\"" + file + "\" doesn't load: " + model.error().message});
        }
    }
    return errors;
}

Silhouette silhouette(const Model& model, bool side, int size) {
    Silhouette out;
    out.size = std::max(size, 1);
    out.cells.assign(static_cast<std::size_t>(out.size) * static_cast<std::size_t>(out.size), 0);
    const real_t cell = static_cast<real_t>(out.size) / kSilhouetteMeters;
    const auto project = [&](Vec3 p) {
        const real_t across = side ? -p.z : p.x;
        return Vec2{(across + (kSilhouetteMeters * 0.5F)) * cell, (kSilhouetteMeters - p.y) * cell};
    };
    for (const ModelPart& part : model.parts) {
        const Affine3D place = part.skin >= 0 ? Affine3D{} : part.transform;
        for (const ModelSurface& surface : model.meshes.at(part.mesh).surfaces) {
            for (std::size_t i = 0; i + 2 < surface.indices.size(); i += 3) {
                std::array<Vec2, 3> corners;
                for (std::size_t c = 0; c < 3; ++c) {
                    const render::Vertex3D& v = surface.vertices.at(surface.indices[i + c]);
                    corners[c] =
                        project(place.apply({v.position[0], v.position[1], v.position[2]}));
                }
                fill_triangle(out, corners);
            }
        }
    }
    return out;
}

float silhouette_difference(const Silhouette& a, const Silhouette& b) {
    if (a.cells.size() != b.cells.size()) {
        return 1.0F;
    }
    std::size_t both = 0;
    std::size_t either = 0;
    for (std::size_t i = 0; i < a.cells.size(); ++i) {
        both += (a.cells[i] != 0 && b.cells[i] != 0) ? 1U : 0U;
        either += (a.cells[i] != 0 || b.cells[i] != 0) ? 1U : 0U;
    }
    if (either == 0) {
        return 0.0F;
    }
    return 1.0F - (static_cast<float>(both) / static_cast<float>(either));
}

}
