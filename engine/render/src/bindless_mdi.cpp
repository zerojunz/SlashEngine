#include "slash/render/bindless_mdi.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <optional>
#include <utility>

namespace slash::render {
namespace {

[[nodiscard]] LogZClusterConfig sanitize_cluster_config(const LogZClusterConfig& in) noexcept {
    LogZClusterConfig cfg = in;
    cfg.tiles_x = std::clamp(cfg.tiles_x, 1U, 64U);
    cfg.tiles_y = std::clamp(cfg.tiles_y, 1U, 64U);
    cfg.slices_z = std::clamp(cfg.slices_z, 1U, 64U);
    cfg.near_z =
        (std::isfinite(cfg.near_z) && cfg.near_z > 1.0e-4F) ? std::min(cfg.near_z, 1.0e4F) : 0.1F;
    const float min_far = cfg.near_z * 1.1F;
    cfg.far_z = (std::isfinite(cfg.far_z) && cfg.far_z > min_far)
                    ? std::min(cfg.far_z, 1.0e6F)
                    : std::min(std::max(cfg.near_z * 100.0F, 500.0F), 1.0e6F);
    cfg.max_lights_per_cluster = std::clamp(cfg.max_lights_per_cluster, 1U, 256U);
    return cfg;
}

[[nodiscard]] bool is_valid_texture3d_format(Texture3DFormat fmt) noexcept {
    switch (fmt) {
    case Texture3DFormat::Rgba8Unorm:
    case Texture3DFormat::Rgba16Float:
    case Texture3DFormat::R11G11B10Float:
    case Texture3DFormat::R8Unorm:
    case Texture3DFormat::Bc7Unorm:
        return true;
    }
    return false;
}

[[nodiscard]] std::uint64_t mip_byte_size_3d(std::uint32_t w, std::uint32_t h, std::uint32_t d,
                                             Texture3DFormat fmt) noexcept {
    const std::uint64_t voxels = static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) *
                                 static_cast<std::uint64_t>(d);
    switch (fmt) {
    case Texture3DFormat::Rgba8Unorm:
    case Texture3DFormat::R11G11B10Float:
        return voxels * 4ULL;
    case Texture3DFormat::Rgba16Float:
        return voxels * 8ULL;
    case Texture3DFormat::R8Unorm:
        return voxels;
    case Texture3DFormat::Bc7Unorm: {
        const std::uint64_t bx = (static_cast<std::uint64_t>(w) + 3ULL) / 4ULL;
        const std::uint64_t by = (static_cast<std::uint64_t>(h) + 3ULL) / 4ULL;
        return bx * by * 16ULL * static_cast<std::uint64_t>(d);
    }
    }
    return 0ULL;
}

[[nodiscard]] std::uint32_t max_mips_for_dims(std::uint32_t w, std::uint32_t h,
                                              std::uint32_t d) noexcept {
    std::uint32_t m = std::max(w, std::max(h, d));
    std::uint32_t levels = 1U;
    while (m > 1U) {
        m >>= 1U;
        ++levels;
    }
    return levels;
}

}

BindlessDescriptorTable::BindlessDescriptorTable(std::uint32_t capacity) {
    const std::uint32_t cap = std::clamp(capacity, 1U, kMaxCapacity);
    entries_.resize(cap);
    free_list_.reserve(cap);
    for (std::uint32_t i = cap; i > 0U; --i) {
        free_list_.push_back(i - 1U);
    }
}

Result<BindlessHandle> BindlessDescriptorTable::allocate(std::uint64_t resource_id,
                                                         BindlessResourceKind kind) {
    if (resource_id == 0U) {
        return make_error(ErrorCode::InvalidArgument, "bindless resource_id must be non-zero");
    }
    if (free_list_.empty()) {
        return make_error(ErrorCode::Conflict, "bindless descriptor table capacity exhausted");
    }
    const std::uint32_t idx = free_list_.back();
    free_list_.pop_back();
    BindlessDescriptorEntry& slot = entries_[idx];
    slot.generation = slot.generation == 0xFFFFFFFFU ? 1U : (slot.generation + 1U);
    slot.resource_id = resource_id;
    slot.kind = kind;
    slot.occupied = true;
    slot.dirty = true;
    ++active_count_;
    return BindlessHandle{.index = idx, .generation = slot.generation};
}

bool BindlessDescriptorTable::release(BindlessHandle handle) {
    if (!is_alive(handle)) {
        return false;
    }
    BindlessDescriptorEntry& slot = entries_[handle.index];
    slot.occupied = false;
    slot.resource_id = 0U;
    slot.dirty = true;
    free_list_.push_back(handle.index);
    --active_count_;
    return true;
}

bool BindlessDescriptorTable::is_alive(BindlessHandle handle) const noexcept {
    if (!handle.valid() || handle.index >= entries_.size()) {
        return false;
    }
    const BindlessDescriptorEntry& slot = entries_[handle.index];
    return slot.occupied && slot.generation == handle.generation;
}

