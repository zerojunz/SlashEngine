// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/result.hpp"
#include "slash/render/bake.hpp"
#include "slash/render/grains.hpp"
#include "slash/render/light.hpp"
#include "slash/render/material.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/particles.hpp"
#include "slash/render/particles3d.hpp"
#include "slash/render/pipelines.hpp"
#include "slash/render/shader.hpp"
#include "slash/render/texture_graph.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace slash::jobs {
class Pool;
}

struct SDL_Window;

namespace slash::render {

enum class Backend : std::uint8_t {
    Null,
    Vulkan,
    Metal,
    D3D12,
    Software,
    OpenGl,
    OpenGlEs,
    WebGpu
};

[[nodiscard]] std::string_view backend_name(Backend backend);

struct Color {
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 1.0F;
};

enum class VsyncMode : std::uint8_t {
    Disabled,
    Enabled,
    Adaptive,
    Mailbox,
};

[[nodiscard]] std::string_view vsync_mode_name(VsyncMode mode);
[[nodiscard]] std::optional<VsyncMode> parse_vsync_mode(std::string_view name);

inline constexpr Color kDefaultClearColor{.r = 0.3F, .g = 0.3F, .b = 0.3F, .a = 1.0F};

inline constexpr std::uint32_t kMaxTextureSize = 16384;

// NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class TextureId : std::uint32_t { None = 0 };

enum class Filter : std::uint8_t {
    Linear,
    Nearest,
};

enum class TextureFormat : std::uint8_t {
    Rgba8,
    Bc7,
    Astc4x4,
    Rgba16F,
    R8,
    R16,
};

[[nodiscard]] std::string_view texture_format_name(TextureFormat format);
[[nodiscard]] std::optional<TextureFormat> parse_texture_format(std::string_view name);

[[nodiscard]] constexpr bool is_compressed(TextureFormat format) noexcept {
    return format == TextureFormat::Bc7 || format == TextureFormat::Astc4x4;
}

[[nodiscard]] constexpr bool is_srgb_compatible(TextureFormat format) noexcept {
    return format == TextureFormat::Rgba8 || format == TextureFormat::Bc7 ||
           format == TextureFormat::Astc4x4;
}

struct TextureDesc {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Filter filter = Filter::Linear;
    bool render_target = false;
    TextureFormat format = TextureFormat::Rgba8;
    std::uint32_t cubes = 0;
    bool scaled_into = false;
    std::uint32_t mip_levels = 1;
    std::uint8_t max_anisotropy = 1;
    bool srgb = false;
};

struct SamplerKey {
    Filter filter = Filter::Linear;
    bool mipmaps = false;
    bool repeat = false;
    std::uint8_t max_anisotropy = 1;

