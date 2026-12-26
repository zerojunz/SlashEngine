// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "slash/shader_compiler/shader_compiler.hpp"

#include "slash/render/compositor.hpp"

#include <SPIRV/GlslangToSpv.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <initializer_list>
#include <mutex>
#include <span>
#include <spirv-tools/libspirv.hpp>
#include <spirv-tools/optimizer.hpp>
#include <spirv_glsl.hpp>
#include <spirv_msl.hpp>
#include <src/tint/api/tint.h>
#include <src/tint/lang/core/ir/module.h>
#include <src/tint/lang/spirv/reader/reader.h>
#include <src/tint/lang/wgsl/writer/writer.h>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::shader_compiler {

namespace detail {
extern const unsigned char kCanvasHlsl[];
extern const std::size_t kCanvasHlsl_size;
extern const unsigned char kMeshHlsl[];
extern const std::size_t kMeshHlsl_size;
extern const unsigned char kTonemapHlsl[];
extern const std::size_t kTonemapHlsl_size;
extern const unsigned char kShadowHlsl[];
extern const std::size_t kShadowHlsl_size;
extern const unsigned char kTextureGraphCommonHlsl[];
extern const std::size_t kTextureGraphCommonHlsl_size;
extern const unsigned char kTextureGraphOpsHlsl[];
extern const std::size_t kTextureGraphOpsHlsl_size;
extern const unsigned char kFastNoiseLiteHlsl[];
extern const std::size_t kFastNoiseLiteHlsl_size;
}

