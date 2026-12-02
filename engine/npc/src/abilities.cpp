#include "slash/npc/abilities.hpp"

#include "slash/asset/assets.hpp"
#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <utility>

namespace slash::npc {

namespace {

// Seconds under which a duration or a period counts as run out, so float ticks don't add a tick.
constexpr float kTimeSlack = 1e-4F;

// The world's assets, as install_abilities found them.
struct AbilityAssets {
    asset::Assets* assets = nullptr;
};

std::string quote(std::string_view text) {
    return "\"" + std::string(text) + "\"";
}

// A number as people write it: 2, 1.5 or 0.25.
std::string number(float value) {
    const float rounded = std::round(value * 100.0F) / 100.0F;
    if (rounded == std::floor(rounded) && std::abs(rounded) < 1e9F) {
        return std::to_string(static_cast<long long>(rounded));
    }
    return json::write(json::Value(rounded), json::Style::Compact);
}

std::string did_you_mean(std::string_view name, const std::vector<std::string>& names) {
    const std::string_view close = closest_match(name, names);
    return close.empty() ? "" : "; did you mean \"" + std::string(close) + "\"?";
}

template <typename Map>
std::vector<std::string> keys_of(const Map& map) {
    std::vector<std::string> keys;
    keys.reserve(map.size());
    for (const auto& [key, value] : map) {
        keys.push_back(key);
    }
    return keys;
}

std::vector<std::string> keys_of(const json::Value* object) {
    return object != nullptr && object->is_object() ? keys_of(object->as_object())
                                                    : std::vector<std::string>{};
}

// ---- The schema.

json::Value string_list(std::string_view doc) {
    json::Value list;
    list["type"] = "array";
    list["items"]["type"] = "string";
    list["items"]["minLength"] = 1;
    list["description"] = std::string(doc);
    return list;
}

json::Value number_property(std::string_view doc, std::optional<double> minimum = std::nullopt) {
    json::Value property;
    property["type"] = "number";
    if (minimum) {
        property["minimum"] = *minimum;
    }
    property["description"] = std::string(doc);
    return property;
}

json::Value bound_property(std::string_view doc) {
    json::Value property;
    property["type"] = json::Array{"number", "string"};
    property["description"] = std::string(doc);
    return property;
}

json::Value attribute_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    json::Value& properties = schema["properties"];
    properties["base"] = number_property("Its base value at the start.");
    properties["base"]["default"] = 0;
    properties["min"] = bound_property("The least it goes to: a number or another attribute.");
    properties["max"] = bound_property("The most it goes to: a number or another attribute.");
    properties["empty_tag"]["type"] = "string";
    properties["empty_tag"]["minLength"] = 1;
    properties["empty_tag"]["description"] = "A tag its owner has while it is at its min, such as "
                                             "\"dead\" for health.";
    properties["doc"]["type"] = "string";
    properties["doc"]["description"] = "What it is.";
    return schema;
}

json::Value modifier_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["required"] = json::Array{"attribute"};
    schema["description"] = "Changes an attribute: give one of add, multiply and override.";
    json::Value& properties = schema["properties"];
    properties["attribute"]["type"] = "string";
    properties["attribute"]["description"] = "The attribute it changes.";
    properties["add"] = number_property("Adds this, plus by.");
    properties["multiply"] = number_property("Multiplies by this, plus by.");
    properties["override"] = number_property("Sets it to this, plus by.");
    json::Value& by = properties["by"];
    by["type"] = "object";
    by["additionalProperties"] = false;
    by["required"] = json::Array{"attribute"};
    by["description"] = "Adds scale times an attribute of the effect's source (or target) to the "
                        "amount, such as a fireball's damage from its caster's power.";
    by["properties"]["attribute"]["type"] = "string";
    by["properties"]["attribute"]["description"] = "The attribute it reads.";
    by["properties"]["of"]["enum"] = json::Array{"source", "target"};
    by["properties"]["of"]["default"] = "source";
    by["properties"]["of"]["description"] = "Whose attribute: who applied the effect, or who it "
                                            "works on.";
    by["properties"]["scale"] = number_property("What the attribute is multiplied by.");
    by["properties"]["scale"]["default"] = 1;
    return schema;
}

json::Value effect_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    json::Value& properties = schema["properties"];
    json::Value& duration = properties["duration"];
    duration["type"] = json::Array{"number", "string"};
    duration["description"] = "Seconds it works, or \"infinite\" (until it is removed). Without "
                              "one it is instant: its modifiers change base values once.";
    properties["period"] = number_property(
        "Seconds between ticks: each tick (and the first, as it is applied) its modifiers change "
        "base values, as an instant effect's do. 0 or none: its modifiers change the values while "
        "it works.",
        0.0);
    properties["modifiers"]["type"] = "array";
    properties["modifiers"]["items"] = modifier_schema();
    properties["modifiers"]["description"] = "What it changes, in order.";
    properties["tags"] = string_list("Tags the target has while it works.");
    properties["needs"] = string_list("Tags the target needs, every one, for it to apply.");
    properties["blocked_by"] = string_list("Tags that keep it off a target that has any.");
    properties["removes"] = string_list("Removes the effects working on the target that grant "
                                        "any of these tags, as it applies.");
    properties["stacking"]["enum"] = json::Array{"refresh", "stack", "separate"};
    properties["stacking"]["default"] = "refresh";
    properties["stacking"]["description"] =
        "Applied again while it works: refresh starts its duration over, stack adds a stack (its "
        "modifiers times the stacks) and starts over, separate works on its own.";
    properties["max_stacks"]["type"] = "integer";
    properties["max_stacks"]["minimum"] = 1;
    properties["max_stacks"]["default"] = 1;
    properties["max_stacks"]["description"] = "The most stacks a stacking effect has.";
    properties["doc"]["type"] = "string";
    properties["doc"]["description"] = "What it does.";
    return schema;
}