std::optional<BindlessDescriptorEntry>
BindlessDescriptorTable::lookup(BindlessHandle handle) const {
    if (!is_alive(handle)) {
        return std::nullopt;
    }
    return entries_[handle.index];
}

std::vector<std::uint32_t> BindlessDescriptorTable::consume_dirty_indices() {
    std::vector<std::uint32_t> dirty;
    for (std::uint32_t i = 0U; i < entries_.size(); ++i) {
        if (entries_[i].dirty) {
            entries_[i].dirty = false;
            dirty.push_back(i);
        }
    }
    return dirty;
}

MultiDrawIndirectBuffer build_multi_draw_indirect(const std::vector<MultiDrawBatchItem>& items) {
    struct PackedEntry {
        DrawIndexedIndirectCommand command{};
        std::uint32_t material_bindless_index = 0U;
    };
    std::map<std::uint64_t, std::vector<PackedEntry>> grouped;
    for (const MultiDrawBatchItem& item : items) {
        if (item.command.index_count == 0U || item.command.instance_count == 0U) {
            continue;
        }
        grouped[item.pipeline_hash].push_back(PackedEntry{
            .command = item.command,
            .material_bindless_index = item.material_bindless_index,
        });
    }

    MultiDrawIndirectBuffer out;
    out.commands.reserve(items.size());
    out.material_bindless_indices.reserve(items.size());
    out.groups.reserve(grouped.size());
    out.draw_counts.reserve(grouped.size());
    for (const auto& [pso, entries] : grouped) {
        const auto offset = static_cast<std::uint32_t>(out.commands.size());
        const auto count = static_cast<std::uint32_t>(entries.size());
        for (const PackedEntry& e : entries) {
            out.commands.push_back(e.command);
            out.material_bindless_indices.push_back(e.material_bindless_index);
        }
        out.draw_counts.push_back(count);
        out.groups.push_back(MultiDrawIndirectGroup{
            .pipeline_hash = pso,
            .command_offset = offset,
            .command_count = count,
            .max_draw_count = count,
        });
    }
    return out;
}

LogZClusterGrid::LogZClusterGrid(const LogZClusterConfig& config) noexcept
    : config_(sanitize_cluster_config(config)),
      log_far_over_near_(slash::ln(config_.far_z / config_.near_z)) {}

std::uint32_t LogZClusterGrid::slice_for_view_z(float view_z) const noexcept {
    if (!std::isfinite(view_z) || view_z <= config_.near_z) {
        return 0U;
    }
    if (view_z >= config_.far_z) {
        return config_.slices_z - 1U;
    }
    const float ratio = slash::ln(view_z / config_.near_z) / std::max(log_far_over_near_, 1.0e-5F);
    const float scaled = std::clamp(ratio, 0.0F, 0.999999F) * static_cast<float>(config_.slices_z);
    return std::min(static_cast<std::uint32_t>(scaled), config_.slices_z - 1U);
}

std::pair<float, float> LogZClusterGrid::slice_z_bounds(std::uint32_t slice) const noexcept {
    const std::uint32_t clamped = std::min(slice, config_.slices_z - 1U);
    const float inv_s = 1.0F / static_cast<float>(config_.slices_z);
    const float t0 = static_cast<float>(clamped) * inv_s;
    const float t1 = static_cast<float>(clamped + 1U) * inv_s;
    return {config_.near_z * slash::exp(log_far_over_near_ * t0),
            config_.near_z * slash::exp(log_far_over_near_ * t1)};
}

