// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/asset/assets.hpp"
#include "slash/canvas/debug_draw.hpp"
#include "slash/canvas/gpu_particles.hpp"
#include "slash/canvas/light.hpp"
#include "slash/canvas/material.hpp"
#include "slash/canvas/tilemap.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/upscaler.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/voxel_gi.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/camera2d.hpp"
#include "slash/world/canvas_layer.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::canvas {

void add_asset_types(asset::Assets& assets);

[[nodiscard]] asset::FileSource
with_texture_forms(const asset::FileSource& files,
                   std::function<bool(render::TextureFormat)> samples);

void add_systems(world::World& world, asset::Assets& assets);

void install(world::World& world, asset::Assets& assets);

[[nodiscard]] Result<std::array<render::Vertex2D, 6>>
sprite_quad(const world::Sprite2D& sprite, const world::Transform2D& transform,
            std::uint32_t texture_width, std::uint32_t texture_height);

[[nodiscard]] world::Transform2D interpolate(const world::Transform2D& from,
                                             const world::Transform2D& to, double alpha);

struct Inherited {
    int z_index = 0;
    bool visible = true;
    Vec4 modulate{1.0F, 1.0F, 1.0F, 1.0F};
};
[[nodiscard]] Inherited inherited(const world::World& world, const world::Tree2D& tree,
                                  entt::entity entity);
[[nodiscard]] int z_index(int own, bool relative, const Inherited& from_parents);

struct FramePiece {
    const std::uint8_t* pixels = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    render::DistanceField field;
    std::vector<render::Vertex2D> vertices;
    std::size_t order = 0;
    std::string_view texture;
    bool coverage = false;
};

struct FrameItem {
    enum class Kind : std::uint8_t {
        Sprite,
        Tiles,
        Particles,
        GpuParticles,
        Widget,
        Popup,
        Tooltip,
        Reflection,
        Polygon
    };
    Kind kind = Kind::Sprite;
    entt::entity entity = entt::null;
    std::size_t count = 0;
    std::size_t canvas = 0;
    std::vector<FramePiece> pieces;
    std::vector<FramePiece> uncut;
};

struct FrameProblem {
    entt::entity entity = entt::null;
    std::string path;
    std::string message;
};

struct FrameContents {
    std::vector<FrameItem> items;
    std::vector<FrameProblem> problems;
    ui::Layout layout;
    world::CameraView camera;
    std::vector<world::Canvas> canvases;
    std::vector<std::shared_ptr<const std::vector<std::uint8_t>>> atlas_snapshots;
};

struct CanvasOptions {
    render::TextureId target = render::TextureId::None;
    render::Color clear = render::kDefaultClearColor;
    float width = 0.0F;
    float height = 0.0F;
    std::uint32_t pixel_width = 0;
    std::uint32_t pixel_height = 0;
    double interpolation = 1.0;
    render::Filter texture_filter = render::Filter::Linear;
    double time = 0.0;
    bool collisions = false;
    std::optional<render::PathTrace3D> path_trace{}; // NOLINT(readability-redundant-member-init)
    std::optional<scene3d::CameraView> view3d{};     // NOLINT(readability-redundant-member-init)
    std::optional<world::Affine2D> view2d{};         // NOLINT(readability-redundant-member-init)
    bool cull_clusters = true;
    bool sync_cluster_streaming = false;
    const world::World* overlay = nullptr;
    FrameContents* contents = nullptr;
    bool generate = false;
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::function<void(std::uint32_t frames)> between_frames{};
};

[[nodiscard]] Vec2 to_world(const world::World& world, Vec2 point, entt::entity in = entt::null);
[[nodiscard]] Vec2 to_screen(const world::World& world, Vec2 point, entt::entity in = entt::null);

[[nodiscard]] double material_time(std::uint64_t tick, double tick_seconds, double interpolation);

inline constexpr int kTileChunkSize = 16;

struct TileMapStats {
    std::size_t chunks_total = 0;
    std::size_t chunks_visible = 0;
    std::size_t chunks_culled = 0;
    std::size_t chunks_invalid = 0;
    std::size_t chunks_rebuilt = 0;
    std::size_t animated_tiles_updated = 0;
};

