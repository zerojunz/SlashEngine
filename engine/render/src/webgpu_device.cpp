#ifdef __EMSCRIPTEN__

#include "webgpu_device.hpp"

#include "checks.hpp"
#include "cluster_cull.hpp"
#include "cluster_cull_shaders.hpp"
#include "cluster_shadow.hpp"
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
#include "gpu_device.hpp"
#include "grains_gpu.hpp"
#include "grains_shaders.hpp"
#include "hzb.hpp"
#include "hzb_shaders.hpp"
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
#include "persistent_scene.hpp"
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
#include "shadow_instanced_shaders.hpp"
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
#include "vis_material_shaders.hpp"
#include "vis_mesh_blend_shaders.hpp"
#include "vis_resolve_motion_shaders.hpp"
#include "vis_resolve_shaders.hpp"
#include "vis_write_shaders.hpp"
#include "visibility.hpp"
#include "volumetric_fog.hpp"
#include "volumetric_fog_shaders.hpp"
#include "volumetric_fog_sky_shaders.hpp"
#include "yuv.hpp"
#include "yuv_mip_shaders.hpp"
#include "yuv_to_rgba_shaders.hpp"

#include "slash/core/bits.hpp"
#include "slash/core/log.hpp"
#include "slash/render/image.hpp"
#include "slash/render/pipeline_order.hpp"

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
#include <map>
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

EM_JS_DEPS(slash_webgpu, "$WebGPU,$addRunDependency,$removeRunDependency,$stringToNewUTF8");

EM_JS(int, slash_webgpu_ready, (), {
    const state = Module["slashWebGpu"];
    return state && state.device ? 1 : 0;
});

EM_JS(char*, slash_webgpu_unavailable, (), {
    const state = Module["slashWebGpu"];
    return stringToNewUTF8(state ? state.unavailable : "web/webgpu.js wasn't linked");
});

EM_JS(WGPUDevice, slash_webgpu_import_device, (WGPUInstance instance),
      { return WebGPU.importJsDevice(Module["slashWebGpu"].device, instance); });

EM_JS(char*, slash_webgpu_take_error, (), {
    const state = Module["slashWebGpu"];
    return state && state.errors.length > 0 ? stringToNewUTF8(state.errors.shift()) : 0;
});

namespace slash::render::detail {
namespace {

constexpr WGPUTextureFormat kTextureFormat = WGPUTextureFormat_RGBA8Unorm;
constexpr WGPUTextureFormat kHdrFormat = WGPUTextureFormat_RGBA16Float;
constexpr WGPUTextureFormat kMeshBlendSlotFormat = WGPUTextureFormat_RGBA8Unorm;
constexpr WGPUTextureFormat kLuminanceFormat = WGPUTextureFormat_R32Float;
constexpr WGPUTextureFormat kRadianceFormat = WGPUTextureFormat_RGB10A2Unorm;
constexpr WGPUTextureFormat kDepthFormat = WGPUTextureFormat_Depth32Float;
constexpr WGPUTextureFormat kNormalFormat = WGPUTextureFormat_RGBA8Unorm;
constexpr WGPUTextureFormat kVelocityFormat = WGPUTextureFormat_RG16Float;
constexpr WGPUTextureFormat kVisBufferFormat = WGPUTextureFormat_RG32Uint;
#ifdef SLASH_RENDER_TEST_HOOKS
thread_local bool force_async_visibility = false;
#endif

constexpr std::uint64_t wgpu_format_bytes(WGPUTextureFormat format) {
    switch (format) {
    case WGPUTextureFormat_R8Unorm:
    case WGPUTextureFormat_R8Snorm:
    case WGPUTextureFormat_R8Uint:
    case WGPUTextureFormat_R8Sint:
        return 1;
    case WGPUTextureFormat_R16Float:
    case WGPUTextureFormat_R16Uint:
    case WGPUTextureFormat_R16Sint:
    case WGPUTextureFormat_RG8Unorm:
    case WGPUTextureFormat_RG8Snorm:
    case WGPUTextureFormat_RG8Uint:
    case WGPUTextureFormat_RG8Sint:
        return 2;
    case WGPUTextureFormat_RGBA16Float:
    case WGPUTextureFormat_RGBA16Uint:
    case WGPUTextureFormat_RGBA16Sint:
    case WGPUTextureFormat_RG32Float:
    case WGPUTextureFormat_RG32Uint:
    case WGPUTextureFormat_RG32Sint:
        return 8;
    case WGPUTextureFormat_RGBA32Float:
    case WGPUTextureFormat_RGBA32Uint:
    case WGPUTextureFormat_RGBA32Sint:
        return 16;
    default:
        return 4;
    }
}
constexpr std::uint32_t kMaxShadowAtlas = 8192;
constexpr WGPUBufferUsage kMeshVertexUsage =
    WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst | WGPUBufferUsage_Storage;
constexpr std::uint32_t kScreenLayers = 2;
constexpr std::uint32_t kSdfgiScreenLayers = 7;
constexpr std::uint32_t kMaxWorkgroups = 65535;

enum class Fsr2Pass : std::uint8_t { Luma, Dilate, DepthClip, Lock, Accumulate, Rcas };
constexpr std::size_t kFsr2Passes = 6;
constexpr std::array kFsr2LumaTargets{WGPUTextureFormat_R16Float};
constexpr std::array kFsr2DilateTargets{WGPUTextureFormat_R32Float, WGPUTextureFormat_RG16Float,
                                        WGPUTextureFormat_R16Float};
constexpr std::array kFsr2DepthClipTargets{WGPUTextureFormat_RGBA16Float,
                                           WGPUTextureFormat_RG8Unorm};
constexpr std::array kFsr2LockTargets{WGPUTextureFormat_R16Float};
constexpr std::array kFsr2AccumulateTargets{
    WGPUTextureFormat_RGBA16Float, WGPUTextureFormat_RG16Float, WGPUTextureFormat_RGBA8Unorm};
constexpr std::array kFsr2RcasTargets{WGPUTextureFormat_RGBA16Float};
constexpr std::uint32_t kFsr2Threads = 8;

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
constexpr std::array kFsr3PrepareTargets{WGPUTextureFormat_R32Float, WGPUTextureFormat_RG16Float,
                                         WGPUTextureFormat_R16Float, WGPUTextureFormat_R16Float};
constexpr std::array kFsr3PyramidTargets{WGPUTextureFormat_R16Float, WGPUTextureFormat_RG16Float};
constexpr std::array kFsr3ReduceTargets{WGPUTextureFormat_RG16Float};
constexpr std::array kFsr3ShadingChangeTargets{WGPUTextureFormat_R8Unorm};
constexpr std::array kFsr3ReactivityTargets{WGPUTextureFormat_RGBA8Unorm,
                                            WGPUTextureFormat_R8Unorm};
constexpr std::array kFsr3LockTargets{WGPUTextureFormat_R8Unorm};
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

constexpr WGPUTextureFormat gpu_format(TextureFormat format, bool srgb = false) {
    switch (format) {
    case TextureFormat::Bc7:
        return srgb ? WGPUTextureFormat_BC7RGBAUnormSrgb : WGPUTextureFormat_BC7RGBAUnorm;
    case TextureFormat::Astc4x4:
        return srgb ? WGPUTextureFormat_ASTC4x4UnormSrgb : WGPUTextureFormat_ASTC4x4Unorm;
    case TextureFormat::Rgba16F:
        return WGPUTextureFormat_RGBA16Float;
    case TextureFormat::R8:
        return WGPUTextureFormat_R8Unorm;
    case TextureFormat::R16:
    case TextureFormat::Rgba8:
        return srgb ? WGPUTextureFormat_RGBA8UnormSrgb : kTextureFormat;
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

constexpr std::uint64_t kMinVertexBytes = 64 * 1024;
constexpr std::uint64_t kUniformAlignment = 256;
constexpr std::uint32_t kCopyRowAlignment = 256;
constexpr std::uint32_t kParticleThreads = 64;
constexpr std::uint64_t kComputeUniformBytes = std::max(
    {sizeof(ProcessUniforms), sizeof(EmitUniforms), sizeof(DrawUniforms), sizeof(ProcessUniforms3D),
     sizeof(SortUniforms3D), sizeof(MeshUniforms3D), sizeof(StagesUniforms3D)});
constexpr std::uint64_t kLargestUniforms =
    std::max<std::uint64_t>({sizeof(Mat4),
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
                             sizeof(CompositorUniforms),
                             sizeof(detail::VisWriteUniforms),
                             sizeof(detail::VisPassUniforms)});
constexpr std::uint32_t kSamplerBinding = 8;
constexpr std::uint32_t kMeshSamplerBinding = 16;

enum class ShaderKind : std::uint8_t { Sprite, Material };
enum class ComputeKind : std::uint8_t { Process, Draw, Emit, Process3D, Sort3D, Mesh3D, Stages3D };
constexpr std::size_t kComputeKinds = 7;

WGPUStringView text_view(std::string_view text) {
    return {.data = text.data(), .length = text.size()};
}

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

std::string view_string(WGPUStringView text) {
    if (text.data == nullptr) {
        return {};
    }
    return {text.data, text.length == WGPU_STRLEN ? std::strlen(text.data) : text.length};
}

constexpr std::array kErrorFilters{WGPUErrorFilter_Validation, WGPUErrorFilter_OutOfMemory,
                                   WGPUErrorFilter_Internal};

std::string take_string(char* text) {
    std::string out = text != nullptr ? text : "";
    std::free(text); // NOLINT(cppcoreguidelines-no-malloc): allocated with malloc in JavaScript
    return out;
}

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

WGPUBindGroupLayoutEntry cube_entry(std::uint32_t binding) {
    WGPUBindGroupLayoutEntry entry = texture_entry(binding);
    entry.texture.viewDimension = WGPUTextureViewDimension_Cube;
    return entry;
}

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

Mat4 transposed(const Mat4& matrix) {
    Mat4 out{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            out.at((column * 4) + row) = matrix.at((row * 4) + column);
        }
    }
    return out;
}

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
        if (can_wait_) {
            while (!pending_cluster_feedback_.empty()) {
                harvest_oldest_cluster_feedback();
            }
        }
        if (frame_texture_ != nullptr) {
            wgpuTextureViewRelease(frame_view_);
            wgpuTextureRelease(frame_texture_);
        }
        cancel_buffer_watches();
        release_pending();
        clear_texture_groups();
        for (const auto& [id, texture] : textures_) {
            destroy_gpu_texture(texture.gpu);
        }
        destroy_gpu_texture(white_);
        for (const auto& [key, sampler] : samplers_) {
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
        release_vis_resources();
        while (!exposure_histories_.empty()) {
            forget_exposure(exposure_histories_.begin()->first);
        }
        release_exposure(retired_exposure_);
        transient_pool_.clear([this](const GpuTexture& texture) { retire_graph_texture(texture); });
        release_ssr_targets();
        while (!ssr_histories_.empty()) {
            forget_ssr_history(ssr_histories_.back().first);
        }
        while (!compositor_histories_.empty()) {
            forget_compositor_history(compositor_histories_.back().first);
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
        if (cluster_cull_async_) {
            cluster_cull_async_->alive = false;
            if (cluster_cull_async_->pipeline != nullptr) {
                wgpuComputePipelineRelease(std::exchange(cluster_cull_async_->pipeline, nullptr));
            }
            if (cluster_cull_async_->module != nullptr) {
                wgpuShaderModuleRelease(std::exchange(cluster_cull_async_->module, nullptr));
            }
        }
        if (hzb_async_) {
            hzb_async_->alive = false;
            if (hzb_async_->pipeline != nullptr) {
                wgpuComputePipelineRelease(std::exchange(hzb_async_->pipeline, nullptr));
            }
            if (hzb_async_->module != nullptr) {
                wgpuShaderModuleRelease(std::exchange(hzb_async_->module, nullptr));
            }
        }
        for (WGPUComputePipeline pipeline :
             {sdfgi_pipeline_, sdfgi_voxelize_pipeline_, skin_pipeline_, cull_pipeline_,
              cluster_cull_pipeline_, hzb_pipeline_, graph_pipeline_, grains_pipeline_}) {
            if (pipeline != nullptr) {
                wgpuComputePipelineRelease(pipeline);
            }
        }
        while (!hzb_histories_.empty()) {
            forget_hzb_history(hzb_histories_.back().first);
        }
        for (auto& [id, skin] : skins_) {
            for (WGPUBuffer buffer : skin.buffers) {
                destroy_buffer(buffer);
            }
        }
        destroy_buffer(skin_poses_buffer_);
        destroy_buffer(cluster_hzb_dummy_);
        for (auto& [id, mesh] : cluster_meshes_) {
            release_cluster_mesh(mesh);
        }
        release_cluster_feedback_resources();
        cancel_buffer_watches();
        for (StorageBuffer* storage :
             {&cull_frame_data_, &cull_outputs_, &scene_cull_records_, &scene_instances_,
              &cluster_scratch_, &cluster_indices_, &cluster_indices_stage_,
              &cluster_shadow_scratch_, &cluster_shadow_indices_, &cluster_shadow_indices_stage_}) {
            destroy_buffer(storage->buffer);
        }
        release_mesh_instances_group();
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
        for (WGPURenderPipeline pipeline : shadow_instanced_pipelines_) {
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
        for (const auto& [made_format, pipeline] : copy_pipelines_) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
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
              sdfgi_items_.buffer, yuv_uniform_buffer_, yuv_mip_uniform_buffer_}) {
            destroy_buffer(buffer);
        }
        for (const YuvPlane& plane : yuv_planes_) {
            destroy_gpu_texture(plane.gpu);
        }
        if (yuv_pipeline_layout_ != nullptr) {
            wgpuPipelineLayoutRelease(yuv_pipeline_layout_);
        }
        for (const auto& [format, pipeline] : yuv_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        if (yuv_uniforms_layout_ != nullptr) {
            wgpuBindGroupLayoutRelease(yuv_uniforms_layout_);
        }
        forget_texture_groups(yuv_mip_base_.gpu.view);
        destroy_gpu_texture(yuv_mip_base_.gpu);
        for (YuvMipScratch& scratch : yuv_mip_scratch_) {
            forget_texture_groups(scratch.gpu.view);
            destroy_gpu_texture(scratch.gpu);
        }
        if (yuv_mip_pipeline_layout_ != nullptr) {
            wgpuPipelineLayoutRelease(yuv_mip_pipeline_layout_);
        }
        for (const auto& [format, pipeline] : yuv_mip_pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        if (yuv_mip_uniforms_layout_ != nullptr) {
            wgpuBindGroupLayoutRelease(yuv_mip_uniforms_layout_);
        }
        if (yuv_mip_layout_ != nullptr) {
            wgpuBindGroupLayoutRelease(yuv_mip_layout_);
        }
        release_uniform_groups();
        release_cluster_group();
        for (TargetClusters& target : mesh_pass_clusters_) {
            if (target.group != nullptr) {
                wgpuBindGroupRelease(target.group);
                target.group = nullptr;
            }
            destroy_buffer(target.cells.buffer);
            target.cells.buffer = nullptr;
            target.cells.capacity = 0;
        }
        mesh_pass_clusters_.clear();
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
                                           shadow_instanced_vertex_layout_,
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
                                           cluster_cull_inputs_layout_,
                                           cluster_cull_outputs_layout_,
                                           cluster_cull_uniforms_layout_,
                                           vis_write_storage_layout_,
                                           vis_write_uniforms_layout_,
                                           vis_resolve_storage_layout_,
                                           vis_material_storage_layout_,
                                           vis_textures_layout_,
                                           vis_pass_uniforms_layout_,
                                           hzb_depth_layout_,
                                           hzb_output_layout_,
                                           hzb_uniforms_layout_,
                                           graph_inputs_layout_,
                                           graph_uniforms_layout_,
                                           grains_uniforms_layout_,
                                           compositor_textures_layout_,
                                           compositor_uniforms_layout_,
                                           compositor_compute_textures_layout_,
                                           compositor_compute_uniforms_layout_,
                                           copy_textures_layout_}) {
            if (layout != nullptr) {
                wgpuBindGroupLayoutRelease(layout);
            }
        }
        for (WGPUBindGroupLayout layout : compositor_compute_output_layouts_) {
            if (layout != nullptr) {
                wgpuBindGroupLayoutRelease(layout);
            }
        }
        for (WGPUPipelineLayout layout : compositor_compute_pipeline_layouts_) {
            if (layout != nullptr) {
                wgpuPipelineLayoutRelease(layout);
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
        if (can_wait_) {
            for (std::size_t i = 0; i < kErrorFilters.size(); ++i) {
                const ScopeResult popped = pop_error_scope_sync();
                if (popped.type != WGPUErrorType_NoError) {
                    log::warn("WebGPU reported an error during teardown",
                              {{"error", popped.message}});
                }
            }
        }
        wgpuQueueRelease(queue_);
        wgpuDeviceRelease(device_);
        wgpuInstanceRelease(instance_);
    }

    Result<void> init() {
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
                const SamplerKey key{.filter = filter, .repeat = repeat};
                samplers_.emplace(key, make_sampler(key));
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
            const auto id = static_cast<TextureId>(next_texture_++);
            atlases_[id] = make_cube(desc.width, probe_levels(desc.width), kHdrFormat, desc.cubes);
            textures_[id] = Texture{.gpu = {}, .desc = desc, .stored = desc.format};
            ++texture_epoch_;
            return id;
        }
        const TextureFormat stored = supports(desc.format) ? desc.format : TextureFormat::Rgba8;
        GpuTexture gpu = create_gpu_texture(desc, stored);
        if (!texels.empty()) {
            if (auto written = upload_texels(gpu.texture, desc, stored, texels); !written) {
                destroy_gpu_texture(gpu);
                return written.error();
            }
        }
        const auto id = static_cast<TextureId>(next_texture_++);
        textures_[id] =
            Texture{.gpu = gpu, .desc = desc, .stored = stored, .renderable = desc.render_target};
        if (desc.render_target) {
            ++render_target_count_;
            if (retired_exposure_.measured) {
                auto& meter = exposure_histories_[id];
                std::swap(meter, retired_exposure_);
                meter.measured = meter.width == desc.width && meter.height == desc.height;
            }
        }
        ++texture_epoch_;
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
            radiance_.key.reset();
        }
        return upload_texels(it->second.gpu.texture, desc, it->second.stored, texels);
    }

    Result<void> update_texture_region(TextureId texture, std::uint32_t x, std::uint32_t y,
                                       std::uint32_t width, std::uint32_t height,
                                       std::span<const std::uint8_t> texels) override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return unknown_texture(texture);
        }
        const TextureDesc& desc = it->second.desc;
        if (auto checked = check_texture_region(desc, x, y, width, height, texels); !checked) {
            return checked;
        }
        std::vector<std::uint8_t> decoded;
        TextureFormat upload_format = it->second.stored;
        if (upload_format != desc.format) {
            auto pixels = decode_mip_texels(desc.format, width, height, texels, desc.srgb);
            if (!pixels) {
                return pixels.error();
            }
            decoded = std::move(pixels.value());
            texels = decoded;
        }
        if (radiance_.key && radiance_.key->texture == texture) {
            radiance_.key.reset();
        }
        WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        destination.texture = it->second.gpu.texture;
        destination.mipLevel = 0;
        destination.origin = {.x = x, .y = y, .z = 0};
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = static_cast<std::uint32_t>(texture_mip_bytes(upload_format, width, 1));
        layout.rowsPerImage = height;
        const WGPUExtent3D extent{.width = width, .height = height, .depthOrArrayLayers = 1};
        wgpuQueueWriteTexture(queue_, &destination, texels.data(), texels.size(), &layout, &extent);
        return {};
    }

    Result<void> convert_yuv_to_rgba(const YuvUpload& yuv, TextureId target) override {
        return convert_yuv_impl(yuv, target, true, std::nullopt);
    }

    Result<void> convert_yuv_to_sampled(const YuvUpload& yuv, TextureId target,
                                        std::optional<MipMode> mip_mode) override {
        return convert_yuv_impl(yuv, target, false, mip_mode);
    }

    Result<void> convert_yuv_impl(const YuvUpload& yuv, TextureId target,
                                  bool require_render_target, std::optional<MipMode> mip_mode) {
        const std::string_view op =
            require_render_target ? "convert_yuv_to_rgba" : "convert_yuv_to_sampled";
        if (in_frame_) {
            return frame_in_progress(op);
        }
        const auto it = textures_.find(target);
        if (it == textures_.end()) {
            return unknown_texture(target);
        }
        const TextureDesc& target_desc = it->second.desc;
        if (auto checked = check_yuv_upload(yuv, target_desc, target, require_render_target);
            !checked) {
            return checked;
        }
        const TextureFormat plane_format = yuv.bits > 8 ? TextureFormat::R16 : TextureFormat::R8;
        if (!supports(plane_format)) {
            auto payload =
                detail::yuv_to_sampled_cpu_chain(yuv, target_desc, require_render_target, mip_mode);
            if (!payload) {
                return payload.error();
            }
            return update_texture(target, payload.value());
        }
        const MipMode resolved_mode = detail::resolve_yuv_mip_mode(target_desc, mip_mode);
        const WGPUTextureFormat target_wgpu_format =
            gpu_format(target_desc.format, target_desc.srgb);
        const std::uint32_t target_levels = effective_mip_levels(target_desc);
        if (!it->second.renderable) {
            forget_texture_groups(it->second.gpu.view);
            destroy_gpu_texture(it->second.gpu);
            TextureDesc renderable_desc = target_desc;
            renderable_desc.render_target = true;
            it->second.gpu = create_gpu_texture(renderable_desc, it->second.stored);
            it->second.renderable = true;
        }
        const WGPUTextureFormat base_format = WGPUTextureFormat_RGBA8Unorm;
        const WGPUTextureFormat scratch_format = WGPUTextureFormat_RGBA32Float;
        auto pipeline = yuv_pipeline_for(target_levels > 1U ? base_format : target_wgpu_format);
        if (!pipeline) {
            return pipeline.error();
        }
        WGPURenderPipeline scratch_mip_pipeline = nullptr;
        WGPURenderPipeline publish_mip_pipeline = nullptr;
        if (target_levels > 1U) {
            auto made_scratch = yuv_mip_pipeline_for(scratch_format);
            if (!made_scratch) {
                return made_scratch.error();
            }
            scratch_mip_pipeline = made_scratch.value();
            auto made_publish = yuv_mip_pipeline_for(target_wgpu_format);
            if (!made_publish) {
                return made_publish.error();
            }
            publish_mip_pipeline = made_publish.value();
            ensure_yuv_mip_scratch(yuv_mip_base_, target_desc.width, target_desc.height,
                                   base_format);
            const auto [mip1_w, mip1_h] = mip_size(target_desc.width, target_desc.height, 1U);
            ensure_yuv_mip_scratch(yuv_mip_scratch_[0], mip1_w, mip1_h, scratch_format);
            if (target_levels > 2U) {
                const auto [mip2_w, mip2_h] = mip_size(target_desc.width, target_desc.height, 2U);
                ensure_yuv_mip_scratch(yuv_mip_scratch_[1], mip2_w, mip2_h, scratch_format);
            }
        }
        const YuvPlaneSize chroma = yuv_chroma_size(yuv);
        const std::size_t plane_count = yuv.monochrome ? 1U : 3U;
        const std::size_t bpp = 1U;
        for (std::size_t i = 0; i < plane_count; ++i) {
            const std::uint32_t w = i == 0 ? yuv.width : chroma.width;
            const std::uint32_t h = i == 0 ? yuv.height : chroma.height;
            YuvPlane& plane = yuv_planes_.at(i);
            if (plane.gpu.texture == nullptr || plane.width != w || plane.height != h ||
                plane.format != plane_format) {
                destroy_gpu_texture(plane.gpu);
                plane = {
                    .gpu = create_gpu_texture(
                        {.width = w, .height = h, .filter = Filter::Linear, .format = plane_format},
                        plane_format),
                    .width = w,
                    .height = h,
                    .format = plane_format};
            }
            const std::ptrdiff_t stride = i == 0 ? yuv.strides[0] : yuv.strides[1];
            const std::size_t row_bytes = std::size_t{w} * bpp;
            const void* data = yuv.planes[i];
            if (stride != static_cast<std::ptrdiff_t>(row_bytes)) {
                detail::pack_yuv_plane(yuv.planes[i], stride, w, h, bpp, yuv_pack_);
                data = yuv_pack_.data();
            }
            WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            destination.texture = plane.gpu.texture;
            destination.mipLevel = 0;
            WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            layout.bytesPerRow = static_cast<std::uint32_t>(row_bytes);
            layout.rowsPerImage = h;
            const WGPUExtent3D extent{.width = w, .height = h, .depthOrArrayLayers = 1};
            wgpuQueueWriteTexture(queue_, &destination, data, row_bytes * h, &layout, &extent);
        }
        const detail::YuvUniforms uniforms =
            detail::yuv_uniforms(yuv, target_levels == 1U && target_desc.srgb);
        wgpuQueueWriteBuffer(queue_, yuv_uniform_buffer_, 0, &uniforms, sizeof(uniforms));
        WGPUSampler y_sampler = sampler_for({.filter = Filter::Nearest, .repeat = false});
        WGPUSampler c_sampler = sampler_for({.filter = yuv.chroma_filter, .repeat = false});
        const std::array<WGPUTextureView, 3> views{
            yuv_planes_[0].gpu.view,
            yuv.monochrome ? yuv_planes_[0].gpu.view : yuv_planes_[1].gpu.view,
            yuv.monochrome ? yuv_planes_[0].gpu.view : yuv_planes_[2].gpu.view};
        std::array<WGPUBindGroupEntry, 6> tex_entries{};
        for (std::uint32_t slot = 0; slot < 3; ++slot) {
            tex_entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            tex_entries.at(slot).binding = slot;
            tex_entries.at(slot).textureView = views.at(slot);
            tex_entries.at(3 + slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            tex_entries.at(3 + slot).binding = kSamplerBinding + slot;
            tex_entries.at(3 + slot).sampler = slot == 0 ? y_sampler : c_sampler;
        }
        WGPUBindGroup tex_group = bind_group(post_textures_layout_, tex_entries);
        WGPUBindGroupEntry uni_entry = WGPU_BIND_GROUP_ENTRY_INIT;
        uni_entry.binding = 0;
        uni_entry.buffer = yuv_uniform_buffer_;
        uni_entry.size = sizeof(detail::YuvUniforms);
        const std::array uni_entries{uni_entry};
        WGPUBindGroup uni_group = bind_group(yuv_uniforms_layout_, uni_entries);

        WGPUTextureViewDescriptor mip0_desc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        mip0_desc.format = target_wgpu_format;
        mip0_desc.dimension = WGPUTextureViewDimension_2D;
        mip0_desc.baseMipLevel = 0;
        mip0_desc.mipLevelCount = 1;
        mip0_desc.baseArrayLayer = 0;
        mip0_desc.arrayLayerCount = 1;
        WGPUTextureView level0_view =
            target_levels > 1U ? wgpuTextureCreateView(it->second.gpu.texture, &mip0_desc)
                               : it->second.gpu.view;

        WGPUCommandEncoderDescriptor enc_desc = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, &enc_desc);
        WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        attachment.view = target_levels > 1U ? yuv_mip_base_.gpu.view : level0_view;
        attachment.loadOp = WGPULoadOp_Clear;
        attachment.storeOp = WGPUStoreOp_Store;
        attachment.clearValue = {0.0, 0.0, 0.0, 1.0};
        WGPURenderPassDescriptor pass_desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass_desc.colorAttachmentCount = 1;
        pass_desc.colorAttachments = &attachment;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &pass_desc);
        wgpuRenderPassEncoderSetViewport(pass, 0.0F, 0.0F, static_cast<float>(target_desc.width),
                                         static_cast<float>(target_desc.height), 0.0F, 1.0F);
        wgpuRenderPassEncoderSetScissorRect(pass, 0, 0, target_desc.width, target_desc.height);
        wgpuRenderPassEncoderSetPipeline(pass, pipeline.value());
        wgpuRenderPassEncoderSetBindGroup(pass, 2, tex_group, 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(pass, 3, uni_group, 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);

        std::vector<WGPUTextureView> mip_views;
        std::vector<WGPUBindGroup> mip_groups;
        WGPUBindGroup mip_uni_group = nullptr;
        if (target_levels > 1U) {
            constexpr std::size_t kMipUniformStride = 256;
            const std::size_t total_passes = 1U + (std::size_t{target_levels - 1U} * 2U);
            std::vector<std::uint8_t> mip_params(total_passes * kMipUniformStride, 0);
            const std::uint32_t mode_flag = detail::yuv_mip_mode_flag(resolved_mode);
            const std::uint32_t srgb_flag = target_desc.srgb ? 1U : 0U;
            std::size_t pass_index = 0;
            {
                const detail::YuvMipUniforms pub0{
                    .dims = {target_desc.width, target_desc.height, target_desc.width,
                             target_desc.height},
                    .flags = {static_cast<std::uint32_t>(detail::YuvMipPass::Publish), mode_flag,
                              1U, srgb_flag}};
                std::memcpy(mip_params.data() + (pass_index * kMipUniformStride), &pub0,
                            sizeof(pub0));
                ++pass_index;
            }
            std::uint32_t src_w = target_desc.width;
            std::uint32_t src_h = target_desc.height;
            for (std::uint32_t level = 1U; level < target_levels; ++level) {
                const auto [dst_w, dst_h] = mip_size(target_desc.width, target_desc.height, level);
                const detail::YuvMipUniforms down{
                    .dims = {src_w, src_h, dst_w, dst_h},
                    .flags = {static_cast<std::uint32_t>(detail::YuvMipPass::Downsample), mode_flag,
                              level == 1U ? 1U : 0U, 0U}};
                std::memcpy(mip_params.data() + (pass_index * kMipUniformStride), &down,
                            sizeof(down));
                ++pass_index;
                const detail::YuvMipUniforms pub{
                    .dims = {dst_w, dst_h, dst_w, dst_h},
                    .flags = {static_cast<std::uint32_t>(detail::YuvMipPass::Publish), mode_flag,
                              0U, srgb_flag}};
                std::memcpy(mip_params.data() + (pass_index * kMipUniformStride), &pub,
                            sizeof(pub));
                ++pass_index;
                src_w = dst_w;
                src_h = dst_h;
            }
            wgpuQueueWriteBuffer(queue_, yuv_mip_uniform_buffer_, 0, mip_params.data(),
                                 mip_params.size());
            WGPUBindGroupEntry mip_uni_entry = WGPU_BIND_GROUP_ENTRY_INIT;
            mip_uni_entry.binding = 0;
            mip_uni_entry.buffer = yuv_mip_uniform_buffer_;
            mip_uni_entry.size = sizeof(detail::YuvMipUniforms);
            const std::array mip_uni_entries{mip_uni_entry};
            mip_uni_group = bind_group(yuv_mip_uniforms_layout_, mip_uni_entries);

            WGPUBindGroupEntry base_tex_entry = WGPU_BIND_GROUP_ENTRY_INIT;
            base_tex_entry.binding = 0;
            base_tex_entry.textureView = yuv_mip_base_.gpu.view;
            const std::array base_tex_entries{base_tex_entry};
            WGPUBindGroup base_group = bind_group(yuv_mip_layout_, base_tex_entries);
            mip_groups.push_back(base_group);
            std::array<WGPUBindGroup, 2> scratch_groups{};
            const std::size_t scratch_count = target_levels > 2U ? 2U : 1U;
            for (std::size_t i = 0; i < scratch_count; ++i) {
                WGPUBindGroupEntry mip_tex_entry = WGPU_BIND_GROUP_ENTRY_INIT;
                mip_tex_entry.binding = 0;
                mip_tex_entry.textureView = yuv_mip_scratch_.at(i).gpu.view;
                const std::array mip_tex_entries{mip_tex_entry};
                scratch_groups.at(i) = bind_group(yuv_mip_layout_, mip_tex_entries);
                mip_groups.push_back(scratch_groups.at(i));
            }

            const auto encode_mip_pass = [&](WGPURenderPipeline pass_pipeline,
                                             WGPUTextureView dst_view, std::uint32_t dst_w,
                                             std::uint32_t dst_h, WGPUBindGroup src_group,
                                             std::size_t uniform_index) {
                WGPURenderPassColorAttachment mip_attach = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                mip_attach.view = dst_view;
                mip_attach.loadOp = WGPULoadOp_Clear;
                mip_attach.storeOp = WGPUStoreOp_Store;
                mip_attach.clearValue = {0.0, 0.0, 0.0, 1.0};
                WGPURenderPassDescriptor mip_pass_desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                mip_pass_desc.colorAttachmentCount = 1;
                mip_pass_desc.colorAttachments = &mip_attach;
                WGPURenderPassEncoder mip_pass =
                    wgpuCommandEncoderBeginRenderPass(encoder, &mip_pass_desc);
                wgpuRenderPassEncoderSetViewport(mip_pass, 0.0F, 0.0F, static_cast<float>(dst_w),
                                                 static_cast<float>(dst_h), 0.0F, 1.0F);
                wgpuRenderPassEncoderSetScissorRect(mip_pass, 0, 0, dst_w, dst_h);
                wgpuRenderPassEncoderSetPipeline(mip_pass, pass_pipeline);
                wgpuRenderPassEncoderSetBindGroup(mip_pass, 2, src_group, 0, nullptr);
                const auto dynamic_offset =
                    static_cast<std::uint32_t>(uniform_index * kMipUniformStride);
                wgpuRenderPassEncoderSetBindGroup(mip_pass, 3, mip_uni_group, 1, &dynamic_offset);
                wgpuRenderPassEncoderDraw(mip_pass, 3, 1, 0, 0);
                wgpuRenderPassEncoderEnd(mip_pass);
                wgpuRenderPassEncoderRelease(mip_pass);
            };

            mip_views.reserve(target_levels);
            mip_views.push_back(level0_view);
            std::size_t emit_index = 0;
            encode_mip_pass(publish_mip_pipeline, level0_view, target_desc.width,
                            target_desc.height, base_group, emit_index++);
            for (std::uint32_t level = 1U; level < target_levels; ++level) {
                const auto [dst_w, dst_h] = mip_size(target_desc.width, target_desc.height, level);
                const std::size_t dst_slot = (level - 1U) & 1U;
                WGPUBindGroup src_group =
                    level == 1U ? base_group : scratch_groups.at((level - 2U) & 1U);
                encode_mip_pass(scratch_mip_pipeline, yuv_mip_scratch_.at(dst_slot).gpu.view, dst_w,
                                dst_h, src_group, emit_index++);
                WGPUTextureViewDescriptor dst_desc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
                dst_desc.format = target_wgpu_format;
                dst_desc.dimension = WGPUTextureViewDimension_2D;
                dst_desc.baseMipLevel = level;
                dst_desc.mipLevelCount = 1;
                dst_desc.baseArrayLayer = 0;
                dst_desc.arrayLayerCount = 1;
                WGPUTextureView dst_view = wgpuTextureCreateView(it->second.gpu.texture, &dst_desc);
                mip_views.push_back(dst_view);
                encode_mip_pass(publish_mip_pipeline, dst_view, dst_w, dst_h,
                                scratch_groups.at(dst_slot), emit_index++);
            }
        }
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuCommandEncoderRelease(encoder);
        wgpuQueueSubmit(queue_, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuBindGroupRelease(tex_group);
        wgpuBindGroupRelease(uni_group);
        if (mip_uni_group != nullptr) {
            wgpuBindGroupRelease(mip_uni_group);
        }
        for (WGPUBindGroup mip_group : mip_groups) {
            wgpuBindGroupRelease(mip_group);
        }
        for (WGPUTextureView mip_view : mip_views) {
            wgpuTextureViewRelease(mip_view);
        }
        if (radiance_.key && radiance_.key->texture == target) {
            radiance_.key.reset();
        }
        return can_wait_ ? scoped_errors() : reported_errors();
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
            ++texture_epoch_;
            return;
        }
        if (it->second.desc.render_target) {
            --render_target_count_;
        }
        forget_texture_groups(it->second.gpu.view);
        if (in_frame_) {
            pending_textures_.push_back(it->second.gpu);
        } else {
            destroy_gpu_texture(it->second.gpu);
        }
        textures_.erase(it);
        ++texture_epoch_;
        if (in_frame_ && texture == frame_.target) {
            active_target_destroyed_ = true;
            return;
        }
        if (const auto found = exposure_histories_.find(texture);
            !in_frame_ && render_target_count_ == 0 && exposure_histories_.size() == 1 &&
            found != exposure_histories_.end() && found->second.measured) {
            std::swap(retired_exposure_, found->second);
        }
        forget_target_histories(texture);
    }

    Result<ShaderId> create_shader(const CompiledShader& shader) override {
        if (auto checked = check_compiled_shader(shader, Backend::WebGpu); !checked) {
            return checked.error();
        }
        if (shader.type == ShaderType::Compositor && shader.compositor_compute) {
            GameShader made{.type = shader.type,
                            .compositor_outputs = shader.compositor_outputs,
                            .compositor_compute = true};
            made.compute = create_module(shader.wgsl_compute);
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = compositor_compute_pipeline_layouts_.at(
                static_cast<std::size_t>(shader.compositor_outputs - 1U));
            info.compute.module = made.compute;
            info.compute.entryPoint = text_view("cs_main");
            made.compute_pipeline = wgpuDeviceCreateComputePipeline(device_, &info);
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
        const bool spatial = shader.type == ShaderType::Spatial;
        GameShader made{.type = shader.type, .compositor_outputs = shader.compositor_outputs};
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
        if (in_frame_) {
            if (!it->second.retired) {
                it->second.retired = true;
                retired_shaders_.push_back(shader);
            }
            return;
        }
        release_shader(shader);
    }

    void release_shader(ShaderId shader) {
        const auto it = game_shaders_.find(shader);
        if (it == game_shaders_.end()) {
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
        for (WGPUBuffer buffer : {it->second.buffer, it->second.emissions}) {
            if (buffer == nullptr) {
                continue;
            }
            if (particle_jobs_.empty()) {
                destroy_buffer(buffer);
            } else {
                retire_buffer(buffer);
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
            return {};
        }
        if (material.scissor) {
            const auto clamped = clamp_scissor(*material.scissor, frame_width_, frame_height_);
            if (clamped[2] <= 0 || clamped[3] <= 0) {
                return {};
            }
        }
        if (auto pipeline = compute_pipeline(ComputeKind::Draw); !pipeline) {
            return pipeline.error();
        }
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
        particle_jobs_.push_back({.kind = ComputeKind::Draw,
                                  .particles = it->second.buffer,
                                  .amount = count / 6,
                                  .look = draw_uniforms(look, amount, trail, particle_vertices_)});
        particle_vertices_ += count;
        return {};
    }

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

    Result<Particles3DId> create_particles_3d(std::uint32_t amount) override {
        if (auto checked = check_particle_amount_3d(amount); !checked) {
            return checked.error();
        }
        if (auto pipeline = compute_pipeline(ComputeKind::Process3D); !pipeline) {
            return pipeline.error();
        }
        WGPUBuffer buffer = create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc,
                                          std::uint64_t{amount} * sizeof(Particle3D));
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
        for (WGPUBuffer buffer : {it->second.buffer, it->second.keys, it->second.snapshot}) {
            if (buffer == nullptr) {
                continue;
            }
            if (particle_jobs_.empty()) {
                destroy_buffer(buffer);
            } else {
                retire_buffer(buffer);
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
            destroy_buffer(found.vertices);
            found.vertices = create_buffer(usage, bytes);
            found.storage = true;
        }
        ParticleSystem3D& emitter = system->second;
        WGPUBuffer keys = emitter.buffer;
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
        mark_mesh_instances_dirty(mesh);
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
                               std::span<const std::span<const std::uint32_t>> lods,
                               std::span<const float> lod_distances) override {
        if (auto checked = check_mesh(vertices, indices, lods, lod_distances); !checked) {
            return checked.error();
        }
        std::vector<IndexRange> ranges;
        const std::vector<std::uint32_t> all =
            mesh_index_buffer(vertices.size(), indices, lods, ranges);
        indices = all;
        const Mesh mesh{.vertices = create_buffer(kMeshVertexUsage, vertices.size_bytes()),
                        .indices = create_buffer(WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst |
                                                     WGPUBufferUsage_Storage,
                                                 indices.size_bytes()),
                        .ranges = std::move(ranges),
                        .lod_distances = {lod_distances.begin(), lod_distances.end()},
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
        wgpuQueueWriteBuffer(queue_, found.vertices, 0, vertices.data(), vertices.size_bytes());
        found.bounds = mesh_bounds(vertices);
        mark_mesh_instances_dirty(mesh);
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
        wgpuQueueWriteBuffer(queue_, found.indices, 0, indices.data(), indices.size_bytes());
        found.ranges = {{.first = 0, .count = static_cast<std::uint32_t>(indices.size())}};
        found.lod_distances.clear();
        ++found.version;
        mark_mesh_instances_dirty(mesh);
        return {};
    }

    void set_mesh_bounds(MeshId mesh, std::array<float, 3> low,
                         std::array<float, 3> high) override {
        if (const auto it = meshes_.find(mesh); it != meshes_.end()) {
            it->second.bounds = {.low = low, .high = high};
            mark_mesh_instances_dirty(mesh);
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
            if (in_frame_) {
                retire_buffer(buffer);
            } else {
                destroy_buffer(buffer);
            }
        }
        meshes_.erase(it);
    }

    Result<MaterialId> create_material(const Material3D& material) override {
        if (in_frame_) {
            return frame_in_progress("create_material");
        }
        if (auto checked = check_material_3d(material, TextureId::None,
                                             [&](TextureId id) { return usable(id); });
            !checked) {
            return checked.error();
        }
        if (material.shader != ShaderId::None) {
            const auto found = game_shaders_.find(material.shader);
            if (found == game_shaders_.end() || found->second.retired ||
                found->second.type != ShaderType::Spatial) {
                return not_spatial_shader(material.shader);
            }
        }
        const auto id = static_cast<MaterialId>(next_material_++);
        MeshSurfaceUniforms surface = mesh_surface_uniforms(material, 0);
        apply_mesh_srgb_flags(surface, material,
                              [this](TextureId tex) { return texture_is_srgb(tex); });
        materials_[id] = StoredMaterial{.material = material,
                                        .surface = surface,
                                        .texture_epoch = texture_epoch_,
                                        .has_textures = material_has_textures(material)};
        ++stats_.scene_material_uploads;
        return id;
    }

    Result<void> update_material(MaterialId id, const Material3D& material) override {
        if (in_frame_) {
            return frame_in_progress("update_material");
        }
        const auto it = materials_.find(id);
        if (it == materials_.end()) {
            return unknown_material(id);
        }
        if (auto checked = check_material_3d(material, TextureId::None,
                                             [&](TextureId tex) { return usable(tex); });
            !checked) {
            return checked;
        }
        if (material.shader != ShaderId::None) {
            const auto found = game_shaders_.find(material.shader);
            if (found == game_shaders_.end() || found->second.retired ||
                found->second.type != ShaderType::Spatial) {
                return not_spatial_shader(material.shader);
            }
        }
        const bool uv_dirty = material_uv_changed(it->second.material, material);
        const bool keep_dirty =
            (it->second.material.shader != ShaderId::None) != (material.shader != ShaderId::None);
        MeshSurfaceUniforms surface = mesh_surface_uniforms(material, 0);
        apply_mesh_srgb_flags(surface, material,
                              [this](TextureId tex) { return texture_is_srgb(tex); });
        it->second = StoredMaterial{.material = material,
                                    .surface = surface,
                                    .texture_epoch = texture_epoch_,
                                    .has_textures = material_has_textures(material)};
        ++stats_.scene_material_uploads;
        if (uv_dirty || keep_dirty) {
            const Float4 uv1{material.uv1_scale[0], material.uv1_scale[1], material.uv1_offset[0],
                             material.uv1_offset[1]};
            const Float4 lightmap_uv = material.lightmap.uv_rect;
            const bool keep = material.shader != ShaderId::None;
            for (const auto& [inst_id, inst] : instances_) {
                if (inst.material != id || inst.slot_count == 0U) {
                    continue;
                }
                if (uv_dirty) {
                    for (std::uint32_t k = 0; k < inst.slot_count; ++k) {
                        MeshInstanceUniforms& u = scene_instances_cpu_[inst.slot_base + k];
                        u.uv1 = uv1;
                        u.lightmap_uv = lightmap_uv;
                    }
                    dirty_instances_.mark(inst.slot_base, inst.slot_count);
                }
                if (keep_dirty) {
                    const auto mesh_it = meshes_.find(inst.mesh);
                    if (mesh_it != meshes_.end() &&
                        (inst.lod == kAutoLod || inst.lod < mesh_it->second.ranges.size())) {
                        const Bounds& bounds = mesh_it->second.bounds;
                        for (std::uint32_t k = 0; k < inst.slot_count; ++k) {
                            const std::uint32_t slot = inst.slot_base + k;
                            write_cull_record(std::span<std::uint32_t>(scene_records_cpu_)
                                                  .subspan(std::size_t{slot} * kCullRecordWords,
                                                           kCullRecordWords),
                                              scene_instances_cpu_[slot].model, bounds,
                                              inst.lod_bias, inst.lod, keep);
                        }
                        dirty_records_.mark(inst.slot_base, inst.slot_count);
                    }
                }
            }
        }
        return {};
    }

    void destroy_material(MaterialId id) override { materials_.erase(id); }

    Result<MeshInstanceId> create_mesh_instance(const MeshInstanceDesc& desc) override {
        const std::array<Mat4, 1> transforms{desc.transform};
        std::span<const Mat4> previous{};
        if (desc.previous) {
            previous = {&*desc.previous, 1};
        }
        return create_mesh_instances({.mesh = desc.mesh,
                                      .material = desc.material,
                                      .transforms = transforms,
                                      .previous_transforms = previous,
                                      .layers = desc.layers,
                                      .shadows = desc.shadows,
                                      .lod = desc.lod,
                                      .lod_bias = desc.lod_bias});
    }

    Result<void> update_mesh_instance(MeshInstanceId id, const MeshInstanceDesc& desc) override {
        const std::array<Mat4, 1> transforms{desc.transform};
        std::span<const Mat4> previous{};
        if (desc.previous) {
            previous = {&*desc.previous, 1};
        }
        return update_mesh_instances(id, {.mesh = desc.mesh,
                                          .material = desc.material,
                                          .transforms = transforms,
                                          .previous_transforms = previous,
                                          .layers = desc.layers,
                                          .shadows = desc.shadows,
                                          .lod = desc.lod,
                                          .lod_bias = desc.lod_bias});
    }

    Result<MeshInstanceId> create_mesh_instances(const MultiMeshInstanceDesc& desc) override {
        if (in_frame_) {
            return frame_in_progress("create_mesh_instances");
        }
        const auto mesh_it = meshes_.find(desc.mesh);
        if (mesh_it == meshes_.end()) {
            return unknown_mesh(desc.mesh);
        }
        const auto mat_it = materials_.find(desc.material);
        if (mat_it == materials_.end()) {
            return unknown_material(desc.material);
        }
        if (auto checked = check_lod(desc.lod, mesh_it->second.ranges.size() - 1); !checked) {
            return checked.error();
        }
        if (auto checked = check_lod_bias(desc.lod_bias); !checked) {
            return checked.error();
        }
        if (auto checked = check_transforms_and_previous(desc.transforms, desc.previous_transforms);
            !checked) {
            return checked.error();
        }
        const auto count = static_cast<std::uint32_t>(desc.transforms.size());
        const std::optional<std::uint32_t> base = persistent_slots_.allocate(count);
        if (!base) {
            return instance_slots_overflow();
        }
        sync_persistent_cpu_size();
        const auto id = static_cast<MeshInstanceId>(next_instance_++);
        PersistentInstance inst;
        inst.mesh = desc.mesh;
        inst.material = desc.material;
        inst.slot_base = *base;
        inst.slot_count = count;
        inst.layers = desc.layers;
        inst.shadows = desc.shadows;
        inst.lod = desc.lod;
        inst.lod_bias = desc.lod_bias;
        write_persistent_instance_data(inst, mesh_it->second, mat_it->second.material,
                                       desc.transforms, desc.previous_transforms);
        instances_[id] = inst;
        return id;
    }

    Result<void> update_mesh_instances(MeshInstanceId id,
                                       const MultiMeshInstanceDesc& desc) override {
        if (in_frame_) {
            return frame_in_progress("update_mesh_instances");
        }
        const auto it = instances_.find(id);
        if (it == instances_.end()) {
            return unknown_mesh_instance(id);
        }
        const auto mesh_it = meshes_.find(desc.mesh);
        if (mesh_it == meshes_.end()) {
            return unknown_mesh(desc.mesh);
        }
        const auto mat_it = materials_.find(desc.material);
        if (mat_it == materials_.end()) {
            return unknown_material(desc.material);
        }
        if (auto checked = check_lod(desc.lod, mesh_it->second.ranges.size() - 1); !checked) {
            return checked;
        }
        if (auto checked = check_lod_bias(desc.lod_bias); !checked) {
            return checked;
        }
        if (auto checked = check_transforms_and_previous(desc.transforms, desc.previous_transforms);
            !checked) {
            return checked;
        }
        const auto count = static_cast<std::uint32_t>(desc.transforms.size());
        PersistentInstance& inst = it->second;
        if (count != inst.slot_count) {
            const std::optional<std::uint32_t> next_base =
                persistent_slots_.reallocate(inst.slot_base, inst.slot_count, count);
            if (!next_base) {
                return instance_slots_overflow();
            }
            inst.slot_base = *next_base;
            inst.slot_count = count;
            sync_persistent_cpu_size();
        }
        inst.mesh = desc.mesh;
        inst.material = desc.material;
        inst.layers = desc.layers;
        inst.shadows = desc.shadows;
        inst.lod = desc.lod;
        inst.lod_bias = desc.lod_bias;
        write_persistent_instance_data(inst, mesh_it->second, mat_it->second.material,
                                       desc.transforms, desc.previous_transforms);
        return {};
    }

    void destroy_mesh_instance(MeshInstanceId id) override {
        const auto it = instances_.find(id);
        if (it == instances_.end()) {
            return;
        }
        persistent_slots_.free(it->second.slot_base, it->second.slot_count);
        sync_persistent_cpu_size();
        instances_.erase(it);
    }

    Result<void> draw_mesh_instance(MeshInstanceId id, const MeshInstanceDraw& draw) override {
        if (!in_frame_) {
            return no_frame("draw_mesh_instance");
        }
        if (!frame_.scene) {
            return no_scene();
        }
        const auto it = instances_.find(id);
        if (it == instances_.end()) {
            return unknown_mesh_instance(id);
        }
        const PersistentInstance& inst = it->second;
        const auto mesh_it = meshes_.find(inst.mesh);
        if (mesh_it == meshes_.end()) {
            return unknown_mesh(inst.mesh);
        }
        const auto mat_it = materials_.find(inst.material);
        if (mat_it == materials_.end()) {
            return unknown_material(inst.material);
        }
        StoredMaterial& mat = mat_it->second;
        if (mat.has_textures &&
            (mat.texture_epoch != texture_epoch_ || frame_.target != TextureId::None)) {
            if (auto checked = check_material_textures(mat.material, frame_.target,
                                                       [&](TextureId tex) { return usable(tex); });
                !checked) {
                return checked;
            }
            if (mat.texture_epoch != texture_epoch_) {
                mat.surface = mesh_surface_uniforms(mat.material, 0);
                apply_mesh_srgb_flags(mat.surface, mat.material,
                                      [this](TextureId tex) { return texture_is_srgb(tex); });
                mat.texture_epoch = texture_epoch_;
            }
        }
        const std::uint32_t lod = draw.lod.value_or(inst.lod);
        if (auto checked = check_lod(lod, mesh_it->second.ranges.size() - 1); !checked) {
            return checked;
        }
        if (mat.material.shader != ShaderId::None) {
            const auto found = game_shaders_.find(mat.material.shader);
            if (found == game_shaders_.end() || found->second.retired ||
                found->second.type != ShaderType::Spatial) {
                return not_spatial_shader(mat.material.shader);
            }
        }
        if (!frame_drawn_ || inst.slot_count == 0U) {
            return {};
        }
        prepare_shadows(*frame_.scene);
        prepare_radiance(*frame_.scene);
        const Mesh& mesh = mesh_it->second;
        const std::uint32_t layers = draw.layers.value_or(inst.layers);
        const ShadowCasting shadows = draw.shadows.value_or(inst.shadows);
        auto pipeline = mesh_pipeline_for(world_format(*frame_.scene, frame_format_), mat.material,
                                          frame_.scene->method == RenderMethod::ForwardPlus);
        if (!pipeline) {
            return pipeline.error();
        }
        MeshBatch batch{.vertices = mesh.vertices,
                        .indices = mesh.indices,
                        .range = mesh.ranges[0],
                        .bounds = mesh.bounds,
                        .pipeline = pipeline.value(),
                        .normal_pipeline = nullptr,
                        .bindings = {},
                        .previous_vertices = mesh.moved ? mesh.previous : mesh.vertices,
                        .version = mesh.version,
                        .material_id = inst.material};
        if ((uses_prepass(*frame_.scene, frame_.target) || uses_sdfgi(*frame_.scene)) &&
            mat.material.transparency != Transparency::Alpha) {
            batch.normal_pipeline =
                uses_motion_vectors(*frame_.scene, frame_.target)
                    ? motion_pipeline_for(mat.material.cull, mat.material.shader)
                    : normal_pipeline_for(mat.material.cull, mat.material.shader);
        }
        if (uses_subsurface(*frame_.scene) && draws_subsurface(mat.material)) {
            batch.subsurface_pipeline = subsurface_pipeline_for(mat.material.cull);
        }
        if (uses_mesh_blend(*frame_.scene) && draws_mesh_blend(mat.material) &&
            (mat.material.shader == ShaderId::None ||
             game_shaders_.at(mat.material.shader).vertex == nullptr)) {
            auto blend_pipe = mesh_blend_id_pipeline_for(mat.material.cull);
            if (!blend_pipe) {
                return blend_pipe.error();
            }
            batch.blend_pipeline = blend_pipe.value();
        }
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(mat.material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.bindings.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
        }
        const LodView lod_view =
            make_lod_view(frame_.scene->camera, frame_.scene->projection,
                          static_cast<float>(frame_width_), frame_.scene->mesh_lod_threshold);
        const bool need_scratch = (lod != inst.lod) || (draw.ignore_previous && inst.has_motion);
        std::uint64_t triangles = 0;
        for (std::uint32_t k = 0; k < inst.slot_count; ++k) {
            const std::uint32_t slot = inst.slot_base + k;
            const MeshInstanceUniforms& u = scene_instances_cpu_[slot];
            const std::uint32_t picked = pick_mesh_lod(
                lod_view, u.model, mesh.bounds.low, mesh.bounds.high, mesh.lod_distances,
                inst.lod_bias, lod, static_cast<std::uint32_t>(mesh.ranges.size()));
            MeshBatch item_batch = batch;
            item_batch.range = mesh.ranges[picked];
            item_batch.persistent_slot = need_scratch ? kNoSlot : slot;
            item_batch.lod_bias = inst.lod_bias;
            item_batch.fixed_lod = lod;
            mesh_draws_.push_back({.mesh = inst.mesh,
                                   .transform = u.model,
                                   .material = mat.material,
                                   .layers = layers,
                                   .shadows = shadows,
                                   .previous = draw.ignore_previous ? u.model : u.previous_model,
                                   .lod = picked});
            mesh_batches_.push_back(item_batch);
            triangles += item_batch.range.count / 3;
        }
        ++stats_.draws;
        stats_.triangles += triangles;
        return {};
    }

    bool gpu_cluster_culling() const override { return true; }

    Result<ClusterMeshId> create_cluster_mesh(const ClusterMeshDesc& desc) override {
        if (in_frame_) {
            return frame_in_progress("create_cluster_mesh");
        }
        if (auto checked = detail::validate_cluster_mesh_desc(desc); !checked) {
            return checked.error();
        }
        std::uint64_t total_indices = 0;
        for (const ClusterDesc& cluster : desc.clusters) {
            total_indices += cluster.index_count;
        }
        if (total_indices > std::numeric_limits<std::uint32_t>::max()) {
            return make_error(ErrorCode::InvalidArgument,
                              "a cluster mesh's aggregate index count exceeds 32-bit indexing");
        }
        std::vector<std::uint32_t> groups = detail::pack_cluster_groups(desc.groups);
        std::vector<std::uint32_t> clusters = detail::pack_cluster_descs(desc.clusters);
        std::vector<std::uint32_t> src_indices(desc.indices.begin(), desc.indices.end());
        const std::uint64_t limit = std::min<std::uint64_t>(
            std::min(max_storage_binding_, max_buffer_), std::numeric_limits<std::size_t>::max());
        const Vertex3D dummy_vertex{};
        const std::span<const Vertex3D> upload_vertices =
            desc.vertices.empty() ? std::span<const Vertex3D>(&dummy_vertex, 1) : desc.vertices;
        const std::uint32_t dummy_index = 0U;
        const std::span<const std::uint32_t> upload_indices =
            src_indices.empty() ? std::span<const std::uint32_t>(&dummy_index, 1)
                                : std::span<const std::uint32_t>(src_indices);
        const std::uint64_t vertex_bytes = upload_vertices.size_bytes();
        const std::uint64_t groups_bytes =
            static_cast<std::uint64_t>(groups.size()) * sizeof(std::uint32_t);
        const std::uint64_t clusters_bytes =
            static_cast<std::uint64_t>(clusters.size()) * sizeof(std::uint32_t);
        const std::uint64_t src_indices_bytes = upload_indices.size_bytes();
        if (vertex_bytes > limit || groups_bytes > limit || clusters_bytes > limit ||
            src_indices_bytes > limit) {
            return make_error(ErrorCode::InvalidArgument,
                              "a cluster mesh exceeds WebGPU buffer binding limits");
        }
        WebGpuClusterMesh mesh;
        mesh.vertex_count = desc.vertices.size();
        mesh.group_count = static_cast<std::uint32_t>(desc.groups.size());
        mesh.cluster_count = static_cast<std::uint32_t>(desc.clusters.size());
        mesh.total_cluster_indices = static_cast<std::uint32_t>(total_indices);
        mesh.groups_bytes = groups_bytes;
        mesh.clusters_bytes = clusters_bytes;
        mesh.src_indices_bytes = src_indices_bytes;
        mesh.bounds = detail::resolve_cluster_mesh_bounds(desc);
        const std::array<float, 3> zero_bounds{};
        mesh.has_base_bounds =
            !desc.vertices.empty() || desc.low != zero_bounds || desc.high != zero_bounds;
        mesh.base_bounds = mesh.bounds;
        mesh.max_extent = detail::cluster_mesh_max_extent(desc);
        mesh.feedback.assign(mesh.group_count, 0U);
        mesh.vertices = create_buffer(kMeshVertexUsage, vertex_bytes);
        mesh.groups_buf =
            create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, groups_bytes);
        mesh.clusters_buf =
            create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, clusters_bytes);
        mesh.source_indices_buf =
            create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, src_indices_bytes);
        if (mesh.vertices == nullptr || mesh.groups_buf == nullptr ||
            mesh.clusters_buf == nullptr || mesh.source_indices_buf == nullptr) {
            release_cluster_mesh(mesh);
            return make_error(ErrorCode::PlatformFailure, "making room for a cluster mesh failed");
        }
        wgpuQueueWriteBuffer(queue_, mesh.vertices, 0, upload_vertices.data(),
                             static_cast<std::size_t>(vertex_bytes));
        wgpuQueueWriteBuffer(queue_, mesh.groups_buf, 0, groups.data(),
                             static_cast<std::size_t>(groups_bytes));
        wgpuQueueWriteBuffer(queue_, mesh.clusters_buf, 0, clusters.data(),
                             static_cast<std::size_t>(clusters_bytes));
        wgpuQueueWriteBuffer(queue_, mesh.source_indices_buf, 0, upload_indices.data(),
                             static_cast<std::size_t>(src_indices_bytes));
        if (cluster_hzb_dummy_ == nullptr) {
            const float zero = 0.0F;
            cluster_hzb_dummy_ =
                create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, sizeof(float));
            if (cluster_hzb_dummy_ == nullptr) {
                release_cluster_mesh(mesh);
                return make_error(ErrorCode::PlatformFailure,
                                  "making room for a cluster HZB placeholder failed");
            }
            wgpuQueueWriteBuffer(queue_, cluster_hzb_dummy_, 0, &zero, sizeof(float));
        }
        const std::array entries{buffer_entry(0, mesh.groups_buf, groups_bytes),
                                 buffer_entry(1, mesh.clusters_buf, clusters_bytes),
                                 buffer_entry(2, mesh.source_indices_buf, src_indices_bytes),
                                 buffer_entry(3, cluster_hzb_dummy_, sizeof(float))};
        mesh.input_group = bind_group(cluster_cull_inputs_layout_, entries);
        mesh.fallback = std::make_shared<ClusterFallback>(ClusterFallback{
            .groups = std::move(groups),
            .clusters = std::move(clusters),
            .source_indices = std::move(src_indices),
        });
        const auto id = static_cast<ClusterMeshId>(next_cluster_mesh_++);
        cluster_meshes_.emplace(id, std::move(mesh));
        return id;
    }

    Result<void> update_cluster_mesh_pages(ClusterMeshId mesh,
                                           const ClusterMeshPageUpdate& update) override {
        if (in_frame_) {
            return frame_in_progress("update_cluster_mesh_pages");
        }
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return detail::unknown_cluster_mesh(mesh);
        }
        WebGpuClusterMesh& data = it->second;
        if (!data.fallback) {
            return make_error(ErrorCode::PlatformFailure, "cluster mesh metadata is missing");
        }
        if (auto checked = detail::validate_cluster_mesh_page_update(
                data.group_count, data.cluster_count, data.fallback->clusters, update);
            !checked) {
            return checked;
        }
        std::uint64_t total_indices = 0;
        for (const ClusterIndexRange& range : update.cluster_ranges) {
            total_indices += range.index_count;
        }
        if (total_indices > std::numeric_limits<std::uint32_t>::max()) {
            return make_error(ErrorCode::InvalidArgument,
                              "a cluster mesh's aggregate index count exceeds 32-bit indexing");
        }
        std::vector<std::uint32_t> next_groups = data.fallback->groups;
        std::vector<std::uint32_t> next_clusters = data.fallback->clusters;
        std::vector<std::uint32_t> next_src_indices(update.indices.begin(), update.indices.end());
        detail::apply_cluster_mesh_page_update(next_groups, next_clusters, update);

        const std::uint64_t limit = std::min<std::uint64_t>(
            std::min(max_storage_binding_, max_buffer_), std::numeric_limits<std::size_t>::max());
        const Vertex3D dummy_vertex{};
        const std::span<const Vertex3D> upload_vertices =
            update.vertices.empty() ? std::span<const Vertex3D>(&dummy_vertex, 1) : update.vertices;
        const std::uint32_t dummy_index = 0U;
        const std::span<const std::uint32_t> upload_indices =
            next_src_indices.empty() ? std::span<const std::uint32_t>(&dummy_index, 1)
                                     : std::span<const std::uint32_t>(next_src_indices);
        const std::uint64_t vertex_bytes = upload_vertices.size_bytes();
        const std::uint64_t groups_bytes =
            static_cast<std::uint64_t>(next_groups.size()) * sizeof(std::uint32_t);
        const std::uint64_t clusters_bytes =
            static_cast<std::uint64_t>(next_clusters.size()) * sizeof(std::uint32_t);
        const std::uint64_t src_indices_bytes = upload_indices.size_bytes();
        if (vertex_bytes > limit || groups_bytes > limit || clusters_bytes > limit ||
            src_indices_bytes > limit) {
            return make_error(ErrorCode::InvalidArgument,
                              "a cluster mesh page update exceeds WebGPU buffer binding limits");
        }
        if (cluster_hzb_dummy_ == nullptr) {
            auto dummy = create_validated_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                                 sizeof(float), "a cluster HZB placeholder");
            if (!dummy) {
                return dummy.error();
            }
            const float zero = 0.0F;
            cluster_hzb_dummy_ = dummy.value();
            wgpuQueueWriteBuffer(queue_, cluster_hzb_dummy_, 0, &zero, sizeof(float));
        }

        WGPUBuffer next_vb = nullptr;
        WGPUBuffer next_gb = nullptr;
        WGPUBuffer next_cb = nullptr;
        WGPUBuffer next_ib = nullptr;
        WGPUBindGroup next_group = nullptr;
        const auto release_next = [&] {
            if (next_group != nullptr) {
                wgpuBindGroupRelease(next_group);
                next_group = nullptr;
            }
            destroy_buffer(next_vb);
            destroy_buffer(next_gb);
            destroy_buffer(next_cb);
            destroy_buffer(next_ib);
        };
        auto vb = create_validated_buffer(kMeshVertexUsage, vertex_bytes, "cluster mesh vertices");
        if (!vb) {
            return vb.error();
        }
        next_vb = vb.value();
        auto gb = create_validated_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                          groups_bytes, "cluster mesh groups");
        if (!gb) {
            release_next();
            return gb.error();
        }
        next_gb = gb.value();
        auto cb = create_validated_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                          clusters_bytes, "cluster mesh clusters");
        if (!cb) {
            release_next();
            return cb.error();
        }
        next_cb = cb.value();
        auto ib = create_validated_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                          src_indices_bytes, "cluster mesh indices");
        if (!ib) {
            release_next();
            return ib.error();
        }
        next_ib = ib.value();
        const std::array entries{buffer_entry(0, next_gb, groups_bytes),
                                 buffer_entry(1, next_cb, clusters_bytes),
                                 buffer_entry(2, next_ib, src_indices_bytes),
                                 buffer_entry(3, cluster_hzb_dummy_, sizeof(float))};
        next_group = bind_group(cluster_cull_inputs_layout_, entries);
        if (next_group == nullptr) {
            release_next();
            return make_error(ErrorCode::PlatformFailure,
                              "creating cluster mesh input bindings failed");
        }
        wgpuQueueWriteBuffer(queue_, next_vb, 0, upload_vertices.data(),
                             static_cast<std::size_t>(vertex_bytes));
        wgpuQueueWriteBuffer(queue_, next_gb, 0, next_groups.data(),
                             static_cast<std::size_t>(groups_bytes));
        wgpuQueueWriteBuffer(queue_, next_cb, 0, next_clusters.data(),
                             static_cast<std::size_t>(clusters_bytes));
        wgpuQueueWriteBuffer(queue_, next_ib, 0, upload_indices.data(),
                             static_cast<std::size_t>(src_indices_bytes));

        release_cluster_mesh(data);
        data.vertices = next_vb;
        data.groups_buf = next_gb;
        data.clusters_buf = next_cb;
        data.source_indices_buf = next_ib;
        data.input_group = next_group;
        data.groups_bytes = groups_bytes;
        data.clusters_bytes = clusters_bytes;
        data.src_indices_bytes = src_indices_bytes;
        data.vertex_count = update.vertices.size();
        data.total_cluster_indices = static_cast<std::uint32_t>(total_indices);
        data.fallback->groups = std::move(next_groups);
        data.fallback->clusters = std::move(next_clusters);
        data.fallback->source_indices = std::move(next_src_indices);
        data.feedback.assign(data.group_count, 0U);
        data.last_feedback_serial = ++feedback_serial_;
        ++data.page_revision;
        if (update.vertices.empty()) {
            data.bounds = data.base_bounds;
        } else {
            Bounds bounds = detail::mesh_bounds(update.vertices);
            if (data.has_base_bounds) {
                for (std::size_t i = 0; i < 3; ++i) {
                    bounds.low.at(i) = std::min(bounds.low.at(i), data.base_bounds.low.at(i));
                    bounds.high.at(i) = std::max(bounds.high.at(i), data.base_bounds.high.at(i));
                }
            }
            data.bounds = bounds;
        }
        return {};
    }

    Result<std::vector<std::uint32_t>> read_cluster_feedback(ClusterMeshId mesh) override {
        if (in_frame_) {
            return frame_in_progress("read_cluster_feedback");
        }
        harvest_cluster_feedback();
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return detail::unknown_cluster_mesh(mesh);
        }
        return it->second.feedback;
    }

    void destroy_cluster_mesh(ClusterMeshId mesh) override {
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return;
        }
        if (in_frame_) {
            if (it->second.input_group != nullptr) {
                pending_bind_groups_.push_back(it->second.input_group);
            }
            for (WGPUBuffer buffer : {it->second.vertices, it->second.groups_buf,
                                      it->second.clusters_buf, it->second.source_indices_buf}) {
                retire_buffer(buffer);
            }
        } else {
            release_cluster_mesh(it->second);
        }
        cluster_meshes_.erase(it);
    }

    bool gpu_texture_graphs() const override { return can_wait_; }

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
            const std::vector<std::uint32_t>& from = *sources.at(k);
            const std::size_t bytes = from.size() * sizeof(std::uint32_t);
            skin.buffers.at(k) =
                create_buffer(WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, bytes);
            if (bytes > 0) {
                wgpuQueueWriteBuffer(queue_, skin.buffers.at(k), 0, from.data(), bytes);
            }
        }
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
        mark_mesh_instances_dirty(mesh);
        std::erase_if(skin_jobs_, [&](const SkinJob& job) { return job.mesh == mesh; });
        SkinJob job{.mesh = mesh,
                    .skin = skin,
                    .uniforms = skin_pose(kept.words, joints, shape_weights, skin_poses_)};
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
            if (in_frame_) {
                retire_buffer(buffer);
            } else {
                destroy_buffer(buffer);
            }
        }
        skins_.erase(it);
    }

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
                    frame.scene->post, frame.target, [&](TextureId id) { return usable(id); },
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
                    [&](ShaderId id) -> std::uint8_t {
                        const auto found = game_shaders_.find(id);
                        return (found != game_shaders_.end() && !found->second.retired &&
                                found->second.type == ShaderType::Compositor)
                                   ? found->second.compositor_outputs
                                   : std::uint8_t{0};
                    },
                    [&](TextureId id) { return usable(id); },
                    [&](ShaderId id) {
                        const auto found = game_shaders_.find(id);
                        return found != game_shaders_.end() && !found->second.retired &&
                               found->second.type == ShaderType::Spatial;
                    },
                    frame.target);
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
        if (auto pipeline = pipeline_for(format, ShaderKind::Sprite, BlendMode::Mix); !pipeline) {
            return pipeline.error();
        }
        if (!frame.scene || !uses_ssr(*frame.scene)) {
            forget_ssr_history(frame.target);
        }
        if (!frame.scene || !detail::uses_effects(*frame.scene)) {
            forget_compositor_history(frame.target);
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
        if (!frame.scene || frame.scene->path_trace.has_value() ||
            scene_uses_ray_tracing(*frame.scene) || uses_sdfgi(*frame.scene)) {
            forget_hzb_history(frame.target);
        }
        if (frame.target == TextureId::None) {
            int pixels_wide = 0;
            int pixels_high = 0;
            SDL_GetWindowSizeInPixels(window_, &pixels_wide, &pixels_high);
            if (pixels_wide <= 0 || pixels_high <= 0) {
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
            if (frame.scene->post.auto_exposure) {
                prepare_exposure(frame.target, width, height);
            }
            const bool sdfgi = uses_sdfgi(*frame.scene);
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
            if (uses_frame_generation(*frame.scene, frame.target)) {
                prepare_generation(frame.target, {scene_width_, scene_height_}, {width, height},
                                   !uses_taa(*frame.scene) && !uses_fsr2(*frame.scene));
            }
            if (uses_motion_blur(*frame.scene)) {
                const bool generated = uses_frame_generation(*frame.scene, frame.target);
                prepare_motion_blur(frame.target, {scene_width_, scene_height_},
                                    !uses_taa(*frame.scene) && !uses_fsr2(*frame.scene) &&
                                        !generated);
            }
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
        generation_buffers(frames, frames.prepared ? frames.layout.render : display, display);
        if (frames.frames == 0) {
            frames.still_reprojection = reprojection(kNoCamera, kNoCamera);
            frames.camera = frame_generation_camera(kNoCamera);
        }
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
            return {};
        }
        if (material.scissor) {
            const auto clamped = clamp_scissor(*material.scissor, frame_width_, frame_height_);
            if (clamped[2] <= 0 || clamped[3] <= 0) {
                return {};
            }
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
                           const std::optional<Mat4>& previous, std::uint32_t lod,
                           float lod_bias) override {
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
        if (auto checked = check_lod_bias(lod_bias); !checked) {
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
            return {};
        }
        prepare_shadows(*frame_.scene);
        prepare_radiance(*frame_.scene);
        const LodView lod_view =
            make_lod_view(frame_.scene->camera, frame_.scene->projection,
                          static_cast<float>(frame_width_), frame_.scene->mesh_lod_threshold);
        const std::uint32_t picked =
            pick_mesh_lod(lod_view, transform, it->second.bounds.low, it->second.bounds.high,
                          it->second.lod_distances, lod_bias, lod,
                          static_cast<std::uint32_t>(it->second.ranges.size()));
        auto pipeline = mesh_pipeline_for(world_format(*frame_.scene, frame_format_), material,
                                          frame_.scene->method == RenderMethod::ForwardPlus);
        if (!pipeline) {
            return pipeline.error();
        }
        MeshBatch batch{.vertices = it->second.vertices,
                        .indices = it->second.indices,
                        .range = it->second.ranges[picked],
                        .bounds = it->second.bounds,
                        .pipeline = pipeline.value(),
                        .normal_pipeline = nullptr,
                        .bindings = {},
                        .previous_vertices =
                            it->second.moved ? it->second.previous : it->second.vertices,
                        .version = it->second.version,
                        .lod_bias = lod_bias,
                        .fixed_lod = lod};
        if ((uses_prepass(*frame_.scene, frame_.target) || uses_sdfgi(*frame_.scene)) &&
            material.transparency != Transparency::Alpha) {
            batch.normal_pipeline = uses_motion_vectors(*frame_.scene, frame_.target)
                                        ? motion_pipeline_for(material.cull, material.shader)
                                        : normal_pipeline_for(material.cull, material.shader);
        }
        if (uses_subsurface(*frame_.scene) && draws_subsurface(material)) {
            batch.subsurface_pipeline = subsurface_pipeline_for(material.cull);
        }
        if (uses_mesh_blend(*frame_.scene) && draws_mesh_blend(material) &&
            (material.shader == ShaderId::None ||
             game_shaders_.at(material.shader).vertex == nullptr)) {
            auto blend_pipe = mesh_blend_id_pipeline_for(material.cull);
            if (!blend_pipe) {
                return blend_pipe.error();
            }
            batch.blend_pipeline = blend_pipe.value();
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
                               .lod = picked});
        mesh_batches_.push_back(batch);
        ++stats_.draws;
        stats_.triangles += batch.range.count / 3;
        return {};
    }

    Result<void> draw_cluster_mesh(ClusterMeshId mesh, const Mat4& transform,
                                   const Material3D& material, const ClusterDrawView& view,
                                   std::uint32_t layers, ShadowCasting shadows,
                                   const std::optional<Mat4>& previous) override {
        if (!in_frame_) {
            return no_frame("draw_cluster_mesh");
        }
        if (!frame_.scene.has_value()) {
            return detail::no_scene();
        }
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return detail::unknown_cluster_mesh(mesh);
        }
        if (!std::ranges::all_of(transform, [](float value) { return std::isfinite(value); })) {
            return make_error(ErrorCode::InvalidArgument, "a mesh's transform is finite");
        }
        if (auto checked = detail::check_material_3d(material, frame_.target,
                                                     [&](TextureId id) { return usable(id); });
            !checked) {
            return checked;
        }
        if (auto checked = check_previous_transform(previous); !checked) {
            return checked;
        }
        if (auto checked = detail::check_cluster_draw_view(view); !checked) {
            return checked;
        }
        if (material.shader != ShaderId::None) {
            const auto found = game_shaders_.find(material.shader);
            if (found == game_shaders_.end() || found->second.retired ||
                found->second.type != ShaderType::Spatial) {
                return not_spatial_shader(material.shader);
            }
        }
        if (uses_sdfgi(*frame_.scene) || frame_.scene->path_trace.has_value() ||
            frame_.scene->ray_tracing.shadows || frame_.scene->ray_tracing.ambient_occlusion ||
            frame_.scene->ray_tracing.reflections ||
            frame_.scene->ray_tracing.global_illumination) {
            return make_error(ErrorCode::InvalidArgument,
                              "direct cluster mesh draws are not supported with SDFGI, "
                              "ray-traced effects, or path tracing; draw a selected mesh instead");
        }
        if (!frame_drawn_) {
            return {};
        }
        const WebGpuClusterMesh& data = it->second;
        ClusterDrawView effective = view;
        const detail::MeshPassClusterProtection protection =
            detail::mesh_pass_cluster_protection(*frame_.scene, layers, material.transparency);
        if (shadows == ShadowCasting::ShadowsOnly || shadows == ShadowCasting::DoubleSided ||
            material.shader != ShaderId::None || protection.keep_all_clusters) {
            effective.enable_culling = false;
            effective.cull_back_faces = false;
            effective.plane_count = 0;
        } else if (protection.keep_all_faces) {
            effective.cull_back_faces = false;
        }
        const bool want_cut = shadows == ShadowCasting::On && effective.enable_culling;
        const bool hzb_eligible =
            !protection.block_hzb && (layers & frame_.scene->camera_layer_mask) != 0 &&
            effective.enable_culling && material.transparency != Transparency::Alpha &&
            material.shader == ShaderId::None && shadows != ShadowCasting::DoubleSided &&
            shadows != ShadowCasting::ShadowsOnly;
        const std::uint32_t scratch_words =
            detail::cluster_scratch_words(data.group_count, data.cluster_count);
        const std::uint64_t limit =
            std::min<std::uint64_t>(std::min(max_storage_binding_, max_buffer_), kMaxStorageBytes) /
            sizeof(std::uint32_t);
        const std::uint64_t new_scratch_words =
            static_cast<std::uint64_t>(cluster_scratch_words_) + scratch_words;
        const std::uint64_t index_multiplier = (want_cut ? 1ULL : 0ULL) + 1ULL;
        const std::uint64_t index_slots = index_multiplier * data.total_cluster_indices;
        const std::uint64_t new_out_indices =
            static_cast<std::uint64_t>(cluster_out_indices_) + index_slots;
        if (new_scratch_words > limit || new_out_indices > limit) {
            return make_error(ErrorCode::PlatformFailure,
                              "frame cluster culling buffers exceeded WebGPU storage limits");
        }
        prepare_shadows(*frame_.scene);
        prepare_radiance(*frame_.scene);
        auto pipeline = mesh_pipeline_for(world_format(*frame_.scene, frame_format_), material,
                                          frame_.scene->method == RenderMethod::ForwardPlus);
        if (!pipeline) {
            return pipeline.error();
        }
        MeshBatch batch{.vertices = data.vertices,
                        .indices = nullptr,
                        .range = {.first = 0, .count = data.total_cluster_indices},
                        .bounds = data.bounds,
                        .pipeline = pipeline.value(),
                        .normal_pipeline = nullptr,
                        .bindings = {},
                        .previous_vertices = data.vertices,
                        .version = 0,
                        .cluster_job = kNoClusterJob};
        if ((uses_prepass(*frame_.scene, frame_.target) || uses_sdfgi(*frame_.scene)) &&
            material.transparency != Transparency::Alpha) {
            batch.normal_pipeline = uses_motion_vectors(*frame_.scene, frame_.target)
                                        ? motion_pipeline_for(material.cull, material.shader)
                                        : normal_pipeline_for(material.cull, material.shader);
        }
        if (uses_subsurface(*frame_.scene) && draws_subsurface(material)) {
            batch.subsurface_pipeline = subsurface_pipeline_for(material.cull);
        }
        if (uses_mesh_blend(*frame_.scene) && draws_mesh_blend(material) &&
            (material.shader == ShaderId::None ||
             game_shaders_.at(material.shader).vertex == nullptr)) {
            auto blend_pipe = mesh_blend_id_pipeline_for(material.cull);
            if (!blend_pipe) {
                return blend_pipe.error();
            }
            batch.blend_pipeline = blend_pipe.value();
        }
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.bindings.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
        }
        const std::uint32_t scratch_base = cluster_scratch_words_;
        const std::uint32_t cut_index_base = cluster_out_indices_;
        const std::uint32_t vis_index_base =
            want_cut ? (cluster_out_indices_ + data.total_cluster_indices) : cluster_out_indices_;
        const std::uint32_t vis2_index_base = 0U;
        const double max_extent = cluster_draw_max_extent(data.max_extent, effective.camera);
        ClusterCullJob job{
            .mesh = mesh,
            .page_revision = data.page_revision,
            .group_count = data.group_count,
            .cluster_count = data.cluster_count,
            .input_group = data.input_group,
            .vertices_buf = data.vertices,
            .vertices_bytes = std::max<std::size_t>(data.vertex_count, 1) * sizeof(Vertex3D),
            .groups_buf = data.groups_buf,
            .clusters_buf = data.clusters_buf,
            .source_indices_buf = data.source_indices_buf,
            .groups_bytes = data.groups_bytes,
            .clusters_bytes = data.clusters_bytes,
            .src_indices_bytes = data.src_indices_bytes,
            .fallback = data.fallback,
            .cpu_feedback = {},
            .uniforms = detail::make_cluster_cull_uniforms(
                data.group_count, data.cluster_count, data.total_cluster_indices, cut_index_base,
                vis_index_base, scratch_base, want_cut, max_extent, effective),
            .transform = transform,
            .previous = previous.value_or(transform),
            .max_extent = data.max_extent,
            .threshold = effective.threshold,
            .shadows = shadows,
            .game_vertex = game_vertex(material),
            .scratch_base = scratch_base,
            .cut_index_base = cut_index_base,
            .vis_index_base = vis_index_base,
            .vis2_index_base = vis2_index_base,
            .out_index_capacity = data.total_cluster_indices,
            .cut_args_byte_offset = detail::cluster_cut_args_at(scratch_base) *
                                    static_cast<std::uint32_t>(sizeof(std::uint32_t)),
            .vis_args_byte_offset = detail::cluster_vis_args_at(scratch_base) *
                                    static_cast<std::uint32_t>(sizeof(std::uint32_t)),
            .vis2_args_byte_offset = detail::cluster_vis2_args_at(scratch_base) *
                                     static_cast<std::uint32_t>(sizeof(std::uint32_t)),
            .write_cut = want_cut,
            .hzb_eligible = hzb_eligible,
        };
        batch.cluster_job = cluster_jobs_.size();
        cluster_jobs_.push_back(std::move(job));
        cluster_scratch_words_ = static_cast<std::uint32_t>(new_scratch_words);
        cluster_out_indices_ = static_cast<std::uint32_t>(new_out_indices);
        mesh_draws_.push_back({.mesh = MeshId::None,
                               .transform = transform,
                               .material = material,
                               .layers = layers,
                               .shadows = shadows,
                               .previous = previous.value_or(transform),
                               .lod = 0});
        mesh_batches_.push_back(batch);
        if (shadows != ShadowCasting::ShadowsOnly) {
            ++stats_.draws;
        }
        return {};
    }

    Result<void> end_frame() override {
        if (!in_frame_) {
            return no_frame("end_frame");
        }
        if (!frame_drawn_) {
            Result<void> flushed = flush_particle_jobs();
            finish_frame();
            return flushed;
        }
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
            std::uint32_t vertex_program = 0;
            std::uint32_t program = 0;
        };
        std::vector<BatchUniforms> batch_uniforms;
        batch_uniforms.reserve(batches_.size());
        std::optional<std::pair<Mat4, std::uint32_t>> pushed;
        for (const Batch& batch : batches_) {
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
        const bool capture = frame_.scene && frame_.scene->capture;
        const bool meshes = frame_.scene && shadow_plan_ && !mesh_draws_.empty();
        const bool compat_effects = !forward && frame_.scene && detail::uses_effects(*frame_.scene);
        const bool sky = frame_.scene && sky_draws(*frame_.scene);
        const bool post = !forward && frame_.scene && post_processes(frame_.scene->post);
        const bool world =
            meshes || capture || sky ||
            (forward && (uses_dof(frame_.scene->post) || uses_fsr2(*frame_.scene) ||
                         uses_motion_blur(*frame_.scene) || detail::uses_effects(*frame_.scene))) ||
            compat_effects;
        if (!meshes && !capture) {
            forget_hzb_history(frame_.target);
        }
        Fsr2Frames* fsr2 =
            forward && uses_fsr2(*frame_.scene) ? find_fsr2_frames(frame_.target) : nullptr;
        TaaHistory* taa = forward && !mesh_draws_.empty() && uses_taa(*frame_.scene)
                              ? find_taa_history(frame_.target)
                              : nullptr;
        std::array<float, 2> jitter{};
        if (fsr2 != nullptr) {
            const std::uint32_t phases = fsr2_phase_count(scene_width_, frame_width_);
            fsr2->clock.advance(phases);
            jitter = camera_jitter(fsr2->clock.frames, phases, scene_width_, scene_height_);
        } else if (taa != nullptr) {
            jitter = taa_jitter(taa->frames, scene_width_, scene_height_);
        }
        MeshUniforms mesh_uniforms = add_mesh_uniforms(fsr2, taa, jitter);
        if (cluster_cull_error_.has_value()) {
            Error err = std::move(*cluster_cull_error_);
            cluster_cull_error_.reset();
            finish_frame(false);
            return err;
        }
        const RadianceOffsets radiance_offsets =
            radiance_draws_ ? add_radiance_uniforms(*frame_.scene) : RadianceOffsets{};
        std::optional<ProbeOffsets> probe_offsets;
        if (capture && frame_.scene->capture->face + 1 == kCubeFaces) {
            probe_offsets = add_probe_uniforms(*frame_.scene->capture);
        }
        const bool run_3d_graph = frame_.scene && (world || forward || compat_effects || post);
        WGPUCommandEncoder encoder = nullptr;
        if (run_3d_graph) {
            using detail::GraphPassKind;
            using detail::GraphResource;
            const Scene3D& scene = *frame_.scene;
            const bool effects = !capture && detail::uses_effects(scene);
            const bool effect_normals =
                effects && !mesh_draws_.empty() && detail::effects_need_normals(scene);
            effect_uniforms_at_.clear();
            if (effects) {
                for (const CompositorEffect3D& effect : scene.effects) {
                    const bool display_size = effect.callback == EffectCallback::PostUpscale ||
                                              effect.callback == EffectCallback::PostTonemap;
                    const bool has_depth = detail::effect_point_has_depth(effect.callback);
                    const std::uint32_t screen_w = display_size ? frame_width_ : scene_width_;
                    const std::uint32_t screen_h = display_size ? frame_height_ : scene_height_;
                    std::uint32_t target_w = screen_w;
                    std::uint32_t target_h = screen_h;
                    if (effect.outputs[0] >= 0) {
                        const CompositorTextureDesc& desc =
                            scene.effect_textures.at(static_cast<std::size_t>(effect.outputs[0]));
                        const auto size = detail::compositor_texture_size(
                            desc, scene_width_, scene_height_, frame_width_, frame_height_);
                        target_w = size[0];
                        target_h = size[1];
                    }
                    CompositorUniforms uniforms = detail::compositor_uniforms(
                        scene, effect, screen_w, screen_h,
                        has_depth && effect_normals && effect.normal_roughness, has_depth, target_w,
                        target_h);
                    for (Mat4* matrix : {&uniforms.projection, &uniforms.inv_projection,
                                         &uniforms.view, &uniforms.inv_view}) {
                        *matrix = transposed(*matrix);
                    }
                    effect_uniforms_at_.push_back(uniforms_.add(uniforms));
                }
            }
            FrameBindings bindings;
            auto* const fb = &bindings;
            const GraphResource frame_res = fb->import(
                "frame",
                {.texture = frame_texture_, .view = frame_view_, .filter = Filter::Nearest});
            const GraphResource screen_res = fb->import(
                "screen",
                {.texture = screen_.texture, .view = screen_.view, .filter = Filter::Nearest});
            const PostSize render_size{.width = scene_width_, .height = scene_height_};
            const PostSize display_size{.width = frame_width_, .height = frame_height_};
            const bool has_fsr2 = forward && uses_fsr2(scene);
            const bool post_tonemap =
                !capture && !detail::effects_at(scene, EffectCallback::PostTonemap).empty() &&
                (forward || compat_effects);
            GraphResource forward_world_res = kNoResource;
            GraphResource fsr_color_res = kNoResource;
            GraphResource post_world_res = kNoResource;
            GraphResource ldr_res = kNoResource;
            GraphResource depth_res = kNoResource;
            if (forward) {
                forward_world_res =
                    fb->transient("forward_world", color_shape(kHdrFormat, display_size, 8, true),
                                  &active_targets_.world);
            }
            if (has_fsr2) {
                fsr_color_res =
                    fb->transient("fsr_color", color_shape(kHdrFormat, render_size, 8, true),
                                  &active_targets_.fsr_color);
            }
            if (!forward && (post || compat_effects)) {
                post_world_res =
                    fb->transient("post_world", color_shape(kTextureFormat, display_size, 4),
                                  &active_targets_.post_world);
            }
            if (post_tonemap) {
                ldr_res = fb->transient(
                    "ldr",
                    color_shape(frame_format_, display_size, wgpu_format_bytes(frame_format_)),
                    &active_targets_.ldr);
            }
            if (world) {
                depth_res = fb->transient("scene_depth", depth_shape(kDepthFormat, render_size),
                                          &active_targets_.depth);
            }
            const GraphResource compat_world_res =
                (post || compat_effects) ? post_world_res : frame_res;
            const GraphResource upscale_world_res = forward ? forward_world_res : compat_world_res;
            const GraphResource scene_world_res = has_fsr2 ? fsr_color_res : upscale_world_res;
            if (effects) {
                if (auto prepared = prepare_effects_resources(scene, *fb); !prepared) {
                    active_targets_ = {};
                    effects_frame_.reset();
                    particle_jobs_.clear();
                    finish_frame(false);
                    return prepared;
                }
            }
            GraphResource graph_motion_res = kNoResource;
            Result<void> drawn;
            if (world) {
                drawn = build_mesh_passes(fb, scene, mesh_uniforms, radiance_offsets,
                                          meshes ? &*shadow_plan_ : nullptr, fsr2, taa, jitter,
                                          scene_world_res, upscale_world_res, depth_res, screen_res,
                                          graph_motion_res);
            }
            if (!drawn) {
                active_targets_ = {};
                effects_frame_.reset();
                particle_jobs_.clear();
                finish_frame(false);
                return drawn;
            }
            if (!meshes && uses_taa(scene)) {
                if (TaaHistory* history = find_taa_history(frame_.target); history != nullptr) {
                    history->primed = false;
                }
            }
            std::optional<PendingExposure> pending_exposure;
            std::optional<PendingMotionBlur> pending_motion_blur;
            if (capture) {
                const ProbeCapture cap = *scene.capture;
                const GraphResource probe_raw_res =
                    fb->import("probe_raw", {.texture = probe_raw_.texture,
                                             .view = probe_raw_.view,
                                             .filter = Filter::Linear});
                detail::GraphPassDesc face{.name = "probe_capture",
                                           .kind = GraphPassKind::Copy,
                                           .reads = {forward_world_res},
                                           .writes = {probe_raw_res}};
                if (cap.face + 1 == kCubeFaces) {
                    const CubeTexture& atlas_tex = atlases_.at(cap.atlas);
                    const GraphResource atlas =
                        fb->import("probe_atlas", {.texture = atlas_tex.texture,
                                                   .view = atlas_tex.view,
                                                   .filter = Filter::Linear});
                    face.reads.insert(face.reads.end(), {probe_raw_res, atlas});
                    face.writes.push_back(atlas);
                }
                fb->graph.add_pass(
                    std::move(face), [this, fb, cap, probe_offsets](const detail::GraphContext&) {
                        WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                        from.texture = active_targets_.world.texture;
                        WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                        to.texture = probe_raw_.texture;
                        to.origin.z = cap.face;
                        const WGPUExtent3D extent{.width = probe_raw_size_,
                                                  .height = probe_raw_size_,
                                                  .depthOrArrayLayers = 1};
                        wgpuCommandEncoderCopyTextureToTexture(fb->encoder, &from, &to, &extent);
                        if (probe_offsets) {
                            encode_probe(fb->encoder, cap, *probe_offsets);
                        }
                    });
            } else if (forward) {
                add_forward_post_passes(fb, scene, !world, forward_world_res, depth_res,
                                        graph_motion_res, frame_res, ldr_res, pending_exposure,
                                        pending_motion_blur);
            } else if (compat_effects) {
                if (!world) {
                    const Color clear_color = frame_.clear;
                    fb->graph.add_pass(
                        {.name = "compat_clear",
                         .kind = GraphPassKind::Render,
                         .reads = {},
                         .writes = {post_world_res}},
                        [fb, post_world_res, clear_color](const detail::GraphContext&) {
                            clear_texture(fb->encoder, fb->view(post_world_res),
                                          {.r = clear_color.r,
                                           .g = clear_color.g,
                                           .b = clear_color.b,
                                           .a = clear_color.a});
                        });
                }
                if (!detail::effects_at(scene, EffectCallback::PostUpscale).empty()) {
                    add_effect_passes(fb, scene, EffectCallback::PostUpscale, &mesh_uniforms, false,
                                      false, post_world_res, kNoResource, kNoResource, false);
                }
                const GraphResource present_res = post_tonemap ? ldr_res : frame_res;
                if (post) {
                    add_compat_post_passes(fb, scene.post, false, post_world_res, present_res);
                } else {
                    const WGPUTextureFormat fmt = frame_format_;
                    fb->graph.add_pass(
                        {.name = "compat_blit",
                         .kind = GraphPassKind::Copy,
                         .reads = {post_world_res},
                         .writes = {present_res}},
                        [this, fb, post_world_res, present_res, fmt](const detail::GraphContext&) {
                            fb->status = encode_copy(fb->encoder, fb->view(post_world_res),
                                                     fb->view(present_res), fmt);
                        });
                }
                if (post_tonemap) {
                    add_effect_passes(fb, scene, EffectCallback::PostTonemap, &mesh_uniforms, false,
                                      false, ldr_res, kNoResource, kNoResource, false);
                    const WGPUTextureFormat fmt = frame_format_;
                    fb->graph.add_pass({.name = "tonemap_blit",
                                        .kind = GraphPassKind::Copy,
                                        .reads = {ldr_res},
                                        .writes = {frame_res}},
                                       [this, fb, ldr_res, fmt](const detail::GraphContext&) {
                                           fb->status = encode_copy(fb->encoder, fb->view(ldr_res),
                                                                    frame_view_, fmt);
                                       });
                }
            } else if (post) {
                add_compat_post_passes(fb, scene.post, !world, post_world_res, frame_res);
            }
            upload_frame();
            Result<detail::CompiledGraph> compiled = fb->graph.compile();
            if (!compiled) {
                log::error("compiling the frame graph failed",
                           {{"error", compiled.error().message}});
                drawn = compiled.error();
            } else {
                Result<std::vector<GpuTexture>> handles = transient_pool_.acquire(
                    compiled.value(),
                    [this](const detail::GraphShape& shape) { return make_graph_texture(shape); },
                    [this](const GpuTexture& texture) { retire_graph_texture(texture); });
                if (!handles) {
                    log::error("making the frame graph's textures failed",
                               {{"error", handles.error().message}});
                    drawn = handles.error();
                } else {
                    const std::vector<std::uint32_t>& slots = compiled.value().slots;
                    for (detail::GraphResource r = 0; r < fb->bound.size(); ++r) {
                        if (fb->graph.is_transient(r) && slots.at(r) < handles.value().size()) {
                            fb->bound.at(r) = handles.value().at(slots.at(r));
                        }
                    }
                    for (const auto& [r, dst] : fb->target_links) {
                        *dst = fb->bound.at(r);
                    }
#ifdef SLASH_RENDER_TEST_HOOKS
                    if (GpuGraphProbe* probe = active_graph_probe(); probe != nullptr) {
                        probe->prepass_depth = active_targets_.prepass_depth.texture;
                        probe->scene_depth = active_targets_.depth.texture;
                    }
#endif
                    if (effects_frame_) {
                        bind_effects_frame(fb->graph, compiled.value(), handles.value(), scene);
                    }
                    encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
                    fb->encoder = encoder;
                    if (effects_frame_) {
                        for (CompositorHistoryEntry* entry : effects_frame_->history_entries) {
                            if (entry != nullptr && entry->needs_clear) {
                                for (const GpuTexture& slice : entry->textures) {
                                    clear_texture(encoder, slice.view, {0.0, 0.0, 0.0, 0.0});
                                }
                                entry->needs_clear = false;
                            }
                        }
                    }
                    encode_particle_jobs(encoder, job_uniforms);
                    if (!mesh_draws_.empty()) {
                        fb->status = encode_cull(encoder, mesh_uniforms);
                    }
                    fb->graph.execute_if(
                        compiled.value(), [fb](std::uint32_t) { return fb->status.ok(); }, {},
                        [fb](std::uint32_t) { fb->end_compute_pass(); });
                    fb->end_compute_pass();
                    drawn = std::move(fb->status);
                    graph_report_ = fb->graph.report(compiled.value());
                    graph_report_.allocated_bytes = transient_pool_.frame_bytes();
#ifdef SLASH_RENDER_TEST_HOOKS
                    if (GpuGraphProbe* probe = active_graph_probe(); probe != nullptr) {
                        probe->report = graph_report_;
                    }
#endif
                }
            }
            active_targets_ = {};
            effects_frame_.reset();
            if (!drawn) {
                if (encoder != nullptr) {
                    wgpuCommandEncoderRelease(encoder);
                }
                particle_jobs_.clear();
                finish_frame(false);
                return drawn;
            }
            if (pending_exposure) {
                if (const auto found = exposure_histories_.find(pending_exposure->target);
                    found != exposure_histories_.end()) {
                    found->second.brightness_last = pending_exposure->next_idx;
                    found->second.measured = true;
                    found->second.version = pending_exposure->version;
                }
            }
            if (pending_motion_blur) {
                if (MotionBlurFrames* blur = find_motion_blur_frames(pending_motion_blur->target)) {
                    blur->view_projection = pending_motion_blur->view_projection;
                    blur->primed = true;
                }
            }
            if (capture) {
                submit(encoder);
                finish_frame(true);
                return {};
            }
        } else {
            upload_frame();
            encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
            encode_particle_jobs(encoder, job_uniforms);
        }
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = frame_view_;
        color.loadOp = !world && !post && !forward ? WGPULoadOp_Clear : WGPULoadOp_Load;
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
            const std::array<std::int32_t, 4> full_scissor{
                0, 0, static_cast<std::int32_t>(frame_width_),
                static_cast<std::int32_t>(frame_height_)};
            std::array<std::int32_t, 4> applied_scissor = full_scissor;
            for (std::size_t i = 0; i < batches_.size(); ++i) {
                const Batch& batch = batches_[i];
                const std::array<std::int32_t, 4> want_scissor =
                    batch.material.scissor
                        ? clamp_scissor(*batch.material.scissor, frame_width_, frame_height_)
                        : full_scissor;
                if (want_scissor[2] <= 0 || want_scissor[3] <= 0) {
                    continue;
                }
                if (want_scissor != applied_scissor) {
                    wgpuRenderPassEncoderSetScissorRect(
                        pass, static_cast<std::uint32_t>(want_scissor[0]),
                        static_cast<std::uint32_t>(want_scissor[1]),
                        static_cast<std::uint32_t>(want_scissor[2]),
                        static_cast<std::uint32_t>(want_scissor[3]));
                    applied_scissor = want_scissor;
                }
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
        const bool record_feedback =
            frame_.scene && !frame_.scene->capture && cluster_cull_ready_ && !cluster_jobs_.empty();
        const bool sync_feedback = !frame_.scene || frame_.scene->sync_cluster_feedback;
        WGPUBuffer feedback_staging = nullptr;
        std::vector<ClusterFeedbackEntry> feedback_entries;
        std::uint64_t feedback_total_bytes = 0;
        if (record_feedback) {
            if (cluster_cull_pipeline_ == nullptr) {
                harvest_cluster_feedback();
                const std::uint64_t serial = ++feedback_serial_;
                std::unordered_map<ClusterMeshId, bool> reset;
                const auto merge_cpu = [&](ClusterMeshId mesh_id, std::uint64_t page_revision,
                                           std::span<const std::uint32_t> src, bool merge_words) {
                    const auto live_it = cluster_meshes_.find(mesh_id);
                    if (live_it == cluster_meshes_.end() ||
                        live_it->second.page_revision != page_revision) {
                        return;
                    }
                    std::vector<std::uint32_t>& dst = live_it->second.feedback;
                    const auto [reset_it, first_for_mesh] = reset.try_emplace(mesh_id, false);
                    if (first_for_mesh) {
                        if (serial <= live_it->second.last_feedback_serial) {
                            return;
                        }
                        reset_it->second = true;
                        dst.assign(live_it->second.group_count, 0U);
                        live_it->second.last_feedback_serial = serial;
                    } else if (!reset_it->second) {
                        return;
                    }
                    if (!merge_words) {
                        return;
                    }
                    const std::size_t n = std::min(dst.size(), src.size());
                    for (std::size_t g = 0; g < n; ++g) {
                        dst[g] = merge_cluster_feedback(dst[g], src[g]);
                    }
                };
                for (const ClusterCullJob& job : cluster_jobs_) {
                    merge_cpu(job.mesh, job.page_revision, job.cpu_feedback,
                              job.shadows != ShadowCasting::ShadowsOnly);
                }
                if (cluster_shadow_cull_ready_) {
                    for (const ClusterShadowJob& job : cluster_shadow_jobs_) {
                        merge_cpu(job.mesh, job.page_revision, job.cpu_feedback, true);
                    }
                }
            } else if (cluster_scratch_.buffer != nullptr) {
                harvest_cluster_feedback();
                const bool will_wait_sync = sync_feedback && can_wait_;
                if (!will_wait_sync &&
                    pending_cluster_feedback_.size() >= kMaxPendingClusterFeedback && can_wait_) {
                    harvest_oldest_cluster_feedback();
                }
                const bool can_enqueue =
                    will_wait_sync || pending_cluster_feedback_.size() < kMaxPendingClusterFeedback;
                if (can_enqueue) {
                    const std::uint64_t serial = ++feedback_serial_;
                    std::uint32_t total_words = 0;
                    feedback_entries.reserve(cluster_jobs_.size() + cluster_shadow_jobs_.size());
                    std::unordered_map<ClusterMeshId, bool> has_entry;
                    for (const ClusterCullJob& job : cluster_jobs_) {
                        if (job.mesh == ClusterMeshId::None || job.group_count == 0U ||
                            job.shadows == ShadowCasting::ShadowsOnly) {
                            continue;
                        }
                        const std::uint32_t src_word =
                            detail::cluster_group_feedback_at(job.scratch_base, job.group_count);
                        if (static_cast<std::uint64_t>(src_word) + job.group_count >
                            cluster_scratch_words_) {
                            continue;
                        }
                        feedback_entries.push_back({.mesh = job.mesh,
                                                    .page_revision = job.page_revision,
                                                    .submission_serial = serial,
                                                    .dst_offset = total_words,
                                                    .group_count = job.group_count,
                                                    .src_word = src_word,
                                                    .from_shadow = false});
                        has_entry[job.mesh] = true;
                        total_words += job.group_count;
                    }
                    if (cluster_shadow_cull_ready_ && cluster_shadow_scratch_.buffer != nullptr) {
                        for (const ClusterShadowJob& job : cluster_shadow_jobs_) {
                            if (job.mesh == ClusterMeshId::None || job.group_count == 0U) {
                                continue;
                            }
                            const std::uint32_t src_word = detail::cluster_group_feedback_at(
                                job.scratch_base, job.group_count);
                            if (static_cast<std::uint64_t>(src_word) + job.group_count >
                                cluster_shadow_scratch_words_) {
                                continue;
                            }
                            feedback_entries.push_back({.mesh = job.mesh,
                                                        .page_revision = job.page_revision,
                                                        .submission_serial = serial,
                                                        .dst_offset = total_words,
                                                        .group_count = job.group_count,
                                                        .src_word = src_word,
                                                        .from_shadow = true});
                            has_entry[job.mesh] = true;
                            total_words += job.group_count;
                        }
                    }
                    for (const ClusterCullJob& job : cluster_jobs_) {
                        if (job.shadows != ShadowCasting::ShadowsOnly ||
                            has_entry.contains(job.mesh)) {
                            continue;
                        }
                        if (const auto live_it = cluster_meshes_.find(job.mesh);
                            live_it != cluster_meshes_.end() &&
                            live_it->second.page_revision == job.page_revision &&
                            serial > live_it->second.last_feedback_serial) {
                            live_it->second.feedback.assign(live_it->second.group_count, 0U);
                            live_it->second.last_feedback_serial = serial;
                        }
                    }
                    if (total_words > 0U) {
                        feedback_total_bytes = std::uint64_t{total_words} * sizeof(std::uint32_t);
                        auto staging = create_validated_buffer(
                            WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, feedback_total_bytes,
                            "cluster feedback staging buffer");
                        if (staging) {
                            feedback_staging = staging.value();
                            for (const ClusterFeedbackEntry& entry : feedback_entries) {
                                wgpuCommandEncoderCopyBufferToBuffer(
                                    encoder,
                                    entry.from_shadow ? cluster_shadow_scratch_.buffer
                                                      : cluster_scratch_.buffer,
                                    std::uint64_t{entry.src_word} * sizeof(std::uint32_t),
                                    feedback_staging,
                                    std::uint64_t{entry.dst_offset} * sizeof(std::uint32_t),
                                    std::uint64_t{entry.group_count} * sizeof(std::uint32_t));
                            }
                        }
                    }
                }
            }
        }
        count_generated_frame();
        submit(encoder);
        if (feedback_staging != nullptr) {
            if (sync_feedback && can_wait_) {
                std::vector<std::uint32_t> words(
                    static_cast<std::size_t>(feedback_total_bytes / sizeof(std::uint32_t)), 0U);
                if (auto mapped =
                        map_and_read(feedback_staging, std::as_writable_bytes(std::span(words)));
                    mapped) {
                    apply_cluster_feedback_entries(feedback_entries, words);
                }
                destroy_buffer(feedback_staging);
            } else {
                auto slot = std::make_shared<PendingClusterFeedback>();
                slot->buffer = feedback_staging;
                slot->byte_size = static_cast<std::size_t>(feedback_total_bytes);
                slot->words.resize(slot->byte_size / sizeof(std::uint32_t), 0U);
                slot->entries = std::move(feedback_entries);
                WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
                callback.mode =
                    can_wait_ ? WGPUCallbackMode_WaitAnyOnly : WGPUCallbackMode_AllowSpontaneous;
                callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView /*message*/,
                                       void* userdata, void* /*unused*/) {
                    std::unique_ptr<std::shared_ptr<PendingClusterFeedback>> holder(
                        static_cast<std::shared_ptr<PendingClusterFeedback>*>(userdata));
                    PendingClusterFeedback& pending = **holder;
                    if (!pending.alive) {
                        return;
                    }
                    if (status == WGPUMapAsyncStatus_Success && pending.buffer != nullptr) {
                        if (wgpuBufferReadMappedRange(pending.buffer, 0, pending.words.data(),
                                                      pending.byte_size) == WGPUStatus_Success) {
                            pending.ok = true;
                        }
                        wgpuBufferUnmap(pending.buffer);
                    }
                    pending.done = true;
                };
                callback.userdata1 = new std::shared_ptr<PendingClusterFeedback>(slot);
                slot->future = wgpuBufferMapAsync(feedback_staging, WGPUMapMode_Read, 0,
                                                  slot->byte_size, callback);
                pending_cluster_feedback_.push_back(std::move(slot));
            }
        }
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

    VsyncMode set_vsync(VsyncMode mode) override {
        vsync_ = surface_ == nullptr ? mode : VsyncMode::Enabled;
        return vsync_;
    }
    [[nodiscard]] VsyncMode vsync() const override { return vsync_; }

    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t>
    texture_size(TextureId texture) const override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return {0, 0};
        }
        return {it->second.desc.width, it->second.desc.height};
    }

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
        stats.persistent_instances = persistent_slots_.live();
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
        TextureDesc desc;
        TextureFormat stored = TextureFormat::Rgba8;
        bool renderable = false;
    };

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

    struct Batch {
        TextureId texture = TextureId::None;
        Material material;
        ShaderKind kind = ShaderKind::Sprite;
        WGPURenderPipeline pipeline = nullptr;
        TextureBindings bindings{};
        std::array<float, 4> texel{};
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        bool particles = false;
    };

    static constexpr std::uint32_t kPostTextures = 3;
    static constexpr detail::GraphResource kNoResource =
        std::numeric_limits<detail::GraphResource>::max();

    struct ExposureHistory {
        std::array<GpuTexture, 2> brightness{};
        std::uint8_t brightness_last = 0;
        bool measured = false;
        std::uint64_t version = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };

    struct PendingExposure {
        TextureId target = TextureId::None;
        std::uint8_t next_idx = 0;
        std::uint64_t version = 0;
    };

    struct PendingMotionBlur {
        TextureId target = TextureId::None;
        Mat4 view_projection{};
    };

    struct ActiveTargets {
        GpuTexture depth;
        GpuTexture prepass_depth;
        GpuTexture prepass_normals;
        GpuTexture world;
        GpuTexture ldr;
        GpuTexture post_world;
        GpuTexture fsr_color;
    };

    struct FrameBindings {
#ifdef SLASH_RENDER_TEST_HOOKS
        FrameBindings() {
            if (GpuGraphProbe* probe = active_graph_probe(); probe != nullptr) {
                ++probe->live_frames;
                probe->prepass_depth = nullptr;
                probe->scene_depth = nullptr;
                probe->depth_bindings = 0;
                probe->normal_bindings = 0;
            }
        }
        ~FrameBindings() {
            if (GpuGraphProbe* probe = active_graph_probe(); probe != nullptr) {
                --probe->live_frames;
            }
        }
        FrameBindings(const FrameBindings&) = delete;
        FrameBindings& operator=(const FrameBindings&) = delete;
        FrameBindings(FrameBindings&&) = delete;
        FrameBindings& operator=(FrameBindings&&) = delete;
#endif
        detail::FrameGraph graph;
        Result<void> status;
        WGPUCommandEncoder encoder = nullptr;
        WGPUComputePassEncoder active_compute_pass = nullptr;
        std::vector<detail::GraphResource> mesh_inputs;
        detail::GraphResource mesh_draws = kNoResource;
        detail::GraphResource radiance = kNoResource;
        detail::GraphResource hzb_current = kNoResource;
        detail::GraphResource cluster_args = kNoResource;
        detail::GraphResource cluster_shadow_args = kNoResource;
        detail::GraphResource mesh_args = kNoResource;
        detail::GraphResource cluster_geometry = kNoResource;
        detail::GraphResource visibility = kNoResource;
        detail::GraphResource lighting = kNoResource;
        detail::GraphResource fog = kNoResource;
        std::vector<GpuTexture> bound;
        std::vector<std::pair<detail::GraphResource, GpuTexture*>> target_links;

        WGPUComputePassEncoder ensure_compute_pass() {
            if (active_compute_pass == nullptr) {
                active_compute_pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
            }
            return active_compute_pass;
        }

        void end_compute_pass() {
            if (active_compute_pass != nullptr) {
                wgpuComputePassEncoderEnd(active_compute_pass);
                wgpuComputePassEncoderRelease(active_compute_pass);
                active_compute_pass = nullptr;
            }
        }

        [[nodiscard]] std::vector<detail::GraphResource>
        mesh_reads(bool with_lighting, detail::GraphResource depth = kNoResource) const {
            auto reads = mesh_inputs;
            if (with_lighting && lighting != kNoResource) {
                reads.push_back(lighting);
            }
            if (depth != kNoResource) {
                if (visibility != kNoResource) {
                    reads.push_back(visibility);
                    reads.push_back(cluster_geometry);
                }
                reads.push_back(depth);
            }
            return reads;
        }

        [[nodiscard]] std::vector<detail::GraphResource>
        sky_reads(detail::GraphResource color, detail::GraphResource depth) const {
            std::vector<detail::GraphResource> reads{color, depth};
            if (fog != kNoResource) {
                reads.push_back(fog);
            }
            return reads;
        }

        detail::GraphResource import(std::string_view name, const GpuTexture& texture) {
            const detail::GraphResource r = graph.import(name);
            bound.resize(static_cast<std::size_t>(r) + 1U);
            bound[r] = texture;
            return r;
        }

        detail::GraphResource transient(std::string_view name, detail::GraphShape shape,
                                        GpuTexture* target = nullptr) {
            const detail::GraphResource r = graph.transient(name, shape);
            bound.resize(static_cast<std::size_t>(r) + 1U);
            if (target != nullptr) {
                target_links.emplace_back(r, target);
            }
            return r;
        }

        [[nodiscard]] const GpuTexture& tex(detail::GraphResource r) const {
            static const GpuTexture kEmpty{};
            return r < bound.size() ? bound[r] : kEmpty;
        }

        [[nodiscard]] WGPUTextureView view(detail::GraphResource r) const { return tex(r).view; }
    };

    using MeshBindings = std::array<std::pair<WGPUTextureView, WGPUSampler>, kMeshTextures + 5>;
    static_assert(kMeshTextures + 2 >= kMaterialSamplers);
    static_assert(kMeshTextures + 5 <= kMeshSamplerBinding);

    struct CubeTexture {
        WGPUTexture texture = nullptr;
        WGPUTextureView view = nullptr;
        std::vector<WGPUTextureView> levels;
        std::vector<WGPUTextureView> faces;
    };
    struct ScreenArray {
        WGPUTexture texture = nullptr;
        WGPUTextureView view = nullptr;
        std::array<WGPUTextureView, kSdfgiScreenLayers> layers{};
        std::uint32_t count = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    struct ProbeOffsets {
        std::vector<std::uint32_t> mipmaps;
        std::vector<std::uint32_t> filters;
    };
    struct RadianceOffsets {
        std::array<std::uint32_t, kCubeFaces> faces{};
        std::vector<std::uint32_t> mipmaps;
        std::vector<std::uint32_t> filters;
    };

    struct WebSkin {
        SkinWords words;
        std::array<WGPUBuffer, 3> buffers{};
        bool has_weights = false;
    };

    struct SkinJob {
        MeshId mesh = MeshId::None;
        SkinId skin = SkinId::None;
        SkinUniforms uniforms;
    };

    struct Mesh {
        WGPUBuffer vertices = nullptr;
        WGPUBuffer indices = nullptr;
        std::vector<IndexRange> ranges{};   // NOLINT(readability-redundant-member-init)
        std::vector<float> lod_distances{}; // NOLINT(readability-redundant-member-init)
        std::size_t vertex_count = 0;
        Bounds bounds;
        WGPUBuffer previous = nullptr;
        bool moved = false;
        bool storage = false;
        bool previous_storage = false;
        std::uint64_t version = 0;
        std::uint64_t index_capacity = 0;
    };

    static constexpr std::size_t kNoClusterJob = std::numeric_limits<std::size_t>::max();

    struct ClusterFallback {
        std::vector<std::uint32_t> groups;
        std::vector<std::uint32_t> clusters;
        std::vector<std::uint32_t> source_indices;
    };

    struct WebGpuClusterMesh {
        WGPUBuffer vertices = nullptr;
        WGPUBuffer groups_buf = nullptr;
        WGPUBuffer clusters_buf = nullptr;
        WGPUBuffer source_indices_buf = nullptr;
        WGPUBindGroup input_group = nullptr;
        std::uint64_t groups_bytes = 0;
        std::uint64_t clusters_bytes = 0;
        std::uint64_t src_indices_bytes = 0;
        std::size_t vertex_count = 0;
        std::uint32_t group_count = 0;
        std::uint32_t cluster_count = 0;
        std::uint32_t total_cluster_indices = 0;
        Bounds bounds;
        Bounds base_bounds;
        bool has_base_bounds = false;
        double max_extent = 0.0;
        std::uint64_t page_revision = 0;
        std::uint64_t last_feedback_serial = 0;
        std::vector<std::uint32_t> feedback;
        std::shared_ptr<ClusterFallback> fallback;
    };

    struct ClusterFeedbackEntry {
        ClusterMeshId mesh = ClusterMeshId::None;
        std::uint64_t page_revision = 0;
        std::uint64_t submission_serial = 0;
        std::uint32_t dst_offset = 0;
        std::uint32_t group_count = 0;
        std::uint32_t src_word = 0;
        bool from_shadow = false;
    };

    static constexpr std::size_t kMaxPendingClusterFeedback = 3;

    struct PendingClusterFeedback {
        bool alive = true;
        bool done = false;
        bool ok = false;
        WGPUBuffer buffer = nullptr;
        std::size_t byte_size = 0;
        WGPUFuture future = WGPU_FUTURE_INIT;
        std::vector<std::uint32_t> words;
        std::vector<ClusterFeedbackEntry> entries;
    };

    static bool scene_uses_ray_tracing(const Scene3D& scene) noexcept {
        return scene.ray_tracing.shadows || scene.ray_tracing.ambient_occlusion ||
               scene.ray_tracing.reflections || scene.ray_tracing.global_illumination;
    }

    struct HzbHistory;

    struct ClusterCullJob {
        ClusterMeshId mesh = ClusterMeshId::None;
        std::uint64_t page_revision = 0;
        std::uint32_t group_count = 0;
        std::uint32_t cluster_count = 0;
        WGPUBindGroup input_group = nullptr;
        WGPUBuffer vertices_buf = nullptr;
        std::uint64_t vertices_bytes = 0;
        WGPUBuffer groups_buf = nullptr;
        WGPUBuffer clusters_buf = nullptr;
        WGPUBuffer source_indices_buf = nullptr;
        std::uint64_t groups_bytes = 0;
        std::uint64_t clusters_bytes = 0;
        std::uint64_t src_indices_bytes = 0;
        std::shared_ptr<ClusterFallback> fallback;
        std::vector<std::uint32_t> cpu_feedback;
        detail::ClusterCullUniforms uniforms{};
        Mat4 transform{};
        Mat4 previous{};
        double max_extent = 0.0;
        float threshold = 0.0F;
        ShadowCasting shadows = ShadowCasting::On;
        bool game_vertex = false;
        std::uint32_t scratch_base = 0;
        std::uint32_t cut_index_base = 0;
        std::uint32_t vis_index_base = 0;
        std::uint32_t vis2_index_base = 0;
        std::uint32_t out_index_capacity = 0;
        std::uint32_t cut_args_byte_offset = 0;
        std::uint32_t vis_args_byte_offset = 0;
        std::uint32_t vis2_args_byte_offset = 0;
        bool write_cut = false;
        bool hzb_eligible = false;
        bool hzb_pass2_ran = false;
        std::uint32_t vis_job_id = 0;
    };

    struct ClusterShadowJob {
        ClusterMeshId mesh = ClusterMeshId::None;
        std::uint64_t page_revision = 0;
        std::uint32_t group_count = 0;
        WGPUBindGroup input_group = nullptr;
        std::shared_ptr<ClusterFallback> fallback;
        std::vector<std::uint32_t> cpu_feedback;
        detail::ClusterCullUniforms uniforms{};
        std::uint32_t scratch_base = 0;
        std::uint32_t cut_index_base = 0;
        std::uint32_t out_index_capacity = 0;
        std::uint32_t cut_args_byte_offset = 0;
    };

    struct AsyncClusterPipeline {
        bool alive = true;
        bool module_checked = false;
        bool pipeline_done = false;
        bool failed = false;
        WGPUShaderModule module = nullptr;
        WGPUComputePipeline pipeline = nullptr;
        std::string error;
    };

    void release_cluster_mesh(WebGpuClusterMesh& mesh) {
        if (mesh.input_group != nullptr) {
            wgpuBindGroupRelease(mesh.input_group);
            mesh.input_group = nullptr;
        }
        destroy_buffer(mesh.vertices);
        destroy_buffer(mesh.groups_buf);
        destroy_buffer(mesh.clusters_buf);
        destroy_buffer(mesh.source_indices_buf);
    }

    void apply_cluster_feedback_entries(std::span<const ClusterFeedbackEntry> entries,
                                        std::span<const std::uint32_t> words) {
        std::unordered_map<ClusterMeshId, bool> reset;
        for (const ClusterFeedbackEntry& entry : entries) {
            const auto live_it = cluster_meshes_.find(entry.mesh);
            if (live_it == cluster_meshes_.end() ||
                live_it->second.page_revision != entry.page_revision) {
                continue;
            }
            if (static_cast<std::size_t>(entry.dst_offset) + entry.group_count > words.size()) {
                continue;
            }
            std::vector<std::uint32_t>& dst = live_it->second.feedback;
            const auto [reset_it, first_for_mesh] = reset.try_emplace(entry.mesh, false);
            if (first_for_mesh) {
                if (entry.submission_serial <= live_it->second.last_feedback_serial) {
                    continue;
                }
                reset_it->second = true;
                dst.assign(live_it->second.group_count, 0U);
                live_it->second.last_feedback_serial = entry.submission_serial;
            } else if (!reset_it->second) {
                continue;
            }
            const std::size_t n = std::min<std::size_t>(dst.size(), entry.group_count);
            for (std::size_t g = 0; g < n; ++g) {
                dst[g] = merge_cluster_feedback(dst[g], words[entry.dst_offset + g]);
            }
        }
    }

    void harvest_cluster_feedback() {
        for (auto it = pending_cluster_feedback_.begin(); it != pending_cluster_feedback_.end();) {
            PendingClusterFeedback& slot = **it;
            if (!slot.done && can_wait_) {
                WGPUFutureWaitInfo wait = WGPU_FUTURE_WAIT_INFO_INIT;
                wait.future = slot.future;
                (void)wgpuInstanceWaitAny(instance_, 1, &wait, 0);
            }
            if (!slot.done) {
                ++it;
                continue;
            }
            if (slot.ok) {
                apply_cluster_feedback_entries(slot.entries, slot.words);
            }
            destroy_buffer(slot.buffer);
            it = pending_cluster_feedback_.erase(it);
        }
    }

    void harvest_oldest_cluster_feedback() {
        if (pending_cluster_feedback_.empty()) {
            return;
        }
        PendingClusterFeedback& slot = **pending_cluster_feedback_.begin();
        if (!slot.done && can_wait_) {
            WGPUFutureWaitInfo wait = WGPU_FUTURE_WAIT_INFO_INIT;
            wait.future = slot.future;
            (void)wgpuInstanceWaitAny(instance_, 1, &wait, UINT64_MAX);
        }
        slot.alive = false;
        if (slot.done && slot.ok) {
            apply_cluster_feedback_entries(slot.entries, slot.words);
        }
        destroy_buffer(slot.buffer);
        pending_cluster_feedback_.erase(pending_cluster_feedback_.begin());
    }

    void release_cluster_feedback_resources() {
        for (const std::shared_ptr<PendingClusterFeedback>& slot : pending_cluster_feedback_) {
            slot->alive = false;
            destroy_buffer(slot->buffer);
        }
        pending_cluster_feedback_.clear();
    }

    struct MeshBatch {
        WGPUBuffer vertices = nullptr;
        WGPUBuffer indices = nullptr;
        IndexRange range;
        Bounds bounds;
        WGPURenderPipeline pipeline = nullptr;
        WGPURenderPipeline normal_pipeline = nullptr;
        MeshBindings bindings{};
        WGPURenderPipeline subsurface_pipeline = nullptr;
        WGPURenderPipeline blend_pipeline = nullptr;
        std::uint32_t blend_slot = 0;
        WGPUBuffer previous_vertices = nullptr;
        std::uint64_t version = 0;
        std::size_t cluster_job = kNoClusterJob;
        MaterialId material_id = MaterialId::None;
        std::uint32_t persistent_slot = kNoSlot;
        float lod_bias = 1.0F;
        std::uint32_t fixed_lod = kAutoLod;
    };

    enum class MeshPass : std::uint8_t { Color, Normal, Motion, Subsurface, MeshBlend };

    struct MeshPipeline {
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
        CullMode cull = CullMode::Back;
        bool blended = false;
        BlendMode blend = BlendMode::Mix;
        bool clustered = false;
        ShaderId game = ShaderId::None;
        MeshPass pass = MeshPass::Color;
        bool depth_test = true;
        bool depth_write = true;
        DepthCompare depth_compare = DepthCompare::Greater;
        bool has_depth = true;
        WGPURenderPipeline pipeline = nullptr;
    };

    struct MeshPassOverrideInstance {
        std::size_t source_index = 0;
        Material3D material{};
    };

    struct MeshPassDraw {
        std::size_t source_index = 0;
        std::size_t instance_index = 0;
        std::size_t cluster_job = kNoClusterJob;
        std::uint32_t instance_at = 0;
        std::uint32_t surface_at = 0;
        std::uint32_t game_at = 0;
        WGPURenderPipeline pipeline = nullptr;
        MeshBindings bindings{};
        bool has_game_shader = false;
        bool has_game_vertex = false;
    };

    struct MeshPassPlan {
        std::vector<MeshPassDraw> draws;
        std::vector<std::size_t> order;
        std::uint32_t run_first = 0;
        std::uint32_t run_count = 0;
        std::uint32_t target_width = 0;
        std::uint32_t target_height = 0;
        std::uint32_t scene_at = 0;
        WGPUBindGroup cluster_group = nullptr;
    };

    struct StorageBuffer;

    struct AsyncBufferWatch {
        bool alive = true;
        bool superseded = false;
        bool check_inline = false;
        bool failed = false;
        bool evicted = false;
        bool reported = false;
        int remaining = 2;
        WebGpuDevice* owner = nullptr;
        StorageBuffer* slot = nullptr;
        WGPUBuffer handle = nullptr;
        std::string label;
        std::string error;
    };

    struct StorageBuffer {
        WGPUBuffer buffer = nullptr;
        std::uint64_t capacity = 0;
        std::shared_ptr<AsyncBufferWatch> watch;
    };

    struct AsyncHzbPair;

    struct HzbHistory {
        std::array<StorageBuffer, 2> buffers{};
        std::shared_ptr<AsyncHzbPair> pending_pair;
        std::size_t last = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t levels = 0;
        std::array<std::uint32_t, detail::kHzbMaxLevels> offsets{};
        Mat4 prev_jittered_vp{};
        std::uint64_t origin_revision = 0;
        bool primed = false;
    };

    struct AsyncHzbPair {
        bool alive = true;
        bool cancelled = false;
        bool check_inline = false;
        bool failed = false;
        int remaining = 4;
        std::uint64_t bytes = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::array<WGPUBuffer, 2> buffers{};
        std::string error;
        WebGpuDevice* owner = nullptr;
        HzbHistory* history = nullptr;
    };

    struct FogFrames {
        FogClock clock;
        std::array<WGPUBuffer, 2> density{};
        WGPUBuffer scratch = nullptr;
        WGPUBuffer fog = nullptr;
        std::uint64_t bytes = 0;
        std::size_t last = 0;
        std::array<std::uint32_t, 3> size{};
    };

    struct SdfgiFrames {
        SdfgiState state;
        SdfgiLayout layout;
        std::array<WGPUBuffer, 5> buffers{};
    };
    struct SdfgiVoxelizeDraw {
        std::size_t draw = 0;
        std::uint32_t uniforms = 0;
        std::array<std::uint32_t, 2> groups{};
    };
    struct SdfgiWork {
        SdfgiFrames* frames = nullptr;
        std::vector<SdfgiStep> steps;
        std::vector<std::uint32_t> uniforms;
        std::vector<std::vector<SdfgiVoxelizeDraw>> voxelized;
        std::uint32_t gather = 0;
        bool radiance = false;
    };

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

    struct MotionBlurFrames {
        GpuTexture velocity;
        std::array<std::uint32_t, 2> velocity_size{};
        Mat4 view_projection{};
        bool primed = false;
    };

    struct ShadowRunRange {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };

    struct VisDrawEntry {
        std::size_t draw_index = 0;
        std::size_t job_index = 0;
        std::uint32_t job_id = 0;
        std::uint32_t write_uniform_at = 0;
        std::uint32_t pass_uniform_at = 0;
        std::uint32_t subsurface_uniform_at = 0;
        std::uint32_t mesh_blend_uniform_at = 0;
    };

    struct MeshUniforms {
        std::uint32_t camera = 0;
        MeshCameraUniforms camera_uniforms{};
        std::uint32_t scene = 0;
        std::uint32_t scene_no_screen = 0;
        std::uint32_t unreflected = 0;
        std::uint32_t shadows = 0;
        FogFrames* fog_frames = nullptr;
        std::array<std::uint32_t, 4> fog{};
        std::uint32_t fog_sky = 0;
        std::vector<std::uint32_t> passes;
        std::vector<std::pair<std::uint32_t, std::uint32_t>> draws;
        std::vector<std::uint32_t> games;
        std::vector<std::uint32_t> shadow_games;
        std::vector<std::size_t> order;
        std::vector<CullRun> runs;
        std::uint32_t camera_runs = 0;
        std::uint32_t cull_draws = 0;
        std::uint32_t cull_passes = 1;
        std::vector<ShadowRunRange> shadow_ranges;
        std::vector<std::vector<std::size_t>> shadow_direct;
        std::vector<MeshPassPlan> mesh_pass_plans;
        std::vector<std::uint32_t> bases;
        std::array<std::uint32_t, 2> cull{};
        std::array<std::uint32_t, 2> cull_pass2{};
        std::vector<std::array<std::uint32_t, 4>> cluster_cull;
        std::vector<std::array<std::uint32_t, 3>> cluster_cull_pass2;
        std::vector<std::array<std::uint32_t, 4>> cluster_shadow_cull;
        std::array<std::uint32_t, detail::kHzbMaxLevels> hzb_uniforms{};
        std::uint32_t hzb_levels = 0;
        HzbHistory* hzb = nullptr;
        Mat4 drawn_view_projection{};
        bool hzb_active = false;
        bool ordinary_hzb_pass2 = false;
        bool any_cluster_hzb_pass2 = false;
        bool any_hzb_pass2 = false;
        std::vector<std::pair<std::uint32_t, std::uint32_t>> blend_draws;
        std::optional<std::array<std::uint32_t, 2>> mesh_blend;
        std::vector<VisDrawEntry> vis_draws;
        WGPURenderPipeline vis_resolve_pipeline = nullptr;
        WGPURenderPipeline vis_world_pipeline = nullptr;
        WGPURenderPipeline vis_subsurface_pipeline = nullptr;
        WGPURenderPipeline vis_mesh_blend_pipeline = nullptr;
    };

    struct ShadowAtlasTexture {
        GpuTexture gpu;
        std::uint32_t size = 0;
    };

    struct SsrHistory {
        GpuTexture texture;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        SsrCamera camera;
        bool primed = false;
    };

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
        ShaderId shader = ShaderId::None;
        WGPURenderPipeline pipeline = nullptr;
    };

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
        WGPUShaderModule compute = nullptr;
        WGPUComputePipeline compute_pipeline = nullptr;
        std::uint8_t compositor_outputs = 1;
        bool compositor_compute = false;
        bool retired = false;
    };

    struct ParticleSystem {
        WGPUBuffer buffer = nullptr;
        std::uint32_t amount = 0;
        std::uint32_t trail = 1;
        WGPUBuffer emissions = nullptr;
    };

    struct ParticleSystem3D {
        WGPUBuffer buffer = nullptr;
        WGPUBuffer keys = nullptr;
        WGPUBuffer snapshot = nullptr;
        std::uint32_t amount = 0;
    };

    struct ParticleJob {
        ComputeKind kind = ComputeKind::Process;
        WGPUBuffer particles = nullptr;
        std::uint32_t amount = 0;
        std::uint32_t trail = 1;
        bool reset = false;
        std::uint32_t material = 0;
        std::uint32_t steps = 0;
        std::uint32_t history = 0;
        std::uint32_t step_count = 0;
        WGPUBuffer source = nullptr;
        WGPUBuffer target = nullptr;
        std::uint32_t chain = 0;
        EmitUniforms emit{};
        DrawUniforms look{};
        SortUniforms3D sort{};
        MeshUniforms3D mesh{};
        StagesUniforms3D stages{};
    };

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

    WGPUSampler make_sampler(const SamplerKey& key) const {
        WGPUSamplerDescriptor info = WGPU_SAMPLER_DESCRIPTOR_INIT;
        info.minFilter =
            key.filter == Filter::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
        info.magFilter = info.minFilter;
        info.mipmapFilter = (key.mipmaps && key.filter == Filter::Linear)
                                ? WGPUMipmapFilterMode_Linear
                                : WGPUMipmapFilterMode_Nearest;
        info.addressModeU = key.repeat ? WGPUAddressMode_Repeat : WGPUAddressMode_ClampToEdge;
        info.addressModeV = info.addressModeU;
        info.addressModeW = info.addressModeU;
        info.lodMinClamp = 0.0F;
        info.lodMaxClamp = key.mipmaps ? 32.0F : 0.0F;
        info.maxAnisotropy = static_cast<std::uint16_t>(key.max_anisotropy);
        return wgpuDeviceCreateSampler(device_, &info);
    }

    WGPUSampler sampler_for(SamplerKey key) const {
        const SamplerKey normalized = normalize_sampler_key(key);
        if (const auto it = samplers_.find(normalized); it != samplers_.end()) {
            return it->second;
        }
        WGPUSampler sampler = make_sampler(normalized);
        if (sampler == nullptr) {
            return samplers_.at({.filter = normalized.filter, .repeat = normalized.repeat});
        }
        samplers_.emplace(normalized, sampler);
        return sampler;
    }

    std::pair<WGPUTextureView, WGPUSampler> binding(TextureId texture, bool repeat) const {
        if (texture == TextureId::None) {
            return {white_.view, sampler_for({.filter = Filter::Linear, .repeat = repeat})};
        }
        const Texture& found = textures_.at(texture);
        return {found.gpu.view, sampler_for({.filter = found.desc.filter,
                                             .mipmaps = effective_mip_levels(found.desc) > 1,
                                             .repeat = repeat,
                                             .max_anisotropy = found.desc.max_anisotropy})};
    }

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

    [[nodiscard]] std::size_t frame_vertex_count() const {
        return vertices_.size() + particle_vertices_;
    }

    void push_error_scopes() {
        for (const WGPUErrorFilter filter : kErrorFilters) {
            wgpuDevicePushErrorScope(device_, filter);
        }
    }

    struct ScopeResult {
        WGPUErrorType type = WGPUErrorType_Unknown;
        std::string message;
    };

    ScopeResult pop_error_scope_sync() {
        auto result = std::make_shared<ScopeResult>();
        WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_WaitAnyOnly;
        callback.userdata1 = new std::shared_ptr<ScopeResult>(result);
        callback.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type,
                               WGPUStringView text, void* userdata, void* /*unused*/) {
            const std::unique_ptr<std::shared_ptr<ScopeResult>> holder(
                static_cast<std::shared_ptr<ScopeResult>*>(userdata));
            auto& out = **holder;
            out.type = status == WGPUPopErrorScopeStatus_Success ? type : WGPUErrorType_Unknown;
            out.message = view_string(text);
        };
        WGPUFutureWaitInfo wait = WGPU_FUTURE_WAIT_INFO_INIT;
        wait.future = wgpuDevicePopErrorScope(device_, callback);
        if (wgpuInstanceWaitAny(instance_, 1, &wait, UINT64_MAX) != WGPUWaitStatus_Success) {
            return {.type = WGPUErrorType_Unknown,
                    .message = "waiting for WebGPU error scope failed"};
        }
        return std::move(*result);
    }

    Result<void> scoped_errors() {
        std::string message;
        for (std::size_t i = 0; i < kErrorFilters.size(); ++i) {
            const ScopeResult popped = pop_error_scope_sync();
            if (popped.type == WGPUErrorType_NoError) {
                continue;
            }
            const std::string text =
                popped.message.empty() ? "unknown WebGPU error" : popped.message;
            log::error("WebGPU reported an error", {{"error", text}});
            message += (message.empty() ? "" : "; ") + text;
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

    Result<void> reported_errors() {
        std::string message;
        while (char* error = slash_webgpu_take_error()) {
            const std::string text = take_string(error);
            log::error("WebGPU reported an error", {{"error", text}});
            message += (message.empty() ? "" : "; ") + text;
        }
        if (!can_wait_ && !message.empty()) {
            evict_unresolved_watched_storage();
        }
        if (pending_buffer_error_.has_value()) {
            Error err = std::move(*pending_buffer_error_);
            pending_buffer_error_.reset();
            if (message.empty()) {
                return err;
            }
            return make_error(ErrorCode::PlatformFailure,
                              err.message + "; WebGPU reported: " + message);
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

    Result<WGPUBuffer> create_validated_buffer(WGPUBufferUsage usage, std::uint64_t size,
                                               std::string_view label) {
        if (!can_wait_) {
            WGPUBuffer buffer = create_buffer(usage, size);
            if (buffer == nullptr) {
                return make_error(ErrorCode::PlatformFailure,
                                  std::string("allocating ") + std::string(label) + " failed");
            }
            return buffer;
        }
        wgpuDevicePushErrorScope(device_, WGPUErrorFilter_Validation);
        wgpuDevicePushErrorScope(device_, WGPUErrorFilter_OutOfMemory);
        WGPUBuffer buffer = create_buffer(usage, size);
        const ScopeResult oom = pop_error_scope_sync();
        const ScopeResult validation = pop_error_scope_sync();
        if (buffer == nullptr || oom.type != WGPUErrorType_NoError ||
            validation.type != WGPUErrorType_NoError) {
            destroy_raw_buffer(buffer);
            std::string msg =
                validation.type == WGPUErrorType_NoError ? oom.message : validation.message;
            if (msg.empty()) {
                msg = std::string("allocating ") + std::string(label) + " failed";
            }
            return make_error(ErrorCode::PlatformFailure, msg);
        }
        return buffer;
    }

    static void destroy_raw_buffer(WGPUBuffer buffer) {
        if (buffer != nullptr) {
            wgpuBufferDestroy(buffer);
            wgpuBufferRelease(buffer);
        }
    }

    void destroy_buffer(WGPUBuffer buffer) {
        if (buffer != nullptr) {
            invalidate_buffer_bind_groups(buffer);
            destroy_raw_buffer(buffer);
        }
    }

    void retire_buffer(WGPUBuffer buffer) {
        if (buffer != nullptr) {
            invalidate_buffer_bind_groups(buffer);
            pending_buffers_.push_back(buffer);
        }
    }

    void submit(WGPUCommandEncoder encoder) {
        WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(queue_, 1, &commands);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
    }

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
        };
        auto mapping = std::make_shared<Mapping>();
        WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_WaitAnyOnly;
        callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void* userdata,
                               void* /*unused*/) {
            const std::unique_ptr<std::shared_ptr<Mapping>> holder(
                static_cast<std::shared_ptr<Mapping>*>(userdata));
            auto& result = **holder;
            result.done = true;
            result.status = status;
            result.message = view_string(message);
        };
        callback.userdata1 = new std::shared_ptr<Mapping>(mapping);
        WGPUFutureWaitInfo wait = WGPU_FUTURE_WAIT_INFO_INIT;
        wait.future = wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, out.size(), callback);
        const WGPUWaitStatus waited = wgpuInstanceWaitAny(instance_, 1, &wait, UINT64_MAX);
        if (auto errors = scoped_errors(); !errors) {
            return errors;
        }
        if (waited != WGPUWaitStatus_Success || !mapping->done ||
            mapping->status != WGPUMapAsyncStatus_Success) {
            return make_error(ErrorCode::PlatformFailure,
                              "waiting for the GPU failed" +
                                  (mapping->message.empty() ? "" : ": " + mapping->message));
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
        const std::array process_inputs{storage_entry(0, true), storage_entry(1, true)};
        process_inputs_layout_ = layout(process_inputs);
        const std::array process_outputs{storage_entry(0, false), storage_entry(1, false)};
        process_outputs_layout_ = layout(process_outputs);
        const std::array draw_inputs{storage_entry(0, true)};
        draw_inputs_layout_ = layout(draw_inputs);
        const std::array draw_outputs{storage_entry(0, false)};
        draw_outputs_layout_ = layout(draw_outputs);
        emit_outputs_layout_ = layout(process_outputs);
        const std::array mesh_3d_inputs{storage_entry(0, true), storage_entry(1, true),
                                        storage_entry(2, true)};
        mesh_3d_inputs_layout_ = layout(mesh_3d_inputs);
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
        mesh_textures.at(kMeshTextures + 3).texture.viewDimension =
            WGPUTextureViewDimension_2DArray;
        mesh_textures.at(kMeshTextures + 4).texture.viewDimension =
            WGPUTextureViewDimension_CubeArray;
        for (std::uint32_t slot = 0; slot < kSpatialShaderTextures; ++slot) {
            mesh_textures.at(slot).visibility |= WGPUShaderStage_Vertex;
            mesh_textures.at(kMeshSlots + slot).visibility |= WGPUShaderStage_Vertex;
        }
        mesh_textures_layout_ = layout(mesh_textures);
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
        const std::array mesh_blend_id_fragment{
            mesh_fragment[0], mesh_fragment[1], mesh_fragment[2],
            uniform_entry(3, WGPUShaderStage_Fragment, sizeof(MeshBlendIdUniforms))};
        mesh_blend_id_fragment_layout_ = layout(mesh_blend_id_fragment);
        const std::array mesh_instances{storage_entry(6, true, WGPUShaderStage_Vertex),
                                        storage_entry(7, true, WGPUShaderStage_Vertex)};
        mesh_instances_layout_ = layout(mesh_instances);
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
        const std::array shadow_instanced_vertex{
            uniform_entry(0, WGPUShaderStage_Vertex, sizeof(MeshShadowPassUniforms)),
            uniform_entry(1, WGPUShaderStage_Vertex, sizeof(InstanceBaseUniforms))};
        shadow_instanced_vertex_layout_ = layout(shadow_instanced_vertex);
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
        {
            WGPUBindGroupLayoutEntry yuv_entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            yuv_entry.binding = 0;
            yuv_entry.visibility = WGPUShaderStage_Fragment;
            yuv_entry.buffer.type = WGPUBufferBindingType_Uniform;
            yuv_entry.buffer.hasDynamicOffset = 0;
            yuv_entry.buffer.minBindingSize = sizeof(detail::YuvUniforms);
            const std::array yuv_entries{yuv_entry};
            yuv_uniforms_layout_ = layout(yuv_entries);
            WGPUBufferDescriptor buf_desc = WGPU_BUFFER_DESCRIPTOR_INIT;
            buf_desc.size = sizeof(detail::YuvUniforms);
            buf_desc.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
            yuv_uniform_buffer_ = wgpuDeviceCreateBuffer(device_, &buf_desc);
        }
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
        std::array<WGPUBindGroupLayoutEntry, kSsaoSlots> ssao_textures{};
        for (std::uint32_t slot = 0; slot < kSsaoSlots; ++slot) {
            ssao_textures.at(slot) = texture_entry(slot);
            ssao_textures.at(slot).texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        }
        ssao_textures_layout_ = layout(ssao_textures);
        const std::array ssao_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(SsaoUniforms))};
        ssao_uniforms_layout_ = layout(ssao_entries);
        std::array<WGPUBindGroupLayoutEntry, kSsrSlots> ssr_textures{};
        for (std::uint32_t slot = 0; slot < kSsrSlots; ++slot) {
            ssr_textures.at(slot) = texture_entry(slot);
            ssr_textures.at(slot).texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        }
        ssr_textures_layout_ = layout(ssr_textures);
        const std::array ssr_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(SsrUniforms))};
        ssr_uniforms_layout_ = layout(ssr_entries);
        std::array<WGPUBindGroupLayoutEntry, kTaaSlots> taa_textures{};
        for (std::uint32_t slot = 0; slot < kTaaSlots; ++slot) {
            taa_textures.at(slot) = texture_entry(slot);
            taa_textures.at(slot).texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        }
        taa_textures_layout_ = layout(taa_textures);
        const std::array taa_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(TaaUniforms))};
        taa_uniforms_layout_ = layout(taa_entries);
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
        const std::array mesh_blend_entries{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(MeshBlendUniforms)),
            uniform_entry(1, WGPUShaderStage_Fragment, sizeof(MeshBlendRecords))};
        mesh_blend_uniforms_layout_ = layout(mesh_blend_entries);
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
        auto compositor_compute_textures = compositor_textures;
        for (WGPUBindGroupLayoutEntry& entry : compositor_compute_textures) {
            entry.visibility = WGPUShaderStage_Compute;
        }
        compositor_compute_textures_layout_ = layout(compositor_compute_textures);
        for (std::size_t count = 1; count <= kMaxCompositorOutputs; ++count) {
            std::array<WGPUBindGroupLayoutEntry, kMaxCompositorOutputs> outputs{};
            for (std::size_t o = 0; o < count; ++o) {
                outputs.at(o) = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
                outputs.at(o).binding = static_cast<std::uint32_t>(o);
                outputs.at(o).visibility = WGPUShaderStage_Compute;
                outputs.at(o).storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
                outputs.at(o).storageTexture.format = WGPUTextureFormat_RGBA16Float;
                outputs.at(o).storageTexture.viewDimension = WGPUTextureViewDimension_2D;
            }
            compositor_compute_output_layouts_.at(count - 1) =
                layout(std::span<const WGPUBindGroupLayoutEntry>(outputs.data(), count));
        }
        const std::array compositor_compute_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(CompositorUniforms))};
        compositor_compute_uniforms_layout_ = layout(compositor_compute_entries);
        WGPUBindGroupLayoutEntry copy_entry = texture_entry(0);
        copy_entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        copy_textures_layout_ = layout(std::span(&copy_entry, 1));
        const std::array filter{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(RadianceUniforms))};
        filter_uniforms_layout_ = layout(filter);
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
        const std::array skin_inputs{storage_entry(0, true), storage_entry(1, true),
                                     storage_entry(2, true), storage_entry(3, true)};
        skin_inputs_layout_ = layout(skin_inputs);
        const std::array skin_output{storage_entry(0, false)};
        skin_output_layout_ = layout(skin_output);
        const std::array skin_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(SkinUniforms))};
        skin_uniforms_layout_ = layout(skin_entries);
        const std::array graph_inputs{storage_entry(0, true), storage_entry(1, true),
                                      storage_entry(2, true), storage_entry(3, true),
                                      storage_entry(4, true)};
        graph_inputs_layout_ = layout(graph_inputs);
        const std::array graph_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(detail::GraphUniforms))};
        graph_uniforms_layout_ = layout(graph_entries);
        const std::array grains_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(detail::GrainsUniforms))};
        grains_uniforms_layout_ = layout(grains_entries);
        const std::array cull_inputs{storage_entry(0, true), storage_entry(1, true),
                                     storage_entry(2, true), storage_entry(3, true)};
        cull_inputs_layout_ = layout(cull_inputs);
        const std::array cull_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(CullUniforms))};
        cull_uniforms_layout_ = layout(cull_entries);
        const std::array cluster_cull_inputs{storage_entry(0, true), storage_entry(1, true),
                                             storage_entry(2, true), storage_entry(3, true)};
        cluster_cull_inputs_layout_ = layout(cluster_cull_inputs);
        const std::array cluster_cull_outputs{storage_entry(0, false), storage_entry(1, false)};
        cluster_cull_outputs_layout_ = layout(cluster_cull_outputs);
        const std::array cluster_cull_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(detail::ClusterCullUniforms))};
        cluster_cull_uniforms_layout_ = layout(cluster_cull_entries);
        const std::array vis_write_storage{storage_entry(0, true, WGPUShaderStage_Vertex),
                                           storage_entry(1, true, WGPUShaderStage_Vertex)};
        vis_write_storage_layout_ = layout(vis_write_storage);
        const std::array vis_write_uniforms{
            uniform_entry(0, WGPUShaderStage_Vertex, sizeof(MeshCameraUniforms)),
            uniform_entry(1, WGPUShaderStage_Vertex, sizeof(MeshInstanceUniforms)),
            uniform_entry(2, WGPUShaderStage_Vertex, sizeof(detail::VisWriteUniforms))};
        vis_write_uniforms_layout_ = layout(vis_write_uniforms);
        const std::array vis_resolve_storage{storage_entry(0, true, WGPUShaderStage_Fragment),
                                             storage_entry(1, true, WGPUShaderStage_Fragment)};
        vis_resolve_storage_layout_ = layout(vis_resolve_storage);
        const std::array vis_material_storage{storage_entry(0, true, WGPUShaderStage_Fragment),
                                              storage_entry(1, true, WGPUShaderStage_Fragment),
                                              storage_entry(2, true, WGPUShaderStage_Fragment),
                                              storage_entry(3, true, WGPUShaderStage_Fragment),
                                              storage_entry(4, true, WGPUShaderStage_Fragment),
                                              storage_entry(5, true, WGPUShaderStage_Fragment),
                                              storage_entry(6, true, WGPUShaderStage_Fragment),
                                              storage_entry(7, true, WGPUShaderStage_Fragment)};
        vis_material_storage_layout_ = layout(vis_material_storage);
        std::vector<WGPUBindGroupLayoutEntry> vis_textures;
        vis_textures.reserve(24);
        for (std::uint32_t slot = 0; slot <= 5; ++slot) {
            vis_textures.push_back(texture_entry(slot));
            vis_textures.push_back(sampler_entry(kMeshSamplerBinding + slot));
        }
        WGPUBindGroupLayoutEntry vis_buffer_entry = texture_entry(6);
        vis_buffer_entry.texture.sampleType = WGPUTextureSampleType_Uint;
        vis_textures.push_back(vis_buffer_entry);
        vis_textures.push_back(texture_entry(10));
        vis_textures.push_back(sampler_entry(kMeshSamplerBinding + 10));
        for (std::uint32_t slot = kMeshTextures; slot < kMeshTextures + 2; ++slot) {
            vis_textures.push_back(depth_entry(slot));
            vis_textures.push_back(comparison_entry(kMeshSamplerBinding + slot));
        }
        vis_textures.push_back(cube_entry(kMeshTextures + 2));
        vis_textures.push_back(sampler_entry(kMeshSamplerBinding + kMeshTextures + 2));
        WGPUBindGroupLayoutEntry vis_screen_entry = texture_entry(kMeshTextures + 3);
        vis_screen_entry.texture.viewDimension = WGPUTextureViewDimension_2DArray;
        vis_textures.push_back(vis_screen_entry);
        WGPUBindGroupLayoutEntry vis_probes_entry = texture_entry(kMeshTextures + 4);
        vis_probes_entry.texture.viewDimension = WGPUTextureViewDimension_CubeArray;
        vis_textures.push_back(vis_probes_entry);
        vis_textures.push_back(sampler_entry(kMeshSamplerBinding + kMeshTextures + 4));
        vis_textures_layout_ = layout(vis_textures);
        const std::array vis_pass_uniforms{
            uniform_entry(0, WGPUShaderStage_Fragment, sizeof(MeshSurfaceUniforms)),
            uniform_entry(1, WGPUShaderStage_Fragment, sizeof(MeshSceneUniforms)),
            uniform_entry(2, WGPUShaderStage_Fragment, sizeof(MeshShadowUniforms)),
            uniform_entry(3, WGPUShaderStage_Fragment, sizeof(detail::VisPassUniforms))};
        vis_pass_uniforms_layout_ = layout(vis_pass_uniforms);
        WGPUBindGroupLayoutEntry hzb_depth_entry = texture_entry(0);
        hzb_depth_entry.visibility = WGPUShaderStage_Compute;
        hzb_depth_entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
        hzb_depth_entry.texture.viewDimension = WGPUTextureViewDimension_2D;
        hzb_depth_entry.texture.multisampled = false;
        const std::array hzb_depth_entries{hzb_depth_entry};
        hzb_depth_layout_ = layout(hzb_depth_entries);
        const std::array hzb_output_entries{storage_entry(0, false)};
        hzb_output_layout_ = layout(hzb_output_entries);
        const std::array hzb_uniform_entries{
            uniform_entry(0, WGPUShaderStage_Compute, sizeof(detail::HzbUniforms))};
        hzb_uniforms_layout_ = layout(hzb_uniform_entries);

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
        pipeline_layouts_.at(kShadowInstancedLayout) =
            pipeline_layout({mesh_instances_layout_, shadow_instanced_vertex_layout_,
                             sprite_textures_layout_, shadow_fragment_layout_});
        pipeline_layouts_.at(kPostLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, post_textures_layout_, post_uniforms_layout_});
        yuv_pipeline_layout_ = pipeline_layout(
            {empty_layout_, empty_layout_, post_textures_layout_, yuv_uniforms_layout_});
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
        pipeline_layouts_.at(kClusterCullLayout) =
            pipeline_layout({cluster_cull_inputs_layout_, cluster_cull_outputs_layout_,
                             cluster_cull_uniforms_layout_});
        pipeline_layouts_.at(kVisWriteLayout) =
            pipeline_layout({vis_write_storage_layout_, vis_write_uniforms_layout_});
        pipeline_layouts_.at(kVisResolveLayout) =
            pipeline_layout({vis_resolve_storage_layout_, empty_layout_, vis_textures_layout_,
                             vis_pass_uniforms_layout_});
        pipeline_layouts_.at(kVisMaterialLayout) =
            pipeline_layout({vis_material_storage_layout_, empty_layout_, vis_textures_layout_,
                             vis_pass_uniforms_layout_});
        pipeline_layouts_.at(kVisMeshBlendLayout) = pipeline_layout(
            {empty_layout_, empty_layout_, vis_textures_layout_, vis_pass_uniforms_layout_});
        pipeline_layouts_.at(kHzbLayout) =
            pipeline_layout({hzb_depth_layout_, hzb_output_layout_, hzb_uniforms_layout_});
        pipeline_layouts_.at(kGraphLayout) =
            pipeline_layout({graph_inputs_layout_, skin_output_layout_, graph_uniforms_layout_});
        pipeline_layouts_.at(kGrainsLayout) =
            pipeline_layout({skin_inputs_layout_, skin_output_layout_, grains_uniforms_layout_});
        pipeline_layouts_.at(kCompositorLayout) =
            pipeline_layout({empty_layout_, empty_layout_, compositor_textures_layout_,
                             compositor_uniforms_layout_});
        for (std::size_t i = 0; i < kMaxCompositorOutputs; ++i) {
            compositor_compute_pipeline_layouts_.at(i) = pipeline_layout(
                {compositor_compute_textures_layout_, compositor_compute_output_layouts_.at(i),
                 compositor_compute_uniforms_layout_});
        }
        pipeline_layouts_.at(kCopyLayout) = pipeline_layout({copy_textures_layout_});
    }

    WGPUShaderModule create_module(std::string_view wgsl, std::string_view label = {}) {
        WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
        source.code = text_view(wgsl);
        WGPUShaderModuleDescriptor info = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        if (!label.empty()) {
            info.label = text_view(label);
        }
        info.nextInChain = &source.chain;
        return wgpuDeviceCreateShaderModule(device_, &info);
    }

    static void release_game_shader(const GameShader& shader) {
        for (WGPUShaderModule module :
             {shader.vertex, shader.fragment, shader.clustered, shader.normal, shader.motion,
              shader.motion_vertex, shader.shadow_vertex, shader.shadow, shader.compute}) {
            if (module != nullptr) {
                wgpuShaderModuleRelease(module);
            }
        }
        if (shader.compute_pipeline != nullptr) {
            wgpuComputePipelineRelease(shader.compute_pipeline);
        }
    }

    WGPUShaderModule module(std::size_t index, std::string_view wgsl) {
        WGPUShaderModule& slot = modules_.at(index);
        if (slot == nullptr) {
            slot = create_module(wgsl);
        }
        return slot;
    }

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

    std::uint32_t material_words(const ParticleProcess& process) {
        if (last_material_ && last_material_->first == process) {
            return last_material_->second;
        }
        const auto at = static_cast<std::uint32_t>(particle_words_.size());
        pack_particle_process(process, particle_words_);
        last_material_.emplace(process, at);
        return at;
    }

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

    void make_unbound_emissions() {
        for (WGPUBuffer* unbound : {&no_source_, &no_target_}) {
            if (*unbound == nullptr) {
                *unbound = create_buffer(WGPUBufferUsage_Storage, sizeof(Word));
            }
        }
    }

    Result<void> queue_particle_job(const ParticleJob& job) {
        particle_jobs_.push_back(job);
        return in_frame_ ? Result<void>{} : flush_particle_jobs();
    }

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

    void upload_particle_words() {
        if (particle_jobs_.empty()) {
            return;
        }
        if (particle_words_.empty()) {
            particle_words_.push_back({});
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

    void upload_uniforms() {
        if (uniforms_.empty()) {
            return;
        }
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
        const std::array shadow_instanced_vertex{
            buffer_entry(0, uniform_buffer_, sizeof(MeshShadowPassUniforms)),
            buffer_entry(1, uniform_buffer_, sizeof(InstanceBaseUniforms))};
        shadow_instanced_vertex_group_ =
            bind_group(shadow_instanced_vertex_layout_, shadow_instanced_vertex);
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
        const std::array cluster_cull{
            buffer_entry(0, uniform_buffer_, sizeof(detail::ClusterCullUniforms))};
        cluster_cull_uniforms_group_ = bind_group(cluster_cull_uniforms_layout_, cluster_cull);
        const std::array vis_write{
            buffer_entry(0, uniform_buffer_, sizeof(MeshCameraUniforms)),
            buffer_entry(1, uniform_buffer_, sizeof(MeshInstanceUniforms)),
            buffer_entry(2, uniform_buffer_, sizeof(detail::VisWriteUniforms))};
        vis_write_uniforms_group_ = bind_group(vis_write_uniforms_layout_, vis_write);
        const std::array vis_pass{
            buffer_entry(0, uniform_buffer_, sizeof(MeshSurfaceUniforms)),
            buffer_entry(1, uniform_buffer_, sizeof(MeshSceneUniforms)),
            buffer_entry(2, uniform_buffer_, sizeof(MeshShadowUniforms)),
            buffer_entry(3, uniform_buffer_, sizeof(detail::VisPassUniforms))};
        vis_pass_uniforms_group_ = bind_group(vis_pass_uniforms_layout_, vis_pass);
        const std::array hzb_uniform{buffer_entry(0, uniform_buffer_, sizeof(detail::HzbUniforms))};
        hzb_uniforms_group_ = bind_group(hzb_uniforms_layout_, hzb_uniform);
        const std::array graph{buffer_entry(0, uniform_buffer_, sizeof(detail::GraphUniforms))};
        graph_uniforms_group_ = bind_group(graph_uniforms_layout_, graph);
        const std::array grains{buffer_entry(0, uniform_buffer_, sizeof(detail::GrainsUniforms))};
        grains_uniforms_group_ = bind_group(grains_uniforms_layout_, grains);
        const std::array compositor{buffer_entry(0, uniform_buffer_, sizeof(CompositorUniforms))};
        compositor_uniforms_group_ = bind_group(compositor_uniforms_layout_, compositor);
        compositor_compute_uniforms_group_ =
            bind_group(compositor_compute_uniforms_layout_, compositor);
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
                                     &shadow_instanced_vertex_group_,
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
                                     &cluster_cull_uniforms_group_,
                                     &vis_write_uniforms_group_,
                                     &vis_pass_uniforms_group_,
                                     &hzb_uniforms_group_,
                                     &graph_uniforms_group_,
                                     &grains_uniforms_group_,
                                     &compositor_uniforms_group_,
                                     &compositor_compute_uniforms_group_}) {
            if (*group != nullptr) {
                wgpuBindGroupRelease(*group);
                *group = nullptr;
            }
        }
    }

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
            invalidate_buffer_bind_groups(buffer);
            destroy_raw_buffer(buffer);
        }
        pending_buffers_.clear();
    }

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

    void prepare_shadows(const Scene3D& scene) {
        if (shadow_plan_) {
            return;
        }
        if (shadow_sampler_ == nullptr) {
            WGPUSamplerDescriptor info = WGPU_SAMPLER_DESCRIPTOR_INIT;
            info.minFilter = WGPUFilterMode_Linear;
            info.magFilter = WGPUFilterMode_Linear;
            info.mipmapFilter = WGPUMipmapFilterMode_Nearest;
            info.addressModeU = WGPUAddressMode_ClampToEdge;
            info.addressModeV = WGPUAddressMode_ClampToEdge;
            info.addressModeW = WGPUAddressMode_ClampToEdge;
            info.compare = WGPUCompareFunction_GreaterEqual;
            shadow_sampler_ = wgpuDeviceCreateSampler(device_, &info);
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

    CubeTexture make_cube(std::uint32_t size, std::uint32_t levels,
                          WGPUTextureFormat format = kRadianceFormat, std::uint32_t cubes = 0,
                          bool copy_dst = false) {
        const std::uint32_t layers = kCubeFaces * std::max(cubes, 1U);
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding |
                     (copy_dst ? WGPUTextureUsage_CopyDst : WGPUTextureUsage_None);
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

    WGPURenderPipeline radiance_pipeline(std::size_t index) {
        WGPURenderPipeline& made = radiance_pipelines_.at(index);
        if (made == nullptr) {
            made = cube_pipeline(index == 0, kRadianceFormat);
        }
        return made;
    }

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
    }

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
        no_radiance_ = make_cube(1, 1);
        no_probes_ = make_cube(1, 1, kHdrFormat, 1);
        no_screen_ = make_screen(1, 1, kScreenLayers);
    }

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

    void prepare_screen(std::uint32_t width, std::uint32_t height, std::uint32_t count) {
        if (screen_.texture != nullptr && screen_.width == width && screen_.height == height &&
            screen_.count == count) {
            return;
        }
        destroy_screen(screen_);
        screen_ = make_screen(width, height, count);
    }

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
            probe_raw_ = make_cube(size, probe_levels(size), kHdrFormat, 0, true);
            probe_raw_size_ = size;
        }
        start_frame(captured, nullptr, size, size, true);
        frame_format_ = kTextureFormat;
        return true;
    }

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
        radiance_.key = radiance_key(scene);
    }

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

    WGPURenderPipeline shadow_instanced_pipeline(CullMode cull) {
        WGPURenderPipeline& made = shadow_instanced_pipelines_.at(static_cast<std::size_t>(cull));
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
        info.layout = pipeline_layouts_.at(kShadowInstancedLayout);
        info.vertex.module =
            module(kShadowInstancedVertexModule, shaders::kShadowInstancedVertexWgsl);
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

    void encode_shadows(WGPUCommandEncoder encoder, const MeshUniforms& at) {
        const ShadowPlan& plan = *shadow_plan_;
        const bool gpu_shadows = cull_pipeline_ != nullptr && mesh_instances_group_ != nullptr &&
                                 cull_outputs_.buffer != nullptr && !at.shadow_ranges.empty();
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
            bool instances_bound = false;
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
                bool used_gpu = false;
                if (gpu_shadows && p < at.shadow_ranges.size()) {
                    const ShadowRunRange& range = at.shadow_ranges[p];
                    bool pipelines_ready = true;
                    for (std::uint32_t k = 0; k < range.count; ++k) {
                        const std::size_t i = at.order[at.runs[range.first + k].first];
                        if (shadow_instanced_pipeline(shadow_cull(pass, mesh_draws_[i])) ==
                            nullptr) {
                            pipelines_ready = false;
                            break;
                        }
                    }
                    if (pipelines_ready) {
                        used_gpu = true;
                        for (std::uint32_t k = 0; k < range.count; ++k) {
                            const std::uint32_t r = range.first + k;
                            const CullRun& run = at.runs[r];
                            const std::size_t i = at.order[run.first];
                            const MeshDraw& draw = mesh_draws_[i];
                            const MeshBatch& batch = mesh_batches_[i];
                            WGPURenderPipeline pipeline =
                                shadow_instanced_pipeline(shadow_cull(pass, draw));
                            if (pipeline != bound) {
                                wgpuRenderPassEncoderSetPipeline(render, pipeline);
                                bound = pipeline;
                            }
                            if (!instances_bound) {
                                wgpuRenderPassEncoderSetBindGroup(render, 0, mesh_instances_group_,
                                                                  0, nullptr);
                                instances_bound = true;
                            }
                            wgpuRenderPassEncoderSetBindGroup(
                                render, 2, albedo_group(batch.bindings[0]), 0, nullptr);
                            const std::array<std::uint32_t, 1> fragment_offsets{at.draws[i].second};
                            wgpuRenderPassEncoderSetBindGroup(render, 3, shadow_fragment_group_, 1,
                                                              fragment_offsets.data());
                            wgpuRenderPassEncoderSetVertexBuffer(render, 0, batch.vertices, 0,
                                                                 WGPU_WHOLE_SIZE);
                            wgpuRenderPassEncoderSetIndexBuffer(
                                render, batch.indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
                            for (std::uint32_t l = 0; l < run.lod_count; ++l) {
                                const std::array<std::uint32_t, 2> vertex_offsets{
                                    at.passes[p], at.bases[run.arg_offset + l]};
                                wgpuRenderPassEncoderSetBindGroup(render, 1,
                                                                  shadow_instanced_vertex_group_, 2,
                                                                  vertex_offsets.data());
                                wgpuRenderPassEncoderDrawIndexedIndirect(
                                    render, cull_outputs_.buffer,
                                    (std::uint64_t{run.arg_offset} + l) * kCullArgsWords *
                                        sizeof(std::uint32_t));
                            }
                        }
                    }
                }
                const auto draw_direct = [&](std::size_t i) {
                    const MeshDraw& draw = mesh_draws_[i];
                    const MeshBatch& batch = mesh_batches_[i];
                    if (!shadow_pass_draws(pass, draw, batch.bounds)) {
                        return;
                    }
                    const bool clustered_draw = batch.cluster_job != kNoClusterJob;
                    if (clustered_draw && !cluster_cull_ready_) {
                        return;
                    }
                    instances_bound = false;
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
                    const std::size_t shadow_job = clustered_draw && cluster_shadow_cull_ready_ &&
                                                           p < cluster_shadow_assignments_.size() &&
                                                           i < cluster_shadow_assignments_[p].size()
                                                       ? cluster_shadow_assignments_[p][i]
                                                       : kNoClusterJob;
                    const bool use_shadow_cut = shadow_job != kNoClusterJob;
                    WGPUBuffer index_buffer = batch.indices;
                    if (clustered_draw) {
                        index_buffer = use_shadow_cut ? cluster_shadow_indices_.buffer
                                                      : cluster_indices_.buffer;
                    }
                    wgpuRenderPassEncoderSetIndexBuffer(render, index_buffer,
                                                        WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
                    if (clustered_draw) {
                        wgpuRenderPassEncoderDrawIndexedIndirect(
                            render,
                            use_shadow_cut ? cluster_shadow_scratch_.buffer
                                           : cluster_scratch_.buffer,
                            use_shadow_cut ? cluster_shadow_jobs_[shadow_job].cut_args_byte_offset
                                           : cluster_jobs_[batch.cluster_job].cut_args_byte_offset);
                    } else {
                        wgpuRenderPassEncoderDrawIndexed(render, batch.range.count, 1,
                                                         batch.range.first, 0, 0);
                    }
                };
                if (used_gpu) {
                    if (p < at.shadow_direct.size()) {
                        for (const std::size_t i : at.shadow_direct[p]) {
                            draw_direct(i);
                        }
                    }
                } else {
                    for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                        draw_direct(i);
                    }
                }
            }
            wgpuRenderPassEncoderEnd(render);
            wgpuRenderPassEncoderRelease(render);
        }
    }

    static WGPUCompareFunction wgpu_depth_compare(DepthCompare compare) {
        switch (compare) {
        case DepthCompare::Never:
            return WGPUCompareFunction_Never;
        case DepthCompare::Less:
            return WGPUCompareFunction_Less;
        case DepthCompare::LessEqual:
            return WGPUCompareFunction_LessEqual;
        case DepthCompare::Equal:
            return WGPUCompareFunction_Equal;
        case DepthCompare::GreaterEqual:
            return WGPUCompareFunction_GreaterEqual;
        case DepthCompare::Greater:
            return WGPUCompareFunction_Greater;
        case DepthCompare::NotEqual:
            return WGPUCompareFunction_NotEqual;
        case DepthCompare::Always:
            return WGPUCompareFunction_Always;
        }
        return WGPUCompareFunction_Greater;
    }

    Result<WGPURenderPipeline>
    mesh_pipeline_for(WGPUTextureFormat format, const Material3D& material, bool clustered,
                      bool depth_test = true, std::optional<bool> depth_write = std::nullopt,
                      DepthCompare depth_compare = DepthCompare::Less, bool has_depth = true) {
        const bool blended = material.transparency == Transparency::Alpha;
        const BlendMode blend = blended ? material.blend : BlendMode::Mix;
        const bool write_depth = has_depth && (depth_write.has_value() ? *depth_write : !blended);
        const bool test_depth = has_depth && depth_test;
        const DepthCompare effective_compare =
            test_depth ? detail::reverse_z_depth_compare(depth_compare) : DepthCompare::Always;
        for (const MeshPipeline& made : mesh_pipelines_) {
            if (made.format == format && made.cull == material.cull && made.blended == blended &&
                made.blend == blend && made.clustered == clustered &&
                made.game == material.shader && made.pass == MeshPass::Color &&
                made.depth_test == test_depth && made.depth_write == write_depth &&
                made.depth_compare == effective_compare && made.has_depth == has_depth) {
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
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = write_depth ? WGPUOptionalBool_True : WGPUOptionalBool_False;
        depth.depthCompare = wgpu_depth_compare(effective_compare);

        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(
            clustered ? (game ? kMeshClusteredGameLayout : kMeshClusteredLayout)
                      : (game ? kMeshGameLayout : kMeshLayout));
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
        info.primitive.frontFace = WGPUFrontFace_CW;
        info.primitive.cullMode = gpu_cull(material.cull);
        info.depthStencil = has_depth ? &depth : nullptr;
        info.fragment = &fragment;
#ifdef SLASH_RENDER_TEST_HOOKS
        if (GpuGraphProbe* probe = active_graph_probe();
            probe != nullptr && probe->reject(GpuGraphProbe::Failure::MeshPipeline)) {
            return make_error(ErrorCode::PlatformFailure, "rejected mesh pipeline");
        }
#endif
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        if (pipeline == nullptr) {
            return make_error(ErrorCode::PlatformFailure, "creating the 3D pipeline failed");
        }
        mesh_pipelines_.push_back({.format = format,
                                   .cull = material.cull,
                                   .blended = blended,
                                   .blend = blend,
                                   .clustered = clustered,
                                   .game = material.shader,
                                   .depth_test = test_depth,
                                   .depth_write = write_depth,
                                   .depth_compare = effective_compare,
                                   .has_depth = has_depth,
                                   .pipeline = pipeline});
        return pipeline;
    }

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

    MeshUniforms add_mesh_uniforms(const Fsr2Frames* fsr2, const TaaHistory* taa,
                                   const std::array<float, 2>& jitter) {
        MeshUniforms at;
        sdfgi_work_.reset();
        if (mesh_draws_.empty()) {
            return at;
        }
        const Scene3D& scene = *frame_.scene;
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        MeshCameraUniforms camera = mesh_camera_uniforms(scene);
        if (taa != nullptr) {
            camera = taa_camera_uniforms(scene, jitter,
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
        const Mat4 drawn_view_projection = camera.view_projection;
        camera.view_projection = transposed(camera.view_projection);
        camera.previous_view_projection = transposed(camera.previous_view_projection);
        at.camera_uniforms = camera;
        at.camera = uniforms_.add(camera);
        at.drawn_view_projection = drawn_view_projection;
        const auto lights = std::make_unique<MeshSceneUniforms>(mesh_scene_uniforms(scene));
        FogFrames* fog = scene.method == RenderMethod::ForwardPlus && uses_volumetric_fog(scene)
                             ? find_fog_frames(frame_.target)
                             : nullptr;
        const bool any_cluster_hzb_eligible = std::ranges::any_of(
            cluster_jobs_, [](const ClusterCullJob& job) { return job.hzb_eligible; });
        bool any_ordinary_hzb_eligible = false;
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            if (detail::ordinary_hzb_eligible(scene, mesh_draws_[i],
                                              mesh_batches_[i].cluster_job != kNoClusterJob)) {
                any_ordinary_hzb_eligible = true;
                break;
            }
        }
        prepare_hzb(at, any_cluster_hzb_eligible, any_ordinary_hzb_eligible);
        auto instances_grew =
            prepare_cull(at, view_projection, drawn_view_projection, any_ordinary_hzb_eligible);
        if (!instances_grew) {
            cluster_cull_error_ = instances_grew.error();
            return at;
        }
        prepare_cluster_cull(at, drawn_view_projection);
        if (cluster_cull_error_.has_value()) {
            return at;
        }
        at.any_hzb_pass2 = at.any_cluster_hzb_pass2 || at.ordinary_hzb_pass2;
        if (scene.method == RenderMethod::ForwardPlus) {
            if (no_fog_ == nullptr) {
                no_fog_ = create_buffer(WGPUBufferUsage_Storage, sizeof(Float4));
            }
            upload_clusters(fog != nullptr ? fog->fog : no_fog_, instances_grew.value());
            set_cluster_uniforms(*lights, clusters_, &decal_atlas_.atlas(), scene.decals.filter);
        }
        if (fog != nullptr) {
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
        {
            MeshSceneUniforms no_screen_lights = *lights;
            no_screen_lights.ssao[0] = 0.0F;
            no_screen_lights.ssao[3] = 0.0F;
            no_screen_lights.screen[2] = 0.0F;
            no_screen_lights.screen[3] = 0.0F;
            no_screen_lights.voxel_gi[2] = 0.0F;
            at.scene_no_screen = uniforms_.add(no_screen_lights);
            if (scene.method == RenderMethod::ForwardPlus) {
                for (MeshPassPlan& pass_plan : at.mesh_pass_plans) {
                    if (pass_plan.draws.empty() || (pass_plan.target_width == scene_width_ &&
                                                    pass_plan.target_height == scene_height_)) {
                        continue;
                    }
                    for (const TargetClusters& target : mesh_pass_clusters_) {
                        if (target.width == pass_plan.target_width &&
                            target.height == pass_plan.target_height) {
                            MeshSceneUniforms target_lights = no_screen_lights;
                            set_cluster_uniforms(target_lights, target.clusters,
                                                 &decal_atlas_.atlas(), scene.decals.filter);
                            pass_plan.scene_at = uniforms_.add(target_lights);
                            pass_plan.cluster_group = target.group;
                            break;
                        }
                    }
                }
            }
        }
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
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            const MeshDraw& draw = mesh_draws_[i];
            MeshInstanceUniforms instance =
                mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
            instance.model = transposed(instance.model);
            instance.normal_model = transposed(instance.normal_model);
            instance.previous_model = transposed(instance.previous_model);
            at.draws.emplace_back(uniforms_.add(instance), uniforms_.add(surface_uniforms_for(i)));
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
        if (!plan.passes.empty() && !cluster_jobs_.empty()) {
            prepare_cluster_shadow_cull(at, plan, scene);
        }
        return at;
    }

    void upload_clusters(WGPUBuffer fog, bool instances_grew) {
        decal_atlas_.update(*frame_.scene);
        const DecalAtlas& atlas = decal_atlas_.atlas();
        clusters_ = build_clusters(*frame_.scene, scene_width_, scene_height_, &atlas);
        if (clusters_.lights.empty()) {
            clusters_.lights.emplace_back();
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
        const std::array<WGPUBuffer, 8> current_buffers{
            cluster_lights_.buffer,  cluster_cells_.buffer,      probe_buffer_.buffer,
            decal_buffer_.buffer,    decal_atlas_buffer_.buffer, fog,
            scene_instances_.buffer, cull_outputs_.buffer};
        if (cluster_group_ == nullptr || lights_grew || cells_grew || probes_grew || decals_grew ||
            atlas_grew || instances_grew || cluster_group_buffers_ != current_buffers) {
            release_cluster_group();
            std::array<WGPUBindGroupEntry, 8> entries{};
            const std::array<const StorageBuffer*, 7> buffers{
                &cluster_lights_,     &cluster_cells_, &probe_buffer_,   &decal_buffer_,
                &decal_atlas_buffer_, nullptr,         &scene_instances_};
            for (std::uint32_t binding = 0; binding < buffers.size(); ++binding) {
                if (const StorageBuffer* storage = buffers.at(binding); storage != nullptr) {
                    entries.at(binding) = buffer_entry(binding, storage->buffer, storage->capacity);
                }
            }
            entries[5] = buffer_entry(5, fog);
            entries[7] = buffer_entry(7, cull_outputs_.buffer, cull_outputs_.capacity);
            cluster_group_ = bind_group(mesh_clusters_layout_, entries);
            cluster_group_buffers_ = current_buffers;
        }
        std::size_t used_targets = 0;
        if (detail::uses_effects(*frame_.scene) && !frame_.scene->mesh_passes.empty()) {
            for (const MeshPass3D& mp : frame_.scene->mesh_passes) {
                if (mp.output < 0) {
                    continue;
                }
                const CompositorTextureDesc& desc =
                    frame_.scene->effect_textures.at(static_cast<std::size_t>(mp.output));
                const auto size = detail::compositor_texture_size(desc, scene_width_, scene_height_,
                                                                  frame_width_, frame_height_);
                if (size[0] == scene_width_ && size[1] == scene_height_) {
                    continue;
                }
                bool seen = false;
                for (std::size_t k = 0; k < used_targets; ++k) {
                    if (mesh_pass_clusters_[k].width == size[0] &&
                        mesh_pass_clusters_[k].height == size[1]) {
                        seen = true;
                        break;
                    }
                }
                if (seen) {
                    continue;
                }
                if (used_targets == mesh_pass_clusters_.size()) {
                    mesh_pass_clusters_.emplace_back();
                }
                TargetClusters& target = mesh_pass_clusters_[used_targets++];
                target.width = size[0];
                target.height = size[1];
                target.clusters = build_clusters(*frame_.scene, size[0], size[1], &atlas);
                const bool target_cells_grew =
                    upload_storage(target.cells, std::as_bytes(std::span(target.clusters.cells)));
                const std::array<WGPUBuffer, 8> target_buffers{
                    cluster_lights_.buffer,  target.cells.buffer,        probe_buffer_.buffer,
                    decal_buffer_.buffer,    decal_atlas_buffer_.buffer, fog,
                    scene_instances_.buffer, cull_outputs_.buffer};
                if (target.group == nullptr || lights_grew || target_cells_grew || probes_grew ||
                    decals_grew || atlas_grew || instances_grew ||
                    target.buffers != target_buffers) {
                    if (target.group != nullptr) {
                        wgpuBindGroupRelease(target.group);
                        target.group = nullptr;
                    }
                    std::array<WGPUBindGroupEntry, 8> entries{};
                    const std::array<const StorageBuffer*, 7> buffers{
                        &cluster_lights_,     &target.cells, &probe_buffer_,   &decal_buffer_,
                        &decal_atlas_buffer_, nullptr,       &scene_instances_};
                    for (std::uint32_t binding = 0; binding < buffers.size(); ++binding) {
                        if (const StorageBuffer* storage = buffers.at(binding);
                            storage != nullptr) {
                            entries.at(binding) =
                                buffer_entry(binding, storage->buffer, storage->capacity);
                        }
                    }
                    entries[5] = buffer_entry(5, fog);
                    entries[7] = buffer_entry(7, cull_outputs_.buffer, cull_outputs_.capacity);
                    target.group = bind_group(mesh_clusters_layout_, entries);
                    target.buffers = target_buffers;
                }
            }
        }
        for (std::size_t k = used_targets; k < mesh_pass_clusters_.size(); ++k) {
            mesh_pass_clusters_[k].width = 0;
            mesh_pass_clusters_[k].height = 0;
        }
    }

    void release_mesh_instances_group() {
        if (mesh_instances_group_ != nullptr) {
            wgpuBindGroupRelease(mesh_instances_group_);
            mesh_instances_group_ = nullptr;
        }
        mesh_instances_group_instances_ = nullptr;
        mesh_instances_group_cull_ = nullptr;
    }

    void release_cluster_group() {
        if (cluster_group_ != nullptr) {
            wgpuBindGroupRelease(cluster_group_);
            cluster_group_ = nullptr;
        }
        cluster_group_buffers_.fill(nullptr);
    }

    void invalidate_buffer_bind_groups(WGPUBuffer buffer) {
        if (buffer == nullptr) {
            return;
        }
        if (mesh_instances_group_ != nullptr &&
            (mesh_instances_group_instances_ == buffer || mesh_instances_group_cull_ == buffer)) {
            release_mesh_instances_group();
        }
        if (cluster_group_ != nullptr &&
            std::ranges::find(cluster_group_buffers_, buffer) != cluster_group_buffers_.end()) {
            release_cluster_group();
        }
        for (TargetClusters& target : mesh_pass_clusters_) {
            if (target.group != nullptr &&
                std::ranges::find(target.buffers, buffer) != target.buffers.end()) {
                wgpuBindGroupRelease(target.group);
                target.group = nullptr;
                target.buffers.fill(nullptr);
            }
        }
    }

    bool upload_storage(StorageBuffer& storage, std::span<const std::byte> bytes) {
        const std::uint64_t size = bytes.size();
        const bool grows = size > storage.capacity;
        if (grows) {
            invalidate_buffer_bind_groups(storage.buffer);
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

    void add_hzb_retest(FrameBindings& fb, const MeshUniforms& at, HzbHistory& history,
                        detail::GraphResource depth_res) {
        std::vector<detail::GraphResource> reads{depth_res};
        std::vector<detail::GraphResource> writes{fb.hzb_current};
        if (at.any_cluster_hzb_pass2) {
            reads.push_back(fb.cluster_geometry);
            reads.push_back(fb.cluster_args);
            writes.push_back(fb.cluster_args);
        }
        if (at.ordinary_hzb_pass2) {
            reads.push_back(fb.mesh_args);
            writes.push_back(fb.mesh_args);
        }
        fb.graph.add_pass({.name = "hzb_retest",
                           .kind = detail::GraphPassKind::Compute,
                           .reads = std::move(reads),
                           .writes = std::move(writes)},
                          [this, &fb, &at, &history, depth_res](const detail::GraphContext&) {
                              fb.end_compute_pass();
                              encode_hzb(fb.encoder, at, history, fb.view(depth_res));
                              if (at.any_cluster_hzb_pass2) {
                                  encode_cluster_cull_pass2(fb.encoder, at, history);
                              }
                              if (at.ordinary_hzb_pass2) {
                                  encode_mesh_cull_pass2(fb.encoder, at, history);
                              }
                          });
    }

    void add_hzb_commit(FrameBindings& fb, const MeshUniforms& at, HzbHistory& history,
                        detail::GraphResource depth_res) {
        const Mat4 drawn_vp = at.drawn_view_projection;
        const std::uint64_t origin_revision = frame_.scene->hzb_origin_revision;
        fb.graph.add_pass({.name = "hzb_commit",
                           .kind = detail::GraphPassKind::Compute,
                           .reads = {depth_res},
                           .writes = {fb.hzb_current}},
                          [this, &fb, &at, &history, depth_res, drawn_vp,
                           origin_revision](const detail::GraphContext&) {
                              fb.end_compute_pass();
                              encode_hzb(fb.encoder, at, history, fb.view(depth_res));
                              if (hzb_pipeline_ != nullptr && fb.view(depth_res) != nullptr &&
                                  history.buffers.at(1 - history.last).buffer != nullptr) {
                                  history.last = 1 - history.last;
                                  history.prev_jittered_vp = drawn_vp;
                                  history.origin_revision = origin_revision;
                                  history.primed = true;
                              }
                          });
    }

    void add_mesh_inputs(FrameBindings& fb, const Scene3D& scene, const MeshUniforms& at,
                         const RadianceOffsets& radiance_offsets) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        if (at.hzb != nullptr && at.hzb_active) {
            fb.hzb_current = fb.import("hzb_current", {});
        }
        if (!at.runs.empty()) {
            fb.mesh_args = fb.import("mesh_args", {});
            fb.mesh_inputs.push_back(fb.mesh_args);
        }
        if (!cluster_jobs_.empty()) {
            fb.cluster_geometry = fb.import("cluster_geometry", {});
            std::vector<GraphResource> reads{fb.cluster_geometry};
            if (at.any_cluster_hzb_pass2) {
                reads.push_back(fb.import("hzb_previous", {}));
            }
            fb.cluster_args = fb.import("cluster_args", {});
            fb.mesh_inputs.push_back(fb.cluster_args);
            fb.graph.add_pass({.name = "cluster_cull",
                               .kind = cluster_cull_pipeline_ != nullptr ? GraphPassKind::Compute
                                                                         : GraphPassKind::Copy,
                               .reads = std::move(reads),
                               .writes = {fb.cluster_args, fb.import("cluster_feedback", {})}},
                              [this, &fb, &at](const detail::GraphContext&) {
                                  fb.end_compute_pass();
                                  encode_cluster_cull(fb.encoder, at);
                              });
            if (!cluster_shadow_jobs_.empty() && cluster_shadow_cull_ready_) {
                fb.cluster_shadow_args = fb.import("cluster_shadow_args", {});
                fb.graph.add_pass(
                    {.name = "cluster_shadow_cull",
                     .kind = cluster_cull_pipeline_ != nullptr ? GraphPassKind::Compute
                                                               : GraphPassKind::Copy,
                     .reads = {fb.cluster_geometry},
                     .writes = {fb.cluster_shadow_args, fb.import("cluster_feedback", {})}},
                    [this, &fb, &at](const detail::GraphContext&) {
                        fb.end_compute_pass();
                        encode_cluster_shadow_cull(fb.encoder, at);
                    });
            }
        }
        if (!mesh_draws_.empty()) {
            fb.mesh_draws = fb.import("mesh_draws", {});
            fb.mesh_inputs.push_back(fb.mesh_draws);
        }
        if (radiance_used(scene) || radiance_draws_) {
            const GraphResource filtered =
                fb.import("radiance", {.texture = radiance_.filtered.texture,
                                       .view = radiance_.filtered.view,
                                       .filter = Filter::Linear});
            fb.radiance = filtered;
            if (radiance_draws_) {
                const GraphResource raw =
                    fb.import("radiance_raw", {.texture = radiance_.raw.texture,
                                               .view = radiance_.raw.view,
                                               .filter = Filter::Linear});
                const GraphResource source = fb.import("radiance_source", {});
                fb.graph.add_pass(
                    {.name = "radiance",
                     .kind = GraphPassKind::Render,
                     .reads = {source, raw, filtered},
                     .writes = {raw, filtered}},
                    [this, &fb, &scene, radiance_offsets](const detail::GraphContext&) {
                        encode_radiance(fb.encoder, scene, radiance_offsets);
                    });
            }
            fb.mesh_inputs.push_back(filtered);
        }
    }

    void add_shadow_pass(FrameBindings& fb, const MeshUniforms& at, const ShadowPlan* plan) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        if (plan != nullptr && !plan->passes.empty()) {
            std::vector<GraphResource> atlases;
            if (plan->directional_size != 0) {
                atlases.push_back(fb.import("directional_shadows", shadow_atlases_[0].gpu));
            }
            if (plan->positional_size != 0) {
                atlases.push_back(fb.import("positional_shadows", shadow_atlases_[1].gpu));
            }
            auto reads = fb.mesh_inputs;
            if (fb.cluster_shadow_args != kNoResource) {
                reads.push_back(fb.cluster_shadow_args);
            }
            fb.graph.add_pass(
                {.name = "shadows",
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = atlases},
                [this, &fb, &at](const detail::GraphContext&) { encode_shadows(fb.encoder, at); });
            fb.mesh_inputs.insert(fb.mesh_inputs.end(), atlases.begin(), atlases.end());
        }
    }

    void add_fog_pass(FrameBindings& fb, const MeshUniforms& at) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        if (at.fog_frames != nullptr) {
            const GraphResource history = fb.import("fog_history", {});
            auto reads = fb.mesh_inputs;
            reads.push_back(history);
            fb.graph.add_pass({.name = "volumetric_fog",
                               .kind = GraphPassKind::Compute,
                               .reads = std::move(reads),
                               .writes = {history}},
                              [this, &fb, &at](const detail::GraphContext&) {
                                  fb.end_compute_pass();
                                  encode_volumetric_fog(fb.encoder, at);
                              });
            fb.fog = history;
            fb.mesh_inputs.push_back(history);
        }
    }

    Result<void>
    build_mesh_passes(FrameBindings* fb, const Scene3D& scene, MeshUniforms& at,
                      const RadianceOffsets& radiance_offsets, const ShadowPlan* plan,
                      Fsr2Frames* fsr2, TaaHistory* taa, const std::array<float, 2>& jitter,
                      detail::GraphResource scene_world_res,
                      detail::GraphResource upscale_world_res, detail::GraphResource depth_res,
                      detail::GraphResource screen_res, detail::GraphResource& out_motion_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const bool forward = scene.method == RenderMethod::ForwardPlus;
        const bool clustered = plan != nullptr && forward;
        const bool sky = sky_draws(scene);
        const bool ssao = plan != nullptr && uses_ssao(scene);
        const bool ssr = plan != nullptr && uses_ssr(scene);
        const bool effects = !scene.capture && detail::uses_effects(scene);
        const bool effect_normals =
            effects && plan != nullptr && detail::effects_need_normals(scene);
        const bool sdfgi = plan != nullptr && sdfgi_work_.has_value();
        GenerationFrames* generation = plan != nullptr ? generation_frames_drawn() : nullptr;
        MotionBlurFrames* blur = plan != nullptr ? motion_blur_frames_drawn() : nullptr;
        const bool motion = plan != nullptr && (taa != nullptr || fsr2 != nullptr ||
                                                generation != nullptr || blur != nullptr);
        const bool has_prepass = ssao || ssr || motion || sdfgi || effect_normals;

        std::optional<std::uint32_t> sky_uniforms_at;
        if (sky) {
            SkyUniforms uniforms = sky_uniforms(scene, scene_width_, scene_height_, jitter);
            uniforms.orientation = transposed(uniforms.orientation);
            sky_uniforms_at = uniforms_.add(uniforms);
        }
        std::optional<std::array<std::uint32_t, 2>> subsurface_at;
        if (clustered && uses_subsurface(scene)) {
            for (std::size_t i = 0; i < mesh_batches_.size(); ++i) {
                if (mesh_batches_[i].subsurface_pipeline != nullptr &&
                    (mesh_draws_[i].layers & scene.camera_layer_mask) != 0 &&
                    mesh_draws_[i].shadows != ShadowCasting::ShadowsOnly) {
                    subsurface_at = std::array<std::uint32_t, 2>{
                        uniforms_.add(
                            subsurface_uniforms(scene, scene_width_, scene_height_, false)),
                        uniforms_.add(
                            subsurface_uniforms(scene, scene_width_, scene_height_, true))};
                    break;
                }
            }
        }
        const bool subsurface = subsurface_at.has_value();
        const bool blending = plan != nullptr && at.mesh_blend.has_value();

        if (clustered) {
            prepare_vis_pass(at, scene, has_prepass, motion);
        }
        add_mesh_inputs(*fb, scene, at, radiance_offsets);
        const bool has_vis = !at.vis_draws.empty();
        if (has_vis) {
            fb->visibility = fb->import("visibility", vis_buffer_);
        }
        const auto add_vis_write = [&](GraphResource depth) {
            if (!has_vis) {
                return;
            }
            fb->graph.add_pass({.name = "visibility_write",
                                .kind = GraphPassKind::Render,
                                .reads = {depth, fb->cluster_args, fb->cluster_geometry},
                                .writes = {depth, fb->visibility}},
                               [this, fb, &at, depth](const detail::GraphContext&) {
                                   encode_vis_write(fb->encoder, at, fb->view(depth));
                               });
        };

        const PostSize render_size{.width = scene_width_, .height = scene_height_};
        GraphResource prepass_depth_res = kNoResource;
        GraphResource prepass_normals_res = kNoResource;
        GraphResource motion_res = kNoResource;
        GraphResource fsr_velocity_res = kNoResource;
        if (fsr2 != nullptr) {
            fsr_velocity_res =
                fb->transient("fsr_velocity", color_shape(kVelocityFormat, render_size,
                                                          wgpu_format_bytes(kVelocityFormat)));
        }
        for (const PipelineStage stage : scene.pipeline_order.stages) {
            if (stage == PipelineStage::Shadows) {
                add_shadow_pass(*fb, at, plan);
            } else if (stage == PipelineStage::VolumetricFog) {
                add_fog_pass(*fb, at);
            }
            if (!has_prepass) {
                continue;
            }
            if (stage == PipelineStage::Prepass) {
                prepass_normals_res =
                    fb->transient("prepass_normals", color_shape(kNormalFormat, render_size, 4),
                                  &active_targets_.prepass_normals);
                prepass_depth_res =
                    fb->transient("prepass_depth", depth_shape(kDepthFormat, render_size),
                                  &active_targets_.prepass_depth);
                std::vector<GraphResource> prepass_writes{prepass_normals_res, prepass_depth_res};
                if (motion) {
                    if (taa != nullptr) {
                        motion_res = fb->import("taa_velocity", taa->velocity.at(1 - taa->last));
                    } else if (fsr2 != nullptr) {
                        motion_res = fsr_velocity_res;
                    } else if (generation != nullptr) {
                        motion_res = fb->import("gen_velocity", generation->velocity);
                    } else {
                        motion_res = fb->import("blur_velocity", blur->velocity);
                    }
                    prepass_writes.push_back(motion_res);
                    if (uses_motion_blur(scene)) {
                        out_motion_res = motion_res;
                    }
                }
                const bool is_fsr2_motion = motion && taa == nullptr && fsr2 != nullptr;
                const auto draw_prepass = [this, fb, &at, prepass_normals_res, prepass_depth_res,
                                           motion_res, motion,
                                           is_fsr2_motion](const detail::GraphContext&) {
                    encode_prepass(fb->encoder, at, fb->view(prepass_normals_res),
                                   fb->view(prepass_depth_res),
                                   motion ? fb->view(motion_res) : nullptr, is_fsr2_motion);
                };
                fb->graph.add_pass({.name = "prepass",
                                    .kind = GraphPassKind::Render,
                                    .reads = fb->mesh_inputs,
                                    .writes = prepass_writes},
                                   draw_prepass);
                add_vis_write(prepass_depth_res);
                if (fb->hzb_current != kNoResource) {
                    if (at.any_hzb_pass2) {
                        add_hzb_retest(*fb, at, *at.hzb, prepass_depth_res);
                        fb->graph.add_pass({.name = "prepass_replay",
                                            .kind = GraphPassKind::Render,
                                            .reads = fb->mesh_inputs,
                                            .writes = std::move(prepass_writes)},
                                           draw_prepass);
                        add_vis_write(prepass_depth_res);
                    }
                    add_hzb_commit(*fb, at, *at.hzb, prepass_depth_res);
                }
                if (has_vis) {
                    std::vector<GraphResource> targets{prepass_normals_res};
                    if (motion) {
                        targets.push_back(motion_res);
                    }
                    auto reads = fb->mesh_inputs;
                    reads.push_back(fb->visibility);
                    reads.push_back(fb->cluster_geometry);
                    reads.insert(reads.end(), targets.begin(), targets.end());
                    fb->graph.add_pass({.name = "visibility_resolve",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(reads),
                                        .writes = std::move(targets)},
                                       [this, fb, &at, prepass_normals_res, motion,
                                        motion_res](const detail::GraphContext&) {
                                           encode_vis_resolve(
                                               fb->encoder, at, fb->view(prepass_normals_res),
                                               motion ? fb->view(motion_res) : nullptr);
                                       });
                }
                if (generation != nullptr) {
                    const Mat4 view_projection = multiply(scene.projection, scene.camera);
                    Mat4 previous = view_projection;
                    if (taa != nullptr) {
                        previous = taa->primed ? taa->view_projection : view_projection;
                    } else if (fsr2 != nullptr) {
                        previous =
                            fsr2->clock.frames == 0 ? view_projection : fsr2->view_projection;
                    } else {
                        previous =
                            generation->primed ? generation->view_projection : view_projection;
                    }
                    generation->camera = frame_generation_camera(scene.projection);
                    const auto generation_plan = frame_generation_prepare_plan(
                        generation->layout, reprojection(view_projection, previous),
                        generation->camera, false);
                    const auto generation_uniforms_at = add_generation_uniforms(generation_plan);
                    const GraphResource generated = fb->import("generation_history", {});
                    fb->graph.add_pass(
                        {.name = "generation_prepare",
                         .kind = GraphPassKind::Compute,
                         .reads = {prepass_depth_res, motion_res, generated},
                         .writes = {generated}},
                        [this, fb, generation, generation_plan, generation_uniforms_at,
                         prepass_depth_res, motion_res](const detail::GraphContext&) {
                            fb->end_compute_pass();
                            encode_generation(fb->encoder, *generation, generation_plan,
                                              generation_uniforms_at, fb->view(prepass_depth_res),
                                              fb->view(motion_res));
                            generation->prepared_now = true;
                        });
                }
            }
            if (stage == PipelineStage::Ssao && ssao) {
                add_ssao_passes(fb, scene, prepass_depth_res, prepass_normals_res, screen_res);
            }
            if (stage == PipelineStage::Sdfgi && sdfgi) {
                const GraphResource gi_state = fb->import("sdfgi_state", {});
                std::vector<GraphResource> reads{prepass_depth_res, prepass_normals_res, gi_state};
                if (fb->mesh_draws != kNoResource) {
                    reads.push_back(fb->mesh_draws);
                }
                if (sdfgi_work_->radiance && fb->radiance != kNoResource) {
                    reads.push_back(fb->radiance);
                }
                fb->graph.add_pass({.name = "sdfgi",
                                    .kind = GraphPassKind::Compute,
                                    .reads = std::move(reads),
                                    .writes = {screen_res, gi_state}},
                                   [this, fb, prepass_depth_res,
                                    prepass_normals_res](const detail::GraphContext&) {
                                       fb->end_compute_pass();
                                       if (sdfgi_work_) {
                                           encode_sdfgi(fb->encoder, *sdfgi_work_,
                                                        fb->view(prepass_depth_res),
                                                        fb->view(prepass_normals_res));
                                       }
                                   });
            }
        }
        if (!has_prepass && fsr2 != nullptr) {
            fb->graph.add_pass({.name = "fsr_clear_velocity",
                                .kind = GraphPassKind::Render,
                                .reads = {},
                                .writes = {fsr_velocity_res}},
                               [fb, fsr_velocity_res](const detail::GraphContext&) {
                                   clear_texture(fb->encoder, fb->view(fsr_velocity_res),
                                                 kInvalidMotion);
                               });
        }

        const bool has_normals = has_prepass && !mesh_draws_.empty() && effect_normals;
        const auto draw_sky_pass = [this, &scene, &at, sky_uniforms_at](WGPURenderPassEncoder to) {
            if (!sky_uniforms_at) {
                return;
            }
            const auto [view, sampler] = binding(sky_texture(scene.sky), true);
            std::array<WGPUBindGroupEntry, 2> entries{};
            entries[0] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[0].binding = 0;
            entries[0].textureView = view;
            entries[1] = WGPU_BIND_GROUP_ENTRY_INIT;
            entries[1].binding = kSamplerBinding;
            entries[1].sampler = sampler;
            WGPUBindGroup texture = bind_group(sprite_textures_layout_, entries);
            wgpuRenderPassEncoderSetPipeline(to,
                                             sky_pipeline_for(world_format(scene, frame_format_)));
            wgpuRenderPassEncoderSetBindGroup(to, 2, texture, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(to, 3, sky_uniforms_group_, 1, &*sky_uniforms_at);
            wgpuRenderPassEncoderDraw(to, 3, 1, 0, 0);
            wgpuBindGroupRelease(texture);
            if (at.fog_frames != nullptr) {
                const std::array froxels{buffer_entry(0, at.fog_frames->fog)};
                WGPUBindGroup storage = bind_group(fog_sky_storage_layout_, froxels);
                wgpuRenderPassEncoderSetPipeline(
                    to, fog_sky_pipeline_for(world_format(scene, frame_format_)));
                wgpuRenderPassEncoderSetBindGroup(to, 0, storage, 0, nullptr);
                wgpuRenderPassEncoderSetBindGroup(to, 3, fog_sky_uniforms_group_, 1, &at.fog_sky);
                wgpuRenderPassEncoderDraw(to, 3, 1, 0, 0);
                wgpuBindGroupRelease(storage);
            }
        };
        const WGPUStoreOp base_depth_store =
            forward && (uses_dof(scene.post) || fsr2 != nullptr || uses_motion_blur(scene))
                ? WGPUStoreOp_Store
                : WGPUStoreOp_Discard;
        const auto add_color_passes = [&](bool with_effects, bool is_ssr_prime) -> Result<void> {
            const bool effect = with_effects && effects;
            const bool need_hzb_split = !has_prepass && fb->hzb_current != kNoResource;
            const bool forward_sky = (forward || effect) && sky_uniforms_at.has_value();
            const WGPUStoreOp depth_store = (subsurface || effect || blending || need_hzb_split)
                                                ? WGPUStoreOp_Store
                                                : base_depth_store;
            if (ssao || ssr || sdfgi) {
                fb->lighting = screen_res;
            }
            const auto color_reads = [&](bool load_world, bool load_depth) {
                auto reads = fb->mesh_reads(true);
                if (load_world) {
                    reads.push_back(scene_world_res);
                }
                if (load_depth) {
                    reads.push_back(depth_res);
                }
                return reads;
            };
            const auto make_desc = [](WGPURenderPassColorAttachment& color,
                                      WGPURenderPassDepthStencilAttachment& depth,
                                      WGPUTextureView color_view, WGPUTextureView depth_view,
                                      WGPULoadOp color_load, WGPUColor clear_val,
                                      WGPULoadOp depth_load, WGPUStoreOp d_store) {
                color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                color.view = color_view;
                color.loadOp = color_load;
                color.storeOp = WGPUStoreOp_Store;
                color.clearValue = clear_val;
                depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
                depth.view = depth_view;
                depth.depthLoadOp = depth_load;
                depth.depthStoreOp = d_store;
                depth.depthClearValue = 0.0F;
                WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                descriptor.colorAttachmentCount = 1;
                descriptor.colorAttachments = &color;
                descriptor.depthStencilAttachment = &depth;
                return descriptor;
            };
            if (plan == nullptr) {
                fb->graph.add_pass(
                    {.name = is_ssr_prime ? "ssr_prime_clear" : "color_clear",
                     .kind = GraphPassKind::Render,
                     .reads = {},
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, &scene, scene_world_res, depth_res, depth_store, forward_sky, effect,
                     draw_sky_pass, make_desc](const detail::GraphContext&) {
                        WGPURenderPassColorAttachment color{};
                        WGPURenderPassDepthStencilAttachment depth{};
                        const WGPURenderPassDescriptor descriptor = make_desc(
                            color, depth, fb->view(scene_world_res), fb->view(depth_res),
                            WGPULoadOp_Clear, world_clear(scene), WGPULoadOp_Clear, depth_store);
                        WGPURenderPassEncoder pass =
                            wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                        if (!forward_sky || !effect) {
                            draw_sky_pass(pass);
                        }
                        wgpuRenderPassEncoderEnd(pass);
                        wgpuRenderPassEncoderRelease(pass);
                    });
                if (effect) {
                    add_effect_passes(fb, scene, EffectCallback::PreOpaque, &at, ssao, ssr,
                                      scene_world_res, depth_res, prepass_normals_res, has_normals);
                    add_effect_passes(fb, scene, EffectCallback::PostOpaque, &at, ssao, ssr,
                                      scene_world_res, depth_res, prepass_normals_res, has_normals);
                    if (forward_sky) {
                        fb->graph.add_pass(
                            {.name = "sky",
                             .kind = GraphPassKind::Render,
                             .reads = fb->sky_reads(scene_world_res, depth_res),
                             .writes = {scene_world_res, depth_res}},
                            [this, fb, &scene, scene_world_res, depth_res, draw_sky_pass,
                             make_desc](const detail::GraphContext&) {
                                WGPURenderPassColorAttachment color{};
                                WGPURenderPassDepthStencilAttachment depth{};
                                const WGPURenderPassDescriptor descriptor = make_desc(
                                    color, depth, fb->view(scene_world_res), fb->view(depth_res),
                                    WGPULoadOp_Load, world_clear(scene), WGPULoadOp_Load,
                                    WGPUStoreOp_Store);
                                WGPURenderPassEncoder pass =
                                    wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                                draw_sky_pass(pass);
                                wgpuRenderPassEncoderEnd(pass);
                                wgpuRenderPassEncoderRelease(pass);
                            });
                    }
                    for (const EffectCallback point :
                         {EffectCallback::PostSky, EffectCallback::PreTransparent,
                          EffectCallback::PostTransparent}) {
                        add_effect_passes(fb, scene, point, &at, ssao, ssr, scene_world_res,
                                          depth_res, prepass_normals_res, has_normals);
                    }
                }
                return {};
            }
            if (!subsurface && !effect && !blending && !need_hzb_split && !has_vis) {
                fb->graph.add_pass(
                    {.name = is_ssr_prime ? "ssr_prime_color" : "color",
                     .kind = GraphPassKind::Render,
                     .reads = color_reads(false, false),
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, &scene, &at, scene_world_res, depth_res, depth_store, forward_sky,
                     clustered, draw_sky_pass, make_desc, is_ssr_prime, ssao,
                     ssr](const detail::GraphContext&) {
                        WGPURenderPassColorAttachment color{};
                        WGPURenderPassDepthStencilAttachment depth{};
                        const WGPURenderPassDescriptor descriptor = make_desc(
                            color, depth, fb->view(scene_world_res), fb->view(depth_res),
                            WGPULoadOp_Clear, world_clear(scene), WGPULoadOp_Clear, depth_store);
                        WGPURenderPassEncoder pass =
                            wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                        if (!forward_sky) {
                            draw_sky_pass(pass);
                        }
                        if (clustered) {
                            wgpuRenderPassEncoderSetBindGroup(pass, 0, cluster_group_, 0, nullptr);
                        }
                        const bool use_ssr = !is_ssr_prime && ssr;
                        if (forward_sky) {
                            encode_mesh_draws(pass, at, MeshDraws::Opaque, ssao, use_ssr);
                            draw_sky_pass(pass);
                            if (clustered) {
                                wgpuRenderPassEncoderSetBindGroup(pass, 0, cluster_group_, 0,
                                                                  nullptr);
                            }
                            encode_mesh_draws(pass, at, MeshDraws::Blended, ssao, use_ssr);
                        } else {
                            encode_mesh_draws(pass, at, MeshDraws::All, ssao, use_ssr);
                        }
                        wgpuRenderPassEncoderEnd(pass);
                        wgpuRenderPassEncoderRelease(pass);
                    });
                return {};
            }
            if (need_hzb_split && at.any_hzb_pass2) {
                fb->graph.add_pass(
                    {.name = "hzb_opaque",
                     .kind = GraphPassKind::Render,
                     .reads = color_reads(false, false),
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, &scene, &at, scene_world_res, depth_res, clustered, make_desc, ssao,
                     ssr, is_ssr_prime](const detail::GraphContext&) {
                        WGPURenderPassColorAttachment color{};
                        WGPURenderPassDepthStencilAttachment depth{};
                        const WGPURenderPassDescriptor descriptor =
                            make_desc(color, depth, fb->view(scene_world_res), fb->view(depth_res),
                                      WGPULoadOp_Clear, world_clear(scene), WGPULoadOp_Clear,
                                      WGPUStoreOp_Store);
                        color.storeOp = WGPUStoreOp_Discard;
                        WGPURenderPassEncoder pass =
                            wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                        if (clustered) {
                            wgpuRenderPassEncoderSetBindGroup(pass, 0, cluster_group_, 0, nullptr);
                        }
                        encode_mesh_draws(pass, at, MeshDraws::Opaque, ssao, !is_ssr_prime && ssr);
                        wgpuRenderPassEncoderEnd(pass);
                        wgpuRenderPassEncoderRelease(pass);
                    });
                add_vis_write(depth_res);
                add_hzb_retest(*fb, at, *at.hzb, depth_res);
            }
            const bool pre_opaque_fx =
                effect && detail::has_effect_step(scene, EffectCallback::PreOpaque);
            if (pre_opaque_fx) {
                fb->graph.add_pass(
                    {.name = "color_clear",
                     .kind = GraphPassKind::Render,
                     .reads = {},
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, &scene, scene_world_res, depth_res, forward_sky, draw_sky_pass,
                     make_desc](const detail::GraphContext&) {
                        WGPURenderPassColorAttachment color{};
                        WGPURenderPassDepthStencilAttachment depth{};
                        const WGPURenderPassDescriptor descriptor =
                            make_desc(color, depth, fb->view(scene_world_res), fb->view(depth_res),
                                      WGPULoadOp_Clear, world_clear(scene), WGPULoadOp_Clear,
                                      WGPUStoreOp_Store);
                        WGPURenderPassEncoder pass =
                            wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                        if (!forward_sky) {
                            draw_sky_pass(pass);
                        }
                        wgpuRenderPassEncoderEnd(pass);
                        wgpuRenderPassEncoderRelease(pass);
                    });
                add_effect_passes(fb, scene, EffectCallback::PreOpaque, &at, ssao, ssr,
                                  scene_world_res, depth_res, prepass_normals_res, has_normals);
            }
            fb->graph.add_pass(
                {.name = is_ssr_prime ? "ssr_prime_opaque" : "color_opaque",
                 .kind = GraphPassKind::Render,
                 .reads = color_reads(pre_opaque_fx, pre_opaque_fx),
                 .writes = {scene_world_res, depth_res}},
                [this, fb, &scene, &at, scene_world_res, depth_res, pre_opaque_fx, forward_sky,
                 clustered, draw_sky_pass, make_desc, is_ssr_prime, ssao,
                 ssr](const detail::GraphContext&) {
                    WGPURenderPassColorAttachment color{};
                    WGPURenderPassDepthStencilAttachment depth{};
                    const WGPURenderPassDescriptor descriptor = make_desc(
                        color, depth, fb->view(scene_world_res), fb->view(depth_res),
                        pre_opaque_fx ? WGPULoadOp_Load : WGPULoadOp_Clear, world_clear(scene),
                        pre_opaque_fx ? WGPULoadOp_Load : WGPULoadOp_Clear, WGPUStoreOp_Store);
                    WGPURenderPassEncoder pass =
                        wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                    if (!pre_opaque_fx && !forward_sky) {
                        draw_sky_pass(pass);
                    }
                    if (clustered) {
                        wgpuRenderPassEncoderSetBindGroup(pass, 0, cluster_group_, 0, nullptr);
                    }
                    encode_mesh_draws(pass, at, MeshDraws::Opaque, ssao, !is_ssr_prime && ssr);
                    wgpuRenderPassEncoderEnd(pass);
                    wgpuRenderPassEncoderRelease(pass);
                });
            add_vis_write(depth_res);
            if (need_hzb_split) {
                add_hzb_commit(*fb, at, *at.hzb, depth_res);
            }
            if (has_vis) {
                auto reads = color_reads(true, false);
                reads.push_back(fb->visibility);
                reads.push_back(fb->cluster_geometry);
                fb->graph.add_pass({.name = "visibility_material",
                                    .kind = GraphPassKind::Render,
                                    .reads = std::move(reads),
                                    .writes = {scene_world_res}},
                                   [this, fb, &at, scene_world_res, ssao, ssr,
                                    is_ssr_prime](const detail::GraphContext&) {
                                       encode_vis_shaded(fb->encoder, at, fb->view(scene_world_res),
                                                         at.vis_world_pipeline, ssao,
                                                         !is_ssr_prime && ssr, false);
                                   });
            }
            for (const PipelineStage stage : scene.pipeline_order.stages) {
                if (stage == PipelineStage::Subsurface && subsurface) {
                    add_subsurface_passes(
                        fb, *subsurface_at, scene_world_res, depth_res,
                        [this, fb, &at, depth_res, clustered, ssao, ssr, is_ssr_prime,
                         make_desc](WGPUTextureView light_view) {
                            WGPURenderPassColorAttachment light{};
                            WGPURenderPassDepthStencilAttachment kept{};
                            const WGPURenderPassDescriptor lit = make_desc(
                                light, kept, light_view, fb->view(depth_res), WGPULoadOp_Clear,
                                {0.0, 0.0, 0.0, 0.0}, WGPULoadOp_Load, WGPUStoreOp_Store);
                            WGPURenderPassEncoder draw =
                                wgpuCommandEncoderBeginRenderPass(fb->encoder, &lit);
                            if (clustered) {
                                wgpuRenderPassEncoderSetBindGroup(draw, 0, cluster_group_, 0,
                                                                  nullptr);
                            }
                            encode_mesh_draws(draw, at, MeshDraws::Subsurface, ssao,
                                              !is_ssr_prime && ssr);
                            wgpuRenderPassEncoderEnd(draw);
                            wgpuRenderPassEncoderRelease(draw);
                            encode_vis_shaded(fb->encoder, at, light_view,
                                              at.vis_subsurface_pipeline, ssao,
                                              !is_ssr_prime && ssr, true);
                        });
                }
                if (stage == PipelineStage::MeshBlend && blending) {
                    if (auto blended = add_mesh_blend_passes(
                            fb, scene, *at.mesh_blend, scene_world_res, depth_res,
                            [this, fb, &at, depth_res, ssao, ssr, is_ssr_prime,
                             make_desc](WGPUTextureView slot_view) {
                                WGPURenderPassColorAttachment target{};
                                WGPURenderPassDepthStencilAttachment kept{};
                                const WGPURenderPassDescriptor drawn = make_desc(
                                    target, kept, slot_view, fb->view(depth_res), WGPULoadOp_Clear,
                                    {0.0, 0.0, 0.0, 0.0}, WGPULoadOp_Load, WGPUStoreOp_Store);
                                WGPURenderPassEncoder draw =
                                    wgpuCommandEncoderBeginRenderPass(fb->encoder, &drawn);
                                encode_mesh_draws(draw, at, MeshDraws::MeshBlend, ssao,
                                                  !is_ssr_prime && ssr);
                                wgpuRenderPassEncoderEnd(draw);
                                wgpuRenderPassEncoderRelease(draw);
                                encode_vis_mesh_blend(fb->encoder, at, slot_view);
                            });
                        !blended) {
                        return blended;
                    }
                }
            }
            if (effect) {
                add_effect_passes(fb, scene, EffectCallback::PostOpaque, &at, ssao, ssr,
                                  scene_world_res, depth_res, prepass_normals_res, has_normals);
            }
            const bool post_sky_effects =
                effect && (detail::has_effect_step(scene, EffectCallback::PostSky) ||
                           detail::has_effect_step(scene, EffectCallback::PreTransparent));
            const WGPUStoreOp blended_depth_store = effect ? WGPUStoreOp_Store : base_depth_store;
            if (forward_sky && post_sky_effects) {
                fb->graph.add_pass(
                    {.name = "sky",
                     .kind = GraphPassKind::Render,
                     .reads = fb->sky_reads(scene_world_res, depth_res),
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, &scene, scene_world_res, depth_res, draw_sky_pass,
                     make_desc](const detail::GraphContext&) {
                        WGPURenderPassColorAttachment color{};
                        WGPURenderPassDepthStencilAttachment sky_depth{};
                        const WGPURenderPassDescriptor descriptor =
                            make_desc(color, sky_depth, fb->view(scene_world_res),
                                      fb->view(depth_res), WGPULoadOp_Load, world_clear(scene),
                                      WGPULoadOp_Load, WGPUStoreOp_Store);
                        WGPURenderPassEncoder pass =
                            wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                        draw_sky_pass(pass);
                        wgpuRenderPassEncoderEnd(pass);
                        wgpuRenderPassEncoderRelease(pass);
                    });
                add_effect_passes(fb, scene, EffectCallback::PostSky, &at, ssao, ssr,
                                  scene_world_res, depth_res, prepass_normals_res, has_normals);
                add_effect_passes(fb, scene, EffectCallback::PreTransparent, &at, ssao, ssr,
                                  scene_world_res, depth_res, prepass_normals_res, has_normals);
                fb->graph.add_pass(
                    {.name = "color_blended",
                     .kind = GraphPassKind::Render,
                     .reads = color_reads(true, true),
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, &scene, &at, scene_world_res, depth_res, blended_depth_store,
                     clustered, make_desc, ssao, ssr, is_ssr_prime](const detail::GraphContext&) {
                        WGPURenderPassColorAttachment color{};
                        WGPURenderPassDepthStencilAttachment kept{};
                        const WGPURenderPassDescriptor descriptor =
                            make_desc(color, kept, fb->view(scene_world_res), fb->view(depth_res),
                                      WGPULoadOp_Load, world_clear(scene), WGPULoadOp_Load,
                                      blended_depth_store);
                        WGPURenderPassEncoder pass =
                            wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                        if (clustered) {
                            wgpuRenderPassEncoderSetBindGroup(pass, 0, cluster_group_, 0, nullptr);
                        }
                        encode_mesh_draws(pass, at, MeshDraws::Blended, ssao, !is_ssr_prime && ssr);
                        wgpuRenderPassEncoderEnd(pass);
                        wgpuRenderPassEncoderRelease(pass);
                    });
            } else {
                if (effect) {
                    add_effect_passes(fb, scene, EffectCallback::PostSky, &at, ssao, ssr,
                                      scene_world_res, depth_res, prepass_normals_res, has_normals);
                    add_effect_passes(fb, scene, EffectCallback::PreTransparent, &at, ssao, ssr,
                                      scene_world_res, depth_res, prepass_normals_res, has_normals);
                }
                fb->graph.add_pass(
                    {.name = "color_blended",
                     .kind = GraphPassKind::Render,
                     .reads = color_reads(true, true),
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, &scene, &at, scene_world_res, depth_res, blended_depth_store,
                     forward_sky, clustered, draw_sky_pass, make_desc, ssao, ssr,
                     is_ssr_prime](const detail::GraphContext&) {
                        WGPURenderPassColorAttachment color{};
                        WGPURenderPassDepthStencilAttachment kept{};
                        const WGPURenderPassDescriptor descriptor =
                            make_desc(color, kept, fb->view(scene_world_res), fb->view(depth_res),
                                      WGPULoadOp_Load, world_clear(scene), WGPULoadOp_Load,
                                      blended_depth_store);
                        WGPURenderPassEncoder pass =
                            wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                        if (forward_sky) {
                            draw_sky_pass(pass);
                        }
                        if (clustered) {
                            wgpuRenderPassEncoderSetBindGroup(pass, 0, cluster_group_, 0, nullptr);
                        }
                        encode_mesh_draws(pass, at, MeshDraws::Blended, ssao, !is_ssr_prime && ssr);
                        wgpuRenderPassEncoderEnd(pass);
                        wgpuRenderPassEncoderRelease(pass);
                    });
            }
            if (effect) {
                add_effect_passes(fb, scene, EffectCallback::PostTransparent, &at, ssao, ssr,
                                  scene_world_res, depth_res, prepass_normals_res, has_normals);
            }
            return {};
        };

        if (!ssr) {
            if (auto added = add_color_passes(true, false); !added) {
                return added;
            }
            if (taa != nullptr) {
                add_taa_passes(fb, *taa, multiply(scene.projection, scene.camera), scene_world_res,
                               prepass_depth_res, motion_res);
            }
            if (fsr2 != nullptr) {
                add_fsr2_passes(fb, scene, *fsr2, jitter, scene_world_res, depth_res,
                                fsr_velocity_res, upscale_world_res);
            }
            return {};
        }

        SsrHistory& history = ssr_history(frame_.target);
        const SsrCamera seen = ssr_camera(scene);
        const GraphResource ssr_history_res = fb->import("ssr_history", history.texture);
        const std::uint32_t last_frame_at = uniforms_.add(gpu_ssr_uniforms(ssr_uniforms(
            scene.ssr, ssr_last_frame_step(), seen, seen, scene_width_, scene_height_)));
        if (!history.primed) {
            if (auto added = add_color_passes(false, true); !added) {
                return added;
            }
            const SsrStep prime_step = ssr_last_frame_step();
            fb->graph.add_pass({.name = "ssr_prime_keep",
                                .kind = GraphPassKind::Render,
                                .reads = {scene_world_res},
                                .writes = {ssr_history_res}},
                               [this, fb, prime_step, last_frame_at, &history, seen,
                                scene_world_res](const detail::GraphContext&) {
                                   encode_ssr_step(fb->encoder, prime_step, last_frame_at, history,
                                                   {}, fb->view(scene_world_res));
                                   history.camera = seen;
                                   history.primed = true;
                               });
        }
        const SsrCamera prev_camera = history.primed ? history.camera : seen;
        add_ssr_passes(fb, scene, seen, history, prev_camera, prepass_depth_res,
                       prepass_normals_res, screen_res, ssr_history_res, scene_world_res);
        if (auto added = add_color_passes(true, false); !added) {
            return added;
        }
        if (taa != nullptr) {
            add_taa_passes(fb, *taa, multiply(scene.projection, scene.camera), scene_world_res,
                           prepass_depth_res, motion_res);
        }
        if (fsr2 != nullptr) {
            add_fsr2_passes(fb, scene, *fsr2, jitter, scene_world_res, depth_res, fsr_velocity_res,
                            upscale_world_res);
        }
        const SsrStep keep_step = ssr_last_frame_step();
        fb->graph.add_pass({.name = "ssr_keep_last_frame",
                            .kind = GraphPassKind::Render,
                            .reads = {scene_world_res},
                            .writes = {ssr_history_res}},
                           [this, fb, keep_step, last_frame_at, &history, seen,
                            scene_world_res](const detail::GraphContext&) {
                               encode_ssr_step(fb->encoder, keep_step, last_frame_at, history, {},
                                               fb->view(scene_world_res));
                               history.camera = seen;
                               history.primed = true;
                           });
        return {};
    }

    struct EffectPipelineKey {
        std::uint32_t output_count = 1;
        std::array<WGPUTextureFormat, kMaxCompositorOutputs> formats{};
        bool operator==(const EffectPipelineKey&) const = default;
    };

    struct CompositorHistoryEntry {
        std::array<GpuTexture, 2> textures{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        CompositorTextureFormat format = CompositorTextureFormat::Rgba16f;
        std::uint8_t front = 0;
        bool needs_clear = false;
    };

    struct CompositorHistory {
        std::map<std::string, CompositorHistoryEntry, std::less<>> entries;
    };

    struct EffectsFrame {
        std::vector<detail::GraphResource> texture_resources;
        std::vector<std::array<std::uint32_t, 2>> texture_sizes;
        std::vector<WGPUTextureFormat> texture_formats;
        std::vector<GpuTexture> transient_handles;
        std::vector<bool> transient_written;
        std::vector<bool> planned_written;
        std::vector<bool> transient_storage;
        std::vector<std::int32_t> texture_slots;
        std::vector<std::int32_t> screen_copy_resources;
        std::vector<std::int32_t> screen_copy_slots;
        std::vector<std::array<std::int32_t, kMaxCompositorOutputs>> staging_resources;
        std::vector<std::array<std::int32_t, kMaxCompositorOutputs>> staging_slots;
        std::vector<CompositorHistoryEntry*> history_entries;
        WGPUCommandEncoder active_encoder = nullptr;
        const Scene3D* active_scene = nullptr;
        const MeshUniforms* active_mesh_uniforms = nullptr;
        bool active_ssao = false;
        bool active_ssr = false;
        EffectCallback active_point = EffectCallback::PreOpaque;
        bool active_normals = false;
    };

    bool is_compositor_compute(ShaderId shader) const {
        const auto it = game_shaders_.find(shader);
        return it != game_shaders_.end() && it->second.compositor_compute;
    }

    static WGPUTextureFormat compositor_gpu_format(CompositorTextureFormat format) {
        switch (format) {
        case CompositorTextureFormat::Rgba16f:
            return WGPUTextureFormat_RGBA16Float;
        case CompositorTextureFormat::Rgba8:
            return WGPUTextureFormat_RGBA8Unorm;
        case CompositorTextureFormat::Rg16f:
            return WGPUTextureFormat_RG16Float;
        case CompositorTextureFormat::R16f:
            return WGPUTextureFormat_R16Float;
        case CompositorTextureFormat::R8:
            return WGPUTextureFormat_R8Unorm;
        }
        return WGPUTextureFormat_RGBA16Float;
    }

    CompositorHistory& compositor_history(TextureId target) {
        for (auto& [id, history] : compositor_histories_) {
            if (id == target) {
                return history;
            }
        }
        return compositor_histories_.emplace_back(target, CompositorHistory{}).second;
    }

    void forget_compositor_history(TextureId target) {
        const auto it = std::ranges::find_if(
            compositor_histories_, [&](const auto& entry) { return entry.first == target; });
        if (it == compositor_histories_.end()) {
            return;
        }
        for (auto& [name, entry] : it->second.entries) {
            for (GpuTexture& texture : entry.textures) {
                release_pass_texture(texture);
            }
        }
        compositor_histories_.erase(it);
    }

    static Error missing_effect_binding(std::string_view name) {
        return make_error(ErrorCode::PlatformFailure,
                          "missing compositor binding for " + std::string(name));
    }

    Result<CompositorHistoryEntry*>
    prepare_compositor_history_entry(CompositorHistory& history, const CompositorTextureDesc& desc,
                                     std::uint32_t width, std::uint32_t height) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (GpuGraphProbe* probe = active_graph_probe();
            probe != nullptr && probe->reject(GpuGraphProbe::Failure::History)) {
            return make_error(ErrorCode::PlatformFailure, "rejected compositor history");
        }
#endif
        auto it = history.entries.find(desc.name);
        if (it == history.entries.end()) {
            it = history.entries.try_emplace(desc.name).first;
        }
        CompositorHistoryEntry* found = &it->second;
        if (found->width != width || found->height != height || found->format != desc.format ||
            found->textures[0].texture == nullptr || found->textures[1].texture == nullptr) {
            std::array<GpuTexture, 2> created{};
            WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
            info.usage =
                WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment |
                WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst |
                (desc.format == CompositorTextureFormat::Rgba16f ? WGPUTextureUsage_StorageBinding
                                                                 : WGPUTextureUsage_None);
            info.size = {.width = width, .height = height, .depthOrArrayLayers = 1};
            info.format = compositor_gpu_format(desc.format);
            for (GpuTexture& slice : created) {
                WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
                WGPUTextureView view =
                    texture != nullptr ? wgpuTextureCreateView(texture, nullptr) : nullptr;
                if (texture == nullptr || view == nullptr) {
                    if (view != nullptr) {
                        wgpuTextureViewRelease(view);
                    }
                    if (texture != nullptr) {
                        wgpuTextureDestroy(texture);
                        wgpuTextureRelease(texture);
                    }
                    for (const GpuTexture& made : created) {
                        destroy_gpu_texture(made);
                    }
                    return make_error(ErrorCode::PlatformFailure,
                                      "creating a " + std::to_string(width) + "x" +
                                          std::to_string(height) +
                                          " compositor history texture failed");
                }
                slice =
                    GpuTexture{.texture = texture,
                               .view = view,
                               .filter = desc.filter == CompositorFilter::Nearest ? Filter::Nearest
                                                                                  : Filter::Linear};
            }
            for (GpuTexture& texture : found->textures) {
                release_pass_texture(texture);
            }
            found->textures = created;
            found->width = width;
            found->height = height;
            found->format = desc.format;
            found->front = 0;
            found->needs_clear = true;
        }
        return found;
    }

    struct EffectScreenInfo {
        GpuTexture target;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        WGPUTextureFormat format = kHdrFormat;
    };

    EffectScreenInfo effect_screen_for(const Scene3D& scene, EffectCallback point) const {
        if (point == EffectCallback::PostTonemap) {
            return {.target = active_targets_.ldr,
                    .width = frame_width_,
                    .height = frame_height_,
                    .format = frame_format_};
        }
        if (point == EffectCallback::PostUpscale) {
            return {.target = scene.method == RenderMethod::ForwardPlus
                                  ? active_targets_.world
                                  : active_targets_.post_world,
                    .width = frame_width_,
                    .height = frame_height_,
                    .format = world_format(scene, frame_format_)};
        }
        return {.target = world_texture(scene),
                .width = scene_width_,
                .height = scene_height_,
                .format = world_format(scene, frame_format_)};
    }

    Result<void> prepare_effects_resources(const Scene3D& scene, FrameBindings& fb) {
        auto fx = std::make_unique<EffectsFrame>();
        const std::size_t tex_count = scene.effect_textures.size();
        fx->texture_resources.assign(tex_count, kNoResource);
        fx->texture_sizes.resize(tex_count);
        fx->texture_formats.resize(tex_count);
        fx->texture_slots.assign(tex_count, -1);
        fx->screen_copy_resources.assign(scene.effects.size(), -1);
        fx->screen_copy_slots.assign(scene.effects.size(), -1);
        fx->staging_resources.assign(scene.effects.size(), {-1, -1, -1, -1});
        fx->staging_slots.assign(scene.effects.size(), {-1, -1, -1, -1});
        fx->history_entries.assign(tex_count, nullptr);
        fx->transient_written.assign(tex_count, false);
        fx->planned_written.assign(tex_count, false);
        fx->transient_storage.assign(tex_count, false);

        const bool any_history = std::ranges::any_of(
            scene.effect_textures, [](const CompositorTextureDesc& desc) { return desc.history; });
        CompositorHistory* history = nullptr;
        if (any_history) {
            history = &compositor_history(frame_.target);
            std::erase_if(history->entries, [&](auto& pair) {
                const bool keep = std::ranges::any_of(
                    scene.effect_textures, [&](const CompositorTextureDesc& desc) {
                        return desc.history && desc.name == pair.first;
                    });
                if (!keep) {
                    for (GpuTexture& texture : pair.second.textures) {
                        release_pass_texture(texture);
                    }
                }
                return !keep;
            });
        } else {
            forget_compositor_history(frame_.target);
        }

        for (const detail::EffectStep& step : detail::ordered_effect_steps(scene)) {
            if (step.kind == detail::EffectStep::Kind::MeshPass) {
                continue;
            }
            const CompositorEffect3D& effect = scene.effects[step.index];
            if (!is_compositor_compute(effect.shader)) {
                continue;
            }
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                const std::int32_t out_target = effect.outputs.at(o);
                if (out_target >= 0) {
                    const auto tex_idx = static_cast<std::size_t>(out_target);
                    const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                    if (!desc.history && desc.format == CompositorTextureFormat::Rgba16f) {
                        fx->transient_storage[tex_idx] = true;
                    }
                }
            }
        }

        for (std::size_t i = 0; i < tex_count; ++i) {
            const CompositorTextureDesc& desc = scene.effect_textures[i];
            const std::array<std::uint32_t, 2> size = detail::compositor_texture_size(
                desc, scene_width_, scene_height_, frame_width_, frame_height_);
            const WGPUTextureFormat gpu_format = compositor_gpu_format(desc.format);
            fx->texture_sizes[i] = size;
            fx->texture_formats[i] = gpu_format;
            if (desc.history) {
                Result<CompositorHistoryEntry*> entry =
                    prepare_compositor_history_entry(*history, desc, size[0], size[1]);
                if (!entry) {
                    return entry.error();
                }
                fx->history_entries[i] = entry.value();
                fx->texture_resources[i] = fb.import(desc.name, entry.value()->textures[0]);
            } else {
                const detail::GraphShape shape = color_shape(
                    gpu_format, {.width = size[0], .height = size[1]},
                    detail::compositor_format_bytes(desc.format), fx->transient_storage[i]);
                fx->texture_resources[i] = fb.transient(desc.name, shape);
            }
        }
        effects_frame_ = std::move(fx);
        return {};
    }

    void add_effect_passes(FrameBindings* fb, const Scene3D& scene, EffectCallback point,
                           const MeshUniforms* mesh_uniforms, bool ssao, bool ssr,
                           detail::GraphResource screen_res, detail::GraphResource depth_res,
                           detail::GraphResource prepass_normals_res, bool has_prepass_normals) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        if (!effects_frame_) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        const EffectScreenInfo screen = [&]() -> EffectScreenInfo {
            if (point == EffectCallback::PostTonemap) {
                return {.target = {},
                        .width = frame_width_,
                        .height = frame_height_,
                        .format = frame_format_};
            }
            if (point == EffectCallback::PostUpscale) {
                return {.target = {},
                        .width = frame_width_,
                        .height = frame_height_,
                        .format = world_format(scene, frame_format_)};
            }
            return {.target = {},
                    .width = scene_width_,
                    .height = scene_height_,
                    .format = world_format(scene, frame_format_)};
        }();
        const bool has_depth = detail::effect_point_has_depth(point);
        for (const detail::EffectStep& step : detail::ordered_effect_steps(scene)) {
            if (step.callback != point) {
                continue;
            }
            if (step.kind == detail::EffectStep::Kind::MeshPass) {
                const std::size_t idx = step.index;
                const MeshPass3D& mesh_pass = scene.mesh_passes[idx];
                detail::GraphPassDesc pass;
                pass.name = "mesh_pass_" + std::to_string(idx);
                pass.kind = GraphPassKind::Render;
                pass.side_effects = mesh_pass.depth_write;
                const bool full_size =
                    mesh_pass.output == kCompositorOutputScreen ||
                    fx.texture_sizes.at(static_cast<std::size_t>(mesh_pass.output)) ==
                        std::array{scene_width_, scene_height_};
                pass.reads = fb->mesh_reads(full_size);
                if (has_depth && (mesh_pass.depth_test || mesh_pass.depth_write) &&
                    depth_res != kNoResource) {
                    pass.reads.push_back(depth_res);
                    if (mesh_pass.depth_write) {
                        pass.writes.push_back(depth_res);
                    }
                }
                if (mesh_pass.output == kCompositorOutputScreen) {
                    if (!mesh_pass.clear_output) {
                        pass.reads.push_back(screen_res);
                    }
                    pass.writes.push_back(screen_res);
                } else {
                    const auto tex_idx = static_cast<std::size_t>(mesh_pass.output);
                    const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                    const GraphResource res = fx.texture_resources.at(tex_idx);
                    if (!mesh_pass.clear_output && (desc.history || fx.planned_written[tex_idx])) {
                        pass.reads.push_back(res);
                    }
                    pass.writes.push_back(res);
                    fx.planned_written[tex_idx] = true;
                }
                fb->graph.add_pass(std::move(pass), [this, fb, &scene, mesh_uniforms, ssao, ssr,
                                                     point, idx](const detail::GraphContext&) {
                    effects_frame_->active_encoder = fb->encoder;
                    effects_frame_->active_scene = &scene;
                    effects_frame_->active_mesh_uniforms = mesh_uniforms;
                    effects_frame_->active_ssao = ssao;
                    effects_frame_->active_ssr = ssr;
                    effects_frame_->active_point = point;
                    effects_frame_->active_normals = false;
                    fb->status = run_mesh_pass(idx);
                    effects_frame_->active_encoder = nullptr;
                    effects_frame_->active_scene = nullptr;
                    effects_frame_->active_mesh_uniforms = nullptr;
                });
                continue;
            }
            const std::size_t idx = step.index;
            const CompositorEffect3D& effect = scene.effects[idx];
            const bool compute = is_compositor_compute(effect.shader);
            bool writes_screen = false;
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                if (effect.outputs.at(o) == kCompositorOutputScreen) {
                    writes_screen = true;
                    break;
                }
            }
            detail::GraphPassDesc pass;
            pass.name = "compositor_" + std::to_string(idx);
            pass.kind = compute ? GraphPassKind::Compute : GraphPassKind::Render;
            if (has_depth && depth_res != kNoResource) {
                pass.reads.push_back(depth_res);
            }
            const bool active_normals = has_depth && has_prepass_normals &&
                                        effect.normal_roughness &&
                                        prepass_normals_res != kNoResource;
            if (active_normals) {
                pass.reads.push_back(prepass_normals_res);
            }
            if (writes_screen) {
                const detail::GraphShape shape =
                    color_shape(screen.format, {.width = screen.width, .height = screen.height},
                                wgpu_format_bytes(screen.format));
                const GraphResource copy_res = fb->transient("effect screen", shape);
                fx.screen_copy_resources[idx] = static_cast<std::int32_t>(copy_res);
                fb->graph.add_pass(
                    {.name = "effect copy",
                     .kind = GraphPassKind::Copy,
                     .reads = {screen_res},
                     .writes = {copy_res}},
                    [this, fb, &scene, point, idx, copy_res](const detail::GraphContext& ctx) {
                        effects_frame_->active_encoder = fb->encoder;
                        effects_frame_->active_scene = &scene;
                        effects_frame_->active_point = point;
                        fb->status = run_effect_copy(idx, ctx.slot(copy_res));
                        effects_frame_->active_encoder = nullptr;
                        effects_frame_->active_scene = nullptr;
                    });
                pass.reads.push_back(copy_res);
                if (!compute && std::ranges::find(pass.reads, screen_res) == pass.reads.end()) {
                    pass.reads.push_back(screen_res);
                }
            } else {
                pass.reads.push_back(screen_res);
            }
            for (const std::int32_t named : effect.named_textures) {
                if (named >= 0) {
                    const GraphResource res =
                        fx.texture_resources.at(static_cast<std::size_t>(named));
                    if (std::ranges::find(pass.reads, res) == pass.reads.end()) {
                        pass.reads.push_back(res);
                    }
                }
            }
            std::vector<std::tuple<std::uint32_t, GraphResource, GraphResource>> staged_copies;
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                const std::int32_t out_target = effect.outputs.at(o);
                const GraphResource target_res =
                    out_target == kCompositorOutputScreen
                        ? screen_res
                        : fx.texture_resources.at(static_cast<std::size_t>(out_target));
                const bool target_has_storage =
                    out_target == kCompositorOutputScreen
                        ? (point != EffectCallback::PostTonemap && screen.format == kHdrFormat)
                        : (scene.effect_textures.at(static_cast<std::size_t>(out_target)).format ==
                           CompositorTextureFormat::Rgba16f);
                if (compute && !target_has_storage) {
                    const std::uint32_t stage_w =
                        out_target == kCompositorOutputScreen
                            ? screen.width
                            : fx.texture_sizes.at(static_cast<std::size_t>(out_target))[0];
                    const std::uint32_t stage_h =
                        out_target == kCompositorOutputScreen
                            ? screen.height
                            : fx.texture_sizes.at(static_cast<std::size_t>(out_target))[1];
                    const detail::GraphShape stage_shape = color_shape(
                        kHdrFormat, {.width = stage_w, .height = stage_h}, 8, /*storage*/ true);
                    const GraphResource stage_res = fb->transient("compositor stage", stage_shape);
                    fx.staging_resources[idx].at(o) = static_cast<std::int32_t>(stage_res);
                    pass.writes.push_back(stage_res);
                    staged_copies.emplace_back(o, stage_res, target_res);
                } else if (std::ranges::find(pass.writes, target_res) == pass.writes.end()) {
                    pass.writes.push_back(target_res);
                }
                if (out_target >= 0) {
                    fx.planned_written[static_cast<std::size_t>(out_target)] = true;
                }
            }
            fb->graph.add_pass(std::move(pass), [this, fb, &scene, point, idx,
                                                 active_normals](const detail::GraphContext&) {
                effects_frame_->active_encoder = fb->encoder;
                effects_frame_->active_scene = &scene;
                effects_frame_->active_point = point;
                effects_frame_->active_normals = active_normals;
                fb->status = run_effect_pass(idx, *fb);
                effects_frame_->active_encoder = nullptr;
                effects_frame_->active_scene = nullptr;
            });
            for (const auto& [o, stage_res, target_res] : staged_copies) {
                fb->graph.add_pass(
                    {.name = "compositor stage copy",
                     .kind = GraphPassKind::Render,
                     .reads = {stage_res},
                     .writes = {target_res}},
                    [this, fb, &scene, point, idx, o, stage_res](const detail::GraphContext& ctx) {
                        effects_frame_->active_encoder = fb->encoder;
                        effects_frame_->active_scene = &scene;
                        effects_frame_->active_point = point;
                        fb->status = run_effect_stage_copy(idx, o, ctx.slot(stage_res));
                        effects_frame_->active_encoder = nullptr;
                        effects_frame_->active_scene = nullptr;
                    });
            }
        }
    }

    void bind_effects_frame(const detail::FrameGraph& graph, const detail::CompiledGraph& compiled,
                            const std::vector<GpuTexture>& handles, const Scene3D& scene) {
        if (!effects_frame_) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        fx.transient_handles = handles;
        const std::size_t tex_count = scene.effect_textures.size();
        for (std::size_t i = 0; i < tex_count; ++i) {
            if (!scene.effect_textures[i].history) {
                const detail::GraphResource res = fx.texture_resources[i];
                if (graph.is_transient(res) && compiled.slots[res] < handles.size()) {
                    fx.texture_slots[i] = static_cast<std::int32_t>(compiled.slots[res]);
                }
            }
        }
        for (std::size_t idx = 0; idx < scene.effects.size(); ++idx) {
            if (fx.screen_copy_resources[idx] >= 0) {
                const auto res = static_cast<detail::GraphResource>(fx.screen_copy_resources[idx]);
                if (graph.is_transient(res) && compiled.slots[res] < handles.size()) {
                    fx.screen_copy_slots[idx] = static_cast<std::int32_t>(compiled.slots[res]);
                }
            }
            for (std::uint32_t o = 0; o < kMaxCompositorOutputs; ++o) {
                if (fx.staging_resources[idx].at(o) >= 0) {
                    const auto res =
                        static_cast<detail::GraphResource>(fx.staging_resources[idx].at(o));
                    if (graph.is_transient(res) && compiled.slots[res] < handles.size()) {
                        fx.staging_slots[idx].at(o) =
                            static_cast<std::int32_t>(compiled.slots[res]);
                    }
                }
            }
        }
    }

    Result<void> run_mesh_pass(std::size_t pass_index) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr ||
            effects_frame_->active_encoder == nullptr) {
            return missing_effect_binding("mesh pass");
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const MeshPass3D& mesh_pass = scene.mesh_passes.at(pass_index);
        const EffectScreenInfo screen = effect_screen_for(scene, fx.active_point);
        if (screen.target.view == nullptr) {
            return missing_effect_binding("mesh pass screen");
        }
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.storeOp = WGPUStoreOp_Store;
        std::uint32_t target_w = screen.width;
        std::uint32_t target_h = screen.height;
        CompositorHistoryEntry* flip_entry = nullptr;
        if (mesh_pass.output == kCompositorOutputScreen) {
            color.view = screen.target.view;
            color.loadOp = mesh_pass.clear_output ? WGPULoadOp_Clear : WGPULoadOp_Load;
            color.clearValue = {.r = mesh_pass.clear_color.r,
                                .g = mesh_pass.clear_color.g,
                                .b = mesh_pass.clear_color.b,
                                .a = mesh_pass.clear_color.a};
        } else {
            const auto tex_idx = static_cast<std::size_t>(mesh_pass.output);
            const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
            const auto size = fx.texture_sizes.at(tex_idx);
            target_w = size[0];
            target_h = size[1];
            bool clear_now = mesh_pass.clear_output;
            if (desc.history) {
                CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                if (entry == nullptr) {
                    return missing_effect_binding("mesh pass history");
                }
                const auto back = static_cast<std::uint8_t>(1U - entry->front);
                color.view = entry->textures.at(back).view;
                flip_entry = entry;
                if (!clear_now) {
                    WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                    from.texture = entry->textures.at(entry->front).texture;
                    WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                    to.texture = entry->textures.at(back).texture;
                    const WGPUExtent3D extent{
                        .width = target_w, .height = target_h, .depthOrArrayLayers = 1};
                    wgpuCommandEncoderCopyTextureToTexture(fx.active_encoder, &from, &to, &extent);
                }
            } else {
                const std::int32_t alloc = fx.texture_slots.at(tex_idx);
                if (alloc < 0 || static_cast<std::size_t>(alloc) >= fx.transient_handles.size()) {
                    return missing_effect_binding(desc.name);
                }
                color.view = fx.transient_handles.at(static_cast<std::size_t>(alloc)).view;
                if (!fx.transient_written[tex_idx]) {
                    clear_now = true;
                }
                fx.transient_written[tex_idx] = true;
            }
            color.loadOp = clear_now ? WGPULoadOp_Clear : WGPULoadOp_Load;
            color.clearValue = {.r = mesh_pass.clear_color.r,
                                .g = mesh_pass.clear_color.g,
                                .b = mesh_pass.clear_color.b,
                                .a = mesh_pass.clear_color.a};
        }
        const bool has_depth = mesh_pass.depth_test || mesh_pass.depth_write;
        if (has_depth && active_targets_.depth.view == nullptr) {
            return missing_effect_binding("mesh pass depth");
        }
        if (fx.active_mesh_uniforms != nullptr &&
            pass_index < fx.active_mesh_uniforms->mesh_pass_plans.size() && shadow_plan_) {
            const MeshPassPlan& pass_plan = fx.active_mesh_uniforms->mesh_pass_plans[pass_index];
            for (const MeshPassDraw& entry : pass_plan.draws) {
                if (entry.pipeline == nullptr) {
                    return make_error(ErrorCode::PlatformFailure, "missing custom mesh pipeline");
                }
            }
        }
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view = active_targets_.depth.view;
        depth.depthLoadOp = WGPULoadOp_Load;
        depth.depthStoreOp = WGPUStoreOp_Store;
        depth.depthClearValue = 0.0F;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        descriptor.depthStencilAttachment = has_depth ? &depth : nullptr;
        WGPURenderPassEncoder draw =
            wgpuCommandEncoderBeginRenderPass(fx.active_encoder, &descriptor);
        if (fx.active_mesh_uniforms != nullptr &&
            pass_index < fx.active_mesh_uniforms->mesh_pass_plans.size() && shadow_plan_) {
            const MeshUniforms& at = *fx.active_mesh_uniforms;
            const MeshPassPlan& pass_plan = at.mesh_pass_plans[pass_index];
            if (!pass_plan.draws.empty()) {
                const bool clustered = scene.method == RenderMethod::ForwardPlus;
                const bool size_mismatch = target_w != scene_width_ || target_h != scene_height_;
                const std::uint32_t scene_at =
                    clustered && size_mismatch && pass_plan.cluster_group != nullptr
                        ? pass_plan.scene_at
                        : (size_mismatch ? at.scene_no_screen : at.scene);
                WGPUBindGroup group0 = !clustered
                                           ? mesh_instances_group_
                                           : (size_mismatch && pass_plan.cluster_group != nullptr
                                                  ? pass_plan.cluster_group
                                                  : cluster_group_);
                wgpuRenderPassEncoderSetBindGroup(draw, 0, group0, 0, nullptr);
                WGPURenderPipeline bound = nullptr;
                for (std::uint32_t local_r = 0; local_r < pass_plan.run_count; ++local_r) {
                    const std::uint32_t r = pass_plan.run_first + local_r;
                    const CullRun& run = at.runs.at(r);
                    const std::size_t order_idx = run.first - at.runs.at(pass_plan.run_first).first;
                    const MeshPassDraw& entry = pass_plan.draws.at(pass_plan.order.at(order_idx));
                    const MeshBatch& batch = mesh_batches_.at(entry.source_index);
                    const bool clustered_draw = entry.cluster_job != kNoClusterJob;
                    if (entry.pipeline == nullptr || (clustered_draw && !cluster_cull_ready_)) {
                        continue;
                    }
                    if (entry.pipeline != bound) {
                        wgpuRenderPassEncoderSetPipeline(draw, entry.pipeline);
                        bound = entry.pipeline;
                    }
                    const bool game = entry.has_game_shader;
                    if (game) {
                        const std::array<std::uint32_t, 3> vertex_offsets{
                            at.camera, entry.instance_at, entry.game_at};
                        wgpuRenderPassEncoderSetBindGroup(draw, 1, mesh_game_vertex_group_, 3,
                                                          vertex_offsets.data());
                    }
                    MeshBindings bindings = entry.bindings;
                    for (std::size_t atlas = 0; atlas < 2; ++atlas) {
                        const bool drawn = (atlas == 0 ? shadow_plan_->directional_size
                                                       : shadow_plan_->positional_size) != 0;
                        bindings.at(kMeshTextures + atlas) = {
                            drawn ? shadow_atlases_.at(atlas).gpu.view : no_shadows_.view,
                            shadow_sampler_};
                    }
                    bindings.at(kMeshTextures + 2) = {radiance_used(scene) ? radiance_.filtered.view
                                                                           : no_radiance_.view,
                                                      radiance_sampler_};
                    bindings.at(kMeshTextures + 3) = {
                        !size_mismatch &&
                                (fx.active_ssao || fx.active_ssr || sdfgi_work_.has_value())
                            ? screen_.view
                            : no_screen_.view,
                        sampler_for({.filter = Filter::Nearest, .repeat = false})};
                    const Reflections3D& reflections = scene.reflections;
                    bindings.at(kMeshTextures + 4) = {!reflections.probes.empty()
                                                          ? atlases_.at(reflections.atlas).view
                                                          : no_probes_.view,
                                                      radiance_sampler_};
                    wgpuRenderPassEncoderSetBindGroup(draw, 2, mesh_texture_group(bindings), 0,
                                                      nullptr);
                    const std::array<std::uint32_t, 4> fragment_offsets{entry.surface_at, scene_at,
                                                                        at.shadows, entry.game_at};
                    wgpuRenderPassEncoderSetBindGroup(
                        draw, 3, game ? mesh_game_fragment_group_ : mesh_fragment_group_,
                        game ? 4 : 3, fragment_offsets.data());
                    wgpuRenderPassEncoderSetVertexBuffer(draw, 0, batch.vertices, 0,
                                                         WGPU_WHOLE_SIZE);
                    wgpuRenderPassEncoderSetIndexBuffer(
                        draw, clustered_draw ? cluster_indices_.buffer : batch.indices,
                        WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
                    if (clustered_draw) {
                        if (!game) {
                            const std::array<std::uint32_t, 2> vertex_offsets{
                                at.camera, at.bases[run.arg_offset]};
                            wgpuRenderPassEncoderSetBindGroup(draw, 1, mesh_vertex_group_, 2,
                                                              vertex_offsets.data());
                        }
                        const ClusterCullJob& job = cluster_jobs_[entry.cluster_job];
                        wgpuRenderPassEncoderDrawIndexedIndirect(draw, cluster_scratch_.buffer,
                                                                 job.vis_args_byte_offset);
                    } else {
                        for (std::uint32_t l = 0; l < run.lod_count; ++l) {
                            if (!game) {
                                const std::array<std::uint32_t, 2> vertex_offsets{
                                    at.camera, at.bases[run.arg_offset + l]};
                                wgpuRenderPassEncoderSetBindGroup(draw, 1, mesh_vertex_group_, 2,
                                                                  vertex_offsets.data());
                            }
                            wgpuRenderPassEncoderDrawIndexedIndirect(
                                draw, cull_outputs_.buffer,
                                static_cast<std::uint32_t>((std::size_t{run.arg_offset} + l) *
                                                           kCullArgsWords * sizeof(std::uint32_t)));
                        }
                    }
                }
            }
        }
        wgpuRenderPassEncoderEnd(draw);
        wgpuRenderPassEncoderRelease(draw);
        if (flip_entry != nullptr) {
            flip_entry->front = static_cast<std::uint8_t>(1U - flip_entry->front);
        }
        return {};
    }

    Result<void> run_effect_copy(std::size_t /*effect_index*/, std::uint32_t slot) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr ||
            effects_frame_->active_encoder == nullptr) {
            return missing_effect_binding("effect copy");
        }
        EffectsFrame& fx = *effects_frame_;
        const EffectScreenInfo screen = effect_screen_for(*fx.active_scene, fx.active_point);
        if (screen.target.texture == nullptr || slot >= fx.transient_handles.size()) {
            return missing_effect_binding("effect screen copy");
        }
        WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = screen.target.texture;
        WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        to.texture = fx.transient_handles.at(slot).texture;
        const WGPUExtent3D extent{
            .width = screen.width, .height = screen.height, .depthOrArrayLayers = 1};
        wgpuCommandEncoderCopyTextureToTexture(fx.active_encoder, &from, &to, &extent);
        return {};
    }

    Result<void> run_effect_stage_copy(std::size_t effect_index, std::uint32_t output_index,
                                       std::uint32_t stage_slot) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr ||
            effects_frame_->active_encoder == nullptr) {
            return missing_effect_binding("stage copy");
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const CompositorEffect3D& effect = scene.effects.at(effect_index);
        if (stage_slot >= fx.transient_handles.size()) {
            return missing_effect_binding("compute stage copy");
        }
        const EffectScreenInfo screen = effect_screen_for(scene, fx.active_point);
        const std::int32_t out_target = effect.outputs.at(output_index);
        WGPUTextureView dest_view = nullptr;
        WGPUTextureFormat dest_format = kHdrFormat;
        CompositorHistoryEntry* flip_entry = nullptr;
        if (out_target == kCompositorOutputScreen) {
            dest_view = screen.target.view;
            dest_format = screen.format;
        } else {
            const auto tex_idx = static_cast<std::size_t>(out_target);
            const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
            if (desc.history) {
                CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                if (entry == nullptr) {
                    return missing_effect_binding("stage copy history");
                }
                dest_view = entry->textures.at(static_cast<std::uint8_t>(1U - entry->front)).view;
                flip_entry = entry;
            } else {
                const std::int32_t alloc = fx.texture_slots.at(tex_idx);
                if (alloc < 0 || static_cast<std::size_t>(alloc) >= fx.transient_handles.size()) {
                    return missing_effect_binding(desc.name);
                }
                dest_view = fx.transient_handles.at(static_cast<std::size_t>(alloc)).view;
                fx.transient_written[tex_idx] = true;
            }
            dest_format = fx.texture_formats.at(tex_idx);
        }
        if (dest_view == nullptr) {
            return missing_effect_binding("stage copy target");
        }
        if (auto copied = encode_copy(fx.active_encoder, fx.transient_handles.at(stage_slot).view,
                                      dest_view, dest_format);
            !copied) {
            return copied.error();
        }
        if (flip_entry != nullptr) {
            flip_entry->front = static_cast<std::uint8_t>(1U - flip_entry->front);
        }
        return {};
    }

    Result<void> run_effect_pass(std::size_t effect_index, FrameBindings& fb) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr ||
            effects_frame_->active_encoder == nullptr) {
            return missing_effect_binding("effect");
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const CompositorEffect3D& effect = scene.effects.at(effect_index);
        const EffectScreenInfo screen = effect_screen_for(scene, fx.active_point);
        if (screen.target.view == nullptr) {
            return missing_effect_binding("screen");
        }
        const bool has_depth = detail::effect_point_has_depth(fx.active_point);
        const std::int32_t copy_slot = fx.screen_copy_slots.at(effect_index);
        WGPUTextureView screen_input = screen.target.view;
        if (fx.screen_copy_resources.at(effect_index) >= 0) {
            if (copy_slot < 0 ||
                static_cast<std::size_t>(copy_slot) >= fx.transient_handles.size()) {
                return missing_effect_binding("screen input");
            }
            screen_input = fx.transient_handles.at(static_cast<std::size_t>(copy_slot)).view;
        }
        WGPUSampler nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        WGPUSampler linear = sampler_for({.filter = Filter::Linear, .repeat = false});
        std::array<WGPUBindGroupEntry,
                   cpu_compositor::kFirstParamBinding + (2 * kCompositorTextures)>
            entries{};
        const std::array<WGPUTextureView, cpu_compositor::kFirstParamBinding> screens{
            screen_input,
            has_depth && active_targets_.depth.view != nullptr ? active_targets_.depth.view
                                                               : white_.view,
            fx.active_normals && active_targets_.prepass_normals.view != nullptr
                ? active_targets_.prepass_normals.view
                : white_.view};
#ifdef SLASH_RENDER_TEST_HOOKS
        if (GpuGraphProbe* probe = active_graph_probe(); probe != nullptr) {
            if (screens[cpu_compositor::kDepthBinding] != white_.view) {
                ++probe->depth_bindings;
            }
            if (screens[cpu_compositor::kNormalBinding] != white_.view) {
                ++probe->normal_bindings;
            }
        }
#endif
        for (std::uint32_t slot = 0; slot < cpu_compositor::kFirstParamBinding; ++slot) {
            entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            entries.at(slot).binding = slot;
            entries.at(slot).textureView = screens.at(slot);
        }
        for (std::uint32_t param = 0; param < kCompositorTextures; ++param) {
            const std::uint32_t slot = cpu_compositor::kFirstParamBinding + param;
            WGPUTextureView view = white_.view;
            WGPUSampler sampler = linear;
            const std::int32_t named = effect.named_textures.at(param);
            if (named >= 0) {
                const auto tex_idx = static_cast<std::size_t>(named);
                const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                if (desc.history) {
                    CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                    if (entry == nullptr) {
                        return missing_effect_binding(desc.name);
                    }
                    view = entry->textures.at(entry->front).view;
                } else {
                    const std::int32_t alloc = fx.texture_slots.at(tex_idx);
                    if (alloc < 0 ||
                        static_cast<std::size_t>(alloc) >= fx.transient_handles.size()) {
                        return missing_effect_binding(desc.name);
                    }
                    view = fx.transient_handles.at(static_cast<std::size_t>(alloc)).view;
                }
                sampler = desc.filter == CompositorFilter::Nearest ? nearest : linear;
            } else {
                const auto bound = binding(effect.textures.at(param), false);
                view = bound.first;
                sampler = bound.second;
            }
            entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
            entries.at(slot).binding = slot;
            entries.at(slot).textureView = view;
            WGPUBindGroupEntry& sampled = entries.at(kCompositorTextures + slot);
            sampled = WGPU_BIND_GROUP_ENTRY_INIT;
            sampled.binding = kSamplerBinding + slot;
            sampled.sampler = sampler;
        }
        const auto shader_it = game_shaders_.find(effect.shader);
        if (shader_it != game_shaders_.end() && shader_it->second.compositor_compute) {
            if (shader_it->second.compute_pipeline == nullptr) {
                return make_error(ErrorCode::PlatformFailure,
                                  "the compositor compute pipeline is missing");
            }
            std::uint32_t target_w = screen.width;
            std::uint32_t target_h = screen.height;
            if (effect.outputs[0] >= 0) {
                const auto size = fx.texture_sizes.at(static_cast<std::size_t>(effect.outputs[0]));
                target_w = size[0];
                target_h = size[1];
            }
            std::array<WGPUBindGroupEntry, kMaxCompositorOutputs> output_entries{};
            std::vector<CompositorHistoryEntry*> flip_history;
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                WGPUTextureView target_view = nullptr;
                const std::int32_t stage_slot = fx.staging_slots.at(effect_index).at(o);
                if (fx.staging_resources.at(effect_index).at(o) >= 0) {
                    if (stage_slot < 0 ||
                        static_cast<std::size_t>(stage_slot) >= fx.transient_handles.size()) {
                        return missing_effect_binding("compute stage");
                    }
                    target_view =
                        fx.transient_handles.at(static_cast<std::size_t>(stage_slot)).view;
                } else {
                    const std::int32_t out_target = effect.outputs.at(o);
                    if (out_target == kCompositorOutputScreen) {
                        target_view = screen.target.view;
                    } else {
                        const auto tex_idx = static_cast<std::size_t>(out_target);
                        const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                        if (desc.history) {
                            CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                            if (entry == nullptr) {
                                return missing_effect_binding("compute history");
                            }
                            const auto back = static_cast<std::uint8_t>(1U - entry->front);
                            target_view = entry->textures.at(back).view;
                            flip_history.push_back(entry);
                        } else {
                            const std::int32_t alloc = fx.texture_slots.at(tex_idx);
                            if (alloc < 0 ||
                                static_cast<std::size_t>(alloc) >= fx.transient_handles.size()) {
                                return missing_effect_binding("compute output");
                            }
                            target_view =
                                fx.transient_handles.at(static_cast<std::size_t>(alloc)).view;
                            fx.transient_written[tex_idx] = true;
                        }
                    }
                }
                output_entries.at(o) = WGPU_BIND_GROUP_ENTRY_INIT;
                output_entries.at(o).binding = o;
                output_entries.at(o).textureView = target_view;
            }
            WGPUBindGroup tex_group = bind_group(compositor_compute_textures_layout_, entries);
            WGPUBindGroup out_group = bind_group(
                compositor_compute_output_layouts_.at(
                    static_cast<std::size_t>(effect.output_count - 1U)),
                std::span<const WGPUBindGroupEntry>(output_entries.data(), effect.output_count));
            WGPUComputePassEncoder compute = fb.ensure_compute_pass();
            wgpuComputePassEncoderSetPipeline(compute, shader_it->second.compute_pipeline);
            wgpuComputePassEncoderSetBindGroup(compute, 0, tex_group, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 1, out_group, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 2, compositor_compute_uniforms_group_, 1,
                                               &effect_uniforms_at_.at(effect_index));
            wgpuComputePassEncoderDispatchWorkgroups(compute, (target_w + 7U) / 8U,
                                                     (target_h + 7U) / 8U, 1U);
            wgpuBindGroupRelease(out_group);
            wgpuBindGroupRelease(tex_group);
            for (CompositorHistoryEntry* entry : flip_history) {
                entry->front = static_cast<std::uint8_t>(1U - entry->front);
            }
            return {};
        }
        EffectPipelineKey key{.output_count = effect.output_count};
        std::array<WGPURenderPassColorAttachment, kMaxCompositorOutputs> colors{};
        std::vector<CompositorHistoryEntry*> flip_history;
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            const std::int32_t out_target = effect.outputs.at(o);
            WGPURenderPassColorAttachment& color = colors.at(o);
            color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.storeOp = WGPUStoreOp_Store;
            if (out_target == kCompositorOutputScreen) {
                color.view = screen.target.view;
                color.loadOp = WGPULoadOp_Load;
                key.formats.at(o) = screen.format;
            } else {
                const auto tex_idx = static_cast<std::size_t>(out_target);
                const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                if (desc.history) {
                    CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                    if (entry == nullptr) {
                        return missing_effect_binding("fragment history");
                    }
                    const auto back = static_cast<std::uint8_t>(1U - entry->front);
                    color.view = entry->textures.at(back).view;
                    flip_history.push_back(entry);
                } else {
                    const std::int32_t alloc = fx.texture_slots.at(tex_idx);
                    if (alloc < 0 ||
                        static_cast<std::size_t>(alloc) >= fx.transient_handles.size()) {
                        return missing_effect_binding("fragment output");
                    }
                    color.view = fx.transient_handles.at(static_cast<std::size_t>(alloc)).view;
                    fx.transient_written[tex_idx] = true;
                }
                color.loadOp = WGPULoadOp_Clear;
                color.clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0};
                key.formats.at(o) = fx.texture_formats.at(tex_idx);
            }
        }
        auto pipeline = effect_pipeline(effect.shader, key);
        if (!pipeline) {
            return pipeline.error();
        }
        WGPUBindGroup group = bind_group(compositor_textures_layout_, entries);
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = effect.output_count;
        descriptor.colorAttachments = colors.data();
        WGPURenderPassEncoder draw =
            wgpuCommandEncoderBeginRenderPass(fx.active_encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(draw, pipeline.value());
        wgpuRenderPassEncoderSetBindGroup(draw, 2, group, 0, nullptr);
        wgpuRenderPassEncoderSetBindGroup(draw, 3, compositor_uniforms_group_, 1,
                                          &effect_uniforms_at_.at(effect_index));
        wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(draw);
        wgpuRenderPassEncoderRelease(draw);
        wgpuBindGroupRelease(group);
        for (CompositorHistoryEntry* entry : flip_history) {
            entry->front = static_cast<std::uint8_t>(1U - entry->front);
        }
        return {};
    }

    Result<WGPURenderPipeline> effect_pipeline(ShaderId shader, const EffectPipelineKey& key) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (GpuGraphProbe* probe = active_graph_probe();
            probe != nullptr && probe->reject(GpuGraphProbe::Failure::Effect)) {
            return make_error(ErrorCode::PlatformFailure, "rejected compositor pipeline");
        }
#endif
        for (const EffectPipeline& made : effect_pipelines_) {
            if (made.shader == shader && made.key == key) {
                return made.pipeline;
            }
        }
        const GameShader& game = game_shaders_.at(shader);
        std::array<WGPUColorTargetState, kMaxCompositorOutputs> colors{};
        for (std::uint32_t i = 0; i < key.output_count; ++i) {
            colors.at(i) = WGPU_COLOR_TARGET_STATE_INIT;
            colors.at(i).format = key.formats.at(i);
        }
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = game.fragment;
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = key.output_count;
        fragment.targets = colors.data();
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kCompositorLayout);
        info.vertex.module = game.vertex;
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        if (pipeline == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "creating a compositor effect's pipeline failed");
        }
        effect_pipelines_.push_back({.shader = shader, .key = key, .pipeline = pipeline});
        return pipeline;
    }

    template <typename DrawLight>
    void add_subsurface_passes(FrameBindings* fb, const std::array<std::uint32_t, 2>& at,
                               detail::GraphResource world_res, detail::GraphResource depth_res,
                               const DrawLight& draw_light) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const detail::GraphShape shape =
            color_shape(kHdrFormat, {.width = scene_width_, .height = scene_height_}, 8);
        const GraphResource light = fb->transient("subsurface light", shape);
        const GraphResource blurred = fb->transient("subsurface across", shape);
        fb->graph.add_pass(
            {.name = "subsurface light",
             .kind = GraphPassKind::Render,
             .reads = fb->mesh_reads(true, depth_res),
             .writes = {light}},
            [fb, light, draw_light](const detail::GraphContext&) { draw_light(fb->view(light)); });
        for (const bool second : {false, true}) {
            fb->graph.add_pass(
                {.name = second ? "subsurface down" : "subsurface across",
                 .kind = GraphPassKind::Render,
                 .reads = second ? std::vector<GraphResource>{blurred, light, depth_res, world_res}
                                 : std::vector<GraphResource>{light, depth_res},
                 .writes = {second ? world_res : blurred}},
                [this, fb, at, second, blurred, light, depth_res,
                 world_res](const detail::GraphContext&) {
                    const std::array<WGPUTextureView, 3> views{
                        fb->view(second ? blurred : light), fb->view(depth_res), fb->view(light)};
                    std::array<WGPUBindGroupEntry, 3> entries{};
                    for (std::uint32_t slot = 0; slot < entries.size(); ++slot) {
                        entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(slot).binding = slot;
                        entries.at(slot).textureView = views.at(slot);
                    }
                    WGPUBindGroup textures = bind_group(subsurface_textures_layout_, entries);
                    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                    color.view = fb->view(second ? world_res : blurred);
                    color.loadOp = second ? WGPULoadOp_Load : WGPULoadOp_Clear;
                    color.storeOp = WGPUStoreOp_Store;
                    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    descriptor.colorAttachmentCount = 1;
                    descriptor.colorAttachments = &color;
                    WGPURenderPassEncoder draw =
                        wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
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
    }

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

    Result<WGPURenderPipeline> mesh_blend_id_pipeline_for(CullMode cull) {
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
        if (pipeline == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "creating the mesh blend ID pipeline failed");
        }
        mesh_pipelines_.push_back({.format = kMeshBlendSlotFormat,
                                   .cull = cull,
                                   .clustered = false,
                                   .pass = MeshPass::MeshBlend,
                                   .pipeline = pipeline});
        return pipeline;
    }

    Result<WGPURenderPipeline> mesh_blend_pipeline(WGPUTextureFormat format) {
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
#ifdef SLASH_RENDER_TEST_HOOKS
        if (GpuGraphProbe* probe = active_graph_probe();
            probe != nullptr && probe->reject(GpuGraphProbe::Failure::MeshBlendPipeline)) {
            return make_error(ErrorCode::PlatformFailure, "rejected mesh blend pipeline");
        }
#endif
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        if (pipeline == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "creating the mesh blend pipeline failed");
        }
        mesh_blend_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    template <typename DrawSlots>
    Result<void>
    add_mesh_blend_passes(FrameBindings* fb, const Scene3D& scene,
                          const std::array<std::uint32_t, 2>& at, detail::GraphResource world_res,
                          detail::GraphResource depth_res, const DrawSlots& draw_slots) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const WGPUTextureFormat format = world_format(scene, frame_format_);
        auto made_pipeline = mesh_blend_pipeline(format);
        if (!made_pipeline) {
            return made_pipeline.error();
        }
        WGPURenderPipeline pipeline = made_pipeline.value();
        const PostSize size{.width = scene_width_, .height = scene_height_};
        const GraphResource slots =
            fb->transient("mesh blend slots", color_shape(kMeshBlendSlotFormat, size, 4));
        const GraphResource screen =
            fb->transient("mesh blend world", color_shape(format, size, wgpu_format_bytes(format)));
        fb->graph.add_pass(
            {.name = "mesh blend slots",
             .kind = GraphPassKind::Render,
             .reads = fb->mesh_reads(false, depth_res),
             .writes = {slots}},
            [fb, slots, draw_slots](const detail::GraphContext&) { draw_slots(fb->view(slots)); });
        fb->graph.add_pass(
            {.name = "mesh blend copy",
             .kind = GraphPassKind::Copy,
             .reads = {world_res},
             .writes = {screen}},
            [fb, world_res, screen, size](const detail::GraphContext&) {
                WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                from.texture = fb->tex(world_res).texture;
                WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                to.texture = fb->tex(screen).texture;
                const WGPUExtent3D extent{
                    .width = size.width, .height = size.height, .depthOrArrayLayers = 1};
                wgpuCommandEncoderCopyTextureToTexture(fb->encoder, &from, &to, &extent);
            });
        fb->graph.add_pass(
            {.name = "mesh blend",
             .kind = GraphPassKind::Render,
             .reads = {screen, slots, depth_res, world_res},
             .writes = {world_res}},
            [this, fb, at, pipeline, screen, depth_res, slots,
             world_res](const detail::GraphContext&) {
                const std::array<WGPUTextureView, 3> views{fb->view(screen), fb->view(depth_res),
                                                           fb->view(slots)};
                std::array<WGPUBindGroupEntry, 3> entries{};
                for (std::uint32_t slot = 0; slot < entries.size(); ++slot) {
                    entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                    entries.at(slot).binding = slot;
                    entries.at(slot).textureView = views.at(slot);
                }
                WGPUBindGroup group = bind_group(subsurface_textures_layout_, entries);
                WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                color.view = fb->view(world_res);
                color.loadOp = WGPULoadOp_Load;
                color.storeOp = WGPUStoreOp_Store;
                WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                descriptor.colorAttachmentCount = 1;
                descriptor.colorAttachments = &color;
                WGPURenderPassEncoder draw =
                    wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                wgpuRenderPassEncoderSetPipeline(draw, pipeline);
                wgpuRenderPassEncoderSetBindGroup(draw, 2, group, 0, nullptr);
                wgpuRenderPassEncoderSetBindGroup(draw, 3, mesh_blend_uniforms_group_, 2,
                                                  at.data());
                wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
                wgpuRenderPassEncoderEnd(draw);
                wgpuRenderPassEncoderRelease(draw);
                wgpuBindGroupRelease(group);
            });
        return {};
    }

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

    enum class MeshDraws : std::uint8_t { Prepass, All, Opaque, Blended, Subsurface, MeshBlend };

    void encode_mesh_draws(WGPURenderPassEncoder pass, const MeshUniforms& at, MeshDraws draws,
                           bool ssao, bool ssr) {
        const bool prepass = draws == MeshDraws::Prepass;
        const bool slots = draws == MeshDraws::MeshBlend;
        const std::uint32_t scene =
            !prepass && !ssr && uses_ssr(*frame_.scene) ? at.unreflected : at.scene;
        const bool motion = prepass && uses_motion_vectors(*frame_.scene, frame_.target);
        if (prepass || slots || frame_.scene->method != RenderMethod::ForwardPlus) {
            wgpuRenderPassEncoderSetBindGroup(pass, 0, mesh_instances_group_, 0, nullptr);
        }
        WGPURenderPipeline bound = nullptr;
        for (std::size_t r = 0; r < at.camera_runs; ++r) {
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
            const bool clustered_draw = batch.cluster_job != kNoClusterJob;
            const bool vis_draw = clustered_draw && !at.vis_draws.empty() &&
                                  cluster_jobs_[batch.cluster_job].vis_job_id != 0U;
            if (mesh_draws_[i].shadows == ShadowCasting::ShadowsOnly || pipeline == nullptr ||
                (clustered_draw && !cluster_cull_ready_) ||
                (vis_draw &&
                 (prepass || draws == MeshDraws::Opaque || draws == MeshDraws::Subsurface ||
                  draws == MeshDraws::MeshBlend || draws == MeshDraws::All)) ||
                (draws == MeshDraws::Opaque && blended) ||
                (draws == MeshDraws::Blended && !blended)) {
                continue;
            }
            if (pipeline != bound) {
                wgpuRenderPassEncoderSetPipeline(pass, pipeline);
                bound = pipeline;
            }
            const CullRun& run = at.runs[r];
            const bool game = mesh_draws_[i].material.shader != ShaderId::None && !slots;
            if (game) {
                const std::array<std::uint32_t, 3> vertex_offsets{at.camera, at.draws[i].first,
                                                                  at.games[i]};
                wgpuRenderPassEncoderSetBindGroup(pass, 1, mesh_game_vertex_group_, 3,
                                                  vertex_offsets.data());
            }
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
                sampler_for({.filter = Filter::Nearest, .repeat = false})};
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
            wgpuRenderPassEncoderSetIndexBuffer(
                pass, clustered_draw ? cluster_indices_.buffer : batch.indices,
                WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
            if (clustered_draw) {
                if (!game) {
                    const std::array<std::uint32_t, 2> vertex_offsets{at.camera,
                                                                      at.bases[run.arg_offset]};
                    wgpuRenderPassEncoderSetBindGroup(pass, 1, mesh_vertex_group_, 2,
                                                      vertex_offsets.data());
                }
                const ClusterCullJob& job = cluster_jobs_[batch.cluster_job];
                wgpuRenderPassEncoderDrawIndexedIndirect(pass, cluster_scratch_.buffer,
                                                         job.vis_args_byte_offset);
            } else {
                for (std::uint32_t l = 0; l < run.lod_count; ++l) {
                    if (!game) {
                        const std::array<std::uint32_t, 2> vertex_offsets{
                            at.camera, at.bases[run.arg_offset + l]};
                        wgpuRenderPassEncoderSetBindGroup(pass, 1, mesh_vertex_group_, 2,
                                                          vertex_offsets.data());
                    }
                    wgpuRenderPassEncoderDrawIndexedIndirect(pass, cull_outputs_.buffer,
                                                             (std::uint64_t{run.arg_offset} + l) *
                                                                 kCullArgsWords *
                                                                 sizeof(std::uint32_t));
                }
            }
        }
    }

    void evict_storage_slot(StorageBuffer& slot, WGPUBuffer expected) {
        if (slot.buffer != expected || expected == nullptr) {
            return;
        }
        if (in_frame_) {
            retire_buffer(expected);
        } else {
            destroy_buffer(expected);
        }
        slot.buffer = nullptr;
        slot.capacity = 0;
    }

    void evict_unresolved_watched_storage() {
        const auto evict_slot = [&](StorageBuffer& storage) {
            if (!storage.watch) {
                return;
            }
            WGPUBuffer suspect = storage.watch->handle;
            storage.watch->evicted = true;
            storage.watch->superseded = true;
            storage.watch->slot = nullptr;
            storage.watch.reset();
            evict_storage_slot(storage, suspect);
        };
        for (StorageBuffer* storage :
             {&cull_frame_data_, &cull_outputs_, &scene_cull_records_, &scene_instances_,
              &cluster_scratch_, &cluster_indices_, &cluster_indices_stage_,
              &cluster_shadow_scratch_, &cluster_shadow_indices_, &cluster_shadow_indices_stage_}) {
            evict_slot(*storage);
        }
        for (auto& [id, history] : hzb_histories_) {
            (void)id;
            if (history) {
                evict_slot(history->buffers[0]);
                evict_slot(history->buffers[1]);
            }
        }
    }

    void detach_buffer_watch(StorageBuffer& storage) {
        if (storage.watch) {
            storage.watch->superseded = true;
            storage.watch->slot = nullptr;
            storage.watch.reset();
        }
    }

    void cancel_hzb_pair(HzbHistory& history) {
        if (!history.pending_pair) {
            return;
        }
        std::shared_ptr<AsyncHzbPair> pair = std::exchange(history.pending_pair, nullptr);
        pair->cancelled = true;
        pair->history = nullptr;
        for (WGPUBuffer& buffer : pair->buffers) {
            if (buffer == nullptr) {
                continue;
            }
            if (in_frame_) {
                retire_buffer(buffer);
            } else {
                destroy_buffer(buffer);
            }
            buffer = nullptr;
        }
        std::erase(active_hzb_pairs_, pair);
    }

    void cancel_buffer_watches() {
        for (const std::shared_ptr<AsyncBufferWatch>& watch : active_buffer_watches_) {
            if (watch) {
                watch->alive = false;
                watch->owner = nullptr;
                watch->slot = nullptr;
            }
        }
        active_buffer_watches_.clear();
        for (const std::shared_ptr<AsyncHzbPair>& pair : active_hzb_pairs_) {
            if (pair) {
                pair->alive = false;
                pair->cancelled = true;
                pair->owner = nullptr;
                pair->history = nullptr;
                for (WGPUBuffer& buffer : pair->buffers) {
                    if (buffer != nullptr) {
                        destroy_buffer(std::exchange(buffer, nullptr));
                    }
                }
            }
        }
        active_hzb_pairs_.clear();
        for (StorageBuffer* storage :
             {&cull_frame_data_, &cull_outputs_, &scene_cull_records_, &scene_instances_,
              &cluster_scratch_, &cluster_indices_, &cluster_indices_stage_,
              &cluster_shadow_scratch_, &cluster_shadow_indices_, &cluster_shadow_indices_stage_}) {
            storage->watch.reset();
        }
        for (auto& [id, history] : hzb_histories_) {
            (void)id;
            if (history) {
                history->buffers[0].watch.reset();
                history->buffers[1].watch.reset();
                history->pending_pair.reset();
            }
        }
    }

    void record_buffer_error(const AsyncBufferWatch& watch) {
        std::string msg =
            watch.error.empty() ? "allocating " + watch.label + " failed" : watch.error;
        if (!pending_buffer_error_.has_value()) {
            pending_buffer_error_ = make_error(ErrorCode::PlatformFailure, std::move(msg));
        } else {
            pending_buffer_error_->message += "; " + msg;
        }
    }

    static void on_async_buffer_watch(WGPUPopErrorScopeStatus status, WGPUErrorType type,
                                      WGPUStringView text, void* userdata1, void* /*userdata2*/) {
        std::unique_ptr<std::shared_ptr<AsyncBufferWatch>> holder(
            static_cast<std::shared_ptr<AsyncBufferWatch>*>(userdata1));
        AsyncBufferWatch& watch = **holder;
        if (status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError) {
            watch.failed = true;
            if (watch.error.empty()) {
                watch.error = view_string(text);
            }
        }
        --watch.remaining;
        if (!watch.alive || watch.owner == nullptr) {
            return;
        }
        WebGpuDevice* owner = watch.owner;
        if (watch.failed) {
            if (!watch.evicted && !watch.superseded && watch.slot != nullptr) {
                StorageBuffer* slot = watch.slot;
                owner->evict_storage_slot(*slot, watch.handle);
                if (slot->watch == *holder) {
                    slot->watch.reset();
                }
                watch.slot = nullptr;
                watch.evicted = true;
            }
            if (!watch.check_inline && !watch.reported) {
                watch.reported = true;
                owner->record_buffer_error(watch);
            }
        }
        if (watch.remaining == 0) {
            if (watch.slot != nullptr) {
                if (watch.slot->watch == *holder) {
                    watch.slot->watch.reset();
                }
                watch.slot = nullptr;
            }
            std::erase(owner->active_buffer_watches_, *holder);
        }
    }

    static void on_async_hzb_pair(WGPUPopErrorScopeStatus status, WGPUErrorType type,
                                  WGPUStringView text, void* userdata1, void* /*userdata2*/) {
        std::unique_ptr<std::shared_ptr<AsyncHzbPair>> holder(
            static_cast<std::shared_ptr<AsyncHzbPair>*>(userdata1));
        AsyncHzbPair& pair = **holder;
        if (status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError) {
            pair.failed = true;
            if (pair.error.empty()) {
                pair.error = view_string(text);
            }
        }
        --pair.remaining;
        if (!pair.alive || pair.cancelled || pair.owner == nullptr) {
            if (pair.remaining == 0) {
                for (WGPUBuffer& buffer : pair.buffers) {
                    if (buffer != nullptr) {
                        destroy_raw_buffer(std::exchange(buffer, nullptr));
                    }
                }
            }
            return;
        }
        if (pair.check_inline || pair.remaining != 0) {
            return;
        }
        WebGpuDevice* owner = pair.owner;
        std::erase(owner->active_hzb_pairs_, *holder);
        if (pair.history != nullptr && pair.history->pending_pair == *holder) {
            pair.history->pending_pair.reset();
        }
        if (pair.failed || pair.history == nullptr) {
            for (WGPUBuffer& buffer : pair.buffers) {
                if (buffer == nullptr) {
                    continue;
                }
                if (owner->in_frame_) {
                    owner->retire_buffer(buffer);
                } else {
                    destroy_raw_buffer(buffer);
                }
                buffer = nullptr;
            }
            if (pair.failed) {
                log::warn(
                    "allocating WebGPU HZB pyramid buffers failed; staying in single-pass",
                    {{"error", pair.error.empty() ? "WebGPU error scope failed" : pair.error}});
            }
            pair.history = nullptr;
            return;
        }
        HzbHistory& history = *pair.history;
        owner->release_hzb_buffers(history);
        for (std::size_t idx = 0; idx < 2; ++idx) {
            history.buffers.at(idx).buffer = std::exchange(pair.buffers.at(idx), nullptr);
            history.buffers.at(idx).capacity = pair.bytes;
        }
        history.last = 0;
        history.width = pair.width;
        history.height = pair.height;
        history.levels = detail::hzb_mip_levels(pair.width, pair.height);
        history.offsets = detail::hzb_level_offsets(pair.width, pair.height);
        history.primed = false;
        pair.history = nullptr;
    }

    Result<bool> reserve_storage(StorageBuffer& storage, std::uint64_t bytes, WGPUBufferUsage usage,
                                 std::string_view label = "WebGPU storage buffer") {
        if (storage.buffer != nullptr && storage.capacity >= bytes) {
            return false;
        }
        if (bytes > max_buffer_) {
            return make_error(ErrorCode::PlatformFailure,
                              std::string(label) + " exceeds WebGPU maxBufferSize");
        }
        const bool is_storage = (usage & WGPUBufferUsage_Storage) != 0;
        if (is_storage && bytes > max_storage_binding_) {
            return make_error(ErrorCode::PlatformFailure,
                              std::string(label) + " exceeds WebGPU maxStorageBufferBindingSize");
        }
        const std::uint64_t limit =
            is_storage ? std::min(max_buffer_, max_storage_binding_) : max_buffer_;
        const std::uint64_t cap = std::min(limit, std::uint64_t{kMaxStorageBytes});
        const std::uint64_t doubled = storage.capacity > cap / 2 ? cap : storage.capacity * 2;
        const std::uint64_t size = std::min(std::max({bytes, doubled, kMinVertexBytes}), limit);
        if (!can_wait_) {
            wgpuDevicePushErrorScope(device_, WGPUErrorFilter_Validation);
            wgpuDevicePushErrorScope(device_, WGPUErrorFilter_OutOfMemory);
            WGPUBuffer candidate = create_buffer(usage, size);
            if (candidate == nullptr) {
                WGPUPopErrorScopeCallbackInfo noop = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
                noop.mode = WGPUCallbackMode_AllowSpontaneous;
                noop.callback = [](WGPUPopErrorScopeStatus, WGPUErrorType, WGPUStringView, void*,
                                   void*) {};
                (void)wgpuDevicePopErrorScope(device_, noop);
                (void)wgpuDevicePopErrorScope(device_, noop);
                return make_error(ErrorCode::PlatformFailure,
                                  std::string("allocating ") + std::string(label) + " failed");
            }
            if (storage.watch) {
                storage.watch->superseded = true;
                storage.watch->slot = nullptr;
                storage.watch.reset();
            }
            invalidate_buffer_bind_groups(storage.buffer);
            retire_buffer(storage.buffer);
            storage.buffer = candidate;
            storage.capacity = size;
            auto watch = std::make_shared<AsyncBufferWatch>();
            watch->owner = this;
            watch->slot = &storage;
            watch->handle = candidate;
            watch->label = std::string(label);
            watch->check_inline = true;
            storage.watch = watch;
            active_buffer_watches_.push_back(watch);
            const auto pop = [&](void* userdata) {
                WGPUPopErrorScopeCallbackInfo cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
                cb.mode = WGPUCallbackMode_AllowSpontaneous;
                cb.userdata1 = userdata;
                cb.callback = &on_async_buffer_watch;
                (void)wgpuDevicePopErrorScope(device_, cb);
            };
            pop(new std::shared_ptr<AsyncBufferWatch>(watch));
            pop(new std::shared_ptr<AsyncBufferWatch>(watch));
            watch->check_inline = false;
            if (watch->failed) {
                watch->reported = true;
                watch->superseded = true;
                watch->slot = nullptr;
                if (!watch->evicted) {
                    evict_storage_slot(storage, candidate);
                    watch->evicted = true;
                }
                if (storage.watch == watch) {
                    storage.watch.reset();
                }
                std::string msg = watch->error.empty()
                                      ? std::string("allocating ") + std::string(label) + " failed"
                                      : std::move(watch->error);
                return make_error(ErrorCode::PlatformFailure, msg);
            }
            return true;
        }
        auto next = create_validated_buffer(usage, size, label);
        if (!next) {
            return next.error();
        }
        invalidate_buffer_bind_groups(storage.buffer);
        retire_buffer(storage.buffer);
        storage.buffer = next.value();
        storage.capacity = size;
        return true;
    }

    [[nodiscard]] bool same_run(std::size_t a, std::size_t b,
                                std::span<const MeshSurfaceUniforms> surfaces) const {
        const MeshDraw& first = mesh_draws_[a];
        const MeshDraw& second = mesh_draws_[b];
        const MeshBatch& x = mesh_batches_[a];
        const MeshBatch& y = mesh_batches_[b];
        if (x.cluster_job != kNoClusterJob || y.cluster_job != kNoClusterJob) {
            return false;
        }
        if (first.material.shader != ShaderId::None || second.material.shader != ShaderId::None ||
            (first.shadows == ShadowCasting::ShadowsOnly) !=
                (second.shadows == ShadowCasting::ShadowsOnly) ||
            first.mesh != second.mesh || x.vertices != y.vertices || x.indices != y.indices ||
            x.previous_vertices != y.previous_vertices || x.pipeline != y.pipeline ||
            x.normal_pipeline != y.normal_pipeline ||
            x.subsurface_pipeline != y.subsurface_pipeline ||
            x.blend_pipeline != y.blend_pipeline || x.blend_slot != y.blend_slot) {
            return false;
        }
        if (!meshes_.contains(first.mesh) &&
            (x.range.first != y.range.first || x.range.count != y.range.count)) {
            return false;
        }
        if (x.material_id != MaterialId::None && x.material_id == y.material_id &&
            first.layers == second.layers) {
            return true;
        }
        return x.bindings == y.bindings &&
               std::ranges::equal(std::as_bytes(surfaces.subspan(a, 1)),
                                  std::as_bytes(surfaces.subspan(b, 1)));
    }

    [[nodiscard]] bool same_shadow_run(const ShadowPass& pass, std::size_t a, std::size_t b,
                                       std::span<const MeshSurfaceUniforms> surfaces) const {
        const MeshDraw& x = mesh_draws_[a];
        const MeshDraw& y = mesh_draws_[b];
        const MeshBatch& p = mesh_batches_[a];
        const MeshBatch& q = mesh_batches_[b];
        if (shadow_cull(pass, x) != shadow_cull(pass, y) || x.mesh != y.mesh ||
            p.vertices != q.vertices || p.indices != q.indices) {
            return false;
        }
        if (!meshes_.contains(x.mesh) &&
            (p.range.first != q.range.first || p.range.count != q.range.count)) {
            return false;
        }
        if (p.material_id != MaterialId::None && p.material_id == q.material_id) {
            return true;
        }
        const bool scissor_x = (surfaces[a].options[0] & kMeshAlphaScissor) != 0;
        const bool scissor_y = (surfaces[b].options[0] & kMeshAlphaScissor) != 0;
        if (scissor_x != scissor_y) {
            return false;
        }
        if (!scissor_x) {
            return true;
        }
        return p.bindings[0] == q.bindings[0] &&
               slash::bit_cast<std::uint32_t>(surfaces[a].albedo[3]) ==
                   slash::bit_cast<std::uint32_t>(surfaces[b].albedo[3]) &&
               surfaces[a].options[0] == surfaces[b].options[0] &&
               surfaces[a].options[1] == surfaces[b].options[1];
    }

    Result<bool> prepare_cull(MeshUniforms& at, const Mat4& view_projection,
                              const Mat4& drawn_view_projection, bool any_ordinary_hzb_eligible) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (std::exchange(detail::reject_next_mesh_cull, false)) {
            return make_error(ErrorCode::PlatformFailure, "rejected mesh culling setup");
        }
#endif
        const Scene3D& scene = *frame_.scene;
        std::vector<std::size_t> camera_indices;
        std::vector<MeshDraw> camera_draws;
        camera_indices.reserve(mesh_draws_.size());
        camera_draws.reserve(mesh_draws_.size());
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            if ((mesh_draws_[i].layers & scene.camera_layer_mask) != 0) {
                camera_indices.push_back(i);
                camera_draws.push_back(mesh_draws_[i]);
            }
        }
        const std::vector<std::size_t> camera_local =
            mesh_draw_order(std::span<const MeshDraw>(camera_draws), scene, [&](std::size_t draw) {
                return mesh_batches_[camera_indices[draw]].bounds;
            });
        at.order.clear();
        at.order.reserve(camera_local.size());
        for (const std::size_t local : camera_local) {
            at.order.push_back(camera_indices[local]);
        }
        std::vector<MeshSurfaceUniforms> surfaces;
        surfaces.reserve(mesh_draws_.size());
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            surfaces.push_back(surface_uniforms_for(i));
        }
        prepare_mesh_blend(at, surfaces);
        at.runs = cull_runs(
            std::span<const std::size_t>(at.order),
            [&](std::size_t a, std::size_t b) { return same_run(a, b, surfaces); }, 0);
        at.camera_runs = static_cast<std::uint32_t>(at.runs.size());
        at.mesh_pass_plans.clear();
        std::vector<MeshPassOverrideInstance> override_instances;
        if (detail::uses_effects(scene) && !scene.mesh_passes.empty() && !mesh_draws_.empty()) {
            at.mesh_pass_plans.resize(scene.mesh_passes.size());
            const bool clustered = scene.method == RenderMethod::ForwardPlus;
            const WGPUTextureFormat screen_fmt = world_format(scene, frame_format_);
            struct PassDrawMeta {
                MeshPassDraw draw;
                MeshSurfaceUniforms surface{};
            };
            const auto same_pass_draw = [&](const PassDrawMeta& a, const PassDrawMeta& b) {
                if (a.draw.cluster_job != kNoClusterJob || b.draw.cluster_job != kNoClusterJob ||
                    a.draw.has_game_shader || b.draw.has_game_shader) {
                    return false;
                }
                const MeshBatch& p = mesh_batches_[a.draw.source_index];
                const MeshBatch& q = mesh_batches_[b.draw.source_index];
                return p.vertices == q.vertices && p.indices == q.indices &&
                       p.range.first == q.range.first && p.range.count == q.range.count &&
                       a.draw.pipeline == b.draw.pipeline && a.draw.bindings == b.draw.bindings &&
                       std::ranges::equal(
                           std::as_bytes(std::span<const MeshSurfaceUniforms>(&a.surface, 1)),
                           std::as_bytes(std::span<const MeshSurfaceUniforms>(&b.surface, 1)));
            };
            for (std::size_t mp_idx = 0; mp_idx < scene.mesh_passes.size(); ++mp_idx) {
                const MeshPass3D& mp = scene.mesh_passes[mp_idx];
                const bool has_depth = mp.depth_test || mp.depth_write;
                std::uint32_t target_w = scene_width_;
                std::uint32_t target_h = scene_height_;
                WGPUTextureFormat target_fmt = screen_fmt;
                if (mp.output >= 0) {
                    const CompositorTextureDesc& desc =
                        scene.effect_textures.at(static_cast<std::size_t>(mp.output));
                    const auto size = detail::compositor_texture_size(
                        desc, scene_width_, scene_height_, frame_width_, frame_height_);
                    target_w = size[0];
                    target_h = size[1];
                    target_fmt = compositor_gpu_format(desc.format);
                }
                std::vector<MeshDraw> effective_draws;
                std::vector<PassDrawMeta> pass_meta;
                for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                    const MeshDraw& draw = mesh_draws_[i];
                    if (draw.shadows == ShadowCasting::ShadowsOnly ||
                        (draw.layers & mp.layer_mask) == 0) {
                        continue;
                    }
                    const bool source_blended = draw.material.transparency == Transparency::Alpha;
                    if ((mp.queue == MeshPassQueue::Opaque && source_blended) ||
                        (mp.queue == MeshPassQueue::Transparent && !source_blended)) {
                        continue;
                    }
                    MeshDraw effective = draw;
                    if (mp.override_material.has_value()) {
                        effective.material = *mp.override_material;
                    }
                    if (mp.override_cull.has_value()) {
                        effective.material.cull = *mp.override_cull;
                    }
                    PassDrawMeta meta;
                    meta.draw.source_index = i;
                    meta.draw.cluster_job = mesh_batches_[i].cluster_job;
                    meta.draw.has_game_shader = effective.material.shader != ShaderId::None;
                    meta.draw.has_game_vertex =
                        meta.draw.has_game_shader &&
                        game_shaders_.at(effective.material.shader).vertex != nullptr;
                    auto pipe =
                        mesh_pipeline_for(target_fmt, effective.material, clustered, mp.depth_test,
                                          mp.depth_write, mp.depth_compare, has_depth);
                    if (!pipe) {
                        return pipe.error();
                    }
                    meta.draw.pipeline = pipe.value();
                    meta.surface = surface_uniforms(effective);
                    meta.draw.surface_at = uniforms_.add(meta.surface);
                    if (meta.draw.has_game_shader) {
                        SpatialUniforms game =
                            spatial_uniforms(scene, draw.transform, effective.material, target_w,
                                             target_h, draw.previous);
                        for (Mat4* matrix :
                             {&game.model, &game.view, &game.inv_view, &game.projection,
                              &game.inv_projection, &game.normal_model, &game.previous_model}) {
                            *matrix = transposed(*matrix);
                        }
                        meta.draw.game_at = uniforms_.add(game);
                        MeshInstanceUniforms instance = mesh_instance_uniforms(
                            draw.transform, effective.material, draw.previous);
                        instance.model = transposed(instance.model);
                        instance.normal_model = transposed(instance.normal_model);
                        instance.previous_model = transposed(instance.previous_model);
                        meta.draw.instance_at = uniforms_.add(instance);
                    }
                    if (mp.override_material.has_value()) {
                        const std::array<MaterialTexture, kMeshTextures> slots =
                            mesh_texture_slots(effective.material);
                        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
                            meta.draw.bindings.at(slot) =
                                binding(slots.at(slot).texture, slots.at(slot).repeat);
                        }
                    } else {
                        meta.draw.bindings = mesh_batches_[i].bindings;
                    }
                    if (mp.override_material.has_value() &&
                        detail::mesh_pass_needs_override_instance(draw.material, effective.material,
                                                                  !meta.draw.has_game_shader)) {
                        meta.draw.instance_index = mesh_draws_.size() + override_instances.size();
                        override_instances.push_back(
                            {.source_index = i, .material = effective.material});
                    } else {
                        meta.draw.instance_index = i;
                    }
                    effective_draws.push_back(effective);
                    pass_meta.push_back(meta);
                }
                if (pass_meta.empty()) {
                    continue;
                }
                const std::vector<std::size_t> local_order = mesh_draw_order(
                    std::span<const MeshDraw>(effective_draws), scene, [&](std::size_t idx) {
                        return mesh_batches_[pass_meta[idx].draw.source_index].bounds;
                    });
                MeshPassPlan& plan_out = at.mesh_pass_plans[mp_idx];
                plan_out.target_width = target_w;
                plan_out.target_height = target_h;
                std::vector<PassDrawMeta> sorted_meta;
                sorted_meta.reserve(local_order.size());
                plan_out.draws.reserve(local_order.size());
                plan_out.order.reserve(local_order.size());
                std::vector<std::size_t> pass_instance_order;
                pass_instance_order.reserve(local_order.size());
                for (const std::size_t local : local_order) {
                    const std::size_t draw_pos = plan_out.draws.size();
                    pass_instance_order.push_back(pass_meta[local].draw.instance_index);
                    plan_out.order.push_back(draw_pos);
                    plan_out.draws.push_back(pass_meta[local].draw);
                    sorted_meta.push_back(pass_meta[local]);
                }
                const auto base_order = static_cast<std::uint32_t>(at.order.size());
                const auto base_run = static_cast<std::uint32_t>(at.runs.size());
                const std::vector<CullRun> pass_runs = cull_runs(
                    plan_out.order,
                    [&](std::size_t a, std::size_t b) {
                        return same_pass_draw(sorted_meta[a], sorted_meta[b]);
                    },
                    0);
                for (CullRun run : pass_runs) {
                    run.first += base_order;
                    at.runs.push_back(run);
                }
                at.order.insert(at.order.end(), pass_instance_order.begin(),
                                pass_instance_order.end());
                plan_out.run_first = base_run;
                plan_out.run_count = static_cast<std::uint32_t>(pass_runs.size());
            }
        }
        const ShadowPlan* plan = shadow_plan_.has_value() ? &*shadow_plan_ : nullptr;
        at.cull_passes =
            static_cast<std::uint32_t>(1 + (plan != nullptr ? plan->passes.size() : 0));
        if (plan != nullptr) {
            at.shadow_ranges.resize(plan->passes.size());
            at.shadow_direct.resize(plan->passes.size());
            std::vector<std::size_t> shadow_order;
            shadow_order.reserve(mesh_draws_.size());
            for (std::size_t p = 0; p < plan->passes.size(); ++p) {
                const ShadowPass& pass = plan->passes[p];
                shadow_order.clear();
                for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                    const MeshDraw& draw = mesh_draws_[i];
                    const MeshBatch& batch = mesh_batches_[i];
                    if (!shadow_pass_eligible(pass, draw)) {
                        continue;
                    }
                    if (draw.material.shader != ShaderId::None ||
                        batch.cluster_job != kNoClusterJob) {
                        at.shadow_direct[p].push_back(i);
                        continue;
                    }
                    shadow_order.push_back(i);
                }
                if (shadow_order.empty()) {
                    continue;
                }
                std::ranges::sort(shadow_order, [&](std::size_t a, std::size_t b) {
                    const auto cull_a =
                        static_cast<std::uint8_t>(shadow_cull(pass, mesh_draws_[a]));
                    const auto cull_b =
                        static_cast<std::uint8_t>(shadow_cull(pass, mesh_draws_[b]));
                    if (cull_a != cull_b) {
                        return cull_a < cull_b;
                    }
                    const bool scissor_a = (surfaces[a].options[0] & kMeshAlphaScissor) != 0;
                    const bool scissor_b = (surfaces[b].options[0] & kMeshAlphaScissor) != 0;
                    if (scissor_a != scissor_b) {
                        return !scissor_a;
                    }
                    const auto addr = [](const void* pointer) {
                        return reinterpret_cast<std::uintptr_t>(pointer);
                    };
                    const MeshBatch& batch_a = mesh_batches_[a];
                    const MeshBatch& batch_b = mesh_batches_[b];
                    const auto key_a = std::tuple{static_cast<std::uint64_t>(mesh_draws_[a].mesh),
                                                  addr(batch_a.vertices), addr(batch_a.indices)};
                    const auto key_b = std::tuple{static_cast<std::uint64_t>(mesh_draws_[b].mesh),
                                                  addr(batch_b.vertices), addr(batch_b.indices)};
                    if (key_a != key_b) {
                        return key_a < key_b;
                    }
                    if (!scissor_a) {
                        return a < b;
                    }
                    const auto bind_a = std::tuple{addr(batch_a.bindings[0].first),
                                                   addr(batch_a.bindings[0].second)};
                    const auto bind_b = std::tuple{addr(batch_b.bindings[0].first),
                                                   addr(batch_b.bindings[0].second)};
                    if (bind_a != bind_b) {
                        return bind_a < bind_b;
                    }
                    const auto surface_a =
                        std::tuple{slash::bit_cast<std::uint32_t>(surfaces[a].albedo[3]),
                                   surfaces[a].options[0], surfaces[a].options[1]};
                    const auto surface_b =
                        std::tuple{slash::bit_cast<std::uint32_t>(surfaces[b].albedo[3]),
                                   surfaces[b].options[0], surfaces[b].options[1]};
                    return surface_a != surface_b ? surface_a < surface_b : a < b;
                });
                const auto base_order = static_cast<std::uint32_t>(at.order.size());
                const auto base_run = static_cast<std::uint32_t>(at.runs.size());
                const std::vector<CullRun> pass_runs = cull_runs(
                    shadow_order,
                    [&](std::size_t a, std::size_t b) {
                        return same_shadow_run(pass, a, b, surfaces);
                    },
                    static_cast<std::uint32_t>(1 + p));
                for (CullRun run : pass_runs) {
                    run.first += base_order;
                    at.runs.push_back(run);
                }
                at.order.insert(at.order.end(), shadow_order.begin(), shadow_order.end());
                at.shadow_ranges[p] = {.first = base_run,
                                       .count = static_cast<std::uint32_t>(pass_runs.size())};
            }
        }
        const std::size_t total_draws = mesh_draws_.size() + override_instances.size();
        const std::uint32_t high_water = persistent_slots_.high_water();
        const LodView lod_view =
            make_lod_view(frame_.scene->camera, frame_.scene->projection,
                          static_cast<float>(frame_width_), frame_.scene->mesh_lod_threshold);
        std::vector<std::uint32_t> active_slots;
        active_slots.reserve(total_draws);
        std::vector<std::array<std::uint32_t, 2>> draw_lod_meta;
        draw_lod_meta.reserve(total_draws);
        std::unordered_map<MeshId, std::array<std::uint32_t, 2>> mesh_lod_map;
        std::vector<std::uint32_t> lod_entry_words;
        std::uint32_t lod_entry_count = 0;
        std::vector<MeshInstanceUniforms> scratch_instances;
        std::vector<std::uint32_t> scratch_records;
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            const MeshDraw& draw = mesh_draws_[i];
            const MeshBatch& batch = mesh_batches_[i];
            std::array<std::uint32_t, 2> meta{0U, 1U};
            if (draw.mesh != MeshId::None) {
                const auto mapped = mesh_lod_map.find(draw.mesh);
                if (mapped != mesh_lod_map.end()) {
                    meta = mapped->second;
                } else {
                    const auto mesh_it = meshes_.find(draw.mesh);
                    if (mesh_it != meshes_.end()) {
                        const Mesh& mesh = mesh_it->second;
                        const auto lod_count = static_cast<std::uint32_t>(
                            std::min<std::size_t>(mesh.ranges.size(), kMaxMeshLods));
                        meta = {lod_entry_count, lod_count};
                        push_cull_lod_entry(lod_entry_words, mesh.ranges[0], 0.0F);
                        for (std::uint32_t l = 1U; l < lod_count; ++l) {
                            const float distance = (l - 1U) < mesh.lod_distances.size()
                                                       ? mesh.lod_distances[l - 1U]
                                                       : -1.0F;
                            push_cull_lod_entry(lod_entry_words, mesh.ranges[l], distance);
                        }
                        lod_entry_count += lod_count;
                        mesh_lod_map.emplace(draw.mesh, meta);
                    } else {
                        meta = {lod_entry_count, 1U};
                        push_cull_lod_entry(lod_entry_words, batch.range, 0.0F);
                        ++lod_entry_count;
                    }
                }
            } else {
                meta = {lod_entry_count, 1U};
                push_cull_lod_entry(lod_entry_words, batch.range, 0.0F);
                ++lod_entry_count;
            }
            if (at.hzb_active &&
                detail::ordinary_hzb_eligible(scene, draw, batch.cluster_job != kNoClusterJob)) {
                meta[1] |= kCullDrawHzbEligibleBit;
            }
            draw_lod_meta.push_back(meta);
            if (batch.persistent_slot != kNoSlot && batch.persistent_slot < high_water) {
                active_slots.push_back(batch.persistent_slot);
                continue;
            }
            const auto scratch_slot =
                high_water + static_cast<std::uint32_t>(scratch_instances.size());
            active_slots.push_back(scratch_slot);
            push_cull_record(
                scratch_records, draw.transform, batch.bounds, batch.lod_bias, batch.fixed_lod,
                draw.material.shader != ShaderId::None || batch.cluster_job != kNoClusterJob);
            push_instance(scratch_instances, draw.transform, draw.material, draw.previous);
        }
        for (const MeshPassOverrideInstance& extra : override_instances) {
            const MeshDraw& draw = mesh_draws_[extra.source_index];
            const MeshBatch& batch = mesh_batches_[extra.source_index];
            std::array<std::uint32_t, 2> extra_meta = draw_lod_meta[extra.source_index];
            extra_meta[1] &= ~kCullDrawHzbEligibleBit;
            draw_lod_meta.push_back(extra_meta);
            const auto scratch_slot =
                high_water + static_cast<std::uint32_t>(scratch_instances.size());
            active_slots.push_back(scratch_slot);
            push_cull_record(
                scratch_records, draw.transform, batch.bounds, batch.lod_bias, batch.fixed_lod,
                extra.material.shader != ShaderId::None || batch.cluster_job != kNoClusterJob);
            push_instance(scratch_instances, draw.transform, extra.material, draw.previous);
        }
        std::uint64_t total_args_64 = 0;
        std::uint64_t total_list_slots_64 = 0;
        for (CullRun& run : at.runs) {
            const std::array<std::uint32_t, 2> meta = run.count > 0U
                                                          ? draw_lod_meta[at.order[run.first]]
                                                          : std::array<std::uint32_t, 2>{0U, 1U};
            run.lod_offset = meta[0];
            run.lod_count = meta[1] & kCullDrawLodMask;
            run.arg_offset = static_cast<std::uint32_t>(total_args_64);
            run.list_offset = static_cast<std::uint32_t>(total_list_slots_64);
            total_args_64 += run.lod_count;
            total_list_slots_64 += std::uint64_t{run.count} * std::uint64_t{run.lod_count};
        }
        const auto scratch_count = static_cast<std::uint32_t>(scratch_instances.size());
        const std::uint64_t total_slots = std::uint64_t{high_water} + std::uint64_t{scratch_count};
        const std::uint64_t record_words = total_slots * kCullRecordWords;
        const std::uint64_t frame_words = (std::uint64_t{at.cull_passes} * kCullPassWords) +
                                          (std::uint64_t{lod_entry_count} * kCullLodEntryWords) +
                                          (at.runs.size() * kCullRunWords) + total_draws +
                                          (total_draws * 2U) + at.order.size();
        if (total_draws > std::numeric_limits<std::uint32_t>::max() ||
            at.runs.size() > std::numeric_limits<std::uint32_t>::max() ||
            at.order.size() > std::numeric_limits<std::uint32_t>::max() ||
            total_args_64 > std::numeric_limits<std::uint32_t>::max() ||
            total_list_slots_64 > std::numeric_limits<std::uint32_t>::max() ||
            total_slots * sizeof(MeshInstanceUniforms) > max_storage_binding_ ||
            frame_words * sizeof(std::uint32_t) > max_storage_binding_) {
            return Error{ErrorCode::InvalidArgument, "mesh culling dispatch exceeds GPU limits"};
        }
        const auto draws = static_cast<std::uint32_t>(total_draws);
        at.cull_draws = draws;
        const auto runs = static_cast<std::uint32_t>(at.runs.size());
        const auto total_args = static_cast<std::uint32_t>(total_args_64);
        const auto total_list_slots = static_cast<std::uint32_t>(total_list_slots_64);
        if (!cull_dispatch_fits(draws, at.cull_passes, runs, total_args, total_list_slots,
                                static_cast<std::size_t>(record_words),
                                static_cast<std::size_t>(frame_words))) {
            return Error{ErrorCode::InvalidArgument, "mesh culling dispatch exceeds GPU limits"};
        }
        std::vector<std::uint32_t> frame_data;
        frame_data.reserve(static_cast<std::size_t>(frame_words));
        push_cull_pass(frame_data, view_projection, false);
        if (plan != nullptr) {
            for (const ShadowPass& shadow : plan->passes) {
                push_cull_pass(frame_data,
                               multiply(shadow.uniforms.projection, shadow.uniforms.view), true);
            }
        }
        frame_data.insert(frame_data.end(), lod_entry_words.begin(), lod_entry_words.end());
        push_cull_runs(frame_data, at.runs, active_slots, draw_lod_meta, at.order);
        const std::uint64_t inst_bytes = total_slots * sizeof(MeshInstanceUniforms);
        const std::uint64_t rec_bytes = record_words * sizeof(std::uint32_t);
        auto rec_grew = reserve_storage(scene_cull_records_, rec_bytes,
                                        WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                        "WebGPU scene cull record buffer");
        if (!rec_grew) {
            return rec_grew.error();
        }
        auto inst_grew = reserve_storage(scene_instances_, inst_bytes,
                                         WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                         "WebGPU scene instance buffer");
        if (!inst_grew) {
            if (rec_grew.value() && high_water > 0U) {
                dirty_records_.mark(0, high_water);
            }
            return inst_grew.error();
        }
        const std::uint64_t frame_bytes = frame_data.size() * sizeof(std::uint32_t);
        auto frame_grew = reserve_storage(cull_frame_data_, frame_bytes,
                                          WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst,
                                          "WebGPU cull frame data buffer");
        if (!frame_grew) {
            if (rec_grew.value() && high_water > 0U) {
                dirty_records_.mark(0, high_water);
            }
            if (inst_grew.value() && high_water > 0U) {
                dirty_instances_.mark(0, high_water);
            }
            return frame_grew.error();
        }
        const std::vector<SlotSpan> inst_spans = dirty_instances_.flush(high_water);
        const std::vector<SlotSpan> rec_spans = dirty_records_.flush(high_water);
        std::vector<SlotSpan> union_spans = inst_spans;
        union_spans.insert(union_spans.end(), rec_spans.begin(), rec_spans.end());
        std::sort(union_spans.begin(), union_spans.end(),
                  [](const SlotSpan& a, const SlotSpan& b) { return a.start < b.start; });
        std::uint64_t uploaded_slots = 0;
        std::uint32_t prev_end = 0;
        for (const SlotSpan& span : union_spans) {
            const std::uint32_t end = span.start + span.count;
            if (end > prev_end) {
                uploaded_slots += end - std::max(span.start, prev_end);
                prev_end = end;
            }
        }
        stats_.scene_instance_uploads += uploaded_slots;
        upload_persistent_spans(scene_instances_, std::as_bytes(std::span(scene_instances_cpu_)),
                                static_cast<std::uint32_t>(sizeof(MeshInstanceUniforms)),
                                high_water, inst_spans, std::as_bytes(std::span(scratch_instances)),
                                inst_grew.value());
        upload_persistent_spans(
            scene_cull_records_, std::as_bytes(std::span(scene_records_cpu_)),
            static_cast<std::uint32_t>(kCullRecordWords * sizeof(std::uint32_t)), high_water,
            rec_spans, std::as_bytes(std::span(scratch_records)), rec_grew.value());
        if (!frame_data.empty()) {
            wgpuQueueWriteBuffer(queue_, cull_frame_data_.buffer, 0, frame_data.data(),
                                 static_cast<std::size_t>(frame_bytes));
        }
        bool grew = inst_grew.value() || frame_grew.value();
        const std::uint64_t outputs =
            cull_output_words_u64(draws, at.cull_passes, total_args, total_list_slots) *
            sizeof(std::uint32_t);
        auto outputs_grew = reserve_storage(cull_outputs_, outputs,
                                            WGPUBufferUsage_Storage | WGPUBufferUsage_Indirect,
                                            "WebGPU cull output buffer");
        if (!outputs_grew) {
            return outputs_grew.error();
        }
        grew = outputs_grew.value() || grew;
        if (mesh_instances_group_ == nullptr ||
            mesh_instances_group_instances_ != scene_instances_.buffer ||
            mesh_instances_group_cull_ != cull_outputs_.buffer) {
            release_mesh_instances_group();
            const std::array entries{
                buffer_entry(6, scene_instances_.buffer, scene_instances_.capacity),
                buffer_entry(7, cull_outputs_.buffer, cull_outputs_.capacity)};
            mesh_instances_group_ = bind_group(mesh_instances_layout_, entries);
            mesh_instances_group_instances_ = scene_instances_.buffer;
            mesh_instances_group_cull_ = cull_outputs_.buffer;
        }
        const std::uint32_t list = cull_list_at(draws, at.cull_passes, total_args);
        at.bases.reserve(total_args);
        for (const CullRun& run : at.runs) {
            for (std::uint32_t l = 0; l < run.lod_count; ++l) {
                at.bases.push_back(uniforms_.add(InstanceBaseUniforms{
                    .base = {list + run.list_offset + (l * run.count), 0, 0, 0}}));
            }
        }
        const bool use_prev_hzb = at.hzb != nullptr && at.hzb_active && any_ordinary_hzb_eligible &&
                                  at.hzb->primed &&
                                  at.hzb->buffers.at(at.hzb->last).buffer != nullptr;
        at.ordinary_hzb_pass2 = use_prev_hzb;
        for (std::uint32_t step = 0; step < at.cull.size(); ++step) {
            CullUniforms u{.counts = {draws, runs, at.cull_passes, step},
                           .offsets = {lod_entry_count, total_args, at.camera_runs,
                                       lod_view.orthogonal ? 1U : 0U},
                           .camera = {lod_view.camera_pos[0], lod_view.camera_pos[1],
                                      lod_view.camera_pos[2], lod_view.lod_scale}};
            if (use_prev_hzb) {
                u.hzb_vp = at.hzb->prev_jittered_vp;
                u.hzb_dims = {at.hzb->width, at.hzb->height, at.hzb->levels, 1U};
                u.hzb_offsets = at.hzb->offsets;
            }
            at.cull.at(step) = uniforms_.add(u);
        }
        if (use_prev_hzb) {
            for (std::uint32_t k = 0; k < at.cull_pass2.size(); ++k) {
                const CullUniforms u{
                    .counts = {draws, runs, at.cull_passes, k + 2U},
                    .offsets = {lod_entry_count, total_args, at.camera_runs,
                                lod_view.orthogonal ? 1U : 0U},
                    .camera = {lod_view.camera_pos[0], lod_view.camera_pos[1],
                               lod_view.camera_pos[2], lod_view.lod_scale},
                    .hzb_vp = drawn_view_projection,
                    .hzb_dims = {at.hzb->width, at.hzb->height, at.hzb->levels, 2U},
                    .hzb_offsets = at.hzb->offsets};
                at.cull_pass2.at(k) = uniforms_.add(u);
            }
        }
        return grew;
    }

    void release_hzb_buffers(HzbHistory& history) {
        cancel_hzb_pair(history);
        for (StorageBuffer& storage : history.buffers) {
            detach_buffer_watch(storage);
            if (storage.buffer != nullptr) {
                if (in_frame_) {
                    retire_buffer(storage.buffer);
                } else {
                    destroy_buffer(storage.buffer);
                }
                storage.buffer = nullptr;
            }
            storage.capacity = 0;
        }
        history.last = 0;
        history.width = 0;
        history.height = 0;
        history.levels = 0;
        history.offsets = {};
        history.primed = false;
    }

    HzbHistory* find_hzb_history(TextureId target) {
        for (auto& [id, history] : hzb_histories_) {
            if (id == target) {
                return history.get();
            }
        }
        return nullptr;
    }

    void forget_hzb_history(TextureId target) {
        const auto it = std::ranges::find_if(
            hzb_histories_, [&](const auto& entry) { return entry.first == target; });
        if (it == hzb_histories_.end()) {
            return;
        }
        if (it->second) {
            release_hzb_buffers(*it->second);
        }
        hzb_histories_.erase(it);
    }

    HzbHistory* prepare_hzb_history(TextureId target, std::uint32_t width, std::uint32_t height) {
        if (width == 0U || height == 0U) {
            return nullptr;
        }
        const std::uint64_t words = detail::hzb_pyramid_words(width, height);
        const std::uint64_t bytes = words * sizeof(float);
        if (words == 0U || bytes > max_buffer_ || bytes > max_storage_binding_ ||
            bytes > kMaxStorageBytes) {
            forget_hzb_history(target);
            return nullptr;
        }
        HzbHistory* found = find_hzb_history(target);
        if (found == nullptr) {
            auto made = std::make_unique<HzbHistory>();
            found = made.get();
            hzb_histories_.emplace_back(target, std::move(made));
        }
        const bool size_match = found->width == width && found->height == height;
        if (!size_match) {
            found->primed = false;
        }
        const bool ready =
            found->buffers[0].buffer != nullptr && found->buffers[1].buffer != nullptr &&
            found->buffers[0].capacity >= bytes && found->buffers[1].capacity >= bytes;
        if (ready) {
            if (found->pending_pair) {
                cancel_hzb_pair(*found);
            }
            if (!size_match) {
                found->last = 0;
                found->width = width;
                found->height = height;
                found->levels = detail::hzb_mip_levels(width, height);
                found->offsets = detail::hzb_level_offsets(width, height);
            }
            return found;
        }
        if (found->pending_pair) {
            if (found->pending_pair->width == width && found->pending_pair->height == height &&
                found->pending_pair->bytes >= bytes && !found->pending_pair->failed) {
                return nullptr;
            }
            cancel_hzb_pair(*found);
        }
        constexpr WGPUBufferUsage kHzbUsage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
        if (!can_wait_) {
            auto pair = std::make_shared<AsyncHzbPair>();
            pair->owner = this;
            pair->history = found;
            pair->bytes = bytes;
            pair->width = width;
            pair->height = height;
            pair->check_inline = true;
            const auto pop_noop = [&]() {
                WGPUPopErrorScopeCallbackInfo noop = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
                noop.mode = WGPUCallbackMode_AllowSpontaneous;
                noop.callback = [](WGPUPopErrorScopeStatus, WGPUErrorType, WGPUStringView, void*,
                                   void*) {};
                (void)wgpuDevicePopErrorScope(device_, noop);
            };
            const auto pop = [&](void* userdata) {
                WGPUPopErrorScopeCallbackInfo cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
                cb.mode = WGPUCallbackMode_AllowSpontaneous;
                cb.userdata1 = userdata;
                cb.callback = &on_async_hzb_pair;
                (void)wgpuDevicePopErrorScope(device_, cb);
            };
            wgpuDevicePushErrorScope(device_, WGPUErrorFilter_Validation);
            wgpuDevicePushErrorScope(device_, WGPUErrorFilter_OutOfMemory);
            pair->buffers[0] = create_buffer(kHzbUsage, bytes);
            if (pair->buffers[0] == nullptr) {
                pop_noop();
                pop_noop();
                return nullptr;
            }
            wgpuDevicePushErrorScope(device_, WGPUErrorFilter_Validation);
            wgpuDevicePushErrorScope(device_, WGPUErrorFilter_OutOfMemory);
            pair->buffers[1] = create_buffer(kHzbUsage, bytes);
            if (pair->buffers[1] == nullptr) {
                pop_noop();
                pop_noop();
                pop_noop();
                pop_noop();
                destroy_buffer(std::exchange(pair->buffers[0], nullptr));
                return nullptr;
            }
            for (int k = 0; k < 4; ++k) {
                pop(new std::shared_ptr<AsyncHzbPair>(pair));
            }
            pair->check_inline = false;
            if (pair->failed) {
                pair->cancelled = true;
                pair->history = nullptr;
                for (WGPUBuffer& buffer : pair->buffers) {
                    if (buffer != nullptr) {
                        destroy_buffer(std::exchange(buffer, nullptr));
                    }
                }
                log::warn(
                    "allocating WebGPU HZB pyramid buffers failed; staying in single-pass",
                    {{"error", pair->error.empty() ? "WebGPU error scope failed" : pair->error}});
                return nullptr;
            }
            if (pair->remaining == 0) {
                release_hzb_buffers(*found);
                for (std::size_t idx = 0; idx < 2; ++idx) {
                    found->buffers.at(idx).buffer = std::exchange(pair->buffers.at(idx), nullptr);
                    found->buffers.at(idx).capacity = bytes;
                }
                found->last = 0;
                found->width = width;
                found->height = height;
                found->levels = detail::hzb_mip_levels(width, height);
                found->offsets = detail::hzb_level_offsets(width, height);
                found->primed = false;
                return found;
            }
            found->pending_pair = pair;
            active_hzb_pairs_.push_back(pair);
            return nullptr;
        }
        auto b0 = create_validated_buffer(kHzbUsage, bytes, "WebGPU HZB pyramid buffer");
        auto b1 = b0 ? create_validated_buffer(kHzbUsage, bytes, "WebGPU HZB pyramid buffer")
                     : Result<WGPUBuffer>(b0.error());
        if (!b0 || !b1) {
            if (b0 && b0.value() != nullptr) {
                destroy_buffer(b0.value());
            }
            if (b1 && b1.value() != nullptr) {
                destroy_buffer(b1.value());
            }
            const std::string err = !b0 ? b0.error().message : b1.error().message;
            log::warn("allocating WebGPU HZB pyramid buffers failed; staying in single-pass",
                      {{"error", err}});
            forget_hzb_history(target);
            return nullptr;
        }
        release_hzb_buffers(*found);
        found->buffers[0].buffer = b0.value();
        found->buffers[0].capacity = bytes;
        found->buffers[1].buffer = b1.value();
        found->buffers[1].capacity = bytes;
        found->last = 0;
        found->width = width;
        found->height = height;
        found->levels = detail::hzb_mip_levels(width, height);
        found->offsets = detail::hzb_level_offsets(width, height);
        found->primed = false;
        return found;
    }

    void ensure_compute_pipeline(WGPUComputePipeline& pipeline, bool& failed,
                                 std::shared_ptr<AsyncClusterPipeline>& async_state,
                                 std::string_view wgsl, WGPUPipelineLayout layout,
                                 std::string_view label) {
        if (pipeline != nullptr || failed) {
            return;
        }
        if (!can_wait_) {
            if (!async_state) {
                async_state = std::make_shared<AsyncClusterPipeline>();
                wgpuDevicePushErrorScope(device_, WGPUErrorFilter_Validation);
                WGPUShaderModule mod = create_module(wgsl);
                auto* pop_state = new std::shared_ptr<AsyncClusterPipeline>(async_state);
                WGPUPopErrorScopeCallbackInfo pop_cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
                pop_cb.mode = WGPUCallbackMode_AllowSpontaneous;
                pop_cb.userdata1 = pop_state;
                pop_cb.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type,
                                     WGPUStringView text, void* userdata1, void* /*userdata2*/) {
                    std::unique_ptr<std::shared_ptr<AsyncClusterPipeline>> holder(
                        static_cast<std::shared_ptr<AsyncClusterPipeline>*>(userdata1));
                    AsyncClusterPipeline& s = **holder;
                    if (!s.alive) {
                        return;
                    }
                    s.module_checked = true;
                    if (status != WGPUPopErrorScopeStatus_Success ||
                        type != WGPUErrorType_NoError) {
                        s.failed = true;
                        if (s.error.empty()) {
                            s.error = view_string(text);
                        }
                        if (s.pipeline != nullptr) {
                            wgpuComputePipelineRelease(std::exchange(s.pipeline, nullptr));
                        }
                    }
                };
                (void)wgpuDevicePopErrorScope(device_, pop_cb);
                if (mod == nullptr) {
                    async_state->failed = true;
                    async_state->pipeline_done = true;
                    failed = true;
                    log::warn("creating WebGPU compute shader module failed",
                              {{"stage", std::string(label)}});
                } else {
                    async_state->module = mod;
                    WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
                    info.layout = layout;
                    info.compute.module = mod;
                    info.compute.entryPoint = text_view("cs_main");
                    auto* cb_state = new std::shared_ptr<AsyncClusterPipeline>(async_state);
                    WGPUCreateComputePipelineAsyncCallbackInfo async_cb =
                        WGPU_CREATE_COMPUTE_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
                    async_cb.mode = WGPUCallbackMode_AllowSpontaneous;
                    async_cb.userdata1 = cb_state;
                    async_cb.callback = [](WGPUCreatePipelineAsyncStatus status,
                                           WGPUComputePipeline created, WGPUStringView message,
                                           void* userdata1, void* /*userdata2*/) {
                        std::unique_ptr<std::shared_ptr<AsyncClusterPipeline>> holder(
                            static_cast<std::shared_ptr<AsyncClusterPipeline>*>(userdata1));
                        AsyncClusterPipeline& s = **holder;
                        if (s.module != nullptr) {
                            wgpuShaderModuleRelease(std::exchange(s.module, nullptr));
                        }
                        s.pipeline_done = true;
                        if (!s.alive || s.failed ||
                            status != WGPUCreatePipelineAsyncStatus_Success || created == nullptr) {
                            if (created != nullptr) {
                                wgpuComputePipelineRelease(created);
                            }
                            if (s.alive && !s.failed) {
                                s.failed = true;
                                s.error = view_string(message);
                            }
                            return;
                        }
                        s.pipeline = created;
                    };
                    (void)wgpuDeviceCreateComputePipelineAsync(device_, &info, async_cb);
                }
            }
            if (async_state) {
                if (async_state->failed) {
                    if (async_state->pipeline != nullptr) {
                        wgpuComputePipelineRelease(std::exchange(async_state->pipeline, nullptr));
                    }
                    failed = true;
                    log::warn("creating WebGPU compute pipeline failed",
                              {{"stage", std::string(label)}, {"error", async_state->error}});
                } else if (async_state->module_checked && async_state->pipeline_done &&
                           async_state->pipeline != nullptr) {
                    pipeline = std::exchange(async_state->pipeline, nullptr);
                }
            }
            return;
        }
        wgpuDevicePushErrorScope(device_, WGPUErrorFilter_Validation);
        WGPUShaderModule mod = create_module(wgsl);
        WGPUComputePipeline created = nullptr;
        if (mod != nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = layout;
            info.compute.module = mod;
            info.compute.entryPoint = text_view("cs_main");
            created = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        const ScopeResult popped = pop_error_scope_sync();
        if (mod != nullptr && created != nullptr && popped.type == WGPUErrorType_NoError) {
            pipeline = created;
            wgpuShaderModuleRelease(mod);
        } else {
            if (created != nullptr) {
                wgpuComputePipelineRelease(created);
            }
            if (mod != nullptr) {
                wgpuShaderModuleRelease(mod);
            }
            failed = true;
            log::warn("creating WebGPU compute pipeline failed",
                      {{"stage", std::string(label)}, {"error", popped.message}});
        }
    }

    void prepare_hzb(MeshUniforms& at, bool any_cluster_hzb_eligible,
                     bool any_ordinary_hzb_eligible) {
        at.hzb = nullptr;
        at.hzb_active = false;
        at.ordinary_hzb_pass2 = false;
        at.any_cluster_hzb_pass2 = false;
        at.any_hzb_pass2 = false;
        at.hzb_levels = 0;
        if (!cluster_jobs_.empty()) {
            ensure_compute_pipeline(cluster_cull_pipeline_, cluster_cull_pipeline_failed_,
                                    cluster_cull_async_, joined(shaders::kClusterCullComputeWgsl),
                                    pipeline_layouts_.at(kClusterCullLayout), "cluster cull");
        }
        const bool target_alive =
            frame_.target == TextureId::None || textures_.contains(frame_.target);
        const bool any_hzb_eligible = any_cluster_hzb_eligible || any_ordinary_hzb_eligible;
        const bool capture = frame_.scene && frame_.scene->capture;
        const bool hzb_disallowed = !frame_.scene || capture ||
                                    frame_.scene->path_trace.has_value() ||
                                    scene_uses_ray_tracing(*frame_.scene) ||
                                    uses_sdfgi(*frame_.scene) || !target_alive || !any_hzb_eligible;
        HzbHistory* hzb = nullptr;
        if (!capture) {
            if (hzb_disallowed) {
                forget_hzb_history(frame_.target);
            } else {
                ensure_compute_pipeline(hzb_pipeline_, hzb_pipeline_failed_, hzb_async_,
                                        joined(shaders::kHzbComputeWgsl),
                                        pipeline_layouts_.at(kHzbLayout), "hzb pyramid");
                if (hzb_pipeline_ != nullptr &&
                    (any_ordinary_hzb_eligible || cluster_cull_pipeline_ != nullptr)) {
                    hzb = prepare_hzb_history(frame_.target, scene_width_, scene_height_);
                    if (hzb != nullptr && hzb->primed &&
                        hzb->origin_revision != frame_.scene->hzb_origin_revision) {
                        hzb->primed = false;
                    }
                }
            }
        }
        const bool hzb_active = hzb != nullptr && hzb_pipeline_ != nullptr;
        at.hzb = hzb;
        at.hzb_active = hzb_active;
        if (hzb_active) {
            at.hzb_levels = hzb->levels;
            for (std::uint32_t level = 0; level < hzb->levels; ++level) {
                const detail::HzbUniforms u =
                    level == 0U ? detail::make_hzb_copy_uniforms(hzb->width, hzb->height)
                                : detail::make_hzb_reduce_uniforms(hzb->width, hzb->height,
                                                                   hzb->offsets, level);
                at.hzb_uniforms.at(level) = uniforms_.add(u);
            }
        }
    }

    void prepare_cluster_cull(MeshUniforms& at, const Mat4& curr_vp) {
        cluster_cull_ready_ = false;
        cluster_cull_error_.reset();
        at.cluster_cull.clear();
        at.cluster_cull_pass2.clear();
        at.any_cluster_hzb_pass2 = false;
        if (cluster_jobs_.empty()) {
            return;
        }
        const std::uint64_t scratch_bytes =
            std::uint64_t{cluster_scratch_words_} * sizeof(std::uint32_t);
        const std::uint64_t index_bytes =
            std::uint64_t{std::max<std::uint32_t>(cluster_out_indices_, 1U)} *
            sizeof(std::uint32_t);
        std::optional<Error> first_error;
        const auto check_room = [&](const Result<bool>& room) {
            if (first_error.has_value()) {
                return;
            }
            if (!room) {
                first_error = room.error();
            }
        };
        check_room(reserve_storage(cluster_scratch_, scratch_bytes,
                                   WGPUBufferUsage_Storage | WGPUBufferUsage_Indirect |
                                       WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc,
                                   "WebGPU cluster scratch buffer"));
        check_room(reserve_storage(cluster_indices_, index_bytes,
                                   WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst |
                                       WGPUBufferUsage_Storage,
                                   "WebGPU cluster index buffer"));
        check_room(reserve_storage(cluster_indices_stage_, index_bytes,
                                   WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc,
                                   "WebGPU cluster index stage buffer"));
        if (first_error.has_value()) {
            cluster_cull_error_ = std::move(*first_error);
            return;
        }
        if (cluster_scratch_.buffer == nullptr || cluster_scratch_.capacity < scratch_bytes ||
            cluster_indices_.buffer == nullptr || cluster_indices_.capacity < index_bytes ||
            cluster_indices_stage_.buffer == nullptr ||
            cluster_indices_stage_.capacity < index_bytes) {
            cluster_cull_error_ = make_error(ErrorCode::PlatformFailure,
                                             "allocating WebGPU cluster culling buffers failed");
            return;
        }
        HzbHistory* hzb = at.hzb;
        const bool hzb_active = at.hzb_active && cluster_cull_pipeline_ != nullptr;
        const bool use_prev_hzb =
            hzb_active && hzb->primed && hzb->buffers.at(hzb->last).buffer != nullptr;
        at.cluster_cull.reserve(cluster_jobs_.size());
        at.cluster_cull_pass2.reserve(cluster_jobs_.size());
        for (ClusterCullJob& job : cluster_jobs_) {
            const bool job_hzb = use_prev_hzb && job.hzb_eligible;
            job.hzb_pass2_ran = job_hzb;
            if (job_hzb) {
                at.any_cluster_hzb_pass2 = true;
            }
            std::array<std::uint32_t, 4> offsets{};
            for (std::uint32_t phase = 0; phase < 4; ++phase) {
                detail::ClusterCullUniforms u = job.uniforms;
                if (job_hzb) {
                    detail::set_cluster_cull_hzb(u, 1U, job.previous, hzb->prev_jittered_vp,
                                                 hzb->width, hzb->height, hzb->levels, hzb->offsets,
                                                 job.vis2_index_base);
                } else {
                    u.plane_info[2] = job.vis2_index_base;
                }
                u.counts[2] = phase;
                offsets.at(phase) = uniforms_.add(u);
            }
            at.cluster_cull.push_back(offsets);
            std::array<std::uint32_t, 3> pass2_offsets{};
            if (job_hzb) {
                for (std::uint32_t k = 0; k < 3; ++k) {
                    detail::ClusterCullUniforms u = job.uniforms;
                    detail::set_cluster_cull_hzb(u, 2U, job.transform, curr_vp, hzb->width,
                                                 hzb->height, hzb->levels, hzb->offsets,
                                                 job.vis2_index_base);
                    u.counts[2] = k + 1U;
                    pass2_offsets.at(k) = uniforms_.add(u);
                }
            }
            at.cluster_cull_pass2.push_back(pass2_offsets);
        }
        cluster_cull_ready_ = true;
    }

    WGPUBindGroup make_cluster_input_group(const ClusterCullJob& job, WGPUBuffer hzb_buffer,
                                           std::uint64_t hzb_size) {
        const std::array entries{buffer_entry(0, job.groups_buf, job.groups_bytes),
                                 buffer_entry(1, job.clusters_buf, job.clusters_bytes),
                                 buffer_entry(2, job.source_indices_buf, job.src_indices_bytes),
                                 buffer_entry(3, hzb_buffer, hzb_size)};
        return bind_group(cluster_cull_inputs_layout_, entries);
    }

    void encode_hzb(WGPUCommandEncoder encoder, const MeshUniforms& at, HzbHistory& hzb,
                    WGPUTextureView depth_view) {
        if (hzb_pipeline_ == nullptr || depth_view == nullptr) {
            return;
        }
        const StorageBuffer& curr = hzb.buffers.at(1 - hzb.last);
        if (curr.buffer == nullptr) {
            return;
        }
        WGPUBindGroupEntry depth_entry_bg = WGPU_BIND_GROUP_ENTRY_INIT;
        depth_entry_bg.binding = 0;
        depth_entry_bg.textureView = depth_view;
        const std::array depth_entries{depth_entry_bg};
        WGPUBindGroup depth_group = bind_group(hzb_depth_layout_, depth_entries);
        const std::array output_entries{buffer_entry(0, curr.buffer, curr.capacity)};
        WGPUBindGroup output_group = bind_group(hzb_output_layout_, output_entries);
        for (std::uint32_t level = 0; level < at.hzb_levels; ++level) {
            const auto size = detail::hzb_level_size(hzb.width, hzb.height, level);
            WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
            wgpuComputePassEncoderSetPipeline(compute, hzb_pipeline_);
            wgpuComputePassEncoderSetBindGroup(compute, 0, depth_group, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 1, output_group, 0, nullptr);
            wgpuComputePassEncoderSetBindGroup(compute, 2, hzb_uniforms_group_, 1,
                                               &at.hzb_uniforms.at(level));
            wgpuComputePassEncoderDispatchWorkgroups(compute, detail::hzb_dispatch_groups(size[0]),
                                                     detail::hzb_dispatch_groups(size[1]), 1);
            wgpuComputePassEncoderEnd(compute);
            wgpuComputePassEncoderRelease(compute);
        }
        wgpuBindGroupRelease(output_group);
        wgpuBindGroupRelease(depth_group);
    }

    void encode_cluster_cull(WGPUCommandEncoder encoder, const MeshUniforms& at) {
        if (cluster_jobs_.empty() || !cluster_cull_ready_) {
            return;
        }
        if (cluster_cull_pipeline_ == nullptr) {
            if (at.hzb != nullptr) {
                at.hzb->primed = false;
            }
            std::vector<std::uint32_t> scratch(cluster_scratch_words_, 0U);
            std::vector<std::uint32_t> out_indices(
                std::max<std::uint32_t>(cluster_out_indices_, 1U), 0U);
            for (ClusterCullJob& job : cluster_jobs_) {
                job.hzb_pass2_ran = false;
                if (!job.fallback) {
                    continue;
                }
                detail::ClusterCullUniforms local_u = job.uniforms;
                const std::uint32_t local_vis_base = job.write_cut ? job.out_index_capacity : 0U;
                local_u.bases[0] = 0U;
                local_u.bases[1] = local_vis_base;
                local_u.bases[3] = 0U;
                const detail::ClusterCullOutput result =
                    detail::cull_clusters(job.fallback->groups, job.fallback->clusters,
                                          job.fallback->source_indices, local_u);
                job.cpu_feedback = result.group_feedback;
                if (job.shadows != ShadowCasting::ShadowsOnly) {
                    stats_.clusters_drawn += result.clusters_drawn;
                    stats_.clusters_culled += result.clusters_culled;
                    stats_.triangles += result.vis_args[0] / 3U;
                    if (job.write_cut && result.clusters_culled > 0U) {
                        stats_.triangles += result.cut_args[0] / 3U;
                    }
                }
                const std::size_t job_words =
                    detail::cluster_scratch_words(job.uniforms.counts[0], job.uniforms.counts[1]);
                std::copy_n(result.scratch.begin(), job_words,
                            scratch.begin() + static_cast<std::ptrdiff_t>(job.scratch_base));
                scratch.at(job.scratch_base + 2U) = job.cut_index_base;
                scratch.at(job.scratch_base + detail::kClusterArgsWords + 2U) = job.vis_index_base;
                scratch.at(job.scratch_base + (2U * detail::kClusterArgsWords) + 2U) =
                    job.vis2_index_base;
                if (job.write_cut && job.out_index_capacity > 0U) {
                    std::copy_n(result.out_indices.begin(), result.cut_args[0],
                                out_indices.begin() +
                                    static_cast<std::ptrdiff_t>(job.cut_index_base));
                }
                if (job.out_index_capacity > 0U) {
                    std::copy_n(
                        result.out_indices.begin() + static_cast<std::ptrdiff_t>(local_vis_base),
                        result.vis_args[0],
                        out_indices.begin() + static_cast<std::ptrdiff_t>(job.vis_index_base));
                }
            }
            wgpuQueueWriteBuffer(queue_, cluster_scratch_.buffer, 0, scratch.data(),
                                 scratch.size() * sizeof(std::uint32_t));
            wgpuQueueWriteBuffer(queue_, cluster_indices_.buffer, 0, out_indices.data(),
                                 out_indices.size() * sizeof(std::uint32_t));
            return;
        }
        const std::array output_entries{
            buffer_entry(0, cluster_scratch_.buffer, cluster_scratch_.capacity),
            buffer_entry(1, cluster_indices_stage_.buffer, cluster_indices_stage_.capacity)};
        WGPUBindGroup outputs = bind_group(cluster_cull_outputs_layout_, output_entries);
        for (std::size_t j = 0; j < cluster_jobs_.size(); ++j) {
            const ClusterCullJob& job = cluster_jobs_[j];
            WGPUBindGroup hzb_input = nullptr;
            if (job.hzb_pass2_ran && at.hzb != nullptr) {
                const StorageBuffer& prev = at.hzb->buffers.at(at.hzb->last);
                hzb_input = make_cluster_input_group(job, prev.buffer, prev.capacity);
            }
            WGPUBindGroup input = hzb_input != nullptr ? hzb_input : job.input_group;
            for (std::uint32_t phase = 0; phase < 4; ++phase) {
                WGPUComputePassEncoder compute =
                    wgpuCommandEncoderBeginComputePass(encoder, nullptr);
                wgpuComputePassEncoderSetPipeline(compute, cluster_cull_pipeline_);
                wgpuComputePassEncoderSetBindGroup(compute, 0, input, 0, nullptr);
                wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
                wgpuComputePassEncoderSetBindGroup(compute, 2, cluster_cull_uniforms_group_, 1,
                                                   &at.cluster_cull[j].at(phase));
                std::uint32_t groups_x = 1U;
                if (phase == 0U) {
                    groups_x = detail::cluster_cull_groups(job.uniforms.counts[0]);
                } else if (phase == 1U || phase == 3U) {
                    groups_x = detail::cluster_cull_groups(job.uniforms.counts[1]);
                }
                wgpuComputePassEncoderDispatchWorkgroups(compute, groups_x, 1, 1);
                wgpuComputePassEncoderEnd(compute);
                wgpuComputePassEncoderRelease(compute);
            }
            if (hzb_input != nullptr) {
                wgpuBindGroupRelease(hzb_input);
            }
        }
        wgpuBindGroupRelease(outputs);
        if (cluster_out_indices_ > 0U) {
            wgpuCommandEncoderCopyBufferToBuffer(
                encoder, cluster_indices_stage_.buffer, 0, cluster_indices_.buffer, 0,
                std::uint64_t{cluster_out_indices_} * sizeof(std::uint32_t));
        }
    }

    void prepare_cluster_shadow_cull(MeshUniforms& at, const ShadowPlan& plan,
                                     const Scene3D& scene) {
        cluster_shadow_jobs_.clear();
        cluster_shadow_assignments_.clear();
        cluster_shadow_scratch_words_ = 0;
        cluster_shadow_out_indices_ = 0;
        cluster_shadow_cull_ready_ = false;
        at.cluster_shadow_cull.clear();
        if (plan.passes.empty() || cluster_jobs_.empty()) {
            return;
        }
        cluster_shadow_assignments_.assign(
            plan.passes.size(), std::vector<std::size_t>(mesh_draws_.size(), kNoClusterJob));
        const std::uint64_t limit =
            std::min<std::uint64_t>(max_storage_binding_bytes_, detail::kMaxClusterImmutableBytes);
        const std::uint64_t max_words = limit / sizeof(std::uint32_t);
        std::vector<std::optional<detail::ClusterShadowScale>> scales(cluster_jobs_.size());
        std::vector<std::pair<detail::ClusterShadowCutKey, std::size_t>> cut_keys;
        for (std::size_t p = 0; p < plan.passes.size(); ++p) {
            const ShadowPass& pass = plan.passes[p];
            const std::array<float, 3>* origin = pass.positional && pass.light < scene.lights.size()
                                                     ? &scene.lights[pass.light].position
                                                     : nullptr;
            for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                const MeshBatch& batch = mesh_batches_[i];
                if (batch.cluster_job == kNoClusterJob) {
                    continue;
                }
                const MeshDraw& draw = mesh_draws_[i];
                if (!shadow_pass_draws(pass, draw, batch.bounds)) {
                    continue;
                }
                const ClusterCullJob& job = cluster_jobs_[batch.cluster_job];
                detail::ClusterShadowView view;
                if (job.game_vertex) {
                    view.fallback = detail::ClusterShadowFallback::VertexDisplacement;
                } else {
                    auto& cached_scale = scales[batch.cluster_job];
                    if (!cached_scale.has_value()) {
                        cached_scale.emplace(detail::analyze_cluster_shadow_scale(job.transform));
                    }
                    if (cached_scale.has_value()) {
                        view = detail::derive_cluster_shadow_view(
                            pass, draw, job.threshold, origin, p, job.max_extent, &*cached_scale);
                    }
                }
                const detail::ClusterShadowCutKey key = detail::make_cluster_shadow_cut_key(
                    static_cast<std::uint64_t>(job.mesh), pass.light, job.page_revision, view,
                    batch.cluster_job);
                std::size_t found = kNoClusterJob;
                for (const auto& [existing_key, existing_idx] : cut_keys) {
                    if (existing_key == key) {
                        found = existing_idx;
                        break;
                    }
                }
                if (found != kNoClusterJob) {
                    cluster_shadow_assignments_[p][i] = found;
                    continue;
                }
                const std::uint32_t scratch_words =
                    detail::cluster_scratch_words(job.group_count, job.cluster_count);
                const std::uint64_t new_scratch_words =
                    static_cast<std::uint64_t>(cluster_shadow_scratch_words_) + scratch_words;
                const std::uint64_t new_out_indices =
                    static_cast<std::uint64_t>(cluster_shadow_out_indices_) +
                    job.out_index_capacity;
                if (new_scratch_words > max_words || new_out_indices > max_words) {
                    continue;
                }
                const std::uint32_t scratch_base = cluster_shadow_scratch_words_;
                const std::uint32_t cut_index_base = cluster_shadow_out_indices_;
                const std::size_t idx = cluster_shadow_jobs_.size();
                cluster_shadow_jobs_.push_back({
                    .mesh = job.mesh,
                    .page_revision = job.page_revision,
                    .group_count = job.group_count,
                    .input_group = job.input_group,
                    .fallback = job.fallback,
                    .cpu_feedback = {},
                    .uniforms = detail::make_cluster_shadow_cull_uniforms(
                        job.group_count, job.cluster_count, job.out_index_capacity, cut_index_base,
                        scratch_base, job.max_extent, view),
                    .scratch_base = scratch_base,
                    .cut_index_base = cut_index_base,
                    .out_index_capacity = job.out_index_capacity,
                    .cut_args_byte_offset = detail::cluster_cut_args_at(scratch_base) *
                                            static_cast<std::uint32_t>(sizeof(std::uint32_t)),
                });
                cluster_shadow_scratch_words_ = static_cast<std::uint32_t>(new_scratch_words);
                cluster_shadow_out_indices_ = static_cast<std::uint32_t>(new_out_indices);
                cut_keys.emplace_back(key, idx);
                cluster_shadow_assignments_[p][i] = idx;
            }
        }
        if (cluster_shadow_jobs_.empty()) {
            return;
        }
        const std::uint64_t scratch_bytes =
            std::uint64_t{cluster_shadow_scratch_words_} * sizeof(std::uint32_t);
        const std::uint64_t index_bytes =
            std::max<std::uint64_t>(cluster_shadow_out_indices_, 1U) * sizeof(std::uint32_t);
        const auto r1 = reserve_storage(cluster_shadow_scratch_, scratch_bytes,
                                        WGPUBufferUsage_Storage | WGPUBufferUsage_Indirect |
                                            WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
        const auto r2 = reserve_storage(cluster_shadow_indices_, index_bytes,
                                        WGPUBufferUsage_Index | WGPUBufferUsage_Storage |
                                            WGPUBufferUsage_CopyDst);
        const auto r3 = reserve_storage(cluster_shadow_indices_stage_, index_bytes,
                                        WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
        if (!r1 || !r2 || !r3 || cluster_shadow_scratch_.buffer == nullptr ||
            cluster_shadow_scratch_.capacity < scratch_bytes ||
            cluster_shadow_indices_.buffer == nullptr ||
            cluster_shadow_indices_.capacity < index_bytes ||
            cluster_shadow_indices_stage_.buffer == nullptr ||
            cluster_shadow_indices_stage_.capacity < index_bytes) {
            log::warn("allocating cluster shadow cull buffers failed");
            return;
        }
        at.cluster_shadow_cull.reserve(cluster_shadow_jobs_.size());
        for (const ClusterShadowJob& job : cluster_shadow_jobs_) {
            std::array<std::uint32_t, 4> phases{};
            for (std::uint32_t phase = 0; phase < 4; ++phase) {
                detail::ClusterCullUniforms u = job.uniforms;
                u.counts[2] = phase;
                phases.at(phase) = uniforms_.add(u);
            }
            at.cluster_shadow_cull.push_back(phases);
        }
        cluster_shadow_cull_ready_ = true;
    }

    void encode_cluster_shadow_cull(WGPUCommandEncoder encoder, const MeshUniforms& at) {
        if (cluster_shadow_jobs_.empty() || !cluster_shadow_cull_ready_) {
            return;
        }
        if (cluster_cull_pipeline_ == nullptr) {
            std::vector<std::uint32_t> scratch(cluster_shadow_scratch_words_, 0U);
            std::vector<std::uint32_t> out_indices(
                std::max<std::uint32_t>(cluster_shadow_out_indices_, 1U), 0U);
            for (ClusterShadowJob& job : cluster_shadow_jobs_) {
                if (!job.fallback) {
                    continue;
                }
                detail::ClusterCullUniforms local_u = job.uniforms;
                local_u.bases[0] = 0U;
                local_u.bases[1] = 0U;
                local_u.bases[3] = 0U;
                const detail::ClusterCullOutput result =
                    detail::cull_clusters(job.fallback->groups, job.fallback->clusters,
                                          job.fallback->source_indices, local_u);
                job.cpu_feedback = result.group_feedback;
                const std::size_t job_words =
                    detail::cluster_scratch_words(job.uniforms.counts[0], job.uniforms.counts[1]);
                std::copy_n(result.scratch.begin(), job_words,
                            scratch.begin() + static_cast<std::ptrdiff_t>(job.scratch_base));
                scratch.at(job.scratch_base + 2U) = job.cut_index_base;
                if (job.out_index_capacity > 0U && result.cut_args[0] > 0U) {
                    std::copy_n(result.out_indices.begin(), result.cut_args[0],
                                out_indices.begin() +
                                    static_cast<std::ptrdiff_t>(job.cut_index_base));
                }
            }
            wgpuQueueWriteBuffer(queue_, cluster_shadow_scratch_.buffer, 0, scratch.data(),
                                 scratch.size() * sizeof(std::uint32_t));
            wgpuQueueWriteBuffer(queue_, cluster_shadow_indices_.buffer, 0, out_indices.data(),
                                 out_indices.size() * sizeof(std::uint32_t));
            return;
        }
        const std::array output_entries{
            buffer_entry(0, cluster_shadow_scratch_.buffer, cluster_shadow_scratch_.capacity),
            buffer_entry(1, cluster_shadow_indices_stage_.buffer,
                         cluster_shadow_indices_stage_.capacity)};
        WGPUBindGroup outputs = bind_group(cluster_cull_outputs_layout_, output_entries);
        for (std::size_t j = 0; j < cluster_shadow_jobs_.size(); ++j) {
            const ClusterShadowJob& job = cluster_shadow_jobs_[j];
            for (std::uint32_t phase = 0; phase < 4; ++phase) {
                WGPUComputePassEncoder compute =
                    wgpuCommandEncoderBeginComputePass(encoder, nullptr);
                wgpuComputePassEncoderSetPipeline(compute, cluster_cull_pipeline_);
                wgpuComputePassEncoderSetBindGroup(compute, 0, job.input_group, 0, nullptr);
                wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
                wgpuComputePassEncoderSetBindGroup(compute, 2, cluster_cull_uniforms_group_, 1,
                                                   &at.cluster_shadow_cull[j].at(phase));
                std::uint32_t groups_x = 1U;
                if (phase == 0U) {
                    groups_x = detail::cluster_cull_groups(job.uniforms.counts[0]);
                } else if (phase == 1U || phase == 3U) {
                    groups_x = detail::cluster_cull_groups(job.uniforms.counts[1]);
                }
                wgpuComputePassEncoderDispatchWorkgroups(compute, groups_x, 1, 1);
                wgpuComputePassEncoderEnd(compute);
                wgpuComputePassEncoderRelease(compute);
            }
        }
        wgpuBindGroupRelease(outputs);
        if (cluster_shadow_out_indices_ > 0U) {
            wgpuCommandEncoderCopyBufferToBuffer(
                encoder, cluster_shadow_indices_stage_.buffer, 0, cluster_shadow_indices_.buffer, 0,
                std::uint64_t{cluster_shadow_out_indices_} * sizeof(std::uint32_t));
        }
    }

    void encode_cluster_cull_pass2(WGPUCommandEncoder encoder, const MeshUniforms& at,
                                   const HzbHistory& hzb) {
        if (cluster_cull_pipeline_ == nullptr || !cluster_cull_ready_) {
            return;
        }
        const StorageBuffer& curr = hzb.buffers.at(1 - hzb.last);
        if (curr.buffer == nullptr) {
            return;
        }
        const std::array output_entries{
            buffer_entry(0, cluster_scratch_.buffer, cluster_scratch_.capacity),
            buffer_entry(1, cluster_indices_stage_.buffer, cluster_indices_stage_.capacity)};
        WGPUBindGroup outputs = bind_group(cluster_cull_outputs_layout_, output_entries);
        for (std::size_t j = 0; j < cluster_jobs_.size(); ++j) {
            const ClusterCullJob& job = cluster_jobs_[j];
            if (!job.hzb_pass2_ran) {
                continue;
            }
            WGPUBindGroup input = make_cluster_input_group(job, curr.buffer, curr.capacity);
            for (std::uint32_t k = 0; k < 3; ++k) {
                const std::uint32_t phase = k + 1U;
                WGPUComputePassEncoder compute =
                    wgpuCommandEncoderBeginComputePass(encoder, nullptr);
                wgpuComputePassEncoderSetPipeline(compute, cluster_cull_pipeline_);
                wgpuComputePassEncoderSetBindGroup(compute, 0, input, 0, nullptr);
                wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
                wgpuComputePassEncoderSetBindGroup(compute, 2, cluster_cull_uniforms_group_, 1,
                                                   &at.cluster_cull_pass2[j].at(k));
                std::uint32_t groups_x = 1U;
                if (phase == 1U || phase == 3U) {
                    groups_x = detail::cluster_cull_groups(job.uniforms.counts[1]);
                }
                wgpuComputePassEncoderDispatchWorkgroups(compute, groups_x, 1, 1);
                wgpuComputePassEncoderEnd(compute);
                wgpuComputePassEncoderRelease(compute);
            }
            wgpuBindGroupRelease(input);
        }
        wgpuBindGroupRelease(outputs);
        for (const ClusterCullJob& job : cluster_jobs_) {
            if (!job.hzb_pass2_ran || job.out_index_capacity == 0U) {
                continue;
            }
            const std::uint64_t byte_offset =
                std::uint64_t{job.vis_index_base} * sizeof(std::uint32_t);
            const std::uint64_t byte_size =
                std::uint64_t{job.out_index_capacity} * sizeof(std::uint32_t);
            wgpuCommandEncoderCopyBufferToBuffer(encoder, cluster_indices_stage_.buffer,
                                                 byte_offset, cluster_indices_.buffer, byte_offset,
                                                 byte_size);
        }
    }

    Result<void> encode_cull(WGPUCommandEncoder encoder, const MeshUniforms& at) {
        if (at.runs.empty()) {
            return {};
        }
        if (cull_pipeline_ == nullptr) {
            WGPUComputePipelineDescriptor info = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            info.layout = pipeline_layouts_.at(kCullLayout);
            info.compute.module = module(kCullModule, joined(shaders::kMeshCullComputeWgsl));
            info.compute.entryPoint = text_view("cs_main");
            cull_pipeline_ = wgpuDeviceCreateComputePipeline(device_, &info);
        }
        if (cull_pipeline_ == nullptr || scene_cull_records_.buffer == nullptr ||
            cull_frame_data_.buffer == nullptr || scene_instances_.buffer == nullptr ||
            cull_uniforms_group_ == nullptr || cull_outputs_.buffer == nullptr) {
            return make_error(ErrorCode::PlatformFailure, "preparing WebGPU mesh culling failed");
        }
        const std::uint32_t draws = at.cull_draws;
        const auto runs = static_cast<std::uint32_t>(at.runs.size());
        const std::array<std::uint32_t, 2> groups_x{cull_groups(draws), cull_groups(runs)};
        const std::array<std::uint32_t, 2> groups_y{at.cull_passes, 1U};
        if (groups_x[0] > kCullMaxGroups || groups_x[1] > kCullMaxGroups ||
            groups_y[0] > kCullMaxGroups) {
            return make_error(ErrorCode::InvalidArgument,
                              "mesh culling dispatch exceeds GPU limits");
        }
        const bool use_prev_hzb = at.ordinary_hzb_pass2 && at.hzb != nullptr &&
                                  at.hzb->buffers.at(at.hzb->last).buffer != nullptr;
        const WGPUBuffer inactive = cluster_jobs_.empty() ? mesh_batches_.front().indices
                                                          : cluster_jobs_.front().groups_buf;
        const WGPUBuffer hzb_buf =
            use_prev_hzb ? at.hzb->buffers.at(at.hzb->last).buffer : inactive;
        if (!detail::valid_cull_pyramid_binding(hzb_buf, scene_cull_records_.buffer,
                                                cull_frame_data_.buffer, scene_instances_.buffer,
                                                cull_outputs_.buffer)) {
            return make_error(ErrorCode::PlatformFailure,
                              "invalid WebGPU mesh culling depth pyramid binding");
        }
        const std::uint64_t hzb_size =
            use_prev_hzb ? at.hzb->buffers.at(at.hzb->last).capacity : sizeof(float);
        const std::array input_entries{
            buffer_entry(0, scene_cull_records_.buffer, scene_cull_records_.capacity),
            buffer_entry(1, cull_frame_data_.buffer, cull_frame_data_.capacity),
            buffer_entry(2, scene_instances_.buffer, scene_instances_.capacity),
            buffer_entry(3, hzb_buf, hzb_size)};
        WGPUBindGroup inputs = bind_group(cull_inputs_layout_, input_entries);
        const std::array output_entries{
            buffer_entry(0, cull_outputs_.buffer, cull_outputs_.capacity)};
        WGPUBindGroup output = bind_group(skin_output_layout_, output_entries);
        if (inputs == nullptr || output == nullptr) {
            if (inputs != nullptr) {
                wgpuBindGroupRelease(inputs);
            }
            if (output != nullptr) {
                wgpuBindGroupRelease(output);
            }
            return make_error(ErrorCode::PlatformFailure,
                              "binding WebGPU mesh culling buffers failed");
        }
        WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(compute, cull_pipeline_);
        wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
        wgpuComputePassEncoderSetBindGroup(compute, 1, output, 0, nullptr);
        for (std::size_t step = 0; step < at.cull.size(); ++step) {
            if (groups_x.at(step) == 0 || groups_y.at(step) == 0) {
                continue;
            }
            wgpuComputePassEncoderSetBindGroup(compute, 2, cull_uniforms_group_, 1,
                                               &at.cull.at(step));
            wgpuComputePassEncoderDispatchWorkgroups(compute, groups_x.at(step), groups_y.at(step),
                                                     1);
        }
        wgpuComputePassEncoderEnd(compute);
        wgpuComputePassEncoderRelease(compute);
        wgpuBindGroupRelease(inputs);
        wgpuBindGroupRelease(output);
        return {};
    }

    void encode_mesh_cull_pass2(WGPUCommandEncoder encoder, const MeshUniforms& at,
                                const HzbHistory& hzb) {
        if (!at.ordinary_hzb_pass2 || cull_pipeline_ == nullptr ||
            scene_cull_records_.buffer == nullptr || cull_frame_data_.buffer == nullptr ||
            scene_instances_.buffer == nullptr || cull_outputs_.buffer == nullptr) {
            return;
        }
        const StorageBuffer& curr = hzb.buffers.at(1 - hzb.last);
        if (curr.buffer == nullptr) {
            return;
        }
        const std::array<std::uint32_t, 2> groups_x{cull_groups(at.cull_draws),
                                                    cull_groups(at.camera_runs)};
        if (groups_x[0] > kCullMaxGroups || groups_x[1] > kCullMaxGroups) {
            return;
        }
        const std::array input_entries{
            buffer_entry(0, scene_cull_records_.buffer, scene_cull_records_.capacity),
            buffer_entry(1, cull_frame_data_.buffer, cull_frame_data_.capacity),
            buffer_entry(2, scene_instances_.buffer, scene_instances_.capacity),
            buffer_entry(3, curr.buffer, curr.capacity)};
        WGPUBindGroup inputs = bind_group(cull_inputs_layout_, input_entries);
        const std::array output_entries{
            buffer_entry(0, cull_outputs_.buffer, cull_outputs_.capacity)};
        WGPUBindGroup output = bind_group(skin_output_layout_, output_entries);
        WGPUComputePassEncoder compute = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(compute, cull_pipeline_);
        wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
        wgpuComputePassEncoderSetBindGroup(compute, 1, output, 0, nullptr);
        for (std::size_t k = 0; k < at.cull_pass2.size(); ++k) {
            if (groups_x.at(k) == 0U) {
                continue;
            }
            wgpuComputePassEncoderSetBindGroup(compute, 2, cull_uniforms_group_, 1,
                                               &at.cull_pass2.at(k));
            wgpuComputePassEncoderDispatchWorkgroups(compute, groups_x.at(k), 1, 1);
        }
        wgpuComputePassEncoderEnd(compute);
        wgpuComputePassEncoderRelease(compute);
        wgpuBindGroupRelease(inputs);
        wgpuBindGroupRelease(output);
    }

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

    WGPURenderPipeline game_prepass(ShaderId game, CullMode cull, MeshPass pass) const {
        for (const MeshPipeline& made : mesh_pipelines_) {
            if (made.game == game && made.cull == cull && made.pass == pass) {
                return made.pipeline;
            }
        }
        return nullptr;
    }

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

    void release_pass_texture(GpuTexture& texture) {
        if (texture.texture != nullptr) {
            forget_texture_groups(texture.view);
            pending_textures_.push_back(std::exchange(texture, {}));
        }
    }

    enum class VisSetupState : std::uint8_t { Pending, Ready, Failed };

    enum class VisPipelineKind : std::uint8_t {
        Write,
        Resolve,
        ResolveMotion,
        Material,
        MeshBlend,
    };

    struct VisErrorResult {
        bool ok = false;
        std::string message;
    };

    struct AsyncVisBuffer {
        bool alive = true;
        bool cancelled = false;
        bool failed = false;
        bool check_inline = false;
        int remaining = static_cast<int>(kErrorFilters.size());
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        WebGpuDevice* owner = nullptr;
        WGPUTexture texture = nullptr;
        WGPUTextureView view = nullptr;
        std::string error;
    };

    struct AsyncVisPipeline {
        bool alive = true;
        bool cancelled = false;
        bool failed = false;
        bool check_inline = false;
        VisPipelineKind kind = VisPipelineKind::Write;
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
        int module_scopes_remaining = 0;
        int pipelines_remaining = 0;
        WebGpuDevice* owner = nullptr;
        WGPUShaderModule vs = nullptr;
        WGPUShaderModule fs = nullptr;
        std::array<WGPURenderPipeline, 3> pipelines{};
        std::size_t pipeline_count = 1;
        std::string stage;
        std::string error;
    };

    struct AsyncVisPipelineSlot {
        std::shared_ptr<AsyncVisPipeline> request;
        std::size_t index = 0;
    };

    void pop_vis_error_scopes_noop(std::size_t count = kErrorFilters.size()) {
        for (std::size_t i = 0; i < count; ++i) {
            WGPUPopErrorScopeCallbackInfo noop = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
            noop.mode = WGPUCallbackMode_AllowSpontaneous;
            noop.callback = [](WGPUPopErrorScopeStatus, WGPUErrorType, WGPUStringView, void*,
                               void*) {};
            (void)wgpuDevicePopErrorScope(device_, noop);
        }
    }

    VisErrorResult pop_vis_error_scopes_sync(std::string_view label) {
        bool ok = true;
        std::string message;
        for (std::size_t i = 0; i < kErrorFilters.size(); ++i) {
            const ScopeResult popped = pop_error_scope_sync();
            if (popped.type != WGPUErrorType_NoError) {
                ok = false;
                const std::string text =
                    popped.message.empty() ? std::string(label) + " failed" : popped.message;
                message += (message.empty() ? "" : "; ") + text;
            }
        }
        return {.ok = ok, .message = std::move(message)};
    }

    static void destroy_vis_buffer_handles(WGPUTexture& texture, WGPUTextureView& view) {
        if (view != nullptr) {
            wgpuTextureViewRelease(std::exchange(view, nullptr));
        }
        if (texture != nullptr) {
            wgpuTextureDestroy(texture);
            wgpuTextureRelease(std::exchange(texture, nullptr));
        }
    }

    void retire_or_destroy_vis_handles(WGPUTexture& texture, WGPUTextureView& view) {
        if (view != nullptr) {
            forget_texture_groups(view);
        }
        if (texture != nullptr && view != nullptr && in_frame_) {
            pending_textures_.push_back(GpuTexture{.texture = std::exchange(texture, nullptr),
                                                   .view = std::exchange(view, nullptr),
                                                   .filter = Filter::Nearest});
            return;
        }
        destroy_vis_buffer_handles(texture, view);
    }

    void retire_or_release_vis_pipeline(WGPURenderPipeline pipeline) {
        if (pipeline == nullptr) {
            return;
        }
        if (in_frame_) {
            pending_pipelines_.push_back(pipeline);
        } else {
            wgpuRenderPipelineRelease(pipeline);
        }
    }

    void retire_or_release_vis_module(WGPUShaderModule mod) {
        if (mod == nullptr) {
            return;
        }
        if (in_frame_) {
            pending_modules_.push_back(mod);
        } else {
            wgpuShaderModuleRelease(mod);
        }
    }

    void release_async_vis_pipeline_handles(AsyncVisPipeline& req) {
        for (WGPURenderPipeline& pipeline : req.pipelines) {
            if (pipeline != nullptr) {
                retire_or_release_vis_pipeline(std::exchange(pipeline, nullptr));
            }
        }
        if (req.vs != nullptr) {
            retire_or_release_vis_module(std::exchange(req.vs, nullptr));
        }
        if (req.fs != nullptr) {
            retire_or_release_vis_module(std::exchange(req.fs, nullptr));
        }
    }

    void cancel_vis_buffer() {
        std::shared_ptr<AsyncVisBuffer> req = std::exchange(pending_vis_buffer_, nullptr);
        if (!req) {
            return;
        }
        req->alive = false;
        req->cancelled = true;
        req->owner = nullptr;
        retire_or_destroy_vis_handles(req->texture, req->view);
    }

    void cancel_vis_async() {
        cancel_vis_buffer();
        auto pending = std::exchange(pending_vis_pipelines_, {});
        for (const std::shared_ptr<AsyncVisPipeline>& req : pending) {
            if (!req) {
                continue;
            }
            req->alive = false;
            req->cancelled = true;
            req->owner = nullptr;
            release_async_vis_pipeline_handles(*req);
        }
    }

    void release_vis_buffer_only() {
        if (vis_buffer_.texture != nullptr || vis_buffer_.view != nullptr) {
            retire_or_destroy_vis_handles(vis_buffer_.texture, vis_buffer_.view);
            vis_buffer_ = {};
        }
        vis_buffer_width_ = 0;
        vis_buffer_height_ = 0;
    }

    void release_vis_buffer() {
        cancel_vis_buffer();
        release_vis_buffer_only();
    }

    void release_vis_resources() {
        cancel_vis_async();
        release_vis_buffer_only();
        for (WGPURenderPipeline& pipeline : vis_write_pipelines_) {
            if (pipeline != nullptr) {
                retire_or_release_vis_pipeline(std::exchange(pipeline, nullptr));
            }
        }
        for (const auto& [format, pipeline] : vis_material_pipelines_) {
            (void)format;
            if (pipeline != nullptr) {
                retire_or_release_vis_pipeline(pipeline);
            }
        }
        vis_material_pipelines_.clear();
        for (WGPURenderPipeline* pipeline :
             {&vis_resolve_pipeline_, &vis_resolve_motion_pipeline_, &vis_mesh_blend_pipeline_}) {
            if (*pipeline != nullptr) {
                retire_or_release_vis_pipeline(std::exchange(*pipeline, nullptr));
            }
        }
        for (const std::size_t index :
             {kVisWriteVertexModule, kVisWriteFragmentModule, kVisResolveVertexModule,
              kVisResolveFragmentModule, kVisResolveMotionFragmentModule,
              kVisMaterialFragmentModule, kVisMeshBlendFragmentModule}) {
            WGPUShaderModule& slot = modules_.at(index);
            if (slot != nullptr) {
                retire_or_release_vis_module(std::exchange(slot, nullptr));
            }
        }
    }

    void disable_vis(std::string_view reason) {
        if (vis_pipelines_failed_) {
            return;
        }
        vis_pipelines_failed_ = true;
        release_vis_resources();
        if (reason.empty()) {
            log::warn("visibility buffer setup failed; using forward clustered path");
        } else {
            log::warn("visibility buffer setup failed; using forward clustered path",
                      {{"error", std::string(reason)}});
        }
    }

    void commit_vis_pipeline(AsyncVisPipeline& req) {
        switch (req.kind) {
        case VisPipelineKind::Write:
            for (std::size_t idx = 0; idx < 3; ++idx) {
                if (vis_write_pipelines_.at(idx) != nullptr) {
                    retire_or_release_vis_pipeline(
                        std::exchange(vis_write_pipelines_.at(idx), nullptr));
                }
                vis_write_pipelines_.at(idx) = std::exchange(req.pipelines.at(idx), nullptr);
            }
            break;
        case VisPipelineKind::Resolve:
            if (vis_resolve_pipeline_ != nullptr) {
                retire_or_release_vis_pipeline(std::exchange(vis_resolve_pipeline_, nullptr));
            }
            vis_resolve_pipeline_ = std::exchange(req.pipelines[0], nullptr);
            break;
        case VisPipelineKind::ResolveMotion:
            if (vis_resolve_motion_pipeline_ != nullptr) {
                retire_or_release_vis_pipeline(
                    std::exchange(vis_resolve_motion_pipeline_, nullptr));
            }
            vis_resolve_motion_pipeline_ = std::exchange(req.pipelines[0], nullptr);
            break;
        case VisPipelineKind::Material:
            for (const auto& [made_format, existing] : vis_material_pipelines_) {
                (void)existing;
                if (made_format == req.format) {
                    retire_or_release_vis_pipeline(std::exchange(req.pipelines[0], nullptr));
                    return;
                }
            }
            vis_material_pipelines_.emplace_back(req.format,
                                                 std::exchange(req.pipelines[0], nullptr));
            break;
        case VisPipelineKind::MeshBlend:
            if (vis_mesh_blend_pipeline_ != nullptr) {
                retire_or_release_vis_pipeline(std::exchange(vis_mesh_blend_pipeline_, nullptr));
            }
            vis_mesh_blend_pipeline_ = std::exchange(req.pipelines[0], nullptr);
            break;
        }
    }

    static void on_async_vis_buffer(WGPUPopErrorScopeStatus status, WGPUErrorType type,
                                    WGPUStringView text, void* userdata1, void* /*userdata2*/) {
        std::unique_ptr<std::shared_ptr<AsyncVisBuffer>> holder(
            static_cast<std::shared_ptr<AsyncVisBuffer>*>(userdata1));
        AsyncVisBuffer& req = **holder;
        if (status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError) {
            req.failed = true;
            if (req.error.empty()) {
                req.error = view_string(text);
            }
        }
        --req.remaining;
        if (!req.alive || req.cancelled || req.owner == nullptr) {
            if (req.remaining == 0) {
                destroy_vis_buffer_handles(req.texture, req.view);
            }
            return;
        }
        if (req.check_inline) {
            return;
        }
        WebGpuDevice* owner = req.owner;
        if (req.failed) {
            req.cancelled = true;
            req.owner = nullptr;
            if (owner->pending_vis_buffer_ == *holder) {
                owner->pending_vis_buffer_.reset();
            }
            owner->retire_or_destroy_vis_handles(req.texture, req.view);
            owner->disable_vis(req.error.empty() ? "creating visibility buffer failed" : req.error);
            return;
        }
        if (req.remaining != 0) {
            return;
        }
        if (owner->pending_vis_buffer_ == *holder) {
            owner->pending_vis_buffer_.reset();
        }
        if (owner->vis_pipelines_failed_) {
            owner->retire_or_destroy_vis_handles(req.texture, req.view);
            return;
        }
        owner->release_vis_buffer_only();
        owner->vis_buffer_ = {.texture = std::exchange(req.texture, nullptr),
                              .view = std::exchange(req.view, nullptr),
                              .filter = Filter::Nearest};
        owner->vis_buffer_width_ = req.width;
        owner->vis_buffer_height_ = req.height;
    }

    static void on_async_vis_pipeline_module(WGPUPopErrorScopeStatus status, WGPUErrorType type,
                                             WGPUStringView text, void* userdata1,
                                             void* /*userdata2*/) {
        std::unique_ptr<std::shared_ptr<AsyncVisPipeline>> holder(
            static_cast<std::shared_ptr<AsyncVisPipeline>*>(userdata1));
        AsyncVisPipeline& req = **holder;
        if (status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError) {
            req.failed = true;
            if (req.error.empty()) {
                req.error = view_string(text);
            }
        }
        --req.module_scopes_remaining;
        if (!req.alive || req.cancelled || req.owner == nullptr) {
            return;
        }
        if (req.check_inline) {
            return;
        }
        if (req.failed) {
            req.cancelled = true;
            WebGpuDevice* owner = std::exchange(req.owner, nullptr);
            std::erase(owner->pending_vis_pipelines_, *holder);
            owner->release_async_vis_pipeline_handles(req);
            owner->disable_vis(req.error.empty() ? "creating " + req.stage + " failed" : req.error);
            return;
        }
        if (req.module_scopes_remaining != 0 || req.pipelines_remaining != 0) {
            return;
        }
        WebGpuDevice* owner = std::exchange(req.owner, nullptr);
        std::erase(owner->pending_vis_pipelines_, *holder);
        if (owner->vis_pipelines_failed_) {
            owner->release_async_vis_pipeline_handles(req);
            return;
        }
        owner->commit_vis_pipeline(req);
    }

    static void on_async_vis_pipeline_ready(WGPUCreatePipelineAsyncStatus status,
                                            WGPURenderPipeline created, WGPUStringView message,
                                            void* userdata1, void* /*userdata2*/) {
        std::unique_ptr<AsyncVisPipelineSlot> slot(static_cast<AsyncVisPipelineSlot*>(userdata1));
        const std::shared_ptr<AsyncVisPipeline> request = slot->request;
        AsyncVisPipeline& req = *request;
        --req.pipelines_remaining;
        if (!req.alive || req.cancelled || req.owner == nullptr) {
            if (created != nullptr) {
                wgpuRenderPipelineRelease(created);
            }
            if (req.pipelines_remaining == 0) {
                if (req.vs != nullptr) {
                    wgpuShaderModuleRelease(std::exchange(req.vs, nullptr));
                }
                if (req.fs != nullptr) {
                    wgpuShaderModuleRelease(std::exchange(req.fs, nullptr));
                }
            }
            return;
        }
        if (status != WGPUCreatePipelineAsyncStatus_Success || created == nullptr) {
            if (created != nullptr) {
                wgpuRenderPipelineRelease(created);
            }
            req.failed = true;
            if (req.error.empty()) {
                req.error = view_string(message);
            }
        } else {
            req.pipelines.at(slot->index) = created;
        }
        if (req.pipelines_remaining == 0) {
            if (req.vs != nullptr) {
                req.owner->retire_or_release_vis_module(std::exchange(req.vs, nullptr));
            }
            if (req.fs != nullptr) {
                req.owner->retire_or_release_vis_module(std::exchange(req.fs, nullptr));
            }
        }
        if (req.check_inline) {
            return;
        }
        if (req.failed) {
            req.cancelled = true;
            WebGpuDevice* owner = std::exchange(req.owner, nullptr);
            std::erase(owner->pending_vis_pipelines_, request);
            owner->release_async_vis_pipeline_handles(req);
            owner->disable_vis(req.error.empty() ? "creating " + req.stage + " failed" : req.error);
            return;
        }
        if (req.module_scopes_remaining != 0 || req.pipelines_remaining != 0) {
            return;
        }
        WebGpuDevice* owner = std::exchange(req.owner, nullptr);
        std::erase(owner->pending_vis_pipelines_, request);
        if (owner->vis_pipelines_failed_) {
            owner->release_async_vis_pipeline_handles(req);
            return;
        }
        owner->commit_vis_pipeline(req);
    }

    WGPUShaderModule create_vis_module_sync(std::size_t index, std::string_view wgsl,
                                            std::string_view label) {
        WGPUShaderModule& slot = modules_.at(index);
        if (slot != nullptr) {
            return slot;
        }
        push_error_scopes();
        WGPUShaderModule mod = create_module(wgsl, label);
        const VisErrorResult checked = pop_vis_error_scopes_sync(label);
        if (mod == nullptr || !checked.ok) {
            if (mod != nullptr) {
                wgpuShaderModuleRelease(mod);
            }
            log::warn("creating WebGPU visibility shader module failed",
                      {{"stage", std::string(label)}, {"error", checked.message}});
            return nullptr;
        }
        slot = mod;
        return slot;
    }

    [[nodiscard]] bool wait_for_visibility() const {
#ifdef SLASH_RENDER_TEST_HOOKS
        return can_wait_ && !force_async_visibility;
#else
        return can_wait_;
#endif
    }

    VisSetupState ensure_vis_buffer(std::uint32_t width, std::uint32_t height) {
        if (vis_buffer_.texture != nullptr && vis_buffer_.view != nullptr &&
            vis_buffer_width_ == width && vis_buffer_height_ == height) {
            return VisSetupState::Ready;
        }
        if (!wait_for_visibility() && pending_vis_buffer_) {
            if (!pending_vis_buffer_->cancelled && !pending_vis_buffer_->failed &&
                pending_vis_buffer_->width == width && pending_vis_buffer_->height == height) {
                return VisSetupState::Pending;
            }
        }
        release_vis_buffer();
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        info.size = {.width = width, .height = height, .depthOrArrayLayers = 1};
        info.format = kVisBufferFormat;
        info.mipLevelCount = 1;
        if (!wait_for_visibility()) {
            auto req = std::make_shared<AsyncVisBuffer>();
            req->owner = this;
            req->width = width;
            req->height = height;
            req->check_inline = true;
            push_error_scopes();
            req->texture = wgpuDeviceCreateTexture(device_, &info);
            req->view =
                req->texture != nullptr ? wgpuTextureCreateView(req->texture, nullptr) : nullptr;
            if (req->texture == nullptr || req->view == nullptr) {
                pop_vis_error_scopes_noop();
                retire_or_destroy_vis_handles(req->texture, req->view);
                log::warn("creating WebGPU visibility buffer failed");
                return VisSetupState::Failed;
            }
            for (std::size_t i = 0; i < kErrorFilters.size(); ++i) {
                WGPUPopErrorScopeCallbackInfo cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
                cb.mode = WGPUCallbackMode_AllowSpontaneous;
                cb.userdata1 = new std::shared_ptr<AsyncVisBuffer>(req);
                cb.callback = &on_async_vis_buffer;
                (void)wgpuDevicePopErrorScope(device_, cb);
            }
            req->check_inline = false;
            if (req->failed) {
                req->cancelled = true;
                req->owner = nullptr;
                retire_or_destroy_vis_handles(req->texture, req->view);
                log::warn("creating WebGPU visibility buffer failed", {{"error", req->error}});
                return VisSetupState::Failed;
            }
            if (req->remaining == 0) {
                vis_buffer_ = {.texture = std::exchange(req->texture, nullptr),
                               .view = std::exchange(req->view, nullptr),
                               .filter = Filter::Nearest};
                vis_buffer_width_ = width;
                vis_buffer_height_ = height;
                return VisSetupState::Ready;
            }
            pending_vis_buffer_ = req;
            return VisSetupState::Pending;
        }
        push_error_scopes();
        WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
        WGPUTextureView view =
            texture != nullptr ? wgpuTextureCreateView(texture, nullptr) : nullptr;
        const VisErrorResult checked = pop_vis_error_scopes_sync("visibility buffer");
        if (texture == nullptr || view == nullptr || !checked.ok) {
            destroy_vis_buffer_handles(texture, view);
            log::warn("creating WebGPU visibility buffer failed", {{"error", checked.message}});
            return VisSetupState::Failed;
        }
        vis_buffer_ = {.texture = texture, .view = view, .filter = Filter::Nearest};
        vis_buffer_width_ = width;
        vis_buffer_height_ = height;
        return VisSetupState::Ready;
    }

    VisSetupState start_vis_pipeline_async(VisPipelineKind kind, WGPUTextureFormat format,
                                           WGPUPipelineLayout layout, std::string_view vs_wgsl,
                                           std::string_view fs_wgsl,
                                           std::span<const WGPUColorTargetState> colors,
                                           bool is_write, std::string_view label) {
        for (const std::shared_ptr<AsyncVisPipeline>& existing : pending_vis_pipelines_) {
            if (existing && !existing->cancelled && existing->kind == kind &&
                existing->format == format) {
                return existing->failed ? VisSetupState::Failed : VisSetupState::Pending;
            }
        }
        auto req = std::make_shared<AsyncVisPipeline>();
        req->owner = this;
        req->kind = kind;
        req->format = format;
        req->pipeline_count = is_write ? 3 : 1;
        req->stage = std::string(label);
        req->check_inline = true;
        push_error_scopes();
        req->vs =
            create_module(vs_wgsl, is_write ? "visibility write vertex" : "visibility vertex");
        req->fs = req->vs != nullptr ? create_module(fs_wgsl, label) : nullptr;
        if (req->vs == nullptr || req->fs == nullptr) {
            pop_vis_error_scopes_noop();
            release_async_vis_pipeline_handles(*req);
            log::warn("creating WebGPU visibility shader module failed",
                      {{"stage", std::string(label)}});
            return VisSetupState::Failed;
        }
        req->module_scopes_remaining = static_cast<int>(kErrorFilters.size());
        for (std::size_t i = 0; i < kErrorFilters.size(); ++i) {
            WGPUPopErrorScopeCallbackInfo cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
            cb.mode = WGPUCallbackMode_AllowSpontaneous;
            cb.userdata1 = new std::shared_ptr<AsyncVisPipeline>(req);
            cb.callback = &on_async_vis_pipeline_module;
            (void)wgpuDevicePopErrorScope(device_, cb);
        }
        if (req->failed) {
            req->cancelled = true;
            req->owner = nullptr;
            release_async_vis_pipeline_handles(*req);
            log::warn("creating WebGPU visibility shader module failed",
                      {{"stage", std::string(label)}, {"error", req->error}});
            return VisSetupState::Failed;
        }
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = req->fs;
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = colors.size();
        fragment.targets = colors.data();
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_True;
        depth.depthCompare = WGPUCompareFunction_Greater;
        static constexpr std::array<CullMode, 3> kWriteCulls{CullMode::Back, CullMode::Front,
                                                             CullMode::Disabled};
        req->pipelines_remaining = static_cast<int>(req->pipeline_count);
        for (std::size_t idx = 0; idx < req->pipeline_count; ++idx) {
            WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
            info.label = text_view(label);
            info.layout = layout;
            info.vertex.module = req->vs;
            info.vertex.entryPoint = text_view("vs_main");
            info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
            if (is_write) {
                info.primitive.frontFace = WGPUFrontFace_CW;
                info.primitive.cullMode = gpu_cull(kWriteCulls.at(idx));
                info.depthStencil = &depth;
            } else {
                info.primitive.cullMode = WGPUCullMode_None;
            }
            info.fragment = &fragment;
            WGPUCreateRenderPipelineAsyncCallbackInfo async_cb =
                WGPU_CREATE_RENDER_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
            async_cb.mode = WGPUCallbackMode_AllowSpontaneous;
            async_cb.userdata1 = new AsyncVisPipelineSlot{.request = req, .index = idx};
            async_cb.callback = &on_async_vis_pipeline_ready;
            (void)wgpuDeviceCreateRenderPipelineAsync(device_, &info, async_cb);
        }
        req->check_inline = false;
        if (req->failed) {
            req->cancelled = true;
            req->owner = nullptr;
            release_async_vis_pipeline_handles(*req);
            log::warn("creating WebGPU visibility render pipeline failed",
                      {{"stage", std::string(label)}, {"error", req->error}});
            return VisSetupState::Failed;
        }
        if (req->module_scopes_remaining == 0 && req->pipelines_remaining == 0) {
            if (req->vs != nullptr) {
                retire_or_release_vis_module(std::exchange(req->vs, nullptr));
            }
            if (req->fs != nullptr) {
                retire_or_release_vis_module(std::exchange(req->fs, nullptr));
            }
            commit_vis_pipeline(*req);
            return VisSetupState::Ready;
        }
        pending_vis_pipelines_.push_back(req);
        return VisSetupState::Pending;
    }

    VisSetupState ensure_vis_write_pipelines() {
        if (vis_write_pipelines_[0] != nullptr && vis_write_pipelines_[1] != nullptr &&
            vis_write_pipelines_[2] != nullptr) {
            return VisSetupState::Ready;
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kVisBufferFormat;
        if (!wait_for_visibility()) {
            return start_vis_pipeline_async(
                VisPipelineKind::Write, WGPUTextureFormat_Undefined,
                pipeline_layouts_.at(kVisWriteLayout), shaders::kVisWriteVertexWgsl,
                shaders::kVisWriteFragmentWgsl, std::span<const WGPUColorTargetState>(&color, 1),
                true, "visibility write pipeline");
        }
        WGPUShaderModule vs = create_vis_module_sync(
            kVisWriteVertexModule, shaders::kVisWriteVertexWgsl, "visibility write vertex");
        WGPUShaderModule fs = vs != nullptr ? create_vis_module_sync(kVisWriteFragmentModule,
                                                                     shaders::kVisWriteFragmentWgsl,
                                                                     "visibility write fragment")
                                            : nullptr;
        if (vs == nullptr || fs == nullptr) {
            return VisSetupState::Failed;
        }
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = fs;
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = kDepthFormat;
        depth.depthWriteEnabled = WGPUOptionalBool_True;
        depth.depthCompare = WGPUCompareFunction_Greater;
        std::array<WGPURenderPipeline, 3> made{};
        push_error_scopes();
        bool all_non_null = true;
        for (const CullMode cull : {CullMode::Back, CullMode::Front, CullMode::Disabled}) {
            WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
            info.label = text_view("visibility write pipeline");
            info.layout = pipeline_layouts_.at(kVisWriteLayout);
            info.vertex.module = vs;
            info.vertex.entryPoint = text_view("vs_main");
            info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
            info.primitive.frontFace = WGPUFrontFace_CW;
            info.primitive.cullMode = gpu_cull(cull);
            info.depthStencil = &depth;
            info.fragment = &fragment;
            WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
            if (pipeline == nullptr) {
                all_non_null = false;
                break;
            }
            made.at(static_cast<std::size_t>(cull)) = pipeline;
        }
        const VisErrorResult checked = pop_vis_error_scopes_sync("visibility write pipeline");
        if (!all_non_null || !checked.ok) {
            for (WGPURenderPipeline& pipeline : made) {
                if (pipeline != nullptr) {
                    wgpuRenderPipelineRelease(std::exchange(pipeline, nullptr));
                }
            }
            log::warn("creating WebGPU visibility write pipelines failed",
                      {{"error", checked.message}});
            return VisSetupState::Failed;
        }
        vis_write_pipelines_ = made;
        return VisSetupState::Ready;
    }

    WGPURenderPipeline
    make_vis_fullscreen_pipeline_sync(WGPUPipelineLayout layout, std::size_t fragment_module_index,
                                      std::string_view fragment_wgsl,
                                      std::span<const WGPUColorTargetState> colors,
                                      std::string_view label) {
        WGPUShaderModule vs = create_vis_module_sync(
            kVisResolveVertexModule, joined(shaders::kVisResolveVertexWgsl), "visibility vertex");
        WGPUShaderModule fs =
            vs != nullptr ? create_vis_module_sync(fragment_module_index, fragment_wgsl, label)
                          : nullptr;
        if (vs == nullptr || fs == nullptr) {
            return nullptr;
        }
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = fs;
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = colors.size();
        fragment.targets = colors.data();
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.label = text_view(label);
        info.layout = layout;
        info.vertex.module = vs;
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        push_error_scopes();
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        const VisErrorResult checked = pop_vis_error_scopes_sync(label);
        if (pipeline == nullptr || !checked.ok) {
            if (pipeline != nullptr) {
                wgpuRenderPipelineRelease(pipeline);
            }
            log::warn("creating WebGPU visibility render pipeline failed",
                      {{"stage", std::string(label)}, {"error", checked.message}});
            return nullptr;
        }
        return pipeline;
    }

    [[nodiscard]] WGPURenderPipeline cached_vis_material_pipeline(WGPUTextureFormat format) const {
        for (const auto& [made_format, pipeline] : vis_material_pipelines_) {
            if (made_format == format) {
                return pipeline;
            }
        }
        return nullptr;
    }

    VisSetupState ensure_vis_resolve_pipeline(bool motion) {
        WGPURenderPipeline& cached = motion ? vis_resolve_motion_pipeline_ : vis_resolve_pipeline_;
        if (cached != nullptr) {
            return VisSetupState::Ready;
        }
        std::array<WGPUColorTargetState, 2> colors{};
        colors[0] = WGPU_COLOR_TARGET_STATE_INIT;
        colors[0].format = kNormalFormat;
        colors[1] = WGPU_COLOR_TARGET_STATE_INIT;
        colors[1].format = kVelocityFormat;
        const std::span<const WGPUColorTargetState> targets =
            std::span<const WGPUColorTargetState>(colors).first(motion ? 2 : 1);
        const std::string fs_wgsl = motion ? joined(shaders::kVisResolveMotionFragmentWgsl)
                                           : joined(shaders::kVisResolveFragmentWgsl);
        const char* label =
            motion ? "visibility resolve motion pipeline" : "visibility resolve pipeline";
        if (!wait_for_visibility()) {
            return start_vis_pipeline_async(
                motion ? VisPipelineKind::ResolveMotion : VisPipelineKind::Resolve,
                WGPUTextureFormat_Undefined, pipeline_layouts_.at(kVisResolveLayout),
                joined(shaders::kVisResolveVertexWgsl), fs_wgsl, targets, false, label);
        }
        WGPURenderPipeline pipeline = make_vis_fullscreen_pipeline_sync(
            pipeline_layouts_.at(kVisResolveLayout),
            motion ? kVisResolveMotionFragmentModule : kVisResolveFragmentModule, fs_wgsl, targets,
            label);
        if (pipeline == nullptr) {
            return VisSetupState::Failed;
        }
        cached = pipeline;
        return VisSetupState::Ready;
    }

    VisSetupState ensure_vis_material_pipeline(WGPUTextureFormat format) {
        if (cached_vis_material_pipeline(format) != nullptr) {
            return VisSetupState::Ready;
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        const std::string fs_wgsl = joined(shaders::kVisMaterialFragmentWgsl);
        if (!wait_for_visibility()) {
            return start_vis_pipeline_async(VisPipelineKind::Material, format,
                                            pipeline_layouts_.at(kVisMaterialLayout),
                                            joined(shaders::kVisResolveVertexWgsl), fs_wgsl,
                                            std::span<const WGPUColorTargetState>(&color, 1), false,
                                            "visibility material pipeline");
        }
        WGPURenderPipeline pipeline = make_vis_fullscreen_pipeline_sync(
            pipeline_layouts_.at(kVisMaterialLayout), kVisMaterialFragmentModule, fs_wgsl,
            std::span<const WGPUColorTargetState>(&color, 1), "visibility material pipeline");
        if (pipeline == nullptr) {
            return VisSetupState::Failed;
        }
        vis_material_pipelines_.emplace_back(format, pipeline);
        return VisSetupState::Ready;
    }

    VisSetupState ensure_vis_mesh_blend_pipeline() {
        if (vis_mesh_blend_pipeline_ != nullptr) {
            return VisSetupState::Ready;
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = kMeshBlendSlotFormat;
        const std::string fs_wgsl = joined(shaders::kVisMeshBlendFragmentWgsl);
        if (!wait_for_visibility()) {
            return start_vis_pipeline_async(VisPipelineKind::MeshBlend, WGPUTextureFormat_Undefined,
                                            pipeline_layouts_.at(kVisMeshBlendLayout),
                                            joined(shaders::kVisResolveVertexWgsl), fs_wgsl,
                                            std::span<const WGPUColorTargetState>(&color, 1), false,
                                            "visibility mesh blend pipeline");
        }
        WGPURenderPipeline pipeline = make_vis_fullscreen_pipeline_sync(
            pipeline_layouts_.at(kVisMeshBlendLayout), kVisMeshBlendFragmentModule, fs_wgsl,
            std::span<const WGPUColorTargetState>(&color, 1), "visibility mesh blend pipeline");
        if (pipeline == nullptr) {
            return VisSetupState::Failed;
        }
        vis_mesh_blend_pipeline_ = pipeline;
        return VisSetupState::Ready;
    }

    void prepare_vis_pass(MeshUniforms& at, const Scene3D& scene, bool has_prepass, bool motion) {
        at.vis_draws.clear();
        at.vis_resolve_pipeline = nullptr;
        at.vis_world_pipeline = nullptr;
        at.vis_subsurface_pipeline = nullptr;
        at.vis_mesh_blend_pipeline = nullptr;
        if (vis_pipelines_failed_ || !cluster_cull_ready_ || cluster_jobs_.empty() ||
            !shadow_plan_.has_value()) {
            return;
        }
        std::vector<VisDrawEntry> candidates;
        for (std::size_t r = 0; r < at.camera_runs; ++r) {
            const std::size_t i = at.order[at.runs[r].first];
            const MeshDraw& draw = mesh_draws_[i];
            const MeshBatch& batch = mesh_batches_[i];
            if (batch.cluster_job == kNoClusterJob ||
                cluster_jobs_[batch.cluster_job].vertices_buf == nullptr ||
                !detail::is_visibility_eligible(scene, draw, true)) {
                continue;
            }
            candidates.push_back({.draw_index = i,
                                  .job_index = batch.cluster_job,
                                  .job_id = static_cast<std::uint32_t>(candidates.size() + 1U)});
        }
        if (candidates.empty()) {
            return;
        }
        const bool need_subsurface =
            std::ranges::any_of(candidates, [&](const VisDrawEntry& entry) {
                return mesh_batches_[entry.draw_index].subsurface_pipeline != nullptr;
            });
        const bool need_mesh_blend =
            std::ranges::any_of(candidates, [&](const VisDrawEntry& entry) {
                return mesh_batches_[entry.draw_index].blend_slot != 0;
            });
        const WGPUTextureFormat scene_format = world_format(scene, frame_format_);
        bool any_pending = false;
        bool any_failed = false;
        const auto check = [&](VisSetupState state) {
            if (state == VisSetupState::Failed) {
                any_failed = true;
            } else if (state == VisSetupState::Pending) {
                any_pending = true;
            }
        };
        check(ensure_vis_buffer(scene_width_, scene_height_));
        if (!any_failed) {
            check(ensure_vis_write_pipelines());
        }
        if (!any_failed && has_prepass) {
            check(ensure_vis_resolve_pipeline(motion));
        }
        if (!any_failed) {
            check(ensure_vis_material_pipeline(scene_format));
        }
        if (!any_failed && need_subsurface) {
            check(ensure_vis_material_pipeline(kHdrFormat));
        }
        if (!any_failed && need_mesh_blend) {
            check(ensure_vis_mesh_blend_pipeline());
        }
        if (any_failed) {
            disable_vis({});
            return;
        }
        if (any_pending) {
            return;
        }
        WGPURenderPipeline resolve_pipeline =
            has_prepass ? (motion ? vis_resolve_motion_pipeline_ : vis_resolve_pipeline_) : nullptr;
        WGPURenderPipeline world_pipeline = cached_vis_material_pipeline(scene_format);
        WGPURenderPipeline subsurface_pipeline =
            need_subsurface ? cached_vis_material_pipeline(kHdrFormat) : nullptr;
        WGPURenderPipeline blend_pipeline = need_mesh_blend ? vis_mesh_blend_pipeline_ : nullptr;
        if (vis_buffer_.texture == nullptr || vis_buffer_.view == nullptr ||
            vis_write_pipelines_[0] == nullptr || vis_write_pipelines_[1] == nullptr ||
            vis_write_pipelines_[2] == nullptr || (has_prepass && resolve_pipeline == nullptr) ||
            world_pipeline == nullptr || (need_subsurface && subsurface_pipeline == nullptr) ||
            (need_mesh_blend && blend_pipeline == nullptr)) {
            disable_vis({});
            return;
        }
        at.vis_resolve_pipeline = resolve_pipeline;
        at.vis_world_pipeline = world_pipeline;
        at.vis_subsurface_pipeline = subsurface_pipeline;
        at.vis_mesh_blend_pipeline = blend_pipeline;
        at.vis_draws = std::move(candidates);
        for (VisDrawEntry& entry : at.vis_draws) {
            const MeshDraw& draw = mesh_draws_[entry.draw_index];
            const MeshBatch& batch = mesh_batches_[entry.draw_index];
            ClusterCullJob& job = cluster_jobs_[entry.job_index];
            job.vis_job_id = entry.job_id;
            MeshInstanceUniforms instance =
                mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
            instance.model = transposed(instance.model);
            instance.normal_model = transposed(instance.normal_model);
            instance.previous_model = transposed(instance.previous_model);
            entry.write_uniform_at = uniforms_.add(
                detail::make_vis_write_uniforms(entry.job_id, job.vis_index_base, 0U));
            auto pass_uniforms =
                detail::make_vis_pass_uniforms(at.camera_uniforms, instance, entry.job_id,
                                               job.vis_index_base, scene_width_, scene_height_);
            entry.pass_uniform_at = uniforms_.add(pass_uniforms);
            if (batch.subsurface_pipeline != nullptr) {
                pass_uniforms.extra[1] = 1U;
                entry.subsurface_uniform_at = uniforms_.add(pass_uniforms);
            }
            if (batch.blend_slot != 0) {
                entry.mesh_blend_uniform_at = uniforms_.add(detail::make_vis_pass_uniforms(
                    at.camera_uniforms, instance, entry.job_id, job.vis_index_base, scene_width_,
                    scene_height_, batch.blend_slot));
            }
        }
        stats_.visibility_draws += at.vis_draws.size();
    }

    WGPUBindGroup make_vis_texture_group(const MeshBindings& batch_bindings, bool with_scene_maps,
                                         bool ssao, bool ssr) {
        std::vector<WGPUBindGroupEntry> entries;
        entries.reserve(24);
        const auto add_tex_sampler = [&](std::uint32_t slot, WGPUTextureView view,
                                         WGPUSampler sampler) {
            WGPUBindGroupEntry tex = WGPU_BIND_GROUP_ENTRY_INIT;
            tex.binding = slot;
            tex.textureView = view;
            entries.push_back(tex);
            WGPUBindGroupEntry smp = WGPU_BIND_GROUP_ENTRY_INIT;
            smp.binding = kMeshSamplerBinding + slot;
            smp.sampler = sampler;
            entries.push_back(smp);
        };
        for (std::uint32_t slot = 0; slot <= 5; ++slot) {
            add_tex_sampler(slot, batch_bindings.at(slot).first, batch_bindings.at(slot).second);
        }
        WGPUBindGroupEntry vis_tex = WGPU_BIND_GROUP_ENTRY_INIT;
        vis_tex.binding = 6;
        vis_tex.textureView = vis_buffer_.view;
        entries.push_back(vis_tex);
        add_tex_sampler(10, batch_bindings.at(10).first, batch_bindings.at(10).second);
        for (std::uint32_t atlas = 0; atlas < 2; ++atlas) {
            const bool drawn =
                with_scene_maps && shadow_plan_.has_value() &&
                (atlas == 0 ? shadow_plan_->directional_size : shadow_plan_->positional_size) != 0;
            add_tex_sampler(kMeshTextures + atlas,
                            drawn ? shadow_atlases_.at(atlas).gpu.view : no_shadows_.view,
                            shadow_sampler_);
        }
        add_tex_sampler(kMeshTextures + 2,
                        with_scene_maps && radiance_used(*frame_.scene) ? radiance_.filtered.view
                                                                        : no_radiance_.view,
                        radiance_sampler_);
        WGPUBindGroupEntry screen_tex = WGPU_BIND_GROUP_ENTRY_INIT;
        screen_tex.binding = kMeshTextures + 3;
        screen_tex.textureView = with_scene_maps && (ssao || ssr || sdfgi_work_.has_value())
                                     ? screen_.view
                                     : no_screen_.view;
        entries.push_back(screen_tex);
        const Reflections3D& reflections = frame_.scene->reflections;
        add_tex_sampler(kMeshTextures + 4,
                        with_scene_maps && !reflections.probes.empty()
                            ? atlases_.at(reflections.atlas).view
                            : no_probes_.view,
                        radiance_sampler_);
        return bind_group(vis_textures_layout_, entries);
    }

    void encode_vis_write(WGPUCommandEncoder encoder, const MeshUniforms& at,
                          WGPUTextureView depth_view) {
        if (at.vis_draws.empty() || vis_buffer_.view == nullptr) {
            return;
        }
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = vis_buffer_.view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0};
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view = depth_view;
        depth.depthLoadOp = WGPULoadOp_Load;
        depth.depthStoreOp = WGPUStoreOp_Store;
        depth.depthClearValue = 0.0F;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        descriptor.depthStencilAttachment = &depth;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        WGPURenderPipeline bound = nullptr;
        for (const VisDrawEntry& entry : at.vis_draws) {
            const MeshDraw& draw = mesh_draws_[entry.draw_index];
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            WGPURenderPipeline pipeline =
                vis_write_pipelines_.at(static_cast<std::size_t>(draw.material.cull));
            if (pipeline != bound) {
                wgpuRenderPassEncoderSetPipeline(pass, pipeline);
                bound = pipeline;
            }
            const std::array storage_entries{
                buffer_entry(0, job.vertices_buf, job.vertices_bytes),
                buffer_entry(1, cluster_indices_.buffer, cluster_indices_.capacity)};
            WGPUBindGroup storage = bind_group(vis_write_storage_layout_, storage_entries);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, storage, 0, nullptr);
            const std::array<std::uint32_t, 3> uniform_offsets{
                at.camera, at.draws[entry.draw_index].first, entry.write_uniform_at};
            wgpuRenderPassEncoderSetBindGroup(pass, 1, vis_write_uniforms_group_,
                                              uniform_offsets.size(), uniform_offsets.data());
            wgpuRenderPassEncoderDrawIndirect(pass, cluster_scratch_.buffer,
                                              job.vis_args_byte_offset);
            wgpuBindGroupRelease(storage);
        }
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

    void encode_vis_resolve(WGPUCommandEncoder encoder, const MeshUniforms& at,
                            WGPUTextureView normal_view, WGPUTextureView velocity_view) {
        if (at.vis_draws.empty() || vis_buffer_.view == nullptr) {
            return;
        }
        const bool motion = velocity_view != nullptr;
        WGPURenderPipeline pipeline = at.vis_resolve_pipeline;
        if (pipeline == nullptr) {
            return;
        }
        std::array<WGPURenderPassColorAttachment, 2> colors{};
        colors[0] = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        colors[0].view = normal_view;
        colors[0].loadOp = WGPULoadOp_Load;
        colors[0].storeOp = WGPUStoreOp_Store;
        colors[1] = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        colors[1].view = velocity_view;
        colors[1].loadOp = WGPULoadOp_Load;
        colors[1].storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = motion ? 2 : 1;
        descriptor.colorAttachments = colors.data();
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        for (const VisDrawEntry& entry : at.vis_draws) {
            const MeshBatch& batch = mesh_batches_[entry.draw_index];
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            const std::array storage_entries{
                buffer_entry(0, job.vertices_buf, job.vertices_bytes),
                buffer_entry(1, cluster_indices_.buffer, cluster_indices_.capacity)};
            WGPUBindGroup storage = bind_group(vis_resolve_storage_layout_, storage_entries);
            WGPUBindGroup textures = make_vis_texture_group(batch.bindings, false, false, false);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, storage, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(pass, 2, textures, 0, nullptr);
            const std::array<std::uint32_t, 4> uniform_offsets{
                at.draws[entry.draw_index].second, at.scene, at.shadows, entry.pass_uniform_at};
            wgpuRenderPassEncoderSetBindGroup(pass, 3, vis_pass_uniforms_group_,
                                              uniform_offsets.size(), uniform_offsets.data());
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuBindGroupRelease(textures);
            wgpuBindGroupRelease(storage);
        }
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

    void encode_vis_shaded(WGPUCommandEncoder encoder, const MeshUniforms& at,
                           WGPUTextureView target_view, WGPURenderPipeline pipeline, bool ssao,
                           bool ssr, bool subsurface_only) {
        if (at.vis_draws.empty() || vis_buffer_.view == nullptr || pipeline == nullptr) {
            return;
        }
        if (subsurface_only && !std::ranges::any_of(at.vis_draws, [&](const VisDrawEntry& entry) {
                return mesh_batches_[entry.draw_index].subsurface_pipeline != nullptr;
            })) {
            return;
        }
        const std::uint32_t scene_at = !ssr && uses_ssr(*frame_.scene) ? at.unreflected : at.scene;
        WGPUBuffer fog_buf = at.fog_frames != nullptr ? at.fog_frames->fog : no_fog_;
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = target_view;
        color.loadOp = WGPULoadOp_Load;
        color.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        for (const VisDrawEntry& entry : at.vis_draws) {
            const MeshBatch& batch = mesh_batches_[entry.draw_index];
            if (subsurface_only && batch.subsurface_pipeline == nullptr) {
                continue;
            }
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            const std::array storage_entries{
                buffer_entry(0, cluster_lights_.buffer, cluster_lights_.capacity),
                buffer_entry(1, cluster_cells_.buffer, cluster_cells_.capacity),
                buffer_entry(2, probe_buffer_.buffer, probe_buffer_.capacity),
                buffer_entry(3, decal_buffer_.buffer, decal_buffer_.capacity),
                buffer_entry(4, decal_atlas_buffer_.buffer, decal_atlas_buffer_.capacity),
                buffer_entry(5, fog_buf),
                buffer_entry(6, job.vertices_buf, job.vertices_bytes),
                buffer_entry(7, cluster_indices_.buffer, cluster_indices_.capacity)};
            WGPUBindGroup storage = bind_group(vis_material_storage_layout_, storage_entries);
            WGPUBindGroup textures = make_vis_texture_group(batch.bindings, true, ssao, ssr);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, storage, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(pass, 2, textures, 0, nullptr);
            const std::array<std::uint32_t, 4> uniform_offsets{
                at.draws[entry.draw_index].second, scene_at, at.shadows,
                subsurface_only ? entry.subsurface_uniform_at : entry.pass_uniform_at};
            wgpuRenderPassEncoderSetBindGroup(pass, 3, vis_pass_uniforms_group_,
                                              uniform_offsets.size(), uniform_offsets.data());
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuBindGroupRelease(textures);
            wgpuBindGroupRelease(storage);
        }
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

    void encode_vis_mesh_blend(WGPUCommandEncoder encoder, const MeshUniforms& at,
                               WGPUTextureView slot_view) {
        if (at.vis_draws.empty() || vis_buffer_.view == nullptr ||
            at.vis_mesh_blend_pipeline == nullptr) {
            return;
        }
        const bool any = std::ranges::any_of(at.vis_draws, [&](const VisDrawEntry& entry) {
            return mesh_batches_[entry.draw_index].blend_slot != 0;
        });
        if (!any) {
            return;
        }
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = slot_view;
        color.loadOp = WGPULoadOp_Load;
        color.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, at.vis_mesh_blend_pipeline);
        for (const VisDrawEntry& entry : at.vis_draws) {
            const MeshBatch& batch = mesh_batches_[entry.draw_index];
            if (batch.blend_slot == 0) {
                continue;
            }
            WGPUBindGroup textures = make_vis_texture_group(batch.bindings, false, false, false);
            wgpuRenderPassEncoderSetBindGroup(pass, 2, textures, 0, nullptr);
            const std::array<std::uint32_t, 4> uniform_offsets{at.draws[entry.draw_index].second,
                                                               at.scene, at.shadows,
                                                               entry.mesh_blend_uniform_at};
            wgpuRenderPassEncoderSetBindGroup(pass, 3, vis_pass_uniforms_group_,
                                              uniform_offsets.size(), uniform_offsets.data());
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuBindGroupRelease(textures);
        }
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

    void encode_prepass(WGPUCommandEncoder encoder, const MeshUniforms& at,
                        WGPUTextureView normals_view, WGPUTextureView depth_view,
                        WGPUTextureView velocity, bool invalid_motion) {
        std::array<WGPURenderPassColorAttachment, 2> colors{};
        for (WGPURenderPassColorAttachment& color : colors) {
            color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.loadOp = WGPULoadOp_Clear;
            color.storeOp = WGPUStoreOp_Store;
            color.clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0};
        }
        colors[0].view = normals_view;
        colors[1].view = velocity;
        if (invalid_motion) {
            colors[1].clearValue = {.r = kInvalidMotion, .g = kInvalidMotion, .b = 0.0, .a = 0.0};
        }
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view = depth_view;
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

    void add_ssao_passes(FrameBindings* fb, const Scene3D& scene,
                         detail::GraphResource prepass_depth_res,
                         detail::GraphResource prepass_normals_res,
                         detail::GraphResource screen_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const SsaoPlan plan = ssao_plan(scene.ssao.settings, scene_width_, scene_height_);
        std::array<GraphResource, kSsaoTextures> made{};
        made.fill(kNoResource);
        for (std::uint32_t i = 0; i < kSsaoTextures; ++i) {
            const PostSize size = plan.sizes.at(i);
            if (size.width != 0 && i != kSsaoFinal) {
                const SsaoFormat format = ssao_format(i);
                made.at(i) = fb->transient(
                    "ssao " + std::to_string(i),
                    color_shape(ssao_gpu_format(format), size, ssao_texel_bytes(format)));
            }
        }
        made.at(kSsaoFinal) = screen_res;
        std::array<bool, kSsaoTextures> written{};
        for (const SsaoStep& step : plan.steps) {
            const std::uint32_t offset = uniforms_.add(
                ssao_uniforms(scene.ssao, step, scene.projection, scene_width_, scene_height_));
            std::vector<GraphResource> reads;
            for (const std::uint32_t index : step.slots) {
                GraphResource res = kNoResource;
                if (index == kSsaoDepthBuffer) {
                    res = prepass_depth_res;
                } else if (index == kSsaoNormals) {
                    res = prepass_normals_res;
                } else if (index < kSsaoTextures && written.at(index)) {
                    res = made.at(index);
                }
                if (res != kNoResource && std::ranges::find(reads, res) == reads.end()) {
                    reads.push_back(res);
                }
            }
            written.at(step.target) = true;
            const GraphResource target_res = made.at(step.target);
            fb->graph.add_pass(
                {.name = "ssao " + std::string(ssao_pass_name(step.pass)),
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = {target_res}},
                [this, fb, made, step, offset, target_res, prepass_depth_res,
                 prepass_normals_res](const detail::GraphContext&) {
                    std::array<WGPUBindGroupEntry, kSsaoSlots> entries{};
                    for (std::uint32_t slot = 0; slot < kSsaoSlots; ++slot) {
                        const std::uint32_t index = step.slots.at(slot);
                        WGPUTextureView view = white_.view;
                        if (index == kSsaoDepthBuffer) {
                            view = fb->view(prepass_depth_res);
                        } else if (index == kSsaoNormals) {
                            view = fb->view(prepass_normals_res);
                        } else if (index < kSsaoTextures && made.at(index) != kNoResource) {
                            WGPUTextureView found = fb->view(made.at(index));
                            view = found != nullptr ? found : white_.view;
                        }
                        entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(slot).binding = slot;
                        entries.at(slot).textureView = view;
                    }
                    WGPUBindGroup textures = bind_group(ssao_textures_layout_, entries);
                    const bool last = step.target == kSsaoFinal;
                    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                    color.view = last ? screen_.layers[0] : fb->view(target_res);
                    color.loadOp = WGPULoadOp_Clear;
                    color.storeOp = WGPUStoreOp_Store;
                    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    descriptor.colorAttachmentCount = 1;
                    descriptor.colorAttachments = &color;
                    WGPURenderPassEncoder draw =
                        wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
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
    }

    static SsrUniforms gpu_ssr_uniforms(SsrUniforms uniforms) {
        uniforms.projection = transposed(uniforms.projection);
        uniforms.inv_projection = transposed(uniforms.inv_projection);
        uniforms.reprojection = transposed(uniforms.reprojection);
        return uniforms;
    }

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

    void prepare_ssr(TextureId target, std::uint32_t width, std::uint32_t height,
                     const SsrSettings& settings) {
        const SsrPlan plan = ssr_plan(settings, width, height);
        if (ssr_targets_.width != width || ssr_targets_.height != height ||
            !(ssr_targets_.settings == settings)) {
            release_ssr_targets();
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
            history.color.at(i) = pass_texture(width, height, kHdrFormat,
                                               WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst);
            history.velocity.at(i) = pass_texture(width, height, kVelocityFormat);
        }
        history.width = width;
        history.height = height;
    }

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

    void add_taa_passes(FrameBindings* fb, TaaHistory& history, const Mat4& view_projection,
                        detail::GraphResource world_res, detail::GraphResource prepass_depth_res,
                        detail::GraphResource vel_next_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const std::size_t next = 1 - history.last;
        const GraphResource color_last =
            fb->import("taa_color_last", history.color.at(history.last));
        const GraphResource color_next = fb->import("taa_color_next", history.color.at(next));
        const GraphResource vel_last =
            fb->import("taa_vel_last", history.velocity.at(history.last));
        const bool primed = history.primed;
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        const std::uint32_t uniforms =
            primed ? uniforms_.add(taa_uniforms(frame_width_, frame_height_)) : 0;
        if (primed) {
            fb->graph.add_pass(
                {.name = "taa resolve",
                 .kind = GraphPassKind::Render,
                 .reads = {world_res, prepass_depth_res, vel_next_res, vel_last, color_last},
                 .writes = {color_next}},
                [this, fb, world_res, prepass_depth_res, vel_next_res, vel_last, color_last,
                 color_next, uniforms](const detail::GraphContext&) {
                    const std::array<WGPUTextureView, kTaaSlots> views{
                        fb->view(world_res), fb->view(prepass_depth_res), fb->view(vel_next_res),
                        fb->view(vel_last), fb->view(color_last)};
                    std::array<WGPUBindGroupEntry, kTaaSlots> entries{};
                    for (std::uint32_t slot = 0; slot < kTaaSlots; ++slot) {
                        entries.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries.at(slot).binding = slot;
                        entries.at(slot).textureView = views.at(slot);
                    }
                    WGPUBindGroup textures = bind_group(taa_textures_layout_, entries);
                    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                    color.view = fb->view(color_next);
                    color.loadOp = WGPULoadOp_Clear;
                    color.storeOp = WGPUStoreOp_Store;
                    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    descriptor.colorAttachmentCount = 1;
                    descriptor.colorAttachments = &color;
                    WGPURenderPassEncoder draw =
                        wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                    wgpuRenderPassEncoderSetPipeline(draw, taa_pipeline());
                    wgpuRenderPassEncoderSetBindGroup(draw, 2, textures, 0, nullptr);
                    wgpuRenderPassEncoderSetBindGroup(draw, 3, taa_uniforms_group_, 1, &uniforms);
                    wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
                    wgpuRenderPassEncoderEnd(draw);
                    wgpuRenderPassEncoderRelease(draw);
                    wgpuBindGroupRelease(textures);
                });
            fb->graph.add_pass(
                {.name = "taa copy",
                 .kind = GraphPassKind::Copy,
                 .reads = {color_next},
                 .writes = {world_res}},
                [fb, &history, next, view_projection, color_next, world_res, sw,
                 sh](const detail::GraphContext&) {
                    WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                    from.texture = fb->tex(color_next).texture;
                    WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                    to.texture = fb->tex(world_res).texture;
                    const WGPUExtent3D extent{.width = sw, .height = sh, .depthOrArrayLayers = 1};
                    wgpuCommandEncoderCopyTextureToTexture(fb->encoder, &from, &to, &extent);
                    history.last = next;
                    history.view_projection = view_projection;
                    history.primed = true;
                    ++history.frames;
                });
        } else {
            fb->graph.add_pass(
                {.name = "taa prime",
                 .kind = GraphPassKind::Copy,
                 .reads = {world_res},
                 .writes = {color_next}},
                [fb, &history, next, view_projection, world_res, color_next, sw,
                 sh](const detail::GraphContext&) {
                    WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                    from.texture = fb->tex(world_res).texture;
                    WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                    to.texture = fb->tex(color_next).texture;
                    const WGPUExtent3D extent{.width = sw, .height = sh, .depthOrArrayLayers = 1};
                    wgpuCommandEncoderCopyTextureToTexture(fb->encoder, &from, &to, &extent);
                    history.last = next;
                    history.view_projection = view_projection;
                    history.primed = true;
                    ++history.frames;
                });
        }
    }

    static std::array<std::uint32_t, 2> scene_size(const Frame& frame, std::uint32_t width,
                                                   std::uint32_t height) {
        if (frame.scene && uses_fsr2(*frame.scene)) {
            return fsr2_render_size(*frame.scene, width, height);
        }
        return {width, height};
    }

    void prepare_fsr2(TextureId target, const std::array<std::uint32_t, 4>& sizes, bool fsr3) {
        const std::uint32_t render_width = sizes[0];
        const std::uint32_t render_height = sizes[1];
        const std::uint32_t width = sizes[2];
        const std::uint32_t height = sizes[3];
        Fsr2Textures& t = fsr2_textures_;
        if (t.reconstructed == nullptr || t.sizes != sizes || t.fsr3 != fsr3) {
            release_fsr2_textures();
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

    GenerationFrames* generation_frames_drawn() {
        if (!frame_.scene || mesh_draws_.empty() ||
            !uses_frame_generation(*frame_.scene, frame_.target)) {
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
            retire_buffer(std::exchange(*buffer, nullptr));
        }
        release_pass_texture(frames.velocity);
    }

    MotionBlurFrames* find_motion_blur_frames(TextureId target) {
        for (auto& [id, frames] : motion_blur_frames_) {
            if (id == target) {
                return &frames;
            }
        }
        return nullptr;
    }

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

    MotionBlurFrames* motion_blur_frames_drawn() {
        if (!frame_.scene || mesh_draws_.empty() || !uses_motion_blur(*frame_.scene) ||
            uses_taa(*frame_.scene) || uses_fsr2(*frame_.scene) ||
            generation_frames_drawn() != nullptr) {
            return nullptr;
        }
        MotionBlurFrames* frames = find_motion_blur_frames(frame_.target);
        return frames != nullptr && frames->velocity.view != nullptr ? frames : nullptr;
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

    void generation_buffers(GenerationFrames& frames, const std::array<std::uint32_t, 2>& render,
                            const std::array<std::uint32_t, 2>& display) {
        if (frames.words != nullptr && frames.layout.render == render &&
            frames.layout.display == display) {
            return;
        }
        for (WGPUBuffer* buffer : {&frames.words, &frames.atoms}) {
            retire_buffer(std::exchange(*buffer, nullptr));
        }
        frames.layout = frame_generation_layout(render[0], render[1], display[0], display[1]);
        frames.fresh = true;
        frames.prepared = false;
        frames.words = create_buffer(WGPUBufferUsage_Storage,
                                     std::uint64_t{frames.layout.words} * sizeof(std::uint32_t));
        frames.atoms = create_buffer(WGPUBufferUsage_Storage,
                                     std::uint64_t{frames.layout.atoms} * sizeof(std::uint32_t));
    }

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

    std::vector<std::uint32_t>
    add_generation_uniforms(const std::vector<FrameGenerationDispatch>& plan) {
        std::vector<std::uint32_t> at;
        at.reserve(plan.size());
        for (const FrameGenerationDispatch& dispatch : plan) {
            at.push_back(uniforms_.add(dispatch.uniforms));
        }
        return at;
    }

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
            retire_buffer(std::exchange(buffer, nullptr));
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

    bool plan_sdfgi(const Scene3D& scene, const MeshSceneUniforms& lights,
                    const Mat4& view_projection) {
        SdfgiFrames* frames = find_sdfgi_frames(frame_.target);
        if (frames == nullptr) {
            return false;
        }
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
            surfaces.push_back(traced_surface(surface_uniforms_for(i)));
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
                const MeshBatch& batch = mesh_batches_[i];
                const IndexRange& range = batch.range;
                const std::uint64_t threads = std::uint64_t{range.count / 3} * layout.size;
                if (draw.shadows == ShadowCasting::ShadowsOnly ||
                    batch.cluster_job != kNoClusterJob || batch.vertices == nullptr ||
                    batch.indices == nullptr || threads == 0 ||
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

    void encode_sdfgi(WGPUCommandEncoder encoder, const SdfgiWork& work,
                      WGPUTextureView prepass_depth_view, WGPUTextureView prepass_normals_view) {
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
        const std::array outputs_entries{
            buffer_entry(0, at(SdfgiBuffer::Cells)), buffer_entry(1, at(SdfgiBuffer::Fields)),
            buffer_entry(2, at(SdfgiBuffer::Probes)), buffer_entry(3, at(SdfgiBuffer::Scratch)),
            buffer_entry(4, at(SdfgiBuffer::History))};
        WGPUBindGroup outputs = bind_group(sdfgi_buffers_layout_, outputs_entries);
        const std::array sums_entries{buffer_entry(0, at(SdfgiBuffer::Scratch))};
        WGPUBindGroup sums = bind_group(sdfgi_sums_layout_, sums_entries);
        std::vector<WGPUBindGroup> made;
        const std::uint64_t n = layout.cell_count();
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
        prepass[0].textureView = prepass_depth_view;
        prepass[1].textureView = prepass_normals_view;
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
            retire_buffer(std::exchange(*buffer, nullptr));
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
        depth.depthCompare = WGPUCompareFunction_Equal;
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

    void encode_volumetric_fog(WGPUCommandEncoder encoder, const MeshUniforms& at) {
        FogFrames& frames = *at.fog_frames;
        const Scene3D& scene = *frame_.scene;
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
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
        retire_buffer(std::exchange(t.reconstructed, nullptr));
        t.reconstructed_bytes = 0;
        t.sizes = {};
        t.fsr3 = false;
    }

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

    static void clear_texture(WGPUCommandEncoder encoder, WGPUTextureView view, WGPUColor value) {
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = value;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }

    static void clear_texture(WGPUCommandEncoder encoder, WGPUTextureView view,
                              double value = 0.0) {
        clear_texture(encoder, view, {.r = value, .g = value, .b = 0.0, .a = 0.0});
    }

    void add_fsr2_passes(FrameBindings* fb, const Scene3D& scene, Fsr2Frames& frames,
                         const std::array<float, 2>& jitter, detail::GraphResource color_res,
                         detail::GraphResource depth_res, detail::GraphResource velocity_res,
                         detail::GraphResource out_res) {
        if (frames.fsr3) {
            add_fsr3_passes(fb, scene, frames, jitter, color_res, depth_res, velocity_res, out_res);
            return;
        }
        using detail::GraphPassKind;
        using detail::GraphResource;
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        Fsr2Uniforms uniforms = fsr2_uniforms(
            {.render_width = scene_width_,
             .render_height = scene_height_,
             .display_width = frame_width_,
             .display_height = frame_height_,
             .jitter = jitter,
             .projection = scene.projection,
             .view_projection = view_projection,
             .previous = frames.clock.frames == 0 ? view_projection : frames.view_projection,
             .sharpness = scene.fsr2.value_or(Fsr2Scaling{}).sharpness,
             .frame_index = frames.clock.frames,
             .phases = frames.clock.phases});
        std::array<std::uint32_t, 3> uniform_offsets{};
        uniform_offsets[0] = uniforms_.add(uniforms);
        for (const std::int32_t step : {0, 1}) {
            uniforms.options[2] = step;
            uniform_offsets.at(static_cast<std::size_t>(1 + step)) = uniforms_.add(uniforms);
        }
        const PostSize render_size{.width = scene_width_, .height = scene_height_};
        const PostSize display_size{.width = frame_width_, .height = frame_height_};
        const auto [mip_w, mip_h] = fsr2_luma_mip_size(scene_width_, scene_height_);
        const auto shape = [](WGPUTextureFormat fmt, PostSize sz) {
            return color_shape(fmt, sz, wgpu_format_bytes(fmt));
        };
        const GraphResource luma_mip =
            fb->transient("fsr2_luma_mip", shape(kFsr2LumaTargets[0], {mip_w, mip_h}));
        const GraphResource dilated_depth =
            fb->transient("fsr2_dilated_depth", shape(kFsr2DilateTargets[0], render_size));
        const GraphResource lock_luma =
            fb->transient("fsr2_lock_luma", shape(kFsr2DilateTargets[2], render_size));
        const GraphResource prepared =
            fb->transient("fsr2_prepared", shape(kFsr2DepthClipTargets[0], render_size));
        const GraphResource reactive =
            fb->transient("fsr2_reactive", shape(kFsr2DepthClipTargets[1], render_size));
        const GraphResource new_locks =
            fb->transient("fsr2_new_locks", shape(kFsr2LockTargets[0], display_size));
        const GraphResource hist_color_last =
            fb->import("fsr2_hist_color_last", frames.color.at(last));
        const GraphResource hist_color_next =
            fb->import("fsr2_hist_color_next", frames.color.at(next));
        const GraphResource hist_lock_last =
            fb->import("fsr2_hist_lock_last", frames.lock_status.at(last));
        const GraphResource hist_lock_next =
            fb->import("fsr2_hist_lock_next", frames.lock_status.at(next));
        const GraphResource hist_luma_last =
            fb->import("fsr2_hist_luma_last", frames.luma_history.at(last));
        const GraphResource hist_luma_next =
            fb->import("fsr2_hist_luma_next", frames.luma_history.at(next));
        const GraphResource hist_motion_last =
            fb->import("fsr2_hist_motion_last", frames.dilated_motion.at(last));
        const GraphResource hist_motion_next =
            fb->import("fsr2_hist_motion_next", frames.dilated_motion.at(next));
        const GraphResource reconstructed = fb->import("fsr_reconstructed", {});
        WGPUBuffer recon_buf = fsr2_textures_.reconstructed;
        const std::uint64_t recon_bytes = fsr2_textures_.reconstructed_bytes;
        if (frames.clock.frames == 0) {
            fb->graph.add_pass(
                {.name = "fsr2_clear_history",
                 .kind = GraphPassKind::Render,
                 .reads = {},
                 .writes = {hist_color_last, hist_lock_last, hist_luma_last, hist_motion_last}},
                [fb, hist_color_last, hist_lock_last, hist_luma_last,
                 hist_motion_last](const detail::GraphContext&) {
                    for (const GraphResource r :
                         {hist_color_last, hist_lock_last, hist_luma_last, hist_motion_last}) {
                        clear_texture(fb->encoder, fb->view(r));
                    }
                });
        }
        const auto add_draw = [&](std::string_view name, Fsr2Pass which,
                                  std::vector<GraphResource> reads,
                                  const std::vector<GraphResource>& writes,
                                  std::vector<GraphResource> sources, bool with_storage = false,
                                  bool commit = false) {
            const auto index = static_cast<std::size_t>(which);
            const std::uint32_t offset = uniform_offsets[0];
            fb->graph.add_pass(
                {.name = std::string(name),
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = writes},
                [this, fb, &frames, index, which, offset, recon_buf, recon_bytes, with_storage,
                 commit, next, view_projection, writes,
                 sources = std::move(sources)](const detail::GraphContext&) {
                    std::array<WGPUBindGroupEntry, 8> entries{};
                    std::size_t bound = 0;
                    for (const GraphResource source : sources) {
                        WGPUBindGroupEntry& entry = entries.at(bound);
                        entry = WGPU_BIND_GROUP_ENTRY_INIT;
                        entry.binding = static_cast<std::uint32_t>(bound++);
                        entry.textureView = fb->view(source);
                    }
                    WGPUBindGroup textures =
                        bind_group(fsr2_textures_layouts_.at(index),
                                   std::span<const WGPUBindGroupEntry>(entries.data(), bound));
                    std::array<WGPURenderPassColorAttachment, 3> colors{};
                    std::size_t count = 0;
                    for (const GraphResource target : writes) {
                        WGPURenderPassColorAttachment& color = colors.at(count++);
                        color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                        color.view = fb->view(target);
                        color.loadOp = WGPULoadOp_Clear;
                        color.storeOp = WGPUStoreOp_Store;
                    }
                    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    descriptor.colorAttachmentCount = count;
                    descriptor.colorAttachments = colors.data();
                    WGPURenderPassEncoder draw =
                        wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                    wgpuRenderPassEncoderSetPipeline(draw, fsr2_pipeline(which));
                    WGPUBindGroup storage = nullptr;
                    if (with_storage) {
                        const std::array recon_entries{buffer_entry(0, recon_buf, recon_bytes)};
                        storage = bind_group(fsr2_storage_layout_, recon_entries);
                        wgpuRenderPassEncoderSetBindGroup(draw, 0, storage, 0, nullptr);
                    }
                    wgpuRenderPassEncoderSetBindGroup(draw, 2, textures, 0, nullptr);
                    wgpuRenderPassEncoderSetBindGroup(draw, 3, fsr2_uniforms_group_, 1, &offset);
                    wgpuRenderPassEncoderDraw(draw, 3, 1, 0, 0);
                    wgpuRenderPassEncoderEnd(draw);
                    wgpuRenderPassEncoderRelease(draw);
                    wgpuBindGroupRelease(textures);
                    if (storage != nullptr) {
                        wgpuBindGroupRelease(storage);
                    }
                    if (commit) {
                        frames.last = next;
                        frames.view_projection = view_projection;
                    }
                });
        };
        add_draw("fsr2_luma", Fsr2Pass::Luma, {color_res}, {luma_mip}, {color_res});
        add_draw("fsr2_dilate", Fsr2Pass::Dilate, {depth_res, velocity_res, color_res},
                 {dilated_depth, hist_motion_next, lock_luma},
                 {depth_res, velocity_res, color_res});
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        for (const std::int32_t step : {0, 1}) {
            const std::uint32_t offset = uniform_offsets.at(static_cast<std::size_t>(1 + step));
            fb->graph.add_pass(
                {.name = step == 0 ? "fsr2_reconstruct_clear" : "fsr2_reconstruct_scatter",
                 .kind = GraphPassKind::Compute,
                 .reads = {dilated_depth, hist_motion_next},
                 .writes = {reconstructed}},
                [this, fb, dilated_depth, hist_motion_next, recon_buf, recon_bytes, offset, sw,
                 sh](const detail::GraphContext&) {
                    fb->end_compute_pass();
                    std::array<WGPUBindGroupEntry, 2> dilated{};
                    for (std::uint32_t slot = 0; slot < dilated.size(); ++slot) {
                        dilated.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        dilated.at(slot).binding = slot;
                    }
                    dilated[0].textureView = fb->view(dilated_depth);
                    dilated[1].textureView = fb->view(hist_motion_next);
                    const std::array recon_entries{buffer_entry(0, recon_buf, recon_bytes)};
                    WGPUBindGroup inputs = bind_group(fsr2_compute_textures_layout_, dilated);
                    WGPUBindGroup outputs = bind_group(fsr2_compute_storage_layout_, recon_entries);
                    WGPUComputePassEncoder compute =
                        wgpuCommandEncoderBeginComputePass(fb->encoder, nullptr);
                    wgpuComputePassEncoderSetPipeline(compute, fsr2_reconstruct_pipeline());
                    wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
                    wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
                    wgpuComputePassEncoderSetBindGroup(compute, 2, fsr2_compute_uniforms_group_, 1,
                                                       &offset);
                    wgpuComputePassEncoderDispatchWorkgroups(
                        compute, (sw + kFsr2Threads - 1) / kFsr2Threads,
                        (sh + kFsr2Threads - 1) / kFsr2Threads, 1);
                    wgpuComputePassEncoderEnd(compute);
                    wgpuComputePassEncoderRelease(compute);
                    wgpuBindGroupRelease(inputs);
                    wgpuBindGroupRelease(outputs);
                });
        }
        add_draw(
            "fsr2_depth_clip", Fsr2Pass::DepthClip,
            {hist_motion_next, dilated_depth, color_res, hist_motion_last, velocity_res, depth_res,
             reconstructed},
            {prepared, reactive},
            {hist_motion_next, dilated_depth, color_res, hist_motion_last, velocity_res, depth_res},
            true);
        add_draw("fsr2_lock", Fsr2Pass::Lock, {lock_luma}, {new_locks}, {lock_luma});
        add_draw("fsr2_accumulate", Fsr2Pass::Accumulate,
                 {hist_motion_next, prepared, reactive, hist_color_last, hist_lock_last, new_locks,
                  luma_mip, hist_luma_last},
                 {hist_color_next, hist_lock_next, hist_luma_next},
                 {hist_motion_next, prepared, reactive, hist_color_last, hist_lock_last, new_locks,
                  luma_mip, hist_luma_last});
        add_draw("fsr2_rcas", Fsr2Pass::Rcas, {hist_color_next}, {out_res}, {hist_color_next},
                 false, true);
    }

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

    void add_fsr3_passes(FrameBindings* fb, const Scene3D& scene, Fsr2Frames& frames,
                         const std::array<float, 2>& jitter, detail::GraphResource color_res,
                         detail::GraphResource depth_res, detail::GraphResource velocity_res,
                         detail::GraphResource out_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        Fsr3Uniforms uniforms = fsr3_uniforms(
            {.render_width = scene_width_,
             .render_height = scene_height_,
             .display_width = frame_width_,
             .display_height = frame_height_,
             .jitter = jitter,
             .projection = scene.projection,
             .view_projection = view_projection,
             .previous = frames.clock.frames == 0 ? view_projection : frames.view_projection,
             .sharpness = scene.fsr2.value_or(Fsr2Scaling{}).sharpness,
             .frame_index = frames.clock.frames,
             .phases = frames.clock.phases},
            frames.jitter);
        std::array<std::uint32_t, 5> uniform_offsets{};
        uniform_offsets[0] = uniforms_.add(uniforms);
        for (const std::int32_t step : {0, 1}) {
            uniforms.fsr2.options[2] = step;
            uniform_offsets.at(static_cast<std::size_t>(1 + step)) = uniforms_.add(uniforms);
        }
        uniforms.fsr2.options[2] = 0;
        for (const std::int32_t level : {1, 2}) {
            uniforms.fsr2.options[0] = level;
            uniform_offsets.at(static_cast<std::size_t>(2 + level)) = uniforms_.add(uniforms);
        }
        const PostSize render_size{.width = scene_width_, .height = scene_height_};
        const PostSize display_size{.width = frame_width_, .height = frame_height_};
        const auto [half_w, half_h] = fsr3_half_size(scene_width_, scene_height_);
        const PostSize half_size{.width = half_w, .height = half_h};
        const auto shape = [](WGPUTextureFormat fmt, PostSize sz) {
            return color_shape(fmt, sz, wgpu_format_bytes(fmt));
        };
        const GraphResource dilated_depth =
            fb->transient("fsr3_dilated_depth", shape(kFsr3PrepareTargets[0], render_size));
        const GraphResource dilated_motion =
            fb->transient("fsr3_dilated_motion", shape(kFsr3PrepareTargets[1], render_size));
        const GraphResource farthest_depth =
            fb->transient("fsr3_farthest_depth", shape(kFsr3PrepareTargets[2], render_size));
        const GraphResource farthest_half =
            fb->transient("fsr3_farthest_half", shape(kFsr3PyramidTargets[0], half_size));
        const GraphResource shading_change =
            fb->transient("fsr3_shading_change", shape(kFsr3ShadingChangeTargets[0], half_size));
        const GraphResource masks =
            fb->transient("fsr3_masks", shape(kFsr3ReactivityTargets[0], render_size));
        const GraphResource instability =
            fb->transient("fsr3_instability", shape(kFsr3InstabilityTargets[1], render_size));
        const GraphResource new_locks =
            fb->transient("fsr3_new_locks", shape(kFsr3LockTargets[0], display_size));
        std::array<GraphResource, kFsr3ShadingLevels> levels{};
        for (std::uint32_t level = 0; level < kFsr3ShadingLevels; ++level) {
            const auto [lw, lh] = fsr3_level_size(scene_width_, scene_height_, level);
            levels.at(level) = fb->transient("fsr3_level_" + std::to_string(level),
                                             shape(kFsr3ReduceTargets[0], {lw, lh}));
        }
        const GraphResource hist_color_last =
            fb->import("fsr3_hist_color_last", frames.color.at(last));
        const GraphResource hist_color_next =
            fb->import("fsr3_hist_color_next", frames.color.at(next));
        const GraphResource hist_luma_last =
            fb->import("fsr3_hist_luma_last", frames.luma.at(last));
        const GraphResource hist_luma_next =
            fb->import("fsr3_hist_luma_next", frames.luma.at(next));
        const GraphResource hist_accum_last =
            fb->import("fsr3_hist_accum_last", frames.accumulation.at(last));
        const GraphResource hist_accum_next =
            fb->import("fsr3_hist_accum_next", frames.accumulation.at(next));
        const GraphResource hist_lumas_last =
            fb->import("fsr3_hist_lumas_last", frames.lumas.at(last));
        const GraphResource hist_lumas_next =
            fb->import("fsr3_hist_lumas_next", frames.lumas.at(next));
        const GraphResource reconstructed = fb->import("fsr_reconstructed", {});
        WGPUBuffer recon_buf = fsr2_textures_.reconstructed;
        const std::uint64_t recon_bytes = fsr2_textures_.reconstructed_bytes;
        if (frames.clock.frames == 0) {
            fb->graph.add_pass(
                {.name = "fsr3_clear_history",
                 .kind = GraphPassKind::Render,
                 .reads = {},
                 .writes = {hist_color_last, hist_luma_last, hist_accum_last, hist_lumas_last}},
                [fb, hist_color_last, hist_luma_last, hist_accum_last,
                 hist_lumas_last](const detail::GraphContext&) {
                    for (const GraphResource r :
                         {hist_color_last, hist_luma_last, hist_accum_last, hist_lumas_last}) {
                        clear_texture(fb->encoder, fb->view(r));
                    }
                });
        }
        const auto add_draw = [&](std::string_view name, bool is_rcas, std::size_t which,
                                  WGPUBindGroupLayout layout, std::uint32_t offset,
                                  const std::vector<GraphResource>& reads,
                                  const std::vector<GraphResource>& writes,
                                  std::vector<GraphResource> sources, bool with_storage,
                                  bool commit = false) {
            fb->graph.add_pass(
                {.name = std::string(name),
                 .kind = GraphPassKind::Render,
                 .reads = reads,
                 .writes = writes},
                [this, fb, &frames, is_rcas, which, layout, offset, recon_buf, recon_bytes,
                 with_storage, commit, next, view_projection, jitter, writes,
                 sources = std::move(sources)](const detail::GraphContext&) {
                    std::array<WGPUBindGroupEntry, 8> entries{};
                    std::size_t bound = 0;
                    for (const GraphResource source : sources) {
                        WGPUBindGroupEntry& entry = entries.at(bound);
                        entry = WGPU_BIND_GROUP_ENTRY_INIT;
                        entry.binding = static_cast<std::uint32_t>(bound++);
                        entry.textureView = fb->view(source);
                    }
                    WGPUBindGroup textures = bind_group(
                        layout, std::span<const WGPUBindGroupEntry>(entries.data(), bound));
                    std::array<WGPURenderPassColorAttachment, 4> colors{};
                    std::size_t count = 0;
                    for (const GraphResource target : writes) {
                        WGPURenderPassColorAttachment& color = colors.at(count++);
                        color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
                        color.view = fb->view(target);
                        color.loadOp = WGPULoadOp_Clear;
                        color.storeOp = WGPUStoreOp_Store;
                    }
                    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
                    descriptor.colorAttachmentCount = count;
                    descriptor.colorAttachments = colors.data();
                    WGPURenderPassEncoder render =
                        wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
                    WGPURenderPipeline pipe = is_rcas ? fsr2_pipeline(Fsr2Pass::Rcas)
                                                      : fsr3_pipeline(static_cast<Fsr3Pass>(which));
                    wgpuRenderPassEncoderSetPipeline(render, pipe);
                    WGPUBindGroup storage_group = nullptr;
                    if (with_storage) {
                        const std::array recon_entries{buffer_entry(0, recon_buf, recon_bytes)};
                        storage_group = bind_group(fsr2_storage_layout_, recon_entries);
                        wgpuRenderPassEncoderSetBindGroup(render, 0, storage_group, 0, nullptr);
                    }
                    wgpuRenderPassEncoderSetBindGroup(render, 2, textures, 0, nullptr);
                    wgpuRenderPassEncoderSetBindGroup(
                        render, 3, is_rcas ? fsr2_uniforms_group_ : fsr3_uniforms_group_, 1,
                        &offset);
                    wgpuRenderPassEncoderDraw(render, 3, 1, 0, 0);
                    wgpuRenderPassEncoderEnd(render);
                    wgpuRenderPassEncoderRelease(render);
                    wgpuBindGroupRelease(textures);
                    if (storage_group != nullptr) {
                        wgpuBindGroupRelease(storage_group);
                    }
                    if (commit) {
                        frames.last = next;
                        frames.view_projection = view_projection;
                        frames.jitter = jitter;
                    }
                });
        };
        const auto add_fsr3 = [&](std::string_view name, Fsr3Pass which,
                                  const std::vector<GraphResource>& reads,
                                  const std::vector<GraphResource>& writes,
                                  std::vector<GraphResource> sources, std::uint32_t offset) {
            const auto index = static_cast<std::size_t>(which);
            add_draw(name, false, index, fsr3_textures_layouts_.at(index), offset, reads, writes,
                     std::move(sources), which == Fsr3Pass::Reactivity);
        };
        add_fsr3("fsr3_prepare", Fsr3Pass::Prepare, {depth_res, velocity_res, color_res},
                 {dilated_depth, dilated_motion, farthest_depth, hist_luma_next},
                 {depth_res, velocity_res, color_res}, uniform_offsets[0]);
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        for (const std::int32_t step : {0, 1}) {
            const std::uint32_t offset = uniform_offsets.at(static_cast<std::size_t>(1 + step));
            fb->graph.add_pass(
                {.name = step == 0 ? "fsr3_reconstruct_clear" : "fsr3_reconstruct_scatter",
                 .kind = GraphPassKind::Compute,
                 .reads = {dilated_depth, dilated_motion},
                 .writes = {reconstructed}},
                [this, fb, dilated_depth, dilated_motion, recon_buf, recon_bytes, offset, sw,
                 sh](const detail::GraphContext&) {
                    fb->end_compute_pass();
                    std::array<WGPUBindGroupEntry, 2> dilated{};
                    for (std::uint32_t slot = 0; slot < dilated.size(); ++slot) {
                        dilated.at(slot) = WGPU_BIND_GROUP_ENTRY_INIT;
                        dilated.at(slot).binding = slot;
                    }
                    dilated[0].textureView = fb->view(dilated_depth);
                    dilated[1].textureView = fb->view(dilated_motion);
                    const std::array recon_entries{buffer_entry(0, recon_buf, recon_bytes)};
                    WGPUBindGroup inputs = bind_group(fsr2_compute_textures_layout_, dilated);
                    WGPUBindGroup outputs = bind_group(fsr2_compute_storage_layout_, recon_entries);
                    WGPUComputePassEncoder compute =
                        wgpuCommandEncoderBeginComputePass(fb->encoder, nullptr);
                    wgpuComputePassEncoderSetPipeline(compute, fsr3_reconstruct_pipeline());
                    wgpuComputePassEncoderSetBindGroup(compute, 0, inputs, 0, nullptr);
                    wgpuComputePassEncoderSetBindGroup(compute, 1, outputs, 0, nullptr);
                    wgpuComputePassEncoderSetBindGroup(compute, 2, fsr3_compute_uniforms_group_, 1,
                                                       &offset);
                    wgpuComputePassEncoderDispatchWorkgroups(
                        compute, (sw + kFsr2Threads - 1) / kFsr2Threads,
                        (sh + kFsr2Threads - 1) / kFsr2Threads, 1);
                    wgpuComputePassEncoderEnd(compute);
                    wgpuComputePassEncoderRelease(compute);
                    wgpuBindGroupRelease(inputs);
                    wgpuBindGroupRelease(outputs);
                });
        }
        add_fsr3("fsr3_pyramid", Fsr3Pass::Pyramid,
                 {farthest_depth, dilated_motion, hist_luma_next, hist_luma_last},
                 {farthest_half, levels[0]},
                 {farthest_depth, dilated_motion, hist_luma_next, hist_luma_last},
                 uniform_offsets[0]);
        for (std::uint32_t level = 1; level < kFsr3ShadingLevels; ++level) {
            add_fsr3("fsr3_reduce_" + std::to_string(level), Fsr3Pass::Reduce,
                     {levels.at(level - 1)}, {levels.at(level)}, {levels.at(level - 1)},
                     uniform_offsets.at(static_cast<std::size_t>(2 + level)));
        }
        add_fsr3("fsr3_shading_change", Fsr3Pass::ShadingChange, {levels[0], levels[1], levels[2]},
                 {shading_change}, {levels[0], levels[1], levels[2]}, uniform_offsets[0]);
        add_fsr3("fsr3_reactivity", Fsr3Pass::Reactivity,
                 {dilated_motion, dilated_depth, shading_change, hist_accum_last, reconstructed},
                 {masks, hist_accum_next},
                 {dilated_motion, dilated_depth, shading_change, hist_accum_last},
                 uniform_offsets[0]);
        add_fsr3("fsr3_lock", Fsr3Pass::Lock, {hist_luma_next}, {new_locks}, {hist_luma_next},
                 uniform_offsets[0]);
        add_fsr3("fsr3_instability", Fsr3Pass::Instability,
                 {dilated_motion, masks, hist_luma_next, hist_lumas_last},
                 {hist_lumas_next, instability},
                 {dilated_motion, masks, hist_luma_next, hist_lumas_last}, uniform_offsets[0]);
        add_fsr3("fsr3_accumulate", Fsr3Pass::Accumulate,
                 {color_res, dilated_motion, instability, farthest_half, masks, hist_color_last,
                  new_locks},
                 {hist_color_next},
                 {color_res, dilated_motion, instability, farthest_half, masks, hist_color_last,
                  new_locks},
                 uniform_offsets[0]);
        const auto rcas_idx = static_cast<std::size_t>(Fsr2Pass::Rcas);
        add_draw("fsr3_rcas", true, rcas_idx, fsr2_textures_layouts_.at(rcas_idx),
                 uniform_offsets[0], {hist_color_next}, {out_res}, {hist_color_next}, false, true);
    }

    void add_ssr_passes(FrameBindings* fb, const Scene3D& scene, const SsrCamera& camera,
                        const SsrHistory& history, const SsrCamera& prev_camera,
                        detail::GraphResource prepass_depth_res,
                        detail::GraphResource prepass_normals_res, detail::GraphResource screen_res,
                        detail::GraphResource ssr_history_res, detail::GraphResource world_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const SsrPlan plan = ssr_plan(scene.ssr.settings, scene_width_, scene_height_);
        std::array<GraphResource, kSsrTextures> made{};
        made.fill(kNoResource);
        for (std::uint32_t i = 0; i < kSsrTextures; ++i) {
            const PostSize size = plan.sizes.at(i);
            if (size.width != 0 && i != kSsrFinal) {
                const SsrFormat format = ssr_format(i);
                made.at(i) = fb->transient(
                    "ssr " + std::to_string(i),
                    color_shape(ssr_gpu_format(format), size, ssr_texel_bytes(format)));
            }
        }
        made.at(kSsrFinal) = screen_res;
        const GraphResource hiz_mips = fb->import("ssr hiz mips", ssr_targets_.hiz_mips);
        const GraphResource color_mips = fb->import("ssr color mips", ssr_targets_.color_mips);
        std::array<bool, kSsrTextures> written{};
        for (const SsrStep& step : plan.steps) {
            if (step.pass == SsrPass::CopyLevels) {
                const bool hiz = step.target == kSsrHizMips;
                std::vector<GraphResource> reads;
                for (std::uint32_t level = 0; level < plan.levels; ++level) {
                    reads.push_back(made.at((hiz ? kSsrHiz : kSsrColor) + level));
                }
                const GraphResource dst_res = hiz ? hiz_mips : color_mips;
                fb->graph.add_pass(
                    {.name = hiz ? "ssr copy hiz levels" : "ssr copy color levels",
                     .kind = GraphPassKind::Copy,
                     .reads = std::move(reads),
                     .writes = {dst_res}},
                    [this, fb, made, plan, hiz](const detail::GraphContext&) {
                        for (std::uint32_t level = 0; level < plan.levels; ++level) {
                            const std::uint32_t index = (hiz ? kSsrHiz : kSsrColor) + level;
                            const PostSize size = plan.sizes.at(index);
                            WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                            from.texture = fb->tex(made.at(index)).texture;
                            WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                            to.texture = hiz ? ssr_targets_.hiz_mips.texture
                                             : ssr_targets_.color_mips.texture;
                            to.mipLevel = level;
                            const WGPUExtent3D extent{.width = size.width,
                                                      .height = size.height,
                                                      .depthOrArrayLayers = 1};
                            wgpuCommandEncoderCopyTextureToTexture(fb->encoder, &from, &to,
                                                                   &extent);
                        }
                    });
                continue;
            }
            const std::uint32_t offset = uniforms_.add(gpu_ssr_uniforms(
                ssr_uniforms(scene.ssr, step, camera, prev_camera, scene_width_, scene_height_)));
            std::vector<GraphResource> reads;
            for (const std::uint32_t index : step.slots) {
                GraphResource resource = kNoResource;
                if (index == kSsrDepthBuffer) {
                    resource = prepass_depth_res;
                } else if (index == kSsrNormals) {
                    resource = prepass_normals_res;
                } else if (index == kSsrLastFrame) {
                    resource = ssr_history_res;
                } else if (index == kSsrWorld) {
                    resource = world_res;
                } else if (index < kSsrTextures && written.at(index)) {
                    resource = made.at(index);
                } else if (index == kSsrHizMips) {
                    resource = hiz_mips;
                } else if (index == kSsrColorMips) {
                    resource = color_mips;
                }
                if (resource != kNoResource && std::ranges::find(reads, resource) == reads.end()) {
                    reads.push_back(resource);
                }
            }
            std::vector<GraphResource> writes{made.at(step.target)};
            written.at(step.target) = true;
            if (step.pass == SsrPass::Trace) {
                writes.push_back(made.at(kSsrMipLevel));
                written.at(kSsrMipLevel) = true;
            }
            fb->graph.add_pass(
                {.name = "ssr " + std::string(ssr_pass_name(step.pass)),
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = std::move(writes)},
                [this, fb, made, step, offset, &history, world_res, prepass_depth_res,
                 prepass_normals_res](const detail::GraphContext&) {
                    std::array<WGPUTextureView, kSsrTextures> views{};
                    for (std::uint32_t i = 0; i < kSsrTextures; ++i) {
                        views.at(i) = made.at(i) != kNoResource ? fb->view(made.at(i)) : nullptr;
                    }
                    encode_ssr_step(fb->encoder, step, offset, history, views, fb->view(world_res),
                                    fb->view(prepass_depth_res), fb->view(prepass_normals_res));
                });
        }
    }

    void encode_ssr_step(WGPUCommandEncoder encoder, const SsrStep& step, std::uint32_t uniforms,
                         const SsrHistory& history,
                         const std::array<WGPUTextureView, kSsrTextures>& views,
                         WGPUTextureView world_target = nullptr,
                         WGPUTextureView prepass_depth_view = nullptr,
                         WGPUTextureView prepass_normals_view = nullptr) {
        std::array<WGPUBindGroupEntry, kSsrSlots> entries{};
        for (std::uint32_t slot = 0; slot < kSsrSlots; ++slot) {
            const std::uint32_t index = step.slots.at(slot);
            WGPUTextureView view = white_.view;
            if (index == kSsrDepthBuffer) {
                view = prepass_depth_view != nullptr ? prepass_depth_view : white_.view;
            } else if (index == kSsrNormals) {
                view = prepass_normals_view != nullptr ? prepass_normals_view : white_.view;
            } else if (index == kSsrHizMips) {
                view = ssr_targets_.hiz_mips.view;
            } else if (index == kSsrColorMips) {
                view = ssr_targets_.color_mips.view;
            } else if (index == kSsrLastFrame) {
                view = history.texture.view;
            } else if (index == kSsrWorld) {
                view = world_target != nullptr ? world_target : white_.view;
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

    static WGPUTextureFormat world_format(const Scene3D& scene, WGPUTextureFormat frame) {
        if (scene.method == RenderMethod::ForwardPlus) {
            return kHdrFormat;
        }
        return (post_processes(scene.post) || detail::uses_effects(scene)) ? kTextureFormat : frame;
    }

    [[nodiscard]] GpuTexture world_texture(const Scene3D& scene) const {
        if (scene.method == RenderMethod::ForwardPlus) {
            return uses_fsr2(scene) ? active_targets_.fsr_color : active_targets_.world;
        }
        return (post_processes(scene.post) || detail::uses_effects(scene))
                   ? active_targets_.post_world
                   : GpuTexture{
                         .texture = frame_texture_, .view = frame_view_, .filter = Filter::Nearest};
    }

    [[nodiscard]] WGPUColor world_clear(const Scene3D& scene) const {
        if (scene.method == RenderMethod::ForwardPlus) {
            const Float4 clear = forward_clear(frame_.clear);
            return {.r = clear[0], .g = clear[1], .b = clear[2], .a = clear[3]};
        }
        return {.r = frame_.clear.r, .g = frame_.clear.g, .b = frame_.clear.b, .a = frame_.clear.a};
    }

    void prepare_exposure(TextureId target, std::uint32_t width, std::uint32_t height) {
        auto& exposure = exposure_histories_[target];
        if (exposure.width != width || exposure.height != height) {
            exposure.measured = false;
            exposure.width = width;
            exposure.height = height;
        }
        if (exposure.brightness[0].texture == nullptr) {
            for (GpuTexture& slot : exposure.brightness) {
                slot = pass_texture(1, 1, kLuminanceFormat);
            }
            exposure.brightness_last = 0;
            exposure.measured = false;
        }
    }

    void release_exposure(ExposureHistory& exposure) {
        for (GpuTexture& slot : exposure.brightness) {
            release_pass_texture(slot);
        }
        exposure = {};
    }

    void forget_exposure(TextureId target) {
        const auto found = exposure_histories_.find(target);
        if (found == exposure_histories_.end()) {
            return;
        }
        release_exposure(found->second);
        exposure_histories_.erase(found);
    }

    Result<WGPURenderPipeline> copy_pipeline_for(WGPUTextureFormat format) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (GpuGraphProbe* probe = active_graph_probe();
            probe != nullptr && probe->reject(GpuGraphProbe::Failure::StageCopy)) {
            return make_error(ErrorCode::PlatformFailure, "rejected compositor stage copy");
        }
#endif
        for (const auto& [made, pipeline] : copy_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        static constexpr std::string_view kCopyVertex = R"wgsl(
@vertex fn vs_main(@builtin(vertex_index) id: u32) -> @builtin(position) vec4<f32> {
    let corner = vec2<f32>(f32((id << 1u) & 2u), f32(id & 2u));
    return vec4<f32>(corner * 2.0 - 1.0, 0.0, 1.0);
}
)wgsl";
        static constexpr std::string_view kCopyFragment = R"wgsl(
@group(0) @binding(0) var src: texture_2d<f32>;
@fragment fn fs_main(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    return textureLoad(src, vec2<i32>(pos.xy), 0);
}
)wgsl";
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kCopyFragmentModule, kCopyFragment);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = pipeline_layouts_.at(kCopyLayout);
        info.vertex.module = module(kCopyVertexModule, kCopyVertex);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        if (pipeline == nullptr) {
            return make_error(ErrorCode::PlatformFailure, "creating a copy pipeline failed");
        }
        copy_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    Result<void> encode_copy(WGPUCommandEncoder encoder, WGPUTextureView source,
                             WGPUTextureView target, WGPUTextureFormat format) {
        auto pipeline = copy_pipeline_for(format);
        if (!pipeline) {
            return pipeline.error();
        }
        WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
        entry.binding = 0;
        entry.textureView = source;
        WGPUBindGroup group = bind_group(copy_textures_layout_, std::span(&entry, 1));
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = target;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.colorAttachmentCount = 1;
        descriptor.colorAttachments = &color;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &descriptor);
        wgpuRenderPassEncoderSetPipeline(pass, pipeline.value());
        wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        wgpuBindGroupRelease(group);
        return {};
    }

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

    static detail::GraphShape color_shape(WGPUTextureFormat format, PostSize size,
                                          std::uint64_t texel_bytes, bool storage = false) {
        static_assert(static_cast<unsigned>(WGPUTextureFormat_ASTC12x12UnormSrgb) < 256U);
        return detail::graph_texture_shape(
            static_cast<std::uint8_t>(format), size.width, size.height, texel_bytes,
            storage ? detail::GraphTextureUsage::Storage : detail::GraphTextureUsage::Color);
    }

    static detail::GraphShape depth_shape(WGPUTextureFormat format, PostSize size) {
        static_assert(static_cast<unsigned>(WGPUTextureFormat_Depth32Float) < 256U);
        return detail::graph_texture_shape(static_cast<std::uint8_t>(format), size.width,
                                           size.height, 4U, detail::GraphTextureUsage::Depth);
    }

    void retire_graph_texture(const GpuTexture& texture) {
        if (texture.texture != nullptr) {
            forget_texture_groups(texture.view);
            pending_textures_.push_back(texture);
        }
    }

    Result<GpuTexture> make_graph_texture(const detail::GraphShape& shape) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (GpuGraphProbe* probe = active_graph_probe(); probe != nullptr) {
            if (probe->reject(GpuGraphProbe::Failure::Allocation)) {
                return make_error(ErrorCode::PlatformFailure, "rejected graph texture allocation");
            }
            ++probe->texture_creations;
        }
#endif
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        const bool depth = ((shape.key >> 57U) & 1U) != 0U;
        const bool storage = ((shape.key >> 56U) & 1U) != 0U;
        info.usage = depth ? (WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding)
                           : (WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment |
                              WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst |
                              (storage ? WGPUTextureUsage_StorageBinding : WGPUTextureUsage_None));
        info.size = {.width = static_cast<std::uint32_t>((shape.key >> 24U) & 0xFFFFFFU),
                     .height = static_cast<std::uint32_t>(shape.key & 0xFFFFFFU),
                     .depthOrArrayLayers = 1};
        info.format = static_cast<WGPUTextureFormat>((shape.key >> 48U) & 0xFFU);
        WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
        if (texture == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "creating a " + std::to_string(info.size.width) + "x" +
                                  std::to_string(info.size.height) +
                                  " texture for the frame graph failed");
        }
        WGPUTextureView view = wgpuTextureCreateView(texture, nullptr);
        if (view == nullptr) {
            wgpuTextureDestroy(texture);
            wgpuTextureRelease(texture);
            return make_error(ErrorCode::PlatformFailure,
                              "creating a view for a frame graph texture failed");
        }
        return GpuTexture{.texture = texture, .view = view, .filter = Filter::Linear};
    }

    void add_forward_post_passes(FrameBindings* fb, const Scene3D& scene, bool clear,
                                 detail::GraphResource world_res, detail::GraphResource depth_res,
                                 detail::GraphResource motion_res, detail::GraphResource frame_res,
                                 detail::GraphResource ldr_res,
                                 std::optional<PendingExposure>& pending_exposure,
                                 std::optional<PendingMotionBlur>& pending_motion_blur) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const PostProcess& post = scene.post;
        if (clear) {
            const WGPUColor clear_val = world_clear(scene);
            fb->graph.add_pass({.name = "forward_clear",
                                .kind = GraphPassKind::Render,
                                .reads = {},
                                .writes = {world_res}},
                               [fb, world_res, clear_val](const detail::GraphContext&) {
                                   clear_texture(fb->encoder, fb->view(world_res), clear_val);
                               });
        }
        if (detail::uses_effects(scene)) {
            add_effect_passes(fb, scene, EffectCallback::PostUpscale, nullptr, false, false,
                              world_res, kNoResource, kNoResource, false);
        }
        const bool post_tonemap = !detail::effects_at(scene, EffectCallback::PostTonemap).empty() &&
                                  ldr_res != kNoResource;
        const GraphResource tonemap_target_res = post_tonemap ? ldr_res : frame_res;
        WGPUSampler sampler = sampler_for({.filter = Filter::Linear, .repeat = false});
        const auto transient = [&](std::string_view name, PostSize size,
                                   WGPUTextureFormat fmt = kHdrFormat) {
            return fb->transient(name, color_shape(fmt, size, wgpu_format_bytes(fmt)));
        };
        auto glow_levels = std::make_shared<std::array<GraphResource, kMaxGlowLevels>>();
        glow_levels->fill(kNoResource);
        GraphResource scene_world = world_res;
        GraphResource brightness = kNoResource;
        const auto emit_pass = [this, fb, sampler,
                                glow_levels](GraphResource target_res, WGPUTextureFormat format,
                                             std::uint32_t uniform_offset, GraphResource source_res,
                                             bool levels, WGPUTextureView lut,
                                             GraphResource measured_res = kNoResource,
                                             GraphResource depth_r = kNoResource,
                                             GraphResource dof_world_r = kNoResource,
                                             GraphResource level_base_res = kNoResource) {
            const bool from_level = level_base_res != kNoResource;
            std::array<WGPUTextureView, kForwardPostTextures> views{};
            views.fill(white_.view);
            views[0] = from_level ? fb->view(level_base_res) : fb->view(source_res);
            for (std::size_t i = 0; i < kMaxGlowLevels; ++i) {
                if (levels && glow_levels->at(i) != kNoResource) {
                    views.at(1 + i) = fb->view(glow_levels->at(i));
                }
            }
            views.at(1 + kMaxGlowLevels) = lut;
            if (measured_res != kNoResource) {
                views.at(kBrightnessSlot) = fb->view(measured_res);
            }
            if (from_level) {
                views.at(kLuminanceSourceSlot) = fb->view(source_res);
            }
            if (depth_r != kNoResource) {
                views.at(kDepthSlot) = fb->view(depth_r);
                views.at(kDofWorldSlot) =
                    dof_world_r != kNoResource ? fb->view(dof_world_r) : white_.view;
            }
            std::array<WGPUBindGroupEntry, kForwardPostTextures * 2> entries{};
            for (std::uint32_t slot = 0; slot < kForwardPostTextures; ++slot) {
                WGPUBindGroupEntry& texture = entries.at(slot);
                texture = WGPU_BIND_GROUP_ENTRY_INIT;
                texture.binding = slot;
                texture.textureView = views.at(slot);
                WGPUBindGroupEntry& bound_sampler = entries.at(kForwardPostTextures + slot);
                bound_sampler = WGPU_BIND_GROUP_ENTRY_INIT;
                bound_sampler.binding = kMeshSamplerBinding + slot;
                bound_sampler.sampler = sampler;
            }
            WGPUBindGroup textures = bind_group(forward_textures_layout_, entries);
            WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view = fb->view(target_res);
            color.loadOp = WGPULoadOp_Clear;
            color.storeOp = WGPUStoreOp_Store;
            WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            descriptor.colorAttachmentCount = 1;
            descriptor.colorAttachments = &color;
            WGPURenderPassEncoder pass =
                wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
            wgpuRenderPassEncoderSetPipeline(pass, forward_pipeline_for(format));
            wgpuRenderPassEncoderSetBindGroup(pass, 2, textures, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(pass, 3, forward_uniforms_group_, 1, &uniform_offset);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
            wgpuBindGroupRelease(textures);
        };
        for (const PipelineStage stage : scene.pipeline_order.stages) {
            switch (stage) {
            case PipelineStage::Dof: {
                if (!uses_dof(post)) {
                    break;
                }
                const std::vector<DofStep> steps = dof_plan(post, frame_width_, frame_height_);
                if (steps.empty()) {
                    break;
                }
                const GraphResource dof_input = scene_world;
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
                    return which == DofTexture::World ? dof_input
                                                      : dof.at(static_cast<std::size_t>(which) - 1);
                };
                const PostSize depth_size =
                    uses_fsr2(scene) ? PostSize{.width = scene_width_, .height = scene_height_}
                                     : PostSize{};
                for (const DofStep& step : steps) {
                    const GraphResource target = resource(step.target);
                    const GraphResource source = resource(step.source);
                    const std::uint32_t offset =
                        uniforms_.add(dof_uniforms(post, step, scene.projection, depth_size));
                    std::vector<GraphResource> reads{source, depth_res};
                    if (dof_input != source) {
                        reads.push_back(dof_input);
                    }
                    fb->graph.add_pass({.name = "dof",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(reads),
                                        .writes = {target}},
                                       [this, emit_pass, target, source, depth_res, dof_input,
                                        offset](const detail::GraphContext&) {
                                           emit_pass(target, kHdrFormat, offset, source, false,
                                                     white_.view, kNoResource, depth_res,
                                                     dof_input);
                                       });
                }
                scene_world = resource(DofTexture::Out);
                break;
            }
            case PipelineStage::MotionBlur: {
                MotionBlurFrames* blur =
                    uses_motion_blur(scene) ? find_motion_blur_frames(frame_.target) : nullptr;
                if (blur == nullptr) {
                    break;
                }
                const Mat4 view_projection = multiply(scene.projection, scene.camera);
                const Mat4 previous = blur->primed ? blur->view_projection : view_projection;
                pending_motion_blur =
                    PendingMotionBlur{.target = frame_.target, .view_projection = view_projection};
                const PostSize depth_size =
                    uses_fsr2(scene) ? PostSize{.width = scene_width_, .height = scene_height_}
                                     : PostSize{};
                const std::uint32_t offset = uniforms_.add(motion_blur_uniforms(
                    post, frame_width_, frame_height_, reprojection(view_projection, previous),
                    depth_size, motion_res == kNoResource));
                std::vector<GraphResource> reads{scene_world, depth_res};
                if (motion_res != kNoResource) {
                    reads.push_back(motion_res);
                }
                const GraphResource source = scene_world;
                const GraphResource target =
                    transient("motion_blur", {.width = frame_width_, .height = frame_height_});
                fb->graph.add_pass({.name = "motion_blur",
                                    .kind = GraphPassKind::Render,
                                    .reads = std::move(reads),
                                    .writes = {target}},
                                   [this, emit_pass, offset, source, target, depth_res,
                                    motion_res](const detail::GraphContext&) {
                                       emit_pass(target, kHdrFormat, offset, source, false,
                                                 white_.view, kNoResource, depth_res, motion_res);
                                   });
                scene_world = target;
                break;
            }
            case PipelineStage::AutoExposure: {
                const auto found = exposure_histories_.find(frame_.target);
                if (!post.auto_exposure || found == exposure_histories_.end()) {
                    break;
                }
                const ExposureHistory& exposure = found->second;
                const bool set =
                    !exposure.measured || exposure.version != post.auto_exposure_version;
                const std::vector<PostSize> plan = luminance_plan(frame_width_, frame_height_);
                const std::uint8_t cur_idx = exposure.brightness_last;
                const auto next_idx = static_cast<std::uint8_t>(1U - cur_idx);
                const GraphResource last =
                    fb->import("brightness_prev", exposure.brightness.at(cur_idx));
                const GraphResource next_b =
                    fb->import("brightness_next", exposure.brightness.at(next_idx));
                PostSize source_size{.width = frame_width_, .height = frame_height_};
                GraphResource source = scene_world;
                const GraphResource base_world = scene_world;
                for (std::size_t i = 0; i < plan.size(); ++i) {
                    ForwardPass kind =
                        i == 0 ? ForwardPass::LuminanceFirst : ForwardPass::Luminance;
                    if (i > 0 && i + 1 == plan.size() && !set) {
                        kind = ForwardPass::LuminanceFinal;
                    }
                    const bool is_last = i + 1 == plan.size();
                    const GraphResource level = is_last
                                                    ? next_b
                                                    : transient("luminance_" + std::to_string(i),
                                                                plan.at(i), kLuminanceFormat);
                    const std::uint32_t offset = uniforms_.add(
                        luminance_uniforms(post, kind, source_size, plan.at(i), is_last));
                    const GraphResource level_base = i > 0 ? base_world : kNoResource;
                    std::vector<GraphResource> reads{source, last};
                    if (level_base != kNoResource) {
                        reads.push_back(level_base);
                    }
                    fb->graph.add_pass({.name = "luminance",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(reads),
                                        .writes = {level}},
                                       [this, emit_pass, offset, level, source, last,
                                        level_base](const detail::GraphContext&) {
                                           emit_pass(level, kLuminanceFormat, offset, source, false,
                                                     white_.view, last, kNoResource, kNoResource,
                                                     level_base);
                                       });
                    source_size = plan.at(i);
                    source = level;
                }
                brightness = next_b;
                pending_exposure = PendingExposure{.target = frame_.target,
                                                   .next_idx = next_idx,
                                                   .version = post.auto_exposure_version};
                break;
            }
            case PipelineStage::Glow: {
                if (!post.glow) {
                    break;
                }
                const GlowPlan plan = forward_glow_plan(post, frame_width_, frame_height_);
                for (std::size_t i = 0; i < plan.count; ++i) {
                    const PostSize size = plan.sizes.at(i);
                    const ForwardPass kind =
                        i == 0 ? ForwardPass::GlowFirst : ForwardPass::GlowNext;
                    const GraphResource source = i == 0 ? scene_world : glow_levels->at(i - 1);
                    const GraphResource horizontal = transient("glow_h", size);
                    glow_levels->at(i) = transient("glow", size);
                    const GraphResource target = glow_levels->at(i);
                    const std::uint32_t h_offset = uniforms_.add(
                        forward_post_uniforms(post, kind, size.width, size.height, frame_width_,
                                              frame_height_, 0, 0, true));
                    fb->graph.add_pass({.name = "glow_h",
                                        .kind = GraphPassKind::Render,
                                        .reads = {source},
                                        .writes = {horizontal}},
                                       [this, emit_pass, h_offset, source,
                                        horizontal](const detail::GraphContext&) {
                                           emit_pass(horizontal, kHdrFormat, h_offset, source,
                                                     false, white_.view);
                                       });
                    std::vector<GraphResource> reads{horizontal};
                    if (brightness != kNoResource) {
                        reads.push_back(brightness);
                    }
                    const std::uint32_t v_offset = uniforms_.add(
                        forward_post_uniforms(post, kind, size.width, size.height, frame_width_,
                                              frame_height_, 0, 0, false));
                    fb->graph.add_pass({.name = "glow",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(reads),
                                        .writes = {target}},
                                       [this, emit_pass, v_offset, horizontal, target,
                                        brightness](const detail::GraphContext&) {
                                           emit_pass(target, kHdrFormat, v_offset, horizontal,
                                                     false, white_.view, brightness);
                                       });
                }
                break;
            }
            case PipelineStage::Tonemap: {
                WGPUTextureView lut = white_.view;
                TextureDesc lut_desc{};
                if (post.adjustments && post.color_correction != TextureId::None) {
                    const Texture& found = frame_lut_;
                    lut = found.gpu.view;
                    lut_desc = found.desc;
                }
                std::vector<GraphResource> reads{scene_world};
                for (const GraphResource level : *glow_levels) {
                    if (level != kNoResource) {
                        reads.push_back(level);
                    }
                }
                if (brightness != kNoResource) {
                    reads.push_back(brightness);
                }
                const std::uint32_t offset = uniforms_.add(forward_post_uniforms(
                    post, ForwardPass::Tonemap, frame_width_, frame_height_, frame_width_,
                    frame_height_, lut_desc.width, lut_desc.height));
                const WGPUTextureFormat tonemap_format = frame_format_;
                fb->graph.add_pass({.name = "tonemap",
                                    .kind = GraphPassKind::Render,
                                    .reads = std::move(reads),
                                    .writes = {tonemap_target_res}},
                                   [emit_pass, tonemap_target_res, tonemap_format, offset,
                                    scene_world, post_glow = post.glow, lut,
                                    brightness](const detail::GraphContext&) {
                                       emit_pass(tonemap_target_res, tonemap_format, offset,
                                                 scene_world, post_glow, lut, brightness);
                                   });
                if (post_tonemap) {
                    add_effect_passes(fb, scene, EffectCallback::PostTonemap, nullptr, false, false,
                                      ldr_res, kNoResource, kNoResource, false);
                    const WGPUTextureFormat fmt = frame_format_;
                    fb->graph.add_pass({.name = "tonemap_blit",
                                        .kind = GraphPassKind::Copy,
                                        .reads = {ldr_res},
                                        .writes = {frame_res}},
                                       [this, fb, ldr_res, fmt](const detail::GraphContext&) {
                                           fb->status = encode_copy(fb->encoder, fb->view(ldr_res),
                                                                    frame_view_, fmt);
                                       });
                }
                break;
            }
            default:
                break;
            }
        }
    }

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
        depth.depthCompare = WGPUCompareFunction_Equal;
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

    void add_compat_post_passes(FrameBindings* fb, const PostProcess& post, bool clear,
                                detail::GraphResource world_res, detail::GraphResource dest_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        if (clear) {
            const Color clear_color = frame_.clear;
            fb->graph.add_pass({.name = "compat_clear",
                                .kind = GraphPassKind::Render,
                                .reads = {},
                                .writes = {world_res}},
                               [fb, world_res, clear_color](const detail::GraphContext&) {
                                   clear_texture(fb->encoder, fb->view(world_res),
                                                 {.r = clear_color.r,
                                                  .g = clear_color.g,
                                                  .b = clear_color.b,
                                                  .a = clear_color.a});
                               });
        }
        WGPUSampler sampler = sampler_for({.filter = Filter::Linear, .repeat = false});
        const auto emit_pass = [this, fb,
                                sampler](GraphResource target_res, WGPUTextureFormat format,
                                         std::uint32_t uniform_offset, GraphResource source_res,
                                         GraphResource glow_res, WGPUTextureView lut) {
            const std::array<WGPUTextureView, kPostTextures> views{
                fb->view(source_res), glow_res != kNoResource ? fb->view(glow_res) : white_.view,
                lut};
            std::array<WGPUBindGroupEntry, kPostTextures * 2> entries{};
            for (std::uint32_t slot = 0; slot < kPostTextures; ++slot) {
                WGPUBindGroupEntry& texture = entries.at(slot);
                texture = WGPU_BIND_GROUP_ENTRY_INIT;
                texture.binding = slot;
                texture.textureView = views.at(slot);
                WGPUBindGroupEntry& bound_sampler = entries.at(kPostTextures + slot);
                bound_sampler = WGPU_BIND_GROUP_ENTRY_INIT;
                bound_sampler.binding = kSamplerBinding + slot;
                bound_sampler.sampler = sampler;
            }
            WGPUBindGroup textures = bind_group(post_textures_layout_, entries);
            WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view = fb->view(target_res);
            color.loadOp = WGPULoadOp_Clear;
            color.storeOp = WGPUStoreOp_Store;
            WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            descriptor.colorAttachmentCount = 1;
            descriptor.colorAttachments = &color;
            WGPURenderPassEncoder pass =
                wgpuCommandEncoderBeginRenderPass(fb->encoder, &descriptor);
            wgpuRenderPassEncoderSetPipeline(pass, post_pipeline_for(format));
            wgpuRenderPassEncoderSetBindGroup(pass, 2, textures, 0, nullptr);
            wgpuRenderPassEncoderSetBindGroup(pass, 3, post_uniforms_group_, 1, &uniform_offset);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
            wgpuBindGroupRelease(textures);
        };
        const std::array<PostSize, kGlowLevels> sizes = glow_sizes(frame_width_, frame_height_);
        const auto level = [&](std::size_t i, const char* way) {
            return fb->transient(std::string("glow ") + way + " " + std::to_string(i),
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
            const std::uint32_t offset =
                uniforms_.add(post_uniforms(post, kind, sizes.at(to).width, sizes.at(to).height));
            fb->graph.add_pass(
                {.name = name, .kind = GraphPassKind::Render, .reads = {from}, .writes = {into}},
                [this, emit_pass, into, offset, from](const detail::GraphContext&) {
                    emit_pass(into, kTextureFormat, offset, from, kNoResource, white_.view);
                });
        };
        GraphResource glowed = kNoResource;
        if (post.glow) {
            std::array<GraphResource, kGlowLevels> down{};
            down[0] = level(0, "down");
            glow_pass(PostPass::GlowFilter, world_res, 0, down[0]);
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
            const Texture& found = frame_lut_;
            lut = found.gpu.view;
            lut_desc = found.desc;
        }
        std::vector<GraphResource> reads{world_res};
        if (post.glow) {
            reads.push_back(glowed);
        }
        const std::uint32_t offset = uniforms_.add(post_uniforms(
            post, PostPass::Post, frame_width_, frame_height_, lut_desc.width, lut_desc.height));
        const WGPUTextureFormat format = frame_format_;
        fb->graph.add_pass({.name = "post",
                            .kind = GraphPassKind::Render,
                            .reads = std::move(reads),
                            .writes = {dest_res}},
                           [emit_pass, dest_res, format, offset, world_res, glowed,
                            lut](const detail::GraphContext&) {
                               emit_pass(dest_res, format, offset, world_res, glowed, lut);
                           });
    }

    GpuTexture create_gpu_texture(const TextureDesc& desc, TextureFormat stored) {
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        if (desc.render_target) {
            info.usage |= WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
        }
        info.size = {.width = desc.width, .height = desc.height, .depthOrArrayLayers = 1};
        info.mipLevelCount = effective_mip_levels(desc);
        info.format = gpu_format(stored, desc.srgb);
        WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
        return {.texture = texture,
                .view = wgpuTextureCreateView(texture, nullptr),
                .filter = desc.filter};
    }

    static void destroy_gpu_texture(const GpuTexture& gpu) {
        if (gpu.texture == nullptr) {
            return;
        }
        if (gpu.view != nullptr) {
            wgpuTextureViewRelease(gpu.view);
        }
        wgpuTextureDestroy(gpu.texture);
        wgpuTextureRelease(gpu.texture);
    }

    Result<void> upload_texels(WGPUTexture texture, const TextureDesc& desc, TextureFormat stored,
                               std::span<const std::uint8_t> texels) {
        if (stored == desc.format) {
            write_texels(texture, desc, texels);
            return {};
        }
        TextureDesc decoded_desc = desc;
        decoded_desc.format = stored;
        const std::uint32_t levels = effective_mip_levels(desc);
        std::vector<std::uint8_t> decoded;
        decoded.reserve(static_cast<std::size_t>(texture_bytes(decoded_desc)));
        std::size_t offset = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto [w, h] = mip_size(desc.width, desc.height, level);
            const std::size_t level_bytes = texture_mip_bytes(desc.format, w, h);
            auto pixels = decode_mip_texels(desc.format, w, h, texels.subspan(offset, level_bytes),
                                            desc.srgb);
            if (!pixels) {
                return pixels.error();
            }
            decoded.insert(decoded.end(), pixels.value().begin(), pixels.value().end());
            offset += level_bytes;
        }
        write_texels(texture, decoded_desc, decoded);
        return {};
    }

    void write_texels(WGPUTexture texture, const TextureDesc& desc,
                      std::span<const std::uint8_t> texels) {
        const std::uint32_t levels = effective_mip_levels(desc);
        const bool compressed = is_compressed(desc.format);
        std::size_t offset = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto [w, h] = mip_size(desc.width, desc.height, level);
            const std::size_t level_bytes = texture_mip_bytes(desc.format, w, h);
            const std::uint32_t blocks_x = (w + 3U) / 4U;
            const std::uint32_t blocks_y = (h + 3U) / 4U;
            WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            destination.texture = texture;
            destination.mipLevel = level;
            WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            layout.bytesPerRow =
                compressed ? blocks_x * 16U : static_cast<std::uint32_t>(level_bytes / h);
            layout.rowsPerImage = compressed ? blocks_y : h;
            const WGPUExtent3D extent{.width = compressed ? blocks_x * 4U : w,
                                      .height = compressed ? blocks_y * 4U : h,
                                      .depthOrArrayLayers = 1};
            wgpuQueueWriteTexture(queue_, &destination, texels.data() + offset, level_bytes,
                                  &layout, &extent);
            offset += level_bytes;
        }
    }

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

    void forget_texture_groups(WGPUTextureView view) {
        if (view == nullptr) {
            return;
        }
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

    void upload_frame() {
        const std::uint64_t total = frame_vertex_count() * sizeof(Vertex2D);
        if (total > vertex_capacity_) {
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
        active_target_destroyed_ = false;
        frame_ = frame;
        frame_lut_ = {};
        if (frame.scene && !frame.scene->capture && frame.scene->post.adjustments &&
            frame.scene->post.color_correction != TextureId::None) {
            frame_lut_ = textures_.at(frame.scene->post.color_correction);
        }
        graph_report_ = {};
        active_targets_ = {};
        effects_frame_.reset();
        transient_pool_.next_frame(
            [this](const GpuTexture& texture) { retire_graph_texture(texture); });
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
        cluster_jobs_.clear();
        cluster_scratch_words_ = 0;
        cluster_out_indices_ = 0;
        cluster_cull_ready_ = false;
        cluster_cull_error_.reset();
        cluster_shadow_jobs_.clear();
        cluster_shadow_assignments_.clear();
        cluster_shadow_scratch_words_ = 0;
        cluster_shadow_out_indices_ = 0;
        cluster_shadow_cull_ready_ = false;
        shadow_plan_.reset();
        radiance_prepared_ = false;
        radiance_draws_ = false;
        particle_vertices_ = 0;
    }

    void invalidate_failed_frame() {
        if (!frame_.scene || frame_.scene->capture) {
            return;
        }
        const TextureId target = frame_.target;
        if (TaaHistory* history = find_taa_history(target)) {
            history->frames = 0;
            history->last = 0;
            history->primed = false;
        }
        if (Fsr2Frames* frames = find_fsr2_frames(target)) {
            frames->clock = {};
            frames->last = 0;
            frames->jitter = {};
            frames->view_projection = {};
        }
        if (MotionBlurFrames* blur = find_motion_blur_frames(target)) {
            blur->primed = false;
        }
        forget_ssr_history(target);
        forget_hzb_history(target);
        forget_generation_frames(target);
        forget_compositor_history(target);
        forget_fog_frames(target);
        forget_sdfgi_frames(target);
        forget_exposure(target);
    }

    void forget_target_histories(TextureId target) {
        forget_exposure(target);
        forget_ssr_history(target);
        forget_compositor_history(target);
        forget_taa_history(target);
        forget_hzb_history(target);
        forget_fsr2_frames(target);
        forget_fog_frames(target);
        forget_generation_frames(target);
        forget_motion_blur_frames(target);
        forget_sdfgi_frames(target);
    }

    void finish_frame(bool success = true) {
        if (!success) {
            if (radiance_draws_) {
                radiance_.key.reset();
            }
            invalidate_failed_frame();
        }
        advance_mesh_history(frame_, success, mesh_draws_, meshes_);
        if (std::exchange(active_target_destroyed_, false)) {
            forget_target_histories(frame_.target);
        }
        sdfgi_work_.reset();
        active_targets_ = {};
        effects_frame_.reset();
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
        cluster_jobs_.clear();
        cluster_scratch_words_ = 0;
        cluster_out_indices_ = 0;
        cluster_cull_ready_ = false;
        cluster_cull_error_.reset();
        cluster_shadow_jobs_.clear();
        cluster_shadow_assignments_.clear();
        cluster_shadow_scratch_words_ = 0;
        cluster_shadow_out_indices_ = 0;
        cluster_shadow_cull_ready_ = false;
        shadow_plan_.reset();
        radiance_prepared_ = false;
        radiance_draws_ = false;
        particle_vertices_ = 0;
        clear_particle_jobs();
        in_frame_ = false;
        harvest_cluster_feedback();
        release_pending();
        for (const ShaderId shader : std::exchange(retired_shaders_, {})) {
            release_shader(shader);
        }
#ifdef SLASH_RENDER_TEST_HOOKS
        if (GpuGraphProbe* probe = active_graph_probe(); probe != nullptr) {
            probe->compositor_history_maps =
                static_cast<std::uint32_t>(compositor_histories_.size());
            probe->target_history_maps = static_cast<std::uint32_t>(
                exposure_histories_.size() + ssr_histories_.size() + compositor_histories_.size() +
                taa_histories_.size() + hzb_histories_.size() + fsr2_frames_.size() +
                fog_frames_.size() + generation_frames_.size() + motion_blur_frames_.size() +
                sdfgi_frames_.size());
        }
#endif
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
        for (WGPUShaderModule mod : pending_modules_) {
            wgpuShaderModuleRelease(mod);
        }
        pending_modules_.clear();
        for (WGPUBindGroup group : pending_bind_groups_) {
            wgpuBindGroupRelease(group);
        }
        pending_bind_groups_.clear();
        release_pending_buffers();
    }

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
    static constexpr std::size_t kFsr2Modules = 30;
    static constexpr std::size_t kFsr2ReconstructModule = kFsr2Modules + (2 * kFsr2Passes);
    static constexpr std::size_t kFogModule = kFsr2ReconstructModule + 1;
    static constexpr std::size_t kFogSkyVertexModule = kFogModule + 1;
    static constexpr std::size_t kFogSkyFragmentModule = kFogModule + 2;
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
    static constexpr std::size_t kClusterCullModule = kMeshBlendFragmentModule + 1;
    static constexpr std::size_t kYuvVertexModule = kClusterCullModule + 1;
    static constexpr std::size_t kYuvFragmentModule = kYuvVertexModule + 1;
    static constexpr std::size_t kYuvMipVertexModule = kYuvFragmentModule + 1;
    static constexpr std::size_t kYuvMipFragmentModule = kYuvMipVertexModule + 1;
    static constexpr std::size_t kShadowInstancedVertexModule = kYuvMipFragmentModule + 1;
    static constexpr std::size_t kCopyVertexModule = kShadowInstancedVertexModule + 1;
    static constexpr std::size_t kCopyFragmentModule = kCopyVertexModule + 1;
    static constexpr std::size_t kVisWriteVertexModule = kCopyFragmentModule + 1;
    static constexpr std::size_t kVisWriteFragmentModule = kVisWriteVertexModule + 1;
    static constexpr std::size_t kVisResolveVertexModule = kVisWriteFragmentModule + 1;
    static constexpr std::size_t kVisResolveFragmentModule = kVisResolveVertexModule + 1;
    static constexpr std::size_t kVisResolveMotionFragmentModule = kVisResolveFragmentModule + 1;
    static constexpr std::size_t kVisMaterialFragmentModule = kVisResolveMotionFragmentModule + 1;
    static constexpr std::size_t kVisMeshBlendFragmentModule = kVisMaterialFragmentModule + 1;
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
    static constexpr std::size_t kFsr2Layout = 15;
    static constexpr std::size_t kFsr2ReconstructLayout = kFsr2Layout + kFsr2Passes;
    static constexpr std::size_t kFogLayout = kFsr2ReconstructLayout + 1;
    static constexpr std::size_t kFogSkyLayout = kFogLayout + 1;
    static constexpr std::size_t kFsr3Layout = kFogSkyLayout + 1;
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
    static constexpr std::size_t kClusterCullLayout = kMeshBlendIdLayout + 1;
    static constexpr std::size_t kHzbLayout = kClusterCullLayout + 1;
    static constexpr std::size_t kShadowInstancedLayout = kHzbLayout + 1;
    static constexpr std::size_t kCopyLayout = kShadowInstancedLayout + 1;
    static constexpr std::size_t kVisWriteLayout = kCopyLayout + 1;
    static constexpr std::size_t kVisResolveLayout = kVisWriteLayout + 1;
    static constexpr std::size_t kVisMaterialLayout = kVisResolveLayout + 1;
    static constexpr std::size_t kVisMeshBlendLayout = kVisMaterialLayout + 1;

    WGPUInstance instance_;
    WGPUDevice device_;
    WGPUQueue queue_;
    SDL_Window* window_;
    WGPUSurface surface_ = nullptr;
    WGPUTextureFormat surface_format_ = WGPUTextureFormat_BGRA8Unorm;
    std::uint32_t surface_width_ = 0;
    std::uint32_t surface_height_ = 0;
    bool can_wait_ = false;
    [[nodiscard]] bool texture_is_srgb(TextureId id) const {
        if (id == TextureId::None) {
            return false;
        }
        const auto it = textures_.find(id);
        return it != textures_.end() && it->second.desc.srgb;
    }

    [[nodiscard]] MeshSurfaceUniforms surface_uniforms(const MeshDraw& draw) const {
        MeshSurfaceUniforms surface = mesh_surface_uniforms(draw.material, draw.layers);
        apply_mesh_srgb_flags(surface, draw.material,
                              [this](TextureId id) { return texture_is_srgb(id); });
        return surface;
    }

    std::array<bool, 6> sampled_{true, false, false, true, true, false};
    std::array<WGPUShaderModule, kVisMeshBlendFragmentModule + 1> modules_{};
    std::vector<Pipeline> pipelines_;
    std::unordered_map<ShaderId, GameShader> game_shaders_;
    std::vector<ShaderId> retired_shaders_;
    std::uint32_t next_shader_ = 1;
    std::array<WGPUComputePipeline, kComputeKinds> compute_pipelines_{};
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
    WGPUBindGroupLayout mesh_game_fragment_layout_ = nullptr;
    WGPUBindGroupLayout mesh_game_vertex_layout_ = nullptr;
    WGPUBindGroupLayout game_shadow_textures_layout_ = nullptr;
    WGPUBindGroupLayout shadow_game_vertex_layout_ = nullptr;
    WGPUBindGroupLayout shadow_game_fragment_layout_ = nullptr;
    WGPUBindGroupLayout mesh_clusters_layout_ = nullptr;
    WGPUBindGroupLayout mesh_instances_layout_ = nullptr;
    WGPUBindGroupLayout shadow_vertex_layout_ = nullptr;
    WGPUBindGroupLayout shadow_instanced_vertex_layout_ = nullptr;
    WGPUBindGroupLayout shadow_fragment_layout_ = nullptr;
    Result<WGPURenderPipeline> yuv_pipeline_for(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : yuv_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kYuvFragmentModule, shaders::kYuvToRgbaFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = yuv_pipeline_layout_;
        info.vertex.module = module(kYuvVertexModule, shaders::kYuvToRgbaVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        if (can_wait_) {
            if (auto errors = scoped_errors(); !errors) {
                if (pipeline != nullptr) {
                    wgpuRenderPipelineRelease(pipeline);
                }
                return errors.error();
            }
        }
        if (pipeline == nullptr) {
            return make_error(ErrorCode::PlatformFailure, "creating the YUV pipeline failed");
        }
        yuv_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    Result<WGPURenderPipeline> yuv_mip_pipeline_for(WGPUTextureFormat format) {
        for (const auto& [made, pipeline] : yuv_mip_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        if (yuv_mip_layout_ == nullptr) {
            WGPUBindGroupLayoutEntry src_entry = texture_entry(0);
            src_entry.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
            const std::array<WGPUBindGroupLayoutEntry, 1> tex_entries{src_entry};
            WGPUBindGroupLayoutDescriptor layout_desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
            layout_desc.entryCount = tex_entries.size();
            layout_desc.entries = tex_entries.data();
            yuv_mip_layout_ = wgpuDeviceCreateBindGroupLayout(device_, &layout_desc);

            WGPUBindGroupLayoutEntry uni_entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            uni_entry.binding = 0;
            uni_entry.visibility = WGPUShaderStage_Fragment;
            uni_entry.buffer.type = WGPUBufferBindingType_Uniform;
            uni_entry.buffer.hasDynamicOffset = 1;
            uni_entry.buffer.minBindingSize = sizeof(detail::YuvMipUniforms);
            WGPUBindGroupLayoutDescriptor uni_layout_desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
            uni_layout_desc.entryCount = 1;
            uni_layout_desc.entries = &uni_entry;
            yuv_mip_uniforms_layout_ = wgpuDeviceCreateBindGroupLayout(device_, &uni_layout_desc);

            WGPUBufferDescriptor buf_desc = WGPU_BUFFER_DESCRIPTOR_INIT;
            buf_desc.size = 32U * 256U;
            buf_desc.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
            yuv_mip_uniform_buffer_ = wgpuDeviceCreateBuffer(device_, &buf_desc);

            const std::array<WGPUBindGroupLayout, 4> group_layouts{
                empty_layout_, empty_layout_, yuv_mip_layout_, yuv_mip_uniforms_layout_};
            WGPUPipelineLayoutDescriptor pipe_desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            pipe_desc.bindGroupLayoutCount = group_layouts.size();
            pipe_desc.bindGroupLayouts = group_layouts.data();
            yuv_mip_pipeline_layout_ = wgpuDeviceCreatePipelineLayout(device_, &pipe_desc);
        }
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module(kYuvMipFragmentModule, shaders::kYuvMipFragmentWgsl);
        fragment.entryPoint = text_view("fs_main");
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor info = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        info.layout = yuv_mip_pipeline_layout_;
        info.vertex.module = module(kYuvMipVertexModule, shaders::kYuvMipVertexWgsl);
        info.vertex.entryPoint = text_view("vs_main");
        info.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        info.primitive.cullMode = WGPUCullMode_None;
        info.fragment = &fragment;
        WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline(device_, &info);
        if (can_wait_) {
            if (auto errors = scoped_errors(); !errors) {
                if (pipeline != nullptr) {
                    wgpuRenderPipelineRelease(pipeline);
                }
                return errors.error();
            }
        }
        if (pipeline == nullptr) {
            return make_error(ErrorCode::PlatformFailure, "creating the YUV mip pipeline failed");
        }
        yuv_mip_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    WGPUBindGroupLayout post_textures_layout_ = nullptr;
    WGPUBindGroupLayout post_uniforms_layout_ = nullptr;
    struct YuvPlane {
        GpuTexture gpu;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        TextureFormat format = TextureFormat::R8;
    };
    WGPUBindGroupLayout yuv_uniforms_layout_ = nullptr;
    WGPUPipelineLayout yuv_pipeline_layout_ = nullptr;
    WGPUBuffer yuv_uniform_buffer_ = nullptr;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> yuv_pipelines_;
    WGPUBindGroupLayout yuv_mip_layout_ = nullptr;
    WGPUBindGroupLayout yuv_mip_uniforms_layout_ = nullptr;
    WGPUBuffer yuv_mip_uniform_buffer_ = nullptr;
    WGPUPipelineLayout yuv_mip_pipeline_layout_ = nullptr;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> yuv_mip_pipelines_;
    struct YuvMipScratch {
        GpuTexture gpu;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    };
    void ensure_yuv_mip_scratch(YuvMipScratch& scratch, std::uint32_t width, std::uint32_t height,
                                WGPUTextureFormat format) {
        if (scratch.gpu.texture != nullptr && scratch.format == format && scratch.width >= width &&
            scratch.height >= height) {
            return;
        }
        const bool same_format = scratch.format == format;
        const std::uint32_t alloc_w = same_format ? std::max(scratch.width, width) : width;
        const std::uint32_t alloc_h = same_format ? std::max(scratch.height, height) : height;
        if (scratch.gpu.texture != nullptr) {
            forget_texture_groups(scratch.gpu.view);
            destroy_gpu_texture(scratch.gpu);
        }
        WGPUTextureDescriptor info = WGPU_TEXTURE_DESCRIPTOR_INIT;
        info.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst |
                     WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
        info.size = {.width = alloc_w, .height = alloc_h, .depthOrArrayLayers = 1};
        info.mipLevelCount = 1;
        info.format = format;
        WGPUTexture texture = wgpuDeviceCreateTexture(device_, &info);
        scratch = {.gpu = {.texture = texture,
                           .view = wgpuTextureCreateView(texture, nullptr),
                           .filter = Filter::Nearest},
                   .width = alloc_w,
                   .height = alloc_h,
                   .format = format};
    }
    YuvMipScratch yuv_mip_base_{};
    std::array<YuvMipScratch, 2> yuv_mip_scratch_{};
    std::array<YuvPlane, 3> yuv_planes_{};
    std::vector<std::uint8_t> yuv_pack_;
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
    WGPUBindGroupLayout cluster_cull_inputs_layout_ = nullptr;
    WGPUBindGroupLayout cluster_cull_outputs_layout_ = nullptr;
    WGPUBindGroupLayout cluster_cull_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout vis_write_storage_layout_ = nullptr;
    WGPUBindGroupLayout vis_write_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout vis_resolve_storage_layout_ = nullptr;
    WGPUBindGroupLayout vis_material_storage_layout_ = nullptr;
    WGPUBindGroupLayout vis_textures_layout_ = nullptr;
    WGPUBindGroupLayout vis_pass_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout hzb_depth_layout_ = nullptr;
    WGPUBindGroupLayout hzb_output_layout_ = nullptr;
    WGPUBindGroupLayout hzb_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout compositor_textures_layout_ = nullptr;
    WGPUBindGroupLayout compositor_uniforms_layout_ = nullptr;
    WGPUBindGroupLayout compositor_compute_textures_layout_ = nullptr;
    std::array<WGPUBindGroupLayout, kMaxCompositorOutputs> compositor_compute_output_layouts_{};
    WGPUBindGroupLayout compositor_compute_uniforms_layout_ = nullptr;
    std::array<WGPUPipelineLayout, kMaxCompositorOutputs> compositor_compute_pipeline_layouts_{};
    WGPUBindGroupLayout copy_textures_layout_ = nullptr;
    std::array<WGPUPipelineLayout, kVisMeshBlendLayout + 1> pipeline_layouts_{};
    mutable std::map<SamplerKey, WGPUSampler> samplers_;
    GpuTexture white_;
    std::unordered_map<TextureId, Texture> textures_;
    std::uint32_t next_texture_ = 1;
    std::vector<GpuTexture> pending_textures_;
    std::vector<WGPURenderPipeline> pending_pipelines_;
    std::vector<WGPUShaderModule> pending_modules_;
    std::unordered_map<TextureBindings, WGPUBindGroup, BindingsHash> texture_groups_;
    WGPUBuffer vertex_buffer_ = nullptr;
    std::uint64_t vertex_capacity_ = 0;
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
    WGPUBindGroup shadow_instanced_vertex_group_ = nullptr;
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
    WGPUBindGroup cluster_cull_uniforms_group_ = nullptr;
    WGPUBindGroup vis_write_uniforms_group_ = nullptr;
    WGPUBindGroup vis_pass_uniforms_group_ = nullptr;
    GpuTexture vis_buffer_;
    std::uint32_t vis_buffer_width_ = 0;
    std::uint32_t vis_buffer_height_ = 0;
    bool vis_pipelines_failed_ = false;
    std::array<WGPURenderPipeline, 3> vis_write_pipelines_{};
    WGPURenderPipeline vis_resolve_pipeline_ = nullptr;
    WGPURenderPipeline vis_resolve_motion_pipeline_ = nullptr;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> vis_material_pipelines_;
    WGPURenderPipeline vis_mesh_blend_pipeline_ = nullptr;
    std::shared_ptr<AsyncVisBuffer> pending_vis_buffer_;
    std::vector<std::shared_ptr<AsyncVisPipeline>> pending_vis_pipelines_;
    WGPUBindGroup compositor_uniforms_group_ = nullptr;
    WGPUBindGroup compositor_compute_uniforms_group_ = nullptr;
    std::unordered_map<ParticlesId, ParticleSystem> particle_systems_;
    std::uint32_t next_particles_ = 1;
    std::vector<WGPUBuffer> pending_buffers_;
    std::vector<WGPUBindGroup> pending_bind_groups_;
    std::vector<ParticleJob> particle_jobs_;
    std::vector<Word> particle_words_;
    std::optional<std::pair<ParticleProcess, std::uint32_t>> last_material_;
    std::optional<std::pair<ParticleProcess3D, std::uint32_t>> last_material_3d_;
    std::unordered_map<Particles3DId, ParticleSystem3D> particle_systems_3d_;
    std::uint32_t next_particles_3d_ = 1;
    WGPUBuffer particle_data_ = nullptr;
    std::uint64_t particle_capacity_ = 0;
    WGPUBuffer no_source_ = nullptr;
    WGPUBuffer no_target_ = nullptr;
    std::unordered_map<MeshId, Mesh> meshes_;
    std::uint32_t next_mesh_ = 1;
    std::vector<MeshPipeline> mesh_pipelines_;
    LightClusters clusters_;
    StorageBuffer cluster_lights_;
    StorageBuffer fog_items_;
    StorageBuffer cluster_cells_;
    DecalAtlasCache decal_atlas_;
    std::uint64_t decal_atlas_uploaded_ = 0;
    StorageBuffer decal_buffer_;
    StorageBuffer decal_atlas_buffer_;
    WGPUBindGroup cluster_group_ = nullptr;
    std::array<WGPUBuffer, 8> cluster_group_buffers_{};
    struct TargetClusters {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        StorageBuffer cells;
        LightClusters clusters;
        WGPUBindGroup group = nullptr;
        std::array<WGPUBuffer, 8> buffers{};
    };
    std::vector<TargetClusters> mesh_pass_clusters_;
    std::optional<ShadowPlan> shadow_plan_;
    std::array<ShadowAtlasTexture, 2> shadow_atlases_{};
    GpuTexture no_shadows_;
    WGPUSampler shadow_sampler_ = nullptr;
    std::array<WGPURenderPipeline, 3> shadow_pipelines_{};
    std::array<WGPURenderPipeline, 3> shadow_instanced_pipelines_{};
    struct GameShadowPipeline {
        ShaderId game = ShaderId::None;
        CullMode cull = CullMode::Back;
        WGPURenderPipeline pipeline = nullptr;
    };
    std::vector<GameShadowPipeline> game_shadow_pipelines_;
    struct EffectPipeline {
        ShaderId shader{};
        EffectPipelineKey key{};
        WGPURenderPipeline pipeline = nullptr;
    };
    std::vector<EffectPipeline> effect_pipelines_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> copy_pipelines_;
    std::vector<std::uint32_t> effect_uniforms_at_;
    std::unordered_map<TextureBindings, WGPUBindGroup, BindingsHash> game_shadow_groups_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> post_pipelines_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> sky_pipelines_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> forward_pipelines_;
    std::unordered_map<TextureId, ExposureHistory> exposure_histories_;
    ExposureHistory retired_exposure_;
    std::size_t render_target_count_ = 0;
    detail::TransientPool<GpuTexture> transient_pool_;
    detail::FrameGraphReport graph_report_;
    struct SsrTargets {
        GpuTexture hiz_mips;
        GpuTexture color_mips;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        SsrSettings settings;
    };
    std::array<WGPURenderPipeline, 3> normal_pipelines_{};
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> ssao_pipelines_;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> ssr_pipelines_;
    WGPURenderPipeline ssr_trace_pipeline_ = nullptr;
    SsrTargets ssr_targets_;
    std::vector<std::pair<TextureId, SsrHistory>> ssr_histories_;
    std::vector<std::pair<TextureId, CompositorHistory>> compositor_histories_;
    std::unique_ptr<EffectsFrame> effects_frame_;
    std::array<WGPURenderPipeline, 3> motion_pipelines_{};
    WGPURenderPipeline taa_pipeline_ = nullptr;
    WGPURenderPipeline subsurface_pipeline_ = nullptr;
    WGPURenderPipeline subsurface_add_pipeline_ = nullptr;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> mesh_blend_pipelines_;
    std::vector<std::pair<TextureId, TaaHistory>> taa_histories_;
    struct Fsr2Textures {
        WGPUBuffer reconstructed = nullptr;
        std::uint64_t reconstructed_bytes = 0;
        std::array<std::uint32_t, 4> sizes{};
        bool fsr3 = false;
    };
    ActiveTargets active_targets_{};
    std::array<WGPURenderPipeline, kFsr2Passes> fsr2_pipelines_{};
    WGPUComputePipeline fsr2_reconstruct_ = nullptr;
    std::array<WGPURenderPipeline, kFsr3Passes> fsr3_pipelines_{};
    WGPUComputePipeline fsr3_reconstruct_ = nullptr;
    std::vector<std::pair<TextureId, FogFrames>> fog_frames_;
    WGPUComputePipeline fog_pipeline_ = nullptr;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> fog_sky_pipelines_;
    std::vector<std::pair<TextureId, GenerationFrames>> generation_frames_;
    std::vector<std::pair<TextureId, MotionBlurFrames>> motion_blur_frames_;
    WGPUComputePipeline generation_pipeline_ = nullptr;
    std::vector<std::pair<WGPUTextureFormat, WGPURenderPipeline>> generation_draw_pipelines_;
    std::vector<std::pair<TextureId, SdfgiFrames>> sdfgi_frames_;
    WGPUComputePipeline sdfgi_pipeline_ = nullptr;
    WGPUComputePipeline sdfgi_voxelize_pipeline_ = nullptr;
    WGPURenderPipeline sdfgi_gather_pipeline_ = nullptr;
    StorageBuffer sdfgi_items_;
    std::optional<SdfgiWork> sdfgi_work_;
    bool sdfgi_failure_logged_ = false;
    std::unordered_map<SkinId, WebSkin> skins_;
    std::uint32_t next_skin_ = 1;
    std::vector<SkinJob> skin_jobs_;
    std::vector<std::uint32_t> skin_poses_;
    WGPUBuffer skin_poses_buffer_ = nullptr;
    std::uint64_t skin_poses_capacity_ = 0;
    WGPUComputePipeline skin_pipeline_ = nullptr;
    WGPUComputePipeline graph_pipeline_ = nullptr;
    WGPUComputePipeline grains_pipeline_ = nullptr;
    WGPUComputePipeline cull_pipeline_ = nullptr;
    [[nodiscard]] MeshSurfaceUniforms surface_uniforms_for(std::size_t index) const {
        const MeshDraw& draw = mesh_draws_[index];
        const MeshBatch& batch = mesh_batches_[index];
        if (batch.material_id != MaterialId::None) {
            if (const auto found = materials_.find(batch.material_id); found != materials_.end()) {
                MeshSurfaceUniforms surface = found->second.surface;
                surface.options[2] = draw.layers;
                return surface;
            }
        }
        return surface_uniforms(draw);
    }

    struct StoredMaterial {
        Material3D material;
        MeshSurfaceUniforms surface;
        std::uint64_t texture_epoch = 0;
        bool has_textures = false;
    };
    struct PersistentInstance {
        MeshId mesh = MeshId::None;
        MaterialId material = MaterialId::None;
        std::uint32_t slot_base = 0;
        std::uint32_t slot_count = 0;
        std::uint32_t layers = 1;
        ShadowCasting shadows = ShadowCasting::On;
        std::uint32_t lod = 0;
        float lod_bias = 1.0F;
        bool has_motion = false;
    };

    void sync_persistent_cpu_size() {
        const std::uint32_t high = persistent_slots_.high_water();
        scene_instances_cpu_.resize(high);
        scene_records_cpu_.resize(std::size_t{high} * kCullRecordWords);
        dirty_instances_.clip(high);
        dirty_records_.clip(high);
    }

    void write_persistent_instance_data(PersistentInstance& inst, const Mesh& mesh,
                                        const Material3D& material,
                                        std::span<const Mat4> transforms,
                                        std::span<const Mat4> previous_transforms) {
        const bool keep = material.shader != ShaderId::None;
        bool has_motion = false;
        for (std::uint32_t k = 0; k < inst.slot_count; ++k) {
            const std::uint32_t slot = inst.slot_base + k;
            const Mat4& transform = transforms[k];
            const Mat4& previous = previous_transforms.empty() ? transform : previous_transforms[k];
            if (previous != transform) {
                has_motion = true;
            }
            scene_instances_cpu_[slot] = mesh_instance_uniforms(transform, material, previous);
            write_cull_record(std::span<std::uint32_t>(scene_records_cpu_)
                                  .subspan(std::size_t{slot} * kCullRecordWords, kCullRecordWords),
                              transform, mesh.bounds, inst.lod_bias, inst.lod, keep);
        }
        inst.has_motion = has_motion;
        if (inst.slot_count > 0U) {
            dirty_instances_.mark(inst.slot_base, inst.slot_count);
            dirty_records_.mark(inst.slot_base, inst.slot_count);
        }
    }

    void mark_mesh_instances_dirty(MeshId mesh) {
        const auto mesh_it = meshes_.find(mesh);
        if (mesh_it == meshes_.end()) {
            return;
        }
        const Mesh& found = mesh_it->second;
        for (const auto& [inst_id, inst] : instances_) {
            if (inst.mesh != mesh || inst.slot_count == 0U ||
                (inst.lod != kAutoLod && inst.lod >= found.ranges.size())) {
                continue;
            }
            const auto mat_it = materials_.find(inst.material);
            const bool keep =
                mat_it != materials_.end() && mat_it->second.material.shader != ShaderId::None;
            for (std::uint32_t k = 0; k < inst.slot_count; ++k) {
                const std::uint32_t slot = inst.slot_base + k;
                write_cull_record(
                    std::span<std::uint32_t>(scene_records_cpu_)
                        .subspan(std::size_t{slot} * kCullRecordWords, kCullRecordWords),
                    scene_instances_cpu_[slot].model, found.bounds, inst.lod_bias, inst.lod, keep);
            }
            dirty_records_.mark(inst.slot_base, inst.slot_count);
        }
    }

    void upload_persistent_spans(StorageBuffer& storage,
                                 std::span<const std::byte> persistent_bytes, std::uint32_t stride,
                                 std::uint32_t high_water, std::span<const SlotSpan> dirty_spans,
                                 std::span<const std::byte> scratch_bytes, bool full_upload) {
        const std::uint64_t persistent_size = std::uint64_t{high_water} * stride;
        if (full_upload && persistent_size > 0U) {
            wgpuQueueWriteBuffer(queue_, storage.buffer, 0, persistent_bytes.data(),
                                 static_cast<std::size_t>(persistent_size));
        } else {
            for (const SlotSpan& span : dirty_spans) {
                const std::uint64_t byte_at = std::uint64_t{span.start} * stride;
                const std::size_t byte_size = std::size_t{span.count} * stride;
                wgpuQueueWriteBuffer(queue_, storage.buffer, byte_at,
                                     persistent_bytes.data() + byte_at, byte_size);
            }
        }
        if (!scratch_bytes.empty()) {
            wgpuQueueWriteBuffer(queue_, storage.buffer, persistent_size, scratch_bytes.data(),
                                 scratch_bytes.size());
        }
    }

    static constexpr std::uint32_t kNoSlot = std::numeric_limits<std::uint32_t>::max();
    StorageBuffer cull_frame_data_;
    StorageBuffer cull_outputs_;
    StorageBuffer scene_cull_records_;
    StorageBuffer scene_instances_;
    std::unordered_map<MaterialId, StoredMaterial> materials_;
    std::uint32_t next_material_ = 1;
    std::unordered_map<MeshInstanceId, PersistentInstance> instances_;
    std::uint32_t next_instance_ = 1;
    SlotAllocator persistent_slots_;
    DirtySpanTracker dirty_instances_;
    DirtySpanTracker dirty_records_;
    std::vector<MeshInstanceUniforms> scene_instances_cpu_;
    std::vector<std::uint32_t> scene_records_cpu_;
    std::uint64_t texture_epoch_ = 1;
    std::unordered_map<ClusterMeshId, WebGpuClusterMesh> cluster_meshes_;
    std::uint32_t next_cluster_mesh_ = 1;
    std::vector<ClusterCullJob> cluster_jobs_;
    std::uint32_t cluster_scratch_words_ = 0;
    std::uint32_t cluster_out_indices_ = 0;
    bool cluster_cull_ready_ = false;
    bool cluster_cull_pipeline_failed_ = false;
    std::optional<Error> cluster_cull_error_;
    std::vector<ClusterShadowJob> cluster_shadow_jobs_;
    std::vector<std::vector<std::size_t>> cluster_shadow_assignments_;
    std::uint32_t cluster_shadow_scratch_words_ = 0;
    std::uint32_t cluster_shadow_out_indices_ = 0;
    bool cluster_shadow_cull_ready_ = false;
    std::optional<Error> pending_buffer_error_;
    std::vector<std::shared_ptr<AsyncBufferWatch>> active_buffer_watches_;
    std::vector<std::shared_ptr<AsyncHzbPair>> active_hzb_pairs_;
    std::shared_ptr<AsyncClusterPipeline> cluster_cull_async_;
    WGPUComputePipeline cluster_cull_pipeline_ = nullptr;
    std::shared_ptr<AsyncClusterPipeline> hzb_async_;
    WGPUComputePipeline hzb_pipeline_ = nullptr;
    bool hzb_pipeline_failed_ = false;
    std::vector<std::pair<TextureId, std::unique_ptr<HzbHistory>>> hzb_histories_;
    WGPUBindGroup hzb_uniforms_group_ = nullptr;
    StorageBuffer cluster_scratch_;
    StorageBuffer cluster_indices_;
    StorageBuffer cluster_indices_stage_;
    StorageBuffer cluster_shadow_scratch_;
    StorageBuffer cluster_shadow_indices_;
    StorageBuffer cluster_shadow_indices_stage_;
    std::vector<std::shared_ptr<PendingClusterFeedback>> pending_cluster_feedback_;
    std::uint64_t feedback_serial_ = 0;
    WGPUBuffer cluster_hzb_dummy_ = nullptr;
    WGPUBindGroup mesh_instances_group_ = nullptr;
    WGPUBuffer mesh_instances_group_instances_ = nullptr;
    WGPUBuffer mesh_instances_group_cull_ = nullptr;
    std::uint64_t max_storage_binding_ = 128U << 20U;
    std::uint64_t max_buffer_ = 256U << 20U;
    WGPUBuffer no_fog_ = nullptr;
    Fsr2Textures fsr2_textures_;
    std::vector<std::pair<TextureId, Fsr2Frames>> fsr2_frames_;
    struct RadianceCubes {
        CubeTexture raw;
        CubeTexture filtered;
        std::uint32_t size = 0;
        std::optional<RadianceKey> key;
    };
    RadianceCubes radiance_;
    std::vector<CubeTexture> pending_cubes_;
    std::array<WGPURenderPipeline, 2> radiance_pipelines_{};
    WGPUSampler radiance_sampler_ = nullptr;
    CubeTexture no_radiance_;
    std::unordered_map<TextureId, CubeTexture> atlases_;
    CubeTexture probe_raw_;
    std::uint32_t probe_raw_size_ = 0;
    WGPURenderPipeline probe_pipeline_ = nullptr;
    CubeTexture no_probes_;
    StorageBuffer probe_buffer_;
    ScreenArray screen_;
    ScreenArray no_screen_;
    bool radiance_prepared_ = false;
    bool radiance_draws_ = false;

    bool in_frame_ = false;
    bool active_target_destroyed_ = false;
    bool frame_drawn_ = false;
    Frame frame_;
    Texture frame_lut_{};
    WGPUTexture frame_texture_ = nullptr;
    WGPUTextureView frame_view_ = nullptr;
    WGPUTextureFormat frame_format_ = kTextureFormat;
    std::uint32_t frame_width_ = 0;
    std::uint32_t frame_height_ = 0;
    std::uint32_t scene_width_ = 0;
    std::uint32_t scene_height_ = 0;
    std::vector<Vertex2D> vertices_;
    std::vector<Batch> batches_;
    std::uint32_t particle_vertices_ = 0;
    std::vector<MeshDraw> mesh_draws_;
    std::vector<MeshBatch> mesh_batches_;
    VsyncMode vsync_ = VsyncMode::Enabled;
    Stats stats_;
};

}

#ifdef SLASH_RENDER_TEST_HOOKS
void set_webgpu_async_visibility_for_test(bool forced) noexcept {
    force_async_visibility = forced;
}
#endif

bool webgpu_available() {
    return slash_webgpu_ready() != 0;
}

Result<std::unique_ptr<RenderDevice>> create_webgpu_device(const DeviceOptions& options) {
    if (!webgpu_available()) {
        return make_error(ErrorCode::PlatformFailure,
                          "WebGPU doesn't work here: " + take_string(slash_webgpu_unavailable()));
    }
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

}

#endif
