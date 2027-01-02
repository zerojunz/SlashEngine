#pragma once

#include "slash/asset/assets.hpp"
#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/scene.hpp"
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
}

namespace slash::plugin {
class Plugins;
}

namespace slash::history {
class Recorder;
struct ApplyReport;
}

namespace slash::command {

inline constexpr std::string_view kEditorClient = "editor";

namespace work {
class Journal;
}

struct SessionOptions {
    std::string project_root = ".";
    std::vector<Capability> capabilities = {Capability::Read,  Capability::Edit,
                                            Capability::Run,   Capability::Filesystem,
                                            Capability::Build, Capability::Network};
    std::size_t history_limit = 100;
    bool capture_logs = true;
    bool write_files = true;
    gameplay::Host* gameplay = nullptr;
    plugin::Plugins* plugins = nullptr;
    std::string library_dir{}; // NOLINT(readability-redundant-member-init)
    std::map<std::string, std::string, std::less<>>
        files{}; // NOLINT(readability-redundant-member-init)
    work::Journal* journal = nullptr;
    history::Recorder* history = nullptr;
    std::string face_data{}; // NOLINT(readability-redundant-member-init)
};

class Session {
public:
    Session(const world::ComponentRegistry& component_registry, const Registry& command_registry,
            SessionOptions session_options = {});
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    Reply call(std::string_view name, const json::Value& params);

    [[nodiscard]] bool dry_running() const noexcept { return dry_running_; }

    using CallListener = std::function<void(std::string_view command, const json::Value& params,
                                            std::uint64_t tick)>;
    void set_call_listener(CallListener listener) { call_listener_ = std::move(listener); }

