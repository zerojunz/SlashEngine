#pragma once

#include "slash/asset/assets.hpp"
#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::gameplay {
class Host;
struct Load;
} // namespace slash::gameplay

namespace slash::plugin {
class Plugins;
} // namespace slash::plugin

namespace slash::history {
class Recorder;
} // namespace slash::history

namespace slash::command {

// The client name of a person's editor attached to a session (slash-cli edit --attach): its edits
// are journaled as this client's, and the steering of people watching (pause, notes) is the
// agent's, not the editor's.
inline constexpr std::string_view kEditorClient = "editor";

namespace work {
class Journal;
} // namespace work

struct SessionOptions {
    // Folder that scene paths are relative to. Commands cannot reach files outside it.
    std::string project_root = ".";
    // What callers of this session may do.
    std::vector<Capability> capabilities = {Capability::Read,  Capability::Edit,
                                            Capability::Run,   Capability::Filesystem,
                                            Capability::Build, Capability::Network};
    // How many edits undo remembers.
    std::size_t history_limit = 100;
    // Keep recent log lines for log.tail. The session installs a log sink that also forwards
    // every line to stderr, and restores the default sink when it is destroyed.
    bool capture_logs = true;
    // Whether commands may write files. Sessions that run tests don't, so a test leaves the
    // project as it was: a command that would write a file fails instead.
    bool write_files = true;
    // The game's own C++ code, made with the same component types as the session
    // (slash/gameplay/host.hpp). The session attaches its world and polls it with the assets, so
    // a rebuilt gameplay library is swapped in between commands and ticks. It must outlive the
    // session.
    gameplay::Host* gameplay = nullptr;
    // The project's plugins (slash/plugin/plugins.hpp), loaded into the session's component
    // types. The session attaches its world, so their systems run in it. It must outlive the
    // session.
    plugin::Plugins* plugins = nullptr;
    // The asset library's folder (slash/library/library.hpp); "" for SLASH_LIBRARY_DIR or
    // ~/.slash/library.
    std::string library_dir{}; // NOLINT(readability-redundant-member-init)
    // Files the session reads in place of what is on disk, by project path, as if they were
    // written: a command's private session tries a file it hasn't written yet (vehicle.design
    // test-drives the recipe it is fitting). A session given files must not write them (give it
    // write_files off), since it would go on reading the given text, not what it wrote.
    std::map<std::string, std::string, std::less<>>
        files{}; // NOLINT(readability-redundant-member-init)
    // The work journal (slash/command/work.hpp) the session writes each command it runs to, with
    // the entities and files it changed; null for none. It must outlive the session.
    work::Journal* journal = nullptr;
    // The project history recorder (slash/history/recorder.hpp) the session gives each command
    // that changed the world or a project file; null for none. It must outlive the session.
    history::Recorder* history = nullptr;
};

// One editing session: a world, the commands that act on it, undo history and recent logs.
// JSON-RPC, MCP and the REST mirror are thin adapters over Session::call.
class Session {
public:
    Session(const world::ComponentRegistry& component_registry, const Registry& command_registry,
            SessionOptions session_options = {});
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    // Runs a command: checks capabilities, validates params against the command's schema, runs
    // it, and records it for undo if it changed the world. A failed command leaves the world as
    // it was. Null params count as an empty object. Commands may call other commands (batch
    // does); nested calls are recorded and rolled back as part of the outermost one.
    //
    // With "dry_run": true, an Edit, Replace or Compound command runs and is then rolled back. Its
    // reply is {"dry_run": true, "result": <its result>, "changes": <diff_scenes>}, or its error.
    Reply call(std::string_view name, const json::Value& params);

    // True while a dry run is running. Commands that write files, such as scene.save inside a
    // batch, check everything but write nothing.
    [[nodiscard]] bool dry_running() const noexcept { return dry_running_; }

    // Called after each outermost command that succeeded and was not a dry run, with its name,
    // its params and the tick it started at, for recording replays; and with "asset.reload"
    // when poll_assets changed the world. An empty listener stops.
    using CallListener = std::function<void(std::string_view command, const json::Value& params,
                                            std::uint64_t tick)>;
    void set_call_listener(CallListener listener) { call_listener_ = std::move(listener); }

