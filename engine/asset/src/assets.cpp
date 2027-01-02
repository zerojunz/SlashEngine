#include "slash/asset/assets.hpp"

#include "slash/core/json.hpp"
#include "slash/core/text.hpp"

#include <algorithm>
#include <entt/entity/registry.hpp>
#include <list>
#include <map>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

namespace slash::asset {

namespace {

thread_local std::unordered_map<const void*, std::vector<std::string>> g_loading_stacks;

struct LoadingGuard {
    const void* owner = nullptr;
    LoadingGuard(const void* state, std::string_view path) : owner(state) {
        g_loading_stacks[owner].emplace_back(path);
    }
    ~LoadingGuard() {
        const auto it = g_loading_stacks.find(owner);
        if (it != g_loading_stacks.end()) {
            if (!it->second.empty()) {
                it->second.pop_back();
            }
            if (it->second.empty()) {
                g_loading_stacks.erase(it);
            }
        }
    }
};

std::string loaded_key(std::string_view path, std::string_view type) {
    std::string key(path);
    key += '\n';
    key += type;
    return key;
}

}

struct Assets::State {
    struct Type {
        std::string name;
        entt::id_type id = 0;
        std::vector<std::string> suffixes;
        detail::Loader load;
        detail::StreamLoader load_stream = nullptr;
    };

    struct Watched {
        std::string type;
        std::optional<FileStamp> stamp;
        std::uint64_t version = 1;
        bool changed = false;
        std::set<std::string, std::less<>> readers;
    };

    struct LruNode {
        std::string key;
        std::shared_ptr<detail::Record> record;
        std::size_t bytes = 0;
    };

    struct Made {
        std::shared_ptr<detail::Record> record;
        entt::id_type id = 0;
    };

    struct LoadedEntry {
        std::weak_ptr<detail::Record> record;
        bool retained_after_error = false;
    };

    struct InFlightLoad {
        std::thread::id owner_thread;
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        std::optional<Result<std::shared_ptr<detail::Record>>> result;
    };

    explicit State(FileSource src) : source(std::move(src)) {}

    void bump_revision() const noexcept {
        if (revision != nullptr) {
            revision->fetch_add(1, std::memory_order_acq_rel);
        }
    }

    [[nodiscard]] const Type* type_for(std::string_view path, entt::id_type id) const {
        const Type* best = nullptr;
        std::size_t best_length = 0;
        bool best_asked = false;
        for (const Type& type : types) {
            for (const std::string& suffix : type.suffixes) {
                if (!path.ends_with(suffix) || path.size() <= suffix.size()) {
                    continue;
                }
                const bool asked = type.id == id;
                if (suffix.size() > best_length ||
                    (suffix.size() == best_length && asked && !best_asked)) {
                    best = &type;
                    best_length = suffix.size();
                    best_asked = asked;
                }
            }
        }
        return best;
    }

    [[nodiscard]] const Type* type_named(std::string_view name) const {
        const auto found = std::ranges::find(types, name, &Type::name);
        return found == types.end() ? nullptr : &*found;
    }

    [[nodiscard]] std::string type_name(entt::id_type id) const {
        for (const Type& type : types) {
            if (type.id == id) {
                return type.name;
            }
        }
        return "made";
    }

    Result<detail::Loaded> run_loader(const Type& type, std::string_view text,
                                      std::string_view path) const {
        const LoadingGuard guard(this, path);
        return type.load(text, path);
    }

    Result<detail::Loaded> run_stream_loader(const Type& type, std::string_view path) const {
        const LoadingGuard guard(this, path);
        auto loaded_res = type.load_stream(path, source.open);
        if (loaded_res && loaded_res.value().retains_opener) {
            loaded_res.value().bytes += source.source_bytes;
        }
        return loaded_res;
    }

    void touch_lru_locked(const std::string& key, const std::shared_ptr<detail::Record>& record) {
        if (budget_bytes == 0 || record == nullptr) {
            return;
        }
        if (const auto it = lru_index.find(key); it != lru_index.end()) {
            cached_bytes -= it->second->bytes;
            it->second->record = record;
            it->second->bytes = record->bytes;
            cached_bytes += record->bytes;
            lru.splice(lru.begin(), lru, it->second);
        } else {
            lru.push_front(LruNode{key, record, record->bytes});
            lru_index.emplace(key, lru.begin());
            cached_bytes += record->bytes;
        }
        evict_lru_locked(budget_bytes);
    }

