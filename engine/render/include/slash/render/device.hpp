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
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::jobs {
class Pool;
} // namespace slash::jobs

struct SDL_Window;

// The renderer's device layer: the few calls every drawing pass is built on, over SDL3's GPU API
// (Vulkan, Metal or Direct3D 12), over OpenGL ES 3.0 (WebGL 2 on the web) or, for headless runs,
// a null device that draws nothing.
//
//   auto device = render::create_device({.window = window});
//   device->begin_frame({.clear = {0.3F, 0.3F, 0.3F, 1.0F}});
//   device->draw(render::TextureId::None, vertices); // every three vertices make a triangle
//   device->draw(texture, vertices, material);       // with a blend mode and material program
//   device->end_frame();                               // submits and presents
//
// A frame can carry lights (light.hpp); draws whose material's shading isn't unshaded are lit by
// them. Particle systems (particles.hpp) run and draw on the device itself. A frame with a scene
// draws 3D meshes (mesh.hpp) under its 2D draws.
namespace slash::render {

// OpenGl is desktop OpenGL 3.3, and OpenGlEs is OpenGL ES 3.0, which is WebGL 2 on the web.
// WebGpu is the browser's WebGPU, in web builds.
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

// "null", "vulkan", "metal", "d3d12", "software", "opengl", "opengl_es" or "webgpu".
[[nodiscard]] std::string_view backend_name(Backend backend);

// Straight (not premultiplied) RGBA, each from 0 to 1.
struct Color {
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 1.0F;
};

// How frames wait for the display.
enum class VsyncMode : std::uint8_t {
    Disabled, // present at once: lowest latency, may tear; Enabled where unsupported
    Enabled,  // wait for the display's refresh: no tearing, the default
    Adaptive, // like Enabled, but a late frame presents at once; Enabled where unsupported
    Mailbox,  // present the newest finished frame each refresh: no tearing, low latency; Enabled
              // where unsupported
};

// "disabled", "enabled", "adaptive" or "mailbox".
[[nodiscard]] std::string_view vsync_mode_name(VsyncMode mode);
// The mode with this name, or nullopt.
[[nodiscard]] std::optional<VsyncMode> parse_vsync_mode(std::string_view name);

// What a window shows behind everything: the default clear color.
inline constexpr Color kDefaultClearColor{.r = 0.3F, .g = 0.3F, .b = 0.3F, .a = 1.0F};

// The widest and tallest texture every GPU takes.
inline constexpr std::uint32_t kMaxTextureSize = 16384;

// A texture. None draws as plain white, and as a frame's target it means the window.
// NOLINTNEXTLINE(performance-enum-size): ids count up, past 255
enum class TextureId : std::uint32_t { None = 0 };

enum class Filter : std::uint8_t {
    Linear,  // smooth when scaled, the default
    Nearest, // sharp texels, for pixel art
};

// How a texture's texels are stored. The compressed formats are blocks of 4x4 texels in 16 bytes,
// which GPUs sample as they are, so they take a quarter of RGBA8's memory: BC7 on desktop GPUs,
// ASTC on phones' and Apple's. Their textures are 4, 8, 12... texels wide and high. Half-float
// RGBA holds light beyond 1, such as a lightmap's, linear, and every device samples it.
enum class TextureFormat : std::uint8_t {
    Rgba8,   // straight-alpha RGBA, 4 bytes a texel
    Bc7,     // BC7 (BPTC), RGBA
    Astc4x4, // ASTC LDR, RGBA, in 4x4 blocks
    Rgba16F, // RGBA as IEEE half floats, little-endian, 8 bytes a texel
};

// "rgba8", "bc7", "astc_4x4" or "rgba16f".
[[nodiscard]] std::string_view texture_format_name(TextureFormat format);
// The format with this name, or nullopt.
[[nodiscard]] std::optional<TextureFormat> parse_texture_format(std::string_view name);

[[nodiscard]] constexpr bool is_compressed(TextureFormat format) noexcept {
    return format == TextureFormat::Bc7 || format == TextureFormat::Astc4x4;
}

struct TextureDesc {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Filter filter = Filter::Linear;
    // Frames can draw into it and read_texture can read it back. Only RGBA8 textures can.
    bool render_target = false;
    // The texels create_texture and update_texture take. A device that can't sample a
    // compressed format (supports) decodes it, and keeps the texture as RGBA8.
    TextureFormat format = TextureFormat::Rgba8;
    // Above 0, a reflection atlas instead (Reflections3D): that many cubes of half-float RGBA
    // faces width texels across (a power of two from 32 to 2048, and height the same), each with
    // the levels of a radiance cube that size, at most kMaxReflectionCubes. Only frames that
    // capture into it (ProbeCapture) draw into it, and nothing else reads it: it takes no texels
    // and can't be read back. The OpenGL devices, which draw no probes, keep none.
    std::uint32_t cubes = 0;
    // MetalFX's spatial scaler can write it, as metalfx_spatial's target. Only render targets
    // can be.
    bool scaled_into = false;
};

// The bytes a texture's texels take: 4 a texel in RGBA8, 1 in the compressed formats and 8 in
// half-float RGBA. Textures have no mipmaps; a reflection atlas's cubes take 8 bytes a texel at
// each of their levels.
[[nodiscard]] constexpr std::uint64_t texture_bytes(const TextureDesc& desc) noexcept {
    if (desc.cubes > 0) {
        std::uint64_t texels = 0;
        for (std::uint32_t n = desc.width; n >= 4; n /= 2) {
            texels += std::uint64_t{n} * n;
        }
        return texels * 6 * 8 * desc.cubes;
    }
    const std::uint64_t texels = std::uint64_t{desc.width} * desc.height;
    if (desc.format == TextureFormat::Rgba16F) {
        return texels * 8;
    }
    return is_compressed(desc.format) ? texels : texels * 4;
}

// A float as an IEEE half float's bits, rounded to the nearest (ties to even), as GPUs convert;
// beyond the largest half it is infinity, and NaN stays NaN.
[[nodiscard]] std::uint16_t float_to_half(float value) noexcept;
// A half float's bits as a float, exactly.
[[nodiscard]] float half_to_float(std::uint16_t bits) noexcept;

// A texture a material samples in slot 1, 2 or 3.
struct MaterialTexture {
    TextureId texture = TextureId::None; // None samples white
    bool repeat = false;                 // tile past the edges instead of stretching them

