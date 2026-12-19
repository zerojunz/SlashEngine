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

namespace slash::history {

[[nodiscard]] std::vector<const Entry*> ordered_entries(const std::vector<Change>& changes);

[[nodiscard]] Result<json::Value> load_objects(const Store& store, const json::Value& value);

struct RevertSource {
    std::function<Result<json::Value>(const std::string& scene)> scene;
    std::function<Result<std::optional<std::string>>(const std::string& path)> file;
};

struct LaterEntry {
    std::string id;
    std::string client;
    std::string label;
};

struct RevertConflict {
    std::string kind;
    std::string entry;
    std::string scene;
    std::string id;
    std::string component;
    std::string pointer;
    std::string path;
    std::optional<json::Value> expected, now;
    std::string at;
    std::vector<LaterEntry> later;
};

struct RevertPlan {
    std::vector<std::string> entries;
    std::map<std::string, json::Value, std::less<>> scenes;
    std::vector<FileEdit> files;
    std::vector<std::string> scenes_touched;
    std::vector<RevertConflict> conflicts;
};

[[nodiscard]] Result<RevertPlan> plan_revert(const Store& store, const std::vector<Change>& changes,
                                             const std::vector<std::string>& targets,
                                             bool include_later, const RevertSource& now);

inline constexpr std::size_t kMaxRevertEntries = 1000;

}
