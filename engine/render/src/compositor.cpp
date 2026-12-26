#include "compositor.hpp"

#include "mesh_shading.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>

namespace slash::render {

namespace {

constexpr std::array<std::string_view, 8> kDepthCompareNames{
    "never", "less", "less_equal", "equal", "greater_equal", "greater", "not_equal", "always"};

constexpr std::array<std::string_view, 3> kMeshPassQueueNames{"opaque", "transparent", "all"};

}

std::string_view depth_compare_name(DepthCompare compare) {
    return kDepthCompareNames.at(static_cast<std::size_t>(compare));
}

std::optional<DepthCompare> parse_depth_compare(std::string_view name) {
    for (std::size_t i = 0; i < kDepthCompareNames.size(); ++i) {
        if (kDepthCompareNames.at(i) == name) {
            return static_cast<DepthCompare>(i);
        }
    }
    return std::nullopt;
}

std::string_view mesh_pass_queue_name(MeshPassQueue queue) {
    return kMeshPassQueueNames.at(static_cast<std::size_t>(queue));
}

std::optional<MeshPassQueue> parse_mesh_pass_queue(std::string_view name) {
    for (std::size_t i = 0; i < kMeshPassQueueNames.size(); ++i) {
        if (kMeshPassQueueNames.at(i) == name) {
            return static_cast<MeshPassQueue>(i);
        }
    }
    return std::nullopt;
}

namespace detail {

namespace {

constexpr std::uint32_t kMaxCompositorFixedDimension = 8192;

struct OutputExtent {
    bool fixed = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    CompositorSizeSpace size_space = CompositorSizeSpace::Scene;
    float scale = 1.0F;
};

OutputExtent output_extent(const Scene3D& scene, const CompositorEffect3D& effect,
                           std::int32_t target) {
    if (target == kCompositorOutputScreen) {
        return {.fixed = false,
                .size_space = effect_point_has_depth(effect.callback) ? CompositorSizeSpace::Scene
                                                                      : CompositorSizeSpace::Output,
                .scale = 1.0F};
    }
    const CompositorTextureDesc& desc = scene.effect_textures.at(static_cast<std::size_t>(target));
    if (desc.width > 0 && desc.height > 0) {
        return {.fixed = true, .width = desc.width, .height = desc.height};
    }
    return {.fixed = false, .size_space = desc.size_space, .scale = desc.scale};
}

}

bool uses_effects(const Scene3D& scene) {
    return scene.method == RenderMethod::ForwardPlus && !scene.capture && !scene.path_trace &&
           (!scene.effects.empty() || !scene.mesh_passes.empty());
}

std::vector<EffectStep> ordered_effect_steps(const Scene3D& scene) {
    std::vector<EffectStep> steps;
    steps.reserve(scene.mesh_passes.size() + scene.effects.size());
    for (std::size_t i = 0; i < scene.mesh_passes.size(); ++i) {
        steps.push_back({.kind = EffectStep::Kind::MeshPass,
                         .callback = scene.mesh_passes[i].callback,
                         .order = scene.mesh_passes[i].order,
                         .index = i});
    }
    for (std::size_t i = 0; i < scene.effects.size(); ++i) {
        steps.push_back({.kind = EffectStep::Kind::ScreenEffect,
                         .callback = scene.effects[i].callback,
                         .order = scene.effects[i].order,
                         .index = i});
    }
    std::ranges::stable_sort(steps, [](const EffectStep& a, const EffectStep& b) {
        if (a.callback != b.callback) {
            return static_cast<std::uint8_t>(a.callback) < static_cast<std::uint8_t>(b.callback);
        }
        if (a.order != b.order) {
            return a.order < b.order;
        }
        if (a.kind != b.kind) {
            return a.kind == EffectStep::Kind::MeshPass;
        }
        return a.index < b.index;
    });
    return steps;
}

std::vector<const CompositorEffect3D*> effects_at(const Scene3D& scene, EffectCallback point) {
    std::vector<const CompositorEffect3D*> out;
    if (!uses_effects(scene)) {
        return out;
    }
    for (const CompositorEffect3D& effect : scene.effects) {
        if (effect.callback == point) {
            out.push_back(&effect);
        }
    }
    return out;
}

bool has_effect_step(const Scene3D& scene, EffectCallback point) {
    if (!uses_effects(scene)) {
        return false;
    }
    return std::ranges::any_of(
               scene.effects,
               [point](const CompositorEffect3D& effect) { return effect.callback == point; }) ||
           std::ranges::any_of(scene.mesh_passes,
                               [point](const MeshPass3D& pass) { return pass.callback == point; });
}

bool effect_point_has_depth(EffectCallback point) {
    return point != EffectCallback::PostUpscale && point != EffectCallback::PostTonemap;
}

bool effects_need_normals(const Scene3D& scene) {
    return uses_effects(scene) &&
           std::ranges::any_of(scene.effects, [](const CompositorEffect3D& effect) {
               return effect.normal_roughness && effect_point_has_depth(effect.callback);
           });
}

MeshPassClusterProtection mesh_pass_cluster_protection(const Scene3D& scene, std::uint32_t layers,
                                                       Transparency transparency) {
    MeshPassClusterProtection out;
    if (!uses_effects(scene)) {
        return out;
    }
    const bool source_blended = transparency == Transparency::Alpha;
    for (const MeshPass3D& mp : scene.mesh_passes) {
        if ((layers & mp.layer_mask) == 0) {
            continue;
        }
        if ((mp.queue == MeshPassQueue::Opaque && source_blended) ||
            (mp.queue == MeshPassQueue::Transparent && !source_blended)) {
            continue;
        }
        if (mp.callback == EffectCallback::PreOpaque || !mp.depth_test ||
            (mp.depth_compare != DepthCompare::Less &&
             mp.depth_compare != DepthCompare::LessEqual &&
             mp.depth_compare != DepthCompare::Never)) {
            out.block_hzb = true;
        }
        if (mp.override_cull.has_value()) {
            if (*mp.override_cull != CullMode::Back) {
                out.keep_all_faces = true;
            }
        } else if (mp.override_material.has_value() &&
                   mp.override_material->cull != CullMode::Back) {
            out.keep_all_faces = true;
        }
        if (mp.override_material.has_value() && mp.override_material->shader != ShaderId::None) {
            out.keep_all_clusters = true;
        }
    }
    return out;
}

bool draw_in_mesh_pass(const Scene3D& scene, std::uint32_t layers, Transparency transparency) {
    if (!uses_effects(scene)) {
        return false;
    }
    const bool source_blended = transparency == Transparency::Alpha;
    return std::ranges::any_of(scene.mesh_passes, [&](const MeshPass3D& mp) {
        if ((layers & mp.layer_mask) == 0) {
            return false;
        }
        return (mp.queue != MeshPassQueue::Opaque || !source_blended) &&
               (mp.queue != MeshPassQueue::Transparent || source_blended);
    });
}

std::array<std::uint32_t, 2> compositor_texture_size(const CompositorTextureDesc& desc,
                                                     std::uint32_t scene_width,
                                                     std::uint32_t scene_height,
                                                     std::uint32_t output_width,
                                                     std::uint32_t output_height) {
    if (desc.width > 0 && desc.height > 0) {
        return {desc.width, desc.height};
    }
    const std::uint32_t base_w =
        desc.size_space == CompositorSizeSpace::Output ? output_width : scene_width;
    const std::uint32_t base_h =
        desc.size_space == CompositorSizeSpace::Output ? output_height : scene_height;
    const auto scaled = [&](std::uint32_t base) {
        const long rounded = std::lround(static_cast<double>(base) * desc.scale);
        return static_cast<std::uint32_t>(std::max<long>(rounded, 1));
    };
    return {scaled(base_w), scaled(base_h)};
}

std::uint32_t compositor_format_bytes(CompositorTextureFormat format) {
    switch (format) {
    case CompositorTextureFormat::Rgba16f:
        return 8;
    case CompositorTextureFormat::Rgba8:
    case CompositorTextureFormat::Rg16f:
        return 4;
    case CompositorTextureFormat::R16f:
        return 2;
    case CompositorTextureFormat::R8:
        return 1;
    }
    return 8;
}

bool compositor_output_compatible(const Scene3D& scene, const CompositorEffect3D& effect,
                                  std::int32_t a, std::int32_t b) {
    const OutputExtent ea = output_extent(scene, effect, a);
    const OutputExtent eb = output_extent(scene, effect, b);
    if (ea.fixed != eb.fixed) {
        return false;
    }
    if (ea.fixed) {
        return ea.width == eb.width && ea.height == eb.height;
    }
    return ea.size_space == eb.size_space && ea.scale == eb.scale;
}

std::array<float, 4> quantize_compositor_texel(std::array<float, 4> value,
                                               CompositorTextureFormat format) {
    const auto half = [](float v) { return half_to_float(float_to_half(v)); };
    const auto unorm8 = [](float v) {
        if (!std::isfinite(v)) {
            return 0.0F;
        }
        return static_cast<float>(std::lround(std::clamp(v, 0.0F, 1.0F) * 255.0F)) / 255.0F;
    };
    switch (format) {
    case CompositorTextureFormat::Rgba16f:
        return {half(value[0]), half(value[1]), half(value[2]), half(value[3])};
    case CompositorTextureFormat::Rgba8:
        return {unorm8(value[0]), unorm8(value[1]), unorm8(value[2]), unorm8(value[3])};
    case CompositorTextureFormat::Rg16f:
        return {half(value[0]), half(value[1]), 0.0F, 1.0F};
    case CompositorTextureFormat::R16f:
        return {half(value[0]), 0.0F, 0.0F, 1.0F};
    case CompositorTextureFormat::R8:
        return {unorm8(value[0]), 0.0F, 0.0F, 1.0F};
    }
    return value;
}

std::array<float, 4> sample_compositor_buffer(std::span<const std::array<float, 4>> texels,
                                              std::uint32_t width, std::uint32_t height,
                                              CompositorFilter filter, float u, float v) {
    if (width == 0 || height == 0 || texels.empty()) {
        return {0.0F, 0.0F, 0.0F, 0.0F};
    }
    const auto w = static_cast<std::int32_t>(width);
    const auto h = static_cast<std::int32_t>(height);
    const auto fetch = [&](std::int32_t x, std::int32_t y) {
        const auto cx = static_cast<std::size_t>(std::clamp(x, 0, w - 1));
        const auto cy = static_cast<std::size_t>(std::clamp(y, 0, h - 1));
        return texels[(cy * width) + cx];
    };
    const float su = std::clamp(std::isfinite(u) ? u : 0.0F, 0.0F, 1.0F);
    const float sv = std::clamp(std::isfinite(v) ? v : 0.0F, 0.0F, 1.0F);
    if (filter == CompositorFilter::Nearest) {
        const auto x = static_cast<std::int32_t>(std::floor(su * static_cast<float>(width)));
        const auto y = static_cast<std::int32_t>(std::floor(sv * static_cast<float>(height)));
        return fetch(x, y);
    }
    const float fx = (su * static_cast<float>(width)) - 0.5F;
    const float fy = (sv * static_cast<float>(height)) - 0.5F;
    const auto x0 = static_cast<std::int32_t>(std::floor(fx));
    const auto y0 = static_cast<std::int32_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const auto c00 = fetch(x0, y0);
    const auto c10 = fetch(x0 + 1, y0);
    const auto c01 = fetch(x0, y0 + 1);
    const auto c11 = fetch(x0 + 1, y0 + 1);
    std::array<float, 4> out{};
    for (std::size_t c = 0; c < 4; ++c) {
        const float top = c00.at(c) + ((c10.at(c) - c00.at(c)) * tx);
        const float bottom = c01.at(c) + ((c11.at(c) - c01.at(c)) * tx);
        out.at(c) = top + ((bottom - top) * ty);
    }
    return out;
}

Result<void> check_effects(const Scene3D& scene,
                           const std::function<std::uint8_t(ShaderId)>& shader_outputs,
                           const std::function<bool(TextureId)>& has_texture,
                           const std::function<bool(ShaderId)>& is_spatial_shader,
                           TextureId frame_target) {
    if (scene.effects.size() > kMaxCompositorEffects) {
        return make_error(ErrorCode::InvalidArgument,
                          "a scene takes up to " + std::to_string(kMaxCompositorEffects) +
                              " compositor effects, not " + std::to_string(scene.effects.size()));
    }
    if (scene.mesh_passes.size() > kMaxMeshPasses) {
        return make_error(ErrorCode::InvalidArgument,
                          "a scene takes up to " + std::to_string(kMaxMeshPasses) +
                              " mesh passes, not " + std::to_string(scene.mesh_passes.size()));
    }
    if (scene.effect_textures.size() > kMaxCompositorTextures) {
        return make_error(ErrorCode::InvalidArgument,
                          "a scene takes up to " + std::to_string(kMaxCompositorTextures) +
                              " compositor textures, not " +
                              std::to_string(scene.effect_textures.size()));
    }
    std::set<std::string, std::less<>> texture_names;
    for (std::size_t i = 0; i < scene.effect_textures.size(); ++i) {
        const CompositorTextureDesc& desc = scene.effect_textures[i];
        const std::string label = "compositor texture " + std::to_string(i);
        if (desc.name.empty()) {
            return make_error(ErrorCode::InvalidArgument, label + " needs a name");
        }
        if (desc.name == "screen") {
            return make_error(ErrorCode::InvalidArgument,
                              label + " can't be named \"screen\" because it is reserved");
        }
        if (!texture_names.insert(desc.name).second) {
            return make_error(ErrorCode::InvalidArgument,
                              label + " duplicates the name \"" + desc.name + "\"");
        }
        if (desc.width > 0 || desc.height > 0) {
            if (desc.width == 0 || desc.height == 0) {
                return make_error(ErrorCode::InvalidArgument,
                                  label + " (\"" + desc.name +
                                      "\") must set both width and height");
            }
            if (desc.width > kMaxCompositorFixedDimension ||
                desc.height > kMaxCompositorFixedDimension) {
                return make_error(ErrorCode::InvalidArgument,
                                  label + " (\"" + desc.name + "\") dimensions must be 1.." +
                                      std::to_string(kMaxCompositorFixedDimension));
            }
        } else if (!std::isfinite(desc.scale) || desc.scale <= 0.0F || desc.scale > 1.0F) {
            return make_error(ErrorCode::InvalidArgument,
                              label + " (\"" + desc.name + "\") scale must be in (0, 1]");
        }
    }
    for (std::size_t i = 0; i < scene.effects.size(); ++i) {
        const CompositorEffect3D& effect = scene.effects[i];
        const std::uint8_t declared_outputs = shader_outputs(effect.shader);
        if (declared_outputs == 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "compositor effect " + std::to_string(i) + "'s shader " +
                                  std::to_string(static_cast<std::uint32_t>(effect.shader)) +
                                  " isn't a compositor shader made on this device");
        }
        for (const TextureId texture : effect.textures) {
            if (texture != TextureId::None && !has_texture(texture)) {
                return make_error(ErrorCode::NotFound,
                                  "compositor effect " + std::to_string(i) + " names no texture " +
                                      std::to_string(static_cast<std::uint32_t>(texture)));
            }
        }
        for (const std::int32_t named : effect.named_textures) {
            if (named == -1) {
                continue;
            }
            if (named < 0 || static_cast<std::size_t>(named) >= scene.effect_textures.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "compositor effect " + std::to_string(i) +
                                      " names an out-of-range compositor texture " +
                                      std::to_string(named));
            }
        }
        for (const auto& constant : effect.constants) {
            if (!std::ranges::all_of(constant, [](float v) { return std::isfinite(v); })) {
                return make_error(ErrorCode::InvalidArgument, "compositor effect " +
                                                                  std::to_string(i) +
                                                                  "'s constants are finite");
            }
        }
        if (effect.output_count < 1 || effect.output_count > kMaxCompositorOutputs) {
            return make_error(ErrorCode::InvalidArgument,
                              "compositor effect " + std::to_string(i) +
                                  " must have between 1 and " +
                                  std::to_string(kMaxCompositorOutputs) + " outputs");
        }
        if (effect.output_count != declared_outputs) {
            return make_error(ErrorCode::InvalidArgument, "compositor effect " + std::to_string(i) +
                                                              " has " +
                                                              std::to_string(effect.output_count) +
                                                              " output(s), but its shader writes " +
                                                              std::to_string(declared_outputs));
        }
        std::set<std::int32_t> seen_outputs;
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            const std::int32_t target = effect.outputs.at(o);
            if (target != kCompositorOutputScreen &&
                (target < 0 || static_cast<std::size_t>(target) >= scene.effect_textures.size())) {
                return make_error(ErrorCode::InvalidArgument,
                                  "compositor effect " + std::to_string(i) + " output " +
                                      std::to_string(o) + " names an invalid target " +
                                      std::to_string(target));
            }
            if (!seen_outputs.insert(target).second) {
                return make_error(ErrorCode::InvalidArgument,
                                  "compositor effect " + std::to_string(i) +
                                      " writes the same output target more than once");
            }
            if (o > 0 &&
                !compositor_output_compatible(scene, effect, effect.outputs.at(0), target)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "compositor effect " + std::to_string(i) +
                                      " outputs have incompatible dimensions");
            }
        }
    }
    for (std::size_t i = 0; i < scene.mesh_passes.size(); ++i) {
        const MeshPass3D& pass = scene.mesh_passes[i];
        const std::string label = "mesh pass " + std::to_string(i);
        if (!effect_point_has_depth(pass.callback)) {
            return make_error(ErrorCode::InvalidArgument,
                              label + " requires a depth-bearing callback point");
        }
        if (pass.layer_mask == 0 || (pass.layer_mask & ~kRenderLayers) != 0) {
            return make_error(ErrorCode::InvalidArgument,
                              label + " layer_mask must be in 1.." + std::to_string(kRenderLayers));
        }
        if (pass.output != kCompositorOutputScreen) {
            if (pass.output < 0 ||
                static_cast<std::size_t>(pass.output) >= scene.effect_textures.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  label + " output names an invalid target " +
                                      std::to_string(pass.output));
            }
            const CompositorTextureDesc& desc =
                scene.effect_textures.at(static_cast<std::size_t>(pass.output));
            if (desc.size_space != CompositorSizeSpace::Scene) {
                return make_error(ErrorCode::InvalidArgument, label + " output \"" + desc.name +
                                                                  "\" must use scene size_space");
            }
            if ((pass.depth_test || pass.depth_write) &&
                (desc.width != 0 || desc.height != 0 ||
                 std::abs(desc.scale - 1.0F) > kCompositorScaleEpsilon)) {
                return make_error(ErrorCode::InvalidArgument,
                                  label + " output \"" + desc.name +
                                      "\" must match full scene resolution when depth_test or "
                                      "depth_write is enabled");
            }
        }
        if (!std::isfinite(pass.clear_color.r) || !std::isfinite(pass.clear_color.g) ||
            !std::isfinite(pass.clear_color.b) || !std::isfinite(pass.clear_color.a)) {
            return make_error(ErrorCode::InvalidArgument, label + "'s clear_color must be finite");
        }
        if (pass.override_material.has_value()) {
            if (auto checked =
                    check_material_3d(*pass.override_material, frame_target, has_texture);
                !checked) {
                return checked;
            }
            if (pass.override_material->shader != ShaderId::None &&
                (!is_spatial_shader || !is_spatial_shader(pass.override_material->shader))) {
                return not_spatial_shader(pass.override_material->shader);
            }
        }
    }
    std::vector<bool> written(scene.effect_textures.size(), false);
    for (const EffectStep& step : ordered_effect_steps(scene)) {
        if (step.kind == EffectStep::Kind::MeshPass) {
            const std::int32_t target = scene.mesh_passes[step.index].output;
            if (target >= 0) {
                written[static_cast<std::size_t>(target)] = true;
            }
            continue;
        }
        const std::size_t i = step.index;
        const CompositorEffect3D& effect = scene.effects[i];
        for (const std::int32_t named : effect.named_textures) {
            if (named < 0) {
                continue;
            }
            const auto index = static_cast<std::size_t>(named);
            const CompositorTextureDesc& desc = scene.effect_textures[index];
            if (desc.history) {
                continue;
            }
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                if (effect.outputs.at(o) == named) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "compositor effect " + std::to_string(i) +
                                          " reads and writes non-history texture \"" + desc.name +
                                          "\"");
                }
            }
            if (!written[index]) {
                return make_error(ErrorCode::InvalidArgument,
                                  "compositor effect " + std::to_string(i) +
                                      " reads non-history texture \"" + desc.name +
                                      "\" before any effect writes it");
            }
        }
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            const std::int32_t target = effect.outputs.at(o);
            if (target >= 0) {
                written[static_cast<std::size_t>(target)] = true;
            }
        }
    }
    return {};
}