    void erase_lru_locked(const std::string& key) {
        const auto it = lru_index.find(key);
        if (it == lru_index.end()) {
            return;
        }
        cached_bytes -= it->second->bytes;
        lru.erase(it->second);
        lru_index.erase(it);
    }

    std::size_t evict_lru_locked(std::size_t target_bytes) {
        std::size_t removed = 0;
        while (cached_bytes > target_bytes && !lru.empty()) {
            const auto last = std::prev(lru.end());
            cached_bytes -= last->bytes;
            lru_index.erase(last->key);
            lru.erase(last);
            ++removed;
            ++evictions;
        }
        return removed;
    }

    Result<std::shared_ptr<detail::Record>> load_record(std::string_view path, entt::id_type id) {
        if (path.starts_with(kMadePrefix)) {
            const std::scoped_lock lock(mutex);
            const auto it = made.find(path);
            if (it == made.end()) {
                return make_error(ErrorCode::NotFound,
                                  std::string(kNotMadeYet) + quoted(path) +
                                      " yet: gameplay code makes it while the game runs");
            }
            if (it->second.id != id) {
                return make_error(ErrorCode::InvalidArgument, quoted(path) + " is a " +
                                                                  it->second.record->type +
                                                                  " asset, not the type asked for");
            }
            return it->second.record;
        }
        const std::string_view file = file_of(path);
        if (!is_project_path(file)) {
            return make_error(ErrorCode::InvalidArgument,
                              "asset paths are relative to the project folder and separated by "
                              "'/', with no \".\" or \"..\" parts; got " +
                                  quoted(path));
        }
        if (file.size() != path.size() && subresource_of(path).empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              quoted(path) + " names nothing after \"::\"");
        }

        Type type_copy;
        std::string key;
        std::shared_ptr<InFlightLoad> wait_flight;
        std::shared_ptr<InFlightLoad> own_flight;
        {
            const std::scoped_lock lock(mutex);
            const Type* type = type_for(file, id);
            if (type == nullptr) {
                std::string known;
                for (const Type& candidate : types) {
                    for (const std::string& suffix : candidate.suffixes) {
                        known += (known.empty() ? "" : ", ") + suffix;
                    }
                }
                return make_error(ErrorCode::InvalidArgument, "no asset type loads " +
                                                                  quoted(path) +
                                                                  "; known suffixes: " + known);
            }
            if (type->id != id) {
                return make_error(ErrorCode::InvalidArgument, quoted(path) + " is a " + type->name +
                                                                  " asset, not the type asked for");
            }
            key = loaded_key(path, type->name);
            if (const auto it = loaded.find(key); it != loaded.end()) {
                if (auto record = it->second.record.lock(); record != nullptr) {
                    touch_lru_locked(key, record);
                    return record;
                }
            }
            if (const auto fl = in_flight.find(key);
                fl != in_flight.end() && fl->second->owner_thread != std::this_thread::get_id()) {
                wait_flight = fl->second;
            } else {
                type_copy = *type;
                if (!in_flight.contains(key)) {
                    own_flight = std::make_shared<InFlightLoad>();
                    own_flight->owner_thread = std::this_thread::get_id();
                    in_flight.emplace(key, own_flight);
                }
            }
        }

        if (wait_flight != nullptr) {
            std::optional<Result<std::shared_ptr<detail::Record>>> waited_result;
            {
                std::unique_lock fl_lock(wait_flight->mutex);
                wait_flight->cv.wait(fl_lock, [&]() { return wait_flight->done; });
                waited_result = wait_flight->result;
            }
            if (waited_result.has_value()) {
                if (waited_result->ok()) {
                    const std::scoped_lock lock(mutex);
                    touch_lru_locked(key, waited_result->value());
                }
                return *waited_result;
            }
            return make_error(ErrorCode::Unknown, "concurrent asset load produced no result");
        }

        const auto finish_flight = [&](Result<std::shared_ptr<detail::Record>> out)
            -> Result<std::shared_ptr<detail::Record>> {
            if (own_flight != nullptr) {
                {
                    const std::scoped_lock lock(mutex);
                    if (const auto it = in_flight.find(key);
                        it != in_flight.end() && it->second == own_flight) {
                        in_flight.erase(it);
                    }
                }
                {
                    const std::scoped_lock fl_lock(own_flight->mutex);
                    own_flight->result = out;
                    own_flight->done = true;
                }
                own_flight->cv.notify_all();
            }
            return out;
        };

