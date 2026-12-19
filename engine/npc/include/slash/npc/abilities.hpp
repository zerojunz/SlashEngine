#pragma once


#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {
class Assets;
}

namespace slash::npc {

inline constexpr std::string_view kAbilitiesSuffix = ".abilities.json";

struct AttributeDef {
    float base = 0.0F;
    std::optional<float> min;
    std::optional<float> max;
    std::string min_attribute;
    std::string max_attribute;
    std::string empty_tag;
    std::string doc;
};

struct Magnitude {
    float value = 0.0F;
    std::string attribute;
    bool of_source = true;
    float scale = 1.0F;
};

struct Modifier {
    enum class Op : std::uint8_t { Add, Multiply, Override };
    std::string attribute;
    Op op = Op::Add;
    Magnitude magnitude;
};

struct EffectDef {
    enum class Stacking : std::uint8_t {
        Refresh,
        Stack,
        Separate,
    };
    float duration = 0.0F;
    float period = 0.0F;
    std::vector<Modifier> modifiers;
    std::vector<std::string> tags;
    std::vector<std::string> needs;
    std::vector<std::string> blocked_by;
    std::vector<std::string> removes;
    Stacking stacking = Stacking::Refresh;
    int max_stacks = 1;
    std::string doc;

    [[nodiscard]] bool instant() const { return duration == 0.0F; }
};

struct AbilityDef {
    enum class Target : std::uint8_t { Self, Other };
    std::map<std::string, float, std::less<>>
        cost;
    float cooldown = 0.0F;
    Target target = Target::Self;
    float range = 0.0F;
    std::vector<std::string> effects;
    std::vector<std::string> self_effects;
    std::vector<std::string> needs;
    std::vector<std::string> blocked_by;
    std::vector<std::string> target_needs;
    std::vector<std::string> target_blocked_by;
    std::string doc;
};

struct AbilitySet {
    std::map<std::string, AttributeDef, std::less<>> attributes;
    std::map<std::string, EffectDef, std::less<>> effects;
    std::map<std::string, AbilityDef, std::less<>> abilities;
};

[[nodiscard]] json::Value abilities_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_abilities(const json::Value& doc);
[[nodiscard]] Result<AbilitySet> parse_abilities(const json::Value& doc);

[[nodiscard]] bool has_tag(const std::vector<std::string>& tags, std::string_view tag);

struct AbilityOutcome {
    bool done = false;
    std::string reason;
    std::vector<std::string> applied;
};

[[nodiscard]] Result<AbilityOutcome> activate_ability(world::World& world, entt::entity user,
                                                      std::string_view ability,
                                                      entt::entity target = entt::null);
[[nodiscard]] Result<AbilityOutcome> check_ability(world::World& world, entt::entity user,
                                                   std::string_view ability,
                                                   entt::entity target = entt::null);
[[nodiscard]] Result<AbilityOutcome> apply_effect(world::World& world, entt::entity target,
                                                  std::string_view effect,
                                                  entt::entity source = entt::null,
                                                  std::string_view set = {});
int remove_effects(world::World& world, entt::entity target, std::string_view effect,
                   std::string_view tag = {});

[[nodiscard]] std::optional<float> attribute(const world::World& world, entt::entity entity,
                                             std::string_view name);
[[nodiscard]] std::optional<float> attribute_share(world::World& world, entt::entity entity,
                                                   std::string_view name);
Result<void> set_attribute(world::World& world, entt::entity entity, std::string_view name,
                           float base);

[[nodiscard]] Result<std::shared_ptr<const AbilitySet>> load_ability_set(world::World& world,
                                                                         std::string_view path);

void install_abilities(world::World& world, asset::Assets& assets);

}
