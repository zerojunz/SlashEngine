// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "checks.hpp"

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace slash::render::detail {

using Float4 = std::array<float, 4>;
using Float3 = std::array<float, 3>;

template <typename To, typename From>
[[nodiscard]] To same_bits(From value) {
    static_assert(sizeof(To) == sizeof(From));
    To out{};
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

inline constexpr std::size_t kMeshTextures = 11;

inline constexpr std::uint32_t kMeshUnshaded = 1;
inline constexpr std::uint32_t kMeshVertexColorAlbedo = 2;
inline constexpr std::uint32_t kMeshAlphaScissor = 4;
inline constexpr std::uint32_t kMeshEmissionTexture = 8;
inline constexpr std::uint32_t kMeshNormalMap = 16;
inline constexpr std::uint32_t kMeshSideCheck = 32;
inline constexpr std::uint32_t kMeshHasAlpha = 64;
inline constexpr std::uint32_t kMeshDisableFog = 128;
inline constexpr std::uint32_t kMeshLightmap = 256;
inline constexpr std::uint32_t kMeshLightmapCapture = 512;
inline constexpr std::uint32_t kMeshAlphaHash = 1024;
inline constexpr std::uint32_t kMeshAlbedoTextureSrgb = 2048;
inline constexpr std::uint32_t kMeshEmissionTextureSrgb = 4096;
inline constexpr std::uint32_t kMeshAlbedoTexture = 8192;
inline constexpr std::uint32_t kMeshMetallicTexture = 16384;
inline constexpr std::uint32_t kMeshRoughnessTexture = 32768;
inline constexpr std::uint32_t kMeshScatterTexture = 65536;
inline constexpr std::uint32_t kMeshCavityTexture = 131072;
inline constexpr std::uint32_t kMeshDetailNormal = 262144;

inline constexpr std::uint32_t kMeshTerrain = 1;
inline constexpr std::uint32_t kMeshTerrainDepthBlending = 2;
inline constexpr std::uint32_t kMeshTerrainVirtual = 4;
inline constexpr std::uint32_t kMeshTerrainNormals = 16;
inline constexpr std::uint32_t kMeshTerrainAlbedoSrgb = 256;

struct MeshCameraUniforms {
    Mat4 view_projection{};
    Mat4 previous_view_projection{};
    Float4 jitter{};
};
struct MeshInstanceUniforms {
    Mat4 model{};
    Mat4 normal_model{};
    Float4 uv1{};
    Float4 lightmap_uv{};
    Mat4 previous_model{};
};

struct MeshVoxelGIUniforms {
    std::array<Float4, 3> rows{};
    Float4 size{};
    Float4 params{};
    std::array<Float4, kMaxVoxelGILevels> levels{};
};

struct MeshSurfaceUniforms {
    Float4 albedo{};
    Float4 emission{};
    Float4 surface{};
    Float4 metallic_channel{};
    Float4 roughness_channel{};
    std::array<std::uint32_t, 4> options{};
    Float4 terrain_uv{};
    Float4 terrain_opacity{};
    Float4 lightmap{};
    std::array<Float4, 9> capture{};
    Float4 voxel_gi{};
    std::array<MeshVoxelGIUniforms, 2> voxel_gis{};
    Float4 subsurface{};
    Float4 transmittance{};
    Float4 look{};
    Float4 look_detail{};
};

[[nodiscard]] std::array<MaterialTexture, kMeshTextures>
mesh_texture_slots(const Material3D& material);
[[nodiscard]] Material3D without_virtual_ground(const Material3D& material);
[[nodiscard]] std::array<float, 2> mesh_texture_uv(const MeshSurfaceUniforms& surface,
                                                   std::size_t slot, std::array<float, 2> uv);
[[nodiscard]] inline bool mesh_texture_needed(const MeshSurfaceUniforms& surface,
                                              std::size_t slot) {
    if ((surface.options[3] & kMeshTerrain) != 0) {
        if ((surface.options[3] & kMeshTerrainVirtual) != 0) {
            return slot == 0 || slot == 2 || slot == 3 || slot == 7;
        }
        if (slot < 7) {
            return true;
        }
        return (surface.options[3] & (kMeshTerrainNormals << (slot - 7))) != 0;
    }
    const std::uint32_t flags = surface.options[0];
    switch (slot) {
    case 0:
        return (flags & kMeshAlbedoTexture) != 0;
    case 1:
        return (flags & kMeshMetallicTexture) != 0;
    case 2:
        return (flags & kMeshRoughnessTexture) != 0;
    case 3:
        return (flags & kMeshEmissionTexture) != 0;
    case 4:
        return (flags & kMeshNormalMap) != 0;
    case 6:
        return (flags & kMeshScatterTexture) != 0;
    case 7:
        return (flags & kMeshCavityTexture) != 0;
    case 8:
        return (flags & kMeshDetailNormal) != 0;
    default:
        return false;
    }
}

struct MeshLightUniforms {
    Float4 position{};
    Float4 direction{};
    Float4 color{};
    Float4 params{};
    Float4 shadow{};
};
static_assert(sizeof(MeshLightUniforms) == 80);
struct MeshSceneUniforms {
    Float4 camera{};
    Float4 ambient{};
    Float4 tonemap{};
    Float4 fog_color{};
    Float4 fog{};
    Float4 fog_depth{};
    Float4 sky{};
    std::array<Float4, 3> sky_rows{};
    Float4 cluster{};
    Float4 ssao{};
    std::array<Float4, 3> view_rows{};
    Float4 reflections{};
    Float4 voxel_gi{};
    Float4 decal_info{};
    Float4 screen{};
    std::array<Float4, 3> clip_rows{};
    Float4 volumetric_fog{};
    Float4 fog_volume{};
    std::array<MeshLightUniforms, kMaxLights3D> lights{};
};

struct MeshProbeUniforms {
    std::array<Float4, 3> rows{};
    Float4 extents{};
    Float4 offset{};
    Float4 ambient{};
    Float4 options{};
};
static_assert(sizeof(MeshProbeUniforms) == 112);

struct MeshDecalUniforms {
    std::array<Float4, 3> rows{};
    std::array<Float4, 4> rects{};
    Float4 modulate{};
    Float4 normal{};
    std::array<Float4, 3> normal_rows{};
    Float4 params{};
    std::array<std::uint32_t, 4> options{};
};
static_assert(sizeof(MeshDecalUniforms) == 224);
struct DecalAtlas;

struct MeshDirectionalShadowUniforms {
    std::array<Mat4, 4> matrices{};
    Float4 splits{};
    Float4 normal_bias{};
    Float4 params{};
    Float4 options{};
};
struct MeshPositionalShadowUniforms {
    Mat4 light{};
    std::array<Mat4, 6> faces{};
    std::array<Float4, 6> rects{};
    Float4 params{};
    Float4 position{};
};
inline constexpr std::size_t kVirtualShadowWords =
    kVirtualShadowLevels * kVirtualShadowPages * kVirtualShadowPages / 32;
struct MeshShadowUniforms {
    Float4 camera_z{};
    Float4 filters{};
    std::array<MeshDirectionalShadowUniforms, kMaxDirectionalShadows> directional{};
    std::array<MeshPositionalShadowUniforms, kMaxPositionalShadows> positional{};
    Float4 virtual_shadow{};
    std::array<std::array<std::uint32_t, 4>, kVirtualShadowWords / 4> virtual_mask{};
    std::array<std::array<std::uint32_t, 4>, kVirtualShadowWords / 8> virtual_first{};
};

struct MeshShadowPassUniforms {
    Mat4 view{};
    Mat4 projection{};
    Float4 options{};
};

static_assert(sizeof(MeshCameraUniforms) == 144);
static_assert(sizeof(MeshInstanceUniforms) == 224);
static_assert(sizeof(MeshVoxelGIUniforms) == 240);
static_assert(sizeof(MeshSurfaceUniforms) == 848);
static_assert(sizeof(MeshSceneUniforms) == 384 + (80 * kMaxLights3D));
static_assert(sizeof(MeshDirectionalShadowUniforms) == 320);
static_assert(sizeof(MeshPositionalShadowUniforms) == 576);
static_assert(sizeof(MeshShadowUniforms) ==
              32 + (320 * kMaxDirectionalShadows) + (576 * kMaxPositionalShadows) + 16 +
                  (4 * kVirtualShadowWords) + (2 * kVirtualShadowWords));
static_assert(sizeof(MeshShadowPassUniforms) == 144);

[[nodiscard]] float srgb_to_linear_exact(float value);

[[nodiscard]] Float3 camera_place(const Mat4& camera);
[[nodiscard]] MeshCameraUniforms mesh_camera_uniforms(const Scene3D& scene);
[[nodiscard]] MeshInstanceUniforms mesh_instance_uniforms(const Mat4& transform,
                                                          const Material3D& material);
[[nodiscard]] MeshInstanceUniforms
mesh_instance_uniforms(const Mat4& transform, const Material3D& material, const Mat4& previous);
[[nodiscard]] SpatialUniforms spatial_uniforms(const Mat4& view, const Mat4& projection,
                                               const MeshInstanceUniforms& instance,
                                               const Material3D& material, std::uint32_t width,
                                               std::uint32_t height);
[[nodiscard]] SpatialUniforms spatial_uniforms(const Scene3D& scene, const Mat4& transform,
                                               const Material3D& material, std::uint32_t width,
                                               std::uint32_t height, const Mat4& previous);
[[nodiscard]] MeshSurfaceUniforms mesh_surface_uniforms(const Material3D& material,
                                                        std::uint32_t layers);

template <class IsSrgb>
void apply_mesh_srgb_flags(MeshSurfaceUniforms& out, const Material3D& material, IsSrgb&& is_srgb) {
    if (material.terrain.enabled) {
        if (material.terrain.virtual_ground.texture != TextureId::None) {
            if (is_srgb(material.terrain.virtual_ground.texture)) {
                out.options[3] |= kMeshTerrainAlbedoSrgb;
            }
            return;
        }
        for (std::size_t i = 0; i < 4; ++i) {
            const TextureId id = material.terrain.layers.at(i).albedo_bump.texture;
            if (id != TextureId::None && is_srgb(id)) {
                out.options[3] |= kMeshTerrainAlbedoSrgb << i;
            }
        }
        return;
    }
    if (material.albedo_texture.texture != TextureId::None &&
        is_srgb(material.albedo_texture.texture)) {
        out.options[0] |= kMeshAlbedoTextureSrgb;
    }
    if (material.emission_texture.texture != TextureId::None &&
        is_srgb(material.emission_texture.texture)) {
        out.options[0] |= kMeshEmissionTextureSrgb;
    }
}
[[nodiscard]] inline MeshSurfaceUniforms traced_surface(MeshSurfaceUniforms surface) {
    if ((surface.options[0] & kMeshAlphaHash) != 0) {
        surface.options[0] &= ~(kMeshAlphaScissor | kMeshAlphaHash);
    }
    return surface;
}
[[nodiscard]] MeshSceneUniforms mesh_scene_uniforms(const Scene3D& scene);
[[nodiscard]] MeshLightUniforms mesh_light_uniforms(const Light3D& light, int shadow_slot,
                                                    int ray_slot = -1);
[[nodiscard]] std::size_t lights_drawn(const Scene3D& scene);

inline constexpr std::uint32_t kClusterSize = 32;
inline constexpr std::uint32_t kClusterSlices = 32;
struct LightClusters {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t tiles_across = 0;
    std::uint32_t tiles_down = 0;
    std::uint32_t words = 1;
    std::uint32_t decal_words = 0;
    float slices_per_depth = 0.0F;
    std::vector<MeshLightUniforms> lights;
    std::vector<std::uint32_t> sources;
    std::vector<MeshDecalUniforms> decals;
    std::uint32_t decal_count = 0;
    std::vector<std::uint32_t> cells;

    [[nodiscard]] Float4 uniform() const;
    [[nodiscard]] std::uint32_t stride() const;
};
[[nodiscard]] float far_plane(const Mat4& projection);
[[nodiscard]] LightClusters build_clusters(const Scene3D& scene, std::uint32_t width,
                                           std::uint32_t height,
                                           const DecalAtlas* decal_atlas = nullptr);

[[nodiscard]] float light_falloff(const MeshLightUniforms& light, const Float3& world);

[[nodiscard]] std::uint32_t range_mask(std::uint32_t word, std::uint32_t first, std::uint32_t end);

struct Bounds {
    Float3 low{};
    Float3 high{};
};
[[nodiscard]] Bounds mesh_bounds(std::span<const Vertex3D> vertices);

struct MeshDraw {
    MeshId mesh = MeshId::None;
    Mat4 transform{};
    Material3D material;
    std::uint32_t layers = 1;
    ShadowCasting shadows = ShadowCasting::On;
    Mat4 previous{};
    std::uint32_t lod = 0;
};

[[nodiscard]] std::vector<int> shadow_slots(const Scene3D& scene);
[[nodiscard]] std::vector<int> ray_shadow_slots(const Scene3D& scene);

struct AtlasRect {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct ShadowPass {
    bool positional = false;
    std::size_t light = 0;
    AtlasRect rect;
    MeshShadowPassUniforms uniforms;
    bool reverse_cull = false;
    std::uint32_t caster_mask = 0xFFFFFFFFU;
};

struct ShadowPlan {
    std::uint32_t directional_size = 0;
    std::uint32_t positional_size = 0;
    std::vector<ShadowPass> passes;
    std::unique_ptr<MeshShadowUniforms> uniforms = std::make_unique<MeshShadowUniforms>();
};
[[nodiscard]] ShadowPlan plan_shadows(const Scene3D& scene, std::uint32_t max_size,
                                      bool virtual_maps = true);

struct VirtualShadowHit {
    std::size_t level = 0;
    float u = 0.0F;
    float v = 0.0F;
    float reference = 0.0F;
    Float4 clamp{};
};
[[nodiscard]] std::optional<VirtualShadowHit> virtual_shadow_at(const MeshShadowUniforms& uniforms,
                                                                std::size_t slot,
                                                                const Float3& world,
                                                                const Float3& bias);
[[nodiscard]] std::array<double, 16> inverse_matrix(const Mat4& m);

[[nodiscard]] bool shadow_pass_eligible(const ShadowPass& pass, const MeshDraw& draw);
[[nodiscard]] bool shadow_pass_draws(const ShadowPass& pass, const MeshDraw& draw,
                                     const Bounds& bounds);
[[nodiscard]] CullMode shadow_cull(const ShadowPass& pass, const MeshDraw& draw);

[[nodiscard]] Float4 shadow_vertex(const MeshShadowPassUniforms& pass,
                                   const MeshInstanceUniforms& instance, const Vertex3D& vertex);
[[nodiscard]] Float4 shadow_clip(const MeshShadowPassUniforms& pass, const Float4& world);
[[nodiscard]] SpatialUniforms shadow_spatial_uniforms(const ShadowPass& pass, const MeshDraw& draw);

inline constexpr int kMeshDepthLayers = 16;

template <typename BoundsOf>
[[nodiscard]] std::vector<std::size_t>
mesh_draw_order(std::span<const MeshDraw> draws, const Scene3D& scene, const BoundsOf& bounds);
[[nodiscard]] float mesh_draw_depth(const MeshDraw& draw, const Bounds& bounds,
                                    const Scene3D& scene);

[[nodiscard]] Result<void> check_mesh_vertices(std::span<const Vertex3D> vertices);
[[nodiscard]] Result<void> check_mesh(std::span<const Vertex3D> vertices,
                                      std::span<const std::uint32_t> indices,
                                      std::span<const std::span<const std::uint32_t>> lods = {},
                                      std::span<const float> lod_distances = {});
struct IndexRange {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};
[[nodiscard]] std::vector<std::uint32_t>
mesh_index_buffer(std::size_t vertex_count, std::span<const std::uint32_t> indices,
                  std::span<const std::span<const std::uint32_t>> lods,
                  std::vector<IndexRange>& ranges);
[[nodiscard]] Result<void> check_lod(std::uint32_t lod, std::size_t lod_count);
[[nodiscard]] Result<void> check_lod_bias(float lod_bias);
[[nodiscard]] Result<void> check_mesh_update(std::span<const Vertex3D> vertices, std::size_t count);
[[nodiscard]] Result<void> check_mesh_indices(std::span<const std::uint32_t> indices,
                                              std::size_t vertex_count);
[[nodiscard]] Result<void> check_scene(const Scene3D& scene);
template <typename Known>
[[nodiscard]] Result<void> check_material_3d(const Material3D& material, TextureId target,
                                             const Known& known);
[[nodiscard]] Error unknown_mesh(MeshId mesh);
[[nodiscard]] Error no_scene();
[[nodiscard]] Error not_spatial_shader(ShaderId shader);
template <typename Known>
[[nodiscard]] Result<void> check_mesh_draw(bool has_scene, bool mesh_known, MeshId mesh,
                                           const Mat4& transform, const Material3D& material,
                                           TextureId target, const Known& known);

[[nodiscard]] Result<void> check_previous_transform(const std::optional<Mat4>& previous);

struct MeshCorner {
    Float4 clip{};
    Float3 world{};
    Float3 normal{};
    Float3 tangent{};
    Float3 binormal{};
    std::array<float, 2> uv{};
    Float4 color{};
    std::array<float, 2> uv2{};
    Float4 motion_clip{};
    Float4 previous_clip{};
};
[[nodiscard]] MeshCorner mesh_vertex(const MeshCameraUniforms& camera,
                                     const MeshInstanceUniforms& instance, const Vertex3D& vertex);
[[nodiscard]] MeshCorner mesh_vertex(const MeshCameraUniforms& camera,
                                     const MeshInstanceUniforms& instance, const Vertex3D& vertex,
                                     const Float3& previous);
struct GameCorner {
    Float3 world{};
    Float3 normal{};
    Float3 tangent{};
    Float3 binormal{};
    std::array<float, 2> uv{};
    std::array<float, 2> uv2{};
    Float4 color{};
};
[[nodiscard]] MeshCorner mesh_vertex(const MeshCameraUniforms& camera,
                                     const MeshInstanceUniforms& instance, const GameCorner& corner,
                                     const Float3& previous_world);

struct GameSurface {
    Float4 albedo{};
    Float4 material{};
    Float4 emission{};
    Float4 normal{};
};

struct GameLightInput {
    Float3 normal{};
    Float3 toward{};
    Float3 view{};
    Float3 color{};
    bool directional = false;
    float attenuation = 1.0F;
    float specular_amount = 1.0F;
    Float3 albedo{};
    float metallic = 0.0F;
    float roughness = 1.0F;
};

using GameLight = std::function<bool(const GameLightInput& light, Float3& diffuse, Float3& specular,
                                     float& alpha)>;

struct MeshPixel {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    Float3 world{};
    Float3 normal{};
    Float3 tangent{};
    Float3 binormal{};
    Float4 color{};
    std::array<float, 2> uv{0.0F, 0.0F};
    Float4 eye_iris_texel{1.0F, 1.0F, 1.0F, 1.0F};
    bool front = true;
    std::array<Float4, kMeshTextures> texels{white_texels()};
    Float3 lightmap{};
    const Image* voxel_gi = nullptr;
    std::optional<GameSurface> game{}; // NOLINT(readability-redundant-member-init): left out
    GameLight game_light{};            // NOLINT(readability-redundant-member-init): left out
    float alpha_hash = 0.0F;

    [[nodiscard]] static constexpr std::array<Float4, kMeshTextures> white_texels() {
        std::array<Float4, kMeshTextures> out{};
        out.fill({1.0F, 1.0F, 1.0F, 1.0F});
        return out;
    }
};
struct ShadowAtlas {
    std::span<const float> depths;
    std::uint32_t size = 0;

    [[nodiscard]] float compare(float u, float v, float reference) const;
    [[nodiscard]] float depth(float u, float v) const;
};
struct CubeImage;

struct MeshMaps {
    const MeshShadowUniforms* uniforms = nullptr;
    ShadowAtlas directional;
    ShadowAtlas positional;
    const CubeImage* radiance = nullptr;
    const LightClusters* clusters = nullptr;
    std::span<const float> ao;
    std::span<const float> ssr;
    std::uint32_t ao_width = 0;
    std::span<const MeshProbeUniforms> probes;
    const std::vector<CubeImage>* probe_cubes = nullptr;
    const DecalAtlas* decal_atlas = nullptr;
    std::span<const Float4> fog;
    std::span<const float> ray_shadows;
    std::span<const float> gi;
    std::span<const float> sdfgi;
    std::span<const float> restir;
    std::uint32_t restir_samples = 0;
};
[[nodiscard]] float ray_shadow(const MeshMaps& maps, std::size_t slot, std::uint32_t x,
                               std::uint32_t y);

struct FloatImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> rgba;
};
[[nodiscard]] Float4 sample_linear(const FloatImage& image, std::array<float, 2> uv);
[[nodiscard]] Float3 lightmap_light(const MeshSurfaceUniforms& surface, const FloatImage& image,
                                    std::array<float, 2> uv);
[[nodiscard]] Float3 capture_light(const MeshSurfaceUniforms& surface, const Float3& n);

struct VoxelGILight {
    Float4 ambient{};
    Float4 reflection{};
};
[[nodiscard]] VoxelGILight trace_voxel_gis(const MeshSurfaceUniforms& surface, bool high_quality,
                                           const Image& atlas, const Float3& world,
                                           const Float3& normal, const Float3& view,
                                           float roughness);

[[nodiscard]] MeshVoxelGIUniforms voxel_gi_uniforms(const VoxelGIProbe& probe);

[[nodiscard]] Float3 fog_voxel_gi_light(const MeshVoxelGIUniforms& gi, const Image& atlas,
                                        const Float3& world);

[[nodiscard]] std::optional<Float4> shade_mesh(const MeshSurfaceUniforms& surface,
                                               const MeshSceneUniforms& scene, const MeshMaps& maps,
                                               const MeshPixel& pixel,
                                               Float4* subsurface = nullptr);
struct EyeRefractResult {
    std::array<float, 2> sclera_uv{0.25F, 0.5F};
    std::array<float, 2> iris_uv{0.75F, 0.5F};
    std::array<float, 2> iris_xy_mm{0.0F, 0.0F};
    Float3 iris_normal{0.0F, 0.0F, 1.0F};
    float limbus_t = 1.0F;
    float pupil_mask = 0.0F;
    bool on_cornea = false;
};

[[nodiscard]] EyeRefractResult eye_refract_uvs(const MeshSurfaceUniforms& surface,
                                               const Float3& camera_pos, const Float3& world,
                                               const Float3& normal, const Float3& tangent,
                                               std::array<float, 2> uv);
[[nodiscard]] bool refract_dielectric(const Float3& direction, const Float3& normal, float ior,
                                      Float3& out_direction, bool entering = true);

struct PathSurface {
    Float3 base{};
    float alpha = 1.0F;
    float metallic = 0.0F;
    float roughness = 0.0F;
    Float3 normal{};
    Float3 emitted{};
    bool unshaded = false;
    bool skin_look = false;
    bool enamel_look = false;
    bool eye_dielectric = false;
    float eye_ior = 1.376F;
    float skin_roughness_2 = 0.25F;
    float skin_lobe_mix = 0.85F;
    float cavity_factor = 1.0F;
    float scatter_distance_m = 0.0F;
};
[[nodiscard]] std::optional<PathSurface> path_surface(const MeshSurfaceUniforms& surface,
                                                      const MeshPixel& pixel,
                                                      float view_distance = 0.0F);
struct LightResponse {
    Float3 diffuse{};
    Float3 specular{};
};
[[nodiscard]] LightResponse light_response(const Float3& n, const Float3& l, const Float3& v,
                                           const Float3& light_color, float attenuation,
                                           const Float3& f0, float roughness, float metallic,
                                           float specular_amount,
                                           const PathSurface* skin = nullptr);
struct LightReach {
    Float3 toward{};
    float distance = 0.0F;
    float attenuation = 1.0F;
};
[[nodiscard]] std::optional<LightReach> light_reach(const MeshLightUniforms& light,
                                                    const Float3& world);

[[nodiscard]] std::optional<Float4> mesh_normal_roughness(const MeshSurfaceUniforms& surface,
                                                          const MeshSceneUniforms& scene,
                                                          const MeshPixel& pixel);
[[nodiscard]] bool shadow_keeps(const MeshSurfaceUniforms& surface, const Float4& albedo_texel,
                                const Float4& color, float alpha_hash = 0.0F);
[[nodiscard]] float alpha_hash_value(const Float3& cell);
[[nodiscard]] float alpha_hash_threshold(const Float3& position, const Float3& dx, const Float3& dy,
                                         float hash_scale);

template <typename BoundsOf>
std::vector<std::size_t> mesh_draw_order(std::span<const MeshDraw> draws, const Scene3D& scene,
                                         const BoundsOf& bounds) {
    std::vector<std::size_t> order(draws.size());
    std::vector<float> depth(draws.size());
    for (std::size_t i = 0; i < draws.size(); ++i) {
        order[i] = i;
        depth[i] = mesh_draw_depth(draws[i], bounds(i), scene);
    }
    const float far =
        scene.projection[10] != 0.0F ? scene.projection[14] / scene.projection[10] : 0.0F;
    const auto layer = [&](std::size_t i) {
        if (!(far > 0.0F) || !std::isfinite(far)) {
            return 0;
        }
        return std::clamp(
            static_cast<int>(std::floor(depth[i] * static_cast<float>(kMeshDepthLayers) / far)), 0,
            kMeshDepthLayers - 1);
    };
    const auto blended = [&](std::size_t i) {
        return draws[i].material.transparency == Transparency::Alpha;
    };
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (blended(a) != blended(b)) {
            return !blended(a);
        }
        if (blended(a)) {
            return depth[a] > depth[b];
        }
        const int layer_a = layer(a);
        const int layer_b = layer(b);
        if (layer_a != layer_b) {
            return layer_a < layer_b;
        }
        if (draws[a].mesh != draws[b].mesh) {
            return draws[a].mesh < draws[b].mesh;
        }
        return depth[a] < depth[b];
    });
    return order;
}

