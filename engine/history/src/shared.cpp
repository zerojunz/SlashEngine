#include "slash/history/shared.hpp"

#include "paths.hpp"
#include "pointer.hpp"

#include "slash/core/sha256.hpp"
#include "slash/history/index.hpp"
#include "slash/history/log.hpp"
#include "slash/history/merge.hpp"
#include "slash/history/open_scenes.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <optional>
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
    if (const json::Value* resolved = root.find("resolved"); resolved != nullptr) {
        if (!resolved->is_object()) {
            return false;
        }
        for (const auto& [conflict, item] : resolved->as_object()) {
            LastSet parsed;
            if (!last_set_from_json(item, parsed)) {
                return false;
            }
            state.resolved.emplace(conflict, std::move(parsed));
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
    json::Object resolved;
    for (const auto& [conflict, item] : state.resolved) {
        resolved[conflict] = last_set_to_json(item);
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
    root["resolved"] = json::Value(std::move(resolved));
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

namespace {

bool covers_all(const CausalView& view, const LastSet& last) {
    if (last.view.empty()) {
        return covers(view, last);
    }
    return std::ranges::all_of(
        last.view, [&](const auto& item) { return covers(view, item.first, item.second); });
}

void merge_views(CausalView& target, const CausalView& incoming) {
    for (const auto& [writer, seq] : incoming) {
        auto& slot = target[writer];
        slot = std::max(slot, seq);
    }
}

std::string ascii_lower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool path_ignored(std::string_view path, const Settings& settings, const ApplyOptions& options) {
    std::string folder = ascii_lower(path);
    if (folder.empty() || folder.back() != '/') {
        folder += '/';
    }
    const auto under = [&](std::string_view prefix) {
        std::string normal = ascii_lower(prefix);
        if (normal.empty()) {
            return false;
        }
        if (normal.back() != '/') {
            normal += '/';
        }
        return folder.starts_with(normal);
    };
    if (std::ranges::any_of(settings.ignore, under) ||
        std::ranges::any_of(options.ignore_prefixes, under)) {
        return true;
    }
    std::string store_dir = options.store_dir_rel;
    if (store_dir.empty()) {
        store_dir = settings.dir.empty() ? std::string("history") : settings.dir;
    }
    return under(store_dir) || (!settings.dir.empty() && under(settings.dir));
}

bool parse_file_pair(const json::Value& value, std::optional<std::string>& before,
                     std::optional<std::string>& after) {
    before.reset();
    after.reset();
    if (!value.is_array() || value.size() != 2) {
        return false;
    }
    const auto read_hash = [](const json::Value& elem, std::optional<std::string>& out) -> bool {
        if (elem.is_null()) {
            out.reset();
            return true;
        }
        if (elem.is_string() && !elem.as_string().empty()) {
            out = elem.as_string();
            return true;
        }
        return false;
    };
    return read_hash(value.as_array()[0], before) && read_hash(value.as_array()[1], after);
}

std::vector<std::string> parse_resolves(const json::Value& body) {
    std::vector<std::string> out;
    const json::Value* resolves = body.find("resolves");
    if (resolves == nullptr || !resolves->is_array()) {
        return out;
    }
    out.reserve(resolves->size());
    for (const json::Value& item : resolves->as_array()) {
        if (item.is_string() && !item.as_string().empty()) {
            out.push_back(item.as_string());
        }
    }
    return out;
}

LastSet make_last_set(const CausalEntry& entry, const std::optional<std::string>& after_hash) {
    LastSet last;
    last.id = entry.id;
    last.writer = entry.writer.key();
    last.n = entry.n;
    last.time = entry.time;
    last.view = entry.view;
    last.deleted = !after_hash.has_value();
    last.object = after_hash.value_or(std::string{});
    return last;
}

std::string machine_from_writer_key(std::string_view key) {
    const std::size_t slash = key.find('/');
    return short_machine_name(slash == std::string_view::npos ? key : key.substr(0, slash));
}

Result<void> write_file_atomic(const std::string& full_path, std::string_view contents) {
    const std::string folder = parent_folder(full_path);
    if (!folder.empty()) {
        if (auto made = platform::create_directories(folder); !made) {
            return made.error();
        }
    }
    const std::string temporary = detail::join_path(folder.empty() ? std::string(".") : folder,
                                                    ".tmp-apply-" + random_hex(16));
    if (auto written = platform::write_file(temporary, contents); !written) {
        (void)platform::remove_file(temporary);
        return written.error();
    }
    if (auto moved = platform::rename_file(temporary, full_path); !moved) {
        (void)platform::remove_file(temporary);
        return moved.error();
    }
    return {};
}

bool is_scene_or_prefab(std::string_view path) {
    return path.ends_with(".scene.json") || path.ends_with(".prefab.json");
}

bool text_safe_for_json(std::string_view bytes) {
    return bytes.size() <= 4096 && bytes.find('\0') == std::string_view::npos;
}

json::Value parse_or_null(const std::optional<std::string>& compact) {
    if (!compact.has_value()) {
        return {};
    }
    auto parsed = json::parse(*compact);
    if (parsed) {
        return std::move(parsed).value();
    }
    return {*compact};
}

struct EntryMeta {
    std::string client;
    std::string machine;
};

SharedConflict build_conflict(
    std::string_view path, const MergeConflict& mc, const std::optional<std::string>& base_bytes,
    const std::optional<std::string>& mine_bytes, const std::optional<std::string>& theirs_bytes,
    const std::optional<std::string>& base_hash, const std::optional<std::string>& mine_hash,
    const std::optional<std::string>& theirs_hash, const LastSet& last, const CausalEntry& incoming,
    const std::map<std::string, EntryMeta>& entry_meta) {
    SharedConflict conflict;
    conflict.path = std::string(path);
    conflict.at = mc.at;

    const bool is_delete =
        base_bytes.has_value() && (mine_bytes.has_value() != theirs_bytes.has_value());
    if (is_delete) {
        conflict.kind = "delete";
        conflict.base = base_bytes && text_safe_for_json(*base_bytes) ? json::Value(*base_bytes)
                                                                      : json::Value();
        conflict.mine = mine_bytes && text_safe_for_json(*mine_bytes) ? json::Value(*mine_bytes)
                                                                      : json::Value();
        conflict.theirs = theirs_bytes && text_safe_for_json(*theirs_bytes)
                              ? json::Value(*theirs_bytes)
                              : json::Value();
        conflict.base_object = base_hash.value_or(std::string{});
        conflict.mine_object = mine_hash.value_or(std::string{});
        conflict.theirs_object = theirs_hash.value_or(std::string{});
    } else if (path.ends_with(".json") && (mc.at.empty() || mc.at.front() == '/')) {
        if (is_scene_or_prefab(path)) {
            conflict.kind = "field";
            if (path.ends_with(".scene.json")) {
                conflict.scene = std::string(path);
            }
            const std::vector<std::string> segments = detail::split_pointer(mc.at);
            if (segments.size() >= 4 && segments[0] == "entities" && segments[2] == "components") {
                conflict.entity = segments[1];
                conflict.component = segments[3];
                std::string ptr;
                for (std::size_t i = 4; i < segments.size(); ++i) {
                    ptr += '/';
                    ptr += json::pointer_escape(segments[i]);
                }
                conflict.pointer = std::move(ptr);
            } else {
                conflict.pointer = mc.at;
            }
        } else {
            conflict.kind = "json";
            conflict.pointer = mc.at;
        }
        conflict.base = parse_or_null(mc.base);
        conflict.mine = parse_or_null(mc.mine);
        conflict.theirs = parse_or_null(mc.theirs);
    } else if (mc.at.starts_with("lines ")) {
        conflict.kind = "text";
        conflict.base = mc.base ? json::Value(*mc.base) : json::Value();
        conflict.mine = mc.mine ? json::Value(*mc.mine) : json::Value();
        conflict.theirs = mc.theirs ? json::Value(*mc.theirs) : json::Value();
    } else {
        conflict.kind = "binary";
        conflict.base_object = base_hash.value_or(std::string{});
        conflict.mine_object = mine_hash.value_or(std::string{});
        conflict.theirs_object = theirs_hash.value_or(std::string{});
    }

    conflict.mine_entry = last.id;
    conflict.theirs_entry = incoming.id;
    conflict.mine_writer = last.writer;
    conflict.theirs_writer = incoming.writer.key();
    conflict.mine_n = last.n;
    conflict.theirs_n = incoming.n;
    if (const auto found = entry_meta.find(last.id); found != entry_meta.end()) {
        conflict.mine_client = found->second.client;
        conflict.mine_machine = found->second.machine;
    } else {
        conflict.mine_machine = machine_from_writer_key(last.writer);
    }
    conflict.theirs_client = incoming.client;
    conflict.theirs_machine = incoming.machine_name;
    conflict.mine_view = last.view;
    conflict.theirs_view = incoming.view;
    conflict.id =
        conflict_id(conflict.kind, conflict.path, conflict.scene, conflict.entity,
                    conflict.component, conflict.pointer, conflict.at, last.id, incoming.id);
    return conflict;
}

bool is_json_file(std::string_view path) {
    return path.ends_with(".json");
}

std::vector<std::string> remove_resolved_conflicts(SharedState& state, std::string_view path,
                                                   const std::vector<std::string>& resolves) {
    std::vector<std::string> resolved_pointers;
    if (resolves.empty()) {
        return resolved_pointers;
    }
    std::erase_if(state.conflicts, [&](const SharedConflict& conflict) {
        if (std::ranges::find(resolves, conflict.id) != resolves.end()) {
            const std::string ptr = !conflict.at.empty() ? conflict.at : conflict.pointer;
            if (conflict.path == path && is_json_file(path) &&
                (ptr.empty() || ptr.front() == '/')) {
                resolved_pointers.push_back(ptr);
            }
            return true;
        }
        return false;
    });
    return resolved_pointers;
}

bool has_open_conflict_on_path(const SharedState& state, std::string_view path,
                               const std::vector<std::string>& resolves) {
    return std::ranges::any_of(state.conflicts, [&](const SharedConflict& conflict) {
        if (conflict.path != path) {
            return false;
        }
        return resolves.empty() || std::ranges::find(resolves, conflict.id) == resolves.end();
    });
}

bool is_open_conflict_pointer(const SharedState& state, std::string_view path,
                              std::string_view pointer, const std::vector<std::string>& resolves) {
    return std::ranges::any_of(state.conflicts, [&](const SharedConflict& conflict) {
        if (conflict.path != path) {
            return false;
        }
        if (!resolves.empty() && std::ranges::find(resolves, conflict.id) != resolves.end()) {
            return false;
        }
        const std::string ptr = !conflict.at.empty() ? conflict.at : conflict.pointer;
        return ptr == pointer;
    });
}

void add_conflict_unique(SharedState& state, ApplyReport& report, SharedConflict conflict) {
    const bool exists = std::ranges::any_of(
        state.conflicts, [&](const SharedConflict& item) { return item.id == conflict.id; });
    if (exists) {
        return;
    }
    report.new_conflicts.push_back(conflict);
    state.conflicts.push_back(std::move(conflict));
}

void add_superseded_unique(SharedState& state, ApplyReport& report, SupersededResolution item) {
    const bool exists = std::ranges::any_of(state.superseded, [&](const SupersededResolution& cur) {
        return cur.conflict == item.conflict && cur.winner_entry == item.winner_entry &&
               cur.loser_entry == item.loser_entry;
    });
    if (exists) {
        return;
    }
    report.superseded.push_back(item);
    state.superseded.push_back(std::move(item));
}

SupersededResolution make_superseded(const std::string& cid, const std::string& winner_entry,
                                     const std::string& winner_writer,
                                     const std::string& winner_time, const std::string& loser_entry,
                                     const std::string& loser_writer,
                                     const std::string& loser_time) {
    SupersededResolution item;
    item.conflict = cid;
    item.winner_entry = winner_entry;
    item.winner_writer = winner_writer;
    item.winner_time = winner_time;
    item.loser_entry = loser_entry;
    item.loser_writer = loser_writer;
    item.loser_time = loser_time;
    return item;
}

Result<void> apply_file_bytes(const std::string& root, const std::string& rel_path,
                              const std::optional<std::string>& before_bytes,
                              const std::optional<std::string>& after_bytes,
                              const std::optional<std::string>& after_hash, FileIndex& index,
                              bool& index_dirty, ApplyReport& report,
                              const CausalEntry* source_entry = nullptr) {
    const std::string full = detail::join_path(root, rel_path);
    if (after_bytes.has_value()) {
        if (auto written = write_file_atomic(full, *after_bytes); !written) {
            return written.error();
        }
        const std::string hash = after_hash.has_value() ? *after_hash : sha256_hex(*after_bytes);
        if (const auto stamp = platform::file_stamp(full)) {
            index.set(rel_path, *stamp, hash, index.clock());
            index_dirty = true;
        }
    } else {
        if (platform::exists(full)) {
            if (auto removed = platform::remove_file(full); !removed) {
                return removed.error();
            }
        }
        if (index.files().erase(rel_path) > 0) {
            index_dirty = true;
        }
    }
    report.files_changed.push_back(rel_path);
    if (rel_path.ends_with(".scene.json")) {
        AppliedSceneEdit scene_edit;
        scene_edit.path = rel_path;
        scene_edit.before_bytes = before_bytes.value_or(std::string{});
        scene_edit.after_bytes = after_bytes.value_or(std::string{});
        scene_edit.existed_before = before_bytes.has_value();
        scene_edit.deleted = !after_bytes.has_value();
        if (source_entry != nullptr) {
            scene_edit.entry_id = source_entry->id;
            scene_edit.entry_writer = source_entry->writer.key();
            scene_edit.entry_n = source_entry->n;
            scene_edit.entry_client = source_entry->client;
            scene_edit.entry_machine = source_entry->machine_name;
            scene_edit.entry_view = source_entry->view;
        }
        report.scenes_changed.push_back(std::move(scene_edit));
    }
    return {};
}

std::string pointer_key(std::string_view path, std::string_view pointer) {
    std::string key;
    key.reserve(path.size() + 1 + pointer.size());
    key.append(path);
    key.push_back('#');
    key.append(pointer);
    return key;
}

std::optional<json::Value> parse_json_opt(const std::optional<std::string>& bytes) {
    if (!bytes.has_value()) {
        return std::nullopt;
    }
    auto parsed = json::parse(*bytes);
    if (!parsed) {
        return std::nullopt;
    }
    return std::move(parsed).value();
}

void collect_changed_pointers(const std::string& pointer, const std::optional<json::Value>& before,
                              const std::optional<json::Value>& after, bool expand_missing_before,
                              std::vector<std::string>& out) {
    if (before == after) {
        return;
    }
    if (before && after && before->is_object() && after->is_object()) {
        std::set<std::string> keys;
        for (const auto& [key, value] : before->as_object()) {
            (void)value;
            keys.insert(key);
        }
        for (const auto& [key, value] : after->as_object()) {
            (void)value;
            keys.insert(key);
        }
        for (const std::string& key : keys) {
            const json::Value* bv = before->find(key);
            const json::Value* av = after->find(key);
            std::string child = pointer;
            child.push_back('/');
            child.append(json::pointer_escape(key));
            collect_changed_pointers(
                child, bv != nullptr ? std::optional<json::Value>(*bv) : std::nullopt,
                av != nullptr ? std::optional<json::Value>(*av) : std::nullopt, false, out);
        }
        return;
    }
    if (expand_missing_before && !before && after && after->is_object() &&
        !after->as_object().empty()) {
        for (const auto& [key, value] : after->as_object()) {
            std::string child = pointer;
            child.push_back('/');
            child.append(json::pointer_escape(key));
            collect_changed_pointers(child, std::nullopt, value, true, out);
        }
        return;
    }
    out.push_back(pointer);
}

std::optional<std::string> try_get_object(const Store& store,
                                          const std::optional<std::string>& hash) {
    if (!hash.has_value()) {
        return std::nullopt;
    }
    auto fetched = store.get(*hash);
    if (!fetched) {
        return std::nullopt;
    }
    return std::move(fetched).value();
}

void erase_pointer_last_sets(SharedState& state, std::string_view path) {
    std::string prefix;
    prefix.reserve(path.size() + 1);
    prefix.append(path);
    prefix.push_back('#');
    for (auto it = state.last_set.lower_bound(prefix);
         it != state.last_set.end() && it->first.starts_with(prefix);) {
        it = state.last_set.erase(it);
    }
}

void update_pointers_from_diff(SharedState& state, std::string_view path,
                               const std::optional<std::string>& before_bytes,
                               const std::optional<std::string>& after_bytes, const LastSet& last,
                               bool merge_existing) {
    if (!is_json_file(path)) {
        return;
    }
    if (!after_bytes.has_value()) {
        erase_pointer_last_sets(state, path);
        return;
    }
    const std::optional<json::Value> before_json = parse_json_opt(before_bytes);
    const std::optional<json::Value> after_json = parse_json_opt(after_bytes);
    if (!after_json.has_value()) {
        return;
    }
    std::vector<std::string> changed;
    collect_changed_pointers(std::string{}, before_json, after_json, !before_json.has_value(),
                             changed);
    for (const std::string& ptr : changed) {
        const std::string key = pointer_key(path, ptr);
        if (!merge_existing) {
            state.last_set[key] = last;
            continue;
        }
        const auto prev_it = state.last_set.find(key);
        if (prev_it == state.last_set.end() || covers_all(last.view, prev_it->second)) {
            state.last_set[key] = last;
        } else {
            merge_views(prev_it->second.view, last.view);
        }
    }
}

const LastSet* last_set_for_pointer(const SharedState& state, std::string_view path,
                                    std::string_view pointer) {
    if (const auto exact = state.last_set.find(pointer_key(path, pointer));
        exact != state.last_set.end()) {
        return &exact->second;
    }
    if (const auto file = state.last_set.find(std::string(path)); file != state.last_set.end()) {
        return &file->second;
    }
    return nullptr;
}

void warn_once(ApplyReport& report, std::set<std::string>& warned, std::string key,
               std::string message) {
    if (warned.insert(std::move(key)).second) {
        report.warnings.push_back(std::move(message));
    }
}

void warn_skipped(ApplyReport& report, std::string_view label, std::string_view path,
                  std::string_view writer_key, std::string_view detail = {}) {
    std::string message;
    message.reserve(label.size() + path.size() + writer_key.size() + detail.size() + 16);
    message.append(label);
    message.append(" \"");
    message.append(path);
    message.append("\" from ");
    message.append(writer_key);
    if (!detail.empty()) {
        message.append(": ");
        message.append(detail);
    }
    report.warnings.push_back(std::move(message));
}

void warn_missing_object(ApplyReport& report, std::set<std::string>& warned,
                         const std::string& hash, std::string_view path,
                         std::string_view writer_key) {
    std::string key;
    key.reserve(writer_key.size() + 1 + hash.size());
    key.append(writer_key);
    key.push_back(':');
    key.append(hash);
    std::string message = "missing object ";
    message += hash;
    message += " for \"";
    message += path;
    message += "\" from ";
    message += writer_key;
    warn_once(report, warned, std::move(key), std::move(message));
}

bool fetch_object_or_defer(const Store& store, const std::optional<std::string>& hash,
                           std::string_view path, std::string_view writer_key,
                           std::optional<std::string>& out, ApplyReport& report,
                           std::set<std::string>& warned) {
    if (!hash.has_value()) {
        out.reset();
        return true;
    }
    auto fetched = store.get(*hash);
    if (!fetched) {
        warn_missing_object(report, warned, *hash, path, writer_key);
        return false;
    }
    out = std::move(fetched).value();
    return true;
}

void update_index_for_matching_disk(const std::string& root, const std::string& rel_path,
                                    const std::optional<std::string>& after_hash, FileIndex& index,
                                    bool& index_dirty) {
    if (after_hash.has_value()) {
        const std::string full = detail::join_path(root, rel_path);
        if (const auto stamp = platform::file_stamp(full)) {
            index_dirty = index.set(rel_path, *stamp, *after_hash, index.clock()) || index_dirty;
        }
    } else if (index.files().erase(rel_path) > 0) {
        index_dirty = true;
    }
}

struct ResolutionDecision {
    bool skip_file = false;
    bool override_loser = false;
};

ResolutionDecision check_resolution(SharedState& state, ApplyReport& report, const std::string& cid,
                                    const CausalEntry& entry, const std::string& writer_key,
                                    const LastSet* prev_last) {
    ResolutionDecision decision;
    const auto prev_it = state.resolved.find(cid);
    if (prev_it == state.resolved.end()) {
        return decision;
    }
    const LastSet prev = prev_it->second;
    if (covers(prev.view, writer_key, entry.n)) {
        decision.skip_file = true;
        return decision;
    }
    if (covers_all(entry.view, prev)) {
        return decision;
    }
    if (std::tie(entry.time, writer_key) > std::tie(prev.time, prev.writer)) {
        add_superseded_unique(state, report,
                              make_superseded(cid, entry.id, writer_key, entry.time, prev.id,
                                              prev.writer, prev.time));
        decision.override_loser = (prev_last != nullptr && prev_last->id == prev.id);
    } else {
        add_superseded_unique(state, report,
                              make_superseded(cid, prev.id, prev.writer, prev.time, entry.id,
                                              writer_key, entry.time));
        decision.skip_file = true;
    }
    return decision;
}

void resolve_causal_json_conflicts(std::string_view path, const CausalView& entry_view,
                                   const SharedState& state,
                                   const std::vector<std::string>& resolves, MergeResult& merged) {
    if (!is_json_file(path) || merged.conflicts.empty()) {
        return;
    }
    std::optional<json::Value> merged_json = parse_json_opt(merged.bytes);
    bool root_deleted = false;
    bool changed = false;
    std::vector<MergeConflict> remaining;
    remaining.reserve(merged.conflicts.size());
    for (MergeConflict& mc : merged.conflicts) {
        const bool is_pointer = mc.at.empty() || mc.at.front() == '/';
        const LastSet* ptr_last = is_pointer ? last_set_for_pointer(state, path, mc.at) : nullptr;
        if (!is_pointer || ptr_last == nullptr || !covers_all(entry_view, *ptr_last) ||
            is_open_conflict_pointer(state, path, mc.at, resolves)) {
            remaining.push_back(std::move(mc));
            continue;
        }
        if (mc.at.empty() && !mc.theirs.has_value()) {
            root_deleted = true;
            changed = true;
            continue;
        }
        if (!merged_json.has_value()) {
            remaining.push_back(std::move(mc));
            continue;
        }
        if (mc.theirs.has_value()) {
            auto parsed_theirs = json::parse(*mc.theirs);
            if (!parsed_theirs ||
                !detail::set_at(*merged_json, mc.at, std::move(parsed_theirs).value())) {
                remaining.push_back(std::move(mc));
                continue;
            }
        } else {
            detail::remove_at(*merged_json, mc.at);
        }
        changed = true;
    }
    if (changed) {
        if (root_deleted) {
            merged.bytes.reset();
        } else if (merged_json.has_value()) {
            merged.bytes = json::write(*merged_json, json::Style::Pretty) + "\n";
        }
    }
    merged.conflicts = std::move(remaining);
}

void apply_resolved_changes_to_merge(std::string_view path, const CausalView& entry_view,
                                     const SharedState& state,
                                     const std::vector<std::string>& resolves,
                                     const std::optional<std::string>& after_bytes,
                                     MergeResult& merged);

void block_writer(std::map<std::string, std::int64_t>& blocked, const std::string& writer_key,
                  std::int64_t n) {
    auto [slot, inserted] = blocked.emplace(writer_key, n);
    if (!inserted) {
        slot->second = std::min(slot->second, n);
    }
}

struct StateSaver {
    FileIndex& index;
    bool& index_dirty;
    const std::string& state_path;
    SharedState& state;
    bool& state_dirty;
    bool active = true;

    StateSaver(FileIndex& idx, bool& idx_dirty, const std::string& path, SharedState& st,
               bool& st_dirty)
        : index(idx), index_dirty(idx_dirty), state_path(path), state(st), state_dirty(st_dirty) {}

    ~StateSaver() {
        if (!active) {
            return;
        }
        if (index_dirty) {
            (void)index.save();
        }
        if (state_dirty) {
            (void)save_shared_state(state_path, state);
        }
    }
    StateSaver(const StateSaver&) = delete;
    StateSaver& operator=(const StateSaver&) = delete;
    StateSaver(StateSaver&&) = delete;
    StateSaver& operator=(StateSaver&&) = delete;
};

}

Result<ApplyReport> apply_shared(const std::string& project_root, const Store& store,
                                 const Settings& settings, const ApplyOptions& options) {
    ApplyReport report;
    if (settings.mode != Settings::Mode::Shared) {
        return report;
    }

    const std::string root = project_root.empty() ? std::string(".") : project_root;
    const std::string state_dir = detail::join_path(root, ".slash/history-state");
    if (auto made = platform::create_directories(state_dir); !made) {
        return made.error();
    }

    const std::string lock_path = detail::join_path(state_dir, "index.lock");
    platform::FileLock held_lock;
    if (options.blocking_lock) {
        auto locked = platform::lock_file(lock_path);
        if (!locked) {
            return locked.error();
        }
        held_lock = std::move(locked).value();
    } else {
        auto tried = platform::try_lock_file(lock_path);
        if (!tried) {
            return tried.error();
        }
        if (!tried.value().has_value()) {
            report.lock_busy = true;
            return report;
        }
        held_lock = std::move(*tried.value());
    }

    const std::string state_path = shared_state_path(root);
    bool recovered = false;
    auto loaded_state = load_shared_state(state_path, &recovered);
    if (!loaded_state) {
        return loaded_state.error();
    }
    SharedState state = std::move(loaded_state).value();
    bool state_dirty = recovered;
    if (recovered) {
        report.warnings.emplace_back("shared history state was unreadable and has been rebuilt");
    }

    FileIndex index(state_dir);
    if (platform::exists(detail::join_path(state_dir, "index.json"))) {
        auto loaded_index = FileIndex::load(state_dir);
        if (loaded_index) {
            index = std::move(loaded_index).value();
        } else {
            report.warnings.push_back("file index could not be loaded: " +
                                      loaded_index.error().message);
        }
    }
    bool index_dirty = false;
    StateSaver saver{index, index_dirty, state_path, state, state_dirty};

    auto ordered = causal_entries(store);
    if (!ordered) {
        return ordered.error();
    }

    std::map<std::string, EntryMeta> entry_meta;
    for (const CausalEntry& entry : ordered.value()) {
        entry_meta[entry.id] = EntryMeta{.client = entry.client, .machine = entry.machine_name};
    }

    const auto is_local_writer = [&](const std::string& key) {
        if (!options.own_writer.empty() && key == options.own_writer) {
            return true;
        }
        if (!options.local_machine.empty()) {
            const std::size_t slash = key.find('/');
            const std::string_view machine = slash == std::string::npos
                                                 ? std::string_view(key)
                                                 : std::string_view(key).substr(0, slash);
            if (machine == options.local_machine) {
                return true;
            }
        }
        return false;
    };

    const auto is_local_entry = [&](const CausalEntry& entry) {
        return is_local_writer(entry.writer.key());
    };

    const auto is_unapplied = [&](const CausalEntry& entry) {
        const auto found = state.applied.find(entry.writer.key());
        return found == state.applied.end() || entry.n > found->second;
    };

    for (const CausalEntry& entry : ordered.value()) {
        if (!is_local_entry(entry) || !is_unapplied(entry)) {
            continue;
        }
        const std::string writer_key = entry.writer.key();
        const std::vector<std::string> resolves = parse_resolves(entry.body);
        if (const json::Value* files = entry.body.find("files");
            files != nullptr && files->is_object()) {
            for (const auto& [path, pair] : files->as_object()) {
                if (!restore_path_problem(path).empty() || path_ignored(path, settings, options)) {
                    continue;
                }
                std::optional<std::string> before_hash;
                std::optional<std::string> after_hash;
                if (!parse_file_pair(pair, before_hash, after_hash)) {
                    continue;
                }
                const LastSet last = make_last_set(entry, after_hash);
                state.last_set[path] = last;
                if (is_json_file(path)) {
                    const std::optional<std::string> before_opt =
                        try_get_object(store, before_hash);
                    const std::optional<std::string> after_opt = try_get_object(store, after_hash);
                    if (!after_hash.has_value() || after_opt.has_value()) {
                        update_pointers_from_diff(state, path, before_opt, after_opt, last, false);
                    }
                }
                if (!resolves.empty()) {
                    state.resolved[resolves.front()] = last;
                }
                remove_resolved_conflicts(state, path, resolves);
            }
        } else if (!resolves.empty()) {
            state.resolved[resolves.front()] = make_last_set(entry, std::nullopt);
            remove_resolved_conflicts(state, "", resolves);
        }
        state.applied[writer_key] = entry.n;
        state_dirty = true;
    }

    std::map<std::string, std::int64_t> blocked_watermarks;
    std::set<std::string> warned_missing;

    const auto is_blocked = [&](const CausalEntry& entry) {
        const std::string key = entry.writer.key();
        if (const auto self = blocked_watermarks.find(key);
            self != blocked_watermarks.end() && entry.n >= self->second) {
            return true;
        }
        return std::ranges::any_of(blocked_watermarks, [&](const auto& dep) {
            return covers(entry.view, dep.first, dep.second);
        });
    };

    std::optional<std::map<std::string, std::vector<std::size_t>>> touching_by_path;
    const auto ensure_touching = [&]() -> const std::map<std::string, std::vector<std::size_t>>& {
        if (!touching_by_path.has_value()) {
            touching_by_path.emplace();
            for (std::size_t i = 0; i < ordered.value().size(); ++i) {
                const json::Value* entry_files = ordered.value()[i].body.find("files");
                if (entry_files == nullptr || !entry_files->is_object()) {
                    continue;
                }
                for (const auto& [touched_path, touched_pair] : entry_files->as_object()) {
                    (void)touched_pair;
                    (*touching_by_path)[touched_path].push_back(i);
                }
            }
        }
        return *touching_by_path;
    };
    const auto overridden_later = [&](std::size_t idx, const std::string& p,
                                      const std::string& w_key, std::int64_t n) {
        const auto& map = ensure_touching();
        const auto it = map.find(p);
        if (it == map.end()) {
            return false;
        }
        for (const std::size_t later_idx : it->second) {
            if (later_idx <= idx) {
                continue;
            }
            const CausalEntry& later = ordered.value()[later_idx];
            if (is_blocked(later) || !covers(later.view, w_key, n)) {
                continue;
            }
            const json::Value* later_files = later.body.find("files");
            if (later_files == nullptr || !later_files->is_object()) {
                continue;
            }
            const json::Value* later_pair = later_files->find(p);
            if (later_pair == nullptr) {
                continue;
            }
            std::optional<std::string> later_before;
            std::optional<std::string> later_after;
            if (!parse_file_pair(*later_pair, later_before, later_after)) {
                continue;
            }
            if (!later_after.has_value() || store.has(*later_after)) {
                return true;
            }
        }
        return false;
    };

    for (std::size_t idx = 0; idx < ordered.value().size(); ++idx) {
        const CausalEntry& entry = ordered.value()[idx];
        if (is_local_entry(entry) || !is_unapplied(entry)) {
            continue;
        }
        const std::string writer_key = entry.writer.key();
        if (is_blocked(entry)) {
            block_writer(blocked_watermarks, writer_key, entry.n);
            continue;
        }
        bool missing_dep = false;
        for (const auto& [dep_writer, dep_n] : entry.view) {
            if (dep_writer == writer_key || dep_n <= 0 || is_local_writer(dep_writer)) {
                continue;
            }
            const auto applied_it = state.applied.find(dep_writer);
            const std::int64_t applied_n =
                applied_it == state.applied.end() ? 0 : applied_it->second;
            if (dep_n > applied_n) {
                std::string key = "dep:";
                key += writer_key;
                key += ':';
                key += dep_writer;
                key += ':';
                key += std::to_string(dep_n);
                std::string message = "waiting for entry ";
                message += std::to_string(dep_n);
                message += " from ";
                message += dep_writer;
                message += " before applying ";
                message += writer_key;
                message += '#';
                message += std::to_string(entry.n);
                warn_once(report, warned_missing, std::move(key), std::move(message));
                block_writer(blocked_watermarks, writer_key, entry.n);
                missing_dep = true;
                break;
            }
        }
        if (missing_dep) {
            continue;
        }
        const std::vector<std::string> resolves = parse_resolves(entry.body);
        const json::Value* files = entry.body.find("files");
        if (files == nullptr || !files->is_object() || files->as_object().empty()) {
            if (!resolves.empty()) {
                remove_resolved_conflicts(state, "", resolves);
            }
            state.applied[writer_key] = entry.n;
            ++report.applied_entries;
            state_dirty = true;
            continue;
        }

        bool deferred = false;
        bool entry_mutated_state = false;
        for (const auto& [path, pair] : files->as_object()) {
            const std::string problem = restore_path_problem(path);
            if (!problem.empty()) {
                warn_skipped(report, "skipped unsafe path", path, writer_key, problem);
                continue;
            }
            if (path_ignored(path, settings, options)) {
                warn_skipped(report, "skipped ignored path", path, writer_key);
                continue;
            }
            std::optional<std::string> before_hash;
            std::optional<std::string> after_hash;
            if (!parse_file_pair(pair, before_hash, after_hash)) {
                warn_skipped(report, "skipped invalid file record for", path, writer_key);
                continue;
            }

            const std::string full = detail::join_path(root, path);
            std::optional<std::string> mine_bytes;
            std::optional<std::string> mine_hash;
            if (platform::exists(full)) {
                auto current = platform::read_file(full);
                if (!current) {
                    return current.error();
                }
                mine_hash = sha256_hex(current.value());
                mine_bytes = std::move(current).value();
            }

            const LastSet incoming_last = make_last_set(entry, after_hash);
            const auto prev_it = state.last_set.find(path);
            const LastSet* prev_last = prev_it == state.last_set.end() ? nullptr : &prev_it->second;

            ResolutionDecision res_decision;
            if (!resolves.empty()) {
                const std::size_t superseded_before = state.superseded.size();
                res_decision =
                    check_resolution(state, report, resolves.front(), entry, writer_key, prev_last);
                if (state.superseded.size() != superseded_before) {
                    entry_mutated_state = true;
                }
                if (res_decision.skip_file) {
                    continue;
                }
            }

            const bool already_matches =
                (!after_hash.has_value() && !mine_bytes.has_value()) ||
                (after_hash.has_value() && mine_bytes.has_value() && mine_hash == after_hash);
            if (already_matches) {
                update_index_for_matching_disk(root, path, after_hash, index, index_dirty);
                const std::vector<std::string> resolved_ptrs =
                    remove_resolved_conflicts(state, path, resolves);
                if (!resolves.empty()) {
                    state.resolved[resolves.front()] = incoming_last;
                }
                if (prev_last == nullptr || covers_all(entry.view, *prev_last) ||
                    res_decision.override_loser) {
                    state.last_set[path] = incoming_last;
                } else {
                    merge_views(prev_it->second.view, entry.view);
                }
                if (is_json_file(path)) {
                    const std::optional<std::string> before_opt =
                        try_get_object(store, before_hash);
                    update_pointers_from_diff(state, path, before_opt, mine_bytes, incoming_last,
                                              true);
                    for (const std::string& ptr : resolved_ptrs) {
                        state.last_set[pointer_key(path, ptr)] = incoming_last;
                    }
                }
                entry_mutated_state = true;
                continue;
            }

            const bool has_other_conflict =
                prev_last != nullptr && has_open_conflict_on_path(state, path, resolves);
            if ((prev_last == nullptr || covers_all(entry.view, *prev_last) ||
                 res_decision.override_loser) &&
                !has_other_conflict) {
                if (after_hash.has_value() && !store.has(*after_hash) &&
                    overridden_later(idx, path, writer_key, entry.n)) {
                    if (!resolves.empty()) {
                        (void)remove_resolved_conflicts(state, path, resolves);
                        state.resolved[resolves.front()] = incoming_last;
                    }
                    state.last_set[path] = incoming_last;
                    entry_mutated_state = true;
                    continue;
                }
                std::optional<std::string> after_bytes;
                if (!fetch_object_or_defer(store, after_hash, path, writer_key, after_bytes, report,
                                           warned_missing)) {
                    deferred = true;
                    break;
                }
                if (auto applied = apply_file_bytes(root, path, mine_bytes, after_bytes, after_hash,
                                                    index, index_dirty, report, &entry);
                    !applied) {
                    return applied.error();
                }
                const std::vector<std::string> resolved_ptrs =
                    remove_resolved_conflicts(state, path, resolves);
                if (!resolves.empty()) {
                    state.resolved[resolves.front()] = incoming_last;
                }
                state.last_set[path] = incoming_last;
                if (is_json_file(path)) {
                    const std::optional<std::string> before_opt =
                        try_get_object(store, before_hash);
                    update_pointers_from_diff(state, path, before_opt, after_bytes, incoming_last,
                                              false);
                    for (const std::string& ptr : resolved_ptrs) {
                        state.last_set[pointer_key(path, ptr)] = incoming_last;
                    }
                }
                entry_mutated_state = true;
                continue;
            }

            if (covers(prev_it->second.view, writer_key, entry.n)) {
                if (!resolves.empty()) {
                    remove_resolved_conflicts(state, path, resolves);
                    entry_mutated_state = true;
                }
                continue;
            }

            std::optional<std::string> after_bytes;
            if (!fetch_object_or_defer(store, after_hash, path, writer_key, after_bytes, report,
                                       warned_missing)) {
                deferred = true;
                break;
            }
            std::optional<std::string> before_bytes;
            if (!fetch_object_or_defer(store, before_hash, path, writer_key, before_bytes, report,
                                       warned_missing)) {
                deferred = true;
                break;
            }

            MergeResult merged = merge_files(path, before_bytes, mine_bytes, after_bytes);
            resolve_causal_json_conflicts(path, entry.view, state, resolves, merged);
            apply_resolved_changes_to_merge(path, entry.view, state, resolves, after_bytes, merged);
            const bool disk_differs = merged.bytes != mine_bytes;
            std::optional<std::string> merged_hash;
            if (merged.bytes.has_value()) {
                merged_hash = sha256_hex(*merged.bytes);
            }
            if (disk_differs) {
                if (auto applied =
                        apply_file_bytes(root, path, mine_bytes, merged.bytes, merged_hash, index,
                                         index_dirty, report, &entry);
                    !applied) {
                    return applied.error();
                }
            }

            const LastSet base_last = prev_it->second;
            std::vector<SharedConflict> new_conflicts;
            std::set<std::string> conflict_ptrs;
            if (!merged.conflicts.empty()) {
                new_conflicts.reserve(merged.conflicts.size());
                for (const MergeConflict& mc : merged.conflicts) {
                    const bool is_json_conflict =
                        is_json_file(path) && (mc.at.empty() || mc.at.front() == '/');
                    const LastSet* side_last =
                        is_json_conflict ? last_set_for_pointer(state, path, mc.at) : &base_last;
                    const LastSet& conflict_base = side_last != nullptr ? *side_last : base_last;
                    if (is_json_conflict) {
                        conflict_ptrs.insert(mc.at);
                    }
                    new_conflicts.push_back(
                        build_conflict(path, mc, before_bytes, mine_bytes, after_bytes, before_hash,
                                       mine_hash, after_hash, conflict_base, entry, entry_meta));
                }
            }

            const std::vector<std::string> resolved_ptrs =
                remove_resolved_conflicts(state, path, resolves);
            if (!resolves.empty()) {
                state.resolved[resolves.front()] = incoming_last;
            }
            merge_views(prev_it->second.view, entry.view);
            if (disk_differs) {
                prev_it->second.deleted = !merged.bytes.has_value();
                prev_it->second.object = merged_hash.value_or(std::string{});
            }
            if (is_json_file(path)) {
                if (!after_bytes.has_value()) {
                    if (merged.clean()) {
                        erase_pointer_last_sets(state, path);
                    }
                } else {
                    const std::optional<json::Value> before_json = parse_json_opt(before_bytes);
                    const std::optional<json::Value> after_json = parse_json_opt(after_bytes);
                    if (after_json.has_value()) {
                        std::vector<std::string> changed;
                        collect_changed_pointers(std::string{}, before_json, after_json,
                                                 !before_json.has_value(), changed);
                        for (const std::string& ptr : changed) {
                            const std::string key = pointer_key(path, ptr);
                            if (conflict_ptrs.contains(ptr)) {
                                auto [slot, inserted] = state.last_set.emplace(key, base_last);
                                (void)inserted;
                                merge_views(slot->second.view, entry.view);
                            } else {
                                state.last_set[key] = incoming_last;
                            }
                        }
                    }
                }
                for (const std::string& ptr : resolved_ptrs) {
                    if (!conflict_ptrs.contains(ptr)) {
                        state.last_set[pointer_key(path, ptr)] = incoming_last;
                    }
                }
            }
            for (SharedConflict& conflict : new_conflicts) {
                add_conflict_unique(state, report, std::move(conflict));
            }
            entry_mutated_state = true;
        }

        if (deferred) {
            if (entry_mutated_state) {
                state_dirty = true;
            }
            block_writer(blocked_watermarks, writer_key, entry.n);
            continue;
        }
        state.applied[writer_key] = entry.n;
        ++report.applied_entries;
        state_dirty = true;
    }

    saver.active = false;
    if (index_dirty) {
        if (auto saved = index.save(); !saved) {
            return saved.error();
        }
    }
    if (state_dirty) {
        if (auto saved = save_shared_state(state_path, state); !saved) {
            return saved.error();
        }
    }
    return report;
}

namespace {

constexpr std::size_t kMaxConflictMatches = 5;

std::string full_conflict_pointer(const SharedConflict& conflict) {
    return !conflict.at.empty() ? conflict.at : conflict.pointer;
}

bool parse_hex_prefix(std::string_view query, std::string& lowered) {
    if (query.size() < 4 || query.size() > 64) {
        return false;
    }
    lowered.clear();
    lowered.reserve(query.size());
    for (const char c : query) {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isxdigit(byte) == 0) {
            return false;
        }
        lowered.push_back(static_cast<char>(std::tolower(byte)));
    }
    return true;
}

std::optional<std::pair<std::size_t, std::size_t>> parse_line_range(std::string_view at) {
    constexpr std::string_view kPrefix = "lines ";
    if (!at.starts_with(kPrefix)) {
        return std::nullopt;
    }
    const std::string_view rest = at.substr(kPrefix.size());
    const std::size_t dash = rest.find('-');
    if (dash == std::string_view::npos || dash == 0 || dash + 1 >= rest.size()) {
        return std::nullopt;
    }
    const auto parse_num = [](std::string_view text) -> std::optional<std::size_t> {
        std::size_t value = 0;
        for (const char c : text) {
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            value = (value * 10) + static_cast<std::size_t>(c - '0');
        }
        return value;
    };
    const auto start = parse_num(rest.substr(0, dash));
    const auto end = parse_num(rest.substr(dash + 1));
    if (!start.has_value() || !end.has_value() || *start == 0) {
        return std::nullopt;
    }
    return std::pair{*start, *end};
}

std::optional<bool> entry_pointer_exists(const Store& store, const std::string& writer_key,
                                         const std::string& entry_id, const std::string& path,
                                         const std::string& pointer) {
    if (writer_key.empty() || entry_id.empty()) {
        return std::nullopt;
    }
    const std::size_t slash = writer_key.find('/');
    if (slash == std::string_view::npos) {
        return std::nullopt;
    }
    const Writer writer{writer_key.substr(0, slash), writer_key.substr(slash + 1)};
    auto lines = store.read_log(writer);
    if (!lines) {
        return std::nullopt;
    }
    for (const json::Value& line : lines.value()) {
        if (json::string_at(line, "id") != entry_id) {
            continue;
        }
        const json::Value* files = line.find("files");
        if (files == nullptr || !files->is_object()) {
            return std::nullopt;
        }
        const json::Value* pair = files->find(path);
        if (pair == nullptr) {
            return std::nullopt;
        }
        std::optional<std::string> before_hash;
        std::optional<std::string> after_hash;
        if (!parse_file_pair(*pair, before_hash, after_hash) || !after_hash.has_value()) {
            return std::nullopt;
        }
        auto bytes = store.get(*after_hash);
        if (!bytes) {
            return std::nullopt;
        }
        auto parsed = json::parse(bytes.value());
        if (!parsed) {
            return std::nullopt;
        }
        return detail::value_at(parsed.value(), pointer) != nullptr;
    }
    return std::nullopt;
}

std::vector<std::size_t> line_byte_offsets(std::string_view text) {
    std::vector<std::size_t> offsets;
    offsets.push_back(0);
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            offsets.push_back(i + 1);
        }
    }
    if (offsets.back() != text.size()) {
        offsets.push_back(text.size());
    }
    return offsets;
}

std::string replace_text_conflict(std::string_view current, const SharedConflict& conflict,
                                  const std::string& replacement) {
    const std::string mine_text = conflict.mine.is_string() ? conflict.mine.as_string() : "";
    const auto range = parse_line_range(conflict.at);
    const std::vector<std::size_t> offsets = line_byte_offsets(current);
    const std::size_t line_count = !offsets.empty() ? offsets.size() - 1 : 0;

    if (range.has_value()) {
        const std::size_t start_idx = std::min(range->first - 1, line_count);
        const std::size_t start_byte = offsets[start_idx];
        if (!mine_text.empty() && current.substr(start_byte).starts_with(mine_text)) {
            std::string out;
            out.reserve(current.size() - mine_text.size() + replacement.size());
            out.append(current.substr(0, start_byte));
            out.append(replacement);
            out.append(current.substr(start_byte + mine_text.size()));
            return out;
        }
    }

    if (!mine_text.empty()) {
        const std::size_t first = current.find(mine_text);
        if (first != std::string_view::npos &&
            current.find(mine_text, first + 1) == std::string_view::npos) {
            std::string out;
            out.reserve(current.size() - mine_text.size() + replacement.size());
            out.append(current.substr(0, first));
            out.append(replacement);
            out.append(current.substr(first + mine_text.size()));
            return out;
        }
    }

    if (range.has_value()) {
        const std::size_t start_idx = std::min(range->first - 1, line_count);
        const std::size_t end_idx =
            range->second < range->first ? start_idx : std::min(range->second, line_count);
        const std::size_t start_byte = offsets[start_idx];
        const std::size_t end_byte = offsets[end_idx];
        std::string out;
        out.reserve(current.size() - (end_byte - start_byte) + replacement.size());
        out.append(current.substr(0, start_byte));
        out.append(replacement);
        out.append(current.substr(end_byte));
        return out;
    }

    return replacement;
}

std::string extract_text_resolution_slice(std::string_view after_text,
                                          const SharedConflict& conflict) {
    const auto range = parse_line_range(conflict.at);
    const std::vector<std::size_t> offsets = line_byte_offsets(after_text);
    const std::size_t line_count = !offsets.empty() ? offsets.size() - 1 : 0;
    const std::string_view theirs_text = conflict.theirs.is_string()
                                             ? std::string_view(conflict.theirs.as_string())
                                             : std::string_view{};
    const std::string_view mine_text = conflict.mine.is_string()
                                           ? std::string_view(conflict.mine.as_string())
                                           : std::string_view{};
    if (range.has_value()) {
        const std::size_t start_idx = std::min(range->first - 1, line_count);
        const std::size_t start_byte = offsets[start_idx];
        if (!theirs_text.empty() && after_text.substr(start_byte).starts_with(theirs_text)) {
            return std::string(theirs_text);
        }
        if (!mine_text.empty() && after_text.substr(start_byte).starts_with(mine_text)) {
            return std::string(mine_text);
        }
    }
    if (!theirs_text.empty()) {
        const std::size_t pos = after_text.find(theirs_text);
        if (pos != std::string_view::npos &&
            after_text.find(theirs_text, pos + 1) == std::string_view::npos) {
            return std::string(theirs_text);
        }
    }
    if (!mine_text.empty()) {
        const std::size_t pos = after_text.find(mine_text);
        if (pos != std::string_view::npos &&
            after_text.find(mine_text, pos + 1) == std::string_view::npos) {
            return std::string(mine_text);
        }
    }
    if (range.has_value()) {
        const std::size_t start_idx = std::min(range->first - 1, line_count);
        const std::size_t end_idx =
            range->second < range->first ? start_idx : std::min(range->second, line_count);
        const std::size_t start_byte = offsets[start_idx];
        const std::size_t end_byte = offsets[end_idx];
        return std::string(after_text.substr(start_byte, end_byte - start_byte));
    }
    return std::string(!theirs_text.empty() ? theirs_text : mine_text);
}

void apply_resolved_json_to_merge(std::string_view path, const CausalView& entry_view,
                                  const SharedState& state, const LastSet* path_last,
                                  const std::vector<const SharedConflict*>& matched,
                                  const std::optional<std::string>& after_bytes,
                                  MergeResult& merged) {
    std::optional<json::Value> merged_json = parse_json_opt(merged.bytes);
    const std::optional<json::Value> after_json = parse_json_opt(after_bytes);
    const json::Value* after_doc = after_json.has_value() ? &(*after_json) : nullptr;
    json::Value* merged_doc = merged_json.has_value() ? &(*merged_json) : nullptr;
    bool changed = false;
    bool root_deleted = false;
    for (const SharedConflict* conflict : matched) {
        const std::string ptr = full_conflict_pointer(*conflict);
        const LastSet* side_last = last_set_for_pointer(state, path, ptr);
        const LastSet* effective_last = side_last != nullptr ? side_last : path_last;
        if (effective_last != nullptr &&
            !covers(entry_view, effective_last->writer, effective_last->n)) {
            continue;
        }
        if (!after_bytes.has_value()) {
            if (ptr.empty()) {
                root_deleted = true;
                changed = true;
                std::erase_if(merged.conflicts,
                              [&](const MergeConflict& mc) { return mc.at == ptr; });
            }
            continue;
        }
        if (after_doc == nullptr) {
            continue;
        }
        if (ptr.empty()) {
            merged_json = *after_doc;
            merged_doc = merged_json.has_value() ? &(*merged_json) : nullptr;
            changed = true;
        } else if (merged_doc != nullptr) {
            if (const json::Value* after_val = detail::value_at(*after_doc, ptr);
                after_val != nullptr) {
                if (detail::set_at(*merged_doc, ptr, *after_val)) {
                    changed = true;
                }
            } else {
                detail::remove_at(*merged_doc, ptr);
                changed = true;
            }
        }
        std::erase_if(merged.conflicts, [&](const MergeConflict& mc) { return mc.at == ptr; });
    }
    if (changed) {
        if (root_deleted) {
            merged.bytes.reset();
        } else if (merged_doc != nullptr) {
            merged.bytes = json::write(*merged_doc, json::Style::Pretty) + "\n";
        }
    }
}

void apply_resolved_text_to_merge(const std::vector<const SharedConflict*>& matched,
                                  std::string_view after_text, MergeResult& merged,
                                  std::string& current_text) {
    for (const SharedConflict* conflict : matched) {
        if (conflict->kind != "text") {
            continue;
        }
        std::string replacement;
        bool from_conflict = false;
        for (const MergeConflict& mc : merged.conflicts) {
            if (mc.at == conflict->at && mc.theirs.has_value()) {
                replacement = mc.theirs.value_or(std::string{});
                from_conflict = true;
                break;
            }
        }
        if (!from_conflict) {
            replacement = extract_text_resolution_slice(after_text, *conflict);
        }
        current_text = replace_text_conflict(current_text, *conflict, replacement);
        std::erase_if(merged.conflicts,
                      [&](const MergeConflict& mc) { return mc.at == conflict->at; });
    }
}

void apply_resolved_changes_to_merge(std::string_view path, const CausalView& entry_view,
                                     const SharedState& state,
                                     const std::vector<std::string>& resolves,
                                     const std::optional<std::string>& after_bytes,
                                     MergeResult& merged) {
    if (resolves.empty()) {
        return;
    }
    std::vector<const SharedConflict*> matched;
    for (const SharedConflict& conflict : state.conflicts) {
        if (conflict.path == path && std::ranges::find(resolves, conflict.id) != resolves.end()) {
            matched.push_back(&conflict);
        }
    }
    if (matched.empty()) {
        return;
    }
    const auto path_last_it = state.last_set.find(std::string(path));
    const LastSet* path_last =
        path_last_it != state.last_set.end() ? &path_last_it->second : nullptr;
    if (is_json_file(path)) {
        apply_resolved_json_to_merge(path, entry_view, state, path_last, matched, after_bytes,
                                     merged);
        return;
    }
    if (path_last != nullptr && !covers(entry_view, path_last->writer, path_last->n)) {
        return;
    }
    if (!after_bytes.has_value() || !merged.bytes.has_value()) {
        return;
    }
    std::string current_text = *merged.bytes;
    apply_resolved_text_to_merge(matched, *after_bytes, merged, current_text);
    merged.bytes = std::move(current_text);
}

void push_unique(std::vector<std::string>& out, const std::string& value) {
    if (!value.empty() && std::ranges::find(out, value) == out.end()) {
        out.push_back(value);
    }
}

}

