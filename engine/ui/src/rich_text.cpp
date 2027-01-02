#include "slash/ui/rich_text.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::ui {
namespace {

constexpr int kMinRichFontSize = 4;
constexpr int kMaxRichFontSize = 512;

char ascii_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(ascii_lower(c));
    }
    return out;
}

std::optional<int> parse_hex_byte(std::string_view s) noexcept {
    if (s.size() != 2U) {
        return std::nullopt;
    }
    int value = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value, 16);
    if (ec != std::errc{} || ptr != s.data() + s.size() || value < 0 || value > 255) {
        return std::nullopt;
    }
    return value;
}

std::optional<Vec4> parse_color(std::string_view raw) {
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) {
        raw.remove_prefix(1U);
    }
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t')) {
        raw.remove_suffix(1U);
    }
    if (raw.empty()) {
        return std::nullopt;
    }
    if (raw.front() == '#') {
        const std::string_view hex = raw.substr(1U);
        if (hex.size() == 6U || hex.size() == 8U) {
            const auto r = parse_hex_byte(hex.substr(0U, 2U));
            const auto g = parse_hex_byte(hex.substr(2U, 2U));
            const auto b = parse_hex_byte(hex.substr(4U, 2U));
            const auto a =
                hex.size() == 8U ? parse_hex_byte(hex.substr(6U, 2U)) : std::optional<int>(255);
            if (r && g && b && a) {
                return Vec4{static_cast<float>(*r) / 255.0F, static_cast<float>(*g) / 255.0F,
                            static_cast<float>(*b) / 255.0F, static_cast<float>(*a) / 255.0F};
            }
        }
        return std::nullopt;
    }
    const std::string lowered = to_lower_ascii(raw);
    static constexpr std::array<std::pair<std::string_view, Vec4>, 10> kNamed{{
        {"red", {1.0F, 0.2F, 0.2F, 1.0F}},
        {"green", {0.2F, 0.85F, 0.3F, 1.0F}},
        {"blue", {0.25F, 0.55F, 1.0F, 1.0F}},
        {"white", {1.0F, 1.0F, 1.0F, 1.0F}},
        {"black", {0.0F, 0.0F, 0.0F, 1.0F}},
        {"yellow", {1.0F, 0.9F, 0.2F, 1.0F}},
        {"cyan", {0.2F, 0.9F, 0.95F, 1.0F}},
        {"magenta", {0.95F, 0.3F, 0.85F, 1.0F}},
        {"gray", {0.6F, 0.6F, 0.6F, 1.0F}},
        {"orange", {1.0F, 0.58F, 0.15F, 1.0F}},
    }};
    for (const auto& [name, col] : kNamed) {
        if (lowered == name) {
            return col;
        }
    }
    return std::nullopt;
}

std::optional<int> parse_int(std::string_view raw) noexcept {
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) {
        raw.remove_prefix(1U);
    }
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t')) {
        raw.remove_suffix(1U);
    }
    if (raw.empty()) {
        return std::nullopt;
    }
    int value = 0;
    const auto [ptr, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), value);
    if (ec != std::errc{} || ptr != raw.data() + raw.size()) {
        return std::nullopt;
    }
    return value;
}

Vec2 parse_image_size(std::string_view spec) noexcept {
    const std::size_t sep = spec.find_first_of("xX");
    if (sep == std::string_view::npos) {
        if (const auto single = parse_int(spec); single && *single > 0) {
            const auto v = static_cast<float>(std::clamp(*single, 1, 2048));
            return {v, v};
        }
        return {0.0F, 0.0F};
    }
    const auto w = parse_int(spec.substr(0U, sep));
    const auto h = parse_int(spec.substr(sep + 1U));
    if (w && h && *w > 0 && *h > 0) {
        return {static_cast<float>(std::clamp(*w, 1, 2048)),
                static_cast<float>(std::clamp(*h, 1, 2048))};
    }
    return {0.0F, 0.0F};
}

enum class TagKind : std::uint8_t { Bold, Italic, Underline, Strike, Color, Size, Url };

struct TagFrame {
    TagKind kind = TagKind::Bold;
    RichTextStyle previous;
};

void append_text_segment(RichTextDocument& doc, std::string_view segment,
                         const RichTextStyle& style) {
    std::size_t pos = 0;
    while (pos < segment.size()) {
        const std::size_t nl = segment.find('\n', pos);
        const std::size_t end = nl == std::string_view::npos ? segment.size() : nl;
        if (end > pos) {
            const std::string_view chunk = segment.substr(pos, end - pos);
            if (!doc.runs.empty() && doc.runs.back().kind == RichTextRun::Kind::Text &&
                doc.runs.back().style == style) {
                doc.runs.back().text.append(chunk);
            } else {
                RichTextRun run;
                run.kind = RichTextRun::Kind::Text;
                run.text = std::string(chunk);
                run.style = style;
                doc.runs.push_back(std::move(run));
            }
            doc.plain_text.append(chunk);
        }
        if (nl != std::string_view::npos) {
            RichTextRun br;
            br.kind = RichTextRun::Kind::NewLine;
            br.style = style;
            doc.runs.push_back(std::move(br));
            doc.plain_text.push_back('\n');
            pos = nl + 1U;
        } else {
            break;
        }
    }
}

