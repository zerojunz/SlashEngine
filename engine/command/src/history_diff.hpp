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

namespace slash::command {

struct IdResolution {
    bool ok = false;
    bool ambiguous = false;
    Reply failure;
    const history::Change* change = nullptr;
    std::vector<const history::Entry*> entries;
};

[[nodiscard]] IdResolution resolve_id(const std::vector<history::Change>& changes,
                                      const history::ShortIds& ids, std::string_view raw,
                                      bool one_entry = false);

[[nodiscard]] json::Value cut_inline(json::Value value);

[[nodiscard]] Result<json::Value> resolve_object_refs(const history::Store& store,
                                                      const json::Value& value);

struct SnapshotResolution {
    bool ok = false;
    Reply failure;
    history::SnapshotInfo info;
    std::string suggestion;
};

[[nodiscard]] SnapshotResolution
resolve_snapshot(const std::vector<history::SnapshotInfo>& snapshots, const history::ShortIds& ids,
                 std::string_view name, std::string_view path = "/snapshot");

struct ChangedFileLines {
    std::string path;
    std::string lines;
};

[[nodiscard]] json::Value files_diff_json(const std::vector<std::string>& added,
                                          const std::vector<std::string>& removed,
                                          const std::vector<ChangedFileLines>& changed);

struct SnapshotSide {
    bool dropped = false;
    std::map<std::string, std::string, std::less<>> files;
    std::optional<history::SnapshotWorld> world;
    std::optional<std::string> world_missing;
    std::function<Result<std::optional<std::string>>(const std::string& path)> read;
};

[[nodiscard]] Result<SnapshotSide> snapshot_side(const history::Store& store,
                                                 const json::Value& manifest);

[[nodiscard]] Result<json::Value> diff_sides(const SnapshotSide& from, const SnapshotSide& to,
                                             const world::ComponentRegistry& components);

[[nodiscard]] Result<json::Value> sum_entries(const history::Store& store,
                                              const std::vector<const history::Entry*>& ordered,
                                              std::size_t from, std::size_t to, bool values);

inline constexpr std::size_t kDiffListLimit = 100;

}
