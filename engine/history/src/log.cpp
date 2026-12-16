#include "slash/history/log.hpp"

#include "slash/core/assert.hpp"

#include <algorithm>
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

std::string short_id(std::string_view id, const std::vector<std::string>& all) {
    std::size_t length = 8;
    const std::size_t limit = id.size();
    while (length < limit) {
        bool conflict = false;
        for (const std::string& other : all) {
            if (other == id) {
                continue;
            }
            if (other.size() >= length && other.compare(0, length, id.data(), length) == 0) {
                conflict = true;
                break;
            }
        }
        if (!conflict) {
            break;
        }
        ++length;
    }
    if (length > limit) {
        length = limit;
    }
    return std::string(id.substr(0, length));
}

} // namespace slash::history
