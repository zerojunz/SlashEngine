// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/compositor.hpp"
#include "slash/render/material.hpp"
#include "slash/render/pipeline_order.hpp"
#include "slash/render/shader.hpp"
#include "slash/render/splats.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

// A mesh on the device. NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class MeshId : std::uint32_t { None = 0 };

// NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class MaterialId : std::uint32_t { None = 0 };

// NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class MeshInstanceId : std::uint32_t { None = 0 };

struct Vertex3D {
    std::array<float, 3> position{};
    std::array<float, 3> normal{0.0F, 1.0F, 0.0F};
    std::array<float, 4> tangent{1.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 2> uv{};
    std::array<std::uint8_t, 4> rgba{255, 255, 255, 255};
    std::array<float, 2> uv2{};
};

inline constexpr std::uint32_t kMaxMeshVertices = 1U << 24U;
inline constexpr std::uint32_t kMaxMeshIndices = 1U << 26U;
inline constexpr std::uint32_t kAutoLod = std::numeric_limits<std::uint32_t>::max();
inline constexpr std::uint32_t kMaxMeshLods = 16U;

struct LodView {
    std::array<float, 3> camera_pos{};
    float lod_scale = 0.0F;
    bool orthogonal = false;
};

[[nodiscard]] LodView make_lod_view(const std::array<float, 16>& camera,
                                    const std::array<float, 16>& projection, float width,
                                    float threshold_pixels);

[[nodiscard]] std::uint32_t pick_mesh_lod(const LodView& view, const std::array<float, 16>& model,
                                          const std::array<float, 3>& low,
                                          const std::array<float, 3>& high,
                                          std::span<const float> lod_distances, float lod_bias,
                                          std::uint32_t fixed_lod, std::uint32_t lod_count);

// NOLINTNEXTLINE(performance-enum-size)
enum class ClusterMeshId : std::uint32_t { None = 0 };

struct ClusterGroupDesc {
    std::array<float, 3> center{};
    float radius = 0.0F;
    float error = 0.0F;
    bool resident = true;
};

struct ClusterIndexRange {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
};

struct ClusterMeshPageUpdate {
    // NOLINTBEGIN(readability-redundant-member-init)
    std::span<const Vertex3D> vertices{};
    std::span<const std::uint32_t> indices{};
    std::span<const ClusterIndexRange> cluster_ranges{};
    std::span<const std::uint8_t> group_resident{};
    // NOLINTEND(readability-redundant-member-init)
};

struct ClusterDesc {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::array<float, 3> center{};
    float radius = 0.0F;
    std::array<float, 3> cone_apex{};
    std::array<float, 3> cone_axis{};
    float cone_cutoff = 1.0F;
    std::int32_t refined = -1;
    std::int32_t group = -1;
};

struct ClusterMeshDesc {
    // NOLINTBEGIN(readability-redundant-member-init)
    std::span<const Vertex3D> vertices{};
    std::span<const std::uint32_t> indices{};
    std::span<const ClusterGroupDesc> groups{};
    std::span<const ClusterDesc> clusters{};
    // NOLINTEND(readability-redundant-member-init)
    std::array<float, 3> low{};
    std::array<float, 3> high{};
};

struct ClusterDrawView {
    std::array<float, 3> camera{};
    float projection = 1.0F;
    float height = 1080.0F;
    float near = 0.05F;
    float threshold = 1.0F;
    float scale = 1.0F;
    std::array<std::array<float, 4>, 6> planes{};
    std::uint32_t plane_count = 0;
    bool cull_back_faces = false;
    bool enable_culling = false;
};

// A skin on the device (RenderDevice::create_skin). NOLINTNEXTLINE(performance-enum-size)
enum class SkinId : std::uint32_t { None = 0 };

struct SkinWeights {
    std::array<std::uint16_t, 8> joints{};
    std::array<float, 8> weights{};
};

struct SkinShape {
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 3>> normals;
    std::vector<std::array<float, 3>> tangents;
};

struct SkinDesc {
    std::span<const Vertex3D> vertices{};   // NOLINT(readability-redundant-member-init)
    std::span<const SkinWeights> weights{}; // NOLINT(readability-redundant-member-init)
    std::span<const SkinShape> shapes{};    // NOLINT(readability-redundant-member-init)
};

struct SkinJoint {
    std::array<float, 3> x{1.0F, 0.0F, 0.0F};
    std::array<float, 3> y{0.0F, 1.0F, 0.0F};
    std::array<float, 3> z{0.0F, 0.0F, 1.0F};
    std::array<float, 3> origin{};
};
[[nodiscard]] float mesh_lod_threshold(const json::Value& rendering);
struct OcclusionCulling {
    bool enabled = false;
    int rays_per_thread = 512;
    bool jitter = true;