        const std::optional<FileStamp> st =
            source.stamp ? source.stamp(file) : std::optional<FileStamp>{};
        {
            const std::scoped_lock lock(mutex);
            if (const auto seen = seen_stamps.find(file); seen != seen_stamps.end()) {
                if (seen->second != st) {
                    seen->second = st;
                    bump_revision();
                }
            } else {
                seen_stamps.emplace(std::string(file), st);
            }
        }

        std::optional<Result<detail::Loaded>> loaded_res;
        if (type_copy.load_stream && source.open) {
            loaded_res = run_stream_loader(type_copy, path);
            if (!*loaded_res) {
                if (loaded_res->error().code == ErrorCode::NotFound && !st) {
                    return finish_flight(
                        make_error(ErrorCode::NotFound,
                                   "asset " + quoted(path) + " could not be read: no such file"));
                }
                return finish_flight(make_error(
                    loaded_res->error().code,
                    "asset " + quoted(path) + " did not load: " + loaded_res->error().message));
            }
        } else {
            auto text = source.read(file);
            if (!text) {
                return finish_flight(make_error(ErrorCode::NotFound,
                                                "asset " + quoted(path) +
                                                    " could not be read: " + text.error().message));
            }
            loaded_res = run_loader(type_copy, text.value(), path);
            if (!*loaded_res) {
                return finish_flight(make_error(
                    loaded_res->error().code,
                    "asset " + quoted(path) + " did not load: " + loaded_res->error().message));
            }
        }

        const auto record = std::make_shared<detail::Record>(detail::Record{
            .path = std::string(path),
            .type = type_copy.name,
            .value = std::move((*loaded_res).value().value),
            .version = 1,
            .stamp = st,
            .bytes = (*loaded_res).value().bytes,
        });

        std::shared_ptr<detail::Record> committed = record;
        {
            const std::scoped_lock lock(mutex);
            if (const auto it = loaded.find(key); it != loaded.end()) {
                if (auto existing = it->second.record.lock(); existing != nullptr) {
                    committed = std::move(existing);
                } else {
                    if (it->second.retained_after_error) {
                        bump_revision();
                    }
                    it->second = LoadedEntry{.record = record};
                }
            } else {
                loaded.emplace(key, LoadedEntry{.record = record});
            }
            touch_lru_locked(key, committed);
        }
        return finish_flight(std::move(committed));
    }

    static void drain_one_async(const std::shared_ptr<State>& self) {
        std::shared_ptr<detail::AsyncRequest> picked;
        {
            const std::scoped_lock lock(self->async_mutex);
            auto best = self->pending_async.end();
            for (auto it = self->pending_async.begin(); it != self->pending_async.end();) {
                if ((*it)->cancelled.load(std::memory_order_acquire)) {
                    const auto cancelled_req = *it;
                    it = self->pending_async.erase(it);
                    const std::scoped_lock req_lock(cancelled_req->mutex);
                    if (!cancelled_req->done) {
                        cancelled_req->result =
                            make_error(ErrorCode::Conflict, "async asset load was cancelled");
                        cancelled_req->done = true;
                        cancelled_req->cv.notify_all();
                    }
                    continue;
                }
                if (best == self->pending_async.end() ||
                    static_cast<int>((*it)->priority) > static_cast<int>((*best)->priority) ||
                    ((*it)->priority == (*best)->priority && (*it)->sequence < (*best)->sequence)) {
                    best = it;
                }
                ++it;
            }
            if (best != self->pending_async.end()) {
                picked = *best;
                self->pending_async.erase(best);
            }
        }

        if (picked != nullptr) {
            bool should_run = false;
            {
                const std::scoped_lock req_lock(picked->mutex);
                if (!picked->done) {
                    if (picked->cancelled.load(std::memory_order_acquire)) {
                        picked->result =
                            make_error(ErrorCode::Conflict, "async asset load was cancelled");
                        picked->done = true;
                        picked->cv.notify_all();
                    } else {
                        picked->started = true;
                        should_run = true;
                    }
                }
            }
            if (should_run) {
                auto result = self->load_record(picked->path, picked->type_id);
                const std::scoped_lock req_lock(picked->mutex);
                picked->result = std::move(result);
                picked->done = true;
                picked->cv.notify_all();
            }
        }

        {
            const std::scoped_lock lock(self->async_mutex);
            if (self->active_async_workers > 0) {
                --self->active_async_workers;
            }
            if (self->active_async_workers == 0) {
                self->async_idle_cv.notify_all();
            }
        }
    }