    friend constexpr bool operator==(const SamplerKey&, const SamplerKey&) noexcept = default;
    friend constexpr bool operator<(const SamplerKey& lhs, const SamplerKey& rhs) noexcept {
        return std::tie(lhs.filter, lhs.mipmaps, lhs.repeat, lhs.max_anisotropy) <
               std::tie(rhs.filter, rhs.mipmaps, rhs.repeat, rhs.max_anisotropy);
    }
};

[[nodiscard]] constexpr std::uint8_t effective_anisotropy(const SamplerKey& key) noexcept {
    if (key.filter != Filter::Linear || !key.mipmaps || key.max_anisotropy <= 1) {
        return 1;
    }
    return key.max_anisotropy > 16 ? std::uint8_t{16} : key.max_anisotropy;
}

[[nodiscard]] constexpr SamplerKey normalize_sampler_key(SamplerKey key) noexcept {
    key.max_anisotropy = effective_anisotropy(key);
    return key;
}

[[nodiscard]] constexpr std::uint32_t full_mip_count(std::uint32_t width,
                                                     std::uint32_t height) noexcept {
    std::uint32_t longest = width > height ? width : height;
    std::uint32_t levels = 1;
    while (longest > 1) {
        longest >>= 1U;
        ++levels;
    }
    return levels;
}

[[nodiscard]] constexpr std::pair<std::uint32_t, std::uint32_t>
mip_size(std::uint32_t width, std::uint32_t height, std::uint32_t level) noexcept {
    if (level >= 32U) {
        return {1U, 1U};
    }
    const std::uint32_t w = width >> level;
    const std::uint32_t h = height >> level;
    return {w > 0 ? w : 1U, h > 0 ? h : 1U};
}

[[nodiscard]] constexpr std::uint32_t effective_mip_levels(const TextureDesc& desc) noexcept {
    return desc.mip_levels == 0 ? full_mip_count(desc.width, desc.height) : desc.mip_levels;
}

[[nodiscard]] constexpr std::size_t texture_mip_bytes(TextureFormat format, std::uint32_t width,
                                                      std::uint32_t height) noexcept {
    if (is_compressed(format)) {
        const std::size_t blocks_x = (std::size_t{width} + 3U) / 4U;
        const std::size_t blocks_y = (std::size_t{height} + 3U) / 4U;
        return blocks_x * blocks_y * 16U;
    }
    const std::size_t texels = std::size_t{width} * height;
    if (format == TextureFormat::Rgba16F) {
        return texels * 8U;
    }
    if (format == TextureFormat::R8) {
        return texels;
    }
    if (format == TextureFormat::R16) {
        return texels * 2U;
    }
    return texels * 4U;
}

[[nodiscard]] constexpr std::uint64_t texture_bytes(const TextureDesc& desc) noexcept {
    if (desc.cubes > 0) {
        std::uint64_t texels = 0;
        for (std::uint32_t n = desc.width; n >= 4; n /= 2) {
            texels += std::uint64_t{n} * n;
        }
        return texels * 6 * 8 * desc.cubes;
    }
    const std::uint32_t effective = effective_mip_levels(desc);
    const std::uint32_t max_levels = full_mip_count(desc.width, desc.height);
    const std::uint32_t levels = effective < max_levels ? effective : max_levels;
    std::uint64_t total = 0;
    for (std::uint32_t level = 0; level < levels; ++level) {
        const auto [w, h] = mip_size(desc.width, desc.height, level);
        total += std::uint64_t{texture_mip_bytes(desc.format, w, h)};
    }
    return total;
}

[[nodiscard]] std::uint16_t float_to_half(float value) noexcept;
[[nodiscard]] float half_to_float(std::uint16_t bits) noexcept;

struct MaterialTexture {
    TextureId texture = TextureId::None;
    bool repeat = false;

    bool operator==(const MaterialTexture&) const = default;
};

struct Shading {
    LightMode mode = LightMode::Unshaded;
    std::uint32_t light_mask = 1;
    std::int32_t z_index = 0;
    std::int32_t layer = 0;
    std::array<float, 4> ambient{1.0F, 1.0F, 1.0F, 1.0F};
    std::optional<std::array<float, 6>> to_lights;
    TextureId normal_map = TextureId::None;
    TextureId specular_map = TextureId::None;
    std::array<float, 4> specular{1.0F, 1.0F, 1.0F, 1.0F};

    bool operator==(const Shading& other) const noexcept {
        if (mode != other.mode) {
            return false;
        }
        if (mode == LightMode::Unshaded) {
            return normal_map == other.normal_map && specular_map == other.specular_map &&
                   specular == other.specular;
        }
        return light_mask == other.light_mask && z_index == other.z_index && layer == other.layer &&
               ambient == other.ambient && to_lights == other.to_lights &&
               normal_map == other.normal_map && specular_map == other.specular_map &&
               specular == other.specular;
    }
};

struct DistanceField {
    float pixel_range = 0.0F;
    float outline = 0.0F;

    bool operator==(const DistanceField&) const = default;
};

[[nodiscard]] float distance_field_coverage(const std::array<float, 4>& texel,
                                            const DistanceField& field, float scale);

using Mat4 = std::array<float, 16>;

struct Material {
    BlendMode blend = BlendMode::Mix;
    MaterialProgram program;
    std::array<MaterialTexture, kMaterialTextureSlots - 1> textures{};
    Shading shading;
    DistanceField field;
    bool coverage = false;
    std::optional<std::array<std::int32_t, 4>> scissor;
    std::optional<Mat4> transform;
    ShaderId shader = ShaderId::None;