    friend bool operator==(const OcclusionCulling&, const OcclusionCulling&) = default;
};
[[nodiscard]] OcclusionCulling occlusion_culling(const json::Value& rendering);
inline constexpr std::size_t kMaxDirectionalLights3D = 8;
inline constexpr std::size_t kMaxClusteredLights3D = 512;
inline constexpr std::size_t kMaxLights3D = 64;
inline constexpr std::size_t kMaxDirectionalShadows = 4;
inline constexpr std::size_t kMaxPositionalShadows = 16;

inline constexpr std::uint32_t kRenderLayers = 0xFFFFFU;

enum class CullMode : std::uint8_t {
    Back,
    Front,
    Disabled,
};

enum class Transparency : std::uint8_t {
    Disabled,
    Alpha,
    AlphaScissor,
    AlphaHash,
};

enum class TextureChannel : std::uint8_t { Red, Green, Blue, Alpha, Gray };

enum class LightType : std::uint8_t { Directional, Omni, Spot };

enum class ShadowCasting : std::uint8_t {
    Off,
    On,
    DoubleSided,
    ShadowsOnly,
};

enum class DirectionalShadowMode : std::uint8_t {
    Orthogonal,
    Parallel2Splits,
    Parallel4Splits,
    Virtual
};
inline constexpr std::size_t kVirtualShadowLevels = 4;
inline constexpr std::size_t kVirtualShadowPages = 16;
inline constexpr std::uint32_t kVirtualShadowBorder = 4;

enum class ShadowQuality : std::uint8_t {
    Hard,
    SoftVeryLow,
    SoftLow,
    SoftMedium,
    SoftHigh,
    SoftUltra
};
inline constexpr std::array<std::string_view, 6> kShadowQualityNames{
    "hard", "soft_very_low", "soft_low", "soft_medium", "soft_high", "soft_ultra"};

struct Image;

struct Light3D {
    LightType type = LightType::Directional;
    std::array<float, 3> color{1.0F, 1.0F, 1.0F};
    float energy = 1.0F;
    float specular = 0.5F;
    std::array<float, 3> position{};
    std::array<float, 3> direction{0.0F, 0.0F, -1.0F};
    float range = 5.0F;
    float attenuation = 1.0F;
    float spot_angle = 45.0F;
    float spot_attenuation = 1.0F;
    std::uint32_t cull_mask = 0xFFFFFFFFU;
    std::array<float, 3> up{0.0F, 1.0F, 0.0F};

    bool shadow = false;
    float shadow_bias = 0.1F;
    float shadow_normal_bias = 1.0F;
    float shadow_transmittance_bias = 0.05F;
    float shadow_opacity = 1.0F;
    bool shadow_reverse_cull_face = false;
    std::uint32_t shadow_caster_mask = 0xFFFFFFFFU;
    DirectionalShadowMode shadow_mode = DirectionalShadowMode::Parallel4Splits;
    std::array<float, 3> shadow_splits{0.1F, 0.2F, 0.5F};
    bool shadow_blend_splits = false;
    float shadow_fade_start = 0.8F;
    float shadow_max_distance = 100.0F;
    float shadow_pancake_size = 20.0F;
    bool baked = false;
    float volumetric_fog_energy = 1.0F;
    float indirect_energy = 1.0F;
    float size = 0.0F;
    std::shared_ptr<const Image> projector{}; // NOLINT(readability-redundant-member-init)
    std::array<float, 2> projector_offset{};

    bool operator==(const Light3D&) const = default;
};

struct ShadowSettings {
    std::uint32_t directional_size = 4096;
    ShadowQuality directional_quality = ShadowQuality::SoftLow;
    std::uint32_t positional_size = 4096;
    ShadowQuality positional_quality = ShadowQuality::SoftLow;
    bool use_physical_light_units = false;

    bool operator==(const ShadowSettings&) const = default;
};
[[nodiscard]] ShadowSettings shadow_settings_from_json(const json::Value& rendering);
[[nodiscard]] bool valid_shadow_atlas_size(std::uint32_t size);

// NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class TextureId : std::uint32_t { None = 0 };

struct Color {
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 1.0F;

    bool operator==(const Color&) const = default;
};

struct MaterialTexture {
    TextureId texture = TextureId::None;
    bool repeat = false;

    bool operator==(const MaterialTexture&) const = default;
};

enum class Tonemapper : std::uint8_t { Linear, Reinhard, Filmic, Aces, Agx };
inline constexpr std::array<std::string_view, 5> kTonemapperNames{"linear", "reinhard", "filmic",
                                                                  "aces", "agx"};

enum class GlowBlendMode : std::uint8_t { Additive, Screen, Softlight, Replace, Mix };
inline constexpr std::array<std::string_view, 5> kGlowBlendModeNames{"additive", "screen",
                                                                     "softlight", "replace", "mix"};

inline constexpr std::size_t kMaxGlowLevels = 7;

enum class BokehShape : std::uint8_t { Box, Hexagon, Circle };
inline constexpr std::array<std::string_view, 3> kBokehShapeNames{"box", "hexagon", "circle"};
enum class BokehQuality : std::uint8_t { VeryLow, Low, Medium, High };
inline constexpr std::array<std::string_view, 4> kBokehQualityNames{"very_low", "low", "medium",
                                                                    "high"};

struct DepthOfFieldSettings {
    BokehShape bokeh_shape = BokehShape::Hexagon;
    BokehQuality bokeh_quality = BokehQuality::Low;
    bool use_jitter = false;

