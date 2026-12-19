// Only web builds compile it (engine/render/CMakeLists.txt); the guard keeps tools that read every
// source, such as clang-tidy, from compiling it elsewhere.
#ifdef __EMSCRIPTEN__

#include "webgpu_device.hpp"

#include "checks.hpp"
#include "compositor.hpp"
#include "decal.hpp"
#include "forward_post.hpp"
#include "forward_post_shaders.hpp"
#include "frame_generation.hpp"
#include "frame_generation_draw_shaders.hpp"
#include "frame_generation_shaders.hpp"
#include "frame_graph.hpp"
#include "fsr2.hpp"
#include "fsr2_accumulate_shaders.hpp"
#include "fsr2_depth_clip_shaders.hpp"
#include "fsr2_dilate_shaders.hpp"
#include "fsr2_lock_shaders.hpp"
#include "fsr2_luma_shaders.hpp"
#include "fsr2_rcas_shaders.hpp"
#include "fsr2_reconstruct_shaders.hpp"
#include "fsr3.hpp"
#include "fsr3_accumulate_shaders.hpp"
#include "fsr3_instability_shaders.hpp"
#include "fsr3_lock_shaders.hpp"
#include "fsr3_prepare_shaders.hpp"
#include "fsr3_pyramid_shaders.hpp"
#include "fsr3_reactivity_shaders.hpp"
#include "fsr3_reconstruct_shaders.hpp"
#include "fsr3_reduce_shaders.hpp"
#include "fsr3_shading_change_shaders.hpp"
#include "grains_gpu.hpp"
#include "grains_shaders.hpp"
#include "material_shaders.hpp"
#include "mesh_blend.hpp"
#include "mesh_blend_id_shaders.hpp"
#include "mesh_blend_shaders.hpp"
#include "mesh_clustered_shaders.hpp"
#include "mesh_cull.hpp"
#include "mesh_cull_shaders.hpp"
#include "mesh_instanced_shaders.hpp"
#include "mesh_motion_instanced_shaders.hpp"
#include "mesh_motion_shaders.hpp"
#include "mesh_normal_shaders.hpp"
#include "mesh_shaders.hpp"
#include "mesh_shading.hpp"
#include "mesh_subsurface_shaders.hpp"
#include "particle_layout.hpp"
#include "particle_layout_3d.hpp"
#include "particles_draw_shaders.hpp"
#include "particles_emit_shaders.hpp"
#include "particles_mesh_3d_shaders.hpp"
#include "particles_process_3d_shaders.hpp"
#include "particles_process_shaders.hpp"
#include "particles_sort_3d_shaders.hpp"
#include "particles_stages_3d_shaders.hpp"
#include "path_trace.hpp"
#include "post_shaders.hpp"
#include "post_shading.hpp"
#include "radiance_shaders.hpp"
#include "ray_shadows.hpp"
#include "reflection.hpp"
#include "sdfgi_gather_shaders.hpp"
#include "sdfgi_gpu.hpp"
#include "sdfgi_shaders.hpp"
#include "sdfgi_voxelize_shaders.hpp"
#include "shader_code.hpp"
#include "shadow_shaders.hpp"
#include "skin_gpu.hpp"
#include "skin_shaders.hpp"
#include "sky_shaders.hpp"
#include "sky_shading.hpp"
#include "sprite_shaders.hpp"
#include "ssao.hpp"
#include "ssao_shaders.hpp"
#include "ssr.hpp"
#include "ssr_shaders.hpp"
#include "ssr_trace_shaders.hpp"
#include "subsurface.hpp"
#include "subsurface_shaders.hpp"
#include "taa.hpp"
#include "taa_shaders.hpp"
#include "texture_graph_gpu.hpp"
#include "texture_graph_shaders.hpp"
#include "uniforms.hpp"
#include "volumetric_fog.hpp"
#include "volumetric_fog_shaders.hpp"
#include "volumetric_fog_sky_shaders.hpp"

#include "slash/core/log.hpp"
#include "slash/render/image.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <emscripten/em_js.h>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <webgpu/webgpu.h>

// What web/webgpu.js got from the browser before main(), in Module.slashWebGpu.
EM_JS_DEPS(slash_webgpu, "$WebGPU,$addRunDependency,$removeRunDependency,$stringToNewUTF8");

// Whether there is a device.
EM_JS(int, slash_webgpu_ready, (), {
    const state = Module["slashWebGpu"];
    return state && state.device ? 1 : 0;
});

// Why there is no device, as a string to free.
EM_JS(char*, slash_webgpu_unavailable, (), {
    const state = Module["slashWebGpu"];
    return stringToNewUTF8(state ? state.unavailable : "web/webgpu.js wasn't linked");
});

// The device as a new handle whose futures belong to instance.
EM_JS(WGPUDevice, slash_webgpu_import_device, (WGPUInstance instance),
      { return WebGPU.importJsDevice(Module["slashWebGpu"].device, instance); });

// The oldest error the device reported that nothing has taken yet, as a string to free, or null.
EM_JS(char*, slash_webgpu_take_error, (), {
    const state = Module["slashWebGpu"];
    return state && state.errors.length > 0 ? stringToNewUTF8(state.errors.shift()) : 0;
});

namespace slash::render::detail {
namespace {

// Textures are 8-bit RGBA, or the compressed formats the GPU samples.
constexpr WGPUTextureFormat kTextureFormat = WGPUTextureFormat_RGBA8Unorm;
// A clustered frame's world and glow's levels are half floats.
constexpr WGPUTextureFormat kHdrFormat = WGPUTextureFormat_RGBA16Float;
// Mesh blending's slots: each pixel's slot, its low byte in red and its high byte in green.
constexpr WGPUTextureFormat kMeshBlendSlotFormat = WGPUTextureFormat_RGBA8Unorm;
// Auto exposure's luminance textures: one float a texel. WebGPU filters no floats, so passes only
// load them.
constexpr WGPUTextureFormat kLuminanceFormat = WGPUTextureFormat_R32Float;
// The radiance's cubes are RGB10A2.
constexpr WGPUTextureFormat kRadianceFormat = WGPUTextureFormat_RGB10A2Unorm;
// Meshes draw over 32-bit float depth, which every WebGPU device has and suits reversed depth.
constexpr WGPUTextureFormat kDepthFormat = WGPUTextureFormat_Depth32Float;
// The clustered renderer's normal-roughness prepass draws into bytes.
constexpr WGPUTextureFormat kNormalFormat = WGPUTextureFormat_RGBA8Unorm;
// TAA's motion vectors are two half floats.
constexpr WGPUTextureFormat kVelocityFormat = WGPUTextureFormat_RG16Float;
// The largest shadow atlas: WebGPU's default maxTextureDimension2D.
constexpr std::uint32_t kMaxShadowAtlas = 8192;
// A mesh's vertices: drawn, written, and read as storage by SDFGI's voxelization and written as
// storage by GPU particles' meshes.
constexpr WGPUBufferUsage kMeshVertexUsage =
    WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst | WGPUBufferUsage_Storage;
// The layers of the screen array: SSAO's and SSR's, and with SDFGI the gather's in 5 and 6, as
// mesh.hlsl reads them (2 to 4 are the GPU device's rays, which WebGPU doesn't trace).
constexpr std::uint32_t kScreenLayers = 2;
constexpr std::uint32_t kSdfgiScreenLayers = 7;
// The most workgroups a dispatch runs along a side: WebGPU's default
// maxComputeWorkgroupsPerDimension.
constexpr std::uint32_t kMaxWorkgroups = 65535;

// FSR 2's passes, other than the reconstruct pass, and the formats each draws into.
enum class Fsr2Pass : std::uint8_t { Luma, Dilate, DepthClip, Lock, Accumulate, Rcas };
constexpr std::size_t kFsr2Passes = 6;
constexpr std::array kFsr2LumaTargets{WGPUTextureFormat_R16Float};
// The dilated depth, motion vectors and luma the locks are found in.
constexpr std::array kFsr2DilateTargets{WGPUTextureFormat_R32Float, WGPUTextureFormat_RG16Float,
                                        WGPUTextureFormat_R16Float};
// The prepared color and the reactive masks.
constexpr std::array kFsr2DepthClipTargets{WGPUTextureFormat_RGBA16Float,
                                           WGPUTextureFormat_RG8Unorm};
constexpr std::array kFsr2LockTargets{WGPUTextureFormat_R16Float};
// The color, the locks and the luma history.
constexpr std::array kFsr2AccumulateTargets{
    WGPUTextureFormat_RGBA16Float, WGPUTextureFormat_RG16Float, WGPUTextureFormat_RGBA8Unorm};
constexpr std::array kFsr2RcasTargets{WGPUTextureFormat_RGBA16Float};
// Threads in a group of the reconstruct pass, each way, as its [numthreads].
constexpr std::uint32_t kFsr2Threads = 8;

// A pass's WGSL, how many textures it loads and the formats it draws into.
struct Fsr2PassCode {
    std::string_view vertex;
    std::string_view fragment;
    std::uint32_t textures = 1;
    std::span<const WGPUTextureFormat> targets;
};

Fsr2PassCode fsr2_pass_code(Fsr2Pass pass) {
    switch (pass) {
    case Fsr2Pass::Luma:
        return {.vertex = shaders::kFsr2LumaVertexWgsl,
                .fragment = shaders::kFsr2LumaFragmentWgsl,
                .targets = kFsr2LumaTargets};
    case Fsr2Pass::Dilate:
        return {.vertex = shaders::kFsr2DilateVertexWgsl,
                .fragment = shaders::kFsr2DilateFragmentWgsl,
                .textures = 3,
                .targets = kFsr2DilateTargets};
    case Fsr2Pass::DepthClip:
        return {.vertex = shaders::kFsr2DepthClipVertexWgsl,
                .fragment = shaders::kFsr2DepthClipFragmentWgsl,
                .textures = 6,
                .targets = kFsr2DepthClipTargets};
    case Fsr2Pass::Lock:
        return {.vertex = shaders::kFsr2LockVertexWgsl,
                .fragment = shaders::kFsr2LockFragmentWgsl,
                .targets = kFsr2LockTargets};
    case Fsr2Pass::Accumulate:
        return {.vertex = shaders::kFsr2AccumulateVertexWgsl,
                .fragment = shaders::kFsr2AccumulateFragmentWgsl,
                .textures = 8,
                .targets = kFsr2AccumulateTargets};
    case Fsr2Pass::Rcas:
        break;
    }
    return {.vertex = shaders::kFsr2RcasVertexWgsl,
            .fragment = shaders::kFsr2RcasFragmentWgsl,
            .targets = kFsr2RcasTargets};
}

// FSR 3's passes, other than the reconstruct pass and FSR 2's sharpening pass, which it ends
// with, and the formats each draws into, as the CPU twin keeps its values.
enum class Fsr3Pass : std::uint8_t {
    Prepare,
    Pyramid,
    Reduce,
    ShadingChange,
    Reactivity,
    Lock,
    Instability,
    Accumulate
};
constexpr std::size_t kFsr3Passes = 8;
// The dilated depth and motion vectors, the farthest depth and the luma.
constexpr std::array kFsr3PrepareTargets{WGPUTextureFormat_R32Float, WGPUTextureFormat_RG16Float,
                                         WGPUTextureFormat_R16Float, WGPUTextureFormat_R16Float};
// The farthest depth at half the render size and the shading change pyramid's first level.
constexpr std::array kFsr3PyramidTargets{WGPUTextureFormat_R16Float, WGPUTextureFormat_RG16Float};
constexpr std::array kFsr3ReduceTargets{WGPUTextureFormat_RG16Float};
constexpr std::array kFsr3ShadingChangeTargets{WGPUTextureFormat_R8Unorm};
// The reactive masks and the frames each pixel gathered.
constexpr std::array kFsr3ReactivityTargets{WGPUTextureFormat_RGBA8Unorm,
                                            WGPUTextureFormat_R8Unorm};
constexpr std::array kFsr3LockTargets{WGPUTextureFormat_R8Unorm};
// The last four lumas and the luma's instability.
constexpr std::array kFsr3InstabilityTargets{WGPUTextureFormat_RGBA16Float,
                                             WGPUTextureFormat_R16Float};
constexpr std::array kFsr3AccumulateTargets{WGPUTextureFormat_RGBA16Float};

Fsr2PassCode fsr3_pass_code(Fsr3Pass pass) {
    switch (pass) {
    case Fsr3Pass::Prepare:
        return {.vertex = shaders::kFsr3PrepareVertexWgsl,
                .fragment = shaders::kFsr3PrepareFragmentWgsl,
                .textures = 3,
                .targets = kFsr3PrepareTargets};
    case Fsr3Pass::Pyramid:
        return {.vertex = shaders::kFsr3PyramidVertexWgsl,
                .fragment = shaders::kFsr3PyramidFragmentWgsl,
                .textures = 4,
                .targets = kFsr3PyramidTargets};
    case Fsr3Pass::Reduce:
        return {.vertex = shaders::kFsr3ReduceVertexWgsl,
                .fragment = shaders::kFsr3ReduceFragmentWgsl,
                .targets = kFsr3ReduceTargets};
    case Fsr3Pass::ShadingChange:
        return {.vertex = shaders::kFsr3ShadingChangeVertexWgsl,
                .fragment = shaders::kFsr3ShadingChangeFragmentWgsl,
                .textures = 3,
                .targets = kFsr3ShadingChangeTargets};
    case Fsr3Pass::Reactivity:
        return {.vertex = shaders::kFsr3ReactivityVertexWgsl,
                .fragment = shaders::kFsr3ReactivityFragmentWgsl,
                .textures = 4,
                .targets = kFsr3ReactivityTargets};
    case Fsr3Pass::Lock:
        return {.vertex = shaders::kFsr3LockVertexWgsl,
                .fragment = shaders::kFsr3LockFragmentWgsl,
                .targets = kFsr3LockTargets};
    case Fsr3Pass::Instability:
        return {.vertex = shaders::kFsr3InstabilityVertexWgsl,
                .fragment = shaders::kFsr3InstabilityFragmentWgsl,
                .textures = 4,
                .targets = kFsr3InstabilityTargets};
    case Fsr3Pass::Accumulate:
        break;
    }
    return {.vertex = shaders::kFsr3AccumulateVertexWgsl,
            .fragment = shaders::kFsr3AccumulateFragmentWgsl,
            .textures = 7,
            .targets = kFsr3AccumulateTargets};
}

constexpr WGPUTextureFormat gpu_format(TextureFormat format) {
    switch (format) {
    case TextureFormat::Bc7:
        return WGPUTextureFormat_BC7RGBAUnorm;
    case TextureFormat::Astc4x4:
        return WGPUTextureFormat_ASTC4x4Unorm;
    case TextureFormat::Rgba16F:
        return WGPUTextureFormat_RGBA16Float;
    case TextureFormat::Rgba8:
        break;
    }
    return kTextureFormat;
}

constexpr WGPUTextureFormat ssao_gpu_format(SsaoFormat format) {
    switch (format) {
    case SsaoFormat::R16F:
        return WGPUTextureFormat_R16Float;
    case SsaoFormat::RG8:
        return WGPUTextureFormat_RG8Unorm;
    case SsaoFormat::R8:
        return WGPUTextureFormat_R8Unorm;
    case SsaoFormat::R32F:
        break;
    }
    return WGPUTextureFormat_R32Float;
}

constexpr WGPUTextureFormat ssr_gpu_format(SsrFormat format) {
    switch (format) {
    case SsrFormat::RGBA8:
        return WGPUTextureFormat_RGBA8Unorm;
    case SsrFormat::RGBA16F:
        return WGPUTextureFormat_RGBA16Float;
    case SsrFormat::RGBA32F:
        return WGPUTextureFormat_RGBA32Float;
    case SsrFormat::R8:
        return WGPUTextureFormat_R8Unorm;
    case SsrFormat::R32F:
        break;
    }
    return WGPUTextureFormat_R32Float;
}

// The vertex buffer's first size: 3,276 vertices.
constexpr std::uint64_t kMinVertexBytes = 64 * 1024;
// Uniform blocks start this far apart, WebGPU's minUniformBufferOffsetAlignment.
constexpr std::uint64_t kUniformAlignment = 256;
// Rows of a texture copied to a buffer start this far apart.
constexpr std::uint32_t kCopyRowAlignment = 256;
// Threads in a group of the particle shaders, as their [numthreads].
constexpr std::uint32_t kParticleThreads = 64;
// The largest of the compute shaders' uniforms, which their binding reads.
constexpr std::uint64_t kComputeUniformBytes = std::max(
    {sizeof(ProcessUniforms), sizeof(EmitUniforms), sizeof(DrawUniforms), sizeof(ProcessUniforms3D),
     sizeof(SortUniforms3D), sizeof(MeshUniforms3D), sizeof(StagesUniforms3D)});
// The most bytes any binding of the uniform buffer reads.
constexpr std::uint64_t kLargestUniforms = std::max<std::uint64_t>({sizeof(Mat4),
                                                                    sizeof(VertexProgramUniforms),
                                                                    sizeof(ProgramUniforms),
                                                                    sizeof(LightsUniforms),
                                                                    kComputeUniformBytes,
                                                                    sizeof(MeshInstanceUniforms),
                                                                    sizeof(MeshSurfaceUniforms),
                                                                    sizeof(MeshSceneUniforms),
                                                                    sizeof(MeshShadowUniforms),
                                                                    sizeof(MeshShadowPassUniforms),
                                                                    sizeof(PostUniforms),
                                                                    sizeof(SkyUniforms),
                                                                    sizeof(RadianceUniforms),
                                                                    sizeof(SsaoUniforms),
                                                                    sizeof(SsrUniforms),
                                                                    sizeof(MeshCameraUniforms),
                                                                    sizeof(TaaUniforms),
                                                                    sizeof(Fsr2Uniforms),
                                                                    sizeof(Fsr3Uniforms),
                                                                    sizeof(SpatialUniforms),
                                                                    sizeof(FrameGenerationUniforms),
                                                                    sizeof(CompositorUniforms)});
// The bind groups are SDL's GPU API's, which the HLSL's registers name and the WGSL keeps
// (cmake/compile_shaders.cmake): a vertex stage's uniforms in group 1, a fragment stage's
// textures in group 2 (samplers kSamplerBinding after their textures) and its uniforms in group
// 3; a compute shader's read-only buffers in group 0, read-write ones in 1 and uniforms in 2. The
// mesh shader's are the same: its camera and instance, its eleven textures, two shadow atlases,
// the radiance, the SSAO and the SSR, with their samplers kMeshSamplerBinding after them, its
// surface, scene and shadows (and a game's spatial shader's uniforms after them); and the shadow
// shader's: its pass and instance, its albedo texture and its surface.
constexpr std::uint32_t kSamplerBinding = 8;
constexpr std::uint32_t kMeshSamplerBinding = 16;

// The two shaders: plain sprites, and materials that run a program.
enum class ShaderKind : std::uint8_t { Sprite, Material };
// The compute shaders: running particle steps, turning particles into quads, and numbering what a
// sub-emitter takes.
enum class ComputeKind : std::uint8_t { Process, Draw, Emit, Process3D, Sort3D, Mesh3D, Stages3D };
constexpr std::size_t kComputeKinds = 7;

WGPUStringView text_view(std::string_view text) {
    return {.data = text.data(), .length = text.size()};
}

// The canvas blend modes, for straight-alpha colors.
WGPUBlendState blend_state(BlendMode mode) {
    WGPUBlendState blend{};
    blend.color.operation = WGPUBlendOperation_Add;
    blend.alpha.operation = WGPUBlendOperation_Add;
    switch (mode) {
    case BlendMode::Mix:
        blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
        blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
        blend.alpha.srcFactor = WGPUBlendFactor_One;
        blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
        break;
    case BlendMode::Add:
    case BlendMode::Sub:
        blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
        blend.color.dstFactor = WGPUBlendFactor_One;
        blend.alpha.srcFactor = WGPUBlendFactor_SrcAlpha;
        blend.alpha.dstFactor = WGPUBlendFactor_One;
        if (mode == BlendMode::Sub) {
            blend.color.operation = WGPUBlendOperation_ReverseSubtract;
            blend.alpha.operation = WGPUBlendOperation_ReverseSubtract;
        }
        break;
    case BlendMode::Mul:
        blend.color.srcFactor = WGPUBlendFactor_Dst;
        blend.color.dstFactor = WGPUBlendFactor_Zero;
        blend.alpha.srcFactor = WGPUBlendFactor_DstAlpha;
        blend.alpha.dstFactor = WGPUBlendFactor_Zero;
        break;
    case BlendMode::PremulAlpha:
        blend.color.srcFactor = WGPUBlendFactor_One;
        blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
        blend.alpha.srcFactor = WGPUBlendFactor_One;
        blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
        break;
    }
    return blend;
}

// A string webgpu.h passes, which may or may not end in a null.
std::string view_string(WGPUStringView text) {
    if (text.data == nullptr) {
        return {};
    }
    return {text.data, text.length == WGPU_STRLEN ? std::strlen(text.data) : text.length};
}

// The errors caught in error scopes, in the order they are pushed.
constexpr std::array kErrorFilters{WGPUErrorFilter_Validation, WGPUErrorFilter_OutOfMemory,
                                   WGPUErrorFilter_Internal};

// A string the JavaScript side made, freed once read.
std::string take_string(char* text) {
    std::string out = text != nullptr ? text : "";
    std::free(text); // NOLINT(cppcoreguidelines-no-malloc): allocated with malloc in JavaScript
    return out;
}

// Bind group layout entries.
WGPUBindGroupLayoutEntry uniform_entry(std::uint32_t binding, WGPUShaderStage stage,
                                       std::uint64_t size) {
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stage;
    entry.buffer.type = WGPUBufferBindingType_Uniform;
    entry.buffer.hasDynamicOffset = 1;
    entry.buffer.minBindingSize = size;
    return entry;
}

WGPUBindGroupLayoutEntry storage_entry(std::uint32_t binding, bool read_only,
                                       WGPUShaderStage stage = WGPUShaderStage_Compute) {
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stage;
    entry.buffer.type =
        read_only ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
    return entry;
}

WGPUBindGroupLayoutEntry texture_entry(std::uint32_t binding) {
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = WGPUShaderStage_Fragment;
    entry.texture.sampleType = WGPUTextureSampleType_Float;
    entry.texture.viewDimension = WGPUTextureViewDimension_2D;
    return entry;
}

WGPUBindGroupLayoutEntry sampler_entry(std::uint32_t binding) {
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = WGPUShaderStage_Fragment;
    entry.sampler.type = WGPUSamplerBindingType_Filtering;
    return entry;
}

// A cube texture, as the radiance.
WGPUBindGroupLayoutEntry cube_entry(std::uint32_t binding) {
    WGPUBindGroupLayoutEntry entry = texture_entry(binding);
    entry.texture.viewDimension = WGPUTextureViewDimension_Cube;
    return entry;
}

// A shadow atlas, and the comparison sampler it is read through.
WGPUBindGroupLayoutEntry depth_entry(std::uint32_t binding) {
    WGPUBindGroupLayoutEntry entry = texture_entry(binding);
    entry.texture.sampleType = WGPUTextureSampleType_Depth;
    return entry;
}

WGPUBindGroupLayoutEntry comparison_entry(std::uint32_t binding) {
    WGPUBindGroupLayoutEntry entry = sampler_entry(binding);
    entry.sampler.type = WGPUSamplerBindingType_Comparison;
    return entry;
}

// The view matrix as WGSL reads it. The HLSL's matrices are row major in SPIR-V, which Tint
// drops on the way to WGSL, whose matrices are always column major, so it reads them turned.
Mat4 transposed(const Mat4& matrix) {
    Mat4 out{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            out.at((column * 4) + row) = matrix.at((row * 4) + column);
        }
    }
    return out;
}

// Bytes appended to a block of uniforms, each at a multiple of kUniformAlignment.
class UniformBlocks {
public:
    template <typename T>
    std::uint32_t add(const T& value) {
        const std::size_t at = bytes_.size();
        const std::size_t padded =
            (sizeof(T) + kUniformAlignment - 1) / kUniformAlignment * kUniformAlignment;
        bytes_.resize(at + padded);
        std::memcpy(bytes_.data() + at, &value, sizeof(T));
        return static_cast<std::uint32_t>(at);
    }
    [[nodiscard]] std::span<const std::byte> bytes() const { return bytes_; }
    [[nodiscard]] bool empty() const { return bytes_.empty(); }
    void clear() { bytes_.clear(); }

private:
    std::vector<std::byte> bytes_;
};

class WebGpuDevice final : public RenderDevice {
public:
    using RenderDevice::draw;

    WebGpuDevice(WGPUInstance instance, WGPUDevice device, SDL_Window* window)
        : instance_(instance), device_(device), queue_(wgpuDeviceGetQueue(device)),
          window_(window) {
        // web/webgpu.js asks for the adapter's largest buffers, which SDFGI's cascades take.
        WGPULimits limits = WGPU_LIMITS_INIT;
        if (wgpuDeviceGetLimits(device_, &limits) == WGPUStatus_Success) {
            max_storage_binding_ = limits.maxStorageBufferBindingSize;
            max_buffer_ = limits.maxBufferSize;
        }
    }

    WebGpuDevice(const WebGpuDevice&) = delete;
    WebGpuDevice& operator=(const WebGpuDevice&) = delete;
    WebGpuDevice(WebGpuDevice&&) = delete;
    WebGpuDevice& operator=(WebGpuDevice&&) = delete;

    ~WebGpuDevice() override {
        if (frame_texture_ != nullptr) {
            wgpuTextureViewRelease(frame_view_);
            wgpuTextureRelease(frame_texture_);
        }
        release_pending();
        clear_texture_groups();
        for (const auto& [id, texture] : textures_) {
            destroy_gpu_texture(texture.gpu);
        }
        destroy_gpu_texture(white_);
        for (WGPUSampler sampler : samplers_) {
            if (sampler != nullptr) {
                wgpuSamplerRelease(sampler);
            }
        }
        for (const Pipeline& pipeline : pipelines_) {
            wgpuRenderPipelineRelease(pipeline.pipeline);
        }
        for (const MeshPipeline& pipeline : mesh_pipelines_) {
            wgpuRenderPipelineRelease(pipeline.pipeline);
        }
        for (const auto& [id, mesh] : meshes_) {
            destroy_buffer(mesh.vertices);
            destroy_buffer(mesh.indices);
            destroy_buffer(mesh.previous);
        }
        destroy_gpu_texture(depth_);
        for (const auto& [format, pipeline] : post_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        for (const auto& [format, pipeline] : forward_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        for (const auto& [format, pipeline] : sky_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        for (WGPURenderPipeline pipeline : radiance_pipelines_) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
        }
        for (const CubeTexture& cube :
             {radiance_.raw, radiance_.filtered, no_radiance_, probe_raw_, no_probes_}) {
            destroy_cube(cube);
        }
        for (const auto& [id, atlas] : atlases_) {
            destroy_cube(atlas);
        }
        destroy_screen(screen_);
        destroy_screen(no_screen_);
        if (probe_pipeline_ != nullptr) {
            wgpuRenderPipelineRelease(probe_pipeline_);
        }
        if (radiance_sampler_ != nullptr) {
            wgpuSamplerRelease(radiance_sampler_);
        }
        for (WGPURenderPipeline pipeline : normal_pipelines_) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
        }
        for (WGPURenderPipeline pipeline : motion_pipelines_) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
        }
        if (taa_pipeline_ != nullptr) {
            wgpuRenderPipelineRelease(taa_pipeline_);
        }
        for (WGPURenderPipeline pipeline : {subsurface_pipeline_, subsurface_add_pipeline_}) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
        }
        for (const auto& [format, pipeline] : mesh_blend_pipelines_) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
        }
        for (WGPURenderPipeline pipeline : fsr2_pipelines_) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
        }
        if (fsr2_reconstruct_ != nullptr) {
            wgpuComputePipelineRelease(fsr2_reconstruct_);
        }
        for (WGPURenderPipeline pipeline : fsr3_pipelines_) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
        }
        if (fsr3_reconstruct_ != nullptr) {
            wgpuComputePipelineRelease(fsr3_reconstruct_);
        }
        for (const auto& [format, pipeline] : ssao_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        for (const auto& [format, pipeline] : ssr_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        if (ssr_trace_pipeline_ != nullptr) {
            wgpuRenderPipelineRelease(ssr_trace_pipeline_);
        }
        release_post_targets();
        release_forward_targets();
        release_prepass();
        release_ssr_targets();
        while (!ssr_histories_.empty()) {
            forget_ssr_history(ssr_histories_.back().first);
        }
        while (!taa_histories_.empty()) {
            forget_taa_history(taa_histories_.back().first);
        }
        while (!fsr2_frames_.empty()) {
            forget_fsr2_frames(fsr2_frames_.back().first);
        }
        release_fsr2_textures();
        while (!fog_frames_.empty()) {
            forget_fog_frames(fog_frames_.back().first);
        }
        if (fog_pipeline_ != nullptr) {
            wgpuComputePipelineRelease(fog_pipeline_);
        }
        for (const auto& [format, pipeline] : fog_sky_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        while (!generation_frames_.empty()) {
            forget_generation_frames(generation_frames_.back().first);
        }
        while (!motion_blur_frames_.empty()) {
            forget_motion_blur_frames(motion_blur_frames_.back().first);
        }
        if (generation_pipeline_ != nullptr) {
            wgpuComputePipelineRelease(generation_pipeline_);
        }
        for (const auto& [format, pipeline] : generation_draw_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        while (!sdfgi_frames_.empty()) {
            forget_sdfgi_frames(sdfgi_frames_.back().first);
        }
        for (WGPUComputePipeline pipeline :
             {sdfgi_pipeline_, sdfgi_voxelize_pipeline_, skin_pipeline_, cull_pipeline_,
              graph_pipeline_, grains_pipeline_}) {
            if (pipeline != nullptr) {
                wgpuComputePipelineRelease(pipeline);
            }
        }
        for (auto& [id, skin] : skins_) {
            for (WGPUBuffer buffer : skin.buffers) {
                destroy_buffer(buffer);
            }
        }
        destroy_buffer(skin_poses_buffer_);
        for (StorageBuffer* storage : {&cull_records_, &cull_outputs_, &mesh_instances_}) {
            destroy_buffer(storage->buffer);
        }
        if (mesh_instances_group_ != nullptr) {
            wgpuBindGroupRelease(mesh_instances_group_);
        }
        if (sdfgi_gather_pipeline_ != nullptr) {
            wgpuRenderPipelineRelease(sdfgi_gather_pipeline_);
        }
        release_pending();
        for (const GpuTexture& atlas :
             {shadow_atlases_[0].gpu, shadow_atlases_[1].gpu, no_shadows_}) {
            destroy_gpu_texture(atlas);
        }
        if (shadow_sampler_ != nullptr) {
            wgpuSamplerRelease(shadow_sampler_);
        }
        for (WGPURenderPipeline pipeline : shadow_pipelines_) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
        }
        for (const GameShadowPipeline& made : game_shadow_pipelines_) {
            wgpuRenderPipelineRelease(made.pipeline);
        }
        for (const EffectPipeline& made : effect_pipelines_) {
            wgpuRenderPipelineRelease(made.pipeline);
        }
        for (WGPUComputePipeline pipeline : compute_pipelines_) {
            if (pipeline != nullptr) {
                wgpuComputePipelineRelease(pipeline);
            }
        }
        for (WGPUShaderModule module : modules_) {
            if (module != nullptr) {
                wgpuShaderModuleRelease(module);
            }
        }
        for (const auto& [id, shader] : game_shaders_) {
            release_game_shader(shader);
        }
        for (const auto& [id, system] : particle_systems_) {
            destroy_buffer(system.buffer);
            destroy_buffer(system.emissions);
        }
        for (const auto& [id, system] : particle_systems_3d_) {
            destroy_buffer(system.buffer);
            destroy_buffer(system.keys);
            destroy_buffer(system.snapshot);
        }
        for (WGPUBuffer buffer :
             {no_source_, no_target_, particle_data_, vertex_buffer_, uniform_buffer_,
              cluster_lights_.buffer, cluster_cells_.buffer, probe_buffer_.buffer,
              decal_buffer_.buffer, decal_atlas_buffer_.buffer, fog_items_.buffer, no_fog_,
              sdfgi_items_.buffer}) {
            destroy_buffer(buffer);
        }
        release_uniform_groups();
        if (cluster_group_ != nullptr) {
            wgpuBindGroupRelease(cluster_group_);
        }
        for (WGPUBindGroupLayout layout : {empty_layout_,
                                           vertex_uniforms_layout_,
                                           sprite_textures_layout_,
                                           material_textures_layout_,
                                           fragment_uniforms_layout_,
                                           process_inputs_layout_,
                                           process_outputs_layout_,
                                           draw_inputs_layout_,
                                           draw_outputs_layout_,
                                           emit_outputs_layout_,
                                           mesh_3d_inputs_layout_,
                                           stages_outputs_layout_,
                                           compute_uniforms_layout_,
                                           mesh_vertex_layout_,
                                           mesh_textures_layout_,
                                           mesh_fragment_layout_,
                                           mesh_game_fragment_layout_,
                                           mesh_game_vertex_layout_,
                                           game_shadow_textures_layout_,
                                           shadow_game_vertex_layout_,
                                           shadow_game_fragment_layout_,
                                           mesh_clusters_layout_,
                                           mesh_instances_layout_,
                                           shadow_vertex_layout_,
                                           shadow_fragment_layout_,
                                           post_textures_layout_,
                                           post_uniforms_layout_,
                                           forward_textures_layout_,
                                           forward_uniforms_layout_,
                                           sky_uniforms_layout_,
                                           cube_texture_layout_,
                                           filter_uniforms_layout_,
                                           ssao_textures_layout_,
                                           ssao_uniforms_layout_,
                                           ssr_textures_layout_,
                                           ssr_uniforms_layout_,
                                           taa_textures_layout_,
                                           taa_uniforms_layout_,
                                           subsurface_textures_layout_,
                                           subsurface_uniforms_layout_,
                                           mesh_blend_id_fragment_layout_,
                                           mesh_blend_uniforms_layout_,
                                           fsr2_uniforms_layout_,
                                           fsr2_storage_layout_,
                                           fsr2_compute_textures_layout_,
                                           fsr2_compute_storage_layout_,
                                           fsr2_compute_uniforms_layout_,
                                           fsr3_uniforms_layout_,
                                           fsr3_compute_uniforms_layout_,
                                           fog_textures_layout_,
                                           fog_output_layout_,
                                           fog_uniforms_layout_,
                                           fog_sky_storage_layout_,
                                           fog_sky_uniforms_layout_,
                                           generation_textures_layout_,
                                           generation_storage_layout_,
                                           generation_uniforms_layout_,
                                           generation_draw_uniforms_layout_,
                                           sdfgi_inputs_layout_,
                                           sdfgi_buffers_layout_,
                                           sdfgi_uniforms_layout_,
                                           sdfgi_voxelize_inputs_layout_,
                                           sdfgi_sums_layout_,
                                           sdfgi_voxelize_uniforms_layout_,
                                           sdfgi_gather_buffers_layout_,
                                           sdfgi_gather_textures_layout_,
                                           sdfgi_gather_uniforms_layout_,
                                           skin_inputs_layout_,
                                           skin_output_layout_,
                                           skin_uniforms_layout_,
                                           cull_inputs_layout_,
                                           cull_uniforms_layout_,
                                           graph_inputs_layout_,
                                           graph_uniforms_layout_,
                                           grains_uniforms_layout_,
                                           compositor_textures_layout_,
                                           compositor_uniforms_layout_}) {
            if (layout != nullptr) {
                wgpuBindGroupLayoutRelease(layout);
            }
        }
        for (WGPUBindGroupLayout layout : fsr2_textures_layouts_) {
            if (layout != nullptr) {
                wgpuBindGroupLayoutRelease(layout);
            }
        }
        for (WGPUBindGroupLayout layout : fsr3_textures_layouts_) {
            if (layout != nullptr) {
                wgpuBindGroupLayoutRelease(layout);
            }
        }
        for (WGPUPipelineLayout layout : pipeline_layouts_) {
            if (layout != nullptr) {
                wgpuPipelineLayoutRelease(layout);
            }
        }
        if (surface_ != nullptr) {
            wgpuSurfaceUnconfigure(surface_);
            wgpuSurfaceRelease(surface_);
        }
        // The browser's device outlives this one, so its error scopes go with it.
        if (can_wait_) {
            for (std::size_t i = 0; i < kErrorFilters.size(); ++i) {
                WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
                callback.mode = WGPUCallbackMode_AllowSpontaneous;
                callback.callback = [](WGPUPopErrorScopeStatus /*status*/, WGPUErrorType /*type*/,
                                       WGPUStringView /*text*/, void* /*userdata1*/,
                                       void* /*userdata2*/) {};
                wgpuDevicePopErrorScope(device_, callback);
            }
        }
        wgpuQueueRelease(queue_);
        wgpuDeviceRelease(device_);
        wgpuInstanceRelease(instance_);
    }

    // Makes the canvas's surface, the bind group layouts, samplers and the white texture. Shaders
    // and pipelines wait until something draws with them.
    Result<void> init() {
        // Errors left from devices before this one on the same WebGPU device aren't this one's.
        while (char* error = slash_webgpu_take_error()) {
            log::warn("an earlier render device's WebGPU error", {{"error", take_string(error)}});
        }
        can_wait_ = wgpuHasInstanceFeature(WGPUInstanceFeatureName_TimedWaitAny) != 0;
        if (can_wait_) {
            push_error_scopes();
        }
        sampled_.at(static_cast<std::size_t>(TextureFormat::Bc7)) =
            wgpuDeviceHasFeature(device_, WGPUFeatureName_TextureCompressionBC) != 0;
        sampled_.at(static_cast<std::size_t>(TextureFormat::Astc4x4)) =
            wgpuDeviceHasFeature(device_, WGPUFeatureName_TextureCompressionASTC) != 0;
        if (window_ != nullptr) {
            const char* canvas =
                SDL_GetStringProperty(SDL_GetWindowProperties(window_),
                                      SDL_PROP_WINDOW_EMSCRIPTEN_CANVAS_ID_STRING, "#canvas");
            WGPUEmscriptenSurfaceSourceCanvasHTMLSelector source =
                WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
            source.selector = text_view(canvas);
            WGPUSurfaceDescriptor descriptor = WGPU_SURFACE_DESCRIPTOR_INIT;
            descriptor.nextInChain = &source.chain;
            surface_ = wgpuInstanceCreateSurface(instance_, &descriptor);
            if (surface_ == nullptr) {
                return make_error(ErrorCode::PlatformFailure,
                                  std::string("the canvas ") + canvas + " has no WebGPU context");
            }
            WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
            if (wgpuSurfaceGetCapabilities(surface_, nullptr, &capabilities) ==
                    WGPUStatus_Success &&
                capabilities.formatCount > 0) {
                surface_format_ = capabilities.formats[0];
            }
            wgpuSurfaceCapabilitiesFreeMembers(capabilities);
        }
        make_layouts();
        for (const Filter filter : {Filter::Linear, Filter::Nearest}) {
            for (const bool repeat : {false, true}) {
                WGPUSamplerDescriptor info = WGPU_SAMPLER_DESCRIPTOR_INIT;
                info.minFilter =
                    filter == Filter::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
                info.magFilter = info.minFilter;
                info.mipmapFilter = WGPUMipmapFilterMode_Nearest;
                info.addressModeU = repeat ? WGPUAddressMode_Repeat : WGPUAddressMode_ClampToEdge;
                info.addressModeV = info.addressModeU;
                info.addressModeW = info.addressModeU;
                samplers_.at(sampler_index(filter, repeat)) =
                    wgpuDeviceCreateSampler(device_, &info);
            }
        }
        const TextureDesc white_desc{
            .width = 1, .height = 1, .filter = Filter::Linear, .render_target = false};
        white_ = create_gpu_texture(white_desc, white_desc.format);
        constexpr std::array<std::uint8_t, 4> kWhite{255, 255, 255, 255};
        write_texels(white_.texture, white_desc, kWhite);
        return reported_errors();
    }

    [[nodiscard]] Backend backend() const override { return Backend::WebGpu; }

    [[nodiscard]] bool supports(TextureFormat format) const override {
        return sampled_.at(static_cast<std::size_t>(format));
    }

    Result<TextureId> create_texture(const TextureDesc& desc,
                                     std::span<const std::uint8_t> texels) override {
        if (auto checked = check_texture_desc(desc); !checked) {
            return checked.error();
        }
        if (auto checked = check_pixels(desc, texels, true); !checked) {
            return checked.error();
        }
        if (desc.cubes > 0) {
            // A reflection atlas: half floats, with the levels a probe's cube is filtered into.
            const auto id = static_cast<TextureId>(next_texture_++);
            atlases_[id] = make_cube(desc.width, probe_levels(desc.width), kHdrFormat, desc.cubes);
            textures_[id] = Texture{.gpu = {}, .desc = desc, .stored = desc.format};
            return id;
        }
        // A format the GPU doesn't sample is kept as RGBA8. WebGPU starts textures as
        // transparent black.
        const TextureFormat stored = supports(desc.format) ? desc.format : TextureFormat::Rgba8;
        GpuTexture gpu = create_gpu_texture(desc, stored);
        if (!texels.empty()) {
            if (auto written = upload_texels(gpu.texture, desc, stored, texels); !written) {
                destroy_gpu_texture(gpu);
                return written.error();
            }
        }
        const auto id = static_cast<TextureId>(next_texture_++);
        textures_[id] = Texture{.gpu = gpu, .desc = desc, .stored = stored};
        return id;
    }

    Result<void> update_texture(TextureId texture, std::span<const std::uint8_t> texels) override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return unknown_texture(texture);
        }
        const TextureDesc& desc = it->second.desc;
        if (auto checked = check_pixels(desc, texels, false); !checked) {
            return checked;
        }
        if (radiance_.key && radiance_.key->texture == texture) {
            radiance_.key.reset(); // drawn from the old texels
        }
        // Queue writes run ahead of the command buffers sent after them, so every draw of the
        // frame being built sees the new texels.
        return upload_texels(it->second.gpu.texture, desc, it->second.stored, texels);
    }

    void destroy_texture(TextureId texture) override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return;
        }
        if (const auto atlas = atlases_.find(texture); atlas != atlases_.end()) {
            forget_texture_groups(atlas->second.view);
            if (in_frame_) {
                pending_cubes_.push_back(atlas->second);
            } else {
                destroy_cube(atlas->second);
            }
            atlases_.erase(atlas);
            textures_.erase(it);
            return;
        }
        forget_texture_groups(it->second.gpu.view);
        // The frame being built may still draw with it, so it goes once the frame is sent.
        if (in_frame_) {
            pending_textures_.push_back(it->second.gpu);
        } else {
            destroy_gpu_texture(it->second.gpu);
        }
        textures_.erase(it);
        forget_ssr_history(texture);
        forget_taa_history(texture);
        forget_fsr2_frames(texture);
        forget_fog_frames(texture);
        forget_generation_frames(texture);
        forget_motion_blur_frames(texture);
        forget_sdfgi_frames(texture);
    }

    Result<ShaderId> create_shader(const CompiledShader& shader) override {
        if (auto checked = check_compiled_shader(shader, Backend::WebGpu); !checked) {
            return checked.error();
        }
        const bool spatial = shader.type == ShaderType::Spatial;
        GameShader made{.type = shader.type};
        if (!spatial) {
            made.vertex = create_module(shader.wgsl_vertex);
            made.fragment = create_module(shader.wgsl_fragment);
        } else {
            made.fragment = create_module(shader.wgsl_fragment);
            made.clustered = create_module(shader.clustered.wgsl);
            made.normal = create_module(shader.normal_roughness.wgsl);
            made.motion = create_module(shader.motion.wgsl);
            if (shader.vertex_used) {
                made.vertex = create_module(shader.wgsl_vertex);
                made.motion_vertex = create_module(shader.motion_vertex.wgsl);
            }
            if (shader.shadows_used()) {
                made.shadow_vertex = create_module(shader.shadow_vertex.wgsl);
                made.shadow = create_module(shader.shadow.wgsl);
            }
        }
        // Where the device can wait, WGSL the browser refuses fails here, not at the first draw.
        if (can_wait_) {
            if (auto errors = scoped_errors(); !errors) {
                release_game_shader(made);
                return errors.error();
            }
        }
        const auto id = static_cast<ShaderId>(next_shader_++);
        game_shaders_[id] = made;
        return id;
    }

    void destroy_shader(ShaderId shader) override {
        const auto it = game_shaders_.find(shader);
        if (it == game_shaders_.end()) {
            return;
        }
        // The frame being built may still draw with it, so it goes once the frame is sent; until
        // then nothing new draws with it.
        if (in_frame_) {
            if (!it->second.retired) {
                it->second.retired = true;
                retired_shaders_.push_back(shader);
            }
            return;
        }
        const auto release = [&](WGPURenderPipeline pipeline) {
            wgpuRenderPipelineRelease(pipeline);
        };
        const auto drop = [&](auto& list, auto owner) {
            std::erase_if(list, [&](const auto& made) {
                if (made.*owner != shader) {
                    return false;
                }
                release(made.pipeline);
                return true;
            });
        };
        drop(pipelines_, &Pipeline::shader);
        drop(mesh_pipelines_, &MeshPipeline::game);
        drop(game_shadow_pipelines_, &GameShadowPipeline::game);
        drop(effect_pipelines_, &EffectPipeline::shader);
        release_game_shader(it->second);
        game_shaders_.erase(it);
    }

    Result<ParticlesId> create_particles(std::uint32_t amount, std::uint32_t trail) override {
        if (auto checked = check_particle_amount(amount, trail); !checked) {
            return checked.error();
        }
        if (auto pipeline = compute_pipeline(ComputeKind::Process); !pipeline) {
            return pipeline.error();
        }
        make_unbound_emissions();
        WGPUBuffer buffer = create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc,
                                          std::uint64_t{amount} * trail * sizeof(Particle));
        // WebGPU starts buffers as zeros, but a system starts with the shader's own reset.
        if (auto queued = queue_particle_job(
                {.particles = buffer, .amount = amount, .trail = trail, .reset = true});
            !queued) {
            destroy_buffer(buffer);
            return queued.error();
        }
        const auto id = static_cast<ParticlesId>(next_particles_++);
        particle_systems_[id] = {.buffer = buffer, .amount = amount, .trail = trail};
        return id;
    }

    void destroy_particles(ParticlesId particles) override {
        const auto it = particle_systems_.find(particles);
        if (it == particle_systems_.end()) {
            return;
        }
        // Jobs waiting for the frame may still use it, so it goes once they are sent.
        for (WGPUBuffer buffer : {it->second.buffer, it->second.emissions}) {
            if (buffer == nullptr) {
                continue;
            }
            if (particle_jobs_.empty()) {
                destroy_buffer(buffer);
            } else {
                pending_buffers_.push_back(buffer);
            }
        }
        particle_systems_.erase(it);
    }

    Result<void> process_particle_chain(std::span<const ParticleRun> chain) override {
        if (auto checked = check_particle_chain(
                chain,
                [this](ParticlesId particles) { return particle_systems_.contains(particles); });
            !checked) {
            return checked;
        }
        const std::size_t steps = chain.front().steps.size() - chain.front().history;
        if (steps == 0) {
            return {};
        }
        if (chain.size() > 1) {
            if (auto pipeline = compute_pipeline(ComputeKind::Emit); !pipeline) {
                return pipeline.error();
            }
        }
        // Each system's process material, shapes and steps; a system before another writes what
        // it starts there to its emission buffer.
        std::vector<ParticleJob> links;
        links.reserve(chain.size());
        for (std::size_t k = 0; k < chain.size(); ++k) {
            const ParticleRun& run = chain[k];
            ParticleSystem& system = particle_systems_.at(run.particles);
            if (k + 1 < chain.size() && system.emissions == nullptr) {
                system.emissions = create_buffer(
                    WGPUBufferUsage_Storage,
                    (1 + (std::uint64_t{system.amount} * kEmissionWords)) * sizeof(Word));
            }
            ParticleJob job{
                .particles = system.buffer, .amount = system.amount, .trail = system.trail};
            job.material = material_words(*run.process);
            const std::vector<std::uint32_t> shape_at =
                run.process->collision_mode == ParticleCollision::Disabled
                    ? std::vector<std::uint32_t>{}
                    : pack_particle_shapes(run.steps, run.shapes, particle_words_);
            job.steps = static_cast<std::uint32_t>(particle_words_.size());
            job.history = static_cast<std::uint32_t>(run.history);
            job.step_count = static_cast<std::uint32_t>(run.steps.size() - run.history);
            pack_particle_steps(run.steps, shape_at, particle_words_);
            if (k > 0) {
                job.source = links.back().target;
                job.chain |= kChainTakes;
            }
            if (k + 1 < chain.size()) {
                job.target = system.emissions;
                job.chain |= kChainEmits;
            }
            links.push_back(job);
        }
        if (links.size() == 1) {
            particle_jobs_.push_back(links.front());
        } else {
            // A step of each system in turn, each in a pass of its own so it sees what the one
            // before wrote, with the numbering of what a sub-emitter takes ahead of its step.
            for (std::size_t i = 0; i < steps; ++i) {
                for (std::size_t k = 0; k < links.size(); ++k) {
                    if (k > 0) {
                        const ParticleStep& step = chain[k].steps[chain[k].history + i];
                        particle_jobs_.push_back({.kind = ComputeKind::Emit,
                                                  .particles = links[k].particles,
                                                  .target = links[k].source,
                                                  .emit = {.parents = links[k - 1].amount,
                                                           .size = links[k].amount,
                                                           .tag = step.cycle + 1U,
                                                           .clear = step.clear ? 1U : 0U}});
                    }
                    ParticleJob job = links[k];
                    job.history += static_cast<std::uint32_t>(i);
                    job.step_count = 1;
                    particle_jobs_.push_back(job);
                }
            }
        }
        return in_frame_ ? Result<void>{} : flush_particle_jobs();
    }

    Result<void> draw_particles(ParticlesId particles, TextureId texture, const ParticleDraw& look,
                                const Material& material) override {
        if (!in_frame_) {
            return no_frame("draw_particles");
        }
        const auto it = particle_systems_.find(particles);
        if (it == particle_systems_.end()) {
            return unknown_particles(particles);
        }
        const std::uint32_t amount = it->second.amount;
        const std::uint32_t trail = it->second.trail;
        if (auto checked = check_particle_draw(look, amount, trail, frame_vertex_count());
            !checked) {
            return checked;
        }
        if (auto checked = check_draw(texture, material); !checked) {
            return checked;
        }
        if (!frame_drawn_) {
            return {}; // a skipped frame
        }
        if (auto pipeline = compute_pipeline(ComputeKind::Draw); !pipeline) {
            return pipeline.error();
        }
        // The quads go after the frame's other vertices, written there by the draw shader.
        auto batch = make_batch(texture, material, particle_vertices_);
        if (!batch) {
            return batch.error();
        }
        const std::uint32_t count = amount * particle_vertex_count(trail, look);
        batch.value().particles = true;
        batch.value().count = count;
        batches_.push_back(std::move(batch).value());
        ++stats_.draws;
        stats_.triangles += count / 3;
        // A thread a quad: a particle's, or a segment of its ribbon.
        particle_jobs_.push_back({.kind = ComputeKind::Draw,
                                  .particles = it->second.buffer,
                                  .amount = count / 6,
                                  .look = draw_uniforms(look, amount, trail, particle_vertices_)});
        particle_vertices_ += count;
        return {};
    }

    // Copies the first count elements of a buffer into a vector, waiting for the GPU.
    template <typename T>
    Result<std::vector<T>> read_storage(WGPUBuffer source, std::uint32_t count) {
        const std::uint64_t size = std::uint64_t{count} * sizeof(T);
        WGPUBuffer readback =
            create_buffer(WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, size);
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, source, 0, readback, 0, size);
        submit(encoder);
        std::vector<T> out(count);
        auto mapped = map_and_read(readback, std::as_writable_bytes(std::span(out)));
        destroy_buffer(readback);
        if (!mapped) {
            return mapped.error();
        }
        return out;
    }

    Result<std::vector<Particle>> read_particles(ParticlesId particles) override {
        if (in_frame_) {
            return frame_in_progress("read_particles");
        }
        const auto it = particle_systems_.find(particles);
        if (it == particle_systems_.end()) {
            return unknown_particles(particles);
        }
        return read_storage<Particle>(it->second.buffer, it->second.amount * it->second.trail);
    }

    // 3D systems run on the GPU, as the GPU device runs them.
    Result<Particles3DId> create_particles_3d(std::uint32_t amount) override {
        if (auto checked = check_particle_amount_3d(amount); !checked) {
            return checked.error();
        }
        if (auto pipeline = compute_pipeline(ComputeKind::Process3D); !pipeline) {
            return pipeline.error();
        }
        WGPUBuffer buffer = create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc,
                                          std::uint64_t{amount} * sizeof(Particle3D));
        // WebGPU starts buffers as zeros, but a system starts with the shader's own reset.
        if (auto queued = queue_particle_job({.kind = ComputeKind::Process3D,
                                              .particles = buffer,
                                              .amount = amount,
                                              .reset = true});
            !queued) {
            destroy_buffer(buffer);
            return queued.error();
        }
        const auto id = static_cast<Particles3DId>(next_particles_3d_++);
        particle_systems_3d_[id] = {.buffer = buffer, .amount = amount};
        return id;
    }

    void destroy_particles_3d(Particles3DId particles) override {
        const auto it = particle_systems_3d_.find(particles);
        if (it == particle_systems_3d_.end()) {
            return;
        }
        // Jobs waiting for the frame may still use it, so it goes once they are sent.
        for (WGPUBuffer buffer : {it->second.buffer, it->second.keys, it->second.snapshot}) {
            if (buffer == nullptr) {
                continue;
            }
            if (particle_jobs_.empty()) {
                destroy_buffer(buffer);
            } else {
                pending_buffers_.push_back(buffer);
            }
        }
        particle_systems_3d_.erase(it);
    }

    Result<void> process_particles_3d(Particles3DId particles, const ParticleProcess3D& process,
                                      std::span<const ParticleStep3D> steps) override {
        const auto it = particle_systems_3d_.find(particles);
        if (it == particle_systems_3d_.end()) {
            return unknown_particles_3d();
        }
        if (auto checked = check_particle_process_3d(process, steps); !checked) {
            return checked;
        }
        if (steps.empty()) {
            return {};
        }
        ParticleSystem3D& system = it->second;
        ParticleJob job{
            .kind = ComputeKind::Process3D, .particles = system.buffer, .amount = system.amount};
        job.material = material_words_3d(process);
        if (!steps_have_stages(steps)) {
            job.steps = static_cast<std::uint32_t>(particle_words_.size());
            job.step_count = static_cast<std::uint32_t>(steps.size());
            pack_particle_steps_3d(steps, particle_words_);
            return queue_particle_job(job);
        }
        // With stages, each step is a pass of its own, its stages' passes after it.
        for (const ComputeKind kind : {ComputeKind::Sort3D, ComputeKind::Stages3D}) {
            if (auto pipeline = compute_pipeline(kind); !pipeline) {
                return pipeline.error();
            }
        }
        if (system.keys == nullptr) {
            system.keys =
                create_buffer(WGPUBufferUsage_Storage,
                              std::uint64_t{sort_size(system.amount)} * 2 * sizeof(std::uint32_t));
        }
        if (system.snapshot == nullptr) {
            system.snapshot = create_buffer(WGPUBufferUsage_Storage,
                                            std::uint64_t{system.amount} * 8 * sizeof(float));
        }
        const bool flat = process.disable_z;
        for (const ParticleStep3D& step : steps) {
            job.steps = static_cast<std::uint32_t>(particle_words_.size());
            job.step_count = 1;
            pack_particle_steps_3d(std::span(&step, 1), particle_words_);
            particle_jobs_.push_back(job);
            if (step.stages.active() && step.delta > 0.0F) {
                queue_stage_jobs(system, stages_uniforms_3d(step, system.amount, flat));
            }
        }
        return in_frame_ ? Result<void>{} : flush_particle_jobs();
    }

    Result<void> fill_particle_mesh(Particles3DId particles, MeshId mesh,
                                    std::span<const Vertex3D> source,
                                    const ParticleMeshDraw3D& draw) override {
        if (in_frame_) {
            return frame_in_progress("fill_particle_mesh");
        }
        const auto system = particle_systems_3d_.find(particles);
        if (system == particle_systems_3d_.end()) {
            return unknown_particles_3d();
        }
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return unknown_mesh(mesh);
        }
        Mesh& found = it->second;
        const std::uint32_t amount = system->second.amount;
        if (auto checked = check_particle_mesh(amount, source.size(), found.vertex_count);
            !checked) {
            return checked;
        }
        if (!draw.has_box()) {
            // Without a box to draw in, the vertices are placed on the CPU, which measures them.
            auto live = read_particles_3d(particles);
            if (!live) {
                return live.error();
            }
            std::vector<Vertex3D> placed(found.vertex_count);
            particle_mesh_vertices_3d(live.value(), source, draw, placed);
            return update_mesh(mesh, placed);
        }
        const bool sorted = draw.order == ParticleOrder3D::ViewDepth;
        for (const ComputeKind kind : {ComputeKind::Mesh3D, ComputeKind::Sort3D}) {
            if (kind == ComputeKind::Sort3D && !sorted) {
                continue;
            }
            if (auto pipeline = compute_pipeline(kind); !pipeline) {
                return pipeline.error();
            }
        }
        // The vertices are written where update_mesh writes them, into a buffer the shader can
        // write, the ones drawn before kept for TAA as update_mesh keeps them.
        const std::uint64_t bytes = found.vertex_count * sizeof(Vertex3D);
        const WGPUBufferUsage usage = kMeshVertexUsage;
        ++found.version;
        if (!found.moved) {
            if (found.previous == nullptr) {
                found.previous = create_buffer(usage, bytes);
                found.previous_storage = true;
            }
            std::swap(found.vertices, found.previous);
            std::swap(found.storage, found.previous_storage);
            found.moved = true;
        }
        if (!found.storage) {
            // Commands sent before still draw the old buffer, which WebGPU keeps until then.
            destroy_buffer(found.vertices);
            found.vertices = create_buffer(usage, bytes);
            found.storage = true;
        }
        ParticleSystem3D& emitter = system->second;
        WGPUBuffer keys = emitter.buffer; // bound, but unread, unless the pass is sorted
        if (sorted) {
            if (emitter.keys == nullptr) {
                emitter.keys =
                    create_buffer(WGPUBufferUsage_Storage,
                                  std::uint64_t{sort_size(amount)} * 2 * sizeof(std::uint32_t));
            }
            keys = emitter.keys;
            SortUniforms3D sort{.amount = amount, .size = sort_size(amount)};
            sort.sort_direction = {draw.sort_direction.x, draw.sort_direction.y,
                                   draw.sort_direction.z, 0.0F};
            particle_jobs_.push_back({.kind = ComputeKind::Sort3D,
                                      .particles = emitter.buffer,
                                      .target = keys,
                                      .sort = sort});
            for (const auto& [j, k] : bitonic_steps(sort.size)) {
                sort.j = j;
                sort.k = k;
                sort.stage = 1;
                particle_jobs_.push_back({.kind = ComputeKind::Sort3D,
                                          .particles = emitter.buffer,
                                          .target = keys,
                                          .sort = sort});
            }
        }
        const auto source_at = static_cast<std::uint32_t>(particle_words_.size());
        pack_particle_vertices_3d(source, particle_words_);
        particle_jobs_.push_back(
            {.kind = ComputeKind::Mesh3D,
             .particles = emitter.buffer,
             .source = keys,
             .target = found.vertices,
             .mesh = mesh_uniforms_3d(draw, amount, static_cast<std::uint32_t>(source.size()),
                                      source_at)});
        if (auto flushed = flush_particle_jobs(); !flushed) {
            return flushed;
        }
        found.bounds = {.low = draw.box_low, .high = draw.box_high};
        return {};
    }

    Result<std::vector<Particle3D>> read_particles_3d(Particles3DId particles) override {
        if (in_frame_) {
            return frame_in_progress("read_particles_3d");
        }
        const auto it = particle_systems_3d_.find(particles);
        if (it == particle_systems_3d_.end()) {
            return unknown_particles_3d();
        }
        return read_storage<Particle3D>(it->second.buffer, it->second.amount);
    }

    Result<MeshId> create_mesh(std::span<const Vertex3D> vertices,
                               std::span<const std::uint32_t> indices,
                               std::span<const std::span<const std::uint32_t>> lods) override {
        if (auto checked = check_mesh(vertices, indices, lods); !checked) {
            return checked.error();
        }
        std::vector<IndexRange> ranges;
        const std::vector<std::uint32_t> all =
            mesh_index_buffer(vertices.size(), indices, lods, ranges);
        indices = all;
        // Queue writes run ahead of the command buffers sent after them, so the next frame
        // draws the mesh. SDFGI's voxelization reads both as storage.
        const Mesh mesh{.vertices = create_buffer(kMeshVertexUsage, vertices.size_bytes()),
                        .indices = create_buffer(WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst |
                                                     WGPUBufferUsage_Storage,
                                                 indices.size_bytes()),
                        .ranges = std::move(ranges),
                        .vertex_count = vertices.size(),
                        .bounds = mesh_bounds(vertices),
                        .previous = nullptr,
                        .moved = false,
                        .storage = false,
                        .previous_storage = false,
                        .version = 0,
                        .index_capacity = indices.size_bytes()};
        wgpuQueueWriteBuffer(queue_, mesh.vertices, 0, vertices.data(), vertices.size_bytes());
        wgpuQueueWriteBuffer(queue_, mesh.indices, 0, indices.data(), indices.size_bytes());
        const auto id = static_cast<MeshId>(next_mesh_++);
        meshes_[id] = mesh;
        return id;
    }

    Result<void> update_mesh(MeshId mesh, std::span<const Vertex3D> vertices) override {
        if (in_frame_) {
            return frame_in_progress("update_mesh");
        }
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return unknown_mesh(mesh);
        }
        if (auto checked = check_mesh_update(vertices, it->second.vertex_count); !checked) {
            return checked;
        }
        std::erase_if(skin_jobs_, [&](const SkinJob& job) { return job.mesh == mesh; });
        // The first update since a frame with TAA drew the mesh keeps the vertices it drew, for
        // the motion of the next one's: the buffers swap, and the new vertices go in the other.
        Mesh& found = it->second;
        ++found.version;
        if (!found.moved) {
            if (found.previous == nullptr) {
                found.previous = create_buffer(kMeshVertexUsage, vertices.size_bytes());
            }
            std::swap(found.vertices, found.previous);
            std::swap(found.storage, found.previous_storage);
            found.moved = true;
        }
        // Queue writes land after the command buffers sent before them, so frames already sent
        // draw the old vertices.
        wgpuQueueWriteBuffer(queue_, found.vertices, 0, vertices.data(), vertices.size_bytes());
        found.bounds = mesh_bounds(vertices);
        return {};
    }

    Result<void> update_mesh_indices(MeshId mesh, std::span<const std::uint32_t> indices) override {
        if (in_frame_) {
            return frame_in_progress("update_mesh_indices");
        }
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return unknown_mesh(mesh);
        }
        Mesh& found = it->second;
        if (auto checked = check_mesh_indices(indices, found.vertex_count); !checked) {
            return checked;
        }
        if (indices.size_bytes() > found.index_capacity) {
            // Room to grow into, so a cut that keeps growing doesn't make a buffer each time.
            // A multiple of 4, as storage bindings of the whole buffer need.
            // At most kMaxMeshIndices, so the whole-buffer storage binding stays in limits.
            const std::uint64_t capacity = std::min<std::uint64_t>(
                (indices.size_bytes() + (indices.size_bytes() / 2) + 3U) & ~std::uint64_t{3},
                std::max<std::uint64_t>(indices.size_bytes(), std::uint64_t{kMaxMeshIndices} * 4U));
            WGPUBuffer grown = create_buffer(WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst |
                                                 WGPUBufferUsage_Storage,
                                             capacity);
            if (grown == nullptr) {
                return make_error(ErrorCode::PlatformFailure,
                                  "making room for a mesh's indices failed");
            }
            destroy_buffer(found.indices);
            found.indices = grown;
            found.index_capacity = capacity;
        }
        // Queue writes land after the command buffers sent before them, so frames already sent
        // draw the old indices.
        wgpuQueueWriteBuffer(queue_, found.indices, 0, indices.data(), indices.size_bytes());
        found.ranges = {{.first = 0, .count = static_cast<std::uint32_t>(indices.size())}};
        ++found.version;
        return {};
    }

    void set_mesh_bounds(MeshId mesh, std::array<float, 3> low,
                         std::array<float, 3> high) override {
        if (const auto it = meshes_.find(mesh); it != meshes_.end()) {
            it->second.bounds = {.low = low, .high = high};
        }
    }

    void destroy_mesh(MeshId mesh) override {
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return;
        }
        std::erase_if(skin_jobs_, [&](const SkinJob& job) { return job.mesh == mesh; });
        for (WGPUBuffer buffer : {it->second.vertices, it->second.indices, it->second.previous}) {
            if (buffer == nullptr) {
                continue;
            }
            // The frame being built may still draw it, so it goes once the frame is sent.
            if (in_frame_) {
                pending_buffers_.push_back(buffer);
            } else {
                destroy_buffer(buffer);
            }
        }
        meshes_.erase(it);
    }

    // Texture graphs bake in compute, unless a slot is larger than a storage binding may be or
    // the build can't wait for the GPU to read them back.
    bool gpu_texture_graphs() const override { return can_wait_; }

    // Bakes a texture graph a dispatch a pass (shaders/texture_graph.hlsl), each slot a storage
    // buffer of RGBA floats, and reads back the outputs; inside a frame, and where compute
    // doesn't bake graphs, the CPU twin does.
    Result<std::vector<GraphTexels>>
    bake_texture_graph(const TextureGraphProgram& program,
                       std::span<const std::uint32_t> outputs) override {
        const std::uint64_t slot_bytes = std::uint64_t{program.width} * program.height * 16U;
        if (!gpu_texture_graphs() || in_frame_ || slot_bytes > max_storage_binding_) {
            return run_texture_graph(program, outputs);
        }
        if (auto checked = check_texture_graph(program); !checked) {
            return checked.error();
        }
        for (const std::uint32_t slot : outputs) {
            if (slot >= program.slots) {
                return make_error(ErrorCode::InvalidArgument,
                                  "an output names a slot past the last");
            }
        }
        if (graph_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kGraphLayout);
            info.compute.module = module(kGraphModule, joined(shaders::kTextureGraphComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            graph_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        std::vector<WGPUBuffer> slots;
        std::vector<WGPUBuffer> images;
        std::vector<WGPUBindGroup> made;
        const auto release = [&] {
            for (WGPUBindGroup group : made) {
                wgpuBindGroupRelease(group);
            }
            for (WGPUBuffer buffer : slots) {
                destroy_buffer(buffer);
            }
            for (WGPUBuffer buffer : images) {
                destroy_buffer(buffer);
            }
        };
        for (std::uint32_t i = 0; i < program.slots; ++i) {
            slots.push_back(
                create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc, slot_bytes));
        }
        // What a pass binds for inputs it leaves out: one texel, never read; then the images.
        const std::array<float, 4> white{1.0F, 1.0F, 1.0F, 1.0F};
        images.push_back(
            create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, sizeof(white)));
        wgpuQueueWriteBuffer(queue_, images[0], 0, white.data(), sizeof(white));
        for (const GraphImage& image : program.images) {
            const std::size_t bytes = image.texels.size() * sizeof(float);
            images.push_back(
                create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, bytes));
            wgpuQueueWriteBuffer(queue_, images.back(), 0, image.texels.data(), bytes);
        }
        uniforms_.clear();
        std::vector<std::uint32_t> at;
        at.reserve(program.passes.size());
        for (const GraphPass& pass : program.passes) {
            at.push_back(uniforms_.add(detail::graph_uniforms(program, pass)));
        }
        upload_uniforms();
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        const std::array<std::uint32_t, 2> groups = detail::graph_groups(program);
        for (std::size_t p = 0; p < program.passes.size(); ++p) {
            const GraphPass& pass = program.passes[p];
            const auto input = [&](std::size_t k) {
                return pass.in.at(k) == kNoGraphSlot ? images[0] : slots[pass.in.at(k)];
            };
            const GraphImage* image = detail::graph_image(program, pass);
            WGPUBuffer sampled =
                image == nullptr
                    ? images[0]
                    : images[1 + static_cast<std::size_t>(image - program.images.data())];
            const std::array input_entries{buffer_entry(0, input(0)), buffer_entry(1, input(1)),
                                           buffer_entry(2, input(2)), buffer_entry(3, input(3)),
                                           buffer_entry(4, sampled)};
            WGPUBindGroup inputs = bind_group(graph_inputs_layout_, input_entries);
            const std::array output_entries{buffer_entry(0, slots[pass.out])};
            WGPUBindGroup output = bind_group(skin_output_layout_, output_entries);
            made.push_back(inputs);
            made.push_back(output);
            // A pass each, so each dispatch sees what the one before wrote.
            WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
            wgpuComputePassEncoderSetPipeline(compute, graph_pipeline_);
            wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 1, output, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 2, graph_uniforms_group_, 1, &at[p]);
            wgpuComputePassEncoderDispatchWorkgroups(compute, groups[0], groups[1], 1);
            wgpuComputePassEncoderEnd(compute);
            wgpuComputePassEncoderRelease(compute);
        }
        std::vector<WGPUBuffer> readbacks;
        for (const std::uint32_t slot : outputs) {
            readbacks.push_back(
                create_buffer(WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, slot_bytes));
            wgpuCommandEncoderCopyBufferToBuffer(encoder, slots[slot], 0, readbacks.back(), 0,
                                                 slot_bytes);
        }
        submit(encoder);
        std::vector<GraphTexels> result;
        Result<void> read;
        for (WGPUBuffer readback : readbacks) {
            GraphTexels texels(static_cast<std::size_t>(slot_bytes / sizeof(float)));
            if (read) {
                read = map_and_read(readback, std::as_writable_bytes(std::span(texels)));
            }
            destroy_buffer(readback);
            result.push_back(std::move(texels));
        }
        release();
        if (!read) {
            return read.error();
        }
        return result;
    }

    bool gpu_grains() const override { return can_wait_; }

    // Runs a substep's passes over grains a dispatch each (shaders/grains.hlsl), reading one
    // buffer of places and writing the other, and reads back the last; inside a frame, and where
    // compute doesn't solve grains, the CPU twin does.
    Result<std::vector<std::array<float, 4>>> solve_grains(const GrainsSolveDesc& desc) override {
        if (!gpu_grains() || in_frame_) {
            return render::solve_grains(desc);
        }
        auto words = detail::grains_words(desc);
        if (!words) {
            return words.error();
        }
        if (desc.iterations <= 0) {
            return desc.places;
        }
        const std::uint64_t place_bytes = desc.places.size() * sizeof(desc.places[0]);
        if (place_bytes > max_storage_binding_ ||
            words.value().neighbors.size() * 4U > max_storage_binding_) {
            return render::solve_grains(desc);
        }
        if (grains_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kGrainsLayout);
            info.compute.module = module(kGrainsModule, joined(shaders::kGrainsComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            grains_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        std::vector<WGPUBuffer> buffers;
        std::vector<WGPUBindGroup> made;
        const auto release = [&] {
            for (WGPUBindGroup group : made) {
                wgpuBindGroupRelease(group);
            }
            for (WGPUBuffer buffer : buffers) {
                destroy_buffer(buffer);
            }
        };
        const auto upload = [&](std::span<const std::byte> bytes, WGPUBufferUsage usage) {
            buffers.push_back(create_buffer(usage | WGPUBufferUsage_CopyDst, bytes.size()));
            wgpuQueueWriteBuffer(queue_, buffers.back(), 0, bytes.data(), bytes.size());
        };
        upload(std::as_bytes(std::span(words.value().fixed)), WGPUBufferUsage_Storage);
        upload(std::as_bytes(std::span(words.value().neighbors)), WGPUBufferUsage_Storage);
        upload(std::as_bytes(std::span(words.value().links)), WGPUBufferUsage_Storage);
        for (int k = 0; k < 2; ++k) {
            upload(std::as_bytes(std::span(desc.places)),
                   WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
        }
        uniforms_.clear();
        const std::uint32_t at = uniforms_.add(words.value().uniforms);
        upload_uniforms();
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        const std::array<std::uint32_t, 2> groups =
            detail::grain_groups(words.value().uniforms.counts[0]);
        for (int iteration = 0; iteration < desc.iterations; ++iteration) {
            const auto from = static_cast<std::size_t>(3 + (iteration % 2));
            const std::array input_entries{buffer_entry(0, buffers[0]), buffer_entry(1, buffers[1]),
                                           buffer_entry(2, buffers[2]),
                                           buffer_entry(3, buffers[from])};
            WGPUBindGroup inputs = bind_group(skin_inputs_layout_, input_entries);
            const std::array output_entries{buffer_entry(0, buffers[7 - from])};
            WGPUBindGroup output = bind_group(skin_output_layout_, output_entries);
            made.push_back(inputs);
            made.push_back(output);
            // A pass each, so each dispatch sees what the one before wrote.
            WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
            wgpuComputePassEncoderSetPipeline(compute, grains_pipeline_);
            wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 1, output, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 2, grains_uniforms_group_, 1, &at);
            wgpuComputePassEncoderDispatchWorkgroups(compute, groups[0], groups[1], 1);
            wgpuComputePassEncoderEnd(compute);
            wgpuComputePassEncoderRelease(compute);
        }
        WGPUBuffer readback =
            create_buffer(WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, place_bytes);
        wgpuCommandEncoderCopyBufferToBuffer(
            encoder, buffers[3 + static_cast<std::size_t>(desc.iterations % 2)], 0, readback, 0,
            place_bytes);
        submit(encoder);
        std::vector<std::array<float, 4>> out(desc.places.size());
        const Result<void> read = map_and_read(readback, std::as_writable_bytes(std::span(out)));
        destroy_buffer(readback);
        release();
        if (!read) {
            return read.error();
        }
        return out;
    }

    bool gpu_skinning() const override { return true; }

    bool gpu_culling() const override { return true; }

    Result<SkinId> create_skin(const SkinDesc& desc) override {
        auto words = skin_words(desc);
        if (!words) {
            return words.error();
        }
        WebSkin skin{.words = std::move(words).value()};
        const std::array<const std::vector<std::uint32_t>*, 3> sources{
            &skin.words.rest, &skin.words.weights, &skin.words.shapes};
        for (std::size_t k = 0; k < sources.size(); ++k) {
            // A skin without weights or shapes still binds a buffer of a word.
            const std::vector<std::uint32_t>& from = *sources.at(k);
            const std::size_t bytes = from.size() * sizeof(std::uint32_t);
            skin.buffers.at(k) =
                create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, bytes);
            if (bytes > 0) {
                wgpuQueueWriteBuffer(queue_, skin.buffers.at(k), 0, from.data(), bytes);
            }
        }
        // The words stay for the poses' uniforms, but not the vertices they were uploaded from.
        skin.words.rest = {};
        skin.words.weights = {};
        skin.words.shapes = {};
        skin.has_weights = !desc.weights.empty();
        const auto id = static_cast<SkinId>(next_skin_++);
        skins_.emplace(id, std::move(skin));
        return id;
    }

    Result<void> skin_mesh(MeshId mesh, SkinId skin, std::span<const SkinJoint> joints,
                           std::span<const float> shape_weights, std::array<float, 3> low,
                           std::array<float, 3> high) override {
        if (in_frame_) {
            return frame_in_progress("skin_mesh");
        }
        const auto found_skin = skins_.find(skin);
        if (found_skin == skins_.end()) {
            return make_error(ErrorCode::NotFound, "no such skin");
        }
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return unknown_mesh(mesh);
        }
        Mesh& found = it->second;
        const WebSkin& kept = found_skin->second;
        if (found.vertex_count != kept.words.vertex_count) {
            return make_error(ErrorCode::InvalidArgument,
                              "a skin of " + std::to_string(kept.words.vertex_count) +
                                  " vertices can't move a mesh of " +
                                  std::to_string(found.vertex_count));
        }
        // The vertices are written where update_mesh writes them, the ones drawn before kept
        // for TAA as update_mesh keeps them. Every mesh's vertices can be written as storage.
        ++found.version;
        if (!found.moved) {
            if (found.previous == nullptr) {
                found.previous =
                    create_buffer(kMeshVertexUsage, found.vertex_count * sizeof(Vertex3D));
            }
            std::swap(found.vertices, found.previous);
            std::swap(found.storage, found.previous_storage);
            found.moved = true;
        }
        found.bounds = {.low = low, .high = high};
        std::erase_if(skin_jobs_, [&](const SkinJob& job) { return job.mesh == mesh; });
        SkinJob job{.mesh = mesh,
                    .skin = skin,
                    .uniforms = skin_pose(kept.words, joints, shape_weights, skin_poses_)};
        // The words' weights went with their upload, so the skin says whether it has them.
        job.uniforms.at[2] = kept.has_weights ? 1U : 0U;
        skin_jobs_.push_back(job);
        return {};
    }

    void destroy_skin(SkinId skin) override {
        const auto it = skins_.find(skin);
        if (it == skins_.end()) {
            return;
        }
        std::erase_if(skin_jobs_, [&](const SkinJob& job) { return job.skin == skin; });
        for (WGPUBuffer buffer : it->second.buffers) {
            // A frame being built may still read it, so it goes once the frame is sent.
            if (in_frame_) {
                pending_buffers_.push_back(buffer);
            } else {
                destroy_buffer(buffer);
            }
        }
        skins_.erase(it);
    }

    // Runs the skin_mesh calls since the last frame, a dispatch each, in a command buffer of
    // their own sent before the frame's.
    void flush_skins() {
        if (skin_jobs_.empty()) {
            return;
        }
        const std::vector<SkinJob> jobs = std::exchange(skin_jobs_, {});
        const std::vector<std::uint32_t> poses = std::exchange(skin_poses_, {});
        if (skin_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kSkinLayout);
            info.compute.module = module(kSkinModule, joined(shaders::kSkinComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            skin_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        const std::size_t bytes = poses.size() * sizeof(std::uint32_t);
        if (bytes > skin_poses_capacity_) {
            destroy_buffer(skin_poses_buffer_);
            skin_poses_capacity_ = std::max<std::uint64_t>(bytes, skin_poses_capacity_ * 2);
            skin_poses_buffer_ = create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                               skin_poses_capacity_);
        }
        wgpuQueueWriteBuffer(queue_, skin_poses_buffer_, 0, poses.data(), bytes);
        uniforms_.clear();
        std::vector<std::uint32_t> at;
        at.reserve(jobs.size());
        for (const SkinJob& job : jobs) {
            at.push_back(uniforms_.add(job.uniforms));
        }
        upload_uniforms();
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        std::vector<WGPUBindGroup> made;
        // One compute pass for every job: WebGPU orders the dispatches of a pass as passes.
        WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(compute, skin_pipeline_);
        for (std::size_t j = 0; j < jobs.size(); ++j) {
            const SkinJob& job = jobs[j];
            const auto mesh = meshes_.find(job.mesh);
            const auto skin = skins_.find(job.skin);
            if (mesh == meshes_.end() || skin == skins_.end()) {
                continue;
            }
            const std::array<WGPUBuffer, 3>& buffers = skin->second.buffers;
            const std::array input_entries{buffer_entry(0, buffers[0]), buffer_entry(1, buffers[1]),
                                           buffer_entry(2, buffers[2]),
                                           buffer_entry(3, skin_poses_buffer_)};
            WGPUBindGroup inputs = bind_group(skin_inputs_layout_, input_entries);
            const std::array output_entries{buffer_entry(0, mesh->second.vertices)};
            WGPUBindGroup output = bind_group(skin_output_layout_, output_entries);
            made.push_back(inputs);
            made.push_back(output);
            wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 1, output, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 2, skin_uniforms_group_, 1, &at[j]);
            const std::array<std::uint32_t, 2> groups = skin_groups(job.uniforms.counts[0]);
            wgpuComputePassEncoderDispatchWorkgroups(compute, groups[0], groups[1], 1);
        }
        wgpuComputePassEncoderEnd(compute);
        wgpuComputePassEncoderRelease(compute);
        submit(encoder);
        for (WGPUBindGroup group : made) {
            wgpuBindGroupRelease(group);
        }
    }

    // A texture draws can sample: one made, and not a reflection atlas.
    [[nodiscard]] bool usable(TextureId id) const {
        const auto it = textures_.find(id);
        return it != textures_.end() && it->second.desc.cubes == 0;
    }

    Result<bool> begin_frame(const Frame& frame) override {
        if (in_frame_) {
            return frame_in_progress("begin_frame");
        }
        if (auto errors = reported_errors(); !errors) {
            return errors.error();
        }
        flush_skins();
        if (frame.scene) {
            if (auto checked = check_scene(*frame.scene); !checked) {
                return checked.error();
            }
            if (auto checked = check_post(
                    frame.scene->post, [&](TextureId id) { return usable(id); },
                    [&](TextureId id) {
                        const TextureDesc& desc = textures_.at(id).desc;
                        return std::pair{desc.width, desc.height};
                    });
                !checked) {
                return checked.error();
            }
            if (auto checked = check_sky(*frame.scene, [&](TextureId id) { return usable(id); });
                !checked) {
                return checked.error();
            }
            if (auto checked = detail::check_effects(
                    *frame.scene,
                    [&](ShaderId id) {
                        const auto found = game_shaders_.find(id);
                        return found != game_shaders_.end() && !found->second.retired &&
                               found->second.type == ShaderType::Compositor;
                    },
                    [&](TextureId id) { return usable(id); });
                !checked) {
                return checked.error();
            }
            if (auto checked = check_reflections(*frame.scene,
                                                 [&](TextureId id) {
                                                     const auto found = textures_.find(id);
                                                     return found == textures_.end()
                                                                ? 0U
                                                                : found->second.desc.cubes;
                                                 });
                !checked) {
                return checked.error();
            }
            if (frame.scene->capture) {
                return begin_capture(frame);
            }
        }
        WGPUTexture target = nullptr;
        WGPUTextureView view = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        WGPUTextureFormat format = kTextureFormat;
        if (frame.target == TextureId::None) {
            if (surface_ == nullptr) {
                return make_error(ErrorCode::InvalidArgument,
                                  "this device has no window; draw to a render-target texture");
            }
            format = surface_format_;
        } else {
            const auto it = textures_.find(frame.target);
            if (it == textures_.end()) {
                return unknown_texture(frame.target);
            }
            if (!it->second.desc.render_target) {
                return not_a_render_target(frame.target);
            }
            view = it->second.gpu.view;
            width = it->second.desc.width;
            height = it->second.desc.height;
        }
        if (auto checked = check_lighting(
                frame.lighting, frame.target, [&](TextureId id) { return usable(id); },
                [&](TextureId id) {
                    const TextureDesc& desc = textures_.at(id).desc;
                    return std::pair{desc.width, desc.height};
                });
            !checked) {
            return checked.error();
        }
        // Made first, so a failure leaves nothing half started. Pipelines for materials are made
        // when a draw first needs them.
        if (auto pipeline = pipeline_for(format, ShaderKind::Sprite, BlendMode::Mix); !pipeline) {
            return pipeline.error();
        }
        // The frames before are kept only while the target's frames draw SSR, or TAA.
        if (!frame.scene || !uses_ssr(*frame.scene)) {
            forget_ssr_history(frame.target);
        }
        if (!frame.scene || !uses_taa(*frame.scene)) {
            forget_taa_history(frame.target);
        }
        if (!frame.scene || !uses_fsr2(*frame.scene)) {
            forget_fsr2_frames(frame.target);
        }
        if (!frame.scene || !uses_volumetric_fog(*frame.scene)) {
            forget_fog_frames(frame.target);
        }
        if (!frame.scene || !uses_sdfgi(*frame.scene)) {
            forget_sdfgi_frames(frame.target);
        }
        if (frame.target == TextureId::None) {
            int pixels_wide = 0;
            int pixels_high = 0;
            SDL_GetWindowSizeInPixels(window_, &pixels_wide, &pixels_high);
            if (pixels_wide <= 0 || pixels_high <= 0) {
                // Hidden or zero sized: there is nothing to draw to this time.
                start_frame(frame, nullptr, 0, 0, false);
                return false;
            }
            width = static_cast<std::uint32_t>(pixels_wide);
            height = static_cast<std::uint32_t>(pixels_high);
            if (width != surface_width_ || height != surface_height_) {
                WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
                config.device = device_;
                config.format = surface_format_;
                config.usage = WGPUTextureUsage_RenderAttachment;
                config.width = width;
                config.height = height;
                config.alphaMode = WGPUCompositeAlphaMode_Opaque;
                config.presentMode = WGPUPresentMode_Fifo;
                wgpuSurfaceConfigure(surface_, &config);
                surface_width_ = width;
                surface_height_ = height;
            }
            WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
            wgpuSurfaceGetCurrentTexture(surface_, &current);
            if (current.texture == nullptr ||
                (current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
                 current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)) {
                return make_error(ErrorCode::PlatformFailure,
                                  "getting the canvas's next image failed");
            }
            target = current.texture;
            view = wgpuTextureCreateView(target, nullptr);
        }
        start_frame(frame, view, width, height, true);
        frame_texture_ = target;
        frame_format_ = format;
        if (frame.scene && frame.scene->method == RenderMethod::ForwardPlus) {
            // The sky and meshes draw at FSR 2's render size, and the post passes at the frame's.
            prepare_forward(width, height, frame.scene->post.auto_exposure);
            const bool sdfgi = uses_sdfgi(*frame.scene);
            if (uses_prepass(*frame.scene) || sdfgi) {
                prepare_prepass(scene_width_, scene_height_);
            }
            if (uses_ssr(*frame.scene)) {
                prepare_ssr(frame.target, scene_width_, scene_height_, frame.scene->ssr.settings);
            }
            if (uses_ssao(*frame.scene) || uses_ssr(*frame.scene) || sdfgi) {
                prepare_screen(scene_width_, scene_height_,
                               sdfgi ? kSdfgiScreenLayers : kScreenLayers);
            }
            if (sdfgi) {
                prepare_sdfgi(frame.target);
            }
            if (uses_taa(*frame.scene)) {
                prepare_taa(frame.target, width, height);
            }
            if (uses_fsr2(*frame.scene)) {
                prepare_fsr2(frame.target, {scene_width_, scene_height_, width, height},
                             uses_fsr3(*frame.scene));
            }
            if (uses_volumetric_fog(*frame.scene)) {
                prepare_volumetric_fog(frame.target,
                                       fog_volume_size(frame.scene->volumetric_fog.settings,
                                                       scene_width_, scene_height_));
            }
            if (uses_frame_generation(*frame.scene) && frame.target != TextureId::None) {
                prepare_generation(frame.target, {scene_width_, scene_height_}, {width, height},
                                   !uses_taa(*frame.scene) && !uses_fsr2(*frame.scene));
            }
            if (uses_motion_blur(*frame.scene)) {
                // Its own motion vectors, where TAA, FSR 2 and frame generation draw none.
                const bool generated =
                    uses_frame_generation(*frame.scene) && frame.target != TextureId::None;
                prepare_motion_blur(frame.target, {scene_width_, scene_height_},
                                    !uses_taa(*frame.scene) && !uses_fsr2(*frame.scene) &&
                                        !generated);
            }
        } else if (frame.scene && post_processes(frame.scene->post)) {
            prepare_post(width, height);
        }
        return true;
    }

    [[nodiscard]] bool generates_frames() const override { return true; }

    Result<void> generate_frame(TextureId target, TextureId into) override {
        if (in_frame_) {
            return frame_in_progress("generate_frame");
        }
        for (const TextureId id : {target, into}) {
            const auto it = textures_.find(id);
            if (it == textures_.end()) {
                return unknown_texture(id);
            }
            if (!it->second.desc.render_target) {
                return not_a_render_target(id);
            }
        }
        if (into == target) {
            return make_error(ErrorCode::InvalidArgument,
                              "generate_frame writes into another render target than target");
        }
        const Texture& shown = textures_.at(target);
        const Texture& made = textures_.at(into);
        if (made.desc.width != shown.desc.width || made.desc.height != shown.desc.height) {
            return make_error(ErrorCode::InvalidArgument,
                              "generate_frame writes into a render target of target's size");
        }
        GenerationFrames& frames = generation_frames(target);
        const std::array<std::uint32_t, 2> display{shown.desc.width, shown.desc.height};
        // A still frame is drawn at the display size.
        generation_buffers(frames, frames.prepared ? frames.layout.render : display, display);
        if (frames.frames == 0) {
            frames.still_reprojection = reprojection(kNoCamera, kNoCamera);
            frames.camera = frame_generation_camera(kNoCamera);
        }
        // Frames are generated between two the target drew one after the other.
        const bool reset =
            frames.fresh || frames.frames == 0 || frames.generated_from + 1 != frames.frames;
        uniforms_.clear();
        std::vector<FrameGenerationDispatch> still;
        std::vector<std::uint32_t> still_at;
        if (!frames.prepared) {
            still = frame_generation_prepare_plan(frames.layout, frames.still_reprojection,
                                                  frames.camera, true);
            still_at = add_generation_uniforms(still);
        }
        const std::vector<FrameGenerationDispatch> plan =
            frame_generation_plan(frames.layout, frames.camera, reset);
        const std::vector<std::uint32_t> plan_at = add_generation_uniforms(plan);
        const std::uint32_t where = uniforms_.add(std::array<std::uint32_t, 4>{
            display[0],
            frames.layout.sections.at(static_cast<std::size_t>(FrameGenerationSection::OutRgba)), 0,
            0});
        upload_uniforms();
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        if (!frames.prepared) {
            encode_generation(encoder, frames, still, still_at, shown.gpu.view, nullptr);
        }
        encode_generation(encoder, frames, plan, plan_at, shown.gpu.view, nullptr);
        const std::array words{buffer_entry(0, frames.words)};
        WGPUBindGroup storage = bind_group(fog_sky_storage_layout_, words);
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = made.gpu.view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, generation_draw_pipeline(gpu_format(made.stored)));
        wgpuRenderPassEncoderSetBindGroup(pass, 0, storage, 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(pass, 3, generation_draw_uniforms_group_, 1, &where);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        submit(encoder);
        wgpuBindGroupRelease(storage);
        frames.generated_from = frames.frames;
        frames.fresh = false;
        return {};
    }

    Result<void> draw(TextureId texture, std::span<const Vertex2D> vertices,
                      const Material& material) override {
        if (!in_frame_) {
            return no_frame("draw");
        }
        if (auto checked = check_draw(texture, material); !checked) {
            return checked;
        }
        if (auto checked = check_vertices(vertices, frame_vertex_count()); !checked) {
            return checked;
        }
        if (vertices.empty() || !frame_drawn_) {
            return {}; // nothing to draw, or a skipped frame
        }
        const auto count = static_cast<std::uint32_t>(vertices.size());
        if (batches_.empty() || batches_.back().particles || batches_.back().texture != texture ||
            batches_.back().material != material) {
            auto batch =
                make_batch(texture, material, static_cast<std::uint32_t>(vertices_.size()));
            if (!batch) {
                return batch.error();
            }
            batches_.push_back(std::move(batch).value());
            ++stats_.draws;
        }
        batches_.back().count += count;
        vertices_.insert(vertices_.end(), vertices.begin(), vertices.end());
        stats_.triangles += count / 3;
        return {};
    }

    Result<void> draw_mesh(MeshId mesh, const Mat4& transform, const Material3D& material,
                           std::uint32_t layers, ShadowCasting shadows,
                           const std::optional<Mat4>& previous, std::uint32_t lod) override {
        if (!in_frame_) {
            return no_frame("draw_mesh");
        }
        const auto it = meshes_.find(mesh);
        if (auto checked =
                check_mesh_draw(frame_.scene.has_value(), it != meshes_.end(), mesh, transform,
                                material, frame_.target, [&](TextureId id) { return usable(id); });
            !checked) {
            return checked;
        }
        if (auto checked = check_previous_transform(previous); !checked) {
            return checked;
        }
        if (auto checked = check_lod(lod, it->second.ranges.size() - 1); !checked) {
            return checked;
        }
        if (material.shader != ShaderId::None) {
            const auto found = game_shaders_.find(material.shader);
            if (found == game_shaders_.end() || found->second.retired ||
                found->second.type != ShaderType::Spatial) {
                return not_spatial_shader(material.shader);
            }
        }
        if (!frame_drawn_) {
            return {}; // a skipped frame
        }
        make_depth_target(scene_width_, scene_height_);
        prepare_shadows(*frame_.scene);
        prepare_radiance(*frame_.scene);
        MeshBatch batch{
            .vertices = it->second.vertices,
            .indices = it->second.indices,
            .range = it->second.ranges[lod],
            .bounds = it->second.bounds,
            .pipeline = mesh_pipeline_for(world_format(*frame_.scene, frame_format_), material,
                                          frame_.scene->method == RenderMethod::ForwardPlus),
            .normal_pipeline = nullptr,
            .bindings = {},
            .previous_vertices = it->second.moved ? it->second.previous : it->second.vertices,
            .version = it->second.version};
        // SSAO's, SSR's, SDFGI's, TAA's and FSR 2's prepass draws the opaque meshes' normals, and
        // with TAA or FSR 2 their motion vectors.
        if ((uses_prepass(*frame_.scene) || uses_sdfgi(*frame_.scene)) &&
            material.transparency != Transparency::Alpha) {
            batch.normal_pipeline = uses_motion_vectors(*frame_.scene)
                                        ? motion_pipeline_for(material.cull, material.shader)
                                        : normal_pipeline_for(material.cull, material.shader);
        }
        // Subsurface scattering's textures are made at the first draw whose light scatters, so
        // frames without one make none.
        if (uses_subsurface(*frame_.scene) && draws_subsurface(material)) {
            prepare_subsurface(scene_width_, scene_height_);
            batch.subsurface_pipeline = subsurface_pipeline_for(material.cull);
        }
        // Mesh blending's slots pass, for a mesh that blends. A game's vertex() places corners
        // the slots pass wouldn't.
        if (uses_mesh_blend(*frame_.scene) && draws_mesh_blend(material) &&
            (material.shader == ShaderId::None ||
             game_shaders_.at(material.shader).vertex == nullptr)) {
            make_depth_target(scene_width_, scene_height_);
            batch.blend_pipeline = mesh_blend_id_pipeline_for(material.cull);
        }
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.bindings.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
        }
        mesh_draws_.push_back({.mesh = mesh,
                               .transform = transform,
                               .material = material,
                               .layers = layers,
                               .shadows = shadows,
                               .previous = previous.value_or(transform),
                               .lod = lod});
        mesh_batches_.push_back(batch);
        ++stats_.draws;
        stats_.triangles += batch.range.count / 3;
        return {};
    }

    Result<void> end_frame() override {
        if (!in_frame_) {
            return no_frame("end_frame");
        }
        in_frame_ = false;
        if (!frame_drawn_) {
            // A skipped frame draws nothing, but its particles still run.
            Result<void> flushed = flush_particle_jobs();
            finish_frame();
            return flushed;
        }
        // The uniforms every pass reads, then the buffers they need, all written ahead of the
        // command buffer that reads them.
        uniforms_.clear();
        const auto base = static_cast<std::uint32_t>(vertices_.size());
        std::vector<std::uint32_t> job_uniforms = particle_job_uniforms(base);
        const Mat4 view = frame_.view.value_or(
            pixel_projection(static_cast<float>(frame_width_), static_cast<float>(frame_height_)));
        std::optional<std::uint32_t> lights;
        if (std::ranges::any_of(
                batches_, [](const Batch& batch) { return batch.kind == ShaderKind::Material; })) {
            lights = uniforms_.add(lights_uniforms(frame_.lighting));
        }
        struct BatchUniforms {
            std::uint32_t view = 0;
            std::uint32_t vertex_program = 0; // a game shader's
            std::uint32_t program = 0;
        };
        std::vector<BatchUniforms> batch_uniforms;
        batch_uniforms.reserve(batches_.size());
        std::optional<std::pair<Mat4, std::uint32_t>> pushed;
        for (const Batch& batch : batches_) {
            // The view, times the draw's transform if it has one, added when it changes.
            const Mat4 matrix =
                batch.material.transform ? multiply(view, *batch.material.transform) : view;
            if (!pushed || pushed->first != matrix) {
                pushed.emplace(matrix, uniforms_.add(transposed(matrix)));
            }
            BatchUniforms at{.view = pushed->second, .vertex_program = 0, .program = 0};
            if (batch.kind == ShaderKind::Material) {
                at.program = uniforms_.add(program_uniforms(batch.material, batch.texel));
            }
            if (batch.material.shader != ShaderId::None) {
                at.vertex_program =
                    uniforms_.add(vertex_program_uniforms(batch.material, batch.texel));
            }
            batch_uniforms.push_back(at);
        }
        const bool forward = frame_.scene && frame_.scene->method == RenderMethod::ForwardPlus;
        // FSR 2's frame: its clock's next frame, whose point of the jitter phases moves the camera,
        // even with no meshes, as the software device's.
        Fsr2Frames* fsr2 =
            forward && uses_fsr2(*frame_.scene) ? find_fsr2_frames(frame_.target) : nullptr;
        std::array<float, 2> jitter{};
        if (fsr2 != nullptr) {
            const std::uint32_t phases = fsr2_phase_count(scene_width_, frame_width_);
            fsr2->clock.advance(phases);
            jitter = camera_jitter(fsr2->clock.frames, phases, scene_width_, scene_height_);
        }
        const MeshUniforms mesh_uniforms = add_mesh_uniforms(fsr2, jitter);
        const std::optional<ProbeCapture> capture =
            frame_.scene ? frame_.scene->capture : std::nullopt;
        const bool post = !forward && frame_.scene && post_processes(frame_.scene->post);
        const bool sky = frame_.scene && sky_draws(*frame_.scene);
        // Depth of field, motion blur and FSR 2 need the depth buffer cleared, even with nothing
        // drawn over it.
        const bool dof =
            forward && (uses_dof(frame_.scene->post) || uses_motion_blur(*frame_.scene));
        if (dof || fsr2 != nullptr) {
            make_depth_target(scene_width_, scene_height_);
        }
        std::optional<std::uint32_t> sky_uniforms_at;
        if (sky) {
            // Seen through TAA's jitter or FSR 2's, as the meshes.
            std::array<float, 2> sky_jitter = jitter;
            if (forward && !mesh_draws_.empty() && uses_taa(*frame_.scene)) {
                if (const TaaHistory* taa = find_taa_history(frame_.target); taa != nullptr) {
                    sky_jitter = taa_jitter(taa->frames, scene_width_, scene_height_);
                }
            }
            SkyUniforms uniforms =
                sky_uniforms(*frame_.scene, scene_width_, scene_height_, sky_jitter);
            uniforms.orientation = transposed(uniforms.orientation);
            sky_uniforms_at = uniforms_.add(uniforms);
            make_depth_target(scene_width_, scene_height_);
        }
        std::vector<PostDraw> post_draws;
        if (capture) {
            // drawn into the raw cube alone
        } else if (forward) {
            post_draws = forward_draws_for(*frame_.scene);
        } else if (post) {
            post_draws = post_draws_for(frame_.scene->post);
        }
        const RadianceOffsets radiance_offsets =
            radiance_draws_ ? add_radiance_uniforms(*frame_.scene) : RadianceOffsets{};
        // SSAO's passes and their uniforms, in a frame with meshes to light.
        std::optional<SsaoPlan> ssao;
        std::vector<std::uint32_t> ssao_uniforms_at;
        if (forward && !mesh_draws_.empty() && uses_ssao(*frame_.scene)) {
            ssao = ssao_plan(frame_.scene->ssao.settings, scene_width_, scene_height_);
            for (const SsaoStep& step : ssao->steps) {
                ssao_uniforms_at.push_back(
                    uniforms_.add(ssao_uniforms(frame_.scene->ssao, step, frame_.scene->projection,
                                                scene_width_, scene_height_)));
            }
        }
        // SSR's passes (none for the copies) and the last frame's, and their uniforms. SSR
        // reflects the frame before, which a target's first frame draws first without it.
        std::optional<SsrPlan> ssr;
        std::vector<std::uint32_t> ssr_uniforms_at;
        std::uint32_t last_frame_at = 0;
        SsrHistory* history = nullptr;
        SsrCamera seen;
        if (forward && !mesh_draws_.empty() && uses_ssr(*frame_.scene)) {
            const Scene3D& scene = *frame_.scene;
            history = &ssr_history(frame_.target);
            seen = ssr_camera(scene);
            const SsrCamera last = history->primed ? history->camera : seen;
            ssr = ssr_plan(scene.ssr.settings, scene_width_, scene_height_);
            for (const SsrStep& step : ssr->steps) {
                ssr_uniforms_at.push_back(
                    step.pass == SsrPass::CopyLevels
                        ? 0
                        : uniforms_.add(gpu_ssr_uniforms(ssr_uniforms(
                              scene.ssr, step, seen, last, scene_width_, scene_height_))));
            }
            last_frame_at = uniforms_.add(gpu_ssr_uniforms(ssr_uniforms(
                scene.ssr, ssr_last_frame_step(), seen, seen, scene_width_, scene_height_)));
        }
        // TAA's pass, in a frame with meshes to blend with the target's frames before.
        TaaHistory* taa = forward && !mesh_draws_.empty() && uses_taa(*frame_.scene)
                              ? find_taa_history(frame_.target)
                              : nullptr;
        const std::uint32_t taa_uniforms_at =
            taa != nullptr ? uniforms_.add(taa_uniforms(frame_width_, frame_height_)) : 0;
        // Subsurface scattering's blur across and down, in a frame with meshes that scatter.
        std::optional<std::array<std::uint32_t, 2>> subsurface_at;
        if (forward && uses_subsurface(*frame_.scene) &&
            std::ranges::any_of(mesh_batches_, [](const MeshBatch& batch) {
                return batch.subsurface_pipeline != nullptr;
            })) {
            subsurface_at = std::array<std::uint32_t, 2>{
                uniforms_.add(
                    subsurface_uniforms(*frame_.scene, scene_width_, scene_height_, false)),
                uniforms_.add(
                    subsurface_uniforms(*frame_.scene, scene_width_, scene_height_, true))};
        }
        // The compositor effects' uniforms, each reading the prepass's normals where it asks and
        // the frame drew them.
        const bool effects = forward && detail::uses_effects(*frame_.scene);
        const bool effect_normals = effects && !mesh_draws_.empty() &&
                                    detail::effects_need_normals(*frame_.scene) &&
                                    prepass_.normals.texture != nullptr;
        effect_uniforms_at_.clear();
        if (effects) {
            make_depth_target(scene_width_, scene_height_);
            for (const CompositorEffect3D& effect : frame_.scene->effects) {
                CompositorUniforms uniforms =
                    detail::compositor_uniforms(*frame_.scene, effect, scene_width_, scene_height_,
                                                effect_normals && effect.normal_roughness);
                for (Mat4* matrix : {&uniforms.projection, &uniforms.inv_projection, &uniforms.view,
                                     &uniforms.inv_view}) {
                    *matrix = transposed(*matrix);
                }
                effect_uniforms_at_.push_back(uniforms_.add(uniforms));
            }
        }
        // TAA blends frames that draw meshes; one without starts it again.
        if (mesh_draws_.empty() && frame_.scene && uses_taa(*frame_.scene)) {
            if (TaaHistory* frames = find_taa_history(frame_.target); frames != nullptr) {
                frames->primed = false;
            }
        }
        // FSR 2's passes' uniforms, then the reconstruct pass's: it clears the depths, then
        // scatters them. FSR 3's then add the reduce pass's, one for each level it draws.
        std::array<std::uint32_t, 5> fsr2_uniforms_at{};
        if (fsr2 != nullptr) {
            const Mat4 view_projection = multiply(frame_.scene->projection, frame_.scene->camera);
            const Fsr2Frame frame{.render_width = scene_width_,
                                  .render_height = scene_height_,
                                  .display_width = frame_width_,
                                  .display_height = frame_height_,
                                  .jitter = jitter,
                                  .projection = frame_.scene->projection,
                                  .view_projection = view_projection,
                                  .previous = fsr2->clock.frames == 0 ? view_projection
                                                                      : fsr2->view_projection,
                                  .sharpness = frame_.scene->fsr2->sharpness,
                                  .frame_index = fsr2->clock.frames,
                                  .phases = fsr2->clock.phases};
            if (fsr2->fsr3) {
                Fsr3Uniforms uniforms = fsr3_uniforms(frame, fsr2->jitter);
                fsr2_uniforms_at[0] = uniforms_.add(uniforms);
                for (const std::int32_t step : {0, 1}) {
                    uniforms.fsr2.options[2] = step;
                    fsr2_uniforms_at.at(static_cast<std::size_t>(1 + step)) =
                        uniforms_.add(uniforms);
                }
                uniforms.fsr2.options[2] = 0;
                for (const std::int32_t level : {1, 2}) {
                    uniforms.fsr2.options[0] = level;
                    fsr2_uniforms_at.at(static_cast<std::size_t>(2 + level)) =
                        uniforms_.add(uniforms);
                }
            } else {
                Fsr2Uniforms uniforms = fsr2_uniforms(frame);
                fsr2_uniforms_at[0] = uniforms_.add(uniforms);
                for (const std::int32_t step : {0, 1}) {
                    uniforms.options[2] = step;
                    fsr2_uniforms_at.at(static_cast<std::size_t>(1 + step)) =
                        uniforms_.add(uniforms);
                }
            }
        }
        // Frame generation's prepare pass, after a prepass with motion vectors: from the camera
        // they were drawn from (the frame before's, for TAA's and FSR 2's).
        GenerationFrames* generation = generation_frames_drawn();
        std::vector<std::uint32_t> generation_uniforms_at;
        std::vector<FrameGenerationDispatch> generation_plan;
        if (generation != nullptr) {
            const Mat4 view_projection = multiply(frame_.scene->projection, frame_.scene->camera);
            Mat4 previous = view_projection;
            if (taa != nullptr) {
                previous = taa->primed ? taa->view_projection : view_projection;
            } else if (fsr2 != nullptr) {
                previous = fsr2->clock.frames == 0 ? view_projection : fsr2->view_projection;
            } else {
                previous = generation->primed ? generation->view_projection : view_projection;
            }
            generation->camera = frame_generation_camera(frame_.scene->projection);
            generation_plan = frame_generation_prepare_plan(generation->layout,
                                                            reprojection(view_projection, previous),
                                                            generation->camera, false);
            generation_uniforms_at = add_generation_uniforms(generation_plan);
        }
        std::optional<ProbeOffsets> probe_offsets;
        if (capture && capture->face + 1 == kCubeFaces) {
            probe_offsets = add_probe_uniforms(*capture);
        }
        upload_frame();

        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        // Particles run and write their quads ahead of the render pass that draws them.
        encode_particle_jobs(encoder, job_uniforms);
        // The camera's passes draw what mesh_cull.hlsl leaves in view, by indirect draws.
        if (!mesh_draws_.empty()) {
            encode_cull(encoder, mesh_uniforms);
        }
        // The sky and meshes draw first, in a pass of their own, and the 2D draws go over them.
        if (!mesh_draws_.empty()) {
            encode_shadows(encoder, mesh_uniforms);
        }
        if (radiance_draws_) {
            encode_radiance(encoder, *frame_.scene, radiance_offsets);
        }
        if (mesh_uniforms.fog_frames != nullptr) {
            encode_volumetric_fog(encoder, mesh_uniforms);
        }
        // The prepass draws the motion vectors into TAA's history's next texture, or FSR 2's own,
        // or frame generation's.
        WGPUTextureView velocity = nullptr;
        if (taa != nullptr) {
            velocity = taa->velocity.at(1 - taa->last).view;
        } else if (fsr2 != nullptr && !mesh_draws_.empty()) {
            velocity = fsr2_textures_.velocity.view;
        } else if (generation != nullptr) {
            velocity = generation->velocity.view;
        } else if (const MotionBlurFrames* blur = motion_blur_frames_drawn(); blur != nullptr) {
            velocity = blur->velocity.view;
        }
        if (ssao || ssr || velocity != nullptr || sdfgi_work_.has_value() || effect_normals) {
            // FSR 2 works the sky's motion vectors out from the depth.
            encode_prepass(encoder, mesh_uniforms, velocity, taa == nullptr && fsr2 != nullptr);
        } else if (fsr2 != nullptr) {
            // A frame with no meshes is all sky.
            clear_texture(encoder, fsr2_textures_.velocity.view, kInvalidMotion);
        }
        if (generation != nullptr) {
            encode_generation(encoder, *generation, generation_plan, generation_uniforms_at,
                              prepass_.depth.view, velocity);
            generation->prepared_now = true;
        }
        if (sdfgi_work_) {
            encode_sdfgi(encoder, *sdfgi_work_);
        }
        if (ssao) {
            encode_ssao(encoder, *ssao, ssao_uniforms_at);
        }
        if (ssr && !history->primed) {
            encode_meshes(encoder, mesh_uniforms, sky_uniforms_at, ssao.has_value(), false,
                          subsurface_at, false);
            encode_ssr_step(encoder, ssr_last_frame_step(), last_frame_at, *history, {});
        }
        if (ssr) {
            encode_ssr(encoder, *ssr, ssr_uniforms_at, *history);
        }
        if (!mesh_draws_.empty() || sky || dof || capture || fsr2 != nullptr || effects) {
            encode_meshes(encoder, mesh_uniforms, sky_uniforms_at, ssao.has_value(),
                          ssr.has_value(), subsurface_at, effects);
        }
        if (taa != nullptr) {
            encode_taa(encoder, *taa, taa_uniforms_at,
                       multiply(frame_.scene->projection, frame_.scene->camera));
        }
        if (fsr2 != nullptr) {
            encode_fsr2(encoder, *fsr2, fsr2_uniforms_at,
                        multiply(frame_.scene->projection, frame_.scene->camera), jitter);
        }
        if (capture) {
            if (probe_offsets) {
                encode_probe(encoder, *capture, *probe_offsets);
            }
            submit(encoder);
            finish_frame();
            return {};
        }
        if (ssr) {
            encode_ssr_step(encoder, ssr_last_frame_step(), last_frame_at, *history, {});
            history->camera = seen;
            history->primed = true;
        }
        if (forward || post) {
            encode_post(encoder, post_draws);
        }
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = frame_view_;
        color.loadOp =
            mesh_draws_.empty() && !sky && !post && !forward ? WGPULoadOp_Clear : WGPULoadOp_Load;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = {
            .r = frame_.clear.r, .g = frame_.clear.g, .b = frame_.clear.b, .a = frame_.clear.a};
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        if (!batches_.empty()) {
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertex_buffer_, 0, WGPU_WHOLE_SIZE);
            WGPURenderPipeline bound = nullptr;
            for (std::size_t i = 0; i < batches_.size(); ++i) {
                const Batch& batch = batches_[i];
                if (batch.pipeline != bound) {
                    wgpuRenderPassEncoderSetPipeline(pass, batch.pipeline);
                    bound = batch.pipeline;
                }
                const std::array<std::uint32_t, 2> vertex_offsets{batch_uniforms[i].view,
                                                                  batch_uniforms[i].vertex_program};
                wgpuRenderPassEncoderSetBindGroup(pass, 1, vertex_uniforms_group_,
                                                  vertex_offsets.size(), vertex_offsets.data());
                wgpuRenderPassEncoderSetBindGroup(pass, 2, texture_group(batch), 0, nullptr);
                if (batch.kind == ShaderKind::Material) {
                    const std::array<std::uint32_t, 2> fragment_offsets{batch_uniforms[i].program,
                                                                        lights.value_or(0)};
                    wgpuRenderPassEncoderSetBindGroup(pass, 3, fragment_uniforms_group_,
                                                      fragment_offsets.size(),
                                                      fragment_offsets.data());
                }
                wgpuRenderPassEncoderDraw(pass, batch.count, 1,
                                          batch.particles ? base + batch.first : batch.first, 0);
            }
        }
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        count_generated_frame();
        submit(encoder);
        ++stats_.frames;
        finish_frame();
        return {};
    }

    Result<Image> read_texture(TextureId texture) override {
        if (in_frame_) {
            return frame_in_progress("read_texture");
        }
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return unknown_texture(texture);
        }
        const TextureDesc& desc = it->second.desc;
        if (!desc.render_target) {
            return not_a_render_target(texture);
        }
        // A copy's rows start at multiples of 256 bytes, so they are read out one by one.
        const std::uint32_t row = desc.width * 4;
        const std::uint32_t stride =
            (row + kCopyRowAlignment - 1) / kCopyRowAlignment * kCopyRowAlignment;
        const std::uint64_t size = std::uint64_t{stride} * desc.height;
        WGPUBuffer readback =
            create_buffer(WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, size);
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        source.texture = it->second.gpu.texture;
        WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        destination.buffer = readback;
        destination.layout.bytesPerRow = stride;
        destination.layout.rowsPerImage = desc.height;
        const WGPUExtent3D extent{
            .width = desc.width, .height = desc.height, .depthOrArrayLayers = 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &destination, &extent);
        submit(encoder);
        std::vector<std::byte> rows(static_cast<std::size_t>(size));
        auto mapped = map_and_read(readback, rows);
        destroy_buffer(readback);
        if (!mapped) {
            return mapped.error();
        }
        Image image{.width = desc.width, .height = desc.height, .pixels = {}};
        image.pixels.resize(std::size_t{row} * desc.height);
        for (std::uint32_t y = 0; y < desc.height; ++y) {
            std::memcpy(image.pixels.data() + (std::size_t{y} * row),
                        rows.data() + (std::size_t{y} * stride), row);
        }
        return image;
    }

    // Browsers show a canvas's frames when the display refreshes, and WebGPU on the web presents
    // no other way, so V-Sync is always on there.
    VsyncMode set_vsync(VsyncMode mode) override {
        vsync_ = surface_ == nullptr ? mode : VsyncMode::Enabled;
        return vsync_;
    }
    [[nodiscard]] VsyncMode vsync() const override { return vsync_; }

    [[nodiscard]] Stats stats() const override {
        Stats stats = stats_;
        stats.textures = static_cast<std::uint32_t>(textures_.size());
        for (const auto& [id, texture] : textures_) {
            TextureDesc stored = texture.desc;
            stored.format = texture.stored;
            stats.texture_bytes += texture_bytes(stored);
        }
        for (const detail::FrameGraphReport::Pass& pass : graph_report_.passes) {
            ++(pass.culled ? stats.graph_culled : stats.graph_passes);
        }
        stats.graph_groups = graph_report_.groups;
        stats.transient_bytes = graph_report_.transient_bytes;
        stats.transient_allocated_bytes = graph_report_.allocated_bytes;
        return stats;
    }

private:
    struct GpuTexture {
        WGPUTexture texture = nullptr;
        WGPUTextureView view = nullptr;
        Filter filter = Filter::Linear;
    };

    struct Texture {
        GpuTexture gpu;
        // As it was made, in the format update_texture takes.
        TextureDesc desc;
        // The format on the GPU: desc's, or RGBA8 where the GPU doesn't sample that.
        TextureFormat stored = TextureFormat::Rgba8;
    };

    // The textures and samplers a batch binds: a key for the group that binds them.
    using TextureBindings = std::array<std::pair<WGPUTextureView, WGPUSampler>,
                                       std::max(kMaterialSamplers, kMeshTextures + 5)>;
    struct BindingsHash {
        std::size_t operator()(const TextureBindings& bindings) const {
            std::size_t hash = 0;
            for (const auto& [view, sampler] : bindings) {
                hash = (hash * 31) ^ std::hash<const void*>{}(view);
                hash = (hash * 31) ^ std::hash<const void*>{}(sampler);
            }
            return hash;
        }
    };

    // Draws in a row with the same texture and material, sent as one GPU draw.
    struct Batch {
        TextureId texture = TextureId::None;
        Material material;
        ShaderKind kind = ShaderKind::Sprite;
        WGPURenderPipeline pipeline = nullptr;
        // The draw's texture, the material's, the shading's and the frame's lighting textures,
        // with their samplers; a sprite has only the first.
        TextureBindings bindings{};
        std::array<float, 4> texel{};
        // Its first vertex: in the frame's particle quads, after the other vertices, for
        // particles.
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        bool particles = false; // a draw of particles, which is never batched with others
    };

    // The post passes' textures: the source, glow and the color correction.
    static constexpr std::uint32_t kPostTextures = 3;
    // A post pass: its target and pipeline, the textures it reads (post.hlsl's three or
    // forward_post.hlsl's nine) and its uniforms' offset.
    struct PostDraw {
        WGPUTextureView target = nullptr;
        WGPURenderPipeline pipeline = nullptr;
        std::vector<WGPUTextureView> textures;
        std::uint32_t uniforms = 0;
    };
    // What a clustered frame draws with: the world's texture of half floats, and auto exposure's
    // luminance textures and measured brightness, made with the first frame that uses it: whether
    // it holds one yet, and the version it was measured for. Glow's and depth of field's textures
    // are the frame graph's.
    struct ForwardTargets {
        GpuTexture world;
        std::vector<GpuTexture> luminance;
        GpuTexture brightness;
        bool measured = false;
        std::uint64_t version = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    // What a frame that post-processes draws its meshes into; glow's textures are the frame
    // graph's (post_draws_for).
    struct PostTargets {
        GpuTexture world;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };

    // A mesh draw's textures and samplers, in mesh.hlsl's order, then the shadow atlases, the
    // radiance, the SSAO and the SSR.
    using MeshBindings = std::array<std::pair<WGPUTextureView, WGPUSampler>, kMeshTextures + 5>;
    // They share texture_groups_ with batches: a mesh's key binds a cube texture past every slot a
    // material batch's binds.
    static_assert(kMeshTextures + 2 >= kMaterialSamplers);
    static_assert(kMeshTextures + 5 <= kMeshSamplerBinding);

    // A cube texture of the radiance's format: a view of every level, which meshes and the
    // filter sample, a view of each level alone, which each next level's mipmaps are drawn from,
    // and a view of each face of each level to draw into (level * kCubeFaces + face). A
    // reflection atlas has no level views, and its faces are each cube's (level * its layers +
    // cube * kCubeFaces + face).
    struct CubeTexture {
        WGPUTexture texture = nullptr;
        WGPUTextureView view = nullptr;
        std::vector<WGPUTextureView> levels;
        std::vector<WGPUTextureView> faces;
    };
    // The array the mesh pass reads SSAO, SSR and SDFGI from: its view, and each layer's to draw
    // into (count of them).
    struct ScreenArray {
        WGPUTexture texture = nullptr;
        WGPUTextureView view = nullptr;
        std::array<WGPUTextureView, kSdfgiScreenLayers> layers{};
        std::uint32_t count = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    // Where a capture's filter uniforms are, for each level and face: its mipmaps' (from the
    // second level), then its filters'.
    struct ProbeOffsets {
        std::vector<std::uint32_t> mipmaps;
        std::vector<std::uint32_t> filters;
    };
    // Where the radiance passes' uniforms are: the sky's for each face, then for each level and
    // face, the mipmap's and the filter's.
    struct RadianceOffsets {
        std::array<std::uint32_t, kCubeFaces> faces{};
        std::vector<std::uint32_t> mipmaps;
        std::vector<std::uint32_t> filters;
    };

    // A skin (create_skin): its rest vertices', weights' and blend shapes' buffers, and the
    // counts and shapes' turns its poses need.
    struct WebSkin {
        SkinWords words;
        std::array<WGPUBuffer, 3> buffers{};
        bool has_weights = false;
    };

    // A skin_mesh waiting for the next frame: the mesh it writes and the dispatch's uniforms.
    struct SkinJob {
        MeshId mesh = MeshId::None;
        SkinId skin = SkinId::None;
        SkinUniforms uniforms;
    };

    // A mesh's buffers; one without indices is given them in order. Once update_mesh moves its
    // vertices, previous holds them as the last frame with TAA that drew the mesh saw them,
    // until another such frame draws it.
    struct Mesh {
        WGPUBuffer vertices = nullptr;
        WGPUBuffer indices = nullptr;
        // Its own triangles' indices, then each LOD's.
        std::vector<IndexRange> ranges{}; // NOLINT(readability-redundant-member-init)
        std::size_t vertex_count = 0;
        Bounds bounds;
        WGPUBuffer previous = nullptr;
        bool moved = false;
        // Whether vertices and previous can be written by a compute shader, as
        // fill_particle_mesh makes them.
        bool storage = false;
        bool previous_storage = false;
        // Counts the times its vertices moved or its indices changed, which keys SDFGI's cells.
        std::uint64_t version = 0;
        // The bytes the index buffer holds, which update_mesh_indices fills while they fit.
        std::uint64_t index_capacity = 0;
    };

    // What a mesh draw binds, found when it is made: its mesh may be destroyed before end_frame.
    struct MeshBatch {
        WGPUBuffer vertices = nullptr;
        WGPUBuffer indices = nullptr;
        IndexRange range; // the triangles it draws: the mesh's own or a LOD's
        Bounds bounds;
        WGPURenderPipeline pipeline = nullptr;
        // The prepass's, for an opaque mesh in a frame with SSAO, SSR or TAA.
        WGPURenderPipeline normal_pipeline = nullptr;
        MeshBindings bindings{};
        // The subsurface pass's, for a mesh whose light scatters under its surface.
        WGPURenderPipeline subsurface_pipeline = nullptr;
        // Mesh blending's slots pass's, for a mesh that blends, and its slot in the frame's table
        // (0 for none), which prepare_cull gives it.
        WGPURenderPipeline blend_pipeline = nullptr;
        std::uint32_t blend_slot = 0;
        // Where its vertices were in the frame before, which TAA's prepass reads.
        WGPUBuffer previous_vertices = nullptr;
        std::uint64_t version = 0; // its mesh's when drawn
    };

    // Which pass a mesh pipeline draws: the meshes' own, or the prepass's normals, with or
    // without motion vectors, or the subsurface pass's light.
    enum class MeshPass : std::uint8_t { Color, Normal, Motion, Subsurface, MeshBlend };

    struct MeshPipeline {
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
        CullMode cull = CullMode::Back;
        bool blended = false;             // an Alpha material's, which writes no depth
        BlendMode blend = BlendMode::Mix; // when blended
        bool clustered = false;           // clustered, which reads the clusters
        ShaderId game = ShaderId::None;   // a game's spatial shader's fragment stages
        MeshPass pass = MeshPass::Color;  // the prepass's only with a game's shader
        WGPURenderPipeline pipeline = nullptr;
    };

    // A storage buffer the frame's data is written to, grown when it doesn't fit.
    struct StorageBuffer {
        WGPUBuffer buffer = nullptr;
        std::uint64_t capacity = 0;
    };

    // A target's volumetric fog: its clock and the froxel buffers its frames draw with. Frames
    // take turns to write the density into one of two (last the one the last frame wrote, which
    // the next reprojects; the blur writes into the other), then gather it into fog, which the
    // meshes and the sky read. size is the volume's and bytes each buffer's.
    struct FogFrames {
        FogClock clock;
        std::array<WGPUBuffer, 2> density{};
        WGPUBuffer scratch = nullptr;
        WGPUBuffer fog = nullptr;
        std::uint64_t bytes = 0;
        std::size_t last = 0;
        std::array<std::uint32_t, 3> size{};
    };

    // A target's SDFGI: the cascades' places and settings (state, whose cells and probes live in
    // buffers here rather than its vectors), and the buffers sdfgi.hlsl's passes keep between
    // frames, as layout lays them out, by SdfgiBuffer.
    struct SdfgiFrames {
        SdfgiState state;
        SdfgiLayout layout;
        std::array<WGPUBuffer, 5> buffers{};
    };
    // A frame's SDFGI work, planned with its uniforms: the target's, its steps with where each
    // dispatch's uniforms are, each voxelize step's draws (the draw, its uniforms, its groups),
    // and where the gather's uniforms are.
    struct SdfgiVoxelizeDraw {
        std::size_t draw = 0;
        std::uint32_t uniforms = 0;
        std::array<std::uint32_t, 2> groups{};
    };
    struct SdfgiWork {
        SdfgiFrames* frames = nullptr;
        std::vector<SdfgiStep> steps;
        std::vector<std::uint32_t> uniforms;                   // by step: a dispatch's
        std::vector<std::vector<SdfgiVoxelizeDraw>> voxelized; // by step: a voxelize step's
        std::uint32_t gather = 0;
        bool radiance = false; // the radiance cube the probes' rays take where they leave
    };

    // Where the frame's mesh uniforms are: the camera's, the scene's (and with SSR, the scene's
    // without it, for a target's first frame) and the shadows', each shadow pass's, then each
    // draw's instance and surface.
    // A target's frames for frame generation (frame_generation.hpp): the two buffers its passes
    // work in, laid out for its render and display sizes, and the motion vectors its prepass
    // draws when neither TAA nor FSR 2 draws them. frames counts the frames drawn since it
    // began, generated_from the frame the last generated frame was made from; the last frame drew
    // its prepass (prepared_now, then prepared) or was still, seen from camera and turned by
    // still_reprojection; fresh buffers hold no history.
    struct GenerationFrames {
        FrameGenerationLayout layout;
        WGPUBuffer words = nullptr;
        WGPUBuffer atoms = nullptr;
        GpuTexture velocity;
        std::array<std::uint32_t, 2> velocity_size{};
        std::uint64_t frames = 0;
        std::uint64_t generated_from = 0;
        bool fresh = true;
        bool prepared_now = false;
        bool prepared = false;
        FrameGenerationCamera camera;
        std::array<Float4, 4> still_reprojection{};
        Mat4 view_projection{};
        bool primed = false;
    };

    // A target's frames for motion blur: the camera of the last (without a jitter), for the sky's
    // move, and the motion vectors its prepass draws when nothing else (TAA, FSR 2, frame
    // generation) draws them.
    struct MotionBlurFrames {
        GpuTexture velocity;
        std::array<std::uint32_t, 2> velocity_size{};
        Mat4 view_projection{};
        bool primed = false;
    };

    struct MeshUniforms {
        std::uint32_t camera = 0;
        std::uint32_t scene = 0;
        std::uint32_t unreflected = 0;
        std::uint32_t shadows = 0;
        // With volumetric fog, the target's and the uniforms of its passes and of its sky.
        FogFrames* fog_frames = nullptr;
        std::array<std::uint32_t, 4> fog{};
        std::uint32_t fog_sky = 0;
        std::vector<std::uint32_t> passes;
        std::vector<std::pair<std::uint32_t, std::uint32_t>> draws;
        // Each draw's spatial shader uniforms, for those with a game's shader, and in each
        // shadow pass (a draw count a pass), for those whose shader draws its shadows.
        std::vector<std::uint32_t> games;
        std::vector<std::uint32_t> shadow_games;
        // The draws in the camera's order (mesh_draw_order), its runs of instances of one draw,
        // each run's InstanceBase and mesh_cull.hlsl's two passes' uniforms.
        std::vector<std::size_t> order;
        std::vector<CullRun> runs;
        std::vector<std::uint32_t> bases;
        std::array<std::uint32_t, 2> cull{};
        // Mesh blending: each draw's surface and slot uniforms for its slots pass, then the
        // blend pass's uniforms and table, in a frame with a draw that blends.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> blend_draws;
        std::optional<std::array<std::uint32_t, 2>> mesh_blend;
    };

    // A shadow atlas: a depth texture the shadow passes draw into and the mesh pass samples.
    struct ShadowAtlasTexture {
        GpuTexture gpu;
        std::uint32_t size = 0;
    };

    // A target's frame before, which SSR reflects, at SSR's size, and the camera it was seen
    // from; primed once it holds a frame.
    struct SsrHistory {
        GpuTexture texture;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        SsrCamera camera;
        bool primed = false;
    };

    // A target's frames before for TAA, at the frame's size: how many it drew with TAA, which
    // picks the next jitter, the last one's camera without its jitter, and two results and two
    // motion vector textures that frames take turns to draw into, last the pair the last frame
    // drew.
    struct TaaHistory {
        std::uint64_t frames = 0;
        Mat4 view_projection{};
        std::array<GpuTexture, 2> color{};
        std::array<GpuTexture, 2> velocity{};
        std::size_t last = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool primed = false;
    };

    // A target's frames before for FSR 2: its clock, the last one's camera without its jitter, and
    // pairs of the accumulate pass's color, locks and luma history at the frame's size and the
    // dilate pass's motion vectors at the render size that frames take turns to draw into, last
    // the pair the last frame drew, made for sizes (the render size, then the frame's). With FSR 3
    // (fsr3) the pairs are the accumulate pass's color and lock at the frame's size and the luma,
    // the frames each pixel gathered and the last four lumas at the render size, and the frames
    // keep the last one's jitter.
    struct Fsr2Frames {
        Fsr2Clock clock;
        Mat4 view_projection{};
        std::array<GpuTexture, 2> color{};
        std::array<GpuTexture, 2> lock_status{};
        std::array<GpuTexture, 2> luma_history{};
        std::array<GpuTexture, 2> dilated_motion{};
        std::array<GpuTexture, 2> luma{};
        std::array<GpuTexture, 2> accumulation{};
        std::array<GpuTexture, 2> lumas{};
        std::array<float, 2> jitter{};
        std::size_t last = 0;
        std::array<std::uint32_t, 4> sizes{};
        bool fsr3 = false;
    };

    struct Pipeline {
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
        ShaderKind kind = ShaderKind::Sprite;
        BlendMode blend = BlendMode::Mix;
        ShaderId shader = ShaderId::None; // a game's, which takes the material shader's place
        WGPURenderPipeline pipeline = nullptr;
    };

    // A game's shader: the material shader's stages with the game's code in them. A spatial
    // shader's fragment is the compatibility renderer's, and it has the clustered renderer's and
    // the prepasses' too; its vertex stages, the motion prepass's and its shadow passes' stages
    // only where it runs them (a vertex(), or ALPHA_SCISSOR_THRESHOLD for the shadows), else the
    // mesh shader's draw.
    struct GameShader {
        ShaderType type = ShaderType::Canvas;
        WGPUShaderModule vertex = nullptr;
        WGPUShaderModule fragment = nullptr;
        WGPUShaderModule clustered = nullptr;
        WGPUShaderModule normal = nullptr;
        WGPUShaderModule motion = nullptr;
        WGPUShaderModule motion_vertex = nullptr;
        WGPUShaderModule shadow_vertex = nullptr;
        WGPUShaderModule shadow = nullptr;
        bool retired = false; // destroyed while a frame was being built; gone once it is sent
    };

    struct ParticleSystem {
        WGPUBuffer buffer = nullptr; // its particles, then its trails' copies
        std::uint32_t amount = 0;
        std::uint32_t trail = 1;
        // What its particles start in the next system of a chain, made when it is in one.
        WGPUBuffer emissions = nullptr;
    };

    struct ParticleSystem3D {
        WGPUBuffer buffer = nullptr; // its particles
        // Its slots' keys sorted by view depth, made when a pass is first drawn in that order.
        WGPUBuffer keys = nullptr;
        // Its particles' places and velocities while stages run, made with their first step.
        WGPUBuffer snapshot = nullptr;
        std::uint32_t amount = 0;
    };

    // A compute pass for the GPU to run ahead of the frame's draws, in the order called: steps
    // of a system, numbering what a sub-emitter takes, or a draw turning a system into quads;
    // steps of a 3D system, a step of its sort, or a draw pass's mesh placed at it.
    struct ParticleJob {
        ComputeKind kind = ComputeKind::Process;
        WGPUBuffer particles = nullptr;
        std::uint32_t amount = 0; // threads: particles, or a draw's quads
        std::uint32_t trail = 1;
        bool reset = false;         // clears every particle first
        std::uint32_t material = 0; // where its process material is in particle_words_
        std::uint32_t steps = 0;    // and its steps, from those already run
        std::uint32_t history = 0;  // how many of them were
        std::uint32_t step_count = 0;
        // The emissions a sub-emitter takes and those its particles make, in a chain; the
        // emissions an Emit job numbers are its target.
        WGPUBuffer source = nullptr;
        WGPUBuffer target = nullptr;
        std::uint32_t chain = 0; // kChainTakes and kChainEmits
        EmitUniforms emit{};
        DrawUniforms look{};   // for a draw; its first vertex is in the particle quads
        SortUniforms3D sort{}; // a sort's step, writing the keys in target
        MeshUniforms3D mesh{}; // a mesh, written to target from the keys in source
        // A step's stages, over the particles with the snapshot in source and keys in target.
        StagesUniforms3D stages{};
    };

    // A step's stages: the particles kept and keyed, the keys sorted, then the stages run.
    void queue_stage_jobs(const ParticleSystem3D& system, StagesUniforms3D stages) {
        const ParticleJob base{.kind = ComputeKind::Stages3D,
                               .particles = system.buffer,
                               .amount = system.amount,
                               .source = system.snapshot,
                               .target = system.keys};
        ParticleJob keep = base;
        keep.stages = stages;
        particle_jobs_.push_back(keep);
        SortUniforms3D sort{.amount = system.amount, .size = stages.size, .stage = 1};
        for (const auto& [j, k] : bitonic_steps(sort.size)) {
            sort.j = j;
            sort.k = k;
            particle_jobs_.push_back({.kind = ComputeKind::Sort3D,
                                      .particles = system.buffer,
                                      .target = system.keys,
                                      .sort = sort});
        }
        ParticleJob run = base;
        run.stages = stages;
        run.stages.stage = 1;
        particle_jobs_.push_back(run);
    }

    static std::size_t sampler_index(Filter filter, bool repeat) {
        return (static_cast<std::size_t>(filter) * 2) + (repeat ? 1 : 0);
    }

    // A texture's view and sampler; None is white. The texture must exist.
    std::pair<WGPUTextureView, WGPUSampler> binding(TextureId texture, bool repeat) const {
        const GpuTexture& gpu = texture == TextureId::None ? white_ : textures_.at(texture).gpu;
        return {gpu.view, samplers_.at(sampler_index(gpu.filter, repeat))};
    }

    // The checks every draw makes: its texture, its material and the frame's lights.
    Result<void> check_draw(TextureId texture, const Material& material) const {
        if (texture != TextureId::None) {
            if (!textures_.contains(texture)) {
                return unknown_texture(texture);
            }
            if (texture == frame_.target) {
                return target_in_use(texture);
            }
        }
        if (auto checked = check_material(
                material, frame_.target, [&](TextureId id) { return usable(id); },
                [&](ShaderId id) {
                    const auto found = game_shaders_.find(id);
                    return found != game_shaders_.end() && !found->second.retired &&
                           found->second.type == ShaderType::Canvas;
                });
            !checked) {
            return checked;
        }
        return check_lighting_textures(frame_.lighting, [&](TextureId id) { return usable(id); });
    }

    // A batch drawing with a texture and a material from a first vertex, with no vertices yet.
    Result<Batch> make_batch(TextureId texture, const Material& material, std::uint32_t first) {
        const ShaderKind kind = material.shader != ShaderId::None || uses_material_shader(material)
                                    ? ShaderKind::Material
                                    : ShaderKind::Sprite;
        auto pipeline = pipeline_for(frame_format_, kind, material.blend, material.shader);
        if (!pipeline) {
            return pipeline.error();
        }
        Batch batch{.texture = texture,
                    .material = material,
                    .kind = kind,
                    .pipeline = pipeline.value(),
                    .bindings = {},
                    .texel = {1.0F, 1.0F, 0.0F, 0.0F},
                    .first = first,
                    .count = 0};
        batch.bindings.at(0) = binding(texture, false);
        if (kind == ShaderKind::Material) {
            for (std::size_t slot = 1; slot < kMaterialTextureSlots; ++slot) {
                const MaterialTexture& bound = material.textures.at(slot - 1);
                batch.bindings.at(slot) = binding(bound.texture, bound.repeat);
            }
            batch.bindings.at(kMaterialTextureSlots) = binding(material.shading.normal_map, false);
            batch.bindings.at(kMaterialTextureSlots + 1) =
                binding(material.shading.specular_map, false);
            batch.bindings.at(kMaterialTextureSlots + 2) = binding(frame_.lighting.atlas, false);
            batch.bindings.at(kMaterialTextureSlots + 3) =
                binding(frame_.lighting.shadow_map, false);
        }
        if (texture != TextureId::None) {
            const TextureDesc& desc = textures_.at(texture).desc;
            batch.texel = {1.0F / static_cast<float>(desc.width),
                           1.0F / static_cast<float>(desc.height), 0.0F, 0.0F};
        }
        return batch;
    }

    // The vertices the frame draws so far, its particles' quads included.
    [[nodiscard]] std::size_t frame_vertex_count() const {
        return vertices_.size() + particle_vertices_;
    }

    // Where the device can wait for the GPU (Asyncify), errors are caught in error scopes, which
    // the next wait reports, so a call that reads back sees the errors the calls before it made.
    // Elsewhere they reach web/webgpu.js's listener, which reported_errors reads.
    void push_error_scopes() {
        for (const WGPUErrorFilter filter : kErrorFilters) {
            wgpuDevicePushErrorScope(device_, filter);
        }
    }

    // The errors caught since the scopes were pushed, logged, as one error, with new scopes
    // pushed.
    Result<void> scoped_errors() {
        std::string message;
        for (std::size_t i = 0; i < kErrorFilters.size(); ++i) {
            struct Popped {
                WGPUErrorType type = WGPUErrorType_Unknown;
                std::string message;
            } popped;
            WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
            callback.mode = WGPUCallbackMode_WaitAnyOnly;
            callback.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type,
                                   WGPUStringView text, void* userdata, void* /*unused*/) {
                auto* out = static_cast<Popped*>(userdata);
                out->type =
                    status == WGPUPopErrorScopeStatus_Success ? type : WGPUErrorType_Unknown;
                out->message = view_string(text);
            };
            callback.userdata1 = &popped;
            WGPUFutureWaitInfo wait = WGPU_FUTURE_WAIT_INFO_INIT;
            wait.future = wgpuDevicePopErrorScope(device_, callback);
            if (wgpuInstanceWaitAny(instance_, 1, &wait, UINT64_MAX) != WGPUWaitStatus_Success) {
                popped.message = "waiting for the device's errors failed";
            } else if (popped.type == WGPUErrorType_NoError) {
                continue;
            }
            log::error("WebGPU reported an error", {{"error", popped.message}});
            message += (message.empty() ? "" : "; ") + popped.message;
        }
        push_error_scopes();
        if (auto reported = reported_errors(); !reported) {
            return reported;
        }
        if (message.empty()) {
            return {};
        }
        return make_error(ErrorCode::PlatformFailure, "WebGPU reported: " + message);
    }

    // The errors the browser reported since the last call, logged, as one error.
    Result<void> reported_errors() {
        std::string message;
        while (char* error = slash_webgpu_take_error()) {
            const std::string text = take_string(error);
            log::error("WebGPU reported an error", {{"error", text}});
            message += (message.empty() ? "" : "; ") + text;
        }
        if (message.empty()) {
            return {};
        }
        return make_error(ErrorCode::PlatformFailure, "WebGPU reported: " + message);
    }

    WGPUBuffer create_buffer(WGPUBufferUsage usage, std::uint64_t size) {
        WGPUBufferDescriptor info = WGPU_BUFFER_DESCRIPTOR_INIT;
        info.usage = usage;
        info.size = std::max<std::uint64_t>(size, 4);
        return wgpuDeviceCreateBuffer(device_, &info);
    }

    static void destroy_buffer(WGPUBuffer buffer) {
        if (buffer != nullptr) {
            wgpuBufferDestroy(buffer);
            wgpuBufferRelease(buffer);
        }
    }

    void submit(WGPUCommandEncoder encoder) {
        WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(queue_, 1, &commands);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
    }

    // Maps a buffer the GPU wrote and copies out its first bytes, once the GPU is done with it.
    // Waiting needs a build whose code can wait for the browser (Asyncify), which games don't
    // need: they never read back.
    Result<void> map_and_read(WGPUBuffer buffer, std::span<std::byte> out) {
        if (!can_wait_) {
            return make_error(ErrorCode::PlatformFailure,
                              "reading back waits for the GPU, which this web build can't: it "
                              "needs Asyncify (-sASYNCIFY)");
        }
        struct Mapping {
            bool done = false;
            WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Error;
            std::string message;
        } mapping;
        WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_WaitAnyOnly;
        callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void* userdata,
                               void* /*unused*/) {
            auto* result = static_cast<Mapping*>(userdata);
            result->done = true;
            result->status = status;
            result->message = view_string(message);
        };
        callback.userdata1 = &mapping;
        WGPUFutureWaitInfo wait = WGPU_FUTURE_WAIT_INFO_INIT;
        wait.future = wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, out.size(), callback);
        const WGPUWaitStatus waited = wgpuInstanceWaitAny(instance_, 1, &wait, UINT64_MAX);
        if (auto errors = scoped_errors(); !errors) {
            return errors;
        }
        if (waited != WGPUWaitStatus_Success || !mapping.done ||
            mapping.status != WGPUMapAsyncStatus_Success) {
            return make_error(ErrorCode::PlatformFailure,
                              "waiting for the GPU failed" +
                                  (mapping.message.empty() ? "" : ": " + mapping.message));
        }
        const WGPUStatus read = wgpuBufferReadMappedRange(buffer, 0, out.data(), out.size());
        wgpuBufferUnmap(buffer);
        if (read != WGPUStatus_Success) {
            return make_error(ErrorCode::PlatformFailure, "reading the GPU's results failed");
        }
        return {};
    }

    void make_layouts() {
        const auto layout = [&](std::span<const WGPUBindGroupLayoutEntry> entries) {
            WGPUBindGroupLayoutDescriptor info = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
            info.entryCount = entries.size();
            info.entries = entries.data();
            return wgpuDeviceCreateBindGroupLayout(device_, &info);
        };
        empty_layout_ = layout({});
        const std::array vertex{
            uniform_entry(0, WGPUShaderStage_Vertex, sizeof(Mat4)),
            uniform_entry(1, WGPUShaderStage_Vertex, sizeof(VertexProgramUniforms))};
        vertex_uniforms_layout_ = layout(vertex);
        const std::array sprite{texture_entry(0), sampler_entry(kSamplerBinding)};
        sprite_textures_layout_ = layout(sprite);
        std::array<WGPUBindGroupLayoutEntry, kMaterialSamplers * 2> material{};
        for (std::uint32_t slot = 0; slot < kMaterialSamplers; ++slot) {
            material.at(slot) = texture_entry(slot);
            material.at(kMaterialSamplers + slot) = sampler_entry(kSamplerBinding + slot);
        }
        material_textures_layout_ = layout(material);
        const std::array fragment{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(ProgramUniforms)),
            uniform_entry(1, WGPUShaderStage_Fragment, sizeof(LightsUniforms))};
        fragment_uniforms_layout_ = layout(fragment);
        // The steps' words and a sub-emitter's source; the particles and what they start.
        const std::array process_inputs{storage_entry(0, true), storage_entry(1, true)};
        process_inputs_layout_ = layout(process_inputs);
        const std::array process_outputs{storage_entry(0, false), storage_entry(1, false)};
        process_outputs_layout_ = layout(process_outputs);
        const std::array draw_inputs{storage_entry(0, true)};
        draw_inputs_layout_ = layout(draw_inputs);
        const std::array draw_outputs{storage_entry(0, false)};
        draw_outputs_layout_ = layout(draw_outputs);
        // The emissions, and the sub-emitter whose first particle keeps its count.
        emit_outputs_layout_ = layout(process_outputs);
        // A 3D draw pass's source vertices' words, the particles and their keys. The 3D
        // process and sort passes bind as the 2D draw does: what they read, what they write.
        const std::array mesh_3d_inputs{storage_entry(0, true), storage_entry(1, true),
                                        storage_entry(2, true)};
        mesh_3d_inputs_layout_ = layout(mesh_3d_inputs);
        // The stages' particles, their snapshot and their keys.
        const std::array stages_outputs{storage_entry(0, false), storage_entry(1, false),
                                        storage_entry(2, false)};
        stages_outputs_layout_ = layout(stages_outputs);
        const std::array compute{uniform_entry(0, WGPUShaderStage_Compute, kComputeUniformBytes)};
        compute_uniforms_layout_ = layout(compute);
        const std::array mesh_vertex{
            uniform_entry(0, WGPUShaderStage_Vertex, sizeof(MeshCameraUniforms)),
            uniform_entry(1, WGPUShaderStage_Vertex, sizeof(MeshInstanceUniforms))};
        mesh_vertex_layout_ = layout(mesh_vertex);
        const std::array mesh_game_vertex{
            mesh_vertex[0], mesh_vertex[1],
            uniform_entry(2, WGPUShaderStage_Vertex, sizeof(SpatialUniforms))};
        mesh_game_vertex_layout_ = layout(mesh_game_vertex);
        constexpr std::uint32_t kMeshSlots = kMeshTextures + 5;
        std::array<WGPUBindGroupLayoutEntry, kMeshSlots * 2> mesh_textures{};
        for (std::uint32_t slot = 0; slot < kMeshSlots; ++slot) {
            const bool atlas = slot == kMeshTextures || slot == kMeshTextures + 1;
            mesh_textures.at(slot) = atlas ? depth_entry(slot) : texture_entry(slot);
            mesh_textures.at(kMeshSlots + slot) = atlas
                                                      ? comparison_entry(kMeshSamplerBinding + slot)
                                                      : sampler_entry(kMeshSamplerBinding + slot);
        }
        mesh_textures.at(kMeshTextures + 2) = cube_entry(kMeshTextures + 2);
        // The screen array of SSAO and SSR, and the reflection probes' cubes.
        mesh_textures.at(kMeshTextures + 3).texture.viewDimension =
            WGPUTextureViewDimension_2DArray;
        mesh_textures.at(kMeshTextures + 4).texture.viewDimension =
            WGPUTextureViewDimension_CubeArray;
        // A spatial shader's vertex() reads its texture params, the material's first slots.
        for (std::uint32_t slot = 0; slot < kSpatialShaderTextures; ++slot) {
            mesh_textures.at(slot).visibility |= WGPUShaderStage_Vertex;
            mesh_textures.at(kMeshSlots + slot).visibility |= WGPUShaderStage_Vertex;
        }
        mesh_textures_layout_ = layout(mesh_textures);
        // A spatial shader's shadow passes read its texture params alone, in both stages.
        std::array<WGPUBindGroupLayoutEntry, kSpatialShaderTextures * 2> game_shadow_textures{};
        for (std::uint32_t slot = 0; slot < kSpatialShaderTextures; ++slot) {
            game_shadow_textures.at(slot) = mesh_textures.at(slot);
            game_shadow_textures.at(kSpatialShaderTextures + slot) =
                mesh_textures.at(kMeshSlots + slot);
        }
        game_shadow_textures_layout_ = layout(game_shadow_textures);
        const std::array mesh_fragment{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(MeshSurfaceUniforms)),
            uniform_entry(1, WGPUShaderStage_Fragment, sizeof(MeshSceneUniforms)),
            uniform_entry(2, WGPUShaderStage_Fragment, sizeof(MeshShadowUniforms))};
        mesh_fragment_layout_ = layout(mesh_fragment);
        const std::array mesh_game_fragment{
            mesh_fragment[0], mesh_fragment[1], mesh_fragment[2],
            uniform_entry(3, WGPUShaderStage_Fragment, sizeof(SpatialUniforms))};
        mesh_game_fragment_layout_ = layout(mesh_game_fragment);
        // Mesh blending's slots pass: the prepass's uniforms and the draw's slot.
        const std::array mesh_blend_id_fragment{
            mesh_fragment[0], mesh_fragment[1], mesh_fragment[2],
            uniform_entry(3, WGPUShaderStage_Fragment, sizeof(MeshBlendIdUniforms))};
        mesh_blend_id_fragment_layout_ = layout(mesh_blend_id_fragment);
        // mesh_instanced.hlsl's draws' Instances and mesh_cull.hlsl's outputs, which it finds a
        // run's draws in view in.
        const std::array mesh_instances{storage_entry(6, true, WGPUShaderStage_Vertex),
                                        storage_entry(7, true, WGPUShaderStage_Vertex)};
        mesh_instances_layout_ = layout(mesh_instances);
        // The clustered renderer's clusters: the lights, then each tile's words, the reflection
        // probes, the decals, the decals' atlas and the fog, with the instances.
        const std::array mesh_clusters{storage_entry(0, true, WGPUShaderStage_Fragment),
                                       storage_entry(1, true, WGPUShaderStage_Fragment),
                                       storage_entry(2, true, WGPUShaderStage_Fragment),
                                       storage_entry(3, true, WGPUShaderStage_Fragment),
                                       storage_entry(4, true, WGPUShaderStage_Fragment),
                                       storage_entry(5, true, WGPUShaderStage_Fragment),
                                       mesh_instances[0],
                                       mesh_instances[1]};
        mesh_clusters_layout_ = layout(mesh_clusters);
        const std::array shadow_vertex{
            uniform_entry(0, WGPUShaderStage_Vertex, sizeof(MeshShadowPassUniforms)),
            uniform_entry(1, WGPUShaderStage_Vertex, sizeof(MeshInstanceUniforms))};
        shadow_vertex_layout_ = layout(shadow_vertex);
        const std::array shadow_fragment{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(MeshSurfaceUniforms))};
        shadow_fragment_layout_ = layout(shadow_fragment);
        const std::array shadow_game_vertex{
            shadow_vertex[0], shadow_vertex[1],
            uniform_entry(2, WGPUShaderStage_Vertex, sizeof(SpatialUniforms))};
        shadow_game_vertex_layout_ = layout(shadow_game_vertex);
        const std::array shadow_game_fragment{
            shadow_fragment[0],
            uniform_entry(1, WGPUShaderStage_Fragment, sizeof(SpatialUniforms))};
        shadow_game_fragment_layout_ = layout(shadow_game_fragment);
        std::array<WGPUBindGroupLayoutEntry, kPostTextures * 2> post_textures{};
        for (std::uint32_t slot = 0; slot < kPostTextures; ++slot) {
            post_textures.at(slot) = texture_entry(slot);
            post_textures.at(kPostTextures + slot) = sampler_entry(kSamplerBinding + slot);
        }
        post_textures_layout_ = layout(post_textures);
        const std::array post_uniforms{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(PostUniforms))};
        post_uniforms_layout_ = layout(post_uniforms);
        // The clustered renderer's post passes bind thirteen textures, so their samplers come 16
        // after them. The brightness, luminance and depth textures are floats, which they load
        // unfiltered.
        std::array<WGPUBindGroupLayoutEntry, kForwardPostTextures * 2> forward_textures{};
        for (std::uint32_t slot = 0; slot < kForwardPostTextures; ++slot) {
            forward_textures.at(slot) = texture_entry(slot);
            if (slot == kBrightnessSlot || slot == kLuminanceSourceSlot || slot == kDepthSlot) {
                forward_textures.at(slot).texture.sampleType =
                    WGPUTextureSampleType_UnfilterableFloat;
            }
            forward_textures.at(kForwardPostTextures + slot) =
                sampler_entry(kMeshSamplerBinding + slot);
        }
        forward_textures_layout_ = layout(forward_textures);
        const std::array forward_uniforms{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(ForwardPostUniforms))};
        forward_uniforms_layout_ = layout(forward_uniforms);
        const std::array sky_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(SkyUniforms))};
        sky_uniforms_layout_ = layout(sky_entries);
        const std::array cube{cube_entry(0), sampler_entry(kSamplerBinding)};
        cube_texture_layout_ = layout(cube);
        // The SSAO passes load every texture: the depth buffer, its levels and the load counter
        // are floats, which WebGPU doesn't filter.
        std::array<WGPUBindGroupLayoutEntry, kSsaoSlots> ssao_textures{};
        for (std::uint32_t slot = 0; slot < kSsaoSlots; ++slot) {
            ssao_textures.at(slot) = texture_entry(slot);
            ssao_textures.at(slot).texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        }
        ssao_textures_layout_ = layout(ssao_textures);
        const std::array ssao_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(SsaoUniforms))};
        ssao_uniforms_layout_ = layout(ssao_entries);
        // So do the SSR passes: Hi-Z's levels and the filter's rows are floats too.
        std::array<WGPUBindGroupLayoutEntry, kSsrSlots> ssr_textures{};
        for (std::uint32_t slot = 0; slot < kSsrSlots; ++slot) {
            ssr_textures.at(slot) = texture_entry(slot);
            ssr_textures.at(slot).texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        }
        ssr_textures_layout_ = layout(ssr_textures);
        const std::array ssr_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(SsrUniforms))};
        ssr_uniforms_layout_ = layout(ssr_entries);
        // TAA's pass loads its five textures, as SSR's do.
        std::array<WGPUBindGroupLayoutEntry, kTaaSlots> taa_textures{};
        for (std::uint32_t slot = 0; slot < kTaaSlots; ++slot) {
            taa_textures.at(slot) = texture_entry(slot);
            taa_textures.at(slot).texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        }
        taa_textures_layout_ = layout(taa_textures);
        const std::array taa_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(TaaUniforms))};
        taa_uniforms_layout_ = layout(taa_entries);
        // Subsurface scattering's blur loads its three textures, as TAA's pass does.
        std::array<WGPUBindGroupLayoutEntry, 3> subsurface_textures{};
        for (std::uint32_t slot = 0; slot < subsurface_textures.size(); ++slot) {
            subsurface_textures.at(slot) = texture_entry(slot);
            subsurface_textures.at(slot).texture.sampleType =
                WGPUTextureSampleType_UnfilterableFloat;
        }
        subsurface_textures_layout_ = layout(subsurface_textures);
        const std::array subsurface_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(SubsurfaceUniforms))};
        subsurface_uniforms_layout_ = layout(subsurface_entries);
        // Mesh blending's pass loads its three textures as subsurface scattering's does
        // (subsurface_textures_layout_), with its uniforms and its table.
        const std::array mesh_blend_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(MeshBlendUniforms)),
            uniform_entry(1, WGPUShaderStage_Fragment, sizeof(MeshBlendRecords))};
        mesh_blend_uniforms_layout_ = layout(mesh_blend_entries);
        // A compositor effect loads the screen, the depth and the prepass's normals, and samples
        // its texture params with their samplers.
        std::array<WGPUBindGroupLayoutEntry,
                   cpu_compositor::kFirstParamBinding + (2 * kCompositorTextures)>
            compositor_textures{};
        for (std::uint32_t slot = 0; slot < cpu_compositor::kFirstParamBinding; ++slot) {
            compositor_textures.at(slot) = texture_entry(slot);
            compositor_textures.at(slot).texture.sampleType =
                WGPUTextureSampleType_UnfilterableFloat;
        }
        for (std::uint32_t param = 0; param < kCompositorTextures; ++param) {
            const std::uint32_t slot = cpu_compositor::kFirstParamBinding + param;
            compositor_textures.at(slot) = texture_entry(slot);
            compositor_textures.at(kCompositorTextures + slot) =
                sampler_entry(kSamplerBinding + slot);
        }
        compositor_textures_layout_ = layout(compositor_textures);
        const std::array compositor_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(CompositorUniforms))};
        compositor_uniforms_layout_ = layout(compositor_entries);
        const std::array filter{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(RadianceUniforms))};
        filter_uniforms_layout_ = layout(filter);
        // FSR 2's passes load their textures too; the depth clip pass reads the reconstructed
        // depths, which the reconstruct pass writes from the dilated depths and motion vectors.
        for (std::size_t pass = 0; pass < kFsr2Passes; ++pass) {
            std::array<WGPUBindGroupLayoutEntry, 8> textures{};
            const std::uint32_t count = fsr2_pass_code(static_cast<Fsr2Pass>(pass)).textures;
            for (std::uint32_t slot = 0; slot < count; ++slot) {
                textures.at(slot) = texture_entry(slot);
                textures.at(slot).texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
            }
            fsr2_textures_layouts_.at(pass) =
                layout(std::span<const WGPUBindGroupLayoutEntry>(textures.data(), count));
        }
        const std::array fsr2_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(Fsr2Uniforms))};
        fsr2_uniforms_layout_ = layout(fsr2_entries);
        const std::array fsr2_storage{storage_entry(0, true, WGPUShaderStage_Fragment)};
        fsr2_storage_layout_ = layout(fsr2_storage);
        std::array<WGPUBindGroupLayoutEntry, 2> fsr2_compute_textures{};
        for (std::uint32_t slot = 0; slot < fsr2_compute_textures.size(); ++slot) {
            fsr2_compute_textures.at(slot) = texture_entry(slot);
            fsr2_compute_textures.at(slot).visibility = WGPUShaderStage_Compute;
            fsr2_compute_textures.at(slot).texture.sampleType =
                WGPUTextureSampleType_UnfilterableFloat;
        }
        fsr2_compute_textures_layout_ = layout(fsr2_compute_textures);
        const std::array fsr2_compute_storage{storage_entry(0, false)};
        fsr2_compute_storage_layout_ = layout(fsr2_compute_storage);
        const std::array fsr2_compute_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(Fsr2Uniforms))};
        fsr2_compute_uniforms_layout_ = layout(fsr2_compute_entries);
        // FSR 3's, likewise, with its own uniforms; its reactivity pass reads the reconstructed
        // depths.
        for (std::size_t pass = 0; pass < kFsr3Passes; ++pass) {
            std::array<WGPUBindGroupLayoutEntry, 8> textures{};
            const std::uint32_t count = fsr3_pass_code(static_cast<Fsr3Pass>(pass)).textures;
            for (std::uint32_t slot = 0; slot < count; ++slot) {
                textures.at(slot) = texture_entry(slot);
                textures.at(slot).texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
            }
            fsr3_textures_layouts_.at(pass) =
                layout(std::span<const WGPUBindGroupLayoutEntry>(textures.data(), count));
        }
        const std::array fsr3_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(Fsr3Uniforms))};
        fsr3_uniforms_layout_ = layout(fsr3_entries);
        const std::array fsr3_compute_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(Fsr3Uniforms))};
        fsr3_compute_uniforms_layout_ = layout(fsr3_compute_entries);
        // Volumetric fog's passes: the shadow atlases, which they load, the radiance, the
        // VoxelGIs' atlas and their samplers; the lights, the clusters, the fog's items and the
        // source; the target; the fog's and the shadows' uniforms.
        std::array<WGPUBindGroupLayoutEntry, 10> fog_inputs{texture_entry(0),
                                                            texture_entry(1),
                                                            cube_entry(2),
                                                            texture_entry(3),
                                                            sampler_entry(kSamplerBinding + 2),
                                                            sampler_entry(kSamplerBinding + 3),
                                                            storage_entry(4, true),
                                                            storage_entry(5, true),
                                                            storage_entry(6, true),
                                                            storage_entry(7, true)};
        for (std::size_t slot = 0; slot < 6; ++slot) {
            fog_inputs.at(slot).visibility = WGPUShaderStage_Compute;
        }
        fog_inputs[0].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        fog_inputs[1].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        fog_textures_layout_ = layout(fog_inputs);
        const std::array fog_output{storage_entry(0, false)};
        fog_output_layout_ = layout(fog_output);
        const std::array fog_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(FogUniforms)),
            uniform_entry(1, WGPUShaderStage_Compute, sizeof(MeshShadowUniforms))};
        fog_uniforms_layout_ = layout(fog_entries);
        const std::array fog_sky_storage{storage_entry(0, true, WGPUShaderStage_Fragment)};
        fog_sky_storage_layout_ = layout(fog_sky_storage);
        const std::array fog_sky_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(FogSkyUniforms))};
        fog_sky_uniforms_layout_ = layout(fog_sky_entries);
        // Frame generation's passes: the frame or the depth, and the motion vectors; the words
        // and the atoms; the uniforms. Its draw pass reads the words.
        std::array<WGPUBindGroupLayoutEntry, 2> generation_textures{};
        for (std::uint32_t slot = 0; slot < generation_textures.size(); ++slot) {
            generation_textures.at(slot) = texture_entry(slot);
            generation_textures.at(slot).visibility = WGPUShaderStage_Compute;
            generation_textures.at(slot).texture.sampleType =
                WGPUTextureSampleType_UnfilterableFloat;
        }
        generation_textures_layout_ = layout(generation_textures);
        const std::array generation_storage{storage_entry(0, false), storage_entry(1, false)};
        generation_storage_layout_ = layout(generation_storage);
        const std::array generation_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(FrameGenerationUniforms))};
        generation_uniforms_layout_ = layout(generation_entries);
        const std::array generation_draw_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(std::array<std::uint32_t, 4>))};
        generation_draw_uniforms_layout_ = layout(generation_draw_entries);
        // SDFGI's passes: the radiance and the items; the cells, fields, probes, scratch and
        // history; the step.
        std::array sdfgi_inputs{cube_entry(0), storage_entry(1, true),
                                sampler_entry(kSamplerBinding)};
        for (WGPUBindGroupLayoutEntry& entry : sdfgi_inputs) {
            entry.visibility = WGPUShaderStage_Compute;
        }
        sdfgi_inputs_layout_ = layout(sdfgi_inputs);
        const std::array sdfgi_buffers{storage_entry(0, false), storage_entry(1, false),
                                       storage_entry(2, false), storage_entry(3, false),
                                       storage_entry(4, false)};
        sdfgi_buffers_layout_ = layout(sdfgi_buffers);
        const std::array sdfgi_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(SdfgiUniforms))};
        sdfgi_uniforms_layout_ = layout(sdfgi_entries);
        // Its voxelization: the albedo and emission textures, the draw's vertices and indices
        // and their samplers; the sums; the draw.
        std::array sdfgi_voxelize_inputs{texture_entry(0),
                                         texture_entry(1),
                                         storage_entry(2, true),
                                         storage_entry(3, true),
                                         sampler_entry(kSamplerBinding),
                                         sampler_entry(kSamplerBinding + 1)};
        for (WGPUBindGroupLayoutEntry& entry : sdfgi_voxelize_inputs) {
            entry.visibility = WGPUShaderStage_Compute;
        }
        sdfgi_voxelize_inputs_layout_ = layout(sdfgi_voxelize_inputs);
        const std::array sdfgi_sums{storage_entry(0, false)};
        sdfgi_sums_layout_ = layout(sdfgi_sums);
        const std::array sdfgi_voxelize_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(SdfgiVoxelizeUniforms))};
        sdfgi_voxelize_uniforms_layout_ = layout(sdfgi_voxelize_entries);
        // Its gather: the cells, fields, probes and items; the prepass's depth and normals,
        // loaded; the gather.
        const std::array sdfgi_gather_buffers{storage_entry(0, true, WGPUShaderStage_Fragment),
                                              storage_entry(1, true, WGPUShaderStage_Fragment),
                                              storage_entry(2, true, WGPUShaderStage_Fragment),
                                              storage_entry(3, true, WGPUShaderStage_Fragment)};
        sdfgi_gather_buffers_layout_ = layout(sdfgi_gather_buffers);
        std::array sdfgi_gather_textures{texture_entry(0), texture_entry(1)};
        for (WGPUBindGroupLayoutEntry& entry : sdfgi_gather_textures) {
            entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        }
        sdfgi_gather_textures_layout_ = layout(sdfgi_gather_textures);
        const std::array sdfgi_gather_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(SdfgiGatherUniforms))};
        sdfgi_gather_uniforms_layout_ = layout(sdfgi_gather_entries);
        // Skinning: the rest vertices, weights, shapes and poses; the mesh's vertices; the
        // counts.
        const std::array skin_inputs{storage_entry(0, true), storage_entry(1, true),
                                     storage_entry(2, true), storage_entry(3, true)};
        skin_inputs_layout_ = layout(skin_inputs);
        const std::array skin_output{storage_entry(0, false)};
        skin_output_layout_ = layout(skin_output);
        const std::array skin_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(SkinUniforms))};
        skin_uniforms_layout_ = layout(skin_entries);
        // Texture graphs: four inputs and an image; the output slot (skinning's layout); the
        // pass.
        const std::array graph_inputs{storage_entry(0, true), storage_entry(1, true),
                                      storage_entry(2, true), storage_entry(3, true),
                                      storage_entry(4, true)};
        graph_inputs_layout_ = layout(graph_inputs);
        const std::array graph_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(detail::GraphUniforms))};
        graph_uniforms_layout_ = layout(graph_entries);
        // Grains: skinning's four inputs and output; the solve.
        const std::array grains_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(detail::GrainsUniforms))};
        grains_uniforms_layout_ = layout(grains_entries);
        // Culling meshes: the draws' records; their indirect arguments (skinning's output
        // layout); the count.
        const std::array cull_inputs{storage_entry(0, true)};
        cull_inputs_layout_ = layout(cull_inputs);
        const std::array cull_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(CullUniforms))};
        cull_uniforms_layout_ = layout(cull_entries);

        const auto pipeline_layout = [&](std::initializer_list<WGPUBindGroupLayout> groups) {
            const std::vector<WGPUBindGroupLayout> list(groups);
            WGPUPipelineLayoutDescriptor info = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            info.bindGroupLayoutCount = list.size();
            info.bindGroupLayouts = list.data();
            return wgpuDeviceCreatePipelineLayout(device_, &info);
        };
        pipeline_layouts_.at(kSpriteLayout) =
            pipeline_layout({empty_layout_, vertex_uniforms_layout_, sprite_textures_layout_});
        pipeline_layouts_.at(kMaterialLayout) =
            pipeline_layout({empty_layout_, vertex_uniforms_layout_, material_textures_layout_,
                             fragment_uniforms_layout_});
        pipeline_layouts_.at(kProcessLayout) = pipeline_layout(
            {process_inputs_layout_, process_outputs_layout_, compute_uniforms_layout_});
        pipeline_layouts_.at(kDrawLayout) =
            pipeline_layout({draw_inputs_layout_, draw_outputs_layout_, compute_uniforms_layout_});
        pipeline_layouts_.at(kEmitLayout) =
            pipeline_layout({empty_layout_, emit_outputs_layout_, compute_uniforms_layout_});
        pipeline_layouts_.at(kMesh3DLayout) = pipeline_layout(
            {mesh_3d_inputs_layout_, draw_outputs_layout_, compute_uniforms_layout_});
        pipeline_layouts_.at(kStages3DLayout) =
            pipeline_layout({empty_layout_, stages_outputs_layout_, compute_uniforms_layout_});
        pipeline_layouts_.at(kMeshLayout) =
            pipeline_layout({mesh_instances_layout_, mesh_vertex_layout_, mesh_textures_layout_,
                             mesh_fragment_layout_});
        pipeline_layouts_.at(kMeshClusteredLayout) =
            pipeline_layout({mesh_clusters_layout_, mesh_vertex_layout_, mesh_textures_layout_,
                             mesh_fragment_layout_});
        pipeline_layouts_.at(kMeshGameLayout) =
            pipeline_layout({mesh_instances_layout_, mesh_game_vertex_layout_,
                             mesh_textures_layout_, mesh_game_fragment_layout_});
        pipeline_layouts_.at(kMeshClusteredGameLayout) =
            pipeline_layout({mesh_clusters_layout_, mesh_game_vertex_layout_, mesh_textures_layout_,
                             mesh_game_fragment_layout_});
        pipeline_layouts_.at(kShadowGameLayout) =
            pipeline_layout({empty_layout_, shadow_game_vertex_layout_,
                             game_shadow_textures_layout_, shadow_game_fragment_layout_});
        pipeline_layouts_.at(kShadowLayout) =
            pipeline_layout({empty_layout_, shadow_vertex_layout_, sprite_textures_layout_,
                             shadow_fragment_layout_});
        pipeline_layouts_.at(kPostLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, post_textures_layout_, post_uniforms_layout_});
        pipeline_layouts_.at(kForwardPostLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, forward_textures_layout_, forward_uniforms_layout_});
        pipeline_layouts_.at(kSkyLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, sprite_textures_layout_, sky_uniforms_layout_});
        pipeline_layouts_.at(kRadianceLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, cube_texture_layout_, filter_uniforms_layout_});
        pipeline_layouts_.at(kSsaoLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, ssao_textures_layout_, ssao_uniforms_layout_});
        pipeline_layouts_.at(kSsrLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, ssr_textures_layout_, ssr_uniforms_layout_});
        pipeline_layouts_.at(kTaaLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, taa_textures_layout_, taa_uniforms_layout_});
        pipeline_layouts_.at(kSubsurfaceLayout) =
            pipeline_layout({empty_layout_, empty_layout_, subsurface_textures_layout_,
                             subsurface_uniforms_layout_});
        pipeline_layouts_.at(kMeshBlendLayout) =
            pipeline_layout({empty_layout_, empty_layout_, subsurface_textures_layout_,
                             mesh_blend_uniforms_layout_});
        pipeline_layouts_.at(kMeshBlendIdLayout) =
            pipeline_layout({mesh_instances_layout_, mesh_vertex_layout_, mesh_textures_layout_,
                             mesh_blend_id_fragment_layout_});
        for (std::size_t pass = 0; pass < kFsr2Passes; ++pass) {
            pipeline_layouts_.at(kFsr2Layout + pass) = pipeline_layout(
                {static_cast<Fsr2Pass>(pass) == Fsr2Pass::DepthClip ? fsr2_storage_layout_
                                                                    : empty_layout_,
                 empty_layout_, fsr2_textures_layouts_.at(pass), fsr2_uniforms_layout_});
        }
        pipeline_layouts_.at(kFsr2ReconstructLayout) =
            pipeline_layout({fsr2_compute_textures_layout_, fsr2_compute_storage_layout_,
                             fsr2_compute_uniforms_layout_});
        for (std::size_t pass = 0; pass < kFsr3Passes; ++pass) {
            pipeline_layouts_.at(kFsr3Layout + pass) = pipeline_layout(
                {static_cast<Fsr3Pass>(pass) == Fsr3Pass::Reactivity ? fsr2_storage_layout_
                                                                     : empty_layout_,
                 empty_layout_, fsr3_textures_layouts_.at(pass), fsr3_uniforms_layout_});
        }
        pipeline_layouts_.at(kFsr3ReconstructLayout) =
            pipeline_layout({fsr2_compute_textures_layout_, fsr2_compute_storage_layout_,
                             fsr3_compute_uniforms_layout_});
        pipeline_layouts_.at(kFogLayout) =
            pipeline_layout({fog_textures_layout_, fog_output_layout_, fog_uniforms_layout_});
        pipeline_layouts_.at(kFogSkyLayout) = pipeline_layout(
            {fog_sky_storage_layout_, empty_layout_, empty_layout_, fog_sky_uniforms_layout_});
        pipeline_layouts_.at(kGenerationLayout) = pipeline_layout(
            {generation_textures_layout_, generation_storage_layout_, generation_uniforms_layout_});
        pipeline_layouts_.at(kGenerationDrawLayout) =
            pipeline_layout({fog_sky_storage_layout_, empty_layout_, empty_layout_,
                             generation_draw_uniforms_layout_});
        pipeline_layouts_.at(kSdfgiLayout) =
            pipeline_layout({sdfgi_inputs_layout_, sdfgi_buffers_layout_, sdfgi_uniforms_layout_});
        pipeline_layouts_.at(kSdfgiVoxelizeLayout) = pipeline_layout(
            {sdfgi_voxelize_inputs_layout_, sdfgi_sums_layout_, sdfgi_voxelize_uniforms_layout_});
        pipeline_layouts_.at(kSdfgiGatherLayout) =
            pipeline_layout({sdfgi_gather_buffers_layout_, empty_layout_,
                             sdfgi_gather_textures_layout_, sdfgi_gather_uniforms_layout_});
        pipeline_layouts_.at(kSkinLayout) =
            pipeline_layout({skin_inputs_layout_, skin_output_layout_, skin_uniforms_layout_});
        pipeline_layouts_.at(kCullLayout) =
            pipeline_layout({cull_inputs_layout_, skin_output_layout_, cull_uniforms_layout_});
        pipeline_layouts_.at(kGraphLayout) =
            pipeline_layout({graph_inputs_layout_, skin_output_layout_, graph_uniforms_layout_});
        pipeline_layouts_.at(kGrainsLayout) =
            pipeline_layout({skin_inputs_layout_, skin_output_layout_, grains_uniforms_layout_});
        pipeline_layouts_.at(kCompositorLayout) =
            pipeline_layout({empty_layout_, empty_layout_, compositor_textures_layout_,
                             compositor_uniforms_layout_});
    }

    WGPUShaderModule create_module(std::string_view wgsl) {
        WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
        source.code = text_view(wgsl);
        WGPUShaderModuleDescriptor info = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        info.nextInChain = &source.chain;
        return wgpuDeviceCreateShaderModule(device_, &info);
    }

    static void release_game_shader(const GameShader& shader) {
        for (WGPUShaderModule module :
             {shader.vertex, shader.fragment, shader.clustered, shader.normal, shader.motion,
              shader.motion_vertex, shader.shadow_vertex, shader.shadow}) {
            if (module != nullptr) {
                wgpuShaderModuleRelease(module);
            }
        }
    }

    // A shader module, made the first time it is needed.
    WGPUShaderModule module(std::size_t index, std::string_view wgsl) {
        WGPUShaderModule& slot = modules_.at(index);
        if (slot == nullptr) {
            slot = create_module(wgsl);
        }
        return slot;
    }

    // A compute shader's pipeline, made the first time it is needed.
    Result<WGPUComputePipeline> compute_pipeline(ComputeKind kind) {
        WGPUComputePipeline& slot = compute_pipelines_.at(static_cast<std::size_t>(kind));
        if (slot != nullptr) {
            return slot;
        }
        WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        switch (kind) {
        case ComputeKind::Process:
            info.layout = pipeline_layouts_.at(kProcessLayout);
            info.compute.module =
                module(kProcessModule, joined(shaders::kParticlesProcessComputeWgsl));
            break;
        case ComputeKind::Draw:
            info.layout = pipeline_layouts_.at(kDrawLayout);
            info.compute.module = module(kDrawModule, joined(shaders::kParticlesDrawComputeWgsl));
            break;
        case ComputeKind::Emit:
            info.layout = pipeline_layouts_.at(kEmitLayout);
            info.compute.module = module(kEmitModule, joined(shaders::kParticlesEmitComputeWgsl));
            break;
        case ComputeKind::Process3D:
            info.layout = pipeline_layouts_.at(kDrawLayout);
            info.compute.module =
                module(kProcess3DModule, joined(shaders::kParticlesProcess3DComputeWgsl));
            break;
        case ComputeKind::Sort3D:
            info.layout = pipeline_layouts_.at(kDrawLayout);
            info.compute.module =
                module(kSort3DModule, joined(shaders::kParticlesSort3DComputeWgsl));
            break;
        case ComputeKind::Mesh3D:
            info.layout = pipeline_layouts_.at(kMesh3DLayout);
            info.compute.module =
                module(kMesh3DModule, joined(shaders::kParticlesMesh3DComputeWgsl));
            break;
        case ComputeKind::Stages3D:
            info.layout = pipeline_layouts_.at(kStages3DLayout);
            info.compute.module =
                module(kStages3DModule, joined(shaders::kParticlesStages3DComputeWgsl));
            break;
        }
        info.compute.entryPoint = text_view("cs_main");
        slot = wgpuDeviceCreateComputePipeline(device_, &info);
        return slot;
    }

    // Where a process material's words are, packed after the others unless it is the one packed
    // last.
    std::uint32_t material_words(const ParticleProcess& process) {
        if (last_material_ && last_material_->first == process) {
            return last_material_->second;
        }
        const auto at = static_cast<std::uint32_t>(particle_words_.size());
        pack_particle_process(process, particle_words_);
        last_material_.emplace(process, at);
        return at;
    }

    // Where a 3D process material's words are, as material_words.
    std::uint32_t material_words_3d(const ParticleProcess3D& process) {
        if (last_material_3d_ && last_material_3d_->first == process) {
            return last_material_3d_->second;
        }
        const auto at = static_cast<std::uint32_t>(particle_words_.size());
        pack_particle_process_3d(process, particle_words_);
        last_material_3d_.emplace(process, at);
        return at;
    }

    static Error unknown_particles_3d() {
        return make_error(ErrorCode::NotFound, "no such 3D particle system");
    }

    // The buffers a process pass binds where it takes or writes no emissions, made once.
    void make_unbound_emissions() {
        for (WGPUBuffer* unbound : {&no_source_, &no_target_}) {
            if (*unbound == nullptr) {
                *unbound = create_buffer(WGPUBufferUsage_Storage, sizeof(Word));
            }
        }
    }

    // Queues a job, which runs at once outside a frame and with the frame inside one.
    Result<void> queue_particle_job(const ParticleJob& job) {
        particle_jobs_.push_back(job);
        return in_frame_ ? Result<void>{} : flush_particle_jobs();
    }

    // Sends the queued jobs to the GPU on their own, with nothing drawn.
    Result<void> flush_particle_jobs() {
        if (particle_jobs_.empty()) {
            return {};
        }
        uniforms_.clear();
        const std::vector<std::uint32_t> job_uniforms = particle_job_uniforms(0);
        upload_particle_words();
        upload_uniforms();
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        encode_particle_jobs(encoder, job_uniforms);
        submit(encoder);
        clear_particle_jobs();
        release_pending_buffers();
        return {};
    }

    // Adds each queued job's uniforms, returning where each is. Draws write their quads into the
    // vertex buffer from vertex base.
    std::vector<std::uint32_t> particle_job_uniforms(std::uint32_t base) {
        std::vector<std::uint32_t> at;
        at.reserve(particle_jobs_.size());
        for (const ParticleJob& job : particle_jobs_) {
            switch (job.kind) {
            case ComputeKind::Draw: {
                DrawUniforms uniforms = job.look;
                uniforms.counts[3] += base;
                at.push_back(uniforms_.add(uniforms));
                break;
            }
            case ComputeKind::Process:
                at.push_back(
                    uniforms_.add(ProcessUniforms{.amount = job.amount,
                                                  .material = job.material,
                                                  .steps = job.steps,
                                                  .step_count = job.step_count,
                                                  .reset = job.reset ? 1U : 0U,
                                                  .chain = job.chain,
                                                  .trail = job.trail,
                                                  .history = job.history,
                                                  .phase_step = particle_phase_step(job.amount)}));
                break;
            case ComputeKind::Emit:
                at.push_back(uniforms_.add(job.emit));
                break;
            case ComputeKind::Process3D:
                at.push_back(uniforms_.add(
                    ProcessUniforms3D{.amount = job.amount,
                                      .material = job.material,
                                      .steps = job.steps,
                                      .step_count = job.step_count,
                                      .reset = job.reset ? 1U : 0U,
                                      .phase_step = particle_phase_step(job.amount)}));
                break;
            case ComputeKind::Sort3D:
                at.push_back(uniforms_.add(job.sort));
                break;
            case ComputeKind::Mesh3D:
                at.push_back(uniforms_.add(job.mesh));
                break;
            case ComputeKind::Stages3D:
                at.push_back(uniforms_.add(job.stages));
                break;
            }
        }
        return at;
    }

    // Copies what the queued jobs read to the GPU.
    void upload_particle_words() {
        if (particle_jobs_.empty()) {
            return;
        }
        if (particle_words_.empty()) {
            particle_words_.push_back({}); // the process shader always reads a buffer
        }
        const std::uint64_t size = particle_words_.size() * sizeof(Word);
        if (size > particle_capacity_) {
            destroy_buffer(particle_data_);
            particle_capacity_ = std::max({size, particle_capacity_ * 2, kMinVertexBytes});
            particle_data_ = create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                           particle_capacity_);
        }
        wgpuQueueWriteBuffer(queue_, particle_data_, 0, particle_words_.data(),
                             particle_words_.size() * sizeof(Word));
    }

    // Copies the uniforms added so far to the GPU, growing the buffer, and the bind groups that
    // read it, when they don't fit.
    void upload_uniforms() {
        if (uniforms_.empty()) {
            return;
        }
        // The largest block a binding reads past its offset, so the last one fits too.
        const std::uint64_t size = uniforms_.bytes().size() + kLargestUniforms;
        if (size > uniform_capacity_) {
            release_uniform_groups();
            destroy_buffer(uniform_buffer_);
            uniform_capacity_ = std::max({size, uniform_capacity_ * 2, kMinVertexBytes});
            uniform_buffer_ =
                create_buffer(WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, uniform_capacity_);
            make_uniform_groups();
        }
        wgpuQueueWriteBuffer(queue_, uniform_buffer_, 0, uniforms_.bytes().data(),
                             uniforms_.bytes().size());
    }

    WGPUBindGroup bind_group(WGPUBindGroupLayout layout,
                             std::span<const WGPUBindGroupEntry> entries) {
        WGPUBindGroupDescriptor info = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        info.layout = layout;
        info.entryCount = entries.size();
        info.entries = entries.data();
        return wgpuDeviceCreateBindGroup(device_, &info);
    }

    static WGPUBindGroupEntry buffer_entry(std::uint32_t binding, WGPUBuffer buffer,
                                           std::uint64_t size = WGPU_WHOLE_SIZE) {
        WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
        entry.binding = binding;
        entry.buffer = buffer;
        entry.size = size;
        return entry;
    }

    // The groups that bind the uniform buffer at an offset each draw or pass picks.
    void make_uniform_groups() {
        const std::array vertex{buffer_entry(0, uniform_buffer_, sizeof(Mat4)),
                                buffer_entry(1, uniform_buffer_, sizeof(VertexProgramUniforms))};
        vertex_uniforms_group_ = bind_group(vertex_uniforms_layout_, vertex);
        const std::array fragment{buffer_entry(0, uniform_buffer_, sizeof(ProgramUniforms)),
                                  buffer_entry(1, uniform_buffer_, sizeof(LightsUniforms))};
        fragment_uniforms_group_ = bind_group(fragment_uniforms_layout_, fragment);
        const std::array compute{buffer_entry(0, uniform_buffer_, kComputeUniformBytes)};
        compute_uniforms_group_ = bind_group(compute_uniforms_layout_, compute);
        const std::array mesh_vertex{
            buffer_entry(0, uniform_buffer_, sizeof(MeshCameraUniforms)),
            buffer_entry(1, uniform_buffer_, sizeof(MeshInstanceUniforms))};
        mesh_vertex_group_ = bind_group(mesh_vertex_layout_, mesh_vertex);
        const std::array mesh_game_vertex{
            mesh_vertex[0], mesh_vertex[1],
            buffer_entry(2, uniform_buffer_, sizeof(SpatialUniforms))};
        mesh_game_vertex_group_ = bind_group(mesh_game_vertex_layout_, mesh_game_vertex);
        const std::array mesh_fragment{
            buffer_entry(0, uniform_buffer_, sizeof(MeshSurfaceUniforms)),
            buffer_entry(1, uniform_buffer_, sizeof(MeshSceneUniforms)),
            buffer_entry(2, uniform_buffer_, sizeof(MeshShadowUniforms))};
        mesh_fragment_group_ = bind_group(mesh_fragment_layout_, mesh_fragment);
        const std::array mesh_game_fragment{
            mesh_fragment[0], mesh_fragment[1], mesh_fragment[2],
            buffer_entry(3, uniform_buffer_, sizeof(SpatialUniforms))};
        mesh_game_fragment_group_ = bind_group(mesh_game_fragment_layout_, mesh_game_fragment);
        const std::array mesh_blend_id_fragment{
            mesh_fragment[0], mesh_fragment[1], mesh_fragment[2],
            buffer_entry(3, uniform_buffer_, sizeof(MeshBlendIdUniforms))};
        mesh_blend_id_fragment_group_ =
            bind_group(mesh_blend_id_fragment_layout_, mesh_blend_id_fragment);
        const std::array shadow_vertex{
            buffer_entry(0, uniform_buffer_, sizeof(MeshShadowPassUniforms)),
            buffer_entry(1, uniform_buffer_, sizeof(MeshInstanceUniforms))};
        shadow_vertex_group_ = bind_group(shadow_vertex_layout_, shadow_vertex);
        const std::array shadow_fragment{
            buffer_entry(0, uniform_buffer_, sizeof(MeshSurfaceUniforms))};
        shadow_fragment_group_ = bind_group(shadow_fragment_layout_, shadow_fragment);
        const std::array shadow_game_vertex{
            shadow_vertex[0], shadow_vertex[1],
            buffer_entry(2, uniform_buffer_, sizeof(SpatialUniforms))};
        shadow_game_vertex_group_ = bind_group(shadow_game_vertex_layout_, shadow_game_vertex);
        const std::array shadow_game_fragment{
            shadow_fragment[0], buffer_entry(1, uniform_buffer_, sizeof(SpatialUniforms))};
        shadow_game_fragment_group_ =
            bind_group(shadow_game_fragment_layout_, shadow_game_fragment);
        const std::array post{buffer_entry(0, uniform_buffer_, sizeof(PostUniforms))};
        post_uniforms_group_ = bind_group(post_uniforms_layout_, post);
        const std::array forward{buffer_entry(0, uniform_buffer_, sizeof(ForwardPostUniforms))};
        forward_uniforms_group_ = bind_group(forward_uniforms_layout_, forward);
        const std::array sky{buffer_entry(0, uniform_buffer_, sizeof(SkyUniforms))};
        sky_uniforms_group_ = bind_group(sky_uniforms_layout_, sky);
        const std::array filter{buffer_entry(0, uniform_buffer_, sizeof(RadianceUniforms))};
        filter_uniforms_group_ = bind_group(filter_uniforms_layout_, filter);
        const std::array ssao{buffer_entry(0, uniform_buffer_, sizeof(SsaoUniforms))};
        ssao_uniforms_group_ = bind_group(ssao_uniforms_layout_, ssao);
        const std::array ssr{buffer_entry(0, uniform_buffer_, sizeof(SsrUniforms))};
        ssr_uniforms_group_ = bind_group(ssr_uniforms_layout_, ssr);
        const std::array taa{buffer_entry(0, uniform_buffer_, sizeof(TaaUniforms))};
        taa_uniforms_group_ = bind_group(taa_uniforms_layout_, taa);
        const std::array subsurface{buffer_entry(0, uniform_buffer_, sizeof(SubsurfaceUniforms))};
        subsurface_uniforms_group_ = bind_group(subsurface_uniforms_layout_, subsurface);
        const std::array mesh_blend{buffer_entry(0, uniform_buffer_, sizeof(MeshBlendUniforms)),
                                    buffer_entry(1, uniform_buffer_, sizeof(MeshBlendRecords))};
        mesh_blend_uniforms_group_ = bind_group(mesh_blend_uniforms_layout_, mesh_blend);
        const std::array fsr2{buffer_entry(0, uniform_buffer_, sizeof(Fsr2Uniforms))};
        fsr2_uniforms_group_ = bind_group(fsr2_uniforms_layout_, fsr2);
        fsr2_compute_uniforms_group_ = bind_group(fsr2_compute_uniforms_layout_, fsr2);
        const std::array fsr3{buffer_entry(0, uniform_buffer_, sizeof(Fsr3Uniforms))};
        fsr3_uniforms_group_ = bind_group(fsr3_uniforms_layout_, fsr3);
        fsr3_compute_uniforms_group_ = bind_group(fsr3_compute_uniforms_layout_, fsr3);
        const std::array fog{buffer_entry(0, uniform_buffer_, sizeof(FogUniforms)),
                             buffer_entry(1, uniform_buffer_, sizeof(MeshShadowUniforms))};
        fog_uniforms_group_ = bind_group(fog_uniforms_layout_, fog);
        const std::array fog_sky{buffer_entry(0, uniform_buffer_, sizeof(FogSkyUniforms))};
        fog_sky_uniforms_group_ = bind_group(fog_sky_uniforms_layout_, fog_sky);
        const std::array generation{
            buffer_entry(0, uniform_buffer_, sizeof(FrameGenerationUniforms))};
        generation_uniforms_group_ = bind_group(generation_uniforms_layout_, generation);
        const std::array generation_draw{
            buffer_entry(0, uniform_buffer_, sizeof(std::array<std::uint32_t, 4>))};
        generation_draw_uniforms_group_ =
            bind_group(generation_draw_uniforms_layout_, generation_draw);
        const std::array sdfgi{buffer_entry(0, uniform_buffer_, sizeof(SdfgiUniforms))};
        sdfgi_uniforms_group_ = bind_group(sdfgi_uniforms_layout_, sdfgi);
        const std::array sdfgi_voxelize{
            buffer_entry(0, uniform_buffer_, sizeof(SdfgiVoxelizeUniforms))};
        sdfgi_voxelize_uniforms_group_ =
            bind_group(sdfgi_voxelize_uniforms_layout_, sdfgi_voxelize);
        const std::array sdfgi_gather{
            buffer_entry(0, uniform_buffer_, sizeof(SdfgiGatherUniforms))};
        sdfgi_gather_uniforms_group_ = bind_group(sdfgi_gather_uniforms_layout_, sdfgi_gather);
        const std::array skin{buffer_entry(0, uniform_buffer_, sizeof(SkinUniforms))};
        skin_uniforms_group_ = bind_group(skin_uniforms_layout_, skin);
        const std::array cull{buffer_entry(0, uniform_buffer_, sizeof(CullUniforms))};
        cull_uniforms_group_ = bind_group(cull_uniforms_layout_, cull);
        const std::array graph{buffer_entry(0, uniform_buffer_, sizeof(detail::GraphUniforms))};
        graph_uniforms_group_ = bind_group(graph_uniforms_layout_, graph);
        const std::array grains{buffer_entry(0, uniform_buffer_, sizeof(detail::GrainsUniforms))};
        grains_uniforms_group_ = bind_group(grains_uniforms_layout_, grains);
        const std::array compositor{buffer_entry(0, uniform_buffer_, sizeof(CompositorUniforms))};
        compositor_uniforms_group_ = bind_group(compositor_uniforms_layout_, compositor);
    }

    void release_uniform_groups() {
        for (WGPUBindGroup* group : {&vertex_uniforms_group_,
                                     &fragment_uniforms_group_,
                                     &compute_uniforms_group_,
                                     &mesh_vertex_group_,
                                     &mesh_fragment_group_,
                                     &mesh_game_fragment_group_,
                                     &mesh_game_vertex_group_,
                                     &shadow_game_vertex_group_,
                                     &shadow_game_fragment_group_,
                                     &shadow_vertex_group_,
                                     &shadow_fragment_group_,
                                     &post_uniforms_group_,
                                     &forward_uniforms_group_,
                                     &sky_uniforms_group_,
                                     &filter_uniforms_group_,
                                     &ssao_uniforms_group_,
                                     &ssr_uniforms_group_,
                                     &taa_uniforms_group_,
                                     &subsurface_uniforms_group_,
                                     &mesh_blend_id_fragment_group_,
                                     &mesh_blend_uniforms_group_,
                                     &fsr2_uniforms_group_,
                                     &fsr2_compute_uniforms_group_,
                                     &fsr3_uniforms_group_,
                                     &fsr3_compute_uniforms_group_,
                                     &fog_uniforms_group_,
                                     &fog_sky_uniforms_group_,
                                     &generation_uniforms_group_,
                                     &generation_draw_uniforms_group_,
                                     &sdfgi_uniforms_group_,
                                     &sdfgi_voxelize_uniforms_group_,
                                     &sdfgi_gather_uniforms_group_,
                                     &skin_uniforms_group_,
                                     &cull_uniforms_group_,
                                     &graph_uniforms_group_,
                                     &grains_uniforms_group_,
                                     &compositor_uniforms_group_}) {
            if (*group != nullptr) {
                wgpuBindGroupRelease(*group);
                *group = nullptr;
            }
        }
    }

    // Records the queued jobs as dispatches, in order, each with its uniforms at uniforms. They
    // share compute passes, since WebGPU makes each dispatch's writes visible to the next; a job
    // that binds nothing at group 0 takes a pass of its own, so no other job's group is left
    // there.
    void encode_particle_jobs(WGPUCommandEncoder encoder, std::span<const std::uint32_t> uniforms) {
        WGPUComputePassEncoder pass = nullptr;
        const auto end_pass = [&pass] {
            if (pass != nullptr) {
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                pass = nullptr;
            }
        };
        for (std::size_t i = 0; i < particle_jobs_.size(); ++i) {
            const ParticleJob& job = particle_jobs_[i];
            std::uint32_t groups = (job.amount + kParticleThreads - 1) / kParticleThreads;
            std::uint32_t rows = 1;
            WGPUBindGroup inputs = nullptr;
            WGPUBindGroup outputs = nullptr;
            switch (job.kind) {
            case ComputeKind::Draw: {
                const std::array in{buffer_entry(0, job.particles)};
                inputs = bind_group(draw_inputs_layout_, in);
                const std::array out{buffer_entry(0, vertex_buffer_)};
                outputs = bind_group(draw_outputs_layout_, out);
                break;
            }
            case ComputeKind::Process: {
                // Passes that take or write nothing for another system still bind a buffer
                // there.
                const std::array in{
                    buffer_entry(0, particle_data_),
                    buffer_entry(1, job.source != nullptr ? job.source : no_source_)};
                inputs = bind_group(process_inputs_layout_, in);
                const std::array out{
                    buffer_entry(0, job.particles),
                    buffer_entry(1, job.target != nullptr ? job.target : no_target_)};
                outputs = bind_group(process_outputs_layout_, out);
                break;
            }
            case ComputeKind::Emit: {
                const std::array out{buffer_entry(0, job.target), buffer_entry(1, job.particles)};
                outputs = bind_group(emit_outputs_layout_, out);
                groups = 1;
                break;
            }
            case ComputeKind::Process3D: {
                const std::array in{buffer_entry(0, particle_data_)};
                inputs = bind_group(draw_inputs_layout_, in);
                const std::array out{buffer_entry(0, job.particles)};
                outputs = bind_group(draw_outputs_layout_, out);
                break;
            }
            case ComputeKind::Sort3D: {
                const std::array in{buffer_entry(0, job.particles)};
                inputs = bind_group(draw_inputs_layout_, in);
                const std::array out{buffer_entry(0, job.target)};
                outputs = bind_group(draw_outputs_layout_, out);
                groups = (job.sort.size + kParticleThreads - 1) / kParticleThreads;
                break;
            }
            case ComputeKind::Mesh3D: {
                const std::array in{buffer_entry(0, particle_data_), buffer_entry(1, job.particles),
                                    buffer_entry(2, job.source)};
                inputs = bind_group(mesh_3d_inputs_layout_, in);
                const std::array out{buffer_entry(0, job.target)};
                outputs = bind_group(draw_outputs_layout_, out);
                const std::array<std::uint32_t, 2> grid =
                    mesh_groups(job.mesh.counts[0] * job.mesh.counts[1]);
                groups = grid[0];
                rows = grid[1];
                break;
            }
            case ComputeKind::Stages3D: {
                const std::array out{buffer_entry(0, job.particles), buffer_entry(1, job.source),
                                     buffer_entry(2, job.target)};
                outputs = bind_group(stages_outputs_layout_, out);
                const std::uint32_t threads = job.stages.stage == 0 ? job.stages.size : job.amount;
                groups = (threads + kParticleThreads - 1) / kParticleThreads;
                break;
            }
            }
            if (inputs == nullptr) {
                end_pass();
            }
            if (pass == nullptr) {
                pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
            }
            wgpuComputePassEncoderSetPipeline(
                pass, compute_pipelines_.at(static_cast<std::size_t>(job.kind)));
            if (inputs != nullptr) {
                wgpuComputePassEncoderSetBindGroup(pass, 0, inputs, 0, nullptr);
            }
            wgpuComputePassEncoderSetBindGroup(pass, 1, outputs, 0, nullptr);
            const std::uint32_t offset = uniforms[i];
            wgpuComputePassEncoderSetBindGroup(pass, 2, compute_uniforms_group_, 1, &offset);
            wgpuComputePassEncoderDispatchWorkgroups(pass, groups, rows, 1);
            if (inputs == nullptr) {
                end_pass();
            } else {
                wgpuBindGroupRelease(inputs);
            }
            wgpuBindGroupRelease(outputs);
        }
        end_pass();
    }

    void clear_particle_jobs() {
        particle_jobs_.clear();
        particle_words_.clear();
        last_material_.reset();
        last_material_3d_.reset();
    }

    void release_pending_buffers() {
        for (WGPUBuffer buffer : pending_buffers_) {
            destroy_buffer(buffer);
        }
        pending_buffers_.clear();
    }

    // The 2D pipeline for a target format, shader and blend mode, made the first time a frame
    // needs it; with a game's shader, its stages take the material shader's place.
    Result<WGPURenderPipeline> pipeline_for(WGPUTextureFormat format, ShaderKind kind,
                                            BlendMode blend, ShaderId shader = ShaderId::None) {
        for (const Pipeline& made : pipelines_) {
            if (made.format == format && made.kind == kind && made.blend == blend &&
                made.shader == shader) {
                return made.pipeline;
            }
        }
        const bool material = kind == ShaderKind::Material;
        WGPUShaderModule vertex_module =
            material ? module(kMaterialVertexModule, shaders::kMaterialVertexWgsl)
                     : module(kSpriteVertexModule, shaders::kSpriteVertexWgsl);
        WGPUShaderModule fragment_module =
            material ? module(kMaterialFragmentModule, shaders::kMaterialFragmentWgsl)
                     : module(kSpriteFragmentModule, shaders::kSpriteFragmentWgsl);
        if (shader != ShaderId::None) {
            const GameShader& game = game_shaders_.at(shader);
            vertex_module = game.vertex;
            fragment_module = game.fragment;
        }
        std::array<WGPUVertexAttribute, 3> attributes{};
        attributes[0] = {.nextInChain = nullptr,
                         .format = WGPUVertexFormat_Float32x2,
                         .offset = offsetof(Vertex2D, x),
                         .shaderLocation = 0};
        attributes[1] = {.nextInChain = nullptr,
                         .format = WGPUVertexFormat_Float32x2,
                         .offset = offsetof(Vertex2D, u),
                         .shaderLocation = 1};
        attributes[2] = {.nextInChain = nullptr,
                         .format = WGPUVertexFormat_Unorm8x4,
                         .offset = offsetof(Vertex2D, rgba),
                         .shaderLocation = 2};
        WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        buffer.stepMode = WGPUVertexStepMode_Vertex;
        buffer.arrayStride = sizeof(Vertex2D);
        buffer.attributeCount = attributes.size();
        buffer.attributes = attributes.data();

        const WGPUBlendState blending = blend_state(blend);
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        color.blend = &blending;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = fragment_module;
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;

        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(material ? kMaterialLayout : kSpriteLayout);
        info.vertex.module = vertex_module;
        info.vertex.entryPoint = text_view("vs_main");
        info.vertex.bufferCount = 1;
        info.vertex.buffers = &buffer;
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        pipelines_.push_back({.format = format,
                              .kind = kind,
                              .blend = blend,
                              .shader = shader,
                              .pipeline = pipeline});
        return pipeline;
    }

    // Vertex3D's fields as the mesh and shadow shaders' inputs.
    static std::array<WGPUVertexAttribute, 6> mesh_attributes() {
        const auto attribute = [](WGPUVertexFormat format, std::size_t offset,
                                  std::uint32_t location) {
            return WGPUVertexAttribute{.nextInChain = nullptr,
                                       .format = format,
                                       .offset = offset,
                                       .shaderLocation = location};
        };
        return {attribute(WGPUVertexFormat_Float32x3, offsetof(Vertex3D, position), 0),
                attribute(WGPUVertexFormat_Float32x3, offsetof(Vertex3D, normal), 1),
                attribute(WGPUVertexFormat_Float32x4, offsetof(Vertex3D, tangent), 2),
                attribute(WGPUVertexFormat_Float32x2, offsetof(Vertex3D, uv), 3),
                attribute(WGPUVertexFormat_Unorm8x4, offsetof(Vertex3D, rgba), 4),
                attribute(WGPUVertexFormat_Float32x2, offsetof(Vertex3D, uv2), 5)};
    }

    static WGPUCullMode gpu_cull(CullMode cull) {
        switch (cull) {
        case CullMode::Back:
            return WGPUCullMode_Back;
        case CullMode::Front:
            return WGPUCullMode_Front;
        case CullMode::Disabled:
            break;
        }
        return WGPUCullMode_None;
    }

    // The frame's shadow plan and the atlases it draws into, made at the frame's first mesh draw.
    void prepare_shadows(const Scene3D& scene) {
        if (shadow_plan_) {
            return;
        }
        if (shadow_sampler_ == nullptr) {
            // Each tap compares four texels and blends the results, as a shadow sampler does.
            WGPUSamplerDescriptor info = WGPU_SAMPLER_DESCRIPTOR_INIT;
            info.minFilter = WGPUFilterMode_Linear;
            info.magFilter = WGPUFilterMode_Linear;
            info.mipmapFilter = WGPUMipmapFilterMode_Nearest;
            info.addressModeU = WGPUAddressMode_ClampToEdge;
            info.addressModeV = WGPUAddressMode_ClampToEdge;
            info.addressModeW = WGPUAddressMode_ClampToEdge;
            info.compare = WGPUCompareFunction_GreaterEqual;
            shadow_sampler_ = wgpuDeviceCreateSampler(device_, &info);
            // WebGPU clears new textures, so this one is never read uninitialized.
            no_shadows_ = make_shadow_atlas(1);
        }
        ShadowPlan plan = plan_shadows(scene, kMaxShadowAtlas);
        const std::array<std::uint32_t, 2> sizes{plan.directional_size, plan.positional_size};
        for (std::size_t i = 0; i < 2; ++i) {
            ShadowAtlasTexture& atlas = shadow_atlases_.at(i);
            if (sizes.at(i) == 0 || atlas.size == sizes.at(i)) {
                continue;
            }
            if (atlas.gpu.texture != nullptr) {
                forget_texture_groups(atlas.gpu.view);
                pending_textures_.push_back(std::exchange(atlas.gpu, {}));
            }
            atlas = {.gpu = make_shadow_atlas(sizes.at(i)), .size = sizes.at(i)};
        }
        shadow_plan_ = std::move(plan);
    }

    GpuTexture make_shadow_atlas(std::uint32_t size) {
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        info.size = {.width = size, .height = size, .depthOrArrayLayers = 1};
        info.format = kDepthFormat;
        WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
        return {.texture = texture,
                .view = wgpuTextureCreateView(texture, nullptr),
                .filter = Filter::Linear};
    }

    // A cube texture of format, size texels across with levels levels: the radiance's, or with
    // cubes, a reflection atlas's array of that many cubes.
    CubeTexture make_cube(std::uint32_t size, std::uint32_t levels,
                          WGPUTextureFormat format = kRadianceFormat, std::uint32_t cubes = 0) {
        const std::uint32_t layers = kCubeFaces * std::max(cubes, 1U);
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        info.size = {.width = size, .height = size, .depthOrArrayLayers = layers};
        info.format = format;
        info.mipLevelCount = levels;
        CubeTexture cube;
        cube.texture = wgpuDeviceCreateTexture(device_, &info);
        const auto view = [&](WGPUTextureViewDimension dimension, std::uint32_t level,
                              std::uint32_t level_count, std::uint32_t layer,
                              std::uint32_t layer_count) {
            WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
            descriptor.dimension = dimension;
            descriptor.baseMipLevel = level;
            descriptor.mipLevelCount = level_count;
            descriptor.baseArrayLayer = layer;
            descriptor.arrayLayerCount = layer_count;
            return wgpuTextureCreateView(cube.texture, &descriptor);
        };
        cube.view =
            view(cubes > 0 ? WGPUTextureViewDimension_CubeArray : WGPUTextureViewDimension_Cube, 0,
                 levels, 0, layers);
        for (std::uint32_t level = 0; level < levels; ++level) {
            if (cubes == 0) {
                cube.levels.push_back(view(WGPUTextureViewDimension_Cube, level, 1, 0, kCubeFaces));
            }
            for (std::uint32_t layer = 0; layer < layers; ++layer) {
                cube.faces.push_back(view(WGPUTextureViewDimension_2D, level, 1, layer, 1));
            }
        }
        return cube;
    }

    void destroy_cube(const CubeTexture& cube) {
        if (cube.texture == nullptr) {
            return;
        }
        forget_texture_groups(cube.view);
        wgpuTextureViewRelease(cube.view);
        for (WGPUTextureView view : cube.levels) {
            wgpuTextureViewRelease(view);
        }
        for (WGPUTextureView view : cube.faces) {
            wgpuTextureViewRelease(view);
        }
        wgpuTextureDestroy(cube.texture);
        wgpuTextureRelease(cube.texture);
    }

    // The pipelines that draw into the radiance's cubes: one triangle over the target, the sky's
    // (0) or the filter's (1), made the first time a frame needs them.
    WGPURenderPipeline radiance_pipeline(std::size_t index) {
        WGPURenderPipeline& made = radiance_pipelines_.at(index);
        if (made == nullptr) {
            made = cube_pipeline(index == 0, kRadianceFormat);
        }
        return made;
    }

    // The filter's pipeline into a reflection probe's half floats, made the first time a capture
    // needs it.
    WGPURenderPipeline probe_pipeline() {
        if (probe_pipeline_ == nullptr) {
            probe_pipeline_ = cube_pipeline(false, kHdrFormat);
        }
        return probe_pipeline_;
    }

    WGPURenderPipeline cube_pipeline(bool sky, WGPUTextureFormat format) {
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = sky ? module(kSkyFragmentModule, joined(shaders::kSkyFragmentWgsl))
                              : module(kRadianceFragmentModule, shaders::kRadianceFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(sky ? kSkyLayout : kRadianceLayout);
        info.vertex.module = sky ? module(kSkyVertexModule, joined(shaders::kSkyVertexWgsl))
                                 : module(kRadianceVertexModule, shaders::kRadianceVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        return wgpuDeviceCreateRenderPipeline(device_, &info);
    }

    // What the frame's meshes take the radiance from, made at its first mesh draw: the sampler
    // and a black cube for meshes with none, and for a scene with radiance, its cubes, drawn
    // again at end_frame when what they are drawn from changed.
    void prepare_radiance(const Scene3D& scene) {
        if (radiance_prepared_) {
            return;
        }
        radiance_prepared_ = true;
        prepare_cube_sampler();
        if (!radiance_used(scene)) {
            return;
        }
        const std::uint32_t size = scene.radiance.size;
        if (radiance_.size != size) {
            for (CubeTexture* cube : {&radiance_.raw, &radiance_.filtered}) {
                if (cube->texture != nullptr) {
                    forget_texture_groups(cube->view);
                    pending_cubes_.push_back(std::exchange(*cube, {}));
                }
            }
            radiance_.raw = make_cube(size, radiance_levels(size));
            radiance_.filtered = make_cube(size, radiance_levels(size));
            radiance_.size = size;
            radiance_.key.reset();
        }
        const RadianceKey key = radiance_key(scene);
        radiance_draws_ = !radiance_.key || !(*radiance_.key == key);
        radiance_.key = key;
    }

    // The sampler cubes are read through, and what meshes bind with no radiance, probes or SSAO
    // and SSR: made once.
    void prepare_cube_sampler() {
        if (radiance_sampler_ != nullptr) {
            return;
        }
        WGPUSamplerDescriptor info = WGPU_SAMPLER_DESCRIPTOR_INIT;
        info.minFilter = WGPUFilterMode_Linear;
        info.magFilter = WGPUFilterMode_Linear;
        info.mipmapFilter = WGPUMipmapFilterMode_Linear;
        info.addressModeU = WGPUAddressMode_ClampToEdge;
        info.addressModeV = WGPUAddressMode_ClampToEdge;
        info.addressModeW = WGPUAddressMode_ClampToEdge;
        radiance_sampler_ = wgpuDeviceCreateSampler(device_, &info);
        // WebGPU clears new textures, so these are never read uninitialized.
        no_radiance_ = make_cube(1, 1);
        no_probes_ = make_cube(1, 1, kHdrFormat, 1);
        no_screen_ = make_screen(1, 1, kScreenLayers);
    }

    // The array of count layers the mesh pass reads SSAO (layer 0), SSR (layer 1) and SDFGI's
    // ambient light and reflections (5 and 6) from, which their last passes draw into, at width x
    // height.
    ScreenArray make_screen(std::uint32_t width, std::uint32_t height, std::uint32_t count) {
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        info.size = {.width = width, .height = height, .depthOrArrayLayers = count};
        info.format = kHdrFormat;
        ScreenArray screen{.texture = wgpuDeviceCreateTexture(device_, &info),
                           .view = nullptr,
                           .layers = {},
                           .count = count,
                           .width = width,
                           .height = height};
        WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        descriptor.dimension = WGPUTextureViewDimension_2DArray;
        descriptor.arrayLayerCount = count;
        screen.view = wgpuTextureCreateView(screen.texture, &descriptor);
        for (std::uint32_t layer = 0; layer < count; ++layer) {
            descriptor.dimension = WGPUTextureViewDimension_2D;
            descriptor.baseArrayLayer = layer;
            descriptor.arrayLayerCount = 1;
            screen.layers.at(layer) = wgpuTextureCreateView(screen.texture, &descriptor);
        }
        return screen;
    }

    void destroy_screen(ScreenArray& screen) {
        if (screen.texture == nullptr) {
            return;
        }
        forget_texture_groups(screen.view);
        wgpuTextureViewRelease(screen.view);
        for (WGPUTextureView layer : screen.layers) {
            if (layer != nullptr) {
                wgpuTextureViewRelease(layer);
            }
        }
        wgpuTextureDestroy(screen.texture);
        wgpuTextureRelease(screen.texture);
        screen = {};
    }

    // The frame's screen array of count layers, at its size, made at begin_frame (before
    // anything is recorded) in a frame with SSAO, SSR or SDFGI.
    void prepare_screen(std::uint32_t width, std::uint32_t height, std::uint32_t count) {
        if (screen_.texture != nullptr && screen_.width == width && screen_.height == height &&
            screen_.count == count) {
            return;
        }
        destroy_screen(screen_);
        screen_ = make_screen(width, height, count);
    }

    // A capture's frame: the world alone, linear, drawn into a face of the raw cube, whose
    // mipmaps and filtered levels go into the atlas's cube after the sixth face.
    Result<bool> begin_capture(const Frame& frame) {
        if (frame.target != TextureId::None) {
            return make_error(ErrorCode::InvalidArgument,
                              "a capture frame draws into its atlas; its target is None");
        }
        Frame captured = frame;
        Scene3D& scene = *captured.scene;
        scene.method = RenderMethod::ForwardPlus;
        scene.ssao.enabled = false;
        scene.ssr.enabled = false;
        scene.reflections.probes.clear();
        scene.post = {};
        captured.lighting = {};
        prepare_cube_sampler();
        const std::uint32_t size = textures_.at(scene.capture->atlas).desc.width;
        if (probe_raw_.texture == nullptr || probe_raw_size_ != size) {
            if (probe_raw_.texture != nullptr) {
                forget_texture_groups(probe_raw_.view);
                pending_cubes_.push_back(std::exchange(probe_raw_, {}));
            }
            probe_raw_ = make_cube(size, probe_levels(size), kHdrFormat);
            probe_raw_size_ = size;
        }
        start_frame(captured, nullptr, size, size, true);
        frame_format_ = kTextureFormat;
        return true;
    }

    // Adds a capture's filter uniforms: for each level past the first and face, its mipmap's,
    // then for each level and face, its filter's, linear.
    ProbeOffsets add_probe_uniforms(const ProbeCapture& capture) {
        ProbeOffsets at;
        const std::uint32_t size = probe_raw_size_;
        const std::uint32_t levels = probe_levels(size);
        for (std::uint32_t level = 1; level < levels; ++level) {
            auto mipmap = std::make_unique<RadianceUniforms>();
            mipmap->params[1] = 1.0F / static_cast<float>(std::max(size >> level, 1U));
            mipmap->options = {1.0F, 0.0F, 0.0F, 0.0F};
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                mipmap->params[0] = static_cast<float>(face);
                at.mipmaps.push_back(uniforms_.add(*mipmap));
            }
        }
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto filter = std::make_unique<RadianceUniforms>(
                radiance_uniforms(size, levels, level, capture.ggx_samples));
            filter->options = {1.0F, 0.0F, 0.0F, 0.0F};
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                filter->params[0] = static_cast<float>(face);
                at.filters.push_back(uniforms_.add(*filter));
            }
        }
        return at;
    }

    // Records the raw cube's mipmaps, each texel the mean of four, then each level of each face
    // filtered from it into the capture's cube of its atlas.
    void encode_probe(WGPUCommandEncoder encoder, const ProbeCapture& capture,
                      const ProbeOffsets& at) {
        const std::uint32_t levels = probe_levels(probe_raw_size_);
        for (std::uint32_t level = 1; level < levels; ++level) {
            WGPUBindGroup source = pass_textures(
                cube_texture_layout_, probe_raw_.levels.at(level - 1), radiance_sampler_);
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                encode_cube_pass(encoder,
                                 probe_raw_.faces.at((std::size_t{level} * kCubeFaces) + face),
                                 probe_pipeline(), source, filter_uniforms_group_,
                                 at.mipmaps.at((std::size_t{level - 1} * kCubeFaces) + face));
            }
            wgpuBindGroupRelease(source);
        }
        const CubeTexture& atlas = atlases_.at(capture.atlas);
        const std::size_t layers = atlas.faces.size() / levels;
        WGPUBindGroup source =
            pass_textures(cube_texture_layout_, probe_raw_.view, radiance_sampler_);
        for (std::uint32_t level = 0; level < levels; ++level) {
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                const std::size_t layer = (std::size_t{capture.cube} * kCubeFaces) + face;
                encode_cube_pass(encoder, atlas.faces.at((level * layers) + layer),
                                 probe_pipeline(), source, filter_uniforms_group_,
                                 at.filters.at((std::size_t{level} * kCubeFaces) + face));
            }
        }
        wgpuBindGroupRelease(source);
    }

    // Adds the radiance passes' uniforms. The sky's matrix goes in turned, as transposed says.
    RadianceOffsets add_radiance_uniforms(const Scene3D& scene) {
        RadianceOffsets at;
        const std::uint32_t size = radiance_.size;
        const std::uint32_t levels = radiance_levels(size);
        for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
            SkyUniforms sky = radiance_face_uniforms(scene, face);
            sky.orientation = transposed(sky.orientation);
            at.faces.at(face) = uniforms_.add(sky);
        }
        for (std::uint32_t level = 0; level < levels; ++level) {
            auto mipmap = std::make_unique<RadianceUniforms>();
            mipmap->params[1] = 1.0F / static_cast<float>(std::max(size >> level, 1U));
            const auto filter = std::make_unique<RadianceUniforms>(
                radiance_uniforms(size, levels, level, scene.radiance.ggx_samples));
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                mipmap->params[0] = static_cast<float>(face);
                filter->params[0] = static_cast<float>(face);
                at.mipmaps.push_back(uniforms_.add(*mipmap));
                at.filters.push_back(uniforms_.add(*filter));
            }
        }
        return at;
    }

    // Records a pass drawing one triangle into a face of a cube with pipeline, its textures
    // bound by textures and its uniforms at offset in uniforms.
    static void encode_cube_pass(WGPUCommandEncoder encoder, WGPUTextureView target,
                                 WGPURenderPipeline pipeline, WGPUBindGroup textures,
                                 WGPUBindGroup uniforms, std::uint32_t offset) {
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = target;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0};
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 2, textures, 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(pass, 3, uniforms, 1, &offset);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

    // A texture and its sampler bound for a pass, as group 2 of layout.
    WGPUBindGroup pass_textures(WGPUBindGroupLayout layout, WGPUTextureView view,
                                WGPUSampler sampler) {
        std::array<WGPUBindGroupEntry, 2> entries{};
        entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
        entries[0].binding = 0;
        entries[0].textureView = view;
        entries[1] = WGPU_BIND_GROUP_ENTRY_INIT;
        entries[1].binding = kSamplerBinding;
        entries[1].sampler = sampler;
        return bind_group(layout, entries);
    }

    // Records the scene's radiance map: the sky into each face of the raw cube, its mipmaps, each
    // texel the mean of the four under it (WebGPU makes none itself), then each level of each face
    // filtered from it.
    void encode_radiance(WGPUCommandEncoder encoder, const Scene3D& scene,
                         const RadianceOffsets& at) {
        const std::uint32_t levels = radiance_levels(radiance_.size);
        const auto [view, sampler] = binding(radiance_texture(scene), true);
        WGPUBindGroup sky = pass_textures(sprite_textures_layout_, view, sampler);
        for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
            encode_cube_pass(encoder, radiance_.raw.faces.at(face), radiance_pipeline(0), sky,
                             sky_uniforms_group_, at.faces.at(face));
        }
        wgpuBindGroupRelease(sky);
        for (std::uint32_t level = 1; level < levels; ++level) {
            WGPUBindGroup source = pass_textures(
                cube_texture_layout_, radiance_.raw.levels.at(level - 1), radiance_sampler_);
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                const std::size_t i = (std::size_t{level} * kCubeFaces) + face;
                encode_cube_pass(encoder, radiance_.raw.faces.at(i), radiance_pipeline(1), source,
                                 filter_uniforms_group_, at.mipmaps.at(i));
            }
            wgpuBindGroupRelease(source);
        }
        WGPUBindGroup source =
            pass_textures(cube_texture_layout_, radiance_.raw.view, radiance_sampler_);
        for (std::uint32_t level = 0; level < levels; ++level) {
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                const std::size_t i = (std::size_t{level} * kCubeFaces) + face;
                encode_cube_pass(encoder, radiance_.filtered.faces.at(i), radiance_pipeline(1),
                                 source, filter_uniforms_group_, at.filters.at(i));
            }
        }
        wgpuBindGroupRelease(source);
    }

    // The shadow passes' pipeline for a cull mode: shaders/shadow.hlsl, depth only.
    WGPURenderPipeline shadow_pipeline(CullMode cull) {
        WGPURenderPipeline& made = shadow_pipelines_.at(static_cast<std::size_t>(cull));
        if (made != nullptr) {
            return made;
        }
        const std::array attributes = mesh_attributes();
        WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        buffer.stepMode = WGPUVertexStepMode_Vertex;
        buffer.arrayStride = sizeof(Vertex3D);
        buffer.attributeCount = attributes.size();
        buffer.attributes = attributes.data();
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kShadowFragmentModule, shaders::kShadowFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_True;
        depth.depthCompare = WGPUCompareFunction_Greater;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kShadowLayout);
        info.vertex.module = module(kShadowVertexModule, shaders::kShadowVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.vertex.bufferCount = 1;
        info.vertex.buffers = &buffer;
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.frontFace = WGPUFrontFace_CW;
        info.primitive.cullMode = gpu_cull(cull);
        info.depthStencil = &depth;
        info.fragment = &fragment;
        made = wgpuDeviceCreateRenderPipeline(device_, &info);
        return made;
    }

    // A shadow pass's albedo texture, bound as a sprite's is.
    WGPUBindGroup albedo_group(const std::pair<WGPUTextureView, WGPUSampler>& albedo) {
        TextureBindings key{};
        key[0] = albedo;
        if (const auto it = texture_groups_.find(key); it != texture_groups_.end()) {
            return it->second;
        }
        std::array<WGPUBindGroupEntry, 2> entries{WGPU_BIND_GROUP_ENTRY_INIT,
                                                  WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].binding = 0;
        entries[0].textureView = albedo.first;
        entries[1].binding = kSamplerBinding;
        entries[1].sampler = albedo.second;
        WGPUBindGroup group = bind_group(sprite_textures_layout_, entries);
        texture_groups_.emplace(key, group);
        return group;
    }

    // A game's spatial shader's shadow pipeline for a cull mode, made the first time a frame
    // needs it: its shadow.hlsl stages, depth only.
    WGPURenderPipeline game_shadow_pipeline(ShaderId shader, CullMode cull) {
        for (const GameShadowPipeline& made : game_shadow_pipelines_) {
            if (made.game == shader && made.cull == cull) {
                return made.pipeline;
            }
        }
        const GameShader& game = game_shaders_.at(shader);
        const std::array attributes = mesh_attributes();
        WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        buffer.stepMode = WGPUVertexStepMode_Vertex;
        buffer.arrayStride = sizeof(Vertex3D);
        buffer.attributeCount = attributes.size();
        buffer.attributes = attributes.data();
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = game.shadow;
        fragment.entryPoint = text_view("fs_main");
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_True;
        depth.depthCompare = WGPUCompareFunction_Greater;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kShadowGameLayout);
        info.vertex.module = game.shadow_vertex;
        info.vertex.entryPoint = text_view("vs_main");
        info.vertex.bufferCount = 1;
        info.vertex.buffers = &buffer;
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.frontFace = WGPUFrontFace_CW;
        info.primitive.cullMode = gpu_cull(cull);
        info.depthStencil = &depth;
        info.fragment = &fragment;
        WGPURenderPipeline made = wgpuDeviceCreateRenderPipeline(device_, &info);
        game_shadow_pipelines_.push_back({.game = shader, .cull = cull, .pipeline = made});
        return made;
    }

    // A spatial shader's texture params for its shadow passes, the material's first slots.
    WGPUBindGroup game_shadow_group(const MeshBindings& bindings) {
        TextureBindings key{};
        std::copy_n(bindings.begin(), kSpatialShaderTextures, key.begin());
        if (const auto it = game_shadow_groups_.find(key); it != game_shadow_groups_.end()) {
            return it->second;
        }
        std::array<WGPUBindGroupEntry, kSpatialShaderTextures * 2> entries{};
        for (std::uint32_t slot = 0; slot < kSpatialShaderTextures; ++slot) {
            WGPUBindGroupEntry& texture = entries.at(slot);
            texture = WGPU_BIND_GROUP_ENTRY_INIT;
            texture.binding = slot;
            texture.textureView = bindings.at(slot).first;
            WGPUBindGroupEntry& sampler = entries.at(kSpatialShaderTextures + slot);
            sampler = WGPU_BIND_GROUP_ENTRY_INIT;
            sampler.binding = kMeshSamplerBinding + slot;
            sampler.sampler = bindings.at(slot).second;
        }
        WGPUBindGroup group = bind_group(game_shadow_textures_layout_, entries);
        game_shadow_groups_.emplace(key, group);
        return group;
    }

    // Records the frame's shadow passes: each atlas in a pass of its own, each light's view drawn
    // into its rect.
    void encode_shadows(WGPUCommandEncoder encoder, const MeshUniforms& at) {
        const ShadowPlan& plan = *shadow_plan_;
        for (std::size_t atlas = 0; atlas < 2; ++atlas) {
            const bool positional = atlas == 1;
            if (std::ranges::none_of(plan.passes, [&](const ShadowPass& pass) {
                    return pass.positional == positional;
                })) {
                continue;
            }
            WGPURenderPassDepthStencilAttachment depth =
                WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view = shadow_atlases_.at(atlas).gpu.view;
            depth.depthLoadOp = WGPULoadOp_Clear;
            depth.depthStoreOp = WGPUStoreOp_Store;
            depth.depthClearValue = 0.0F;
            WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            descriptor.depthStencilAttachment = &depth;
            WGPURenderPassEncoder render = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            WGPURenderPipeline bound = nullptr;
            for (std::size_t p = 0; p < plan.passes.size(); ++p) {
                const ShadowPass& pass = plan.passes[p];
                if (pass.positional != positional) {
                    continue;
                }
                const auto x = static_cast<float>(pass.rect.x);
                const auto y = static_cast<float>(pass.rect.y);
                const auto w = static_cast<float>(pass.rect.width);
                const auto h = static_cast<float>(pass.rect.height);
                wgpuRenderPassEncoderSetViewport(render, x, y, w, h, 0.0F, 1.0F);
                wgpuRenderPassEncoderSetScissorRect(render, pass.rect.x, pass.rect.y,
                                                    pass.rect.width, pass.rect.height);
                for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                    const MeshDraw& draw = mesh_draws_[i];
                    const MeshBatch& batch = mesh_batches_[i];
                    if (!shadow_pass_draws(pass, draw, batch.bounds)) {
                        continue;
                    }
                    // A spatial shader that draws its shadows sees the draw from the light,
                    // with its texture params in both stages.
                    const std::uint32_t game = at.shadow_games.at((p * mesh_draws_.size()) + i);
                    WGPURenderPipeline pipeline =
                        game != 0
                            ? game_shadow_pipeline(draw.material.shader, shadow_cull(pass, draw))
                            : shadow_pipeline(shadow_cull(pass, draw));
                    if (pipeline != bound) {
                        wgpuRenderPassEncoderSetPipeline(render, pipeline);
                        bound = pipeline;
                    }
                    const std::array<std::uint32_t, 3> vertex_offsets{at.passes[p],
                                                                      at.draws[i].first, game};
                    wgpuRenderPassEncoderSetBindGroup(
                        render, 1, game != 0 ? shadow_game_vertex_group_ : shadow_vertex_group_,
                        game != 0 ? 3 : 2, vertex_offsets.data());
                    wgpuRenderPassEncoderSetBindGroup(render, 2,
                                                      game != 0 ? game_shadow_group(batch.bindings)
                                                                : albedo_group(batch.bindings[0]),
                                                      0, nullptr);
                    const std::array<std::uint32_t, 2> fragment_offsets{at.draws[i].second, game};
                    wgpuRenderPassEncoderSetBindGroup(
                        render, 3, game != 0 ? shadow_game_fragment_group_ : shadow_fragment_group_,
                        game != 0 ? 2 : 1, fragment_offsets.data());
                    wgpuRenderPassEncoderSetVertexBuffer(render, 0, batch.vertices, 0,
                                                         WGPU_WHOLE_SIZE);
                    wgpuRenderPassEncoderSetIndexBuffer(render, batch.indices,
                                                        WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
                    wgpuRenderPassEncoderDrawIndexed(render, batch.range.count, 1,
                                                     batch.range.first, 0, 0);
                }
            }
            wgpuRenderPassEncoderEnd(render);
            wgpuRenderPassEncoderRelease(render);
        }
    }

    // The pipeline drawing a material's meshes into a target format, made the first time a frame
    // needs it: it culls as the material says, and an Alpha material's blends and writes no depth.
    // A clustered one lights them with the clustered renderer's clusters.
    WGPURenderPipeline mesh_pipeline_for(WGPUTextureFormat format, const Material3D& material,
                                         bool clustered) {
        const bool blended = material.transparency == Transparency::Alpha;
        const BlendMode blend = blended ? material.blend : BlendMode::Mix;
        for (const MeshPipeline& made : mesh_pipelines_) {
            if (made.format == format && made.cull == material.cull && made.blended == blended &&
                made.blend == blend && made.clustered == clustered &&
                made.game == material.shader && made.pass == MeshPass::Color) {
                return made.pipeline;
            }
        }
        const std::array attributes = mesh_attributes();
        WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        buffer.stepMode = WGPUVertexStepMode_Vertex;
        buffer.arrayStride = sizeof(Vertex3D);
        buffer.attributeCount = attributes.size();
        buffer.attributes = attributes.data();

        const WGPUBlendState blending = blend_state(blend);
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        color.blend = blended ? &blending : nullptr;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module =
            clustered
                ? module(kMeshClusteredFragmentModule, joined(shaders::kMeshClusteredFragmentWgsl))
                : module(kMeshFragmentModule, joined(shaders::kMeshFragmentWgsl));
        const bool game = material.shader != ShaderId::None;
        if (game) {
            const GameShader& made = game_shaders_.at(material.shader);
            fragment.module = clustered ? made.clustered : made.fragment;
        }
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        // Reversed depth: nearer is greater.
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = blended ? WGPUOptionalBool_False : WGPUOptionalBool_True;
        depth.depthCompare = WGPUCompareFunction_Greater;

        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(
            clustered ? (game ? kMeshClusteredGameLayout : kMeshClusteredLayout)
                      : (game ? kMeshGameLayout : kMeshLayout));
        // The mesh shader's draws are instances of runs; a spatial shader's draw one at a time.
        info.vertex.module =
            game ? module(kMeshVertexModule, joined(shaders::kMeshVertexWgsl))
                 : module(kMeshInstancedVertexModule, joined(shaders::kMeshInstancedVertexWgsl));
        if (game && game_shaders_.at(material.shader).vertex != nullptr) {
            info.vertex.module = game_shaders_.at(material.shader).vertex;
        }
        info.vertex.entryPoint = text_view("vs_main");
        info.vertex.bufferCount = 1;
        info.vertex.buffers = &buffer;
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        // Front faces wind clockwise on the target, whose y goes down.
        info.primitive.frontFace = WGPUFrontFace_CW;
        info.primitive.cullMode = gpu_cull(material.cull);
        info.depthStencil = &depth;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        mesh_pipelines_.push_back({.format = format,
                                   .cull = material.cull,
                                   .blended = blended,
                                   .blend = blend,
                                   .clustered = clustered,
                                   .game = material.shader,
                                   .pipeline = pipeline});
        return pipeline;
    }

    // The depth buffer the frame's meshes draw over, made again when the target's size changes.
    void make_depth_target(std::uint32_t width, std::uint32_t height) {
        if (depth_.texture != nullptr && depth_width_ == width && depth_height_ == height) {
            return;
        }
        if (depth_.texture != nullptr) {
            pending_textures_.push_back(std::exchange(depth_, {}));
        }
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        // Depth of field loads it.
        info.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        info.size = {.width = width, .height = height, .depthOrArrayLayers = 1};
        info.format = kDepthFormat;
        WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
        depth_ = {.texture = texture,
                  .view = wgpuTextureCreateView(texture, nullptr),
                  .filter = Filter::Nearest};
        depth_width_ = width;
        depth_height_ = height;
    }

    // A mesh draw's textures and samplers, bound as a group made the first time it is needed.
    WGPUBindGroup mesh_texture_group(const MeshBindings& bindings) {
        TextureBindings key{};
        std::ranges::copy(bindings, key.begin());
        if (const auto it = texture_groups_.find(key); it != texture_groups_.end()) {
            return it->second;
        }
        constexpr std::uint32_t kMeshSlots = kMeshTextures + 5;
        std::array<WGPUBindGroupEntry, kMeshSlots * 2> entries{};
        for (std::uint32_t slot = 0; slot < kMeshSlots; ++slot) {
            WGPUBindGroupEntry& texture = entries.at(slot);
            texture = WGPU_BIND_GROUP_ENTRY_INIT;
            texture.binding = slot;
            texture.textureView = bindings.at(slot).first;
            WGPUBindGroupEntry& sampler = entries.at(kMeshSlots + slot);
            sampler = WGPU_BIND_GROUP_ENTRY_INIT;
            sampler.binding = kMeshSamplerBinding + slot;
            sampler.sampler = bindings.at(slot).second;
        }
        WGPUBindGroup group = bind_group(mesh_textures_layout_, entries);
        texture_groups_.emplace(key, group);
        return group;
    }

    // Adds the frame's mesh uniforms, with FSR 2's frames before and the camera's jitter in a
    // frame with it. The matrices go in turned, as transposed says.
    MeshUniforms add_mesh_uniforms(const Fsr2Frames* fsr2, const std::array<float, 2>& jitter) {
        MeshUniforms at;
        sdfgi_work_.reset();
        if (mesh_draws_.empty()) {
            return at;
        }
        const Scene3D& scene = *frame_.scene;
        // TAA's frame: the next jitter, from the camera the target's frame before was seen from
        // (this one's, for its first). FSR 2's jitter is its clock's.
        const TaaHistory* taa = uses_taa(scene) ? find_taa_history(frame_.target) : nullptr;
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        MeshCameraUniforms camera = mesh_camera_uniforms(scene);
        if (taa != nullptr) {
            camera =
                taa_camera_uniforms(scene, taa_jitter(taa->frames, scene_width_, scene_height_),
                                    taa->primed ? taa->view_projection : view_projection);
        } else if (fsr2 != nullptr) {
            camera = taa_camera_uniforms(
                scene, jitter, fsr2->clock.frames == 0 ? view_projection : fsr2->view_projection);
        } else if (const GenerationFrames* generation = generation_frames_drawn();
                   generation != nullptr) {
            camera = taa_camera_uniforms(scene, {0.0F, 0.0F},
                                         generation->primed ? generation->view_projection
                                                            : view_projection);
        } else if (const MotionBlurFrames* blur = motion_blur_frames_drawn(); blur != nullptr) {
            camera = taa_camera_uniforms(scene, {0.0F, 0.0F},
                                         blur->primed ? blur->view_projection : view_projection);
        }
        // SDFGI's gather puts pixels back in the world through the camera the prepass draws with.
        const Mat4 drawn_view_projection = camera.view_projection;
        camera.view_projection = transposed(camera.view_projection);
        camera.previous_view_projection = transposed(camera.previous_view_projection);
        at.camera = uniforms_.add(camera);
        const auto lights = std::make_unique<MeshSceneUniforms>(mesh_scene_uniforms(scene));
        FogFrames* fog = scene.method == RenderMethod::ForwardPlus && uses_volumetric_fog(scene)
                             ? find_fog_frames(frame_.target)
                             : nullptr;
        const bool instances_grew = prepare_cull(at, view_projection);
        if (scene.method == RenderMethod::ForwardPlus) {
            if (no_fog_ == nullptr) {
                no_fog_ = create_buffer(WGPUBufferUsage_Storage, sizeof(Float4));
            }
            upload_clusters(fog != nullptr ? fog->fog : no_fog_, instances_grew);
            set_cluster_uniforms(*lights, clusters_, &decal_atlas_.atlas(), scene.decals.filter);
        }
        if (fog != nullptr) {
            // Volumetric fog's passes, which take the pass from their uniforms, and its sky.
            set_volumetric_fog(*lights, scene, fog->size);
            FogUniforms uniforms =
                volumetric_fog_uniforms(scene, *lights, scene_width_, scene_height_, fog->clock);
            uniforms.view_to_world = transposed(uniforms.view_to_world);
            uniforms.to_previous = transposed(uniforms.to_previous);
            const std::vector<Float4> items = fog_items(scene, scene_width_, scene_height_);
            upload_storage(fog_items_, std::as_bytes(std::span(items)));
            for (std::size_t pass = 0; pass < at.fog.size(); ++pass) {
                uniforms.size[3] = static_cast<std::uint32_t>(pass);
                at.fog.at(pass) = uniforms_.add(uniforms);
            }
            at.fog_sky = uniforms_.add(fog_sky_uniforms(*lights));
            at.fog_frames = fog;
        }
        if (scene.method == RenderMethod::ForwardPlus && uses_sdfgi(scene) &&
            plan_sdfgi(scene, *lights, drawn_view_projection)) {
            lights->voxel_gi[2] = 1.0F;
        }
        at.scene = uniforms_.add(*lights);
        if (uses_ssr(scene)) {
            lights->ssao[3] = 0.0F;
            at.unreflected = uniforms_.add(*lights);
        }
        const ShadowPlan& plan = *shadow_plan_;
        auto shadows = std::make_unique<MeshShadowUniforms>(*plan.uniforms);
        for (MeshDirectionalShadowUniforms& light : shadows->directional) {
            for (Mat4& matrix : light.matrices) {
                matrix = transposed(matrix);
            }
        }
        for (MeshPositionalShadowUniforms& light : shadows->positional) {
            light.light = transposed(light.light);
            for (Mat4& face : light.faces) {
                face = transposed(face);
            }
        }
        at.shadows = uniforms_.add(*shadows);
        for (const ShadowPass& pass : plan.passes) {
            MeshShadowPassUniforms uniforms = pass.uniforms;
            uniforms.view = transposed(uniforms.view);
            uniforms.projection = transposed(uniforms.projection);
            at.passes.push_back(uniforms_.add(uniforms));
        }
        at.draws.reserve(mesh_draws_.size());
        for (const MeshDraw& draw : mesh_draws_) {
            MeshInstanceUniforms instance =
                mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
            instance.model = transposed(instance.model);
            instance.normal_model = transposed(instance.normal_model);
            instance.previous_model = transposed(instance.previous_model);
            at.draws.emplace_back(uniforms_.add(instance),
                                  uniforms_.add(mesh_surface_uniforms(draw.material, draw.layers)));
            std::uint32_t game = 0;
            if (draw.material.shader != ShaderId::None) {
                SpatialUniforms uniforms =
                    spatial_uniforms(scene, draw.transform, draw.material, scene_width_,
                                     scene_height_, draw.previous);
                for (Mat4* matrix :
                     {&uniforms.model, &uniforms.view, &uniforms.inv_view, &uniforms.projection,
                      &uniforms.inv_projection, &uniforms.normal_model, &uniforms.previous_model}) {
                    *matrix = transposed(*matrix);
                }
                game = uniforms_.add(uniforms);
            }
            at.games.push_back(game);
        }
        at.shadow_games.assign(plan.passes.size() * mesh_draws_.size(), 0);
        for (std::size_t p = 0; p < plan.passes.size(); ++p) {
            for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                const MeshDraw& draw = mesh_draws_[i];
                if (draw.material.shader == ShaderId::None ||
                    game_shaders_.at(draw.material.shader).shadow == nullptr ||
                    !shadow_pass_draws(plan.passes[p], draw, mesh_batches_[i].bounds)) {
                    continue;
                }
                SpatialUniforms uniforms = shadow_spatial_uniforms(plan.passes[p], draw);
                for (Mat4* matrix :
                     {&uniforms.model, &uniforms.view, &uniforms.inv_view, &uniforms.projection,
                      &uniforms.inv_projection, &uniforms.normal_model, &uniforms.previous_model}) {
                    *matrix = transposed(*matrix);
                }
                at.shadow_games.at((p * mesh_draws_.size()) + i) = uniforms_.add(uniforms);
            }
        }
        return at;
    }

    // Builds the frame's clusters and copies them, the frame's reflection probes and decals and,
    // when it changes, the decals' atlas to the GPU, bound as a group made again when a buffer
    // grows.
    void upload_clusters(WGPUBuffer fog, bool instances_grew) {
        decal_atlas_.update(*frame_.scene);
        const DecalAtlas& atlas = decal_atlas_.atlas();
        clusters_ = build_clusters(*frame_.scene, scene_width_, scene_height_, &atlas);
        if (clusters_.lights.empty()) {
            clusters_.lights.emplace_back(); // a storage buffer is never empty
        }
        const bool lights_grew =
            upload_storage(cluster_lights_, std::as_bytes(std::span(clusters_.lights)));
        const bool cells_grew =
            upload_storage(cluster_cells_, std::as_bytes(std::span(clusters_.cells)));
        std::vector<MeshProbeUniforms> probes = probe_uniforms(frame_.scene->reflections);
        if (probes.empty()) {
            probes.emplace_back();
        }
        const bool probes_grew = upload_storage(probe_buffer_, std::as_bytes(std::span(probes)));
        if (clusters_.decals.empty()) {
            clusters_.decals.emplace_back();
        }
        const bool decals_grew =
            upload_storage(decal_buffer_, std::as_bytes(std::span(clusters_.decals)));
        bool atlas_grew = false;
        if (atlas.generation != decal_atlas_uploaded_ || decal_atlas_buffer_.buffer == nullptr) {
            atlas_grew =
                upload_storage(decal_atlas_buffer_, std::as_bytes(std::span(atlas.texels)));
            decal_atlas_uploaded_ = atlas.generation;
        }
        if (cluster_group_ != nullptr && !lights_grew && !cells_grew && !probes_grew &&
            !decals_grew && !atlas_grew && !instances_grew && cluster_fog_ == fog) {
            return;
        }
        if (cluster_group_ != nullptr) {
            wgpuBindGroupRelease(cluster_group_);
        }
        std::array<WGPUBindGroupEntry, 8> entries{};
        const std::array<const StorageBuffer*, 7> buffers{
            &cluster_lights_,     &cluster_cells_, &probe_buffer_,  &decal_buffer_,
            &decal_atlas_buffer_, nullptr,         &mesh_instances_};
        for (std::uint32_t binding = 0; binding < buffers.size(); ++binding) {
            if (const StorageBuffer* storage = buffers.at(binding); storage != nullptr) {
                entries.at(binding) = buffer_entry(binding, storage->buffer, storage->capacity);
            }
        }
        // The volumetric fog, or a float4 in its place, and what mesh_cull.hlsl writes.
        entries[5] = buffer_entry(5, fog);
        entries[7] = buffer_entry(7, cull_outputs_.buffer, cull_outputs_.capacity);
        cluster_group_ = bind_group(mesh_clusters_layout_, entries);
        cluster_fog_ = fog;
    }

    // Writes bytes to a storage buffer, growing it first if they don't fit; says if it grew.
    bool upload_storage(StorageBuffer& storage, std::span<const std::byte> bytes) {
        const std::uint64_t size = bytes.size();
        const bool grows = size > storage.capacity;
        if (grows) {
            destroy_buffer(storage.buffer);
            storage.capacity =
                std::max({size, std::min(storage.capacity * 2, std::uint64_t{kMaxStorageBytes}),
                          kMinVertexBytes});
            storage.buffer =
                create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, storage.capacity);
        }
        wgpuQueueWriteBuffer(queue_, storage.buffer, 0, bytes.data(), bytes.size());
        return grows;
    }

    // Records the frame's sky, when it has one (its uniforms at sky), then its meshes, in a pass
    // that clears the target and the depth buffer to the far plane. With ssao they are lit with
    // its occlusion, and with ssr they reflect its reflections.
    // With subsurface (the blur's uniforms across and down), the opaque meshes draw first, then
    // those that scatter light under their surface again into the subsurface pass's texture,
    // whose blur adds to the world, then the blended meshes.
    // With effects, the frame's compositor effects run at their points: pre_opaque after the sky,
    // post_opaque, post_sky and pre_transparent after the opaque meshes and subsurface
    // scattering, and post_transparent after the blended meshes.
    void encode_meshes(WGPUCommandEncoder encoder, const MeshUniforms& at,
                       std::optional<std::uint32_t> sky, bool ssao, bool ssr,
                       const std::optional<std::array<std::uint32_t, 2>>& subsurface,
                       bool effects) {
        const auto runs = [&](EffectCallback point) {
            return effects && !detail::effects_at(*frame_.scene, point).empty();
        };
        const bool pre_opaque = runs(EffectCallback::PreOpaque);
        const bool between = runs(EffectCallback::PostOpaque) || runs(EffectCallback::PostSky) ||
                             runs(EffectCallback::PreTransparent);
        const bool post_transparent = runs(EffectCallback::PostTransparent);
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        // A scene that post-processes draws its meshes into a texture the post passes read.
        color.view = world_view(*frame_.scene);
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = world_clear(*frame_.scene);
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view = depth_.view;
        depth.depthLoadOp = WGPULoadOp_Clear;
        // Kept for depth of field, motion blur and FSR 2, which read it after, and subsurface
        // scattering.
        depth.depthStoreOp = frame_.scene->method == RenderMethod::ForwardPlus &&
                                     (uses_dof(frame_.scene->post) || uses_fsr2(*frame_.scene) ||
                                      uses_motion_blur(*frame_.scene))
                                 ? WGPUStoreOp_Store
                                 : WGPUStoreOp_Discard;
        // Effects read it too.
        if (post_transparent) {
            depth.depthStoreOp = WGPUStoreOp_Store;
        }
        const WGPUStoreOp depth_store = depth.depthStoreOp;
        const bool blending = at.mesh_blend.has_value();
        const bool split = subsurface.has_value() || between || blending;
        if (split || pre_opaque) {
            depth.depthStoreOp = WGPUStoreOp_Store;
        }
        depth.depthClearValue = 0.0F;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        descriptor.depthStencilAttachment = &depth;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        if (sky) {
            const auto [view, sampler] = binding(sky_texture(frame_.scene->sky), true);
            std::array<WGPUBindGroupEntry, 2> entries{};
            entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[0].binding = 0;
            entries[0].textureView = view;
            entries[1] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[1].binding = kSamplerBinding;
            entries[1].sampler = sampler;
            WGPUBindGroup texture = bind_group(sprite_textures_layout_, entries);
            wgpuRenderPassEncoderSetPipeline(
                pass, sky_pipeline_for(world_format(*frame_.scene, frame_format_)));
            wgpuRenderPassEncoderSetBindGroup(pass, 2, texture, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(pass, 3, sky_uniforms_group_, 1, &*sky);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuBindGroupRelease(texture);
            if (at.fog_frames != nullptr) {
                // The sky seen through the fog.
                const std::array froxels{buffer_entry(0, at.fog_frames->fog)};
                WGPUBindGroup storage = bind_group(fog_sky_storage_layout_, froxels);
                wgpuRenderPassEncoderSetPipeline(
                    pass, fog_sky_pipeline_for(world_format(*frame_.scene, frame_format_)));
                wgpuRenderPassEncoderSetBindGroup(pass, 0, storage, 0, nullptr);
                wgpuRenderPassEncoderSetBindGroup(pass, 3, fog_sky_uniforms_group_, 1, &at.fog_sky);
                wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
                wgpuBindGroupRelease(storage);
            }
        }
        if (pre_opaque) {
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
            encode_effects(encoder, EffectCallback::PreOpaque);
            color.loadOp = WGPULoadOp_Load;
            depth.depthLoadOp = WGPULoadOp_Load;
            depth.depthStoreOp = split ? WGPUStoreOp_Store : depth_store;
            pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        }
        const bool clustered =
            !mesh_draws_.empty() && frame_.scene->method == RenderMethod::ForwardPlus;
        if (clustered) {
            wgpuRenderPassEncoderSetBindGroup(pass, 0, cluster_group_, 0, nullptr);
        }
        encode_mesh_draws(pass, at, split ? MeshDraws::Opaque : MeshDraws::All, ssao, ssr);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        if (!split) {
            if (post_transparent) {
                encode_effects(encoder, EffectCallback::PostTransparent);
            }
            return;
        }
        depth.depthLoadOp = WGPULoadOp_Load;
        depth.depthStoreOp = WGPUStoreOp_Store;
        if (subsurface) {
            encode_subsurface(encoder, *subsurface, [&](WGPUTextureView view) {
                WGPURenderPassColorAttachment light = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                light.view = view;
                light.loadOp = WGPULoadOp_Clear;
                light.storeOp = WGPUStoreOp_Store;
                light.clearValue = {0.0, 0.0, 0.0, 0.0};
                WGPURenderPassDescriptor lit = descriptor;
                lit.colorAttachments = &light;
                WGPURenderPassEncoder draw = wgpuCommandEncoderBeginRenderPass(encoder, &lit);
                if (clustered) {
                    wgpuRenderPassEncoderSetBindGroup(draw, 0, cluster_group_, 0, nullptr);
                }
                encode_mesh_draws(draw, at, MeshDraws::Subsurface, ssao, ssr);
                wgpuRenderPassEncoderEnd(draw);
                wgpuRenderPassEncoderRelease(draw);
            });
        }
        if (blending) {
            // The blending meshes again where they are seen, writing their slots, then the blend
            // over the world.
            encode_mesh_blend(encoder, *at.mesh_blend, [&](WGPUTextureView view) {
                WGPURenderPassColorAttachment target = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                target.view = view;
                target.loadOp = WGPULoadOp_Clear;
                target.storeOp = WGPUStoreOp_Store;
                target.clearValue = {0.0, 0.0, 0.0, 0.0};
                WGPURenderPassDescriptor drawn = descriptor;
                drawn.colorAttachments = &target;
                WGPURenderPassEncoder draw = wgpuCommandEncoderBeginRenderPass(encoder, &drawn);
                encode_mesh_draws(draw, at, MeshDraws::MeshBlend, ssao, ssr);
                wgpuRenderPassEncoderEnd(draw);
                wgpuRenderPassEncoderRelease(draw);
            });
        }
        for (const EffectCallback point : {EffectCallback::PostOpaque, EffectCallback::PostSky,
                                           EffectCallback::PreTransparent}) {
            if (runs(point)) {
                encode_effects(encoder, point);
            }
        }
        color.loadOp = WGPULoadOp_Load;
        depth.depthStoreOp = depth_store;
        descriptor.colorAttachments = &color;
        pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        if (clustered) {
            wgpuRenderPassEncoderSetBindGroup(pass, 0, cluster_group_, 0, nullptr);
        }
        encode_mesh_draws(pass, at, MeshDraws::Blended, ssao, ssr);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        if (post_transparent) {
            encode_effects(encoder, EffectCallback::PostTransparent);
        }
    }

    // The frame's compositor effects at a point, as a frame graph: each copies the world into a
    // texture of the pool's (the screen it reads), then draws its shader over the world with the
    // depth, the prepass's normals (or white, which its options say not to read) and its texture
    // params beside it.
    void encode_effects(WGPUCommandEncoder encoder, EffectCallback point) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const Scene3D& scene = *frame_.scene;
        const WGPUTextureFormat format = world_format(scene, frame_format_);
        detail::FrameGraph graph;
        const GraphResource world = graph.import("world");
        const detail::GraphShape shape =
            color_shape(format, {.width = scene_width_, .height = scene_height_}, 8);
        std::vector<GraphResource> screens(scene.effects.size(), world);
        for (std::size_t index = 0; index < scene.effects.size(); ++index) {
            if (scene.effects[index].callback == point) {
                screens[index] = graph.transient("effect screen", shape);
            }
        }
        std::vector<WGPUTextureView> bound(graph.resource_count(), nullptr);
        std::vector<WGPUTexture> textures;
        bound.at(world) = world_view(scene);
        WGPUTexture world_texture =
            uses_fsr2(scene) ? fsr2_textures_.color.texture : forward_targets_.world.texture;
        const bool normals = prepass_.normals.texture != nullptr && !mesh_draws_.empty() &&
                             detail::effects_need_normals(scene);
        for (std::size_t index = 0; index < scene.effects.size(); ++index) {
            const CompositorEffect3D& effect = scene.effects[index];
            if (effect.callback != point) {
                continue;
            }
            const GraphResource screen = screens[index];
            graph.add_pass({.name = "effect screen",
                            .kind = GraphPassKind::Copy,
                            .reads = {world},
                            .writes = {screen}},
                           [&, screen](const detail::GraphContext&) {
                               WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                               from.texture = world_texture;
                               WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                               to.texture = textures.at(screen);
                               const WGPUExtent3D extent{.width = scene_width_,
                                                         .height = scene_height_,
                                                         .depthOrArrayLayers = 1};
                               wgpuCommandEncoderCopyTextureToTexture(encoder, &from, &to, &extent);
                           });
            graph.add_pass(
                {.name = "effect",
                 .kind = GraphPassKind::Render,
                 .reads = {screen},
                 .writes = {world}},
                [&, index, screen](const detail::GraphContext&) {
                    const CompositorEffect3D& drawn = scene.effects[index];
                    WGPURenderPipeline pipeline = effect_pipeline(drawn.shader, format);
                    if (pipeline == nullptr) {
                        return;
                    }
                    std::array<WGPUBindGroupEntry,
                               cpu_compositor::kFirstParamBinding + (2 * kCompositorTextures)>
                        entries{};
                    const std::array<WGPUTextureView, cpu_compositor::kFirstParamBinding> screens{
                        bound.at(screen), depth_.view,
                        normals ? prepass_.normals.view : white_.view};
                    for (std::uint32_t slot = 0; slot < cpu_compositor::kFirstParamBinding;
                         ++slot) {
                        entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(slot).binding = slot;
                        entries.at(slot).textureView = screens.at(slot);
                    }
                    for (std::uint32_t param = 0; param < kCompositorTextures; ++param) {
                        const std::uint32_t slot = cpu_compositor::kFirstParamBinding + param;
                        const auto [view, sampler] = binding(drawn.textures.at(param), false);
                        entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(slot).binding = slot;
                        entries.at(slot).textureView = view;
                        WGPUBindGroupEntry& sampled = entries.at(kCompositorTextures + slot);
                        sampled = WGPU_BIND_GROUP_ENTRY_INIT;
                        sampled.binding = kSamplerBinding + slot;
                        sampled.sampler = sampler;
                    }
                    WGPUBindGroup group = bind_group(compositor_textures_layout_, entries);
                    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                    color.view = bound.at(world);
                    color.loadOp = WGPULoadOp_Load;
                    color.storeOp = WGPUStoreOp_Store;
                    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    descriptor.colorAttachmentCount = 1;
                    descriptor.colorAttachments = &color;
                    WGPURenderPassEncoder draw =
                        wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
                    wgpuRenderPassEncoderSetPipeline(draw, pipeline);
                    wgpuRenderPassEncoderSetBindGroup(draw, 2, group, 0, nullptr);
                    wgpuRenderPassEncoderSetBindGroup(draw, 3, compositor_uniforms_group_, 1,
                                                      &effect_uniforms_at_.at(index));
                    wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
                    wgpuRenderPassEncoderEnd(draw);
                    wgpuRenderPassEncoderRelease(draw);
                    wgpuBindGroupRelease(group);
                });
        }
        run_graph(graph, bound, "compositor effects", &textures);
    }

    // A compositor shader's pipeline drawing into a world of format, made the first time a frame
    // needs it.
    WGPURenderPipeline effect_pipeline(ShaderId shader, WGPUTextureFormat format) {
        for (const EffectPipeline& made : effect_pipelines_) {
            if (made.shader == shader && made.format == format) {
                return made.pipeline;
            }
        }
        const GameShader& game = game_shaders_.at(shader);
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = game.fragment;
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kCompositorLayout);
        info.vertex.module = game.vertex;
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        if (pipeline != nullptr) {
            effect_pipelines_.push_back({.shader = shader, .format = format, .pipeline = pipeline});
        }
        return pipeline;
    }

    // Subsurface scattering, as a frame graph whose textures come from the pool the post passes
    // share, the blur's uniforms at at: draw_light draws the scattering meshes' light into the
    // view it is handed, over the depth the opaque meshes left, then the blur goes across into a
    // second texture, then down, adding the change to the world.
    template <typename DrawLight>
    void encode_subsurface(WGPUCommandEncoder encoder, const std::array<std::uint32_t, 2>& at,
                           const DrawLight& draw_light) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        detail::FrameGraph graph;
        const detail::GraphShape shape =
            color_shape(kHdrFormat, {.width = scene_width_, .height = scene_height_}, 8);
        const GraphResource light = graph.transient("subsurface light", shape);
        const GraphResource blurred = graph.transient("subsurface across", shape);
        const GraphResource world = graph.import("world");
        std::vector<WGPUTextureView> bound(graph.resource_count(), nullptr);
        bound.at(world) = world_view(*frame_.scene);
        graph.add_pass({.name = "subsurface light",
                        .kind = GraphPassKind::Render,
                        .reads = {},
                        .writes = {light}},
                       [&](const detail::GraphContext&) { draw_light(bound.at(light)); });
        for (const bool second : {false, true}) {
            graph.add_pass(
                {.name = second ? "subsurface down" : "subsurface across",
                 .kind = GraphPassKind::Render,
                 .reads = second ? std::vector<GraphResource>{blurred, light}
                                 : std::vector<GraphResource>{light},
                 .writes = {second ? world : blurred}},
                [&, second](const detail::GraphContext&) {
                    const std::array<WGPUTextureView, 3> views{bound.at(second ? blurred : light),
                                                               depth_.view, bound.at(light)};
                    std::array<WGPUBindGroupEntry, 3> entries{};
                    for (std::uint32_t slot = 0; slot < entries.size(); ++slot) {
                        entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(slot).binding = slot;
                        entries.at(slot).textureView = views.at(slot);
                    }
                    WGPUBindGroup textures = bind_group(subsurface_textures_layout_, entries);
                    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                    color.view = bound.at(second ? world : blurred);
                    color.loadOp = second ? WGPULoadOp_Load : WGPULoadOp_Clear;
                    color.storeOp = WGPUStoreOp_Store;
                    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    descriptor.colorAttachmentCount = 1;
                    descriptor.colorAttachments = &color;
                    WGPURenderPassEncoder draw =
                        wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
                    wgpuRenderPassEncoderSetPipeline(draw, subsurface_pipeline(second));
                    wgpuRenderPassEncoderSetBindGroup(draw, 2, textures, 0, nullptr);
                    wgpuRenderPassEncoderSetBindGroup(draw, 3, subsurface_uniforms_group_, 1,
                                                      &at.at(second ? 1 : 0));
                    wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
                    wgpuRenderPassEncoderEnd(draw);
                    wgpuRenderPassEncoderRelease(draw);
                    wgpuBindGroupRelease(textures);
                });
        }
        run_graph(graph, bound, "subsurface scattering");
    }

    // Subsurface scattering's blur across, or down (add), which adds its color to the world.
    WGPURenderPipeline subsurface_pipeline(bool add) {
        WGPURenderPipeline& made = add ? subsurface_add_pipeline_ : subsurface_pipeline_;
        if (made != nullptr) {
            return made;
        }
        WGPUBlendState adding = WGPU_BLEND_STATE_INIT;
        adding.color = {.operation = WGPUBlendOperation_Add,
                        .srcFactor = WGPUBlendFactor_One,
                        .dstFactor = WGPUBlendFactor_One};
        adding.alpha = {.operation = WGPUBlendOperation_Add,
                        .srcFactor = WGPUBlendFactor_Zero,
                        .dstFactor = WGPUBlendFactor_One};
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kHdrFormat;
        color.blend = add ? &adding : nullptr;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kSubsurfaceFragmentModule, shaders::kSubsurfaceFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kSubsurfaceLayout);
        info.vertex.module = module(kSubsurfaceVertexModule, shaders::kSubsurfaceVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        made = wgpuDeviceCreateRenderPipeline(device_, &info);
        return made;
    }

    // Subsurface scattering's depth target for a frame of width x height (its textures are the
    // frame graph's, made as encode_subsurface runs).
    void prepare_subsurface(std::uint32_t width, std::uint32_t height) {
        make_depth_target(width, height);
    }

    // Mesh blending's table of the frame's blending draws the camera may see: each one's slot,
    // which keeps draws in other slots out of its runs, its slots pass's uniforms (its surface's,
    // with nothing cut for a game's shader, whose textures and threshold the prepass's stage
    // doesn't read, and its slot) and the blend pass's uniforms and table.
    void prepare_mesh_blend(MeshUniforms& at, std::span<const MeshSurfaceUniforms> surfaces) {
        at.blend_draws.assign(mesh_draws_.size(), {0, 0});
        at.mesh_blend.reset();
        if (frame_.scene->method != RenderMethod::ForwardPlus || !uses_mesh_blend(*frame_.scene)) {
            return;
        }
        std::vector<MeshBlendDraw> blend_draws;
        std::vector<std::size_t> blend_at;
        for (const std::size_t i : at.order) {
            const MeshBatch& batch = mesh_batches_[i];
            const MeshDraw& draw = mesh_draws_[i];
            if (batch.blend_pipeline != nullptr && draw.shadows != ShadowCasting::ShadowsOnly) {
                blend_draws.push_back(mesh_blend_draw(draw.material, batch.bounds.low,
                                                      batch.bounds.high, draw.transform));
                blend_at.push_back(i);
            }
        }
        const MeshBlendTable table = mesh_blend_table(blend_draws);
        bool any = false;
        for (std::size_t d = 0; d < blend_at.size(); ++d) {
            const std::size_t i = blend_at[d];
            const std::uint32_t slot = table.slots[d];
            mesh_batches_[i].blend_slot = slot;
            if (slot == 0) {
                continue;
            }
            any = true;
            MeshSurfaceUniforms surface = surfaces[i];
            if (mesh_draws_[i].material.shader != ShaderId::None) {
                surface.options[0] &= ~(kMeshAlphaScissor | kMeshAlphaHash);
                surface.options[3] = 0;
            }
            at.blend_draws[i] = {uniforms_.add(surface),
                                 uniforms_.add(MeshBlendIdUniforms{.slot = {slot, 0, 0, 0}})};
        }
        if (any) {
            at.mesh_blend = std::array<std::uint32_t, 2>{
                uniforms_.add(
                    mesh_blend_uniforms(*frame_.scene, scene_width_, scene_height_, table.largest)),
                uniforms_.add(table.records)};
        }
    }

    // The pipeline drawing blending meshes that cull as cull says into the slots' texture: the
    // prepass's stage writing the draw's slot, where the opaque pass left its depth, writing none.
    WGPURenderPipeline mesh_blend_id_pipeline_for(CullMode cull) {
        for (const MeshPipeline& made : mesh_pipelines_) {
            if (made.cull == cull && made.pass == MeshPass::MeshBlend) {
                return made.pipeline;
            }
        }
        const std::array attributes = mesh_attributes();
        WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        buffer.stepMode = WGPUVertexStepMode_Vertex;
        buffer.arrayStride = sizeof(Vertex3D);
        buffer.attributeCount = attributes.size();
        buffer.attributes = attributes.data();
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kMeshBlendSlotFormat;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module =
            module(kMeshBlendIdFragmentModule, joined(shaders::kMeshBlendIdFragmentWgsl));
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_False;
        depth.depthCompare = WGPUCompareFunction_GreaterEqual;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kMeshBlendIdLayout);
        info.vertex.module =
            module(kMeshInstancedVertexModule, joined(shaders::kMeshInstancedVertexWgsl));
        info.vertex.entryPoint = text_view("vs_main");
        info.vertex.bufferCount = 1;
        info.vertex.buffers = &buffer;
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.frontFace = WGPUFrontFace_CW;
        info.primitive.cullMode = gpu_cull(cull);
        info.depthStencil = &depth;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        mesh_pipelines_.push_back({.format = kMeshBlendSlotFormat,
                                   .cull = cull,
                                   .clustered = false,
                                   .pass = MeshPass::MeshBlend,
                                   .pipeline = pipeline});
        return pipeline;
    }

    // Mesh blending's pass into a world of format, made the first time a frame needs it.
    WGPURenderPipeline mesh_blend_pipeline(WGPUTextureFormat format) {
        for (const auto& [made_format, pipeline] : mesh_blend_pipelines_) {
            if (made_format == format) {
                return pipeline;
            }
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kMeshBlendFragmentModule, shaders::kMeshBlendFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kMeshBlendLayout);
        info.vertex.module = module(kMeshBlendVertexModule, shaders::kMeshBlendVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        mesh_blend_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    // Mesh blending, as a frame graph whose textures come from the pool the post passes share,
    // its uniforms and table at at: draw_slots draws the blending meshes' slots into the view it
    // is handed, over the depth the opaque meshes left, then the world is copied and the blend
    // drawn over it, reading the copy, the depth and the slots.
    template <typename DrawSlots>
    void encode_mesh_blend(WGPUCommandEncoder encoder, const std::array<std::uint32_t, 2>& at,
                           const DrawSlots& draw_slots) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const Scene3D& scene = *frame_.scene;
        const WGPUTextureFormat format = world_format(scene, frame_format_);
        WGPURenderPipeline pipeline = mesh_blend_pipeline(format);
        if (pipeline == nullptr) {
            return;
        }
        detail::FrameGraph graph;
        const PostSize size{.width = scene_width_, .height = scene_height_};
        const GraphResource slots =
            graph.transient("mesh blend slots", color_shape(kMeshBlendSlotFormat, size, 4));
        const GraphResource screen =
            graph.transient("mesh blend world", color_shape(format, size, 8));
        const GraphResource world = graph.import("world");
        std::vector<WGPUTextureView> bound(graph.resource_count(), nullptr);
        std::vector<WGPUTexture> textures;
        bound.at(world) = world_view(scene);
        WGPUTexture world_texture =
            uses_fsr2(scene) ? fsr2_textures_.color.texture : forward_targets_.world.texture;
        graph.add_pass({.name = "mesh blend slots",
                        .kind = GraphPassKind::Render,
                        .reads = {},
                        .writes = {slots}},
                       [&](const detail::GraphContext&) { draw_slots(bound.at(slots)); });
        graph.add_pass({.name = "mesh blend copy",
                        .kind = GraphPassKind::Copy,
                        .reads = {world},
                        .writes = {screen}},
                       [&](const detail::GraphContext&) {
                           WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                           from.texture = world_texture;
                           WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                           to.texture = textures.at(screen);
                           const WGPUExtent3D extent{.width = scene_width_,
                                                     .height = scene_height_,
                                                     .depthOrArrayLayers = 1};
                           wgpuCommandEncoderCopyTextureToTexture(encoder, &from, &to, &extent);
                       });
        graph.add_pass({.name = "mesh blend",
                        .kind = GraphPassKind::Render,
                        .reads = {screen, slots},
                        .writes = {world}},
                       [&](const detail::GraphContext&) {
                           const std::array<WGPUTextureView, 3> views{bound.at(screen), depth_.view,
                                                                      bound.at(slots)};
                           std::array<WGPUBindGroupEntry, 3> entries{};
                           for (std::uint32_t slot = 0; slot < entries.size(); ++slot) {
                               entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                               entries.at(slot).binding = slot;
                               entries.at(slot).textureView = views.at(slot);
                           }
                           WGPUBindGroup group = bind_group(subsurface_textures_layout_, entries);
                           WGPURenderPassColorAttachment color =
                               WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                           color.view = bound.at(world);
                           color.loadOp = WGPULoadOp_Load;
                           color.storeOp = WGPUStoreOp_Store;
                           WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                           descriptor.colorAttachmentCount = 1;
                           descriptor.colorAttachments = &color;
                           WGPURenderPassEncoder draw =
                               wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
                           wgpuRenderPassEncoderSetPipeline(draw, pipeline);
                           wgpuRenderPassEncoderSetBindGroup(draw, 2, group, 0, nullptr);
                           wgpuRenderPassEncoderSetBindGroup(draw, 3, mesh_blend_uniforms_group_, 2,
                                                             at.data());
                           wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
                           wgpuRenderPassEncoderEnd(draw);
                           wgpuRenderPassEncoderRelease(draw);
                           wgpuBindGroupRelease(group);
                       });
        run_graph(graph, bound, "mesh blending", &textures);
    }

    // The pipeline drawing meshes that cull as cull says into the subsurface pass: the clustered
    // renderer's fragment stage giving each pixel's diffuse light and strength, where the opaque
    // pass left its depth, writing none.
    WGPURenderPipeline subsurface_pipeline_for(CullMode cull) {
        for (const MeshPipeline& made : mesh_pipelines_) {
            if (made.cull == cull && made.pass == MeshPass::Subsurface) {
                return made.pipeline;
            }
        }
        const std::array attributes = mesh_attributes();
        WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        buffer.stepMode = WGPUVertexStepMode_Vertex;
        buffer.arrayStride = sizeof(Vertex3D);
        buffer.attributeCount = attributes.size();
        buffer.attributes = attributes.data();
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kHdrFormat;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module =
            module(kMeshSubsurfaceFragmentModule, joined(shaders::kMeshSubsurfaceFragmentWgsl));
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_False;
        depth.depthCompare = WGPUCompareFunction_GreaterEqual;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kMeshClusteredLayout);
        info.vertex.module =
            module(kMeshInstancedVertexModule, joined(shaders::kMeshInstancedVertexWgsl));
        info.vertex.entryPoint = text_view("vs_main");
        info.vertex.bufferCount = 1;
        info.vertex.buffers = &buffer;
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.frontFace = WGPUFrontFace_CW;
        info.primitive.cullMode = gpu_cull(cull);
        info.depthStencil = &depth;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        mesh_pipelines_.push_back({.format = kHdrFormat,
                                   .cull = cull,
                                   .clustered = true,
                                   .pass = MeshPass::Subsurface,
                                   .pipeline = pipeline});
        return pipeline;
    }

    // Which of the frame's meshes a pass draws: the opaque ones' prepass, all of them, the opaque
    // or blended ones alone around subsurface scattering, or those that scatter light.
    enum class MeshDraws : std::uint8_t { Prepass, All, Opaque, Blended, Subsurface, MeshBlend };

    // Records the frame's meshes in pass, in the order mesh_draw_order gives: with their prepass
    // pipelines (the opaque ones') for the normal-roughness prepass, or lit, with SSAO's
    // occlusion if ssao and SSR's reflections if ssr (with the scene's uniforms without SSR if
    // not, in a frame with it).
    void encode_mesh_draws(WGPURenderPassEncoder pass, const MeshUniforms& at, MeshDraws draws,
                           bool ssao, bool ssr) {
        const bool prepass = draws == MeshDraws::Prepass;
        const bool slots = draws == MeshDraws::MeshBlend;
        const std::uint32_t scene =
            !prepass && !ssr && uses_ssr(*frame_.scene) ? at.unreflected : at.scene;
        // The motion vectors' prepass reads where the vertices were from a second buffer.
        const bool motion = prepass && uses_motion_vectors(*frame_.scene);
        // Group 0 holds the draws' Instances and what mesh_cull.hlsl wrote; a clustered pass's
        // group (bound by the caller) holds them with the clusters.
        if (prepass || slots || frame_.scene->method != RenderMethod::ForwardPlus) {
            wgpuRenderPassEncoderSetBindGroup(pass, 0, mesh_instances_group_, 0, nullptr);
        }
        WGPURenderPipeline bound = nullptr;
        for (std::size_t r = 0; r < at.runs.size(); ++r) {
            // A run's draws share everything but their Instances, so its first speaks for it.
            const std::size_t i = at.order[at.runs[r].first];
            const MeshBatch& batch = mesh_batches_[i];
            WGPURenderPipeline pipeline = batch.pipeline;
            if (prepass) {
                pipeline = batch.normal_pipeline;
            } else if (draws == MeshDraws::Subsurface) {
                pipeline = batch.subsurface_pipeline;
            } else if (slots) {
                pipeline = batch.blend_slot != 0 ? batch.blend_pipeline : nullptr;
            }
            const bool blended = mesh_draws_[i].material.transparency == Transparency::Alpha;
            if (mesh_draws_[i].shadows == ShadowCasting::ShadowsOnly || pipeline == nullptr ||
                (draws == MeshDraws::Opaque && blended) ||
                (draws == MeshDraws::Blended && !blended)) {
                continue;
            }
            if (pipeline != bound) {
                wgpuRenderPassEncoderSetPipeline(pass, pipeline);
                bound = pipeline;
            }
            // A spatial shader's draws read their own Instance, and its uniforms in the vertex
            // stage too; the rest read their run's draws in view from where InstanceBase says.
            // The slots pass draws a game's shader's meshes with the meshes' own stages.
            const bool game = mesh_draws_[i].material.shader != ShaderId::None && !slots;
            const std::array<std::uint32_t, 3> vertex_offsets{
                at.camera, game ? at.draws[i].first : at.bases[r], at.games[i]};
            wgpuRenderPassEncoderSetBindGroup(pass, 1,
                                              game ? mesh_game_vertex_group_ : mesh_vertex_group_,
                                              game ? 3 : 2, vertex_offsets.data());
            MeshBindings bindings = batch.bindings;
            for (std::size_t atlas = 0; atlas < 2; ++atlas) {
                const bool drawn = (atlas == 0 ? shadow_plan_->directional_size
                                               : shadow_plan_->positional_size) != 0;
                bindings.at(kMeshTextures + atlas) = {
                    drawn ? shadow_atlases_.at(atlas).gpu.view : no_shadows_.view, shadow_sampler_};
            }
            bindings.at(kMeshTextures + 2) = {radiance_used(*frame_.scene) ? radiance_.filtered.view
                                                                           : no_radiance_.view,
                                              radiance_sampler_};
            bindings.at(kMeshTextures + 3) = {
                (ssao || ssr || sdfgi_work_.has_value()) && !prepass && !slots ? screen_.view
                                                                               : no_screen_.view,
                samplers_.at(sampler_index(Filter::Nearest, false))};
            const Reflections3D& reflections = frame_.scene->reflections;
            bindings.at(kMeshTextures + 4) = {!reflections.probes.empty() && !prepass && !slots
                                                  ? atlases_.at(reflections.atlas).view
                                                  : no_probes_.view,
                                              radiance_sampler_};
            wgpuRenderPassEncoderSetBindGroup(pass, 2, mesh_texture_group(bindings), 0, nullptr);
            if (slots) {
                const std::array<std::uint32_t, 4> slot_offsets{
                    at.blend_draws[i].first, scene, at.shadows, at.blend_draws[i].second};
                wgpuRenderPassEncoderSetBindGroup(pass, 3, mesh_blend_id_fragment_group_, 4,
                                                  slot_offsets.data());
            } else {
                const std::array<std::uint32_t, 4> fragment_offsets{at.draws[i].second, scene,
                                                                    at.shadows, at.games[i]};
                wgpuRenderPassEncoderSetBindGroup(
                    pass, 3, game ? mesh_game_fragment_group_ : mesh_fragment_group_, game ? 4 : 3,
                    fragment_offsets.data());
            }
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, batch.vertices, 0, WGPU_WHOLE_SIZE);
            if (motion) {
                wgpuRenderPassEncoderSetVertexBuffer(pass, 1, batch.previous_vertices, 0,
                                                     WGPU_WHOLE_SIZE);
            }
            wgpuRenderPassEncoderSetIndexBuffer(pass, batch.indices, WGPUIndexFormat_Uint32, 0,
                                                WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDrawIndexedIndirect(pass, cull_outputs_.buffer,
                                                     r * kCullArgsWords * sizeof(std::uint32_t));
        }
    }

    // Grows storage to size bytes made for usage if they don't fit; says if it grew.
    bool reserve_storage(StorageBuffer& storage, std::uint64_t size, WGPUBufferUsage usage) {
        if (size <= storage.capacity) {
            return false;
        }
        destroy_buffer(storage.buffer);
        storage.capacity =
            std::max({size, std::min(storage.capacity * 2, std::uint64_t{kMaxStorageBytes}),
                      kMinVertexBytes});
        storage.buffer = create_buffer(usage, storage.capacity);
        return true;
    }

    // Whether draw b goes in draw a's run: one mesh with one material, drawn by the same
    // pipelines with the same textures and surface uniforms, and neither with a game's shader.
    [[nodiscard]] bool same_run(std::size_t a, std::size_t b,
                                std::span<const MeshSurfaceUniforms> surfaces) const {
        const MeshDraw& first = mesh_draws_[a];
        const MeshDraw& second = mesh_draws_[b];
        const MeshBatch& x = mesh_batches_[a];
        const MeshBatch& y = mesh_batches_[b];
        return first.material.shader == ShaderId::None &&
               second.material.shader == ShaderId::None &&
               (first.shadows == ShadowCasting::ShadowsOnly) ==
                   (second.shadows == ShadowCasting::ShadowsOnly) &&
               x.vertices == y.vertices && x.indices == y.indices &&
               x.range.first == y.range.first && x.range.count == y.range.count &&
               x.previous_vertices == y.previous_vertices && x.pipeline == y.pipeline &&
               x.normal_pipeline == y.normal_pipeline &&
               x.subsurface_pipeline == y.subsurface_pipeline && x.bindings == y.bindings &&
               x.blend_pipeline == y.blend_pipeline && x.blend_slot == y.blend_slot &&
               std::ranges::equal(std::as_bytes(surfaces.subspan(a, 1)),
                                  std::as_bytes(surfaces.subspan(b, 1)));
    }

    // Puts the frame's mesh draws in the camera's order and splits them into runs, writes their
    // records, runs and order for culling and their Instances, and adds each run's InstanceBase
    // and the culling passes' uniforms to at; says if the buffers the mesh passes read grew.
    bool prepare_cull(MeshUniforms& at, const Mat4& view_projection) {
        at.order = mesh_draw_order(std::span<const MeshDraw>(mesh_draws_), *frame_.scene,
                                   [&](std::size_t draw) { return mesh_batches_[draw].bounds; });
        std::vector<MeshSurfaceUniforms> surfaces;
        surfaces.reserve(mesh_draws_.size());
        for (const MeshDraw& draw : mesh_draws_) {
            surfaces.push_back(mesh_surface_uniforms(draw.material, draw.layers));
        }
        prepare_mesh_blend(at, surfaces);
        at.runs = cull_runs(std::span<const std::size_t>(at.order),
                            [&](std::size_t a, std::size_t b) { return same_run(a, b, surfaces); });
        std::vector<std::uint32_t> records;
        records.reserve((mesh_draws_.size() * (kCullRecordWords + 1)) + (at.runs.size() * 2));
        std::vector<MeshInstanceUniforms> instances;
        instances.reserve(mesh_draws_.size());
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            const MeshDraw& draw = mesh_draws_[i];
            const MeshBatch& batch = mesh_batches_[i];
            // A spatial shader's vertex() can move its corners anywhere.
            push_cull_record(records, view_projection, draw.transform, batch.bounds, batch.range,
                             draw.material.shader != ShaderId::None);
            push_instance(instances, draw.transform, draw.material, draw.previous);
        }
        push_cull_runs(records, at.runs, at.order);
        const auto draws = static_cast<std::uint32_t>(mesh_draws_.size());
        const auto runs = static_cast<std::uint32_t>(at.runs.size());
        upload_storage(cull_records_, std::as_bytes(std::span(records)));
        bool grew = upload_storage(mesh_instances_, std::as_bytes(std::span(instances)));
        const std::uint64_t outputs =
            std::uint64_t{cull_output_words(draws, runs, draws)} * sizeof(std::uint32_t);
        grew = reserve_storage(cull_outputs_, outputs,
                               WGPUBufferUsage_Storage | WGPUBufferUsage_Indirect) ||
               grew;
        if (grew || mesh_instances_group_ == nullptr) {
            if (mesh_instances_group_ != nullptr) {
                wgpuBindGroupRelease(mesh_instances_group_);
            }
            const std::array entries{
                buffer_entry(6, mesh_instances_.buffer, mesh_instances_.capacity),
                buffer_entry(7, cull_outputs_.buffer, cull_outputs_.capacity)};
            mesh_instances_group_ = bind_group(mesh_instances_layout_, entries);
        }
        const std::uint32_t list = cull_list_at(draws, runs);
        at.bases.reserve(at.runs.size());
        for (const CullRun& run : at.runs) {
            at.bases.push_back(
                uniforms_.add(InstanceBaseUniforms{.base = {list + run.first, 0, 0, 0}}));
        }
        for (std::uint32_t step = 0; step < at.cull.size(); ++step) {
            at.cull.at(step) = uniforms_.add(CullUniforms{.counts = {draws, runs, draws, step}});
        }
        return grew;
    }

    // Records mesh_cull.hlsl's two passes over the frame's mesh draws, as at gives them: one
    // testing each draw, then one listing each run's draws in view and writing its arguments.
    void encode_cull(WGPUCommandEncoder encoder, const MeshUniforms& at) {
        if (cull_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kCullLayout);
            info.compute.module = module(kCullModule, joined(shaders::kMeshCullComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            cull_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        const std::array input_entries{
            buffer_entry(0, cull_records_.buffer, cull_records_.capacity)};
        WGPUBindGroup inputs = bind_group(cull_inputs_layout_, input_entries);
        const std::array output_entries{
            buffer_entry(0, cull_outputs_.buffer, cull_outputs_.capacity)};
        WGPUBindGroup output = bind_group(skin_output_layout_, output_entries);
        const std::array<std::uint32_t, 2> threads{static_cast<std::uint32_t>(mesh_draws_.size()),
                                                   static_cast<std::uint32_t>(at.runs.size())};
        // One pass: WebGPU makes each dispatch's writes visible to the next, so the second step
        // reads every flag the first wrote.
        WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(compute, cull_pipeline_);
        wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
        wgpuComputePassEncoderSetBindGroup(compute, 1, output, 0, nullptr);
        for (std::size_t step = 0; step < at.cull.size(); ++step) {
            wgpuComputePassEncoderSetBindGroup(compute, 2, cull_uniforms_group_, 1,
                                               &at.cull.at(step));
            wgpuComputePassEncoderDispatchWorkgroups(compute, cull_groups(threads.at(step)), 1, 1);
        }
        wgpuComputePassEncoderEnd(compute);
        wgpuComputePassEncoderRelease(compute);
        wgpuBindGroupRelease(inputs);
        wgpuBindGroupRelease(output);
    }

    // The pipeline drawing opaque meshes that cull as cull says into the normal-roughness
    // prepass, with a game's spatial shader's stage or the mesh shader's, made the first time a
    // frame needs it.
    WGPURenderPipeline normal_pipeline_for(CullMode cull, ShaderId game) {
        WGPURenderPipeline made = game == ShaderId::None
                                      ? normal_pipelines_.at(static_cast<std::size_t>(cull))
                                      : game_prepass(game, cull, MeshPass::Normal);
        if (made != nullptr) {
            return made;
        }
        const std::array attributes = mesh_attributes();
        WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        buffer.stepMode = WGPUVertexStepMode_Vertex;
        buffer.arrayStride = sizeof(Vertex3D);
        buffer.attributeCount = attributes.size();
        buffer.attributes = attributes.data();
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kNormalFormat;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = game == ShaderId::None ? module(kMeshNormalFragmentModule,
                                                          joined(shaders::kMeshNormalFragmentWgsl))
                                                 : game_shaders_.at(game).normal;
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_True;
        depth.depthCompare = WGPUCompareFunction_Greater;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(game == ShaderId::None ? kMeshLayout : kMeshGameLayout);
        info.vertex.module =
            game == ShaderId::None
                ? module(kMeshInstancedVertexModule, joined(shaders::kMeshInstancedVertexWgsl))
                : module(kMeshVertexModule, joined(shaders::kMeshVertexWgsl));
        if (game != ShaderId::None && game_shaders_.at(game).vertex != nullptr) {
            info.vertex.module = game_shaders_.at(game).vertex;
        }
        info.vertex.entryPoint = text_view("vs_main");
        info.vertex.bufferCount = 1;
        info.vertex.buffers = &buffer;
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.frontFace = WGPUFrontFace_CW;
        info.primitive.cullMode = gpu_cull(cull);
        info.depthStencil = &depth;
        info.fragment = &fragment;
        made = wgpuDeviceCreateRenderPipeline(device_, &info);
        keep_prepass(made, cull, game, MeshPass::Normal);
        return made;
    }

    // A game's spatial shader's prepass pipeline, if it is made.
    WGPURenderPipeline game_prepass(ShaderId game, CullMode cull, MeshPass pass) const {
        for (const MeshPipeline& made : mesh_pipelines_) {
            if (made.game == game && made.cull == cull && made.pass == pass) {
                return made.pipeline;
            }
        }
        return nullptr;
    }

    // Keeps a prepass pipeline made for cull and a game's shader, or the mesh shader's.
    void keep_prepass(WGPURenderPipeline pipeline, CullMode cull, ShaderId game, MeshPass pass) {
        if (game != ShaderId::None) {
            mesh_pipelines_.push_back(
                {.cull = cull, .game = game, .pass = pass, .pipeline = pipeline});
        } else if (pass == MeshPass::Normal) {
            normal_pipelines_.at(static_cast<std::size_t>(cull)) = pipeline;
        } else {
            motion_pipelines_.at(static_cast<std::size_t>(cull)) = pipeline;
        }
    }

    // The pipeline drawing opaque meshes that cull as cull says into TAA's prepass, which draws
    // their normals and their motion vectors from a second vertex buffer of where their vertices
    // were in the frame before, made the first time a frame needs it.
    WGPURenderPipeline motion_pipeline_for(CullMode cull, ShaderId game) {
        WGPURenderPipeline made = game == ShaderId::None
                                      ? motion_pipelines_.at(static_cast<std::size_t>(cull))
                                      : game_prepass(game, cull, MeshPass::Motion);
        if (made != nullptr) {
            return made;
        }
        const std::array attributes = mesh_attributes();
        const WGPUVertexAttribute previous_attribute{
            .nextInChain = nullptr,
            .format = WGPUVertexFormat_Float32x3,
            .offset = offsetof(Vertex3D, position),
            .shaderLocation = static_cast<std::uint32_t>(attributes.size())};
        std::array<WGPUVertexBufferLayout, 2> buffers{};
        for (WGPUVertexBufferLayout& buffer : buffers) {
            buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
            buffer.stepMode = WGPUVertexStepMode_Vertex;
            buffer.arrayStride = sizeof(Vertex3D);
        }
        buffers[0].attributeCount = attributes.size();
        buffers[0].attributes = attributes.data();
        buffers[1].attributeCount = 1;
        buffers[1].attributes = &previous_attribute;
        std::array<WGPUColorTargetState, 2> colors{};
        colors[0] = WGPU_COLOR_TARGET_STATE_INIT;
        colors[0].format = kNormalFormat;
        colors[1] = WGPU_COLOR_TARGET_STATE_INIT;
        colors[1].format = kVelocityFormat;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = game == ShaderId::None ? module(kMeshMotionFragmentModule,
                                                          joined(shaders::kMeshMotionFragmentWgsl))
                                                 : game_shaders_.at(game).motion;
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = colors.size();
        fragment.targets = colors.data();
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_True;
        depth.depthCompare = WGPUCompareFunction_Greater;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(game == ShaderId::None ? kMeshLayout : kMeshGameLayout);
        info.vertex.module =
            game == ShaderId::None
                ? module(kMeshMotionInstancedVertexModule,
                         joined(shaders::kMeshMotionInstancedVertexWgsl))
                : module(kMeshMotionVertexModule, joined(shaders::kMeshMotionVertexWgsl));
        if (game != ShaderId::None && game_shaders_.at(game).motion_vertex != nullptr) {
            info.vertex.module = game_shaders_.at(game).motion_vertex;
        }
        info.vertex.entryPoint = text_view("vs_main");
        info.vertex.bufferCount = buffers.size();
        info.vertex.buffers = buffers.data();
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.frontFace = WGPUFrontFace_CW;
        info.primitive.cullMode = gpu_cull(cull);
        info.depthStencil = &depth;
        info.fragment = &fragment;
        made = wgpuDeviceCreateRenderPipeline(device_, &info);
        keep_prepass(made, cull, game, MeshPass::Motion);
        return made;
    }

    // SSAO's pipeline for a target format, made the first time a frame needs it.
    WGPURenderPipeline ssao_pipeline_for(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : ssao_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kSsaoFragmentModule, joined(shaders::kSsaoFragmentWgsl));
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kSsaoLayout);
        info.vertex.module = module(kSsaoVertexModule, joined(shaders::kSsaoVertexWgsl));
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        ssao_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    // A texture of format w x h that passes draw into and read, and copies with copy_usage.
    GpuTexture pass_texture(std::uint32_t w, std::uint32_t h, WGPUTextureFormat format,
                            WGPUTextureUsage copy_usage = WGPUTextureUsage_None,
                            std::uint32_t levels = 1) {
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_TextureBinding | copy_usage;
        if (copy_usage != WGPUTextureUsage_CopyDst) {
            info.usage |= WGPUTextureUsage_RenderAttachment;
        }
        info.size = {.width = w, .height = h, .depthOrArrayLayers = 1};
        info.format = format;
        info.mipLevelCount = levels;
        WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
        return {.texture = texture,
                .view = wgpuTextureCreateView(texture, nullptr),
                .filter = Filter::Nearest};
    }

    // Drops a texture the passes draw with once the frame is sent.
    void release_pass_texture(GpuTexture& texture) {
        if (texture.texture != nullptr) {
            forget_texture_groups(texture.view);
            pending_textures_.push_back(std::exchange(texture, {}));
        }
    }

    // The normal-roughness prepass's normals and depth at the frame's size, made again when it
    // changes.
    void prepare_prepass(std::uint32_t width, std::uint32_t height) {
        if (prepass_.normals.texture != nullptr && prepass_.width == width &&
            prepass_.height == height) {
            return;
        }
        release_prepass();
        prepass_.normals = pass_texture(width, height, kNormalFormat);
        prepass_.depth = pass_texture(width, height, kDepthFormat);
        prepass_.width = width;
        prepass_.height = height;
    }

    void release_prepass() {
        release_pass_texture(prepass_.normals);
        release_pass_texture(prepass_.depth);
        prepass_.width = 0;
        prepass_.height = 0;
    }

    // The prepass, which draws the opaque meshes' normals and depth, which SSAO, SSR and TAA
    // read, and their motion vectors into velocity, unless it is null, over kInvalidMotion where
    // invalid_motion says so (FSR 2's).
    void encode_prepass(WGPUCommandEncoder encoder, const MeshUniforms& at,
                        WGPUTextureView velocity, bool invalid_motion) {
        std::array<WGPURenderPassColorAttachment, 2> colors{};
        for (WGPURenderPassColorAttachment& color : colors) {
            color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.loadOp = WGPULoadOp_Clear;
            color.storeOp = WGPUStoreOp_Store;
            color.clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0};
        }
        colors[0].view = prepass_.normals.view;
        colors[1].view = velocity;
        if (invalid_motion) {
            colors[1].clearValue = {.r = kInvalidMotion, .g = kInvalidMotion, .b = 0.0, .a = 0.0};
        }
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view = prepass_.depth.view;
        depth.depthLoadOp = WGPULoadOp_Clear;
        depth.depthStoreOp = WGPUStoreOp_Store;
        depth.depthClearValue = 0.0F;
        WGPURenderPassDescriptor prepass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        prepass.colorAttachmentCount = velocity != nullptr ? 2 : 1;
        prepass.colorAttachments = colors.data();
        prepass.depthStencilAttachment = &depth;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &prepass);
        encode_mesh_draws(pass, at, MeshDraws::Prepass, false, false);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

    // An SSR texture's bytes a texel.
    static std::uint64_t ssr_texel_bytes(SsrFormat format) {
        switch (format) {
        case SsrFormat::RGBA8:
            return 4;
        case SsrFormat::RGBA16F:
            return 8;
        case SsrFormat::RGBA32F:
            return 16;
        case SsrFormat::R8:
            return 1;
        case SsrFormat::R32F:
            break;
        }
        return 4;
    }

    // An SSAO texture's bytes a texel.
    static std::uint64_t ssao_texel_bytes(SsaoFormat format) {
        switch (format) {
        case SsaoFormat::R16F:
            return 2;
        case SsaoFormat::RG8:
            return 2;
        case SsaoFormat::R8:
            return 1;
        case SsaoFormat::R32F:
            break;
        }
        return 4;
    }

    // ssao.hlsl's passes from the prepass to the occlusion at the frame's size, in the order plan
    // gives, their uniforms at uniforms: a frame graph whose textures come from the pool the post
    // passes share, the last pass drawing into the screen array's first layer.
    void encode_ssao(WGPUCommandEncoder encoder, const SsaoPlan& plan,
                     std::span<const std::uint32_t> uniforms) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        detail::FrameGraph graph;
        constexpr GraphResource kNone = std::numeric_limits<GraphResource>::max();
        std::array<GraphResource, kSsaoTextures> made{};
        made.fill(kNone);
        for (std::uint32_t i = 0; i < kSsaoTextures; ++i) {
            const PostSize size = plan.sizes.at(i);
            if (size.width != 0 && i != kSsaoFinal) {
                const SsaoFormat format = ssao_format(i);
                made.at(i) = graph.transient(
                    "ssao " + std::to_string(i),
                    color_shape(ssao_gpu_format(format), size, ssao_texel_bytes(format)));
            }
        }
        made.at(kSsaoFinal) = graph.import("screen");
        std::vector<WGPUTextureView> bound(graph.resource_count(), nullptr);
        bound.at(made.at(kSsaoFinal)) = screen_.layers[0];
        // A texture no pass drew (very low's skipped slices, which its interleave binds but
        // doesn't read) is left out of the graph and bound as white.
        const auto view_of = [this, &bound](GraphResource resource) {
            WGPUTextureView view = bound.at(resource);
            return view != nullptr ? view : white_.view;
        };
        std::array<bool, kSsaoTextures> written{};
        for (std::size_t i = 0; i < plan.steps.size(); ++i) {
            const SsaoStep& step = plan.steps[i];
            std::vector<GraphResource> reads;
            for (const std::uint32_t index : step.slots) {
                if (index < kSsaoTextures && written.at(index) &&
                    std::ranges::find(reads, made.at(index)) == reads.end()) {
                    reads.push_back(made.at(index));
                }
            }
            written.at(step.target) = true;
            graph.add_pass(
                {.name = "ssao " + std::string(ssao_pass_name(step.pass)),
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = {made.at(step.target)}},
                [&, step, offset = uniforms[i]](const detail::GraphContext&) {
                    std::array<WGPUBindGroupEntry, kSsaoSlots> entries{};
                    for (std::uint32_t slot = 0; slot < kSsaoSlots; ++slot) {
                        const std::uint32_t index = step.slots.at(slot);
                        WGPUTextureView view = white_.view;
                        if (index == kSsaoDepthBuffer) {
                            view = prepass_.depth.view;
                        } else if (index == kSsaoNormals) {
                            view = prepass_.normals.view;
                        } else if (index < kSsaoTextures && made.at(index) != kNone) {
                            view = view_of(made.at(index));
                        }
                        entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(slot).binding = slot;
                        entries.at(slot).textureView = view;
                    }
                    WGPUBindGroup textures = bind_group(ssao_textures_layout_, entries);
                    const bool last = step.target == kSsaoFinal;
                    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                    color.view = view_of(made.at(step.target));
                    color.loadOp = WGPULoadOp_Clear;
                    color.storeOp = WGPUStoreOp_Store;
                    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    descriptor.colorAttachmentCount = 1;
                    descriptor.colorAttachments = &color;
                    WGPURenderPassEncoder draw =
                        wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
                    wgpuRenderPassEncoderSetPipeline(
                        draw, ssao_pipeline_for(last ? kHdrFormat
                                                     : ssao_gpu_format(ssao_format(step.target))));
                    wgpuRenderPassEncoderSetBindGroup(draw, 2, textures, 0, nullptr);
                    wgpuRenderPassEncoderSetBindGroup(draw, 3, ssao_uniforms_group_, 1, &offset);
                    wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
                    wgpuRenderPassEncoderEnd(draw);
                    wgpuRenderPassEncoderRelease(draw);
                    wgpuBindGroupRelease(textures);
                });
        }
        run_graph(graph, bound, "SSAO");
    }

    // SSR's uniforms as the GPU reads them: the matrices turned, as transposed says.
    static SsrUniforms gpu_ssr_uniforms(SsrUniforms uniforms) {
        uniforms.projection = transposed(uniforms.projection);
        uniforms.inv_projection = transposed(uniforms.inv_projection);
        uniforms.reprojection = transposed(uniforms.reprojection);
        return uniforms;
    }

    // SSR's pipeline for a target format, made the first time a frame needs it.
    WGPURenderPipeline ssr_pipeline_for(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : ssr_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kSsrFragmentModule, joined(shaders::kSsrFragmentWgsl));
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kSsrLayout);
        info.vertex.module = module(kSsrVertexModule, joined(shaders::kSsrVertexWgsl));
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        ssr_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    // The trace's pipeline, which draws the reflections and their mip levels, made the first
    // time a frame needs it.
    WGPURenderPipeline ssr_trace_pipeline() {
        if (ssr_trace_pipeline_ != nullptr) {
            return ssr_trace_pipeline_;
        }
        std::array<WGPUColorTargetState, 2> colors{};
        colors[0] = WGPU_COLOR_TARGET_STATE_INIT;
        colors[0].format = ssr_gpu_format(SsrFormat::RGBA16F);
        colors[1] = WGPU_COLOR_TARGET_STATE_INIT;
        colors[1].format = ssr_gpu_format(SsrFormat::R8);
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kSsrTraceFragmentModule, joined(shaders::kSsrTraceFragmentWgsl));
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = colors.size();
        fragment.targets = colors.data();
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kSsrLayout);
        info.vertex.module = module(kSsrVertexModule, joined(shaders::kSsrVertexWgsl));
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        ssr_trace_pipeline_ = wgpuDeviceCreateRenderPipeline(device_, &info);
        return ssr_trace_pipeline_;
    }

    // The textures a frame of width x height with settings draws SSR with (those of ssr_plan,
    // and Hi-Z's and the reflections' levels with mipmaps), made again when either changes, and
    // target's frame before at SSR's size, made empty when it has none or its size changes.
    void prepare_ssr(TextureId target, std::uint32_t width, std::uint32_t height,
                     const SsrSettings& settings) {
        const SsrPlan plan = ssr_plan(settings, width, height);
        if (ssr_targets_.width != width || ssr_targets_.height != height ||
            !(ssr_targets_.settings == settings)) {
            release_ssr_targets();
            // The passes' textures are the frame graph's, made as encode_ssr runs.
            ssr_targets_.hiz_mips =
                pass_texture(plan.size.width, plan.size.height, ssr_gpu_format(ssr_format(kSsrHiz)),
                             WGPUTextureUsage_CopyDst, plan.levels);
            ssr_targets_.color_mips = pass_texture(plan.size.width, plan.size.height,
                                                   ssr_gpu_format(ssr_format(kSsrColor)),
                                                   WGPUTextureUsage_CopyDst, plan.levels);
            ssr_targets_.width = width;
            ssr_targets_.height = height;
            ssr_targets_.settings = settings;
        }
        SsrHistory& history = ssr_history(target);
        if (history.texture.texture == nullptr || history.width != plan.size.width ||
            history.height != plan.size.height) {
            release_pass_texture(history.texture);
            history = {.texture = pass_texture(plan.size.width, plan.size.height,
                                               ssr_gpu_format(SsrFormat::RGBA16F)),
                       .width = plan.size.width,
                       .height = plan.size.height,
                       .camera = {},
                       .primed = false};
        }
    }

    void release_ssr_targets() {
        release_pass_texture(ssr_targets_.hiz_mips);
        release_pass_texture(ssr_targets_.color_mips);
        ssr_targets_.width = 0;
        ssr_targets_.height = 0;
    }

    // target's frame before, made empty when it has none.
    SsrHistory& ssr_history(TextureId target) {
        for (auto& [id, history] : ssr_histories_) {
            if (id == target) {
                return history;
            }
        }
        return ssr_histories_.emplace_back(target, SsrHistory{}).second;
    }

    void forget_ssr_history(TextureId target) {
        const auto it = std::ranges::find_if(
            ssr_histories_, [&](const auto& entry) { return entry.first == target; });
        if (it == ssr_histories_.end()) {
            return;
        }
        release_pass_texture(it->second.texture);
        ssr_histories_.erase(it);
    }

    // target's history for TAA at width x height, made empty when it has none or it was drawn
    // at another size.
    void prepare_taa(TextureId target, std::uint32_t width, std::uint32_t height) {
        TaaHistory* found = find_taa_history(target);
        if (found == nullptr) {
            found = &taa_histories_.emplace_back(target, TaaHistory{}).second;
        }
        TaaHistory& history = *found;
        if (history.color[0].texture != nullptr && history.width == width &&
            history.height == height) {
            return;
        }
        release_taa_textures(history);
        history = TaaHistory{};
        for (std::size_t i = 0; i < 2; ++i) {
            // Copied from the world, for a target's first frame, and back to it after.
            history.color.at(i) = pass_texture(width, height, kHdrFormat,
                                               WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst);
            history.velocity.at(i) = pass_texture(width, height, kVelocityFormat);
        }
        history.width = width;
        history.height = height;
    }

    // target's history for TAA, or null when it has none.
    TaaHistory* find_taa_history(TextureId target) {
        for (auto& [id, history] : taa_histories_) {
            if (id == target) {
                return &history;
            }
        }
        return nullptr;
    }

    void release_taa_textures(TaaHistory& history) {
        for (GpuTexture& texture : history.color) {
            release_pass_texture(texture);
        }
        for (GpuTexture& texture : history.velocity) {
            release_pass_texture(texture);
        }
    }

    void forget_taa_history(TextureId target) {
        const auto it = std::ranges::find_if(
            taa_histories_, [&](const auto& entry) { return entry.first == target; });
        if (it == taa_histories_.end()) {
            return;
        }
        release_taa_textures(it->second);
        taa_histories_.erase(it);
    }

    // TAA's pipeline, made the first time a frame needs it.
    WGPURenderPipeline taa_pipeline() {
        if (taa_pipeline_ != nullptr) {
            return taa_pipeline_;
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kHdrFormat;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kTaaFragmentModule, shaders::kTaaFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kTaaLayout);
        info.vertex.module = module(kTaaVertexModule, shaders::kTaaVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        taa_pipeline_ = wgpuDeviceCreateRenderPipeline(device_, &info);
        return taa_pipeline_;
    }

    // TAA's pass, its uniforms at uniforms: the world, drawn with the frame's jitter, blended
    // with the history by the prepass's depth and motion vectors (the history's next texture)
    // into the history's next result, which is copied over the world; a target's first frame is
    // kept as it is. The history keeps the camera the frame was seen from without its jitter,
    // view_projection.
    void encode_taa(WGPUCommandEncoder encoder, TaaHistory& history, std::uint32_t uniforms,
                    const Mat4& view_projection) {
        const std::size_t next = 1 - history.last;
        const GpuTexture& resolved = history.color.at(next);
        if (history.primed) {
            const std::array<WGPUTextureView, kTaaSlots> views{
                forward_targets_.world.view, prepass_.depth.view, history.velocity.at(next).view,
                history.velocity.at(history.last).view, history.color.at(history.last).view};
            std::array<WGPUBindGroupEntry, kTaaSlots> entries{};
            for (std::uint32_t slot = 0; slot < kTaaSlots; ++slot) {
                entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                entries.at(slot).binding = slot;
                entries.at(slot).textureView = views.at(slot);
            }
            WGPUBindGroup textures = bind_group(taa_textures_layout_, entries);
            WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view = resolved.view;
            color.loadOp = WGPULoadOp_Clear;
            color.storeOp = WGPUStoreOp_Store;
            WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            descriptor.colorAttachmentCount = 1;
            descriptor.colorAttachments = &color;
            WGPURenderPassEncoder draw = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            wgpuRenderPassEncoderSetPipeline(draw, taa_pipeline());
            wgpuRenderPassEncoderSetBindGroup(draw, 2, textures, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(draw, 3, taa_uniforms_group_, 1, &uniforms);
            wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(draw);
            wgpuRenderPassEncoderRelease(draw);
            wgpuBindGroupRelease(textures);
        }
        WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = history.primed ? resolved.texture : forward_targets_.world.texture;
        WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        to.texture = history.primed ? forward_targets_.world.texture : resolved.texture;
        const WGPUExtent3D extent{
            .width = frame_width_, .height = frame_height_, .depthOrArrayLayers = 1};
        wgpuCommandEncoderCopyTextureToTexture(encoder, &from, &to, &extent);
        history.last = next;
        history.view_projection = view_projection;
        history.primed = true;
        ++history.frames;
    }

    // The size a frame of width x height draws its sky and meshes at: FSR 2's render size, or its
    // own.
    static std::array<std::uint32_t, 2> scene_size(const Frame& frame, std::uint32_t width,
                                                   std::uint32_t height) {
        if (frame.scene && uses_fsr2(*frame.scene)) {
            return fsr2_render_size(*frame.scene, width, height);
        }
        return {width, height};
    }

    // The textures FSR 2's passes, or FSR 3's (fsr3), draw into at sizes (the render size, then
    // the frame's) and target's frames before, made empty when it has none or they were drawn at
    // other sizes or by the other.
    void prepare_fsr2(TextureId target, const std::array<std::uint32_t, 4>& sizes, bool fsr3) {
        const std::uint32_t render_width = sizes[0];
        const std::uint32_t render_height = sizes[1];
        const std::uint32_t width = sizes[2];
        const std::uint32_t height = sizes[3];
        Fsr2Textures& t = fsr2_textures_;
        if (t.color.texture == nullptr || t.sizes != sizes || t.fsr3 != fsr3) {
            release_fsr2_textures();
            t.color =
                pass_texture(render_width, render_height, kHdrFormat, WGPUTextureUsage_CopySrc);
            t.velocity = pass_texture(render_width, render_height, kVelocityFormat);
            if (fsr3) {
                const auto [half_width, half_height] = fsr3_half_size(render_width, render_height);
                t.dilated_depth = pass_texture(render_width, render_height, kFsr3PrepareTargets[0]);
                t.dilated_motion =
                    pass_texture(render_width, render_height, kFsr3PrepareTargets[1]);
                t.farthest_depth =
                    pass_texture(render_width, render_height, kFsr3PrepareTargets[2]);
                t.farthest_half = pass_texture(half_width, half_height, kFsr3PyramidTargets[0]);
                for (std::uint32_t level = 0; level < kFsr3ShadingLevels; ++level) {
                    const auto [level_width, level_height] =
                        fsr3_level_size(render_width, render_height, level);
                    t.levels.at(level) =
                        pass_texture(level_width, level_height, kFsr3ReduceTargets[0]);
                }
                t.shading_change =
                    pass_texture(half_width, half_height, kFsr3ShadingChangeTargets[0]);
                t.masks = pass_texture(render_width, render_height, kFsr3ReactivityTargets[0]);
                t.instability =
                    pass_texture(render_width, render_height, kFsr3InstabilityTargets[1]);
                t.new_locks = pass_texture(width, height, kFsr3LockTargets[0]);
            } else {
                const auto [mip_width, mip_height] =
                    fsr2_luma_mip_size(render_width, render_height);
                t.luma_mip = pass_texture(mip_width, mip_height, kFsr2LumaTargets[0]);
                t.dilated_depth = pass_texture(render_width, render_height, kFsr2DilateTargets[0]);
                t.lock_luma = pass_texture(render_width, render_height, kFsr2DilateTargets[2]);
                t.prepared = pass_texture(render_width, render_height, kFsr2DepthClipTargets[0]);
                t.reactive = pass_texture(render_width, render_height, kFsr2DepthClipTargets[1]);
                t.new_locks = pass_texture(width, height, kFsr2LockTargets[0]);
            }
            // A word a render pixel.
            t.reconstructed_bytes = std::uint64_t{render_width} * render_height * 4;
            t.reconstructed = create_buffer(WGPUBufferUsage_Storage, t.reconstructed_bytes);
            t.sizes = sizes;
            t.fsr3 = fsr3;
        }
        Fsr2Frames* found = find_fsr2_frames(target);
        if (found == nullptr) {
            found = &fsr2_frames_.emplace_back(target, Fsr2Frames{}).second;
        }
        Fsr2Frames& frames = *found;
        if (frames.color[0].texture != nullptr && frames.sizes == sizes && frames.fsr3 == fsr3) {
            return;
        }
        release_fsr2_frames(frames);
        frames = Fsr2Frames{};
        frames.sizes = sizes;
        frames.fsr3 = fsr3;
        for (std::size_t i = 0; fsr3 && i < 2; ++i) {
            frames.color.at(i) = pass_texture(width, height, kFsr3AccumulateTargets[0]);
            frames.luma.at(i) = pass_texture(render_width, render_height, kFsr3PrepareTargets[3]);
            frames.accumulation.at(i) =
                pass_texture(render_width, render_height, kFsr3ReactivityTargets[1]);
            frames.lumas.at(i) =
                pass_texture(render_width, render_height, kFsr3InstabilityTargets[0]);
        }
        for (std::size_t i = 0; !fsr3 && i < 2; ++i) {
            frames.color.at(i) = pass_texture(width, height, kFsr2AccumulateTargets[0]);
            frames.lock_status.at(i) = pass_texture(width, height, kFsr2AccumulateTargets[1]);
            frames.luma_history.at(i) = pass_texture(width, height, kFsr2AccumulateTargets[2]);
            frames.dilated_motion.at(i) =
                pass_texture(render_width, render_height, kFsr2DilateTargets[1]);
        }
    }

    // target's frames for frame generation, or null when it has none.
    GenerationFrames* find_generation_frames(TextureId target) {
        for (auto& [id, frames] : generation_frames_) {
            if (id == target) {
                return &frames;
            }
        }
        return nullptr;
    }

    GenerationFrames& generation_frames(TextureId target) {
        if (GenerationFrames* found = find_generation_frames(target); found != nullptr) {
            return *found;
        }
        return generation_frames_.emplace_back(target, GenerationFrames{}).second;
    }

    // The frame's target's frames for frame generation when this frame's prepass draws its
    // depth and motion vectors for it, else null.
    GenerationFrames* generation_frames_drawn() {
        if (!frame_.scene || mesh_draws_.empty() || !uses_frame_generation(*frame_.scene)) {
            return nullptr;
        }
        GenerationFrames* frames = find_generation_frames(frame_.target);
        if (frames == nullptr || frames->words == nullptr) {
            return nullptr;
        }
        const bool drawn =
            uses_taa(*frame_.scene) || uses_fsr2(*frame_.scene) || frames->velocity.view != nullptr;
        return drawn ? frames : nullptr;
    }

    void release_generation_frames(GenerationFrames& frames) {
        for (WGPUBuffer* buffer : {&frames.words, &frames.atoms}) {
            if (*buffer != nullptr) {
                pending_buffers_.push_back(std::exchange(*buffer, nullptr));
            }
        }
        release_pass_texture(frames.velocity);
    }

    // target's frames for motion blur, or null when it has none.
    MotionBlurFrames* find_motion_blur_frames(TextureId target) {
        for (auto& [id, frames] : motion_blur_frames_) {
            if (id == target) {
                return &frames;
            }
        }
        return nullptr;
    }

    // target's frames at the start of a frame with motion blur, with motion vectors of their own
    // at render's size unless TAA, FSR 2 or frame generation draws them (own_motion).
    void prepare_motion_blur(TextureId target, const std::array<std::uint32_t, 2>& render,
                             bool own_motion) {
        MotionBlurFrames* frames = find_motion_blur_frames(target);
        if (frames == nullptr) {
            frames = &motion_blur_frames_.emplace_back(target, MotionBlurFrames{}).second;
        }
        if (own_motion && (frames->velocity.view == nullptr || frames->velocity_size != render)) {
            release_pass_texture(frames->velocity);
            frames->velocity = pass_texture(render[0], render[1], kVelocityFormat);
            frames->velocity_size = render;
        } else if (!own_motion) {
            release_pass_texture(frames->velocity);
        }
    }

    // The frame's target's frames for motion blur when this frame's prepass draws motion vectors
    // into them (a frame with meshes and nothing else drawing them), else null.
    MotionBlurFrames* motion_blur_frames_drawn() {
        if (!frame_.scene || mesh_draws_.empty() || !uses_motion_blur(*frame_.scene) ||
            uses_taa(*frame_.scene) || uses_fsr2(*frame_.scene) ||
            generation_frames_drawn() != nullptr) {
            return nullptr;
        }
        MotionBlurFrames* frames = find_motion_blur_frames(frame_.target);
        return frames != nullptr && frames->velocity.view != nullptr ? frames : nullptr;
    }

    // The motion vectors this frame's prepass draws, as end_frame picks them: TAA's history's next
    // texture, FSR 2's own, frame generation's or motion blur's; null when it draws none.
    WGPUTextureView prepass_motion() {
        if (!frame_.scene || mesh_draws_.empty()) {
            return nullptr;
        }
        if (uses_taa(*frame_.scene)) {
            const TaaHistory* taa = find_taa_history(frame_.target);
            return taa != nullptr ? taa->velocity.at(1 - taa->last).view : nullptr;
        }
        if (uses_fsr2(*frame_.scene)) {
            return fsr2_textures_.velocity.view;
        }
        if (const GenerationFrames* generation = generation_frames_drawn(); generation != nullptr) {
            return generation->velocity.view;
        }
        const MotionBlurFrames* blur = motion_blur_frames_drawn();
        return blur != nullptr ? blur->velocity.view : nullptr;
    }

    void forget_motion_blur_frames(TextureId target) {
        const auto it = std::ranges::find_if(
            motion_blur_frames_, [&](const auto& entry) { return entry.first == target; });
        if (it == motion_blur_frames_.end()) {
            return;
        }
        release_pass_texture(it->second.velocity);
        motion_blur_frames_.erase(it);
    }

    void forget_generation_frames(TextureId target) {
        const auto it = std::ranges::find_if(
            generation_frames_, [&](const auto& entry) { return entry.first == target; });
        if (it == generation_frames_.end()) {
            return;
        }
        release_generation_frames(it->second);
        generation_frames_.erase(it);
    }

    // frames' buffers laid out for frames drawn at render and shown at display, made again (with
    // no history) when they were laid out otherwise.
    void generation_buffers(GenerationFrames& frames, const std::array<std::uint32_t, 2>& render,
                            const std::array<std::uint32_t, 2>& display) {
        if (frames.words != nullptr && frames.layout.render == render &&
            frames.layout.display == display) {
            return;
        }
        for (WGPUBuffer* buffer : {&frames.words, &frames.atoms}) {
            if (*buffer != nullptr) {
                pending_buffers_.push_back(std::exchange(*buffer, nullptr));
            }
        }
        frames.layout = frame_generation_layout(render[0], render[1], display[0], display[1]);
        frames.fresh = true;
        frames.prepared = false;
        frames.words = create_buffer(WGPUBufferUsage_Storage,
                                     std::uint64_t{frames.layout.words} * sizeof(std::uint32_t));
        frames.atoms = create_buffer(WGPUBufferUsage_Storage,
                                     std::uint64_t{frames.layout.atoms} * sizeof(std::uint32_t));
    }

    // target's frames at the start of a frame with frame generation, drawn at render and shown
    // at display, with motion vectors of its own unless TAA or FSR 2 draws them (own_motion).
    void prepare_generation(TextureId target, const std::array<std::uint32_t, 2>& render,
                            const std::array<std::uint32_t, 2>& display, bool own_motion) {
        GenerationFrames& frames = generation_frames(target);
        generation_buffers(frames, render, display);
        if (own_motion && (frames.velocity.view == nullptr || frames.velocity_size != render)) {
            release_pass_texture(frames.velocity);
            frames.velocity = pass_texture(render[0], render[1], kVelocityFormat);
            frames.velocity_size = render;
        } else if (!own_motion) {
            release_pass_texture(frames.velocity);
        }
    }

    // Adds the uniforms of plan's dispatches, returning where each went.
    std::vector<std::uint32_t>
    add_generation_uniforms(const std::vector<FrameGenerationDispatch>& plan) {
        std::vector<std::uint32_t> at;
        at.reserve(plan.size());
        for (const FrameGenerationDispatch& dispatch : plan) {
            at.push_back(uniforms_.add(dispatch.uniforms));
        }
        return at;
    }

    // Frame generation's pipeline, made the first time it is needed.
    WGPUComputePipeline generation_pipeline() {
        if (generation_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kGenerationLayout);
            info.compute.module =
                module(kGenerationModule, joined(shaders::kFrameGenerationComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            generation_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        return generation_pipeline_;
    }

    // The pass that draws a generated frame into a target of format, made the first time it is
    // needed.
    WGPURenderPipeline generation_draw_pipeline(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : generation_draw_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module =
            module(kGenerationDrawFragmentModule, shaders::kFrameGenerationDrawFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kGenerationDrawLayout);
        info.vertex.module =
            module(kGenerationDrawVertexModule, shaders::kFrameGenerationDrawVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        generation_draw_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    // Records frame generation's dispatches over frames' buffers, each in a compute pass of its
    // own with its uniforms at at, reading source and motion (the frame, or the prepass's depth
    // and motion vectors).
    void encode_generation(WGPUCommandEncoder encoder, const GenerationFrames& frames,
                           const std::vector<FrameGenerationDispatch>& plan,
                           std::span<const std::uint32_t> at, WGPUTextureView source,
                           WGPUTextureView motion) {
        std::array<WGPUBindGroupEntry, 2> textures{};
        for (std::uint32_t slot = 0; slot < textures.size(); ++slot) {
            textures.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            textures.at(slot).binding = slot;
        }
        textures[0].textureView = source;
        textures[1].textureView = motion != nullptr ? motion : source;
        WGPUBindGroup inputs = bind_group(generation_textures_layout_, textures);
        const std::array buffers{buffer_entry(0, frames.words), buffer_entry(1, frames.atoms)};
        WGPUBindGroup outputs = bind_group(generation_storage_layout_, buffers);
        // One pass for the plan: each dispatch sees what the ones before it wrote.
        WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(compute, generation_pipeline());
        wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
        wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
        for (std::size_t i = 0; i < plan.size(); ++i) {
            const FrameGenerationDispatch& dispatch = plan[i];
            wgpuComputePassEncoderSetBindGroup(compute, 2, generation_uniforms_group_, 1, &at[i]);
            wgpuComputePassEncoderDispatchWorkgroups(compute, dispatch.groups[0],
                                                     dispatch.groups[1], dispatch.groups[2]);
        }
        wgpuComputePassEncoderEnd(compute);
        wgpuComputePassEncoderRelease(compute);
        wgpuBindGroupRelease(inputs);
        wgpuBindGroupRelease(outputs);
    }

    // A target's SDFGI frames, made at begin_frame in a frame that draws SDFGI; their buffers
    // are made when the frame plans its work.
    void prepare_sdfgi(TextureId target) {
        if (find_sdfgi_frames(target) == nullptr) {
            sdfgi_frames_.emplace_back(target, SdfgiFrames{});
        }
    }

    SdfgiFrames* find_sdfgi_frames(TextureId target) {
        for (auto& [id, frames] : sdfgi_frames_) {
            if (id == target) {
                return &frames;
            }
        }
        return nullptr;
    }

    void release_sdfgi_buffers(SdfgiFrames& frames) {
        for (WGPUBuffer& buffer : frames.buffers) {
            if (buffer != nullptr) {
                pending_buffers_.push_back(std::exchange(buffer, nullptr));
            }
        }
        frames.layout = {};
    }

    void forget_sdfgi_frames(TextureId target) {
        const auto it = std::ranges::find_if(
            sdfgi_frames_, [&](const auto& entry) { return entry.first == target; });
        if (it == sdfgi_frames_.end()) {
            return;
        }
        release_sdfgi_buffers(it->second);
        sdfgi_frames_.erase(it);
    }

    // frames' buffers for layout's cascades, none where one would hold more than the device
    // binds. Their words start cleared, and the frame that makes them makes every cascade again.
    Result<void> make_sdfgi_buffers(SdfgiFrames& frames, const SdfgiLayout& layout) {
        release_sdfgi_buffers(frames);
        const std::array<std::uint64_t, 5> words{std::uint64_t{layout.cells} * layout.cascades,
                                                 std::uint64_t{layout.fields} * layout.cascades,
                                                 std::uint64_t{layout.probes} * layout.cascades,
                                                 std::uint64_t{layout.history} * layout.cascades,
                                                 std::uint64_t{layout.scratch}};
        const std::uint64_t limit = std::min(max_storage_binding_, max_buffer_);
        for (const std::uint64_t count : words) {
            if (count * sizeof(std::uint32_t) > limit) {
                return make_error(ErrorCode::InvalidArgument,
                                  "SDFGI's " + std::to_string(layout.cascades) + " cascades of " +
                                      std::to_string(layout.size) +
                                      " cells a side need buffers of " +
                                      std::to_string(count * sizeof(std::uint32_t)) +
                                      " bytes, over the " + std::to_string(limit) +
                                      " this browser's WebGPU binds; use fewer or smaller "
                                      "cascades");
            }
        }
        for (std::size_t i = 0; i < words.size(); ++i) {
            frames.buffers.at(i) = create_buffer(
                WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst,
                std::max<std::uint64_t>(words.at(i) * sizeof(std::uint32_t), 4));
        }
        frames.layout = layout;
        return {};
    }

    // SDFGI's passes' pipelines, made the first time they are needed.
    WGPUComputePipeline sdfgi_pipeline() {
        if (sdfgi_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kSdfgiLayout);
            info.compute.module = module(kSdfgiModule, joined(shaders::kSdfgiComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            sdfgi_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        return sdfgi_pipeline_;
    }

    WGPUComputePipeline sdfgi_voxelize_pipeline() {
        if (sdfgi_voxelize_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kSdfgiVoxelizeLayout);
            info.compute.module =
                module(kSdfgiVoxelizeModule, joined(shaders::kSdfgiVoxelizeComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            sdfgi_voxelize_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        return sdfgi_voxelize_pipeline_;
    }

    WGPURenderPipeline sdfgi_gather_pipeline() {
        if (sdfgi_gather_pipeline_ == nullptr) {
            std::array<WGPUColorTargetState, 2> colors{};
            for (WGPUColorTargetState& color : colors) {
                color = WGPU_COLOR_TARGET_STATE_INIT;
                color.format = kHdrFormat;
            }
            WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
            fragment.module = module(kSdfgiGatherFragmentModule, shaders::kSdfgiGatherFragmentWgsl);
            fragment.entryPoint = text_view("fs_main");
            fragment.targetCount = colors.size();
            fragment.targets = colors.data();
            WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kSdfgiGatherLayout);
            info.vertex.module = module(kSdfgiGatherVertexModule, shaders::kSdfgiGatherVertexWgsl);
            info.vertex.entryPoint = text_view("vs_main");
            info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
            info.primitive.cullMode = WGPUCullMode_None;
            info.fragment = &fragment;
            sdfgi_gather_pipeline_ = wgpuDeviceCreateRenderPipeline(device_, &info);
        }
        return sdfgi_gather_pipeline_;
    }

    // Plans the frame's SDFGI work as update_sdfgi does it, with its uniforms: the cascades moved
    // with the camera, the draws voxelized into those that need it, their distance fields, light
    // and probes, then the gather from the jittered view_projection the prepass draws with.
    // False, with the frame drawn without it, where it couldn't.
    bool plan_sdfgi(const Scene3D& scene, const MeshSceneUniforms& lights,
                    const Mat4& view_projection) {
        SdfgiFrames* frames = find_sdfgi_frames(frame_.target);
        if (frames == nullptr) {
            return false;
        }
        // What the cells are made of: the frame's draws, keyed as the GPU device keys them.
        std::vector<MeshSurfaceUniforms> surfaces;
        std::vector<MeshInstanceUniforms> instances;
        surfaces.reserve(mesh_draws_.size());
        instances.reserve(mesh_draws_.size());
        std::uint64_t key = 0xCBF29CE484222325ULL;
        const auto hash = [&key](const auto& value) {
            std::array<unsigned char, sizeof(value)> bytes{};
            std::memcpy(bytes.data(), &value, sizeof(value));
            for (const unsigned char byte : bytes) {
                key ^= byte;
                key *= 0x100000001B3ULL;
            }
        };
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            const MeshDraw& draw = mesh_draws_[i];
            const MeshBatch& batch = mesh_batches_[i];
            surfaces.push_back(traced_surface(mesh_surface_uniforms(draw.material, draw.layers)));
            instances.push_back(mesh_instance_uniforms(draw.transform, draw.material));
            hash(draw.mesh);
            hash(batch.version);
            hash(batch.range.first);
            hash(batch.range.count);
            hash(draw.transform);
            hash(draw.shadows);
            hash(surfaces.back());
            hash(instances.back().uv1);
            for (std::size_t slot = 0; slot < 5; ++slot) {
                hash(reinterpret_cast<std::uintptr_t>(batch.bindings.at(slot).first));
                hash(reinterpret_cast<std::uintptr_t>(batch.bindings.at(slot).second));
            }
        }
        const Float3 eye{lights.camera[0], lights.camera[1], lights.camera[2]};
        const SdfgiFramePlan plan = plan_sdfgi_frame(frames->state, scene, eye, key);
        const SdfgiLayout layout = sdfgi_layout(static_cast<std::uint32_t>(plan.cascades.size()),
                                                plan.size, plan.history_size);
        if (layout != frames->layout) {
            // A new layout comes with cascades made again (plan_sdfgi_frame), which clear and
            // write everything they read.
            if (auto made = make_sdfgi_buffers(*frames, layout); !made) {
                if (!sdfgi_failure_logged_) {
                    log::warn("SDFGI couldn't start; the frame draws without it",
                              {{"error", made.error().message}});
                    sdfgi_failure_logged_ = true;
                }
                frames->state = {};
                return false;
            }
        }
        // The lights and the environment the probes' rays take where they leave the cascades,
        // the sky's from the radiance cube the meshes sample.
        const std::vector<SdfgiLight> sdfgi_lit = sdfgi_lights(scene, plan.y_mult);
        const PathScene path = build_path_scene(scene, {}, 1, 1, {});
        SdfgiWork work;
        work.frames = frames;
        work.radiance = radiance_used(scene);
        const SdfgiEnvironment environment{.ambient = path.ambient,
                                           .sky = path.environment_sky && work.radiance,
                                           .to_sky = path.to_sky,
                                           .sky_energy = lights.sky[2],
                                           .sky_share = path.sky_share};
        const std::vector<std::uint32_t> items =
            sdfgi_items(frames->state, layout, std::span<const SdfgiLight>(sdfgi_lit));
        upload_storage(sdfgi_items_, std::as_bytes(std::span(items)));
        work.steps = sdfgi_steps(frames->state, plan, layout,
                                 static_cast<std::uint32_t>(sdfgi_lit.size()), environment);
        work.uniforms.assign(work.steps.size(), 0);
        work.voxelized.resize(work.steps.size());
        for (std::size_t s = 0; s < work.steps.size(); ++s) {
            const SdfgiStep& step = work.steps[s];
            if (step.kind == SdfgiStep::Kind::Dispatch) {
                work.uniforms[s] = uniforms_.add(step.uniforms);
                continue;
            }
            if (step.kind != SdfgiStep::Kind::Voxelize) {
                continue;
            }
            for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                const MeshDraw& draw = mesh_draws_[i];
                const IndexRange& range = mesh_batches_[i].range;
                const std::uint64_t threads = std::uint64_t{range.count / 3} * layout.size;
                if (draw.shadows == ShadowCasting::ShadowsOnly || threads == 0 ||
                    threads > std::numeric_limits<std::uint32_t>::max()) {
                    continue;
                }
                const std::array<std::uint32_t, 2> groups =
                    sdfgi_groups(static_cast<std::uint32_t>(threads));
                if (groups[1] > kMaxWorkgroups) {
                    continue;
                }
                const SdfgiVoxelizeUniforms uniforms = sdfgi_voxelize_uniforms(
                    step, draw.transform, instances[i].normal_model, surfaces[i], instances[i].uv1,
                    range.first, range.count);
                work.voxelized[s].push_back(
                    {.draw = i, .uniforms = uniforms_.add(uniforms), .groups = groups});
            }
        }
        work.gather = uniforms_.add(sdfgi_gather_uniforms(
            frames->state, eye,
            ray_shadow_frame(scene, view_projection, scene_width_, scene_height_)));
        sdfgi_work_ = std::move(work);
        return true;
    }

    // Records the frame's SDFGI work after the prepass: each dispatch in a compute pass of its
    // own, so each sees what the one before wrote; the draws voxelized in one pass, as atomic
    // adds sum in any order; the new cells copied in; then each pixel's ambient light and
    // reflections gathered into the screen array's layers 5 and 6, as run_sdfgi.
    void encode_sdfgi(WGPUCommandEncoder encoder, const SdfgiWork& work) {
        const std::array<WGPUBuffer, 5>& buffers = work.frames->buffers;
        const auto at = [&](SdfgiBuffer buffer) {
            return buffers.at(static_cast<std::size_t>(buffer));
        };
        const SdfgiLayout& layout = work.frames->layout;
        std::array<WGPUBindGroupEntry, 3> input_entries{};
        input_entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
        input_entries[0].binding = 0;
        input_entries[0].textureView = work.radiance ? radiance_.filtered.view : no_radiance_.view;
        input_entries[1] = buffer_entry(1, sdfgi_items_.buffer, sdfgi_items_.capacity);
        input_entries[2] = WGPU_BIND_GROUP_ENTRY_INIT;
        input_entries[2].binding = kSamplerBinding;
        input_entries[2].sampler = radiance_sampler_;
        WGPUBindGroup inputs = bind_group(sdfgi_inputs_layout_, input_entries);
        // The shader's order: cells, fields, probes, scratch, history.
        const std::array outputs_entries{
            buffer_entry(0, at(SdfgiBuffer::Cells)), buffer_entry(1, at(SdfgiBuffer::Fields)),
            buffer_entry(2, at(SdfgiBuffer::Probes)), buffer_entry(3, at(SdfgiBuffer::Scratch)),
            buffer_entry(4, at(SdfgiBuffer::History))};
        WGPUBindGroup outputs = bind_group(sdfgi_buffers_layout_, outputs_entries);
        const std::array sums_entries{buffer_entry(0, at(SdfgiBuffer::Scratch))};
        WGPUBindGroup sums = bind_group(sdfgi_sums_layout_, sums_entries);
        std::vector<WGPUBindGroup> made;
        const std::uint64_t n = layout.cell_count();
        // Steps between buffer copies share a compute pass, each dispatch seeing what the ones
        // before it wrote.
        WGPUComputePassEncoder compute = nullptr;
        const auto open_pass = [&compute, encoder] {
            if (compute == nullptr) {
                compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
            }
        };
        const auto end_pass = [&compute] {
            if (compute != nullptr) {
                wgpuComputePassEncoderEnd(compute);
                wgpuComputePassEncoderRelease(compute);
                compute = nullptr;
            }
        };
        for (std::size_t s = 0; s < work.steps.size(); ++s) {
            const SdfgiStep& step = work.steps[s];
            switch (step.kind) {
            case SdfgiStep::Kind::Dispatch: {
                open_pass();
                wgpuComputePassEncoderSetPipeline(compute, sdfgi_pipeline());
                wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
                wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
                wgpuComputePassEncoderSetBindGroup(compute, 2, sdfgi_uniforms_group_, 1,
                                                   &work.uniforms[s]);
                const std::array<std::uint32_t, 2> groups = sdfgi_groups(step.uniforms.step[3]);
                wgpuComputePassEncoderDispatchWorkgroups(compute, groups[0], groups[1], 1);
                break;
            }
            case SdfgiStep::Kind::Voxelize: {
                open_pass();
                wgpuComputePassEncoderSetPipeline(compute, sdfgi_voxelize_pipeline());
                wgpuComputePassEncoderSetBindGroup(compute, 1, sums, 0, nullptr);
                for (const SdfgiVoxelizeDraw& voxelized : work.voxelized[s]) {
                    const MeshBatch& batch = mesh_batches_[voxelized.draw];
                    // The albedo and emission textures, white where a draw has none.
                    std::array<WGPUBindGroupEntry, 6> entries{};
                    for (std::uint32_t slot = 0; slot < 2; ++slot) {
                        const auto& [view, sampler] = batch.bindings.at(slot == 0 ? 0 : 3);
                        entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(slot).binding = slot;
                        entries.at(slot).textureView = view;
                        entries.at(4 + slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(4 + slot).binding = kSamplerBinding + slot;
                        entries.at(4 + slot).sampler = sampler;
                    }
                    entries[2] = buffer_entry(2, batch.vertices);
                    entries[3] = buffer_entry(3, batch.indices);
                    WGPUBindGroup draw_inputs = bind_group(sdfgi_voxelize_inputs_layout_, entries);
                    made.push_back(draw_inputs);
                    wgpuComputePassEncoderSetBindGroup(compute, 0, draw_inputs, 0, nullptr);
                    wgpuComputePassEncoderSetBindGroup(compute, 2, sdfgi_voxelize_uniforms_group_,
                                                       1, &voxelized.uniforms);
                    wgpuComputePassEncoderDispatchWorkgroups(compute, voxelized.groups[0],
                                                             voxelized.groups[1], 1);
                }
                break;
            }
            case SdfgiStep::Kind::CopyCells: {
                // The new cells, which the resolve wrote over the cascade's field, into its cells.
                end_pass();
                constexpr std::uint64_t kWord = sizeof(std::uint32_t);
                wgpuCommandEncoderCopyBufferToBuffer(
                    encoder, at(SdfgiBuffer::Fields),
                    std::uint64_t{step.cascade} * layout.fields * kWord, at(SdfgiBuffer::Cells),
                    std::uint64_t{step.cascade} * layout.cells * kWord, n * 2 * kWord);
                break;
            }
            }
        }
        end_pass();
        // The gather: each pixel the prepass drew takes the cascades' light.
        const std::array read_entries{buffer_entry(0, at(SdfgiBuffer::Cells)),
                                      buffer_entry(1, at(SdfgiBuffer::Fields)),
                                      buffer_entry(2, at(SdfgiBuffer::Probes)),
                                      buffer_entry(3, sdfgi_items_.buffer, sdfgi_items_.capacity)};
        WGPUBindGroup read = bind_group(sdfgi_gather_buffers_layout_, read_entries);
        std::array<WGPUBindGroupEntry, 2> prepass{};
        for (std::uint32_t slot = 0; slot < 2; ++slot) {
            prepass.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            prepass.at(slot).binding = slot;
        }
        prepass[0].textureView = prepass_.depth.view;
        prepass[1].textureView = prepass_.normals.view;
        WGPUBindGroup textures = bind_group(sdfgi_gather_textures_layout_, prepass);
        std::array<WGPURenderPassColorAttachment, 2> colors{};
        for (std::size_t i = 0; i < colors.size(); ++i) {
            colors.at(i) = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            colors.at(i).view = screen_.layers.at(5 + i);
            colors.at(i).loadOp = WGPULoadOp_Clear;
            colors.at(i).storeOp = WGPUStoreOp_Store;
            colors.at(i).clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0};
        }
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = colors.size();
        descriptor.colorAttachments = colors.data();
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, sdfgi_gather_pipeline());
        wgpuRenderPassEncoderSetBindGroup(pass, 0, read, 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(pass, 2, textures, 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(pass, 3, sdfgi_gather_uniforms_group_, 1, &work.gather);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        for (WGPUBindGroup group : made) {
            wgpuBindGroupRelease(group);
        }
        for (WGPUBindGroup group : {inputs, outputs, sums, read, textures}) {
            wgpuBindGroupRelease(group);
        }
    }

    // Counts a frame drawn into the frame's target for frame generation, when the target keeps
    // frames for it: one that drew no prepass for it is still, moved as its camera turned.
    void count_generated_frame() {
        GenerationFrames* frames = find_generation_frames(frame_.target);
        if (frames == nullptr) {
            return;
        }
        ++frames->frames;
        const Scene3D* scene = frame_.scene ? &*frame_.scene : nullptr;
        if (frames->prepared_now) {
            frames->prepared = true;
        } else {
            const Mat4 view_projection =
                scene != nullptr ? multiply(scene->projection, scene->camera) : kNoCamera;
            frames->prepared = false;
            frames->still_reprojection = reprojection(
                view_projection, frames->primed ? frames->view_projection : view_projection);
            frames->camera =
                frame_generation_camera(scene != nullptr ? scene->projection : kNoCamera);
        }
        frames->prepared_now = false;
        frames->primed = scene != nullptr;
        if (scene != nullptr) {
            frames->view_projection = multiply(scene->projection, scene->camera);
        }
    }

    // target's froxel buffers for a volume of size, made at the start of a frame with
    // volumetric fog.
    void prepare_volumetric_fog(TextureId target, const std::array<std::uint32_t, 3>& size) {
        FogFrames* found = find_fog_frames(target);
        if (found == nullptr) {
            found = &fog_frames_.emplace_back(target, FogFrames{}).second;
        }
        FogFrames& frames = *found;
        if (frames.fog != nullptr && frames.size == size) {
            return;
        }
        release_fog_frames(frames);
        frames = FogFrames{};
        frames.bytes = std::uint64_t{size[0]} * size[1] * size[2] * sizeof(Float4);
        for (WGPUBuffer* slot :
             {frames.density.data(), &frames.density[1], &frames.scratch, &frames.fog}) {
            *slot = create_buffer(WGPUBufferUsage_Storage, frames.bytes);
        }
        frames.size = size;
    }

    // target's volumetric fog, or null when it has none.
    FogFrames* find_fog_frames(TextureId target) {
        for (auto& [id, frames] : fog_frames_) {
            if (id == target) {
                return &frames;
            }
        }
        return nullptr;
    }

    void release_fog_frames(FogFrames& frames) {
        for (WGPUBuffer* buffer :
             {frames.density.data(), &frames.density[1], &frames.scratch, &frames.fog}) {
            if (*buffer != nullptr) {
                pending_buffers_.push_back(std::exchange(*buffer, nullptr));
            }
        }
    }

    void forget_fog_frames(TextureId target) {
        const auto it = std::ranges::find_if(
            fog_frames_, [&](const auto& entry) { return entry.first == target; });
        if (it == fog_frames_.end()) {
            return;
        }
        release_fog_frames(it->second);
        fog_frames_.erase(it);
    }

    // Volumetric fog's pipeline, made the first time a frame needs it.
    WGPUComputePipeline fog_pipeline() {
        if (fog_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kFogLayout);
            info.compute.module = module(kFogModule, joined(shaders::kVolumetricFogComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            fog_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        return fog_pipeline_;
    }

    // The pipeline drawing the sky through the fog over a target of format, blended ONE,
    // SRC_ALPHA and keeping the target's alpha, made the first time a frame needs it.
    WGPURenderPipeline fog_sky_pipeline_for(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : fog_sky_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
        blend.color = {.operation = WGPUBlendOperation_Add,
                       .srcFactor = WGPUBlendFactor_One,
                       .dstFactor = WGPUBlendFactor_SrcAlpha};
        blend.alpha = {.operation = WGPUBlendOperation_Add,
                       .srcFactor = WGPUBlendFactor_Zero,
                       .dstFactor = WGPUBlendFactor_One};
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        color.blend = &blend;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kFogSkyFragmentModule, shaders::kVolumetricFogSkyFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_False;
        depth.depthCompare = WGPUCompareFunction_Always;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kFogSkyLayout);
        info.vertex.module = module(kFogSkyVertexModule, shaders::kVolumetricFogSkyVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.depthStencil = &depth;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        fog_sky_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    // Volumetric fog's passes, their uniforms at at.fog: the density, written over the frame
    // before's, which it reprojects; the blur across, then down, into the other density buffer;
    // the gathering into the fog.
    void encode_volumetric_fog(WGPUCommandEncoder encoder, const MeshUniforms& at) {
        FogFrames& frames = *at.fog_frames;
        const Scene3D& scene = *frame_.scene;
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
        // Whether the fog takes VoxelGIs' light, as volumetric_fog_uniforms counts them.
        const bool voxel_gis = scene.volumetric_fog.gi_inject > 0.001F &&
                               scene.volumetric_fog.voxel_gi_atlas != TextureId::None &&
                               !scene.volumetric_fog.voxel_gis.empty();
        const auto pass = [&](FogPass which, WGPUBuffer source, WGPUBuffer target,
                              std::uint32_t depth) {
            std::array<WGPUBindGroupEntry, 10> entries{};
            for (std::uint32_t slot = 0; slot < 4; ++slot) {
                entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                entries.at(slot).binding = slot;
            }
            entries[0].textureView = shadow_plan_->directional_size != 0
                                         ? shadow_atlases_[0].gpu.view
                                         : no_shadows_.view;
            entries[1].textureView =
                shadow_plan_->positional_size != 0 ? shadow_atlases_[1].gpu.view : no_shadows_.view;
            entries[2].textureView =
                radiance_used(scene) ? radiance_.filtered.view : no_radiance_.view;
            const auto [voxel_gi, voxel_gi_sampler] =
                binding(voxel_gis ? scene.volumetric_fog.voxel_gi_atlas : TextureId::None, false);
            entries[3].textureView = voxel_gi;
            entries[4] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[4].binding = kSamplerBinding + 2;
            entries[4].sampler = radiance_sampler_;
            entries[5] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[5].binding = kSamplerBinding + 3;
            entries[5].sampler = voxel_gi_sampler;
            entries[6] = buffer_entry(4, cluster_lights_.buffer, cluster_lights_.capacity);
            entries[7] = buffer_entry(5, cluster_cells_.buffer, cluster_cells_.capacity);
            entries[8] = buffer_entry(6, fog_items_.buffer, fog_items_.capacity);
            entries[9] = buffer_entry(7, source, frames.bytes);
            WGPUBindGroup inputs = bind_group(fog_textures_layout_, entries);
            const std::array output{buffer_entry(0, target, frames.bytes)};
            WGPUBindGroup outputs = bind_group(fog_output_layout_, output);
            const std::array offsets{at.fog.at(static_cast<std::size_t>(which)), at.shadows};
            WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
            wgpuComputePassEncoderSetPipeline(compute, fog_pipeline());
            wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 2, fog_uniforms_group_, offsets.size(),
                                               offsets.data());
            wgpuComputePassEncoderDispatchWorkgroups(
                compute, (frames.size[0] + kFogThreads - 1) / kFogThreads,
                (frames.size[1] + kFogThreads - 1) / kFogThreads, depth);
            wgpuComputePassEncoderEnd(compute);
            wgpuComputePassEncoderRelease(compute);
            wgpuBindGroupRelease(inputs);
            wgpuBindGroupRelease(outputs);
        };
        pass(FogPass::Density, frames.density.at(last), frames.density.at(next), frames.size[2]);
        WGPUBuffer gathered = frames.density.at(next);
        if (scene.volumetric_fog.settings.use_filter) {
            pass(FogPass::FilterX, frames.density.at(next), frames.scratch, frames.size[2]);
            pass(FogPass::FilterY, frames.scratch, frames.density.at(last), frames.size[2]);
            gathered = frames.density.at(last);
        }
        pass(FogPass::Integrate, gathered, frames.fog, 1);
        frames.last = next;
    }

    // target's frames before for FSR 2, or null when it has none.
    Fsr2Frames* find_fsr2_frames(TextureId target) {
        for (auto& [id, frames] : fsr2_frames_) {
            if (id == target) {
                return &frames;
            }
        }
        return nullptr;
    }

    void release_fsr2_frames(Fsr2Frames& frames) {
        for (std::array<GpuTexture, 2>* pair :
             {&frames.color, &frames.lock_status, &frames.luma_history, &frames.dilated_motion,
              &frames.luma, &frames.accumulation, &frames.lumas}) {
            for (GpuTexture& texture : *pair) {
                release_pass_texture(texture);
            }
        }
    }

    void forget_fsr2_frames(TextureId target) {
        const auto it = std::ranges::find_if(
            fsr2_frames_, [&](const auto& entry) { return entry.first == target; });
        if (it == fsr2_frames_.end()) {
            return;
        }
        release_fsr2_frames(it->second);
        fsr2_frames_.erase(it);
    }

    void release_fsr2_textures() {
        Fsr2Textures& t = fsr2_textures_;
        for (GpuTexture* texture :
             {&t.color, &t.velocity, &t.luma_mip, &t.dilated_depth, &t.lock_luma, &t.prepared,
              &t.reactive, &t.new_locks, &t.dilated_motion, &t.farthest_depth, &t.farthest_half,
              &t.levels[0], &t.levels[1], &t.levels[2], &t.shading_change, &t.masks,
              &t.instability}) {
            release_pass_texture(*texture);
        }
        if (t.reconstructed != nullptr) {
            pending_buffers_.push_back(std::exchange(t.reconstructed, nullptr));
        }
        t.reconstructed_bytes = 0;
        t.sizes = {};
    }

    // FSR 2's pipeline for a pass, made the first time a frame needs it.
    WGPURenderPipeline fsr2_pipeline(Fsr2Pass which) {
        const auto index = static_cast<std::size_t>(which);
        WGPURenderPipeline& made = fsr2_pipelines_.at(index);
        if (made != nullptr) {
            return made;
        }
        const Fsr2PassCode pass = fsr2_pass_code(which);
        std::array<WGPUColorTargetState, 3> colors{};
        for (std::size_t target = 0; target < pass.targets.size(); ++target) {
            colors.at(target) = WGPU_COLOR_TARGET_STATE_INIT;
            colors.at(target).format = pass.targets[target];
        }
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kFsr2Modules + (2 * index) + 1, pass.fragment);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = pass.targets.size();
        fragment.targets = colors.data();
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kFsr2Layout + index);
        info.vertex.module = module(kFsr2Modules + (2 * index), pass.vertex);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        made = wgpuDeviceCreateRenderPipeline(device_, &info);
        return made;
    }

    // The reconstruct pass's pipeline, made the first time a frame needs it.
    WGPUComputePipeline fsr2_reconstruct_pipeline() {
        if (fsr2_reconstruct_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kFsr2ReconstructLayout);
            info.compute.module =
                module(kFsr2ReconstructModule, joined(shaders::kFsr2ReconstructComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            fsr2_reconstruct_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        return fsr2_reconstruct_;
    }

    // Clears a texture the frame draws into to transparent black.
    // Clears a texture to value in its first two channels and 0 in the others.
    static void clear_texture(WGPUCommandEncoder encoder, WGPUTextureView view,
                              double value = 0.0) {
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = {.r = value, .g = value, .b = 0.0, .a = 0.0};
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

    // FSR 2's passes, their uniforms at uniforms (the passes', then the reconstruct pass's two
    // steps'): the world, drawn at the render size with jitter, upscaled by the depth buffer, the
    // prepass's motion vectors and the target's frames before into the clustered renderer's world
    // at the frame's size, which the post passes read. The frames before keep the camera the frame
    // was seen from without its jitter, view_projection; a reset frame starts them at 0, as the
    // software device's.
    void encode_fsr2(WGPUCommandEncoder encoder, Fsr2Frames& frames,
                     const std::array<std::uint32_t, 5>& uniforms, const Mat4& view_projection,
                     const std::array<float, 2>& jitter) {
        if (frames.fsr3) {
            encode_fsr3(encoder, frames, uniforms, view_projection, jitter);
            return;
        }
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
        if (frames.clock.frames == 0) {
            for (const GpuTexture* texture :
                 {&frames.color.at(last), &frames.lock_status.at(last),
                  &frames.luma_history.at(last), &frames.dilated_motion.at(last)}) {
                clear_texture(encoder, texture->view);
            }
        }
        const Fsr2Textures& t = fsr2_textures_;
        // The depth clip pass's reconstructed depths.
        const std::array reconstructed{buffer_entry(0, t.reconstructed, t.reconstructed_bytes)};
        const auto pass = [&](Fsr2Pass which, std::initializer_list<WGPUTextureView> targets,
                              std::initializer_list<WGPUTextureView> sources) {
            const auto index = static_cast<std::size_t>(which);
            std::array<WGPUBindGroupEntry, 8> entries{};
            std::size_t bound = 0;
            for (WGPUTextureView source : sources) {
                WGPUBindGroupEntry& entry = entries.at(bound);
                entry = WGPU_BIND_GROUP_ENTRY_INIT;
                entry.binding = static_cast<std::uint32_t>(bound++);
                entry.textureView = source;
            }
            WGPUBindGroup textures =
                bind_group(fsr2_textures_layouts_.at(index),
                           std::span<const WGPUBindGroupEntry>(entries.data(), bound));
            std::array<WGPURenderPassColorAttachment, 3> colors{};
            std::size_t count = 0;
            for (WGPUTextureView target : targets) {
                WGPURenderPassColorAttachment& color = colors.at(count++);
                color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                color.view = target;
                color.loadOp = WGPULoadOp_Clear;
                color.storeOp = WGPUStoreOp_Store;
            }
            WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            descriptor.colorAttachmentCount = count;
            descriptor.colorAttachments = colors.data();
            WGPURenderPassEncoder draw = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            wgpuRenderPassEncoderSetPipeline(draw, fsr2_pipeline(which));
            WGPUBindGroup storage = nullptr;
            if (which == Fsr2Pass::DepthClip) {
                storage = bind_group(fsr2_storage_layout_, reconstructed);
                wgpuRenderPassEncoderSetBindGroup(draw, 0, storage, 0, nullptr);
            }
            wgpuRenderPassEncoderSetBindGroup(draw, 2, textures, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(draw, 3, fsr2_uniforms_group_, 1, uniforms.data());
            wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(draw);
            wgpuRenderPassEncoderRelease(draw);
            wgpuBindGroupRelease(textures);
            if (storage != nullptr) {
                wgpuBindGroupRelease(storage);
            }
        };
        pass(Fsr2Pass::Luma, {t.luma_mip.view}, {t.color.view});
        pass(Fsr2Pass::Dilate,
             {t.dilated_depth.view, frames.dilated_motion.at(next).view, t.lock_luma.view},
             {depth_.view, t.velocity.view, t.color.view});
        // The reconstruct pass clears the depths, then scatters them.
        std::array<WGPUBindGroupEntry, 2> dilated{};
        for (std::uint32_t slot = 0; slot < dilated.size(); ++slot) {
            dilated.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            dilated.at(slot).binding = slot;
        }
        dilated[0].textureView = t.dilated_depth.view;
        dilated[1].textureView = frames.dilated_motion.at(next).view;
        WGPUBindGroup inputs = bind_group(fsr2_compute_textures_layout_, dilated);
        WGPUBindGroup outputs = bind_group(fsr2_compute_storage_layout_, reconstructed);
        WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(compute, fsr2_reconstruct_pipeline());
        wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
        wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
        for (std::size_t step = 0; step < 2; ++step) {
            wgpuComputePassEncoderSetBindGroup(compute, 2, fsr2_compute_uniforms_group_, 1,
                                               &uniforms.at(1 + step));
            wgpuComputePassEncoderDispatchWorkgroups(
                compute, (scene_width_ + kFsr2Threads - 1) / kFsr2Threads,
                (scene_height_ + kFsr2Threads - 1) / kFsr2Threads, 1);
        }
        wgpuComputePassEncoderEnd(compute);
        wgpuComputePassEncoderRelease(compute);
        wgpuBindGroupRelease(inputs);
        wgpuBindGroupRelease(outputs);
        pass(Fsr2Pass::DepthClip, {t.prepared.view, t.reactive.view},
             {frames.dilated_motion.at(next).view, t.dilated_depth.view, t.color.view,
              frames.dilated_motion.at(last).view, t.velocity.view, depth_.view});
        pass(Fsr2Pass::Lock, {t.new_locks.view}, {t.lock_luma.view});
        pass(Fsr2Pass::Accumulate,
             {frames.color.at(next).view, frames.lock_status.at(next).view,
              frames.luma_history.at(next).view},
             {frames.dilated_motion.at(next).view, t.prepared.view, t.reactive.view,
              frames.color.at(last).view, frames.lock_status.at(last).view, t.new_locks.view,
              t.luma_mip.view, frames.luma_history.at(last).view});
        pass(Fsr2Pass::Rcas, {forward_targets_.world.view}, {frames.color.at(next).view});
        frames.last = next;
        frames.view_projection = view_projection;
    }

    // FSR 3's pipeline for a pass, made the first time a frame needs it.
    WGPURenderPipeline fsr3_pipeline(Fsr3Pass which) {
        const auto index = static_cast<std::size_t>(which);
        WGPURenderPipeline& made = fsr3_pipelines_.at(index);
        if (made != nullptr) {
            return made;
        }
        const Fsr2PassCode pass = fsr3_pass_code(which);
        std::array<WGPUColorTargetState, 4> colors{};
        for (std::size_t target = 0; target < pass.targets.size(); ++target) {
            colors.at(target) = WGPU_COLOR_TARGET_STATE_INIT;
            colors.at(target).format = pass.targets[target];
        }
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kFsr3Modules + (2 * index) + 1, pass.fragment);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = pass.targets.size();
        fragment.targets = colors.data();
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kFsr3Layout + index);
        info.vertex.module = module(kFsr3Modules + (2 * index), pass.vertex);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        made = wgpuDeviceCreateRenderPipeline(device_, &info);
        return made;
    }

    // FSR 3's reconstruct pass's pipeline, made the first time a frame needs it.
    WGPUComputePipeline fsr3_reconstruct_pipeline() {
        if (fsr3_reconstruct_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kFsr3ReconstructLayout);
            info.compute.module =
                module(kFsr3ReconstructModule, joined(shaders::kFsr3ReconstructComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            fsr3_reconstruct_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        return fsr3_reconstruct_;
    }

    // FSR 3's passes, in the order run_fsr3 runs them, as encode_fsr2 encodes FSR 2's, their
    // uniforms at uniforms (the passes', the reconstruct pass's two steps', then the reduce pass's
    // two levels'). The frames before keep the frame's jitter too, which the next reads.
    void encode_fsr3(WGPUCommandEncoder encoder, Fsr2Frames& frames,
                     const std::array<std::uint32_t, 5>& uniforms, const Mat4& view_projection,
                     const std::array<float, 2>& jitter) {
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
        if (frames.clock.frames == 0) {
            for (const GpuTexture* texture :
                 {&frames.color.at(last), &frames.luma.at(last), &frames.accumulation.at(last),
                  &frames.lumas.at(last)}) {
                clear_texture(encoder, texture->view);
            }
        }
        const Fsr2Textures& t = fsr2_textures_;
        // The reactivity pass's reconstructed depths.
        const std::array reconstructed{buffer_entry(0, t.reconstructed, t.reconstructed_bytes)};
        const auto draw = [&](WGPURenderPipeline pipeline, WGPUBindGroupLayout layout,
                              WGPUBindGroup uniforms_group, std::uint32_t offset,
                              std::initializer_list<WGPUTextureView> targets,
                              std::initializer_list<WGPUTextureView> sources, bool storage) {
            std::array<WGPUBindGroupEntry, 8> entries{};
            std::size_t bound = 0;
            for (WGPUTextureView source : sources) {
                WGPUBindGroupEntry& entry = entries.at(bound);
                entry = WGPU_BIND_GROUP_ENTRY_INIT;
                entry.binding = static_cast<std::uint32_t>(bound++);
                entry.textureView = source;
            }
            WGPUBindGroup textures =
                bind_group(layout, std::span<const WGPUBindGroupEntry>(entries.data(), bound));
            std::array<WGPURenderPassColorAttachment, 4> colors{};
            std::size_t count = 0;
            for (WGPUTextureView target : targets) {
                WGPURenderPassColorAttachment& color = colors.at(count++);
                color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                color.view = target;
                color.loadOp = WGPULoadOp_Clear;
                color.storeOp = WGPUStoreOp_Store;
            }
            WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            descriptor.colorAttachmentCount = count;
            descriptor.colorAttachments = colors.data();
            WGPURenderPassEncoder render = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
            wgpuRenderPassEncoderSetPipeline(render, pipeline);
            WGPUBindGroup storage_group = nullptr;
            if (storage) {
                storage_group = bind_group(fsr2_storage_layout_, reconstructed);
                wgpuRenderPassEncoderSetBindGroup(render, 0, storage_group, 0, nullptr);
            }
            wgpuRenderPassEncoderSetBindGroup(render, 2, textures, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(render, 3, uniforms_group, 1, &offset);
            wgpuRenderPassEncoderDraw(render, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(render);
            wgpuRenderPassEncoderRelease(render);
            wgpuBindGroupRelease(textures);
            if (storage_group != nullptr) {
                wgpuBindGroupRelease(storage_group);
            }
        };
        const auto pass = [&](Fsr3Pass which, std::initializer_list<WGPUTextureView> targets,
                              std::initializer_list<WGPUTextureView> sources,
                              std::uint32_t offset) {
            draw(fsr3_pipeline(which), fsr3_textures_layouts_.at(static_cast<std::size_t>(which)),
                 fsr3_uniforms_group_, offset, targets, sources, which == Fsr3Pass::Reactivity);
        };
        pass(Fsr3Pass::Prepare,
             {t.dilated_depth.view, t.dilated_motion.view, t.farthest_depth.view,
              frames.luma.at(next).view},
             {depth_.view, t.velocity.view, t.color.view}, uniforms[0]);
        // The reconstruct pass clears the depths, then scatters them.
        std::array<WGPUBindGroupEntry, 2> dilated{};
        for (std::uint32_t slot = 0; slot < dilated.size(); ++slot) {
            dilated.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            dilated.at(slot).binding = slot;
        }
        dilated[0].textureView = t.dilated_depth.view;
        dilated[1].textureView = t.dilated_motion.view;
        WGPUBindGroup inputs = bind_group(fsr2_compute_textures_layout_, dilated);
        WGPUBindGroup outputs = bind_group(fsr2_compute_storage_layout_, reconstructed);
        WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(compute, fsr3_reconstruct_pipeline());
        wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
        wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
        for (std::size_t step = 0; step < 2; ++step) {
            wgpuComputePassEncoderSetBindGroup(compute, 2, fsr3_compute_uniforms_group_, 1,
                                               &uniforms.at(1 + step));
            wgpuComputePassEncoderDispatchWorkgroups(
                compute, (scene_width_ + kFsr2Threads - 1) / kFsr2Threads,
                (scene_height_ + kFsr2Threads - 1) / kFsr2Threads, 1);
        }
        wgpuComputePassEncoderEnd(compute);
        wgpuComputePassEncoderRelease(compute);
        wgpuBindGroupRelease(inputs);
        wgpuBindGroupRelease(outputs);
        pass(Fsr3Pass::Pyramid, {t.farthest_half.view, t.levels[0].view},
             {t.farthest_depth.view, t.dilated_motion.view, frames.luma.at(next).view,
              frames.luma.at(last).view},
             uniforms[0]);
        pass(Fsr3Pass::Reduce, {t.levels[1].view}, {t.levels[0].view}, uniforms[3]);
        pass(Fsr3Pass::Reduce, {t.levels[2].view}, {t.levels[1].view}, uniforms[4]);
        pass(Fsr3Pass::ShadingChange, {t.shading_change.view},
             {t.levels[0].view, t.levels[1].view, t.levels[2].view}, uniforms[0]);
        pass(Fsr3Pass::Reactivity, {t.masks.view, frames.accumulation.at(next).view},
             {t.dilated_motion.view, t.dilated_depth.view, t.shading_change.view,
              frames.accumulation.at(last).view},
             uniforms[0]);
        pass(Fsr3Pass::Lock, {t.new_locks.view}, {frames.luma.at(next).view}, uniforms[0]);
        pass(Fsr3Pass::Instability, {frames.lumas.at(next).view, t.instability.view},
             {t.dilated_motion.view, t.masks.view, frames.luma.at(next).view,
              frames.lumas.at(last).view},
             uniforms[0]);
        pass(Fsr3Pass::Accumulate, {frames.color.at(next).view},
             {t.color.view, t.dilated_motion.view, t.instability.view, t.farthest_half.view,
              t.masks.view, frames.color.at(last).view, t.new_locks.view},
             uniforms[0]);
        // FSR 2's sharpening pass reads FSR 2's uniforms, the first of FSR 3's.
        draw(fsr2_pipeline(Fsr2Pass::Rcas),
             fsr2_textures_layouts_.at(static_cast<std::size_t>(Fsr2Pass::Rcas)),
             fsr2_uniforms_group_, uniforms[0], {forward_targets_.world.view},
             {frames.color.at(next).view}, false);
        frames.last = next;
        frames.view_projection = view_projection;
        frames.jitter = jitter;
    }

    // ssr.hlsl's passes, from the prepass's depth and normals and history, to the reflections at
    // the frame's size in the screen array's second layer, in the order plan gives, their
    // uniforms at uniforms: a frame graph whose textures come from the pool the post passes
    // share, but for the levels copied into textures with mipmaps, which prepare_ssr keeps.
    void encode_ssr(WGPUCommandEncoder encoder, const SsrPlan& plan,
                    std::span<const std::uint32_t> uniforms, const SsrHistory& history) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        detail::FrameGraph graph;
        constexpr GraphResource kNone = std::numeric_limits<GraphResource>::max();
        std::array<GraphResource, kSsrTextures> made{};
        made.fill(kNone);
        for (std::uint32_t i = 0; i < kSsrTextures; ++i) {
            const PostSize size = plan.sizes.at(i);
            if (size.width != 0 && i != kSsrFinal) {
                const SsrFormat format = ssr_format(i);
                made.at(i) = graph.transient(
                    "ssr " + std::to_string(i),
                    color_shape(ssr_gpu_format(format), size, ssr_texel_bytes(format)));
            }
        }
        made.at(kSsrFinal) = graph.import("screen");
        const GraphResource hiz_mips = graph.import("ssr hiz mips");
        const GraphResource color_mips = graph.import("ssr color mips");
        std::vector<WGPUTextureView> bound(graph.resource_count(), nullptr);
        bound.at(made.at(kSsrFinal)) = screen_.layers[1];
        bound.at(hiz_mips) = ssr_targets_.hiz_mips.view;
        bound.at(color_mips) = ssr_targets_.color_mips.view;
        // The graph's textures, by resource, for copying from.
        std::vector<WGPUTexture> made_textures;
        // The passes' views by index, once the graph has given them (null for those not drawn,
        // which bind as white).
        std::array<WGPUTextureView, kSsrTextures> views{};
        const auto gather = [&] {
            for (std::uint32_t i = 0; i < kSsrTextures; ++i) {
                views.at(i) = made.at(i) != kNone ? bound.at(made.at(i)) : nullptr;
            }
        };
        std::array<bool, kSsrTextures> written{};
        for (std::size_t i = 0; i < plan.steps.size(); ++i) {
            const SsrStep& step = plan.steps[i];
            if (step.pass == SsrPass::CopyLevels) {
                // GPUs can't draw into one level of a texture while reading another, so each
                // level is drawn into a texture of its own and copied into one with mipmaps for
                // the passes that read them all.
                const bool hiz = step.target == kSsrHizMips;
                std::vector<GraphResource> reads;
                for (std::uint32_t level = 0; level < plan.levels; ++level) {
                    reads.push_back(made.at((hiz ? kSsrHiz : kSsrColor) + level));
                }
                graph.add_pass(
                    {.name = hiz ? "ssr copy hiz levels" : "ssr copy color levels",
                     .kind = GraphPassKind::Copy,
                     .reads = std::move(reads),
                     .writes = {hiz ? hiz_mips : color_mips}},
                    [&, hiz](const detail::GraphContext&) {
                        for (std::uint32_t level = 0; level < plan.levels; ++level) {
                            const std::uint32_t index = (hiz ? kSsrHiz : kSsrColor) + level;
                            const PostSize size = plan.sizes.at(index);
                            WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                            from.texture = made_textures.at(made.at(index));
                            WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                            to.texture = hiz ? ssr_targets_.hiz_mips.texture
                                             : ssr_targets_.color_mips.texture;
                            to.mipLevel = level;
                            const WGPUExtent3D extent{.width = size.width,
                                                      .height = size.height,
                                                      .depthOrArrayLayers = 1};
                            wgpuCommandEncoderCopyTextureToTexture(encoder, &from, &to, &extent);
                        }
                    });
                continue;
            }
            std::vector<GraphResource> reads;
            for (const std::uint32_t index : step.slots) {
                GraphResource resource = kNone;
                if (index < kSsrTextures && written.at(index)) {
                    resource = made.at(index);
                } else if (index == kSsrHizMips) {
                    resource = hiz_mips;
                } else if (index == kSsrColorMips) {
                    resource = color_mips;
                }
                if (resource != kNone && std::ranges::find(reads, resource) == reads.end()) {
                    reads.push_back(resource);
                }
            }
            std::vector<GraphResource> writes{made.at(step.target)};
            written.at(step.target) = true;
            if (step.pass == SsrPass::Trace) {
                writes.push_back(made.at(kSsrMipLevel));
                written.at(kSsrMipLevel) = true;
            }
            graph.add_pass({.name = "ssr " + std::string(ssr_pass_name(step.pass)),
                            .kind = GraphPassKind::Render,
                            .reads = std::move(reads),
                            .writes = std::move(writes)},
                           [&, step, offset = uniforms[i]](const detail::GraphContext&) {
                               gather();
                               encode_ssr_step(encoder, step, offset, history, views);
                           });
        }
        run_graph(graph, bound, "SSR", &made_textures);
    }

    // One of SSR's passes, other than a copy, over its target in views (by index; null binds
    // white) with its uniforms at uniforms: the trace's over the reflections' first level and the
    // mip levels, the last frame's over history's texture and the resolve's over the screen
    // array's second layer.
    void encode_ssr_step(WGPUCommandEncoder encoder, const SsrStep& step, std::uint32_t uniforms,
                         const SsrHistory& history,
                         const std::array<WGPUTextureView, kSsrTextures>& views) {
        std::array<WGPUBindGroupEntry, kSsrSlots> entries{};
        for (std::uint32_t slot = 0; slot < kSsrSlots; ++slot) {
            const std::uint32_t index = step.slots.at(slot);
            WGPUTextureView view = white_.view;
            if (index == kSsrDepthBuffer) {
                view = prepass_.depth.view;
            } else if (index == kSsrNormals) {
                view = prepass_.normals.view;
            } else if (index == kSsrHizMips) {
                view = ssr_targets_.hiz_mips.view;
            } else if (index == kSsrColorMips) {
                view = ssr_targets_.color_mips.view;
            } else if (index == kSsrLastFrame) {
                view = history.texture.view;
            } else if (index == kSsrWorld) {
                view = world_view(*frame_.scene);
            } else if (index < kSsrTextures && views.at(index) != nullptr) {
                view = views.at(index);
            }
            entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            entries.at(slot).binding = slot;
            entries.at(slot).textureView = view;
        }
        WGPUBindGroup textures = bind_group(ssr_textures_layout_, entries);
        const bool trace = step.pass == SsrPass::Trace;
        std::array<WGPURenderPassColorAttachment, 2> colors{};
        for (WGPURenderPassColorAttachment& color : colors) {
            color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.loadOp = WGPULoadOp_Clear;
            color.storeOp = WGPUStoreOp_Store;
        }
        colors[0].view = step.target == kSsrLastFrame ? history.texture.view
                         : step.target == kSsrFinal   ? screen_.layers[1]
                                                      : views.at(step.target);
        colors[1].view = views.at(kSsrMipLevel);
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = trace ? 2 : 1;
        descriptor.colorAttachments = colors.data();
        WGPURenderPassEncoder draw = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(
            draw, trace ? ssr_trace_pipeline()
                        : ssr_pipeline_for(ssr_gpu_format(ssr_format(step.target))));
        wgpuRenderPassEncoderSetBindGroup(draw, 2, textures, 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(draw, 3, ssr_uniforms_group_, 1, &uniforms);
        wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(draw);
        wgpuRenderPassEncoderRelease(draw);
        wgpuBindGroupRelease(textures);
    }

    // The texture the meshes draw into, at the frame's size, made again when it changes.
    void prepare_post(std::uint32_t width, std::uint32_t height) {
        if (post_targets_.world.texture != nullptr && post_targets_.width == width &&
            post_targets_.height == height) {
            return;
        }
        release_post_targets();
        const auto made = [&](std::uint32_t w, std::uint32_t h) {
            return create_gpu_texture(
                {.width = w, .height = h, .filter = Filter::Linear, .render_target = true},
                TextureFormat::Rgba8);
        };
        post_targets_.world = made(width, height);
        post_targets_.width = width;
        post_targets_.height = height;
    }

    void release_post_targets() {
        if (post_targets_.world.texture != nullptr) {
            pending_textures_.push_back(std::exchange(post_targets_.world, {}));
        }
        post_targets_.width = 0;
        post_targets_.height = 0;
    }

    // The format the sky and meshes draw in, for a frame whose target has frame's: half floats for
    // the clustered renderer, whose post passes draw them over the target; RGBA8 for a
    // compatibility scene the post passes process; otherwise the target's own.
    static WGPUTextureFormat world_format(const Scene3D& scene, WGPUTextureFormat frame) {
        if (scene.method == RenderMethod::ForwardPlus) {
            return kHdrFormat;
        }
        return post_processes(scene.post) ? kTextureFormat : frame;
    }

    // The texture the sky and meshes draw into, and what it is cleared to: for the clustered
    // renderer the clear color made linear.
    [[nodiscard]] WGPUTextureView world_view(const Scene3D& scene) const {
        if (scene.capture) {
            return probe_raw_.faces.at(scene.capture->face);
        }
        if (scene.method == RenderMethod::ForwardPlus) {
            return uses_fsr2(scene) ? fsr2_textures_.color.view : forward_targets_.world.view;
        }
        return post_processes(scene.post) ? post_targets_.world.view : frame_view_;
    }
    [[nodiscard]] WGPUColor world_clear(const Scene3D& scene) const {
        if (scene.method == RenderMethod::ForwardPlus) {
            const Float4 clear = forward_clear(frame_.clear);
            return {.r = clear[0], .g = clear[1], .b = clear[2], .a = clear[3]};
        }
        return {.r = frame_.clear.r, .g = frame_.clear.g, .b = frame_.clear.b, .a = frame_.clear.a};
    }

    // The world's texture of half floats at the frame's size and, with auto exposure, the
    // luminance textures, kept from frame to frame. Glow's and depth of field's textures are the
    // frame graph's (forward_draws_for).
    void prepare_forward(std::uint32_t width, std::uint32_t height, bool auto_exposure) {
        const auto made = [&](std::uint32_t w, std::uint32_t h,
                              WGPUTextureFormat format = kHdrFormat,
                              WGPUTextureUsage copies = WGPUTextureUsage_None) {
            WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
            info.usage =
                WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment | copies;
            info.size = {.width = w, .height = h, .depthOrArrayLayers = 1};
            info.format = format;
            WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
            return GpuTexture{.texture = texture,
                              .view = wgpuTextureCreateView(texture, nullptr),
                              .filter = Filter::Linear};
        };
        if (forward_targets_.world.texture == nullptr || forward_targets_.width != width ||
            forward_targets_.height != height) {
            release_forward_targets();
            // TAA copies the world to its history and back.
            forward_targets_.world = made(width, height, kHdrFormat,
                                          WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst);
            forward_targets_.width = width;
            forward_targets_.height = height;
        }
        if (auto_exposure && forward_targets_.brightness.texture == nullptr) {
            for (const PostSize size : luminance_plan(width, height)) {
                forward_targets_.luminance.push_back(
                    made(size.width, size.height, kLuminanceFormat));
            }
            forward_targets_.brightness = made(1, 1, kLuminanceFormat);
            forward_targets_.measured = false;
        }
    }

    void release_forward_targets() {
        const auto release = [this](GpuTexture& texture) {
            if (texture.texture != nullptr) {
                pending_textures_.push_back(std::exchange(texture, {}));
            }
        };
        release(forward_targets_.world);
        transient_pool_.clear(
            [this](const GpuTexture& texture) { pending_textures_.push_back(texture); });
        for (GpuTexture& texture : forward_targets_.luminance) {
            release(texture);
        }
        forward_targets_.luminance.clear();
        release(forward_targets_.brightness);
        forward_targets_.measured = false;
        forward_targets_.width = 0;
        forward_targets_.height = 0;
    }

    // The clustered renderer's post pipeline for a target format, made the first time a frame needs
    // it.
    WGPURenderPipeline forward_pipeline_for(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : forward_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module =
            module(kForwardPostFragmentModule, joined(shaders::kForwardPostFragmentWgsl));
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kForwardPostLayout);
        info.vertex.module =
            module(kForwardPostVertexModule, joined(shaders::kForwardPostVertexWgsl));
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        forward_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    // A color texture's shape in the frame graph: its format and size, and the bytes it takes.
    static detail::GraphShape color_shape(WGPUTextureFormat format, PostSize size,
                                          std::uint64_t texel_bytes) {
        return {.key = (static_cast<std::uint64_t>(format) << 48U) |
                       (static_cast<std::uint64_t>(size.width) << 24U) | size.height,
                .bytes = std::uint64_t{size.width} * size.height * texel_bytes};
    }

    // forward_post.hlsl's passes, as the GPU device draws them, as a frame graph: depth of
    // field's, whose result the rest read for the world; with auto exposure the luminance passes,
    // then glow's levels, each from the one before, then the tonemap pass from the world's
    // texture over the frame's target. The world, the frame, the depth buffer and auto exposure's
    // textures are imported; depth of field's and glow's are transient, so those whose uses
    // don't overlap share one. Their uniforms are added to the frame's.
    // Compiles graph, gives its transient resources textures from the pool (their views in
    // bound, by resource, where its imported ones' already are), runs it and adds it to the
    // frame's report. False, logged, where it couldn't run.
    bool run_graph(const detail::FrameGraph& graph, std::vector<WGPUTextureView>& bound,
                   std::string_view what, std::vector<WGPUTexture>* textures = nullptr) {
        Result<detail::CompiledGraph> compiled = graph.compile();
        if (!compiled) {
            log::error("compiling a frame graph failed",
                       {{"graph", std::string(what)}, {"error", compiled.error().message}});
            return false;
        }
        Result<std::vector<GpuTexture>> handles = transient_pool_.acquire(
            compiled.value(),
            [this](const detail::GraphShape& shape) -> Result<GpuTexture> {
                WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
                // Copied from and into too: SSR copies its levels into textures with mipmaps,
                // and compositor effects copy the world into their screen.
                info.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment |
                             WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst;
                info.size = {.width = static_cast<std::uint32_t>((shape.key >> 24U) & 0xFFFFFFU),
                             .height = static_cast<std::uint32_t>(shape.key & 0xFFFFFFU),
                             .depthOrArrayLayers = 1};
                info.format = static_cast<WGPUTextureFormat>(shape.key >> 48U);
                WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
                return GpuTexture{.texture = texture,
                                  .view = wgpuTextureCreateView(texture, nullptr),
                                  .filter = Filter::Linear};
            },
            [this](const GpuTexture& texture) { pending_textures_.push_back(texture); });
        if (!handles) {
            log::error("making a frame graph's textures failed",
                       {{"graph", std::string(what)}, {"error", handles.error().message}});
            return false;
        }
        const std::vector<std::uint32_t>& slots = compiled.value().slots;
        bound.resize(graph.resource_count(), nullptr);
        if (textures != nullptr) {
            textures->assign(graph.resource_count(), nullptr);
        }
        for (detail::GraphResource resource = 0; resource < bound.size(); ++resource) {
            if (graph.is_transient(resource) && slots.at(resource) < handles.value().size()) {
                bound.at(resource) = handles.value().at(slots.at(resource)).view;
                if (textures != nullptr) {
                    textures->at(resource) = handles.value().at(slots.at(resource)).texture;
                }
            }
        }
        graph.execute(compiled.value());
        graph_report_.add(graph.report(compiled.value()));
        graph_report_.allocated_bytes = transient_pool_.frame_bytes();
        return true;
    }

    std::vector<PostDraw> forward_draws_for(const Scene3D& scene) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const PostProcess& post = scene.post;
        std::vector<PostDraw> draws;
        detail::FrameGraph graph;
        // Each resource's view: an imported one's now, a transient one's once the pool hands
        // them out.
        std::vector<WGPUTextureView> bound;
        const auto imported = [&](std::string_view name, WGPUTextureView view) {
            const GraphResource resource = graph.import(name);
            bound.resize(resource + 1, nullptr);
            bound[resource] = view;
            return resource;
        };
        const auto transient = [&](std::string_view name, PostSize size) {
            const GraphResource resource = graph.transient(name, color_shape(kHdrFormat, size, 8));
            bound.resize(resource + 1, nullptr);
            return resource;
        };
        constexpr GraphResource kNoResource = std::numeric_limits<GraphResource>::max();
        const auto view_of = [&](GraphResource resource) -> WGPUTextureView {
            return resource == kNoResource ? nullptr : bound.at(resource);
        };
        const GraphResource world = imported("world", forward_targets_.world.view);
        const GraphResource frame = imported("frame", frame_view_);
        std::array<GraphResource, kMaxGlowLevels> glow_levels{};
        glow_levels.fill(kNoResource);
        // The world's texture, or after depth of field its result.
        GraphResource scene_world = world;
        // A glow pass reads only its source; the tonemap pass reads glow's levels too. A
        // luminance pass after the first loads the level before from a slot of its own. Passes
        // read the measured brightness given them, or white.
        const auto add = [&](WGPUTextureView target, WGPUTextureFormat format,
                             const ForwardPostUniforms& uniforms, WGPUTextureView source,
                             bool levels, WGPUTextureView lut, WGPUTextureView measured = nullptr,
                             WGPUTextureView depth = nullptr, WGPUTextureView dof_world = nullptr,
                             bool from_level = false) {
            std::vector<WGPUTextureView> textures(kForwardPostTextures, white_.view);
            textures.front() = from_level ? view_of(scene_world) : source;
            for (std::size_t i = 0; i < kMaxGlowLevels; ++i) {
                if (WGPUTextureView level = levels ? view_of(glow_levels.at(i)) : nullptr;
                    level != nullptr) {
                    textures.at(1 + i) = level;
                }
            }
            textures.at(1 + kMaxGlowLevels) = lut;
            if (measured != nullptr) {
                textures.at(kBrightnessSlot) = measured;
            }
            if (from_level) {
                textures.at(kLuminanceSourceSlot) = source;
            }
            if (depth != nullptr) {
                textures.at(kDepthSlot) = depth;
                textures.at(kDofWorldSlot) = dof_world;
            }
            draws.push_back({.target = target,
                             .pipeline = forward_pipeline_for(format),
                             .textures = std::move(textures),
                             .uniforms = uniforms_.add(uniforms)});
        };
        if (uses_dof(post)) {
            const GraphResource depth = imported("depth", depth_.view);
            // Sized, Secondary, Half0, Half1 and Out, as DofTexture after World.
            static constexpr std::array<std::string_view, 5> kDofNames{
                "dof_sized", "dof_secondary", "dof_half0", "dof_half1", "dof_out"};
            const PostSize half{.width = std::max(frame_width_ >> 1U, 1U),
                                .height = std::max(frame_height_ >> 1U, 1U)};
            std::array<GraphResource, 5> dof{};
            for (std::size_t i = 0; i < dof.size(); ++i) {
                dof.at(i) = transient(kDofNames.at(i), i == 2 || i == 3
                                                           ? half
                                                           : PostSize{.width = frame_width_,
                                                                      .height = frame_height_});
            }
            const auto resource = [&](DofTexture which) {
                return which == DofTexture::World ? world
                                                  : dof.at(static_cast<std::size_t>(which) - 1);
            };
            // With FSR 2 the depth buffer is at its render size.
            const PostSize depth_size =
                uses_fsr2(scene) ? PostSize{.width = scene_width_, .height = scene_height_}
                                 : PostSize{};
            for (const DofStep& step : dof_plan(post, frame_width_, frame_height_)) {
                const GraphResource target = resource(step.target);
                const GraphResource source = resource(step.source);
                const ForwardPostUniforms uniforms =
                    dof_uniforms(post, step, scene.projection, depth_size);
                graph.add_pass({.name = "dof",
                                .kind = GraphPassKind::Render,
                                .reads = {source, depth, world},
                                .writes = {target}},
                               [&, uniforms, target, source](const detail::GraphContext&) {
                                   add(view_of(target), kHdrFormat, uniforms, view_of(source),
                                       false, white_.view, nullptr, depth_.view,
                                       forward_targets_.world.view);
                               });
            }
            scene_world = resource(DofTexture::Out);
        }
        if (MotionBlurFrames* blur =
                uses_motion_blur(scene) ? find_motion_blur_frames(frame_.target) : nullptr;
            blur != nullptr) {
            // The camera's move since the target's frame before, for the sky, and the prepass's
            // motion vectors, at the render size with FSR 2 as the depth buffer.
            const Mat4 view_projection = multiply(scene.projection, scene.camera);
            const Mat4 previous = blur->primed ? blur->view_projection : view_projection;
            blur->view_projection = view_projection;
            blur->primed = true;
            const PostSize depth_size =
                uses_fsr2(scene) ? PostSize{.width = scene_width_, .height = scene_height_}
                                 : PostSize{};
            WGPUTextureView motion = prepass_motion();
            const ForwardPostUniforms uniforms = motion_blur_uniforms(
                post, frame_width_, frame_height_, reprojection(view_projection, previous),
                depth_size, motion == nullptr);
            const GraphResource depth = imported("depth", depth_.view);
            std::vector<GraphResource> reads{scene_world, depth};
            if (motion != nullptr) {
                reads.push_back(imported("motion", motion));
            }
            const GraphResource source = scene_world;
            const GraphResource target =
                transient("motion_blur", {.width = frame_width_, .height = frame_height_});
            graph.add_pass({.name = "motion_blur",
                            .kind = GraphPassKind::Render,
                            .reads = std::move(reads),
                            .writes = {target}},
                           [&, uniforms, source, target, motion](const detail::GraphContext&) {
                               add(view_of(target), kHdrFormat, uniforms, view_of(source), false,
                                   white_.view, nullptr, depth_.view,
                                   motion != nullptr ? motion : white_.view);
                           });
            scene_world = target;
        }
        GraphResource brightness = kNoResource;
        // The last pass moves from the last frame's brightness, then the brightness texture and the
        // last level swap.
        const bool luminance = post.auto_exposure && !forward_targets_.luminance.empty();
        if (luminance) {
            const bool set = !forward_targets_.measured ||
                             forward_targets_.version != post.auto_exposure_version;
            const std::vector<GpuTexture>& levels = forward_targets_.luminance;
            const std::vector<PostSize> plan = luminance_plan(frame_width_, frame_height_);
            const GraphResource last = imported("brightness", forward_targets_.brightness.view);
            PostSize source_size{.width = frame_width_, .height = frame_height_};
            GraphResource source = scene_world;
            for (std::size_t i = 0; i < levels.size(); ++i) {
                ForwardPass kind = i == 0 ? ForwardPass::LuminanceFirst : ForwardPass::Luminance;
                if (i > 0 && i + 1 == levels.size() && !set) {
                    kind = ForwardPass::LuminanceFinal;
                }
                const GraphResource level = imported("luminance", levels.at(i).view);
                const ForwardPostUniforms uniforms =
                    luminance_uniforms(post, kind, source_size, plan.at(i), i + 1 == levels.size());
                graph.add_pass({.name = "luminance",
                                .kind = GraphPassKind::Render,
                                .reads = {source, last},
                                .writes = {level}},
                               [&, uniforms, level, source, last, i](const detail::GraphContext&) {
                                   add(view_of(level), kLuminanceFormat, uniforms, view_of(source),
                                       false, white_.view, view_of(last), nullptr, nullptr, i > 0);
                               });
                source_size = plan.at(i);
                source = level;
            }
            // The last level holds the brightness once the passes run.
            brightness = source;
        }
        if (post.glow) {
            const GlowPlan plan = forward_glow_plan(post, frame_width_, frame_height_);
            for (std::size_t i = 0; i < plan.count; ++i) {
                const PostSize size = plan.sizes.at(i);
                glow_levels.at(i) = transient("glow", size);
                const GraphResource source = i == 0 ? scene_world : glow_levels.at(i - 1);
                const GraphResource target = glow_levels.at(i);
                std::vector<GraphResource> reads{source};
                if (brightness != kNoResource) {
                    reads.push_back(brightness);
                }
                const ForwardPostUniforms uniforms = forward_post_uniforms(
                    post, i == 0 ? ForwardPass::GlowFirst : ForwardPass::GlowNext, size.width,
                    size.height, frame_width_, frame_height_);
                graph.add_pass({.name = "glow",
                                .kind = GraphPassKind::Render,
                                .reads = std::move(reads),
                                .writes = {target}},
                               [&, uniforms, source, target](const detail::GraphContext&) {
                                   add(view_of(target), kHdrFormat, uniforms, view_of(source),
                                       false, white_.view, view_of(brightness));
                               });
            }
        }
        WGPUTextureView lut = white_.view;
        TextureDesc lut_desc{};
        if (post.adjustments && post.color_correction != TextureId::None) {
            const Texture& found = textures_.at(post.color_correction);
            lut = found.gpu.view;
            lut_desc = found.desc;
        }
        {
            std::vector<GraphResource> reads{scene_world};
            for (const GraphResource level : glow_levels) {
                if (level != kNoResource) {
                    reads.push_back(level);
                }
            }
            if (brightness != kNoResource) {
                reads.push_back(brightness);
            }
            const ForwardPostUniforms uniforms =
                forward_post_uniforms(post, ForwardPass::Tonemap, frame_width_, frame_height_,
                                      frame_width_, frame_height_, lut_desc.width, lut_desc.height);
            graph.add_pass({.name = "tonemap",
                            .kind = GraphPassKind::Render,
                            .reads = std::move(reads),
                            .writes = {frame}},
                           [&, uniforms](const detail::GraphContext&) {
                               add(frame_view_, frame_format_, uniforms, view_of(scene_world),
                                   post.glow, lut, view_of(brightness));
                           });
        }
        if (!run_graph(graph, bound, "The clustered renderer's post passes")) {
            return draws;
        }
        if (luminance) {
            std::swap(forward_targets_.brightness, forward_targets_.luminance.back());
            forward_targets_.measured = true;
            forward_targets_.version = post.auto_exposure_version;
        }
        return draws;
    }

    // The sky's pipeline for a target format, made the first time a frame needs it: one triangle
    // over the target that neither tests nor writes depth.
    WGPURenderPipeline sky_pipeline_for(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : sky_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kSkyFragmentModule, joined(shaders::kSkyFragmentWgsl));
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_False;
        depth.depthCompare = WGPUCompareFunction_Always;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kSkyLayout);
        info.vertex.module = module(kSkyVertexModule, joined(shaders::kSkyVertexWgsl));
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.depthStencil = &depth;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        sky_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    // The post pipeline for a target format, made the first time a frame needs it.
    WGPURenderPipeline post_pipeline_for(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : post_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kPostFragmentModule, shaders::kPostFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kPostLayout);
        info.vertex.module = module(kPostVertexModule, shaders::kPostVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        post_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    // post.hlsl's passes, as the GPU device draws them: glow's filter, downsampling and
    // upsampling, then the post pass from the meshes' texture over the frame's target, as a frame
    // graph whose pool hands out glow's textures. Their uniforms are added to the frame's.
    std::vector<PostDraw> post_draws_for(const PostProcess& post) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        std::vector<PostDraw> draws;
        const auto add = [&](WGPUTextureView target, WGPUTextureFormat format,
                             const PostUniforms& uniforms,
                             std::array<WGPUTextureView, kPostTextures> textures) {
            draws.push_back({.target = target,
                             .pipeline = post_pipeline_for(format),
                             .textures = {textures.begin(), textures.end()},
                             .uniforms = uniforms_.add(uniforms)});
        };
        detail::FrameGraph graph;
        std::vector<WGPUTextureView> bound;
        const GraphResource world = graph.import("world");
        const GraphResource frame = graph.import("frame");
        const std::array<PostSize, kGlowLevels> sizes = glow_sizes(frame_width_, frame_height_);
        // Each level is drawn on the way down and again on the way up, each time a resource of its
        // own, so those whose uses don't overlap share a texture.
        const auto level = [&](std::size_t i, const char* way) {
            return graph.transient(std::string("glow ") + way + " " + std::to_string(i),
                                   color_shape(kTextureFormat, sizes.at(i), 4));
        };
        const auto glow_pass = [&](PostPass kind, GraphResource from, std::size_t to,
                                   GraphResource into) {
            const char* name = "glow upsample";
            if (kind == PostPass::GlowFilter) {
                name = "glow filter";
            } else if (kind == PostPass::GlowDownsample) {
                name = "glow downsample";
            }
            graph.add_pass(
                {.name = name, .kind = GraphPassKind::Render, .reads = {from}, .writes = {into}},
                [&, kind, from, to, into](const detail::GraphContext&) {
                    add(bound.at(into), kTextureFormat,
                        post_uniforms(post, kind, sizes.at(to).width, sizes.at(to).height),
                        {bound.at(from), white_.view, white_.view});
                });
        };
        GraphResource glowed = world;
        if (post.glow) {
            std::array<GraphResource, kGlowLevels> down{};
            down[0] = level(0, "down");
            glow_pass(PostPass::GlowFilter, world, 0, down[0]);
            for (std::size_t i = 1; i < kGlowLevels; ++i) {
                down.at(i) = level(i, "down");
                glow_pass(PostPass::GlowDownsample, down.at(i - 1), i, down.at(i));
            }
            glowed = down.back();
            for (std::size_t i = kGlowLevels - 1; i-- > 0;) {
                const GraphResource up = level(i, "up");
                glow_pass(PostPass::GlowUpsample, glowed, i, up);
                glowed = up;
            }
        }
        WGPUTextureView lut = white_.view;
        TextureDesc lut_desc{};
        if (post.adjustments && post.color_correction != TextureId::None) {
            const Texture& found = textures_.at(post.color_correction);
            lut = found.gpu.view;
            lut_desc = found.desc;
        }
        std::vector<GraphResource> reads{world};
        if (post.glow) {
            reads.push_back(glowed);
        }
        graph.add_pass({.name = "post",
                        .kind = GraphPassKind::Render,
                        .reads = std::move(reads),
                        .writes = {frame}},
                       [&](const detail::GraphContext&) {
                           add(frame_view_, frame_format_,
                               post_uniforms(post, PostPass::Post, frame_width_, frame_height_,
                                             lut_desc.width, lut_desc.height),
                               {bound.at(world), post.glow ? bound.at(glowed) : white_.view, lut});
                       });
        bound.assign(graph.resource_count(), nullptr);
        bound.at(world) = post_targets_.world.view;
        bound.at(frame) = frame_view_;
        run_graph(graph, bound, "post-processing");
        return draws;
    }

    // Records the post passes, each over its whole target. A frame with no sky or mesh draws
    // clears the world's texture first.
    void encode_post(WGPUCommandEncoder encoder, std::span<const PostDraw> draws) {
        const auto begin = [&](WGPUTextureView target, WGPULoadOp load) {
            WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view = target;
            color.loadOp = load;
            color.storeOp = WGPUStoreOp_Store;
            color.clearValue = world_clear(*frame_.scene);
            WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            descriptor.colorAttachmentCount = 1;
            descriptor.colorAttachments = &color;
            return wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        };
        if (mesh_draws_.empty() && !sky_draws(*frame_.scene)) {
            WGPURenderPassEncoder pass = begin(world_view(*frame_.scene), WGPULoadOp_Clear);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
        }
        WGPUSampler sampler = samplers_.at(sampler_index(Filter::Linear, false));
        for (const PostDraw& draw : draws) {
            const bool forward = draw.textures.size() == kForwardPostTextures;
            const auto count = static_cast<std::uint32_t>(draw.textures.size());
            const std::uint32_t samplers = forward ? kMeshSamplerBinding : kSamplerBinding;
            std::vector<WGPUBindGroupEntry> entries(std::size_t{count} * 2);
            for (std::uint32_t slot = 0; slot < count; ++slot) {
                WGPUBindGroupEntry& texture = entries.at(slot);
                texture = WGPU_BIND_GROUP_ENTRY_INIT;
                texture.binding = slot;
                texture.textureView = draw.textures.at(slot);
                WGPUBindGroupEntry& bound = entries.at(count + slot);
                bound = WGPU_BIND_GROUP_ENTRY_INIT;
                bound.binding = samplers + slot;
                bound.sampler = sampler;
            }
            WGPUBindGroup textures =
                bind_group(forward ? forward_textures_layout_ : post_textures_layout_, entries);
            WGPURenderPassEncoder pass = begin(draw.target, WGPULoadOp_Clear);
            wgpuRenderPassEncoderSetPipeline(pass, draw.pipeline);
            wgpuRenderPassEncoderSetBindGroup(pass, 2, textures, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(
                pass, 3, forward ? forward_uniforms_group_ : post_uniforms_group_, 1,
                &draw.uniforms);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
            wgpuBindGroupRelease(textures);
        }
    }

    GpuTexture create_gpu_texture(const TextureDesc& desc, TextureFormat stored) {
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        if (desc.render_target) {
            info.usage |= WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
        }
        info.size = {.width = desc.width, .height = desc.height, .depthOrArrayLayers = 1};
        info.format = gpu_format(stored);
        WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
        return {.texture = texture,
                .view = wgpuTextureCreateView(texture, nullptr),
                .filter = desc.filter};
    }

    static void destroy_gpu_texture(const GpuTexture& gpu) {
        if (gpu.texture == nullptr) {
            return;
        }
        wgpuTextureViewRelease(gpu.view);
        wgpuTextureDestroy(gpu.texture);
        wgpuTextureRelease(gpu.texture);
    }

    // Uploads texels given in desc's format to a texture stored in stored's, decoding them
    // when the two differ.
    Result<void> upload_texels(WGPUTexture texture, const TextureDesc& desc, TextureFormat stored,
                               std::span<const std::uint8_t> texels) {
        if (stored == desc.format) {
            write_texels(texture, desc, texels);
            return {};
        }
        auto pixels = decode_texels(desc.format, desc.width, desc.height, texels);
        if (!pixels) {
            return pixels.error();
        }
        TextureDesc decoded = desc;
        decoded.format = stored;
        write_texels(texture, decoded, pixels.value());
        return {};
    }

    // Replaces every texel, given in desc's format.
    void write_texels(WGPUTexture texture, const TextureDesc& desc,
                      std::span<const std::uint8_t> texels) {
        WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        destination.texture = texture;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        // A compressed row is a row of 4x4 blocks, 16 bytes each.
        layout.bytesPerRow = is_compressed(desc.format)
                                 ? desc.width / 4 * 16
                                 : static_cast<std::uint32_t>(texture_bytes(desc) / desc.height);
        layout.rowsPerImage = is_compressed(desc.format) ? desc.height / 4 : desc.height;
        const WGPUExtent3D extent{
            .width = desc.width, .height = desc.height, .depthOrArrayLayers = 1};
        wgpuQueueWriteTexture(queue_, &destination, texels.data(), texels.size(), &layout, &extent);
    }

    // A batch's textures and samplers, bound as a group made the first time it is needed.
    WGPUBindGroup texture_group(const Batch& batch) {
        const std::size_t count = batch.kind == ShaderKind::Material ? kMaterialSamplers : 1;
        TextureBindings key{};
        std::copy_n(batch.bindings.begin(), count, key.begin());
        if (const auto it = texture_groups_.find(key); it != texture_groups_.end()) {
            return it->second;
        }
        std::vector<WGPUBindGroupEntry> entries;
        entries.reserve(count * 2);
        for (std::uint32_t slot = 0; slot < count; ++slot) {
            WGPUBindGroupEntry texture = WGPU_BIND_GROUP_ENTRY_INIT;
            texture.binding = slot;
            texture.textureView = key.at(slot).first;
            entries.push_back(texture);
            WGPUBindGroupEntry sampler = WGPU_BIND_GROUP_ENTRY_INIT;
            sampler.binding = kSamplerBinding + slot;
            sampler.sampler = key.at(slot).second;
            entries.push_back(sampler);
        }
        WGPUBindGroup group =
            bind_group(batch.kind == ShaderKind::Material ? material_textures_layout_
                                                          : sprite_textures_layout_,
                       entries);
        texture_groups_.emplace(key, group);
        return group;
    }

    // Drops the groups that bind a texture that is going.
    void forget_texture_groups(WGPUTextureView view) {
        for (auto* groups : {&texture_groups_, &game_shadow_groups_}) {
            std::erase_if(*groups, [&](const auto& entry) {
                const bool binds = std::ranges::any_of(
                    entry.first, [&](const auto& bound) { return bound.first == view; });
                if (binds) {
                    wgpuBindGroupRelease(entry.second);
                }
                return binds;
            });
        }
    }

    void clear_texture_groups() {
        for (auto* groups : {&texture_groups_, &game_shadow_groups_}) {
            for (const auto& [key, group] : *groups) {
                wgpuBindGroupRelease(group);
            }
            groups->clear();
        }
    }

    // Copies the frame's vertices, what its particle jobs read and its uniforms to the GPU, with
    // room after the vertices for the particles' quads.
    void upload_frame() {
        const std::uint64_t total = frame_vertex_count() * sizeof(Vertex2D);
        if (total > vertex_capacity_) {
            // Grows by doubling, so a busy game settles on one size.
            destroy_buffer(vertex_buffer_);
            vertex_capacity_ = std::max({total, vertex_capacity_ * 2, kMinVertexBytes});
            vertex_buffer_ = create_buffer(WGPUBufferUsage_Vertex | WGPUBufferUsage_Storage |
                                               WGPUBufferUsage_CopyDst,
                                           vertex_capacity_);
        }
        if (!vertices_.empty()) {
            wgpuQueueWriteBuffer(queue_, vertex_buffer_, 0, vertices_.data(),
                                 vertices_.size() * sizeof(Vertex2D));
        }
        upload_particle_words();
        upload_uniforms();
    }

    void start_frame(const Frame& frame, WGPUTextureView view, std::uint32_t width,
                     std::uint32_t height, bool drawn) {
        in_frame_ = true;
        frame_ = frame;
        graph_report_ = {};
        transient_pool_.next_frame(
            [this](const GpuTexture& texture) { pending_textures_.push_back(texture); });
        frame_view_ = view;
        frame_width_ = width;
        frame_height_ = height;
        const auto [scene_width, scene_height] = scene_size(frame, width, height);
        scene_width_ = scene_width;
        scene_height_ = scene_height;
        frame_drawn_ = drawn;
        vertices_.clear();
        batches_.clear();
        mesh_draws_.clear();
        mesh_batches_.clear();
        shadow_plan_.reset();
        radiance_prepared_ = false;
        radiance_draws_ = false;
        particle_vertices_ = 0;
    }

    void finish_frame() {
        sdfgi_work_.reset();
        // A frame with TAA or FSR 2 saw its meshes' vertices as they are now.
        if (frame_.scene && uses_motion_vectors(*frame_.scene)) {
            for (const MeshDraw& draw : mesh_draws_) {
                if (const auto found = meshes_.find(draw.mesh); found != meshes_.end()) {
                    found->second.moved = false;
                }
            }
        }
        if (frame_texture_ != nullptr) {
            wgpuTextureViewRelease(frame_view_);
            wgpuTextureRelease(frame_texture_);
        }
        frame_texture_ = nullptr;
        frame_view_ = nullptr;
        frame_drawn_ = false;
        vertices_.clear();
        batches_.clear();
        mesh_draws_.clear();
        mesh_batches_.clear();
        shadow_plan_.reset();
        radiance_prepared_ = false;
        radiance_draws_ = false;
        particle_vertices_ = 0;
        clear_particle_jobs();
        release_pending();
        // The shaders destroyed while the frame was being built, which it drew with.
        for (const ShaderId shader : std::exchange(retired_shaders_, {})) {
            destroy_shader(shader);
        }
    }

    void release_pending() {
        for (const GpuTexture& texture : pending_textures_) {
            destroy_gpu_texture(texture);
        }
        pending_textures_.clear();
        for (const CubeTexture& cube : pending_cubes_) {
            destroy_cube(cube);
        }
        pending_cubes_.clear();
        for (WGPURenderPipeline pipeline : pending_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        pending_pipelines_.clear();
        release_pending_buffers();
    }

    // Shader modules and pipeline layouts, by these indexes.
    static constexpr std::size_t kSpriteVertexModule = 0;
    static constexpr std::size_t kSpriteFragmentModule = 1;
    static constexpr std::size_t kMaterialVertexModule = 2;
    static constexpr std::size_t kMaterialFragmentModule = 3;
    static constexpr std::size_t kProcessModule = 4;
    static constexpr std::size_t kDrawModule = 5;
    static constexpr std::size_t kEmitModule = 6;
    static constexpr std::size_t kMeshVertexModule = 7;
    static constexpr std::size_t kMeshFragmentModule = 8;
    static constexpr std::size_t kShadowVertexModule = 9;
    static constexpr std::size_t kShadowFragmentModule = 10;
    static constexpr std::size_t kPostVertexModule = 11;
    static constexpr std::size_t kPostFragmentModule = 12;
    static constexpr std::size_t kSkyVertexModule = 13;
    static constexpr std::size_t kSkyFragmentModule = 14;
    static constexpr std::size_t kRadianceVertexModule = 15;
    static constexpr std::size_t kRadianceFragmentModule = 16;
    static constexpr std::size_t kMeshClusteredFragmentModule = 17;
    static constexpr std::size_t kForwardPostVertexModule = 18;
    static constexpr std::size_t kForwardPostFragmentModule = 19;
    static constexpr std::size_t kMeshNormalFragmentModule = 20;
    static constexpr std::size_t kSsaoVertexModule = 21;
    static constexpr std::size_t kSsaoFragmentModule = 22;
    static constexpr std::size_t kSsrVertexModule = 23;
    static constexpr std::size_t kSsrFragmentModule = 24;
    static constexpr std::size_t kSsrTraceFragmentModule = 25;
    static constexpr std::size_t kMeshMotionVertexModule = 26;
    static constexpr std::size_t kMeshMotionFragmentModule = 27;
    static constexpr std::size_t kTaaVertexModule = 28;
    static constexpr std::size_t kTaaFragmentModule = 29;
    // FSR 2's passes' vertex and fragment modules in Fsr2Pass's order, then its reconstruct pass's.
    static constexpr std::size_t kFsr2Modules = 30;
    static constexpr std::size_t kFsr2ReconstructModule = kFsr2Modules + (2 * kFsr2Passes);
    static constexpr std::size_t kFogModule = kFsr2ReconstructModule + 1;
    static constexpr std::size_t kFogSkyVertexModule = kFogModule + 1;
    static constexpr std::size_t kFogSkyFragmentModule = kFogModule + 2;
    // FSR 3's passes' vertex and fragment modules in Fsr3Pass's order, then its reconstruct pass's.
    static constexpr std::size_t kFsr3Modules = kFogSkyFragmentModule + 1;
    static constexpr std::size_t kFsr3ReconstructModule = kFsr3Modules + (2 * kFsr3Passes);
    static constexpr std::size_t kProcess3DModule = kFsr3ReconstructModule + 1;
    static constexpr std::size_t kSort3DModule = kProcess3DModule + 1;
    static constexpr std::size_t kMesh3DModule = kSort3DModule + 1;
    static constexpr std::size_t kGenerationModule = kMesh3DModule + 1;
    static constexpr std::size_t kGenerationDrawVertexModule = kGenerationModule + 1;
    static constexpr std::size_t kGenerationDrawFragmentModule = kGenerationModule + 2;
    static constexpr std::size_t kSubsurfaceVertexModule = kGenerationDrawFragmentModule + 1;
    static constexpr std::size_t kSubsurfaceFragmentModule = kSubsurfaceVertexModule + 1;
    static constexpr std::size_t kMeshSubsurfaceFragmentModule = kSubsurfaceFragmentModule + 1;
    static constexpr std::size_t kStages3DModule = kMeshSubsurfaceFragmentModule + 1;
    static constexpr std::size_t kSdfgiModule = kStages3DModule + 1;
    static constexpr std::size_t kSdfgiVoxelizeModule = kSdfgiModule + 1;
    static constexpr std::size_t kSdfgiGatherVertexModule = kSdfgiVoxelizeModule + 1;
    static constexpr std::size_t kSdfgiGatherFragmentModule = kSdfgiGatherVertexModule + 1;
    static constexpr std::size_t kSkinModule = kSdfgiGatherFragmentModule + 1;
    static constexpr std::size_t kCullModule = kSkinModule + 1;
    static constexpr std::size_t kMeshInstancedVertexModule = kCullModule + 1;
    static constexpr std::size_t kMeshMotionInstancedVertexModule = kMeshInstancedVertexModule + 1;
    static constexpr std::size_t kGraphModule = kMeshMotionInstancedVertexModule + 1;
    static constexpr std::size_t kGrainsModule = kGraphModule + 1;
    static constexpr std::size_t kMeshBlendIdFragmentModule = kGrainsModule + 1;
    static constexpr std::size_t kMeshBlendVertexModule = kMeshBlendIdFragmentModule + 1;
    static constexpr std::size_t kMeshBlendFragmentModule = kMeshBlendVertexModule + 1;
    static constexpr std::size_t kSpriteLayout = 0;
    static constexpr std::size_t kMaterialLayout = 1;
    static constexpr std::size_t kProcessLayout = 2;
    static constexpr std::size_t kDrawLayout = 3;
    static constexpr std::size_t kEmitLayout = 4;
    static constexpr std::size_t kMeshLayout = 5;
    static constexpr std::size_t kShadowLayout = 6;
    static constexpr std::size_t kPostLayout = 7;
    static constexpr std::size_t kSkyLayout = 8;
    static constexpr std::size_t kRadianceLayout = 9;
    static constexpr std::size_t kMeshClusteredLayout = 10;
    static constexpr std::size_t kForwardPostLayout = 11;
    static constexpr std::size_t kSsaoLayout = 12;
    static constexpr std::size_t kSsrLayout = 13;
    static constexpr std::size_t kTaaLayout = 14;
    static constexpr std::size_t kFsr2Layout = 15; // one for each Fsr2Pass
    static constexpr std::size_t kFsr2ReconstructLayout = kFsr2Layout + kFsr2Passes;
    static constexpr std::size_t kFogLayout = kFsr2ReconstructLayout + 1;
    static constexpr std::size_t kFogSkyLayout = kFogLayout + 1;
    static constexpr std::size_t kFsr3Layout = kFogSkyLayout + 1; // one for each Fsr3Pass
    static constexpr std::size_t kFsr3ReconstructLayout = kFsr3Layout + kFsr3Passes;
    static constexpr std::size_t kMesh3DLayout = kFsr3ReconstructLayout + 1;
    static constexpr std::size_t kMeshGameLayout = kMesh3DLayout + 1;
    static constexpr std::size_t kMeshClusteredGameLayout = kMeshGameLayout + 1;
    static constexpr std::size_t kShadowGameLayout = kMeshClusteredGameLayout + 1;
    static constexpr std::size_t kGenerationLayout = kShadowGameLayout + 1;
    static constexpr std::size_t kGenerationDrawLayout = kGenerationLayout + 1;
    static constexpr std::size_t kSubsurfaceLayout = kGenerationDrawLayout + 1;
    static constexpr std::size_t kStages3DLayout = kSubsurfaceLayout + 1;
    static constexpr std::size_t kSdfgiLayout = kStages3DLayout + 1;
    static constexpr std::size_t kSdfgiVoxelizeLayout = kSdfgiLayout + 1;
    static constexpr std::size_t kSdfgiGatherLayout = kSdfgiVoxelizeLayout + 1;
    static constexpr std::size_t kSkinLayout = kSdfgiGatherLayout + 1;
    static constexpr std::size_t kCullLayout = kSkinLayout + 1;
    static constexpr std::size_t kCompositorLayout = kCullLayout + 1;
    static constexpr std::size_t kGraphLayout = kCompositorLayout + 1;
    static constexpr std::size_t kGrainsLayout = kGraphLayout + 1;
    static constexpr std::size_t kMeshBlendLayout = kGrainsLayout + 1;
    static constexpr std::size_t kMeshBlendIdLayout = kMeshBlendLayout + 1;

    WGPUInstance instance_;
    WGPUDevice device_;
    WGPUQueue queue_;
    SDL_Window* window_;
    WGPUSurface surface_ = nullptr;
    WGPUTextureFormat surface_format_ = WGPUTextureFormat_BGRA8Unorm;
    std::uint32_t surface_width_ = 0;
    std::uint32_t surface_height_ = 0;
    bool can_wait_ = false; // Asyncify lets read_texture wait for the GPU
    // Which formats the GPU samples, by TextureFormat.
    std::array<bool, 4> sampled_{true, false, false, true};
    std::array<WGPUShaderModule, kMeshBlendFragmentModule + 1> modules_{};
    std::vector<Pipeline> pipelines_;
    std::unordered_map<ShaderId, GameShader> game_shaders_;
    std::vector<ShaderId> retired_shaders_; // destroyed during the frame being built
    std::uint32_t next_shader_ = 1;
    std::array<WGPUComputePipeline, kComputeKinds> compute_pipelines_{}; // by ComputeKind
    WGPUBindGroupLayout empty_layout_ = nullptr;
    WGPUBindGroupLayout vertex_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout sprite_textures_layout_ = nullptr;
    WGPUBindGroupLayout material_textures_layout_ = nullptr;
    WGPUBindGroupLayout fragment_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout process_inputs_layout_ = nullptr;
    WGPUBindGroupLayout process_outputs_layout_ = nullptr;
    WGPUBindGroupLayout draw_inputs_layout_ = nullptr;
    WGPUBindGroupLayout draw_outputs_layout_ = nullptr;
    WGPUBindGroupLayout emit_outputs_layout_ = nullptr;
    WGPUBindGroupLayout mesh_3d_inputs_layout_ = nullptr;
    WGPUBindGroupLayout stages_outputs_layout_ = nullptr;
    WGPUBindGroupLayout compute_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout mesh_vertex_layout_ = nullptr;
    WGPUBindGroupLayout mesh_textures_layout_ = nullptr;
    WGPUBindGroupLayout mesh_fragment_layout_ = nullptr;
    WGPUBindGroupLayout mesh_game_fragment_layout_ = nullptr; // with a spatial shader's uniforms
    WGPUBindGroupLayout mesh_game_vertex_layout_ = nullptr;   // the same for its vertex stage
    // A spatial shader's shadow passes': its texture params, and its uniforms in each stage.
    WGPUBindGroupLayout game_shadow_textures_layout_ = nullptr;
    WGPUBindGroupLayout shadow_game_vertex_layout_ = nullptr;
    WGPUBindGroupLayout shadow_game_fragment_layout_ = nullptr;
    WGPUBindGroupLayout mesh_clusters_layout_ = nullptr;
    WGPUBindGroupLayout mesh_instances_layout_ = nullptr;
    WGPUBindGroupLayout shadow_vertex_layout_ = nullptr;
    WGPUBindGroupLayout shadow_fragment_layout_ = nullptr;
    WGPUBindGroupLayout post_textures_layout_ = nullptr;
    WGPUBindGroupLayout post_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout forward_textures_layout_ = nullptr;
    WGPUBindGroupLayout forward_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout sky_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout cube_texture_layout_ = nullptr;
    WGPUBindGroupLayout filter_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout ssao_textures_layout_ = nullptr;
    WGPUBindGroupLayout ssao_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout ssr_textures_layout_ = nullptr;
    WGPUBindGroupLayout ssr_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout taa_textures_layout_ = nullptr;
    WGPUBindGroupLayout taa_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout subsurface_textures_layout_ = nullptr;
    WGPUBindGroupLayout subsurface_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout mesh_blend_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout mesh_blend_id_fragment_layout_ = nullptr;
    std::array<WGPUBindGroupLayout, kFsr2Passes> fsr2_textures_layouts_{};
    WGPUBindGroupLayout fsr2_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout fsr2_storage_layout_ = nullptr;
    WGPUBindGroupLayout fsr2_compute_textures_layout_ = nullptr;
    WGPUBindGroupLayout fsr2_compute_storage_layout_ = nullptr;
    WGPUBindGroupLayout fsr2_compute_uniforms_layout_ = nullptr;
    std::array<WGPUBindGroupLayout, kFsr3Passes> fsr3_textures_layouts_{};
    WGPUBindGroupLayout fsr3_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout fsr3_compute_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout fog_textures_layout_ = nullptr;
    WGPUBindGroupLayout fog_output_layout_ = nullptr;
    WGPUBindGroupLayout fog_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout fog_sky_storage_layout_ = nullptr;
    WGPUBindGroupLayout fog_sky_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout generation_textures_layout_ = nullptr;
    WGPUBindGroupLayout generation_storage_layout_ = nullptr;
    WGPUBindGroupLayout generation_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout generation_draw_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_inputs_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_buffers_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_voxelize_inputs_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_sums_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_voxelize_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_gather_buffers_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_gather_textures_layout_ = nullptr;
    WGPUBindGroupLayout sdfgi_gather_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout skin_inputs_layout_ = nullptr;
    WGPUBindGroupLayout skin_output_layout_ = nullptr;
    WGPUBindGroupLayout skin_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout graph_inputs_layout_ = nullptr;
    WGPUBindGroupLayout graph_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout grains_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout cull_inputs_layout_ = nullptr;
    WGPUBindGroupLayout cull_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout compositor_textures_layout_ = nullptr;
    WGPUBindGroupLayout compositor_uniforms_layout_ = nullptr;
    std::array<WGPUPipelineLayout, kMeshBlendIdLayout + 1> pipeline_layouts_{};
    std::array<WGPUSampler, 4> samplers_{}; // by sampler_index
    GpuTexture white_;
    std::unordered_map<TextureId, Texture> textures_;
    std::uint32_t next_texture_ = 1;
    std::vector<GpuTexture> pending_textures_;
    std::vector<WGPURenderPipeline> pending_pipelines_;
    std::unordered_map<TextureBindings, WGPUBindGroup, BindingsHash> texture_groups_;
    WGPUBuffer vertex_buffer_ = nullptr;
    std::uint64_t vertex_capacity_ = 0;
    // The uniforms of what is being sent, and the buffer and groups they go through.
    UniformBlocks uniforms_;
    WGPUBuffer uniform_buffer_ = nullptr;
    std::uint64_t uniform_capacity_ = 0;
    WGPUBindGroup vertex_uniforms_group_ = nullptr;
    WGPUBindGroup fragment_uniforms_group_ = nullptr;
    WGPUBindGroup compute_uniforms_group_ = nullptr;
    WGPUBindGroup mesh_vertex_group_ = nullptr;
    WGPUBindGroup mesh_fragment_group_ = nullptr;
    WGPUBindGroup mesh_game_fragment_group_ = nullptr;
    WGPUBindGroup mesh_game_vertex_group_ = nullptr;
    WGPUBindGroup shadow_game_vertex_group_ = nullptr;
    WGPUBindGroup shadow_game_fragment_group_ = nullptr;
    WGPUBindGroup shadow_vertex_group_ = nullptr;
    WGPUBindGroup shadow_fragment_group_ = nullptr;
    WGPUBindGroup post_uniforms_group_ = nullptr;
    WGPUBindGroup forward_uniforms_group_ = nullptr;
    WGPUBindGroup sky_uniforms_group_ = nullptr;
    WGPUBindGroup filter_uniforms_group_ = nullptr;
    WGPUBindGroup ssao_uniforms_group_ = nullptr;
    WGPUBindGroup ssr_uniforms_group_ = nullptr;
    WGPUBindGroup taa_uniforms_group_ = nullptr;
    WGPUBindGroup subsurface_uniforms_group_ = nullptr;
    WGPUBindGroup mesh_blend_uniforms_group_ = nullptr;
    WGPUBindGroup mesh_blend_id_fragment_group_ = nullptr;
    WGPUBindGroup fsr2_uniforms_group_ = nullptr;
    WGPUBindGroup fsr2_compute_uniforms_group_ = nullptr;
    WGPUBindGroup fsr3_uniforms_group_ = nullptr;
    WGPUBindGroup fsr3_compute_uniforms_group_ = nullptr;
    WGPUBindGroup fog_uniforms_group_ = nullptr;
    WGPUBindGroup fog_sky_uniforms_group_ = nullptr;
    WGPUBindGroup generation_uniforms_group_ = nullptr;
    WGPUBindGroup generation_draw_uniforms_group_ = nullptr;
    WGPUBindGroup sdfgi_uniforms_group_ = nullptr;
    WGPUBindGroup sdfgi_voxelize_uniforms_group_ = nullptr;
    WGPUBindGroup sdfgi_gather_uniforms_group_ = nullptr;
    WGPUBindGroup skin_uniforms_group_ = nullptr;
    WGPUBindGroup graph_uniforms_group_ = nullptr;
    WGPUBindGroup grains_uniforms_group_ = nullptr;
    WGPUBindGroup cull_uniforms_group_ = nullptr;
    WGPUBindGroup compositor_uniforms_group_ = nullptr;
    std::unordered_map<ParticlesId, ParticleSystem> particle_systems_;
    std::uint32_t next_particles_ = 1;
    std::vector<WGPUBuffer> pending_buffers_;
    // Jobs waiting to run, and the words they read.
    std::vector<ParticleJob> particle_jobs_;
    std::vector<Word> particle_words_;
    std::optional<std::pair<ParticleProcess, std::uint32_t>> last_material_;
    std::optional<std::pair<ParticleProcess3D, std::uint32_t>> last_material_3d_;
    std::unordered_map<Particles3DId, ParticleSystem3D> particle_systems_3d_;
    std::uint32_t next_particles_3d_ = 1;
    WGPUBuffer particle_data_ = nullptr;
    std::uint64_t particle_capacity_ = 0;
    // Bound where a process pass takes or writes no emissions.
    WGPUBuffer no_source_ = nullptr;
    WGPUBuffer no_target_ = nullptr;
    std::unordered_map<MeshId, Mesh> meshes_;
    std::uint32_t next_mesh_ = 1;
    std::vector<MeshPipeline> mesh_pipelines_;
    // The frame's clusters, the buffers they are copied to and the group binding them.
    LightClusters clusters_;
    StorageBuffer cluster_lights_;
    StorageBuffer fog_items_; // volumetric fog's volumes and VoxelGIs (fog_items)
    StorageBuffer cluster_cells_;
    // The decals' atlas, packed when their textures change, and written then; and the frame's
    // decals.
    DecalAtlasCache decal_atlas_;
    std::uint64_t decal_atlas_uploaded_ = 0;
    StorageBuffer decal_buffer_;
    StorageBuffer decal_atlas_buffer_;
    WGPUBindGroup cluster_group_ = nullptr;
    WGPUBuffer cluster_fog_ = nullptr; // the fog buffer cluster_group_ binds
    GpuTexture depth_;
    std::uint32_t depth_width_ = 0;
    std::uint32_t depth_height_ = 0;
    // The frame's shadow plan, made at its first mesh draw, and what its passes draw with.
    std::optional<ShadowPlan> shadow_plan_;
    std::array<ShadowAtlasTexture, 2> shadow_atlases_{}; // directional, then positional
    GpuTexture no_shadows_; // bound for an atlas the frame doesn't draw
    WGPUSampler shadow_sampler_ = nullptr;
    std::array<WGPURenderPipeline, 3> shadow_pipelines_{}; // by CullMode
    // Game spatial shaders' shadow pipelines.
    struct GameShadowPipeline {
        ShaderId game = ShaderId::None;
        CullMode cull = CullMode::Back;
        WGPURenderPipeline pipeline = nullptr;
    };
    std::vector<GameShadowPipeline> game_shadow_pipelines_;
    // A compositor effect's pipeline, by its shader and the world's format.
    struct EffectPipeline {
        ShaderId shader{};
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
        WGPURenderPipeline pipeline = nullptr;
    };
    std::vector<EffectPipeline> effect_pipelines_;
    // The frame's compositor effects' uniforms, by the effect's place in Scene3D::effects.
    std::vector<std::uint32_t> effect_uniforms_at_;
    // A spatial shader's shadow passes' texture groups, by the textures they bind.
    std::unordered_map<TextureBindings, WGPUBindGroup, BindingsHash> game_shadow_groups_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> post_pipelines_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> sky_pipelines_;
    PostTargets post_targets_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> forward_pipelines_;
    ForwardTargets forward_targets_;
    // The textures the frame graph's transient resources take, by shape, from frame to frame, and
    // what the last frame's graph did.
    detail::TransientPool<GpuTexture> transient_pool_;
    detail::FrameGraphReport graph_report_;
    // The normal-roughness prepass's normals and depth at the frame's size, which SSAO and SSR
    // read.
    struct PrepassTargets {
        GpuTexture normals;
        GpuTexture depth;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    // SSR's textures kept for the frame's size and settings: Hi-Z's and the reflections' levels
    // copied into a texture with mipmaps each (the rest are the frame graph's).
    struct SsrTargets {
        GpuTexture hiz_mips;
        GpuTexture color_mips;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        SsrSettings settings;
    };
    std::array<WGPURenderPipeline, 3> normal_pipelines_{}; // by CullMode
    PrepassTargets prepass_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> ssao_pipelines_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> ssr_pipelines_;
    WGPURenderPipeline ssr_trace_pipeline_ = nullptr;
    SsrTargets ssr_targets_;
    // Each target's frame before, by the target (TextureId::None for the window).
    std::vector<std::pair<TextureId, SsrHistory>> ssr_histories_;
    std::array<WGPURenderPipeline, 3> motion_pipelines_{}; // TAA's prepass's, by CullMode
    WGPURenderPipeline taa_pipeline_ = nullptr;
    // Subsurface scattering's blur across and its blur down adding to the world (made for the
    // world's format, kHdrFormat in the clustered renderer); its textures are the frame graph's.
    WGPURenderPipeline subsurface_pipeline_ = nullptr;
    WGPURenderPipeline subsurface_add_pipeline_ = nullptr;
    // Mesh blending's pass into the world, by its format (the slots pass's are mesh_pipelines_).
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> mesh_blend_pipelines_;
    // Each target's frames before for TAA, by the target.
    std::vector<std::pair<TextureId, TaaHistory>> taa_histories_;
    // FSR 2's pipelines by Fsr2Pass, its reconstruct pass's, the textures a frame's passes draw
    // into (the world and motion vectors at the render size, which the sky and meshes draw, and
    // the passes' own), the reconstructed depths, the sizes they were made for (the render size,
    // then the frame's), and each target's frames before, by the target.
    struct Fsr2Textures {
        GpuTexture color;
        GpuTexture velocity;
        GpuTexture luma_mip;
        GpuTexture dilated_depth;
        GpuTexture lock_luma;
        GpuTexture prepared;
        GpuTexture reactive;
        GpuTexture new_locks;
        // FSR 3's, whose locks are new_locks.
        GpuTexture dilated_motion;
        GpuTexture farthest_depth;
        GpuTexture farthest_half; // at half the render size, as the next two
        std::array<GpuTexture, kFsr3ShadingLevels> levels{};
        GpuTexture shading_change;
        GpuTexture masks;
        GpuTexture instability;
        WGPUBuffer reconstructed = nullptr;
        std::uint64_t reconstructed_bytes = 0;
        std::array<std::uint32_t, 4> sizes{};
        bool fsr3 = false;
    };
    std::array<WGPURenderPipeline, kFsr2Passes> fsr2_pipelines_{};
    WGPUComputePipeline fsr2_reconstruct_ = nullptr;
    std::array<WGPURenderPipeline, kFsr3Passes> fsr3_pipelines_{};
    WGPUComputePipeline fsr3_reconstruct_ = nullptr;
    // Volumetric fog: each target's frames, the passes' pipeline, the sky's pipelines and the
    // buffer the meshes bind in its place without it.
    std::vector<std::pair<TextureId, FogFrames>> fog_frames_;
    WGPUComputePipeline fog_pipeline_ = nullptr;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> fog_sky_pipelines_;
    // Frame generation: each target's frames, the passes' pipeline and the draw pass's pipelines
    // by format.
    std::vector<std::pair<TextureId, GenerationFrames>> generation_frames_;
    // Motion blur: each target's frames.
    std::vector<std::pair<TextureId, MotionBlurFrames>> motion_blur_frames_;
    WGPUComputePipeline generation_pipeline_ = nullptr;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> generation_draw_pipelines_;
    // SDFGI's buffers by target, its passes' pipelines, the frame's items and its planned work.
    std::vector<std::pair<TextureId, SdfgiFrames>> sdfgi_frames_;
    WGPUComputePipeline sdfgi_pipeline_ = nullptr;
    WGPUComputePipeline sdfgi_voxelize_pipeline_ = nullptr;
    WGPURenderPipeline sdfgi_gather_pipeline_ = nullptr;
    StorageBuffer sdfgi_items_;
    std::optional<SdfgiWork> sdfgi_work_;
    bool sdfgi_failure_logged_ = false;
    // Skins, the skin_mesh calls waiting for the next frame, their joints and shape weights,
    // the buffer those go in and the skinning pipeline.
    std::unordered_map<SkinId, WebSkin> skins_;
    std::uint32_t next_skin_ = 1;
    std::vector<SkinJob> skin_jobs_;
    std::vector<std::uint32_t> skin_poses_;
    WGPUBuffer skin_poses_buffer_ = nullptr;
    std::uint64_t skin_poses_capacity_ = 0;
    WGPUComputePipeline skin_pipeline_ = nullptr;
    // Texture graphs' passes, made at the first bake.
    WGPUComputePipeline graph_pipeline_ = nullptr;
    WGPUComputePipeline grains_pipeline_ = nullptr;
    // Culling the camera's mesh draws and drawing runs of them as instances (prepare_cull,
    // encode_cull): the pipeline, the draws' records, runs and order, what mesh_cull.hlsl writes
    // (the runs' indirect arguments, the draws' flags and the runs' draws in view), each draw's
    // Instance, and the group binding the last two for the mesh passes that aren't clustered.
    WGPUComputePipeline cull_pipeline_ = nullptr;
    StorageBuffer cull_records_;
    StorageBuffer cull_outputs_;
    StorageBuffer mesh_instances_;
    WGPUBindGroup mesh_instances_group_ = nullptr;
    // The most a storage binding and a buffer may hold, as the device was made with.
    std::uint64_t max_storage_binding_ = 128U << 20U;
    std::uint64_t max_buffer_ = 256U << 20U;
    WGPUBuffer no_fog_ = nullptr;
    Fsr2Textures fsr2_textures_;
    std::vector<std::pair<TextureId, Fsr2Frames>> fsr2_frames_;
    // The radiance meshes are lit by: the raw cube the sky draws into and the one filtered from
    // it, and what they hold (nullopt to draw them again).
    struct RadianceCubes {
        CubeTexture raw;
        CubeTexture filtered;
        std::uint32_t size = 0;
        std::optional<RadianceKey> key;
    };
    RadianceCubes radiance_;
    std::vector<CubeTexture> pending_cubes_;
    std::array<WGPURenderPipeline, 2> radiance_pipelines_{}; // the sky's, then the filter's
    WGPUSampler radiance_sampler_ = nullptr;
    CubeTexture no_radiance_; // bound when the frame's meshes have none
    // Reflection probes: each atlas's cubes by its texture, the raw cube captures draw into and
    // its size, the filter's pipeline into half floats, and what meshes bind with no probes.
    std::unordered_map<TextureId, CubeTexture> atlases_;
    CubeTexture probe_raw_;
    std::uint32_t probe_raw_size_ = 0;
    WGPURenderPipeline probe_pipeline_ = nullptr;
    CubeTexture no_probes_;
    StorageBuffer probe_buffer_; // the frame's probes, as the mesh pass reads them
    // SSAO's and SSR's last passes draw into the screen array, which the mesh pass reads;
    // no_screen_ is bound in frames with neither.
    ScreenArray screen_;
    ScreenArray no_screen_;
    bool radiance_prepared_ = false; // at the frame's first mesh draw
    bool radiance_draws_ = false;    // whether end_frame draws the radiance again

    // The frame being built. A skipped frame draws nothing.
    bool in_frame_ = false;
    bool frame_drawn_ = false;
    Frame frame_;
    WGPUTexture frame_texture_ = nullptr; // the canvas's, when drawing to the window
    WGPUTextureView frame_view_ = nullptr;
    WGPUTextureFormat frame_format_ = kTextureFormat;
    std::uint32_t frame_width_ = 0;
    std::uint32_t frame_height_ = 0;
    // The size the sky and meshes draw at: FSR 2's render size, or the frame's.
    std::uint32_t scene_width_ = 0;
    std::uint32_t scene_height_ = 0;
    std::vector<Vertex2D> vertices_;
    std::vector<Batch> batches_;
    std::uint32_t particle_vertices_ = 0; // the particles' quads, after vertices_
    // The frame's mesh draws, and what each binds.
    std::vector<MeshDraw> mesh_draws_;
    std::vector<MeshBatch> mesh_batches_;
    VsyncMode vsync_ = VsyncMode::Enabled;
    Stats stats_;
};

} // namespace

bool webgpu_available() {
    return slash_webgpu_ready() != 0;
}

Result<std::unique_ptr<RenderDevice>> create_webgpu_device(const DeviceOptions& options) {
    if (!webgpu_available()) {
        return make_error(ErrorCode::PlatformFailure,
                          "WebGPU doesn't work here: " + take_string(slash_webgpu_unavailable()));
    }
    // Waiting for the GPU, which only reading back needs, takes Asyncify.
    const WGPUInstanceFeatureName wait = WGPUInstanceFeatureName_TimedWaitAny;
    WGPUInstanceDescriptor info = WGPU_INSTANCE_DESCRIPTOR_INIT;
    if (wgpuHasInstanceFeature(wait) != 0) {
        info.requiredFeatureCount = 1;
        info.requiredFeatures = &wait;
    }
    WGPUInstance instance = wgpuCreateInstance(&info);
    WGPUDevice device = slash_webgpu_import_device(instance);
    auto gpu = std::make_unique<WebGpuDevice>(instance, device, options.window);
    if (auto ready = gpu->init(); !ready) {
        return ready.error();
    }
    log::info("render device created",
              {{"backend", backend_name(gpu->backend())}, {"window", options.window != nullptr}});
    return std::unique_ptr<RenderDevice>(std::move(gpu));
}

} // namespace slash::render::detail

#endif // __EMSCRIPTEN__
