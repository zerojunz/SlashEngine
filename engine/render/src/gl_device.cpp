// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "gl_device.hpp"

#include "checks.hpp"
#include "cluster_cull.hpp"
#include "compositor.hpp"
#include "cpu_particles.hpp"
#include "gl_instancing.hpp"
#include "gpu_device.hpp"
#include "material_shaders.hpp"
#include "mesh_cull.hpp"
#include "mesh_gl_instanced_shaders.hpp"
#include "mesh_plain_gl_instanced_shaders.hpp"
#include "mesh_plain_shaders.hpp"
#include "mesh_shaders.hpp"
#include "mesh_shading.hpp"
#include "persistent_scene.hpp"
#include "post_shaders.hpp"
#include "post_shading.hpp"
#include "radiance_shaders.hpp"
#include "shader_code.hpp"
#include "shadow_gl_instanced_shaders.hpp"
#include "shadow_plain_gl_instanced_shaders.hpp"
#include "shadow_plain_shaders.hpp"
#include "shadow_shaders.hpp"
#include "sky_shaders.hpp"
#include "sky_shading.hpp"
#include "sprite_shaders.hpp"
#include "uniforms.hpp"
#include "yuv.hpp"
#include "yuv_mip_shaders.hpp"
#include "yuv_to_rgba_shaders.hpp"

#include "slash/core/assert.hpp"
#include "slash/core/log.hpp"
#include "slash/render/image.hpp"

#include <SDL3/SDL.h>