    void shutdown() {
        std::vector<std::shared_ptr<detail::AsyncRequest>> leftover;
        {
            std::unique_lock lock(async_mutex);
            shutting_down = true;
            leftover.swap(pending_async);
            for (const auto& req : leftover) {
                req->cancelled.store(true, std::memory_order_release);
                const std::scoped_lock req_lock(req->mutex);
                if (!req->done) {
                    req->result = make_error(ErrorCode::Conflict, "async asset load was cancelled");
                    req->done = true;
                    req->cv.notify_all();
                }
            }
            async_idle_cv.wait(lock, [&]() { return active_async_workers == 0; });
        }
    }

    mutable std::recursive_mutex mutex;
    FileSource source;
    std::vector<Type> types;
    std::map<std::string, LoadedEntry, std::less<>> loaded;
    std::map<std::string, Watched, std::less<>> watched;
    std::map<std::string, Made, std::less<>> made;
    std::map<std::string, std::optional<FileStamp>, std::less<>> seen_stamps;
    std::map<std::string, std::shared_ptr<InFlightLoad>, std::less<>> in_flight;
    std::shared_ptr<std::atomic<std::uint64_t>> revision =
        std::make_shared<std::atomic<std::uint64_t>>(1);

    std::size_t budget_bytes = 0;
    std::size_t cached_bytes = 0;
    std::uint64_t evictions = 0;
    std::list<LruNode> lru;
    std::map<std::string, std::list<LruNode>::iterator, std::less<>> lru_index;

    mutable std::mutex async_mutex;
    std::condition_variable async_idle_cv;
    jobs::Pool* pool = nullptr;
    std::vector<std::shared_ptr<detail::AsyncRequest>> pending_async;
    std::uint64_t async_sequence = 0;
    std::size_t active_async_workers = 0;
    bool shutting_down = false;
};

bool is_made_path(std::string_view path) noexcept {
    if (!path.starts_with(kMadePrefix) || path.size() == kMadePrefix.size()) {
        return false;
    }
    return std::ranges::all_of(path.substr(kMadePrefix.size()), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-' || c == '.' || c == '/';
    });
}

FileSource folder_source(std::string folder) {
    if (!folder.empty() && folder.back() != '/' && folder.back() != '\\') {
        folder += '/';
    }
    const std::size_t folder_bytes = folder.capacity() + sizeof(std::string);
    return {
        .read =
            [folder](std::string_view path) {
                return platform::read_file(folder + std::string(path));
            },
        .stamp =
            [folder](std::string_view path) {
                return platform::file_stamp(folder + std::string(path));
            },
        .open = [folder](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (!is_project_path(path)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "asset paths are relative to the project folder and separated by "
                                  "'/', with no \".\" or \"..\" parts; got " +
                                      quoted(path));
            }
            if (!platform::reserved_device_name(path).empty()) {
                return platform::reserved_device_error(path);
            }
            auto stream = platform::ReadStream::open(folder + std::string(path));
            if (!stream) {
                return stream.error();
            }
            return std::make_unique<platform::ReadStream>(std::move(stream).value());
        },
        .source_bytes = folder_bytes,
    };
}

Assets::Assets(FileSource source) : state_(std::make_shared<State>(std::move(source))) {
    add_type<json::Value>(
        "json", {".json"},
        [](std::string_view text, std::string_view /*path*/) { return json::parse(text); },
        [](const json::Value& value) { return sizeof(json::Value) + json::heap_bytes(value); });
    add_type<std::string>(
        "text", {".txt", ".csv"},
        [](std::string_view text, std::string_view /*path*/) -> Result<std::string> {
            return std::string(text);
        },
        [](const std::string& text) { return sizeof(std::string) + json::heap_bytes(text); });
}

Assets::~Assets() {
    if (state_ != nullptr) {
        state_->shutdown();
    }
}

Assets::Assets(Assets&& other) noexcept : state_(std::move(other.state_)) {}

