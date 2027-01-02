#include "slash/world/world.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/profile.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/persistent_tree.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <iterator>
#include <utility>

namespace slash::world {

namespace detail {

struct SystemRun {
    struct Action {
        Event event;
        std::function<void(World&)> call;
    };
    std::vector<Action> actions;
};

}

namespace {

struct PooledIdle {};

std::size_t set_bytes(const entt::sparse_set& set) {
    return (set.entt::sparse_set::capacity() + set.extent()) * sizeof(entt::entity);
}

std::size_t event_bytes(const std::vector<Event>& events) {
    std::size_t bytes = events.capacity() * sizeof(Event);
    for (const Event& event : events) {
        bytes += json::heap_bytes(event.kind) + json::heap_bytes(event.id) +
                 json::heap_bytes(event.data);
    }
    return bytes;
}

void sort_largest_first(std::vector<MemoryItem>& items) {
    std::ranges::stable_sort(
        items, [](const MemoryItem& a, const MemoryItem& b) { return a.bytes > b.bytes; });
}

struct Running {
    const World* world = nullptr;
    detail::SystemRun* run = nullptr;
    bool threaded = false;
};
thread_local Running t_running;

using Clock = std::chrono::steady_clock;

double milliseconds_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

class RunningScope {
public:
    explicit RunningScope(Running running) : saved_(t_running) { t_running = running; }
    ~RunningScope() { t_running = saved_; }
    RunningScope(const RunningScope&) = delete;
    RunningScope& operator=(const RunningScope&) = delete;
    RunningScope(RunningScope&&) = delete;
    RunningScope& operator=(RunningScope&&) = delete;

private:
    Running saved_;
};

bool names_meet(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    return std::ranges::any_of(
        a, [&](const std::string& name) { return std::ranges::find(b, name) != b.end(); });
}

bool clash(const SystemOptions& a, const SystemOptions& b) {
    return names_meet(a.writes, b.reads) || names_meet(a.writes, b.writes) ||
           names_meet(b.writes, a.reads);
}

}

World::World(const ComponentRegistry& registry) : components_(&registry) {
    registry_.on_destroy<EntityId>().connect<&World::on_id_destroyed>(*this);
}

World::~World() {
    persistent_tree3d_.reset();
    persistent_tree2d_.reset();
    registry_.on_destroy<EntityId>().disconnect(this);
}

Result<entt::entity> World::create(std::string_view id) {
    if (!is_valid_id(id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid entity id \"" + std::string(id) +
                              "\": use 1 to 64 letters, digits, '_' or '-'");
    }
    return add(id);
}

Result<entt::entity> World::create_part(std::string_view id) {
    if (!is_valid_part_id(id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid id \"" + std::string(id) +
                              "\" for an entity an instanced scene brings: use the instance's ID, "
                              "'/' and its ID in the scene, such as \"hero/sprite\"");
    }
    return add(id);
}

Result<entt::entity> World::add(std::string_view id) {
    check_structural();
    if (by_id_.contains(id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "entity id \"" + std::string(id) + "\" is already in use");
    }
    const entt::entity entity = registry_.create();
    registry_.emplace<EntityId>(entity, std::string(id));
    by_id_.emplace(std::string(id), entity);
    notify(std::string(kEntityCreated), id, {});
    return entity;
}

entt::entity World::create() {
    std::string id;
    do {
        id = "entity_" + std::to_string(next_generated_id_++);
    } while (by_id_.contains(id));
    return create(id).value();
}

Result<entt::entity> World::acquire_pooled(std::string_view id) {
    if (!is_valid_id(id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid entity id \"" + std::string(id) +
                              "\": use 1 to 64 letters, digits, '_' or '-'");
    }
    check_structural();
    if (by_id_.contains(id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "entity id \"" + std::string(id) + "\" is already in use");
    }
    entt::entity entity = entt::null;
    while (!pooled_.empty()) {
        const entt::entity candidate = pooled_.back();
        pooled_.pop_back();
        if (registry_.valid(candidate)) {
            entity = candidate;
            break;
        }
    }
    if (entity != entt::null) {
        registry_.remove<PooledIdle>(entity);
        ++pooled_reused_;
    } else {
        entity = registry_.create();
    }
    registry_.emplace<EntityId>(entity, std::string(id));
    by_id_.emplace(std::string(id), entity);
    notify(std::string(kEntityCreated), id, {});
    return entity;
}

Result<entt::entity> World::acquire_pooled_slot(std::string_view base, std::uint32_t max_attempts) {
    if (!is_valid_id(base)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid entity id \"" + std::string(base) +
                              "\": use 1 to 64 letters, digits, '_' or '-'");
    }
    check_structural();
    const std::string base_str(base);
    SlotPool& pool = slot_pools_[base_str];
    std::vector<std::uint32_t> skipped;
    const auto restore_skipped = [&] {
        for (const std::uint32_t slot : skipped) {
            pool.free_slots.insert(slot);
        }
        while (!pool.free_slots.empty() && *pool.free_slots.rbegin() + 1 == pool.next) {
            pool.free_slots.erase(std::prev(pool.free_slots.end()));
            --pool.next;
        }
        if (pool.next == 1 && pool.free_slots.empty()) {
            slot_pools_.erase(base_str);
        }
    };
    for (std::uint32_t attempt = 0; attempt < max_attempts; ++attempt) {
        std::uint32_t slot = 0;
        if (!pool.free_slots.empty()) {
            const auto first = pool.free_slots.begin();
            slot = *first;
            pool.free_slots.erase(first);
        } else {
            slot = pool.next++;
        }
        const std::string id = slot == 1 ? base_str : base_str + "_" + std::to_string(slot);
        if (by_id_.contains(id)) {
            skipped.push_back(slot);
            continue;
        }
        auto made = acquire_pooled(id);
        if (!made) {
            if (slot + 1 == pool.next) {
                --pool.next;
            }
            restore_skipped();
            return made.error();
        }
        active_slots_.emplace(made.value(), SlotRef{.base = base_str, .slot = slot});
        restore_skipped();
        return made;
    }
    restore_skipped();
    return make_error(ErrorCode::InvalidArgument, "no free pooled slot for \"" + base_str + "\"");
}

