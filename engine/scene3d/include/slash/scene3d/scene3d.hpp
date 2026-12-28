// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/ies.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/cluster_streaming.hpp"
#include "slash/scene3d/gpu_particles.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/occlusion.hpp"
#include "slash/scene3d/pipeline.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/scene3d/spline_mesh.hpp"
#include "slash/scene3d/surface.hpp"
#include "slash/scene3d/virtual_geometry.hpp"
#include "slash/scene3d/virtual_texture.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/foliage.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/water.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

[[nodiscard]] entt::entity current_camera(const world::World& world, const world::Tree3D& tree);

inline constexpr real_t kRenderOriginGrid = 1024;
[[nodiscard]] Vec3 render_origin_for(Vec3 eye);

struct CameraView {
    std::array<float, 16> view{};
    std::array<float, 16> projection{};
    world::Affine3D eye;
};

[[nodiscard]] CameraView camera_view(const world::Camera3D& camera, const world::Affine3D& global,
                                     float aspect);
[[nodiscard]] CameraView eye_view(const world::World& world, const world::Affine3D& eye, float left,
                                  float right, float down, float up);

struct Problem {
    entt::entity entity = entt::null;
    std::string path;
    std::string message;
};

struct Environment {
    render::Color background;
    render::Sky3D sky;
    render::Radiance3D radiance;
    render::SkyKind sky_material = render::SkyKind::None;
    render::Fog3D fog;
    render::Ssao3D ssao;
    render::Ssr3D ssr;
    render::VolumetricFog3D volumetric_fog;
    render::Sdfgi3D sdfgi;
    std::array<float, 3> ambient{0.0F, 0.0F, 0.0F};
    float ambient_energy = 1.0F;
    render::PostProcess post;
    std::string color_correction;
    std::string sky_texture;
    render::Filter sky_filter = render::Filter::Linear;
    std::string sky_texture_field;
    entt::entity entity = entt::null;
    entt::entity attributes = entt::null;
    float exposure = 1.0F;
    std::vector<Problem> problems;
};
[[nodiscard]] Environment environment(const world::World& world, render::Color clear,
                                      entt::entity camera = entt::null);
[[nodiscard]] Environment world_environment(const world::World& world, render::Color clear);

void set_physical_light_units(world::World& world, bool on);
[[nodiscard]] bool physical_light_units(const world::World& world);

[[nodiscard]] entt::entity camera_attributes(const world::World& world, entt::entity camera);

[[nodiscard]] std::vector<render::Light3D>
lights(const world::World& world, const world::Tree3D& tree,
       const std::function<world::Affine3D(entt::entity)>& global,
       std::vector<entt::entity>* entities = nullptr);

[[nodiscard]] std::vector<render::SkyLight>
sky_lights(const world::World& world, const world::Tree3D& tree,
           const std::function<world::Affine3D(entt::entity)>& global);

struct SourceTexture {
    render::TextureId id = render::TextureId::None;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};
using TextureSource = std::function<Result<SourceTexture>(
    const std::string& path, render::Filter filter, bool mipmaps, std::uint8_t max_anisotropy,
    bool srgb, render::MipMode mip_mode)>;

struct LightmapData;
struct SoftBodyPose;
struct FleshPose;
struct LightmapUnwrap;

struct SourceLightmap {
    std::shared_ptr<const LightmapData> data;
    std::shared_ptr<const render::HdrImage> texels;
};
using LightmapSource = std::function<Result<SourceLightmap>(const std::string& path)>;

struct VoxelGIData;

using VoxelGISource =
    std::function<Result<std::shared_ptr<const VoxelGIData>>(const std::string& path)>;

using ImageSource =
    std::function<Result<std::shared_ptr<const render::Image>>(const std::string& path)>;

using IesSource =
    std::function<Result<std::shared_ptr<const render::IesProfile>>(const std::string& path)>;

using SplatSource =
    std::function<Result<std::shared_ptr<const render::GaussianSplats>>(const std::string& path)>;

struct SourceModel {
    std::shared_ptr<const Model> model;
    std::uint64_t version = 0;
};
using ModelSource = std::function<Result<SourceModel>(const std::string& path)>;

[[nodiscard]] std::vector<Problem> check_meshes(const world::World& world);

[[nodiscard]] std::vector<json::ValidationError>
check_meshes(const world::ComponentRegistry& components, const json::Value& scene,
             const world::FileReader& reader);

