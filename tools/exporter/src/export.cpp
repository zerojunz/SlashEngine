#include "slash/exporter/export.hpp"

#include "android.hpp"
#include "cross.hpp"
#include "ios.hpp"
#include "steps.hpp"

#include "slash/ai/config.hpp"
#include "slash/animation/animation.hpp"
#include "slash/animation/tree.hpp"
#include "slash/audio/audio.hpp"
#include "slash/canvas/gpu_particles.hpp"
#include "slash/canvas/material.hpp"
#include "slash/canvas/sprite_frames.hpp"
#include "slash/canvas/tilemap.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/log.hpp"
#include "slash/core/text.hpp"
#include "slash/exporter/android.hpp"
#include "slash/exporter/android_library.hpp"
#include "slash/exporter/data.hpp"
#include "slash/exporter/forms.hpp"
#include "slash/exporter/icons.hpp"
#include "slash/exporter/maven.hpp"
#include "slash/exporter/plugins.hpp"
#include "slash/exporter/presets.hpp"
#include "slash/exporter/sdk.hpp"
#include "slash/exporter/staging.hpp"
#include "slash/exporter/symbols.hpp"
#include "slash/exporter/template.hpp"
#include "slash/exporter/toolchains.hpp"
#include "slash/l10n/translation.hpp"
#include "slash/library/library.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/npc/abilities.hpp"
#include "slash/npc/npc.hpp"
#include "slash/npc/story.hpp"
#include "slash/physics2d/ragdoll.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/plugin/plugins.hpp"
#include "slash/procedural/texture.hpp"
#include "slash/render/ies.hpp"
#include "slash/render/image.hpp"
#include "slash/render/shader.hpp"
#include "slash/runtime/gameplay.hpp"
#include "slash/runtime/project.hpp"
#include "slash/scene3d/blend.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/gridmap.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/particle_collision.hpp"
#include "slash/scene3d/pipeline.hpp"
#include "slash/scene3d/recipe.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/splats.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/scene3d/terrain.hpp"
#include "slash/scene3d/voxel_gi.hpp"
#include "slash/shader_compiler/shader_compiler.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/aliases.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/damage.hpp"
#include "slash/world/face.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/foliage.hpp"
#include "slash/world/grains.hpp"
#include "slash/world/hair.hpp"
#include "slash/world/physics_material.hpp"
#include "slash/world/ragdoll.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/vfx.hpp"
#include "slash/world/water.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef SLASH_ENGINE_SOURCE_DIR
#define SLASH_ENGINE_SOURCE_DIR ""
#endif

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;
using detail::absolute_text;
using detail::display;
using detail::environment;
using detail::Failure;
using detail::find_on_path;
using detail::find_summary;
using detail::folder_bytes;
using detail::kTestTicks;
using detail::program_runs;
using detail::skipped_folder;
using detail::step;

constexpr std::string_view kMacosDeploymentTarget = "11.0";

constexpr std::string_view kMicrophoneEntitlements =
    R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>com.apple.security.device.audio-input</key>
    <true/>
</dict>
</plist>
)";

#if defined(__x86_64__) || defined(_M_X64)
constexpr std::string_view kHostArch = kLinuxX86_64;
#elif defined(__aarch64__) || defined(_M_ARM64)
constexpr std::string_view kHostArch = kLinuxArm64;
#else
constexpr std::string_view kHostArch = "";
#endif

bool host_builds(std::string_view platform) {
    if (platform == "web" || platform == "android") {
        return true;
    }
#if defined(__APPLE__)
    return platform == "macos" || platform == "ios" || platform == "windows" || platform == "linux";
#elif defined(_WIN32)
    return platform == "windows";
#elif defined(__linux__)
    return platform == "linux" || platform == "windows";
#else
    return false;
#endif
}

std::string host_name() {
#if defined(__APPLE__)
    return "macos";
#elif defined(_WIN32)
    return "windows";
#elif defined(__linux__)
    return "linux";
#else
    return "this system";
#endif
}

fs::path dependencies_dir() {
#ifdef _WIN32
    const std::string home = environment("USERPROFILE");
#else
    const std::string home = environment("HOME");
#endif
    return fs::path(home) / ".slash" / "cpm-cache";
}

bool is_engine_dir(const fs::path& path) {
    std::error_code error;
    return !path.empty() && fs::exists(path / "export" / "CMakeLists.txt", error);
}

std::optional<fs::path> find_emscripten_toolchain() {
    const fs::path relative = fs::path("cmake") / "Modules" / "Platform" / "Emscripten.cmake";
    std::vector<fs::path> roots;
    if (const std::string emscripten = environment("EMSCRIPTEN"); !emscripten.empty()) {
        roots.emplace_back(emscripten);
    }
    if (const std::string emsdk = environment("EMSDK"); !emsdk.empty()) {
        roots.push_back(fs::path(emsdk) / "upstream" / "emscripten");
    }
    std::error_code error;
    for (const fs::path& root : roots) {
        if (fs::exists(root / relative, error)) {
            return root / relative;
        }
    }
    return std::nullopt;
}

enum class DataFile : std::uint8_t {
    None,
    Scene,
    Prefab,
    SpriteFrames,
    Material,
    ProcessMaterial,
    Animation,
    AnimationGraph,
    TileSet,
    Heightmap,
    Texture,
    ProceduralTexture,
    FontSettings,
    Font,
    Theme,
    Sound,
    AudioStream,
    BusLayout,
    NavigationMesh,
    NavigationPolygon,
    NpcBrain,
    Quest,
    Dialogue,
    PhysicsMaterial,
    Ragdoll,
    Foliage,
    Groom,
    Vfx,
    Pipeline,
    Fluid,
    Grains,
    Water,
    Abilities,
    Damage,
    Face,
    MeshLibrary,
    StandardMaterial,
    Lightmap,
    LightmapTexels,
    VoxelLighting3D,
    Model,
    Buffer,
    Translation,
    Splats,
    Ies
};

DataFile data_file(std::string_view name) {
    if (name.ends_with(world::kPrefabSuffix)) {
        return DataFile::Prefab;
    }
    if (name.ends_with(world::kSceneSuffix)) {
        return DataFile::Scene;
    }
    if (name.ends_with(canvas::kSpriteFramesSuffix)) {
        return DataFile::SpriteFrames;
    }
    if (name.ends_with(canvas::kMaterialSuffix)) {
        return DataFile::Material;
    }
    if (world::has_suffix(name, canvas::kProcessMaterialSuffix)) {
        return DataFile::ProcessMaterial;
    }
    if (name.ends_with(animation::kAnimationSuffix)) {
        return DataFile::Animation;
    }
    if (name.ends_with(animation::kTreeSuffix)) {
        return DataFile::AnimationGraph;
    }
    if (name.ends_with(canvas::kTileSetSuffix)) {
        return DataFile::TileSet;
    }
    if (name.ends_with(scene3d::kHeightmapSuffix) || name.ends_with(scene3d::kParticleSdfSuffix)) {
        return DataFile::Heightmap;
    }
    if (name.ends_with(procedural::kTextureSuffix)) {
        return DataFile::ProceduralTexture;
    }
    if (render::is_image_path(name)) {
        return DataFile::Texture;
    }
    if (scene3d::is_model_path(name)) {
        return DataFile::Model;
    }
    if (name.ends_with(".bin") || name.ends_with(".mtl")) {
        return DataFile::Buffer;
    }
    if (name.ends_with(text::kFontSuffix)) {
        return DataFile::FontSettings;
    }
    if (name.ends_with(ui::kThemeSuffix)) {
        return DataFile::Theme;
    }
    if (name.ends_with(audio::kStreamSuffix)) {
        return DataFile::AudioStream;
    }
    if (name.ends_with(audio::kBusLayoutSuffix)) {
        return DataFile::BusLayout;
    }
    if (name.ends_with(navigation::kMeshSuffix)) {
        return DataFile::NavigationMesh;
    }
    if (world::has_suffix(name, navigation::kPolygonSuffix)) {
        return DataFile::NavigationPolygon;
    }
    if (name.ends_with(npc::kBrainSuffix)) {
        return DataFile::NpcBrain;
    }
    if (name.ends_with(npc::kQuestSuffix)) {
        return DataFile::Quest;
    }
    if (name.ends_with(npc::kDialogueSuffix)) {
        return DataFile::Dialogue;
    }
    if (world::is_physics_material_path(name)) {
        return DataFile::PhysicsMaterial;
    }
    if (world::is_ragdoll_path(name)) {
        return DataFile::Ragdoll;
    }
    if (world::is_foliage_path(name)) {
        return DataFile::Foliage;
    }
    if (world::is_groom_path(name)) {
        return DataFile::Groom;
    }
    if (world::is_vfx_path(name)) {
        return DataFile::Vfx;
    }
    if (scene3d::is_pipeline_path(name)) {
        return DataFile::Pipeline;
    }
    if (world::is_fluid_path(name)) {
        return DataFile::Fluid;
    }
    if (world::is_grains_path(name)) {
        return DataFile::Grains;
    }
    if (world::is_water_path(name)) {
        return DataFile::Water;
    }
    if (name.ends_with(npc::kAbilitiesSuffix)) {
        return DataFile::Abilities;
    }
    if (world::is_damage_path(name)) {
        return DataFile::Damage;
    }
    if (world::is_face_path(name)) {
        return DataFile::Face;
    }
    if (world::has_suffix(name, scene3d::kMeshLibrarySuffix)) {
        return DataFile::MeshLibrary;
    }
    if (name.ends_with(scene3d::kStandardMaterialSuffix)) {
        return DataFile::StandardMaterial;
    }
    if (name.ends_with(scene3d::kLightmapSuffix)) {
        return DataFile::Lightmap;
    }
    if (world::has_suffix(name, scene3d::kVoxelGISuffix)) {
        return DataFile::VoxelLighting3D;
    }
    if (name.ends_with(scene3d::kSplatSuffix)) {
        return DataFile::Splats;
    }
    if (name.ends_with(scene3d::kIesSuffix)) {
        return DataFile::Ies;
    }
    if (name.ends_with(".hdr")) {
        return DataFile::LightmapTexels;
    }
    if (audio::is_sound_path(name)) {
        return DataFile::Sound;
    }
    if (text::is_font_path(name)) {
        return DataFile::Font;
    }
    if (name.ends_with(".po") || name.ends_with(".mo")) {
        return DataFile::Translation;
    }
    return DataFile::None;
}

std::vector<json::ValidationError> check_translation_file(std::string_view file,
                                                          std::string_view text) {
    auto read = l10n::read_translation_file(file, text);
    if (!read) {
        return {{"", read.error().message}};
    }
    std::vector<json::ValidationError> errors;
    for (const l10n::TranslationFile::Problem& problem : read.value().problems) {
        errors.push_back({"", problem.line > 0
                                  ? "line " + std::to_string(problem.line) + ": " + problem.message
                                  : problem.message});
    }
    return errors;
}

std::vector<json::ValidationError> check_data_file(DataFile kind, std::string_view file,
                                                   std::string_view text,
                                                   const world::ComponentRegistry& components,
                                                   const world::FileReader& reader) {
    if (kind == DataFile::Heightmap) {
        if (auto heights = render::decode_gray16(text); !heights) {
            return {{"", heights.error().message}};
        }
        return {};
    }
    if (kind == DataFile::Splats) {
        if (auto splats = render::read_splat_ply(text); !splats) {
            return {{"", splats.error().message}};
        }
        return {};
    }
    if (kind == DataFile::Ies) {
        if (auto profile = render::parse_ies(text); !profile) {
            return {{"", profile.error().message}};
        }
        return {};
    }
    if (kind == DataFile::LightmapTexels) {
        if (auto texels = render::decode_hdr(text); !texels) {
            return {{"", texels.error().message}};
        }
        return {};
    }
    if (kind == DataFile::Texture) {
        if (auto image = render::decode_image(text); !image) {
            return {{"", image.error().message}};
        }
        return {};
    }
    if (kind == DataFile::Font) {
        if (auto font = text::check_font_data(text); !font) {
            return {{"", font.error().message}};
        }
        return {};
    }
    if (kind == DataFile::Sound) {
        if (auto sound = audio::decode_sound(text, file); !sound) {
            return {{"", sound.error().message}};
        }
        return {};
    }
    if (kind == DataFile::Model) {
        return scene3d::check_model(text, file, reader);
    }
    if (kind == DataFile::Buffer) {
        return {};
    }
    if (kind == DataFile::Translation) {
        return check_translation_file(file, text);
    }
    if (kind == DataFile::StandardMaterial) {
        return scene3d::check_standard_material(text, reader);
    }
    auto parsed = json::parse(text);
    if (!parsed) {
        return {{"", parsed.error().message}};
    }
    std::vector<json::ValidationError> errors;
    switch (kind) {
    case DataFile::SpriteFrames:
        return canvas::validate_sprite_frames(parsed.value());
    case DataFile::Material:
        errors = canvas::validate_material(parsed.value());
        if (errors.empty()) {
            errors = canvas::check_material_shader(parsed.value(), reader);
        }
        return errors;
    case DataFile::ProcessMaterial:
        return canvas::validate_process_material(parsed.value());
    case DataFile::Animation:
        return animation::validate_animation_library(parsed.value(), &components);
    case DataFile::AnimationGraph:
        return animation::validate_tree(parsed.value());
    case DataFile::TileSet:
        return canvas::validate_tileset(parsed.value());
    case DataFile::ProceduralTexture:
        return procedural::validate_texture(parsed.value());
    case DataFile::FontSettings:
        return text::validate_font(parsed.value());
    case DataFile::Theme:
        return ui::validate_theme(parsed.value());
    case DataFile::AudioStream:
        return audio::validate_stream_file(parsed.value());
    case DataFile::BusLayout:
        return audio::validate_bus_layout(parsed.value());
    case DataFile::NavigationMesh:
        return navigation::validate_mesh(parsed.value());
    case DataFile::NavigationPolygon:
        return navigation::validate_polygon(parsed.value());
    case DataFile::NpcBrain:
        return npc::validate_brain(parsed.value(), reader);
    case DataFile::Quest:
        return npc::validate_quest(parsed.value());
    case DataFile::Dialogue:
        return npc::validate_dialogue(parsed.value());
    case DataFile::PhysicsMaterial:
        return json::validate(parsed.value(), world::physics_material_schema());
    case DataFile::Ragdoll:
        errors = json::validate(parsed.value(), world::ragdoll_schema());
        if (auto profile = world::parse_ragdoll(parsed.value()); errors.empty() && !profile) {
            errors.push_back({"", profile.error().message});
        }
        return errors;
    case DataFile::Foliage:
        return world::validate_foliage(parsed.value());
    case DataFile::Groom:
        return world::validate_groom(parsed.value());
    case DataFile::Vfx:
        return world::validate_vfx(parsed.value());
    case DataFile::Pipeline:
        return scene3d::validate_pipeline(parsed.value());
    case DataFile::Fluid:
        return world::validate_fluid(parsed.value());
    case DataFile::Grains:
        return world::validate_grains(parsed.value());
    case DataFile::Water:
        return world::validate_water(parsed.value());
    case DataFile::Abilities:
        return npc::validate_abilities(parsed.value());
    case DataFile::Damage:
        errors = world::validate_damage(parsed.value());
        if (errors.empty()) {
            auto resolved = world::resolve_damage(parsed.value(), reader);
            if (!resolved) {
                errors.push_back({"", resolved.error().message});
            } else if (auto profile = world::parse_damage(resolved.value()); !profile) {
                errors.push_back({"", profile.error().message});
            }
        }
        return errors;
    case DataFile::Face:
        errors = world::validate_face(parsed.value());
        if (auto face = world::parse_face(parsed.value(), reader); errors.empty() && !face) {
            errors.push_back({"", face.error().message});
        }
        return errors;
    case DataFile::MeshLibrary:
        return scene3d::validate_mesh_library(parsed.value());
    case DataFile::Lightmap:
        return scene3d::validate_lightmap(parsed.value());
    case DataFile::VoxelLighting3D:
        return scene3d::validate_voxel_gi(parsed.value());
    case DataFile::Prefab:
        errors = world::validate_prefab(components, parsed.value(), reader);
        break;
    default:
        errors = world::validate_scene(components, parsed.value(), reader);
        break;
    }
    if (errors.empty()) {
        errors = canvas::check_tile_layers(parsed.value(), reader);
    }
    if (errors.empty()) {
        errors = animation::check_players(parsed.value(), reader);
    }
    if (errors.empty()) {
        errors = animation::check_trees(parsed.value(), reader);
    }
    if (errors.empty() && kind == DataFile::Scene) {
        errors = ui::check_scene(components, parsed.value(), reader);
    }
    if (errors.empty() && kind == DataFile::Scene) {
        errors = canvas::check_sub_emitters(components, parsed.value(), reader);
    }
    if (errors.empty() && kind == DataFile::Scene) {
        errors = scene3d::check_meshes(components, parsed.value(), reader);
    }
    if (errors.empty() && kind == DataFile::Scene) {
        errors = physics2d::check_ragdolls(components, parsed.value(), reader);
    }
    if (errors.empty()) {
        errors = navigation::check_scene(parsed.value(), reader);
    }
    if (errors.empty()) {
        errors = npc::check_scene(parsed.value(), reader);
    }
    return errors;
}

