#include "slash/history/shared.hpp"

#include "paths.hpp"

#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <cstddef>
#include <random>
#include <set>
#include <tuple>
#include <utility>

namespace slash::history {
namespace {

std::string random_hex(std::size_t digits) {
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::random_device device;
    std::string out;
    out.reserve(digits);
    while (out.size() < digits) {
        const unsigned value = device();
        for (int i = 0; i < 8 && out.size() < digits; ++i) {
            out.push_back(kHex[(value >> (i * 4)) & 0xFU]);
        }
    }
    return out;
}

std::string parent_folder(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string{} : path.substr(0, slash);
}

json::Value view_to_json(const CausalView& view) {
    json::Object out;
    for (const auto& [writer, seq] : view) {
        out[writer] = seq;
    }
    return {std::move(out)};
}

bool view_from_json(const json::Value* value, CausalView& out) {
    out.clear();
    if (value == nullptr) {
        return true;
    }
    if (!value->is_object()) {
        return false;
    }
    for (const auto& [writer, seq] : value->as_object()) {
        if (!seq.is_int()) {
            return false;
        }
        out[writer] = seq.as_int();
    }
    return true;
}

json::Value last_set_to_json(const LastSet& last) {
    json::Object out;
    out["id"] = last.id;
    out["writer"] = last.writer;
    out["n"] = last.n;
    out["time"] = last.time;
    if (!last.view.empty()) {
        out["view"] = view_to_json(last.view);
    }
    if (last.deleted) {
        out["deleted"] = true;
    }
    if (!last.object.empty()) {
        out["object"] = last.object;
    }
    return {std::move(out)};
}

bool last_set_from_json(const json::Value& value, LastSet& out) {
    if (!value.is_object()) {
        return false;
    }
    out.id = json::string_at(value, "id");
    out.writer = json::string_at(value, "writer");
    if (const json::Value* n = value.find("n"); n != nullptr) {
        if (!n->is_int()) {
            return false;
        }
        out.n = n->as_int();
    }
    out.time = json::string_at(value, "time");
    if (!view_from_json(value.find("view"), out.view)) {
        return false;
    }
    if (const json::Value* deleted = value.find("deleted"); deleted != nullptr) {
        if (!deleted->is_bool()) {
            return false;
        }
        out.deleted = deleted->as_bool();
    }
    out.object = json::string_at(value, "object");
    return true;
}

json::Value conflict_to_json(const SharedConflict& conflict) {
    json::Object out;
    out["id"] = conflict.id;
    out["kind"] = conflict.kind;
    out["path"] = conflict.path;
    out["scene"] = conflict.scene;
    out["entity"] = conflict.entity;
    out["component"] = conflict.component;
    out["pointer"] = conflict.pointer;
    out["at"] = conflict.at;
    out["base"] = conflict.base;
    out["mine"] = conflict.mine;
    out["theirs"] = conflict.theirs;
    if (!conflict.base_object.empty()) {
        out["base_object"] = conflict.base_object;
    }
    if (!conflict.mine_object.empty()) {
        out["mine_object"] = conflict.mine_object;
    }
    if (!conflict.theirs_object.empty()) {
        out["theirs_object"] = conflict.theirs_object;
    }
    out["mine_entry"] = conflict.mine_entry;
    out["theirs_entry"] = conflict.theirs_entry;
    out["mine_writer"] = conflict.mine_writer;
    out["theirs_writer"] = conflict.theirs_writer;
    out["mine_n"] = conflict.mine_n;
    out["theirs_n"] = conflict.theirs_n;
    out["mine_client"] = conflict.mine_client;
    out["theirs_client"] = conflict.theirs_client;
    out["mine_machine"] = conflict.mine_machine;
    out["theirs_machine"] = conflict.theirs_machine;
    if (!conflict.mine_view.empty()) {
        out["mine_view"] = view_to_json(conflict.mine_view);
    }
    if (!conflict.theirs_view.empty()) {
        out["theirs_view"] = view_to_json(conflict.theirs_view);
    }
    return {std::move(out)};
}

bool conflict_from_json(const json::Value& value, SharedConflict& out) {
    if (!value.is_object()) {
        return false;
    }
    out.id = json::string_at(value, "id");
    out.kind = json::string_at(value, "kind");
    out.path = json::string_at(value, "path");
    out.scene = json::string_at(value, "scene");
    out.entity = json::string_at(value, "entity");
    out.component = json::string_at(value, "component");
    out.pointer = json::string_at(value, "pointer");
    out.at = json::string_at(value, "at");
    if (const json::Value* base = value.find("base"); base != nullptr) {
        out.base = *base;
    }
    if (const json::Value* mine = value.find("mine"); mine != nullptr) {
        out.mine = *mine;
    }
    if (const json::Value* theirs = value.find("theirs"); theirs != nullptr) {
        out.theirs = *theirs;
    }
    out.base_object = json::string_at(value, "base_object");
    out.mine_object = json::string_at(value, "mine_object");
    out.theirs_object = json::string_at(value, "theirs_object");
    out.mine_entry = json::string_at(value, "mine_entry");
    out.theirs_entry = json::string_at(value, "theirs_entry");
    out.mine_writer = json::string_at(value, "mine_writer");
    out.theirs_writer = json::string_at(value, "theirs_writer");
    if (const json::Value* mine_n = value.find("mine_n"); mine_n != nullptr) {
        if (!mine_n->is_int()) {
            return false;
        }
        out.mine_n = mine_n->as_int();
    }
    if (const json::Value* theirs_n = value.find("theirs_n"); theirs_n != nullptr) {
        if (!theirs_n->is_int()) {
            return false;
        }
        out.theirs_n = theirs_n->as_int();
    }
    out.mine_client = json::string_at(value, "mine_client");
    out.theirs_client = json::string_at(value, "theirs_client");
    out.mine_machine = json::string_at(value, "mine_machine");
    out.theirs_machine = json::string_at(value, "theirs_machine");
    return view_from_json(value.find("mine_view"), out.mine_view) &&
           view_from_json(value.find("theirs_view"), out.theirs_view);
}

json::Value superseded_to_json(const SupersededResolution& item) {
    json::Object out;
    out["conflict"] = item.conflict;
    out["winner_entry"] = item.winner_entry;
    out["winner_writer"] = item.winner_writer;
    out["winner_time"] = item.winner_time;
    out["loser_entry"] = item.loser_entry;
    out["loser_writer"] = item.loser_writer;
    out["loser_time"] = item.loser_time;
    return {std::move(out)};
}

bool superseded_from_json(const json::Value& value, SupersededResolution& out) {
    if (!value.is_object()) {
        return false;
    }
    out.conflict = json::string_at(value, "conflict");
    out.winner_entry = json::string_at(value, "winner_entry");
    out.winner_writer = json::string_at(value, "winner_writer");
    out.winner_time = json::string_at(value, "winner_time");
    out.loser_entry = json::string_at(value, "loser_entry");
    out.loser_writer = json::string_at(value, "loser_writer");
    out.loser_time = json::string_at(value, "loser_time");
    return true;
}

bool parse_shared_state(const json::Value& root, SharedState& state) {
    if (!root.is_object()) {
        return false;
    }
    if (const json::Value* applied = root.find("applied"); applied != nullptr) {
        if (!view_from_json(applied, state.applied)) {
            return false;
        }
    }
    if (const json::Value* last_set = root.find("last_set"); last_set != nullptr) {
        if (!last_set->is_object()) {
            return false;
        }
        for (const auto& [resource, item] : last_set->as_object()) {
            LastSet parsed;
            if (!last_set_from_json(item, parsed)) {
                return false;
            }
            state.last_set.emplace(resource, std::move(parsed));
        }
    }
    if (const json::Value* conflicts = root.find("conflicts"); conflicts != nullptr) {
        if (!conflicts->is_array()) {
            return false;
        }
        state.conflicts.reserve(conflicts->size());
        for (const json::Value& item : conflicts->as_array()) {
            SharedConflict parsed;
            if (!conflict_from_json(item, parsed)) {
                return false;
            }
            state.conflicts.push_back(std::move(parsed));
        }
    }
    if (const json::Value* superseded = root.find("superseded"); superseded != nullptr) {
        if (!superseded->is_array()) {
            return false;
        }
        state.superseded.reserve(superseded->size());
        for (const json::Value& item : superseded->as_array()) {
            SupersededResolution parsed;
            if (!superseded_from_json(item, parsed)) {
                return false;
            }
            state.superseded.push_back(std::move(parsed));
        }
    }
    return true;
}

struct WriterEntryRef {
    std::int64_t n = 0;
    std::size_t index = 0;
};

struct OrderKey {
    std::string time;
    std::string writer_key;
    std::int64_t n = 0;
    std::size_t index = 0;

