#pragma once


#include "slash/core/math.hpp"
#include "slash/world/character.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

enum class BodyPart : std::uint8_t {
    Head,
    Jaw,
    Neck,
    Chest,
    Abdomen,
    Pelvis,
    Clavicle,
    UpperArm,
    LowerArm,
    Hand,
    UpperLeg,
    LowerLeg,
    Foot,
};
inline constexpr std::size_t kBodyParts = 13;
[[nodiscard]] bool is_sided(BodyPart part);
[[nodiscard]] std::string_view body_part_name(BodyPart part);

struct PartFrame {
    Vec3 head;
    Vec3 tail;
    Vec3 front;
    Vec3 out;
    real_t depth = 0.0F;
    real_t width = 0.0F;
    std::string bone;
};

struct BodyFrames {
    int dimensions = 3;
    std::array<std::array<std::optional<PartFrame>, 2>, kBodyParts> parts{};
    std::array<std::string, 2> sides;

    [[nodiscard]] const PartFrame* find(BodyPart part, int side) const;
};
[[nodiscard]] BodyFrames body_frames_3d(const CharacterMeasures& m);
[[nodiscard]] BodyFrames body_frames_2d(const CharacterMeasures& m);

struct AnatomyPiece {
    Vec3 a;
    Vec3 b;
    real_t radius = 0.0F;
};
struct AnatomyBone {
    std::string name;
    std::string kind;
    std::string bone;
    int side = -1;
    std::vector<AnatomyPiece> pieces;
};

struct MuscleRing {
    Vec3 center;
    Vec3 u;
    Vec3 v;
    real_t ru = 0.0F;
    real_t rv = 0.0F;
};
struct PartSide {
    BodyPart part = BodyPart::Chest;
    int side = -1;
    friend bool operator==(const PartSide&, const PartSide&) = default;
};
struct AnatomyMuscle {
    std::string name;
    std::string kind;
    std::string group;
    std::string action;
    int side = -1;
    PartSide origin;
    PartSide insertion;
    PartSide rests_on;
    std::string origin_bone;
    std::string insertion_bone;
    std::string rest_bone;
    Vec3 bone_a;
    Vec3 bone_b;
    real_t bone_radius = 0.0F;
    std::vector<MuscleRing> rings;
};

struct Anatomy {
    int dimensions = 3;
    std::array<std::string, 2> sides;
    std::vector<AnatomyBone> bones;
    std::vector<AnatomyMuscle> muscles;
};

[[nodiscard]] const std::vector<std::string_view>& muscle_kinds();
[[nodiscard]] const std::vector<std::string_view>& anatomy_bone_kinds();

[[nodiscard]] Anatomy make_anatomy(const CharacterRecipe& recipe, const BodyFrames& frames);


struct FleshMuscle {
    std::string name;
    std::string kind;
    std::string group;
    PartSide origin;
    PartSide insertion;
    PartSide rests_on;
    int origin_bone = -1;
    int insertion_bone = -1;
    int rest_bone = -1;
    Vec3 bone_a;
    Vec3 bone_b;
    real_t bone_radius = 0.0F;
    Vec3 origin_at;
    Vec3 insertion_at;
    real_t rest_length = 0.0F;
    real_t rest_radius = 0.0F;
    std::size_t first_point = 0;
    std::size_t rings = 0;
    std::size_t ring_points = 0;
};

struct FleshPoint {
    Vec3 rest;
    Vec3 radial;
    real_t along = 0.0F;
    real_t to_origin = 0.0F;
    real_t to_insertion = 0.0F;
    real_t inverse_mass = 0.0F;
    int muscle = 0;
    bool pinned = false;
};

struct FleshElement {
    std::array<std::uint32_t, 4> corners{};
    std::array<real_t, 9> rest_inverse{};
    real_t volume = 0.0F;
    Vec3 fiber;
    int muscle = 0;
};

struct FleshBody {
    int dimensions = 3;
    std::vector<std::string> bones;
    std::vector<FleshMuscle> muscles;
    std::vector<FleshPoint> points;
    std::vector<FleshElement> elements;
};
[[nodiscard]] FleshBody build_flesh(const Anatomy& anatomy);

struct FleshSettings {
    float stiffness = 0.5F;
    float damping = 0.5F;
    float jiggle = 0.5F;
    float activation = 0.0F;
    bool automatic = true;
    const std::map<std::string, float>* muscles = nullptr;
    int substeps = 4;
};
[[nodiscard]] FleshSettings flesh_settings(const Flesh3D& flesh);
[[nodiscard]] FleshSettings flesh_settings(const Flesh2D& flesh);

struct FleshState {
    std::vector<Vec3> positions;
    std::vector<Vec3> velocities;
    std::vector<Vec3> targets;
    std::vector<Vec3> skinned;
    std::vector<float> activations;
    bool started = false;
};

struct FleshStep {
    std::span<const Affine3D> moves;
    Vec3 acceleration;
    real_t seconds = 0.0F;
    FleshSettings settings;
};
void step_flesh(const FleshBody& body, FleshState& state, const FleshStep& step);
void reset_flesh(const FleshBody& body, FleshState& state, std::span<const Affine3D> moves);

struct MuscleReport {
    std::string name;
    std::string kind;
    std::string group;
    float activation = 0.0F;
    float length = 1.0F;
    float bulge = 0.0F;
};
[[nodiscard]] std::vector<MuscleReport> muscle_reports(const FleshBody& body,
                                                       const FleshState& state);

struct SkinPoint {
    Vec3 rest;
    PartSide part;
};
struct FleshBinding {
    std::vector<std::uint32_t> first;
    std::vector<std::pair<std::uint32_t, float>> entries;
};
[[nodiscard]] FleshBinding bind_skin(const FleshBody& body, std::span<const SkinPoint> skin,
                                     float fat);
void skin_offsets(const FleshState& state, const FleshBinding& binding, std::vector<Vec3>& out);


void add_flesh_2d_system(World& world);
[[nodiscard]] const std::vector<Vec2>* flesh_offsets_2d(const World& world, entt::entity entity);
struct FleshView {
    const FleshBody* body = nullptr;
    const FleshState* state = nullptr;
    const Anatomy* anatomy = nullptr;
};
[[nodiscard]] FleshView flesh_2d(const World& world, entt::entity entity);

}