    bool operator==(const DepthOfFieldSettings&) const = default;
};
[[nodiscard]] DepthOfFieldSettings depth_of_field_settings_from_json(const json::Value& value);

enum class SsaoQuality : std::uint8_t { VeryLow, Low, Medium, High, Ultra };
inline constexpr std::array<std::string_view, 5> kSsaoQualityNames{"very_low", "low", "medium",
                                                                   "high", "ultra"};

enum class SubsurfaceQuality : std::uint8_t { Disabled, Low, Medium, High };
inline constexpr std::array<std::string_view, 4> kSubsurfaceQualityNames{"disabled", "low",
                                                                         "medium", "high"};

struct SubsurfaceSettings {
    SubsurfaceQuality quality = SubsurfaceQuality::Low;
    float scale = 0.05F;
    float depth_scale = 0.01F;

    bool operator==(const SubsurfaceSettings&) const = default;
};
[[nodiscard]] SubsurfaceSettings subsurface_settings_from_json(const json::Value& value);

enum class MeshBlendQuality : std::uint8_t { Disabled, Low, Medium, High, Ultra };
inline constexpr std::array<std::string_view, 5> kMeshBlendQualityNames{"disabled", "low", "medium",
                                                                        "high", "ultra"};

enum class MeshBlendSizeRule : std::uint8_t { Min, Max, Average };
inline constexpr std::array<std::string_view, 3> kMeshBlendSizeRuleNames{"min", "max", "average"};

inline constexpr std::uint32_t kMaxMeshBlendDirections = 16;
inline constexpr std::uint32_t kMaxMeshBlendSteps = 32;
inline constexpr std::uint32_t kMaxMeshBlendRefine = 4;

enum class MeshBlendCurve : std::uint8_t { Linear, Smooth };
inline constexpr std::array<std::string_view, 2> kMeshBlendCurveNames{"linear", "smooth"};

enum class MeshBlendDebug : std::uint8_t { None, Seams, Slots, Sizes, Weight };
inline constexpr std::array<std::string_view, 5> kMeshBlendDebugNames{"none", "seams", "slots",
                                                                      "sizes", "weight"};

struct MeshBlendProfile {
    std::string name;
    float size = 0.1F;
    float sharpness = 1.0F;
    float noise = 0.3F;
    float bias = 0.0F;
    float strength = 1.0F;

    bool operator==(const MeshBlendProfile&) const = default;
};

struct MeshBlendSettings {
    MeshBlendQuality quality = MeshBlendQuality::Medium;
    std::uint32_t directions = 0;
    std::uint32_t steps = 0;
    std::uint32_t refine = 2;
    float strength = 1.0F;
    float slope_factor = 2.0F;
    float min_pixels = 1.5F;
    float max_pixels = 64.0F;
    float noise_tile = 0.25F;
    float noise_offset = 0.0F;
    float noise_fade = 0.5F;
    float fade_start = 0.0F;
    float fade_end = 0.0F;
    float depth_tolerance = 0.5F;
    MeshBlendSizeRule size_rule = MeshBlendSizeRule::Min;
    MeshBlendCurve curve = MeshBlendCurve::Smooth;
    bool frame_dither = true;
    MeshBlendDebug debug = MeshBlendDebug::None;
    std::vector<MeshBlendProfile> profiles = default_profiles();
    std::uint32_t frame = 0;

    [[nodiscard]] static std::vector<MeshBlendProfile> default_profiles();
    [[nodiscard]] const MeshBlendProfile* profile(std::string_view name) const;

    bool operator==(const MeshBlendSettings&) const = default;
};
[[nodiscard]] MeshBlendSettings mesh_blend_settings_from_json(const json::Value& value);

struct SsaoSettings {
    SsaoQuality quality = SsaoQuality::Medium;
    bool half_size = true;
    float adaptive_target = 0.5F;
    std::uint32_t blur_passes = 2;
    float fadeout_from = 50.0F;
    float fadeout_to = 300.0F;

    bool operator==(const SsaoSettings&) const = default;
};
[[nodiscard]] SsaoSettings ssao_settings_from_json(const json::Value& value);

struct Ssao3D {
    bool enabled = false;
    float radius = 1.0F;
    float intensity = 2.0F;
    float power = 1.5F;
    float detail = 0.5F;
    float horizon = 0.06F;
    float sharpness = 0.98F;
    float light_affect = 0.0F;
    float ao_channel_affect = 0.0F;
    SsaoSettings settings{};

    bool operator==(const Ssao3D&) const = default;
};

struct SsrSettings {
    bool half_size = true;

    bool operator==(const SsrSettings&) const = default;
};
[[nodiscard]] SsrSettings ssr_settings_from_json(const json::Value& value);

struct Ssr3D {
    bool enabled = false;
    std::uint32_t max_steps = 64;
    float fade_in = 0.15F;
    float fade_out = 2.0F;
    float depth_tolerance = 0.5F;
    SsrSettings settings{};