    bool operator==(const MaterialTexture&) const = default;
};

// How the frame's lights shade a draw (see light.hpp).
struct Shading {
    LightMode mode = LightMode::Unshaded;
    // Lit by lights whose item_cull_mask shares a bit with it, whose z range holds z_index and
    // whose layer range holds layer, the canvas layer it is drawn in (0 for the world).
    std::uint32_t light_mask = 1;
    std::int32_t z_index = 0;
    std::int32_t layer = 0;
    // Multiplies a Normal draw, as the AmbientTint2D of its canvas.
    std::array<float, 4> ambient{1.0F, 1.0F, 1.0F, 1.0F};
    // Where the draw's positions are in the coordinates lights use, for a draw in another canvas
    // than theirs: x' = [0] x + [1] y + [2] and y' = [3] x + [4] y + [5]. None takes them as they
    // are.
    std::optional<std::array<float, 6>> to_lights;
    // RGB normals, OpenGL style (green up), laid out as the draw's texture; None faces the
    // viewer.
    TextureId normal_map = TextureId::None;
    // Specular color and shininess, laid out likewise, times specular; None has no highlights.
    TextureId specular_map = TextureId::None;
    std::array<float, 4> specular{1.0F, 1.0F, 1.0F, 1.0F}; // rgb color, a shininess from 0 to 1

    bool operator==(const Shading&) const = default;
};

// A draw's texture read as a multichannel signed distance field: the median of its red, green and
// blue is the distance to the edge, 0.5 on it, and alpha is the true distance (msdfgen's MTSDF).
// Each pixel is the vertex color with coverage as alpha.
struct DistanceField {
    // How far the field reaches across its 0 to 1, in texels; 0 draws the texture as colors.
    float pixel_range = 0.0F;
    // Widens the shape by this many texels past its edge, for outlines; at most half the range,
    // less one.
    float outline = 0.0F;

    bool operator==(const DistanceField&) const = default;
};

// The coverage a distance field gives a pixel, from 0 to 1: texel is what the texture holds
// there, and scale is pixels of the target per texel. The material shader does the same, with
// scale from how the texture coordinates change across the screen.
[[nodiscard]] float distance_field_coverage(const std::array<float, 4>& texel,
                                            const DistanceField& field, float scale);

// A column-major 4x4 matrix: element (row, column) is at [column * 4 + row].
using Mat4 = std::array<float, 16>;

// How a draw colors its pixels: a blend mode, a program the material shader runs for each pixel
// (see material.hpp) and how lights shade it. The default draws the texture times the vertex
// color, mixed and unlit.
struct Material {
    BlendMode blend = BlendMode::Mix;
    // With no code, each pixel is the texture times the vertex color.
    MaterialProgram program;
    std::array<MaterialTexture, kMaterialTextureSlots - 1> textures{};
    Shading shading;
    // Draws the texture as a distance field instead; only with no program.
    DistanceField field;
    // Moves the draw's positions before the frame's view maps them to clip space, as a 2D camera
    // moves the world: the view times this. Lights shade the positions as given.
    std::optional<Mat4> transform;
    // A game's own shader (create_shader), drawn instead of a program: program has no code, and
    // its constants hold the shader's params and, at kShaderTimeConstant, the time.
    ShaderId shader = ShaderId::None;

    bool operator==(const Material&) const = default;
};

// One of a terrain's four ground textures, as the Terrain3D plugin's: an albedo with a bump in
// alpha and a normal map (OpenGL style, green up) with roughness in alpha, tiled every uv_scale
// cells, and how much the color map tints it.
struct TerrainLayer {
    // NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture albedo_bump{};      // sRGB; None is white with a full bump
    MaterialTexture normal_roughness{}; // None is flat, roughness 1
    // NOLINTEND(readability-redundant-member-init)
    float uv_scale = 20.0F;
    float colormap_opacity = 1.0F;

    bool operator==(const TerrainLayer&) const = default;
};

// Terrain shading, as the Terrain3D plugin's Classic4 shader: four ground layers weighed by a
// splat map, depth-blended by their bumps, tinted by a color map whose alpha under 0.5 cuts holes,
// over a normal map of the terrain's shape. The maps cover the mesh's texture coordinates 0..1,
// a texel a cell of resolution across, and the ground layers tile across them. Normals in the
// normal map are in the mesh's space, packed as n * 0.5 + 0.5, and stand in for its own.
struct TerrainShading {
    bool enabled = false;
    // NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture colormap{};  // RGB tint, alpha the hole mask; None is white
    MaterialTexture splatmap{};  // each layer's weight in a channel; None weighs them alike
    MaterialTexture normalmap{}; // None faces up, along the mesh's +Y
    // NOLINTEND(readability-redundant-member-init)
    std::array<TerrainLayer, 4> layers{};
    std::uint32_t resolution = 1; // the maps' texels across, 1 to 16384
    bool depth_blending = true;
    // A runtime virtual texture's tile (VirtualTexture3D) in place of the layers: its ground color
    // (sRGB, roughness in alpha) and ground normal (as a layer's normal_roughness), sampled where
    // the maps' coordinate times virtual_rect's xy plus its zw falls. The color map's alpha still
    // cuts holes, and its normal map still shapes the ground.
    // NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture virtual_ground{}; // None: the layers
    MaterialTexture virtual_normal{};
    // NOLINTEND(readability-redundant-member-init)
    std::array<float, 4> virtual_rect{1.0F, 1.0F, 0.0F, 0.0F};

    bool operator==(const TerrainShading&) const = default;
};

// A mesh's baked light: a half-float RGBA texture (TextureFormat::Rgba16F) of the light reaching
// each texel, linear, sampled at the mesh's second texture coordinate (Vertex3D::uv2) times
// uv_rect's scale (zw) plus its offset (xy), with a bicubic filter or bilinearly, and times
// exposure (the camera's exposure over the one it was baked with). It is the mesh's ambient light:
// the scene's ambient light and the probes' leave it alone, and so do baked lights. Terrains take
// none.
struct LightmapShading {
    TextureId texture = TextureId::None; // None: no lightmap
    std::array<float, 4> uv_rect{0.0F, 0.0F, 1.0F, 1.0F};
    float exposure = 1.0F;
    bool bicubic = true; // a bicubic filter, not bilinear

