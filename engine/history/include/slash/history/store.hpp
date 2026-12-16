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

// A Store keeps what it read of the logs, snapshots and folder sizes, and reads on from there:
// one stat per log tells whether it grew, so a call with nothing new written reads no log bytes,
// parses no JSON and lists no object folder whose time hasn't moved. Everything it answers is
// what a read of the files would answer, whoever else (another Store, another process) wrote them.
class Store {
public:
    // What the store has read since it was opened, for tests: JSON lines of logs parsed, log bytes
    // read, folders listed to measure the store's size and snapshot manifests parsed.
    struct Stats {
        std::uint64_t lines_parsed = 0;
        std::uint64_t bytes_read = 0;
        std::uint64_t folders_listed = 0;
        std::uint64_t manifests_parsed = 0;
    };
    // One writer's whole lines, shared with the store's cache (never changed once handed out).
    // `epoch` is the same for as long as lines were only added to the log, so a reader that has
    // seen the first N lines of one epoch needs only the lines after them.
    struct LoggedWriter {
        Writer writer;
        std::shared_ptr<const std::vector<json::Value>> lines;
        std::uint64_t epoch = 0;
    };
    // Every writer's whole lines, sorted by writer key. `version` is the same number for as long
    // as no log changed (a line was added, a log was rewritten, a writer came or went).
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
    // Every whole line; a last line without '\n' or that isn't JSON is skipped.
    [[nodiscard]] Result<std::vector<json::Value>> read_log(const Writer& writer) const;
    // The "n" of the writer's last whole line that has one (labels and dropped records have
    // none), read from the end of its log; nullopt when there is none.
    [[nodiscard]] Result<std::optional<std::int64_t>> last_n(const Writer& writer) const;
    [[nodiscard]] Result<std::vector<Writer>> writers() const; // sorted by key
    // Every writer's whole lines without copying them: a log that is unchanged since the last call
    // costs one stat, one that only grew reads and parses just its new lines, and one that shrank
    // or was rewritten is read whole again.
    [[nodiscard]] Result<Logs> logs() const;
    // What read_change_log made of `logs().version`, kept so a later call with nothing new reuses
    // it. take_changes hands the kept changes to a caller that goes on from them (the store keeps
    // none until keep_changes); null when there are none.
    [[nodiscard]] std::shared_ptr<const ChangeLog> cached_changes(std::uint64_t version) const;
    [[nodiscard]] std::shared_ptr<ChangeLog> take_changes() const;
    void keep_changes(std::uint64_t version, std::shared_ptr<ChangeLog> changes) const;
    [[nodiscard]] Result<void> put_snapshot(std::string_view id, const json::Value& manifest);
    [[nodiscard]] Result<std::vector<json::Value>> snapshots() const; // sorted by "time"
    // snapshots().size() without copying them; a manifest is parsed again only when its file
    // changed.
    [[nodiscard]] Result<std::size_t> snapshot_count() const;
    // Whether snapshots/<id>.json exists, without reading it.
    [[nodiscard]] bool has_snapshot(std::string_view id) const;
    // The store's size: every file under its folder but those named from '.'. Folders are listed
    // again only when their modification time moved, or is too recent to tell (see
    // set_cache_margin); the sizes of logs, which grow without moving their folder's time, are
    // stat'd on every call.
    [[nodiscard]] std::uint64_t bytes() const;
    [[nodiscard]] const std::string& dir() const noexcept;
    [[nodiscard]] Stats stats() const;
    // A folder is listed again when its modification time is within this long (2000 ms at first,
    // past FAT's two-second clock) of the time it was last listed, since a change in the same tick
    // of the file system's clock wouldn't move it. Tests set 0 to see unchanged folders skipped.
    void set_cache_margin(std::int64_t milliseconds);

private:
    struct Cache;

    explicit Store(std::string dir);

    std::string dir_;
    // Writers whose log this store last appended to whole, so it ends with a newline.
    std::set<std::string> clean_logs_;
    std::unique_ptr<Cache> cache_; // read-through caches, behind a mutex of their own
};

// <folder>/machine.json's "machine" (16 hex digits), made on first use under
// <folder>/machine.lock. `folder` is platform::slash_home() (~/.slash), or the project's
// .slash/history-state where that can't be written. An existing ID is read without the lock.
[[nodiscard]] Result<std::string> machine_id(std::string_view folder);

} // namespace slash::history