std::size_t utf8_codepoint_count(std::string_view text) noexcept {
    std::size_t count = 0;
    for (const char c : text) {
        if ((static_cast<unsigned char>(c) & 0xC0U) != 0x80U) {
            ++count;
        }
    }
    return count;
}

std::vector<std::string_view> split_word_tokens(std::string_view text) {
    std::vector<std::string_view> tokens;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t start = pos;
        const bool is_space = text[pos] == ' ' || text[pos] == '\t';
        while (pos < text.size() && ((text[pos] == ' ' || text[pos] == '\t') == is_space)) {
            ++pos;
        }
        tokens.push_back(text.substr(start, pos - start));
    }
    return tokens;
}

struct MeasuredToken {
    float width = 0.0F;
    float height = 0.0F;
    float ascent = 0.0F;
};

MeasuredToken measure_text_token(std::string_view token, const RichTextStyle& style,
                                 const RichTextLayoutOptions& options, text::Fonts* fonts) {
    const int size = std::clamp(style.font_size, kMinRichFontSize, kMaxRichFontSize);
    if (fonts != nullptr) {
        text::LayoutOptions lo;
        lo.font_size = size;
        if (const auto laid = fonts->layout(token, lo); laid && !laid.value().lines.empty()) {
            const float width = std::max(0.0F, laid.value().lines.front().width);
            const float height = std::max(1.0F, laid.value().metrics.height());
            const float ascent = std::max(1.0F, laid.value().metrics.ascent);
            return {width, height, ascent};
        }
    }
    const auto font_px = static_cast<float>(size);
    const float bold_boost = style.bold ? 1.06F : 1.0F;
    const auto count = static_cast<float>(utf8_codepoint_count(token));
    const float width = count * font_px * options.fallback_char_width_ratio * bold_boost;
    const float height = std::max(1.0F, font_px * options.fallback_line_height_ratio);
    return {width, height, font_px};
}

}