    bool operator==(const LightmapShading&) const = default;
};

// The light a moving mesh takes from a BakedLighting3D's light probes: nine spherical harmonics
// coefficients in the world's space (l0; l1 for y, z and x; l2 for xy, yz, 3z²-1, xz and x²-y²),
// linear RGB, already times the camera's exposure over the one they were baked with. With enabled
// it is the mesh's ambient light, evaluated at each pixel's normal. The scene's ambient light and
// the probes' leave it alone, but baked lights still light it. A lightmap goes before it; terrains
// take none.
struct LightmapCapture {
    bool enabled = false;
    std::array<std::array<float, 3>, 9> sh{};

    bool operator==(const LightmapCapture&) const = default;
};

// The VoxelGIs a mesh traces (at most two), and the atlas their light is in: a texture of
// TextureFormat::Rgba8 made with Filter::Linear. Where they reach, their light goes over the sky's
// by how much their cones cover. In the clustered renderer only; lightmapped, captured and terrain
// draws take none.
struct VoxelGIShading {
    TextureId atlas = TextureId::None; // None: no VoxelLighting3D
    std::array<VoxelGIProbe, 2> probes{};
    std::uint32_t count = 0; // how many of probes it traces

    bool operator==(const VoxelGIShading&) const = default;
};

// A Surface3D: what each pixel of a mesh is. Colors are sRGB; textures are sampled at the mesh's
// texture coordinate times uv1_scale plus uv1_offset, and None samples white.
// How a mesh blends where it meets other meshes, in the clustered renderer's mesh blending
// (Scene3D::mesh_blend, src/mesh_blend.hpp). Two blending meshes blend across their seam when their
// ids differ and each one's layers share a bit with the other's mask.
struct MeshBlendShading {
    bool enabled = false;
    // Who the mesh is: draws with the same id never blend with each other, as a mesh's surfaces
    // or a group's meshes don't. scene3d gives each entity its own, or its MeshBlend3D group's.
    std::uint32_t id = 0;
    // The layers it is on, and those it blends with.
    std::uint32_t layers = 1;
    std::uint32_t mask = 0xFFFFFFFFU;
    // How far each side of a seam the blend reaches, in meters, before
    // MeshBlendSettings::size_rule picks the two meshes' size.
    float size = 0.1F;
    // How steep the blend is: 1 across the whole size, 2 across half of it; the two meshes'
    // average counts.
    float sharpness = 1.0F;
    // How much world-space noise moves the seam, in sizes, 0 to 1; the two meshes' average counts.
    float noise = 0.3F;
    // Which side the blend leans to, -1 to 1: the mesh with the higher bias spreads onto the other,
    // by half their difference of the size (a bias 2 above the other's leaves its own side alone).
    float bias = 0.0F;
    // Times the blend, 0 to 1; the smaller of the two meshes' counts.
    float strength = 1.0F;

    bool operator==(const MeshBlendShading&) const = default;
};

struct Material3D {
    std::array<float, 4> albedo{1.0F, 1.0F, 1.0F, 1.0F};
    // Each texture may be left out. NOLINTBEGIN(readability-redundant-member-init)
    MaterialTexture albedo_texture{}; // times albedo
    bool vertex_color_use_as_albedo = false;
    float metallic = 0.0F;
    MaterialTexture metallic_texture{}; // its metallic_channel, times metallic
    TextureChannel metallic_channel = TextureChannel::Red;
    float roughness = 1.0F;
    MaterialTexture roughness_texture{}; // its roughness_channel, times roughness
    TextureChannel roughness_channel = TextureChannel::Red;
    float specular = 0.5F;
    std::array<float, 3> emission{0.0F, 0.0F, 0.0F};
    float emission_energy = 1.0F;
    // Nits of emission, which scene3d multiplies emission_energy by with physical light units
    // before the draw; devices don't read it.
    float emission_intensity = 1000.0F;
    // Added to emission when it is a texture: None adds nothing.
    MaterialTexture emission_texture{};
    // A normal map, OpenGL style (green up), mixed in by normal_scale: None has none.
    MaterialTexture normal_texture{};
    // NOLINTEND(readability-redundant-member-init)
    float normal_scale = 1.0F;
    bool unshaded = false; // albedo as it is, unlit
    Transparency transparency = Transparency::Disabled;
    float alpha_scissor_threshold = 0.5F;
    // The grain of an AlphaHash mesh's dither: above 1 finer and noisier, below 1 coarser.
    float alpha_hash_scale = 1.0F;
    BlendMode blend = BlendMode::Mix; // how an Alpha mesh blends
    CullMode cull = CullMode::Back;
    std::array<float, 2> uv1_scale{1.0F, 1.0F};
    std::array<float, 2> uv1_offset{0.0F, 0.0F};
    bool disable_fog = false; // the scene's fog leaves it alone
    // Surface3D's rim: each light also lights the edges facing away from the camera,
    // rim_tint of the way from white to the albedo. 0 for none.
    float rim = 0.0F;
    float rim_tint = 0.0F;
    // Its clearcoat: a glossy coat over the surface, lit about the geometry's normal (not the
    // normal map's), its highlight as rough as clearcoat_roughness (0 to 1). 0 for none.
    float clearcoat = 0.0F;
    float clearcoat_roughness = 0.0F;
    // Its anisotropy, -1 to 1: highlights stretched along the tangent (above 0) or across it, as
    // brushed metal and hair. 0 for none.
    float anisotropy = 0.0F;
    // Its subsurface scattering, 0 to 1, in the clustered renderer: an opaque mesh's diffuse light
    // is blurred across the screen by how strong it is, through skin's profile with
    // subsurface_skin. 0 for none.
    float subsurface = 0.0F;
    bool subsurface_skin = false;
    // With subsurface above 0, its transmittance: light reaching the side away from each light
    // through less than transmittance_depth of the mesh, measured in the light's shadow map
    // (sRGB transmittance_color; skin's profile in its place with subsurface_skin), lighting
    // that side more by transmittance_boost.
    bool transmittance = false;
    std::array<float, 4> transmittance_color{1.0F, 1.0F, 1.0F, 1.0F};
    float transmittance_depth = 0.1F;
    float transmittance_boost = 0.0F;
    // How it blends where it meets other meshes, in the clustered renderer (an opaque or alpha
    // scissor mesh, not a game's shader with a vertex()).
    MeshBlendShading mesh_blend{}; // NOLINT(readability-redundant-member-init): may be left out
    // With terrain.enabled, the terrain's maps and layers give the albedo, roughness, normal and
    // holes, in place of the textures above; albedo, metallic, specular and the rest still count.
    TerrainShading terrain{}; // NOLINT(readability-redundant-member-init): may be left out
    // A baked lightmap, which stands in for the ambient light (and Light3D::baked lights).
    LightmapShading lightmap{}; // NOLINT(readability-redundant-member-init): may be left out
    // Light probes' light, for a mesh that moves.
    LightmapCapture capture{}; // NOLINT(readability-redundant-member-init): may be left out
    // VoxelGIs' light, for a mesh with neither.
    VoxelGIShading voxel_gi{}; // NOLINT(readability-redundant-member-init): may be left out
    // A game's spatial shader (create_shader with ShaderType::Spatial): its fragment() gives each
    // pixel's albedo, alpha, metallic, roughness, specular, emission, ambient occlusion and normal
    // in place of the fields and textures above, which still say how the mesh draws (transparency,
    // blend, cull, unshaded, disable_fog) and what lights it (lightmap, capture, voxel_gi). Not
    // with terrain shading.
    ShaderId shader = ShaderId::None;
    // The shader's params, at the constants and slots its source gave them, and the time in
    // kShaderTimeConstant's x.
    std::array<std::array<float, 4>, 32> shader_constants{};
    // NOLINTNEXTLINE(readability-redundant-member-init): may be left out
    std::array<MaterialTexture, kSpatialShaderTextures> shader_textures{};

