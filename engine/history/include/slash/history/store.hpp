#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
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

class Store {
public:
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
    [[nodiscard]] Result<void> put_snapshot(std::string_view id, const json::Value& manifest);
    [[nodiscard]] Result<std::vector<json::Value>> snapshots() const; // sorted by "time"
    // Whether snapshots/<id>.json exists, without reading it.
    [[nodiscard]] bool has_snapshot(std::string_view id) const;
    [[nodiscard]] std::uint64_t bytes() const;
    [[nodiscard]] const std::string& dir() const noexcept;

private:
    explicit Store(std::string dir) : dir_(std::move(dir)) {}

    std::string dir_;
    // Writers whose log this store last appended to whole, so it ends with a newline.
    std::set<std::string> clean_logs_;
};

// <folder>/machine.json's "machine" (16 hex digits), made on first use under
// <folder>/machine.lock. `folder` is platform::slash_home() (~/.slash), or the project's
// .slash/history-state where that can't be written. An existing ID is read without the lock.
[[nodiscard]] Result<std::string> machine_id(std::string_view folder);

} // namespace slash::history