canvas::ShaderTargets shader_targets(std::string_view platform) {
    if (platform == "macos" || platform == "ios") {
        return {.spirv = false, .msl = true, .glsl = false, .wgsl = false, .hlsl = false};
    }
    if (platform == "web") {
        return {.spirv = false, .msl = false, .glsl = true, .wgsl = true, .hlsl = false};
    }
    return {
        .spirv = true, .msl = false, .glsl = true, .wgsl = false, .hlsl = platform == "windows"};
}

std::optional<std::string> with_compiled_shader(std::string_view text,
                                                const world::FileReader& reader,
                                                std::string_view target) {
    auto doc = json::parse(text);
    if (!doc) {
        return std::nullopt;
    }
    auto material = canvas::parse_material(doc.value());
    if (!material || material.value().shader.empty()) {
        return std::nullopt;
    }
    auto compiled = canvas::compile_material_shader(material.value(), reader);
    if (!compiled || !compiled.value()) {
        return std::nullopt;
    }
    doc.value()["compiled"] =
        canvas::compiled_shader_json(*compiled.value(), shader_targets(target));
    return json::write(doc.value());
}

struct Stripped {
    std::int64_t files = 0;
    std::int64_t bytes = 0;
};

bool server_strips(DataFile kind) {
    switch (kind) {
    case DataFile::Texture:
    case DataFile::Lightmap:
    case DataFile::LightmapTexels:
    case DataFile::VoxelLighting3D:
    case DataFile::Splats:
    case DataFile::Ies:
        return true;
    default:
        return false;
    }
}

struct FormCounts {
    std::int64_t made = 0;
    std::int64_t cached = 0;
    std::int64_t as_is = 0;
};

Result<bool> stage_texture_forms(std::string_view file, std::string_view bytes,
                                 const runtime::TextureImport& import, std::string_view platform,
                                 const fs::path& data, const std::string& library_dir,
                                 const std::optional<TextureFormOptions>& form_options,
                                 FormCounts& counts) {
    const std::vector<render::TextureFormat> formats =
        shipped_formats(import.mode_for(file), platform);
    if (formats.empty()) {
        return false;
    }
    auto image = render::decode_image(bytes);
    if (!image) {
        return image.error();
    }
    for (const render::TextureFormat format : formats) {
        if (std::string problem = form_problem(image.value(), format); !problem.empty()) {
            log::warn("texture ships as it is", {{"file", file}, {"reason", problem}});
            ++counts.as_is;
            return false;
        }
    }
    for (const render::TextureFormat format : formats) {
        auto form = texture_form(bytes, image.value(), format, library_dir, form_options);
        if (!form) {
            return form.error();
        }
        ++(form.value().cached ? counts.cached : counts.made);
        const std::string path = (data / render::texture_form_path(file, format)).string();
        if (auto written = platform::write_file(path, form.value().ktx2); !written) {
            return written.error();
        }
    }
    return true;
}

}

