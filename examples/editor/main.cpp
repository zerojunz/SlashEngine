
#include "slash/ai/provider.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/editor/editor.hpp"
#include "slash/history/recorder.hpp"
#include "slash/input/input.hpp"
#include "slash/render/device.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace {

namespace ai = slash::ai;
namespace canvas = slash::canvas;
namespace command = slash::command;
namespace editor = slash::editor;
namespace history = slash::history;
namespace input = slash::input;
namespace json = slash::json;
namespace render = slash::render;
namespace ui = slash::ui;
namespace world = slash::world;
using slash::Vec2;

constexpr Vec2 kWindow{1280.0F, 720.0F};
constexpr double kTick = 1.0 / 60.0;

void call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
}

void tick(editor::Editor& panels, command::Session& session) {
    panels.update(kWindow, kTick);
    if (session.playing()) {
        session.world().step(kTick);
    }
}

Vec2 center_of(const editor::Editor& panels, std::string_view id) {
    const world::World& shown = *panels.world();
    const ui::Layout placed = ui::layout(shown, *ui::fonts(shown), kWindow);
    const ui::Placed* control = placed.find(shown.find(id));
    if (control == nullptr) {
        std::fprintf(stderr, "no control %.*s\n", static_cast<int>(id.size()), id.data());
        std::exit(1);
    }
    return control->transform.apply(control->size * 0.5F);
}

void click(editor::Editor& panels, command::Session& session, Vec2 at) {
    input::Event press;
    press.type = input::EventType::MouseButton;
    press.button = input::MouseButton::Left;
    press.position = at;
    press.pressed = true;
    (void)panels.handle(press);
    input::Event release = press;
    release.pressed = false;
    (void)panels.handle(release);
    tick(panels, session);
}

void type(editor::Editor& panels, command::Session& session, std::string_view text) {
    input::Event key;
    key.type = input::EventType::Key;
    for (const char c : text) {
        key.unicode = static_cast<char32_t>(c);
        key.pressed = true;
        (void)panels.handle(key);
        key.pressed = false;
        key.unicode = 0;
        (void)panels.handle(key);
        tick(panels, session);
    }
    key.key = input::Key::Enter;
    key.pressed = true;
    (void)panels.handle(key);
    key.pressed = false;
    (void)panels.handle(key);
    tick(panels, session);
}

void print_scene(const editor::Editor& panels) {
    std::puts("-- the scene panel");
    for (const editor::Editor::SceneRow& row : panels.scene_rows()) {
        std::printf("  %s%s\n", std::string(static_cast<std::size_t>(row.depth) * 2, ' ').c_str(),
                    row.id.c_str());
    }
}

void print_button(const editor::Editor& panels, std::string_view id) {
    const world::World& shown = *panels.world();
    const std::string& text = shown.ecs().get<world::Button>(shown.find(id)).text;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = std::min(text.find('\n', start), text.size());
        std::printf("  %s %s\n", start == 0 ? "-" : " ", text.substr(start, end - start).c_str());
        start = end + 1;
    }
}

void print_console(const editor::Editor& panels, std::size_t from) {
    for (std::size_t i = from; i < panels.console().size(); ++i) {
        const editor::ConsoleLine& line = panels.console()[i];
        std::printf("  | %s%s\n", line.error ? "(error) " : "", line.text.c_str());
    }
}

class StandIn : public ai::Provider {
public:
    [[nodiscard]] const ai::Capabilities& capabilities() const override { return capabilities_; }
    [[nodiscard]] slash::Result<ai::Response>
    complete(const ai::Request& request, const ai::StreamSink& /*sink*/ = nullptr,
             const ai::CancelFlag* /*cancel*/ = nullptr) override {
        ai::Response response;
        response.message.role = ai::Role::Assistant;
        if (request.messages.back().role == ai::Role::User) {
            response.message.tool_calls.push_back(
                {.id = "1",
                 .name = "component_set",
                 .arguments = json::parse(R"({"id": "crate", "components": {
                     "Transform2D": {"rotation": 0.5}}})")
                                  .value()});
        } else {
            response.message.text = "Turned the crate half a radian.";
        }
        return response;
    }

private:
    ai::Capabilities capabilities_;
};

}