CompositorUniforms compositor_uniforms(const Scene3D& scene, const CompositorEffect3D& effect,
                                       std::uint32_t width, std::uint32_t height,
                                       bool normal_roughness, bool has_depth,
                                       std::uint32_t target_width, std::uint32_t target_height) {
    const auto to_floats = [](const std::array<double, 16>& m) {
        Mat4 out{};
        for (std::size_t i = 0; i < out.size(); ++i) {
            out.at(i) = static_cast<float>(m.at(i));
        }
        return out;
    };
    const std::uint32_t resolved_w = std::max(width, 1U);
    const std::uint32_t resolved_h = std::max(height, 1U);
    const std::uint32_t resolved_tw = target_width == 0 ? resolved_w : target_width;
    const std::uint32_t resolved_th = target_height == 0 ? resolved_h : target_height;
    CompositorUniforms out;
    out.constants = effect.constants;
    out.projection = scene.projection;
    out.inv_projection = to_floats(inverse_matrix(scene.projection));
    out.view = scene.camera;
    out.inv_view = to_floats(inverse_matrix(scene.camera));
    const auto w = static_cast<float>(resolved_w);
    const auto h = static_cast<float>(resolved_h);
    const auto tw = static_cast<float>(resolved_tw);
    const auto th = static_cast<float>(resolved_th);
    out.screen = {1.0F / w, 1.0F / h, w, h};
    out.target = {1.0F / tw, 1.0F / th, tw, th};
    const bool scaled = resolved_tw != resolved_w || resolved_th != resolved_h;
    out.options = {normal_roughness ? 1U : 0U, has_depth ? 1U : 0U, scaled ? 1U : 0U, 0U};
    return out;
}