struct OverrideMaterial {
    std::optional<world::Surface3D> standard;
    render::ShaderType type = render::ShaderType::Spatial;
    render::ShaderId shader = render::ShaderId::None;
    std::array<std::array<float, 4>, 32> constants{};
    struct Texture {
        std::string path;
        bool repeat = false;
        std::string filter = "inherit";
        std::string name;
    };
    std::array<Texture, render::kSpatialShaderTextures> textures{};
    std::uint8_t compositor_outputs = 1;
    render::BlendMode blend = render::BlendMode::Mix;
    render::CullMode cull = render::CullMode::Back;
    bool unshaded = false;
    bool fog_disabled = false;
    bool shadows_disabled = false;
    render::Transparency transparency = render::Transparency::Disabled;
};
using ShaderMaterialSource = std::function<Result<OverrideMaterial>(
    const std::string& path, const std::map<std::string, json::Value>& params, double time)>;

[[nodiscard]] render::Material3D material(const world::Surface3D& standard,
                                          const TextureSource& textures,
                                          std::vector<Problem>& problems,
                                          entt::entity entity = entt::null,
                                          std::uint8_t max_anisotropy = 8);

struct Frame3D {
    entt::entity camera = entt::null;
    render::Scene3D scene;
    render::Color clear;
    std::map<std::string, bool> pipeline_passes;
};

class Renderer {
public:
    Renderer(render::RenderDevice& device, TextureSource textures, ModelSource models = {},
             LightmapSource lightmaps = {}, VoxelGISource voxel_gis = {}, ImageSource images = {});
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;

    void before_tick(const world::World& world);

    void set_view(const std::optional<CameraView>& view) { view_ = view; }
    void set_frame_generation(bool on) { frame_generation_ = on; }
    void apply_mesh_blend(const world::World& world, const render::MeshBlendSettings& settings);
    void set_frame_generator(std::string name) { frame_generator_ = std::move(name); }
    void set_cluster_culling(bool on) { cluster_culling_ = on; }
    void set_cluster_streaming(const ClusterStreamingSettings& settings) {
        cluster_streaming_ = settings;
        ClusterStreamingSettings effective = settings;
        if (sync_cluster_streaming_) {
            effective.async_reads = false;
        }
        stream_pool_.set_settings(effective);
    }
    void set_sync_cluster_streaming(bool sync) {
        sync_cluster_streaming_ = sync;
        ClusterStreamingSettings effective = cluster_streaming_;
        if (sync_cluster_streaming_) {
            effective.async_reads = false;
        }
        stream_pool_.set_settings(effective);
    }
    void after_frame();
    void set_probe_update_speed(double speed) { probe_update_speed_ = speed; }
    void set_ggx_samples(std::uint32_t samples) { ggx_samples_ = samples; }
    void set_max_anisotropy(int value) {
        if (value < 1) {
            max_anisotropy_ = 1;
        } else if (value > 16) {
            max_anisotropy_ = 16;
        } else {
            max_anisotropy_ = value;
        }
    }

    [[nodiscard]] bool pipeline_pass_disabled(const world::World& world, std::string_view pass);
    [[nodiscard]] Vec3 render_origin() const noexcept { return render_origin_; }

    [[nodiscard]] std::optional<Frame3D>
    prepare(const world::World& world, float width, float height, double interpolation,
            render::Color clear, const render::ShadowSettings& shadows = {}, double time = 0.0,
            const render::DepthOfFieldSettings& depth_of_field = {},
            const render::SsaoSettings& ssao = {}, const render::SsrSettings& ssr = {},
            const render::ReflectionAtlasSettings& reflection_atlas = {},
            render::RenderMethod method = render::RenderMethod::ForwardPlus,
            bool voxel_gi_high_quality = false, bool use_taa = false,
            const std::optional<render::Fsr2Scaling>& fsr2 = std::nullopt,
            render::DecalFilter decal_filter = render::DecalFilter::LinearMipmaps,
            const render::VolumetricFogSettings& volumetric_fog = {},
            float mesh_lod_threshold = 1.0F, const render::OcclusionCulling& occlusion = {},
            const render::RayTracing3D& ray_tracing = {}, bool path_traced = false,
            const std::optional<render::MeshBlendSettings>& mesh_blend = std::nullopt);
    void set_particle_processes(ParticleProcessSource processes) {
        processes_ = std::move(processes);
    }
    void set_override_materials(ShaderMaterialSource materials) {
        override_materials_ = std::move(materials);
    }
    void set_tick_seconds(double seconds) { tick_seconds_ = seconds; }
    void set_splats(SplatSource splats) { splats_ = std::move(splats); }
    void set_ies(IesSource ies) { ies_ = std::move(ies); }
    [[nodiscard]] Result<void> draw();