namespace detail {

std::set<std::string, std::less<>> exact_textures(const fs::path& project_dir) {
    std::set<std::string, std::less<>> maps;
    std::function<void(const json::Value&)> walk = [&](const json::Value& value) {
        if (value.is_array()) {
            for (const json::Value& item : value.as_array()) {
                walk(item);
            }
            return;
        }
        if (!value.is_object()) {
            return;
        }
        for (const auto& [key, item] : value.as_object()) {
            if (key == "Terrain3D" && item.is_object()) {
                for (const std::string_view map : {"splatmap", "colormap"}) {
                    if (const json::Value* path = item.find(map);
                        path != nullptr && path->is_string() && !path->as_string().empty()) {
                        maps.insert(path->as_string());
                    }
                }
            }
            if (key == "ParticleFlowField3D" && item.is_object()) {
                if (const json::Value* path = item.find("texture");
                    path != nullptr && path->is_string() && !path->as_string().empty()) {
                    maps.insert(path->as_string());
                }
            }
            walk(item);
        }
    };
    std::error_code error;
    auto it = fs::recursive_directory_iterator(project_dir, error);
    for (; !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        const fs::directory_entry& entry = *it;
        if (entry.is_directory(error)) {
            if (skipped_folder(entry.path().filename())) {
                it.disable_recursion_pending();
            }
            continue;
        }
        const DataFile kind = data_file(entry.path().filename().string());
        if (kind != DataFile::Scene && kind != DataFile::Prefab) {
            continue;
        }
        auto text = platform::read_file(entry.path().string());
        if (auto document = text ? json::parse(text.value()) : Result<json::Value>(text.error())) {
            walk(document.value());
        }
    }
    return maps;
}

std::map<std::string, TextureFormOptions, std::less<>> texture_roles(const fs::path& project_dir) {
    enum class Role : std::uint8_t { Srgb, Normal, Linear, Conflict };
    std::map<std::string, Role, std::less<>> seen;
    const auto mark = [&](const std::string& path, Role role) {
        if (path.empty()) {
            return;
        }
        if (const auto it = seen.find(path); it != seen.end()) {
            if (it->second != role) {
                it->second = Role::Conflict;
            }
            return;
        }
        seen.emplace(path, role);
    };
    const auto mark_field = [&](const json::Value& object, std::string_view field, Role role) {
        if (const json::Value* path = object.find(field);
            path != nullptr && path->is_string() && !path->as_string().empty()) {
            mark(path->as_string(), role);
        }
    };
    std::function<void(const json::Value&)> walk = [&](const json::Value& value) {
        if (value.is_array()) {
            for (const json::Value& item : value.as_array()) {
                walk(item);
            }
            return;
        }
        if (!value.is_object()) {
            return;
        }
        for (const auto& [key, item] : value.as_object()) {
            if (key == "Surface3D" && item.is_object()) {
                mark_field(item, "albedo_texture", Role::Srgb);
                mark_field(item, "emission_texture", Role::Srgb);
                mark_field(item, "normal_texture", Role::Normal);
                mark_field(item, "metallic_texture", Role::Linear);
                mark_field(item, "roughness_texture", Role::Linear);
            } else if (key == "Terrain3D" && item.is_object()) {
                if (const json::Value* textures = item.find("textures");
                    textures != nullptr && textures->is_array()) {
                    for (const json::Value& layer : textures->as_array()) {
                        if (!layer.is_object()) {
                            continue;
                        }
                        mark_field(layer, "albedo_bump", Role::Srgb);
                        mark_field(layer, "normal_roughness", Role::Normal);
                    }
                }
            } else if ((key == "Sprite2D" || key == "TextureRect" || key == "NinePatchRect" ||
                        key == "Button" || key == "TouchScreenButton") &&
                       item.is_object()) {
                mark_field(item, "texture", Role::Linear);
            }
            walk(item);
        }
    };
    std::error_code error;
    auto it = fs::recursive_directory_iterator(project_dir, error);
    for (; !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        const fs::directory_entry& entry = *it;
        if (entry.is_directory(error)) {
            if (skipped_folder(entry.path().filename())) {
                it.disable_recursion_pending();
            }
            continue;
        }
        const DataFile kind = data_file(entry.path().filename().string());
        if (kind != DataFile::Scene && kind != DataFile::Prefab) {
            continue;
        }
        auto text = platform::read_file(entry.path().string());
        if (auto document = text ? json::parse(text.value()) : Result<json::Value>(text.error())) {
            walk(document.value());
        }
    }
    std::map<std::string, TextureFormOptions, std::less<>> out;
    for (const auto& [path, role] : seen) {
        switch (role) {
        case Role::Srgb:
            out.emplace(path, TextureFormOptions{.srgb = true, .mip_mode = render::MipMode::Srgb});
            break;
        case Role::Normal:
            out.emplace(path,
                        TextureFormOptions{.srgb = false, .mip_mode = render::MipMode::Normal});
            break;
        case Role::Linear:
        case Role::Conflict:
            out.emplace(path,
                        TextureFormOptions{.srgb = false, .mip_mode = render::MipMode::Linear});
            break;
        }
    }
    return out;
}

std::vector<std::string> parse_install_names(std::string_view otool_output) {
    std::vector<std::string> names;
    std::size_t start = 0;
    while (start < otool_output.size()) {
        const std::size_t end = otool_output.find('\n', start);
        std::string_view line = end == std::string_view::npos
                                    ? otool_output.substr(start)
                                    : otool_output.substr(start, end - start);
        while (!line.empty() &&
               (line.front() == ' ' || line.front() == '\t' || line.front() == '\r')) {
            line.remove_prefix(1);
        }
        while (!line.empty() &&
               (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) {
            line.remove_suffix(1);
        }
        if (!line.empty() && !line.ends_with(':') &&
            std::ranges::find(names, line) == names.end()) {
            names.emplace_back(line);
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return names;
}

std::optional<fs::path> framework_binary(const fs::path& entry) {
    std::error_code error;
    if (entry.extension() == ".dylib") {
        if (fs::is_regular_file(entry, error)) {
            return entry;
        }
        return std::nullopt;
    }
    if (entry.extension() == ".framework" && fs::is_directory(entry, error)) {
        const fs::path name = entry.stem();
        for (const fs::path& candidate : {entry / name, entry / "Versions" / "Current" / name}) {
            error.clear();
            if (fs::is_regular_file(candidate, error)) {
                return candidate;
            }
        }
    }
    return std::nullopt;
}

InstallNameTarget install_name_for(const fs::path& binary, const fs::path& frameworks) {
    if (binary.extension() != ".dylib") {
        std::error_code error;
        const fs::path resolved_frameworks = fs::canonical(frameworks, error);
        if (!error) {
            const fs::path resolved_binary = fs::canonical(binary, error);
            if (!error) {
                const fs::path relative = resolved_binary.lexically_relative(resolved_frameworks);
                if (!relative.empty() && *relative.begin() != "..") {
                    return {resolved_binary, "@rpath/" + display(relative)};
                }
            }
        }
        const fs::path relative =
            binary.lexically_normal().lexically_relative(frameworks.lexically_normal());
        if (!relative.empty() && *relative.begin() != "..") {
            return {binary, "@rpath/" + display(relative)};
        }
    }
    return {binary, "@rpath/" + binary.filename().string()};
}

bool fix_install_names(const fs::path& frameworks, const fs::path& executable,
                       const platform::ProcessOptions& process, Failure& failure) {
    std::error_code error;
    if (!fs::is_directory(frameworks, error)) {
        return true;
    }
    platform::ProcessOptions quiet = process;
    quiet.tail_lines = 1000;
    quiet.max_line_length = 0;
    error.clear();
    for (const fs::directory_entry& entry : fs::directory_iterator(frameworks, error)) {
        const std::optional<fs::path> found = detail::framework_binary(entry.path());
        if (!found) {
            continue;
        }
        const InstallNameTarget target = detail::install_name_for(*found, frameworks);
        auto shown = platform::run_process({"otool", "-D", target.file.string()}, quiet);
        if (!shown || shown.value().exit_code != 0) {
            failure = {"sign", "otool could not read " + display(target.file), {}};
            return false;
        }
        std::vector<std::string> to_change;
        for (const std::string& name : detail::parse_install_names(shown.value().tail)) {
            if (!name.starts_with("@rpath/")) {
                to_change.push_back(name);
            }
        }
        if (to_change.empty()) {
            continue;
        }
        if (!step("sign", {"install_name_tool", "-id", target.install_name, target.file.string()},
                  process, failure)) {
            return false;
        }
        for (const std::string& name : to_change) {
            if (!step("sign",
                      {"install_name_tool", "-change", name, target.install_name,
                       executable.string()},
                      process, failure)) {
                return false;
            }
        }
    }
    return true;
}

}

namespace {

std::optional<std::string> with_quality(std::string_view text, const std::string& tier,
                                        const world::FileReader& reader,
                                        std::set<std::string, std::less<>>& tiers,
                                        std::vector<json::ValidationError>& errors) {
    auto doc = json::parse(text);
    if (!doc) {
        return std::nullopt;
    }
    const std::vector<std::string> names = scene3d::recipe_forms(doc.value(), scene3d::kQuality);
    tiers.insert(names.begin(), names.end());
    if (std::ranges::find(names, tier) == names.end()) {
        return std::nullopt;
    }
    auto applied = scene3d::recipe_form(doc.value(), scene3d::kQuality, tier);
    if (!applied) {
        errors.push_back({"", applied.error().message});
        return std::nullopt;
    }
    const auto load = [&reader](std::string_view path) -> Result<scene3d::Model> {
        auto bytes = reader(asset::file_of(path));
        if (!bytes) {
            return bytes.error();
        }
        return scene3d::load_model(bytes.value(), path, reader);
    };
    for (const json::ValidationError& error :
         scene3d::validate_model_recipe(applied.value(), load, reader)) {
        errors.push_back({"/quality/" + json::pointer_escape(tier),
                          "as the export's tier makes it: " +
                              (error.path.empty() ? "" : error.path + ": ") + error.message});
    }
    return json::write(applied.value(), json::Style::Pretty) + "\n";
}

json::Array file_errors(std::string_view file, const std::vector<json::ValidationError>& errors) {
    json::Array items;
    for (const json::ValidationError& problem : errors) {
        json::Value item;
        item["file"] = std::string(file);
        item["path"] = problem.path;
        item["message"] = problem.message;
        items.push_back(std::move(item));
    }
    return items;
}

Failure validation_failure(json::Array problems) {
    Failure failure{"validate",
                    std::to_string(problems.size()) + " problem" +
                        (problems.size() == 1 ? "" : "s") + " in the project",
                    {}};
    failure.details["errors"] = std::move(problems);
    return failure;
}

bool stage_data(const fs::path& project_dir, const runtime::Project& project, const fs::path& data,
                std::string_view target, const Preset& preset, const std::string& library_dir,
                Stripped& stripped, Failure& failure) {
    std::error_code error;
    const bool incremental = fs::is_regular_file(data / ".stage-manifest.json", error) && !error;
    error.clear();
    if (!incremental) {
        fs::remove_all(data, error);
        error.clear();
    }
    fs::create_directories(data, error);
    if (error) {
        failure = {"stage", "could not create " + display(data) + ": " + error.message(), {}};
        return false;
    }
    fs::copy_file(project_dir / runtime::kProjectFile, data / runtime::kProjectFile,
                  fs::copy_options::overwrite_existing, error);
    if (error) {
        failure = {"stage", "could not copy project.json: " + error.message(), {}};
        return false;
    }

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    (void)runtime::add_gameplay_types(components, project_dir.string(), project, false);
    plugin::Plugins plugins(components);
    std::vector<PluginProblem> unchecked;
    const std::vector<std::string> checked = plugins_to_check(project_dir, project, unchecked);
    for (const PluginProblem& skipped : unchecked) {
        log::info("a plugin's components are not checked",
                  {{"file", skipped.file}, {"reason", skipped.message}});
    }
    std::vector<std::pair<std::string, std::string>> plugin_errors;
    for (auto& [file, message] : plugins.load_project(project_dir.string(), checked)) {
        plugin_errors.emplace_back(file, std::move(message));
    }
    const scene3d::BlendOptions blend_options{.project_root = project_dir.string(),
                                              .run_blender = true,
                                              .why_not = {},
                                              .blender = {},
                                              .timeout_seconds = 600};
    const world::FileReader reader =
        scene3d::with_blender(runtime::folder_reader(project_dir.string()), blend_options);
    json::Array problems;
    for (auto& [file, message] : plugin_errors) {
        json::Value item;
        item["file"] = file;
        item["path"] = "";
        item["message"] = "the plugin did not load on this machine: " + message;
        problems.push_back(std::move(item));
    }
    bool found_main = false;
    FormCounts forms;
    const std::set<std::string, std::less<>> raw_textures = detail::exact_textures(project_dir);
    const std::map<std::string, TextureFormOptions, std::less<>> roles =
        detail::texture_roles(project_dir);
    std::set<std::string, std::less<>> quality_tiers;
    bool quality_used = false;
    struct StandardRecipe {
        std::string file;
        bool is_character = false;
        json::Value doc;
        world::CharacterFace face;
    };
    std::vector<StandardRecipe> standard_recipes;
    std::vector<std::string> passthrough_files;
    auto it = fs::recursive_directory_iterator(project_dir, error);
    for (; !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        const fs::directory_entry& entry = *it;
        if (entry.is_directory(error)) {
            if (skipped_folder(entry.path().filename())) {
                it.disable_recursion_pending();
            }
            continue;
        }
        const fs::path relative = entry.path().lexically_relative(project_dir);
        const std::string file = relative.generic_string();
        DataFile kind = data_file(entry.path().filename().string());
        if (kind == DataFile::None &&
            std::ranges::find(project.internationalization.translations, file) !=
                project.internationalization.translations.end()) {
            kind = DataFile::Translation;
        }
        if (kind == DataFile::None) {
            continue;
        }
        found_main = found_main || file == project.main_scene;
        auto text = platform::read_file(entry.path().string());
        const bool blend = kind == DataFile::Model && scene3d::converts_with_blender(file);
        if (blend && text) {
            text = scene3d::convert_blend(file, text.value(), blend_options);
        }
        std::vector<json::ValidationError> errors =
            text ? check_data_file(kind, file, text.value(), components, reader)
                 : std::vector<json::ValidationError>{{"", text.error().message}};
        std::optional<std::string> tiered;
        if (kind == DataFile::Model && errors.empty() && !preset.model_quality.empty() &&
            file.ends_with(scene3d::kModelRecipeSuffix)) {
            tiered =
                with_quality(text.value(), preset.model_quality, reader, quality_tiers, errors);
            quality_used = quality_used || tiered.has_value();
        }
        if (errors.empty() && text &&
            (kind == DataFile::Face ||
             (kind == DataFile::Model && world::is_character_path(file)))) {
            if (auto parsed = json::parse(text.value()); parsed) {
                if (kind == DataFile::Face) {
                    if (auto face = world::parse_face(parsed.value(), reader);
                        face && face.value().head == "standard") {
                        standard_recipes.push_back({.file = file,
                                                    .is_character = false,
                                                    .doc = std::move(parsed).value(),
                                                    .face = std::move(face).value()});
                    }
                } else {
                    if (auto recipe = world::parse_character(parsed.value(), reader);
                        recipe && recipe.value().face.head == "standard") {
                        standard_recipes.push_back({.file = file,
                                                    .is_character = true,
                                                    .doc = std::move(parsed).value(),
                                                    .face = std::move(recipe.value().face)});
                    }
                }
            }
        }
        for (json::Value& item : file_errors(file, errors)) {
            problems.push_back(std::move(item));
        }
        if (preset.dedicated_server && server_strips(kind)) {
            ++stripped.files;
            stripped.bytes += text ? static_cast<std::int64_t>(text.value().size()) : 0;
            continue;
        }
        fs::create_directories((data / relative).parent_path(), error);
        std::optional<std::string> compiled = std::move(tiered);
        if (kind == DataFile::Material && errors.empty()) {
            compiled = with_compiled_shader(text.value(), reader, target);
        }
        if (blend && text) {
            compiled = std::move(text.value());
        }
        if (compiled) {
            if (auto written = platform::write_file((data / relative).string(), *compiled);
                !written) {
                failure = {"stage", "could not write " + file + ": " + written.error().message, {}};
                return false;
            }
            continue;
        }
        if (kind == DataFile::Texture && errors.empty() && !raw_textures.contains(file)) {
            const auto role_it = roles.find(file);
            const std::optional<TextureFormOptions> form_options =
                role_it != roles.end() ? std::optional<TextureFormOptions>(role_it->second)
                                       : std::nullopt;
            auto staged = stage_texture_forms(file, text.value(), project.texture_import, target,
                                              data, library_dir, form_options, forms);
            if (!staged) {
                failure = {
                    "stage", "could not make " + file + "'s forms: " + staged.error().message, {}};
                return false;
            }
            if (staged.value()) {
                continue;
            }
        }
        passthrough_files.push_back(file);
    }
    if (error) {
        failure = {"stage", "could not list the project folder: " + error.message(), {}};
        return false;
    }
    if (!passthrough_files.empty()) {
        jobs::Pool stage_pool(4);
        const auto staged =
            stage_files_incremental(project_dir, data, passthrough_files, &stage_pool);
        if (!staged) {
            failure = {"stage", "could not stage project assets: " + staged.error().message, {}};
            return false;
        }
    }
    if (forms.made + forms.cached + forms.as_is > 0) {
        log::info("texture forms",
                  {{"made", forms.made}, {"cached", forms.cached}, {"as_is", forms.as_is}});
    }
    if (const fs::path providers = project_dir / ai::kConfigFile; fs::exists(providers, error)) {
        auto text = platform::read_file(providers.string());
        auto document = text ? json::parse(text.value()) : Result<json::Value>(text.error());
        const std::vector<json::ValidationError> errors =
            document ? ai::check_config(document.value())
                     : std::vector<json::ValidationError>{{"", document.error().message}};
        for (json::Value& item : file_errors(ai::kConfigFile, errors)) {
            problems.push_back(std::move(item));
        }
        if (errors.empty()) {
            document.value().as_object().erase("replay");
            if (auto written = platform::write_file((data / ai::kConfigFile).string(),
                                                    json::write(document.value()));
                !written) {
                failure = {
                    "stage", "could not write providers.json: " + written.error().message, {}};
                return false;
            }
        }
    }
    std::vector<PluginProblem> plugin_problems;
    for (const ShippedPlugin& shipped : plan_plugins(project_dir, project, preset.platform,
                                                     sdk_archs(preset).front(), plugin_problems)) {
        std::vector<std::string> files{shipped.file};
        if (!shipped.linked() && (preset.platform == "windows" || preset.platform == "linux")) {
            files.push_back(shipped.library_path);
        }
        for (const std::string& file : files) {
            fs::create_directories((data / file).parent_path(), error);
            fs::copy_file(project_dir / file, data / file, fs::copy_options::overwrite_existing,
                          error);
            if (error) {
                failure = {"stage", "could not copy " + file + ": " + error.message(), {}};
                return false;
            }
        }
    }
    for (PluginProblem& problem : plugin_problems) {
        json::Value item;
        item["file"] = std::move(problem.file);
        item["path"] = std::move(problem.path);
        item["message"] = std::move(problem.message);
        problems.push_back(std::move(item));
    }
    if (!preset.model_quality.empty() && !quality_used) {
        json::Value item;
        item["file"] = std::string(kPresetsFile);
        item["path"] = "/presets/" + json::pointer_escape(preset.name) + "/model_quality";
        std::string message =
            "no model recipe has the quality tier \"" + preset.model_quality + "\"";
        const std::vector<std::string> known(quality_tiers.begin(), quality_tiers.end());
        if (const std::string_view near = closest_match(preset.model_quality, known);
            !near.empty()) {
            message += " (did you mean \"" + std::string(near) + "\"?)";
        }
        item["message"] = std::move(message);
        problems.push_back(std::move(item));
    }
    if (!found_main) {
        json::Value item;
        item["file"] = std::string(runtime::kProjectFile);
        item["path"] = "/main_scene";
        item["message"] = "the main scene \"" + project.main_scene + "\" does not exist";
        problems.push_back(std::move(item));
    }
    if (!standard_recipes.empty() && !preset.dedicated_server) {
        const bool any_needs_bake = std::ranges::any_of(
            standard_recipes, [](const StandardRecipe& rec) { return rec.face.baked.empty(); });
        const bool stand_in = platform::environment_variable("SLASH_FACE_DATA") == "stand_in";
        const std::vector<DataPackage>& pkgs = data_packages();
        const DataPackage* ict_pkg = nullptr;
        const DataPackage* mhr_pkg = nullptr;
        for (const DataPackage& pkg : pkgs) {
            if (pkg.download.name == "ict-facekit-light") {
                ict_pkg = &pkg;
            } else if (pkg.download.name == "momentum-human-rig") {
                mhr_pkg = &pkg;
            }
        }
        const fs::path data_root = data_dir();
        const std::optional<fs::path> ict_dir =
            ict_pkg != nullptr ? installed_data(*ict_pkg, data_root) : std::nullopt;
        const std::optional<fs::path> mhr_dir =
            mhr_pkg != nullptr ? installed_data(*mhr_pkg, data_root) : std::nullopt;
        const bool have_real_data = ict_dir.has_value() && mhr_dir.has_value();

        if (any_needs_bake && !stand_in && !have_real_data) {
            const StandardRecipe& first = *std::ranges::find_if(
                standard_recipes, [](const StandardRecipe& r) { return r.face.baked.empty(); });
            json::Value item;
            item["file"] = first.file;
            item["path"] = first.is_character ? "/face" : "/head";
            item["message"] =
                "standard head export needs face data; install it with slash-cli data install face";
            problems.push_back(std::move(item));
        } else {
            if (any_needs_bake) {
                auto base = stand_in ? scene3d::face_base(true) : installed_face_base_source()();
                if (!base) {
                    json::Value item;
                    item["file"] = standard_recipes.front().file;
                    item["path"] = standard_recipes.front().is_character ? "/face" : "/head";
                    item["message"] = base.error().message;
                    problems.push_back(std::move(item));
                } else {
                    const scene3d::ModelReader model_read = [&reader](std::string_view p) {
                        return reader(p);
                    };
                    for (const StandardRecipe& rec : standard_recipes) {
                        if (!rec.face.baked.empty()) {
                            continue;
                        }
                        auto built =
                            scene3d::build_standard_head(*base.value(), rec.face, model_read);
                        if (!built) {
                            json::Value item;
                            item["file"] = rec.file;
                            item["path"] = rec.is_character ? "/face" : "/head";
                            item["message"] = built.error().message;
                            problems.push_back(std::move(item));
                            continue;
                        }
                        const std::string baked_rel = scene3d::baked_head_path(rec.file);
                        const scene3d::Model exportable =
                            scene3d::exportable_head_model(built.value());
                        auto glb = scene3d::write_glb(exportable, baked_rel, model_read);
                        if (!glb) {
                            failure = {"stage",
                                       "could not bake head for " + rec.file + ": " +
                                           glb.error().message,
                                       {}};
                            return false;
                        }
                        const fs::path baked_dst = data / baked_rel;
                        fs::create_directories(baked_dst.parent_path(), error);
                        if (auto written = platform::write_file(baked_dst.string(), glb.value());
                            !written) {
                            failure = {"stage",
                                       "could not write " + baked_rel + ": " +
                                           written.error().message,
                                       {}};
                            return false;
                        }
                        auto strip_baked_face = [&](json::Value& face_obj, bool inline_face) {
                            if (!face_obj.is_object()) {
                                face_obj = json::Object{};
                            }
                            auto& obj = face_obj.as_object();
                            for (const std::string_view drop :
                                 {"from", "extends", "blend", "identity", "regions", "drags",
                                  "sculpt", "shape_space", "controls", "carves", "style",
                                  "eye_size", "eye_spacing", "nose", "ears"}) {
                                obj.erase(std::string(drop));
                            }
                            if (inline_face) {
                                obj.erase("format");
                            }
                            face_obj["head"] = "standard";
                            face_obj["baked"] = baked_rel;
                        };
                        std::function<json::Value(const json::Value&, int)> resolve_face_doc =
                            [&](const json::Value& doc, int depth) -> json::Value {
                            if (!doc.is_object() || depth > 8) {
                                return doc;
                            }
                            std::string parent_path;
                            if (const json::Value* ext = doc.find("extends");
                                ext != nullptr && ext->is_string()) {
                                parent_path = ext->as_string();
                            } else if (const json::Value* frm = doc.find("from");
                                       frm != nullptr && frm->is_string()) {
                                parent_path = frm->as_string();
                            }
                            if (parent_path.empty()) {
                                return doc;
                            }
                            auto parent_text = reader(parent_path);
                            if (!parent_text) {
                                return doc;
                            }
                            auto parent_parsed = json::parse(parent_text.value());
                            if (!parent_parsed || !parent_parsed.value().is_object()) {
                                return doc;
                            }
                            json::Value merged = resolve_face_doc(parent_parsed.value(), depth + 1);
                            if (!merged.is_object()) {
                                return doc;
                            }
                            for (const auto& [k, v] : doc.as_object()) {
                                if (k == "extends" || k == "from") {
                                    continue;
                                }
                                merged[k] = v;
                            }
                            return merged;
                        };
                        json::Value updated = rec.doc;
                        if (rec.is_character) {
                            if (auto resolved = world::resolve_character(rec.doc, reader);
                                resolved) {
                                updated = std::move(resolved).value();
                                updated.as_object().erase("extends");
                            }
                            if (updated.find("face") == nullptr ||
                                !updated.find("face")->is_object()) {
                                updated["face"] = json::Object{};
                            }
                            updated["face"] = resolve_face_doc(updated["face"], 0);
                            strip_baked_face(updated["face"], true);
                        } else {
                            updated = resolve_face_doc(rec.doc, 0);
                            strip_baked_face(updated, false);
                        }
                        if (auto written = platform::write_file(
                                (data / rec.file).string(),
                                json::write(updated, json::Style::Pretty) + "\n");
                            !written) {
                            failure = {"stage",
                                       "could not update staged " + rec.file + ": " +
                                           written.error().message,
                                       {}};
                            return false;
                        }
                    }
                }
            }

            std::string notices;
            if (auto existing = platform::read_file((data / "licenses" / "NOTICES.txt").string());
                existing) {
                notices = std::move(existing).value();
            }
            for (const DataPackage* pkg : {ict_pkg, mhr_pkg}) {
                if (pkg == nullptr) {
                    continue;
                }
                const fs::path lic_name = fs::path(pkg->license_file).filename();
                const fs::path dst = data / "licenses" / pkg->download.name / lic_name;
                fs::create_directories(dst.parent_path(), error);
                const std::optional<fs::path> installed = pkg == ict_pkg ? ict_dir : mhr_dir;
                if (installed && fs::exists(*installed / pkg->license_file, error)) {
                    fs::copy_file(*installed / pkg->license_file, dst,
                                  fs::copy_options::overwrite_existing, error);
                    if (error) {
                        failure = {"stage",
                                   "could not copy license for " + pkg->download.name + ": " +
                                       error.message(),
                                   {}};
                        return false;
                    }
                } else if (stand_in) {
                    const std::string stub = pkg->notice + "\nLicense: " + pkg->license +
                                             "\nSource: " + pkg->download.url + "\n";
                    if (auto written = platform::write_file(dst.string(), stub); !written) {
                        failure = {"stage",
                                   "could not write license for " + pkg->download.name + ": " +
                                       written.error().message,
                                   {}};
                        return false;
                    }
                } else {
                    failure = {"stage",
                               "missing license file " + pkg->license_file + " for " +
                                   pkg->download.name +
                                   "; reinstall with slash-cli data install face",
                               {}};
                    return false;
                }
                if (!pkg->notice.empty() && notices.find(pkg->notice) == std::string::npos) {
                    if (!notices.empty() && notices.back() != '\n') {
                        notices += '\n';
                    }
                    notices += pkg->notice;
                    notices += '\n';
                }
            }
            if (!notices.empty()) {
                fs::create_directories(data / "licenses", error);
                if (auto written =
                        platform::write_file((data / "licenses" / "NOTICES.txt").string(), notices);
                    !written) {
                    failure = {"stage",
                               "could not write licenses/NOTICES.txt: " + written.error().message,
                               {}};
                    return false;
                }
            }
        }
    }
    if (!problems.empty()) {
        failure = validation_failure(std::move(problems));
        return false;
    }
    return true;
}

bool output_writable(const fs::path& output, const fs::path& record, Failure& failure) {
    std::error_code error;
    if (!fs::exists(output, error) || fs::is_empty(output, error)) {
        return true;
    }
    if (auto previous = platform::read_file(record.string()); previous) {
        if (auto parsed = json::parse(previous.value()); parsed) {
            const json::Value* recorded = parsed.value().find("output");
            if (recorded != nullptr && recorded->is_string() &&
                recorded->as_string() == absolute_text(output)) {
                return true;
            }
        }
    }
    failure = {"options",
               display(output) + " already exists and was not made by slash-cli export; delete "
                                 "it or pass another --out",
               {}};
    return false;
}

bool publish(const fs::path& package, const fs::path& output, const fs::path& record,
             Failure& failure) {
    std::error_code error;
    fs::remove_all(output, error);
    fs::create_directories(output.parent_path(), error);
    fs::rename(package, output, error);
    if (error) {
        error.clear();
        fs::copy(package, output, fs::copy_options::recursive, error);
    }
    if (error) {
        failure = {"publish", "could not write " + display(output) + ": " + error.message(), {}};
        return false;
    }
    json::Value written;
    written["output"] = absolute_text(output);
    (void)platform::write_file(record.string(), json::write(written));
    return true;
}

json::Value run_test(const std::string& platform, const std::string& arch, const fs::path& output,
                     const fs::path& program, const fs::path& log_path, const fs::path& node) {
    json::Value test;
    std::vector<std::string> args;
    if (platform == "web") {
        if (node.empty() && !program_runs("node")) {
            test["skipped"] = "Node.js is not on PATH";
            return test;
        }
        args = {node.empty() ? std::string("node") : node.string(), program.string()};
    } else if (platform == host_name() && (platform != "linux" || arch == kHostArch)) {
        args = {program.string()};
    } else if (platform == "linux" && platform == host_name()) {
        test["skipped"] = "this machine can't run " + arch + " Linux games";
        return test;
    } else {
        test["skipped"] = "this machine can't run " + platform + " games";
        return test;
    }
    args.insert(args.end(), {"--headless", "--ticks", std::to_string(kTestTicks)});
    log::info("export step", {{"step", "test"}});
    platform::ProcessOptions process;
    process.working_directory = output.string();
    process.log_path = log_path.string();
    process.tail_lines = 20;
    process.max_line_length = 0;
    auto result = platform::run_process(args, process);
    if (!result) {
        test["passed"] = false;
        test["message"] = result.error().message;
        return test;
    }
    const auto summary = find_summary(result.value().tail);
    const bool passed = result.value().exit_code == 0 && summary.has_value() &&
                        summary->find("ticks")->is_int() &&
                        summary->find("ticks")->as_int() == static_cast<std::int64_t>(kTestTicks);
    test["passed"] = passed;
    if (summary.has_value()) {
        detail::add_summary(test, *summary);
    }
    if (!passed) {
        test["exit_code"] = result.value().exit_code;
        test["tail"] = result.value().tail;
    }
    return test;
}

ExportResult fail(const Failure& failure, const fs::path& log_path) {
    json::Value error = failure.details.is_object() ? failure.details : json::Value(json::Object{});
    error["step"] = failure.step;
    error["message"] = failure.message;
    std::error_code ignored;
    if (!log_path.empty() && fs::exists(log_path, ignored)) {
        error["log"] = display(log_path);
    }
    ExportResult result;
    result.json["error"] = std::move(error);
    return result;
}

template <typename Validate>
json::Value describe_errors(const fs::path& project_dir, std::string_view file, Validate validate) {
    json::Value details;
    if (auto text = platform::read_file((project_dir / file).string()); text) {
        if (auto parsed = json::parse(text.value()); parsed) {
            json::Array errors = file_errors(file, validate(parsed.value()));
            if (!errors.empty()) {
                details["errors"] = std::move(errors);
            }
        }
    }
    return details;
}

std::string find_windows_kit_tool(std::string_view exe_name) {
    const std::string stem = fs::path(exe_name).stem().string();
    if (std::string found = find_on_path(stem); !found.empty()) {
        return found;
    }
    const fs::path kits =
        fs::path(environment("ProgramFiles(x86)")) / "Windows Kits" / "10" / "bin";
    std::error_code error;
    fs::path best;
    for (auto it = fs::directory_iterator(kits, error); !error && it != fs::directory_iterator();
         it.increment(error)) {
        const fs::path candidate = it->path() / "x64" / exe_name;
        if (fs::is_regular_file(candidate, error) && (best.empty() || candidate > best)) {
            best = candidate;
        }
    }
    return best.string();
}

std::string find_signtool() {
    return find_windows_kit_tool("signtool.exe");
}

std::string find_makeappx() {
    return find_windows_kit_tool("makeappx.exe");
}

struct Signing {
    std::string signtool;
    std::string osslsigncode;
    std::string makeappx;
    std::string appimagetool;
    std::string thumbprint;
    std::string certificate;
    std::string password;
    std::string api_key;
    std::string api_key_id;
    std::string api_issuer;
    fs::path entitlements;
};

struct PassfileGuard {
    fs::path path;
    ~PassfileGuard() {
        if (!path.empty()) {
            std::error_code ignored;
            fs::remove(path, ignored);
        }
    }
};

struct ImportedCertGuard {
    std::vector<std::string> with_key;
    std::vector<std::string> without_key;
    ~ImportedCertGuard() {
        for (const std::string& thumbprint : with_key) {
            const auto cmd = detail::windows_pfx_cleanup_command(thumbprint, true);
            if (!cmd.empty()) {
                (void)platform::run_process(cmd);
            }
        }
        for (const std::string& thumbprint : without_key) {
            const auto cmd = detail::windows_pfx_cleanup_command(thumbprint, false);
            if (!cmd.empty()) {
                (void)platform::run_process(cmd);
            }
        }
    }
};

bool write_resized_png(const render::Image& source, std::uint32_t size, const fs::path& out,
                       Failure& failure) {
    auto encoded = render::encode_png(render::resize_image(source, size, size));
    if (!encoded) {
        failure = {"icons", "could not encode PNG icon: " + encoded.error().message, {}};
        return false;
    }
    std::error_code error;
    fs::create_directories(out.parent_path(), error);
    if (error) {
        failure = {
            "icons", "could not create " + display(out.parent_path()) + ": " + error.message(), {}};
        return false;
    }
    if (auto written = platform::write_file(out.string(), encoded.value()); !written) {
        failure = {"icons", "could not write " + display(out) + ": " + written.error().message, {}};
        return false;
    }
    return true;
}

bool prepare_signing(const Preset& preset, const fs::path& project_dir, Signing& signing,
                     Failure& failure) {
    std::error_code error;
    if (preset.platform == "macos") {
        const MacosOptions& macos = preset.macos;
        if (!macos.entitlements.empty()) {
            signing.entitlements = fs::absolute(project_dir / macos.entitlements, error);
            if (!fs::is_regular_file(signing.entitlements, error)) {
                failure = {"options",
                           "the entitlements file " + macos.entitlements + " named by preset \"" +
                               preset.name + "\" does not exist",
                           {}};
                return false;
            }
        }
        if (macos.codesign_identity != kAdHocIdentity) {
            auto identities =
                platform::run_process({"security", "find-identity", "-v", "-p", "codesigning"});
            if (!identities ||
                identities.value().tail.find(macos.codesign_identity) == std::string::npos) {
                failure = {"options",
                           "the codesign identity \"" + macos.codesign_identity +
                               "\" is not in the keychain; \"security find-identity "
                               "-v -p codesigning\" lists the ones that are",
                           {}};
                return false;
            }
        }
        if (macos.notarize && macos.package == kMacosPackagePkg &&
            macos.installer_identity.empty()) {
            failure = {"options",
                       "notarizing a macOS .pkg requires macos.installer_identity "
                       "(a Developer ID Installer identity)",
                       {}};
            return false;
        }
        if (macos.notarize) {
            signing.api_key = environment(kAppleApiKeyPath);
            signing.api_key_id = environment(kAppleApiKeyId);
            signing.api_issuer = environment(kAppleApiIssuer);
            if (signing.api_key.empty() || signing.api_key_id.empty() ||
                signing.api_issuer.empty()) {
                failure = {"options",
                           "notarizing needs an App Store Connect API key: set " +
                               std::string(kAppleApiKeyPath) + " (the .p8 file), " +
                               std::string(kAppleApiKeyId) + " and " + std::string(kAppleApiIssuer),
                           {}};
                return false;
            }
        }
    } else if (preset.platform == "windows") {
        if (preset.windows.package == kWindowsPackageMsix) {
            if (host_name() != "windows") {
                failure = {"options",
                           "packaging MSIX requires makeappx.exe from the Windows SDK, which runs "
                           "only on Windows",
                           {}};
                return false;
            }
            signing.makeappx = find_makeappx();
            if (signing.makeappx.empty()) {
                failure = {"options",
                           "packaging MSIX needs makeappx.exe from the Windows SDK; install the "
                           "SDK with Visual Studio or put makeappx.exe on PATH",
                           {}};
                return false;
            }
        }
        if (preset.windows.sign) {
            signing.thumbprint = environment(kWindowsCertificateThumbprint);
            signing.certificate = environment(kWindowsCertificatePath);
            signing.password = environment(kWindowsCertificatePassword);
            if (host_name() == "windows") {
                if (signing.thumbprint.empty() &&
                    (signing.certificate.empty() ||
                     !fs::is_regular_file(signing.certificate, error))) {
                    failure = {"options",
                               "signing needs " + std::string(kWindowsCertificateThumbprint) +
                                   " or a .pfx code-signing certificate in " +
                                   std::string(kWindowsCertificatePath) + " (with optional " +
                                   std::string(kWindowsCertificatePassword) + ")",
                               {}};
                    return false;
                }
                signing.signtool = find_signtool();
                if (signing.signtool.empty()) {
                    failure = {"options",
                               "signing needs signtool from the Windows SDK; install the SDK with "
                               "Visual Studio or put signtool.exe on PATH",
                               {}};
                    return false;
                }
            } else {
                if (!signing.thumbprint.empty() && signing.certificate.empty()) {
                    failure = {"options",
                               std::string(kWindowsCertificateThumbprint) +
                                   " requires signtool on Windows; on " + host_name() + ", set " +
                                   std::string(kWindowsCertificatePath) + " with osslsigncode",
                               {}};
                    return false;
                }
                if (signing.certificate.empty() ||
                    !fs::is_regular_file(signing.certificate, error)) {
                    failure = {"options",
                               "signing needs a .pfx code-signing certificate: set " +
                                   std::string(kWindowsCertificatePath) + " to its path (and " +
                                   std::string(kWindowsCertificatePassword) + " if protected)",
                               {}};
                    return false;
                }
                signing.osslsigncode = detail::find_osslsigncode();
                if (signing.osslsigncode.empty()) {
                    failure = {"options",
                               "signing Windows executables on " + host_name() +
                                   " needs osslsigncode (set " + std::string(kOsslsigncodePath) +
                                   " or put osslsigncode on PATH), or export on Windows with "
                                   "signtool",
                               {}};
                    return false;
                }
            }
        }
    } else if (preset.platform == "linux" &&
               preset.linux_options.package == kLinuxPackageAppImage) {
        if (auto host_ok = detail::check_linux_appimage_host(host_name()); !host_ok) {
            failure = {"options", host_ok.error().message, {}};
            return false;
        }
        signing.appimagetool = detail::find_appimagetool();
        if (signing.appimagetool.empty()) {
            failure = {"options",
                       "linux.package \"appimage\" needs appimagetool; set " +
                           std::string(kAppimagetoolPath) + " or put appimagetool on PATH",
                       {}};
            return false;
        }
    }
    return true;
}

Failure sdk_failure(std::string step, const std::vector<SdkProblem>& problems) {
    const SdkProblem& first = problems.front();
    Failure failure{std::move(step),
                    "SDK package " + first.sdk + (first.path.empty() ? "" : " " + first.path) +
                        ": " + first.message,
                    {}};
    json::Array items;
    for (const SdkProblem& problem : problems) {
        json::Value item;
        item["sdk"] = problem.sdk;
        if (!problem.path.empty()) {
            item["path"] = problem.path;
        }
        item["message"] = problem.message;
        items.push_back(std::move(item));
    }
    failure.details["problems"] = std::move(items);
    return failure;
}

std::set<std::string, std::less<>> template_plist_keys(const fs::path& path) {
    std::set<std::string, std::less<>> keys;
    auto text = platform::read_file(path.string());
    if (!text) {
        return keys;
    }
    const std::string_view all = text.value();
    constexpr std::string_view kOpen = "<key>";
    constexpr std::string_view kClose = "</key>";
    for (std::size_t at = all.find(kOpen); at != std::string_view::npos; at = all.find(kOpen, at)) {
        at += kOpen.size();
        const std::size_t end = all.find(kClose, at);
        if (end == std::string_view::npos) {
            break;
        }
        keys.emplace(all.substr(at, end - at));
        at = end;
    }
    return keys;
}

bool merge_entitlements(const fs::path& existing, const json::Value& entries, bool granted,
                        const fs::path& out, Failure& failure) {
    json::Value merged = json::Object{};
    if (!existing.empty()) {
        auto read = read_plist(existing);
        if (!read) {
            failure = {"sdks", read.error().message, {}};
            return false;
        }
        merged = std::move(read).value();
    }
    for (const auto& [key, value] : entries.as_object()) {
        const json::Value* found = merged.find(key);
        if (found == nullptr && granted) {
            failure = {"sdks",
                       "an SDK package needs the entitlement " + key +
                           ", which the provisioning profile doesn't grant; turn the capability "
                           "on for the app ID and download the profile again",
                       {}};
            return false;
        }
        if (found != nullptr && !(*found == value) && !granted) {
            failure = {"sdks",
                       "an SDK package sets the entitlement " + key + ", which " +
                           display(existing) + " sets to something else",
                       {}};
            return false;
        }
        merged[key] = value;
    }
    if (granted) {
        return true;
    }
    if (!platform::write_file(out.string(), plist_document(merged))) {
        failure = {"sdks", "could not write " + display(out), {}};
        return false;
    }
    return true;
}

bool sign_windows_files(const Preset& preset, const Signing& signing,
                        const std::vector<fs::path>& targets, const fs::path& work,
                        const platform::ProcessOptions& process, json::Value& signed_with,
                        Failure& failure, bool is_msix = false) {
    if (targets.empty()) {
        return true;
    }
    const std::string count_key = is_msix ? "msix" : "files";
    std::error_code error;
    if (!signing.signtool.empty()) {
        std::string thumbprint = signing.thumbprint;
        ImportedCertGuard imported_guard;
        if (thumbprint.empty()) {
            platform::ProcessOptions import_opts;
            import_opts.log_path = process.log_path;
            import_opts.tail_lines = 100;
            import_opts.environment.emplace_back(std::string(kWindowsCertificatePath),
                                                 signing.certificate);
            if (!signing.password.empty()) {
                import_opts.environment.emplace_back(std::string(kWindowsCertificatePassword),
                                                     signing.password);
            }
            const auto import_cmd = detail::windows_pfx_import_command(!signing.password.empty());
            auto imported = platform::run_process(import_cmd, import_opts);
            if (!imported || imported.value().exit_code != 0) {
                const std::string detail_msg =
                    imported ? imported.value().tail : imported.error().message;
                failure = {"sign",
                           detail_msg.empty()
                               ? "could not import Windows PFX certificate into CurrentUser\\My"
                               : "could not import Windows PFX certificate into CurrentUser\\My: " +
                                     detail_msg,
                           {}};
                return false;
            }
            auto parsed = detail::parse_windows_pfx_import_output(imported.value().tail);
            if (!parsed) {
                failure = {"sign", parsed.error().message, {}};
                return false;
            }
            imported_guard.with_key = std::move(parsed.value().imported_with_key);
            imported_guard.without_key = std::move(parsed.value().imported_without_key);
            thumbprint = std::move(parsed.value().signing_thumbprint);
        }
        std::vector<fs::path> to_sign;
        for (const fs::path& target : targets) {
            std::string ext = target.extension().string();
            std::ranges::transform(ext, ext.begin(), [](char c) {
                return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
            });
            if (ext == ".dll") {
                platform::ProcessOptions verify_opts;
                verify_opts.tail_lines = 5;
                auto verified = platform::run_process(
                    detail::windows_authenticode_check_args(signing.signtool, target), verify_opts);
                if (verified && verified.value().exit_code == 0) {
                    continue;
                }
            }
            to_sign.push_back(target);
        }
        if (!to_sign.empty()) {
            const auto args = detail::windows_signtool_args(signing.signtool, thumbprint,
                                                            preset.windows.timestamp_url, to_sign);
            if (!step("sign", args, process, failure)) {
                return false;
            }
        }
        if (!signing.thumbprint.empty()) {
            signed_with["thumbprint"] = signing.thumbprint;
        } else {
            signed_with["certificate"] = fs::path(signing.certificate).filename().string();
        }
        signed_with["timestamped"] = !preset.windows.timestamp_url.empty();
        signed_with[count_key] = static_cast<std::int64_t>(to_sign.size());
        return true;
    }

    PassfileGuard pass_guard;
    if (!signing.password.empty()) {
        fs::create_directories(work, error);
        const fs::path passfile = fs::absolute(
            work / (".slash-win-pass-" + std::to_string(platform::process_id()) + ".tmp"), error);
        if (auto written = platform::write_private_file(passfile.string(), signing.password);
            !written) {
            failure = {
                "sign", "could not create temporary password file: " + written.error().message, {}};
            return false;
        }
        pass_guard.path = passfile;
    }
    std::int64_t signed_count = 0;
    for (const fs::path& target : targets) {
        std::string ext = target.extension().string();
        std::ranges::transform(ext, ext.begin(), [](char c) {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        });
        if (ext == ".dll") {
            platform::ProcessOptions verify_opts;
            verify_opts.tail_lines = 5;
            auto verified = platform::run_process(
                detail::osslsigncode_verify_args(signing.osslsigncode, target), verify_opts);
            if (verified && verified.value().exit_code == 0) {
                continue;
            }
        }
        const fs::path temp_out = target.string() + ".signed.tmp";
        fs::remove(temp_out, error);
        const auto args =
            detail::osslsigncode_args(signing.osslsigncode, signing.certificate, pass_guard.path,
                                      preset.windows.timestamp_url, target, temp_out);
        if (!step("sign", args, process, failure)) {
            fs::remove(temp_out, error);
            return false;
        }
        fs::rename(temp_out, target, error);
        if (error) {
            fs::remove(temp_out, error);
            failure = {"sign",
                       "could not replace " + display(target) +
                           " with signed output: " + error.message(),
                       {}};
            return false;
        }
        ++signed_count;
    }
    signed_with["certificate"] = fs::path(signing.certificate).filename().string();
    signed_with["timestamped"] = !preset.windows.timestamp_url.empty();
    signed_with[count_key] = signed_count;
    return true;
}

bool package_desktop(const Preset& preset, const runtime::Project& project, const Signing& signing,
                     const render::Image& icon, const fs::path& package, const std::string& binary,
                     const std::string& arch, const fs::path& work,
                     const platform::ProcessOptions& process, json::Value& signed_with,
                     Failure& failure) {
    std::error_code error;
    const std::string& platform = preset.platform;
    if (platform == "macos" && preset.macos.package != kMacosPackageApp) {
        const fs::path app = fs::absolute(package / (binary + ".app"), error);
        if (preset.macos.package == kMacosPackageDmg) {
            const fs::path dmg_staging = fs::absolute(work / "dmg", error);
            const fs::path dmg_out = fs::absolute(package / (binary + ".dmg"), error);
            fs::remove_all(dmg_staging, error);
            fs::create_directories(dmg_staging, error);
            if (error) {
                failure = {"package",
                           "could not create " + display(dmg_staging) + ": " + error.message(),
                           {}};
                return false;
            }
            if (!step("package",
                      {"ditto", app.string(), (dmg_staging / (binary + ".app")).string()}, process,
                      failure) ||
                !step("package", detail::macos_dmg_args(project.name, dmg_staging, dmg_out),
                      process, failure)) {
                return false;
            }
            if (preset.macos.codesign_identity != kAdHocIdentity &&
                !step("sign",
                      {"codesign", "--force", "--sign", preset.macos.codesign_identity,
                       "--timestamp", dmg_out.string()},
                      process, failure)) {
                return false;
            }
            if (preset.macos.notarize &&
                (!step("notarize",
                       {"xcrun", "notarytool", "submit", dmg_out.string(), "--key", signing.api_key,
                        "--key-id", signing.api_key_id, "--issuer", signing.api_issuer, "--wait"},
                       process, failure) ||
                 !step("notarize", {"xcrun", "stapler", "staple", dmg_out.string()}, process,
                       failure))) {
                return false;
            }
            fs::remove_all(app, error);
        } else if (preset.macos.package == kMacosPackagePkg) {
            const fs::path pkg_out = fs::absolute(package / (binary + ".pkg"), error);
            if (!step("package",
                      detail::macos_pkg_args(app, pkg_out, preset.macos.installer_identity),
                      process, failure)) {
                return false;
            }
            if (preset.macos.notarize &&
                (!step("notarize",
                       {"xcrun", "notarytool", "submit", pkg_out.string(), "--key", signing.api_key,
                        "--key-id", signing.api_key_id, "--issuer", signing.api_issuer, "--wait"},
                       process, failure) ||
                 !step("notarize", {"xcrun", "stapler", "staple", pkg_out.string()}, process,
                       failure))) {
                return false;
            }
            fs::remove_all(app, error);
        }
    } else if (platform == "windows" && preset.windows.package == kWindowsPackageMsix) {
        const fs::path msix_staging = fs::absolute(work / "msix", error);
        const fs::path msix_out = fs::absolute(package / (binary + ".msix"), error);
        fs::remove_all(msix_staging, error);
        fs::create_directories(msix_staging, error);
        fs::copy(package, msix_staging,
                 fs::copy_options::recursive | fs::copy_options::copy_symlinks |
                     fs::copy_options::overwrite_existing,
                 error);
        if (error) {
            failure = {"package", "could not stage MSIX directory: " + error.message(), {}};
            return false;
        }
        detail::WindowsAppxManifestInfo appx;
        appx.identity_name = project.bundle_id();
        appx.publisher = preset.windows.publisher;
        appx.version = project.version;
        appx.display_name = project.name;
        appx.executable = binary + ".exe";
        appx.application_id = binary;
        auto manifest = detail::windows_appx_manifest_xml(appx);
        if (!manifest) {
            failure = {"package", manifest.error().message, {}};
            return false;
        }
        if (auto written = platform::write_file((msix_staging / "AppxManifest.xml").string(),
                                                manifest.value());
            !written) {
            failure = {
                "package", "could not write AppxManifest.xml: " + written.error().message, {}};
            return false;
        }
        const fs::path assets = msix_staging / "Assets";
        if (!write_resized_png(icon, 50, assets / "StoreLogo.png", failure) ||
            !write_resized_png(icon, 150, assets / "Square150x150Logo.png", failure) ||
            !write_resized_png(icon, 44, assets / "Square44x44Logo.png", failure)) {
            return false;
        }
        if (!step("package",
                  detail::windows_makeappx_args(msix_staging, msix_out, signing.makeappx), process,
                  failure)) {
            return false;
        }
        if (preset.windows.sign && !sign_windows_files(preset, signing, {msix_out}, work, process,
                                                       signed_with, failure, true)) {
            return false;
        }
        for (auto it = fs::directory_iterator(package, error);
             !error && it != fs::directory_iterator();) {
            const fs::path entry = it->path();
            it.increment(error);
            if (entry != msix_out) {
                std::error_code rm_error;
                fs::remove_all(entry, rm_error);
            }
        }
    } else if (platform == "linux" && preset.linux_options.package == kLinuxPackageAppImage) {
        const fs::path appdir = fs::absolute(work / "AppDir", error);
        const fs::path appimage_out =
            fs::absolute(package / (binary + "-" + arch + ".AppImage"), error);
        if (auto staged = detail::stage_linux_appdir(package, binary, project.name, appdir);
            !staged) {
            failure = {"package", staged.error().message, {}};
            return false;
        }
        if (!write_resized_png(icon, 256, appdir / (binary + ".png"), failure)) {
            return false;
        }
        if (!step("package",
                  detail::linux_appimagetool_args(signing.appimagetool, appdir, appimage_out),
                  process, failure)) {
            return false;
        }
        for (auto it = fs::directory_iterator(package, error);
             !error && it != fs::directory_iterator();) {
            const fs::path entry = it->path();
            it.increment(error);
            if (entry != appimage_out) {
                std::error_code rm_error;
                fs::remove_all(entry, rm_error);
            }
        }
    }
    return true;
}

bool sign(const Preset& preset, const Signing& signing, const fs::path& package,
          const std::string& binary, const fs::path& work, const platform::ProcessOptions& process,
          json::Value& signed_with, Failure& failure) {
    std::error_code error;
    if (preset.platform == "macos") {
        const MacosOptions& macos = preset.macos;
        const std::string app = fs::absolute(package / (binary + ".app"), error).string();
        std::vector<std::string> args{"codesign", "--force", "--sign", macos.codesign_identity};
        if (macos.codesign_identity != kAdHocIdentity) {
            args.insert(args.end(), {"--options", "runtime", "--timestamp"});
        }
        const fs::path contents = fs::path(app) / "Contents";
        if (!detail::fix_install_names(contents / "Frameworks", contents / "MacOS" / binary,
                                       process, failure) ||
            !detail::sign_nested(contents / "Frameworks", args, process, failure)) {
            return false;
        }
        if (!signing.entitlements.empty()) {
            args.insert(args.end(), {"--entitlements", signing.entitlements.string()});
        }
        args.push_back(app);
        if (!step("sign", args, process, failure) ||
            !step("sign", {"codesign", "--verify", "--strict", app}, process, failure)) {
            return false;
        }
        signed_with["identity"] = macos.codesign_identity;
        if (macos.notarize && macos.package == kMacosPackageApp) {
            const std::string archive = fs::absolute(work / "notarize.zip", error).string();
            if (!step("notarize", {"ditto", "-c", "-k", "--keepParent", app, archive}, process,
                      failure) ||
                !step("notarize",
                      {"xcrun", "notarytool", "submit", archive, "--key", signing.api_key,
                       "--key-id", signing.api_key_id, "--issuer", signing.api_issuer, "--wait"},
                      process, failure) ||
                !step("notarize", {"xcrun", "stapler", "staple", app}, process, failure)) {
                return false;
            }
        }
        signed_with["notarized"] = macos.notarize;
    } else if (preset.platform == "windows" && preset.windows.sign) {
        const fs::path abs_package = fs::absolute(package, error);
        auto targets = detail::windows_sign_targets(abs_package, binary, preset.windows.sign_dlls);
        if (!targets) {
            failure = {"sign", targets.error().message, {}};
            return false;
        }
        if (!sign_windows_files(preset, signing, targets.value(), work, process, signed_with,
                                failure)) {
            return false;
        }
    }
    return true;
}

std::optional<SymbolArchiveResult> archive_desktop_symbols(const fs::path& package,
                                                           const fs::path& work,
                                                           const std::string& platform,
                                                           const std::string& binary, bool debug) {
    fs::path native_binary;
    if (platform == "macos") {
        native_binary = package / (binary + ".app") / "Contents" / "MacOS" / binary;
    } else if (platform == "windows") {
        native_binary = package / (binary + ".exe");
    } else if (platform == "linux") {
        native_binary = package / binary;
    }
    std::error_code error;
    if (native_binary.empty() || !fs::is_regular_file(native_binary, error) || error) {
        return std::nullopt;
    }
    std::error_code clean_ec;
    fs::remove_all(work / "symbols", clean_ec);
    SymbolArchiveOptions sym_opts;
    sym_opts.binary_path = native_binary;
    sym_opts.symbols_root = work / "symbols";
    sym_opts.target_platform = platform;
    sym_opts.strip_binary = !debug;
    sym_opts.run_external_tools = true;
    const auto archived = archive_crash_symbols(sym_opts);
    if (archived) {
        return archived.value();
    }
    log::warn("could not archive crash symbols",
              {{"binary", display(native_binary)}, {"error", archived.error().message}});
    return std::nullopt;
}

void publish_archived_symbols(const fs::path& work, const fs::path& output,
                              std::optional<SymbolArchiveResult>& archived_symbols) {
    if (!archived_symbols.has_value()) {
        return;
    }
    std::error_code sym_ec;
    fs::remove_all(output / "symbols", sym_ec);
    sym_ec.clear();
    fs::copy(work / "symbols", output / "symbols",
             fs::copy_options::recursive | fs::copy_options::copy_symlinks, sym_ec);
    if (sym_ec) {
        log::warn("could not copy archived crash symbols",
                  {{"output", display(output / "symbols")}, {"error", sym_ec.message()}});
        archived_symbols.reset();
    }
}

void populate_archived_symbols_json(json::Value& out, const fs::path& work, const fs::path& output,
                                    const std::optional<SymbolArchiveResult>& archived_symbols) {
    if (!archived_symbols.has_value()) {
        return;
    }
    std::error_code error;
    const fs::path rel_sym =
        fs::relative(archived_symbols->archived_symbol_path, work / "symbols", error);
    error.clear();
    const fs::path rel_man = fs::relative(archived_symbols->manifest_path, work / "symbols", error);
    json::Value sym_json = json::Object{};
    sym_json["kind"] = std::string(symbol_kind_name(archived_symbols->kind));
    sym_json["path"] = display(output / "symbols" / rel_sym);
    sym_json["manifest"] = display(output / "symbols" / rel_man);
    sym_json["binary_sha256"] = archived_symbols->binary_sha256;
    sym_json["symbol_sha256"] = archived_symbols->symbol_sha256;
    sym_json["stripped"] = archived_symbols->stripped;
    out["symbols"] = std::move(sym_json);
}

void run_export_self_test(ExportResult& result, const ExportPreset& preset,
                          const std::string& platform, const std::string& arch,
                          const std::optional<detail::AndroidSdk>& android, bool build_android_apk,
                          const detail::ApkInfo& apk_info, const detail::IosSigning& ios_signing,
                          const std::string& ios_bundle_id, const fs::path& work,
                          const fs::path& output, const fs::path& program, const fs::path& log_path,
                          const std::string& node_exe) {
    std::error_code error;
    json::Value test;
    if (android && !build_android_apk) {
        test["skipped"] = "Android App Bundles (.aab) cannot be installed directly with adb; "
                          "export with \"format\": \"apk\" or \"both\" to test on a device";
    } else if (android) {
        test = detail::test_apk(*android, fs::absolute(program, error), apk_info.package,
                                preset.android.abis, log_path);
    } else if (platform == "ios" && ios_signing.device) {
        test["skipped"] = "device builds don't run in the Simulator; export with "
                          "\"destination\": \"simulator\" to test";
    } else if (platform == "ios") {
        test = detail::test_ios(fs::absolute(program, error), ios_bundle_id,
                                fs::absolute(work, error), log_path);
    } else if ((platform == "macos" && preset.macos.package != kMacosPackageApp) ||
               (platform == "windows" && preset.windows.package != kWindowsPackageFolder) ||
               (platform == "linux" && preset.linux_options.package != kLinuxPackageFolder)) {
        test["skipped"] = "packaged installer outputs cannot be launched directly; export a "
                          "folder or .app preset to test";
    } else {
        test = run_test(platform, arch, fs::absolute(output, error), fs::absolute(program, error),
                        log_path, node_exe);
    }
    if (const json::Value* passed = test.find("passed"); passed != nullptr && !passed->as_bool()) {
        result.ok = false;
        const json::Value* message = test.find("message");
        const json::Value* tail = test.find("tail");
        log::error(
            "export test failed",
            {{"platform", platform},
             {"message",
              message != nullptr && message->is_string() ? message->as_string() : std::string()},
             {"tail", tail != nullptr && tail->is_string() ? tail->as_string() : std::string()}});
    }
    result.json["test"] = std::move(test);
}

}

std::optional<std::string> find_engine(const std::string& engine) {
    std::error_code error;
    if (!engine.empty()) {
        return is_engine_dir(engine) ? std::optional<std::string>(
                                           fs::absolute(engine, error).lexically_normal().string())
                                     : std::nullopt;
    }
    for (const fs::path& candidate :
         {fs::path(environment("SLASH_ENGINE_DIR")),
          fs::path(platform::base_path()) / ".." / "share" / "slashengine",
          fs::path(SLASH_ENGINE_SOURCE_DIR)}) {
        if (is_engine_dir(candidate)) {
            return fs::absolute(candidate, error).lexically_normal().string();
        }
    }
    return std::nullopt;
}

ExportResult export_game(const ExportOptions& options) {
    const auto started = std::chrono::steady_clock::now();
    const fs::path project_dir = options.project;

    auto presets = load_presets(project_dir.string());
    if (!presets) {
        return fail({"validate", presets.error().message,
                     describe_errors(project_dir, kPresetsFile, validate_presets)},
                    {});
    }
    auto found = find_preset(presets.value(), options.target);
    if (!found) {
        return fail({"options", found.error().message, {}}, {});
    }
    const Preset& preset = found.value();
    const std::string& platform = preset.platform;
    const std::string arch = platform == "linux" ? preset.linux_options.arch : std::string();
    const bool debug = options.debug || preset.debug;
    const fs::path work = project_dir / ".slash" / "export" / preset.name;
    fs::path output = project_dir / "build" / "export" / preset.name;
    if (!options.output.empty()) {
        output = options.output;
    } else if (!preset.output.empty()) {
        output = project_dir / preset.output;
    }
    const fs::path log_path = work / "export.log";

    if (!host_builds(platform)) {
        return fail({"options",
                     platform + " games can't be built on " + host_name() + " yet; build them on " +
                         platform + " or in CI",
                     {}},
                    {});
    }

    auto project = runtime::load_project(project_dir.string());
    if (!project) {
        return fail(
            {"validate", project.error().message,
             describe_errors(project_dir, runtime::kProjectFile, runtime::validate_project)},
            {});
    }

    std::vector<SdkProblem> sdk_problems;
    const std::vector<Sdk> sdks =
        load_project_sdks(project_dir, project.value().sdks, sdk_problems);
    const std::vector<const Sdk*> linked = sdks_for_preset(sdks, preset, sdk_problems);
    if (!sdk_problems.empty()) {
        return fail(sdk_failure("validate", sdk_problems), {});
    }
    std::map<std::string, SdkPlaces> sdk_places;
    for (const Sdk* sdk : linked) {
        sdk_places[sdk->name].keys = sdk_keys(*sdk, sdk_problems);
    }
    if (!sdk_problems.empty()) {
        return fail(sdk_failure("options", sdk_problems), {});
    }

    const std::optional<std::string> engine = find_engine(options.engine);
    if (!engine) {
        return fail({"options",
                     "could not find the engine sources; pass --engine <folder> or set "
                     "SLASH_ENGINE_DIR to a SlashEngine checkout",
                     {}},
                    {});
    }
    std::optional<fs::path> toolchain;
    if (platform == "web") {
        toolchain = find_emscripten_toolchain();
    }
    if (!program_runs("cmake")) {
        return fail({"options", "exports need CMake 3.25 or newer on PATH", {}}, {});
    }
    Failure failure;
    Signing signing;
    if (!prepare_signing(preset, project_dir, signing, failure)) {
        return fail(failure, {});
    }
    if (platform == "macos" && project.value().audio.enable_input &&
        preset.macos.codesign_identity != kAdHocIdentity && signing.entitlements.empty()) {
        std::error_code error;
        signing.entitlements = fs::absolute(work / "entitlements.plist", error);
        fs::create_directories(work, error);
        if (!platform::write_file(signing.entitlements.string(), kMicrophoneEntitlements)) {
            return fail({"options", "could not write " + signing.entitlements.string(), {}}, {});
        }
    }

    std::optional<AndroidTools> android;
    detail::AndroidKey android_key;
    detail::ApkInfo apk_info;
    std::string bundletool_path;
    std::string jarsigner_exe;
    const bool build_android_apk =
        preset.android.format == kAndroidFormatApk || preset.android.format == kAndroidFormatBoth;
    const bool build_android_aab =
        preset.android.format == kAndroidFormatAab || preset.android.format == kAndroidFormatBoth;
    std::string ninja = program_runs("ninja") ? "ninja" : "";
    if (platform == "android") {
        auto tools = find_android_tools();
        if (!tools) {
            return fail({"options", tools.error().message, {}}, {});
        }
        android = std::move(tools).value();
        log::info(
            "android tools",
            {{"sdk", android->sdk}, {"ndk", android->ndk}, {"java_home", android->java_home}});
        apk_info.package =
            preset.android.package.empty() ? project.value().bundle_id() : preset.android.package;
        if (const std::string problem = android_package_problem(apk_info.package);
            !problem.empty()) {
            return fail({"options",
                         "\"" + apk_info.package +
                             "\" can't be an Android package name: " + problem +
                             "; set \"id\" in project.json or \"package\" in the preset's android "
                             "section",
                         {}},
                        {});
        }
        apk_info.version_code = preset.android.version_code;
        if (apk_info.version_code == 0) {
            auto code = android_version_code(project.value().version);
            if (!code) {
                return fail({"options", code.error().message, {}}, {});
            }
            apk_info.version_code = code.value();
        }
        apk_info.version_name = project.value().version;
        apk_info.debug = debug;
        apk_info.minify = preset.android.minify;
        if (!preset.android.proguard_rules.empty()) {
            const fs::path rules = project_dir / preset.android.proguard_rules;
            std::error_code rules_error;
            if (!fs::is_regular_file(rules, rules_error)) {
                return fail({"options",
                             "android.proguard_rules names " + preset.android.proguard_rules +
                                 ", which does not exist",
                             {}},
                            {});
            }
            apk_info.proguard_rules = fs::absolute(rules, rules_error).string();
        }
        if (!detail::prepare_android_key(debug, android_key, failure)) {
            return fail(failure, {});
        }
        if (build_android_aab) {
            auto found_jarsigner = detail::find_jarsigner(*android);
            if (!found_jarsigner) {
                return fail({"options", found_jarsigner.error().message, {}}, {});
            }
            jarsigner_exe = std::move(found_jarsigner).value();
            auto found_bundletool = detail::find_bundletool();
            if (!found_bundletool) {
                return fail({"options", found_bundletool.error().message, {}}, {});
            }
            bundletool_path = std::move(found_bundletool).value();
            if (android_key.release && android_key.key_alias.empty()) {
                return fail({"options",
                             "signing an Android App Bundle (.aab) with a release keystore needs " +
                                 std::string(kAndroidKeyAlias),
                             {}},
                            {});
            }
        }
        ninja = detail::android_ninja(*android);
#ifdef _WIN32
        if (ninja.empty()) {
            return fail({"options",
                         "Android exports on Windows need Ninja; put ninja.exe on PATH or install "
                         "it with sdkmanager \"cmake;3.31.6\"",
                         {}},
                        {});
        }
#endif
    }

    std::string ios_bundle_id;
    detail::IosSigning ios_signing;
    if (platform == "ios") {
        ios_bundle_id =
            preset.ios.bundle_id.empty() ? project.value().bundle_id() : preset.ios.bundle_id;
        if (const std::string problem = ios_bundle_id_problem(ios_bundle_id); !problem.empty()) {
            return fail({"options",
                         "\"" + ios_bundle_id + "\" can't be an iOS bundle ID: " + problem +
                             "; set \"id\" in project.json or \"bundle_id\" in the preset's ios "
                             "section",
                         {}},
                        {});
        }
        if (!detail::prepare_ios(preset.ios, ios_bundle_id, debug, work, ios_signing, failure,
                                 project_dir)) {
            return fail(failure, {});
        }
    }

    std::error_code error;
    fs::create_directories(work, error);
    (void)platform::write_file(log_path.string(), "");

    if (!output_writable(output, work / "output.json", failure)) {
        return fail(failure, {});
    }
    log::info("export step", {{"step", "validate"}});
    if (!render::has_shader_compiler()) {
        shader_compiler::install();
    }
    const fs::path data = fs::absolute(work / "data", error);
    const std::string library_dir =
        options.library.empty() ? library::default_dir() : options.library;
    Stripped stripped;
    if (!stage_data(project_dir, project.value(), data, platform, preset, library_dir, stripped,
                    failure)) {
        return fail(failure, log_path);
    }
    if (preset.dedicated_server) {
        log::info("dedicated server data",
                  {{"stripped_files", stripped.files}, {"stripped_bytes", stripped.bytes}});
    }
    if (const std::vector<IconProblem> problems =
            check_icons(project_dir, project.value(), {&preset});
        !problems.empty()) {
        json::Array errors;
        for (const IconProblem& problem : problems) {
            json::Value item;
            item["file"] = problem.file;
            item["path"] = problem.path;
            item["message"] = problem.message;
            errors.push_back(std::move(item));
        }
        return fail(validation_failure(std::move(errors)), log_path);
    }
    auto icon_images = preset_icons(project_dir, project.value(), preset);
    auto icon_files = icon_images ? platform_icons(platform, icon_images.value().settings)
                                  : Result<std::vector<IconFile>>(icon_images.error());
    const fs::path icons = fs::absolute(work / "icons", error);
    fs::remove_all(icons, error);
    if (icon_files) {
        for (const IconFile& file : icon_files.value()) {
            fs::create_directories((icons / file.path).parent_path(), error);
            if (auto written = platform::write_file((icons / file.path).string(), file.bytes);
                !written) {
                icon_files = written.error();
                break;
            }
        }
    }
    if (!icon_files) {
        return fail({"icons", "could not make the icons: " + icon_files.error().message, {}},
                    log_path);
    }
    if (!linked.empty()) {
        log::info("export step", {{"step", "sdks"}});
        const fs::path dir = sdks_dir();
        for (const Sdk* sdk : linked) {
            for (const SdkDownload& download : sdk->downloads) {
                auto location = fetch_download(download, sdk->folder, dir, log_path.string());
                if (!location) {
                    json::Value details;
                    details["sdk"] = sdk->location;
                    details["path"] = "/downloads/" + download.id;
                    return fail({"sdks", sdk->location + ": " + location.error().message,
                                 std::move(details)},
                                log_path);
                }
                sdk_places[sdk->name].downloads[download.id] = location.value();
            }
        }
    }
    std::vector<AndroidLibrary> android_libraries;
    if (android) {
        std::vector<std::vector<MavenArtifact>> graphs;
        for (const Sdk* sdk : linked) {
            const auto target = sdk->platforms.find("android");
            if (target == sdk->platforms.end() || target->second.maven.empty()) {
                continue;
            }
            auto lock = load_maven_lock(*sdk);
            if (!lock) {
                json::Value details;
                details["sdk"] = sdk->location;
                details["path"] = "/platforms/android/maven";
                return fail(
                    {"sdks", sdk->location + ": " + lock.error().message, std::move(details)},
                    log_path);
            }
            graphs.push_back(std::move(lock).value().artifacts);
        }
        std::vector<SdkProblem> problems;
        for (const Sdk* sdk : linked) {
            const ResolvedSdk resolved = resolve_sdk(*sdk, "android", preset.android.abis.front(),
                                                     sdk_places[sdk->name], true, problems);
            for (const std::string& path : resolved.aars) {
                android_libraries.push_back({sdk->name + ": " + path, path});
            }
        }
        if (!problems.empty()) {
            return fail(sdk_failure("sdks", problems), log_path);
        }
        for (const MavenArtifact& artifact : merge_maven_artifacts(graphs)) {
            auto file = fetch_maven_artifact(artifact, maven_cache(), log_path.string());
            if (!file) {
                json::Value details;
                details["artifact"] = artifact.id;
                return fail({"sdks", artifact.id + ": " + file.error().message, std::move(details)},
                            log_path);
            }
            android_libraries.push_back({artifact.id, file.value()});
        }
    }

    std::string config = debug ? "Debug" : "Release";
    if (platform == "ios") {
        config = detail::ios_build_config(debug, preset.ios.package);
    }
    const fs::path engine_dir = engine.value();
    std::vector<std::string> configure{"cmake",
                                       "-S",
                                       (engine_dir / "export").string(),
                                       "-DCMAKE_BUILD_TYPE=" + config,
                                       "-DSLASH_GAME_NAME=" + project.value().name,
                                       "-DSLASH_GAME_BINARY=" + project.value().binary_name(),
                                       "-DSLASH_GAME_ID=" + project.value().bundle_id(),
                                       "-DSLASH_GAME_VERSION=" + project.value().version,
                                       "-DSLASH_GAME_DATA=" + data.generic_string()};
    if (!options.template_dir.empty()) {
        std::error_code tpl_ec;
        const fs::path abs_tpl = fs::absolute(options.template_dir, tpl_ec).lexically_normal();
        if (tpl_ec || abs_tpl.empty()) {
            log::warn(
                "ignoring invalid prebuilt export template path; falling back to source build",
                {{"dir", options.template_dir}, {"error", tpl_ec.message()}});
        } else if (const auto validated = validate_export_template(abs_tpl); validated) {
            const std::string expected_triple = platform + "-" + arch;
            const bool triple_ok = validated.value().target_triple == expected_triple ||
                                   validated.value().target_triple == platform;
            const bool config_ok = validated.value().config == config;
            if (triple_ok && config_ok) {
                configure.push_back("-DSLASH_PREBUILT_TEMPLATE_DIR=" + abs_tpl.generic_string());
            } else {
                log::warn("ignoring incompatible prebuilt export template; falling back to source "
                          "build",
                          {{"dir", options.template_dir},
                           {"template_triple", validated.value().target_triple},
                           {"expected_triple", expected_triple},
                           {"template_config", validated.value().config},
                           {"expected_config", config}});
            }
        } else {
            log::warn("ignoring invalid prebuilt export template; falling back to source build",
                      {{"dir", options.template_dir}, {"error", validated.error().message}});
        }
    }
    std::string sources;
    for (const std::string& source : project.value().gameplay_sources) {
        if (!sources.empty()) {
            sources += ';';
        }
        sources += fs::absolute(project_dir / source, error).lexically_normal().generic_string();
    }
    configure.push_back("-DSLASH_GAME_SOURCES=" + sources);
    configure.push_back("-DSLASH_GAME_ICONS=" + icons.generic_string());
    std::vector<std::string> toolchain_args;
    if (fs::exists(project_dir / ai::kConfigFile, error)) {
        configure.emplace_back("-DSLASH_GAME_AI=ON");
    } else {
        configure.emplace_back("-DSLASH_GAME_AI=OFF");
    }
    if (const std::string& usage = project.value().services.tracking_usage; !usage.empty()) {
        configure.push_back("-DSLASH_GAME_TRACKING_USAGE=" + usage);
    }
    configure.emplace_back(project.value().services.analytics_endpoint
                               ? "-DSLASH_GAME_ANALYTICS=ON"
                               : "-DSLASH_GAME_ANALYTICS=OFF");
    if (const audio::Settings& sound = project.value().audio; sound.enable_input) {
        configure.emplace_back("-DSLASH_GAME_MICROPHONE=ON");
        configure.push_back("-DSLASH_GAME_MICROPHONE_USAGE=" + sound.input_usage_description);
    }
    configure.emplace_back(preset.dedicated_server ? "-DSLASH_GAME_SERVER=ON"
                                                   : "-DSLASH_GAME_SERVER=OFF");
    configure.emplace_back(project.value().xr.enabled ? "-DSLASH_GAME_XR=ON"
                                                      : "-DSLASH_GAME_XR=OFF");
    if (platform == "macos") {
        toolchain_args.push_back("-DCMAKE_OSX_DEPLOYMENT_TARGET=" +
                                 std::string(kMacosDeploymentTarget));
        if (!debug) {
            toolchain_args.emplace_back("-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64");
        }
    }
    if (toolchain) {
        toolchain_args.push_back("-DCMAKE_TOOLCHAIN_FILE=" + toolchain->generic_string());
    }
    configure.insert(configure.end(), toolchain_args.begin(), toolchain_args.end());

    platform::ProcessOptions process;
    process.log_path = log_path.string();
    if (environment("CPM_SOURCE_CACHE").empty()) {
        const fs::path engine_cache = engine_dir / ".cpm-cache";
        process.environment.emplace_back("CPM_SOURCE_CACHE", fs::exists(engine_cache, error)
                                                                 ? engine_cache.string()
                                                                 : dependencies_dir().string());
    }

    detail::CrossBuild cross;
    if (platform == "web" && !toolchain) {
        const std::vector<std::string> web = toolchains_for("web");
        if (std::ranges::find(web, std::string(kPython)) == web.end()) {
            auto python = platform::run_process(
                {"python3", "-c", "import sys; sys.exit(sys.version_info < (3, 10))"});
            if (!python || python.value().exit_code != 0) {
                return fail({"options",
                             "web exports need Python 3.10 or newer on PATH (python3) to run "
                             "Emscripten",
                             {}},
                            log_path);
            }
        }
    }
    if (!toolchain &&
        !detail::prepare_cross(platform, arch, work, log_path.string(), cross, failure)) {
        return fail(failure, log_path);
    }
    process.environment.insert(process.environment.end(), cross.environment.begin(),
                               cross.environment.end());

    const auto add_generator = [&](std::vector<std::string>& args, const fs::path& build) {
        if (!fs::exists(build / "CMakeCache.txt", error) && !ninja.empty()) {
            args.insert(args.begin() + 1, {"-G", "Ninja"});
            if (ninja != "ninja") {
                args.push_back("-DCMAKE_MAKE_PROGRAM=" + fs::path(ninja).generic_string());
            }
        }
    };

    json::Value sdk_entitlements = json::Object{};
    const auto link_sdks = [&](const fs::path& build, const std::vector<std::string>& extra,
                               std::string_view build_arch) -> std::optional<std::string> {
        std::vector<ResolvedSdk> resolved;
        std::vector<SdkProblem> problems;
        for (const Sdk* sdk : linked) {
            SdkPlaces places = sdk_places[sdk->name];
            if (!sdk->build.empty()) {
                const fs::path sdk_build = fs::absolute(build / "sdks" / sdk->name, error);
                places.build = sdk_build / "install";
                std::vector<std::string> args{"cmake",
                                              "-S",
                                              (sdk->folder / sdk->build).string(),
                                              "-B",
                                              (sdk_build / "build").string(),
                                              "-DCMAKE_BUILD_TYPE=" + config,
                                              "-DCMAKE_INSTALL_PREFIX=" +
                                                  places.build.generic_string()};
                add_generator(args, sdk_build / "build");
                args.insert(args.end(), toolchain_args.begin(), toolchain_args.end());
                args.insert(args.end(), extra.begin(), extra.end());
                for (const auto& [option, value] : sdk->build_options) {
                    std::string define = "-D" + option;
                    define += "=";
                    define += value;
                    args.push_back(std::move(define));
                }
                if (!step("sdks", args, process, failure) ||
                    !step("sdks",
                          {"cmake", "--build", (sdk_build / "build").string(), "--config", config,
                           "--parallel"},
                          process, failure) ||
                    !step(
                        "sdks",
                        {"cmake", "--install", (sdk_build / "build").string(), "--config", config},
                        process, failure)) {
                    failure.details["sdk"] = sdk->location;
                    return std::nullopt;
                }
            }
            resolved.push_back(resolve_sdk(*sdk, platform, build_arch, places, true, problems));
        }
        const json::Value plist = merge_sdk_entries(resolved, "plist", problems);
        const json::Value entitlements = merge_sdk_entries(resolved, "entitlements", problems);
        const std::string register_source = sdk_register_source(resolved, problems);
        if (platform == "macos" || platform == "ios") {
            std::set<std::string, std::less<>> reserved =
                template_plist_keys(engine_dir / "export" / platform / "Info.plist.in");
            if (project.value().audio.enable_input) {
                reserved.emplace("NSMicrophoneUsageDescription");
            }
            if (!project.value().services.tracking_usage.empty()) {
                reserved.emplace("NSUserTrackingUsageDescription");
            }
            for (const ResolvedSdk& sdk : resolved) {
                if (!sdk.plist.is_object()) {
                    continue;
                }
                for (const auto& [key, value] : sdk.plist.as_object()) {
                    if (reserved.contains(key)) {
                        problems.push_back(
                            {sdk.sdk->location,
                             "/platforms/" + platform + "/plist/" + json::pointer_escape(key),
                             "the engine sets " + key + " itself"});
                    }
                }
            }
        }
        if (!problems.empty()) {
            failure = sdk_failure("sdks", problems);
            return std::nullopt;
        }
        for (const ResolvedSdk& sdk : resolved) {
            if (sdk.license_file.empty()) {
                continue;
            }
            const fs::path to =
                data / "licenses" / sdk.sdk->name / fs::path(sdk.license_file).filename();
            fs::create_directories(to.parent_path(), error);
            fs::copy_file(sdk.license_file, to, fs::copy_options::overwrite_existing, error);
            if (error) {
                failure = {"sdks",
                           "could not copy " + sdk.license_file +
                               " into the game's data: " + error.message(),
                           {}};
                return std::nullopt;
            }
        }
        sdk_entitlements = entitlements;
        const fs::path file = fs::absolute(build / "sdks.cmake", error);
        fs::create_directories(build, error);
        std::string register_file;
        if (!register_source.empty()) {
            const fs::path source = fs::absolute(build / "sdk_register.cpp", error);
            if (!platform::write_file(source.string(), register_source)) {
                failure = {"sdks", "could not write " + display(source), {}};
                return std::nullopt;
            }
            register_file = source.generic_string();
        }
        if (!platform::write_file(file.string(), sdk_cmake(resolved, plist, register_file))) {
            failure = {"sdks", "could not write " + display(file), {}};
            return std::nullopt;
        }
        return file.generic_string();
    };

    const auto link_plugins = [&](const fs::path& build,
                                  std::string_view build_arch) -> std::optional<std::string> {
        std::vector<PluginProblem> problems;
        const std::vector<ShippedPlugin> shipped =
            plan_plugins(project_dir, project.value(), platform, build_arch, problems);
        if (!problems.empty()) {
            failure = {"plugins",
                       problems.front().file + problems.front().path + ": " +
                           problems.front().message,
                       {}};
            return std::nullopt;
        }
        fs::create_directories(build, error);
        std::string register_file;
        if (const std::string source = plugins_register_source(shipped); !source.empty()) {
            const fs::path path = fs::absolute(build / "plugins.cpp", error);
            if (!platform::write_file(path.string(), source)) {
                failure = {"plugins", "could not write " + display(path), {}};
                return std::nullopt;
            }
            register_file = path.generic_string();
        }
        const fs::path file = fs::absolute(build / "plugins.cmake", error);
        if (!platform::write_file(file.string(), plugins_cmake(shipped, register_file))) {
            failure = {"plugins", "could not write " + display(file), {}};
            return std::nullopt;
        }
        return file.generic_string();
    };

    const auto build_into = [&](const fs::path& build, const std::vector<std::string>& extra,
                                const fs::path& prefix, bool strip, std::string_view build_arch) {
        std::vector<std::string> args = configure;
        args.insert(args.begin() + 1, {"-B", build.string()});
        args.insert(args.end(), extra.begin(), extra.end());
        add_generator(args, build);
        std::string sdk_file;
        if (!linked.empty()) {
            std::optional<std::string> written = link_sdks(build, extra, build_arch);
            if (!written) {
                return false;
            }
            sdk_file = std::move(*written);
        }
        args.push_back("-DSLASH_GAME_SDKS=" + sdk_file);
        std::string plugins_file;
        if (!project.value().plugins.empty()) {
            std::optional<std::string> written = link_plugins(build, build_arch);
            if (!written) {
                return false;
            }
            plugins_file = std::move(*written);
        }
        args.push_back("-DSLASH_GAME_PLUGINS=" + plugins_file);
        std::vector<std::string> install{
            "cmake",    "--install", build.string(),
            "--config", config,      "--component",
            "game",     "--prefix",  fs::absolute(prefix, error).string()};
        if (strip) {
            install.emplace_back("--strip");
        }
        return step("configure", args, process, failure) &&
               step("build", {"cmake", "--build", build.string(), "--config", config, "--parallel"},
                    process, failure) &&
               step("install", install, process, failure);
    };

    const std::string binary = project.value().binary_name();
    const fs::path package = work / "package";
    json::Value signed_with;
    std::optional<SymbolArchiveResult> archived_symbols;
    fs::remove_all(package, error);
    if (android) {
        const fs::path tree = work / "android";
        fs::remove_all(tree, error);
        for (const std::string& abi : preset.android.abis) {
            if (!build_into(work / ("build-" + abi),
                            detail::android_configure_args(*android, abi, apk_info.package), tree,
                            !debug, abi)) {
                failure.details["abi"] = abi;
                return fail(failure, log_path);
            }
        }
        fs::copy(icons / "res", tree / "res",
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);
        if (error) {
            return fail({"icons", "could not add the icon to the APK: " + error.message(), {}},
                        log_path);
        }
        AndroidResources resources;
        if (!android_libraries.empty()) {
            auto added = add_android_libraries(
                android_libraries, tree, work / "aars", preset.android.abis, apk_info.package,
                kAndroidMinSdk, log_path.string(), preset.android.manifest_placeholders);
            if (!added) {
                return fail({"sdks", added.error().message, {}}, log_path);
            }
            resources = std::move(added).value();
        } else if (!preset.android.manifest_placeholders.empty()) {
            const fs::path manifest_path = tree / "AndroidManifest.xml";
            auto app_text = platform::read_file(manifest_path.string());
            if (!app_text) {
                return fail({"sdks", app_text.error().message, {}}, log_path);
            }
            auto app = parse_xml(app_text.value());
            if (!app) {
                return fail({"sdks", "the game's AndroidManifest.xml: " + app.error().message, {}},
                            log_path);
            }
            auto merged =
                merge_android_manifests(std::move(app).value(), {}, apk_info.package,
                                        kAndroidMinSdk, preset.android.manifest_placeholders);
            if (!merged) {
                return fail({"sdks", merged.error().message, {}}, log_path);
            }
            if (auto written =
                    platform::write_file(manifest_path.string(), write_xml(merged.value()));
                !written) {
                return fail({"sdks", written.error().message, {}}, log_path);
            }
        }
        const platform::ProcessOptions android_opts = detail::android_process(*android, process);
        if (build_android_apk &&
            !detail::package_apk(*android, android_key, apk_info, tree, resources, work,
                                 package / (binary + ".apk"), android_opts, failure)) {
            return fail(failure, log_path);
        }
        if (build_android_aab &&
            !detail::package_aab(*android, android_key, apk_info, bundletool_path, jarsigner_exe,
                                 tree, resources, work, package / (binary + ".aab"), android_opts,
                                 failure)) {
            return fail(failure, log_path);
        }
        signed_with["release"] = android_key.release;
        signed_with["keystore"] = fs::path(android_key.keystore).filename().string();
    } else if (platform == "ios") {
        const fs::path app = package / (binary + ".app");
        const bool archive_ios =
            preset.ios.package == kIosPackageXcarchive || preset.ios.package == kIosPackageAppStore;
        if (!build_into(work / ("build-" + preset.ios.destination),
                        detail::ios_configure_args(preset.ios, debug, ios_bundle_id), package,
                        detail::ios_should_install_strip(debug, preset.ios.package),
                        preset.ios.destination)) {
            return fail(failure, log_path);
        }
        if (!detail::compile_ios_icons(icons / "Assets.xcassets", app, preset.ios.destination, work,
                                       process, failure)) {
            return fail(failure, log_path);
        }
        if (auto written = platform::write_file((app / "PrivacyInfo.xcprivacy").string(),
                                                ios_signing.privacy_manifest);
            !written) {
            return fail({"package",
                         "could not write PrivacyInfo.xcprivacy: " + written.error().message,
                         {}},
                        log_path);
        }
        if (!sdk_entitlements.as_object().empty() && !ios_signing.profile.empty() &&
            !merge_entitlements(ios_signing.entitlements, sdk_entitlements, true, {}, failure)) {
            return fail(failure, log_path);
        }
        const fs::path dsyms_dir = work / "dSYMs";
        if (archive_ios) {
            fs::remove_all(dsyms_dir, error);
            fs::create_directories(dsyms_dir, error);
            if (error) {
                return fail({"package",
                             "could not create " + display(dsyms_dir) + ": " + error.message(),
                             {}},
                            log_path);
            }
            const std::vector<fs::path> dsym_targets = detail::ios_dsym_targets(app, binary);
            const fs::path main_binary = app / binary;
            for (const fs::path& target : dsym_targets) {
                const fs::path dsym_out =
                    dsyms_dir / detail::ios_dsym_bundle_name(target, app, binary);
                if (!step("dsym", detail::ios_dsymutil_args(target, dsym_out), process, failure)) {
                    return fail(failure, log_path);
                }
                if (target == main_binary) {
                    const fs::path dwarf_file =
                        dsym_out / "Contents" / "Resources" / "DWARF" / binary;
                    std::error_code dsym_error;
                    const bool has_dwarf =
                        fs::is_regular_file(dwarf_file, dsym_error) && !dsym_error;
                    const std::uintmax_t dwarf_size =
                        has_dwarf ? fs::file_size(dwarf_file, dsym_error) : 0;
                    if (!has_dwarf || dsym_error || dwarf_size == 0) {
                        return fail({"dsym",
                                     "dsymutil did not produce DWARF debug info for " + binary +
                                         " at " + display(dwarf_file),
                                     {}},
                                    log_path);
                    }
                }
            }
            if (!debug) {
                for (const fs::path& target : dsym_targets) {
                    if (!step("strip", detail::ios_strip_args(target), process, failure)) {
                        return fail(failure, log_path);
                    }
                }
            }
        }
        if (!detail::sign_ios_app(ios_signing, app, process, failure)) {
            return fail(failure, log_path);
        }
        if (archive_ios) {
            detail::IosArchiveInfo archive_info;
            archive_info.name = project.value().name;
            archive_info.scheme_name = binary;
            archive_info.app_bundle_name = binary + ".app";
            archive_info.architectures = {"arm64"};
            archive_info.bundle_id = ios_bundle_id;
            archive_info.short_version = project.value().version;
            archive_info.bundle_version = preset.ios.build_number > 0
                                              ? std::to_string(preset.ios.build_number)
                                              : project.value().version;
            if (!ios_signing.identity_name.empty()) {
                archive_info.signing_identity = ios_signing.identity_name;
            } else if (ios_signing.identity != kAdHocIdentity) {
                archive_info.signing_identity = ios_signing.identity;
            }
            archive_info.team_id = preset.ios.team_id;
            archive_info.creation_date_utc = detail::ios_now_utc();
            const fs::path archive_path = package / (binary + ".xcarchive");
            if (auto staged = detail::stage_ios_xcarchive(app, dsyms_dir, archive_path,
                                                          archive_info, log_path.string());
                !staged) {
                return fail({"package", staged.error().message, {}}, log_path);
            }
            if (preset.ios.package == kIosPackageAppStore) {
                if (!ios_signing.profile.empty() && !ios_signing.profile_uuid.empty()) {
                    auto installed = detail::ensure_ios_profile_installed(
                        ios_signing.profile, ios_signing.profile_uuid, environment("HOME"));
                    if (!installed) {
                        return fail({"package", installed.error().message, {}}, log_path);
                    }
                }
                detail::IosExportOptions export_options;
                export_options.team_id = preset.ios.team_id;
                export_options.signing_certificate = archive_info.signing_identity;
                export_options.bundle_id = ios_bundle_id;
                export_options.profile_name = ios_signing.profile_name;
                export_options.profile_uuid = ios_signing.profile_uuid;
                if (!detail::export_ios_archive(archive_path, export_options, binary,
                                                package / (binary + ".ipa"), work, process,
                                                failure)) {
                    return fail(failure, log_path);
                }
            }
            fs::remove_all(app, error);
        } else if (ios_signing.device) {
            if (!detail::package_ipa(app, package / (binary + ".ipa"), work, process, failure)) {
                return fail(failure, log_path);
            }
            fs::remove_all(app, error);
        }
        signed_with["identity"] = ios_signing.identity_name.empty() ? std::string(kAdHocIdentity)
                                                                    : ios_signing.identity_name;
        if (!ios_signing.profile.empty()) {
            signed_with["profile"] = ios_signing.profile_name;
        }
    } else {
        const std::string sdk_arch = sdk_archs(preset).front();
        const bool built =
            cross.toolchain_file.empty()
                ? build_into(work / "build", {}, package, false, sdk_arch)
                : build_into(work / ("build-" + cross.build_name),
                             {"-DCMAKE_TOOLCHAIN_FILE=" + cross.toolchain_file.generic_string()},
                             package, false, sdk_arch);
        if (!built) {
            return fail(failure, log_path);
        }
        if (options.archive_symbols) {
            archived_symbols = archive_desktop_symbols(package, work, platform, binary, debug);
        }
        if (platform == "macos" && !sdk_entitlements.as_object().empty()) {
            const fs::path merged = fs::absolute(work / "sdk-entitlements.plist", error);
            if (!merge_entitlements(signing.entitlements, sdk_entitlements, false, merged,
                                    failure)) {
                return fail(failure, log_path);
            }
            signing.entitlements = merged;
        }
        if (!sign(preset, signing, package, binary, work, process, signed_with, failure) ||
            !package_desktop(preset, project.value(), signing, icon_images.value().settings.icon,
                             package, binary, arch, work, process, signed_with, failure)) {
            return fail(failure, log_path);
        }
    }
    if (!publish(package, output, work / "output.json", failure)) {
        return fail(failure, log_path);
    }
    publish_archived_symbols(work, output, archived_symbols);

    fs::path executable;
    fs::path program;
    if (platform == "macos") {
        if (preset.macos.package == kMacosPackageDmg) {
            executable = output / (binary + ".dmg");
            program = executable;
        } else if (preset.macos.package == kMacosPackagePkg) {
            executable = output / (binary + ".pkg");
            program = executable;
        } else {
            executable = output / (binary + ".app");
            program = executable / "Contents" / "MacOS" / binary;
        }
    } else if (platform == "windows") {
        if (preset.windows.package == kWindowsPackageMsix) {
            executable = output / (binary + ".msix");
        } else {
            executable = output / (binary + ".exe");
        }
        program = executable;
    } else if (platform == "linux") {
        if (preset.linux_options.package == kLinuxPackageAppImage) {
            executable = output / (binary + "-" + arch + ".AppImage");
        } else {
            executable = output / binary;
        }
        program = executable;
    } else if (platform == "android") {
        executable = output / (binary + (build_android_apk ? ".apk" : ".aab"));
        program = executable;
    } else if (platform == "ios") {
        if (preset.ios.package == kIosPackageXcarchive) {
            executable = output / (binary + ".xcarchive");
        } else {
            executable = output / (binary + (ios_signing.device ? ".ipa" : ".app"));
        }
        program = executable;
    } else {
        executable = output / "index.html";
        program = output / (binary + ".js");
    }

    ExportResult result;
    result.ok = true;
    json::Value& out = result.json;
    out["preset"] = preset.name;
    out["platform"] = platform;
    out["output"] = display(output);
    out["executable"] = display(executable);
    out["bytes"] = folder_bytes(output);
    out["log"] = display(log_path);
    populate_archived_symbols_json(out, work, output, archived_symbols);
    if (preset.dedicated_server) {
        json::Value& server = out["dedicated_server"];
        server["stripped_files"] = stripped.files;
        server["stripped_bytes"] = stripped.bytes;
    }
    out["icon"] =
        icon_images.value().source.empty() ? std::string("default") : icon_images.value().source;
    if (!signed_with.is_null()) {
        out["signed"] = std::move(signed_with);
    }
    if (!linked.empty()) {
        json::Array linked_sdks;
        for (const Sdk* sdk : linked) {
            json::Value item;
            item["name"] = sdk->name;
            item["version"] = sdk->version;
            item["license"] = sdk->license;
            linked_sdks.push_back(std::move(item));
        }
        out["sdks"] = std::move(linked_sdks);
    }
    if (android) {
        json::Value& info = out["android"];
        info["package"] = apk_info.package;
        info["version_code"] = apk_info.version_code;
        if (preset.android.format != kAndroidFormatApk) {
            info["format"] = preset.android.format;
        }
        if (build_android_apk && preset.android.format != kAndroidFormatApk) {
            info["apk"] = display(output / (binary + ".apk"));
        }
        if (build_android_aab) {
            info["aab"] = display(output / (binary + ".aab"));
        }
        json::Array abis;
        for (const std::string& abi : preset.android.abis) {
            abis.emplace_back(abi);
        }
        info["abis"] = std::move(abis);
    }
    if (platform == "macos" && preset.macos.package != kMacosPackageApp) {
        out["macos"]["package"] = preset.macos.package;
    }
    if (platform == "windows" && preset.windows.package != kWindowsPackageFolder) {
        out["windows"]["package"] = preset.windows.package;
    }
    if (platform == "linux") {
        out["linux"]["arch"] = arch;
        if (preset.linux_options.package != kLinuxPackageFolder) {
            out["linux"]["package"] = preset.linux_options.package;
        }
    }
    if (platform == "ios") {
        json::Value& info = out["ios"];
        info["bundle_id"] = ios_bundle_id;
        info["destination"] = preset.ios.destination;
        if (preset.ios.package != kIosPackageIpa) {
            info["package"] = preset.ios.package;
            info["xcarchive"] = display(output / (binary + ".xcarchive"));
        }
        if (preset.ios.package == kIosPackageAppStore) {
            info["ipa"] = display(output / (binary + ".ipa"));
        }
    }
    if (options.test) {
        run_export_self_test(result, preset, platform, arch, android, build_android_apk, apk_info,
                             ios_signing, ios_bundle_id, work, output, program, log_path,
                             cross.node);
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - started;
    out["seconds"] = static_cast<double>(static_cast<std::int64_t>(elapsed.count() * 10.0)) / 10.0;
    return result;
}

}