ConflictMatch find_conflict(const SharedState& state, std::string_view query) {
    ConflictMatch result;
    std::string lowered;
    if (!parse_hex_prefix(query, lowered)) {
        result.message = "a conflict id needs at least 4 hex digits";
        return result;
    }
    std::vector<const SharedConflict*> all_matches;
    for (const SharedConflict& conflict : state.conflicts) {
        if (ascii_lower(conflict.id).starts_with(lowered)) {
            all_matches.push_back(&conflict);
        }
    }
    if (all_matches.empty()) {
        result.message = "no open conflict has an id starting with \"" + std::string(query) + "\"";
        return result;
    }
    if (all_matches.size() == 1) {
        result.found = all_matches.front();
        return result;
    }
    result.ambiguous = true;
    result.message = "\"" + std::string(query) + "\" matches " +
                     std::to_string(all_matches.size()) + " open conflicts: ";
    const std::size_t shown = std::min(all_matches.size(), kMaxConflictMatches);
    result.matches.reserve(shown);
    for (std::size_t i = 0; i < shown; ++i) {
        if (i > 0) {
            result.message += ", ";
        }
        result.message += all_matches[i]->id.substr(0, 8);
        result.matches.push_back(all_matches[i]);
    }
    if (all_matches.size() > kMaxConflictMatches) {
        result.message += ", ...";
    }
    return result;
}

