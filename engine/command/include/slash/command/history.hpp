#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {
class Recorder;
}

namespace slash::command {

void register_history_commands(Registry& registry);

inline constexpr std::size_t kMaxSnapshotLabel = 200;
[[nodiscard]] std::size_t label_length(std::string_view label);
[[nodiscard]] std::string fit_snapshot_label(std::string_view label);

[[nodiscard]] Result<json::Value> snapshot_files(history::Recorder& recorder, std::string label);

[[nodiscard]] Reply restore_project(Session& session, std::string_view snapshot,
                                    const std::vector<std::string>& paths, bool dry_run);

[[nodiscard]] Reply resolve_project_file(const std::string& project_root, std::string_view rel_path,
                                         bool dry_run);

[[nodiscard]] Reply compact_project_history(const std::string& project_root,
                                            std::int64_t before_epoch_ms, bool dry_run);

}
