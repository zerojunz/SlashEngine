#pragma once

#include "slash/ai/provider.hpp"
#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/debug/placement.hpp"
#include "slash/input/input.hpp"
#include "slash/render/device.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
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
//   // each frame (editor::Frame does this): draw the game into a target of viewport().size
//   // through view2d() and view3d(), hand frame_drawn() what it drew, then draw the editor:
//   editor_canvas.set_target(editor::kViewportTarget, target, width, height);
//   editor_canvas.draw(*editor.world(), options);
namespace slash::editor {

// The render target the viewport shows (ui::kTargetPrefix).
inline constexpr std::string_view kViewportTarget = "viewport";
// The snapshot (world.snapshot) Play takes and Stop goes back to.
inline constexpr std::string_view kPlaySnapshot = "editor.play";
// Lines the console keeps.
inline constexpr std::size_t kConsoleLines = 200;
// While the History tab is shown, the editor asks history.status this often, in ticks, and asks
// history.log again only when the counts it gives change; a change of the editor's own asks for
// the log at most this often too.
inline constexpr std::uint64_t kHistoryPollTicks = 30;
// The most changes the History tab lists at once; More shows the next page.
inline constexpr std::size_t kHistoryRows = 50;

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

// What a press in the viewport does in Edit mode: select what it is on, or also move, rotate or
// scale the selection with the handles drawn on it (Q, W, E and R, as Godot's).
enum class Tool : std::uint8_t { Select, Move, Rotate, Scale };

[[nodiscard]] std::string_view tool_name(Tool tool);
[[nodiscard]] std::optional<Tool> tool_from_name(std::string_view name);

// The editor's own camera, which shows the world in Edit mode in place of the game's cameras
// once it is moved, and until it is reset: the 2D world centered on a point at a zoom, and the 3D
// world from an orbit round a target.
struct EditorCamera {
    bool active = false; // false shows the world through the game's own cameras
    Vec2 center;         // the 2D world's point at the viewport's middle
    float zoom = 1.0F;   // viewport pixels per 2D world pixel
    Vec3 target;         // what the 3D view orbits and looks at
    float yaw = 0.0F;    // radians round y, 0 looking along -z
    float pitch = 0.0F;  // radians up from level, looking down when positive
    float distance = 10.0F;

    bool operator==(const EditorCamera&) const = default;
};

// A line of the prompt panel: what the person asked, the model's reply, a command it ran, an
// error, or a note.
struct PromptLine {
    enum class Kind : std::uint8_t { Person, Reply, Command, Error, Note };
    Kind kind = Kind::Note;
    std::string text;

    bool operator==(const PromptLine&) const = default;
};

// What goes with a prompt: project images (.png, .jpg, .gif or .webp) and the viewport as the
// next frame draws it.
struct PromptOptions {
    std::vector<std::string> images;
    bool view = false;
};

// A compiler error or warning build.check or gameplay.build reported, as the code panel lists it.
struct CodeProblem {
    std::string file;
    int line = 0; // from 1
    int column = 0;
    std::string message;
    bool error = true;

    bool operator==(const CodeProblem&) const = default;
};

// One change of the History tab's feed, as history.log gives it.
struct HistoryRow {
    std::string id, client, label, time; // time is HH:MM:SS
    // files is history.log's file_count, or the number of its files when it gives none.
    std::int64_t entries = 0, added = 0, removed = 0, changed = 0, files = 0;

    bool operator==(const HistoryRow&) const = default;
};

// One snapshot of the History tab's Snapshots list, as history.log gives it with snapshots.
struct SnapshotRow {
    std::string id, label, time, client, scene; // time is HH:MM:SS
    std::int64_t checkpoint = 0;                // 0 when not a checkpoint
    std::int64_t files = 0;                     // how many tracked files it holds
    bool frame = false, dropped = false, unsaved = false;

