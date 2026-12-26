#include "devices.hpp"

#include "slash/canvas/material.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/shader.hpp"
#include "slash/shader_compiler/shader_compiler.hpp"

#include <doctest/doctest.h>

#if defined(_WIN32)
#include "../engine/render/src/hlsl_compiler.hpp"
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace canvas = slash::canvas;
namespace json = slash::json;
namespace render = slash::render;
namespace shader_compiler = slash::shader_compiler;
using slash::test::drawing_devices;

namespace {

using Color = std::array<float, 4>;
using Rgba = std::array<std::uint8_t, 4>;

render::CompiledShader compiled(const render::ShaderSource& source) {
    auto result = shader_compiler::compile(source);
    REQUIRE_MESSAGE(result.ok(), (result.ok() ? "" : result.error().message));
    return std::move(result).value();
}

std::string error_of(const render::ShaderSource& source) {
    auto result = shader_compiler::compile(source);
    return result.ok() ? "(compiled)" : result.error().message;
}

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

std::vector<std::string> errors(std::string_view text) {
    std::vector<std::string> out;
    for (const json::ValidationError& error : canvas::validate_material(parse(text))) {
        out.push_back(error.path + ": " + error.message);
    }
    return out;
}

std::string first_error(std::string_view text) {
    const std::vector<std::string> all = errors(text);
    return all.empty() ? "(valid)" : all.front();
}

canvas::CanvasMaterial material(std::string_view text) {
    auto parsed = canvas::parse_material(parse(text));
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? "" : parsed.error().message));
    return std::move(parsed).value();
}

slash::world::FileReader reader(const std::map<std::string, std::string, std::less<>>& files) {
    return [&files](std::string_view path) -> slash::Result<std::string> {
        const auto it = files.find(path);
        if (it == files.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no file " + std::string(path));
        }
        return it->second;
    };
}

bool near(const Color& a, const Color& b) {
    constexpr float kTolerance = 0.001F;
    for (std::size_t i = 0; i < 4; ++i) {
        if (a.at(i) < b.at(i) - kTolerance || a.at(i) > b.at(i) + kTolerance) {
            return false;
        }
    }
    return true;
}

std::vector<std::string> canvas_globals() {
    auto text = slash::platform::read_file(std::string(SLASH_TEST_DATA_DIR) +
                                           "/../../engine/render/shaders/canvas.hlsl");
    REQUIRE(text.ok());
    const std::regex declaration(
        R"(^\s*(?:static const )?[A-Za-z_][A-Za-z0-9_<>]*\s+([a-z_][a-z0-9_]*)\s*[\[;:=(])");
    std::vector<std::string> names;
    std::vector<char> blocks;
    std::istringstream lines(text.value());
    std::string line;
    while (std::getline(lines, line)) {
        line = line.substr(0, line.find("//"));
        std::smatch match;
        if ((blocks.empty() || blocks.back() == 'c') &&
            std::regex_search(line, match, declaration)) {
            names.push_back(match[1]);
        }
        for (const char c : line) {
            if (c == '{') {
                const auto start = line.find_first_not_of(' ');
                const std::string_view head =
                    start == std::string::npos ? "" : std::string_view(line).substr(start);
                blocks.push_back(head.starts_with("cbuffer")  ? 'c'
                                 : head.starts_with("struct") ? 's'
                                                              : 'f');
            } else if (c == '}') {
                REQUIRE_FALSE(blocks.empty());
                blocks.pop_back();
            }
        }
    }
    return names;
}

std::string images_match(const render::Image& got, const render::Image& want) {
    REQUIRE(got.width == want.width);
    REQUIRE(got.height == want.height);
    std::string first;
    std::size_t differ = 0;
    for (std::uint32_t y = 0; y < got.height; ++y) {
        for (std::uint32_t x = 0; x < got.width; ++x) {
            const std::size_t at = ((std::size_t{y} * got.width) + x) * 4;
            bool close = true;
            for (std::size_t channel = 0; channel < 4; ++channel) {
                close = close && std::abs(int{got.pixels[at + channel]} -
                                          int{want.pixels[at + channel]}) <= 3;
            }
            if (!close) {
                ++differ;
                if (first.empty()) {
                    first = "(" + std::to_string(x) + ", " + std::to_string(y) + ") is " +
                            std::to_string(got.pixels[at]) + "," +
                            std::to_string(got.pixels[at + 1]) + "," +
                            std::to_string(got.pixels[at + 2]) + "," +
                            std::to_string(got.pixels[at + 3]) + ", expected " +
                            std::to_string(want.pixels[at]) + "," +
                            std::to_string(want.pixels[at + 1]) + "," +
                            std::to_string(want.pixels[at + 2]) + "," +
                            std::to_string(want.pixels[at + 3]);
                }
            }
        }
    }
    constexpr std::size_t kEdgePixels = 8;
    return differ <= kEdgePixels ? "" : std::to_string(differ) + " pixels differ; " + first;
}

}

TEST_CASE("a game's shader compiles for every backend and the CPU") {
    const render::ShaderSource source{.path = "shaders/sway.hlsl",
                                      .code = R"(// Sways and tints.
void vertex() {
    VERTEX.x += offset * UV.y;
}

void fragment() {
    COLOR = texture(TEXTURE, UV) * tint * texture(ramp, UV);
}
)",
                                      .params = {{.name = "offset", .components = 1, .slot = 0},
                                                 {.name = "ramp", .components = 0, .slot = 1},
                                                 {.name = "tint", .components = 4, .slot = 1}}};
    const render::CompiledShader shader = compiled(source);
    CHECK_FALSE(shader.spirv_vertex.empty());
    CHECK_FALSE(shader.spirv_fragment.empty());
    CHECK(shader.spirv_vertex.front() == 0x07230203U);
    CHECK(shader.msl_vertex.find("vs_main") != std::string::npos);
    CHECK(shader.msl_fragment.find("fs_main") != std::string::npos);
    CHECK(shader.glsl_vertex.starts_with("#version 300 es"));
    CHECK(shader.glsl_fragment.find("precision highp float;") != std::string::npos);
    CHECK(shader.glsl_fragment.find("texture1") != std::string::npos);
    CHECK(shader.glsl_vertex.find("v_uv") != std::string::npos);
    CHECK(shader.wgsl_vertex.find("@vertex") != std::string::npos);
    CHECK(shader.wgsl_vertex.find("@group(1u) @binding(1u)") != std::string::npos);
    CHECK(shader.wgsl_fragment.find("@fragment") != std::string::npos);
    CHECK(shader.wgsl_fragment.find("@group(2u) @binding(1u) var") != std::string::npos);
    CHECK(shader.wgsl_fragment.find("@group(2u) @binding(9u) var") != std::string::npos);
    CHECK(shader.hlsl.find("#line 1 \"shaders/sway.hlsl\"") != std::string::npos);
    CHECK_FALSE(shader.cpu_vertex.empty());
    CHECK_FALSE(shader.cpu_fragment.empty());
    CHECK(render::ShaderVm::load(shader.cpu_vertex).ok());
    CHECK(render::ShaderVm::load(shader.cpu_fragment).ok());
    CHECK_FALSE(shader.normal_map_used);
    CHECK_FALSE(shader.specular_used);

    const render::CompiledShader lit =
        compiled({.path = "lit.hlsl",
                  .code = "void fragment() {\n    NORMAL_MAP = float3(1.0, 0.5, 0.5);\n"
                          "    SPECULAR_SHININESS.a = 0.5;\n}\n",
                  .params = {}});
    CHECK(lit.cpu_vertex.empty());
    CHECK(lit.normal_map_used);
    CHECK(lit.specular_used);
    const render::CompiledShader plain = compiled(
        {.path = "plain.hlsl", .code = "// void fragment() { NORMAL_MAP = 1.0; }\n", .params = {}});
    CHECK(plain.cpu_vertex.empty());
    CHECK_FALSE(plain.normal_map_used);
}

