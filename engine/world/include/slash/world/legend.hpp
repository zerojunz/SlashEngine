#pragma once

#include <cstddef>
#include <functional>
#include <set>
#include <string>
#include <string_view>

namespace slash::world {

inline constexpr std::string_view kLegendKeyCharacters =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789#$%&'()*+,-/:;<=>?@[]^_`{|}~!";
inline constexpr std::size_t kMaxLegendKeyLength = 3;

[[nodiscard]] bool valid_legend_key(std::string_view key);

[[nodiscard]] bool empty_legend_key(std::string_view key);

[[nodiscard]] std::size_t legend_key_length(std::size_t count);

[[nodiscard]] std::string new_legend_key(std::string_view name, std::size_t length,
                                         const std::set<std::string, std::less<>>& taken);

}
