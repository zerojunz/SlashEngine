// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/ui/ui.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::ui {

[[nodiscard]] constexpr bool is_symbol(char32_t c) {
    return c != U'_' &&
           ((c >= U'!' && c <= U'/') || (c >= U':' && c <= U'@') || (c >= U'[' && c <= U'`') ||
            (c >= U'{' && c <= U'~') || c == U'\t' || c == U' ');
}

using ColorMap = std::vector<std::pair<int, Vec4>>;

class CodeHighlight {
public:
    CodeHighlight(const world::SyntaxColors& highlighter, Vec4 font_color);

    [[nodiscard]] ColorMap line(std::u32string_view str, int& region) const;

private:
    struct Region {
        std::u32string start_key;
        std::u32string end_key;
        Vec4 color;
        bool line_only = false;
    };
    [[nodiscard]] Vec4 keyword(std::u32string_view str, int from, int to) const;

    const world::SyntaxColors* highlighter_;
    Vec4 font_color_;
    std::vector<Region> regions_;
};

[[nodiscard]] std::string color_region_error(const world::SyntaxColors& highlighter,
                                             const std::string& key);

}
