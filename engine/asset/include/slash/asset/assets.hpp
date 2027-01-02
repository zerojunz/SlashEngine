#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <entt/core/type_info.hpp>
#include <entt/entity/fwd.hpp>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::asset {

inline constexpr std::string_view kSubresource = "::";

[[nodiscard]] constexpr std::string_view file_of(std::string_view path) noexcept {
    return path.substr(0, std::min(path.find(kSubresource), path.size()));
}

[[nodiscard]] constexpr std::string_view subresource_of(std::string_view path) noexcept {
    const std::size_t at = path.find(kSubresource);
    return at == std::string_view::npos ? std::string_view()
                                        : path.substr(at + kSubresource.size());
}

inline constexpr std::string_view kMadePrefix = "made:";

[[nodiscard]] bool is_made_path(std::string_view path) noexcept;

inline constexpr std::string_view kNotMadeYet = "nothing has made ";

[[nodiscard]] inline bool not_made_yet(std::string_view message) noexcept {
    return message.starts_with(kNotMadeYet);
}

using platform::FileStamp;

using StreamOpener =
    std::function<Result<std::unique_ptr<platform::ReadStream>>(std::string_view path)>;

struct FileSource {
    std::function<Result<std::string>(std::string_view path)> read;
    std::function<std::optional<FileStamp>(std::string_view path)> stamp;
    StreamOpener open = nullptr;
    std::size_t source_bytes = 0;
};

[[nodiscard]] FileSource folder_source(std::string folder);

enum class LoadPriority : std::uint8_t {
    Low = 0,
    Normal = 1,
    High = 2,
    Critical = 3,
};

namespace detail {

using Value = std::shared_ptr<const void>;

struct Loaded {
    Value value;
    std::size_t bytes = 0;
    bool retains_opener = false;
};
using Loader = std::function<Result<Loaded>(std::string_view text, std::string_view path)>;
using StreamLoader = std::function<Result<Loaded>(std::string_view path, const StreamOpener& open)>;

struct Record {
    std::string path;
    std::string type;
    Value value;
    std::uint64_t version = 1;
    std::optional<FileStamp> stamp;
    std::size_t bytes = 0;
    bool changed = false;
};

struct AsyncRequest {
    std::string path;
    entt::id_type type_id = 0;
    LoadPriority priority = LoadPriority::Normal;
    std::uint64_t sequence = 0;

    mutable std::mutex mutex;
    mutable std::condition_variable cv;
    bool done = false;
    bool started = false;
    std::atomic<bool> cancelled{false};
    std::optional<Result<std::shared_ptr<Record>>> result;
};

}

template <typename T>
class Handle {
public:
    Handle() = default;

    [[nodiscard]] const T* get() const { return static_cast<const T*>(record_->value.get()); }
    [[nodiscard]] const T& operator*() const { return *get(); }
    [[nodiscard]] const T* operator->() const { return get(); }
    [[nodiscard]] std::shared_ptr<const T> share() const {
        return std::static_pointer_cast<const T>(record_->value);
    }

    [[nodiscard]] const std::string& path() const { return record_->path; }
    [[nodiscard]] std::uint64_t version() const { return record_->version; }
    [[nodiscard]] const void* identity() const noexcept { return record_.get(); }
    [[nodiscard]] explicit operator bool() const noexcept { return record_ != nullptr; }

private:
    friend class Assets;
    template <typename U>
    friend class AsyncHandle;
    explicit Handle(std::shared_ptr<detail::Record> record) : record_(std::move(record)) {}

    std::shared_ptr<detail::Record> record_;
};

template <typename T>
class AsyncHandle {
public:
    AsyncHandle() = default;

    [[nodiscard]] bool valid() const noexcept { return request_ != nullptr; }

    [[nodiscard]] bool ready() const noexcept {
        if (request_ == nullptr) {
            return false;
        }
        const std::scoped_lock lock(request_->mutex);
        return request_->done;
    }

    [[nodiscard]] bool cancelled() const noexcept {
        return request_ != nullptr && request_->cancelled.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool failed() const noexcept {
        if (request_ == nullptr) {
            return false;
        }
        const std::scoped_lock lock(request_->mutex);
        return request_->done && (!request_->result.has_value() || !request_->result->ok());
    }

    [[nodiscard]] LoadPriority priority() const noexcept {
        return request_ != nullptr ? request_->priority : LoadPriority::Normal;
    }

    void cancel() noexcept {
        if (request_ == nullptr) {
            return;
        }
        request_->cancelled.store(true, std::memory_order_release);
        const std::scoped_lock lock(request_->mutex);
        if (!request_->started && !request_->done) {
            request_->result = make_error(ErrorCode::Conflict, "async asset load was cancelled");
            request_->done = true;
            request_->cv.notify_all();
        }
    }

    void wait() const {
        if (request_ == nullptr) {
            return;
        }
        std::unique_lock lock(request_->mutex);
        request_->cv.wait(lock, [&]() { return request_->done; });
    }

    [[nodiscard]] Result<Handle<T>> get() const {
        if (request_ == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "empty async asset handle");
        }
        std::unique_lock lock(request_->mutex);
        request_->cv.wait(lock, [&]() { return request_->done; });
        if (!request_->result.has_value()) {
            return make_error(ErrorCode::Unknown, "async asset load completed without a result");
        }
        if (!request_->result->ok()) {
            return request_->result->error();
        }
        return Handle<T>(request_->result->value());
    }

private:
    friend class Assets;
    explicit AsyncHandle(std::shared_ptr<detail::AsyncRequest> request)
        : request_(std::move(request)) {}

    std::shared_ptr<detail::AsyncRequest> request_;
};

class Assets {
public:
    explicit Assets(FileSource source);
    ~Assets();