Result<json::Value> apply_resolution_to_json(const json::Value& scene_doc,
                                             const SharedConflict& conflict,
                                             const ResolveChoice& choice, const Store& store) {
    const std::string ptr = full_conflict_pointer(conflict);
    json::Value doc = scene_doc;
    if (choice.mode == ResolveChoice::Mode::Mine) {
        const json::Value* current_val = detail::value_at(doc, ptr);
        const bool exists_now = current_val != nullptr;
        const bool matches_mine = (exists_now && *current_val == conflict.mine) ||
                                  (!exists_now && conflict.mine.is_null());
        if (matches_mine) {
            return doc;
        }
        if (conflict.mine.is_null()) {
            const std::optional<bool> had_key = entry_pointer_exists(
                store, conflict.mine_writer, conflict.mine_entry, conflict.path, ptr);
            if (had_key.has_value() && *had_key) {
                if (!detail::set_at(doc, ptr, json::Value())) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "cannot set value at \"" + ptr + "\"");
                }
            } else {
                detail::remove_at(doc, ptr);
            }
            return doc;
        }
        if (!detail::set_at(doc, ptr, conflict.mine)) {
            return make_error(ErrorCode::InvalidArgument, "cannot set value at \"" + ptr + "\"");
        }
        return doc;
    }
    const json::Value& chosen =
        choice.mode == ResolveChoice::Mode::Theirs ? conflict.theirs : choice.value;
    if (ptr.empty()) {
        return chosen;
    }
    if (choice.mode == ResolveChoice::Mode::Theirs && chosen.is_null()) {
        const std::optional<bool> had_key = entry_pointer_exists(
            store, conflict.theirs_writer, conflict.theirs_entry, conflict.path, ptr);
        if (had_key.has_value() && *had_key) {
            if (!detail::set_at(doc, ptr, json::Value())) {
                return make_error(ErrorCode::InvalidArgument,
                                  "cannot set value at \"" + ptr + "\"");
            }
        } else {
            detail::remove_at(doc, ptr);
        }
        return doc;
    }
    if (!detail::set_at(doc, ptr, chosen)) {
        return make_error(ErrorCode::InvalidArgument, "cannot set value at \"" + ptr + "\"");
    }
    return doc;
}

