#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/store.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {

struct Entry {
    std::string id;
    Writer writer;
    json::Value line;
};

struct Change {
    Writer writer;
    std::string machine;
    std::int64_t number = 0;
    std::string label;
    std::vector<Entry> entries;
    [[nodiscard]] const std::string& id() const;
};

[[nodiscard]] Result<std::vector<Change>> read_changes(const Store& store);
[[nodiscard]] std::string short_id(std::string_view id, const std::vector<std::string>& all);

class ShortIds {
public:
    ShortIds() = default;
    explicit ShortIds(std::vector<std::string> ids);
    void add(std::vector<std::string> ids);
    [[nodiscard]] std::string of(std::string_view id) const;
    [[nodiscard]] std::vector<std::string_view> starting_with(std::string_view prefix) const;

private:
    std::vector<std::string> sorted_;
};

struct ChangeLog {
    std::vector<Change> changes;
    std::vector<Writer> writers;
    std::map<std::string, std::int64_t> last_n;
    std::int64_t entry_count = 0;
    ShortIds ids;
    struct Progress;
    std::shared_ptr<Progress> progress;
};

[[nodiscard]] Result<std::shared_ptr<const ChangeLog>> read_change_log(const Store& store);

}
