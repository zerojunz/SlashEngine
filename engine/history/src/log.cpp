#include "slash/history/log.hpp"

#include "slash/core/assert.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace slash::history {
namespace {

struct Collected {
    Change change;
    std::string first_time;
    std::string key;
};

bool comes_before(const Collected& a, const Collected& b) {
    if (a.first_time != b.first_time) {
        return a.first_time < b.first_time;
    }
    return a.key < b.key;
}

}

const std::string& Change::id() const {
    SLASH_ASSERT(!entries.empty(), "a change has at least one entry");
    return entries.front().id;
}

struct ChangeLog::Progress {
    struct Seen {
        std::uint64_t epoch = 0;
        std::size_t lines = 0;
        std::string machine_name;
        std::map<std::int64_t, std::string> first_times;
        std::map<std::int64_t, std::string> labels;
    };
    std::map<std::string, Seen> writers;
};

namespace {

std::string resolved_machine_name(const Writer& writer, const std::string& recorded) {
    return recorded.empty() ? short_machine_name(writer.machine) : recorded;
}

void note_last_n(std::map<std::string, std::int64_t>& last_n, const std::string& key,
                 const json::Value& line) {
    const json::Value* n = line.find("n");
    if (n != nullptr && n->is_int()) {
        auto& slot = last_n[key];
        slot = std::max(slot, n->as_int());
    }
}

std::int64_t change_number(const json::Value& line) {
    const json::Value* change = line.find("change");
    return change != nullptr && change->is_int() ? change->as_int() : 0;
}

const std::string* entry_id(const json::Value& line) {
    const json::Value* id = line.find("id");
    return id != nullptr && id->is_string() && !id->as_string().empty() ? &id->as_string()
                                                                        : nullptr;
}

struct Label {
    std::int64_t change = 0;
    const std::string* text = nullptr;
};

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

std::shared_ptr<ChangeLog> build_change_log(std::vector<Store::LoggedWriter>& logs) {
    auto progress = std::make_shared<ChangeLog::Progress>();
    std::vector<Collected> changes;
    std::vector<std::string> ids;
    std::map<std::string, std::int64_t> last_n;
    for (Store::LoggedWriter& logged : logs) {
        SLASH_ASSERT(logged.start == 0, "a change log is made whole from each log's first line");
        const Writer& writer = logged.writer;
        const std::string key = writer.key();
        ChangeLog::Progress::Seen& seen = progress->writers[key];
        seen.epoch = logged.epoch;
        seen.lines = logged.lines.size();
        const std::size_t first_change = changes.size();
        std::map<std::int64_t, std::size_t> change_index;
        for (json::Value& line : logged.lines) {
            if (!line.is_object()) {
                continue;
            }
            if (seen.machine_name.empty()) {
                const std::string recorded = json::string_at(line, "machine_name");
                if (!recorded.empty()) {
                    seen.machine_name = sanitize_machine_name(recorded);
                }
            }
            if (const std::string* id = entry_id(line)) {
                note_last_n(last_n, key, line);
                const std::int64_t number = change_number(line);
                auto [it, inserted] = change_index.emplace(number, changes.size());
                if (inserted) {
                    Collected collected;
                    collected.change.writer = writer;
                    collected.change.number = number;
                    collected.first_time = json::string_at(line, "time");
                    collected.key = key;
                    seen.first_times[number] = collected.first_time;
                    changes.push_back(std::move(collected));
                }
                ids.push_back(*id);
                Entry entry;
                entry.id = *id;
                entry.writer = writer;
                entry.line = std::move(line);
                changes[it->second].change.entries.push_back(std::move(entry));
                continue;
            }
            if (const std::optional<Label> label = label_of(line)) {
                seen.labels[label->change] = *label->text;
            }
        }
        const std::string machine = resolved_machine_name(writer, seen.machine_name);
        for (std::size_t i = first_change; i < changes.size(); ++i) {
            Change& change = changes[i].change;
            change.machine = machine;
            const auto label = seen.labels.find(change.number);
            if (label != seen.labels.end()) {
                change.label = label->second;
            } else if (!change.entries.empty()) {
                change.label = json::string_at(change.entries.front().line, "command");
            }
        }
    }
    std::stable_sort(changes.begin(), changes.end(), comes_before);
    auto made = std::make_shared<ChangeLog>();
    made->changes.reserve(changes.size());
    for (Collected& collected : changes) {
        made->changes.push_back(std::move(collected.change));
    }
    made->last_n = std::move(last_n);
    made->entry_count = static_cast<std::int64_t>(ids.size());
    made->ids = ShortIds(std::move(ids));
    for (const Store::LoggedWriter& logged : logs) {
        made->writers.push_back(logged.writer);
    }
    made->progress = std::move(progress);
    return made;
}

std::string first_time_of(const Change& change) {
    return json::string_at(change.entries.front().line, "time");
}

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

struct Batch {
    std::vector<Collected> changes;
    std::vector<std::string> ids;
    std::map<std::int64_t, std::size_t> writer_changes;
};

void apply_line(ChangeLog& log, Batch& batch, ChangeLog::Progress::Seen& seen, const Writer& writer,
                const std::string& key, json::Value& line) {
    if (!line.is_object()) {
        return;
    }
    if (seen.machine_name.empty()) {
        const std::string recorded = json::string_at(line, "machine_name");
        if (!recorded.empty()) {
            const std::string clean = sanitize_machine_name(recorded);
            if (!clean.empty()) {
                seen.machine_name = clean;
                for (Collected& item : batch.changes) {
                    if (item.key == key) {
                        item.change.machine = clean;
                    }
                }
                for (Change& item : log.changes) {
                    if (item.writer == writer) {
                        item.machine = clean;
                    }
                }
            }
        }
    }
    if (const std::string* id = entry_id(line)) {
        note_last_n(log.last_n, key, line);
        const std::int64_t number = change_number(line);
        batch.ids.push_back(*id);
        ++log.entry_count;
        Entry entry;
        entry.id = *id;
        entry.writer = writer;
        if (const auto fresh = batch.writer_changes.find(number);
            fresh != batch.writer_changes.end()) {
            entry.line = std::move(line);
            batch.changes[fresh->second].change.entries.push_back(std::move(entry));
            return;
        }
        if (const auto known = seen.first_times.find(number); known != seen.first_times.end()) {
            if (Change* existing = find_change(log.changes, writer, number, known->second)) {
                entry.line = std::move(line);
                existing->entries.push_back(std::move(entry));
                return;
            }
        }
        Collected collected;
        collected.change.writer = writer;
        collected.change.machine = resolved_machine_name(writer, seen.machine_name);
        collected.change.number = number;
        collected.first_time = json::string_at(line, "time");
        collected.key = key;
        const auto label = seen.labels.find(number);
        collected.change.label =
            label != seen.labels.end() ? label->second : json::string_at(line, "command");
        entry.line = std::move(line);
        collected.change.entries.push_back(std::move(entry));
        seen.first_times[number] = collected.first_time;
        batch.writer_changes.emplace(number, batch.changes.size());
        batch.changes.push_back(std::move(collected));
        return;
    }
    if (const std::optional<Label> label = label_of(line)) {
        seen.labels[label->change] = *label->text;
        if (const auto fresh = batch.writer_changes.find(label->change);
            fresh != batch.writer_changes.end()) {
            batch.changes[fresh->second].change.label = *label->text;
            return;
        }
        if (const auto known = seen.first_times.find(label->change);
            known != seen.first_times.end()) {
            if (Change* change = find_change(log.changes, writer, label->change, known->second)) {
                change->label = *label->text;
            }
        }
    }
}

void merge_changes(std::vector<Change>& changes, std::vector<Collected>& added) {
    if (added.empty()) {
        return;
    }
    std::stable_sort(added.begin(), added.end(), comes_before);
    const auto from = place_of(changes, added.front().first_time, added.front().key, true);
    std::vector<Collected> tail;
    tail.reserve(static_cast<std::size_t>(std::distance(from, changes.end())));
    for (auto it = from; it != changes.end(); ++it) {
        Collected old;
        old.first_time = first_time_of(*it);
        old.key = it->writer.key();
        old.change = std::move(*it);
        tail.push_back(std::move(old));
    }
    changes.erase(from, changes.end());
    changes.reserve(changes.size() + tail.size() + added.size());
    std::size_t old_at = 0;
    std::size_t new_at = 0;
    while (old_at < tail.size() || new_at < added.size()) {
        const bool take_new = new_at < added.size() &&
                              (old_at == tail.size() || comes_before(added[new_at], tail[old_at]));
        Collected& taken = take_new ? added[new_at++] : tail[old_at++];
        changes.push_back(std::move(taken.change));
    }
}

bool follows(const ChangeLog& log, const std::vector<Store::LoggedWriter>& logs) {
    const ChangeLog::Progress& progress = *log.progress;
    std::size_t known = 0;
    for (const Store::LoggedWriter& logged : logs) {
        const auto seen = progress.writers.find(logged.writer.key());
        if (seen == progress.writers.end()) {
            if (logged.start != 0) {
                return false;
            }
            continue;
        }
        if (seen->second.epoch != logged.epoch || seen->second.lines != logged.start) {
            return false;
        }
        ++known;
    }
    return known == progress.writers.size();
}

void extend_change_log(ChangeLog& log, std::vector<Store::LoggedWriter>& logs) {
    ChangeLog::Progress& progress = *log.progress;
    Batch batch;
    log.writers.clear();
    for (Store::LoggedWriter& logged : logs) {
        log.writers.push_back(logged.writer);
        const std::string key = logged.writer.key();
        ChangeLog::Progress::Seen& seen = progress.writers[key];
        seen.epoch = logged.epoch;
        batch.writer_changes.clear();
        for (json::Value& line : logged.lines) {
            apply_line(log, batch, seen, logged.writer, key, line);
        }
        seen.lines = logged.start + logged.lines.size();
    }
    merge_changes(log.changes, batch.changes);
    log.ids.add(std::move(batch.ids));
}

bool from_first_lines(const std::vector<Store::LoggedWriter>& logs) {
    return std::ranges::all_of(logs,
                               [](const Store::LoggedWriter& logged) { return logged.start == 0; });
}

}