    bool operator==(const Material&) const = default;
};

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

    bool operator==(const Material3D&) const = default;
};

struct MeshInstanceDesc {
    MeshId mesh = MeshId::None;
    MaterialId material = MaterialId::None;
    Mat4 transform = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                      0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    std::optional<Mat4> previous{}; // NOLINT(readability-redundant-member-init)
    std::uint32_t layers = 1;
    ShadowCasting shadows = ShadowCasting::On;
    std::uint32_t lod = 0;
    float lod_bias = 1.0F;
};

struct MultiMeshInstanceDesc {
    MeshId mesh = MeshId::None;
    MaterialId material = MaterialId::None;
    std::span<const Mat4> transforms{};          // NOLINT(readability-redundant-member-init)
    std::span<const Mat4> previous_transforms{}; // NOLINT(readability-redundant-member-init)
    std::uint32_t layers = 1;
    ShadowCasting shadows = ShadowCasting::On;
    std::uint32_t lod = 0;
    float lod_bias = 1.0F;
};

struct MeshInstanceDraw {
    std::optional<ShadowCasting> shadows{}; // NOLINT(readability-redundant-member-init)
    std::optional<std::uint32_t> lod{};     // NOLINT(readability-redundant-member-init)
    std::optional<std::uint32_t> layers{};  // NOLINT(readability-redundant-member-init)
    bool ignore_previous = false;
};

struct Lighting {
    std::vector<Light> lights;
    TextureId atlas = TextureId::None;
    TextureId shadow_map = TextureId::None;
};

struct Vertex2D {
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::array<std::uint8_t, 4> rgba{255, 255, 255, 255};
};

[[nodiscard]] Mat4 pixel_projection(float width, float height);
[[nodiscard]] Mat4 multiply(const Mat4& a, const Mat4& b);

struct Frame {
    TextureId target = TextureId::None;
    Color clear;
    std::optional<Mat4> view{};     // NOLINT(readability-redundant-member-init): may be left out
    Lighting lighting{};            // NOLINT(readability-redundant-member-init): may be left out
    std::optional<Scene3D> scene{}; // NOLINT(readability-redundant-member-init): may be left out
};

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
    TextureFormat block_format = TextureFormat::Rgba8;
    std::vector<std::uint8_t>
        blocks{}; // NOLINT(readability-redundant-member-init): may be left out
    std::uint32_t mip_levels = 1;
    std::vector<std::uint8_t>
        mip_pixels{}; // NOLINT(readability-redundant-member-init): may be left out
    bool srgb = false;
};

struct ParticleRun {
    ParticlesId particles = ParticlesId::None;
    const ParticleProcess* process = nullptr;
    std::span<const ParticleStep> steps;
    std::span<const ParticleShape> shapes;
    std::size_t history = 0;
};

struct MetalFxSupport {
    bool spatial = false;
    bool temporal = false;
    float min_scale = 1.0F;
    float max_scale = 1.0F;

    bool operator==(const MetalFxSupport&) const = default;
};

struct Stats {
    std::uint64_t frames = 0;
    std::uint64_t draws = 0;
    std::uint64_t triangles = 0;
    std::uint64_t meshes_culled = 0;
    std::uint64_t clusters_drawn = 0;
    std::uint64_t clusters_culled = 0;
    std::uint32_t textures = 0;
    std::uint64_t texture_bytes = 0;
    std::uint32_t graph_passes = 0;
    std::uint32_t graph_culled = 0;
    std::uint32_t graph_groups = 0;
    std::uint64_t transient_bytes = 0;
    std::uint64_t transient_allocated_bytes = 0;
    std::uint32_t pipelines = 0;
    std::uint64_t pipelines_on_demand = 0;
    std::uint64_t scene_instance_uploads = 0;
    std::uint64_t scene_material_uploads = 0;
    std::uint32_t persistent_instances = 0;
};

struct NativeDevice {
    enum class GlSystem : std::uint8_t { None, Egl, Glx, Wgl };