TEST_CASE("shader errors name the game's file and line") {
    CHECK(error_of({.path = "shaders/bad.hlsl",
                    .code = "void fragment() {\n    COLOR = colr;\n}\n",
                    .params = {}}) == "shaders/bad.hlsl:2: 'colr' : unknown variable");
    const std::string wrong = error_of(
        {.path = "shaders/bad.hlsl", .code = "void fragment(float4 c) {\n}\n", .params = {}});
    CHECK(wrong.starts_with("shaders/bad.hlsl: "));
    CHECK(wrong.find("fragment(), compute(), and vertex() take nothing and return void") !=
          std::string::npos);
    CHECK(error_of({.path = "a.hlsl",
                    .code = "void fragment() {\n\n    COLOR = amount.xyzw;\n}\n",
                    .params = {{.name = "amount", .components = 1, .slot = 0}}})
              .starts_with("a.hlsl:3: "));
}

TEST_CASE("render::compile_shader keeps compiles by source") {
    REQUIRE(render::has_shader_compiler());
    const render::ShaderSource source{
        .path = "kept.hlsl", .code = "void fragment() { COLOR.rgb *= 0.5; }\n", .params = {}};
    auto first = render::compile_shader(source);
    auto again = render::compile_shader(source);
    REQUIRE(first.ok());
    REQUIRE(again.ok());
    CHECK(first.value() == again.value());
    render::ShaderSource changed = source;
    changed.code += "\n";
    auto other = render::compile_shader(changed);
    REQUIRE(other.ok());
    CHECK(other.value() != first.value());
}

TEST_CASE("param names the code around a shader takes are reserved, and the rest compile") {
    const std::vector<std::string> globals = canvas_globals();
    CHECK(globals.size() > 20);
    for (const std::string& name : globals) {
        CAPTURE(name);
        CHECK(render::shader_name_reserved(name));
    }
    for (const char* name :
         {"float", "float3", "float4x4", "uint2", "half", "bool4", "return", "sampler", "lerp",
          "length", "smoothstep", "texture", "pixel", "gl_position", "a__b"}) {
        CAPTURE(name);
        CHECK(render::shader_name_reserved(name));
    }
    for (const char* name : {"amount", "edge_color", "speed", "float5", "floaty", "noise_map"}) {
        CAPTURE(name);
        CHECK_FALSE(render::shader_name_reserved(name));
    }

    const shader_compiler::Wrapped wrapped =
        shader_compiler::wrap({.path = "probe.hlsl", .code = "", .params = {}});
    std::set<std::string> free;
    for (const std::string* code : {&wrapped.gpu, &wrapped.cpu_fragment}) {
        std::string word;
        for (const char c : *code + " ") {
            if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_') {
                word += c;
                continue;
            }
            const bool lowercase = !word.empty() && std::ranges::all_of(word, [](char k) {
                return (k >= 'a' && k <= 'z') || (k >= '0' && k <= '9') || k == '_';
            });
            if (lowercase && (word[0] < '0' || word[0] > '9') &&
                !render::shader_name_reserved(word)) {
                free.insert(word);
            }
            word.clear();
        }
    }
    CHECK(free.size() > 20);
    std::vector<std::string> names(free.begin(), free.end());
    for (std::size_t first = 0; first < names.size(); first += render::kShaderWindConstant) {
        render::ShaderSource source{.path = "probe.hlsl", .code = {}, .params = {}};
        std::string sum = "0.0";
        for (std::size_t i = first; i < std::min(names.size(), first + render::kShaderWindConstant);
             ++i) {
            source.params.push_back(
                {.name = names[i], .components = 1, .slot = static_cast<std::uint32_t>(i - first)});
            sum += " + " + names[i];
        }
        source.code = "void fragment() {\n    COLOR.r += (" + sum + ") * 0.0;\n}\n";
        CAPTURE(source.code);
        CHECK(error_of(source) == "(compiled)");
    }
}

render::CompiledShader sway() {
    return compiled({.path = "shaders/sway.hlsl",
                     .code = "void vertex() {\n    VERTEX.x += offset;\n}\n"
                             "void fragment() {\n    if (UV.x > 0.5) {\n        discard;\n    }\n"
                             "    COLOR = texture(ramp, UV) * ddx(UV.x) * TIME;\n}\n",
                     .params = {{.name = "offset", .components = 1, .slot = 0},
                                {.name = "ramp", .components = 0, .slot = 1}}});
}

TEST_CASE("WGSL takes derivatives where HLSL does") {
    const render::CompiledShader shader = sway();
    CHECK(shader.wgsl_fragment.find("diagnostic(off, derivative_uniformity)") != std::string::npos);
    CHECK(shader.wgsl_fragment.find("dpdx") != std::string::npos);
}

#if defined(_WIN32)
TEST_CASE("a game's shader compiles with Windows' HLSL compiler") {
    const render::CompiledShader shader = sway();
    for (const auto& [entry, target] : {std::pair{"vs_main", "vs_5_1"}, {"fs_main", "ps_5_1"}}) {
        const auto result = render::detail::compile_hlsl(shader.hlsl, entry, target);
        CHECK_MESSAGE(result.ok(), entry, ": ", (result.ok() ? "" : result.error().message));
    }
}
#endif

TEST_CASE("a shader material gives its params slots in name order and the time the last constant") {
    const canvas::CanvasMaterial dissolve = material(R"({
      "format": 1,
      "light_mode": "unshaded",
      "params": {
        "amount": {"type": "float", "value": 0.25, "min": 0, "max": 1},
        "edge": {"type": "color", "value": [1, 0.5, 0]},
        "noise_map": {"type": "texture", "value": "noise.png", "repeat": true},
        "offset": {"type": "vec2", "value": [3, 4]},
        "ramp": {"type": "texture"}
      },
      "shader": "shaders/dissolve.hlsl"
    })");
    CHECK(dissolve.shader == "shaders/dissolve.hlsl");
    CHECK(dissolve.light_mode == render::LightMode::Unshaded);
    CHECK(dissolve.program.code.empty());
    REQUIRE(dissolve.program.constants.size() == render::cpu_shader::kConstants);
    CHECK(dissolve.time_constant == render::kShaderTimeConstant);
    CHECK(dissolve.params.at("amount").slot == 0U);
    CHECK(dissolve.params.at("edge").slot == 1U);
    CHECK(dissolve.params.at("offset").slot == 2U);
    CHECK(dissolve.params.at("noise_map").slot == 1U);
    CHECK(dissolve.params.at("ramp").slot == 2U);
    CHECK(dissolve.program.constants[0] == Color{0.25F, 0.25F, 0.25F, 0.25F});
    CHECK(dissolve.program.constants[1] == Color{1.0F, 0.5F, 0.0F, 1.0F});
    CHECK(dissolve.program.constants[2] == Color{3.0F, 4.0F, 0.0F, 0.0F});
    CHECK(dissolve.compiled == nullptr);

    const render::ShaderSource source = canvas::shader_source(dissolve, "code");
    CHECK(source.path == "shaders/dissolve.hlsl");
    CHECK(source.code == "code");
    REQUIRE(source.params.size() == 5);
    CHECK(source.params[0] ==
          render::ShaderSource::Param{.name = "amount", .components = 1, .slot = 0});
    CHECK(source.params[1] ==
          render::ShaderSource::Param{.name = "edge", .components = 4, .slot = 1});
    CHECK(source.params[2] ==
          render::ShaderSource::Param{.name = "noise_map", .components = 0, .slot = 1});
    CHECK(source.params[3] ==
          render::ShaderSource::Param{.name = "offset", .components = 2, .slot = 2});

    auto instance = canvas::instantiate(dissolve, {{"amount", json::Value(0.75)}}, 2.5);
    REQUIRE(instance.ok());
    CHECK(instance.value().shader == "shaders/dissolve.hlsl");
    CHECK(instance.value().program.constants[0] == Color{0.75F, 0.75F, 0.75F, 0.75F});
    CHECK(instance.value().program.constants[render::kShaderTimeConstant][0] == 2.5F);
    CHECK(instance.value().textures[0].path == "noise.png");
    CHECK(instance.value().textures[0].repeat);
    CHECK(instance.value().textures[1].path.empty());
}

