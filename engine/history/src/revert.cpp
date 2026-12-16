#include "slash/history/revert.hpp"

#include "pointer.hpp"

#include "slash/core/sha256.hpp"
#include "slash/history/merge.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::history {
namespace {

// A value with object references resolved; `missing` is the first missing object's hash.
struct Loaded {
    json::Value value;
    std::optional<std::string> missing;
};

Result<Loaded> resolve_value(const Store& store, const json::Value& value) {
    if (value.is_object()) {
        const json::Object& object = value.as_object();
        if (object.size() == 1) {
            const auto found = object.find("$object");
            if (found != object.end() && found->second.is_string()) {
                const std::string& hash = found->second.as_string();
                if (!store.has(hash)) {
                    return Loaded{json::Value(), hash};
                }
                auto stored = store.get(hash);
                if (!stored) {
                    return stored.error();
                }
                auto parsed = json::parse(stored.value());
                if (!parsed) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "history object " + hash +
                                          " is not JSON: " + parsed.error().message);
                }
                return Loaded{std::move(parsed).value(), std::nullopt};
            }
        }
        json::Object out;
        for (const auto& [key, item] : object) {
            auto loaded = resolve_value(store, item);
            if (!loaded) {
                return loaded.error();
            }
            if (loaded.value().missing.has_value()) {
                return Loaded{json::Value(), loaded.value().missing};
            }
            out[key] = std::move(loaded).value().value;
        }
        return Loaded{json::Value(std::move(out)), std::nullopt};
    }
    if (value.is_array()) {
        json::Array out;
        for (const json::Value& item : value.as_array()) {
            auto loaded = resolve_value(store, item);
            if (!loaded) {
                return loaded.error();
            }
            if (loaded.value().missing.has_value()) {
                return Loaded{json::Value(), loaded.value().missing};
            }
            out.push_back(std::move(loaded).value().value);
        }
        return Loaded{json::Value(std::move(out)), std::nullopt};
    }
    return Loaded{value, std::nullopt};
}

struct ParsedEntry {
    const Entry* entry = nullptr;
    std::string id;
    std::string client;
    std::string label;
    std::string scene;
    const json::Value* changed = nullptr;
    const json::Value* added = nullptr;
    const json::Value* removed = nullptr;
    const json::Value* files = nullptr;
    bool restores = false; // a history.restore: its scene file edits may be more than saves
};

const json::Value* object_member(const json::Value* object, std::string_view key) {
    if (object == nullptr) {
        return nullptr;
    }
    const json::Value* value = object->find(key);
    return value != nullptr && value->is_object() ? value : nullptr;
}

ParsedEntry parse_entry(const Entry& entry, std::string label) {
    ParsedEntry parsed;
    parsed.entry = &entry;
    parsed.id = entry.id;
    parsed.client = json::string_at(entry.line, "client");
    parsed.label = std::move(label);
    const json::Value* world = entry.line.find("world");
    if (world != nullptr && world->is_object()) {
        parsed.scene = json::string_at(*world, "scene");
        parsed.changed = object_member(world, "changed");
        parsed.added = object_member(world, "added");
        parsed.removed = object_member(world, "removed");
    }
    parsed.files = object_member(&entry.line, "files");
    parsed.restores = entry.line.find("restores") != nullptr;
    return parsed;
}

bool pointers_overlap(std::string_view a, std::string_view b) {
    if (a.empty() || b.empty() || a == b) {
        return true;
    }
    const auto at_boundary = [](std::string_view prefix, std::string_view whole) {
        return whole.size() > prefix.size() && whole.starts_with(prefix) &&
               whole[prefix.size()] == '/';
    };
    return at_boundary(a, b) || at_boundary(b, a);
}