    bool operator==(const Ssr3D&) const = default;
};

struct PostProcess {
    Tonemapper tonemapper = Tonemapper::Linear;
    float exposure = 1.0F;
    float white = 1.0F;
    float agx_contrast = 1.25F;
    bool glow = false;
    float glow_intensity = 0.3F;
    std::array<float, kMaxGlowLevels> glow_levels{0.0F, 0.8F, 0.4F, 0.1F, 0.0F, 0.0F, 0.0F};
    float glow_strength = 1.0F;
    float glow_mix = 0.05F;
    GlowBlendMode glow_blend_mode = GlowBlendMode::Screen;
    float glow_bloom = 0.0F;
    float glow_hdr_threshold = 1.0F;
    float glow_hdr_scale = 2.0F;
    float glow_hdr_luminance_cap = 12.0F;
    bool adjustments = false;
    float brightness = 1.0F;
    float contrast = 1.0F;
    float saturation = 1.0F;
    TextureId color_correction{};
    bool auto_exposure = false;
    float auto_exposure_scale = 0.4F;
    float auto_exposure_min = 0.0F;
    float auto_exposure_max = 1.0F;
    float auto_exposure_adjust = 1.0F;
    std::uint64_t auto_exposure_version = 0;
    bool auto_exposure_log = false;
    bool dof_far = false;
    float dof_far_distance = 10.0F;
    float dof_far_transition = 5.0F;
    bool dof_near = false;
    float dof_near_distance = 2.0F;
    float dof_near_transition = 1.0F;
    float dof_amount = 0.1F;
    DepthOfFieldSettings depth_of_field{};
    float dof_jitter_seed = 0.0F;
    float chromatic_aberration = 0.0F;
    float lens_flare = 0.0F;
    int lens_flare_ghosts = 4;
    float lens_flare_dispersal = 0.3F;
    float lens_flare_halo = 0.45F;
    float vignette = 0.0F;
    float film_grain = 0.0F;
    std::uint32_t film_grain_seed = 0;
    float motion_blur = 0.0F;
    float motion_blur_max = 0.05F;

    bool operator==(const PostProcess&) const = default;
};

enum class SkyKind : std::uint8_t {
    None,
    Color,
    Procedural,
    Physical,
    Panorama,
    Atmosphere,
};

inline constexpr std::size_t kMaxSkyLights = 4;

struct SkyLight {
    std::array<float, 3> direction{0.0F, 0.0F, -1.0F};
    std::array<float, 3> color{1.0F, 1.0F, 1.0F};
    float energy = 1.0F;
    float angular_distance = 0.0F;

    bool operator==(const SkyLight&) const = default;
};

struct ProceduralSky {
    std::array<float, 3> sky_top_color{0.385F, 0.454F, 0.55F};
    std::array<float, 3> sky_horizon_color{0.6463F, 0.6558F, 0.6708F};
    float sky_curve = 0.15F;
    float sky_energy_multiplier = 1.0F;
    TextureId sky_cover{};
    std::array<float, 4> sky_cover_modulate{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, 3> ground_bottom_color{0.2F, 0.169F, 0.133F};
    std::array<float, 3> ground_horizon_color{0.6463F, 0.6558F, 0.6708F};
    float ground_curve = 0.02F;
    float ground_energy_multiplier = 1.0F;
    float sun_angle_max = 30.0F;
    float sun_curve = 0.15F;
    bool use_debanding = true;
    float energy_multiplier = 1.0F;

    bool operator==(const ProceduralSky&) const = default;
};

struct PhysicalSky {
    float rayleigh_coefficient = 2.0F;
    std::array<float, 3> rayleigh_color{0.3F, 0.405F, 0.6F};
    float mie_coefficient = 0.005F;
    float mie_eccentricity = 0.8F;
    std::array<float, 3> mie_color{0.69F, 0.729F, 0.812F};
    float turbidity = 10.0F;
    float sun_disk_scale = 1.0F;
    std::array<float, 3> ground_color{0.1F, 0.07F, 0.034F};
    float energy_multiplier = 1.0F;
    bool use_debanding = true;
    TextureId night_sky{};

    bool operator==(const PhysicalSky&) const = default;
};

struct PanoramaSky {
    TextureId panorama{};
    float energy_multiplier = 1.0F;

    bool operator==(const PanoramaSky&) const = default;
};

struct AtmosphereSky {
    float planet_radius = 6360.0F;
    float atmosphere_height = 100.0F;
    float altitude = 0.0F;
    std::array<float, 3> rayleigh_scattering{0.175287F, 0.409607F, 1.0F};
    float rayleigh_scale = 0.0331F;
    float rayleigh_height = 8.0F;
    float mie_scattering = 0.003996F;
    float mie_absorption = 0.000444F;
    float mie_anisotropy = 0.8F;
    float mie_height = 1.2F;
    std::array<float, 3> ozone_absorption{0.345561F, 1.0F, 0.045189F};
    float ozone_scale = 0.001881F;
    std::array<float, 3> ground_albedo{0.4F, 0.4F, 0.4F};
    float multi_scattering = 1.0F;
    float sun_disk_scale = 1.0F;
    float energy_multiplier = 1.0F;

    bool operator==(const AtmosphereSky&) const = default;
};

struct Clouds3D {
    bool enabled = false;
    float bottom = 1500.0F;
    float thickness = 2500.0F;
    float coverage = 0.5F;
    float density = 0.02F;
    std::array<float, 3> albedo{1.0F, 1.0F, 1.0F};
    float ambient = 1.0F;
    float anisotropy = 0.6F;
    float scale = 4000.0F;
    float detail = 0.5F;
    std::array<float, 2> wind{10.0F, 0.0F};
    float distance = 30000.0F;
    std::uint32_t steps = 24;
    std::uint32_t shadow_steps = 4;

