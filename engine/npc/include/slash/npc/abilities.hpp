#pragma once

// Gameplay abilities, as Unreal's Gameplay Ability System. A .abilities.json file is a set of
// attributes (health, mana, speed), effects and abilities:
//
//   {"format": 1,
//    "attributes": {"health": {"base": 100, "min": 0, "max": "max_health", "empty_tag": "dead"},
//                   "max_health": {"base": 100}, "mana": {"base": 50, "min": 0}},
//    "effects": {"burn": {"duration": 3, "period": 1, "tags": ["status.burning"],
//                         "modifiers": [{"attribute": "health", "add": -5}]}},
//    "abilities": {"fireball": {"cost": {"mana": 20}, "cooldown": 2, "target": "other",
//                               "range": 20, "effects": ["burn"]}}}
//
// An effect with no duration is instant: its modifiers change the attributes' base values once.
// One with a duration (or "infinite") changes their values while it works, and grants its tags; a
// periodic one changes their base values every period instead. An ability costs attributes, cools
// down, needs and is blocked by tags on its user and target, and applies its effects. Tags are
// names with dots; a tag matches itself and the tags under it ("status" matches
// "status.burning"). The abilities system ticks effects and cooldowns on every AbilitySystem.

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
    std::string min_attribute; // held at or above this attribute's value, when set
    std::string max_attribute; // held at or below this attribute's value, when set
    std::string empty_tag;     // a tag its owner has while it is at its min
    std::string doc;
};

// How much a modifier changes its attribute: value, plus scale times an attribute of the effect's
// source or target.
struct Magnitude {
    float value = 0.0F;
    std::string attribute; // "" for just value
    bool of_source = true; // the source's attribute; false: the target's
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
        Refresh,  // applied again, it starts its duration over
        Stack,    // applied again, it adds a stack (up to max_stacks) and starts over
        Separate, // each application works on its own
    };
    float duration = 0.0F; // seconds; 0 instant, below 0 infinite
    float period = 0.0F;   // seconds between ticks; 0 not periodic
    std::vector<Modifier> modifiers;
    std::vector<std::string> tags;       // granted while it works
    std::vector<std::string> needs;      // the target needs every one of these
    std::vector<std::string> blocked_by; // the target having any of these blocks it
    std::vector<std::string> removes;    // removes the effects granting any of these tags
    Stacking stacking = Stacking::Refresh;
    int max_stacks = 1;
    std::string doc;

    [[nodiscard]] bool instant() const { return duration == 0.0F; }
};

struct AbilityDef {
    enum class Target : std::uint8_t { Self, Other };
    std::map<std::string, float, std::less<>>
        cost; // attributes it takes from its user's base values
    float cooldown = 0.0F;
    Target target = Target::Self;
    float range = 0.0F;                    // meters (2D: pixels) to an other target; 0 any
    std::vector<std::string> effects;      // applied to its target
    std::vector<std::string> self_effects; // applied to its user
    std::vector<std::string> needs;        // its user needs every one of these tags
    std::vector<std::string> blocked_by;   // its user having any of these blocks it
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
// The schema's errors and those it can't find, each at its JSON Pointer: names that are neither
// an attribute, an effect nor an ability, with "did you mean", min or max attributes that hold
// each other round, and an instant effect with tags or a period.
[[nodiscard]] std::vector<json::ValidationError> validate_abilities(const json::Value& doc);
// A file that validated.
[[nodiscard]] Result<AbilitySet> parse_abilities(const json::Value& doc);

// Whether a tag list has a tag, or one under it.
[[nodiscard]] bool has_tag(const std::vector<std::string>& tags, std::string_view tag);

// What using an ability, or applying an effect, did or why it couldn't.
struct AbilityOutcome {
    bool done = false;
    // Why not, when not done: such as "cooling down for 1.2 s", "needs 20 mana, has 10",
    // "blocked by its tag \"status.stunned\"", "the target is 25 away; its range is 20".
    std::string reason;
    std::vector<std::string> applied; // effects applied, to the target and then the user
};

// Uses an ability: checks it, takes its cost, starts its cooldown and applies its effects, at
// once. target is ignored for a self ability; null for an other one uses its user. Fails for an
// entity with no AbilitySystem, a set that doesn't load or an ability it hasn't, with "did you
// mean".
[[nodiscard]] Result<AbilityOutcome> activate_ability(world::World& world, entt::entity user,
                                                      std::string_view ability,
                                                      entt::entity target = entt::null);
// Whether an ability can be used now, and if not why, with nothing changed.
[[nodiscard]] Result<AbilityOutcome> check_ability(world::World& world, entt::entity user,
                                                   std::string_view ability,
                                                   entt::entity target = entt::null);
// Applies an effect from the target's set (or set, when given) to an AbilitySystem.
[[nodiscard]] Result<AbilityOutcome> apply_effect(world::World& world, entt::entity target,
                                                  std::string_view effect,
                                                  entt::entity source = entt::null,
                                                  std::string_view set = {});
// Removes the effects working on an AbilitySystem that are named effect or grant tag; how many.
int remove_effects(world::World& world, entt::entity target, std::string_view effect,
                   std::string_view tag = {});

// An attribute's value now, or none for an entity without it.
[[nodiscard]] std::optional<float> attribute(const world::World& world, entt::entity entity,
                                             std::string_view name);
// An attribute's value now as a share of its max attribute's (0 to 1), or none.
[[nodiscard]] std::optional<float> attribute_share(world::World& world, entt::entity entity,
                                                   std::string_view name);
// Sets an attribute's base value, as gameplay code does, held within its min and max.
Result<void> set_attribute(world::World& world, entt::entity entity, std::string_view name,
                           float base);

// The set an AbilitySystem names, loaded through the world's assets.
[[nodiscard]] Result<std::shared_ptr<const AbilitySet>> load_ability_set(world::World& world,
                                                                         std::string_view path);

// Adds the .abilities.json asset type and the "abilities" system (priority 961, before
// perception and NPCs); npc::install calls it.
void install_abilities(world::World& world, asset::Assets& assets);

} // namespace slash::npc