namespace {

ShaderVm::Textures compositor_textures(const CompositorUniforms& uniforms,
                                       const CompositorScreen& screen,
                                       const CompositorParamSampler& params) {
    using cpu_compositor::kDepthBinding;
    using cpu_compositor::kFirstParamBinding;
    using cpu_compositor::kNormalBinding;
    using cpu_compositor::kScreenBinding;
    const auto sw = static_cast<std::int32_t>(screen.width);
    const auto sh = static_cast<std::int32_t>(screen.height);
    ShaderVm::Textures textures;
    textures.fetch = [sw, sh, &uniforms, &screen](std::uint32_t binding, std::int32_t x,
                                                  std::int32_t y) -> ShaderVm::Float4 {
        if (x < 0 || y < 0 || x >= sw || y >= sh) {
            return {0.0F, 0.0F, 0.0F, 0.0F};
        }
        const std::size_t at =
            (static_cast<std::size_t>(y) * screen.width) + static_cast<std::size_t>(x);
        if (binding == kScreenBinding) {
            return screen.color[at];
        }
        if (binding == kDepthBinding) {
            return {uniforms.options[1] == 0U || screen.depth.empty() ? 0.0F : screen.depth[at],
                    0.0F, 0.0F, 1.0F};
        }
        if (binding == kNormalBinding && !screen.normal_roughness.empty()) {
            return screen.normal_roughness[at];
        }
        return {0.0F, 0.0F, 0.0F, 0.0F};
    };
    textures.sample = [&params](std::uint32_t binding, float u, float v) -> ShaderVm::Float4 {
        if (binding >= kFirstParamBinding && params) {
            return params(binding - kFirstParamBinding, u, v);
        }
        return {0.0F, 0.0F, 0.0F, 0.0F};
    };
    textures.size = [&screen](std::uint32_t binding) -> std::array<std::uint32_t, 2> {
        if (binding < kFirstParamBinding) {
            return {screen.width, screen.height};
        }
        return {1U, 1U};
    };
    return textures;
}

}