namespace {

constexpr std::string_view kWrapperName = "slash-wrapper";

struct ForbiddenHit {
    std::string token;
    std::size_t line = 1;
};

struct Scan {
    bool fragment = false;
    bool compute = false;
    bool vertex = false;
    bool light = false;
    bool normal_map = false;
    bool specular = false;
    bool alpha = false;
    bool alpha_scissor = false;
    std::uint8_t compositor_outputs = 1;
    std::vector<ForbiddenHit> compute_forbidden;
};

bool forbidden_in_compute(std::string_view token) {
    if (token == "groupshared" || token == "discard" || token == "clip" || token == "ddx" ||
        token == "ddx_coarse" || token == "ddx_fine" || token == "ddy" || token == "ddy_coarse" ||
        token == "ddy_fine" || token == "fwidth") {
        return true;
    }
    return token.starts_with("GroupMemoryBarrier") || token.starts_with("AllMemoryBarrier") ||
           token.starts_with("DeviceMemoryBarrier") || token.starts_with("Interlocked");
}

Scan scan(std::string_view code) {
    Scan out;
    std::vector<std::string> tokens;
    std::vector<int> depths;
    std::vector<std::size_t> lines;
    std::size_t line = 1;
    int depth = 0;
    std::size_t i = 0;
    while (i < code.size()) {
        const char c = code[i];
        if (c == '\n') {
            ++line;
            ++i;
        } else if (c == '/' && i + 1 < code.size() && code[i + 1] == '/') {
            while (i < code.size() && code[i] != '\n') {
                ++i;
            }
        } else if (c == '/' && i + 1 < code.size() && code[i + 1] == '*') {
            const std::size_t end = code.find("*/", i + 2);
            const std::size_t stop = end == std::string_view::npos ? code.size() : end + 2;
            for (std::size_t k = i; k < stop; ++k) {
                if (code[k] == '\n') {
                    ++line;
                }
            }
            i = stop;
        } else if (c == '"') {
            ++i;
            while (i < code.size() && code[i] != '"' && code[i] != '\n') {
                i += code[i] == '\\' ? std::size_t{2} : std::size_t{1};
            }
            ++i;
        } else if (std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_') {
            const std::size_t start = i;
            while (i < code.size() &&
                   (std::isalnum(static_cast<unsigned char>(code[i])) != 0 || code[i] == '_')) {
                ++i;
            }
            tokens.emplace_back(code.substr(start, i - start));
            depths.push_back(depth);
            lines.push_back(line);
        } else {
            if (c == '{') {
                ++depth;
            } else if (c == '}') {
                --depth;
            }
            if (std::isspace(static_cast<unsigned char>(c)) == 0) {
                tokens.emplace_back(1, c);
                depths.push_back(depth);
                lines.push_back(line);
            }
            ++i;
        }
    }
    for (std::size_t k = 0; k < tokens.size(); ++k) {
        const std::string& token = tokens[k];
        const bool defined = depths[k] == 0 && k + 1 < tokens.size() && tokens[k + 1] == "(";
        if (token == "fragment" && defined) {
            out.fragment = true;
        } else if (token == "compute" && defined) {
            out.compute = true;
        } else if (token == "vertex" && defined) {
            out.vertex = true;
        } else if (token == "light" && defined) {
            out.light = true;
        } else if (token == "NORMAL_MAP") {
            out.normal_map = true;
        } else if (token == "SPECULAR_SHININESS") {
            out.specular = true;
        } else if (token == "ALPHA") {
            out.alpha = true;
        } else if (token == "ALPHA_SCISSOR_THRESHOLD") {
            out.alpha_scissor = true;
        } else if (token == "COLOR1") {
            out.compositor_outputs = std::max<std::uint8_t>(out.compositor_outputs, 2);
        } else if (token == "COLOR2") {
            out.compositor_outputs = std::max<std::uint8_t>(out.compositor_outputs, 3);
        } else if (token == "COLOR3") {
            out.compositor_outputs = std::max<std::uint8_t>(out.compositor_outputs, 4);
        }
        if (forbidden_in_compute(token)) {
            out.compute_forbidden.push_back({.token = token, .line = lines[k]});
        }
    }
    return out;
}

std::string_view canvas_hlsl() {
    return {reinterpret_cast<const char*>(detail::kCanvasHlsl), detail::kCanvasHlsl_size};
}

std::string mesh_hlsl() {
    std::string out(reinterpret_cast<const char*>(detail::kMeshHlsl), detail::kMeshHlsl_size);
    const std::string include = "#include \"tonemap.hlsl\"\n";
    const std::size_t at = out.find(include);
    if (at != std::string::npos) {
        out.replace(at, include.size(),
                    std::string_view(reinterpret_cast<const char*>(detail::kTonemapHlsl),
                                     detail::kTonemapHlsl_size));
    }
    return out;
}

constexpr std::array<std::string_view, 5> kSwizzles{"", ".x", ".xy", ".xyz", ""};

bool reads_wind(const render::ShaderSource& source) {
    return source.code.find("WIND") != std::string::npos;
}
constexpr std::array<std::string_view, 5> kTypes{"", "float", "float2", "float3", "float4"};

std::string declarations(const render::ShaderSource& source) {
    std::string out = "Texture2D<float4> TEXTURE : register(t0, space2);\n"
                      "SamplerState TEXTURE_sampler : register(s0, space2);\n";
    for (const auto& param : source.params) {
        if (param.components == 0) {
            const std::string slot = std::to_string(param.slot);
            out += "Texture2D<float4> " + param.name + " : register(t" + slot + ", space2);\n";
            out += "SamplerState " + param.name + "_sampler : register(s" + slot + ", space2);\n";
        } else {
            out += "static " + std::string(kTypes.at(param.components)) + " " + param.name + ";\n";
        }
    }
    out += "static float2 VERTEX;\n"
           "static float2 UV;\n"
           "static float4 COLOR;\n"
           "static float TIME;\n"
           "static float2 TEXTURE_PIXEL_SIZE;\n"
           "static float4 FRAGCOORD;\n"
           "static float3 NORMAL_MAP;\n"
           "static float4 SPECULAR_SHININESS;\n"
           "static const float PI = 3.14159265358979323846;\n"
           "static const float TAU = 6.28318530717958647692;\n"
           "static const float E = 2.71828182845904523536;\n"
           "#define texture(t, uv) ((t).SampleLevel(t##_sampler, (uv), 0.0))\n";
    if (reads_wind(source)) {
        out += "static float2 WIND;\n";
    }
    return out;
}

std::string load_params(const render::ShaderSource& source, std::string_view constants,
                        std::string_view texel) {
    std::string out;
    for (const auto& param : source.params) {
        if (param.components != 0) {
            out += "    " + param.name + " = " + std::string(constants) + "[" +
                   std::to_string(param.slot) + "]" + std::string(kSwizzles.at(param.components)) +
                   ";\n";
        }
    }
    out += "    TIME = " + std::string(constants) + "[" +
           std::to_string(render::kShaderTimeConstant) + "].x;\n";
    if (reads_wind(source)) {
        out += "    WIND = " + std::string(constants) + "[" +
               std::to_string(render::kShaderWindConstant) + "]" +
               (source.type == render::ShaderType::Spatial ? ".xyz" : ".xy") + ";\n";
    }
    if (!texel.empty()) {
        out += "    TEXTURE_PIXEL_SIZE = " + std::string(texel) + ".xy;\n";
    }
    return out;
}

struct Parts {
    std::string before;
    std::string after;
};

Parts gpu_parts(const render::ShaderSource& source, const Scan& found) {
    Parts parts;
    parts.before = std::string(canvas_hlsl());
    parts.before += "\n// The game's shader, as a canvas material's (tools/shader_compiler).\n"
                    "cbuffer VertexProgram : register(b1, space1) {\n"
                    "    float4 vertex_constants[32];\n"
                    "    float4 vertex_texel;\n"
                    "};\n";
    parts.before += declarations(source);
    parts.after = "\nVertexOutput vs_main(VertexInput input) {\n";
    parts.after += load_params(source, "vertex_constants", "vertex_texel");
    parts.after += "    VERTEX = input.position;\n"
                   "    UV = input.uv;\n"
                   "    COLOR = input.color;\n";
    if (found.vertex) {
        parts.after += "    vertex();\n";
    }
    parts.after += "    VertexOutput output;\n"
                   "    output.position = mul(view_projection, float4(VERTEX, 0.0, 1.0));\n"
                   "    output.uv = UV;\n"
                   "    output.color = COLOR;\n"
                   "    output.world = VERTEX;\n"
                   "    return output;\n"
                   "}\n\n"
                   "float4 fs_main(VertexOutput input) : SV_Target0 {\n"
                   "    CanvasPixel pixel = canvas_pixel(input);\n";
    parts.after += load_params(source, "constants", "texel");
    parts.after += "    UV = input.uv;\n"
                   "    FRAGCOORD = float4(input.position.xy, 0.0, 1.0);\n"
                   "    COLOR = texture(TEXTURE, UV) * input.color;\n"
                   "    bool normal_used = (shading.w & 1) != 0;\n"
                   "    NORMAL_MAP = float3(0.5, 0.5, 1.0);\n"
                   "    if (normal_used) {\n"
                   "        NORMAL_MAP = normal_map.SampleLevel(normal_sampler, UV, 0.0).rgb;\n"
                   "    }\n"
                   "    bool shine_used = (shading.w & 2) != 0;\n"
                   "    SPECULAR_SHININESS = specular_map.SampleLevel(specular_sampler, UV, 0.0) * "
                   "specular;\n";
    if (found.fragment) {
        parts.after += "    fragment();\n";
    }
    parts.after += std::string("    return shade_canvas_pixel(pixel, COLOR, NORMAL_MAP, ") +
                   (found.normal_map ? "true" : "normal_used") + ", SPECULAR_SHININESS, " +
                   (found.specular ? "true" : "shine_used") + ");\n}\n";
    return parts;
}

std::string cpu_uniforms() {
    return "cbuffer Params : register(b0, space3) {\n"
           "    float4 constants[32];\n"
           "    float4 texel;\n"
           "};\n";
}

Parts cpu_vertex_parts(const render::ShaderSource& source) {
    Parts parts;
    parts.before = cpu_uniforms() + declarations(source);
    parts.after = "\nstruct CpuVertex {\n"
                  "    [[vk::location(0)]] float2 vertex : TEXCOORD0;\n"
                  "    [[vk::location(1)]] float2 uv : TEXCOORD1;\n"
                  "    [[vk::location(2)]] float4 color : TEXCOORD2;\n"
                  "};\n\n"
                  "CpuVertex cpu_vertex(CpuVertex input) {\n";
    parts.after += load_params(source, "constants", "texel");
    parts.after += "    VERTEX = input.vertex;\n"
                   "    UV = input.uv;\n"
                   "    COLOR = input.color;\n"
                   "    vertex();\n"
                   "    CpuVertex output;\n"
                   "    output.vertex = VERTEX;\n"
                   "    output.uv = UV;\n"
                   "    output.color = COLOR;\n"
                   "    return output;\n"
                   "}\n";
    return parts;
}

Parts cpu_fragment_parts(const render::ShaderSource& source, const Scan& found) {
    Parts parts;
    parts.before = cpu_uniforms() + declarations(source);
    parts.after = "\nstruct CpuPixel {\n"
                  "    [[vk::location(1)]] float2 uv : TEXCOORD1;\n"
                  "    [[vk::location(2)]] float4 color : TEXCOORD2;\n"
                  "    [[vk::location(3)]] float2 frag_coord : TEXCOORD3;\n"
                  "    [[vk::location(4)]] float4 texture_color : TEXCOORD4;\n"
                  "    [[vk::location(5)]] float4 normal_texel : TEXCOORD5;\n"
                  "    [[vk::location(6)]] float4 specular : TEXCOORD6;\n"
                  "};\n\n"
                  "struct CpuColors {\n"
                  "    [[vk::location(0)]] float4 color : SV_Target0;\n"
                  "    [[vk::location(1)]] float4 normal_map : SV_Target1;\n"
                  "    [[vk::location(2)]] float4 specular : SV_Target2;\n"
                  "};\n\n"
                  "CpuColors cpu_fragment(CpuPixel input) {\n";
    parts.after += load_params(source, "constants", "texel");
    parts.after += "    UV = input.uv;\n"
                   "    FRAGCOORD = float4(input.frag_coord, 0.0, 1.0);\n"
                   "    COLOR = input.texture_color * input.color;\n"
                   "    NORMAL_MAP = input.normal_texel.rgb;\n"
                   "    SPECULAR_SHININESS = input.specular;\n";
    if (found.fragment) {
        parts.after += "    fragment();\n";
    }
    parts.after += "    CpuColors output;\n"
                   "    output.color = COLOR;\n"
                   "    output.normal_map = float4(NORMAL_MAP, 1.0);\n"
                   "    output.specular = SPECULAR_SHININESS;\n"
                   "    return output;\n"
                   "}\n";
    return parts;
}

enum class MeshStage : std::uint8_t { Compatibility, Clustered, NormalRoughness, Motion, Shadow };

enum class MeshTarget : std::uint8_t { Other, Msl, Wgsl, Glsl };

struct SpatialBindings {
    std::string_view uniforms;
    std::string_view texture_space;
    bool vertex = false;
};

constexpr SpatialBindings kVertexBindings{
    .uniforms = "b2, space1", .texture_space = "space0", .vertex = true};
constexpr SpatialBindings kWgslVertexBindings{
    .uniforms = "b2, space1", .texture_space = "space2", .vertex = true};
constexpr SpatialBindings kMeshFragmentBindings{.uniforms = "b3, space3",
                                                .texture_space = "space2"};
constexpr SpatialBindings kShadowFragmentBindings{.uniforms = "b1, space3",
                                                  .texture_space = "space2"};
constexpr SpatialBindings kCpuFragmentBindings{.uniforms = "b0, space3", .texture_space = "space2"};
constexpr SpatialBindings kCpuVertexBindings{
    .uniforms = "b0, space3", .texture_space = "space2", .vertex = true};

std::string spatial_declarations(const render::ShaderSource& source, const Scan& found,
                                 const SpatialBindings& bindings) {
    std::string out = "cbuffer GameMaterial : register(" + std::string(bindings.uniforms) +
                      ") {\n"
                      "    float4 game_constants[32];\n"
                      "    float4x4 game_model;\n"
                      "    float4x4 game_view;\n"
                      "    float4x4 game_inv_view;\n"
                      "    float4x4 game_projection;\n"
                      "    float4x4 game_inv_projection;\n"
                      "    float4 game_viewport;\n"
                      "    float4x4 game_normal_model;\n"
                      "    float4x4 game_previous_model;\n"
                      "};\n"
                      "float4 game_texel(float4 texel, bool srgb) {\n"
                      "    // A polynomial approximation of sRGB to linear, as tonemap.hlsl's.\n"
                      "    float3 c = texel.rgb;\n"
                      "    float3 linear_color = c * (c * (c * 0.305306011 + 0.682171111) + "
                      "0.012522878);\n"
                      "    return srgb ? float4(linear_color, texel.a) : texel;\n"
                      "}\n";
    for (const auto& param : source.params) {
        if (param.components == 0) {
            const std::string at =
                std::to_string(param.slot) + ", " + std::string(bindings.texture_space);
            out += "Texture2D<float4> " + param.name + " : register(t" + at + ");\n";
            out += "SamplerState " + param.name + "_sampler : register(s" + at + ");\n";
            out += "static const bool " + param.name +
                   "_srgb = " + (param.source_color ? "true" : "false") + ";\n";
        } else {
            out += "static " + std::string(kTypes.at(param.components)) + " " + param.name + ";\n";
        }
    }
    out += "static float3 VERTEX;\n"
           "static float3 NORMAL;\n"
           "static float3 TANGENT;\n"
           "static float3 BINORMAL;\n"
           "static float3 VIEW;\n"
           "static float2 UV;\n"
           "static float2 UV2;\n"
           "static float4 COLOR;\n"
           "static float4 FRAGCOORD;\n"
           "static float2 SCREEN_UV;\n"
           "static bool FRONT_FACING;\n"
           "static float TIME;\n"
           "static float4x4 MODEL_MATRIX;\n"
           "static float3x3 MODEL_NORMAL_MATRIX;\n"
           "static float4x4 VIEW_MATRIX;\n"
           "static float4x4 INV_VIEW_MATRIX;\n"
           "static float4x4 PROJECTION_MATRIX;\n"
           "static float4x4 INV_PROJECTION_MATRIX;\n"
           "static float4x4 MODELVIEW_MATRIX;\n"
           "static float3x3 MODELVIEW_NORMAL_MATRIX;\n"
           "static float3 CAMERA_POSITION_WORLD;\n"
           "static float3 CAMERA_DIRECTION_WORLD;\n"
           "static float3 NODE_POSITION_WORLD;\n"
           "static float3 NODE_POSITION_VIEW;\n"
           "static float2 VIEWPORT_SIZE;\n"
           "static float3 ALBEDO;\n"
           "static float ALPHA;\n"
           "static float METALLIC;\n"
           "static float ROUGHNESS;\n"
           "static float SPECULAR;\n"
           "static float3 EMISSION;\n"
           "static float AO;\n"
           "static float AO_LIGHT_AFFECT;\n"
           "static float3 NORMAL_MAP;\n"
           "static float NORMAL_MAP_DEPTH;\n"
           "static float ALPHA_SCISSOR_THRESHOLD;\n"
           "static float game_specular;\n";
    if (reads_wind(source)) {
        out += "static float3 WIND;\n";
    }
    if (found.light) {
        out += "static float3 LIGHT;\n"
               "static float3 LIGHT_COLOR;\n"
               "static bool LIGHT_IS_DIRECTIONAL;\n"
               "static float ATTENUATION;\n"
               "static float SPECULAR_AMOUNT;\n"
               "static float3 BACKLIGHT;\n"
               "static float3 DIFFUSE_LIGHT;\n"
               "static float3 SPECULAR_LIGHT;\n"
               "static float3 game_albedo;\n";
    }
    out += "static const float PI = 3.14159265358979323846;\n"
           "static const float TAU = 6.28318530717958647692;\n"
           "static const float E = 2.71828182845904523536;\n";
    out += bindings.vertex
               ? "#define texture(t, uv) game_texel((t).SampleLevel(t##_sampler, (uv), 0.0), "
                 "t##_srgb)\n"
               : "#define texture(t, uv) game_texel((t).Sample(t##_sampler, (uv)), t##_srgb)\n";
    return out;
}

std::string spatial_matrices(std::string_view model) {
    return "    MODEL_MATRIX = " + std::string(model) +
           ";\n"
           "    MODEL_NORMAL_MATRIX = (float3x3)game_normal_model;\n"
           "    VIEW_MATRIX = game_view;\n"
           "    INV_VIEW_MATRIX = game_inv_view;\n"
           "    PROJECTION_MATRIX = game_projection;\n"
           "    INV_PROJECTION_MATRIX = game_inv_projection;\n"
           "    MODELVIEW_MATRIX = mul(game_view, MODEL_MATRIX);\n"
           "    MODELVIEW_NORMAL_MATRIX = mul((float3x3)game_view, MODEL_NORMAL_MATRIX);\n"
           "    VIEWPORT_SIZE = game_viewport.xy;\n"
           "    CAMERA_POSITION_WORLD = mul(game_inv_view, float4(0.0, 0.0, 0.0, 1.0)).xyz;\n"
           "    CAMERA_DIRECTION_WORLD = normalize(mul((float3x3)game_inv_view, "
           "float3(0.0, 0.0, -1.0)));\n"
           "    NODE_POSITION_WORLD = mul(MODEL_MATRIX, float4(0.0, 0.0, 0.0, 1.0)).xyz;\n"
           "    NODE_POSITION_VIEW = mul(game_view, float4(NODE_POSITION_WORLD, 1.0)).xyz;\n";
}

std::string game_vertex(const render::ShaderSource& source) {
    std::string out =
        "\nstruct GameVertex {\n"
        "    float3 world;\n"
        "    float3 normal;\n"
        "    float3 tangent;\n"
        "    float3 binormal;\n"
        "    float2 uv;\n"
        "    float2 uv2;\n"
        "    float4 color;\n"
        "};\n\n"
        "GameVertex game_vertex(float3 position, float3 normal, float4 tangent, float2 uv,\n"
        "                       float2 uv2, float4 color, bool previous) {\n";
    out += load_params(source, "game_constants", "");
    out += "    if (previous) {\n"
           "        TIME = game_constants[" +
           std::to_string(render::kShaderTimeConstant) +
           "].y;\n"
           "    }\n";
    out += spatial_matrices("previous ? game_previous_model : game_model");
    out += "    VERTEX = position;\n"
           "    NORMAL = normal;\n"
           "    TANGENT = tangent.xyz;\n"
           "    BINORMAL = normalize(cross(normal, tangent.xyz) * tangent.w);\n";
    if (source.world_vertex_coords) {
        out += "    VERTEX = mul(MODEL_MATRIX, float4(VERTEX, 1.0)).xyz;\n"
               "    NORMAL = mul(MODEL_NORMAL_MATRIX, NORMAL);\n"
               "    TANGENT = mul(MODEL_NORMAL_MATRIX, TANGENT);\n"
               "    BINORMAL = mul(MODEL_NORMAL_MATRIX, BINORMAL);\n";
    }
    out += "    UV = uv;\n"
           "    UV2 = uv2;\n"
           "    COLOR = color;\n"
           "    vertex();\n"
           "    GameVertex corner;\n";
    if (source.world_vertex_coords) {
        out += "    corner.world = VERTEX;\n"
               "    corner.normal = NORMAL;\n"
               "    corner.tangent = TANGENT;\n"
               "    corner.binormal = BINORMAL;\n";
    } else {
        out += "    corner.world = mul(MODEL_MATRIX, float4(VERTEX, 1.0)).xyz;\n"
               "    corner.normal = mul(MODEL_NORMAL_MATRIX, NORMAL);\n"
               "    corner.tangent = mul(MODEL_NORMAL_MATRIX, TANGENT);\n"
               "    corner.binormal = mul(MODEL_NORMAL_MATRIX, BINORMAL);\n";
    }
    out += "    corner.uv = UV;\n"
           "    corner.uv2 = UV2;\n"
           "    corner.color = COLOR;\n"
           "    return corner;\n"
           "}\n";
    return out;
}

std::string game_surface(const render::ShaderSource& source, const Scan& found) {
    std::string out = "\nstruct GameSurface {\n"
                      "    float4 albedo;\n"
                      "    float4 material;\n"
                      "    float4 emission;\n"
                      "    float4 normal;\n"
                      "};\n\n"
                      "GameSurface game_surface(float3 world, float3 normal, float3 tangent,\n"
                      "                         float3 binormal, float2 uv, float2 uv2, "
                      "float4 color,\n"
                      "                         float4 frag_coord, bool front, bool flip) {\n";
    out += load_params(source, "game_constants", "");
    out += spatial_matrices("game_model");
    out += "    VERTEX = mul(game_view, float4(world, 1.0)).xyz;\n"
           "    NORMAL = normalize(mul((float3x3)game_view, flip ? -normal : normal));\n"
           "    TANGENT = normalize(mul((float3x3)game_view, tangent));\n"
           "    BINORMAL = normalize(mul((float3x3)game_view, binormal));\n"
           "    VIEW = normalize(-VERTEX);\n"
           "    UV = uv;\n"
           "    UV2 = uv2;\n"
           "    COLOR = color;\n"
           "    float4 clip = mul(game_projection, float4(VERTEX, 1.0));\n"
           "    FRAGCOORD = float4(frag_coord.xy, clip.z / clip.w, 1.0);\n"
           "    SCREEN_UV = FRAGCOORD.xy / VIEWPORT_SIZE;\n"
           "    FRONT_FACING = front;\n"
           "    ALBEDO = (float3)1.0;\n"
           "    ALPHA = 1.0;\n"
           "    METALLIC = 0.0;\n"
           "    ROUGHNESS = 1.0;\n"
           "    SPECULAR = 0.5;\n"
           "    EMISSION = (float3)0.0;\n"
           "    AO = 1.0;\n"
           "    AO_LIGHT_AFFECT = 0.0;\n"
           "    NORMAL_MAP = float3(0.5, 0.5, 1.0);\n"
           "    NORMAL_MAP_DEPTH = 1.0;\n"
           "    ALPHA_SCISSOR_THRESHOLD = 0.5;\n";
    if (found.fragment) {
        out += "    fragment();\n";
    }
    out += "    float3 shading = NORMAL;\n";
    if (found.normal_map) {
        out += "    float3 mapped = NORMAL_MAP;\n"
               "    mapped.xy = mapped.xy * 2.0 - 1.0;\n"
               "    mapped.z = sqrt(max(0.0, 1.0 - dot(mapped.xy, mapped.xy)));\n"
               "    shading = normalize(lerp(NORMAL, TANGENT * mapped.x + BINORMAL * mapped.y + "
               "NORMAL * mapped.z, NORMAL_MAP_DEPTH));\n";
    }
    out += "    GameSurface surface_out;\n"
           "    surface_out.albedo = float4(ALBEDO, ALPHA);\n"
           "    surface_out.material = float4(METALLIC, ROUGHNESS, SPECULAR, AO);\n"
           "    surface_out.emission = float4(EMISSION, AO_LIGHT_AFFECT);\n"
           "    surface_out.normal = float4(normalize(mul((float3x3)game_inv_view, shading)), "
           "ALPHA_SCISSOR_THRESHOLD);\n"
           "    return surface_out;\n"
           "}\n";
    return out;
}

std::string game_light() {
    return "\nvoid game_light(float3 normal, float3 toward, float3 view, float3 color, bool "
           "directional,\n"
           "                float attenuation, float specular_amount, float3 albedo, float "
           "metallic,\n"
           "                float roughness, inout float3 diffuse_light, inout float3 "
           "specular_light) {\n"
           "    NORMAL = normalize(mul((float3x3)game_view, normal));\n"
           "    LIGHT = normalize(mul((float3x3)game_view, toward));\n"
           "    VIEW = normalize(mul((float3x3)game_view, view));\n"
           "    LIGHT_COLOR = color;\n"
           "    LIGHT_IS_DIRECTIONAL = directional;\n"
           "    ATTENUATION = attenuation;\n"
           "    SPECULAR_AMOUNT = specular_amount;\n"
           "    ALBEDO = albedo;\n"
           "    BACKLIGHT = (float3)0.0;\n"
           "    METALLIC = metallic;\n"
           "    ROUGHNESS = roughness;\n"
           "    DIFFUSE_LIGHT = diffuse_light;\n"
           "    SPECULAR_LIGHT = specular_light;\n"
           "    light();\n"
           "    diffuse_light = DIFFUSE_LIGHT;\n"
           "    specular_light = SPECULAR_LIGHT;\n"
           "}\n";
}

std::string_view shadow_hlsl() {
    return {reinterpret_cast<const char*>(detail::kShadowHlsl), detail::kShadowHlsl_size};
}

Parts spatial_parts(const render::ShaderSource& source, const Scan& found, MeshStage stage,
                    MeshTarget target, bool vertex) {
    Parts parts;
    parts.before = "#define GAME_SHADER\n";
    if (found.vertex) {
        parts.before += "#define GAME_VERTEX\n";
    }
    if (found.light && stage != MeshStage::Shadow) {
        parts.before += "#define GAME_LIGHT\n";
    }
    switch (stage) {
    case MeshStage::Compatibility:
    case MeshStage::Shadow:
        break;
    case MeshStage::Clustered:
        parts.before += "#define CLUSTERED\n";
        break;
    case MeshStage::NormalRoughness:
        parts.before += "#define NORMAL_ROUGHNESS\n";
        break;
    case MeshStage::Motion:
        parts.before += "#define NORMAL_ROUGHNESS\n#define MOTION_VECTORS\n";
        break;
    }
    if (target == MeshTarget::Msl) {
        parts.before += "#define SLASH_MSL\n";
    } else if (target == MeshTarget::Wgsl) {
        parts.before += "#define SLASH_WGSL\n";
    } else if (target == MeshTarget::Glsl) {
        parts.before += "#define SLASH_GLSL\n";
    }
    parts.before += "\n// The game's shader, as a spatial material's (tools/shader_compiler).\n";
    const SpatialBindings* bindings = &kMeshFragmentBindings;
    if (vertex) {
        bindings = target == MeshTarget::Wgsl ? &kWgslVertexBindings : &kVertexBindings;
    } else if (stage == MeshStage::Shadow) {
        bindings = &kShadowFragmentBindings;
    }
    parts.before += spatial_declarations(source, found, *bindings);
    if (found.vertex) {
        parts.after = game_vertex(source);
    }
    parts.after += game_surface(source, found) + "\n";
    if (found.light && stage != MeshStage::Shadow) {
        parts.after += game_light() + "\n";
    }
    if (stage == MeshStage::Shadow) {
        parts.after += shadow_hlsl();
    } else {
        parts.after += mesh_hlsl();
    }
    return parts;
}

Parts cpu_spatial_parts(const render::ShaderSource& source, const Scan& found) {
    Parts parts;
    parts.before = spatial_declarations(source, found, kCpuFragmentBindings);
    parts.after = game_surface(source, found);
    parts.after += "\nstruct CpuSurfaceInput {\n"
                   "    [[vk::location(0)]] float4 world : TEXCOORD0;\n"
                   "    [[vk::location(1)]] float4 normal : TEXCOORD1;\n"
                   "    [[vk::location(2)]] float4 tangent : TEXCOORD2;\n"
                   "    [[vk::location(3)]] float4 binormal : TEXCOORD3;\n"
                   "    [[vk::location(4)]] float4 uv : TEXCOORD4;\n"
                   "    [[vk::location(5)]] float4 color : TEXCOORD5;\n"
                   "    [[vk::location(6)]] float4 frag_coord : TEXCOORD6;\n"
                   "};\n\n"
                   "struct CpuSurface {\n"
                   "    [[vk::location(0)]] float4 albedo : SV_Target0;\n"
                   "    [[vk::location(1)]] float4 material : SV_Target1;\n"
                   "    [[vk::location(2)]] float4 emission : SV_Target2;\n"
                   "    [[vk::location(3)]] float4 normal : SV_Target3;\n"
                   "};\n\n"
                   "CpuSurface cpu_fragment(CpuSurfaceInput input) {\n"
                   "    GameSurface found = game_surface(input.world.xyz, input.normal.xyz, "
                   "input.tangent.xyz,\n"
                   "        input.binormal.xyz, input.uv.xy, input.uv.zw, input.color, "
                   "input.frag_coord,\n"
                   "        input.normal.w != 0.0, input.world.w != 0.0);\n"
                   "    CpuSurface output;\n"
                   "    output.albedo = found.albedo;\n"
                   "    output.material = found.material;\n"
                   "    output.emission = found.emission;\n"
                   "    output.normal = found.normal;\n"
                   "    return output;\n"
                   "}\n";
    return parts;
}

Parts cpu_spatial_vertex_parts(const render::ShaderSource& source, const Scan& found) {
    Parts parts;
    parts.before = spatial_declarations(source, found, kCpuVertexBindings);
    parts.after = game_vertex(source);
    parts.after += "\nstruct CpuCornerInput {\n"
                   "    [[vk::location(0)]] float4 position : TEXCOORD0;\n"
                   "    [[vk::location(1)]] float4 normal : TEXCOORD1;\n"
                   "    [[vk::location(2)]] float4 tangent : TEXCOORD2;\n"
                   "    [[vk::location(3)]] float4 uv : TEXCOORD3;\n"
                   "    [[vk::location(4)]] float4 color : TEXCOORD4;\n"
                   "};\n\n"
                   "struct CpuCorner {\n"
                   "    [[vk::location(0)]] float4 world : TEXCOORD0;\n"
                   "    [[vk::location(1)]] float4 normal : TEXCOORD1;\n"
                   "    [[vk::location(2)]] float4 tangent : TEXCOORD2;\n"
                   "    [[vk::location(3)]] float4 binormal : TEXCOORD3;\n"
                   "    [[vk::location(4)]] float4 uv : TEXCOORD4;\n"
                   "    [[vk::location(5)]] float4 color : TEXCOORD5;\n"
                   "};\n\n"
                   "CpuCorner cpu_vertex(CpuCornerInput input) {\n"
                   "    GameVertex moved = game_vertex(input.position.xyz, input.normal.xyz, "
                   "input.tangent,\n"
                   "        input.uv.xy, input.uv.zw, input.color, input.position.w != 0.0);\n"
                   "    CpuCorner output;\n"
                   "    output.world = float4(moved.world, 1.0);\n"
                   "    output.normal = float4(moved.normal, 0.0);\n"
                   "    output.tangent = float4(moved.tangent, 0.0);\n"
                   "    output.binormal = float4(moved.binormal, 0.0);\n"
                   "    output.uv = float4(moved.uv, moved.uv2);\n"
                   "    output.color = moved.color;\n"
                   "    return output;\n"
                   "}\n";
    return parts;
}

Parts cpu_spatial_light_parts(const render::ShaderSource& source, const Scan& found) {
    Parts parts;
    parts.before = spatial_declarations(source, found, kCpuFragmentBindings);
    parts.after = game_surface(source, found) + game_light();
    parts.after += "\nstruct CpuLightInput {\n"
                   "    [[vk::location(0)]] float4 world : TEXCOORD0;\n"
                   "    [[vk::location(1)]] float4 normal : TEXCOORD1;\n"
                   "    [[vk::location(2)]] float4 tangent : TEXCOORD2;\n"
                   "    [[vk::location(3)]] float4 binormal : TEXCOORD3;\n"
                   "    [[vk::location(4)]] float4 uv : TEXCOORD4;\n"
                   "    [[vk::location(5)]] float4 color : TEXCOORD5;\n"
                   "    [[vk::location(6)]] float4 frag_coord : TEXCOORD6;\n"
                   "    [[vk::location(7)]] float4 light_normal : TEXCOORD7;\n"
                   "    [[vk::location(8)]] float4 toward : TEXCOORD8;\n"
                   "    [[vk::location(9)]] float4 view : TEXCOORD9;\n"
                   "    [[vk::location(10)]] float4 light_color : TEXCOORD10;\n"
                   "    [[vk::location(11)]] float4 albedo : TEXCOORD11;\n"
                   "    [[vk::location(12)]] float4 diffuse : TEXCOORD12;\n"
                   "    [[vk::location(13)]] float4 specular : TEXCOORD13;\n"
                   "};\n\n"
                   "struct CpuLight {\n"
                   "    [[vk::location(0)]] float4 diffuse : SV_Target0;\n"
                   "    [[vk::location(1)]] float4 specular : SV_Target1;\n"
                   "};\n\n"
                   "CpuLight cpu_light(CpuLightInput input) {\n"
                   "    game_surface(input.world.xyz, input.normal.xyz, input.tangent.xyz,\n"
                   "        input.binormal.xyz, input.uv.xy, input.uv.zw, input.color, "
                   "input.frag_coord,\n"
                   "        input.normal.w != 0.0, input.world.w != 0.0);\n"
                   "    ALPHA = input.light_color.w;\n"
                   "    float3 diffuse = input.diffuse.rgb;\n"
                   "    float3 specular = input.specular.rgb;\n"
                   "    game_light(input.light_normal.xyz, input.toward.xyz, input.view.xyz,\n"
                   "        input.light_color.rgb, input.toward.w != 0.0, input.light_normal.w, "
                   "input.view.w,\n"
                   "        input.albedo.rgb, input.albedo.w, input.diffuse.w, diffuse, "
                   "specular);\n"
                   "    CpuLight output;\n"
                   "    output.diffuse = float4(diffuse, ALPHA);\n"
                   "    output.specular = float4(specular, 0.0);\n"
                   "    return output;\n"
                   "}\n";
    return parts;
}

std::string compositor_common_globals(const render::ShaderSource& source, const Scan& found) {
    std::string out = "static float4 FRAGCOORD;\n"
                      "static float2 SCREEN_UV;\n"
                      "static float2 SCREEN_PIXEL_SIZE;\n"
                      "static float4 COLOR;\n";
    for (std::uint8_t i = 1; i < found.compositor_outputs; ++i) {
        out += "static float4 COLOR" + std::to_string(i) + ";\n";
    }
    out += "static float TIME;\n"
           "static float4x4 PROJECTION_MATRIX;\n"
           "static float4x4 INV_PROJECTION_MATRIX;\n"
           "static float4x4 VIEW_MATRIX;\n"
           "static float4x4 INV_VIEW_MATRIX;\n"
           "static const float PI = 3.14159265358979323846;\n"
           "static const float TAU = 6.28318530717958647692;\n"
           "static const float E = 2.71828182845904523536;\n"
           "#define texture(t, uv) ((t).SampleLevel(t##_sampler, (uv), 0.0))\n"
           "int2 compositor_clamp(int2 texel) {\n"
           "    return clamp(texel, int2(0, 0), int2(compositor_screen.zw) - int2(1, 1));\n"
           "}\n"
           "float4 compositor_texel(int2 texel) {\n"
           "    return compositor_screen_buffer.Load(int3(compositor_clamp(texel), 0));\n"
           "}\n"
           "int2 compositor_nearest(float2 uv) {\n"
           "    return compositor_clamp(int2(floor(uv * compositor_screen.zw)));\n"
           "}\n"
           "float4 screen_texture(float2 uv) {\n"
           "    float2 at = uv * compositor_screen.zw - 0.5;\n"
           "    float2 low = floor(at);\n"
           "    float2 w = at - low;\n"
           "    int2 i = int2(low);\n"
           "    float4 top = lerp(compositor_texel(i), compositor_texel(i + int2(1, 0)), w.x);\n"
           "    float4 bottom = lerp(compositor_texel(i + int2(0, 1)), "
           "compositor_texel(i + int2(1, 1)), w.x);\n"
           "    return lerp(top, bottom, w.y);\n"
           "}\n"
           "float depth_texture(float2 uv) {\n"
           "    if (compositor_options.y == 0u) {\n"
           "        return 0.0;\n"
           "    }\n"
           "    return compositor_depth_buffer.Load(int3(compositor_nearest(uv), 0)).r;\n"
           "}\n"
           "float4 normal_roughness_texture(float2 uv) {\n"
           "    if (compositor_options.x == 0u) {\n"
           "        return float4(0.0, 0.0, 1.0, 1.0);\n"
           "    }\n"
           "    float4 texel = compositor_normal_buffer.Load(int3(compositor_nearest(uv), 0));\n"
           "    float3 n = texel.xyz * 2.0 - 1.0;\n"
           "    float size = dot(n, n);\n"
           "    n = size > 0.0 ? n * rsqrt(size) : float3(0.0, 0.0, 1.0);\n"
           "    return float4(n, texel.w * (255.0 / 127.0));\n"
           "}\n";
    if (reads_wind(source)) {
        out += "static float2 WIND;\n";
    }
    return out;
}

std::string compositor_declarations(const render::ShaderSource& source, const Scan& found) {
    std::string out = "cbuffer Compositor : register(b0, space3) {\n"
                      "    float4 compositor_constants[32];\n"
                      "    float4x4 compositor_projection;\n"
                      "    float4x4 compositor_inv_projection;\n"
                      "    float4x4 compositor_view;\n"
                      "    float4x4 compositor_inv_view;\n"
                      "    float4 compositor_screen;\n"
                      "    float4 compositor_target;\n"
                      "    uint4 compositor_options;\n"
                      "};\n"
                      "Texture2D<float4> compositor_screen_buffer : register(t0, space2);\n"
                      "Texture2D<float4> compositor_depth_buffer : register(t1, space2);\n"
                      "Texture2D<float4> compositor_normal_buffer : register(t2, space2);\n"
                      "SamplerState compositor_screen_sampler : register(s0, space2);\n"
                      "SamplerState compositor_depth_sampler : register(s1, space2);\n"
                      "SamplerState compositor_normal_sampler : register(s2, space2);\n";
    for (const auto& param : source.params) {
        if (param.components == 0) {
            const std::string slot =
                std::to_string(render::cpu_compositor::kFirstParamBinding + param.slot);
            out += "Texture2D<float4> " + param.name + " : register(t" + slot + ", space2);\n";
            out += "SamplerState " + param.name + "_sampler : register(s" + slot + ", space2);\n";
        } else {
            out += "static " + std::string(kTypes.at(param.components)) + " " + param.name + ";\n";
        }
    }
    out += compositor_common_globals(source, found);
    return out;
}

enum class ComputeTarget : std::uint8_t { Spirv, Msl, Hlsl };

std::string compositor_compute_declarations(const render::ShaderSource& source, const Scan& found,
                                            ComputeTarget target) {
    const bool msl = target == ComputeTarget::Msl;
    std::string out;
    if (msl) {
        out += "#define SLASH_MSL\n";
    }
    out += msl ? "cbuffer Compositor : register(b0) {\n"
               : "cbuffer Compositor : register(b0, space2) {\n";
    out += "    float4 compositor_constants[32];\n"
           "    float4x4 compositor_projection;\n"
           "    float4x4 compositor_inv_projection;\n"
           "    float4x4 compositor_view;\n"
           "    float4x4 compositor_inv_view;\n"
           "    float4 compositor_screen;\n"
           "    float4 compositor_target;\n"
           "    uint4 compositor_options;\n"
           "};\n"
           "Texture2D<float4> compositor_screen_buffer : register(t0, space0);\n"
           "Texture2D<float4> compositor_depth_buffer : register(t1, space0);\n"
           "Texture2D<float4> compositor_normal_buffer : register(t2, space0);\n"
           "SamplerState compositor_screen_sampler : register(s0, space0);\n"
           "SamplerState compositor_depth_sampler : register(s1, space0);\n"
           "SamplerState compositor_normal_sampler : register(s2, space0);\n";
    for (const auto& param : source.params) {
        if (param.components == 0) {
            const std::string slot =
                std::to_string(render::cpu_compositor::kFirstParamBinding + param.slot);
            out += "Texture2D<float4> " + param.name + " : register(t" + slot + ", space0);\n";
            out += "SamplerState " + param.name + "_sampler : register(s" + slot + ", space0);\n";
        } else {
            out += "static " + std::string(kTypes.at(param.components)) + " " + param.name + ";\n";
        }
    }
    for (std::uint8_t i = 0; i < found.compositor_outputs; ++i) {
        const std::string idx = std::to_string(i);
        if (target != ComputeTarget::Hlsl) {
            out += "[[spv::format_rgba16f]] [[spv::nonreadable]] ";
        }
        if (msl) {
            out += "RWTexture2D<float4> compositor_out";
            out += idx;
            out += " : register(u";
            out += std::to_string(render::cpu_compositor::kFirstParamBinding +
                                  render::kCompositorTextures + i);
            out += ");\n";
        } else {
            out += "RWTexture2D<float4> compositor_out";
            out += idx;
            out += " : register(u";
            out += idx;
            out += ", space1);\n";
        }
    }
    out += "static uint2 PIXEL;\n"
           "static uint2 TARGET_SIZE;\n";
    out += compositor_common_globals(source, found);
    return out;
}

std::string compositor_setup(std::string_view frag_coord, const Scan& found) {
    std::string out = "    FRAGCOORD = float4(" + std::string(frag_coord) +
                      ", 0.0, 1.0);\n"
                      "    SCREEN_PIXEL_SIZE = compositor_target.xy;\n"
                      "    SCREEN_UV = FRAGCOORD.xy * SCREEN_PIXEL_SIZE;\n"
                      "    PROJECTION_MATRIX = compositor_projection;\n"
                      "    INV_PROJECTION_MATRIX = compositor_inv_projection;\n"
                      "    VIEW_MATRIX = compositor_view;\n"
                      "    INV_VIEW_MATRIX = compositor_inv_view;\n"
                      "    COLOR = compositor_options.z != 0u ? screen_texture(SCREEN_UV) : "
                      "compositor_texel(int2(floor(FRAGCOORD.xy)));\n";
    for (std::uint8_t i = 1; i < found.compositor_outputs; ++i) {
        out += "    COLOR" + std::to_string(i) + " = float4(0.0, 0.0, 0.0, 0.0);\n";
    }
    return out;
}

Parts compositor_parts(const render::ShaderSource& source, const Scan& found) {
    Parts parts;
    parts.before = "// A game's compositor shader (tools/shader_compiler).\n" +
                   compositor_declarations(source, found);
    parts.after = "\nfloat4 vs_main(uint id : SV_VertexID) : SV_Position {\n"
                  "    float2 corner = float2((float)((id << 1u) & 2u), (float)(id & 2u));\n"
                  "    return float4(corner * 2.0 - 1.0, 0.0, 1.0);\n"
                  "}\n\n";
    if (found.compositor_outputs == 1) {
        parts.after += "float4 fs_main(float4 position : SV_Position) : SV_Target0 {\n";
        parts.after += load_params(source, "compositor_constants", "");
        parts.after += compositor_setup("position.xy", found);
        if (found.fragment) {
            parts.after += "    fragment();\n";
        }
        parts.after += "    return COLOR;\n}\n";
    } else {
        parts.after += "struct CompositorOut {\n";
        for (std::uint8_t i = 0; i < found.compositor_outputs; ++i) {
            const std::string index = std::to_string(i);
            parts.after += "    float4 color";
            parts.after += index;
            parts.after += " : SV_Target";
            parts.after += index;
            parts.after += ";\n";
        }
        parts.after += "};\n\n"
                       "CompositorOut fs_main(float4 position : SV_Position) {\n";
        parts.after += load_params(source, "compositor_constants", "");
        parts.after += compositor_setup("position.xy", found);
        if (found.fragment) {
            parts.after += "    fragment();\n";
        }
        parts.after += "    CompositorOut output;\n"
                       "    output.color0 = COLOR;\n";
        for (std::uint8_t i = 1; i < found.compositor_outputs; ++i) {
            const std::string index = std::to_string(i);
            parts.after += "    output.color";
            parts.after += index;
            parts.after += " = COLOR";
            parts.after += index;
            parts.after += ";\n";
        }
        parts.after += "    return output;\n}\n";
    }
    return parts;
}

Parts cpu_compositor_parts(const render::ShaderSource& source, const Scan& found) {
    Parts parts;
    parts.before = compositor_declarations(source, found);
    parts.after = "\nstruct CpuCompositor {\n"
                  "    [[vk::location(0)]] float2 frag_coord : TEXCOORD0;\n"
                  "};\n\n"
                  "struct CpuCompositorColor {\n";
    if (found.compositor_outputs == 1) {
        parts.after += "    [[vk::location(0)]] float4 color : SV_Target0;\n";
    } else {
        for (std::uint8_t i = 0; i < found.compositor_outputs; ++i) {
            const std::string index = std::to_string(i);
            parts.after += "    [[vk::location(";
            parts.after += index;
            parts.after += ")]] float4 color";
            parts.after += index;
            parts.after += " : SV_Target";
            parts.after += index;
            parts.after += ";\n";
        }
    }
    parts.after += "};\n\n"
                   "CpuCompositorColor cpu_fragment(CpuCompositor input) {\n";
    parts.after += load_params(source, "compositor_constants", "");
    parts.after += compositor_setup("input.frag_coord", found);
    if (found.fragment) {
        parts.after += "    fragment();\n";
    }
    parts.after += "    CpuCompositorColor output;\n";
    if (found.compositor_outputs == 1) {
        parts.after += "    output.color = COLOR;\n";
    } else {
        parts.after += "    output.color0 = COLOR;\n";
        for (std::uint8_t i = 1; i < found.compositor_outputs; ++i) {
            const std::string index = std::to_string(i);
            parts.after += "    output.color";
            parts.after += index;
            parts.after += " = COLOR";
            parts.after += index;
            parts.after += ";\n";
        }
    }
    parts.after += "    return output;\n"
                   "}\n";
    return parts;
}

void read_log(std::string_view log, const std::string& path, std::vector<std::string>& errors) {
    std::istringstream lines{std::string(log)};
    std::string line;
    while (std::getline(lines, line)) {
        constexpr std::string_view kError = "ERROR: ";
        if (!line.starts_with(kError)) {
            continue;
        }
        std::string rest = line.substr(kError.size());
        if (rest.find("compilation terminated") != std::string::npos ||
            rest.find("compilation errors") != std::string::npos) {
            continue;
        }
        while (!rest.empty() && rest.back() == ' ') {
            rest.pop_back();
        }
        std::string error;
        if (rest.starts_with(std::string(kWrapperName) + ":")) {
            const std::size_t message = rest.find(": ", kWrapperName.size() + 1);
            error = path + ": ";
            error += message == std::string::npos ? rest : rest.substr(message + 2);
            error += " (in the code around the shader: fragment(), compute(), and vertex() take "
                     "nothing and return void, and the built-in names are taken)";
        } else if (rest.starts_with(path + ":")) {
            error = rest;
        } else {
            error = path + ": ";
            error += rest;
        }
        const std::size_t line_end = error.find(": ");
        const std::string_view where = std::string_view(error).substr(0, line_end);
        bool seen = false;
        for (const std::string& known : errors) {
            seen = seen || std::string_view(known).substr(0, known.find(": ")) == where;
        }
        if (!seen) {
            errors.push_back(std::move(error));
        }
    }
}

void initialize_glslang() {
    static std::once_flag once;
    std::call_once(once, [] { glslang::InitializeProcess(); });
}

enum class Samplers : std::uint8_t { Combined, Apart };

thread_local bool t_optimize = true;

class OptimizeScope {
public:
    explicit OptimizeScope(bool optimize) : previous_(t_optimize) { t_optimize = optimize; }
    ~OptimizeScope() { t_optimize = previous_; }
    OptimizeScope(const OptimizeScope&) = delete;
    OptimizeScope& operator=(const OptimizeScope&) = delete;
    OptimizeScope(OptimizeScope&&) = delete;
    OptimizeScope& operator=(OptimizeScope&&) = delete;

private:
    bool previous_;
};

std::vector<std::uint32_t> optimized(std::vector<std::uint32_t> spirv) {
    if (spirv.empty()) {
        return spirv;
    }
    spvtools::Optimizer optimizer(SPV_ENV_VULKAN_1_0);
    optimizer.SetMessageConsumer(
        [](spv_message_level_t, const char*, const spv_position_t&, const char*) {});
    optimizer.RegisterPass(spvtools::CreateMergeReturnPass())
        .RegisterPass(spvtools::CreateInlineExhaustivePass())
        .RegisterPass(spvtools::CreateEliminateDeadFunctionsPass())
        .RegisterPass(spvtools::CreatePrivateToLocalPass())
        .RegisterPass(spvtools::CreateLocalSingleBlockLoadStoreElimPass())
        .RegisterPass(spvtools::CreateLocalSingleStoreElimPass())
        .RegisterPass(spvtools::CreateScalarReplacementPass())
        .RegisterPass(spvtools::CreateSSARewritePass())
        .RegisterPass(spvtools::CreateCCPPass())
        .RegisterPass(spvtools::CreateDeadBranchElimPass())
        .RegisterPass(spvtools::CreateAggressiveDCEPass())
        .RegisterPass(spvtools::CreateBlockMergePass())
        .RegisterPass(spvtools::CreateSimplificationPass())
        .RegisterPass(spvtools::CreateDeadBranchElimPass())
        .RegisterPass(spvtools::CreateAggressiveDCEPass());
    std::vector<std::uint32_t> out;
    if (!optimizer.Run(spirv.data(), spirv.size(), &out) || out.empty()) {
        return spirv;
    }
    return out;
}

std::vector<std::uint32_t> to_spirv(const Parts& parts, const render::ShaderSource& source,
                                    EShLanguage stage, const char* entry,
                                    std::vector<std::string>& errors,
                                    Samplers samplers = Samplers::Combined,
                                    std::uint32_t sampler_shift = 8, bool for_cpu = false) {
    initialize_glslang();
    glslang::TShader shader(stage);
    const std::array<const char*, 3> strings{parts.before.c_str(), source.code.c_str(),
                                             parts.after.c_str()};
    const std::array<int, 3> lengths{static_cast<int>(parts.before.size()),
                                     static_cast<int>(source.code.size()),
                                     static_cast<int>(parts.after.size())};
    const std::string wrapper(kWrapperName);
    const std::array<const char*, 3> names{wrapper.c_str(), source.path.c_str(), wrapper.c_str()};
    shader.setStringsWithLengthsAndNames(strings.data(), lengths.data(), names.data(), 3);
    shader.setEntryPoint(entry);
    shader.setEnvInput(glslang::EShSourceHlsl, stage, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    if (samplers == Samplers::Combined) {
        shader.setTextureSamplerTransformMode(EShTexSampTransUpgradeTextureRemoveSampler);
    } else {
        shader.setShiftBinding(glslang::EResSampler, sampler_shift);
    }
    const auto messages =
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): glslang's flags combine.
        static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules | EShMsgReadHlsl);
    if (!shader.parse(GetDefaultResources(), 100, false, messages)) {
        read_log(shader.getInfoLog(), source.path, errors);
        return {};
    }
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(messages)) {
        read_log(program.getInfoLog(), source.path, errors);
        return {};
    }
    if (samplers == Samplers::Apart && !program.mapIO()) {
        read_log(program.getInfoLog(), source.path, errors);
        return {};
    }
    std::vector<std::uint32_t> spirv;
    glslang::SpvOptions options;
    options.disableOptimizer = true;
    glslang::GlslangToSpv(*program.getIntermediate(stage), spirv, &options);
    if (!t_optimize || spirv.empty()) {
        return spirv;
    }
    if (!for_cpu) {
        return optimized(std::move(spirv));
    }
    std::vector<std::uint32_t> result = optimized(spirv);
    return detail::select_cpu_module(std::move(spirv), std::move(result));
}

