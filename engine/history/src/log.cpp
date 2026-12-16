#include "slash/history/log.hpp"

#include "slash/core/assert.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <utility>

namespace slash::history {
namespace {

struct Collected {
    Change change;
    std::string first_time;
};

} // namespace

const std::string& Change::id() const {
    SLASH_ASSERT(!entries.empty(), "a change has at least one entry");
    return entries.front().id;
}

Result<std::vector<Change>> read_changes(const Store& store) {
    auto writers = store.writers();
    if (!writers) {
        return writers.error();
    }
    std::vector<Collected> changes;
    for (const Writer& writer : writers.value()) {
        auto lines = store.read_log(writer);
        if (!lines) {
            return lines.error();
        }
        std::map<std::int64_t, std::size_t> change_index;
        std::map<std::int64_t, std::string> labels;
        for (const json::Value& line : lines.value()) {
            if (!line.is_object()) {
                continue;
            }
            const json::Value* id = line.find("id");
            if (id != nullptr && id->is_string() && !id->as_string().empty()) {
                std::int64_t number = 0;
                if (const json::Value* change = line.find("change");
                    change != nullptr && change->is_int()) {
                    number = change->as_int();
                }
                auto [it, inserted] = change_index.emplace(number, changes.size());
                if (inserted) {
                    Collected collected;
                    collected.change.writer = writer;
                    collected.change.number = number;
                    collected.first_time = json::string_at(line, "time");
                    changes.push_back(std::move(collected));
                    it = change_index.find(number);
                }
                Entry entry;
                entry.id = id->as_string();
                entry.writer = writer;
                entry.line = line;
                changes[it->second].change.entries.push_back(std::move(entry));
                continue;
            }
            const json::Value* label = line.find("label");
            if (label != nullptr && label->is_object()) {
                const json::Value* change = label->find("change");
                const json::Value* text = label->find("text");
                if (change != nullptr && change->is_int() && text != nullptr && text->is_string()) {
                    labels[change->as_int()] = text->as_string();
                }
            }
        }
        for (auto& entry : changes) {
            if (entry.change.writer == writer) {
                const auto label = labels.find(entry.change.number);
                if (label != labels.end()) {
                    entry.change.label = label->second;
                } else if (!entry.change.entries.empty()) {
                    entry.change.label =
                        json::string_at(entry.change.entries.front().line, "command");
                }
            }
        }
    }
    std::stable_sort(changes.begin(), changes.end(), [](const Collected& a, const Collected& b) {
        if (a.first_time != b.first_time) {
            return a.first_time < b.first_time;
        }
        return a.change.writer.key() < b.change.writer.key();
    });
    std::vector<Change> out;
    out.reserve(changes.size());
    for (Collected& collected : changes) {
        out.push_back(std::move(collected.change));
    }
    return out;
}

namespace {

std::size_t common_prefix(std::string_view a, std::string_view b) {
    const std::size_t limit = std::min(a.size(), b.size());
    std::size_t length = 0;
    while (length < limit && a[length] == b[length]) {
        ++length;
    }
    return length;
}

// 8 digits, or one more than the longest prefix id shares with another ID, at most all of it.
std::string short_form(std::string_view id, std::size_t shared) {
    return std::string(id.substr(0, std::min(id.size(), std::max<std::size_t>(8, shared + 1))));
}

} // namespace

std::string short_id(std::string_view id, const std::vector<std::string>& all) {
    std::size_t shared = 0;
    for (const std::string& other : all) {
        if (other != id) {
            shared = std::max(shared, common_prefix(id, other));
        }
    }
    return short_form(id, shared);
}

ShortIds::ShortIds(std::vector<std::string> ids) : sorted_(std::move(ids)) {
    std::ranges::sort(sorted_);
    const auto [first, last] = std::ranges::unique(sorted_);
    sorted_.erase(first, last);
}

std::string ShortIds::of(std::string_view id) const {
    // In sorted order the ID sharing the longest prefix with id is next to where it goes.
    const auto at = std::ranges::lower_bound(sorted_, id);
    std::size_t shared = 0;
    if (at != sorted_.begin()) {
        shared = common_prefix(id, *std::prev(at));
    }
    auto after = at;
    if (after != sorted_.end() && *after == id) {
        ++after;
    }
    if (after != sorted_.end()) {
        shared = std::max(shared, common_prefix(id, *after));
    }
    return short_form(id, shared);
}

std::vector<std::string_view> ShortIds::starting_with(std::string_view prefix) const {
    std::vector<std::string_view> out;
    for (auto at = std::ranges::lower_bound(sorted_, prefix);
         at != sorted_.end() && std::string_view(*at).starts_with(prefix); ++at) {
        out.emplace_back(*at);
    }
    return out;
}

} // namespace slash::history