class CanvasRenderer {
public:
    CanvasRenderer(render::RenderDevice& device, asset::Assets& assets);
    ~CanvasRenderer();
    CanvasRenderer(const CanvasRenderer&) = delete;
    CanvasRenderer& operator=(const CanvasRenderer&) = delete;
    CanvasRenderer(CanvasRenderer&&) = delete;
    CanvasRenderer& operator=(CanvasRenderer&&) = delete;

    void before_tick(const world::World& world);

    void set_target(std::string_view name, render::TextureId texture, std::uint32_t width,
                    std::uint32_t height);

    [[nodiscard]] Result<void> draw(const world::World& world, const CanvasOptions& options);

    [[nodiscard]] std::size_t sprites_drawn() const noexcept { return sprites_drawn_; }
    [[nodiscard]] std::size_t tiles_drawn() const noexcept { return tiles_drawn_; }
    [[nodiscard]] const TileMapStats& tile_map_stats() const noexcept { return tile_map_stats_; }
    [[nodiscard]] std::size_t particles_drawn() const noexcept { return particles_drawn_; }
    [[nodiscard]] std::size_t lights_drawn() const noexcept { return lights_drawn_; }
    [[nodiscard]] std::size_t shadows_drawn() const noexcept { return shadows_drawn_; }
    [[nodiscard]] std::size_t controls_drawn() const noexcept { return controls_drawn_; }
    [[nodiscard]] std::size_t glyphs_drawn() const noexcept { return glyphs_drawn_; }
    [[nodiscard]] std::size_t boxes_drawn() const noexcept { return boxes_drawn_; }
    [[nodiscard]] std::size_t shapes_drawn() const noexcept { return shapes_drawn_; }
    [[nodiscard]] std::size_t meshes_drawn() const noexcept { return meshes_drawn_; }
    [[nodiscard]] std::size_t lods_drawn() const noexcept { return lods_drawn_; }
    [[nodiscard]] std::size_t clusters_drawn() const noexcept { return clusters_drawn_; }
    [[nodiscard]] std::size_t clusters_culled() const noexcept {
        return scene3d_.clusters_culled();
    }
    [[nodiscard]] std::size_t cluster_pages() const noexcept { return scene3d_.cluster_pages(); }
    [[nodiscard]] std::size_t cluster_pages_pending() const noexcept {
        return scene3d_.cluster_pages_pending();
    }
    [[nodiscard]] std::size_t meshes_occluded() const noexcept { return meshes_occluded_; }
    [[nodiscard]] std::size_t meshes_out_of_range() const noexcept { return meshes_out_of_range_; }
    [[nodiscard]] std::size_t virtual_tiles() const noexcept { return virtual_tiles_; }
    [[nodiscard]] std::size_t lights_3d_drawn() const noexcept { return lights_3d_drawn_; }
    [[nodiscard]] std::size_t meshes_kept() const noexcept { return scene3d_.meshes_kept(); }
    struct Scaled {
        std::string upscaler;
        render::UpscaleSize size;
    };
    [[nodiscard]] const Scaled& scaled() const noexcept { return scaled_; }
    [[nodiscard]] std::uint64_t frames_generated() const noexcept { return frames_generated_; }
    [[nodiscard]] bool generated() const noexcept { return generated_; }
    [[nodiscard]] const std::string& frame_generator() const noexcept { return generator_; }
    [[nodiscard]] std::size_t distortions_drawn() const noexcept { return distortions_drawn_; }
    [[nodiscard]] std::uint32_t path_samples() const {
        return path_target_ ? device_->path_samples(*path_target_) : 0;
    }

private:
    struct Texture {
        asset::Handle<render::Image> image;
        const render::Image* builtin = nullptr;
        std::string path;
        std::uint64_t video_generation = 0;
        std::uint64_t video_version = 0;
        std::uint64_t assets_revision = 0;
        render::TextureId id = render::TextureId::None;
        std::uint64_t version = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        render::TextureFormat format = render::TextureFormat::Rgba8;
        std::uint32_t mip_levels = 1;
        bool srgb = false;
        bool render_target = false;