bool touches_world(const ParsedEntry& entry, std::string_view scene, std::string_view entity,
                   std::string_view component, std::string_view pointer, bool whole_entity) {
    if (entry.scene != scene) {
        return false;
    }
    if (entry.added != nullptr && entry.added->find(entity) != nullptr) {
        return true;
    }
    if (entry.removed != nullptr && entry.removed->find(entity) != nullptr) {
        return true;
    }
    if (entry.changed == nullptr) {
        return false;
    }
    const json::Value* entity_changes = entry.changed->find(entity);
    if (entity_changes == nullptr || !entity_changes->is_object()) {
        return false;
    }
    if (whole_entity) {
        return true;
    }
    for (const auto& [name, pointers] : entity_changes->as_object()) {
        if (name != component) {
            continue;
        }
        if (!pointers.is_object()) {
            return true;
        }
        for (const auto& [other, change] : pointers.as_object()) {
            (void)change;
            if (pointers_overlap(pointer, other)) {
                return true;
            }
        }
    }
    return false;
}

bool touches_file(const ParsedEntry& entry, std::string_view path) {
    return entry.files != nullptr && entry.files->find(path) != nullptr;
}

bool edits_world_of(const ParsedEntry& entry) {
    return (entry.changed != nullptr && !entry.changed->as_object().empty()) ||
           (entry.added != nullptr && !entry.added->as_object().empty()) ||
           (entry.removed != nullptr && !entry.removed->as_object().empty());
}

// Whether the entry changed the scene's world, or wrote its file other than as a save: an outside
// edit, or a restore, which put the file back apart from the world.
bool changes_scene(const ParsedEntry& entry, std::string_view scene) {
    if (entry.scene == scene && edits_world_of(entry)) {
        return true;
    }
    return (entry.client == "outside" || entry.restores) && touches_file(entry, scene);
}

// Whether the entity (and, for a field below it, the object holding the field) exists now.
bool holder_exists(const json::Value& root, std::string_view entity_base, std::string_view pointer,
                   std::string_view target_pointer) {
    const json::Value* entity = detail::value_at(root, entity_base);
    if (entity == nullptr || !entity->is_object()) {
        return false;
    }
    if (pointer.empty()) {
        return true;
    }
    const std::size_t slash = target_pointer.rfind('/');
    if (slash == std::string_view::npos) {
        return false;
    }
    const json::Value* holder = detail::value_at(root, target_pointer.substr(0, slash));
    return holder != nullptr && holder->is_object();
}

struct LaterQuery {
    enum class Kind : std::uint8_t { World, File, Scene };
    Kind kind = Kind::World;
    std::string scene;
    std::string entity;
    std::string component;
    std::string pointer;
    std::string path;
    bool whole_entity = false;
};

std::vector<LaterEntry> later_entries(const std::vector<ParsedEntry>& ordered, std::size_t index,
                                      const std::set<std::string, std::less<>>& targets,
                                      const LaterQuery& query) {
    std::vector<LaterEntry> later;
    for (std::size_t j = ordered.size(); j > index + 1; --j) {
        const ParsedEntry& other = ordered[j - 1];
        if (targets.contains(other.id)) {
            continue;
        }
        bool touches = false;
        switch (query.kind) {
        case LaterQuery::Kind::World:
            touches = touches_world(other, query.scene, query.entity, query.component,
                                    query.pointer, query.whole_entity);
            break;
        case LaterQuery::Kind::File:
            touches = touches_file(other, query.path);
            break;
        case LaterQuery::Kind::Scene:
            touches = changes_scene(other, query.scene);
            break;
        }
        if (touches) {
            later.push_back(LaterEntry{other.id, other.client, other.label});
        }
    }
    return later;
}

struct SceneState {
    bool read = false;
    bool failed = false;
    bool dirty = false;
    json::Value value;
};

struct FileState {
    bool read = false;
    bool failed = false;
    std::optional<std::string> initial;
    std::optional<std::string> bytes;
};

struct CachedScene {
    bool read = false;
    bool failed = false;
    json::Value value;
};

struct CachedFile {
    bool read = false;
    bool failed = false;
    std::optional<std::string> bytes;
};

} // namespace

