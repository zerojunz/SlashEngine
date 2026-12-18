// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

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

// The 3D world: Transform3D trees (world/tree3d.hpp), meshes
// (Model3D with a primitive mesh and a Surface3D, or a glTF model), the current
// Camera3D, the SunLight3D, PointLight3D and SpotLight3D lights and the Environment3D,
// turned into a frame's render::Scene3D and mesh draws (render/mesh.hpp). canvas::CanvasRenderer
// draws them under the canvas.
namespace slash::scene3d {

// The camera the world is seen through: the first Camera3D
// with current set in tree order, else the first one; null with none.
[[nodiscard]] entt::entity current_camera(const world::World& world, const world::Tree3D& tree);

// What a camera sees: the world to its space and its space to clip space, with reversed depth.
// The grid, in meters, a double-precision build's render origin snaps to (Renderer::render_origin).
inline constexpr real_t kRenderOriginGrid = 1024;
// The render origin for a camera at eye: zero in single-precision builds, else eye rounded to the
// nearest kRenderOriginGrid meters on each axis.
[[nodiscard]] Vec3 render_origin_for(Vec3 eye);

struct CameraView {
    std::array<float, 16> view{};
    std::array<float, 16> projection{};
    world::Affine3D eye; // where the camera is: view undone
};

// The view through a camera at global for a target of aspect width over height: its
// transform orthonormalized and moved by h_offset and v_offset, and its projection
// spanning fov (or size) across the axis keep_aspect names. The same bits on every platform.
[[nodiscard]] CameraView camera_view(const world::Camera3D& camera, const world::Affine3D& global,
                                     float aspect);
// The view from a headset's eye: placed at eye and seeing the
// field of view whose edges' tangents are left, right, down and up (render::frustum), with the
// current camera's near and far, 0.05 and 4000 without one.
[[nodiscard]] CameraView eye_view(const world::World& world, const world::Affine3D& eye, float left,
                                  float right, float down, float up);

// Something that couldn't draw, such as a mesh whose texture is missing: path is the JSON
// Pointer of the bad value in the entity, e.g. "/components/Surface3D/albedo_texture".
struct Problem {
    entt::entity entity = entt::null;
    std::string path;
    std::string message;
};

// The background a frame clears to, the sky and fog, the light every lit pixel gets and
// reflects and what happens to colors after, from the first Environment3D made
// (Environment3D's docs) and the CameraLens camera uses (camera_attributes);
// clear is the project's clear color.
struct Environment {
    render::Color background;
    render::Sky3D sky; // with no texture made yet and no lights
    // The sky's light for ambient light and reflections, from the material sky_material names.
    render::Radiance3D radiance;
    // The entity's sky material, read when the background or the sky's light uses it.
    render::SkyKind sky_material = render::SkyKind::None;
    render::Fog3D fog;
    render::Ssao3D ssao; // with the default settings, which the project's replace
    render::Ssr3D ssr;   // the same
    render::VolumetricFog3D volumetric_fog; // the same
    render::Sdfgi3D sdfgi;
    std::array<float, 3> ambient{0.0F, 0.0F, 0.0F}; // sRGB
    float ambient_energy = 1.0F;
    render::PostProcess post;     // with no color correction texture made yet
    std::string color_correction; // its project path, or ""
    // The texture the sky material samples: its project path, or "", how it filters and the
    // field that names it, e.g. "/components/SkyPanorama/panorama".
    std::string sky_texture;
    render::Filter sky_filter = render::Filter::Linear;
    std::string sky_texture_field;
    entt::entity entity = entt::null; // the Environment3D, if there is one
    // The entity whose CameraLens the camera uses, or entt::null, and its
    // exposure_multiplier (times its sensitivity's normalization with physical light units): the
    // background, the sky (and so its light) and post's auto exposure have it already, and the
    // frame's lights, the sky's suns and emission take it too.
    entt::entity attributes = entt::null;
    float exposure = 1.0F;
    std::vector<Problem> problems; // such as more than one sky material
};
[[nodiscard]] Environment environment(const world::World& world, render::Color clear,
                                      entt::entity camera = entt::null);
// The environment of the first Environment3D made, before any camera's attributes, which is the
// one environment bakes take (a BakedLighting3D's).
[[nodiscard]] Environment world_environment(const world::World& world, render::Color clear);

// Whether the world's lights, backgrounds and emission use physical light units: lux,
// lumens and nits, with lights tinted by their color temperature. canvas::set_settings sets it from
// rendering.physical_light_units.
void set_physical_light_units(world::World& world, bool on);
[[nodiscard]] bool physical_light_units(const world::World& world);

// The entity whose CameraLens a camera uses: the camera's own, else the first Environment3D's;
// entt::null when neither has one.
[[nodiscard]] entt::entity camera_attributes(const world::World& world, entt::entity camera);

// The lights of the world that shine, as a frame's lights: those visible in the tree whose
// sky_mode isn't "sky_only", placed by global, the directional ones first, each kind in tree
// order and at most render::kMaxDirectionalLights3D and render::kMaxClusteredLights3D. With
// entities, each light's entity, in the same order.
[[nodiscard]] std::vector<render::Light3D>
lights(const world::World& world, const world::Tree3D& tree,
       const std::function<world::Affine3D(entt::entity)>& global,
       std::vector<entt::entity>* entities = nullptr);

// The suns a sky shows: the DirectionalLight3Ds visible in the tree whose sky_mode
// isn't "light_only", in tree order, at most render::kMaxSkyLights.
[[nodiscard]] std::vector<render::SkyLight>
sky_lights(const world::World& world, const world::Tree3D& tree,
           const std::function<world::Affine3D(entt::entity)>& global);

// A texture made on the device, and its size.
struct SourceTexture {
    render::TextureId id = render::TextureId::None;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};
// Textures a material or the environment samples, made on the device by project path and filter.
using TextureSource =
    std::function<Result<SourceTexture>(const std::string& path, render::Filter filter)>;

struct LightmapData;
struct SoftBodyPose; // slash/scene3d/soft_body.hpp
struct FleshPose;    // slash/scene3d/flesh.hpp
struct LightmapUnwrap;

// A baked lightmap loaded by its .lightmap.json file's project path (lightmap.hpp), with the
// texels of its .hdr file: a reload of either gives new ones, and its texture is made again.
struct SourceLightmap {
    std::shared_ptr<const LightmapData> data;
    std::shared_ptr<const render::HdrImage> texels;
};
// The lightmaps BakedLighting3D's light_data names, loaded by project path.
using LightmapSource = std::function<Result<SourceLightmap>(const std::string& path)>;

struct VoxelGIData;

// The cells a VoxelLighting3D's data names (a .voxellight.json file, voxel_gi.hpp), loaded by
// project path: a reload gives new ones, and their light is injected again.
using VoxelGISource =
    std::function<Result<std::shared_ptr<const VoxelGIData>>(const std::string& path)>;

// The images loaded by project path that the CPU reads, as moving meshes' materials plotted into
// VoxelGIs: a reload gives new ones.
using ImageSource =
    std::function<Result<std::shared_ptr<const render::Image>>(const std::string& path)>;

// The IES profiles PointLight3D's and SpotLight3D's light_ies names, loaded by project path.
using IesSource =
    std::function<Result<std::shared_ptr<const render::IesProfile>>(const std::string& path)>;

// The Gaussian splats a Splat3D's splats names, loaded by project path (splats.hpp).
using SplatSource =
    std::function<Result<std::shared_ptr<const render::GaussianSplats>>(const std::string& path)>;

// A model loaded by project path, and its version: a reload raises it, and its meshes are made
// again.
struct SourceModel {
    std::shared_ptr<const Model> model;
    std::uint64_t version = 0;
};
// The models Model3D's mesh names, loaded by project path.
using ModelSource = std::function<Result<SourceModel>(const std::string& path)>;

// The meshes of a world that can't draw, in the order their entities were made: an entity with
// more than one primitive mesh, a Model3D with none or with both a model and a primitive
// mesh, and unsupported settings (a torus whose radii are equal). With the world's file reader
// set, each model is read and checked as check_model does, and the bone names of Skeleton3Ds,
// skeleton modifiers and bone attachments against the models they follow. CSG shapes that can't
// be made (check_csg), path followers that can't follow (world::check_paths), GridMaps whose
// cells can't be made (check_gridmaps), terrains (check_terrains), LightmapGIs
// (check_lightmaps), soft bodies (check_soft_bodies), Destructible3Ds (check_destructibles),
// StreamedScene3Ds (check_streaming) and GaussianSplat3Ds (check_splats) come after.
[[nodiscard]] std::vector<Problem> check_meshes(const world::World& world);

// The same in a parsed scene file, each at its JSON Pointer in the file. Prefabs and instanced
// scenes are read with reader. A scene that doesn't load has none: world::validate_scene reports
// why.
[[nodiscard]] std::vector<json::ValidationError>
check_meshes(const world::ComponentRegistry& components, const json::Value& scene,
             const world::FileReader& reader);

// The material a Model3D's material_override or a compositor effect names, as
// ShaderMaterialSource reads it: a Surface3D's file, or a spatial or compositor material, its
// shader made on the device and its params' values and the time
// filled in.
struct OverrideMaterial {
    std::optional<world::Surface3D> standard; // a .standard_material.json file's
    render::ShaderType type = render::ShaderType::Spatial;
    render::ShaderId shader = render::ShaderId::None;
    std::array<std::array<float, 4>, 32> constants{};
    // Its texture params' project paths by slot, "" for white, and how each is sampled:
    // "inherit" samples linearly, as 3D textures do.
    struct Texture {
        std::string path;
        bool repeat = false;
        std::string filter = "inherit";
    };
    std::array<Texture, render::kSpatialShaderTextures> textures{};
    // Its render modes, and whether its shader writes ALPHA (transparent) or
    // ALPHA_SCISSOR_THRESHOLD (cut out).
    render::BlendMode blend = render::BlendMode::Mix;
    render::CullMode cull = render::CullMode::Back;
    bool unshaded = false;
    bool fog_disabled = false;
    bool shadows_disabled = false;
    render::Transparency transparency = render::Transparency::Disabled;
};
// Reads a material_override's file with the Model3D's material_params, at time seconds of
// game time. Errors about a param name it as "material_params/<name>: ...".
using ShaderMaterialSource = std::function<Result<OverrideMaterial>(
    const std::string& path, const std::map<std::string, json::Value>& params, double time)>;

// A Surface3D as the render device takes it, its textures made by textures. A texture
// that can't load is left out, with a problem.
[[nodiscard]] render::Material3D material(const world::Surface3D& standard,
                                          const TextureSource& textures,
                                          std::vector<Problem>& problems,
                                          entt::entity entity = entt::null);

// What the 3D world adds to a frame.
struct Frame3D {
    entt::entity camera = entt::null;
    render::Scene3D scene;
    render::Color clear; // the Environment3D's background, or the clear color
    // The passes the frame's pipeline file turns off, for apply_pipeline_passes once the
    // project's settings are in the scene.
    std::map<std::string, bool> pipeline_passes;
};

// Draws a world's meshes through a render device, keeping their meshes on the device between
// frames: meshes of equal settings share one, each model's meshes and images are made once, and
// a mesh no entity used last frame goes. Static meshes a BakedLighting3D baked take their ambient
// light, and their baked lights' light, from its lightmap, and dynamic ones their ambient light
// from its light probes, eased as they move. In the clustered renderer, the
// other meshes take ambient light and reflections from the VoxelGIs their bounds touch, whose
// cells the lights are injected into again whenever they change, and into whose light the
// dynamic meshes in their boxes are plotted again whenever they move or change (their materials'
// textures read through images).
class Renderer {
public:
    Renderer(render::RenderDevice& device, TextureSource textures, ModelSource models = {},
             LightmapSource lightmaps = {}, VoxelGISource voxel_gis = {}, ImageSource images = {});
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;

