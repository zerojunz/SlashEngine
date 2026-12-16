#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Project history's recorder: turns changes into one JSON line per recorded command, grouped
// into changes by client and idle time.
namespace slash::history {

inline constexpr std::int64_t kChangeIdleMs = 3000;
inline constexpr std::size_t kInlineValueBytes = 4096;

struct FileEdit {
    std::string path;                  // project-relative
    std::optional<std::string> before; // nullopt: no file
    std::optional<std::string> after;
};

struct EntryInput {
    std::string client;
    std::string command;
    json::Value params = json::Object{}; // already shortened by the caller
    WorldChange world;
    std::vector<FileEdit> files;
    json::Value extra = json::Object{}; // merged into the line, e.g. {"reverts": "<id>"}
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
    [[nodiscard]] static Result<std::unique_ptr<Recorder>> open(RecorderOptions options);
    // Writes one entry line; returns its 64-hex ID, or "" while paused.
    [[nodiscard]] Result<std::string> record(EntryInput input);
    void close_change() noexcept;
    // Appends {"label": {"change": <n>, "text": text}}; fails when no change is open.
    [[nodiscard]] Result<void> label(std::string text);
    // While paused (the editor playing its game), record, label and dropped write nothing.
    void pause() noexcept;
    void resume() noexcept;
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    // Appends {"dropped": {"scene", "world": {"$object": hash}}, "time", "client"}.
    [[nodiscard]] Result<void> dropped(std::string scene, const json::Value& world,
                                       std::string client);
    [[nodiscard]] Store& store() noexcept;
    [[nodiscard]] const Writer& writer() const noexcept;
    [[nodiscard]] const RecorderOptions& options() const noexcept;
    [[nodiscard]] std::optional<std::int64_t> open_change() const noexcept;

private:
    explicit Recorder(RecorderOptions options, Store store)
        : options_(std::move(options)), store_(std::move(store)) {}

    std::int64_t now() const;
    [[nodiscard]] Result<json::Value> take_seen();
    [[nodiscard]] Result<json::Value> inline_world(const WorldChange& world);

    RecorderOptions options_;
    Store store_;
    std::int64_t next_n_ = 0;
    std::int64_t last_change_ = 0;
    std::optional<std::int64_t> open_change_;
    std::string open_client_;
    std::int64_t last_entry_ms_ = 0;
    bool paused_ = false;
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
};

} // namespace slash::history