    bool operator<(const OrderKey& other) const {
        return std::tie(time, writer_key, n, index) <
               std::tie(other.time, other.writer_key, other.n, other.index);
    }
};

}

std::string shared_state_path(const std::string& project_root) {
    return detail::join_path(project_root.empty() ? std::string(".") : project_root,
                             ".slash/history-state/shared.json");
}

Result<SharedState> load_shared_state(const std::string& path, bool* recovered) {
    if (recovered != nullptr) {
        *recovered = false;
    }
    if (!platform::exists(path)) {
        return SharedState{};
    }
    auto text = platform::read_file(path);
    if (!text) {
        return text.error();
    }
    auto parsed = json::parse(text.value());
    if (!parsed) {
        if (recovered != nullptr) {
            *recovered = true;
        }
        return SharedState{};
    }
    SharedState state;
    if (!parse_shared_state(parsed.value(), state)) {
        if (recovered != nullptr) {
            *recovered = true;
        }
        return SharedState{};
    }
    return state;
}

Result<void> save_shared_state(const std::string& path, const SharedState& state) {
    json::Object applied;
    for (const auto& [writer, seq] : state.applied) {
        applied[writer] = seq;
    }
    json::Object last_set;
    for (const auto& [resource, item] : state.last_set) {
        last_set[resource] = last_set_to_json(item);
    }
    json::Array conflicts;
    conflicts.reserve(state.conflicts.size());
    for (const SharedConflict& item : state.conflicts) {
        conflicts.push_back(conflict_to_json(item));
    }
    json::Array superseded;
    superseded.reserve(state.superseded.size());
    for (const SupersededResolution& item : state.superseded) {
        superseded.push_back(superseded_to_json(item));
    }
    json::Object root;
    root["applied"] = json::Value(std::move(applied));
    root["last_set"] = json::Value(std::move(last_set));
    root["conflicts"] = json::Value(std::move(conflicts));
    root["superseded"] = json::Value(std::move(superseded));

    const std::string folder = parent_folder(path);
    if (!folder.empty()) {
        if (auto made = platform::create_directories(folder); !made) {
            return made.error();
        }
    }
    const std::string temporary = detail::join_path(folder.empty() ? std::string(".") : folder,
                                                    ".tmp-shared-" + random_hex(16));
    const std::string payload =
        json::write(json::Value(std::move(root)), json::Style::Compact) + "\n";
    if (auto written = platform::write_file(temporary, payload); !written) {
        (void)platform::remove_file(temporary);
        return written.error();
    }
    if (auto moved = platform::rename_file(temporary, path); !moved) {
        (void)platform::remove_file(temporary);
        return moved.error();
    }
    return {};
}

std::string conflict_id(std::string_view kind, std::string_view path, std::string_view scene,
                        std::string_view entity, std::string_view component,
                        std::string_view pointer, std::string_view at,
                        std::string_view side_a_entry, std::string_view side_b_entry) {
    const std::string_view first = side_a_entry <= side_b_entry ? side_a_entry : side_b_entry;
    const std::string_view second = side_a_entry <= side_b_entry ? side_b_entry : side_a_entry;
    json::Object canonical;
    canonical["at"] = std::string(at);
    canonical["component"] = std::string(component);
    canonical["entries"] = json::Array{std::string(first), std::string(second)};
    canonical["entity"] = std::string(entity);
    canonical["kind"] = std::string(kind);
    canonical["path"] = std::string(path);
    canonical["pointer"] = std::string(pointer);
    canonical["scene"] = std::string(scene);
    return sha256_hex(json::write(json::Value(std::move(canonical)), json::Style::Compact));
}

std::vector<CausalEntry> causal_entries(const Store::Logs& logs) {
    std::vector<CausalEntry> entries;
    std::map<std::string, std::vector<WriterEntryRef>> by_writer;

    for (const Store::LoggedWriter& logged : logs.writers) {
        const std::string self_key = logged.writer.key();
        struct RawItem {
            std::int64_t n = 0;
            std::size_t order = 0;
            const json::Value* line = nullptr;
        };
        std::vector<RawItem> raw;
        raw.reserve(logged.lines.size());
        std::string machine_name;
        for (std::size_t i = 0; i < logged.lines.size(); ++i) {
            const json::Value& line = logged.lines[i];
            if (!line.is_object()) {
                continue;
            }
            const json::Value* id = line.find("id");
            const json::Value* n = line.find("n");
            if (id == nullptr || !id->is_string() || id->as_string().empty() || n == nullptr ||
                !n->is_int()) {
                continue;
            }
            if (machine_name.empty()) {
                const std::string found = json::string_at(line, "machine_name");
                if (!found.empty()) {
                    machine_name = sanitize_machine_name(found);
                }
            }
            raw.push_back(RawItem{.n = n->as_int(), .order = i, .line = &line});
        }
        std::ranges::sort(raw, [](const RawItem& a, const RawItem& b) {
            return std::tie(a.n, a.order) < std::tie(b.n, b.order);
        });
        if (machine_name.empty()) {
            machine_name = short_machine_name(logged.writer.machine);
        }

        CausalView running_view;
        auto& refs = by_writer[self_key];
        refs.reserve(raw.size());
        for (const RawItem& item : raw) {
            const json::Value& line = *item.line;
            if (const json::Value* seen = line.find("seen"); seen != nullptr && seen->is_object()) {
                for (const auto& [writer_key, seq] : seen->as_object()) {
                    if (seq.is_int() && seq.as_int() > 0) {
                        auto& slot = running_view[writer_key];
                        slot = std::max(slot, seq.as_int());
                    }
                }
            }
            auto& self_slot = running_view[self_key];
            self_slot = std::max(self_slot, item.n);

            const std::size_t index = entries.size();
            CausalEntry entry;
            entry.writer = logged.writer;
            entry.n = item.n;
            entry.id = json::string_at(line, "id");
            entry.time = json::string_at(line, "time");
            entry.client = json::string_at(line, "client");
            entry.machine_name = machine_name;
            entry.view = running_view;
            entry.body = line;
            entries.push_back(std::move(entry));
            refs.push_back(WriterEntryRef{.n = item.n, .index = index});
        }
    }

    const std::size_t count = entries.size();
    std::vector<std::size_t> indegree(count, 0);
    std::vector<std::vector<std::size_t>> dependents(count);
    const auto add_edge = [&](std::size_t from, std::size_t to) {
        if (from == to) {
            return;
        }
        dependents[from].push_back(to);
        ++indegree[to];
    };

    for (const auto& [writer_key, refs] : by_writer) {
        for (std::size_t i = 1; i < refs.size(); ++i) {
            add_edge(refs[i - 1].index, refs[i].index);
        }
    }

    for (std::size_t i = 0; i < count; ++i) {
        const std::string self_key = entries[i].writer.key();
        for (const auto& [dep_writer, req_n] : entries[i].view) {
            if (dep_writer == self_key) {
                continue;
            }
            const auto found = by_writer.find(dep_writer);
            if (found == by_writer.end() || found->second.empty()) {
                continue;
            }
            const auto& refs = found->second;
            const auto upper = std::ranges::upper_bound(refs, req_n, {}, &WriterEntryRef::n);
            if (upper == refs.begin()) {
                continue;
            }
            add_edge(std::prev(upper)->index, i);
        }
    }

    const auto key_of = [&](std::size_t index) -> OrderKey {
        return OrderKey{.time = entries[index].time,
                        .writer_key = entries[index].writer.key(),
                        .n = entries[index].n,
                        .index = index};
    };

    std::set<OrderKey> ready;
    for (std::size_t i = 0; i < count; ++i) {
        if (indegree[i] == 0) {
            ready.insert(key_of(i));
        }
    }

    std::vector<bool> emitted(count, false);
    std::vector<CausalEntry> ordered;
    ordered.reserve(count);
    while (ordered.size() < count) {
        std::size_t next = 0;
        if (!ready.empty()) {
            next = ready.begin()->index;
            ready.erase(ready.begin());
        } else {
            bool found = false;
            OrderKey best;
            for (std::size_t i = 0; i < count; ++i) {
                if (emitted[i]) {
                    continue;
                }
                OrderKey candidate = key_of(i);
                if (!found || candidate < best) {
                    found = true;
                    best = std::move(candidate);
                    next = i;
                }
            }
        }
        if (emitted[next]) {
            continue;
        }
        emitted[next] = true;
        ordered.push_back(std::move(entries[next]));
        for (const std::size_t dep : dependents[next]) {
            if (emitted[dep]) {
                continue;
            }
            if (indegree[dep] > 0) {
                --indegree[dep];
                if (indegree[dep] == 0) {
                    ready.insert(key_of(dep));
                }
            }
        }
    }
    return ordered;
}

Result<std::vector<CausalEntry>> causal_entries(const Store& store) {
    auto logs = store.whole_logs();
    if (!logs) {
        return logs.error();
    }
    return causal_entries(logs.value());
}

bool covers(const CausalView& view, const std::string& writer_key, std::int64_t n) {
    const auto it = view.find(writer_key);
    return it != view.end() && it->second >= n;
}

bool covers(const CausalView& view, const LastSet& last) {
    return last.writer.empty() || covers(view, last.writer, last.n);
}

}