void World::return_slot(entt::entity entity) {
    const auto found = active_slots_.find(entity);
    if (found == active_slots_.end()) {
        return;
    }
    const std::string base = std::move(found->second.base);
    const std::uint32_t slot = found->second.slot;
    active_slots_.erase(found);
    const auto pool_it = slot_pools_.find(base);
    if (pool_it == slot_pools_.end()) {
        return;
    }
    SlotPool& pool = pool_it->second;
    pool.free_slots.insert(slot);
    while (!pool.free_slots.empty() && *pool.free_slots.rbegin() + 1 == pool.next) {
        pool.free_slots.erase(std::prev(pool.free_slots.end()));
        --pool.next;
    }
    if (pool.next == 1 && pool.free_slots.empty()) {
        slot_pools_.erase(pool_it);
    }
}

void World::release_pooled(entt::entity entity, std::size_t max_idle) {
    check_structural();
    if (!valid(entity)) {
        return;
    }
    std::vector<entt::entity> parts;
    if (const auto* id = registry_.try_get<EntityId>(entity); id != nullptr) {
        const std::string prefix = id->value + "/";
        for (auto it = by_id_.lower_bound(prefix);
             it != by_id_.end() && it->first.starts_with(prefix); ++it) {
            parts.push_back(it->second);
        }
    }
    const auto slot = entt::to_entity(entity);
    registry_.destroy(entity);
    if (pooled_.size() < max_idle) {
        const entt::entity next_hint =
            entt::entt_traits<entt::entity>::construct(slot, registry_.current(entity));
        if (next_hint != entt::null && next_hint != entt::tombstone) {
            const entt::entity parked = registry_.create(next_hint);
            registry_.emplace<PooledIdle>(parked);
            pooled_.push_back(parked);
        }
    }
    for (const entt::entity part : parts) {
        if (registry_.valid(part)) {
            registry_.destroy(part);
        }
    }
}