    [[nodiscard]] const std::vector<Problem>& problems() const noexcept { return problems_; }
    [[nodiscard]] std::size_t meshes() const noexcept {
        std::size_t total = 0;
        for (const Draw& draw : draws_) {
            total += draw.multi ? draw.transforms.size() : 1U;
        }
        return total;
    }
    [[nodiscard]] std::size_t lights() const noexcept { return lights_; }
    [[nodiscard]] std::size_t meshes_kept() const noexcept { return shared_.size(); }
    [[nodiscard]] std::size_t lods_drawn() const noexcept { return lods_drawn_; }
    [[nodiscard]] std::size_t clusters_drawn() const noexcept { return clusters_drawn_; }
    [[nodiscard]] std::size_t cluster_triangles_drawn() const noexcept {
        return cluster_triangles_drawn_;
    }
    [[nodiscard]] std::size_t clusters_culled() const noexcept { return clusters_culled_; }
    [[nodiscard]] std::size_t cluster_pages() const noexcept { return cluster_pages_; }
    [[nodiscard]] std::size_t cluster_pages_pending() const noexcept {
        return cluster_pages_pending_;
    }
    [[nodiscard]] std::size_t virtual_tiles() const noexcept { return virtual_tiles_; }
    [[nodiscard]] std::size_t virtual_tiles_baked() const noexcept { return virtual_tiles_baked_; }
    [[nodiscard]] std::size_t out_of_range() const noexcept { return out_of_range_; }
    [[nodiscard]] std::size_t occluded() const noexcept { return occluded_; }
    [[nodiscard]] const OcclusionBuffer& occlusion_buffer() const noexcept {
        return occlusion_buffer_;
    }

private:
    std::optional<CameraView> view_;
    std::string frame_generator_;
    ClusterStreamingSettings cluster_streaming_;
    ClusterStreamPool stream_pool_;
    double probe_update_speed_ = 15.0;
    std::uint32_t ggx_samples_ = 32;
    int max_anisotropy_ = 8;
    bool frame_generation_ = false;
    bool cluster_culling_ = true;
    bool sync_cluster_streaming_ = false;
    bool any_gpu_feedback_drawn_ = false;
    bool persistent_supported_ = true;
    struct Local {
        Vec3 position;
        Quat rotation;
        Vec3 scale;
    };
    struct Shared {
        render::MeshId id = render::MeshId::None;
        std::uint64_t used = 0;
        Vec3 center;
        Bounds box;
        std::vector<SurfaceLod> lods;
    };
    struct Cached {
        Primitive primitive;
        std::string key;
    };
    enum class DrawKind : std::uint8_t {
        Shape,
        Model,
        MultiMesh,
        Piece,
        Csg,
        Spline,
        GridMap,
        Foliage,
        Impostor,
        Particle,
        Hair,
        GpuParticle,
        Terrain,
    };
    struct DrawKey {
        entt::entity entity = entt::null;
        DrawKind kind = DrawKind::Shape;
        std::uint32_t part = 0;
        std::uint32_t surface = 0;
        std::uint32_t extra = 0;

        friend bool operator==(const DrawKey&, const DrawKey&) = default;
    };
    struct DrawKeyHash {
        std::size_t operator()(const DrawKey& key) const noexcept {
            std::size_t h = std::hash<std::uint64_t>{}(
                static_cast<std::uint64_t>(entt::to_integral(key.entity)));
            const auto mix = [&](std::uint64_t v) {
                h ^= std::hash<std::uint64_t>{}(v) + 0x9e3779b97f4a7c15ULL + (h << 6U) + (h >> 2U);
            };
            mix(static_cast<std::uint64_t>(key.kind));
            mix(key.part);
            mix(key.surface);
            mix(key.extra);
            return h;
        }
    };
    struct PersistentDraw {
        render::MaterialId material_id = render::MaterialId::None;
        render::MeshInstanceId instance_id = render::MeshInstanceId::None;
        render::Material3D material;
        render::MeshId mesh = render::MeshId::None;
        bool multi = false;
        std::array<float, 16> transform{};
        std::optional<std::array<float, 16>> previous;
        std::vector<render::Mat4> transforms;
        std::vector<render::Mat4> previous_transforms;
        bool had_previous = false;
        std::uint32_t layers = 1;
        render::ShadowCasting shadows = render::ShadowCasting::On;
        std::uint32_t lod = 0;
        float lod_bias = 1.0F;