    Backend backend = Backend::Null;
    void* instance = nullptr;
    void* physical_device = nullptr;
    void* device = nullptr;
    void* queue = nullptr;
    std::uint32_t queue_family = 0;
    GlSystem gl = GlSystem::None;
    std::uint64_t drawable = 0;
    std::uint32_t visual = 0;
    void (*(*get_proc_address)(const char*))() = nullptr;
};

struct NativeTexture {
    void* image = nullptr;
    void* view = nullptr;
    std::uint32_t format = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::span<float> pixels{}; // NOLINT(readability-redundant-member-init)
};

enum class MipMode : std::uint8_t {
    Linear,
    Srgb,
    Normal,
};

enum class YuvMatrix : std::uint8_t { Bt709, Bt601, Bt2020, Identity };

struct YuvUpload {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    int bits = 8;
    bool ss_x = true;
    bool ss_y = true;
    bool monochrome = false;
    bool full_range = false;
    YuvMatrix matrix = YuvMatrix::Bt709;
    Filter chroma_filter = Filter::Linear;
    const void* planes[3] = {nullptr, nullptr, nullptr};
    std::ptrdiff_t strides[2] = {0, 0};
};

namespace detail {
void yuv_to_rgba_cpu(const YuvUpload& yuv, Image& out);
}

class RenderDevice {
public:
    RenderDevice() = default;
    RenderDevice(const RenderDevice&) = delete;
    RenderDevice& operator=(const RenderDevice&) = delete;
    RenderDevice(RenderDevice&&) = delete;
    RenderDevice& operator=(RenderDevice&&) = delete;
    virtual ~RenderDevice() = default;

    [[nodiscard]] virtual Backend backend() const = 0;

    [[nodiscard]] virtual bool supports(TextureFormat format) const = 0;
    [[nodiscard]] virtual Result<TextureId>
    create_texture(const TextureDesc& desc, std::span<const std::uint8_t> texels = {}) = 0;
    [[nodiscard]] virtual Result<void> update_texture(TextureId texture,
                                                      std::span<const std::uint8_t> texels) = 0;
    [[nodiscard]] virtual Result<void>
    update_texture_region(TextureId texture, std::uint32_t x, std::uint32_t y, std::uint32_t width,
                          std::uint32_t height, std::span<const std::uint8_t> texels) = 0;
    [[nodiscard]] virtual Result<void> convert_yuv_to_rgba(const YuvUpload& /*yuv*/,
                                                           TextureId /*target*/) {
        return make_error(ErrorCode::PlatformFailure,
                          "YUV conversion is not supported on this device");
    }
    [[nodiscard]] virtual Result<void>
    convert_yuv_to_sampled(const YuvUpload& /*yuv*/, TextureId /*target*/,
                           std::optional<MipMode> /*mip_mode*/ = std::nullopt) {
        return make_error(ErrorCode::PlatformFailure,
                          "YUV conversion is not supported on this device");
    }
    virtual void destroy_texture(TextureId texture) = 0;

    [[nodiscard]] virtual Result<ShaderId> create_shader(const CompiledShader& shader) = 0;
    virtual void destroy_shader(ShaderId shader) = 0;

    [[nodiscard]] virtual Result<ParticlesId> create_particles(std::uint32_t amount,
                                                               std::uint32_t trail = 1) = 0;
    virtual void destroy_particles(ParticlesId particles) = 0;
    [[nodiscard]] virtual Result<void>
    process_particle_chain(std::span<const ParticleRun> chain) = 0;
    [[nodiscard]] Result<void> process_particles(ParticlesId particles,
                                                 const ParticleProcess& process,
                                                 std::span<const ParticleStep> steps,
                                                 std::span<const ParticleShape> shapes = {}) {
        const ParticleRun run{
            .particles = particles, .process = &process, .steps = steps, .shapes = shapes};
        return process_particle_chain({&run, 1});
    }
    [[nodiscard]] virtual Result<void> draw_particles(ParticlesId particles, TextureId texture,
                                                      const ParticleDraw& look,
                                                      const Material& material) = 0;
    [[nodiscard]] virtual Result<std::vector<Particle>> read_particles(ParticlesId particles) = 0;