    bool operator==(const SnapshotRow&) const = default;
};

// One line of the History tab's details: its text, in a tone, and perhaps a button after it. A
// line with no text and no picture is a button alone; one with a picture or a placeholder is that.
struct HistoryDetail {
    enum class Tone : std::uint8_t { Plain, Dim, Added, Removed, Error };
    std::string text;
    Tone tone = Tone::Plain;
    bool placeholder = false; // a picture line with no picture: a rect of one color
    std::string button;       // the button's ID, "" for none
    std::string button_text;  // what it says
    std::string picture;      // a picture line: the texture to show, "" for none

    bool operator==(const HistoryDetail&) const = default;
};

// A field of the command palette's form: one param of the command picked, and the editor
// control (a TextField) that holds its value.
struct PaletteField {
    std::string name;
    std::string type; // the schema's type, such as "string" or "array"; "" when it names none
    bool required = false;
    std::string control;

    bool operator==(const PaletteField&) const = default;
};

// An asset the library panel lists, as asset.search finds it.
struct AssetRow {
    std::string id;
    std::string type; // "image", "sound", "music" or "model"
    std::string description;

    bool operator==(const AssetRow&) const = default;
};

// What place_asset made: the asset's path in the project, and the entity that shows it ("" for
// an asset no entity shows, such as a sound).
struct PlacedAsset {
    std::string path;
    std::string entity;
};

// Rounds of tool calls a prompt may take before the editor stops it.
inline constexpr int kMaxPromptRounds = 16;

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

    // The session the editor is attached to (slash-cli edit --attach), which the status bar and
    // editor.state name; "" when it edits its own.
    void set_attached(std::string id) { attached_ = std::move(id); }
    [[nodiscard]] const std::string& attached() const noexcept { return attached_; }

    // The viewport's tool.
    [[nodiscard]] Tool tool() const noexcept { return tool_; }
    void set_tool(Tool tool);

    // The editor's camera. set_camera moves it, making it active; reset_camera goes back to the
    // game's cameras. focus centers the camera on an entity, failing for an ID no entity has.
    // wake_camera makes it active where the game's cameras showed the last frame.
    [[nodiscard]] const EditorCamera& camera() const noexcept { return camera_; }
    void set_camera(const EditorCamera& camera);
    void reset_camera();
    void wake_camera();
    Result<void> focus(std::string_view id);
    // What the game is seen through in the viewport: the editor camera's 2D transform (world
    // pixels to the viewport's) and 3D view while it is active in Edit mode, else nothing, for
    // the game's own cameras (CanvasOptions::view2d and view3d).
    [[nodiscard]] std::optional<world::Affine2D> view2d() const;
    [[nodiscard]] std::optional<scene3d::CameraView> view3d() const;

    // Takes what a frame of the game drew in the viewport (CanvasOptions::contents), to pick
    // from and to outline the selection and place the tool's handles on.
    void frame_drawn(const canvas::FrameContents& contents, asset::Assets& assets);
    // The ID of the entity shown at a point of the viewport, in its pixels, or "" for none; fails
    // before a frame is drawn, as in Headless Mode. See debug::Placement::pick.
    [[nodiscard]] Result<std::string> pick(Vec2 point) const;
    // Where the selection shows in the viewport's pixels, as the last frame drew it: one rect per
    // selected entity shown.
    [[nodiscard]] std::vector<debug::ScreenRect> outlines() const;

    // A handle the tool draws on the selection: its middle, an axis's tip, or the rotate tool's
    // ring, in viewport pixels.
    enum class Part : std::uint8_t { None, Center, X, Y, Z, Ring };
    struct Handle {
        Part part = Part::None;
        Vec2 at;            // its middle, in viewport pixels
        Vec2 direction;     // an axis's way on the screen, as a unit vector
        Vec3 axis;          // and in the world (z is 0 in 2D)
        float units = 0.0F; // viewport pixels per world unit along the axis
    };
    [[nodiscard]] const std::vector<Handle>& handles() const noexcept { return handles_; }

