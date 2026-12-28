#include "slash/scene3d/pipeline.hpp"

#include "slash/core/assert.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <mutex>
#include <set>
#include <utility>

namespace slash::scene3d {

namespace {

constexpr float kPipelineScaleEpsilon = 1e-6F;

constexpr std::array<std::string_view, render::kEffectCallbacks> kCallbackNames{
    "pre_opaque",       "post_opaque",  "post_sky",    "pre_transparent",
    "post_transparent", "post_upscale", "post_tonemap"};

constexpr std::array<std::string_view, 8> kMeshPassOnlyFields{
    "layer_mask", "queue",       "clear_output",  "clear_color",
    "depth_test", "depth_write", "depth_compare", "override_cull"};

std::optional<render::CullMode> parse_cull_mode(std::string_view name) {
    if (name == "back") {
        return render::CullMode::Back;
    }
    if (name == "front") {
        return render::CullMode::Front;
    }
    if (name == "disabled") {
        return render::CullMode::Disabled;
    }
    return std::nullopt;
}

bool callback_has_depth(render::EffectCallback callback) {
    return callback != render::EffectCallback::PostUpscale &&
           callback != render::EffectCallback::PostTonemap;
}

std::string_view non_orderable_stage_reason(std::string_view name) {
    if (name == "decals") {
        return "\"decals\" is fused into mesh shading and cannot be ordered independently";
    }
    if (name == "fog") {
        return "\"fog\" is fused into mesh shading and cannot be ordered independently";
    }
    if (name == "adjustments") {
        return "\"adjustments\" is fused into tonemap and compatibility post shading and cannot "
               "be ordered independently";
    }
    if (name == "probes") {
        return "\"probes\" runs as a pre-frame capture bound into mesh shading and cannot be "
               "ordered independently";
    }
    return {};
}

void rewrite_order_schema_errors(const json::Value& doc,
                                 std::vector<json::ValidationError>& errors) {
    const json::Value* order = doc.find("order");
    if (order == nullptr || !order->is_array()) {
        return;
    }
    const json::Array& list = order->as_array();
    constexpr std::string_view kPrefix = "/order/";
    for (json::ValidationError& error : errors) {
        if (!error.path.starts_with(kPrefix)) {
            continue;
        }
        const std::string_view rest = std::string_view(error.path).substr(kPrefix.size());
        std::size_t index = 0;
        const char* const begin = rest.data();
        const char* const end = begin + rest.size();
        const auto [ptr, ec] = std::from_chars(begin, end, index);
        if (ec != std::errc{} || ptr != end || index >= list.size() || !list[index].is_string()) {
            continue;
        }
        const std::string& name = list[index].as_string();
        if (const std::string_view reason = non_orderable_stage_reason(name); !reason.empty()) {
            error.message = std::string(reason);
        } else if (!render::pipeline_stage_named(name)) {
            error.message = "unknown pipeline stage \"" + name + "\"";
        }
    }
}

constexpr std::string_view kSchema = R"({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "SlashEngine pipeline",
  "description": "A frame's passes, optional relative stage order, named textures and compositor effects, named by an Environment3D's or a Camera3D's compositor. Each renderer runs the stages and effects it supports.",
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "passes": {
      "type": "object",
      "description": "Passes by name: false turns one off whatever the environment and project say; true or missing leaves it to them.",
      "additionalProperties": false,
      "properties": {
        "ssao": {"type": "boolean", "description": "Screen-space ambient occlusion."},
        "ssr": {"type": "boolean", "description": "Screen-space reflections."},
        "glow": {"type": "boolean", "description": "Glow."},
        "adjustments": {"type": "boolean", "description": "Brightness, contrast, saturation and the color correction (fused into tonemap and compatibility post shading; not independently orderable)."},
        "subsurface": {"type": "boolean", "description": "Subsurface scattering."},
        "volumetric_fog": {"type": "boolean", "description": "Volumetric fog."},
        "sdfgi": {"type": "boolean", "description": "SDFGI."},
        "dof": {"type": "boolean", "description": "Depth of field, near and far."},
        "auto_exposure": {"type": "boolean", "description": "Auto exposure."},
        "taa": {"type": "boolean", "description": "TAA."},
        "decals": {"type": "boolean", "description": "Decals (fused into mesh shading; not independently orderable)."},
        "fog": {"type": "boolean", "description": "Environment fog (fused into mesh shading; not independently orderable)."},
        "mesh_blend": {"type": "boolean", "description": "Mesh blending."},
        "shadows": {"type": "boolean", "description": "Directional and positional shadows."},
        "sky": {"type": "boolean", "description": "Sky background rendering."},
        "probes": {"type": "boolean", "description": "Reflection probes (pre-frame capture bound into mesh shading; not independently orderable)."},
        "ray_tracing": {"type": "boolean", "description": "Ray-traced effects and path tracing (path tracing uses a separate top-level path when active)."},
        "motion_blur": {"type": "boolean", "description": "Motion blur."},
        "scaling": {"type": "boolean", "description": "Render-scale upscaling and frame generation (the scaling stage covers temporal upscaling; this switch also disables frame generation and spatial scaling)."}
      }
    },
    "order": {
      "type": "array",
      "description": "Optional relative order for independently scheduled pipeline stages. An empty array is the default, each name appears at most once, and naming a stage never enables it. Disabled and unavailable stages remain in validation so files stay portable across devices. Available stages execute in the resolved order. Unconstrained stages use the default order as a tie-breaker. Excludes non-independent switches: decals and fog (fused into mesh shading), adjustments (fused into tonemap and compatibility post shading), and probes (pre-frame capture bound into mesh shading).",
      "items": {
        "type": "string",
        "enum": [
          "shadows",
          "volumetric_fog",
          "prepass",
          "ssao",
          "ray_tracing",
          "sdfgi",
          "ssr",
          "opaque",
          "subsurface",
          "mesh_blend",
          "sky",
          "transparent",
          "taa",
          "scaling",
          "dof",
          "motion_blur",
          "auto_exposure",
          "glow",
          "tonemap"
        ]
      }
    },
    "textures": {
      "type": "array",
      "maxItems": 16,
      "description": "Named transient or persistent history textures usable as compositor effect inputs and outputs.",
      "items": {
        "type": "object",
        "additionalProperties": false,
        "required": ["name"],
        "properties": {
          "name": {"type": "string", "minLength": 1, "description": "Unique texture name; cannot be \"screen\"."},
          "format": {"enum": ["rgba16f", "rgba8", "rg16f", "r16f", "r8"], "description": "Pixel format. Default rgba16f."},
          "size_space": {"enum": ["scene", "output"], "description": "Reference extent for scaled sizing. Default scene."},
          "filter": {"enum": ["linear", "nearest"], "description": "Sampling filter. Default linear."},
          "scale": {"type": "number", "exclusiveMinimum": 0, "maximum": 1, "description": "Relative scale factor when width and height are omitted. Default 1."},
          "width": {"type": "integer", "minimum": 1, "maximum": 8192, "description": "Fixed width in pixels, paired with height."},
          "height": {"type": "integer", "minimum": 1, "maximum": 8192, "description": "Fixed height in pixels, paired with width."},
          "history": {"type": "boolean", "description": "Whether the texture persists across frames via double buffering. Default false."}
        }
      }
    },
    "effects": {
      "type": "array",
      "maxItems": 16,
      "description": "Compositor effects and layer-filtered mesh passes, drawn in this order within each point of the frame.",
      "items": {
        "type": "object",
        "additionalProperties": false,
        "required": ["name"],
        "properties": {
          "name": {"type": "string", "minLength": 1, "description": "The effect's name, unique in the file."},
          "enabled": {"type": "boolean", "description": "Whether it draws. Default true."},
          "kind": {"enum": ["screen", "mesh_pass"], "description": "Pass kind: screen runs a full-screen compositor shader; mesh_pass renders scene meshes matching layer_mask. Default screen."},
          "effect_callback_type": {"enum": ["pre_opaque", "post_opaque", "post_sky", "pre_transparent", "post_transparent", "post_upscale", "post_tonemap"], "description": "Where in the frame it draws: pre_opaque before the opaque meshes and sky, post_opaque after the opaque meshes and before the sky, post_sky after the sky, pre_transparent before the blended meshes, post_transparent after the blended meshes and before TAA, FSR2/FSR3 and post-processing, post_upscale at the clustered renderer's output size in linear HDR after temporal upscaling and before depth of field, motion blur, glow and tonemapping (with no depth or normals), post_tonemap at the clustered renderer's output size in LDR after tonemapping and before 2D canvas drawing and spatial upscaling (with no depth or normals). Default post_transparent."},
          "material": {"type": "string", "pattern": "\\.(standard_)?material\\.json$", "description": "Project path of a compositor .material.json for screen effects, or an optional spatial .material.json or .standard_material.json override for mesh_pass entries."},
          "material_params": {"type": "object", "description": "Values of the material's params by name, over its defaults."},
          "inputs": {"type": "object", "additionalProperties": {"type": "string", "minLength": 1}, "description": "Maps material texture parameter names to declared pipeline texture names (screen effects only)."},
          "outputs": {"type": "array", "minItems": 1, "maxItems": 4, "items": {"type": "string", "minLength": 1}, "description": "Output target names (\"screen\" or declared pipeline texture names). Defaults to [\"screen\"]. Mesh passes accept at most 1 scene-space target."},
          "needs_normal_roughness": {"type": "boolean", "description": "Whether NORMAL_ROUGHNESS_TEXTURE reads the prepass's normals and roughness, which the frame then draws. Default false: it reads a normal facing the camera and a roughness of 1."},
          "code": {"type": "string", "description": "The name of a C++ callback the game's code registers with scene3d::add_compositor_code, run each frame before the effect draws to change it."},
          "layer_mask": {"type": "integer", "minimum": 1, "maximum": 1048575, "description": "Render layer bitmask for mesh_pass entries. Default 1048575."},
          "queue": {"enum": ["opaque", "transparent", "all"], "description": "Which draw queue a mesh_pass renders. Default opaque."},
          "clear_output": {"type": "boolean", "description": "Whether a mesh_pass clears its output target to clear_color before drawing. Default false."},
          "clear_color": {"type": "array", "minItems": 4, "maxItems": 4, "items": {"type": "number"}, "description": "RGBA clear color for a mesh_pass when clear_output is true or on first write to a transient target. Default [0, 0, 0, 0]."},
          "depth_test": {"type": "boolean", "description": "Whether a mesh_pass tests against the scene depth buffer. Default true."},
          "depth_write": {"type": "boolean", "description": "Whether a mesh_pass writes to the scene depth buffer. Default true."},
          "depth_compare": {"enum": ["never", "less", "less_equal", "equal", "greater_equal", "greater", "not_equal", "always"], "description": "Camera-distance depth comparison for a mesh_pass (mapped internally to reverse-Z). Default less."},
          "override_cull": {"enum": ["back", "front", "disabled"], "description": "Optional face culling override for a mesh_pass."}
        }
      }
    }
  }
})";