    [[nodiscard]] virtual Result<Particles3DId> create_particles_3d(std::uint32_t amount) {
        return particles_3d_.create(amount);
    }
    virtual void destroy_particles_3d(Particles3DId particles) { particles_3d_.destroy(particles); }
    [[nodiscard]] virtual Result<void> process_particles_3d(Particles3DId particles,
                                                            const ParticleProcess3D& process,
                                                            std::span<const ParticleStep3D> steps) {
        return particles_3d_.process(particles, process, steps);
    }
    [[nodiscard]] virtual Result<void> fill_particle_mesh(Particles3DId particles, MeshId mesh,
                                                          std::span<const Vertex3D> source,
                                                          const ParticleMeshDraw3D& draw) {
        auto live = particles_3d_.particles(particles);
        if (!live) {
            return live.error();
        }
        particle_vertices_.assign(live.value().size() * source.size(), Vertex3D{});
        particle_mesh_vertices_3d(live.value(), source, draw, particle_vertices_);
        if (auto updated = update_mesh(mesh, particle_vertices_); !updated) {
            return updated;
        }
        if (draw.has_box()) {
            set_mesh_bounds(mesh, draw.box_low, draw.box_high);
        }
        return {};
    }
    [[nodiscard]] virtual Result<std::vector<Particle3D>>
    read_particles_3d(Particles3DId particles) {
        auto live = particles_3d_.particles(particles);
        if (!live) {
            return live.error();
        }
        return std::vector<Particle3D>(live.value().begin(), live.value().end());
    }

    [[nodiscard]] virtual Result<MeshId>
    create_mesh(std::span<const Vertex3D> vertices, std::span<const std::uint32_t> indices,
                std::span<const std::span<const std::uint32_t>> lods = {},
                std::span<const float> lod_distances = {}) = 0;
    [[nodiscard]] virtual Result<void> update_mesh(MeshId mesh,
                                                   std::span<const Vertex3D> vertices) = 0;
    [[nodiscard]] virtual Result<void>
    update_mesh_indices(MeshId mesh, std::span<const std::uint32_t> indices) = 0;
    virtual void destroy_mesh(MeshId mesh) = 0;

    [[nodiscard]] virtual Result<MaterialId> create_material(const Material3D& /*material*/) {
        return make_error(ErrorCode::PlatformFailure,
                          "this device doesn't support persistent materials");
    }
    [[nodiscard]] virtual Result<void> update_material(MaterialId /*id*/,
                                                       const Material3D& /*material*/) {
        return make_error(ErrorCode::PlatformFailure,
                          "this device doesn't support persistent materials");
    }
    virtual void destroy_material(MaterialId /*id*/) {}

    [[nodiscard]] virtual Result<MeshInstanceId>
    create_mesh_instance(const MeshInstanceDesc& /*desc*/) {
        return make_error(ErrorCode::PlatformFailure,
                          "this device doesn't support persistent mesh instances");
    }
    [[nodiscard]] virtual Result<void> update_mesh_instance(MeshInstanceId /*id*/,
                                                            const MeshInstanceDesc& /*desc*/) {
        return make_error(ErrorCode::PlatformFailure,
                          "this device doesn't support persistent mesh instances");
    }
    [[nodiscard]] virtual Result<MeshInstanceId>
    create_mesh_instances(const MultiMeshInstanceDesc& /*desc*/) {
        return make_error(ErrorCode::PlatformFailure,
                          "this device doesn't support persistent mesh instances");
    }
    [[nodiscard]] virtual Result<void>
    update_mesh_instances(MeshInstanceId /*id*/, const MultiMeshInstanceDesc& /*desc*/) {
        return make_error(ErrorCode::PlatformFailure,
                          "this device doesn't support persistent mesh instances");
    }
    virtual void destroy_mesh_instance(MeshInstanceId /*id*/) {}
    [[nodiscard]] virtual Result<void> draw_mesh_instance(MeshInstanceId /*id*/,
                                                          const MeshInstanceDraw& /*draw*/ = {}) {
        return make_error(ErrorCode::PlatformFailure,
                          "this device doesn't support persistent mesh instances");
    }