#ifdef __EMSCRIPTEN__
#include <GLES3/gl3.h>
#endif
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace slash::render::detail {
namespace {

#ifdef SLASH_RENDER_TEST_HOOKS
GlInstancingCounters g_gl_instancing_counters{};
bool g_gl_instancing_disabled = false;
bool g_gl_instancing_program_fail = false;

void record_gl_instancing_fallback_for_test() noexcept {
    ++g_gl_instancing_counters.fallback_events;
}

void record_gl_camera_draw_for_test(bool instanced, std::size_t count) noexcept {
    if (instanced) {
        ++g_gl_instancing_counters.camera_instanced_draws;
        g_gl_instancing_counters.camera_instances_drawn += count;
    } else {
        ++g_gl_instancing_counters.camera_scalar_draws;
    }
}

void record_gl_shadow_draw_for_test(bool instanced, std::size_t count) noexcept {
    if (instanced) {
        ++g_gl_instancing_counters.shadow_instanced_draws;
        g_gl_instancing_counters.shadow_instances_drawn += count;
    } else {
        ++g_gl_instancing_counters.shadow_scalar_draws;
    }
}

void record_gl_mesh_pass_draw_for_test(bool instanced, std::size_t count) noexcept {
    if (instanced) {
        ++g_gl_instancing_counters.mesh_pass_instanced_draws;
        g_gl_instancing_counters.mesh_pass_instances_drawn += count;
    } else {
        ++g_gl_instancing_counters.mesh_pass_scalar_draws;
    }
}
#endif

using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLboolean = unsigned char;
using GLbitfield = unsigned int;
using GLfloat = float;
using GLchar = char;
using GLubyte = unsigned char;
using GLintptr = std::ptrdiff_t;
using GLsizeiptr = std::ptrdiff_t;
using GLint64 = std::int64_t;

namespace gl {
constexpr GLenum kNoError = 0;
constexpr GLboolean kFalse = 0;
constexpr GLboolean kTrue = 1;
constexpr GLenum kTriangles = 0x0004;
constexpr GLenum kNone = 0;
constexpr GLenum kNever = 0x0200;
constexpr GLenum kLess = 0x0201;
constexpr GLenum kEqual = 0x0202;
constexpr GLenum kLequal = 0x0203;
constexpr GLenum kGreater = 0x0204;
constexpr GLenum kNotequal = 0x0205;
constexpr GLenum kGequal = 0x0206;
constexpr GLenum kAlways = 0x0207;
constexpr GLenum kFront = 0x0404;
constexpr GLenum kBack = 0x0405;
constexpr GLenum kCcw = 0x0901;
constexpr GLenum kZero = 0;
constexpr GLenum kOne = 1;
constexpr GLenum kSrcAlpha = 0x0302;
constexpr GLenum kOneMinusSrcAlpha = 0x0303;
constexpr GLenum kDstAlpha = 0x0304;
constexpr GLenum kDstColor = 0x0306;
constexpr GLenum kFuncAdd = 0x8006;
constexpr GLenum kFuncReverseSubtract = 0x800B;
constexpr GLenum kCullFace = 0x0B44;
constexpr GLenum kDepthTest = 0x0B71;
constexpr GLenum kDither = 0x0BD0;
constexpr GLenum kBlend = 0x0BE2;
constexpr GLenum kScissorBox = 0x0C10;
constexpr GLenum kScissorTest = 0x0C11;
constexpr GLenum kViewport = 0x0BA2;
constexpr GLenum kUnpackRowLength = 0x0CF2;
constexpr GLenum kUnpackSkipRows = 0x0CF3;
constexpr GLenum kUnpackSkipPixels = 0x0CF4;
constexpr GLenum kUnpackAlignment = 0x0CF5;
constexpr GLenum kPackAlignment = 0x0D05;
constexpr GLenum kMaxTextureSize = 0x0D33;
constexpr GLenum kTexture2D = 0x0DE1;
constexpr GLenum kUnsignedByte = 0x1401;
constexpr GLenum kUnsignedShort = 0x1403;
constexpr GLenum kHalfFloat = 0x140B;
constexpr GLenum kUnsignedInt = 0x1405;
constexpr GLenum kFloat = 0x1406;
constexpr GLenum kColor = 0x1800;
constexpr GLenum kDepth = 0x1801;
constexpr GLenum kDepthComponent = 0x1902;
constexpr GLenum kRed = 0x1903;
constexpr GLenum kRgba = 0x1908;
constexpr GLenum kRenderer = 0x1F01;
constexpr GLenum kVersion = 0x1F02;
constexpr GLenum kExtensions = 0x1F03;
constexpr GLenum kNearest = 0x2600;
constexpr GLenum kLinear = 0x2601;
constexpr GLenum kTextureMagFilter = 0x2800;
constexpr GLenum kTextureMinFilter = 0x2801;
constexpr GLenum kTextureWrapS = 0x2802;
constexpr GLenum kTextureWrapT = 0x2803;
constexpr GLenum kRepeat = 0x2901;
constexpr GLbitfield kColorBufferBit = 0x4000;
constexpr GLenum kRgba8 = 0x8058;
constexpr GLenum kRg = 0x8227;
constexpr GLenum kR8 = 0x8229;
constexpr GLenum kR16 = 0x822A;
constexpr GLenum kR16F = 0x822D;
constexpr GLenum kRg16F = 0x822F;
constexpr GLenum kSrgb8Alpha8 = 0x8C43;
constexpr GLenum kRgba16F = 0x881A;
constexpr GLenum kRgba32F = 0x8814;
constexpr GLenum kRgb10A2 = 0x8059;
constexpr GLenum kTextureWrapR = 0x8072;
constexpr GLenum kTextureBaseLevel = 0x813C;
constexpr GLenum kTextureMaxLevel = 0x813D;
constexpr GLenum kNearestMipmapNearest = 0x2700;
constexpr GLenum kLinearMipmapLinear = 0x2703;
constexpr GLenum kTextureMaxAnisotropyExt = 0x84FE;
constexpr GLenum kMaxTextureMaxAnisotropyExt = 0x84FF;
constexpr GLenum kUnsignedInt2101010Rev = 0x8368;
constexpr GLenum kTextureCubeMap = 0x8513;
constexpr GLenum kTextureCubeMapPositiveX = 0x8515;
constexpr GLenum kTextureCubeMapSeamless = 0x884F;
constexpr GLenum kClampToEdge = 0x812F;
constexpr GLenum kNumExtensions = 0x821D;
constexpr GLenum kTexture0 = 0x84C0;
constexpr GLenum kArrayBuffer = 0x8892;
constexpr GLenum kElementArrayBuffer = 0x8893;
constexpr GLenum kTextureCompareMode = 0x884C;
constexpr GLenum kTextureCompareFunc = 0x884D;
constexpr GLenum kCompareRefToTexture = 0x884E;
constexpr GLenum kStreamDraw = 0x88E0;
constexpr GLenum kStaticDraw = 0x88E4;
constexpr GLenum kActiveTexture = 0x84E0;
constexpr GLenum kVertexArrayBinding = 0x85B5;
constexpr GLenum kTextureBinding2D = 0x8069;
constexpr GLenum kSamplerBinding = 0x8919;
constexpr GLenum kUniformBuffer = 0x8A11;
constexpr GLenum kUniformBufferBinding = 0x8A28;
constexpr GLenum kUniformBufferStart = 0x8A29;
constexpr GLenum kUniformBufferSize = 0x8A2A;
constexpr GLenum kMaxUniformBlockSize = 0x8A30;
constexpr GLenum kUniformBufferOffsetAlignment = 0x8A34;
constexpr GLenum kFragmentShader = 0x8B30;
constexpr GLenum kVertexShader = 0x8B31;
constexpr GLenum kCompileStatus = 0x8B81;
constexpr GLenum kLinkStatus = 0x8B82;
constexpr GLenum kInfoLogLength = 0x8B84;
constexpr GLenum kCurrentProgram = 0x8B8D;
constexpr GLenum kDrawFramebufferBinding = 0x8CA6;
constexpr GLenum kReadFramebuffer = 0x8CA8;
constexpr GLenum kReadFramebufferBinding = 0x8CAA;
constexpr GLenum kDepthComponent32f = 0x8CAC;
constexpr GLenum kDrawFramebuffer = 0x8CA9;
constexpr GLenum kFramebufferSrgb = 0x8DB9;
constexpr GLenum kFramebufferComplete = 0x8CD5;
constexpr GLenum kColorAttachment0 = 0x8CE0;
constexpr GLenum kDepthAttachment = 0x8D00;
constexpr GLenum kFramebuffer = 0x8D40;
constexpr GLenum kCompressedRgbaBptcUnorm = 0x8E8C;
constexpr GLenum kCompressedSrgbAlphaBptcUnorm = 0x8E8D;
constexpr GLenum kCompressedRgbaAstc4x4 = 0x93B0;
constexpr GLenum kCompressedSrgb8Alpha8Astc4x4 = 0x93D0;
constexpr GLuint kInvalidIndex = 0xFFFFFFFF;
}

// NOLINTBEGIN(bugprone-macro-parentheses): the arguments are types and parameter lists
#define SLASH_GL_FUNCTIONS(X)                                                                      \
    X(ActiveTexture, active_texture, void, (GLenum))                                               \
    X(AttachShader, attach_shader, void, (GLuint, GLuint))                                         \
    X(BindBuffer, bind_buffer, void, (GLenum, GLuint))                                             \
    X(BindBufferBase, bind_buffer_base, void, (GLenum, GLuint, GLuint))                            \
    X(BindBufferRange, bind_buffer_range, void, (GLenum, GLuint, GLuint, GLintptr, GLsizeiptr))    \
    X(BindFramebuffer, bind_framebuffer, void, (GLenum, GLuint))                                   \
    X(BindRenderbuffer, bind_renderbuffer, void, (GLenum, GLuint))                                 \
    X(BindSampler, bind_sampler, void, (GLuint, GLuint))                                           \
    X(BindTexture, bind_texture, void, (GLenum, GLuint))                                           \
    X(BindVertexArray, bind_vertex_array, void, (GLuint))                                          \
    X(BlendEquationSeparate, blend_equation_separate, void, (GLenum, GLenum))                      \
    X(BlendFuncSeparate, blend_func_separate, void, (GLenum, GLenum, GLenum, GLenum))              \
    X(BlitFramebuffer, blit_framebuffer, void,                                                     \
      (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))                \
    X(BufferData, buffer_data, void, (GLenum, GLsizeiptr, const void*, GLenum))                    \
    X(BufferSubData, buffer_sub_data, void, (GLenum, GLintptr, GLsizeiptr, const void*))           \
    X(CheckFramebufferStatus, check_framebuffer_status, GLenum, (GLenum))                          \
    X(Clear, clear, void, (GLbitfield))                                                            \
    X(ClearBufferfv, clear_bufferfv, void, (GLenum, GLint, const GLfloat*))                        \
    X(ClearColor, clear_color, void, (GLfloat, GLfloat, GLfloat, GLfloat))                         \
    X(CompileShader, compile_shader, void, (GLuint))                                               \
    X(CompressedTexImage2D, compressed_tex_image_2d, void,                                         \
      (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*))                      \
    X(CompressedTexSubImage2D, compressed_tex_sub_image_2d, void,                                  \
      (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void*))               \
    X(CopyTexSubImage2D, copy_tex_sub_image_2d, void,                                              \
      (GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei))                               \
    X(CreateProgram, create_program, GLuint, ())                                                   \
    X(CreateShader, create_shader, GLuint, (GLenum))                                               \
    X(CullFace, cull_face, void, (GLenum))                                                         \
    X(DeleteBuffers, delete_buffers, void, (GLsizei, const GLuint*))                               \
    X(DeleteFramebuffers, delete_framebuffers, void, (GLsizei, const GLuint*))                     \
    X(DeleteProgram, delete_program, void, (GLuint))                                               \
    X(DeleteRenderbuffers, delete_renderbuffers, void, (GLsizei, const GLuint*))                   \
    X(DeleteSamplers, delete_samplers, void, (GLsizei, const GLuint*))                             \
    X(DeleteShader, delete_shader, void, (GLuint))                                                 \
    X(DeleteTextures, delete_textures, void, (GLsizei, const GLuint*))                             \
    X(DeleteVertexArrays, delete_vertex_arrays, void, (GLsizei, const GLuint*))                    \
    X(DepthFunc, depth_func, void, (GLenum))                                                       \
    X(DepthMask, depth_mask, void, (GLboolean))                                                    \
    X(Disable, disable, void, (GLenum))                                                            \
    X(DrawArrays, draw_arrays, void, (GLenum, GLint, GLsizei))                                     \
    X(DrawBuffers, draw_buffers, void, (GLsizei, const GLenum*))                                   \
    X(DrawElements, draw_elements, void, (GLenum, GLsizei, GLenum, const void*))                   \
    X(DrawElementsInstanced, draw_elements_instanced, void,                                        \
      (GLenum, GLsizei, GLenum, const void*, GLsizei))                                             \
    X(Enable, enable, void, (GLenum))                                                              \
    X(EnableVertexAttribArray, enable_vertex_attrib_array, void, (GLuint))                         \
    X(Flush, flush, void, ())                                                                      \
    X(FramebufferRenderbuffer, framebuffer_renderbuffer, void, (GLenum, GLenum, GLenum, GLuint))   \
    X(FramebufferTexture2D, framebuffer_texture_2d, void, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(FrontFace, front_face, void, (GLenum))                                                       \
    X(GenBuffers, gen_buffers, void, (GLsizei, GLuint*))                                           \
    X(GenFramebuffers, gen_framebuffers, void, (GLsizei, GLuint*))                                 \
    X(GenerateMipmap, generate_mipmap, void, (GLenum))                                             \
    X(GenRenderbuffers, gen_renderbuffers, void, (GLsizei, GLuint*))                               \
    X(GenSamplers, gen_samplers, void, (GLsizei, GLuint*))                                         \
    X(GenTextures, gen_textures, void, (GLsizei, GLuint*))                                         \
    X(GenVertexArrays, gen_vertex_arrays, void, (GLsizei, GLuint*))                                \
    X(GetError, get_error, GLenum, ())                                                             \
    X(GetFloatv, get_floatv, void, (GLenum, GLfloat*))                                             \
    X(GetInteger64i_v, get_integer64i_v, void, (GLenum, GLuint, GLint64*))                         \
    X(GetIntegeri_v, get_integeri_v, void, (GLenum, GLuint, GLint*))                               \
    X(GetIntegerv, get_integerv, void, (GLenum, GLint*))                                           \
    X(GetProgramInfoLog, get_program_info_log, void, (GLuint, GLsizei, GLsizei*, GLchar*))         \
    X(GetProgramiv, get_programiv, void, (GLuint, GLenum, GLint*))                                 \
    X(GetShaderInfoLog, get_shader_info_log, void, (GLuint, GLsizei, GLsizei*, GLchar*))           \
    X(GetShaderiv, get_shaderiv, void, (GLuint, GLenum, GLint*))                                   \
    X(GetString, get_string, const GLubyte*, (GLenum))                                             \
    X(GetStringi, get_stringi, const GLubyte*, (GLenum, GLuint))                                   \
    X(GetUniformBlockIndex, get_uniform_block_index, GLuint, (GLuint, const GLchar*))              \
    X(GetUniformLocation, get_uniform_location, GLint, (GLuint, const GLchar*))                    \
    X(IsEnabled, is_enabled, GLboolean, (GLenum))                                                  \
    X(LinkProgram, link_program, void, (GLuint))                                                   \
    X(PixelStorei, pixel_storei, void, (GLenum, GLint))                                            \
    X(ReadBuffer, read_buffer, void, (GLenum))                                                     \
    X(ReadPixels, read_pixels, void, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))      \
    X(RenderbufferStorage, renderbuffer_storage, void, (GLenum, GLenum, GLsizei, GLsizei))         \
    X(SamplerParameterf, sampler_parameterf, void, (GLuint, GLenum, GLfloat))                      \
    X(SamplerParameteri, sampler_parameteri, void, (GLuint, GLenum, GLint))                        \
    X(Scissor, scissor, void, (GLint, GLint, GLsizei, GLsizei))                                    \
    X(ShaderSource, shader_source, void, (GLuint, GLsizei, const GLchar* const*, const GLint*))    \
    X(TexImage2D, tex_image_2d, void,                                                              \
      (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))                \
    X(TexParameteri, tex_parameteri, void, (GLenum, GLenum, GLint))                                \
    X(TexSubImage2D, tex_sub_image_2d, void,                                                       \
      (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*))                \
    X(Uniform1i, uniform_1i, void, (GLint, GLint))                                                 \
    X(UniformBlockBinding, uniform_block_binding, void, (GLuint, GLuint, GLuint))                  \
    X(UseProgram, use_program, void, (GLuint))                                                     \
    X(VertexAttribPointer, vertex_attrib_pointer, void,                                            \
      (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))                                    \
    X(Viewport, viewport, void, (GLint, GLint, GLsizei, GLsizei))

struct Gl {
#define SLASH_GL_MEMBER(name, member, result, parameters) result(*member) parameters = nullptr;
    SLASH_GL_FUNCTIONS(SLASH_GL_MEMBER)
#undef SLASH_GL_MEMBER
};

Result<Gl> load_gl() {
    Gl gl;
#ifdef __EMSCRIPTEN__
#define SLASH_GL_LOAD(name, member, result, parameters)                                            \
    gl.member = reinterpret_cast<decltype(gl.member)>(&::gl##name);
#else
#define SLASH_GL_LOAD(name, member, result, parameters)                                            \
    gl.member = reinterpret_cast<decltype(gl.member)>(SDL_GL_GetProcAddress("gl" #name));          \
    if (gl.member == nullptr) {                                                                    \
        return make_error(ErrorCode::PlatformFailure, "OpenGL has no gl" #name);                   \
    }
#endif
    SLASH_GL_FUNCTIONS(SLASH_GL_LOAD)
#undef SLASH_GL_LOAD
    return gl;
}
// NOLINTEND(bugprone-macro-parentheses)

constexpr GLuint kViewBinding = 0;
constexpr GLuint kProgramBinding = 1;
constexpr GLuint kLightsBinding = 2;
constexpr GLuint kVertexProgramBinding = 3;
constexpr GLuint kCameraBinding = 4;
constexpr GLuint kInstanceBinding = 5;
constexpr GLuint kSurfaceBinding = 6;
constexpr GLuint kSceneBinding = 7;
constexpr GLuint kShadowPassBinding = 8;
constexpr GLuint kShadowsBinding = 9;
constexpr GLuint kPostBinding = 10;
constexpr GLuint kSkyBinding = 11;
constexpr GLuint kFilterBinding = 12;
constexpr GLuint kGameBinding = 13;
constexpr GLuint kYuvBinding = 14;
constexpr GLuint kCompositorBinding = 15;

enum class ShaderKind : std::uint8_t { Sprite, Material };

constexpr std::array<std::string_view, 1> kSpriteSamplers{"sprite_texture"};
constexpr std::array<std::string_view, kMaterialSamplers> kMaterialSamplerNames{
    "texture0",   "texture1",     "texture2",    "texture3",
    "normal_map", "specular_map", "light_atlas", "shadow_map"};
constexpr std::array<std::string_view, kMeshTextures + 3> kMeshSamplerNames{
    "albedo_texture",   "metallic_texture", "roughness_texture", "emission_texture",
    "normal_texture",   "ground_texture_2", "ground_texture_3",  "ground_normal_0",
    "ground_normal_1",  "ground_normal_2",  "ground_normal_3",   "directional_atlas",
    "positional_atlas", "radiance_map"};
constexpr std::array<std::string_view, 1> kShadowSamplers{"albedo_texture"};
constexpr std::array<std::string_view, 3> kPostSamplerNames{"source", "glow_texture", "lut"};
constexpr std::array<std::string_view, 3> kYuvSamplerNames{"y_tex", "u_tex", "v_tex"};
constexpr std::array<std::string_view, 1> kYuvMipSamplerNames{"src_tex"};
constexpr std::array<std::string_view, 1> kSkySamplerNames{"sky_texture"};
constexpr std::array<std::string_view, 1> kRadianceSamplerNames{"source_cube"};
constexpr std::array<std::string_view, 7> kCompositorSamplerNames{
    "screen", "depth", "normal_roughness", "tex0", "tex1", "tex2", "tex3"};

constexpr Mat4 kFlipY{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, -1.0F, 0.0F, 0.0F,
                      0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F,  0.0F, 1.0F};

std::string hex(GLenum value) {
    static constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out = "0x";
    for (int shift = 12; shift >= 0; shift -= 4) {
        out += kDigits[(value >> static_cast<unsigned>(shift)) & 0xFU];
    }
    return out;
}

enum class GlApi : std::uint8_t { Desktop, Es };

std::string_view api_name(GlApi api) {
    return api == GlApi::Desktop ? "OpenGL 3.3" : "OpenGL ES 3.0";
}

std::vector<GlApi> gl_apis(std::string_view driver) {
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
    (void)driver;
    return {GlApi::Es};
#else
    if (driver == "opengl_es") {
        return {GlApi::Es};
    }
    return {GlApi::Desktop, GlApi::Es};
#endif
}

void request_gl_context(GlApi api) {
    if (api == GlApi::Desktop) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    } else {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    }
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
}

bool version_matches(GlApi api, std::string_view version) {
    if (api == GlApi::Es) {
        return version.starts_with("OpenGL ES 3");
    }
    const auto digit = [&](std::size_t at) {
        return at < version.size() && version[at] >= '0' && version[at] <= '9';
    };
    if (!digit(0) || version.size() < 3 || version[1] != '.' || !digit(2)) {
        return false;
    }
    const int major = version[0] - '0';
    const int minor = version[2] - '0';
    return major > 3 || (major == 3 && minor >= 3);
}

constexpr std::string_view kEsVersionLine = "#version 300 es";
constexpr std::string_view kDesktopVersionLine = "#version 330 core";

struct Varying {
    std::size_t line = 0;
    std::size_t end = 0;
    std::string precision;
    std::string type;
    std::string name;
};

std::vector<Varying> varyings(std::string_view source, std::string_view keyword) {
    std::vector<Varying> out;
    std::size_t line = 0;
    while (line < source.size()) {
        const std::size_t next = std::min(source.find('\n', line), source.size());
        const std::string_view text = source.substr(line, next - line);
        if (text.starts_with(keyword) && text.size() > keyword.size() &&
            text[keyword.size()] == ' ' && text.ends_with(';')) {
            std::vector<std::string_view> words;
            std::string_view rest =
                text.substr(keyword.size() + 1, text.size() - keyword.size() - 2);
            while (!rest.empty()) {
                const std::size_t space = std::min(rest.find(' '), rest.size());
                words.push_back(rest.substr(0, space));
                rest.remove_prefix(std::min(space + 1, rest.size()));
            }
            if (words.size() == 2 || words.size() == 3) {
                out.push_back({.line = line,
                               .end = next,
                               .precision = words.size() == 3 ? std::string(words[0]) : "",
                               .type = std::string(words[words.size() - 2]),
                               .name = std::string(words.back())});
            }
        }
        line = next + 1;
    }
    return out;
}

std::string renamed(std::string_view source, const std::vector<Varying>& found,
                    std::string_view keyword) {
    std::string out(source);
    for (const Varying& v : std::ranges::reverse_view(found)) {
        const std::string type = (v.precision.empty() ? "" : v.precision + " ") + v.type;
        std::string declared(keyword);
        declared.append(" ").append(type).append(" slash_").append(v.name).append(";\n");
        declared.append(type).append(" ").append(v.name).append(";");
        out.replace(v.line, v.end - v.line, declared);
    }
    return out;
}

std::string at_w1_vertex(std::string_view source) {
    const std::vector<Varying> outputs = varyings(source, "out");
    std::string out = renamed(source, outputs, "out");
    std::string scaling = "    slash_scale = gl_Position.w > 1.0e-3 ? 1.0 / gl_Position.w : 1.0;\n"
                          "    gl_Position *= slash_scale;\n";
    for (const Varying& v : outputs) {
        scaling += "    slash_" + v.name + " = " + v.name + " * slash_scale;\n";
    }
    const std::size_t end = out.rfind('}');
    SLASH_ASSERT(end != std::string::npos, "a vertex shader has a main function");
    out.insert(end, scaling);
    const std::size_t main = out.find("void main()");
    SLASH_ASSERT(main != std::string::npos, "a vertex shader has a main function");
    out.insert(main, "out highp float slash_scale;\n");
    return out;
}

std::string at_w1_fragment(std::string_view source) {
    const std::vector<Varying> inputs = varyings(source, "in");
    std::string out = renamed(source, inputs, "in");
    std::string dividing;
    for (const Varying& v : inputs) {
        dividing += "    " + v.name + " = slash_" + v.name + " / slash_scale;\n";
    }
    const std::size_t main = out.find("void main()");
    SLASH_ASSERT(main != std::string::npos, "a fragment shader has a main function");
    out.insert(out.find('{', main) + 2, dividing);
    out.insert(main, "in highp float slash_scale;\n");
    return out;
}

class GlDevice final : public RenderDevice {
public:
    using RenderDevice::draw;

    GlDevice(SDL_Window* window, bool presents, bool owns_video, std::vector<GlApi> apis)
        : window_(window), presents_(presents), owns_video_(owns_video), apis_(std::move(apis)) {}

    GlDevice(const GlDevice&) = delete;
    GlDevice& operator=(const GlDevice&) = delete;
    GlDevice(GlDevice&&) = delete;
    GlDevice& operator=(GlDevice&&) = delete;

    ~GlDevice() override {
        if (context_ != nullptr) {
            make_current();
            if (gl_.delete_textures != nullptr) {
                for (const auto& [id, texture] : textures_) {
                    delete_texture(texture);
                }
                release_pending();
                delete_texture(present_);
                gl_.delete_textures(1, &white_);
                for (const auto& [key, sampler] : samplers_) {
                    if (sampler != 0) {
                        gl_.delete_samplers(1, &sampler);
                    }
                }
                for (const GLuint program : programs_) {
                    gl_.delete_program(program);
                }
                for (const auto& [id, program] : game_programs_) {
                    gl_.delete_program(program);
                }
                for (const auto* programs : {&spatial_programs_, &spatial_shadow_programs_}) {
                    for (const auto& [id, program] : *programs) {
                        gl_.delete_program(program);
                    }
                }
                for (const auto& [id, shader] : compositor_shaders_) {
                    if (shader.program != 0) {
                        gl_.delete_program(shader.program);
                    }
                }
                for (const auto& [id, mesh] : meshes_) {
                    delete_mesh(mesh);
                }
                for (const auto& [id, mesh] : cluster_meshes_) {
                    gl_.delete_buffers(1, &mesh.vertices);
                }
                for (const GLuint program :
                     {mesh_program_, hashed_mesh_program_, shadow_program_, hashed_shadow_program_,
                      instanced_mesh_program_, instanced_hashed_mesh_program_,
                      instanced_shadow_program_, instanced_hashed_shadow_program_}) {
                    if (program != 0) {
                        gl_.delete_program(program);
                    }
                }
                for (const GlShadowAtlas& atlas :
                     {shadow_atlases_[0], shadow_atlases_[1], no_shadows_}) {
                    if (atlas.texture != 0) {
                        gl_.delete_textures(1, &atlas.texture);
                    }
                }
                if (shadow_sampler_ != 0) {
                    gl_.delete_samplers(1, &shadow_sampler_);
                    gl_.delete_framebuffers(1, &shadow_framebuffer_);
                }
                if (depth_ != 0) {
                    gl_.delete_textures(1, &depth_);
                }
                if (neutral_normal_ != 0) {
                    gl_.delete_textures(1, &neutral_normal_);
                }
                delete_texture(compositor_screen_copy_);
                release_compositor_transients();
                for (auto& [target, history] : compositor_histories_) {
                    for (auto& [name, entry] : history.entries) {
                        delete_texture(entry.buffers[0]);
                        delete_texture(entry.buffers[1]);
                    }
                }
                compositor_histories_.clear();
                for (const GLuint fbo : {compositor_mrt_fbo_, compositor_mesh_fbo_}) {
                    if (fbo != 0) {
                        gl_.delete_framebuffers(1, &fbo);
                    }
                }
                if (compositor_vertex_array_ != 0) {
                    gl_.delete_vertex_arrays(1, &compositor_vertex_array_);
                }
                for (const GLuint buffer : {compositor_uniform_buffer_, mesh_uniform_buffer_,
                                            mesh_pass_uniform_buffer_}) {
                    if (buffer != 0) {
                        gl_.delete_buffers(1, &buffer);
                    }
                }
                release_post_targets();
                release_pending();
                if (post_program_ != 0) {
                    gl_.delete_program(post_program_);
                    gl_.delete_vertex_arrays(1, &post_vertex_array_);
                }
                if (yuv_program_ != 0) {
                    gl_.delete_program(yuv_program_);
                    gl_.delete_vertex_arrays(1, &yuv_vertex_array_);
                    gl_.delete_buffers(1, &yuv_uniform_buffer_);
                }
                for (const YuvPlane& plane : yuv_planes_) {
                    if (plane.gl != 0) {
                        gl_.delete_textures(1, &plane.gl);
                    }
                }
                if (yuv_mip_program_ != 0) {
                    gl_.delete_program(yuv_mip_program_);
                }
                for (const YuvMipScratch& scratch : yuv_mip_scratch_) {
                    if (scratch.fbo != 0) {
                        gl_.delete_framebuffers(1, &scratch.fbo);
                    }
                    if (scratch.texture != 0) {
                        gl_.delete_textures(1, &scratch.texture);
                    }
                }
                if (yuv_mip_base_.fbo != 0) {
                    gl_.delete_framebuffers(1, &yuv_mip_base_.fbo);
                }
                if (yuv_mip_base_.texture != 0) {
                    gl_.delete_textures(1, &yuv_mip_base_.texture);
                }
                if (yuv_publish_fbo_ != 0) {
                    gl_.delete_framebuffers(1, &yuv_publish_fbo_);
                }
                if (sky_program_ != 0) {
                    gl_.delete_program(sky_program_);
                    gl_.delete_vertex_arrays(1, &sky_vertex_array_);
                }
                if (radiance_program_ != 0) {
                    gl_.delete_program(radiance_program_);
                }
                for (const GLuint cube : {radiance_.raw, radiance_.filtered, no_radiance_}) {
                    if (cube != 0) {
                        gl_.delete_textures(1, &cube);
                    }
                }
                if (radiance_sampler_ != 0) {
                    gl_.delete_samplers(1, &radiance_sampler_);
                    gl_.delete_framebuffers(1, &radiance_framebuffer_);
                }
                gl_.delete_buffers(1, &vertex_buffer_);
                gl_.delete_buffers(1, &uniform_buffer_);
                gl_.delete_vertex_arrays(1, &vertex_array_);
            }
            SDL_GL_DestroyContext(context_);
        }
        if (!presents_) {
            SDL_DestroyWindow(window_);
        }
        if (owns_video_) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
    }

    Result<void> init() {
        std::string failures;
        for (const GlApi api : apis_) {
            auto started = start_context(api);
            if (started) {
                break;
            }
            failures += (failures.empty() ? "" : "; ") + started.error().message;
        }
        if (context_ == nullptr) {
            return make_error(ErrorCode::PlatformFailure, failures);
        }
        const auto* renderer = reinterpret_cast<const char*>(gl_.get_string(gl::kRenderer));
        renderer_ = renderer != nullptr ? renderer : "";
        gl_.get_integerv(gl::kMaxTextureSize, &max_texture_size_);
        sampled_.at(static_cast<std::size_t>(TextureFormat::R16)) = api_ == GlApi::Desktop;
        find_compressed_formats();
        gl_.get_integerv(gl::kUniformBufferOffsetAlignment, &uniform_alignment_);
        uniform_alignment_ = std::max(uniform_alignment_, 16);
        gl_.get_integerv(gl::kMaxUniformBlockSize, &max_uniform_block_size_);

        gl_.disable(gl::kDither);
        if (api_ == GlApi::Desktop) {
            gl_.enable(gl::kTextureCubeMapSeamless);
        }
        gl_.disable(gl::kDepthTest);
        gl_.disable(gl::kCullFace);
        gl_.disable(gl::kScissorTest);
        gl_.enable(gl::kBlend);
        gl_.pixel_storei(gl::kUnpackAlignment, 4);
        gl_.pixel_storei(gl::kPackAlignment, 4);

        for (const Filter filter : {Filter::Linear, Filter::Nearest}) {
            for (const bool repeat : {false, true}) {
                const SamplerKey key{.filter = filter, .repeat = repeat};
                GLuint sampler = 0;
                gl_.gen_samplers(1, &sampler);
                configure_sampler(sampler, key);
                samplers_.emplace(key, sampler);
            }
        }

        gl_.gen_buffers(1, &vertex_buffer_);
        gl_.gen_buffers(1, &uniform_buffer_);
        gl_.gen_vertex_arrays(1, &vertex_array_);
        gl_.bind_vertex_array(vertex_array_);
        gl_.bind_buffer(gl::kArrayBuffer, vertex_buffer_);
        constexpr auto kStride = static_cast<GLsizei>(sizeof(Vertex2D));
        gl_.vertex_attrib_pointer(0, 2, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex2D, x)));
        gl_.vertex_attrib_pointer(1, 2, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex2D, u)));
        gl_.vertex_attrib_pointer(2, 4, gl::kUnsignedByte, gl::kTrue, kStride,
                                  offset(offsetof(Vertex2D, rgba)));
        for (GLuint location = 0; location < 3; ++location) {
            gl_.enable_vertex_attrib_array(location);
        }

        if (auto made = program_for(ShaderKind::Sprite); !made) {
            return made.error();
        }
        constexpr std::array<std::uint8_t, 4> kWhite{255, 255, 255, 255};
        auto white = create_gl_texture(
            {.width = 1, .height = 1, .filter = Filter::Linear, .render_target = false}, kWhite);
        if (!white) {
            return white.error();
        }
        white_ = white.value();
        if (presents_ && !SDL_GL_SetSwapInterval(1)) {
            log::warn("V-Sync is unavailable", {{"error", SDL_GetError()}});
        }
        return check_errors("starting " + std::string(api_name(api_)));
    }

    [[nodiscard]] Backend backend() const override {
        return api_ == GlApi::Desktop ? Backend::OpenGl : Backend::OpenGlEs;
    }
    [[nodiscard]] const std::string& renderer() const { return renderer_; }
    [[nodiscard]] const std::string& version() const { return version_; }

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
            return make_error(ErrorCode::InvalidArgument,
                              "the OpenGL devices draw no reflection probes, so keep no atlas");
        }
        TextureDesc stored = desc;
        std::vector<std::uint8_t> decoded;
        if (!supports(desc.format) && !texels.empty()) {
            stored.format = TextureFormat::Rgba8;
            auto pixels = decode_chain(desc, stored.format, texels);
            if (!pixels) {
                return pixels.error();
            }
            decoded = std::move(pixels.value());
            texels = decoded;
        } else if (!supports(desc.format)) {
            stored.format = TextureFormat::Rgba8;
        }
        make_current();
        auto gl_texture = create_gl_texture(stored, texels);
        if (!gl_texture) {
            return gl_texture.error();
        }
        const auto id = static_cast<TextureId>(next_texture_++);
        textures_[id] = Texture{
            .gl = gl_texture.value(), .framebuffer = 0, .desc = desc, .stored = stored.format};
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
        std::vector<std::uint8_t> decoded;
        if (it->second.stored != desc.format) {
            auto pixels = decode_chain(desc, it->second.stored, texels);
            if (!pixels) {
                return pixels.error();
            }
            decoded = std::move(pixels.value());
            texels = decoded;
        }
        if (radiance_.key && radiance_.key->texture == texture) {
            radiance_.key.reset();
        }
        make_current();
        const TextureBindingGuard binding(gl_);
        const UnpackGuard unpack(gl_, true);
        gl_.bind_texture(gl::kTexture2D, it->second.gl);
        const std::uint32_t levels = effective_mip_levels(desc);
        std::size_t offset = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto [w, h] = mip_size(desc.width, desc.height, level);
            const std::size_t level_bytes = texture_mip_bytes(it->second.stored, w, h);
            const auto width = static_cast<GLsizei>(w);
            const auto height = static_cast<GLsizei>(h);
            if (is_compressed(it->second.stored)) {
                gl_.compressed_tex_sub_image_2d(
                    gl::kTexture2D, static_cast<GLint>(level), 0, 0, width, height,
                    gl_format(it->second.stored, desc.srgb), static_cast<GLsizei>(level_bytes),
                    texels.data() + offset);
            } else {
                gl_.tex_sub_image_2d(gl::kTexture2D, static_cast<GLint>(level), 0, 0, width, height,
                                     pixel_format(it->second.stored), texel_type(it->second.stored),
                                     texels.data() + offset);
            }
            offset += level_bytes;
        }
        return check_errors("updating a texture");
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
        make_current();
        const TextureBindingGuard binding(gl_);
        const UnpackGuard unpack(gl_, true);
        gl_.bind_texture(gl::kTexture2D, it->second.gl);
        gl_.tex_sub_image_2d(gl::kTexture2D, 0, static_cast<GLint>(x), static_cast<GLint>(y),
                             static_cast<GLsizei>(width), static_cast<GLsizei>(height),
                             pixel_format(it->second.stored), texel_type(it->second.stored),
                             texels.data());
        return check_errors("updating a texture region");
    }

    struct UnpackGuard {
        const Gl& gl;
        GLint alignment = 4;
        GLint row_length = 0;
        GLint skip_rows = 0;
        GLint skip_pixels = 0;

        explicit UnpackGuard(const Gl& gl_in, bool force_tight) : gl(gl_in) {
            gl.get_integerv(gl::kUnpackAlignment, &alignment);
            gl.get_integerv(gl::kUnpackRowLength, &row_length);
            gl.get_integerv(gl::kUnpackSkipRows, &skip_rows);
            gl.get_integerv(gl::kUnpackSkipPixels, &skip_pixels);
            if (force_tight) {
                gl.pixel_storei(gl::kUnpackAlignment, 1);
                gl.pixel_storei(gl::kUnpackRowLength, 0);
                gl.pixel_storei(gl::kUnpackSkipRows, 0);
                gl.pixel_storei(gl::kUnpackSkipPixels, 0);
            }
        }
        UnpackGuard(const UnpackGuard&) = delete;
        UnpackGuard& operator=(const UnpackGuard&) = delete;
        UnpackGuard(UnpackGuard&&) = delete;
        UnpackGuard& operator=(UnpackGuard&&) = delete;
        ~UnpackGuard() {
            gl.pixel_storei(gl::kUnpackAlignment, alignment);
            gl.pixel_storei(gl::kUnpackRowLength, row_length);
            gl.pixel_storei(gl::kUnpackSkipRows, skip_rows);
            gl.pixel_storei(gl::kUnpackSkipPixels, skip_pixels);
        }
    };

    struct TextureBindingGuard {
        const Gl& gl;
        GLint previous = 0;

        explicit TextureBindingGuard(const Gl& gl_in) : gl(gl_in) {
            gl.get_integerv(gl::kTextureBinding2D, &previous);
        }
        TextureBindingGuard(const TextureBindingGuard&) = delete;
        TextureBindingGuard& operator=(const TextureBindingGuard&) = delete;
        TextureBindingGuard(TextureBindingGuard&&) = delete;
        TextureBindingGuard& operator=(TextureBindingGuard&&) = delete;
        ~TextureBindingGuard() { gl.bind_texture(gl::kTexture2D, static_cast<GLuint>(previous)); }
    };

    struct YuvStateGuard {
        const Gl& gl;
        bool desktop = false;
        GLint read_fbo = 0;
        GLint draw_fbo = 0;
        GLint program = 0;
        GLint vao = 0;
        GLint active = 0;
        GLint active_texture_2d = 0;
        GLint active_sampler = 0;
        std::array<GLint, 3> textures{};
        std::array<GLint, 3> samplers{};
        GLint ubo = 0;
        GLint ubo_indexed = 0;
        GLint64 ubo_start = 0;
        GLint64 ubo_size = 0;
        std::array<GLint, 4> viewport{};
        std::array<GLint, 4> scissor_box{};
        GLboolean scissor = 0;
        GLboolean blend = 0;
        GLboolean depth = 0;
        GLboolean cull = 0;
        GLboolean fb_srgb = 0;
        UnpackGuard unpack;

        YuvStateGuard(const Gl& gl_in, bool is_desktop)
            : gl(gl_in), desktop(is_desktop), unpack(gl_in, true) {
            gl.get_integerv(gl::kReadFramebufferBinding, &read_fbo);
            gl.get_integerv(gl::kDrawFramebufferBinding, &draw_fbo);
            gl.get_integerv(gl::kCurrentProgram, &program);
            gl.get_integerv(gl::kVertexArrayBinding, &vao);
            gl.get_integerv(gl::kActiveTexture, &active);
            gl.get_integerv(gl::kTextureBinding2D, &active_texture_2d);
            gl.get_integerv(gl::kSamplerBinding, &active_sampler);
            for (std::size_t unit = 0; unit < 3; ++unit) {
                gl.active_texture(gl::kTexture0 + static_cast<GLenum>(unit));
                gl.get_integerv(gl::kTextureBinding2D, &textures.at(unit));
                gl.get_integerv(gl::kSamplerBinding, &samplers.at(unit));
            }
            gl.get_integerv(gl::kUniformBufferBinding, &ubo);
            gl.get_integeri_v(gl::kUniformBufferBinding, kYuvBinding, &ubo_indexed);
            gl.get_integer64i_v(gl::kUniformBufferStart, kYuvBinding, &ubo_start);
            gl.get_integer64i_v(gl::kUniformBufferSize, kYuvBinding, &ubo_size);
            gl.get_integerv(gl::kViewport, viewport.data());
            gl.get_integerv(gl::kScissorBox, scissor_box.data());
            scissor = gl.is_enabled(gl::kScissorTest);
            blend = gl.is_enabled(gl::kBlend);
            depth = gl.is_enabled(gl::kDepthTest);
            cull = gl.is_enabled(gl::kCullFace);
            if (desktop) {
                fb_srgb = gl.is_enabled(gl::kFramebufferSrgb);
            }
        }
        YuvStateGuard(const YuvStateGuard&) = delete;
        YuvStateGuard& operator=(const YuvStateGuard&) = delete;
        YuvStateGuard(YuvStateGuard&&) = delete;
        YuvStateGuard& operator=(YuvStateGuard&&) = delete;
        ~YuvStateGuard() {
            for (std::size_t unit = 0; unit < 3; ++unit) {
                gl.active_texture(gl::kTexture0 + static_cast<GLenum>(unit));
                gl.bind_texture(gl::kTexture2D, static_cast<GLuint>(textures.at(unit)));
                gl.bind_sampler(static_cast<GLuint>(unit), static_cast<GLuint>(samplers.at(unit)));
            }
            gl.active_texture(static_cast<GLenum>(active));
            gl.bind_texture(gl::kTexture2D, static_cast<GLuint>(active_texture_2d));
            const auto active_unit =
                static_cast<GLuint>(std::max(active - static_cast<GLint>(gl::kTexture0), 0));
            gl.bind_sampler(active_unit, static_cast<GLuint>(active_sampler));
            if (ubo_indexed != 0 && ubo_size > 0) {
                gl.bind_buffer_range(
                    gl::kUniformBuffer, kYuvBinding, static_cast<GLuint>(ubo_indexed),
                    static_cast<GLintptr>(ubo_start), static_cast<GLsizeiptr>(ubo_size));
            } else {
                gl.bind_buffer_base(gl::kUniformBuffer, kYuvBinding,
                                    static_cast<GLuint>(ubo_indexed));
            }
            gl.bind_buffer(gl::kUniformBuffer, static_cast<GLuint>(ubo));
            gl.bind_vertex_array(static_cast<GLuint>(vao));
            gl.use_program(static_cast<GLuint>(program));
            gl.bind_framebuffer(gl::kReadFramebuffer, static_cast<GLuint>(read_fbo));
            gl.bind_framebuffer(gl::kDrawFramebuffer, static_cast<GLuint>(draw_fbo));
            gl.viewport(viewport[0], viewport[1], viewport[2], viewport[3]);
            gl.scissor(scissor_box[0], scissor_box[1], scissor_box[2], scissor_box[3]);
            if (scissor != 0) {
                gl.enable(gl::kScissorTest);
            } else {
                gl.disable(gl::kScissorTest);
            }
            if (blend != 0) {
                gl.enable(gl::kBlend);
            } else {
                gl.disable(gl::kBlend);
            }
            if (depth != 0) {
                gl.enable(gl::kDepthTest);
            } else {
                gl.disable(gl::kDepthTest);
            }
            if (cull != 0) {
                gl.enable(gl::kCullFace);
            } else {
                gl.disable(gl::kCullFace);
            }
            if (desktop) {
                if (fb_srgb != 0) {
                    gl.enable(gl::kFramebufferSrgb);
                } else {
                    gl.disable(gl::kFramebufferSrgb);
                }
            }
        }
    };

    Result<void> convert_yuv_to_rgba(const YuvUpload& yuv, TextureId target) override {
        return convert_yuv_impl(yuv, target, true, std::nullopt);
    }

    Result<void> convert_yuv_to_sampled(const YuvUpload& yuv, TextureId target,
                                        std::optional<MipMode> mip_mode) override {
        return convert_yuv_impl(yuv, target, false, mip_mode);
    }

    struct YuvMipScratch {
        GLuint texture = 0;
        GLuint fbo = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        GLenum format = 0;
    };

    bool supports_yuv_mip_rgba32f() {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (yuv_mip_rgba32f_forced_unavailable_for_test()) {
            return false;
        }
#endif
        if (yuv_mip_rgba32f_probed_) {
            return yuv_mip_rgba32f_;
        }
        yuv_mip_rgba32f_probed_ = true;
        GLuint probe_tex = 0;
        GLuint probe_fbo = 0;
        gl_.gen_textures(1, &probe_tex);
        gl_.active_texture(gl::kTexture0);
        gl_.bind_texture(gl::kTexture2D, probe_tex);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMinFilter, static_cast<GLint>(gl::kNearest));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMagFilter, static_cast<GLint>(gl::kNearest));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapS, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapT, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureBaseLevel, 0);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMaxLevel, 0);
        gl_.tex_image_2d(gl::kTexture2D, 0, static_cast<GLint>(gl::kRgba32F), 1, 1, 0, gl::kRgba,
                         gl::kFloat, nullptr);
        const GLenum tex_error = gl_.get_error();
        GLenum status = 0;
        if (tex_error == gl::kNoError) {
            gl_.gen_framebuffers(1, &probe_fbo);
            gl_.bind_framebuffer(gl::kFramebuffer, probe_fbo);
            gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D,
                                       probe_tex, 0);
            status = gl_.check_framebuffer_status(gl::kFramebuffer);
            gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D, 0,
                                       0);
            gl_.delete_framebuffers(1, &probe_fbo);
        }
        gl_.delete_textures(1, &probe_tex);
        while (gl_.get_error() != gl::kNoError) {
        }
        yuv_mip_rgba32f_ = tex_error == gl::kNoError && status == gl::kFramebufferComplete;
        return yuv_mip_rgba32f_;
    }

    struct YuvPublishDetachGuard {
        const Gl& gl;
        GLuint& fbo;
        bool dirty = false;

        YuvPublishDetachGuard(const Gl& gl_in, GLuint& fbo_in) : gl(gl_in), fbo(fbo_in) {}
        YuvPublishDetachGuard(const YuvPublishDetachGuard&) = delete;
        YuvPublishDetachGuard& operator=(const YuvPublishDetachGuard&) = delete;
        YuvPublishDetachGuard(YuvPublishDetachGuard&&) = delete;
        YuvPublishDetachGuard& operator=(YuvPublishDetachGuard&&) = delete;
        ~YuvPublishDetachGuard() {
            if (dirty && fbo != 0) {
                gl.bind_framebuffer(gl::kFramebuffer, fbo);
                gl.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D,
                                          0, 0);
            }
        }
    };

    Result<void> ensure_yuv_mip_scratch(YuvMipScratch& scratch, std::uint32_t width,
                                        std::uint32_t height, GLenum internal) const {
        const bool same_format = scratch.format == internal;
        if (scratch.texture != 0 && scratch.fbo != 0 && same_format && scratch.width >= width &&
            scratch.height >= height) {
            return {};
        }
        const std::uint32_t alloc_w = same_format ? std::max(scratch.width, width) : width;
        const std::uint32_t alloc_h = same_format ? std::max(scratch.height, height) : height;
        if (scratch.fbo != 0) {
            gl_.delete_framebuffers(1, &scratch.fbo);
            scratch.fbo = 0;
        }
        if (scratch.texture != 0) {
            gl_.delete_textures(1, &scratch.texture);
            scratch.texture = 0;
        }
        scratch.width = 0;
        scratch.height = 0;
        scratch.format = 0;
        gl_.gen_textures(1, &scratch.texture);
        gl_.active_texture(gl::kTexture0);
        gl_.bind_texture(gl::kTexture2D, scratch.texture);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMinFilter, static_cast<GLint>(gl::kNearest));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMagFilter, static_cast<GLint>(gl::kNearest));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapS, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapT, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureBaseLevel, 0);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMaxLevel, 0);
        const GLenum upload_type = internal == gl::kRgba32F ? gl::kFloat : gl::kUnsignedByte;
        gl_.tex_image_2d(gl::kTexture2D, 0, static_cast<GLint>(internal),
                         static_cast<GLsizei>(alloc_w), static_cast<GLsizei>(alloc_h), 0, gl::kRgba,
                         upload_type, nullptr);
        gl_.gen_framebuffers(1, &scratch.fbo);
        gl_.bind_framebuffer(gl::kFramebuffer, scratch.fbo);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D,
                                   scratch.texture, 0);
        const GLenum status = gl_.check_framebuffer_status(gl::kFramebuffer);
        if (status != gl::kFramebufferComplete) {
            gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D, 0,
                                       0);
            gl_.delete_framebuffers(1, &scratch.fbo);
            gl_.delete_textures(1, &scratch.texture);
            scratch.fbo = 0;
            scratch.texture = 0;
            return make_error(ErrorCode::PlatformFailure,
                              "OpenGL can't create the YUV mip framebuffer: " + hex(status));
        }
        scratch.width = alloc_w;
        scratch.height = alloc_h;
        scratch.format = internal;
        return {};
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
        make_current();
        if (auto prior = check_errors("previous OpenGL work"); !prior) {
            return prior;
        }
        const YuvStateGuard guard(gl_, api_ == GlApi::Desktop);
        YuvPublishDetachGuard publish_detach(gl_, yuv_publish_fbo_);
        const TextureFormat plane_format = yuv.bits > 8 ? TextureFormat::R16 : TextureFormat::R8;
        const std::uint32_t target_levels = effective_mip_levels(target_desc);
        if (!supports(plane_format) || (target_levels > 1U && !supports_yuv_mip_rgba32f())) {
            auto payload =
                yuv_to_sampled_cpu_chain(yuv, target_desc, require_render_target, mip_mode);
            if (!payload) {
                return payload.error();
            }
            gl_.active_texture(gl::kTexture0);
            return update_texture(target, payload.value());
        }
        const MipMode resolved_mode = resolve_yuv_mip_mode(target_desc, mip_mode);
        if (yuv_program_ == 0) {
            auto program = link(shaders::kYuvToRgbaVertexGlsl, shaders::kYuvToRgbaFragmentGlsl,
                                kYuvSamplerNames, "the YUV conversion shader");
            if (!program) {
                return program.error();
            }
            yuv_program_ = program.value();
            gl_.gen_vertex_arrays(1, &yuv_vertex_array_);
            gl_.gen_buffers(1, &yuv_uniform_buffer_);
        }
        if (target_levels > 1U) {
            if (yuv_mip_program_ == 0) {
                auto program = link(shaders::kYuvMipVertexGlsl, shaders::kYuvMipFragmentGlsl,
                                    kYuvMipSamplerNames, "the YUV mip shader");
                if (!program) {
                    return program.error();
                }
                yuv_mip_program_ = program.value();
            }
            if (yuv_publish_fbo_ == 0) {
                gl_.gen_framebuffers(1, &yuv_publish_fbo_);
            }
#ifdef SLASH_RENDER_TEST_HOOKS
            record_gl_yuv_publish_fbo_for_test(yuv_publish_fbo_);
#endif
            if (auto ready = ensure_yuv_mip_scratch(yuv_mip_base_, target_desc.width,
                                                    target_desc.height, gl::kRgba8);
                !ready) {
                return ready.error();
            }
            const auto [mip1_w, mip1_h] = mip_size(target_desc.width, target_desc.height, 1U);
            if (auto ready =
                    ensure_yuv_mip_scratch(yuv_mip_scratch_[0], mip1_w, mip1_h, gl::kRgba32F);
                !ready) {
                return ready.error();
            }
            if (target_levels > 2U) {
                const auto [mip2_w, mip2_h] = mip_size(target_desc.width, target_desc.height, 2U);
                if (auto ready =
                        ensure_yuv_mip_scratch(yuv_mip_scratch_[1], mip2_w, mip2_h, gl::kRgba32F);
                    !ready) {
                    return ready.error();
                }
            }
        }
        GLuint level0_fbo = 0;
        if (target_levels == 1U) {
            auto framebuffer = attach(it->second);
            if (!framebuffer) {
                return framebuffer.error();
            }
            level0_fbo = framebuffer.value();
        } else {
            level0_fbo = yuv_mip_base_.fbo;
        }
        const YuvPlaneSize chroma = yuv_chroma_size(yuv);
        const std::size_t plane_count = yuv.monochrome ? 1U : 3U;
        const std::size_t bpp = yuv.bits > 8 ? 2U : 1U;
        const GLenum internal = plane_format == TextureFormat::R16 ? gl::kR16 : gl::kR8;
        const GLenum type = texel_type(plane_format);
        for (std::size_t i = 0; i < plane_count; ++i) {
            const std::uint32_t w = i == 0 ? yuv.width : chroma.width;
            const std::uint32_t h = i == 0 ? yuv.height : chroma.height;
            YuvPlane& plane = yuv_planes_.at(i);
            if (plane.gl == 0 || plane.width != w || plane.height != h ||
                plane.format != plane_format) {
                if (plane.gl != 0) {
                    gl_.delete_textures(1, &plane.gl);
                }
                plane = {.gl = 0, .width = w, .height = h, .format = plane_format};
                gl_.gen_textures(1, &plane.gl);
                gl_.active_texture(gl::kTexture0);
                gl_.bind_texture(gl::kTexture2D, plane.gl);
                gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMinFilter,
                                   static_cast<GLint>(gl::kLinear));
                gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMagFilter,
                                   static_cast<GLint>(gl::kLinear));
                gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapS,
                                   static_cast<GLint>(gl::kClampToEdge));
                gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapT,
                                   static_cast<GLint>(gl::kClampToEdge));
                gl_.tex_image_2d(gl::kTexture2D, 0, static_cast<GLint>(internal),
                                 static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, gl::kRed,
                                 type, nullptr);
            }
        }
        for (std::size_t i = 0; i < plane_count; ++i) {
            const YuvPlane& plane = yuv_planes_.at(i);
            const std::ptrdiff_t stride = i == 0 ? yuv.strides[0] : yuv.strides[1];
            const std::size_t row_bytes = std::size_t{plane.width} * bpp;
            const void* data = yuv.planes[i];
            if (stride != static_cast<std::ptrdiff_t>(row_bytes)) {
                pack_yuv_plane(yuv.planes[i], stride, plane.width, plane.height, bpp, yuv_pack_);
                data = yuv_pack_.data();
            }
            gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(i));
            gl_.bind_texture(gl::kTexture2D, plane.gl);
            gl_.tex_sub_image_2d(gl::kTexture2D, 0, 0, 0, static_cast<GLsizei>(plane.width),
                                 static_cast<GLsizei>(plane.height), gl::kRed, type, data);
        }

        const YuvUniforms uniforms = yuv_uniforms(yuv, target_levels == 1U && target_desc.srgb);
        gl_.bind_buffer(gl::kUniformBuffer, yuv_uniform_buffer_);
        gl_.buffer_data(gl::kUniformBuffer, static_cast<GLsizeiptr>(sizeof(uniforms)), &uniforms,
                        gl::kStreamDraw);

        gl_.bind_framebuffer(gl::kFramebuffer, level0_fbo);
        gl_.viewport(0, 0, static_cast<GLsizei>(target_desc.width),
                     static_cast<GLsizei>(target_desc.height));
        gl_.disable(gl::kScissorTest);
        gl_.disable(gl::kBlend);
        gl_.disable(gl::kDepthTest);
        gl_.disable(gl::kCullFace);
        if (api_ == GlApi::Desktop) {
            if (target_levels == 1U && target_desc.srgb) {
                gl_.enable(gl::kFramebufferSrgb);
            } else {
                gl_.disable(gl::kFramebufferSrgb);
            }
        }
        gl_.use_program(yuv_program_);
        gl_.bind_vertex_array(yuv_vertex_array_);
        gl_.bind_buffer_range(gl::kUniformBuffer, kYuvBinding, yuv_uniform_buffer_, 0,
                              static_cast<GLsizeiptr>(sizeof(uniforms)));
        const GLuint y_sampler = sampler_for({.filter = Filter::Nearest, .repeat = false});
        const GLuint c_sampler = sampler_for({.filter = yuv.chroma_filter, .repeat = false});
        for (std::size_t unit = 0; unit < 3; ++unit) {
            const GLuint tex =
                (yuv.monochrome || unit == 0) ? yuv_planes_[0].gl : yuv_planes_.at(unit).gl;
            gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(unit));
            gl_.bind_texture(gl::kTexture2D, tex);
            gl_.bind_sampler(static_cast<GLuint>(unit), unit == 0 ? y_sampler : c_sampler);
        }
        gl_.draw_arrays(gl::kTriangles, 0, 3);
        if (target_levels > 1U) {
            gl_.use_program(yuv_mip_program_);
            gl_.active_texture(gl::kTexture0);
            gl_.bind_sampler(0, 0);
            const std::uint32_t mode_flag = yuv_mip_mode_flag(resolved_mode);
            const std::uint32_t srgb_flag = target_desc.srgb ? 1U : 0U;
            const auto run_mip_pass = [&](GLuint fbo, GLuint src_tex, std::uint32_t dst_w,
                                          std::uint32_t dst_h, const YuvMipUniforms& mip_uniforms,
                                          bool fb_srgb) {
                if (api_ == GlApi::Desktop) {
                    if (fb_srgb) {
                        gl_.enable(gl::kFramebufferSrgb);
                    } else {
                        gl_.disable(gl::kFramebufferSrgb);
                    }
                }
                gl_.bind_framebuffer(gl::kFramebuffer, fbo);
                gl_.viewport(0, 0, static_cast<GLsizei>(dst_w), static_cast<GLsizei>(dst_h));
                gl_.bind_texture(gl::kTexture2D, src_tex);
                gl_.bind_buffer(gl::kUniformBuffer, yuv_uniform_buffer_);
                gl_.buffer_data(gl::kUniformBuffer, static_cast<GLsizeiptr>(sizeof(mip_uniforms)),
                                &mip_uniforms, gl::kStreamDraw);
                gl_.bind_buffer_range(gl::kUniformBuffer, kYuvBinding, yuv_uniform_buffer_, 0,
                                      static_cast<GLsizeiptr>(sizeof(mip_uniforms)));
                gl_.draw_arrays(gl::kTriangles, 0, 3);
            };
            const auto publish_mip = [&](std::uint32_t level, GLuint src_tex, std::uint32_t dst_w,
                                         std::uint32_t dst_h,
                                         std::uint32_t raw_flag) -> Result<void> {
                gl_.bind_framebuffer(gl::kFramebuffer, yuv_publish_fbo_);
                publish_detach.dirty = true;
                gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D,
                                           it->second.gl, static_cast<GLint>(level));
                if (level == 0U) {
                    const GLenum status = gl_.check_framebuffer_status(gl::kFramebuffer);
                    if (status != gl::kFramebufferComplete) {
                        return make_error(ErrorCode::PlatformFailure,
                                          "OpenGL can't draw into the target mip framebuffer: " +
                                              hex(status));
                    }
                }
                const YuvMipUniforms mip_uniforms{
                    .dims = {dst_w, dst_h, dst_w, dst_h},
                    .flags = {static_cast<std::uint32_t>(YuvMipPass::Publish), mode_flag, raw_flag,
                              srgb_flag}};
                run_mip_pass(yuv_publish_fbo_, src_tex, dst_w, dst_h, mip_uniforms,
                             target_desc.srgb);
                return Result<void>{};
            };
            if (auto pub0 = publish_mip(0U, yuv_mip_base_.texture, target_desc.width,
                                        target_desc.height, 1U);
                !pub0) {
                return pub0.error();
            }
            std::uint32_t src_w = target_desc.width;
            std::uint32_t src_h = target_desc.height;
            for (std::uint32_t level = 1U; level < target_levels; ++level) {
                const auto [dst_w, dst_h] = mip_size(target_desc.width, target_desc.height, level);
                const YuvMipScratch& src =
                    level == 1U ? yuv_mip_base_ : yuv_mip_scratch_.at((level - 2U) & 1U);
                const YuvMipScratch& dst = yuv_mip_scratch_.at((level - 1U) & 1U);
                const YuvMipUniforms down_uniforms{
                    .dims = {src_w, src_h, dst_w, dst_h},
                    .flags = {static_cast<std::uint32_t>(YuvMipPass::Downsample), mode_flag,
                              level == 1U ? 1U : 0U, 0U}};
                run_mip_pass(dst.fbo, src.texture, dst_w, dst_h, down_uniforms, false);
                if (auto pub = publish_mip(level, dst.texture, dst_w, dst_h, 0U); !pub) {
                    return pub.error();
                }
                src_w = dst_w;
                src_h = dst_h;
            }
        }
        if (radiance_.key && radiance_.key->texture == target) {
            radiance_.key.reset();
        }
        return check_errors("converting YUV");
    }

    void destroy_texture(TextureId texture) override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return;
        }
        if (in_frame_) {
            pending_release_.push_back(it->second);
        } else {
            make_current();
            delete_texture(it->second);
        }
        forget_compositor_history(texture);
        textures_.erase(it);
        ++texture_epoch_;
    }

    Result<ShaderId> create_shader(const CompiledShader& shader) override {
        if (auto checked = check_compiled_shader(shader, Backend::OpenGl); !checked) {
            return checked.error();
        }
        if (shader.type == ShaderType::Compositor) {
            if (shader.compositor_compute) {
                const auto id = static_cast<ShaderId>(next_shader_++);
                compositor_shaders_.emplace(
                    id, GlCompositorShader{.outputs = shader.compositor_outputs, .compute = true});
                return id;
            }
            make_current();
            auto program = link(shader.glsl_vertex, shader.glsl_fragment, kCompositorSamplerNames,
                                "the game's compositor shader");
            if (!program) {
                return program.error();
            }
            const auto id = static_cast<ShaderId>(next_shader_++);
            compositor_shaders_.emplace(id, GlCompositorShader{.program = program.value(),
                                                               .outputs = shader.compositor_outputs,
                                                               .compute = false});
            return id;
        }
        make_current();
        const bool spatial = shader.type == ShaderType::Spatial;
        auto program =
            spatial ? link(at_w1_vertex(shader.vertex_used ? shader.glsl_vertex
                                                           : joined(shaders::kMeshVertexGlsl)),
                           at_w1_fragment(shader.glsl_fragment), kMeshSamplerNames,
                           "the game's spatial shader")
                    : link(shader.glsl_vertex, shader.glsl_fragment, kMaterialSamplerNames,
                           "the game's shader");
        if (!program) {
            return program.error();
        }
        GLuint shadow = 0;
        if (spatial && shader.shadows_used()) {
            auto made =
                link(at_w1_vertex(shader.shadow_vertex.glsl), at_w1_fragment(shader.shadow.glsl),
                     kMeshSamplerNames, "the game's spatial shader's shadows");
            if (!made) {
                gl_.delete_program(program.value());
                return made.error();
            }
            shadow = made.value();
        }
        const auto id = static_cast<ShaderId>(next_shader_++);
        (spatial ? spatial_programs_ : game_programs_)[id] = program.value();
        if (shadow != 0) {
            spatial_shadow_programs_[id] = shadow;
        }
        return id;
    }

    void destroy_shader(ShaderId shader) override {
        if (const auto it = compositor_shaders_.find(shader); it != compositor_shaders_.end()) {
            if (it->second.program != 0) {
                if (in_frame_) {
                    pending_programs_.push_back(it->second.program);
                } else {
                    make_current();
                    gl_.delete_program(it->second.program);
                }
            }
            compositor_shaders_.erase(it);
            return;
        }
        auto& programs = spatial_programs_.contains(shader) ? spatial_programs_ : game_programs_;
        const auto it = programs.find(shader);
        if (it == programs.end()) {
            return;
        }
        std::vector<GLuint> going{it->second};
        if (const auto shadow = spatial_shadow_programs_.find(shader);
            shadow != spatial_shadow_programs_.end()) {
            going.push_back(shadow->second);
            spatial_shadow_programs_.erase(shadow);
        }
        for (const GLuint program : going) {
            if (in_frame_) {
                pending_programs_.push_back(program);
            } else {
                make_current();
                gl_.delete_program(program);
            }
        }
        programs.erase(it);
    }

    Result<ParticlesId> create_particles(std::uint32_t amount, std::uint32_t trail) override {
        return particles_.create(amount, trail);
    }

    void destroy_particles(ParticlesId particles) override { particles_.destroy(particles); }

    Result<void> process_particle_chain(std::span<const ParticleRun> chain) override {
        return particles_.process(chain);
    }

    Result<void> draw_particles(ParticlesId particles, TextureId texture, const ParticleDraw& look,
                                const Material& material) override {
        if (!in_frame_) {
            return no_frame("draw_particles");
        }
        if (auto made = particles_.vertices(particles, look, vertices_.size(), particle_vertices_);
            !made) {
            return made;
        }
        if (texture != TextureId::None) {
            if (!textures_.contains(texture)) {
                return unknown_texture(texture);
            }
            if (texture == frame_.target) {
                return target_in_use(texture);
            }
        }
        if (auto checked = check_material(
                material, frame_.target, [&](TextureId id) { return textures_.contains(id); },
                [&](ShaderId id) { return game_programs_.contains(id); });
            !checked) {
            return checked;
        }
        if (auto checked = check_vertices(particle_vertices_, vertices_.size()); !checked) {
            return checked;
        }
        if (auto checked = check_lighting_textures(
                frame_.lighting, [&](TextureId id) { return textures_.contains(id); });
            !checked) {
            return checked;
        }
        if (particle_vertices_.empty() || frame_width_ == 0) {
            return {};
        }
        if (material.scissor) {
            const auto clamped = clamp_scissor(*material.scissor, frame_width_, frame_height_);
            if (clamped[2] <= 0 || clamped[3] <= 0) {
                return {};
            }
        }
        break_batch_ = true;
        auto drawn = draw(texture, particle_vertices_, material);
        break_batch_ = true;
        return drawn;
    }

    Result<std::vector<Particle>> read_particles(ParticlesId particles) override {
        if (in_frame_) {
            return frame_in_progress("read_particles");
        }
        return particles_.read(particles);
    }

    Result<MeshId> create_mesh(std::span<const Vertex3D> vertices,
                               std::span<const std::uint32_t> indices,
                               std::span<const std::span<const std::uint32_t>> lods,
                               std::span<const float> lod_distances) override {
        if (auto checked = check_mesh(vertices, indices, lods, lod_distances); !checked) {
            return checked.error();
        }
        GlMesh mesh{.vertex_count = vertices.size(),
                    .bounds = mesh_bounds(vertices),
                    .lod_distances = {lod_distances.begin(), lod_distances.end()}};
        const std::vector<std::uint32_t> all =
            mesh_index_buffer(vertices.size(), indices, lods, mesh.ranges);
        indices = all;
        make_current();
        gl_.gen_vertex_arrays(1, &mesh.vertex_array);
        gl_.gen_buffers(1, &mesh.vertices);
        gl_.gen_buffers(1, &mesh.indices);
        gl_.bind_vertex_array(mesh.vertex_array);
        gl_.bind_buffer(gl::kArrayBuffer, mesh.vertices);
        gl_.buffer_data(gl::kArrayBuffer, static_cast<GLsizeiptr>(vertices.size_bytes()),
                        vertices.data(), gl::kStaticDraw);
        constexpr auto kStride = static_cast<GLsizei>(sizeof(Vertex3D));
        gl_.vertex_attrib_pointer(0, 3, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, position)));
        gl_.vertex_attrib_pointer(1, 3, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, normal)));
        gl_.vertex_attrib_pointer(2, 4, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, tangent)));
        gl_.vertex_attrib_pointer(3, 2, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, uv)));
        gl_.vertex_attrib_pointer(4, 4, gl::kUnsignedByte, gl::kTrue, kStride,
                                  offset(offsetof(Vertex3D, rgba)));
        gl_.vertex_attrib_pointer(5, 2, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, uv2)));
        for (GLuint location = 0; location < 6; ++location) {
            gl_.enable_vertex_attrib_array(location);
        }
        gl_.bind_buffer(gl::kElementArrayBuffer, mesh.indices);
        gl_.buffer_data(gl::kElementArrayBuffer, static_cast<GLsizeiptr>(indices.size_bytes()),
                        indices.data(), gl::kStaticDraw);
        mesh.index_capacity = indices.size_bytes();
        gl_.bind_vertex_array(0);
        if (auto checked = check_errors("creating a mesh"); !checked) {
            delete_mesh(mesh);
            return checked.error();
        }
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
        make_current();
        gl_.bind_buffer(gl::kArrayBuffer, it->second.vertices);
        gl_.buffer_sub_data(gl::kArrayBuffer, 0, static_cast<GLsizeiptr>(vertices.size_bytes()),
                            vertices.data());
        gl_.bind_buffer(gl::kArrayBuffer, 0);
        it->second.bounds = mesh_bounds(vertices);
        return check_errors("updating a mesh");
    }

    Result<void> update_mesh_indices(MeshId mesh, std::span<const std::uint32_t> indices) override {
        if (in_frame_) {
            return frame_in_progress("update_mesh_indices");
        }
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return unknown_mesh(mesh);
        }
        GlMesh& found = it->second;
        if (auto checked = check_mesh_indices(indices, found.vertex_count); !checked) {
            return checked;
        }
        make_current();
        gl_.bind_vertex_array(found.vertex_array);
        gl_.bind_buffer(gl::kElementArrayBuffer, found.indices);
        const auto bytes = static_cast<GLsizeiptr>(indices.size_bytes());
        std::size_t capacity = found.index_capacity;
        if (indices.size_bytes() <= capacity) {
            gl_.buffer_sub_data(gl::kElementArrayBuffer, 0, bytes, indices.data());
        } else {
            gl_.buffer_data(gl::kElementArrayBuffer, bytes, indices.data(), gl::kStaticDraw);
            capacity = indices.size_bytes();
        }
        gl_.bind_vertex_array(0);
        if (auto checked = check_errors("updating a mesh's indices"); !checked) {
            return checked;
        }
        found.index_capacity = capacity;
        found.ranges = {{.first = 0, .count = static_cast<std::uint32_t>(indices.size())}};
        found.lod_distances.clear();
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
        if (in_frame_) {
            pending_meshes_.push_back(it->second);
        } else {
            make_current();
            delete_mesh(it->second);
        }
        meshes_.erase(it);
    }

    Result<MaterialId> create_material(const Material3D& given) override {
        if (in_frame_) {
            return frame_in_progress("create_material");
        }
        const Material3D material = without_virtual_ground(given);
        if (auto checked = check_material_3d(material, TextureId::None,
                                             [&](TextureId id) { return textures_.contains(id); });
            !checked) {
            return checked.error();
        }
        if (material.shader != ShaderId::None && !spatial_programs_.contains(material.shader)) {
            return not_spatial_shader(material.shader);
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

    Result<void> update_material(MaterialId id, const Material3D& given) override {
        if (in_frame_) {
            return frame_in_progress("update_material");
        }
        const auto it = materials_.find(id);
        if (it == materials_.end()) {
            return unknown_material(id);
        }
        const Material3D material = without_virtual_ground(given);
        if (auto checked = check_material_3d(
                material, TextureId::None, [&](TextureId tex) { return textures_.contains(tex); });
            !checked) {
            return checked;
        }
        if (material.shader != ShaderId::None && !spatial_programs_.contains(material.shader)) {
            return not_spatial_shader(material.shader);
        }
        const bool uv_dirty = material_uv_changed(it->second.material, material);
        MeshSurfaceUniforms surface = mesh_surface_uniforms(material, 0);
        apply_mesh_srgb_flags(surface, material,
                              [this](TextureId tex) { return texture_is_srgb(tex); });
        it->second = StoredMaterial{.material = material,
                                    .surface = surface,
                                    .texture_epoch = texture_epoch_,
                                    .has_textures = material_has_textures(material)};
        ++stats_.scene_material_uploads;
        if (uv_dirty) {
            for (auto& [inst_id, inst] : instances_) {
                if (inst.material == id && inst.slot_count > 0U) {
                    inst.dirty_uv = true;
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
        if (!materials_.contains(desc.material)) {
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
        inst.transforms.assign(desc.transforms.begin(), desc.transforms.end());
        if (!desc.previous_transforms.empty()) {
            inst.previous.assign(desc.previous_transforms.begin(), desc.previous_transforms.end());
        } else {
            inst.previous.assign(desc.transforms.begin(), desc.transforms.end());
        }
        instances_[id] = std::move(inst);
        stats_.scene_instance_uploads += count;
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
        if (!materials_.contains(desc.material)) {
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
        }
        inst.mesh = desc.mesh;
        inst.material = desc.material;
        inst.layers = desc.layers;
        inst.shadows = desc.shadows;
        inst.lod = desc.lod;
        inst.lod_bias = desc.lod_bias;
        inst.transforms.assign(desc.transforms.begin(), desc.transforms.end());
        if (!desc.previous_transforms.empty()) {
            inst.previous.assign(desc.previous_transforms.begin(), desc.previous_transforms.end());
        } else {
            inst.previous.assign(desc.transforms.begin(), desc.transforms.end());
        }
        inst.dirty_uv = false;
        stats_.scene_instance_uploads += count;
        return {};
    }

    void destroy_mesh_instance(MeshInstanceId id) override {
        const auto it = instances_.find(id);
        if (it == instances_.end()) {
            return;
        }
        persistent_slots_.free(it->second.slot_base, it->second.slot_count);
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
        PersistentInstance& inst = it->second;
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
            if (auto checked =
                    check_material_textures(mat.material, frame_.target,
                                            [&](TextureId tex) { return textures_.contains(tex); });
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
        if (mat.material.shader != ShaderId::None &&
            !spatial_programs_.contains(mat.material.shader)) {
            return not_spatial_shader(mat.material.shader);
        }
        if (inst.dirty_uv) {
            stats_.scene_instance_uploads += inst.slot_count;
            inst.dirty_uv = false;
        }
        if (inst.slot_count == 0U || frame_width_ == 0) {
            return {};
        }
        make_current();
        if (auto program = mesh_program(); !program) {
            return program.error();
        }
        if (auto depth = depth_buffer(frame_width_, frame_height_); !depth) {
            return depth.error();
        }
        if (auto ready = prepare_shadows(*frame_.scene); !ready) {
            return ready;
        }
        if (alpha_hashed(mat.material)) {
            if (auto program = hashed_mesh_program(); !program) {
                return program.error();
            }
            if (shadow_plan_ && !shadow_plan_->passes.empty() && hashed_shadow_program_ == 0) {
                auto program = link(at_w1_vertex(shaders::kShadowVertexGlsl),
                                    at_w1_fragment(shaders::kShadowFragmentGlsl), kShadowSamplers,
                                    "the alpha hash shadow shader");
                if (!program) {
                    return program.error();
                }
                hashed_shadow_program_ = program.value();
            }
        }
        if (auto ready = prepare_radiance(*frame_.scene); !ready) {
            return ready;
        }
        MeshBatch batch{.vertex_array = mesh_it->second.vertex_array,
                        .bounds = mesh_it->second.bounds,
                        .range = mesh_it->second.ranges[0],
                        .units = {}};
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(mat.material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.units.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
        }
        if (mat.material.shader != ShaderId::None) {
            batch.program = spatial_programs_.at(mat.material.shader);
            if (const auto shadow = spatial_shadow_programs_.find(mat.material.shader);
                shadow != spatial_shadow_programs_.end()) {
                batch.shadow_program = shadow->second;
            }
        }
        const std::uint32_t layers = draw.layers.value_or(inst.layers);
        const ShadowCasting shadows = draw.shadows.value_or(inst.shadows);
        const LodView lod_view =
            make_lod_view(frame_.scene->camera, frame_.scene->projection,
                          static_cast<float>(frame_width_), frame_.scene->mesh_lod_threshold);
        std::uint64_t triangles = 0;
        for (std::size_t i = 0; i < inst.transforms.size(); ++i) {
            const std::uint32_t picked = pick_mesh_lod(
                lod_view, inst.transforms[i], mesh_it->second.bounds.low,
                mesh_it->second.bounds.high, mesh_it->second.lod_distances, inst.lod_bias, lod,
                static_cast<std::uint32_t>(mesh_it->second.ranges.size()));
            MeshBatch item_batch = batch;
            item_batch.range = mesh_it->second.ranges[picked];
            mesh_draws_.push_back(
                {.mesh = inst.mesh,
                 .transform = inst.transforms[i],
                 .material = mat.material,
                 .layers = layers,
                 .shadows = shadows,
                 .previous = draw.ignore_previous ? inst.transforms[i] : inst.previous[i],
                 .lod = picked});
            mesh_batches_.push_back(item_batch);
            triangles += item_batch.range.count / 3;
        }
        ++stats_.draws;
        stats_.triangles += triangles;
        return {};
    }

    Result<ClusterMeshId> create_cluster_mesh(const ClusterMeshDesc& desc) override {
        if (in_frame_) {
            return frame_in_progress("create_cluster_mesh");
        }
        if (auto checked = validate_cluster_mesh_desc(desc); !checked) {
            return checked.error();
        }
        const Bounds bounds = resolve_cluster_mesh_bounds(desc);
        const std::array<float, 3> zero{};
        const bool has_base_bounds =
            !desc.vertices.empty() || desc.low != zero || desc.high != zero;
        GlClusterMesh mesh{
            .vertices = 0,
            .indices = {desc.indices.begin(), desc.indices.end()},
            .groups = pack_cluster_groups(desc.groups),
            .clusters = pack_cluster_descs(desc.clusters),
            .feedback = std::vector<std::uint32_t>(desc.groups.size(), 0U),
            .group_count = static_cast<std::uint32_t>(desc.groups.size()),
            .cluster_count = static_cast<std::uint32_t>(desc.clusters.size()),
            .bounds = bounds,
            .base_bounds = bounds,
            .has_base_bounds = has_base_bounds,
            .max_extent = cluster_mesh_max_extent(desc),
        };
        make_current();
        gl_.gen_buffers(1, &mesh.vertices);
        gl_.bind_buffer(gl::kArrayBuffer, mesh.vertices);
        gl_.buffer_data(gl::kArrayBuffer, static_cast<GLsizeiptr>(desc.vertices.size_bytes()),
                        desc.vertices.empty() ? nullptr : desc.vertices.data(), gl::kStaticDraw);
        gl_.bind_buffer(gl::kArrayBuffer, 0);
        if (auto checked = check_errors("creating a cluster mesh"); !checked) {
            gl_.delete_buffers(1, &mesh.vertices);
            return checked.error();
        }
        const auto id = static_cast<ClusterMeshId>(next_cluster_mesh_++);
        cluster_meshes_[id] = std::move(mesh);
        return id;
    }

    Result<void> update_cluster_mesh_pages(ClusterMeshId mesh,
                                           const ClusterMeshPageUpdate& update) override {
        if (in_frame_) {
            return frame_in_progress("update_cluster_mesh_pages");
        }
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return unknown_cluster_mesh(mesh);
        }
        GlClusterMesh& data = it->second;
        if (auto checked = validate_cluster_mesh_page_update(data.group_count, data.cluster_count,
                                                             data.clusters, update);
            !checked) {
            return checked;
        }
        make_current();
        GLuint next_vertices = 0;
        gl_.gen_buffers(1, &next_vertices);
        gl_.bind_buffer(gl::kArrayBuffer, next_vertices);
        gl_.buffer_data(gl::kArrayBuffer, static_cast<GLsizeiptr>(update.vertices.size_bytes()),
                        update.vertices.empty() ? nullptr : update.vertices.data(),
                        gl::kStreamDraw);
        gl_.bind_buffer(gl::kArrayBuffer, 0);
        if (auto checked = check_errors("updating a cluster mesh's pages"); !checked) {
            gl_.delete_buffers(1, &next_vertices);
            return checked;
        }
        std::vector<std::uint32_t> next_indices(update.indices.begin(), update.indices.end());
        gl_.delete_buffers(1, &data.vertices);
        data.vertices = next_vertices;
        data.indices = std::move(next_indices);
        apply_cluster_mesh_page_update(data.groups, data.clusters, update);
        data.feedback.assign(data.group_count, 0U);
        if (update.vertices.empty()) {
            data.bounds = data.base_bounds;
        } else {
            Bounds bounds = mesh_bounds(update.vertices);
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
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return unknown_cluster_mesh(mesh);
        }
        return it->second.feedback;
    }

    void destroy_cluster_mesh(ClusterMeshId mesh) override {
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return;
        }
        if (in_frame_) {
            pending_cluster_meshes_.push_back(it->second.vertices);
        } else {
            make_current();
            gl_.delete_buffers(1, &it->second.vertices);
        }
        cluster_meshes_.erase(it);
    }

    Result<void> draw_cluster_mesh(ClusterMeshId mesh, const Mat4& transform,
                                   const Material3D& given, const ClusterDrawView& view,
                                   std::uint32_t layers, ShadowCasting shadows,
                                   const std::optional<Mat4>& previous) override {
        if (!in_frame_) {
            return no_frame("draw_cluster_mesh");
        }
        if (!frame_.scene.has_value()) {
            return no_scene();
        }
        const Material3D material = without_virtual_ground(given);
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return unknown_cluster_mesh(mesh);
        }
        if (!std::ranges::all_of(transform, [](float value) { return std::isfinite(value); })) {
            return make_error(ErrorCode::InvalidArgument, "a mesh's transform is finite");
        }
        if (auto checked = check_material_3d(material, frame_.target,
                                             [&](TextureId id) { return textures_.contains(id); });
            !checked) {
            return checked;
        }
        if (auto checked = check_previous_transform(previous); !checked) {
            return checked;
        }
        if (auto checked = check_cluster_draw_view(view); !checked) {
            return checked;
        }
        if (material.shader != ShaderId::None && !spatial_programs_.contains(material.shader)) {
            return not_spatial_shader(material.shader);
        }
        if (frame_width_ == 0) {
            return {};
        }
        const GlClusterMesh& data = it->second;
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
        const double max_extent = cluster_draw_max_extent(data.max_extent, effective.camera);
        const auto capacity = static_cast<std::uint32_t>(data.indices.size());
        const bool want_cut = shadows == ShadowCasting::On && effective.enable_culling;
        const std::uint32_t vis_base = want_cut ? capacity : 0U;
        const ClusterCullUniforms uniforms =
            make_cluster_cull_uniforms(data.group_count, data.cluster_count, capacity, 0U, vis_base,
                                       0U, want_cut, max_extent, effective);
        const ClusterCullOutput culled =
            cull_clusters(data.groups, data.clusters, data.indices, uniforms);
        if (!frame_.scene->capture) {
            std::vector<std::uint32_t>& dst = it->second.feedback;
            if (cluster_feedback_seen_.try_emplace(mesh, true).second) {
                dst.assign(it->second.group_count, 0U);
            }
            const std::size_t n = std::min(dst.size(), culled.group_feedback.size());
            for (std::size_t g = 0; g < n; ++g) {
                dst[g] = merge_cluster_feedback(dst[g], culled.group_feedback[g]);
            }
        }

        const bool any_culled = culled.clusters_culled > 0U;
        const bool has_vis = culled.vis_args[0] > 0U;
        const bool has_cut = any_culled && shadows == ShadowCasting::On && culled.cut_args[0] > 0U;
        if (!has_vis && !has_cut) {
            stats_.clusters_drawn += culled.clusters_drawn;
            stats_.clusters_culled += culled.clusters_culled;
            return {};
        }
        make_current();
        if (auto ready = prepare_mesh_state(*frame_.scene, material); !ready) {
            return ready;
        }
        struct StagedClusterDraw {
            GlClusterBatch owned;
            MeshBatch batch;
            ShadowCasting draw_shadows = ShadowCasting::Off;
            std::uint32_t count = 0;
        };
        std::vector<StagedClusterDraw> staged;
        staged.reserve(2);
        const auto release_staged = [&] {
            for (const StagedClusterDraw& s : staged) {
                gl_.delete_vertex_arrays(1, &s.owned.vertex_array);
                gl_.delete_buffers(1, &s.owned.indices);
            }
            staged.clear();
        };
        const auto stage_draw = [&](std::uint32_t base, std::uint32_t count,
                                    ShadowCasting draw_shadows) -> Result<void> {
            GlClusterBatch owned;
            gl_.gen_vertex_arrays(1, &owned.vertex_array);
            gl_.gen_buffers(1, &owned.indices);
            gl_.bind_vertex_array(owned.vertex_array);
            gl_.bind_buffer(gl::kArrayBuffer, data.vertices);
            bind_mesh_attributes();
            gl_.bind_buffer(gl::kElementArrayBuffer, owned.indices);
            gl_.buffer_data(gl::kElementArrayBuffer,
                            static_cast<GLsizeiptr>(std::size_t{count} * sizeof(std::uint32_t)),
                            culled.out_indices.data() + base, gl::kStreamDraw);
            gl_.bind_vertex_array(0);
            if (auto checked = check_errors("preparing a cluster draw"); !checked) {
                gl_.delete_vertex_arrays(1, &owned.vertex_array);
                gl_.delete_buffers(1, &owned.indices);
                release_staged();
                return checked;
            }
            MeshBatch batch{.vertex_array = owned.vertex_array,
                            .bounds = data.bounds,
                            .range = {.first = 0, .count = count},
                            .units = {}};
            fill_mesh_batch(material, batch);
            staged.push_back(
                {.owned = owned, .batch = batch, .draw_shadows = draw_shadows, .count = count});
            return {};
        };
        if (has_vis) {
            if (auto pushed = stage_draw(
                    vis_base, culled.vis_args[0],
                    (any_culled && shadows == ShadowCasting::On) ? ShadowCasting::Off : shadows);
                !pushed) {
                return pushed;
            }
        }
        if (has_cut) {
            if (auto pushed = stage_draw(0U, culled.cut_args[0], ShadowCasting::ShadowsOnly);
                !pushed) {
                return pushed;
            }
        }
        for (const StagedClusterDraw& s : staged) {
            frame_cluster_batches_.push_back(s.owned);
            mesh_draws_.push_back({.mesh = MeshId::None,
                                   .transform = transform,
                                   .material = material,
                                   .layers = layers,
                                   .shadows = s.draw_shadows,
                                   .previous = previous.value_or(transform),
                                   .lod = 0});
            mesh_batches_.push_back(s.batch);
            ++stats_.draws;
            stats_.triangles += std::uint64_t{s.count / 3};
        }
        stats_.clusters_drawn += culled.clusters_drawn;
        stats_.clusters_culled += culled.clusters_culled;
        return {};
    }

    Result<void> draw_mesh(MeshId mesh, const Mat4& transform, const Material3D& given,
                           std::uint32_t layers, ShadowCasting shadows,
                           const std::optional<Mat4>& previous, std::uint32_t lod,
                           float lod_bias) override {
        if (!in_frame_) {
            return no_frame("draw_mesh");
        }
        const Material3D material = without_virtual_ground(given);
        const auto it = meshes_.find(mesh);
        if (auto checked = check_mesh_draw(frame_.scene.has_value(), it != meshes_.end(), mesh,
                                           transform, material, frame_.target,
                                           [&](TextureId id) { return textures_.contains(id); });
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
        if (material.shader != ShaderId::None && !spatial_programs_.contains(material.shader)) {
            return not_spatial_shader(material.shader);
        }
        if (frame_width_ == 0 || !frame_.scene) {
            return {};
        }
        make_current();
        if (auto program = mesh_program(); !program) {
            return program.error();
        }
        if (auto depth = depth_buffer(frame_width_, frame_height_); !depth) {
            return depth.error();
        }
        if (auto ready = prepare_shadows(*frame_.scene); !ready) {
            return ready;
        }
        if (alpha_hashed(material)) {
            if (auto program = hashed_mesh_program(); !program) {
                return program.error();
            }
            if (shadow_plan_ && !shadow_plan_->passes.empty() && hashed_shadow_program_ == 0) {
                auto program = link(at_w1_vertex(shaders::kShadowVertexGlsl),
                                    at_w1_fragment(shaders::kShadowFragmentGlsl), kShadowSamplers,
                                    "the alpha hash shadow shader");
                if (!program) {
                    return program.error();
                }
                hashed_shadow_program_ = program.value();
            }
        }
        if (auto ready = prepare_radiance(*frame_.scene); !ready) {
            return ready;
        }
        const LodView lod_view =
            make_lod_view(frame_.scene->camera, frame_.scene->projection,
                          static_cast<float>(frame_width_), frame_.scene->mesh_lod_threshold);
        const std::uint32_t picked =
            pick_mesh_lod(lod_view, transform, it->second.bounds.low, it->second.bounds.high,
                          it->second.lod_distances, lod_bias, lod,
                          static_cast<std::uint32_t>(it->second.ranges.size()));
        MeshBatch batch{.vertex_array = it->second.vertex_array,
                        .bounds = it->second.bounds,
                        .range = it->second.ranges[picked],
                        .units = {}};
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.units.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
        }
        if (material.shader != ShaderId::None) {
            batch.program = spatial_programs_.at(material.shader);
            if (const auto shadow = spatial_shadow_programs_.find(material.shader);
                shadow != spatial_shadow_programs_.end()) {
                batch.shadow_program = shadow->second;
            }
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
        stats_.triangles += std::uint64_t{batch.range.count / 3};
        return {};
    }

    Result<bool> begin_frame(const Frame& frame) override {
        if (in_frame_) {
            return frame_in_progress("begin_frame");
        }
        if (frame.scene && frame.scene->capture) {
            return make_error(ErrorCode::InvalidArgument,
                              "the OpenGL devices draw no reflection probes, so no captures");
        }
        if (frame.scene) {
            if (auto checked = check_scene(*frame.scene); !checked) {
                return checked.error();
            }
            if (auto checked = check_post(
                    frame.scene->post, frame.target,
                    [&](TextureId id) { return textures_.contains(id); },
                    [&](TextureId id) {
                        const TextureDesc& desc = textures_.at(id).desc;
                        return std::pair{desc.width, desc.height};
                    });
                !checked) {
                return checked.error();
            }
            if (auto checked =
                    check_sky(*frame.scene, [&](TextureId id) { return textures_.contains(id); });
                !checked) {
                return checked.error();
            }
            if (auto checked = check_effects(
                    *frame.scene,
                    [&](ShaderId id) -> std::uint8_t {
                        const auto found = compositor_shaders_.find(id);
                        return found != compositor_shaders_.end() ? found->second.outputs
                                                                  : std::uint8_t{0};
                    },
                    [&](TextureId id) { return textures_.contains(id); },
                    [&](ShaderId id) { return spatial_programs_.contains(id); }, frame.target);
                !checked) {
                return checked.error();
            }
        }
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        if (frame.target == TextureId::None) {
            if (!presents_) {
                return make_error(ErrorCode::InvalidArgument,
                                  "this device has no window; draw to a render-target texture");
            }
            int w = 0;
            int h = 0;
            SDL_GetWindowSizeInPixels(window_, &w, &h);
            if ((SDL_GetWindowFlags(window_) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) == 0 &&
                w > 0 && h > 0) {
                width = static_cast<std::uint32_t>(w);
                height = static_cast<std::uint32_t>(h);
            }
        } else {
            const auto it = textures_.find(frame.target);
            if (it == textures_.end()) {
                return unknown_texture(frame.target);
            }
            if (!it->second.desc.render_target) {
                return not_a_render_target(frame.target);
            }
            width = it->second.desc.width;
            height = it->second.desc.height;
        }
        if (auto checked = check_lighting(
                frame.lighting, frame.target, [&](TextureId id) { return textures_.contains(id); },
                [&](TextureId id) {
                    const TextureDesc& desc = textures_.at(id).desc;
                    return std::pair{desc.width, desc.height};
                });
            !checked) {
            return checked.error();
        }
        GLuint framebuffer = 0;
        if (width != 0) {
            make_current();
            auto made = frame.target == TextureId::None ? present_framebuffer(width, height)
                                                        : attach(textures_.at(frame.target));
            if (!made) {
                return made.error();
            }
            framebuffer = made.value();
            const bool needs_post = frame.scene && post_processes(frame.scene->post);
            const bool uses_fx = frame.scene && detail::uses_effects(*frame.scene);
            if (needs_post || uses_fx) {
                if (auto prepared = prepare_post(width, height, needs_post); !prepared) {
                    return prepared.error();
                }
            }
            if (uses_fx) {
                if (auto prepared = prepare_effects(*frame.scene, frame.target, width, height);
                    !prepared) {
                    return prepared.error();
                }
            }
            if (frame.scene && sky_draws(*frame.scene)) {
                if (auto prepared = prepare_sky(); !prepared) {
                    return prepared.error();
                }
            }
        }
        in_frame_ = true;
        cluster_feedback_seen_.clear();
        frame_ = frame;
        frame_lut_ = {};
        if (frame.scene && !frame.scene->capture && frame.scene->post.adjustments &&
            frame.scene->post.color_correction != TextureId::None) {
            frame_lut_ = textures_.at(frame.scene->post.color_correction);
        }
        if (frame_.scene) {
            frame_.scene->method = RenderMethod::Compatibility;
        }
        frame_framebuffer_ = framebuffer;
        frame_width_ = width;
        frame_height_ = height;
        vertices_.clear();
        batches_.clear();
        mesh_draws_.clear();
        mesh_batches_.clear();
        shadow_plan_.reset();
        radiance_prepared_ = false;
        radiance_draws_ = false;
        return width != 0;
    }

    Result<void> draw(TextureId texture, std::span<const Vertex2D> vertices,
                      const Material& material) override {
        if (!in_frame_) {
            return no_frame("draw");
        }
        if (texture != TextureId::None) {
            if (!textures_.contains(texture)) {
                return unknown_texture(texture);
            }
            if (texture == frame_.target) {
                return target_in_use(texture);
            }
        }
        if (auto checked = check_material(
                material, frame_.target, [&](TextureId id) { return textures_.contains(id); },
                [&](ShaderId id) { return game_programs_.contains(id); });
            !checked) {
            return checked;
        }
        if (auto checked = check_vertices(vertices, vertices_.size()); !checked) {
            return checked;
        }
        if (auto checked = check_lighting_textures(
                frame_.lighting, [&](TextureId id) { return textures_.contains(id); });
            !checked) {
            return checked;
        }
        if (vertices.empty() || frame_width_ == 0) {
            return {};
        }
        if (material.scissor) {
            const auto clamped = clamp_scissor(*material.scissor, frame_width_, frame_height_);
            if (clamped[2] <= 0 || clamped[3] <= 0) {
                return {};
            }
        }
        const auto first = static_cast<GLint>(vertices_.size());
        const auto count = static_cast<GLsizei>(vertices.size());
        if (batches_.empty() || break_batch_ || batches_.back().texture != texture ||
            batches_.back().material != material) {
            break_batch_ = false;
            const ShaderKind kind =
                material.shader != ShaderId::None || uses_material_shader(material)
                    ? ShaderKind::Material
                    : ShaderKind::Sprite;
            make_current();
            auto program = material.shader != ShaderId::None
                               ? Result<GLuint>(game_programs_.at(material.shader))
                               : program_for(kind);
            if (!program) {
                return program.error();
            }
            Batch batch{.texture = texture,
                        .material = material,
                        .kind = kind,
                        .program = program.value(),
                        .units = {},
                        .texel = {1.0F, 1.0F, 0.0F, 0.0F},
                        .first = first,
                        .count = 0};
            batch.units.at(0) = binding(texture, false);
            for (std::size_t slot = 1; slot < kMaterialTextureSlots; ++slot) {
                const MaterialTexture& bound = material.textures.at(slot - 1);
                batch.units.at(slot) = binding(bound.texture, bound.repeat);
            }
            batch.units.at(kMaterialTextureSlots) = binding(material.shading.normal_map, false);
            batch.units.at(kMaterialTextureSlots + 1) =
                binding(material.shading.specular_map, false);
            batch.units.at(kMaterialTextureSlots + 2) = binding(frame_.lighting.atlas, false);
            batch.units.at(kMaterialTextureSlots + 3) = binding(frame_.lighting.shadow_map, false);
            if (texture != TextureId::None) {
                const TextureDesc& desc = textures_.at(texture).desc;
                batch.texel = {1.0F / static_cast<float>(desc.width),
                               1.0F / static_cast<float>(desc.height), 0.0F, 0.0F};
            }
            batches_.push_back(std::move(batch));
            ++stats_.draws;
        }
        batches_.back().count += count;
        vertices_.insert(vertices_.end(), vertices.begin(), vertices.end());
        stats_.triangles += static_cast<std::uint64_t>(count / 3);
        return {};
    }

    Result<void> end_frame() override {
        if (!in_frame_) {
            return no_frame("end_frame");
        }
        in_frame_ = false;
        if (frame_width_ == 0) {
            finish_frame();
            return {};
        }
        make_current();
        if (radiance_draws_ && frame_.scene) {
            draw_radiance(*frame_.scene);
        }
        const bool post = frame_.scene && post_processes(frame_.scene->post);
        const bool fx = frame_.scene && detail::uses_effects(*frame_.scene);
        if (fx) {
            const Scene3D& scene = *frame_.scene;
            scene_framebuffer_ = post_targets_.world.framebuffer;
            gl_.bind_framebuffer(gl::kFramebuffer, scene_framebuffer_);
            gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, 0,
                                       0);
            gl_.viewport(0, 0, static_cast<GLsizei>(frame_width_),
                         static_cast<GLsizei>(frame_height_));
            gl_.clear_color(frame_.clear.r, frame_.clear.g, frame_.clear.b, frame_.clear.a);
            gl_.clear(gl::kColorBufferBit);
            if (auto depth = depth_buffer(frame_width_, frame_height_); !depth) {
                finish_frame();
                return depth.error();
            }
            constexpr GLfloat kFar = 0.0F;
            gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D,
                                       depth_, 0);
            gl_.clear_bufferfv(gl::kDepth, 0, &kFar);
            gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, 0,
                                       0);

            const ShadowPlan* shadow_plan = shadow_plan_ ? &*shadow_plan_ : nullptr;
            std::optional<PreparedMeshes> prepared;
            if (shadow_plan != nullptr && !mesh_draws_.empty()) {
                prepared = prepare_meshes(scene, *shadow_plan);
                upload_mesh_uniforms(*prepared);
                if (!shadow_plan->passes.empty()) {
                    draw_shadows(*shadow_plan, prepared->pass_uniforms, prepared->placed,
                                 prepared->shadow_games, prepared->shadow_passes,
                                 mesh_uniform_buffer_);
                    gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment,
                                               gl::kTexture2D, 0, 0);
                }
            }
            const PreparedMeshes* prepared_ptr = prepared ? &*prepared : nullptr;
            if (auto ran = run_effects_at(scene, EffectCallback::PreOpaque, post_targets_.world,
                                          true, prepared_ptr);
                !ran) {
                finish_frame();
                return ran.error();
            }
            if (prepared_ptr != nullptr && shadow_plan != nullptr) {
                draw_mesh_phase(scene, *shadow_plan, *prepared_ptr, false);
            }
            if (auto ran = run_effects_at(scene, EffectCallback::PostOpaque, post_targets_.world,
                                          true, prepared_ptr);
                !ran) {
                finish_frame();
                return ran.error();
            }
            if (sky_draws(scene)) {
                draw_sky_deferred(scene);
            }
            if (auto ran = run_effects_at(scene, EffectCallback::PostSky, post_targets_.world, true,
                                          prepared_ptr);
                !ran) {
                finish_frame();
                return ran.error();
            }
            if (auto ran = run_effects_at(scene, EffectCallback::PreTransparent,
                                          post_targets_.world, true, prepared_ptr);
                !ran) {
                finish_frame();
                return ran.error();
            }
            if (prepared_ptr != nullptr && shadow_plan != nullptr) {
                draw_mesh_phase(scene, *shadow_plan, *prepared_ptr, true);
            }
            if (auto ran = run_effects_at(scene, EffectCallback::PostTransparent,
                                          post_targets_.world, true, prepared_ptr);
                !ran) {
                finish_frame();
                return ran.error();
            }
            if (auto ran = run_effects_at(scene, EffectCallback::PostUpscale, post_targets_.world,
                                          false, nullptr);
                !ran) {
                finish_frame();
                return ran.error();
            }
            if (post) {
                draw_post(scene.post);
            } else {
                const auto w = static_cast<GLint>(frame_width_);
                const auto h = static_cast<GLint>(frame_height_);
                gl_.bind_framebuffer(gl::kReadFramebuffer, post_targets_.world.framebuffer);
                gl_.bind_framebuffer(gl::kDrawFramebuffer, frame_framebuffer_);
                gl_.blit_framebuffer(0, 0, w, h, 0, 0, w, h, gl::kColorBufferBit, gl::kNearest);
            }
            Texture& frame_tex =
                frame_.target == TextureId::None ? present_ : textures_.at(frame_.target);
            if (auto ran =
                    run_effects_at(scene, EffectCallback::PostTonemap, frame_tex, false, nullptr);
                !ran) {
                finish_frame();
                return ran.error();
            }
            gl_.bind_framebuffer(gl::kFramebuffer, frame_framebuffer_);
            gl_.viewport(0, 0, static_cast<GLsizei>(frame_width_),
                         static_cast<GLsizei>(frame_height_));
        } else {
            forget_compositor_history(frame_.target);
            scene_framebuffer_ = post ? post_targets_.world.framebuffer : frame_framebuffer_;
            gl_.bind_framebuffer(gl::kFramebuffer, scene_framebuffer_);
            gl_.viewport(0, 0, static_cast<GLsizei>(frame_width_),
                         static_cast<GLsizei>(frame_height_));
            gl_.clear_color(frame_.clear.r, frame_.clear.g, frame_.clear.b, frame_.clear.a);
            gl_.clear(gl::kColorBufferBit);
            if (frame_.scene && sky_draws(*frame_.scene)) {
                draw_sky(*frame_.scene);
            }
            if (frame_.scene && shadow_plan_ && !mesh_draws_.empty()) {
                draw_meshes(*frame_.scene, *shadow_plan_);
            }
            if (post) {
                draw_post(frame_.scene->post);
            }
        }
        if (!batches_.empty()) {
            gl_.bind_framebuffer(gl::kFramebuffer, frame_framebuffer_);
            gl_.viewport(0, 0, static_cast<GLsizei>(frame_width_),
                         static_cast<GLsizei>(frame_height_));
            draw_batches();
        }
        if (frame_.target == TextureId::None) {
            const auto w = static_cast<GLint>(frame_width_);
            const auto h = static_cast<GLint>(frame_height_);
            gl_.bind_framebuffer(gl::kReadFramebuffer, frame_framebuffer_);
            gl_.bind_framebuffer(gl::kDrawFramebuffer, 0);
            gl_.blit_framebuffer(0, 0, w, h, 0, h, w, 0, gl::kColorBufferBit, gl::kNearest);
            gl_.bind_framebuffer(gl::kFramebuffer, 0);
            presenting(false);
            const bool swapped = SDL_GL_SwapWindow(window_);
            presenting(true);
            if (!swapped) {
                finish_frame();
                return sdl_error("showing the frame failed");
            }
        }
        ++stats_.frames;
        finish_frame();
        return check_errors("drawing a frame");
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
        make_current();
        auto framebuffer = attach(it->second);
        if (!framebuffer) {
            return framebuffer.error();
        }
        Image image{.width = desc.width, .height = desc.height, .pixels = {}};
        image.pixels.resize(std::size_t{desc.width} * desc.height * 4);
        gl_.bind_framebuffer(gl::kFramebuffer, framebuffer.value());
        gl_.read_pixels(0, 0, static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height),
                        gl::kRgba, gl::kUnsignedByte, image.pixels.data());
        gl_.bind_framebuffer(gl::kFramebuffer, 0);
        if (auto checked = check_errors("reading a texture"); !checked) {
            return checked.error();
        }
        return image;
    }

    [[nodiscard]] NativeDevice native_device() const override {
        make_current();
        NativeDevice native{.backend = backend(), .device = context_};
        if (SDL_EGL_GetCurrentDisplay() != nullptr) {
            native.gl = NativeDevice::GlSystem::Egl;
            native.instance = SDL_EGL_GetCurrentDisplay();
            native.physical_device = SDL_EGL_GetCurrentConfig();
            native.get_proc_address = reinterpret_cast<void (*(*)(const char*))()>(
                SDL_EGL_GetProcAddress("eglGetProcAddress"));
            return native;
        }
        const SDL_PropertiesID properties = SDL_GetWindowProperties(window_);
#if defined(_WIN32)
        native.gl = NativeDevice::GlSystem::Wgl;
        native.instance =
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HDC_POINTER, nullptr);
#else
        void* const display =
            SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        if (display != nullptr) {
            glx_config(native, display,
                       static_cast<std::uint64_t>(SDL_GetNumberProperty(
                           properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0)));
        }