Result<ResolvePlan> plan_resolution(const std::string& project_root, const Store& store,
                                    const SharedConflict& conflict, const ResolveChoice& choice) {
    const std::string problem = restore_path_problem(conflict.path);
    if (!problem.empty()) {
        return make_error(ErrorCode::InvalidArgument, problem);
    }

    const std::string root = project_root.empty() ? std::string(".") : project_root;
    const std::string full = detail::join_path(root, conflict.path);

    ResolvePlan plan;
    plan.path = conflict.path;
    if (platform::exists(full)) {
        auto current = platform::read_file(full);
        if (!current) {
            return current.error();
        }
        plan.before_bytes = std::move(current).value();
    }

    push_unique(plan.resolves_ids, conflict.id);
    push_unique(plan.resolves_ids, conflict.mine_entry);
    push_unique(plan.resolves_ids, conflict.theirs_entry);

    std::map<std::string, std::int64_t> applied;
    if (const std::string state_file = shared_state_path(root); platform::exists(state_file)) {
        auto state = load_shared_state(state_file);
        if (state) {
            applied = std::move(state.value().applied);
        }
    }
    const auto local_machine = [&]() -> std::string {
        const std::string state_dir = detail::join_path(root, ".slash/history-state");
        if (platform::exists(detail::join_path(state_dir, "machine.json"))) {
            if (auto info = machine_info(state_dir); info && !info.value().id.empty()) {
                return info.value().id;
            }
        }
        const std::string home = platform::slash_home();
        if (!home.empty() && platform::exists(detail::join_path(home, "machine.json"))) {
            if (auto info = machine_info(home); info && !info.value().id.empty()) {
                return info.value().id;
            }
        }
        return {};
    }();
    const auto allow_seen = [&](const std::string& writer_key, std::int64_t n) {
        if (n <= 0) {
            return false;
        }
        if (!local_machine.empty()) {
            const std::size_t slash = writer_key.find('/');
            const std::string_view machine = slash == std::string::npos
                                                 ? std::string_view(writer_key)
                                                 : std::string_view(writer_key).substr(0, slash);
            if (machine == local_machine) {
                return true;
            }
        }
        const auto found = applied.find(writer_key);
        return found != applied.end() && n <= found->second;
    };
    for (const CausalView* view : {&conflict.mine_view, &conflict.theirs_view}) {
        for (const auto& [writer_key, seq] : *view) {
            if (allow_seen(writer_key, seq)) {
                auto& slot = plan.seen_override[writer_key];
                slot = std::max(slot, seq);
            }
        }
    }
    if (!conflict.mine_writer.empty() && conflict.mine_n > 0) {
        auto& slot = plan.seen_override[conflict.mine_writer];
        slot = std::max(slot, conflict.mine_n);
    }
    if (!conflict.theirs_writer.empty() && conflict.theirs_n > 0) {
        auto& slot = plan.seen_override[conflict.theirs_writer];
        slot = std::max(slot, conflict.theirs_n);
    }

    if (conflict.kind == "field" || conflict.kind == "json") {
        const std::string ptr = full_conflict_pointer(conflict);
        if (choice.mode == ResolveChoice::Mode::Mine && !plan.before_bytes.has_value()) {
            plan.content_bytes = json::write(conflict.mine, json::Style::Pretty) + "\n";
        } else if (choice.mode != ResolveChoice::Mode::Mine && ptr.empty()) {
            const json::Value& chosen =
                choice.mode == ResolveChoice::Mode::Theirs ? conflict.theirs : choice.value;
            plan.content_bytes = json::write(chosen, json::Style::Pretty) + "\n";
        } else {
            json::Value doc = json::Object{};
            if (plan.before_bytes.has_value()) {
                auto parsed = json::parse(*plan.before_bytes);
                if (!parsed) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "current file is not valid JSON: " + parsed.error().message);
                }
                doc = std::move(parsed).value();
            }
            if (choice.mode == ResolveChoice::Mode::Mine && plan.before_bytes.has_value()) {
                const json::Value* current_val = detail::value_at(doc, ptr);
                const bool exists_now = current_val != nullptr;
                const bool matches_mine = (exists_now && *current_val == conflict.mine) ||
                                          (!exists_now && conflict.mine.is_null());
                if (matches_mine) {
                    plan.content_bytes = *plan.before_bytes;
                } else {
                    auto resolved_doc = apply_resolution_to_json(doc, conflict, choice, store);
                    if (!resolved_doc) {
                        return resolved_doc.error();
                    }
                    plan.content_bytes =
                        json::write(resolved_doc.value(), json::Style::Pretty) + "\n";
                }
            } else {
                auto resolved_doc = apply_resolution_to_json(doc, conflict, choice, store);
                if (!resolved_doc) {
                    return resolved_doc.error();
                }
                plan.content_bytes = json::write(resolved_doc.value(), json::Style::Pretty) + "\n";
            }
        }
    } else if (conflict.kind == "text") {
        if (choice.mode == ResolveChoice::Mode::Mine) {
            plan.content_bytes = plan.before_bytes.value_or(std::string{});
        } else {
            if (choice.mode == ResolveChoice::Mode::Value && !choice.value.is_string()) {
                return make_error(
                    ErrorCode::InvalidArgument,
                    R"(a text conflict needs a string value; use "mine", "theirs", or a string)");
            }
            std::string replacement;
            if (choice.mode == ResolveChoice::Mode::Theirs) {
                if (conflict.theirs.is_string()) {
                    replacement = conflict.theirs.as_string();
                }
            } else {
                replacement = choice.value.as_string();
            }
            const std::string mine_text =
                conflict.mine.is_string() ? conflict.mine.as_string() : std::string{};
            if (choice.mode == ResolveChoice::Mode::Value && !replacement.empty() &&
                !replacement.ends_with('\n') && mine_text.ends_with('\n')) {
                replacement.push_back('\n');
            }
            plan.content_bytes = replace_text_conflict(plan.before_bytes.value_or(std::string{}),
                                                       conflict, replacement);
        }
    } else {
        if (choice.mode == ResolveChoice::Mode::Value) {
            return make_error(ErrorCode::InvalidArgument,
                              "cannot supply an inline value for a binary or delete conflict; use "
                              "\"mine\" or \"theirs\"");
        }
        const std::string& obj = choice.mode == ResolveChoice::Mode::Mine ? conflict.mine_object
                                                                          : conflict.theirs_object;
        if (!obj.empty()) {
            auto fetched = store.get(obj);
            if (!fetched) {
                return fetched.error();
            }
            plan.content_bytes = std::move(fetched).value();
            plan.remove_file = false;
        } else if (conflict.kind == "delete") {
            plan.remove_file = true;
            plan.content_bytes.clear();
        } else if (choice.mode == ResolveChoice::Mode::Mine && plan.before_bytes.has_value()) {
            plan.content_bytes = *plan.before_bytes;
            plan.remove_file = false;
        } else {
            return make_error(ErrorCode::NotFound,
                              "missing object for \"" + conflict.path + "\" conflict");
        }
    }

    if (!plan.remove_file) {
        plan.after_hash = sha256_hex(plan.content_bytes);
    }
    return plan;
}