Assets& Assets::operator=(Assets&& other) noexcept {
    if (this != &other) {
        if (state_ != nullptr) {
            state_->shutdown();
        }
        state_ = std::move(other.state_);
    }
    return *this;
}

void Assets::set_job_pool(jobs::Pool* pool) noexcept {
    if (state_ == nullptr) {
        return;
    }
    const std::scoped_lock lock(state_->async_mutex);
    state_->pool = pool;
}

jobs::Pool* Assets::job_pool() const noexcept {
    if (state_ == nullptr) {
        return nullptr;
    }
    const std::scoped_lock lock(state_->async_mutex);
    return state_->pool;
}

void Assets::set_budget(std::size_t max_bytes) {
    if (state_ == nullptr) {
        return;
    }
    const std::scoped_lock lock(state_->mutex);
    state_->budget_bytes = max_bytes;
    if (state_->budget_bytes == 0) {
        state_->lru.clear();
        state_->lru_index.clear();
        state_->cached_bytes = 0;
        return;
    }
    state_->evict_lru_locked(state_->budget_bytes);
}

std::size_t Assets::budget() const noexcept {
    if (state_ == nullptr) {
        return 0;
    }
    const std::scoped_lock lock(state_->mutex);
    return state_->budget_bytes;
}

std::size_t Assets::evict_lru() {
    if (state_ == nullptr) {
        return 0;
    }
    const std::scoped_lock lock(state_->mutex);
    return state_->evict_lru_locked(state_->budget_bytes);
}

std::size_t Assets::evict_lru(std::size_t target_bytes) {
    if (state_ == nullptr) {
        return 0;
    }
    const std::scoped_lock lock(state_->mutex);
    return state_->evict_lru_locked(target_bytes);
}

Assets::Stats Assets::stats() const {
    Stats out;
    if (state_ == nullptr) {
        return out;
    }
    {
        const std::scoped_lock lock(state_->mutex);
        out.budget_bytes = state_->budget_bytes;
        out.cached_assets = state_->lru.size();
        out.cached_bytes = state_->cached_bytes;
        out.evictions = state_->evictions;
        for (const auto& [key, entry] : state_->loaded) {
            if (const auto record = entry.record.lock(); record != nullptr) {
                ++out.live_assets;
                out.live_bytes += record->bytes;
            }
        }
        for (const auto& [path, made] : state_->made) {
            ++out.live_assets;
            out.live_bytes += made.record->bytes;
        }
    }
    {
        const std::scoped_lock lock(state_->async_mutex);
        out.pending_async = state_->pending_async.size();
    }
    return out;
}

void Assets::add_loader(std::string name, entt::id_type id, std::vector<std::string> suffixes,
                        detail::Loader load, detail::StreamLoader load_stream) {
    if (state_ == nullptr) {
        return;
    }
    const std::scoped_lock lock(state_->mutex);
    State::Type type{std::move(name), id, std::move(suffixes), std::move(load),
                     std::move(load_stream)};
    const auto same = std::ranges::find(state_->types, type.name, &State::Type::name);
    if (same != state_->types.end()) {
        *same = std::move(type);
    } else {
        state_->types.push_back(std::move(type));
    }
}

Result<void> Assets::put_record(std::string_view path, entt::id_type id, detail::Value value,
                                std::size_t bytes) {
    if (state_ == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "moved-from Assets instance");
    }
    if (!is_made_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "made assets are named \"made:\" and a name of letters, digits and "
                          "\"_-./\"; got " +
                              quoted(path));
    }
    const std::scoped_lock lock(state_->mutex);
    const auto it = state_->made.find(path);
    if (it != state_->made.end() && it->second.id == id) {
        it->second.record->value = std::move(value);
        it->second.record->bytes = bytes;
        ++it->second.record->version;
        state_->bump_revision();
        return {};
    }
    const std::uint64_t version = it != state_->made.end() ? it->second.record->version + 1 : 1;
    auto record = std::make_shared<detail::Record>(detail::Record{
        .path = std::string(path),
        .type = state_->type_name(id),
        .value = std::move(value),
        .version = version,
        .stamp = std::nullopt,
        .bytes = bytes,
    });
    state_->made.insert_or_assign(std::string(path), State::Made{std::move(record), id});
    state_->bump_revision();
    return {};
}

bool Assets::drop(std::string_view path) {
    if (state_ == nullptr) {
        return false;
    }
    const std::scoped_lock lock(state_->mutex);
    const auto it = state_->made.find(path);
    if (it == state_->made.end()) {
        return false;
    }
    state_->made.erase(it);
    state_->bump_revision();
    return true;
}

