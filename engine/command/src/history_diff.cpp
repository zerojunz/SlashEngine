#include "history_diff.hpp"

#include "slash/core/text.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/revert.hpp"
#include "slash/history/text_diff.hpp"
#include "slash/world/scene.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <memory>
#include <set>
#include <utility>

namespace slash::command {

std::vector<std::string> all_entry_ids(const std::vector<history::Change>& changes) {
    std::vector<std::string> ids;
    for (const history::Change& change : changes) {
        for (const history::Entry& entry : change.entries) {
            ids.push_back(entry.id);
        }
    }
    return ids;
}

IdResolution resolve_id(const std::vector<history::Change>& changes, const history::ShortIds& ids,
                        std::string_view raw, bool one_entry) {
    IdResolution result;
    if (raw.size() < 4) {
        result.failure = Reply::failure(
            code::kInvalidArgument,
            "an id needs at least 4 hex digits, such as a change ID from history.log");
        return result;
    }
    std::string prefix(raw);
    bool hex = true;
    for (char& c : prefix) {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isxdigit(byte) == 0) {
            hex = false;
            break;
        }
        c = static_cast<char>(std::tolower(byte));
    }
    // A change's ID is its first entry's, so the entries' IDs are every ID there is.
    const std::vector<std::string_view> matches =
        hex ? ids.starting_with(prefix) : std::vector<std::string_view>{};
    if (matches.empty()) {
        result.failure =
            Reply::failure(code::kInvalidArgument, "no change or entry has an id starting with \"" +
                                                       std::string(raw) + "\"");
        return result;
    }
    if (matches.size() > 1) {
        result.ambiguous = true;
        std::string message = "\"" + std::string(raw) + "\" matches " +
                              std::to_string(matches.size()) + " changes or entries: ";
        for (std::size_t i = 0; i < matches.size() && i < 5; ++i) {
            if (i > 0) {
                message += ", ";
            }
            message += ids.of(matches[i]);
        }
        if (matches.size() > 5) {
            message += ", ...";
        }
        result.failure = Reply::failure(code::kInvalidArgument, std::move(message));
        return result;
    }
    const std::string_view match = matches.front();
    for (const history::Change& change : changes) {
        for (std::size_t i = 0; i < change.entries.size(); ++i) {
            if (change.entries[i].id != match) {
                continue;
            }
            result.ok = true;
            result.change = &change;
            if (i == 0 && !one_entry) { // The change's own ID: the whole change.
                for (const history::Entry& entry : change.entries) {
                    result.entries.push_back(&entry);
                }
            } else {
                result.entries.push_back(&change.entries[i]);
            }
            return result;
        }
    }
    result.failure = Reply::failure(code::kNotFound, "the change could not be read back");
    return result;
}

Result<json::Value> resolve_object_refs(const history::Store& store, const json::Value& value) {
    if (value.is_object()) {
        const json::Object& object = value.as_object();
        if (object.size() == 1) {
            const auto found = object.find("$object");
            if (found != object.end() && found->second.is_string() &&
                found->second.as_string().size() == 64) {
                if (!store.has(found->second.as_string())) {
                    return json::Value(json::Object{{"missing", found->second.as_string()}});
                }
                auto parsed = history::load_objects(store, value);
                if (!parsed) {
                    return parsed.error();
                }
                const std::string compact = json::write(parsed.value(), json::Style::Compact);
                if (compact.size() <= history::kInlineValueBytes) {
                    return std::move(parsed).value();
                }
                std::size_t cut = history::kInlineValueBytes;
                while (cut > 0 && (static_cast<unsigned char>(compact[cut]) & 0xC0U) == 0x80U) {
                    --cut;
                }
                std::string text =
                    compact.substr(0, cut) + "…(" + std::to_string(compact.size()) + " bytes)";
                return json::Value(std::move(text));
            }
        }
        json::Object out;
        for (const auto& [key, item] : object) {
            auto resolved = resolve_object_refs(store, item);
            if (!resolved) {
                return resolved.error();
            }
            out[key] = std::move(resolved).value();
        }
        return json::Value(std::move(out));
    }
    if (value.is_array()) {
        json::Array out;
        for (const json::Value& item : value.as_array()) {
            auto resolved = resolve_object_refs(store, item);
            if (!resolved) {
                return resolved.error();
            }
            out.push_back(std::move(resolved).value());
        }
        return json::Value(std::move(out));
    }
    return value;
}