Result<std::vector<SharedConflict>>
record_open_scene_conflicts(const std::string& project_root, const Settings& settings,
                            const OpenSceneConflictInput& input) {
    std::vector<SharedConflict> added;
    if (settings.mode != Settings::Mode::Shared || input.conflicts.empty()) {
        return added;
    }
    const std::string root = project_root.empty() ? std::string(".") : project_root;
    const std::string state_dir = detail::join_path(root, ".slash/history-state");
    if (auto made = platform::create_directories(state_dir); !made) {
        return made.error();
    }
    auto locked = platform::lock_file(detail::join_path(state_dir, "index.lock"));
    if (!locked) {
        return locked.error();
    }
    const std::string state_path = shared_state_path(root);
    auto loaded = load_shared_state(state_path);
    if (!loaded) {
        return loaded.error();
    }
    SharedState state = std::move(loaded).value();

    LastSet mine_last;
    if (!input.mine_entry.empty()) {
        mine_last.id = input.mine_entry;
        mine_last.writer = input.mine_writer;
        mine_last.n = input.mine_n;
        mine_last.view = input.mine_view;
    } else if (const auto found = state.last_set.find(input.scene_path);
               found != state.last_set.end()) {
        mine_last = found->second;
    }

    CausalEntry incoming;
    incoming.id = input.edit.entry_id;
    incoming.n = input.edit.entry_n;
    incoming.client = input.edit.entry_client;
    incoming.machine_name = input.edit.entry_machine;
    incoming.view = input.edit.entry_view;
    const std::size_t slash = input.edit.entry_writer.find('/');
    if (slash != std::string::npos) {
        incoming.writer = Writer{input.edit.entry_writer.substr(0, slash),
                                 input.edit.entry_writer.substr(slash + 1)};
    } else {
        incoming.writer = Writer{input.edit.entry_writer, std::string{}};
    }

    std::map<std::string, EntryMeta> entry_meta;
    if (!mine_last.id.empty()) {
        entry_meta[mine_last.id] =
            EntryMeta{.client = input.mine_client, .machine = input.mine_machine};
    }

    const std::optional<std::string> base_bytes =
        input.edit.existed_before ? std::optional<std::string>(input.edit.before_bytes)
                                  : std::nullopt;
    const std::optional<std::string> mine_bytes = input.local_bytes;
    const std::optional<std::string> theirs_bytes =
        input.edit.deleted ? std::nullopt : std::optional<std::string>(input.edit.after_bytes);
    const std::optional<std::string> base_hash =
        base_bytes.has_value() ? std::optional<std::string>(sha256_hex(*base_bytes)) : std::nullopt;
    const std::optional<std::string> mine_hash = sha256_hex(input.local_bytes);
    const std::optional<std::string> theirs_hash =
        theirs_bytes.has_value() ? std::optional<std::string>(sha256_hex(*theirs_bytes))
                                 : std::nullopt;

    bool dirty = false;
    for (const MergeConflict& mc : input.conflicts) {
        SharedConflict conflict =
            build_conflict(input.scene_path, mc, base_bytes, mine_bytes, theirs_bytes, base_hash,
                           mine_hash, theirs_hash, mine_last, incoming, entry_meta);
        if (conflict.mine_client.empty()) {
            conflict.mine_client = input.mine_client;
        }
        if (conflict.mine_machine.empty()) {
            conflict.mine_machine = input.mine_machine;
        }
        const bool exists = std::ranges::any_of(
            state.conflicts, [&](const SharedConflict& item) { return item.id == conflict.id; });
        if (exists) {
            continue;
        }
        added.push_back(conflict);
        state.conflicts.push_back(std::move(conflict));
        dirty = true;
    }
    if (dirty) {
        if (auto saved = save_shared_state(state_path, state); !saved) {
            return saved.error();
        }
    }
    return added;
}

