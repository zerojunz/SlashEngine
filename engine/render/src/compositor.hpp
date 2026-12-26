#pragma once

#include "slash/core/result.hpp"
#include "slash/render/compositor.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/shader.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] bool uses_effects(const Scene3D& scene);

[[nodiscard]] std::vector<const CompositorEffect3D*> effects_at(const Scene3D& scene,
                                                                EffectCallback point);

[[nodiscard]] bool has_effect_step(const Scene3D& scene, EffectCallback point);

[[nodiscard]] bool effect_point_has_depth(EffectCallback point);

[[nodiscard]] bool effects_need_normals(const Scene3D& scene);

struct MeshPassClusterProtection {
    bool block_hzb = false;
    bool keep_all_faces = false;
    bool keep_all_clusters = false;
};

[[nodiscard]] MeshPassClusterProtection
mesh_pass_cluster_protection(const Scene3D& scene, std::uint32_t layers, Transparency transparency);

[[nodiscard]] bool draw_in_mesh_pass(const Scene3D& scene, std::uint32_t layers,
                                     Transparency transparency);

[[nodiscard]] inline bool mesh_pass_needs_override_instance(const Material3D& source,
                                                            const Material3D& effective,
                                                            bool uses_instance_buffer) noexcept {
    if (source.shader == ShaderId::None && effective.shader != ShaderId::None) {
        return true;
    }
    return uses_instance_buffer &&
           (effective.uv1_scale != source.uv1_scale || effective.uv1_offset != source.uv1_offset ||
            effective.lightmap.uv_rect != source.lightmap.uv_rect);
}

inline constexpr float kCompositorScaleEpsilon = 1e-6F;

struct EffectStep {
    enum class Kind : std::uint8_t { MeshPass, ScreenEffect };
    Kind kind = Kind::ScreenEffect;
    EffectCallback callback = EffectCallback::PostOpaque;
    std::uint32_t order = 0;
    std::size_t index = 0;
};

[[nodiscard]] std::vector<EffectStep> ordered_effect_steps(const Scene3D& scene);

[[nodiscard]] inline DepthCompare reverse_z_depth_compare(DepthCompare compare) noexcept {
    switch (compare) {
    case DepthCompare::Never:
        return DepthCompare::Never;
    case DepthCompare::Less:
        return DepthCompare::Greater;
    case DepthCompare::LessEqual:
        return DepthCompare::GreaterEqual;
    case DepthCompare::Equal:
        return DepthCompare::Equal;
    case DepthCompare::GreaterEqual:
        return DepthCompare::LessEqual;
    case DepthCompare::Greater:
        return DepthCompare::Less;
    case DepthCompare::NotEqual:
        return DepthCompare::NotEqual;
    case DepthCompare::Always:
        return DepthCompare::Always;
    }
    return DepthCompare::Greater;
}

[[nodiscard]] inline bool depth_compare_passes(float z, float depth,
                                               DepthCompare compare) noexcept {
    switch (compare) {
    case DepthCompare::Never:
        return false;
    case DepthCompare::Less:
        return z > depth;
    case DepthCompare::LessEqual:
        return z >= depth;
    case DepthCompare::Equal:
        return z == depth;
    case DepthCompare::GreaterEqual:
        return z <= depth;
    case DepthCompare::Greater:
        return z < depth;
    case DepthCompare::NotEqual:
        return z != depth;
    case DepthCompare::Always:
        return true;
    }
    return false;
}

[[nodiscard]] std::array<std::uint32_t, 2>
compositor_texture_size(const CompositorTextureDesc& desc, std::uint32_t scene_width,
                        std::uint32_t scene_height, std::uint32_t output_width,
                        std::uint32_t output_height);

[[nodiscard]] std::uint32_t compositor_format_bytes(CompositorTextureFormat format);

[[nodiscard]] bool compositor_output_compatible(const Scene3D& scene,
                                                const CompositorEffect3D& effect, std::int32_t a,
                                                std::int32_t b);

[[nodiscard]] std::array<float, 4> quantize_compositor_texel(std::array<float, 4> value,
                                                             CompositorTextureFormat format);

[[nodiscard]] std::array<float, 4>
sample_compositor_buffer(std::span<const std::array<float, 4>> texels, std::uint32_t width,
                         std::uint32_t height, CompositorFilter filter, float u, float v);

[[nodiscard]] Result<void>
check_effects(const Scene3D& scene, const std::function<std::uint8_t(ShaderId)>& shader_outputs,
              const std::function<bool(TextureId)>& has_texture,
              const std::function<bool(ShaderId)>& is_spatial_shader = {},
              TextureId target = TextureId::None);

[[nodiscard]] CompositorUniforms
compositor_uniforms(const Scene3D& scene, const CompositorEffect3D& effect, std::uint32_t width,
                    std::uint32_t height, bool normal_roughness, bool has_depth = true,
                    std::uint32_t target_width = 0, std::uint32_t target_height = 0);

struct CompositorScreen {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::span<const std::array<float, 4>> color;
    std::span<const float> depth;
    std::span<const std::array<float, 4>> normal_roughness;
};

using CompositorParamSampler = std::function<std::array<float, 4>(std::uint32_t, float, float)>;

void run_compositor(ShaderVm& fragment, const CompositorUniforms& uniforms,
                    const CompositorScreen& screen, const CompositorParamSampler& params,
                    std::uint32_t target_width, std::uint32_t target_height,
                    std::span<const std::span<std::array<float, 4>>> outputs);

void run_compositor_compute(ShaderVm& compute, const CompositorUniforms& uniforms,
                            const CompositorScreen& screen, const CompositorParamSampler& params,
                            std::uint32_t target_width, std::uint32_t target_height,
                            std::span<const std::span<std::array<float, 4>>> outputs);

}
