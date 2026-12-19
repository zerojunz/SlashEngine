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

namespace slash::history {

inline constexpr std::size_t kInlineSnapshotFiles = 256;

struct SnapshotWorld {
    std::string scene;
    bool unsaved = false;
    json::Value content;
};

struct SnapshotFrame {
    std::string png;
    int width = 0;
    int height = 0;
};

struct SnapshotInput {
    std::string label;
    std::string client;
    std::optional<SnapshotWorld> world;
    std::optional<SnapshotFrame> frame;
    // NOLINTNEXTLINE(readability-redundant-member-init): an object, not null
    json::Value extra = json::Object{};
};

struct SnapshotResult {
    std::string id;
    json::Value manifest;
    std::size_t files = 0;
    std::size_t stored = 0;
};

struct SnapshotInfo {
    std::string id;
    std::string label;
    std::string time;
    std::string writer;
    std::string client;
    bool dropped = false;
    std::optional<std::string> scene;
    bool unsaved = false;
    bool frame = false;
    std::size_t files = 0;
    json::Value checkpoint;
};

[[nodiscard]] Result<std::vector<SnapshotInfo>> list_snapshots(const Store& store,
                                                               bool dropped_worlds = true);

struct SnapshotMatch {
    const SnapshotInfo* found = nullptr;
    std::vector<const SnapshotInfo*> candidates;
    std::string suggestion;
};

[[nodiscard]] SnapshotMatch find_snapshot(const std::vector<SnapshotInfo>& snapshots,
                                          std::string_view name);

[[nodiscard]] Result<json::Value> load_snapshot(const Store& store, const SnapshotInfo& info);

[[nodiscard]] std::string restore_path_problem(std::string_view path);

struct RestorePlan {
    std::vector<FileEdit> files;
};

[[nodiscard]] Result<RestorePlan> plan_restore(
    const Store& store, const json::Value& manifest,
    const std::map<std::string, std::string, std::less<>>& now_hashes,
    const std::vector<std::string>& paths,
    const std::function<Result<std::optional<std::string>>(const std::string& path)>& read_now,
    const std::function<bool(std::string_view path)>& ignored = {});

}