struct CodeRegistry {
    std::mutex lock;
    std::map<std::string, CompositorCode, std::less<>> code;
};

CodeRegistry& registry() {
    static CodeRegistry codes;
    return codes;
}

bool flag(const json::Value& object, std::string_view key, bool otherwise) {
    const json::Value* found = object.find(key);
    return found != nullptr ? found->as_bool() : otherwise;
}

std::string text(const json::Value& object, std::string_view key) {
    const json::Value* found = object.find(key);
    return found != nullptr ? found->as_string() : std::string();
}

render::CompositorTextureFormat parse_format(std::string_view name) {
    if (name == "rgba8") {
        return render::CompositorTextureFormat::Rgba8;
    }
    if (name == "rg16f") {
        return render::CompositorTextureFormat::Rg16f;
    }
    if (name == "r16f") {
        return render::CompositorTextureFormat::R16f;
    }
    if (name == "r8") {
        return render::CompositorTextureFormat::R8;
    }
    return render::CompositorTextureFormat::Rgba16f;
}

render::CompositorSizeSpace parse_size_space(std::string_view name) {
    return name == "output" ? render::CompositorSizeSpace::Output
                            : render::CompositorSizeSpace::Scene;
}

render::CompositorFilter parse_filter(std::string_view name) {
    return name == "nearest" ? render::CompositorFilter::Nearest : render::CompositorFilter::Linear;
}