SnapshotResolution resolve_snapshot(const std::vector<history::SnapshotInfo>& snapshots,
                                    const history::ShortIds& ids, std::string_view name,
                                    std::string_view path) {
    SnapshotResolution result;
    const history::SnapshotMatch match = history::find_snapshot(snapshots, name);
    result.suggestion = match.suggestion;
    if (match.found != nullptr) {
        result.ok = true;
        result.info = *match.found;
        return result;
    }
    if (!match.candidates.empty()) {
        std::string message = "\"" + std::string(name) + "\" matches several snapshots: ";
        for (std::size_t i = 0; i < match.candidates.size(); ++i) {
            if (i > 0) {
                message += ", ";
            }
            message += ids.of(match.candidates[i]->id) + " (" + match.candidates[i]->label + ")";
        }
        result.failure = param_error(code::kInvalidArgument, path, message);
        return result;
    }
    std::string message = "no snapshot is named or numbered \"" + std::string(name) + "\"";
    if (!match.suggestion.empty()) {
        message += "; did you mean \"" + match.suggestion + "\"?";
    }
    result.failure = param_error(code::kNotFound, path, message);
    return result;
}

json::Value files_diff_json(const std::vector<std::string>& added,
                            const std::vector<std::string>& removed,
                            const std::vector<ChangedFileLines>& changed) {
    json::Array added_out;
    for (const std::string& path : added) {
        if (added_out.size() == kDiffListLimit) {
            break;
        }
        added_out.emplace_back(path);
    }
    json::Array removed_out;
    for (const std::string& path : removed) {
        if (removed_out.size() == kDiffListLimit) {
            break;
        }
        removed_out.emplace_back(path);
    }
    json::Array changed_out;
    for (const ChangedFileLines& file : changed) {
        if (changed_out.size() == kDiffListLimit) {
            break;
        }
        json::Object entry;
        entry["path"] = file.path;
        entry["lines"] = file.lines;
        changed_out.emplace_back(std::move(entry));
    }
    json::Object counts;
    counts["added"] = static_cast<std::int64_t>(added.size());
    counts["removed"] = static_cast<std::int64_t>(removed.size());
    counts["changed"] = static_cast<std::int64_t>(changed.size());
    json::Object files;
    files["added"] = std::move(added_out);
    files["removed"] = std::move(removed_out);
    files["changed"] = std::move(changed_out);
    files["counts"] = std::move(counts);
    return json::Value(std::move(files));
}

namespace {

struct DiffFieldKey {
    std::string scene;
    std::string entity;
    std::string component;
    std::string pointer;
    [[nodiscard]] bool operator<(const DiffFieldKey& other) const {
        return std::tie(scene, entity, component, pointer) <
               std::tie(other.scene, other.entity, other.component, other.pointer);
    }
};

struct DiffFieldPair {
    std::optional<json::Value> before;
    std::optional<json::Value> after;
};

struct DiffFilePair {
    std::optional<std::string> before;
    std::optional<std::string> after;
};

enum class EntityEventKind : std::uint8_t { Added, Removed, Changed };

struct EntityEvents {
    bool seen = false;
    EntityEventKind first = EntityEventKind::Changed;
    EntityEventKind last = EntityEventKind::Changed;
    std::optional<json::Value> removed_form;
};

bool is_object_ref(const json::Value& value) {
    if (!value.is_object()) {
        return false;
    }
    const json::Object& object = value.as_object();
    if (object.size() != 1) {
        return false;
    }
    const auto found = object.find("$object");
    return found != object.end() && found->second.is_string() &&
           found->second.as_string().size() == 64;
}

// Resolves every {"$object": hash} in `value` whole; a missing object stays {"missing": hash}.
Result<json::Value> resolve_stored(const history::Store& store, const json::Value& value) {
    if (is_object_ref(value)) {
        const std::string& hash = value.as_object().find("$object")->second.as_string();
        if (!store.has(hash)) {
            json::Value missing(json::Object{{"missing", hash}});
            return missing;
        }
        auto bytes = store.get(hash);
        if (!bytes) {
            return bytes.error();
        }
        auto parsed = json::parse(bytes.value());
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument,
                              "history object " + hash + " is not JSON: " + parsed.error().message);
        }
        return std::move(parsed).value();
    }
    if (value.is_object()) {
        json::Object out;
        for (const auto& [key, item] : value.as_object()) {
            auto resolved = resolve_stored(store, item);
            if (!resolved) {
                return resolved.error();
            }
            out[key] = std::move(resolved).value();
        }
        return json::Value(std::move(out));
    }
    if (value.is_array()) {
        json::Array out;
        for (const json::Value& item : value.as_array()) {
            auto resolved = resolve_stored(store, item);
            if (!resolved) {
                return resolved.error();
            }
            out.push_back(std::move(resolved).value());
        }
        return json::Value(std::move(out));
    }
    return value;
}

