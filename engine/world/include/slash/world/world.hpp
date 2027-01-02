#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <entt/entity/registry.hpp>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::world {

class ComponentRegistry;
class PersistentTree2D;
class PersistentTree3D;
class World;

namespace detail {
struct SystemRun;
}

struct EntityId {
    std::string value;
};

using FileReader = std::function<Result<std::string>(std::string_view path)>;

struct PrefabLink {
    std::string path;
    std::shared_ptr<const json::Value> base;
};

using PrefabLinks = std::map<std::string, PrefabLink, std::less<>>;

using System = std::function<void(World& world, double tick_seconds)>;

struct SystemOptions {
    std::string doc{}; // NOLINT(readability-redundant-member-init)
    int priority = 0;
    bool threaded = false;
    std::vector<std::string> reads{};  // NOLINT(readability-redundant-member-init)
    std::vector<std::string> writes{}; // NOLINT(readability-redundant-member-init)
};

struct Event {
    std::string kind;
    std::string id;
    json::Value data;
    std::uint64_t tick = 0;
};
using EventListener = std::function<void(const Event& event)>;

inline constexpr std::string_view kEntityCreated = "entity.created";
inline constexpr std::string_view kEntityDestroyed = "entity.destroyed";

struct Timing {
    static constexpr std::size_t kWindow = 120;

    double last_ms = 0.0;
    double avg_ms = 0.0;
    double max_ms = 0.0;
};

struct SystemInfo {
    std::string_view name;
    std::string_view doc;
    int priority = 0;
    bool threaded = false;
    std::span<const std::string> reads;
    std::span<const std::string> writes;
    std::size_t stage = 0;
    Timing timing;
};

struct MemoryItem {
    std::string name;
    std::uint64_t bytes = 0;
    std::uint64_t count = 0;
};

struct MemoryPart {
    std::string name;
    std::uint64_t bytes = 0;
    std::map<std::string, std::uint64_t, std::less<>> counts;
    std::vector<MemoryItem> items;
};
using MemorySource = std::function<MemoryPart(const World& world)>;

template <typename Map>
inline constexpr std::size_t kMapNodeBytes = (4 * sizeof(void*)) + sizeof(typename Map::value_type);

class World {
public:
    explicit World(const ComponentRegistry& registry);
    ~World();

    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;

    [[nodiscard]] const ComponentRegistry& components() const noexcept { return *components_; }
    [[nodiscard]] entt::registry& ecs() noexcept { return registry_; }
    [[nodiscard]] const entt::registry& ecs() const noexcept { return registry_; }

    Result<entt::entity> create(std::string_view id);

    Result<entt::entity> create_part(std::string_view id);

    entt::entity create();

    [[nodiscard]] Result<entt::entity> acquire_pooled(std::string_view id);

    [[nodiscard]] Result<entt::entity> acquire_pooled_slot(std::string_view base,
                                                           std::uint32_t max_attempts = 10000);

    void release_pooled(entt::entity entity, std::size_t max_idle = 256);

    [[nodiscard]] std::size_t pooled_idle_count() const noexcept { return pooled_.size(); }

    [[nodiscard]] std::size_t pooled_reused_count() const noexcept { return pooled_reused_; }

    void destroy(entt::entity entity);

    void clear();

    [[nodiscard]] bool valid(entt::entity entity) const;

    [[nodiscard]] entt::entity find(std::string_view id) const;

    [[nodiscard]] std::string_view id_of(entt::entity entity) const;

    [[nodiscard]] std::size_t size() const noexcept { return by_id_.size(); }

    [[nodiscard]] std::vector<std::string_view> ids() const;

    void add_system(std::string name, System system, SystemOptions options = {});
    bool remove_system(std::string_view name);
    [[nodiscard]] std::vector<SystemInfo> systems() const;
    [[nodiscard]] std::vector<std::string_view> system_names() const;

    void step(double tick_seconds);
    [[nodiscard]] Timing tick_timing() const noexcept { return tick_samples_.timing(); }
    void defer(std::function<void(World&)> call);
    [[nodiscard]] jobs::Pool& pool() const;
    void set_pool(jobs::Pool& pool) noexcept { pool_ = &pool; }
    [[nodiscard]] std::uint64_t tick() const noexcept { return tick_; }
    [[nodiscard]] bool stepping() const noexcept { return stepping_; }
    using StepListener = std::function<void(World& world, double tick_seconds)>;
    void set_step_listener(StepListener listener) { step_listener_ = std::move(listener); }

