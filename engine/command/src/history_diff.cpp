#include "history_diff.hpp"

#include "slash/core/text.hpp"
#include "slash/history/revert.hpp"
#include "slash/history/text_diff.hpp"
#include "slash/world/scene.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <memory>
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
        entry["lines"] = "+" + std::to_string(file.added) + " -" + std::to_string(file.removed);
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

json::Value side_world_json(const std::optional<history::SnapshotWorld>& world) {
    if (!world.has_value()) {
        return json::Value();
    }
    json::Object out;
    out["scene"] = world->scene;
    out["unsaved"] = world->unsaved;
    return json::Value(std::move(out));
}

Result<std::string> read_side_text(const SnapshotSide& side, const std::string& path) {
    if (!side.read) {
        return std::string();
    }
    const auto bytes = side.read(path);
    if (!bytes) {
        return bytes.error();
    }
    return bytes.value().value_or(std::string());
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
        const auto before = read_side_text(from, path);
        if (!before) {
            return before.error();
        }
        const auto after = read_side_text(to, path);
        if (!after) {
            return after.error();
        }
        const auto [plus, minus] = history::line_counts(before.value(), after.value());
        changed.push_back(ChangedFileLines{path, plus, minus});
    }
    for (const auto& [path, hash] : from.files) {
        (void)hash;
        if (!to.files.contains(path)) {
            removed.push_back(path);
        }
    }
    return files_diff_json(added, removed, changed);
}

} // namespace

Result<SnapshotSide> snapshot_side(const history::Store& store, const json::Value& manifest) {
    SnapshotSide side;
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
        auto bytes = store.get(json::string_at(*world, "object"));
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
    const auto hashes =
        std::make_shared<std::map<std::string, std::string, std::less<>>>(side.files);
    const history::Store* const store_ptr = &store;
    side.read = [store_ptr, hashes](const std::string& path) -> Result<std::optional<std::string>> {
        const auto found = hashes->find(path);
        if (found == hashes->end()) {
            return std::optional<std::string>();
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
    auto files = diff_side_files(from, to);
    if (!files) {
        return files.error();
    }
    json::Object out;
    out["files"] = std::move(files).value();
    json::Object world;
    world["from"] = side_world_json(from.world);
    world["to"] = side_world_json(to.world);
    const std::optional<history::SnapshotWorld>& from_snapshot = from.world;
    const std::optional<history::SnapshotWorld>& to_snapshot = to.world;
    if (from_snapshot.has_value() && to_snapshot.has_value()) {
        json::Value entities =
            world::diff_scenes(components, from_snapshot->content, to_snapshot->content);
        if (entities.is_object() && entities.as_object().size() != 0) {
            world["entities"] = std::move(entities);
        }
    }
    out["world"] = std::move(world);
    return json::Value(std::move(out));
}

} // namespace slash::command