void World::destroy(entt::entity entity) {
    check_structural();
    if (!valid(entity)) {
        return;
    }
    std::vector<entt::entity> parts;
    if (const auto* id = registry_.try_get<EntityId>(entity); id != nullptr) {
        const std::string prefix = id->value + "/";
        for (auto it = by_id_.lower_bound(prefix);
             it != by_id_.end() && it->first.starts_with(prefix); ++it) {
            parts.push_back(it->second);
        }
    }
    registry_.destroy(entity);
    for (const entt::entity part : parts) {
        if (registry_.valid(part)) {
            registry_.destroy(part);
        }
    }
}

void World::clear() {
    check_structural();
    registry_.clear();
    if (persistent_tree3d_ != nullptr) {
        persistent_tree3d_->clear();
    }
    if (persistent_tree2d_ != nullptr) {
        persistent_tree2d_->clear();
    }
    pooled_.clear();
    slot_pools_.clear();
    active_slots_.clear();
    pooled_reused_ = 0;
    by_id_.clear();
    scene_root_.clear();
}

bool World::valid(entt::entity entity) const {
    return registry_.valid(entity) && !registry_.all_of<PooledIdle>(entity);
}

entt::entity World::find(std::string_view id) const {
    const auto it = by_id_.find(id);
    return it == by_id_.end() ? entt::entity{entt::null} : it->second;
}

std::string_view World::id_of(entt::entity entity) const {
    if (!valid(entity)) {
        return {};
    }
    const auto* id = registry_.try_get<EntityId>(entity);
    return id == nullptr ? std::string_view() : std::string_view(id->value);
}

std::vector<std::string_view> World::ids() const {
    std::vector<std::string_view> out;
    out.reserve(by_id_.size());
    for (const auto& [id, entity] : by_id_) {
        out.emplace_back(id);
    }
    return out;
}

void World::add_system(std::string name, System system, SystemOptions options) {
    SLASH_ASSERT(system != nullptr, "add_system needs a callable system");
    SLASH_ASSERT(!stepping_, "systems cannot be added while the world is stepping");
    SLASH_ASSERT(std::ranges::none_of(systems_,
                                      [&](const NamedSystem& added) { return added.name == name; }),
                 "two systems have the same name");
    const auto position =
        std::ranges::upper_bound(systems_, options.priority, std::less<>(),
                                 [](const NamedSystem& added) { return added.options.priority; });
    systems_.insert(position, {std::move(name), std::move(system), std::move(options), {}});
    plan_stages();
}

bool World::remove_system(std::string_view name) {
    SLASH_ASSERT(!stepping_, "systems cannot be removed while the world is stepping");
    const bool removed =
        std::erase_if(systems_, [&](const NamedSystem& added) { return added.name == name; }) > 0;
    plan_stages();
    return removed;
}

void World::plan_stages() {
    stages_.clear();
    for (std::size_t i = 0; i < systems_.size(); ++i) {
        const SystemOptions& options = systems_[i].options;
        if (options.threaded && !stages_.empty()) {
            Stage& last = stages_.back();
            const bool joins =
                systems_[last.begin].options.threaded &&
                std::none_of(
                    systems_.begin() + static_cast<std::ptrdiff_t>(last.begin),
                    systems_.begin() + static_cast<std::ptrdiff_t>(last.end),
                    [&](const NamedSystem& other) { return clash(other.options, options); });
            if (joins) {
                last.end = i + 1;
                continue;
            }
        }
        stages_.push_back({.begin = i, .end = i + 1});
    }
}