struct TextureInfo {
    bool fixed = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    render::CompositorSizeSpace size_space = render::CompositorSizeSpace::Scene;
    float scale = 1.0F;
    bool history = false;
};

TextureInfo output_info(const std::map<std::string, TextureInfo, std::less<>>& textures,
                        std::string_view target, render::EffectCallback callback) {
    if (target == "screen") {
        const bool post = callback == render::EffectCallback::PostUpscale ||
                          callback == render::EffectCallback::PostTonemap;
        return {.fixed = false,
                .size_space =
                    post ? render::CompositorSizeSpace::Output : render::CompositorSizeSpace::Scene,
                .scale = 1.0F};
    }
    const auto found = textures.find(target);
    return found != textures.end() ? found->second : TextureInfo{};
}

bool compatible(const TextureInfo& a, const TextureInfo& b) {
    if (a.fixed != b.fixed) {
        return false;
    }
    if (a.fixed) {
        return a.width == b.width && a.height == b.height;
    }
    return a.size_space == b.size_space && a.scale == b.scale;
}

}

bool is_pipeline_path(std::string_view path) {
    return path.ends_with(kPipelineSuffix);
}

std::string_view effect_callback_name(render::EffectCallback callback) {
    return kCallbackNames.at(static_cast<std::size_t>(callback));
}