void run_compositor(ShaderVm& fragment, const CompositorUniforms& uniforms,
                    const CompositorScreen& screen, const CompositorParamSampler& params,
                    std::uint32_t target_width, std::uint32_t target_height,
                    std::span<const std::span<std::array<float, 4>>> outputs) {
    const auto tw = static_cast<std::int32_t>(target_width);
    const auto th = static_cast<std::int32_t>(target_height);
    const auto inside_target = [&](std::int32_t x, std::int32_t y) {
        return x >= 0 && y >= 0 && x < tw && y < th;
    };
    const auto at_target = [&](std::int32_t x, std::int32_t y) {
        return (static_cast<std::size_t>(y) * target_width) + static_cast<std::size_t>(x);
    };
    const ShaderVm::Textures textures = compositor_textures(uniforms, screen, params);
    const std::array<std::span<const std::byte>, 1> buffers{std::as_bytes(std::span(&uniforms, 1))};
    for (std::int32_t y = 0; y < th; y += 2) {
        for (std::int32_t x = 0; x < tw; x += 2) {
            ShaderVm::Lanes lanes;
            lanes.count = 4;
            lanes.quad = true;
            for (std::uint32_t lane = 0; lane < 4; ++lane) {
                const auto px = static_cast<float>(x + static_cast<std::int32_t>(lane & 1U));
                const auto py = static_cast<float>(y + static_cast<std::int32_t>(lane >> 1U));
                lanes.inputs.at(lane).at(cpu_compositor::kFragCoord) = {px + 0.5F, py + 0.5F, 0.0F,
                                                                        0.0F};
            }
            fragment.run(lanes, buffers, textures);
            for (std::uint32_t lane = 0; lane < 4; ++lane) {
                const std::int32_t px = x + static_cast<std::int32_t>(lane & 1U);
                const std::int32_t py = y + static_cast<std::int32_t>(lane >> 1U);
                if (!inside_target(px, py) || lanes.discarded.at(lane)) {
                    continue;
                }
                const std::size_t dst = at_target(px, py);
                for (std::size_t o = 0; o < outputs.size(); ++o) {
                    outputs[o][dst] = lanes.outputs.at(lane).at(o);
                }
            }
        }
    }
}