#endif
        return native;
    }

    Result<void> copy_to_native(TextureId source, const NativeTexture& target) override {
        if (in_frame_) {
            return frame_in_progress("copy_to_native");
        }
        const auto it = textures_.find(source);
        if (it == textures_.end()) {
            return unknown_texture(source);
        }
        if (!it->second.desc.render_target) {
            return not_a_render_target(source);
        }
        make_current();
        auto from = attach(it->second);
        if (!from) {
            return from.error();
        }
        GLuint to = 0;
        gl_.gen_framebuffers(1, &to);
        gl_.bind_framebuffer(gl::kDrawFramebuffer, to);
        gl_.framebuffer_texture_2d(
            gl::kDrawFramebuffer, gl::kColorAttachment0, gl::kTexture2D,
            static_cast<GLuint>(reinterpret_cast<std::uintptr_t>(target.image)), 0);
        const GLenum status = gl_.check_framebuffer_status(gl::kDrawFramebuffer);
        if (status == gl::kFramebufferComplete) {
            const auto w = static_cast<GLint>(std::min(target.width, it->second.desc.width));
            const auto h = static_cast<GLint>(std::min(target.height, it->second.desc.height));
            gl_.bind_framebuffer(gl::kReadFramebuffer, from.value());
            gl_.blit_framebuffer(0, 0, w, h, 0, h, w, 0, gl::kColorBufferBit, gl::kNearest);
        }
        gl_.bind_framebuffer(gl::kFramebuffer, 0);
        gl_.delete_framebuffers(1, &to);
        gl_.flush();
        if (status != gl::kFramebufferComplete) {
            return make_error(ErrorCode::PlatformFailure,
                              "OpenGL can't draw into the native texture: framebuffer status " +
                                  hex(status));
        }
        return check_errors("copying into a native texture");
    }

    VsyncMode set_vsync(VsyncMode mode) override {
        if (!presents_) {
            vsync_ = mode;
            return vsync_;
        }
        make_current();
        if (mode == VsyncMode::Disabled && SDL_GL_SetSwapInterval(0)) {
            vsync_ = VsyncMode::Disabled;
        } else if (mode == VsyncMode::Adaptive && SDL_GL_SetSwapInterval(-1)) {
            vsync_ = VsyncMode::Adaptive;
        } else if (SDL_GL_SetSwapInterval(1)) {
            vsync_ = VsyncMode::Enabled;
        } else {
            log::warn("changing V-Sync failed", {{"error", SDL_GetError()}});
        }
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
        stats.persistent_instances = persistent_slots_.live();
        return stats;
    }

