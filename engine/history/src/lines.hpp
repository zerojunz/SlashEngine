#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

// Line splitting and Myers' line matching shared by the line diff and the three-way merge.
namespace slash::history::detail {

struct Line {
    std::string_view text;
    bool newline = true;
    bool operator==(const Line& other) const {
        return text == other.text && newline == other.newline;
    }
};

inline std::vector<Line> split_lines(std::string_view text) {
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

// Myers' trace grows with the square of the edit distance; past this many edits, a block is
// replaced whole, which is still a valid diff and keeps memory bounded.
inline constexpr int kMaxEditDistance = 2048;

inline std::vector<Op> myers(const std::vector<Line>& a, std::size_t a0, std::size_t a1,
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

// The matched index pairs of a longest common subsequence of `a` and `b`, in increasing order.
inline std::vector<std::pair<std::size_t, std::size_t>> match_lines(const std::vector<Line>& a,
                                                                    const std::vector<Line>& b) {
    std::size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) {
        ++prefix;
    }
    std::size_t suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) {
        ++suffix;
    }
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    pairs.reserve(prefix + suffix);
    for (std::size_t i = 0; i < prefix; ++i) {
        pairs.emplace_back(i, i);
    }
    std::size_t ai = prefix;
    std::size_t bi = prefix;
    for (const Op& op : myers(a, prefix, a.size() - suffix, b, prefix, b.size() - suffix)) {
        if (op.kind == Kind::Equal) {
            pairs.emplace_back(ai, bi);
            ++ai;
            ++bi;
        } else if (op.kind == Kind::Delete) {
            ++ai;
        } else {
            ++bi;
        }
    }
    for (std::size_t k = 0; k < suffix; ++k) {
        pairs.emplace_back(a.size() - suffix + k, b.size() - suffix + k);
    }
    return pairs;
}

} // namespace slash::history::detail
