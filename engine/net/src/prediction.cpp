
#include "properties.hpp"
#include "sys_command.hpp"

#include "slash/core/log.hpp"
#include "slash/net/multiplayer.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <entt/entity/registry.hpp>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace slash::net {

namespace {

constexpr std::size_t kResent = 4;
constexpr std::size_t kSnapshots = 64;
constexpr double kUnlike = 1e30;
constexpr double kDefaultTick = 1.0 / 60.0;

json::Value state_of(const world::World& world, entt::entity entity,
                     const std::vector<std::string>& paths) {
    json::Value out = json::Object{};
    for (const std::string& path : paths) {
        if (auto value = detail::get_property(world, entity, path)) {
            out[path] = std::move(value).value();
        }
    }
    return out;
}

void set_state(world::World& world, entt::entity entity, const json::Value& state) {
    if (!state.is_object()) {
        return;
    }
    for (const auto& [path, value] : state.as_object()) {
        if (auto set = detail::set_property(world, entity, path, value); !set) {
            log::warn("a predicted entity's state doesn't apply",
                      {{"entity", std::string(world.id_of(entity))},
                       {"path", path},
                       {"error", set.error().message}});
        }
    }
}

double difference(const json::Value& a, const json::Value& b) {
    if (a.is_number() && b.is_number()) {
        return std::abs(a.as_double() - b.as_double());
    }
    if (a.is_array() && b.is_array()) {
        const json::Array& left = a.as_array();
        const json::Array& right = b.as_array();
        if (left.size() != right.size()) {
            return kUnlike;
        }
        double most = 0.0;
        for (std::size_t i = 0; i < left.size(); ++i) {
            most = std::max(most, difference(left[i], right[i]));
        }
        return most;
    }
    if (a.is_object() && b.is_object()) {
        double most = 0.0;
        for (const auto& [key, value] : b.as_object()) {
            const json::Value* other = a.find(key);
            if (other == nullptr) {
                return kUnlike;
            }
            most = std::max(most, difference(*other, value));
        }
        return most;
    }
    return a == b ? 0.0 : kUnlike;
}

json::Value blend(const json::Value& a, const json::Value& b, double t) {
    if (a.is_number() && b.is_number()) {
        return a.as_double() + ((b.as_double() - a.as_double()) * t);
    }
    if (a.is_array() && b.is_array() && a.as_array().size() == b.as_array().size()) {
        json::Array out;
        out.reserve(a.as_array().size());
        for (std::size_t i = 0; i < a.as_array().size(); ++i) {
            out.push_back(blend(a.as_array()[i], b.as_array()[i], t));
        }
        return out;
    }
    if (a.is_object() && b.is_object()) {
        json::Value out = json::Object{};
        for (const auto& [key, value] : b.as_object()) {
            const json::Value* other = a.find(key);
            out[key] = other != nullptr ? blend(*other, value, t) : value;
        }
        return out;
    }
    return t < 1.0 ? a : b;
}

struct Place {
    entt::entity entity = entt::null;
    bool flat = false;
    Vec3 position{};
    Vec3 rotation{};
    Vec3 scale{1.0F, 1.0F, 1.0F};
};

std::optional<Place> place_of(const entt::registry& registry, entt::entity entity) {
    if (const auto* t = registry.try_get<world::Transform3D>(entity); t != nullptr) {
        return Place{
            .entity = entity, .position = t->position, .rotation = t->rotation, .scale = t->scale};
    }
    if (const auto* t = registry.try_get<world::Transform2D>(entity); t != nullptr) {
        return Place{.entity = entity,
                     .flat = true,
                     .position = {t->position.x, t->position.y, 0.0F},
                     .rotation = {t->rotation, 0.0F, 0.0F},
                     .scale = {t->scale.x, t->scale.y, 1.0F}};
    }
    return std::nullopt;
}

void put(entt::registry& registry, const Place& place) {
    if (place.flat) {
        if (auto* t = registry.try_get<world::Transform2D>(place.entity); t != nullptr) {
            t->position = {place.position.x, place.position.y};
            t->rotation = static_cast<float>(place.rotation.x);
            t->scale = {place.scale.x, place.scale.y};
        }
    } else if (auto* t = registry.try_get<world::Transform3D>(place.entity); t != nullptr) {
        t->position = place.position;
        t->rotation = place.rotation;
        t->scale = place.scale;
    }
}

}