json::Value ability_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    json::Value& properties = schema["properties"];
    properties["cost"]["type"] = "object";
    properties["cost"]["additionalProperties"]["type"] = "number";
    properties["cost"]["additionalProperties"]["minimum"] = 0;
    properties["cost"]["description"] = "What it takes from its user's attributes, by name; it "
                                        "can't be used without them.";
    properties["cooldown"] = number_property("Seconds before it can be used again.", 0.0);
    properties["target"]["enum"] = json::Array{"self", "other"};
    properties["target"]["default"] = "self";
    properties["target"]["description"] = "Whom effects go to: its user, or another entity.";
    properties["range"] =
        number_property("How far an other target may be, in meters (2D: pixels); 0 any.", 0.0);
    properties["effects"] = string_list("Effects it applies to its target.");
    properties["self_effects"] = string_list("Effects it applies to its user.");
    properties["needs"] = string_list("Tags its user needs, every one.");
    properties["blocked_by"] = string_list("Tags that stop its user using it.");
    properties["target_needs"] = string_list("Tags an other target needs, every one.");
    properties["target_blocked_by"] = string_list("Tags that stop it being used on a target.");
    properties["doc"]["type"] = "string";
    properties["doc"]["description"] = "What it does.";
    return schema;
}

// ---- Parsing.

std::vector<std::string> strings_of(const json::Value& object, std::string_view key) {
    std::vector<std::string> out;
    if (const json::Value* list = object.find(key); list != nullptr && list->is_array()) {
        for (const json::Value& item : list->as_array()) {
            out.push_back(item.as_string());
        }
    }
    return out;
}

float number_of(const json::Value& object, std::string_view key, float fallback) {
    const json::Value* value = object.find(key);
    return value != nullptr && value->is_number() ? static_cast<float>(value->as_double())
                                                  : fallback;
}

std::string text_of(const json::Value& object, std::string_view key) {
    const json::Value* value = object.find(key);
    return value != nullptr && value->is_string() ? value->as_string() : std::string();
}

// Which of add, multiply and override a modifier gives, or "" for none or more than one.
std::string modifier_op(const json::Value& modifier) {
    std::string op;
    for (const char* key : {"add", "multiply", "override"}) {
        if (modifier.find(key) != nullptr) {
            if (!op.empty()) {
                return "";
            }
            op = key;
        }
    }
    return op;
}

// The attributes an attribute's min and max name.
std::vector<std::string> bounds_of(const json::Value& attribute) {
    std::vector<std::string> out;
    for (const char* key : {"min", "max"}) {
        if (const json::Value* bound = attribute.find(key);
            bound != nullptr && bound->is_string()) {
            out.push_back(bound->as_string());
        }
    }
    return out;
}

// ---- Running.

float distance(Vec3 a, Vec3 b) {
    const Vec3 d = a - b;
    const auto dx = static_cast<double>(d.x);
    const auto dy = static_cast<double>(d.y);
    const auto dz = static_cast<double>(d.z);
    return static_cast<float>(std::sqrt((dx * dx) + (dy * dy) + (dz * dz)));
}

// Where an entity is, for an ability's range, and whether in 2D.
struct Spot {
    Vec3 at{};
    bool flat = false;
};

std::optional<Spot> spot_of(const world::World& world, entt::entity entity) {
    if (world.ecs().all_of<world::Transform3D>(entity)) {
        return Spot{.at = world::Tree3D(world).global(entity).origin};
    }
    if (world.ecs().all_of<world::Transform2D>(entity)) {
        const world::Transform2D global = world::Tree2D(world).global(entity);
        return Spot{.at = {global.position.x, global.position.y, 0.0F}, .flat = true};
    }
    return std::nullopt;
}

world::AbilitySystem* system_of(world::World& world, entt::entity entity) {
    return world.valid(entity) ? world.ecs().try_get<world::AbilitySystem>(entity) : nullptr;
}

const world::AbilitySystem* system_of(const world::World& world, entt::entity entity) {
    return world.valid(entity) ? world.ecs().try_get<world::AbilitySystem>(entity) : nullptr;
}

float base_of(const world::AbilitySystem& system, const AbilitySet& set, const std::string& name) {
    if (const auto found = system.base.find(name); found != system.base.end()) {
        return found->second;
    }
    const auto def = set.attributes.find(name);
    return def != set.attributes.end() ? def->second.base : 0.0F;
}

float value_of(const world::AbilitySystem& system, const AbilitySet& set, const std::string& name) {
    if (const auto found = system.attributes.find(name); found != system.attributes.end()) {
        return found->second;
    }
    return base_of(system, set, name);
}

// An attribute held within its bounds, read from values now.
float bounded(const AttributeDef& def, float value, const std::map<std::string, float>& values) {
    if (def.min) {
        value = std::max(value, *def.min);
    }
    if (def.max) {
        value = std::min(value, *def.max);
    }
    if (!def.max_attribute.empty()) {
        if (const auto found = values.find(def.max_attribute); found != values.end()) {
            value = std::min(value, found->second);
        }
    }
    if (!def.min_attribute.empty()) {
        if (const auto found = values.find(def.min_attribute); found != values.end()) {
            value = std::max(value, found->second);
        }
    }
    return value;
}

// The least an attribute goes to now, if it has a min.
std::optional<float> min_of(const AttributeDef& def, const std::map<std::string, float>& values) {
    std::optional<float> least = def.min;
    if (!def.min_attribute.empty()) {
        if (const auto found = values.find(def.min_attribute); found != values.end()) {
            least = least ? std::max(*least, found->second) : found->second;
        }
    }
    return least;
}