    // Remembers every Transform3D, and the animations each model plays, so frames between ticks
    // can place entities and pose models part of the way from where they were to where they are.
    // Call it just before each tick.
    void before_tick(const world::World& world);

    // Sees the next frames through view instead of the current camera's own, as a headset's eye
    // sees through an XRCamera3D (XRInterface::get_transform_for_view and
    // get_projection_for_view); the current camera still picks the environment, its cull mask and
    // its LOD settings. nullopt goes back to the camera's view.
    void set_view(const std::optional<CameraView>& view) { view_ = view; }
    // Whether frames keep their prepass for frame generation (render::Scene3D::frame_generation),
    // their meshes given the transforms they were drawn at in the last frame, as with use_taa.
    void set_frame_generation(bool on) { frame_generation_ = on; }
    // Gives the meshes of each entity with an enabled MeshBlend3D its blend, from the profiles of
    // the frame's settings (render::Scene3D::mesh_blend, once the project's are in it): call it
    // after prepare. Each entity is its own blend id, or its group's; a profile the settings
    // don't have is a problem and its meshes don't blend.
    void apply_mesh_blend(const world::World& world, const render::MeshBlendSettings& settings);
    // The game's frame generator those frames are made with (render::Scene3D::frame_generator);
    // empty for the engine's own.
    void set_frame_generator(std::string name) { frame_generator_ = std::move(name); }
    // Whether virtualized surfaces leave out of the camera's draw the clusters it can't see (out
    // of view, seen from behind, or hidden by occluders). A path-traced frame turns it off, since
    // its paths see every cluster; frames with ray-traced effects or SDFGI never cull them.
    void set_cluster_culling(bool on) { cluster_culling_ = on; }
    // How virtualized surfaces' cluster pages stream (project.json's rendering.virtual_geometry):
    // with a pool, each surface's hierarchy is kept as a page file and its groups' pages load as
    // the camera's cuts need them, up to the pool's size; without one, every page stays loaded.
    void set_cluster_streaming(const ClusterStreamingSettings& settings) {
        cluster_streaming_ = settings;
    }
    // How fast moving meshes' light from light probes follows them, a share a second
    // (rendering/lightmapping/probe_capture/update_speed, default 15).
    void set_probe_update_speed(double speed) { probe_update_speed_ = speed; }
    // The GGX samples the sky's radiance and reflection probes' cubes are blurred with
    // (rendering/reflections/sky_reflections/ggx_samples, render::Radiance3D::ggx_samples).
    void set_ggx_samples(std::uint32_t samples) { ggx_samples_ = samples; }

