#include "history_diff.hpp"

#include "slash/core/text.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/revert.hpp"
#include "slash/history/text_diff.hpp"
#include "slash/world/scene.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <limits>
#include <memory>
#include <ranges>
#include <set>
#include <utility>

namespace slash::command {

namespace {

// A resolved JSON value as history.show and history.diff print it: values over the inline limit
// are cut to a UTF-8-safe prefix with their full byte size.
json::Value cut_inline(json::Value value) {
    const std::string compact = json::write(value, json::Style::Compact);
    if (compact.size() <= history::kInlineValueBytes) {
        return value;
    }
    std::size_t cut = history::kInlineValueBytes;
    while (cut > 0 && (static_cast<unsigned char>(compact[cut]) & 0xC0U) == 0x80U) {
        --cut;
    }
    std::string text = compact.substr(0, cut) + "…(" + std::to_string(compact.size()) + " bytes)";
    return text;
}

} // namespace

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
                    json::Value missing(json::Object{{"missing", found->second.as_string()}});
                    return missing;
                }
                auto parsed = history::load_objects(store, value);
                if (!parsed) {
                    return parsed.error();
                }
                return cut_inline(std::move(parsed).value());
            }
        }
        json::Value out(json::Object{});
        for (const auto& [key, item] : object) {
            auto resolved = resolve_object_refs(store, item);
            if (!resolved) {
                return resolved.error();
            }
            out[key] = std::move(resolved).value();
        }
        return out;
    }
    if (value.is_array()) {
        json::Value out(json::Array{});
        for (const json::Value& item : value.as_array()) {
            auto resolved = resolve_object_refs(store, item);
            if (!resolved) {
                return resolved.error();
            }
            out.push_back(std::move(resolved).value());
        }
        return out;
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
    return files;
}