private:
    struct Texture {
        GLuint gl = 0;
        GLuint framebuffer = 0;
        TextureDesc desc;
        TextureFormat stored = TextureFormat::Rgba8;
    };

    static GLenum texel_type(TextureFormat format) {
        if (format == TextureFormat::Rgba16F) {
            return gl::kHalfFloat;
        }
        if (format == TextureFormat::R16) {
            return gl::kUnsignedShort;
        }
        return gl::kUnsignedByte;
    }

    static GLenum pixel_format(TextureFormat format) {
        return (format == TextureFormat::R8 || format == TextureFormat::R16) ? gl::kRed : gl::kRgba;
    }

    static GLenum gl_format(TextureFormat format, bool srgb = false) {
        if (format == TextureFormat::Bc7) {
            return srgb ? gl::kCompressedSrgbAlphaBptcUnorm : gl::kCompressedRgbaBptcUnorm;
        }
        return srgb ? gl::kCompressedSrgb8Alpha8Astc4x4 : gl::kCompressedRgbaAstc4x4;
    }

    [[nodiscard]] bool texture_is_srgb(TextureId id) const {
        if (id == TextureId::None) {
            return false;
        }
        const auto it = textures_.find(id);
        return it != textures_.end() && it->second.desc.srgb;
    }

    void find_compressed_formats() {
        GLint count = 0;
        gl_.get_integerv(gl::kNumExtensions, &count);
        for (GLint i = 0; i < count; ++i) {
            const auto* name = reinterpret_cast<const char*>(
                gl_.get_stringi(gl::kExtensions, static_cast<GLuint>(i)));
            if (name == nullptr) {
                continue;
            }
            std::string_view extension(name);
            if (extension.starts_with("GL_")) {
                extension.remove_prefix(3);
            }
            if (extension == "EXT_texture_compression_bptc" ||
                extension == "ARB_texture_compression_bptc") {
                sampled_.at(static_cast<std::size_t>(TextureFormat::Bc7)) = true;
            }
            if (extension == "KHR_texture_compression_astc_ldr" ||
                extension == "WEBGL_compressed_texture_astc") {
                sampled_.at(static_cast<std::size_t>(TextureFormat::Astc4x4)) = true;
            }
            if (extension == "EXT_texture_filter_anisotropic" ||
                extension == "ARB_texture_filter_anisotropic") {
                GLfloat limit = 1.0F;
                gl_.get_floatv(gl::kMaxTextureMaxAnisotropyExt, &limit);
                max_anisotropy_ = limit >= 1.0F ? std::min(limit, 16.0F) : 1.0F;
            }
        }
        (void)gl_.get_error();
    }

    struct Unit {
        GLuint texture = 0;
        GLuint sampler = 0;
    };

    struct Batch {
        TextureId texture = TextureId::None;
        Material material;
        ShaderKind kind = ShaderKind::Sprite;
        GLuint program = 0;
        std::array<Unit, kMaterialSamplers> units{};
        std::array<float, 4> texel{};
        GLint first = 0;
        GLsizei count = 0;
    };

    void bind_mesh_attributes() const {
        constexpr auto kStride = static_cast<GLsizei>(sizeof(Vertex3D));
        gl_.vertex_attrib_pointer(0, 3, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, position)));
        gl_.vertex_attrib_pointer(1, 3, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, normal)));
        gl_.vertex_attrib_pointer(2, 4, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, tangent)));
        gl_.vertex_attrib_pointer(3, 2, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, uv)));
        gl_.vertex_attrib_pointer(4, 4, gl::kUnsignedByte, gl::kTrue, kStride,
                                  offset(offsetof(Vertex3D, rgba)));
        gl_.vertex_attrib_pointer(5, 2, gl::kFloat, gl::kFalse, kStride,
                                  offset(offsetof(Vertex3D, uv2)));
        for (GLuint location = 0; location < 6; ++location) {
            gl_.enable_vertex_attrib_array(location);
        }
    }

    Result<void> prepare_mesh_state(const Scene3D& scene, const Material3D& material) {
        if (auto program = mesh_program(); !program) {
            return program.error();
        }
        if (auto depth = depth_buffer(frame_width_, frame_height_); !depth) {
            return depth.error();
        }
        if (auto ready = prepare_shadows(scene); !ready) {
            return ready;
        }
        if (alpha_hashed(material)) {
            if (auto program = hashed_mesh_program(); !program) {
                return program.error();
            }
            if (shadow_plan_ && !shadow_plan_->passes.empty() && hashed_shadow_program_ == 0) {
                auto program = link(at_w1_vertex(shaders::kShadowVertexGlsl),
                                    at_w1_fragment(shaders::kShadowFragmentGlsl), kShadowSamplers,
                                    "the alpha hash shadow shader");
                if (!program) {
                    return program.error();
                }
                hashed_shadow_program_ = program.value();
            }
        }
        return prepare_radiance(scene);
    }

    struct GlMesh {
        GLuint vertex_array = 0;
        GLuint vertices = 0;
        GLuint indices = 0;
        std::size_t vertex_count = 0;
        Bounds bounds;
        std::vector<IndexRange> ranges{};   // NOLINT(readability-redundant-member-init)
        std::vector<float> lod_distances{}; // NOLINT(readability-redundant-member-init)
        std::size_t index_capacity = 0;
    };

    struct GlClusterMesh {
        GLuint vertices = 0;
        std::vector<std::uint32_t> indices;
        std::vector<std::uint32_t> groups;
        std::vector<std::uint32_t> clusters;
        std::vector<std::uint32_t> feedback;
        std::uint32_t group_count = 0;
        std::uint32_t cluster_count = 0;
        Bounds bounds;
        Bounds base_bounds;
        bool has_base_bounds = false;
        double max_extent = 0.0;
    };

    struct GlClusterBatch {
        GLuint vertex_array = 0;
        GLuint indices = 0;
    };

    struct GlShadowAtlas {
        GLuint texture = 0;
        std::uint32_t size = 0;
    };

    struct MeshBatch {
        GLuint vertex_array = 0;
        Bounds bounds;
        IndexRange range;
        std::array<Unit, kMeshTextures> units{};
        GLuint program = 0;
        GLuint shadow_program = 0;
    };

    void fill_mesh_batch(const Material3D& material, MeshBatch& batch) {
        const std::array<MaterialTexture, kMeshTextures> slots = mesh_texture_slots(material);
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            batch.units.at(slot) = binding(slots.at(slot).texture, slots.at(slot).repeat);
        }
        if (material.shader != ShaderId::None) {
            batch.program = spatial_programs_.at(material.shader);
            if (const auto shadow = spatial_shadow_programs_.find(material.shader);
                shadow != spatial_shadow_programs_.end()) {
                batch.shadow_program = shadow->second;
            }
        }
    }

    void draw_triangles(const MeshBatch& batch) const {
        gl_.draw_elements(gl::kTriangles, static_cast<GLsizei>(batch.range.count), gl::kUnsignedInt,
                          offset(std::size_t{batch.range.first} * sizeof(std::uint32_t)));
    }

    void draw_triangles_instanced(const MeshBatch& batch, std::size_t instance_count) const {
        gl_.draw_elements_instanced(gl::kTriangles, static_cast<GLsizei>(batch.range.count),
                                    gl::kUnsignedInt,
                                    offset(std::size_t{batch.range.first} * sizeof(std::uint32_t)),
                                    static_cast<GLsizei>(instance_count));
    }

    [[nodiscard]] bool instancing_allowed() const {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (gl_instancing_disabled_for_test()) {
            return false;
        }
#endif
        return max_uniform_block_size_ >= static_cast<GLint>(kGlInstanceBlockBytes);
    }

    template <class Units>
    static std::array<GlTextureUnit, kMeshTextures> gl_texture_units(const Units& units) {
        std::array<GlTextureUnit, kMeshTextures> out{};
        for (std::size_t slot = 0; slot < kMeshTextures; ++slot) {
            out.at(slot) = {.texture = units.at(slot).texture, .sampler = units.at(slot).sampler};
        }
        return out;
    }

    static GlCameraDrawKey make_camera_draw_key(const MeshDraw& draw, const MeshBatch& batch,
                                                const MeshSurfaceUniforms& surface) {
        return {.vertex_array = batch.vertex_array,
                .index_first = batch.range.first,
                .index_count = batch.range.count,
                .cull = draw.material.cull,
                .blend = draw.material.blend,
                .blended = draw.material.transparency == Transparency::Alpha,
                .alpha_hashed = alpha_hashed(draw.material),
                .custom_shader = draw.material.shader != ShaderId::None,
                .units = gl_texture_units(batch.units),
                .surface = &surface};
    }

    static std::vector<GlInstanceRun>
    plan_camera_runs(std::span<const MeshDraw> draws, std::span<const MeshBatch> batches,
                     std::span<const MeshSurfaceUniforms> surfaces,
                     std::span<const std::size_t> order) {
        return plan_gl_instance_runs(
            order.size(),
            [&](std::size_t at) {
                const std::size_t idx = order[at];
                return gl_camera_eligible(
                    make_camera_draw_key(draws[idx], batches[idx], surfaces[idx]));
            },
            [&](std::size_t a, std::size_t b) {
                const std::size_t ia = order[a];
                const std::size_t ib = order[b];
                return gl_camera_compatible(
                    make_camera_draw_key(draws[ia], batches[ia], surfaces[ia]),
                    make_camera_draw_key(draws[ib], batches[ib], surfaces[ib]));
            });
    }

    static const void* offset(std::size_t bytes) {
        return reinterpret_cast<const void*>(bytes); // NOLINT(performance-no-int-to-ptr)
    }

    Result<void> start_context(GlApi api) {
        request_gl_context(api);
        context_ = SDL_GL_CreateContext(window_);
        if (context_ == nullptr) {
            return sdl_error(std::string(api_name(api)) + " didn't start");
        }
        auto loaded = load_gl();
        const auto* version =
            loaded ? reinterpret_cast<const char*>(loaded.value().get_string(gl::kVersion))
                   : nullptr;
        if (!loaded || version == nullptr || !version_matches(api, version)) {
            const std::string why = !loaded ? loaded.error().message
                                            : std::string("the context is ") +
                                                  (version != nullptr ? version : "unknown");
            SDL_GL_DestroyContext(context_);
            context_ = nullptr;
            return make_error(ErrorCode::PlatformFailure,
                              std::string(api_name(api)) + " didn't start: " + why);
        }
        gl_ = loaded.value();
        api_ = api;
        version_ = version;
        return {};
    }