TEST_CASE("shader material mistakes point at the bad value") {
    const std::string shader = R"("shader": "shaders/a.hlsl")";
    CHECK(first_error(R"({"format": 1, "shader": "shaders/a.glsl"})") ==
          "/shader: expected the path of an .hlsl file or a .texture.json graph inside the "
          "project folder, separated by '/', with no \".\" or \"..\" parts");
    CHECK(first_error(R"({"format": 1, "shader": "../a.hlsl"})").starts_with("/shader: "));
    CHECK(first_error(R"({"format": 1, "color": "color", )" + shader + "}") ==
          "/color: a material with a shader has no color; the shader colors the pixels");
    CHECK(first_error(R"({"format": 1, "nodes": {"a": {"op": "mul", "args": [1, 2]}}, )" + shader +
                      "}") ==
          "/nodes: a material with a shader has no nodes; the shader colors the pixels");
    CHECK(first_error(R"({"format": 1, "params": {"length": {"type": "float"}}, )" + shader +
                      "}") == "/params/length: \"length\" is taken in shaders, by HLSL or the "
                              "code around the shader; name the param something else");
    CHECK(first_error(R"({"format": 1, "params": {"normal": {"type": "texture"}}, )" + shader + "}")
              .starts_with("/params/normal: \"normal\" is taken"));
    CHECK(first_error(R"({"format": 1, "params": {"normal": {"type": "float"}}, )" + shader +
                      "}") == "(valid)");
    std::string many = R"({"format": 1, "params": {)";
    for (int i = 0; i < 32; ++i) {
        many += (i == 0 ? "" : ", ") + std::string("\"p") + (i < 10 ? "0" : "") +
                std::to_string(i) + R"(": {"type": "float"})";
    }
    CHECK(first_error(many + "}, " + shader + "}") ==
          "/params/p30: a shader reads at most 30 number params");
    CHECK(
        first_error(R"({"format": 1, "params": {"a": {"type": "texture"}, "b": {"type": "texture"},
        "c": {"type": "texture"}, "d": {"type": "texture"}}, )" +
                    shader + "}") == "/params/d: a material samples at most 3 textures of its "
                                     "own, besides the sprite's");
    CHECK(first_error(R"({"format": 1, "compiled": {"cpu_fragment": ""}})") ==
          "/compiled: only a material with a shader has compiled code");
    CHECK(first_error(R"({"format": 1, "compiled": {"cpu_fragment": "%%"}, )" + shader + "}") ==
          "/compiled/cpu_fragment: expected SPIR-V in base64");
}

TEST_CASE("check_material_shader compiles a material's shader and reports each error at /shader") {
    std::map<std::string, std::string, std::less<>> files{
        {"shaders/good.hlsl", "void fragment() {\n    COLOR *= tint;\n}\n"},
        {"shaders/bad.hlsl", "void fragment() {\n    COLOR *= tnt;\n}\n"}};
    const auto check = [&](std::string_view file) {
        std::vector<std::string> out;
        for (const json::ValidationError& error : canvas::check_material_shader(
                 parse(R"({"format": 1, "params": {"tint": {"type": "color"}}, "shader": ")" +
                       std::string(file) + "\"}"),
                 reader(files))) {
            out.push_back(error.path + ": " + error.message);
        }
        return out;
    };
    CHECK(check("shaders/good.hlsl").empty());
    CHECK(check("shaders/bad.hlsl") ==
          std::vector<std::string>{"/shader: shaders/bad.hlsl:2: 'tnt' : unknown variable"});
    CHECK(check("shaders/gone.hlsl") ==
          std::vector<std::string>{"/shader: no file shaders/gone.hlsl"});
    CHECK(canvas::check_material_shader(parse(R"({"format": 1})"), reader(files)).empty());
}

TEST_CASE("compiled shaders go into material files with the backends asked for, and come back") {
    const render::CompiledShader shader =
        compiled({.path = "shaders/a.hlsl",
                  .code = "void vertex() { VERTEX.y += 1.0; }\n"
                          "void fragment() { NORMAL_MAP = float3(0.5, 0.5, 1.0); }\n",
                  .params = {}});
    json::Value doc = parse(R"({"format": 1, "shader": "shaders/a.hlsl"})");
    doc["compiled"] = canvas::compiled_shader_json(shader);
    CHECK(canvas::validate_material(doc).empty());
    const canvas::CanvasMaterial everything = material(json::write(doc));
    REQUIRE(everything.compiled != nullptr);
    CHECK(*everything.compiled == shader);
    const std::map<std::string, std::string, std::less<>> none;
    auto found = canvas::compile_material_shader(everything, reader(none));
    REQUIRE(found.ok());
    CHECK(found.value() == everything.compiled);

    doc["compiled"] = canvas::compiled_shader_json(
        shader, {.spirv = false, .msl = true, .glsl = false, .hlsl = false});
    CHECK(doc.find("compiled")->find("spirv_fragment") == nullptr);
    CHECK(doc.find("compiled")->find("hlsl") == nullptr);
    CHECK(doc.find("compiled")->find("normal_map_used")->as_bool());
    const canvas::CanvasMaterial metal = material(json::write(doc));
    REQUIRE(metal.compiled != nullptr);
    CHECK(metal.compiled->spirv_fragment.empty());
    CHECK(metal.compiled->glsl_fragment.empty());
    CHECK(metal.compiled->msl_fragment == shader.msl_fragment);
    CHECK(metal.compiled->cpu_vertex == shader.cpu_vertex);
    CHECK(metal.compiled->cpu_fragment == shader.cpu_fragment);
    CHECK(metal.compiled->normal_map_used);
}