std::string to_msl(const std::vector<std::uint32_t>& spirv) {
    spirv_cross::CompilerMSL compiler(spirv);
    auto options = compiler.get_msl_options();
    options.msl_version = spirv_cross::CompilerMSL::Options::make_msl_version(2, 1);
    options.enable_decoration_binding = true;
    compiler.set_msl_options(options);
    return compiler.compile();
}

constexpr std::array<std::string_view, 8> kSamplerNames{"texture0",    "texture1",   "texture2",
                                                        "texture3",    "normal_map", "specular_map",
                                                        "light_atlas", "shadow_map"};

constexpr std::array<std::string_view, 3> kCanvasVaryings{"v_uv", "v_color", "v_world"};
constexpr std::array<std::string_view, 8> kMeshVaryings{
    "v_world", "v_normal", "v_tangent", "v_binormal", "v_uv", "v_color", "v_uv2", "v_object"};

constexpr std::array<std::string_view, 14> kMeshSamplerNames{
    "albedo_texture",   "metallic_texture", "roughness_texture", "emission_texture",
    "normal_texture",   "ground_texture_2", "ground_texture_3",  "ground_normal_0",
    "ground_normal_1",  "ground_normal_2",  "ground_normal_3",   "directional_atlas",
    "positional_atlas", "radiance_map"};

