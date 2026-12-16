#include "slash/command/history.hpp"

#include "params.hpp"

#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"
#include "slash/history/text_diff.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

json::Value string_param(std::string_view description) {
    json::Value schema;
    schema["type"] = "string";
    schema["description"] = description;
    return schema;
}

json::Value no_params_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    return schema;
}

history::Recorder* require_recorder(Session& session, Reply& failure) {
    history::Recorder* recorder = session.options().history;
    if (recorder == nullptr) {
        failure = Reply::failure(code::kInvalidArgument, "history is off for this session");
        return nullptr;
    }
    if (auto scanned = recorder->maybe_scan(); !scanned) {
        failure = Reply::failure(scanned.error());
        return nullptr;
    }
    return recorder;
}

std::vector<std::string> all_entry_ids(const std::vector<history::Change>& changes) {
    std::vector<std::string> ids;
    for (const history::Change& change : changes) {
        for (const history::Entry& entry : change.entries) {
            ids.push_back(entry.id);
        }
    }
    return ids;
}

struct Summary {
    const history::Change* change = nullptr;
    std::string id;
    std::string time;
    std::string until;
    std::string client;
    std::string label;
    std::int64_t entries = 0;
    std::set<std::string, std::less<>> added;
    std::set<std::string, std::less<>> removed;
    std::set<std::string, std::less<>> changed;
    std::set<std::string, std::less<>> files;

    [[nodiscard]] bool touches_entity(std::string_view entity) const {
        return added.contains(entity) || removed.contains(entity) || changed.contains(entity);
    }

    [[nodiscard]] json::Value to_json() const {
        json::Object out;
        out["id"] = id;
        out["time"] = time;
        out["until"] = until;
        out["client"] = client;
        out["label"] = label;
        out["entries"] = entries;
        out["added"] = static_cast<std::int64_t>(added.size());
        out["removed"] = static_cast<std::int64_t>(removed.size());
        out["changed"] = static_cast<std::int64_t>(changed.size());
        std::set<std::string, std::less<>> entities;
        entities.insert(added.begin(), added.end());
        entities.insert(removed.begin(), removed.end());
        entities.insert(changed.begin(), changed.end());
        json::Array names;
        for (const std::string& name : entities) {
            if (names.size() == 20) {
                break;
            }
            names.emplace_back(name);
        }
        out["entities"] = std::move(names);
        json::Array paths;
        for (const std::string& path : files) {
            if (paths.size() == 20) {
                break;
            }
            paths.emplace_back(path);
        }
        out["files"] = std::move(paths);
        return json::Value(std::move(out));
    }
};

Summary summarize(const history::Change& change, const std::vector<std::string>& all_ids) {
    Summary summary;
    summary.change = &change;
    summary.id = change.id().empty() ? std::string() : history::short_id(change.id(), all_ids);
    summary.label = change.label;
    summary.entries = static_cast<std::int64_t>(change.entries.size());
    for (std::size_t i = 0; i < change.entries.size(); ++i) {
        const history::Entry& entry = change.entries[i];
        const json::Value& line = entry.line;
        const std::string& time = json::string_at(line, "time");
        if (i == 0) {
            summary.time = time;
            summary.client = json::string_at(line, "client");
        }
        summary.until = time;
        if (const json::Value* world = line.find("world"); world != nullptr && world->is_object()) {
            const auto collect = [&](std::string_view part,
                                     std::set<std::string, std::less<>>& into) {
                if (const json::Value* section = world->find(part);
                    section != nullptr && section->is_object()) {
                    for (const auto& [key, value] : section->as_object()) {
                        (void)value;
                        into.insert(key);
                    }
                }
            };
            collect("added", summary.added);
            collect("removed", summary.removed);
            collect("changed", summary.changed);
        }
        if (const json::Value* files = line.find("files"); files != nullptr && files->is_object()) {
            for (const auto& [path, pair] : files->as_object()) {
                (void)pair;
                summary.files.insert(path);
            }
        }
    }
    return summary;
}

struct IdResolution {
    bool ok = false;
    Reply failure;
    const history::Change* change = nullptr;
    std::vector<const history::Entry*> entries;
};

