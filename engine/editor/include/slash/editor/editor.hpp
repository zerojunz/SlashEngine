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

namespace slash::editor {

inline constexpr std::string_view kViewportTarget = "viewport";
inline constexpr std::string_view kPlaySnapshot = "editor.play";
inline constexpr std::size_t kConsoleLines = 200;
inline constexpr std::uint64_t kHistoryPollTicks = 30;
inline constexpr std::size_t kHistoryRows = 50;

struct Rect {
    Vec2 position;
    Vec2 size;

    [[nodiscard]] bool contains(Vec2 point) const {
        return point.x >= position.x && point.y >= position.y && point.x < position.x + size.x &&
               point.y < position.y + size.y;
    }
    bool operator==(const Rect&) const = default;
};

enum class Mode : std::uint8_t { Edit, Play };

struct ConsoleLine {
    std::string text;
    bool error = false;

    bool operator==(const ConsoleLine&) const = default;
};

enum class Tool : std::uint8_t { Select, Move, Rotate, Scale };

[[nodiscard]] std::string_view tool_name(Tool tool);
[[nodiscard]] std::optional<Tool> tool_from_name(std::string_view name);

struct EditorCamera {
    bool active = false;
    Vec2 center;
    float zoom = 1.0F;
    Vec3 target;
    float yaw = 0.0F;
    float pitch = 0.0F;
    float distance = 10.0F;

    bool operator==(const EditorCamera&) const = default;
};

struct PromptLine {
    enum class Kind : std::uint8_t { Person, Reply, Command, Error, Note };
    Kind kind = Kind::Note;
    std::string text;

    bool operator==(const PromptLine&) const = default;
};

struct PromptOptions {
    std::vector<std::string> images;
    bool view = false;
};

struct CodeProblem {
    std::string file;
    int line = 0;
    int column = 0;
    std::string message;
    bool error = true;

    bool operator==(const CodeProblem&) const = default;
};

struct HistoryRow {
    std::string id, client, label, time, machine, writer;
    std::int64_t entries = 0, added = 0, removed = 0, changed = 0, files = 0;

    bool operator==(const HistoryRow&) const = default;
};

struct HistoryConflictRow {
    std::string id, kind, path, scene, entity, component, pointer, at;
    std::string mine_client, theirs_client, mine_machine, theirs_machine;
    json::Value base, mine, theirs;

    bool operator==(const HistoryConflictRow&) const = default;
};

struct SnapshotRow {
    std::string id, label, time, client, scene;
    std::int64_t checkpoint = 0;
    std::int64_t files = 0;
    bool frame = false, dropped = false, unsaved = false;

    bool operator==(const SnapshotRow&) const = default;
};

struct HistoryDetail {
    enum class Tone : std::uint8_t { Plain, Dim, Added, Removed, Error };
    std::string text;
    Tone tone = Tone::Plain;
    bool placeholder = false;
    std::string button;
    std::string button_text;
    std::string field;
    std::string field_placeholder;
    std::string picture;

    bool operator==(const HistoryDetail&) const = default;
};

struct PaletteField {
    std::string name;
    std::string type;
    bool required = false;
    std::string control;

    bool operator==(const PaletteField&) const = default;
};

struct AssetRow {
    std::string id;
    std::string type;
    std::string description;

    bool operator==(const AssetRow&) const = default;
};

struct PlacedAsset {
    std::string path;
    std::string entity;
};

inline constexpr int kMaxPromptRounds = 16;

class Editor {
public:
    explicit Editor(command::Session& session);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;
    Editor(Editor&&) = delete;
    Editor& operator=(Editor&&) = delete;

    bool handle(const input::Event& event);

    void update(Vec2 window, double tick_seconds);

    [[nodiscard]] const world::World* world() const { return &world_; }
    [[nodiscard]] world::World& ui() { return world_; }
    [[nodiscard]] Rect viewport() const noexcept { return viewport_; }

    [[nodiscard]] Mode mode() const noexcept { return mode_; }
    Result<void> play();
    Result<void> stop();