    // Sends commands elsewhere instead of running them: an editor attached to another session
    // (slash-cli edit --attach) forwards them to it and mirrors its world. A forward that returns
    // nothing lets the command run here, as the editor's own editor.* commands do.
    using Forward =
        std::function<std::optional<Reply>(std::string_view command, const json::Value& params)>;
    void set_forward(Forward forward) { forward_ = std::move(forward); }
    [[nodiscard]] bool forwarding() const noexcept { return static_cast<bool>(forward_); }
    // Replaces the world with another session's scene, as scene.get gives it, without undo or
    // events: what a mirror shows. The panels see it as a change (revision()).
    Result<void> mirror(const json::Value& scene);
    // How many commands are running: 0 between commands, 1 inside one, more inside a batch.
    // What the world does while it is above 0 is a command's doing.
    [[nodiscard]] int depth() const noexcept { return depth_; }
    // Counts what may have changed the world from outside its systems: each outermost call of a
    // command that isn't a Read, as it starts, and each poll that reloaded a file. Code that
    // keeps state about the world can tell from it whether anything else ran since.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

    [[nodiscard]] world::World& world() noexcept { return world_; }
    [[nodiscard]] const world::World& world() const noexcept { return world_; }
    [[nodiscard]] const world::ComponentRegistry& components() const noexcept {
        return world_.components();
    }
    [[nodiscard]] const Registry& commands() const noexcept { return *commands_; }
    [[nodiscard]] const SessionOptions& options() const noexcept { return options_; }
    [[nodiscard]] bool allowed(Capability capability) const;

    // Resolves a path inside the project folder. Rejects absolute paths and any ".." segment.
    [[nodiscard]] Result<std::string> resolve_path(std::string_view relative) const;
    // Writes a file at a path resolve_path gave, creating its folder if needed, unless the
    // session doesn't write files (SessionOptions::write_files).
    [[nodiscard]] Result<void> write_file(const std::string& full, std::string_view contents) const;

    // Assets loaded from the project folder, and the prefab files the world reads through them.
    [[nodiscard]] asset::Assets& assets() noexcept { return assets_; }
    [[nodiscard]] const asset::Assets& assets() const noexcept { return assets_; }
    // Hot reload: reloads assets whose files changed and updates the instances of changed prefabs,
    // keeping their overrides. Queues an "asset.reloaded" event per changed file and a "command"
    // event named "asset.reload" with the changes to the world. It is not an undo step. Every
    // command polls first; hosts that tick the world also poll between ticks. A changed
    // project.json applies its window, rendering, physics, input and audio settings again, so
    // what project.import or an edit writes there takes effect at once.
    void poll_assets();
    // The gameplay half of poll_assets: if the gameplay library was rebuilt, swaps the new code in
    // (keeping the world's values the new types still take), queues a "gameplay.reloaded" event
    // with what changed and returns it. nullopt if there is no gameplay code or it is unchanged.
    std::optional<gameplay::Load> poll_gameplay();

    // Project files that commands change, such as the storyboard. A command's changes are staged
    // and written together when the outermost command succeeds, so a failed command or a dry run
    // writes nothing, and later commands in a batch read the staged text. If someone else
    // changed a file since the command read it, nothing is written and the command fails.
    //
    // The file's text, or nullopt if it does not exist.
    [[nodiscard]] Result<std::optional<std::string>> read_project_file(std::string_view path);
    // Replaces a file's text. Only commands that change the world (Edit and Compound effects)
    // and undo and redo can stage files.
    Result<void> stage_file(std::string_view path, std::string text);
    // Appends text to an append-only log, such as the storyboard journal. Undo leaves logs alone.
    Result<void> stage_append(std::string_view path, std::string_view text);
    // Removes a project file when the outermost command succeeds; only while a command that stages
    // files runs, as stage_file. Removing a file that isn't there changes nothing.
    Result<void> stage_remove(std::string_view path);
    // The text of each file the command running now, or the batch it is part of, has staged with
    // stage_file and not removed, by project path, as read_project_file reads it: what a stage
    // session of its own is given as SessionOptions::files to see the batch's work. A file the
    // batch removed isn't listed, so such a stage still reads it from disk. Empty between
    // commands.
    [[nodiscard]] std::map<std::string, std::string, std::less<>> staged_texts() const;