        render::MeshInstanceId shadow_instance_id = render::MeshInstanceId::None;
        render::MeshId shadow_mesh = render::MeshId::None;
        std::array<float, 16> shadow_transform{};
        std::optional<std::array<float, 16>> shadow_previous;
        bool shadow_had_previous = false;
        std::uint32_t shadow_layers = 1;
        std::uint32_t shadow_lod = 0;
        float shadow_lod_bias = 1.0F;
    };
    struct Draw {
        DrawKey key;
        render::MeshId mesh = render::MeshId::None;
        std::array<float, 16> transform{};
        bool multi = false;
        std::vector<render::Mat4> transforms;
        std::vector<render::Mat4> previous_transforms;
        render::Material3D material;
        std::uint32_t layers = 1;
        render::ShadowCasting shadows = render::ShadowCasting::On;
        entt::entity entity = entt::null;
        std::optional<std::array<float, 16>> previous;
        const std::vector<SurfaceLod>* lods = nullptr;
        Bounds box;
        float lod_bias = 1.0F;
        std::uint32_t lod = 0;
        std::string cut;
        render::MeshId shadow_mesh = render::MeshId::None;
        render::ClusterMeshId cluster_mesh = render::ClusterMeshId::None;
        render::ClusterDrawView cluster_view{};
        render::MeshInstanceId persistent = render::MeshInstanceId::None;
        render::MeshInstanceId shadow_persistent = render::MeshInstanceId::None;
        bool hidden = false;
    };
    void clear_persistent_draws();
    void destroy_persistent_draw(PersistentDraw& entry);
    void destroy_shadow_persistent(PersistentDraw& entry);
    void disambiguate_draw_keys();
    void apply_mesh_blend(const world::World& world, const render::MeshBlendSettings& settings,
                          bool sync_materials);
    void sync_persistent_draw(Draw& draw, bool sync_final_state);
    void sync_persistent_draws(bool sync_final_state, bool prune);
    void sync_persistent_material(const Draw& draw);
    void pick_lods(const Vec3& camera_position, const std::array<float, 16>& camera,
                   const std::array<float, 16>& projection, float width, float threshold_pixels,
                   float cluster_threshold_pixels, bool cut = true,
                   const CameraView* culled = nullptr, bool allow_gpu_clusters = true,
                   std::uint32_t non_less_depth_layers = 0, std::uint32_t keep_all_faces_layers = 0,
                   std::uint32_t keep_all_clusters_layers = 0);
    struct Clustered {
        std::shared_ptr<const ClusterHierarchy> hierarchy;
        ClusterStreamSurfaceId stream_id = ClusterStreamSurfaceId::None;
        std::vector<render::Vertex3D> vertices;
        Bounds box;
        render::ClusterMeshId gpu_mesh = render::ClusterMeshId::None;
        std::uint64_t uploaded_revision = 0;
        std::uint64_t used = 0;
        bool gpu_feedback_drawn = false;
        bool gpu_upload_failed = false;
    };
    struct Cut {
        std::string clustered;
        world::Affine3D place;
        Bounds box;
        std::vector<std::uint32_t> clusters;
        std::vector<render::Vertex3D> vertices;
        std::unordered_map<std::uint32_t, std::uint32_t> cluster_bases;
        std::size_t triangles = 0;
        render::MeshId id = render::MeshId::None;
        std::uint64_t used = 0;
        std::vector<std::uint32_t> seen;
        std::size_t seen_triangles = 0;
        render::MeshId seen_id = render::MeshId::None;
        std::unordered_map<std::uint32_t, std::uint64_t> timeouts;
        std::optional<render::ClusterDrawView> last_gpu_view;
        bool has_cut = false;
        bool ignore_occlusion = false;
    };
    [[nodiscard]] const ClusterHierarchy& active_hierarchy(const Clustered& clustered) const;
    [[nodiscard]] bool ensure_paged_cluster_mesh(Clustered& clustered, entt::entity entity);
    void refresh_stream_stats() noexcept;
    void keep_clusters(Clustered& clustered, entt::entity entity, ClusterHierarchy hierarchy,
                       bool streaming);
    Result<bool> replace_paged_cut(Cut& cut, const ClusterHierarchy& active,
                                   std::vector<std::uint32_t> chosen);
    void stream_clusters();
    void destroy_cuts(bool unused_only);
    void cut_clusters(Draw& draw, const Vec3& camera_position, float pixels_per_unit,
                      float threshold_pixels, const CameraView* culled,
                      bool allow_gpu_clusters = true, std::uint32_t non_less_depth_layers = 0,
                      std::uint32_t keep_all_faces_layers = 0,
                      std::uint32_t keep_all_clusters_layers = 0);
    void cull_clusters(Draw& draw, Cut& cut, const ClusterView& cluster_view,
                       const CameraView& camera, bool skip_occlusion = false,
                       bool keep_all_faces = false, bool keep_all_clusters = false);
    void hide_out_of_range(const world::World& world, const Vec3& camera_position,
                           const std::function<Vec3(entt::entity)>& origin);
    void cull_occluded(const world::World& world, const world::Tree3D& tree, const CameraView& view,
                       const world::Camera3D& lens, float width, float height,
                       const render::OcclusionCulling& settings,
                       std::uint32_t non_less_depth_layers = 0);
    [[nodiscard]] std::unordered_map<render::MeshId, Bounds> mesh_boxes() const;

