#include "slash/history/text_diff.hpp"

#include "lines.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::history {
namespace {

constexpr std::size_t kMaxTextBytes = std::size_t{256} * 1024;
constexpr std::size_t kContext = 3;

bool valid_utf8(std::string_view text) {
    if (text.find('\0') != std::string_view::npos) {
        return false;
    }
    std::size_t i = 0;
    while (i < text.size()) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 0x80U) {
            ++i;
            continue;
        }
        std::uint32_t code = 0;
        std::size_t extra = 0;
        if ((c & 0xE0U) == 0xC0U) {
            extra = 1;
            code = c & 0x1FU;
        } else if ((c & 0xF0U) == 0xE0U) {
            extra = 2;
            code = c & 0x0FU;
        } else if ((c & 0xF8U) == 0xF0U) {
            extra = 3;
            code = c & 0x07U;
        } else {
            return false;
        }
        if (i + extra >= text.size()) {
            return false;
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto b = static_cast<unsigned char>(text[i + k]);
            if ((b & 0xC0U) != 0x80U) {
                return false;
            }
            code = (code << 6U) | (b & 0x3FU);
        }
        if ((extra == 1 && code < 0x80U) || (extra == 2 && code < 0x800U) ||
            (extra == 3 && code < 0x10000U) || code > 0x10FFFFU ||
            (code >= 0xD800U && code <= 0xDFFFU)) {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

using detail::Kind;
using detail::Line;
using detail::Op;
using detail::split_lines;

std::string range_text(int start, int count) {
    if (count == 1) {
        return std::to_string(start);
    }
    return std::to_string(start) + "," + std::to_string(count);
}

std::string unified(const std::vector<Op>& ops) {
    std::vector<std::size_t> changed;
    for (std::size_t i = 0; i < ops.size(); ++i) {
        if (ops[i].kind != Kind::Equal) {
            changed.push_back(i);
        }
    }
    if (changed.empty()) {
        return {};
    }
    struct Hunk {
        std::size_t start = 0;
        std::size_t end = 0;
    };
    std::vector<Hunk> hunks;
    for (const std::size_t index : changed) {
        const std::size_t start = index > kContext ? index - kContext : 0;
        const std::size_t end = std::min(ops.size(), index + kContext + 1);
        if (!hunks.empty() && start <= hunks.back().end) {
            hunks.back().end = std::max(hunks.back().end, end);
        } else {
            hunks.push_back({start, end});
        }
    }
    std::string out = "--- before\n+++ after\n";
    std::size_t position = 0;
    int old_lines = 0;
    int new_lines = 0;
    const auto advance_to = [&](std::size_t target) {
        while (position < target) {
            const Op& op = ops[position];
            if (op.kind != Kind::Insert) {
                ++old_lines;
            }
            if (op.kind != Kind::Delete) {
                ++new_lines;
            }
            ++position;
        }
    };
    for (const Hunk& hunk : hunks) {
        advance_to(hunk.start);
        const int old_before = old_lines;
        const int new_before = new_lines;
        int old_count = 0;
        int new_count = 0;
        for (std::size_t i = hunk.start; i < hunk.end; ++i) {
            if (ops[i].kind != Kind::Insert) {
                ++old_count;
            }
            if (ops[i].kind != Kind::Delete) {
                ++new_count;
            }
        }
        const int old_start = old_count == 0 ? old_before : old_before + 1;
        const int new_start = new_count == 0 ? new_before : new_before + 1;
        out += "@@ -" + range_text(old_start, old_count) + " +" + range_text(new_start, new_count) +
               " @@\n";
        for (std::size_t i = hunk.start; i < hunk.end; ++i) {
            const Op& op = ops[i];
            out += static_cast<char>(op.kind);
            out += op.text;
            out += '\n';
            if (!op.newline) {
                out += "\\ No newline at end of file\n";
            }
        }
        advance_to(hunk.end);
    }
    return out;
}

} // namespace

bool is_diffable_text(std::string_view text) {
    return text.size() <= kMaxTextBytes && valid_utf8(text);
}

std::pair<std::size_t, std::size_t> line_counts(std::string_view before, std::string_view after) {
    // Split as work.compare always has: a trailing newline ends the last line and adds no empty
    // one.
    const auto lines_of = [](std::string_view text) {
        std::vector<std::string_view> lines;
        std::size_t at = 0;
        while (at < text.size()) {
            const std::size_t end = std::min(text.find('\n', at), text.size());
            lines.push_back(text.substr(at, end - at));
            at = end + 1;
        }
        return lines;
    };
    std::map<std::string_view, std::ptrdiff_t> count;
    for (const std::string_view line : lines_of(before)) {
        --count[line];
    }
    for (const std::string_view line : lines_of(after)) {
        ++count[line];
    }
    std::size_t added = 0;
    std::size_t removed = 0;
    for (const auto& [line, n] : count) {
        (void)line;
        if (n > 0) {
            added += static_cast<std::size_t>(n);
        } else {
            removed += static_cast<std::size_t>(-n);
        }
    }
    return {added, removed};
}

std::string line_diff(std::string_view before, std::string_view after) {
    if (before.size() > kMaxTextBytes || after.size() > kMaxTextBytes) {
        return "too_large";
    }
    if (!valid_utf8(before) || !valid_utf8(after)) {
        return "binary";
    }
    if (before == after) {
        return {};
    }
    const std::vector<Line> a = split_lines(before);
    const std::vector<Line> b = split_lines(after);
    std::size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) {
        ++prefix;
    }
    std::size_t suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) {
        ++suffix;
    }
    std::vector<Op> ops;
    ops.reserve(a.size() + b.size());
    for (std::size_t i = 0; i < prefix; ++i) {
        ops.push_back({Kind::Equal, a[i].text, a[i].newline});
    }
    std::vector<Op> middle =
        detail::myers(a, prefix, a.size() - suffix, b, prefix, b.size() - suffix);
    ops.insert(ops.end(), middle.begin(), middle.end());
    for (std::size_t i = a.size() - suffix; i < a.size(); ++i) {
        ops.push_back({Kind::Equal, a[i].text, a[i].newline});
    }
    return unified(ops);
}

} // namespace slash::history