    // Where the last frame's world was drawn around: the frame's positions are relative to it,
    // so meshes, lights and the camera stay near the origin in the floats the device draws with.
    // In double-precision builds (slash::real_t is double) it is the camera's place rounded to
    // kRenderOriginGrid meters (camera-relative rendering); otherwise it is always zero.
    [[nodiscard]] Vec3 render_origin() const noexcept { return render_origin_; }

    // Works out the frame for a target of width by height pixels, interpolation of the way from
    // the transforms before the last tick to the current ones, its shadows drawn with shadows,
    // shown at time seconds of game time, over which auto exposure adapts and from which depth of
    // field's jitter is seeded, its depth of field blurred as depth_of_field says, its ambient
    // occlusion worked out as ssao says and its reflections as ssr says: nullopt when the world
    // has no camera, and nothing 3D draws. The mesh draws wait for draw(). In the clustered
    // renderer (method), the ReflectionProbes' cubes that need it are drawn here, in frames of
    // their own on the
    // device, into an atlas as reflection_atlas says; so call it before the frame begins. Its
    // VoxelGIs' cones are traced at high quality where voxel_gi_high_quality is set. With
    // use_taa, the frame is antialiased over time, its meshes given the transforms they were
    // drawn at in the last frame; so it is with
    // fsr2, which draws its 3D smaller and upscales it with FSR 2 (render::uses_fsr2 says when).
    // Its Decals' textures are sampled with decal_filter, and its volumetric fog's froxels are as
    // volumetric_fog says. A model's surfaces are drawn at the coarsest LOD that is off by no more
    // than mesh_lod_threshold pixels (rendering/mesh_lod/lod_change/threshold_pixels).
    // With occlusion on, meshes the OccluderInstance3Ds hide from the camera aren't drawn, though
    // they still cast shadows and show in reflection probes.
    // ray_tracing sets the frame's ray-traced effects, which devices that trace rays draw.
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
            const render::RayTracing3D& ray_tracing = {});
    // Where GpuEmitter3D's process materials load from, and the seconds a tick lasts, which
    // particles drawn between ticks are moved back by.
    void set_particle_processes(ParticleProcessSource processes) {
        processes_ = std::move(processes);
    }
    // Where MeshInstance3Ds' material_override files load from: without a source, they draw
    // with their own materials, and each is a problem.
    void set_override_materials(ShaderMaterialSource materials) {
        override_materials_ = std::move(materials);
    }
    void set_tick_seconds(double seconds) { tick_seconds_ = seconds; }
    // Where GaussianSplat3Ds' .ply files load from: without a source, they draw nothing, and
    // each is a problem.
    void set_splats(SplatSource splats) { splats_ = std::move(splats); }
    // Where lights' light_ies profiles load from: without a source, each is a problem.
    void set_ies(IesSource ies) { ies_ = std::move(ies); }
    // Draws the meshes prepare found into the frame begun with its scene.
    [[nodiscard]] Result<void> draw();

