#include "slash/history/merge.hpp"

#include "lines.hpp"

#include "slash/core/json.hpp"
#include "slash/history/text_diff.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::history {
namespace {

using detail::Line;

std::optional<std::string> compact_json(const std::optional<json::Value>& value) {
    if (!value) {
        return std::nullopt;
    }
    return json::write(*value, json::Style::Compact);
}

std::optional<json::Value> json_merge(std::string_view pointer,
                                      const std::optional<json::Value>& base,
                                      const std::optional<json::Value>& mine,
                                      const std::optional<json::Value>& theirs,
                                      std::vector<MergeConflict>& conflicts) {
    if (mine == theirs) {
        return mine;
    }
    if (base == mine) {
        return theirs;
    }
    if (base == theirs) {
        return mine;
    }
    if (base && mine && theirs && base->is_object() && mine->is_object() && theirs->is_object()) {
        std::set<std::string> keys;
        for (const json::Value* side : {&*base, &*mine, &*theirs}) {
            for (const auto& [key, value] : side->as_object()) {
                keys.insert(key);
            }
        }
        json::Object merged;
        for (const std::string& key : keys) {
            const auto member = [&](const json::Value& object) -> std::optional<json::Value> {
                const json::Value* value = object.find(key);
                if (value == nullptr) {
                    return std::nullopt;
                }
                return *value;
            };
            std::string child(pointer);
            child += '/';
            child += json::pointer_escape(key);
            std::optional<json::Value> value =
                json_merge(child, member(*base), member(*mine), member(*theirs), conflicts);
            if (value) {
                merged.emplace(key, std::move(*value));
            }
        }
        return json::Value(std::move(merged));
    }
    MergeConflict conflict;
    conflict.at = std::string(pointer);
    conflict.base = compact_json(base);
    conflict.mine = compact_json(mine);
    conflict.theirs = compact_json(theirs);
    conflicts.push_back(std::move(conflict));
    return mine;
}

MergeResult whole_conflict(const std::optional<std::string>& base,
                           const std::optional<std::string>& mine,
                           const std::optional<std::string>& theirs) {
    MergeConflict conflict;
    conflict.base = base;
    conflict.mine = mine;
    conflict.theirs = theirs;
    MergeResult result;
    result.bytes = mine;
    result.conflicts.push_back(std::move(conflict));
    return result;
}

bool lines_equal(const std::vector<Line>& a, std::size_t a0, std::size_t a1,
                 const std::vector<Line>& b, std::size_t b0, std::size_t b1) {
    if (a1 - a0 != b1 - b0) {
        return false;
    }
    for (std::size_t i = 0; i < a1 - a0; ++i) {
        if (!(a[a0 + i] == b[b0 + i])) {
            return false;
        }
    }
    return true;
}

void append_lines(std::string& out, const std::vector<Line>& lines, std::size_t start,
                  std::size_t end) {
    for (std::size_t i = start; i < end; ++i) {
        out.append(lines[i].text);
        if (lines[i].newline) {
            out.push_back('\n');
        }
    }
}

std::string region_text(const std::vector<Line>& lines, std::size_t start, std::size_t end) {
    std::string text;
    append_lines(text, lines, start, end);
    return text;
}

struct Change {
    std::size_t base_start = 0;
    std::size_t base_end = 0;
    std::size_t side_start = 0;
    std::size_t side_end = 0;
};

std::vector<Change> side_changes(const std::vector<Line>& base, const std::vector<Line>& side) {
    std::vector<Change> changes;
    std::size_t previous_base = 0;
    std::size_t previous_side = 0;
    for (const auto& [base_index, side_index] : detail::match_lines(base, side)) {
        if (base_index > previous_base || side_index > previous_side) {
            changes.push_back({previous_base, base_index, previous_side, side_index});
        }
        previous_base = base_index + 1;
        previous_side = side_index + 1;
    }
    if (previous_base < base.size() || previous_side < side.size()) {
        changes.push_back({previous_base, base.size(), previous_side, side.size()});
    }
    return changes;
}

// Whether a change and a region of base lines [start, end) touch the same lines, so they merge
// as one: two insertions at one place do, an insertion inside a range does, and an insertion at
// either edge of a range doesn't, any more than ranges that only meet.
bool overlaps(const Change& change, std::size_t start, std::size_t end) {
    const bool change_inserts = change.base_start == change.base_end;
    const bool region_inserts = start == end;
    if (change_inserts && region_inserts) {
        return change.base_start == start;
    }
    if (change_inserts) {
        return start < change.base_start && change.base_start < end;
    }
    if (region_inserts) {
        return change.base_start < start && start < change.base_end;
    }
    return change.base_start < end && start < change.base_end;
}

MergeResult text_merge(std::string_view base, std::string_view mine, std::string_view theirs) {
    const std::vector<Line> bl = detail::split_lines(base);
    const std::vector<Line> ml = detail::split_lines(mine);
    const std::vector<Line> tl = detail::split_lines(theirs);
    const std::vector<Change> mine_changes = side_changes(bl, ml);
    const std::vector<Change> theirs_changes = side_changes(bl, tl);

    struct Tagged {
        const Change* change = nullptr;
        bool mine = false;
    };
    std::vector<Tagged> all;
    all.reserve(mine_changes.size() + theirs_changes.size());
    for (const Change& change : mine_changes) {
        all.push_back({&change, true});
    }
    for (const Change& change : theirs_changes) {
        all.push_back({&change, false});
    }
    std::stable_sort(all.begin(), all.end(), [](const Tagged& a, const Tagged& b) {
        if (a.change->base_start != b.change->base_start) {
            return a.change->base_start < b.change->base_start;
        }
        return a.change->base_end < b.change->base_end;
    });

    struct Cluster {
        std::size_t base_start = 0;
        std::size_t base_end = 0;
        std::vector<const Change*> mine;
        std::vector<const Change*> theirs;
    };
    std::vector<Cluster> clusters;
    for (const Tagged& tagged : all) {
        const Change& change = *tagged.change;
        if (clusters.empty() ||
            !overlaps(change, clusters.back().base_start, clusters.back().base_end)) {
            clusters.push_back({change.base_start, change.base_end, {}, {}});
        }
        Cluster& cluster = clusters.back();
        cluster.base_start = std::min(cluster.base_start, change.base_start);
        cluster.base_end = std::max(cluster.base_end, change.base_end);
        if (tagged.mine) {
            cluster.mine.push_back(&change);
        } else {
            cluster.theirs.push_back(&change);
        }
    }

    MergeResult result;
    std::string out;
    std::size_t base_cursor = 0;
    std::size_t mine_cursor = 0;
    std::size_t theirs_cursor = 0;
    for (const Cluster& cluster : clusters) {
        if (cluster.base_start > base_cursor) {
            const std::size_t unchanged = cluster.base_start - base_cursor;
            append_lines(out, bl, base_cursor, cluster.base_start);
            base_cursor = cluster.base_start;
            mine_cursor += unchanged;
            theirs_cursor += unchanged;
        }
        const auto side_end = [&](const std::vector<const Change*>& changes, std::size_t cursor) {
            std::ptrdiff_t end = static_cast<std::ptrdiff_t>(cursor) +
                                 static_cast<std::ptrdiff_t>(cluster.base_end - cluster.base_start);
            for (const Change* change : changes) {
                end += static_cast<std::ptrdiff_t>(change->side_end - change->side_start) -
                       static_cast<std::ptrdiff_t>(change->base_end - change->base_start);
            }
            return static_cast<std::size_t>(end);
        };
        const std::size_t mine_end = side_end(cluster.mine, mine_cursor);
        const std::size_t theirs_end = side_end(cluster.theirs, theirs_cursor);
        if (lines_equal(ml, mine_cursor, mine_end, bl, cluster.base_start, cluster.base_end)) {
            append_lines(out, tl, theirs_cursor, theirs_end);
        } else if (lines_equal(tl, theirs_cursor, theirs_end, bl, cluster.base_start,
                               cluster.base_end)) {
            append_lines(out, ml, mine_cursor, mine_end);
        } else if (lines_equal(ml, mine_cursor, mine_end, tl, theirs_cursor, theirs_end)) {
            append_lines(out, ml, mine_cursor, mine_end);
        } else {
            MergeConflict conflict;
            conflict.at = "lines " + std::to_string(cluster.base_start + 1) + "-" +
                          std::to_string(cluster.base_end);
            conflict.base = region_text(bl, cluster.base_start, cluster.base_end);
            conflict.mine = region_text(ml, mine_cursor, mine_end);
            conflict.theirs = region_text(tl, theirs_cursor, theirs_end);
            result.conflicts.push_back(std::move(conflict));
            append_lines(out, ml, mine_cursor, mine_end);
        }
        base_cursor = cluster.base_end;
        mine_cursor = mine_end;
        theirs_cursor = theirs_end;
    }
    append_lines(out, bl, base_cursor, bl.size());
    result.bytes = std::move(out);
    return result;
}

} // namespace