std::vector<SystemInfo> World::systems() const {
    std::vector<SystemInfo> out;
    out.reserve(systems_.size());
    for (std::size_t stage = 0; stage < stages_.size(); ++stage) {
        for (std::size_t i = stages_[stage].begin; i < stages_[stage].end; ++i) {
            const SystemOptions& options = systems_[i].options;
            out.push_back({.name = systems_[i].name,
                           .doc = options.doc,
                           .priority = options.priority,
                           .threaded = options.threaded,
                           .reads = options.reads,
                           .writes = options.writes,
                           .stage = stage,
                           .timing = systems_[i].samples.timing()});
        }
    }
    return out;
}

std::vector<std::string_view> World::system_names() const {
    std::vector<std::string_view> out;
    out.reserve(systems_.size());
    for (const NamedSystem& system : systems_) {
        out.emplace_back(system.name);
    }
    return out;
}

void World::Samples::add(double milliseconds) noexcept {
    ms.at(count % ms.size()) = static_cast<float>(milliseconds);
    ++count;
}

Timing World::Samples::timing() const noexcept {
    const std::size_t kept = std::min(count, ms.size());
    if (kept == 0) {
        return {};
    }
    Timing out;
    out.last_ms = ms.at((count - 1) % ms.size());
    double sum = 0.0;
    for (std::size_t i = 0; i < kept; ++i) {
        sum += ms.at(i);
        out.max_ms = std::max(out.max_ms, static_cast<double>(ms.at(i)));
    }
    out.avg_ms = sum / static_cast<double>(kept);
    return out;
}

void World::step(double tick_seconds) {
    SLASH_PROFILE_ZONE("World::step");
    const Clock::time_point start = Clock::now();
    events_ = std::move(next_events_);
    next_events_.clear();
    if (step_listener_) {
        step_listener_(*this, tick_seconds);
    }
    stepping_ = true;
    stepping_thread_ = std::this_thread::get_id();
    for (const Stage& stage : stages_) {
        if (systems_[stage.begin].options.threaded) {
            run_stage(stage, tick_seconds);
        } else {
            run_system(systems_[stage.begin], tick_seconds);
        }
    }
    stepping_ = false;
    ++tick_;
    tick_samples_.add(milliseconds_since(start));
}

void World::run_system(NamedSystem& system, double tick_seconds) {
    SLASH_PROFILE_ZONE_NAMED(system.name);
    const Clock::time_point start = Clock::now();
    detail::SystemRun run;
    const RunningScope scope({.world = this, .run = &run, .threaded = false});
    system.run(*this, tick_seconds);
    flush(run);
    system.samples.add(milliseconds_since(start));
}

void World::run_stage(const Stage& stage, double tick_seconds) {
    for (std::size_t i = stage.begin; i < stage.end; ++i) {
        for (const auto* names : {&systems_[i].options.reads, &systems_[i].options.writes}) {
            for (const std::string& name : *names) {
                if (const ComponentType* type = components_->find(name); type != nullptr) {
                    type->assure(*this);
                }
            }
        }
    }
    std::vector<detail::SystemRun> runs(stage.end - stage.begin);
    std::vector<double> milliseconds(runs.size(), 0.0);
    const auto run_one = [&](std::size_t k) {
        const NamedSystem& system = systems_[stage.begin + k];
        SLASH_PROFILE_ZONE_NAMED(system.name);
        const Clock::time_point start = Clock::now();
        const RunningScope scope({.world = this, .run = &runs[k], .threaded = true});
        system.run(*this, tick_seconds);
        milliseconds[k] = milliseconds_since(start);
    };
    staging_ = true;
    if (runs.size() == 1) {
        run_one(0);
    } else {
        pool().parallel_for(runs.size(), run_one);
    }
    staging_ = false;
    for (std::size_t k = 0; k < runs.size(); ++k) {
        const Clock::time_point start = Clock::now();
        const RunningScope scope({.world = this, .run = &runs[k], .threaded = false});
        flush(runs[k]);
        systems_[stage.begin + k].samples.add(milliseconds[k] + milliseconds_since(start));
    }
}