TEST_CASE("evaluate runs a shader's fragment() with its params, textures and discards") {
    std::map<std::string, std::string, std::less<>> files{
        {"shaders/cut.hlsl", R"(// Drops the right half; the left is the ramp times tint, plus
// the time in blue.
void fragment() {
    if (UV.x > cut) {
        discard;
    }
    COLOR = texture(ramp, UV) * tint * COLOR;
    COLOR.b = TIME * 0.1 + TEXTURE_PIXEL_SIZE.x;
}
)"}};
    canvas::CanvasMaterial cut = material(R"({
      "format": 1,
      "params": {
        "cut": {"type": "float", "value": 0.75},
        "ramp": {"type": "texture", "value": "ramp.png", "filter": "nearest"},
        "tint": {"type": "color", "value": [1, 0.5, 1, 1]}
      },
      "shader": "shaders/cut.hlsl"
    })");
    auto instance = canvas::instantiate(cut, {}, 2.0);
    REQUIRE(instance.ok());
    const std::array<std::array<float, 2>, 3> uvs{{{0.1F, 0.5F}, {0.6F, 0.5F}, {0.9F, 0.5F}}};
    const render::Image ramp{.width = 2, .height = 1, .pixels = {255, 255, 0, 255, 0, 255, 0, 255}};
    const render::Image sprite{
        .width = 4, .height = 4, .pixels = std::vector<std::uint8_t>(64, 255)};
    const canvas::ImageSource images =
        [&](const std::string& path) -> slash::Result<const render::Image*> {
        return path == "ramp.png" ? &ramp : &sprite;
    };
    const canvas::PixelInputs inputs{.color = {1.0F, 1.0F, 1.0F, 0.5F}, .frag_coord = {}};
    auto missing = canvas::evaluate(instance.value(), "sprite.png", render::Filter::Nearest, inputs,
                                    uvs, images);
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().message == "shaders/cut.hlsl: the shader isn't compiled");

    auto shader = canvas::compile_material_shader(cut, reader(files));
    REQUIRE_MESSAGE(shader.ok(), (shader.ok() ? "" : shader.error().message));
    instance.value().compiled = shader.value();
    auto colors = canvas::evaluate(instance.value(), "sprite.png", render::Filter::Nearest, inputs,
                                   uvs, images);
    REQUIRE_MESSAGE(colors.ok(), (colors.ok() ? "" : colors.error().message));
    REQUIRE(colors.value().size() == 3);
    CHECK(near(colors.value()[0], {1.0F, 0.5F, 0.45F, 0.5F}));
    CHECK(near(colors.value()[1], {0.0F, 0.5F, 0.45F, 0.5F}));
    CHECK(colors.value()[2] == Color{});
    auto wide = canvas::instantiate(cut, {{"cut", json::Value(1.0)}}, 2.0);
    REQUIRE(wide.ok());
    wide.value().compiled = shader.value();
    colors =
        canvas::evaluate(wide.value(), "sprite.png", render::Filter::Nearest, inputs, uvs, images);
    REQUIRE(colors.ok());
    CHECK(near(colors.value()[2], {0.0F, 0.5F, 0.45F, 0.5F}));
}

TEST_CASE("every device draws a game's shader as the software device does") {
    const render::CompiledShader shader =
        compiled({.path = "shaders/probe.hlsl",
                  .code = R"(// Reads every built-in.
void vertex() {
    VERTEX.x += offset * UV.y; // the bottom leans right
    COLOR.g *= 0.5;
}

float stripe(float x) {
    return step(0.5, frac(x * 4.0));
}

void fragment() {
    if (UV.x > cut) {
        discard;
    }
    float4 shade = texture(ramp, UV * 2.0);
    COLOR = COLOR * shade * gain;
    COLOR.rgb += float3(stripe(FRAGCOORD.x / 32.0) * 0.25, TIME * 0.1,
                        TEXTURE_PIXEL_SIZE.x * 2.0);
}
)",
                  .params = {
                      {.name = "cut", .components = 1, .slot = 0},
                      {.name = "gain", .components = 4, .slot = 1},
                      {.name = "offset", .components = 1, .slot = 2},
                      {.name = "ramp", .components = 0, .slot = 1},
                  }});
    std::vector<std::uint8_t> checker;
    for (std::uint32_t y = 0; y < 4; ++y) {
        for (std::uint32_t x = 0; x < 4; ++x) {
            const std::uint8_t gray = ((x + y) % 2 == 0) ? 230 : 160;
            checker.insert(checker.end(), {gray, gray, gray, 255});
        }
    }
    const std::vector<std::uint8_t> ramp{40, 40, 40, 255, 120, 90, 60, 255, 200, 160, 120, 255};

    std::optional<render::Image> software;
    for (const auto& device : drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto made = device->create_shader(shader);
        REQUIRE_MESSAGE(made.ok(), (made.ok() ? "" : made.error().message));
        auto target = device->create_texture(
            {.width = 32, .height = 32, .filter = render::Filter::Nearest, .render_target = true});
        auto texture = device->create_texture(
            {.width = 4, .height = 4, .filter = render::Filter::Nearest, .render_target = false},
            checker);
        auto ramp_texture = device->create_texture(
            {.width = 3, .height = 1, .filter = render::Filter::Linear, .render_target = false},
            ramp);
        REQUIRE(target.ok());
        REQUIRE(texture.ok());
        REQUIRE(ramp_texture.ok());
        render::Material material;
        material.shader = made.value();
        material.program.constants.assign(render::cpu_shader::kConstants, {});
        material.program.constants[0] = {0.8F, 0.8F, 0.8F, 0.8F};
        material.program.constants[1] = {1.2F, 1.0F, 0.9F, 1.0F};
        material.program.constants[2] = {6.25F, 6.25F, 6.25F, 6.25F};
        material.program.constants[render::kShaderTimeConstant] = {1.5F, 0.0F, 0.0F, 0.0F};
        material.textures[0] = {.texture = ramp_texture.value(), .repeat = true};
        const std::array<std::uint8_t, 4> tint{255, 200, 220, 255};
        const std::vector<render::Vertex2D> quad{
            {.x = 3.0F, .y = 3.0F, .u = 0.0F, .v = 0.0F, .rgba = tint},
            {.x = 23.0F, .y = 3.0F, .u = 1.0F, .v = 0.0F, .rgba = tint},
            {.x = 3.0F, .y = 29.0F, .u = 0.0F, .v = 1.0F, .rgba = tint},
            {.x = 23.0F, .y = 3.0F, .u = 1.0F, .v = 0.0F, .rgba = tint},
            {.x = 23.0F, .y = 29.0F, .u = 1.0F, .v = 1.0F, .rgba = tint},
            {.x = 3.0F, .y = 29.0F, .u = 0.0F, .v = 1.0F, .rgba = tint}};
        REQUIRE(device
                    ->begin_frame({.target = target.value(),
                                   .clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F},
                                   .view = {}})
                    .ok());
        REQUIRE(device->draw(texture.value(), quad, material).ok());
        REQUIRE(device->end_frame().ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        if (!software) {
            software = image.value();
            const auto at = [&](std::uint32_t x, std::uint32_t y) {
                const std::size_t i = ((std::size_t{y} * 32) + x) * 4;
                return Rgba{software->pixels[i], software->pixels[i + 1], software->pixels[i + 2],
                            software->pixels[i + 3]};
            };
            CHECK(at(1, 1) == Rgba{0, 0, 0, 255});
            CHECK(at(4, 4) != Rgba{0, 0, 0, 255});
            CHECK(at(4, 28) == Rgba{0, 0, 0, 255});
            CHECK(at(24, 28) != Rgba{0, 0, 0, 255});
            CHECK(at(21, 4) == Rgba{0, 0, 0, 255});
        } else {
            CHECK_MESSAGE(images_match(image.value(), *software).empty(),
                          images_match(image.value(), *software));
        }
        device->destroy_shader(made.value());
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .view = {}}).ok());
        CHECK_FALSE(device->draw(texture.value(), quad, material).ok());
        REQUIRE(device->end_frame().ok());
    }
}

