#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace slash::text {

enum class BreakAction : std::uint8_t {
    Prohibited,
    Allowed,
    Mandatory,
};

[[nodiscard]] std::vector<BreakAction> uax14_break_opportunities(std::u32string_view text);

[[nodiscard]] std::vector<std::uint32_t> line_break_offsets_utf8(std::string_view utf8);

[[nodiscard]] bool may_break_uax14(char32_t before, char32_t after);

}