std::vector<const Entry*> ordered_entries(const std::vector<Change>& changes) {
    std::map<std::string, std::vector<const Entry*>, std::less<>> sequences;
    std::size_t total = 0;
    for (const Change& change : changes) {
        for (const Entry& entry : change.entries) {
            sequences[entry.writer.key()].push_back(&entry);
            ++total;
        }
    }
    for (auto& [key, entries] : sequences) {
        (void)key;
        std::stable_sort(entries.begin(), entries.end(), [](const Entry* a, const Entry* b) {
            const json::Value* a_n = a->line.find("n");
            const json::Value* b_n = b->line.find("n");
            const std::int64_t an = a_n != nullptr && a_n->is_int() ? a_n->as_int() : 0;
            const std::int64_t bn = b_n != nullptr && b_n->is_int() ? b_n->as_int() : 0;
            return an < bn;
        });
    }
    std::vector<const Entry*> ordered;
    ordered.reserve(total);
    std::map<std::string, std::size_t, std::less<>> positions;
    while (ordered.size() < total) {
        const std::string* best_key = nullptr;
        const Entry* best = nullptr;
        std::string best_time;
        for (const auto& [key, entries] : sequences) {
            const std::size_t position = positions[key];
            if (position >= entries.size()) {
                continue;
            }
            const Entry* candidate = entries[position];
            const std::string time = json::string_at(candidate->line, "time");
            if (best == nullptr || time < best_time || (time == best_time && key < *best_key)) {
                best = candidate;
                best_time = time;
                best_key = &key;
            }
        }
        if (best == nullptr) {
            break;
        }
        ordered.push_back(best);
        ++positions[*best_key];
    }
    return ordered;
}

Result<json::Value> load_objects(const Store& store, const json::Value& value) {
    auto loaded = resolve_value(store, value);
    if (!loaded) {
        return loaded.error();
    }
    if (const std::optional<std::string>& missing = loaded.value().missing; missing.has_value()) {
        return make_error(ErrorCode::NotFound, "history object " + *missing + " is missing");
    }
    return std::move(loaded).value().value;
}

