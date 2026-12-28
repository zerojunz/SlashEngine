#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/render/compositor.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/pipeline_order.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

inline constexpr std::string_view kPipelineSuffix = ".pipeline.json";
[[nodiscard]] bool is_pipeline_path(std::string_view path);

inline constexpr std::array<std::string_view, 19> kPipelinePasses{
    "ssao",           "ssr",         "glow",        "adjustments",   "subsurface",
    "volumetric_fog", "sdfgi",       "dof",         "auto_exposure", "taa",
    "decals",         "fog",         "mesh_blend",  "shadows",       "sky",
    "probes",         "ray_tracing", "motion_blur", "scaling"};

struct PipelineTexture {
    std::string name;
    render::CompositorTextureFormat format = render::CompositorTextureFormat::Rgba16f;
    render::CompositorSizeSpace size_space = render::CompositorSizeSpace::Scene;
    render::CompositorFilter filter = render::CompositorFilter::Linear;
    float scale = 1.0F;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool history = false;
};

enum class PipelineEffectKind : std::uint8_t { Screen, MeshPass };

struct PipelineEffect {
    std::string name;
    bool enabled = true;
    PipelineEffectKind kind = PipelineEffectKind::Screen;
    render::EffectCallback callback = render::EffectCallback::PostTransparent;
    std::string material;
    std::map<std::string, json::Value> material_params;
    std::map<std::string, std::string> inputs;
    std::vector<std::string> outputs;
    bool needs_normal_roughness = false;
    std::string code;
    std::uint32_t layer_mask = render::kRenderLayers;
    render::MeshPassQueue queue = render::MeshPassQueue::Opaque;
    bool clear_output = false;
    render::Color clear_color{.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 0.0F};
    bool depth_test = true;
    bool depth_write = true;
    render::DepthCompare depth_compare = render::DepthCompare::Less;
    std::optional<render::CullMode> override_cull{}; // NOLINT(readability-redundant-member-init)
};

struct PipelineFile {
    std::map<std::string, bool> passes;
    render::PipelineOrder order;
    std::vector<PipelineTexture> textures;
    std::vector<PipelineEffect> effects;
};

[[nodiscard]] std::string_view effect_callback_name(render::EffectCallback callback);
[[nodiscard]] std::optional<render::EffectCallback> effect_callback_named(std::string_view name);

[[nodiscard]] json::Value pipeline_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_pipeline(const json::Value& doc);
[[nodiscard]] Result<PipelineFile> parse_pipeline(const json::Value& doc);

using CompositorCode = std::function<void(const world::World& world, PipelineEffect& effect)>;
void add_compositor_code(const std::string& name, CompositorCode code);
[[nodiscard]] CompositorCode compositor_code(const std::string& name);

struct PipelineChoice {
    entt::entity entity = entt::null;
    std::string path;
    std::string at;
};
[[nodiscard]] PipelineChoice pipeline_of(const world::World& world, entt::entity camera);

[[nodiscard]] bool pipeline_pass_off(const std::map<std::string, bool>& passes,
                                     std::string_view name);

void apply_pipeline_passes(const std::map<std::string, bool>& passes, render::Scene3D& scene);

}