// How much a modifier changes its attribute, from its effect's source and target.
float amount(world::World& world, const Modifier& modifier, entt::entity source,
             const world::AbilitySystem& target, const AbilitySet& set) {
    float out = modifier.magnitude.value;
    const Magnitude& by = modifier.magnitude;
    if (by.attribute.empty()) {
        return out;
    }
    if (!by.of_source) {
        return out + (by.scale * value_of(target, set, by.attribute));
    }
    const world::AbilitySystem* from = system_of(world, source);
    if (from == nullptr) {
        return out;
    }
    if (const auto found = from->attributes.find(by.attribute); found != from->attributes.end()) {
        out += by.scale * found->second;
    } else if (const auto based = from->base.find(by.attribute); based != from->base.end()) {
        out += by.scale * based->second;
    }
    return out;
}

class Runner {
public:
    explicit Runner(world::World& world) : world_(world) {}

    // The set an AbilitySystem names, cached for this run.
    Result<std::shared_ptr<const AbilitySet>> set(std::string_view path) {
        if (const auto found = sets_.find(path); found != sets_.end()) {
            return found->second;
        }
        auto loaded = load_ability_set(world_, path);
        if (loaded) {
            sets_.emplace(std::string(path), loaded.value());
        }
        return loaded;
    }

    // Works out an AbilitySystem's attributes and tags again, emitting attribute_emptied for an
    // attribute that came down to its min.
    void refresh(entt::entity entity, world::AbilitySystem& system, const AbilitySet& set) {
        std::map<std::string, float> values;
        for (const auto& [name, def] : set.attributes) {
            values[name] = base_of(system, set, name);
        }
        // Effects that last change values; periodic ones change base values as they tick.
        std::map<std::string, float> added;
        std::map<std::string, float> multiplied;
        std::map<std::string, float> overridden;
        for (const world::ActiveEffect& active : system.effects) {
            const std::shared_ptr<const AbilitySet> from = effect_set(active.set, set);
            const EffectDef* def = effect_of(from.get(), active.effect);
            if (def == nullptr || def->period > 0.0F) {
                continue;
            }
            for (const Modifier& modifier : def->modifiers) {
                if (!values.contains(modifier.attribute)) {
                    continue;
                }
                const float by = amount(world_, modifier, active.source, system, set);
                const auto stacks = static_cast<float>(active.stacks);
                switch (modifier.op) {
                case Modifier::Op::Add:
                    added[modifier.attribute] += by * stacks;
                    break;
                case Modifier::Op::Multiply: {
                    auto [it, fresh] = multiplied.try_emplace(modifier.attribute, 1.0F);
                    it->second *= 1.0F + ((by - 1.0F) * stacks);
                    break;
                }
                case Modifier::Op::Override:
                    overridden[modifier.attribute] = by;
                    break;
                }
            }
        }
        for (auto& [name, value] : values) {
            if (const auto found = overridden.find(name); found != overridden.end()) {
                value = found->second;
                continue;
            }
            const auto add = added.find(name);
            const auto times = multiplied.find(name);
            value = (value + (add != added.end() ? add->second : 0.0F)) *
                    (times != multiplied.end() ? times->second : 1.0F);
        }
        // Bounds that are numbers, then those that are attributes, which may read bounded ones.
        for (auto& [name, value] : values) {
            const AttributeDef& def = set.attributes.at(name);
            if (def.min) {
                value = std::max(value, *def.min);
            }
            if (def.max) {
                value = std::min(value, *def.max);
            }
        }
        for (std::size_t pass = 0; pass < 4; ++pass) {
            for (auto& [name, value] : values) {
                value = bounded(set.attributes.at(name), value, values);
            }
        }
        std::vector<std::string> owned = system.tags;
        for (const world::ActiveEffect& active : system.effects) {
            const std::shared_ptr<const AbilitySet> from = effect_set(active.set, set);
            if (const EffectDef* def = effect_of(from.get(), active.effect); def != nullptr) {
                owned.insert(owned.end(), def->tags.begin(), def->tags.end());
            }
        }
        for (const auto& [name, def] : set.attributes) {
            const std::optional<float> least = min_of(def, values);
            const bool empty = least && values[name] <= *least;
            if (empty && !def.empty_tag.empty()) {
                owned.push_back(def.empty_tag);
            }
            const auto before = system.attributes.find(name);
            if (empty && before != system.attributes.end() && before->second > *least) {
                json::Value data;
                data["attribute"] = name;
                world_.emit("attribute_emptied", world_.id_of(entity), std::move(data));
            }
        }
        std::vector<std::string> unique;
        for (std::string& tag : owned) {
            if (std::ranges::find(unique, tag) == unique.end()) {
                unique.push_back(std::move(tag));
            }
        }
        system.attributes = std::move(values);
        system.owned = std::move(unique);
    }

    // Changes base values by an effect's modifiers, as an instant effect or a periodic tick.
    void execute(world::AbilitySystem& target, const AbilitySet& set, const EffectDef& effect,
                 entt::entity source, int stacks) {
        for (const Modifier& modifier : effect.modifiers) {
            const auto def = set.attributes.find(modifier.attribute);
            if (def == set.attributes.end()) {
                continue;
            }
            const float by = amount(world_, modifier, source, target, set);
            float base = base_of(target, set, modifier.attribute);
            switch (modifier.op) {
            case Modifier::Op::Add:
                base += by * static_cast<float>(stacks);
                break;
            case Modifier::Op::Multiply:
                base *= std::pow(by, static_cast<float>(stacks));
                break;
            case Modifier::Op::Override:
                base = by;
                break;
            }
            target.base[modifier.attribute] = bounded(def->second, base, target.attributes);
        }
    }

