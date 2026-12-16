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

struct IdResolution {
    bool ok = false;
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

// A snapshot name resolved to a snapshot or dropped world, or why not.
struct SnapshotResolution {
    bool ok = false;
    Reply failure;
    history::SnapshotInfo info;
};

// Resolves a snapshot name (full ID, unique hex prefix of 4+, "start" or exact label, newest
// first). Failures point at `path`.
[[nodiscard]] SnapshotResolution
resolve_snapshot(const std::vector<history::SnapshotInfo>& snapshots, const history::ShortIds& ids,
                 std::string_view name, std::string_view path = "/snapshot");

// A changed text file's line counts for a diff's "changed" list.
struct ChangedFileLines {
    std::string path;
    std::size_t added = 0;
    std::size_t removed = 0;
};

// The "files" section of a diff: added, removed and changed lists capped at kDiffListLimit, with
// totals in "counts".
[[nodiscard]] json::Value files_diff_json(const std::vector<std::string>& added,
                                          const std::vector<std::string>& removed,
                                          const std::vector<ChangedFileLines>& changed);

// One side of a snapshot comparison: a snapshot's or the project's now.
struct SnapshotSide {
    std::map<std::string, std::string, std::less<>> files; // path -> hash
    std::optional<history::SnapshotWorld> world;
    std::function<Result<std::optional<std::string>>(const std::string& path)>
        read; // bytes by path
};

// Reads a snapshot manifest (as load_snapshot returns it) into its files, world and read callback.
[[nodiscard]] Result<SnapshotSide> snapshot_side(const history::Store& store,
                                                 const json::Value& manifest);

// {"files": {"added": [paths], "removed": [paths], "changed": [{"path", "lines": "+a -b"}],
//   "counts": {"added", "removed", "changed"}}, "world": {"from": {"scene", "unsaved"} | null,
//   "to": ... | null, "entities"?: world::diff_scenes(...)}}; each list at most kDiffListLimit.
[[nodiscard]] Result<json::Value> diff_sides(const SnapshotSide& from, const SnapshotSide& to,
                                             const world::ComponentRegistry& components);

// The most paths, ids or pointers a list in a diff holds; "counts" or the totals give the rest.
inline constexpr std::size_t kDiffListLimit = 100;

} // namespace slash::command
