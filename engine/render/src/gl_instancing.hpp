#pragma once

#include "mesh_shading.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace slash::render::detail {

inline constexpr std::size_t kGlMaxInstances = 64;
inline constexpr std::size_t kGlInstanceRows = 14;
inline constexpr std::size_t kGlInstanceBlockBytes = kGlMaxInstances * sizeof(MeshInstanceUniforms);
static_assert(sizeof(MeshInstanceUniforms) == kGlInstanceRows * 16);
static_assert(kGlInstanceBlockBytes == 14336);
static_assert(kGlInstanceBlockBytes <= 16384);

struct GlTextureUnit {
    std::uint32_t texture = 0;
    std::uint32_t sampler = 0;

    bool operator==(const GlTextureUnit&) const = default;
};

struct GlCameraDrawKey {
    std::uint32_t vertex_array = 0;
    std::uint32_t index_first = 0;
    std::uint32_t index_count = 0;
    CullMode cull = CullMode::Back;
    BlendMode blend = BlendMode::Mix;
    bool blended = false;
    bool alpha_hashed = false;
    bool custom_shader = false;
    std::array<GlTextureUnit, kMeshTextures> units{};
    const MeshSurfaceUniforms* surface = nullptr;
};

struct GlShadowDrawKey {
    std::uint32_t vertex_array = 0;
    std::uint32_t index_first = 0;
    std::uint32_t index_count = 0;
    CullMode cull = CullMode::Back;
    bool alpha_hashed = false;
    bool custom_shader = false;
    GlTextureUnit albedo_unit{};
    std::uint32_t alpha_flags = 0;
    std::uint32_t alpha_bits = 0;
    std::uint32_t alpha_threshold_bits = 0;
};

struct GlInstanceRun {
    std::size_t start = 0;
    std::size_t count = 0;
    std::size_t buffer_offset = 0;
};

[[nodiscard]] inline GlShadowDrawKey make_gl_shadow_draw_key(std::uint32_t vertex_array,
                                                             const IndexRange& range, CullMode cull,
                                                             bool alpha_hashed, bool custom_shader,
                                                             const GlTextureUnit& albedo_unit,
                                                             const MeshSurfaceUniforms& surface) {
    constexpr std::uint32_t kShadowFlags =
        kMeshAlphaScissor | kMeshAlphaHash | kMeshVertexColorAlbedo;
    return GlShadowDrawKey{.vertex_array = vertex_array,
                           .index_first = range.first,
                           .index_count = range.count,
                           .cull = cull,
                           .alpha_hashed = alpha_hashed,
                           .custom_shader = custom_shader,
                           .albedo_unit = albedo_unit,
                           .alpha_flags = surface.options[0] & kShadowFlags,
                           .alpha_bits = same_bits<std::uint32_t>(surface.albedo[3]),
                           .alpha_threshold_bits = surface.options[1]};
}

[[nodiscard]] inline bool gl_camera_eligible(const GlCameraDrawKey& key) {
    return !key.custom_shader && key.vertex_array != 0 && key.index_count > 0 &&
           key.surface != nullptr;
}

[[nodiscard]] inline bool gl_camera_compatible(const GlCameraDrawKey& a, const GlCameraDrawKey& b) {
    if (a.vertex_array != b.vertex_array || a.index_first != b.index_first ||
        a.index_count != b.index_count || a.cull != b.cull || a.blended != b.blended ||
        (a.blended && a.blend != b.blend) || a.alpha_hashed != b.alpha_hashed ||
        a.units != b.units) {
        return false;
    }
    return std::ranges::equal(std::as_bytes(std::span(a.surface, 1)),
                              std::as_bytes(std::span(b.surface, 1)));
}

[[nodiscard]] inline bool gl_shadow_eligible(const GlShadowDrawKey& key) {
    return !key.custom_shader && key.vertex_array != 0 && key.index_count > 0;
}

[[nodiscard]] inline bool gl_shadow_compatible(const GlShadowDrawKey& a, const GlShadowDrawKey& b) {
    if (a.vertex_array != b.vertex_array || a.index_first != b.index_first ||
        a.index_count != b.index_count || a.cull != b.cull || a.alpha_hashed != b.alpha_hashed ||
        a.alpha_flags != b.alpha_flags) {
        return false;
    }
    constexpr std::uint32_t kAlphaTest = kMeshAlphaScissor | kMeshAlphaHash;
    if ((a.alpha_flags & kAlphaTest) == 0) {
        return true;
    }
    return a.albedo_unit == b.albedo_unit && a.alpha_bits == b.alpha_bits &&
           a.alpha_threshold_bits == b.alpha_threshold_bits;
}

template <class Eligible, class Compatible>
[[nodiscard]] std::vector<GlInstanceRun>
plan_gl_instance_runs(std::size_t item_count, Eligible&& eligible, Compatible&& compatible,
                      std::size_t max_instances = kGlMaxInstances) {
    std::vector<GlInstanceRun> runs;
    if (max_instances == 0) {
        max_instances = 1;
    }
    std::size_t i = 0;
    while (i < item_count) {
        if (!eligible(i)) {
            runs.push_back({.start = i, .count = 1});
            ++i;
            continue;
        }
        std::size_t end = i + 1;
        while (end < item_count && (end - i) < max_instances && eligible(end) &&
               compatible(i, end)) {
            ++end;
        }
        runs.push_back({.start = i, .count = end - i});
        i = end;
    }
    return runs;
}

inline void pack_gl_instance_runs(std::vector<GlInstanceRun>& runs,
                                  std::span<const std::size_t> draw_indices,
                                  std::span<const MeshInstanceUniforms> instances,
                                  std::vector<std::uint8_t>& bytes, std::size_t alignment,
                                  std::optional<std::size_t>& max_offset) {
    const std::size_t align = std::max<std::size_t>(alignment, 16);
    for (GlInstanceRun& run : runs) {
        if (run.count < 2) {
            continue;
        }
        const std::size_t at = (bytes.size() + align - 1) / align * align;
        const std::size_t run_bytes = run.count * sizeof(MeshInstanceUniforms);
        bytes.resize(at + run_bytes);
        for (std::size_t k = 0; k < run.count; ++k) {
            const MeshInstanceUniforms& inst = instances[draw_indices[run.start + k]];
            std::memcpy(bytes.data() + at + (k * sizeof(MeshInstanceUniforms)), &inst,
                        sizeof(MeshInstanceUniforms));
        }
        run.buffer_offset = at;
        max_offset = max_offset ? std::max(*max_offset, at) : at;
    }
}

inline void finalize_gl_instance_tail(std::vector<std::uint8_t>& bytes,
                                      std::optional<std::size_t> max_offset) {
    if (!max_offset) {
        return;
    }
    const std::size_t min_size = *max_offset + kGlInstanceBlockBytes;
    if (bytes.size() < min_size) {
        bytes.resize(min_size);
    }
}

}
