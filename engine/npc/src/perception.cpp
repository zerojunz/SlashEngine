#include "slash/npc/perception.hpp"

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace slash::npc {

namespace {

constexpr std::string_view kSight = "sight";
constexpr std::string_view kHearing = "hearing";

// The noises made since the perception system last ran, in the order they were made.
struct Noises {
    std::vector<Noise> pending;
};

Noises& noises(world::World& world) {
    auto& context = world.ecs().ctx();
    if (!context.contains<Noises>()) {
        context.emplace<Noises>();
    }
    return context.get<Noises>();
}

real_t length(Vec3 v) {
    return std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
}

real_t dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

// Where an entity is and which way it faces: 3D's -z, 2D's +x, turned with it.
struct Place {
    Vec3 at;
    Vec3 forward;
    bool flat = false; // in 2D
};

class Places {
public:
    explicit Places(const world::World& world) : world_(world) {}

    std::optional<Place> of(entt::entity entity) {
        if (world_.ecs().all_of<world::Transform3D>(entity)) {
            const world::Affine3D global = tree3d().global(entity);
            Vec3 forward = global.basis({0.0F, 0.0F, -1.0F});
            const real_t size = length(forward);
            if (size > static_cast<real_t>(1e-6)) {
                forward = forward * (static_cast<real_t>(1) / size);
            }
            return Place{.at = global.origin, .forward = forward};
        }
        if (world_.ecs().all_of<world::Transform2D>(entity)) {
            const world::Transform2D global = tree2d().global(entity);
            const slash::Vec2f turn = slash::cos_sin(static_cast<float>(global.rotation));
            return Place{.at = {global.position.x, global.position.y, 0.0F},
                         .forward = {turn.x, turn.y, 0.0F},
                         .flat = true};
        }
        return std::nullopt;
    }

private:
    world::Tree3D& tree3d() {
        if (!three_d_) {
            three_d_.emplace(world_);
        }
        return *three_d_;
    }
    world::Tree2D& tree2d() {
        if (!two_d_) {
            two_d_.emplace(world_);
        }
        return *two_d_;
    }

    const world::World& world_;
    std::optional<world::Tree3D> three_d_;
    std::optional<world::Tree2D> two_d_;
};

// A PerceptionSource where perceivers look at it.
struct Source {
    entt::entity entity = entt::null;
    std::string group;
    Vec3 point;
    bool flat = false;
};

bool notices(const world::Perceiver& perceiver, std::string_view group) {
    return perceiver.groups.empty() ||
           std::ranges::find(perceiver.groups, group) != perceiver.groups.end();
}

std::vector<entt::entity> sorted(std::vector<entt::entity> entities) {
    std::ranges::sort(entities, {}, [](entt::entity e) { return entt::to_integral(e); });
    return entities;
}

json::Value point_json(Vec3 p, bool flat) {
    json::Array out{json::Value(static_cast<double>(p.x)), json::Value(static_cast<double>(p.y))};
    if (!flat) {
        out.emplace_back(static_cast<double>(p.z));
    }
    return out;
}

// Whether nothing physical is between the eye and the point, but the two entities.
bool clear_between(world::World& world, const Place& eye, Vec3 point, entt::entity perceiver,
                   entt::entity source) {
    if (eye.flat) {
        physics2d::QueryFilter filter;
        filter.exclude = {perceiver, source};
        return !physics2d::raycast(world, {eye.at.x, eye.at.y}, {point.x, point.y}, filter)
                    .has_value();
    }
    physics3d::QueryFilter filter;
    filter.exclude = {perceiver, source};
    return !physics3d::raycast(world, eye.at, point, filter).has_value();
}

// One perceiver's tick: what it sees and hears, its known list brought up to date, its events.
void perceive(world::World& world, entt::entity entity, world::Perceiver& perceiver,
              const Place& place, std::span<const Source> sources, std::span<const Noise> heard,
              float seconds) {
    const std::string_view id = world.id_of(entity);
    // What it saw last tick, before anything ages.
    std::vector<bool> was_seen(perceiver.known.size());
    for (std::size_t i = 0; i < perceiver.known.size(); ++i) {
        const world::Perceived& known = perceiver.known[i];
        was_seen[i] = known.sense == kSight && known.age == 0.0F;
    }
    for (world::Perceived& known : perceiver.known) {
        known.age += seconds;
    }
    const auto find = [&](entt::entity what, std::string_view sense) -> std::ptrdiff_t {
        for (std::size_t i = 0; i < perceiver.known.size(); ++i) {
            if (perceiver.known[i].entity == what && perceiver.known[i].sense == sense) {
                return static_cast<std::ptrdiff_t>(i);
            }
        }
        return -1;
    };

    const Vec3 eye = place.flat
                         ? place.at
                         : place.at + Vec3{0.0F, static_cast<real_t>(perceiver.eye_height), 0.0F};
    const Place eyes{.at = eye, .forward = place.forward, .flat = place.flat};
    const real_t cos_angle =
        slash::cos_sin(perceiver.sight_angle * std::numbers::pi_v<float> / 180.0F).x;
    for (const Source& source : sources) {
        if (source.entity == entity || source.flat != place.flat ||
            !notices(perceiver, source.group)) {
            continue;
        }
        const std::ptrdiff_t at = find(source.entity, kSight);
        const bool seeing = at >= 0 && was_seen[static_cast<std::size_t>(at)];
        const Vec3 way = source.point - eye;
        const real_t distance = length(way);
        const auto reach = static_cast<real_t>(
            seeing ? std::max(perceiver.lose_sight_radius, perceiver.sight_radius)
                   : perceiver.sight_radius);
        if (distance > reach) {
            continue;
        }
        if (perceiver.sight_angle < 180.0F && distance > static_cast<real_t>(1e-4) &&
            dot(way, place.forward) < cos_angle * distance) {
            continue;
        }
        if (perceiver.line_of_sight &&
            !clear_between(world, eyes, source.point, entity, source.entity)) {
            continue;
        }
        if (at >= 0) {
            world::Perceived& known = perceiver.known[static_cast<std::size_t>(at)];
            known.age = 0.0F;
            known.position = source.point;
            known.group = source.group;
        } else {
            perceiver.known.push_back({.entity = source.entity,
                                       .sense = std::string(kSight),
                                       .group = source.group,
                                       .position = source.point});
        }
        if (!seeing) {
            json::Value data;
            data["source"] = std::string(world.id_of(source.entity));
            data["group"] = source.group;
            world.emit("perception_seen", id, std::move(data));
        }
    }
    // What it saw last tick and doesn't now.
    for (std::size_t i = 0; i < was_seen.size(); ++i) {
        const world::Perceived& known = perceiver.known[i];
        if (was_seen[i] && known.age > 0.0F) {
            json::Value data;
            data["source"] =
                world.valid(known.entity) ? std::string(world.id_of(known.entity)) : std::string();
            data["group"] = known.group;
            world.emit("perception_lost", id, std::move(data));
        }
    }

    for (const Noise& noise : heard) {
        if (noise.maker == entity || noise.flat != place.flat || !notices(perceiver, noise.group)) {
            continue;
        }
        const real_t distance = length(noise.position - place.at);
        if (distance > static_cast<real_t>(perceiver.hearing_range * noise.loudness)) {
            continue;
        }
        const std::ptrdiff_t at = noise.maker == entt::null ? -1 : find(noise.maker, kHearing);
        world::Perceived entry{.entity = noise.maker,
                               .sense = std::string(kHearing),
                               .group = noise.group,
                               .position = noise.position,
                               .strength = noise.loudness};
        if (at >= 0) {
            perceiver.known[static_cast<std::size_t>(at)] = std::move(entry);
        } else {
            perceiver.known.push_back(std::move(entry));
        }
        json::Value data;
        data["source"] = noise.maker == entt::null
                             ? json::Value()
                             : json::Value(std::string(world.id_of(noise.maker)));
        data["group"] = noise.group;
        data["position"] = point_json(noise.position, noise.flat);
        data["loudness"] = static_cast<double>(noise.loudness);
        world.emit("perception_heard", id, std::move(data));
    }

    // Forgets what is past its memory, and keeps the most recent first.
    std::erase_if(perceiver.known, [&](const world::Perceived& known) {
        return known.age > perceiver.memory ||
               (known.entity != entt::null && !world.valid(known.entity));
    });
    std::ranges::stable_sort(perceiver.known, {}, &world::Perceived::age);
}

void step(world::World& world, double tick_seconds) {
    std::vector<Noise> heard = std::move(noises(world).pending);
    noises(world).pending.clear();
    Places places(world);
    std::vector<entt::entity> made;
    for (const entt::entity entity : world.ecs().view<world::PerceptionSource>()) {
        made.push_back(entity);
    }
    std::vector<Source> sources;
    for (const entt::entity entity : sorted(std::move(made))) {
        const auto& source = world.ecs().get<world::PerceptionSource>(entity);
        if (!source.visible) {
            continue;
        }
        const std::optional<Place> place = places.of(entity);
        if (!place) {
            continue;
        }
        const Vec3 point = place->flat
                               ? place->at
                               : place->at + Vec3{0.0F, static_cast<real_t>(source.height), 0.0F};
        sources.push_back(
            {.entity = entity, .group = source.group, .point = point, .flat = place->flat});
    }
    for (Noise& noise : heard) {
        if (noise.group.empty() && noise.maker != entt::null && world.valid(noise.maker)) {
            if (const auto* source = world.ecs().try_get<world::PerceptionSource>(noise.maker);
                source != nullptr) {
                noise.group = source->group;
            }
        }
    }
    std::vector<entt::entity> perceivers;
    for (const entt::entity entity : world.ecs().view<world::Perceiver>()) {
        perceivers.push_back(entity);
    }
    for (const entt::entity entity : sorted(std::move(perceivers))) {
        auto& perceiver = world.ecs().get<world::Perceiver>(entity);
        if (!perceiver.enabled) {
            continue;
        }
        const std::optional<Place> place = places.of(entity);
        if (!place) {
            continue;
        }
        perceive(world, entity, perceiver, *place, sources, heard,
                 static_cast<float>(tick_seconds));
    }
}

} // namespace

void make_noise(world::World& world, const Noise& noise) {
    noises(world).pending.push_back(noise);
}

std::vector<Noise> pending_noises(world::World& world) {
    return noises(world).pending;
}

void install_perception(world::World& world) {
    noises(world);
    world.add_reset([](world::World& w) { noises(w).pending.clear(); });
    world.add_system("perception", step,
                     {.doc = "Has each Perceiver see the PerceptionSources in its sight and hear "
                             "the noises made near enough, and remember them for a while.",
                      .priority = 962});
}

SightCheck check_sight(world::World& world, entt::entity perceiver, entt::entity target) {
    SightCheck out;
    const auto* senses = world.ecs().try_get<world::Perceiver>(perceiver);
    if (senses == nullptr) {
        out.reason = "no Perceiver";
        return out;
    }
    const auto* source = world.ecs().try_get<world::PerceptionSource>(target);
    if (source == nullptr) {
        out.reason = "not a PerceptionSource";
        return out;
    }
    Places places(world);
    const std::optional<Place> from = places.of(perceiver);
    const std::optional<Place> to = places.of(target);
    if (!from || !to) {
        out.reason = "no place";
        return out;
    }
    if (from->flat != to->flat) {
        out.reason = "not in the same 2D or 3D world";
        return out;
    }
    const Vec3 eye = from->flat
                         ? from->at
                         : from->at + Vec3{0.0F, static_cast<real_t>(senses->eye_height), 0.0F};
    const Vec3 point =
        to->flat ? to->at : to->at + Vec3{0.0F, static_cast<real_t>(source->height), 0.0F};
    const Vec3 way = point - eye;
    out.distance = length(way);
    if (out.distance > static_cast<real_t>(1e-4)) {
        const auto cosine = static_cast<float>(dot(way, from->forward) / out.distance);
        out.angle = std::acos(std::clamp(cosine, -1.0F, 1.0F)) * 180.0F / std::numbers::pi_v<float>;
    }
    // Whether it sees it now: kept in sight out to lose_sight_radius.
    const world::Perceived* known = nullptr;
    for (const world::Perceived& k : senses->known) {
        if (k.entity == target && k.sense == kSight) {
            known = &k;
        }
    }
    const bool seeing = known != nullptr && known->age == 0.0F;
    const auto reach = static_cast<real_t>(
        seeing ? std::max(senses->lose_sight_radius, senses->sight_radius) : senses->sight_radius);
    if (!source->visible) {
        out.reason = "not visible";
    } else if (!notices(*senses, source->group)) {
        out.reason = "group not noticed";
    } else if (out.distance > reach) {
        out.reason = "too far";
    } else if (senses->sight_angle < 180.0F && out.angle > senses->sight_angle) {
        out.reason = "outside its sight angle";
    } else if (senses->line_of_sight) {
        if (from->flat) {
            physics2d::QueryFilter filter;
            filter.exclude = {perceiver, target};
            if (auto hit = physics2d::raycast(world, {eye.x, eye.y}, {point.x, point.y}, filter)) {
                out.reason = "blocked";
                out.blocker = hit->entity;
            }
        } else {
            physics3d::QueryFilter filter;
            filter.exclude = {perceiver, target};
            if (auto hit = physics3d::raycast(world, eye, point, filter)) {
                out.reason = "blocked";
                out.blocker = hit->entity;
            }
        }
    }
    out.sees = out.reason.empty();
    return out;
}

const world::Perceived* latest(const world::Perceiver& perceiver, std::string_view sense) {
    for (const world::Perceived& known : perceiver.known) {
        if (known.sense == sense) {
            return &known;
        }
    }
    return nullptr;
}

} // namespace slash::npc
