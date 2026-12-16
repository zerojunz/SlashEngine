#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Project history's three-way merge of one file's versions, used by revert and shared history.
namespace slash::history {

// Where both sides changed the same thing differently; the merge kept mine there.
struct MergeConflict {
    // A JSON Pointer for JSON files; "lines <first>-<last>" of base (1-based, "lines <n>-<n-1>"
    // for an insertion before base line n) for text; "" for a whole file.
    std::string at;
    // Compact JSON or the lines' text; nullopt: absent.
    std::optional<std::string> base, mine, theirs;
};

struct MergeResult {
    // The merged bytes; nullopt means no file.
    std::optional<std::string> bytes;
    std::vector<MergeConflict> conflicts;
    // Whether both sides merged with no conflict.
    [[nodiscard]] bool clean() const noexcept { return conflicts.empty(); }
};

// Three-way merge of one file's versions; nullopt means no file on that side.
[[nodiscard]] MergeResult merge_files(std::string_view path, const std::optional<std::string>& base,
                                      const std::optional<std::string>& mine,
                                      const std::optional<std::string>& theirs);

} // namespace slash::history