Result<json::Value> resolve_capped(const history::Store& store, const json::Value& value) {
    auto resolved = resolve_stored(store, value);
    if (!resolved) {
        return resolved.error();
    }
    const std::string compact = json::write(resolved.value(), json::Style::Compact);
    if (compact.size() <= history::kInlineValueBytes) {
        return std::move(resolved).value();
    }
    std::size_t cut = history::kInlineValueBytes;
    while (cut > 0 && (static_cast<unsigned char>(compact[cut]) & 0xC0U) == 0x80U) {
        --cut;
    }
    std::string text = compact.substr(0, cut) + "…(" + std::to_string(compact.size()) + " bytes)";
    return json::Value(std::move(text));
}

std::string lines_from_text(std::string_view before, std::string_view after) {
    if (before.size() > history::kMaxDiffBytes || after.size() > history::kMaxDiffBytes) {
        return "too_large";
    }
    if (!history::is_diffable_text(before) || !history::is_diffable_text(after)) {
        return "binary";
    }
    const auto [plus, minus] = history::line_counts(before, after);
    return "+" + std::to_string(plus) + " -" + std::to_string(minus);
}

Result<std::string> changed_hashes_lines(const history::Store& store,
                                         const std::string& before_hash,
                                         const std::string& after_hash) {
    if (!store.has(before_hash) || !store.has(after_hash)) {
        return std::string("missing");
    }
    const auto before = store.get(before_hash);
    if (!before) {
        return before.error();
    }
    const auto after = store.get(after_hash);
    if (!after) {
        return after.error();
    }
    return lines_from_text(before.value(), after.value());
}

Result<std::optional<std::string>> read_side_bytes(const SnapshotSide& side,
                                                   const std::string& path) {
    if (!side.read) {
        return std::optional<std::string>();
    }
    return side.read(path);
}

Result<std::string> changed_sides_lines(const SnapshotSide& from, const SnapshotSide& to,
                                        const std::string& path) {
    const auto before = read_side_bytes(from, path);
    if (!before) {
        if (before.error().code == ErrorCode::NotFound) {
            return std::string("missing");
        }
        return before.error();
    }
    const std::optional<std::string> before_opt = before.value();
    if (!before_opt.has_value()) {
        return std::string("missing");
    }
    const auto after = read_side_bytes(to, path);
    if (!after) {
        if (after.error().code == ErrorCode::NotFound) {
            return std::string("missing");
        }
        return after.error();
    }
    const std::optional<std::string> after_opt = after.value();
    if (!after_opt.has_value()) {
        return std::string("missing");
    }
    const std::string& before_text = before_opt.value();
    const std::string& after_text = after_opt.value();
    return lines_from_text(before_text, after_text);
}

json::Value side_world_json(const SnapshotSide& side) {
    if (!side.world.has_value()) {
        return nullptr;
    }
    json::Object out;
    out["scene"] = side.world->scene;
    out["unsaved"] = side.world->unsaved;
    const std::optional<std::string>& missing = side.world_missing;
    if (missing.has_value()) {
        out["missing"] = missing.value();
    }
    return json::Value(std::move(out));
}

