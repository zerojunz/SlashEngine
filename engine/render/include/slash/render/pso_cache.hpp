#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/pipelines.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::render {

struct PsoCacheFingerprint {
    Backend backend = Backend::Null;
    std::string driver{};      // NOLINT(readability-redundant-member-init)
    std::string device_name{}; // NOLINT(readability-redundant-member-init)
    std::uint32_t engine_version = 1;

    friend bool operator==(const PsoCacheFingerprint&, const PsoCacheFingerprint&) = default;
};

struct PsoCacheStats {
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t stored_blobs = 0;
    std::uint64_t stored_keys = 0;
    std::uint64_t bytes_used = 0;
    std::uint64_t evictions = 0;
    std::uint64_t warmed = 0;
};

class PsoCache {
public:
    static constexpr std::size_t kDefaultMaxBytes = std::size_t{64} * 1024U * 1024U;

    explicit PsoCache(PsoCacheFingerprint fingerprint = {},
                      std::size_t max_bytes = kDefaultMaxBytes);

    [[nodiscard]] const PsoCacheFingerprint& fingerprint() const noexcept { return fingerprint_; }
    [[nodiscard]] std::size_t max_bytes() const;

    void set_max_bytes(std::size_t max_bytes);

    void record_key(const PipelineKey& key);
    [[nodiscard]] std::vector<PipelineKey> keys() const;

    void put_blob(std::string_view key, std::span<const std::uint8_t> data);
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> get_blob(std::string_view key);
    void clear();

    [[nodiscard]] Result<std::string> serialize() const;
    [[nodiscard]] Result<bool> deserialize(std::string_view bytes);

    [[nodiscard]] Result<void> save_file(std::string_view path) const;
    [[nodiscard]] Result<bool> load_file(std::string_view path);

    [[nodiscard]] PsoCacheStats stats() const;
    void note_warmed(std::uint64_t count = 1U);

private:
    struct TransparentHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        std::size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    struct BlobEntry {
        std::vector<std::uint8_t> data;
        std::list<std::string>::iterator lru_it;
    };

    void evict_locked();

    PsoCacheFingerprint fingerprint_;
    std::size_t max_bytes_ = kDefaultMaxBytes;
    mutable std::mutex mutex_;
    std::vector<PipelineKey> keys_;
    std::list<std::string> lru_;
    std::unordered_map<std::string, BlobEntry, TransparentHash, std::equal_to<>> blobs_;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t bytes_used_ = 0;
    std::uint64_t evictions_ = 0;
    std::uint64_t warmed_ = 0;
};

struct PrewarmProgress {
    std::uint32_t total = 0;
    std::uint32_t completed = 0;
    std::uint32_t failed = 0;
    bool cancelled = false;
};

class PsoPrewarmer {
public:
    using Builder = std::function<Result<void>(const PipelineKey&)>;

    PsoPrewarmer() = default;
    ~PsoPrewarmer();

    PsoPrewarmer(const PsoPrewarmer&) = delete;
    PsoPrewarmer& operator=(const PsoPrewarmer&) = delete;
    PsoPrewarmer(PsoPrewarmer&&) = delete;
    PsoPrewarmer& operator=(PsoPrewarmer&&) = delete;

    void start(std::vector<PipelineKey> keys, Builder builder, jobs::Pool* pool = nullptr,
               PsoCache* cache = nullptr);
    void cancel() noexcept;
    void wait();

    [[nodiscard]] PrewarmProgress progress() const noexcept;
    [[nodiscard]] bool done() const;

private:
    mutable std::mutex state_mutex_;
    jobs::Pool* pool_ = nullptr;
    std::uint64_t group_id_ = 0;
    bool has_group_ = false;
    std::atomic<std::uint32_t> total_{0};
    std::atomic<std::uint32_t> completed_{0};
    std::atomic<std::uint32_t> failed_{0};
    std::atomic<bool> cancelled_{false};
};

}