    bool operator==(const Clouds3D&) const = default;
};

struct Sky3D {
    SkyKind kind = SkyKind::None;
    std::array<float, 3> color{};
    ProceduralSky procedural{};
    PhysicalSky physical{};
    PanoramaSky panorama{};
    AtmosphereSky atmosphere{};
    Clouds3D clouds{};
    float time = 0.0F;
    std::array<float, 3> origin{};
    float energy = 1.0F;
    std::array<float, 16> orientation = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                         0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    float custom_fov = 0.0F;
    std::vector<SkyLight> lights;

    bool operator==(const Sky3D&) const = default;
};

struct Fog3D {
    bool enabled = false;
    bool depth = false;
    std::array<float, 3> light_color{0.518F, 0.553F, 0.608F};
    float light_energy = 1.0F;
    float sun_scatter = 0.0F;
    float density = 0.01F;
    float aerial_perspective = 0.0F;
    float sky_affect = 1.0F;
    float height = 0.0F;
    float height_density = 0.0F;
    float depth_curve = 1.0F;
    float depth_begin = 10.0F;
    float depth_end = 100.0F;

    bool operator==(const Fog3D&) const = default;
};

struct VolumetricFogSettings {
    std::uint32_t volume_size = 64;
    std::uint32_t volume_depth = 64;
    bool use_filter = true;

    bool operator==(const VolumetricFogSettings&) const = default;
};
[[nodiscard]] VolumetricFogSettings volumetric_fog_settings_from_json(const json::Value& value);

enum class FogVolumeShape : std::uint8_t { Ellipsoid, Cone, Cylinder, Box, World };

struct FogVolume3D {
    std::array<float, 16> transform = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                       0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 3> size{2.0F, 2.0F, 2.0F};
    FogVolumeShape shape = FogVolumeShape::Box;
    bool material = false;
    float density = 1.0F;
    std::array<float, 3> albedo{1.0F, 1.0F, 1.0F};
    std::array<float, 3> emission{0.0F, 0.0F, 0.0F};
    float height_falloff = 0.0F;
    float edge_fade = 0.1F;

    bool operator==(const FogVolume3D&) const = default;
};
inline constexpr std::size_t kMaxFogVolumes = 32;

inline constexpr std::size_t kMaxVoxelGILevels = 10;
inline constexpr std::uint32_t kMaxVoxelGICells = 1024;

struct VoxelGIProbe {
    std::array<float, 12> to_cell{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F,
                                  0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F};
    std::array<std::uint32_t, 3> size{1, 1, 1};
    std::uint32_t levels = 1;
    std::array<std::array<std::uint32_t, 3>, kMaxVoxelGILevels> placement{};
    float energy = 1.0F;
    float bias = 1.5F;
    float normal_bias = 0.0F;
    bool blend_ambient = true;

    bool operator==(const VoxelGIProbe&) const = default;
};

inline constexpr std::size_t kMaxFogVoxelGIs = 8;

struct VolumetricFog3D {
    bool enabled = false;
    float density = 0.05F;
    std::array<float, 3> albedo{1.0F, 1.0F, 1.0F};
    std::array<float, 3> emission{0.0F, 0.0F, 0.0F};
    float emission_energy = 1.0F;
    float anisotropy = 0.2F;
    float length = 64.0F;
    float detail_spread = 2.0F;
    float ambient_inject = 0.0F;
    float sky_affect = 1.0F;
    bool temporal_reprojection = true;
    float temporal_reprojection_amount = 0.9F;
    VolumetricFogSettings settings{};
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::vector<FogVolume3D> volumes{};
    float gi_inject = 1.0F;
    TextureId voxel_gi_atlas{};
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::vector<VoxelGIProbe> voxel_gis{};

    bool operator==(const VolumetricFog3D&) const = default;
};

struct Radiance3D {
    SkyKind kind = SkyKind::None;
    std::uint32_t size = 256;
    bool ambient = false;
    float ambient_mix = 1.0F;
    bool reflections = false;
    std::uint32_t ggx_samples = 32;

    bool operator==(const Radiance3D&) const = default;
};

inline constexpr std::uint32_t kMaxReflectionCubes = 42;
inline constexpr float kReflectionMaxLevel = 6.0F;

struct ReflectionAtlasSettings {
    std::uint32_t reflection_size = 256;
    std::uint32_t reflection_count = 64;

    bool operator==(const ReflectionAtlasSettings&) const = default;
};
[[nodiscard]] ReflectionAtlasSettings reflection_atlas_settings_from_json(const json::Value& value);
[[nodiscard]] std::uint32_t sky_ggx_samples(const json::Value& rendering);
[[nodiscard]] bool voxel_gi_high_quality(const json::Value& rendering);
struct SdfgiSettings {
    std::uint32_t probe_ray_count = 8;
    std::uint32_t frames_to_converge = 30;
    std::uint32_t frames_to_update_lights = 4;