std::optional<render::EffectCallback> effect_callback_named(std::string_view name) {
    for (std::size_t i = 0; i < kCallbackNames.size(); ++i) {
        if (kCallbackNames.at(i) == name) {
            return static_cast<render::EffectCallback>(i);
        }
    }
    return std::nullopt;
}

json::Value pipeline_schema() {
    static const json::Value schema = [] {
        auto parsed = json::parse(kSchema);
        SLASH_ASSERT(parsed.ok(), "the pipeline schema parses");
        return std::move(parsed).value();
    }();
    return schema;
}

namespace {

std::vector<json::ValidationError> validate_and_resolve_pipeline(const json::Value& doc,
                                                                 render::PipelineOrder& out_order) {
    out_order = render::default_pipeline_order();
    std::vector<json::ValidationError> errors = json::validate(doc, pipeline_schema());
    if (!errors.empty()) {
        rewrite_order_schema_errors(doc, errors);
        return errors;
    }
    if (const json::Value* order = doc.find("order"); order != nullptr) {
        const json::Array& list = order->as_array();
        std::vector<std::string_view> names;
        names.reserve(list.size());
        for (const json::Value& item : list) {
            names.emplace_back(item.as_string());
        }
        const auto resolved = render::resolve_pipeline_order(names);
        if (resolved.ok()) {
            out_order = resolved.order;
        } else {
            for (const render::PipelineOrderError& error : resolved.errors) {
                errors.push_back({"/order/" + std::to_string(error.index), error.message});
            }
        }
    }
    std::map<std::string, TextureInfo, std::less<>> declared_textures;
    if (const json::Value* textures = doc.find("textures"); textures != nullptr) {
        const json::Array& list = textures->as_array();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const json::Value& item = list[i];
            const std::string base = "/textures/" + std::to_string(i);
            const std::string& name = item.find("name")->as_string();
            if (name == "screen") {
                errors.push_back({base + "/name", "a pipeline texture can't be named \"screen\""});
                continue;
            }
            const bool has_w = item.find("width") != nullptr;
            const bool has_h = item.find("height") != nullptr;
            const bool has_scale = item.find("scale") != nullptr;
            if (has_w != has_h) {
                errors.push_back({base + (has_w ? "/height" : "/width"),
                                  "width and height must be specified together"});
            }
            if (has_scale && (has_w || has_h)) {
                errors.push_back(
                    {base + "/scale", "scale can't be combined with fixed width and height"});
            }
            TextureInfo info;
            info.size_space = parse_size_space(text(item, "size_space"));
            if (has_w && has_h) {
                info.fixed = true;
                info.width = static_cast<std::uint32_t>(item.find("width")->as_int());
                info.height = static_cast<std::uint32_t>(item.find("height")->as_int());
            } else if (const json::Value* scale = item.find("scale"); scale != nullptr) {
                info.scale = static_cast<float>(scale->as_double());
            }
            info.history = flag(item, "history", false);
            if (!declared_textures.emplace(name, info).second) {
                errors.push_back({base + "/name", "another texture is named \"" + name + "\""});
            }
        }
    }
    const json::Value* effects = doc.find("effects");
    if (effects == nullptr) {
        return errors;
    }
    std::set<std::string, std::less<>> names;
    const json::Array& list = effects->as_array();
    std::vector<render::EffectCallback> callbacks(list.size(),
                                                  render::EffectCallback::PostTransparent);
    for (std::size_t i = 0; i < list.size(); ++i) {
        const json::Value& item = list[i];
        const std::string base = "/effects/" + std::to_string(i);
        const std::string& name = item.find("name")->as_string();
        if (!names.insert(name).second) {
            errors.push_back({base + "/name", "another effect is named \"" + name + "\""});
        }
        const bool is_mesh_pass = text(item, "kind") == "mesh_pass";
        if (const json::Value* point = item.find("effect_callback_type"); point != nullptr) {
            if (const auto named = effect_callback_named(point->as_string())) {
                callbacks[i] = *named;
            }
        }
        if (is_mesh_pass) {
            if (const json::Value* mat = item.find("material"); mat != nullptr) {
                const std::string& mat_path = mat->as_string();
                if (!mat_path.ends_with(".material.json") &&
                    !mat_path.ends_with(".standard_material.json")) {
                    errors.push_back({base + "/material",
                                      "a mesh pass's material must be a .material.json or "
                                      ".standard_material.json file"});
                }
            }
            if (!callback_has_depth(callbacks[i])) {
                errors.push_back({base + "/effect_callback_type",
                                  "a mesh pass requires a depth-bearing callback point"});
            }
            if (item.find("inputs") != nullptr) {
                errors.push_back({base + "/inputs", "a mesh pass cannot declare inputs"});
            }
            if (flag(item, "needs_normal_roughness", false)) {
                errors.push_back({base + "/needs_normal_roughness",
                                  "a mesh pass cannot request normal/roughness"});
            }
            if (const json::Value* cc = item.find("clear_color"); cc != nullptr) {
                for (std::size_t c = 0; c < cc->as_array().size(); ++c) {
                    if (!std::isfinite(cc->as_array()[c].as_double())) {
                        errors.push_back({base + "/clear_color/" + std::to_string(c),
                                          "clear_color channels must be finite"});
                    }
                }
            }
            const bool depth_test = flag(item, "depth_test", true);
            const bool depth_write = flag(item, "depth_write", true);
            if (const json::Value* outputs = item.find("outputs"); outputs != nullptr) {
                const json::Array& out_list = outputs->as_array();
                if (out_list.size() != 1) {
                    errors.push_back(
                        {base + "/outputs", "a mesh pass must specify exactly 1 output target"});
                } else {
                    const std::string& target = out_list[0].as_string();
                    const std::string out_path = base + "/outputs/0";
                    if (target != "screen") {
                        const auto found = declared_textures.find(target);
                        if (found == declared_textures.end()) {
                            errors.push_back(
                                {out_path, "unknown pipeline texture \"" + target + "\""});
                        } else {
                            if (found->second.size_space != render::CompositorSizeSpace::Scene) {
                                errors.push_back({out_path, "a mesh pass output \"" + target +
                                                                "\" must use scene size_space"});
                            }
                            if ((depth_test || depth_write) &&
                                (found->second.fixed ||
                                 std::abs(found->second.scale - 1.0F) > kPipelineScaleEpsilon)) {
                                errors.push_back(
                                    {out_path, "a mesh pass output \"" + target +
                                                   "\" must match full scene resolution when "
                                                   "depth_test or depth_write is enabled"});
                            }
                        }
                    }
                }
            }
            continue;
        }
        const json::Value* mat = item.find("material");
        if (mat == nullptr) {
            errors.push_back({base + "/material", "a screen effect requires a material"});
        } else if (!mat->as_string().ends_with(".material.json")) {
            errors.push_back(
                {base + "/material", "a compositor effect's material is a .material.json file"});
        }
        for (const std::string_view field : kMeshPassOnlyFields) {
            if (item.find(field) != nullptr) {
                errors.push_back({base + "/" + std::string(field),
                                  "\"" + std::string(field) + "\" is only valid on mesh_pass"});
            }
        }
        if (const json::Value* inputs = item.find("inputs"); inputs != nullptr) {
            for (const auto& [param, value] : inputs->as_object()) {
                const std::string& target = value.as_string();
                if (!declared_textures.contains(target)) {
                    errors.push_back({base + "/inputs/" + json::pointer_escape(param),
                                      "unknown pipeline texture \"" + target + "\""});
                }
            }
        }
        if (const json::Value* outputs = item.find("outputs"); outputs != nullptr) {
            const json::Array& out_list = outputs->as_array();
            std::set<std::string, std::less<>> seen_outputs;
            std::optional<TextureInfo> first_info;
            for (std::size_t o = 0; o < out_list.size(); ++o) {
                const std::string& target = out_list[o].as_string();
                const std::string out_path = base + "/outputs/" + std::to_string(o);
                if (target != "screen" && !declared_textures.contains(target)) {
                    errors.push_back({out_path, "unknown pipeline texture \"" + target + "\""});
                    continue;
                }
                if (!seen_outputs.insert(target).second) {
                    errors.push_back({out_path, "duplicate output target \"" + target + "\""});
                    continue;
                }
                const TextureInfo info = output_info(declared_textures, target, callbacks[i]);
                if (!first_info) {
                    first_info = info;
                } else if (!compatible(*first_info, info)) {
                    errors.push_back(
                        {out_path, "output \"" + target + "\" dimensions don't match output 0"});
                }
            }
        }
    }
    if (!errors.empty()) {
        return errors;
    }
    std::set<std::string, std::less<>> written;
    for (std::size_t cb = 0; cb < render::kEffectCallbacks; ++cb) {
        const auto point = static_cast<render::EffectCallback>(cb);
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (callbacks[i] != point) {
                continue;
            }
            const json::Value& item = list[i];
            if (!flag(item, "enabled", true)) {
                continue;
            }
            const std::string base = "/effects/" + std::to_string(i);
            std::set<std::string, std::less<>> writes_here;
            if (const json::Value* outputs = item.find("outputs"); outputs != nullptr) {
                for (const json::Value& target : outputs->as_array()) {
                    if (target.as_string() != "screen") {
                        writes_here.insert(target.as_string());
                    }
                }
            }
            if (const json::Value* inputs = item.find("inputs"); inputs != nullptr) {
                for (const auto& [param, value] : inputs->as_object()) {
                    const std::string& target = value.as_string();
                    const auto found = declared_textures.find(target);
                    if (found == declared_textures.end() || found->second.history) {
                        continue;
                    }
                    const std::string path = base + "/inputs/" + json::pointer_escape(param);
                    if (writes_here.contains(target)) {
                        errors.push_back(
                            {path, "non-history texture \"" + target +
                                       "\" can't be both read and written by the same effect"});
                    } else if (!written.contains(target)) {
                        errors.push_back({path, "non-history texture \"" + target +
                                                    "\" is read before any enabled effect writes "
                                                    "it"});
                    }
                }
            }
            written.insert(writes_here.begin(), writes_here.end());
        }
    }
    return errors;
}

}