    // What the last prepare couldn't draw.
    [[nodiscard]] const std::vector<Problem>& problems() const noexcept { return problems_; }
    // The meshes and lights the last prepare found to draw, and the meshes kept on the device.
    [[nodiscard]] std::size_t meshes() const noexcept { return draws_.size(); }
    [[nodiscard]] std::size_t lights() const noexcept { return lights_; }
    [[nodiscard]] std::size_t meshes_kept() const noexcept { return shared_.size(); }
    // How many of the last prepare's draws are at a coarser LOD than their surface's own.
    [[nodiscard]] std::size_t lods_drawn() const noexcept { return lods_drawn_; }
    // How many clusters the last prepare's virtualized draws (Model3D.virtualized) cut
    // their surfaces into for the camera, and how many triangles those hold.
    [[nodiscard]] std::size_t clusters_drawn() const noexcept { return clusters_drawn_; }
    [[nodiscard]] std::size_t cluster_triangles_drawn() const noexcept {
        return cluster_triangles_drawn_;
    }
    // How many of those clusters the camera culled: out of view, seen from behind or occluded.
    [[nodiscard]] std::size_t clusters_culled() const noexcept { return clusters_culled_; }
    // With streaming, the cluster pages loaded across the virtualized surfaces cut in the last
    // frame, and those their cuts asked for that haven't loaded yet.
    [[nodiscard]] std::size_t cluster_pages() const noexcept { return cluster_pages_; }
    [[nodiscard]] std::size_t cluster_pages_pending() const noexcept {
        return cluster_pages_pending_;
    }
    // The runtime virtual texture tiles (VirtualTexture3D) the last prepare's terrains drew from,
    // and how many it baked.
    [[nodiscard]] std::size_t virtual_tiles() const noexcept { return virtual_tiles_; }
    [[nodiscard]] std::size_t virtual_tiles_baked() const noexcept { return virtual_tiles_baked_; }
    // How many of the last prepare's meshes their VisibilityRange3D hid at the camera's distance.
    [[nodiscard]] std::size_t out_of_range() const noexcept { return out_of_range_; }
    // How many of the last prepare's meshes the occluders hid from the camera.
    [[nodiscard]] std::size_t occluded() const noexcept { return occluded_; }
    // The occlusion buffer the last prepare cast, empty with occlusion off.
    [[nodiscard]] const OcclusionBuffer& occlusion_buffer() const noexcept {
        return occlusion_buffer_;
    }

private:
    std::optional<CameraView> view_;
    bool frame_generation_ = false;
    std::string frame_generator_;
    bool cluster_culling_ = true;
    ClusterStreamingSettings cluster_streaming_;
    double probe_update_speed_ = 15.0;
    std::uint32_t ggx_samples_ = 32;
    struct Local {
        Vec3 position;
        Quat rotation;
        Vec3 scale;
    };
    struct Shared {
        render::MeshId id = render::MeshId::None;
        std::uint64_t used = 0;       // the last frame that drew it
        Vec3 center;                  // the middle of its vertices' bounds, in its own space
        Bounds box;                   // its vertices' bounds, in its own space
        std::vector<SurfaceLod> lods; // a model surface's coarser LODs
    };
    struct Cached {
        Primitive primitive;
        std::string key;
    };
    struct Draw {
        render::MeshId mesh = render::MeshId::None;
        std::array<float, 16> transform{};
        render::Material3D material;
        std::uint32_t layers = 1;
        render::ShadowCasting shadows = render::ShadowCasting::On;
        entt::entity entity = entt::null; // the entity it draws
        // Where it was drawn in the last frame with TAA, when that was somewhere else.
        std::optional<std::array<float, 16>> previous;
        // A model surface's coarser LODs (kept in its Shared or Skinned), its mesh's bounds in its
        // own space and its Model3D's lod_bias, which pick the LOD it is drawn at.
        const std::vector<SurfaceLod>* lods = nullptr;
        Bounds box;
        float lod_bias = 1.0F;
        std::uint32_t lod = 0;
        // Its cut in cuts_, when its surface draws virtualized; its mesh is the cut's.
        std::string cut;
        // When the camera culled some of its cut's clusters: the whole cut, drawn into shadow
        // maps only, while mesh (the clusters the camera sees) is drawn without shadows.
        render::MeshId shadow_mesh = render::MeshId::None;
        // Every cluster of its cut culled, and it casts no shadow: it isn't drawn.
        bool hidden = false;
    };
    // Picks each draw's LOD for a camera at camera_position, seen
    // through projection at width pixels across with a threshold of threshold_pixels.
    // Virtualized draws are cut for the camera into clusters instead, unless cut is false (a
    // reflection probe's faces draw the camera's cut), and with culled, the clusters out of its
    // view, seen from behind or hidden by the occlusion buffer are left out of its draw.
    void pick_lods(const Vec3& camera_position, const std::array<float, 16>& projection,
                   bool orthogonal, float width, float threshold_pixels, bool cut = true,
                   const CameraView* culled = nullptr);
    // A virtualized surface's hierarchy, kept by its kept_mesh key, and one draw's cut of it:
    // the clusters chosen and a mesh of their triangles, made once with the surface's vertices and
    // given new indices (RenderDevice::update_mesh_indices) when the clusters change.
    // With streaming, the hierarchy is held by a streamer over its page file instead.
    struct Clustered {
        std::shared_ptr<const ClusterHierarchy> hierarchy;
        std::shared_ptr<ClusterStreamer> streamer;
        std::vector<render::Vertex3D> vertices;
        std::uint64_t used = 0;
        [[nodiscard]] const ClusterHierarchy& active() const {
            return streamer != nullptr ? streamer->hierarchy() : *hierarchy;
        }
    };
    struct Cut {
        std::string clustered;
        world::Affine3D place; // where its surface is drawn
        Bounds box;            // its surface's bounds, in its own space
        std::vector<std::uint32_t> clusters;
        std::size_t triangles = 0;
        render::MeshId id = render::MeshId::None;
        std::uint64_t used = 0;
        // The clusters of it the camera last saw, when it culled some, and their mesh.
        std::vector<std::uint32_t> seen;
        std::size_t seen_triangles = 0;
        render::MeshId seen_id = render::MeshId::None;
        // Each cluster's occlusion jitter timeout, as draws keep theirs, and whether its
        // Model3D ignores occlusion culling.
        std::unordered_map<std::uint32_t, std::uint64_t> timeouts;
        bool ignore_occlusion = false;
    };
    // Keeps a virtualized surface's hierarchy, as a streamer over its page file when streaming.
    void keep_clusters(Clustered& clustered, entt::entity entity, ClusterHierarchy hierarchy,
                       bool streaming);
    // Has each streamed surface cut this frame load the pages its cuts asked for.
    void stream_clusters();
    // Cuts a virtualized draw for a camera at camera_position (pixels_per_unit is the projection's
    // pixels across a unit at a unit's distance; 0 for an orthogonal one) and points it at the
    // cut's mesh.
    // Destroys the cuts' meshes, only those of cuts no draw used this frame when unused_only.
    void destroy_cuts(bool unused_only);
    void cut_clusters(Draw& draw, const Vec3& camera_position, float pixels_per_unit,
                      float threshold_pixels, const CameraView* culled);
    // Leaves out of a cut draw's camera draw the clusters the camera can't see.
    void cull_clusters(Draw& draw, Cut& cut, const ClusterView& cluster_view,
                       const CameraView& camera);
    // Leaves out the draws of entities whose VisibilityRange3D hides them at camera_position,
    // where origin places an entity's origin in the frame (render origin and all).
    void hide_out_of_range(const world::World& world, const Vec3& camera_position,
                           const std::function<Vec3(entt::entity)>& origin);
    // Casts the occlusion buffer for the camera from the world's occluders and leaves the meshes
    // it hides out of the camera's list, drawn only into shadow maps when they cast shadows.
    void cull_occluded(const world::World& world, const world::Tree3D& tree, const CameraView& view,
                       const world::Camera3D& lens, float width, float height,
                       const render::OcclusionCulling& settings);
    // The bounds of each mesh drawn this frame, in its own space.
    [[nodiscard]] std::unordered_map<render::MeshId, Bounds> mesh_boxes() const;