    // Undo for changes outside the world: a command that changes files records the call that
    // reverses it and the call that makes it again. Undo and redo run those calls as one staged
    // change; if one fails, for example because the file changed since, nothing changes and undo
    // reports why.
    void add_undo_call(std::string command, json::Value undo_params, json::Value redo_params);
    // Undo for a file a command staged: undo puts back the text it had before (removing it when
    // before is nullopt, as the command made it), and redo writes after again (removing it when
    // after is nullopt, as the command removed it). Either fails and changes nothing if the file
    // changed since.
    void add_undo_file(std::string path, std::optional<std::string> before,
                       std::optional<std::string> after);
    // A file a command wrote outside the undo history (as asset.use copies an asset), made an undo
    // step: part of the running command's step when one runs, else a step of its own, labelled
    // label, that merge_undo can join to others.
    void record_file_step(std::string label, std::string path, std::optional<std::string> before,
                          std::string after);
    // Says the command running now found nothing to change, as a bake that comes out the same,
    // so no undo step is recorded for it.
    void mark_unchanged() noexcept { unchanged_ = true; }
    // Adds fields to the history entry the running outermost command records: a key's array joins
    // the array already there (each item once), and any other value replaces it. Cleared when the
    // next outermost command starts. Does nothing when the session has no history recorder, or for
    // a command undo or redo runs.
    void set_history_extra(json::Value extra);

    // Who is calling, for records such as the storyboard journal: the MCP client's name, or "".
    // A watcher can't change it.
    [[nodiscard]] const std::string& client() const noexcept { return client_; }
    // The client the history records this session's entries under: client(), or "agent".
    [[nodiscard]] std::string history_client() const {
        return client_.empty() ? std::string("agent") : client_;
    }
    // Names who is calling; the history's record of the scene this session has open follows,
    // except while the editor borrows the session.
    void set_client(std::string client) {
        if (!watching_) {
            client_ = std::move(client);
            if (client_ != kEditorClient) {
                own_client_ = client_;
            }
            publish_open_scene();
        }
    }

    // While a watcher's request runs (slash/server/watch.hpp): only Read commands that need no
    // capability but read run, and they go in no journal, so watching leaves the session as the
    // agent left it.
    [[nodiscard]] bool watching() const noexcept { return watching_; }
    void set_watching(bool watching) noexcept { watching_ = watching; }

    // Steering from the people watching (work.pause, work.note) and the agent's own plan
    // (work.plan). While paused is set (an object with "why"), commands that a watcher couldn't
    // run fail with code::kPaused; notes ride on the next reply of the agent's, in "notes".
    struct Steering {
        json::Value paused;
        json::Array notes;
        json::Value plan;
    };
    [[nodiscard]] Steering& steering() noexcept { return steering_; }
    [[nodiscard]] const Steering& steering() const noexcept { return steering_; }

    // The project-relative path of the open scene, or "" for an unsaved one.
    [[nodiscard]] const std::string& scene_path() const noexcept { return scene_path_; }
    // Opening, making or saving a scene sets its path, and the world then matches its file.
    void set_scene_path(std::string path);
    // A command rewrote the open scene's file to `scene` (its world in scene-file form): the
    // world counts as saved while it equals it, now and when the command settles.
    void set_saved_world(json::Value scene);
    // Whether the world has edits (or undos) since the scene was last opened, made or saved.
    [[nodiscard]] bool unsaved() const noexcept { return unsaved_; }
    // This writer's lines numbered at or below it were made in a world this session has since
    // replaced.
    [[nodiscard]] std::int64_t unsaved_world_from() const noexcept { return unsaved_world_from_; }
    // Whether a command that replaces the world (scene.new, scene.open, replay.run, replay.seek)
    // succeeded earlier in the current outermost call, so a batch's later commands act on a new
    // world.
    [[nodiscard]] bool world_replaced_in_call() const noexcept { return replaced_; }
    // Whether an edit command that changed the world succeeded earlier in the current outermost
    // call, so the world has changes no entry records yet.
    [[nodiscard]] bool world_edited_in_call() const noexcept { return edited_; }