IdResolution resolve_id(const std::vector<history::Change>& changes,
                        const std::vector<std::string>& all_ids, std::string_view raw) {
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
    if (!hex) {
        result.failure =
            Reply::failure(code::kInvalidArgument, "no change or entry has an id starting with \"" +
                                                       std::string(raw) + "\"");
        return result;
    }
    struct Candidate {
        std::string id;
        bool whole_change = false;
        const history::Change* change = nullptr;
        const history::Entry* entry = nullptr;
    };
    std::map<std::string, Candidate, std::less<>> candidates;
    for (const history::Change& change : changes) {
        if (!change.entries.empty()) {
            Candidate candidate;
            candidate.id = change.id();
            candidate.whole_change = true;
            candidate.change = &change;
            candidates.emplace(candidate.id, std::move(candidate));
        }
    }
    for (const history::Change& change : changes) {
        for (const history::Entry& entry : change.entries) {
            if (candidates.contains(entry.id)) {
                continue;
            }
            Candidate candidate;
            candidate.id = entry.id;
            candidate.whole_change = false;
            candidate.change = &change;
            candidate.entry = &entry;
            candidates.emplace(candidate.id, std::move(candidate));
        }
    }
    std::vector<const Candidate*> matches;
    for (const auto& [id, candidate] : candidates) {
        if (id.starts_with(prefix)) {
            matches.push_back(&candidate);
        }
    }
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
            message += history::short_id(matches[i]->id, all_ids);
        }
        if (matches.size() > 5) {
            message += ", ...";
        }
        result.failure = Reply::failure(code::kInvalidArgument, std::move(message));
        return result;
    }
    const Candidate& match = *matches.front();
    result.ok = true;
    result.change = match.change;
    if (match.whole_change) {
        for (const history::Entry& entry : match.change->entries) {
            result.entries.push_back(&entry);
        }
    } else {
        result.entries.push_back(match.entry);
    }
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
                auto stored = store.get(found->second.as_string());
                if (!stored) {
                    return stored.error();
                }
                auto parsed = json::parse(stored.value());
                if (!parsed) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "history object " + found->second.as_string() +
                                          " is not JSON: " + parsed.error().message);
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

// One side of a file edit: the bytes, or why there are none.
struct FileSide {
    enum class State { Absent, Missing, Present };
    State state = State::Absent;
    std::string bytes;
};

Result<FileSide> read_file_side(const history::Store& store, const json::Value& side) {
    FileSide out;
    if (side.is_null()) {
        return out;
    }
    if (!side.is_string()) {
        return make_error(ErrorCode::InvalidArgument, "a history file's hash is not a string");
    }
    if (!store.has(side.as_string())) {
        out.state = FileSide::State::Missing;
        return out;
    }
    auto bytes = store.get(side.as_string());
    if (!bytes) {
        return bytes.error();
    }
    out.state = FileSide::State::Present;
    out.bytes = std::move(bytes).value();
    return out;
}

// A file's size, or null where the side doesn't exist or its object is gone.
json::Value side_bytes(const FileSide& side) {
    return side.state == FileSide::State::Present
               ? json::Value(static_cast<std::int64_t>(side.bytes.size()))
               : json::Value();
}