    [[nodiscard]] virtual bool gpu_skinning() const { return false; }
    [[nodiscard]] virtual bool gpu_culling() const { return false; }
    [[nodiscard]] virtual bool gpu_cluster_culling() const { return false; }
    [[nodiscard]] virtual Result<ClusterMeshId>
    create_cluster_mesh(const ClusterMeshDesc& /*desc*/) {
        return Error{ErrorCode::NotFound, "this device doesn't support cluster meshes"};
    }
    [[nodiscard]] virtual Result<void>
    update_cluster_mesh_pages(ClusterMeshId /*mesh*/, const ClusterMeshPageUpdate& /*update*/) {
        return Error{ErrorCode::NotFound, "this device doesn't support paged cluster meshes"};
    }
    [[nodiscard]] virtual Result<std::vector<std::uint32_t>>
    read_cluster_feedback(ClusterMeshId /*mesh*/) {
        return Error{ErrorCode::NotFound, "this device doesn't provide cluster feedback"};
    }
    virtual void destroy_cluster_mesh(ClusterMeshId /*mesh*/) {}
    [[nodiscard]] virtual Result<void>
    draw_cluster_mesh(ClusterMeshId /*mesh*/, const Mat4& /*transform*/,
                      const Material3D& /*material*/, const ClusterDrawView& /*view*/,
                      std::uint32_t /*layers*/ = 1, ShadowCasting /*shadows*/ = ShadowCasting::On,
                      const std::optional<Mat4>& /*previous*/ = std::nullopt) {
        return Error{ErrorCode::NotFound, "this device doesn't support cluster meshes"};
    }
    [[nodiscard]] virtual Result<SkinId> create_skin(const SkinDesc& /*desc*/) {
        return Error{ErrorCode::NotFound, "this device skins on the CPU"};
    }
    [[nodiscard]] virtual Result<void> skin_mesh(MeshId /*mesh*/, SkinId /*skin*/,
                                                 std::span<const SkinJoint> /*joints*/,
                                                 std::span<const float> /*shape_weights*/,
                                                 std::array<float, 3> /*low*/,
                                                 std::array<float, 3> /*high*/) {
        return Error{ErrorCode::NotFound, "this device skins on the CPU"};
    }
    virtual void destroy_skin(SkinId /*skin*/) {}

    [[nodiscard]] virtual bool gpu_texture_graphs() const { return false; }
    [[nodiscard]] virtual Result<std::vector<GraphTexels>>
    bake_texture_graph(const TextureGraphProgram& program, std::span<const std::uint32_t> outputs) {
        return run_texture_graph(program, outputs);
    }

    [[nodiscard]] virtual bool gpu_grains() const { return false; }
    [[nodiscard]] virtual Result<std::vector<std::array<float, 4>>>
    solve_grains(const GrainsSolveDesc& desc) {
        return render::solve_grains(desc);
    }

    [[nodiscard]] virtual Result<bool> begin_frame(const Frame& frame) = 0;
    [[nodiscard]] virtual Result<void> draw(TextureId texture, std::span<const Vertex2D> vertices,
                                            const Material& material) = 0;
    [[nodiscard]] Result<void> draw(TextureId texture, std::span<const Vertex2D> vertices) {
        return draw(texture, vertices, Material{});
    }
    [[nodiscard]] virtual Result<void> draw_mesh(MeshId mesh, const Mat4& transform,
                                                 const Material3D& material,
                                                 std::uint32_t layers = 1,
                                                 ShadowCasting shadows = ShadowCasting::On,
                                                 const std::optional<Mat4>& previous = std::nullopt,
                                                 std::uint32_t lod = 0, float lod_bias = 1.0F) = 0;
    [[nodiscard]] virtual Result<void> end_frame() = 0;

    [[nodiscard]] virtual Result<Image> read_texture(TextureId texture) = 0;

    virtual VsyncMode set_vsync(VsyncMode mode) = 0;
    [[nodiscard]] virtual VsyncMode vsync() const = 0;

    [[nodiscard]] virtual Stats stats() const = 0;
    [[nodiscard]] virtual std::pair<std::uint32_t, std::uint32_t>
    texture_size(TextureId /*texture*/) const {
        return {0, 0};
    }