    // What a probe's cube was drawn from: it is drawn again when this changes.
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
    // Gives the frame its probes, drawing their cubes first where they need it.
    [[nodiscard]] Result<void> reflect(const world::World& world, Frame3D& frame,
                                       render::Color clear,
                                       const render::ReflectionAtlasSettings& settings,
                                       render::RenderMethod method);

    struct Embedded {
        render::TextureId id = render::TextureId::None;
        std::uint64_t used = 0;
    };
    // What poses a model: its clips and its Skeleton3D.
    struct PoseKey {
        std::vector<ClipSample> clips;
        std::optional<world::Skeleton3D> skeleton;

        friend bool operator==(const PoseKey&, const PoseKey&) = default;
    };
    // A skinned surface of one entity's model, moved by its joints into a mesh of its own.
    struct Skinned {
        render::MeshId id = render::MeshId::None;
        std::uint64_t used = 0;
        std::vector<world::Affine3D> joints; // what moved its vertices last
        std::vector<float> shape_weights;    // and its blend shapes' weights
        Bounds box;                          // its moved vertices' bounds
        std::vector<SurfaceLod> lods;        // its surface's coarser LODs
        // A soft body's mesh: the pose that moved its vertices last.
        std::shared_ptr<const SoftBodyPose> soft;
        std::vector<int> torn; // and the triangles its indices leave out
        // Flesh's: the pose that moved its skin last, and how far between its ticks.
        std::shared_ptr<const FleshPose> flesh;
        float flesh_at = 0.0F;
        // Skinned on the device (RenderDevice::gpu_skinning): its skin, or on_cpu where the
        // device couldn't take it, and what bounds its moved vertices, by its bones' boxes: each
        // joint's box of the rest vertices it weighs (empty, min
        // above max, where it weighs none), the box of those no joint weighs, and each blend
        // shape's largest offset along each axis.
        render::SkinId skin = render::SkinId::None;
        bool on_cpu = false;
        std::vector<Bounds> joint_boxes;
        Bounds unweighed;
        bool has_unweighed = false;
        std::vector<Vec3> reach;
    };

