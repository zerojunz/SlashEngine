#include "slash/history/log.hpp"

#include "slash/core/assert.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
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

// How far into each writer's log a ChangeLog goes, and what it needs to go on from there.
struct ChangeLog::Progress {
    struct Seen {
        std::uint64_t epoch = 0;
        std::size_t lines = 0;                           // the lines of the log it has taken in
        std::map<std::int64_t, std::string> first_times; // each change's first entry's time
        std::map<std::int64_t, std::string> labels;      // the last label line's text
    };
    std::map<std::string, Seen> writers; // by writer key
};

namespace {

// The change id of a log line, or 0 when it names none.
std::int64_t change_number(const json::Value& line) {
    const json::Value* change = line.find("change");
    return change != nullptr && change->is_int() ? change->as_int() : 0;
}

// The entry's ID of a line, or null when it isn't an entry line.
const std::string* entry_id(const json::Value& line) {
    const json::Value* id = line.find("id");
    return id != nullptr && id->is_string() && !id->as_string().empty() ? &id->as_string()
                                                                        : nullptr;
}

struct Label {
    std::int64_t change = 0;
    const std::string* text = nullptr;
};

// The label a line sets, if it is a label line.
std::optional<Label> label_of(const json::Value& line) {
    const json::Value* label = line.find("label");
    if (label == nullptr || !label->is_object()) {
        return std::nullopt;
    }
    const json::Value* change = label->find("change");
    const json::Value* text = label->find("text");
    if (change != nullptr && change->is_int() && text != nullptr && text->is_string()) {
        return Label{.change = change->as_int(), .text = &text->as_string()};
    }
    return std::nullopt;
}

// Every writer's changes made whole, as read_changes always made them.
std::shared_ptr<ChangeLog> build_change_log(const std::vector<Store::LoggedWriter>& logs) {
    auto progress = std::make_shared<ChangeLog::Progress>();
    std::vector<Collected> changes;
    for (const Store::LoggedWriter& logged : logs) {
        const Writer& writer = logged.writer;
        ChangeLog::Progress::Seen& seen = progress->writers[writer.key()];
        seen.epoch = logged.epoch;
        seen.lines = logged.lines->size();
        const std::size_t first_change = changes.size();
        std::map<std::int64_t, std::size_t> change_index;
        for (const json::Value& line : *logged.lines) {
            if (!line.is_object()) {
                continue;
            }
            if (const std::string* id = entry_id(line)) {
                const std::int64_t number = change_number(line);
                auto [it, inserted] = change_index.emplace(number, changes.size());
                if (inserted) {
                    Collected collected;
                    collected.change.writer = writer;
                    collected.change.number = number;
                    collected.first_time = json::string_at(line, "time");
                    seen.first_times[number] = collected.first_time;
                    changes.push_back(std::move(collected));
                }
                Entry entry;
                entry.id = *id;
                entry.writer = writer;
                entry.line = line;
                changes[it->second].change.entries.push_back(std::move(entry));
                continue;
            }
            if (const std::optional<Label> label = label_of(line)) {
                seen.labels[label->change] = *label->text;
            }
        }
        for (std::size_t i = first_change; i < changes.size(); ++i) {
            Change& change = changes[i].change;
            const auto label = seen.labels.find(change.number);
            if (label != seen.labels.end()) {
                change.label = label->second;
            } else if (!change.entries.empty()) {
                change.label = json::string_at(change.entries.front().line, "command");
            }
        }
    }
    std::stable_sort(changes.begin(), changes.end(), [](const Collected& a, const Collected& b) {
        if (a.first_time != b.first_time) {
            return a.first_time < b.first_time;
        }
        return a.change.writer.key() < b.change.writer.key();
    });
    auto made = std::make_shared<ChangeLog>();
    made->changes.reserve(changes.size());
    std::vector<std::string> ids;
    for (Collected& collected : changes) {
        for (const Entry& entry : collected.change.entries) {
            ids.push_back(entry.id);
        }
        made->changes.push_back(std::move(collected.change));
    }
    made->entry_count = static_cast<std::int64_t>(ids.size());
    made->ids = ShortIds(std::move(ids));
    for (const Store::LoggedWriter& logged : logs) {
        made->writers.push_back(logged.writer);
    }
    made->progress = std::move(progress);
    return made;
}

// Changes are ordered by their first entry's time, then writer key, and by when they were first
// seen among those equal.
std::string first_time_of(const Change& change) {
    return json::string_at(change.entries.front().line, "time");
}

// The first change that doesn't come before (moment, key), or, with `after`, that comes after it.
std::vector<Change>::iterator place_of(std::vector<Change>& changes, const std::string& moment,
                                       const std::string& key, bool after) {
    return std::partition_point(changes.begin(), changes.end(), [&](const Change& change) {
        const std::string at = first_time_of(change);
        if (at != moment) {
            return at < moment;
        }
        const std::string writer = change.writer.key();
        return after ? writer <= key : writer < key;
    });
}

Change* find_change(std::vector<Change>& changes, const Writer& writer, std::int64_t number,
                    const std::string& moment) {
    const std::string key = writer.key();
    for (auto it = place_of(changes, moment, key, false);
         it != changes.end() && first_time_of(*it) == moment && it->writer.key() == key; ++it) {
        if (it->number == number) {
            return &*it;
        }
    }
    return nullptr;
}

// Takes one more line of a writer's log into the changes, as build_change_log would have.
void apply_line(ChangeLog& log, ChangeLog::Progress::Seen& seen, const Writer& writer,
                const json::Value& line) {
    if (!line.is_object()) {
        return;
    }
    if (const std::string* id = entry_id(line)) {
        const std::int64_t number = change_number(line);
        Entry entry;
        entry.id = *id;
        entry.writer = writer;
        entry.line = line;
        const auto known = seen.first_times.find(number);
        Change* existing = known == seen.first_times.end()
                               ? nullptr
                               : find_change(log.changes, writer, number, known->second);
        if (existing != nullptr) {
            existing->entries.push_back(std::move(entry));
        } else {
            Change change;
            change.writer = writer;
            change.number = number;
            const std::string moment = json::string_at(line, "time");
            const auto label = seen.labels.find(number);
            change.label =
                label != seen.labels.end() ? label->second : json::string_at(line, "command");
            change.entries.push_back(std::move(entry));
            seen.first_times[number] = moment;
            log.changes.insert(place_of(log.changes, moment, writer.key(), true),
                               std::move(change));
        }
        log.ids.add(*id);
        ++log.entry_count;
        return;
    }
    if (const std::optional<Label> label = label_of(line)) {
        seen.labels[label->change] = *label->text;
        const auto known = seen.first_times.find(label->change);
        if (known != seen.first_times.end()) {
            if (Change* change = find_change(log.changes, writer, label->change, known->second)) {
                change->label = *label->text;
            }
        }
    }
}

// Goes on from `log` with the lines the logs have added since, when they only added lines.
// False, with `log` as it was, when a log was rewritten or removed.
bool extend_change_log(ChangeLog& log, const std::vector<Store::LoggedWriter>& logs) {
    ChangeLog::Progress& progress = *log.progress;
    std::set<std::string> live;
    for (const Store::LoggedWriter& logged : logs) {
        const std::string key = logged.writer.key();
        live.insert(key);
        const auto seen = progress.writers.find(key);
        if (seen != progress.writers.end() &&
            (seen->second.epoch != logged.epoch || logged.lines->size() < seen->second.lines)) {
            return false;
        }
    }
    for (const auto& [key, seen] : progress.writers) {
        if (!live.contains(key)) {
            return false;
        }
    }
    log.writers.clear();
    for (const Store::LoggedWriter& logged : logs) {
        log.writers.push_back(logged.writer);
        ChangeLog::Progress::Seen& seen = progress.writers[logged.writer.key()];
        seen.epoch = logged.epoch;
        for (std::size_t i = seen.lines; i < logged.lines->size(); ++i) {
            apply_line(log, seen, logged.writer, (*logged.lines)[i]);
        }
        seen.lines = logged.lines->size();
    }
    return true;
}

} // namespace

Result<std::shared_ptr<const ChangeLog>> read_change_log(const Store& store) {
    auto logs = store.logs();
    if (!logs) {
        return logs.error();
    }
    const std::uint64_t version = logs.value().version;
    if (std::shared_ptr<const ChangeLog> kept = store.cached_changes(version)) {
        return kept;
    }
    // The changes the store kept are ours alone to change when nobody else holds them.
    std::shared_ptr<ChangeLog> log = store.take_changes();
    if (log == nullptr || log.use_count() != 1 || !extend_change_log(*log, logs.value().writers)) {
        log = build_change_log(logs.value().writers);
    }
    store.keep_changes(version, log);
    return std::shared_ptr<const ChangeLog>(std::move(log));
}

Result<std::vector<Change>> read_changes(const Store& store) {
    auto log = read_change_log(store);
    if (!log) {
        return log.error();
    }
    return log.value()->changes;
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

void ShortIds::add(std::string id) {
    const auto at = std::ranges::lower_bound(sorted_, id);
    if (at == sorted_.end() || *at != id) {
        sorted_.insert(at, std::move(id));
    }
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
