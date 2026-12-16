#pragma once

#include <string>
#include <string_view>

// Project history's line diff for history.show: a unified diff of two texts.
namespace slash::history {

// A unified diff of `before` and `after` with 3 lines of context, by Myers' algorithm, or ""
// when they are the same. Returns "too_large" when either side is over 256 KiB and "binary" when
// either has a NUL byte or is not valid UTF-8.
[[nodiscard]] std::string line_diff(std::string_view before, std::string_view after);

// Whether line_diff would diff `text` as one side: at most 256 KiB, valid UTF-8 and no NUL byte.
[[nodiscard]] bool is_diffable_text(std::string_view text);

} // namespace slash::history