    struct ProbeKey {
        std::array<float, 16> transform{};
        Vec3 size;
        Vec3 origin_offset;
        float max_distance = 0.0F;
        std::uint32_t cull_mask = 0;
        bool interior = false;
        bool enable_shadows = false;

        friend bool operator==(const ProbeKey&, const ProbeKey&) = default;
    };
    struct ProbeSlot {
        std::uint32_t cube = 0;
        std::optional<ProbeKey> drawn;
    };
    [[nodiscard]] Result<void> reflect(const world::World& world, Frame3D& frame,
                                       render::Color clear,
                                       const render::ReflectionAtlasSettings& settings,
                                       render::RenderMethod method, bool force_cpu_cuts = false);

    struct Embedded {
        render::TextureId id = render::TextureId::None;
        std::uint64_t used = 0;
    };
    struct PoseKey {
        std::vector<ClipSample> clips;
        std::optional<world::Skeleton3D> skeleton;

        friend bool operator==(const PoseKey&, const PoseKey&) = default;
    };
    struct Skinned {
        render::MeshId id = render::MeshId::None;
        std::uint64_t used = 0;
        std::vector<world::Affine3D> joints;
        std::vector<float> shape_weights;
        Bounds box;
        std::vector<SurfaceLod> lods;
        std::shared_ptr<const SoftBodyPose> soft;
        std::vector<int> torn;
        std::shared_ptr<const FleshPose> flesh;
        float flesh_at = 0.0F;
        render::SkinId skin = render::SkinId::None;
        bool on_cpu = false;
        std::vector<Bounds> joint_boxes;
        Bounds unweighed;
        bool has_unweighed = false;
        std::vector<Vec3> reach;
    };

