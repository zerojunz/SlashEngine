#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

// Project history's line diff for history.show: a unified diff of two texts.
namespace slash::history {

// The largest side line_diff and history.diff count lines for: 256 KiB.
inline constexpr std::size_t kMaxDiffBytes = std::size_t{256} * 1024;

// A unified diff of `before` and `after` with 3 lines of context, by Myers' algorithm, or ""
// when they are the same. Returns "too_large" when either side is over kMaxDiffBytes and "binary"
// when either has a NUL byte or is not valid UTF-8.
[[nodiscard]] std::string line_diff(std::string_view before, std::string_view after);

// Whether line_diff would diff `text` as one side: at most 256 KiB, valid UTF-8 and no NUL byte.
[[nodiscard]] bool is_diffable_text(std::string_view text);

// Lines added and removed from before to after, counted as multisets of lines.
[[nodiscard]] std::pair<std::size_t, std::size_t> line_counts(std::string_view before,
                                                              std::string_view after);

} // namespace slash::history