#if !defined(_WIN32)
    void glx_config(NativeDevice& native, void* display, std::uint64_t window) const {
        using QueryContext = int (*)(void*, void*, int, int*);
        using ChooseConfig = void** (*)(void*, int, const int*, int*);
        using ConfigAttrib = int (*)(void*, void*, int, int*);
        const auto query = reinterpret_cast<QueryContext>(SDL_GL_GetProcAddress("glXQueryContext"));
        const auto choose =
            reinterpret_cast<ChooseConfig>(SDL_GL_GetProcAddress("glXChooseFBConfig"));
        const auto attribute =
            reinterpret_cast<ConfigAttrib>(SDL_GL_GetProcAddress("glXGetFBConfigAttrib"));
        if (query == nullptr || choose == nullptr || attribute == nullptr) {
            return;
        }
        constexpr int kScreen = 0x800C;
        constexpr int kConfigId = 0x8013;
        constexpr int kVisualId = 0x800B;
        int screen = 0;
        int id = 0;
        query(display, context_, kScreen, &screen);
        query(display, context_, kConfigId, &id);
        const std::array<int, 3> wanted{kConfigId, id, 0};
        int count = 0;
        void** configs = choose(display, screen, wanted.data(), &count);
        if (configs == nullptr || count == 0) {
            return;
        }
        native.gl = NativeDevice::GlSystem::Glx;
        native.instance = display;
        native.physical_device = configs[0];
        native.drawable = window;
        int visual = 0;
        attribute(display, configs[0], kVisualId, &visual);
        native.visual = static_cast<std::uint32_t>(visual);
        if (SDL_SharedObject* x11 = SDL_LoadObject("libX11.so.6"); x11 != nullptr) {
            if (const auto free =
                    reinterpret_cast<int (*)(void*)>(SDL_LoadFunction(x11, "XFree"))) {
                free(reinterpret_cast<void*>(configs));
            }
            SDL_UnloadObject(x11);
        }
    }
