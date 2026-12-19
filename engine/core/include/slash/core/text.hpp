#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace slash {

[[nodiscard]] std::size_t edit_distance(std::string_view a, std::string_view b);

template <typename Range>
[[nodiscard]] std::string_view closest_match(std::string_view name, const Range& candidates) {
    std::string_view best;
    std::size_t best_distance = (name.size() / 3 > 2 ? name.size() / 3 : 2) + 1;
    for (const auto& candidate : candidates) {
        const std::string_view text(candidate);
        const std::size_t distance = edit_distance(name, text);
        if (distance < best_distance) {
            best = text;
            best_distance = distance;
        }
    }
    return best;
}

[[nodiscard]] std::string quoted(std::string_view text);

[[nodiscard]] char32_t next_utf8(std::string_view text, std::size_t& i);
void append_utf8(std::string& out, char32_t character);
[[nodiscard]] std::u32string to_utf32(std::string_view text);
[[nodiscard]] std::string to_utf8(std::u32string_view text);

[[nodiscard]] bool is_project_path(std::string_view path);

[[nodiscard]] std::optional<double> parse_decimal(std::string_view text);

[[nodiscard]] std::string base64_encode(std::string_view bytes);
[[nodiscard]] std::optional<std::string> base64_decode(std::string_view text);

}
