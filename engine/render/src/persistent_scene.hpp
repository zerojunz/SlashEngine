#pragma once

#include "checks.hpp"
#include "mesh_shading.hpp"

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace slash::render::detail {

struct SlotSpan {
    std::uint32_t start = 0;
    std::uint32_t count = 0;
};

class SlotAllocator {
public:
    [[nodiscard]] std::optional<std::uint32_t> allocate(std::uint32_t count) {
        if (count == 0U) {
            return 0U;
        }
        for (std::size_t i = 0; i < free_.size(); ++i) {
            if (free_[i].count >= count) {
                const std::uint32_t start = free_[i].start;
                if (free_[i].count == count) {
                    free_.erase(free_.begin() + static_cast<std::ptrdiff_t>(i));
                } else {
                    free_[i].start += count;
                    free_[i].count -= count;
                }
                live_ += count;
                return start;
            }
        }
        if (count > std::numeric_limits<std::uint32_t>::max() - high_water_) {
            return std::nullopt;
        }
        const std::uint32_t start = high_water_;
        high_water_ += count;
        live_ += count;
        return start;
    }

    [[nodiscard]] std::optional<std::uint32_t>
    reallocate(std::uint32_t old_start, std::uint32_t old_count, std::uint32_t count) {
        if (count == old_count) {
            return old_start;
        }
        const bool might_overflow = count > std::numeric_limits<std::uint32_t>::max() - high_water_;
        std::vector<SlotSpan> saved_free;
        std::uint32_t saved_high = 0;
        std::uint32_t saved_live = 0;
        if (might_overflow) {
            saved_free = free_;
            saved_high = high_water_;
            saved_live = live_;
        }
        free(old_start, old_count);
        if (const std::optional<std::uint32_t> next = allocate(count); next) {
            return next;
        }
        if (might_overflow) {
            free_ = std::move(saved_free);
            high_water_ = saved_high;
            live_ = saved_live;
        }
        return std::nullopt;
    }

    void free(std::uint32_t start, std::uint32_t count) {
        if (count == 0U) {
            return;
        }
        live_ -= count;
        const auto pos = std::lower_bound(
            free_.begin(), free_.end(), start,
            [](const SlotSpan& span, std::uint32_t at) { return span.start < at; });
        auto it = free_.insert(pos, SlotSpan{.start = start, .count = count});
        if (it != free_.begin()) {
            auto prev = std::prev(it);
            if (prev->start + prev->count == it->start) {
                prev->count += it->count;
                free_.erase(it);
                it = prev;
            }
        }
        if (auto next = std::next(it);
            next != free_.end() && it->start + it->count == next->start) {
            it->count += next->count;
            free_.erase(next);
        }
        if (!free_.empty() && free_.back().start + free_.back().count == high_water_) {
            high_water_ = free_.back().start;
            free_.pop_back();
        }
    }

    [[nodiscard]] std::uint32_t high_water() const noexcept { return high_water_; }
    [[nodiscard]] std::uint32_t live() const noexcept { return live_; }

private:
    std::vector<SlotSpan> free_;
    std::uint32_t high_water_ = 0;
    std::uint32_t live_ = 0;
};

class DirtySpanTracker {
public:
    void mark(std::uint32_t start, std::uint32_t count) {
        if (count == 0U) {
            return;
        }
        spans_.push_back({.start = start, .count = count});
    }

    [[nodiscard]] bool empty() const noexcept { return spans_.empty(); }

    void clear() noexcept { spans_.clear(); }

    void clip(std::uint32_t limit) {
        std::vector<SlotSpan> kept;
        kept.reserve(spans_.size());
        for (SlotSpan span : spans_) {
            if (span.start >= limit) {
                continue;
            }
            if (span.count > limit - span.start) {
                span.count = limit - span.start;
            }
            if (span.count > 0U) {
                kept.push_back(span);
            }
        }
        spans_ = std::move(kept);
    }

    [[nodiscard]] std::vector<SlotSpan> flush(std::uint32_t limit) {
        clip(limit);
        if (spans_.empty()) {
            return {};
        }
        std::sort(spans_.begin(), spans_.end(),
                  [](const SlotSpan& a, const SlotSpan& b) { return a.start < b.start; });
        std::vector<SlotSpan> merged;
        merged.reserve(spans_.size());
        for (const SlotSpan& span : spans_) {
            if (!merged.empty() && merged.back().start + merged.back().count >= span.start) {
                const std::uint32_t end =
                    std::max(merged.back().start + merged.back().count, span.start + span.count);
                merged.back().count = end - merged.back().start;
            } else {
                merged.push_back(span);
            }
        }
        spans_.clear();
        return merged;
    }

private:
    std::vector<SlotSpan> spans_;
};

[[nodiscard]] inline Error unknown_material(MaterialId id) {
    return make_error(ErrorCode::NotFound,
                      "no material " + std::to_string(static_cast<std::uint32_t>(id)));
}

[[nodiscard]] inline Error unknown_mesh_instance(MeshInstanceId id) {
    return make_error(ErrorCode::NotFound,
                      "no mesh instance " + std::to_string(static_cast<std::uint32_t>(id)));
}

[[nodiscard]] inline Error instance_slots_overflow() {
    return make_error(ErrorCode::InvalidArgument,
                      "persistent instance slots exceed the 32-bit limit");
}

[[nodiscard]] inline Result<void> check_finite_transform(const Mat4& transform) {
    if (!std::ranges::all_of(transform, [](float value) { return std::isfinite(value); })) {
        return make_error(ErrorCode::InvalidArgument, "a mesh's transform is finite");
    }
    return {};
}

[[nodiscard]] inline Result<void>
check_transforms_and_previous(std::span<const Mat4> transforms,
                              std::span<const Mat4> previous_transforms) {
    if (transforms.size() > std::numeric_limits<std::uint32_t>::max()) {
        return make_error(ErrorCode::InvalidArgument,
                          "transforms count exceeds the 32-bit instance limit");
    }
    if (!previous_transforms.empty() && previous_transforms.size() != transforms.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          "previous_transforms must be empty or match transforms' size");
    }
    for (const Mat4& transform : transforms) {
        if (auto checked = check_finite_transform(transform); !checked) {
            return checked;
        }
    }
    for (const Mat4& previous : previous_transforms) {
        if (auto checked = check_finite_transform(previous); !checked) {
            return checked;
        }
    }
    return {};
}

[[nodiscard]] inline bool material_uv_changed(const Material3D& a, const Material3D& b) noexcept {
    return a.uv1_scale != b.uv1_scale || a.uv1_offset != b.uv1_offset ||
           a.lightmap.uv_rect != b.lightmap.uv_rect;
}

[[nodiscard]] inline bool material_has_textures(const Material3D& material) noexcept {
    const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(material);
    return std::ranges::any_of(
        slots, [](const MaterialTexture& slot) { return slot.texture != TextureId::None; });
}

template <typename Known>
[[nodiscard]] Result<void> check_material_textures(const Material3D& material, TextureId target,
                                                   const Known& known) {
    for (const MaterialTexture& slot : mesh_texture_slots(material)) {
        if (slot.texture == TextureId::None) {
            continue;
        }
        if (!known(slot.texture)) {
            return unknown_texture(slot.texture);
        }
        if (target != TextureId::None && slot.texture == target) {
            return target_in_use(slot.texture);
        }
    }
    return {};
}

[[nodiscard]] inline std::uint32_t count_span_slots(std::span<const SlotSpan> spans) noexcept {
    std::uint32_t total = 0;
    for (const SlotSpan& span : spans) {
        total += span.count;
    }
    return total;
}

}