TEST_CASE("shader compiler optimizes SPIR-V across shader families with safe fallback") {
    const auto check_family = [](const render::ShaderSource& source, bool expect_glsl) {
        CAPTURE(source.path);
        const auto unopt_res = shader_compiler::compile_with(source, {.optimize = false});
        const auto opt_res = shader_compiler::compile_with(source, {.optimize = true});
        const auto default_res = shader_compiler::compile(source);
        REQUIRE_MESSAGE(unopt_res.ok(), (unopt_res.ok() ? "" : unopt_res.error().message));
        REQUIRE_MESSAGE(opt_res.ok(), (opt_res.ok() ? "" : opt_res.error().message));
        REQUIRE_MESSAGE(default_res.ok(), (default_res.ok() ? "" : default_res.error().message));
        const render::CompiledShader& unopt = unopt_res.value();
        const render::CompiledShader& opt = opt_res.value();
        CHECK(opt == default_res.value());
        CHECK(shader_compiler::validate_spirv(opt.spirv_vertex).empty());
        CHECK(shader_compiler::validate_spirv(opt.spirv_fragment).empty());
        CHECK(shader_compiler::validate_spirv(opt.cpu_fragment).empty());
        CHECK(opt.spirv_fragment.size() < unopt.spirv_fragment.size());
        CHECK(opt.cpu_fragment.size() < unopt.cpu_fragment.size());
        CHECK(render::ShaderVm::load(opt.cpu_fragment).ok());
        CHECK_FALSE(opt.msl_vertex.empty());
        CHECK_FALSE(opt.msl_fragment.empty());
        CHECK_FALSE(opt.wgsl_vertex.empty());
        CHECK_FALSE(opt.wgsl_fragment.empty());
        if (expect_glsl) {
            CHECK(opt.glsl_vertex.starts_with("#version 300 es"));
            CHECK(opt.glsl_fragment.starts_with("#version 300 es"));
        }
        MESSAGE(source.path << " frag words: " << unopt.spirv_fragment.size() << " -> "
                            << opt.spirv_fragment.size() << " (cpu: " << unopt.cpu_fragment.size()
                            << " -> " << opt.cpu_fragment.size() << ")");
        return std::pair{unopt, opt};
    };

    const auto [canvas_unopt, canvas_opt] = check_family({.path = "shaders/opt_canvas.hlsl",
                                                          .code = R"(float dead_math(float x) {
    float a = x * 3.0 + 1.0;
    return a * a - 2.0 * a + 1.0;
}
void fragment() {
    float unused = dead_math(UV.x + UV.y);
    float gain = 0.25 + 0.25;
    if (false) {
        COLOR.rgb = float3(unused, unused, unused);
    } else {
        COLOR.rgb = texture(TEXTURE, UV).rgb * gain;
    }
}
)",
                                                          .type = render::ShaderType::Canvas,
                                                          .params = {}},
                                                         true);

    (void)check_family({.path = "shaders/opt_compositor.hlsl",
                        .code = R"(float dead_term(float v) {
    return (v * 5.0 + 2.0) * (v + 3.0);
}
void fragment() {
    float unused = dead_term(SCREEN_UV.x);
    float scale = 0.5 * 1.5;
    if (false) {
        COLOR.rgb = float3(unused, 0.0, 0.0);
    } else {
        COLOR.rgb = COLOR.rgb * scale;
    }
}
)",
                        .type = render::ShaderType::Compositor,
                        .params = {}},
                       false);

    const render::ShaderSource graph_source{.path = "shaders/opt_graph.hlsl",
                                            .code = R"(#define FNL_STATIC_TABLES
#include "texture_graph_common.hlsl"
#define TG(name) tg_ ## name
#define TG_OP 5
#define TG_OP_VALUE 5u
#define TG_PARAM(tg_i) ((tg_i) < 2u ? 4.0 : 0.0)
#define TG_WIDTH 8
#define TG_HEIGHT 8
#define TG_TILING true
#define TG_HAS_INPUT(tg_k) false
#define TG_INPUT(tg_k, tg_x, tg_y) float4(0.0, 0.0, 0.0, 1.0)
#define TG_IMAGE_WIDTH 1
#define TG_IMAGE_HEIGHT 1
#define TG_IMAGE(tg_x, tg_y) float4(0.0, 0.0, 0.0, 1.0)
#include "texture_graph_ops.hlsl"
void fragment() {
    float dead_v = (UV.x * 7.0 + 3.0) * (UV.y + 2.0);
    float4 c = tg_run_pixel((int)floor(UV.x * 8.0), (int)floor(UV.y * 8.0));
    if (false) {
        c = float4(dead_v, dead_v, dead_v, 1.0);
    }
    COLOR = c;
}
)",
                                            .type = render::ShaderType::Canvas,
                                            .params = {}};
    const auto graph_unopt = shader_compiler::compile_with(graph_source, {.optimize = false});
    const auto graph_opt = shader_compiler::compile_with(graph_source, {.optimize = true});
    const auto graph_default = shader_compiler::compile(graph_source);
    REQUIRE_MESSAGE(graph_unopt.ok(), (graph_unopt.ok() ? "" : graph_unopt.error().message));
    REQUIRE_MESSAGE(graph_opt.ok(), (graph_opt.ok() ? "" : graph_opt.error().message));
    REQUIRE_MESSAGE(graph_default.ok(), (graph_default.ok() ? "" : graph_default.error().message));
    CHECK(graph_opt.value() == graph_default.value());
    CHECK(shader_compiler::validate_spirv(graph_opt.value().spirv_vertex).empty());
    CHECK(shader_compiler::validate_spirv(graph_opt.value().spirv_fragment).empty());
    CHECK(shader_compiler::validate_spirv(graph_opt.value().cpu_fragment).empty());
    CHECK(graph_opt.value().spirv_fragment.size() < graph_unopt.value().spirv_fragment.size());
    CHECK(graph_opt.value().cpu_fragment.size() < graph_unopt.value().cpu_fragment.size());
    CHECK(render::ShaderVm::load(graph_unopt.value().cpu_fragment).ok());
    CHECK(render::ShaderVm::load(graph_opt.value().cpu_fragment).ok());
    CHECK_FALSE(graph_opt.value().msl_fragment.empty());
    CHECK(graph_opt.value().glsl_fragment.starts_with("#version 300 es"));
    CHECK_FALSE(graph_opt.value().wgsl_fragment.empty());
    MESSAGE("shaders/opt_graph.hlsl frag words: "
            << graph_unopt.value().spirv_fragment.size() << " -> "
            << graph_opt.value().spirv_fragment.size()
            << " (cpu: " << graph_unopt.value().cpu_fragment.size() << " -> "
            << graph_opt.value().cpu_fragment.size() << ")");

    const auto draw_canvas = [](const render::CompiledShader& shader) {
        auto device = render::create_software_device();
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true});
        const std::array<std::uint8_t, 4> texel{200, 100, 50, 255};
        auto tex = device->create_texture({.width = 1, .height = 1}, texel);
        auto made = device->create_shader(shader);
        REQUIRE(target.ok());
        REQUIRE(tex.ok());
        REQUIRE(made.ok());
        render::Material material;
        material.shader = made.value();
        const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
        const std::vector<render::Vertex2D> quad{
            {.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F, .rgba = white},
            {.x = 8.0F, .y = 0.0F, .u = 1.0F, .v = 0.0F, .rgba = white},
            {.x = 0.0F, .y = 8.0F, .u = 0.0F, .v = 1.0F, .rgba = white},
            {.x = 8.0F, .y = 0.0F, .u = 1.0F, .v = 0.0F, .rgba = white},
            {.x = 8.0F, .y = 8.0F, .u = 1.0F, .v = 1.0F, .rgba = white},
            {.x = 0.0F, .y = 8.0F, .u = 0.0F, .v = 1.0F, .rgba = white}};
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .view = {}}).ok());
        REQUIRE(device->draw(tex.value(), quad, material).ok());
        REQUIRE(device->end_frame().ok());
        auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        return img.value();
    };
    const render::Image expected_img = draw_canvas(canvas_unopt);
    const render::Image actual_img = draw_canvas(canvas_opt);
    CHECK(actual_img.pixels == expected_img.pixels);
    CHECK(std::abs(static_cast<int>(actual_img.pixels[0]) - 100) <= 1);
    CHECK(std::abs(static_cast<int>(actual_img.pixels[1]) - 50) <= 1);
    CHECK(std::abs(static_cast<int>(actual_img.pixels[2]) - 25) <= 1);

    const render::Image graph_expected_img = draw_canvas(graph_unopt.value());
    const render::Image graph_actual_img = draw_canvas(graph_opt.value());
    CHECK(graph_actual_img.pixels == graph_expected_img.pixels);
    CHECK(graph_actual_img.pixels[0] == 0);
    CHECK(graph_actual_img.pixels[2U * 4U] == 255);

    const std::vector<std::uint32_t> broken{0xDEADBEEFU, 1U, 2U};
    CHECK(shader_compiler::optimize_spirv(broken) == broken);
    CHECK(shader_compiler::optimize_spirv({}).empty());

    const auto& loadable = canvas_unopt.cpu_fragment;
    CHECK(shader_compiler::detail::select_cpu_module(loadable, {}) == loadable);
    CHECK(shader_compiler::detail::select_cpu_module(loadable, broken) == loadable);
    CHECK(shader_compiler::detail::select_cpu_module(loadable, canvas_opt.cpu_fragment) ==
          canvas_opt.cpu_fragment);
    CHECK(shader_compiler::detail::select_cpu_module(broken, {}) == broken);

    const render::ShaderSource rejected_cpu{
        .path = "shaders/opt_rejected_cpu.hlsl",
        .code = R"(TextureCube<float4> bad_cube : register(t4, space2);
SamplerState bad_cube_sampler : register(s4, space2);
void fragment() {
    COLOR = bad_cube.Sample(bad_cube_sampler, float3(UV, 1.0));
}
)",
        .type = render::ShaderType::Canvas,
        .params = {}};
    for (const bool optimize : {false, true}) {
        CAPTURE(optimize);
        const auto rejected = shader_compiler::compile_with(rejected_cpu, {.optimize = optimize});
        CHECK_FALSE(rejected.ok());
        if (!rejected.ok()) {
            CAPTURE(rejected.error().message);
            CHECK(rejected.error().message.find("the CPU can't run it") != std::string::npos);
            CHECK(rejected.error().message.find("isn't a plain Texture2D") != std::string::npos);
        }
    }
}