    // The prompt panel. A prompt goes to the model providers.json's "assistant" role names (its
    // default without one), with the selection as context and the engine's commands as tools:
    // the model edits the world with them, each call a command through the session, and the
    // reply ends the prompt, whose changes are then one undo step. It runs in the background:
    // update() carries it on. Fails while a prompt runs, in Play mode, with no model, and for an
    // image it can't read.
    Result<void> prompt(const std::string& text, PromptOptions options = {});
    // Uses this model in place of providers.json's, as tests do with a scripted one.
    void set_assistant(std::shared_ptr<ai::Provider> provider, std::string model);
    [[nodiscard]] bool prompting() const noexcept;
    // Stops the prompt running: what it changed so far stays, as one undo step.
    void stop_prompt();
    // Forgets the conversation, so the next prompt starts a new one.
    void new_chat();
    [[nodiscard]] const std::deque<PromptLine>& prompt_log() const noexcept { return prompt_log_; }
    // Whether a prompt waits for a picture of the viewport, which editor::Frame takes after the
    // next frame and hands to view_drawn as PNG bytes ("" when it couldn't read them).
    [[nodiscard]] bool wants_view() const noexcept;
    void view_drawn(std::string png);

    // The code panel, which shows in the viewport's place: the game's C++ (code.list), one file
    // at a time. Saving writes it with code.write, then checks it with build.check and, when it
    // compiles, swaps it into the running world with gameplay.build; the errors and warnings go
    // in the gutter and under the text. Hosts without a compiler (build.check unregistered) save
    // only. Opening another file while the open one has unsaved changes fails, unless discard
    // drops them; a second click on the same file in the list does.
    Result<void> open_code(const std::string& path, bool discard = false);
    void show_code(bool shown);
    [[nodiscard]] bool code_shown() const noexcept { return code_shown_; }
    [[nodiscard]] const std::string& code_path() const noexcept { return code_path_; }
    // The text in the panel, and whether it differs from the file.
    [[nodiscard]] const std::string& code_text() const;
    [[nodiscard]] bool code_dirty() const;
    void set_code_text(std::string text);
    // Saves the file, then checks it and swaps it in as above. Fails as code.write does, and when
    // the file changed on disk since it was opened (by an agent's code.edit, say): a second save
    // writes over that change.
    Result<void> save_code();
    [[nodiscard]] const std::vector<CodeProblem>& code_problems() const noexcept {
        return code_problems_;
    }

    // The command palette (Ctrl+Shift+P): every command the session has, found by its name or
    // the words of its description, and a form made from the params' schema of the one picked.
    // Run sends the form's values to it as the command bar would: a string param takes its text
    // as it is, the rest JSON, and an empty field is left out.
    void open_palette(bool open);
    [[nodiscard]] bool palette_open() const noexcept { return palette_open_; }
    void set_palette_query(std::string query);
    [[nodiscard]] const std::vector<std::string>& palette_matches() const noexcept {
        return palette_matches_;
    }
    Result<void> palette_pick(const std::string& command);
    [[nodiscard]] const std::string& palette_command() const noexcept { return palette_command_; }
    [[nodiscard]] const std::vector<PaletteField>& palette_fields() const noexcept {
        return palette_fields_;
    }
    void set_palette_value(std::string_view param, std::string text);
    command::Reply palette_run();

    // The asset library panel, a tab of the scene panel: the library's assets (asset.search),
    // found by words. One clicked is placed by the next click in the viewport, or Place puts it
    // in the viewport's middle: place_asset copies it into the project (asset.use) and, for an
    // image or a model, makes an entity that shows it there, as one undo step.
    void show_assets(bool shown);
    [[nodiscard]] bool assets_shown() const noexcept { return assets_shown_; }
    void search_assets(std::string text);
    [[nodiscard]] const std::vector<AssetRow>& asset_rows() const noexcept { return asset_rows_; }
    void arm_asset(std::string id);
    [[nodiscard]] const std::string& armed_asset() const noexcept { return armed_asset_; }
    // The scene panel's Scenes tab: the project's .scene.json files (project.map), to check any of
    // them at any time. One picked opens here (scene.open) when the scene open now has no
    // unsaved edits; else, and always while attached to an agent's session, in a new editor
    // window, so nothing is lost and the agent's scene stays its own. Returns "here" or
    // "window".
    void show_scenes(bool shown);
    [[nodiscard]] bool scenes_shown() const noexcept { return scenes_shown_; }
    [[nodiscard]] const std::vector<std::string>& scene_files() const noexcept {
        return scene_files_;
    }
    Result<std::string> open_scene_file(const std::string& path);
    // How a scene opens in a new window; by default slash-cli edit <path> (SLASH_CLI names
    // another slash-cli), in the project folder. Tests and other hosts replace it.
    using WindowOpener = std::function<Result<void>(const std::string& path)>;
    void set_window_opener(WindowOpener opener) { window_opener_ = std::move(opener); }

