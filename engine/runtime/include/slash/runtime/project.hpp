#pragma once

#include "slash/audio/audio.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/core/text.hpp"
#include "slash/input/input.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/npc/npc.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/pipelines.hpp"
#include "slash/render/upscaler.hpp"
#include "slash/scene3d/cluster_streaming.hpp"
#include "slash/services/services.hpp"
#include "slash/world/scene.hpp"
#include "slash/xr/xr.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {
class RenderDevice;
}

namespace slash::runtime {

inline constexpr std::string_view kProjectFile = "project.json";
inline constexpr std::int64_t kProjectFormat = 1;

struct TextureImport {
    std::string compress_mode = "lossless";
    std::map<std::string, std::string, std::less<>> paths;

    [[nodiscard]] std::string_view mode_for(std::string_view path) const;
};

struct Project {
    std::string name;
    std::string id;
    std::string version = "0.1.0";
    std::string main_scene;
    std::string icon;
    int window_width = 1280;
    int window_height = 720;
    std::string vsync_mode = "enabled";
    std::string linux_display_driver = "x11";
    double probe_update_speed = 15.0;
    double tick_hz = 60.0;
    int max_fps = 0;
    float mesh_lod_threshold = 1.0F;
    scene3d::ClusterStreamingSettings cluster_streaming{};
    render::OcclusionCulling occlusion_culling{};
    std::array<float, 4> clear_color{0.3F, 0.3F, 0.3F, 1.0F};
    int max_threads = -1;
    std::string texture_filter = "linear";
    int max_anisotropy = 8;
    std::string rendering_driver = "auto";
    bool interpolation = true;
    bool fallback_to_opengl = true;
    bool voxel_gi_high_quality = false;
    render::SdfgiSettings sdfgi{};
    bool use_taa = false;
    bool frame_generation = false;
    render::DecalFilter decal_filter = render::DecalFilter::LinearMipmaps;
    render::Scaling scaling;
    render::RenderMethod rendering_method = render::RenderMethod::ForwardPlus;
    render::ShadowSettings shadows;
    render::DepthOfFieldSettings depth_of_field{};
    render::SsaoSettings ssao{};
    render::SsrSettings ssr{};
    render::VolumetricFogSettings volumetric_fog{};
    render::SubsurfaceSettings subsurface{};
    render::MeshBlendSettings mesh_blend{};
    render::ReflectionAtlasSettings reflection_atlas{};
    TextureImport texture_import;
    physics2d::Settings physics_2d;
    physics3d::Settings physics_3d;
    navigation::Settings navigation;
    npc::Settings npc;
    std::string gui_theme;
    double tooltip_delay_sec = 0.5;
    double text_edit_idle_detect_sec = 3.0;
    double button_shortcut_feedback_highlight_time = 0.2;
    std::string accessibility_support = "auto";
    Vec2 tooltip_position_offset{10.0F, 10.0F};
    int drag_threshold = 10;
    int text_edit_undo_stack_max_size = 1024;
    int incremental_search_max_interval_msec = 2000;
    bool allow_system_fallback = true;
    input::Map input = input::Map::with_defaults();
    input::Settings input_devices;
    audio::Settings audio;
    services::Settings services;
    l10n::Settings internationalization;
    xr::Settings xr;
    std::vector<std::string> gameplay_sources;
    std::vector<std::string> plugins;
    std::vector<std::string> sdks;
    std::string frame_generator;
    std::string latency_reduction;
    std::string warm_up;
    render::RayTracing3D ray_tracing{};
    std::uint32_t ggx_samples = 32;
    std::uint32_t generated_frames = 1;

    [[nodiscard]] std::string bundle_id() const;
    [[nodiscard]] std::string binary_name() const;
};

[[nodiscard]] json::Value project_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_project(const json::Value& given);

[[nodiscard]] Result<Project> parse_project(const json::Value& given);

[[nodiscard]] Result<Project> load_project(std::string_view folder);

[[nodiscard]] json::Value new_project(std::string_view name, std::string_view main_scene);

using slash::is_project_path;

[[nodiscard]] std::string join_path(std::string_view folder, std::string_view relative);

[[nodiscard]] Result<render::WarmUp>
warm_up_pipelines(render::RenderDevice& device, const Project& project, std::string_view folder);

[[nodiscard]] Result<std::size_t> save_pipelines(const render::RenderDevice& device,
                                                 std::string_view folder, std::string_view path);

[[nodiscard]] world::FileReader folder_reader(std::string folder);

}