Result<std::shared_ptr<detail::Record>> Assets::load_record(std::string_view path,
                                                            entt::id_type id) {
    if (state_ == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "moved-from Assets instance");
    }
    return state_->load_record(path, id);
}

std::shared_ptr<detail::AsyncRequest> Assets::enqueue_async(std::string_view path, entt::id_type id,
                                                            LoadPriority priority) {
    auto request = std::make_shared<detail::AsyncRequest>();
    request->path = std::string(path);
    request->type_id = id;
    request->priority = priority;
    if (state_ == nullptr) {
        request->result = make_error(ErrorCode::InvalidArgument, "moved-from Assets instance");
        request->done = true;
        return request;
    }

    {
        const std::scoped_lock lock(state_->mutex);
        if (path.starts_with(kMadePrefix)) {
            auto result = state_->load_record(path, id);
            const std::scoped_lock req_lock(request->mutex);
            request->started = true;
            request->result = std::move(result);
            request->done = true;
            return request;
        }
        const std::string_view file = file_of(path);
        if (is_project_path(file)) {
            if (const State::Type* type = state_->type_for(file, id);
                type != nullptr && type->id == id) {
                const std::string key = loaded_key(path, type->name);
                if (const auto it = state_->loaded.find(key); it != state_->loaded.end()) {
                    if (auto existing = it->second.record.lock(); existing != nullptr) {
                        state_->touch_lru_locked(key, existing);
                        const std::scoped_lock req_lock(request->mutex);
                        request->started = true;
                        request->result = std::move(existing);
                        request->done = true;
                        return request;
                    }
                }
            }
        }
    }

    bool run_sync = false;
    {
        const std::scoped_lock lock(state_->async_mutex);
        if (state_->shutting_down) {
            const std::scoped_lock req_lock(request->mutex);
            request->result = make_error(ErrorCode::Conflict, "async asset load was cancelled");
            request->done = true;
            return request;
        }
        if (state_->pool != nullptr && state_->pool->thread_count() > 0) {
            request->sequence = ++state_->async_sequence;
            state_->pending_async.push_back(request);
            ++state_->active_async_workers;
            std::shared_ptr<State> state = state_;
            state_->pool->add_task([state = std::move(state)]() { State::drain_one_async(state); });
        } else {
            run_sync = true;
        }
    }

    if (run_sync) {
        auto result = state_->load_record(request->path, request->type_id);
        const std::scoped_lock req_lock(request->mutex);
        request->started = true;
        request->result = std::move(result);
        request->done = true;
        request->cv.notify_all();
    }
    return request;
}

std::optional<FileStamp> Assets::stamp(std::string_view path) const {
    if (state_ == nullptr || !state_->source.stamp || !is_project_path(path)) {
        return std::nullopt;
    }
    return state_->source.stamp(path);
}

bool Assets::can_open_stream() const noexcept {
    return state_ != nullptr && static_cast<bool>(state_->source.open);
}

Result<std::unique_ptr<platform::ReadStream>> Assets::open_stream(std::string_view path) const {
    if (state_ == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "moved-from Assets instance");
    }
    const std::string_view file = file_of(path);
    if (!is_project_path(file)) {
        return make_error(ErrorCode::InvalidArgument,
                          "asset paths are relative to the project folder and separated by '/', "
                          "with no \".\" or \"..\" parts; got " +
                              quoted(path));
    }
    if (!state_->source.open) {
        return make_error(ErrorCode::NotFound,
                          "this asset source does not support streaming " + quoted(path));
    }
    return state_->source.open(file);
}