    bool operator==(const Material3D&) const = default;
};

// A frame's lights: what lit draws are shaded by, each by those its Shading takes.
struct Lighting {
    std::vector<Light> lights; // up to kMaxLights
    // Point lights' textures, at their atlas_rect; None is white.
    TextureId atlas = TextureId::None;
    // Rows of kShadowMapWidth texels made with encode_shadow_depth, one per shadowed light, in a
    // texture created with Filter::Nearest.
    TextureId shadow_map = TextureId::None;
};

// One corner of a triangle: a position, a texture coordinate from (0, 0) at the texture's top
// left to (1, 1), and an RGBA color that multiplies the texture.
struct Vertex2D {
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::array<std::uint8_t, 4> rgba{255, 255, 255, 255};
};

// Maps pixels of a width x height target, origin at the top left and y down, to clip space.
[[nodiscard]] Mat4 pixel_projection(float width, float height);
// The matrix that applies b, then a. The same bits on every platform.
[[nodiscard]] Mat4 multiply(const Mat4& a, const Mat4& b);

struct Frame {
    TextureId target = TextureId::None; // None draws to the window
    Color clear;
    // Maps vertex positions to clip space. Left out, positions are pixels of the target.
    std::optional<Mat4> view{}; // NOLINT(readability-redundant-member-init): may be left out
    Lighting lighting{};        // NOLINT(readability-redundant-member-init): may be left out
    // What the frame's meshes are seen from and lit by. A frame with one has a depth buffer and
    // draws its meshes before its 2D draws, which go over them.
    std::optional<Scene3D> scene{}; // NOLINT(readability-redundant-member-init): may be left out
};

// RGBA pixels, 4 bytes each, in rows from the top.
struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
    // The same texels compressed, when the file held them so (a .ktx2 file): blocks in
    // block_format, which renderers upload in place of pixels where the device samples it.
    // pixels holds them decoded, for everything else.
    TextureFormat block_format = TextureFormat::Rgba8;
    std::vector<std::uint8_t>
        blocks{}; // NOLINT(readability-redundant-member-init): may be left out
};

// One system of a chain a device runs (RenderDevice::process_particle_chain): its steps, with its
// process material, naming the shapes they collide with by their place in shapes. For a system
// with trails, the steps start with history steps it ran already, which its copies run behind
// (ParticleChainLink::history).
struct ParticleRun {
    ParticlesId particles = ParticlesId::None;
    const ParticleProcess* process = nullptr;
    std::span<const ParticleStep> steps;
    std::span<const ParticleShape> shapes;
    std::size_t history = 0;
};

// Which of Apple's MetalFX scalers a device runs (RenderDevice::metalfx): only the GPU device on
// Metal does, on macOS 13 and iOS 16 or later with a GPU MetalFX takes. The temporal one takes
// render scales (the render size over the screen's) from min_scale to max_scale.
struct MetalFxSupport {
    bool spatial = false;
    bool temporal = false;
    float min_scale = 1.0F;
    float max_scale = 1.0F;

    bool operator==(const MetalFxSupport&) const = default;
};

struct Stats {
    std::uint64_t frames = 0;    // frames drawn, not counting skipped ones
    std::uint64_t draws = 0;     // draw calls sent to the GPU, after batching
    std::uint64_t triangles = 0; // triangles drawn
    // Mesh draws the camera's passes left out because their box is out of view, cumulative as
    // draws is. Draws that only cast shadows (ShadowsOnly) are never in those passes, so they
    // aren't counted. Counted by the software and OpenGL devices, which cull on the CPU; the GPU
    // devices cull in compute and don't read the result back, so they report 0.
    std::uint64_t meshes_culled = 0;
    std::uint32_t textures = 0;      // textures alive
    std::uint64_t texture_bytes = 0; // what they take on the GPU (texture_bytes)
    // The last frame's graph of passes, as Unity's render graph keeps one: the passes it ran and
    // left out, the device passes they were recorded in (compute passes next to each other share
    // one), and its transient textures' bytes, each alone and as they share allocations whose uses
    // don't overlap. Zero where a device keeps none.
    std::uint32_t graph_passes = 0;
    std::uint32_t graph_culled = 0;
    std::uint32_t graph_groups = 0;
    std::uint64_t transient_bytes = 0;
    std::uint64_t transient_allocated_bytes = 0;
    // The pipelines warm_up can make (see pipelines()): those made so far, and those made on
    // demand, the first time a frame needed them, each a stall warm_up would have saved.
    std::uint32_t pipelines = 0;
    std::uint64_t pipelines_on_demand = 0;
};