constexpr std::array<std::string_view, 7> kCompositorSamplerNames{
    "screen", "depth", "normal_roughness", "tex0", "tex1", "tex2", "tex3"};

std::string to_glsl(const std::vector<std::uint32_t>& spirv, bool vertex,
                    std::span<const std::string_view> varying_names = kCanvasVaryings,
                    std::span<const std::string_view> sampler_names = kSamplerNames,
                    bool fixup_clipspace = false) {
    spirv_cross::CompilerGLSL compiler(spirv);
    auto options = compiler.get_common_options();
    options.es = true;
    options.version = 300;
    options.vertex.fixup_clipspace = vertex && fixup_clipspace;
    options.fragment.default_float_precision = spirv_cross::CompilerGLSL::Options::Highp;
    options.fragment.default_int_precision = spirv_cross::CompilerGLSL::Options::Highp;
    compiler.set_common_options(options);
    const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
    for (const auto& variable : vertex ? resources.stage_outputs : resources.stage_inputs) {
        if (compiler.has_decoration(variable.id, spv::DecorationLocation)) {
            const std::uint32_t location =
                compiler.get_decoration(variable.id, spv::DecorationLocation);
            if (location < varying_names.size()) {
                compiler.set_name(variable.id, std::string(varying_names[location]));
            }
        }
    }
    for (const auto& image : resources.sampled_images) {
        const std::uint32_t binding = compiler.get_decoration(image.id, spv::DecorationBinding);
        if (binding < sampler_names.size()) {
            compiler.set_name(image.id, std::string(sampler_names[binding]));
        }
    }
    return compiler.compile();
}