    using Forward =
        std::function<std::optional<Reply>(std::string_view command, const json::Value& params)>;
    void set_forward(Forward forward) { forward_ = std::move(forward); }
    [[nodiscard]] bool forwarding() const noexcept { return static_cast<bool>(forward_); }
    Result<void> mirror(const json::Value& scene);
    [[nodiscard]] int depth() const noexcept { return depth_; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

    [[nodiscard]] world::World& world() noexcept { return world_; }
    [[nodiscard]] const world::World& world() const noexcept { return world_; }
    [[nodiscard]] const world::ComponentRegistry& components() const noexcept {
        return world_.components();
    }
    [[nodiscard]] const Registry& commands() const noexcept { return *commands_; }
    [[nodiscard]] const SessionOptions& options() const noexcept { return options_; }
    [[nodiscard]] bool allowed(Capability capability) const;

    [[nodiscard]] Result<std::string> resolve_path(std::string_view relative) const;
    [[nodiscard]] Result<void> write_file(const std::string& full, std::string_view contents) const;

    [[nodiscard]] asset::Assets& assets() noexcept { return assets_; }
    [[nodiscard]] const asset::Assets& assets() const noexcept { return assets_; }
    void poll_assets();
    std::optional<gameplay::Load> poll_gameplay();

    [[nodiscard]] Result<std::optional<std::string>> read_project_file(std::string_view path);
    Result<void> stage_file(std::string_view path, std::string text);
    Result<void> stage_append(std::string_view path, std::string_view text);
    Result<void> stage_remove(std::string_view path);
    [[nodiscard]] std::map<std::string, std::string, std::less<>> staged_texts() const;

    void add_undo_call(std::string command, json::Value undo_params, json::Value redo_params);
    void add_undo_file(std::string path, std::optional<std::string> before,
                       std::optional<std::string> after);
    void record_file_step(std::string label, std::string path, std::optional<std::string> before,
                          std::string after);
    void mark_unchanged() noexcept { unchanged_ = true; }
    void set_history_extra(json::Value extra);
    struct HistoryResolution {
        std::vector<std::string> resolves;
        std::map<std::string, std::int64_t> seen_override;
        struct FileRecord {
            std::string path;
            std::optional<std::string> before;
            std::optional<std::string> after;
        };
        std::vector<FileRecord> force_files;
        std::function<Result<void>(const std::string& id, std::int64_t n, const std::string& time,
                                   const std::map<std::string, std::int64_t>& view)>
            on_recorded;
    };
    void set_history_resolution(HistoryResolution resolution);
    void sync_shared_history(bool blocking_lock = false, bool force = false);
    [[nodiscard]] Result<std::int64_t> apply_shared_history(bool blocking_lock = true);

    [[nodiscard]] const std::string& client() const noexcept { return client_; }
    [[nodiscard]] std::string history_client() const {
        return client_.empty() ? std::string("agent") : client_;
    }
    void set_client(std::string client) {
        if (!watching_) {
            client_ = std::move(client);
            if (client_ != kEditorClient) {
                own_client_ = client_;
            }
            publish_open_scene();
        }
    }

    [[nodiscard]] bool watching() const noexcept { return watching_; }
    void set_watching(bool watching) noexcept { watching_ = watching; }

    struct Steering {
        json::Value paused;
        json::Array notes;
        json::Value plan;
    };
    [[nodiscard]] Steering& steering() noexcept { return steering_; }
    [[nodiscard]] const Steering& steering() const noexcept { return steering_; }

    [[nodiscard]] const std::string& scene_path() const noexcept { return scene_path_; }
    void set_scene_path(std::string path);
    void set_saved_world(json::Value scene);
    [[nodiscard]] bool unsaved() const noexcept { return unsaved_; }
    [[nodiscard]] std::int64_t unsaved_world_from() const noexcept { return unsaved_world_from_; }
    [[nodiscard]] bool world_replaced_in_call() const noexcept { return replaced_; }
    [[nodiscard]] bool world_edited_in_call() const noexcept { return edited_; }

    struct SavedWorld {
        json::Value scene;
        world::PrefabLinks links;
    };
    [[nodiscard]] SavedWorld save() const;
    void restore(const SavedWorld& saved);
    Result<void> open_world(const SavedWorld& saved, std::string scene, bool unsaved,
                            const json::Value& base);

    Reply undo();
    Reply redo();
    [[nodiscard]] std::vector<std::string> undo_labels() const;
    [[nodiscard]] std::vector<std::string> redo_labels() const;
    [[nodiscard]] std::size_t undo_delta_steps() const noexcept;
    [[nodiscard]] std::size_t undo_full_snapshot_steps() const noexcept;
    [[nodiscard]] std::size_t undo_touched_entities(std::size_t index) const noexcept;
    void clear_history();
    void set_aside_history();
    void bring_back_history();
    [[nodiscard]] std::uint64_t recorded_steps() const noexcept { return recorded_steps_; }
    [[nodiscard]] std::uint64_t history_changes() const noexcept { return history_changes_; }
    void merge_undo(std::size_t steps, std::string label);

    [[nodiscard]] bool playing() const noexcept { return playing_; }
    void set_playing(bool playing) noexcept { playing_ = playing; }

    static constexpr std::size_t kMaxSnapshots = 100;
    Result<void> take_snapshot(std::string name);
    [[nodiscard]] const SavedWorld* find_snapshot(std::string_view name) const;
    [[nodiscard]] std::vector<std::string_view> snapshot_names() const;

    static constexpr std::size_t kMaxSubscriptions = 16;
    static constexpr std::size_t kMaxQueuedEvents = 1000;
    Result<std::string> subscribe(std::vector<std::string> kinds, std::vector<std::string> ids);
    struct EventBatch {
        json::Array events;
        std::uint64_t dropped = 0;
        bool more = false;
    };
    [[nodiscard]] std::optional<EventBatch> read_events(std::string_view subscription,
                                                        std::size_t limit);
    bool unsubscribe(std::string_view subscription);
    [[nodiscard]] std::vector<std::string_view> subscription_names() const;

    [[nodiscard]] std::vector<std::string> recent_logs(std::size_t count) const;

private:
    struct UndoCall {
        std::string command;
        json::Value undo;
        json::Value redo;
    };

    struct UndoFile {
        std::string path;
        std::optional<std::string> before;
        std::optional<std::string> after;
    };

    struct WorldPlace {
        std::string scene;
        bool unsaved = false;
    };

    struct Snapshot {
        std::string label;
        SavedWorld saved;
        std::optional<world::WorldDelta> delta;
        std::vector<UndoCall> calls;
        bool restores_world = true;
        std::vector<UndoFile> files;
        std::string history_id;
        WorldPlace place{};
        bool opened = false;
        std::int64_t world_from = 0;
    };

    struct OpenedWorld {
        std::string scene;
        bool unsaved = false;
        json::Value base;
    };

    struct StagedFile {
        std::optional<std::string> seen;
        std::optional<std::string> text;
        std::string append;
        bool remove = false;
    };

    struct Subscription {
        std::vector<std::string> kinds;
        std::vector<std::string> ids;
        std::deque<json::Value> events;
        std::uint64_t dropped = 0;
    };

    Reply call_command(std::string_view name, const json::Value& params);
    Reply run(const Command& command, const json::Value& params);
    [[nodiscard]] Reply keeps_tree(const std::vector<world::TreeProblem>& before,
                                   Reply reply) const;
    void on_world_event(const world::Event& event);
    void publish(const world::Event& event);
    void publish_changes(std::string_view command, const SavedWorld& before,
                         const SavedWorld& after, const json::Value* precomputed = nullptr);
    [[nodiscard]] bool wants(std::string_view kind) const;
    void deliver(std::string_view kind, const std::vector<std::string>& ids, json::Value event);
    void remember(std::deque<Snapshot>& stack, Snapshot snapshot) const;
    void begin_files();
    Result<void> commit_files();
    void discard_files();
    Result<StagedFile*> staged(std::string_view path);
    [[nodiscard]] Result<std::optional<std::string>> read_disk(std::string_view path) const;
    Reply replay(const Snapshot& step, bool undo);
    [[nodiscard]] json::Value scene_file_base(const std::string& scene) const;
    void restore_delta(const world::WorldDelta& delta, bool reverse);
    void enter_scene(const WorldPlace& place, const json::Value& leaving, std::int64_t world_from,
                     const json::Value& leaving_file);

    void poll_project();
    void publish_open_scene() const;

    const Registry* commands_;
    SessionOptions options_;
    std::optional<platform::FileStamp> project_stamp_;
    asset::Assets assets_;
    world::World world_;
    std::string scene_path_;
    std::deque<Snapshot> undo_;
    std::deque<Snapshot> redo_;
    std::deque<Snapshot> undo_aside_;
    std::deque<Snapshot> redo_aside_;
    std::map<std::string, SavedWorld, std::less<>> snapshots_;
    int depth_ = 0;
    std::uint64_t revision_ = 0;
    std::uint64_t recorded_steps_ = 0;
    std::uint64_t history_changes_ = 0;
    bool history_returned_ = false;
    bool edited_ = false;
    bool unchanged_ = false;
    bool replaced_ = false;
    bool dry_running_ = false;
    bool playing_ = false;
    bool unsaved_ = false;
    std::int64_t unsaved_world_from_ = 0;
    bool unsaved_aside_ = false;
    std::optional<json::Value> saved_in_call_;
    std::optional<OpenedWorld> opened_;
    std::map<std::string, Subscription, std::less<>> subscriptions_;
    std::uint64_t next_subscription_ = 1;
    std::uint64_t next_event_ = 1;
    std::vector<world::Event> pending_events_;
    bool buffering_events_ = false;
    bool muted_events_ = false;
    std::map<std::string, StagedFile, std::less<>> staged_;
    bool staging_ = false;
    std::vector<UndoCall> undo_calls_;
    std::vector<UndoFile> undo_files_;
    std::vector<UndoFile> written_files_;
    mutable std::vector<UndoFile> loose_writes_;
    bool committing_ = false;
    void record_loose_writes(std::string_view command, const json::Value& args, bool draft);
    void scan_outside_edits(bool force_shared_sync = false, bool skip_shared_sync = false);
    void apply_shared_report(const history::ApplyReport& report);
    bool replaying_ = false;
    bool watching_ = false;
    bool journaling_ = false;
    std::string client_;
    json::Value journal_changes_;
    std::string own_client_;
    // NOLINTNEXTLINE(readability-redundant-member-init): an object, not null
    json::Value history_extra_ = json::Object{};
    std::optional<HistoryResolution> history_resolution_;
    mutable std::vector<std::string> journal_files_;
    CallListener call_listener_;
    Forward forward_;
    mutable std::mutex logs_mutex_;
    std::deque<std::string> logs_;
    Steering steering_;
};

}