    Assets(const Assets&) = delete;
    Assets& operator=(const Assets&) = delete;
    Assets(Assets&& other) noexcept;
    Assets& operator=(Assets&& other) noexcept;

    template <typename T>
    void add_type(std::string name, std::vector<std::string> suffixes,
                  std::function<Result<T>(std::string_view text, std::string_view path)> load,
                  std::function<std::size_t(const T& asset)> bytes = {}) {
        detail::Loader loader = [load = std::move(load), bytes = std::move(bytes)](
                                    std::string_view text,
                                    std::string_view path) -> Result<detail::Loaded> {
            auto loaded = load(text, path);
            if (!loaded) {
                return loaded.error();
            }
            auto value = std::make_shared<const T>(std::move(loaded).value());
            const std::size_t size = bytes ? bytes(*value) : text.size();
            return detail::Loaded{std::move(value), size};
        };
        const entt::id_type id = entt::type_hash<T>::value();
        add_loader(std::move(name), id, std::move(suffixes), std::move(loader));
    }

    template <typename T>
    void add_stream_type(
        std::string name, std::vector<std::string> suffixes,
        std::function<Result<T>(std::string_view text, std::string_view path)> load,
        std::function<Result<T>(std::string_view path, const StreamOpener& open)> load_stream,
        std::function<std::size_t(const T& asset)> bytes = {},
        std::function<bool(const T& asset)> retains_opener = {}) {
        detail::Loader loader = [load = std::move(load),
                                 bytes](std::string_view text,
                                        std::string_view path) -> Result<detail::Loaded> {
            auto loaded = load(text, path);
            if (!loaded) {
                return loaded.error();
            }
            auto value = std::make_shared<const T>(std::move(loaded).value());
            const std::size_t size = bytes ? bytes(*value) : text.size();
            return detail::Loaded{std::move(value), size, false};
        };
        detail::StreamLoader stream_loader =
            [load_stream = std::move(load_stream), bytes,
             retains_opener = std::move(retains_opener)](
                std::string_view path, const StreamOpener& open) -> Result<detail::Loaded> {
            auto loaded = load_stream(path, open);
            if (!loaded) {
                return loaded.error();
            }
            auto value = std::make_shared<const T>(std::move(loaded).value());
            const std::size_t size = bytes ? bytes(*value) : sizeof(T);
            const bool keeps_opener = retains_opener ? retains_opener(*value) : true;
            return detail::Loaded{std::move(value), size, keeps_opener};
        };
        const entt::id_type id = entt::type_hash<T>::value();
        add_loader(std::move(name), id, std::move(suffixes), std::move(loader),
                   std::move(stream_loader));
    }

    template <typename T>
    [[nodiscard]] Result<Handle<T>> load(std::string_view path) {
        auto record = load_record(path, entt::type_hash<T>::value());
        if (!record) {
            return record.error();
        }
        return Handle<T>(std::move(record).value());
    }

    void set_job_pool(jobs::Pool* pool) noexcept;
    [[nodiscard]] jobs::Pool* job_pool() const noexcept;

    template <typename T>
    [[nodiscard]] AsyncHandle<T> load_async(std::string_view path,
                                            LoadPriority priority = LoadPriority::Normal) {
        return AsyncHandle<T>(enqueue_async(path, entt::type_hash<T>::value(), priority));
    }

    void set_budget(std::size_t max_bytes);
    [[nodiscard]] std::size_t budget() const noexcept;
    std::size_t evict_lru();
    std::size_t evict_lru(std::size_t target_bytes);

    struct Stats {
        std::size_t live_assets = 0;
        std::size_t cached_assets = 0;
        std::size_t live_bytes = 0;
        std::size_t cached_bytes = 0;
        std::size_t budget_bytes = 0;
        std::uint64_t evictions = 0;
        std::size_t pending_async = 0;
    };
    [[nodiscard]] Stats stats() const;

    template <typename T>
    Result<void> put(std::string_view path, T value, std::size_t bytes = sizeof(T)) {
        return put_record(path, entt::type_hash<T>::value(),
                          std::make_shared<const T>(std::move(value)), bytes);
    }
    bool drop(std::string_view path);

    [[nodiscard]] std::optional<FileStamp> stamp(std::string_view path) const;
    [[nodiscard]] bool can_open_stream() const noexcept;
    [[nodiscard]] Result<std::unique_ptr<platform::ReadStream>>
    open_stream(std::string_view path) const;
    [[nodiscard]] Result<std::string> read(std::string_view path, std::string_view type);

    struct Change {
        std::string path;
        std::string type;
        std::uint64_t version = 0;
        std::string error;
    };
    std::vector<Change> poll();
    void mark_changed(std::string_view path);

    struct Info {
        std::string path;
        std::string type;
        std::size_t refs = 0;
        std::uint64_t version = 0;
        std::size_t bytes = 0;
    };
    [[nodiscard]] std::vector<Info> list() const;
    [[nodiscard]] std::uint64_t revision() const noexcept;
    [[nodiscard]] std::shared_ptr<const std::atomic<std::uint64_t>> revision_token() const noexcept;

private:
    struct State;

    void add_loader(std::string name, entt::id_type id, std::vector<std::string> suffixes,
                    detail::Loader load, detail::StreamLoader load_stream = {});
    Result<std::shared_ptr<detail::Record>> load_record(std::string_view path, entt::id_type id);
    std::shared_ptr<detail::AsyncRequest> enqueue_async(std::string_view path, entt::id_type id,
                                                        LoadPriority priority);
    Result<void> put_record(std::string_view path, entt::id_type id, detail::Value value,
                            std::size_t bytes);

    std::shared_ptr<State> state_;
};

void attach(entt::registry& registry, Assets& assets);
[[nodiscard]] Assets* assets_of(const entt::registry& registry);

}