    // The scene panel's History tab: every change to the project (history.log), newest first, each
    // with the color of the client that made it. While it is shown the editor asks history.status
    // every kHistoryPollTicks ticks, so a change another session makes shows within that many
    // ticks, and asks for the log again only when the tab opens, a count in the status changes,
    // or More is clicked. A change of the editor's own (its session's revision moved) asks for
    // the log at once when the last such ask was kHistoryPollTicks ticks ago or more, and else at
    // the next poll, so a burst of edits costs at most two logs every kHistoryPollTicks ticks;
    // attached to an agent's game, whose mirror moves the revision as it plays, only the poll
    // asks. A refresh asks for as many changes as are shown, up to history.log's 200, so More's
    // pages stay. A page is kHistoryRows changes; More asks for the next. Clicking a row asks
    // history.show once, and a revert that went through asks history.status and history.log at
    // once. Without a history (history.status fails) the note says why and nothing is asked until
    // the tab is shown again.
    void show_history(bool shown);
    [[nodiscard]] bool history_shown() const noexcept { return history_shown_; }
    [[nodiscard]] const std::vector<HistoryRow>& history_rows() const noexcept {
        return history_rows_;
    }
    // What the last click on the tab did (a revert's, snapshot's or restore's result or failure)
    // while it is up, else why the log is empty or off.
    [[nodiscard]] const std::string& history_note() const noexcept {
        return history_message_.empty() ? history_note_ : history_message_;
    }
    // The next page, from history.log's next; nothing when there is none.
    void history_more();
    // How many history.status and history.log calls the tab has made, failed ones too; for tests.
    [[nodiscard]] std::uint64_t history_calls() const noexcept { return history_calls_; }

    // A change's details, in the inspector column in place of the entity inspector while the tab
    // is shown. Clicking a row (or select_history) asks history.show for the change once and makes
    // the details from it: the label and counts, a Revert change button, then each entry with
    // its command, time, Revert button, world changes (`crate Transform2D/position: [3.0,0.0] ->
    // [5.0,0.0]`, `(default)` for a field at its default and `(none)` for a component that wasn't
    // there; `added lamp`) and files (`notes.txt +1 -1` and the diff's lines). The details hold at
    // most 200 lines, the last saying `... <n> more lines` (an entry cut off has no Revert); a
    // file's diff shows 40 lines then the same, a value 120 characters then an ellipsis. The
    // details go back to the top when another change is selected. The selection stays until
    // another row is clicked or select_history("") closes it, whatever page the log shows and
    // whichever tab is shown.
    void select_history(std::string id);
    [[nodiscard]] const std::string& history_selected() const noexcept { return history_selected_; }
    // The text of the details' lines, top to bottom (the buttons' text is not among them).
    [[nodiscard]] std::vector<std::string> history_detail_lines() const;
    // history.revert through run(). On success the note says `Reverted <n> entries` and the feed
    // shows the revert on the next tick. When the revert is blocked (-32005 with conflicts),
    // history_conflicts() holds them and the details list what blocks it, with Revert those too
    // (the same call with include_later) only when a conflict has later entries that block it,
    // and Cancel; any other failure shows its message in red in the note.
    command::Reply revert_history(const std::string& id, bool entry, bool include_later);
    [[nodiscard]] const json::Array& history_conflicts() const noexcept {
        return history_conflicts_;
    }

