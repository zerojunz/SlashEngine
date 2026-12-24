#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/virtual_geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace slash::scene3d {

struct ClusterPage {
    std::uint64_t offset = 0;
    std::uint32_t bytes = 0;
    std::uint32_t decoded_bytes = 0;
};

struct ClusterPageIndex {
    std::uint32_t version = 0;
    ClusterHierarchy hierarchy;
    std::vector<std::uint32_t> index_counts;
    std::vector<std::uint32_t> vertex_counts;
    std::vector<std::uint32_t> encoded_vertex_bytes;
    std::vector<std::uint32_t> encoded_index_bytes;
    std::vector<ClusterPage> pages;
};

[[nodiscard]] std::vector<std::uint8_t> write_cluster_pages(const ClusterHierarchy& hierarchy);
[[nodiscard]] std::vector<std::uint8_t>
write_cluster_pages(const ClusterHierarchy& hierarchy, std::span<const render::Vertex3D> vertices);

using ClusterPageReader =
    std::function<Result<std::vector<std::uint8_t>>(std::uint64_t offset, std::size_t bytes)>;

[[nodiscard]] ClusterPageReader
cluster_pages_in_memory(std::shared_ptr<const std::vector<std::uint8_t>> file);

[[nodiscard]] Result<ClusterPageIndex> read_cluster_page_index(const ClusterPageReader& read);

struct ClusterStreamingSettings {
    std::size_t pool_bytes = 0;
    std::size_t max_page_loads = 32;
    bool async_reads = false;
    bool operator==(const ClusterStreamingSettings&) const = default;
};

[[nodiscard]] ClusterStreamingSettings cluster_streaming_settings(const json::Value& rendering);

struct ClusterStreamingStats {
    std::size_t resident_pages = 0;
    std::size_t resident_bytes = 0;
    std::size_t compressed_bytes = 0;
    std::size_t pending_pages = 0;
    std::size_t loads = 0;
    std::size_t evictions = 0;
    std::size_t in_flight_pages = 0;
};

// NOLINTNEXTLINE(performance-enum-size)
enum class ClusterStreamSurfaceId : std::uint32_t { None = 0 };

class ClusterStreamer {
public:
    [[nodiscard]] static Result<ClusterStreamer> open(ClusterPageReader read,
                                                      const ClusterStreamingSettings& settings);

    [[nodiscard]] std::vector<std::uint32_t> select(const ClusterView& view);

    Result<void> update();

    void set_settings(const ClusterStreamingSettings& settings) { settings_ = settings; }

    [[nodiscard]] const ClusterHierarchy& hierarchy() const noexcept { return index_.hierarchy; }
    [[nodiscard]] bool paged_vertices() const noexcept { return index_.version >= 2; }
    [[nodiscard]] bool resident(std::size_t group) const { return resident_.at(group) != 0; }
    [[nodiscard]] ClusterStreamingStats stats() const;

private:
    ClusterStreamer() = default;
    Result<void> load(std::size_t group);
    bool evict_one();

    ClusterPageReader read_;
    ClusterStreamingSettings settings_;
    ClusterPageIndex index_;
    std::vector<std::uint8_t> resident_;
    std::vector<std::uint64_t> used_;
    std::vector<std::vector<std::uint32_t>> coarser_;
    std::vector<std::vector<std::uint32_t>> finer_;
    std::vector<float> wanted_;
    std::uint64_t tick_ = 1;
    std::size_t loads_left_ = 0;
    ClusterStreamingStats stats_;
};

class ClusterStreamPool {
public:
    explicit ClusterStreamPool(const ClusterStreamingSettings& settings = {});
    ClusterStreamPool(const ClusterStreamPool&) = delete;
    ClusterStreamPool& operator=(const ClusterStreamPool&) = delete;
    ClusterStreamPool(ClusterStreamPool&&) = delete;
    ClusterStreamPool& operator=(ClusterStreamPool&&) = delete;
    ~ClusterStreamPool();

    [[nodiscard]] Result<ClusterStreamSurfaceId> add_surface(ClusterPageReader read);
    void remove_surface(ClusterStreamSurfaceId id);

    void set_settings(const ClusterStreamingSettings& settings);
    [[nodiscard]] const ClusterStreamingSettings& settings() const noexcept { return settings_; }

    [[nodiscard]] std::vector<std::uint32_t> select(ClusterStreamSurfaceId id,
                                                    const ClusterView& view);
    void apply_feedback(ClusterStreamSurfaceId id, std::span<const std::uint32_t> feedback);

    Result<void> update();
    Result<void> wait_idle();

    [[nodiscard]] const ClusterHierarchy* hierarchy(ClusterStreamSurfaceId id) const noexcept;
    [[nodiscard]] bool paged_vertices(ClusterStreamSurfaceId id) const noexcept;
    [[nodiscard]] bool resident(ClusterStreamSurfaceId id, std::size_t group) const;
    [[nodiscard]] std::uint64_t residency_revision(ClusterStreamSurfaceId id) const noexcept;
    [[nodiscard]] ClusterStreamingStats stats() const noexcept;

private:
    struct Surface;
    struct AsyncState;
    struct AsyncResult;
    struct PendingRef {
        ClusterStreamSurfaceId surface_id = ClusterStreamSurfaceId::None;
        std::uint64_t surface_gen = 0;
        std::size_t group = 0;
    };

    Result<void> drain_completed();
    Result<void> publish_result(const AsyncResult& result);
    bool evict_one_global();
    void trim_to_budget();
    void refresh_pending_pages();
    void wait_for_worker_idle();
    [[nodiscard]] bool has_in_flight_child(const Surface& surface, std::size_t group) const;
    [[nodiscard]] bool parents_resident(const Surface& surface, std::size_t group) const;
    [[nodiscard]] bool parents_in_flight(const Surface& surface, std::size_t group) const;
    void mark_ancestors_used(Surface& surface, std::size_t group) const;
    void ensure_worker_started();
    void stop_worker();

    ClusterStreamingSettings settings_;
    std::vector<std::unique_ptr<Surface>> surfaces_;
    std::vector<PendingRef> pending_refs_;
    std::uint32_t next_surface_id_ = 1;
    std::uint64_t next_surface_gen_ = 1;
    std::uint64_t tick_ = 1;
    std::size_t in_flight_bytes_ = 0;
    ClusterStreamingStats stats_;
    std::unique_ptr<AsyncState> async_;
};

}