TEST_CASE("compute compositor shaders compile for every backend with expected bindings") {
    for (const char* name : {"PIXEL", "TARGET_SIZE", "compute", "cs_main", "compositor_out0",
                             "compositor_out1", "compositor_out2", "compositor_out3"}) {
        CAPTURE(name);
        CHECK(render::shader_name_reserved(name, render::ShaderType::Compositor));
    }

    const render::ShaderSource source{.path = "shaders/compute_tint.hlsl",
                                      .code =
                                          R"(// discard groupshared ddx in comment must be ignored
void compute() {
    uint w = 0u;
    uint h = 0u;
    compositor_out0.GetDimensions(w, h);
    float2 checker = float2(float(PIXEL.x & 1u), float(PIXEL.y & 1u));
    float4 p = texture(lut, SCREEN_UV);
    COLOR = float4(COLOR.rgb * gain.rgb * p.rgb + float3(checker, 0.0) * 0.05, 1.0);
    COLOR1 = float4(float(PIXEL.x) / max(float(w), 1.0),
                    float(PIXEL.y) / max(float(h), 1.0),
                    float(TARGET_SIZE.x > 0u), 1.0);
}
)",
                                      .type = render::ShaderType::Compositor,
                                      .params = {{.name = "gain", .components = 4, .slot = 0},
                                                 {.name = "lut", .components = 0, .slot = 0}}};
    const render::CompiledShader shader = compiled(source);
    CHECK(shader.type == render::ShaderType::Compositor);
    CHECK(shader.compositor_compute);
    CHECK(shader.compositor_outputs == 2);
    CHECK(shader.spirv_vertex.empty());
    CHECK(shader.spirv_fragment.empty());
    CHECK(shader.glsl_vertex.empty());
    CHECK(shader.glsl_fragment.empty());
    CHECK(shader.cpu_fragment.empty());
    REQUIRE_FALSE(shader.spirv_compute.empty());
    CHECK(shader.spirv_compute.front() == 0x07230203U);
    CHECK(shader_compiler::validate_spirv(shader.spirv_compute).empty());
    REQUIRE_FALSE(shader.cpu_compute.empty());
    CHECK(shader_compiler::validate_spirv(shader.cpu_compute).empty());
    CHECK(render::ShaderVm::load(shader.cpu_compute).ok());

    REQUIRE_FALSE(shader.msl_compute.empty());
    CHECK(shader.msl_compute.find("cs_main") != std::string::npos);
    CHECK(shader.msl_compute.find("[[texture(7)]]") != std::string::npos);
    CHECK(shader.msl_compute.find("[[texture(8)]]") != std::string::npos);
    CHECK(shader.msl_compute.find("[[buffer(0)]]") != std::string::npos);

    REQUIRE_FALSE(shader.wgsl_compute.empty());
    CHECK(shader.wgsl_compute.find("texture_storage_2d<rgba16float, write>") != std::string::npos);
    CHECK(shader.wgsl_compute.find("@group(0") != std::string::npos);
    CHECK(shader.wgsl_compute.find("@group(1") != std::string::npos);
    CHECK(shader.wgsl_compute.find("@group(2") != std::string::npos);

    REQUIRE_FALSE(shader.hlsl.empty());
    CHECK(shader.hlsl.find("cs_main") != std::string::npos);
    CHECK(shader.hlsl.find("RWTexture2D<float4>") != std::string::npos);
    CHECK(shader.hlsl.find("[[vk::") == std::string::npos);
    CHECK(shader.hlsl.find("[[spv::") == std::string::npos);

    json::Value doc = parse(
        R"({"format": 1, "shader_type": "compositor", "shader": "shaders/compute_tint.hlsl"})");
    doc["compiled"] = canvas::compiled_shader_json(shader);
    CHECK(canvas::validate_material(doc).empty());
    const canvas::CanvasMaterial parsed = material(json::write(doc));
    REQUIRE(parsed.compiled != nullptr);
    CHECK(*parsed.compiled == shader);

    json::Value msl_only = parse(
        R"({"format": 1, "shader_type": "compositor", "shader": "shaders/compute_tint.hlsl"})");
    msl_only["compiled"] = canvas::compiled_shader_json(
        shader, {.spirv = false, .msl = true, .glsl = false, .wgsl = false, .hlsl = false});
    CHECK(msl_only.find("compiled")->find("spirv_compute") == nullptr);
    CHECK(msl_only.find("compiled")->find("wgsl_compute") == nullptr);
    CHECK(msl_only.find("compiled")->find("msl_compute") != nullptr);
    CHECK(msl_only.find("compiled")->find("cpu_compute") != nullptr);
    CHECK(msl_only.find("compiled")->find("compositor_compute")->as_bool());
    CHECK(canvas::validate_material(msl_only).empty());

    auto null_dev = render::create_null_device();
    CHECK(null_dev->create_shader(shader).ok());
    auto sw_dev = render::create_software_device();
    CHECK(sw_dev->create_shader(shader).ok());
    if (auto gl_dev = slash::test::gl_device(); gl_dev != nullptr) {
        CHECK(gl_dev->create_shader(shader).ok());
    }
}