    // A copy of the world's entities in scene-file form, with the prefabs they extend so it
    // restores without reading prefab files.
    struct SavedWorld {
        json::Value scene;
        world::PrefabLinks links;
    };
    [[nodiscard]] SavedWorld save() const;
    // Replaces the world's entities with a saved copy. Entity events are not queued; the
    // command's own event says what changed.
    void restore(const SavedWorld& saved);
    // Replaces the world with `saved` as scene `scene` ("" for an unsaved world), marked unsaved
    // or saved, inside an Edit command: undo puts back the world, the scene path and the unsaved
    // flag, and redo makes them again. When `scene` differs from the scene open before, the
    // command's history entry diffs the world from `base` (the scene file's content before; null
    // for none) under `scene`, and an unsaved world it replaces is written as a dropped line.
    // Fails outside a command or while undo or redo runs.
    Result<void> open_world(const SavedWorld& saved, std::string scene, bool unsaved,
                            const json::Value& base);

    // Undo history. Each entry is labelled with the command that made it. Undo restores the
    // entities and their components; the tick counter keeps counting.
    Reply undo();
    Reply redo();
    // Oldest first: the last label is the next one undo reverts.
    [[nodiscard]] std::vector<std::string> undo_labels() const;
    // Next first: the first label is the next one redo applies.
    [[nodiscard]] std::vector<std::string> redo_labels() const;
    void clear_history();
    // Puts the undo and redo history aside, starting an empty one, and brings it back in place of
    // what was recorded since: the editor's Play and Stop, so that undo after Stop goes on from
    // the last edit before Play. Setting it aside again replaces what was set aside.
    void set_aside_history();
    void bring_back_history();
    // How many undo steps commands have recorded so far (undo and redo record none), to tell how
    // many a piece of work made.
    [[nodiscard]] std::uint64_t recorded_steps() const noexcept { return recorded_steps_; }
    // How many times the history moved other than by recording a step: undo, redo, a scene that
    // cleared it, Play and Stop. While it stays the same, the last steps recorded are the last
    // steps remembered.
    [[nodiscard]] std::uint64_t history_changes() const noexcept { return history_changes_; }
    // Makes the last steps undo steps one, labelled label, so undo reverts them together and redo
    // makes them again, as the editor does with what a prompt changed. Merges fewer when fewer are
    // remembered.
    void merge_undo(std::size_t steps, std::string label);

    // Whether the world should advance in real time. Hosts that tick the world on their own clock,
    // such as slash-cli run --serve, register play and pause (register_run_commands) and step the
    // world only while this is true. Sessions start paused; such hosts call set_playing(true).
    [[nodiscard]] bool playing() const noexcept { return playing_; }
    void set_playing(bool playing) noexcept { playing_ = playing; }

    // Named copies of the world's entities, for world.snapshot, world.diff and world.restore.
    // Taking a snapshot under a name in use replaces it; a session holds at most kMaxSnapshots.
    static constexpr std::size_t kMaxSnapshots = 100;
    Result<void> take_snapshot(std::string name);
    // The snapshot with this name, or nullptr.
    [[nodiscard]] const SavedWorld* find_snapshot(std::string_view name) const;
    // Every snapshot name, sorted.
    [[nodiscard]] std::vector<std::string_view> snapshot_names() const;