    void add_reset(std::function<void(World&)> reset);
    void reset_state();

    [[nodiscard]] std::vector<MemoryPart> memory() const;
    void add_memory_source(std::string name, MemorySource source);

    struct Counters {
        std::uint64_t tick = 0;
        std::uint64_t next_generated_id = 1;
    };
    [[nodiscard]] Counters counters() const noexcept { return {tick_, next_generated_id_}; }
    void set_counters(const Counters& counters) noexcept {
        tick_ = counters.tick;
        next_generated_id_ = counters.next_generated_id;
    }

    void emit(std::string kind, std::string_view id = {}, json::Value data = {});
    void set_event_listener(EventListener listener) { listener_ = std::move(listener); }

    [[nodiscard]] std::span<const Event> events() const noexcept { return events_; }
    static constexpr std::size_t kMaxEvents = 65'536;
    struct EventQueues {
        std::vector<Event> last;
        std::vector<Event> next;
    };
    [[nodiscard]] EventQueues event_queues() const { return {events_, next_events_}; }
    void set_event_queues(EventQueues queues);

    void set_file_reader(FileReader reader) { reader_ = std::move(reader); }
    [[nodiscard]] const FileReader& file_reader() const noexcept { return reader_; }
    [[nodiscard]] const PrefabLink* prefab_of(entt::entity entity) const;
    [[nodiscard]] PrefabLinks prefab_links() const;
    [[nodiscard]] std::shared_ptr<const json::Value> cached_prefab(std::string_view path) const;
    void cache_prefab(std::string path, std::shared_ptr<const json::Value> components);
    void forget_prefabs() { prefabs_.clear(); }

    [[nodiscard]] const std::string& scene_root() const noexcept { return scene_root_; }
    void set_scene_root(std::string id) { scene_root_ = std::move(id); }

    [[nodiscard]] static bool is_valid_id(std::string_view id);
    [[nodiscard]] static bool is_valid_part_id(std::string_view id);

    friend PersistentTree3D& persistent_tree3d(World& world);
    friend PersistentTree2D& persistent_tree2d(World& world);

private:
    struct Samples {
        std::array<float, Timing::kWindow> ms{};
        std::size_t count = 0;
        void add(double milliseconds) noexcept;
        [[nodiscard]] Timing timing() const noexcept;
    };
    struct NamedSystem {
        std::string name;
        System run;
        SystemOptions options;
        Samples samples;
    };
    struct Stage {
        std::size_t begin = 0;
        std::size_t end = 0;
    };
    struct SlotPool {
        std::uint32_t next = 1;
        std::set<std::uint32_t> free_slots;
    };
    struct SlotRef {
        std::string base;
        std::uint32_t slot = 0;
    };

    Result<entt::entity> add(std::string_view id);
    void return_slot(entt::entity entity);
    void on_id_destroyed(entt::registry& registry, entt::entity entity);
    void notify(std::string kind, std::string_view id, json::Value data);
    void deliver(Event event);
    void check_structural() const;
    void plan_stages();
    void run_system(NamedSystem& system, double tick_seconds);
    void run_stage(const Stage& stage, double tick_seconds);
    void flush(detail::SystemRun& run);

    const ComponentRegistry* components_;
    std::map<std::string, entt::entity, std::less<>> by_id_;
    std::vector<Event> events_;
    std::vector<Event> next_events_;
    entt::registry registry_;
    std::unique_ptr<PersistentTree3D> persistent_tree3d_;
    std::unique_ptr<PersistentTree2D> persistent_tree2d_;
    std::vector<entt::entity> pooled_;
    std::map<std::string, SlotPool, std::less<>> slot_pools_;
    std::map<entt::entity, SlotRef> active_slots_;
    std::size_t pooled_reused_ = 0;
    std::vector<NamedSystem> systems_;
    std::vector<Stage> stages_;
    Samples tick_samples_;
    std::vector<std::function<void(World&)>> resets_;
    std::map<std::string, MemorySource, std::less<>> memory_sources_;
    StepListener step_listener_;
    EventListener listener_;
    FileReader reader_;
    std::map<std::string, std::shared_ptr<const json::Value>, std::less<>> prefabs_;
    std::string scene_root_;
    jobs::Pool* pool_ = nullptr;
    std::thread::id stepping_thread_;
    std::uint64_t tick_ = 0;
    std::uint64_t next_generated_id_ = 1;
    bool stepping_ = false;
    bool staging_ = false;
};

}
