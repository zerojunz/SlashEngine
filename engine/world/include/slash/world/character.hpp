#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/face.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kCharacterSuffix = ".character.json";

[[nodiscard]] bool is_character_path(std::string_view path);

struct CharacterBody {
    float height = 1.75F;
    float build = 0.5F;
    float head = 1.0F;
    float neck = 1.0F;
    float shoulders = 1.0F;
    float hips = 1.0F;
    float arms = 1.0F;
    float legs = 1.0F;
    Vec4 skin{0.87F, 0.68F, 0.55F, 1.0F};
    float muscle = 0.5F;
    float fat = 0.3F;
};

struct CharacterHair {
    std::string style = "short";
    Vec4 color{0.18F, 0.12F, 0.08F, 1.0F};
    float length = 0.5F;
    std::string groom;
};

struct Garment {
    std::string kind;
    Vec4 color{0.5F, 0.5F, 0.5F, 1.0F};
    std::string material = "cloth";
    float length = 0.5F;
    float loose = 0.0F;
    bool cloth = false;
};

struct CharacterProp {
    std::string model;
    std::string point;
    Vec3 position;
    Vec3 rotation;
    float scale = 1.0F;
};

struct CharacterRecipe {
    std::string name;
    std::string role = "npc";
    std::string faction;
    std::optional<std::int64_t> seed;
    CharacterBody body;
    CharacterFace face;
    CharacterHair hair;
    std::vector<Garment> clothing;
    std::vector<CharacterProp> props;
    std::map<std::string, std::string, std::less<>> vfx;
};

[[nodiscard]] json::Value character_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_character(const json::Value& doc);

[[nodiscard]] Result<CharacterRecipe> parse_character(const json::Value& source,
                                                      const FileReader& read_file);
[[nodiscard]] Result<json::Value> resolve_character(const json::Value& doc, const FileReader& read);

[[nodiscard]] const std::vector<std::string_view>& garment_kinds();
[[nodiscard]] std::string_view garment_slot(std::string_view kind);

struct CharacterMeasures {
    float scale = 1.0F;
    float ankle = 0.0F, knee = 0.0F, hip = 0.0F, waist = 0.0F, chest = 0.0F, shoulder = 0.0F;
    float head_base = 0.0F, top = 0.0F, head_height = 0.0F, head_radius = 0.0F;
    float upper_arm = 0.0F, lower_arm = 0.0F, hand = 0.0F;
    float upper_leg = 0.0F, lower_leg = 0.0F, foot_length = 0.0F;
    float shoulder_half_width = 0.0F, chest_half_width = 0.0F, waist_half_width = 0.0F;
    float hip_half_width = 0.0F, leg_offset = 0.0F, chest_depth = 0.0F, hip_depth = 0.0F;
    float arm_radius = 0.0F, forearm_radius = 0.0F, thigh_radius = 0.0F, calf_radius = 0.0F;
    float neck_radius = 0.0F;
};
[[nodiscard]] CharacterMeasures character_measures(const CharacterRecipe& recipe);
[[nodiscard]] CharacterMeasures character_measures(const CharacterRecipe& recipe,
                                                   const FileReader& read);
[[nodiscard]] HeadShape character_head(const CharacterMeasures& measures);

struct StandardHeadInfo {
    float height = 0.0F;
    float width = 0.0F;
    float depth = 0.0F;
    float neck_radius = 0.0F;
    float neck_length = 0.0F;
    FaceProfile profile;
    std::vector<Vec2> front_outline;
};

[[nodiscard]] CharacterMeasures character_measures(const CharacterRecipe& recipe,
                                                   const StandardHeadInfo& head_info);

using StandardHeadSource =
    std::function<std::optional<StandardHeadInfo>(const CharacterFace&, const FileReader&)>;

void set_standard_head_source(StandardHeadSource source);
[[nodiscard]] std::optional<StandardHeadInfo> query_standard_head_info(const CharacterFace& face,
                                                                       const FileReader& read = {});

enum class Region : std::uint8_t {
    Torso,
    UpperArms,
    LowerArms,
    Hands,
    Pelvis,
    UpperLegs,
    LowerLegs,
    Feet,
    Skirt,
    Cape,
    Belt,
    Plate,
    Shoulders,
    Hat,
    Hood,
    Helmet,
    Scarf,
};
struct Covering {
    Region region = Region::Torso;
    float from = 0.0F;
    float to = 1.0F;
};
[[nodiscard]] std::vector<Covering> garment_coverage(const Garment& garment);
[[nodiscard]] float garment_offset(const CharacterRecipe& recipe, std::size_t index);

struct CutoutShape {
    std::vector<Vec2> points;
    Vec4 color;
};
struct CutoutBone {
    std::string name;
    int parent = -1;
    Vec2 position;
    int z_index = 0;
    std::vector<CutoutShape> shapes;
};
[[nodiscard]] std::vector<CutoutBone> character_cutout(const CharacterRecipe& recipe,
                                                       std::span<const float> expressions = {},
                                                       const FileReader& read = {});

struct CycleSide {
    float upper_leg = 0.0F;
    float lower_leg = 0.0F;
    float upper_arm = 0.0F;
    float arm_out = 0.0F;
};
struct CycleAngles {
    CycleSide left, right;
    float spine = 0.0F;
    float hip_dip = 0.0F;
};
inline constexpr float kRestArmOut = 0.2094395F;
[[nodiscard]] float cycle_length(std::string_view clip);
[[nodiscard]] std::optional<CycleAngles> cycle_angles(std::string_view clip, float phase);
inline constexpr int kCycleKeys = 8;

struct CutoutPose {
    std::string bone;
    float rotation = 0.0F;
    Vec2 offset;
};
[[nodiscard]] std::vector<CutoutPose> cutout_cycle(const CharacterRecipe& recipe,
                                                   std::string_view clip, float time);

[[nodiscard]] Result<std::shared_ptr<const CharacterRecipe>> load_character(const World& world,
                                                                            std::string_view path);

void add_character_system(World& world);

[[nodiscard]] Vec3 oklab(Vec4 rgb);
[[nodiscard]] float color_difference(Vec4 a, Vec4 b);

}