// The objects of the native API a GPU device draws with, each unretained: on Vulkan, instance,
// physical_device, device and queue are the VkInstance, VkPhysicalDevice, VkDevice and VkQueue, and
// queue_family is the queue's family; on Direct3D 12, device and queue are the ID3D12Device and
// ID3D12CommandQueue; on Metal, the id<MTLDevice> and id<MTLCommandQueue>. On OpenGL, gl says which
// window system the context is on, and device is the context (EGLContext, GLXContext or HGLRC),
// instance its display (EGLDisplay, the X11 Display* or the window's HDC) and physical_device its
// config (EGLConfig or GLXFBConfig), with the GLX window and visual and get_proc_address,
// eglGetProcAddress on EGL. The software device has none.
struct NativeDevice {
    // The window system an OpenGL context is on.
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

// A texture as the native API holds it: one of a temporal upscaler's textures, or an OpenXR
// swapchain's image. On a GPU device, image is the VkImage (and view its
// VkImageView of the whole image), the ID3D12Resource or the id<MTLTexture>, and format its
// VkFormat, DXGI_FORMAT or MTLPixelFormat; on OpenGL, image is the texture's name and format its
// internal format; pixels is empty. On the software device, pixels holds
// its values, rows top to bottom and each pixel's channels together, and the rest is empty.
struct NativeTexture {
    void* image = nullptr;
    void* view = nullptr;
    std::uint32_t format = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::span<float> pixels{}; // NOLINT(readability-redundant-member-init)
};

class RenderDevice {
public:
    RenderDevice() = default;
    RenderDevice(const RenderDevice&) = delete;
    RenderDevice& operator=(const RenderDevice&) = delete;
    RenderDevice(RenderDevice&&) = delete;
    RenderDevice& operator=(RenderDevice&&) = delete;
    virtual ~RenderDevice() = default;

    [[nodiscard]] virtual Backend backend() const = 0;

    // Whether the device samples textures of a format as they are. Every device takes every
    // format; one it doesn't sample, it decodes to RGBA8 when the texture is made.
    [[nodiscard]] virtual bool supports(TextureFormat format) const = 0;
    // A texture of desc's size, filled with texels in desc's format (texture_bytes of them) or,
    // for RGBA8, transparent black.
    [[nodiscard]] virtual Result<TextureId>
    create_texture(const TextureDesc& desc, std::span<const std::uint8_t> texels = {}) = 0;
    // Replaces every texel, given in the texture's format. Draws are sent at end_frame, so an
    // update during a frame shows in all of that frame's draws.
    [[nodiscard]] virtual Result<void> update_texture(TextureId texture,
                                                      std::span<const std::uint8_t> texels) = 0;
    virtual void destroy_texture(TextureId texture) = 0;

    // A game's shader for materials to draw with. Fails when the shader has no code for this
    // backend, or the backend refuses it. The null device takes any.
    [[nodiscard]] virtual Result<ShaderId> create_shader(const CompiledShader& shader) = 0;
    // A shader in use by the frame being built goes once the frame is sent.
    virtual void destroy_shader(ShaderId shader) = 0;

    // A particle system of amount particles, from 1 to kMaxParticles, none of them live; with
    // trails of trail particles each (particles.hpp), from 2 to kMaxParticleTrail, or 1 for
    // none, and amount times trail at most kMaxParticles.
    [[nodiscard]] virtual Result<ParticlesId> create_particles(std::uint32_t amount,
                                                               std::uint32_t trail = 1) = 0;
    // A system in use by the frame being built goes once the frame is sent.
    virtual void destroy_particles(ParticlesId particles) = 0;
    // Runs a chain of systems, each a sub-emitter of the one before, as process_particle_chain
    // does: each its steps with its process material, in order after the steps before, the
    // links' steps in lockstep. The systems are different ones, at most kMaxParticleChain, with
    // as many steps each after their history. The GPU device runs them on the GPU: during a frame,
    // when the frame is sent, ahead of its draws; outside one, at once. The null device keeps no
    // particles and runs nothing.
    [[nodiscard]] virtual Result<void>
    process_particle_chain(std::span<const ParticleRun> chain) = 0;
    // Runs steps on one system; each step names the shapes its particles collide with by their
    // place in shapes.
    [[nodiscard]] Result<void> process_particles(ParticlesId particles,
                                                 const ParticleProcess& process,
                                                 std::span<const ParticleStep> steps,
                                                 std::span<const ParticleShape> shapes = {}) {
        const ParticleRun run{
            .particles = particles, .process = &process, .steps = steps, .shapes = shapes};
        return process_particle_chain({&run, 1});
    }
    // Draws a system's particles as they are after the steps run so far, as quads (ParticleDraw)
    // with a texture and a material, as draw does: two triangles a particle, or a ribbon each
    // for a system with trails.
    [[nodiscard]] virtual Result<void> draw_particles(ParticlesId particles, TextureId texture,
                                                      const ParticleDraw& look,
                                                      const Material& material) = 0;
    // Waits for the GPU, then returns a system's particles, its trails' copies after them; not
    // during a frame. The null device's are none live.
    [[nodiscard]] virtual Result<std::vector<Particle>> read_particles(ParticlesId particles) = 0;

