#include "slash/history/text_diff.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::history {
namespace {

constexpr std::size_t kMaxTextBytes = std::size_t{256} * 1024;
constexpr std::size_t kContext = 3;
// Myers' trace grows with the square of the edit distance; past this many edits, a block is
// replaced whole, which is still a valid diff and keeps memory bounded.
constexpr int kMaxEditDistance = 2048;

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

struct Line {
    std::string_view text;
    bool newline = true;
    bool operator==(const Line& other) const {
        return text == other.text && newline == other.newline;
    }
};

std::vector<Line> split_lines(std::string_view text) {
    std::vector<Line> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t nl = text.find('\n', start);
        if (nl == std::string_view::npos) {
            lines.push_back({text.substr(start), false});
            break;
        }
        lines.push_back({text.substr(start, nl - start), true});
        start = nl + 1;
    }
    return lines;
}

enum class Kind : char { Equal = ' ', Delete = '-', Insert = '+' };

struct Op {
    Kind kind = Kind::Equal;
    std::string_view text;
    bool newline = true;
};

std::vector<Op> myers(const std::vector<Line>& a, std::size_t a0, std::size_t a1,
                      const std::vector<Line>& b, std::size_t b0, std::size_t b1) {
    const int n = static_cast<int>(a1 - a0);
    const int m = static_cast<int>(b1 - b0);
    std::vector<Op> ops;
    if (n == 0) {
        for (int j = 0; j < m; ++j) {
            ops.push_back({Kind::Insert, b[b0 + static_cast<std::size_t>(j)].text,
                           b[b0 + static_cast<std::size_t>(j)].newline});
        }
        return ops;
    }
    if (m == 0) {
        for (int i = 0; i < n; ++i) {
            ops.push_back({Kind::Delete, a[a0 + static_cast<std::size_t>(i)].text,
                           a[a0 + static_cast<std::size_t>(i)].newline});
        }
        return ops;
    }
    const int max = n + m;
    const int base = max + 1;
    std::vector<int> v((2 * static_cast<std::size_t>(max)) + 3, 0);
    std::vector<std::vector<int>> trace;
    const int cap = std::min(max, kMaxEditDistance);
    bool found = false;
    int total = 0;
    for (int d = 0; d <= cap; ++d) {
        std::vector<int> slice((2 * static_cast<std::size_t>(d)) + 1, 0);
        for (int k = -d; k <= d; k += 2) {
            const auto index = [&](int offset) {
                return static_cast<std::size_t>(static_cast<std::ptrdiff_t>(base) + offset);
            };
            int x = 0;
            if (k == -d || (k != d && v[index(k - 1)] < v[index(k + 1)])) {
                x = v[index(k + 1)];
            } else {
                x = v[index(k - 1)] + 1;
            }
            int y = x - k;
            while (x < n && y < m &&
                   a[a0 + static_cast<std::size_t>(x)] == b[b0 + static_cast<std::size_t>(y)]) {
                ++x;
                ++y;
            }
            v[index(k)] = x;
            slice[static_cast<std::size_t>(static_cast<std::ptrdiff_t>(k) + d)] = x;
            if (x >= n && y >= m) {
                total = d;
                found = true;
            }
        }
        trace.push_back(std::move(slice));
        if (found) {
            break;
        }
    }
    if (!found) {
        for (int i = 0; i < n; ++i) {
            ops.push_back({Kind::Delete, a[a0 + static_cast<std::size_t>(i)].text,
                           a[a0 + static_cast<std::size_t>(i)].newline});
        }
        for (int j = 0; j < m; ++j) {
            ops.push_back({Kind::Insert, b[b0 + static_cast<std::size_t>(j)].text,
                           b[b0 + static_cast<std::size_t>(j)].newline});
        }
        return ops;
    }
    std::vector<Op> reversed;
    int x = n;
    int y = m;
    for (int d = total; d > 0; --d) {
        const std::vector<int>& previous = trace[static_cast<std::size_t>(d - 1)];
        const int previous_d = d - 1;
        const auto at = [&](int k) -> int {
            if (k < -previous_d || k > previous_d) {
                return 0;
            }
            return previous[static_cast<std::size_t>(static_cast<std::ptrdiff_t>(k) + previous_d)];
        };
        const int k = x - y;
        int previous_k = 0;
        if (k == -d || (k != d && at(k - 1) < at(k + 1))) {
            previous_k = k + 1;
        } else {
            previous_k = k - 1;
        }
        const int previous_x = at(previous_k);
        const int previous_y = previous_x - previous_k;
        while (x > previous_x && y > previous_y) {
            --x;
            --y;
            const Line& line = a[a0 + static_cast<std::size_t>(x)];
            reversed.push_back({Kind::Equal, line.text, line.newline});
        }
        if (x == previous_x) {
            --y;
            const Line& line = b[b0 + static_cast<std::size_t>(y)];
            reversed.push_back({Kind::Insert, line.text, line.newline});
        } else {
            --x;
            const Line& line = a[a0 + static_cast<std::size_t>(x)];
            reversed.push_back({Kind::Delete, line.text, line.newline});
        }
    }
    while (x > 0 && y > 0) {
        --x;
        --y;
        const Line& line = a[a0 + static_cast<std::size_t>(x)];
        reversed.push_back({Kind::Equal, line.text, line.newline});
    }
    std::reverse(reversed.begin(), reversed.end());
    return reversed;
}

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
    std::vector<Op> middle = myers(a, prefix, a.size() - suffix, b, prefix, b.size() - suffix);
    ops.insert(ops.end(), middle.begin(), middle.end());
    for (std::size_t i = a.size() - suffix; i < a.size(); ++i) {
        ops.push_back({Kind::Equal, a[i].text, a[i].newline});
    }
    return unified(ops);
}

} // namespace slash::history
