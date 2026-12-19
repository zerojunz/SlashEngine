#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {

struct MergeConflict {
    std::string at;
    std::optional<std::string> base, mine, theirs;
};

struct MergeResult {
    std::optional<std::string> bytes;
    std::vector<MergeConflict> conflicts;
    [[nodiscard]] bool clean() const noexcept { return conflicts.empty(); }
};

[[nodiscard]] MergeResult merge_files(std::string_view path, const std::optional<std::string>& base,
                                      const std::optional<std::string>& mine,
                                      const std::optional<std::string>& theirs);

}