    // A 3D particle system (particles3d.hpp) of amount particles, from 1 to kMaxParticles3D, none
    // of them live. The GPU and WebGPU devices run 3D systems in compute shaders; these
    // definitions keep and run them on the CPU, with process_particles_3d and
    // particle_mesh_vertices_3d, for the others. The null device keeps none.
    // Defined here so RenderDevice still has no key function (see metalfx_spatial).
    [[nodiscard]] virtual Result<Particles3DId> create_particles_3d(std::uint32_t amount) {
        return particles_3d_.create(amount);
    }
    // A system in use by the frame being built goes once the frame is sent.
    virtual void destroy_particles_3d(Particles3DId particles) { particles_3d_.destroy(particles); }
    // Runs steps on a 3D system, in order after the steps before.
    [[nodiscard]] virtual Result<void> process_particles_3d(Particles3DId particles,
                                                            const ParticleProcess3D& process,
                                                            std::span<const ParticleStep3D> steps) {
        return particles_3d_.process(particles, process, steps);
    }
    // Fills mesh, made with the system's amount times source's vertices, with a copy of source
    // at each particle as it is after the steps run so far (ParticleMeshDraw3D), as update_mesh
    // does: not during a frame. The mesh's triangles must be source's, repeated per particle.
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
    // Returns a 3D system's particles as they are after the steps run so far; not during a
    // frame. The null device's are none live.
    [[nodiscard]] virtual Result<std::vector<Particle3D>>
    read_particles_3d(Particles3DId particles) {
        auto live = particles_3d_.particles(particles);
        if (!live) {
            return live.error();
        }
        return std::vector<Particle3D>(live.value().begin(), live.value().end());
    }

    // A mesh of vertices, every three indices a triangle, each index below the vertex count, or
    // every three vertices a triangle when there are no indices. At most kMaxMeshVertices. lods are
    // coarser versions of its triangles over the same vertices, each a list of indices that
    // draw_mesh can draw in place of the mesh's own.
    [[nodiscard]] virtual Result<MeshId>
    create_mesh(std::span<const Vertex3D> vertices, std::span<const std::uint32_t> indices,
                std::span<const std::span<const std::uint32_t>> lods = {}) = 0;
    // Replaces a mesh's vertices with as many new ones, keeping its triangles, as a skinned
    // mesh's are replaced each frame; not during a frame. A frame with TAA (Scene3D::use_taa)
    // moves its pixels by how far each vertex moved since the last such frame that drew it.
    [[nodiscard]] virtual Result<void> update_mesh(MeshId mesh,
                                                   std::span<const Vertex3D> vertices) = 0;
    // Replaces a mesh's triangles with indices, keeping its vertices, as a virtualized surface's
    // cut changes each time the camera moves; not during a frame. The indices are more than none,
    // a multiple of 3 and each below the mesh's vertex count (a mesh never draws its vertices in
    // order here, as create_mesh's none do). They may be more than the mesh had. The mesh's bounds
    // stay as they were, and its LODs go: draw_mesh draws lod 0 only afterwards.
    [[nodiscard]] virtual Result<void>
    update_mesh_indices(MeshId mesh, std::span<const std::uint32_t> indices) = 0;
    // A mesh in use by the frame being built goes once the frame is sent.
    virtual void destroy_mesh(MeshId mesh) = 0;

    // Whether it moves skinned meshes' vertices on the GPU (create_skin and skin_mesh): the GPU
    // device on Vulkan and Metal and the WebGPU device. Elsewhere scene3d skins on the CPU and
    // calls update_mesh.
    [[nodiscard]] virtual bool gpu_skinning() const { return false; }
    // Whether it culls the camera's mesh draws against the view on the GPU, in compute, and draws
    // what is left by indirect draws (mesh_cull.hlsl): the GPU device on every backend, Direct3D
    // 12 included, and the WebGPU device. The software and OpenGL devices cull on the CPU, and the
    // null device draws nothing. The compute pipeline is made at the first frame that culls, so a
    // true here doesn't promise it built: if it fails the device logs a warning and draws every
    // mesh.
    [[nodiscard]] virtual bool gpu_culling() const { return false; }
    // Keeps what a skin moves on the device: its rest vertices, weights and blend shapes.
    [[nodiscard]] virtual Result<SkinId> create_skin(const SkinDesc& /*desc*/) {
        return Error{ErrorCode::NotFound, "this device skins on the CPU"};
    }
    // Replaces mesh's vertices, which are as many as the skin's, with the skin's rest vertices
    // moved by its blend shapes at shape_weights (those of 0 take no part), then by joints, as
    // scene3d's blend_vertices and skin_vertices do; on the GPU before the next frame draws, as
    // update_mesh would, so TAA sees how far they moved. Not during a frame. low and high bound
    // the moved vertices, as set_mesh_bounds.
    [[nodiscard]] virtual Result<void> skin_mesh(MeshId /*mesh*/, SkinId /*skin*/,
                                                 std::span<const SkinJoint> /*joints*/,
                                                 std::span<const float> /*shape_weights*/,
                                                 std::array<float, 3> /*low*/,
                                                 std::array<float, 3> /*high*/) {
        return Error{ErrorCode::NotFound, "this device skins on the CPU"};
    }
    virtual void destroy_skin(SkinId /*skin*/) {}

    // Whether it bakes texture graphs on the GPU (bake_texture_graph), in compute passes of
    // shaders/texture_graph.hlsl: the GPU device on Vulkan and Metal and the WebGPU device.
    [[nodiscard]] virtual bool gpu_texture_graphs() const { return false; }
    // Runs a texture graph program's passes and returns the slots asked for, in order, as
    // run_texture_graph does; not during a frame. Devices that bake on the GPU hold to the CPU
    // twin within a step of 8 bits a channel; the rest run the twin, so headless runs make the
    // same texels everywhere.
    [[nodiscard]] virtual Result<std::vector<GraphTexels>>
    bake_texture_graph(const TextureGraphProgram& program, std::span<const std::uint32_t> outputs) {
        return run_texture_graph(program, outputs);
    }

    // Whether it solves glued grains' passes on the GPU (solve_grains), in compute passes of
    // shaders/grains.hlsl: the GPU device on Vulkan and Metal and the WebGPU device.
    [[nodiscard]] virtual bool gpu_grains() const { return false; }
    // Runs a substep's solver passes over grains and returns where they end, with their phases,
    // as render::solve_grains does; not during a frame. Devices that solve on the GPU hold to the
    // CPU twin within float rounding; the rest run the twin.
    [[nodiscard]] virtual Result<std::vector<std::array<float, 4>>>
    solve_grains(const GrainsSolveDesc& desc) {
        return render::solve_grains(desc);
    }