    // Why an effect can't apply to a target now, or "".
    static std::string blocked(const world::AbilitySystem& target, const EffectDef& effect) {
        for (const std::string& tag : effect.needs) {
            if (!has_tag(target.owned, tag)) {
                return "the target needs the tag " + quote(tag);
            }
        }
        for (const std::string& tag : effect.blocked_by) {
            if (has_tag(target.owned, tag)) {
                return "the target's tag " + quote(tag) + " blocks it";
            }
        }
        return "";
    }

    // Applies an effect, from the set at path, to an AbilitySystem; why not, or "".
    std::string apply(entt::entity entity, world::AbilitySystem& target, const AbilitySet& own,
                      const std::string& path, const AbilitySet& from, const std::string& name,
                      const EffectDef& effect, entt::entity source) {
        if (std::string why = blocked(target, effect); !why.empty()) {
            return why;
        }
        for (const std::string& tag : effect.removes) {
            remove(entity, target, own, {}, tag, "removed");
        }
        json::Value data;
        data["effect"] = name;
        data["source"] = source != entt::null ? json::Value(world_.id_of(source)) : json::Value();
        if (effect.instant()) {
            execute(target, from, effect, source, 1);
            data["stacks"] = 1;
            world_.emit("effect_applied", world_.id_of(entity), std::move(data));
            refresh(entity, target, own);
            return "";
        }
        world::ActiveEffect* existing = nullptr;
        if (effect.stacking != EffectDef::Stacking::Separate) {
            for (world::ActiveEffect& active : target.effects) {
                if (active.set == path && active.effect == name) {
                    existing = &active;
                }
            }
        }
        if (existing != nullptr) {
            existing->remaining = effect.duration;
            if (effect.stacking == EffectDef::Stacking::Stack) {
                existing->stacks = std::min(existing->stacks + 1, effect.max_stacks);
            }
            existing->source = source;
            data["stacks"] = existing->stacks;
        } else {
            target.effects.push_back({.set = path,
                                      .effect = name,
                                      .remaining = effect.duration,
                                      .period = effect.period,
                                      .stacks = 1,
                                      .source = source});
            data["stacks"] = 1;
            if (effect.period > 0.0F) {
                execute(target, from, effect, source, 1);
            }
        }
        world_.emit("effect_applied", world_.id_of(entity), std::move(data));
        refresh(entity, target, own);
        return "";
    }

    // Removes the effects named effect, or granting tag; how many.
    int remove(entt::entity entity, world::AbilitySystem& target, const AbilitySet& own,
               std::string_view effect, std::string_view tag, std::string_view why) {
        int removed = 0;
        std::vector<world::ActiveEffect> kept;
        for (world::ActiveEffect& active : target.effects) {
            const std::shared_ptr<const AbilitySet> from = effect_set(active.set, own);
            const EffectDef* def = effect_of(from.get(), active.effect);
            const bool named = !effect.empty() && active.effect == effect;
            const bool tagged = !tag.empty() && def != nullptr &&
                                std::ranges::any_of(def->tags, [&](const std::string& granted) {
                                    return has_tag({granted}, tag);
                                });
            if (named || tagged) {
                ++removed;
                json::Value data;
                data["effect"] = active.effect;
                data["why"] = std::string(why);
                world_.emit("effect_removed", world_.id_of(entity), std::move(data));
            } else {
                kept.push_back(std::move(active));
            }
        }
        target.effects = std::move(kept);
        if (removed > 0) {
            refresh(entity, target, own);
        }
        return removed;
    }

    // One tick of an AbilitySystem.
    void tick(entt::entity entity, world::AbilitySystem& system, const AbilitySet& set,
              float seconds) {
        for (auto it = system.cooldowns.begin(); it != system.cooldowns.end();) {
            it->second -= seconds;
            it = it->second <= kTimeSlack ? system.cooldowns.erase(it) : std::next(it);
        }
        std::vector<world::ActiveEffect> kept;
        std::vector<std::string> ended;
        for (world::ActiveEffect& active : system.effects) {
            const std::shared_ptr<const AbilitySet> from = effect_set(active.set, set);
            const EffectDef* def = effect_of(from.get(), active.effect);
            if (def == nullptr) {
                ended.push_back(active.effect);
                continue;
            }
            const bool lasting = active.remaining < 0.0F;
            if (!lasting) {
                active.remaining -= seconds;
            }
            if (def->period > 0.0F) {
                active.period -= seconds;
                while (active.period <= kTimeSlack && (lasting || active.remaining > kTimeSlack)) {
                    execute(system, *from, *def, active.source, active.stacks);
                    active.period += def->period;
                }
            }
            if (!lasting && active.remaining <= kTimeSlack) {
                ended.push_back(active.effect);
            } else {
                kept.push_back(std::move(active));
            }
        }
        system.effects = std::move(kept);
        for (std::string& name : ended) {
            json::Value data;
            data["effect"] = std::move(name);
            data["why"] = "expired";
            world_.emit("effect_removed", world_.id_of(entity), std::move(data));
        }
        refresh(entity, system, set);
    }

    // The set an active effect is from: the owner's own, or another loaded.
    std::shared_ptr<const AbilitySet> effect_set(const std::string& path, const AbilitySet& own) {
        if (path.empty()) {
            return {std::shared_ptr<const AbilitySet>(), &own};
        }
        auto loaded = set(path);
        return loaded ? loaded.value() : std::shared_ptr<const AbilitySet>();
    }