Result<json::Value> entry_json(const history::Store& store, const history::Entry& entry,
                               const std::vector<std::string>& all_ids, bool values, bool full) {
    json::Object out;
    out["id"] = history::short_id(entry.id, all_ids);
    const json::Value& line = entry.line;
    if (const json::Value* n = line.find("n"); n != nullptr && n->is_int()) {
        out["n"] = *n;
    } else {
        out["n"] = 0;
    }
    out["time"] = json::string_at(line, "time");
    out["command"] = json::string_at(line, "command");
    if (const json::Value* params = line.find("params"); params != nullptr) {
        out["params"] = *params;
    } else {
        out["params"] = json::Object{};
    }
    if (const json::Value* world = line.find("world"); world != nullptr) {
        if (values) {
            auto resolved = resolve_object_refs(store, *world);
            if (!resolved) {
                return resolved.error();
            }
            out["world"] = std::move(resolved).value();
        } else {
            out["world"] = *world;
        }
    }
    if (const json::Value* files = line.find("files"); files != nullptr && files->is_object()) {
        if (!values) {
            json::Array paths;
            for (const auto& [path, pair] : files->as_object()) {
                (void)pair;
                paths.emplace_back(path);
            }
            out["files"] = json::Value(std::move(paths));
            return json::Value(std::move(out));
        }
        json::Object file_out;
        for (const auto& [path, pair] : files->as_object()) {
            if (!pair.is_array() || pair.as_array().size() != 2) {
                file_out[path] = json::Object{};
                continue;
            }
            auto before = read_file_side(store, pair.as_array()[0]);
            if (!before) {
                return before.error();
            }
            auto after = read_file_side(store, pair.as_array()[1]);
            if (!after) {
                return after.error();
            }
            json::Object info;
            if (before.value().state == FileSide::State::Missing ||
                after.value().state == FileSide::State::Missing) {
                info["diff"] = "missing";
            } else {
                info["diff"] = history::line_diff(before.value().bytes, after.value().bytes);
            }
            info["before_bytes"] = side_bytes(before.value());
            info["after_bytes"] = side_bytes(after.value());
            if (full) {
                // Only a side line_diff would read as text: never raw binary or a huge file.
                if (before.value().state == FileSide::State::Present &&
                    history::is_diffable_text(before.value().bytes)) {
                    info["before"] = before.value().bytes;
                }
                if (after.value().state == FileSide::State::Present &&
                    history::is_diffable_text(after.value().bytes)) {
                    info["after"] = after.value().bytes;
                }
            }
            file_out[path] = json::Value(std::move(info));
        }
        out["files"] = json::Value(std::move(file_out));
    }
    return json::Value(std::move(out));
}

std::string mode_name(history::Settings::Mode mode) {
    switch (mode) {
    case history::Settings::Mode::Off:
        return "off";
    case history::Settings::Mode::Local:
        return "local";
    case history::Settings::Mode::Shared:
        return "shared";
    }
    return "off";
}

Reply history_log(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    auto changes = history::read_changes(recorder->store());
    if (!changes) {
        return Reply::failure(changes.error());
    }
    const std::vector<history::Change>& all = changes.value();
    const std::vector<std::string> ids = all_entry_ids(all);
    std::vector<Summary> summaries;
    summaries.reserve(all.size());
    for (const history::Change& change : all) {
        summaries.push_back(summarize(change, ids));
    }
    std::vector<const Summary*> newest;
    newest.reserve(summaries.size());
    for (auto it = summaries.rbegin(); it != summaries.rend(); ++it) {
        newest.push_back(&*it);
    }
    std::optional<std::int64_t> since_ms;
    if (const json::Value* since = params.find("since"); since != nullptr && since->is_string()) {
        auto parsed = work::parse_since(since->as_string());
        if (!parsed) {
            return Reply::failure(code::kInvalidParams, "/since: " + parsed.error().message,
                                  path_data("/since"));
        }
        since_ms = parsed.value();
    }
    const json::Value* client = params.find("client");
    const json::Value* entity = params.find("entity");
    const json::Value* path = params.find("path");
    std::size_t limit = 20;
    if (const json::Value* given = params.find("limit"); given != nullptr && given->is_number()) {
        limit = static_cast<std::size_t>(given->as_int());
    }
    const Summary* marker = nullptr;
    if (const json::Value* before = params.find("before");
        before != nullptr && before->is_string()) {
        IdResolution resolved = resolve_id(all, ids, before->as_string());
        if (!resolved.ok) {
            return resolved.failure;
        }
        for (const Summary& summary : summaries) {
            if (summary.change == resolved.change) {
                marker = &summary;
                break;
            }
        }
    }
    const auto matches = [&](const Summary& summary) {
        if (client != nullptr && summary.client != client->as_string()) {
            return false;
        }
        if (entity != nullptr && !summary.touches_entity(entity->as_string())) {
            return false;
        }
        if (path != nullptr && !summary.files.contains(path->as_string())) {
            return false;
        }
        if (since_ms.has_value()) {
            const history::Entry& last = summary.change->entries.back();
            const std::optional<std::int64_t> time = work::line_time(last.line);
            if (!time.has_value() || *time < *since_ms) {
                return false;
            }
        }
        return true;
    };
    std::size_t start = 0;
    if (marker != nullptr) {
        for (std::size_t i = 0; i < newest.size(); ++i) {
            if (newest[i] == marker) {
                start = i + 1;
                break;
            }
        }
    }
    std::vector<const Summary*> matched;
    for (std::size_t i = start; i < newest.size(); ++i) {
        if (matches(*newest[i])) {
            matched.push_back(newest[i]);
        }
    }
    json::Array changes_out;
    for (std::size_t i = 0; i < matched.size() && i < limit; ++i) {
        changes_out.push_back(matched[i]->to_json());
    }
    json::Object result;
    result["changes"] = std::move(changes_out);
    if (matched.size() > limit) {
        result["next"] = matched[limit - 1]->id;
    }
    return Reply::success(json::Value(std::move(result)));
}