    [[nodiscard]] virtual std::vector<PipelineKey> pipelines() const { return {}; }
    virtual Result<WarmUp> warm_up(std::span<const PipelineKey> /*keys*/) { return WarmUp{}; }

    [[nodiscard]] virtual MetalFxSupport metalfx() const { return {}; }
    [[nodiscard]] virtual std::uint32_t path_samples(TextureId /*target*/) const { return 0; }
    [[nodiscard]] virtual bool ray_tracing() const { return false; }
    virtual Result<LightmapTraced> trace_lightmap(const LightmapTrace& /*trace*/) {
        return Error{ErrorCode::NotFound, "this device doesn't trace rays"};
    }
    [[nodiscard]] virtual Result<void> metalfx_spatial(TextureId /*source*/, TextureId /*target*/) {
        return make_error(ErrorCode::InvalidArgument,
                          "this device has no MetalFX scaler: only the GPU device on Metal does, "
                          "on macOS 13 and iOS 16 or later");
    }

    [[nodiscard]] virtual Result<void> generate_frame(TextureId /*target*/, TextureId /*into*/) {
        return make_error(ErrorCode::InvalidArgument,
                          "this device doesn't generate frames: the software, GPU and WebGPU "
                          "devices do");
    }
    [[nodiscard]] virtual bool generates_frames() const { return false; }
    [[nodiscard]] virtual Result<void>
    generate_frames(TextureId target, std::span<const TextureId> into, std::string_view generator) {
        if (!generator.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "this device doesn't run a game's frame generators: the software "
                              "device and the GPU device on Vulkan, Direct3D 12 and Metal do");
        }
        if (into.size() != 1) {
            return make_error(ErrorCode::InvalidArgument,
                              "the engine's frame generation makes one frame between two; a "
                              "game's frame generator makes more");
        }
        return generate_frame(target, into.front());
    }

    [[nodiscard]] virtual NativeDevice native_device() const { return {}; }
    virtual Result<void> copy_to_native(TextureId /*source*/, const NativeTexture& /*target*/) {
        return make_error(ErrorCode::InvalidArgument,
                          "this device can't copy into native images: only the GPU device on "
                          "Vulkan and Direct3D 12 and the OpenGL devices can");
    }

    void on_present(std::function<void(bool after)> callback) { on_present_ = std::move(callback); }
    void presenting(bool after) const {
        if (on_present_) {
            on_present_(after);
        }
    }

protected:
    virtual void set_mesh_bounds(MeshId /*mesh*/, std::array<float, 3> /*low*/,
                                 std::array<float, 3> /*high*/) {}

private:
    detail::ParticleStore3D particles_3d_;
    std::vector<Vertex3D> particle_vertices_;
    std::function<void(bool after)> on_present_;
};

struct XrDeviceHooks {
    std::function<int(const void* create_info, void* get_instance_proc_addr, void** instance)>
        create_vulkan_instance;
    std::function<int(void* instance, void** physical_device)> vulkan_physical_device;
    std::function<int(void* physical_device, const void* create_info, void* get_instance_proc_addr,
                      void** device)>
        create_vulkan_device;
    std::int64_t d3d12_adapter = 0;
    void* metal_device = nullptr;
};

struct DeviceOptions {
    SDL_Window* window = nullptr;
    std::string driver = "auto";
    bool debug = false;
    const XrDeviceHooks* xr = nullptr;
};

[[nodiscard]] Result<std::unique_ptr<RenderDevice>> create_device(const DeviceOptions& options);

[[nodiscard]] Result<void> draw_empty_frame(RenderDevice& device, const Color& clear);

[[nodiscard]] std::unique_ptr<RenderDevice> create_device_or_null(const DeviceOptions& options);

[[nodiscard]] bool uses_opengl(std::string_view driver);

[[nodiscard]] std::string choose_driver(const std::string& driver, bool fallback_to_opengl);

[[nodiscard]] std::unique_ptr<RenderDevice> create_null_device();

[[nodiscard]] std::unique_ptr<RenderDevice> create_software_device(jobs::Pool* pool = nullptr);

}