MergeResult merge_files(std::string_view path, const std::optional<std::string>& base,
                        const std::optional<std::string>& mine,
                        const std::optional<std::string>& theirs) {
    if (mine == theirs) {
        return MergeResult{mine, {}};
    }
    if (base == mine) {
        return MergeResult{theirs, {}};
    }
    if (base == theirs) {
        return MergeResult{mine, {}};
    }

    const bool is_json_path = path.ends_with(".json");
    if (is_json_path) {
        std::optional<json::Value> parsed_base;
        std::optional<json::Value> parsed_mine;
        std::optional<json::Value> parsed_theirs;
        bool parses = true;
        const auto read = [&](const std::optional<std::string>& side,
                              std::optional<json::Value>& out) {
            if (!side) {
                return;
            }
            auto parsed = json::parse(*side);
            if (!parsed) {
                parses = false;
                return;
            }
            out = std::move(parsed).value();
        };
        read(base, parsed_base);
        read(mine, parsed_mine);
        read(theirs, parsed_theirs);
        if (parses) {
            MergeResult result;
            const std::optional<json::Value> merged =
                json_merge("", parsed_base, parsed_mine, parsed_theirs, result.conflicts);
            const bool merged_present = merged.has_value();
            if (merged_present == parsed_mine.has_value() &&
                (!merged_present || *merged == *parsed_mine)) {
                result.bytes = mine;
            } else if (merged_present == parsed_theirs.has_value() &&
                       (!merged_present || *merged == *parsed_theirs)) {
                result.bytes = theirs;
            } else if (merged_present) {
                result.bytes = json::write(*merged, json::Style::Pretty) + "\n";
            }
            return result;
        }
    }

    // A file one side removed and the other changed, or both made differently, is a conflict
    // of the whole file; lines merge only where all three versions exist.
    if (base && mine && theirs && is_diffable_text(*base) && is_diffable_text(*mine) &&
        is_diffable_text(*theirs)) {
        return text_merge(*base, *mine, *theirs);
    }
    return whole_conflict(base, mine, theirs);
}

} // namespace slash::history