void World::flush(detail::SystemRun& run) {
    for (std::size_t i = 0; i < run.actions.size(); ++i) { // NOLINT(modernize-loop-convert)
        detail::SystemRun::Action action = std::move(run.actions[i]);
        if (action.call) {
            action.call(*this);
        } else {
            deliver(std::move(action.event));
        }
    }
    run.actions.clear();
}

void World::defer(std::function<void(World&)> call) {
    SLASH_ASSERT(call != nullptr, "defer needs a callable");
    if (t_running.world == this) {
        t_running.run->actions.push_back({.event = {}, .call = std::move(call)});
        return;
    }
    SLASH_ASSERT(!stepping_, "World::defer is called on the thread running the system");
    call(*this);
}

jobs::Pool& World::pool() const {
    return pool_ != nullptr ? *pool_ : jobs::shared();
}

void World::check_structural() const {
    SLASH_ASSERT(!staging_, "threaded systems create and destroy entities through World::defer");
    SLASH_ASSERT(!stepping_ || std::this_thread::get_id() == stepping_thread_,
                 "entities are created and destroyed on the thread stepping the world");
}

void World::add_reset(std::function<void(World&)> reset) {
    resets_.push_back(std::move(reset));
}

void World::reset_state() {
    SLASH_ASSERT(!stepping_, "the world cannot be reset while it is stepping");
    for (const auto& reset : resets_) {
        reset(*this);
    }
    if (persistent_tree3d_ != nullptr) {
        persistent_tree3d_->clear();
    }
    if (persistent_tree2d_ != nullptr) {
        persistent_tree2d_->clear();
    }
    for (const entt::entity entity : pooled_) {
        if (registry_.valid(entity)) {
            registry_.destroy(entity);
        }
    }
    pooled_.clear();
    slot_pools_.clear();
    active_slots_.clear();
    pooled_reused_ = 0;
    events_.clear();
    next_events_.clear();
}

std::vector<MemoryPart> World::memory() const {
    MemoryPart own{"world", 0, {}, {}};
    if (const auto* entities = registry_.storage<entt::entity>(); entities != nullptr) {
        own.bytes += set_bytes(*entities);
    }
    if (const auto* ids = registry_.storage<EntityId>(); ids != nullptr) {
        own.bytes += set_bytes(*ids) + (ids->capacity() * sizeof(EntityId));
        for (const EntityId& id : *ids) {
            own.bytes += json::heap_bytes(id.value);
        }
    }
    for (const auto& [id, entity] : by_id_) {
        own.bytes += kMapNodeBytes<decltype(by_id_)> + json::heap_bytes(id);
    }
    if (const auto* links = registry_.storage<PrefabLink>(); links != nullptr) {
        own.bytes += set_bytes(*links) + (links->capacity() * sizeof(PrefabLink));
        for (const PrefabLink& link : *links) {
            own.bytes += json::heap_bytes(link.path);
        }
    }
    for (const auto& [path, prefab] : prefabs_) {
        own.bytes += kMapNodeBytes<decltype(prefabs_)> + json::heap_bytes(path) +
                     sizeof(json::Value) + json::heap_bytes(*prefab);
    }
    own.bytes += event_bytes(events_) + event_bytes(next_events_);
    own.counts = {{"entities", by_id_.size()},
                  {"events", events_.size() + next_events_.size()},
                  {"prefabs", prefabs_.size()}};

    MemoryPart components{"components", 0, {}, {}};
    for (const auto& type : components_->types()) {
        MemoryItem item = type->memory(*this);
        if (item.count == 0 && item.bytes == 0) {
            continue;
        }
        components.bytes += item.bytes;
        components.counts["components"] += item.count;
        components.items.push_back(std::move(item));
    }
    components.counts["types"] = components.items.size();
    sort_largest_first(components.items);

    std::vector<MemoryPart> parts;
    parts.reserve(memory_sources_.size() + 2);
    parts.push_back(std::move(own));
    parts.push_back(std::move(components));
    for (const auto& [name, source] : memory_sources_) {
        MemoryPart part = source(*this);
        part.name = name;
        sort_largest_first(part.items);
        parts.push_back(std::move(part));
    }
    std::ranges::stable_sort(
        parts, [](const MemoryPart& a, const MemoryPart& b) { return a.bytes > b.bytes; });
    return parts;
}