void initialize_tint() {
    static std::once_flag once;
    std::call_once(once, [] { tint::Initialize(); });
}

std::string to_wgsl(const std::vector<std::uint32_t>& spirv, const std::string& path,
                    std::vector<std::string>& errors) {
    initialize_tint();
    auto module = tint::spirv::reader::ReadIR(spirv);
    if (module != tint::Success) {
        errors.push_back(path + ": Tint can't read it: " + module.Failure().reason);
        return {};
    }
    tint::wgsl::writer::Options options;
    options.allow_non_uniform_derivatives = true;
    auto wgsl = tint::wgsl::writer::WgslFromIR(module.Get(), options);
    if (wgsl != tint::Success) {
        errors.push_back(path + ": Tint can't write it as WGSL: " + wgsl.Failure().reason);
        return {};
    }
    return wgsl->wgsl;
}

std::string joined(const Parts& parts, const render::ShaderSource& source) {
    return parts.before + "#line 1 \"" + source.path + "\"\n" + source.code + "\n#line 1 \"" +
           std::string(kWrapperName) + "\"\n" + parts.after;
}

Error compile_errors(const std::vector<std::string>& errors) {
    std::string message;
    for (const std::string& error : errors) {
        message += (message.empty() ? "" : "\n") + error;
    }
    return make_error(ErrorCode::InvalidArgument, message);
}