        [[nodiscard]] const render::Image& pixels() const {
            return builtin != nullptr ? *builtin : *image;
        }
        [[nodiscard]] const render::Image* image_ptr() const noexcept {
            if (builtin != nullptr) {
                return builtin;
            }
            return image ? &*image : nullptr;
        }
        [[nodiscard]] std::uint64_t image_version() const {
            if (video_version != 0) {
                return video_version;
            }
            return builtin != nullptr ? 1 : image.version();
        }
    };

    struct MaterialEntry {
        asset::Handle<CanvasMaterial> material;
        asset::Handle<std::string> source;
        asset::Handle<render::Image> graph;
        std::uint64_t material_version = 0;
        std::uint64_t source_version = 0;
        std::uint64_t graph_version = 0;
        std::shared_ptr<const render::CompiledShader> compiled;
        render::ShaderId shader = render::ShaderId::None;
        std::string error;
    };

    Result<const Texture*> texture(const std::string& path, render::Filter filter,
                                   bool mipmaps = false, std::uint8_t max_anisotropy = 1,
                                   bool srgb = false,
                                   render::MipMode mip_mode = render::MipMode::Srgb);
    Result<const MaterialEntry*> material_entry(const std::string& path);
    Result<render::Material> material(const world::Sprite2D& sprite, render::Filter filter,
                                      double time, render::LightMode* light_mode, Vec2 wind = {});
    Result<const render::ParticleProcess*> process_material(const std::string& path);
    Result<scene3d::OverrideMaterial>
    override_material(const std::string& path, const std::map<std::string, json::Value>& params,
                      double time);
    struct GpuSystem {
        render::ParticlesId id = render::ParticlesId::None;
        std::uint64_t serial = 0;
        std::uint32_t amount = 0;
        std::uint32_t trail = 1;
        std::uint64_t next = 0;
        std::vector<render::Particle> cpu;
        std::uint64_t cpu_serial = 0;
        std::uint64_t cpu_next = 0;
        bool seen = false;
    };
    struct ParticleJob {
        render::ParticlesId particles = render::ParticlesId::None;
        const render::ParticleProcess* process = nullptr;
        std::optional<render::ParticleStep> first;
        std::span<const render::ParticleStep> rest;
        std::size_t history = 0;
        std::span<const render::ParticleShape> shapes;
        std::size_t links = 1;
    };
    Result<std::optional<ParticleJob>> particle_job(GpuSystem& system, const ParticleSteps& kept,
                                                    const render::ParticleProcess* process);
    Result<void> chain_jobs(std::span<const ParticleChainMember> chain,
                            std::span<const render::ParticleProcess* const> processes,
                            std::vector<ParticleJob>& jobs);
    static std::size_t mirror(GpuSystem& system, const ParticleSteps& kept,
                              const render::ParticleProcess& process);
    void mirror_chain(std::span<const ParticleChainMember> chain,
                      std::span<const render::ParticleProcess* const> processes);
    Result<void> run_particle_jobs(std::span<const ParticleJob> jobs);
    struct Submission;
    Result<void> submit(const Submission& submission);
    struct DrawState;
    void gather_cloths(DrawState& state);
    void gather_hair(DrawState& state);
    void gather_fluids(DrawState& state);
    void gather_grains(DrawState& state);
    void gather_water(DrawState& state);
    void gather_polygons(DrawState& state);
    void gather_foliage(DrawState& state);
    void gather_reflections(DrawState& state);
    std::vector<std::optional<render::TextureId>> list_textures(const ui::DrawList& list,
                                                                render::Filter filter);
    void release_generation_targets();
    void drop_unseen_gpu_systems();
    void prune_orphaned_video_textures(const world::World& world, bool world_changed);
    struct LayerCells;

    Result<const TileSet*> tile_set(const std::string& path);
    Result<const render::Image*> light_image(const std::string& path);
    render::Lighting lighting(const world::World& world, const TransformOf& transform_of,
                              const world::Canvases& canvases, double time);
    Result<render::TextureId> atlas_page(const text::Fonts& fonts, std::uint32_t page);
    void reconcile_atlas_textures(const text::Fonts* fonts);
    LayerCells& update_layer_cells(entt::entity entity, const world::TileLayer2D& layer,
                                   const TileSet& set, std::uint64_t set_version);
    void warn_once(const std::string& key, std::string_view message, std::string_view what,
                   std::string_view event = "a sprite can't draw");

