#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/store.hpp"

#include <cstdint>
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

// Every writer's changes, oldest first by their first entry's time, then writer key.
[[nodiscard]] Result<std::vector<Change>> read_changes(const Store& store);
// The shortest prefix of `id`, 8 digits or more, that no other ID in `all` starts with.
[[nodiscard]] std::string short_id(std::string_view id, const std::vector<std::string>& all);

// Short IDs for many IDs at once: the IDs sorted once, so each one's short form looks only at its
// neighbours and a prefix finds its IDs by binary search.
class ShortIds {
public:
    explicit ShortIds(std::vector<std::string> ids);
    // short_id(id, ids) for the IDs given.
    [[nodiscard]] std::string of(std::string_view id) const;
    // The IDs starting with prefix, sorted.
    [[nodiscard]] std::vector<std::string_view> starting_with(std::string_view prefix) const;

private:
    std::vector<std::string> sorted_;
};

} // namespace slash::history