Reply history_show(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    const json::Value* id_value = params.find("id");
    const std::string raw =
        id_value != nullptr && id_value->is_string() ? id_value->as_string() : std::string();
    auto changes = history::read_changes(recorder->store());
    if (!changes) {
        return Reply::failure(changes.error());
    }
    const std::vector<history::Change>& all = changes.value();
    const std::vector<std::string> ids = all_entry_ids(all);
    IdResolution resolved = resolve_id(all, ids, raw);
    if (!resolved.ok) {
        return resolved.failure;
    }
    bool values = true;
    if (const json::Value* given = params.find("values"); given != nullptr && given->is_bool()) {
        values = given->as_bool();
    }
    bool full = false;
    if (const json::Value* given = params.find("full"); given != nullptr && given->is_bool()) {
        full = given->as_bool();
    }
    Summary summary = summarize(*resolved.change, ids);
    json::Array entries;
    for (const history::Entry* entry : resolved.entries) {
        auto built = entry_json(recorder->store(), *entry, ids, values, full);
        if (!built) {
            return Reply::failure(built.error());
        }
        entries.push_back(std::move(built).value());
    }
    json::Object result;
    result["change"] = summary.to_json();
    result["entries"] = std::move(entries);
    return Reply::success(json::Value(std::move(result)));
}

Reply history_status(Session& session, const json::Value& /*params*/) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    history::Store& store = recorder->store();
    auto changes = history::read_changes(store);
    if (!changes) {
        return Reply::failure(changes.error());
    }
    auto writers = store.writers();
    if (!writers) {
        return Reply::failure(writers.error());
    }
    auto snapshots = store.snapshots();
    if (!snapshots) {
        return Reply::failure(snapshots.error());
    }
    const std::vector<history::Change>& all = changes.value();
    const std::vector<std::string> ids = all_entry_ids(all);
    std::int64_t entry_count = 0;
    for (const history::Change& change : all) {
        entry_count += static_cast<std::int64_t>(change.entries.size());
    }
    json::Object out;
    out["mode"] = mode_name(recorder->options().settings.mode);
    out["dir"] = recorder->options().settings.dir;
    out["writers"] = static_cast<std::int64_t>(writers.value().size());
    out["changes"] = static_cast<std::int64_t>(all.size());
    out["entries"] = entry_count;
    out["snapshots"] = static_cast<std::int64_t>(snapshots.value().size());
    out["bytes"] = static_cast<std::int64_t>(store.bytes());
    json::Value open;
    if (const std::optional<std::int64_t> number = recorder->open_change(); number.has_value()) {
        for (const history::Change& change : all) {
            if (change.writer == recorder->writer() && change.number == *number) {
                const Summary summary = summarize(change, ids);
                json::Object open_object;
                open_object["id"] = summary.id;
                open_object["label"] = summary.label;
                open_object["entries"] = summary.entries;
                open = json::Value(std::move(open_object));
                break;
            }
        }
    }
    out["open_change"] = std::move(open);
    return Reply::success(json::Value(std::move(out)));
}