std::vector<json::ValidationError> validate_pipeline(const json::Value& doc) {
    render::PipelineOrder unused;
    return validate_and_resolve_pipeline(doc, unused);
}

Result<PipelineFile> parse_pipeline(const json::Value& doc) {
    PipelineFile out;
    if (const auto errors = validate_and_resolve_pipeline(doc, out.order); !errors.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          errors.front().path + ": " + errors.front().message);
    }
    if (const json::Value* passes = doc.find("passes"); passes != nullptr) {
        for (const auto& [name, on] : passes->as_object()) {
            out.passes.emplace(name, on.as_bool());
        }
    }
    if (const json::Value* textures = doc.find("textures"); textures != nullptr) {
        for (const json::Value& item : textures->as_array()) {
            PipelineTexture tex;
            tex.name = text(item, "name");
            if (const json::Value* fmt = item.find("format"); fmt != nullptr) {
                tex.format = parse_format(fmt->as_string());
            }
            if (const json::Value* space = item.find("size_space"); space != nullptr) {
                tex.size_space = parse_size_space(space->as_string());
            }
            if (const json::Value* flt = item.find("filter"); flt != nullptr) {
                tex.filter = parse_filter(flt->as_string());
            }
            if (const json::Value* scale = item.find("scale"); scale != nullptr) {
                tex.scale = static_cast<float>(scale->as_double());
            }
            if (const json::Value* width = item.find("width"); width != nullptr) {
                tex.width = static_cast<std::uint32_t>(width->as_int());
            }
            if (const json::Value* height = item.find("height"); height != nullptr) {
                tex.height = static_cast<std::uint32_t>(height->as_int());
            }
            tex.history = flag(item, "history", false);
            out.textures.push_back(std::move(tex));
        }
    }
    if (const json::Value* effects = doc.find("effects"); effects != nullptr) {
        for (const json::Value& item : effects->as_array()) {
            PipelineEffect effect;
            effect.name = text(item, "name");
            effect.enabled = flag(item, "enabled", true);
            if (text(item, "kind") == "mesh_pass") {
                effect.kind = PipelineEffectKind::MeshPass;
            }
            if (const json::Value* point = item.find("effect_callback_type"); point != nullptr) {
                if (const auto named = effect_callback_named(point->as_string())) {
                    effect.callback = *named;
                }
            }
            effect.material = text(item, "material");
            if (const json::Value* params = item.find("material_params"); params != nullptr) {
                for (const auto& [name, value] : params->as_object()) {
                    effect.material_params.emplace(name, value);
                }
            }
            if (const json::Value* inputs = item.find("inputs"); inputs != nullptr) {
                for (const auto& [param, value] : inputs->as_object()) {
                    effect.inputs.emplace(param, value.as_string());
                }
            }
            if (const json::Value* outputs = item.find("outputs"); outputs != nullptr) {
                for (const json::Value& target : outputs->as_array()) {
                    effect.outputs.push_back(target.as_string());
                }
            }
            effect.needs_normal_roughness = flag(item, "needs_normal_roughness", false);
            effect.code = text(item, "code");
            if (const json::Value* mask = item.find("layer_mask"); mask != nullptr) {
                effect.layer_mask = static_cast<std::uint32_t>(mask->as_int());
            }
            if (const json::Value* queue = item.find("queue"); queue != nullptr) {
                if (const auto parsed = render::parse_mesh_pass_queue(queue->as_string())) {
                    effect.queue = *parsed;
                }
            }
            effect.clear_output = flag(item, "clear_output", false);
            if (const json::Value* cc = item.find("clear_color"); cc != nullptr) {
                const json::Array& arr = cc->as_array();
                effect.clear_color = {.r = static_cast<float>(arr[0].as_double()),
                                      .g = static_cast<float>(arr[1].as_double()),
                                      .b = static_cast<float>(arr[2].as_double()),
                                      .a = static_cast<float>(arr[3].as_double())};
            }
            effect.depth_test = flag(item, "depth_test", true);
            effect.depth_write = flag(item, "depth_write", true);
            if (const json::Value* cmp = item.find("depth_compare"); cmp != nullptr) {
                if (const auto parsed = render::parse_depth_compare(cmp->as_string())) {
                    effect.depth_compare = *parsed;
                }
            }
            if (const json::Value* cull = item.find("override_cull"); cull != nullptr) {
                effect.override_cull = parse_cull_mode(cull->as_string());
            }
            out.effects.push_back(std::move(effect));
        }
    }
    return out;
}