namespace {

struct DiffFieldPair {
    std::optional<json::Value> before;
    std::optional<json::Value> after;
};

struct DiffFilePair {
    std::optional<std::string> before;
    std::optional<std::string> after;
};

enum class EntityEventKind : std::uint8_t { Added, Removed, Changed };

struct ComponentEvent {
    std::string pointer;
    std::optional<json::Value> before;
    std::optional<json::Value> after;
};

struct EntityEvents {
    bool seen = false;
    EntityEventKind first = EntityEventKind::Changed;
    EntityEventKind last = EntityEventKind::Changed;
    std::map<std::string, std::vector<ComponentEvent>, std::less<>> component_events;
    std::optional<std::string> missing_hash;
};

struct ChangedEntity {
    std::map<std::string, std::map<std::string, DiffFieldPair, std::less<>>, std::less<>>
        components;
    std::optional<std::string> missing_hash;
};

using ComponentView = std::map<std::string, std::optional<json::Value>, std::less<>>;
using FieldPairMap = std::map<std::string, DiffFieldPair, std::less<>>;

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

void note_missing(std::optional<std::string>& missing, const std::string& hash) {
    if (!missing.has_value()) {
        missing = hash;
    }
}

Result<std::optional<json::Value>> load_stored_object(const history::Store& store,
                                                      const std::string& hash,
                                                      std::optional<std::string>& missing) {
    if (!store.has(hash)) {
        note_missing(missing, hash);
        return std::optional<json::Value>();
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
    return std::optional<json::Value>(std::move(parsed).value());
}

// `value` itself, or the object a {"$object": hash} reference names (absent when it is missing).
Result<std::optional<json::Value>> deref_value(const history::Store& store,
                                               const json::Value& value,
                                               std::optional<std::string>& missing) {
    if (!is_object_ref(value)) {
        return std::optional<json::Value>(value);
    }
    const std::string& hash = value.as_object().find("$object")->second.as_string();
    return load_stored_object(store, hash, missing);
}

struct DerefView {
    const json::Value* value = nullptr;
    std::optional<json::Value> owned;
};

Result<DerefView> deref_for_diff(const history::Store& store, const json::Value& value,
                                 std::optional<std::string>& missing) {
    DerefView out;
    if (!is_object_ref(value)) {
        out.value = &value;
        return out;
    }
    const std::string& hash = value.as_object().find("$object")->second.as_string();
    auto loaded = load_stored_object(store, hash, missing);
    if (!loaded) {
        return loaded.error();
    }
    std::optional<json::Value>& resolved = loaded.value();
    if (!resolved.has_value()) {
        return out;
    }
    out.owned = std::move(resolved).value();
    out.value = &out.owned.value();
    return out;
}

Result<std::optional<json::Value>> resolve_deep(const history::Store& store,
                                                const json::Value& value,
                                                std::optional<std::string>& missing) {
    if (is_object_ref(value)) {
        const std::string& hash = value.as_object().find("$object")->second.as_string();
        return load_stored_object(store, hash, missing);
    }
    if (value.is_object()) {
        json::Object out;
        for (const auto& [key, item] : value.as_object()) {
            auto resolved = resolve_deep(store, item, missing);
            if (!resolved) {
                return resolved.error();
            }
            std::optional<json::Value>& resolved_opt = resolved.value();
            if (!resolved_opt.has_value()) {
                return std::optional<json::Value>();
            }
            out[key] = std::move(resolved_opt).value();
        }
        return std::optional<json::Value>(json::Value(std::move(out)));
    }
    if (value.is_array()) {
        json::Array out;
        for (const json::Value& item : value.as_array()) {
            auto resolved = resolve_deep(store, item, missing);
            if (!resolved) {
                return resolved.error();
            }
            std::optional<json::Value>& resolved_opt = resolved.value();
            if (!resolved_opt.has_value()) {
                return std::optional<json::Value>();
            }
            out.push_back(std::move(resolved_opt).value());
        }
        return std::optional<json::Value>(json::Value(std::move(out)));
    }
    return std::optional<json::Value>(value);
}

Result<std::optional<json::Value>> resolve_capped(const history::Store& store,
                                                  const json::Value& value,
                                                  std::optional<std::string>& missing) {
    auto resolved = resolve_deep(store, value, missing);
    if (!resolved) {
        return resolved.error();
    }
    std::optional<json::Value>& resolved_opt = resolved.value();
    if (!resolved_opt.has_value()) {
        return std::optional<json::Value>();
    }
    return std::optional<json::Value>(cut_inline(std::move(resolved_opt).value()));
}

std::optional<std::size_t> pointer_array_index(std::string_view text) {
    if (text.empty() || (text.size() > 1 && text.front() == '0')) {
        return std::nullopt;
    }
    std::size_t result = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const auto digit = static_cast<std::size_t>(c - '0');
        if (result > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
            return std::nullopt;
        }
        result = (result * 10) + digit;
    }
    return result;
}

std::vector<std::string> pointer_segments(std::string_view pointer) {
    std::vector<std::string> segments;
    if (pointer.empty() || pointer.front() != '/') {
        return segments;
    }
    std::size_t start = 1;
    while (true) {
        const std::size_t slash = pointer.find('/', start);
        const std::string_view segment = slash == std::string_view::npos
                                             ? pointer.substr(start)
                                             : pointer.substr(start, slash - start);
        segments.push_back(json::pointer_unescape(segment));
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    return segments;
}

bool set_pointer_value(json::Value& root, std::string_view pointer, json::Value value) {
    if (pointer.empty()) {
        root = std::move(value);
        return true;
    }
    if (pointer.front() != '/') {
        return false;
    }
    const std::vector<std::string> segments = pointer_segments(pointer);
    json::Value* current = &root;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const std::string& key = segments[i];
        const bool last = i + 1 == segments.size();
        if (current->is_array()) {
            const std::optional<std::size_t> index = pointer_array_index(key);
            if (!index.has_value() || index.value() >= current->as_array().size()) {
                return false;
            }
            json::Value& child = current->as_array()[index.value()];
            if (last) {
                child = std::move(value);
                return true;
            }
            if (!child.is_object() && !child.is_array()) {
                child = json::Object{};
            }
            current = &child;
            continue;
        }
        if (!current->is_object()) {
            *current = json::Object{};
        }
        if (last) {
            current->as_object()[key] = std::move(value);
            return true;
        }
        json::Value& child = current->as_object()[key];
        if (!child.is_object() && !child.is_array()) {
            child = json::Object{};
        }
        current = &child;
    }
    return true;
}

void remove_pointer_value(json::Value& root, std::string_view pointer) {
    if (pointer.empty()) {
        root = json::Value();
        return;
    }
    if (pointer.front() != '/') {
        return;
    }
    const std::vector<std::string> segments = pointer_segments(pointer);
    json::Value* current = &root;
    for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
        const std::string& key = segments[i];
        if (current->is_object()) {
            const auto found = current->as_object().find(key);
            if (found == current->as_object().end()) {
                return;
            }
            current = &found->second;
        } else if (current->is_array()) {
            const std::optional<std::size_t> index = pointer_array_index(key);
            if (!index.has_value() || index.value() >= current->as_array().size()) {
                return;
            }
            current = &current->as_array()[index.value()];
        } else {
            return;
        }
    }
    const std::string& last = segments.back();
    if (current->is_object()) {
        current->as_object().erase(last);
    } else if (current->is_array()) {
        const std::optional<std::size_t> index = pointer_array_index(last);
        if (index.has_value() && index.value() < current->as_array().size()) {
            current->as_array().erase(current->as_array().begin() +
                                      static_cast<std::ptrdiff_t>(index.value()));
        }
    }
}