    // The History tab's other list, Snapshots (history.log with snapshots), newest first, each
    // row a picture 72 px high beside the label, time, who or what kept it (`checkpoint <n>`,
    // `dropped` or the client) and `unsaved`. A snapshot with no picture (files only, a dropped
    // world, a picture gone from the store, a PNG that won't decode) shows a rect of one color in
    // its place. It is read on the changes' rules (the tab opens, a count in history.status moves,
    // the editor's own write lands, More pages with `next`), and each snapshot's picture
    // (history.show with `frame`) is fetched once, shrunk to fit 192 by 144 pixels and kept in the
    // session's assets as `made:editor/history/<id>.png`, at most one a tick while the list is
    // shown and never while it is hidden. A snapshot selected shows in the details with its
    // picture as history.show gives it (asked on each selection, kept as
    // `made:editor/history/open.png`), a Restore button and what differs from now (history.diff,
    // asked on selecting it and again whenever the list is read). A snapshot and a change are never
    // selected together: selecting one closes the other. With history off the toggles pick no list
    // and the note keeps saying why.
    void show_history_snapshots(bool shown);
    [[nodiscard]] bool history_snapshots_shown() const noexcept { return history_snapshots_; }
    [[nodiscard]] const std::vector<SnapshotRow>& snapshot_rows() const noexcept {
        return snapshot_rows_;
    }
    // history.snapshot through run() with the label trimmed. An empty label asks nothing and the
    // note says `Name the snapshot first`. On success the field clears, the Snapshots list shows
    // with the new snapshot first and selected. Enter in the label field does the same.
    command::Reply take_snapshot(std::string label);
    // history.restore through run(). The note says `Restored <label>`, or why it failed (another
    // session's scene, the game playing).
    command::Reply restore_snapshot(const std::string& id);
    // Selects a snapshot, showing its details; "" closes them. Its picture is asked of history.show
    // (with `frame`) unless it has none, and what differs from now of history.diff; a snapshot the
    // list doesn't hold is named as history.show names it. Selecting the open one again asks
    // nothing.
    void select_snapshot(const std::string& id);
    [[nodiscard]] const std::string& history_selected_snapshot() const noexcept {
        return history_snapshot_;
    }

    // Places the asset at a point of the viewport, in its pixels: an image's sprite on the 2D
    // world there, a model on the 3D ground (y = 0) under it, then selects what it made.
    Result<PlacedAsset> place_asset(const std::string& id, Vec2 point);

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
    // A drag in the viewport: of a tool's handle, or of the camera.
    struct Drag {
        enum class Kind : std::uint8_t { None, Handle, Orbit, Pan } kind = Kind::None;
        Handle handle;
        Vec2 start;  // where it started, in window pixels
        Vec2 center; // the handle's center then, in viewport pixels
        std::string id;
        bool is_3d = false;
        world::Transform2D start2d;
        world::Transform3D start3d;
        world::Affine2D parent2d; // the entity's parent's global transform
        world::Affine3D parent3d;
        world::Affine3D global3d; // the entity's own, to move in the camera's plane
        EditorCamera camera;      // the camera's then
    };

    struct Prompting;
    command::Reply undo_or_redo(std::string_view which);
    void send_prompt();
    Result<std::shared_ptr<ai::Provider>> assistant();
    void start_round();
    void advance_prompt();
    void finish_prompt(std::string note);
    void prompt_note(PromptLine::Kind kind, std::string text);
    [[nodiscard]] std::string prompt_context() const;
    void sync_prompt();