int main() {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::register_run_commands(commands);
    std::filesystem::remove_all(".slash/history");
    std::filesystem::remove_all(".slash/history-state");
    std::int64_t now = 1795352700000;
    history::RecorderOptions history_options;
    history_options.writer = {"m1", "s1"};
    history_options.clock = [&now] { return now += 4000; };
    auto recorder = history::Recorder::open(std::move(history_options));
    if (!recorder) {
        std::fprintf(stderr, "%s\n", recorder.error().message.c_str());
        return 1;
    }
    command::SessionOptions options;
    options.capture_logs = false;
    options.write_files = false;
    options.history = recorder.value().get();
    command::Session session(components, commands, options);
    if (const command::Reply opened =
            session.call("scene.open", json::parse(R"({"path": "main.scene.json"})").value());
        !opened.ok) {
        std::fprintf(stderr, "%s\n", opened.message.c_str());
        return 1;
    }

    editor::Editor panels(session);
    editor::register_commands(commands, panels);
    tick(panels, session);
    print_scene(panels);

    std::puts("-- click crate in the scene panel");
    click(panels, session, center_of(panels, "scene_row_0"));
    for (const editor::Editor::FieldRow& row : panels.fields()) {
        if (row.component == "Transform2D") {
            std::printf("  %s.%s = %s\n", row.component.c_str(), row.field.c_str(),
                        row.text.c_str());
        }
    }

    std::puts("-- type [200, 90] into Transform2D.position");
    std::size_t shown = panels.console().size();
    for (const editor::Editor::FieldRow& row : panels.fields()) {
        if (row.component == "Transform2D" && row.field == "position") {
            click(panels, session, center_of(panels, row.control));
            type(panels, session, "[200, 90]");
        }
    }
    print_console(panels, shown);

    std::puts("-- run entity.create from the command bar");
    shown = panels.console().size();
    click(panels, session, center_of(panels, "command_bar"));
    type(
        panels, session,
        R"(entity.create {"id": "barrel", "components": {"Transform2D": {"position": [40, 60]}}})");
    print_console(panels, shown);
    print_scene(panels);

    std::puts("-- Play, move the crate while playing, then Stop");
    click(panels, session, center_of(panels, "play"));
    call(session, "component.set",
         R"({"id": "crate", "components": {"Transform2D": {"position": [999, 999]}}})");
    click(panels, session, center_of(panels, "play"));
    call(session, "entity.get", R"({"id": "crate", "components": ["Transform2D"]})");

    std::puts("-- an agent");
    call(session, "editor.select", R"({"ids": ["ship"]})");
    tick(panels, session);
    call(session, "editor.state", "{}");
    call(session, "editor.play", "{}");
    call(session, "editor.stop", "{}");

    const std::unique_ptr<render::RenderDevice> device = render::create_software_device();
    canvas::CanvasRenderer game_canvas(*device, session.assets());
    editor::Frame frame(*device, session.assets());
    auto window = device->create_texture({.width = static_cast<std::uint32_t>(kWindow.x),
                                          .height = static_cast<std::uint32_t>(kWindow.y),
                                          .render_target = true});
    if (!window) {
        std::fprintf(stderr, "%s\n", window.error().message.c_str());
        return 1;
    }
    canvas::CanvasOptions window_options;
    window_options.target = window.value();
    window_options.width = kWindow.x;
    window_options.height = kWindow.y;
    const auto draw = [&] {
        tick(panels, session);
        if (auto drawn = frame.draw(panels, session.world(), game_canvas, {}, window_options);
            !drawn) {
            std::fprintf(stderr, "%s\n", drawn.error().message.c_str());
            std::exit(1);
        }
    };
    draw();
    const render::Image image = device->read_texture(window.value()).value();
    const editor::Rect viewport = panels.viewport();
    const auto pixel = [&](Vec2 at) {
        const std::size_t index =
            ((static_cast<std::size_t>(at.y) * image.width) + static_cast<std::size_t>(at.x)) * 4;
        std::printf("  (%d, %d): %d %d %d\n", static_cast<int>(at.x), static_cast<int>(at.y),
                    image.pixels[index], image.pixels[index + 1], image.pixels[index + 2]);
    };
    std::printf("-- a %ux%u frame; the viewport's top quarter is the game's sky\n", image.width,
                image.height);
    pixel(viewport.position + Vec2{viewport.size.x * 0.5F, viewport.size.y * 0.25F});

    std::puts("-- the viewport");
    call(session, "editor.pick", R"({"at": [200, 90], "select": true})");
    call(session, "editor.tool", R"({"tool": "move"})");
    draw();
    for (const editor::Editor::Handle& handle : panels.handles()) {
        if (handle.part != editor::Editor::Part::X) {
            continue;
        }
        std::printf("  the x handle is at (%.0f, %.0f)\n", static_cast<double>(handle.at.x),
                    static_cast<double>(handle.at.y));
        shown = panels.console().size();
        input::Event mouse;
        mouse.type = input::EventType::MouseButton;
        mouse.button = input::MouseButton::Left;
        mouse.position = viewport.position + handle.at;
        mouse.pressed = true;
        (void)panels.handle(mouse);
        input::Event motion;
        motion.type = input::EventType::MouseMotion;
        motion.position = mouse.position + Vec2{40.0F, 0.0F};
        (void)panels.handle(motion);
        mouse.position = motion.position;
        mouse.pressed = false;
        (void)panels.handle(mouse);
        print_console(panels, shown);
    }
    input::Event wheel;
    wheel.type = input::EventType::MouseButton;
    wheel.button = input::MouseButton::WheelUp;
    wheel.position = viewport.position + Vec2{240.0F, 90.0F};
    wheel.pressed = true;
    (void)panels.handle(wheel);
    wheel.pressed = false;
    (void)panels.handle(wheel);
    draw();
    call(session, "editor.camera", "{}");
    call(session, "editor.pick", R"({"at": [244, 90]})");

    std::puts("-- a prompt");
    panels.set_assistant(std::make_shared<StandIn>(), "stand-in");
    call(session, "editor.prompt", R"({"text": "turn this a little"})");
    while (panels.prompting()) {
        tick(panels, session);
    }
    for (const editor::PromptLine& line : panels.prompt_log()) {
        std::printf("  | %s\n", line.text.c_str());
    }
    call(session, "undo", "{}");

    std::puts("-- the command palette");
    panels.open_palette(true);
    panels.set_palette_query("entity.cr");
    std::printf("  first match: %s\n", panels.palette_matches().front().c_str());
    (void)panels.palette_pick(panels.palette_matches().front());
    for (const editor::PaletteField& field : panels.palette_fields()) {
        std::printf("  field %s (%s)%s\n", field.name.c_str(), field.type.c_str(),
                    field.required ? ", required" : "");
    }
    panels.set_palette_value("id", "lamp");
    panels.set_palette_value("components", R"({"Transform2D": {"position": [120, 60]}})");
    shown = panels.console().size();
    (void)panels.palette_run();
    print_console(panels, shown);
    std::printf("  editor.state's palette: %s\n",
                json::write(*panels.state().find("palette"), json::Style::Compact).c_str());
    panels.open_palette(false);

    std::puts("-- the Scenes tab");
    panels.show_scenes(true);
    for (const std::string& file : panels.scene_files()) {
        std::printf("  %s\n", file.c_str());
    }
    panels.set_window_opener([](const std::string& path) -> slash::Result<void> {
        std::printf("  a new window: slash-cli edit %s\n", path.c_str());
        return {};
    });
    std::printf("  unsaved edits: %s\n", session.unsaved() ? "yes" : "no");
    if (auto opened = panels.open_scene_file("main.scene.json"); opened) {
        std::printf("  opened: %s\n", opened.value().c_str());
    }
    panels.show_scenes(false);

    std::puts("-- the History tab");
    click(panels, session, center_of(panels, "history_tab"));
    for (std::size_t i = 0; i < 3 && i < panels.history_rows().size(); ++i) {
        print_button(panels, "history_row_" + std::to_string(i));
    }

    std::puts("-- click the newest change");
    click(panels, session, center_of(panels, "history_row_0"));
    for (const std::string& line : panels.history_detail_lines()) {
        std::printf("  %s\n", line.c_str());
    }

    std::puts("-- Revert change");
    click(panels, session, center_of(panels, "history_revert_change"));
    std::printf("  %s\n", panels.history_note().c_str());
    std::printf("  lamp: %s\n", session.world().find("lamp") == entt::null ? "gone" : "here");
    print_button(panels, "history_row_0");

    std::puts("-- type a label and press Enter");
    click(panels, session, center_of(panels, "history_label"));
    type(panels, session, "crate by the ship");
    tick(panels, session);
    for (const editor::SnapshotRow& row : panels.snapshot_rows()) {
        const bool kept =
            session.assets().load<render::Image>("made:editor/history/" + row.id + ".png").ok();
        std::printf("  %s: %s%s%s\n", row.label.c_str(), row.frame ? "a picture" : "no picture",
                    kept ? ", kept as a thumbnail" : "", row.unsaved ? ", unsaved" : "");
    }

    std::puts("-- move the crate, then Restore");
    call(session, "component.set",
         R"({"id": "crate", "components": {"Transform2D": {"position": [600, 400]}}})");
    for (std::uint64_t i = 0; i < editor::kHistoryPollTicks; ++i) {
        tick(panels, session);
    }
    for (const std::string& line : panels.history_detail_lines()) {
        std::printf("  %s\n", line.c_str());
    }
    click(panels, session, center_of(panels, "history_restore"));
    std::printf("  %s\n", panels.history_note().c_str());
    call(session, "entity.get", R"({"id": "crate", "components": ["Transform2D"]})");
    device->destroy_texture(window.value());
    return 0;
}
