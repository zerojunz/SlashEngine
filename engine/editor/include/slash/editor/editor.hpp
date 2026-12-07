#pragma once

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/input/input.hpp"
#include "slash/render/device.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The editor: a window round a game for people to see, select, edit and tune it as it runs,
// which `slash-cli edit` opens. Headless Mode (the CLI, MCP, JSON-RPC and REST) is the same
// engine without it. Every button, field and line of the editor runs a command through the
// game's session, as an agent would, so each edit is journaled, undoable and the same whoever
// makes it, and agents see and drive the editor through editor.* commands.
//
// Like the debug overlay, the editor is UI: controls in a world of its own, which the host draws
// to the window. The game draws into a render target the editor shows in its viewport as the
// texture "target:viewport" (ui::kTargetPrefix), sized as viewport() says.
//
//   editor::Editor editor(session);
//   editor::register_commands(commands, editor);
//   reader.set_filter([&](const input::Event& event) { return editor.handle(event); });
//   // each tick, before the game steps:
//   editor.update(window_size, tick_seconds);
//   // each frame: draw the game into a target of viewport().size, show it, draw the editor:
//   editor_canvas.set_target(editor::kViewportTarget, target, width, height);
//   editor_canvas.draw(*editor.world(), options);
namespace slash::editor {

// The render target the viewport shows (ui::kTargetPrefix).
inline constexpr std::string_view kViewportTarget = "viewport";
// The snapshot (world.snapshot) Play takes and Stop goes back to.
inline constexpr std::string_view kPlaySnapshot = "editor.play";
// Lines the console keeps.
inline constexpr std::size_t kConsoleLines = 200;

// Where something is in the window, in window pixels.
struct Rect {
    Vec2 position;
    Vec2 size;

    [[nodiscard]] bool contains(Vec2 point) const {
        return point.x >= position.x && point.y >= position.y && point.x < position.x + size.x &&
               point.y < position.y + size.y;
    }
    bool operator==(const Rect&) const = default;
};

// Editing the world as authored, or playing it from there: Stop goes back to the world as it
// was when Play was pressed.
enum class Mode : std::uint8_t { Edit, Play };

// A line of the console: a command the editor ran and its result, or a note.
struct ConsoleLine {
    std::string text;
    bool error = false;

    bool operator==(const ConsoleLine&) const = default;
};

class Editor {
public:
    // The session must outlive the editor.
    explicit Editor(command::Session& session);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;
    Editor(Editor&&) = delete;
    Editor& operator=(Editor&&) = delete;

    // Sees an input event before the game does, and returns true when the editor takes it. The
    // editor takes keys, IME text, the mouse and touches, and while it plays hands the game those
    // over the viewport (and keys while no editor text field has focus), moved into the
    // viewport's pixels. Gamepads and actions are the game's: it returns false for them.
    bool handle(const input::Event& event);

    // Runs the editor for one tick in a window of this size: lays out the panels, presses their
    // buttons and submits their fields through the session, then shows the world as it now is.
    // Sets the game's UI viewport (ui::set_viewport) to the viewport's size.
    void update(Vec2 window, double tick_seconds);

    // The editor's controls, to draw to the window.
    [[nodiscard]] const world::World* world() const { return &world_; }
    [[nodiscard]] world::World& ui() { return world_; }
    // Where the game shows, in window pixels, as the last update laid it out.
    [[nodiscard]] Rect viewport() const noexcept { return viewport_; }

    [[nodiscard]] Mode mode() const noexcept { return mode_; }
    // Play: takes the kPlaySnapshot snapshot and plays. Stop: pauses and restores it. Both fail
    // as the commands they run fail, and when already in that mode.
    Result<void> play();
    Result<void> stop();

    // The entities selected, by ID, the first being the one the inspector shows.
    [[nodiscard]] const std::vector<std::string>& selection() const noexcept { return selection_; }
    // Selects these entities, in order, replacing the selection; fails, selecting nothing new,
    // naming the first ID that no entity has.
    Result<void> select(std::vector<std::string> ids);

    // Runs a line typed in the command bar: a command's name and its params as JSON, such as
    // `entity.create {"id": "crate"}`, or `undo`. Adds the line and its result to the console.
    command::Reply run_line(std::string_view line);
    // Runs a command through the session as the editor's buttons do, adding it and what it
    // returned to the console.
    command::Reply run(std::string_view name, const json::Value& params);