    [[nodiscard]] const std::vector<std::string>& selection() const noexcept { return selection_; }
    Result<void> select(std::vector<std::string> ids);

    command::Reply run_line(std::string_view line);
    command::Reply run(std::string_view name, const json::Value& params);

    [[nodiscard]] const std::deque<ConsoleLine>& console() const noexcept { return console_; }
    void note(std::string text, bool error = false);

    void set_attached(std::string id) { attached_ = std::move(id); }
    [[nodiscard]] const std::string& attached() const noexcept { return attached_; }

    [[nodiscard]] Tool tool() const noexcept { return tool_; }
    void set_tool(Tool tool);

    [[nodiscard]] const EditorCamera& camera() const noexcept { return camera_; }
    void set_camera(const EditorCamera& camera);
    void reset_camera();
    void wake_camera();
    Result<void> focus(std::string_view id);
    [[nodiscard]] std::optional<world::Affine2D> view2d() const;
    [[nodiscard]] std::optional<scene3d::CameraView> view3d() const;

    void frame_drawn(const canvas::FrameContents& contents, asset::Assets& assets);
    [[nodiscard]] Result<std::string> pick(Vec2 point) const;
    [[nodiscard]] std::vector<debug::ScreenRect> outlines() const;

    enum class Part : std::uint8_t { None, Center, X, Y, Z, Ring };
    struct Handle {
        Part part = Part::None;
        Vec2 at;
        Vec2 direction;
        Vec3 axis;
        float units = 0.0F;
    };
    [[nodiscard]] const std::vector<Handle>& handles() const noexcept { return handles_; }

    Result<void> prompt(const std::string& text, PromptOptions options = {});
    void set_assistant(std::shared_ptr<ai::Provider> provider, std::string model);
    [[nodiscard]] bool prompting() const noexcept;
    void stop_prompt();
    void new_chat();
    [[nodiscard]] const std::deque<PromptLine>& prompt_log() const noexcept { return prompt_log_; }
    [[nodiscard]] bool wants_view() const noexcept;
    void view_drawn(std::string png);

    Result<void> open_code(const std::string& path, bool discard = false);
    void show_code(bool shown);
    [[nodiscard]] bool code_shown() const noexcept { return code_shown_; }
    [[nodiscard]] const std::string& code_path() const noexcept { return code_path_; }
    [[nodiscard]] const std::string& code_text() const;
    [[nodiscard]] bool code_dirty() const;
    void set_code_text(std::string text);
    Result<void> save_code();
    [[nodiscard]] const std::vector<CodeProblem>& code_problems() const noexcept {
        return code_problems_;
    }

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

    void show_assets(bool shown);
    [[nodiscard]] bool assets_shown() const noexcept { return assets_shown_; }
    void search_assets(std::string text);
    [[nodiscard]] const std::vector<AssetRow>& asset_rows() const noexcept { return asset_rows_; }
    void arm_asset(std::string id);
    [[nodiscard]] const std::string& armed_asset() const noexcept { return armed_asset_; }
    void show_scenes(bool shown);
    [[nodiscard]] bool scenes_shown() const noexcept { return scenes_shown_; }
    [[nodiscard]] const std::vector<std::string>& scene_files() const noexcept {
        return scene_files_;
    }
    Result<std::string> open_scene_file(const std::string& path);
    using WindowOpener = std::function<Result<void>(const std::string& path)>;
    void set_window_opener(WindowOpener opener) { window_opener_ = std::move(opener); }

    void show_history(bool shown);
    [[nodiscard]] bool history_shown() const noexcept { return history_shown_; }
    [[nodiscard]] const std::vector<HistoryRow>& history_rows() const noexcept {
        return history_rows_;
    }
    [[nodiscard]] const std::string& history_note() const noexcept {
        return history_message_.empty() ? history_note_ : history_message_;
    }
    void history_more();
    [[nodiscard]] std::uint64_t history_calls() const noexcept { return history_calls_; }

