// Pipeline warm-up: devices list the pipelines they make, .warmup.json files keep them, and
// warm_up makes them ahead, before a frame needs them.
#include "devices.hpp"

#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/pipelines.hpp"
#include "slash/render/shader.hpp"
#include "slash/runtime/project.hpp"
#include "slash/shader_compiler/shader_compiler.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace render = slash::render;
namespace json = slash::json;
using render::PipelineKey;
using render::RenderDevice;

namespace {

std::string error_of(const auto& result) {
    return result.ok() ? "" : result.error().message;
}

// A square of side 2 facing +Z.
std::vector<render::Vertex3D> card() {
    const auto corner = [](float x, float y) {
        return render::Vertex3D{.position = {x, y, 0.0F},
                                .normal = {0.0F, 0.0F, 1.0F},
                                .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
                                .uv = {(x + 1.0F) * 0.5F, (1.0F - y) * 0.5F}};
    };
    const render::Vertex3D a = corner(-1.0F, 1.0F);
    const render::Vertex3D b = corner(1.0F, 1.0F);
    const render::Vertex3D c = corner(1.0F, -1.0F);
    const render::Vertex3D d = corner(-1.0F, -1.0F);
    return {a, b, c, a, c, d};
}

// One frame of a lit card, a blended card in front, one with a game's shader if it is given, and
// a 2D sprite over them.
void draw_frame(RenderDevice& device, render::ShaderId shader = render::ShaderId::None) {
    auto target = device.create_texture({.width = 32, .height = 32, .render_target = true});
    REQUIRE(target.ok());
    auto mesh = device.create_mesh(card(), {});
    REQUIRE(mesh.ok());
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 20.0F);
    scene.ambient = {0.3F, 0.3F, 0.3F};
    REQUIRE(
        device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    constexpr render::Mat4 kAt{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    constexpr render::Mat4 kNearer{0.5F, 0, 0, 0, 0, 0.5F, 0, 0, 0, 0, 1, 0, 0, 0, 0.5F, 1};
    REQUIRE(device.draw_mesh(mesh.value(), kAt, {.albedo = {0.9F, 0.4F, 0.2F, 1.0F}}).ok());
    const render::Material3D glass{.albedo = {0.2F, 0.4F, 0.9F, 0.5F},
                                   .transparency = render::Transparency::Alpha,
                                   .blend = render::BlendMode::Add,
                                   .cull = render::CullMode::Disabled};
    REQUIRE(device.draw_mesh(mesh.value(), kNearer, glass).ok());
    if (shader != render::ShaderId::None) {
        render::Material3D own;
        own.shader = shader;
        const auto drawn = device.draw_mesh(mesh.value(), kNearer, own);
        REQUIRE_MESSAGE(drawn.ok(), error_of(drawn));
    }
    const std::array<render::Vertex2D, 3> sprite{
        {{.x = 2, .y = 2}, {.x = 12, .y = 2}, {.x = 2, .y = 12}}};
    REQUIRE(device.draw(render::TextureId::None, sprite).ok());
    REQUIRE(device.end_frame().ok());
    device.destroy_mesh(mesh.value());
    device.destroy_texture(target.value());
}

// A spatial shader, compiled once: compiling takes a second or two.
const render::CompiledShader& red_shader() {
    static const render::CompiledShader shader = [] {
        auto compiled = slash::shader_compiler::compile(
            {.path = "shaders/red.hlsl",
             .code = "void fragment() {\n    ALBEDO = float3(0.9, 0.1, 0.1);\n}\n",
             .type = render::ShaderType::Spatial,
             .params = {}});
        REQUIRE_MESSAGE(compiled.ok(), error_of(compiled));
        return std::move(compiled).value();
    }();
    return shader;
}

bool has_pass(const std::vector<PipelineKey>& keys, std::string_view pass) {
    return std::ranges::any_of(keys, [&](const PipelineKey& key) { return key.pass == pass; });
}

} // namespace

TEST_CASE("Pipeline keys go through .warmup.json with only what differs from the defaults") {
    const std::vector<PipelineKey> keys{
        {.pass = "canvas", .target = "rgba8", .kind = "sprite"},
        {.pass = "mesh",
         .target = "rgba16f",
         .shader = "00ff00ff00ff00ff",
         .cull = render::CullMode::Disabled,
         .blend = render::BlendMode::Add,
         .blended = true,
         .clustered = true},
        {.pass = "motion", .cull = render::CullMode::Front},
    };
    const json::Value document = render::pipelines_document(keys);
    CHECK(json::write(document, json::Style::Compact) ==
          R"({"format":1,"pipelines":[{"kind":"sprite","pass":"canvas","target":"rgba8"},)"
          R"({"blend":"add","blended":true,"clustered":true,"cull":"disabled","pass":"mesh",)"
          R"("shader":"00ff00ff00ff00ff","target":"rgba16f"},{"cull":"front","pass":"motion"}]})");
    const auto parsed = render::parse_pipelines(json::parse(json::write(document)).value());
    REQUIRE_MESSAGE(parsed.ok(), error_of(parsed));
    CHECK(parsed.value() == keys);

    // Merging keeps the first list's order and adds only what it lacks.
    const std::vector<PipelineKey> more{keys[2], {.pass = "normal"}};
    const std::vector<PipelineKey> merged = render::merge_pipelines(keys, more);
    REQUIRE(merged.size() == 4);
    CHECK(merged[3] == PipelineKey{.pass = "normal"});
}

TEST_CASE("A .warmup.json file with a mistake fails at its JSON pointer") {
    const auto error = [](const char* text) {
        const auto parsed = render::parse_pipelines(json::parse(text).value());
        REQUIRE_FALSE(parsed.ok());
        return parsed.error().message;
    };
    CHECK(error(R"({"format": 2, "pipelines": []})").starts_with("/format"));
    CHECK(error(R"({"format": 1})").starts_with("/pipelines"));
    CHECK(
        error(R"({"format": 1, "pipelines": [{"pass": "sky"}]})").starts_with("/pipelines/0/pass"));
    CHECK(error(R"({"format": 1, "pipelines": [{"pass": "normal", "colour": "red"}]})")
              .starts_with("/pipelines/0/colour: unknown field"));
    CHECK(error(R"({"format": 1, "pipelines": [{"pass": "canvas", "target": "rgba8"}]})")
              .starts_with("/pipelines/0/kind"));
    CHECK(error(R"({"format": 1, "pipelines": [{"pass": "mesh"}]})")
              .starts_with("/pipelines/0/target"));
    CHECK(error(R"({"format": 1, "pipelines": [{"pass": "normal", "target": "rgba8"}]})")
              .starts_with("/pipelines/0/target"));
    CHECK(error(R"({"format": 1, "pipelines": [{"pass": "normal", "shader": "red"}]})")
              .starts_with("/pipelines/0/shader"));
    CHECK(error(R"({"format": 1, "pipelines": [{"pass": "normal", "cull": "both"}]})")
              .starts_with("/pipelines/0/cull"));
    CHECK(error(R"({"format": 1, "pipelines": [{"pass": "normal", "blended": "yes"}]})")
              .starts_with("/pipelines/0/blended: a boolean"));
}

TEST_CASE("A shader's hash is the same each time and differs between shaders") {
    render::CompiledShader a;
    a.type = render::ShaderType::Spatial;
    a.spirv_fragment = {0x07230203, 1, 2, 3};
    render::CompiledShader b = a;
    b.spirv_fragment.back() = 4;
    render::CompiledShader moved = a;
    moved.spirv_vertex = {3};
    moved.spirv_fragment.pop_back();
    const std::string hash = render::shader_hash(a);
    CHECK(hash.size() == 16);
    CHECK(hash == render::shader_hash(a));
    CHECK(hash != render::shader_hash(b));
    CHECK(hash != render::shader_hash(moved));
    render::CompiledShader canvas = a;
    canvas.type = render::ShaderType::Canvas;
    CHECK(hash != render::shader_hash(canvas));
}

TEST_CASE("A GPU device lists the pipelines it makes, and warm_up makes them before a frame") {
    const auto recorder = slash::test::gpu_device();
    if (recorder == nullptr) {
        return;
    }
    draw_frame(*recorder);
    const std::vector<PipelineKey> keys = recorder->pipelines();
    CHECK(has_pass(keys, "canvas"));
    CHECK(has_pass(keys, "mesh"));
    CHECK(std::ranges::any_of(keys, [](const PipelineKey& key) {
        return key.pass == "mesh" && key.blended && key.blend == render::BlendMode::Add &&
               key.cull == render::CullMode::Disabled;
    }));
    const render::Stats recorded = recorder->stats();
    CHECK(recorded.pipelines == keys.size());
    CHECK(recorded.pipelines_on_demand == keys.size());
    // A second frame makes none.
    draw_frame(*recorder);
    CHECK(recorder->stats().pipelines_on_demand == keys.size());

    // Another device, warmed with the first one's keys through a file, makes none on demand.
    const auto warmed = slash::test::gpu_device();
    REQUIRE(warmed != nullptr);
    const auto read = render::parse_pipelines(render::pipelines_document(keys));
    REQUIRE(read.ok());
    const auto made = warmed->warm_up(read.value());
    REQUIRE_MESSAGE(made.ok(), error_of(made));
    CHECK(made.value() == render::WarmUp{.made = static_cast<std::uint32_t>(keys.size())});
    CHECK(warmed->stats().pipelines == keys.size());
    draw_frame(*warmed);
    CHECK(warmed->stats().pipelines_on_demand == 0);
    CHECK(warmed->pipelines() == keys);
    // Warming again finds them made.
    CHECK(warmed->warm_up(keys).value() ==
          render::WarmUp{.ready = static_cast<std::uint32_t>(keys.size())});

    // Keys it can't make fail, and the others are still made.
    const std::vector<PipelineKey> wrong{{.pass = "canvas", .target = "rgba8", .kind = "sprite"},
                                         {.pass = "sky"}};
    CHECK(warmed->warm_up(wrong).value() == render::WarmUp{.ready = 1, .failed = 1});
}

TEST_CASE("Pipelines drawing with a game's shader wait for it to be made") {
    const auto recorder = slash::test::gpu_device();
    if (recorder == nullptr) {
        return;
    }
    const auto shader = recorder->create_shader(red_shader());
    REQUIRE_MESSAGE(shader.ok(), error_of(shader));
    draw_frame(*recorder, shader.value());
    const std::vector<PipelineKey> keys = recorder->pipelines();
    const std::string hash = render::shader_hash(red_shader());
    const auto own =
        std::ranges::count_if(keys, [&](const PipelineKey& key) { return key.shader == hash; });
    REQUIRE(own > 0);

    const auto warmed = slash::test::gpu_device();
    REQUIRE(warmed != nullptr);
    const auto made = warmed->warm_up(keys);
    REQUIRE(made.ok());
    CHECK(made.value().waiting == own);
    CHECK(made.value().made + made.value().waiting == keys.size());
    CHECK(warmed->stats().pipelines == keys.size() - static_cast<std::size_t>(own));
    // Making the shader makes the pipelines that waited for it, so the frame makes none.
    const auto loaded = warmed->create_shader(red_shader());
    REQUIRE(loaded.ok());
    CHECK(warmed->stats().pipelines == keys.size());
    draw_frame(*warmed, loaded.value());
    CHECK(warmed->stats().pipelines_on_demand == 0);
    recorder->destroy_shader(shader.value());
    warmed->destroy_shader(loaded.value());
}

TEST_CASE("Devices that make no pipelines list and warm none") {
    const auto device = render::create_software_device();
    draw_frame(*device);
    CHECK(device->pipelines().empty());
    const std::vector<PipelineKey> keys{{.pass = "canvas", .target = "rgba8", .kind = "sprite"}};
    CHECK(device->warm_up(keys).value() == render::WarmUp{});
    CHECK(device->stats().pipelines == 0);
}

TEST_CASE("A project's rendering.warm_up is warmed, and runs add to it") {
    namespace fs = std::filesystem;
    const fs::path folder = fs::absolute("pipelines_project");
    fs::remove_all(folder);
    fs::create_directories(folder);
    const auto project = slash::runtime::parse_project(
        json::parse(R"({"format": 1, "name": "Warm", "main_scene": "scenes/main.scene.json",
                        "rendering": {"warm_up": "game.warmup.json"}})")
            .value());
    REQUIRE_MESSAGE(project.ok(), error_of(project));
    CHECK(project.value().warm_up == "game.warmup.json");