template <typename Known>
Result<void> check_material_3d(const Material3D& material, TextureId target, const Known& known) {
    const auto finite = [](std::initializer_list<float> values) {
        return std::ranges::all_of(values, [](float value) { return std::isfinite(value); });
    };
    const auto& m = material;
    if (!finite({m.albedo[0],
                 m.albedo[1],
                 m.albedo[2],
                 m.albedo[3],
                 m.metallic,
                 m.roughness,
                 m.specular,
                 m.emission[0],
                 m.emission[1],
                 m.emission[2],
                 m.emission_energy,
                 m.normal_scale,
                 m.alpha_scissor_threshold,
                 m.uv1_scale[0],
                 m.uv1_scale[1],
                 m.uv1_offset[0],
                 m.uv1_offset[1],
                 m.lightmap.uv_rect[0],
                 m.lightmap.uv_rect[1],
                 m.lightmap.uv_rect[2],
                 m.lightmap.uv_rect[3],
                 m.lightmap.exposure,
                 m.rim,
                 m.rim_tint,
                 m.clearcoat,
                 m.clearcoat_roughness,
                 m.anisotropy,
                 m.subsurface,
                 m.transmittance_color[0],
                 m.transmittance_color[1],
                 m.transmittance_color[2],
                 m.transmittance_color[3],
                 m.transmittance_depth,
                 m.transmittance_boost})) {
        return make_error(ErrorCode::InvalidArgument, "a 3D material's numbers are finite");
    }
    for (const std::array<float, 3>& coefficient : m.capture.sh) {
        if (!finite({coefficient[0], coefficient[1], coefficient[2]})) {
            return make_error(ErrorCode::InvalidArgument,
                              "a 3D material's light probe capture is finite");
        }
    }
    if (const VoxelGIShading& gi = m.voxel_gi; gi.atlas != TextureId::None) {
        if (gi.count > gi.probes.size()) {
            return make_error(ErrorCode::InvalidArgument, "a 3D material traces at most " +
                                                              std::to_string(gi.probes.size()) +
                                                              " VoxelGIs");
        }
        for (std::size_t i = 0; i < gi.count; ++i) {
            const VoxelGIProbe& probe = gi.probes.at(i);
            if (!std::ranges::all_of(probe.to_cell, [](float v) { return std::isfinite(v); }) ||
                !finite({probe.energy, probe.bias, probe.normal_bias}) || probe.bias < 0.0F) {
                return make_error(ErrorCode::InvalidArgument,
                                  "a VoxelLighting3D's numbers are finite and its bias at least 0");
            }
            if (probe.levels == 0 || probe.levels > kMaxVoxelGILevels ||
                std::ranges::any_of(
                    probe.size, [](std::uint32_t v) { return v == 0 || v > kMaxVoxelGICells; })) {
                return make_error(ErrorCode::InvalidArgument,
                                  "a VoxelLighting3D has 1 to " +
                                      std::to_string(kMaxVoxelGILevels) + " levels and 1 to " +
                                      std::to_string(kMaxVoxelGICells) + " cells along each axis");
            }
        }
    }
    if (m.terrain.enabled) {
        if (m.terrain.resolution == 0 || m.terrain.resolution > kMaxTextureSize) {
            return make_error(ErrorCode::InvalidArgument,
                              "a terrain's resolution is 1 to " + std::to_string(kMaxTextureSize));
        }
        for (const TerrainLayer& layer : m.terrain.layers) {
            if (!finite({layer.uv_scale, layer.colormap_opacity}) || !(layer.uv_scale > 0.0F)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "a terrain layer's uv_scale is above 0 and its numbers finite");
            }
        }
    }
    if (m.shader != ShaderId::None) {
        if (m.terrain.enabled) {
            return make_error(ErrorCode::InvalidArgument,
                              "a 3D material drawn with a game's shader has no terrain shading");
        }
        for (const std::array<float, 4>& constant : m.shader_constants) {
            if (!finite({constant[0], constant[1], constant[2], constant[3]})) {
                return make_error(ErrorCode::InvalidArgument,
                                  "a 3D material's shader constants are finite");
            }
        }
    }
    for (const MaterialTexture& slot : mesh_texture_slots(m)) {
        if (slot.texture == TextureId::None) {
            continue;
        }
        if (!known(slot.texture)) {
            return unknown_texture(slot.texture);
        }
        if (slot.texture == target) {
            return target_in_use(slot.texture);
        }
    }
    return {};
}

template <typename Known>
Result<void> check_mesh_draw(bool has_scene, bool mesh_known, MeshId mesh, const Mat4& transform,
                             const Material3D& material, TextureId target, const Known& known) {
    if (!has_scene) {
        return no_scene();
    }
    if (!mesh_known) {
        return unknown_mesh(mesh);
    }
    if (!std::ranges::all_of(transform, [](float value) { return std::isfinite(value); })) {
        return make_error(ErrorCode::InvalidArgument, "a mesh's transform is finite");
    }
    return check_material_3d(material, target, known);
}

}