Result<void> finish_resolution(const std::string& project_root, const Settings& settings,
                               const SharedConflict& conflict, const LastSet& resolution_last_set,
                               const std::optional<std::string>& before_bytes,
                               const std::optional<std::string>& after_bytes) {
    if (settings.mode != Settings::Mode::Shared) {
        return {};
    }
    const std::string root = project_root.empty() ? std::string(".") : project_root;
    const std::string state_dir = detail::join_path(root, ".slash/history-state");
    if (auto made = platform::create_directories(state_dir); !made) {
        return made.error();
    }
    auto locked = platform::lock_file(detail::join_path(state_dir, "index.lock"));
    if (!locked) {
        return locked.error();
    }
    const std::string state_path = shared_state_path(root);
    auto loaded = load_shared_state(state_path);
    if (!loaded) {
        return loaded.error();
    }
    SharedState state = std::move(loaded).value();
    std::erase_if(state.conflicts,
                  [&](const SharedConflict& item) { return item.id == conflict.id; });
    state.resolved[conflict.id] = resolution_last_set;
    state.last_set[conflict.path] = resolution_last_set;
    if (is_json_file(conflict.path)) {
        if (!after_bytes.has_value()) {
            erase_pointer_last_sets(state, conflict.path);
        } else {
            if (before_bytes != after_bytes) {
                update_pointers_from_diff(state, conflict.path, before_bytes, after_bytes,
                                          resolution_last_set, false);
            }
            if (conflict.kind == "field" || conflict.kind == "json") {
                state.last_set[pointer_key(conflict.path, full_conflict_pointer(conflict))] =
                    resolution_last_set;
            }
        }
    }
    return save_shared_state(state_path, state);
}