bool pointer_is_ancestor(std::string_view ancestor, std::string_view pointer) {
    if (ancestor == pointer) {
        return true;
    }
    if (ancestor.empty()) {
        return true;
    }
    return pointer.size() > ancestor.size() && pointer.starts_with(ancestor) &&
           pointer[ancestor.size()] == '/';
}

bool pointer_is_strict_ancestor(std::string_view ancestor, std::string_view pointer) {
    return ancestor != pointer && pointer_is_ancestor(ancestor, pointer);
}

Result<void> apply_view_event(const history::Store& store, const std::string& pointer,
                              const std::optional<json::Value>& side, ComponentView& view,
                              std::optional<std::string>& missing) {
    auto found = view.end();
    for (auto it = view.begin(); it != view.end(); ++it) {
        if (pointer_is_ancestor(it->first, pointer)) {
            found = it;
            break;
        }
    }
    if (found != view.end()) {
        const std::string& ancestor = found->first;
        if (ancestor == pointer) {
            found->second = side;
            return {};
        }
        const std::string relative = pointer.substr(ancestor.size());
        std::optional<json::Value>& target = found->second;
        // Patching inside a stored value (setting or removing a key) needs its bytes.
        if (target.has_value() && is_object_ref(target.value())) {
            const std::string& hash =
                target.value().as_object().find("$object")->second.as_string();
            auto loaded = load_stored_object(store, hash, missing);
            if (!loaded) {
                return loaded.error();
            }
            std::optional<json::Value>& resolved = loaded.value();
            if (!resolved.has_value()) {
                return {};
            }
            target = std::move(resolved).value();
        }
        if (!side.has_value()) {
            if (target.has_value() && (target.value().is_object() || target.value().is_array())) {
                remove_pointer_value(target.value(), relative);
            }
            return {};
        }
        if (!target.has_value()) {
            target = json::Value(json::Object{});
        }
        if (!target.value().is_object() && !target.value().is_array()) {
            target.value() = json::Value(json::Object{});
        }
        (void)set_pointer_value(target.value(), relative, side.value());
        return {};
    }
    for (auto it = view.begin(); it != view.end();) {
        if (pointer_is_strict_ancestor(pointer, it->first)) {
            it = view.erase(it);
        } else {
            ++it;
        }
    }
    view[pointer] = side;
    return {};
}