    Result<render::MeshId> mesh_for(const world::World& world, entt::entity entity,
                                    const Primitive& primitive);
    Result<render::MeshId> kept_mesh(const std::string& key,
                                     const std::vector<render::Vertex3D>& vertices,
                                     const std::vector<std::uint32_t>& indices,
                                     const std::vector<SurfaceLod>& lods = {});
    render::MaterialTexture model_texture(const std::string& path, const SourceModel& source,
                                          int image, const world::Surface3D& standard,
                                          entt::entity entity, const std::string& field,
                                          bool srgb = false,
                                          render::MipMode mip_mode = render::MipMode::Linear);
    void add_model(const world::World& world, entt::entity entity, const world::Model3D& instance,
                   const world::Affine3D& place,
                   const std::function<world::Affine3D(entt::entity)>& global,
                   render::ShadowCasting casting, float interpolation);
    render::Material3D surface_material(const SurfaceMaterial& from, entt::entity entity,
                                        const std::string& model_field);
    void add_piece(const world::World& world, entt::entity entity, const world::Model3D& instance,
                   const world::Affine3D& place, render::ShadowCasting casting);
    void add_csg(const world::World& world, const world::Tree3D& tree, entt::entity root,
                 const world::Affine3D& place, std::uint32_t cull_mask);
    void add_multimesh(const world::World& world, entt::entity entity, const world::Affine3D& place,
                       const std::function<world::Affine3D(entt::entity)>& global,
                       std::uint32_t cull_mask, float interpolation);
    void add_foliage(const world::World& world, entt::entity entity, const world::Affine3D& place,
                     const std::function<world::Affine3D(entt::entity)>& global,
                     const world::Affine3D& camera, std::uint32_t cull_mask, float interpolation);
    void add_impostor(entt::entity entity, const world::FoliageType& type, const Bounds& box,
                      const world::Affine3D& placed, const world::Affine3D& camera,
                      std::uint32_t layers, render::ShadowCasting casting);
    void add_spline_mesh(const world::World& world, entt::entity entity,
                         const std::function<world::Affine3D(entt::entity)>& global,
                         std::uint32_t cull_mask);
    void add_gridmap(const world::World& world, entt::entity entity, const world::Affine3D& place,
                     std::uint32_t cull_mask);
    void face_camera(const world::Surface3D& standard, const world::Affine3D& place,
                     Draw& draw) const;
    struct ParticlePiece {
        const MeshData* mesh = nullptr;
        const ModelSurface* surface = nullptr;
        world::Affine3D place;
        SurfaceMaterial material;
    };
    bool particle_pieces(const world::World& world, entt::entity entity, const std::string& path,
                         std::string_view field, std::vector<ParticlePiece>& pieces,
                         std::shared_ptr<const Model>& model, std::string_view no_mesh);
    void add_particles(const world::World& world, entt::entity entity, const world::Affine3D& place,
                       const world::Affine3D& camera, std::uint32_t cull_mask, float interpolation);
    void add_hair(const world::World& world, const world::Tree3D& tree, entt::entity entity,
                  std::uint32_t cull_mask, float interpolation);
    void hair_mesh(const std::string& key, entt::entity entity,
                   std::span<const render::Vertex3D> vertices,
                   std::span<const std::uint32_t> indices, const render::Material3D& material,
                   std::uint32_t layers, render::ShadowCasting casting,
                   std::string_view where = "/components/Hair3D/groom");
    void add_fluid(const world::World& world, entt::entity entity, std::uint32_t cull_mask,
                   const render::Scene3D& scene);
    void add_grains(const world::World& world, entt::entity entity, std::uint32_t cull_mask);
    void add_water(const world::WaterBody& body, std::uint32_t cull_mask, double time);
    void add_gpu_particles(const world::World& world, entt::entity entity,
                           const world::Affine3D& place, const CameraView& view,
                           std::uint32_t cull_mask, float interpolation);
    void add_terrain(const world::World& world, entt::entity entity, const world::Affine3D& place,
                     const world::Affine3D& camera, const world::Camera3D& lens);
    void prepare_virtual_textures(const world::World& world, const world::Tree3D& tree,
                                  const std::function<world::Affine3D(entt::entity)>& global);
    struct FrameVirtualTexture {
        entt::entity entity = entt::null;
        world::VirtualTexture3D settings;
        VirtualTextureLayout layout;
        std::vector<VirtualDecal> decals;
        int baked = 0;
    };
    struct VirtualTextureTiles {
        std::uint64_t content = 0;
        std::uint64_t generation = 0;
        std::uint64_t seen = 0;
        struct Tile {
            VirtualTileImages images;
            std::uint64_t used = 0;
        };
        std::map<VirtualTile, Tile> tiles;
    };
    VirtualTile resident_tile(FrameVirtualTexture& frame, VirtualTextureTiles& tiles,
                              VirtualTile want, const VirtualGround& ground);
    render::MaterialTexture kept_texture(const std::string& key, const render::Image& image);
    Result<render::MeshId> soft_mesh(const std::string& key, const Primitive& primitive,
                                     std::shared_ptr<const SoftBodyPose> pose);
    Result<render::MeshId> cloth_mesh(const std::string& key, const ModelSurface& surface,
                                      const std::shared_ptr<const SoftBodyPose>& pose,
                                      std::size_t moved);
    Result<render::MeshId> skinned_mesh(const std::string& key, const ModelSurface& surface,
                                        const std::vector<world::Affine3D>& joints,
                                        const std::vector<float>& shape_weights,
                                        const std::shared_ptr<const FleshPose>& flesh = nullptr,
                                        std::size_t flesh_surface = 0, float flesh_at = 1.0F);
    static void measure_skin(Skinned& skinned, const ModelSurface& surface);
    Result<render::MeshId> skin_on_device(const std::string& key, Skinned& skinned,
                                          const ModelSurface& surface,
                                          const std::vector<world::Affine3D>& joints,
                                          const std::vector<float>& shape_weights);

