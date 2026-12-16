#pragma once

#include "slash/command/command.hpp"
#include "slash/command/schema.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/log.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"
#include "slash/world/component_registry.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Project history's diff helpers: resolving snapshot and entry names, reading a snapshot side and
// comparing two sides.
namespace slash::command {

// The 64-hex IDs of every entry in `changes`, in log order.
[[nodiscard]] std::vector<std::string> all_entry_ids(const std::vector<history::Change>& changes);

// Resolving an entry or change ID: what it named, or why not (`ambiguous` is true when a hex
// prefix matched several entries or changes).
struct IdResolution {
    bool ok = false;
    bool ambiguous = false;
    Reply failure;
    const history::Change* change = nullptr;
    std::vector<const history::Entry*> entries;
};

// Resolves a change's or entry's ID or unique prefix of 4 or more hex digits; one_entry takes a
// change's first entry ID as one entry alone.
[[nodiscard]] IdResolution resolve_id(const std::vector<history::Change>& changes,
                                      const history::ShortIds& ids, std::string_view raw,
                                      bool one_entry = false);

// `value` with every {"$object": hash} replaced by its stored JSON, cut to 4,096 bytes.
[[nodiscard]] Result<json::Value> resolve_object_refs(const history::Store& store,
                                                      const json::Value& value);

// A snapshot name resolved to a snapshot or dropped world, or why not (with the closest label
// when nothing matched).
struct SnapshotResolution {
    bool ok = false;
    Reply failure;
    history::SnapshotInfo info;
    std::string suggestion;
};

// Resolves a snapshot name (full ID, unique hex prefix of 4+, "start" or exact label, newest
// first). Failures point at `path`.
[[nodiscard]] SnapshotResolution
resolve_snapshot(const std::vector<history::SnapshotInfo>& snapshots, const history::ShortIds& ids,
                 std::string_view name, std::string_view path = "/snapshot");

// A changed file's line summary for a diff's "changed" list: "+a -b", or "binary", "too_large"
// or "missing".
struct ChangedFileLines {
    std::string path;
    std::string lines;
};

// The "files" section of a diff: added, removed and changed lists capped at kDiffListLimit, with
// totals in "counts". For changed paths past the limit only the count is given.
[[nodiscard]] json::Value files_diff_json(const std::vector<std::string>& added,
                                          const std::vector<std::string>& removed,
                                          const std::vector<ChangedFileLines>& changed);

// One side of a snapshot comparison: a snapshot's or the project's now.
struct SnapshotSide {
    bool dropped = false; // a dropped world holds no files, so no file comparison is made
    std::map<std::string, std::string, std::less<>> files; // path -> hash
    std::optional<history::SnapshotWorld> world;
    std::optional<std::string> world_missing; // the world object's hash when it is gone
    std::function<Result<std::optional<std::string>>(const std::string& path)>
        read; // bytes by path
};

// Reads a snapshot manifest (as load_snapshot returns it) into its files, world and read callback.
[[nodiscard]] Result<SnapshotSide> snapshot_side(const history::Store& store,
                                                 const json::Value& manifest);

// What differs between two sides: {"files": null when either is a dropped world, else {"added":
// [paths], "removed": [paths], "changed": [{"path", "lines": ...}], "counts": {"added", "removed",
// "changed"}}}; "world": {"from": {"scene", "unsaved", "missing"?} | null, "to": ... | null,
// "entities"?: {"added": [ids], "removed": [ids], "changed": {id: {Component: [pointers]}},
// "counts": {"added", "removed", "changed"}}}; every list and map at most kDiffListLimit.
[[nodiscard]] Result<json::Value> diff_sides(const SnapshotSide& from, const SnapshotSide& to,
                                             const world::ComponentRegistry& components);

// What changed across a run of entries: each entry after `from` through `to` (positions in
// `ordered`, from exclusive, to inclusive), summed per scene and per file. `values` gives each
// pointer's [before, after] with $object values resolved and cut as history.show does.
// Returns {"entries": n, "files": ..., "scenes": {scene: {"added": [ids], "removed": [ids],
// "changed": {id: {Component: [pointers]}} or {id: {Component: {pointer: [before, after]}}},
// "counts": {"added", "removed", "changed"}}}, "scene_count": n}; every list and map at most
// kDiffListLimit, with totals in counts and scene_count.
[[nodiscard]] Result<json::Value> sum_entries(const history::Store& store,
                                              const std::vector<const history::Entry*>& ordered,
                                              std::size_t from, std::size_t to, bool values);

// The most paths, ids or pointers a list in a diff holds; "counts" or the totals give the rest.
inline constexpr std::size_t kDiffListLimit = 100;

} // namespace slash::command