    bool operator==(const SdfgiSettings&) const = default;
};
[[nodiscard]] SdfgiSettings sdfgi_settings_from_json(const json::Value& rendering);
[[nodiscard]] bool use_taa(const json::Value& rendering);
[[nodiscard]] bool frame_generation(const json::Value& rendering);
[[nodiscard]] std::string frame_generator(const json::Value& rendering);
[[nodiscard]] std::uint32_t generated_frames(const json::Value& rendering);

enum class ReflectionAmbient : std::uint8_t { Disabled, Environment, Color };

struct ReflectionProbe3D {
    std::array<float, 16> transform = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                       0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 3> size{20.0F, 20.0F, 20.0F};
    std::array<float, 3> origin_offset{0.0F, 0.0F, 0.0F};
    float intensity = 1.0F;
    float blend_distance = 1.0F;
    bool box_projection = false;
    std::uint32_t reflection_mask = 0xFFFFF;
    ReflectionAmbient ambient_mode = ReflectionAmbient::Environment;
    std::array<float, 3> ambient_color{0.0F, 0.0F, 0.0F};
    float ambient_color_energy = 1.0F;
    std::uint32_t cube = 0;

    bool operator==(const ReflectionProbe3D&) const = default;
};

struct Reflections3D {
    TextureId atlas{};
    std::vector<ReflectionProbe3D> probes;
    float exposure = 1.0F;

    bool operator==(const Reflections3D&) const = default;
};

inline constexpr std::size_t kMaxDecals3D = 512;

enum class DecalFilter : std::uint8_t {
    Nearest,
    Linear,
    NearestMipmaps,
    LinearMipmaps,
    NearestMipmapsAnisotropic,
    LinearMipmapsAnisotropic
};
inline constexpr std::array<std::string_view, 6> kDecalFilterNames{"nearest",
                                                                   "linear",
                                                                   "nearest_mipmaps",
                                                                   "linear_mipmaps",
                                                                   "nearest_mipmaps_anisotropic",
                                                                   "linear_mipmaps_anisotropic"};

struct Decal3D {
    std::array<float, 16> transform = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                       0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 3> size{2.0F, 2.0F, 2.0F};
    // NOLINTBEGIN(readability-redundant-member-init)
    std::shared_ptr<const Image> albedo{};
    std::shared_ptr<const Image> normal{};
    std::shared_ptr<const Image> orm{};
    std::shared_ptr<const Image> emission{};
    // NOLINTEND(readability-redundant-member-init)
    float emission_energy = 1.0F;
    std::array<float, 4> modulate{1.0F, 1.0F, 1.0F, 1.0F};
    float albedo_mix = 1.0F;
    float normal_fade = 0.0F;
    float upper_fade = 0.3F;
    float lower_fade = 0.3F;
    bool distance_fade = false;
    float distance_fade_begin = 40.0F;
    float distance_fade_length = 10.0F;
    std::uint32_t cull_mask = 0xFFFFF;
    float sorting_offset = 0.0F;

    bool operator==(const Decal3D&) const = default;
};

struct Decals3D {
    std::vector<Decal3D> decals;
    DecalFilter filter = DecalFilter::LinearMipmaps;

    bool operator==(const Decals3D&) const = default;
};
[[nodiscard]] DecalFilter decal_filter(const json::Value& rendering);
[[nodiscard]] Result<void> check_decal(const Decal3D& decal, std::string_view name = "the decal");
[[nodiscard]] Result<void> check_decals(const Decals3D& decals);

struct ProbeCapture {
    TextureId atlas{};
    std::uint32_t cube = 0;
    std::uint32_t face = 0;
    std::uint32_t ggx_samples = 32;

    bool operator==(const ProbeCapture&) const = default;
};

[[nodiscard]] std::array<float, 16> probe_face_view(const std::array<float, 16>& transform,
                                                    const std::array<float, 3>& origin_offset,
                                                    std::uint32_t face);
[[nodiscard]] std::array<float, 16> probe_face_projection(const std::array<float, 3>& size,
                                                          const std::array<float, 3>& origin_offset,
                                                          float max_distance, std::uint32_t face);

enum class RenderMethod : std::uint8_t { ForwardPlus, Compatibility };
inline constexpr std::array<std::string_view, 2> kRenderMethodNames{"clustered", "compatibility"};
[[nodiscard]] std::optional<RenderMethod> parse_render_method(std::string_view name);

struct Fsr2Scaling {
    float scale = 0.77F;
    float sharpness = 0.2F;
    bool fsr3 = false;
    bool metalfx = false;
    std::string upscaler{}; // NOLINT(readability-redundant-member-init)

    bool operator==(const Fsr2Scaling&) const = default;
};

inline constexpr std::uint32_t kMaxPathSamples = 4096;
inline constexpr std::uint32_t kMaxPathBounces = 32;
struct PathTrace3D {
    std::uint32_t samples = 16;
    std::uint32_t bounces = 4;