Result<json::Value> diff_side_files(const SnapshotSide& from, const SnapshotSide& to) {
    std::vector<std::string> added;
    std::vector<std::string> removed;
    std::vector<ChangedFileLines> changed;
    for (const auto& [path, hash] : to.files) {
        const auto old = from.files.find(path);
        if (old == from.files.end()) {
            added.push_back(path);
            continue;
        }
        if (old->second == hash) {
            continue;
        }
        if (changed.size() < kDiffListLimit) {
            auto lines = changed_sides_lines(from, to, path);
            if (!lines) {
                return lines.error();
            }
            changed.push_back(ChangedFileLines{path, std::move(lines).value()});
        } else {
            changed.push_back(ChangedFileLines{path, std::string()});
        }
    }
    for (const auto& [path, hash] : from.files) {
        (void)hash;
        if (!to.files.contains(path)) {
            removed.push_back(path);
        }
    }
    return files_diff_json(added, removed, changed);
}

// Post-processes diff_scenes' output into an entry range's scene shape, with no field values and
// every list and map cut to kDiffListLimit.
json::Value scene_changes_json(const json::Value& raw) {
    std::vector<std::string> added;
    std::vector<std::string> removed;
    if (const json::Value* list = raw.find("added"); list != nullptr && list->is_array()) {
        for (const json::Value& item : list->as_array()) {
            if (item.is_string()) {
                added.push_back(item.as_string());
            }
        }
    }
    if (const json::Value* list = raw.find("removed"); list != nullptr && list->is_array()) {
        for (const json::Value& item : list->as_array()) {
            if (item.is_string()) {
                removed.push_back(item.as_string());
            }
        }
    }
    const std::set<std::string, std::less<>> added_set(added.begin(), added.end());
    const std::set<std::string, std::less<>> removed_set(removed.begin(), removed.end());
    json::Object changed_out;
    std::size_t changed_total = 0;
    if (const json::Value* changed = raw.find("changed");
        changed != nullptr && changed->is_object()) {
        for (const auto& [id, components] : changed->as_object()) {
            if (added_set.contains(id) || removed_set.contains(id) || !components.is_object() ||
                components.as_object().empty()) {
                continue;
            }
            ++changed_total;
            if (changed_out.size() == kDiffListLimit) {
                continue;
            }
            json::Object components_out;
            for (const auto& [component, fields] : components.as_object()) {
                if (components_out.size() == kDiffListLimit) {
                    break;
                }
                json::Array pointers;
                if (fields.is_object()) {
                    for (const auto& [field, value] : fields.as_object()) {
                        (void)value;
                        if (pointers.size() == kDiffListLimit) {
                            break;
                        }
                        pointers.emplace_back("/" + json::pointer_escape(field));
                    }
                } else {
                    pointers.emplace_back("");
                }
                components_out[component] = json::Value(std::move(pointers));
            }
            changed_out[id] = json::Value(std::move(components_out));
        }
    }
    json::Object scene;
    if (!added.empty()) {
        json::Array list;
        for (const std::string& id : added) {
            if (list.size() == kDiffListLimit) {
                break;
            }
            list.emplace_back(id);
        }
        scene["added"] = json::Value(std::move(list));
    }
    if (!removed.empty()) {
        json::Array list;
        for (const std::string& id : removed) {
            if (list.size() == kDiffListLimit) {
                break;
            }
            list.emplace_back(id);
        }
        scene["removed"] = json::Value(std::move(list));
    }
    if (changed_total > 0) {
        scene["changed"] = json::Value(std::move(changed_out));
    }
    json::Object counts;
    counts["added"] = static_cast<std::int64_t>(added.size());
    counts["removed"] = static_cast<std::int64_t>(removed.size());
    counts["changed"] = static_cast<std::int64_t>(changed_total);
    scene["counts"] = json::Value(std::move(counts));
    return json::Value(std::move(scene));
}