    void select_history(std::string id);
    [[nodiscard]] const std::string& history_selected() const noexcept { return history_selected_; }
    [[nodiscard]] std::vector<std::string> history_detail_lines() const;
    command::Reply revert_history(const std::string& id, bool entry, bool include_later);
    [[nodiscard]] const json::Array& history_conflicts() const noexcept {
        return history_conflicts_;
    }

    void show_history_snapshots(bool shown);
    [[nodiscard]] bool history_snapshots_shown() const noexcept { return history_snapshots_; }
    void show_history_conflicts(bool shown);
    [[nodiscard]] bool history_conflicts_shown() const noexcept { return history_conflicts_view_; }
    [[nodiscard]] const std::vector<HistoryConflictRow>& shared_conflicts() const noexcept {
        return shared_conflicts_;
    }
    [[nodiscard]] const std::string& history_machine() const noexcept { return history_machine_; }
    void select_conflict(const std::string& id);
    [[nodiscard]] const std::string& history_selected_conflict() const noexcept {
        return history_conflict_id_;
    }
    command::Reply resolve_conflict(const std::string& id, const std::string& take);
    command::Reply resolve_conflict_value(const std::string& id, const std::string& text);
    [[nodiscard]] const std::vector<SnapshotRow>& snapshot_rows() const noexcept {
        return snapshot_rows_;
    }
    command::Reply take_snapshot(std::string label);
    command::Reply restore_snapshot(const std::string& id);
    void select_snapshot(const std::string& id);
    [[nodiscard]] const std::string& history_selected_snapshot() const noexcept {
        return history_snapshot_;
    }

    Result<PlacedAsset> place_asset(const std::string& id, Vec2 point);

    [[nodiscard]] json::Value state() const;

    struct SceneRow {
        std::string id;
        int depth = 0;
        bool operator==(const SceneRow&) const = default;
    };
    [[nodiscard]] const std::vector<SceneRow>& scene_rows() const noexcept { return rows_; }

