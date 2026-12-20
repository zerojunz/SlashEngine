#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/index.hpp"
#include "slash/history/remote.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/shared.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {

inline constexpr std::int64_t kChangeIdleMs = 3000;
inline constexpr std::size_t kInlineValueBytes = 4096;
inline constexpr std::int64_t kScanIntervalMs = 1000;

struct SnapshotInput;
struct SnapshotResult;
struct ChangeLog;

struct SharedStatus {
    std::int64_t teammates_waiting = 0;
    std::int64_t open_conflicts = 0;
};

struct FileEdit {
    std::string path;
    std::optional<std::string> before;
    std::optional<std::string> after;
};

struct EntryInput {
    std::string client;
    std::string command;
    // NOLINTNEXTLINE(readability-redundant-member-init): an object, not null
    json::Value params = json::Object{};
    WorldChange world;
    std::vector<FileEdit> files;
    // NOLINTNEXTLINE(readability-redundant-member-init): an object, not null
    json::Value extra = json::Object{};
    bool draft = false;
    std::vector<std::string> resolves;
    std::map<std::string, std::int64_t> seen_override;
};

struct RecorderOptions {
    std::string project_root;
    Settings settings;
    Writer writer;
    Clock clock;
    std::string machine_name;
    RemoteOptions remote_options;
};

struct RemoteStatus {
    std::string remote;
    std::string error;
    std::string last_sync;
};

class Recorder {
public:
    ~Recorder();
    [[nodiscard]] static Result<std::unique_ptr<Recorder>> open(RecorderOptions options);
    [[nodiscard]] Result<std::string> record(const EntryInput& input);
    void close_change() noexcept;
    [[nodiscard]] Result<void> set_open_scene(const std::string& scene, const std::string& client,
                                              bool unsaved = false);
    [[nodiscard]] Result<std::int64_t> label_client(const std::string& text,
                                                    std::string_view client);
    void hold(std::string client);
    void release() noexcept;
    void keep_lock(platform::FileLock lock);
    void invalidate_seen_cache() noexcept;
    void invalidate_shared_state_cache() noexcept;
    [[nodiscard]] Result<ApplyReport> apply_shared(bool blocking_lock = true);
    [[nodiscard]] Result<ApplyReport>
    maybe_apply_shared(bool blocking_lock = false, bool force = false, bool allow_network = true);
    [[nodiscard]] bool has_remote() const noexcept;
    [[nodiscard]] RemoteStatus remote_status() const;
    void set_allow_network(bool allow) noexcept { options_.remote_options.allow_network = allow; }
    [[nodiscard]] Result<SyncReport> sync_remote(bool push = true, bool pull = true,
                                                 bool allow_network = true,
                                                 int timeout_seconds = 30, int max_retries = -1);
    [[nodiscard]] SharedStatus shared_status(const ChangeLog& change_log) const;
    void pause() noexcept;
    void resume() noexcept;
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    [[nodiscard]] Result<void> dropped(const std::string& scene, const json::Value& world,
                                       const std::string& client);
    [[nodiscard]] Result<std::vector<std::string>> scan_outside();
    [[nodiscard]] Result<std::vector<std::string>> maybe_scan();
    [[nodiscard]] Result<std::map<std::string, std::string, std::less<>>>
    tracked_hashes(bool store, std::size_t* stored = nullptr);
    [[nodiscard]] Result<SnapshotResult> snapshot(const SnapshotInput& input);
    [[nodiscard]] bool ignored(std::string_view path) const;
    [[nodiscard]] Store& store() noexcept;
    [[nodiscard]] const Writer& writer() const noexcept;
    [[nodiscard]] const std::string& machine_name() const noexcept { return machine_name_; }
    [[nodiscard]] const RecorderOptions& options() const noexcept;
    [[nodiscard]] std::optional<std::int64_t> open_change() const noexcept;
    [[nodiscard]] std::int64_t last_number() const noexcept { return next_n_; }