#endif

    void make_current() const {
        if (SDL_GL_GetCurrentContext() != context_) {
            SDL_GL_MakeCurrent(window_, context_);
        }
    }

    Result<void> check_errors(std::string_view what) const {
        std::string codes;
        for (GLenum code = gl_.get_error(); code != gl::kNoError; code = gl_.get_error()) {
            codes += (codes.empty() ? "" : ", ") + hex(code);
        }
        if (codes.empty()) {
            return {};
        }
        return make_error(ErrorCode::PlatformFailure,
                          std::string(what) + " failed with OpenGL error " + codes);
    }

    void configure_sampler(GLuint sampler, const SamplerKey& key) const {
        GLenum min_filter = key.filter == Filter::Linear ? gl::kLinear : gl::kNearest;
        if (key.mipmaps) {
            min_filter =
                key.filter == Filter::Linear ? gl::kLinearMipmapLinear : gl::kNearestMipmapNearest;
        }
        const auto mag_filter =
            static_cast<GLint>(key.filter == Filter::Linear ? gl::kLinear : gl::kNearest);
        const auto wrap = static_cast<GLint>(key.repeat ? gl::kRepeat : gl::kClampToEdge);
        gl_.sampler_parameteri(sampler, gl::kTextureMinFilter, static_cast<GLint>(min_filter));
        gl_.sampler_parameteri(sampler, gl::kTextureMagFilter, mag_filter);
        gl_.sampler_parameteri(sampler, gl::kTextureWrapS, wrap);
        gl_.sampler_parameteri(sampler, gl::kTextureWrapT, wrap);
        if (key.max_anisotropy > 1 && max_anisotropy_ > 1.0F && gl_.sampler_parameterf != nullptr) {
            gl_.sampler_parameterf(
                sampler, gl::kTextureMaxAnisotropyExt,
                std::min(static_cast<float>(key.max_anisotropy), max_anisotropy_));
        }
    }

    GLuint sampler_for(SamplerKey key) const {
        const SamplerKey normalized = normalize_sampler_key(key);
        if (const auto it = samplers_.find(normalized); it != samplers_.end()) {
            return it->second;
        }
        GLuint sampler = 0;
        gl_.gen_samplers(1, &sampler);
        if (sampler == 0) {
            return samplers_.at({.filter = normalized.filter, .repeat = normalized.repeat});
        }
        configure_sampler(sampler, normalized);
        samplers_.emplace(normalized, sampler);
        return sampler;
    }

    Unit binding(TextureId texture, bool repeat) const {
        if (texture == TextureId::None) {
            return {.texture = white_,
                    .sampler = sampler_for({.filter = Filter::Linear, .repeat = repeat})};
        }
        const Texture& found = textures_.at(texture);
        return {.texture = found.gl,
                .sampler = sampler_for({.filter = found.desc.filter,
                                        .mipmaps = effective_mip_levels(found.desc) > 1,
                                        .repeat = repeat,
                                        .max_anisotropy = found.desc.max_anisotropy})};
    }

    static Result<std::vector<std::uint8_t>> decode_chain(const TextureDesc& desc,
                                                          TextureFormat target,
                                                          std::span<const std::uint8_t> texels) {
        TextureDesc decoded_desc = desc;
        decoded_desc.format = target;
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
        return decoded;
    }

    Result<GLuint> create_gl_texture(const TextureDesc& desc,
                                     std::span<const std::uint8_t> texels) {
        const auto limit = static_cast<std::uint32_t>(std::max(max_texture_size_, 1));
        if (desc.width > limit || desc.height > limit) {
            return make_error(ErrorCode::InvalidArgument,
                              "this GPU's textures are at most " + std::to_string(limit) +
                                  " pixels wide and high, not " + std::to_string(desc.width) + "x" +
                                  std::to_string(desc.height));
        }
        std::vector<std::uint8_t> zeros;
        if (texels.empty()) {
            zeros.resize(static_cast<std::size_t>(texture_bytes(desc)));
            texels = zeros;
        }
        const std::uint32_t levels = effective_mip_levels(desc);
        GLuint texture = 0;
        gl_.gen_textures(1, &texture);
        const TextureBindingGuard binding(gl_);
        gl_.bind_texture(gl::kTexture2D, texture);
        const auto filter =
            static_cast<GLint>(desc.filter == Filter::Linear ? gl::kLinear : gl::kNearest);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMinFilter, filter);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMagFilter, filter);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapS, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapT, static_cast<GLint>(gl::kClampToEdge));
        if (levels > 1) {
            gl_.tex_parameteri(gl::kTexture2D, gl::kTextureBaseLevel, 0);
            gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMaxLevel,
                               static_cast<GLint>(levels - 1));
        }
        GLenum internal = desc.srgb ? gl::kSrgb8Alpha8 : gl::kRgba8;
        if (desc.format == TextureFormat::Rgba16F) {
            internal = gl::kRgba16F;
        } else if (desc.format == TextureFormat::R8) {
            internal = gl::kR8;
        } else if (desc.format == TextureFormat::R16) {
            internal = gl::kR16;
        }
        const UnpackGuard unpack(gl_, true);
        std::size_t offset = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto [w, h] = mip_size(desc.width, desc.height, level);
            const std::size_t level_bytes = texture_mip_bytes(desc.format, w, h);
            const auto width = static_cast<GLsizei>(w);
            const auto height = static_cast<GLsizei>(h);
            if (is_compressed(desc.format)) {
                gl_.compressed_tex_image_2d(
                    gl::kTexture2D, static_cast<GLint>(level), gl_format(desc.format, desc.srgb),
                    width, height, 0, static_cast<GLsizei>(level_bytes), texels.data() + offset);
            } else {
                gl_.tex_image_2d(gl::kTexture2D, static_cast<GLint>(level),
                                 static_cast<GLint>(internal), width, height, 0,
                                 pixel_format(desc.format), texel_type(desc.format),
                                 texels.data() + offset);
            }
            offset += level_bytes;
        }
        if (auto checked = check_errors("creating a " + std::to_string(desc.width) + "x" +
                                        std::to_string(desc.height) + " texture");
            !checked) {
            gl_.delete_textures(1, &texture);
            return checked.error();
        }
        return texture;
    }

    void delete_texture(const Texture& texture) const {
        if (texture.framebuffer != 0) {
            gl_.delete_framebuffers(1, &texture.framebuffer);
        }
        if (texture.gl != 0) {
            gl_.delete_textures(1, &texture.gl);
        }
    }

    Result<GLuint> attach(Texture& texture) const {
        if (texture.framebuffer != 0) {
            return texture.framebuffer;
        }
        gl_.gen_framebuffers(1, &texture.framebuffer);
        gl_.bind_framebuffer(gl::kFramebuffer, texture.framebuffer);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D,
                                   texture.gl, 0);
        const GLenum status = gl_.check_framebuffer_status(gl::kFramebuffer);
        gl_.bind_framebuffer(gl::kFramebuffer, 0);
        if (status != gl::kFramebufferComplete) {
            gl_.delete_framebuffers(1, &texture.framebuffer);
            texture.framebuffer = 0;
            return make_error(ErrorCode::PlatformFailure,
                              "OpenGL can't draw into the texture: framebuffer status " +
                                  hex(status));
        }
        return texture.framebuffer;
    }

    Result<GLuint> present_framebuffer(std::uint32_t width, std::uint32_t height) {
        if (present_.desc.width != width || present_.desc.height != height) {
            delete_texture(present_);
            present_ = {};
            const TextureDesc desc{
                .width = width, .height = height, .filter = Filter::Nearest, .render_target = true};
            auto texture = create_gl_texture(desc, {});
            if (!texture) {
                return texture.error();
            }
            present_ = Texture{.gl = texture.value(), .framebuffer = 0, .desc = desc};
        }
        return attach(present_);
    }

    Result<GLuint> program_for(ShaderKind kind) {
        GLuint& slot = programs_.at(static_cast<std::size_t>(kind));
        if (slot != 0) {
            return slot;
        }
        const bool material = kind == ShaderKind::Material;
        auto program = material ? link(shaders::kMaterialVertexGlsl, shaders::kMaterialFragmentGlsl,
                                       kMaterialSamplerNames, "the material shader")
                                : link(shaders::kSpriteVertexGlsl, shaders::kSpriteFragmentGlsl,
                                       kSpriteSamplers, "the sprite shader");
        if (!program) {
            return program.error();
        }
        slot = program.value();
        return slot;
    }

    Result<GLuint> link(std::string_view vertex_source, std::string_view fragment_source,
                        std::span<const std::string_view> samplers, std::string_view what) {
        auto vertex = compile(gl::kVertexShader, vertex_source);
        if (!vertex) {
            return vertex.error();
        }
        auto fragment = compile(gl::kFragmentShader, fragment_source);
        if (!fragment) {
            gl_.delete_shader(vertex.value());
            return fragment.error();
        }
        const GLuint program = gl_.create_program();
        gl_.attach_shader(program, vertex.value());
        gl_.attach_shader(program, fragment.value());
        gl_.link_program(program);
        gl_.delete_shader(vertex.value());
        gl_.delete_shader(fragment.value());
        GLint linked = 0;
        gl_.get_programiv(program, gl::kLinkStatus, &linked);
        if (linked == 0) {
            const std::string log = program_log(program);
            gl_.delete_program(program);
            return make_error(ErrorCode::PlatformFailure,
                              std::string(what) + " didn't link: " + log);
        }
        for (const auto& [name, binding] :
             {std::pair{"View", kViewBinding}, std::pair{"Program", kProgramBinding},
              std::pair{"Lights", kLightsBinding},
              std::pair{"VertexProgram", kVertexProgramBinding},
              std::pair{"Camera", kCameraBinding}, std::pair{"Instance", kInstanceBinding},
              std::pair{"Instances", kInstanceBinding}, std::pair{"Surface", kSurfaceBinding},
              std::pair{"Scene", kSceneBinding}, std::pair{"LightView", kShadowPassBinding},
              std::pair{"Shadows", kShadowsBinding}, std::pair{"Post", kPostBinding},
              std::pair{"Sky", kSkyBinding}, std::pair{"Filter", kFilterBinding},
              std::pair{"GameMaterial", kGameBinding}, std::pair{"YuvParams", kYuvBinding},
              std::pair{"YuvMipParams", kYuvBinding},
              std::pair{"Compositor", kCompositorBinding}}) {
            const GLuint index = gl_.get_uniform_block_index(program, name);
            if (index != gl::kInvalidIndex) {
                gl_.uniform_block_binding(program, index, binding);
            }
        }
        gl_.use_program(program);
        for (std::size_t unit = 0; unit < samplers.size(); ++unit) {
            const std::string name(samplers[unit]);
            const GLint location = gl_.get_uniform_location(program, name.c_str());
            if (location >= 0) {
                gl_.uniform_1i(location, static_cast<GLint>(unit));
            }
        }
        gl_.use_program(0);
        return program;
    }

    Result<GLuint> compile(GLenum stage, std::string_view source) const {
        std::string desktop;
        if (api_ == GlApi::Desktop && source.starts_with(kEsVersionLine)) {
            desktop = std::string(kDesktopVersionLine) +
                      std::string(source.substr(kEsVersionLine.size()));
            source = desktop;
        }
        const GLuint shader = gl_.create_shader(stage);
        const GLchar* text = source.data();
        const auto length = static_cast<GLint>(source.size());
        gl_.shader_source(shader, 1, &text, &length);
        gl_.compile_shader(shader);
        GLint compiled = 0;
        gl_.get_shaderiv(shader, gl::kCompileStatus, &compiled);
        if (compiled != 0) {
            return shader;
        }
        GLint size = 0;
        gl_.get_shaderiv(shader, gl::kInfoLogLength, &size);
        std::string log(static_cast<std::size_t>(std::max(size, 1)), '\0');
        gl_.get_shader_info_log(shader, size, nullptr, log.data());
        gl_.delete_shader(shader);
        log.resize(std::strlen(log.c_str()));
        return make_error(ErrorCode::PlatformFailure,
                          std::string(stage == gl::kVertexShader ? "a vertex" : "a fragment") +
                              " shader didn't compile: " + log);
    }

    std::string program_log(GLuint program) const {
        GLint size = 0;
        gl_.get_programiv(program, gl::kInfoLogLength, &size);
        std::string log(static_cast<std::size_t>(std::max(size, 1)), '\0');
        gl_.get_program_info_log(program, size, nullptr, log.data());
        log.resize(std::strlen(log.c_str()));
        return log;
    }

    void set_blend(BlendMode mode) const {
        switch (mode) {
        case BlendMode::Mix:
            gl_.blend_equation_separate(gl::kFuncAdd, gl::kFuncAdd);
            gl_.blend_func_separate(gl::kSrcAlpha, gl::kOneMinusSrcAlpha, gl::kOne,
                                    gl::kOneMinusSrcAlpha);
            break;
        case BlendMode::Add:
        case BlendMode::Sub: {
            const GLenum op = mode == BlendMode::Sub ? gl::kFuncReverseSubtract : gl::kFuncAdd;
            gl_.blend_equation_separate(op, op);
            gl_.blend_func_separate(gl::kSrcAlpha, gl::kOne, gl::kSrcAlpha, gl::kOne);
            break;
        }
        case BlendMode::Mul:
            gl_.blend_equation_separate(gl::kFuncAdd, gl::kFuncAdd);
            gl_.blend_func_separate(gl::kDstColor, gl::kZero, gl::kDstAlpha, gl::kZero);
            break;
        case BlendMode::PremulAlpha:
            gl_.blend_equation_separate(gl::kFuncAdd, gl::kFuncAdd);
            gl_.blend_func_separate(gl::kOne, gl::kOneMinusSrcAlpha, gl::kOne,
                                    gl::kOneMinusSrcAlpha);
            break;
        }
    }

    std::size_t place_uniforms(const void* data, std::size_t size) {
        const auto alignment = static_cast<std::size_t>(uniform_alignment_);
        const std::size_t at = (uniform_bytes_.size() + alignment - 1) / alignment * alignment;
        uniform_bytes_.resize(at + size);
        if (size > 0) {
            std::memcpy(uniform_bytes_.data() + at, data, size);
        }
        return at;
    }

    void upload_uniforms() const {
        gl_.bind_buffer(gl::kUniformBuffer, uniform_buffer_);
        gl_.buffer_data(gl::kUniformBuffer, static_cast<GLsizeiptr>(uniform_bytes_.size()),
                        uniform_bytes_.data(), gl::kStreamDraw);
    }

    void bind_draw_uniforms(const std::pair<std::size_t, std::size_t>& at,
                            GLuint buffer = 0) const {
        const GLuint target = buffer != 0 ? buffer : uniform_buffer_;
        gl_.bind_buffer_range(gl::kUniformBuffer, kInstanceBinding, target,
                              static_cast<GLintptr>(at.first),
                              static_cast<GLsizeiptr>(sizeof(MeshInstanceUniforms)));
        gl_.bind_buffer_range(gl::kUniformBuffer, kSurfaceBinding, target,
                              static_cast<GLintptr>(at.second),
                              static_cast<GLsizeiptr>(sizeof(MeshSurfaceUniforms)));
    }

    template <class Units>
    void bind_units(const Units& units, std::size_t count) const {
        for (std::size_t unit = 0; unit < count; ++unit) {
            gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(unit));
            gl_.bind_texture(gl::kTexture2D, units.at(unit).texture);
            gl_.bind_sampler(static_cast<GLuint>(unit), units.at(unit).sampler);
        }
    }

    void draw_batches() {
        gl_.bind_vertex_array(vertex_array_);
        gl_.bind_buffer(gl::kArrayBuffer, vertex_buffer_);
        gl_.buffer_data(gl::kArrayBuffer,
                        static_cast<GLsizeiptr>(vertices_.size() * sizeof(Vertex2D)),
                        vertices_.data(), gl::kStreamDraw);

        const Mat4 view = frame_.view.value_or(
            pixel_projection(static_cast<float>(frame_width_), static_cast<float>(frame_height_)));
        uniform_bytes_.clear();
        std::optional<std::size_t> lights_at;
        if (std::ranges::any_of(
                batches_, [](const Batch& batch) { return batch.kind == ShaderKind::Material; })) {
            const auto lights = std::make_unique<LightsUniforms>(lights_uniforms(frame_.lighting));
            lights_at = place_uniforms(lights.get(), sizeof(LightsUniforms));
        }
        struct Placed {
            std::size_t view = 0;
            std::size_t program = 0;
            std::size_t vertex_program = 0;
        };
        std::vector<Placed> placed(batches_.size());
        std::optional<Mat4> previous;
        std::size_t view_at = 0;
        for (std::size_t i = 0; i < batches_.size(); ++i) {
            const Batch& batch = batches_[i];
            const Mat4 matrix = multiply(kFlipY, batch.material.transform
                                                     ? multiply(view, *batch.material.transform)
                                                     : view);
            if (previous != matrix) {
                view_at = place_uniforms(matrix.data(), sizeof(matrix));
                previous = matrix;
            }
            placed[i].view = view_at;
            if (batch.kind == ShaderKind::Material) {
                const ProgramUniforms uniforms = program_uniforms(batch.material, batch.texel);
                placed[i].program = place_uniforms(&uniforms, sizeof(uniforms));
            }
            if (batch.material.shader != ShaderId::None) {
                const VertexProgramUniforms uniforms =
                    vertex_program_uniforms(batch.material, batch.texel);
                placed[i].vertex_program = place_uniforms(&uniforms, sizeof(uniforms));
            }
        }
        upload_uniforms();
        if (lights_at) {
            gl_.bind_buffer_range(gl::kUniformBuffer, kLightsBinding, uniform_buffer_,
                                  static_cast<GLintptr>(*lights_at),
                                  static_cast<GLsizeiptr>(sizeof(LightsUniforms)));
        }

        GLuint bound_program = 0;
        std::optional<BlendMode> bound_blend;
        std::optional<std::size_t> bound_view;
        bool scissor_enabled = false;
        std::array<std::int32_t, 4> applied_scissor{};
        for (std::size_t i = 0; i < batches_.size(); ++i) {
            const Batch& batch = batches_[i];
            if (batch.material.scissor) {
                const auto want_scissor =
                    clamp_scissor(*batch.material.scissor, frame_width_, frame_height_);
                if (want_scissor[2] <= 0 || want_scissor[3] <= 0) {
                    continue;
                }
                if (!scissor_enabled) {
                    gl_.enable(gl::kScissorTest);
                    scissor_enabled = true;
                }
                if (want_scissor != applied_scissor) {
                    gl_.scissor(want_scissor[0], want_scissor[1], want_scissor[2], want_scissor[3]);
                    applied_scissor = want_scissor;
                }
            } else if (scissor_enabled) {
                gl_.disable(gl::kScissorTest);
                scissor_enabled = false;
            }
            if (batch.program != bound_program) {
                gl_.use_program(batch.program);
                bound_program = batch.program;
            }
            if (bound_blend != batch.material.blend) {
                set_blend(batch.material.blend);
                bound_blend = batch.material.blend;
            }
            if (bound_view != placed[i].view) {
                gl_.bind_buffer_range(gl::kUniformBuffer, kViewBinding, uniform_buffer_,
                                      static_cast<GLintptr>(placed[i].view),
                                      static_cast<GLsizeiptr>(sizeof(Mat4)));
                bound_view = placed[i].view;
            }
            std::size_t units = 1;
            if (batch.kind == ShaderKind::Material) {
                gl_.bind_buffer_range(gl::kUniformBuffer, kProgramBinding, uniform_buffer_,
                                      static_cast<GLintptr>(placed[i].program),
                                      static_cast<GLsizeiptr>(sizeof(ProgramUniforms)));
                units = batch.units.size();
            }
            if (batch.material.shader != ShaderId::None) {
                gl_.bind_buffer_range(gl::kUniformBuffer, kVertexProgramBinding, uniform_buffer_,
                                      static_cast<GLintptr>(placed[i].vertex_program),
                                      static_cast<GLsizeiptr>(sizeof(VertexProgramUniforms)));
            }
            bind_units(batch.units, units);
            gl_.draw_arrays(gl::kTriangles, batch.first, batch.count);
        }
        if (scissor_enabled) {
            gl_.disable(gl::kScissorTest);
        }
        gl_.use_program(0);
        gl_.bind_vertex_array(0);
    }

    void delete_mesh(const GlMesh& mesh) const {
        gl_.delete_vertex_arrays(1, &mesh.vertex_array);
        gl_.delete_buffers(1, &mesh.vertices);
        gl_.delete_buffers(1, &mesh.indices);
    }

    static bool alpha_hashed(const Material3D& material) {
        return material.transparency == Transparency::AlphaHash &&
               material.shader == ShaderId::None;
    }

    Result<GLuint> mesh_program() {
        if (mesh_program_ != 0) {
            return mesh_program_;
        }
        auto program = link(at_w1_vertex(joined(shaders::kMeshPlainVertexGlsl)),
                            at_w1_fragment(joined(shaders::kMeshPlainFragmentGlsl)),
                            kMeshSamplerNames, "the mesh shader");
        if (!program) {
            return program.error();
        }
        mesh_program_ = program.value();
        return mesh_program_;
    }

    Result<GLuint> hashed_mesh_program() {
        if (hashed_mesh_program_ != 0) {
            return hashed_mesh_program_;
        }
        auto program = link(at_w1_vertex(joined(shaders::kMeshVertexGlsl)),
                            at_w1_fragment(joined(shaders::kMeshFragmentGlsl)), kMeshSamplerNames,
                            "the alpha hash mesh shader");
        if (!program) {
            return program.error();
        }
        hashed_mesh_program_ = program.value();
        return hashed_mesh_program_;
    }

    static std::string_view instanced_source(std::string_view text) { return text; }

    static std::string instanced_source(std::span<const char* const> pieces) {
        return joined(pieces);
    }

    template <typename Vertex, typename Fragment>
    GLuint lazy_instanced_program(GLuint& cached, bool& failed, const Vertex& vertex,
                                  const Fragment& fragment,
                                  std::span<const std::string_view> samplers,
                                  std::string_view what) {
        if (!instancing_allowed()) {
            return 0;
        }
        if (cached != 0) {
            return cached;
        }
        if (failed) {
            return 0;
        }
        const auto create = [&]() -> Result<GLuint> {
#ifdef SLASH_RENDER_TEST_HOOKS
            if (gl_instancing_program_fail_for_test()) {
                return make_error(ErrorCode::PlatformFailure,
                                  "injected instanced program link failure");
            }
#endif
            return link(at_w1_vertex(instanced_source(vertex)),
                        at_w1_fragment(instanced_source(fragment)), samplers, what);
        };
        auto program = create();
        if (!program) {
            failed = true;
#ifdef SLASH_RENDER_TEST_HOOKS
            record_gl_instancing_fallback_for_test();
#endif
            log::warn("OpenGL instanced shader unavailable, using scalar fallback",
                      {{"shader", std::string(what)}, {"error", program.error().message}});
            return 0;
        }
        cached = program.value();
        return cached;
    }

    GLuint instanced_mesh_program(bool hashed) {
        if (hashed) {
            return lazy_instanced_program(
                instanced_hashed_mesh_program_, instanced_hashed_mesh_failed_,
                shaders::kMeshGlInstancedVertexGlsl, shaders::kMeshFragmentGlsl, kMeshSamplerNames,
                "the instanced alpha hash mesh shader");
        }
        return lazy_instanced_program(instanced_mesh_program_, instanced_mesh_failed_,
                                      shaders::kMeshPlainGlInstancedVertexGlsl,
                                      shaders::kMeshPlainFragmentGlsl, kMeshSamplerNames,
                                      "the instanced mesh shader");
    }

    GLuint instanced_shadow_program(bool hashed) {
        if (hashed) {
            return lazy_instanced_program(
                instanced_hashed_shadow_program_, instanced_hashed_shadow_failed_,
                shaders::kShadowGlInstancedVertexGlsl, shaders::kShadowFragmentGlsl,
                kShadowSamplers, "the instanced alpha hash shadow shader");
        }
        return lazy_instanced_program(instanced_shadow_program_, instanced_shadow_failed_,
                                      shaders::kShadowPlainGlInstancedVertexGlsl,
                                      shaders::kShadowPlainFragmentGlsl, kShadowSamplers,
                                      "the instanced shadow shader");
    }

    static void record_shadow_scalar_draw() {
#ifdef SLASH_RENDER_TEST_HOOKS
        record_gl_shadow_draw_for_test(false, 1);
#endif
    }

    static void record_shadow_instanced_draw(std::size_t count) {
#ifdef SLASH_RENDER_TEST_HOOKS
        record_gl_shadow_draw_for_test(true, count);
#else
        (void)count;
#endif
    }

    static void record_camera_draw(bool is_mesh_pass, bool instanced, std::size_t count) {
#ifdef SLASH_RENDER_TEST_HOOKS
        if (is_mesh_pass) {
            record_gl_mesh_pass_draw_for_test(instanced, count);
        } else {
            record_gl_camera_draw_for_test(instanced, count);
        }
#else
        (void)is_mesh_pass;
        (void)instanced;
        (void)count;
#endif
    }

    Result<GLuint> depth_buffer(std::uint32_t width, std::uint32_t height) {
        if (depth_ != 0 && depth_width_ == width && depth_height_ == height) {
            return depth_;
        }
        if (depth_ == 0) {
            gl_.gen_textures(1, &depth_);
        }
        const TextureBindingGuard binding(gl_);
        gl_.bind_texture(gl::kTexture2D, depth_);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMinFilter, static_cast<GLint>(gl::kNearest));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMagFilter, static_cast<GLint>(gl::kNearest));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapS, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapT, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureBaseLevel, 0);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMaxLevel, 0);
        gl_.tex_image_2d(gl::kTexture2D, 0, static_cast<GLint>(gl::kDepthComponent32f),
                         static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0,
                         gl::kDepthComponent, gl::kFloat, nullptr);
        if (auto checked = check_errors("creating the depth buffer"); !checked) {
            gl_.delete_textures(1, &depth_);
            depth_ = 0;
            depth_width_ = 0;
            depth_height_ = 0;
            return checked.error();
        }
        depth_width_ = width;
        depth_height_ = height;
        return depth_;
    }

    Result<void> prepare_shadows(const Scene3D& scene) {
        if (shadow_plan_) {
            return {};
        }
        if (shadow_sampler_ == 0) {
            gl_.gen_samplers(1, &shadow_sampler_);
            for (const auto& [name, value] :
                 {std::pair{gl::kTextureMinFilter, gl::kLinear},
                  std::pair{gl::kTextureMagFilter, gl::kLinear},
                  std::pair{gl::kTextureWrapS, gl::kClampToEdge},
                  std::pair{gl::kTextureWrapT, gl::kClampToEdge},
                  std::pair{gl::kTextureCompareMode, gl::kCompareRefToTexture},
                  std::pair{gl::kTextureCompareFunc, gl::kGequal}}) {
                gl_.sampler_parameteri(shadow_sampler_, name, static_cast<GLint>(value));
            }
            gl_.gen_framebuffers(1, &shadow_framebuffer_);
        }
        if (no_shadows_.texture == 0) {
            auto made = make_shadow_atlas(1);
            if (!made) {
                return made.error();
            }
            no_shadows_ = {.texture = made.value(), .size = 1};
        }
        std::uint32_t limit = 1;
        while (limit < kMaxTextureSize && static_cast<GLint>(limit * 2) <= max_texture_size_) {
            limit *= 2;
        }
        ShadowPlan plan = plan_shadows(scene, limit, false);
        const std::array<std::uint32_t, 2> sizes{plan.directional_size, plan.positional_size};
        for (std::size_t i = 0; i < 2; ++i) {
            GlShadowAtlas& atlas = shadow_atlases_.at(i);
            if (sizes.at(i) == 0 || atlas.size == sizes.at(i)) {
                continue;
            }
            if (atlas.texture != 0) {
                gl_.delete_textures(1, &atlas.texture);
                atlas = {};
            }
            auto made = make_shadow_atlas(sizes.at(i));
            if (!made) {
                return made.error();
            }
            atlas = {.texture = made.value(), .size = sizes.at(i)};
        }
        if (!plan.passes.empty() && shadow_program_ == 0) {
            auto program = link(at_w1_vertex(shaders::kShadowPlainVertexGlsl),
                                at_w1_fragment(shaders::kShadowPlainFragmentGlsl), kShadowSamplers,
                                "the shadow shader");
            if (!program) {
                return program.error();
            }
            shadow_program_ = program.value();
        }
        shadow_plan_ = std::move(plan);
        return {};
    }

    Result<GLuint> make_shadow_atlas(std::uint32_t size) {
        GLuint texture = 0;
        gl_.gen_textures(1, &texture);
        const TextureBindingGuard binding(gl_);
        gl_.bind_texture(gl::kTexture2D, texture);
        gl_.tex_image_2d(gl::kTexture2D, 0, static_cast<GLint>(gl::kDepthComponent32f),
                         static_cast<GLsizei>(size), static_cast<GLsizei>(size), 0,
                         gl::kDepthComponent, gl::kFloat, nullptr);
        gl_.bind_texture(gl::kTexture2D, 0);
        if (auto checked = check_errors("creating a shadow atlas"); !checked) {
            gl_.delete_textures(1, &texture);
            return checked.error();
        }
        return texture;
    }

    struct PreparedShadowPass {
        std::vector<std::size_t> casters;
        std::vector<GlInstanceRun> runs;
    };

    void draw_shadows(const ShadowPlan& plan, std::span<const std::size_t> pass_uniforms,
                      std::span<const std::pair<std::size_t, std::size_t>> placed,
                      std::span<const std::size_t> shadow_games,
                      std::span<const PreparedShadowPass> prepared_passes, GLuint buffer) {
        const GLuint ubo = buffer;
        gl_.bind_framebuffer(gl::kFramebuffer, shadow_framebuffer_);
        const GLenum none = gl::kNone;
        gl_.draw_buffers(1, &none);
        gl_.read_buffer(gl::kNone);
        gl_.disable(gl::kBlend);
        gl_.enable(gl::kDepthTest);
        gl_.depth_func(gl::kGreater);
        gl_.depth_mask(gl::kTrue);
        gl_.front_face(gl::kCcw);
        gl_.enable(gl::kScissorTest);
        GLuint used = 0;
        const bool can_instance = instancing_allowed();
        for (std::size_t atlas = 0; atlas < 2; ++atlas) {
            const bool positional = atlas == 1;
            if (std::ranges::none_of(plan.passes, [&](const ShadowPass& pass) {
                    return pass.positional == positional;
                })) {
                continue;
            }
            const GlShadowAtlas& target = shadow_atlases_.at(atlas);
            gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D,
                                       target.texture, 0);
            const auto size = static_cast<GLsizei>(target.size);
            gl_.viewport(0, 0, size, size);
            gl_.scissor(0, 0, size, size);
            constexpr GLfloat kFar = 0.0F;
            gl_.clear_bufferfv(gl::kDepth, 0, &kFar);
            for (std::size_t p = 0; p < plan.passes.size(); ++p) {
                const ShadowPass& pass = plan.passes[p];
                if (pass.positional != positional) {
                    continue;
                }
                const auto x = static_cast<GLint>(pass.rect.x);
                const auto y = static_cast<GLint>(pass.rect.y);
                const auto w = static_cast<GLsizei>(pass.rect.width);
                const auto h = static_cast<GLsizei>(pass.rect.height);
                gl_.viewport(x, y, w, h);
                gl_.scissor(x, y, w, h);
                gl_.bind_buffer_range(gl::kUniformBuffer, kShadowPassBinding, ubo,
                                      static_cast<GLintptr>(pass_uniforms[p]),
                                      static_cast<GLsizeiptr>(sizeof(MeshShadowPassUniforms)));
                const PreparedShadowPass& prepared_pass = prepared_passes[p];
                for (const GlInstanceRun& run : prepared_pass.runs) {
                    if (can_instance && run.count >= 2) {
                        const std::size_t first_idx = prepared_pass.casters[run.start];
                        const MeshDraw& first_draw = mesh_draws_[first_idx];
                        const MeshBatch& first_batch = mesh_batches_[first_idx];
                        const GLuint inst_program =
                            instanced_shadow_program(alpha_hashed(first_draw.material));
                        if (inst_program != 0) {
                            set_cull(shadow_cull(pass, first_draw));
                            gl_.bind_buffer_range(gl::kUniformBuffer, kInstanceBinding, ubo,
                                                  static_cast<GLintptr>(run.buffer_offset),
                                                  static_cast<GLsizeiptr>(kGlInstanceBlockBytes));
                            gl_.bind_buffer_range(
                                gl::kUniformBuffer, kSurfaceBinding, ubo,
                                static_cast<GLintptr>(placed[first_idx].second),
                                static_cast<GLsizeiptr>(sizeof(MeshSurfaceUniforms)));
                            if (inst_program != used) {
                                gl_.use_program(inst_program);
                                used = inst_program;
                            }
                            bind_units(first_batch.units, 1);
                            gl_.bind_vertex_array(first_batch.vertex_array);
                            draw_triangles_instanced(first_batch, run.count);
                            record_shadow_instanced_draw(run.count);
                            continue;
                        }
                    }
                    for (std::size_t k = 0; k < run.count; ++k) {
                        const std::size_t i = prepared_pass.casters[run.start + k];
                        const MeshDraw& draw = mesh_draws_[i];
                        const MeshBatch& batch = mesh_batches_[i];
                        set_cull(shadow_cull(pass, draw));
                        bind_draw_uniforms(placed[i], ubo);
                        const bool own = batch.shadow_program != 0;
                        const GLuint builtin =
                            alpha_hashed(draw.material) ? hashed_shadow_program_ : shadow_program_;
                        const GLuint program = own ? batch.shadow_program : builtin;
                        if (program != used) {
                            gl_.use_program(program);
                            used = program;
                        }
                        if (own) {
                            gl_.bind_buffer_range(
                                gl::kUniformBuffer, kGameBinding, ubo,
                                static_cast<GLintptr>(shadow_games[(p * mesh_draws_.size()) + i]),
                                static_cast<GLsizeiptr>(sizeof(SpatialUniforms)));
                        }
                        const std::size_t units = own ? kSpatialShaderTextures : 1;
                        bind_units(batch.units, units);
                        gl_.bind_vertex_array(batch.vertex_array);
                        draw_triangles(batch);
                        record_shadow_scalar_draw();
                    }
                }
            }
        }
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, 0, 0);
        gl_.disable(gl::kScissorTest);
        gl_.bind_framebuffer(gl::kFramebuffer, scene_framebuffer_);
        gl_.viewport(0, 0, static_cast<GLsizei>(frame_width_), static_cast<GLsizei>(frame_height_));
    }

    void set_cull(CullMode cull) const {
        if (cull == CullMode::Disabled) {
            gl_.disable(gl::kCullFace);
        } else {
            gl_.enable(gl::kCullFace);
            gl_.cull_face(cull == CullMode::Back ? gl::kBack : gl::kFront);
        }
    }

    static GLenum gl_depth_compare(DepthCompare compare) {
        switch (compare) {
        case DepthCompare::Never:
            return gl::kNever;
        case DepthCompare::Less:
            return gl::kLess;
        case DepthCompare::LessEqual:
            return gl::kLequal;
        case DepthCompare::Equal:
            return gl::kEqual;
        case DepthCompare::GreaterEqual:
            return gl::kGequal;
        case DepthCompare::Greater:
            return gl::kGreater;
        case DepthCompare::NotEqual:
            return gl::kNotequal;
        case DepthCompare::Always:
            return gl::kAlways;
        }
        return gl::kGreater;
    }

    static GLenum compositor_gl_internal(CompositorTextureFormat format) {
        switch (format) {
        case CompositorTextureFormat::Rgba16f:
            return gl::kRgba16F;
        case CompositorTextureFormat::Rgba8:
            return gl::kRgba8;
        case CompositorTextureFormat::Rg16f:
            return gl::kRg16F;
        case CompositorTextureFormat::R16f:
            return gl::kR16F;
        case CompositorTextureFormat::R8:
            return gl::kR8;
        }
        return gl::kRgba16F;
    }

    static GLenum compositor_gl_format(CompositorTextureFormat format) {
        switch (format) {
        case CompositorTextureFormat::Rgba16f:
        case CompositorTextureFormat::Rgba8:
            return gl::kRgba;
        case CompositorTextureFormat::Rg16f:
            return gl::kRg;
        case CompositorTextureFormat::R16f:
        case CompositorTextureFormat::R8:
            return gl::kRed;
        }
        return gl::kRgba;
    }

    static GLenum compositor_gl_type(CompositorTextureFormat format) {
        switch (format) {
        case CompositorTextureFormat::Rgba16f:
        case CompositorTextureFormat::Rg16f:
        case CompositorTextureFormat::R16f:
            return gl::kHalfFloat;
        case CompositorTextureFormat::Rgba8:
        case CompositorTextureFormat::R8:
            return gl::kUnsignedByte;
        }
        return gl::kHalfFloat;
    }

    static CompositorTextureFormat compositor_fallback_format(CompositorTextureFormat format) {
        if (format == CompositorTextureFormat::R16f) {
            return CompositorTextureFormat::R8;
        }
        return CompositorTextureFormat::Rgba8;
    }

    struct PreparedMeshes {
        std::vector<std::uint8_t> bytes;
        std::size_t camera_at = 0;
        std::size_t scene_at = 0;
        std::size_t shadows_at = 0;
        std::vector<std::size_t> opaque_order;
        std::vector<GlInstanceRun> opaque_runs;
        std::vector<std::size_t> transparent_order;
        std::vector<GlInstanceRun> transparent_runs;
        std::vector<std::size_t> pass_uniforms;
        std::vector<std::pair<std::size_t, std::size_t>> placed;
        std::vector<std::size_t> games;
        std::vector<std::size_t> shadow_games;
        std::vector<PreparedShadowPass> shadow_passes;
    };

    PreparedMeshes prepare_meshes(const Scene3D& scene, const ShadowPlan& plan) {
        PreparedMeshes out;
        const auto place = [&](const void* data, std::size_t size) {
            const auto alignment = static_cast<std::size_t>(uniform_alignment_);
            const std::size_t at = (out.bytes.size() + alignment - 1) / alignment * alignment;
            out.bytes.resize(at + size);
            if (size > 0) {
                std::memcpy(out.bytes.data() + at, data, size);
            }
            return at;
        };
        MeshCameraUniforms camera = mesh_camera_uniforms(scene);
        camera.view_projection = multiply(kFlipY, camera.view_projection);
        out.camera_at = place(&camera, sizeof(camera));
        const auto lights = std::make_unique<MeshSceneUniforms>(mesh_scene_uniforms(scene));
        out.scene_at = place(lights.get(), sizeof(MeshSceneUniforms));
        const Mat4 seen_from = multiply(scene.projection, scene.camera);
        for (const std::size_t i :
             mesh_draw_order(std::span<const MeshDraw>(mesh_draws_), scene,
                             [&](std::size_t at) { return mesh_batches_[at].bounds; })) {
            if ((mesh_draws_[i].layers & scene.camera_layer_mask) == 0) {
                continue;
            }
            const Bounds& bounds = mesh_batches_[i].bounds;
            if (mesh_draws_[i].material.shader != ShaderId::None ||
                box_in_view(multiply(seen_from, mesh_draws_[i].transform), bounds.low,
                            bounds.high)) {
                if (mesh_draws_[i].shadows != ShadowCasting::ShadowsOnly) {
                    if (mesh_draws_[i].material.transparency == Transparency::Alpha) {
                        out.transparent_order.push_back(i);
                    } else {
                        out.opaque_order.push_back(i);
                    }
                }
            } else if (mesh_draws_[i].shadows != ShadowCasting::ShadowsOnly) {
                ++stats_.meshes_culled;
            }
        }
        out.shadows_at = place(plan.uniforms.get(), sizeof(MeshShadowUniforms));
        for (const ShadowPass& pass : plan.passes) {
            MeshShadowPassUniforms uniforms = pass.uniforms;
            uniforms.projection = multiply(kFlipY, uniforms.projection);
            out.pass_uniforms.push_back(place(&uniforms, sizeof(uniforms)));
        }
        out.placed.resize(mesh_draws_.size());
        out.games.resize(mesh_draws_.size());
        std::vector<MeshInstanceUniforms> instances(mesh_draws_.size());
        std::vector<MeshSurfaceUniforms> surfaces(mesh_draws_.size());
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            instances[i] =
                mesh_instance_uniforms(mesh_draws_[i].transform, mesh_draws_[i].material);
            surfaces[i] = mesh_surface_uniforms(mesh_draws_[i].material, mesh_draws_[i].layers);
            apply_mesh_srgb_flags(surfaces[i], mesh_draws_[i].material,
                                  [this](TextureId id) { return texture_is_srgb(id); });
            out.placed[i] = {place(&instances[i], sizeof(MeshInstanceUniforms)),
                             place(&surfaces[i], sizeof(MeshSurfaceUniforms))};
            if (mesh_draws_[i].material.shader != ShaderId::None) {
                const SpatialUniforms game =
                    spatial_uniforms(scene, mesh_draws_[i].transform, mesh_draws_[i].material,
                                     frame_width_, frame_height_, mesh_draws_[i].previous);
                out.games[i] = place(&game, sizeof(game));
            }
        }
        out.shadow_games.resize(plan.passes.size() * mesh_draws_.size());
        out.shadow_passes.resize(plan.passes.size());
        for (std::size_t p = 0; p < plan.passes.size(); ++p) {
            const ShadowPass& pass = plan.passes[p];
            PreparedShadowPass& prepared_pass = out.shadow_passes[p];
            for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                const MeshDraw& draw = mesh_draws_[i];
                if (!shadow_pass_draws(pass, draw, mesh_batches_[i].bounds)) {
                    continue;
                }
                prepared_pass.casters.push_back(i);
                if (mesh_batches_[i].shadow_program != 0) {
                    const SpatialUniforms game = shadow_spatial_uniforms(pass, draw);
                    out.shadow_games[(p * mesh_draws_.size()) + i] = place(&game, sizeof(game));
                }
            }
            const auto shadow_key = [&](std::size_t at) {
                const std::size_t idx = prepared_pass.casters[at];
                const MeshDraw& draw = mesh_draws_[idx];
                const MeshBatch& batch = mesh_batches_[idx];
                const GlTextureUnit unit0{.texture = batch.units[0].texture,
                                          .sampler = batch.units[0].sampler};
                return make_gl_shadow_draw_key(batch.vertex_array, batch.range,
                                               shadow_cull(pass, draw), alpha_hashed(draw.material),
                                               batch.shadow_program != 0 ||
                                                   draw.material.shader != ShaderId::None,
                                               unit0, surfaces[idx]);
            };
            prepared_pass.runs = plan_gl_instance_runs(
                prepared_pass.casters.size(),
                [&](std::size_t at) { return gl_shadow_eligible(shadow_key(at)); },
                [&](std::size_t a, std::size_t b) {
                    return gl_shadow_compatible(shadow_key(a), shadow_key(b));
                });
        }
        out.opaque_runs = plan_camera_runs(mesh_draws_, mesh_batches_, surfaces, out.opaque_order);
        out.transparent_runs =
            plan_camera_runs(mesh_draws_, mesh_batches_, surfaces, out.transparent_order);
        if (instancing_allowed()) {
            const auto alignment = static_cast<std::size_t>(uniform_alignment_);
            std::optional<std::size_t> max_offset;
            pack_gl_instance_runs(out.opaque_runs, out.opaque_order, instances, out.bytes,
                                  alignment, max_offset);
            pack_gl_instance_runs(out.transparent_runs, out.transparent_order, instances, out.bytes,
                                  alignment, max_offset);
            for (PreparedShadowPass& prepared_pass : out.shadow_passes) {
                pack_gl_instance_runs(prepared_pass.runs, prepared_pass.casters, instances,
                                      out.bytes, alignment, max_offset);
            }
            finalize_gl_instance_tail(out.bytes, max_offset);
        }
        return out;
    }

    void upload_mesh_uniforms(const PreparedMeshes& prepared) {
        if (mesh_uniform_buffer_ == 0) {
            gl_.gen_buffers(1, &mesh_uniform_buffer_);
        }
        gl_.bind_buffer(gl::kUniformBuffer, mesh_uniform_buffer_);
        gl_.buffer_data(gl::kUniformBuffer, static_cast<GLsizeiptr>(prepared.bytes.size()),
                        prepared.bytes.data(), gl::kStreamDraw);
        gl_.bind_buffer_range(gl::kUniformBuffer, kCameraBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.camera_at),
                              static_cast<GLsizeiptr>(sizeof(MeshCameraUniforms)));
        gl_.bind_buffer_range(gl::kUniformBuffer, kSceneBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.scene_at),
                              static_cast<GLsizeiptr>(sizeof(MeshSceneUniforms)));
        gl_.bind_buffer_range(gl::kUniformBuffer, kShadowsBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.shadows_at),
                              static_cast<GLsizeiptr>(sizeof(MeshShadowUniforms)));
    }

    void bind_mesh_env_textures(const Scene3D& scene, const ShadowPlan& plan) const {
        for (std::size_t atlas = 0; atlas < 2; ++atlas) {
            const bool drawn = (atlas == 0 ? plan.directional_size : plan.positional_size) != 0;
            gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(kMeshTextures + atlas));
            gl_.bind_texture(gl::kTexture2D,
                             drawn ? shadow_atlases_.at(atlas).texture : no_shadows_.texture);
            gl_.bind_sampler(static_cast<GLuint>(kMeshTextures + atlas), shadow_sampler_);
        }
        gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(kMeshTextures + 2));
        gl_.bind_texture(gl::kTextureCubeMap,
                         radiance_used(scene) ? radiance_.filtered : no_radiance_);
        gl_.bind_sampler(static_cast<GLuint>(kMeshTextures + 2), radiance_sampler_);
    }

    void unbind_mesh_env_textures() const {
        for (std::size_t atlas = 0; atlas < 2; ++atlas) {
            gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(kMeshTextures + atlas));
            gl_.bind_texture(gl::kTexture2D, 0);
            gl_.bind_sampler(static_cast<GLuint>(kMeshTextures + atlas), 0);
        }
        gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(kMeshTextures + 2));
        gl_.bind_texture(gl::kTextureCubeMap, 0);
        gl_.bind_sampler(static_cast<GLuint>(kMeshTextures + 2), 0);
        gl_.active_texture(gl::kTexture0);
    }

    void draw_camera_runs(std::span<const MeshDraw> draws, std::span<const MeshBatch> batches,
                          std::span<const std::size_t> order, std::span<const GlInstanceRun> runs,
                          std::span<const std::pair<std::size_t, std::size_t>> placed,
                          std::span<const std::size_t> games, GLuint ubo, bool is_mesh_pass,
                          GLuint& used) {
        const bool can_instance = instancing_allowed();
        for (const GlInstanceRun& run : runs) {
            if (can_instance && run.count >= 2) {
                const std::size_t first_idx = order[run.start];
                const Material3D& material = draws[first_idx].material;
                const MeshBatch& batch = batches[first_idx];
                const GLuint inst_program = instanced_mesh_program(alpha_hashed(material));
                if (inst_program != 0) {
                    const bool blended = material.transparency == Transparency::Alpha;
                    if (blended) {
                        gl_.enable(gl::kBlend);
                        set_blend(material.blend);
                    } else {
                        gl_.disable(gl::kBlend);
                    }
                    set_cull(material.cull);
                    if (inst_program != used) {
                        gl_.use_program(inst_program);
                        used = inst_program;
                    }
                    gl_.bind_buffer_range(gl::kUniformBuffer, kInstanceBinding, ubo,
                                          static_cast<GLintptr>(run.buffer_offset),
                                          static_cast<GLsizeiptr>(kGlInstanceBlockBytes));
                    gl_.bind_buffer_range(gl::kUniformBuffer, kSurfaceBinding, ubo,
                                          static_cast<GLintptr>(placed[first_idx].second),
                                          static_cast<GLsizeiptr>(sizeof(MeshSurfaceUniforms)));
                    bind_units(batch.units, kMeshTextures);
                    gl_.bind_vertex_array(batch.vertex_array);
                    draw_triangles_instanced(batch, run.count);
                    record_camera_draw(is_mesh_pass, true, run.count);
                    continue;
                }
            }
            for (std::size_t k = 0; k < run.count; ++k) {
                const std::size_t i = order[run.start + k];
                const Material3D& material = draws[i].material;
                const MeshBatch& batch = batches[i];
                const bool blended = material.transparency == Transparency::Alpha;
                if (blended) {
                    gl_.enable(gl::kBlend);
                    set_blend(material.blend);
                } else {
                    gl_.disable(gl::kBlend);
                }
                set_cull(material.cull);
                GLuint program = alpha_hashed(material) ? hashed_mesh_program_ : mesh_program_;
                if (material.shader != ShaderId::None) {
                    program = batch.program;
                }
                if (program != used) {
                    gl_.use_program(program);
                    used = program;
                }
                if (material.shader != ShaderId::None) {
                    gl_.bind_buffer_range(gl::kUniformBuffer, kGameBinding, ubo,
                                          static_cast<GLintptr>(games[i]),
                                          static_cast<GLsizeiptr>(sizeof(SpatialUniforms)));
                }
                bind_draw_uniforms(placed[i], ubo);
                bind_units(batch.units, kMeshTextures);
                gl_.bind_vertex_array(batch.vertex_array);
                draw_triangles(batch);
                record_camera_draw(is_mesh_pass, false, 1);
            }
        }
    }

    void draw_mesh_phase(const Scene3D& scene, const ShadowPlan& plan,
                         const PreparedMeshes& prepared, bool blended_only) {
        gl_.bind_framebuffer(gl::kFramebuffer, scene_framebuffer_);
        gl_.viewport(0, 0, static_cast<GLsizei>(frame_width_), static_cast<GLsizei>(frame_height_));
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, depth_,
                                   0);
        gl_.enable(gl::kDepthTest);
        gl_.depth_func(gl::kGreater);
        gl_.depth_mask(blended_only ? gl::kFalse : gl::kTrue);
        gl_.front_face(gl::kCcw);
        gl_.bind_buffer_range(gl::kUniformBuffer, kCameraBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.camera_at),
                              static_cast<GLsizeiptr>(sizeof(MeshCameraUniforms)));
        gl_.bind_buffer_range(gl::kUniformBuffer, kSceneBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.scene_at),
                              static_cast<GLsizeiptr>(sizeof(MeshSceneUniforms)));
        gl_.bind_buffer_range(gl::kUniformBuffer, kShadowsBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.shadows_at),
                              static_cast<GLsizeiptr>(sizeof(MeshShadowUniforms)));
        GLuint used = 0;
        bind_mesh_env_textures(scene, plan);
        draw_camera_runs(mesh_draws_, mesh_batches_,
                         blended_only ? prepared.transparent_order : prepared.opaque_order,
                         blended_only ? prepared.transparent_runs : prepared.opaque_runs,
                         prepared.placed, prepared.games, mesh_uniform_buffer_, false, used);
        unbind_mesh_env_textures();
        gl_.bind_vertex_array(0);
        gl_.use_program(0);
        gl_.depth_mask(gl::kTrue);
        gl_.disable(gl::kDepthTest);
        gl_.disable(gl::kCullFace);
        gl_.enable(gl::kBlend);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, 0, 0);
    }

    void draw_meshes(const Scene3D& scene, const ShadowPlan& plan) {
        const PreparedMeshes prepared = prepare_meshes(scene, plan);
        upload_mesh_uniforms(prepared);
        if (!plan.passes.empty()) {
            draw_shadows(plan, prepared.pass_uniforms, prepared.placed, prepared.shadow_games,
                         prepared.shadow_passes, mesh_uniform_buffer_);
        }

        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, depth_,
                                   0);
        gl_.enable(gl::kDepthTest);
        gl_.depth_func(gl::kGreater);
        gl_.depth_mask(gl::kTrue);
        constexpr GLfloat kFar = 0.0F;
        gl_.clear_bufferfv(gl::kDepth, 0, &kFar);
        gl_.front_face(gl::kCcw);
        gl_.bind_buffer_range(gl::kUniformBuffer, kCameraBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.camera_at),
                              static_cast<GLsizeiptr>(sizeof(MeshCameraUniforms)));
        gl_.bind_buffer_range(gl::kUniformBuffer, kSceneBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.scene_at),
                              static_cast<GLsizeiptr>(sizeof(MeshSceneUniforms)));
        gl_.bind_buffer_range(gl::kUniformBuffer, kShadowsBinding, mesh_uniform_buffer_,
                              static_cast<GLintptr>(prepared.shadows_at),
                              static_cast<GLsizeiptr>(sizeof(MeshShadowUniforms)));
        GLuint used = 0;
        bind_mesh_env_textures(scene, plan);
        draw_camera_runs(mesh_draws_, mesh_batches_, prepared.opaque_order, prepared.opaque_runs,
                         prepared.placed, prepared.games, mesh_uniform_buffer_, false, used);
        gl_.depth_mask(gl::kFalse);
        draw_camera_runs(mesh_draws_, mesh_batches_, prepared.transparent_order,
                         prepared.transparent_runs, prepared.placed, prepared.games,
                         mesh_uniform_buffer_, false, used);
        unbind_mesh_env_textures();
        gl_.bind_vertex_array(0);
        gl_.use_program(0);
        gl_.depth_mask(gl::kTrue);
        gl_.disable(gl::kDepthTest);
        gl_.disable(gl::kCullFace);
        gl_.enable(gl::kBlend);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, 0, 0);
    }

    Result<GLuint> make_cube(std::uint32_t size, std::uint32_t levels) {
        GLuint texture = 0;
        gl_.gen_textures(1, &texture);
        gl_.bind_texture(gl::kTextureCubeMap, texture);
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto n = static_cast<GLsizei>(std::max(size >> level, 1U));
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                gl_.tex_image_2d(gl::kTextureCubeMapPositiveX + face, static_cast<GLint>(level),
                                 static_cast<GLint>(gl::kRgb10A2), n, n, 0, gl::kRgba,
                                 gl::kUnsignedInt2101010Rev, nullptr);
            }
        }
        gl_.tex_parameteri(gl::kTextureCubeMap, gl::kTextureBaseLevel, 0);
        gl_.tex_parameteri(gl::kTextureCubeMap, gl::kTextureMaxLevel,
                           static_cast<GLint>(levels - 1));
        gl_.bind_texture(gl::kTextureCubeMap, 0);
        if (auto checked = check_errors("creating a radiance cube"); !checked) {
            gl_.delete_textures(1, &texture);
            return checked.error();
        }
        return texture;
    }

    void target_cube(GLuint cube, std::uint32_t face, std::uint32_t level,
                     std::uint32_t size) const {
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0,
                                   gl::kTextureCubeMapPositiveX + face, cube,
                                   static_cast<GLint>(level));
        const auto n = static_cast<GLsizei>(std::max(size >> level, 1U));
        gl_.viewport(0, 0, n, n);
    }

    Result<void> prepare_radiance(const Scene3D& scene) {
        if (radiance_prepared_) {
            return {};
        }
        if (radiance_sampler_ == 0) {
            gl_.gen_samplers(1, &radiance_sampler_);
            for (const auto& [name, value] :
                 {std::pair{gl::kTextureMinFilter, gl::kLinearMipmapLinear},
                  std::pair{gl::kTextureMagFilter, gl::kLinear},
                  std::pair{gl::kTextureWrapS, gl::kClampToEdge},
                  std::pair{gl::kTextureWrapT, gl::kClampToEdge},
                  std::pair{gl::kTextureWrapR, gl::kClampToEdge}}) {
                gl_.sampler_parameteri(radiance_sampler_, name, static_cast<GLint>(value));
            }
            gl_.gen_framebuffers(1, &radiance_framebuffer_);
        }
        if (no_radiance_ == 0) {
            auto made = make_cube(1, 1);
            if (!made) {
                return made.error();
            }
            no_radiance_ = made.value();
            gl_.bind_framebuffer(gl::kFramebuffer, radiance_framebuffer_);
            gl_.clear_color(0.0F, 0.0F, 0.0F, 1.0F);
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                target_cube(no_radiance_, face, 0, 1);
                gl_.clear(gl::kColorBufferBit);
            }
            gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D, 0,
                                       0);
            gl_.bind_framebuffer(gl::kFramebuffer, frame_framebuffer_);
        }
        if (radiance_used(scene)) {
            if (auto prepared = prepare_sky(); !prepared) {
                return prepared;
            }
            if (radiance_program_ == 0) {
                auto program = link(shaders::kRadianceVertexGlsl, shaders::kRadianceFragmentGlsl,
                                    kRadianceSamplerNames, "the radiance filter");
                if (!program) {
                    return program.error();
                }
                radiance_program_ = program.value();
            }
            const std::uint32_t size = scene.radiance.size;
            if (radiance_.size != size) {
                for (GLuint* cube : {&radiance_.raw, &radiance_.filtered}) {
                    if (*cube != 0) {
                        gl_.delete_textures(1, cube);
                        *cube = 0;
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
            radiance_.key = key;
        }
        radiance_prepared_ = true;
        return {};
    }

    void draw_radiance(const Scene3D& scene) {
        const std::uint32_t size = radiance_.size;
        const std::uint32_t levels = radiance_levels(size);
        uniform_bytes_.clear();
        std::array<std::size_t, kCubeFaces> faces{};
        for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
            const SkyUniforms sky = radiance_face_uniforms(scene, face);
            faces.at(face) = place_uniforms(&sky, sizeof(sky));
        }
        std::vector<std::size_t> filters;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto uniforms = std::make_unique<RadianceUniforms>(
                radiance_uniforms(size, levels, level, scene.radiance.ggx_samples));
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                uniforms->params[0] = static_cast<float>(face);
                filters.push_back(place_uniforms(uniforms.get(), sizeof(RadianceUniforms)));
            }
        }
        upload_uniforms();
        gl_.bind_framebuffer(gl::kFramebuffer, radiance_framebuffer_);
        gl_.disable(gl::kBlend);
        gl_.bind_vertex_array(sky_vertex_array_);

        gl_.use_program(sky_program_);
        const Unit texture = binding(radiance_texture(scene), true);
        gl_.active_texture(gl::kTexture0);
        gl_.bind_texture(gl::kTexture2D, texture.texture);
        gl_.bind_sampler(0, texture.sampler);
        for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
            target_cube(radiance_.raw, face, 0, size);
            gl_.bind_buffer_range(gl::kUniformBuffer, kSkyBinding, uniform_buffer_,
                                  static_cast<GLintptr>(faces.at(face)),
                                  static_cast<GLsizeiptr>(sizeof(SkyUniforms)));
            gl_.draw_arrays(gl::kTriangles, 0, 3);
        }
        gl_.bind_texture(gl::kTexture2D, 0);
        gl_.bind_texture(gl::kTextureCubeMap, radiance_.raw);
        gl_.generate_mipmap(gl::kTextureCubeMap);

        gl_.use_program(radiance_program_);
        gl_.bind_sampler(0, radiance_sampler_);
        for (std::uint32_t level = 0; level < levels; ++level) {
            for (std::uint32_t face = 0; face < kCubeFaces; ++face) {
                target_cube(radiance_.filtered, face, level, size);
                gl_.bind_buffer_range(
                    gl::kUniformBuffer, kFilterBinding, uniform_buffer_,
                    static_cast<GLintptr>(filters.at((level * kCubeFaces) + face)),
                    static_cast<GLsizeiptr>(sizeof(RadianceUniforms)));
                gl_.draw_arrays(gl::kTriangles, 0, 3);
            }
        }
        gl_.bind_texture(gl::kTextureCubeMap, 0);
        gl_.bind_sampler(0, 0);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D, 0, 0);
        gl_.bind_framebuffer(gl::kFramebuffer, frame_framebuffer_);
        gl_.bind_vertex_array(0);
        gl_.use_program(0);
        gl_.enable(gl::kBlend);
    }

    Result<void> prepare_sky() {
        if (sky_program_ != 0) {
            return {};
        }
        auto program = link(joined(shaders::kSkyVertexGlsl), joined(shaders::kSkyFragmentGlsl),
                            kSkySamplerNames, "the sky");
        if (!program) {
            return program.error();
        }
        sky_program_ = program.value();
        gl_.gen_vertex_arrays(1, &sky_vertex_array_);
        return {};
    }

    void draw_sky(const Scene3D& scene) {
        uniform_bytes_.clear();
        const SkyUniforms uniforms = sky_uniforms(scene, frame_width_, frame_height_);
        place_uniforms(&uniforms, sizeof(uniforms));
        upload_uniforms();
        gl_.bind_buffer_range(gl::kUniformBuffer, kSkyBinding, uniform_buffer_, 0,
                              static_cast<GLsizeiptr>(sizeof(SkyUniforms)));
        gl_.disable(gl::kBlend);
        gl_.use_program(sky_program_);
        gl_.bind_vertex_array(sky_vertex_array_);
        const Unit texture = binding(sky_texture(scene.sky), true);
        gl_.active_texture(gl::kTexture0);
        gl_.bind_texture(gl::kTexture2D, texture.texture);
        gl_.bind_sampler(0, texture.sampler);
        gl_.draw_arrays(gl::kTriangles, 0, 3);
        gl_.bind_texture(gl::kTexture2D, 0);
        gl_.bind_sampler(0, 0);
        gl_.bind_vertex_array(0);
        gl_.use_program(0);
        gl_.enable(gl::kBlend);
    }

    void draw_sky_deferred(const Scene3D& scene) {
        gl_.bind_framebuffer(gl::kFramebuffer, scene_framebuffer_);
        gl_.viewport(0, 0, static_cast<GLsizei>(frame_width_), static_cast<GLsizei>(frame_height_));
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, depth_,
                                   0);
        gl_.enable(gl::kDepthTest);
        gl_.depth_func(gl::kEqual);
        gl_.depth_mask(gl::kFalse);
        draw_sky(scene);
        gl_.depth_mask(gl::kTrue);
        gl_.disable(gl::kDepthTest);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, 0, 0);
    }

    void probe_compositor_formats() {
        if (compositor_formats_probed_) {
            return;
        }
        compositor_formats_probed_ = true;
        const std::array<CompositorTextureFormat, 5> all{
            CompositorTextureFormat::Rgba16f, CompositorTextureFormat::Rgba8,
            CompositorTextureFormat::Rg16f, CompositorTextureFormat::R16f,
            CompositorTextureFormat::R8};
        const TextureBindingGuard tex_guard(gl_);
        GLint prev_fbo = 0;
        gl_.get_integerv(gl::kDrawFramebufferBinding, &prev_fbo);
        for (const CompositorTextureFormat fmt : all) {
            const auto idx = static_cast<std::size_t>(fmt);
            if (fmt == CompositorTextureFormat::Rgba8 || fmt == CompositorTextureFormat::R8) {
                compositor_formats_renderable_.at(idx) = true;
                continue;
            }
            GLuint probe_tex = 0;
            GLuint probe_fbo = 0;
            gl_.gen_textures(1, &probe_tex);
            gl_.bind_texture(gl::kTexture2D, probe_tex);
            gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMinFilter,
                               static_cast<GLint>(gl::kNearest));
            gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMagFilter,
                               static_cast<GLint>(gl::kNearest));
            gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapS,
                               static_cast<GLint>(gl::kClampToEdge));
            gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapT,
                               static_cast<GLint>(gl::kClampToEdge));
            gl_.tex_image_2d(gl::kTexture2D, 0, static_cast<GLint>(compositor_gl_internal(fmt)), 1,
                             1, 0, compositor_gl_format(fmt), compositor_gl_type(fmt), nullptr);
            const GLenum tex_error = gl_.get_error();
            GLenum status = 0;
            if (tex_error == gl::kNoError) {
                gl_.gen_framebuffers(1, &probe_fbo);
                gl_.bind_framebuffer(gl::kFramebuffer, probe_fbo);
                gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D,
                                           probe_tex, 0);
                status = gl_.check_framebuffer_status(gl::kFramebuffer);
                gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D,
                                           0, 0);
                gl_.delete_framebuffers(1, &probe_fbo);
            }
            gl_.delete_textures(1, &probe_tex);
            while (gl_.get_error() != gl::kNoError) {
            }
            compositor_formats_renderable_.at(idx) =
                tex_error == gl::kNoError && status == gl::kFramebufferComplete;
        }
        gl_.bind_framebuffer(gl::kFramebuffer, static_cast<GLuint>(prev_fbo));
    }

    CompositorTextureFormat resolve_compositor_format(CompositorTextureFormat format) {
        probe_compositor_formats();
        if (compositor_formats_renderable_.at(static_cast<std::size_t>(format))) {
            return format;
        }
        const CompositorTextureFormat fallback = compositor_fallback_format(format);
        if (!compositor_format_warned_.at(static_cast<std::size_t>(format))) {
            compositor_format_warned_.at(static_cast<std::size_t>(format)) = true;
            log::warn("compositor texture format is not color-renderable on this OpenGL device; "
                      "falling back",
                      {{"requested", static_cast<std::uint32_t>(format)},
                       {"fallback", static_cast<std::uint32_t>(fallback)}});
        }
        return fallback;
    }

    Result<Texture> create_compositor_texture(std::uint32_t width, std::uint32_t height,
                                              CompositorTextureFormat format) {
        const CompositorTextureFormat actual = resolve_compositor_format(format);
        const TextureDesc desc{.width = width,
                               .height = height,
                               .filter = Filter::Nearest,
                               .render_target = true,
                               .format = (actual == CompositorTextureFormat::R8 ||
                                          actual == CompositorTextureFormat::R16f)
                                             ? TextureFormat::R8
                                             : TextureFormat::Rgba8};
        GLuint gl_tex = 0;
        gl_.gen_textures(1, &gl_tex);
        const TextureBindingGuard tex_guard(gl_);
        gl_.bind_texture(gl::kTexture2D, gl_tex);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMinFilter, static_cast<GLint>(gl::kNearest));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMagFilter, static_cast<GLint>(gl::kNearest));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapS, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureWrapT, static_cast<GLint>(gl::kClampToEdge));
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureBaseLevel, 0);
        gl_.tex_parameteri(gl::kTexture2D, gl::kTextureMaxLevel, 0);
        gl_.tex_image_2d(gl::kTexture2D, 0, static_cast<GLint>(compositor_gl_internal(actual)),
                         static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0,
                         compositor_gl_format(actual), compositor_gl_type(actual), nullptr);
        if (auto checked = check_errors("creating a compositor texture"); !checked) {
            gl_.delete_textures(1, &gl_tex);
            return checked.error();
        }
        Texture texture{.gl = gl_tex, .framebuffer = 0, .desc = desc};
        if (auto fbo = attach(texture); !fbo) {
            gl_.delete_textures(1, &gl_tex);
            return fbo.error();
        }
        gl_.bind_framebuffer(gl::kFramebuffer, texture.framebuffer);
        constexpr std::array<GLfloat, 4> kZero{0.0F, 0.0F, 0.0F, 0.0F};
        gl_.clear_bufferfv(gl::kColor, 0, kZero.data());
        gl_.bind_framebuffer(gl::kFramebuffer, 0);
        return texture;
    }

    void release_compositor_transients() {
        for (CompositorTransient& entry : compositor_transients_) {
            if (entry.texture.gl != 0) {
                if (in_frame_) {
                    pending_release_.push_back(std::exchange(entry.texture, Texture{}));
                } else {
                    delete_texture(std::exchange(entry.texture, Texture{}));
                }
            }
        }
        compositor_transients_.clear();
    }

    void forget_compositor_history(TextureId target) {
        const auto it = compositor_histories_.find(target);
        if (it == compositor_histories_.end()) {
            return;
        }
        for (auto& [name, entry] : it->second.entries) {
            for (Texture& buf : entry.buffers) {
                if (buf.gl != 0) {
                    if (in_frame_) {
                        pending_release_.push_back(std::exchange(buf, Texture{}));
                    } else {
                        delete_texture(std::exchange(buf, Texture{}));
                    }
                }
            }
        }
        compositor_histories_.erase(it);
    }

    Result<void> prepare_effects(const Scene3D& scene, TextureId target_id, std::uint32_t width,
                                 std::uint32_t height) {
        if (compositor_vertex_array_ == 0) {
            gl_.gen_vertex_arrays(1, &compositor_vertex_array_);
        }
        if (compositor_uniform_buffer_ == 0) {
            gl_.gen_buffers(1, &compositor_uniform_buffer_);
        }
        if (compositor_mrt_fbo_ == 0) {
            gl_.gen_framebuffers(1, &compositor_mrt_fbo_);
        }
        if (compositor_mesh_fbo_ == 0) {
            gl_.gen_framebuffers(1, &compositor_mesh_fbo_);
        }
        if (neutral_normal_ == 0) {
            constexpr std::array<std::uint8_t, 4> kNeutral{0, 0, 255, 255};
            auto made = create_gl_texture(
                {.width = 1, .height = 1, .filter = Filter::Nearest, .render_target = false},
                kNeutral);
            if (!made) {
                return made.error();
            }
            neutral_normal_ = made.value();
        }
        for (const MeshPass3D& pass : scene.mesh_passes) {
            if (pass.override_material.has_value() &&
                alpha_hashed(without_virtual_ground(*pass.override_material))) {
                if (auto program = hashed_mesh_program(); !program) {
                    return program.error();
                }
                break;
            }
        }
        const std::size_t tex_count = scene.effect_textures.size();
        compositor_transient_written_.assign(tex_count, false);
        if (compositor_transients_.size() > tex_count) {
            for (std::size_t i = tex_count; i < compositor_transients_.size(); ++i) {
                if (compositor_transients_[i].texture.gl != 0) {
                    pending_release_.push_back(
                        std::exchange(compositor_transients_[i].texture, Texture{}));
                }
            }
            compositor_transients_.resize(tex_count);
        } else if (compositor_transients_.size() < tex_count) {
            compositor_transients_.resize(tex_count);
        }
        const bool any_history = std::ranges::any_of(
            scene.effect_textures, [](const CompositorTextureDesc& desc) { return desc.history; });
        CompositorHistory* history = nullptr;
        if (any_history) {
            history = &compositor_histories_[target_id];
            for (auto it = history->entries.begin(); it != history->entries.end();) {
                const bool kept =
                    std::ranges::any_of(scene.effect_textures, [&](const CompositorTextureDesc& d) {
                        return d.history && d.name == it->first;
                    });
                if (!kept) {
                    for (Texture& buf : it->second.buffers) {
                        if (buf.gl != 0) {
                            pending_release_.push_back(std::exchange(buf, Texture{}));
                        }
                    }
                    it = history->entries.erase(it);
                } else {
                    ++it;
                }
            }
        } else {
            forget_compositor_history(target_id);
        }
        for (std::size_t i = 0; i < tex_count; ++i) {
            const CompositorTextureDesc& desc = scene.effect_textures[i];
            const std::array<std::uint32_t, 2> size =
                detail::compositor_texture_size(desc, width, height, width, height);
            if (desc.history) {
                if (compositor_transients_[i].texture.gl != 0) {
                    pending_release_.push_back(
                        std::exchange(compositor_transients_[i].texture, Texture{}));
                }
                CompositorHistoryEntry& entry = history->entries[desc.name];
                if (entry.buffers[0].gl == 0 || entry.width != size[0] || entry.height != size[1] ||
                    entry.format != desc.format) {
                    for (Texture& buf : entry.buffers) {
                        if (buf.gl != 0) {
                            pending_release_.push_back(std::exchange(buf, Texture{}));
                        }
                    }
                    auto b0 = create_compositor_texture(size[0], size[1], desc.format);
                    if (!b0) {
                        return b0.error();
                    }
                    auto b1 = create_compositor_texture(size[0], size[1], desc.format);
                    if (!b1) {
                        delete_texture(b0.value());
                        return b1.error();
                    }
                    entry.buffers = {b0.value(), b1.value()};
                    entry.width = size[0];
                    entry.height = size[1];
                    entry.format = desc.format;
                    entry.front = 0;
                }
            } else {
                CompositorTransient& entry = compositor_transients_[i];
                if (entry.texture.gl == 0 || entry.width != size[0] || entry.height != size[1] ||
                    entry.format != desc.format) {
                    if (entry.texture.gl != 0) {
                        pending_release_.push_back(std::exchange(entry.texture, Texture{}));
                    }
                    auto tex = create_compositor_texture(size[0], size[1], desc.format);
                    if (!tex) {
                        return tex.error();
                    }
                    entry.texture = tex.value();
                    entry.width = size[0];
                    entry.height = size[1];
                    entry.format = desc.format;
                }
            }
        }
        return {};
    }

    Result<void> ensure_compositor_screen_copy(const Texture& source) {
        if (compositor_screen_copy_.gl != 0 &&
            compositor_screen_copy_.desc.width == source.desc.width &&
            compositor_screen_copy_.desc.height == source.desc.height &&
            compositor_screen_copy_.desc.format == source.desc.format) {
            return {};
        }
        if (compositor_screen_copy_.gl != 0) {
            pending_release_.push_back(std::exchange(compositor_screen_copy_, Texture{}));
        }
        const TextureDesc desc{.width = source.desc.width,
                               .height = source.desc.height,
                               .filter = Filter::Linear,
                               .render_target = true,
                               .format = source.desc.format};
        auto gl = create_gl_texture(desc, {});
        if (!gl) {
            return gl.error();
        }
        compositor_screen_copy_ = Texture{.gl = gl.value(), .framebuffer = 0, .desc = desc};
        if (auto fbo = attach(compositor_screen_copy_); !fbo) {
            delete_texture(std::exchange(compositor_screen_copy_, Texture{}));
            return fbo.error();
        }
        return {};
    }

    Texture* compositor_named_read(const Scene3D& scene, std::size_t tex_idx) {
        const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
        if (desc.history) {
            const auto h_it = compositor_histories_.find(frame_.target);
            if (h_it == compositor_histories_.end()) {
                return nullptr;
            }
            const auto e_it = h_it->second.entries.find(desc.name);
            if (e_it == h_it->second.entries.end()) {
                return nullptr;
            }
            return &e_it->second.buffers.at(e_it->second.front);
        }
        if (tex_idx >= compositor_transients_.size() ||
            compositor_transients_[tex_idx].texture.gl == 0) {
            return nullptr;
        }
        return &compositor_transients_[tex_idx].texture;
    }

    Result<void> run_effects_at(const Scene3D& scene, EffectCallback point, Texture& screen_tex,
                                bool has_depth, const PreparedMeshes* prepared) {
        const std::vector<detail::EffectStep> steps = detail::ordered_effect_steps(scene);
        for (const detail::EffectStep& step : steps) {
            if (step.callback != point) {
                continue;
            }
            if (step.kind == detail::EffectStep::Kind::MeshPass) {
                run_mesh_pass(scene, step.index, prepared, screen_tex);
            } else {
                if (auto ran = run_effect_pass(scene, step.index, screen_tex, has_depth); !ran) {
                    return ran;
                }
            }
        }
        return {};
    }

    Result<void> run_effect_pass(const Scene3D& scene, std::size_t effect_index,
                                 Texture& screen_tex, bool has_depth) {
        const CompositorEffect3D& effect = scene.effects.at(effect_index);
        const auto shader_it = compositor_shaders_.find(effect.shader);
        if (shader_it == compositor_shaders_.end()) {
            return {};
        }
        GlCompositorShader& shader = shader_it->second;
        if (shader.compute) {
            if (!shader.warned_compute) {
                shader.warned_compute = true;
                log::warn("skipping compute compositor effect on OpenGL because OpenGL, OpenGL "
                          "ES, and WebGL 2 have no compute shaders",
                          {{"effect", effect_index}});
            }
            return {};
        }
        if (auto copied = ensure_compositor_screen_copy(screen_tex); !copied) {
            return copied;
        }
        const auto sw = static_cast<GLint>(screen_tex.desc.width);
        const auto sh = static_cast<GLint>(screen_tex.desc.height);
        gl_.bind_framebuffer(gl::kReadFramebuffer, screen_tex.framebuffer);
        gl_.bind_framebuffer(gl::kDrawFramebuffer, compositor_screen_copy_.framebuffer);
        gl_.blit_framebuffer(0, 0, sw, sh, 0, 0, sw, sh, gl::kColorBufferBit, gl::kNearest);

        std::uint32_t target_w = screen_tex.desc.width;
        std::uint32_t target_h = screen_tex.desc.height;
        if (effect.outputs[0] >= 0) {
            const auto tex_idx = static_cast<std::size_t>(effect.outputs[0]);
            const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
            const auto size = detail::compositor_texture_size(desc, frame_width_, frame_height_,
                                                              frame_width_, frame_height_);
            target_w = size[0];
            target_h = size[1];
        }

        const CompositorUniforms uniforms = detail::compositor_uniforms(
            scene, effect, screen_tex.desc.width, screen_tex.desc.height, false, has_depth,
            target_w, target_h);
        gl_.bind_buffer(gl::kUniformBuffer, compositor_uniform_buffer_);
        gl_.buffer_data(gl::kUniformBuffer, static_cast<GLsizeiptr>(sizeof(uniforms)), &uniforms,
                        gl::kStreamDraw);
        gl_.bind_buffer_range(gl::kUniformBuffer, kCompositorBinding, compositor_uniform_buffer_, 0,
                              static_cast<GLsizeiptr>(sizeof(uniforms)));

        gl_.bind_framebuffer(gl::kFramebuffer, compositor_mrt_fbo_);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, 0, 0);
        std::array<GLenum, kMaxCompositorOutputs> draw_buffers{};
        std::vector<CompositorHistoryEntry*> flip_history;
        std::vector<std::size_t> mark_written;
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            const std::int32_t out_target = effect.outputs.at(o);
            Texture* dst = nullptr;
            if (out_target == kCompositorOutputScreen) {
                dst = &screen_tex;
            } else {
                const auto tex_idx = static_cast<std::size_t>(out_target);
                const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                if (desc.history) {
                    CompositorHistoryEntry& entry =
                        compositor_histories_.at(frame_.target).entries.at(desc.name);
                    dst = &entry.buffers.at(1U - entry.front);
                    flip_history.push_back(&entry);
                } else {
                    dst = &compositor_transients_.at(tex_idx).texture;
                    mark_written.push_back(tex_idx);
                }
            }
            const GLenum attachment = gl::kColorAttachment0 + static_cast<GLenum>(o);
            gl_.framebuffer_texture_2d(gl::kFramebuffer, attachment, gl::kTexture2D, dst->gl, 0);
            draw_buffers.at(o) = attachment;
        }
        for (std::uint32_t o = effect.output_count; o < kMaxCompositorOutputs; ++o) {
            gl_.framebuffer_texture_2d(gl::kFramebuffer,
                                       gl::kColorAttachment0 + static_cast<GLenum>(o),
                                       gl::kTexture2D, 0, 0);
        }
        gl_.draw_buffers(static_cast<GLsizei>(effect.output_count), draw_buffers.data());
        const GLenum status = gl_.check_framebuffer_status(gl::kFramebuffer);
        if (status != gl::kFramebufferComplete) {
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                gl_.framebuffer_texture_2d(gl::kFramebuffer,
                                           gl::kColorAttachment0 + static_cast<GLenum>(o),
                                           gl::kTexture2D, 0, 0);
            }
            return make_error(ErrorCode::PlatformFailure,
                              "OpenGL compositor framebuffer incomplete: " + hex(status));
        }

        constexpr std::array<GLfloat, 4> kZero{0.0F, 0.0F, 0.0F, 0.0F};
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            if (effect.outputs.at(o) != kCompositorOutputScreen) {
                gl_.clear_bufferfv(gl::kColor, static_cast<GLint>(o), kZero.data());
            }
        }

        gl_.viewport(0, 0, static_cast<GLsizei>(target_w), static_cast<GLsizei>(target_h));
        gl_.disable(gl::kScissorTest);
        gl_.disable(gl::kBlend);
        gl_.disable(gl::kDepthTest);
        gl_.disable(gl::kCullFace);
        gl_.use_program(shader.program);
        gl_.bind_vertex_array(compositor_vertex_array_);

        const GLuint linear_sampler = sampler_for({.filter = Filter::Linear, .repeat = false});
        const GLuint nearest_sampler = sampler_for({.filter = Filter::Nearest, .repeat = false});
        gl_.active_texture(gl::kTexture0);
        gl_.bind_texture(gl::kTexture2D, compositor_screen_copy_.gl);
        gl_.bind_sampler(0, linear_sampler);
        gl_.active_texture(gl::kTexture0 + 1);
        gl_.bind_texture(gl::kTexture2D, has_depth ? depth_ : white_);
        gl_.bind_sampler(1, nearest_sampler);
        gl_.active_texture(gl::kTexture0 + 2);
        gl_.bind_texture(gl::kTexture2D, neutral_normal_);
        gl_.bind_sampler(2, nearest_sampler);
        for (std::size_t slot = 0; slot < kCompositorTextures; ++slot) {
            const auto unit = static_cast<GLuint>(3 + slot);
            gl_.active_texture(gl::kTexture0 + unit);
            const std::int32_t named = effect.named_textures.at(slot);
            if (named >= 0) {
                const auto tex_idx = static_cast<std::size_t>(named);
                const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                Texture* src = compositor_named_read(scene, tex_idx);
                gl_.bind_texture(gl::kTexture2D, src != nullptr ? src->gl : white_);
                gl_.bind_sampler(unit, desc.filter == CompositorFilter::Nearest ? nearest_sampler
                                                                                : linear_sampler);
            } else {
                const Unit tex_unit = binding(effect.textures.at(slot), false);
                gl_.bind_texture(gl::kTexture2D, tex_unit.texture);
                gl_.bind_sampler(unit, tex_unit.sampler);
            }
        }
        gl_.draw_arrays(gl::kTriangles, 0, 3);

        for (std::uint32_t unit = 0; unit < 3 + kCompositorTextures; ++unit) {
            gl_.active_texture(gl::kTexture0 + unit);
            gl_.bind_texture(gl::kTexture2D, 0);
            gl_.bind_sampler(unit, 0);
        }
        gl_.active_texture(gl::kTexture0);
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            gl_.framebuffer_texture_2d(gl::kFramebuffer,
                                       gl::kColorAttachment0 + static_cast<GLenum>(o),
                                       gl::kTexture2D, 0, 0);
        }
        gl_.bind_vertex_array(0);
        gl_.use_program(0);
        gl_.enable(gl::kBlend);
        for (CompositorHistoryEntry* entry : flip_history) {
            entry->front = static_cast<std::uint8_t>(1U - entry->front);
        }
        for (const std::size_t tex_idx : mark_written) {
            compositor_transient_written_.at(tex_idx) = true;
        }
        return {};
    }

    void run_mesh_pass(const Scene3D& scene, std::size_t pass_index, const PreparedMeshes* prepared,
                       Texture& screen_tex) {
        const MeshPass3D& pass = scene.mesh_passes.at(pass_index);
        Texture* dst = &screen_tex;
        CompositorHistoryEntry* flip_entry = nullptr;
        std::size_t target_tex_idx = 0;
        bool clear_now = pass.clear_output;
        Texture* history_src = nullptr;
        if (pass.output != kCompositorOutputScreen) {
            target_tex_idx = static_cast<std::size_t>(pass.output);
            const CompositorTextureDesc& desc = scene.effect_textures.at(target_tex_idx);
            if (desc.history) {
                CompositorHistoryEntry& entry =
                    compositor_histories_.at(frame_.target).entries.at(desc.name);
                dst = &entry.buffers.at(1U - entry.front);
                flip_entry = &entry;
                if (!clear_now) {
                    history_src = &entry.buffers.at(entry.front);
                }
            } else {
                dst = &compositor_transients_.at(target_tex_idx).texture;
                if (!compositor_transient_written_.at(target_tex_idx)) {
                    clear_now = true;
                }
            }
        }
        if (history_src != nullptr) {
            const auto w = static_cast<GLint>(dst->desc.width);
            const auto h = static_cast<GLint>(dst->desc.height);
            gl_.bind_framebuffer(gl::kReadFramebuffer, history_src->framebuffer);
            gl_.bind_framebuffer(gl::kDrawFramebuffer, dst->framebuffer);
            gl_.blit_framebuffer(0, 0, w, h, 0, 0, w, h, gl::kColorBufferBit, gl::kNearest);
        }
        gl_.bind_framebuffer(gl::kFramebuffer, compositor_mesh_fbo_);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D, dst->gl,
                                   0);
        const bool uses_depth = pass.depth_test || pass.depth_write;
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D,
                                   uses_depth ? depth_ : 0, 0);
        const GLenum attach0 = gl::kColorAttachment0;
        gl_.draw_buffers(1, &attach0);
        gl_.viewport(0, 0, static_cast<GLsizei>(dst->desc.width),
                     static_cast<GLsizei>(dst->desc.height));
        gl_.disable(gl::kScissorTest);
        if (clear_now) {
            const std::array<GLfloat, 4> clear{pass.clear_color.r, pass.clear_color.g,
                                               pass.clear_color.b, pass.clear_color.a};
            gl_.clear_bufferfv(gl::kColor, 0, clear.data());
        }

        const ShadowPlan* shadow_plan = shadow_plan_ ? &*shadow_plan_ : nullptr;
        if (prepared != nullptr && shadow_plan != nullptr && !mesh_draws_.empty()) {
            const Mat4 seen_from = multiply(scene.projection, scene.camera);
            std::vector<MeshDraw> matching;
            std::vector<MeshBatch> matching_batches;
            for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                const MeshDraw& draw = mesh_draws_[i];
                if (draw.shadows == ShadowCasting::ShadowsOnly ||
                    (draw.layers & pass.layer_mask) == 0) {
                    continue;
                }
                const bool source_blended = draw.material.transparency == Transparency::Alpha;
                if ((pass.queue == MeshPassQueue::Opaque && source_blended) ||
                    (pass.queue == MeshPassQueue::Transparent && !source_blended)) {
                    continue;
                }
                MeshDraw effective = draw;
                if (pass.override_material.has_value()) {
                    effective.material = without_virtual_ground(*pass.override_material);
                }
                if (pass.override_cull.has_value()) {
                    effective.material.cull = *pass.override_cull;
                }
                const Bounds& bounds = mesh_batches_[i].bounds;
                if (effective.material.shader == ShaderId::None &&
                    !box_in_view(multiply(seen_from, effective.transform), bounds.low,
                                 bounds.high)) {
                    continue;
                }
                MeshBatch batch = mesh_batches_[i];
                if (pass.override_material.has_value()) {
                    batch.program = 0;
                    batch.shadow_program = 0;
                    fill_mesh_batch(effective.material, batch);
                }
                matching.push_back(effective);
                matching_batches.push_back(batch);
            }
            if (!matching.empty()) {
                const std::vector<std::size_t> draw_order = detail::mesh_draw_order(
                    std::span<const MeshDraw>(matching), scene,
                    [&](std::size_t at) { return matching_batches[at].bounds; });
                if (mesh_pass_uniform_buffer_ == 0) {
                    gl_.gen_buffers(1, &mesh_pass_uniform_buffer_);
                }
                std::vector<std::uint8_t> bytes;
                const auto place = [&](const void* data, std::size_t size) {
                    const auto alignment = static_cast<std::size_t>(uniform_alignment_);
                    const std::size_t at = (bytes.size() + alignment - 1) / alignment * alignment;
                    bytes.resize(at + size);
                    if (size > 0) {
                        std::memcpy(bytes.data() + at, data, size);
                    }
                    return at;
                };
                MeshCameraUniforms camera = mesh_camera_uniforms(scene);
                camera.view_projection = multiply(kFlipY, camera.view_projection);
                const std::size_t camera_at = place(&camera, sizeof(camera));
                const auto lights = std::make_unique<MeshSceneUniforms>(mesh_scene_uniforms(scene));
                const std::size_t scene_at = place(lights.get(), sizeof(MeshSceneUniforms));
                const std::size_t shadows_at =
                    place(shadow_plan->uniforms.get(), sizeof(MeshShadowUniforms));
                std::vector<std::pair<std::size_t, std::size_t>> placed(matching.size());
                std::vector<std::size_t> games(matching.size());
                std::vector<MeshInstanceUniforms> instances(matching.size());
                std::vector<MeshSurfaceUniforms> surfaces(matching.size());
                for (std::size_t i = 0; i < matching.size(); ++i) {
                    instances[i] =
                        mesh_instance_uniforms(matching[i].transform, matching[i].material);
                    surfaces[i] = mesh_surface_uniforms(matching[i].material, matching[i].layers);
                    apply_mesh_srgb_flags(surfaces[i], matching[i].material,
                                          [this](TextureId id) { return texture_is_srgb(id); });
                    placed[i] = {place(&instances[i], sizeof(MeshInstanceUniforms)),
                                 place(&surfaces[i], sizeof(MeshSurfaceUniforms))};
                    if (matching[i].material.shader != ShaderId::None) {
                        const SpatialUniforms game = spatial_uniforms(
                            scene, matching[i].transform, matching[i].material, dst->desc.width,
                            dst->desc.height, matching[i].previous);
                        games[i] = place(&game, sizeof(game));
                    }
                }
                std::vector<GlInstanceRun> pass_runs =
                    plan_camera_runs(matching, matching_batches, surfaces, draw_order);
                if (instancing_allowed()) {
                    std::optional<std::size_t> max_offset;
                    pack_gl_instance_runs(pass_runs, draw_order, instances, bytes,
                                          static_cast<std::size_t>(uniform_alignment_), max_offset);
                    finalize_gl_instance_tail(bytes, max_offset);
                }
                gl_.bind_buffer(gl::kUniformBuffer, mesh_pass_uniform_buffer_);
                gl_.buffer_data(gl::kUniformBuffer, static_cast<GLsizeiptr>(bytes.size()),
                                bytes.data(), gl::kStreamDraw);
                gl_.bind_buffer_range(gl::kUniformBuffer, kCameraBinding, mesh_pass_uniform_buffer_,
                                      static_cast<GLintptr>(camera_at),
                                      static_cast<GLsizeiptr>(sizeof(MeshCameraUniforms)));
                gl_.bind_buffer_range(gl::kUniformBuffer, kSceneBinding, mesh_pass_uniform_buffer_,
                                      static_cast<GLintptr>(scene_at),
                                      static_cast<GLsizeiptr>(sizeof(MeshSceneUniforms)));
                gl_.bind_buffer_range(gl::kUniformBuffer, kShadowsBinding,
                                      mesh_pass_uniform_buffer_, static_cast<GLintptr>(shadows_at),
                                      static_cast<GLsizeiptr>(sizeof(MeshShadowUniforms)));
                if (pass.depth_test) {
                    gl_.enable(gl::kDepthTest);
                    gl_.depth_func(
                        gl_depth_compare(detail::reverse_z_depth_compare(pass.depth_compare)));
                } else if (pass.depth_write) {
                    gl_.enable(gl::kDepthTest);
                    gl_.depth_func(gl::kAlways);
                } else {
                    gl_.disable(gl::kDepthTest);
                }
                gl_.depth_mask(pass.depth_write ? gl::kTrue : gl::kFalse);
                gl_.front_face(gl::kCcw);
                GLuint used = 0;
                bind_mesh_env_textures(scene, *shadow_plan);
                draw_camera_runs(matching, matching_batches, draw_order, pass_runs, placed, games,
                                 mesh_pass_uniform_buffer_, true, used);
                unbind_mesh_env_textures();
                gl_.bind_vertex_array(0);
                gl_.use_program(0);
                gl_.depth_mask(gl::kTrue);
                gl_.disable(gl::kDepthTest);
                gl_.disable(gl::kCullFace);
                gl_.enable(gl::kBlend);
            }
        }
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kColorAttachment0, gl::kTexture2D, 0, 0);
        gl_.framebuffer_texture_2d(gl::kFramebuffer, gl::kDepthAttachment, gl::kTexture2D, 0, 0);
        if (flip_entry != nullptr) {
            flip_entry->front = static_cast<std::uint8_t>(1U - flip_entry->front);
        } else if (pass.output != kCompositorOutputScreen) {
            compositor_transient_written_.at(target_tex_idx) = true;
        }
    }

    Result<void> prepare_post(std::uint32_t width, std::uint32_t height, bool compile_program) {
        if (compile_program && post_program_ == 0) {
            auto program = link(shaders::kPostVertexGlsl, shaders::kPostFragmentGlsl,
                                kPostSamplerNames, "the post-processing shader");
            if (!program) {
                return program.error();
            }
            post_program_ = program.value();
            gl_.gen_vertex_arrays(1, &post_vertex_array_);
        }
        if (post_targets_.world.gl != 0 && post_targets_.world.desc.width == width &&
            post_targets_.world.desc.height == height) {
            if (compile_program && post_targets_.glow[0].gl == 0) {
                const auto made = [&](std::uint32_t w, std::uint32_t h,
                                      Texture& texture) -> Result<void> {
                    const TextureDesc desc{
                        .width = w, .height = h, .filter = Filter::Linear, .render_target = true};
                    auto gl = create_gl_texture(desc, {});
                    if (!gl) {
                        return gl.error();
                    }
                    texture = Texture{.gl = gl.value(), .framebuffer = 0, .desc = desc};
                    if (auto framebuffer = attach(texture); !framebuffer) {
                        return framebuffer.error();
                    }
                    return {};
                };
                const std::array<PostSize, kGlowLevels> sizes = glow_sizes(width, height);
                Result<void> ok{};
                for (std::size_t i = 0; i < kGlowLevels && ok; ++i) {
                    ok = made(sizes.at(i).width, sizes.at(i).height, post_targets_.glow.at(i));
                }
                if (!ok) {
                    release_post_targets();
                    return ok.error();
                }
            }
            return {};
        }
        release_post_targets();
        const auto made = [&](std::uint32_t w, std::uint32_t h, Texture& texture) -> Result<void> {
            const TextureDesc desc{
                .width = w, .height = h, .filter = Filter::Linear, .render_target = true};
            auto gl = create_gl_texture(desc, {});
            if (!gl) {
                return gl.error();
            }
            texture = Texture{.gl = gl.value(), .framebuffer = 0, .desc = desc};
            if (auto framebuffer = attach(texture); !framebuffer) {
                return framebuffer.error();
            }
            return {};
        };
        auto world = made(width, height, post_targets_.world);
        if (compile_program) {
            const std::array<PostSize, kGlowLevels> sizes = glow_sizes(width, height);
            for (std::size_t i = 0; i < kGlowLevels && world; ++i) {
                world = made(sizes.at(i).width, sizes.at(i).height, post_targets_.glow.at(i));
            }
        }
        if (!world) {
            release_post_targets();
            return world.error();
        }
        return {};
    }

    void release_post_targets() {
        const auto release = [this](Texture& texture) {
            if (texture.gl != 0) {
                pending_release_.push_back(std::exchange(texture, Texture{}));
            }
        };
        release(post_targets_.world);
        for (Texture& texture : post_targets_.glow) {
            release(texture);
        }
    }

    void draw_post(const PostProcess& post) {
        struct PostDraw {
            GLuint framebuffer = 0;
            PostSize size;
            std::array<GLuint, 3> textures{};
            std::size_t uniforms = 0;
        };
        std::vector<PostDraw> draws;
        uniform_bytes_.clear();
        const auto add = [&](const Texture& target, const PostUniforms& uniforms,
                             std::array<GLuint, 3> textures) {
            draws.push_back({.framebuffer = target.framebuffer,
                             .size = {target.desc.width, target.desc.height},
                             .textures = textures,
                             .uniforms = place_uniforms(&uniforms, sizeof(uniforms))});
        };
        if (post.glow) {
            for (std::size_t i = 0; i < kGlowLevels; ++i) {
                const Texture& target = post_targets_.glow.at(i);
                add(target,
                    post_uniforms(post, i == 0 ? PostPass::GlowFilter : PostPass::GlowDownsample,
                                  target.desc.width, target.desc.height),
                    {i == 0 ? post_targets_.world.gl : post_targets_.glow.at(i - 1).gl, white_,
                     white_});
            }
            for (std::size_t i = kGlowLevels - 1; i-- > 0;) {
                const Texture& target = post_targets_.glow.at(i);
                add(target,
                    post_uniforms(post, PostPass::GlowUpsample, target.desc.width,
                                  target.desc.height),
                    {post_targets_.glow.at(i + 1).gl, white_, white_});
            }
        }
        GLuint lut = white_;
        TextureDesc lut_desc{};
        if (post.adjustments && post.color_correction != TextureId::None) {
            const Texture& found = frame_lut_;
            lut = found.gl;
            lut_desc = found.desc;
        }
        const Texture frame{.gl = 0,
                            .framebuffer = frame_framebuffer_,
                            .desc = {.width = frame_width_, .height = frame_height_}};
        add(frame,
            post_uniforms(post, PostPass::Post, frame_width_, frame_height_, lut_desc.width,
                          lut_desc.height),
            {post_targets_.world.gl, post.glow ? post_targets_.glow[0].gl : white_, lut});

        upload_uniforms();
        gl_.disable(gl::kBlend);
        gl_.use_program(post_program_);
        gl_.bind_vertex_array(post_vertex_array_);
        const GLuint sampler = sampler_for({.filter = Filter::Linear, .repeat = false});
        for (const PostDraw& draw : draws) {
            gl_.bind_framebuffer(gl::kFramebuffer, draw.framebuffer);
            gl_.viewport(0, 0, static_cast<GLsizei>(draw.size.width),
                         static_cast<GLsizei>(draw.size.height));
            gl_.bind_buffer_range(gl::kUniformBuffer, kPostBinding, uniform_buffer_,
                                  static_cast<GLintptr>(draw.uniforms),
                                  static_cast<GLsizeiptr>(sizeof(PostUniforms)));
            for (std::size_t unit = 0; unit < draw.textures.size(); ++unit) {
                gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(unit));
                gl_.bind_texture(gl::kTexture2D, draw.textures.at(unit));
                gl_.bind_sampler(static_cast<GLuint>(unit), sampler);
            }
            gl_.draw_arrays(gl::kTriangles, 0, 3);
        }
        for (std::size_t unit = 0; unit < 3; ++unit) {
            gl_.active_texture(gl::kTexture0 + static_cast<GLenum>(unit));
            gl_.bind_texture(gl::kTexture2D, 0);
            gl_.bind_sampler(static_cast<GLuint>(unit), 0);
        }
        gl_.active_texture(gl::kTexture0);
        gl_.bind_vertex_array(0);
        gl_.use_program(0);
        gl_.enable(gl::kBlend);
    }

    void finish_frame() {
        vertices_.clear();
        batches_.clear();
        mesh_draws_.clear();
        mesh_batches_.clear();
        shadow_plan_.reset();
        radiance_prepared_ = false;
        radiance_draws_ = false;
        if (!pending_release_.empty() || !pending_programs_.empty() || !pending_meshes_.empty() ||
            !pending_cluster_meshes_.empty() || !frame_cluster_batches_.empty()) {
            make_current();
            release_pending();
        }
    }

    void release_pending() {
        for (const Texture& texture : pending_release_) {
            delete_texture(texture);
        }
        pending_release_.clear();
        for (const GLuint program : pending_programs_) {
            gl_.delete_program(program);
        }
        pending_programs_.clear();
        for (const GlMesh& mesh : pending_meshes_) {
            delete_mesh(mesh);
        }
        pending_meshes_.clear();
        for (const GLuint buffer : pending_cluster_meshes_) {
            gl_.delete_buffers(1, &buffer);
        }
        pending_cluster_meshes_.clear();
        for (const GlClusterBatch& batch : frame_cluster_batches_) {
            gl_.delete_vertex_arrays(1, &batch.vertex_array);
            gl_.delete_buffers(1, &batch.indices);
        }
        frame_cluster_batches_.clear();
    }

    SDL_Window* window_;
    bool presents_;
    bool owns_video_;
    std::vector<GlApi> apis_;
    SDL_GLContext context_ = nullptr;
    GlApi api_ = GlApi::Es;
    Gl gl_;
    std::string renderer_;
    std::string version_;
    GLint max_texture_size_ = 0;
    float max_anisotropy_ = 1.0F;
    std::array<bool, 6> sampled_{true, false, false, true, true, false};
    GLint uniform_alignment_ = 256;
    GLint max_uniform_block_size_ = 16384;
    std::array<GLuint, 2> programs_{};
    mutable std::map<SamplerKey, GLuint> samplers_;
    GLuint white_ = 0;
    GLuint vertex_buffer_ = 0;
    GLuint uniform_buffer_ = 0;
    GLuint vertex_array_ = 0;
    std::unordered_map<TextureId, Texture> textures_;
    std::uint32_t next_texture_ = 1;
    std::vector<Texture> pending_release_;
    std::unordered_map<ShaderId, GLuint> game_programs_;
    std::unordered_map<ShaderId, GLuint> spatial_programs_;
    struct GlCompositorShader {
        GLuint program = 0;
        std::uint8_t outputs = 1;
        bool compute = false;
        bool warned_compute = false;
    };
    struct CompositorTransient {
        Texture texture;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        CompositorTextureFormat format = CompositorTextureFormat::Rgba16f;
    };
    struct CompositorHistoryEntry {
        std::array<Texture, 2> buffers{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        CompositorTextureFormat format = CompositorTextureFormat::Rgba16f;
        std::uint8_t front = 0;
    };
    struct CompositorHistory {
        std::unordered_map<std::string, CompositorHistoryEntry> entries;
    };
    std::unordered_map<ShaderId, GlCompositorShader> compositor_shaders_;
    std::vector<CompositorTransient> compositor_transients_;
    std::vector<bool> compositor_transient_written_;
    std::unordered_map<TextureId, CompositorHistory> compositor_histories_;
    Texture compositor_screen_copy_;
    GLuint neutral_normal_ = 0;
    GLuint compositor_mrt_fbo_ = 0;
    GLuint compositor_mesh_fbo_ = 0;
    GLuint compositor_vertex_array_ = 0;
    GLuint compositor_uniform_buffer_ = 0;
    GLuint mesh_uniform_buffer_ = 0;
    GLuint mesh_pass_uniform_buffer_ = 0;
    bool compositor_formats_probed_ = false;
    std::array<bool, 5> compositor_formats_renderable_{};
    std::array<bool, 5> compositor_format_warned_{};
    std::unordered_map<ShaderId, GLuint> spatial_shadow_programs_;
    std::uint32_t next_shader_ = 1;
    std::vector<GLuint> pending_programs_;
    std::unordered_map<MeshId, GlMesh> meshes_;
    std::uint32_t next_mesh_ = 1;
    std::vector<GlMesh> pending_meshes_;
    std::unordered_map<ClusterMeshId, GlClusterMesh> cluster_meshes_;
    std::unordered_map<ClusterMeshId, bool> cluster_feedback_seen_;
    std::uint32_t next_cluster_mesh_ = 1;
    std::vector<GLuint> pending_cluster_meshes_;
    std::vector<GlClusterBatch> frame_cluster_batches_;
    GLuint mesh_program_ = 0;
    GLuint depth_ = 0;
    std::optional<ShadowPlan> shadow_plan_;
    std::array<GlShadowAtlas, 2> shadow_atlases_{};
    GlShadowAtlas no_shadows_;
    GLuint shadow_program_ = 0;
    GLuint hashed_mesh_program_ = 0;
    GLuint hashed_shadow_program_ = 0;
    GLuint instanced_mesh_program_ = 0;
    GLuint instanced_hashed_mesh_program_ = 0;
    GLuint instanced_shadow_program_ = 0;
    GLuint instanced_hashed_shadow_program_ = 0;
    bool instanced_mesh_failed_ = false;
    bool instanced_hashed_mesh_failed_ = false;
    bool instanced_shadow_failed_ = false;
    bool instanced_hashed_shadow_failed_ = false;
    GLuint shadow_sampler_ = 0;
    GLuint shadow_framebuffer_ = 0;
    std::uint32_t depth_width_ = 0;
    std::uint32_t depth_height_ = 0;
    detail::CpuParticles particles_;
    std::vector<Vertex2D> particle_vertices_;
    Texture present_;
    struct PostTargets {
        Texture world;
        std::array<Texture, kGlowLevels> glow{};
    };
    PostTargets post_targets_;
    GLuint post_program_ = 0;
    GLuint post_vertex_array_ = 0;
    struct YuvPlane {
        GLuint gl = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        TextureFormat format = TextureFormat::R8;
    };
    GLuint yuv_program_ = 0;
    GLuint yuv_vertex_array_ = 0;
    GLuint yuv_uniform_buffer_ = 0;
    std::array<YuvPlane, 3> yuv_planes_{};
    GLuint yuv_mip_program_ = 0;
    GLuint yuv_publish_fbo_ = 0;
    YuvMipScratch yuv_mip_base_{};
    std::array<YuvMipScratch, 2> yuv_mip_scratch_{};
    bool yuv_mip_rgba32f_probed_ = false;
    bool yuv_mip_rgba32f_ = false;
    std::vector<std::uint8_t> yuv_pack_;
    GLuint sky_program_ = 0;
    GLuint sky_vertex_array_ = 0;
    struct RadianceCubes {
        GLuint raw = 0;
        GLuint filtered = 0;
        std::uint32_t size = 0;
        std::optional<RadianceKey> key;
    };
    RadianceCubes radiance_;
    GLuint radiance_program_ = 0;
    GLuint radiance_sampler_ = 0;
    GLuint radiance_framebuffer_ = 0;
    GLuint no_radiance_ = 0;
    bool radiance_prepared_ = false;
    bool radiance_draws_ = false;

    bool in_frame_ = false;
    Frame frame_;
    Texture frame_lut_{};
    GLuint frame_framebuffer_ = 0;
    GLuint scene_framebuffer_ = 0;
    std::uint32_t frame_width_ = 0;
    std::uint32_t frame_height_ = 0;
    std::vector<Vertex2D> vertices_;
    std::vector<Batch> batches_;
    std::vector<MeshDraw> mesh_draws_;
    std::vector<MeshBatch> mesh_batches_;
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
        std::vector<Mat4> transforms;
        std::vector<Mat4> previous;
        bool dirty_uv = false;
    };
    std::unordered_map<MaterialId, StoredMaterial> materials_;
    std::uint32_t next_material_ = 1;
    std::unordered_map<MeshInstanceId, PersistentInstance> instances_;
    std::uint32_t next_instance_ = 1;
    detail::SlotAllocator persistent_slots_;
    std::uint64_t texture_epoch_ = 1;
    bool break_batch_ = false;
    std::vector<std::uint8_t> uniform_bytes_;
    VsyncMode vsync_ = VsyncMode::Enabled;
    Stats stats_;
};

}