struct Multiplayer::Prediction {
    struct Ran {
        std::uint32_t number = 0;
        json::Value input;
        json::Value state;
    };
    struct Snapshot {
        double tick = 0.0;
        json::Value state;
    };
    struct Entity {
        std::uint32_t next = 0;
        std::deque<Ran> waiting;
        std::uint32_t acked = 0;
        double newest = -1.0;
        int corrections = 0;
        double error = 0.0;
        std::deque<Snapshot> snapshots;
    };
    struct Frame {
        std::uint64_t tick = 0;
        std::vector<Place> places;
    };

    explicit Prediction(world::World& w) : world(w) {}

    world::World& world;
    std::map<std::string, PredictFunction, std::less<>> functions;
    std::map<std::string, Entity, std::less<>> entities;
    std::map<int, double> seen;
    double view = -1.0;
    double newest = -1.0;
    bool heard = false;
    bool told = false;
    double tick_seconds = kDefaultTick;
    std::deque<Frame> history;

    bool run(entt::entity entity, const world::NetPredict& predict, const json::Value& input) {
        const auto function = functions.find(predict.function);
        if (function == functions.end()) {
            return false;
        }
        function->second(world, entity, input, tick_seconds);
        return true;
    }
};

void Multiplayer::PredictionDeleter::operator()(Prediction* prediction) const {
    delete prediction; // NOLINT(cppcoreguidelines-owning-memory)
}

Multiplayer::Prediction* Multiplayer::make_prediction(world::World& world) {
    return new Prediction(world); // NOLINT(cppcoreguidelines-owning-memory)
}

void Multiplayer::add_prediction(std::string name, PredictFunction function) {
    prediction_->functions.insert_or_assign(std::move(name), std::move(function));
}

bool Multiplayer::has_prediction(std::string_view name) const {
    return prediction_->functions.contains(name);
}

Result<std::uint32_t> Multiplayer::input(std::string_view id, const json::Value& input) {
    Prediction& p = *prediction_;
    world::World& world = p.world;
    const entt::entity entity = world.find(id);
    const auto* predict =
        entity == entt::null ? nullptr : world.ecs().try_get<world::NetPredict>(entity);
    if (predict == nullptr) {
        return make_error(ErrorCode::NotFound,
                          "\"" + std::string(id) + "\" is not an entity with a NetPredict");
    }
    if (!predict->enabled) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(id) + "\"'s NetPredict is disabled");
    }
    if (!p.functions.contains(predict->function)) {
        return make_error(ErrorCode::NotFound,
                          "no prediction function \"" + predict->function +
                              "\" is registered; the game's code adds them with add_prediction");
    }
    const bool server = is_server();
    if (!server && predict->controller != unique_id()) {
        return make_error(ErrorCode::PermissionDenied,
                          "\"" + std::string(id) + "\" is controlled by peer " +
                              std::to_string(predict->controller) + ", not this one");
    }
    Prediction::Entity& known = p.entities[std::string(id)];
    const std::uint32_t number = ++known.next;
    const world::NetPredict settings = *predict;
    p.run(entity, settings, input);
    if (server) {
        known.acked = number;
        return number;
    }
    known.waiting.push_back({.number = number, .input = input, .state = {}});
    while (std::cmp_greater(known.waiting.size(), std::max(settings.history, 1))) {
        known.waiting.pop_front();
    }
    json::Array inputs;
    const std::size_t first = known.waiting.size() > kResent ? known.waiting.size() - kResent : 0;
    for (std::size_t i = first; i < known.waiting.size(); ++i) {
        inputs.emplace_back(json::Array{static_cast<std::int64_t>(known.waiting[i].number),
                                        known.waiting[i].input});
    }
    json::Value packet;
    packet["id"] = std::string(id);
    packet["seen"] = p.view;
    packet["inputs"] = std::move(inputs);
    send_prediction(kTargetPeerServer, kSysPredictInput, json::write(packet, json::Style::Compact));
    p.told = true;
    return number;
}