    Result<render::MeshId> mesh_for(const world::World& world, entt::entity entity,
                                    const Primitive& primitive);
    // A model's surface, a CSG root's or a BlockMap3D octant's, as a mesh on the device, made once
    // per key.
    // A model surface's LODs come with it, and are kept in its Shared.
    Result<render::MeshId> kept_mesh(const std::string& key,
                                     const std::vector<render::Vertex3D>& vertices,
                                     const std::vector<std::uint32_t>& indices,
                                     const std::vector<SurfaceLod>& lods = {});
    // A texture a model's material samples: a file through textures_, or an image inside it.
    // What can't be made is a problem at the entity's field.
    render::MaterialTexture model_texture(const std::string& path, const SourceModel& source,
                                          int image, const world::Surface3D& standard,
                                          entt::entity entity, const std::string& field);
    // place is where the entity is drawn, and global where others are, for its skeleton
    // modifiers' targets.
    void add_model(const world::World& world, entt::entity entity, const world::Model3D& instance,
                   const world::Affine3D& place,
                   const std::function<world::Affine3D(entt::entity)>& global,
                   render::ShadowCasting casting, float interpolation);
    // What a made mesh's surface is drawn with: its Surface3D, or its model's own
    // material, whose images that can't load are problems at the entity's model_field.
    render::Material3D surface_material(const SurfaceMaterial& from, entt::entity entity,
                                        const std::string& model_field);
    // A CSG root's result.
    // A FracturePiece3D's piece of its mesh, or a damaged Destructible3D's mesh.
    void add_piece(const world::World& world, entt::entity entity, const world::Model3D& instance,
                   const world::Affine3D& place, render::ShadowCasting casting);
    void add_csg(const world::World& world, const world::Tree3D& tree, entt::entity root,
                 const world::Affine3D& place, std::uint32_t cull_mask);
    // A ModelInstances3D's model at each instance.
    void add_multimesh(const world::World& world, entt::entity entity, const world::Affine3D& place,
                       const std::function<world::Affine3D(entt::entity)>& global,
                       std::uint32_t cull_mask, float interpolation);
    // A Foliage3D's instances: each its type's model, leaning in the wind and from characters,
    // faded out over its cull distance and drawn at its last LOD or as an impostor far away.
    void add_foliage(const world::World& world, entt::entity entity, const world::Affine3D& place,
                     const std::function<world::Affine3D(entt::entity)>& global,
                     const world::Affine3D& camera, std::uint32_t cull_mask, float interpolation);
    void add_impostor(entt::entity entity, const world::FoliageType& type, const Bounds& box,
                      const world::Affine3D& placed, const world::Affine3D& camera,
                      std::uint32_t layers, render::ShadowCasting casting);
    // A SplineMesh3D's model, bent along its path's curve and drawn where the path is.
    void add_spline_mesh(const world::World& world, entt::entity entity,
                         const std::function<world::Affine3D(entt::entity)>& global,
                         std::uint32_t cull_mask);
    // A BlockMap3D's octants.
    void add_gridmap(const world::World& world, entt::entity entity, const world::Affine3D& place,
                     std::uint32_t cull_mask);
    // Turns a draw placed at place to face the camera when standard is a billboard.
    void face_camera(const world::Surface3D& standard, const world::Affine3D& place,
                     Draw& draw) const;
    // A mesh drawn at each particle: one of its surfaces, where its part puts it, with what it is
    // made of.
    struct ParticlePiece {
        const MeshData* mesh = nullptr;
        const ModelSurface* surface = nullptr;
        world::Affine3D place;
        SurfaceMaterial material;
    };
    // The pieces of the mesh path names (a model file) or, for "", the entity's primitive mesh;
    // the entity's Surface3D takes the place of a model's materials. False, with a
    // problem at field (no_mesh where there is no mesh), when it can't draw.
    bool particle_pieces(const world::World& world, entt::entity entity, const std::string& path,
                         std::string_view field, std::vector<ParticlePiece>& pieces,
                         std::shared_ptr<const Model>& model, std::string_view no_mesh);
    // A Emitter3D's mesh at each of its particles, part of the way (interpolation) from
    // where they were before the last tick, placed by place with local_coords and turned toward
    // a camera at camera by a billboard material: one mesh per
    // surface on the device, its vertices made again each frame.
    void add_particles(const world::World& world, entt::entity entity, const world::Affine3D& place,
                       const world::Affine3D& camera, std::uint32_t cull_mask, float interpolation);
    // A Hair3D's groom: its strands as ribbons facing the camera, its cards as ribbons
    // facing the skin, or its fur as layers of shells over the skin, from where physics put its
    // guides (interpolation of the way from the step before) or, before physics steps them,
    // where the groom puts them; one mesh each on the device, made again each frame.
    void add_hair(const world::World& world, const world::Tree3D& tree, entt::entity entity,
                  std::uint32_t cull_mask, float interpolation);
    // One of add_hair's meshes, kept under key: made when its vertices are first seen or change
    // in number, refilled otherwise, and drawn with material.
    void hair_mesh(const std::string& key, entt::entity entity,
                   std::span<const render::Vertex3D> vertices,
                   std::span<const std::uint32_t> indices, const render::Material3D& material,
                   std::uint32_t layers, render::ShadowCasting casting,
                   std::string_view where = "/components/Hair3D/groom");
    // A Fluid3D: a liquid as the surface the camera sees (fluid_surface) with its spray as
    // discs, or every particle as a disc when its look's surface is off; a gas as discs blended
    // over what is behind, lit by the scene's first directional light through the smoke between
    // (world::fluid_transmittance). Meshes on the device, made again each frame.
    void add_fluid(const world::World& world, entt::entity entity, std::uint32_t cull_mask,
                   const render::Scene3D& scene);
    // A Grains3D: each grain (and its upres points) as a round disc facing the camera, with
    // its stretched glue as strands (grain_quads), or with its look's surface as one smooth
    // surface (grain_surface) textured as the model it filled. Made again each frame.
    void add_grains(const world::World& world, entt::entity entity, std::uint32_t cull_mask);
    // A body of water: its surface as a grid over its area (round the camera on an ocean) or a
    // strip along its river, each corner moved by its waves and ripples at time.
    void add_water(const world::WaterBody& body, std::uint32_t cull_mask, double time);
    // A GpuEmitter3D: its system on the device runs the steps it hasn't (or is made again from
    // those kept), then each draw pass's mesh is filled with a copy at every particle, drawn
    // between ticks interpolation of the way along, placed by place with local_coords and turned
    // toward the camera of view as transform_align and a billboard material say. None draws when
    // its visibility box is out of view.
    void add_gpu_particles(const world::World& world, entt::entity entity,
                           const world::Affine3D& place, const CameraView& view,
                           std::uint32_t cull_mask, float interpolation);
    // An Terrain3D's chunks for a camera at camera, as Terrain3D draws them.
    void add_terrain(const world::World& world, entt::entity entity, const world::Affine3D& place,
                     const world::Affine3D& camera, const world::Camera3D& lens);
    // The frame's VirtualTexture3Ds: their layouts around their entities and the decals under
    // them, which draw into their tiles only.
    void prepare_virtual_textures(const world::World& world, const world::Tree3D& tree,
                                  const std::function<world::Affine3D(entt::entity)>& global);
    struct FrameVirtualTexture {
        entt::entity entity = entt::null;
        world::VirtualTexture3D settings;
        VirtualTextureLayout layout;
        std::vector<VirtualDecal> decals;
        int baked = 0; // tiles baked this frame
    };
    // A virtual texture's tiles for one terrain, baked from it.
    struct VirtualTextureTiles {
        std::uint64_t content = 0; // a hash of what they were baked from
        std::uint64_t generation = 0;
        std::uint64_t seen = 0; // the frame that last drew from them
        struct Tile {
            VirtualTileImages images;
            std::uint64_t used = 0;
        };
        std::map<VirtualTile, Tile> tiles;
    };
    // The tile to draw in place of want: its deepest baked ancestor (or want), after baking the
    // root if it isn't and tiles toward want while the frame's budget lasts.
    VirtualTile resident_tile(FrameVirtualTexture& frame, VirtualTextureTiles& tiles,
                              VirtualTile want, const VirtualGround& ground);
    // An image the renderer makes, such as a terrain's normal map, as a texture on the device,
    // made once per key.
    render::MaterialTexture kept_texture(const std::string& key, const render::Image& image);
    // A soft body's primitive mesh with its vertices where physics put them, in world space, in a
    // mesh of its own refilled when the pose changes.
    Result<render::MeshId> soft_mesh(const std::string& key, const Primitive& primitive,
                                     std::shared_ptr<const SoftBodyPose> pose);
    // A model surface a Cloth3D simulates, its vertices where physics put them in the model's
    // space, in a mesh of its own refilled when the pose changes.
    Result<render::MeshId> cloth_mesh(const std::string& key, const ModelSurface& surface,
                                      const std::shared_ptr<const SoftBodyPose>& pose,
                                      std::size_t moved);
    // A surface's vertices moved by its blend shapes' weights, then by a skin's joints (none
    // for a surface no skin moves), in its entity's mesh on the device.
    // Flesh, where it is given, moves the skinned vertices by its surface's offsets, eased from
    // last tick's to this tick's by flesh_at.
    Result<render::MeshId> skinned_mesh(const std::string& key, const ModelSurface& surface,
                                        const std::vector<world::Affine3D>& joints,
                                        const std::vector<float>& shape_weights,
                                        const std::shared_ptr<const FleshPose>& flesh = nullptr,
                                        std::size_t flesh_surface = 0, float flesh_at = 1.0F);
    // Measures what bounds a surface's vertices as its skin moves them (Skinned's boxes).
    static void measure_skin(Skinned& skinned, const ModelSurface& surface);
    // Moves a skinned surface on the device: its mesh made from the rest vertices once, then
    // skin_mesh with the joints and shape weights.
    Result<render::MeshId> skin_on_device(const std::string& key, Skinned& skinned,
                                          const ModelSurface& surface,
                                          const std::vector<world::Affine3D>& joints,
                                          const std::vector<float>& shape_weights);