constexpr std::uint32_t kMeshSamplerShift = 16;

void compile_mesh_stage(const render::ShaderSource& source, const Scan& found, MeshStage which,
                        bool vertex, render::ShaderStage& stage, bool glsl,
                        std::vector<std::string>& errors) {
    const EShLanguage language = vertex ? EShLangVertex : EShLangFragment;
    const char* entry = vertex ? "vs_main" : "fs_main";
    const Parts parts = spatial_parts(source, found, which, MeshTarget::Other, vertex);
    stage.spirv = to_spirv(parts, source, language, entry, errors);
    if (!errors.empty()) {
        return;
    }
    const bool apart = which == MeshStage::Clustered && !vertex;
    std::vector<std::uint32_t> msl_spirv;
    if (apart) {
        msl_spirv = to_spirv(spatial_parts(source, found, which, MeshTarget::Msl, vertex), source,
                             language, entry, errors);
    }
    const std::vector<std::uint32_t> wgsl_spirv =
        to_spirv(spatial_parts(source, found, which,
                               apart || vertex ? MeshTarget::Wgsl : MeshTarget::Other, vertex),
                 source, language, entry, errors, Samplers::Apart, kMeshSamplerShift);
    std::vector<std::uint32_t> glsl_spirv;
    if (glsl && which == MeshStage::Compatibility && !vertex && errors.empty()) {
        glsl_spirv = to_spirv(spatial_parts(source, found, which, MeshTarget::Glsl, vertex), source,
                              language, entry, errors);
    }
    if (!errors.empty()) {
        return;
    }
    stage.wgsl = to_wgsl(wgsl_spirv, source.path, errors);
    if (!errors.empty()) {
        return;
    }
    try {
        stage.msl = to_msl(apart ? msl_spirv : stage.spirv);
        if (glsl) {
            stage.glsl = to_glsl(glsl_spirv.empty() ? stage.spirv : glsl_spirv, vertex,
                                 kMeshVaryings, kMeshSamplerNames, true);
        }
    } catch (const std::exception& error) {
        errors.push_back(source.path + ": SPIRV-Cross can't translate it: " + error.what());
        return;
    }
    stage.hlsl = joined(parts, source);
}

