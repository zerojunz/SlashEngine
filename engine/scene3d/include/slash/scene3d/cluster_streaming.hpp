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
};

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

}