Result<void> build_view(const history::Store& store, const std::vector<ComponentEvent>& events,
                        bool from, ComponentView& view, std::optional<std::string>& missing) {
    if (from) {
        for (const ComponentEvent& event : std::views::reverse(events)) {
            auto applied = apply_view_event(store, event.pointer, event.before, view, missing);
            if (!applied) {
                return applied.error();
            }
            if (missing.has_value()) {
                return {};
            }
        }
    } else {
        for (const ComponentEvent& event : events) {
            auto applied = apply_view_event(store, event.pointer, event.after, view, missing);
            if (!applied) {
                return applied.error();
            }
            if (missing.has_value()) {
                return {};
            }
        }
    }
    return {};
}

Result<bool> values_same(const history::Store& store, const json::Value& a, const json::Value& b,
                         std::optional<std::string>& missing) {
    const bool a_ref = is_object_ref(a);
    const bool b_ref = is_object_ref(b);
    if (a_ref && b_ref) {
        return a.as_object().find("$object")->second.as_string() ==
               b.as_object().find("$object")->second.as_string();
    }
    if (a_ref) {
        const std::string& hash = a.as_object().find("$object")->second.as_string();
        auto loaded = load_stored_object(store, hash, missing);
        if (!loaded) {
            return loaded.error();
        }
        std::optional<json::Value>& resolved = loaded.value();
        if (!resolved.has_value()) {
            return false;
        }
        return values_same(store, resolved.value(), b, missing);
    }
    if (b_ref) {
        const std::string& hash = b.as_object().find("$object")->second.as_string();
        auto loaded = load_stored_object(store, hash, missing);
        if (!loaded) {
            return loaded.error();
        }
        std::optional<json::Value>& resolved = loaded.value();
        if (!resolved.has_value()) {
            return false;
        }
        return values_same(store, a, resolved.value(), missing);
    }
    if (a.is_object() && b.is_object()) {
        const json::Object& a_object = a.as_object();
        const json::Object& b_object = b.as_object();
        if (a_object.size() != b_object.size()) {
            return false;
        }
        for (const auto& [key, item] : a_object) {
            const auto found = b_object.find(key);
            if (found == b_object.end()) {
                return false;
            }
            auto same = values_same(store, item, found->second, missing);
            if (!same) {
                return same.error();
            }
            if (missing.has_value() || !same.value()) {
                return same.value();
            }
        }
        return true;
    }
    if (a.is_array() && b.is_array()) {
        const json::Array& a_array = a.as_array();
        const json::Array& b_array = b.as_array();
        if (a_array.size() != b_array.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a_array.size(); ++i) {
            auto same = values_same(store, a_array[i], b_array[i], missing);
            if (!same) {
                return same.error();
            }
            if (missing.has_value() || !same.value()) {
                return same.value();
            }
        }
        return true;
    }
    return a == b;
}