Reply history_label(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    const json::Value* text_value = params.find("text");
    const std::string text =
        text_value != nullptr && text_value->is_string() ? text_value->as_string() : std::string();
    // The calling client's latest change, as the session records its entries: an outside edit
    // scanned just now may be the open change, and is not what the agent means.
    const std::string client = session.client().empty() ? std::string("agent") : session.client();
    auto labeled = recorder->label_client(text, client);
    if (!labeled) {
        return Reply::failure(labeled.error());
    }
    const std::int64_t number = labeled.value();
    auto changes = history::read_changes(recorder->store());
    if (!changes) {
        return Reply::failure(changes.error());
    }
    const std::vector<history::Change>& all = changes.value();
    const std::vector<std::string> ids = all_entry_ids(all);
    for (const history::Change& change : all) {
        if (change.writer == recorder->writer() && change.number == number) {
            const Summary summary = summarize(change, ids);
            json::Object out;
            out["change"] = summary.id;
            out["label"] = text;
            return Reply::success(json::Value(std::move(out)));
        }
    }
    return Reply::failure(code::kNotFound, "the labeled change could not be read back");
}

} // namespace

void register_history_commands(Registry& registry) {
    json::Value id_param =
        string_param("A change's or entry's ID, or any unique prefix of 4 or more hex digits.");
    id_param["minLength"] = 1;
    id_param["maxLength"] = 64;
    json::Value values_param;
    values_param["type"] = "boolean";
    values_param["default"] = true;
    values_param["description"] =
        "Read large values back (cut to 4,096 bytes) and give each file's line diff and sizes; "
        "false leaves $object references and lists file paths only.";
    json::Value full_param;
    full_param["type"] = "boolean";
    full_param["default"] = false;
    full_param["description"] =
        "Also give each file's before and after text, for a side that is UTF-8 text of at most "
        "256 KiB; other sides stay out.";
    registry.add({
        .name = "history.log",
        .description =
            "Project history: changes newest first, each with its ID, time, until, client, label, "
            "counts of entries and entities added, removed and changed, and up to 20 entities and "
            "files touched. Filter by client, entity, path or since; page with limit and before.",
        .capabilities = {Capability::Read},
        .effect = Effect::Read,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                schema["properties"]["client"] = string_param(
                    "Only changes from this client, such as claude-code, editor or outside.");
                schema["properties"]["entity"] =
                    string_param("Only changes that added, removed or changed this entity.");
                schema["properties"]["path"] =
                    string_param("Only changes that touched this project file path.");
                schema["properties"]["since"] = string_param(
                    "Only changes whose last entry is at or after this time: a duration such as "
                    "45s, 90m, 3h or 2d, or a UTC time such as 2026-11-22T13:05:00Z.");
                json::Value limit;
                limit["type"] = "integer";
                limit["minimum"] = 1;
                limit["maximum"] = 200;
                limit["default"] = 20;
                limit["description"] = "The most changes to return, 1 to 200.";
                schema["properties"]["limit"] = std::move(limit);
                schema["properties"]["before"] = string_param(
                    "A change ID from a previous reply's next, to page past it: returns changes "
                    "older than that one.");
                return schema;
            }(),
        .handler = history_log,
    });

    registry.add({
        .name = "history.show",
        .description =
            "One change, with all its entries, or one entry: the change's summary as history.log "
            "gives it, and each entry's command, params, world changes and each file's unified "
            "line diff (3 lines of context; binary, too_large or missing when not diffable) with "
            "before/after sizes.",
        .capabilities = {Capability::Read},
        .effect = Effect::Read,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                schema["properties"]["id"] = std::move(id_param);
                schema["properties"]["values"] = std::move(values_param);
                schema["properties"]["full"] = std::move(full_param);
                schema["required"] = json::Array{"id"};
                return schema;
            }(),
        .handler = history_show,
    });

    registry.add({
        .name = "history.status",
        .description =
            "What the project's history store holds: mode, folder, writers, changes, entries, "
            "snapshots, bytes and the open change (id, label and entries) or null.",
        .capabilities = {Capability::Read},
        .effect = Effect::Read,
        .params = no_params_schema(),
        .handler = history_status,
    });

    json::Value label_text =
        string_param("The change's new label, 1 to 200 characters; the last label wins.");
    label_text["minLength"] = 1;
    label_text["maxLength"] = 200;
    registry.add({
        .name = "history.label",
        .description =
            "Names the calling client's latest history change in this session, as history.log and "
            "history.show show it. Fails when the client has recorded nothing in this session.",
        .capabilities = {Capability::Edit},
        .effect = Effect::Read,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                schema["properties"]["text"] = std::move(label_text);
                schema["required"] = json::Array{"text"};
                return schema;
            }(),
        .handler = history_label,
    });
}

} // namespace slash::command