LogZClusterAssignment
LogZClusterGrid::assign_point_lights(const std::vector<ClusterPointLight>& lights, float fov_y_rad,
                                     float aspect) const {
    const auto total = static_cast<std::size_t>(cluster_count());
    LogZClusterAssignment out;
    out.offsets.assign(total, 0U);
    out.counts.assign(total, 0U);
    if (!std::isfinite(fov_y_rad) || fov_y_rad <= 0.01F || fov_y_rad >= 3.1F ||
        !std::isfinite(aspect) || aspect <= 0.01F) {
        return out;
    }

    const Vec2f cs = slash::cos_sin(fov_y_rad * 0.5F);
    const float tan_half_y = cs.y / std::max(cs.x, 1.0e-4F);
    const float tan_half_x = tan_half_y * aspect;

    std::vector<std::vector<std::uint32_t>> per_cluster(total);
    for (const ClusterPointLight& light : lights) {
        if (!std::isfinite(light.radius) || light.radius <= 0.0F ||
            !std::isfinite(light.view_position.x) || !std::isfinite(light.view_position.y) ||
            !std::isfinite(light.view_position.z)) {
            continue;
        }
        const double lx = light.view_position.x;
        const double ly = light.view_position.y;
        const double lz = light.view_position.z;
        const double rad = static_cast<double>(light.radius);
        const double z_min = lz - rad;
        const double z_max = lz + rad;
        if (!std::isfinite(z_min) || !std::isfinite(z_max) ||
            z_max < static_cast<double>(config_.near_z) ||
            z_min > static_cast<double>(config_.far_z)) {
            continue;
        }
        const std::uint32_t s0 = slice_for_view_z(
            static_cast<float>(std::max(z_min, static_cast<double>(config_.near_z))));
        const std::uint32_t s1 = slice_for_view_z(
            static_cast<float>(std::min(z_max, static_cast<double>(config_.far_z))));

        for (std::uint32_t sz = s0; sz <= s1; ++sz) {
            const auto [zn_f, zf_f] = slice_z_bounds(sz);
            const double zn = std::max(static_cast<double>(zn_f), 1.0e-5);
            const double zf = std::max(static_cast<double>(zf_f), zn);
            const double half_w_n = zn * static_cast<double>(tan_half_x);
            const double half_w_f = zf * static_cast<double>(tan_half_x);
            const double half_h_n = zn * static_cast<double>(tan_half_y);
            const double half_h_f = zf * static_cast<double>(tan_half_y);
            if (half_w_n <= 1.0e-7 || half_h_n <= 1.0e-7) {
                continue;
            }
            const double x_lo = lx - rad;
            const double x_hi = lx + rad;
            const double y_lo = ly - rad;
            const double y_hi = ly + rad;
            const double u0 = std::min(x_lo / (2.0 * half_w_n), x_lo / (2.0 * half_w_f)) + 0.5;
            const double u1 = std::max(x_hi / (2.0 * half_w_n), x_hi / (2.0 * half_w_f)) + 0.5;
            const double v0 = std::min(y_lo / (2.0 * half_h_n), y_lo / (2.0 * half_h_f)) + 0.5;
            const double v1 = std::max(y_hi / (2.0 * half_h_n), y_hi / (2.0 * half_h_f)) + 0.5;
            if (u1 < 0.0 || u0 > 1.0 || v1 < 0.0 || v0 > 1.0) {
                continue;
            }
            const auto tx0 = static_cast<std::uint32_t>(std::clamp(u0, 0.0, 0.999999) *
                                                        static_cast<double>(config_.tiles_x));
            const auto tx1 = static_cast<std::uint32_t>(std::clamp(u1, 0.0, 0.999999) *
                                                        static_cast<double>(config_.tiles_x));
            const auto ty0 = static_cast<std::uint32_t>(std::clamp(v0, 0.0, 0.999999) *
                                                        static_cast<double>(config_.tiles_y));
            const auto ty1 = static_cast<std::uint32_t>(std::clamp(v1, 0.0, 0.999999) *
                                                        static_cast<double>(config_.tiles_y));
            for (std::uint32_t ty = ty0; ty <= ty1; ++ty) {
                for (std::uint32_t tx = tx0; tx <= tx1; ++tx) {
                    const std::size_t cid =
                        (static_cast<std::size_t>(sz) * static_cast<std::size_t>(config_.tiles_y) +
                         static_cast<std::size_t>(ty)) *
                            static_cast<std::size_t>(config_.tiles_x) +
                        static_cast<std::size_t>(tx);
                    if (per_cluster[cid].size() >= config_.max_lights_per_cluster) {
                        ++out.overflow_drops;
                    } else {
                        per_cluster[cid].push_back(light.light_index);
                    }
                }
            }
        }
    }

    std::size_t total_indices = 0U;
    for (const auto& bucket : per_cluster) {
        total_indices += bucket.size();
    }
    out.indices.reserve(total_indices);
    for (std::size_t i = 0U; i < total; ++i) {
        out.offsets[i] = static_cast<std::uint32_t>(out.indices.size());
        out.counts[i] = static_cast<std::uint32_t>(per_cluster[i].size());
        out.indices.insert(out.indices.end(), per_cluster[i].begin(), per_cluster[i].end());
    }
    return out;
}

Result<std::uint64_t> compute_texture3d_byte_size(const Texture3DVolumeDesc& desc) {
    if (!is_valid_texture3d_format(desc.format)) {
        return make_error(ErrorCode::InvalidArgument, "unsupported Texture3D format");
    }
    if (desc.width == 0U || desc.height == 0U || desc.depth == 0U || desc.width > 2048U ||
        desc.height > 2048U || desc.depth > 2048U) {
        return make_error(ErrorCode::InvalidArgument, "Texture3D dimensions must be in [1, 2048]");
    }
    const std::uint32_t max_mips = max_mips_for_dims(desc.width, desc.height, desc.depth);
    if (desc.mip_levels == 0U || desc.mip_levels > max_mips) {
        return make_error(ErrorCode::InvalidArgument,
                          "Texture3D mip_levels exceeds dimension mip chain");
    }
    std::uint64_t total = 0U;
    std::uint32_t w = desc.width;
    std::uint32_t h = desc.height;
    std::uint32_t d = desc.depth;
    for (std::uint32_t m = 0U; m < desc.mip_levels; ++m) {
        total += mip_byte_size_3d(w, h, d, desc.format);
        w = std::max(1U, w >> 1U);
        h = std::max(1U, h >> 1U);
        d = std::max(1U, d >> 1U);
    }
    return total;
}

}