    struct FieldRow {
        std::string control;
        std::string component;
        std::string field;
        std::string text;
        bool operator==(const FieldRow&) const = default;
    };
    [[nodiscard]] const std::vector<FieldRow>& fields() const noexcept { return fields_; }

private:
    struct Drag {
        enum class Kind : std::uint8_t { None, Handle, Orbit, Pan } kind = Kind::None;
        Handle handle;
        Vec2 start;
        Vec2 center;
        std::string id;
        bool is_3d = false;
        world::Transform2D start2d;
        world::Transform3D start3d;
        world::Affine2D parent2d;
        world::Affine3D parent3d;
        world::Affine3D global3d;
        EditorCamera camera;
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
    bool poll_history();
    void read_history(bool more);
    void read_changes(bool more);
    void show_history_rows();
    void read_snapshots(bool more);
    void show_snapshot_rows();
    void read_conflicts();
    void show_conflict_rows();
    void clear_history_list();
    void fetch_snapshot_picture();
    command::Reply fetch_snapshot(const std::string& id, SnapshotRow* item, bool open);
    void drop_snapshot_controls(std::size_t from);
    void forget_snapshot_pictures();
    void show_snapshot_picture(std::size_t row);
    [[nodiscard]] const SnapshotRow* snapshot_row(const std::string& id) const;
    void compare_snapshot();
    void close_snapshot();
    void press_history_rows();
    void compose_history_details();
    void show_history_details();
    void apply_history_events();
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
    bool sync_inspector();
    void sync_console();
    void apply_events();
    void submit_field(const FieldRow& row, const std::string& text);
    void shortcut(const input::Event& event);
    void delete_selection();
    void drop_focus_outside(Vec2 at);
    Result<void> begin_play();
    [[nodiscard]] bool editing_text() const;
    void push_game(const input::Event& event) const;
    entt::entity make(std::string_view id, const json::Value& components);
    void set_children(entt::entity parent, const std::vector<entt::entity>& children);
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
    std::uint64_t scene_revision_ = ~std::uint64_t{0};
    std::uint64_t inspector_revision_ = ~std::uint64_t{0};
    std::uint64_t refreshed_tick_ = 0;
    std::string inspected_;
    std::size_t console_shown_ = 0;
    std::uint64_t console_serial_ = 0;
    std::uint32_t pressing_ = 0;
    Tool tool_ = Tool::Select;
    EditorCamera camera_;
    debug::Placement placement_;
    bool drawn_ = false;
    bool shapes_stale_ = false;
    world::Affine2D frame_canvas_;
    std::optional<scene3d::CameraView> frame_view3d_;
    std::uint64_t placed_revision_ = ~std::uint64_t{0};
    std::vector<Handle> handles_;
    Drag drag_;
    std::size_t overlay_shown_ = 0;
    std::unique_ptr<Prompting> prompting_;
    std::deque<PromptLine> prompt_log_;
    std::uint64_t prompt_serial_ = 0;
    std::uint64_t prompt_shown_ = ~std::uint64_t{0};
    std::string prompt_streamed_;
    std::string attached_;
    std::vector<std::string> scene_files_;
    std::string scenes_note_;
    WindowOpener window_opener_;
    std::string code_path_;
    std::string code_saved_;
    std::vector<CodeProblem> code_problems_;
    std::vector<std::string> code_files_;
    std::uint64_t code_revision_ = ~std::uint64_t{0};
    std::string code_status_;
    std::string code_asked_;
    std::string code_conflict_;
    std::string palette_query_ = "\x01";
    std::vector<std::string> palette_matches_;
    std::string palette_command_;
    std::vector<PaletteField> palette_fields_;
    std::string palette_built_;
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
    bool history_dirty_ = true;
    bool history_rows_dirty_ = true;
    bool history_off_ = false;
    bool history_edit_waiting_ = false;
    bool history_details_dirty_ = true;
    bool history_revert_entry_ = false;
    bool history_message_error_ = false;
    bool history_inspector_hidden_ = false;
    bool history_snapshots_ = false;
    bool history_conflicts_view_ = false;
    bool snapshot_picture_open_ = false;
    bool snapshot_compare_failed_ = false;
    std::vector<HistoryRow> history_rows_;
    std::vector<std::string> history_tips_;
    std::string history_note_;
    std::string history_next_;
    std::string history_machine_;
    std::string history_machine_id_;
    std::string history_mode_;
    std::int64_t history_open_conflicts_ = 0;
    std::array<std::int64_t, 6> history_counts_{-1, -1, -1, -1, -1, -1};
    std::uint64_t history_revision_ = ~std::uint64_t{0};
    std::uint64_t history_poll_ = 0;
    std::uint64_t history_since_edit_ = kHistoryPollTicks;
    std::uint64_t history_calls_ = 0;
    std::string history_selected_;
    json::Value history_detail_;
    std::vector<HistoryDetail> history_details_;
    std::vector<std::string> history_entry_ids_;
    json::Array history_conflicts_;
    std::vector<HistoryConflictRow> shared_conflicts_;
    json::Array shared_superseded_;
    std::string history_conflict_id_;
    std::string history_resolve_error_;
    std::string history_revert_id_;
    std::string history_message_;
    std::size_t history_made_ = 0;
    std::vector<SnapshotRow> snapshot_rows_;
    std::string history_snapshot_;
    SnapshotRow snapshot_open_;
    std::string snapshot_compare_;
    std::unordered_map<std::string, bool> snapshot_pictures_;
    std::size_t snapshot_cursor_ = 0;
    std::size_t snapshot_made_ = 0;
};

class Frame {
public:
    Frame(render::RenderDevice& device, asset::Assets& assets);
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    Frame(Frame&&) = delete;
    Frame& operator=(Frame&&) = delete;

    Result<void> draw(Editor& editor, const world::World& game, canvas::CanvasRenderer& game_canvas,
                      canvas::CanvasOptions game_options,
                      const canvas::CanvasOptions& window_options);

    [[nodiscard]] render::TextureId viewport_target() const noexcept { return target_; }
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

void register_commands(command::Registry& registry, Editor& editor);

}
