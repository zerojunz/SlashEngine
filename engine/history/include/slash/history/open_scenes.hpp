#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Which scenes the project's live history sessions have open.
namespace slash::history {

struct OpenScene {
    std::string session; // the writer's session ID
    std::string scene;   // project path, "" for an unsaved world
    std::string client;
    std::int64_t pid = 0;
};

// The scenes the project's live sessions have open, from
// <project>/.slash/history-state/open/*.json; files whose process is gone
// (platform::process_running) or that don't parse are skipped. Sorted by session and never fails: a
// missing folder is an empty list.
[[nodiscard]] std::vector<OpenScene> open_scenes(std::string_view project_root);

} // namespace slash::history