RichTextDocument parse_rich_text(std::string_view markup, const RichTextStyle& base_style) {
    RichTextDocument doc;
    RichTextStyle current = base_style;
    current.font_size = std::clamp(current.font_size, kMinRichFontSize, kMaxRichFontSize);
    std::vector<TagFrame> stack;
    std::string buffer;

    const auto flush_buffer = [&]() {
        if (!buffer.empty()) {
            append_text_segment(doc, buffer, current);
            buffer.clear();
        }
    };

    const auto pop_tag = [&](TagKind kind) -> bool {
        for (std::size_t i = stack.size(); i > 0U; --i) {
            if (stack[i - 1U].kind == kind) {
                const TagFrame frame = stack[i - 1U];
                stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(i - 1U));
                switch (kind) {
                case TagKind::Bold:
                    current.bold = frame.previous.bold;
                    break;
                case TagKind::Italic:
                    current.italic = frame.previous.italic;
                    break;
                case TagKind::Underline:
                    current.underline = frame.previous.underline;
                    break;
                case TagKind::Strike:
                    current.strikethrough = frame.previous.strikethrough;
                    break;
                case TagKind::Color:
                    current.color = frame.previous.color;
                    break;
                case TagKind::Size:
                    current.font_size = frame.previous.font_size;
                    break;
                case TagKind::Url:
                    current.url = frame.previous.url;
                    break;
                }
                return true;
            }
        }
        return false;
    };

    std::size_t i = 0;
    while (i < markup.size()) {
        if (markup[i] == '\\' && i + 1U < markup.size() &&
            (markup[i + 1U] == '[' || markup[i + 1U] == ']' || markup[i + 1U] == '\\')) {
            buffer.push_back(markup[i + 1U]);
            i += 2U;
            continue;
        }
        if (markup[i] != '[') {
            buffer.push_back(markup[i]);
            ++i;
            continue;
        }
        const std::size_t close = markup.find(']', i + 1U);
        if (close == std::string_view::npos) {
            buffer.append(markup.substr(i));
            break;
        }
        const std::string_view inside = markup.substr(i + 1U, close - (i + 1U));
        if (inside.empty()) {
            buffer.append("[]");
            i = close + 1U;
            continue;
        }

        const bool closing = inside.front() == '/';
        const std::string_view body = closing ? inside.substr(1U) : inside;
        const std::size_t eq = body.find('=');
        const std::string tag_name =
            to_lower_ascii(eq == std::string_view::npos ? body : body.substr(0U, eq));
        const std::string_view arg =
            eq == std::string_view::npos ? std::string_view() : body.substr(eq + 1U);

        bool handled = false;
        if (closing) {
            if (eq == std::string_view::npos) {
                flush_buffer();
                if (tag_name == "b") {
                    handled = pop_tag(TagKind::Bold);
                } else if (tag_name == "i") {
                    handled = pop_tag(TagKind::Italic);
                } else if (tag_name == "u") {
                    handled = pop_tag(TagKind::Underline);
                } else if (tag_name == "s") {
                    handled = pop_tag(TagKind::Strike);
                } else if (tag_name == "color") {
                    handled = pop_tag(TagKind::Color);
                } else if (tag_name == "size") {
                    handled = pop_tag(TagKind::Size);
                } else if (tag_name == "url") {
                    handled = pop_tag(TagKind::Url);
                }
            }
        } else if (tag_name == "b" && eq == std::string_view::npos) {
            flush_buffer();
            stack.push_back({TagKind::Bold, current});
            current.bold = true;
            handled = true;
        } else if (tag_name == "i" && eq == std::string_view::npos) {
            flush_buffer();
            stack.push_back({TagKind::Italic, current});
            current.italic = true;
            handled = true;
        } else if (tag_name == "u" && eq == std::string_view::npos) {
            flush_buffer();
            stack.push_back({TagKind::Underline, current});
            current.underline = true;
            handled = true;
        } else if (tag_name == "s" && eq == std::string_view::npos) {
            flush_buffer();
            stack.push_back({TagKind::Strike, current});
            current.strikethrough = true;
            handled = true;
        } else if (tag_name == "color" && eq != std::string_view::npos) {
            if (const auto col = parse_color(arg)) {
                flush_buffer();
                stack.push_back({TagKind::Color, current});
                current.color = *col;
                handled = true;
            }
        } else if (tag_name == "size" && eq != std::string_view::npos) {
            if (const auto sz = parse_int(arg)) {
                flush_buffer();
                stack.push_back({TagKind::Size, current});
                current.font_size = std::clamp(*sz, kMinRichFontSize, kMaxRichFontSize);
                handled = true;
            }
        } else if (tag_name == "url" && eq != std::string_view::npos) {
            std::string_view trimmed_url = arg;
            while (!trimmed_url.empty() &&
                   (trimmed_url.front() == ' ' || trimmed_url.front() == '\t')) {
                trimmed_url.remove_prefix(1U);
            }
            while (!trimmed_url.empty() &&
                   (trimmed_url.back() == ' ' || trimmed_url.back() == '\t')) {
                trimmed_url.remove_suffix(1U);
            }
            if (!trimmed_url.empty()) {
                flush_buffer();
                stack.push_back({TagKind::Url, current});
                current.url = std::string(trimmed_url);
                handled = true;
            }
        } else if (tag_name == "img") {
            const Vec2 parsed_size = eq != std::string_view::npos ? parse_image_size(arg) : Vec2{};
            const bool expects_closing =
                eq == std::string_view::npos || (parsed_size.x > 0.0F && parsed_size.y > 0.0F);
            if (expects_closing) {
                std::size_t end_img = std::string_view::npos;
                for (std::size_t scan = close + 1U; scan + 6U <= markup.size(); ++scan) {
                    if (markup[scan] == '[' && markup[scan + 1U] == '/' &&
                        ascii_lower(markup[scan + 2U]) == 'i' &&
                        ascii_lower(markup[scan + 3U]) == 'm' &&
                        ascii_lower(markup[scan + 4U]) == 'g' && markup[scan + 5U] == ']') {
                        end_img = scan;
                        break;
                    }
                    if (markup[scan] == '[') {
                        break;
                    }
                }
                if (end_img != std::string_view::npos) {
                    flush_buffer();
                    RichTextRun img;
                    img.kind = RichTextRun::Kind::Image;
                    img.image_path = std::string(markup.substr(close + 1U, end_img - (close + 1U)));
                    img.image_size = parsed_size;
                    img.style = current;
                    if (!img.image_path.empty()) {
                        doc.runs.push_back(std::move(img));
                    }
                    i = end_img + 6U;
                    continue;
                }
            } else if (!arg.empty()) {
                flush_buffer();
                RichTextRun img;
                img.kind = RichTextRun::Kind::Image;
                img.image_path = std::string(arg);
                img.style = current;
                doc.runs.push_back(std::move(img));
                handled = true;
            }
        }

        if (!handled) {
            buffer.append(markup.substr(i, close - i + 1U));
        }
        i = close + 1U;
    }

    flush_buffer();
    return doc;
}