    [[nodiscard]] const std::deque<ConsoleLine>& console() const noexcept { return console_; }
    // Adds a note to the console.
    void note(std::string text, bool error = false);

    // What editor.state returns: the mode, whether the game plays, the selection, the viewport
    // and the inspector's rows.
    [[nodiscard]] json::Value state() const;

    // The entity rows the scene panel lists, in order, with their depth under their parents.
    struct SceneRow {
        std::string id;
        int depth = 0;
        bool operator==(const SceneRow&) const = default;
    };
    [[nodiscard]] const std::vector<SceneRow>& scene_rows() const noexcept { return rows_; }

    // The inspector's fields: the control's entity ID in the editor's world, the component and
    // the field, and the text it shows.
    struct FieldRow {
        std::string control;
        std::string component;
        std::string field;
        std::string text;
        bool operator==(const FieldRow&) const = default;
    };
    [[nodiscard]] const std::vector<FieldRow>& fields() const noexcept { return fields_; }

private:
    void layout_panels(Vec2 window);
    void sync_toolbar();
    void sync_scene();
    // False while a field being typed in holds rows the entity no longer has.
    bool sync_inspector();
    void sync_console();
    void apply_events();
    void submit_field(const FieldRow& row, const std::string& text);
    void shortcut(const input::Event& event);
    // Destroys the selected entities, as one undo step.
    void delete_selection();
    void drop_focus_outside(Vec2 at);
    // Takes the snapshot Stop goes back to and enters play mode.
    Result<void> begin_play();
    [[nodiscard]] bool editing_text() const;
    void push_game(const input::Event& event) const;
    entt::entity make(std::string_view id, const json::Value& components);
    void set_children(entt::entity parent, const std::vector<entt::entity>& children);

    command::Session* session_;
    world::ComponentRegistry components_;
    world::World world_;
    Mode mode_ = Mode::Edit;
    std::vector<std::string> selection_;
    std::deque<ConsoleLine> console_;
    std::vector<SceneRow> rows_;
    std::vector<FieldRow> fields_;
    Rect viewport_;
    Vec2 window_;
    // What the panels last showed, to rebuild them only when it changes.
    std::uint64_t scene_revision_ = ~std::uint64_t{0};
    std::uint64_t inspector_revision_ = ~std::uint64_t{0};
    std::uint64_t refreshed_tick_ = 0; // the tick the panels last showed while playing
    std::string inspected_;
    std::size_t console_shown_ = 0;
    std::uint64_t console_serial_ = 0; // lines added so far
    std::uint32_t pressing_ = 0;       // mouse buttons pressed over the viewport while playing
};

// Draws the editor's frames: the game into a render target the size of the viewport (at the
// window's pixel density), shown as "target:viewport", then the editor's controls into the
// window or the target window_options names.
class Frame {
public:
    Frame(render::RenderDevice& device, asset::Assets& assets);
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    Frame(Frame&&) = delete;
    Frame& operator=(Frame&&) = delete;

    // Draws one frame. game_options holds what the host sets for the game (interpolation, time,
    // collisions); its target and sizes are the viewport's. window_options holds the window's
    // size and pixels, and where to draw (the window unless its target is set).
    Result<void> draw(Editor& editor, const world::World& game, canvas::CanvasRenderer& game_canvas,
                      canvas::CanvasOptions game_options,
                      const canvas::CanvasOptions& window_options);

    // The render target the game drew into last, or TextureId::None.
    [[nodiscard]] render::TextureId viewport_target() const noexcept { return target_; }
    // What draws the editor's controls.
    [[nodiscard]] canvas::CanvasRenderer& canvas() noexcept { return *canvas_; }

private:
    render::RenderDevice* device_;
    std::unique_ptr<canvas::CanvasRenderer> canvas_;
    render::TextureId target_ = render::TextureId::None;
    std::uint32_t target_width_ = 0;
    std::uint32_t target_height_ = 0;
};

// Adds editor.state, editor.select, editor.play and editor.stop, through which agents see and
// drive the editor a person is using. The editor must outlive the registry's use.
void register_commands(command::Registry& registry, Editor& editor);

} // namespace slash::editor
