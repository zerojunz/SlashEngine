#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/index.hpp"
#include "slash/history/settings.hpp"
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

// Project history's recorder: turns changes into one JSON line per recorded command, grouped
// into changes by client and idle time.
namespace slash::history {

inline constexpr std::int64_t kChangeIdleMs = 3000;
inline constexpr std::size_t kInlineValueBytes = 4096;
inline constexpr std::int64_t kScanIntervalMs = 1000;

struct SnapshotInput;
struct SnapshotResult;

struct FileEdit {
    std::string path;                  // project-relative
    std::optional<std::string> before; // nullopt: no file
    std::optional<std::string> after;
};

struct EntryInput {
    std::string client;
    std::string command;
    // NOLINTNEXTLINE(readability-redundant-member-init): an object, not null
    json::Value params = json::Object{}; // already shortened by the caller
    WorldChange world;
    std::vector<FileEdit> files;
    // NOLINTNEXTLINE(readability-redundant-member-init): an object, not null
    json::Value extra = json::Object{}; // merged into the line, e.g. {"reverts": ["<id>"]}
    bool draft = false;
};

struct RecorderOptions {
    std::string project_root;
    Settings settings;
    Writer writer;
    Clock clock; // system clock when empty
};

class Recorder {
public:
    // Removes the open-scene file this recorder wrote, if any.
    ~Recorder();
    [[nodiscard]] static Result<std::unique_ptr<Recorder>> open(RecorderOptions options);
    // Writes one entry line; returns its 64-hex ID, or "" when it writes nothing: while paused,
    // or when every file edit is to an ignored path and the world didn't change.
    [[nodiscard]] Result<std::string> record(const EntryInput& input);
    void close_change() noexcept;
    // Says which scene this writer's session has open: writes open/<session>.json with
    // {"scene", "client", "pid", "unsaved"} under the project's history-state folder, atomically
    // (a temp file then rename), and only when the scene, client or unsaved flag differs from what
    // it last wrote. `unsaved` says the session's world holds edits no file has. Works while
    // paused or with no project root.
    [[nodiscard]] Result<void> set_open_scene(const std::string& scene, const std::string& client,
                                              bool unsaved = false);
    // Appends the same label line for `client`'s latest change in this writer's log, open or
    // closed, and returns its number; fails when the client has recorded nothing in this writer.
    // While paused it writes nothing and returns the number.
    [[nodiscard]] Result<std::int64_t> label_client(const std::string& text,
                                                    std::string_view client);
    // Holds a change open for `client`, as the editor does while a prompt runs: the client's
    // next entry starts a change and its later ones join it, however long the quiet between them
    // and whatever other clients record in between (each in a change of its own), until
    // release(). close_change() doesn't end a held change.
    void hold(std::string client);
    // Ends the hold; the held change stays open only if it was the last one written.
    void release() noexcept;
    // Holds lock until the recorder is destroyed, such as the lock that keeps a writer's log to
    // one process.
    void keep_lock(platform::FileLock lock);
    // While paused (the editor playing its game), record, label and dropped write nothing.
    void pause() noexcept;
    void resume() noexcept;
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    // Appends {"dropped": {"scene", "world": {"$object": hash}}, "time", "client"}.
    [[nodiscard]] Result<void> dropped(const std::string& scene, const json::Value& world,
                                       const std::string& client);
    // Looks for tracked files changed outside the engine (an editor, git, another tool) and
    // records ONE entry under the client "outside", command "outside", holding each file whose
    // bytes differ from the machine's index; returns their paths. Runs under the machine's index
    // lock (<project>/.slash/history-state/index.lock), so sessions scanning at once record an
    // edit once. Writes nothing while paused.
    [[nodiscard]] Result<std::vector<std::string>> scan_outside();
    // scan_outside() if at least kScanIntervalMs passed since the last scan (opening a history
    // that had to index every file counts as one), else nothing.
    [[nodiscard]] Result<std::vector<std::string>> maybe_scan();
    // The hash of every tracked file now, reusing the index's where the file's stamp matches;
    // with `store`, the bytes of the others are written as objects (counted in *stored when
    // given). Waits for the index lock. A missing index is made again from the files and saved,
    // as every read of it does. A tracked file that can't be read fails the call, naming it.
    [[nodiscard]] Result<std::map<std::string, std::string, std::less<>>>
    tracked_hashes(bool store, std::size_t* stored = nullptr);
    // Records outside edits (waiting for the index lock, which it keeps until the manifest is
    // written), then every tracked file, the world and the frame as a snapshot, closes the open
    // change and returns the snapshot. The manifest is
    // the start snapshot's with the world and frame filled in and an ID that is the SHA-256 of
    // its compact JSON without "id". Fails while paused.
    [[nodiscard]] Result<SnapshotResult> snapshot(const SnapshotInput& input);
    // Whether the history leaves a project path (a file or folder) out: it is under one of the
    // settings' `ignore` folders or the store's own folder.
    [[nodiscard]] bool ignored(std::string_view path) const;
    [[nodiscard]] Store& store() noexcept;
    [[nodiscard]] const Writer& writer() const noexcept;
    [[nodiscard]] const RecorderOptions& options() const noexcept;
    [[nodiscard]] std::optional<std::int64_t> open_change() const noexcept;
    // The `n` of the last line this writer wrote or read back; the next line gets this plus one.
    [[nodiscard]] std::int64_t last_number() const noexcept { return next_n_; }

private:
    explicit Recorder(RecorderOptions options, Store store)
        : options_(std::move(options)), store_(std::move(store)) {}

