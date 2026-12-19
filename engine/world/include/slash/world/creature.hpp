#pragma once


#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/character.hpp"
#include "slash/world/world.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kCreatureSuffix = ".creature.json";

[[nodiscard]] bool is_creature_path(std::string_view path);

struct CreatureBody {
    std::string plan = "quadruped";
    float length = 1.0F;
    float height = 0.8F;
    float build = 0.5F;
    float head = 1.0F;
    float neck = 1.0F;
    float legs = 1.0F;
    float tail = 1.0F;
};

struct CreatureLook {
    Vec4 coat{0.55F, 0.4F, 0.25F, 1.0F};
    Vec4 belly{0.85F, 0.78F, 0.65F, 1.0F};
    Vec4 markings{0.25F, 0.18F, 0.1F, 1.0F};
    std::string pattern = "plain";
    Vec4 eyes{0.08F, 0.06F, 0.04F, 1.0F};
};

struct CreatureParts {
    std::string ears = "short";
    std::string horns = "none";
    bool mane = false;
    bool antennae = false;
    float wings = 0.0F;
};

struct CreatureBehavior {
    std::string temperament = "wary";
    float walk_speed = 1.2F;
    float run_speed = 4.0F;
    float notice = 10.0F;
    float flee = 5.0F;
    float roam = 12.0F;
    bool herd = false;
    float herd_radius = 6.0F;
    std::vector<std::string> hunts;
    std::vector<std::string> food;
    int tame = 0;
    bool ride = false;
    float damage = 10.0F;
    float reach = 1.2F;
    float attack_cooldown = 1.0F;
    float hunger_rate = 0.02F;
    float altitude = 0.0F;
    float hunt_hunger = 0.5F;
    float near = 1.5F;
    float follow = 3.0F;
    float scare_time = 3.0F;
    float eat_time = 2.0F;
};

struct CreatureRecipe;

struct MotionBone {
    float scale = 1.0F;
    float shift = 0.0F;
    Vec3 hold;
};
struct MotionWave {
    std::string bone;
    Vec3 axis{1.0F, 0.0F, 0.0F};
    float angle = 0.0F;
    float offset = 0.0F;
    float cycles = 1.0F;
    float shift = 0.0F;
};
struct AnimationMotion {
    std::string from;
    double length = 0.0;
    double speed = 1.0;
    int loop = -1;
    float amplitude = 1.0F;
    std::map<std::string, MotionBone, std::less<>> bones;
    std::vector<MotionWave> add;
};
using CreatureMotion = std::map<std::string, AnimationMotion, std::less<>>;

[[nodiscard]] std::vector<std::string> creature_builtin_animations(const CreatureRecipe& recipe);

[[nodiscard]] const json::Value& creature_motion_schema();

[[nodiscard]] Result<CreatureMotion>
parse_creature_motion(const CreatureRecipe& recipe, const json::Value& motion,
                      std::vector<json::ValidationError>* problems = nullptr);

[[nodiscard]] Result<CreatureRecipe> with_motion(const CreatureRecipe& recipe,
                                                 const json::Value& patch);

struct CreatureRecipe {
    std::string name;
    std::string species;
    std::string kind = "grazer";
    CreatureBody body;
    CreatureLook look;
    CreatureParts parts;
    CreatureBehavior behavior;
    std::map<std::string, std::string, std::less<>> vfx;
    CreatureMotion motion;
    json::Value motion_source;
};

[[nodiscard]] json::Value creature_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_creature(const json::Value& doc);

[[nodiscard]] Result<CreatureRecipe> parse_creature(const json::Value& source,
                                                    const FileReader& read_file);
[[nodiscard]] Result<json::Value> resolve_creature(const json::Value& doc,
                                                   const FileReader& read_file);

[[nodiscard]] bool creature_flies(const CreatureRecipe& recipe);
[[nodiscard]] bool creature_swims(const CreatureRecipe& recipe);

struct CreatureMeasures {
    real_t length = 0.0F, height = 0.0F;
    real_t body_radius = 0.0F, body_depth = 0.0F;
    real_t body_z = 0.0F, body_half = 0.0F;
    real_t back = 0.0F;
    real_t leg = 0.0F, leg_radius = 0.0F;
    real_t hip_z = 0.0F, shoulder_z = 0.0F;
    real_t neck = 0.0F, head_radius = 0.0F, snout = 0.0F;
    real_t tail = 0.0F, tail_radius = 0.0F;
    real_t wing = 0.0F;
};
[[nodiscard]] CreatureMeasures creature_measures(const CreatureRecipe& recipe);

struct CreatureBone {
    std::string name;
    int parent = -1;
    Vec3 head;
};
[[nodiscard]] std::vector<CreatureBone> creature_skeleton(const CreatureRecipe& recipe);

struct CreatureAnimation {
    std::string name;
    double length = 1.0;
    bool loop = true;
};
[[nodiscard]] std::vector<CreatureAnimation> creature_animations(const CreatureRecipe& recipe);

[[nodiscard]] double creature_length(const CreatureRecipe& recipe, std::string_view animation);

struct CreatureTurn {
    std::string bone;
    Vec3 axis;
    float angle = 0.0F;
};
[[nodiscard]] std::vector<CreatureTurn> creature_pose(const CreatureRecipe& recipe,
                                                      std::string_view animation, double time);

[[nodiscard]] std::vector<CutoutBone> creature_cutout(const CreatureRecipe& recipe);

[[nodiscard]] Result<std::shared_ptr<const CreatureRecipe>> load_creature(const World& world,
                                                                          std::string_view path);
[[nodiscard]] Result<std::shared_ptr<const CreatureRecipe>>
load_creature(const World& world, std::string_view path, const json::Value& motion);

[[nodiscard]] std::string creature_bone_id(std::string_view owner, std::string_view bone);

}