    render::RenderDevice* device_;
    asset::Assets* assets_;
    render::RenderDevice* previous_graph_device_ = nullptr;
    bool bakes_graphs_ = false;
    const world::World* world_ = nullptr;
    struct TextureKey {
        std::string path;
        render::Filter filter = render::Filter::Linear;
        bool mipmaps = false;
        std::uint8_t max_anisotropy = 1;
        bool srgb = false;
        render::MipMode mip_mode = render::MipMode::Linear;

        friend bool operator==(const TextureKey&, const TextureKey&) = default;
        friend bool operator<(const TextureKey& lhs, const TextureKey& rhs) {
            return std::tie(lhs.path, lhs.filter, lhs.mipmaps, lhs.max_anisotropy, lhs.srgb,
                            lhs.mip_mode) < std::tie(rhs.path, rhs.filter, rhs.mipmaps,
                                                     rhs.max_anisotropy, rhs.srgb, rhs.mip_mode);
        }
    };
    std::map<TextureKey, Texture> textures_;
    std::map<std::string, Texture, std::less<>> targets_;
    std::map<std::string, MaterialEntry, std::less<>> materials_;
    std::map<std::string, asset::Handle<TileSet>, std::less<>> tile_sets_;
    std::map<std::string, asset::Handle<ProcessMaterial>, std::less<>> processes_;
    std::unordered_map<entt::entity, GpuSystem> gpu_systems_;
    std::unordered_map<entt::entity, std::unique_ptr<LayerCells>> layer_cells_;
    std::map<std::string, asset::Handle<render::Image>, std::less<>> light_images_;
    std::map<std::string, asset::Handle<scene3d::Model>, std::less<>> models_;
    struct LightmapEntry {
        asset::Handle<scene3d::LightmapData> data;
        asset::Handle<render::HdrImage> texels;
    };
    std::map<std::string, LightmapEntry, std::less<>> lightmaps_;
    std::map<std::string, asset::Handle<scene3d::VoxelGIData>, std::less<>> voxel_gis_;
    std::map<std::string, asset::Handle<render::GaussianSplats>, std::less<>> splats_;
    std::map<std::string, asset::Handle<render::IesProfile>, std::less<>> ies_;
    ShadowCache shadow_cache_;
    render::TextureId atlas_ = render::TextureId::None;
    std::vector<std::pair<std::string, std::uint64_t>> atlas_key_;
    std::map<std::string, std::array<float, 4>, std::less<>> atlas_rects_;
    render::TextureId shadow_map_ = render::TextureId::None;
    std::uint32_t shadow_rows_ = 0;
    std::vector<std::uint8_t> shadow_pixels_;
    std::vector<CanvasLighting> canvas_lighting_;
    std::unordered_map<entt::entity, world::Transform2D> previous_;
    std::unordered_map<entt::entity, Vec2> previous_parallax_;
    world::CameraView previous_view_;
    std::set<std::string, std::less<>> warned_;
    std::size_t sprites_drawn_ = 0;
    std::size_t tiles_drawn_ = 0;
    TileMapStats tile_map_stats_;
    std::size_t particles_drawn_ = 0;
    std::size_t lights_drawn_ = 0;
    std::size_t shadows_drawn_ = 0;
    std::size_t controls_drawn_ = 0;
    std::size_t glyphs_drawn_ = 0;
    std::size_t boxes_drawn_ = 0;
    std::size_t shapes_drawn_ = 0;
    std::size_t meshes_drawn_ = 0;
    std::size_t lods_drawn_ = 0;
    std::size_t clusters_drawn_ = 0;
    std::size_t meshes_occluded_ = 0;
    std::size_t meshes_out_of_range_ = 0;
    std::size_t virtual_tiles_ = 0;
    std::size_t lights_3d_drawn_ = 0;
    scene3d::Renderer scene3d_;
    std::unique_ptr<render::Upscaler> upscaler_;
    std::string upscaler_name_;
    Scaled scaled_;
    std::array<render::TextureId, 4> generation_targets_{
        render::TextureId::None, render::TextureId::None, render::TextureId::None,
        render::TextureId::None};
    std::string generator_;
    std::array<std::uint32_t, 2> generation_size_{};
    render::TextureId distortion_target_ = render::TextureId::None;
    std::array<std::uint32_t, 2> distortion_size_{};
    std::size_t distortions_drawn_ = 0;
    struct ReflectionTarget {
        render::TextureId id = render::TextureId::None;
        std::array<std::uint32_t, 2> size{};
        bool seen = false;
    };
    std::unordered_map<entt::entity, ReflectionTarget> reflection_targets_;
    std::uint64_t frames_generated_ = 0;
    bool generated_ = false;
    std::optional<render::TextureId> path_target_;
    std::unique_ptr<text::Fonts> fonts_;
    struct AtlasTexture {
        render::TextureId id = render::TextureId::None;
        std::uint64_t version = 0;
        std::uint64_t epoch = 0;
        std::uint64_t incarnation = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool msdf = false;
        bool color = false;
    };
    const text::Fonts* pages_of_ = nullptr;
    std::vector<AtlasTexture> pages_;
};