Result<std::string> Assets::read(std::string_view path, std::string_view type) {
    if (state_ == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "moved-from Assets instance");
    }
    if (!is_project_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "file paths are relative to the project folder and separated by '/', "
                          "with no \".\" or \"..\" parts; got " +
                              quoted(path));
    }
    const std::optional<FileStamp> st =
        state_->source.stamp ? state_->source.stamp(path) : std::optional<FileStamp>{};
    {
        const std::scoped_lock lock(state_->mutex);
        if (const auto seen = state_->seen_stamps.find(path); seen != state_->seen_stamps.end()) {
            if (seen->second != st) {
                seen->second = st;
                state_->bump_revision();
            }
        } else {
            state_->seen_stamps.emplace(std::string(path), st);
        }
    }
    auto text = state_->source.read(path);
    if (!text) {
        return text;
    }
    const std::scoped_lock lock(state_->mutex);
    auto it = state_->watched.find(path);
    if (it == state_->watched.end()) {
        State::Watched watched;
        watched.type = std::string(type);
        watched.stamp = st;
        it = state_->watched.emplace(std::string(path), std::move(watched)).first;
    }
    if (const auto stack = g_loading_stacks.find(state_.get());
        stack != g_loading_stacks.end() && !stack->second.empty() && stack->second.back() != path) {
        it->second.readers.insert(stack->second.back());
    }
    return text;
}

std::vector<Assets::Change> Assets::poll() {
    if (state_ == nullptr) {
        return {};
    }
    std::vector<Change> changes;
    bool bumped = false;

    std::vector<std::string> seen_paths;
    std::vector<std::string> watched_paths;
    {
        const std::scoped_lock lock(state_->mutex);
        seen_paths.reserve(state_->seen_stamps.size());
        for (const auto& [path, unused] : state_->seen_stamps) {
            seen_paths.push_back(path);
        }
        watched_paths.reserve(state_->watched.size());
        for (const auto& [path, unused] : state_->watched) {
            watched_paths.push_back(path);
        }
    }

    std::vector<std::pair<std::string, std::optional<FileStamp>>> seen_updates;
    seen_updates.reserve(seen_paths.size());
    for (const std::string& path : seen_paths) {
        seen_updates.emplace_back(path, state_->source.stamp ? state_->source.stamp(path)
                                                             : std::optional<FileStamp>{});
    }

    std::vector<std::pair<std::string, std::optional<FileStamp>>> watched_updates;
    watched_updates.reserve(watched_paths.size());
    for (const std::string& path : watched_paths) {
        watched_updates.emplace_back(path, state_->source.stamp ? state_->source.stamp(path)
                                                                : std::optional<FileStamp>{});
    }

    struct LoadedCandidate {
        std::string key;
        std::shared_ptr<detail::Record> record;
        std::string path;
        std::string type;
        std::optional<FileStamp> prev_stamp;
        bool forced_changed = false;
    };
    std::vector<LoadedCandidate> candidates;
    {
        const std::scoped_lock lock(state_->mutex);
        for (const auto& [path, current] : seen_updates) {
            if (const auto it = state_->seen_stamps.find(path);
                it != state_->seen_stamps.end() && it->second != current) {
                it->second = current;
                bumped = true;
            }
        }
        for (const auto& [path, st] : watched_updates) {
            const auto it = state_->watched.find(path);
            if (it == state_->watched.end()) {
                continue;
            }
            if (st == it->second.stamp && !it->second.changed) {
                continue;
            }
            it->second.stamp = st;
            it->second.changed = false;
            bumped = true;
            for (const std::string& reader : it->second.readers) {
                mark_changed(reader);
            }
            changes.push_back({path, it->second.type, ++it->second.version,
                               st ? std::string() : std::string("the file is missing")});
        }
        for (auto it = state_->loaded.begin(); it != state_->loaded.end();) {
            const State::LoadedEntry& entry = it->second;
            const std::shared_ptr<detail::Record> record = entry.record.lock();
            if (record == nullptr) {
                if (entry.retained_after_error) {
                    bumped = true;
                }
                state_->erase_lru_locked(it->first);
                it = state_->loaded.erase(it);
                continue;
            }
            candidates.push_back(LoadedCandidate{
                .key = it->first,
                .record = record,
                .path = record->path,
                .type = record->type,
                .prev_stamp = record->stamp,
                .forced_changed = record->changed,
            });
            ++it;
        }
    }

    for (const LoadedCandidate& cand : candidates) {
        const std::string_view file = file_of(cand.path);
        const std::optional<FileStamp> st =
            state_->source.stamp ? state_->source.stamp(file) : std::optional<FileStamp>{};
        if (st == cand.prev_stamp && !cand.forced_changed) {
            continue;
        }

        std::optional<State::Type> type_copy;
        {
            const std::scoped_lock lock(state_->mutex);
            if (const State::Type* t = state_->type_named(cand.type); t != nullptr) {
                type_copy = *t;
            }
        }

        std::string error_msg;
        std::optional<detail::Loaded> reloaded;
        if (!st) {
            error_msg = "the file is missing";
        } else if (!type_copy) {
            error_msg = "no asset type " + cand.type + " loads it any more";
        } else if (type_copy->load_stream && state_->source.open) {
            auto loaded_res = state_->run_stream_loader(*type_copy, cand.path);
            if (!loaded_res) {
                error_msg = loaded_res.error().message;
            } else {
                reloaded = std::move(loaded_res).value();
            }
        } else {
            auto text = state_->source.read(file);
            if (!text) {
                error_msg = text.error().message;
            } else {
                auto loaded_res = state_->run_loader(*type_copy, text.value(), cand.path);
                if (!loaded_res) {
                    error_msg = loaded_res.error().message;
                } else {
                    reloaded = std::move(loaded_res).value();
                }
            }
        }

        const std::scoped_lock lock(state_->mutex);
        cand.record->stamp = st;
        cand.record->changed = false;
        bumped = true;
        Change change{cand.path, cand.type, cand.record->version, error_msg};
        auto entry_it = state_->loaded.find(cand.key);
        if (reloaded) {
            cand.record->value = std::move(reloaded->value);
            cand.record->bytes = reloaded->bytes;
            change.version = ++cand.record->version;
            if (entry_it != state_->loaded.end()) {
                entry_it->second.retained_after_error = false;
            }
            state_->touch_lru_locked(cand.key, cand.record);
        } else if (entry_it != state_->loaded.end()) {
            entry_it->second.retained_after_error = true;
        }
        changes.push_back(std::move(change));
    }

    if (bumped) {
        state_->bump_revision();
    }
    std::ranges::sort(changes, {}, &Change::path);
    return changes;
}