void add_compositor_code(const std::string& name, CompositorCode code) {
    CodeRegistry& codes = registry();
    const std::scoped_lock held(codes.lock);
    if (code) {
        codes.code.insert_or_assign(name, std::move(code));
    } else {
        codes.code.erase(name);
    }
}

CompositorCode compositor_code(const std::string& name) {
    CodeRegistry& codes = registry();
    const std::scoped_lock held(codes.lock);
    const auto found = codes.code.find(name);
    return found != codes.code.end() ? found->second : CompositorCode{};
}

PipelineChoice pipeline_of(const world::World& world, entt::entity camera) {
    const auto& ecs = world.ecs();
    if (camera != entt::null && world.valid(camera)) {
        if (const auto* lens = ecs.try_get<world::Camera3D>(camera);
            lens != nullptr && !lens->compositor.empty()) {
            return {.entity = camera,
                    .path = lens->compositor,
                    .at = "/components/Camera3D/compositor"};
        }
    }
    entt::entity first = entt::null;
    for (const entt::entity entity : ecs.view<const world::Environment3D>()) {
        if (first == entt::null || entt::to_entity(entity) < entt::to_entity(first)) {
            first = entity;
        }
    }
    if (first == entt::null) {
        return {};
    }
    const auto& environment = ecs.get<const world::Environment3D>(first);
    if (environment.compositor.empty()) {
        return {};
    }
    return {.entity = first,
            .path = environment.compositor,
            .at = "/components/Environment3D/compositor"};
}

