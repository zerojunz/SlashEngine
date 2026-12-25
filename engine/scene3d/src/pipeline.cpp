#include "slash/scene3d/pipeline.hpp"

#include "slash/core/assert.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <set>
#include <utility>

namespace slash::scene3d {

namespace {

constexpr std::array<std::string_view, render::kEffectCallbacks> kCallbackNames{
    "pre_opaque",       "post_opaque",  "post_sky",    "pre_transparent",
    "post_transparent", "post_upscale", "post_tonemap"};

constexpr float kScaleEpsilon = 1e-6F;

constexpr std::string_view kSchema = R"({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "SlashEngine pipeline",
  "description": "A frame's passes, named textures and compositor effects, named by an Environment3D's or a Camera3D's compositor. Clustered renderer only: the compatibility renderer draws no effects.",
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
        "adjustments": {"type": "boolean", "description": "Brightness, contrast, saturation and the color correction."},
        "subsurface": {"type": "boolean", "description": "Subsurface scattering."},
        "volumetric_fog": {"type": "boolean", "description": "Volumetric fog."},
        "sdfgi": {"type": "boolean", "description": "SDFGI."},
        "dof": {"type": "boolean", "description": "Depth of field, near and far."},
        "auto_exposure": {"type": "boolean", "description": "Auto exposure."},
        "taa": {"type": "boolean", "description": "TAA."},
        "decals": {"type": "boolean", "description": "Decals."},
        "fog": {"type": "boolean", "description": "Environment fog."},
        "mesh_blend": {"type": "boolean", "description": "Mesh blending."},
        "shadows": {"type": "boolean", "description": "Directional and positional shadows."},
        "sky": {"type": "boolean", "description": "Sky background rendering."},
        "probes": {"type": "boolean", "description": "Reflection probes."},
        "ray_tracing": {"type": "boolean", "description": "Ray-traced effects and path tracing."},
        "motion_blur": {"type": "boolean", "description": "Motion blur."},
        "scaling": {"type": "boolean", "description": "Render-scale upscaling and frame generation."}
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
      "description": "Compositor effects, drawn in this order within each point of the frame.",
      "items": {
        "type": "object",
        "additionalProperties": false,
        "required": ["name", "material"],
        "properties": {
          "name": {"type": "string", "minLength": 1, "description": "The effect's name, unique in the file."},
          "enabled": {"type": "boolean", "description": "Whether it draws. Default true."},
          "effect_callback_type": {"enum": ["pre_opaque", "post_opaque", "post_sky", "pre_transparent", "post_transparent", "post_upscale", "post_tonemap"], "description": "Where in the frame it draws: pre_opaque before the opaque meshes and sky, post_opaque after the opaque meshes and before the sky, post_sky after the sky, pre_transparent before the blended meshes, post_transparent after the blended meshes and before TAA, FSR2/FSR3 and post-processing, post_upscale at the clustered renderer's output size in linear HDR after temporal upscaling and before depth of field, motion blur, glow and tonemapping (with no depth or normals), post_tonemap at the clustered renderer's output size in LDR after tonemapping and before 2D canvas drawing and spatial upscaling (with no depth or normals). Default post_transparent."},
          "material": {"type": "string", "pattern": "\\.material\\.json$", "description": "Project path of a material with \"shader_type\": \"compositor\"."},
          "material_params": {"type": "object", "description": "Values of the material's params by name, over its defaults."},
          "inputs": {"type": "object", "additionalProperties": {"type": "string", "minLength": 1}, "description": "Maps material texture parameter names to declared pipeline texture names."},
          "outputs": {"type": "array", "minItems": 1, "maxItems": 4, "items": {"type": "string", "minLength": 1}, "description": "Output target names (\"screen\" or declared pipeline texture names). Defaults to [\"screen\"]."},
          "needs_normal_roughness": {"type": "boolean", "description": "Whether NORMAL_ROUGHNESS_TEXTURE reads the prepass's normals and roughness, which the frame then draws. Default false: it reads a normal facing the camera and a roughness of 1."},
          "code": {"type": "string", "description": "The name of a C++ callback the game's code registers with scene3d::add_compositor_code, run each frame before the effect draws to change it."}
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
    return a.size_space == b.size_space && std::abs(a.scale - b.scale) <= kScaleEpsilon;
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

std::vector<json::ValidationError> validate_pipeline(const json::Value& doc) {
    std::vector<json::ValidationError> errors = json::validate(doc, pipeline_schema());
    if (!errors.empty()) {
        return errors;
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
            if (has_w && has_h) {
                info.fixed = true;
                info.width = static_cast<std::uint32_t>(item.find("width")->as_int());
                info.height = static_cast<std::uint32_t>(item.find("height")->as_int());
            } else {
                info.size_space = parse_size_space(text(item, "size_space"));
                if (const json::Value* scale = item.find("scale"); scale != nullptr) {
                    info.scale = static_cast<float>(scale->as_double());
                }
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
        if (!item.find("material")->as_string().ends_with(".material.json")) {
            errors.push_back(
                {base + "/material", "a compositor effect's material is a .material.json file"});
        }
        if (const json::Value* point = item.find("effect_callback_type"); point != nullptr) {
            if (const auto named = effect_callback_named(point->as_string())) {
                callbacks[i] = *named;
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

Result<PipelineFile> parse_pipeline(const json::Value& doc) {
    if (const auto errors = validate_pipeline(doc); !errors.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          errors.front().path + ": " + errors.front().message);
    }
    PipelineFile out;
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