    static const EffectDef* effect_of(const AbilitySet* set, const std::string& name) {
        if (set == nullptr) {
            return nullptr;
        }
        const auto found = set->effects.find(name);
        return found != set->effects.end() ? &found->second : nullptr;
    }

private:
    world::World& world_;
    std::map<std::string, std::shared_ptr<const AbilitySet>, std::less<>> sets_;
};

// An AbilitySystem and its set, or why not.
struct Loaded {
    world::AbilitySystem* system = nullptr;
    std::shared_ptr<const AbilitySet> set;
};

Result<Loaded> loaded(world::World& world, Runner& runner, entt::entity entity,
                      std::string_view who) {
    world::AbilitySystem* system = system_of(world, entity);
    if (system == nullptr) {
        return make_error(ErrorCode::InvalidArgument, std::string(who) + " has no AbilitySystem");
    }
    auto set = runner.set(system->set);
    if (!set) {
        return set.error();
    }
    if (system->attributes.empty() && !set.value()->attributes.empty()) {
        runner.refresh(entity, *system, *set.value());
    }
    return Loaded{system, set.value()};
}

// Checks, and with use set uses, an ability.
Result<AbilityOutcome> run_ability(world::World& world, entt::entity user, std::string_view name,
                                   entt::entity target, bool use) {
    Runner runner(world);
    auto own = loaded(world, runner, user, "the user");
    if (!own) {
        return own.error();
    }
    world::AbilitySystem& system = *own.value().system;
    const AbilitySet& set = *own.value().set;
    const auto found = set.abilities.find(name);
    if (found == set.abilities.end()) {
        return make_error(ErrorCode::NotFound, system.set + " has no ability " + quote(name) +
                                                   did_you_mean(name, keys_of(set.abilities)));
    }
    const AbilityDef& ability = found->second;
    AbilityOutcome out;
    const auto fail = [&](std::string why) {
        out.reason = std::move(why);
        return out;
    };
    if (!system.enabled) {
        return fail("its AbilitySystem is disabled");
    }
    if (!system.abilities.empty() &&
        std::ranges::find(system.abilities, name) == system.abilities.end()) {
        return fail("it hasn't the ability; its abilities list leaves it out");
    }
    if (const auto cooling = system.cooldowns.find(std::string(name));
        cooling != system.cooldowns.end()) {
        return fail("cooling down for " + number(cooling->second) + " s");
    }
    for (const std::string& tag : ability.needs) {
        if (!has_tag(system.owned, tag)) {
            return fail("needs the tag " + quote(tag));
        }
    }
    for (const std::string& tag : ability.blocked_by) {
        if (has_tag(system.owned, tag)) {
            return fail("blocked by its tag " + quote(tag));
        }
    }
    for (const auto& [attribute, cost] : ability.cost) {
        const float has = value_of(system, set, attribute);
        if (has < cost) {
            return fail("needs " + number(cost) + " " + attribute + ", has " + number(has));
        }
    }
    entt::entity to = user;
    world::AbilitySystem* other = &system;
    if (ability.target == AbilityDef::Target::Other) {
        to = target != entt::null ? target : user;
        if (!world.valid(to)) {
            return fail("its target is gone");
        }
        other = system_of(world, to);
        if (other == nullptr) {
            return fail("the target has no AbilitySystem");
        }
        if (other->attributes.empty() && other != &system) {
            if (auto theirs = runner.set(other->set); theirs) {
                runner.refresh(to, *other, *theirs.value());
            }
        }
        for (const std::string& tag : ability.target_needs) {
            if (!has_tag(other->owned, tag)) {
                return fail("the target needs the tag " + quote(tag));
            }
        }
        for (const std::string& tag : ability.target_blocked_by) {
            if (has_tag(other->owned, tag)) {
                return fail("the target's tag " + quote(tag) + " blocks it");
            }
        }
        if (ability.range > 0.0F && to != user) {
            const std::optional<Spot> from = spot_of(world, user);
            const std::optional<Spot> there = spot_of(world, to);
            if (from && there) {
                const auto away = distance(there->at, from->at);
                if (away > ability.range) {
                    return fail("the target is " + number(away) + " away; its range is " +
                                number(ability.range));
                }
            }
        }
    }
    out.done = true;
    if (!use) {
        return out;
    }
    for (const auto& [attribute, cost] : ability.cost) {
        const auto def = set.attributes.find(attribute);
        const float base = base_of(system, set, attribute) - cost;
        system.base[attribute] =
            def != set.attributes.end() ? bounded(def->second, base, system.attributes) : base;
    }
    if (ability.cooldown > 0.0F) {
        system.cooldowns[std::string(name)] = ability.cooldown;
    }
    runner.refresh(user, system, set);
    json::Value data;
    data["ability"] = std::string(name);
    data["target"] = json::Value(world.id_of(to));
    world.emit("ability_activated", world.id_of(user), std::move(data));
    const auto give = [&](entt::entity entity, world::AbilitySystem& receiver,
                          const std::vector<std::string>& effects) {
        auto theirs = runner.set(receiver.set);
        if (!theirs) {
            return;
        }
        for (const std::string& effect : effects) {
            const EffectDef* def = Runner::effect_of(&set, effect);
            if (def == nullptr) {
                continue;
            }
            const std::string path = receiver.set == system.set ? "" : system.set;
            if (runner.apply(entity, receiver, *theirs.value(), path, set, effect, *def, user)
                    .empty()) {
                out.applied.push_back(effect);
            }
        }
    };
    give(to, *other, ability.effects);
    give(user, system, ability.self_effects);
    return out;
}

} // namespace

