// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "gpu_device.hpp"

#include "checks.hpp"
#include "cluster_cull.hpp"
#include "cluster_cull_shaders.hpp"
#include "cluster_shadow.hpp"
#include "compositor.hpp"
#include "compositor_copy_shaders.hpp"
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
#include "gpu_rays.hpp"
#include "grains_gpu.hpp"
#include "grains_shaders.hpp"
#include "hlsl_compiler.hpp"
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
#include "metalfx.hpp"
#include "native.hpp"
#include "native_copy.hpp"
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
#include "small_clear_shaders.hpp"
#include "small_raster_dxil.hpp"
#include "small_raster_hlsl.hpp"
#include "small_triangle_support.hpp"
#include "small_triangles.hpp"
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
#include "vis_merge_shaders.hpp"
#include "vis_mesh_blend_shaders.hpp"
#include "vis_resolve_motion_shaders.hpp"
#include "vis_resolve_shaders.hpp"
#include "vis_split_shaders.hpp"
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
#include "slash/render/denoiser.hpp"
#include "slash/render/frame_generator.hpp"
#include "slash/render/image.hpp"
#include "slash/render/pipeline_order.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#ifdef SLASH_RENDER_TEST_HOOKS
#include <atomic>
#endif
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::render::detail {
namespace {

#ifdef SLASH_RENDER_TEST_HOOKS
thread_local GpuGraphProbe* graph_probe = nullptr;
#endif

constexpr SDL_GPUTextureFormat kTextureFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kRadianceFormat = SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
constexpr SDL_GPUTextureFormat kHdrFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureFormat kYuvMipScratchFormat = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
constexpr SDL_GPUTextureFormat kLuminanceFormat = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
constexpr SDL_GPUTextureFormat kNormalFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kMeshBlendSlotFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kVelocityFormat = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
constexpr SDL_GPUTextureFormat kVisBufferFormat = SDL_GPU_TEXTUREFORMAT_R32G32_UINT;

constexpr SDL_GPUTextureFormat ssao_gpu_format(SsaoFormat format) {
    switch (format) {
    case SsaoFormat::R16F:
        return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
    case SsaoFormat::RG8:
        return SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
    case SsaoFormat::R8:
        return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    case SsaoFormat::R32F:
        break;
    }
    return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
}

constexpr std::array<std::array<std::uint32_t, 2>, 5> kSsaoShaderGroups{
    {{0, 0}, {1, 3}, {4, 8}, {9, 11}, {12, 14}}};

constexpr std::size_t ssao_shader_group(SsaoPass pass) {
    const auto kind = static_cast<std::uint32_t>(pass);
    std::size_t group = 0;
    while (kSsaoShaderGroups.at(group)[1] < kind) {
        ++group;
    }
    return group;
}

constexpr SDL_GPUTextureFormat ssr_gpu_format(SsrFormat format) {
    switch (format) {
    case SsrFormat::RGBA8:
        return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    case SsrFormat::RGBA16F:
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    case SsrFormat::RGBA32F:
        return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
    case SsrFormat::R8:
        return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    case SsrFormat::R32F:
        break;
    }
    return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
}

struct SsrHistory {
    SDL_GPUTexture* texture = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    SsrCamera camera;
    bool primed = false;
};

struct TaaHistory {
    std::uint64_t frames = 0;
    Mat4 view_projection{};
    std::array<SDL_GPUTexture*, 2> color{};
    std::array<SDL_GPUTexture*, 2> velocity{};
    std::size_t last = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool primed = false;
};

struct DenoiserState {
    std::string added;
    std::unique_ptr<Denoiser> denoiser;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool failed = false;
};

struct GenerationFrames {
    FrameGenerationLayout layout;
    SDL_GPUBuffer* words = nullptr;
    SDL_GPUBuffer* atoms = nullptr;
    SDL_GPUTexture* velocity = nullptr;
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
    std::string added;
    std::unique_ptr<FrameGenerator> generator;
    SDL_GPUTexture* kept_depth = nullptr;
    SDL_GPUTexture* kept_motion = nullptr;
    std::array<std::uint32_t, 2> kept_size{};
    bool kept_now = false;
    bool kept = false;
    Mat4 scene_projection = kNoCamera;
    Mat4 scene_camera = kNoCamera;
};

struct MotionBlurFrames {
    SDL_GPUTexture* velocity = nullptr;
    std::array<std::uint32_t, 2> velocity_size{};
    Mat4 view_projection{};
    bool primed = false;
};

struct Fsr2Frames {
    Fsr2Clock clock;
    Mat4 view_projection{};
    std::array<SDL_GPUTexture*, 2> color{};
    std::array<SDL_GPUTexture*, 2> lock_status{};
    std::array<SDL_GPUTexture*, 2> luma_history{};
    std::array<SDL_GPUTexture*, 2> dilated_motion{};
    std::array<SDL_GPUTexture*, 2> luma{};
    std::array<SDL_GPUTexture*, 2> accumulation{};
    std::array<SDL_GPUTexture*, 2> lumas{};
    std::array<float, 2> jitter{};
    std::size_t last = 0;
    std::array<std::uint32_t, 4> sizes{};
    bool fsr3 = false;
    bool metalfx = false;
    MetalFxScalerPtr scaler;
    std::string added;
    std::unique_ptr<TemporalUpscaler> temporal;
};

struct FogFrames {
    FogClock clock;
    std::array<SDL_GPUBuffer*, 2> density{};
    SDL_GPUBuffer* scratch = nullptr;
    SDL_GPUBuffer* fog = nullptr;
    std::size_t last = 0;
    std::array<std::uint32_t, 3> size{};
};

struct SdfgiFrames {
    SdfgiState state;
    SdfgiLayout layout;
    std::array<SDL_GPUBuffer*, 5> buffers{};
};

constexpr SDL_GPUTextureFormat gpu_format(TextureFormat format, bool srgb = false) {
    switch (format) {
    case TextureFormat::Bc7:
        return srgb ? SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB
                    : SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM;
    case TextureFormat::Astc4x4:
        return srgb ? SDL_GPU_TEXTUREFORMAT_ASTC_4x4_UNORM_SRGB
                    : SDL_GPU_TEXTUREFORMAT_ASTC_4x4_UNORM;
    case TextureFormat::Rgba16F:
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    case TextureFormat::R8:
        return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    case TextureFormat::R16:
        return SDL_GPU_TEXTUREFORMAT_R16_UNORM;
    case TextureFormat::Rgba8:
        return srgb ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : kTextureFormat;
    }
    return kTextureFormat;
}
#ifdef _WIN32
constexpr SDL_GPUShaderFormat kHlslFormats = SDL_GPU_SHADERFORMAT_DXBC;
#else
constexpr SDL_GPUShaderFormat kHlslFormats = 0;
#endif
constexpr std::uint32_t kMinVertexBytes = 64 * 1024;
constexpr std::uint32_t kParticleThreads = 64;
constexpr std::uint32_t kFsr2Threads = 8;

enum class ShaderKind : std::uint8_t { Sprite, Material };
enum class ComputeKind : std::uint8_t { Process, Draw, Emit, Process3D, Sort3D, Mesh3D, Stages3D };
constexpr std::size_t kComputeKinds = 7;

struct ShaderCode {
    std::span<const unsigned char> vertex_spirv;
    std::span<const unsigned char> fragment_spirv;
    std::string_view vertex_msl;
    std::string_view fragment_msl;
    std::string_view hlsl;
};

ShaderCode shader_code(ShaderKind kind) {
    if (kind == ShaderKind::Material) {
        return {.vertex_spirv = shaders::kMaterialVertexSpirv,
                .fragment_spirv = shaders::kMaterialFragmentSpirv,
                .vertex_msl = shaders::kMaterialVertexMsl,
                .fragment_msl = shaders::kMaterialFragmentMsl,
                .hlsl = shaders::kMaterialHlsl};
    }
    return {.vertex_spirv = shaders::kSpriteVertexSpirv,
            .fragment_spirv = shaders::kSpriteFragmentSpirv,
            .vertex_msl = shaders::kSpriteVertexMsl,
            .fragment_msl = shaders::kSpriteFragmentMsl,
            .hlsl = shaders::kSpriteHlsl};
}

enum class Fsr2Pass : std::uint8_t { Luma, Dilate, DepthClip, Lock, Accumulate, Rcas };
constexpr std::size_t kFsr2Passes = 6;

constexpr std::array kFsr2LumaTargets{SDL_GPU_TEXTUREFORMAT_R16_FLOAT};
constexpr std::array kFsr2DilateTargets{SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
                                        SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT,
                                        SDL_GPU_TEXTUREFORMAT_R16_FLOAT};
constexpr std::array kFsr2DepthClipTargets{SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
                                           SDL_GPU_TEXTUREFORMAT_R8G8_UNORM};
constexpr std::array kFsr2LockTargets{SDL_GPU_TEXTUREFORMAT_R16_FLOAT};
constexpr std::array kFsr2AccumulateTargets{SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
                                            SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT,
                                            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM};
constexpr std::array kFsr2RcasTargets{SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT};

struct Fsr2PassCode {
    ShaderCode code;
    std::uint32_t samplers = 1;
    std::uint32_t storage_buffers = 0;
    std::span<const SDL_GPUTextureFormat> targets;
};

Fsr2PassCode fsr2_pass_code(Fsr2Pass pass) {
    switch (pass) {
    case Fsr2Pass::Luma:
        return {.code = {.vertex_spirv = shaders::kFsr2LumaVertexSpirv,
                         .fragment_spirv = shaders::kFsr2LumaFragmentSpirv,
                         .vertex_msl = shaders::kFsr2LumaVertexMsl,
                         .fragment_msl = shaders::kFsr2LumaFragmentMsl,
                         .hlsl = shaders::kFsr2LumaHlsl},
                .targets = kFsr2LumaTargets};
    case Fsr2Pass::Dilate:
        return {.code = {.vertex_spirv = shaders::kFsr2DilateVertexSpirv,
                         .fragment_spirv = shaders::kFsr2DilateFragmentSpirv,
                         .vertex_msl = shaders::kFsr2DilateVertexMsl,
                         .fragment_msl = shaders::kFsr2DilateFragmentMsl,
                         .hlsl = shaders::kFsr2DilateHlsl},
                .samplers = 3,
                .targets = kFsr2DilateTargets};
    case Fsr2Pass::DepthClip:
        return {.code = {.vertex_spirv = shaders::kFsr2DepthClipVertexSpirv,
                         .fragment_spirv = shaders::kFsr2DepthClipFragmentSpirv,
                         .vertex_msl = shaders::kFsr2DepthClipVertexMsl,
                         .fragment_msl = shaders::kFsr2DepthClipFragmentMsl,
                         .hlsl = shaders::kFsr2DepthClipHlsl},
                .samplers = 6,
                .storage_buffers = 1,
                .targets = kFsr2DepthClipTargets};
    case Fsr2Pass::Lock:
        return {.code = {.vertex_spirv = shaders::kFsr2LockVertexSpirv,
                         .fragment_spirv = shaders::kFsr2LockFragmentSpirv,
                         .vertex_msl = shaders::kFsr2LockVertexMsl,
                         .fragment_msl = shaders::kFsr2LockFragmentMsl,
                         .hlsl = shaders::kFsr2LockHlsl},
                .targets = kFsr2LockTargets};
    case Fsr2Pass::Accumulate:
        return {.code = {.vertex_spirv = shaders::kFsr2AccumulateVertexSpirv,
                         .fragment_spirv = shaders::kFsr2AccumulateFragmentSpirv,
                         .vertex_msl = shaders::kFsr2AccumulateVertexMsl,
                         .fragment_msl = shaders::kFsr2AccumulateFragmentMsl,
                         .hlsl = shaders::kFsr2AccumulateHlsl},
                .samplers = 8,
                .targets = kFsr2AccumulateTargets};
    case Fsr2Pass::Rcas:
        break;
    }
    return {.code = {.vertex_spirv = shaders::kFsr2RcasVertexSpirv,
                     .fragment_spirv = shaders::kFsr2RcasFragmentSpirv,
                     .vertex_msl = shaders::kFsr2RcasVertexMsl,
                     .fragment_msl = shaders::kFsr2RcasFragmentMsl,
                     .hlsl = shaders::kFsr2RcasHlsl},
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

constexpr std::array kFsr3PrepareTargets{
    SDL_GPU_TEXTUREFORMAT_R32_FLOAT, SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT,
    SDL_GPU_TEXTUREFORMAT_R16_FLOAT, SDL_GPU_TEXTUREFORMAT_R16_FLOAT};
constexpr std::array kFsr3PyramidTargets{SDL_GPU_TEXTUREFORMAT_R16_FLOAT,
                                         SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT};
constexpr std::array kFsr3ReduceTargets{SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT};
constexpr std::array kFsr3ShadingChangeTargets{SDL_GPU_TEXTUREFORMAT_R8_UNORM};
constexpr std::array kFsr3ReactivityTargets{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                            SDL_GPU_TEXTUREFORMAT_R8_UNORM};
constexpr std::array kFsr3LockTargets{SDL_GPU_TEXTUREFORMAT_R8_UNORM};
constexpr std::array kFsr3InstabilityTargets{SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
                                             SDL_GPU_TEXTUREFORMAT_R16_FLOAT};
constexpr std::array kFsr3AccumulateTargets{SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT};

Fsr2PassCode fsr3_pass_code(Fsr3Pass pass) {
    switch (pass) {
    case Fsr3Pass::Prepare:
        return {.code = {.vertex_spirv = shaders::kFsr3PrepareVertexSpirv,
                         .fragment_spirv = shaders::kFsr3PrepareFragmentSpirv,
                         .vertex_msl = shaders::kFsr3PrepareVertexMsl,
                         .fragment_msl = shaders::kFsr3PrepareFragmentMsl,
                         .hlsl = shaders::kFsr3PrepareHlsl},
                .samplers = 3,
                .targets = kFsr3PrepareTargets};
    case Fsr3Pass::Pyramid:
        return {.code = {.vertex_spirv = shaders::kFsr3PyramidVertexSpirv,
                         .fragment_spirv = shaders::kFsr3PyramidFragmentSpirv,
                         .vertex_msl = shaders::kFsr3PyramidVertexMsl,
                         .fragment_msl = shaders::kFsr3PyramidFragmentMsl,
                         .hlsl = shaders::kFsr3PyramidHlsl},
                .samplers = 4,
                .targets = kFsr3PyramidTargets};
    case Fsr3Pass::Reduce:
        return {.code = {.vertex_spirv = shaders::kFsr3ReduceVertexSpirv,
                         .fragment_spirv = shaders::kFsr3ReduceFragmentSpirv,
                         .vertex_msl = shaders::kFsr3ReduceVertexMsl,
                         .fragment_msl = shaders::kFsr3ReduceFragmentMsl,
                         .hlsl = shaders::kFsr3ReduceHlsl},
                .targets = kFsr3ReduceTargets};
    case Fsr3Pass::ShadingChange:
        return {.code = {.vertex_spirv = shaders::kFsr3ShadingChangeVertexSpirv,
                         .fragment_spirv = shaders::kFsr3ShadingChangeFragmentSpirv,
                         .vertex_msl = shaders::kFsr3ShadingChangeVertexMsl,
                         .fragment_msl = shaders::kFsr3ShadingChangeFragmentMsl,
                         .hlsl = shaders::kFsr3ShadingChangeHlsl},
                .samplers = 3,
                .targets = kFsr3ShadingChangeTargets};
    case Fsr3Pass::Reactivity:
        return {.code = {.vertex_spirv = shaders::kFsr3ReactivityVertexSpirv,
                         .fragment_spirv = shaders::kFsr3ReactivityFragmentSpirv,
                         .vertex_msl = shaders::kFsr3ReactivityVertexMsl,
                         .fragment_msl = shaders::kFsr3ReactivityFragmentMsl,
                         .hlsl = shaders::kFsr3ReactivityHlsl},
                .samplers = 4,
                .storage_buffers = 1,
                .targets = kFsr3ReactivityTargets};
    case Fsr3Pass::Lock:
        return {.code = {.vertex_spirv = shaders::kFsr3LockVertexSpirv,
                         .fragment_spirv = shaders::kFsr3LockFragmentSpirv,
                         .vertex_msl = shaders::kFsr3LockVertexMsl,
                         .fragment_msl = shaders::kFsr3LockFragmentMsl,
                         .hlsl = shaders::kFsr3LockHlsl},
                .targets = kFsr3LockTargets};
    case Fsr3Pass::Instability:
        return {.code = {.vertex_spirv = shaders::kFsr3InstabilityVertexSpirv,
                         .fragment_spirv = shaders::kFsr3InstabilityFragmentSpirv,
                         .vertex_msl = shaders::kFsr3InstabilityVertexMsl,
                         .fragment_msl = shaders::kFsr3InstabilityFragmentMsl,
                         .hlsl = shaders::kFsr3InstabilityHlsl},
                .samplers = 4,
                .targets = kFsr3InstabilityTargets};
    case Fsr3Pass::Accumulate:
        break;
    }
    return {.code = {.vertex_spirv = shaders::kFsr3AccumulateVertexSpirv,
                     .fragment_spirv = shaders::kFsr3AccumulateFragmentSpirv,
                     .vertex_msl = shaders::kFsr3AccumulateVertexMsl,
                     .fragment_msl = shaders::kFsr3AccumulateFragmentMsl,
                     .hlsl = shaders::kFsr3AccumulateHlsl},
            .samplers = 7,
            .targets = kFsr3AccumulateTargets};
}

SDL_GPUColorTargetBlendState blend_state(BlendMode mode) {
    SDL_GPUColorTargetBlendState blend{};
    blend.enable_blend = true;
    blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
    blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    switch (mode) {
    case BlendMode::Mix:
        blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    case BlendMode::Add:
    case BlendMode::Sub:
        blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        if (mode == BlendMode::Sub) {
            blend.color_blend_op = SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
            blend.alpha_blend_op = SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
        }
        break;
    case BlendMode::Mul:
        blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
        blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_DST_ALPHA;
        blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        break;
    case BlendMode::PremulAlpha:
        blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    }
    return blend;
}

Backend backend_of(SDL_GPUDevice* device) {
    const std::string_view name = SDL_GetGPUDeviceDriver(device);
    if (name == "metal") {
        return Backend::Metal;
    }
    if (name == "direct3d12") {
        return Backend::D3D12;
    }
    return Backend::Vulkan;
}

class TransferBuffer {
public:
    TransferBuffer(SDL_GPUDevice* device, SDL_GPUTransferBufferUsage usage, std::uint32_t size)
        : device_(device) {
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = usage;
        info.size = size;
        buffer_ = SDL_CreateGPUTransferBuffer(device, &info);
    }
    TransferBuffer(const TransferBuffer&) = delete;
    TransferBuffer& operator=(const TransferBuffer&) = delete;
    TransferBuffer(TransferBuffer&&) = delete;
    TransferBuffer& operator=(TransferBuffer&&) = delete;
    ~TransferBuffer() {
        if (buffer_ != nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, buffer_);
        }
    }

    [[nodiscard]] SDL_GPUTransferBuffer* get() const { return buffer_; }

private:
    SDL_GPUDevice* device_;
    SDL_GPUTransferBuffer* buffer_ = nullptr;
};

class GpuDevice final : public RenderDevice {
public:
    using RenderDevice::draw;

    GpuDevice(SDL_GPUDevice* device, SDL_Window* window, bool owns_video)
        : device_(device), window_(window), owns_video_(owns_video), backend_(backend_of(device)),
          depth_format_(select_depth_format(device)),
          metalfx_(backend_ == Backend::Metal ? metalfx_support(device) : MetalFxSupport{}),
          vis_buffer_supported_(SDL_GPUTextureSupportsFormat(
              device, kVisBufferFormat, SDL_GPU_TEXTURETYPE_2D,
              SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ)) {}

    GpuDevice(const GpuDevice&) = delete;
    GpuDevice& operator=(const GpuDevice&) = delete;
    GpuDevice(GpuDevice&&) = delete;
    GpuDevice& operator=(GpuDevice&&) = delete;

    ~GpuDevice() override {
        if (frame_commands_ != nullptr) {
            SDL_SubmitGPUCommandBuffer(frame_commands_);
        }
        SDL_WaitForGPUIdle(device_);
        for (SDL_GPUFence* fence : scene_read_fences_) {
            SDL_ReleaseGPUFence(device_, fence);
        }
        scene_read_fences_.clear();
        rays_.reset();
        release_ray_shadows();
        release_pending();
        for (const auto& [id, texture] : textures_) {
            SDL_ReleaseGPUTexture(device_, texture.gpu);
        }
        if (white_ != nullptr) {
            SDL_ReleaseGPUTexture(device_, white_);
        }
        for (const auto& [key, sampler] : samplers_) {
            if (sampler != nullptr) {
                SDL_ReleaseGPUSampler(device_, sampler);
            }
        }
        for (const auto& [key, pipeline] : pipelines_) {
            (void)key;
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (const auto& [key, pipeline] : mesh_pipelines_) {
            (void)key;
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (const auto& [id, mesh] : meshes_) {
            release_mesh(mesh);
        }
        for (SDL_GPUTexture* atlas :
             {shadow_atlases_[0].texture, shadow_atlases_[1].texture, no_shadows_}) {
            if (atlas != nullptr) {
                SDL_ReleaseGPUTexture(device_, atlas);
            }
        }
        if (shadow_sampler_ != nullptr) {
            SDL_ReleaseGPUSampler(device_, shadow_sampler_);
        }
        for (SDL_GPUGraphicsPipeline* pipeline : shadow_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        for (SDL_GPUGraphicsPipeline* pipeline : shadow_instanced_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        for (const auto& [key, pipeline] : game_shadow_pipelines_) {
            (void)key;
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (SDL_GPUComputePipeline* pipeline : compute_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUComputePipeline(device_, pipeline);
            }
        }
        for (const auto& [id, system] : particle_systems_) {
            SDL_ReleaseGPUBuffer(device_, system.buffer);
            if (system.emissions != nullptr) {
                SDL_ReleaseGPUBuffer(device_, system.emissions);
            }
        }
        for (const auto& [id, system] : particle_systems_3d_) {
            for (SDL_GPUBuffer* buffer : {system.buffer, system.keys, system.snapshot}) {
                if (buffer != nullptr) {
                    SDL_ReleaseGPUBuffer(device_, buffer);
                }
            }
        }
        for (SDL_GPUBuffer* unbound : {no_source_, no_target_}) {
            if (unbound != nullptr) {
                SDL_ReleaseGPUBuffer(device_, unbound);
            }
        }
        if (particle_data_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, particle_data_);
            SDL_ReleaseGPUTransferBuffer(device_, particle_transfer_);
        }
        for (const StorageBuffer& storage :
             {cluster_lights_, cluster_cells_, probe_buffer_, decal_buffer_, decal_atlas_buffer_,
              fog_items_, sdfgi_items_}) {
            if (storage.buffer != nullptr) {
                SDL_ReleaseGPUBuffer(device_, storage.buffer);
                SDL_ReleaseGPUTransferBuffer(device_, storage.transfer);
            }
        }
        for (const TargetClusters& target : mesh_pass_clusters_) {
            if (target.cells.buffer != nullptr) {
                SDL_ReleaseGPUBuffer(device_, target.cells.buffer);
                SDL_ReleaseGPUTransferBuffer(device_, target.cells.transfer);
            }
        }
        if (vertex_buffer_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, vertex_buffer_);
        }
        if (vertex_transfer_ != nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, vertex_transfer_);
        }
        for (SDL_GPUShader* shader : shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (SDL_GPUShader* shader : mesh_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        if (clustered_shader_ != nullptr) {
            SDL_ReleaseGPUShader(device_, clustered_shader_);
        }
        if (normal_shader_ != nullptr) {
            SDL_ReleaseGPUShader(device_, normal_shader_);
        }
        for (SDL_GPUGraphicsPipeline* pipeline : normal_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        for (SDL_GPUShader* shader :
             {subsurface_mesh_shader_, subsurface_shaders_[0], subsurface_shaders_[1]}) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (SDL_GPUGraphicsPipeline* pipeline : subsurface_mesh_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        for (const auto& [format, pipeline] : subsurface_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (const auto& [format, pipeline] : subsurface_add_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (SDL_GPUShader* shader :
             {mesh_blend_id_shader_, mesh_blend_shaders_[0], mesh_blend_shaders_[1]}) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (SDL_GPUGraphicsPipeline* pipeline : mesh_blend_id_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        for (const auto& [format, pipeline] : mesh_blend_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        release_vis_resources();
        for (SDL_GPUShader* shader : ssao_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& made : ssao_pipelines_) {
            for (const auto& [format, pipeline] : made) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        for (SDL_GPUShader* shader : ssr_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : ssr_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        if (ssr_trace_shader_ != nullptr) {
            SDL_ReleaseGPUShader(device_, ssr_trace_shader_);
        }
        if (ssr_trace_pipeline_ != nullptr) {
            SDL_ReleaseGPUGraphicsPipeline(device_, ssr_trace_pipeline_);
        }
        release_ssr_targets();
        for (auto& [target, history] : ssr_histories_) {
            pending_release_.push_back(std::exchange(history.texture, nullptr));
        }
        while (!compositor_histories_.empty()) {
            forget_compositor_history(compositor_histories_.back().first);
        }
        while (!taa_histories_.empty()) {
            forget_taa_history(taa_histories_.back().first);
        }
        for (SDL_GPUShader* shader : motion_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (SDL_GPUGraphicsPipeline* pipeline : motion_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        for (SDL_GPUShader* shader : taa_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : taa_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        while (!fsr2_frames_.empty()) {
            forget_fsr2_frames(fsr2_frames_.back().first);
        }
        while (!fog_frames_.empty()) {
            forget_fog_frames(fog_frames_.back().first);
        }
        while (!sdfgi_frames_.empty()) {
            forget_sdfgi_frames(sdfgi_frames_.back().first);
        }
        for (auto& [id, skin] : skins_) {
            release_skin(skin.buffers);
        }
        if (skin_poses_buffer_.buffer != nullptr) {
            SDL_ReleaseGPUBuffer(device_, skin_poses_buffer_.buffer);
            SDL_ReleaseGPUTransferBuffer(device_, skin_poses_buffer_.transfer);
        }
        for (StorageBuffer* storage :
             {&cull_frame_data_, &cull_outputs_, &scene_cull_records_, &scene_instances_,
              &cluster_scratch_, &cluster_args_, &cluster_indices_, &cluster_shadow_scratch_,
              &cluster_shadow_args_, &cluster_shadow_indices_}) {
            if (storage->buffer != nullptr) {
                SDL_ReleaseGPUBuffer(device_, storage->buffer);
            }
            if (storage->transfer != nullptr) {
                SDL_ReleaseGPUTransferBuffer(device_, storage->transfer);
            }
        }
        if (cluster_indices_stage_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, cluster_indices_stage_);
        }
        if (cluster_shadow_indices_stage_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, cluster_shadow_indices_stage_);
        }
        if (vertex_stage_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, vertex_stage_);
        }
        if (cluster_hzb_dummy_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, cluster_hzb_dummy_);
        }
        while (!hzb_histories_.empty()) {
            forget_hzb_history(hzb_histories_.back().first);
        }
        for (auto& [id, cluster_mesh] : cluster_meshes_) {
            release_cluster_mesh(cluster_mesh);
        }
        release_cluster_feedback_resources();
        for (SDL_GPUComputePipeline* pipeline :
             {sdfgi_pipeline_, sdfgi_voxelize_pipeline_, skin_pipeline_, cull_pipeline_,
              cluster_cull_pipeline_, hzb_pipeline_, graph_pipeline_, grains_pipeline_}) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUComputePipeline(device_, pipeline);
            }
        }
        for (SDL_GPUShader* shader : sdfgi_gather_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        if (sdfgi_gather_pipeline_ != nullptr) {
            SDL_ReleaseGPUGraphicsPipeline(device_, sdfgi_gather_pipeline_);
        }
        while (!generation_frames_.empty()) {
            forget_generation_frames(generation_frames_.back().first);
        }
        while (!motion_blur_frames_.empty()) {
            forget_motion_blur_frames(motion_blur_frames_.back().first);
        }
        denoiser_states_.clear();
        if (generation_pipeline_ != nullptr) {
            SDL_ReleaseGPUComputePipeline(device_, generation_pipeline_);
        }
        for (SDL_GPUShader* shader : generation_draw_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : generation_draw_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        if (fog_pipeline_ != nullptr) {
            SDL_ReleaseGPUComputePipeline(device_, fog_pipeline_);
        }
        for (SDL_GPUShader* shader : fog_sky_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : fog_sky_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        if (no_fog_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, no_fog_);
        }
        release_fsr2_textures();
        for (const std::array<SDL_GPUShader*, 2>& stages : fsr2_shaders_) {
            for (SDL_GPUShader* shader : stages) {
                if (shader != nullptr) {
                    SDL_ReleaseGPUShader(device_, shader);
                }
            }
        }
        for (SDL_GPUGraphicsPipeline* pipeline : fsr2_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        if (fsr2_reconstruct_ != nullptr) {
            SDL_ReleaseGPUComputePipeline(device_, fsr2_reconstruct_);
        }
        for (const std::array<SDL_GPUShader*, 2>& stages : fsr3_shaders_) {
            for (SDL_GPUShader* shader : stages) {
                if (shader != nullptr) {
                    SDL_ReleaseGPUShader(device_, shader);
                }
            }
        }
        for (SDL_GPUGraphicsPipeline* pipeline : fsr3_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        if (fsr3_reconstruct_ != nullptr) {
            SDL_ReleaseGPUComputePipeline(device_, fsr3_reconstruct_);
        }
        for (SDL_GPUShader* shader : shadow_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        if (shadow_instanced_vertex_ != nullptr) {
            SDL_ReleaseGPUShader(device_, shadow_instanced_vertex_);
        }
        for (SDL_GPUShader* shader : post_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : post_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        release_post_targets();
        for (SDL_GPUShader* shader : yuv_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : yuv_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (const YuvPlane& plane : yuv_planes_) {
            if (plane.texture != nullptr) {
                SDL_ReleaseGPUTexture(device_, plane.texture);
            }
        }
        for (SDL_GPUShader* shader : yuv_mip_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : yuv_mip_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (SDL_GPUShader* shader : compositor_copy_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : compositor_copy_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (const YuvMipScratch& scratch : yuv_mip_scratch_) {
            if (scratch.texture != nullptr) {
                SDL_ReleaseGPUTexture(device_, scratch.texture);
            }
        }
        if (yuv_mip_base_.texture != nullptr) {
            SDL_ReleaseGPUTexture(device_, yuv_mip_base_.texture);
        }
        for (SDL_GPUShader* shader : forward_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, pipeline] : forward_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        while (!exposure_histories_.empty()) {
            forget_exposure(exposure_histories_.begin()->first);
        }
        for (SDL_GPUTexture* texture : retired_exposure_.brightness) {
            if (texture != nullptr) {
                SDL_ReleaseGPUTexture(device_, texture);
            }
        }
        transient_pool_.clear(
            [this](SDL_GPUTexture* texture) { pending_release_.push_back(texture); });
        for (SDL_GPUShader* shader : sky_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (const auto& [format, variant, pipeline] : sky_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        for (SDL_GPUShader* shader : radiance_shaders_) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        for (SDL_GPUGraphicsPipeline* pipeline : radiance_pipelines_) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        if (probe_pipeline_ != nullptr) {
            SDL_ReleaseGPUGraphicsPipeline(device_, probe_pipeline_);
        }
        for (SDL_GPUTexture* cube :
             {radiance_.raw, radiance_.filtered, no_radiance_, screen_.texture, no_screen_,
              no_probes_, probe_raw_, path_background_.texture}) {
            if (cube != nullptr) {
                SDL_ReleaseGPUTexture(device_, cube);
            }
        }
        if (radiance_sampler_ != nullptr) {
            SDL_ReleaseGPUSampler(device_, radiance_sampler_);
        }
        for (const auto& [id, game] : game_shaders_) {
            for (const auto& [key, pipeline] : game.effect_pipelines) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
            release_game_shader(game);
        }
        release_pending();
        if (window_ != nullptr) {
            SDL_ReleaseWindowFromGPUDevice(device_, window_);
        }
        SDL_DestroyGPUDevice(device_);
        if (owns_video_) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
    }

    Result<void> init() {
        if (window_ != nullptr && !SDL_ClaimWindowForGPUDevice(device_, window_)) {
            window_ = nullptr;
            return sdl_error("the GPU device couldn't draw to the window");
        }
        if (backend_ == Backend::Vulkan) {
            rays_ = make_vulkan_rays(device_);
        } else if (backend_ == Backend::Metal) {
            rays_ = make_metal_rays(device_);
        } else if (backend_ == Backend::D3D12) {
            rays_ = make_d3d12_rays(device_);
        }
        if (auto made = make_shaders(ShaderKind::Sprite); !made) {
            return made;
        }
        for (const TextureFormat format :
             {TextureFormat::Bc7, TextureFormat::Astc4x4, TextureFormat::R8, TextureFormat::R16}) {
            sampled_.at(static_cast<std::size_t>(format)) =
                SDL_GPUTextureSupportsFormat(device_, gpu_format(format, false),
                                             SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);
            sampled_srgb_.at(static_cast<std::size_t>(format)) =
                is_srgb_compatible(format) &&
                SDL_GPUTextureSupportsFormat(device_, gpu_format(format, true),
                                             SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER);
        }
        yuv_mip_rgba32f_ = SDL_GPUTextureSupportsFormat(
            device_, kYuvMipScratchFormat, SDL_GPU_TEXTURETYPE_2D,
            SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        for (const Filter filter : {Filter::Linear, Filter::Nearest}) {
            for (const bool repeat : {false, true}) {
                const SamplerKey key{.filter = filter, .repeat = repeat};
                SDL_GPUSampler* sampler = make_sampler(key);
                if (sampler == nullptr) {
                    return sdl_error("creating a sampler failed");
                }
                samplers_.emplace(key, sampler);
            }
        }
        const TextureDesc white_desc{
            .width = 1, .height = 1, .filter = Filter::Linear, .render_target = false};
        auto white = create_gpu_texture(white_desc);
        if (!white) {
            return white.error();
        }
        white_ = white.value();
        constexpr std::array<std::uint8_t, 4> kWhite{255, 255, 255, 255};
        return upload(white_, white_desc, kWhite);
    }

    [[nodiscard]] Backend backend() const override { return backend_; }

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
            auto atlas = make_cube(desc.width, probe_levels(desc.width), kHdrFormat, desc.cubes);
            if (!atlas) {
                return atlas.error();
            }
            const auto id = static_cast<TextureId>(next_texture_++);
            textures_[id] = Texture{.gpu = atlas.value(), .desc = desc, .stored = desc.format};
            ++texture_epoch_;
            return id;
        }
        TextureDesc stored = desc;
        if (!supports_format(desc.format, desc.srgb)) {
            stored.format = TextureFormat::Rgba8;
        }
        auto gpu = create_gpu_texture(stored);
        if (!gpu) {
            return gpu.error();
        }
        Result<void> filled;
        if (!texels.empty()) {
            filled = upload_texels(gpu.value(), desc, stored, texels);
        } else if (desc.render_target) {
            filled = clear(gpu.value());
        } else {
            const std::vector<std::uint8_t> zeros(static_cast<std::size_t>(texture_bytes(stored)));
            filled = upload(gpu.value(), stored, zeros);
        }
        if (!filled) {
            SDL_ReleaseGPUTexture(device_, gpu.value());
            return filled.error();
        }
        const auto id = static_cast<TextureId>(next_texture_++);
        textures_[id] = Texture{.gpu = gpu.value(),
                                .desc = desc,
                                .stored = stored.format,
                                .renderable = desc.render_target};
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
        TextureDesc stored = desc;
        stored.format = it->second.stored;
        if (radiance_.key && radiance_.key->texture == texture) {
            radiance_.key.reset();
        }
        return upload_texels(it->second.gpu, desc, stored, texels);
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
        if (it->second.stored != desc.format) {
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
        return upload_region(it->second.gpu, x, y, width, height, texels);
    }

    struct YuvPlane {
        SDL_GPUTexture* texture = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        TextureFormat format = TextureFormat::R8;
    };

    struct YuvMipScratch {
        SDL_GPUTexture* texture = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    };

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
        const std::uint32_t target_levels = effective_mip_levels(target_desc);
        if (!supports(plane_format) || (target_levels > 1U && !yuv_mip_rgba32f_)) {
            auto payload =
                yuv_to_sampled_cpu_chain(yuv, target_desc, require_render_target, mip_mode);
            if (!payload) {
                return payload.error();
            }
            return update_texture(target, payload.value());
        }
        const MipMode resolved_mode = resolve_yuv_mip_mode(target_desc, mip_mode);
        const SDL_GPUTextureFormat target_gpu_format =
            gpu_format(target_desc.format, target_desc.srgb);
        if (!it->second.renderable) {
            if (!SDL_GPUTextureSupportsFormat(device_, target_gpu_format, SDL_GPU_TEXTURETYPE_2D,
                                              SDL_GPU_TEXTUREUSAGE_SAMPLER |
                                                  SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
                return make_error(ErrorCode::PlatformFailure,
                                  "target texture format does not support GPU YUV rendering");
            }
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = target_gpu_format;
            info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
            info.width = target_desc.width;
            info.height = target_desc.height;
            info.layer_count_or_depth = 1;
            info.num_levels = target_levels;
            SDL_GPUTexture* replacement = SDL_CreateGPUTexture(device_, &info);
            if (replacement == nullptr) {
                return sdl_error("creating a renderable video texture failed");
            }
            SDL_ReleaseGPUTexture(device_, it->second.gpu);
            it->second.gpu = replacement;
            it->second.renderable = true;
        }
        if (auto ready = ensure_yuv_pipeline(
                target_levels > 1U ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : target_gpu_format);
            !ready) {
            return ready.error();
        }
        if (target_levels > 1U) {
            if (auto ready = ensure_yuv_mip_pipeline(kYuvMipScratchFormat); !ready) {
                return ready.error();
            }
            if (auto ready = ensure_yuv_mip_pipeline(target_gpu_format); !ready) {
                return ready.error();
            }
            if (auto ready =
                    ensure_yuv_mip_scratch(yuv_mip_base_, target_desc.width, target_desc.height,
                                           SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
                !ready) {
                return ready.error();
            }
            const auto [mip1_w, mip1_h] = mip_size(target_desc.width, target_desc.height, 1U);
            if (auto ready = ensure_yuv_mip_scratch(yuv_mip_scratch_[0], mip1_w, mip1_h,
                                                    kYuvMipScratchFormat);
                !ready) {
                return ready.error();
            }
            if (target_levels > 2U) {
                const auto [mip2_w, mip2_h] = mip_size(target_desc.width, target_desc.height, 2U);
                if (auto ready = ensure_yuv_mip_scratch(yuv_mip_scratch_[1], mip2_w, mip2_h,
                                                        kYuvMipScratchFormat);
                    !ready) {
                    return ready.error();
                }
            }
        }
        const YuvPlaneSize chroma = yuv_chroma_size(yuv);
        const std::size_t plane_count = yuv.monochrome ? 1U : 3U;
        for (std::size_t i = 0; i < plane_count; ++i) {
            const std::uint32_t w = i == 0 ? yuv.width : chroma.width;
            const std::uint32_t h = i == 0 ? yuv.height : chroma.height;
            if (auto ready = ensure_yuv_plane(yuv_planes_.at(i), w, h, plane_format); !ready) {
                return ready;
            }
        }
        constexpr std::size_t kOffsetAlign = 512;
        const std::size_t bpp = yuv.bits > 8 ? 2U : 1U;
        std::array<std::size_t, 3> offsets{};
        std::array<std::size_t, 3> widths{};
        std::array<std::size_t, 3> heights{};
        std::size_t total = 0;
        for (std::size_t i = 0; i < plane_count; ++i) {
            widths.at(i) = i == 0 ? yuv.width : chroma.width;
            heights.at(i) = i == 0 ? yuv.height : chroma.height;
            const std::size_t aligned = (total + kOffsetAlign - 1U) & ~(kOffsetAlign - 1U);
            offsets.at(i) = aligned;
            total = aligned + (widths.at(i) * heights.at(i) * bpp);
        }
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                      static_cast<std::uint32_t>(total));
        if (transfer.get() == nullptr) {
            return sdl_error("making room to upload YUV planes failed");
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer.get(), false);
        if (mapped == nullptr) {
            return sdl_error("mapping YUV upload buffer failed");
        }
        auto* dst = static_cast<std::uint8_t*>(mapped);
        for (std::size_t i = 0; i < plane_count; ++i) {
            const std::ptrdiff_t stride = i == 0 ? yuv.strides[0] : yuv.strides[1];
            const std::size_t row_bytes = widths.at(i) * bpp;
            const auto* src = static_cast<const std::uint8_t*>(yuv.planes[i]);
            std::uint8_t* out = dst + offsets.at(i);
            for (std::size_t y = 0; y < heights.at(i); ++y) {
                std::memcpy(out + (y * row_bytes), src + (static_cast<std::ptrdiff_t>(y) * stride),
                            row_bytes);
            }
        }
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("converting YUV failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        for (std::size_t i = 0; i < plane_count; ++i) {
            SDL_GPUTextureTransferInfo source{};
            source.transfer_buffer = transfer.get();
            source.offset = static_cast<std::uint32_t>(offsets.at(i));
            source.pixels_per_row = static_cast<std::uint32_t>(widths.at(i));
            source.rows_per_layer = static_cast<std::uint32_t>(heights.at(i));
            SDL_GPUTextureRegion region{};
            region.texture = yuv_planes_.at(i).texture;
            region.w = static_cast<std::uint32_t>(widths.at(i));
            region.h = static_cast<std::uint32_t>(heights.at(i));
            region.d = 1;
            SDL_UploadToGPUTexture(copy, &source, &region, true);
        }
        SDL_EndGPUCopyPass(copy);
        SDL_GPUColorTargetInfo color{};
        color.texture = target_levels > 1U ? yuv_mip_base_.texture : it->second.gpu;
        color.mip_level = 0;
        color.load_op = SDL_GPU_LOADOP_DONT_CARE;
        color.store_op = SDL_GPU_STOREOP_STORE;
        auto pipeline = fullscreen_pipeline(
            yuv_pipelines_, yuv_shaders_,
            target_levels > 1U ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : target_gpu_format);
        if (!pipeline) {
            (void)SDL_CancelGPUCommandBuffer(commands);
            return pipeline.error();
        }
        SDL_GPURenderPass* render = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
        const SDL_GPUViewport base_viewport{0.0F,
                                            0.0F,
                                            static_cast<float>(target_desc.width),
                                            static_cast<float>(target_desc.height),
                                            0.0F,
                                            1.0F};
        SDL_SetGPUViewport(render, &base_viewport);
        const SDL_Rect base_scissor{0, 0, static_cast<int>(target_desc.width),
                                    static_cast<int>(target_desc.height)};
        SDL_SetGPUScissor(render, &base_scissor);
        SDL_BindGPUGraphicsPipeline(render, pipeline.value());
        const YuvUniforms uniforms = yuv_uniforms(yuv, target_levels == 1U && target_desc.srgb);
        SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                       static_cast<std::uint32_t>(sizeof(uniforms)));
        SDL_GPUSampler* y_sampler = sampler_for({.filter = Filter::Nearest, .repeat = false});
        SDL_GPUSampler* c_sampler = sampler_for({.filter = yuv.chroma_filter, .repeat = false});
        SDL_GPUTexture* u_tex = yuv.monochrome ? yuv_planes_[0].texture : yuv_planes_[1].texture;
        SDL_GPUTexture* v_tex = yuv.monochrome ? yuv_planes_[0].texture : yuv_planes_[2].texture;
        const std::array<SDL_GPUTextureSamplerBinding, 3> bindings{{
            {.texture = yuv_planes_[0].texture, .sampler = y_sampler},
            {.texture = u_tex, .sampler = c_sampler},
            {.texture = v_tex, .sampler = c_sampler},
        }};
        SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                    static_cast<std::uint32_t>(bindings.size()));
        SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
        SDL_EndGPURenderPass(render);
        if (target_levels > 1U) {
            auto scratch_pipeline =
                fullscreen_pipeline(yuv_mip_pipelines_, yuv_mip_shaders_, kYuvMipScratchFormat);
            if (!scratch_pipeline) {
                (void)SDL_CancelGPUCommandBuffer(commands);
                return scratch_pipeline.error();
            }
            auto publish_pipeline =
                fullscreen_pipeline(yuv_mip_pipelines_, yuv_mip_shaders_, target_gpu_format);
            if (!publish_pipeline) {
                (void)SDL_CancelGPUCommandBuffer(commands);
                return publish_pipeline.error();
            }
            const std::uint32_t mode_flag = yuv_mip_mode_flag(resolved_mode);
            const std::uint32_t srgb_flag = target_desc.srgb ? 1U : 0U;
            const auto run_mip_pass = [&](SDL_GPUTexture* dst_tex, std::uint32_t dst_mip,
                                          SDL_GPUTexture* src_tex, std::uint32_t dst_w,
                                          std::uint32_t dst_h,
                                          SDL_GPUGraphicsPipeline* pass_pipeline,
                                          const YuvMipUniforms& mip_uniforms) {
                SDL_GPUColorTargetInfo mip_color{};
                mip_color.texture = dst_tex;
                mip_color.mip_level = dst_mip;
                mip_color.load_op = SDL_GPU_LOADOP_DONT_CARE;
                mip_color.store_op = SDL_GPU_STOREOP_STORE;
                SDL_GPURenderPass* mip_render =
                    SDL_BeginGPURenderPass(commands, &mip_color, 1, nullptr);
                const SDL_GPUViewport viewport{
                    0.0F, 0.0F, static_cast<float>(dst_w), static_cast<float>(dst_h), 0.0F, 1.0F};
                SDL_SetGPUViewport(mip_render, &viewport);
                const SDL_Rect scissor{0, 0, static_cast<int>(dst_w), static_cast<int>(dst_h)};
                SDL_SetGPUScissor(mip_render, &scissor);
                SDL_BindGPUGraphicsPipeline(mip_render, pass_pipeline);
                SDL_PushGPUFragmentUniformData(commands, 0, &mip_uniforms,
                                               static_cast<std::uint32_t>(sizeof(mip_uniforms)));
                const SDL_GPUTextureSamplerBinding src_binding{.texture = src_tex,
                                                               .sampler = y_sampler};
                SDL_BindGPUFragmentSamplers(mip_render, 0, &src_binding, 1);
                SDL_DrawGPUPrimitives(mip_render, 3, 1, 0, 0);
                SDL_EndGPURenderPass(mip_render);
            };
            const YuvMipUniforms pub0_uniforms{
                .dims = {target_desc.width, target_desc.height, target_desc.width,
                         target_desc.height},
                .flags = {static_cast<std::uint32_t>(YuvMipPass::Publish), mode_flag, 1U,
                          srgb_flag}};
            run_mip_pass(it->second.gpu, 0U, yuv_mip_base_.texture, target_desc.width,
                         target_desc.height, publish_pipeline.value(), pub0_uniforms);
            std::uint32_t src_w = target_desc.width;
            std::uint32_t src_h = target_desc.height;
            for (std::uint32_t level = 1U; level < target_levels; ++level) {
                const auto [dst_w, dst_h] = mip_size(target_desc.width, target_desc.height, level);
                const YuvMipScratch& src_scratch =
                    level == 1U ? yuv_mip_base_ : yuv_mip_scratch_.at((level - 2U) & 1U);
                const YuvMipScratch& dst_scratch = yuv_mip_scratch_.at((level - 1U) & 1U);
                const YuvMipUniforms down_uniforms{
                    .dims = {src_w, src_h, dst_w, dst_h},
                    .flags = {static_cast<std::uint32_t>(YuvMipPass::Downsample), mode_flag,
                              level == 1U ? 1U : 0U, 0U}};
                run_mip_pass(dst_scratch.texture, 0U, src_scratch.texture, dst_w, dst_h,
                             scratch_pipeline.value(), down_uniforms);
                const YuvMipUniforms pub_uniforms{
                    .dims = {dst_w, dst_h, dst_w, dst_h},
                    .flags = {static_cast<std::uint32_t>(YuvMipPass::Publish), mode_flag, 0U,
                              srgb_flag}};
                run_mip_pass(it->second.gpu, level, dst_scratch.texture, dst_w, dst_h,
                             publish_pipeline.value(), pub_uniforms);
                src_w = dst_w;
                src_h = dst_h;
            }
        }
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("converting YUV failed");
        }
        if (radiance_.key && radiance_.key->texture == target) {
            radiance_.key.reset();
        }
        return {};
    }

    void destroy_texture(TextureId texture) override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return;
        }
        if (it->second.desc.render_target) {
            --render_target_count_;
        }
        if (in_frame_) {
            pending_release_.push_back(it->second.gpu);
        } else {
            SDL_ReleaseGPUTexture(device_, it->second.gpu);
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
        auto made = make_game_shader(shader);
        if (!made) {
            return made;
        }
        std::string hash = shader_hash(shader);
        game_shaders_.at(made.value()).hash = hash;
        std::vector<PipelineKey> waiting;
        std::erase_if(waiting_keys_, [&](const PipelineKey& key) {
            if (key.shader != hash) {
                return false;
            }
            waiting.push_back(key);
            return true;
        });
        if (!waiting.empty()) {
            const Result<WarmUp> warmed = warm_up(waiting);
            if (!warmed || warmed.value().failed > 0) {
                log::warn(
                    "warming a shader's pipelines failed",
                    {{"shader", hash},
                     {"error", warmed ? std::string("see the log") : warmed.error().message}});
            }
        }
        return made;
    }

    [[nodiscard]] std::vector<PipelineKey> pipelines() const override { return made_keys_; }

    Result<WarmUp> warm_up(std::span<const PipelineKey> keys) override {
        WarmUp out;
        warming_ = true;
        for (const PipelineKey& key : keys) {
            ShaderId game = ShaderId::None;
            if (!key.shader.empty()) {
                game = shader_named(key.shader);
                if (game == ShaderId::None) {
                    if (std::ranges::find(waiting_keys_, key) == waiting_keys_.end()) {
                        waiting_keys_.push_back(key);
                    }
                    ++out.waiting;
                    continue;
                }
            }
            const std::uint64_t before = pipelines_made_;
            const Result<void> made = make_keyed(key, game);
            if (made) {
                ++(pipelines_made_ > before ? out.made : out.ready);
            } else {
                ++out.failed;
                log::warn("warming a pipeline failed",
                          {{"pass", key.pass}, {"error", made.error().message}});
            }
        }
        warming_ = false;
        return out;
    }

    static std::span<const unsigned char> spirv_bytes(const std::vector<std::uint32_t>& words) {
        return {reinterpret_cast<const unsigned char*>(words.data()), words.size() * 4};
    }

    Result<ShaderId> make_game_shader(const CompiledShader& shader) {
        if (auto checked = check_compiled_shader(shader, backend_); !checked) {
            return checked.error();
        }
        if (shader.type == ShaderType::Spatial) {
            return create_spatial_shader(shader);
        }
        const ShaderCode code{.vertex_spirv = spirv_bytes(shader.spirv_vertex),
                              .fragment_spirv = spirv_bytes(shader.spirv_fragment),
                              .vertex_msl = shader.msl_vertex,
                              .fragment_msl = shader.msl_fragment,
                              .hlsl = shader.hlsl};
        if (shader.type == ShaderType::Compositor) {
            if (shader.compositor_compute) {
                SDL_GPUComputePipelineCreateInfo info{};
                info.entrypoint = "cs_main";
                info.num_samplers = cpu_compositor::kFirstParamBinding + kCompositorTextures;
                info.num_readonly_storage_textures = 0;
                info.num_readonly_storage_buffers = 0;
                info.num_readwrite_storage_textures = shader.compositor_outputs;
                info.num_readwrite_storage_buffers = 0;
                info.num_uniform_buffers = 1;
                info.threadcount_x = 8;
                info.threadcount_y = 8;
                info.threadcount_z = 1;
                const std::array<const char*, 1> msl{shader.msl_compute.c_str()};
                auto pipeline = create_compute_pipeline(info, spirv_bytes(shader.spirv_compute),
                                                        msl, shader.hlsl, "compositor compute");
                if (!pipeline) {
                    return pipeline.error();
                }
                const auto id = static_cast<ShaderId>(next_shader_++);
                GameShader made;
                made.type = ShaderType::Compositor;
                made.compute_pipeline = pipeline.value();
                made.compositor_outputs = shader.compositor_outputs;
                made.compositor_compute = true;
                game_shaders_[id] = std::move(made);
                return id;
            }
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment =
                make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code,
                                cpu_compositor::kFirstParamBinding + kCompositorTextures, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            const auto id = static_cast<ShaderId>(next_shader_++);
            game_shaders_[id] = {.type = ShaderType::Compositor,
                                 .vertex = vertex.value(),
                                 .fragment = fragment.value(),
                                 .clustered = nullptr,
                                 .normal = nullptr,
                                 .motion = nullptr,
                                 .motion_vertex = nullptr,
                                 .shadow_vertex = nullptr,
                                 .shadow = nullptr,
                                 .effect_pipelines = {},
                                 .compositor_outputs = shader.compositor_outputs};
            return id;
        }
        auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 2);
        if (!vertex) {
            return vertex.error();
        }
        auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code,
                                        static_cast<std::uint32_t>(kMaterialSamplers), 2);
        if (!fragment) {
            SDL_ReleaseGPUShader(device_, vertex.value());
            return fragment.error();
        }
        const auto id = static_cast<ShaderId>(next_shader_++);
        game_shaders_[id] = GameShader{.type = ShaderType::Canvas,
                                       .vertex = vertex.value(),
                                       .fragment = fragment.value(),
                                       .clustered = nullptr,
                                       .normal = nullptr,
                                       .motion = nullptr,
                                       .motion_vertex = nullptr,
                                       .shadow_vertex = nullptr,
                                       .shadow = nullptr,
                                       .effect_pipelines = {}};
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
        const auto release = [&](SDL_GPUGraphicsPipeline* pipeline) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        };
        std::erase_if(pipelines_, [&](const auto& entry) {
            if (entry.first.game != shader) {
                return false;
            }
            release(entry.second);
            return true;
        });
        std::erase_if(mesh_pipelines_, [&](const auto& entry) {
            if (entry.first.game != shader) {
                return false;
            }
            release(entry.second);
            return true;
        });
        std::erase_if(game_shadow_pipelines_, [&](const auto& entry) {
            if (entry.first.game != shader) {
                return false;
            }
            release(entry.second);
            return true;
        });
        for (const auto& [key, pipeline] : it->second.effect_pipelines) {
            release(pipeline);
        }
        it->second.effect_pipelines.clear();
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
        if (auto made = make_unbound_emissions(); !made) {
            return made.error();
        }
        SDL_GPUBufferCreateInfo info{};
        info.usage =
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        info.size = amount * trail * static_cast<std::uint32_t>(sizeof(Particle));
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_, &info);
        if (buffer == nullptr) {
            return sdl_error("creating a system of " + std::to_string(amount * trail) +
                             " particles failed");
        }
        if (auto queued = queue_particle_job(
                {.particles = buffer, .amount = amount, .trail = trail, .reset = true});
            !queued) {
            SDL_ReleaseGPUBuffer(device_, buffer);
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
        for (SDL_GPUBuffer* buffer : {it->second.buffer, it->second.emissions}) {
            if (buffer == nullptr) {
                continue;
            }
            if (particle_jobs_.empty()) {
                SDL_ReleaseGPUBuffer(device_, buffer);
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
        std::vector<ParticleJob> links;
        links.reserve(chain.size());
        for (std::size_t k = 0; k < chain.size(); ++k) {
            const ParticleRun& run = chain[k];
            ParticleSystem& system = particle_systems_.at(run.particles);
            if (k + 1 < chain.size() && system.emissions == nullptr) {
                SDL_GPUBufferCreateInfo info{};
                info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                             SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
                info.size = (1 + (system.amount * kEmissionWords)) *
                            static_cast<std::uint32_t>(sizeof(Word));
                system.emissions = SDL_CreateGPUBuffer(device_, &info);
                if (system.emissions == nullptr) {
                    return sdl_error("making room for what " + std::to_string(system.amount) +
                                     " particles start failed");
                }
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
        if (frame_commands_ == nullptr) {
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

    Result<std::vector<Particle>> read_particles(ParticlesId particles) override {
        if (in_frame_) {
            return frame_in_progress("read_particles");
        }
        const auto it = particle_systems_.find(particles);
        if (it == particle_systems_.end()) {
            return unknown_particles(particles);
        }
        const std::uint32_t count = it->second.amount * it->second.trail;
        std::vector<Particle> out(count);
        if (auto read = download(it->second.buffer, std::as_writable_bytes(std::span(out)),
                                 "the particles");
            !read) {
            return read.error();
        }
        return out;
    }

    Result<Particles3DId> create_particles_3d(std::uint32_t amount) override {
        if (auto checked = check_particle_amount_3d(amount); !checked) {
            return checked.error();
        }
        if (auto pipeline = compute_pipeline(ComputeKind::Process3D); !pipeline) {
            return pipeline.error();
        }
        SDL_GPUBufferCreateInfo info{};
        info.usage =
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        info.size = amount * static_cast<std::uint32_t>(sizeof(Particle3D));
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_, &info);
        if (buffer == nullptr) {
            return sdl_error("creating a system of " + std::to_string(amount) +
                             " 3D particles failed");
        }
        if (auto queued = queue_particle_job({.kind = ComputeKind::Process3D,
                                              .particles = buffer,
                                              .amount = amount,
                                              .reset = true});
            !queued) {
            SDL_ReleaseGPUBuffer(device_, buffer);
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
        for (SDL_GPUBuffer* buffer : {it->second.buffer, it->second.keys, it->second.snapshot}) {
            if (buffer == nullptr) {
                continue;
            }
            if (particle_jobs_.empty()) {
                SDL_ReleaseGPUBuffer(device_, buffer);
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
        if (auto made = stage_buffers(system); !made) {
            return made;
        }
        for (auto pipeline : {ComputeKind::Sort3D, ComputeKind::Stages3D}) {
            if (auto made = compute_pipeline(pipeline); !made) {
                return made.error();
            }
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
        const std::uint64_t vertex_bytes = std::uint64_t{amount} * source.size() * sizeof(Vertex3D);
        if (vertex_bytes > std::numeric_limits<std::uint32_t>::max()) {
            return make_error(ErrorCode::InvalidArgument,
                              "particle mesh exceeds 32-bit buffer byte size");
        }
        const bool copy_pass = uses_vertex_copy_pass();
        const bool sorted = draw.order == ParticleOrder3D::ViewDepth;
        for (const ComputeKind kind : {ComputeKind::Mesh3D, ComputeKind::Sort3D}) {
            if (kind == ComputeKind::Sort3D && !sorted) {
                continue;
            }
            if (auto pipeline = compute_pipeline(kind); !pipeline) {
                return pipeline.error();
            }
        }
        ParticleSystem3D& emitter = system->second;
        if (auto made = make_unbound_emissions(); !made) {
            return made;
        }
        if (copy_pass) {
            if (auto stage = reserve_vertex_stage(static_cast<std::uint32_t>(vertex_bytes));
                !stage) {
                return stage;
            }
        }
        if (sorted && emitter.keys == nullptr) {
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                         SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
            info.size = sort_size(amount) * 2 * static_cast<std::uint32_t>(sizeof(std::uint32_t));
            emitter.keys = SDL_CreateGPUBuffer(device_, &info);
            if (emitter.keys == nullptr) {
                return sdl_error("making room to sort " + std::to_string(amount) +
                                 " particles failed");
            }
        }
        auto prepared = prepare_mesh_write(found, copy_pass);
        if (!prepared) {
            return prepared.error();
        }
        PreparedMeshWrite write = prepared.value();
        SDL_GPUBuffer* keys = no_source_;
        if (sorted) {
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
             .target = write.target,
             .mesh = mesh_uniforms_3d(draw, amount, static_cast<std::uint32_t>(source.size()),
                                      source_at),
             .vertex_bytes = static_cast<std::uint32_t>(vertex_bytes)});
        if (auto flushed = flush_particle_jobs(copy_pass); !flushed) {
            release_prepared_write(write);
            return flushed;
        }
        commit_mesh_write(found, write);
        found.bounds = {.low = draw.box_low, .high = draw.box_high};
        mark_mesh_instances_dirty(mesh);
        std::erase_if(skin_jobs_, [&](const SkinJob& job) { return job.mesh == mesh; });
        clear_idle_skin_poses();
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
        std::vector<Particle3D> out(it->second.amount);
        if (auto read = download(it->second.buffer, std::as_writable_bytes(std::span(out)),
                                 "the 3D particles");
            !read) {
            return read.error();
        }
        return out;
    }

    Result<MeshId> create_mesh(std::span<const Vertex3D> vertices,
                               std::span<const std::uint32_t> indices,
                               std::span<const std::span<const std::uint32_t>> lods,
                               std::span<const float> lod_distances) override {
        if (auto checked = check_mesh(vertices, indices, lods, lod_distances); !checked) {
            return checked.error();
        }
        Mesh mesh{.vertex_count = vertices.size(),
                  .lod_distances = {lod_distances.begin(), lod_distances.end()},
                  .bounds = mesh_bounds(vertices)};
        const std::vector<std::uint32_t> all =
            mesh_index_buffer(vertices.size(), indices, lods, mesh.ranges);
        indices = all;
        const auto vertex_bytes = static_cast<std::uint32_t>(vertices.size_bytes());
        const auto index_bytes = static_cast<std::uint32_t>(indices.size_bytes());
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
        info.size = vertex_bytes;
        mesh.vertices = SDL_CreateGPUBuffer(device_, &info);
        info.usage = SDL_GPU_BUFFERUSAGE_INDEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
        info.size = index_bytes;
        mesh.indices = SDL_CreateGPUBuffer(device_, &info);
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                      vertex_bytes + index_bytes);
        auto* mapped =
            mesh.vertices == nullptr || mesh.indices == nullptr || transfer.get() == nullptr
                ? nullptr
                : static_cast<std::uint8_t*>(
                      SDL_MapGPUTransferBuffer(device_, transfer.get(), false));
        if (mapped == nullptr) {
            release_mesh(mesh);
            return sdl_error("making room for a mesh failed");
        }
        std::memcpy(mapped, vertices.data(), vertex_bytes);
        std::memcpy(mapped + vertex_bytes, indices.data(), index_bytes);
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            release_mesh(mesh);
            return sdl_error("uploading a mesh failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        SDL_GPUTransferBufferLocation source{.transfer_buffer = transfer.get(), .offset = 0};
        SDL_GPUBufferRegion destination{.buffer = mesh.vertices, .offset = 0, .size = vertex_bytes};
        SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        source.offset = vertex_bytes;
        destination = {.buffer = mesh.indices, .offset = 0, .size = index_bytes};
        SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        SDL_EndGPUCopyPass(copy);
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            release_mesh(mesh);
            return sdl_error("uploading a mesh failed");
        }
        const auto id = static_cast<MeshId>(next_mesh_++);
        mesh.version = ++mesh_versions_;
        mesh.index_capacity = index_bytes;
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
        clear_idle_skin_poses();
        const auto bytes = static_cast<std::uint32_t>(vertices.size_bytes());
        Mesh& found = it->second;
        found.version = ++mesh_versions_;
        if (!found.moved) {
            if (found.previous == nullptr) {
                SDL_GPUBufferCreateInfo info{};
                info.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
                info.size = bytes;
                found.previous = SDL_CreateGPUBuffer(device_, &info);
                if (found.previous == nullptr) {
                    return sdl_error("making room for a mesh's vertices failed");
                }
                found.previous_storage = false;
            }
            std::swap(found.vertices, found.previous);
            std::swap(found.storage, found.previous_storage);
            found.moved = true;
        }
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, bytes);
        void* mapped = transfer.get() == nullptr
                           ? nullptr
                           : SDL_MapGPUTransferBuffer(device_, transfer.get(), false);
        if (mapped == nullptr) {
            return sdl_error("making room for a mesh's vertices failed");
        }
        std::memcpy(mapped, vertices.data(), bytes);
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("uploading a mesh's vertices failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTransferBufferLocation source{.transfer_buffer = transfer.get(), .offset = 0};
        const SDL_GPUBufferRegion destination{
            .buffer = it->second.vertices, .offset = 0, .size = bytes};
        SDL_UploadToGPUBuffer(copy, &source, &destination, true);
        SDL_EndGPUCopyPass(copy);
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("uploading a mesh's vertices failed");
        }
        it->second.bounds = mesh_bounds(vertices);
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
        const auto bytes = static_cast<std::uint32_t>(indices.size_bytes());
        SDL_GPUBuffer* grown = nullptr;
        std::uint32_t capacity = found.index_capacity;
        if (bytes > capacity) {
            capacity =
                std::min((bytes + (bytes / 2) + 3U) & ~3U, std::max(bytes, kMaxMeshIndices * 4U));
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_INDEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
            info.size = capacity;
            grown = SDL_CreateGPUBuffer(device_, &info);
            if (grown == nullptr) {
                return sdl_error("making room for a mesh's indices failed");
            }
        }
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, bytes);
        void* mapped = transfer.get() == nullptr
                           ? nullptr
                           : SDL_MapGPUTransferBuffer(device_, transfer.get(), false);
        SDL_GPUCommandBuffer* commands =
            mapped == nullptr ? nullptr : SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            if (grown != nullptr) {
                SDL_ReleaseGPUBuffer(device_, grown);
            }
            return sdl_error("uploading a mesh's indices failed");
        }
        std::memcpy(mapped, indices.data(), bytes);
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        SDL_GPUBuffer* target = grown != nullptr ? grown : found.indices;
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTransferBufferLocation source{.transfer_buffer = transfer.get(), .offset = 0};
        const SDL_GPUBufferRegion destination{.buffer = target, .offset = 0, .size = bytes};
        SDL_UploadToGPUBuffer(copy, &source, &destination, true);
        SDL_EndGPUCopyPass(copy);
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            if (grown != nullptr) {
                SDL_ReleaseGPUBuffer(device_, grown);
            }
            return sdl_error("uploading a mesh's indices failed");
        }
        if (grown != nullptr) {
            SDL_ReleaseGPUBuffer(device_, found.indices);
            found.indices = grown;
            found.index_capacity = capacity;
        }
        found.ranges = {{.first = 0, .count = static_cast<std::uint32_t>(indices.size())}};
        found.lod_distances.clear();
        found.version = ++mesh_versions_;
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
        clear_idle_skin_poses();
        if (in_frame_) {
            pending_buffers_.push_back(it->second.vertices);
            pending_buffers_.push_back(it->second.indices);
            if (it->second.previous != nullptr) {
                pending_buffers_.push_back(it->second.previous);
            }
            if (it->second.spare != nullptr) {
                pending_buffers_.push_back(it->second.spare);
            }
        } else {
            release_mesh(it->second);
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
        if (auto checked = check_spatial_shader(material.shader); !checked) {
            return checked.error();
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
        if (auto checked = check_spatial_shader(material.shader); !checked) {
            return checked;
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
        if (auto checked = check_spatial_shader(mat.material.shader); !checked) {
            return checked;
        }
        if (frame_commands_ == nullptr || inst.slot_count == 0U) {
            return {};
        }
        if (auto ready = prepare_shadows(*frame_.scene); !ready) {
            return ready;
        }
        if (auto ready = prepare_radiance(*frame_.scene); !ready) {
            return ready;
        }
        auto pipeline = mesh_pipeline_for(world_format(*frame_.scene, frame_format_), mat.material,
                                          frame_.scene->method == RenderMethod::ForwardPlus);
        if (!pipeline) {
            return pipeline.error();
        }
        const Mesh& mesh = mesh_it->second;
        const std::uint32_t layers = draw.layers.value_or(inst.layers);
        const ShadowCasting shadows = draw.shadows.value_or(inst.shadows);
        MeshBatch batch{.vertices = mesh.vertices,
                        .indices = mesh.indices,
                        .range = mesh.ranges[0],
                        .bounds = mesh.bounds,
                        .pipeline = pipeline.value()};
        batch.previous_vertices = mesh.moved ? mesh.previous : mesh.vertices;
        batch.vertex_count = static_cast<std::uint32_t>(mesh.vertex_count);
        batch.version = mesh.version;
        batch.material_id = inst.material;
        if ((uses_prepass(*frame_.scene, frame_.target) || traced_ || uses_sdfgi(*frame_.scene)) &&
            mat.material.transparency != Transparency::Alpha) {
            auto normal = uses_motion_vectors(*frame_.scene, frame_.target)
                              ? motion_pipeline_for(mat.material.cull, mat.material.shader)
                              : normal_pipeline_for(mat.material.cull, mat.material.shader);
            if (!normal) {
                return normal.error();
            }
            batch.normal_pipeline = normal.value();
        }
        if (uses_subsurface(*frame_.scene) && draws_subsurface(mat.material)) {
            if (auto ready = prepare_subsurface(scene_width_, scene_height_); !ready) {
                return ready;
            }
            auto made = subsurface_pipeline_for(mat.material.cull);
            if (!made) {
                return made.error();
            }
            batch.subsurface_pipeline = made.value();
        }
        if (uses_mesh_blend(*frame_.scene) && draws_mesh_blend(mat.material) &&
            !game_vertex(mat.material)) {
            if (auto ready = prepare_mesh_blend(); !ready) {
                return ready;
            }
            auto made = mesh_blend_id_pipeline_for(mat.material.cull);
            if (!made) {
                return made.error();
            }
            batch.blend_pipeline = made.value();
        }
        if (mat.material.shader != ShaderId::None && shadows != ShadowCasting::Off) {
            auto made = game_shadow_pipelines(mat.material.shader);
            if (!made) {
                return made.error();
            }
            batch.shadow_pipelines = made.value();
        }
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(mat.material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.samplers.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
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
        GpuClusterMesh mesh;
        mesh.vertex_count = desc.vertices.size();
        mesh.group_count = static_cast<std::uint32_t>(desc.groups.size());
        mesh.cluster_count = static_cast<std::uint32_t>(desc.clusters.size());
        mesh.total_cluster_indices = static_cast<std::uint32_t>(total_indices);
        mesh.bounds = detail::resolve_cluster_mesh_bounds(desc);
        const std::array<float, 3> zero{};
        mesh.has_base_bounds = !desc.vertices.empty() || desc.low != zero || desc.high != zero;
        mesh.base_bounds = mesh.bounds;
        mesh.max_extent = detail::cluster_mesh_max_extent(desc);
        mesh.feedback.assign(mesh.group_count, 0U);
        const Vertex3D dummy_vertex{};
        const std::span<const Vertex3D> upload_vertices =
            desc.vertices.empty() ? std::span<const Vertex3D>(&dummy_vertex, 1) : desc.vertices;
        auto vb = make_graph_buffer(std::as_bytes(upload_vertices),
                                    SDL_GPU_BUFFERUSAGE_VERTEX |
                                        SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                                        SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
                                    "a cluster mesh's vertices");
        if (!vb) {
            return vb.error();
        }
        mesh.vertices = vb.value();
        auto gb =
            make_graph_buffer(std::as_bytes(std::span<const std::uint32_t>(groups)),
                              SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, "a cluster mesh's groups");
        if (!gb) {
            release_cluster_mesh(mesh);
            return gb.error();
        }
        mesh.groups_buf = gb.value();
        auto cb = make_graph_buffer(std::as_bytes(std::span<const std::uint32_t>(clusters)),
                                    SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                                    "a cluster mesh's clusters");
        if (!cb) {
            release_cluster_mesh(mesh);
            return cb.error();
        }
        mesh.clusters_buf = cb.value();
        const std::uint32_t dummy_index = 0U;
        const std::span<const std::uint32_t> upload_indices =
            src_indices.empty() ? std::span<const std::uint32_t>(&dummy_index, 1)
                                : std::span<const std::uint32_t>(src_indices);
        auto ib =
            make_graph_buffer(std::as_bytes(upload_indices),
                              SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, "a cluster mesh's indices");
        if (!ib) {
            release_cluster_mesh(mesh);
            return ib.error();
        }
        mesh.source_indices_buf = ib.value();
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
        GpuClusterMesh& data = it->second;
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

        const Vertex3D dummy_vertex{};
        const std::span<const Vertex3D> upload_vertices =
            update.vertices.empty() ? std::span<const Vertex3D>(&dummy_vertex, 1) : update.vertices;
        const std::uint32_t dummy_index = 0U;
        const std::span<const std::uint32_t> upload_indices =
            next_src_indices.empty() ? std::span<const std::uint32_t>(&dummy_index, 1)
                                     : std::span<const std::uint32_t>(next_src_indices);

        SDL_GPUBuffer* next_vb = nullptr;
        SDL_GPUBuffer* next_gb = nullptr;
        SDL_GPUBuffer* next_cb = nullptr;
        SDL_GPUBuffer* next_ib = nullptr;
        const auto release_next = [&] {
            for (SDL_GPUBuffer* buffer : {next_vb, next_gb, next_cb, next_ib}) {
                if (buffer != nullptr) {
                    SDL_ReleaseGPUBuffer(device_, buffer);
                }
            }
        };
        auto vb = make_graph_buffer(std::as_bytes(upload_vertices),
                                    SDL_GPU_BUFFERUSAGE_VERTEX |
                                        SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                                        SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
                                    "a cluster mesh's vertices");
        if (!vb) {
            return vb.error();
        }
        next_vb = vb.value();
        auto gb =
            make_graph_buffer(std::as_bytes(std::span<const std::uint32_t>(next_groups)),
                              SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, "a cluster mesh's groups");
        if (!gb) {
            release_next();
            return gb.error();
        }
        next_gb = gb.value();
        auto cb = make_graph_buffer(std::as_bytes(std::span<const std::uint32_t>(next_clusters)),
                                    SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                                    "a cluster mesh's clusters");
        if (!cb) {
            release_next();
            return cb.error();
        }
        next_cb = cb.value();
        auto ib =
            make_graph_buffer(std::as_bytes(upload_indices),
                              SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, "a cluster mesh's indices");
        if (!ib) {
            release_next();
            return ib.error();
        }
        next_ib = ib.value();

        release_cluster_mesh(data);
        data.vertices = next_vb;
        data.groups_buf = next_gb;
        data.clusters_buf = next_cb;
        data.source_indices_buf = next_ib;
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
        harvest_cluster_feedback(false);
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
            for (SDL_GPUBuffer* buffer : {it->second.vertices, it->second.groups_buf,
                                          it->second.clusters_buf, it->second.source_indices_buf}) {
                if (buffer != nullptr) {
                    pending_buffers_.push_back(buffer);
                }
            }
        } else {
            release_cluster_mesh(it->second);
        }
        cluster_meshes_.erase(it);
    }

    bool gpu_skinning() const override { return true; }

    bool gpu_culling() const override { return true; }

    Result<SkinId> create_skin(const SkinDesc& desc) override {
        if (!gpu_skinning()) {
            return RenderDevice::create_skin(desc);
        }
        auto words = skin_words(desc);
        if (!words) {
            return words.error();
        }
        GpuSkin skin{.words = std::move(words).value()};
        const std::array<const std::vector<std::uint32_t>*, 3> sources{
            &skin.words.rest, &skin.words.weights, &skin.words.shapes};
        for (std::size_t k = 0; k < sources.size(); ++k) {
            static const std::vector<std::uint32_t> kOne{0};
            const std::vector<std::uint32_t>& from = sources.at(k)->empty() ? kOne : *sources.at(k);
            auto made = make_graph_buffer(std::as_bytes(std::span<const std::uint32_t>(from)),
                                          SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, "a skin");
            if (!made) {
                release_skin(skin.buffers);
                return made.error();
            }
            skin.buffers.at(k) = made.value();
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
        if (!gpu_skinning()) {
            return RenderDevice::skin_mesh(mesh, skin, joints, shape_weights, low, high);
        }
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
        const Mesh& found = it->second;
        const GpuSkin& kept = found_skin->second;
        if (found.vertex_count != kept.words.vertex_count) {
            return make_error(ErrorCode::InvalidArgument,
                              "a skin of " + std::to_string(kept.words.vertex_count) +
                                  " vertices can't move a mesh of " +
                                  std::to_string(found.vertex_count));
        }
        const bool copy_pass = uses_vertex_copy_pass();
        std::erase_if(skin_jobs_, [&](const SkinJob& job) { return job.mesh == mesh; });
        SkinJob job{.mesh = mesh,
                    .skin = skin,
                    .uniforms = skin_pose(kept.words, joints, shape_weights, skin_poses_),
                    .bounds = {.low = low, .high = high},
                    .copy_pass = copy_pass};
        job.uniforms.at[2] = kept.has_weights ? 1U : 0U;
        skin_jobs_.push_back(job);
        return {};
    }

    bool gpu_texture_graphs() const override { return backend_ != Backend::D3D12; }

    Result<std::vector<GraphTexels>>
    bake_texture_graph(const TextureGraphProgram& program,
                       std::span<const std::uint32_t> outputs) override {
        if (!gpu_texture_graphs() || in_frame_) {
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
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_readonly_storage_buffers = 5;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 1;
            info.threadcount_x = detail::kGraphGroup;
            info.threadcount_y = detail::kGraphGroup;
            info.threadcount_z = 1;
            auto made = create_compute_pipeline(
                info, shaders::kTextureGraphComputeSpirv, shaders::kTextureGraphComputeMsl,
                joined(shaders::kTextureGraphHlsl), "texture graph");
            if (!made) {
                return made.error();
            }
            graph_pipeline_ = made.value();
        }
        GraphBuffers buffers(device_);
        const std::uint64_t slot_bytes = std::uint64_t{program.width} * program.height * 16U;
        for (std::uint32_t i = 0; i < program.slots; ++i) {
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                         SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
            info.size = static_cast<std::uint32_t>(slot_bytes);
            SDL_GPUBuffer* slot = SDL_CreateGPUBuffer(device_, &info);
            if (slot == nullptr) {
                return sdl_error("making room for a texture graph failed");
            }
            buffers.slots.push_back(slot);
        }
        const std::array<float, 4> white{1.0F, 1.0F, 1.0F, 1.0F};
        auto spare = make_graph_buffer(std::as_bytes(std::span(white)));
        if (!spare) {
            return spare.error();
        }
        buffers.images.push_back(spare.value());
        for (const GraphImage& image : program.images) {
            auto made = make_graph_buffer(std::as_bytes(std::span(image.texels)));
            if (!made) {
                return made.error();
            }
            buffers.images.push_back(made.value());
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("baking a texture graph failed");
        }
        const std::array<std::uint32_t, 2> groups = detail::graph_groups(program);
        for (const GraphPass& pass : program.passes) {
            SDL_GPUStorageBufferReadWriteBinding output{};
            output.buffer = buffers.slots[pass.out];
            output.cycle = false;
            SDL_GPUComputePass* compute = SDL_BeginGPUComputePass(commands, nullptr, 0, &output, 1);
            SDL_BindGPUComputePipeline(compute, graph_pipeline_);
            std::array<SDL_GPUBuffer*, 5> inputs{};
            for (std::size_t k = 0; k < kGraphInputs; ++k) {
                inputs.at(k) = pass.in.at(k) == kNoGraphSlot ? buffers.images[0]
                                                             : buffers.slots[pass.in.at(k)];
            }
            const GraphImage* image = detail::graph_image(program, pass);
            inputs[4] =
                image == nullptr
                    ? buffers.images[0]
                    : buffers.images[1 + static_cast<std::size_t>(image - program.images.data())];
            SDL_BindGPUComputeStorageBuffers(compute, 0, inputs.data(), 5);
            const detail::GraphUniforms uniforms = detail::graph_uniforms(program, pass);
            SDL_PushGPUComputeUniformData(commands, 0, &uniforms,
                                          static_cast<std::uint32_t>(sizeof(uniforms)));
            SDL_DispatchGPUCompute(compute, groups[0], groups[1], 1);
            SDL_EndGPUComputePass(compute);
        }
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("baking a texture graph failed");
        }
        std::vector<GraphTexels> result;
        result.reserve(outputs.size());
        for (const std::uint32_t slot : outputs) {
            GraphTexels texels(static_cast<std::size_t>(slot_bytes / sizeof(float)));
            if (auto read = download(buffers.slots[slot], std::as_writable_bytes(std::span(texels)),
                                     "a texture graph");
                !read) {
                return read.error();
            }
            result.push_back(std::move(texels));
        }
        return result;
    }

    struct GraphBuffers {
        explicit GraphBuffers(SDL_GPUDevice* gpu) : device(gpu) {}
        GraphBuffers(const GraphBuffers&) = delete;
        GraphBuffers& operator=(const GraphBuffers&) = delete;
        GraphBuffers(GraphBuffers&&) = delete;
        GraphBuffers& operator=(GraphBuffers&&) = delete;
        ~GraphBuffers() {
            for (SDL_GPUBuffer* buffer : slots) {
                SDL_ReleaseGPUBuffer(device, buffer);
            }
            for (SDL_GPUBuffer* buffer : images) {
                SDL_ReleaseGPUBuffer(device, buffer);
            }
        }
        SDL_GPUDevice* device;
        std::vector<SDL_GPUBuffer*> slots;
        std::vector<SDL_GPUBuffer*> images;
    };

    [[nodiscard]] Error gpu_operation_error(std::string_view operation) const {
        Error error = sdl_error(operation);
        if (backend_ == Backend::D3D12) {
            error.message += detail::d3d12_removal_reason(native_device());
        }
        return error;
    }

    Result<SDL_GPUBuffer*>
    make_graph_buffer(std::span<const std::byte> bytes,
                      SDL_GPUBufferUsageFlags usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                      std::string_view what = "a texture graph's image") {
        if (bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(what) + " exceeds 32-bit buffer byte size");
        }
        const auto size = static_cast<std::uint32_t>(bytes.size());
        SDL_GPUBufferCreateInfo info{};
        info.usage = usage;
        info.size = size;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_, &info);
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, size);
        void* mapped = buffer == nullptr || transfer.get() == nullptr
                           ? nullptr
                           : SDL_MapGPUTransferBuffer(device_, transfer.get(), false);
        if (mapped == nullptr) {
            if (buffer != nullptr) {
                SDL_ReleaseGPUBuffer(device_, buffer);
            }
            return gpu_operation_error("making room for " + std::string(what) + " failed");
        }
        if (size > 0U) {
            std::memcpy(mapped, bytes.data(), size);
        }
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            SDL_ReleaseGPUBuffer(device_, buffer);
            return gpu_operation_error("uploading " + std::string(what) + " failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTransferBufferLocation source{.transfer_buffer = transfer.get(), .offset = 0};
        const SDL_GPUBufferRegion destination{.buffer = buffer, .offset = 0, .size = size};
        SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        SDL_EndGPUCopyPass(copy);
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            SDL_ReleaseGPUBuffer(device_, buffer);
            return gpu_operation_error("uploading " + std::string(what) + " failed");
        }
        return buffer;
    }

    bool gpu_grains() const override { return backend_ != Backend::D3D12; }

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
        if (grains_pipeline_ == nullptr) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_readonly_storage_buffers = 4;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 1;
            info.threadcount_x = detail::kGrainThreads;
            info.threadcount_y = 1;
            info.threadcount_z = 1;
            auto made =
                create_compute_pipeline(info, shaders::kGrainsComputeSpirv,
                                        shaders::kGrainsComputeMsl, shaders::kGrainsHlsl, "grains");
            if (!made) {
                return made.error();
            }
            grains_pipeline_ = made.value();
        }
        GraphBuffers buffers(device_);
        constexpr SDL_GPUBufferUsageFlags kBoth =
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        for (const std::span<const std::byte> bytes :
             {std::as_bytes(std::span(words.value().fixed)),
              std::as_bytes(std::span(words.value().neighbors)),
              std::as_bytes(std::span(words.value().links))}) {
            auto made = make_graph_buffer(bytes);
            if (!made) {
                return made.error();
            }
            buffers.images.push_back(made.value());
        }
        for (int k = 0; k < 2; ++k) {
            auto made = make_graph_buffer(std::as_bytes(std::span(desc.places)), kBoth);
            if (!made) {
                return made.error();
            }
            buffers.slots.push_back(made.value());
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("solving grains failed");
        }
        const detail::GrainsUniforms& uniforms = words.value().uniforms;
        const std::array<std::uint32_t, 2> groups = detail::grain_groups(uniforms.counts[0]);
        for (int iteration = 0; iteration < desc.iterations; ++iteration) {
            const auto from = static_cast<std::size_t>(iteration % 2);
            SDL_GPUStorageBufferReadWriteBinding output{};
            output.buffer = buffers.slots[1 - from];
            output.cycle = false;
            SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(commands, nullptr, 0, &output, 1);
            SDL_BindGPUComputePipeline(pass, grains_pipeline_);
            const std::array<SDL_GPUBuffer*, 4> inputs{buffers.images[0], buffers.images[1],
                                                       buffers.images[2], buffers.slots[from]};
            SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), 4);
            SDL_PushGPUComputeUniformData(commands, 0, &uniforms,
                                          static_cast<std::uint32_t>(sizeof(uniforms)));
            SDL_DispatchGPUCompute(pass, groups[0], groups[1], 1);
            SDL_EndGPUComputePass(pass);
        }
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("solving grains failed");
        }
        std::vector<std::array<float, 4>> out(desc.places.size());
        if (auto read = download(buffers.slots[static_cast<std::size_t>(desc.iterations % 2)],
                                 std::as_writable_bytes(std::span(out)), "grains");
            !read) {
            return read.error();
        }
        return out;
    }

    void destroy_skin(SkinId skin) override {
        const auto it = skins_.find(skin);
        if (it == skins_.end()) {
            return;
        }
        std::erase_if(skin_jobs_, [&](const SkinJob& job) { return job.skin == skin; });
        clear_idle_skin_poses();
        release_skin(it->second.buffers);
        skins_.erase(it);
    }

    void release_skin(std::array<SDL_GPUBuffer*, 3>& buffers) {
        for (SDL_GPUBuffer*& buffer : buffers) {
            if (buffer != nullptr) {
                SDL_ReleaseGPUBuffer(device_, buffer);
                buffer = nullptr;
            }
        }
    }

    bool uses_vertex_copy_pass() const noexcept {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (vertex_copy_pass_forced_for_test()) {
            return true;
        }
#endif
        return backend_ == Backend::D3D12;
    }

    void clear_idle_skin_poses() {
        if (skin_jobs_.empty()) {
            skin_poses_.clear();
        }
    }

    Result<void> reserve_vertex_stage(std::uint32_t bytes) {
        if (bytes == 0U || bytes <= vertex_stage_capacity_) {
            return {};
        }
        const std::uint32_t capacity =
            std::max({bytes,
                      static_cast<std::uint32_t>(std::min<std::uint64_t>(
                          std::uint64_t{vertex_stage_capacity_} * 2U, kMaxStorageBytes)),
                      kMinVertexBytes});
#ifdef SLASH_RENDER_TEST_HOOKS
        if (vertex_stage_alloc_fail_for_test()) {
            return make_error(ErrorCode::PlatformFailure,
                              "making room for a mesh vertex staging buffer failed");
        }
#endif
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        info.size = capacity;
        SDL_GPUBuffer* next = SDL_CreateGPUBuffer(device_, &info);
        if (next == nullptr) {
            return sdl_error("making room for a mesh vertex staging buffer failed");
        }
        if (vertex_stage_ != nullptr) {
            SDL_ReleaseGPUBuffer(device_, vertex_stage_);
        }
        vertex_stage_ = next;
        vertex_stage_capacity_ = capacity;
        return {};
    }

    Result<void> flush_skins() {
        if (skin_jobs_.empty()) {
            skin_poses_.clear();
            return {};
        }
        const std::vector<SkinJob> jobs = std::exchange(skin_jobs_, {});
        std::vector<std::uint32_t> poses = std::exchange(skin_poses_, {});
        const bool forced_copy = uses_vertex_copy_pass();
        std::vector<SkinJob> live_jobs;
        live_jobs.reserve(jobs.size());
        std::uint32_t max_stage_bytes = 0;
        for (SkinJob job : jobs) {
            const auto mesh = meshes_.find(job.mesh);
            const auto skin = skins_.find(job.skin);
            if (mesh == meshes_.end() || skin == skins_.end()) {
                continue;
            }
            const std::uint64_t bytes = std::uint64_t{mesh->second.vertex_count} * sizeof(Vertex3D);
            if (bytes > std::numeric_limits<std::uint32_t>::max()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "skinned mesh exceeds 32-bit buffer byte size");
            }
            job.copy_pass = job.copy_pass || forced_copy;
            if (job.copy_pass) {
                max_stage_bytes = std::max(max_stage_bytes, static_cast<std::uint32_t>(bytes));
            }
            live_jobs.push_back(job);
        }
        if (live_jobs.empty()) {
            return {};
        }
        if (skin_pipeline_ == nullptr) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_readonly_storage_buffers = 4;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 1;
            info.threadcount_x = kSkinThreads;
            info.threadcount_y = 1;
            info.threadcount_z = 1;
            auto made =
                create_compute_pipeline(info, shaders::kSkinComputeSpirv, shaders::kSkinComputeMsl,
                                        shaders::kSkinHlsl, "skinning");
            if (!made) {
                return made.error();
            }
            skin_pipeline_ = made.value();
        }
        if (max_stage_bytes > 0U) {
            if (auto stage = reserve_vertex_stage(max_stage_bytes); !stage) {
                return stage;
            }
        }
        std::vector<PreparedMeshWrite> writes;
        writes.reserve(live_jobs.size());
        auto release_all = [&]() {
            for (PreparedMeshWrite& write : writes) {
                release_prepared_write(write);
            }
        };
        for (const SkinJob& job : live_jobs) {
            const auto mesh = meshes_.find(job.mesh);
            auto prepared = prepare_mesh_write(mesh->second, job.copy_pass);
            if (!prepared) {
                release_all();
                return prepared.error();
            }
            writes.push_back(prepared.value());
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            release_all();
            return sdl_error("skinning meshes failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        Result<void> uploaded =
            upload_storage(copy, skin_poses_buffer_, std::as_bytes(std::span(poses)));
        SDL_EndGPUCopyPass(copy);
        if (uploaded) {
            bool first_stage = true;
            for (std::size_t i = 0; i < live_jobs.size(); ++i) {
                const SkinJob& job = live_jobs[i];
                const PreparedMeshWrite& write = writes[i];
                const auto skin = skins_.find(job.skin);
                if (write.bytes == 0U) {
                    continue;
                }
                SDL_GPUStorageBufferReadWriteBinding output{};
                output.buffer = write.copy_pass ? vertex_stage_ : write.target;
                output.cycle = write.copy_pass ? first_stage : true;
                if (write.copy_pass) {
                    first_stage = false;
                }
                SDL_GPUComputePass* pass =
                    SDL_BeginGPUComputePass(commands, nullptr, 0, &output, 1);
                SDL_BindGPUComputePipeline(pass, skin_pipeline_);
                const std::array<SDL_GPUBuffer*, 4> inputs{
                    skin->second.buffers[0], skin->second.buffers[1], skin->second.buffers[2],
                    skin_poses_buffer_.buffer};
                SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), 4);
                SDL_PushGPUComputeUniformData(commands, 0, &job.uniforms,
                                              static_cast<std::uint32_t>(sizeof(job.uniforms)));
                const std::array<std::uint32_t, 2> groups = skin_groups(job.uniforms.counts[0]);
                SDL_DispatchGPUCompute(pass, groups[0], groups[1], 1);
                SDL_EndGPUComputePass(pass);
                if (write.copy_pass) {
                    SDL_GPUCopyPass* stage_copy = SDL_BeginGPUCopyPass(commands);
                    const SDL_GPUBufferLocation src{.buffer = vertex_stage_, .offset = 0};
                    const SDL_GPUBufferLocation dst{.buffer = write.target, .offset = 0};
                    SDL_CopyGPUBufferToBuffer(stage_copy, &src, &dst, write.bytes, true);
                    SDL_EndGPUCopyPass(stage_copy);
                }
            }
        }
        const bool submitted = SDL_SubmitGPUCommandBuffer(commands);
        if (!uploaded) {
            release_all();
            return uploaded;
        }
        if (!submitted) {
            release_all();
            return sdl_error("skinning meshes failed");
        }
        for (std::size_t i = 0; i < live_jobs.size(); ++i) {
            Mesh& found = meshes_.at(live_jobs[i].mesh);
            commit_mesh_write(found, writes[i]);
            found.bounds = live_jobs[i].bounds;
            mark_mesh_instances_dirty(live_jobs[i].mesh);
        }
        return {};
    }

    Result<bool> begin_frame(const Frame& frame) override {
        if (!in_frame_) {
            if (auto skinned = flush_skins(); !skinned) {
                return skinned.error();
            }
        }
        if (!in_frame_ && rays_ != nullptr && frame.scene && frame.scene->path_trace &&
            !frame.scene->capture) {
            Frame traced = frame;
            Scene3D& scene = *traced.scene;
            scene.method = RenderMethod::ForwardPlus;
            scene.ssao.enabled = false;
            scene.ssr.enabled = false;
            scene.volumetric_fog.enabled = false;
            scene.ray_tracing = {};
            scene.use_taa = false;
            scene.fsr2.reset();
            scene.post.dof_far = false;
            scene.post.dof_near = false;
            return begin_scene_frame(traced);
        }
        return begin_scene_frame(frame);
    }

    Result<bool> begin_scene_frame(const Frame& frame) {
        if (in_frame_) {
            return frame_in_progress("begin_frame");
        }
        traced_ = false;
        path_traced_ = false;
        if (frame.scene) {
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
            if (auto checked = check_effects(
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
        }
        SDL_GPUTexture* target = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        SDL_GPUTextureFormat format = kTextureFormat;
        if (frame.target == TextureId::None) {
            if (window_ == nullptr) {
                return make_error(ErrorCode::InvalidArgument,
                                  "this device has no window; draw to a render-target texture");
            }
            format = SDL_GetGPUSwapchainTextureFormat(device_, window_);
        } else {
            const auto it = textures_.find(frame.target);
            if (it == textures_.end()) {
                return unknown_texture(frame.target);
            }
            if (!it->second.desc.render_target) {
                return not_a_render_target(frame.target);
            }
            target = it->second.gpu;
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
        auto pipeline = pipeline_for(format, ShaderKind::Sprite, BlendMode::Mix);
        if (!pipeline) {
            return pipeline.error();
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("starting a frame failed");
        }
        if (frame.target == TextureId::None) {
            if (!SDL_WaitAndAcquireGPUSwapchainTexture(commands, window_, &target, &width,
                                                       &height)) {
                SDL_CancelGPUCommandBuffer(commands);
                return sdl_error("getting the window's next image failed");
            }
            if (target == nullptr) {
                SDL_CancelGPUCommandBuffer(commands);
                start_frame(frame, nullptr, nullptr, 0, 0);
                return false;
            }
        }
        const auto [scene_width, scene_height] = scene_size(frame, width, height);
        path_traced_ = rays_ != nullptr && frame.scene && frame.scene->path_trace.has_value();
        if (frame.scene && frame.scene->method == RenderMethod::ForwardPlus) {
            if (auto ready = prepare_forward(format, width, height, frame.scene->post.auto_exposure,
                                             frame.target);
                !ready) {
                SDL_CancelGPUCommandBuffer(commands);
                return ready.error();
            }
            traced_ = traces_rays(*frame.scene);
            const bool sdfgi = uses_sdfgi(*frame.scene) && !path_traced_;
            if (uses_taa(*frame.scene)) {
                if (auto ready = prepare_taa(frame.target, scene_width, scene_height); !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (uses_fsr2(*frame.scene)) {
                if (auto ready =
                        prepare_fsr2(frame.target, {scene_width, scene_height, width, height},
                                     uses_fsr3(*frame.scene),
                                     metalfx_.temporal && frame.scene->fsr2.has_value() &&
                                         frame.scene->fsr2->metalfx,
                                     frame.scene->fsr2.has_value() ? frame.scene->fsr2->upscaler
                                                                   : std::string{});
                    !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (uses_frame_generation(*frame.scene, frame.target)) {
                if (auto ready = prepare_generation(
                        frame.target, {scene_width, scene_height}, {width, height},
                        !uses_taa(*frame.scene) && !uses_fsr2(*frame.scene));
                    !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (uses_motion_blur(*frame.scene)) {
                const bool generated = uses_frame_generation(*frame.scene, frame.target);
                const bool own = !uses_taa(*frame.scene) && !uses_fsr2(*frame.scene) && !generated;
                if (auto ready =
                        prepare_motion_blur(frame.target, {scene_width, scene_height}, own);
                    !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (uses_volumetric_fog(*frame.scene)) {
                if (auto ready =
                        prepare_volumetric_fog(frame.target, world_format(*frame.scene, format),
                                               fog_volume_size(frame.scene->volumetric_fog.settings,
                                                               scene_width, scene_height));
                    !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (uses_ssao(*frame.scene) && !(traced_ && ray_occlusion(*frame.scene))) {
                if (auto ready =
                        prepare_ssao(scene_width, scene_height, frame.scene->ssao.settings);
                    !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (uses_ssr(*frame.scene) && !(traced_ && ray_reflection(*frame.scene))) {
                if (auto ready = prepare_ssr(frame.target, scene_width, scene_height,
                                             frame.scene->ssr.settings);
                    !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (sdfgi) {
                if (auto ready = prepare_sdfgi(frame.target); !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (uses_ssao(*frame.scene) || uses_ssr(*frame.scene) || traced_ || sdfgi) {
                if (auto ready = prepare_screen(scene_width, scene_height, sdfgi ? 7 : 0); !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (traced_ || path_traced_) {
                if (auto ready = prepare_ray_shadows(scene_width, scene_height); !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
            if (path_traced_) {
                if (auto ready = prepare_path_background(scene_width, scene_height); !ready) {
                    SDL_CancelGPUCommandBuffer(commands);
                    return ready.error();
                }
            }
        } else if (frame.scene &&
                   (post_processes(frame.scene->post) || uses_effects(*frame.scene))) {
            if (auto ready = prepare_post(format, width, height); !ready) {
                SDL_CancelGPUCommandBuffer(commands);
                return ready.error();
            }
        }
        if (frame.scene && sky_draws(*frame.scene)) {
            if (auto ready = prepare_sky(
                    world_format(*frame.scene, format), scene_width, scene_height,
                    sky_variant(sky_uniforms(*frame.scene, scene_width, scene_height, {})));
                !ready) {
                SDL_CancelGPUCommandBuffer(commands);
                return ready.error();
            }
        }
        if (!frame.scene || !uses_ssr(*frame.scene) || (traced_ && ray_reflection(*frame.scene))) {
            forget_ssr_history(frame.target);
        }
        if (!frame.scene || !uses_effects(*frame.scene)) {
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
        if (!frame.scene || !uses_sdfgi(*frame.scene) || path_traced_) {
            forget_sdfgi_frames(frame.target);
        }
        if (!frame.scene || path_traced_ || traced_ || uses_sdfgi(*frame.scene) ||
            frame.scene->path_trace.has_value() || traces_rays(*frame.scene)) {
            forget_hzb_history(frame.target);
        }
        start_frame(frame, commands, target, width, height);
        frame_format_ = format;
        return true;
    }

    Result<bool> begin_capture(const Frame& frame) {
        if (frame.target != TextureId::None) {
            return make_error(ErrorCode::InvalidArgument,
                              "a capture frame draws into its atlas; its target is None");
        }
        Frame captured = frame;
        if (!captured.scene || !captured.scene->capture) {
            return make_error(ErrorCode::InvalidArgument, "a capture frame needs its capture");
        }
        Scene3D& scene = *captured.scene;
        const ProbeCapture capture = *scene.capture;
        if (auto checked = check_scene(scene); !checked) {
            return checked.error();
        }
        if (auto checked = check_sky(scene, [&](TextureId id) { return usable(id); }); !checked) {
            return checked.error();
        }
        scene.method = RenderMethod::ForwardPlus;
        scene.ssao.enabled = false;
        scene.ssr.enabled = false;
        scene.reflections.probes.clear();
        scene.post = {};
        captured.lighting = {};
        const std::uint32_t size = textures_.at(capture.atlas).desc.width;
        if (auto ready = prepare_forward(kTextureFormat, size, size, false, TextureId::None);
            !ready) {
            return ready.error();
        }
        traced_ = traces_rays(scene);
        path_traced_ = false;
        if (traced_) {
            for (const auto& ready :
                 {prepare_screen(size, size), prepare_ray_shadows(size, size)}) {
                if (!ready) {
                    return ready.error();
                }
            }
        }
        if (sky_draws(scene)) {
            if (auto ready = prepare_sky(kHdrFormat, size, size,
                                         sky_variant(sky_uniforms(scene, size, size, {})));
                !ready) {
                return ready.error();
            }
        }
        if (probe_raw_size_ != size) {
            if (probe_raw_ != nullptr) {
                pending_release_.push_back(std::exchange(probe_raw_, nullptr));
            }
            probe_raw_size_ = 0;
            auto raw = make_cube(size, probe_levels(size), kHdrFormat);
            if (!raw) {
                return raw.error();
            }
            probe_raw_ = raw.value();
            probe_raw_size_ = size;
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("starting a frame failed");
        }
        start_frame(captured, commands, nullptr, size, size);
        frame_format_ = kTextureFormat;
        return true;
    }

    static constexpr detail::GraphResource kNoResource =
        std::numeric_limits<detail::GraphResource>::max();

    struct FrameBindings {
#ifdef SLASH_RENDER_TEST_HOOKS
        FrameBindings() {
            if (graph_probe != nullptr) {
                ++graph_probe->live_frames;
                graph_probe->prepass_depth = nullptr;
                graph_probe->scene_depth = nullptr;
                graph_probe->world_images.clear();
                graph_probe->visibility_images.clear();
                graph_probe->depth_bindings = 0;
                graph_probe->normal_bindings = 0;
            }
        }
        ~FrameBindings() {
            if (graph_probe != nullptr) {
                --graph_probe->live_frames;
            }
        }
        FrameBindings(const FrameBindings&) = delete;
        FrameBindings& operator=(const FrameBindings&) = delete;
        FrameBindings(FrameBindings&&) = delete;
        FrameBindings& operator=(FrameBindings&&) = delete;
#endif
        detail::FrameGraph graph;
        Result<void> status;
        std::vector<SDL_GPUTexture*> attachment_writes;
        std::vector<detail::GraphResource> mesh_inputs;
        detail::GraphResource hzb_current = kNoResource;
        detail::GraphResource hzb_previous = kNoResource;
        detail::GraphResource cluster_geometry = kNoResource;
        detail::GraphResource cluster_args = kNoResource;
        detail::GraphResource cluster_shadow_args = kNoResource;
        detail::GraphResource mesh_draws = kNoResource;
        detail::GraphResource small_keys = kNoResource;
        detail::GraphResource small_flags = kNoResource;
        detail::GraphResource small_args = kNoResource;
        detail::GraphResource lighting = kNoResource;
        detail::GraphResource fog = kNoResource;

        [[nodiscard]] std::vector<GraphResource>
        mesh_reads(bool with_lighting, GraphResource depth = kNoResource) const {
            auto reads = mesh_inputs;
            if (with_lighting && lighting != kNoResource) {
                reads.push_back(lighting);
            }
            if (depth != kNoResource) {
                reads.push_back(depth);
            }
            return reads;
        }

        [[nodiscard]] std::vector<GraphResource> sky_reads(GraphResource color,
                                                           GraphResource depth) const {
            std::vector<GraphResource> reads{color, depth};
            if (fog != kNoResource) {
                reads.push_back(fog);
            }
            return reads;
        }

        bool first_attachment_write(SDL_GPUTexture* texture) {
            if (std::ranges::find(attachment_writes, texture) != attachment_writes.end()) {
                return false;
            }
            attachment_writes.push_back(texture);
            return true;
        }
        std::vector<SDL_GPUTexture*> bound;
        std::vector<std::pair<detail::GraphResource, SDL_GPUTexture**>> target_links;

        detail::GraphResource import(std::string_view name, SDL_GPUTexture* texture) {
            const detail::GraphResource r = graph.import(name);
            bound.resize(static_cast<std::size_t>(r) + 1U, nullptr);
            bound[r] = texture;
            return r;
        }

        detail::GraphResource transient(std::string_view name, detail::GraphShape shape,
                                        SDL_GPUTexture** target = nullptr) {
            const detail::GraphResource r = graph.transient(name, shape);
            bound.resize(static_cast<std::size_t>(r) + 1U, nullptr);
            if (target != nullptr) {
                target_links.emplace_back(r, target);
            }
            return r;
        }

        [[nodiscard]] SDL_GPUTexture* tex(detail::GraphResource r) const {
            return r < bound.size() ? bound[r] : nullptr;
        }
    };

    Result<void> finish_capture(SDL_GPUCommandBuffer* commands, const ProbeCapture& capture) {
        const std::uint32_t size = probe_raw_size_;
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTextureLocation from{
            .texture = active_targets_.world, .mip_level = 0, .layer = 0, .x = 0, .y = 0, .z = 0};
        const SDL_GPUTextureLocation to{
            .texture = probe_raw_, .mip_level = 0, .layer = capture.face, .x = 0, .y = 0, .z = 0};
        SDL_CopyGPUTextureToTexture(copy, &from, &to, size, size, 1, false);
        SDL_EndGPUCopyPass(copy);
        if (capture.face + 1 < kCubeFaces) {
            return {};
        }
        if (probe_pipeline_ == nullptr) {
            if (auto made = make_radiance_shaders(); !made) {
                return made;
            }
            auto pipeline = cube_pipeline(radiance_shaders_[0], radiance_shaders_[1], kHdrFormat);
            if (!pipeline) {
                return pipeline.error();
            }
            probe_pipeline_ = pipeline.value();
        }
        if (auto ready = prepare_radiance_sampler(); !ready) {
            return ready;
        }
        SDL_GPUTexture* atlas = textures_.at(capture.atlas).gpu;
        const std::uint32_t first = capture.cube * kCubeFaces;
        const std::uint32_t levels = probe_levels(size);
        const SDL_GPUTextureSamplerBinding source{.texture = probe_raw_,
                                                  .sampler = radiance_sampler_};
        const auto filter = [&](RadianceUniforms& uniforms, std::uint32_t level) {
            uniforms.options = {1.0F, 0.0F, 0.0F, 0.0F};
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                uniforms.params[0] = static_cast<float>(face);
                SDL_PushGPUFragmentUniformData(
                    commands, 0, &uniforms, static_cast<std::uint32_t>(sizeof(RadianceUniforms)));
                SDL_GPURenderPass* pass = begin_cube_pass(commands, atlas, first + face, level);
                SDL_BindGPUGraphicsPipeline(pass, probe_pipeline_);
                SDL_BindGPUFragmentSamplers(pass, 0, &source, 1);
                SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
                SDL_EndGPURenderPass(pass);
            }
        };
        for (std::uint32_t level = 1; level < levels; ++level) {
            const std::uint32_t n = std::max(size >> level, 1U);
            const auto mipmap = std::make_unique<RadianceUniforms>();
            mipmap->params = {0.0F, 1.0F / static_cast<float>(n), static_cast<float>(level - 1),
                              0.0F};
            filter(*mipmap, level);
            SDL_GPUCopyPass* back = SDL_BeginGPUCopyPass(commands);
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                const SDL_GPUTextureLocation level_from{.texture = atlas,
                                                        .mip_level = level,
                                                        .layer = first + face,
                                                        .x = 0,
                                                        .y = 0,
                                                        .z = 0};
                const SDL_GPUTextureLocation level_to{.texture = probe_raw_,
                                                      .mip_level = level,
                                                      .layer = face,
                                                      .x = 0,
                                                      .y = 0,
                                                      .z = 0};
                SDL_CopyGPUTextureToTexture(back, &level_from, &level_to, n, n, 1, false);
            }
            SDL_EndGPUCopyPass(back);
        }
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto uniforms = std::make_unique<RadianceUniforms>(
                radiance_uniforms(size, levels, level, capture.ggx_samples));
            filter(*uniforms, level);
        }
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
        if (vertices.empty() || frame_commands_ == nullptr) {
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
        if (auto checked = check_spatial_shader(material.shader); !checked) {
            return checked;
        }
        if (frame_commands_ == nullptr || !frame_.scene) {
            return {};
        }
        if (auto ready = prepare_shadows(*frame_.scene); !ready) {
            return ready;
        }
        if (auto ready = prepare_radiance(*frame_.scene); !ready) {
            return ready;
        }
        auto pipeline = mesh_pipeline_for(world_format(*frame_.scene, frame_format_), material,
                                          frame_.scene->method == RenderMethod::ForwardPlus);
        if (!pipeline) {
            return pipeline.error();
        }
        const LodView lod_view =
            make_lod_view(frame_.scene->camera, frame_.scene->projection,
                          static_cast<float>(frame_width_), frame_.scene->mesh_lod_threshold);
        const std::uint32_t picked =
            pick_mesh_lod(lod_view, transform, it->second.bounds.low, it->second.bounds.high,
                          it->second.lod_distances, lod_bias, lod,
                          static_cast<std::uint32_t>(it->second.ranges.size()));
        MeshBatch batch{.vertices = it->second.vertices,
                        .indices = it->second.indices,
                        .range = it->second.ranges[picked],
                        .bounds = it->second.bounds,
                        .pipeline = pipeline.value()};
        batch.previous_vertices = it->second.moved ? it->second.previous : it->second.vertices;
        batch.vertex_count = static_cast<std::uint32_t>(it->second.vertex_count);
        batch.version = it->second.version;
        batch.lod_bias = lod_bias;
        batch.fixed_lod = lod;
        if ((uses_prepass(*frame_.scene, frame_.target) || traced_ || uses_sdfgi(*frame_.scene)) &&
            material.transparency != Transparency::Alpha) {
            auto normal = uses_motion_vectors(*frame_.scene, frame_.target)
                              ? motion_pipeline_for(material.cull, material.shader)
                              : normal_pipeline_for(material.cull, material.shader);
            if (!normal) {
                return normal.error();
            }
            batch.normal_pipeline = normal.value();
        }
        if (uses_subsurface(*frame_.scene) && draws_subsurface(material)) {
            if (auto ready = prepare_subsurface(scene_width_, scene_height_); !ready) {
                return ready;
            }
            auto made = subsurface_pipeline_for(material.cull);
            if (!made) {
                return made.error();
            }
            batch.subsurface_pipeline = made.value();
        }
        if (uses_mesh_blend(*frame_.scene) && draws_mesh_blend(material) &&
            !game_vertex(material)) {
            if (auto ready = prepare_mesh_blend(); !ready) {
                return ready;
            }
            auto made = mesh_blend_id_pipeline_for(material.cull);
            if (!made) {
                return made.error();
            }
            batch.blend_pipeline = made.value();
        }
        if (material.shader != ShaderId::None && shadows != ShadowCasting::Off) {
            auto made = game_shadow_pipelines(material.shader);
            if (!made) {
                return made.error();
            }
            batch.shadow_pipelines = made.value();
        }
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.samplers.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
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
        if (auto checked = check_spatial_shader(material.shader); !checked) {
            return checked;
        }
        if (uses_sdfgi(*frame_.scene) || path_traced_ || frame_.scene->path_trace.has_value() ||
            traced_ || traces_rays(*frame_.scene) || frame_.scene->ray_tracing.shadows ||
            frame_.scene->ray_tracing.ambient_occlusion || frame_.scene->ray_tracing.reflections ||
            frame_.scene->ray_tracing.global_illumination) {
            return make_error(ErrorCode::InvalidArgument,
                              "direct cluster mesh draws are not supported with SDFGI, "
                              "ray-traced effects, or path tracing; draw a selected mesh instead");
        }
        if (frame_commands_ == nullptr) {
            return {};
        }
        const GpuClusterMesh& data = it->second;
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
        const auto max_words = static_cast<std::uint64_t>(kMaxStorageBytes / sizeof(std::uint32_t));
        const std::uint64_t new_scratch_words =
            static_cast<std::uint64_t>(cluster_scratch_words_) + scratch_words;
        const std::uint64_t index_multiplier = (want_cut ? 1ULL : 0ULL) + 1ULL;
        const std::uint64_t index_slots = index_multiplier * data.total_cluster_indices;
        const std::uint64_t new_out_indices =
            static_cast<std::uint64_t>(cluster_out_indices_) + index_slots;
        if (new_scratch_words > max_words || new_out_indices > max_words) {
            return make_error(ErrorCode::PlatformFailure,
                              "frame cluster culling buffers exceeded storage capacity");
        }
        if (auto ready = prepare_shadows(*frame_.scene); !ready) {
            return ready;
        }
        if (auto ready = prepare_radiance(*frame_.scene); !ready) {
            return ready;
        }
        auto pipeline = mesh_pipeline_for(world_format(*frame_.scene, frame_format_), material,
                                          frame_.scene->method == RenderMethod::ForwardPlus);
        if (!pipeline) {
            return pipeline.error();
        }
        MeshBatch batch{.vertices = data.vertices,
                        .indices = nullptr,
                        .range = {.first = 0, .count = data.total_cluster_indices},
                        .bounds = data.bounds,
                        .pipeline = pipeline.value()};
        batch.previous_vertices = data.vertices;
        batch.vertex_count = static_cast<std::uint32_t>(data.vertex_count);
        if ((uses_prepass(*frame_.scene, frame_.target) || traced_ || uses_sdfgi(*frame_.scene)) &&
            material.transparency != Transparency::Alpha) {
            auto normal = uses_motion_vectors(*frame_.scene, frame_.target)
                              ? motion_pipeline_for(material.cull, material.shader)
                              : normal_pipeline_for(material.cull, material.shader);
            if (!normal) {
                return normal.error();
            }
            batch.normal_pipeline = normal.value();
        }
        if (uses_subsurface(*frame_.scene) && draws_subsurface(material)) {
            if (auto ready = prepare_subsurface(scene_width_, scene_height_); !ready) {
                return ready;
            }
            auto made = subsurface_pipeline_for(material.cull);
            if (!made) {
                return made.error();
            }
            batch.subsurface_pipeline = made.value();
        }
        if (uses_mesh_blend(*frame_.scene) && draws_mesh_blend(material) &&
            !game_vertex(material)) {
            if (auto ready = prepare_mesh_blend(); !ready) {
                return ready;
            }
            auto made = mesh_blend_id_pipeline_for(material.cull);
            if (!made) {
                return made.error();
            }
            batch.blend_pipeline = made.value();
        }
        if (material.shader != ShaderId::None && shadows != ShadowCasting::Off) {
            auto made = game_shadow_pipelines(material.shader);
            if (!made) {
                return made.error();
            }
            batch.shadow_pipelines = made.value();
        }
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.samplers.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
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
            .vertices_buf = data.vertices,
            .groups_buf = data.groups_buf,
            .clusters_buf = data.clusters_buf,
            .source_indices_buf = data.source_indices_buf,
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

    void forget_target_histories(TextureId texture) {
        forget_exposure(texture);
        forget_ssr_history(texture);
        forget_compositor_history(texture);
        forget_taa_history(texture);
        forget_hzb_history(texture);
        forget_fsr2_frames(texture);
        forget_fog_frames(texture);
        forget_sdfgi_frames(texture);
        forget_generation_frames(texture);
        forget_motion_blur_frames(texture);
        std::erase_if(denoiser_states_, [&](const auto& entry) { return entry.first == texture; });
        std::erase_if(path_states_,
                      [texture](const PathState& state) { return state.target == texture; });
    }

    void invalidate_failed_frame() {
        if (!frame_.scene || frame_.scene->capture) {
            return;
        }
        const auto target = frame_.target;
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

    Result<void> end_frame() override {
        if (!in_frame_) {
            return no_frame("end_frame");
        }
        in_frame_ = false;
        if (frame_commands_ == nullptr) {
            Result<void> flushed = flush_particle_jobs();
            finish_frame();
            return flushed;
        }
        SDL_GPUCommandBuffer* commands = std::exchange(frame_commands_, nullptr);
#ifdef SLASH_RENDER_TEST_HOOKS
        if (small_triangle_probe != nullptr) {
            small_triangle_probe->flag_words = 0;
            small_triangle_probe->keys.clear();
            small_triangle_probe->flags.clear();
            small_triangle_probe->arguments.clear();
        }
#endif
        Result<void> uploaded = upload_frame(commands);
        if (!uploaded) {
            particle_jobs_.clear();
            submit_frame_commands(commands);
            finish_frame(false);
            return uploaded;
        }
        const auto base = static_cast<std::uint32_t>(vertices_.size());
        dispatch_particle_jobs(commands, base, vertices_.empty());
        const bool meshes = frame_.scene && shadow_plan_ && !mesh_draws_.empty();
        const bool forward = frame_.scene && frame_.scene->method == RenderMethod::ForwardPlus;
        const bool capture = frame_.scene && frame_.scene->capture;
        const bool compat_effects = !forward && frame_.scene && uses_effects(*frame_.scene);
        const bool world =
            meshes || capture || (frame_.scene && sky_draws(*frame_.scene)) ||
            (forward && (uses_dof(frame_.scene->post) || uses_fsr2(*frame_.scene) ||
                         uses_motion_blur(*frame_.scene) || uses_effects(*frame_.scene))) ||
            compat_effects;
        const bool post = !forward && frame_.scene && post_processes(frame_.scene->post);
        if (!meshes && !capture) {
            forget_hzb_history(frame_.target);
        }
        const bool run_3d_graph = frame_.scene && (world || forward || compat_effects || post);
        Result<void> drawn;
        detail::GraphResource graph_motion_res = std::numeric_limits<detail::GraphResource>::max();
        if (run_3d_graph) {
            using detail::GraphPassKind;
            using detail::GraphResource;
            const Scene3D& scene = *frame_.scene;
            FrameBindings bindings;
            auto* const fb = &bindings;
            const GraphResource frame_res = fb->import("frame", frame_texture_);
            const GraphResource screen_res = fb->import("screen", screen_.texture);
            const PostSize render_size{.width = scene_width_, .height = scene_height_};
            const PostSize display_size{.width = frame_width_, .height = frame_height_};
            const bool has_fsr2 = forward && uses_fsr2(scene);
            const bool post_tonemap = !capture &&
                                      !effects_at(scene, EffectCallback::PostTonemap).empty() &&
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
                ldr_res =
                    fb->transient("ldr",
                                  color_shape(frame_format_, display_size,
                                              SDL_GPUTextureFormatTexelBlockSize(frame_format_)),
                                  &active_targets_.ldr);
            }
            if (world) {
                depth_res = fb->transient("scene_depth", depth_shape(depth_format_, render_size),
                                          &active_targets_.depth);
            }
            const GraphResource compat_world_res =
                (post || compat_effects) ? post_world_res : frame_res;
            const GraphResource upscale_world_res = forward ? forward_world_res : compat_world_res;
            const GraphResource scene_world_res = has_fsr2 ? fsr_color_res : upscale_world_res;
            if (uses_effects(scene) && !capture) {
                if (auto prepared = prepare_effects_resources(commands, scene, *fb); !prepared) {
                    submit_frame_commands(commands);
                    finish_frame(false);
                    return prepared;
                }
            }
            if (world && path_traced_) {
                const GraphResource prepass_depth_res =
                    fb->transient("prepass_depth", depth_shape(depth_format_, render_size),
                                  &active_targets_.prepass_depth);
                const GraphResource prepass_normals_res =
                    fb->transient("prepass_normals", color_shape(kNormalFormat, render_size, 4),
                                  &active_targets_.prepass_normals);
                fb->graph.add_pass({.name = "path_prepass_clear",
                                    .kind = GraphPassKind::Render,
                                    .reads = {},
                                    .writes = {prepass_depth_res, prepass_normals_res}},
                                   [fb, commands, prepass_depth_res,
                                    prepass_normals_res](const detail::GraphContext&) {
                                       SDL_GPUColorTargetInfo normals{};
                                       normals.texture = fb->tex(prepass_normals_res);
                                       normals.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
                                       normals.load_op = SDL_GPU_LOADOP_CLEAR;
                                       normals.store_op = SDL_GPU_STOREOP_STORE;
                                       const SDL_GPUDepthStencilTargetInfo depth =
                                           shadow_target(fb->tex(prepass_depth_res));
                                       SDL_EndGPURenderPass(
                                           SDL_BeginGPURenderPass(commands, &normals, 1, &depth));
                                   });
                fb->graph.add_pass({.name = "path_trace",
                                    .kind = GraphPassKind::Compute,
                                    .reads = {prepass_depth_res, prepass_normals_res},
                                    .writes = {scene_world_res, depth_res}},
                                   [this, commands, &scene](const detail::GraphContext&) {
                                       draw_paths(commands, scene);
                                   });
            } else if (world) {
                drawn = build_mesh_passes(fb, commands, scene, meshes ? &*shadow_plan_ : nullptr,
                                          scene_world_res, upscale_world_res, depth_res, screen_res,
                                          graph_motion_res);
            }
            if (!drawn) {
                effects_frame_.reset();
                active_targets_ = {};
                particle_jobs_.clear();
                submit_frame_commands(commands);
                finish_frame(false);
                return drawn;
            }
            if (!meshes && uses_taa(scene)) {
                if (TaaHistory* history = find_taa_history(frame_.target); history != nullptr) {
                    history->primed = false;
                }
            }
            if (scene.capture) {
                const ProbeCapture cap = *scene.capture;
                const GraphResource probe_raw_res = fb->import("probe_raw", probe_raw_);
                detail::GraphPassDesc face{.name = "probe_capture",
                                           .kind = GraphPassKind::Copy,
                                           .reads = {forward_world_res},
                                           .writes = {probe_raw_res}};
                if (cap.face + 1 == kCubeFaces) {
                    const auto atlas = fb->import("probe_atlas", textures_.at(cap.atlas).gpu);
                    face.reads.insert(face.reads.end(), {probe_raw_res, atlas});
                    face.writes.push_back(atlas);
                }
                fb->graph.add_pass(std::move(face),
                                   [this, fb, commands, cap](const detail::GraphContext&) {
                                       fb->status = finish_capture(commands, cap);
                                   });
            } else if (forward) {
                add_forward_post_passes(fb, commands, scene, !world, forward_world_res, depth_res,
                                        graph_motion_res, frame_res, ldr_res);
            } else if (compat_effects) {
                if (!world) {
                    const Color clear_color = frame_.clear;
                    fb->graph.add_pass(
                        {.name = "compat_clear",
                         .kind = GraphPassKind::Render,
                         .reads = {},
                         .writes = {post_world_res}},
                        [fb, commands, post_world_res, clear_color](const detail::GraphContext&) {
                            SDL_GPUColorTargetInfo color{};
                            color.texture = fb->tex(post_world_res);
                            color.clear_color = {clear_color.r, clear_color.g, clear_color.b,
                                                 clear_color.a};
                            color.load_op = SDL_GPU_LOADOP_CLEAR;
                            color.store_op = SDL_GPU_STOREOP_STORE;
                            SDL_EndGPURenderPass(
                                SDL_BeginGPURenderPass(commands, &color, 1, nullptr));
                        });
                }
                if (!effects_at(scene, EffectCallback::PostUpscale).empty()) {
                    add_effect_passes(fb, commands, scene, EffectCallback::PostUpscale,
                                      post_world_res, kNoResource, kNoResource, false);
                }
                const GraphResource present_res = post_tonemap ? ldr_res : frame_res;
                if (post) {
                    add_compat_post_passes(fb, commands, scene.post, false, post_world_res,
                                           present_res);
                } else {
                    const std::uint32_t fw = frame_width_;
                    const std::uint32_t fh = frame_height_;
                    fb->graph.add_pass({.name = "compat_blit",
                                        .kind = GraphPassKind::Copy,
                                        .reads = {post_world_res},
                                        .writes = {present_res}},
                                       [fb, commands, post_world_res, present_res, fw,
                                        fh](const detail::GraphContext&) {
                                           SDL_GPUBlitInfo blit{};
                                           blit.source.texture = fb->tex(post_world_res);
                                           blit.source.w = fw;
                                           blit.source.h = fh;
                                           blit.destination.texture = fb->tex(present_res);
                                           blit.destination.w = fw;
                                           blit.destination.h = fh;
                                           blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
                                           blit.filter = SDL_GPU_FILTER_NEAREST;
                                           SDL_BlitGPUTexture(commands, &blit);
                                       });
                }
                if (post_tonemap) {
                    add_effect_passes(fb, commands, scene, EffectCallback::PostTonemap, ldr_res,
                                      kNoResource, kNoResource, false);
                    const std::uint32_t fw = frame_width_;
                    const std::uint32_t fh = frame_height_;
                    fb->graph.add_pass(
                        {.name = "tonemap_blit",
                         .kind = GraphPassKind::Copy,
                         .reads = {ldr_res},
                         .writes = {frame_res}},
                        [fb, commands, ldr_res, frame_res, fw, fh](const detail::GraphContext&) {
                            SDL_GPUBlitInfo blit{};
                            blit.source.texture = fb->tex(ldr_res);
                            blit.source.w = fw;
                            blit.source.h = fh;
                            blit.destination.texture = fb->tex(frame_res);
                            blit.destination.w = fw;
                            blit.destination.h = fh;
                            blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
                            blit.filter = SDL_GPU_FILTER_NEAREST;
                            SDL_BlitGPUTexture(commands, &blit);
                        });
                }
            } else if (post) {
                add_compat_post_passes(fb, commands, scene.post, !world, post_world_res, frame_res);
            }
            Result<detail::CompiledGraph> compiled = fb->graph.compile();
            if (!compiled) {
                log::error("compiling the frame graph failed",
                           {{"error", compiled.error().message}});
                drawn = compiled.error();
            } else {
                Result<std::vector<SDL_GPUTexture*>> handles = transient_pool_.acquire(
                    compiled.value(),
                    [this](const detail::GraphShape& shape) { return make_graph_texture(shape); },
                    [this](SDL_GPUTexture* texture) { pending_release_.push_back(texture); });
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
                    if (effects_frame_) {
                        bind_effects_frame(fb->graph, compiled.value(), handles.value(), scene);
                    }
                    fb->graph.execute_if(compiled.value(),
                                         [fb](std::uint32_t) { return fb->status.ok(); });
                    drawn = std::move(fb->status);
                    graph_report_ = fb->graph.report(compiled.value());
                    graph_report_.allocated_bytes = transient_pool_.frame_bytes();
#ifdef SLASH_RENDER_TEST_HOOKS
                    if (graph_probe != nullptr) {
                        graph_probe->report = graph_report_;
                    }
#endif
                }
            }
            active_targets_ = {};
            effects_frame_.reset();
            if (!drawn) {
#ifdef SLASH_RENDER_TEST_HOOKS
                if (small_triangle_probe != nullptr) {
                    small_triangle_probe->flag_words = 0;
                }
#endif
                particle_jobs_.clear();
                submit_frame_commands(commands);
                finish_frame(false);
                return drawn;
            }
            if (capture) {
                const bool submitted = submit_frame_commands(commands);
                finish_frame(submitted);
                if (!submitted) {
                    return sdl_error("sending the frame to the GPU failed");
                }
                return {};
            }
        }

        SDL_GPUColorTargetInfo color{};
        color.texture = frame_texture_;
        color.clear_color = {frame_.clear.r, frame_.clear.g, frame_.clear.b, frame_.clear.a};
        color.load_op = world || post || forward ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
        if (!batches_.empty()) {
            const Mat4 view = frame_.view.value_or(pixel_projection(
                static_cast<float>(frame_width_), static_cast<float>(frame_height_)));
            if (std::ranges::any_of(batches_, [](const Batch& batch) {
                    return batch.kind == ShaderKind::Material;
                })) {
                const auto lights =
                    std::make_unique<LightsUniforms>(lights_uniforms(frame_.lighting));
                SDL_PushGPUFragmentUniformData(commands, 1, lights.get(),
                                               static_cast<std::uint32_t>(sizeof(LightsUniforms)));
            }
            const SDL_GPUBufferBinding vertices{.buffer = vertex_buffer_, .offset = 0};
            SDL_BindGPUVertexBuffers(pass, 0, &vertices, 1);
            SDL_GPUGraphicsPipeline* bound = nullptr;
            std::optional<Mat4> pushed;
            const std::array<std::int32_t, 4> full_scissor{
                0, 0, static_cast<std::int32_t>(frame_width_),
                static_cast<std::int32_t>(frame_height_)};
            std::array<std::int32_t, 4> applied_scissor = full_scissor;
            for (const Batch& batch : batches_) {
                const std::array<std::int32_t, 4> want_scissor =
                    batch.material.scissor
                        ? clamp_scissor(*batch.material.scissor, frame_width_, frame_height_)
                        : full_scissor;
                if (want_scissor[2] <= 0 || want_scissor[3] <= 0) {
                    continue;
                }
                if (want_scissor != applied_scissor) {
                    const SDL_Rect rect{.x = want_scissor[0],
                                        .y = want_scissor[1],
                                        .w = want_scissor[2],
                                        .h = want_scissor[3]};
                    SDL_SetGPUScissor(pass, &rect);
                    applied_scissor = want_scissor;
                }
                const Mat4 matrix =
                    batch.material.transform ? multiply(view, *batch.material.transform) : view;
                if (pushed != matrix) {
                    SDL_PushGPUVertexUniformData(commands, 0, matrix.data(),
                                                 static_cast<std::uint32_t>(sizeof(matrix)));
                    pushed = matrix;
                }
                if (batch.pipeline != bound) {
                    SDL_BindGPUGraphicsPipeline(pass, batch.pipeline);
                    bound = batch.pipeline;
                }
                if (batch.material.shader != ShaderId::None) {
                    const VertexProgramUniforms uniforms =
                        vertex_program_uniforms(batch.material, batch.texel);
                    SDL_PushGPUVertexUniformData(commands, 1, &uniforms,
                                                 static_cast<std::uint32_t>(sizeof(uniforms)));
                }
                if (batch.kind == ShaderKind::Sprite) {
                    SDL_BindGPUFragmentSamplers(pass, 0, batch.samplers.data(), 1);
                } else {
                    push_program(commands, batch);
                    SDL_BindGPUFragmentSamplers(pass, 0, batch.samplers.data(),
                                                static_cast<std::uint32_t>(batch.samplers.size()));
                }
                SDL_DrawGPUPrimitives(pass, batch.count, 1,
                                      batch.particles ? base + batch.first : batch.first, 0);
            }
        }
        SDL_EndGPURenderPass(pass);
        const bool record_feedback =
            frame_.scene && !frame_.scene->capture && cluster_cull_ready_ && !cluster_jobs_.empty();
        PendingClusterFeedback queued_feedback;
        const bool sync_feedback = !frame_.scene || frame_.scene->sync_cluster_feedback;
        if (record_feedback) {
            if (cluster_cull_pipeline_ == nullptr) {
                harvest_cluster_feedback(false);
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
                harvest_cluster_feedback(false);
                if (!sync_feedback &&
                    pending_cluster_feedback_.size() >= kMaxPendingClusterFeedback) {
                    harvest_oldest_cluster_feedback();
                }
                const std::uint64_t serial = ++feedback_serial_;
                std::uint32_t total_words = 0;
                std::vector<ClusterFeedbackEntry> entries;
                entries.reserve(cluster_jobs_.size() + cluster_shadow_jobs_.size());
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
                    entries.push_back({.mesh = job.mesh,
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
                        const std::uint32_t src_word =
                            detail::cluster_group_feedback_at(job.scratch_base, job.group_count);
                        if (static_cast<std::uint64_t>(src_word) + job.group_count >
                            cluster_shadow_scratch_words_) {
                            continue;
                        }
                        entries.push_back({.mesh = job.mesh,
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
                    if (job.shadows != ShadowCasting::ShadowsOnly || has_entry.contains(job.mesh)) {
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
                    const auto total_bytes =
                        static_cast<std::uint32_t>(total_words * sizeof(std::uint32_t));
                    SDL_GPUTransferBuffer* transfer =
                        acquire_cluster_feedback_transfer(total_bytes);
                    if (transfer != nullptr) {
                        queued_feedback.transfer = transfer;
                        queued_feedback.capacity = std::max(total_bytes, queued_feedback_cap_);
                        queued_feedback.entries = std::move(entries);
                    }
                }
            }
        }
        count_generated_frame();
        const bool shown = frame_.target == TextureId::None;
        if (shown) {
            presenting(false);
        }
        SDL_GPUFence* frame_fence = nullptr;
        bool submitted = false;
        if (queued_feedback.transfer != nullptr && sync_feedback) {
            frame_read_scene_buffers_ = false;
            prune_scene_read_fences();
            frame_fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
            submitted = frame_fence != nullptr;
        } else {
            submitted = submit_frame_commands(commands);
        }
        if (shown) {
            presenting(true);
        }
        if (queued_feedback.transfer != nullptr) {
            if (!submitted) {
                log::warn("submitting cluster frame command buffer failed",
                          {{"error", SDL_GetError()}});
                recycle_cluster_feedback_transfer(queued_feedback.transfer,
                                                  queued_feedback.capacity);
            } else {
                bool frame_ok = true;
                if (frame_fence != nullptr) {
                    frame_ok = SDL_WaitForGPUFences(device_, true, &frame_fence, 1);
                    if (!frame_ok) {
                        log::warn("waiting for cluster frame fence failed",
                                  {{"error", SDL_GetError()}});
                    }
                    SDL_ReleaseGPUFence(device_, frame_fence);
                    frame_fence = nullptr;
                }
                SDL_GPUCommandBuffer* dl_commands =
                    frame_ok ? SDL_AcquireGPUCommandBuffer(device_) : nullptr;
                SDL_GPUFence* fence = nullptr;
                if (dl_commands != nullptr) {
                    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(dl_commands);
                    for (const ClusterFeedbackEntry& entry : queued_feedback.entries) {
                        const SDL_GPUBufferRegion src{
                            .buffer = entry.from_shadow ? cluster_shadow_scratch_.buffer
                                                        : cluster_scratch_.buffer,
                            .offset =
                                static_cast<std::uint32_t>(entry.src_word * sizeof(std::uint32_t)),
                            .size = static_cast<std::uint32_t>(entry.group_count *
                                                               sizeof(std::uint32_t))};
                        const SDL_GPUTransferBufferLocation dst{
                            .transfer_buffer = queued_feedback.transfer,
                            .offset = static_cast<std::uint32_t>(entry.dst_offset *
                                                                 sizeof(std::uint32_t))};
                        SDL_DownloadFromGPUBuffer(copy, &src, &dst);
                    }
                    SDL_EndGPUCopyPass(copy);
                    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(dl_commands);
                    if (fence == nullptr) {
                        log::warn("submitting cluster feedback download failed",
                                  {{"error", SDL_GetError()}});
                    }
                } else if (frame_ok) {
                    log::warn("acquiring cluster feedback command buffer failed",
                              {{"error", SDL_GetError()}});
                }
                if (fence == nullptr) {
                    recycle_cluster_feedback_transfer(queued_feedback.transfer,
                                                      queued_feedback.capacity);
                } else if (sync_feedback) {
                    queued_feedback.fence = fence;
                    finish_cluster_feedback_slot(queued_feedback, true);
                } else {
                    queued_feedback.fence = fence;
                    pending_cluster_feedback_.push_back(std::move(queued_feedback));
                }
            }
        }
        if (submitted) {
            ++stats_.frames;
        }
        finish_frame(submitted);
        if (!submitted) {
#ifdef SLASH_RENDER_TEST_HOOKS
            if (small_triangle_probe != nullptr) {
                small_triangle_probe->flag_words = 0;
            }
#endif
            return sdl_error("sending the frame to the GPU failed");
        }
#ifdef SLASH_RENDER_TEST_HOOKS
        if (small_triangle_probe != nullptr && small_triangle_probe->flag_words != 0) {
            auto& probe = *small_triangle_probe;
            probe.flags.resize(probe.flag_words);
            if (auto result =
                    download(small_.args, std::as_writable_bytes(std::span(probe.arguments)),
                             "small triangle draw commands");
                !result) {
                return result;
            }
            probe.keys.resize(std::size_t{scene_width_} * scene_height_);
            if (auto result = download(small_.flags, std::as_writable_bytes(std::span(probe.flags)),
                                       "small triangle flags");
                !result) {
                return result;
            }
            return download(small_.keys, std::as_writable_bytes(std::span(probe.keys)),
                            "small triangle winners");
        }
#endif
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
        const std::size_t size = std::size_t{desc.width} * desc.height * 4;
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
                                      static_cast<std::uint32_t>(size));
        if (transfer.get() == nullptr) {
            return gpu_operation_error("creating the texture readback buffer failed");
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return gpu_operation_error("starting the texture readback failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTextureRegion region = whole(it->second.gpu, desc);
        SDL_GPUTextureTransferInfo destination{};
        destination.transfer_buffer = transfer.get();
        SDL_DownloadFromGPUTexture(copy, &region, &destination);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
        if (fence == nullptr) {
            return gpu_operation_error("submitting the texture readback failed");
        }
        const bool finished = SDL_WaitForGPUFences(device_, true, &fence, 1);
        SDL_ReleaseGPUFence(device_, fence);
        if (!finished) {
            return gpu_operation_error("waiting for the texture readback fence failed");
        }
        const auto* mapped = static_cast<const std::uint8_t*>(
            SDL_MapGPUTransferBuffer(device_, transfer.get(), false));
        if (mapped == nullptr) {
            return gpu_operation_error("mapping the texture readback buffer failed");
        }
        Image image{.width = desc.width, .height = desc.height, .pixels = {}};
        image.pixels.assign(mapped, mapped + size);
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        return image;
    }

    VsyncMode set_vsync(VsyncMode mode) override {
        if (window_ == nullptr) {
            vsync_ = mode;
            return vsync_;
        }
        SDL_GPUPresentMode present = SDL_GPU_PRESENTMODE_VSYNC;
        VsyncMode effective = VsyncMode::Enabled;
        if (mode == VsyncMode::Disabled &&
            SDL_WindowSupportsGPUPresentMode(device_, window_, SDL_GPU_PRESENTMODE_IMMEDIATE)) {
            present = SDL_GPU_PRESENTMODE_IMMEDIATE;
            effective = VsyncMode::Disabled;
        } else if (mode == VsyncMode::Mailbox &&
                   SDL_WindowSupportsGPUPresentMode(device_, window_,
                                                    SDL_GPU_PRESENTMODE_MAILBOX)) {
            present = SDL_GPU_PRESENTMODE_MAILBOX;
            effective = VsyncMode::Mailbox;
        }
        if (!SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                           present)) {
            log::warn("changing V-Sync failed", {{"error", SDL_GetError()}});
            return vsync_;
        }
        vsync_ = effective;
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
        stats.pipelines = static_cast<std::uint32_t>(made_keys_.size());
        stats.pipelines_on_demand = pipelines_on_demand_;
        stats.transient_bytes = graph_report_.transient_bytes;
        stats.transient_allocated_bytes = graph_report_.allocated_bytes;
        stats.persistent_instances = persistent_slots_.live();
        return stats;
    }

    [[nodiscard]] MetalFxSupport metalfx() const override { return metalfx_; }
    [[nodiscard]] bool ray_tracing() const override { return rays_ != nullptr; }
    [[nodiscard]] bool generates_frames() const override { return true; }
    [[nodiscard]] NativeDevice native_device() const override {
        return detail::native_device(device_, backend_);
    }

    Result<void> copy_to_native(TextureId source, const NativeTexture& target) override {
        if (in_frame_) {
            return frame_in_progress("copy_to_native");
        }
        if (backend_ != Backend::Vulkan && backend_ != Backend::D3D12 &&
            backend_ != Backend::Metal) {
            return RenderDevice::copy_to_native(source, target);
        }
        const auto it = textures_.find(source);
        if (it == textures_.end()) {
            return unknown_texture(source);
        }
        const TextureDesc& desc = it->second.desc;
        if (!desc.render_target || desc.format != TextureFormat::Rgba8) {
            return make_error(ErrorCode::InvalidArgument,
                              "copy_to_native copies RGBA8 render targets");
        }
        if (target.image == nullptr || target.width != desc.width || target.height != desc.height) {
            return make_error(ErrorCode::InvalidArgument,
                              "copy_to_native's target is " + std::to_string(target.width) + "x" +
                                  std::to_string(target.height) + ", the texture " +
                                  std::to_string(desc.width) + "x" + std::to_string(desc.height));
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("copying into a native image failed");
        }
        const NativeTexture from =
            detail::native_texture(device_, it->second.gpu, desc.width, desc.height);
        void* native = SDL_SlashGPUNativeCommandBuffer(commands);
        Result<void> copied = make_error(ErrorCode::PlatformFailure, "no native copy");
        if (backend_ == Backend::Vulkan) {
            copied = detail::copy_native_vulkan(native_device(), native, from, target);
        } else if (backend_ == Backend::D3D12) {
            copied = detail::copy_native_d3d12(native, from, target);
        } else {
            copied = detail::copy_native_metal(native, from, target);
        }
        if (!SDL_SubmitGPUCommandBuffer(commands) && copied) {
            return sdl_error("copying into a native image failed");
        }
        return copied;
    }
    Result<LightmapTraced> trace_lightmap(const LightmapTrace& trace) override {
        if (rays_ == nullptr) {
            return Error{ErrorCode::NotFound, "this device doesn't trace rays"};
        }
        if (in_frame_) {
            return Error{ErrorCode::InvalidArgument, "trace_lightmap is called outside frames"};
        }
        return rays_->trace_lightmap(trace);
    }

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
        if (auto ready = generation_pipeline(); !ready) {
            return ready;
        }
        auto draw = generation_draw_pipeline(gpu_format(made.stored));
        if (!draw) {
            return draw.error();
        }
        GenerationFrames& frames = generation_frames(target);
        const std::array<std::uint32_t, 2> display{shown.desc.width, shown.desc.height};
        if (auto ready = generation_buffers(
                frames, frames.prepared ? frames.layout.render : display, display);
            !ready) {
            return ready;
        }
        if (frames.frames == 0) {
            frames.still_reprojection = reprojection(kNoCamera, kNoCamera);
            frames.camera = frame_generation_camera(kNoCamera);
        }
        const bool reset =
            frames.fresh || frames.frames == 0 || frames.generated_from + 1 != frames.frames;
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("generating a frame failed");
        }
        if (!frames.prepared) {
            run_generation(commands, frames,
                           frame_generation_prepare_plan(frames.layout, frames.still_reprojection,
                                                         frames.camera, true),
                           shown.gpu, nullptr);
        }
        run_generation(commands, frames, frame_generation_plan(frames.layout, frames.camera, reset),
                       shown.gpu, nullptr);
        SDL_GPUColorTargetInfo color{};
        color.texture = made.gpu;
        color.load_op = SDL_GPU_LOADOP_DONT_CARE;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, draw.value());
        SDL_BindGPUFragmentStorageBuffers(pass, 0, &frames.words, 1);
        const std::array<std::uint32_t, 4> where{
            display[0],
            frames.layout.sections.at(static_cast<std::size_t>(FrameGenerationSection::OutRgba)), 0,
            0};
        SDL_PushGPUFragmentUniformData(commands, 0, where.data(),
                                       static_cast<std::uint32_t>(sizeof(where)));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("generating a frame failed");
        }
        frames.generated_from = frames.frames;
        frames.fresh = false;
        return {};
    }

    Result<void> generate_frames(TextureId target, std::span<const TextureId> into,
                                 std::string_view generator) override {
        if (generator.empty()) {
            return RenderDevice::generate_frames(target, into, generator);
        }
        if (in_frame_) {
            return frame_in_progress("generate_frames");
        }
        const auto shown_it = textures_.find(target);
        if (shown_it == textures_.end()) {
            return unknown_texture(target);
        }
        if (!shown_it->second.desc.render_target) {
            return not_a_render_target(target);
        }
        const Texture& shown = shown_it->second;
        if (into.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "generate_frames writes into at least one render target");
        }
        std::vector<NativeTexture> outputs;
        outputs.reserve(into.size());
        for (const TextureId id : into) {
            const auto it = textures_.find(id);
            if (it == textures_.end()) {
                return unknown_texture(id);
            }
            if (!it->second.desc.render_target) {
                return not_a_render_target(id);
            }
            if (id == target) {
                return make_error(ErrorCode::InvalidArgument,
                                  "generate_frames writes into other render targets than target");
            }
            if (it->second.desc.width != shown.desc.width ||
                it->second.desc.height != shown.desc.height) {
                return make_error(ErrorCode::InvalidArgument,
                                  "generate_frames writes into render targets of target's size");
            }
            outputs.push_back(
                native_texture(device_, it->second.gpu, shown.desc.width, shown.desc.height));
        }
        const std::optional<FrameGeneratorInfo> info = find_frame_generator(generator);
        if (!info) {
            return make_error(ErrorCode::NotFound,
                              "no frame generator is named " + std::string(generator));
        }
        if (into.size() > info->max_frames) {
            return make_error(ErrorCode::InvalidArgument,
                              "frame generator " + info->name + " makes at most " +
                                  std::to_string(info->max_frames) + " frames between two");
        }
        GenerationFrames& frames = generation_frames(target);
        bool fresh = false;
        if (frames.added != generator) {
            frames.generator = info->make();
            if (frames.generator == nullptr) {
                frames.added.clear();
                return make_error(ErrorCode::InvalidArgument,
                                  "frame generator " + info->name + " made nothing");
            }
            frames.added = info->name;
            fresh = true;
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("generating frames failed");
        }
        const std::array<std::uint32_t, 2> render =
            frames.kept ? frames.kept_size : std::array{shown.desc.width, shown.desc.height};
        const GeneratedFrames generated{
            .device = detail::native_device(device_, backend_),
            .commands = SDL_SlashGPUNativeCommandBuffer(commands),
            .size = {.render_width = render[0],
                     .render_height = render[1],
                     .output_width = shown.desc.width,
                     .output_height = shown.desc.height},
            .color = native_texture(device_, shown.gpu, shown.desc.width, shown.desc.height),
            .depth = frames.kept ? native_texture(device_, frames.kept_depth, render[0], render[1])
                                 : NativeTexture{},
            .motion = frames.kept
                          ? native_texture(device_, frames.kept_motion, render[0], render[1])
                          : NativeTexture{},
            .outputs = outputs,
            .reset = fresh || frames.frames == 0 || frames.generated_from + 1 != frames.frames,
            .projection = frames.scene_projection,
            .camera = frames.scene_camera};
        Result<void> made = frames.generator->generate(generated);
        SDL_SlashGPURestoreState(commands);
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("generating frames failed");
        }
        if (!made) {
            return made;
        }
        frames.generated_from = frames.frames;
        return {};
    }

    Result<void> metalfx_spatial(TextureId source, TextureId target) override {
        if (!metalfx_.spatial) {
            return RenderDevice::metalfx_spatial(source, target);
        }
        if (in_frame_) {
            return frame_in_progress("metalfx_spatial");
        }
        const auto from = textures_.find(source);
        if (from == textures_.end()) {
            return unknown_texture(source);
        }
        const auto to = textures_.find(target);
        if (to == textures_.end()) {
            return unknown_texture(target);
        }
        const TextureDesc& in = from->second.desc;
        const TextureDesc& out = to->second.desc;
        if (!in.render_target || !out.scaled_into || out.width < in.width ||
            out.height < in.height) {
            return make_error(ErrorCode::InvalidArgument,
                              "MetalFX scales a render target up into a larger one made "
                              "scaled_into");
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("scaling with MetalFX failed");
        }
        if (auto encoded = encode_metalfx_spatial(device_, commands, metalfx_spatial_scaler_,
                                                  from->second.gpu, to->second.gpu, true);
            !encoded) {
            SDL_CancelGPUCommandBuffer(commands);
            return encoded;
        }
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("scaling with MetalFX failed");
        }
        return {};
    }

private:
    struct Texture {
        SDL_GPUTexture* gpu = nullptr;
        TextureDesc desc;
        TextureFormat stored = TextureFormat::Rgba8;
        bool renderable = false;
    };

    struct Batch {
        TextureId texture = TextureId::None;
        Material material;
        ShaderKind kind = ShaderKind::Sprite;
        SDL_GPUGraphicsPipeline* pipeline = nullptr;
        std::array<SDL_GPUTextureSamplerBinding, kMaterialSamplers> samplers{};
        std::array<float, 4> texel{};
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        bool particles = false;
    };

    struct PipelineKey2D {
        SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
        ShaderKind kind = ShaderKind::Sprite;
        BlendMode blend = BlendMode::Mix;
        ShaderId game = ShaderId::None;
        bool operator==(const PipelineKey2D&) const = default;
    };

    struct PipelineKey2DHash {
        std::size_t operator()(const PipelineKey2D& k) const noexcept {
            std::uint64_t h = static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.format));
            auto mix = [&h](std::uint64_t v) noexcept {
                h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6U) + (h >> 2U);
            };
            mix(static_cast<std::uint64_t>(k.kind));
            mix(static_cast<std::uint64_t>(k.blend));
            mix(static_cast<std::uint64_t>(k.game));
            return std::hash<std::uint64_t>{}(h);
        }
    };

    struct Mesh {
        SDL_GPUBuffer* vertices = nullptr;
        SDL_GPUBuffer* indices = nullptr;
        std::size_t vertex_count = 0;
        std::vector<IndexRange> ranges{};   // NOLINT(readability-redundant-member-init)
        std::vector<float> lod_distances{}; // NOLINT(readability-redundant-member-init)
        Bounds bounds;
        SDL_GPUBuffer* previous = nullptr;
        SDL_GPUBuffer* spare = nullptr;
        bool moved = false;
        bool storage = false;
        bool previous_storage = false;
        bool spare_storage = false;
        std::uint64_t version = 0;
        std::uint32_t index_capacity = 0;
    };

    struct GpuSkin {
        SkinWords words;
        std::array<SDL_GPUBuffer*, 3> buffers{};
        bool has_weights = false;
    };

    struct SkinJob {
        MeshId mesh = MeshId::None;
        SkinId skin = SkinId::None;
        SkinUniforms uniforms;
        Bounds bounds;
        bool copy_pass = false;
    };

    struct PreparedMeshWrite {
        SDL_GPUBuffer* target = nullptr;
        SDL_GPUBuffer* created_previous = nullptr;
        SDL_GPUBuffer* created_spare = nullptr;
        SDL_GPUBuffer* replaced_target = nullptr;
        std::uint32_t bytes = 0;
        bool created_previous_storage = false;
        bool created_spare_storage = false;
        bool swaps_previous = false;
        bool swaps_spare = false;
        bool copy_pass = false;
    };

    static constexpr std::size_t kNoClusterJob = std::numeric_limits<std::size_t>::max();

    struct ClusterFallback {
        std::vector<std::uint32_t> groups;
        std::vector<std::uint32_t> clusters;
        std::vector<std::uint32_t> source_indices;
    };

    struct GpuClusterMesh {
        SDL_GPUBuffer* vertices = nullptr;
        SDL_GPUBuffer* groups_buf = nullptr;
        SDL_GPUBuffer* clusters_buf = nullptr;
        SDL_GPUBuffer* source_indices_buf = nullptr;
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

    struct FeedbackTransfer {
        SDL_GPUTransferBuffer* buffer = nullptr;
        std::uint32_t capacity = 0;
    };

    struct PendingClusterFeedback {
        SDL_GPUTransferBuffer* transfer = nullptr;
        std::uint32_t capacity = 0;
        SDL_GPUFence* fence = nullptr;
        std::vector<ClusterFeedbackEntry> entries;
    };

    static constexpr std::size_t kMaxPendingClusterFeedback = 3;
    static constexpr std::size_t kMaxFreeClusterFeedback = 4;

    struct HzbHistory {
        std::array<SDL_GPUBuffer*, 2> buffers{};
        std::uint64_t capacity = 0;
        std::size_t last = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t levels = 0;
        std::array<std::uint32_t, detail::kHzbMaxLevels> offsets{};
        Mat4 prev_jittered_vp{};
        std::uint64_t origin_revision = 0;
        bool primed = false;
    };

    struct ClusterCullJob {
        ClusterMeshId mesh = ClusterMeshId::None;
        std::uint64_t page_revision = 0;
        std::uint32_t group_count = 0;
        std::uint32_t cluster_count = 0;
        SDL_GPUBuffer* vertices_buf = nullptr;
        SDL_GPUBuffer* groups_buf = nullptr;
        SDL_GPUBuffer* clusters_buf = nullptr;
        SDL_GPUBuffer* source_indices_buf = nullptr;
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
        std::uint32_t cpu_visible_indices = 0;
    };

    struct ClusterShadowJob {
        ClusterMeshId mesh = ClusterMeshId::None;
        std::uint64_t page_revision = 0;
        std::uint32_t group_count = 0;
        SDL_GPUBuffer* groups_buf = nullptr;
        SDL_GPUBuffer* clusters_buf = nullptr;
        SDL_GPUBuffer* source_indices_buf = nullptr;
        std::shared_ptr<ClusterFallback> fallback;
        std::vector<std::uint32_t> cpu_feedback;
        detail::ClusterCullUniforms uniforms{};
        std::uint32_t scratch_base = 0;
        std::uint32_t cut_index_base = 0;
        std::uint32_t out_index_capacity = 0;
        std::uint32_t cut_args_byte_offset = 0;
    };

    void release_cluster_mesh(GpuClusterMesh& mesh) {
        for (SDL_GPUBuffer* buffer :
             {mesh.vertices, mesh.groups_buf, mesh.clusters_buf, mesh.source_indices_buf}) {
            if (buffer != nullptr) {
                SDL_ReleaseGPUBuffer(device_, buffer);
            }
        }
        mesh.vertices = nullptr;
        mesh.groups_buf = nullptr;
        mesh.clusters_buf = nullptr;
        mesh.source_indices_buf = nullptr;
    }

    SDL_GPUTransferBuffer* acquire_cluster_feedback_transfer(std::uint32_t bytes) {
        for (auto it = free_cluster_feedback_.begin(); it != free_cluster_feedback_.end(); ++it) {
            if (it->capacity >= bytes) {
                SDL_GPUTransferBuffer* buffer = it->buffer;
                queued_feedback_cap_ = it->capacity;
                free_cluster_feedback_.erase(it);
                return buffer;
            }
        }
        const std::uint32_t alloc_bytes = std::max<std::uint32_t>(bytes, 256U);
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size = alloc_bytes;
        SDL_GPUTransferBuffer* buffer = SDL_CreateGPUTransferBuffer(device_, &info);
        queued_feedback_cap_ = buffer != nullptr ? alloc_bytes : 0U;
        return buffer;
    }

    void recycle_cluster_feedback_transfer(SDL_GPUTransferBuffer* buffer, std::uint32_t capacity) {
        if (buffer == nullptr) {
            return;
        }
        if (free_cluster_feedback_.size() < kMaxFreeClusterFeedback) {
            free_cluster_feedback_.push_back({.buffer = buffer, .capacity = capacity});
            return;
        }
        const auto smallest =
            std::ranges::min_element(free_cluster_feedback_, {}, &FeedbackTransfer::capacity);
        if (smallest != free_cluster_feedback_.end() && capacity > smallest->capacity) {
            SDL_ReleaseGPUTransferBuffer(device_, smallest->buffer);
            *smallest = {.buffer = buffer, .capacity = capacity};
        } else {
            SDL_ReleaseGPUTransferBuffer(device_, buffer);
        }
    }

    void finish_cluster_feedback_slot(PendingClusterFeedback& slot, bool wait) {
        bool ready = true;
        if (slot.fence != nullptr) {
            if (wait) {
                ready = SDL_WaitForGPUFences(device_, true, &slot.fence, 1);
                if (!ready) {
                    log::warn("waiting for cluster feedback fence failed",
                              {{"error", SDL_GetError()}});
                }
            }
            SDL_ReleaseGPUFence(device_, slot.fence);
            slot.fence = nullptr;
        }
        if (slot.transfer != nullptr) {
            const auto* mapped = ready ? static_cast<const std::uint32_t*>(SDL_MapGPUTransferBuffer(
                                             device_, slot.transfer, false))
                                       : nullptr;
            if (ready && mapped == nullptr) {
                log::warn("mapping cluster feedback transfer buffer failed",
                          {{"error", SDL_GetError()}});
            }
            if (mapped != nullptr) {
                std::unordered_map<ClusterMeshId, bool> reset;
                for (const ClusterFeedbackEntry& entry : slot.entries) {
                    const auto live_it = cluster_meshes_.find(entry.mesh);
                    if (live_it == cluster_meshes_.end() ||
                        live_it->second.page_revision != entry.page_revision) {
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
                    const std::uint32_t* src = mapped + entry.dst_offset;
                    for (std::size_t g = 0; g < n; ++g) {
                        dst[g] = merge_cluster_feedback(dst[g], src[g]);
                    }
                }
                SDL_UnmapGPUTransferBuffer(device_, slot.transfer);
            }
            recycle_cluster_feedback_transfer(slot.transfer, slot.capacity);
            slot.transfer = nullptr;
            slot.capacity = 0;
        }
        slot.entries.clear();
    }

    void harvest_cluster_feedback(bool wait_all) {
        for (auto it = pending_cluster_feedback_.begin(); it != pending_cluster_feedback_.end();) {
            if (wait_all || it->fence == nullptr || SDL_QueryGPUFence(device_, it->fence)) {
                finish_cluster_feedback_slot(*it, wait_all);
                it = pending_cluster_feedback_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void harvest_oldest_cluster_feedback() {
        if (pending_cluster_feedback_.empty()) {
            return;
        }
        finish_cluster_feedback_slot(pending_cluster_feedback_.front(), true);
        pending_cluster_feedback_.erase(pending_cluster_feedback_.begin());
    }

    void release_cluster_feedback_resources() {
        for (PendingClusterFeedback& slot : pending_cluster_feedback_) {
            if (slot.fence != nullptr) {
                SDL_ReleaseGPUFence(device_, slot.fence);
                slot.fence = nullptr;
            }
            if (slot.transfer != nullptr) {
                SDL_ReleaseGPUTransferBuffer(device_, slot.transfer);
                slot.transfer = nullptr;
            }
        }
        pending_cluster_feedback_.clear();
        for (const FeedbackTransfer& free : free_cluster_feedback_) {
            if (free.buffer != nullptr) {
                SDL_ReleaseGPUTransferBuffer(device_, free.buffer);
            }
        }
        free_cluster_feedback_.clear();
    }

    struct MeshBatch {
        SDL_GPUBuffer* vertices = nullptr;
        SDL_GPUBuffer* indices = nullptr;
        IndexRange range;
        Bounds bounds;
        SDL_GPUGraphicsPipeline* pipeline = nullptr;
        SDL_GPUGraphicsPipeline* normal_pipeline = nullptr;
        SDL_GPUGraphicsPipeline* subsurface_pipeline = nullptr;
        SDL_GPUGraphicsPipeline* blend_pipeline = nullptr;
        std::uint32_t blend_slot = 0;
        std::array<SDL_GPUGraphicsPipeline*, 3> shadow_pipelines{};
        std::array<SDL_GPUTextureSamplerBinding, kMeshTextures> samplers{};
        SDL_GPUBuffer* previous_vertices = nullptr;
        std::uint32_t vertex_count = 0;
        std::uint64_t version = 0;
        std::size_t cluster_job = kNoClusterJob;
        MaterialId material_id = MaterialId::None;
        std::uint32_t persistent_slot = kNoSlot;
        float lod_bias = 1.0F;
        std::uint32_t fixed_lod = kAutoLod;
    };

    struct ShadowAtlasTexture {
        SDL_GPUTexture* texture = nullptr;
        std::uint32_t size = 0;
    };

    enum class MeshPass : std::uint8_t { Color, Normal, Motion };

    struct MeshPipelineKey {
        SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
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
        bool operator==(const MeshPipelineKey&) const = default;
    };

    struct MeshPipelineKeyHash {
        std::size_t operator()(const MeshPipelineKey& k) const noexcept {
            const auto mix = [](std::size_t seed, std::size_t v) noexcept {
                return seed ^ (v + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U));
            };
            std::size_t h = std::hash<int>{}(static_cast<int>(k.format));
            const std::uint64_t flags = (static_cast<std::uint64_t>(k.cull)) |
                                        (static_cast<std::uint64_t>(k.blend) << 4U) |
                                        (static_cast<std::uint64_t>(k.pass) << 8U) |
                                        (static_cast<std::uint64_t>(k.depth_compare) << 12U) |
                                        (static_cast<std::uint64_t>(k.blended) << 16U) |
                                        (static_cast<std::uint64_t>(k.clustered) << 17U) |
                                        (static_cast<std::uint64_t>(k.depth_test) << 18U) |
                                        (static_cast<std::uint64_t>(k.depth_write) << 19U) |
                                        (static_cast<std::uint64_t>(k.has_depth) << 20U);
            h = mix(h, std::hash<std::uint64_t>{}(flags));
            h = mix(h, std::hash<std::uint64_t>{}(static_cast<std::uint64_t>(k.game)));
            return h;
        }
    };

    struct MeshPassOverrideInstance {
        std::size_t source_index = 0;
        Material3D material{};
    };

    struct MeshPassDraw {
        std::size_t source_index = 0;
        std::size_t instance_index = 0;
        std::size_t cluster_job = kNoClusterJob;
        Material3D effective_material{};
        MeshSurfaceUniforms surface{};
        SDL_GPUGraphicsPipeline* pipeline = nullptr;
        std::array<SDL_GPUTextureSamplerBinding, kMeshTextures> samplers{};
        bool has_game_shader = false;
        bool has_game_vertex = false;
    };

    struct MeshPassPlan {
        std::vector<MeshPassDraw> draws;
        std::vector<std::size_t> order;
        std::uint32_t run_first = 0;
        std::uint32_t run_count = 0;
    };

    struct ActiveMeshPasses {
        std::vector<MeshPassPlan> plans;
        std::vector<CullRun> runs;
        std::uint32_t list_at = 0;
        MeshCameraUniforms camera{};
        std::shared_ptr<MeshSceneUniforms> lights;
        const ShadowPlan* shadow_plan = nullptr;
        std::array<SDL_GPUTextureSamplerBinding, kMeshTextures + 5> samplers{};
        FogFrames* fog = nullptr;
        bool clustered = false;
        bool cull_ready = false;
    };

    struct StorageBuffer {
        SDL_GPUBuffer* buffer = nullptr;
        SDL_GPUTransferBuffer* transfer = nullptr;
        std::uint32_t capacity = 0;
    };

    struct EffectPipelineKey {
        std::uint32_t output_count = 1;
        std::array<SDL_GPUTextureFormat, kMaxCompositorOutputs> formats{};
        bool operator==(const EffectPipelineKey&) const = default;
    };

    struct GameShader {
        ShaderType type = ShaderType::Canvas;
        SDL_GPUShader* vertex = nullptr;
        SDL_GPUShader* fragment = nullptr;
        SDL_GPUShader* clustered = nullptr;
        SDL_GPUShader* normal = nullptr;
        SDL_GPUShader* motion = nullptr;
        SDL_GPUShader* motion_vertex = nullptr;
        SDL_GPUShader* shadow_vertex = nullptr;
        SDL_GPUShader* shadow = nullptr;
        SDL_GPUComputePipeline* compute_pipeline = nullptr;
        std::vector<std::pair<EffectPipelineKey, SDL_GPUGraphicsPipeline*>> effect_pipelines;
        std::string hash{}; // NOLINT(readability-redundant-member-init): shader_hash, in keys
        std::uint8_t compositor_outputs = 1;
        bool compositor_compute = false;
        bool retired = false;
    };

    Result<ShaderId> create_spatial_shader(const CompiledShader& shader) {
        const auto code = [&](const ShaderStage& stage) {
            return ShaderCode{.vertex_spirv = {},
                              .fragment_spirv = spirv_bytes(stage.spirv),
                              .vertex_msl = {},
                              .fragment_msl = stage.msl,
                              .hlsl = stage.hlsl};
        };
        const ShaderCode compatibility{.vertex_spirv = {},
                                       .fragment_spirv = spirv_bytes(shader.spirv_fragment),
                                       .vertex_msl = {},
                                       .fragment_msl = shader.msl_fragment,
                                       .hlsl = shader.hlsl};
        GameShader made{.type = ShaderType::Spatial,
                        .vertex = nullptr,
                        .fragment = nullptr,
                        .clustered = nullptr,
                        .normal = nullptr,
                        .motion = nullptr,
                        .motion_vertex = nullptr,
                        .shadow_vertex = nullptr,
                        .shadow = nullptr,
                        .effect_pipelines = {}};
        const auto textures = static_cast<std::uint32_t>(kMeshTextures);
        Result<SDL_GPUShader*> stage =
            make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, compatibility, textures + 3, 4);
        if (stage) {
            made.fragment = stage.value();
            stage = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code(shader.clustered),
                                    textures + 5, 4, 6);
        }
        if (stage) {
            made.clustered = stage.value();
            stage = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code(shader.normal_roughness),
                                    textures + 3, 4);
        }
        if (stage) {
            made.normal = stage.value();
            stage =
                make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code(shader.motion), textures + 3, 4);
        }
        if (stage) {
            made.motion = stage.value();
        }
        const auto vertex_code = [&](const ShaderStage& vertex) {
            return ShaderCode{.vertex_spirv = spirv_bytes(vertex.spirv),
                              .fragment_spirv = {},
                              .vertex_msl = vertex.msl,
                              .fragment_msl = {},
                              .hlsl = vertex.hlsl};
        };
        if (stage && shader.vertex_used) {
            const ShaderCode moved{.vertex_spirv = spirv_bytes(shader.spirv_vertex),
                                   .fragment_spirv = {},
                                   .vertex_msl = shader.msl_vertex,
                                   .fragment_msl = {},
                                   .hlsl = shader.hlsl_vertex};
            stage = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, moved, kSpatialShaderTextures, 3);
            if (stage) {
                made.vertex = stage.value();
                stage =
                    make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, vertex_code(shader.motion_vertex),
                                    kSpatialShaderTextures, 3);
            }
            if (stage) {
                made.motion_vertex = stage.value();
            }
        }
        if (stage && shader.shadows_used()) {
            stage = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, vertex_code(shader.shadow_vertex),
                                    kSpatialShaderTextures, 3);
            if (stage) {
                made.shadow_vertex = stage.value();
                stage = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code(shader.shadow),
                                        kSpatialShaderTextures, 2);
            }
            if (stage) {
                made.shadow = stage.value();
            }
        }
        if (!stage) {
            release_game_shader(made);
            return stage.error();
        }
        const auto id = static_cast<ShaderId>(next_shader_++);
        game_shaders_[id] = made;
        return id;
    }

    void release_game_shader(const GameShader& game) {
        for (SDL_GPUShader* shader :
             {game.vertex, game.fragment, game.clustered, game.normal, game.motion,
              game.motion_vertex, game.shadow_vertex, game.shadow}) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        if (game.compute_pipeline != nullptr) {
            SDL_ReleaseGPUComputePipeline(device_, game.compute_pipeline);
        }
    }

    [[nodiscard]] Result<void> check_spatial_shader(ShaderId shader) const {
        if (shader == ShaderId::None) {
            return {};
        }
        const auto found = game_shaders_.find(shader);
        if (found == game_shaders_.end() || found->second.retired ||
            found->second.type != ShaderType::Spatial) {
            return detail::not_spatial_shader(shader);
        }
        return {};
    }

    struct ParticleSystem {
        SDL_GPUBuffer* buffer = nullptr;
        std::uint32_t amount = 0;
        std::uint32_t trail = 1;
        SDL_GPUBuffer* emissions = nullptr;
    };

    struct ParticleSystem3D {
        SDL_GPUBuffer* buffer = nullptr;
        SDL_GPUBuffer* keys = nullptr;
        SDL_GPUBuffer* snapshot = nullptr;
        std::uint32_t amount = 0;
    };

    struct ParticleJob {
        ComputeKind kind = ComputeKind::Process;
        SDL_GPUBuffer* particles = nullptr;
        std::uint32_t amount = 0;
        std::uint32_t trail = 1;
        bool reset = false;
        std::uint32_t material = 0;
        std::uint32_t steps = 0;
        std::uint32_t history = 0;
        std::uint32_t step_count = 0;
        SDL_GPUBuffer* source = nullptr;
        SDL_GPUBuffer* target = nullptr;
        std::uint32_t chain = 0;
        EmitUniforms emit{};
        DrawUniforms look{};
        SortUniforms3D sort{};
        MeshUniforms3D mesh{};
        StagesUniforms3D stages{};
        std::uint32_t vertex_bytes = 0;
    };

    static std::size_t shader_index(ShaderKind kind, SDL_GPUShaderStage stage) {
        return (static_cast<std::size_t>(kind) * 2) + (stage == SDL_GPU_SHADERSTAGE_VERTEX ? 0 : 1);
    }

    SDL_GPUSampler* make_sampler(const SamplerKey& key) const {
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter =
            key.filter == Filter::Linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        info.mag_filter = info.min_filter;
        info.mipmap_mode = (key.mipmaps && key.filter == Filter::Linear)
                               ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR
                               : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        info.address_mode_u = key.repeat ? SDL_GPU_SAMPLERADDRESSMODE_REPEAT
                                         : SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.address_mode_v = info.address_mode_u;
        info.address_mode_w = info.address_mode_u;
        info.min_lod = 0.0F;
        info.max_lod = key.mipmaps ? 1000.0F : 0.0F;
        info.enable_anisotropy = key.max_anisotropy > 1;
        info.max_anisotropy = static_cast<float>(key.max_anisotropy);
        return SDL_CreateGPUSampler(device_, &info);
    }

    SDL_GPUSampler* sampler_for(SamplerKey key) const {
        const SamplerKey normalized = normalize_sampler_key(key);
        if (const auto it = samplers_.find(normalized); it != samplers_.end()) {
            return it->second;
        }
        SDL_GPUSampler* sampler = make_sampler(normalized);
        if (sampler == nullptr) {
            return samplers_.at({.filter = normalized.filter, .repeat = normalized.repeat});
        }
        samplers_.emplace(normalized, sampler);
        return sampler;
    }

    [[nodiscard]] bool usable(TextureId id) const {
        const auto it = textures_.find(id);
        return it != textures_.end() && it->second.desc.cubes == 0;
    }

    SDL_GPUTextureSamplerBinding binding(TextureId texture, bool repeat) const {
        if (texture == TextureId::None) {
            return {.texture = white_,
                    .sampler = sampler_for({.filter = Filter::Linear, .repeat = repeat})};
        }
        const Texture& found = textures_.at(texture);
        return {.texture = found.gpu,
                .sampler = sampler_for({.filter = found.desc.filter,
                                        .mipmaps = effective_mip_levels(found.desc) > 1,
                                        .repeat = repeat,
                                        .max_anisotropy = found.desc.max_anisotropy})};
    }

    static void push_program(SDL_GPUCommandBuffer* commands, const Batch& batch) {
        const ProgramUniforms uniforms = program_uniforms(batch.material, batch.texel);
        SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                       static_cast<std::uint32_t>(sizeof(uniforms)));
    }

    static SDL_GPUTextureRegion whole(SDL_GPUTexture* texture, const TextureDesc& desc) {
        SDL_GPUTextureRegion region{};
        region.texture = texture;
        region.w = desc.width;
        region.h = desc.height;
        region.d = 1;
        return region;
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
                    .samplers = {},
                    .texel = {1.0F, 1.0F, 0.0F, 0.0F},
                    .first = first,
                    .count = 0};
        batch.samplers.at(0) = binding(texture, false);
        for (std::size_t slot = 1; slot < kMaterialTextureSlots; ++slot) {
            const MaterialTexture& bound = material.textures.at(slot - 1);
            batch.samplers.at(slot) = binding(bound.texture, bound.repeat);
        }
        batch.samplers.at(kMaterialTextureSlots) = binding(material.shading.normal_map, false);
        batch.samplers.at(kMaterialTextureSlots + 1) =
            binding(material.shading.specular_map, false);
        batch.samplers.at(kMaterialTextureSlots + 2) = binding(frame_.lighting.atlas, false);
        batch.samplers.at(kMaterialTextureSlots + 3) = binding(frame_.lighting.shadow_map, false);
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

    Result<SDL_GPUComputePipeline*> compute_pipeline(ComputeKind kind) {
        SDL_GPUComputePipeline*& slot = compute_pipelines_.at(static_cast<std::size_t>(kind));
        if (slot != nullptr) {
            return slot;
        }
        SDL_GPUComputePipelineCreateInfo info{};
        info.entrypoint = "cs_main";
        info.num_uniform_buffers = 1;
        info.threadcount_x = kParticleThreads;
        info.threadcount_y = 1;
        info.threadcount_z = 1;
        std::span<const unsigned char> spirv;
        std::span<const char* const> pieces;
        std::string_view hlsl;
        switch (kind) {
        case ComputeKind::Process:
            info.num_readonly_storage_buffers = 2;
            info.num_readwrite_storage_buffers = 2;
            spirv = shaders::kParticlesProcessComputeSpirv;
            pieces = shaders::kParticlesProcessComputeMsl;
            hlsl = shaders::kParticlesProcessHlsl;
            break;
        case ComputeKind::Draw:
            info.num_readonly_storage_buffers = 1;
            info.num_readwrite_storage_buffers = 1;
            spirv = shaders::kParticlesDrawComputeSpirv;
            pieces = shaders::kParticlesDrawComputeMsl;
            hlsl = shaders::kParticlesDrawHlsl;
            break;
        case ComputeKind::Emit:
            info.num_readwrite_storage_buffers = 2;
            info.threadcount_x = kEmitThreads;
            spirv = shaders::kParticlesEmitComputeSpirv;
            pieces = shaders::kParticlesEmitComputeMsl;
            hlsl = shaders::kParticlesEmitHlsl;
            break;
        case ComputeKind::Process3D:
            info.num_readonly_storage_buffers = 1;
            info.num_readwrite_storage_buffers = 1;
            spirv = shaders::kParticlesProcess3DComputeSpirv;
            pieces = shaders::kParticlesProcess3DComputeMsl;
            hlsl = shaders::kParticlesProcess3DHlsl;
            break;
        case ComputeKind::Sort3D:
            info.num_readonly_storage_buffers = 1;
            info.num_readwrite_storage_buffers = 1;
            spirv = shaders::kParticlesSort3DComputeSpirv;
            pieces = shaders::kParticlesSort3DComputeMsl;
            hlsl = shaders::kParticlesSort3DHlsl;
            break;
        case ComputeKind::Mesh3D:
            info.num_readonly_storage_buffers = 3;
            info.num_readwrite_storage_buffers = 1;
            spirv = shaders::kParticlesMesh3DComputeSpirv;
            pieces = shaders::kParticlesMesh3DComputeMsl;
            hlsl = shaders::kParticlesMesh3DHlsl;
            break;
        case ComputeKind::Stages3D:
            info.num_readwrite_storage_buffers = 3;
            spirv = shaders::kParticlesStages3DComputeSpirv;
            pieces = shaders::kParticlesStages3DComputeMsl;
            hlsl = shaders::kParticlesStages3DHlsl;
            break;
        }
        auto made = create_compute_pipeline(info, spirv, pieces, hlsl, "particle");
        if (!made) {
            return made.error();
        }
        slot = made.value();
        return slot;
    }

    Result<SDL_GPUComputePipeline*>
    create_compute_pipeline(SDL_GPUComputePipelineCreateInfo info,
                            std::span<const unsigned char> spirv,
                            std::span<const char* const> pieces, std::string_view hlsl,
                            std::string_view what, std::span<const unsigned char> dxil = {}) {
        const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device_);
        std::vector<std::uint8_t> compiled;
        std::string msl;
        if ((formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0) {
            info.format = SDL_GPU_SHADERFORMAT_SPIRV;
            info.code = spirv.data();
            info.code_size = spirv.size();
        } else if ((formats & SDL_GPU_SHADERFORMAT_MSL) != 0) {
            msl = joined(pieces);
            info.format = SDL_GPU_SHADERFORMAT_MSL;
            info.code = reinterpret_cast<const std::uint8_t*>(msl.data());
            info.code_size = msl.size();
        } else if (!dxil.empty() && (formats & SDL_GPU_SHADERFORMAT_DXIL) != 0) {
            info.format = SDL_GPU_SHADERFORMAT_DXIL;
            info.code = dxil.data();
            info.code_size = dxil.size();
        } else if ((formats & SDL_GPU_SHADERFORMAT_DXBC) != 0) {
            const char* entry = info.entrypoint != nullptr ? info.entrypoint : "cs_main";
            auto bytecode = compile_hlsl(hlsl, entry, "cs_5_1");
            if (!bytecode) {
                return bytecode.error();
            }
            compiled = std::move(bytecode).value();
            info.format = SDL_GPU_SHADERFORMAT_DXBC;
            info.code = compiled.data();
            info.code_size = compiled.size();
        } else {
            return make_error(ErrorCode::PlatformFailure,
                              "the GPU backend takes no shader format SlashEngine ships");
        }
        SDL_GPUComputePipeline* pipeline = SDL_CreateGPUComputePipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error("creating the " + std::string(what) + " pipeline failed");
        }
        return pipeline;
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

    Result<void> download(SDL_GPUBuffer* buffer, std::span<std::byte> out, std::string_view what) {
        const auto size = static_cast<std::uint32_t>(out.size());
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, size);
        if (transfer.get() == nullptr) {
            return sdl_error("making room to read " + std::string(what) + " failed");
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("reading " + std::string(what) + " failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUBufferRegion source{.buffer = buffer, .offset = 0, .size = size};
        const SDL_GPUTransferBufferLocation destination{.transfer_buffer = transfer.get(),
                                                        .offset = 0};
        SDL_DownloadFromGPUBuffer(copy, &source, &destination);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
        if (fence == nullptr) {
            return sdl_error("reading " + std::string(what) + " failed");
        }
        const bool finished = SDL_WaitForGPUFences(device_, true, &fence, 1);
        SDL_ReleaseGPUFence(device_, fence);
        if (!finished) {
            return sdl_error("waiting for the GPU failed");
        }
        const void* mapped = SDL_MapGPUTransferBuffer(device_, transfer.get(), false);
        if (mapped == nullptr) {
            return sdl_error("reading " + std::string(what) + " failed");
        }
        std::memcpy(out.data(), mapped, size);
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        return {};
    }

    Result<PreparedMeshWrite> prepare_mesh_write(const Mesh& found, bool copy_pass) {
        PreparedMeshWrite write;
        write.bytes = static_cast<std::uint32_t>(found.vertex_count * sizeof(Vertex3D));
        write.copy_pass = copy_pass;
        bool target_storage = false;
        if (!found.moved) {
            write.swaps_previous = true;
            if (found.previous == nullptr) {
                write.created_previous_storage = !copy_pass;
                write.created_previous = make_mesh_vertices(write.bytes, !copy_pass);
                if (write.created_previous == nullptr) {
                    return sdl_error("making room for a mesh's vertices failed");
                }
                write.target = write.created_previous;
                target_storage = write.created_previous_storage;
            } else {
                write.target = found.previous;
                target_storage = found.previous_storage;
            }
        } else {
            write.swaps_spare = true;
            if (found.spare == nullptr) {
                write.created_spare_storage = !copy_pass;
                write.created_spare = make_mesh_vertices(write.bytes, !copy_pass);
                if (write.created_spare == nullptr) {
                    return sdl_error("making room for a mesh's vertices failed");
                }
                write.target = write.created_spare;
                target_storage = write.created_spare_storage;
            } else {
                write.target = found.spare;
                target_storage = found.spare_storage;
            }
        }
        if (!copy_pass && !target_storage) {
            write.replaced_target = make_mesh_vertices(write.bytes, true);
            if (write.replaced_target == nullptr) {
                release_prepared_write(write);
                return sdl_error("making room for a mesh's vertices failed");
            }
            write.target = write.replaced_target;
        }
        return write;
    }

    void release_prepared_write(PreparedMeshWrite& write) {
        if (write.created_previous != nullptr) {
            SDL_ReleaseGPUBuffer(device_, write.created_previous);
            write.created_previous = nullptr;
        }
        if (write.created_spare != nullptr) {
            SDL_ReleaseGPUBuffer(device_, write.created_spare);
            write.created_spare = nullptr;
        }
        if (write.replaced_target != nullptr) {
            SDL_ReleaseGPUBuffer(device_, write.replaced_target);
            write.replaced_target = nullptr;
        }
    }

    void commit_mesh_write(Mesh& found, const PreparedMeshWrite& write) {
        if (write.swaps_previous) {
            if (write.created_previous != nullptr) {
                found.previous = write.created_previous;
                found.previous_storage = write.created_previous_storage;
            }
            std::swap(found.vertices, found.previous);
            std::swap(found.storage, found.previous_storage);
            found.moved = true;
        } else if (write.swaps_spare) {
            if (write.created_spare != nullptr) {
                found.spare = write.created_spare;
                found.spare_storage = write.created_spare_storage;
            }
            std::swap(found.vertices, found.spare);
            std::swap(found.storage, found.spare_storage);
        }
        if (write.replaced_target != nullptr) {
            SDL_ReleaseGPUBuffer(device_, found.vertices);
            found.vertices = write.replaced_target;
            found.storage = true;
        }
        found.version = ++mesh_versions_;
    }

    SDL_GPUBuffer* make_mesh_vertices(std::uint32_t bytes, bool storage_write) {
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
        if (storage_write) {
            info.usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        }
        info.size = bytes;
        return SDL_CreateGPUBuffer(device_, &info);
    }

    static Error unknown_particles_3d() {
        return make_error(ErrorCode::NotFound, "no such 3D particle system");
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

    Result<void> make_unbound_emissions() {
        for (SDL_GPUBuffer** unbound : {&no_source_, &no_target_}) {
            if (*unbound != nullptr) {
                continue;
            }
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
            if (unbound == &no_target_) {
                info.usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
            }
            info.size = static_cast<std::uint32_t>(sizeof(Word));
            *unbound = SDL_CreateGPUBuffer(device_, &info);
            if (*unbound == nullptr) {
                return sdl_error("creating the particle buffers failed");
            }
        }
        return {};
    }

    Result<void> queue_particle_job(const ParticleJob& job) {
        particle_jobs_.push_back(job);
        return in_frame_ ? Result<void>{} : flush_particle_jobs();
    }

    Result<void> flush_particle_jobs(std::optional<bool> forced_copy_pass = std::nullopt) {
        if (particle_jobs_.empty()) {
            return {};
        }
        const bool copy_pass = forced_copy_pass.value_or(uses_vertex_copy_pass());
        if (copy_pass) {
            std::uint32_t max_bytes = 0;
            for (const ParticleJob& job : particle_jobs_) {
                if (job.kind == ComputeKind::Mesh3D) {
                    max_bytes = std::max(max_bytes, job.vertex_bytes);
                }
            }
            if (auto stage = reserve_vertex_stage(max_bytes); !stage) {
                clear_particle_jobs();
                return stage;
            }
        }
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            clear_particle_jobs();
            return sdl_error("running particles failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        Result<void> uploaded = upload_particle_words(copy);
        SDL_EndGPUCopyPass(copy);
        if (uploaded) {
            dispatch_particle_jobs(commands, 0, false, copy_pass);
        }
        clear_particle_jobs();
        const bool submitted = SDL_SubmitGPUCommandBuffer(commands);
        release_pending_buffers();
        if (!uploaded) {
            return uploaded;
        }
        if (!submitted) {
            return sdl_error("running particles failed");
        }
        return {};
    }

    Result<void> upload_particle_words(SDL_GPUCopyPass* copy) {
        if (particle_jobs_.empty()) {
            return {};
        }
        if (particle_words_.empty()) {
            particle_words_.push_back({});
        }
        const auto size = static_cast<std::uint32_t>(particle_words_.size() * sizeof(Word));
        if (size > particle_capacity_) {
            const std::uint32_t capacity =
                std::max({size, particle_capacity_ * 2, kMinVertexBytes});
            if (particle_data_ != nullptr) {
                SDL_ReleaseGPUBuffer(device_, particle_data_);
                SDL_ReleaseGPUTransferBuffer(device_, particle_transfer_);
                particle_data_ = nullptr;
                particle_transfer_ = nullptr;
                particle_capacity_ = 0;
            }
            SDL_GPUBufferCreateInfo buffer{};
            buffer.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
            buffer.size = capacity;
            particle_data_ = SDL_CreateGPUBuffer(device_, &buffer);
            SDL_GPUTransferBufferCreateInfo transfer{};
            transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            transfer.size = capacity;
            particle_transfer_ = SDL_CreateGPUTransferBuffer(device_, &transfer);
            if (particle_data_ == nullptr || particle_transfer_ == nullptr) {
                return sdl_error("making room for the particles' steps failed");
            }
            particle_capacity_ = capacity;
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, particle_transfer_, true);
        if (mapped == nullptr) {
            return sdl_error("uploading the particles' steps failed");
        }
        std::memcpy(mapped, particle_words_.data(), size);
        SDL_UnmapGPUTransferBuffer(device_, particle_transfer_);
        const SDL_GPUTransferBufferLocation source{.transfer_buffer = particle_transfer_,
                                                   .offset = 0};
        const SDL_GPUBufferRegion destination{.buffer = particle_data_, .offset = 0, .size = size};
        SDL_UploadToGPUBuffer(copy, &source, &destination, true);
        return {};
    }

    void dispatch_particle_jobs(SDL_GPUCommandBuffer* commands, std::uint32_t base,
                                bool cycle_vertices,
                                std::optional<bool> forced_copy_pass = std::nullopt) {
        const bool copy_pass = forced_copy_pass.value_or(uses_vertex_copy_pass());
        bool first_vertex_stage = true;
        for (const ParticleJob& job : particle_jobs_) {
            std::uint32_t groups = (job.amount + kParticleThreads - 1) / kParticleThreads;
            std::array<SDL_GPUStorageBufferReadWriteBinding, 2> outputs{};
            std::uint32_t output_count = 1;
            switch (job.kind) {
            case ComputeKind::Draw:
                outputs[0].buffer = vertex_buffer_;
                outputs[0].cycle = cycle_vertices;
                cycle_vertices = false;
                break;
            case ComputeKind::Process:
                outputs[0].buffer = job.particles;
                outputs[1].buffer = job.target != nullptr ? job.target : no_target_;
                output_count = 2;
                break;
            case ComputeKind::Emit:
                outputs[0].buffer = job.target;
                outputs[1].buffer = job.particles;
                output_count = 2;
                groups = 1;
                break;
            case ComputeKind::Process3D:
                outputs[0].buffer = job.particles;
                break;
            case ComputeKind::Sort3D:
                outputs[0].buffer = job.target;
                groups = (job.sort.size + kParticleThreads - 1) / kParticleThreads;
                break;
            case ComputeKind::Mesh3D:
                outputs[0].buffer = copy_pass ? vertex_stage_ : job.target;
                outputs[0].cycle = copy_pass ? first_vertex_stage : true;
                first_vertex_stage = false;
                break;
            case ComputeKind::Stages3D:
                dispatch_stages_3d(commands, job);
                continue;
            }
            if (job.kind == ComputeKind::Process3D || job.kind == ComputeKind::Sort3D ||
                job.kind == ComputeKind::Mesh3D) {
                dispatch_3d(commands, job, outputs[0], groups);
                if (copy_pass && job.kind == ComputeKind::Mesh3D && job.vertex_bytes > 0U) {
                    SDL_GPUCopyPass* stage_copy = SDL_BeginGPUCopyPass(commands);
                    const SDL_GPUBufferLocation src{.buffer = vertex_stage_, .offset = 0};
                    const SDL_GPUBufferLocation dst{.buffer = job.target, .offset = 0};
                    SDL_CopyGPUBufferToBuffer(stage_copy, &src, &dst, job.vertex_bytes, true);
                    SDL_EndGPUCopyPass(stage_copy);
                }
                continue;
            }
            SDL_GPUComputePass* pass =
                SDL_BeginGPUComputePass(commands, nullptr, 0, outputs.data(), output_count);
            SDL_BindGPUComputePipeline(pass,
                                       compute_pipelines_.at(static_cast<std::size_t>(job.kind)));
            if (job.kind == ComputeKind::Draw) {
                SDL_BindGPUComputeStorageBuffers(pass, 0, &job.particles, 1);
                DrawUniforms uniforms = job.look;
                uniforms.counts[3] += base;
                SDL_PushGPUComputeUniformData(commands, 0, &uniforms,
                                              static_cast<std::uint32_t>(sizeof(uniforms)));
            } else if (job.kind == ComputeKind::Process) {
                const std::array<SDL_GPUBuffer*, 2> inputs{
                    particle_data_, job.source != nullptr ? job.source : no_source_};
                SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), 2);
                const ProcessUniforms uniforms{.amount = job.amount,
                                               .material = job.material,
                                               .steps = job.steps,
                                               .step_count = job.step_count,
                                               .reset = job.reset ? 1U : 0U,
                                               .chain = job.chain,
                                               .trail = job.trail,
                                               .history = job.history,
                                               .phase_step = particle_phase_step(job.amount)};
                SDL_PushGPUComputeUniformData(commands, 0, &uniforms,
                                              static_cast<std::uint32_t>(sizeof(uniforms)));
            } else {
                SDL_PushGPUComputeUniformData(commands, 0, &job.emit,
                                              static_cast<std::uint32_t>(sizeof(job.emit)));
            }
            SDL_DispatchGPUCompute(pass, groups, 1, 1);
            SDL_EndGPUComputePass(pass);
        }
    }

    void dispatch_3d(SDL_GPUCommandBuffer* commands, const ParticleJob& job,
                     const SDL_GPUStorageBufferReadWriteBinding& output, std::uint32_t groups) {
        SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(commands, nullptr, 0, &output, 1);
        SDL_BindGPUComputePipeline(pass, compute_pipelines_.at(static_cast<std::size_t>(job.kind)));
        std::array<std::uint32_t, 2> grid{groups, 1};
        if (job.kind == ComputeKind::Process3D) {
            SDL_BindGPUComputeStorageBuffers(pass, 0, &particle_data_, 1);
            const ProcessUniforms3D uniforms{.amount = job.amount,
                                             .material = job.material,
                                             .steps = job.steps,
                                             .step_count = job.step_count,
                                             .reset = job.reset ? 1U : 0U,
                                             .phase_step = particle_phase_step(job.amount)};
            SDL_PushGPUComputeUniformData(commands, 0, &uniforms,
                                          static_cast<std::uint32_t>(sizeof(uniforms)));
        } else if (job.kind == ComputeKind::Sort3D) {
            SDL_BindGPUComputeStorageBuffers(pass, 0, &job.particles, 1);
            SDL_PushGPUComputeUniformData(commands, 0, &job.sort,
                                          static_cast<std::uint32_t>(sizeof(job.sort)));
        } else {
            const std::array<SDL_GPUBuffer*, 3> inputs{particle_data_, job.particles, job.source};
            SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), 3);
            SDL_PushGPUComputeUniformData(commands, 0, &job.mesh,
                                          static_cast<std::uint32_t>(sizeof(job.mesh)));
            grid = mesh_groups(job.mesh.counts[0] * job.mesh.counts[1]);
        }
        SDL_DispatchGPUCompute(pass, grid[0], grid[1], 1);
        SDL_EndGPUComputePass(pass);
    }

    Result<void> stage_buffers(ParticleSystem3D& system) {
        const std::array<std::pair<SDL_GPUBuffer**, std::uint32_t>, 2> wanted{
            std::pair{&system.keys, sort_size(system.amount) * 2U *
                                        static_cast<std::uint32_t>(sizeof(std::uint32_t))},
            std::pair{&system.snapshot,
                      system.amount * 8U * static_cast<std::uint32_t>(sizeof(float))}};
        for (const auto& [buffer, size] : wanted) {
            if (*buffer != nullptr) {
                continue;
            }
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                         SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
            info.size = size;
            *buffer = SDL_CreateGPUBuffer(device_, &info);
            if (*buffer == nullptr) {
                return sdl_error("making room for " + std::to_string(system.amount) +
                                 " particles' stages failed");
            }
        }
        return {};
    }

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

    void dispatch_stages_3d(SDL_GPUCommandBuffer* commands, const ParticleJob& job) {
        std::array<SDL_GPUStorageBufferReadWriteBinding, 3> outputs{};
        outputs[0].buffer = job.particles;
        outputs[1].buffer = job.source;
        outputs[2].buffer = job.target;
        SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(commands, nullptr, 0, outputs.data(), 3);
        SDL_BindGPUComputePipeline(pass, compute_pipelines_.at(static_cast<std::size_t>(job.kind)));
        SDL_PushGPUComputeUniformData(commands, 0, &job.stages,
                                      static_cast<std::uint32_t>(sizeof(job.stages)));
        const std::uint32_t threads = job.stages.stage == 0 ? job.stages.size : job.amount;
        SDL_DispatchGPUCompute(pass, (threads + kParticleThreads - 1) / kParticleThreads, 1, 1);
        SDL_EndGPUComputePass(pass);
    }

    void clear_particle_jobs() {
        particle_jobs_.clear();
        particle_words_.clear();
        last_material_.reset();
        last_material_3d_.reset();
    }

    void release_pending_buffers() {
        for (SDL_GPUBuffer* buffer : pending_buffers_) {
            SDL_ReleaseGPUBuffer(device_, buffer);
        }
        pending_buffers_.clear();
    }

    void release_mesh(const Mesh& mesh) {
        for (SDL_GPUBuffer* buffer : {mesh.vertices, mesh.indices, mesh.previous, mesh.spare}) {
            if (buffer != nullptr) {
                SDL_ReleaseGPUBuffer(device_, buffer);
            }
        }
    }

    static SDL_GPUTextureFormat select_depth_format(SDL_GPUDevice* device) {
        return SDL_GPUTextureSupportsFormat(
                   device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                   SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)
                   ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT
                   : SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    }

    Result<void> make_mesh_shaders() {
        if (mesh_shaders_[0] != nullptr) {
            return {};
        }
        const std::string fragment_msl = joined(shaders::kMeshFragmentMsl);
        const std::string hlsl = joined(shaders::kMeshHlsl);
        const ShaderCode code{.vertex_spirv = {},
                              .fragment_spirv = shaders::kMeshFragmentSpirv,
                              .vertex_msl = {},
                              .fragment_msl = fragment_msl,
                              .hlsl = hlsl};
        auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code,
                                        static_cast<std::uint32_t>(kMeshTextures) + 3, 3);
        if (!fragment) {
            return fragment.error();
        }
        auto vertex = make_instanced_vertex(shaders::kMeshInstancedVertexSpirv,
                                            joined(shaders::kMeshInstancedVertexMsl),
                                            joined(shaders::kMeshInstancedHlsl));
        if (!vertex) {
            SDL_ReleaseGPUShader(device_, fragment.value());
            return vertex.error();
        }
        mesh_shaders_ = {vertex.value(), fragment.value()};
        return {};
    }

    Result<SDL_GPUShader*> make_instanced_vertex(std::span<const unsigned char> spirv,
                                                 const std::string& msl, const std::string& hlsl) {
        const ShaderCode code{.vertex_spirv = spirv,
                              .fragment_spirv = {},
                              .vertex_msl = msl,
                              .fragment_msl = {},
                              .hlsl = hlsl};
        return make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 2, 2);
    }

    [[nodiscard]] bool game_vertex(const Material3D& material) const {
        return material.shader != ShaderId::None &&
               game_shaders_.at(material.shader).vertex != nullptr;
    }

    Result<void> make_clustered_shader() {
        if (clustered_shader_ != nullptr) {
            return {};
        }
        const std::string fragment_msl = joined(shaders::kMeshClusteredFragmentMsl);
        const std::string hlsl = joined(shaders::kMeshClusteredHlsl);
        const ShaderCode code{.vertex_spirv = {},
                              .fragment_spirv = shaders::kMeshClusteredFragmentSpirv,
                              .vertex_msl = {},
                              .fragment_msl = fragment_msl,
                              .hlsl = hlsl};
        auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code,
                                        static_cast<std::uint32_t>(kMeshTextures) + 5, 3, 6);
        if (!fragment) {
            return fragment.error();
        }
        clustered_shader_ = fragment.value();
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        info.size = static_cast<std::uint32_t>(sizeof(Float4));
        no_fog_ = SDL_CreateGPUBuffer(device_, &info);
        if (no_fog_ == nullptr) {
            return sdl_error("creating the volumetric fog's buffers failed");
        }
        return {};
    }

    static std::array<SDL_GPUVertexAttribute, 6> mesh_attributes() {
        return {{
            {.location = 0,
             .buffer_slot = 0,
             .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
             .offset = offsetof(Vertex3D, position)},
            {.location = 1,
             .buffer_slot = 0,
             .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
             .offset = offsetof(Vertex3D, normal)},
            {.location = 2,
             .buffer_slot = 0,
             .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
             .offset = offsetof(Vertex3D, tangent)},
            {.location = 3,
             .buffer_slot = 0,
             .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
             .offset = offsetof(Vertex3D, uv)},
            {.location = 4,
             .buffer_slot = 0,
             .format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
             .offset = offsetof(Vertex3D, rgba)},
            {.location = 5,
             .buffer_slot = 0,
             .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
             .offset = offsetof(Vertex3D, uv2)},
        }};
    }

    static SDL_GPUCullMode gpu_cull(CullMode cull) {
        switch (cull) {
        case CullMode::Back:
            return SDL_GPU_CULLMODE_BACK;
        case CullMode::Front:
            return SDL_GPU_CULLMODE_FRONT;
        case CullMode::Disabled:
            break;
        }
        return SDL_GPU_CULLMODE_NONE;
    }

    static SDL_GPUCompareOp gpu_depth_compare(DepthCompare compare) {
        switch (compare) {
        case DepthCompare::Never:
            return SDL_GPU_COMPAREOP_NEVER;
        case DepthCompare::Less:
            return SDL_GPU_COMPAREOP_LESS;
        case DepthCompare::LessEqual:
            return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        case DepthCompare::Equal:
            return SDL_GPU_COMPAREOP_EQUAL;
        case DepthCompare::GreaterEqual:
            return SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
        case DepthCompare::Greater:
            return SDL_GPU_COMPAREOP_GREATER;
        case DepthCompare::NotEqual:
            return SDL_GPU_COMPAREOP_NOT_EQUAL;
        case DepthCompare::Always:
            return SDL_GPU_COMPAREOP_ALWAYS;
        }
        return SDL_GPU_COMPAREOP_GREATER;
    }

    Result<SDL_GPUGraphicsPipeline*>
    mesh_pipeline_for(SDL_GPUTextureFormat format, const Material3D& material, bool clustered,
                      bool depth_test = true, std::optional<bool> depth_write = std::nullopt,
                      DepthCompare depth_compare = DepthCompare::Less, bool has_depth = true) {
        const bool blended = material.transparency == Transparency::Alpha;
        const BlendMode blend = blended ? material.blend : BlendMode::Mix;
        const bool write_depth = has_depth && (depth_write.has_value() ? *depth_write : !blended);
        const bool test_depth = has_depth && depth_test;
        const DepthCompare effective_compare =
            test_depth ? detail::reverse_z_depth_compare(depth_compare) : DepthCompare::Always;
        const MeshPipelineKey key{.format = format,
                                  .cull = material.cull,
                                  .blended = blended,
                                  .blend = blend,
                                  .clustered = clustered,
                                  .game = material.shader,
                                  .pass = MeshPass::Color,
                                  .depth_test = test_depth,
                                  .depth_write = write_depth,
                                  .depth_compare = effective_compare,
                                  .has_depth = has_depth};
        if (const auto it = mesh_pipelines_.find(key); it != mesh_pipelines_.end()) {
            return it->second;
        }
        if (auto made = make_mesh_shaders(); !made) {
            return made.error();
        }
        if (clustered) {
            if (auto made = make_clustered_shader(); !made) {
                return made.error();
            }
        }
        SDL_GPUVertexBufferDescription buffer{};
        buffer.slot = 0;
        buffer.pitch = sizeof(Vertex3D);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        const std::array<SDL_GPUVertexAttribute, 6> attributes = mesh_attributes();
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        if (blended) {
            color.blend_state = blend_state(blend);
        }
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = mesh_shaders_[0];
        info.fragment_shader = clustered ? clustered_shader_ : mesh_shaders_[1];
        if (material.shader != ShaderId::None) {
            const GameShader& game = game_shaders_.at(material.shader);
            info.vertex_shader = game.vertex != nullptr ? game.vertex : mesh_shaders_[0];
            info.fragment_shader = clustered ? game.clustered : game.fragment;
        }
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attributes.data();
        info.vertex_input_state.num_vertex_attributes =
            static_cast<std::uint32_t>(attributes.size());
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = gpu_cull(material.cull);
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        if (has_depth) {
            info.depth_stencil_state.enable_depth_test = test_depth || write_depth;
            info.depth_stencil_state.enable_depth_write = write_depth;
            info.depth_stencil_state.compare_op = gpu_depth_compare(effective_compare);
            info.target_info.has_depth_stencil_target = true;
            info.target_info.depth_stencil_format = depth_format_;
        } else {
            info.depth_stencil_state.enable_depth_test = false;
            info.depth_stencil_state.enable_depth_write = false;
            info.target_info.has_depth_stencil_target = false;
            info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        }
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr && graph_probe->reject(GpuGraphProbe::Failure::MeshPipeline)) {
            return make_error(ErrorCode::PlatformFailure, "rejected mesh pipeline");
        }
#endif
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error("creating the 3D pipeline failed");
        }
        mesh_pipelines_.emplace(key, pipeline);
        note_pipeline({.pass = "mesh",
                       .target = std::string(format_key(format)),
                       .shader = shader_key(material.shader),
                       .cull = material.cull,
                       .blend = blend,
                       .blended = blended,
                       .clustered = clustered});
        return pipeline;
    }

    Result<SDL_GPUGraphicsPipeline*> normal_pipeline_for(CullMode cull, ShaderId game) {
        SDL_GPUGraphicsPipeline* made = game == ShaderId::None
                                            ? normal_pipelines_.at(static_cast<std::size_t>(cull))
                                            : game_prepass(game, cull, MeshPass::Normal);
        if (made != nullptr) {
            return made;
        }
        if (auto ready = make_mesh_shaders(); !ready) {
            return ready.error();
        }
        if (normal_shader_ == nullptr) {
            const std::string fragment_msl = joined(shaders::kMeshNormalFragmentMsl);
            const std::string hlsl = joined(shaders::kMeshNormalHlsl);
            const ShaderCode code{.vertex_spirv = {},
                                  .fragment_spirv = shaders::kMeshNormalFragmentSpirv,
                                  .vertex_msl = {},
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code,
                                            static_cast<std::uint32_t>(kMeshTextures) + 3, 3);
            if (!fragment) {
                return fragment.error();
            }
            normal_shader_ = fragment.value();
        }
        SDL_GPUVertexBufferDescription buffer{};
        buffer.slot = 0;
        buffer.pitch = sizeof(Vertex3D);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        const std::array<SDL_GPUVertexAttribute, 6> attributes = mesh_attributes();
        SDL_GPUColorTargetDescription color{};
        color.format = kNormalFormat;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = mesh_shaders_[0];
        info.fragment_shader = normal_shader_;
        if (game != ShaderId::None) {
            const GameShader& shaders = game_shaders_.at(game);
            if (shaders.vertex != nullptr) {
                info.vertex_shader = shaders.vertex;
            }
            info.fragment_shader = shaders.normal;
        }
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attributes.data();
        info.vertex_input_state.num_vertex_attributes =
            static_cast<std::uint32_t>(attributes.size());
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = gpu_cull(cull);
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = depth_format_;
        made = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (made == nullptr) {
            return sdl_error("creating the normal-roughness prepass's pipeline failed");
        }
        keep_prepass(made, cull, game, MeshPass::Normal);
        return made;
    }

    SDL_GPUGraphicsPipeline* game_prepass(ShaderId game, CullMode cull, MeshPass pass) const {
        const MeshPipelineKey key{.cull = cull, .game = game, .pass = pass};
        const auto it = mesh_pipelines_.find(key);
        return it != mesh_pipelines_.end() ? it->second : nullptr;
    }

    void keep_prepass(SDL_GPUGraphicsPipeline* pipeline, CullMode cull, ShaderId game,
                      MeshPass pass) {
        note_pipeline({.pass = pass == MeshPass::Normal ? "normal" : "motion",
                       .shader = shader_key(game),
                       .cull = cull});
        if (game != ShaderId::None) {
            mesh_pipelines_.emplace(MeshPipelineKey{.cull = cull, .game = game, .pass = pass},
                                    pipeline);
        } else if (pass == MeshPass::Normal) {
            normal_pipelines_.at(static_cast<std::size_t>(cull)) = pipeline;
        } else {
            motion_pipelines_.at(static_cast<std::size_t>(cull)) = pipeline;
        }
    }

    Result<SDL_GPUGraphicsPipeline*> motion_pipeline_for(CullMode cull, ShaderId game) {
        SDL_GPUGraphicsPipeline* made = game == ShaderId::None
                                            ? motion_pipelines_.at(static_cast<std::size_t>(cull))
                                            : game_prepass(game, cull, MeshPass::Motion);
        if (made != nullptr) {
            return made;
        }
        if (motion_shaders_[0] == nullptr) {
            const std::string fragment_msl = joined(shaders::kMeshMotionFragmentMsl);
            const std::string hlsl = joined(shaders::kMeshMotionHlsl);
            const ShaderCode code{.vertex_spirv = {},
                                  .fragment_spirv = shaders::kMeshMotionFragmentSpirv,
                                  .vertex_msl = {},
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code,
                                            static_cast<std::uint32_t>(kMeshTextures) + 3, 3);
            if (!fragment) {
                return fragment.error();
            }
            auto vertex = make_instanced_vertex(shaders::kMeshMotionInstancedVertexSpirv,
                                                joined(shaders::kMeshMotionInstancedVertexMsl),
                                                joined(shaders::kMeshMotionInstancedHlsl));
            if (!vertex) {
                SDL_ReleaseGPUShader(device_, fragment.value());
                return vertex.error();
            }
            motion_shaders_ = {vertex.value(), fragment.value()};
        }
        std::array<SDL_GPUVertexBufferDescription, 2> buffers{};
        for (std::uint32_t slot = 0; slot < 2; ++slot) {
            buffers.at(slot).slot = slot;
            buffers.at(slot).pitch = sizeof(Vertex3D);
            buffers.at(slot).input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        }
        const std::array<SDL_GPUVertexAttribute, 6> mesh = mesh_attributes();
        std::array<SDL_GPUVertexAttribute, 7> attributes{};
        std::ranges::copy(mesh, attributes.begin());
        attributes[6] = {.location = 6,
                         .buffer_slot = 1,
                         .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
                         .offset = offsetof(Vertex3D, position)};
        std::array<SDL_GPUColorTargetDescription, 2> colors{};
        colors[0].format = kNormalFormat;
        colors[1].format = kVelocityFormat;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = motion_shaders_[0];
        info.fragment_shader = motion_shaders_[1];
        if (game != ShaderId::None) {
            const GameShader& shaders = game_shaders_.at(game);
            if (shaders.motion_vertex != nullptr) {
                info.vertex_shader = shaders.motion_vertex;
            }
            info.fragment_shader = shaders.motion;
        }
        info.vertex_input_state.vertex_buffer_descriptions = buffers.data();
        info.vertex_input_state.num_vertex_buffers = static_cast<std::uint32_t>(buffers.size());
        info.vertex_input_state.vertex_attributes = attributes.data();
        info.vertex_input_state.num_vertex_attributes =
            static_cast<std::uint32_t>(attributes.size());
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = gpu_cull(cull);
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER;
        info.target_info.color_target_descriptions = colors.data();
        info.target_info.num_color_targets = static_cast<std::uint32_t>(colors.size());
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = depth_format_;
        made = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (made == nullptr) {
            return sdl_error("creating TAA's prepass's pipeline failed");
        }
        keep_prepass(made, cull, game, MeshPass::Motion);
        return made;
    }

    Result<void> prepare_shadows(const Scene3D& scene) {
        if (shadow_plan_) {
            return {};
        }
        if (shadow_format_ == SDL_GPU_TEXTUREFORMAT_INVALID) {
            shadow_format_ = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            if (!SDL_GPUTextureSupportsFormat(device_, shadow_format_, SDL_GPU_TEXTURETYPE_2D,
                                              SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                                                  SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
                shadow_format_ = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
            }
        }
        if (shadow_sampler_ == nullptr) {
            SDL_GPUSamplerCreateInfo info{};
            info.min_filter = SDL_GPU_FILTER_LINEAR;
            info.mag_filter = SDL_GPU_FILTER_LINEAR;
            info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
            info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            info.enable_compare = true;
            info.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
            shadow_sampler_ = SDL_CreateGPUSampler(device_, &info);
            if (shadow_sampler_ == nullptr) {
                return sdl_error("creating the shadow sampler failed");
            }
        }
        if (no_shadows_ == nullptr) {
            auto made = make_shadow_atlas(1);
            if (!made) {
                return made.error();
            }
            no_shadows_ = made.value();
            SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
            if (commands == nullptr) {
                return sdl_error("acquiring a command buffer failed");
            }
            const SDL_GPUDepthStencilTargetInfo depth = shadow_target(no_shadows_);
            SDL_EndGPURenderPass(SDL_BeginGPURenderPass(commands, nullptr, 0, &depth));
            SDL_SubmitGPUCommandBuffer(commands);
        }
        ShadowPlan plan = plan_shadows(scene, kMaxTextureSize);
        const std::array<std::uint32_t, 2> sizes{plan.directional_size, plan.positional_size};
        for (std::size_t i = 0; i < 2; ++i) {
            ShadowAtlasTexture& atlas = shadow_atlases_.at(i);
            if (sizes.at(i) == 0 || atlas.size == sizes.at(i)) {
                continue;
            }
            if (atlas.texture != nullptr) {
                pending_release_.push_back(std::exchange(atlas.texture, nullptr));
                atlas.size = 0;
            }
            auto made = make_shadow_atlas(sizes.at(i));
            if (!made) {
                return made.error();
            }
            atlas = {.texture = made.value(), .size = sizes.at(i)};
        }
        if (!plan.passes.empty()) {
            if (auto made = make_shadow_pipelines(); !made) {
                return made;
            }
        }
        shadow_plan_ = std::move(plan);
        return {};
    }

    Result<SDL_GPUTexture*> make_shadow_atlas(std::uint32_t size) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = shadow_format_;
        info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = size;
        info.height = size;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            return sdl_error("creating a shadow atlas failed");
        }
        return texture;
    }

    static SDL_GPUDepthStencilTargetInfo shadow_target(SDL_GPUTexture* texture) {
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = texture;
        depth.clear_depth = 0.0F;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.store_op = SDL_GPU_STOREOP_STORE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = true;
        return depth;
    }

    Result<void> make_shadow_pipelines() {
        if (std::ranges::all_of(shadow_pipelines_, [](const auto* p) { return p != nullptr; }) &&
            std::ranges::all_of(shadow_instanced_pipelines_,
                                [](const auto* p) { return p != nullptr; })) {
            return {};
        }
        if (shadow_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kShadowVertexSpirv,
                                  .fragment_spirv = shaders::kShadowFragmentSpirv,
                                  .vertex_msl = shaders::kShadowVertexMsl,
                                  .fragment_msl = shaders::kShadowFragmentMsl,
                                  .hlsl = shaders::kShadowHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 2);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 1, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            shadow_shaders_ = {vertex.value(), fragment.value()};
        }
        if (shadow_instanced_vertex_ == nullptr) {
            auto vertex = make_instanced_vertex(shaders::kShadowInstancedVertexSpirv,
                                                shaders::kShadowInstancedVertexMsl,
                                                shaders::kShadowInstancedHlsl);
            if (!vertex) {
                return vertex.error();
            }
            shadow_instanced_vertex_ = vertex.value();
        }
        constexpr std::array kCullModes{CullMode::Back, CullMode::Front, CullMode::Disabled};
        for (std::size_t i = 0; i < shadow_pipelines_.size(); ++i) {
            if (shadow_pipelines_.at(i) == nullptr) {
                shadow_pipelines_.at(i) =
                    make_shadow_pipeline(shadow_shaders_[0], shadow_shaders_[1], kCullModes.at(i));
                if (shadow_pipelines_.at(i) == nullptr) {
                    return sdl_error("creating the shadow pipeline failed");
                }
            }
            if (shadow_instanced_pipelines_.at(i) == nullptr) {
                shadow_instanced_pipelines_.at(i) = make_shadow_pipeline(
                    shadow_instanced_vertex_, shadow_shaders_[1], kCullModes.at(i));
                if (shadow_instanced_pipelines_.at(i) == nullptr) {
                    return sdl_error("creating the instanced shadow pipeline failed");
                }
            }
        }
        return {};
    }

    SDL_GPUGraphicsPipeline* make_shadow_pipeline(SDL_GPUShader* vertex, SDL_GPUShader* fragment,
                                                  CullMode cull) {
        const std::array<SDL_GPUVertexAttribute, 6> attributes = mesh_attributes();
        SDL_GPUVertexBufferDescription buffer{};
        buffer.slot = 0;
        buffer.pitch = sizeof(Vertex3D);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attributes.data();
        info.vertex_input_state.num_vertex_attributes =
            static_cast<std::uint32_t>(attributes.size());
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = gpu_cull(cull);
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER;
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = shadow_format_;
        return SDL_CreateGPUGraphicsPipeline(device_, &info);
    }

    Result<std::array<SDL_GPUGraphicsPipeline*, 3>> game_shadow_pipelines(ShaderId shader) {
        std::array<SDL_GPUGraphicsPipeline*, 3> out{};
        const GameShader& game = game_shaders_.at(shader);
        if (game.shadow == nullptr) {
            return out;
        }
        constexpr std::array kCullModes{CullMode::Back, CullMode::Front, CullMode::Disabled};
        for (std::size_t i = 0; i < out.size(); ++i) {
            const GameShadowPipelineKey skey{.game = shader, .cull = kCullModes.at(i)};
            if (const auto it = game_shadow_pipelines_.find(skey);
                it != game_shadow_pipelines_.end()) {
                out.at(i) = it->second;
            }
            if (out.at(i) != nullptr) {
                continue;
            }
            out.at(i) = make_shadow_pipeline(game.shadow_vertex, game.shadow, kCullModes.at(i));
            if (out.at(i) == nullptr) {
                return sdl_error("creating a spatial shader's shadow pipeline failed");
            }
            game_shadow_pipelines_.emplace(skey, out.at(i));
        }
        return out;
    }

    struct ShadowRunRange {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };

    void draw_shadows(SDL_GPUCommandBuffer* commands, const ShadowPlan& plan,
                      std::span<const ShadowRunRange> shadow_ranges,
                      std::span<const std::vector<std::size_t>> direct_draws,
                      std::span<const std::size_t> all_order, std::span<const CullRun> all_runs,
                      std::span<const MeshSurfaceUniforms> surfaces, std::uint32_t list_at,
                      bool culled_ready) {
        for (std::size_t atlas = 0; atlas < 2; ++atlas) {
            const bool positional = atlas == 1;
            if (std::ranges::none_of(plan.passes, [&](const ShadowPass& pass) {
                    return pass.positional == positional;
                })) {
                continue;
            }
            const SDL_GPUDepthStencilTargetInfo depth =
                shadow_target(shadow_atlases_.at(atlas).texture);
            SDL_GPURenderPass* render = SDL_BeginGPURenderPass(commands, nullptr, 0, &depth);
            SDL_GPUGraphicsPipeline* bound = nullptr;
            for (std::size_t p = 0; p < plan.passes.size(); ++p) {
                const ShadowPass& pass = plan.passes[p];
                if (pass.positional != positional) {
                    continue;
                }
                const SDL_GPUViewport viewport{.x = static_cast<float>(pass.rect.x),
                                               .y = static_cast<float>(pass.rect.y),
                                               .w = static_cast<float>(pass.rect.width),
                                               .h = static_cast<float>(pass.rect.height),
                                               .min_depth = 0.0F,
                                               .max_depth = 1.0F};
                SDL_SetGPUViewport(render, &viewport);
                const SDL_Rect scissor{.x = static_cast<int>(pass.rect.x),
                                       .y = static_cast<int>(pass.rect.y),
                                       .w = static_cast<int>(pass.rect.width),
                                       .h = static_cast<int>(pass.rect.height)};
                SDL_SetGPUScissor(render, &scissor);
                SDL_PushGPUVertexUniformData(commands, 0, &pass.uniforms,
                                             static_cast<std::uint32_t>(sizeof(pass.uniforms)));
                if (culled_ready && p < shadow_ranges.size()) {
                    const ShadowRunRange& range = shadow_ranges[p];
                    for (std::uint32_t k = 0; k < range.count; ++k) {
                        const std::uint32_t r = range.first + k;
                        const CullRun& run = all_runs[r];
                        const std::size_t i = all_order[run.first];
                        const MeshDraw& draw = mesh_draws_[i];
                        const MeshBatch& batch = mesh_batches_[i];
                        const auto cull = static_cast<std::size_t>(shadow_cull(pass, draw));
                        SDL_GPUGraphicsPipeline* pipeline = shadow_instanced_pipelines_.at(cull);
                        if (pipeline != bound) {
                            SDL_BindGPUGraphicsPipeline(render, pipeline);
                            bound = pipeline;
                        }
                        const std::array instances{scene_instances_.buffer, cull_outputs_.buffer};
                        SDL_BindGPUVertexStorageBuffers(
                            render, 0, instances.data(),
                            static_cast<std::uint32_t>(instances.size()));
                        SDL_PushGPUFragmentUniformData(
                            commands, 0, &surfaces[i],
                            static_cast<std::uint32_t>(sizeof(surfaces[i])));
                        const SDL_GPUBufferBinding vertices{.buffer = batch.vertices, .offset = 0};
                        SDL_BindGPUVertexBuffers(render, 0, &vertices, 1);
                        const SDL_GPUBufferBinding indices{.buffer = batch.indices, .offset = 0};
                        SDL_BindGPUIndexBuffer(render, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                        SDL_BindGPUFragmentSamplers(render, 0, batch.samplers.data(), 1);
                        for (std::uint32_t l = 0; l < run.lod_count; ++l) {
                            const InstanceBaseUniforms base{
                                .base = {list_at + run.list_offset + (l * run.count), 0, 0, 0}};
                            SDL_PushGPUVertexUniformData(commands, 1, &base,
                                                         static_cast<std::uint32_t>(sizeof(base)));
                            SDL_DrawGPUIndexedPrimitivesIndirect(
                                render, cull_outputs_.buffer,
                                static_cast<std::uint32_t>((std::size_t{run.arg_offset} + l) *
                                                           kCullArgsWords * sizeof(std::uint32_t)),
                                1);
                        }
                    }
                }
                if (p < direct_draws.size()) {
                    for (const std::size_t i : direct_draws[p]) {
                        const MeshDraw& draw = mesh_draws_[i];
                        const MeshBatch& batch = mesh_batches_[i];
                        if (!shadow_pass_draws(pass, draw, batch.bounds)) {
                            continue;
                        }
                        const bool clustered_draw = batch.cluster_job != kNoClusterJob;
                        if (clustered_draw && !cluster_cull_ready_) {
                            continue;
                        }
                        const auto cull = static_cast<std::size_t>(shadow_cull(pass, draw));
                        SDL_GPUGraphicsPipeline* pipeline = batch.shadow_pipelines.at(cull);
                        const bool game = pipeline != nullptr;
                        if (!game) {
                            pipeline = shadow_pipelines_.at(cull);
                        }
                        if (pipeline != bound) {
                            SDL_BindGPUGraphicsPipeline(render, pipeline);
                            bound = pipeline;
                        }
                        const MeshInstanceUniforms instance =
                            mesh_instance_uniforms(draw.transform, draw.material);
                        SDL_PushGPUVertexUniformData(commands, 1, &instance,
                                                     static_cast<std::uint32_t>(sizeof(instance)));
                        const MeshSurfaceUniforms surface =
                            i < surfaces.size() ? surfaces[i] : surface_uniforms(draw);
                        SDL_PushGPUFragmentUniformData(commands, 0, &surface,
                                                       static_cast<std::uint32_t>(sizeof(surface)));
                        const SDL_GPUBufferBinding vertices{.buffer = batch.vertices, .offset = 0};
                        SDL_BindGPUVertexBuffers(render, 0, &vertices, 1);
                        const std::size_t shadow_job =
                            clustered_draw && cluster_shadow_cull_ready_ &&
                                    p < cluster_shadow_assignments_.size() &&
                                    i < cluster_shadow_assignments_[p].size()
                                ? cluster_shadow_assignments_[p][i]
                                : kNoClusterJob;
                        const bool use_shadow_cut = shadow_job != kNoClusterJob;
                        SDL_GPUBuffer* index_buffer = batch.indices;
                        if (clustered_draw) {
                            index_buffer = use_shadow_cut ? cluster_shadow_indices_.buffer
                                                          : cluster_indices_.buffer;
                        }
                        const SDL_GPUBufferBinding indices{.buffer = index_buffer, .offset = 0};
                        SDL_BindGPUIndexBuffer(render, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                        if (game) {
                            const SpatialUniforms uniforms = shadow_spatial_uniforms(pass, draw);
                            SDL_PushGPUVertexUniformData(
                                commands, 2, &uniforms,
                                static_cast<std::uint32_t>(sizeof(uniforms)));
                            SDL_PushGPUFragmentUniformData(
                                commands, 1, &uniforms,
                                static_cast<std::uint32_t>(sizeof(uniforms)));
                            SDL_BindGPUVertexSamplers(render, 0, batch.samplers.data(),
                                                      kSpatialShaderTextures);
                            SDL_BindGPUFragmentSamplers(render, 0, batch.samplers.data(),
                                                        kSpatialShaderTextures);
                        } else {
                            SDL_BindGPUFragmentSamplers(render, 0, batch.samplers.data(), 1);
                        }
                        if (clustered_draw) {
                            SDL_DrawGPUIndexedPrimitivesIndirect(
                                render,
                                use_shadow_cut ? cluster_shadow_args_.buffer : cluster_args_.buffer,
                                use_shadow_cut
                                    ? cluster_shadow_jobs_[shadow_job].cut_args_byte_offset
                                    : cluster_jobs_[batch.cluster_job].cut_args_byte_offset,
                                1);
                        } else {
                            SDL_DrawGPUIndexedPrimitives(render, batch.range.count, 1,
                                                         batch.range.first, 0, 0);
                        }
                    }
                }
            }
            SDL_EndGPURenderPass(render);
        }
    }

    void release_hzb_buffers(HzbHistory& history) {
        for (SDL_GPUBuffer*& buffer : history.buffers) {
            if (buffer == nullptr) {
                continue;
            }
            if (in_frame_) {
                pending_buffers_.push_back(std::exchange(buffer, nullptr));
            } else {
                SDL_ReleaseGPUBuffer(device_, std::exchange(buffer, nullptr));
            }
        }
        history.capacity = 0;
        history.width = 0;
        history.height = 0;
        history.levels = 0;
        history.offsets = {};
        history.last = 0;
        history.primed = false;
    }

    HzbHistory* find_hzb_history(TextureId target) {
        for (auto& [id, history] : hzb_histories_) {
            if (id == target) {
                return &history;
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
        release_hzb_buffers(it->second);
        hzb_histories_.erase(it);
    }

    bool ensure_hzb_pipeline() {
        if (hzb_pipeline_ != nullptr) {
            return true;
        }
        if (hzb_pipeline_failed_) {
            return false;
        }
        SDL_GPUComputePipelineCreateInfo info{};
        info.entrypoint = "cs_main";
        info.num_samplers = 1;
        info.num_readwrite_storage_buffers = 1;
        info.num_uniform_buffers = 1;
        info.threadcount_x = detail::kHzbThreads;
        info.threadcount_y = detail::kHzbThreads;
        info.threadcount_z = 1;
        auto made =
            create_compute_pipeline(info, shaders::kHzbComputeSpirv, shaders::kHzbComputeMsl,
                                    shaders::kHzbHlsl, "building the hierarchical depth buffer");
        if (made) {
            hzb_pipeline_ = made.value();
            return true;
        }
        hzb_pipeline_failed_ = true;
        log::warn("building the hierarchical depth buffer on the GPU failed; disabling HZB",
                  {{"error", made.error().message}});
        return false;
    }

    HzbHistory* prepare_hzb_history(TextureId target, std::uint32_t width, std::uint32_t height) {
        if (width == 0U || height == 0U || !ensure_hzb_pipeline()) {
            return nullptr;
        }
        const std::uint64_t words = detail::hzb_pyramid_words(width, height);
        const std::uint64_t bytes = words * sizeof(float);
        if (words == 0U || bytes > kMaxStorageBytes) {
            forget_hzb_history(target);
            return nullptr;
        }
        HzbHistory* found = find_hzb_history(target);
        if (found == nullptr) {
            found = &hzb_histories_.emplace_back(target, HzbHistory{}).second;
        }
        if (found->width != width || found->height != height) {
            found->primed = false;
            found->width = width;
            found->height = height;
            found->levels = detail::hzb_mip_levels(width, height);
            found->offsets = detail::hzb_level_offsets(width, height);
        }
        if (found->buffers[0] == nullptr || found->buffers[1] == nullptr ||
            found->capacity < bytes) {
            release_hzb_buffers(*found);
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                         SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
            info.size = static_cast<std::uint32_t>(bytes);
            SDL_GPUBuffer* b0 = SDL_CreateGPUBuffer(device_, &info);
            SDL_GPUBuffer* b1 = b0 != nullptr ? SDL_CreateGPUBuffer(device_, &info) : nullptr;
            if (b0 == nullptr || b1 == nullptr) {
                if (b0 != nullptr) {
                    SDL_ReleaseGPUBuffer(device_, b0);
                }
                if (b1 != nullptr) {
                    SDL_ReleaseGPUBuffer(device_, b1);
                }
                forget_hzb_history(target);
                return nullptr;
            }
            found->buffers = {b0, b1};
            found->capacity = bytes;
            found->width = width;
            found->height = height;
            found->levels = detail::hzb_mip_levels(width, height);
            found->offsets = detail::hzb_level_offsets(width, height);
            found->primed = false;
        }
        return found;
    }

    void build_hzb(SDL_GPUCommandBuffer* commands, SDL_GPUTexture* depth_texture,
                   SDL_GPUBuffer* out_buffer, std::uint32_t width, std::uint32_t height,
                   bool cycle_first) {
        if (hzb_pipeline_ == nullptr || depth_texture == nullptr || out_buffer == nullptr ||
            width == 0U || height == 0U) {
            return;
        }
        const std::uint32_t levels = detail::hzb_mip_levels(width, height);
        const auto offsets = detail::hzb_level_offsets(width, height);
        const SDL_GPUTextureSamplerBinding depth_binding{
            .texture = depth_texture,
            .sampler = sampler_for({.filter = Filter::Nearest, .repeat = false})};
        for (std::uint32_t level = 0U; level < levels; ++level) {
            const SDL_GPUStorageBufferReadWriteBinding rw{.buffer = out_buffer,
                                                          .cycle = cycle_first && level == 0U,
                                                          .padding1 = 0,
                                                          .padding2 = 0,
                                                          .padding3 = 0};
            SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(commands, nullptr, 0, &rw, 1);
            SDL_BindGPUComputePipeline(pass, hzb_pipeline_);
            SDL_BindGPUComputeSamplers(pass, 0, &depth_binding, 1);
            const detail::HzbUniforms u =
                level == 0U ? detail::make_hzb_copy_uniforms(width, height)
                            : detail::make_hzb_reduce_uniforms(width, height, offsets, level);
            SDL_PushGPUComputeUniformData(commands, 0, &u, static_cast<std::uint32_t>(sizeof(u)));
            SDL_DispatchGPUCompute(pass, detail::hzb_dispatch_groups(u.dims[2]),
                                   detail::hzb_dispatch_groups(u.dims[3]), 1);
            SDL_EndGPUComputePass(pass);
        }
    }

    void prepare_cluster_pipeline() {
        if (cluster_jobs_.empty()) {
            return;
        }
        if (backend_ == Backend::D3D12) {
            cluster_cull_pipeline_failed_ = true;
        }
        if (cluster_cull_pipeline_ == nullptr && !cluster_cull_pipeline_failed_) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_readonly_storage_buffers = 4;
            info.num_readwrite_storage_buffers = 2;
            info.num_uniform_buffers = 1;
            info.threadcount_x = detail::kClusterCullThreads;
            info.threadcount_y = 1;
            info.threadcount_z = 1;
            auto made = create_compute_pipeline(info, shaders::kClusterCullComputeSpirv,
                                                shaders::kClusterCullComputeMsl,
                                                shaders::kClusterCullHlsl, "culling clusters");
            if (made) {
                cluster_cull_pipeline_ = made.value();
            } else {
                cluster_cull_pipeline_failed_ = true;
                log::warn("culling clusters on the GPU failed; using the CPU twin",
                          {{"error", made.error().message}});
            }
        }
    }

    Result<void> run_cluster_cull(SDL_GPUCommandBuffer* commands, HzbHistory* hzb) {
        cluster_cull_ready_ = false;
        if (cluster_jobs_.empty()) {
            return {};
        }
        constexpr SDL_GPUBufferUsageFlags kScratchUsage =
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        constexpr SDL_GPUBufferUsageFlags kArgsUsage = SDL_GPU_BUFFERUSAGE_INDIRECT;
        constexpr SDL_GPUBufferUsageFlags kStageUsage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        constexpr SDL_GPUBufferUsageFlags kIndexUsage = SDL_GPU_BUFFERUSAGE_INDEX |
                                                        SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                                                        SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
        const auto scratch_bytes =
            static_cast<std::uint32_t>(cluster_scratch_words_ * sizeof(std::uint32_t));
        const auto index_bytes = static_cast<std::uint32_t>(
            std::max<std::uint32_t>(cluster_out_indices_, 1U) * sizeof(std::uint32_t));
        if (cluster_cull_pipeline_ == nullptr) {
            if (hzb != nullptr) {
                hzb->primed = false;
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
                job.cpu_visible_indices = result.vis_args[0];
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
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
            Result<void> uploaded =
                upload_storage(copy, cluster_args_, std::as_bytes(std::span(scratch)), kArgsUsage);
            if (uploaded) {
                uploaded = upload_storage(copy, cluster_indices_,
                                          std::as_bytes(std::span(out_indices)), kIndexUsage);
            }
            SDL_EndGPUCopyPass(copy);
            if (!uploaded) {
                log::error("uploading CPU fallback cluster buffers failed",
                           {{"error", uploaded.error().message}});
                return uploaded;
            }
            cluster_cull_ready_ = true;
            return {};
        }
        if (auto room = reserve_storage(cluster_scratch_, scratch_bytes, kScratchUsage); !room) {
            log::error("allocating cluster scratch buffer failed",
                       {{"error", room.error().message}});
            return room;
        }
        if (auto room = reserve_storage(cluster_args_, scratch_bytes, kArgsUsage); !room) {
            log::error("allocating cluster indirect args buffer failed",
                       {{"error", room.error().message}});
            return room;
        }
        if (auto room = reserve_storage(cluster_indices_, index_bytes, kIndexUsage); !room) {
            log::error("allocating cluster index buffer failed", {{"error", room.error().message}});
            return room;
        }
        if (index_bytes > cluster_indices_stage_capacity_) {
            const std::uint32_t capacity = std::max(
                {index_bytes, std::min(cluster_indices_stage_capacity_ * 2, kMaxStorageBytes),
                 kMinVertexBytes});
            SDL_GPUBufferCreateInfo info{};
            info.usage = kStageUsage;
            info.size = capacity;
            SDL_GPUBuffer* next = SDL_CreateGPUBuffer(device_, &info);
            if (next == nullptr) {
                log::error("allocating cluster index stage buffer failed",
                           {{"error", SDL_GetError()}});
                return sdl_error("allocating cluster index stage buffer failed");
            }
            if (cluster_indices_stage_ != nullptr) {
                SDL_ReleaseGPUBuffer(device_, cluster_indices_stage_);
            }
            cluster_indices_stage_ = next;
            cluster_indices_stage_capacity_ = capacity;
        }
        if (cluster_hzb_dummy_ == nullptr) {
            const float zero = 0.0F;
            auto dummy = make_graph_buffer(std::as_bytes(std::span<const float>(&zero, 1)),
                                           SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                                           "cluster HZB placeholder");
            if (!dummy) {
                log::error("allocating cluster HZB placeholder failed",
                           {{"error", dummy.error().message}});
                return dummy.error();
            }
            cluster_hzb_dummy_ = dummy.value();
        }
        const bool use_prev_hzb =
            hzb != nullptr && hzb->primed && hzb->buffers[hzb->last] != nullptr;
        SDL_GPUBuffer* prev_hzb_buf =
            use_prev_hzb ? hzb->buffers.at(hzb->last) : cluster_hzb_dummy_;
        for (std::size_t j = 0; j < cluster_jobs_.size(); ++j) {
            ClusterCullJob& job = cluster_jobs_[j];
            const bool job_hzb = use_prev_hzb && job.hzb_eligible;
            job.hzb_pass2_ran = job_hzb;
            const std::array<SDL_GPUBuffer*, 4> readonly{
                job.groups_buf, job.clusters_buf, job.source_indices_buf,
                job_hzb ? prev_hzb_buf : cluster_hzb_dummy_};
            for (std::uint32_t phase = 0; phase < 4; ++phase) {
                const bool first = j == 0 && phase == 0;
                const std::array<SDL_GPUStorageBufferReadWriteBinding, 2> rw{{
                    {.buffer = cluster_scratch_.buffer,
                     .cycle = first,
                     .padding1 = 0,
                     .padding2 = 0,
                     .padding3 = 0},
                    {.buffer = cluster_indices_stage_,
                     .cycle = first,
                     .padding1 = 0,
                     .padding2 = 0,
                     .padding3 = 0},
                }};
                SDL_GPUComputePass* pass =
                    SDL_BeginGPUComputePass(commands, nullptr, 0, rw.data(), 2);
                SDL_BindGPUComputePipeline(pass, cluster_cull_pipeline_);
                SDL_BindGPUComputeStorageBuffers(pass, 0, readonly.data(), 4);
                detail::ClusterCullUniforms u = job.uniforms;
                if (job_hzb) {
                    detail::set_cluster_cull_hzb(u, 1U, job.previous, hzb->prev_jittered_vp,
                                                 hzb->width, hzb->height, hzb->levels, hzb->offsets,
                                                 job.vis2_index_base);
                } else {
                    u.plane_info[2] = job.vis2_index_base;
                }
                u.counts[2] = phase;
                SDL_PushGPUComputeUniformData(commands, 0, &u,
                                              static_cast<std::uint32_t>(sizeof(u)));
                std::uint32_t groups_x = 1U;
                if (phase == 0U) {
                    groups_x = detail::cluster_cull_groups(u.counts[0]);
                } else if (phase == 1U || phase == 3U) {
                    groups_x = detail::cluster_cull_groups(u.counts[1]);
                }
                SDL_DispatchGPUCompute(pass, groups_x, 1, 1);
                SDL_EndGPUComputePass(pass);
            }
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (scratch_bytes > 0U) {
            const SDL_GPUBufferLocation src{.buffer = cluster_scratch_.buffer, .offset = 0};
            const SDL_GPUBufferLocation dst{.buffer = cluster_args_.buffer, .offset = 0};
            SDL_CopyGPUBufferToBuffer(copy, &src, &dst, scratch_bytes, true);
        }
        if (cluster_out_indices_ > 0U) {
            const SDL_GPUBufferLocation src{.buffer = cluster_indices_stage_, .offset = 0};
            const SDL_GPUBufferLocation dst{.buffer = cluster_indices_.buffer, .offset = 0};
            SDL_CopyGPUBufferToBuffer(
                copy, &src, &dst,
                static_cast<std::uint32_t>(cluster_out_indices_ * sizeof(std::uint32_t)), true);
        }
        SDL_EndGPUCopyPass(copy);
        cluster_cull_ready_ = true;
        return {};
    }

    void prepare_cluster_shadow_cuts(const ShadowPlan& plan, const Scene3D& scene) {
        cluster_shadow_jobs_.clear();
        cluster_shadow_assignments_.clear();
        cluster_shadow_scratch_words_ = 0;
        cluster_shadow_out_indices_ = 0;
        cluster_shadow_cull_ready_ = false;
        if (plan.passes.empty() || cluster_jobs_.empty()) {
            return;
        }
        cluster_shadow_assignments_.assign(
            plan.passes.size(), std::vector<std::size_t>(mesh_draws_.size(), kNoClusterJob));
        const auto max_words = static_cast<std::uint64_t>(kMaxStorageBytes / sizeof(std::uint32_t));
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
                    .groups_buf = job.groups_buf,
                    .clusters_buf = job.clusters_buf,
                    .source_indices_buf = job.source_indices_buf,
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
    }

    void run_cluster_shadow_cull(SDL_GPUCommandBuffer* commands) {
        cluster_shadow_cull_ready_ = false;
        if (cluster_shadow_jobs_.empty()) {
            return;
        }
        constexpr SDL_GPUBufferUsageFlags kScratchUsage =
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        constexpr SDL_GPUBufferUsageFlags kArgsUsage = SDL_GPU_BUFFERUSAGE_INDIRECT;
        constexpr SDL_GPUBufferUsageFlags kStageUsage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        constexpr SDL_GPUBufferUsageFlags kIndexUsage = SDL_GPU_BUFFERUSAGE_INDEX |
                                                        SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                                                        SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
        const auto scratch_bytes =
            static_cast<std::uint32_t>(cluster_shadow_scratch_words_ * sizeof(std::uint32_t));
        const auto index_bytes = static_cast<std::uint32_t>(
            std::max<std::uint32_t>(cluster_shadow_out_indices_, 1U) * sizeof(std::uint32_t));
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
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
            Result<void> uploaded = upload_storage(copy, cluster_shadow_args_,
                                                   std::as_bytes(std::span(scratch)), kArgsUsage);
            if (uploaded) {
                uploaded = upload_storage(copy, cluster_shadow_indices_,
                                          std::as_bytes(std::span(out_indices)), kIndexUsage);
            }
            SDL_EndGPUCopyPass(copy);
            if (!uploaded) {
                log::warn("uploading CPU fallback shadow cluster buffers failed",
                          {{"error", uploaded.error().message}});
                return;
            }
            cluster_shadow_cull_ready_ = true;
            return;
        }
        if (auto room = reserve_storage(cluster_shadow_scratch_, scratch_bytes, kScratchUsage);
            !room) {
            log::warn("allocating cluster shadow scratch buffer failed",
                      {{"error", room.error().message}});
            return;
        }
        if (auto room = reserve_storage(cluster_shadow_args_, scratch_bytes, kArgsUsage); !room) {
            log::warn("allocating cluster shadow indirect args buffer failed",
                      {{"error", room.error().message}});
            return;
        }
        if (auto room = reserve_storage(cluster_shadow_indices_, index_bytes, kIndexUsage); !room) {
            log::warn("allocating cluster shadow index buffer failed",
                      {{"error", room.error().message}});
            return;
        }
        if (index_bytes > cluster_shadow_indices_stage_capacity_) {
            const std::uint32_t capacity =
                std::max({index_bytes,
                          std::min(cluster_shadow_indices_stage_capacity_ * 2, kMaxStorageBytes),
                          kMinVertexBytes});
            SDL_GPUBufferCreateInfo info{};
            info.usage = kStageUsage;
            info.size = capacity;
            SDL_GPUBuffer* next = SDL_CreateGPUBuffer(device_, &info);
            if (next == nullptr) {
                log::warn("allocating cluster shadow index stage buffer failed",
                          {{"error", SDL_GetError()}});
                return;
            }
            if (cluster_shadow_indices_stage_ != nullptr) {
                SDL_ReleaseGPUBuffer(device_, cluster_shadow_indices_stage_);
            }
            cluster_shadow_indices_stage_ = next;
            cluster_shadow_indices_stage_capacity_ = capacity;
        }
        if (cluster_hzb_dummy_ == nullptr) {
            const float zero = 0.0F;
            auto dummy = make_graph_buffer(std::as_bytes(std::span<const float>(&zero, 1)),
                                           SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                                           "cluster HZB placeholder");
            if (!dummy) {
                log::warn("allocating cluster HZB placeholder failed",
                          {{"error", dummy.error().message}});
                return;
            }
            cluster_hzb_dummy_ = dummy.value();
        }
        for (std::size_t j = 0; j < cluster_shadow_jobs_.size(); ++j) {
            const ClusterShadowJob& job = cluster_shadow_jobs_[j];
            const std::array<SDL_GPUBuffer*, 4> readonly{
                job.groups_buf, job.clusters_buf, job.source_indices_buf, cluster_hzb_dummy_};
            for (std::uint32_t phase = 0; phase < 4; ++phase) {
                const bool first = j == 0 && phase == 0;
                const std::array<SDL_GPUStorageBufferReadWriteBinding, 2> rw{{
                    {.buffer = cluster_shadow_scratch_.buffer,
                     .cycle = first,
                     .padding1 = 0,
                     .padding2 = 0,
                     .padding3 = 0},
                    {.buffer = cluster_shadow_indices_stage_,
                     .cycle = first,
                     .padding1 = 0,
                     .padding2 = 0,
                     .padding3 = 0},
                }};
                SDL_GPUComputePass* pass =
                    SDL_BeginGPUComputePass(commands, nullptr, 0, rw.data(), 2);
                SDL_BindGPUComputePipeline(pass, cluster_cull_pipeline_);
                SDL_BindGPUComputeStorageBuffers(pass, 0, readonly.data(), 4);
                detail::ClusterCullUniforms u = job.uniforms;
                u.counts[2] = phase;
                SDL_PushGPUComputeUniformData(commands, 0, &u,
                                              static_cast<std::uint32_t>(sizeof(u)));
                std::uint32_t groups_x = 1U;
                if (phase == 0U) {
                    groups_x = detail::cluster_cull_groups(u.counts[0]);
                } else if (phase == 1U || phase == 3U) {
                    groups_x = detail::cluster_cull_groups(u.counts[1]);
                }
                SDL_DispatchGPUCompute(pass, groups_x, 1, 1);
                SDL_EndGPUComputePass(pass);
            }
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (scratch_bytes > 0U) {
            const SDL_GPUBufferLocation src{.buffer = cluster_shadow_scratch_.buffer, .offset = 0};
            const SDL_GPUBufferLocation dst{.buffer = cluster_shadow_args_.buffer, .offset = 0};
            SDL_CopyGPUBufferToBuffer(copy, &src, &dst, scratch_bytes, true);
        }
        if (cluster_shadow_out_indices_ > 0U) {
            const SDL_GPUBufferLocation src{.buffer = cluster_shadow_indices_stage_, .offset = 0};
            const SDL_GPUBufferLocation dst{.buffer = cluster_shadow_indices_.buffer, .offset = 0};
            SDL_CopyGPUBufferToBuffer(
                copy, &src, &dst,
                static_cast<std::uint32_t>(cluster_shadow_out_indices_ * sizeof(std::uint32_t)),
                true);
        }
        SDL_EndGPUCopyPass(copy);
        cluster_shadow_cull_ready_ = true;
    }

    struct MeshCullPass2State {
        std::uint32_t draws = 0;
        std::uint32_t run_count = 0;
        std::uint32_t pass_count = 1;
        std::uint32_t lod_entry_count = 0;
        std::uint32_t total_args = 0;
        std::uint32_t camera_run_count = 0;
        bool orthogonal = false;
        std::array<float, 3> camera_pos{};
        float lod_scale = 0.0F;
        bool ran = false;
    };

    void run_cluster_cull_pass2(SDL_GPUCommandBuffer* commands, HzbHistory& hzb,
                                const Mat4& curr_vp) {
        if (cluster_cull_pipeline_ == nullptr || !cluster_cull_ready_) {
            return;
        }
        SDL_GPUBuffer* curr_buf = hzb.buffers.at(1 - hzb.last);
        for (const ClusterCullJob& job : cluster_jobs_) {
            if (!job.hzb_pass2_ran) {
                continue;
            }
            const std::array<SDL_GPUBuffer*, 4> readonly{job.groups_buf, job.clusters_buf,
                                                         job.source_indices_buf, curr_buf};
            for (const std::uint32_t phase : {1U, 2U, 3U}) {
                const std::array<SDL_GPUStorageBufferReadWriteBinding, 2> rw{{
                    {.buffer = cluster_scratch_.buffer,
                     .cycle = false,
                     .padding1 = 0,
                     .padding2 = 0,
                     .padding3 = 0},
                    {.buffer = cluster_indices_stage_,
                     .cycle = false,
                     .padding1 = 0,
                     .padding2 = 0,
                     .padding3 = 0},
                }};
                SDL_GPUComputePass* pass =
                    SDL_BeginGPUComputePass(commands, nullptr, 0, rw.data(), 2);
                SDL_BindGPUComputePipeline(pass, cluster_cull_pipeline_);
                SDL_BindGPUComputeStorageBuffers(pass, 0, readonly.data(), 4);
                detail::ClusterCullUniforms u = job.uniforms;
                detail::set_cluster_cull_hzb(u, 2U, job.transform, curr_vp, hzb.width, hzb.height,
                                             hzb.levels, hzb.offsets, job.vis2_index_base);
                u.counts[2] = phase;
                SDL_PushGPUComputeUniformData(commands, 0, &u,
                                              static_cast<std::uint32_t>(sizeof(u)));
                std::uint32_t groups_x = 1U;
                if (phase == 1U || phase == 3U) {
                    groups_x = detail::cluster_cull_groups(u.counts[1]);
                }
                SDL_DispatchGPUCompute(pass, groups_x, 1, 1);
                SDL_EndGPUComputePass(pass);
            }
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        for (const ClusterCullJob& job : cluster_jobs_) {
            if (!job.hzb_pass2_ran) {
                continue;
            }
            const SDL_GPUBufferLocation args_src{.buffer = cluster_scratch_.buffer,
                                                 .offset = job.vis_args_byte_offset};
            const SDL_GPUBufferLocation args_dst{.buffer = cluster_args_.buffer,
                                                 .offset = job.vis_args_byte_offset};
            SDL_CopyGPUBufferToBuffer(
                copy, &args_src, &args_dst,
                static_cast<std::uint32_t>(std::size_t{2} * detail::kClusterArgsWords *
                                           sizeof(std::uint32_t)),
                false);
            if (job.out_index_capacity == 0U) {
                continue;
            }
            const auto byte_offset =
                static_cast<std::uint32_t>(job.vis_index_base * sizeof(std::uint32_t));
            const auto byte_size =
                static_cast<std::uint32_t>(job.out_index_capacity * sizeof(std::uint32_t));
            const SDL_GPUBufferLocation src{.buffer = cluster_indices_stage_,
                                            .offset = byte_offset};
            const SDL_GPUBufferLocation dst{.buffer = cluster_indices_.buffer,
                                            .offset = byte_offset};
            SDL_CopyGPUBufferToBuffer(copy, &src, &dst, byte_size, false);
        }
        SDL_EndGPUCopyPass(copy);
    }

    void run_mesh_cull_pass2(SDL_GPUCommandBuffer* commands, HzbHistory& hzb, const Mat4& curr_vp,
                             const MeshCullPass2State& state) {
        if (cull_pipeline_ == nullptr || !state.ran) {
            return;
        }
        SDL_GPUBuffer* curr_buf = hzb.buffers.at(1 - hzb.last);
        if (curr_buf == nullptr) {
            return;
        }
        const std::array cull_inputs{scene_cull_records_.buffer, cull_frame_data_.buffer,
                                     scene_instances_.buffer, curr_buf};
        const CullUniforms uniforms{.counts = {state.draws, state.run_count, state.pass_count, 2U},
                                    .offsets = {state.lod_entry_count, state.total_args,
                                                state.camera_run_count, state.orthogonal ? 1U : 0U},
                                    .camera = {state.camera_pos[0], state.camera_pos[1],
                                               state.camera_pos[2], state.lod_scale},
                                    .hzb_vp = curr_vp,
                                    .hzb_dims = {hzb.width, hzb.height, hzb.levels, 2U},
                                    .hzb_offsets = hzb.offsets};
        for (std::uint32_t step = 2U; step < 4U; ++step) {
            const std::uint32_t groups_x =
                step == 2U ? cull_groups(state.draws) : cull_groups(state.camera_run_count);
            if (groups_x == 0U) {
                continue;
            }
            SDL_GPUStorageBufferReadWriteBinding output{};
            output.buffer = cull_outputs_.buffer;
            output.cycle = false;
            SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(commands, nullptr, 0, &output, 1);
            SDL_BindGPUComputePipeline(pass, cull_pipeline_);
            SDL_BindGPUComputeStorageBuffers(pass, 0, cull_inputs.data(),
                                             static_cast<std::uint32_t>(cull_inputs.size()));
            CullUniforms step_uniforms = uniforms;
            step_uniforms.counts[3] = step;
            SDL_PushGPUComputeUniformData(commands, 0, &step_uniforms,
                                          static_cast<std::uint32_t>(sizeof(step_uniforms)));
            SDL_DispatchGPUCompute(pass, groups_x, 1, 1);
            SDL_EndGPUComputePass(pass);
        }
    }

    void run_hzb_pass2(SDL_GPUCommandBuffer* commands, HzbHistory& hzb,
                       SDL_GPUTexture* depth_texture, const Mat4& curr_vp, bool cluster_pass2_ran,
                       bool ordinary_pass2_ran, const MeshCullPass2State& ordinary_state) {
        SDL_GPUBuffer* curr_buf = hzb.buffers.at(1 - hzb.last);
        build_hzb(commands, depth_texture, curr_buf, hzb.width, hzb.height, true);
        if (cluster_pass2_ran) {
            run_cluster_cull_pass2(commands, hzb, curr_vp);
        }
        if (ordinary_pass2_ran) {
            run_mesh_cull_pass2(commands, hzb, curr_vp, ordinary_state);
        }
    }

    void commit_hzb(SDL_GPUCommandBuffer* commands, HzbHistory& hzb, SDL_GPUTexture* depth_texture,
                    const Mat4& curr_vp, std::uint64_t origin_revision, bool cycle_first) {
        SDL_GPUBuffer* curr_buf = hzb.buffers.at(1 - hzb.last);
        build_hzb(commands, depth_texture, curr_buf, hzb.width, hzb.height, cycle_first);
        hzb.last = 1 - hzb.last;
        hzb.prev_jittered_vp = curr_vp;
        hzb.origin_revision = origin_revision;
        hzb.primed = true;
    }

    Result<void> cull_meshes(SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                             const Mat4& view_projection, const ShadowPlan* plan,
                             std::span<const std::size_t> order, std::span<CullRun> runs,
                             std::uint32_t camera_run_count, HzbHistory* hzb,
                             bool any_ordinary_hzb_eligible, std::uint32_t& total_args_out,
                             MeshCullPass2State& pass2_out,
                             std::span<const MeshPassOverrideInstance> override_instances = {}) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (std::exchange(detail::reject_next_mesh_cull, false)) {
            return make_error(ErrorCode::PlatformFailure, "rejected mesh culling setup");
        }
#endif
        total_args_out = 0;
        pass2_out = {};
        const std::uint64_t total_draws = mesh_draws_.size() + override_instances.size();
        const std::uint64_t raw_passes =
            std::uint64_t{1} + (plan != nullptr ? plan->passes.size() : std::size_t{0});
        if (total_draws > std::numeric_limits<std::uint32_t>::max() ||
            raw_passes > std::numeric_limits<std::uint32_t>::max() ||
            runs.size() > std::numeric_limits<std::uint32_t>::max() ||
            order.size() > std::numeric_limits<std::uint32_t>::max()) {
            return make_error(ErrorCode::InvalidArgument,
                              "mesh culling dispatch exceeds GPU limits");
        }
        const auto draws = static_cast<std::uint32_t>(total_draws);
        const auto pass_count = static_cast<std::uint32_t>(raw_passes);
        const auto run_count = static_cast<std::uint32_t>(runs.size());
        const std::uint32_t high_water = persistent_slots_.high_water();
        const LodView lod_view =
            make_lod_view(scene.camera, scene.projection, static_cast<float>(frame_width_),
                          scene.mesh_lod_threshold);
        std::vector<std::uint32_t> active_slots;
        active_slots.reserve(static_cast<std::size_t>(total_draws));
        std::vector<std::array<std::uint32_t, 2>> draw_lod_meta;
        draw_lod_meta.reserve(static_cast<std::size_t>(total_draws));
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
            if (hzb != nullptr &&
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
        for (std::uint32_t r = 0; r < run_count; ++r) {
            CullRun& run = runs[r];
            const std::array<std::uint32_t, 2> meta = run.count > 0U
                                                          ? draw_lod_meta[order[run.first]]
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
        const std::uint64_t frame_words = (std::uint64_t{pass_count} * kCullPassWords) +
                                          (std::uint64_t{lod_entry_count} * kCullLodEntryWords) +
                                          (std::uint64_t{run_count} * kCullRunWords) +
                                          std::uint64_t{draws} + (std::uint64_t{draws} * 2U) +
                                          std::uint64_t{order.size()};
        constexpr std::uint64_t kMaxWords =
            std::numeric_limits<std::uint32_t>::max() / sizeof(std::uint32_t);
        if (total_args_64 > std::numeric_limits<std::uint32_t>::max() ||
            total_list_slots_64 > std::numeric_limits<std::uint32_t>::max() ||
            record_words > kMaxWords || frame_words > kMaxWords ||
            total_slots * sizeof(MeshInstanceUniforms) >
                std::numeric_limits<std::uint32_t>::max() ||
            !cull_dispatch_fits(
                draws, pass_count, run_count, static_cast<std::uint32_t>(total_args_64),
                static_cast<std::uint32_t>(total_list_slots_64),
                static_cast<std::size_t>(record_words), static_cast<std::size_t>(frame_words))) {
            return make_error(ErrorCode::InvalidArgument,
                              "mesh culling dispatch exceeds GPU limits");
        }
        const auto total_args = static_cast<std::uint32_t>(total_args_64);
        const auto total_list_slots = static_cast<std::uint32_t>(total_list_slots_64);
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
        push_cull_runs(frame_data, runs, active_slots, draw_lod_meta, order);
        constexpr SDL_GPUBufferUsageFlags kOutputs = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
                                                     SDL_GPU_BUFFERUSAGE_INDIRECT |
                                                     SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        if (cull_pipeline_ == nullptr) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_readonly_storage_buffers = 4;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 1;
            info.threadcount_x = kCullThreads;
            info.threadcount_y = 1;
            info.threadcount_z = 1;
            auto made = create_compute_pipeline(info, shaders::kMeshCullComputeSpirv,
                                                shaders::kMeshCullComputeMsl,
                                                shaders::kMeshCullHlsl, "culling meshes");
            if (made) {
                cull_pipeline_ = made.value();
            } else {
                log::warn("culling meshes failed; drawing them all",
                          {{"error", made.error().message}});
            }
        }
        const auto inst_needed =
            static_cast<std::uint32_t>(total_slots * sizeof(MeshInstanceUniforms));
        const auto rec_needed = static_cast<std::uint32_t>(record_words * sizeof(std::uint32_t));
        bool inst_full = false;
        if (auto room = reserve_persistent_storage(scene_instances_, inst_needed,
                                                   SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                                                       SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                                                   high_water > 0U, inst_full);
            !room) {
            return room;
        }
        bool rec_full = false;
        if (auto room = reserve_persistent_storage(scene_cull_records_, rec_needed,
                                                   SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                                                   high_water > 0U, rec_full);
            !room) {
            if (inst_full) {
                dirty_instances_.mark(0, high_water);
            }
            return room;
        }
        const std::vector<SlotSpan> inst_spans = dirty_instances_.flush(high_water);
        const std::vector<SlotSpan> rec_spans = dirty_records_.flush(high_water);
        const auto restore_spans = [](DirtySpanTracker& tracker, bool full,
                                      std::span<const SlotSpan> spans, std::uint32_t limit) {
            if (full) {
                tracker.mark(0, limit);
            } else {
                for (const SlotSpan& span : spans) {
                    tracker.mark(span.start, span.count);
                }
            }
        };
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        Result<void> inst_uploaded = upload_persistent_spans(
            copy, scene_instances_, std::as_bytes(std::span(scene_instances_cpu_)),
            static_cast<std::uint32_t>(sizeof(MeshInstanceUniforms)), high_water, inst_spans,
            std::as_bytes(std::span(scratch_instances)), inst_full);
        Result<void> rec_uploaded;
        if (inst_uploaded) {
            rec_uploaded = upload_persistent_spans(
                copy, scene_cull_records_, std::as_bytes(std::span(scene_records_cpu_)),
                static_cast<std::uint32_t>(kCullRecordWords * sizeof(std::uint32_t)), high_water,
                rec_spans, std::as_bytes(std::span(scratch_records)), rec_full);
        }
        if (!inst_uploaded) {
            restore_spans(dirty_instances_, inst_full, inst_spans, high_water);
            restore_spans(dirty_records_, rec_full, rec_spans, high_water);
            SDL_EndGPUCopyPass(copy);
            return inst_uploaded;
        }
        if (!rec_uploaded) {
            restore_spans(dirty_records_, rec_full, rec_spans, high_water);
            SDL_EndGPUCopyPass(copy);
            return rec_uploaded;
        }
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
        Result<void> uploaded;
        if (cull_pipeline_ != nullptr) {
            uploaded = upload_storage(copy, cull_frame_data_, std::as_bytes(std::span(frame_data)));
        } else {
            std::vector<std::uint32_t> all_records;
            all_records.reserve(scene_records_cpu_.size() + scratch_records.size());
            all_records.insert(all_records.end(), scene_records_cpu_.begin(),
                               scene_records_cpu_.end());
            all_records.insert(all_records.end(), scratch_records.begin(), scratch_records.end());
            const CullUniforms cpu_uniforms{
                .counts = {draws, run_count, pass_count, 0U},
                .offsets = {lod_entry_count, total_args, 0U, lod_view.orthogonal ? 1U : 0U},
                .camera = {lod_view.camera_pos[0], lod_view.camera_pos[1], lod_view.camera_pos[2],
                           lod_view.lod_scale}};
            const std::vector<std::uint32_t> all =
                detail::cull_meshes(all_records, frame_data, cpu_uniforms, total_list_slots, true);
            uploaded = upload_storage(copy, cull_outputs_, std::as_bytes(std::span(all)), kOutputs);
        }
        SDL_EndGPUCopyPass(copy);
        if (!uploaded) {
            return uploaded;
        }
        total_args_out = total_args;
        if (cull_pipeline_ == nullptr) {
            frame_read_scene_buffers_ = true;
            return uploaded;
        }
        const std::uint64_t output_bytes =
            cull_output_words_u64(draws, pass_count, total_args, total_list_slots) *
            sizeof(std::uint32_t);
        if (auto room =
                reserve_storage(cull_outputs_, static_cast<std::uint32_t>(output_bytes), kOutputs);
            !room) {
            return room;
        }
        const bool use_prev_hzb = hzb != nullptr && hzb->primed && any_ordinary_hzb_eligible &&
                                  hzb->buffers[hzb->last] != nullptr;
        if (use_prev_hzb) {
            pass2_out = {.draws = draws,
                         .run_count = run_count,
                         .pass_count = pass_count,
                         .lod_entry_count = lod_entry_count,
                         .total_args = total_args,
                         .camera_run_count = camera_run_count,
                         .orthogonal = lod_view.orthogonal,
                         .camera_pos = lod_view.camera_pos,
                         .lod_scale = lod_view.lod_scale,
                         .ran = true};
        }
        SDL_GPUBuffer* const inactive = cluster_jobs_.empty() ? mesh_batches_.front().indices
                                                              : cluster_jobs_.front().groups_buf;
        SDL_GPUBuffer* const hzb_binding = use_prev_hzb ? hzb->buffers.at(hzb->last) : inactive;
        if (!detail::valid_cull_pyramid_binding(hzb_binding, scene_cull_records_.buffer,
                                                cull_frame_data_.buffer, scene_instances_.buffer,
                                                cull_outputs_.buffer)) {
            return make_error(ErrorCode::PlatformFailure,
                              "invalid mesh culling depth pyramid binding");
        }
        frame_read_scene_buffers_ = true;
        for (std::uint32_t step = 0; step < 2; ++step) {
            const std::uint32_t groups_x = step == 0 ? cull_groups(draws) : cull_groups(run_count);
            const std::uint32_t groups_y = step == 0 ? pass_count : 1U;
            if (groups_x == 0 || groups_y == 0) {
                continue;
            }
            SDL_GPUStorageBufferReadWriteBinding output{};
            output.buffer = cull_outputs_.buffer;
            output.cycle = step == 0;
            SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(commands, nullptr, 0, &output, 1);
            SDL_BindGPUComputePipeline(pass, cull_pipeline_);
            const std::array cull_inputs{scene_cull_records_.buffer, cull_frame_data_.buffer,
                                         scene_instances_.buffer, hzb_binding};
            SDL_BindGPUComputeStorageBuffers(pass, 0, cull_inputs.data(),
                                             static_cast<std::uint32_t>(cull_inputs.size()));
            CullUniforms uniforms{.counts = {draws, run_count, pass_count, step},
                                  .offsets = {lod_entry_count, total_args, camera_run_count,
                                              lod_view.orthogonal ? 1U : 0U},
                                  .camera = {lod_view.camera_pos[0], lod_view.camera_pos[1],
                                             lod_view.camera_pos[2], lod_view.lod_scale}};
            if (use_prev_hzb) {
                uniforms.hzb_vp = hzb->prev_jittered_vp;
                uniforms.hzb_dims = {hzb->width, hzb->height, hzb->levels, 1U};
                uniforms.hzb_offsets = hzb->offsets;
            }
            SDL_PushGPUComputeUniformData(commands, 0, &uniforms,
                                          static_cast<std::uint32_t>(sizeof(uniforms)));
            SDL_DispatchGPUCompute(pass, groups_x, groups_y, 1);
            SDL_EndGPUComputePass(pass);
        }
        return {};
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
        return p.samplers[0].texture == q.samplers[0].texture &&
               p.samplers[0].sampler == q.samplers[0].sampler &&
               slash::bit_cast<std::uint32_t>(surfaces[a].albedo[3]) ==
                   slash::bit_cast<std::uint32_t>(surfaces[b].albedo[3]) &&
               surfaces[a].options[0] == surfaces[b].options[0] &&
               surfaces[a].options[1] == surfaces[b].options[1];
    }

    [[nodiscard]] bool same_run(std::size_t a, std::size_t b,
                                std::span<const MeshSurfaceUniforms> surfaces) const {
        const MeshDraw& x = mesh_draws_[a];
        const MeshDraw& y = mesh_draws_[b];
        const MeshBatch& p = mesh_batches_[a];
        const MeshBatch& q = mesh_batches_[b];
        if (p.cluster_job != kNoClusterJob || q.cluster_job != kNoClusterJob) {
            return false;
        }
        if (x.material.shader != ShaderId::None || y.material.shader != ShaderId::None ||
            (x.shadows == ShadowCasting::ShadowsOnly) !=
                (y.shadows == ShadowCasting::ShadowsOnly) ||
            x.mesh != y.mesh || p.vertices != q.vertices || p.indices != q.indices ||
            p.previous_vertices != q.previous_vertices || p.pipeline != q.pipeline ||
            p.normal_pipeline != q.normal_pipeline ||
            p.subsurface_pipeline != q.subsurface_pipeline ||
            p.blend_pipeline != q.blend_pipeline || p.blend_slot != q.blend_slot) {
            return false;
        }
        if (!meshes_.contains(x.mesh) &&
            (p.range.first != q.range.first || p.range.count != q.range.count)) {
            return false;
        }
        if (p.material_id != MaterialId::None && p.material_id == q.material_id &&
            x.layers == y.layers) {
            return true;
        }
        const auto same_sampler = [](const SDL_GPUTextureSamplerBinding& u,
                                     const SDL_GPUTextureSamplerBinding& v) {
            return u.texture == v.texture && u.sampler == v.sampler;
        };
        return std::ranges::equal(p.samplers, q.samplers, same_sampler) &&
               std::ranges::equal(std::as_bytes(surfaces.subspan(a, 1)),
                                  std::as_bytes(surfaces.subspan(b, 1)));
    }

    struct VisDrawEntry {
        std::size_t draw_index = 0;
        std::size_t job_index = 0;
        std::uint32_t job_id = 0;
        std::uint32_t flag_offset = 0;
        std::uint32_t rank_base = 0;
    };

    enum class Draws : std::uint8_t { Prepass, All, Opaque, Blended, Subsurface, MeshBlend };
    struct MeshGraphState {
        MeshCameraUniforms camera;
        std::shared_ptr<MeshSceneUniforms> lights;
        const ShadowPlan* plan = nullptr;
        bool clustered = false;
        std::vector<std::size_t> order;
        std::vector<CullRun> all_runs;
        std::vector<MeshSurfaceUniforms> surfaces;
        std::uint32_t camera_run_count = 0;
        std::array<SDL_GPUTextureSamplerBinding, kMeshTextures + 5> samplers{};
        std::uint32_t list_at = 0;
        FogFrames* fog = nullptr;
        std::shared_ptr<MeshBlendTable> blend_table;
        std::array<float, 2> jitter{};
        Mat4 view_projection{};
        bool motion = false;
        MeshCullPass2State ordinary_cull_pass2;
        std::vector<VisDrawEntry> vis_draws;
        detail::GraphResource vis_buffer_res = kNoResource;
        SmallTriangleRankLayout small_layout;
        SDL_GPUGraphicsPipeline* vis_material_pipeline = nullptr;
        SDL_GPUGraphicsPipeline* vis_subsurface_pipeline = nullptr;
        bool vis_counted = false;
        bool small_counted = false;
    };

    void bind_vis_textures(SDL_GPURenderPass* pass, const MeshGraphState& state,
                           SDL_GPUTexture* vis_tex, const MeshBatch& batch) const {
        auto bound = state.samplers;
        std::copy(batch.samplers.begin(), batch.samplers.end(), bound.begin());
        bound[6] = bound.back();
        SDL_BindGPUFragmentSamplers(pass, 0, bound.data(), kMeshTextures + 4U);
        SDL_BindGPUFragmentStorageTextures(pass, 0, &vis_tex, 1);
    }

    void encode_vis_write(FrameBindings& fb, SDL_GPUCommandBuffer* commands, MeshGraphState& state,
                          SDL_GPUTexture* vis_tex, SDL_GPUTexture* depth_tex) {
        if (state.vis_draws.empty() || vis_tex == nullptr || depth_tex == nullptr) {
            return;
        }
        if (!state.vis_counted) {
            stats_.visibility_draws += state.vis_draws.size();
            state.vis_counted = true;
        }
        if (state.small_layout.valid && !state.small_counted) {
            stats_.small_triangle_draws += state.vis_draws.size();
            state.small_counted = true;
        }
        const auto& writer = state.small_layout.valid ? small_.writer : vis_writer_;
        SDL_GPUColorTargetInfo vis_target{};
        vis_target.texture = vis_tex;
        vis_target.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
        vis_target.load_op = SDL_GPU_LOADOP_CLEAR;
        vis_target.store_op = SDL_GPU_STOREOP_STORE;
        vis_target.cycle = fb.first_attachment_write(vis_tex);
        SDL_GPUDepthStencilTargetInfo vis_depth{};
        vis_depth.texture = depth_tex;
        vis_depth.load_op = SDL_GPU_LOADOP_LOAD;
        vis_depth.store_op = SDL_GPU_STOREOP_STORE;
        vis_depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        vis_depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        vis_depth.cycle = false;
        SDL_GPURenderPass* vis_pass = SDL_BeginGPURenderPass(commands, &vis_target, 1, &vis_depth);
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr) {
            graph_probe->visibility_images.push_back(
                native_texture(device_, vis_tex, scene_width_, scene_height_).image);
        }
#endif
        SDL_PushGPUVertexUniformData(commands, 0, &state.camera,
                                     static_cast<std::uint32_t>(sizeof(state.camera)));
        SDL_GPUGraphicsPipeline* bound = nullptr;
        for (const VisDrawEntry& entry : state.vis_draws) {
            const MeshDraw& draw = mesh_draws_[entry.draw_index];
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            SDL_GPUGraphicsPipeline* pipeline =
                writer.pipelines.at(static_cast<std::size_t>(draw.material.cull));
            if (pipeline != bound) {
                SDL_BindGPUGraphicsPipeline(vis_pass, pipeline);
                bound = pipeline;
            }
            const MeshInstanceUniforms instance =
                mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
            const std::uint32_t first_vertex_offset =
                (state.small_layout.valid || backend_ == Backend::D3D12) ? job.vis_index_base : 0U;
            const detail::VisWriteUniforms write_u = detail::make_vis_write_uniforms(
                entry.job_id, job.vis_index_base, first_vertex_offset);
            SDL_PushGPUVertexUniformData(commands, 1, &instance,
                                         static_cast<std::uint32_t>(sizeof(instance)));
            if (state.small_layout.valid) {
                const std::array<std::array<std::uint32_t, 4>, 2> split{
                    write_u.params, {entry.flag_offset, entry.rank_base, scene_width_, 0U}};
                SDL_PushGPUVertexUniformData(commands, 2, split.data(), sizeof(split));
                SDL_BindGPUFragmentStorageBuffers(vis_pass, 0, &small_.keys, 1);
            } else {
                SDL_PushGPUVertexUniformData(commands, 2, &write_u, sizeof(write_u));
            }
            const std::array storage{job.vertices_buf, cluster_indices_.buffer, small_.flags};
            SDL_BindGPUVertexStorageBuffers(vis_pass, 0, storage.data(),
                                            state.small_layout.valid ? 3U : 2U);
            if (state.small_layout.valid) {
                SDL_DrawGPUPrimitivesIndirect(
                    vis_pass, small_.args,
                    static_cast<std::uint32_t>((entry.job_id - 1U) *
                                               sizeof(SDL_GPUIndirectDrawCommand)),
                    1);
            } else {
                SDL_DrawGPUPrimitivesIndirect(vis_pass, cluster_args_.buffer,
                                              job.vis_args_byte_offset, 1);
            }
        }
        if (state.small_layout.valid) {
            merge_small_triangles(commands, vis_pass, state.small_layout);
        }
        SDL_EndGPURenderPass(vis_pass);
    }

    void encode_vis_resolve(SDL_GPUCommandBuffer* commands, const MeshGraphState& state,
                            SDL_GPUTexture* vis_tex, SDL_GPUTexture* normal_tex,
                            SDL_GPUTexture* velocity_tex) const {
        if (state.vis_draws.empty() || vis_tex == nullptr || normal_tex == nullptr) {
            return;
        }
        SDL_GPUGraphicsPipeline* pipeline =
            velocity_tex != nullptr ? vis_resolve_motion_pipeline_ : vis_resolve_pipeline_;
        if (pipeline == nullptr) {
            return;
        }
        std::array<SDL_GPUColorTargetInfo, 2> out{};
        out[0].texture = normal_tex;
        out[0].load_op = SDL_GPU_LOADOP_LOAD;
        out[0].store_op = SDL_GPU_STOREOP_STORE;
        if (velocity_tex != nullptr) {
            out[1].texture = velocity_tex;
            out[1].load_op = SDL_GPU_LOADOP_LOAD;
            out[1].store_op = SDL_GPU_STOREOP_STORE;
        }
        SDL_GPURenderPass* rpass =
            SDL_BeginGPURenderPass(commands, out.data(), velocity_tex != nullptr ? 2 : 1, nullptr);
        SDL_BindGPUGraphicsPipeline(rpass, pipeline);
        SDL_PushGPUFragmentUniformData(commands, 1, state.lights.get(),
                                       static_cast<std::uint32_t>(sizeof(MeshSceneUniforms)));
        SDL_PushGPUFragmentUniformData(commands, 2, state.plan->uniforms.get(),
                                       static_cast<std::uint32_t>(sizeof(MeshShadowUniforms)));
        for (const VisDrawEntry& entry : state.vis_draws) {
            const MeshDraw& draw = mesh_draws_[entry.draw_index];
            const MeshBatch& batch = mesh_batches_[entry.draw_index];
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            const MeshInstanceUniforms instance =
                mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
            const detail::VisPassUniforms pass_u =
                detail::make_vis_pass_uniforms(state.camera, instance, entry.job_id,
                                               job.vis_index_base, scene_width_, scene_height_);
            SDL_PushGPUFragmentUniformData(commands, 0, &state.surfaces[entry.draw_index],
                                           static_cast<std::uint32_t>(sizeof(state.surfaces[0])));
            SDL_PushGPUFragmentUniformData(commands, 3, &pass_u,
                                           static_cast<std::uint32_t>(sizeof(pass_u)));
            const std::array<SDL_GPUBuffer*, 2> storage{job.vertices_buf, cluster_indices_.buffer};
            SDL_BindGPUFragmentStorageBuffers(rpass, 0, storage.data(),
                                              static_cast<std::uint32_t>(storage.size()));
            bind_vis_textures(rpass, state, vis_tex, batch);
            SDL_DrawGPUPrimitives(rpass, 3, 1, 0, 0);
        }
        SDL_EndGPURenderPass(rpass);
    }

    void encode_vis_shaded(SDL_GPUCommandBuffer* commands, const MeshGraphState& state,
                           SDL_GPUTexture* vis_tex, SDL_GPUTexture* target_tex,
                           SDL_GPUGraphicsPipeline* pipeline, bool subsurface_only) const {
        if (state.vis_draws.empty() || vis_tex == nullptr || target_tex == nullptr ||
            pipeline == nullptr) {
            return;
        }
        if (subsurface_only &&
            !std::ranges::any_of(state.vis_draws, [&](const VisDrawEntry& entry) {
                return mesh_batches_[entry.draw_index].subsurface_pipeline != nullptr;
            })) {
            return;
        }
        SDL_GPUColorTargetInfo out{};
        out.texture = target_tex;
        out.load_op = SDL_GPU_LOADOP_LOAD;
        out.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* spass = SDL_BeginGPURenderPass(commands, &out, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(spass, pipeline);
        SDL_PushGPUFragmentUniformData(commands, 1, state.lights.get(),
                                       static_cast<std::uint32_t>(sizeof(MeshSceneUniforms)));
        SDL_PushGPUFragmentUniformData(commands, 2, state.plan->uniforms.get(),
                                       static_cast<std::uint32_t>(sizeof(MeshShadowUniforms)));
        for (const VisDrawEntry& entry : state.vis_draws) {
            const MeshDraw& draw = mesh_draws_[entry.draw_index];
            const MeshBatch& batch = mesh_batches_[entry.draw_index];
            if (subsurface_only && batch.subsurface_pipeline == nullptr) {
                continue;
            }
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            const MeshInstanceUniforms instance =
                mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
            detail::VisPassUniforms pass_u =
                detail::make_vis_pass_uniforms(state.camera, instance, entry.job_id,
                                               job.vis_index_base, scene_width_, scene_height_);
            pass_u.extra[1] = subsurface_only ? 1U : 0U;
            SDL_PushGPUFragmentUniformData(commands, 0, &state.surfaces[entry.draw_index],
                                           static_cast<std::uint32_t>(sizeof(state.surfaces[0])));
            SDL_PushGPUFragmentUniformData(commands, 3, &pass_u,
                                           static_cast<std::uint32_t>(sizeof(pass_u)));
            const std::array<SDL_GPUBuffer*, 8> storage{
                cluster_lights_.buffer,     cluster_cells_.buffer,
                probe_buffer_.buffer,       decal_buffer_.buffer,
                decal_atlas_buffer_.buffer, state.fog != nullptr ? state.fog->fog : no_fog_,
                job.vertices_buf,           cluster_indices_.buffer};
            SDL_BindGPUFragmentStorageBuffers(spass, 0, storage.data(),
                                              static_cast<std::uint32_t>(storage.size()));
            bind_vis_textures(spass, state, vis_tex, batch);
            SDL_DrawGPUPrimitives(spass, 3, 1, 0, 0);
        }
        SDL_EndGPURenderPass(spass);
    }

    void encode_vis_mesh_blend(SDL_GPUCommandBuffer* commands, const MeshGraphState& state,
                               SDL_GPUTexture* vis_tex, SDL_GPUTexture* slot_tex) const {
        if (state.vis_draws.empty() || vis_tex == nullptr || slot_tex == nullptr ||
            vis_mesh_blend_pipeline_ == nullptr) {
            return;
        }
        const bool any = std::ranges::any_of(state.vis_draws, [&](const VisDrawEntry& entry) {
            return mesh_batches_[entry.draw_index].blend_slot != 0;
        });
        if (!any) {
            return;
        }
        SDL_GPUColorTargetInfo out{};
        out.texture = slot_tex;
        out.load_op = SDL_GPU_LOADOP_LOAD;
        out.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* bpass = SDL_BeginGPURenderPass(commands, &out, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(bpass, vis_mesh_blend_pipeline_);
        SDL_PushGPUFragmentUniformData(commands, 1, state.lights.get(),
                                       static_cast<std::uint32_t>(sizeof(MeshSceneUniforms)));
        SDL_PushGPUFragmentUniformData(commands, 2, state.plan->uniforms.get(),
                                       static_cast<std::uint32_t>(sizeof(MeshShadowUniforms)));
        for (const VisDrawEntry& entry : state.vis_draws) {
            const MeshDraw& draw = mesh_draws_[entry.draw_index];
            const MeshBatch& batch = mesh_batches_[entry.draw_index];
            if (batch.blend_slot == 0) {
                continue;
            }
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            const MeshInstanceUniforms instance =
                mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
            const detail::VisPassUniforms pass_u = detail::make_vis_pass_uniforms(
                state.camera, instance, entry.job_id, job.vis_index_base, scene_width_,
                scene_height_, batch.blend_slot);
            SDL_PushGPUFragmentUniformData(commands, 0, &state.surfaces[entry.draw_index],
                                           static_cast<std::uint32_t>(sizeof(state.surfaces[0])));
            SDL_PushGPUFragmentUniformData(commands, 3, &pass_u,
                                           static_cast<std::uint32_t>(sizeof(pass_u)));
            bind_vis_textures(bpass, state, vis_tex, batch);
            SDL_DrawGPUPrimitives(bpass, 3, 1, 0, 0);
        }
        SDL_EndGPURenderPass(bpass);
    }

    void add_vis_write_passes(FrameBindings& fb, SDL_GPUCommandBuffer* commands,
                              const std::shared_ptr<MeshGraphState>& st,
                              detail::GraphResource depth_res, const std::string& prefix) {
        if (st->vis_draws.empty() || st->vis_buffer_res == kNoResource) {
            return;
        }
        if (st->small_layout.valid) {
            fb.graph.add_pass({.name = prefix + "_small_clear",
                               .kind = detail::GraphPassKind::Compute,
                               .reads = {},
                               .writes = {fb.small_keys, fb.small_args}},
                              [this, commands, st](const detail::GraphContext&) {
                                  clear_small_triangles(commands, st->vis_draws);
                              });
            fb.graph.add_pass({.name = prefix + "_small_raster",
                               .kind = detail::GraphPassKind::Compute,
                               .reads = {fb.cluster_geometry, fb.cluster_args},
                               .writes = {fb.small_keys, fb.small_flags, fb.small_args}},
                              [this, commands, st](const detail::GraphContext&) {
                                  dispatch_small_triangles(commands, st->camera.view_projection,
                                                           st->vis_draws);
                              });
        }
        std::vector<detail::GraphResource> vis_reads = fb.mesh_inputs;
        vis_reads.push_back(depth_res);
        if (st->small_layout.valid) {
            vis_reads.push_back(fb.small_keys);
            vis_reads.push_back(fb.small_flags);
            vis_reads.push_back(fb.small_args);
        }
        fb.graph.add_pass({.name = prefix + "_vis_write",
                           .kind = detail::GraphPassKind::Render,
                           .reads = std::move(vis_reads),
                           .writes = {st->vis_buffer_res, depth_res}},
                          [this, &fb, commands, st, depth_res](const detail::GraphContext&) {
                              encode_vis_write(fb, commands, *st, fb.tex(st->vis_buffer_res),
                                               fb.tex(depth_res));
                          });
    }

    void encode_mesh_batches(SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                             MeshGraphState& state, SDL_GPURenderPass* pass, Draws draws) {
        const bool prepass = draws == Draws::Prepass;
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr && (prepass || draws == Draws::Opaque || draws == Draws::All)) {
            auto* attachment = prepass ? active_targets_.prepass_depth : active_targets_.depth;
            void*& native = prepass ? graph_probe->prepass_depth : graph_probe->scene_depth;
            if (attachment != nullptr) {
                native = native_texture(device_, attachment, scene_width_, scene_height_).image;
            }
            if (!prepass && scene.method == RenderMethod::ForwardPlus) {
                graph_probe->world_images.push_back(
                    native_texture(device_, world_texture(scene), scene_width_, scene_height_)
                        .image);
            }
        }
#endif
        const bool slots = draws == Draws::MeshBlend;
        SDL_PushGPUVertexUniformData(commands, 0, &state.camera,
                                     static_cast<std::uint32_t>(sizeof(state.camera)));
        SDL_PushGPUFragmentUniformData(commands, 1, state.lights.get(),
                                       static_cast<std::uint32_t>(sizeof(MeshSceneUniforms)));
        SDL_PushGPUFragmentUniformData(commands, 2, state.plan->uniforms.get(),
                                       static_cast<std::uint32_t>(sizeof(MeshShadowUniforms)));
        const std::size_t bound_samplers =
            state.clustered && !prepass && !slots ? kMeshTextures + 5 : kMeshTextures + 3;
        SDL_GPUGraphicsPipeline* bound = nullptr;
        for (std::size_t r = 0; r < state.camera_run_count; ++r) {
            const std::size_t i = state.order[state.all_runs[r].first];
            const MeshDraw& draw = mesh_draws_[i];
            const MeshBatch& batch = mesh_batches_[i];
            SDL_GPUGraphicsPipeline* pipeline = batch.pipeline;
            if (prepass) {
                pipeline = batch.normal_pipeline;
            } else if (draws == Draws::Subsurface) {
                pipeline = batch.subsurface_pipeline;
            } else if (slots) {
                pipeline = batch.blend_slot != 0 ? batch.blend_pipeline : nullptr;
            }
            const bool blended = draw.material.transparency == Transparency::Alpha;
            const bool clustered_draw = batch.cluster_job != kNoClusterJob;
            const bool vis_draw = clustered_draw && !state.vis_draws.empty() &&
                                  cluster_jobs_[batch.cluster_job].vis_job_id != 0U;
            if (draw.shadows == ShadowCasting::ShadowsOnly || pipeline == nullptr ||
                (clustered_draw && !cluster_cull_ready_) ||
                (vis_draw && (prepass || draws == Draws::Opaque || draws == Draws::Subsurface ||
                              draws == Draws::MeshBlend || draws == Draws::All)) ||
                (draws == Draws::Opaque && blended) || (draws == Draws::Blended && !blended)) {
                continue;
            }
            if (pipeline != bound) {
                SDL_BindGPUGraphicsPipeline(pass, pipeline);
                bound = pipeline;
            }
            const CullRun& run = state.all_runs[r];
            const bool use_game_vertex =
                game_vertex(draw.material) && draws != Draws::Subsurface && !slots;
            if (use_game_vertex) {
                const MeshInstanceUniforms instance =
                    mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
                SDL_PushGPUVertexUniformData(commands, 1, &instance,
                                             static_cast<std::uint32_t>(sizeof(instance)));
            } else {
                const std::array instances{scene_instances_.buffer, cull_outputs_.buffer};
                SDL_BindGPUVertexStorageBuffers(pass, 0, instances.data(),
                                                static_cast<std::uint32_t>(instances.size()));
            }
            if (slots) {
                MeshSurfaceUniforms surface = state.surfaces[i];
                if (draw.material.shader != ShaderId::None) {
                    surface.options[0] &= ~(kMeshAlphaScissor | kMeshAlphaHash);
                    surface.options[3] = 0;
                }
                SDL_PushGPUFragmentUniformData(commands, 0, &surface,
                                               static_cast<std::uint32_t>(sizeof(surface)));
                const MeshBlendIdUniforms slot{.slot = {batch.blend_slot, 0, 0, 0}};
                SDL_PushGPUFragmentUniformData(commands, 3, &slot,
                                               static_cast<std::uint32_t>(sizeof(slot)));
            } else {
                SDL_PushGPUFragmentUniformData(
                    commands, 0, &state.surfaces[i],
                    static_cast<std::uint32_t>(sizeof(state.surfaces[i])));
            }
            if (draw.material.shader != ShaderId::None && !slots) {
                const SpatialUniforms game =
                    spatial_uniforms(scene, draw.transform, draw.material, scene_width_,
                                     scene_height_, draw.previous);
                SDL_PushGPUFragmentUniformData(commands, 3, &game,
                                               static_cast<std::uint32_t>(sizeof(game)));
                if (game_vertex(draw.material)) {
                    SDL_PushGPUVertexUniformData(commands, 2, &game,
                                                 static_cast<std::uint32_t>(sizeof(game)));
                    SDL_BindGPUVertexSamplers(pass, 0, batch.samplers.data(),
                                              kSpatialShaderTextures);
                }
            }
            const std::array vertices{
                SDL_GPUBufferBinding{.buffer = batch.vertices, .offset = 0},
                SDL_GPUBufferBinding{.buffer = batch.previous_vertices, .offset = 0}};
            SDL_BindGPUVertexBuffers(pass, 0, vertices.data(), prepass && state.motion ? 2 : 1);
            const SDL_GPUBufferBinding indices{
                .buffer = clustered_draw ? cluster_indices_.buffer : batch.indices, .offset = 0};
            SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            std::copy(batch.samplers.begin(), batch.samplers.end(), state.samplers.begin());
            SDL_BindGPUFragmentSamplers(pass, 0, state.samplers.data(),
                                        static_cast<std::uint32_t>(bound_samplers));
            if (clustered_draw) {
                if (!use_game_vertex) {
                    const InstanceBaseUniforms base{
                        .base = {state.list_at + run.list_offset, 0, 0, 0}};
                    SDL_PushGPUVertexUniformData(commands, 1, &base,
                                                 static_cast<std::uint32_t>(sizeof(base)));
                }
                const ClusterCullJob& job = cluster_jobs_[batch.cluster_job];
                SDL_DrawGPUIndexedPrimitivesIndirect(pass, cluster_args_.buffer,
                                                     job.vis_args_byte_offset, 1);
            } else {
                for (std::uint32_t l = 0; l < run.lod_count; ++l) {
                    if (!use_game_vertex) {
                        const InstanceBaseUniforms base{
                            .base = {state.list_at + run.list_offset + (l * run.count), 0, 0, 0}};
                        SDL_PushGPUVertexUniformData(commands, 1, &base,
                                                     static_cast<std::uint32_t>(sizeof(base)));
                    }
                    SDL_DrawGPUIndexedPrimitivesIndirect(
                        pass, cull_outputs_.buffer,
                        static_cast<std::uint32_t>((std::size_t{run.arg_offset} + l) *
                                                   kCullArgsWords * sizeof(std::uint32_t)),
                        1);
                }
            }
        }
    }

    void add_mesh_inputs(FrameBindings& fb, SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                         HzbHistory* hzb, bool hzb_can_commit, bool cluster_pass2_ran) {
        if (hzb_can_commit) {
            fb.hzb_current = fb.import("hzb_current", nullptr);
        }
        if (!cluster_jobs_.empty()) {
            fb.cluster_geometry = fb.import("cluster_geometry", nullptr);
            fb.mesh_inputs.push_back(fb.cluster_geometry);
            std::vector<GraphResource> reads{fb.cluster_geometry};
            if (cluster_pass2_ran && hzb_can_commit) {
                fb.hzb_previous = fb.import("hzb_previous", nullptr);
                reads.push_back(fb.hzb_previous);
            }
            fb.cluster_args = fb.import("cluster_args", nullptr);
            fb.mesh_inputs.push_back(fb.cluster_args);
            fb.graph.add_pass({.name = "cluster_cull",
                               .kind = cluster_cull_pipeline_ != nullptr ? GraphPassKind::Compute
                                                                         : GraphPassKind::Copy,
                               .reads = std::move(reads),
                               .writes = {fb.cluster_args, fb.import("cluster_feedback", nullptr)}},
                              [this, &fb, commands, hzb](const GraphContext&) {
                                  fb.status = run_cluster_cull(commands, hzb);
                              });
            if (!cluster_shadow_jobs_.empty()) {
                fb.cluster_shadow_args = fb.import("cluster_shadow_args", nullptr);
                fb.graph.add_pass(
                    {.name = "cluster_shadow_cull",
                     .kind = cluster_cull_pipeline_ != nullptr ? GraphPassKind::Compute
                                                               : GraphPassKind::Copy,
                     .reads = {fb.cluster_geometry},
                     .writes = {fb.cluster_shadow_args, fb.import("cluster_feedback", nullptr)}},
                    [this, commands](const GraphContext&) { run_cluster_shadow_cull(commands); });
            }
        }
        if (active_mesh_passes_.cull_ready) {
            fb.mesh_draws = fb.import("mesh_draws", nullptr);
            fb.mesh_inputs.push_back(fb.mesh_draws);
        }
        if (radiance_used(scene) || radiance_draws_) {
            const auto filtered = fb.import("radiance", radiance_.filtered);
            if (radiance_draws_) {
                const auto raw = fb.import("radiance_raw", radiance_.raw);
                const auto source =
                    fb.import("radiance_source", binding(radiance_texture(scene), true).texture);
                fb.graph.add_pass({.name = "radiance",
                                   .kind = GraphPassKind::Render,
                                   .reads = {source, raw, filtered},
                                   .writes = {raw, filtered}},
                                  [this, commands, &scene](const GraphContext&) {
                                      draw_radiance(commands, scene);
                                  });
            }
            fb.mesh_inputs.push_back(filtered);
        }
    }

    void add_shadow_pass(FrameBindings& fb, SDL_GPUCommandBuffer* commands,
                         const std::shared_ptr<MeshGraphState>& st,
                         std::vector<ShadowRunRange> shadow_ranges,
                         std::vector<std::vector<std::size_t>> direct_shadow_draws) {
        if (st->plan != nullptr && !st->plan->passes.empty()) {
            std::vector<GraphResource> atlases;
            if (st->plan->directional_size != 0) {
                atlases.push_back(fb.import("directional_shadows", shadow_atlases_[0].texture));
            }
            if (st->plan->positional_size != 0) {
                atlases.push_back(fb.import("positional_shadows", shadow_atlases_[1].texture));
            }
            auto reads = fb.mesh_inputs;
            if (fb.cluster_shadow_args != kNoResource) {
                reads.push_back(fb.cluster_shadow_args);
            }
            fb.graph.add_pass({.name = "shadows",
                               .kind = GraphPassKind::Render,
                               .reads = std::move(reads),
                               .writes = atlases},
                              [this, commands, st, ranges = std::move(shadow_ranges),
                               direct = std::move(direct_shadow_draws)](const GraphContext&) {
                                  draw_shadows(commands, *st->plan, ranges, direct, st->order,
                                               st->all_runs, st->surfaces, st->list_at,
                                               active_mesh_passes_.cull_ready);
                              });
            fb.mesh_inputs.insert(fb.mesh_inputs.end(), atlases.begin(), atlases.end());
        }
    }

    void add_fog_pass(FrameBindings& fb, SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                      const std::shared_ptr<MeshGraphState>& st) {
        if (st->fog != nullptr) {
            const auto history = fb.import("fog_history", nullptr);
            auto reads = fb.mesh_inputs;
            reads.push_back(history);
            fb.graph.add_pass({.name = "volumetric_fog",
                               .kind = GraphPassKind::Compute,
                               .reads = std::move(reads),
                               .writes = {history}},
                              [this, commands, &scene, st](const GraphContext&) {
                                  draw_volumetric_fog(commands, scene, *st->lights, *st->plan,
                                                      *st->fog);
                              });
            fb.fog = history;
            fb.mesh_inputs.push_back(history);
        }
    }

    void add_hzb_retest(FrameBindings& fb, SDL_GPUCommandBuffer* commands, HzbHistory& history,
                        GraphResource depth, const Mat4& projection, bool cluster_pass2_ran,
                        bool ordinary_pass2_ran, const MeshCullPass2State& ordinary_state) {
        std::vector<GraphResource> reads{depth};
        std::vector<GraphResource> writes{fb.hzb_current};
        if (cluster_pass2_ran && fb.cluster_args != kNoResource) {
            reads.push_back(fb.cluster_geometry);
            reads.push_back(fb.cluster_args);
            writes.push_back(fb.cluster_args);
        }
        if (ordinary_pass2_ran && fb.mesh_draws != kNoResource) {
            reads.push_back(fb.mesh_draws);
            writes.push_back(fb.mesh_draws);
        }
        fb.graph.add_pass({.name = "hzb_retest",
                           .kind = GraphPassKind::Compute,
                           .reads = std::move(reads),
                           .writes = std::move(writes)},
                          [this, &fb, commands, &history, depth, projection, cluster_pass2_ran,
                           ordinary_pass2_ran, ordinary_state](const GraphContext&) {
                              run_hzb_pass2(commands, history, fb.tex(depth), projection,
                                            cluster_pass2_ran, ordinary_pass2_ran, ordinary_state);
                          });
    }

    void add_hzb_commit(FrameBindings& fb, SDL_GPUCommandBuffer* commands, HzbHistory& history,
                        GraphResource depth, const Mat4& projection, bool cycle) {
        fb.graph.add_pass(
            {.name = "hzb_commit",
             .kind = GraphPassKind::Compute,
             .reads = {depth},
             .writes = {fb.hzb_current}},
            [this, &fb, commands, &history, depth, projection, cycle](const GraphContext&) {
                commit_hzb(commands, history, fb.tex(depth), projection,
                           frame_.scene->hzb_origin_revision, cycle);
            });
    }

    Result<void> prepare_mesh_pass_runs(const Scene3D& scene, bool clustered,
                                        std::vector<std::size_t>& order,
                                        std::vector<CullRun>& all_runs,
                                        std::vector<MeshPassOverrideInstance>& override_instances) {
        if (uses_effects(scene) && !scene.mesh_passes.empty()) {
            active_mesh_passes_.plans.resize(scene.mesh_passes.size());
            const SDL_GPUTextureFormat screen_fmt = world_format(scene, frame_format_);
            const auto same_pass_draw = [&](const MeshPassDraw& a, const MeshPassDraw& b) {
                if (a.cluster_job != kNoClusterJob || b.cluster_job != kNoClusterJob ||
                    a.has_game_shader || b.has_game_shader) {
                    return false;
                }
                const MeshBatch& p = mesh_batches_[a.source_index];
                const MeshBatch& q = mesh_batches_[b.source_index];
                const auto same_sampler = [](const SDL_GPUTextureSamplerBinding& u,
                                             const SDL_GPUTextureSamplerBinding& v) {
                    return u.texture == v.texture && u.sampler == v.sampler;
                };
                return p.vertices == q.vertices && p.indices == q.indices &&
                       p.range.first == q.range.first && p.range.count == q.range.count &&
                       a.pipeline == b.pipeline &&
                       std::ranges::equal(a.samplers, b.samplers, same_sampler) &&
                       std::ranges::equal(
                           std::as_bytes(std::span<const MeshSurfaceUniforms>(&a.surface, 1)),
                           std::as_bytes(std::span<const MeshSurfaceUniforms>(&b.surface, 1)));
            };
            for (std::size_t mp_idx = 0; mp_idx < scene.mesh_passes.size(); ++mp_idx) {
                const MeshPass3D& mp = scene.mesh_passes[mp_idx];
                const bool has_depth = mp.depth_test || mp.depth_write;
                const SDL_GPUTextureFormat target_fmt =
                    mp.output == kCompositorOutputScreen
                        ? screen_fmt
                        : compositor_gpu_format(
                              scene.effect_textures.at(static_cast<std::size_t>(mp.output)).format);
                std::vector<MeshDraw> effective_draws;
                std::vector<MeshPassDraw> pass_draws;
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
                    auto pipe =
                        mesh_pipeline_for(target_fmt, effective.material, clustered, mp.depth_test,
                                          mp.depth_write, mp.depth_compare, has_depth);
                    if (!pipe) {
                        return pipe.error();
                    }
                    MeshPassDraw entry;
                    entry.source_index = i;
                    entry.cluster_job = mesh_batches_[i].cluster_job;
                    entry.effective_material = effective.material;
                    entry.surface = surface_uniforms(effective);
                    entry.pipeline = pipe.value();
                    entry.has_game_shader = effective.material.shader != ShaderId::None;
                    entry.has_game_vertex = game_vertex(effective.material);
                    if (mp.override_material.has_value()) {
                        const std::array<MaterialTexture, kMeshTextures> slots =
                            mesh_texture_slots(effective.material);
                        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
                            entry.samplers.at(slot) =
                                binding(slots.at(slot).texture, slots.at(slot).repeat);
                        }
                    } else {
                        entry.samplers = mesh_batches_[i].samplers;
                    }
                    if (mp.override_material.has_value() &&
                        detail::mesh_pass_needs_override_instance(draw.material, effective.material,
                                                                  !entry.has_game_vertex)) {
                        entry.instance_index = mesh_draws_.size() + override_instances.size();
                        override_instances.push_back(
                            {.source_index = i, .material = effective.material});
                    } else {
                        entry.instance_index = i;
                    }
                    effective_draws.push_back(effective);
                    pass_draws.push_back(entry);
                }
                if (pass_draws.empty()) {
                    continue;
                }
                const std::vector<std::size_t> local_order = mesh_draw_order(
                    std::span<const MeshDraw>(effective_draws), scene, [&](std::size_t at) {
                        return mesh_batches_[pass_draws[at].source_index].bounds;
                    });
                MeshPassPlan& plan_out = active_mesh_passes_.plans[mp_idx];
                plan_out.draws.reserve(pass_draws.size());
                plan_out.order.reserve(local_order.size());
                std::vector<std::size_t> pass_instance_order;
                pass_instance_order.reserve(local_order.size());
                for (const std::size_t local : local_order) {
                    const std::size_t draw_pos = plan_out.draws.size();
                    pass_instance_order.push_back(pass_draws[local].instance_index);
                    plan_out.order.push_back(draw_pos);
                    plan_out.draws.push_back(pass_draws[local]);
                }
                const auto base_order = static_cast<std::uint32_t>(order.size());
                const auto base_run = static_cast<std::uint32_t>(all_runs.size());
                const std::vector<CullRun> pass_runs = cull_runs(
                    plan_out.order,
                    [&](std::size_t a, std::size_t b) {
                        return same_pass_draw(plan_out.draws[a], plan_out.draws[b]);
                    },
                    0);
                for (CullRun run : pass_runs) {
                    run.first += base_order;
                    all_runs.push_back(run);
                }
                order.insert(order.end(), pass_instance_order.begin(), pass_instance_order.end());
                plan_out.run_first = base_run;
                plan_out.run_count = static_cast<std::uint32_t>(pass_runs.size());
            }
        }
        return {};
    }

    void prepare_visibility_passes(FrameBindings& fb, MeshGraphState& st, const Scene3D& scene,
                                   PostSize render_size, bool has_prepass) {
        if (st.plan != nullptr && vis_buffer_supported_ && !vis_pipelines_failed_ && st.clustered &&
            !cluster_jobs_.empty()) {
            for (std::size_t r = 0; r < st.camera_run_count; ++r) {
                const std::size_t i = st.order[st.all_runs[r].first];
                const MeshDraw& draw = mesh_draws_[i];
                const MeshBatch& batch = mesh_batches_[i];
                if (batch.cluster_job == kNoClusterJob) {
                    continue;
                }
                if (!detail::is_visibility_eligible(scene, draw, true)) {
                    continue;
                }
                st.vis_draws.push_back(
                    {.draw_index = i,
                     .job_index = batch.cluster_job,
                     .job_id = static_cast<std::uint32_t>(st.vis_draws.size() + 1U)});
            }
            if (!st.vis_draws.empty()) {
                Result<void> ready = ensure_vis_write_pipelines(vis_writer_, false);
                if (ready && has_prepass) {
                    auto rp = vis_resolve_pipeline_for(st.motion);
                    if (!rp) {
                        ready = rp.error();
                    }
                }
                if (ready) {
                    auto mp = vis_material_pipeline_for(world_format(scene, frame_format_));
                    if (!mp) {
                        ready = mp.error();
                    } else {
                        st.vis_material_pipeline = mp.value();
                    }
                }
                if (ready && std::ranges::any_of(st.vis_draws, [&](const VisDrawEntry& entry) {
                        return mesh_batches_[entry.draw_index].subsurface_pipeline != nullptr;
                    })) {
                    auto sp = vis_material_pipeline_for(kHdrFormat);
                    if (!sp) {
                        ready = sp.error();
                    } else {
                        st.vis_subsurface_pipeline = sp.value();
                    }
                }
                if (ready && std::ranges::any_of(st.vis_draws, [&](const VisDrawEntry& entry) {
                        return mesh_batches_[entry.draw_index].blend_slot != 0;
                    })) {
                    auto bp = vis_mesh_blend_pipeline_for();
                    if (!bp) {
                        ready = bp.error();
                    }
                }
                const auto shape =
                    color_shape(kVisBufferFormat, render_size,
                                SDL_GPUTextureFormatTexelBlockSize(kVisBufferFormat));
                const bool pipelines_ready = ready.ok();
                if (pipelines_ready) {
                    ready = transient_pool_.prepare(shape, [this](const detail::GraphShape& desc) {
                        return make_graph_texture(desc);
                    });
                }
                if (ready) {
                    for (const VisDrawEntry& entry : st.vis_draws) {
                        cluster_jobs_[entry.job_index].vis_job_id = entry.job_id;
                    }
                    st.vis_buffer_res = fb.transient("vis_buffer", shape);
                } else {
                    vis_pipelines_failed_ = !pipelines_ready;
                    st.vis_draws.clear();
                    st.vis_material_pipeline = nullptr;
                    st.vis_subsurface_pipeline = nullptr;
                    if (vis_pipelines_failed_) {
                        release_vis_resources();
                    }
                    log::warn("visibility buffer setup failed; using forward clustered path",
                              {{"error", ready.error().message}});
                }
            }
        }
        st.small_layout = prepare_small_triangles(st.vis_draws);
        if (st.small_layout.valid) {
            fb.small_keys = fb.import("small_triangle_keys", nullptr);
            fb.small_flags = fb.import("small_triangle_flags", nullptr);
            fb.small_args = fb.import("small_triangle_args", nullptr);
        }
    }

    Result<void>
    build_mesh_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                      const ShadowPlan* plan, detail::GraphResource scene_world_res,
                      detail::GraphResource upscale_world_res, detail::GraphResource depth_res,
                      detail::GraphResource screen_res, detail::GraphResource& out_motion_res) {
        TaaHistory* taa =
            plan != nullptr && uses_taa(scene) ? find_taa_history(frame_.target) : nullptr;
        Fsr2Frames* fsr2 = uses_fsr2(scene) ? find_fsr2_frames(frame_.target) : nullptr;
        if ((plan != nullptr && uses_taa(scene) &&
             (taa == nullptr || taa->velocity.at(1 - taa->last) == nullptr)) ||
            (uses_fsr2(scene) && fsr2 == nullptr)) {
            return make_error(ErrorCode::PlatformFailure,
                              "missing temporal resources for the active target");
        }
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        std::array<float, 2> jitter{};
        MeshCameraUniforms camera = mesh_camera_uniforms(scene);
        if (taa != nullptr) {
            jitter = taa_jitter(taa->frames, scene_width_, scene_height_);
            camera = taa_camera_uniforms(scene, jitter,
                                         taa->primed ? taa->view_projection : view_projection);
        } else if (fsr2 != nullptr) {
            const std::uint32_t phases = fsr2_phase_count(scene_width_, frame_width_);
            fsr2->clock.advance(phases);
            jitter = camera_jitter(fsr2->clock.frames, phases, scene_width_, scene_height_);
            camera = taa_camera_uniforms(
                scene, jitter, fsr2->clock.frames == 0 ? view_projection : fsr2->view_projection);
        }
        GenerationFrames* generation =
            plan != nullptr && uses_frame_generation(scene, frame_.target)
                ? find_generation_frames(frame_.target)
                : nullptr;
        MotionBlurFrames* blur = plan != nullptr && uses_motion_blur(scene) && taa == nullptr &&
                                         fsr2 == nullptr && generation == nullptr
                                     ? find_motion_blur_frames(frame_.target)
                                     : nullptr;
        Mat4 previous = view_projection;
        if (taa != nullptr) {
            previous = taa->primed ? taa->view_projection : view_projection;
        } else if (fsr2 != nullptr) {
            previous = fsr2->clock.frames == 0 ? view_projection : fsr2->view_projection;
        } else if (generation != nullptr) {
            previous = generation->primed ? generation->view_projection : view_projection;
            camera = taa_camera_uniforms(scene, {0.0F, 0.0F}, previous);
        } else if (blur != nullptr) {
            previous = blur->primed ? blur->view_projection : view_projection;
            camera = taa_camera_uniforms(scene, {0.0F, 0.0F}, previous);
        }
        const bool motion = plan != nullptr && (taa != nullptr || fsr2 != nullptr ||
                                                generation != nullptr || blur != nullptr);
        const bool traced = plan != nullptr && traced_;
        const bool sdfgi = plan != nullptr && uses_sdfgi(scene) && !path_traced_ &&
                           find_sdfgi_frames(frame_.target) != nullptr;
        const bool target_alive =
            frame_.target == TextureId::None || textures_.contains(frame_.target);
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
        const bool any_hzb_eligible = any_cluster_hzb_eligible || any_ordinary_hzb_eligible;
        HzbHistory* hzb = nullptr;
        if (!scene.capture) {
            if (plan == nullptr || path_traced_ || traced || sdfgi || uses_sdfgi(scene) ||
                scene.path_trace.has_value() || traces_rays(scene) || !target_alive ||
                !any_hzb_eligible) {
                forget_hzb_history(frame_.target);
            } else {
                hzb = prepare_hzb_history(frame_.target, scene_width_, scene_height_);
                if (hzb != nullptr && hzb->primed &&
                    hzb->origin_revision != scene.hzb_origin_revision) {
                    hzb->primed = false;
                }
            }
        }
        const bool clustered = scene.method == RenderMethod::ForwardPlus;
        MeshBlendTable blend_table;
        bool blending = false;
        std::vector<std::size_t> order;
        std::size_t camera_order_count = 0;
        std::vector<MeshSurfaceUniforms> surfaces;
        std::vector<CullRun> all_runs;
        std::vector<MeshPassOverrideInstance> override_instances;
        std::vector<ShadowRunRange> shadow_ranges;
        std::vector<std::vector<std::size_t>> direct_shadow_draws;
        std::uint32_t camera_run_count = 0;
        std::uint32_t pass_count = 1;
        std::uint32_t total_args = 0;
        bool cull_ready = false;
        MeshCullPass2State ordinary_cull_pass2;
        active_mesh_passes_.plans.clear();
        active_mesh_passes_.runs.clear();
        active_mesh_passes_.cull_ready = false;
        active_mesh_passes_.shadow_plan = plan;
        active_mesh_passes_.clustered = clustered;
        active_mesh_passes_.camera = camera;
        if (plan != nullptr) {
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
            const std::vector<std::size_t> camera_local = mesh_draw_order(
                std::span<const MeshDraw>(camera_draws), scene,
                [&](std::size_t at) { return mesh_batches_[camera_indices[at]].bounds; });
            order.reserve(camera_local.size());
            for (const std::size_t local : camera_local) {
                order.push_back(camera_indices[local]);
            }
            camera_order_count = order.size();
            if (!mesh_draws_.empty()) {
                surfaces.reserve(mesh_draws_.size());
                for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                    surfaces.push_back(surface_uniforms_for(i));
                }
                if (clustered && uses_mesh_blend(scene)) {
                    std::vector<MeshBlendDraw> blend_draws;
                    std::vector<std::size_t> blend_at;
                    for (const std::size_t i : order) {
                        const MeshBatch& batch = mesh_batches_[i];
                        const MeshDraw& draw = mesh_draws_[i];
                        if (batch.blend_pipeline != nullptr &&
                            draw.shadows != ShadowCasting::ShadowsOnly) {
                            blend_draws.push_back(mesh_blend_draw(draw.material, batch.bounds.low,
                                                                  batch.bounds.high,
                                                                  draw.transform));
                            blend_at.push_back(i);
                        }
                    }
                    blend_table = mesh_blend_table(blend_draws);
                    for (std::size_t d = 0; d < blend_at.size(); ++d) {
                        mesh_batches_[blend_at[d]].blend_slot = blend_table.slots[d];
                        blending = blending || blend_table.slots[d] != 0;
                    }
                }
                all_runs = cull_runs(
                    order, [&](std::size_t a, std::size_t b) { return same_run(a, b, surfaces); },
                    0);
                camera_run_count = static_cast<std::uint32_t>(all_runs.size());
                if (auto prepared = prepare_mesh_pass_runs(scene, clustered, order, all_runs,
                                                           override_instances);
                    !prepared) {
                    return prepared;
                }
                pass_count = static_cast<std::uint32_t>(1 + plan->passes.size());
                shadow_ranges.resize(plan->passes.size());
                direct_shadow_draws.resize(plan->passes.size());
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
                            direct_shadow_draws[p].push_back(i);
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
                        const auto key_a =
                            std::tuple{static_cast<std::uint64_t>(mesh_draws_[a].mesh),
                                       addr(batch_a.vertices), addr(batch_a.indices)};
                        const auto key_b =
                            std::tuple{static_cast<std::uint64_t>(mesh_draws_[b].mesh),
                                       addr(batch_b.vertices), addr(batch_b.indices)};
                        if (key_a != key_b) {
                            return key_a < key_b;
                        }
                        if (!scissor_a) {
                            return a < b;
                        }
                        const auto tex_a = std::tuple{addr(batch_a.samplers[0].texture),
                                                      addr(batch_a.samplers[0].sampler)};
                        const auto tex_b = std::tuple{addr(batch_b.samplers[0].texture),
                                                      addr(batch_b.samplers[0].sampler)};
                        if (tex_a != tex_b) {
                            return tex_a < tex_b;
                        }
                        const auto surface_a =
                            std::tuple{slash::bit_cast<std::uint32_t>(surfaces[a].albedo[3]),
                                       surfaces[a].options[0], surfaces[a].options[1]};
                        const auto surface_b =
                            std::tuple{slash::bit_cast<std::uint32_t>(surfaces[b].albedo[3]),
                                       surfaces[b].options[0], surfaces[b].options[1]};
                        return surface_a != surface_b ? surface_a < surface_b : a < b;
                    });
                    const auto base_order = static_cast<std::uint32_t>(order.size());
                    const auto base_run = static_cast<std::uint32_t>(all_runs.size());
                    const std::vector<CullRun> pass_runs = cull_runs(
                        shadow_order,
                        [&](std::size_t a, std::size_t b) {
                            return same_shadow_run(pass, a, b, surfaces);
                        },
                        static_cast<std::uint32_t>(1 + p));
                    for (CullRun run : pass_runs) {
                        run.first += base_order;
                        all_runs.push_back(run);
                    }
                    order.insert(order.end(), shadow_order.begin(), shadow_order.end());
                    shadow_ranges[p] = {.first = base_run,
                                        .count = static_cast<std::uint32_t>(pass_runs.size())};
                }
                if (!all_runs.empty()) {
                    if (auto made =
                            cull_meshes(commands, scene, view_projection, plan, order, all_runs,
                                        camera_run_count, hzb, any_ordinary_hzb_eligible,
                                        total_args, ordinary_cull_pass2, override_instances);
                        !made) {
                        return made;
                    }
                    cull_ready = true;
                }
            }
            const auto total_cull_draws =
                static_cast<std::uint32_t>(mesh_draws_.size() + override_instances.size());
            const auto list_at = cull_list_at(total_cull_draws, pass_count, total_args);
            active_mesh_passes_.list_at = list_at;
            active_mesh_passes_.runs = all_runs;
            active_mesh_passes_.cull_ready = cull_ready;
        }
        prepare_cluster_pipeline();
        const bool cluster_pass2_ran = hzb != nullptr && cluster_cull_pipeline_ != nullptr &&
                                       any_cluster_hzb_eligible && hzb->primed &&
                                       hzb->buffers.at(hzb->last) != nullptr;
        const bool ordinary_pass2_ran = hzb != nullptr && ordinary_cull_pass2.ran;
        const bool any_pass2_ran = cluster_pass2_ran || ordinary_pass2_ran;
        const bool hzb_can_commit =
            hzb != nullptr && hzb_pipeline_ != nullptr &&
            ((cluster_cull_pipeline_ != nullptr && any_cluster_hzb_eligible) ||
             (cull_ready && cull_pipeline_ != nullptr && any_ordinary_hzb_eligible));
        const auto lights = std::make_shared<MeshSceneUniforms>(mesh_scene_uniforms(scene));
        if (clustered) {
            set_cluster_uniforms(*lights, clusters_, &decal_atlas_.atlas(), scene.decals.filter);
        }
        const bool ssao = plan != nullptr && uses_ssao(scene);
        const bool traced_reflections = traced && ray_reflection(scene).has_value();
        const bool ssr = plan != nullptr && uses_ssr(scene) && !traced_reflections;
        std::array<SDL_GPUTextureSamplerBinding, kMeshTextures + 5> samplers{};
        if (plan != nullptr) {
            for (std::size_t atlas = 0; atlas < 2; ++atlas) {
                const ShadowAtlasTexture& made = shadow_atlases_.at(atlas);
                const bool drawn =
                    (atlas == 0 ? plan->directional_size : plan->positional_size) != 0;
                samplers.at(kMeshTextures + atlas) = {.texture = drawn ? made.texture : no_shadows_,
                                                      .sampler = shadow_sampler_};
            }
            samplers.at(kMeshTextures + 2) = {.texture = radiance_used(scene) ? radiance_.filtered
                                                                              : no_radiance_,
                                              .sampler = radiance_sampler_};
            samplers.at(kMeshTextures + 3) = {
                .texture = ssao || ssr || traced || sdfgi ? screen_.texture : no_screen_,
                .sampler = sampler_for({.filter = Filter::Nearest, .repeat = false})};
            samplers.at(kMeshTextures + 4) = {
                .texture = lights->reflections[0] > 0.0F ? textures_.at(scene.reflections.atlas).gpu
                                                         : no_probes_,
                .sampler = radiance_sampler_};
        }
        const auto list_at =
            cull_list_at(static_cast<std::uint32_t>(mesh_draws_.size() + override_instances.size()),
                         pass_count, total_args);
        FogFrames* fog = clustered && plan != nullptr && uses_volumetric_fog(scene)
                             ? find_fog_frames(frame_.target)
                             : nullptr;
        if (fog != nullptr) {
            set_volumetric_fog(*lights, scene, fog->size);
        }
        using detail::GraphPassKind;
        using detail::GraphResource;
        auto st = std::make_shared<MeshGraphState>();
        st->camera = camera;
        st->motion = motion;
        st->lights = lights;
        st->plan = plan;
        st->clustered = clustered;
        st->order = std::move(order);
        st->all_runs = std::move(all_runs);
        st->surfaces = std::move(surfaces);
        st->camera_run_count = camera_run_count;
        st->samplers = samplers;
        st->list_at = list_at;
        st->fog = fog;
        st->blend_table = std::make_shared<MeshBlendTable>(std::move(blend_table));
        st->jitter = jitter;
        st->view_projection = view_projection;
        st->ordinary_cull_pass2 = ordinary_cull_pass2;
        if (plan != nullptr && !plan->passes.empty() && !cluster_jobs_.empty()) {
            prepare_cluster_shadow_cuts(*plan, scene);
        }
        add_mesh_inputs(*fb, commands, scene, hzb, hzb_can_commit, cluster_pass2_ran);
        const auto draw_batches = [this, commands, &scene, st](SDL_GPURenderPass* pass,
                                                               Draws draws) {
            encode_mesh_batches(commands, scene, *st, pass, draws);
        };
        const bool effect_normals = plan != nullptr && effects_need_normals(scene);
        const bool has_prepass = ssao || ssr || motion || traced || sdfgi || effect_normals;
        const PostSize render_size{.width = scene_width_, .height = scene_height_};
        prepare_visibility_passes(*fb, *st, scene, render_size, has_prepass);
        GraphResource prepass_depth_res = kNoResource;
        GraphResource prepass_normals_res = kNoResource;
        GraphResource motion_res = kNoResource;
        GraphResource fsr_velocity_res = kNoResource;
        if (fsr2 != nullptr) {
            fsr_velocity_res = fb->transient(
                "fsr_velocity", color_shape(kVelocityFormat, render_size,
                                            SDL_GPUTextureFormatTexelBlockSize(kVelocityFormat)));
        }
        const std::optional<RayOcclusion> occlusion = traced ? ray_occlusion(scene) : std::nullopt;
        for (const PipelineStage stage : scene.pipeline_order.stages) {
            if (stage == PipelineStage::Shadows) {
                add_shadow_pass(*fb, commands, st, std::exchange(shadow_ranges, {}),
                                std::exchange(direct_shadow_draws, {}));
            } else if (stage == PipelineStage::VolumetricFog) {
                add_fog_pass(*fb, commands, scene, st);
            }
            if (!has_prepass) {
                continue;
            }
            if (stage == PipelineStage::Prepass) {
                prepass_normals_res =
                    fb->transient("prepass_normals", color_shape(kNormalFormat, render_size, 4),
                                  &active_targets_.prepass_normals);
                prepass_depth_res =
                    fb->transient("prepass_depth", depth_shape(depth_format_, render_size),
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
                const auto draw_prepass = [fb, commands, draw_batches, prepass_normals_res,
                                           prepass_depth_res, motion_res, motion,
                                           is_fsr2_motion](const GraphContext&) {
                    std::array<SDL_GPUColorTargetInfo, 2> targets{};
                    SDL_GPUColorTargetInfo& normals = targets[0];
                    normals.texture = fb->tex(prepass_normals_res);
                    normals.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
                    normals.load_op = SDL_GPU_LOADOP_CLEAR;
                    normals.store_op = SDL_GPU_STOREOP_STORE;
                    if (motion) {
                        targets[1] = normals;
                        targets[1].texture = fb->tex(motion_res);
                        if (is_fsr2_motion) {
                            targets[1].clear_color = {kInvalidMotion, kInvalidMotion, 0.0F, 0.0F};
                        }
                    }
                    SDL_GPUTexture* pd = fb->tex(prepass_depth_res);
                    SDL_GPUDepthStencilTargetInfo prepass_depth = shadow_target(pd);
                    prepass_depth.cycle = fb->first_attachment_write(pd);
                    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(
                        commands, targets.data(), motion ? 2 : 1, &prepass_depth);
                    draw_batches(pass, Draws::Prepass);
                    SDL_EndGPURenderPass(pass);
                };
                fb->graph.add_pass({.name = "prepass",
                                    .kind = GraphPassKind::Render,
                                    .reads = fb->mesh_inputs,
                                    .writes = prepass_writes},
                                   draw_prepass);
                add_vis_write_passes(*fb, commands, st, prepass_depth_res, "prepass");
                if (fb->hzb_current != kNoResource) {
                    if (any_pass2_ran) {
                        add_hzb_retest(*fb, commands, *hzb, prepass_depth_res,
                                       st->camera.view_projection, cluster_pass2_ran,
                                       ordinary_pass2_ran, st->ordinary_cull_pass2);
                        fb->graph.add_pass({.name = "prepass_replay",
                                            .kind = GraphPassKind::Render,
                                            .reads = fb->mesh_inputs,
                                            .writes = prepass_writes},
                                           draw_prepass);
                        add_vis_write_passes(*fb, commands, st, prepass_depth_res,
                                             "prepass_replay");
                    }
                    add_hzb_commit(*fb, commands, *hzb, prepass_depth_res,
                                   st->camera.view_projection, !any_pass2_ran);
                }
                if (!st->vis_draws.empty()) {
                    std::vector<GraphResource> resolve_reads = fb->mesh_inputs;
                    resolve_reads.push_back(st->vis_buffer_res);
                    resolve_reads.push_back(prepass_normals_res);
                    std::vector<GraphResource> resolve_writes{prepass_normals_res};
                    if (motion) {
                        resolve_reads.push_back(motion_res);
                        resolve_writes.push_back(motion_res);
                    }
                    fb->graph.add_pass({.name = "prepass_vis_resolve",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(resolve_reads),
                                        .writes = std::move(resolve_writes)},
                                       [this, fb, commands, st, prepass_normals_res, motion_res,
                                        motion](const GraphContext&) {
                                           encode_vis_resolve(
                                               commands, *st, fb->tex(st->vis_buffer_res),
                                               fb->tex(prepass_normals_res),
                                               motion ? fb->tex(motion_res) : nullptr);
                                       });
                }
                if (generation != nullptr) {
                    const auto generated = fb->import("generation_history", nullptr);
                    fb->graph.add_pass(
                        {.name = "generation_prepare",
                         .kind = GraphPassKind::Compute,
                         .reads = {prepass_depth_res, motion_res, generated},
                         .writes = {generated}},
                        [this, fb, commands, generation, &scene, st, previous, prepass_depth_res,
                         motion_res](const GraphContext&) {
                            generation->camera = frame_generation_camera(scene.projection);
                            run_generation(commands, *generation,
                                           frame_generation_prepare_plan(
                                               generation->layout,
                                               reprojection(st->view_projection, previous),
                                               generation->camera, false),
                                           fb->tex(prepass_depth_res), fb->tex(motion_res));
                            generation->prepared_now = true;
                            if (!scene.frame_generator.empty()) {
                                if (auto kept = keep_for_generator(commands, *generation,
                                                                   fb->tex(motion_res));
                                    !kept) {
                                    log::error("keeping a frame for the frame generator failed",
                                               {{"error", kept.error().message}});
                                }
                            }
                        });
                }
            }
            if (stage == PipelineStage::Ssao && ssao && !occlusion) {
                add_ssao_passes(fb, commands, scene, prepass_depth_res, prepass_normals_res,
                                screen_res);
            }
            if (stage == PipelineStage::RayTracing && traced) {
                std::vector<GraphResource> reads{prepass_depth_res, prepass_normals_res};
                if (motion && motion_res != kNoResource) {
                    reads.push_back(motion_res);
                }
                fb->graph.add_pass(
                    {.name = "trace_rays",
                     .kind = GraphPassKind::Compute,
                     .reads = std::move(reads),
                     .writes = {screen_res}},
                    [this, fb, commands, &scene, st, occlusion, traced_reflections, motion,
                     motion_res](const detail::GraphContext&) {
                        const std::vector<RayShadowLight> traced_lights = ray_shadow_lights(scene);
                        bool reflected = false;
                        bool lit = false;
                        SDL_GPUTexture* mot =
                            motion && motion_res != kNoResource ? fb->tex(motion_res) : nullptr;
                        if (trace_rays(commands, scene, traced_lights, occlusion,
                                       st->camera.view_projection, mot, reflected, lit)) {
                            st->lights->screen[2] = traced_lights.empty() ? 0.0F : 1.0F;
                            st->lights->screen[3] = lit ? 1.0F : 0.0F;
                            if (traced_reflections && !reflected) {
                                st->lights->ssao[3] = 0.0F;
                            }
                        } else {
                            if (occlusion) {
                                st->lights->ssao[0] = 0.0F;
                            }
                            if (traced_reflections) {
                                st->lights->ssao[3] = 0.0F;
                            }
                        }
                    });
            }
            if (stage == PipelineStage::Sdfgi && sdfgi) {
                const auto state = fb->import("sdfgi_state", nullptr);
                auto reads = fb->mesh_inputs;
                reads.insert(reads.end(), {state, prepass_depth_res, prepass_normals_res});
                fb->graph.add_pass(
                    {.name = "sdfgi",
                     .kind = GraphPassKind::Compute,
                     .reads = std::move(reads),
                     .writes = {screen_res, state}},
                    [this, commands, &scene, st](const detail::GraphContext&) {
                        if (draw_sdfgi(commands, scene, *st->lights, st->camera.view_projection)) {
                            st->lights->voxel_gi[2] = 1.0F;
                        }
                    });
            }
        }
        if (!has_prepass && fsr2 != nullptr) {
            fb->graph.add_pass({.name = "fsr_clear_velocity",
                                .kind = GraphPassKind::Render,
                                .reads = {},
                                .writes = {fsr_velocity_res}},
                               [fb, commands, fsr_velocity_res](const detail::GraphContext&) {
                                   clear_texture(commands, fb->tex(fsr_velocity_res),
                                                 {kInvalidMotion, kInvalidMotion, 0.0F, 0.0F});
                               });
        }
        active_mesh_passes_.lights = st->lights;
        active_mesh_passes_.samplers = st->samplers;
        active_mesh_passes_.fog = st->fog;
        const bool subsurface =
            plan != nullptr && clustered && uses_subsurface(scene) &&
            std::ranges::any_of(std::span<const std::size_t>(st->order).first(camera_order_count),
                                [&](std::size_t i) {
                                    return mesh_batches_[i].subsurface_pipeline != nullptr &&
                                           mesh_draws_[i].shadows != ShadowCasting::ShadowsOnly;
                                });
        const bool effects = uses_effects(scene);
        const bool has_normals = has_prepass && !mesh_draws_.empty() && effects_need_normals(scene);
        const auto bind_storage = [this, clustered, fog = st->fog](SDL_GPURenderPass* to) {
            if (clustered) {
                const std::array storage{
                    cluster_lights_.buffer,     cluster_cells_.buffer,
                    probe_buffer_.buffer,       decal_buffer_.buffer,
                    decal_atlas_buffer_.buffer, fog != nullptr ? fog->fog : no_fog_};
                SDL_BindGPUFragmentStorageBuffers(to, 0, storage.data(),
                                                  static_cast<std::uint32_t>(storage.size()));
            }
        };
        const auto draw_sky_pass = [this, commands, &scene, st](SDL_GPURenderPass* to) {
            if (!sky_draws(scene)) {
                return;
            }
            const SDL_GPUTextureFormat format = world_format(scene, frame_format_);
            const SkyUniforms sky = sky_uniforms(scene, scene_width_, scene_height_, st->jitter);
            SDL_PushGPUFragmentUniformData(commands, 0, &sky,
                                           static_cast<std::uint32_t>(sizeof(sky)));
            const SDL_GPUTextureSamplerBinding texture = binding(sky_texture(scene.sky), true);
            SDL_BindGPUGraphicsPipeline(to, sky_pipeline(format, sky_variant(sky)));
            SDL_BindGPUFragmentSamplers(to, 0, &texture, 1);
            SDL_DrawGPUPrimitives(to, 3, 1, 0, 0);
            if (st->fog != nullptr) {
                const FogSkyUniforms seen = fog_sky_uniforms(*st->lights);
                SDL_PushGPUFragmentUniformData(commands, 0, &seen,
                                               static_cast<std::uint32_t>(sizeof(seen)));
                SDL_BindGPUGraphicsPipeline(to, fog_sky_pipeline(format));
                SDL_BindGPUFragmentStorageBuffers(to, 0, &st->fog->fog, 1);
                SDL_DrawGPUPrimitives(to, 3, 1, 0, 0);
            }
        };
        const SDL_GPUStoreOp base_depth_store =
            scene.method == RenderMethod::ForwardPlus &&
                    (uses_dof(scene.post) || fsr2 != nullptr || uses_motion_blur(scene))
                ? SDL_GPU_STOREOP_STORE
                : SDL_GPU_STOREOP_DONT_CARE;
        const auto make_depth_info = [fb](SDL_GPUTexture* tex, SDL_GPULoadOp load,
                                          SDL_GPUStoreOp store, bool cycle) {
            SDL_GPUDepthStencilTargetInfo d{};
            d.texture = tex;
            d.clear_depth = 0.0F;
            d.load_op = load;
            d.store_op = store;
            d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
            d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            d.cycle = cycle && fb->first_attachment_write(tex);
            return d;
        };
        const auto add_color_passes = [&](bool with_effects, bool is_ssr_prime) {
            const bool effect = with_effects && effects;
            const bool need_hzb_split = !has_prepass && fb->hzb_current != kNoResource;
            const bool forward_sky =
                (scene.method == RenderMethod::ForwardPlus || effect) && sky_draws(scene);
            const SDL_GPUStoreOp depth_store = (subsurface || effect || blending || need_hzb_split)
                                                   ? SDL_GPU_STOREOP_STORE
                                                   : base_depth_store;
            if (ssao || ssr || traced || sdfgi) {
                fb->lighting = screen_res;
            }
            auto color_reads = [&](bool load_world, bool load_depth) {
                auto reads = fb->mesh_reads(true);
                if (load_world) {
                    reads.push_back(scene_world_res);
                }
                if (load_depth) {
                    reads.push_back(depth_res);
                }
                return reads;
            };
            if (plan == nullptr) {
                fb->graph.add_pass({.name = is_ssr_prime ? "ssr_prime_clear" : "color_clear",
                                    .kind = GraphPassKind::Render,
                                    .reads = {},
                                    .writes = {scene_world_res, depth_res}},
                                   [this, fb, commands, &scene, st, scene_world_res, depth_res,
                                    depth_store, forward_sky, effect, draw_sky_pass,
                                    make_depth_info, is_ssr_prime](const detail::GraphContext&) {
                                       if (is_ssr_prime) {
                                           st->lights->ssao[3] = 0.0F;
                                       }
                                       SDL_GPUColorTargetInfo color{};
                                       color.texture = fb->tex(scene_world_res);
                                       color.clear_color = world_clear(scene);
                                       color.load_op = SDL_GPU_LOADOP_CLEAR;
                                       color.store_op = SDL_GPU_STOREOP_STORE;
                                       color.cycle = fb->first_attachment_write(color.texture);
                                       const SDL_GPUDepthStencilTargetInfo depth =
                                           make_depth_info(fb->tex(depth_res), SDL_GPU_LOADOP_CLEAR,
                                                           depth_store, true);
                                       SDL_GPURenderPass* pass =
                                           SDL_BeginGPURenderPass(commands, &color, 1, &depth);
                                       if (!forward_sky || !effect) {
                                           draw_sky_pass(pass);
                                       }
                                       SDL_EndGPURenderPass(pass);
                                   });
                if (effect) {
                    add_effect_passes(fb, commands, scene, EffectCallback::PreOpaque,
                                      scene_world_res, depth_res, prepass_normals_res, has_normals);
                    add_effect_passes(fb, commands, scene, EffectCallback::PostOpaque,
                                      scene_world_res, depth_res, prepass_normals_res, has_normals);
                    if (forward_sky) {
                        fb->graph.add_pass(
                            {.name = "sky",
                             .kind = GraphPassKind::Render,
                             .reads = fb->sky_reads(scene_world_res, depth_res),
                             .writes = {scene_world_res, depth_res}},
                            [fb, commands, scene_world_res, depth_res, draw_sky_pass,
                             make_depth_info](const detail::GraphContext&) {
                                SDL_GPUColorTargetInfo color{};
                                color.texture = fb->tex(scene_world_res);
                                color.load_op = SDL_GPU_LOADOP_LOAD;
                                color.store_op = SDL_GPU_STOREOP_STORE;
                                color.cycle = false;
                                const SDL_GPUDepthStencilTargetInfo depth =
                                    make_depth_info(fb->tex(depth_res), SDL_GPU_LOADOP_LOAD,
                                                    SDL_GPU_STOREOP_STORE, false);
                                SDL_GPURenderPass* pass =
                                    SDL_BeginGPURenderPass(commands, &color, 1, &depth);
                                draw_sky_pass(pass);
                                SDL_EndGPURenderPass(pass);
                            });
                    }
                    for (const EffectCallback point :
                         {EffectCallback::PostSky, EffectCallback::PreTransparent,
                          EffectCallback::PostTransparent}) {
                        add_effect_passes(fb, commands, scene, point, scene_world_res, depth_res,
                                          prepass_normals_res, has_normals);
                    }
                }
                return;
            }
            const bool has_vis = !st->vis_draws.empty();
            const std::string pass_prefix = is_ssr_prime ? "ssr_prime" : "color";
            if (!subsurface && !effect && !blending && !need_hzb_split && !has_vis) {
                fb->graph.add_pass(
                    {.name = is_ssr_prime ? "ssr_prime_color" : "color",
                     .kind = GraphPassKind::Render,
                     .reads = color_reads(false, false),
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, commands, &scene, st, scene_world_res, depth_res, depth_store,
                     forward_sky, bind_storage, draw_sky_pass, draw_batches, make_depth_info,
                     is_ssr_prime, ssr](const detail::GraphContext&) {
                        if (is_ssr_prime) {
                            st->lights->ssao[3] = 0.0F;
                        } else if (ssr) {
                            st->lights->ssao[3] = 1.0F;
                        }
                        SDL_GPUColorTargetInfo color{};
                        color.texture = fb->tex(scene_world_res);
                        color.clear_color = world_clear(scene);
                        color.load_op = SDL_GPU_LOADOP_CLEAR;
                        color.store_op = SDL_GPU_STOREOP_STORE;
                        color.cycle = fb->first_attachment_write(color.texture);
                        const SDL_GPUDepthStencilTargetInfo depth = make_depth_info(
                            fb->tex(depth_res), SDL_GPU_LOADOP_CLEAR, depth_store, true);
                        SDL_GPURenderPass* pass =
                            SDL_BeginGPURenderPass(commands, &color, 1, &depth);
                        if (!forward_sky) {
                            draw_sky_pass(pass);
                        }
                        bind_storage(pass);
                        if (forward_sky) {
                            draw_batches(pass, Draws::Opaque);
                            draw_sky_pass(pass);
                            bind_storage(pass);
                            draw_batches(pass, Draws::Blended);
                        } else {
                            draw_batches(pass, Draws::All);
                        }
                        SDL_EndGPURenderPass(pass);
                    });
                return;
            }
            if (need_hzb_split && any_pass2_ran) {
                fb->graph.add_pass(
                    {.name = "hzb_opaque",
                     .kind = GraphPassKind::Render,
                     .reads = color_reads(false, false),
                     .writes = {scene_world_res, depth_res}},
                    [this, fb, commands, &scene, scene_world_res, depth_res, make_depth_info,
                     bind_storage, draw_batches](const detail::GraphContext&) {
                        SDL_GPUColorTargetInfo color{};
                        color.texture = fb->tex(scene_world_res);
                        color.clear_color = world_clear(scene);
                        color.load_op = SDL_GPU_LOADOP_CLEAR;
                        color.store_op = SDL_GPU_STOREOP_DONT_CARE;
                        color.cycle = fb->first_attachment_write(color.texture);
                        const SDL_GPUDepthStencilTargetInfo depth = make_depth_info(
                            fb->tex(depth_res), SDL_GPU_LOADOP_CLEAR, SDL_GPU_STOREOP_STORE, true);
                        SDL_GPURenderPass* pass =
                            SDL_BeginGPURenderPass(commands, &color, 1, &depth);
                        bind_storage(pass);
                        draw_batches(pass, Draws::Opaque);
                        SDL_EndGPURenderPass(pass);
                    });
                add_vis_write_passes(*fb, commands, st, depth_res, "hzb");
                add_hzb_retest(*fb, commands, *hzb, depth_res, st->camera.view_projection,
                               cluster_pass2_ran, ordinary_pass2_ran, st->ordinary_cull_pass2);
            }
            const bool pre_opaque_fx = effect && has_effect_step(scene, EffectCallback::PreOpaque);
            if (pre_opaque_fx) {
                fb->graph.add_pass({.name = "color_clear",
                                    .kind = GraphPassKind::Render,
                                    .reads = {},
                                    .writes = {scene_world_res, depth_res}},
                                   [this, fb, commands, &scene, st, scene_world_res, depth_res,
                                    forward_sky, draw_sky_pass, make_depth_info, is_ssr_prime,
                                    ssr](const detail::GraphContext&) {
                                       if (is_ssr_prime) {
                                           st->lights->ssao[3] = 0.0F;
                                       } else if (ssr) {
                                           st->lights->ssao[3] = 1.0F;
                                       }
                                       SDL_GPUColorTargetInfo color{};
                                       color.texture = fb->tex(scene_world_res);
                                       color.clear_color = world_clear(scene);
                                       color.load_op = SDL_GPU_LOADOP_CLEAR;
                                       color.store_op = SDL_GPU_STOREOP_STORE;
                                       color.cycle = fb->first_attachment_write(color.texture);
                                       const SDL_GPUDepthStencilTargetInfo depth =
                                           make_depth_info(fb->tex(depth_res), SDL_GPU_LOADOP_CLEAR,
                                                           SDL_GPU_STOREOP_STORE, true);
                                       SDL_GPURenderPass* pass =
                                           SDL_BeginGPURenderPass(commands, &color, 1, &depth);
                                       if (!forward_sky) {
                                           draw_sky_pass(pass);
                                       }
                                       SDL_EndGPURenderPass(pass);
                                   });
                add_effect_passes(fb, commands, scene, EffectCallback::PreOpaque, scene_world_res,
                                  depth_res, prepass_normals_res, has_normals);
            }
            fb->graph.add_pass(
                {.name = pass_prefix + "_opaque",
                 .kind = GraphPassKind::Render,
                 .reads = color_reads(pre_opaque_fx, pre_opaque_fx),
                 .writes = {scene_world_res, depth_res}},
                [this, fb, commands, &scene, st, scene_world_res, depth_res, pre_opaque_fx,
                 forward_sky, bind_storage, draw_sky_pass, draw_batches, make_depth_info,
                 is_ssr_prime, ssr](const detail::GraphContext&) {
                    if (!pre_opaque_fx) {
                        if (is_ssr_prime) {
                            st->lights->ssao[3] = 0.0F;
                        } else if (ssr) {
                            st->lights->ssao[3] = 1.0F;
                        }
                    }
                    SDL_GPUTexture* world_tex = fb->tex(scene_world_res);
                    SDL_GPUTexture* depth_tex = fb->tex(depth_res);
                    SDL_GPUColorTargetInfo color{};
                    color.texture = world_tex;
                    color.clear_color = world_clear(scene);
                    color.load_op = pre_opaque_fx ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
                    color.store_op = SDL_GPU_STOREOP_STORE;
                    color.cycle = !pre_opaque_fx && fb->first_attachment_write(color.texture);
                    const SDL_GPUDepthStencilTargetInfo depth = make_depth_info(
                        depth_tex, pre_opaque_fx ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR,
                        SDL_GPU_STOREOP_STORE, !pre_opaque_fx);
                    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &color, 1, &depth);
                    if (!pre_opaque_fx && !forward_sky) {
                        draw_sky_pass(pass);
                    }
                    bind_storage(pass);
                    draw_batches(pass, Draws::Opaque);
                    SDL_EndGPURenderPass(pass);
                });
            add_vis_write_passes(*fb, commands, st, depth_res, pass_prefix);
            if (need_hzb_split) {
                add_hzb_commit(*fb, commands, *hzb, depth_res, st->camera.view_projection,
                               !any_pass2_ran);
            }
            if (has_vis && st->vis_material_pipeline != nullptr) {
                std::vector<GraphResource> vis_mat_reads = fb->mesh_reads(true);
                vis_mat_reads.push_back(st->vis_buffer_res);
                vis_mat_reads.push_back(scene_world_res);
                fb->graph.add_pass(
                    {.name = pass_prefix + "_vis_material",
                     .kind = GraphPassKind::Render,
                     .reads = std::move(vis_mat_reads),
                     .writes = {scene_world_res}},
                    [this, fb, commands, st, scene_world_res](const detail::GraphContext&) {
                        encode_vis_shaded(commands, *st, fb->tex(st->vis_buffer_res),
                                          fb->tex(scene_world_res), st->vis_material_pipeline,
                                          false);
                    });
            }
            for (const PipelineStage stage : scene.pipeline_order.stages) {
                if (stage == PipelineStage::Subsurface && subsurface) {
                    add_subsurface_passes(
                        fb, commands, scene, scene_world_res, depth_res,
                        [this, fb, commands, st, depth_res, bind_storage, draw_batches,
                         make_depth_info](SDL_GPUTexture* light_texture) {
                            SDL_GPUColorTargetInfo light{};
                            light.texture = light_texture;
                            light.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
                            light.load_op = SDL_GPU_LOADOP_CLEAR;
                            light.store_op = SDL_GPU_STOREOP_STORE;
                            const SDL_GPUDepthStencilTargetInfo kept =
                                make_depth_info(fb->tex(depth_res), SDL_GPU_LOADOP_LOAD,
                                                SDL_GPU_STOREOP_STORE, false);
                            SDL_GPURenderPass* lit =
                                SDL_BeginGPURenderPass(commands, &light, 1, &kept);
                            bind_storage(lit);
                            draw_batches(lit, Draws::Subsurface);
                            SDL_EndGPURenderPass(lit);
                            if (!st->vis_draws.empty() && st->vis_subsurface_pipeline != nullptr) {
                                encode_vis_shaded(commands, *st, fb->tex(st->vis_buffer_res),
                                                  light_texture, st->vis_subsurface_pipeline, true);
                            }
                        },
                        st->vis_buffer_res);
                }
                if (stage == PipelineStage::MeshBlend && blending) {
                    add_mesh_blend_passes(
                        fb, commands, scene, st->blend_table, scene_world_res, depth_res,
                        [this, fb, commands, st, depth_res, draw_batches,
                         make_depth_info](SDL_GPUTexture* slot_texture) {
                            SDL_GPUColorTargetInfo target{};
                            target.texture = slot_texture;
                            target.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
                            target.load_op = SDL_GPU_LOADOP_CLEAR;
                            target.store_op = SDL_GPU_STOREOP_STORE;
                            const SDL_GPUDepthStencilTargetInfo kept =
                                make_depth_info(fb->tex(depth_res), SDL_GPU_LOADOP_LOAD,
                                                SDL_GPU_STOREOP_STORE, false);
                            SDL_GPURenderPass* drawn =
                                SDL_BeginGPURenderPass(commands, &target, 1, &kept);
                            draw_batches(drawn, Draws::MeshBlend);
                            SDL_EndGPURenderPass(drawn);
                            if (!st->vis_draws.empty() && vis_mesh_blend_pipeline_ != nullptr) {
                                encode_vis_mesh_blend(commands, *st, fb->tex(st->vis_buffer_res),
                                                      slot_texture);
                            }
                        },
                        st->vis_buffer_res);
                }
            }
            if (effect) {
                add_effect_passes(fb, commands, scene, EffectCallback::PostOpaque, scene_world_res,
                                  depth_res, prepass_normals_res, has_normals);
            }
            const bool post_sky_effects =
                effect && (has_effect_step(scene, EffectCallback::PostSky) ||
                           has_effect_step(scene, EffectCallback::PreTransparent));
            const SDL_GPUStoreOp blended_depth_store =
                effect ? SDL_GPU_STOREOP_STORE : base_depth_store;
            if (forward_sky && post_sky_effects) {
                fb->graph.add_pass({.name = "sky",
                                    .kind = GraphPassKind::Render,
                                    .reads = fb->sky_reads(scene_world_res, depth_res),
                                    .writes = {scene_world_res, depth_res}},
                                   [fb, commands, scene_world_res, depth_res, draw_sky_pass,
                                    make_depth_info](const detail::GraphContext&) {
                                       SDL_GPUColorTargetInfo color{};
                                       color.texture = fb->tex(scene_world_res);
                                       color.load_op = SDL_GPU_LOADOP_LOAD;
                                       color.store_op = SDL_GPU_STOREOP_STORE;
                                       color.cycle = false;
                                       const SDL_GPUDepthStencilTargetInfo sky_depth =
                                           make_depth_info(fb->tex(depth_res), SDL_GPU_LOADOP_LOAD,
                                                           SDL_GPU_STOREOP_STORE, false);
                                       SDL_GPURenderPass* pass =
                                           SDL_BeginGPURenderPass(commands, &color, 1, &sky_depth);
                                       draw_sky_pass(pass);
                                       SDL_EndGPURenderPass(pass);
                                   });
                add_effect_passes(fb, commands, scene, EffectCallback::PostSky, scene_world_res,
                                  depth_res, prepass_normals_res, has_normals);
                add_effect_passes(fb, commands, scene, EffectCallback::PreTransparent,
                                  scene_world_res, depth_res, prepass_normals_res, has_normals);
                fb->graph.add_pass(
                    {.name = "color_blended",
                     .kind = GraphPassKind::Render,
                     .reads = color_reads(true, true),
                     .writes = {scene_world_res, depth_res}},
                    [fb, commands, scene_world_res, depth_res, blended_depth_store, bind_storage,
                     draw_batches, make_depth_info](const detail::GraphContext&) {
                        SDL_GPUColorTargetInfo color{};
                        color.texture = fb->tex(scene_world_res);
                        color.load_op = SDL_GPU_LOADOP_LOAD;
                        color.store_op = SDL_GPU_STOREOP_STORE;
                        color.cycle = false;
                        const SDL_GPUDepthStencilTargetInfo kept = make_depth_info(
                            fb->tex(depth_res), SDL_GPU_LOADOP_LOAD, blended_depth_store, false);
                        SDL_GPURenderPass* pass =
                            SDL_BeginGPURenderPass(commands, &color, 1, &kept);
                        bind_storage(pass);
                        draw_batches(pass, Draws::Blended);
                        SDL_EndGPURenderPass(pass);
                    });
            } else {
                if (effect) {
                    add_effect_passes(fb, commands, scene, EffectCallback::PostSky, scene_world_res,
                                      depth_res, prepass_normals_res, has_normals);
                    add_effect_passes(fb, commands, scene, EffectCallback::PreTransparent,
                                      scene_world_res, depth_res, prepass_normals_res, has_normals);
                }
                fb->graph.add_pass({.name = "color_blended",
                                    .kind = GraphPassKind::Render,
                                    .reads = color_reads(true, true),
                                    .writes = {scene_world_res, depth_res}},
                                   [fb, commands, scene_world_res, depth_res, blended_depth_store,
                                    forward_sky, bind_storage, draw_sky_pass, draw_batches,
                                    make_depth_info](const detail::GraphContext&) {
                                       SDL_GPUColorTargetInfo color{};
                                       color.texture = fb->tex(scene_world_res);
                                       color.load_op = SDL_GPU_LOADOP_LOAD;
                                       color.store_op = SDL_GPU_STOREOP_STORE;
                                       color.cycle = false;
                                       const SDL_GPUDepthStencilTargetInfo kept =
                                           make_depth_info(fb->tex(depth_res), SDL_GPU_LOADOP_LOAD,
                                                           blended_depth_store, false);
                                       SDL_GPURenderPass* pass =
                                           SDL_BeginGPURenderPass(commands, &color, 1, &kept);
                                       if (forward_sky) {
                                           draw_sky_pass(pass);
                                       }
                                       bind_storage(pass);
                                       draw_batches(pass, Draws::Blended);
                                       SDL_EndGPURenderPass(pass);
                                   });
            }
            if (effect) {
                add_effect_passes(fb, commands, scene, EffectCallback::PostTransparent,
                                  scene_world_res, depth_res, prepass_normals_res, has_normals);
            }
        };
        if (!ssr) {
            add_color_passes(true, false);
            if (taa != nullptr) {
                add_taa_passes(fb, commands, *taa, st->view_projection, scene_world_res,
                               prepass_depth_res, motion_res);
            }
            if (fsr2 != nullptr) {
                add_fsr2_passes(fb, commands, scene, *fsr2, st->jitter, scene_world_res, depth_res,
                                fsr_velocity_res, upscale_world_res);
            }
            return {};
        }
        SsrHistory& history = ssr_history(frame_.target);
        if (history.texture == nullptr) {
            return make_error(ErrorCode::PlatformFailure,
                              "missing reflection history for the active target");
        }
        const SsrCamera seen = ssr_camera(scene);
        const GraphResource ssr_history_res = fb->import("ssr_history", history.texture);
        if (!history.primed) {
            add_color_passes(false, true);
            const SsrStep step = ssr_last_frame_step();
            const SsrUniforms prime_u =
                ssr_uniforms(scene.ssr, step, seen, seen, scene_width_, scene_height_);
            fb->graph.add_pass(
                {.name = "ssr_prime_keep",
                 .kind = GraphPassKind::Render,
                 .reads = {scene_world_res},
                 .writes = {ssr_history_res}},
                [this, commands, step, prime_u, &history, seen](const detail::GraphContext&) {
                    draw_ssr_step(commands, step, prime_u, history, {});
                    history.camera = seen;
                    history.primed = true;
                });
        }
        const SsrCamera prev_camera = history.primed ? history.camera : seen;
        add_ssr_passes(fb, commands, scene, seen, history, prev_camera, prepass_depth_res,
                       prepass_normals_res, screen_res, ssr_history_res, scene_world_res);
        add_color_passes(true, false);
        if (taa != nullptr) {
            add_taa_passes(fb, commands, *taa, st->view_projection, scene_world_res,
                           prepass_depth_res, motion_res);
        }
        if (fsr2 != nullptr) {
            add_fsr2_passes(fb, commands, scene, *fsr2, st->jitter, scene_world_res, depth_res,
                            fsr_velocity_res, upscale_world_res);
        }
        const SsrStep keep_step = ssr_last_frame_step();
        const SsrUniforms keep_u =
            ssr_uniforms(scene.ssr, keep_step, seen, seen, scene_width_, scene_height_);
        fb->graph.add_pass(
            {.name = "ssr_keep_last_frame",
             .kind = GraphPassKind::Render,
             .reads = {scene_world_res},
             .writes = {ssr_history_res}},
            [this, commands, keep_step, keep_u, &history, seen](const detail::GraphContext&) {
                draw_ssr_step(commands, keep_step, keep_u, history, {});
                history.camera = seen;
                history.primed = true;
            });
        return {};
    }

    Result<SDL_GPUTexture*> make_cube(std::uint32_t size, std::uint32_t levels,
                                      SDL_GPUTextureFormat format = kRadianceFormat,
                                      std::uint32_t cubes = 0) {
        SDL_GPUTextureCreateInfo info{};
        info.type = cubes > 0 ? SDL_GPU_TEXTURETYPE_CUBE_ARRAY : SDL_GPU_TEXTURETYPE_CUBE;
        info.format = format;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        info.width = size;
        info.height = size;
        info.layer_count_or_depth = kCubeFaces * std::max(cubes, 1U);
        info.num_levels = levels;
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            return sdl_error("creating a radiance cube " + std::to_string(size) +
                             " texels across failed");
        }
        return texture;
    }

    static SDL_GPURenderPass* begin_cube_pass(SDL_GPUCommandBuffer* commands, SDL_GPUTexture* cube,
                                              std::uint32_t face, std::uint32_t level) {
        SDL_GPUColorTargetInfo color{};
        color.texture = cube;
        color.mip_level = level;
        color.layer_or_depth_plane = face;
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
        color.store_op = SDL_GPU_STOREOP_STORE;
        return SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
    }

    Result<SDL_GPUGraphicsPipeline*> cube_pipeline(SDL_GPUShader* vertex, SDL_GPUShader* fragment,
                                                   SDL_GPUTextureFormat format = kRadianceFormat) {
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error("creating a radiance pipeline failed");
        }
        return pipeline;
    }

    Result<void> prepare_radiance_sampler() {
        if (radiance_sampler_ == nullptr) {
            SDL_GPUSamplerCreateInfo info{};
            info.min_filter = SDL_GPU_FILTER_LINEAR;
            info.mag_filter = SDL_GPU_FILTER_LINEAR;
            info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
            info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            info.max_lod = 1000.0F;
            radiance_sampler_ = SDL_CreateGPUSampler(device_, &info);
            if (radiance_sampler_ == nullptr) {
                return sdl_error("creating the radiance sampler failed");
            }
        }
        return {};
    }

    Result<void> make_radiance_shaders() {
        if (radiance_shaders_[0] != nullptr) {
            return {};
        }
        const ShaderCode code{.vertex_spirv = shaders::kRadianceVertexSpirv,
                              .fragment_spirv = shaders::kRadianceFragmentSpirv,
                              .vertex_msl = shaders::kRadianceVertexMsl,
                              .fragment_msl = shaders::kRadianceFragmentMsl,
                              .hlsl = shaders::kRadianceHlsl};
        auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
        if (!vertex) {
            return vertex.error();
        }
        auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 1, 1);
        if (!fragment) {
            SDL_ReleaseGPUShader(device_, vertex.value());
            return fragment.error();
        }
        radiance_shaders_ = {vertex.value(), fragment.value()};
        return {};
    }

    Result<void> prepare_radiance(const Scene3D& scene) {
        if (radiance_prepared_) {
            return {};
        }
        if (auto ready = prepare_radiance_sampler(); !ready) {
            return ready;
        }
        if (no_radiance_ == nullptr) {
            auto made = make_cube(1, 1);
            if (!made) {
                return made.error();
            }
            no_radiance_ = made.value();
            SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
            if (commands == nullptr) {
                return sdl_error("acquiring a command buffer failed");
            }
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                SDL_EndGPURenderPass(begin_cube_pass(commands, no_radiance_, face, 0));
            }
            SDL_SubmitGPUCommandBuffer(commands);
        }
        if (no_probes_ == nullptr) {
            auto probes = make_cube(1, 1, kHdrFormat, 1);
            if (!probes) {
                return probes.error();
            }
            no_probes_ = probes.value();
            auto screen =
                pass_texture(1, 1, kHdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1, "screen", 2);
            if (!screen) {
                return screen.error();
            }
            no_screen_ = screen.value();
            SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
            if (commands == nullptr) {
                return sdl_error("acquiring a command buffer failed");
            }
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                SDL_EndGPURenderPass(begin_cube_pass(commands, no_probes_, face, 0));
            }
            for (std::uint32_t layer = 0; layer < 2; ++layer) {
                SDL_GPUColorTargetInfo color{};
                color.texture = no_screen_;
                color.layer_or_depth_plane = layer;
                color.load_op = SDL_GPU_LOADOP_CLEAR;
                color.clear_color = {1.0F, 1.0F, 1.0F, 1.0F};
                color.store_op = SDL_GPU_STOREOP_STORE;
                SDL_EndGPURenderPass(SDL_BeginGPURenderPass(commands, &color, 1, nullptr));
            }
            SDL_SubmitGPUCommandBuffer(commands);
        }
        if (radiance_used(scene)) {
            if (auto made = make_radiance_shaders(); !made) {
                return made;
            }
            const std::uint32_t variant = sky_variant(radiance_face_uniforms(scene, 0));
            if (auto made = make_sky_shaders(variant); !made) {
                return made;
            }
            const std::array<std::pair<std::size_t, std::array<SDL_GPUShader*, 2>>, 2> stages{{
                {variant, {sky_shaders_[0], sky_shaders_.at(1 + variant)}},
                {2, radiance_shaders_},
            }};
            for (const auto& [i, stage] : stages) {
                if (radiance_pipelines_.at(i) == nullptr) {
                    auto pipeline = cube_pipeline(stage[0], stage[1]);
                    if (!pipeline) {
                        return pipeline.error();
                    }
                    radiance_pipelines_.at(i) = pipeline.value();
                }
            }
            const std::uint32_t size = scene.radiance.size;
            if (radiance_.size != size) {
                for (SDL_GPUTexture** cube : {&radiance_.raw, &radiance_.filtered}) {
                    if (*cube != nullptr) {
                        pending_release_.push_back(std::exchange(*cube, nullptr));
                    }
                }
                radiance_.size = 0;
                radiance_.key.reset();
                auto raw = make_cube(size, radiance_levels(size));
                if (!raw) {
                    return raw.error();
                }
                radiance_.raw = raw.value();
                auto filtered = make_cube(size, radiance_levels(size));
                if (!filtered) {
                    return filtered.error();
                }
                radiance_.filtered = filtered.value();
                radiance_.size = size;
            }
            const RadianceKey key = radiance_key(scene);
            radiance_draws_ = !radiance_.key || !(*radiance_.key == key);
        }
        radiance_prepared_ = true;
        return {};
    }

    void draw_radiance(SDL_GPUCommandBuffer* commands, const Scene3D& scene) {
        const SDL_GPUTextureSamplerBinding texture = binding(radiance_texture(scene), true);
        for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
            const SkyUniforms sky = radiance_face_uniforms(scene, face);
            SDL_PushGPUFragmentUniformData(commands, 0, &sky,
                                           static_cast<std::uint32_t>(sizeof(sky)));
            SDL_GPURenderPass* pass = begin_cube_pass(commands, radiance_.raw, face, 0);
            SDL_BindGPUGraphicsPipeline(pass, radiance_pipelines_.at(sky_variant(sky)));
            SDL_BindGPUFragmentSamplers(pass, 0, &texture, 1);
            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            SDL_EndGPURenderPass(pass);
        }
        const std::uint32_t levels = radiance_levels(radiance_.size);
        const SDL_GPUTextureSamplerBinding source{.texture = radiance_.raw,
                                                  .sampler = radiance_sampler_};
        for (std::uint32_t level = 1; level < levels; ++level) {
            const std::uint32_t n = std::max(radiance_.size >> level, 1U);
            const auto mipmap = std::make_unique<RadianceUniforms>();
            mipmap->params = {0.0F, 1.0F / static_cast<float>(n), static_cast<float>(level - 1),
                              0.0F};
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                mipmap->params[0] = static_cast<float>(face);
                SDL_PushGPUFragmentUniformData(
                    commands, 0, mipmap.get(),
                    static_cast<std::uint32_t>(sizeof(RadianceUniforms)));
                SDL_GPURenderPass* pass =
                    begin_cube_pass(commands, radiance_.filtered, face, level);
                SDL_BindGPUGraphicsPipeline(pass, radiance_pipelines_[2]);
                SDL_BindGPUFragmentSamplers(pass, 0, &source, 1);
                SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
                SDL_EndGPURenderPass(pass);
            }
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                const SDL_GPUTextureLocation from{.texture = radiance_.filtered,
                                                  .mip_level = level,
                                                  .layer = face,
                                                  .x = 0,
                                                  .y = 0,
                                                  .z = 0};
                SDL_GPUTextureLocation to = from;
                to.texture = radiance_.raw;
                SDL_CopyGPUTextureToTexture(copy, &from, &to, n, n, 1, false);
            }
            SDL_EndGPUCopyPass(copy);
        }
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto uniforms = std::make_unique<RadianceUniforms>(
                radiance_uniforms(radiance_.size, levels, level, scene.radiance.ggx_samples));
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                uniforms->params[0] = static_cast<float>(face);
                SDL_PushGPUFragmentUniformData(
                    commands, 0, uniforms.get(),
                    static_cast<std::uint32_t>(sizeof(RadianceUniforms)));
                SDL_GPURenderPass* pass =
                    begin_cube_pass(commands, radiance_.filtered, face, level);
                SDL_BindGPUGraphicsPipeline(pass, radiance_pipelines_[2]);
                SDL_BindGPUFragmentSamplers(pass, 0, &source, 1);
                SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
                SDL_EndGPURenderPass(pass);
            }
        }
        radiance_.key = radiance_key(scene);
    }

    static SDL_GPUTextureFormat world_format(const Scene3D& scene, SDL_GPUTextureFormat frame) {
        if (scene.method == RenderMethod::ForwardPlus) {
            return kHdrFormat;
        }
        return (post_processes(scene.post) || uses_effects(scene)) ? kTextureFormat : frame;
    }

    [[nodiscard]] SDL_GPUTexture* world_texture(const Scene3D& scene) const {
        if (scene.method == RenderMethod::ForwardPlus) {
            return uses_fsr2(scene) ? active_targets_.fsr_color : active_targets_.world;
        }
        return (post_processes(scene.post) || uses_effects(scene)) ? active_targets_.post_world
                                                                   : frame_texture_;
    }
    [[nodiscard]] SDL_FColor world_clear(const Scene3D& scene) const {
        if (scene.method == RenderMethod::ForwardPlus) {
            const Float4 clear = forward_clear(frame_.clear);
            return {clear[0], clear[1], clear[2], clear[3]};
        }
        return {frame_.clear.r, frame_.clear.g, frame_.clear.b, frame_.clear.a};
    }

    Result<SDL_GPUGraphicsPipeline*> fullscreen_pipeline(
        std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>>& made,
        const std::array<SDL_GPUShader*, 2>& shaders, SDL_GPUTextureFormat format) {
        for (const auto& [made_format, pipeline] : made) {
            if (made_format == format) {
                return pipeline;
            }
        }
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = shaders[0];
        info.fragment_shader = shaders[1];
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error("creating the post-processing pipeline failed");
        }
        made.emplace_back(format, pipeline);
        return pipeline;
    }

    Result<void> prepare_forward(SDL_GPUTextureFormat format, std::uint32_t width,
                                 std::uint32_t height, bool auto_exposure, TextureId target) {
        if (forward_shaders_[0] == nullptr) {
            const std::string vertex_msl = joined(shaders::kForwardPostVertexMsl);
            const std::string fragment_msl = joined(shaders::kForwardPostFragmentMsl);
            const std::string hlsl = joined(shaders::kForwardPostHlsl);
            const ShaderCode code{.vertex_spirv = shaders::kForwardPostVertexSpirv,
                                  .fragment_spirv = shaders::kForwardPostFragmentSpirv,
                                  .vertex_msl = vertex_msl,
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment =
                make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, kForwardPostTextures, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            forward_shaders_ = {vertex.value(), fragment.value()};
        }
        for (const SDL_GPUTextureFormat needed : {kHdrFormat, format, kLuminanceFormat}) {
            if (auto pipeline = fullscreen_pipeline(forward_pipelines_, forward_shaders_, needed);
                !pipeline) {
                return pipeline.error();
            }
        }
        if (!auto_exposure) {
            return {};
        }
        auto& exposure = exposure_histories_[target];
        if (exposure.width != width || exposure.height != height) {
            exposure.measured = false;
            exposure.width = width;
            exposure.height = height;
        }
        if (exposure.brightness[0] == nullptr) {
            for (SDL_GPUTexture*& slot : exposure.brightness) {
                auto brightness =
                    pass_texture(1, 1, kLuminanceFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1,
                                 "the clustered renderer's exposure history");
                if (!brightness) {
                    forget_exposure(target);
                    return brightness.error();
                }
                slot = brightness.value();
            }
            exposure.brightness_last = 0;
            exposure.measured = false;
        }
        return {};
    }

    struct VisibilityWriter {
        std::array<SDL_GPUShader*, 2> shaders{};
        std::array<SDL_GPUGraphicsPipeline*, 3> pipelines{};
        SDL_GPUTextureFormat depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    };

    static_assert(sizeof(SDL_GPUIndirectDrawCommand) == 4U * sizeof(std::uint32_t));

    struct SmallTrianglePass {
        VisibilityWriter writer;
        SDL_GPUComputePipeline* clear = nullptr;
        SDL_GPUComputePipeline* raster = nullptr;
        SDL_GPUGraphicsPipeline* merge = nullptr;
        SDL_GPUBuffer* keys = nullptr;
        SDL_GPUBuffer* args = nullptr;
        std::uint32_t arg_bytes = 0;
        SDL_GPUBuffer* flags = nullptr;
        std::uint32_t key_bytes = 0;
        std::uint32_t flag_bytes = 0;
        bool unavailable = false;
    };

    void release_writer(VisibilityWriter& writer) {
        for (SDL_GPUGraphicsPipeline* pipeline : writer.pipelines) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
            }
        }
        for (SDL_GPUShader* shader : writer.shaders) {
            if (shader != nullptr) {
                SDL_ReleaseGPUShader(device_, shader);
            }
        }
        writer = {};
    }

    void release_small_triangle_buffers() {
        for (SDL_GPUBuffer* buffer : {small_.keys, small_.flags, small_.args}) {
            if (buffer == nullptr) {
                continue;
            }
            if (in_frame_) {
                pending_buffers_.push_back(buffer);
            } else {
                SDL_ReleaseGPUBuffer(device_, buffer);
            }
        }
        small_.keys = nullptr;
        small_.flags = nullptr;
        small_.args = nullptr;
        small_.arg_bytes = 0;
        small_.key_bytes = 0;
        small_.flag_bytes = 0;
    }

    void release_small_triangles() {
        release_small_triangle_buffers();
        release_writer(small_.writer);
        for (SDL_GPUComputePipeline* pipeline : {small_.clear, small_.raster}) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUComputePipeline(device_, pipeline);
            }
        }
        if (small_.merge != nullptr) {
            SDL_ReleaseGPUGraphicsPipeline(device_, small_.merge);
        }
        small_ = {};
    }

    Result<void> make_small_pipeline() {
        SDL_GPUComputePipelineCreateInfo info{};
        info.entrypoint = "cs_main";
        info.num_uniform_buffers = 1;
        info.num_readwrite_storage_buffers = 2;
        info.threadcount_x = 64;
        info.threadcount_y = 1;
        info.threadcount_z = 1;
        auto clear = create_compute_pipeline(info, shaders::kSmallClearComputeSpirv,
                                             shaders::kSmallClearComputeMsl,
                                             shaders::kSmallClearHlsl, "small triangle clear");
        if (!clear) {
            return clear.error();
        }
        small_.clear = clear.value();
        info.entrypoint = backend_ == Backend::Metal ? "cs_main" : "main";
        info.num_readonly_storage_buffers = 3;
        info.num_readwrite_storage_buffers = 3;
        info.threadcount_x = 64;
        info.threadcount_y = 1;
        const std::array msl{"#define SLASH_MSL 1\n", shaders::kSmallRasterHlsl};
        auto raster =
            create_compute_pipeline(info, shaders::kSmallRasterSpirv, msl, {},
                                    "small triangle raster", shaders::kSmallRasterDxil[0]);
        if (!raster) {
            return raster.error();
        }
        small_.raster = raster.value();
        if (auto made = ensure_vis_write_pipelines(small_.writer, true); !made) {
            return made;
        }
        const ShaderCode code{.vertex_spirv = shaders::kVisMergeVertexSpirv,
                              .fragment_spirv = shaders::kVisMergeFragmentSpirv,
                              .vertex_msl = shaders::kVisMergeVertexMsl,
                              .fragment_msl = shaders::kVisMergeFragmentMsl,
                              .hlsl = shaders::kVisMergeHlsl};
        auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
        if (!vertex) {
            return vertex.error();
        }
        auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 0, 1, 2);
        if (!fragment) {
            SDL_ReleaseGPUShader(device_, vertex.value());
            return fragment.error();
        }
        small_.merge =
            make_vis_depth_pipeline(vertex.value(), fragment.value(), CullMode::Disabled);
        SDL_ReleaseGPUShader(device_, vertex.value());
        SDL_ReleaseGPUShader(device_, fragment.value());
        if (small_.merge == nullptr) {
            return sdl_error("creating the small triangle merge pipeline failed");
        }
        return {};
    }

    bool reserve_small_buffer(SDL_GPUBuffer*& slot, std::uint32_t& capacity, std::uint32_t bytes,
                              bool indirect = false) {
        if (capacity >= bytes) {
            return true;
        }
        SDL_GPUBufferCreateInfo info{};
        info.usage =
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
            (indirect ? SDL_GPU_BUFFERUSAGE_INDIRECT : SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ);
        info.size = bytes;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_, &info);
        if (buffer == nullptr) {
            return false;
        }
        if (slot != nullptr) {
            if (in_frame_) {
                pending_buffers_.push_back(slot);
            } else {
                SDL_ReleaseGPUBuffer(device_, slot);
            }
        }
        slot = buffer;
        capacity = bytes;
        return true;
    }

    SmallTriangleRankLayout prepare_small_triangles(std::span<VisDrawEntry> entries) {
        if (entries.empty() || small_.unavailable ||
            depth_format_ != SDL_GPU_TEXTUREFORMAT_D32_FLOAT || scene_width_ == 0 ||
            scene_height_ == 0 || scene_width_ > kSmallTriangleMaxViewportExtent ||
            scene_height_ > kSmallTriangleMaxViewportExtent ||
            entries.size() > kMaxStorageBytes / sizeof(SDL_GPUIndirectDrawCommand)) {
            return {};
        }
#ifdef SLASH_RENDER_TEST_HOOKS
        if (small_triangles_disabled_for_test()) {
            return {};
        }
#endif
        const std::uint64_t bytes =
            std::uint64_t{scene_width_} * scene_height_ * sizeof(std::uint64_t);
        if (bytes > kMaxStorageBytes) {
            return {};
        }
        const auto count = static_cast<std::uint32_t>(entries.size());
        std::uint32_t flags = count;
        std::uint32_t largest = 0;
        std::uint32_t expected_id = 1;
        for (VisDrawEntry& entry : entries) {
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            const auto triangles = job.out_index_capacity / 3U;
            if (entry.job_id != expected_id || triangles == 0U ||
                triangles > kMaxStorageBytes / 4U - flags ||
                job.vis_index_base > cluster_out_indices_ ||
                job.out_index_capacity > cluster_out_indices_ - job.vis_index_base ||
                job.vertices_buf == nullptr || job.groups_buf == nullptr) {
                return {};
            }
            entry.flag_offset = flags;
            flags += triangles;
            largest = std::max(largest, triangles);
            ++expected_id;
        }
        const bool dense = flags - count >= scene_width_ * scene_height_;
#ifdef SLASH_RENDER_TEST_HOOKS
        const bool force = small_triangle_probe != nullptr && small_triangle_probe->force_sparse;
#else
        constexpr bool force = false;
#endif
        if (!dense && !force) {
            return {};
        }
        const auto layout = make_small_triangle_rank_layout(count, largest);
        if (!layout.valid) {
            return {};
        }
        for (VisDrawEntry& entry : entries) {
            const auto base = pack_small_triangle_rank(layout, entry.job_id, 0U);
            if (!base.has_value()) {
                return {};
            }
            entry.rank_base = *base;
        }
        if (small_.merge == nullptr) {
            if (!supports_small_triangle_atomics(device_, backend_)) {
                small_.unavailable = true;
                return {};
            }
            if (auto made = make_small_pipeline(); !made) {
                release_small_triangles();
                small_.unavailable = true;
                log::warn("small triangle setup failed", {{"error", made.error().message}});
                return {};
            }
        }
#ifdef SLASH_RENDER_TEST_HOOKS
        if (small_triangle_probe != nullptr) {
            small_triangle_probe->available = true;
            if (std::exchange(small_triangle_probe->reject_buffers, false)) {
                return {};
            }
        }
#endif
        if (!reserve_small_buffer(small_.keys, small_.key_bytes,
                                  static_cast<std::uint32_t>(bytes)) ||
            !reserve_small_buffer(small_.flags, small_.flag_bytes, flags * 4U) ||
            !reserve_small_buffer(
                small_.args, small_.arg_bytes,
                static_cast<std::uint32_t>(count * sizeof(SDL_GPUIndirectDrawCommand)), true)) {
            release_small_triangle_buffers();
            return {};
        }
        return layout;
    }

    void clear_small_triangles(SDL_GPUCommandBuffer* commands,
                               std::span<const VisDrawEntry> entries) {
        const std::array<SDL_GPUStorageBufferReadWriteBinding, 2> clear_targets{
            {{.buffer = small_.keys, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0},
             {.buffer = small_.args, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0}}};
        SDL_GPUComputePass* clear =
            SDL_BeginGPUComputePass(commands, nullptr, 0, clear_targets.data(), 2);
        SDL_BindGPUComputePipeline(clear, small_.clear);
        const auto count = static_cast<std::uint32_t>(entries.size());
        const auto size = std::max(scene_width_ * scene_height_, count);
        const auto cols = std::min(65535U, (size + 63U) / 64U);
        const auto stride = 64U * cols;
        const std::array view{scene_width_, scene_height_, count, stride};
        SDL_PushGPUComputeUniformData(commands, 0, view.data(), sizeof(view));
        SDL_DispatchGPUCompute(clear, cols, (size + stride - 1U) / stride, 1U);
        SDL_EndGPUComputePass(clear);
    }

    void dispatch_small_triangles(SDL_GPUCommandBuffer* commands, const Mat4& view_projection,
                                  std::span<const VisDrawEntry> entries) {
        const std::array<SDL_GPUStorageBufferReadWriteBinding, 3> outputs{
            {{.buffer = small_.keys, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0},
             {.buffer = small_.flags, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0},
             {.buffer = small_.args, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0}}};
        SDL_GPUComputePass* compute = SDL_BeginGPUComputePass(
            commands, nullptr, 0, outputs.data(), static_cast<std::uint32_t>(outputs.size()));
        SDL_BindGPUComputePipeline(compute, small_.raster);
        for (const VisDrawEntry& entry : entries) {
            const ClusterCullJob& job = cluster_jobs_[entry.job_index];
            const MeshDraw& draw = mesh_draws_[entry.draw_index];
            const auto triangles = job.out_index_capacity / 3U;
            const auto groups = std::min((triangles + 63U) / 64U, 65535U);
            const auto row = groups * 64U;
            const bool gpu_counts = cluster_cull_pipeline_ != nullptr;
            const std::array inputs{job.vertices_buf, cluster_indices_.buffer,
                                    gpu_counts ? cluster_scratch_.buffer : job.groups_buf};
            SDL_BindGPUComputeStorageBuffers(compute, 0, inputs.data(),
                                             static_cast<std::uint32_t>(inputs.size()));
            const SmallTriangleUniforms uniforms{
                .view_projection = view_projection,
                .model = draw.transform,
                .dims = {scene_width_, scene_height_, triangles,
                         small_triangle_cull_code(draw.material.cull)},
                .job = {entry.rank_base, entry.job_id, job.vis_index_base,
                        job.vis_args_byte_offset / 4U},
                .limits = {entry.flag_offset, mesh_batches_[entry.draw_index].vertex_count,
                           gpu_counts ? std::numeric_limits<std::uint32_t>::max()
                                      : job.cpu_visible_indices,
                           row}};
            SDL_PushGPUComputeUniformData(commands, 0, &uniforms, sizeof(uniforms));
            SDL_DispatchGPUCompute(compute, groups, (triangles + row - 1U) / row, 1U);
        }
        SDL_EndGPUComputePass(compute);
#ifdef SLASH_RENDER_TEST_HOOKS
        if (small_triangle_probe != nullptr) {
            ++small_triangle_probe->dispatches;
            small_triangle_probe->arguments.resize(entries.size() * 4U);
            const auto& last = entries.back();
            small_triangle_probe->flag_words =
                last.flag_offset + cluster_jobs_[last.job_index].out_index_capacity / 3U;
        }
#endif
    }

    void merge_small_triangles(SDL_GPUCommandBuffer* commands, SDL_GPURenderPass* pass,
                               const SmallTriangleRankLayout& layout) {
        SDL_BindGPUGraphicsPipeline(pass, small_.merge);
        const std::array params{scene_width_, layout.job_count, layout.triangle_bits,
                                layout.triangle_mask};
        SDL_PushGPUFragmentUniformData(commands, 0, params.data(), sizeof(params));
        const std::array storage{small_.keys, small_.flags};
        SDL_BindGPUFragmentStorageBuffers(pass, 0, storage.data(),
                                          static_cast<std::uint32_t>(storage.size()));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    }

    void release_vis_resources() {
        release_writer(vis_writer_);
        release_small_triangles();
        for (const auto& [format, pipeline] : vis_material_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        vis_material_pipelines_.clear();
        for (SDL_GPUGraphicsPipeline** pipeline :
             {&vis_resolve_pipeline_, &vis_resolve_motion_pipeline_, &vis_mesh_blend_pipeline_}) {
            if (*pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, std::exchange(*pipeline, nullptr));
            }
        }
        for (SDL_GPUShader** shader :
             {&vis_fullscreen_vertex_, &vis_resolve_fragment_, &vis_resolve_motion_fragment_,
              &vis_material_fragment_, &vis_mesh_blend_fragment_}) {
            if (*shader != nullptr) {
                SDL_ReleaseGPUShader(device_, std::exchange(*shader, nullptr));
            }
        }
    }

    SDL_GPUGraphicsPipeline* make_vis_depth_pipeline(SDL_GPUShader* vertex, SDL_GPUShader* fragment,
                                                     CullMode cull) {
        SDL_GPUColorTargetDescription color{};
        color.format = kVisBufferFormat;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = gpu_cull(cull);
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = depth_format_;
        return SDL_CreateGPUGraphicsPipeline(device_, &info);
    }

    Result<void> ensure_vis_write_pipelines(VisibilityWriter& writer, bool split) {
        if (writer.shaders[0] == nullptr) {
            const ShaderCode code =
                split ? ShaderCode{.vertex_spirv = shaders::kVisSplitVertexSpirv,
                                   .fragment_spirv = shaders::kVisSplitFragmentSpirv,
                                   .vertex_msl = shaders::kVisSplitVertexMsl,
                                   .fragment_msl = shaders::kVisSplitFragmentMsl,
                                   .hlsl = shaders::kVisSplitHlsl}
                      : ShaderCode{.vertex_spirv = shaders::kVisWriteVertexSpirv,
                                   .fragment_spirv = shaders::kVisWriteFragmentSpirv,
                                   .vertex_msl = shaders::kVisWriteVertexMsl,
                                   .fragment_msl = shaders::kVisWriteFragmentMsl,
                                   .hlsl = shaders::kVisWriteHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 3, split ? 3U : 2U);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment =
                make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 0, 0, split ? 1U : 0U);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            writer.shaders = {vertex.value(), fragment.value()};
        }
        if (writer.pipelines[0] != nullptr && writer.depth_format == depth_format_) {
            return {};
        }
        for (SDL_GPUGraphicsPipeline*& pipeline : writer.pipelines) {
            if (pipeline != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(device_, std::exchange(pipeline, nullptr));
            }
        }
        for (const CullMode cull : {CullMode::Back, CullMode::Front, CullMode::Disabled}) {
            SDL_GPUGraphicsPipeline* pipeline =
                make_vis_depth_pipeline(writer.shaders[0], writer.shaders[1], cull);
            if (pipeline == nullptr) {
                for (SDL_GPUGraphicsPipeline*& made : writer.pipelines) {
                    if (made != nullptr) {
                        SDL_ReleaseGPUGraphicsPipeline(device_, std::exchange(made, nullptr));
                    }
                }
                return sdl_error("creating the visibility write pipeline failed");
            }
            writer.pipelines.at(static_cast<std::size_t>(cull)) = pipeline;
        }
        writer.depth_format = depth_format_;
        return {};
    }

    Result<void> ensure_vis_fullscreen_vertex() {
        if (vis_fullscreen_vertex_ != nullptr) {
            return {};
        }
        const std::string vertex_msl = joined(shaders::kVisResolveVertexMsl);
        const std::string hlsl = joined(shaders::kVisResolveHlsl);
        const ShaderCode code{.vertex_spirv = shaders::kVisResolveVertexSpirv,
                              .fragment_spirv = {},
                              .vertex_msl = vertex_msl,
                              .fragment_msl = {},
                              .hlsl = hlsl};
        auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0, 0);
        if (!vertex) {
            return vertex.error();
        }
        vis_fullscreen_vertex_ = vertex.value();
        return {};
    }

    Result<SDL_GPUGraphicsPipeline*>
    make_vis_fullscreen_pipeline(SDL_GPUShader* fragment,
                                 std::span<const SDL_GPUColorTargetDescription> colors,
                                 const char* what) {
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vis_fullscreen_vertex_;
        info.fragment_shader = fragment;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.target_info.color_target_descriptions = colors.data();
        info.target_info.num_color_targets = static_cast<std::uint32_t>(colors.size());
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error(std::string("creating ") + what + " pipeline failed");
        }
        return pipeline;
    }

    Result<SDL_GPUGraphicsPipeline*> vis_resolve_pipeline_for(bool motion) {
        SDL_GPUGraphicsPipeline*& cached =
            motion ? vis_resolve_motion_pipeline_ : vis_resolve_pipeline_;
        if (cached != nullptr) {
            return cached;
        }
        if (auto ready = ensure_vis_fullscreen_vertex(); !ready) {
            return ready.error();
        }
        SDL_GPUShader*& frag = motion ? vis_resolve_motion_fragment_ : vis_resolve_fragment_;
        if (frag == nullptr) {
            const std::string fragment_msl = joined(motion ? shaders::kVisResolveMotionFragmentMsl
                                                           : shaders::kVisResolveFragmentMsl);
            const std::string hlsl =
                joined(motion ? shaders::kVisResolveMotionHlsl : shaders::kVisResolveHlsl);
            const std::span<const unsigned char> fragment_spirv =
                motion ? std::span<const unsigned char>(shaders::kVisResolveMotionFragmentSpirv)
                       : std::span<const unsigned char>(shaders::kVisResolveFragmentSpirv);
            const ShaderCode code{.vertex_spirv = {},
                                  .fragment_spirv = fragment_spirv,
                                  .vertex_msl = {},
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto made =
                make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, kMeshTextures + 4U, 4, 2, 1);
            if (!made) {
                return made.error();
            }
            frag = made.value();
        }
        std::array<SDL_GPUColorTargetDescription, 2> colors{};
        colors[0].format = kNormalFormat;
        colors[1].format = kVelocityFormat;
        auto made = make_vis_fullscreen_pipeline(
            frag, std::span<const SDL_GPUColorTargetDescription>(colors).first(motion ? 2 : 1),
            motion ? "visibility resolve motion" : "visibility resolve");
        if (!made) {
            return made.error();
        }
        cached = made.value();
        return cached;
    }

    Result<SDL_GPUGraphicsPipeline*> vis_material_pipeline_for(SDL_GPUTextureFormat format) {
        for (const auto& [made_format, pipeline] : vis_material_pipelines_) {
            if (made_format == format) {
                return pipeline;
            }
        }
        if (auto ready = ensure_vis_fullscreen_vertex(); !ready) {
            return ready.error();
        }
        if (vis_material_fragment_ == nullptr) {
            const std::string fragment_msl = joined(shaders::kVisMaterialFragmentMsl);
            const std::string hlsl = joined(shaders::kVisMaterialHlsl);
            const ShaderCode code{.vertex_spirv = {},
                                  .fragment_spirv = shaders::kVisMaterialFragmentSpirv,
                                  .vertex_msl = {},
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto made =
                make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, kMeshTextures + 4U, 4, 8, 1);
            if (!made) {
                return made.error();
            }
            vis_material_fragment_ = made.value();
        }
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        auto made = make_vis_fullscreen_pipeline(
            vis_material_fragment_, std::span<const SDL_GPUColorTargetDescription>(&color, 1),
            "visibility material");
        if (!made) {
            return made.error();
        }
        vis_material_pipelines_.emplace_back(format, made.value());
        return made.value();
    }

    Result<SDL_GPUGraphicsPipeline*> vis_mesh_blend_pipeline_for() {
        if (vis_mesh_blend_pipeline_ != nullptr) {
            return vis_mesh_blend_pipeline_;
        }
        if (auto ready = ensure_vis_fullscreen_vertex(); !ready) {
            return ready.error();
        }
        if (vis_mesh_blend_fragment_ == nullptr) {
            const std::string fragment_msl = joined(shaders::kVisMeshBlendFragmentMsl);
            const std::string hlsl = joined(shaders::kVisMeshBlendHlsl);
            const ShaderCode code{.vertex_spirv = {},
                                  .fragment_spirv = shaders::kVisMeshBlendFragmentSpirv,
                                  .vertex_msl = {},
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto made =
                make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, kMeshTextures + 4U, 4, 0, 1);
            if (!made) {
                return made.error();
            }
            vis_mesh_blend_fragment_ = made.value();
        }
        SDL_GPUColorTargetDescription color{};
        color.format = kMeshBlendSlotFormat;
        auto made = make_vis_fullscreen_pipeline(
            vis_mesh_blend_fragment_, std::span<const SDL_GPUColorTargetDescription>(&color, 1),
            "visibility mesh blend");
        if (!made) {
            return made.error();
        }
        vis_mesh_blend_pipeline_ = made.value();
        return vis_mesh_blend_pipeline_;
    }

    void forget_exposure(TextureId target) {
        auto found = exposure_histories_.find(target);
        if (found == exposure_histories_.end()) {
            return;
        }
        for (SDL_GPUTexture* texture : found->second.brightness) {
            if (texture != nullptr) {
                pending_release_.push_back(texture);
            }
        }
        exposure_histories_.erase(found);
    }

    Result<SDL_GPUTexture*> pass_texture(std::uint32_t width, std::uint32_t height,
                                         SDL_GPUTextureFormat format,
                                         SDL_GPUTextureUsageFlags usage, std::uint32_t levels,
                                         const char* what, std::uint32_t layers = 1) {
        SDL_GPUTextureCreateInfo info{};
        info.type = layers > 1 ? SDL_GPU_TEXTURETYPE_2D_ARRAY : SDL_GPU_TEXTURETYPE_2D;
        info.format = format;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | usage;
        info.width = width;
        info.height = height;
        info.layer_count_or_depth = layers;
        info.num_levels = levels;
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            return sdl_error("creating a " + std::to_string(width) + "x" + std::to_string(height) +
                             " texture for " + what + " failed");
        }
        return texture;
    }

    Result<void> prepare_screen(std::uint32_t width, std::uint32_t height,
                                std::uint32_t layers = 0) {
        layers = std::max(layers, rays_ != nullptr ? 5U : 2U);
        if (screen_.texture != nullptr && screen_.width == width && screen_.height == height &&
            screen_.layers >= layers) {
            return {};
        }
        if (screen_.texture != nullptr) {
            pending_release_.push_back(std::exchange(screen_.texture, nullptr));
        }
        auto texture = pass_texture(width, height, kHdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1,
                                    "SSAO", layers);
        if (!texture) {
            return texture.error();
        }
        screen_ = {.texture = texture.value(), .width = width, .height = height, .layers = layers};
        return {};
    }

    [[nodiscard]] std::uint32_t path_samples(TextureId target) const override {
        for (const PathState& state : path_states_) {
            if (state.target == target) {
                return state.samples;
            }
        }
        return 0;
    }

    Result<void> prepare_path_background(std::uint32_t width, std::uint32_t height) {
        if (path_background_.texture != nullptr && path_background_.width == width &&
            path_background_.height == height) {
            return {};
        }
        if (path_background_.texture != nullptr) {
            pending_release_.push_back(std::exchange(path_background_.texture, nullptr));
        }
        auto texture = pass_texture(width, height, kHdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1,
                                    "the paths' background");
        if (!texture) {
            return texture.error();
        }
        path_background_ = {.texture = texture.value(), .width = width, .height = height};
        return {};
    }

    void draw_paths(SDL_GPUCommandBuffer* commands, const Scene3D& scene) {
        if (radiance_draws_) {
            draw_radiance(commands, scene);
        }
        SDL_GPUTexture* world = world_texture(scene);
        SDL_GPUColorTargetInfo color{};
        color.texture = world;
        color.clear_color = world_clear(scene);
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = active_targets_.depth;
        depth.clear_depth = 0.0F;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = true;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &color, 1, &depth);
        if (sky_draws(scene)) {
            const SkyUniforms sky = sky_uniforms(scene, scene_width_, scene_height_, {});
            SDL_PushGPUFragmentUniformData(commands, 0, &sky,
                                           static_cast<std::uint32_t>(sizeof(sky)));
            const SDL_GPUTextureSamplerBinding texture = binding(sky_texture(scene.sky), true);
            SDL_BindGPUGraphicsPipeline(
                pass, sky_pipeline(world_format(scene, frame_format_), sky_variant(sky)));
            SDL_BindGPUFragmentSamplers(pass, 0, &texture, 1);
            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        }
        SDL_EndGPURenderPass(pass);
        if (mesh_draws_.empty()) {
            return;
        }
        copy_texture(commands, world, path_background_.texture);

        const Float4 clear = forward_clear(frame_.clear);
        const PathScene path = build_path_scene(scene, {}, scene_width_, scene_height_, clear);
        std::uint64_t key = path_scene_key(path);
        const auto hash = [&key](const auto& value) {
            std::array<unsigned char, sizeof(value)> bytes{};
            std::memcpy(bytes.data(), &value, sizeof(value));
            for (const unsigned char byte : bytes) {
                key ^= byte;
                key *= 0x100000001B3ULL;
            }
        };
        std::vector<RayDraw> draws = ray_draws(true);
        for (const RayDraw& draw : draws) {
            hash(draw.mesh);
            hash(draw.version);
            hash(draw.first_index);
            hash(draw.index_count);
            hash(draw.transform);
            hash(draw.layers);
            hash(draw.shadows);
            hash(draw.cull);
            hash(draw.surface);
            for (const RayTexture& texture : draw.textures) {
                hash(reinterpret_cast<std::uintptr_t>(texture.texture));
                hash(texture.nearest);
                hash(texture.repeat);
            }
        }
        PathState* state = nullptr;
        for (PathState& kept : path_states_) {
            if (kept.target == frame_.target) {
                state = &kept;
            }
        }
        if (state == nullptr) {
            state = &path_states_.emplace_back(PathState{.target = frame_.target});
        }
        const bool restart = state->key != key || state->samples == 0;
        if (restart) {
            state->key = key;
            state->samples = 0;
        }
        const PathTrace3D settings = scene.path_trace.value_or(PathTrace3D{});
        const std::uint32_t samples =
            std::min(settings.samples, std::numeric_limits<std::uint32_t>::max() - state->samples);

        const MeshSceneUniforms uniforms = mesh_scene_uniforms(scene);
        const RayLighting lighting{.lights = path.lights,
                                   .ambient = path.ambient,
                                   .sky = path.environment_sky,
                                   .to_sky = path.to_sky,
                                   .sky_energy = uniforms.sky[2],
                                   .sky_share = path.sky_share};
        const RayWork work{.lights = {},
                           .occlusion = std::nullopt,
                           .reflection = std::nullopt,
                           .gi = std::nullopt,
                           .paths = RayPaths{.target = static_cast<std::uint64_t>(frame_.target),
                                             .restart = restart,
                                             .first = state->samples,
                                             .samples = samples,
                                             .bounces = path.bounces},
                           .lighting = &lighting};
        SDL_GPUTexture* environment = radiance_used(scene) ? radiance_.filtered : no_radiance_;
        if (auto traced =
                rays_->trace(commands, draws, work,
                             ray_shadow_frame(scene, multiply(scene.projection, scene.camera),
                                              scene_width_, scene_height_),
                             {.depth = active_targets_.prepass_depth,
                              .normals = active_targets_.prepass_normals,
                              .outputs = ray_shadows_.textures,
                              .white = white_,
                              .environment = environment,
                              .background = path_background_.texture});
            !traced) {
            if (!ray_failure_logged_) {
                log::warn("tracing paths failed; the frame shows its sky",
                          {{"error", traced.error().message}});
                ray_failure_logged_ = true;
            }
            state->samples = 0;
            return;
        }
        state->samples += samples;
        copy_texture(commands, ray_shadows_.textures[3], world);
    }

    void copy_texture(SDL_GPUCommandBuffer* commands, SDL_GPUTexture* from_texture,
                      SDL_GPUTexture* to_texture) const {
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTextureLocation from{
            .texture = from_texture, .mip_level = 0, .layer = 0, .x = 0, .y = 0, .z = 0};
        const SDL_GPUTextureLocation to{
            .texture = to_texture, .mip_level = 0, .layer = 0, .x = 0, .y = 0, .z = 0};
        SDL_CopyGPUTextureToTexture(copy, &from, &to, scene_width_, scene_height_, 1, false);
        SDL_EndGPUCopyPass(copy);
    }

    std::vector<RayDraw> ray_draws(bool shaded) {
        std::vector<RayDraw> draws;
        draws.reserve(mesh_draws_.size());
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            const MeshDraw& draw = mesh_draws_[i];
            const MeshBatch& batch = mesh_batches_[i];
            if (batch.cluster_job != kNoClusterJob || batch.vertices == nullptr ||
                batch.indices == nullptr) {
                continue;
            }
            RayDraw& ray = draws.emplace_back();
            ray = {.mesh = static_cast<std::uint64_t>(draw.mesh),
                   .version = batch.version,
                   .vertices = batch.vertices,
                   .indices = batch.indices,
                   .vertex_count = batch.vertex_count,
                   .first_index = batch.range.first,
                   .index_count = batch.range.count,
                   .transform = draw.transform,
                   .layers = draw.layers,
                   .shadows = draw.shadows,
                   .cull = draw.material.cull};
            if (!shaded) {
                continue;
            }
            ray.surface = traced_surface(surface_uniforms_for(i));
            const MeshInstanceUniforms instance =
                mesh_instance_uniforms(draw.transform, draw.material);
            ray.normal_model = instance.normal_model;
            ray.uv1 = instance.uv1;
            const std::array<MaterialTexture, kMeshTextures> slots =
                mesh_texture_slots(draw.material);
            for (std::size_t slot = 0; slot < ray.textures.size(); ++slot) {
                const MaterialTexture& texture = slots.at(slot);
                if (texture.texture == TextureId::None || !usable(texture.texture)) {
                    continue;
                }
                const Texture& found = textures_.at(texture.texture);
                ray.textures.at(slot) = {.texture = found.gpu,
                                         .nearest = found.desc.filter == Filter::Nearest,
                                         .repeat = texture.repeat};
            }
        }
        return draws;
    }

    [[nodiscard]] bool traces_rays(const Scene3D& scene) const {
        return rays_ != nullptr &&
               (!ray_shadow_lights(scene).empty() || ray_occlusion(scene).has_value() ||
                ray_reflection(scene).has_value() || ray_gi(scene).has_value());
    }

    Result<void> prepare_ray_shadows(std::uint32_t width, std::uint32_t height) {
        if (ray_shadows_.textures[0] != nullptr && ray_shadows_.width == width &&
            ray_shadows_.height == height) {
            return {};
        }
        release_ray_shadows();
        for (SDL_GPUTexture*& texture : ray_shadows_.textures) {
            auto made = pass_texture(width, height, kHdrFormat,
                                     SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE, 1, "rays");
            if (!made) {
                release_ray_shadows();
                return made.error();
            }
            texture = made.value();
        }
        ray_shadows_.width = width;
        ray_shadows_.height = height;
        return {};
    }

    void release_ray_shadows() {
        for (SDL_GPUTexture*& texture : ray_shadows_.textures) {
            if (texture != nullptr) {
                pending_release_.push_back(std::exchange(texture, nullptr));
            }
        }
        ray_shadows_.width = 0;
        ray_shadows_.height = 0;
    }

    bool trace_rays(SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                    std::span<const RayShadowLight> lights,
                    const std::optional<RayOcclusion>& occlusion, const Mat4& view_projection,
                    SDL_GPUTexture* motion, bool& reflected, bool& lit) {
        RayWork work{.lights = lights,
                     .occlusion = occlusion,
                     .reflection = ray_reflection(scene),
                     .gi = ray_gi(scene),
                     .paths = std::nullopt};
        RayLighting lighting;
        SDL_GPUTexture* environment = radiance_used(scene) ? radiance_.filtered : no_radiance_;
        if (environment == nullptr) {
            work.reflection.reset();
            work.gi.reset();
        }
        reflected = work.reflection.has_value();
        lit = work.gi.has_value();
        if (work.reflection || work.gi) {
            const PathScene path = build_path_scene(scene, {}, 1, 1, {});
            const MeshSceneUniforms uniforms = mesh_scene_uniforms(scene);
            lighting = {.lights = path.lights,
                        .ambient = path.ambient,
                        .sky = path.environment_sky,
                        .to_sky = path.to_sky,
                        .sky_energy = uniforms.sky[2],
                        .sky_share = path.sky_share};
            work.lighting = &lighting;
        }
        const std::vector<RayDraw> draws = ray_draws(work.reflection || work.gi);
        if (auto traced =
                rays_->trace(commands, draws, work,
                             ray_shadow_frame(scene, view_projection, scene_width_, scene_height_),
                             {.depth = active_targets_.prepass_depth,
                              .normals = active_targets_.prepass_normals,
                              .outputs = ray_shadows_.textures,
                              .white = white_,
                              .environment = environment});
            !traced) {
            if (!ray_failure_logged_) {
                log::warn("tracing rays failed; shadow maps light the frame",
                          {{"error", traced.error().message}});
                ray_failure_logged_ = true;
            }
            return false;
        }
        const std::optional<DenoiserInfo> denoiser =
            scene.capture ? std::nullopt : choose_denoiser(scene.ray_tracing.denoiser, *this);
        const bool denoised =
            denoiser && denoise_rays(commands, *denoiser, scene, motion,
                                     {!lights.empty(), occlusion.has_value(),
                                      work.reflection.has_value(), work.gi.has_value()});
        if (!lights.empty()) {
            copy_to_screen(commands, ray_shadows_.textures[0], 2);
            copy_to_screen(commands, ray_shadows_.textures[1], 3);
        }
        if (occlusion) {
            copy_to_screen(commands, ray_shadows_.textures[2], 0);
        }
        if (work.reflection) {
            copy_to_screen(commands, ray_shadows_.textures[3], 1);
        }
        if (work.gi) {
            copy_to_screen(commands, ray_shadows_.textures[denoised ? 4 : 5], 4);
        }
        return true;
    }

    bool denoise_rays(SDL_GPUCommandBuffer* commands, const DenoiserInfo& info,
                      const Scene3D& scene, SDL_GPUTexture* motion,
                      const std::array<bool, 4>& traced) {
        DenoiserState& state = denoiser_state(frame_.target);
        bool fresh = false;
        if (state.added != info.name || state.denoiser == nullptr) {
            state.denoiser = info.make();
            state.added = state.denoiser != nullptr ? info.name : std::string();
            state.failed = false;
            fresh = true;
        }
        if (state.denoiser == nullptr) {
            if (!state.failed) {
                log::warn("the denoiser made nothing; the rays light the frame as the engine "
                          "smooths them",
                          {{"denoiser", info.name}});
                state.failed = true;
            }
            return false;
        }
        const auto texture = [&](SDL_GPUTexture* gpu, bool used) {
            return used && gpu != nullptr
                       ? native_texture(device_, gpu, scene_width_, scene_height_)
                       : NativeTexture{};
        };
        const std::array<SDL_GPUTexture*, 6>& passes = ray_shadows_.textures;
        const DenoiseFrame frame{
            .device = detail::native_device(device_, backend_),
            .commands = SDL_SlashGPUNativeCommandBuffer(commands),
            .width = scene_width_,
            .height = scene_height_,
            .depth = texture(active_targets_.prepass_depth, true),
            .normals = texture(active_targets_.prepass_normals, true),
            .motion = texture(motion, true),
            .shadows = {texture(passes[0], traced[0]), texture(passes[1], traced[0])},
            .occlusion = texture(passes[2], traced[1]),
            .reflections = texture(passes[3], traced[2]),
            .ambient_light = texture(passes[4], traced[3]),
            .reset = fresh || state.width != scene_width_ || state.height != scene_height_,
            .projection = scene.projection,
            .camera = scene.camera};
        state.width = scene_width_;
        state.height = scene_height_;
        const Result<void> denoised = state.denoiser->denoise(frame);
        SDL_SlashGPURestoreState(commands);
        if (!denoised) {
            if (!state.failed) {
                log::warn("the denoiser failed; the rays light the frame as the engine smooths "
                          "them",
                          {{"denoiser", info.name}, {"error", denoised.error().message}});
                state.failed = true;
            }
            return false;
        }
        return true;
    }

    DenoiserState& denoiser_state(TextureId target) {
        for (auto& [id, state] : denoiser_states_) {
            if (id == target) {
                return state;
            }
        }
        return denoiser_states_.emplace_back(target, DenoiserState{}).second;
    }

    Result<void> prepare_ssao(std::uint32_t width, std::uint32_t height,
                              const SsaoSettings& settings) {
        if (ssao_shaders_[0] == nullptr) {
            const std::string vertex_msl = joined(shaders::kSsaoVertexMsl);
            const std::string fragment_msl = joined(shaders::kSsaoFragmentMsl);
            const std::string whole_hlsl = joined(shaders::kSsaoHlsl);
            ShaderCode code{.vertex_spirv = shaders::kSsaoVertexSpirv,
                            .fragment_spirv = shaders::kSsaoFragmentSpirv,
                            .vertex_msl = vertex_msl,
                            .fragment_msl = fragment_msl,
                            .hlsl = whole_hlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            ssao_split_ = (SDL_GetGPUShaderFormats(device_) & SDL_GPU_SHADERFORMAT_DXBC) != 0 &&
                          (SDL_GetGPUShaderFormats(device_) &
                           (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)) == 0;
            const std::size_t count = ssao_split_ ? kSsaoShaderGroups.size() : 1;
            for (std::size_t group = 0; group < count; ++group) {
                std::string hlsl;
                if (ssao_split_) {
                    hlsl = "#define SSAO_PASS_FIRST " +
                           std::to_string(kSsaoShaderGroups.at(group)[0]) +
                           "\n#define SSAO_PASS_LAST " +
                           std::to_string(kSsaoShaderGroups.at(group)[1]) + "\n" + whole_hlsl;
                    code.hlsl = hlsl;
                }
                auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, kSsaoSlots, 1);
                if (!fragment) {
                    SDL_ReleaseGPUShader(device_, vertex.value());
                    for (SDL_GPUShader*& made : ssao_shaders_) {
                        if (made != nullptr) {
                            SDL_ReleaseGPUShader(device_, std::exchange(made, nullptr));
                        }
                    }
                    return fragment.error();
                }
                ssao_shaders_.at(1 + group) = fragment.value();
            }
            ssao_shaders_[0] = vertex.value();
        }
        for (const SsaoStep& step : ssao_plan(settings, width, height).steps) {
            if (auto pipeline = ssao_pipeline(step); !pipeline) {
                return pipeline.error();
            }
        }
        return {};
    }

    Result<SDL_GPUGraphicsPipeline*> ssao_pipeline(const SsaoStep& step) {
        const std::size_t group = ssao_split_ ? ssao_shader_group(step.pass) : 0;
        return fullscreen_pipeline(ssao_pipelines_.at(group),
                                   {ssao_shaders_[0], ssao_shaders_.at(1 + group)},
                                   ssao_target_format(step.target));
    }

    static SDL_GPUTextureFormat ssao_target_format(std::uint32_t texture) {
        return texture == kSsaoFinal ? kHdrFormat : ssao_gpu_format(ssao_format(texture));
    }

    void copy_to_screen(SDL_GPUCommandBuffer* commands, SDL_GPUTexture* texture,
                        std::uint32_t layer) const {
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTextureLocation from{
            .texture = texture, .mip_level = 0, .layer = 0, .x = 0, .y = 0, .z = 0};
        const SDL_GPUTextureLocation to{
            .texture = screen_.texture, .mip_level = 0, .layer = layer, .x = 0, .y = 0, .z = 0};
        SDL_CopyGPUTextureToTexture(copy, &from, &to, scene_width_, scene_height_, 1, false);
        SDL_EndGPUCopyPass(copy);
    }

    void add_ssao_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                         detail::GraphResource prepass_depth_res,
                         detail::GraphResource prepass_normals_res,
                         detail::GraphResource screen_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        auto plan =
            std::make_shared<SsaoPlan>(ssao_plan(scene.ssao.settings, scene_width_, scene_height_));
        constexpr GraphResource kNone = std::numeric_limits<GraphResource>::max();
        auto made = std::make_shared<std::array<GraphResource, kSsaoTextures>>();
        made->fill(kNone);
        for (std::uint32_t i = 0; i < kSsaoTextures; ++i) {
            const PostSize size = plan->sizes.at(i);
            if (size.width != 0 && i != kSsaoFinal) {
                const SDL_GPUTextureFormat format = ssao_target_format(i);
                made->at(i) = fb->transient(
                    "ssao " + std::to_string(i),
                    color_shape(format, size, SDL_GPUTextureFormatTexelBlockSize(format)));
            }
        }
        made->at(kSsaoFinal) = screen_res;
        std::array<bool, kSsaoTextures> written{};
        const Ssao3D ssao_settings = scene.ssao;
        const Mat4 projection = scene.projection;
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        for (const SsaoStep& step : plan->steps) {
            std::vector<GraphResource> reads;
            for (const std::uint32_t index : step.slots) {
                GraphResource res = kNone;
                if (index == kSsaoDepthBuffer) {
                    res = prepass_depth_res;
                } else if (index == kSsaoNormals) {
                    res = prepass_normals_res;
                } else if (index < kSsaoTextures && written.at(index)) {
                    res = made->at(index);
                }
                if (res != kNone && std::ranges::find(reads, res) == reads.end()) {
                    reads.push_back(res);
                }
            }
            written.at(step.target) = true;
            const GraphResource target_res = made->at(step.target);
            fb->graph.add_pass(
                {.name = "ssao " + std::string(ssao_pass_name(step.pass)),
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = {target_res}},
                [this, fb, commands, ssao_settings, projection, sw, sh, step, made, nearest,
                 target_res](const detail::GraphContext&) {
                    const SsaoUniforms uniforms =
                        ssao_uniforms(ssao_settings, step, projection, sw, sh);
                    auto pipeline = ssao_pipeline(step);
                    if (!pipeline) {
                        return;
                    }
                    SDL_GPUTexture* target_tex = fb->tex(target_res);
                    SDL_GPUColorTargetInfo color{};
                    color.texture = target_tex != nullptr ? target_tex : white_;
                    color.layer_or_depth_plane = 0;
                    color.load_op = SDL_GPU_LOADOP_DONT_CARE;
                    color.store_op = SDL_GPU_STOREOP_STORE;
                    SDL_GPURenderPass* render =
                        SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
                    SDL_BindGPUGraphicsPipeline(render, pipeline.value());
                    SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                                   static_cast<std::uint32_t>(sizeof(uniforms)));
                    std::array<SDL_GPUTextureSamplerBinding, kSsaoSlots> bindings{};
                    for (std::size_t slot = 0; slot < kSsaoSlots; ++slot) {
                        const std::uint32_t index = step.slots.at(slot);
                        SDL_GPUTexture* texture = white_;
                        if (index == kSsaoDepthBuffer) {
                            texture = active_targets_.prepass_depth;
                        } else if (index == kSsaoNormals) {
                            texture = active_targets_.prepass_normals;
                        } else if (index < kSsaoTextures && made->at(index) != kNone) {
                            SDL_GPUTexture* found = fb->tex(made->at(index));
                            texture = found != nullptr ? found : white_;
                        }
                        bindings.at(slot) = {.texture = texture, .sampler = nearest};
                    }
                    SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                                static_cast<std::uint32_t>(bindings.size()));
                    SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
                    SDL_EndGPURenderPass(render);
                });
        }
    }

    Result<void> prepare_ssr(TextureId target, std::uint32_t width, std::uint32_t height,
                             const SsrSettings& settings) {
        if (ssr_shaders_[0] == nullptr) {
            const std::string vertex_msl = joined(shaders::kSsrVertexMsl);
            const std::string fragment_msl = joined(shaders::kSsrFragmentMsl);
            const std::string hlsl = joined(shaders::kSsrHlsl);
            const ShaderCode code{.vertex_spirv = shaders::kSsrVertexSpirv,
                                  .fragment_spirv = shaders::kSsrFragmentSpirv,
                                  .vertex_msl = vertex_msl,
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, kSsrSlots, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            ssr_shaders_ = {vertex.value(), fragment.value()};
        }
        if (ssr_trace_shader_ == nullptr) {
            const std::string fragment_msl = joined(shaders::kSsrTraceFragmentMsl);
            const std::string hlsl = joined(shaders::kSsrTraceHlsl);
            const ShaderCode code{.vertex_spirv = {},
                                  .fragment_spirv = shaders::kSsrTraceFragmentSpirv,
                                  .vertex_msl = {},
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, kSsrSlots, 1);
            if (!fragment) {
                return fragment.error();
            }
            ssr_trace_shader_ = fragment.value();
        }
        for (const SsrFormat format :
             {SsrFormat::R32F, SsrFormat::RGBA8, SsrFormat::RGBA16F, SsrFormat::RGBA32F}) {
            if (auto pipeline =
                    fullscreen_pipeline(ssr_pipelines_, ssr_shaders_, ssr_gpu_format(format));
                !pipeline) {
                return pipeline.error();
            }
        }
        if (ssr_trace_pipeline_ == nullptr) {
            std::array<SDL_GPUColorTargetDescription, 2> colors{};
            colors[0].format = ssr_gpu_format(SsrFormat::RGBA16F);
            colors[1].format = ssr_gpu_format(SsrFormat::R8);
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = ssr_shaders_[0];
            info.fragment_shader = ssr_trace_shader_;
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.target_info.color_target_descriptions = colors.data();
            info.target_info.num_color_targets = static_cast<std::uint32_t>(colors.size());
            ssr_trace_pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &info);
            if (ssr_trace_pipeline_ == nullptr) {
                return sdl_error("creating the SSR trace pipeline failed");
            }
        }
        const SsrPlan plan = ssr_plan(settings, width, height);
        if (ssr_targets_.hiz_mips == nullptr || ssr_targets_.width != width ||
            ssr_targets_.height != height || !(ssr_targets_.settings == settings)) {
            release_ssr_targets();
            for (const auto& [mips, index] : {std::pair{&ssr_targets_.hiz_mips, kSsrHiz},
                                              std::pair{&ssr_targets_.color_mips, kSsrColor}}) {
                auto texture =
                    pass_texture(plan.size.width, plan.size.height,
                                 ssr_gpu_format(ssr_format(index)), 0, plan.levels, "SSR");
                if (!texture) {
                    release_ssr_targets();
                    return texture.error();
                }
                *mips = texture.value();
            }
            ssr_targets_.width = width;
            ssr_targets_.height = height;
            ssr_targets_.settings = settings;
        }
        SsrHistory& history = ssr_history(target);
        if (history.texture == nullptr || history.width != plan.size.width ||
            history.height != plan.size.height) {
            if (history.texture != nullptr) {
                pending_release_.push_back(std::exchange(history.texture, nullptr));
            }
            auto texture =
                pass_texture(plan.size.width, plan.size.height, ssr_gpu_format(SsrFormat::RGBA16F),
                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1, "SSR's frame before");
            if (!texture) {
                return texture.error();
            }
            history = {.texture = texture.value(),
                       .width = plan.size.width,
                       .height = plan.size.height,
                       .camera = {},
                       .primed = false};
        }
        return {};
    }

    void release_ssr_targets() {
        const auto release = [this](SDL_GPUTexture*& texture) {
            if (texture != nullptr) {
                pending_release_.push_back(std::exchange(texture, nullptr));
            }
        };
        release(ssr_targets_.hiz_mips);
        release(ssr_targets_.color_mips);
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
        if (it->second.texture != nullptr) {
            pending_release_.push_back(it->second.texture);
        }
        ssr_histories_.erase(it);
    }

    Result<void> prepare_subsurface(std::uint32_t /*width*/, std::uint32_t /*height*/) {
        if (subsurface_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kSubsurfaceVertexSpirv,
                                  .fragment_spirv = shaders::kSubsurfaceFragmentSpirv,
                                  .vertex_msl = shaders::kSubsurfaceVertexMsl,
                                  .fragment_msl = shaders::kSubsurfaceFragmentMsl,
                                  .hlsl = shaders::kSubsurfaceHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 3, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            subsurface_shaders_ = {vertex.value(), fragment.value()};
        }
        if (auto pipeline =
                fullscreen_pipeline(subsurface_pipelines_, subsurface_shaders_, kHdrFormat);
            !pipeline) {
            return pipeline.error();
        }
        return {};
    }

    Result<SDL_GPUGraphicsPipeline*> subsurface_pipeline_for(CullMode cull) {
        SDL_GPUGraphicsPipeline*& made =
            subsurface_mesh_pipelines_.at(static_cast<std::size_t>(cull));
        if (made != nullptr) {
            return made;
        }
        if (auto ready = make_mesh_shaders(); !ready) {
            return ready.error();
        }
        if (auto ready = make_clustered_shader(); !ready) {
            return ready.error();
        }
        if (subsurface_mesh_shader_ == nullptr) {
            const std::string fragment_msl = joined(shaders::kMeshSubsurfaceFragmentMsl);
            const std::string hlsl = joined(shaders::kMeshSubsurfaceHlsl);
            const ShaderCode code{.vertex_spirv = {},
                                  .fragment_spirv = shaders::kMeshSubsurfaceFragmentSpirv,
                                  .vertex_msl = {},
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code,
                                            static_cast<std::uint32_t>(kMeshTextures) + 5, 3, 6);
            if (!fragment) {
                return fragment.error();
            }
            subsurface_mesh_shader_ = fragment.value();
        }
        SDL_GPUVertexBufferDescription buffer{};
        buffer.slot = 0;
        buffer.pitch = sizeof(Vertex3D);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        const std::array<SDL_GPUVertexAttribute, 6> attributes = mesh_attributes();
        SDL_GPUColorTargetDescription color{};
        color.format = kHdrFormat;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = mesh_shaders_[0];
        info.fragment_shader = subsurface_mesh_shader_;
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attributes.data();
        info.vertex_input_state.num_vertex_attributes =
            static_cast<std::uint32_t>(attributes.size());
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = gpu_cull(cull);
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = false;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = depth_format_;
        made = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (made == nullptr) {
            return sdl_error("creating the subsurface pass's pipeline failed");
        }
        return made;
    }

    struct CompositorHistoryEntry {
        std::array<SDL_GPUTexture*, 2> textures{};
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
        std::vector<std::int32_t> screen_copy_resources;
        std::vector<std::array<std::int32_t, kMaxCompositorOutputs>> staging_resources;
        std::vector<std::array<std::uint32_t, 2>> texture_sizes;
        std::vector<SDL_GPUTextureFormat> texture_formats;
        std::vector<SDL_GPUTexture*> transient_handles;
        std::vector<bool> transient_written;
        std::vector<bool> planned_written;
        std::vector<std::int32_t> texture_slots;
        std::vector<std::int32_t> screen_copy_slots;
        std::vector<std::array<std::int32_t, kMaxCompositorOutputs>> staging_slots;
        std::vector<CompositorHistoryEntry*> history_entries;
        std::vector<bool> transient_storage;
        SDL_GPUCommandBuffer* active_commands = nullptr;
        const Scene3D* active_scene = nullptr;
        EffectCallback active_point = EffectCallback::PreOpaque;
        bool active_normals = false;

        [[nodiscard]] SDL_GPUTexture* transient(std::int32_t slot) const {
            if (slot < 0 || static_cast<std::size_t>(slot) >= transient_handles.size()) {
                return nullptr;
            }
            return transient_handles.at(static_cast<std::size_t>(slot));
        }
    };

    static Error missing_effect_binding(std::string_view name) {
        return make_error(ErrorCode::PlatformFailure,
                          "missing compositor binding for " + std::string(name));
    }

    bool is_compositor_compute(ShaderId shader) const {
        const auto it = game_shaders_.find(shader);
        return it != game_shaders_.end() && it->second.compositor_compute;
    }

    Result<SDL_GPUGraphicsPipeline*> compositor_copy_pipeline(SDL_GPUTextureFormat format) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr && graph_probe->reject(GpuGraphProbe::Failure::StageCopy)) {
            return make_error(ErrorCode::PlatformFailure, "rejected compositor stage copy");
        }
#endif
        if (compositor_copy_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kCompositorCopyVertexSpirv,
                                  .fragment_spirv = shaders::kCompositorCopyFragmentSpirv,
                                  .vertex_msl = shaders::kCompositorCopyVertexMsl,
                                  .fragment_msl = shaders::kCompositorCopyFragmentMsl,
                                  .hlsl = shaders::kCompositorCopyHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 1, 0);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            compositor_copy_shaders_ = {vertex.value(), fragment.value()};
        }
        return fullscreen_pipeline(compositor_copy_pipelines_, compositor_copy_shaders_, format);
    }

    static SDL_GPUTextureFormat compositor_gpu_format(CompositorTextureFormat format) {
        switch (format) {
        case CompositorTextureFormat::Rgba16f:
            return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
        case CompositorTextureFormat::Rgba8:
            return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        case CompositorTextureFormat::Rg16f:
            return SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
        case CompositorTextureFormat::R16f:
            return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
        case CompositorTextureFormat::R8:
            return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
        }
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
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
            for (SDL_GPUTexture*& texture : entry.textures) {
                if (texture != nullptr) {
                    pending_release_.push_back(std::exchange(texture, nullptr));
                }
            }
        }
        compositor_histories_.erase(it);
    }

    Result<CompositorHistoryEntry*>
    prepare_compositor_history_entry(CompositorHistory& history, const CompositorTextureDesc& desc,
                                     std::uint32_t width, std::uint32_t height) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr && graph_probe->reject(GpuGraphProbe::Failure::History)) {
            return make_error(ErrorCode::PlatformFailure, "rejected compositor history");
        }
#endif
        auto it = history.entries.find(desc.name);
        if (it == history.entries.end()) {
            it = history.entries.try_emplace(desc.name).first;
        }
        CompositorHistoryEntry* found = &it->second;
        if (found->width != width || found->height != height || found->format != desc.format ||
            found->textures[0] == nullptr || found->textures[1] == nullptr) {
            for (SDL_GPUTexture*& texture : found->textures) {
                if (texture != nullptr) {
                    pending_release_.push_back(std::exchange(texture, nullptr));
                }
            }
            const SDL_GPUTextureFormat gpu_format = compositor_gpu_format(desc.format);
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = gpu_format;
            info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                         (desc.format == CompositorTextureFormat::Rgba16f
                              ? SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE
                              : 0U);
            info.width = width;
            info.height = height;
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            for (SDL_GPUTexture*& texture : found->textures) {
                texture = SDL_CreateGPUTexture(device_, &info);
                if (texture == nullptr) {
                    for (SDL_GPUTexture*& made : found->textures) {
                        if (made != nullptr) {
                            SDL_ReleaseGPUTexture(device_, std::exchange(made, nullptr));
                        }
                    }
                    return sdl_error("creating a " + std::to_string(width) + "x" +
                                     std::to_string(height) + " compositor history texture failed");
                }
            }
            found->width = width;
            found->height = height;
            found->format = desc.format;
            found->front = 0;
            found->needs_clear = true;
        }
        return found;
    }

    Result<SDL_GPUGraphicsPipeline*> effect_pipeline(ShaderId shader,
                                                     const EffectPipelineKey& key) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr && graph_probe->reject(GpuGraphProbe::Failure::Effect)) {
            return make_error(ErrorCode::PlatformFailure, "rejected compositor pipeline");
        }
#endif
        GameShader& game = game_shaders_.at(shader);
        for (const auto& [made_key, pipeline] : game.effect_pipelines) {
            if (made_key == key) {
                return pipeline;
            }
        }
        std::array<SDL_GPUColorTargetDescription, kMaxCompositorOutputs> colors{};
        for (std::uint32_t i = 0; i < key.output_count; ++i) {
            colors.at(i).format = key.formats.at(i);
        }
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = game.vertex;
        info.fragment_shader = game.fragment;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.target_info.color_target_descriptions = colors.data();
        info.target_info.num_color_targets = key.output_count;
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error("creating a compositor effect's pipeline failed");
        }
        game.effect_pipelines.emplace_back(key, pipeline);
        return pipeline;
    }

    struct EffectScreenInfo {
        SDL_GPUTexture* texture = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        SDL_GPUTextureFormat format = kHdrFormat;
    };

    EffectScreenInfo effect_screen_for(const Scene3D& scene, EffectCallback point) const {
        if (point == EffectCallback::PostTonemap) {
            return {.texture = active_targets_.ldr,
                    .width = frame_width_,
                    .height = frame_height_,
                    .format = frame_format_};
        }
        if (point == EffectCallback::PostUpscale) {
            return {.texture = scene.method == RenderMethod::ForwardPlus
                                   ? active_targets_.world
                                   : active_targets_.post_world,
                    .width = frame_width_,
                    .height = frame_height_,
                    .format = world_format(scene, frame_format_)};
        }
        return {.texture = world_texture(scene),
                .width = scene_width_,
                .height = scene_height_,
                .format = world_format(scene, frame_format_)};
    }

    Result<void> prepare_effects_resources(SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                                           FrameBindings& fb) {
        auto fx = std::make_unique<EffectsFrame>();
        const std::size_t tex_count = scene.effect_textures.size();
        fx->texture_resources.assign(tex_count, 0);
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
            std::erase_if(history->entries, [&](const auto& pair) {
                const bool keep = std::ranges::any_of(
                    scene.effect_textures, [&](const CompositorTextureDesc& desc) {
                        return desc.history && desc.name == pair.first;
                    });
                if (!keep) {
                    for (SDL_GPUTexture* texture : pair.second.textures) {
                        if (texture != nullptr) {
                            pending_release_.push_back(texture);
                        }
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
            const SDL_GPUTextureFormat gpu_format = compositor_gpu_format(desc.format);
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
                if (entry.value()->needs_clear) {
                    for (SDL_GPUTexture* slice : entry.value()->textures) {
                        SDL_GPUColorTargetInfo clear{};
                        clear.texture = slice;
                        clear.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
                        clear.load_op = SDL_GPU_LOADOP_CLEAR;
                        clear.store_op = SDL_GPU_STOREOP_STORE;
                        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(commands, &clear, 1, nullptr));
                    }
                    entry.value()->needs_clear = false;
                }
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

    void add_effect_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                           EffectCallback point, detail::GraphResource screen_res,
                           detail::GraphResource depth_res,
                           detail::GraphResource prepass_normals_res, bool has_prepass_normals) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        if (!effects_frame_) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        const EffectScreenInfo screen = [&]() -> EffectScreenInfo {
            if (point == EffectCallback::PostTonemap) {
                return {.texture = nullptr,
                        .width = frame_width_,
                        .height = frame_height_,
                        .format = frame_format_};
            }
            if (point == EffectCallback::PostUpscale) {
                return {.texture = nullptr,
                        .width = frame_width_,
                        .height = frame_height_,
                        .format = world_format(scene, frame_format_)};
            }
            return {.texture = nullptr,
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
                fb->graph.add_pass(std::move(pass), [this, fb, commands, &scene, point,
                                                     idx](const detail::GraphContext&) {
                    effects_frame_->active_commands = commands;
                    effects_frame_->active_scene = &scene;
                    effects_frame_->active_point = point;
                    effects_frame_->active_normals = false;
                    fb->status = run_mesh_pass(idx);
                    effects_frame_->active_commands = nullptr;
                    effects_frame_->active_scene = nullptr;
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
                                SDL_GPUTextureFormatTexelBlockSize(screen.format));
                const GraphResource copy_res = fb->transient("effect screen", shape);
                fx.screen_copy_resources[idx] = static_cast<std::int32_t>(copy_res);
                fb->graph.add_pass({.name = "effect copy",
                                    .kind = GraphPassKind::Copy,
                                    .reads = {screen_res},
                                    .writes = {copy_res}},
                                   [this, fb, commands, &scene, point, idx,
                                    copy_res](const detail::GraphContext& ctx) {
                                       effects_frame_->active_commands = commands;
                                       effects_frame_->active_scene = &scene;
                                       effects_frame_->active_point = point;
                                       fb->status = run_effect_copy(idx, ctx.slot(copy_res));
                                       effects_frame_->active_commands = nullptr;
                                       effects_frame_->active_scene = nullptr;
                                   });
                pass.reads.push_back(copy_res);
            }
            if (!writes_screen || !compute) {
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
            fb->graph.add_pass(std::move(pass), [this, fb, commands, &scene, point, idx,
                                                 active_normals](const detail::GraphContext&) {
                effects_frame_->active_commands = commands;
                effects_frame_->active_scene = &scene;
                effects_frame_->active_point = point;
                effects_frame_->active_normals = active_normals;
                fb->status = run_effect_pass(idx);
                effects_frame_->active_commands = nullptr;
                effects_frame_->active_scene = nullptr;
            });
            for (const auto& [o, stage_res, target_res] : staged_copies) {
                fb->graph.add_pass({.name = "compositor stage copy",
                                    .kind = GraphPassKind::Render,
                                    .reads = {stage_res},
                                    .writes = {target_res}},
                                   [this, fb, commands, &scene, point, idx, o,
                                    stage_res](const detail::GraphContext& ctx) {
                                       effects_frame_->active_commands = commands;
                                       effects_frame_->active_scene = &scene;
                                       effects_frame_->active_point = point;
                                       fb->status =
                                           run_effect_stage_copy(idx, o, ctx.slot(stage_res));
                                       effects_frame_->active_commands = nullptr;
                                       effects_frame_->active_scene = nullptr;
                                   });
            }
        }
    }

    void bind_effects_frame(const detail::FrameGraph& graph, const detail::CompiledGraph& compiled,
                            const std::vector<SDL_GPUTexture*>& handles, const Scene3D& scene) {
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
            effects_frame_->active_commands == nullptr) {
            return missing_effect_binding("mesh pass");
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const MeshPass3D& mesh_pass = scene.mesh_passes.at(pass_index);
        const EffectScreenInfo screen = effect_screen_for(scene, fx.active_point);
        if (screen.texture == nullptr) {
            return missing_effect_binding("mesh screen");
        }
        SDL_GPUColorTargetInfo color{};
        color.store_op = SDL_GPU_STOREOP_STORE;
        std::uint32_t target_w = screen.width;
        std::uint32_t target_h = screen.height;
        CompositorHistoryEntry* flip_entry = nullptr;
        if (mesh_pass.output == kCompositorOutputScreen) {
            color.texture = screen.texture;
            color.load_op = mesh_pass.clear_output ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            color.clear_color = {mesh_pass.clear_color.r, mesh_pass.clear_color.g,
                                 mesh_pass.clear_color.b, mesh_pass.clear_color.a};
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
                    return missing_effect_binding("mesh history");
                }
                const auto back = static_cast<std::uint8_t>(1U - entry->front);
                color.texture = entry->textures.at(back);
                flip_entry = entry;
                if (!clear_now) {
                    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(fx.active_commands);
                    const SDL_GPUTextureLocation from{.texture = entry->textures.at(entry->front),
                                                      .mip_level = 0,
                                                      .layer = 0,
                                                      .x = 0,
                                                      .y = 0,
                                                      .z = 0};
                    const SDL_GPUTextureLocation to{.texture = color.texture,
                                                    .mip_level = 0,
                                                    .layer = 0,
                                                    .x = 0,
                                                    .y = 0,
                                                    .z = 0};
                    SDL_CopyGPUTextureToTexture(copy, &from, &to, target_w, target_h, 1, false);
                    SDL_EndGPUCopyPass(copy);
                }
            } else {
                color.texture = fx.transient(fx.texture_slots.at(tex_idx));
                if (color.texture == nullptr) {
                    return missing_effect_binding("mesh output");
                }
                if (!fx.transient_written[tex_idx]) {
                    clear_now = true;
                }
                fx.transient_written[tex_idx] = true;
            }
            color.load_op = clear_now ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            color.clear_color = {mesh_pass.clear_color.r, mesh_pass.clear_color.g,
                                 mesh_pass.clear_color.b, mesh_pass.clear_color.a};
        }
        const bool has_depth = mesh_pass.depth_test || mesh_pass.depth_write;
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = active_targets_.depth;
        depth.load_op = SDL_GPU_LOADOP_LOAD;
        depth.store_op = SDL_GPU_STOREOP_STORE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = false;
        SDL_GPURenderPass* render =
            SDL_BeginGPURenderPass(fx.active_commands, &color, 1, has_depth ? &depth : nullptr);
        if (pass_index < active_mesh_passes_.plans.size() &&
            active_mesh_passes_.shadow_plan != nullptr && active_mesh_passes_.lights != nullptr) {
            const MeshPassPlan& pass_plan = active_mesh_passes_.plans[pass_index];
            if (!pass_plan.draws.empty() && active_mesh_passes_.cull_ready) {
                const bool clustered = active_mesh_passes_.clustered;
                const bool size_mismatch = target_w != scene_width_ || target_h != scene_height_;
                MeshSceneUniforms local_lights = *active_mesh_passes_.lights;
                auto samplers = active_mesh_passes_.samplers;
                if (size_mismatch) {
                    local_lights.ssao[0] = 0.0F;
                    local_lights.ssao[3] = 0.0F;
                    local_lights.screen[2] = 0.0F;
                    local_lights.screen[3] = 0.0F;
                    local_lights.voxel_gi[2] = 0.0F;
                    samplers.at(kMeshTextures + 3) = {
                        .texture = no_screen_,
                        .sampler = sampler_for({.filter = Filter::Nearest, .repeat = false})};
                }
                if (clustered) {
                    SDL_GPUBuffer* cells_buffer = cluster_cells_.buffer;
                    if (size_mismatch) {
                        for (const TargetClusters& target : mesh_pass_clusters_) {
                            if (target.width == target_w && target.height == target_h) {
                                set_cluster_uniforms(local_lights, target.clusters,
                                                     &decal_atlas_.atlas(), scene.decals.filter);
                                cells_buffer = target.cells.buffer;
                                break;
                            }
                        }
                    }
                    const std::array storage{cluster_lights_.buffer,
                                             cells_buffer,
                                             probe_buffer_.buffer,
                                             decal_buffer_.buffer,
                                             decal_atlas_buffer_.buffer,
                                             active_mesh_passes_.fog != nullptr
                                                 ? active_mesh_passes_.fog->fog
                                                 : no_fog_};
                    SDL_BindGPUFragmentStorageBuffers(render, 0, storage.data(),
                                                      static_cast<std::uint32_t>(storage.size()));
                }
                SDL_PushGPUVertexUniformData(
                    fx.active_commands, 0, &active_mesh_passes_.camera,
                    static_cast<std::uint32_t>(sizeof(active_mesh_passes_.camera)));
                SDL_PushGPUFragmentUniformData(fx.active_commands, 1, &local_lights,
                                               static_cast<std::uint32_t>(sizeof(local_lights)));
                SDL_PushGPUFragmentUniformData(
                    fx.active_commands, 2, active_mesh_passes_.shadow_plan->uniforms.get(),
                    static_cast<std::uint32_t>(sizeof(MeshShadowUniforms)));
                const std::size_t bound_samplers =
                    clustered ? kMeshTextures + 5 : kMeshTextures + 3;
                SDL_GPUGraphicsPipeline* bound = nullptr;
                for (std::uint32_t local_r = 0; local_r < pass_plan.run_count; ++local_r) {
                    const std::uint32_t r = pass_plan.run_first + local_r;
                    const CullRun& run = active_mesh_passes_.runs.at(r);
                    const std::size_t order_idx =
                        run.first - active_mesh_passes_.runs.at(pass_plan.run_first).first;
                    const MeshPassDraw& entry = pass_plan.draws.at(pass_plan.order.at(order_idx));
                    const MeshDraw& draw = mesh_draws_.at(entry.source_index);
                    const MeshBatch& batch = mesh_batches_.at(entry.source_index);
                    const bool clustered_draw = entry.cluster_job != kNoClusterJob;
                    if (entry.pipeline == nullptr || (clustered_draw && !cluster_cull_ready_)) {
                        continue;
                    }
                    if (entry.pipeline != bound) {
                        SDL_BindGPUGraphicsPipeline(render, entry.pipeline);
                        bound = entry.pipeline;
                    }
                    if (entry.has_game_vertex) {
                        const MeshInstanceUniforms instance = mesh_instance_uniforms(
                            draw.transform, entry.effective_material, draw.previous);
                        SDL_PushGPUVertexUniformData(fx.active_commands, 1, &instance,
                                                     static_cast<std::uint32_t>(sizeof(instance)));
                    } else {
                        const std::array instances{scene_instances_.buffer, cull_outputs_.buffer};
                        SDL_BindGPUVertexStorageBuffers(
                            render, 0, instances.data(),
                            static_cast<std::uint32_t>(instances.size()));
                    }
                    SDL_PushGPUFragmentUniformData(
                        fx.active_commands, 0, &entry.surface,
                        static_cast<std::uint32_t>(sizeof(entry.surface)));
                    if (entry.has_game_shader) {
                        const SpatialUniforms game =
                            spatial_uniforms(scene, draw.transform, entry.effective_material,
                                             target_w, target_h, draw.previous);
                        SDL_PushGPUFragmentUniformData(fx.active_commands, 3, &game,
                                                       static_cast<std::uint32_t>(sizeof(game)));
                        if (entry.has_game_vertex) {
                            SDL_PushGPUVertexUniformData(fx.active_commands, 2, &game,
                                                         static_cast<std::uint32_t>(sizeof(game)));
                            SDL_BindGPUVertexSamplers(render, 0, entry.samplers.data(),
                                                      kSpatialShaderTextures);
                        }
                    }
                    const SDL_GPUBufferBinding vertices{.buffer = batch.vertices, .offset = 0};
                    SDL_BindGPUVertexBuffers(render, 0, &vertices, 1);
                    const SDL_GPUBufferBinding indices{
                        .buffer = clustered_draw ? cluster_indices_.buffer : batch.indices,
                        .offset = 0};
                    SDL_BindGPUIndexBuffer(render, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                    std::copy(entry.samplers.begin(), entry.samplers.end(), samplers.begin());
                    SDL_BindGPUFragmentSamplers(render, 0, samplers.data(),
                                                static_cast<std::uint32_t>(bound_samplers));
                    if (clustered_draw) {
                        if (!entry.has_game_vertex) {
                            const InstanceBaseUniforms base{
                                .base = {active_mesh_passes_.list_at + run.list_offset, 0, 0, 0}};
                            SDL_PushGPUVertexUniformData(fx.active_commands, 1, &base,
                                                         static_cast<std::uint32_t>(sizeof(base)));
                        }
                        const ClusterCullJob& job = cluster_jobs_[entry.cluster_job];
                        SDL_DrawGPUIndexedPrimitivesIndirect(render, cluster_args_.buffer,
                                                             job.vis_args_byte_offset, 1);
                    } else {
                        for (std::uint32_t l = 0; l < run.lod_count; ++l) {
                            if (!entry.has_game_vertex) {
                                const InstanceBaseUniforms base{
                                    .base = {active_mesh_passes_.list_at + run.list_offset +
                                                 (l * run.count),
                                             0, 0, 0}};
                                SDL_PushGPUVertexUniformData(
                                    fx.active_commands, 1, &base,
                                    static_cast<std::uint32_t>(sizeof(base)));
                            }
                            SDL_DrawGPUIndexedPrimitivesIndirect(
                                render, cull_outputs_.buffer,
                                static_cast<std::uint32_t>((std::size_t{run.arg_offset} + l) *
                                                           kCullArgsWords * sizeof(std::uint32_t)),
                                1);
                        }
                    }
                }
            }
        }
        SDL_EndGPURenderPass(render);
        if (flip_entry != nullptr) {
            flip_entry->front = static_cast<std::uint8_t>(1U - flip_entry->front);
        }
        return {};
    }

    Result<void> run_effect_copy(std::size_t /*effect_index*/, std::uint32_t slot) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr ||
            effects_frame_->active_commands == nullptr) {
            return missing_effect_binding("screen copy");
        }
        EffectsFrame& fx = *effects_frame_;
        const EffectScreenInfo screen = effect_screen_for(*fx.active_scene, fx.active_point);
        if (screen.texture == nullptr || slot >= fx.transient_handles.size()) {
            return missing_effect_binding("screen copy target");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(fx.active_commands);
        const SDL_GPUTextureLocation from{
            .texture = screen.texture, .mip_level = 0, .layer = 0, .x = 0, .y = 0, .z = 0};
        const SDL_GPUTextureLocation to{.texture = fx.transient_handles.at(slot),
                                        .mip_level = 0,
                                        .layer = 0,
                                        .x = 0,
                                        .y = 0,
                                        .z = 0};
        SDL_CopyGPUTextureToTexture(copy, &from, &to, screen.width, screen.height, 1, false);
        SDL_EndGPUCopyPass(copy);
        return {};
    }

    Result<void> run_effect_stage_copy(std::size_t effect_index, std::uint32_t output_index,
                                       std::uint32_t stage_slot) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr ||
            effects_frame_->active_commands == nullptr) {
            return missing_effect_binding("stage copy");
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const CompositorEffect3D& effect = scene.effects.at(effect_index);
        if (stage_slot >= fx.transient_handles.size()) {
            return missing_effect_binding("stage input");
        }
        const EffectScreenInfo screen = effect_screen_for(scene, fx.active_point);
        const std::int32_t out_target = effect.outputs.at(output_index);
        SDL_GPUTexture* dest = nullptr;
        SDL_GPUTextureFormat dest_format = kHdrFormat;
        CompositorHistoryEntry* flip_entry = nullptr;
        if (out_target == kCompositorOutputScreen) {
            dest = screen.texture;
            dest_format = screen.format;
        } else {
            const auto tex_idx = static_cast<std::size_t>(out_target);
            const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
            if (desc.history) {
                CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                if (entry == nullptr) {
                    return missing_effect_binding("stage history");
                }
                dest = entry->textures.at(static_cast<std::uint8_t>(1U - entry->front));
                flip_entry = entry;
            } else {
                dest = fx.transient(fx.texture_slots.at(tex_idx));
                if (dest == nullptr) {
                    return missing_effect_binding("stage output");
                }
                fx.transient_written[tex_idx] = true;
            }
            dest_format = fx.texture_formats.at(tex_idx);
        }
        if (dest == nullptr) {
            return missing_effect_binding("stage target");
        }
        auto pipeline = compositor_copy_pipeline(dest_format);
        if (!pipeline) {
            return pipeline.error();
        }
        SDL_GPUColorTargetInfo color{};
        color.texture = dest;
        color.load_op = SDL_GPU_LOADOP_DONT_CARE;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* render = SDL_BeginGPURenderPass(fx.active_commands, &color, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(render, pipeline.value());
        const SDL_GPUTextureSamplerBinding source{
            .texture = fx.transient_handles.at(stage_slot),
            .sampler = sampler_for({.filter = Filter::Nearest, .repeat = false})};
        SDL_BindGPUFragmentSamplers(render, 0, &source, 1);
        SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
        SDL_EndGPURenderPass(render);
        if (flip_entry != nullptr) {
            flip_entry->front = static_cast<std::uint8_t>(1U - flip_entry->front);
        }
        return {};
    }

    Result<void> run_effect_pass(std::size_t effect_index) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr ||
            effects_frame_->active_commands == nullptr) {
            return missing_effect_binding("effect");
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const CompositorEffect3D& effect = scene.effects.at(effect_index);
        const EffectScreenInfo screen = effect_screen_for(scene, fx.active_point);
        if (screen.texture == nullptr) {
            return missing_effect_binding("screen");
        }
        std::uint32_t target_w = screen.width;
        std::uint32_t target_h = screen.height;
        if (effect.outputs[0] >= 0) {
            const auto size = fx.texture_sizes.at(static_cast<std::size_t>(effect.outputs[0]));
            target_w = size[0];
            target_h = size[1];
        }
        const bool has_depth = detail::effect_point_has_depth(fx.active_point);
        SDL_GPUTexture* screen_input = screen.texture;
        if (fx.screen_copy_resources.at(effect_index) >= 0) {
            screen_input = fx.transient(fx.screen_copy_slots.at(effect_index));
            if (screen_input == nullptr) {
                return missing_effect_binding("screen input");
            }
        }
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        SDL_GPUSampler* linear = sampler_for({.filter = Filter::Linear, .repeat = false});
        const CompositorUniforms uniforms =
            compositor_uniforms(scene, effect, screen.width, screen.height, fx.active_normals,
                                has_depth, target_w, target_h);
        std::array<SDL_GPUTextureSamplerBinding,
                   cpu_compositor::kFirstParamBinding + kCompositorTextures>
            bindings{};
        bindings.at(cpu_compositor::kScreenBinding) = {.texture = screen_input, .sampler = nearest};
        bindings.at(cpu_compositor::kDepthBinding) = {
            .texture = has_depth ? active_targets_.depth : white_, .sampler = nearest};
        bindings.at(cpu_compositor::kNormalBinding) = {
            .texture = fx.active_normals ? active_targets_.prepass_normals : white_,
            .sampler = nearest};
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr) {
            if (bindings.at(cpu_compositor::kDepthBinding).texture != white_) {
                ++graph_probe->depth_bindings;
            }
            if (bindings.at(cpu_compositor::kNormalBinding).texture != white_) {
                ++graph_probe->normal_bindings;
            }
        }
#endif
        for (std::uint32_t slot = 0; slot < kCompositorTextures; ++slot) {
            const std::int32_t named = effect.named_textures.at(slot);
            if (named >= 0) {
                const auto tex_idx = static_cast<std::size_t>(named);
                const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                SDL_GPUTexture* tex = nullptr;
                if (desc.history) {
                    CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                    if (entry != nullptr) {
                        tex = entry->textures.at(entry->front);
                    }
                } else {
                    tex = fx.transient(fx.texture_slots.at(tex_idx));
                }
                if (tex == nullptr) {
                    return missing_effect_binding(desc.name);
                }
                bindings.at(cpu_compositor::kFirstParamBinding + slot) = {
                    .texture = tex,
                    .sampler = desc.filter == CompositorFilter::Nearest ? nearest : linear};
            } else {
                bindings.at(cpu_compositor::kFirstParamBinding + slot) =
                    binding(effect.textures.at(slot), false);
            }
        }
        const auto shader_it = game_shaders_.find(effect.shader);
        if (shader_it != game_shaders_.end() && shader_it->second.compositor_compute) {
            if (shader_it->second.compute_pipeline == nullptr) {
                return make_error(ErrorCode::PlatformFailure,
                                  "the compositor compute pipeline is missing");
            }
            std::array<SDL_GPUStorageTextureReadWriteBinding, kMaxCompositorOutputs> rw_bindings{};
            std::vector<CompositorHistoryEntry*> flip_history;
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                SDL_GPUTexture* target = nullptr;
                if (fx.staging_resources.at(effect_index).at(o) >= 0) {
                    target = fx.transient(fx.staging_slots.at(effect_index).at(o));
                    if (target == nullptr) {
                        return missing_effect_binding("compute stage");
                    }
                } else {
                    const std::int32_t out_target = effect.outputs.at(o);
                    if (out_target == kCompositorOutputScreen) {
                        target = screen.texture;
                    } else {
                        const auto tex_idx = static_cast<std::size_t>(out_target);
                        const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                        if (desc.history) {
                            CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                            if (entry == nullptr) {
                                return missing_effect_binding("compute history");
                            }
                            const auto back = static_cast<std::uint8_t>(1U - entry->front);
                            target = entry->textures.at(back);
                            flip_history.push_back(entry);
                        } else {
                            target = fx.transient(fx.texture_slots.at(tex_idx));
                            if (target == nullptr) {
                                return missing_effect_binding("compute output");
                            }
                            fx.transient_written[tex_idx] = true;
                        }
                    }
                }
                SDL_GPUStorageTextureReadWriteBinding rw{};
                rw.texture = target;
                rw.mip_level = 0;
                rw.layer = 0;
                rw.cycle = false;
                rw_bindings.at(o) = rw;
            }
            SDL_GPUComputePass* compute = SDL_BeginGPUComputePass(
                fx.active_commands, rw_bindings.data(), effect.output_count, nullptr, 0);
            SDL_BindGPUComputePipeline(compute, shader_it->second.compute_pipeline);
            SDL_PushGPUComputeUniformData(fx.active_commands, 0, &uniforms,
                                          static_cast<std::uint32_t>(sizeof(uniforms)));
            SDL_BindGPUComputeSamplers(compute, 0, bindings.data(),
                                       static_cast<std::uint32_t>(bindings.size()));
            SDL_DispatchGPUCompute(compute, (target_w + 7U) / 8U, (target_h + 7U) / 8U, 1U);
            SDL_EndGPUComputePass(compute);
            for (CompositorHistoryEntry* entry : flip_history) {
                entry->front = static_cast<std::uint8_t>(1U - entry->front);
            }
            return {};
        }
        EffectPipelineKey key{.output_count = effect.output_count};
        std::array<SDL_GPUColorTargetInfo, kMaxCompositorOutputs> colors{};
        std::vector<CompositorHistoryEntry*> flip_history;
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            const std::int32_t out_target = effect.outputs.at(o);
            SDL_GPUColorTargetInfo& color = colors.at(o);
            color.store_op = SDL_GPU_STOREOP_STORE;
            if (out_target == kCompositorOutputScreen) {
                color.texture = screen.texture;
                color.load_op = SDL_GPU_LOADOP_LOAD;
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
                    color.texture = entry->textures.at(back);
                    flip_history.push_back(entry);
                } else {
                    color.texture = fx.transient(fx.texture_slots.at(tex_idx));
                    if (color.texture == nullptr) {
                        return missing_effect_binding("fragment output");
                    }
                    fx.transient_written[tex_idx] = true;
                }
                color.load_op = SDL_GPU_LOADOP_CLEAR;
                color.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
                key.formats.at(o) = fx.texture_formats.at(tex_idx);
            }
        }
        auto pipeline = effect_pipeline(effect.shader, key);
        if (!pipeline) {
            return pipeline.error();
        }
        SDL_GPURenderPass* render =
            SDL_BeginGPURenderPass(fx.active_commands, colors.data(), effect.output_count, nullptr);
        SDL_BindGPUGraphicsPipeline(render, pipeline.value());
        SDL_PushGPUFragmentUniformData(fx.active_commands, 0, &uniforms,
                                       static_cast<std::uint32_t>(sizeof(uniforms)));
        SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                    static_cast<std::uint32_t>(bindings.size()));
        SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
        SDL_EndGPURenderPass(render);
        for (CompositorHistoryEntry* entry : flip_history) {
            entry->front = static_cast<std::uint8_t>(1U - entry->front);
        }
        return {};
    }

    template <typename DrawLight>
    void add_subsurface_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands,
                               const Scene3D& scene, detail::GraphResource world_res,
                               detail::GraphResource depth_res, const DrawLight& draw_light,
                               detail::GraphResource extra_read = kNoResource) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const SDL_GPUTextureFormat format = world_format(scene, frame_format_);
        auto across = fullscreen_pipeline(subsurface_pipelines_, subsurface_shaders_, kHdrFormat);
        auto down = subsurface_add_pipeline(format);
        if (!across || !down) {
            return;
        }
        const detail::GraphShape shape =
            color_shape(kHdrFormat, {.width = scene_width_, .height = scene_height_},
                        SDL_GPUTextureFormatTexelBlockSize(kHdrFormat));
        const GraphResource light = fb->transient("subsurface light", shape);
        const GraphResource blurred = fb->transient("subsurface across", shape);
        auto light_reads = fb->mesh_reads(true, depth_res);
        if (extra_read != kNoResource) {
            light_reads.push_back(extra_read);
        }
        fb->graph.add_pass(
            {.name = "subsurface light",
             .kind = GraphPassKind::Render,
             .reads = std::move(light_reads),
             .writes = {light}},
            [fb, light, draw_light](const detail::GraphContext&) { draw_light(fb->tex(light)); });
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        const SDL_GPUGraphicsPipeline* across_pipe = across.value();
        const SDL_GPUGraphicsPipeline* down_pipe = down.value();
        for (const bool second : {false, true}) {
            const SubsurfaceUniforms uniforms = subsurface_uniforms(scene, sw, sh, second);
            fb->graph.add_pass(
                {.name = second ? "subsurface down" : "subsurface across",
                 .kind = GraphPassKind::Render,
                 .reads = second ? std::vector<GraphResource>{blurred, light, depth_res, world_res}
                                 : std::vector<GraphResource>{light, depth_res},
                 .writes = {second ? world_res : blurred}},
                [fb, commands, second, uniforms, light, blurred, world_res, depth_res, nearest,
                 across_pipe, down_pipe](const detail::GraphContext&) {
                    SDL_GPUColorTargetInfo color{};
                    color.texture = fb->tex(second ? world_res : blurred);
                    color.load_op = second ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_DONT_CARE;
                    color.store_op = SDL_GPU_STOREOP_STORE;
                    SDL_GPURenderPass* render =
                        SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
                    SDL_BindGPUGraphicsPipeline(render, const_cast<SDL_GPUGraphicsPipeline*>(
                                                            second ? down_pipe : across_pipe));
                    SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                                   static_cast<std::uint32_t>(sizeof(uniforms)));
                    const std::array<SDL_GPUTextureSamplerBinding, 3> bindings{{
                        {.texture = fb->tex(second ? blurred : light), .sampler = nearest},
                        {.texture = fb->tex(depth_res), .sampler = nearest},
                        {.texture = fb->tex(light), .sampler = nearest},
                    }};
                    SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                                static_cast<std::uint32_t>(bindings.size()));
                    SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
                    SDL_EndGPURenderPass(render);
                });
        }
    }

    Result<SDL_GPUGraphicsPipeline*> subsurface_add_pipeline(SDL_GPUTextureFormat format) {
        for (const auto& [made_format, pipeline] : subsurface_add_pipelines_) {
            if (made_format == format) {
                return pipeline;
            }
        }
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        color.blend_state.enable_blend = true;
        color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = subsurface_shaders_[0];
        info.fragment_shader = subsurface_shaders_[1];
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error("creating subsurface scattering's pipeline failed");
        }
        subsurface_add_pipelines_.emplace_back(format, pipeline);
        return pipeline;
    }

    Result<void> prepare_mesh_blend() {
        if (mesh_blend_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kMeshBlendVertexSpirv,
                                  .fragment_spirv = shaders::kMeshBlendFragmentSpirv,
                                  .vertex_msl = shaders::kMeshBlendVertexMsl,
                                  .fragment_msl = shaders::kMeshBlendFragmentMsl,
                                  .hlsl = shaders::kMeshBlendHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 3, 2);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            mesh_blend_shaders_ = {vertex.value(), fragment.value()};
        }
        return {};
    }

    Result<SDL_GPUGraphicsPipeline*> mesh_blend_id_pipeline_for(CullMode cull) {
        SDL_GPUGraphicsPipeline*& made =
            mesh_blend_id_pipelines_.at(static_cast<std::size_t>(cull));
        if (made != nullptr) {
            return made;
        }
        if (auto ready = make_mesh_shaders(); !ready) {
            return ready.error();
        }
        if (mesh_blend_id_shader_ == nullptr) {
            const std::string fragment_msl = joined(shaders::kMeshBlendIdFragmentMsl);
            const std::string hlsl = joined(shaders::kMeshBlendIdHlsl);
            const ShaderCode code{.vertex_spirv = {},
                                  .fragment_spirv = shaders::kMeshBlendIdFragmentSpirv,
                                  .vertex_msl = {},
                                  .fragment_msl = fragment_msl,
                                  .hlsl = hlsl};
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code,
                                            static_cast<std::uint32_t>(kMeshTextures) + 3, 4);
            if (!fragment) {
                return fragment.error();
            }
            mesh_blend_id_shader_ = fragment.value();
        }
        SDL_GPUVertexBufferDescription buffer{};
        buffer.slot = 0;
        buffer.pitch = sizeof(Vertex3D);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        const std::array<SDL_GPUVertexAttribute, 6> attributes = mesh_attributes();
        SDL_GPUColorTargetDescription color{};
        color.format = kMeshBlendSlotFormat;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = mesh_shaders_[0];
        info.fragment_shader = mesh_blend_id_shader_;
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attributes.data();
        info.vertex_input_state.num_vertex_attributes =
            static_cast<std::uint32_t>(attributes.size());
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = gpu_cull(cull);
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = false;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = depth_format_;
        made = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (made == nullptr) {
            return sdl_error("creating mesh blending's slots pipeline failed");
        }
        return made;
    }

    template <typename DrawSlots>
    void add_mesh_blend_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands,
                               const Scene3D& scene, const std::shared_ptr<MeshBlendTable>& table,
                               detail::GraphResource world_res, detail::GraphResource depth_res,
                               const DrawSlots& draw_slots,
                               detail::GraphResource extra_read = kNoResource) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const SDL_GPUTextureFormat format = world_format(scene, frame_format_);
        auto pipeline = fullscreen_pipeline(mesh_blend_pipelines_, mesh_blend_shaders_, format);
        if (!pipeline) {
            log::warn("mesh blending's pipeline couldn't be made",
                      {{"error", pipeline.error().message}});
            return;
        }
        const PostSize size{.width = scene_width_, .height = scene_height_};
        const GraphResource slots =
            fb->transient("mesh blend slots",
                          color_shape(kMeshBlendSlotFormat, size,
                                      SDL_GPUTextureFormatTexelBlockSize(kMeshBlendSlotFormat)));
        const GraphResource screen =
            fb->transient("mesh blend world",
                          color_shape(format, size, SDL_GPUTextureFormatTexelBlockSize(format)));
        auto slot_reads = fb->mesh_reads(false, depth_res);
        if (extra_read != kNoResource) {
            slot_reads.push_back(extra_read);
        }
        fb->graph.add_pass(
            {.name = "mesh blend slots",
             .kind = GraphPassKind::Render,
             .reads = std::move(slot_reads),
             .writes = {slots}},
            [fb, slots, draw_slots](const detail::GraphContext&) { draw_slots(fb->tex(slots)); });
        fb->graph.add_pass(
            {.name = "mesh blend copy",
             .kind = GraphPassKind::Copy,
             .reads = {world_res},
             .writes = {screen}},
            [fb, commands, world_res, screen, size](const detail::GraphContext&) {
                SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
                const SDL_GPUTextureLocation from{.texture = fb->tex(world_res),
                                                  .mip_level = 0,
                                                  .layer = 0,
                                                  .x = 0,
                                                  .y = 0,
                                                  .z = 0};
                const SDL_GPUTextureLocation to{
                    .texture = fb->tex(screen), .mip_level = 0, .layer = 0, .x = 0, .y = 0, .z = 0};
                SDL_CopyGPUTextureToTexture(copy, &from, &to, size.width, size.height, 1, false);
                SDL_EndGPUCopyPass(copy);
            });
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        const MeshBlendUniforms uniforms =
            mesh_blend_uniforms(scene, size.width, size.height, table->largest);
        SDL_GPUGraphicsPipeline* pipe = pipeline.value();
        fb->graph.add_pass(
            {.name = "mesh blend",
             .kind = GraphPassKind::Render,
             .reads = {screen, slots, depth_res, world_res},
             .writes = {world_res}},
            [fb, commands, world_res, screen, slots, depth_res, pipe, uniforms, table,
             nearest](const detail::GraphContext&) {
                SDL_GPUColorTargetInfo color{};
                color.texture = fb->tex(world_res);
                color.load_op = SDL_GPU_LOADOP_LOAD;
                color.store_op = SDL_GPU_STOREOP_STORE;
                SDL_GPURenderPass* render = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
                SDL_BindGPUGraphicsPipeline(render, pipe);
                SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                               static_cast<std::uint32_t>(sizeof(uniforms)));
                SDL_PushGPUFragmentUniformData(commands, 1, &table->records,
                                               static_cast<std::uint32_t>(sizeof(table->records)));
                const std::array<SDL_GPUTextureSamplerBinding, 3> bindings{{
                    {.texture = fb->tex(screen), .sampler = nearest},
                    {.texture = fb->tex(depth_res), .sampler = nearest},
                    {.texture = fb->tex(slots), .sampler = nearest},
                }};
                SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                            static_cast<std::uint32_t>(bindings.size()));
                SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
                SDL_EndGPURenderPass(render);
            });
    }

    Result<void> prepare_taa(TextureId target, std::uint32_t width, std::uint32_t height) {
        if (taa_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kTaaVertexSpirv,
                                  .fragment_spirv = shaders::kTaaFragmentSpirv,
                                  .vertex_msl = shaders::kTaaVertexMsl,
                                  .fragment_msl = shaders::kTaaFragmentMsl,
                                  .hlsl = shaders::kTaaHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 5, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            taa_shaders_ = {vertex.value(), fragment.value()};
        }
        if (auto pipeline = fullscreen_pipeline(taa_pipelines_, taa_shaders_, kHdrFormat);
            !pipeline) {
            return pipeline.error();
        }
        TaaHistory* found = find_taa_history(target);
        if (found == nullptr) {
            found = &taa_histories_.emplace_back(target, TaaHistory{}).second;
        }
        TaaHistory& history = *found;
        if (history.color[0] != nullptr && history.width == width && history.height == height) {
            return {};
        }
        release_taa_textures(history);
        history = TaaHistory{};
        for (std::size_t i = 0; i < 2; ++i) {
            auto color = pass_texture(width, height, kHdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                                      1, "TAA's frames before");
            if (!color) {
                release_taa_textures(history);
                return color.error();
            }
            history.color.at(i) = color.value();
            auto velocity = pass_texture(width, height, kVelocityFormat,
                                         SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1, "TAA's motion");
            if (!velocity) {
                release_taa_textures(history);
                return velocity.error();
            }
            history.velocity.at(i) = velocity.value();
        }
        history.width = width;
        history.height = height;
        return {};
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
        for (SDL_GPUTexture*& texture : history.color) {
            if (texture != nullptr) {
                pending_release_.push_back(std::exchange(texture, nullptr));
            }
        }
        for (SDL_GPUTexture*& texture : history.velocity) {
            if (texture != nullptr) {
                pending_release_.push_back(std::exchange(texture, nullptr));
            }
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

    void add_taa_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands, TaaHistory& history,
                        const Mat4& view_projection, detail::GraphResource world_res,
                        detail::GraphResource prepass_depth_res,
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
        auto pipeline = fullscreen_pipeline(taa_pipelines_, taa_shaders_, kHdrFormat);
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        if (primed && pipeline) {
            const TaaUniforms uniforms = taa_uniforms(sw, sh);
            SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
            SDL_GPUGraphicsPipeline* pipe = pipeline.value();
            fb->graph.add_pass(
                {.name = "taa resolve",
                 .kind = GraphPassKind::Render,
                 .reads = {world_res, prepass_depth_res, vel_next_res, vel_last, color_last},
                 .writes = {color_next}},
                [fb, commands, world_res, prepass_depth_res, vel_next_res, vel_last, color_last,
                 color_next, pipe, uniforms, nearest](const detail::GraphContext&) {
                    SDL_GPUColorTargetInfo color{};
                    color.texture = fb->tex(color_next);
                    color.load_op = SDL_GPU_LOADOP_DONT_CARE;
                    color.store_op = SDL_GPU_STOREOP_STORE;
                    SDL_GPURenderPass* render =
                        SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
                    SDL_BindGPUGraphicsPipeline(render, pipe);
                    SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                                   static_cast<std::uint32_t>(sizeof(uniforms)));
                    const std::array<SDL_GPUTextureSamplerBinding, 5> bindings{{
                        {.texture = fb->tex(world_res), .sampler = nearest},
                        {.texture = fb->tex(prepass_depth_res), .sampler = nearest},
                        {.texture = fb->tex(vel_next_res), .sampler = nearest},
                        {.texture = fb->tex(vel_last), .sampler = nearest},
                        {.texture = fb->tex(color_last), .sampler = nearest},
                    }};
                    SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                                static_cast<std::uint32_t>(bindings.size()));
                    SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
                    SDL_EndGPURenderPass(render);
                });
            fb->graph.add_pass(
                {.name = "taa copy",
                 .kind = GraphPassKind::Copy,
                 .reads = {color_next},
                 .writes = {world_res}},
                [fb, commands, color_next, world_res, sw, sh](const detail::GraphContext&) {
                    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
                    SDL_GPUTextureLocation from{};
                    SDL_GPUTextureLocation to{};
                    from.texture = fb->tex(color_next);
                    to.texture = fb->tex(world_res);
                    SDL_CopyGPUTextureToTexture(copy, &from, &to, sw, sh, 1, false);
                    SDL_EndGPUCopyPass(copy);
                });
        } else {
            fb->graph.add_pass(
                {.name = "taa prime",
                 .kind = GraphPassKind::Copy,
                 .reads = {world_res},
                 .writes = {color_next}},
                [fb, commands, world_res, color_next, sw, sh](const detail::GraphContext&) {
                    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
                    SDL_GPUTextureLocation from{};
                    SDL_GPUTextureLocation to{};
                    from.texture = fb->tex(world_res);
                    to.texture = fb->tex(color_next);
                    SDL_CopyGPUTextureToTexture(copy, &from, &to, sw, sh, 1, false);
                    SDL_EndGPUCopyPass(copy);
                });
        }
        history.last = next;
        history.view_projection = view_projection;
        history.primed = true;
        ++history.frames;
    }

    static std::array<std::uint32_t, 2> scene_size(const Frame& frame, std::uint32_t width,
                                                   std::uint32_t height) {
        if (frame.scene && uses_fsr2(*frame.scene)) {
            return fsr2_render_size(*frame.scene, width, height);
        }
        return {width, height};
    }

    Result<void> prepare_fsr2(TextureId target, const std::array<std::uint32_t, 4>& sizes,
                              bool fsr3, bool metalfx, const std::string& added) {
        metalfx = metalfx && added.empty();
        const bool external = metalfx || !added.empty();
        fsr3 = fsr3 && !external;
        if (auto made = fsr3 ? make_fsr3_pipelines() : make_fsr2_pipelines(); !made) {
            return made;
        }
        const std::uint32_t render_width = sizes[0];
        const std::uint32_t render_height = sizes[1];
        const std::uint32_t width = sizes[2];
        const std::uint32_t height = sizes[3];
        const auto texture = [&](std::uint32_t w, std::uint32_t h, SDL_GPUTextureFormat format,
                                 SDL_GPUTexture*& made,
                                 SDL_GPUTextureUsageFlags usage =
                                     SDL_GPU_TEXTUREUSAGE_COLOR_TARGET) -> Result<void> {
            auto created = pass_texture(w, h, format, usage, 1, "FSR 2");
            if (!created) {
                return created.error();
            }
            made = created.value();
            return {};
        };
        using Made =
            std::tuple<std::uint32_t, std::uint32_t, SDL_GPUTextureFormat, SDL_GPUTexture**>;
        Fsr2Textures& t = fsr2_textures_;
        if (t.reconstructed == nullptr || t.sizes != sizes || t.fsr3 != fsr3 ||
            t.external != external) {
            release_fsr2_textures();
            SDL_GPUBufferCreateInfo buffer{};
            buffer.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
                           SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
            buffer.size = render_width * render_height * 4;
            t.reconstructed = SDL_CreateGPUBuffer(device_, &buffer);
            if (t.reconstructed == nullptr) {
                release_fsr2_textures();
                return sdl_error("creating FSR 2's depth buffer failed");
            }
            t.sizes = sizes;
            t.fsr3 = fsr3;
            t.external = external;
        }
        Fsr2Frames* found = find_fsr2_frames(target);
        if (found == nullptr) {
            found = &fsr2_frames_.emplace_back(target, Fsr2Frames{}).second;
        }
        Fsr2Frames& frames = *found;
        if (frames.dilated_motion[0] != nullptr || frames.color[0] != nullptr) {
            if (frames.sizes == sizes && frames.fsr3 == fsr3 && frames.metalfx == metalfx &&
                frames.added == added) {
                return {};
            }
        }
        release_fsr2_frames(frames);
        frames = Fsr2Frames{};
        for (std::size_t i = 0; i < 2; ++i) {
            std::vector<Made> made;
            if (external) {
                made = {{render_width, render_height, kFsr2DilateTargets[1],
                         &frames.dilated_motion.at(i)}};
            } else if (fsr3) {
                made = {
                    {width, height, kFsr3AccumulateTargets[0], &frames.color.at(i)},
                    {render_width, render_height, kFsr3PrepareTargets[3], &frames.luma.at(i)},
                    {render_width, render_height, kFsr3ReactivityTargets[1],
                     &frames.accumulation.at(i)},
                    {render_width, render_height, kFsr3InstabilityTargets[0], &frames.lumas.at(i)},
                };
            } else {
                made = {
                    {width, height, kFsr2AccumulateTargets[0], &frames.color.at(i)},
                    {width, height, kFsr2AccumulateTargets[1], &frames.lock_status.at(i)},
                    {width, height, kFsr2AccumulateTargets[2], &frames.luma_history.at(i)},
                    {render_width, render_height, kFsr2DilateTargets[1],
                     &frames.dilated_motion.at(i)},
                };
            }
            for (const auto& [w, h, format, slot] : made) {
                if (auto created = texture(w, h, format, *slot); !created) {
                    release_fsr2_frames(frames);
                    return created;
                }
            }
        }
        frames.sizes = sizes;
        frames.fsr3 = fsr3;
        frames.metalfx = metalfx;
        if (!added.empty()) {
            const std::optional<UpscalerInfo> info = find_upscaler(added);
            if (info && info->make_temporal) {
                frames.temporal = info->make_temporal();
            }
            if (frames.temporal == nullptr) {
                release_fsr2_frames(frames);
                return make_error(ErrorCode::InvalidArgument,
                                  "temporal upscaler " + added + " made nothing");
            }
            frames.added = added;
        }
        return {};
    }

    Result<void> make_fsr2_pipelines() {
        for (std::size_t i = 0; i < kFsr2Passes; ++i) {
            if (fsr2_pipelines_.at(i) != nullptr) {
                continue;
            }
            const Fsr2PassCode pass = fsr2_pass_code(static_cast<Fsr2Pass>(i));
            std::array<SDL_GPUShader*, 2>& stages = fsr2_shaders_.at(i);
            if (stages[0] == nullptr) {
                auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, pass.code, 0, 0);
                if (!vertex) {
                    return vertex.error();
                }
                auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, pass.code,
                                                pass.samplers, 1, pass.storage_buffers);
                if (!fragment) {
                    SDL_ReleaseGPUShader(device_, vertex.value());
                    return fragment.error();
                }
                stages = {vertex.value(), fragment.value()};
            }
            std::array<SDL_GPUColorTargetDescription, 3> colors{};
            for (std::size_t target = 0; target < pass.targets.size(); ++target) {
                colors.at(target).format = pass.targets[target];
            }
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = stages[0];
            info.fragment_shader = stages[1];
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.target_info.color_target_descriptions = colors.data();
            info.target_info.num_color_targets = static_cast<std::uint32_t>(pass.targets.size());
            fsr2_pipelines_.at(i) = SDL_CreateGPUGraphicsPipeline(device_, &info);
            if (fsr2_pipelines_.at(i) == nullptr) {
                return sdl_error("creating FSR 2's pipelines failed");
            }
        }
        if (fsr2_reconstruct_ == nullptr) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_samplers = 2;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 1;
            info.threadcount_x = kFsr2Threads;
            info.threadcount_y = kFsr2Threads;
            info.threadcount_z = 1;
            auto made = create_compute_pipeline(info, shaders::kFsr2ReconstructComputeSpirv,
                                                shaders::kFsr2ReconstructComputeMsl,
                                                shaders::kFsr2ReconstructHlsl, "FSR 2 reconstruct");
            if (!made) {
                return made.error();
            }
            fsr2_reconstruct_ = made.value();
        }
        return {};
    }

    Result<void> make_fsr3_pipelines() {
        if (auto made = make_fsr2_pipelines(); !made) {
            return made;
        }
        for (std::size_t i = 0; i < kFsr3Passes; ++i) {
            if (fsr3_pipelines_.at(i) != nullptr) {
                continue;
            }
            const Fsr2PassCode pass = fsr3_pass_code(static_cast<Fsr3Pass>(i));
            std::array<SDL_GPUShader*, 2>& stages = fsr3_shaders_.at(i);
            if (stages[0] == nullptr) {
                auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, pass.code, 0, 0);
                if (!vertex) {
                    return vertex.error();
                }
                auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, pass.code,
                                                pass.samplers, 1, pass.storage_buffers);
                if (!fragment) {
                    SDL_ReleaseGPUShader(device_, vertex.value());
                    return fragment.error();
                }
                stages = {vertex.value(), fragment.value()};
            }
            std::array<SDL_GPUColorTargetDescription, 4> colors{};
            for (std::size_t target = 0; target < pass.targets.size(); ++target) {
                colors.at(target).format = pass.targets[target];
            }
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = stages[0];
            info.fragment_shader = stages[1];
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.target_info.color_target_descriptions = colors.data();
            info.target_info.num_color_targets = static_cast<std::uint32_t>(pass.targets.size());
            fsr3_pipelines_.at(i) = SDL_CreateGPUGraphicsPipeline(device_, &info);
            if (fsr3_pipelines_.at(i) == nullptr) {
                return sdl_error("creating FSR 3's pipelines failed");
            }
        }
        if (fsr3_reconstruct_ == nullptr) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_samplers = 2;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 1;
            info.threadcount_x = kFsr2Threads;
            info.threadcount_y = kFsr2Threads;
            info.threadcount_z = 1;
            auto made = create_compute_pipeline(info, shaders::kFsr3ReconstructComputeSpirv,
                                                shaders::kFsr3ReconstructComputeMsl,
                                                shaders::kFsr3ReconstructHlsl, "FSR 3 reconstruct");
            if (!made) {
                return made.error();
            }
            fsr3_reconstruct_ = made.value();
        }
        return {};
    }

    Result<void> generation_pipeline() {
        if (generation_pipeline_ != nullptr) {
            return {};
        }
        SDL_GPUComputePipelineCreateInfo info{};
        info.entrypoint = "cs_main";
        info.num_samplers = 2;
        info.num_readwrite_storage_buffers = 2;
        info.num_uniform_buffers = 1;
        info.threadcount_x = 8;
        info.threadcount_y = 8;
        info.threadcount_z = 1;
        auto made = create_compute_pipeline(info, shaders::kFrameGenerationComputeSpirv,
                                            shaders::kFrameGenerationComputeMsl,
                                            shaders::kFrameGenerationHlsl, "frame generation");
        if (!made) {
            return made.error();
        }
        generation_pipeline_ = made.value();
        return {};
    }

    Result<SDL_GPUGraphicsPipeline*> generation_draw_pipeline(SDL_GPUTextureFormat format) {
        if (generation_draw_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kFrameGenerationDrawVertexSpirv,
                                  .fragment_spirv = shaders::kFrameGenerationDrawFragmentSpirv,
                                  .vertex_msl = shaders::kFrameGenerationDrawVertexMsl,
                                  .fragment_msl = shaders::kFrameGenerationDrawFragmentMsl,
                                  .hlsl = shaders::kFrameGenerationDrawHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 0, 1, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            generation_draw_shaders_ = {vertex.value(), fragment.value()};
        }
        return fullscreen_pipeline(generation_draw_pipelines_, generation_draw_shaders_, format);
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

    void release_generation_frames(GenerationFrames& frames) {
        for (SDL_GPUBuffer** buffer : {&frames.words, &frames.atoms}) {
            if (*buffer != nullptr) {
                pending_buffers_.push_back(std::exchange(*buffer, nullptr));
            }
        }
        if (frames.velocity != nullptr) {
            pending_release_.push_back(std::exchange(frames.velocity, nullptr));
        }
        for (SDL_GPUTexture** kept : {&frames.kept_depth, &frames.kept_motion}) {
            if (*kept != nullptr) {
                pending_release_.push_back(std::exchange(*kept, nullptr));
            }
        }
    }

    Result<void> keep_for_generator(SDL_GPUCommandBuffer* commands, GenerationFrames& frames,
                                    SDL_GPUTexture* motion) {
        const std::array<std::uint32_t, 2> size{scene_width_, scene_height_};
        if (frames.kept_depth == nullptr || frames.kept_size != size) {
            for (SDL_GPUTexture** kept : {&frames.kept_depth, &frames.kept_motion}) {
                if (*kept != nullptr) {
                    pending_release_.push_back(std::exchange(*kept, nullptr));
                }
            }
            auto depth = pass_texture(size[0], size[1], depth_format_,
                                      SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, 1,
                                      "the frame generator's depth");
            if (!depth) {
                return depth.error();
            }
            frames.kept_depth = depth.value();
            auto vectors =
                pass_texture(size[0], size[1], kVelocityFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                             1, "the frame generator's motion vectors");
            if (!vectors) {
                return vectors.error();
            }
            frames.kept_motion = vectors.value();
            frames.kept_size = size;
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const std::array<std::pair<SDL_GPUTexture*, SDL_GPUTexture*>, 2> copies{{
            {active_targets_.prepass_depth, frames.kept_depth},
            {motion, frames.kept_motion},
        }};
        for (const auto& [source, destination] : copies) {
            SDL_GPUTextureLocation from{};
            from.texture = source;
            SDL_GPUTextureLocation to{};
            to.texture = destination;
            SDL_CopyGPUTextureToTexture(copy, &from, &to, size[0], size[1], 1, false);
        }
        SDL_EndGPUCopyPass(copy);
        frames.kept_now = true;
        return {};
    }

    MotionBlurFrames* find_motion_blur_frames(TextureId target) {
        for (auto& [id, frames] : motion_blur_frames_) {
            if (id == target) {
                return &frames;
            }
        }
        return nullptr;
    }

    Result<void> prepare_motion_blur(TextureId target, const std::array<std::uint32_t, 2>& render,
                                     bool own_motion) {
        MotionBlurFrames* frames = find_motion_blur_frames(target);
        if (frames == nullptr) {
            frames = &motion_blur_frames_.emplace_back(target, MotionBlurFrames{}).second;
        }
        if (own_motion && (frames->velocity == nullptr || frames->velocity_size != render)) {
            if (frames->velocity != nullptr) {
                pending_release_.push_back(std::exchange(frames->velocity, nullptr));
            }
            auto velocity =
                pass_texture(render[0], render[1], kVelocityFormat,
                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1, "motion blur's motion");
            if (!velocity) {
                return velocity.error();
            }
            frames->velocity = velocity.value();
            frames->velocity_size = render;
        }
        return {};
    }

    void forget_motion_blur_frames(TextureId target) {
        const auto it = std::ranges::find_if(
            motion_blur_frames_, [&](const auto& entry) { return entry.first == target; });
        if (it == motion_blur_frames_.end()) {
            return;
        }
        if (it->second.velocity != nullptr) {
            SDL_ReleaseGPUTexture(device_, it->second.velocity);
        }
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

    Result<void> generation_buffers(GenerationFrames& frames,
                                    const std::array<std::uint32_t, 2>& render,
                                    const std::array<std::uint32_t, 2>& display) {
        if (frames.words != nullptr && frames.layout.render == render &&
            frames.layout.display == display) {
            return {};
        }
        for (SDL_GPUBuffer** buffer : {&frames.words, &frames.atoms}) {
            if (*buffer != nullptr) {
                pending_buffers_.push_back(std::exchange(*buffer, nullptr));
            }
        }
        frames.layout = frame_generation_layout(render[0], render[1], display[0], display[1]);
        frames.fresh = true;
        frames.prepared = false;
        for (const auto& [buffer, words] : {std::pair{&frames.words, frames.layout.words},
                                            std::pair{&frames.atoms, frames.layout.atoms}}) {
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                         SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
                         SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
            info.size = words * 4;
            *buffer = SDL_CreateGPUBuffer(device_, &info);
            if (*buffer == nullptr) {
                auto error = sdl_error("creating frame generation's buffers failed");
                for (SDL_GPUBuffer** made : {&frames.words, &frames.atoms}) {
                    if (*made != nullptr) {
                        pending_buffers_.push_back(std::exchange(*made, nullptr));
                    }
                }
                return error;
            }
        }
        return {};
    }

    Result<void> prepare_generation(TextureId target, const std::array<std::uint32_t, 2>& render,
                                    const std::array<std::uint32_t, 2>& display, bool own_motion) {
        if (auto made = generation_pipeline(); !made) {
            return made;
        }
        GenerationFrames& frames = generation_frames(target);
        if (auto made = generation_buffers(frames, render, display); !made) {
            return made;
        }
        if (own_motion && (frames.velocity == nullptr || frames.velocity_size != render)) {
            if (frames.velocity != nullptr) {
                pending_release_.push_back(std::exchange(frames.velocity, nullptr));
            }
            auto velocity =
                pass_texture(render[0], render[1], kVelocityFormat,
                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1, "frame generation's motion");
            if (!velocity) {
                return velocity.error();
            }
            frames.velocity = velocity.value();
            frames.velocity_size = render;
        }
        return {};
    }

    void run_generation(SDL_GPUCommandBuffer* commands, GenerationFrames& frames,
                        const std::vector<FrameGenerationDispatch>& plan, SDL_GPUTexture* source,
                        SDL_GPUTexture* motion) {
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        const std::array<SDL_GPUTextureSamplerBinding, 2> textures{{
            {.texture = source, .sampler = nearest},
            {.texture = motion != nullptr ? motion : source, .sampler = nearest},
        }};
        const std::array<SDL_GPUStorageBufferReadWriteBinding, 2> buffers{{
            {.buffer = frames.words, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0},
            {.buffer = frames.atoms, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0},
        }};
        for (const FrameGenerationDispatch& dispatch : plan) {
            SDL_GPUComputePass* compute =
                SDL_BeginGPUComputePass(commands, nullptr, 0, buffers.data(), 2);
            SDL_BindGPUComputePipeline(compute, generation_pipeline_);
            SDL_BindGPUComputeSamplers(compute, 0, textures.data(), 2);
            SDL_PushGPUComputeUniformData(commands, 0, &dispatch.uniforms,
                                          static_cast<std::uint32_t>(sizeof(dispatch.uniforms)));
            SDL_DispatchGPUCompute(compute, dispatch.groups[0], dispatch.groups[1],
                                   dispatch.groups[2]);
            SDL_EndGPUComputePass(compute);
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
        frames->kept = frames->kept_now;
        frames->kept_now = false;
        frames->scene_projection = scene != nullptr ? scene->projection : kNoCamera;
        frames->scene_camera = scene != nullptr ? scene->camera : kNoCamera;
        frames->primed = scene != nullptr;
        if (scene != nullptr) {
            frames->view_projection = multiply(scene->projection, scene->camera);
        }
    }

    Result<void> prepare_volumetric_fog(TextureId target, SDL_GPUTextureFormat format,
                                        const std::array<std::uint32_t, 3>& size) {
        if (fog_pipeline_ == nullptr) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_samplers = 4;
            info.num_readonly_storage_buffers = 4;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 2;
            info.threadcount_x = kFogThreads;
            info.threadcount_y = kFogThreads;
            info.threadcount_z = 1;
            auto made = create_compute_pipeline(info, shaders::kVolumetricFogComputeSpirv,
                                                shaders::kVolumetricFogComputeMsl,
                                                shaders::kVolumetricFogHlsl, "volumetric fog");
            if (!made) {
                return made.error();
            }
            fog_pipeline_ = made.value();
        }
        if (fog_sky_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kVolumetricFogSkyVertexSpirv,
                                  .fragment_spirv = shaders::kVolumetricFogSkyFragmentSpirv,
                                  .vertex_msl = shaders::kVolumetricFogSkyVertexMsl,
                                  .fragment_msl = shaders::kVolumetricFogSkyFragmentMsl,
                                  .hlsl = shaders::kVolumetricFogSkyHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 0, 1, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            fog_sky_shaders_ = {vertex.value(), fragment.value()};
        }
        if (fog_sky_pipeline(format) == nullptr) {
            SDL_GPUColorTargetDescription color{};
            color.format = format;
            color.blend_state.enable_blend = true;
            color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
            color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
            color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = fog_sky_shaders_[0];
            info.fragment_shader = fog_sky_shaders_[1];
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_EQUAL;
            info.depth_stencil_state.enable_depth_test = true;
            info.depth_stencil_state.enable_depth_write = false;
            info.target_info.color_target_descriptions = &color;
            info.target_info.num_color_targets = 1;
            info.target_info.has_depth_stencil_target = true;
            info.target_info.depth_stencil_format = depth_format_;
            SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
            if (pipeline == nullptr) {
                return sdl_error("creating the volumetric fog's sky pipeline failed");
            }
            fog_sky_pipelines_.emplace_back(format, pipeline);
        }
        const auto buffer = [&](std::uint32_t bytes, SDL_GPUBuffer*& made) -> Result<void> {
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                         SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
                         SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
            info.size = bytes;
            made = SDL_CreateGPUBuffer(device_, &info);
            if (made == nullptr) {
                return sdl_error("creating the volumetric fog's buffers failed");
            }
            return {};
        };
        FogFrames* found = find_fog_frames(target);
        if (found == nullptr) {
            found = &fog_frames_.emplace_back(target, FogFrames{}).second;
        }
        FogFrames& frames = *found;
        if (frames.fog != nullptr && frames.size == size) {
            return {};
        }
        release_fog_frames(frames);
        frames = FogFrames{};
        const auto bytes =
            static_cast<std::uint32_t>(std::size_t{size[0]} * size[1] * size[2] * sizeof(Float4));
        for (SDL_GPUBuffer** slot :
             {frames.density.data(), &frames.density[1], &frames.scratch, &frames.fog}) {
            if (auto made = buffer(bytes, *slot); !made) {
                release_fog_frames(frames);
                return made;
            }
        }
        frames.size = size;
        return {};
    }

    SDL_GPUGraphicsPipeline* fog_sky_pipeline(SDL_GPUTextureFormat format) const {
        for (const auto& [made, pipeline] : fog_sky_pipelines_) {
            if (made == format) {
                return pipeline;
            }
        }
        return nullptr;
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
        for (SDL_GPUBuffer** buffer :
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

    Result<void> prepare_sdfgi(TextureId target) {
        if (sdfgi_pipeline_ == nullptr) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_samplers = 1;
            info.num_readonly_storage_buffers = 1;
            info.num_readwrite_storage_buffers = 5;
            info.num_uniform_buffers = 1;
            info.threadcount_x = kSdfgiThreads;
            info.threadcount_y = 1;
            info.threadcount_z = 1;
            auto made =
                create_compute_pipeline(info, shaders::kSdfgiComputeSpirv,
                                        shaders::kSdfgiComputeMsl, shaders::kSdfgiHlsl, "SDFGI");
            if (!made) {
                return made.error();
            }
            sdfgi_pipeline_ = made.value();
        }
        if (sdfgi_voxelize_pipeline_ == nullptr) {
            SDL_GPUComputePipelineCreateInfo info{};
            info.entrypoint = "cs_main";
            info.num_samplers = 2;
            info.num_readonly_storage_buffers = 2;
            info.num_readwrite_storage_buffers = 1;
            info.num_uniform_buffers = 1;
            info.threadcount_x = kSdfgiThreads;
            info.threadcount_y = 1;
            info.threadcount_z = 1;
            auto made = create_compute_pipeline(
                info, shaders::kSdfgiVoxelizeComputeSpirv, shaders::kSdfgiVoxelizeComputeMsl,
                shaders::kSdfgiVoxelizeHlsl, "SDFGI's voxelization");
            if (!made) {
                return made.error();
            }
            sdfgi_voxelize_pipeline_ = made.value();
        }
        if (sdfgi_gather_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kSdfgiGatherVertexSpirv,
                                  .fragment_spirv = shaders::kSdfgiGatherFragmentSpirv,
                                  .vertex_msl = shaders::kSdfgiGatherVertexMsl,
                                  .fragment_msl = shaders::kSdfgiGatherFragmentMsl,
                                  .hlsl = shaders::kSdfgiGatherHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 2, 1, 4);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            sdfgi_gather_shaders_ = {vertex.value(), fragment.value()};
        }
        if (sdfgi_gather_pipeline_ == nullptr) {
            std::array<SDL_GPUColorTargetDescription, 2> colors{};
            colors[0].format = kHdrFormat;
            colors[1].format = kHdrFormat;
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = sdfgi_gather_shaders_[0];
            info.fragment_shader = sdfgi_gather_shaders_[1];
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.target_info.color_target_descriptions = colors.data();
            info.target_info.num_color_targets = 2;
            sdfgi_gather_pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &info);
            if (sdfgi_gather_pipeline_ == nullptr) {
                return sdl_error("creating SDFGI's gather pipeline failed");
            }
        }
        if (find_sdfgi_frames(target) == nullptr) {
            sdfgi_frames_.emplace_back(target, SdfgiFrames{});
        }
        return {};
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
        for (SDL_GPUBuffer*& buffer : frames.buffers) {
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

    Result<void> make_sdfgi_buffers(SdfgiFrames& frames, const SdfgiLayout& layout) {
        release_sdfgi_buffers(frames);
        const std::array<std::uint64_t, 5> words{std::uint64_t{layout.cells} * layout.cascades,
                                                 std::uint64_t{layout.fields} * layout.cascades,
                                                 std::uint64_t{layout.probes} * layout.cascades,
                                                 std::uint64_t{layout.history} * layout.cascades,
                                                 std::uint64_t{layout.scratch}};
        for (std::size_t i = 0; i < words.size(); ++i) {
            const std::uint64_t bytes = words.at(i) * sizeof(std::uint32_t);
            if (bytes > std::numeric_limits<std::uint32_t>::max()) {
                release_sdfgi_buffers(frames);
                return Error{
                    ErrorCode::InvalidArgument,
                    "SDFGI's " + std::to_string(layout.cascades) + " cascades of " +
                        std::to_string(layout.size) +
                        " cells a side need buffers over 4 GiB; use fewer or smaller cascades"};
            }
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                         SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
                         SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
            info.size = static_cast<std::uint32_t>(std::max<std::uint64_t>(bytes, 4));
            frames.buffers.at(i) = SDL_CreateGPUBuffer(device_, &info);
            if (frames.buffers.at(i) == nullptr) {
                release_sdfgi_buffers(frames);
                return sdl_error("creating SDFGI's buffers failed");
            }
        }
        frames.layout = layout;
        return {};
    }

    bool draw_sdfgi(SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                    const MeshSceneUniforms& lights, const Mat4& view_projection) {
        SdfgiFrames* frames = find_sdfgi_frames(frame_.target);
        if (frames == nullptr || sdfgi_pipeline_ == nullptr) {
            return false;
        }
        const std::vector<RayDraw> draws = ray_draws(true);
        std::uint64_t key = 0xCBF29CE484222325ULL;
        const auto hash = [&key](const auto& value) {
            std::array<unsigned char, sizeof(value)> bytes{};
            std::memcpy(bytes.data(), &value, sizeof(value));
            for (const unsigned char byte : bytes) {
                key ^= byte;
                key *= 0x100000001B3ULL;
            }
        };
        for (const RayDraw& draw : draws) {
            hash(draw.mesh);
            hash(draw.version);
            hash(draw.first_index);
            hash(draw.index_count);
            hash(draw.transform);
            hash(draw.shadows);
            hash(draw.surface);
            hash(draw.uv1);
            for (const RayTexture& texture : draw.textures) {
                hash(reinterpret_cast<std::uintptr_t>(texture.texture));
                hash(texture.nearest);
                hash(texture.repeat);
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
        const SdfgiEnvironment environment{.ambient = path.ambient,
                                           .sky = path.environment_sky && radiance_used(scene),
                                           .to_sky = path.to_sky,
                                           .sky_energy = lights.sky[2],
                                           .sky_share = path.sky_share};
        const std::vector<std::uint32_t> items =
            sdfgi_items(frames->state, layout, std::span<const SdfgiLight>(sdfgi_lit));
        SDL_GPUCopyPass* upload = SDL_BeginGPUCopyPass(commands);
        auto uploaded = upload_storage(upload, sdfgi_items_, std::as_bytes(std::span(items)));
        SDL_EndGPUCopyPass(upload);
        if (!uploaded) {
            if (!sdfgi_failure_logged_) {
                log::warn("uploading SDFGI's items failed; the frame draws without it",
                          {{"error", uploaded.error().message}});
                sdfgi_failure_logged_ = true;
            }
            frames->state = {};
            return false;
        }
        const std::array<SDL_GPUBuffer*, 5>& buffers = frames->buffers;
        const auto at = [&](SdfgiBuffer buffer) {
            return buffers.at(static_cast<std::size_t>(buffer));
        };
        const SDL_GPUTextureSamplerBinding radiance{
            .texture = radiance_used(scene) ? radiance_.filtered : no_radiance_,
            .sampler = radiance_sampler_};
        const auto written = [](SDL_GPUBuffer* buffer) {
            return SDL_GPUStorageBufferReadWriteBinding{
                .buffer = buffer, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0};
        };
        const std::array<SDL_GPUStorageBufferReadWriteBinding, 5> outputs{
            written(at(SdfgiBuffer::Cells)), written(at(SdfgiBuffer::Fields)),
            written(at(SdfgiBuffer::Probes)), written(at(SdfgiBuffer::Scratch)),
            written(at(SdfgiBuffer::History))};
        const std::uint32_t n = layout.cell_count();
        for (const SdfgiStep& step :
             sdfgi_steps(frames->state, plan, layout, static_cast<std::uint32_t>(sdfgi_lit.size()),
                         environment)) {
            switch (step.kind) {
            case SdfgiStep::Kind::Dispatch: {
                SDL_GPUComputePass* compute =
                    SDL_BeginGPUComputePass(commands, nullptr, 0, outputs.data(),
                                            static_cast<std::uint32_t>(outputs.size()));
                SDL_BindGPUComputePipeline(compute, sdfgi_pipeline_);
                SDL_BindGPUComputeSamplers(compute, 0, &radiance, 1);
                SDL_BindGPUComputeStorageBuffers(compute, 0, &sdfgi_items_.buffer, 1);
                SDL_PushGPUComputeUniformData(commands, 0, &step.uniforms,
                                              static_cast<std::uint32_t>(sizeof(step.uniforms)));
                const std::array<std::uint32_t, 2> groups = sdfgi_groups(step.uniforms.step[3]);
                SDL_DispatchGPUCompute(compute, groups[0], groups[1], 1);
                SDL_EndGPUComputePass(compute);
                break;
            }
            case SdfgiStep::Kind::Voxelize: {
                const SDL_GPUStorageBufferReadWriteBinding sums = written(at(SdfgiBuffer::Scratch));
                SDL_GPUComputePass* compute =
                    SDL_BeginGPUComputePass(commands, nullptr, 0, &sums, 1);
                SDL_BindGPUComputePipeline(compute, sdfgi_voxelize_pipeline_);
                for (const RayDraw& draw : draws) {
                    const std::uint64_t threads = std::uint64_t{draw.index_count / 3} * layout.size;
                    if (draw.shadows == ShadowCasting::ShadowsOnly || draw.vertices == nullptr ||
                        draw.indices == nullptr || threads == 0 ||
                        threads > std::numeric_limits<std::uint32_t>::max()) {
                        continue;
                    }
                    const SdfgiVoxelizeUniforms uniforms = sdfgi_voxelize_uniforms(
                        step, draw.transform, draw.normal_model, draw.surface, draw.uv1,
                        draw.first_index, draw.index_count);
                    const auto texture = [&](std::size_t slot) {
                        const RayTexture& made = draw.textures.at(slot);
                        return SDL_GPUTextureSamplerBinding{
                            .texture = made.texture != nullptr ? made.texture : white_,
                            .sampler = sampler_for(
                                {.filter = made.nearest ? Filter::Nearest : Filter::Linear,
                                 .repeat = made.repeat})};
                    };
                    const std::array<SDL_GPUTextureSamplerBinding, 2> textures{texture(0),
                                                                               texture(3)};
                    SDL_BindGPUComputeSamplers(compute, 0, textures.data(), 2);
                    const std::array<SDL_GPUBuffer*, 2> mesh{draw.vertices, draw.indices};
                    SDL_BindGPUComputeStorageBuffers(compute, 0, mesh.data(), 2);
                    SDL_PushGPUComputeUniformData(commands, 0, &uniforms,
                                                  static_cast<std::uint32_t>(sizeof(uniforms)));
                    const std::array<std::uint32_t, 2> groups =
                        sdfgi_groups(static_cast<std::uint32_t>(threads));
                    SDL_DispatchGPUCompute(compute, groups[0], groups[1], 1);
                }
                SDL_EndGPUComputePass(compute);
                break;
            }
            case SdfgiStep::Kind::CopyCells: {
                SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
                const SDL_GPUBufferLocation from{.buffer = at(SdfgiBuffer::Fields),
                                                 .offset = step.cascade * layout.fields *
                                                           std::uint32_t{sizeof(std::uint32_t)}};
                const SDL_GPUBufferLocation to{.buffer = at(SdfgiBuffer::Cells),
                                               .offset = step.cascade * layout.cells *
                                                         std::uint32_t{sizeof(std::uint32_t)}};
                SDL_CopyGPUBufferToBuffer(copy, &from, &to,
                                          n * 2 * std::uint32_t{sizeof(std::uint32_t)}, false);
                SDL_EndGPUCopyPass(copy);
                break;
            }
            }
        }
        const SdfgiGatherUniforms gather = sdfgi_gather_uniforms(
            frames->state, eye,
            ray_shadow_frame(scene, view_projection, scene_width_, scene_height_));
        std::array<SDL_GPUColorTargetInfo, 2> targets{};
        for (std::uint32_t i = 0; i < 2; ++i) {
            SDL_GPUColorTargetInfo& color = targets.at(i);
            color.texture = screen_.texture;
            color.layer_or_depth_plane = 5 + i;
            color.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
            color.load_op = SDL_GPU_LOADOP_CLEAR;
            color.store_op = SDL_GPU_STOREOP_STORE;
        }
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, targets.data(), 2, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, sdfgi_gather_pipeline_);
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        const std::array<SDL_GPUTextureSamplerBinding, 2> prepass{
            SDL_GPUTextureSamplerBinding{.texture = active_targets_.prepass_depth,
                                         .sampler = nearest},
            SDL_GPUTextureSamplerBinding{.texture = active_targets_.prepass_normals,
                                         .sampler = nearest}};
        SDL_BindGPUFragmentSamplers(pass, 0, prepass.data(), 2);
        const std::array<SDL_GPUBuffer*, 4> read{at(SdfgiBuffer::Cells), at(SdfgiBuffer::Fields),
                                                 at(SdfgiBuffer::Probes), sdfgi_items_.buffer};
        SDL_BindGPUFragmentStorageBuffers(pass, 0, read.data(), 4);
        SDL_PushGPUFragmentUniformData(commands, 0, &gather,
                                       static_cast<std::uint32_t>(sizeof(gather)));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
        return true;
    }

    void draw_volumetric_fog(SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                             const MeshSceneUniforms& lights, const ShadowPlan& plan,
                             FogFrames& frames) {
        FogUniforms uniforms =
            volumetric_fog_uniforms(scene, lights, scene_width_, scene_height_, frames.clock);
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        const bool voxel_gi = uniforms.items[1] > 0;
        const std::array<SDL_GPUTextureSamplerBinding, 4> textures{{
            {.texture = plan.directional_size != 0 ? shadow_atlases_[0].texture : no_shadows_,
             .sampler = nearest},
            {.texture = plan.positional_size != 0 ? shadow_atlases_[1].texture : no_shadows_,
             .sampler = nearest},
            {.texture = radiance_used(scene) ? radiance_.filtered : no_radiance_,
             .sampler = radiance_sampler_},
            binding(voxel_gi ? scene.volumetric_fog.voxel_gi_atlas : TextureId::None, false),
        }};
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
        const auto pass = [&](FogPass which, SDL_GPUBuffer* source, SDL_GPUBuffer* target,
                              std::uint32_t depth) {
            uniforms.size[3] = static_cast<std::uint32_t>(which);
            const SDL_GPUStorageBufferReadWriteBinding output{
                .buffer = target, .cycle = false, .padding1 = 0, .padding2 = 0, .padding3 = 0};
            SDL_GPUComputePass* compute = SDL_BeginGPUComputePass(commands, nullptr, 0, &output, 1);
            SDL_BindGPUComputePipeline(compute, fog_pipeline_);
            SDL_BindGPUComputeSamplers(compute, 0, textures.data(),
                                       static_cast<std::uint32_t>(textures.size()));
            const std::array inputs{cluster_lights_.buffer, cluster_cells_.buffer,
                                    fog_items_.buffer, source};
            SDL_BindGPUComputeStorageBuffers(compute, 0, inputs.data(),
                                             static_cast<std::uint32_t>(inputs.size()));
            SDL_PushGPUComputeUniformData(commands, 0, &uniforms,
                                          static_cast<std::uint32_t>(sizeof(uniforms)));
            SDL_PushGPUComputeUniformData(commands, 1, plan.uniforms.get(),
                                          static_cast<std::uint32_t>(sizeof(MeshShadowUniforms)));
            SDL_DispatchGPUCompute(compute, (frames.size[0] + kFogThreads - 1) / kFogThreads,
                                   (frames.size[1] + kFogThreads - 1) / kFogThreads, depth);
            SDL_EndGPUComputePass(compute);
        };
        pass(FogPass::Density, frames.density.at(last), frames.density.at(next), frames.size[2]);
        SDL_GPUBuffer* gathered = frames.density.at(next);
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
        for (std::array<SDL_GPUTexture*, 2>* pair :
             {&frames.color, &frames.lock_status, &frames.luma_history, &frames.dilated_motion,
              &frames.luma, &frames.accumulation, &frames.lumas}) {
            for (SDL_GPUTexture*& texture : *pair) {
                if (texture != nullptr) {
                    pending_release_.push_back(std::exchange(texture, nullptr));
                }
            }
        }
        frames.scaler.reset();
        frames.temporal.reset();
        frames.added.clear();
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
        if (t.reconstructed != nullptr) {
            pending_buffers_.push_back(std::exchange(t.reconstructed, nullptr));
        }
        t.sizes = {};
    }

    static void clear_texture(SDL_GPUCommandBuffer* commands, SDL_GPUTexture* texture,
                              SDL_FColor clear = {0.0F, 0.0F, 0.0F, 0.0F}) {
        SDL_GPUColorTargetInfo color{};
        color.texture = texture;
        color.clear_color = clear;
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(commands, &color, 1, nullptr));
    }

    void add_fsr2_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                         Fsr2Frames& frames, const std::array<float, 2>& jitter,
                         detail::GraphResource color_res, detail::GraphResource depth_res,
                         detail::GraphResource velocity_res, detail::GraphResource out_res) {
        if (frames.fsr3) {
            add_fsr3_passes(fb, commands, scene, frames, jitter, color_res, depth_res, velocity_res,
                            out_res);
            return;
        }
        if (frames.metalfx || frames.temporal != nullptr) {
            add_external_upscale_passes(fb, commands, scene, frames, jitter, color_res, depth_res,
                                        velocity_res, out_res);
            return;
        }
        using detail::GraphPassKind;
        using detail::GraphResource;
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        const Fsr2Uniforms uniforms = fsr2_uniforms(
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
        const PostSize render_size{.width = scene_width_, .height = scene_height_};
        const PostSize display_size{.width = frame_width_, .height = frame_height_};
        const auto [mip_w, mip_h] = fsr2_luma_mip_size(scene_width_, scene_height_);
        const auto shape = [](SDL_GPUTextureFormat fmt, PostSize sz) {
            return color_shape(fmt, sz, SDL_GPUTextureFormatTexelBlockSize(fmt));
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
        const GraphResource reconstructed = fb->import("fsr_reconstructed", nullptr);
        SDL_GPUBuffer* recon_buf = fsr2_textures_.reconstructed;
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        if (frames.clock.frames == 0) {
            fb->graph.add_pass(
                {.name = "fsr2_clear_history",
                 .kind = GraphPassKind::Render,
                 .reads = {},
                 .writes = {hist_color_last, hist_lock_last, hist_luma_last, hist_motion_last}},
                [fb, commands, hist_color_last, hist_lock_last, hist_luma_last,
                 hist_motion_last](const detail::GraphContext&) {
                    for (const GraphResource r :
                         {hist_color_last, hist_lock_last, hist_luma_last, hist_motion_last}) {
                        clear_texture(commands, fb->tex(r));
                    }
                });
        }
        const auto add_draw = [&](std::string_view name, Fsr2Pass which,
                                  std::vector<GraphResource> reads,
                                  const std::vector<GraphResource>& writes,
                                  std::vector<GraphResource> sources, bool with_storage = false) {
            SDL_GPUGraphicsPipeline* pipe = fsr2_pipelines_.at(static_cast<std::size_t>(which));
            fb->graph.add_pass(
                {.name = std::string(name),
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = writes},
                [fb, commands, pipe, uniforms, nearest, recon_buf, with_storage, writes,
                 sources = std::move(sources)](const detail::GraphContext&) {
                    std::array<SDL_GPUColorTargetInfo, 3> colors{};
                    std::size_t count = 0;
                    for (const GraphResource target : writes) {
                        SDL_GPUColorTargetInfo& color = colors.at(count++);
                        color.texture = fb->tex(target);
                        color.load_op = SDL_GPU_LOADOP_DONT_CARE;
                        color.store_op = SDL_GPU_STOREOP_STORE;
                    }
                    SDL_GPURenderPass* render = SDL_BeginGPURenderPass(
                        commands, colors.data(), static_cast<std::uint32_t>(count), nullptr);
                    SDL_BindGPUGraphicsPipeline(render, pipe);
                    SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                                   static_cast<std::uint32_t>(sizeof(uniforms)));
                    std::array<SDL_GPUTextureSamplerBinding, 8> bindings{};
                    std::size_t bound = 0;
                    for (const GraphResource source : sources) {
                        bindings.at(bound++) = {.texture = fb->tex(source), .sampler = nearest};
                    }
                    SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                                static_cast<std::uint32_t>(bound));
                    if (with_storage) {
                        SDL_BindGPUFragmentStorageBuffers(render, 0, &recon_buf, 1);
                    }
                    SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
                    SDL_EndGPURenderPass(render);
                });
        };
        add_draw("fsr2_luma", Fsr2Pass::Luma, {color_res}, {luma_mip}, {color_res});
        add_draw("fsr2_dilate", Fsr2Pass::Dilate, {depth_res, velocity_res, color_res},
                 {dilated_depth, hist_motion_next, lock_luma},
                 {depth_res, velocity_res, color_res});
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        SDL_GPUComputePipeline* recon_pipe = fsr2_reconstruct_;
        for (const std::int32_t step : {0, 1}) {
            Fsr2Uniforms stepped = uniforms;
            stepped.options[2] = step;
            fb->graph.add_pass(
                {.name = step == 0 ? "fsr2_reconstruct_clear" : "fsr2_reconstruct_scatter",
                 .kind = GraphPassKind::Compute,
                 .reads = {dilated_depth, hist_motion_next},
                 .writes = {reconstructed}},
                [fb, commands, recon_pipe, recon_buf, dilated_depth, hist_motion_next, nearest,
                 stepped, sw, sh](const detail::GraphContext&) {
                    const std::array<SDL_GPUTextureSamplerBinding, 2> dilated{{
                        {.texture = fb->tex(dilated_depth), .sampler = nearest},
                        {.texture = fb->tex(hist_motion_next), .sampler = nearest},
                    }};
                    const SDL_GPUStorageBufferReadWriteBinding buffer{.buffer = recon_buf,
                                                                      .cycle = false,
                                                                      .padding1 = 0,
                                                                      .padding2 = 0,
                                                                      .padding3 = 0};
                    SDL_GPUComputePass* compute =
                        SDL_BeginGPUComputePass(commands, nullptr, 0, &buffer, 1);
                    SDL_BindGPUComputePipeline(compute, recon_pipe);
                    SDL_BindGPUComputeSamplers(compute, 0, dilated.data(),
                                               static_cast<std::uint32_t>(dilated.size()));
                    SDL_PushGPUComputeUniformData(commands, 0, &stepped,
                                                  static_cast<std::uint32_t>(sizeof(stepped)));
                    SDL_DispatchGPUCompute(compute, (sw + kFsr2Threads - 1) / kFsr2Threads,
                                           (sh + kFsr2Threads - 1) / kFsr2Threads, 1);
                    SDL_EndGPUComputePass(compute);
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
        add_draw("fsr2_rcas", Fsr2Pass::Rcas, {hist_color_next}, {out_res}, {hist_color_next});
        frames.last = next;
        frames.view_projection = view_projection;
    }

    void add_external_upscale_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands,
                                     const Scene3D& scene, Fsr2Frames& frames,
                                     const std::array<float, 2>& jitter,
                                     detail::GraphResource color_res,
                                     detail::GraphResource depth_res,
                                     detail::GraphResource velocity_res,
                                     detail::GraphResource out_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const std::size_t next = 1 - frames.last;
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        const Fsr2Uniforms uniforms = fsr2_uniforms(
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
        const PostSize render_size{.width = scene_width_, .height = scene_height_};
        const PostSize display_size{.width = frame_width_, .height = frame_height_};
        const auto shape = [](SDL_GPUTextureFormat fmt, PostSize sz, bool storage = false) {
            return color_shape(fmt, sz, SDL_GPUTextureFormatTexelBlockSize(fmt), storage);
        };
        const GraphResource dilated_depth =
            fb->transient("fsr_ext_dilated_depth", shape(kFsr2DilateTargets[0], render_size));
        const GraphResource lock_luma =
            fb->transient("fsr_ext_lock_luma", shape(kFsr2DilateTargets[2], render_size));
        const GraphResource scaled_res =
            fb->transient("fsr_ext_scaled", shape(kHdrFormat, display_size, true));
        const GraphResource hist_motion_next =
            fb->import("fsr_ext_hist_motion_next", frames.dilated_motion.at(next));
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        SDL_GPUGraphicsPipeline* dilate_pipe =
            fsr2_pipelines_.at(static_cast<std::size_t>(Fsr2Pass::Dilate));
        fb->graph.add_pass(
            {.name = "fsr_ext_dilate",
             .kind = GraphPassKind::Render,
             .reads = {depth_res, velocity_res, color_res},
             .writes = {dilated_depth, hist_motion_next, lock_luma}},
            [fb, commands, dilate_pipe, uniforms, nearest, dilated_depth, hist_motion_next,
             lock_luma, depth_res, velocity_res, color_res](const detail::GraphContext&) {
                const std::array dilated{fb->tex(dilated_depth), fb->tex(hist_motion_next),
                                         fb->tex(lock_luma)};
                std::array<SDL_GPUColorTargetInfo, 3> targets{};
                for (std::size_t i = 0; i < targets.size(); ++i) {
                    targets.at(i).texture = dilated.at(i);
                    targets.at(i).load_op = SDL_GPU_LOADOP_DONT_CARE;
                    targets.at(i).store_op = SDL_GPU_STOREOP_STORE;
                }
                SDL_GPURenderPass* dilate = SDL_BeginGPURenderPass(
                    commands, targets.data(), static_cast<std::uint32_t>(targets.size()), nullptr);
                SDL_BindGPUGraphicsPipeline(dilate, dilate_pipe);
                SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                               static_cast<std::uint32_t>(sizeof(uniforms)));
                const std::array<SDL_GPUTextureSamplerBinding, 3> sources{{
                    {.texture = fb->tex(depth_res), .sampler = nearest},
                    {.texture = fb->tex(velocity_res), .sampler = nearest},
                    {.texture = fb->tex(color_res), .sampler = nearest},
                }};
                SDL_BindGPUFragmentSamplers(dilate, 0, sources.data(),
                                            static_cast<std::uint32_t>(sources.size()));
                SDL_DrawGPUPrimitives(dilate, 3, 1, 0, 0);
                SDL_EndGPURenderPass(dilate);
            });
        const std::array<float, 2> pixels{uniforms.jitter_scale[0], uniforms.jitter_scale[1]};
        const bool reset = frames.clock.frames == 0;
        const float sharpness = scene.fsr2.value_or(Fsr2Scaling{}).sharpness;
        const Mat4 projection = scene.projection;
        const Mat4 camera = scene.camera;
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        const std::uint32_t fw = frame_width_;
        const std::uint32_t fh = frame_height_;
        fb->graph.add_pass(
            {.name = "fsr_ext_upscale",
             .kind = GraphPassKind::Compute,
             .reads = {color_res, depth_res, hist_motion_next},
             .writes = {scaled_res}},
            [this, fb, commands, &frames, color_res, depth_res, hist_motion_next, scaled_res,
             pixels, reset, sharpness, projection, camera, sw, sh, fw,
             fh](const detail::GraphContext&) {
                SDL_GPUTexture* color_tex = fb->tex(color_res);
                SDL_GPUTexture* depth_tex = fb->tex(depth_res);
                SDL_GPUTexture* motion_tex = fb->tex(hist_motion_next);
                SDL_GPUTexture* scaled_tex = fb->tex(scaled_res);
                Result<void> scaled;
                if (frames.temporal != nullptr) {
                    const TemporalFrame frame{.device = detail::native_device(device_, backend_),
                                              .commands = SDL_SlashGPUNativeCommandBuffer(commands),
                                              .size = {.render_width = sw,
                                                       .render_height = sh,
                                                       .output_width = fw,
                                                       .output_height = fh},
                                              .color = native_texture(device_, color_tex, sw, sh),
                                              .depth = native_texture(device_, depth_tex, sw, sh),
                                              .motion = native_texture(device_, motion_tex, sw, sh),
                                              .output = native_texture(device_, scaled_tex, fw, fh),
                                              .jitter = pixels,
                                              .reset = reset,
                                              .sharpness = sharpness,
                                              .projection = projection,
                                              .camera = camera};
                    scaled = frames.temporal->upscale(frame);
                    SDL_SlashGPURestoreState(commands);
                } else {
                    scaled = encode_metalfx_temporal(device_, commands, frames.scaler,
                                                     {.color = color_tex,
                                                      .depth = depth_tex,
                                                      .motion = motion_tex,
                                                      .output = scaled_tex,
                                                      .jitter = metalfx_jitter(pixels),
                                                      .reset = reset});
                }
                if (!scaled) {
                    fb->status = scaled.error();
                    log::error("the temporal upscaler failed",
                               {{"upscaler", frames.temporal != nullptr ? frames.added.c_str()
                                                                        : "metalfx_temporal"},
                                {"error", scaled.error().message}});
                }
            });
        fb->graph.add_pass(
            {.name = "fsr_ext_copy",
             .kind = GraphPassKind::Copy,
             .reads = {scaled_res},
             .writes = {out_res}},
            [fb, commands, scaled_res, out_res, fw, fh](const detail::GraphContext&) {
                SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
                const SDL_GPUTextureLocation from{.texture = fb->tex(scaled_res),
                                                  .mip_level = 0,
                                                  .layer = 0,
                                                  .x = 0,
                                                  .y = 0,
                                                  .z = 0};
                const SDL_GPUTextureLocation to{.texture = fb->tex(out_res),
                                                .mip_level = 0,
                                                .layer = 0,
                                                .x = 0,
                                                .y = 0,
                                                .z = 0};
                SDL_CopyGPUTextureToTexture(copy, &from, &to, fw, fh, 1, false);
                SDL_EndGPUCopyPass(copy);
            });
        frames.last = next;
        frames.view_projection = view_projection;
    }

    void add_fsr3_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                         Fsr2Frames& frames, const std::array<float, 2>& jitter,
                         detail::GraphResource color_res, detail::GraphResource depth_res,
                         detail::GraphResource velocity_res, detail::GraphResource out_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const std::size_t last = frames.last;
        const std::size_t next = 1 - last;
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        const Fsr3Uniforms uniforms = fsr3_uniforms(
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
        const PostSize render_size{.width = scene_width_, .height = scene_height_};
        const PostSize display_size{.width = frame_width_, .height = frame_height_};
        const auto [half_w, half_h] = fsr3_half_size(scene_width_, scene_height_);
        const PostSize half_size{.width = half_w, .height = half_h};
        const auto shape = [](SDL_GPUTextureFormat fmt, PostSize sz) {
            return color_shape(fmt, sz, SDL_GPUTextureFormatTexelBlockSize(fmt));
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
        const GraphResource reconstructed = fb->import("fsr_reconstructed", nullptr);
        SDL_GPUBuffer* recon_buf = fsr2_textures_.reconstructed;
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        if (frames.clock.frames == 0) {
            fb->graph.add_pass(
                {.name = "fsr3_clear_history",
                 .kind = GraphPassKind::Render,
                 .reads = {},
                 .writes = {hist_color_last, hist_luma_last, hist_accum_last, hist_lumas_last}},
                [fb, commands, hist_color_last, hist_luma_last, hist_accum_last,
                 hist_lumas_last](const detail::GraphContext&) {
                    for (const GraphResource r :
                         {hist_color_last, hist_luma_last, hist_accum_last, hist_lumas_last}) {
                        clear_texture(commands, fb->tex(r));
                    }
                });
        }
        const auto add_draw = [&](std::string_view name, SDL_GPUGraphicsPipeline* pipe,
                                  const auto& data, const std::vector<GraphResource>& reads,
                                  const std::vector<GraphResource>& writes,
                                  std::vector<GraphResource> sources, bool with_storage = false) {
            fb->graph.add_pass(
                {.name = std::string(name),
                 .kind = GraphPassKind::Render,
                 .reads = reads,
                 .writes = writes},
                [fb, commands, pipe, data, nearest, recon_buf, with_storage, writes,
                 sources = std::move(sources)](const detail::GraphContext&) {
                    std::array<SDL_GPUColorTargetInfo, 4> colors{};
                    std::size_t count = 0;
                    for (const GraphResource target : writes) {
                        SDL_GPUColorTargetInfo& color = colors.at(count++);
                        color.texture = fb->tex(target);
                        color.load_op = SDL_GPU_LOADOP_DONT_CARE;
                        color.store_op = SDL_GPU_STOREOP_STORE;
                    }
                    SDL_GPURenderPass* render = SDL_BeginGPURenderPass(
                        commands, colors.data(), static_cast<std::uint32_t>(count), nullptr);
                    SDL_BindGPUGraphicsPipeline(render, pipe);
                    SDL_PushGPUFragmentUniformData(commands, 0, &data,
                                                   static_cast<std::uint32_t>(sizeof(data)));
                    std::array<SDL_GPUTextureSamplerBinding, 8> bindings{};
                    std::size_t bound = 0;
                    for (const GraphResource source : sources) {
                        bindings.at(bound++) = {.texture = fb->tex(source), .sampler = nearest};
                    }
                    SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                                static_cast<std::uint32_t>(bound));
                    if (with_storage) {
                        SDL_BindGPUFragmentStorageBuffers(render, 0, &recon_buf, 1);
                    }
                    SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
                    SDL_EndGPURenderPass(render);
                });
        };
        const auto add_fsr3 = [&](std::string_view name, Fsr3Pass which,
                                  const std::vector<GraphResource>& reads,
                                  const std::vector<GraphResource>& writes,
                                  std::vector<GraphResource> sources, const Fsr3Uniforms& with) {
            add_draw(name, fsr3_pipelines_.at(static_cast<std::size_t>(which)), with, reads, writes,
                     std::move(sources), which == Fsr3Pass::Reactivity);
        };
        add_fsr3("fsr3_prepare", Fsr3Pass::Prepare, {depth_res, velocity_res, color_res},
                 {dilated_depth, dilated_motion, farthest_depth, hist_luma_next},
                 {depth_res, velocity_res, color_res}, uniforms);
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        SDL_GPUComputePipeline* recon_pipe = fsr3_reconstruct_;
        for (const std::int32_t step : {0, 1}) {
            Fsr3Uniforms stepped = uniforms;
            stepped.fsr2.options[2] = step;
            fb->graph.add_pass(
                {.name = step == 0 ? "fsr3_reconstruct_clear" : "fsr3_reconstruct_scatter",
                 .kind = GraphPassKind::Compute,
                 .reads = {dilated_depth, dilated_motion},
                 .writes = {reconstructed}},
                [fb, commands, recon_pipe, recon_buf, dilated_depth, dilated_motion, nearest,
                 stepped, sw, sh](const detail::GraphContext&) {
                    const std::array<SDL_GPUTextureSamplerBinding, 2> dilated{{
                        {.texture = fb->tex(dilated_depth), .sampler = nearest},
                        {.texture = fb->tex(dilated_motion), .sampler = nearest},
                    }};
                    const SDL_GPUStorageBufferReadWriteBinding buffer{.buffer = recon_buf,
                                                                      .cycle = false,
                                                                      .padding1 = 0,
                                                                      .padding2 = 0,
                                                                      .padding3 = 0};
                    SDL_GPUComputePass* compute =
                        SDL_BeginGPUComputePass(commands, nullptr, 0, &buffer, 1);
                    SDL_BindGPUComputePipeline(compute, recon_pipe);
                    SDL_BindGPUComputeSamplers(compute, 0, dilated.data(),
                                               static_cast<std::uint32_t>(dilated.size()));
                    SDL_PushGPUComputeUniformData(commands, 0, &stepped,
                                                  static_cast<std::uint32_t>(sizeof(stepped)));
                    SDL_DispatchGPUCompute(compute, (sw + kFsr2Threads - 1) / kFsr2Threads,
                                           (sh + kFsr2Threads - 1) / kFsr2Threads, 1);
                    SDL_EndGPUComputePass(compute);
                });
        }
        add_fsr3("fsr3_pyramid", Fsr3Pass::Pyramid,
                 {farthest_depth, dilated_motion, hist_luma_next, hist_luma_last},
                 {farthest_half, levels[0]},
                 {farthest_depth, dilated_motion, hist_luma_next, hist_luma_last}, uniforms);
        for (std::uint32_t level = 1; level < kFsr3ShadingLevels; ++level) {
            Fsr3Uniforms leveled = uniforms;
            leveled.fsr2.options[0] = static_cast<std::int32_t>(level);
            add_fsr3("fsr3_reduce_" + std::to_string(level), Fsr3Pass::Reduce,
                     {levels.at(level - 1)}, {levels.at(level)}, {levels.at(level - 1)}, leveled);
        }
        add_fsr3("fsr3_shading_change", Fsr3Pass::ShadingChange, {levels[0], levels[1], levels[2]},
                 {shading_change}, {levels[0], levels[1], levels[2]}, uniforms);
        add_fsr3("fsr3_reactivity", Fsr3Pass::Reactivity,
                 {dilated_motion, dilated_depth, shading_change, hist_accum_last, reconstructed},
                 {masks, hist_accum_next},
                 {dilated_motion, dilated_depth, shading_change, hist_accum_last}, uniforms);
        add_fsr3("fsr3_lock", Fsr3Pass::Lock, {hist_luma_next}, {new_locks}, {hist_luma_next},
                 uniforms);
        add_fsr3("fsr3_instability", Fsr3Pass::Instability,
                 {dilated_motion, masks, hist_luma_next, hist_lumas_last},
                 {hist_lumas_next, instability},
                 {dilated_motion, masks, hist_luma_next, hist_lumas_last}, uniforms);
        add_fsr3("fsr3_accumulate", Fsr3Pass::Accumulate,
                 {color_res, dilated_motion, instability, farthest_half, masks, hist_color_last,
                  new_locks},
                 {hist_color_next},
                 {color_res, dilated_motion, instability, farthest_half, masks, hist_color_last,
                  new_locks},
                 uniforms);
        add_draw("fsr3_rcas", fsr2_pipelines_.at(static_cast<std::size_t>(Fsr2Pass::Rcas)),
                 uniforms.fsr2, {hist_color_next}, {out_res}, {hist_color_next});
        frames.last = next;
        frames.view_projection = view_projection;
        frames.jitter = jitter;
    }

    void add_ssr_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands, const Scene3D& scene,
                        const SsrCamera& camera, const SsrHistory& history,
                        const SsrCamera& prev_camera, detail::GraphResource prepass_depth_res,
                        detail::GraphResource prepass_normals_res, detail::GraphResource screen_res,
                        detail::GraphResource ssr_history_res, detail::GraphResource world_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        auto plan =
            std::make_shared<SsrPlan>(ssr_plan(scene.ssr.settings, scene_width_, scene_height_));
        constexpr GraphResource kNone = std::numeric_limits<GraphResource>::max();
        auto made = std::make_shared<std::array<GraphResource, kSsrTextures>>();
        made->fill(kNone);
        for (std::uint32_t i = 0; i < kSsrTextures; ++i) {
            const PostSize size = plan->sizes.at(i);
            if (size.width != 0 && i != kSsrFinal) {
                const SDL_GPUTextureFormat format = ssr_gpu_format(ssr_format(i));
                made->at(i) = fb->transient(
                    "ssr " + std::to_string(i),
                    color_shape(format, size, SDL_GPUTextureFormatTexelBlockSize(format)));
            }
        }
        made->at(kSsrFinal) = screen_res;
        const GraphResource hiz_mips = fb->import("ssr hiz mips", ssr_targets_.hiz_mips);
        const GraphResource color_mips = fb->import("ssr color mips", ssr_targets_.color_mips);
        const Ssr3D ssr_settings = scene.ssr;
        const std::uint32_t sw = scene_width_;
        const std::uint32_t sh = scene_height_;
        const auto gather = [fb, made]() {
            std::array<SDL_GPUTexture*, kSsrTextures> textures{};
            for (std::uint32_t i = 0; i < kSsrTextures; ++i) {
                textures.at(i) = made->at(i) != kNone ? fb->tex(made->at(i)) : nullptr;
            }
            return textures;
        };
        std::array<bool, kSsrTextures> written{};
        for (const SsrStep& step : plan->steps) {
            if (step.pass == SsrPass::CopyLevels) {
                const bool hiz = step.target == kSsrHizMips;
                std::vector<GraphResource> reads;
                for (std::uint32_t level = 0; level < plan->levels; ++level) {
                    reads.push_back(made->at((hiz ? kSsrHiz : kSsrColor) + level));
                }
                const GraphResource dst_res = hiz ? hiz_mips : color_mips;
                fb->graph.add_pass(
                    {.name = hiz ? "ssr copy hiz levels" : "ssr copy color levels",
                     .kind = GraphPassKind::Copy,
                     .reads = std::move(reads),
                     .writes = {dst_res}},
                    [fb, commands, plan, hiz, dst_res, gather](const detail::GraphContext&) {
                        const auto textures = gather();
                        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
                        for (std::uint32_t level = 0; level < plan->levels; ++level) {
                            const std::uint32_t index = (hiz ? kSsrHiz : kSsrColor) + level;
                            const PostSize size = plan->sizes.at(index);
                            SDL_GPUTextureLocation from{};
                            from.texture = textures.at(index);
                            SDL_GPUTextureLocation to{};
                            to.texture = fb->tex(dst_res);
                            to.mip_level = level;
                            SDL_CopyGPUTextureToTexture(copy, &from, &to, size.width, size.height,
                                                        1, false);
                        }
                        SDL_EndGPUCopyPass(copy);
                    });
                continue;
            }
            std::vector<GraphResource> reads;
            for (const std::uint32_t index : step.slots) {
                GraphResource resource = kNone;
                if (index == kSsrDepthBuffer) {
                    resource = prepass_depth_res;
                } else if (index == kSsrNormals) {
                    resource = prepass_normals_res;
                } else if (index == kSsrLastFrame) {
                    resource = ssr_history_res;
                } else if (index == kSsrWorld) {
                    resource = world_res;
                } else if (index < kSsrTextures && written.at(index)) {
                    resource = made->at(index);
                } else if (index == kSsrHizMips) {
                    resource = hiz_mips;
                } else if (index == kSsrColorMips) {
                    resource = color_mips;
                }
                if (resource != kNone && std::ranges::find(reads, resource) == reads.end()) {
                    reads.push_back(resource);
                }
            }
            std::vector<GraphResource> writes{made->at(step.target)};
            written.at(step.target) = true;
            if (step.pass == SsrPass::Trace) {
                writes.push_back(made->at(kSsrMipLevel));
                written.at(kSsrMipLevel) = true;
            }
            const SsrUniforms uniforms =
                ssr_uniforms(ssr_settings, step, camera, prev_camera, sw, sh);
            fb->graph.add_pass(
                {.name = "ssr " + std::string(ssr_pass_name(step.pass)),
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = std::move(writes)},
                [this, commands, step, uniforms, &history, gather](const detail::GraphContext&) {
                    const auto textures = gather();
                    draw_ssr_step(commands, step, uniforms, history, textures);
                });
        }
    }

    void draw_ssr_step(SDL_GPUCommandBuffer* commands, const SsrStep& step,
                       const SsrUniforms& uniforms, const SsrHistory& history,
                       const std::array<SDL_GPUTexture*, kSsrTextures>& textures) {
        SDL_GPUGraphicsPipeline* pipeline = ssr_trace_pipeline_;
        if (step.pass != SsrPass::Trace) {
            auto made = fullscreen_pipeline(ssr_pipelines_, ssr_shaders_,
                                            ssr_gpu_format(ssr_format(step.target)));
            if (!made) {
                return;
            }
            pipeline = made.value();
        }
        std::array<SDL_GPUColorTargetInfo, 2> colors{};
        if (step.target == kSsrLastFrame) {
            colors[0].texture = history.texture;
        } else if (step.target == kSsrFinal) {
            colors[0].texture = screen_.texture;
            colors[0].layer_or_depth_plane = 1;
        } else {
            colors[0].texture = textures.at(step.target);
        }
        colors[0].load_op = SDL_GPU_LOADOP_DONT_CARE;
        colors[0].store_op = SDL_GPU_STOREOP_STORE;
        colors[1] = colors[0];
        colors[1].texture = textures.at(kSsrMipLevel);
        colors[1].layer_or_depth_plane = 0;
        const std::uint32_t count = step.pass == SsrPass::Trace ? 2 : 1;
        SDL_GPURenderPass* render = SDL_BeginGPURenderPass(commands, colors.data(), count, nullptr);
        SDL_BindGPUGraphicsPipeline(render, pipeline);
        SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                       static_cast<std::uint32_t>(sizeof(uniforms)));
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        std::array<SDL_GPUTextureSamplerBinding, kSsrSlots> bindings{};
        for (std::size_t slot = 0; slot < kSsrSlots; ++slot) {
            const std::uint32_t index = step.slots.at(slot);
            SDL_GPUTexture* texture = white_;
            if (index == kSsrDepthBuffer) {
                texture = active_targets_.prepass_depth;
            } else if (index == kSsrNormals) {
                texture = active_targets_.prepass_normals;
            } else if (index == kSsrHizMips) {
                texture = ssr_targets_.hiz_mips;
            } else if (index == kSsrColorMips) {
                texture = ssr_targets_.color_mips;
            } else if (index == kSsrLastFrame) {
                texture = history.texture;
            } else if (index == kSsrWorld) {
                texture = frame_.scene ? world_texture(*frame_.scene) : active_targets_.world;
            } else if (index < kSsrTextures && textures.at(index) != nullptr) {
                texture = textures.at(index);
            }
            bindings.at(slot) = {.texture = texture, .sampler = nearest};
        }
        SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                    static_cast<std::uint32_t>(bindings.size()));
        SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
        SDL_EndGPURenderPass(render);
    }

    static detail::GraphShape color_shape(SDL_GPUTextureFormat format, PostSize size,
                                          std::uint64_t texel_bytes, bool storage = false) {
        static_assert(static_cast<unsigned>(SDL_GPU_TEXTUREFORMAT_ASTC_12x12_FLOAT) < 256U);
        return detail::graph_texture_shape(
            static_cast<std::uint8_t>(format), size.width, size.height, texel_bytes,
            storage ? detail::GraphTextureUsage::Storage : detail::GraphTextureUsage::Color);
    }

    static detail::GraphShape depth_shape(SDL_GPUTextureFormat format, PostSize size) {
        return detail::graph_texture_shape(static_cast<std::uint8_t>(format), size.width,
                                           size.height, 4U, detail::GraphTextureUsage::Depth);
    }

    Result<SDL_GPUTexture*> make_graph_texture(const detail::GraphShape& shape) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr) {
            if (graph_probe->reject(GpuGraphProbe::Failure::Allocation)) {
                return make_error(ErrorCode::PlatformFailure, "rejected graph texture allocation");
            }
            ++graph_probe->texture_creations;
        }
#endif
        SDL_GPUTextureCreateInfo info{};
        const bool depth = ((shape.key >> 57U) & 1U) != 0U;
        const bool storage = ((shape.key >> 56U) & 1U) != 0U;
        const auto format = static_cast<SDL_GPUTextureFormat>((shape.key >> 48U) & 0xFFU);
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = format;
        if (depth) {
            info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        } else if (!storage && format == kVisBufferFormat) {
            info.usage =
                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ;
        } else {
            info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                         (storage ? SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE : 0U);
        }
        info.width = static_cast<std::uint32_t>((shape.key >> 24U) & 0xFFFFFFU);
        info.height = static_cast<std::uint32_t>(shape.key & 0xFFFFFFU);
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            return sdl_error("creating a " + std::to_string(info.width) + "x" +
                             std::to_string(info.height) + " texture for the frame graph failed");
        }
        return texture;
    }

    void add_forward_post_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands,
                                 const Scene3D& scene, bool clear, detail::GraphResource world_res,
                                 detail::GraphResource depth_res, detail::GraphResource motion_res,
                                 detail::GraphResource frame_res, detail::GraphResource ldr_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const PostProcess& post = scene.post;
        if (clear) {
            const Float4 linear = forward_clear(frame_.clear);
            fb->graph.add_pass({.name = "forward_clear",
                                .kind = GraphPassKind::Render,
                                .reads = {},
                                .writes = {world_res}},
                               [fb, commands, world_res, linear](const detail::GraphContext&) {
                                   SDL_GPUColorTargetInfo color{};
                                   color.texture = fb->tex(world_res);
                                   color.clear_color = {linear[0], linear[1], linear[2], linear[3]};
                                   color.load_op = SDL_GPU_LOADOP_CLEAR;
                                   color.store_op = SDL_GPU_STOREOP_STORE;
                                   SDL_EndGPURenderPass(
                                       SDL_BeginGPURenderPass(commands, &color, 1, nullptr));
                               });
        }
        if (uses_effects(scene)) {
            add_effect_passes(fb, commands, scene, EffectCallback::PostUpscale, world_res,
                              kNoResource, kNoResource, false);
        }
        const bool post_tonemap =
            !effects_at(scene, EffectCallback::PostTonemap).empty() && ldr_res != kNoResource;
        const GraphResource tonemap_target_res = post_tonemap ? ldr_res : frame_res;
        SDL_GPUSampler* sampler = sampler_for({.filter = Filter::Linear, .repeat = false});
        SDL_GPUSampler* nearest = sampler_for({.filter = Filter::Nearest, .repeat = false});
        const auto transient = [&](std::string_view name, PostSize size,
                                   SDL_GPUTextureFormat fmt = kHdrFormat) {
            return fb->transient(name,
                                 color_shape(fmt, size, SDL_GPUTextureFormatTexelBlockSize(fmt)));
        };
        auto glow_levels = std::make_shared<std::array<GraphResource, kMaxGlowLevels>>();
        glow_levels->fill(kNoResource);
        GraphResource scene_world = world_res;
        GraphResource brightness = kNoResource;
        const auto emit_pass = [this, fb, commands, sampler, nearest, glow_levels](
                                   GraphResource target_res, SDL_GPUTextureFormat format,
                                   const ForwardPostUniforms& uniforms, GraphResource source_res,
                                   bool levels, SDL_GPUTexture* lut,
                                   GraphResource measured_res = kNoResource,
                                   GraphResource depth_r = kNoResource,
                                   GraphResource dof_world_r = kNoResource,
                                   GraphResource level_base_res = kNoResource) {
            auto pipeline = fullscreen_pipeline(forward_pipelines_, forward_shaders_, format);
            if (!pipeline) {
                return;
            }
            SDL_GPUTexture* target_tex = fb->tex(target_res);
            SDL_GPUColorTargetInfo color{};
            color.texture = target_tex;
            color.load_op = SDL_GPU_LOADOP_DONT_CARE;
            color.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass* render = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
            SDL_BindGPUGraphicsPipeline(render, pipeline.value());
            SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                           static_cast<std::uint32_t>(sizeof(uniforms)));
            const bool from_level = level_base_res != kNoResource;
            SDL_GPUTexture* src_tex = fb->tex(source_res);
            SDL_GPUTexture* meas_tex =
                measured_res != kNoResource ? fb->tex(measured_res) : nullptr;
            SDL_GPUTexture* depth_tex = depth_r != kNoResource ? fb->tex(depth_r) : nullptr;
            SDL_GPUTexture* dof_tex = dof_world_r != kNoResource ? fb->tex(dof_world_r) : nullptr;
            std::array<SDL_GPUTextureSamplerBinding, kForwardPostTextures> bindings{};
            bindings[0] = {.texture = from_level ? fb->tex(level_base_res) : src_tex,
                           .sampler = sampler};
            for (std::size_t i = 0; i < kMaxGlowLevels; ++i) {
                const GraphResource gl = glow_levels->at(i);
                SDL_GPUTexture* level = levels && gl != kNoResource ? fb->tex(gl) : nullptr;
                bindings.at(1 + i) = {.texture = level != nullptr ? level : white_,
                                      .sampler = sampler};
            }
            bindings.at(1 + kMaxGlowLevels) = {.texture = lut, .sampler = sampler};
            bindings.at(kBrightnessSlot) = {.texture = meas_tex != nullptr ? meas_tex : white_,
                                            .sampler = nearest};
            bindings.at(kLuminanceSourceSlot) = {.texture = from_level ? src_tex : white_,
                                                 .sampler = nearest};
            bindings.at(kDepthSlot) = {.texture = depth_tex != nullptr ? depth_tex : white_,
                                       .sampler = nearest};
            bindings.at(kDofWorldSlot) = {.texture = dof_tex != nullptr ? dof_tex : white_,
                                          .sampler = nearest};
            SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                        static_cast<std::uint32_t>(bindings.size()));
            SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
            SDL_EndGPURenderPass(render);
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
                    const ForwardPostUniforms uniforms =
                        dof_uniforms(post, step, scene.projection, depth_size);
                    std::vector<GraphResource> reads{source, depth_res};
                    if (dof_input != source) {
                        reads.push_back(dof_input);
                    }
                    fb->graph.add_pass({.name = "dof",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(reads),
                                        .writes = {target}},
                                       [emit_pass, target, source, depth_res, dof_input, uniforms,
                                        this](const detail::GraphContext&) {
                                           emit_pass(target, kHdrFormat, uniforms, source, false,
                                                     white_, kNoResource, depth_res, dof_input);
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
                blur->view_projection = view_projection;
                blur->primed = true;
                const PostSize depth_size =
                    uses_fsr2(scene) ? PostSize{.width = scene_width_, .height = scene_height_}
                                     : PostSize{};
                const ForwardPostUniforms uniforms = motion_blur_uniforms(
                    post, frame_width_, frame_height_, reprojection(view_projection, previous),
                    depth_size, motion_res == kNoResource);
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
                                   [emit_pass, uniforms, source, target, depth_res, motion_res,
                                    this](const detail::GraphContext&) {
                                       emit_pass(target, kHdrFormat, uniforms, source, false,
                                                 white_, kNoResource, depth_res, motion_res);
                                   });
                scene_world = target;
                break;
            }
            case PipelineStage::AutoExposure: {
                const auto found = exposure_histories_.find(frame_.target);
                if (!post.auto_exposure || found == exposure_histories_.end()) {
                    break;
                }
                auto& exposure = found->second;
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
                    const ForwardPostUniforms uniforms =
                        luminance_uniforms(post, kind, source_size, plan.at(i), is_last);
                    const GraphResource level_base = i > 0 ? base_world : kNoResource;
                    std::vector<GraphResource> reads{source, last};
                    if (level_base != kNoResource) {
                        reads.push_back(level_base);
                    }
                    fb->graph.add_pass({.name = "luminance",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(reads),
                                        .writes = {level}},
                                       [emit_pass, uniforms, level, source, last, level_base,
                                        this](const detail::GraphContext&) {
                                           emit_pass(level, kLuminanceFormat, uniforms, source,
                                                     false, white_, last, kNoResource, kNoResource,
                                                     level_base);
                                       });
                    source_size = plan.at(i);
                    source = level;
                }
                brightness = next_b;
                exposure.brightness_last = next_idx;
                exposure.measured = true;
                exposure.version = post.auto_exposure_version;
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
                    const ForwardPostUniforms h_uniforms =
                        forward_post_uniforms(post, kind, size.width, size.height, frame_width_,
                                              frame_height_, 0, 0, true);
                    fb->graph.add_pass({.name = "glow_h",
                                        .kind = GraphPassKind::Render,
                                        .reads = {source},
                                        .writes = {horizontal}},
                                       [emit_pass, h_uniforms, source, horizontal,
                                        this](const detail::GraphContext&) {
                                           emit_pass(horizontal, kHdrFormat, h_uniforms, source,
                                                     false, white_);
                                       });
                    std::vector<GraphResource> reads{horizontal};
                    if (brightness != kNoResource) {
                        reads.push_back(brightness);
                    }
                    const ForwardPostUniforms v_uniforms =
                        forward_post_uniforms(post, kind, size.width, size.height, frame_width_,
                                              frame_height_, 0, 0, false);
                    fb->graph.add_pass({.name = "glow",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(reads),
                                        .writes = {target}},
                                       [emit_pass, v_uniforms, horizontal, target, brightness,
                                        this](const detail::GraphContext&) {
                                           emit_pass(target, kHdrFormat, v_uniforms, horizontal,
                                                     false, white_, brightness);
                                       });
                }
                break;
            }
            case PipelineStage::Tonemap: {
                SDL_GPUTexture* lut = white_;
                TextureDesc lut_desc{};
                if (post.adjustments && post.color_correction != TextureId::None) {
                    const Texture& found = frame_lut_;
                    lut = found.gpu;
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
                const ForwardPostUniforms uniforms = forward_post_uniforms(
                    post, ForwardPass::Tonemap, frame_width_, frame_height_, frame_width_,
                    frame_height_, lut_desc.width, lut_desc.height);
                const bool has_glow = post.glow;
                const SDL_GPUTextureFormat fmt = frame_format_;
                fb->graph.add_pass({.name = "tonemap",
                                    .kind = GraphPassKind::Render,
                                    .reads = std::move(reads),
                                    .writes = {tonemap_target_res}},
                                   [emit_pass, tonemap_target_res, fmt, uniforms, scene_world,
                                    has_glow, lut, brightness](const detail::GraphContext&) {
                                       emit_pass(tonemap_target_res, fmt, uniforms, scene_world,
                                                 has_glow, lut, brightness);
                                   });
                if (post_tonemap) {
                    add_effect_passes(fb, commands, scene, EffectCallback::PostTonemap, ldr_res,
                                      kNoResource, kNoResource, false);
                    const std::uint32_t fw = frame_width_;
                    const std::uint32_t fh = frame_height_;
                    fb->graph.add_pass(
                        {.name = "tonemap_blit",
                         .kind = GraphPassKind::Copy,
                         .reads = {ldr_res},
                         .writes = {frame_res}},
                        [fb, commands, ldr_res, frame_res, fw, fh](const detail::GraphContext&) {
                            SDL_GPUBlitInfo blit{};
                            blit.source.texture = fb->tex(ldr_res);
                            blit.source.w = fw;
                            blit.source.h = fh;
                            blit.destination.texture = fb->tex(frame_res);
                            blit.destination.w = fw;
                            blit.destination.h = fh;
                            blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
                            blit.filter = SDL_GPU_FILTER_NEAREST;
                            SDL_BlitGPUTexture(commands, &blit);
                        });
                }
                break;
            }
            default:
                break;
            }
        }
    }

    Result<void> prepare_post(SDL_GPUTextureFormat format, std::uint32_t /*width*/,
                              std::uint32_t /*height*/) {
        if (post_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kPostVertexSpirv,
                                  .fragment_spirv = shaders::kPostFragmentSpirv,
                                  .vertex_msl = shaders::kPostVertexMsl,
                                  .fragment_msl = shaders::kPostFragmentMsl,
                                  .hlsl = shaders::kPostHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 3, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            post_shaders_ = {vertex.value(), fragment.value()};
        }
        for (const SDL_GPUTextureFormat needed : {kTextureFormat, format}) {
            if (auto pipeline = post_pipeline(needed); !pipeline) {
                return pipeline.error();
            }
        }
        return {};
    }

    Result<void> prepare_sky(SDL_GPUTextureFormat format, std::uint32_t /*width*/,
                             std::uint32_t /*height*/, std::uint32_t variant) {
        if (auto made = make_sky_shaders(variant); !made) {
            return made;
        }
        if (sky_pipeline(format, variant) != nullptr) {
            return {};
        }
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = sky_shaders_[0];
        info.fragment_shader = sky_shaders_.at(1 + variant);
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_EQUAL;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = false;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = depth_format_;
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error("creating the sky pipeline failed");
        }
        sky_pipelines_.emplace_back(format, variant, pipeline);
        return {};
    }

    [[nodiscard]] bool sky_split() const {
        const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device_);
        return (formats & SDL_GPU_SHADERFORMAT_DXBC) != 0 &&
               (formats & (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)) == 0;
    }

    [[nodiscard]] std::uint32_t sky_variant(const SkyUniforms& sky) const {
        if (!sky_split()) {
            return 0;
        }
        const bool atmosphere = sky.options[0] == static_cast<std::uint32_t>(SkyKind::Atmosphere);
        return (atmosphere ? 1U : 0U) | (sky.options[3] != 0 ? 2U : 0U);
    }

    Result<void> make_sky_shaders(std::uint32_t variant) {
        if (sky_shaders_[0] != nullptr && sky_shaders_.at(1 + variant) != nullptr) {
            return {};
        }
        const std::string vertex_msl = joined(shaders::kSkyVertexMsl);
        const std::string fragment_msl = joined(shaders::kSkyFragmentMsl);
        std::string hlsl = joined(shaders::kSkyHlsl);
        if (sky_split()) {
            hlsl = std::string((variant & 1U) == 0 ? "#define SKY_NO_ATMOSPHERE 1\n" : "") +
                   ((variant & 2U) == 0 ? "#define SKY_NO_CLOUDS 1\n" : "") + hlsl;
        }
        const ShaderCode code{.vertex_spirv = shaders::kSkyVertexSpirv,
                              .fragment_spirv = shaders::kSkyFragmentSpirv,
                              .vertex_msl = vertex_msl,
                              .fragment_msl = fragment_msl,
                              .hlsl = hlsl};
        if (sky_shaders_[0] == nullptr) {
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            sky_shaders_[0] = vertex.value();
        }
        auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 1, 1);
        if (!fragment) {
            return fragment.error();
        }
        sky_shaders_.at(1 + variant) = fragment.value();
        return {};
    }

    SDL_GPUGraphicsPipeline* sky_pipeline(SDL_GPUTextureFormat format,
                                          std::uint32_t variant) const {
        for (const auto& [made, made_variant, pipeline] : sky_pipelines_) {
            if (made == format && made_variant == variant) {
                return pipeline;
            }
        }
        return nullptr;
    }

    Result<SDL_GPUGraphicsPipeline*> post_pipeline(SDL_GPUTextureFormat format) {
        return fullscreen_pipeline(post_pipelines_, post_shaders_, format);
    }

    Result<void> ensure_yuv_pipeline(SDL_GPUTextureFormat format) {
        if (yuv_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kYuvToRgbaVertexSpirv,
                                  .fragment_spirv = shaders::kYuvToRgbaFragmentSpirv,
                                  .vertex_msl = shaders::kYuvToRgbaVertexMsl,
                                  .fragment_msl = shaders::kYuvToRgbaFragmentMsl,
                                  .hlsl = shaders::kYuvToRgbaHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 3, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            yuv_shaders_ = {vertex.value(), fragment.value()};
        }
        auto pipeline = fullscreen_pipeline(yuv_pipelines_, yuv_shaders_, format);
        if (!pipeline) {
            return pipeline.error();
        }
        return {};
    }

    Result<void> ensure_yuv_mip_pipeline(SDL_GPUTextureFormat format) {
        if (yuv_mip_shaders_[0] == nullptr) {
            const ShaderCode code{.vertex_spirv = shaders::kYuvMipVertexSpirv,
                                  .fragment_spirv = shaders::kYuvMipFragmentSpirv,
                                  .vertex_msl = shaders::kYuvMipVertexMsl,
                                  .fragment_msl = shaders::kYuvMipFragmentMsl,
                                  .hlsl = shaders::kYuvMipHlsl};
            auto vertex = make_gpu_shader(SDL_GPU_SHADERSTAGE_VERTEX, code, 0, 0);
            if (!vertex) {
                return vertex.error();
            }
            auto fragment = make_gpu_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, code, 1, 1);
            if (!fragment) {
                SDL_ReleaseGPUShader(device_, vertex.value());
                return fragment.error();
            }
            yuv_mip_shaders_ = {vertex.value(), fragment.value()};
        }
        auto pipeline = fullscreen_pipeline(yuv_mip_pipelines_, yuv_mip_shaders_, format);
        if (!pipeline) {
            return pipeline.error();
        }
        return {};
    }

    Result<void> ensure_yuv_mip_scratch(YuvMipScratch& scratch, std::uint32_t width,
                                        std::uint32_t height, SDL_GPUTextureFormat format) {
        if (scratch.texture != nullptr && scratch.width >= width && scratch.height >= height &&
            scratch.format == format) {
            return {};
        }
        const std::uint32_t alloc_w =
            scratch.format == format ? std::max(scratch.width, width) : width;
        const std::uint32_t alloc_h =
            scratch.format == format ? std::max(scratch.height, height) : height;
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = format;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        info.width = alloc_w;
        info.height = alloc_h;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        SDL_GPUTexture* created = SDL_CreateGPUTexture(device_, &info);
        if (created == nullptr) {
            return sdl_error("creating a YUV mip scratch texture failed");
        }
        if (scratch.texture != nullptr) {
            SDL_ReleaseGPUTexture(device_, scratch.texture);
        }
        scratch = {.texture = created, .width = alloc_w, .height = alloc_h, .format = format};
        return {};
    }

    Result<void> ensure_yuv_plane(YuvPlane& plane, std::uint32_t width, std::uint32_t height,
                                  TextureFormat format) {
        if (plane.texture != nullptr && plane.width == width && plane.height == height &&
            plane.format == format) {
            return {};
        }
        if (plane.texture != nullptr) {
            SDL_ReleaseGPUTexture(device_, plane.texture);
            plane = {};
        }
        auto created = create_gpu_texture(
            {.width = width, .height = height, .filter = Filter::Linear, .format = format});
        if (!created) {
            return created.error();
        }
        plane = {.texture = created.value(), .width = width, .height = height, .format = format};
        return {};
    }

    void release_post_targets() {}

    void add_compat_post_passes(FrameBindings* fb, SDL_GPUCommandBuffer* commands,
                                const PostProcess& post, bool clear,
                                detail::GraphResource world_res, detail::GraphResource dest_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        if (clear) {
            const Color clear_color = frame_.clear;
            fb->graph.add_pass({.name = "compat_clear",
                                .kind = GraphPassKind::Render,
                                .reads = {},
                                .writes = {world_res}},
                               [fb, commands, world_res, clear_color](const detail::GraphContext&) {
                                   SDL_GPUColorTargetInfo color{};
                                   color.texture = fb->tex(world_res);
                                   color.clear_color = {clear_color.r, clear_color.g, clear_color.b,
                                                        clear_color.a};
                                   color.load_op = SDL_GPU_LOADOP_CLEAR;
                                   color.store_op = SDL_GPU_STOREOP_STORE;
                                   SDL_EndGPURenderPass(
                                       SDL_BeginGPURenderPass(commands, &color, 1, nullptr));
                               });
        }
        SDL_GPUSampler* sampler = sampler_for({.filter = Filter::Linear, .repeat = false});
        const auto emit_pass = [this, fb, commands,
                                sampler](GraphResource target_res, SDL_GPUTextureFormat format,
                                         const PostUniforms& uniforms, GraphResource source_res,
                                         GraphResource glow_res, SDL_GPUTexture* lut) {
            SDL_GPUColorTargetInfo color{};
            color.texture = fb->tex(target_res);
            color.load_op = SDL_GPU_LOADOP_DONT_CARE;
            color.store_op = SDL_GPU_STOREOP_STORE;
            auto pipeline = post_pipeline(format);
            if (!pipeline) {
                return;
            }
            SDL_GPURenderPass* render = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
            SDL_BindGPUGraphicsPipeline(render, pipeline.value());
            SDL_PushGPUFragmentUniformData(commands, 0, &uniforms,
                                           static_cast<std::uint32_t>(sizeof(uniforms)));
            constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
            const std::array<SDL_GPUTextureSamplerBinding, 3> bindings{{
                {.texture = fb->tex(source_res), .sampler = sampler},
                {.texture = glow_res != kNoRes ? fb->tex(glow_res) : white_, .sampler = sampler},
                {.texture = lut, .sampler = sampler},
            }};
            SDL_BindGPUFragmentSamplers(render, 0, bindings.data(),
                                        static_cast<std::uint32_t>(bindings.size()));
            SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
            SDL_EndGPURenderPass(render);
        };
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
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
            const PostUniforms uniforms =
                post_uniforms(post, kind, sizes.at(to).width, sizes.at(to).height);
            fb->graph.add_pass(
                {.name = name, .kind = GraphPassKind::Render, .reads = {from}, .writes = {into}},
                [emit_pass, into, uniforms, from, this](const detail::GraphContext&) {
                    emit_pass(into, kTextureFormat, uniforms, from, kNoRes, white_);
                });
        };
        GraphResource glowed = kNoRes;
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
        SDL_GPUTexture* lut = white_;
        TextureDesc lut_desc{};
        if (post.adjustments && post.color_correction != TextureId::None) {
            const Texture& found = frame_lut_;
            lut = found.gpu;
            lut_desc = found.desc;
        }
        std::vector<GraphResource> reads{world_res};
        if (post.glow) {
            reads.push_back(glowed);
        }
        const PostUniforms uniforms = post_uniforms(post, PostPass::Post, frame_width_,
                                                    frame_height_, lut_desc.width, lut_desc.height);
        const SDL_GPUTextureFormat fmt = frame_format_;
        fb->graph.add_pass({.name = "post",
                            .kind = GraphPassKind::Render,
                            .reads = std::move(reads),
                            .writes = {dest_res}},
                           [emit_pass, dest_res, fmt, uniforms, world_res, glowed,
                            lut](const detail::GraphContext&) {
                               emit_pass(dest_res, fmt, uniforms, world_res, glowed, lut);
                           });
    }

    Result<void> make_shaders(ShaderKind kind) {
        for (const SDL_GPUShaderStage stage :
             {SDL_GPU_SHADERSTAGE_VERTEX, SDL_GPU_SHADERSTAGE_FRAGMENT}) {
            SDL_GPUShader*& slot = shaders_.at(shader_index(kind, stage));
            if (slot != nullptr) {
                continue;
            }
            const bool material = kind == ShaderKind::Material;
            const bool vertex = stage == SDL_GPU_SHADERSTAGE_VERTEX;
            std::uint32_t samplers = 0;
            std::uint32_t uniforms = 1;
            if (!vertex) {
                samplers = material ? static_cast<std::uint32_t>(kMaterialSamplers) : 1;
                uniforms = material ? 2 : 0;
            }
            auto shader = make_gpu_shader(stage, shader_code(kind), samplers, uniforms);
            if (!shader) {
                return shader.error();
            }
            slot = shader.value();
        }
        return {};
    }

    Result<SDL_GPUShader*> make_gpu_shader(SDL_GPUShaderStage stage, const ShaderCode& code,
                                           std::uint32_t samplers, std::uint32_t uniforms,
                                           std::uint32_t storage_buffers = 0,
                                           std::uint32_t storage_textures = 0) {
        const bool vertex = stage == SDL_GPU_SHADERSTAGE_VERTEX;
        SDL_GPUShaderCreateInfo info{};
        info.stage = stage;
        info.entrypoint = vertex ? "vs_main" : "fs_main";
        info.num_samplers = samplers;
        info.num_uniform_buffers = uniforms;
        info.num_storage_buffers = storage_buffers;
        info.num_storage_textures = storage_textures;
        const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device_);
        std::vector<std::uint8_t> compiled;
        if ((formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0) {
            const std::span<const unsigned char> spirv =
                vertex ? code.vertex_spirv : code.fragment_spirv;
            info.format = SDL_GPU_SHADERFORMAT_SPIRV;
            info.code = spirv.data();
            info.code_size = spirv.size();
        } else if ((formats & SDL_GPU_SHADERFORMAT_MSL) != 0) {
            const std::string_view msl = vertex ? code.vertex_msl : code.fragment_msl;
            info.format = SDL_GPU_SHADERFORMAT_MSL;
            info.code = reinterpret_cast<const std::uint8_t*>(msl.data());
            info.code_size = msl.size();
        } else if ((formats & SDL_GPU_SHADERFORMAT_DXBC) != 0) {
            auto bytecode = compile_hlsl(code.hlsl, info.entrypoint, vertex ? "vs_5_1" : "ps_5_1");
            if (!bytecode) {
                return bytecode.error();
            }
            compiled = std::move(bytecode).value();
            info.format = SDL_GPU_SHADERFORMAT_DXBC;
            info.code = compiled.data();
            info.code_size = compiled.size();
        } else {
            return make_error(ErrorCode::PlatformFailure,
                              "the GPU backend takes no shader format SlashEngine ships");
        }
        SDL_GPUShader* shader = SDL_CreateGPUShader(device_, &info);
        if (shader == nullptr) {
            return sdl_error(vertex ? "creating the vertex shader failed"
                                    : "creating the fragment shader failed");
        }
        return shader;
    }

    static std::string_view format_key(SDL_GPUTextureFormat format) {
        switch (format) {
        case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
            return "rgba8";
        case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM:
            return "bgra8";
        case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT:
            return "rgba16f";
        case SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM:
            return "rgb10a2";
        case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
            return "rgba8_srgb";
        case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB:
            return "bgra8_srgb";
        default:
            return "";
        }
    }

    static SDL_GPUTextureFormat key_format(std::string_view name) {
        for (const SDL_GPUTextureFormat format :
             {SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM,
              SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM,
              SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
              SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB}) {
            if (format_key(format) == name) {
                return format;
            }
        }
        return SDL_GPU_TEXTUREFORMAT_INVALID;
    }

    [[nodiscard]] std::string shader_key(ShaderId game) const {
        const auto found = game_shaders_.find(game);
        return found != game_shaders_.end() ? found->second.hash : std::string();
    }

    [[nodiscard]] ShaderId shader_named(std::string_view hash) const {
        for (const auto& [id, shader] : game_shaders_) {
            if (!shader.retired && shader.hash == hash) {
                return id;
            }
        }
        return ShaderId::None;
    }

    void note_pipeline(PipelineKey key) {
        const bool drawn = key.pass == "canvas" || key.pass == "mesh";
        if (drawn && key.target.empty()) {
            return;
        }
        ++pipelines_made_;
        if (!warming_) {
            ++pipelines_on_demand_;
        }
        if (std::ranges::find(made_keys_, key) == made_keys_.end()) {
            made_keys_.push_back(std::move(key));
        }
    }

    Result<void> make_keyed(const PipelineKey& key, ShaderId game) {
        if (game != ShaderId::None) {
            const ShaderType type = game_shaders_.at(game).type;
            if ((key.pass == "canvas") != (type == ShaderType::Canvas) ||
                type == ShaderType::Compositor) {
                return make_error(ErrorCode::InvalidArgument, "shader " + key.shader +
                                                                  " doesn't draw " + key.pass +
                                                                  " pipelines");
            }
        }
        if (key.pass == "canvas" || key.pass == "mesh") {
            const SDL_GPUTextureFormat format = key_format(key.target);
            if (format == SDL_GPU_TEXTUREFORMAT_INVALID) {
                return make_error(ErrorCode::InvalidArgument, "no target format " + key.target);
            }
            if (key.pass == "canvas") {
                const ShaderKind kind =
                    key.kind == "material" ? ShaderKind::Material : ShaderKind::Sprite;
                return made_or_error(pipeline_for(format, kind, key.blend, game));
            }
            Material3D material;
            material.cull = key.cull;
            material.transparency = key.blended ? Transparency::Alpha : Transparency::Disabled;
            material.blend = key.blend;
            material.shader = game;
            return made_or_error(mesh_pipeline_for(format, material, key.clustered));
        }
        if (key.pass == "normal") {
            return made_or_error(normal_pipeline_for(key.cull, game));
        }
        if (key.pass == "motion") {
            return made_or_error(motion_pipeline_for(key.cull, game));
        }
        return make_error(ErrorCode::InvalidArgument, "no pass " + key.pass);
    }

    static Result<void> made_or_error(const Result<SDL_GPUGraphicsPipeline*>& made) {
        if (!made) {
            return made.error();
        }
        return {};
    }

    Result<SDL_GPUGraphicsPipeline*> pipeline_for(SDL_GPUTextureFormat format, ShaderKind kind,
                                                  BlendMode blend, ShaderId game = ShaderId::None) {
        const PipelineKey2D key{.format = format, .kind = kind, .blend = blend, .game = game};
        if (const auto it = pipelines_.find(key); it != pipelines_.end()) {
            return it->second;
        }
        if (game == ShaderId::None) {
            if (auto made = make_shaders(kind); !made) {
                return made.error();
            }
        }
        SDL_GPUVertexBufferDescription buffer{};
        buffer.slot = 0;
        buffer.pitch = sizeof(Vertex2D);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        std::array<SDL_GPUVertexAttribute, 3> attributes{};
        attributes[0] = {.location = 0,
                         .buffer_slot = 0,
                         .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
                         .offset = offsetof(Vertex2D, x)};
        attributes[1] = {.location = 1,
                         .buffer_slot = 0,
                         .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
                         .offset = offsetof(Vertex2D, u)};
        attributes[2] = {.location = 2,
                         .buffer_slot = 0,
                         .format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
                         .offset = offsetof(Vertex2D, rgba)};

        SDL_GPUColorTargetDescription color{};
        color.format = format;
        color.blend_state = blend_state(blend);

        SDL_GPUGraphicsPipelineCreateInfo info{};
        if (game == ShaderId::None) {
            info.vertex_shader = shaders_.at(shader_index(kind, SDL_GPU_SHADERSTAGE_VERTEX));
            info.fragment_shader = shaders_.at(shader_index(kind, SDL_GPU_SHADERSTAGE_FRAGMENT));
        } else {
            const GameShader& shaders = game_shaders_.at(game);
            info.vertex_shader = shaders.vertex;
            info.fragment_shader = shaders.fragment;
        }
        info.vertex_input_state.vertex_buffer_descriptions = &buffer;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attributes.data();
        info.vertex_input_state.num_vertex_attributes =
            static_cast<std::uint32_t>(attributes.size());
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
        if (pipeline == nullptr) {
            return sdl_error("creating the 2D pipeline failed");
        }
        pipelines_.emplace(key, pipeline);
        note_pipeline({.pass = "canvas",
                       .target = std::string(format_key(format)),
                       .shader = shader_key(game),
                       .kind = kind == ShaderKind::Sprite ? "sprite" : "material",
                       .blend = blend});
        return pipeline;
    }

    Result<SDL_GPUTexture*> create_gpu_texture(const TextureDesc& desc) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = gpu_format(desc.format, desc.srgb);
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        if (desc.render_target) {
            info.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        }
        if (desc.scaled_into && metalfx_.spatial) {
            info.usage |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
        }
        info.width = desc.width;
        info.height = desc.height;
        info.layer_count_or_depth = 1;
        info.num_levels = effective_mip_levels(desc);
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(device_, &info);
        if (texture == nullptr) {
            return sdl_error("creating a " + std::to_string(desc.width) + "x" +
                             std::to_string(desc.height) + " texture failed");
        }
        return texture;
    }

    Result<void> upload_texels(SDL_GPUTexture* texture, const TextureDesc& desc,
                               const TextureDesc& stored, std::span<const std::uint8_t> texels) {
        if (stored.format == desc.format) {
            return upload(texture, stored, texels);
        }
        const std::uint32_t levels = effective_mip_levels(desc);
        std::vector<std::uint8_t> decoded;
        decoded.reserve(static_cast<std::size_t>(texture_bytes(stored)));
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
        return upload(texture, stored, decoded);
    }

    Result<void> upload(SDL_GPUTexture* texture, const TextureDesc& desc,
                        std::span<const std::uint8_t> texels) {
        constexpr std::size_t kOffsetAlign = 512;
        const std::uint32_t levels = effective_mip_levels(desc);
        std::vector<std::size_t> staging_offsets;
        staging_offsets.reserve(levels);
        std::size_t total_staging = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto [w, h] = mip_size(desc.width, desc.height, level);
            const std::size_t aligned = (total_staging + kOffsetAlign - 1U) & ~(kOffsetAlign - 1U);
            staging_offsets.push_back(aligned);
            total_staging = aligned + texture_mip_bytes(desc.format, w, h);
        }
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                      static_cast<std::uint32_t>(total_staging));
        if (transfer.get() == nullptr) {
            return sdl_error("making room to upload the texture failed");
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer.get(), false);
        if (mapped == nullptr) {
            return sdl_error("uploading the texture failed");
        }
        std::size_t src_offset = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto [w, h] = mip_size(desc.width, desc.height, level);
            const std::size_t level_bytes = texture_mip_bytes(desc.format, w, h);
            std::memcpy(static_cast<std::uint8_t*>(mapped) + staging_offsets[level],
                        texels.data() + src_offset, level_bytes);
            src_offset += level_bytes;
        }
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("uploading the texture failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        const bool compressed = is_compressed(desc.format);
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto [w, h] = mip_size(desc.width, desc.height, level);
            SDL_GPUTextureTransferInfo source{};
            source.transfer_buffer = transfer.get();
            source.offset = static_cast<std::uint32_t>(staging_offsets[level]);
            source.pixels_per_row = compressed ? ((w + 3U) / 4U) * 4U : w;
            source.rows_per_layer = compressed ? ((h + 3U) / 4U) * 4U : h;
            SDL_GPUTextureRegion region{};
            region.texture = texture;
            region.mip_level = level;
            region.w = w;
            region.h = h;
            region.d = 1;
            SDL_UploadToGPUTexture(copy, &source, &region, level == 0);
        }
        SDL_EndGPUCopyPass(copy);
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("uploading the texture failed");
        }
        return {};
    }

    Result<void> upload_region(SDL_GPUTexture* texture, std::uint32_t x, std::uint32_t y,
                               std::uint32_t width, std::uint32_t height,
                               std::span<const std::uint8_t> texels) {
        const TransferBuffer transfer(device_, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                      static_cast<std::uint32_t>(texels.size()));
        if (transfer.get() == nullptr) {
            return sdl_error("making room to upload the texture region failed");
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, transfer.get(), false);
        if (mapped == nullptr) {
            return sdl_error("uploading the texture region failed");
        }
        std::memcpy(mapped, texels.data(), texels.size());
        SDL_UnmapGPUTransferBuffer(device_, transfer.get());
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("uploading the texture region failed");
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = transfer.get();
        source.offset = 0;
        source.pixels_per_row = width;
        source.rows_per_layer = height;
        SDL_GPUTextureRegion region{};
        region.texture = texture;
        region.mip_level = 0;
        region.x = x;
        region.y = y;
        region.w = width;
        region.h = height;
        region.d = 1;
        SDL_UploadToGPUTexture(copy, &source, &region, false);
        SDL_EndGPUCopyPass(copy);
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("uploading the texture region failed");
        }
        return {};
    }

    Result<void> clear(SDL_GPUTexture* texture) {
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device_);
        if (commands == nullptr) {
            return sdl_error("clearing the texture failed");
        }
        SDL_GPUColorTargetInfo color{};
        color.texture = texture;
        color.clear_color = {0.0F, 0.0F, 0.0F, 0.0F};
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(commands, &color, 1, nullptr));
        if (!SDL_SubmitGPUCommandBuffer(commands)) {
            return sdl_error("clearing the texture failed");
        }
        return {};
    }

    Result<void> upload_frame(SDL_GPUCommandBuffer* commands) {
        const auto total = static_cast<std::uint32_t>(frame_vertex_count() * sizeof(Vertex2D));
        const Scene3D* scene = frame_.scene ? &*frame_.scene : nullptr;
        const bool clustered =
            scene != nullptr && !mesh_draws_.empty() && scene->method == RenderMethod::ForwardPlus;
        if (total == 0 && particle_jobs_.empty() && !clustered) {
            return {};
        }
        const auto size = static_cast<std::uint32_t>(vertices_.size() * sizeof(Vertex2D));
        if (total > vertex_capacity_) {
            const std::uint32_t capacity = std::max({total, vertex_capacity_ * 2, kMinVertexBytes});
            if (vertex_buffer_ != nullptr) {
                SDL_ReleaseGPUBuffer(device_, vertex_buffer_);
                SDL_ReleaseGPUTransferBuffer(device_, vertex_transfer_);
                vertex_buffer_ = nullptr;
                vertex_transfer_ = nullptr;
                vertex_capacity_ = 0;
            }
            SDL_GPUBufferCreateInfo buffer{};
            buffer.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
            buffer.size = capacity;
            vertex_buffer_ = SDL_CreateGPUBuffer(device_, &buffer);
            SDL_GPUTransferBufferCreateInfo transfer{};
            transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            transfer.size = capacity;
            vertex_transfer_ = SDL_CreateGPUTransferBuffer(device_, &transfer);
            if (vertex_buffer_ == nullptr || vertex_transfer_ == nullptr) {
                return sdl_error("making room for the frame's vertices failed");
            }
            vertex_capacity_ = capacity;
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(commands);
        if (size > 0) {
            void* mapped = SDL_MapGPUTransferBuffer(device_, vertex_transfer_, true);
            if (mapped == nullptr) {
                SDL_EndGPUCopyPass(copy);
                return sdl_error("uploading the frame's vertices failed");
            }
            std::memcpy(mapped, vertices_.data(), size);
            SDL_UnmapGPUTransferBuffer(device_, vertex_transfer_);
            const SDL_GPUTransferBufferLocation source{.transfer_buffer = vertex_transfer_,
                                                       .offset = 0};
            const SDL_GPUBufferRegion destination{
                .buffer = vertex_buffer_, .offset = 0, .size = size};
            SDL_UploadToGPUBuffer(copy, &source, &destination, true);
        }
        Result<void> uploaded = upload_particle_words(copy);
        if (uploaded && clustered) {
            uploaded = upload_clusters(copy, *scene);
        }
        SDL_EndGPUCopyPass(copy);
        return uploaded;
    }

    Result<void> upload_clusters(SDL_GPUCopyPass* copy, const Scene3D& scene) {
        decal_atlas_.update(scene);
        const DecalAtlas& atlas = decal_atlas_.atlas();
        clusters_ = build_clusters(scene, scene_width_, scene_height_, &atlas);
        if (clusters_.lights.empty()) {
            clusters_.lights.emplace_back();
        }
        if (auto uploaded =
                upload_storage(copy, cluster_lights_, std::as_bytes(std::span(clusters_.lights)));
            !uploaded) {
            return uploaded;
        }
        if (auto uploaded =
                upload_storage(copy, cluster_cells_, std::as_bytes(std::span(clusters_.cells)));
            !uploaded) {
            return uploaded;
        }
        std::size_t used_targets = 0;
        if (uses_effects(scene) && !scene.mesh_passes.empty()) {
            for (const MeshPass3D& mp : scene.mesh_passes) {
                if (mp.output < 0) {
                    continue;
                }
                const CompositorTextureDesc& desc =
                    scene.effect_textures.at(static_cast<std::size_t>(mp.output));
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
                target.clusters = build_clusters(scene, size[0], size[1], &atlas);
                if (auto uploaded = upload_storage(copy, target.cells,
                                                   std::as_bytes(std::span(target.clusters.cells)));
                    !uploaded) {
                    return uploaded;
                }
            }
        }
        for (std::size_t k = used_targets; k < mesh_pass_clusters_.size(); ++k) {
            mesh_pass_clusters_[k].width = 0;
            mesh_pass_clusters_[k].height = 0;
        }
        std::vector<MeshProbeUniforms> probes = probe_uniforms(scene.reflections);
        if (probes.empty()) {
            probes.emplace_back();
        }
        if (auto uploaded = upload_storage(copy, probe_buffer_, std::as_bytes(std::span(probes)));
            !uploaded) {
            return uploaded;
        }
        if (clusters_.decals.empty()) {
            clusters_.decals.emplace_back();
        }
        if (auto uploaded =
                upload_storage(copy, decal_buffer_, std::as_bytes(std::span(clusters_.decals)));
            !uploaded) {
            return uploaded;
        }
        if (uses_volumetric_fog(scene)) {
            const std::vector<Float4> items = fog_items(scene, scene_width_, scene_height_);
            if (auto uploaded = upload_storage(copy, fog_items_, std::as_bytes(std::span(items)));
                !uploaded) {
                return uploaded;
            }
        }
        if (atlas.generation == decal_atlas_uploaded_ && decal_atlas_buffer_.buffer != nullptr) {
            return {};
        }
        auto uploaded =
            upload_storage(copy, decal_atlas_buffer_, std::as_bytes(std::span(atlas.texels)));
        if (uploaded) {
            decal_atlas_uploaded_ = atlas.generation;
        }
        return uploaded;
    }

    Result<void> reserve_storage(StorageBuffer& storage, std::uint32_t size,
                                 SDL_GPUBufferUsageFlags usage) {
        if (size <= storage.capacity) {
            return {};
        }
        const std::uint32_t capacity =
            std::max({size, std::min(storage.capacity * 2, kMaxStorageBytes), kMinVertexBytes});
        if (storage.buffer != nullptr) {
            SDL_ReleaseGPUBuffer(device_, storage.buffer);
        }
        if (storage.transfer != nullptr) {
            SDL_ReleaseGPUTransferBuffer(device_, storage.transfer);
        }
        storage = {};
        SDL_GPUBufferCreateInfo buffer{};
        buffer.usage = usage;
        buffer.size = capacity;
        SDL_GPUBuffer* next_buffer = SDL_CreateGPUBuffer(device_, &buffer);
        SDL_GPUTransferBufferCreateInfo transfer{};
        transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transfer.size = capacity;
        SDL_GPUTransferBuffer* next_transfer = SDL_CreateGPUTransferBuffer(device_, &transfer);
        if (next_buffer == nullptr || next_transfer == nullptr) {
            if (next_buffer != nullptr) {
                SDL_ReleaseGPUBuffer(device_, next_buffer);
            }
            if (next_transfer != nullptr) {
                SDL_ReleaseGPUTransferBuffer(device_, next_transfer);
            }
            return sdl_error("making room for the frame's light clusters failed");
        }
        storage.buffer = next_buffer;
        storage.transfer = next_transfer;
        storage.capacity = capacity;
        return {};
    }

    Result<void>
    upload_storage(SDL_GPUCopyPass* copy, StorageBuffer& storage, std::span<const std::byte> bytes,
                   SDL_GPUBufferUsageFlags usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                                                   SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ) {
        const auto size = static_cast<std::uint32_t>(bytes.size());
        if (auto room = reserve_storage(storage, size, usage); !room) {
            return room;
        }
        void* mapped = SDL_MapGPUTransferBuffer(device_, storage.transfer, true);
        if (mapped == nullptr) {
            return sdl_error("uploading the frame's light clusters failed");
        }
        std::memcpy(mapped, bytes.data(), size);
        SDL_UnmapGPUTransferBuffer(device_, storage.transfer);
        const SDL_GPUTransferBufferLocation source{.transfer_buffer = storage.transfer,
                                                   .offset = 0};
        const SDL_GPUBufferRegion destination{.buffer = storage.buffer, .offset = 0, .size = size};
        SDL_UploadToGPUBuffer(copy, &source, &destination, true);
        return {};
    }

    void start_frame(const Frame& frame, SDL_GPUCommandBuffer* commands, SDL_GPUTexture* target,
                     std::uint32_t width, std::uint32_t height) {
        in_frame_ = true;
        graph_report_ = {};
        effects_frame_.reset();
        transient_pool_.next_frame(
            [this](SDL_GPUTexture* texture) { pending_release_.push_back(texture); });
        frame_ = frame;
        frame_lut_ = {};
        if (frame.scene && !frame.scene->capture && frame.scene->post.adjustments &&
            frame.scene->post.color_correction != TextureId::None) {
            frame_lut_ = textures_.at(frame.scene->post.color_correction);
        }
        frame_commands_ = commands;
        frame_texture_ = target;
        frame_width_ = width;
        frame_height_ = height;
        const auto [scene_width, scene_height] = scene_size(frame, width, height);
        scene_width_ = scene_width;
        scene_height_ = scene_height;
        vertices_.clear();
        batches_.clear();
        mesh_draws_.clear();
        mesh_batches_.clear();
        cluster_jobs_.clear();
        cluster_scratch_words_ = 0;
        cluster_out_indices_ = 0;
        cluster_cull_ready_ = false;
        cluster_shadow_jobs_.clear();
        cluster_shadow_assignments_.clear();
        cluster_shadow_scratch_words_ = 0;
        cluster_shadow_out_indices_ = 0;
        cluster_shadow_cull_ready_ = false;
        frame_read_scene_buffers_ = false;
        shadow_plan_.reset();
        active_targets_ = {};
        effects_frame_.reset();
        active_mesh_passes_ = {};
        radiance_prepared_ = false;
        radiance_draws_ = false;
        particle_vertices_ = 0;
    }

    void finish_frame(bool success = true) {
        if (!success) {
            if (radiance_draws_) {
                radiance_.key.reset();
            }
            invalidate_failed_frame();
        }
        advance_mesh_history(frame_, success, mesh_draws_, meshes_);
        frame_commands_ = nullptr;
        frame_texture_ = nullptr;
        vertices_.clear();
        batches_.clear();
        mesh_draws_.clear();
        mesh_batches_.clear();
        cluster_jobs_.clear();
        cluster_scratch_words_ = 0;
        cluster_out_indices_ = 0;
        cluster_cull_ready_ = false;
        cluster_shadow_jobs_.clear();
        cluster_shadow_assignments_.clear();
        cluster_shadow_scratch_words_ = 0;
        cluster_shadow_out_indices_ = 0;
        cluster_shadow_cull_ready_ = false;
        frame_read_scene_buffers_ = false;
        traced_ = false;
        path_traced_ = false;
        shadow_plan_.reset();
        active_targets_ = {};
        effects_frame_.reset();
        active_mesh_passes_ = {};
        radiance_prepared_ = false;
        radiance_draws_ = false;
        particle_vertices_ = 0;
        clear_particle_jobs();
        if (std::exchange(active_target_destroyed_, false)) {
            forget_target_histories(frame_.target);
        }
#ifdef SLASH_RENDER_TEST_HOOKS
        if (graph_probe != nullptr) {
            graph_probe->compositor_history_maps =
                static_cast<std::uint32_t>(compositor_histories_.size());
            graph_probe->target_history_maps = static_cast<std::uint32_t>(
                exposure_histories_.size() + ssr_histories_.size() + compositor_histories_.size() +
                taa_histories_.size() + hzb_histories_.size() + fsr2_frames_.size() +
                fog_frames_.size() + generation_frames_.size() + motion_blur_frames_.size() +
                sdfgi_frames_.size());
        }
#endif
        harvest_cluster_feedback(false);
        release_pending();
        for (const ShaderId shader : std::exchange(retired_shaders_, {})) {
            destroy_shader(shader);
        }
    }

    void release_pending() {
        for (SDL_GPUTexture* texture : pending_release_) {
            SDL_ReleaseGPUTexture(device_, texture);
        }
        pending_release_.clear();
        for (SDL_GPUGraphicsPipeline* pipeline : pending_pipelines_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        pending_pipelines_.clear();
        release_pending_buffers();
    }

    SDL_GPUDevice* device_;
    SDL_Window* window_;
    bool owns_video_;
    Backend backend_;
    std::array<SDL_GPUShader*, 4> shaders_{};
    std::unordered_map<PipelineKey2D, SDL_GPUGraphicsPipeline*, PipelineKey2DHash> pipelines_;
    mutable std::map<SamplerKey, SDL_GPUSampler*> samplers_;
    SDL_GPUTexture* white_ = nullptr;
    [[nodiscard]] bool supports_format(TextureFormat format, bool srgb) const {
        const auto index = static_cast<std::size_t>(format);
        return srgb ? sampled_srgb_.at(index) : sampled_.at(index);
    }

    [[nodiscard]] bool texture_is_srgb(TextureId id) const {
        if (id == TextureId::None) {
            return false;
        }
        const auto it = textures_.find(id);
        return it != textures_.end() && it->second.desc.srgb;
    }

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

    [[nodiscard]] MeshSurfaceUniforms surface_uniforms(const MeshDraw& draw) const {
        MeshSurfaceUniforms surface = mesh_surface_uniforms(draw.material, draw.layers);
        apply_mesh_srgb_flags(surface, draw.material,
                              [this](TextureId id) { return texture_is_srgb(id); });
        return surface;
    }

    std::array<bool, 6> sampled_{true, false, false, true, false, false};
    std::array<bool, 6> sampled_srgb_{true, false, false, false, false, false};
    SDL_GPUBuffer* vertex_buffer_ = nullptr;
    SDL_GPUTransferBuffer* vertex_transfer_ = nullptr;
    std::uint32_t vertex_capacity_ = 0;
    std::unordered_map<TextureId, Texture> textures_;
    std::uint32_t next_texture_ = 1;
    std::size_t render_target_count_ = 0;
    std::vector<SDL_GPUTexture*> pending_release_;
    std::unordered_map<ShaderId, GameShader> game_shaders_;
    std::vector<ShaderId> retired_shaders_;
    std::vector<PipelineKey> made_keys_;
    std::vector<PipelineKey> waiting_keys_;
    std::uint64_t pipelines_made_ = 0;
    std::uint64_t pipelines_on_demand_ = 0;
    bool warming_ = false;
    std::uint32_t next_shader_ = 1;
    std::vector<SDL_GPUGraphicsPipeline*> pending_pipelines_;
    std::array<SDL_GPUComputePipeline*, kComputeKinds> compute_pipelines_{};
    std::unordered_map<ParticlesId, ParticleSystem> particle_systems_;
    std::uint32_t next_particles_ = 1;
    std::vector<SDL_GPUBuffer*> pending_buffers_;
    std::vector<ParticleJob> particle_jobs_;
    std::vector<Word> particle_words_;
    std::optional<std::pair<ParticleProcess, std::uint32_t>> last_material_;
    std::optional<std::pair<ParticleProcess3D, std::uint32_t>> last_material_3d_;
    std::unordered_map<Particles3DId, ParticleSystem3D> particle_systems_3d_;
    std::uint32_t next_particles_3d_ = 1;
    SDL_GPUBuffer* particle_data_ = nullptr;
    SDL_GPUTransferBuffer* particle_transfer_ = nullptr;
    std::uint32_t particle_capacity_ = 0;
    SDL_GPUBuffer* no_source_ = nullptr;
    SDL_GPUBuffer* no_target_ = nullptr;
    std::unordered_map<MeshId, Mesh> meshes_;
    std::uint32_t next_mesh_ = 1;
    std::array<SDL_GPUShader*, 2> mesh_shaders_{};
    SDL_GPUShader* clustered_shader_ = nullptr;
    std::unordered_map<MeshPipelineKey, SDL_GPUGraphicsPipeline*, MeshPipelineKeyHash>
        mesh_pipelines_;
    LightClusters clusters_;
    StorageBuffer cluster_lights_;
    StorageBuffer fog_items_;
    StorageBuffer sdfgi_items_;
    StorageBuffer cluster_cells_;
    struct TargetClusters {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        StorageBuffer cells;
        LightClusters clusters;
    };
    std::vector<TargetClusters> mesh_pass_clusters_;
    StorageBuffer probe_buffer_;
    DecalAtlasCache decal_atlas_;
    std::uint64_t decal_atlas_uploaded_ = 0;
    StorageBuffer decal_buffer_;
    StorageBuffer decal_atlas_buffer_;
    struct Screen {
        SDL_GPUTexture* texture = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t layers = 0;
    };
    Screen screen_;
    SDL_GPUTexture* no_screen_ = nullptr;
    std::unique_ptr<GpuRays> rays_;
    struct RayShadowTextures {
        std::array<SDL_GPUTexture*, 6> textures{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    RayShadowTextures ray_shadows_;
    bool traced_ = false;
    bool path_traced_ = false;
    Screen path_background_;
    struct PathState {
        TextureId target = TextureId::None;
        std::uint64_t key = 0;
        std::uint32_t samples = 0;
    };
    std::vector<PathState> path_states_;
    bool ray_failure_logged_ = false;
    std::uint64_t mesh_versions_ = 0;
    SDL_GPUTexture* no_probes_ = nullptr;
    SDL_GPUTexture* probe_raw_ = nullptr;
    std::uint32_t probe_raw_size_ = 0;
    SDL_GPUGraphicsPipeline* probe_pipeline_ = nullptr;
    const SDL_GPUTextureFormat depth_format_;
    std::optional<ShadowPlan> shadow_plan_;
    std::array<ShadowAtlasTexture, 2> shadow_atlases_{};
    SDL_GPUTexture* no_shadows_ = nullptr;
    SDL_GPUTextureFormat shadow_format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUSampler* shadow_sampler_ = nullptr;
    std::array<SDL_GPUShader*, 2> shadow_shaders_{};
    SDL_GPUShader* shadow_instanced_vertex_ = nullptr;
    std::array<SDL_GPUGraphicsPipeline*, 3> shadow_pipelines_{};
    std::array<SDL_GPUGraphicsPipeline*, 3> shadow_instanced_pipelines_{};
    struct GameShadowPipelineKey {
        ShaderId game = ShaderId::None;
        CullMode cull = CullMode::Back;
        bool operator==(const GameShadowPipelineKey&) const = default;
    };
    struct GameShadowPipelineKeyHash {
        std::size_t operator()(const GameShadowPipelineKey& k) const noexcept {
            std::uint64_t h = static_cast<std::uint64_t>(k.game);
            h ^= static_cast<std::uint64_t>(k.cull) + 0x9e3779b97f4a7c15ULL + (h << 6U) + (h >> 2U);
            return std::hash<std::uint64_t>{}(h);
        }
    };
    std::unordered_map<GameShadowPipelineKey, SDL_GPUGraphicsPipeline*, GameShadowPipelineKeyHash>
        game_shadow_pipelines_;
    std::array<SDL_GPUShader*, 2> post_shaders_{};
    std::array<SDL_GPUShader*, 5> sky_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> post_pipelines_;
    std::array<SDL_GPUShader*, 2> yuv_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> yuv_pipelines_;
    std::array<YuvPlane, 3> yuv_planes_{};
    std::array<SDL_GPUShader*, 2> yuv_mip_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> yuv_mip_pipelines_;
    std::array<SDL_GPUShader*, 2> compositor_copy_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>>
        compositor_copy_pipelines_;
    YuvMipScratch yuv_mip_base_{};
    std::array<YuvMipScratch, 2> yuv_mip_scratch_{};
    bool yuv_mip_rgba32f_ = false;
    std::vector<std::tuple<SDL_GPUTextureFormat, std::uint32_t, SDL_GPUGraphicsPipeline*>>
        sky_pipelines_;
    struct ExposureHistory {
        std::array<SDL_GPUTexture*, 2> brightness{};
        std::uint8_t brightness_last = 0;
        bool measured = false;
        std::uint64_t version = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    std::array<SDL_GPUShader*, 2> forward_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> forward_pipelines_;
    std::unordered_map<TextureId, ExposureHistory> exposure_histories_;
    ExposureHistory retired_exposure_;
    detail::TransientPool<SDL_GPUTexture*> transient_pool_;
    detail::FrameGraphReport graph_report_;
    SDL_GPUShader* normal_shader_ = nullptr;
    std::array<SDL_GPUGraphicsPipeline*, 3> normal_pipelines_{};
    SDL_GPUShader* subsurface_mesh_shader_ = nullptr;
    std::array<SDL_GPUGraphicsPipeline*, 3> subsurface_mesh_pipelines_{};
    std::array<SDL_GPUShader*, 2> subsurface_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> subsurface_pipelines_;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>>
        subsurface_add_pipelines_;
    SDL_GPUShader* mesh_blend_id_shader_ = nullptr;
    std::array<SDL_GPUGraphicsPipeline*, 3> mesh_blend_id_pipelines_{};
    std::array<SDL_GPUShader*, 2> mesh_blend_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> mesh_blend_pipelines_;
    std::array<SDL_GPUShader*, 1 + kSsaoShaderGroups.size()> ssao_shaders_{};
    std::array<std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>>,
               kSsaoShaderGroups.size()>
        ssao_pipelines_;
    bool ssao_split_ = false;
    struct SsrTargets {
        SDL_GPUTexture* hiz_mips = nullptr;
        SDL_GPUTexture* color_mips = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        SsrSettings settings;
    };
    std::array<SDL_GPUShader*, 2> ssr_shaders_{};
    SDL_GPUShader* ssr_trace_shader_ = nullptr;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> ssr_pipelines_;
    SDL_GPUGraphicsPipeline* ssr_trace_pipeline_ = nullptr;
    SsrTargets ssr_targets_;
    std::vector<std::pair<TextureId, SsrHistory>> ssr_histories_;
    std::vector<std::pair<TextureId, CompositorHistory>> compositor_histories_;
    std::unique_ptr<EffectsFrame> effects_frame_;
    ActiveMeshPasses active_mesh_passes_;
    std::array<SDL_GPUShader*, 2> motion_shaders_{};
    std::array<SDL_GPUGraphicsPipeline*, 3> motion_pipelines_{};
    std::array<SDL_GPUShader*, 2> taa_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> taa_pipelines_;
    std::vector<std::pair<TextureId, TaaHistory>> taa_histories_;
    struct Fsr2Textures {
        SDL_GPUBuffer* reconstructed = nullptr;
        std::array<std::uint32_t, 4> sizes{};
        bool fsr3 = false;
        bool external = false;
    };
    struct ActiveTargets {
        SDL_GPUTexture* depth = nullptr;
        SDL_GPUTexture* prepass_depth = nullptr;
        SDL_GPUTexture* prepass_normals = nullptr;
        SDL_GPUTexture* world = nullptr;
        SDL_GPUTexture* ldr = nullptr;
        SDL_GPUTexture* post_world = nullptr;
        SDL_GPUTexture* fsr_color = nullptr;
    };
    ActiveTargets active_targets_{};
    std::array<std::array<SDL_GPUShader*, 2>, kFsr2Passes> fsr2_shaders_{};
    std::array<SDL_GPUGraphicsPipeline*, kFsr2Passes> fsr2_pipelines_{};
    SDL_GPUComputePipeline* fsr2_reconstruct_ = nullptr;
    std::array<std::array<SDL_GPUShader*, 2>, kFsr3Passes> fsr3_shaders_{};
    std::array<SDL_GPUGraphicsPipeline*, kFsr3Passes> fsr3_pipelines_{};
    SDL_GPUComputePipeline* fsr3_reconstruct_ = nullptr;
    MetalFxSupport metalfx_;
    MetalFxScalerPtr metalfx_spatial_scaler_;
    std::vector<std::pair<TextureId, FogFrames>> fog_frames_;
    std::vector<std::pair<TextureId, SdfgiFrames>> sdfgi_frames_;
    SDL_GPUComputePipeline* generation_pipeline_ = nullptr;
    std::array<SDL_GPUShader*, 2> generation_draw_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>>
        generation_draw_pipelines_;
    std::vector<std::pair<TextureId, GenerationFrames>> generation_frames_;
    std::vector<std::pair<TextureId, DenoiserState>> denoiser_states_;
    std::vector<std::pair<TextureId, MotionBlurFrames>> motion_blur_frames_;
    SDL_GPUComputePipeline* fog_pipeline_ = nullptr;
    SDL_GPUComputePipeline* sdfgi_pipeline_ = nullptr;
    SDL_GPUComputePipeline* sdfgi_voxelize_pipeline_ = nullptr;
    std::array<SDL_GPUShader*, 2> sdfgi_gather_shaders_{};
    SDL_GPUGraphicsPipeline* sdfgi_gather_pipeline_ = nullptr;
    bool sdfgi_failure_logged_ = false;
    std::unordered_map<SkinId, GpuSkin> skins_;
    std::uint32_t next_skin_ = 1;
    std::vector<SkinJob> skin_jobs_;
    std::vector<std::uint32_t> skin_poses_;
    StorageBuffer skin_poses_buffer_;
    SDL_GPUComputePipeline* cull_pipeline_ = nullptr;
    SDL_GPUComputePipeline* graph_pipeline_ = nullptr;
    SDL_GPUComputePipeline* grains_pipeline_ = nullptr;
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

    Result<void> reserve_persistent_storage(StorageBuffer& storage, std::uint32_t size,
                                            SDL_GPUBufferUsageFlags usage, bool has_existing,
                                            bool& full_upload_needed) {
        full_upload_needed = false;
        if (size <= storage.capacity && storage.buffer != nullptr) {
            return {};
        }
        if (auto room = reserve_storage(storage, size, usage); !room) {
            return room;
        }
        full_upload_needed = has_existing;
        return {};
    }

    void prune_scene_read_fences() {
        for (std::size_t i = 0; i < scene_read_fences_.size();) {
            if (SDL_QueryGPUFence(device_, scene_read_fences_[i])) {
                SDL_ReleaseGPUFence(device_, scene_read_fences_[i]);
                scene_read_fences_[i] = scene_read_fences_.back();
                scene_read_fences_.pop_back();
            } else {
                ++i;
            }
        }
    }

    Result<void> wait_for_scene_reads() {
        prune_scene_read_fences();
        if (scene_read_fences_.empty()) {
            return {};
        }
        const bool finished = SDL_WaitForGPUFences(device_, true, scene_read_fences_.data(),
                                                   static_cast<Uint32>(scene_read_fences_.size()));
        for (SDL_GPUFence* fence : scene_read_fences_) {
            SDL_ReleaseGPUFence(device_, fence);
        }
        scene_read_fences_.clear();
        if (!finished) {
            return sdl_error("waiting for the GPU failed");
        }
        return {};
    }

    bool submit_frame_commands(SDL_GPUCommandBuffer* commands) {
        if (!frame_read_scene_buffers_) {
            return SDL_SubmitGPUCommandBuffer(commands);
        }
        frame_read_scene_buffers_ = false;
        prune_scene_read_fences();
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
        if (fence == nullptr) {
            return false;
        }
        scene_read_fences_.push_back(fence);
        return true;
    }

    Result<void> upload_persistent_spans(SDL_GPUCopyPass* copy, StorageBuffer& storage,
                                         std::span<const std::byte> persistent_bytes,
                                         std::uint32_t stride, std::uint32_t high_water,
                                         std::span<const SlotSpan> dirty_spans,
                                         std::span<const std::byte> scratch_bytes,
                                         bool full_upload) {
        const std::uint32_t persistent_size = high_water * stride;
        const bool upload_persistent = full_upload ? (persistent_size > 0U) : !dirty_spans.empty();
        if (!upload_persistent && scratch_bytes.empty()) {
            return {};
        }
        if (!full_upload) {
            if (auto waited = wait_for_scene_reads(); !waited) {
                return waited;
            }
        }
        auto* mapped =
            static_cast<std::byte*>(SDL_MapGPUTransferBuffer(device_, storage.transfer, true));
        if (mapped == nullptr) {
            return sdl_error("uploading the persistent scene buffer failed");
        }
        struct CopyCmd {
            std::uint32_t src = 0;
            std::uint32_t dst = 0;
            std::uint32_t size = 0;
        };
        std::vector<CopyCmd> cmds;
        std::uint32_t offset = 0;
        if (full_upload && persistent_size > 0U) {
            std::memcpy(mapped, persistent_bytes.data(), persistent_size);
            cmds.push_back({.src = 0, .dst = 0, .size = persistent_size});
            offset += persistent_size;
        } else {
            cmds.reserve(dirty_spans.size() + 1U);
            for (const SlotSpan& span : dirty_spans) {
                const std::uint32_t byte_at = span.start * stride;
                const std::uint32_t byte_size = span.count * stride;
                std::memcpy(mapped + offset, persistent_bytes.data() + byte_at, byte_size);
                cmds.push_back({.src = offset, .dst = byte_at, .size = byte_size});
                offset += byte_size;
            }
        }
        if (!scratch_bytes.empty()) {
            const auto scratch_size = static_cast<std::uint32_t>(scratch_bytes.size());
            std::memcpy(mapped + offset, scratch_bytes.data(), scratch_size);
            cmds.push_back({.src = offset, .dst = persistent_size, .size = scratch_size});
        }
        SDL_UnmapGPUTransferBuffer(device_, storage.transfer);
        for (const CopyCmd& cmd : cmds) {
            const SDL_GPUTransferBufferLocation source{.transfer_buffer = storage.transfer,
                                                       .offset = cmd.src};
            const SDL_GPUBufferRegion destination{
                .buffer = storage.buffer, .offset = cmd.dst, .size = cmd.size};
            SDL_UploadToGPUBuffer(copy, &source, &destination, false);
        }
        if (!cmds.empty()) {
            frame_read_scene_buffers_ = true;
        }
        return {};
    }

    static constexpr std::uint32_t kNoSlot = std::numeric_limits<std::uint32_t>::max();
    StorageBuffer cull_frame_data_;
    StorageBuffer cull_outputs_;
    StorageBuffer scene_cull_records_;
    StorageBuffer scene_instances_;
    std::vector<SDL_GPUFence*> scene_read_fences_;
    bool frame_read_scene_buffers_ = false;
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
    std::unordered_map<ClusterMeshId, GpuClusterMesh> cluster_meshes_;
    std::uint32_t next_cluster_mesh_ = 1;
    std::vector<ClusterCullJob> cluster_jobs_;
    std::uint32_t cluster_scratch_words_ = 0;
    std::uint32_t cluster_out_indices_ = 0;
    bool cluster_cull_ready_ = false;
    std::vector<ClusterShadowJob> cluster_shadow_jobs_;
    std::vector<std::vector<std::size_t>> cluster_shadow_assignments_;
    std::uint32_t cluster_shadow_scratch_words_ = 0;
    std::uint32_t cluster_shadow_out_indices_ = 0;
    bool cluster_shadow_cull_ready_ = false;
    bool cluster_cull_pipeline_failed_ = false;
    bool vis_buffer_supported_ = false;
    bool vis_pipelines_failed_ = false;
    VisibilityWriter vis_writer_;
    SmallTrianglePass small_;
    SDL_GPUShader* vis_fullscreen_vertex_ = nullptr;
    SDL_GPUShader* vis_resolve_fragment_ = nullptr;
    SDL_GPUShader* vis_resolve_motion_fragment_ = nullptr;
    SDL_GPUShader* vis_material_fragment_ = nullptr;
    SDL_GPUShader* vis_mesh_blend_fragment_ = nullptr;
    SDL_GPUGraphicsPipeline* vis_resolve_pipeline_ = nullptr;
    SDL_GPUGraphicsPipeline* vis_resolve_motion_pipeline_ = nullptr;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> vis_material_pipelines_;
    SDL_GPUGraphicsPipeline* vis_mesh_blend_pipeline_ = nullptr;
    SDL_GPUComputePipeline* cluster_cull_pipeline_ = nullptr;
    bool hzb_pipeline_failed_ = false;
    SDL_GPUComputePipeline* hzb_pipeline_ = nullptr;
    std::vector<std::pair<TextureId, HzbHistory>> hzb_histories_;
    StorageBuffer cluster_scratch_;
    StorageBuffer cluster_args_;
    StorageBuffer cluster_indices_;
    StorageBuffer cluster_shadow_scratch_;
    StorageBuffer cluster_shadow_args_;
    StorageBuffer cluster_shadow_indices_;
    std::vector<PendingClusterFeedback> pending_cluster_feedback_;
    std::vector<FeedbackTransfer> free_cluster_feedback_;
    std::uint32_t queued_feedback_cap_ = 0;
    std::uint64_t feedback_serial_ = 0;
    SDL_GPUBuffer* cluster_indices_stage_ = nullptr;
    SDL_GPUBuffer* cluster_shadow_indices_stage_ = nullptr;
    SDL_GPUBuffer* cluster_hzb_dummy_ = nullptr;
    std::uint32_t cluster_indices_stage_capacity_ = 0;
    std::uint32_t cluster_shadow_indices_stage_capacity_ = 0;
    SDL_GPUBuffer* vertex_stage_ = nullptr;
    std::uint32_t vertex_stage_capacity_ = 0;
    SDL_GPUComputePipeline* skin_pipeline_ = nullptr;
    std::array<SDL_GPUShader*, 2> fog_sky_shaders_{};
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> fog_sky_pipelines_;
    SDL_GPUBuffer* no_fog_ = nullptr;
    Fsr2Textures fsr2_textures_;
    std::vector<std::pair<TextureId, Fsr2Frames>> fsr2_frames_;
    struct RadianceCubes {
        SDL_GPUTexture* raw = nullptr;
        SDL_GPUTexture* filtered = nullptr;
        std::uint32_t size = 0;
        std::optional<RadianceKey> key;
    };
    RadianceCubes radiance_;
    std::array<SDL_GPUShader*, 2> radiance_shaders_{};
    std::array<SDL_GPUGraphicsPipeline*, 3> radiance_pipelines_{};
    SDL_GPUSampler* radiance_sampler_ = nullptr;
    SDL_GPUTexture* no_radiance_ = nullptr;
    bool radiance_prepared_ = false;
    bool radiance_draws_ = false;

    bool in_frame_ = false;
    bool active_target_destroyed_ = false;
    Frame frame_;
    Texture frame_lut_{};
    SDL_GPUCommandBuffer* frame_commands_ = nullptr;
    SDL_GPUTexture* frame_texture_ = nullptr;
    SDL_GPUTextureFormat frame_format_ = kTextureFormat;
    std::uint32_t frame_width_ = 0;
    std::uint32_t frame_height_ = 0;
    std::uint32_t scene_width_ = 0;
    std::uint32_t scene_height_ = 0;
    std::vector<Vertex2D> vertices_;
    std::vector<Batch> batches_;
    std::vector<MeshDraw> mesh_draws_;
    std::vector<MeshBatch> mesh_batches_;
    std::uint32_t particle_vertices_ = 0;
    VsyncMode vsync_ = VsyncMode::Enabled;
    Stats stats_;
};

}

Error sdl_error(std::string_view what) {
    return make_error(ErrorCode::PlatformFailure, std::string(what) + ": " + SDL_GetError());
}

Result<void> init_video() {
    if (SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        return {};
    }
    const std::string first_error = SDL_GetError();
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    const bool started = SDL_InitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    if (!started) {
        return make_error(ErrorCode::PlatformFailure,
                          "SDL's video subsystem didn't start: " + first_error);
    }
    return {};
}

namespace {

constexpr SDL_GPUShaderFormat kShaderFormats =
    SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL | kHlslFormats;

const char* sdl_driver_name(const std::string& driver) {
    if (driver == "d3d12") {
        return "direct3d12";
    }
    return driver == "auto" ? nullptr : driver.c_str();
}

}

bool gpu_backend_works(const std::string& driver) {
    if (auto started = init_video(); !started) {
        return false;
    }
    const bool works = SDL_GPUSupportsShaderFormats(kShaderFormats, sdl_driver_name(driver));
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return works;
}

struct SdlVulkanXrHooks {
    void* userdata = nullptr;
    int (*create_instance)(void* userdata, const void* create_info, void* get_instance_proc_addr,
                           void** instance) = nullptr;
    int (*choose_physical_device)(void* userdata, void* instance, void** physical_device) = nullptr;
    int (*create_device)(void* userdata, void* physical_device, const void* create_info,
                         void* get_instance_proc_addr, void** device) = nullptr;
};

SdlVulkanXrHooks sdl_xr_hooks(const XrDeviceHooks& hooks) {
    return {
        .userdata = const_cast<XrDeviceHooks*>(&hooks),
        .create_instance =
            [](void* userdata, const void* create_info, void* procs, void** instance) {
                return static_cast<const XrDeviceHooks*>(userdata)->create_vulkan_instance(
                    create_info, procs, instance);
            },
        .choose_physical_device =
            [](void* userdata, void* instance, void** physical_device) {
                return static_cast<const XrDeviceHooks*>(userdata)->vulkan_physical_device(
                    instance, physical_device);
            },
        .create_device =
            [](void* userdata, void* physical_device, const void* create_info, void* procs,
               void** device) {
                return static_cast<const XrDeviceHooks*>(userdata)->create_vulkan_device(
                    physical_device, create_info, procs, device);
            },
    };
}

SDL_GPUDevice* create_sdl_device(const DeviceOptions& options) {
#if defined(_WIN32) && defined(SLASH_RENDER_TEST_HOOKS)
    if (SDL_GetHintBoolean("SLASH_D3D12_BREADCRUMBS", false)) {
        detail::enable_d3d12_breadcrumbs();
    }
#endif
    if (options.debug) {
        SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_INFO);
        SDL_SetLogOutputFunction(
            [](void*, int category, SDL_LogPriority priority, const char* message) {
                if (category == SDL_LOG_CATEGORY_GPU && message != nullptr) {
                    if (priority >= SDL_LOG_PRIORITY_ERROR) {
                        log::error("SDL GPU debug", {{"message", message}});
                    } else if (priority >= SDL_LOG_PRIORITY_WARN) {
                        log::warn("SDL GPU debug", {{"message", message}});
                    } else {
                        log::info("SDL GPU debug", {{"message", message}});
                    }
                }
            },
            nullptr);
    }
    const VulkanRayOptions rays;
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXBC_BOOLEAN,
                           (kShaderFormats & SDL_GPU_SHADERFORMAT_DXBC) != 0);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, options.debug);
    SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING,
                          sdl_driver_name(options.driver));
    SDL_GPUDevice* device = nullptr;
    if (options.xr != nullptr) {
        SdlVulkanXrHooks hooks;
        if (options.xr->create_vulkan_instance) {
            hooks = sdl_xr_hooks(*options.xr);
            SDL_SetPointerProperty(props, "SlashEngine.gpu.vulkan.xr_hooks", &hooks);
        }
        if (options.xr->d3d12_adapter != 0) {
            SDL_SetNumberProperty(props, "SlashEngine.gpu.d3d12.adapter_luid",
                                  options.xr->d3d12_adapter);
        }
        if (options.xr->metal_device != nullptr) {
            SDL_SetPointerProperty(props, "SlashEngine.gpu.metal.device", options.xr->metal_device);
        }
        if (rays.options() != nullptr) {
            SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER,
                                   rays.options());
        }
        device = SDL_CreateGPUDeviceWithProperties(props);
        SDL_DestroyProperties(props);
        return device;
    }
    if (rays.options() != nullptr) {
        SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER,
                               rays.options());
        if (SDL_GPUSupportsProperties(props)) {
            device = SDL_CreateGPUDeviceWithProperties(props);
        }
    }
    SDL_DestroyProperties(props);
    if (device == nullptr) {
        device =
            SDL_CreateGPUDevice(kShaderFormats, options.debug, sdl_driver_name(options.driver));
    }
    return device;
}

Result<std::unique_ptr<RenderDevice>> create_gpu_device(const DeviceOptions& options) {
    const bool owns_video = options.window == nullptr;
    if (owns_video) {
        if (auto started = init_video(); !started) {
            return started.error();
        }
    }
    SDL_GPUDevice* device = create_sdl_device(options);
    if (device == nullptr) {
        Error error = sdl_error(options.driver == "auto"
                                    ? std::string("no GPU backend works here")
                                    : "the " + options.driver + " backend doesn't work here");
        if (owns_video) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
        return error;
    }
    auto gpu = std::make_unique<GpuDevice>(device, options.window, owns_video);
    if (auto ready = gpu->init(); !ready) {
        return ready.error();
    }
    log::info("render device created",
              {{"backend", backend_name(gpu->backend())}, {"window", options.window != nullptr}});
    return std::unique_ptr<RenderDevice>(std::move(gpu));
}

#ifdef SLASH_RENDER_TEST_HOOKS
namespace {
std::atomic<bool> g_vertex_copy_pass_forced{false};
std::atomic<bool> g_vertex_stage_alloc_fail{false};
}

GpuGraphProbe::GpuGraphProbe() noexcept : previous_(std::exchange(graph_probe, this)) {}

GpuGraphProbe::~GpuGraphProbe() {
    graph_probe = previous_;
}

GpuGraphProbe* active_graph_probe() noexcept {
    return graph_probe;
}

void set_vertex_copy_pass_forced_for_test(bool forced) noexcept {
    g_vertex_copy_pass_forced.store(forced, std::memory_order_relaxed);
}

bool vertex_copy_pass_forced_for_test() noexcept {
    return g_vertex_copy_pass_forced.load(std::memory_order_relaxed);
}

void set_vertex_stage_alloc_fail_for_test(bool fail) noexcept {
    g_vertex_stage_alloc_fail.store(fail, std::memory_order_relaxed);
}

bool vertex_stage_alloc_fail_for_test() noexcept {
    return g_vertex_stage_alloc_fail.load(std::memory_order_relaxed);
}
#endif

}