    [[nodiscard]] std::int64_t now() const;
    // record() without the index: writes the entry line. `after_hashes`, when given, receives the
    // hash of each file edit's after.
    [[nodiscard]] Result<std::string>
    record_entry(const EntryInput& input, std::map<std::string, std::string>* after_hashes);
    [[nodiscard]] std::string state_dir() const;
    [[nodiscard]] std::string open_scene_path() const;
    [[nodiscard]] std::string project_path(std::string_view path) const;
    [[nodiscard]] Result<std::vector<std::string>> tracked_files() const;
    // Stores every tracked file once and makes `index` hold them, returning each one's hash.
    // `start_snapshot` says so in the log first when there are over kAnnouncedFiles files.
    [[nodiscard]] Result<std::map<std::string, std::string>> index_all(FileIndex& index,
                                                                       bool start_snapshot = false);
    static constexpr std::size_t kAnnouncedFiles = 1000;
    // The index on disk; one that can't be read is made again from the files, recording nothing.
    [[nodiscard]] Result<FileIndex> load_index();
    void update_index(const std::vector<FileEdit>& edits,
                      const std::map<std::string, std::string>& after_hashes);
    // scan_outside()'s work with the index lock held by the caller, who loaded `index` inside
    // it; `index` is updated in place (and saved when it changed). `new_objects`, when given,
    // counts the distinct objects the recorded edits newly stored.
    [[nodiscard]] Result<std::vector<std::string>> scan_locked(FileIndex& index,
                                                               std::size_t* new_objects);
    // tracked_hashes() over an index the caller loaded under the lock.
    [[nodiscard]] Result<std::map<std::string, std::string, std::less<>>>
    hashes_from(const FileIndex& index, bool store, std::size_t* stored);
    [[nodiscard]] Result<json::Value> take_seen();
    // Replaces each value in a world change's JSON (WorldChange::to_json) whose compact JSON is
    // over kInlineValueBytes with {"$object": hash}, storing it.
    [[nodiscard]] Result<void> inline_world(json::Value& root);

    RecorderOptions options_;
    Store store_;
    std::int64_t next_n_ = 0;
    std::int64_t last_change_ = 0;
    std::optional<std::int64_t> open_change_;
    std::string open_client_;
    // Each client's latest change number in this writer, kept as entries are written.
    std::map<std::string, std::int64_t, std::less<>> client_latest_;
    std::int64_t last_entry_ms_ = 0;
    bool paused_ = false;
    std::optional<std::int64_t> last_scan_ms_;
    struct SeenCache {
        std::optional<platform::FileStamp> stamp;
        std::optional<std::int64_t> n;
    };
    std::map<std::string, SeenCache, std::less<>> seen_cache_;
    // The last "seen" worked out, and when: it is worked out again at most every kSeenRefreshMs.
    static constexpr std::int64_t kSeenRefreshMs = 1000;
    json::Value seen_;
    bool seen_checked_ = false;
    std::int64_t seen_checked_ms_ = 0;
    // Each other writer's last "n" as this writer's entries last wrote it in their "seen".
    std::map<std::string, std::int64_t, std::less<>> seen_written_;
    std::vector<platform::FileLock> kept_locks_;
    // The client hold() named and, once it has recorded, its held change.
    std::optional<std::string> held_client_;
    std::optional<std::int64_t> held_change_;
    // The scene and client set_open_scene last wrote, or none yet.
    std::optional<std::string> last_open_scene_;
    std::optional<std::string> last_open_client_;
    bool last_open_unsaved_ = false;
};

} // namespace slash::history