void compile_gpu_stages(const Parts& gpu, const render::ShaderSource& source,
                        render::CompiledShader& out, std::vector<std::string>& errors) {
    out.spirv_vertex = to_spirv(gpu, source, EShLangVertex, "vs_main", errors);
    if (errors.empty()) {
        out.spirv_fragment = to_spirv(gpu, source, EShLangFragment, "fs_main", errors);
    }
    std::vector<std::uint32_t> wgsl_vertex;
    std::vector<std::uint32_t> wgsl_fragment;
    if (errors.empty()) {
        wgsl_vertex = to_spirv(gpu, source, EShLangVertex, "vs_main", errors, Samplers::Apart);
    }
    if (errors.empty()) {
        wgsl_fragment = to_spirv(gpu, source, EShLangFragment, "fs_main", errors, Samplers::Apart);
    }
    if (errors.empty()) {
        out.wgsl_vertex = to_wgsl(wgsl_vertex, source.path, errors);
    }
    if (errors.empty()) {
        out.wgsl_fragment = to_wgsl(wgsl_fragment, source.path, errors);
    }
}

Result<void> check_cpu_modules(std::initializer_list<const std::vector<std::uint32_t>*> modules,
                               const std::string& path) {
    for (const auto* module : modules) {
        if (module->empty()) {
            continue;
        }
        if (auto loaded = render::ShaderVm::load(*module); !loaded) {
            return make_error(ErrorCode::InvalidArgument,
                              path + ": the CPU can't run it: " + loaded.error().message);
        }
    }
    return {};
}

Result<render::CompiledShader> compile_spatial(const render::ShaderSource& source) {
    const Scan found = scan(source.code);
    render::CompiledShader out;
    out.type = render::ShaderType::Spatial;
    out.normal_map_used = found.normal_map;
    out.alpha_used = found.alpha;
    out.alpha_scissor_used = found.alpha_scissor;
    out.vertex_used = found.vertex;
    out.light_used = found.light;
    std::vector<std::string> errors;
    const auto stage = [&](MeshStage which, bool vertex, render::ShaderStage& into, bool glsl) {
        if (errors.empty()) {
            compile_mesh_stage(source, found, which, vertex, into, glsl, errors);
        }
    };
    render::ShaderStage compatibility;
    stage(MeshStage::Compatibility, false, compatibility, true);
    stage(MeshStage::Clustered, false, out.clustered, false);
    stage(MeshStage::NormalRoughness, false, out.normal_roughness, false);
    stage(MeshStage::Motion, false, out.motion, false);
    render::ShaderStage vertex;
    if (found.vertex) {
        stage(MeshStage::Compatibility, true, vertex, true);
        stage(MeshStage::Motion, true, out.motion_vertex, false);
    }
    if (out.shadows_used()) {
        stage(MeshStage::Shadow, true, out.shadow_vertex, true);
        stage(MeshStage::Shadow, false, out.shadow, true);
    }
    if (errors.empty()) {
        out.cpu_fragment = to_spirv(cpu_spatial_parts(source, found), source, EShLangFragment,
                                    "cpu_fragment", errors, Samplers::Combined, 8, true);
    }
    if (errors.empty() && found.vertex) {
        out.cpu_vertex = to_spirv(cpu_spatial_vertex_parts(source, found), source, EShLangVertex,
                                  "cpu_vertex", errors, Samplers::Combined, 8, true);
    }
    if (errors.empty() && found.light) {
        out.cpu_light = to_spirv(cpu_spatial_light_parts(source, found), source, EShLangFragment,
                                 "cpu_light", errors, Samplers::Combined, 8, true);
    }
    if (!errors.empty()) {
        return compile_errors(errors);
    }
    out.spirv_fragment = std::move(compatibility.spirv);
    out.msl_fragment = std::move(compatibility.msl);
    out.glsl_fragment = std::move(compatibility.glsl);
    out.wgsl_fragment = std::move(compatibility.wgsl);
    out.hlsl = std::move(compatibility.hlsl);
    out.spirv_vertex = std::move(vertex.spirv);
    out.msl_vertex = std::move(vertex.msl);
    out.glsl_vertex = std::move(vertex.glsl);
    out.wgsl_vertex = std::move(vertex.wgsl);
    out.hlsl_vertex = std::move(vertex.hlsl);
    if (auto checked =
            check_cpu_modules({&out.cpu_vertex, &out.cpu_fragment, &out.cpu_light}, source.path);
        !checked) {
        return checked.error();
    }
    return out;
}

Parts compositor_compute_parts(const render::ShaderSource& source, const Scan& found,
                               ComputeTarget target) {
    Parts parts;
    parts.before = "// A game's compute compositor shader (tools/shader_compiler).\n" +
                   compositor_compute_declarations(source, found, target);
    parts.after = "\n[numthreads(8, 8, 1)]\n"
                  "void cs_main(uint3 id : SV_DispatchThreadID) {\n"
                  "    if (id.x >= uint(compositor_target.z) || "
                  "id.y >= uint(compositor_target.w)) {\n"
                  "        return;\n"
                  "    }\n";
    parts.after += load_params(source, "compositor_constants", "");
    parts.after += "    PIXEL = id.xy;\n"
                   "    TARGET_SIZE = uint2(compositor_target.zw);\n";
    parts.after += compositor_setup("float2(float(id.x) + 0.5, float(id.y) + 0.5)", found);
    parts.after += "    compute();\n"
                   "    compositor_out0[id.xy] = COLOR;\n";
    for (std::uint8_t i = 1; i < found.compositor_outputs; ++i) {
        const std::string index = std::to_string(i);
        parts.after += "    compositor_out";
        parts.after += index;
        parts.after += "[id.xy] = COLOR";
        parts.after += index;
        parts.after += ";\n";
    }
    parts.after += "}\n";
    return parts;
}

