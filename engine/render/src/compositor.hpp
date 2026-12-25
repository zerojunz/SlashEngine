#pragma once

#include "slash/core/result.hpp"
#include "slash/render/compositor.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/shader.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] bool uses_effects(const Scene3D& scene);

[[nodiscard]] std::vector<const CompositorEffect3D*> effects_at(const Scene3D& scene,
                                                                EffectCallback point);

[[nodiscard]] bool effect_point_has_depth(EffectCallback point);

[[nodiscard]] bool effects_need_normals(const Scene3D& scene);

[[nodiscard]] Result<void> check_effects(const Scene3D& scene,
                                         const std::function<bool(ShaderId)>& is_compositor,
                                         const std::function<bool(TextureId)>& has_texture);

[[nodiscard]] CompositorUniforms compositor_uniforms(const Scene3D& scene,
                                                     const CompositorEffect3D& effect,
                                                     std::uint32_t width, std::uint32_t height,
                                                     bool normal_roughness, bool has_depth = true);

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
                    std::span<std::array<float, 4>> out);

}