    // Event subscriptions, for events.subscribe, events.read and events.unsubscribe. While one
    // wants them, the session queues entity.created and entity.destroyed, events gameplay code
    // emits, and a "command" event with the changes for each command that changed the world
    // (undo and redo included). A failed command or a dry run queues nothing.
    static constexpr std::size_t kMaxSubscriptions = 16;
    static constexpr std::size_t kMaxQueuedEvents = 1000;
    // Kinds and ids filter the events; empty lists let every one through. Returns the
    // subscription's name.
    Result<std::string> subscribe(std::vector<std::string> kinds, std::vector<std::string> ids);
    struct EventBatch {
        json::Array events;        // oldest first
        std::uint64_t dropped = 0; // events lost since the last read because the queue was full
        bool more = false;         // events are still queued
    };
    // Takes up to limit queued events. Null if no subscription has this name.
    [[nodiscard]] std::optional<EventBatch> read_events(std::string_view subscription,
                                                        std::size_t limit);
    // False if no subscription has this name.
    bool unsubscribe(std::string_view subscription);
    [[nodiscard]] std::vector<std::string_view> subscription_names() const;

    // The most recent captured log lines, oldest first. Only one session at a time should
    // capture logs, since the log sink is global.
    [[nodiscard]] std::vector<std::string> recent_logs(std::size_t count) const;

private:
    struct UndoCall {
        std::string command;
        json::Value undo;
        json::Value redo;
    };

    struct UndoFile {
        std::string path;
        std::optional<std::string> before; // nullopt: there was no file
        std::optional<std::string> after;
    };

    // The scene path and unsaved flag a step's undo or redo puts back with its world.
    struct WorldPlace {
        std::string scene;
        bool unsaved = false;
    };

    struct Snapshot {
        std::string label;
        SavedWorld saved;
        std::vector<UndoCall> calls;
        bool restores_world = true; // false when the step changed only files
        std::vector<UndoFile> files;
        std::string history_id; // the history entry the step's command wrote, or ""
        // Where the session was before the step (after it, on a redo step). A step that opened a
        // world (open_world) goes back there exactly; other steps leave the scene path and mark
        // the world unsaved. A merged step takes it from its first step.
        WorldPlace place{};
        bool opened = false; // the step, or one merged into it, opened a world
        // unsaved_world_from_ before the step (after it, on a redo step): an undo or redo that
        // goes back to an unsaved world puts it back, so that world's drafts revert again.
        std::int64_t world_from = 0;
    };

    // What the running outermost command did with open_world.
    struct OpenedWorld {
        std::string scene;
        bool unsaved = false;
        json::Value base;
    };

    struct StagedFile {
        std::optional<std::string> seen; // on disk when the command first read it
        std::optional<std::string> text; // what to write, if the command replaced it
        std::string append;              // what to append
        bool remove = false;             // remove the file instead
    };

    struct Subscription {
        std::vector<std::string> kinds;
        std::vector<std::string> ids;
        std::deque<json::Value> events;
        std::uint64_t dropped = 0;
    };

    Reply call_command(std::string_view name, const json::Value& params);
    Reply run(const Command& command, const json::Value& params);
    // The reply, or a failure if the world's Transform2D children have a problem now that
    // wasn't in before.
    [[nodiscard]] Reply keeps_tree(const std::vector<world::TreeProblem>& before,
                                   Reply reply) const;
    void on_world_event(const world::Event& event);
    void publish(const world::Event& event);
    // Queues a command event if a subscription wants one.
    void publish_changes(std::string_view command, const SavedWorld& before,
                         const SavedWorld& after, const json::Value* precomputed = nullptr);
    [[nodiscard]] bool wants(std::string_view kind) const;
    void deliver(std::string_view kind, const std::vector<std::string>& ids, json::Value event);
    void remember(std::deque<Snapshot>& stack, Snapshot snapshot) const;
    // Stages files until commit_files or discard_files.
    void begin_files();
    Result<void> commit_files();
    void discard_files();
    Result<StagedFile*> staged(std::string_view path);
    [[nodiscard]] Result<std::optional<std::string>> read_disk(std::string_view path) const;
    // Runs a step's undo calls (or its redo calls) as one staged change.
    Reply replay(const Snapshot& step, bool undo);
    // The scene file's JSON as it is on disk now (null for none, or an unsaved world).
    [[nodiscard]] json::Value scene_file_base(const std::string& scene) const;
    // An undo or redo that goes to another scene, before it changes the world: keeps the unsaved
    // world it leaves (`leaving`) as a dropped line unless it equals the scene file it came from
    // (`leaving_file`, read before the step's file writes), and moves unsaved_world_from_ as a
    // restore does.
    void enter_scene(const WorldPlace& place, const json::Value& leaving, std::int64_t world_from,
                     const json::Value& leaving_file);