    // Starts a frame and clears its target. Returns false when there is nothing to draw to,
    // such as a minimized window: draws are still checked but dropped, and end_frame ends it.
    [[nodiscard]] virtual Result<bool> begin_frame(const Frame& frame) = 0;
    // Draws triangles, every three vertices one, with a texture or None for plain color, and a
    // material. Draws in a row with the same texture and an equal material are batched into one
    // GPU draw.
    [[nodiscard]] virtual Result<void> draw(TextureId texture, std::span<const Vertex2D> vertices,
                                            const Material& material) = 0;
    // Draws with the default material: the texture times the vertex color.
    [[nodiscard]] Result<void> draw(TextureId texture, std::span<const Vertex2D> vertices) {
        return draw(texture, vertices, Material{});
    }
    // Draws a mesh in the frame's scene, moved into the world by transform and colored by material,
    // if one of layers' bits is in a light's cull_mask, lit by that light. Opaque and alpha scissor
    // meshes are drawn first, nearest first, then alpha meshes, farthest first; all before the
    // frame's 2D draws. shadows says which lights' shadow maps it is drawn into; alpha meshes cast
    // no shadows. previous is where the mesh was in the frame before, from which a frame with TAA
    // works out how far its pixels moved; without it, the mesh stood still. lod picks the
    // triangles: the mesh's own (0), or those of the lod-th of the LODs it was made with, in its
    // shadows too.
    [[nodiscard]] virtual Result<void>
    draw_mesh(MeshId mesh, const Mat4& transform, const Material3D& material,
              std::uint32_t layers = 1, ShadowCasting shadows = ShadowCasting::On,
              const std::optional<Mat4>& previous = std::nullopt, std::uint32_t lod = 0) = 0;
    // Sends the frame to the GPU, and to the window when it is the target.
    [[nodiscard]] virtual Result<void> end_frame() = 0;

    // Waits for the GPU, then returns a render target's pixels.
    [[nodiscard]] virtual Result<Image> read_texture(TextureId texture) = 0;

    // Changes how frames presented to the window wait for the display, from the next frame.
    // Returns the mode in effect, which falls back to Enabled where the requested one isn't
    // supported. Without a window there is nothing to present, so the mode is only recorded.
    virtual VsyncMode set_vsync(VsyncMode mode) = 0;
    [[nodiscard]] virtual VsyncMode vsync() const = 0;

    [[nodiscard]] virtual Stats stats() const = 0;

    // The pipelines it made on demand or by warm_up, as keys a .warmup.json file keeps, in the
    // order they were first made: 2D, meshes' and the prepasses', which games make the most of.
    // Devices that make no pipelines (the software, OpenGL and null devices) list none.
    [[nodiscard]] virtual std::vector<PipelineKey> pipelines() const { return {}; }
    // Makes the pipelines keys name now, so no frame stalls making them. One drawing with a game's
    // shader that isn't made yet waits, and is made when create_shader makes it. Devices that make
    // no pipelines make none.
    virtual Result<WarmUp> warm_up(std::span<const PipelineKey> /*keys*/) { return WarmUp{}; }

    // The MetalFX scalers the device runs; none but on Metal.
    [[nodiscard]] virtual MetalFxSupport metalfx() const { return {}; }
    // How many samples a pixel of the target has summed over its path-traced frames
    // (Scene3D::path_trace) since they started over; 0 on a device that doesn't trace paths.
    [[nodiscard]] virtual std::uint32_t path_samples(TextureId /*target*/) const { return 0; }
    // Whether it traces rays for a frame's ray-traced effects (Scene3D::ray_tracing) and paths
    // (Scene3D::path_trace); one that doesn't draws them the raster way.
    [[nodiscard]] virtual bool ray_tracing() const { return false; }
    // Traces a lightmap's light (bake.hpp) on the GPU, outside any frame, waiting for it: the GPU
    // device on Vulkan with ray queries. Elsewhere an error, and scene3d traces the bake on the
    // CPU.
    virtual Result<LightmapTraced> trace_lightmap(const LightmapTrace& /*trace*/) {
        return Error{ErrorCode::NotFound, "this device doesn't trace rays"};
    }
    // Scales source, a render target, over target, a larger one made scaled_into, with MetalFX's
    // spatial scaler, outside any frame. Its colors are taken as they are drawn, not linear.
    // Fails where metalfx() has no spatial scaler.
    // Defined here so RenderDevice has no key function: its vtable and type are then made
    // wherever it is derived from, as tests built with RTTI need.
    [[nodiscard]] virtual Result<void> metalfx_spatial(TextureId /*source*/, TextureId /*target*/) {
        return make_error(ErrorCode::InvalidArgument,
                          "this device has no MetalFX scaler: only the GPU device on Metal does, "
                          "on macOS 13 and iOS 16 or later");
    }

    // Writes into into, a render target of target's size, the frame halfway between target's
    // last two frames, as AMD's FSR 3 frame generation makes it, outside any frame: the game's
    // motion vectors and depth where its last frame drew meshes with Scene3D::frame_generation,
    // and the optical flow of the two pictures everywhere. A first frame, a frame after a scene
    // change and one whose frame before wasn't generated from give target's last frame as it is.
    // Fails where generates_frames is false.
    [[nodiscard]] virtual Result<void> generate_frame(TextureId /*target*/, TextureId /*into*/) {
        return make_error(ErrorCode::InvalidArgument,
                          "this device doesn't generate frames: the software, GPU and WebGPU "
                          "devices do");
    }
    // Whether generate_frame works: on the software, GPU and WebGPU devices, not the OpenGL and
    // null ones.
    [[nodiscard]] virtual bool generates_frames() const { return false; }
    // Writes into into's render targets, each of target's size, the frames between target's last
    // two, earliest first (into[i] is (i + 1) / (into.size() + 1) of the way), outside any frame:
    // with the game's frame generator named generator (frame_generator.hpp), as many as it makes,
    // on a device that runs them (runs_frame_generators); with "" the engine's own, one
    // (generate_frame). A generator's failure is returned, and into's targets hold what they did.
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