    void sync_palette();
    void sync_scenes();
    void sync_history();
    // Asks history.status; true when its counts moved, false too when history is off.
    bool poll_history();
    // Asks history.log for the first page, or for the one after history_next_, of the list shown
    // and keeps its rows; a refresh asks what differs from the open snapshot again.
    void read_history(bool more);
    // The same for the Changes list.
    void read_changes(bool more);
    void show_history_rows();
    // The same for the Snapshots list.
    void read_snapshots(bool more);
    void show_snapshot_rows();
    // Fetches the picture of the next snapshot that has none known, if one; one a tick.
    void fetch_snapshot_picture();
    // Asks history.show for one snapshot with its picture and keeps the row's picture, shrunk, or
    // notes it has none; with open, keeps it as it came for the details too. Fills item, when
    // given, with the snapshot as the reply names it.
    command::Reply fetch_snapshot(const std::string& id, SnapshotRow* item, bool open);
    // Destroys the Snapshots list's controls from this row on.
    void drop_snapshot_controls(std::size_t from);
    // Lets go of the pictures made in the session's assets.
    void forget_snapshot_pictures();
    // Puts a snapshot's picture, or its placeholder, in its row.
    void show_snapshot_picture(std::size_t row);
    [[nodiscard]] const SnapshotRow* snapshot_row(const std::string& id) const;
    void compare_snapshot();
    // Lets go of the open snapshot and all that was asked for it.
    void close_snapshot();
    // Both lists' rows pressed as the selection says.
    void press_history_rows();
    // The details' lines from history_detail_ or the conflicts, and the controls for them.
    void compose_history_details();
    void show_history_details();
    void apply_history_events();
    // Reads the log at once, after the editor's own revert, snapshot or restore, if the tab is
    // shown.
    void read_history_now();
    void apply_palette_events();
    void sync_assets();
    [[nodiscard]] Vec2 world_point(Vec2 point) const;
    [[nodiscard]] Vec3 ground_point(Vec2 point) const;
    void check_code();
    void read_problems(const json::Value& from);
    void sync_code();