Result<render::CompiledShader> compile_compositor(const render::ShaderSource& source) {
    const Scan found = scan(source.code);
    if (found.fragment && found.compute) {
        return make_error(ErrorCode::InvalidArgument,
                          source.path +
                              ": a compositor shader cannot define both fragment() and compute()");
    }
    render::CompiledShader out;
    out.type = render::ShaderType::Compositor;
    out.compositor_outputs = found.compositor_outputs;
    std::vector<std::string> errors;
    if (found.compute) {
        if (!found.compute_forbidden.empty()) {
            for (const ForbiddenHit& hit : found.compute_forbidden) {
                errors.push_back(source.path + ":" + std::to_string(hit.line) + ": '" + hit.token +
                                 "' is not allowed in a compute compositor shader");
            }
            return compile_errors(errors);
        }
        out.compositor_compute = true;
        const Parts spirv_parts = compositor_compute_parts(source, found, ComputeTarget::Spirv);
        const Parts msl_parts = compositor_compute_parts(source, found, ComputeTarget::Msl);
        const Parts hlsl_parts = compositor_compute_parts(source, found, ComputeTarget::Hlsl);
        out.spirv_compute = to_spirv(spirv_parts, source, EShLangCompute, "cs_main", errors);
        std::vector<std::uint32_t> wgsl_spirv;
        std::vector<std::uint32_t> msl_spirv;
        if (errors.empty()) {
            wgsl_spirv = to_spirv(spirv_parts, source, EShLangCompute, "cs_main", errors,
                                  Samplers::Apart, 8);
        }
        if (errors.empty()) {
            out.wgsl_compute = to_wgsl(wgsl_spirv, source.path, errors);
        }
        if (errors.empty()) {
            msl_spirv = to_spirv(msl_parts, source, EShLangCompute, "cs_main", errors);
        }
        if (errors.empty()) {
            out.cpu_compute = to_spirv(spirv_parts, source, EShLangCompute, "cs_main", errors,
                                       Samplers::Combined, 8, true);
        }
        if (!errors.empty()) {
            return compile_errors(errors);
        }
        try {
            out.msl_compute = to_msl(msl_spirv);
        } catch (const std::exception& error) {
            return make_error(ErrorCode::InvalidArgument,
                              source.path + ": SPIRV-Cross can't translate it: " + error.what());
        }
        out.hlsl = joined(hlsl_parts, source);
        if (auto checked = check_cpu_modules({&out.cpu_compute}, source.path); !checked) {
            return checked.error();
        }
        return out;
    }
    const Parts gpu = compositor_parts(source, found);
    compile_gpu_stages(gpu, source, out, errors);
    if (errors.empty()) {
        out.cpu_fragment = to_spirv(cpu_compositor_parts(source, found), source, EShLangFragment,
                                    "cpu_fragment", errors, Samplers::Combined, 8, true);
    }
    if (!errors.empty()) {
        return compile_errors(errors);
    }
    try {
        out.msl_vertex = to_msl(out.spirv_vertex);
        out.msl_fragment = to_msl(out.spirv_fragment);
        out.glsl_vertex = to_glsl(out.spirv_vertex, true, {}, kCompositorSamplerNames);
        out.glsl_fragment = to_glsl(out.spirv_fragment, false, {}, kCompositorSamplerNames);
    } catch (const std::exception& error) {
        return make_error(ErrorCode::InvalidArgument,
                          source.path + ": SPIRV-Cross can't translate it: " + error.what());
    }
    out.hlsl = joined(gpu, source);
    if (auto checked = check_cpu_modules({&out.cpu_fragment}, source.path); !checked) {
        return checked.error();
    }
    return out;
}

}

Wrapped wrap(const render::ShaderSource& source) {
    const Scan found = scan(source.code);
    const auto join = [&](const Parts& parts) { return joined(parts, source); };
    Wrapped out;
    if (source.type == render::ShaderType::Compositor) {
        if (found.compute) {
            out.gpu = join(compositor_compute_parts(source, found, ComputeTarget::Spirv));
            out.cpu_fragment = out.gpu;
            return out;
        }
        out.gpu = join(compositor_parts(source, found));
        out.cpu_fragment = join(cpu_compositor_parts(source, found));
        return out;
    }
    if (source.type == render::ShaderType::Spatial) {
        out.gpu =
            join(spatial_parts(source, found, MeshStage::Compatibility, MeshTarget::Other, false));
        if (found.vertex) {
            out.cpu_vertex = join(cpu_spatial_vertex_parts(source, found));
        }
        out.cpu_fragment = join(cpu_spatial_parts(source, found));
        if (found.light) {
            out.cpu_light = join(cpu_spatial_light_parts(source, found));
        }
        return out;
    }
    out.gpu = join(gpu_parts(source, found));
    if (found.vertex) {
        out.cpu_vertex = join(cpu_vertex_parts(source));
    }
    out.cpu_fragment = join(cpu_fragment_parts(source, found));
    return out;
}

namespace {

std::string with_engine_includes(std::string code, int depth = 0) {
    struct Included {
        std::string_view name;
        const unsigned char* text;
        std::size_t size;
    };
    const std::array<Included, 3> files{{
        {"texture_graph_common.hlsl", detail::kTextureGraphCommonHlsl,
         detail::kTextureGraphCommonHlsl_size},
        {"texture_graph_ops.hlsl", detail::kTextureGraphOpsHlsl, detail::kTextureGraphOpsHlsl_size},
        {"fast_noise_lite.hlsl", detail::kFastNoiseLiteHlsl, detail::kFastNoiseLiteHlsl_size},
    }};
    if (depth > 4) {
        return code;
    }
    for (const Included& file : files) {
        const std::string line = "#include \"" + std::string(file.name) + "\"";
        std::string text(reinterpret_cast<const char*>(file.text), file.size);
        text = with_engine_includes(std::move(text), depth + 1);
        for (std::size_t at = code.find(line); at != std::string::npos;
             at = code.find(line, at + text.size())) {
            code.replace(at, line.size(), text);
        }
    }
    return code;
}

Result<render::CompiledShader> compile_source(const render::ShaderSource& source) {
    if (source.type == render::ShaderType::Spatial) {
        return compile_spatial(source);
    }
    if (source.type == render::ShaderType::Compositor) {
        return compile_compositor(source);
    }
    const Scan found = scan(source.code);
    render::CompiledShader out;
    out.normal_map_used = found.normal_map;
    out.specular_used = found.specular;
    std::vector<std::string> errors;
    const Parts gpu = gpu_parts(source, found);
    compile_gpu_stages(gpu, source, out, errors);
    if (errors.empty() && found.vertex) {
        out.cpu_vertex = to_spirv(cpu_vertex_parts(source), source, EShLangVertex, "cpu_vertex",
                                  errors, Samplers::Combined, 8, true);
    }
    if (errors.empty()) {
        out.cpu_fragment = to_spirv(cpu_fragment_parts(source, found), source, EShLangFragment,
                                    "cpu_fragment", errors, Samplers::Combined, 8, true);
    }
    if (!errors.empty()) {
        return compile_errors(errors);
    }
    try {
        out.msl_vertex = to_msl(out.spirv_vertex);
        out.msl_fragment = to_msl(out.spirv_fragment);
        out.glsl_vertex = to_glsl(out.spirv_vertex, true);
        out.glsl_fragment = to_glsl(out.spirv_fragment, false);
    } catch (const std::exception& error) {
        return make_error(ErrorCode::InvalidArgument,
                          source.path + ": SPIRV-Cross can't translate it: " + error.what());
    }
    out.hlsl = joined(gpu, source);
    if (auto checked = check_cpu_modules({&out.cpu_vertex, &out.cpu_fragment}, source.path);
        !checked) {
        return checked.error();
    }
    return out;
}

}

namespace detail {

std::vector<std::uint32_t> select_cpu_module(std::vector<std::uint32_t> original,
                                             std::vector<std::uint32_t> candidate) {
    if (candidate.empty() || !render::ShaderVm::load(candidate).ok()) {
        return original;
    }
    return candidate;
}

}

std::vector<std::uint32_t> optimize_spirv(std::vector<std::uint32_t> spirv) {
    return optimized(std::move(spirv));
}

std::string validate_spirv(std::span<const std::uint32_t> spirv) {
    std::string message;
    spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_0);
    tools.SetMessageConsumer(
        [&message](spv_message_level_t, const char*, const spv_position_t&, const char* text) {
            if (text != nullptr) {
                message += (message.empty() ? "" : "\n") + std::string(text);
            }
        });
    if (tools.Validate(spirv.data(), spirv.size())) {
        return {};
    }
    return message.empty() ? "SPIR-V validation failed" : message;
}

Result<render::CompiledShader> compile_with(const render::ShaderSource& source,
                                            CompileOptions options) {
    const OptimizeScope scope(options.optimize);
    if (source.code.find("#include") == std::string::npos) {
        return compile_source(source);
    }
    render::ShaderSource expanded = source;
    expanded.code = with_engine_includes(source.code);
    return compile_source(expanded);
}

Result<render::CompiledShader> compile(const render::ShaderSource& source) {
    return compile_with(source, {});
}

void install() {
    render::set_shader_compiler(compile);
}

}