void Multiplayer::receive_prediction(int from, std::uint8_t command, std::string_view payload) {
    Prediction& p = *prediction_;
    world::World& world = p.world;
    auto parsed = json::parse(payload);
    if (!parsed || !parsed.value().is_object()) {
        log::error("invalid prediction packet", {{"peer", from}});
        return;
    }
    const json::Value& packet = parsed.value();
    if (command == kSysPredictSeen) {
        if (const json::Value* seen = packet.find("seen");
            is_server() && seen != nullptr && seen->is_number()) {
            p.seen[from] = seen->as_double();
        }
        return;
    }
    const json::Value* id = packet.find("id");
    if (id == nullptr || !id->is_string()) {
        log::error("invalid prediction packet", {{"peer", from}});
        return;
    }
    const entt::entity entity = world.find(id->as_string());
    const auto* found =
        entity == entt::null ? nullptr : world.ecs().try_get<world::NetPredict>(entity);
    if (found == nullptr || !found->enabled) {
        return;
    }
    const world::NetPredict predict = *found;
    Prediction::Entity& known = p.entities[id->as_string()];
    if (command == kSysPredictInput) {
        if (!is_server()) {
            return;
        }
        if (predict.controller != from) {
            log::error("inputs for an entity from a peer that doesn't control it",
                       {{"peer", from}, {"entity", id->as_string()}});
            return;
        }
        if (const json::Value* seen = packet.find("seen"); seen != nullptr && seen->is_number()) {
            p.seen[from] = seen->as_double();
        }
        const json::Value* inputs = packet.find("inputs");
        if (inputs == nullptr || !inputs->is_array()) {
            return;
        }
        for (const json::Value& entry : inputs->as_array()) {
            if (!entry.is_array() || entry.as_array().size() != 2 ||
                !entry.as_array()[0].is_number()) {
                continue;
            }
            const auto number = static_cast<std::uint32_t>(entry.as_array()[0].as_int());
            if (number <= known.acked) {
                continue;
            }
            known.acked = number;
            p.run(entity, predict, entry.as_array()[1]);
        }
        return;
    }
    if (from != kTargetPeerServer || is_server()) {
        return;
    }
    const json::Value* tick = packet.find("tick");
    const json::Value* state = packet.find("state");
    if (tick == nullptr || !tick->is_number() || state == nullptr || !state->is_object()) {
        return;
    }
    const double at = tick->as_double();
    if (at <= known.newest) {
        return;
    }
    known.newest = at;
    p.newest = std::max(p.newest, at);
    p.heard = true;
    if (predict.controller != unique_id()) {
        known.snapshots.push_back({.tick = at, .state = *state});
        while (known.snapshots.size() > kSnapshots) {
            known.snapshots.pop_front();
        }
        return;
    }
    const json::Value* ack = packet.find("ack");
    const auto acked = ack != nullptr && ack->is_number()
                           ? static_cast<std::uint32_t>(ack->as_int())
                           : std::uint32_t{0};
    if (acked < known.acked) {
        return;
    }
    known.acked = acked;
    while (!known.waiting.empty() && known.waiting.front().number < acked) {
        known.waiting.pop_front();
    }
    Prediction::Ran* answered = !known.waiting.empty() && known.waiting.front().number == acked
                                    ? &known.waiting.front()
                                    : nullptr;
    double error = kUnlike;
    if (answered != nullptr) {
        error = difference(answered->state, *state);
    } else if (known.waiting.empty()) {
        error = difference(state_of(world, entity, predict.state), *state);
    } else if (acked == 0) {
        return;
    }
    known.error = error >= kUnlike ? -1.0 : error;
    if (error <= static_cast<double>(predict.tolerance)) {
        return;
    }
    set_state(world, entity, *state);
    if (answered != nullptr) {
        answered->state = *state;
    }
    std::int64_t replayed = 0;
    for (Prediction::Ran& ran : known.waiting) {
        if (ran.number > acked) {
            p.run(entity, predict, ran.input);
            ran.state = state_of(world, entity, predict.state);
            ++replayed;
        }
    }
    ++known.corrections;
    json::Value data;
    data["error"] = known.error;
    data["replayed"] = replayed;
    data["ack"] = static_cast<std::int64_t>(acked);
    world.emit("prediction_corrected", id->as_string(), std::move(data));
}