void World::add_memory_source(std::string name, MemorySource source) {
    SLASH_ASSERT(name != "world" && name != "components", "memory source names must be new");
    memory_sources_.insert_or_assign(std::move(name), std::move(source));
}

void World::set_event_queues(EventQueues queues) {
    events_ = std::move(queues.last);
    next_events_ = std::move(queues.next);
}

bool World::is_valid_id(std::string_view id) {
    constexpr std::size_t kMaxLength = 64;
    if (id.empty() || id.size() > kMaxLength) {
        return false;
    }
    return std::ranges::all_of(id, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-';
    });
}

bool World::is_valid_part_id(std::string_view id) {
    constexpr std::size_t kMaxLength = 255;
    if (id.size() > kMaxLength || id.find('/') == std::string_view::npos) {
        return false;
    }
    std::size_t start = 0;
    while (true) {
        const std::size_t end = id.find('/', start);
        if (!is_valid_id(id.substr(start, end == std::string_view::npos ? end : end - start))) {
            return false;
        }
        if (end == std::string_view::npos) {
            return true;
        }
        start = end + 1;
    }
}

void World::on_id_destroyed(entt::registry& registry, entt::entity entity) {
    return_slot(entity);
    const std::string& id = registry.get<EntityId>(entity).value;
    const auto it = by_id_.find(id);
    if (it != by_id_.end() && it->second == entity) {
        by_id_.erase(it);
        notify(std::string(kEntityDestroyed), id, {});
    }
}

const PrefabLink* World::prefab_of(entt::entity entity) const {
    return registry_.valid(entity) ? registry_.try_get<PrefabLink>(entity) : nullptr;
}

PrefabLinks World::prefab_links() const {
    PrefabLinks links;
    for (const auto [entity, link] : registry_.view<const PrefabLink>().each()) {
        if (const std::string_view id = id_of(entity); !id.empty()) {
            links.emplace(id, link);
        }
    }
    return links;
}

std::shared_ptr<const json::Value> World::cached_prefab(std::string_view path) const {
    const auto it = prefabs_.find(path);
    return it != prefabs_.end() ? it->second : nullptr;
}

void World::cache_prefab(std::string path, std::shared_ptr<const json::Value> components) {
    prefabs_[std::move(path)] = std::move(components);
}

void World::emit(std::string kind, std::string_view id, json::Value data) {
    SLASH_ASSERT(!kind.empty(), "events need a kind");
    SLASH_ASSERT(!kind.starts_with("entity.") && kind != "command",
                 "event kinds starting with \"entity.\" and \"command\" are the engine's own");
    notify(std::move(kind), id, std::move(data));
}

void World::notify(std::string kind, std::string_view id, json::Value data) {
    Event event{std::move(kind), std::string(id), std::move(data), tick_};
    if (t_running.world == this && t_running.threaded) {
        t_running.run->actions.push_back({.event = std::move(event), .call = nullptr});
        return;
    }
    SLASH_ASSERT(!staging_ && (!stepping_ || std::this_thread::get_id() == stepping_thread_),
                 "events are emitted on the thread running the system");
    deliver(std::move(event));
}

void World::deliver(Event event) {
    if (listener_) {
        listener_(event);
    }
    if (next_events_.size() < kMaxEvents) {
        next_events_.push_back(std::move(event));
    }
}

}
