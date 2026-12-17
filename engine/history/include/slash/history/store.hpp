#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Project history's store: file contents kept once by SHA-256, one append-only JSON-lines log
// per writer (machine/session), and snapshot manifests.
namespace slash::history {

using Clock = std::function<std::int64_t()>; // milliseconds since 1970

struct Writer {
    std::string machine;
    std::string session;
    [[nodiscard]] std::string key() const; // "machine/session"
    bool operator==(const Writer&) const = default;
};

struct ChangeLog; // log.hpp

// A Store keeps where it got to in each log, which snapshots it counted and its folders' sizes, and
// reads on from there: one stat per log tells whether it grew, so a call with nothing new written
// reads no log bytes, parses no JSON and lists no folder whose time hasn't moved. It answers what a
// read of the files would, whoever else (another Store, another process) wrote them, within the
// limits docs/reference/history.md lists. Used from one thread at a time.
class Store {
public:
    // What the store has read since it was opened, for tests: by logs() and whole_logs(), JSON
    // lines parsed and log bytes read; files stat'd (logs and snapshot manifests), folders whose
    // time was read and folders listed, by writers(), logs(), snapshot_count() and bytes(); and
    // manifests parsed by snapshot_count(). read_log() and snapshots() read their files whole,
    // uncounted.
    struct Stats {
        std::uint64_t lines_parsed = 0;
        std::uint64_t bytes_read = 0;
        std::uint64_t files_stated = 0;
        std::uint64_t folders_stated = 0;
        std::uint64_t folders_listed = 0;
        std::uint64_t manifests_parsed = 0;
    };
    // One writer's whole lines read in one call: those of its log from line `start` on. `epoch` is
    // the same for as long as lines were only added to the log; a log read whole starts a new one,
    // at line 0.
    struct LoggedWriter {
        Writer writer;
        std::uint64_t epoch = 0;
        std::size_t start = 0;
        std::vector<json::Value> lines;
    };
    // Every writer with a log, sorted by writer key. `version` is the same number for as long as no
    // log changed (a line was added, a log was rewritten, a writer came or went).
    struct Logs {
        std::uint64_t version = 0;
        std::vector<LoggedWriter> writers;
    };

    Store(Store&& other) noexcept;
    Store& operator=(Store&& other) noexcept;
    // A copy starts with nothing cached.
    Store(const Store& other);
    Store& operator=(const Store& other);
    ~Store();

    // Opens or creates the store folder; writes format.json {"format": 1}; refuses other formats.
    [[nodiscard]] static Result<Store> open(std::string dir);
    // Stores bytes as objects/<2>/<62>, compressed when that saves a tenth (judged by the first
    // 64 KiB for larger objects); returns the 64-hex SHA-256. A no-op when present.
    [[nodiscard]] Result<std::string> put(std::string_view bytes);
    [[nodiscard]] Result<std::string> get(std::string_view hash) const;
    [[nodiscard]] bool has(std::string_view hash) const;
    // Appends one '\n'-terminated line of compact JSON to logs/<machine>/<session>.jsonl, first
    // ending a last line that has no '\n'.
    [[nodiscard]] Result<void> append(const Writer& writer, const json::Value& line);
    // Every whole line, read from the file each time; a last line without '\n' or that isn't JSON
    // is skipped.
    [[nodiscard]] Result<std::vector<json::Value>> read_log(const Writer& writer) const;
    // The "n" of the writer's last whole line that has one (labels and dropped records have
    // none), read from the end of its log; nullopt when there is none.
    [[nodiscard]] Result<std::optional<std::int64_t>> last_n(const Writer& writer) const;
    // Sorted by key. A folder of logs is listed again only when its time moved (see
    // set_cache_margin and set_cache_lifetime).
    [[nodiscard]] Result<std::vector<Writer>> writers() const;
    // Every writer's whole lines added since the last logs() or whole_logs(), each handed out once:
    // a log unchanged since costs one stat and gives none, one that only grew reads and parses just
    // its new lines, and one that is new, shrank or was rewritten is read whole, in a new epoch.
    [[nodiscard]] Result<Logs> logs() const;
    // Every writer's whole lines, each log read whole again in a new epoch: for a caller that
    // missed lines logs() handed out.
    [[nodiscard]] Result<Logs> whole_logs() const;
    // What read_change_log made of the logs up to `logs().version`, kept so a later call with
    // nothing new reuses it. take_changes hands the kept changes to a caller that goes on from them
    // (the store keeps none until keep_changes); null when there are none.
    [[nodiscard]] std::shared_ptr<const ChangeLog> cached_changes(std::uint64_t version) const;
    [[nodiscard]] std::shared_ptr<ChangeLog> take_changes() const;
    void keep_changes(std::uint64_t version, std::shared_ptr<ChangeLog> changes) const;
    [[nodiscard]] Result<void> put_snapshot(std::string_view id, const json::Value& manifest);
    // Every manifest, read from the files each time, sorted by "time".
    [[nodiscard]] Result<std::vector<json::Value>> snapshots() const;
    // snapshots().size(), keeping each manifest's stamp and whether it is one, not the manifest:
    // snapshots/ is listed again only when its time moved (see set_cache_margin and
    // set_cache_lifetime), and a manifest is read again only when its file changed.
    [[nodiscard]] Result<std::size_t> snapshot_count() const;
    // Whether snapshots/<id>.json exists, without reading it.
    [[nodiscard]] bool has_snapshot(std::string_view id) const;
    // The store's size: every file under its folder but those named from '.'. Folders are listed
    // again only when their modification time moved, or is too recent to tell (see
    // set_cache_margin and set_cache_lifetime). Logs grow without moving their folder's time, so
    // their sizes are those the last logs() or whole_logs() stat'd, when no bytes() or append came
    // after it, else stat'd.
    [[nodiscard]] std::uint64_t bytes() const;
    [[nodiscard]] const std::string& dir() const noexcept;
    [[nodiscard]] Stats stats() const;
    // A folder is listed again when its modification time is within this long (2000 ms at first,
    // past FAT's two-second clock) of the time it was last listed, since a change in the same tick
    // of the file system's clock wouldn't move it. Tests set 0 to see unchanged folders skipped;
    // less than 0 counts as 0.
    void set_cache_margin(std::int64_t milliseconds);
    // A folder is listed again, though its time hasn't moved, once its last listing is this old
    // (30,000 ms at first): a file system that doesn't move a folder's time when a file is added,
    // or a tool that sets it back, hides the file no longer. Less than 0 counts as 0.
    void set_cache_lifetime(std::int64_t milliseconds);

private:
    struct Cache;

    explicit Store(std::string dir);
    // The caches, made again for a store that was moved from.
    Cache& cache() const;

    std::string dir_;
    // Writers whose log this store last appended to whole, so it ends with a newline.
    std::set<std::string> clean_logs_;
    mutable std::unique_ptr<Cache> cache_; // read-through caches
};

// <folder>/machine.json's "machine" (16 hex digits), made on first use under
// <folder>/machine.lock. `folder` is platform::slash_home() (~/.slash), or the project's
// .slash/history-state where that can't be written. An existing ID is read without the lock.
[[nodiscard]] Result<std::string> machine_id(std::string_view folder);

} // namespace slash::history