    struct RecordedEntry {
        std::string id;
        std::int64_t n = 0;
        std::string time;
        CausalView view;
    };
    [[nodiscard]] const std::optional<RecordedEntry>& last_recorded() const noexcept {
        return last_recorded_;
    }

private:
    explicit Recorder(RecorderOptions options, Store store)
        : options_(std::move(options)), store_(std::move(store)) {}

    [[nodiscard]] std::int64_t now() const;
    [[nodiscard]] Result<std::string> record_entry(const EntryInput& input,
                                                   std::map<std::string, std::string>* after_hashes,
                                                   bool applied_seen_only = false,
                                                   bool* rolled_over = nullptr);
    [[nodiscard]] std::string state_dir() const;
    [[nodiscard]] std::string open_scene_path() const;
    [[nodiscard]] std::string project_path(std::string_view path) const;
    [[nodiscard]] Result<std::vector<std::string>> tracked_files() const;
    [[nodiscard]] Result<std::map<std::string, std::string>> index_all(FileIndex& index,
                                                                       bool start_snapshot = false);
    static constexpr std::size_t kAnnouncedFiles = 1000;
    [[nodiscard]] Result<FileIndex> load_index();
    void update_index(const std::vector<FileEdit>& edits,
                      const std::map<std::string, std::string>& after_hashes);
    [[nodiscard]] Result<std::vector<std::string>>
    scan_locked(FileIndex& index, std::size_t* new_objects, bool* rolled_over = nullptr);
    [[nodiscard]] Result<std::map<std::string, std::string, std::less<>>>
    hashes_from(const FileIndex& index, bool store, std::size_t* stored);
    [[nodiscard]] Result<json::Value> take_seen(bool applied_only = false);
    [[nodiscard]] Result<void> inline_world(json::Value& root);
    void refresh_shared_state_cache() const;
    [[nodiscard]] bool has_remote_waiting(const ChangeLog& change_log) const;
    [[nodiscard]] bool remote_in_cooldown() const noexcept;
    void note_remote_failure() noexcept;
    void push_remote_background() noexcept;
    void pull_remote_background(bool allow_network = true) noexcept;

    RecorderOptions options_;
    Store store_;
    std::string machine_name_;
    std::string last_remote_error_;
    std::string last_sync_time_;
    std::int64_t last_remote_failure_ms_ = 0;
    std::int64_t next_n_ = 0;
    std::int64_t last_change_ = 0;
    std::optional<std::int64_t> open_change_;
    std::string open_client_;
    std::map<std::string, std::int64_t, std::less<>> client_latest_;
    std::int64_t last_entry_ms_ = 0;
    std::optional<std::int64_t> last_scan_ms_;
    std::optional<std::int64_t> last_shared_sync_ms_;
    mutable std::optional<platform::FileStamp> shared_state_stamp_;
    mutable std::map<std::string, std::int64_t> shared_applied_cache_;
    mutable std::int64_t shared_open_conflicts_cache_ = 0;
    struct SeenCache {
        std::optional<platform::FileStamp> stamp;
        std::optional<std::int64_t> n;
    };
    std::map<std::string, SeenCache, std::less<>> seen_cache_;
    static constexpr std::int64_t kSeenRefreshMs = 1000;
    json::Value seen_;
    std::int64_t seen_checked_ms_ = 0;
    std::map<std::string, std::int64_t, std::less<>> seen_written_;
    std::vector<platform::FileLock> kept_locks_;
    std::optional<std::string> held_client_;
    std::optional<std::int64_t> held_change_;
    std::optional<std::string> last_open_scene_;
    std::optional<std::string> last_open_client_;
    std::optional<RecordedEntry> last_recorded_;
    int remote_failure_streak_ = 0;
    bool paused_ = false;
    mutable bool shared_state_checked_ = false;
    bool seen_checked_ = false;
    bool last_open_unsaved_ = false;
};

}