namespace {

bool is_lower_hex(std::string_view text, std::size_t expected_length) {
    return text.size() == expected_length && std::ranges::all_of(text, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

void add_if_hash(std::set<std::string>& keep, std::string_view candidate) {
    if (is_lower_hex(candidate, 64)) {
        keep.emplace(candidate);
    }
}

void collect_object_refs(const json::Value& value, std::set<std::string>& keep) {
    if (value.is_object()) {
        if (const json::Value* obj = value.find("$object"); obj != nullptr && obj->is_string()) {
            add_if_hash(keep, obj->as_string());
        }
        for (const auto& [key, child] : value.as_object()) {
            (void)key;
            collect_object_refs(child, keep);
        }
        return;
    }
    if (value.is_array()) {
        for (const json::Value& child : value.as_array()) {
            collect_object_refs(child, keep);
        }
    }
}

std::int64_t days_from_civil_utc(std::int64_t year, std::int64_t month, std::int64_t day) {
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t yoe = year - (era * 400);
    const std::int64_t doy = (((153 * (month + (month > 2 ? -3 : 9))) + 2) / 5) + day - 1;
    const std::int64_t doe = (yoe * 365) + (yoe / 4) - (yoe / 100) + doy;
    return (era * 146097) + doe - 719468;
}

std::optional<std::int64_t> parse_iso_utc_ms(std::string_view text) {
    if (text.size() < 10 || text[4] != '-' || text[7] != '-') {
        return std::nullopt;
    }
    const auto digits = [&](std::size_t at, std::size_t len) -> std::optional<std::int64_t> {
        std::int64_t value = 0;
        for (std::size_t i = at; i < at + len; ++i) {
            if (i >= text.size() || std::isdigit(static_cast<unsigned char>(text[i])) == 0) {
                return std::nullopt;
            }
            value = (value * 10) + (text[i] - '0');
        }
        return value;
    };
    const auto year = digits(0, 4);
    const auto month = digits(5, 2);
    const auto day = digits(8, 2);
    if (!year || !month || !day || *month < 1 || *month > 12 || *day < 1 || *day > 31) {
        return std::nullopt;
    }
    std::int64_t hour = 0;
    std::int64_t minute = 0;
    std::int64_t second = 0;
    std::int64_t millis = 0;
    if (text.size() > 10) {
        if (text.size() < 16 || (text[10] != 'T' && text[10] != ' ') || text[13] != ':') {
            return std::nullopt;
        }
        const auto h = digits(11, 2);
        const auto m = digits(14, 2);
        if (!h || !m || *h > 23 || *m > 59) {
            return std::nullopt;
        }
        hour = *h;
        minute = *m;
        std::size_t at = 16;
        if (at < text.size() && text[at] == ':') {
            const auto s = digits(at + 1, 2);
            if (!s || *s > 60) {
                return std::nullopt;
            }
            second = *s;
            at += 3;
        }
        if (at < text.size() && text[at] == '.') {
            const auto ms = digits(at + 1, 3);
            if (!ms) {
                return std::nullopt;
            }
            millis = *ms;
            at += 4;
        }
        if (at < text.size() && text[at] == 'Z') {
            ++at;
        }
        if (at != text.size()) {
            return std::nullopt;
        }
    }
    const std::int64_t days = days_from_civil_utc(*year, *month, *day);
    return (((days * 86400) + (hour * 3600) + (minute * 60) + second) * 1000) + millis;
}

std::string format_open_scene_refusal(const OpenScene& open, std::string_view message_tail) {
    std::string message = "session ";
    message += open.session;
    if (!open.client.empty()) {
        message += " (";
        message += open.client;
        message += ")";
    }
    message += message_tail;
    return message;
}

Result<std::optional<std::string>> fetch_required_object(const Store& store,
                                                         const std::optional<std::string>& hash,
                                                         std::string_view path) {
    if (!hash.has_value()) {
        return std::optional<std::string>{};
    }
    auto fetched = store.get(*hash);
    if (!fetched) {
        return make_error(ErrorCode::NotFound,
                          "missing object " + *hash + " for \"" + std::string(path) + "\"");
    }
    return std::optional<std::string>(std::move(fetched).value());
}

void add_replay_conflict_unique(std::vector<SharedConflict>& conflicts, SharedConflict conflict) {
    const bool exists = std::ranges::any_of(
        conflicts, [&](const SharedConflict& item) { return item.id == conflict.id; });
    if (!exists) {
        conflicts.push_back(std::move(conflict));
    }
}

bool manifest_has_stored_file_list(const json::Value& manifest) {
    const json::Value* count = manifest.find("count");
    if (count == nullptr || !count->is_int() ||
        count->as_int() <= static_cast<std::int64_t>(kInlineSnapshotFiles)) {
        return false;
    }
    const json::Value* files = manifest.find("files");
    if (files == nullptr || !files->is_object() || files->as_object().size() != 1) {
        return false;
    }
    const json::Value* obj = files->find("$object");
    return obj != nullptr && obj->is_string();
}

}

Result<FileRebuildResult> resolve_file_from_history(const std::string& project_root,
                                                    const Store& store, const Settings& settings,
                                                    std::string_view rel_path, bool dry_run) {
    const std::string problem = restore_path_problem(rel_path);
    if (!problem.empty()) {
        return make_error(ErrorCode::InvalidArgument, problem);
    }
    if (path_ignored(rel_path, settings, ApplyOptions{})) {
        return make_error(ErrorCode::InvalidArgument, "the history ignores that path");
    }

    const std::string root = project_root.empty() ? std::string(".") : project_root;
    const std::string path_str(rel_path);
    for (const OpenScene& open : open_scenes(root)) {
        if (!open.scene.empty() && open.scene == path_str) {
            return make_error(ErrorCode::Conflict,
                              "\"" + open.scene + "\" is open in " +
                                  format_open_scene_refusal(open,
                                                            "; close it there before resolving "
                                                            "it"));
        }
    }

    const std::string state_dir = detail::join_path(root, ".slash/history-state");
    std::optional<platform::FileLock> lock;
    if (!dry_run) {
        if (auto made = platform::create_directories(state_dir); !made) {
            return made.error();
        }
        auto locked = platform::lock_file(detail::join_path(state_dir, "index.lock"));
        if (!locked) {
            return locked.error();
        }
        lock.emplace(std::move(locked).value());
    }

    bool seen_in_history = false;
    std::optional<std::string> current_bytes;
    std::optional<std::string> current_hash;
    SharedState replay;

    if (store.has_snapshot("start")) {
        SnapshotInfo start_info;
        start_info.id = "start";
        auto loaded = load_snapshot(store, start_info);
        if (!loaded) {
            return loaded.error();
        }
        const json::Value* files = loaded.value().find("files");
        if (files != nullptr && files->is_object()) {
            if (const json::Value* entry = files->find(path_str);
                entry != nullptr && entry->is_string()) {
                seen_in_history = true;
                const std::string hash = entry->as_string();
                auto bytes = store.get(hash);
                if (!bytes) {
                    return make_error(ErrorCode::NotFound,
                                      "missing object " + hash + " for \"" + path_str + "\"");
                }
                current_hash = hash;
                current_bytes = std::move(bytes).value();
                LastSet start_last;
                start_last.object = hash;
                replay.last_set[path_str] = std::move(start_last);
            }
        }
    }

    auto ordered = causal_entries(store);
    if (!ordered) {
        return ordered.error();
    }

    std::map<std::string, EntryMeta> entry_meta;
    std::vector<std::size_t> touching_indices;
    for (std::size_t idx = 0; idx < ordered.value().size(); ++idx) {
        const CausalEntry& entry = ordered.value()[idx];
        entry_meta[entry.id] = EntryMeta{.client = entry.client, .machine = entry.machine_name};
        const json::Value* files = entry.body.find("files");
        if (files != nullptr && files->is_object() && files->find(path_str) != nullptr) {
            touching_indices.push_back(idx);
        }
    }
    const auto overridden_later = [&](std::size_t idx, const std::string& writer_key,
                                      std::int64_t n) {
        for (const std::size_t later_idx : touching_indices) {
            if (later_idx > idx && covers(ordered.value()[later_idx].view, writer_key, n)) {
                return true;
            }
        }
        return false;
    };

    for (std::size_t idx = 0; idx < ordered.value().size(); ++idx) {
        const CausalEntry& entry = ordered.value()[idx];
        const std::string writer_key = entry.writer.key();
        const std::vector<std::string> resolves = parse_resolves(entry.body);
        const json::Value* files = entry.body.find("files");
        const json::Value* pair =
            (files != nullptr && files->is_object()) ? files->find(path_str) : nullptr;
        if (pair == nullptr) {
            if (!resolves.empty()) {
                (void)remove_resolved_conflicts(replay, path_str, resolves);
                replay.resolved[resolves.front()] = make_last_set(entry, std::nullopt);
            }
            continue;
        }

        std::optional<std::string> before_hash;
        std::optional<std::string> after_hash;
        if (!parse_file_pair(*pair, before_hash, after_hash)) {
            continue;
        }
        seen_in_history = true;

        const LastSet incoming_last = make_last_set(entry, after_hash);
        const auto prev_it = replay.last_set.find(path_str);
        const LastSet* prev_last = prev_it == replay.last_set.end() ? nullptr : &prev_it->second;

        ResolutionDecision res_decision;
        if (!resolves.empty()) {
            ApplyReport dummy_report;
            res_decision = check_resolution(replay, dummy_report, resolves.front(), entry,
                                            writer_key, prev_last);
            if (res_decision.skip_file) {
                continue;
            }
        }

        const bool already_matches =
            (!after_hash.has_value() && !current_bytes.has_value()) ||
            (after_hash.has_value() && current_bytes.has_value() && current_hash == after_hash);
        if (already_matches) {
            const std::vector<std::string> resolved_ptrs =
                remove_resolved_conflicts(replay, path_str, resolves);
            if (!resolves.empty()) {
                replay.resolved[resolves.front()] = incoming_last;
            }
            if (prev_last == nullptr || covers_all(entry.view, *prev_last) ||
                res_decision.override_loser) {
                replay.last_set[path_str] = incoming_last;
            } else {
                merge_views(prev_it->second.view, entry.view);
            }
            if (is_json_file(path_str)) {
                const std::optional<std::string> before_opt = try_get_object(store, before_hash);
                update_pointers_from_diff(replay, path_str, before_opt, current_bytes,
                                          incoming_last, true);
                for (const std::string& ptr : resolved_ptrs) {
                    replay.last_set[pointer_key(path_str, ptr)] = incoming_last;
                }
            }
            continue;
        }

        const bool has_other_conflict =
            prev_last != nullptr && has_open_conflict_on_path(replay, path_str, resolves);
        if ((prev_last == nullptr || covers_all(entry.view, *prev_last) ||
             res_decision.override_loser) &&
            !has_other_conflict) {
            if (after_hash.has_value() && !store.has(*after_hash) &&
                overridden_later(idx, writer_key, entry.n)) {
                current_bytes.reset();
                current_hash = after_hash;
                if (!resolves.empty()) {
                    (void)remove_resolved_conflicts(replay, path_str, resolves);
                    replay.resolved[resolves.front()] = incoming_last;
                }
                replay.last_set[path_str] = incoming_last;
                continue;
            }
            auto after_bytes = fetch_required_object(store, after_hash, path_str);
            if (!after_bytes) {
                return after_bytes.error();
            }
            current_bytes = std::move(after_bytes).value();
            current_hash = after_hash;
            const std::vector<std::string> resolved_ptrs =
                remove_resolved_conflicts(replay, path_str, resolves);
            if (!resolves.empty()) {
                replay.resolved[resolves.front()] = incoming_last;
            }
            replay.last_set[path_str] = incoming_last;
            if (is_json_file(path_str)) {
                const std::optional<std::string> before_opt = try_get_object(store, before_hash);
                update_pointers_from_diff(replay, path_str, before_opt, current_bytes,
                                          incoming_last, false);
                for (const std::string& ptr : resolved_ptrs) {
                    replay.last_set[pointer_key(path_str, ptr)] = incoming_last;
                }
            }
            continue;
        }

        if (covers(prev_it->second.view, writer_key, entry.n)) {
            if (!resolves.empty()) {
                (void)remove_resolved_conflicts(replay, path_str, resolves);
            }
            continue;
        }

        auto after_bytes = fetch_required_object(store, after_hash, path_str);
        if (!after_bytes) {
            return after_bytes.error();
        }
        auto before_bytes = fetch_required_object(store, before_hash, path_str);
        if (!before_bytes) {
            return before_bytes.error();
        }

        MergeResult merged =
            merge_files(path_str, before_bytes.value(), current_bytes, after_bytes.value());
        resolve_causal_json_conflicts(path_str, entry.view, replay, resolves, merged);
        apply_resolved_changes_to_merge(path_str, entry.view, replay, resolves, after_bytes.value(),
                                        merged);
        const bool disk_differs = merged.bytes != current_bytes;
        std::optional<std::string> merged_hash;
        if (merged.bytes.has_value()) {
            merged_hash = sha256_hex(*merged.bytes);
        }

        const LastSet base_last = prev_it->second;
        std::vector<SharedConflict> new_conflicts;
        std::set<std::string> conflict_ptrs;
        if (!merged.conflicts.empty()) {
            new_conflicts.reserve(merged.conflicts.size());
            for (const MergeConflict& mc : merged.conflicts) {
                const bool is_json_conflict =
                    is_json_file(path_str) && (mc.at.empty() || mc.at.front() == '/');
                const LastSet* side_last =
                    is_json_conflict ? last_set_for_pointer(replay, path_str, mc.at) : &base_last;
                const LastSet& conflict_base = side_last != nullptr ? *side_last : base_last;
                if (is_json_conflict) {
                    conflict_ptrs.insert(mc.at);
                }
                new_conflicts.push_back(build_conflict(
                    path_str, mc, before_bytes.value(), current_bytes, after_bytes.value(),
                    before_hash, current_hash, after_hash, conflict_base, entry, entry_meta));
            }
        }

        if (disk_differs) {
            current_bytes = merged.bytes;
            current_hash = merged_hash;
        }
        const std::vector<std::string> resolved_ptrs =
            remove_resolved_conflicts(replay, path_str, resolves);
        if (!resolves.empty()) {
            replay.resolved[resolves.front()] = incoming_last;
        }
        merge_views(prev_it->second.view, entry.view);
        if (disk_differs) {
            prev_it->second.deleted = !merged.bytes.has_value();
            prev_it->second.object = merged_hash.value_or(std::string{});
        }
        if (is_json_file(path_str)) {
            if (!after_bytes.value().has_value()) {
                if (merged.clean()) {
                    erase_pointer_last_sets(replay, path_str);
                }
            } else {
                const std::optional<json::Value> before_json = parse_json_opt(before_bytes.value());
                const std::optional<json::Value> after_json = parse_json_opt(after_bytes.value());
                if (after_json.has_value()) {
                    std::vector<std::string> changed;
                    collect_changed_pointers(std::string{}, before_json, after_json,
                                             !before_json.has_value(), changed);
                    for (const std::string& ptr : changed) {
                        const std::string key = pointer_key(path_str, ptr);
                        if (conflict_ptrs.contains(ptr)) {
                            auto [slot, inserted] = replay.last_set.emplace(key, base_last);
                            (void)inserted;
                            merge_views(slot->second.view, entry.view);
                        } else {
                            replay.last_set[key] = incoming_last;
                        }
                    }
                }
            }
            for (const std::string& ptr : resolved_ptrs) {
                if (!conflict_ptrs.contains(ptr)) {
                    replay.last_set[pointer_key(path_str, ptr)] = incoming_last;
                }
            }
        }
        for (SharedConflict& conflict : new_conflicts) {
            add_replay_conflict_unique(replay.conflicts, std::move(conflict));
        }
    }

    if (!seen_in_history) {
        return make_error(ErrorCode::NotFound, "no history for \"" + path_str + "\"");
    }

    const std::string state_path = shared_state_path(root);
    if (platform::exists(state_path)) {
        auto disk_state = load_shared_state(state_path);
        if (disk_state) {
            for (const SharedConflict& conflict : disk_state.value().conflicts) {
                if (conflict.path != path_str) {
                    continue;
                }
                if (replay.resolved.contains(conflict.id)) {
                    continue;
                }
                add_replay_conflict_unique(replay.conflicts, conflict);
            }
        }
    }

    FileRebuildResult result;
    result.path = path_str;
    result.deleted = !current_bytes.has_value();
    result.dry_run = dry_run;
    if (current_bytes.has_value()) {
        result.bytes = current_bytes->size();
        result.hash = current_hash.has_value() ? *current_hash : sha256_hex(*current_bytes);
    }
    if (!replay.conflicts.empty()) {
        result.conflicts = std::move(replay.conflicts);
        return result;
    }

    if (!dry_run) {
        FileIndex index(state_dir);
        if (platform::exists(detail::join_path(state_dir, "index.json"))) {
            auto loaded_index = FileIndex::load(state_dir);
            if (loaded_index) {
                index = std::move(loaded_index).value();
            }
        }
        const std::string full = detail::join_path(root, path_str);
        if (result.deleted) {
            if (platform::exists(full)) {
                if (auto removed = platform::remove_file(full); !removed) {
                    return removed.error();
                }
            }
            (void)index.files().erase(path_str);
        } else {
            if (auto written = write_file_atomic(full, *current_bytes); !written) {
                return written.error();
            }
            if (const auto stamp = platform::file_stamp(full)) {
                index.set(path_str, *stamp, result.hash, index.clock());
            }
        }
        if (auto saved = index.save(); !saved) {
            return saved.error();
        }
    }
    return result;
}

Result<CompactResult> compact_store(const std::string& project_root, const Store& store,
                                    const Settings& settings, std::int64_t before_epoch_ms,
                                    bool dry_run) {
    if (settings.mode == Settings::Mode::Off) {
        return make_error(ErrorCode::InvalidArgument, "project history is off");
    }

    const std::string root = project_root.empty() ? std::string(".") : project_root;
    const std::vector<OpenScene> open = open_scenes(root);
    if (!open.empty()) {
        return make_error(ErrorCode::Conflict,
                          format_open_scene_refusal(open.front(),
                                                    " is running; compact once no agent is "
                                                    "working in the project"));
    }

    const std::string state_dir = detail::join_path(root, ".slash/history-state");
    if (auto made = platform::create_directories(state_dir); !made) {
        return made.error();
    }
    auto locked = platform::lock_file(detail::join_path(state_dir, "index.lock"));
    if (!locked) {
        return locked.error();
    }

    std::set<std::string> keep;

    auto manifests = store.snapshots();
    if (!manifests) {
        return manifests.error();
    }
    for (const json::Value& manifest : manifests.value()) {
        if (!manifest.is_object()) {
            continue;
        }
        if (manifest_has_stored_file_list(manifest)) {
            const std::string list_hash = json::string_at(*manifest.find("files"), "$object");
            add_if_hash(keep, list_hash);
            if (store.has(list_hash)) {
                auto list_bytes = store.get(list_hash);
                if (!list_bytes) {
                    return list_bytes.error();
                }
                auto list_json = json::parse(list_bytes.value());
                if (list_json && list_json.value().is_object()) {
                    for (const auto& [path, hash_val] : list_json.value().as_object()) {
                        (void)path;
                        if (hash_val.is_string()) {
                            add_if_hash(keep, hash_val.as_string());
                        }
                    }
                }
            }
        } else if (const json::Value* files = manifest.find("files");
                   files != nullptr && files->is_object()) {
            for (const auto& [path, hash_val] : files->as_object()) {
                (void)path;
                if (hash_val.is_string()) {
                    add_if_hash(keep, hash_val.as_string());
                }
            }
        }
        if (const json::Value* world = manifest.find("world");
            world != nullptr && world->is_object()) {
            if (const json::Value* obj = world->find("object");
                obj != nullptr && obj->is_string()) {
                add_if_hash(keep, obj->as_string());
            }
        }
        if (const json::Value* frame = manifest.find("frame");
            frame != nullptr && frame->is_object()) {
            if (const json::Value* obj = frame->find("object");
                obj != nullptr && obj->is_string()) {
                add_if_hash(keep, obj->as_string());
            }
        }
    }

    std::set<std::string> conflict_entries;
    const std::string state_path = shared_state_path(root);
    if (platform::exists(state_path)) {
        auto state = load_shared_state(state_path);
        if (!state) {
            return state.error();
        }
        for (const SharedConflict& conflict : state.value().conflicts) {
            add_if_hash(keep, conflict.base_object);
            add_if_hash(keep, conflict.mine_object);
            add_if_hash(keep, conflict.theirs_object);
            collect_object_refs(conflict.base, keep);
            collect_object_refs(conflict.mine, keep);
            collect_object_refs(conflict.theirs, keep);
            if (!conflict.mine_entry.empty()) {
                conflict_entries.insert(conflict.mine_entry);
            }
            if (!conflict.theirs_entry.empty()) {
                conflict_entries.insert(conflict.theirs_entry);
            }
        }
    }

    auto logs = store.whole_logs();
    if (!logs) {
        return logs.error();
    }
    for (const Store::LoggedWriter& logged : logs.value().writers) {
        for (const json::Value& line : logged.lines) {
            if (!line.is_object()) {
                continue;
            }
            const std::optional<std::int64_t> when =
                parse_iso_utc_ms(json::string_at(line, "time"));
            const bool is_conflict_entry = conflict_entries.contains(json::string_at(line, "id"));
            if (!is_conflict_entry && when.has_value() && *when < before_epoch_ms) {
                continue;
            }
            if (const json::Value* files = line.find("files");
                files != nullptr && files->is_object()) {
                for (const auto& [path, pair] : files->as_object()) {
                    (void)path;
                    std::optional<std::string> before_hash;
                    std::optional<std::string> after_hash;
                    if (!parse_file_pair(pair, before_hash, after_hash)) {
                        continue;
                    }
                    if (before_hash.has_value()) {
                        add_if_hash(keep, *before_hash);
                    }
                    if (after_hash.has_value()) {
                        add_if_hash(keep, *after_hash);
                    }
                }
            }
            collect_object_refs(line, keep);
        }
    }

    const std::vector<CausalEntry> ordered = causal_entries(logs.value());
    struct FileHead {
        std::string writer;
        std::int64_t n = 0;
        std::optional<std::string> before_hash;
        std::optional<std::string> after_hash;
    };
    std::map<std::string, std::vector<FileHead>> file_heads;
    for (const CausalEntry& entry : ordered) {
        const json::Value* files = entry.body.find("files");
        if (files == nullptr || !files->is_object()) {
            continue;
        }
        const std::string writer_key = entry.writer.key();
        for (const auto& [path, pair] : files->as_object()) {
            std::optional<std::string> before_hash;
            std::optional<std::string> after_hash;
            if (!parse_file_pair(pair, before_hash, after_hash)) {
                continue;
            }
            std::vector<FileHead>& heads = file_heads[path];
            std::erase_if(heads, [&](const FileHead& head) {
                return covers(entry.view, head.writer, head.n);
            });
            heads.push_back({writer_key, entry.n, std::move(before_hash), std::move(after_hash)});
        }
    }
    for (const auto& [path, heads] : file_heads) {
        (void)path;
        const bool concurrent = heads.size() > 1;
        for (const FileHead& head : heads) {
            if (head.after_hash.has_value()) {
                add_if_hash(keep, *head.after_hash);
            }
            if (concurrent && head.before_hash.has_value()) {
                add_if_hash(keep, *head.before_hash);
            }
        }
    }

    CompactResult result;
    result.dry_run = dry_run;
    const std::string objects_dir = detail::join_path(store.dir(), "objects");
    if (!platform::exists(objects_dir)) {
        return result;
    }
    auto buckets = platform::list_folder(objects_dir);
    if (!buckets) {
        return buckets.error();
    }
    for (const std::string& bucket : buckets.value().folders) {
        if (!is_lower_hex(bucket, 2)) {
            continue;
        }
        const std::string bucket_path = detail::join_path(objects_dir, bucket);
        auto entries = platform::list_folder(bucket_path);
        if (!entries) {
            return entries.error();
        }
        for (const platform::FolderListing::File& file : entries.value().files) {
            if (!is_lower_hex(file.name, 62)) {
                continue;
            }
            const std::string hash = bucket + file.name;
            if (keep.contains(hash)) {
                ++result.kept_objects;
                continue;
            }
            ++result.removed_objects;
            result.freed_bytes += static_cast<std::int64_t>(file.size);
            if (!dry_run) {
                if (auto removed = platform::remove_file(detail::join_path(bucket_path, file.name));
                    !removed) {
                    return removed.error();
                }
            }
        }
    }
    return result;
}

}