json::Value abilities_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["required"] = json::Array{"format"};
    schema["description"] =
        "Gameplay abilities, as Unreal's Gameplay Ability System: attributes, effects that change "
        "them and grant tags, and abilities that cost attributes, cool down and apply effects.";
    json::Value& properties = schema["properties"];
    properties["format"]["const"] = 1;
    properties["attributes"]["type"] = "object";
    properties["attributes"]["additionalProperties"] = attribute_schema();
    properties["attributes"]["description"] = "Values such as health, mana and speed, by name.";
    properties["effects"]["type"] = "object";
    properties["effects"]["additionalProperties"] = effect_schema();
    properties["effects"]["description"] =
        "Changes to attributes, by name: instant (base values, once), for a duration or "
        "infinite (values while they work, or base values every period).";
    properties["abilities"]["type"] = "object";
    properties["abilities"]["additionalProperties"] = ability_schema();
    properties["abilities"]["description"] = "What its users can do, by name.";
    return schema;
}

std::vector<json::ValidationError> validate_abilities(const json::Value& doc) {
    std::vector<json::ValidationError> errors = json::validate(doc, abilities_schema());
    if (!errors.empty()) {
        return errors;
    }
    const json::Value* attributes = doc.find("attributes");
    const json::Value* effects = doc.find("effects");
    const json::Value* abilities = doc.find("abilities");
    const std::vector<std::string> attribute_names = keys_of(attributes);
    const std::vector<std::string> effect_names = keys_of(effects);
    const auto attribute = [&](const json::Value& name, const std::string& at) {
        if (std::ranges::find(attribute_names, name.as_string()) == attribute_names.end()) {
            errors.push_back({at, "no attribute is named " + quote(name.as_string()) +
                                      did_you_mean(name.as_string(), attribute_names)});
            return false;
        }
        return true;
    };
    const auto effect_list = [&](const json::Value& owner, const char* key, const std::string& at) {
        const json::Value* list = owner.find(key);
        if (list == nullptr) {
            return;
        }
        for (std::size_t i = 0; i < list->as_array().size(); ++i) {
            const std::string& name = list->as_array()[i].as_string();
            if (std::ranges::find(effect_names, name) == effect_names.end()) {
                errors.push_back(
                    {at + "/" + key + "/" + std::to_string(i),
                     "no effect is named " + quote(name) + did_you_mean(name, effect_names)});
            }
        }
    };
    if (attributes != nullptr) {
        for (const auto& [name, def] : attributes->as_object()) {
            const std::string at = "/attributes/" + name;
            for (const char* key : {"min", "max"}) {
                const json::Value* bound = def.find(key);
                if (bound == nullptr || !bound->is_string()) {
                    continue;
                }
                if (bound->as_string() == name) {
                    errors.push_back({at + "/" + key, "an attribute can't bound itself"});
                } else {
                    attribute(*bound, at + "/" + key);
                }
            }
            // Bounds that hold each other round: name's bounds lead back to name.
            std::vector<std::string> todo = bounds_of(def);
            std::erase(todo, name);
            std::vector<std::string> seen;
            while (!todo.empty()) {
                const std::string next = todo.back();
                todo.pop_back();
                if (next == name) {
                    errors.push_back({at, "its min or max reads an attribute whose own bounds "
                                          "read it back"});
                    break;
                }
                if (std::ranges::find(seen, next) != seen.end()) {
                    continue;
                }
                seen.push_back(next);
                if (const json::Value* other = attributes->find(next); other != nullptr) {
                    for (std::string& more : bounds_of(*other)) {
                        if (more != next) {
                            todo.push_back(std::move(more));
                        }
                    }
                }
            }
            const json::Value* least = def.find("min");
            const json::Value* most = def.find("max");
            if (least != nullptr && most != nullptr && least->is_number() && most->is_number() &&
                least->as_double() > most->as_double()) {
                errors.push_back({at + "/min", "its min is more than its max"});
            }
        }
    }
    if (effects != nullptr) {
        for (const auto& [name, def] : effects->as_object()) {
            const std::string at = "/effects/" + name;
            const json::Value* duration = def.find("duration");
            if (duration != nullptr && duration->is_string() &&
                duration->as_string() != "infinite") {
                errors.push_back({at + "/duration", "expected seconds or \"infinite\", got " +
                                                        quote(duration->as_string())});
            }
            if (duration != nullptr && duration->is_number() && duration->as_double() < 0.0) {
                errors.push_back({at + "/duration", "expected seconds, at least 0"});
            }
            const bool instant =
                duration == nullptr || (duration->is_number() && duration->as_double() == 0.0);
            if (instant) {
                for (const char* key : {"tags", "period", "stacking", "max_stacks"}) {
                    if (def.find(key) != nullptr) {
                        errors.push_back(
                            {at + "/" + key, "an instant effect has no " + std::string(key) +
                                                 "; give it a duration or \"infinite\""});
                    }
                }
            }
            if (const json::Value* modifiers = def.find("modifiers"); modifiers != nullptr) {
                for (std::size_t i = 0; i < modifiers->as_array().size(); ++i) {
                    const json::Value& modifier = modifiers->as_array()[i];
                    const std::string where = at + "/modifiers/" + std::to_string(i);
                    attribute(*modifier.find("attribute"), where + "/attribute");
                    if (modifier_op(modifier).empty()) {
                        errors.push_back(
                            {where, R"(give one of "add", "multiply" and "override")"});
                    }
                    if (const json::Value* by = modifier.find("by"); by != nullptr) {
                        attribute(*by->find("attribute"), where + "/by/attribute");
                    }
                }
            }
        }
    }
    if (abilities != nullptr) {
        for (const auto& [name, def] : abilities->as_object()) {
            const std::string at = "/abilities/" + name;
            if (const json::Value* cost = def.find("cost"); cost != nullptr) {
                for (const auto& [key, value] : cost->as_object()) {
                    std::string where = at;
                    where += "/cost/";
                    where += key;
                    attribute(json::Value(key), where);
                }
            }
            effect_list(def, "effects", at);
            effect_list(def, "self_effects", at);
            const json::Value* target = def.find("target");
            const bool other = target != nullptr && target->as_string() == "other";
            if (!other) {
                for (const char* key : {"range", "target_needs", "target_blocked_by"}) {
                    if (def.find(key) != nullptr) {
                        errors.push_back({at + "/" + key, "only an ability whose target is "
                                                          "\"other\" has " +
                                                              std::string(key)});
                    }
                }
            }
        }
    }
    return errors;
}

