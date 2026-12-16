#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/store.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

// Project history's revert planner: reverses recorded entries on the project as it is now, or
// says which edits conflict and which later entries touched them.
namespace slash::history {

// Every entry of `changes` in the order they happened: a merge of each writer's entries taken in
// "n" order, picking next the head with the smallest "time", then writer key.
[[nodiscard]] std::vector<const Entry*> ordered_entries(const std::vector<Change>& changes);

// `value` with every {"$object": hash} replaced by the stored JSON it names, whole.
[[nodiscard]] Result<json::Value> load_objects(const Store& store, const json::Value& value);

// What the project holds now, for a revert to read.
struct RevertSource {
    // The scene ("" for the session's unsaved world) in scene-file form ({"entities": ...});
    // an error says why it can't be read, which becomes a "scene" conflict.
    std::function<Result<json::Value>(const std::string& scene)> scene;
    // A project file's bytes now; nullopt when there is no file.
    std::function<Result<std::optional<std::string>>(const std::string& path)> file;
    // The scene file this session has open ("" for none).
    std::string open_scene;
};

// A later entry that touched what a conflict is about.
struct LaterEntry {
    // The 64-hex ID of the later entry.
    std::string id;
    // The client that recorded it.
    std::string client;
    // Its change's label.
    std::string label;
};

// One edit a revert can't make, and the later entries that touched the same thing.
struct RevertConflict {
    // "field", "added", "removed", "file", "missing", or "scene": a scene that can't be read, an
    // outside edit of a scene file whose world the same revert changes, or a scene a reloading
    // restore's revert would replace that later entries not in the revert changed.
    std::string kind;
    std::string entry;     // the 64-hex ID of the entry whose edit can't be reverted
    std::string scene;     // the scene file the edit belongs to ("" for an unsaved world)
    std::string id;        // the entity ID
    std::string component; // the component, or "$entity" for an entity's own keys
    std::string pointer;   // the JSON Pointer within the component ("" for the whole component)
    std::string path;      // file edits: the project path
    std::optional<json::Value> expected, now; // field values; nullopt: absent
    std::string at;                           // a file merge conflict's place (MergeConflict::at)
    std::vector<LaterEntry> later;            // newest first
};

// What plan_revert() would do: entries reverted, new scene forms, file edits and conflicts.
struct RevertPlan {
    std::vector<std::string> entries;                       // 64-hex IDs reverted, newest first
    std::map<std::string, json::Value, std::less<>> scenes; // changed scenes' new scene-file form
    // before: the bytes now; after: the reverted bytes (nullopt removes), one per path.
    std::vector<FileEdit> files;
    // Every scene ("", the unsaved world, included) the final targets' world edits name, and
    // every .scene.json file their file edits revert, conflicted ones included, sorted and unique.
    std::vector<std::string> scenes_touched;
    // The open scene when a restore that only put back its file is reverted along with edits of
    // its world: the file is written as it was and the world loaded from it, so the plan holds no
    // world edits of it.
    std::vector<std::string> reloaded;
    std::vector<RevertConflict> conflicts;
};

// Plans reverting `targets` (64-hex entry IDs) newest first onto what `now` holds. With
// include_later, the later entries that block a conflict are added to the targets until none
// is left (at most kMaxRevertEntries entries, else an error).
[[nodiscard]] Result<RevertPlan> plan_revert(const Store& store, const std::vector<Change>& changes,
                                             const std::vector<std::string>& targets,
                                             bool include_later, const RevertSource& now);

// The most entries one revert may include, counting blockers added by include_later.
inline constexpr std::size_t kMaxRevertEntries = 1000;

} // namespace slash::history
