#pragma once

#include "slash/core/math.hpp"
#include "slash/text/text.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::ui {

struct RichTextStyle {
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strikethrough = false;
    int font_size = text::kDefaultFontSize;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    std::string url;
    bool operator==(const RichTextStyle&) const = default;
};

struct RichTextRun {
    enum class Kind : std::uint8_t { Text, NewLine, Image };
    Kind kind = Kind::Text;
    std::string text;
    std::string image_path;
    Vec2 image_size;
    RichTextStyle style;
    bool operator==(const RichTextRun&) const = default;
};

struct RichTextDocument {
    std::vector<RichTextRun> runs;
    std::string plain_text;
};

[[nodiscard]] RichTextDocument parse_rich_text(std::string_view markup,
                                               const RichTextStyle& base_style = {});

struct RichTextLayoutOptions {
    float max_width = 0.0F;
    float line_spacing = 4.0F;
    float default_image_size = 16.0F;
    float fallback_char_width_ratio = 0.55F;
    float fallback_line_height_ratio = 1.25F;
};

struct RichTextPlacedSpan {
    RichTextRun::Kind kind = RichTextRun::Kind::Text;
    std::string text;
    std::string image_path;
    RichTextStyle style;
    Vec2 position;
    Vec2 size;
    float baseline = 0.0F;
};

struct RichTextLine {
    float y = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
    float ascent = 0.0F;
    std::size_t first_span = 0;
    std::size_t span_count = 0;
};

struct RichTextLinkRegion {
    std::string url;
    Vec4 rect;
};

struct RichTextLayout {
    std::vector<RichTextPlacedSpan> spans;
    std::vector<RichTextLine> lines;
    std::vector<RichTextLinkRegion> links;
    Vec2 bounds;
};

[[nodiscard]] RichTextLayout layout_rich_text(const RichTextDocument& document,
                                              const RichTextLayoutOptions& options = {},
                                              text::Fonts* fonts = nullptr);

[[nodiscard]] std::optional<std::string_view> hit_test_rich_text_link(const RichTextLayout& layout,
                                                                      Vec2 point);

}
