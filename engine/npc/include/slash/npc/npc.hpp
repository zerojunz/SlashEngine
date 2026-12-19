#pragma once


#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::npc {

inline constexpr std::string_view kBrainSuffix = ".npc.json";
inline constexpr std::string_view kStoryPrefix = "story.";
inline constexpr std::string_view kSeenTarget = "$seen";
inline constexpr std::string_view kHeardTarget = "$heard";
inline constexpr std::size_t kNoFact = std::numeric_limits<std::size_t>::max();

enum class Compare : std::uint8_t { Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual };

struct Condition {
    std::size_t fact = 0;
    Compare compare = Compare::Equal;
    int value = 0;

    friend bool operator==(const Condition&, const Condition&) = default;
};

struct Effect {
    std::size_t fact = 0;
    bool add = false;
    int value = 0;

    friend bool operator==(const Effect&, const Effect&) = default;
};

struct Behavior {
    enum class Kind : std::uint8_t {
        None,
        Wait,
        GoTo,
        Emit,
        FollowRoute,
    };
    Kind kind = Kind::None;
    double seconds = 0.0;
    std::string target;
    std::string event;
    float speed = 0.0F;

    friend bool operator==(const Behavior&, const Behavior&) = default;
};

struct Action {
    std::string name;
    float cost = 1.0F;
    std::vector<Condition> needs;
    std::vector<Effect> effects;
    Behavior behavior;

    friend bool operator==(const Action&, const Action&) = default;
};

struct Goal {
    std::string name;
    float priority = 0.0F;
    std::vector<Condition> when;
    std::vector<Condition> want;

    friend bool operator==(const Goal&, const Goal&) = default;
};

struct RoutePoint {
    std::string target;
    std::optional<Vec3> place;

    friend bool operator==(const RoutePoint&, const RoutePoint&) = default;
};

struct Route {
    std::string name;
    std::vector<RoutePoint> points;
    bool closed = false;

    friend bool operator==(const Route&, const Route&) = default;
};

struct Brain {
    std::vector<std::string> facts;
    std::vector<int> defaults;
    std::vector<std::size_t> traits;
    std::vector<std::size_t> story;
    std::size_t hour = kNoFact;
    std::size_t day = kNoFact;
    std::vector<Route> routes;
    std::vector<Goal> goals;
    std::vector<std::size_t> priorities;
    std::vector<Action> actions;
    int search_limit = 2048;

    [[nodiscard]] std::size_t fact(std::string_view name) const;
    [[nodiscard]] const Goal* goal(std::string_view name) const;
    [[nodiscard]] const Route* route(std::string_view name) const;
    [[nodiscard]] bool world_fact(std::size_t index) const;

    friend bool operator==(const Brain&, const Brain&) = default;
};

[[nodiscard]] json::Value brain_schema();
[[nodiscard]] Result<json::Value> resolve_brain(const json::Value& doc,
                                                const world::FileReader& reader);
[[nodiscard]] std::vector<json::ValidationError>
validate_brain(const json::Value& doc, const world::FileReader& reader = {});
[[nodiscard]] Result<Brain> parse_brain(const json::Value& source,
                                        const world::FileReader& reader = {});
[[nodiscard]] std::vector<json::ValidationError> check_brain(const Brain& brain);

[[nodiscard]] bool holds(std::span<const Condition> conditions, std::span<const int> facts);
void apply_effects(std::span<const Effect> effects, std::vector<int>& facts);

struct Plan {
    bool found = false;
    std::vector<std::size_t> actions;
    float cost = 0.0F;
    std::size_t searched = 0;
};
[[nodiscard]] Plan plan(const Brain& brain, std::span<const int> facts, const Goal& goal);

struct Choice {
    const Goal* goal = nullptr;
    Plan plan;
};
[[nodiscard]] Choice choose(const Brain& brain, std::span<const int> facts);

void add_asset_types(asset::Assets& assets);

struct Settings {
    double day_seconds = 0.0;
    double start_hour = 6.0;

    friend bool operator==(const Settings&, const Settings&) = default;
};
[[nodiscard]] json::Value settings_schema();
[[nodiscard]] Settings parse_settings(const json::Value& value);
void set_settings(world::World& world, const Settings& settings);

struct Clock {
    int day = 0;
    int hour = 0;
    int minute = 0;
};
[[nodiscard]] Clock clock(const world::World& world);

void install(world::World& world, asset::Assets& assets, const Settings& settings = {});

[[nodiscard]] std::vector<int> facts_of(world::World& world, entt::entity entity);
[[nodiscard]] std::shared_ptr<const Brain> brain_of(world::World& world, entt::entity entity,
                                                    std::string* error = nullptr);
bool set_fact(world::World& world, entt::entity entity, std::string_view fact, int value);

[[nodiscard]] std::vector<json::ValidationError> check_scene(const json::Value& as_written,
                                                             const world::FileReader& reader);

}
