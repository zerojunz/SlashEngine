#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/store.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Reading a history store's logs back as changes.
namespace slash::history {

struct Entry {
    std::string id; // 64 hex
    Writer writer;
    json::Value line; // the whole log line
};

struct Change {
    Writer writer;
    std::int64_t number = 0;
    std::string label; // the last label line's text, else the first entry's command
    std::vector<Entry> entries;
    [[nodiscard]] const std::string& id() const; // the first entry's ID
};

// Every writer's changes, oldest first by their first entry's time, then writer key. A copy: for
// callers that read it once or change it, and the same cost as a copy of read_change_log's.
[[nodiscard]] Result<std::vector<Change>> read_changes(const Store& store);
// The shortest prefix of `id`, 8 digits or more, that no other ID in `all` starts with.
[[nodiscard]] std::string short_id(std::string_view id, const std::vector<std::string>& all);

// Short IDs for many IDs at once: the IDs sorted once, so each one's short form looks only at its
// neighbours and a prefix finds its IDs by binary search.
class ShortIds {
public:
    ShortIds() = default;
    explicit ShortIds(std::vector<std::string> ids);
    // Adds the IDs that aren't there, merged in once: a batch costs one pass over the IDs, not one
    // per ID added.
    void add(std::vector<std::string> ids);
    // short_id(id, ids) for the IDs given.
    [[nodiscard]] std::string of(std::string_view id) const;
    // The IDs starting with prefix, sorted.
    [[nodiscard]] std::vector<std::string_view> starting_with(std::string_view prefix) const;

private:
    std::vector<std::string> sorted_;
};

// read_changes with the short IDs of every entry's ID, kept by the store with the logs it was made
// from, so a call with nothing new written is answered from it: one stat per log, no parsing and no
// copy. It is the one parsed copy of the logs a store keeps. Shared and never changed once handed
// out; a call after logs grew goes on from the last one's changes with just the lines added (in a
// copy of them while a caller still holds them), merging those in once, so it costs what was
// written, not the whole history. A log rewritten or removed has every log read whole again.
struct ChangeLog {
    std::vector<Change> changes;
    std::vector<Writer> writers; // every writer with a log, sorted by key
    std::int64_t entry_count = 0;
    ShortIds ids; // of every entry's ID
    struct Progress;
    std::shared_ptr<Progress> progress; // how far into each log these changes go; for the store
};

[[nodiscard]] Result<std::shared_ptr<const ChangeLog>> read_change_log(const Store& store);

} // namespace slash::history