bool scene_changes_empty(const json::Value& scene) {
    const json::Value* added = scene.find("added");
    if (added != nullptr && added->is_array() && !added->as_array().empty()) {
        return false;
    }
    const json::Value* removed = scene.find("removed");
    if (removed != nullptr && removed->is_array() && !removed->as_array().empty()) {
        return false;
    }
    const json::Value* changed = scene.find("changed");
    return changed == nullptr || (changed->is_object() && changed->as_object().empty());
}

Result<bool> pair_differs(const history::Store& store, const DiffFieldPair& pair) {
    if (pair.before.has_value() != pair.after.has_value()) {
        return true;
    }
    const std::optional<json::Value>& before_opt = pair.before;
    const std::optional<json::Value>& after_opt = pair.after;
    if (!before_opt.has_value() || !after_opt.has_value()) {
        return false;
    }
    const json::Value& before = before_opt.value();
    const json::Value& after = after_opt.value();
    if (before == after) {
        return false;
    }
    if (!is_object_ref(before) && !is_object_ref(after)) {
        return true;
    }
    const auto resolved_before = resolve_stored(store, before);
    if (!resolved_before) {
        return resolved_before.error();
    }
    const auto resolved_after = resolve_stored(store, after);
    if (!resolved_after) {
        return resolved_after.error();
    }
    return !(resolved_before.value() == resolved_after.value());
}

} // namespace

Result<SnapshotSide> snapshot_side(const history::Store& store, const json::Value& manifest) {
    SnapshotSide side;
    const json::Value* dropped = manifest.find("dropped");
    side.dropped = dropped != nullptr && dropped->is_bool() && dropped->as_bool();
    const json::Value* files = manifest.find("files");
    if (files == nullptr || !files->is_object()) {
        return make_error(ErrorCode::InvalidArgument, "the snapshot has no file list");
    }
    for (const auto& [path, hash] : files->as_object()) {
        if (!hash.is_string()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the snapshot's entry for " + path + " is damaged");
        }
        side.files[path] = hash.as_string();
    }
    if (const json::Value* world = manifest.find("world"); world != nullptr && world->is_object()) {
        history::SnapshotWorld snapshot_world;
        snapshot_world.scene = json::string_at(*world, "scene");
        const json::Value* unsaved = world->find("unsaved");
        snapshot_world.unsaved = unsaved != nullptr && unsaved->is_bool() && unsaved->as_bool();
        const std::string object_hash = json::string_at(*world, "object");
        if (!store.has(object_hash)) {
            if (object_hash.empty()) {
                return make_error(ErrorCode::InvalidArgument, "the snapshot's world has no object");
            }
            side.world_missing = object_hash;
            side.world =
                history::SnapshotWorld{snapshot_world.scene, snapshot_world.unsaved, json::Value()};
        } else {
            const auto bytes = store.get(object_hash);
            if (!bytes) {
                return bytes.error();
            }
            auto parsed = json::parse(bytes.value());
            if (!parsed) {
                return make_error(ErrorCode::InvalidArgument,
                                  "the snapshot's world is damaged: " + parsed.error().message);
            }
            snapshot_world.content = std::move(parsed).value();
            side.world = std::move(snapshot_world);
        }
    }
    const auto hashes =
        std::make_shared<std::map<std::string, std::string, std::less<>>>(side.files);
    const history::Store* const store_ptr = &store;
    side.read = [store_ptr, hashes](const std::string& path) -> Result<std::optional<std::string>> {
        const auto found = hashes->find(path);
        if (found == hashes->end()) {
            return std::optional<std::string>();
        }
        if (!store_ptr->has(found->second)) {
            return make_error(ErrorCode::NotFound,
                              "history object " + found->second + " is missing");
        }
        auto bytes = store_ptr->get(found->second);
        if (!bytes) {
            return bytes.error();
        }
        return std::optional<std::string>(std::move(bytes).value());
    };
    return side;
}