bool pipeline_pass_off(const std::map<std::string, bool>& passes, std::string_view name) {
    const auto found = passes.find(std::string(name));
    return found != passes.end() && !found->second;
}

void apply_pipeline_passes(const std::map<std::string, bool>& passes, render::Scene3D& scene) {
    const auto off = [&](std::string_view name) { return pipeline_pass_off(passes, name); };
    if (off("ssao")) {
        scene.ssao.enabled = false;
    }
    if (off("ssr")) {
        scene.ssr.enabled = false;
    }
    if (off("glow")) {
        scene.post.glow = false;
    }
    if (off("adjustments")) {
        scene.post.adjustments = false;
    }
    if (off("subsurface")) {
        scene.subsurface.quality = render::SubsurfaceQuality::Disabled;
    }
    if (off("mesh_blend")) {
        scene.mesh_blend.quality = render::MeshBlendQuality::Disabled;
    }
    if (off("volumetric_fog")) {
        scene.volumetric_fog.enabled = false;
        scene.volumetric_fog.volumes.clear();
    }
    if (off("sdfgi")) {
        scene.sdfgi.enabled = false;
    }
    if (off("dof")) {
        scene.post.dof_far = false;
        scene.post.dof_near = false;
    }
    if (off("auto_exposure")) {
        scene.post.auto_exposure = false;
    }
    if (off("taa")) {
        scene.use_taa = false;
    }
    if (off("decals")) {
        scene.decals.decals.clear();
    }
    if (off("fog")) {
        scene.fog.enabled = false;
    }
    if (off("shadows")) {
        for (render::Light3D& light : scene.lights) {
            light.shadow = false;
        }
    }
    if (off("sky")) {
        scene.sky.kind = render::SkyKind::None;
    }
    if (off("probes")) {
        scene.reflections.probes.clear();
        scene.reflections.atlas = render::TextureId::None;
    }
    if (off("ray_tracing")) {
        scene.ray_tracing = {};
        scene.path_trace = std::nullopt;
    }
    if (off("motion_blur")) {
        scene.post.motion_blur = 0.0F;
    }
    if (off("scaling")) {
        scene.fsr2 = std::nullopt;
        scene.frame_generation = false;
        scene.frame_generator.clear();
    }
}

}