    bool operator==(const PathTrace3D&) const = default;
};

inline constexpr std::size_t kMaxRayShadowLights = 8;
inline constexpr std::uint32_t kMaxRayShadowSamples = 64;
struct RayTracing3D {
    bool shadows = false;
    std::uint32_t shadow_samples = 1;
    bool ambient_occlusion = false;
    std::uint32_t ambient_occlusion_samples = 4;
    bool reflections = false;
    std::uint32_t reflection_samples = 1;
    bool global_illumination = false;
    std::uint32_t global_illumination_samples = 4;
    bool many_lights = false;
    std::uint32_t many_light_candidates = 8;
    std::uint32_t many_light_samples = 1;
    std::string denoiser;

    bool operator==(const RayTracing3D&) const = default;
};
[[nodiscard]] RayTracing3D ray_tracing(const json::Value& rendering);

struct Sdfgi3D {
    bool enabled = false;
    std::uint32_t cascades = 4;
    float min_cell_size = 0.2F;
    float y_scale = 1.5F;
    bool use_occlusion = false;
    float bounce_feedback = 0.5F;
    bool read_sky_light = true;
    float energy = 1.0F;
    float normal_bias = 1.1F;
    float probe_bias = 1.1F;
    std::uint32_t ray_count = 8;
    std::uint32_t frames_to_converge = 30;
    std::uint32_t frames_to_update_light = 4;
    std::uint32_t cascade_size = 128;

    bool operator==(const Sdfgi3D&) const = default;
};
inline constexpr std::uint32_t kMaxSdfgiCascades = 8;

struct TerrainLayer {
    // NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture albedo_bump{};
    MaterialTexture normal_roughness{};
    // NOLINTEND(readability-redundant-member-init)
    float uv_scale = 20.0F;
    float colormap_opacity = 1.0F;

    bool operator==(const TerrainLayer&) const = default;
};

struct TerrainShading {
    bool enabled = false;
    // NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture colormap{};
    MaterialTexture splatmap{};
    MaterialTexture normalmap{};
    // NOLINTEND(readability-redundant-member-init)
    std::array<TerrainLayer, 4> layers{};
    std::uint32_t resolution = 1;
    bool depth_blending = true;
    // NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture virtual_ground{};
    MaterialTexture virtual_normal{};
    // NOLINTEND(readability-redundant-member-init)
    std::array<float, 4> virtual_rect{1.0F, 1.0F, 0.0F, 0.0F};

    bool operator==(const TerrainShading&) const = default;
};

struct LightmapShading {
    TextureId texture = TextureId::None;
    std::array<float, 4> uv_rect{0.0F, 0.0F, 1.0F, 1.0F};
    float exposure = 1.0F;
    bool bicubic = true;

    bool operator==(const LightmapShading&) const = default;
};

struct LightmapCapture {
    bool enabled = false;
    std::array<std::array<float, 3>, 9> sh{};

    bool operator==(const LightmapCapture&) const = default;
};

struct VoxelGIShading {
    TextureId atlas = TextureId::None;
    std::array<VoxelGIProbe, 2> probes{};
    std::uint32_t count = 0;

    bool operator==(const VoxelGIShading&) const = default;
};

struct MeshBlendShading {
    bool enabled = false;
    std::uint32_t id = 0;
    std::uint32_t layers = 1;
    std::uint32_t mask = 0xFFFFFFFFU;
    float size = 0.1F;
    float sharpness = 1.0F;
    float noise = 0.3F;
    float bias = 0.0F;
    float strength = 1.0F;

    bool operator==(const MeshBlendShading&) const = default;
};

enum class SurfaceLook : std::uint8_t { Standard, Skin, Eye, Enamel, Hair };

struct SkinLook {
    float roughness_2 = 0.25F;
    float lobe_mix = 0.85F;
    float scatter_distance_mm = 3.6F;
    // NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture scatter_texture{};
    MaterialTexture cavity_texture{};
    // NOLINTEND(readability-redundant-member-init)
    float cavity_strength = 0.6F;
    // NOLINTNEXTLINE(readability-redundant-member-init)
    MaterialTexture detail_normal_texture{};
    float detail_normal_scale = 0.4F;
    float detail_uv_scale = 40.0F;
    float detail_fade_m = 0.5F;

    bool operator==(const SkinLook&) const = default;
};

inline constexpr Vec3 kBurleyRatio{1.0F, 0.389F, 0.194F};

struct EyeLook {
    float ior = 1.376F;
    float iris_radius_mm = 6.0F;
    float iris_depth_mm = 2.5F;
    float pupil = 0.35F;
    float limbus_mm = 0.5F;
    float radius_mm = 12.0F;
    bool iris_surface = false;