    struct Lit {
        std::shared_ptr<const LightmapData> data;
        const LightmapUnwrap* unwrap = nullptr;
        std::string mesh;
        std::string key;
        render::LightmapShading shading;
        bool reported = false;
    };
    struct ProbeSource {
        std::shared_ptr<const LightmapData> data;
        world::Affine3D transform;
        float exposure = 1.0F;
    };
    struct Captured {
        std::array<std::array<float, 3>, 9> sh{};
        double time = 0.0;
        std::uint64_t used = 0;
    };
    struct KeptLightmap {
        SourceLightmap source;
        render::TextureId texture = render::TextureId::None;
        std::string problem;
        std::uint64_t version = 0;
        std::uint64_t used = 0;
    };
    struct MeshHash {
        std::string hash;
        std::uint64_t used = 0;
    };
    struct LitSource {
        std::string key;
        std::function<void(std::vector<render::Vertex3D>&, std::vector<std::uint32_t>&)> make;
    };
    void find_lightmaps(const world::World& world, float exposure,
                        const std::function<world::Affine3D(entt::entity)>& global);
    void add_decals(const world::World& world, const world::Tree3D& tree,
                    const std::function<world::Affine3D(entt::entity)>& global,
                    std::uint32_t cull_mask, float exposure, render::Decals3D& out);
    std::shared_ptr<const PipelineFile>
    load_pipeline(const world::World& world, entt::entity camera, bool record_problems = true);
    struct EffectLayers {
        std::uint32_t mesh_pass = 0;
        std::uint32_t non_less_depth = 0;
        std::uint32_t keep_all_faces = 0;
        std::uint32_t keep_all_clusters = 0;
    };
    EffectLayers add_effects(const world::World& world, entt::entity camera,
                             const std::shared_ptr<const PipelineFile>& file,
                             render::RenderMethod method, Frame3D& frame);
    void add_splats(const world::World& world, const world::Tree3D& tree,
                    const std::function<world::Affine3D(entt::entity)>& global,
                    std::uint32_t cull_mask, render::Splats3D& out);
    void add_fog_volumes(const world::World& world, const world::Tree3D& tree,
                         const std::function<world::Affine3D(entt::entity)>& global,
                         std::uint32_t cull_mask, std::vector<render::FogVolume3D>& out);
    render::LightmapCapture capture(entt::entity entity, const Vec3& center);
    const render::LightmapShading* lit_surface(entt::entity entity, std::uint32_t part,
                                               const LitSource& source, std::uint32_t first,
                                               std::uint32_t count, render::MeshId& mesh,
                                               bool with_lods = false,
                                               const std::vector<SurfaceLod>** lods = nullptr);
    void destroy_lightmaps(bool unused_only);

    struct KeptVoxelGI;
    struct VoxelObject;
    void trace_voxel_gis(const world::World& world, const world::Tree3D& tree,
                         const std::function<world::Affine3D(entt::entity)>& global,
                         const Environment& env, render::VolumetricFog3D& fog);
    const VoxelObject& voxel_object(const world::World& world, entt::entity entity);
    void destroy_voxel_gis();

