#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace slash::history {

inline constexpr std::size_t kMaxDiffBytes = std::size_t{256} * 1024;

[[nodiscard]] std::string line_diff(std::string_view before, std::string_view after);

[[nodiscard]] bool is_diffable_text(std::string_view text);

[[nodiscard]] std::pair<std::size_t, std::size_t> line_counts(std::string_view before,
                                                              std::string_view after);

}