RichTextLayout layout_rich_text(const RichTextDocument& document,
                                const RichTextLayoutOptions& options, text::Fonts* fonts) {
    RichTextLayout out;
    const float max_width = options.max_width > 0.0F ? options.max_width : 0.0F;
    const float line_spacing = std::max(0.0F, options.line_spacing);

    RichTextLine current_line;
    current_line.first_span = 0;
    bool soft_wrapped = false;

    auto finish_line = [&](bool force_empty, bool was_soft_wrap) {
        if (current_line.span_count == 0U && !force_empty) {
            return;
        }
        if (current_line.height <= 0.0F) {
            const float fallback_h =
                static_cast<float>(text::kDefaultFontSize) * options.fallback_line_height_ratio;
            current_line.height = std::max(1.0F, fallback_h);
            current_line.ascent = static_cast<float>(text::kDefaultFontSize);
        }
        const float line_y =
            out.lines.empty() ? 0.0F : out.lines.back().y + out.lines.back().height + line_spacing;
        current_line.y = line_y;
        for (std::size_t idx = current_line.first_span;
             idx < current_line.first_span + current_line.span_count; ++idx) {
            RichTextPlacedSpan& span = out.spans[idx];
            span.position.y = line_y + (current_line.height - span.size.y);
            span.baseline = line_y + current_line.ascent;
            if (!span.style.url.empty()) {
                out.links.push_back(
                    {span.style.url, {span.position.x, span.position.y, span.size.x, span.size.y}});
            }
        }
        out.bounds.x = std::max(out.bounds.x, current_line.width);
        out.bounds.y = line_y + current_line.height;
        out.lines.push_back(current_line);

        current_line = RichTextLine{};
        current_line.first_span = out.spans.size();
        soft_wrapped = was_soft_wrap;
    };

    for (const RichTextRun& run : document.runs) {
        if (run.kind == RichTextRun::Kind::NewLine) {
            finish_line(true, false);
            continue;
        }
        if (run.kind == RichTextRun::Kind::Image) {
            const float w = run.image_size.x > 0.0F ? run.image_size.x
                                                    : std::max(1.0F, options.default_image_size);
            const float h = run.image_size.y > 0.0F ? run.image_size.y
                                                    : std::max(1.0F, options.default_image_size);
            if (max_width > 0.0F && current_line.span_count > 0U &&
                current_line.width + w > max_width) {
                finish_line(false, true);
            }
            RichTextPlacedSpan span;
            span.kind = RichTextRun::Kind::Image;
            span.image_path = run.image_path;
            span.style = run.style;
            span.position = {current_line.width, 0.0F};
            span.size = {w, h};
            out.spans.push_back(std::move(span));
            current_line.width += w;
            current_line.height = std::max(current_line.height, h);
            current_line.ascent = std::max(current_line.ascent, h);
            ++current_line.span_count;
            soft_wrapped = false;
            continue;
        }

        const std::vector<std::string_view> tokens = split_word_tokens(run.text);
        for (const std::string_view token : tokens) {
            const bool is_space = !token.empty() && (token.front() == ' ' || token.front() == '\t');
            const MeasuredToken m = measure_text_token(token, run.style, options, fonts);
            if (max_width > 0.0F && current_line.span_count > 0U && !is_space &&
                current_line.width + m.width > max_width) {
                finish_line(false, true);
            }
            if (is_space && current_line.span_count == 0U && soft_wrapped) {
                soft_wrapped = false;
                continue;
            }
            soft_wrapped = false;
            if (current_line.span_count > 0U && out.spans.back().kind == RichTextRun::Kind::Text &&
                out.spans.back().style == run.style) {
                out.spans.back().text.append(token);
                out.spans.back().size.x += m.width;
                out.spans.back().size.y = std::max(out.spans.back().size.y, m.height);
            } else {
                RichTextPlacedSpan span;
                span.kind = RichTextRun::Kind::Text;
                span.text = std::string(token);
                span.style = run.style;
                span.position = {current_line.width, 0.0F};
                span.size = {m.width, m.height};
                out.spans.push_back(std::move(span));
                ++current_line.span_count;
            }
            current_line.width += m.width;
            current_line.height = std::max(current_line.height, m.height);
            current_line.ascent = std::max(current_line.ascent, m.ascent);
        }
    }

    finish_line(false, false);
    return out;
}

std::optional<std::string_view> hit_test_rich_text_link(const RichTextLayout& layout, Vec2 point) {
    for (const RichTextLinkRegion& link : layout.links) {
        if (link.rect.z > 0.0F && link.rect.w > 0.0F && point.x >= link.rect.x &&
            point.x < link.rect.x + link.rect.z && point.y >= link.rect.y &&
            point.y < link.rect.y + link.rect.w) {
            return link.url;
        }
    }
    return std::nullopt;
}

}
