// Pipeline warm-up, as Unreal's PSO caches: a GPU device makes each pipeline the first time a
// frame needs one, which stalls that frame. project.json's rendering.warm_up names
// game.warmup.json, the pipelines a run of this frame made (`slash-cli run --record-warmup`
// writes it), so a device made now makes them before its first frame, and that frame makes none.
//
// It draws on the GPU device where one starts, else on the software device, which makes no
// pipelines; either way the lines below are the same, and what the devices made goes to stderr.
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/pipelines.hpp"
#include "slash/runtime/project.hpp"

#include <array>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace slash;

namespace {

std::unique_ptr<render::RenderDevice> make_device() {
    auto made = render::create_device({.window = nullptr, .driver = "auto", .debug = false});
    if (made && made.value()->backend() != render::Backend::OpenGl) {
        return std::move(made).value();
    }
    return render::create_software_device();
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

// The game's frame: an opaque card, a glass one in front that adds its light, and a 2D marker.
void draw_frame(render::RenderDevice& device) {
    const render::TextureId target =
        device.create_texture({.width = 32, .height = 32, .render_target = true}).value();
    const render::MeshId mesh = device.create_mesh(card(), {}).value();
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 20.0F);
    scene.ambient = {0.3F, 0.3F, 0.3F};
    (void)device.begin_frame({.target = target, .clear = {0, 0, 0, 1}, .scene = scene});
    constexpr render::Mat4 kAt{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    constexpr render::Mat4 kNearer{0.5F, 0, 0, 0, 0, 0.5F, 0, 0, 0, 0, 1, 0, 0, 0, 0.5F, 1};
    (void)device.draw_mesh(mesh, kAt, {.albedo = {0.9F, 0.4F, 0.2F, 1.0F}});
    (void)device.draw_mesh(mesh, kNearer,
                           {.albedo = {0.2F, 0.4F, 0.9F, 0.5F},
                            .transparency = render::Transparency::Alpha,
                            .blend = render::BlendMode::Add,
                            .cull = render::CullMode::Disabled});
    const std::array<render::Vertex2D, 3> marker{
        {{.x = 2, .y = 2}, {.x = 12, .y = 2}, {.x = 2, .y = 12}}};
    (void)device.draw(render::TextureId::None, marker);
    (void)device.end_frame();
    device.destroy_mesh(mesh);
    device.destroy_texture(target);
}

} // namespace

int main() {
    const runtime::Project project = runtime::load_project(".").value();
    const json::Value document = json::parse(platform::read_file(project.warm_up).value()).value();
    const std::vector<render::PipelineKey> keys = render::parse_pipelines(document).value();
    std::printf("rendering.warm_up: %s lists %zu pipelines\n", project.warm_up.c_str(),
                keys.size());
    for (const json::Value& key : document.find("pipelines")->as_array()) {
        std::printf("  %s\n", json::write(key, json::Style::Compact).c_str());
    }

    // Without warm-up, the first frame makes them while it draws.
    const auto cold = make_device();
    draw_frame(*cold);
    std::fprintf(stderr, "%s, cold: the first frame made %llu pipelines on demand\n",
                 std::string(render::backend_name(cold->backend())).c_str(),
                 static_cast<unsigned long long>(cold->stats().pipelines_on_demand));

    // Warmed from the file, as a game does when its device starts, the frame makes none.
    const auto warm = make_device();
    const render::WarmUp warmed = runtime::warm_up_pipelines(*warm, project, ".").value();
    std::fprintf(stderr, "%s, warmed: made %u before the first frame, %u waiting, %u failed\n",
                 std::string(render::backend_name(warm->backend())).c_str(), warmed.made,
                 warmed.waiting, warmed.failed);
    draw_frame(*warm);
    std::printf("warmed: the first frame made %llu pipelines on demand\n",
                static_cast<unsigned long long>(warm->stats().pipelines_on_demand));

    // Recording the run, as --record-warmup does, adds what the file lacks: nothing.
    const std::size_t listed = runtime::save_pipelines(*warm, ".", project.warm_up).value();
    std::printf("recording the run adds %zu pipelines the file lacks\n", listed - keys.size());
    return 0;
}