bool gl_library_loads() {
    if (auto started = init_video(); !started) {
        return false;
    }
    const bool loads = SDL_GL_LoadLibrary(nullptr);
    if (loads) {
        SDL_GL_UnloadLibrary();
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return loads;
}

Result<std::unique_ptr<RenderDevice>> create_gl_device(const DeviceOptions& options) {
    SDL_Window* window = options.window;
    const bool presents = window != nullptr;
    if (presents && (SDL_GetWindowFlags(window) & SDL_WINDOW_OPENGL) == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "the window wasn't made for OpenGL; create it with SDL_WINDOW_OPENGL");
    }
    std::vector<GlApi> apis = gl_apis(options.driver);
    if (!presents) {
        if (auto started = init_video(); !started) {
            return started.error();
        }
        request_gl_context(apis.front());
        window = SDL_CreateWindow("SlashEngine", 1, 1, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (window == nullptr) {
            Error error = sdl_error("OpenGL doesn't work here");
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return error;
        }
    }
    auto device = std::make_unique<GlDevice>(window, presents, !presents, std::move(apis));
    if (auto ready = device->init(); !ready) {
        return ready.error();
    }
    log::info("render device created", {{"backend", backend_name(device->backend())},
                                        {"renderer", device->renderer()},
                                        {"version", device->version()},
                                        {"window", presents}});
    return std::unique_ptr<RenderDevice>(std::move(device));
}

#ifdef SLASH_RENDER_TEST_HOOKS
void reset_gl_instancing_counters_for_test() noexcept {
    g_gl_instancing_counters = {};
}

GlInstancingCounters gl_instancing_counters_for_test() noexcept {
    return g_gl_instancing_counters;
}

void set_gl_instancing_disabled_for_test(bool disabled) noexcept {
    g_gl_instancing_disabled = disabled;
}

bool gl_instancing_disabled_for_test() noexcept {
    return g_gl_instancing_disabled;
}

void set_gl_instancing_program_fail_for_test(bool fail) noexcept {
    g_gl_instancing_program_fail = fail;
}

bool gl_instancing_program_fail_for_test() noexcept {
    return g_gl_instancing_program_fail;
}
#endif

}