    bool handle_viewport(const input::Event& event);
    void press_viewport(const input::Event& event);
    void drag_to(Vec2 position, bool snap);
    void end_drag(bool keep);
    void zoom_at(Vec2 point, float steps);
    void place_handles();
    void sync_overlay();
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
    // Destroys the controls named prefix and a number, from that number up, until one is missing.
    void drop_from(std::string_view prefix, std::size_t from);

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
    Tool tool_ = Tool::Select;
    EditorCamera camera_;
    debug::Placement placement_;
    bool drawn_ = false;           // a frame has been drawn
    bool shapes_stale_ = false;    // read the 3D shapes again with the next frame
    world::Affine2D frame_canvas_; // the 2D view the last frame drew through
    std::optional<scene3d::CameraView> frame_view3d_;
    std::uint64_t placed_revision_ = ~std::uint64_t{0};
    std::vector<Handle> handles_;
    Drag drag_;
    std::size_t overlay_shown_ = 0; // selection outlines made
    std::unique_ptr<Prompting> prompting_;
    std::deque<PromptLine> prompt_log_;
    std::uint64_t prompt_serial_ = 0; // lines added so far
    std::uint64_t prompt_shown_ = ~std::uint64_t{0};
    std::string prompt_streamed_; // the reply so far, as the panel last showed it
    std::string attached_;
    std::vector<std::string> scene_files_;
    std::string scenes_note_;
    WindowOpener window_opener_;
    std::string code_path_;
    std::string code_saved_; // the file's text as last read or saved
    std::vector<CodeProblem> code_problems_;
    std::vector<std::string> code_files_;
    std::uint64_t code_revision_ = ~std::uint64_t{0};
    std::string code_status_;
    std::string code_asked_;             // the file a click asked to open over unsaved changes
    std::string code_conflict_;          // the file a save found changed on disk
    std::string palette_query_ = "\x01"; // what the list was made for: nothing yet
    std::vector<std::string> palette_matches_;
    std::string palette_command_;
    std::vector<PaletteField> palette_fields_;
    std::string palette_built_; // the command the form's controls were made for
    std::string palette_result_;
    std::string asset_query_ = "\x01";
    std::vector<AssetRow> asset_rows_;
    std::string armed_asset_;
    std::string assets_note_;
    bool code_shown_ = false;
    bool palette_open_ = false;
    bool palette_failed_ = false;
    bool palette_dirty_ = true;
    bool assets_shown_ = false;
    bool assets_dirty_ = true;
    bool scenes_shown_ = false;
    bool scenes_dirty_ = true;
    bool history_shown_ = false;
    bool history_dirty_ = true;         // read the log again
    bool history_rows_dirty_ = true;    // make the rows again
    bool history_off_ = false;          // history.status failed: ask nothing until shown again
    bool history_edit_waiting_ = false; // a move of the editor's revision waits for the next ask
    bool history_details_dirty_ = true; // make the detail controls again
    bool history_revert_entry_ = false; // the blocked revert is of an entry, not a change
    bool history_message_error_ = false;
    bool history_inspector_hidden_ = false; // the entity inspector gives way to the details
    bool history_snapshots_ = false;        // the Snapshots list, not the Changes, is shown
    bool snapshot_picture_open_ = false;    // the open snapshot's picture is in the assets
    bool snapshot_compare_failed_ = false;  // history.diff failed: snapshot_compare_ says why
    std::vector<HistoryRow> history_rows_;
    std::vector<std::string> history_tips_; // each row's tooltip
    std::string history_note_;
    std::string history_next_; // history.log's next: the page after the rows
    // The last history.status's entries, snapshots, changes and bytes.
    std::array<std::int64_t, 4> history_counts_{-1, -1, -1, -1};
    std::uint64_t history_revision_ = ~std::uint64_t{0}; // the session's when the log was read
    std::uint64_t history_poll_ = 0;                     // ticks since the last history.status
    // Ticks since the editor's own revision last asked for the log.
    std::uint64_t history_since_edit_ = kHistoryPollTicks;
    std::uint64_t history_calls_ = 0;
    std::string history_selected_;
    json::Value history_detail_;                 // history.show's reply for the selection
    std::vector<HistoryDetail> history_details_; // the lines made from it
    std::vector<std::string> history_entry_ids_; // the entries behind history_revert_entry_<i>
    json::Array history_conflicts_;              // what blocks the last revert
    std::string history_revert_id_;              // the blocked revert's change or entry
    std::string history_message_;                // what the last click did, over the note
    std::size_t history_made_ = 0;               // the detail rows the controls hold
    std::vector<SnapshotRow> snapshot_rows_;
    std::string history_snapshot_; // the snapshot whose details show
    SnapshotRow snapshot_open_;    // its row
    std::string snapshot_compare_; // what differs from now, as the details say it
    // Each snapshot whose picture was asked: true when the session's assets hold it.
    std::unordered_map<std::string, bool> snapshot_pictures_;
    std::size_t snapshot_cursor_ = 0; // the rows before it have pictures known
    std::size_t snapshot_made_ = 0;   // the snapshot rows the controls hold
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
    // collisions); its target and sizes are the viewport's, its views the editor camera's
    // (Editor::view2d and view3d), and what it draws goes to Editor::frame_drawn. window_options
    // holds the window's size and pixels, and where to draw (the window unless its target is set).
    Result<void> draw(Editor& editor, const world::World& game, canvas::CanvasRenderer& game_canvas,
                      canvas::CanvasOptions game_options,
                      const canvas::CanvasOptions& window_options);

    // The render target the game drew into last, or TextureId::None.
    [[nodiscard]] render::TextureId viewport_target() const noexcept { return target_; }
    // What draws the editor's controls.
    [[nodiscard]] canvas::CanvasRenderer& canvas() noexcept { return *canvas_; }

private:
    render::RenderDevice* device_;
    asset::Assets* assets_;
    std::unique_ptr<canvas::CanvasRenderer> canvas_;
    canvas::FrameContents contents_;
    render::TextureId target_ = render::TextureId::None;
    std::uint32_t target_width_ = 0;
    std::uint32_t target_height_ = 0;
};

// Adds editor.state, editor.select, editor.play, editor.stop, editor.tool, editor.pick,
// editor.camera, editor.prompt, editor.code and editor.place, through which agents see and drive
// the editor a person is using. The editor must outlive the registry's use.
void register_commands(command::Registry& registry, Editor& editor);

} // namespace slash::editor