TEST_CASE("fragment compositor shaders emit GLSL ES 300 with expected bindings and MRT") {
    const render::ShaderSource single{.path = "shaders/frag_comp.hlsl",
                                      .code =
                                          R"(
void fragment() {
    float4 s = screen_texture(SCREEN_UV);
    float d = depth_texture(SCREEN_UV);
    float4 n = normal_roughness_texture(SCREEN_UV);
    float4 p0 = texture(tex_a, SCREEN_UV);
    float4 p1 = texture(tex_b, SCREEN_UV);
    float4 p2 = texture(tex_c, SCREEN_UV);
    float4 p3 = texture(tex_d, SCREEN_UV);
    COLOR = s * 0.5 + float4(d, n.x, n.z, 1.0) * 0.25 + (p0 + p1 + p2 + p3) * 0.05;
}
)",
                                      .type = render::ShaderType::Compositor,
                                      .params = {{.name = "tex_a", .components = 0, .slot = 0},
                                                 {.name = "tex_b", .components = 0, .slot = 1},
                                                 {.name = "tex_c", .components = 0, .slot = 2},
                                                 {.name = "tex_d", .components = 0, .slot = 3}}};
    const render::CompiledShader out = compiled(single);
    REQUIRE_FALSE(out.glsl_vertex.empty());
    REQUIRE_FALSE(out.glsl_fragment.empty());
    CHECK(out.glsl_vertex.starts_with("#version 300 es"));
    CHECK(out.glsl_fragment.starts_with("#version 300 es"));
    CHECK(out.glsl_fragment.find("precision highp float;") != std::string::npos);
    CHECK(out.glsl_fragment.find("layout(std140) uniform Compositor") != std::string::npos);
    for (const char* name :
         {"screen", "depth", "normal_roughness", "tex0", "tex1", "tex2", "tex3"}) {
        CAPTURE(name);
        const std::string decl = std::string("uniform highp sampler2D ") + name + ";";
        CHECK(out.glsl_fragment.find(decl) != std::string::npos);
    }

    const render::ShaderSource mrt{.path = "shaders/frag_mrt.hlsl",
                                   .code =
                                       R"(
void fragment() {
    COLOR = screen_texture(SCREEN_UV);
    COLOR1 = float4(SCREEN_UV, 0.0, 1.0);
    COLOR2 = float4(0.25, 0.5, 0.75, 1.0);
}
)",
                                   .type = render::ShaderType::Compositor,
                                   .params = {}};
    const render::CompiledShader mrt_out = compiled(mrt);
    CHECK(mrt_out.compositor_outputs == 3);
    REQUIRE_FALSE(mrt_out.glsl_vertex.empty());
    REQUIRE_FALSE(mrt_out.glsl_fragment.empty());
    CHECK(mrt_out.glsl_fragment.find("layout(location = 0)") != std::string::npos);
    CHECK(mrt_out.glsl_fragment.find("layout(location = 1)") != std::string::npos);
    CHECK(mrt_out.glsl_fragment.find("layout(location = 2)") != std::string::npos);

    render::CompiledShader missing_glsl = out;
    missing_glsl.glsl_vertex.clear();
    missing_glsl.glsl_fragment.clear();
    if (auto gl_dev = slash::test::gl_device(); gl_dev != nullptr) {
        CHECK(gl_dev->create_shader(out).ok());
        CHECK_FALSE(gl_dev->create_shader(missing_glsl).ok());
    }
}

TEST_CASE("compute compositor compiler rejects fragment+compute and forbidden constructs") {
    const auto expect_fail = [](std::string_view code, std::string_view needle) {
        const std::string err = error_of({.path = "shaders/bad_compute.hlsl",
                                          .code = std::string(code),
                                          .type = render::ShaderType::Compositor,
                                          .params = {}});
        CAPTURE(code);
        CAPTURE(err);
        CHECK(err != "(compiled)");
        CHECK(err.find(needle) != std::string::npos);
    };
    expect_fail("void fragment() {}\nvoid compute() {}\n", "both fragment() and compute()");
    expect_fail("groupshared float s_val[8];\nvoid compute() { s_val[0] = 1.0; }\n", "groupshared");
    expect_fail("void compute() { GroupMemoryBarrierWithGroupSync(); }\n", "GroupMemoryBarrier");
    expect_fail("void compute() { AllMemoryBarrierWithGroupSync(); }\n", "AllMemoryBarrier");
    expect_fail("void compute() { DeviceMemoryBarrierWithGroupSync(); }\n", "DeviceMemoryBarrier");
    expect_fail("void compute() { uint x = 0u; InterlockedAdd(x, 1u); }\n", "InterlockedAdd");
    expect_fail("void compute() { discard; }\n", "discard");
    expect_fail("void compute() { clip(-1.0); }\n", "clip");
    expect_fail("void compute() { COLOR.r = ddx(SCREEN_UV.x); }\n", "ddx");
    expect_fail("void compute() { COLOR.r = ddx_coarse(SCREEN_UV.x); }\n", "ddx_coarse");
    expect_fail("void compute() { COLOR.r = ddx_fine(SCREEN_UV.x); }\n", "ddx_fine");
    expect_fail("void compute() { COLOR.r = ddy(SCREEN_UV.y); }\n", "ddy");
    expect_fail("void compute() { COLOR.r = ddy_coarse(SCREEN_UV.y); }\n", "ddy_coarse");
    expect_fail("void compute() { COLOR.r = ddy_fine(SCREEN_UV.y); }\n", "ddy_fine");
    expect_fail("void compute() { COLOR.r = fwidth(SCREEN_UV.x); }\n", "fwidth");
}