Result<json::Value> diff_sides(const SnapshotSide& from, const SnapshotSide& to,
                               const world::ComponentRegistry& components) {
    json::Object out;
    if (from.dropped || to.dropped) {
        out["files"] = nullptr;
    } else {
        auto files = diff_side_files(from, to);
        if (!files) {
            return files.error();
        }
        out["files"] = std::move(files).value();
    }
    json::Object world;
    world["from"] = side_world_json(from);
    world["to"] = side_world_json(to);
    const std::optional<history::SnapshotWorld>& from_snapshot = from.world;
    const std::optional<history::SnapshotWorld>& to_snapshot = to.world;
    if (from_snapshot.has_value() && to_snapshot.has_value() && !from.world_missing.has_value() &&
        !to.world_missing.has_value()) {
        const json::Value raw =
            world::diff_scenes(components, from_snapshot->content, to_snapshot->content);
        const json::Value scene = scene_changes_json(raw);
        if (!scene_changes_empty(scene)) {
            world["entities"] = scene;
        }
    }
    out["world"] = json::Value(std::move(world));
    return json::Value(std::move(out));
}

Result<json::Value> sum_entries(const history::Store& store,
                                const std::vector<const history::Entry*>& ordered, std::size_t from,
                                std::size_t to, bool values) {
    std::map<DiffFieldKey, DiffFieldPair> field_pairs;
    std::map<std::string, DiffFilePair, std::less<>> file_pairs;
    std::map<std::string, std::map<std::string, EntityEvents, std::less<>>, std::less<>>
        entity_events;
    std::int64_t entry_count = 0;

    const auto feed_pair = [&](const std::string& scene, const std::string& id,
                               const std::string& component, const std::string& pointer,
                               const json::Value* before, const json::Value* after) {
        DiffFieldKey key{scene, id, component, pointer};
        const auto found = field_pairs.find(key);
        if (found == field_pairs.end()) {
            DiffFieldPair created;
            if (before != nullptr) {
                created.before = *before;
            }
            if (after != nullptr) {
                created.after = *after;
            }
            field_pairs.emplace(std::move(key), std::move(created));
        } else if (after != nullptr) {
            found->second.after = *after;
        } else {
            found->second.after.reset();
        }
    };

    const auto note_event = [&](const std::string& scene, const std::string& id,
                                EntityEventKind kind) {
        EntityEvents& state = entity_events[scene][id];
        if (!state.seen) {
            state.seen = true;
            state.first = kind;
        }
        state.last = kind;
    };

    if (to > from) {
        for (std::size_t i = from + 1; i <= to; ++i) {
            const history::Entry* entry = ordered[i];
            ++entry_count;
            const json::Value& line = entry->line;
            if (const json::Value* world = line.find("world");
                world != nullptr && world->is_object()) {
                const std::string scene = json::string_at(*world, "scene");
                if (const json::Value* added = world->find("added");
                    added != nullptr && added->is_object()) {
                    for (const auto& [id, form] : added->as_object()) {
                        EntityEvents& state = entity_events[scene][id];
                        const std::optional<json::Value>& pending = state.removed_form;
                        if (pending.has_value()) {
                            const json::Value removed_form = pending.value();
                            state.removed_form.reset();
                            auto resolved_removed = resolve_stored(store, removed_form);
                            if (!resolved_removed) {
                                return resolved_removed.error();
                            }
                            auto resolved_added = resolve_stored(store, form);
                            if (!resolved_added) {
                                return resolved_added.error();
                            }
                            json::Value before_scene(json::Object{
                                {"entities",
                                 json::Object{{id, std::move(resolved_removed).value()}}}});
                            json::Value after_scene(json::Object{
                                {"entities",
                                 json::Object{{id, std::move(resolved_added).value()}}}});
                            const history::WorldChange change = history::diff_worlds(
                                before_scene, after_scene, json::Value(nullptr));
                            if (const json::Value* changed = change.changed.find(id);
                                changed != nullptr && changed->is_object()) {
                                for (const auto& [component, fields] : changed->as_object()) {
                                    if (!fields.is_object()) {
                                        continue;
                                    }
                                    for (const auto& [pointer, pair] : fields.as_object()) {
                                        if (!pair.is_object()) {
                                            continue;
                                        }
                                        feed_pair(scene, id, component, pointer,
                                                  pair.find("before"), pair.find("after"));
                                    }
                                }
                            }
                        }
                        note_event(scene, id, EntityEventKind::Added);
                    }
                }
                if (const json::Value* removed = world->find("removed");
                    removed != nullptr && removed->is_object()) {
                    for (const auto& [id, form] : removed->as_object()) {
                        note_event(scene, id, EntityEventKind::Removed);
                        entity_events[scene][id].removed_form = form;
                    }
                }
                if (const json::Value* changed = world->find("changed");
                    changed != nullptr && changed->is_object()) {
                    for (const auto& [id, components] : changed->as_object()) {
                        note_event(scene, id, EntityEventKind::Changed);
                        if (!components.is_object()) {
                            continue;
                        }
                        for (const auto& [component, fields] : components.as_object()) {
                            if (!fields.is_object()) {
                                continue;
                            }
                            for (const auto& [pointer, pair] : fields.as_object()) {
                                if (!pair.is_object()) {
                                    continue;
                                }
                                feed_pair(scene, id, component, pointer, pair.find("before"),
                                          pair.find("after"));
                            }
                        }
                    }
                }
            }
            if (const json::Value* files = line.find("files");
                files != nullptr && files->is_object()) {
                for (const auto& [path, pair] : files->as_object()) {
                    if (!pair.is_array() || pair.as_array().size() != 2) {
                        continue;
                    }
                    const json::Array& sides = pair.as_array();
                    DiffFilePair update;
                    if (sides[0].is_string()) {
                        update.before = sides[0].as_string();
                    }
                    if (sides[1].is_string()) {
                        update.after = sides[1].as_string();
                    }
                    const auto found = file_pairs.find(path);
                    if (found == file_pairs.end()) {
                        file_pairs.emplace(path, std::move(update));
                    } else {
                        found->second.after = std::move(update.after);
                    }
                }
            }
        }
    }

    std::map<std::string, std::vector<std::string>, std::less<>> added_by_scene;
    std::map<std::string, std::vector<std::string>, std::less<>> removed_by_scene;
    std::map<std::string, std::set<std::string, std::less<>>, std::less<>> changed_candidates;
    for (const auto& [scene, by_id] : entity_events) {
        for (const auto& [id, events] : by_id) {
            const bool existed_before = events.first != EntityEventKind::Added;
            const bool exists_after = events.last != EntityEventKind::Removed;
            if (!existed_before && exists_after) {
                added_by_scene[scene].push_back(id);
            } else if (existed_before && !exists_after) {
                removed_by_scene[scene].push_back(id);
            } else if (existed_before && exists_after) {
                changed_candidates[scene].insert(id);
            }
        }
    }

    std::map<std::string,
             std::map<std::string,
                      std::map<std::string, std::map<std::string, DiffFieldPair, std::less<>>,
                               std::less<>>,
                      std::less<>>,
             std::less<>>
        changed_by_scene;
    for (const auto& [key, pair] : field_pairs) {
        const auto candidates = changed_candidates.find(key.scene);
        if (candidates == changed_candidates.end() || !candidates->second.contains(key.entity)) {
            continue;
        }
        const auto differs = pair_differs(store, pair);
        if (!differs) {
            return differs.error();
        }
        if (!differs.value()) {
            continue;
        }
        changed_by_scene[key.scene][key.entity][key.component].emplace(key.pointer, pair);
    }

    std::vector<std::string> added_files;
    std::vector<std::string> removed_files;
    std::vector<ChangedFileLines> changed_files;
    for (const auto& [path, pair] : file_pairs) {
        const std::optional<std::string>& before_opt = pair.before;
        const std::optional<std::string>& after_opt = pair.after;
        if (before_opt == after_opt) {
            continue;
        }
        if (!before_opt.has_value() && after_opt.has_value()) {
            added_files.push_back(path);
        } else if (before_opt.has_value() && !after_opt.has_value()) {
            removed_files.push_back(path);
        } else if (before_opt.has_value() && after_opt.has_value()) {
            if (changed_files.size() < kDiffListLimit) {
                auto lines = changed_hashes_lines(store, before_opt.value(), after_opt.value());
                if (!lines) {
                    return lines.error();
                }
                changed_files.push_back(ChangedFileLines{path, std::move(lines).value()});
            } else {
                changed_files.push_back(ChangedFileLines{path, std::string()});
            }
        }
    }

    json::Object scenes_out;
    std::int64_t scene_count = 0;
    for (const auto& [scene, by_id] : entity_events) {
        const auto added_it = added_by_scene.find(scene);
        const auto removed_it = removed_by_scene.find(scene);
        const auto changed_it = changed_by_scene.find(scene);
        const bool has_added = added_it != added_by_scene.end() && !added_it->second.empty();
        const bool has_removed =
            removed_it != removed_by_scene.end() && !removed_it->second.empty();
        const bool has_changed =
            changed_it != changed_by_scene.end() && !changed_it->second.empty();
        if (!has_added && !has_removed && !has_changed) {
            continue;
        }
        ++scene_count;
        if (scenes_out.size() == kDiffListLimit) {
            continue;
        }
        json::Object scene_obj;
        std::int64_t added_total = 0;
        std::int64_t removed_total = 0;
        std::int64_t changed_total = 0;
        if (has_added) {
            const std::vector<std::string>& added = added_it->second;
            added_total = static_cast<std::int64_t>(added.size());
            json::Array list;
            for (const std::string& id : added) {
                if (list.size() == kDiffListLimit) {
                    break;
                }
                list.emplace_back(id);
            }
            scene_obj["added"] = json::Value(std::move(list));
        }
        if (has_removed) {
            const std::vector<std::string>& removed = removed_it->second;
            removed_total = static_cast<std::int64_t>(removed.size());
            json::Array list;
            for (const std::string& id : removed) {
                if (list.size() == kDiffListLimit) {
                    break;
                }
                list.emplace_back(id);
            }
            scene_obj["removed"] = json::Value(std::move(list));
        }
        if (has_changed) {
            const auto& changed_map = changed_it->second;
            changed_total = static_cast<std::int64_t>(changed_map.size());
            json::Object changed_out;
            for (const auto& [id, components] : changed_map) {
                if (changed_out.size() == kDiffListLimit) {
                    break;
                }
                json::Object components_out;
                for (const auto& [component, pointers] : components) {
                    if (components_out.size() == kDiffListLimit) {
                        break;
                    }
                    if (!values) {
                        json::Array list;
                        for (const auto& [pointer, pair] : pointers) {
                            (void)pair;
                            if (list.size() == kDiffListLimit) {
                                break;
                            }
                            list.emplace_back(pointer);
                        }
                        components_out[component] = json::Value(std::move(list));
                    } else {
                        json::Object list;
                        for (const auto& [pointer, pair] : pointers) {
                            if (list.size() == kDiffListLimit) {
                                break;
                            }
                            json::Value before;
                            const std::optional<json::Value>& before_opt = pair.before;
                            if (before_opt.has_value()) {
                                auto resolved = resolve_capped(store, before_opt.value());
                                if (!resolved) {
                                    return resolved.error();
                                }
                                before = std::move(resolved).value();
                            }
                            json::Value after;
                            const std::optional<json::Value>& after_opt = pair.after;
                            if (after_opt.has_value()) {
                                auto resolved = resolve_capped(store, after_opt.value());
                                if (!resolved) {
                                    return resolved.error();
                                }
                                after = std::move(resolved).value();
                            }
                            json::Array span;
                            span.push_back(std::move(before));
                            span.push_back(std::move(after));
                            list[pointer] = json::Value(std::move(span));
                        }
                        components_out[component] = json::Value(std::move(list));
                    }
                }
                changed_out[id] = json::Value(std::move(components_out));
            }
            scene_obj["changed"] = json::Value(std::move(changed_out));
        }
        json::Object counts;
        counts["added"] = added_total;
        counts["removed"] = removed_total;
        counts["changed"] = changed_total;
        scene_obj["counts"] = json::Value(std::move(counts));
        scenes_out[scene] = json::Value(std::move(scene_obj));
    }

    json::Object out;
    out["entries"] = entry_count;
    out["files"] = files_diff_json(added_files, removed_files, changed_files);
    out["scenes"] = json::Value(std::move(scenes_out));
    out["scene_count"] = scene_count;
    return json::Value(std::move(out));
}

} // namespace slash::command