    // The device's native objects, as an OpenXR runtime's session binds them: the GPU device's,
    // else empty.
    [[nodiscard]] virtual NativeDevice native_device() const { return {}; }
    // Copies source, a render target, into target, a native image of its size such as an OpenXR
    // swapchain's, after what the device sent before, outside any frame. The copy is of the
    // bits: on Vulkan target's format is VK_FORMAT_R8G8B8A8_SRGB or _UNORM, on Direct3D 12
    // DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, _UNORM or _TYPELESS, and an sRGB one shows the colors as
    // the window does. target is in the state OpenXR hands a color swapchain image over in
    // (VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, D3D12_RESOURCE_STATE_RENDER_TARGET) and is left
    // so. On OpenGL, target is a GL_SRGB8_ALPHA8 or GL_RGBA8 texture in this device's context,
    // its rows from the bottom up as OpenXR's are, and the copy turns the picture over to fit.
    // The GPU device on Vulkan and Direct3D 12 and the OpenGL devices copy.
    virtual Result<void> copy_to_native(TextureId /*source*/, const NativeTexture& /*target*/) {
        return make_error(ErrorCode::InvalidArgument,
                          "this device can't copy into native images: only the GPU device on "
                          "Vulkan and Direct3D 12 and the OpenGL devices can");
    }

    // Calls callback just before a frame for the window is handed to the display (false) and
    // just after (true), for a vendor's latency markers (latency.hpp); empty stops it. The GPU
    // device and the OpenGL devices present, so they call it; the others have no window to.
    void on_present(std::function<void(bool after)> callback) { on_present_ = std::move(callback); }
    // What a device calls around presenting a frame.
    void presenting(bool after) const {
        if (on_present_) {
            on_present_(after);
        }
    }

protected:
    // Gives a mesh made here the box round it from low to high in place of its vertices', until
    // its vertices change: fill_particle_mesh's box (ParticleMeshDraw3D::box_low and box_high).
    virtual void set_mesh_bounds(MeshId /*mesh*/, std::array<float, 3> /*low*/,
                                 std::array<float, 3> /*high*/) {}

private:
    detail::ParticleStore3D particles_3d_;
    std::vector<Vertex3D> particle_vertices_;
    std::function<void(bool after)> on_present_;
};

// What an OpenXR runtime asks of the GPU device it shows. On Vulkan the runtime makes the instance
// and the device and names the GPU (xrCreateVulkanInstanceKHR, xrCreateVulkanDeviceKHR and
// xrGetVulkanGraphicsDevice2KHR): each hook takes the Vulkan structures and handles as pointers,
// and get_instance_proc_addr is vkGetInstanceProcAddr, and returns a VkResult. On Direct3D 12 the
// runtime names the adapter by its LUID, HighPart in the upper 32 bits.
struct XrDeviceHooks {
    std::function<int(const void* create_info, void* get_instance_proc_addr, void** instance)>
        create_vulkan_instance;
    std::function<int(void* instance, void** physical_device)> vulkan_physical_device;
    std::function<int(void* physical_device, const void* create_info, void* get_instance_proc_addr,
                      void** device)>
        create_vulkan_device;
    std::int64_t d3d12_adapter = 0;
    void* metal_device = nullptr; // the id<MTLDevice> to draw with, unretained
};

struct DeviceOptions {
    // The window to draw to. Without one, only render-target textures can be drawn to.
    SDL_Window* window = nullptr;
    // "auto" picks the GPU backend SDL finds best, or on the web WebGPU where the browser has it
    // and WebGL 2 elsewhere; "null", "vulkan", "metal", "d3d12", "opengl", "opengl_es" or "webgpu"
    // asks for one. The OpenGL drivers are the compatibility renderer, drawing to a window made
    // with SDL_WINDOW_OPENGL: "opengl" is OpenGL 3.3 on Windows, macOS and Linux, falling back to
    // OpenGL ES 3.0 where that doesn't start, and "opengl_es" is OpenGL ES 3.0, which is all
    // Android and iOS have, and WebGL 2 on the web. "webgpu" is the browser's WebGPU, which only
    // web builds have; web/webgpu.js asks for its device before main() runs.
    std::string driver = "auto";
    // Turns on the GPU API's validation, which is slow.
    bool debug = false;
    // An OpenXR runtime's part in making the device, for "vulkan", "d3d12" or "metal"; the device
    // then shows in the runtime's headset.
    const XrDeviceHooks* xr = nullptr;
};

// Creates a device. Fails if the driver is unknown, or no GPU backend works for a GPU driver.
[[nodiscard]] Result<std::unique_ptr<RenderDevice>> create_device(const DeviceOptions& options);

// A frame of only the clear color, drawn to the window: what a window shows until there is
// something to draw. Does nothing on the null and software devices, which have no window.
[[nodiscard]] Result<void> draw_empty_frame(RenderDevice& device, const Color& clear);

// create_device, or the null device with a logged warning if that fails, so a game still runs
// where no GPU backend works, such as a server.
[[nodiscard]] std::unique_ptr<RenderDevice> create_device_or_null(const DeviceOptions& options);

// Whether a driver draws with OpenGL, so the window it draws to must be made with
// SDL_WINDOW_OPENGL.
[[nodiscard]] bool uses_opengl(std::string_view driver);

// The driver to make the window for and create the device with: "opengl" for "auto", "vulkan",
// "metal", "d3d12" or "webgpu" when fallback_to_opengl is set, that GPU backend doesn't work here
// and the video driver has OpenGL, and the driver itself otherwise. Asks SDL whether the backend
// works, starting its video if nothing has. On the web, "auto" needs no fallback: it is WebGL 2
// where there is no WebGPU.
[[nodiscard]] std::string choose_driver(const std::string& driver, bool fallback_to_opengl);

// The null device: it keeps textures and counts frames and triangles but draws nothing. Reading a
// render target returns the color its last frame cleared it to.
[[nodiscard]] std::unique_ptr<RenderDevice> create_null_device();

// The software device: it draws on the CPU, into render-target textures only, as the GPU device's
// shaders would, with their CPU twins (run_program, shade and distance_field_coverage), and
// covers the same pixels a GPU does. Much slower than a GPU, but it needs none and draws the same
// on every machine, so frame captures use it. It traces paths (Scene3D::path_trace) on pool's
// threads when given one, and gets the same pixels on any number of them.
[[nodiscard]] std::unique_ptr<RenderDevice> create_software_device(jobs::Pool* pool = nullptr);

} // namespace slash::render