TEST_CASE(
    "ShaderVm runs compute storage writes, size queries, active lanes, and rejects unsafe SPIR-V") {
    const render::CompiledShader shader = compiled({.path = "shaders/vm_compute.hlsl",
                                                    .code = R"(void compute() {
    uint w = 0u;
    uint h = 0u;
    compositor_out0.GetDimensions(w, h);
    COLOR = float4(float(PIXEL.x), float(PIXEL.y), float(w), float(h));
}
)",
                                                    .type = render::ShaderType::Compositor,
                                                    .params = {}});
    auto vm_res = render::ShaderVm::load(shader.cpu_compute);
    REQUIRE_MESSAGE(vm_res.ok(), (vm_res.ok() ? "" : vm_res.error().message));
    render::ShaderVm vm = std::move(vm_res).value();
    render::CompositorUniforms uniforms{};
    uniforms.screen = {1.0F / 6.0F, 1.0F / 4.0F, 6.0F, 4.0F};
    uniforms.target = {1.0F / 6.0F, 1.0F / 4.0F, 6.0F, 4.0F};
    const std::array<std::span<const std::byte>, 1> buffers{std::as_bytes(std::span(&uniforms, 1))};
    std::vector<std::array<float, 4>> out(std::size_t{6} * 4U, {-1.0F, -1.0F, -1.0F, -1.0F});
    std::size_t writes = 0;
    render::ShaderVm::Textures textures;
    textures.fetch = [](std::uint32_t, std::int32_t, std::int32_t) -> Color {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    };
    textures.size = [](std::uint32_t) -> std::array<std::uint32_t, 2> { return {6U, 4U}; };
    textures.storage_size = [](std::uint32_t) -> std::array<std::uint32_t, 2> { return {6U, 4U}; };
    textures.store = [&](std::uint32_t binding, std::int32_t x, std::int32_t y, const Color& v) {
        CHECK(binding == 0U);
        REQUIRE(x >= 0);
        REQUIRE(x < 6);
        REQUIRE(y >= 0);
        REQUIRE(y < 4);
        out[(static_cast<std::size_t>(y) * 6U) + static_cast<std::size_t>(x)] = v;
        ++writes;
    };
    const std::array<std::array<std::uint32_t, 3>, render::ShaderVm::kLanes> ids{
        {{4U, 2U, 0U}, {5U, 2U, 0U}, {6U, 2U, 0U}, {7U, 2U, 0U}}};
    vm.run_compute(ids, 2U, buffers, textures);
    CHECK(writes == 2U);
    CHECK(out[(2U * 6U) + 4U] == Color{4.0F, 2.0F, 6.0F, 4.0F});
    CHECK(out[(2U * 6U) + 5U] == Color{5.0F, 2.0F, 6.0F, 4.0F});

    const auto minimal_compute_spv = [](std::uint32_t extra_storage_or_op, bool is_storage) {
        std::vector<std::uint32_t> m{
            0x07230203U,
            0x00010000U,
            0U,
            10U,
            0U,
            (2U << 16U) | 17U,
            1U,
            (3U << 16U) | 14U,
            0U,
            1U,
            (5U << 16U) | 15U,
            5U,
            1U,
            0x6E69616DU,
            0U,
            (2U << 16U) | 19U,
            2U,
            (3U << 16U) | 33U,
            3U,
            2U,
            (4U << 16U) | 21U,
            4U,
            32U,
            0U,
            (4U << 16U) | 32U,
            5U,
            is_storage ? extra_storage_or_op : 6U,
            4U,
        };
        if (is_storage) {
            m.insert(m.end(), {(4U << 16U) | 59U, 5U, 6U, extra_storage_or_op});
        }
        m.insert(m.end(), {(5U << 16U) | 54U, 2U, 1U, 0U, 3U, (2U << 16U) | 248U, 7U});
        if (!is_storage) {
            m.push_back((1U << 16U) | extra_storage_or_op);
        }
        m.insert(m.end(), {(1U << 16U) | 253U, (1U << 16U) | 56U});
        return m;
    };
    const auto wg = render::ShaderVm::load(minimal_compute_spv(4U, true));
    CHECK_FALSE(wg.ok());
    CHECK(wg.error().message.find("workgroup") != std::string::npos);
    const auto cb = render::ShaderVm::load(minimal_compute_spv(224U, false));
    CHECK_FALSE(cb.ok());
    CHECK(cb.error().message.find("control barrier") != std::string::npos);
    const auto mb = render::ShaderVm::load(minimal_compute_spv(225U, false));
    CHECK_FALSE(mb.ok());
    CHECK(mb.error().message.find("memory barrier") != std::string::npos);
    const auto at = render::ShaderVm::load(minimal_compute_spv(234U, false));
    CHECK_FALSE(at.ok());
    CHECK(at.error().message.find("atomic") != std::string::npos);
    const auto af_test = render::ShaderVm::load(minimal_compute_spv(318U, false));
    CHECK_FALSE(af_test.ok());
    CHECK(af_test.error().message.find("atomic") != std::string::npos);
    const auto af_clear = render::ShaderVm::load(minimal_compute_spv(319U, false));
    CHECK_FALSE(af_clear.ok());
    CHECK(af_clear.error().message.find("atomic") != std::string::npos);
    const auto af_add = render::ShaderVm::load(minimal_compute_spv(6035U, false));
    CHECK_FALSE(af_add.ok());
    CHECK(af_add.error().message.find("atomic") != std::string::npos);
}

TEST_CASE("compute compositor allows lookalike identifiers, divergent returns, and loops") {
    const render::CompiledShader safe_names = compiled({.path = "shaders/cs_safe_names.hlsl",
                                                        .code = R"(void compute() {
    float discard_count = 0.25;
    float my_clip = 0.5;
    float ddx_factor = 0.1;
    float fwidth_scale = 0.2;
    float groupshared_flag = 0.0;
    if (PIXEL.x == 0u) {
        COLOR = float4(discard_count, my_clip, ddx_factor + fwidth_scale, 1.0);
        return;
    }
    float acc = groupshared_flag;
    for (uint i = 0u; i < PIXEL.x; ++i) {
        acc += 0.1;
    }
    COLOR = float4(acc, my_clip, discard_count, 1.0);
}
)",
                                                        .type = render::ShaderType::Compositor,
                                                        .params = {}});
    REQUIRE(safe_names.compositor_compute);
    const render::CompiledShader other = compiled({.path = "shaders/cs_other.hlsl",
                                                   .code = R"(void compute() {
    COLOR = float4(1.0, 0.0, 0.0, 1.0);
}
)",
                                                   .type = render::ShaderType::Compositor,
                                                   .params = {}});
    CHECK(render::shader_hash(safe_names) != render::shader_hash(other));

    auto vm_res = render::ShaderVm::load(safe_names.cpu_compute);
    REQUIRE_MESSAGE(vm_res.ok(), (vm_res.ok() ? "" : vm_res.error().message));
    render::ShaderVm vm = std::move(vm_res).value();
    render::CompositorUniforms uniforms{};
    uniforms.screen = {0.25F, 1.0F, 4.0F, 1.0F};
    uniforms.target = {0.25F, 1.0F, 4.0F, 1.0F};
    const std::array<std::span<const std::byte>, 1> buffers{std::as_bytes(std::span(&uniforms, 1))};
    std::array<Color, 4> out{};
    render::ShaderVm::Textures textures;
    textures.fetch = [](std::uint32_t, std::int32_t, std::int32_t) -> Color {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    };
    textures.size = [](std::uint32_t) -> std::array<std::uint32_t, 2> { return {4U, 1U}; };
    textures.storage_size = [](std::uint32_t) -> std::array<std::uint32_t, 2> { return {4U, 1U}; };
    textures.store = [&](std::uint32_t, std::int32_t x, std::int32_t, const Color& v) {
        out.at(static_cast<std::size_t>(x)) = v;
    };
    const std::array<std::array<std::uint32_t, 3>, render::ShaderVm::kLanes> ids{
        {{0U, 0U, 0U}, {1U, 0U, 0U}, {2U, 0U, 0U}, {3U, 0U, 0U}}};
    vm.run_compute(ids, 4U, buffers, textures);
    CHECK(out[0][0] == doctest::Approx(0.25F));
    CHECK(out[0][1] == doctest::Approx(0.5F));
    CHECK(out[0][2] == doctest::Approx(0.3F));
    CHECK(out[1][0] == doctest::Approx(0.1F));
    CHECK(out[2][0] == doctest::Approx(0.2F));
    CHECK(out[3][0] == doctest::Approx(0.3F));

    if (auto gl_dev = slash::test::gl_device(); gl_dev != nullptr) {
        auto shader_id = gl_dev->create_shader(safe_names);
        REQUIRE(shader_id.ok());
        auto target = gl_dev->create_texture(
            {.width = 16, .height = 16, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
        scene.effects = {
            {.shader = shader_id.value(), .callback = render::EffectCallback::PostOpaque}};
        CHECK(gl_dev
                  ->begin_frame(
                      {.target = target.value(), .clear = {0.2F, 0.4F, 0.6F, 1.0F}, .scene = scene})
                  .ok());
        CHECK(gl_dev->end_frame().ok());
        gl_dev->destroy_texture(target.value());
        gl_dev->destroy_shader(shader_id.value());
    }
}
