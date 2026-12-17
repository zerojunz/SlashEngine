#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/store.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Project history's snapshots: the whole project (tracked files, the open world and a frame) kept
// in the store under a label, listed, found by name and planned back as file edits.
namespace slash::history {

// Snapshots list their files inline up to this many paths; past it the map is an object.
inline constexpr std::size_t kInlineSnapshotFiles = 256;

// A world kept in a snapshot: its scene path ("" unsaved) and the scene-file form
// (world::save_scene's output).
struct SnapshotWorld {
    std::string scene;
    bool unsaved = false;
    json::Value content;
};

// A frame kept in a snapshot: PNG bytes and their size.
struct SnapshotFrame {
    std::string png;
    int width = 0;
    int height = 0;
};

// What a snapshot records besides the tracked files.
struct SnapshotInput {
    std::string label;
    std::string client;
    std::optional<SnapshotWorld> world;
    std::optional<SnapshotFrame> frame;
    // NOLINTNEXTLINE(readability-redundant-member-init): an object, not null
    json::Value extra = json::Object{}; // keys added to the manifest, such as "checkpoint"
};

// A recorded snapshot: its 64-hex ID, its manifest, how many files it lists and how many objects
// it newly stored (files, world and frame).
struct SnapshotResult {
    std::string id;
    json::Value manifest;
    std::size_t files = 0;
    std::size_t stored = 0;
};

// A snapshot or dropped world as listings show it.
struct SnapshotInfo {
    std::string id; // 64 hex, "start", or a dropped world's object hash
    std::string label;
    std::string time;
    std::string writer;
    std::string client;
    bool dropped = false;
    std::optional<std::string> scene; // nullopt: no world
    bool unsaved = false;
    bool frame = false;
    std::size_t files = 0;
    json::Value checkpoint; // null unless it is a checkpoint
};

// Snapshots and dropped worlds (from every log's "dropped" lines), newest first; ties by ID.
// With `dropped_worlds` false the logs are not read and only the snapshots' manifests are listed,
// which is all checkpoints need.
[[nodiscard]] Result<std::vector<SnapshotInfo>> list_snapshots(const Store& store,
                                                               bool dropped_worlds = true);

// How a name given for a snapshot resolved.
struct SnapshotMatch {
    const SnapshotInfo* found = nullptr;
    std::vector<const SnapshotInfo*> candidates; // an ambiguous prefix's matches (up to 5)
    std::string suggestion;                      // the closest label when nothing matched
};

// Resolves a full ID, a unique hex prefix of 4+ (either case), "start", or an exact label
// (newest wins), in that order.
[[nodiscard]] SnapshotMatch find_snapshot(const std::vector<SnapshotInfo>& snapshots,
                                          std::string_view name);

// A snapshot's manifest with "files" read back from its object when stored as one. A dropped
// world's manifest is made from its line: {"id", "label", "time", "client", "files": {},
// "count": 0, "world": {"scene", "unsaved": true, "object"}, "frame": null, "dropped": true}.
[[nodiscard]] Result<json::Value> load_snapshot(const Store& store, const SnapshotInfo& info);

// Why a restore path is refused ("" when it is fine): empty, absolute, a ".." segment, under
// .slash/ (any case), a name ending in "." or a space (which Windows drops), or not a project
// path (empty or "." segments, "\\", ":"). One trailing "/" is allowed.
[[nodiscard]] std::string restore_path_problem(std::string_view path);

// Files that differ between a snapshot and now, as edits putting the snapshot's back: before is
// the bytes now (nullopt: absent), after the snapshot's (nullopt: remove).
struct RestorePlan {
    std::vector<FileEdit> files;
};

// Plans putting a snapshot's files back. `now_hashes` is every tracked file's hash now and
// `read_now` reads one file's bytes now (nullopt: absent). `paths` (already checked with
// restore_path_problem) limits it to those files and folders; empty means all. Paths `ignored`
// says the history leaves out (Recorder::ignored: its ignore folders and the store's own) are
// left out of the plan whatever the snapshot lists. The edits are sorted by path. A missing
// object fails, naming the path.
[[nodiscard]] Result<RestorePlan> plan_restore(
    const Store& store, const json::Value& manifest,
    const std::map<std::string, std::string, std::less<>>& now_hashes,
    const std::vector<std::string>& paths,
    const std::function<Result<std::optional<std::string>>(const std::string& path)>& read_now,
    const std::function<bool(std::string_view path)>& ignored = {});

} // namespace slash::history
