#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace slash::render {

struct BindlessHandle {
    std::uint32_t index = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] bool valid() const noexcept { return generation != 0U; }
    bool operator==(const BindlessHandle&) const = default;
};

enum class BindlessResourceKind : std::uint8_t {
    Texture2D,
    Texture3D,
    TextureCube,
    Sampler,
    StorageBuffer,
};

struct BindlessDescriptorEntry {
    std::uint64_t resource_id = 0U;
    BindlessResourceKind kind = BindlessResourceKind::Texture2D;
    std::uint32_t generation = 0U;
    bool occupied = false;
    bool dirty = false;
};

class BindlessDescriptorTable {
public:
    static constexpr std::uint32_t kDefaultCapacity = 4096U;
    static constexpr std::uint32_t kMaxCapacity = 65536U;

    explicit BindlessDescriptorTable(std::uint32_t capacity = kDefaultCapacity);

    [[nodiscard]] Result<BindlessHandle> allocate(std::uint64_t resource_id,
                                                  BindlessResourceKind kind);
    bool release(BindlessHandle handle);
    [[nodiscard]] bool is_alive(BindlessHandle handle) const noexcept;
    [[nodiscard]] std::optional<BindlessDescriptorEntry> lookup(BindlessHandle handle) const;
    [[nodiscard]] std::vector<std::uint32_t> consume_dirty_indices();

    [[nodiscard]] std::uint32_t capacity() const noexcept {
        return static_cast<std::uint32_t>(entries_.size());
    }
    [[nodiscard]] std::uint32_t active_count() const noexcept { return active_count_; }

private:
    std::vector<BindlessDescriptorEntry> entries_;
    std::vector<std::uint32_t> free_list_;
    std::uint32_t active_count_ = 0U;
};

struct DrawIndexedIndirectCommand {
    std::uint32_t index_count = 0U;
    std::uint32_t instance_count = 1U;
    std::uint32_t first_index = 0U;
    std::int32_t vertex_offset = 0;
    std::uint32_t first_instance = 0U;
};

struct MultiDrawBatchItem {
    std::uint64_t pipeline_hash = 0U;
    std::uint32_t material_bindless_index = 0U;
    DrawIndexedIndirectCommand command{};
};

struct MultiDrawIndirectGroup {
    std::uint64_t pipeline_hash = 0U;
    std::uint32_t command_offset = 0U;
    std::uint32_t command_count = 0U;
    std::uint32_t max_draw_count = 0U;
};

struct MultiDrawIndirectBuffer {
    std::vector<DrawIndexedIndirectCommand> commands;
    std::vector<std::uint32_t> material_bindless_indices;
    std::vector<std::uint32_t> draw_counts;
    std::vector<MultiDrawIndirectGroup> groups;
};

[[nodiscard]] MultiDrawIndirectBuffer
build_multi_draw_indirect(const std::vector<MultiDrawBatchItem>& items);

struct LogZClusterConfig {
    std::uint32_t tiles_x = 16U;
    std::uint32_t tiles_y = 9U;
    std::uint32_t slices_z = 24U;
    float near_z = 0.1F;
    float far_z = 500.0F;
    std::uint32_t max_lights_per_cluster = 64U;
};

struct ClusterPointLight {
    Vec3 view_position{};
    float radius = 1.0F;
    std::uint32_t light_index = 0U;
};

struct LogZClusterAssignment {
    std::vector<std::uint32_t> offsets;
    std::vector<std::uint32_t> counts;
    std::vector<std::uint32_t> indices;
    std::uint32_t overflow_drops = 0U;
};

class LogZClusterGrid {
public:
    explicit LogZClusterGrid(const LogZClusterConfig& config = {}) noexcept;

    [[nodiscard]] const LogZClusterConfig& config() const noexcept { return config_; }
    [[nodiscard]] std::uint32_t cluster_count() const noexcept {
        return config_.tiles_x * config_.tiles_y * config_.slices_z;
    }

    [[nodiscard]] std::uint32_t slice_for_view_z(float view_z) const noexcept;
    [[nodiscard]] std::pair<float, float> slice_z_bounds(std::uint32_t slice) const noexcept;

    [[nodiscard]] LogZClusterAssignment
    assign_point_lights(const std::vector<ClusterPointLight>& lights, float fov_y_rad,
                        float aspect) const;

private:
    LogZClusterConfig config_;
    float log_far_over_near_ = 1.0F;
};

enum class Texture3DFormat : std::uint8_t {
    Rgba8Unorm,
    Rgba16Float,
    R11G11B10Float,
    R8Unorm,
    Bc7Unorm,
};

struct Texture3DVolumeDesc {
    std::uint32_t width = 0U;
    std::uint32_t height = 0U;
    std::uint32_t depth = 0U;
    std::uint32_t mip_levels = 1U;
    Texture3DFormat format = Texture3DFormat::Rgba16Float;
};

[[nodiscard]] Result<std::uint64_t> compute_texture3d_byte_size(const Texture3DVolumeDesc& desc);

}