void run_compositor_compute(ShaderVm& compute, const CompositorUniforms& uniforms,
                            const CompositorScreen& screen, const CompositorParamSampler& params,
                            std::uint32_t target_width, std::uint32_t target_height,
                            std::span<const std::span<std::array<float, 4>>> outputs) {
    const auto tw = static_cast<std::int32_t>(target_width);
    const auto th = static_cast<std::int32_t>(target_height);
    ShaderVm::Textures textures = compositor_textures(uniforms, screen, params);
    textures.storage_size = [target_width,
                             target_height](std::uint32_t) -> std::array<std::uint32_t, 2> {
        return {target_width, target_height};
    };
    textures.store = [tw, th, target_width, outputs](std::uint32_t binding, std::int32_t x,
                                                     std::int32_t y,
                                                     const ShaderVm::Float4& value) {
        if (binding < outputs.size() && x >= 0 && y >= 0 && x < tw && y < th) {
            outputs[binding][(static_cast<std::size_t>(y) * target_width) +
                             static_cast<std::size_t>(x)] = value;
        }
    };
    const std::array<std::span<const std::byte>, 1> buffers{std::as_bytes(std::span(&uniforms, 1))};
    for (std::uint32_t y = 0; y < target_height; ++y) {
        for (std::uint32_t x = 0; x < target_width;
             x += static_cast<std::uint32_t>(ShaderVm::kLanes)) {
            const std::uint32_t active = std::min<std::uint32_t>(
                static_cast<std::uint32_t>(ShaderVm::kLanes), target_width - x);
            std::array<std::array<std::uint32_t, 3>, ShaderVm::kLanes> ids{};
            for (std::uint32_t lane = 0; lane < active; ++lane) {
                ids.at(lane) = {x + lane, y, 0U};
            }
            compute.run_compute(ids, active, buffers, textures);
        }
    }
}

}
}