    // A mesh's place in a baked lightmap this frame, by its entity and model part.
    struct Lit {
        std::shared_ptr<const LightmapData> data;
        const LightmapUnwrap* unwrap = nullptr;
        std::string mesh; // the unwrap's hash
        std::string key;  // the lightmap file and its version
        render::LightmapShading shading;
        bool reported = false; // that its mesh changed since, this frame
    };
    // A lightmap whose light probes light moving meshes this frame: its BakedLighting3D's place,
    // and the camera's exposure over the one it was baked with.
    struct ProbeSource {
        std::shared_ptr<const LightmapData> data;
        world::Affine3D transform;
        float exposure = 1.0F;
    };
    // The light probes' light a moving mesh took, eased toward where it is at the
    // lightmap_probe_update_speed.
    struct Captured {
        std::array<std::array<float, 3>, 9> sh{};
        double time = 0.0;
        std::uint64_t used = 0;
    };
    struct KeptLightmap {
        SourceLightmap source;
        render::TextureId texture = render::TextureId::None;
        std::string problem; // why its texture couldn't be made
        std::uint64_t version = 0;
        std::uint64_t used = 0;
    };
    struct MeshHash {
        std::string hash;
        std::uint64_t used = 0;
    };
    // The source of a lit mesh: a key that stays while it does, and its vertices and indices
    // made as they were unwrapped (a model part's surfaces one after another).
    struct LitSource {
        std::string key;
        std::function<void(std::vector<render::Vertex3D>&, std::vector<std::uint32_t>&)> make;
    };
    // Loads the lightmaps the world's LightmapGIs name, makes their textures where they changed
    // and finds each lit mesh's place and the probes, for a camera of this exposure.
    void find_lightmaps(const world::World& world, float exposure,
                        const std::function<world::Affine3D(entt::entity)>& global);
    // The Decals the camera's cull_mask sees, in the order they were made, their textures read
    // through the image source and their emission times exposure. Those a device would refuse
    // are left out, as are those whose textures don't fit in the atlas with the ones before.
    void add_decals(const world::World& world, const world::Tree3D& tree,
                    const std::function<world::Affine3D(entt::entity)>& global,
                    std::uint32_t cull_mask, float exposure, render::Decals3D& out);
    // The frame's pipeline file (pipeline_of): the passes it turns off, and in the clustered
    // renderer its enabled effects after their code ran, their compositor materials read through
    // the override
    // material source. Those that can't draw are left out, with a problem.
    void add_effects(const world::World& world, entt::entity camera, render::RenderMethod method,
                     Frame3D& frame);
    // The GaussianSplat3Ds the camera's cull_mask sees, in the order they were made, their files
    // loaded through the splat source; those that can't load are left out, with a problem.
    void add_splats(const world::World& world, const world::Tree3D& tree,
                    const std::function<world::Affine3D(entt::entity)>& global,
                    std::uint32_t cull_mask, render::Splats3D& out);
    // The FogVolumes the camera's cull_mask sees, in the order they were made, each with the
    // FogVolumeLook on its entity; past render::kMaxFogVolumes they are left out and reported.
    void add_fog_volumes(const world::World& world, const world::Tree3D& tree,
                         const std::function<world::Affine3D(entt::entity)>& global,
                         std::uint32_t cull_mask, std::vector<render::FogVolume3D>& out);
    // The light probes' light for the entity's moving mesh, centered at center in the world:
    // set at once the first frame, then eased toward it; nothing where no probes hold it.
    render::LightmapCapture capture(entt::entity entity, const Vec3& center);
    // The lightmap of the entity's part, and its triangles from first, count of them, as a mesh
    // on the device with their lightmap UVs, made once; nullptr when it has none, or its mesh
    // changed since the bake, with a problem. A model's surface (with_lods) has LODs made from
    // those, after the unwrap; lods is set to them.
    const render::LightmapShading* lit_surface(entt::entity entity, std::uint32_t part,
                                               const LitSource& source, std::uint32_t first,
                                               std::uint32_t count, render::MeshId& mesh,
                                               bool with_lods = false,
                                               const std::vector<SurfaceLod>** lods = nullptr);
    void destroy_lightmaps(bool unused_only);