void Multiplayer::update_prediction(double seconds) {
    Prediction& p = *prediction_;
    world::World& world = p.world;
    entt::registry& registry = world.ecs();
    if (seconds > 0.0) {
        p.tick_seconds = seconds;
    }
    std::erase_if(p.entities, [&](const auto& entry) {
        const entt::entity entity = world.find(entry.first);
        return entity == entt::null || !registry.all_of<world::NetPredict>(entity);
    });
    if (is_server()) {
        const auto tick = world.tick();
        if (!peer_ids().empty()) {
            for (const auto [entity, predict] : registry.view<world::NetPredict>().each()) {
                const std::string_view id = world.id_of(entity);
                if (!predict.enabled || id.empty()) {
                    continue;
                }
                json::Value packet;
                packet["id"] = std::string(id);
                packet["tick"] = static_cast<std::int64_t>(tick);
                packet["ack"] = static_cast<std::int64_t>(p.entities[std::string(id)].acked);
                packet["state"] = state_of(world, entity, predict.state);
                send_prediction(kTargetPeerBroadcast, kSysPredictState,
                                json::write(packet, json::Style::Compact));
            }
        }
        double keep = 0.0;
        Prediction::Frame frame{.tick = tick, .places = {}};
        for (const auto [entity, rewind] : registry.view<world::NetRewind>().each()) {
            keep = std::max(keep, static_cast<double>(rewind.seconds));
            if (auto place = place_of(registry, entity)) {
                frame.places.push_back(*place);
            }
        }
        if (!frame.places.empty()) {
            p.history.push_back(std::move(frame));
        }
        const double ticks = std::ceil(keep / p.tick_seconds);
        while (!p.history.empty() && static_cast<double>(tick - p.history.front().tick) > ticks) {
            p.history.pop_front();
        }
        return;
    }
    for (const auto [entity, predict] : registry.view<world::NetPredict>().each()) {
        if (!predict.enabled || predict.controller != unique_id()) {
            continue;
        }
        const auto known = p.entities.find(world.id_of(entity));
        if (known == p.entities.end()) {
            continue;
        }
        for (Prediction::Ran& ran : known->second.waiting) {
            if (ran.state.is_null()) {
                ran.state = state_of(world, entity, predict.state);
            }
        }
    }
    if (p.newest < 0.0) {
        return;
    }
    double delay = 0.0;
    for (const auto [entity, predict] : registry.view<world::NetPredict>().each()) {
        if (predict.enabled && predict.controller != unique_id()) {
            delay = std::max(delay, static_cast<double>(predict.interpolation));
        }
    }
    const double mark = p.newest - (delay / p.tick_seconds);
    if (p.view < 0.0 || std::abs(mark - p.view) > std::max(4.0, 2.0 * delay / p.tick_seconds)) {
        p.view = mark;
    } else {
        p.view += 1.0;
        p.view += (mark - p.view) * 0.1;
    }
    p.view = std::min(p.view, p.newest);
    for (const auto [entity, predict] : registry.view<world::NetPredict>().each()) {
        if (!predict.enabled || predict.controller == unique_id()) {
            continue;
        }
        const auto known = p.entities.find(world.id_of(entity));
        if (known == p.entities.end() || known->second.snapshots.empty()) {
            continue;
        }
        const std::deque<Prediction::Snapshot>& snapshots = known->second.snapshots;
        const double at =
            predict.interpolation > 0.0F ? p.view : snapshots.back().tick;
        const Prediction::Snapshot* before = &snapshots.front();
        const Prediction::Snapshot* after = nullptr;
        for (const Prediction::Snapshot& snapshot : snapshots) {
            if (snapshot.tick <= at) {
                before = &snapshot;
            } else {
                after = &snapshot;
                break;
            }
        }
        if (after == nullptr || before->tick >= at) {
            set_state(world, entity, before->state);
            continue;
        }
        const double t = (at - before->tick) / (after->tick - before->tick);
        set_state(world, entity, blend(before->state, after->state, t));
    }
    if (p.heard && !p.told) {
        json::Value packet;
        packet["seen"] = p.view;
        send_prediction(kTargetPeerServer, kSysPredictSeen,
                        json::write(packet, json::Style::Compact));
    }
    p.heard = false;
    p.told = false;
}