Result<RevertPlan> plan_revert(const Store& store, const std::vector<Change>& changes,
                               const std::vector<std::string>& targets, bool include_later,
                               const RevertSource& now) {
    const std::vector<const Entry*> order = ordered_entries(changes);
    std::map<std::string, std::string, std::less<>> labels;
    for (const Change& change : changes) {
        for (const Entry& entry : change.entries) {
            labels[entry.id] = change.label;
        }
    }
    std::map<std::string, std::size_t, std::less<>> index_by_id;
    std::vector<ParsedEntry> ordered;
    ordered.reserve(order.size());
    for (const Entry* entry : order) {
        const auto found = labels.find(entry->id);
        index_by_id.emplace(entry->id, ordered.size());
        ordered.push_back(
            parse_entry(*entry, found == labels.end() ? std::string() : found->second));
    }

    std::set<std::string, std::less<>> selected;
    for (const std::string& target : targets) {
        if (!index_by_id.contains(target)) {
            return make_error(ErrorCode::NotFound, "no history entry has the id " + target);
        }
        selected.insert(target);
    }
    if (selected.size() > kMaxRevertEntries) {
        return make_error(ErrorCode::InvalidArgument, "a revert can include at most " +
                                                          std::to_string(kMaxRevertEntries) +
                                                          " entries");
    }

    std::map<std::string, CachedScene, std::less<>> cached_scenes;
    std::map<std::string, CachedFile, std::less<>> cached_files;
    const auto load_scene = [&](const std::string& scene) -> const CachedScene& {
        CachedScene& cached = cached_scenes[scene];
        if (cached.read) {
            return cached;
        }
        cached.read = true;
        if (!now.scene) {
            cached.failed = true;
            return cached;
        }
        auto loaded = now.scene(scene);
        if (!loaded) {
            cached.failed = true;
            return cached;
        }
        cached.value = std::move(loaded).value();
        return cached;
    };
    const auto load_file = [&](const std::string& path) -> const CachedFile& {
        CachedFile& cached = cached_files[path];
        if (cached.read) {
            return cached;
        }
        cached.read = true;
        if (!now.file) {
            cached.failed = true;
            return cached;
        }
        auto loaded = now.file(path);
        if (!loaded) {
            cached.failed = true;
            return cached;
        }
        cached.bytes = std::move(loaded).value();
        return cached;
    };

    const auto plan_once =
        [&](const std::set<std::string, std::less<>>& selected_now) -> Result<RevertPlan> {
        RevertPlan plan;
        std::map<std::string, SceneState, std::less<>> scenes;
        std::map<std::string, FileState, std::less<>> files;
        std::set<std::string, std::less<>> world_edited_scenes;
        for (const ParsedEntry& entry : ordered) {
            if (!selected_now.contains(entry.id)) {
                continue;
            }
            if (edits_world_of(entry)) {
                world_edited_scenes.insert(entry.scene);
            }
        }
        // A restore that put back the open scene's file and recorded no world edit of that scene
        // (it opened the saved world with its own file) can't be reverted by its world edits, and
        // the other selected entries' world edits of the scene lead from the world it replaced.
        // Reverting writes the file as it was and loads the open world from it: the scene's
        // selected world edits are covered by that, and the world equals the file.
        std::set<std::string, std::less<>> reloads;
        for (const ParsedEntry& entry : ordered) {
            if (!selected_now.contains(entry.id) || !entry.restores || entry.files == nullptr ||
                now.open_scene.empty()) {
                continue;
            }
            const json::Value* pair = entry.files->find(now.open_scene);
            if (pair == nullptr || !pair->is_array() || pair->as_array().size() != 2 ||
                !pair->as_array()[0].is_string() || !world_edited_scenes.contains(now.open_scene) ||
                (entry.scene == now.open_scene && edits_world_of(entry))) {
                continue;
            }
            reloads.insert(now.open_scene);
        }
        std::set<std::string, std::less<>> touched = world_edited_scenes;

        const auto ensure_scene = [&](const std::string& scene) {
            SceneState& state = scenes[scene];
            if (state.read) {
                return;
            }
            state.read = true;
            const CachedScene& cached = load_scene(scene);
            state.failed = cached.failed;
            if (!cached.failed) {
                state.value = cached.value;
            }
        };
        const auto ensure_file = [&](const std::string& path) {
            FileState& state = files[path];
            if (state.read) {
                return;
            }
            state.read = true;
            const CachedFile& cached = load_file(path);
            state.failed = cached.failed;
            state.initial = cached.bytes;
            state.bytes = cached.bytes;
        };

        for (std::size_t index = ordered.size(); index-- > 0;) {
            const ParsedEntry& entry = ordered[index];
            if (!selected_now.contains(entry.id)) {
                continue;
            }
            plan.entries.push_back(entry.id);

            const auto later_world = [&](const std::string& scene, const std::string& entity,
                                         const std::string& component, const std::string& pointer,
                                         bool whole_entity) {
                LaterQuery query;
                query.kind = LaterQuery::Kind::World;
                query.scene = scene;
                query.entity = entity;
                query.component = component;
                query.pointer = pointer;
                query.whole_entity = whole_entity;
                return later_entries(ordered, index, selected_now, query);
            };
            const auto later_scene = [&](const std::string& path) {
                LaterQuery query;
                query.kind = LaterQuery::Kind::Scene;
                query.scene = path;
                return later_entries(ordered, index, selected_now, query);
            };
            const auto later_file = [&](const std::string& path) {
                LaterQuery query;
                query.kind = LaterQuery::Kind::File;
                query.path = path;
                return later_entries(ordered, index, selected_now, query);
            };

            const bool has_changed =
                entry.changed != nullptr && !entry.changed->as_object().empty();
            const bool has_added = entry.added != nullptr && !entry.added->as_object().empty();
            const bool has_removed =
                entry.removed != nullptr && !entry.removed->as_object().empty();
            const std::size_t conflicts_before = plan.conflicts.size();
            if ((has_changed || has_added || has_removed) && !reloads.contains(entry.scene)) {
                ensure_scene(entry.scene);
                SceneState& state = scenes[entry.scene];
                if (state.failed) {
                    RevertConflict conflict;
                    conflict.kind = "scene";
                    conflict.entry = entry.id;
                    conflict.scene = entry.scene;
                    plan.conflicts.push_back(std::move(conflict));
                } else {
                    if (has_changed) {
                        for (const auto& [entity_id, entity_changes] : entry.changed->as_object()) {
                            if (!entity_changes.is_object()) {
                                return make_error(
                                    ErrorCode::InvalidArgument,
                                    "a history entry's changed entity is not an object");
                            }
                            for (const auto& [component, fields] : entity_changes.as_object()) {
                                if (!fields.is_object()) {
                                    return make_error(
                                        ErrorCode::InvalidArgument,
                                        "a history entry's changed component is not an object");
                                }
                                for (const auto& [pointer, change] : fields.as_object()) {
                                    if (!change.is_object()) {
                                        return make_error(
                                            ErrorCode::InvalidArgument,
                                            "a history field change is not an object");
                                    }
                                    std::optional<json::Value> before;
                                    std::optional<json::Value> after;
                                    std::optional<std::string> missing;
                                    for (const char* side : {"before", "after"}) {
                                        const json::Value* raw = change.find(side);
                                        if (raw == nullptr) {
                                            continue;
                                        }
                                        auto loaded = resolve_value(store, *raw);
                                        if (!loaded) {
                                            return loaded.error();
                                        }
                                        if (loaded.value().missing.has_value()) {
                                            missing = loaded.value().missing;
                                            break;
                                        }
                                        if (std::string_view(side) == "before") {
                                            before = std::move(loaded).value().value;
                                        } else {
                                            after = std::move(loaded).value().value;
                                        }
                                    }
                                    if (missing.has_value()) {
                                        RevertConflict conflict;
                                        conflict.kind = "missing";
                                        conflict.entry = entry.id;
                                        conflict.scene = entry.scene;
                                        conflict.id = entity_id;
                                        conflict.component = component;
                                        conflict.pointer = pointer;
                                        plan.conflicts.push_back(std::move(conflict));
                                        continue;
                                    }
                                    const std::string entity_base =
                                        "/entities/" + json::pointer_escape(entity_id);
                                    std::string target_pointer;
                                    if (component == "$entity") {
                                        target_pointer = entity_base + pointer;
                                    } else {
                                        target_pointer = entity_base;
                                        target_pointer += "/components/";
                                        target_pointer += json::pointer_escape(component);
                                        target_pointer += pointer;
                                    }
                                    const json::Value* current =
                                        detail::value_at(state.value, target_pointer);
                                    std::optional<json::Value> current_value;
                                    if (current != nullptr) {
                                        current_value = *current;
                                    }
                                    bool reverted = false;
                                    if (current_value == after) {
                                        if (before.has_value()) {
                                            const bool holder_ok =
                                                current_value.has_value() ||
                                                holder_exists(state.value, entity_base, pointer,
                                                              target_pointer);
                                            if (holder_ok &&
                                                detail::set_at(state.value, target_pointer,
                                                               std::move(*before))) {
                                                state.dirty = true;
                                                reverted = true;
                                            }
                                        } else {
                                            detail::remove_at(state.value, target_pointer);
                                            state.dirty = true;
                                            reverted = true;
                                        }
                                    }
                                    if (!reverted) {
                                        RevertConflict conflict;
                                        conflict.kind = "field";
                                        conflict.entry = entry.id;
                                        conflict.scene = entry.scene;
                                        conflict.id = entity_id;
                                        conflict.component = component;
                                        conflict.pointer = pointer;
                                        conflict.expected = after;
                                        conflict.now = current_value;
                                        conflict.later = later_world(entry.scene, entity_id,
                                                                     component, pointer, false);
                                        plan.conflicts.push_back(std::move(conflict));
                                    }
                                }
                            }
                        }
                    }
                    if (has_added) {
                        for (const auto& [entity_id, added_value] : entry.added->as_object()) {
                            auto loaded = resolve_value(store, added_value);
                            if (!loaded) {
                                return loaded.error();
                            }
                            if (loaded.value().missing.has_value()) {
                                RevertConflict conflict;
                                conflict.kind = "missing";
                                conflict.entry = entry.id;
                                conflict.scene = entry.scene;
                                conflict.id = entity_id;
                                plan.conflicts.push_back(std::move(conflict));
                                continue;
                            }
                            const std::string target_pointer =
                                "/entities/" + json::pointer_escape(entity_id);
                            const json::Value* current =
                                detail::value_at(state.value, target_pointer);
                            if (current != nullptr && *current == loaded.value().value) {
                                detail::remove_at(state.value, target_pointer);
                                state.dirty = true;
                            } else {
                                RevertConflict conflict;
                                conflict.kind = "added";
                                conflict.entry = entry.id;
                                conflict.scene = entry.scene;
                                conflict.id = entity_id;
                                conflict.later = later_world(entry.scene, entity_id, {}, {}, true);
                                plan.conflicts.push_back(std::move(conflict));
                            }
                        }
                    }
                    if (has_removed) {
                        for (const auto& [entity_id, removed_value] : entry.removed->as_object()) {
                            auto loaded = resolve_value(store, removed_value);
                            if (!loaded) {
                                return loaded.error();
                            }
                            if (loaded.value().missing.has_value()) {
                                RevertConflict conflict;
                                conflict.kind = "missing";
                                conflict.entry = entry.id;
                                conflict.scene = entry.scene;
                                conflict.id = entity_id;
                                plan.conflicts.push_back(std::move(conflict));
                                continue;
                            }
                            const std::string target_pointer =
                                "/entities/" + json::pointer_escape(entity_id);
                            const json::Value* current =
                                detail::value_at(state.value, target_pointer);
                            if (current == nullptr &&
                                detail::set_at(state.value, target_pointer,
                                               std::move(loaded).value().value)) {
                                state.dirty = true;
                            } else {
                                RevertConflict conflict;
                                conflict.kind = "removed";
                                conflict.entry = entry.id;
                                conflict.scene = entry.scene;
                                conflict.id = entity_id;
                                conflict.later = later_world(entry.scene, entity_id, {}, {}, true);
                                plan.conflicts.push_back(std::move(conflict));
                            }
                        }
                    }
                }
            }

            // Whether this entry's own world edits all reverted.
            const bool world_applied = (has_changed || has_added || has_removed) &&
                                       !reloads.contains(entry.scene) &&
                                       plan.conflicts.size() == conflicts_before;
            if (entry.files != nullptr) {
                for (const auto& [path, pair] : entry.files->as_object()) {
                    const bool reloaded = entry.restores && reloads.contains(path);
                    // A restore's write of a scene file whose world the revert changes is a save
                    // of that world when the world edits cover it, and more than a save when it
                    // put the file back apart from the world: then reverting puts back both, but
                    // only while the file is still what the restore wrote (a later save took it
                    // over) and the restore's own world edits revert.
                    bool restores_file = reloaded;
                    if (!reloaded && entry.restores && world_applied && entry.scene == path &&
                        pair.is_array() && pair.as_array().size() == 2) {
                        ensure_file(path);
                        const FileState& current = files[path];
                        const json::Value& after_side = pair.as_array()[1];
                        if (!current.failed) {
                            restores_file =
                                after_side.is_string()
                                    ? current.bytes.has_value() &&
                                          slash::sha256_hex(*current.bytes) ==
                                              after_side.as_string()
                                    : after_side.is_null() && !current.bytes.has_value();
                        }
                    }
                    if (reloaded) {
                        // The world is loaded from the file this puts back, so nothing the
                        // revert doesn't include may have changed the scene since.
                        const std::vector<LaterEntry> later = later_scene(path);
                        if (!later.empty()) {
                            RevertConflict conflict;
                            conflict.kind = "scene";
                            conflict.entry = entry.id;
                            conflict.scene = path;
                            conflict.path = path;
                            conflict.later = later;
                            plan.conflicts.push_back(std::move(conflict));
                            continue;
                        }
                    }
                    if (world_edited_scenes.contains(path) && !restores_file) {
                        // A session's write of the scene is a save of its world, which the world
                        // edits revert; an outside edit of it can't be reverted with them.
                        if (entry.client == "outside") {
                            RevertConflict conflict;
                            conflict.kind = "scene";
                            conflict.entry = entry.id;
                            conflict.scene = path;
                            conflict.path = path;
                            plan.conflicts.push_back(std::move(conflict));
                        }
                        continue;
                    }
                    if (path.ends_with(".scene.json")) {
                        touched.insert(path);
                    }
                    if (!pair.is_array() || pair.as_array().size() != 2) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "a history file edit is not [before, after]");
                    }
                    const auto parse_hash =
                        [](const json::Value& side) -> Result<std::optional<std::string>> {
                        if (side.is_null()) {
                            return std::optional<std::string>{};
                        }
                        if (!side.is_string()) {
                            return make_error(ErrorCode::InvalidArgument,
                                              "a history file's hash is not a string");
                        }
                        return std::optional<std::string>(side.as_string());
                    };
                    auto before_hash = parse_hash(pair.as_array()[0]);
                    if (!before_hash) {
                        return before_hash.error();
                    }
                    auto after_hash = parse_hash(pair.as_array()[1]);
                    if (!after_hash) {
                        return after_hash.error();
                    }
                    ensure_file(path);
                    FileState& file = files[path];
                    if (file.failed) {
                        // Later entries can't help a file that can't be read, so none is named.
                        RevertConflict conflict;
                        conflict.kind = "file";
                        conflict.entry = entry.id;
                        conflict.path = path;
                        plan.conflicts.push_back(std::move(conflict));
                        continue;
                    }
                    std::optional<std::string> before_bytes;
                    std::optional<std::string> after_bytes;
                    std::optional<std::string> missing;
                    for (const auto& [hash, out] : {std::pair{&before_hash.value(), &before_bytes},
                                                    std::pair{&after_hash.value(), &after_bytes}}) {
                        if (missing.has_value() || !hash->has_value()) {
                            continue;
                        }
                        if (!store.has(**hash)) {
                            missing = **hash;
                            continue;
                        }
                        auto bytes = store.get(**hash);
                        if (!bytes) {
                            return bytes.error();
                        }
                        *out = std::move(bytes).value();
                    }
                    if (missing.has_value()) {
                        RevertConflict conflict;
                        conflict.kind = "missing";
                        conflict.entry = entry.id;
                        conflict.path = path;
                        plan.conflicts.push_back(std::move(conflict));
                        continue;
                    }
                    if (reloaded) {
                        file.bytes = std::move(before_bytes);
                        continue;
                    }
                    bool equal = false;
                    if (!after_hash.value().has_value()) {
                        equal = !file.bytes.has_value();
                    } else {
                        equal = file.bytes.has_value() &&
                                slash::sha256_hex(*file.bytes) == *after_hash.value();
                    }
                    if (equal) {
                        file.bytes = std::move(before_bytes);
                    } else {
                        MergeResult merged =
                            merge_files(path, after_bytes, file.bytes, before_bytes);
                        if (merged.clean()) {
                            file.bytes = std::move(merged.bytes);
                        } else {
                            const std::vector<LaterEntry> later = later_file(path);
                            for (const MergeConflict& merge_conflict : merged.conflicts) {
                                RevertConflict conflict;
                                conflict.kind = "file";
                                conflict.entry = entry.id;
                                conflict.path = path;
                                conflict.at = merge_conflict.at;
                                conflict.later = later;
                                plan.conflicts.push_back(std::move(conflict));
                            }
                        }
                    }
                }
            }
        }

        for (auto& [scene, state] : scenes) {
            if (state.dirty) {
                plan.scenes.emplace(scene, std::move(state.value));
            }
        }
        for (const auto& [path, state] : files) {
            if (!state.failed && state.initial != state.bytes) {
                plan.files.push_back(FileEdit{path, state.initial, state.bytes});
            }
        }
        plan.scenes_touched.assign(touched.begin(), touched.end());
        plan.reloaded.assign(reloads.begin(), reloads.end());
        return plan;
    };

    for (;;) {
        auto planned = plan_once(selected);
        if (!planned) {
            return planned.error();
        }
        if (!include_later) {
            return std::move(planned).value();
        }
        std::vector<std::string> add;
        for (const RevertConflict& conflict : planned.value().conflicts) {
            for (const LaterEntry& later : conflict.later) {
                if (!selected.contains(later.id) &&
                    std::find(add.begin(), add.end(), later.id) == add.end()) {
                    add.push_back(later.id);
                }
            }
        }
        if (add.empty()) {
            return std::move(planned).value();
        }
        if (selected.size() + add.size() > kMaxRevertEntries) {
            return make_error(ErrorCode::InvalidArgument, "a revert can include at most " +
                                                              std::to_string(kMaxRevertEntries) +
                                                              " entries");
        }
        for (const std::string& id : add) {
            selected.insert(id);
        }
    }
}

} // namespace slash::history