    // The file must be there once the project names it.
    const auto software = render::create_software_device();
    const auto missing =
        slash::runtime::warm_up_pipelines(*software, project.value(), folder.string());
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().message.starts_with("rendering.warm_up game.warmup.json"));

    // A run adds what its device made, keeping what the file listed.
    const std::vector<PipelineKey> listed{{.pass = "normal"}};
    REQUIRE(slash::platform::write_file((folder / "game.warmup.json").string(),
                                        json::write(render::pipelines_document(listed))));
    const auto device = slash::test::gpu_device();
    RenderDevice& drawing = device != nullptr ? *device : *software;
    draw_frame(drawing);
    const auto saved = slash::runtime::save_pipelines(drawing, folder.string(), "game.warmup.json");
    REQUIRE_MESSAGE(saved.ok(), error_of(saved));
    const auto text = slash::platform::read_file((folder / "game.warmup.json").string());
    REQUIRE(text.ok());
    const auto keys = render::parse_pipelines(json::parse(text.value()).value());
    REQUIRE(keys.ok());
    CHECK(keys.value().front() == listed.front());
    CHECK(keys.value().size() == saved.value());
    CHECK(saved.value() == render::merge_pipelines(listed, drawing.pipelines()).size());

    // The next run makes them.
    const auto next =
        device != nullptr ? slash::test::gpu_device() : render::create_software_device();
    const auto warmed = slash::runtime::warm_up_pipelines(*next, project.value(), folder.string());
    REQUIRE_MESSAGE(warmed.ok(), error_of(warmed));
    if (device != nullptr) {
        CHECK(warmed.value().made == saved.value());
    }
    fs::remove_all(folder);

    // The path is a .warmup.json file inside the project.
    const auto errors = [](const char* path) {
        json::Value given = json::parse(R"({"format": 1, "name": "Warm",
                                            "main_scene": "scenes/main.scene.json"})")
                                .value();
        given["rendering"]["warm_up"] = path;
        return slash::runtime::validate_project(given);
    };
    CHECK(errors("game.warmup.json").empty());
    CHECK(errors("").empty());
    REQUIRE(errors("../game.warmup.json").size() == 1);
    CHECK(errors("../game.warmup.json").front().path == "/rendering/warm_up");
    REQUIRE(errors("warm.json").size() == 1);
    CHECK(errors("warm.json").front().message == "expected a .warmup.json file");
}