    render::RenderDevice* device_;
    TextureSource textures_;
    ModelSource models_;
    LightmapSource lightmaps_;
    VoxelGISource voxel_gi_source_;
    ImageSource images_;
    std::unordered_map<entt::entity, std::unique_ptr<KeptVoxelGI>> voxel_gis_;
    struct Bent {
        std::string from;
        std::shared_ptr<const BentMesh> mesh;
        std::uint64_t version = 0;
        std::uint64_t used = 0;
    };
    std::unordered_map<entt::entity, Bent> bent_;
    std::uint64_t bent_version_ = 0;
    std::unordered_map<entt::entity, std::unique_ptr<VoxelObject>> voxel_objects_;
    render::TextureId voxel_atlas_ = render::TextureId::None;
    std::uint32_t voxel_atlas_width_ = 0;
    std::uint32_t voxel_atlas_height_ = 0;
    std::vector<std::pair<entt::entity, std::uint64_t>> voxel_atlas_key_;
    std::uint64_t voxel_gi_versions_ = 0;
    std::unordered_map<std::string, KeptLightmap> kept_lightmaps_;
    std::map<std::pair<entt::entity, std::uint32_t>, Lit> lit_;
    std::unordered_map<std::string, MeshHash> mesh_hashes_;
    std::uint64_t lightmap_versions_ = 0;
    std::vector<ProbeSource> probe_sources_;
    std::unordered_map<entt::entity, Captured> captured_;
    std::unordered_map<std::string, std::pair<Vec3, std::uint64_t>> model_centers_;
    double capture_time_ = 0.0;
    std::unordered_map<std::string, Embedded> embedded_;
    std::unordered_map<entt::entity, Local> before_;
    std::unordered_map<entt::entity, PoseKey> before_poses_;
    std::unordered_map<std::string, Skinned> skinned_;
    std::vector<render::Vertex3D> skinned_vertices_;
    struct ParticleMesh {
        render::MeshId id = render::MeshId::None;
        std::size_t vertices = 0;
        std::uint64_t used = 0;
    };
    std::unordered_map<std::string, ParticleMesh> particle_meshes_;
    struct GpuParticles3D {
        render::Particles3DId id = render::Particles3DId::None;
        std::uint64_t serial = 0;
        std::uint32_t amount = 0;
        std::uint64_t next = 0;
        std::uint64_t used = 0;
    };
    std::unordered_map<entt::entity, GpuParticles3D> gpu_particles_;
    ParticleProcessSource processes_;
    ShaderMaterialSource override_materials_;
    struct KeptPipeline {
        asset::Handle<json::Value> asset;
        std::uint64_t version = 0;
        std::shared_ptr<const PipelineFile> file;
        std::string error;
    };
    std::map<std::string, KeptPipeline, std::less<>> pipelines_;
    SplatSource splats_;
    IesSource ies_;
    struct Projector {
        std::shared_ptr<const render::Image> texture;
        std::shared_ptr<const render::IesProfile> ies;
        float spot_angle = 0.0F;
        std::shared_ptr<const render::Image> image;
        bool used = false;
    };
    std::vector<Projector> projectors_;
    void add_projectors(const world::World& world, const std::vector<entt::entity>& entities,
                        double time, std::vector<render::Light3D>& lights);
    std::optional<render::Material3D> override_material(const world::World& world,
                                                        entt::entity entity,
                                                        const world::Model3D& instance,
                                                        bool& shadows_disabled);
    double tick_seconds_ = 1.0 / 60.0;
    world::Affine3D camera_place_;
    Vec3 render_origin_{};
    Vec3 drawn_origin_{};
    std::uint64_t hzb_origin_revision_ = 0;
    std::unordered_map<std::string, std::pair<MeshData, std::uint64_t>> particle_shapes_;
    std::vector<render::Vertex3D> particle_vertices_;
    std::unordered_map<entt::entity, Cached> cached_;
    std::unordered_map<std::string, Shared> shared_;
    std::vector<Draw> draws_;
    std::unordered_map<DrawKey, PersistentDraw, DrawKeyHash> persistent_draws_;
    std::unordered_map<DrawKey, std::vector<render::Mat4>, DrawKeyHash> drawn_multi_;
    std::size_t lods_drawn_ = 0;
    std::size_t clusters_drawn_ = 0;
    std::size_t cluster_triangles_drawn_ = 0;
    std::size_t clusters_culled_ = 0;
    std::size_t cluster_pages_ = 0;
    std::size_t cluster_pages_pending_ = 0;
    std::unordered_map<std::string, Clustered> clustered_;
    std::unordered_map<std::string, Cut> cuts_;
    OccluderScene occluder_scene_;
    OcclusionBuffer occlusion_buffer_;
    std::map<std::pair<entt::entity, std::size_t>, std::uint64_t> occlusion_timeouts_;
    std::size_t occluded_ = 0;
    std::size_t out_of_range_ = 0;
    std::vector<FrameVirtualTexture> frame_virtual_textures_;
    std::map<std::pair<entt::entity, entt::entity>, VirtualTextureTiles> virtual_texture_tiles_;
    std::set<std::tuple<entt::entity, entt::entity, VirtualTile>> drawn_tiles_;
    std::size_t virtual_tiles_ = 0;
    std::size_t virtual_tiles_baked_ = 0;
    std::map<std::pair<entt::entity, std::size_t>, std::array<float, 16>> drawn_;
    std::optional<double> drawn_time_;
    std::vector<Problem> problems_;
    render::TextureId atlas_ = render::TextureId::None;
    std::uint32_t atlas_size_ = 0;
    std::uint32_t atlas_cubes_ = 0;
    std::unordered_map<entt::entity, ProbeSlot> probe_slots_;
    std::uint64_t frame_ = 0;
    std::size_t lights_ = 0;
    entt::entity exposure_entity_ = entt::null;
    std::uint64_t exposure_version_ = 0;
    double exposure_time_ = 0.0;
};

}