    bool operator==(const EyeLook&) const = default;
};

struct Material3D {
    std::array<float, 4> albedo{1.0F, 1.0F, 1.0F, 1.0F};
    // Each texture may be left out. NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture albedo_texture{};
    bool vertex_color_use_as_albedo = false;
    float metallic = 0.0F;
    MaterialTexture metallic_texture{};
    TextureChannel metallic_channel = TextureChannel::Red;
    float roughness = 1.0F;
    MaterialTexture roughness_texture{};
    TextureChannel roughness_channel = TextureChannel::Red;
    float specular = 0.5F;
    std::array<float, 3> emission{0.0F, 0.0F, 0.0F};
    float emission_energy = 1.0F;
    float emission_intensity = 1000.0F;
    MaterialTexture emission_texture{};
    MaterialTexture normal_texture{};
    // NOLINTEND(readability-redundant-member-init)
    float normal_scale = 1.0F;
    bool unshaded = false;
    Transparency transparency = Transparency::Disabled;
    float alpha_scissor_threshold = 0.5F;
    float alpha_hash_scale = 1.0F;
    BlendMode blend = BlendMode::Mix;
    CullMode cull = CullMode::Back;
    std::array<float, 2> uv1_scale{1.0F, 1.0F};
    std::array<float, 2> uv1_offset{0.0F, 0.0F};
    bool disable_fog = false;
    float rim = 0.0F;
    float rim_tint = 0.0F;
    float clearcoat = 0.0F;
    float clearcoat_roughness = 0.0F;
    float anisotropy = 0.0F;
    float subsurface = 0.0F;
    bool subsurface_skin = false;
    bool transmittance = false;
    std::array<float, 4> transmittance_color{1.0F, 1.0F, 1.0F, 1.0F};
    float transmittance_depth = 0.1F;
    float transmittance_boost = 0.0F;
    MeshBlendShading mesh_blend{}; // NOLINT(readability-redundant-member-init): may be left out
    TerrainShading terrain{};      // NOLINT(readability-redundant-member-init): may be left out
    LightmapShading lightmap{};    // NOLINT(readability-redundant-member-init): may be left out
    LightmapCapture capture{};     // NOLINT(readability-redundant-member-init): may be left out
    VoxelGIShading voxel_gi{};     // NOLINT(readability-redundant-member-init): may be left out
    ShaderId shader = ShaderId::None;
    std::array<std::array<float, 4>, 32> shader_constants{};
    // NOLINTNEXTLINE(readability-redundant-member-init): may be left out
    std::array<MaterialTexture, kSpatialShaderTextures> shader_textures{};
    SurfaceLook look = SurfaceLook::Standard;
    SkinLook skin{}; // NOLINT(readability-redundant-member-init): may be left out
    EyeLook eye{};   // NOLINT(readability-redundant-member-init): may be left out

    bool operator==(const Material3D&) const = default;
};

struct MeshPass3D {
    EffectCallback callback = EffectCallback::PostOpaque;
    std::uint32_t order = 0;
    std::uint32_t layer_mask = kRenderLayers;
    MeshPassQueue queue = MeshPassQueue::Opaque;
    std::int32_t output = kCompositorOutputScreen;
    bool clear_output = false;
    Color clear_color{.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 0.0F};
    bool depth_test = true;
    bool depth_write = true;
    DepthCompare depth_compare = DepthCompare::Less;
    std::optional<CullMode> override_cull{};       // NOLINT(readability-redundant-member-init)
    std::optional<Material3D> override_material{}; // NOLINT(readability-redundant-member-init)

    bool operator==(const MeshPass3D&) const = default;
};

struct Scene3D {
    std::array<float, 16> camera = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                    0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    std::array<float, 16> projection = perspective_default();
    std::array<float, 3> ambient{0.0F, 0.0F, 0.0F};
    float ambient_energy = 1.0F;
    std::vector<Light3D> lights;
    RenderMethod method = RenderMethod::ForwardPlus;
    ShadowSettings shadows;
    PostProcess post;
    Sky3D sky;
    Fog3D fog;
    VolumetricFog3D volumetric_fog;
    Radiance3D radiance;
    Ssao3D ssao;
    Ssr3D ssr;
    Sdfgi3D sdfgi;
    Reflections3D reflections;
    Decals3D decals;
    Splats3D splats;
    SubsurfaceSettings subsurface;
    MeshBlendSettings mesh_blend;
    bool voxel_gi_high_quality = false;
    bool use_taa = false;
    bool sync_cluster_feedback = true;
    float mesh_lod_threshold = 0.0F;
    std::uint64_t hzb_origin_revision = 0;
    std::optional<Fsr2Scaling> fsr2{}; // NOLINT(readability-redundant-member-init)
    bool frame_generation = false;
    std::string frame_generator;
    std::optional<ProbeCapture> capture{};   // NOLINT(readability-redundant-member-init)
    std::optional<PathTrace3D> path_trace{}; // NOLINT(readability-redundant-member-init)
    RayTracing3D ray_tracing;
    std::uint32_t camera_layer_mask = kRenderLayers;
    std::vector<CompositorEffect3D> effects;
    std::vector<CompositorTextureDesc> effect_textures;
    std::vector<MeshPass3D> mesh_passes;
    PipelineOrder pipeline_order;

    static std::array<float, 16> perspective_default();
};

[[nodiscard]] std::array<float, 16> perspective(float fov_y, float aspect, float near, float far);
[[nodiscard]] std::array<float, 16> frustum(float tan_left, float tan_right, float tan_down,
                                            float tan_up, float near, float far);
[[nodiscard]] std::array<float, 16> orthogonal(float size, float aspect, float near, float far);
[[nodiscard]] std::array<float, 16> look_at(const std::array<float, 3>& eye,
                                            const std::array<float, 3>& target,
                                            const std::array<float, 3>& up);

}