struct Settings {
    render::Color clear_color = render::kDefaultClearColor;
    render::Filter texture_filter = render::Filter::Linear;
    int max_anisotropy = 8;
    double tick_seconds = 1.0 / 60.0;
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
    bool voxel_gi_high_quality = false;
    render::SdfgiSettings sdfgi{};
    bool use_taa = false;
    render::DecalFilter decal_filter = render::DecalFilter::LinearMipmaps;
    float mesh_lod_threshold = 1.0F;
    scene3d::ClusterStreamingSettings cluster_streaming{};
    render::OcclusionCulling occlusion_culling{};
    render::RayTracing3D ray_tracing{};
    bool frame_generation = false;
    std::string frame_generator;
    std::uint32_t generated_frames = 1;
    std::uint32_t ggx_samples = 32;
    double probe_update_speed = 15.0;
};
void set_settings(world::World& world, const Settings& settings);
[[nodiscard]] Settings settings(const world::World& world);

struct CaptureOptions {
    float scale = 1.0F;
    double time = -1.0;
    bool collisions = false;
    std::uint32_t frames = 1;
    std::optional<render::PathTrace3D> path_trace{}; // NOLINT(readability-redundant-member-init)
    std::optional<Vec2> viewport{};                  // NOLINT(readability-redundant-member-init)
    std::optional<scene3d::CameraView> view3d{};     // NOLINT(readability-redundant-member-init)
    bool cull_clusters = true;
};

struct Capture {
    render::Image image;
    std::size_t sprites = 0;
    std::size_t tiles = 0;
    std::size_t particles = 0;
    std::size_t lights = 0;
    std::size_t controls = 0;
    std::size_t shapes = 0;
    std::size_t meshes = 0;
    std::size_t lods = 0;
    std::size_t clusters = 0;
    std::size_t culled = 0;
    std::size_t occluded = 0;
    std::size_t out_of_range = 0;
    std::size_t virtual_tiles = 0;
    std::size_t pages = 0;
    std::size_t pending_pages = 0;
    std::size_t distortions = 0;
    CanvasRenderer::Scaled scaled;
    std::uint32_t path_samples = 0;
};

[[nodiscard]] Result<Capture> capture(world::World& world, asset::Assets& assets,
                                      const CaptureOptions& options = {});

inline constexpr float kShownShare = 0.25F;
inline constexpr float kHardToSee = 1.5F;

struct SummaryOptions {
    std::optional<std::array<float, 4>> region;
    int columns = 0;
    int rows = 0;
    bool contrast = false;
};

struct Shown {
    std::size_t item = 0;
    std::array<float, 4> rect{};
    float shown = 1.0F;
    float contrast = 0.0F;
    bool darker = false;
};

struct FrameSummary {
    FrameContents contents;
    std::vector<Shown> shown;
    std::vector<std::size_t> offscreen;
    std::vector<std::size_t> covered;
    std::vector<std::size_t> clear;
    std::vector<std::size_t> clipped;
    std::vector<std::vector<std::ptrdiff_t>> map;
};

[[nodiscard]] Result<FrameSummary> summarize(world::World& world, asset::Assets& assets,
                                             const SummaryOptions& options = {});

}