void Assets::mark_changed(std::string_view path) {
    if (state_ == nullptr) {
        return;
    }
    const std::scoped_lock lock(state_->mutex);
    bool hit = false;
    for (const auto& [key, entry] : state_->loaded) {
        const std::shared_ptr<detail::Record> record = entry.record.lock();
        if (record != nullptr && (record->path == path || file_of(record->path) == path)) {
            record->changed = true;
            hit = true;
        }
    }
    if (const auto it = state_->watched.find(path); it != state_->watched.end()) {
        it->second.changed = true;
        hit = true;
    }
    if (state_->seen_stamps.contains(path)) {
        hit = true;
    }
    if (hit) {
        state_->bump_revision();
    }
}

std::vector<Assets::Info> Assets::list() const {
    if (state_ == nullptr) {
        return {};
    }
    const std::scoped_lock lock(state_->mutex);
    std::vector<Info> infos;
    for (const auto& [key, entry] : state_->loaded) {
        if (const std::shared_ptr<detail::Record> record = entry.record.lock(); record != nullptr) {
            const std::size_t lru_refs = state_->lru_index.contains(key) ? 1U : 0U;
            const std::size_t external_refs =
                static_cast<std::size_t>(record.use_count()) > (1U + lru_refs)
                    ? static_cast<std::size_t>(record.use_count()) - 1U - lru_refs
                    : 0U;
            infos.push_back(
                {record->path, record->type, external_refs, record->version, record->bytes});
        }
    }
    for (const auto& [path, watched] : state_->watched) {
        infos.push_back({path, watched.type, 0, watched.version, 0});
    }
    for (const auto& [path, made] : state_->made) {
        infos.push_back({path, made.record->type,
                         static_cast<std::size_t>(made.record.use_count() - 1),
                         made.record->version, made.record->bytes});
    }
    std::ranges::sort(infos, {}, &Info::path);
    return infos;
}

std::uint64_t Assets::revision() const noexcept {
    return (state_ != nullptr && state_->revision != nullptr)
               ? state_->revision->load(std::memory_order_acquire)
               : 0;
}

std::shared_ptr<const std::atomic<std::uint64_t>> Assets::revision_token() const noexcept {
    return state_ != nullptr ? state_->revision : nullptr;
}

namespace {

struct AttachedAssets {
    Assets* assets = nullptr;
};

}

void attach(entt::registry& registry, Assets& assets) {
    registry.ctx().insert_or_assign(AttachedAssets{&assets});
}

Assets* assets_of(const entt::registry& registry) {
    const auto* attached = registry.ctx().find<AttachedAssets>();
    return attached != nullptr ? attached->assets : nullptr;
}

}