    // Applies project.json's settings to the world if the file changed since they last were.
    void poll_project();
    // Tells the history recorder the scene this session has open; logs and continues on failure.
    void publish_open_scene() const;

    const Registry* commands_;
    SessionOptions options_;
    std::optional<platform::FileStamp> project_stamp_; // project.json's when last applied
    asset::Assets assets_;
    world::World world_;
    std::string scene_path_;
    std::deque<Snapshot> undo_;
    std::deque<Snapshot> redo_;
    std::deque<Snapshot> undo_aside_;
    std::deque<Snapshot> redo_aside_;
    std::map<std::string, SavedWorld, std::less<>> snapshots_;
    int depth_ = 0; // how many commands are running (more than one inside a batch)
    std::uint64_t revision_ = 0;
    std::uint64_t recorded_steps_ = 0;
    std::uint64_t history_changes_ = 0;
    bool history_returned_ = false; // bring_back_history ran in the command running now
    bool edited_ = false;           // an Edit command succeeded during the outermost call
    bool unchanged_ = false;        // the command running now called mark_unchanged
    bool replaced_ = false;         // a Replace command succeeded during the outermost call
    bool dry_running_ = false;
    bool playing_ = false;
    bool unsaved_ = false;
    std::int64_t unsaved_world_from_ = 0;
    bool unsaved_aside_ = false; // unsaved_ when Play set the history aside
    // The world as it was when the outermost command running last set the scene's path (opened,
    // made or saved it); the world is unsaved after the command if it differs from this.
    std::optional<json::Value> saved_in_call_;
    // Set by open_world in the outermost command running now.
    std::optional<OpenedWorld> opened_;
    std::map<std::string, Subscription, std::less<>> subscriptions_;
    std::uint64_t next_subscription_ = 1;
    std::uint64_t next_event_ = 1;
    std::vector<world::Event> pending_events_; // from the command running now, kept if it succeeds
    bool buffering_events_ = false;
    bool muted_events_ = false; // while restoring a snapshot, which recreates every entity
    std::map<std::string, StagedFile, std::less<>> staged_;
    bool staging_ = false;
    std::vector<UndoCall> undo_calls_; // from the command running now
    std::vector<UndoFile> undo_files_;
    // Files the command running now committed through stage_file/stage_remove, for the history.
    std::vector<UndoFile> written_files_;
    // Files the command running now wrote with write_file, outside the staged path, for the
    // history (scene.save writes its scene this way).
    mutable std::vector<UndoFile> loose_writes_;
    bool committing_ = false; // commit_files is writing, which written_files_ records
    // Records loose_writes_ as one entry of `command` unless the entry of its edit already holds
    // them; `args` are the command's params. `draft` marks the world as unsaved.
    void record_loose_writes(std::string_view command, const json::Value& args, bool draft);
    // Looks for edits made outside the engine, at most once a second, and records them.
    void scan_outside_edits() const;
    bool replaying_ = false; // undo or redo is running a step's calls
    bool watching_ = false;
    bool journaling_ = false; // the outermost command running now goes in the journal
    std::string client_;
    // What the outermost command running now changed, for the journal.
    json::Value journal_changes_;
    // The last client other than the editor's to name itself, for the open-scene record.
    std::string own_client_;
    // Fields the running outermost command added to its history entry.
    // NOLINTNEXTLINE(readability-redundant-member-init): an object, not null
    json::Value history_extra_ = json::Object{};
    mutable std::vector<std::string> journal_files_;
    CallListener call_listener_;
    Forward forward_;
    mutable std::mutex logs_mutex_; // the log sink may run on any thread
    std::deque<std::string> logs_;
    Steering steering_;
};

} // namespace slash::command