Result<AbilitySet> parse_abilities(const json::Value& doc) {
    if (const auto errors = validate_abilities(doc); !errors.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          errors.front().path + ": " + errors.front().message);
    }
    AbilitySet out;
    if (const json::Value* attributes = doc.find("attributes"); attributes != nullptr) {
        for (const auto& [name, spec] : attributes->as_object()) {
            AttributeDef def;
            def.base = number_of(spec, "base", 0.0F);
            if (const json::Value* least = spec.find("min"); least != nullptr) {
                if (least->is_string()) {
                    def.min_attribute = least->as_string();
                } else {
                    def.min = static_cast<float>(least->as_double());
                }
            }
            if (const json::Value* most = spec.find("max"); most != nullptr) {
                if (most->is_string()) {
                    def.max_attribute = most->as_string();
                } else {
                    def.max = static_cast<float>(most->as_double());
                }
            }
            def.empty_tag = text_of(spec, "empty_tag");
            def.doc = text_of(spec, "doc");
            out.attributes.emplace(name, std::move(def));
        }
    }
    if (const json::Value* effects = doc.find("effects"); effects != nullptr) {
        for (const auto& [name, spec] : effects->as_object()) {
            EffectDef def;
            if (const json::Value* duration = spec.find("duration"); duration != nullptr) {
                def.duration =
                    duration->is_string() ? -1.0F : static_cast<float>(duration->as_double());
            }
            def.period = number_of(spec, "period", 0.0F);
            if (const json::Value* modifiers = spec.find("modifiers"); modifiers != nullptr) {
                for (const json::Value& item : modifiers->as_array()) {
                    Modifier modifier;
                    modifier.attribute = item.find("attribute")->as_string();
                    const std::string op = modifier_op(item);
                    modifier.op = Modifier::Op::Override;
                    if (op == "add") {
                        modifier.op = Modifier::Op::Add;
                    } else if (op == "multiply") {
                        modifier.op = Modifier::Op::Multiply;
                    }
                    modifier.magnitude.value = number_of(item, op, 0.0F);
                    if (const json::Value* by = item.find("by"); by != nullptr) {
                        modifier.magnitude.attribute = by->find("attribute")->as_string();
                        modifier.magnitude.of_source = text_of(*by, "of") != "target";
                        modifier.magnitude.scale = number_of(*by, "scale", 1.0F);
                    }
                    def.modifiers.push_back(std::move(modifier));
                }
            }
            def.tags = strings_of(spec, "tags");
            def.needs = strings_of(spec, "needs");
            def.blocked_by = strings_of(spec, "blocked_by");
            def.removes = strings_of(spec, "removes");
            const std::string stacking = text_of(spec, "stacking");
            if (stacking == "stack") {
                def.stacking = EffectDef::Stacking::Stack;
            } else if (stacking == "separate") {
                def.stacking = EffectDef::Stacking::Separate;
            }
            if (const json::Value* most = spec.find("max_stacks"); most != nullptr) {
                def.max_stacks = static_cast<int>(most->as_int());
            }
            def.doc = text_of(spec, "doc");
            out.effects.emplace(name, std::move(def));
        }
    }
    if (const json::Value* abilities = doc.find("abilities"); abilities != nullptr) {
        for (const auto& [name, spec] : abilities->as_object()) {
            AbilityDef def;
            if (const json::Value* cost = spec.find("cost"); cost != nullptr) {
                for (const auto& [key, value] : cost->as_object()) {
                    def.cost[key] = static_cast<float>(value.as_double());
                }
            }
            def.cooldown = number_of(spec, "cooldown", 0.0F);
            def.target = text_of(spec, "target") == "other" ? AbilityDef::Target::Other
                                                            : AbilityDef::Target::Self;
            def.range = number_of(spec, "range", 0.0F);
            def.effects = strings_of(spec, "effects");
            def.self_effects = strings_of(spec, "self_effects");
            def.needs = strings_of(spec, "needs");
            def.blocked_by = strings_of(spec, "blocked_by");
            def.target_needs = strings_of(spec, "target_needs");
            def.target_blocked_by = strings_of(spec, "target_blocked_by");
            def.doc = text_of(spec, "doc");
            out.abilities.emplace(name, std::move(def));
        }
    }
    return out;
}

bool has_tag(const std::vector<std::string>& tags, std::string_view tag) {
    return std::ranges::any_of(tags, [tag](const std::string& owned) {
        return owned == tag ||
               (owned.size() > tag.size() && owned.starts_with(tag) && owned[tag.size()] == '.');
    });
}

Result<AbilityOutcome> activate_ability(world::World& world, entt::entity user,
                                        std::string_view ability, entt::entity target) {
    return run_ability(world, user, ability, target, true);
}

Result<AbilityOutcome> check_ability(world::World& world, entt::entity user,
                                     std::string_view ability, entt::entity target) {
    return run_ability(world, user, ability, target, false);
}