Result<void> diff_pointer_values(const history::Store& store, const std::string& pointer,
                                 const std::optional<json::Value>& from_value,
                                 const std::optional<json::Value>& to_value, FieldPairMap& out,
                                 std::optional<std::string>& missing) {
    if (!from_value.has_value() && !to_value.has_value()) {
        return {};
    }
    if (from_value.has_value() && to_value.has_value()) {
        auto same = values_same(store, from_value.value(), to_value.value(), missing);
        if (!same) {
            return same.error();
        }
        if (missing.has_value() || same.value()) {
            return {};
        }
    }
    if (!from_value.has_value() || !to_value.has_value()) {
        DiffFieldPair pair;
        pair.before = from_value;
        pair.after = to_value;
        out.emplace(pointer, std::move(pair));
        return {};
    }
    auto from_loaded = deref_for_diff(store, from_value.value(), missing);
    if (!from_loaded) {
        return from_loaded.error();
    }
    if (missing.has_value()) {
        return {};
    }
    auto to_loaded = deref_for_diff(store, to_value.value(), missing);
    if (!to_loaded) {
        return to_loaded.error();
    }
    if (missing.has_value()) {
        return {};
    }
    const DerefView& from_view = from_loaded.value();
    const DerefView& to_view = to_loaded.value();
    const std::optional<json::Value>& from_owned = from_view.owned;
    const std::optional<json::Value>& to_owned = to_view.owned;
    const json::Value* from_resolved = from_view.value;
    const json::Value* to_resolved = to_view.value;
    if (from_owned.has_value()) {
        from_resolved = &from_owned.value();
    }
    if (to_owned.has_value()) {
        to_resolved = &to_owned.value();
    }
    if (from_resolved == nullptr || to_resolved == nullptr) {
        return {};
    }
    if (from_resolved->is_object() && to_resolved->is_object()) {
        std::set<std::string, std::less<>> keys;
        for (const auto& [key, item] : from_resolved->as_object()) {
            (void)item;
            keys.insert(key);
        }
        for (const auto& [key, item] : to_resolved->as_object()) {
            (void)item;
            keys.insert(key);
        }
        for (const std::string& key : keys) {
            std::optional<json::Value> child_from;
            std::optional<json::Value> child_to;
            const json::Value* from_member = from_resolved->find(key);
            if (from_member != nullptr) {
                child_from = *from_member;
            }
            const json::Value* to_member = to_resolved->find(key);
            if (to_member != nullptr) {
                child_to = *to_member;
            }
            auto child = diff_pointer_values(store, pointer + "/" + json::pointer_escape(key),
                                             child_from, child_to, out, missing);
            if (!child) {
                return child.error();
            }
            if (missing.has_value()) {
                return {};
            }
        }
        return {};
    }
    DiffFieldPair pair;
    pair.before = from_value;
    pair.after = to_value;
    out.emplace(pointer, std::move(pair));
    return {};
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
    const std::optional<std::string>& before_opt = before.value();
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
    const std::optional<std::string>& after_opt = after.value();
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
    return out;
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

bool entity_has_component(const json::Value& scene, const std::string& id,
                          const std::string& component) {
    const json::Value* entities = scene.find("entities");
    if (entities == nullptr || !entities->is_object()) {
        return false;
    }
    const json::Value* entity = entities->find(id);
    if (entity == nullptr || !entity->is_object()) {
        return false;
    }
    const json::Value* components = entity->find("components");
    if (components == nullptr || !components->is_object()) {
        return false;
    }
    const json::Value* value = components->find(component);
    return value != nullptr && !value->is_null();
}

// Post-processes diff_scenes' output into an entry range's scene shape, with no field values and
// every list and map cut to kDiffListLimit. A component only one side has is listed as "".
json::Value scene_changes_json(const json::Value& raw, const json::Value& from_content,
                               const json::Value& to_content) {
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
                const bool from_has = entity_has_component(from_content, id, component);
                const bool to_has = entity_has_component(to_content, id, component);
                if (from_has != to_has) {
                    pointers.emplace_back("");
                } else if (fields.is_object()) {
                    for (const auto& [field, value] : fields.as_object()) {
                        (void)value;
                        if (pointers.size() == kDiffListLimit) {
                            break;
                        }
                        pointers.emplace_back("/" + json::pointer_escape(field));
                    }
                }
                if (pointers.empty()) {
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
    return scene;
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
    json::Value out(json::Object{});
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
        const json::Value scene =
            scene_changes_json(raw, from_snapshot->content, to_snapshot->content);
        if (!scene_changes_empty(scene)) {
            world["entities"] = scene;
        }
    }
    out["world"] = json::Value(std::move(world));
    return out;
}

Result<json::Value> sum_entries(const history::Store& store,
                                const std::vector<const history::Entry*>& ordered, std::size_t from,
                                std::size_t to, bool values) {
    std::map<std::string, std::map<std::string, EntityEvents, std::less<>>, std::less<>>
        entity_events;
    std::map<std::string, DiffFilePair, std::less<>> file_pairs;
    std::int64_t entry_count = 0;

    const auto note_event = [&](const std::string& scene, const std::string& id,
                                EntityEventKind kind) {
        EntityEvents& state = entity_events[scene][id];
        if (!state.seen) {
            state.seen = true;
            state.first = kind;
        }
        state.last = kind;
    };

    const auto add_form_events = [&](const std::string& scene, const std::string& id,
                                     const json::Value& form, bool added) -> Result<void> {
        EntityEvents& state = entity_events[scene][id];
        auto loaded = deref_value(store, form, state.missing_hash);
        if (!loaded) {
            return loaded.error();
        }
        std::optional<json::Value>& resolved = loaded.value();
        if (!resolved.has_value()) {
            return {};
        }
        const json::Value& entity_form = resolved.value();
        if (!entity_form.is_object()) {
            return {};
        }
        // The entity's own keys (such as "extends") go under "$entity", a pointer each, as the
        // recorder diffs them.
        for (const auto& [key, value] : entity_form.as_object()) {
            if (key == "components") {
                continue;
            }
            ComponentEvent other_event;
            other_event.pointer = "/" + json::pointer_escape(key);
            if (added) {
                other_event.after = value;
            } else {
                other_event.before = value;
            }
            state.component_events["$entity"].push_back(std::move(other_event));
        }
        const json::Value* components = entity_form.find("components");
        if (components == nullptr || !components->is_object()) {
            return {};
        }
        for (const auto& [name, value] : components->as_object()) {
            ComponentEvent event;
            event.pointer = "";
            if (added) {
                event.after = value;
            } else {
                event.before = value;
            }
            state.component_events[name].push_back(std::move(event));
        }
        return {};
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
                        note_event(scene, id, EntityEventKind::Added);
                        auto result = add_form_events(scene, id, form, true);
                        if (!result) {
                            return result.error();
                        }
                    }
                }
                if (const json::Value* removed = world->find("removed");
                    removed != nullptr && removed->is_object()) {
                    for (const auto& [id, form] : removed->as_object()) {
                        note_event(scene, id, EntityEventKind::Removed);
                        auto result = add_form_events(scene, id, form, false);
                        if (!result) {
                            return result.error();
                        }
                    }
                }
                if (const json::Value* changed = world->find("changed");
                    changed != nullptr && changed->is_object()) {
                    for (const auto& [id, components] : changed->as_object()) {
                        note_event(scene, id, EntityEventKind::Changed);
                        if (!components.is_object()) {
                            continue;
                        }
                        EntityEvents& state = entity_events[scene][id];
                        for (const auto& [component, fields] : components.as_object()) {
                            if (!fields.is_object()) {
                                continue;
                            }
                            for (const auto& [pointer, pair] : fields.as_object()) {
                                if (!pair.is_object()) {
                                    continue;
                                }
                                ComponentEvent event;
                                event.pointer = pointer;
                                if (const json::Value* before = pair.find("before");
                                    before != nullptr) {
                                    event.before = *before;
                                }
                                if (const json::Value* after = pair.find("after");
                                    after != nullptr) {
                                    event.after = *after;
                                }
                                state.component_events[component].push_back(std::move(event));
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
    std::map<std::string, std::map<std::string, ChangedEntity, std::less<>>, std::less<>>
        changed_by_scene;
    const std::optional<json::Value> kAbsent;
    for (const auto& [scene, by_id] : entity_events) {
        for (const auto& [id, events] : by_id) {
            const bool existed_before = events.first != EntityEventKind::Added;
            const bool exists_after = events.last != EntityEventKind::Removed;
            if (!existed_before && exists_after) {
                added_by_scene[scene].push_back(id);
            } else if (existed_before && !exists_after) {
                removed_by_scene[scene].push_back(id);
            } else if (existed_before && exists_after) {
                ChangedEntity changed;
                std::optional<std::string> missing = events.missing_hash;
                if (!missing.has_value()) {
                    for (const auto& [component, event_list] : events.component_events) {
                        ComponentView from_view;
                        ComponentView to_view;
                        auto built_from = build_view(store, event_list, true, from_view, missing);
                        if (!built_from) {
                            return built_from.error();
                        }
                        if (missing.has_value()) {
                            break;
                        }
                        auto built_to = build_view(store, event_list, false, to_view, missing);
                        if (!built_to) {
                            return built_to.error();
                        }
                        if (missing.has_value()) {
                            break;
                        }
                        std::set<std::string, std::less<>> all_keys;
                        for (const auto& [key, value] : from_view) {
                            (void)value;
                            all_keys.insert(key);
                        }
                        for (const auto& [key, value] : to_view) {
                            (void)value;
                            all_keys.insert(key);
                        }
                        FieldPairMap pointers;
                        for (const std::string& key : all_keys) {
                            bool has_ancestor = false;
                            for (const std::string& other : all_keys) {
                                if (other != key && pointer_is_strict_ancestor(other, key)) {
                                    has_ancestor = true;
                                    break;
                                }
                            }
                            if (has_ancestor) {
                                continue;
                            }
                            const auto from_it = from_view.find(key);
                            const auto to_it = to_view.find(key);
                            const std::optional<json::Value>& from_val =
                                from_it != from_view.end() ? from_it->second : kAbsent;
                            const std::optional<json::Value>& to_val =
                                to_it != to_view.end() ? to_it->second : kAbsent;
                            auto diffed = diff_pointer_values(store, key, from_val, to_val,
                                                              pointers, missing);
                            if (!diffed) {
                                return diffed.error();
                            }
                            if (missing.has_value()) {
                                break;
                            }
                        }
                        if (missing.has_value()) {
                            break;
                        }
                        if (!pointers.empty()) {
                            changed.components[component] = std::move(pointers);
                        }
                    }
                }
                if (missing.has_value()) {
                    changed.missing_hash = missing;
                }
                if (changed.missing_hash.has_value() || !changed.components.empty()) {
                    changed_by_scene[scene][id] = std::move(changed);
                }
            }
        }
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
        (void)by_id;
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
            for (const auto& [id, entity] : changed_map) {
                if (changed_out.size() == kDiffListLimit) {
                    break;
                }
                std::optional<std::string> missing = entity.missing_hash;
                json::Object components_out;
                if (!missing.has_value()) {
                    for (const auto& [component, pointers] : entity.components) {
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
                            continue;
                        }
                        json::Object list;
                        for (const auto& [pointer, pair] : pointers) {
                            if (list.size() == kDiffListLimit) {
                                break;
                            }
                            json::Value before;
                            const std::optional<json::Value>& before_opt = pair.before;
                            if (before_opt.has_value()) {
                                auto resolved = resolve_capped(store, before_opt.value(), missing);
                                if (!resolved) {
                                    return resolved.error();
                                }
                                if (missing.has_value()) {
                                    break;
                                }
                                std::optional<json::Value>& resolved_opt = resolved.value();
                                if (resolved_opt.has_value()) {
                                    before = std::move(resolved_opt).value();
                                }
                            }
                            json::Value after;
                            const std::optional<json::Value>& after_opt = pair.after;
                            if (after_opt.has_value()) {
                                auto resolved = resolve_capped(store, after_opt.value(), missing);
                                if (!resolved) {
                                    return resolved.error();
                                }
                                if (missing.has_value()) {
                                    break;
                                }
                                std::optional<json::Value>& resolved_opt = resolved.value();
                                if (resolved_opt.has_value()) {
                                    after = std::move(resolved_opt).value();
                                }
                            }
                            json::Array span;
                            span.push_back(std::move(before));
                            span.push_back(std::move(after));
                            list[pointer] = json::Value(std::move(span));
                        }
                        if (missing.has_value()) {
                            break;
                        }
                        components_out[component] = json::Value(std::move(list));
                    }
                }
                if (missing.has_value()) {
                    json::Object missing_obj;
                    missing_obj["missing"] = missing.value();
                    changed_out[id] = json::Value(std::move(missing_obj));
                } else {
                    changed_out[id] = json::Value(std::move(components_out));
                }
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

    json::Value out(json::Object{});
    out["entries"] = entry_count;
    out["files"] = files_diff_json(added_files, removed_files, changed_files);
    out["scenes"] = json::Value(std::move(scenes_out));
    out["scene_count"] = scene_count;
    return out;
}

} // namespace slash::command