Result<std::shared_ptr<const ChangeLog>> read_change_log(const Store& store) {
    auto logs = store.logs();
    if (!logs) {
        return logs.error();
    }
    std::uint64_t version = logs.value().version;
    if (std::shared_ptr<const ChangeLog> kept = store.cached_changes(version)) {
        return kept;
    }
    std::shared_ptr<ChangeLog> log = store.take_changes();
    if (log != nullptr && follows(*log, logs.value().writers)) {
        if (log.use_count() != 1) {
            log = std::make_shared<ChangeLog>(*log);
            log->progress = std::make_shared<ChangeLog::Progress>(*log->progress);
        }
        extend_change_log(*log, logs.value().writers);
    } else if (from_first_lines(logs.value().writers)) {
        log = build_change_log(logs.value().writers);
    } else {
        auto whole = store.whole_logs();
        if (!whole) {
            return whole.error();
        }
        version = whole.value().version;
        log = build_change_log(whole.value().writers);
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

std::string short_form(std::string_view id, std::size_t shared) {
    return std::string(id.substr(0, std::min(id.size(), std::max<std::size_t>(8, shared + 1))));
}

}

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

void ShortIds::add(std::vector<std::string> ids) {
    std::ranges::sort(ids);
    const auto [first, last] = std::ranges::unique(ids);
    ids.erase(first, last);
    std::erase_if(
        ids, [this](const std::string& id) { return std::ranges::binary_search(sorted_, id); });
    std::size_t old_at = sorted_.size();
    std::size_t new_at = ids.size();
    sorted_.resize(old_at + new_at);
    std::size_t out = sorted_.size();
    while (new_at > 0) {
        if (old_at > 0 && ids[new_at - 1] < sorted_[old_at - 1]) {
            sorted_[--out] = std::move(sorted_[--old_at]);
        } else {
            sorted_[--out] = std::move(ids[--new_at]);
        }
    }
}

std::string ShortIds::of(std::string_view id) const {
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

}