Result<AbilityOutcome> apply_effect(world::World& world, entt::entity target,
                                    std::string_view effect, entt::entity source,
                                    std::string_view set) {
    Runner runner(world);
    auto own = loaded(world, runner, target, "the target");
    if (!own) {
        return own.error();
    }
    world::AbilitySystem& system = *own.value().system;
    const std::string path = set.empty() || set == system.set ? "" : std::string(set);
    std::shared_ptr<const AbilitySet> from = own.value().set;
    if (!path.empty()) {
        auto other = runner.set(path);
        if (!other) {
            return other.error();
        }
        from = other.value();
    }
    const auto found = from->effects.find(effect);
    if (found == from->effects.end()) {
        return make_error(ErrorCode::NotFound, (path.empty() ? system.set : path) +
                                                   " has no effect " + quote(effect) +
                                                   did_you_mean(effect, keys_of(from->effects)));
    }
    AbilityOutcome out;
    if (!system.enabled) {
        out.reason = "its AbilitySystem is disabled";
        return out;
    }
    out.reason = runner.apply(target, system, *own.value().set, path, *from, std::string(effect),
                              found->second, source);
    out.done = out.reason.empty();
    if (out.done) {
        out.applied.emplace_back(effect);
    }
    return out;
}

int remove_effects(world::World& world, entt::entity target, std::string_view effect,
                   std::string_view tag) {
    Runner runner(world);
    auto own = loaded(world, runner, target, "the target");
    if (!own) {
        return 0;
    }
    return runner.remove(target, *own.value().system, *own.value().set, effect, tag, "removed");
}

std::optional<float> attribute(const world::World& world, entt::entity entity,
                               std::string_view name) {
    const world::AbilitySystem* system = system_of(world, entity);
    if (system == nullptr) {
        return std::nullopt;
    }
    const auto found = system->attributes.find(std::string(name));
    if (found == system->attributes.end()) {
        return std::nullopt;
    }
    return found->second;
}

std::optional<float> attribute_share(world::World& world, entt::entity entity,
                                     std::string_view name) {
    world::AbilitySystem* system = system_of(world, entity);
    if (system == nullptr) {
        return std::nullopt;
    }
    Runner runner(world);
    auto set = runner.set(system->set);
    if (!set) {
        return std::nullopt;
    }
    const auto def = set.value()->attributes.find(name);
    if (def == set.value()->attributes.end()) {
        return std::nullopt;
    }
    if (system->attributes.empty()) {
        runner.refresh(entity, *system, *set.value());
    }
    std::optional<float> most = def->second.max;
    if (!def->second.max_attribute.empty()) {
        most = value_of(*system, *set.value(), def->second.max_attribute);
    }
    if (!most || *most <= 0.0F) {
        return std::nullopt;
    }
    return std::clamp(value_of(*system, *set.value(), std::string(name)) / *most, 0.0F, 1.0F);
}

Result<void> set_attribute(world::World& world, entt::entity entity, std::string_view name,
                           float base) {
    Runner runner(world);
    auto own = loaded(world, runner, entity, "the entity");
    if (!own) {
        return own.error();
    }
    world::AbilitySystem& system = *own.value().system;
    const AbilitySet& set = *own.value().set;
    const auto def = set.attributes.find(name);
    if (def == set.attributes.end()) {
        return make_error(ErrorCode::NotFound, system.set + " has no attribute " + quote(name) +
                                                   did_you_mean(name, keys_of(set.attributes)));
    }
    system.base[std::string(name)] = bounded(def->second, base, system.attributes);
    runner.refresh(entity, system, set);
    return {};
}

Result<std::shared_ptr<const AbilitySet>> load_ability_set(world::World& world,
                                                           std::string_view path) {
    if (path.empty()) {
        return make_error(ErrorCode::InvalidArgument, "its set names no .abilities.json file");
    }
    if (!path.ends_with(kAbilitiesSuffix)) {
        return make_error(ErrorCode::InvalidArgument,
                          quote(path) + " is not a .abilities.json file");
    }
    const auto* holder = world.ecs().ctx().find<AbilityAssets>();
    if (holder == nullptr || holder->assets == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "the world has no abilities system");
    }
    auto loaded = holder->assets->load<AbilitySet>(path);
    if (!loaded) {
        return make_error(loaded.error().code, std::string(path) + ": " + loaded.error().message);
    }
    return loaded.value().share();
}

void install_abilities(world::World& world, asset::Assets& assets) {
    assets.add_type<AbilitySet>(
        "abilities", {std::string(kAbilitiesSuffix)},
        [](std::string_view text, std::string_view /*path*/) -> Result<AbilitySet> {
            auto doc = json::parse(text);
            if (!doc) {
                return doc.error();
            }
            return parse_abilities(doc.value());
        });
    world.ecs().ctx().insert_or_assign(AbilityAssets{&assets});
    world.add_system(
        "abilities",
        [](world::World& w, double tick_seconds) {
            std::vector<entt::entity> owners;
            for (const entt::entity entity : w.ecs().view<world::AbilitySystem>()) {
                owners.push_back(entity);
            }
            // In the order entities were made, so every run goes the same way.
            std::ranges::reverse(owners);
            Runner runner(w);
            for (const entt::entity entity : owners) {
                auto& system = w.ecs().get<world::AbilitySystem>(entity);
                auto set = runner.set(system.set);
                if (!set) {
                    system.invalid = set.error().message;
                    continue;
                }
                system.invalid.clear();
                if (!system.enabled) {
                    runner.refresh(entity, system, *set.value());
                    continue;
                }
                runner.tick(entity, system, *set.value(), static_cast<float>(tick_seconds));
            }
        },
        {.doc = "Ticks each AbilitySystem's effects and cooldowns: effects with a duration run "
                "out, periodic ones change base values each period, and attributes and tags are "
                "worked out again.",
         .priority = 961});
}

} // namespace slash::npc