std::vector<PredictionStatus> Multiplayer::predictions() const {
    const Prediction& p = *prediction_;
    const world::World& world = p.world;
    std::vector<PredictionStatus> out;
    for (const auto [entity, predict] : world.ecs().view<world::NetPredict>().each()) {
        const std::string_view id = world.id_of(entity);
        if (id.empty()) {
            continue;
        }
        PredictionStatus status{.entity = std::string(id), .controller = predict.controller};
        if (const auto known = p.entities.find(id); known != p.entities.end()) {
            status.pending = static_cast<int>(
                std::ranges::count_if(known->second.waiting, [&](const Prediction::Ran& ran) {
                    return ran.number > known->second.acked;
                }));
            status.acked = known->second.acked;
            status.corrections = known->second.corrections;
            status.error = known->second.error;
            status.server_tick = known->second.newest;
            if (predict.controller != unique_id() && !is_server() && p.view >= 0.0 &&
                predict.interpolation > 0.0F) {
                status.server_tick = p.view;
            }
        }
        out.push_back(std::move(status));
    }
    std::ranges::sort(out, {}, &PredictionStatus::entity);
    return out;
}

double Multiplayer::view_tick(int peer) const {
    const Prediction& p = *prediction_;
    if (is_server()) {
        if (const auto seen = p.seen.find(peer); seen != p.seen.end() && seen->second >= 0.0) {
            return seen->second;
        }
        return static_cast<double>(p.world.tick());
    }
    return p.view >= 0.0 ? p.view : p.newest;
}

double Multiplayer::rewind(double tick, const std::function<void()>& check) {
    Prediction& p = *prediction_;
    if (p.history.empty()) {
        check();
        return tick;
    }
    tick = std::clamp(tick, static_cast<double>(p.history.front().tick),
                      static_cast<double>(p.history.back().tick));
    const Prediction::Frame* before = &p.history.front();
    const Prediction::Frame* after = before;
    for (const Prediction::Frame& frame : p.history) {
        if (static_cast<double>(frame.tick) <= tick) {
            before = &frame;
            after = &frame;
        } else {
            after = &frame;
            break;
        }
    }
    const double t = after->tick == before->tick
                         ? 0.0
                         : (tick - static_cast<double>(before->tick)) /
                               static_cast<double>(after->tick - before->tick);
    entt::registry& registry = p.world.ecs();
    std::vector<Place> now;
    now.reserve(before->places.size());
    for (const Place& then : before->places) {
        if (!registry.valid(then.entity)) {
            continue;
        }
        auto current = place_of(registry, then.entity);
        if (!current) {
            continue;
        }
        now.push_back(*current);
        Place shown = then;
        const auto next = std::ranges::find(after->places, then.entity, &Place::entity);
        if (next != after->places.end() && t > 0.0) {
            const auto share = static_cast<real_t>(t);
            shown.position = then.position + ((next->position - then.position) * share);
        }
        put(registry, shown);
    }
    check();
    for (const Place& place : now) {
        put(registry, place);
    }
    return tick;
}

void Multiplayer::reset_prediction() {
    Prediction& p = *prediction_;
    p.entities.clear();
    p.seen.clear();
    p.view = -1.0;
    p.newest = -1.0;
    p.heard = false;
    p.told = false;
}

}