    // A VoxelLighting3D's cells and the light injected into them, as an atlas (voxel_gi.cpp).
    struct KeptVoxelGI;
    // The meshes a dynamic Model3D plots into the VoxelGIs it touches, and what they were
    // read from.
    struct VoxelObject;
    // Loads the cells of the world's VoxelGIs, injects the lights into those whose lights or
    // settings changed, plots the dynamic meshes in their boxes into their light where those or
    // it changed, puts their light in one atlas on the device and gives each draw the VoxelGIs its
    // bounds touch, at most two, and fog (when on) the first kMaxFogVoxelGIs, for a camera of
    // env's exposure.
    void trace_voxel_gis(const world::World& world, const world::Tree3D& tree,
                         const std::function<world::Affine3D(entt::entity)>& global,
                         const Environment& env, render::VolumetricFog3D& fog);
    // The entity's meshes as its VoxelGIs plot them, read again when its mesh, material, model or
    // their images change.
    const VoxelObject& voxel_object(const world::World& world, entt::entity entity);
    void destroy_voxel_gis();

    render::RenderDevice* device_;
    TextureSource textures_;
    ModelSource models_;
    LightmapSource lightmaps_;
    VoxelGISource voxel_gi_source_;
    ImageSource images_;
    std::unordered_map<entt::entity, std::unique_ptr<KeptVoxelGI>> voxel_gis_;
    // Each SplineMesh3D's bent model, with what it was bent from, its meshes' version and when it
    // last drew.
    struct Bent {
        std::string from;
        std::shared_ptr<const BentMesh> mesh;
        std::uint64_t version = 0;
        std::uint64_t used = 0; // the frame that last drew it
    };
    std::unordered_map<entt::entity, Bent> bent_;
    std::uint64_t bent_version_ = 0;
    std::unordered_map<entt::entity, std::unique_ptr<VoxelObject>> voxel_objects_;
    // The atlas of this frame's VoxelGIs' light, its size, and the VoxelGIs and versions in it.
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
    // The middle of each model's bounds, by model and version, and the last frame that used it.
    std::unordered_map<std::string, std::pair<Vec3, std::uint64_t>> model_centers_;
    double capture_time_ = 0.0;
    std::unordered_map<std::string, Embedded> embedded_;
    std::unordered_map<entt::entity, Local> before_;
    std::unordered_map<entt::entity, PoseKey> before_poses_;
    std::unordered_map<std::string, Skinned> skinned_;
    std::vector<render::Vertex3D> skinned_vertices_;
    // A Emitter3D surface's mesh on the device, its vertex count and the last frame that drew
    // it, by entity and surface; and the primitive meshes particles draw, by their settings.
    struct ParticleMesh {
        render::MeshId id = render::MeshId::None;
        std::size_t vertices = 0;
        std::uint64_t used = 0;
    };
    std::unordered_map<std::string, ParticleMesh> particle_meshes_;
    // A GpuEmitter3D's system on the device: the emitter's serial and amount it was made for,
    // the step it runs next and the last frame that drew it.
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
    // Pipeline files read through the world's assets, by project path, kept by version.
    struct KeptPipeline {
        std::uint64_t version = 0;
        std::shared_ptr<const PipelineFile> file;
    };
    std::map<std::string, KeptPipeline, std::less<>> pipelines_;
    SplatSource splats_;
    IesSource ies_;
    // Lights' projector textures with their IES profiles baked in, by what made them, kept while
    // frames use them.
    struct Projector {
        std::shared_ptr<const render::Image> texture;
        std::shared_ptr<const render::IesProfile> ies;
        float spot_angle = 0.0F; // a spot light's, 0 for an omni light's
        std::shared_ptr<const render::Image> image;
        bool used = false;
    };
    std::vector<Projector> projectors_;
    // Gives the frame's omni and spot lights their light_projector and light_ies, scrolled to
    // time.
    void add_projectors(const world::World& world, const std::vector<entt::entity>& entities,
                        double time, std::vector<render::Light3D>& lights);
    // The material in place of an entity's surfaces': its material_override's, else its
    // Surface3D's; nullopt for neither, or for an override that can't load, with a
    // problem. shadows_disabled says its material casts none.
    std::optional<render::Material3D> override_material(const world::World& world,
                                                        entt::entity entity,
                                                        const world::Model3D& instance,
                                                        bool& shadows_disabled);
    double tick_seconds_ = 1.0 / 60.0;
    world::Affine3D camera_place_; // where the current camera is, for billboards
    Vec3 render_origin_{};         // what the frame's positions are relative to (render_origin)
    Vec3 drawn_origin_{};          // render_origin_ when drawn_ was kept
    std::unordered_map<std::string, std::pair<MeshData, std::uint64_t>> particle_shapes_;
    std::vector<render::Vertex3D> particle_vertices_;
    std::unordered_map<entt::entity, Cached> cached_;
    std::unordered_map<std::string, Shared> shared_;
    std::vector<Draw> draws_;
    std::size_t lods_drawn_ = 0;
    std::size_t clusters_drawn_ = 0;
    std::size_t cluster_triangles_drawn_ = 0;
    std::size_t clusters_culled_ = 0;
    std::size_t cluster_pages_ = 0;
    std::size_t cluster_pages_pending_ = 0;
    std::unordered_map<std::string, Clustered> clustered_;
    std::unordered_map<std::string, Cut> cuts_;
    // Occlusion culling: the occluders' triangles, the depth buffer cast into them, each draw's
    // jitter timeout by its entity and place among the entity's draws, and how many it hid.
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
    // Where each entity's draws were drawn in the last frame with TAA, by the entity and the
    // draw's place among its draws.
    std::map<std::pair<entt::entity, std::size_t>, std::array<float, 16>> drawn_;
    // The time of the frame drawn before, for spatial shaders' vertex() in the motion prepass.
    std::optional<double> drawn_time_;
    std::vector<Problem> problems_;
    // The reflection probes' atlas, its cubes' size and count, and each probe's cube.
    render::TextureId atlas_ = render::TextureId::None;
    std::uint32_t atlas_size_ = 0;
    std::uint32_t atlas_cubes_ = 0;
    std::unordered_map<entt::entity, ProbeSlot> probe_slots_;
    std::uint64_t frame_ = 0;
    std::size_t lights_ = 0;
    // Auto exposure: the attributes it follows, the version of
    // its measure (0 for none) and the game time of the last frame.
    entt::entity exposure_entity_ = entt::null;
    std::uint64_t exposure_version_ = 0;
    double exposure_time_ = 0.0;
};

} // namespace slash::scene3d
