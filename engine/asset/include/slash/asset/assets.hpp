#pragma once

#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <entt/core/type_info.hpp>
#include <entt/entity/fwd.hpp>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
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
    explicit Handle(std::shared_ptr<detail::Record> record) : record_(std::move(record)) {}

    std::shared_ptr<detail::Record> record_;
};

class Assets {
public:
    explicit Assets(FileSource source);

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

    template <typename T>
    Result<void> put(std::string_view path, T value, std::size_t bytes = sizeof(T)) {
        return put_record(path, entt::type_hash<T>::value(),
                          std::make_shared<const T>(std::move(value)), bytes);
    }
    bool drop(std::string_view path);

    [[nodiscard]] std::optional<FileStamp> stamp(std::string_view path) const;
    [[nodiscard]] bool can_open_stream() const noexcept { return static_cast<bool>(source_.open); }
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
    [[nodiscard]] std::uint64_t revision() const noexcept {
        return revision_ != nullptr ? revision_->load(std::memory_order_acquire) : 0;
    }
    [[nodiscard]] std::shared_ptr<const std::atomic<std::uint64_t>>
    revision_token() const noexcept {
        return revision_;
    }

private:
    struct Type {
        std::string name;
        entt::id_type id;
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

    [[nodiscard]] Result<detail::Loaded> run_loader(const Type& type, std::string_view text,
                                                    std::string_view path);
    [[nodiscard]] Result<detail::Loaded> run_stream_loader(const Type& type, std::string_view path);

    void add_loader(std::string name, entt::id_type id, std::vector<std::string> suffixes,
                    detail::Loader load, detail::StreamLoader load_stream = {});
    [[nodiscard]] const Type* type_for(std::string_view path, entt::id_type id) const;
    [[nodiscard]] const Type* type_named(std::string_view name) const;
    Result<std::shared_ptr<detail::Record>> load_record(std::string_view path, entt::id_type id);
    Result<void> put_record(std::string_view path, entt::id_type id, detail::Value value,
                            std::size_t bytes);
    [[nodiscard]] std::string type_name(entt::id_type id) const;

    struct Made {
        std::shared_ptr<detail::Record> record;
        entt::id_type id = 0;
    };

    struct LoadedEntry {
        std::weak_ptr<detail::Record> record;
        bool retained_after_error = false;
    };

    void bump_revision() noexcept {
        if (revision_ != nullptr) {
            revision_->fetch_add(1, std::memory_order_acq_rel);
        }
    }

    FileSource source_;
    std::vector<Type> types_;
    std::map<std::string, LoadedEntry, std::less<>> loaded_;
    std::map<std::string, Watched, std::less<>> watched_;
    std::map<std::string, Made, std::less<>> made_;
    std::map<std::string, std::optional<FileStamp>, std::less<>> seen_stamps_;
    std::vector<std::string> loading_;
    std::shared_ptr<std::atomic<std::uint64_t>> revision_ =
        std::make_shared<std::atomic<std::uint64_t>>(1);
};

void attach(entt::registry& registry, Assets& assets);
[[nodiscard]] Assets* assets_of(const entt::registry& registry);

}
